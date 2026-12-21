#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "studyMultiplayerGameMode.generated.h"

class AstudyGameState;
class AstudyMultiplayerPlayerState;

/**
 * M2 联机 GameMode（服务器唯一的规则裁判）。
 *
 * M1 时这里只负责角色、控制器和 0-3 座位号；M2 状态底座接上后还负责：
 *   - 使用 AstudyGameState 保存共享状态，在 InitGameState 里初始化整局；
 *   - 服务器推进共享时钟（8:00 -> 20:00，1 真实秒 = 1 游戏分钟）；
 *   - 接收客户端的“准备/取消准备”请求，以连接对应的 PlayerState 为准写状态；
 *   - 四名真人全部准备 -> 服务器清当日状态并换到下一天 08:00。
 *
 * 单机版仍走原来的 BP_FirstPersonGameMode / studyGameMode，不走本类。
 * 挖矿、市场、下注、终局等规则尚未迁移，M2 目前只跑通“状态复制 + 准备换天”。
 */
UCLASS()
class STUDY_API AstudyMultiplayerGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AstudyMultiplayerGameMode();

	virtual void Tick(float DeltaSeconds) override;
	virtual void PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;

	/**
	 * 服务器权威入口：处理某一台 PlayerController 的“准备 / 取消准备”请求。
	 * 目标 PlayerState 从 Requester 连接取，不接受客户端指定座位号或现金等数值。
	 * @return 请求是否通过了服务器校验（重复设置同一值视为成功且幂等）。
	 */
	bool HandleReadyRequest(APlayerController* Requester, bool bWantsReady);

	/** 仅 -M2StateSmoke 冒烟测试用：汇总客户端回传的快照校验结果。 */
	void HandleM2SmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk);

protected:
	virtual void InitGameState() override;
	virtual void BeginPlay() override;

private:
	/** 只有服务器调用：每 Tick 把共享时钟推到 20:00 封顶。 */
	void TickSharedClock(float DeltaSeconds);

	/** 只有服务器调用：确认 4 人全准备后换天，并清每人的当日状态。 */
	bool TryAdvanceDay();

	/** 四名玩家到齐且都有 0-3 的唯一座位号时返回 true。 */
	bool HasFourValidPlayers() const;

	/** 按座位号查玩家状态。 */
	AstudyMultiplayerPlayerState* FindPlayerStateBySlot(int32 Slot) const;

	/** 把服务器当前完整状态写进日志，便于和客户端快照对照。 */
	void LogServerSnapshot(const TCHAR* Label) const;

	/** 仅 -M1NetSmoke：四人齐后由服务器推角色移动，验证移动复制。 */
	float NetSmokeStartTime = -1.f;
	bool bNetSmokeLaunched = false;

	/** 第 12 天全员准备后的提示只打一次；终局流程不在 M2 底座范围内。 */
	bool bFinalDayReadyLogged = false;

	// ---------------- 仅 -M2StateSmoke 的开发测试状态机 ----------------
	// 所有动作只在 Dedicated/Listen Server 的命令行带 -M2StateSmoke 时运行。
	void TickM2StateSmoke(float Now);
	void SendSmokeReports(int32 Phase);
	void SendSmokeReadyRequest(AstudyMultiplayerPlayerState* Target, bool bWantsReady);
	void SeedSmokeState();
	bool AllSmokeAcksReceived(int32 Phase) const
	{
		return Phase >= 0 && Phase < 4 && M2SmokeAckMask[Phase] == 0xF;
	}

	bool bM2SmokeStarted = false;
	int32 M2SmokeStep = 0;
	double M2SmokeNextActionTime = 0.0;
	double M2SmokeDeadline = 0.0;
	double M2SmokeSatisfiedAt = -1.0;
	int32 M2SmokeAckMask[4] = { 0, 0, 0, 0 };
	bool M2SmokeAckOk[4] = { true, true, true, true };
};

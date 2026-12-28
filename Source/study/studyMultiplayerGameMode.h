#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "studyMatchTypes.h"
#include "studyMultiplayerGameMode.generated.h"

class AstudyGameState;
class AstudyMultiplayerPlayerState;
class AstudyPlayerController;
class AMerchant;
class ADropItem;
class AMineGenerator;
struct FStreamableHandle;

/**
 * M2 联机 GameMode（服务器唯一的规则裁判）。
 *
 * M1 时这里只负责角色、控制器和 0-3 座位号；M2 状态底座接上后还负责：
 *   - 使用 AstudyGameState 保存共享状态，在 InitGameState 里初始化整局；
 *   - 服务器推进共享时钟（8:00 -> 20:00，1 真实秒 = 1 游戏分钟）；
 *   - 接收客户端的“准备/取消准备”请求，以连接对应的 PlayerState 为准写状态；
 *   - 在线玩家全部准备 -> 服务器清当日状态并换到下一天 08:00。
 *
 * M2 共享世界阶段再增加：
 *   - 使用 Camp 持久关卡和 Mine1 流送子关卡，进出矿只传送单个玩家；
 *   - 服务器按 PlayerState 维护每人独立的 180 秒开采会话、次数/扣费与回营地。
 *
 * 单机版仍走原来的 BP_FirstPersonGameMode / studyGameMode，不走本类。
 * 已接入每日闭环：20:00 晚归费/自动入库、黑市日价重掷、自愿轮盘、第 12 天操作锁定。
 * 其余市场（正规买家/工艺品/贷款借还）、银行转账与终局投票仍是后续步骤。
 */
UCLASS()
class STUDY_API AstudyMultiplayerGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AstudyMultiplayerGameMode();

	virtual void Tick(float DeltaSeconds) override;
	virtual AActor* ChoosePlayerStart_Implementation(AController* Player) override;
	virtual void PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;
	virtual FString InitNewPlayer(APlayerController* NewPlayer, const FUniqueNetIdRepl& UniqueId,
		const FString& Options, const FString& Portal) override;
	virtual bool MustSpectate_Implementation(APlayerController* NewPlayer) const override;
	virtual bool PlayerCanRestart_Implementation(APlayerController* Player) override;
	bool HandleReconnectProof(AstudyPlayerController* Requester, const FGuid& Credential);
	bool IsAwaitingMineReconnect(APlayerController* Player) const;

	/**
	 * 服务器权威入口：处理某一台 PlayerController 的“准备 / 取消准备”请求。
	 * 目标 PlayerState 从 Requester 连接取，不接受客户端指定座位号或现金等数值。
	 * @return 请求是否通过了服务器校验（重复设置同一值视为成功且幂等）。
	 */
	bool HandleReadyRequest(APlayerController* Requester, bool bWantsReady, FVector BedHint = FVector::ZeroVector);

	/**
	 * 服务器权威入口：下矿 / 提前回营地请求（原型阶段由 HUD 按钮或 G 键触发）。
	 * 客户端选择矿洞，报价、次数和传送位置由服务器决定。
	 */
	bool HandleMineActionRequest(APlayerController* Requester, bool bEnterMine, int32 MineIndex = 0,
		bool bEmergencyLoan = false);

	void HandleMiningToolUpgradeRequest(APlayerController* Requester, int32 TargetLevel);

	/** 服务器权威入口：在营地把背上的石头卸下，含金转入每人的库存黄金 GoldGrams。 */
	bool HandleUnloadRequest(APlayerController* Requester);

	/** 服务器权威入口：在营地把库存黄金全部卖给黑市，按当前行情计价并入账。 */
	bool HandleSellAllGoldRequest(APlayerController* Requester);

	/** 服务器权威入口：在营地下注一次轮盘（金额与颜色只来自请求，结果由服务器随机并结算）。 */
	bool HandleRouletteBetRequest(APlayerController* Requester, int32 BetAmount, EStudyRouletteColor Color);
	void CompleteM2RouletteSpin(AstudyMultiplayerPlayerState* PS, int32 Bet, EStudyRouletteColor Color,
		int32 ResultNumber, EStudyRouletteColor FinalColor, bool bFromSurface, int32 GreenMultiplier);
	bool HandleM2EconomyTradeRequest(APlayerController* Requester, AMerchant* Merchant, EStudyTradeAction Action,
		float Amount, float Brass, int32 ItemId, int32 ShelfDay, bool bLegacyEntry = false);

	/** 服务器权威入口：把库存黄金按正规价卖给正规买家（双数日、共享配额、无掺假这一轮）。 */
	bool HandleSellGoldToBuyerRequest(APlayerController* Requester);

	/** 服务器权威入口：银行和放贷处借款 / 还款。 */
	bool HandleBorrowLoanRequest(APlayerController* Requester, int32 Amount, bool bBank = false);
	bool HandleRepayLoanRequest(APlayerController* Requester, int32 Amount, bool bBank = false);
	/** Server-authoritative, fee-free player cash transfer at the camp bank. */
	bool HandleBankTransferRequest(APlayerController* Requester, AMerchant* Banker,
		AstudyMultiplayerPlayerState* Recipient, int32 RecipientSlot, int32 Amount);
	/** The emergency credit route pays for sandstone directly; it never grants cash. */
	bool HandleEmergencyMineLoanRequest(APlayerController* Requester, AMerchant* Banker);

	/** 仅 -M2StateSmoke 冒烟测试用：汇总客户端回传的快照校验结果。 */
	void HandleM2SmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk);

	/** 仅 -M2WorldSmoke 冒烟测试用：汇总客户端回传的共享世界快照校验结果。 */
	void HandleM2WorldSmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk);

	/** 仅 -M2DigSmoke 冒烟测试用：汇总客户端回传的洞/掉落/背负校验结果。 */
	void HandleM2DigSmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk);

	/** 仅 -M2DailySmoke 冒烟测试用：汇总客户端回传的每日闭环快照校验结果。 */
	void HandleM2DailySmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk);

protected:
	virtual void InitGameState() override;
	virtual void BeginPlay() override;

private:
	// All records are scoped to this live GameMode. They are never written to a save.
	FString ValidateReconnectAdmission(const FString& Options) const;
	bool StartReconnectProofIfNeeded(APlayerController* NewPlayer);
	void RejectReconnect(APlayerController* Player, const FString& Reason);
	int32 FindFreeReconnectAwareSlot();
	void IssueReconnectCredential(AstudyMultiplayerPlayerState* PS, APlayerController* Player);
	bool KeepReconnectStateOnLogout(AController* Exiting);
	void SpawnReconnectedPawn(AstudyPlayerController* Player, AstudyMultiplayerPlayerState* PS, bool bInMine);
	void TickReconnectLifecycle();
	TMap<TWeakObjectPtr<APlayerController>, double> PendingReconnectProofs;
	TSet<TWeakObjectPtr<APlayerController>> PendingReconnectMines;

	/** 只有服务器调用：每 Tick 把共享时钟推到 20:00 封顶。 */
	void TickSharedClock(float DeltaSeconds);

	/** 只有服务器调用：确认在线玩家全部准备后换天，并清每人的当日状态。 */
	bool TryAdvanceDay();

	struct FM2DailyEvent
	{
		TWeakObjectPtr<AstudyMultiplayerPlayerState> Subject;
		FString SubjectName;
		FString Event;
	};
	// A bounded, chronological, server-only ledger; at most 12 lines per player on average.
	TArray<FM2DailyEvent> M2TodayEvents;
	int32 M2OmittedDailyEvents = 0;
	TMap<TWeakObjectPtr<AstudyMultiplayerPlayerState>, int32> M2MorningPreviousRanks;
	void AddM2DailyEvent(AstudyMultiplayerPlayerState* Subject, const FString& Event);
	void DispatchM2MorningReports(int32 FinishedDay, const TMap<AstudyMultiplayerPlayerState*, int32>& InterestByPlayer);

	/** 准备大厅：在线玩家全部准备后，重置为第 1 天 08:00 并正式开始计时。 */
	void StartMatchFromWaitingRoom();

	/** 仅旧冒烟的兼容入口：命令行带旧 M2 冒烟标志时，四人到齐后自动过大厅直接开局。 */
	void AutoStartWaitingRoomForLegacySmoke();

	/** 四名玩家到齐且都有 0-3 的唯一座位号时返回 true。 */
	bool HasFourValidPlayers() const;

	/** 按座位号查玩家状态。 */
	AstudyMultiplayerPlayerState* FindPlayerStateBySlot(int32 Slot) const;

	/** 把服务器当前完整状态写进日志，便于和客户端快照对照。 */
	void LogServerSnapshot(const TCHAR* Label) const;

	/** 只有服务器调用：推进所有在矿洞里的玩家的独立倒计时并处理超时/20:00 回营地。 */
	void TickMiningSessions(float DeltaSeconds);

	/**
	 * 每种矿洞当天首次有人购买时加载，选同一矿洞的玩家共享挖掘进度。
	 */
	AMineGenerator* EnsureSharedMineForToday(int32 MineIndex, bool& bLoadFailed);
	void TickPendingMineEntries();
	void CancelPendingMineEntries(int32 MineIndex = INDEX_NONE);
	void TickMinePreparation();
	double AllAsleepSince = -1.0;
	double NextDayMineResetAt = -1.0;
	double FinalMineCleanupAt = -1.0;
	bool CompleteMineEntry(APlayerController* Requester, int32 MineIndex, bool bEmergencyLoan);
	bool RemovePendingMineEntry(APlayerController* Requester);
	void ResetSharedMineForNewDay(bool bFinalCleanup = false);

	/** 已通过下矿校验、正在等待矿洞生成 / 本端矿块网格就绪的请求。 */
	TMap<TWeakObjectPtr<APlayerController>, int32> PendingMineEntries;
	// Funding mode is server-only and tied to the existing queued entry lifetime.
	TSet<TWeakObjectPtr<APlayerController>> PendingLoanMineEntries;

	/** 服务器当前这一天的共享矿洞生成器；换日清理后置空，下次有人下矿再创建。 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<AMineGenerator>> SharedMineGenerators;
	TSharedPtr<FStreamableHandle> SharedMineAssetPreload;

	/** 从地图标记里找某座位、某区域的传送目标（没找到时给安全兜底）。 */
	FTransform FindM2SpawnTransform(EStudyPlayerZone Zone, int32 Slot, int32 MineIndex) const;

	/** 只传送这一名玩家的 Pawn 到目标区域（不切关卡，不影响其他玩家）。 */
	bool TeleportPlayerToZone(AstudyMultiplayerPlayerState* PS, EStudyPlayerZone Zone, int32 MineIndex = 0) const;

	/** 服务器把一名在矿洞的玩家送回营地并清除其开采会话。 */
	void ReturnPlayerToCampOnServer(AstudyMultiplayerPlayerState* PS, const FString& Reason);

	/** 20:00 仍在该玩家的矿洞会话里：收 2,000 晚归费，随身金进暂存/回营入仓库，再送回营地。 */
	void HandleLateReturnOnServer(AstudyMultiplayerPlayerState* PS);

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

	// ---------------- 仅 -M2WorldSmoke 的统一共享世界开发测试 ----------------
	void TickM2WorldSmoke(double Now);
	void SendM2WorldReports(int32 Phase);
	void SendM2WorldMineAction(AstudyMultiplayerPlayerState* Target, bool bEnterMine);
	bool AllWorldSmokeAcksReceived(int32 Phase) const
	{
		return Phase >= 0 && Phase < 5 && M2WorldSmokeAckMask[Phase] == 0xF;
	}

	bool bM2WorldSmokeStarted = false;
	int32 M2WorldSmokeStep = 0;
	double M2WorldSmokeNextActionTime = 0.0;
	double M2WorldSmokeDeadline = 0.0;
	double M2WorldSmokeSatisfiedAt = -1.0;
	int32 M2WorldSmokeAckMask[5] = { 0, 0, 0, 0, 0 };
	bool M2WorldSmokeAckOk[5] = { true, true, true, true, true };

	// ---------------- 仅 -M2DigSmoke 的服务器权威挖矿/掉落/拾取开发测试 ----------------
	void TickM2DigSmoke(double Now);
	void SendM2DigSmokeReports(int32 Phase, int32 ExpectedHoles, int32 ExpectedDrops, float ExpectedWeight, float ExpectedGold);
	void SendM2DigSmokeDig(AstudyMultiplayerPlayerState* Target, const FVector& AimPoint);
	void SendM2DigSmokePickup(AstudyMultiplayerPlayerState* Target, ADropItem* Drop);
	void SendM2DigSmokeService(AstudyMultiplayerPlayerState* Target, bool bSellAllGold);
	int32 CountDigHoles() const;
	int32 CountDrops() const;
	ADropItem* FindAnyDrop() const;

	bool bM2DigSmokeStarted = false;
	int32 M2DigSmokeStep = 0;
	double M2DigSmokeNextActionTime = 0.0;
	double M2DigSmokeDeadline = 0.0;
	double M2DigSmokeSatisfiedAt = -1.0;
	int32 M2DigSmokeAckMask[3] = { 0, 0, 0 };
	bool M2DigSmokeAckOk[3] = { true, true, true };
	int32 M2DigSmokeAttempts = 0;
	float M2DigSmokePendingWeight = 0.f;
	float M2DigSmokePendingGold = 0.f;
	int32 M2DigSmokeDropsBeforePickup = 0;
	int32 M2DigSmokeCashBeforeSell = 0;
	int32 M2DigSmokeFavorBeforeSell = 0;
	float M2DigSmokeMultiplierBeforeSell = 1.f;

	// ---------------- 仅 -M2DailySmoke 的每日重置/自愿下注/晚归/终局锁定开发测试 ----------------
	void TickM2DailySmoke(double Now);
	void SendM2DailySmokeReports(int32 Phase);
	void SendM2DailySmokeBet(AstudyMultiplayerPlayerState* Target, int32 BetAmount, EStudyRouletteColor Color);
	void SendM2DailySmokeReady(AstudyMultiplayerPlayerState* Target, bool bWantsReady);
	void RunM2DailySmokeInitialScenario();
	void ContinueM2DailySmokeAfterSlot1Entry();
	bool CheckM2DailySmokeDay2State() const;
	bool AllDailySmokeAcksReceived(int32 Phase) const
	{
		return Phase >= 1 && Phase <= 2 && M2DailySmokeAckMask[Phase] == 0xF;
	}

	bool bM2DailySmokeStarted = false;
	int32 M2DailySmokeStep = 0;
	double M2DailySmokeNextActionTime = 0.0;
	double M2DailySmokeDeadline = 0.0;
	double M2DailySmokeSatisfiedAt = -1.0;
	int32 M2DailySmokeAckMask[3] = { 0, 0, 0 };
	bool M2DailySmokeAckOk[3] = { true, true, true };
	int32 M2DailySmokeForcedNumber = -1;
	float M2DailySmokeInitialRate = 0.f;

	// ---------------- 仅 -M2MerchantSmoke：验证 Camp 商人对话 -> Server RPC -> 服务器结算 ----------------
	void TickM2MerchantSmoke(double Now);
	void SendM2MerchantSmokeOpen(AstudyMultiplayerPlayerState* Target, uint8 KindValue);
	void SendM2MerchantSmokeChoose(AstudyMultiplayerPlayerState* Target, int32 Index);
	void SendM2MerchantSmokeNumber(AstudyMultiplayerPlayerState* Target, float Value);
	void SendM2MerchantSmokeTeleport(AstudyMultiplayerPlayerState* Target, const FVector& Location);

	bool bM2MerchantSmokeStarted = false;
	int32 M2MerchantSmokeStep = 0;
	double M2MerchantSmokeNextActionTime = 0.0;
	double M2MerchantSmokeDeadline = 0.0;
	int32 M2MerchantSmokeCashAfterSell = 0;
	int32 M2MerchantSmokeQuotaBefore = 0;

	// ---------------- 仅 -M2MineDailySmoke：每日共享矿洞的按需生成 / 换日重置 ----------------
	void TickM2MineDailySmoke(double Now);
	bool bM2MineDailySmokeStarted = false;
	int32 M2MineDailySmokeStep = 0;
	double M2MineDailySmokeDeadline = 0.0;
	double M2MineDailySmokeSatisfiedAt = -1.0;
	int32 M2MineDailySmokeFirstRevision = 0;
	TWeakObjectPtr<AMineGenerator> M2MineDailySmokeFirstGenerator;

	// ---------------- 仅 -M2LobbySmoke：创建房间后冻结时钟，四人全部准备才正式开始 ----------------
	void TickM2LobbySmoke(double Now);
	bool bM2LobbySmokeStarted = false;
	int32 M2LobbySmokeStep = 0;
	double M2LobbySmokeDeadline = 0.0;
	double M2LobbySmokeClockStartTime = 0.0;
	float M2LobbySmokeClockBefore = 0.f;
};

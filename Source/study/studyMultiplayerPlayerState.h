#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerState.h"
#include "studyGameState.h"
#include "studyMultiplayerPlayerState.generated.h"

/**
 * M2 联机的“每人独立状态”。
 *
 * 这里只放属于某一个真人的真值：现金、金重、工艺品背包、黑商好感、贷款、
 * 当日次数、准备与本局存活状态等。服务器修改；属性每帧由引擎复制给所有客户端。
 *
 * 注意：PlayerState 不是 GameInstance。客户端本地不能直接改这些字段来“生效”：
 * 所有写入都走 GameMode 的服务器权威入口，再由复制更新到各端。
 */
UCLASS()
class STUDY_API AstudyMultiplayerPlayerState : public APlayerState
{
	GENERATED_BODY()

public:
	AstudyMultiplayerPlayerState();

	// ---------------- 身份 ----------------

	/** 0-3；服务器在 PostLogin 时分配，客户端只读取复制下来的值 */
	UPROPERTY(ReplicatedUsing = OnRep_SlotIndex, BlueprintReadOnly, Category = "Multiplayer")
	int32 SlotIndex = -1;

	UPROPERTY(Replicated)
	uint8 NameColorIndex = 0;

	UFUNCTION(BlueprintPure, Category = "Multiplayer")
	int32 GetSlotIndex() const { return SlotIndex; }

	// ---------------- 每人资产 / 成长 ----------------

	/** 现金（币），只由服务器动作修改 */
	UPROPERTY(ReplicatedUsing = OnRep_Cash, BlueprintReadOnly, Category = "Player|Economy")
	int32 Cash = AstudyGameState::StartingCash;

	/** 已经带回营地、还没卖出的黄金（g） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Economy")
	float GoldGrams = 0.f;

	/** 矿洞暂存点里还没结算回营地的黄金（g） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Economy")
	float StashedGoldGrams = 0.f;

	/** 当前背在身上的石头重量（kg）与含金克数。拾取/卸货迁到服务器后，HUD 读这里。 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Economy")
	float CarriedWeightKg = 0.f;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Economy")
	float CarriedGoldGrams = 0.f;

	/** 每人自己的工艺品背包 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Economy")
	TArray<FHandicraftItem> HandicraftBag;

	/** 对黑商的好感度 0~100 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Economy")
	int32 FenceFavor = AstudyGameState::StartingFenceFavor;

	/** 欠黑社会的钱（含已滚入的利息）：每天 BeginNewDayOnServer 滚 10%；M2 借还入口尚未迁入 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Economy")
	float LoanBalance = 0.f;

	/** 本次正规买家窗口是否还没抽检过（每人各自的新手保护） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Market")
	bool bBuyerFirstPass = true;

	/** 今天是否已经被正规买家拒绝 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Market")
	bool bBuyerRejectedToday = false;

	// ---------------- 每人当日次数 / 开采会话 ----------------

	/** 当前所在区域：营地或矿洞（共享世界用，由服务器写入） */
	UPROPERTY(ReplicatedUsing = OnRep_Zone, BlueprintReadOnly, Category = "Player|State")
	EStudyPlayerZone Zone = EStudyPlayerZone::Camp;

	UPROPERTY(Replicated)
	int32 ActiveMineIndex = INDEX_NONE;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Mining")
	int32 MiningToolLevel = StudyRules::StartingMiningToolLevel;

	/** 今天已经买了几次开采权（M2 共享世界当前上限 3） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Daily")
	int32 RightsBoughtToday = 0;

	/** 今天已经成功结算了几注（每天上限 3，至少 1 注才可准备） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Daily")
	int32 RouletteBetsToday = 0;

	/**
	 * 今天是否已经满足强制注门槛。
	 * 实际完成过一注，或当天没有现金（现金为 0 无法下注）时由服务器置 true；换天清零。
	 * 不直接用 RouletteBetsToday>0 代替，因为“0 现金自动完成”也必须算完成。
	 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Daily")
	bool bMandatoryBetDone = false;

	/** 本日最近一次轮盘请求的结果（只用于 HUD/日志，不参与结算判定；每次换天清掉）。 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Roulette")
	bool bHasRouletteResult = false;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Roulette")
	int32 LastRouletteBetAmount = 0;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Roulette")
	EStudyRouletteColor LastRouletteBetColor = EStudyRouletteColor::Red;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Roulette")
	int32 LastRouletteNumber = -1;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Roulette")
	EStudyRouletteColor LastRouletteResultColor = EStudyRouletteColor::Green;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Roulette")
	int32 LastRoulettePayout = 0;

	/** 本次下矿还剩多少真实秒（<=0 表示当前没有开采会话） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Daily")
	float MineTimeLeft = 0.f;

	/** 本次开采按游戏时钟几点收工（0 = 当前不在矿里） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Daily")
	float MineStopClockMinutes = 0.f;

	// ---------------- 每人赛季统计 ----------------

	/** 这一局总共下过几次矿 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Stats")
	int32 MyTrips = 0;

	/** 轮盘赌净盈亏 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|Stats")
	int32 RouletteProfit = 0;

	// ---------------- 准备 / 存活 ----------------

	/** 是否已经准备换到下一天（服务器改，复制给所有客户端） */
	UPROPERTY(ReplicatedUsing = OnRep_Ready, BlueprintReadOnly, Category = "Player|State")
	bool bReady = false;

	/** 是否仍在局内（被处决/淘汰后为 false；离开房间的玩家会被直接移除 PlayerState） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Player|State")
	bool bAlive = true;

	/** 今天是否已满足强制注门槛（一注已结算，或现金为 0）。 */
	UFUNCTION(BlueprintPure, Category = "Player|State")
	bool HasCompletedMandatoryBet() const { return bMandatoryBetDone || Cash <= 0; }

	UFUNCTION(BlueprintPure, Category = "Player|State")
	bool IsReady() const { return bReady; }

	UFUNCTION(BlueprintPure, Category = "Player|State")
	bool IsAlive() const { return bAlive; }

	UFUNCTION(BlueprintPure, Category = "Player|State")
	bool IsInMine() const { return Zone == EStudyPlayerZone::Mine; }

	UFUNCTION(BlueprintPure, Category = "Player|State")
	EStudyPlayerZone GetZone() const { return Zone; }

	// ---------------- 服务器状态迁移入口 ----------------

	/** 只允许服务器调用：分配座位号（M1 接口，保留）。 */
	void SetSlotIndex(int32 InSlotIndex);

	/** 只在服务器调用：新的一局开始时，把这名真人的状态重置为初始值。 */
	void InitializeForMatch(int32 InSlot);

	/** 只在服务器调用：新的一天开始，滚欠款利息、清准备/当日次数与轮盘结果，跨天资产保留。 */
	void BeginNewDayOnServer();

	/** 只在服务器调用：现金为 0 时把强制注标记为已完成（当天一直有效）。 */
	void RefreshMandatoryBetDoneOnServer();

	/** 只在服务器调用：记录这一笔已经由服务器结算的轮盘结果。 */
	void RecordRouletteResultOnServer(int32 BetAmount, EStudyRouletteColor BetColor, int32 Number,
		EStudyRouletteColor ResultColor, int32 Payout);

	/** 只在服务器调用：设置准备状态。业务校验在 GameMode::HandleReadyRequest。 */
	void SetReadyOnServer(bool bInReady);

	/**
	 * 只在服务器调用：开始一次开采会话。费用/次数/会话时间由 GameMode 校验并传入。
	 * 传送到矿洞 spawn 点在 GameMode 里做；这里只改每个 PlayerState 自己的状态。
	 */
	void BeginMiningSessionOnServer(int32 MineIndex, int32 Price, float DurationSeconds, float StopClockMinutes);

	/** 只在服务器调用：推进这名玩家自己的开采倒计时。 */
	void TickMiningSessionOnServer(float DeltaSeconds);

	/** 只在服务器调用：结束开采会话并把 Zone 切回营地（不退款、不改已用次数）。 */
	void EndMiningSessionOnServer();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	UFUNCTION()
	void OnRep_SlotIndex();

	UFUNCTION()
	void OnRep_Cash();

	UFUNCTION()
	void OnRep_Ready();

	UFUNCTION()
	void OnRep_Zone();
};

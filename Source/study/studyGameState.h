// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameStateBase.h"
#include "studyMatchTypes.h"
#include "StudyGameRules.h"
#include "studyGameState.generated.h"

/**
 * 一局游戏的阶段。
 *
 * 为什么放在 GameState 而不是 GameMode：
 *   GameMode 只存在于服务器（客户端根本没有这个对象），
 *   GameState 会被复制到每个客户端。
 * 现在单机看不出区别，但 HUD 要读这个值 —— 将来联机时 HUD 跑在客户端，
 * 读 GameMode 永远是空，读 GameState 才拿得到。
 */
UENUM(BlueprintType)
enum class EGamePhase : uint8
{
	WaitingToStart	UMETA(DisplayName = "准备中"),
	InProgress		UMETA(DisplayName = "进行中"),
	Finished		UMETA(DisplayName = "已结束"),
	PreparingNextDay UMETA(DisplayName = "正在准备下一天")
};

class AstudyMultiplayerPlayerState;

/**
 * 一局比赛的“共享状态”：只存所有真人玩家都该看到、且由服务器唯一写入的真值。
 *
 * M2 状态底座里已经归位的有：
 *   - 阶段 / 第几天 / 时钟 / 准备人数
 *   - 黑市日价、砸价乘数、黑商严格度、正规买家额度、货架
 *   - 单人/联机共用的权威终局资产快照、回营提示
 *
 * 每人的现金、金重、背包、贷款、次数、准备/存活不在这里，见
 * AstudyMultiplayerPlayerState。规则流程由 AstudyMultiplayerGameMode 在服务器上跑。
 */
UCLASS()
class STUDY_API AstudyGameState : public AGameStateBase
{
	GENERATED_BODY()

public:
	// ---------------- M2 对局规则常量（与旧单机当前基线一致） ----------------

	static constexpr int32 MaxPlayers = 4;
	static constexpr int32 TotalDays = StudyRules::TotalDays;
	static constexpr int32 StartingCash = StudyRules::StartingCash;
	static constexpr int32 StartingFenceFavor = 60;

	/** M2 共享世界：下矿一次的固定费用、每天上限、一次开采实时秒数（与旧单机当前口径一致） */
	static constexpr int32 MineRightPrice = StudyRules::MineRightPrice;
	static constexpr int32 MaxMineRightsPerDay = StudyRules::MaxMineRightsPerDay;
	static constexpr float MineDurationSeconds = StudyRules::MineDurationSeconds;
	static constexpr float MaxCarryWeightKg = StudyRules::MaxCarryWeightKg;

	/** 20:00 还在矿洞的晚归费；现金不够时扣到 0。 */
	static constexpr int32 LateReturnFee = StudyRules::LateReturnFee;

	/** 黑社会日息；只在每天早上滚一次。 */
	static constexpr float LoanDailyRate = StudyRules::LoanDailyRate;
	static constexpr int32 LoanLimit = StudyRules::LoanLimit;

	/** 黑市每日基础价的重掷区间；第 1 天严格度为 0，之后 0.05~1。 */
	static constexpr float BlackMarketDailyRateMin = 0.55f;
	static constexpr float BlackMarketDailyRateMax = 0.75f;
	static constexpr float FenceStrictnessMin = 0.05f;
	static constexpr float FenceStrictnessMax = 1.f;

	/** 正规买家双数日补货线：共享池不足 300 g 时补到 300 g。 */
	static constexpr float BuyerQuotaMinPerWindow = StudyRules::BuyerQuotaMinPerWindow;

	// ---------------- M2 每日共享矿洞 ----------------

	/**
	 * 各矿洞的预期矿块数。INDEX_NONE = 未请求，0 = 正在规划。
	 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mine")
	TArray<int32> M2MineVolumesByType;

	int32 GetM2MineVolumeCount(int32 MineIndex) const
	{
		return M2MineVolumesByType.IsValidIndex(MineIndex) ? M2MineVolumesByType[MineIndex] : INDEX_NONE;
	}

	/**
	 * 当天各共享矿洞共用的版本号，换日时递增。
	 * 客户端只在当前版本的矿块全部就绪后上报一次，服务器不会接受上一天的旧 ACK。
	 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Mine")
	int32 M2MineRevision = 0;

	/** 一天从 8:00 开始，20:00 结束；1 真实秒 = 1 游戏分钟（60 秒 = 1 游戏小时） */
	static constexpr float DayStartMinutes = StudyRules::DayStartMinutes;
	static constexpr float DayEndMinutes = StudyRules::DayEndMinutes;
	static constexpr float RealSecondsPerGameHour = StudyRules::RealSecondsPerGameHour;

	/** 正规基准价：1 g 黄金 = 1000 币 */
	static constexpr int32 BasePricePerGram = StudyRules::BasePricePerGram;

	/** 黑市初始日价 / 正规买家一季初始额度 */
	static constexpr float InitialBlackMarketDailyRate = 0.65f;
	static constexpr float InitialBuyerQuotaGrams = StudyRules::InitialBuyerQuotaGrams;

	/** 旧单机结算面板用过的黑市系数，保留给仍在引用它的单机代码。 */
	static constexpr float BlackMarketRate = 0.65f;

	// ---------------- 共享：阶段 / 时间 ----------------

	/** 当前阶段 */
	UPROPERTY(ReplicatedUsing = OnRep_Phase, BlueprintReadOnly, Category = "Match")
	EGamePhase Phase = EGamePhase::WaitingToStart;

	/** 距离结束还剩多少秒（M2 底座暂未使用，保留给后续规则） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Match")
	float TimeRemaining = 0.f;

	/** 第几天（从 1 开始，最多 TotalDays 天） */
	UPROPERTY(ReplicatedUsing = OnRep_DayIndex, BlueprintReadOnly, Category = "Match")
	int32 DayIndex = 1;

	/** 游戏内时间，单位分钟。480 = 8:00，1200 = 20:00 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Match")
	float ClockMinutes = DayStartMinutes;

	/** 已经点准备的真实玩家人数（服务器扫描 PlayerArray 后写入） */
	UPROPERTY(ReplicatedUsing = OnRep_ReadyPlayerCount, BlueprintReadOnly, Category = "Match")
	int32 ReadyPlayerCount = 0;

	UPROPERTY(Replicated)
	int32 ReadyTarget = 0;

	bool AllPresentReady() const { return ReadyTarget > 0 && ReadyPlayerCount == ReadyTarget; }

	UFUNCTION(BlueprintPure, Category = "Match")
	EGamePhase GetPhase() const { return Phase; }

	UFUNCTION(BlueprintPure, Category = "Match")
	float GetTimeRemaining() const { return TimeRemaining; }

	UFUNCTION(BlueprintPure, Category = "Match")
	int32 GetDayIndex() const { return DayIndex; }

	UFUNCTION(BlueprintPure, Category = "Match")
	float GetClockMinutes() const { return ClockMinutes; }

	UFUNCTION(BlueprintPure, Category = "Match")
	int32 GetReadyPlayerCount() const { return ReadyPlayerCount; }

	/** 服务器调用：初始化/重开一局共享状态。客户端调用会被忽略。 */
	void ResetForMatch();

	/** 只在服务器调用：切阶段 */
	void SetPhase(EGamePhase NewPhase);

	/** 只在服务器调用：更新天数与时钟 */
	void SetClock(float InMinutes, int32 InDay);

	/** 只在服务器调用：按固定倍率推进时钟，到 20:00 自动停住（不会自动换天）。 */
	void AdvanceClockBy(float DeltaRealSeconds);

	/** 只在服务器调用：换到下一天 08:00，并重掷黑市日价/严格度、恢复乘数、按双数日补买家额度。 */
	void BeginNewDay();

	/** 只在服务器调用：按 PlayerArray 重算准备人数并写入共享状态。 */
	int32 RefreshReadyPlayerCount();

	/** 只在服务器调用：更新剩余时间（后续规则用） */
	void SetTimeRemaining(float NewRemaining);

	/** M2 黑市当前到手单价（币/克）：基准价 × 黑市日价 × 砸价乘数 × 好感系数，并套好感地板。 */
	float GetFencePricePerGram(int32 FenceFavor) const;

	/** 只在服务器调用：向黑市卖出 Grams 克后砸价（与旧单机同公式，地板 0.60）。 */
	void ApplyBlackMarketDump(float Grams);

	/** 黑市价乘数随时间回升（旧单机同公式，每秒 +0.0012，封顶 1）。 */
	void RecoverBlackMarket(float DeltaSeconds);

	// ---------------- 共享：市场 ----------------
	// 黑市日价/乘数/严格度已接入每日轮转；正规买家成交与工艺品货架还没迁到 M2。

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Market")
	float BlackMarketDailyRate = InitialBlackMarketDailyRate;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Market")
	float BlackMarketMultiplier = 1.f;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Market")
	float FenceStrictness = 0.f;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Market")
	float BuyerQuotaGrams = InitialBuyerQuotaGrams;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Market")
	int32 ShelfDay = 0;

	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Market")
	TArray<FShelfSlot> Shelf;

	// ---------------- 单人/多人共用的冻结终局账本 ----------------
	// Published once by the authority before Finished. The UI never recalculates it
	// from live PlayerStates, so disconnects/exits cannot change the final order.
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Match")
	TArray<FStudyFinalStanding> FinalStandings;

	const TArray<FStudyFinalStanding>& GetFinalStandings() const { return FinalStandings; }
	void SetFinalStandings(TArray<FStudyFinalStanding> Rows);

	// ---------------- 旧单机 HUD 仍读取的共享显示字段 ----------------
	// M2 联机底座不修改这些字段；它们不是每名玩家的真值。

	/** 单机结算时的最终现金（含未卖金重的折算） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Match")
	int32 FinalCash = 0;

	/** 单机结算时，未卖掉的黄金折算出了多少币（明细用） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Match")
	int32 FinalUnsoldCash = 0;

	/** 单机结算时被扣掉的黑社会的放数 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Match")
	int32 FinalLoanDebt = 0;

	UFUNCTION(BlueprintPure, Category = "Match")
	int32 GetFinalCash() const { return FinalCash; }

	int32 GetFinalUnsoldCash() const { return FinalUnsoldCash; }

	int32 GetFinalLoanDebt() const { return FinalLoanDebt; }

	/** 服务器调用：结算现金（仅旧单机流程使用） */
	void SetFinalCash(int32 InCash);

	/** 服务器调用：结算未卖黄金折现（仅旧单机流程使用） */
	void SetFinalUnsoldCash(int32 InCash);

	/** 服务器调用：结算扣掉的贷款（仅旧单机流程使用） */
	void SetFinalLoanDebt(int32 InDebt);

	// ---------------- 旧单机回营地提示（共享显示字段） ----------------

	/** 这一趟从矿洞带回来多少克黄金（0 = 不显示） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Match")
	float NoticeGoldGrams = 0.f;

	/** 屏幕上要弹的一句话（优先于上面那个数字提示） */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Match")
	FString NoticeText;

	/** 提示还剩几秒 */
	UPROPERTY(Replicated, BlueprintReadOnly, Category = "Match")
	float NoticeTimeLeft = 0.f;

	float GetNoticeGoldGrams() const { return NoticeGoldGrams; }
	const FString& GetNoticeText() const { return NoticeText; }
	float GetNoticeTimeLeft() const { return NoticeTimeLeft; }

	/** 服务器调用：弹一条“本趟带回 xx g”的提示 */
	void ShowGoldNotice(float Grams, float Seconds);

	/** 服务器调用：弹一条纯文字提示 */
	void ShowTextNotice(const FString& Text, float Seconds);

	/** 服务器每帧调用：把提示的剩余时间往下扣 */
	void TickNotice(float DeltaSeconds);

protected:
	/** 阶段变化时的回调。服务器手动调一次，客户端由复制触发 —— 两边行为一致 */
	UFUNCTION()
	void OnRep_Phase();

	/** 天数变化时在客户端打一行日志（验证共享状态复制用） */
	UFUNCTION()
	void OnRep_DayIndex();

	/** 准备人数变化时在客户端打一行日志 */
	UFUNCTION()
	void OnRep_ReadyPlayerCount();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
};

// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Engine/GameInstance.h"
#include "studyMatchTypes.h"
#include "StudyGameRules.h"
#include "studyGameInstance.generated.h"

/**
 * 跨关卡持久的数据。
 *
 * 为什么需要它：营地（Camp）和矿洞（Mine1）是两个关卡，用 OpenLevel 切过去时
 * GameMode / GameState / Pawn 全部会被销毁重建 —— 「第几天、几点、多少钱」如果
 * 存在 GameState 里，一传送就归零了。GameInstance 是整个进程唯一的，所以放这里。
 */
/**
 * 一个「模拟对手」的状态。
 *
 * 它不是一个真的 AI 角色 —— 没有寻路、没有模型，只是一套跟着游戏时钟跑的小状态机。
 * 这样排行榜上会有人跟你抢，但不用为寻路/AI 控制器再花两天。
 *
 * 工艺品 / 货架共用类型在 studyMatchTypes.h。对手也会从黑商柜台买工艺品，
 * 所以这里也要存 FHandicraftItem；这些都是旧单机运行时状态，尚未迁到服务器权威状态。
 */
USTRUCT(BlueprintType)
struct FRivalState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	FString Name;

	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	int32 Cash = 0;

	/** 挖出来还没卖的黄金（囤货） */
	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	float StashGrams = 0.f;

	/** 今天已经用掉几次开采权（和玩家一样，上限 3 次） */
	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	int32 RightsToday = 0;

	/** 下一次行动的时钟（秒，RivalClock 的绝对值）。到点才动 */
	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	float NextActionAt = 0.f;

	/** 性格：0 = 稳（等正规买家 100%），1 = 赌（立刻卖黑市 65%），2 = 囤（攒够再卖） */
	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	int32 Style = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	int32 TripsDone = 0;

	/** 他玩轮盘的净盈亏（结算称号「赌桌上的赢家」也和玩家比这个） */
	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	int32 RouletteProfit = 0;

	/** 他在轮盘上玩过几把（日志/调试用） */
	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	int32 RoulettePlays = 0;

	/** 他手上囤着的工艺品（买了就压着，卖正规买家能拿真实价值） */
	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	TArray<FHandicraftItem> Handicraft;

	/**
	 * 他也欠黑社会的钱（v3.24）。
	 * 没钱买开采权时他会去借，日息和玩家一样 10%，利滚利，一季上限也一样。
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Rival")
	float LoanBalance = 0.f;

	/** 他欠多少（含已经滚进去的利息） */
	int32 GetLoanOwed() const { return FMath::RoundToInt(LoanBalance); }

};

UCLASS()
class STUDY_API UstudyGameInstance : public UGameInstance
{
	GENERATED_BODY()

public:
	// ---------------- 时间 ----------------
	// 约定：1 游戏小时 = RealSecondsPerGameHour 真实秒（默认 60 秒）
	// 于是 1 真实秒 = 1 游戏分钟，8:00 → 18:00 正好 10 分钟。

	/** 第几天，从 1 开始 */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	int32 DayIndex = 1;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Mining")
	int32 MiningToolLevel = StudyRules::StartingMiningToolLevel;

	/** 游戏内时间，单位：分钟。480 = 8:00，1080 = 18:00 */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	float ClockMinutes = 480.f;

	/** 今天已经买了几次开采权（每天上限 MaxMineRightsPerDay） */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	int32 RightsBoughtToday = 0;

	/** 本次下矿还剩多少【真实秒】。<= 0 表示不在矿里 */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	float MineTimeLeft = 0.f;

	/** 这次开采按游戏时钟几点收工（给 HUD 显示"开采至 HH:MM"） */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	float MineStopClockMinutes = 0.f;

	// ---------------- 资产 ----------------

	/** 现金（币）。只有卖金才有 */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	int32 Cash = 0;

	/** 还没卖掉的金重（g） */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	float GoldGrams = 0.f;

	/**
	 * 矿洞里"暂存点"收下的金重（g）。
	 * 玩家回到营地时才一次性加进 GoldGrams 并弹提示。
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	float StashedGoldGrams = 0.f;

	/**
	 * 正规买家本季还能收多少克。
	 * v3.24：从"每场 3000 g、每天重刷"改成"一季一个共享池子，只减不增"，
	 * 池子见底（不足 300 g）时，下一个窗口补到 300 —— 免得季末剩个几十克的碎额度。
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	float BuyerQuotaGrams = 2000.f;

	// ---------------- 赛季统计（结算时出称号） ----------------

	/** 这局总共下过几次矿（买开采权就算一次） */
	UPROPERTY(BlueprintReadOnly, Category = "Stats")
	int32 MyTrips = 0;

	/** 这局一共在营地卸了几趟货（只给旧单机结算面板显示用） */
	UPROPERTY(BlueprintReadOnly, Category = "Stats")
	int32 UnloadCount = 0;

	/** 轮盘赌的净盈亏（赢了 +返还-押注，输了 -押注）。称号「赌得最赚」用它 */
	UPROPERTY(BlueprintReadOnly, Category = "Stats")
	int32 RouletteProfit = 0;

	// ---------------- 黑社会的放数（黑社会） ----------------

	/**
	 * 当前欠款 = 本金 + 累计利息 − 已还。
	 * 每天醒来滚一次：LoanBalance ×= (1 + LoanDailyRate)
	 * —— 也就是"利滚利"。
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Loan")
	float LoanBalance = 0.f;

	/** 日息 10%（利滚利，借一天不还就多一成） */
	static constexpr float LoanDailyRate = StudyRules::LoanDailyRate;

	/** 欠款上限（含已经滚出来的利息）。没有上限的话借钱=白送钱，经济会被刷爆 */
	static constexpr int32 LoanLimit = StudyRules::LoanLimit;

	UPROPERTY(BlueprintReadOnly, Category = "Loan")
	float BankLoanBalance = 0.f;

	float LoanAt(bool bBank) const { return bBank ? BankLoanBalance : LoanBalance; }
	bool HasLoan(bool bBank = false) const { return LoanAt(bBank) >= 1.f; }

	/** 四舍五入后的欠款（界面显示 / 还款判定用） */
	int32 GetLoanOwed(bool bBank = false) const { return FMath::RoundToInt(LoanAt(bBank)); }

	/** 今天不还，明天会多欠这么多（界面上给玩家看） */
	int32 GetLoanDailyInterest(bool bBank = false) const { return StudyRules::LoanInterest(LoanAt(bBank), StudyRules::LoanTerms(bBank).DailyRate); }

	/** 还能再借多少 */
	int32 GetLoanRoom(bool bBank = false) const { return StudyRules::LoanRoom(LoanAt(bBank), StudyRules::LoanTerms(bBank).Limit); }

	/** 借钱（进现金）。返回 false = 金额不合法或超过额度 */
	bool TakeLoan(int32 Amount, bool bBank = false);

	/** 还钱（自动夹到"现金"和"欠款"之间）。返回 false = 一分钱都没还成 */
	bool RepayLoan(int32 Amount, bool bBank = false);

	/** 换天时滚利息（SleepToNextDay 里调一次） */
	void ApplyDailyInterest();

	// ---------------- 轮盘（AI 也会去玩，和玩家同一套概率） ----------------

	/**
	 * 押绿命中返还几倍（默认 36 = 真实轮盘，庄家优势只有 2.7%）。
	 * 这不是常量：场景里那台轮盘会把自己的 GreenMultiplier 推过来，
	 * 这样"玩家调一个数"和"AI 用同一个数"永远一致（没有轮盘时用这个默认值）。
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Loan")
	int32 RouletteGreenMultiplier = StudyRules::RouletteGreenPayout;

	/** 欧式 37 格：0 = 绿，其余 18 红 18 黑。返回 0 红 / 1 黑 / 2 绿 */
	static int32 RouletteColorOf(int32 Pocket);

	/** 摇一个格号（0-36），每格等概率 */
	static int32 RollRoulettePocket();

	/** 颜色文字（红/黑/绿），播报和日志用 */
	static FString RouletteColorText(int32 Color);

	/** 回到营地时要在屏幕上弹的一句话（空 = 不弹） */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	FString CampNoticeText;

	/** 一局是否已经结束（第二天 18:00 结算之后置 true，防止重复弹） */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	bool bRunFinished = false;

	/** 这一局是否已经初始化过（BeginPlay 用它判断要不要 ResetRun） */
	UPROPERTY(BlueprintReadOnly, Category = "Run")
	bool bRunStarted = false;

	// ---------------- UI 设置（跨关卡保留） ----------------

	/** 主菜单是否已经点过「开始游戏」。按 R 重开会重置成 false */
	UPROPERTY(BlueprintReadOnly, Category = "UI")
	bool bMainMenuDone = false;

	/** 主菜单选择的是否是多人模式（仅 UI/流程选择，不是玩法状态真值） */
	UPROPERTY(BlueprintReadOnly, Category = "UI")
	bool bMultiplayerMode = false;

	/** 上次在多人游戏页填写的直连地址（仅本机 UI 记忆） */
	UPROPERTY(BlueprintReadOnly, Category = "UI")
	FString M2JoinAddress;

	/** Current six-character room code; host publishes it, clients retain the entered code. */
	UPROPERTY(BlueprintReadOnly, Category = "UI")
	FString M2RoomCode;

	UPROPERTY(BlueprintReadOnly, Category = "UI")
	FString M2JoinCode;

	/** 已发出 ClientTravel、还没成功进入 M2 主机；失败回到默认地图时用它识别这不是一次正常单人开局。 */
	UPROPERTY(BlueprintReadOnly, Category = "UI")
	bool bWaitingForHostJoin = false;
	/** 本地主菜单已进入创建/加入黑屏，切图成功或失败时清除。 */
	bool bRoomTravelPending = false;

	/** ClientTravel 失败后暂留在营地/主菜单；不启动单人玩法，给出重试提示。 */
	UPROPERTY(BlueprintReadOnly, Category = "UI")
	bool bJoinFailedFallback = false;

	/** 给多人游戏页显示的最近一次连接失败原因（成功创建/加入后清空）。 */
	UPROPERTY(BlueprintReadOnly, Category = "UI")
	FString LastJoinError;

	/** 主音量 0~1（ESC 菜单里拖滑块改） */
	UPROPERTY(BlueprintReadOnly, Category = "UI")
	float MasterVolume = 0.7f;

	/** 头灯亮度倍率（0–2，对应 0–200%）。与地图/对局无关的本机设置。 */
	static constexpr float MaxHeadLightScale = 2.f;
	UPROPERTY(BlueprintReadOnly, Category = "UI")
	float HeadLightScale = 1.f;
	// A new run always starts with its lamp off. Preserve the deliberate toggle
	// only across standalone map transitions within that run (not on disk).
	bool bStandaloneHeadLightOn = false;
	void SetHeadLightSetting(float Value);
	// Local preferences are shared by the main and pause menus, never replicated.
	static constexpr float MinMouseLookSensitivity = 0.1f;
	static constexpr float MaxMouseLookSensitivity = 3.f;
	float GetMouseLookSensitivity() const { return MouseLookSensitivity; }
	void SetMouseLookSensitivity(float Value);
	void SaveLocalSettings();
	bool bHeadLightSettingDirty = false;

	virtual void Init() override;
	virtual void Shutdown() override;

private:
	float MouseLookSensitivity = 1.f;
	bool bMouseLookSensitivityDirty = false;

public:
	void SavePlayerIdentity(const FString& Name, int32 ColorIndex);
	FString LocalPlayerName;
	uint8 LocalNameColorIndex = 0;

	// ---------------- 工艺品 ----------------

	/** 当天的 8 件货 */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	TArray<FShelfSlot> Shelf;

	/** 货架属于第几天（!= DayIndex 就重刷） */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	int32 ShelfDay = 0;

	/** 玩家买下的工艺品（按 B 看） */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	TArray<FHandicraftItem> HandicraftBag;

	/**
	 * 黑市每天的基础收购价（0.55~0.75 每天刷新）。
	 * 实际单价 = 1000 x 这个值 x BlackMarketMultiplier（抛售砸价的那个乘数）。
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Market")
	float BlackMarketDailyRate = 0.65f;

	/** 黑商好感度 0~100：每卖给他 5 g 黄金 +1，被识破 -15 */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	int32 FenceFavor = 60;

	// ---------------- 掺假（PRD §2.9 / D22） ----------------

	/**
	 * 黑商今天的严格度 0~1。每天重掷，第 1 天恒为 0（新手保护）。
	 * 只用来算抽查概率，**永远不给玩家看数字**，只给一句口语提示（见 GetStrictnessHint）。
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Market")
	float FenceStrictness = 0.f;

	/** 黄铜单价（币/g）：黑商从柜台底下摸出来卖给你的 */
	static constexpr int32 BrassPricePerGram = StudyRules::BrassPricePerGram;

	/** 掺 BrassGrams 克黄铜的"被抓概率"（掂量 + 抽查合一，0~1） */
	float GetAdulterationCatchChance(float BrassGrams) const;

	/** 同上，但按"这一笔要卖多少克"算 —— 卖一部分时概率按这一包算，不是按全部库存 */
	float GetAdulterationCatchChanceEx(float SellGrams, float BrassGrams) const;

	/** 风险口语提示：很可能发现不了 / 可能被抓 / 这很容易被抓 / 这一掂量就能分出来 */
	FString GetAdulterationHint(float BrassGrams) const;

	/** 同上，按这一笔算 */
	FString GetAdulterationHintEx(float SellGrams, float BrassGrams) const;

	/** 严格度的口语提示（他今天称得松 / 就那样 / 手挺勤 / 盯着你看） */
	FString GetStrictnessHint() const;

	/**
	 * 黑商今天的态度 —— 按"实际到手单价"分段的一句台词（v3.24）。
	 * 高价时他急，地板价时他横；玩家不用看数字也能听出今天该不该卖。
	 */
	FString GetFenceMoodLine() const;

	/** 好感度 → 收购价系数（PRD 四档 68/65/58/50 除以 65） */
	float GetFavorFactor() const;

	/** 好感度档位名（老主顾 / 熟人 / 生面孔 / 麻烦精） */
	FString GetFavorLabel() const;

	/** 该档位对应的收购价（68 / 65 / 58 / 50，正规价的百分比） */
	int32 GetFavorPercent() const;

	/** 今天黑市真正到手的单价 = 1000 × 当天基础价 × 砸价 × 好感，最低不低于 GetFenceFloorPrice() */
	float GetFencePricePerGram() const;

	/**
	 * 黑市回收价的地板 —— 按好感档分段（老主顾 481 / 熟人 460 / 生面孔 440 / 麻烦精 420）。
	 * 市场被砸到底的时候，四档要是拿同一个价，好感度就白做了。
	 */
	float GetFenceFloorPrice() const;

	/** 换天时重掷严格度（第 1 天恒 0） */
	void RollDailyStrictness();

	// ---------------- 每日播报 ----------------

	/** 今天发生过的事（一条一行，换天时清空） */
	UPROPERTY(BlueprintReadOnly, Category = "Report")
	TArray<FString> TodayFeed;

	/** 睡醒后要弹的播报；GameMode 读完就清空 */
	UPROPERTY(BlueprintReadOnly, Category = "Report")
	FString PendingReport;

	/** 往当天事件流里塞一行 */
	void PushFeed(const FString& Line);

	/** 换天时调：把今天的事 + 名次变化拼成播报，清空事件流。必须在 DayIndex++ 之前调 */
	void ComposeMorningReport();

	/** 统一净资产：现金 + 黄金按当前实收黑市价 + 工艺品账面 - 负债。 */
	int64 GetMyAssetTotal() const;

	/** 第 Index 个模拟对手的同口径净资产。 */
	int64 GetRivalAssetTotal(int32 Index) const;

	/** 构造单人最终账本（槽位0本人；其他为模拟对手），必须在折现扣债之前调用。 */
	TArray<FStudyFinalStanding> BuildAssetStandings() const;

	/** 我现在第几名（1 起） */
	int32 GetMyRank() const;

	/** 上一次收工时我第几名（0 = 还没播过） */
	UPROPERTY(BlueprintReadOnly, Category = "Report")
	int32 RankYesterday = 0;

	/** 正规买家第一次交货不抽检（PRD 新手保护） */
	UPROPERTY(BlueprintReadOnly, Category = "Market")
	bool bBuyerFirstPass = true;

	/** 今天被正规买家抽到过：本次窗口不再收你的货 */
	UPROPERTY(BlueprintReadOnly, Category = "Market")
	bool bBuyerRejectedToday = false;

	/** 换天/首次进入时刷货架（ShelfDay == DayIndex 时直接返回） */
	void RefillShelfIfNeeded();

	/** 品类名（日志/UI 用） */
	static FString GetCategoryName(int32 Category);

	/**
	 * 生成一张货架（纯函数，不依赖世界；测试走同一个入口）。
	 * MarketRate = 当天黑市基础价 —— 货架的卖价是按它算的，所以必须先定金价、再刷货架。
	 */
	static void GenerateShelf(int32 InDay, int32 Seed, TArray<FShelfSlot>& OutShelf, float MarketRate = 0.65f);

	/** 一件货的真实可变现（按正规全价算）——真金白银卖出去用的就是这个 */
	static int32 GetRealValue(const FHandicraftItem& Item);

	/**
	 * 一件货的「账面资产」（Tab / 每日播报用）。
	 * 和 GetRealValue 的区别：**没鉴定过就按黑商报的含金量估**，鉴定过才按真实。
	 * 为什么：你手里只有黑商那个数字，用真实值会让播报替你"免费鉴宝"。
	 */
	static int32 GetCraftAssetValue(const FHandicraftItem& Item);

	/** 一堆工艺品的账面资产合计（对手资产、背包估值用） */
	static int32 SumCraftValue(const TArray<FHandicraftItem>& Items);

	// ---------------- 模拟对手（AI 矿工） ----------------

	UPROPERTY(BlueprintReadOnly, Category = "Rivals")
	TArray<FRivalState> Rivals;

	/** 对手自己的时钟（秒）。只在这局开始后走 */
	UPROPERTY(BlueprintReadOnly, Category = "Rivals")
	float RivalClock = 0.f;

	/** 上一次同步的开采次数是哪一天（换天时把 RightsToday 清零） */
	UPROPERTY(BlueprintReadOnly, Category = "Rivals")
	int32 RivalLastDay = 1;

	/**
	 * 黑市价乘数。任何人（玩家或对手）向黑市大量抛售都会把它砸下来，
	 * 然后随时间慢慢恢复。1.0 = 原价。
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Market")
	float BlackMarketMultiplier = 1.f;

	/** 新建三个对手，并给它们不同的出发时间（不会同时动） */
	void InitRivals();

	/** 每帧推进：换天重置、黑市价恢复、到点让对手行动。由 GameMode 调 */
	void TickRivals(float DeltaSeconds);

	/** 让某个对手做一次行动。返回 true = 这次真的做成了什么（调用方据此决定要不要重排时间） */
	bool StepRivalAction(FRivalState& R);

	/**
	 * 对手把手上的黄金出手。
	 * 独眼只走黑市；铁头和疤脸等正规买家的窗口（双数天），
	 * 而且要从玩家那个共享池子里抢 —— 抢不到又缺钱时，只能去黑市贱卖。
	 */
	void SellRivalStash(FRivalState& R);

	/** 对手手头宽裕时先还债（日息 10%，拖着比亏本还狠） */
	void RivalRepayIfAble(FRivalState& R);

	/**
	 * 玩家提前睡觉、跳过今天剩下的白天时调用：把这段时间里对手本该做的事补上。
	 * 不补的话，"睡觉跳天"会把对手的时间冻结 —— 那是免费的时间机器。
	 */
	void CatchUpRivals(float ElapsedGameMinutes);

	/** 抛售 Grams 克：把黑市价砸下去一点（有地板） */
	void ApplyBlackMarketDump(float Grams);

	// ---------------- 常量 ----------------

	/** 一天从几点开始（8:00） */
	static constexpr float DayStartMinutes = StudyRules::DayStartMinutes;

	/** 白天结束（20:00）。到点后时间停住，玩家必须去床上睡。
	 *  8:00 → 20:00 = 12 小时；配合 RealSecondsPerGameHour = 60，正好 12 真实分钟。 */
	static constexpr float DayEndMinutes = StudyRules::DayEndMinutes;

	/** 每天最多买几次开采权 */
	static constexpr int32 MaxMineRightsPerDay = StudyRules::MaxMineRightsPerDay;

	/** 1 游戏小时 = 多少真实秒（60 → 1 真实秒 = 1 游戏分钟） */
	static constexpr float RealSecondsPerGameHour = StudyRules::RealSecondsPerGameHour;

	/** 一局总共几天（PRD §2.3：一季 12 个游戏日） */
	static constexpr int32 TotalDays = StudyRules::TotalDays;

	/** 一次开采能挖多久（真实秒） */
	static constexpr float MineDurationSeconds = StudyRules::MineDurationSeconds;

	/** 开局启动资金（币）。够买一次开采权，之后要靠卖金赚 */
	static constexpr int32 StartingCash = StudyRules::StartingCash;

	/** 正规买家一季总共能收多少克足金（PRD §2.9：全场共享池子，先到先得） */
	static constexpr float BuyerQuotaPerSeason = StudyRules::InitialBuyerQuotaGrams;

	/** 池子不足这个数时，下一个窗口补到它（避免季末只剩碎额度、窗口形同虚设） */
	static constexpr float BuyerQuotaMinPerWindow = StudyRules::BuyerQuotaMinPerWindow;

	/** 20:00 还在矿洞里，向导来接你的路费 */
	static constexpr int32 LatePickupFee = StudyRules::LateReturnFee;

	/**
	 * 黑市回收价的硬地板（币/克）。
	 * 四个人一季往市场里倒两千多克，砸价会长期钉在 0.60，
	 * 没有地板的话季末黑市只给 330 左右，挖矿这条主线就废了。
	 */
	static constexpr float MinFencePrice = 460.f;

	// ---------------- 操作 ----------------

	/** 重开一局：天数、时间、钱、金重全部重置 */
	void ResetRun();

	/** 睡觉：进入下一天。时间回到 8:00，今天购买次数清零 */
	void SleepToNextDay();

	/** 把时间钳制在 [8:00, 18:00] */
	void ClampClock();

	/** 当前时间是不是已经到 18:00 */
	bool IsDayOver() const { return ClockMinutes >= DayEndMinutes - 0.01f; }

	/** 现在是第几天（1 起） */
	int32 GetDayIndex() const { return DayIndex; }

	/**
	 * 切关卡之前调用：把玩家【背包里还没交的】黄金收进 StashedGoldGrams。
	 * 不这么做的话，没去暂存点就跑的人会一点都带不回来。
	 */
	static void CollectCarriedGoldFromPlayers(UWorld* World);
};

// Fill out your copyright notice in the Description page of Project Settings.


#include "studyGameInstance.h"
#include "StudyEconomy.h"
#include "StudyDailyReport.h"
#include "StudyAssetRanking.h"
#include "studyCharacter.h"
#include "studyGameState.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/ConfigCacheIni.h"
#include "StudyPlayerIdentity.h"

namespace
{
	constexpr const TCHAR* PlayerIdentitySection = TEXT("Study.PlayerIdentity");
	constexpr const TCHAR* LocalSettingsSection = TEXT("Study.LocalSettings");
}

void UstudyGameInstance::Init()
{
	Super::Init();
	if (!GConfig) { return; }
	GConfig->GetString(PlayerIdentitySection, TEXT("Name"), LocalPlayerName, GGameUserSettingsIni);
	int32 ColorIndex = 0;
	GConfig->GetInt(PlayerIdentitySection, TEXT("Color"), ColorIndex, GGameUserSettingsIni);
	LocalPlayerName = StudyPlayerIdentity::SanitizeName(LocalPlayerName);
	LocalNameColorIndex = StudyPlayerIdentity::SanitizeColor(ColorIndex);
	float SavedLight = 1.f;
	GConfig->GetFloat(LocalSettingsSection, TEXT("HeadLightScale"), SavedLight, GGameUserSettingsIni);
	HeadLightScale = FMath::Clamp(FMath::IsFinite(SavedLight) ? SavedLight : 1.f, 0.f, MaxHeadLightScale);

	float SavedMouseSensitivity = 1.f;
	GConfig->GetFloat(LocalSettingsSection, TEXT("MouseLookSensitivity"), SavedMouseSensitivity, GGameUserSettingsIni);
	MouseLookSensitivity = FMath::Clamp(FMath::IsFinite(SavedMouseSensitivity) ? SavedMouseSensitivity : 1.f,
		MinMouseLookSensitivity, MaxMouseLookSensitivity);
}

void UstudyGameInstance::Shutdown()
{
	SaveLocalSettings();
	Super::Shutdown();
}

void UstudyGameInstance::SetHeadLightSetting(float Value)
{
	const float NewValue = FMath::Clamp(FMath::IsFinite(Value) ? Value : 1.f, 0.f, MaxHeadLightScale);
	if (!FMath::IsNearlyEqual(HeadLightScale, NewValue))
	{
		HeadLightScale = NewValue;
		bHeadLightSettingDirty = true;
	}
}

void UstudyGameInstance::SetMouseLookSensitivity(float Value)
{
	const float NewValue = FMath::Clamp(FMath::IsFinite(Value) ? Value : 1.f,
		MinMouseLookSensitivity, MaxMouseLookSensitivity);
	if (!FMath::IsNearlyEqual(MouseLookSensitivity, NewValue))
	{
		MouseLookSensitivity = NewValue;
		bMouseLookSensitivityDirty = true;
	}
}

void UstudyGameInstance::SaveLocalSettings()
{
	if ((!bHeadLightSettingDirty && !bMouseLookSensitivityDirty) || !GConfig) { return; }
	if (bHeadLightSettingDirty)
	{
		GConfig->SetFloat(LocalSettingsSection, TEXT("HeadLightScale"), HeadLightScale, GGameUserSettingsIni);
	}
	if (bMouseLookSensitivityDirty)
	{
		GConfig->SetFloat(LocalSettingsSection, TEXT("MouseLookSensitivity"), MouseLookSensitivity, GGameUserSettingsIni);
	}
	GConfig->Flush(false, GGameUserSettingsIni);
	bHeadLightSettingDirty = false;
	bMouseLookSensitivityDirty = false;
}

void UstudyGameInstance::SavePlayerIdentity(const FString& Name, int32 ColorIndex)
{
	LocalPlayerName = StudyPlayerIdentity::SanitizeName(Name);
	LocalNameColorIndex = StudyPlayerIdentity::SanitizeColor(ColorIndex);
	if (!GConfig) { return; }
	GConfig->SetString(PlayerIdentitySection, TEXT("Name"), *LocalPlayerName, GGameUserSettingsIni);
	GConfig->SetInt(PlayerIdentitySection, TEXT("Color"), LocalNameColorIndex, GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
}

void UstudyGameInstance::ResetRun()
{
	bStandaloneHeadLightOn = false;
	DayIndex = 1;
	MiningToolLevel = StudyRules::StartingMiningToolLevel;
	ClockMinutes = DayStartMinutes;
	RightsBoughtToday = 0;
	MineTimeLeft = 0.f;
	MineStopClockMinutes = 0.f;
	Cash = StartingCash;
	GoldGrams = 0.f;
	StashedGoldGrams = 0.f;
	BuyerQuotaGrams = BuyerQuotaPerSeason;
	CampNoticeText.Reset();
	bRunFinished = false;

	// 重开一局 → 开场主菜单重新弹一次
	bMainMenuDone = false;
	bMultiplayerMode = false;
	M2RoomCode.Reset();
	bWaitingForHostJoin = false;
	bJoinFailedFallback = false;
	LastJoinError.Reset();

	// 掺假 / 播报相关状态
	FenceFavor = 60;
	FenceStrictness = 0.f;
	TodayFeed.Reset();
	PendingReport.Reset();
	RankYesterday = 0;
	bBuyerFirstPass = true;
	bBuyerRejectedToday = false;

	// 贷款的欠款也要清零（不然重开一局还背着上一局的债）
	LoanBalance = 0.f;
	BankLoanBalance = 0.f;

	// 赛季统计
	MyTrips = 0;
	UnloadCount = 0;
	RouletteProfit = 0;

	// 对手也要重新开局
	InitRivals();

	// 工艺品货架也重刷
	HandicraftBag.Reset();
	ShelfDay = 0;
	RefillShelfIfNeeded();

	UE_LOG(LogTemp, Log, TEXT("[Run] 新的一局开始（%d 天）"), TotalDays);
}

void UstudyGameInstance::SleepToNextDay()
{
	// 先补跑对手：你提前睡觉 = 放弃了今天剩下的白天，对手在这段时间里照样干活。
	// （放在播报之前，这样补出来的事件会出现在今天的简报里）
	const float SkippedDayMinutes = FMath::Max(DayEndMinutes - ClockMinutes, 0.f);
	CatchUpRivals(SkippedDayMinutes);

	// 黑社会的利息也在播报之前结算：这样早上那份简报里的"资产"已经扣掉新利息，
	// 简报的事件列表里也会有"利息 +X"这一条
	ApplyDailyInterest();

	// 先播报：这时候 DayIndex 还是"刚结束的那天"
	ComposeMorningReport();

	DayIndex++;
	ClockMinutes = DayStartMinutes;
	RightsBoughtToday = 0;

	// 正规买家的额度是"一季一个池子"，不是每天重刷：只减不增。
	// 唯一例外是池子见底（不足 300 g）时，窗口开的这天补到 300 ——
	// 否则季末会剩个几十克，窗口等于关着，玩家白等两天。
	if (DayIndex % 2 == 0 && BuyerQuotaGrams < BuyerQuotaMinPerWindow)
	{
		BuyerQuotaGrams = BuyerQuotaMinPerWindow;
	}
	bBuyerRejectedToday = false;
	RollDailyStrictness();

	// 昨天的抛售后遗症不带过夜：新的一天，黑市从满价重新开始。
	// 为什么必须这么做：四个人一季往市场里倒两千多克，按 0.004/g 的砸价、
	// 0.0012/秒 的回血算，抛售永远比回血快一点，黑市价会常年钉在 0.60 的地板上 ——
	// 那玩家看到的就永远是一个常数，"卖多了会掉价"这件事根本体现不出来。
	BlackMarketMultiplier = 1.f;

	UE_LOG(LogTemp, Log, TEXT("[Run] 睡到第 %d 天 08:00（黑商严格度 %.2f，补跑 %.0f 游戏分钟，黑市价归满）"),
		DayIndex, FenceStrictness, SkippedDayMinutes);
}

void UstudyGameInstance::ClampClock()
{
	ClockMinutes = FMath::Clamp(ClockMinutes, DayStartMinutes, DayEndMinutes);
}

void UstudyGameInstance::CollectCarriedGoldFromPlayers(UWorld* World)
{
	if (!World)
	{
		return;
	}

	UstudyGameInstance* GI = Cast<UstudyGameInstance>(World->GetGameInstance());
	if (!GI)
	{
		return;
	}

	// 单机：只处理 0 号玩家
	AstudyCharacter* Character = Cast<AstudyCharacter>(UGameplayStatics::GetPlayerCharacter(World, 0));
	if (!Character)
	{
		return;
	}

	const float Carried = Character->GetCarriedGoldGrams();
	if (Carried <= 0.f)
	{
		return;
	}

	GI->StashedGoldGrams += Carried;
	Character->UnloadAll();		// 清空背包（不然数值会重复计）

	UE_LOG(LogTemp, Log, TEXT("[Stash] 离开矿洞：背包里的 %.1f g 一并带走，累计 %.1f g"),
		Carried, GI->StashedGoldGrams);
}

void UstudyGameInstance::InitRivals()
{
	Rivals.Reset();
	RivalClock = 0.f;
	RivalLastDay = DayIndex;
	BlackMarketMultiplier = 1.f;
	BlackMarketDailyRate = FMath::FRandRange(0.55f, 0.75f);

	// 三个对手：名字 / 性格 / 起始现金
	struct FRivalSeed { const TCHAR* Name; int32 Style; int32 Cash; };
	const FRivalSeed Seeds[] =
	{
		{ TEXT("铁头"), 0, 5000 },	// 稳：卖正规买家，产出平稳
		{ TEXT("独眼"), 1, 4000 },	// 赌：卖黑市，产出波动最大
		{ TEXT("疤脸"), 2, 6000 },	// 囤：攒够一堆再卖
	};

	for (int32 i = 0; i < UE_ARRAY_COUNT(Seeds); ++i)
	{
		FRivalState R;
		R.Name = Seeds[i].Name;
		R.Style = Seeds[i].Style;
		R.Cash = Seeds[i].Cash;
		// 第一次行动时间故意错开：不会三个一起动
		R.NextActionAt = FMath::FRandRange(8.f, 40.f) + i * 15.f;
		Rivals.Add(R);
	}

	UE_LOG(LogTemp, Log, TEXT("[Rival] 三个对手已就位"));
}

void UstudyGameInstance::ApplyBlackMarketDump(float Grams)
{
	if (Grams <= 0.f)
	{
		return;
	}

	// 卖 15 g → 价格 -3%；地板 60%，防止几个人一起砸到底
	// （v3.24 从 0.004 降到 0.002：四个人一季往市场里倒两千多克，
	//   原来那个速率让抛售永远快过回血，价格常年钉在地板上。）
	BlackMarketMultiplier = StudyRules::MarketMultiplierAfterSale(BlackMarketMultiplier, Grams);
}

void UstudyGameInstance::TickRivals(float DeltaSeconds)
{
	if (!bRunStarted || bRunFinished || Rivals.Num() == 0)
	{
		return;
	}

	// 换天：开采次数清零
	if (DayIndex != RivalLastDay)
	{
		RivalLastDay = DayIndex;
		for (FRivalState& R : Rivals)
		{
			R.RightsToday = 0;
		}
	}

	// 关键：对手的时钟跑【游戏分钟】，不是真实秒。
	// 以前是 RivalClock += DeltaSeconds（真实秒），于是"玩家睡觉跳天"时真实时间只过去 1.5 秒，
	// 对手一整天一次也动不了 —— 睡觉变成了白嫖一天的时间机器。
	const float GameMinutesPerSecond =
		60.f / FMath::Max(RealSecondsPerGameHour, 1.f);
	RivalClock += DeltaSeconds * GameMinutesPerSecond;

	// 黑市价随时间恢复（每秒 0.0012 → 跌 6% 大约 50 秒回满）
	BlackMarketMultiplier = StudyRules::MarketMultiplierAfterRecovery(BlackMarketMultiplier, DeltaSeconds);

	for (int32 i = 0; i < Rivals.Num(); ++i)
	{
		FRivalState& R = Rivals[i];
		if (RivalClock < R.NextActionAt)
		{
			continue;
		}

		if (!StepRivalAction(R))
		{
			// 什么都没做成（没钱/没货），过一会儿再看
			R.NextActionAt = RivalClock + FMath::FRandRange(30.f, 60.f);
		}
	}
}

bool UstudyGameInstance::StepRivalAction(FRivalState& R)
{
	if (!Shelf.Num() && R.Handicraft.Num() == 0 && R.Cash < 1600)
	{
		// 完全没有可做的事：留给调用方去设置等待时间
		return false;
	}

	// ---- 路径零：25% 概率先去柜台看看（抢货） ----
	// 关键：他真的掏钱买，而且只花得起自己现金的 40%。
	// 开局现金 4~6 千，柜台上动辄几万的东西他根本不会碰 —— 不会出现
	// "刚开局就有人把 500 g 的金像抱走"这种乱套的事。
	if (FMath::FRand() < 0.25f && Shelf.Num() > 0)
	{
		const int32 Budget = FMath::RoundToInt(R.Cash * 0.4f);

		TArray<int32> Pickable;
		for (int32 s = 0; s < Shelf.Num(); ++s)
		{
			if (Shelf[s].bSold)
			{
				continue;
			}
			if (Shelf[s].Item.Price > Budget)
			{
				continue;			// 买不起，看看就走
			}

			const float Grams = Shelf[s].Item.NominalGrams;
			if (R.Style == 0 && Grams > 60.f) { continue; }		// 铁头：只买便宜货
			// 疤脸：只买大件。阈值原来是 250 g，但 v3.21 把工艺品标称重量整体 ÷4 之后，
			// 最重的金像才 62~150 g —— 250 这个数让他一辈子买不到东西，等于这条支线死了。
			if (R.Style == 2 && Grams < 60.f) { continue; }
			Pickable.Add(s);
		}

		if (Pickable.Num() > 0)
		{
			const int32 Choice = Pickable[FMath::RandRange(0, Pickable.Num() - 1)];
			FShelfSlot& Bought = Shelf[Choice];

			R.Cash -= Bought.Item.Price;
			Bought.bSold = true;
			Bought.BuyerName = R.Name;

			// 买到的货压在他手上，算进资产（卖出去才变成现金，见下面"手头紧"那条）
			R.Handicraft.Add(Bought.Item);

			UE_LOG(LogTemp, Log, TEXT("[Shelf] %s 花了 %d 币买走 %s（现金剩 %d，手上工艺品 %d 件）"),
				*R.Name, Bought.Item.Price,
				*UstudyGameInstance::GetCategoryName(Bought.Item.Category),
				R.Cash, R.Handicraft.Num());

			PushFeed(FString::Printf(TEXT("%s 花 %d 币把%s抱走了"),
				*R.Name, Bought.Item.Price,
				*UstudyGameInstance::GetCategoryName(Bought.Item.Category)));

			R.NextActionAt = RivalClock + FMath::FRandRange(60.f, 150.f);
			return true;
		}
	}

	// ---- 路径零半：手头紧了就把压着的工艺品卖给正规买家（必验，按真实价值给钱） ----
	if (R.Cash < 3000 && R.Handicraft.Num() > 0)
	{
		const FHandicraftItem SoldIt = R.Handicraft[0];
		const int32 Earned = UstudyGameInstance::GetRealValue(SoldIt);

		R.Cash += Earned;
		R.Handicraft.RemoveAt(0);

		UE_LOG(LogTemp, Log, TEXT("[Rival] %s 把 %s 卖给正规买家 → %d 币（现金 %d）"),
			*R.Name, *UstudyGameInstance::GetCategoryName(SoldIt.Category), Earned, R.Cash);

		PushFeed(FString::Printf(TEXT("%s 把%s出手了"), *R.Name,
			*UstudyGameInstance::GetCategoryName(SoldIt.Category)));

		R.NextActionAt = RivalClock + FMath::FRandRange(40.f, 90.f);
		return true;
	}

	// ---- 路径一：赌工艺品（小概率，现金够才赌；PRD 2.9 第一天就开门） ----
	if (R.Cash >= 1600 && FMath::FRand() < 0.12f)
	{
		const float Stake = 1500.f;
		R.Cash -= static_cast<int32>(Stake);
		// 55% 是真金：赚 80%；否则本金打水漂
		if (FMath::FRand() < 0.55f)
		{
			R.Cash += static_cast<int32>(Stake * 1.8f);
		}
		R.NextActionAt = RivalClock + FMath::FRandRange(90.f, 200.f);
		return true;
	}

	// ---- 路径一·五：去轮盘赌一把（负 EV，但能制造波动，也给播报添戏） ----
	if (R.Cash >= 2000 && FMath::FRand() < 0.12f)
	{
		// 下注比例按性格：铁头 10%（保守）/ 独眼 30%（赌徒）/ 疤脸 15%
		const float Frac = (R.Style == 1) ? 0.30f : (R.Style == 2 ? 0.15f : 0.10f);
		const int32 Bet = FMath::Clamp(FMath::RoundToInt(R.Cash * Frac), 200, 5000);

		// 押什么：独眼偶尔押绿（博 20 倍），另外两个只押红黑
		const int32 Color = (R.Style == 1 && FMath::FRand() < 0.25f) ? 2 : FMath::RandRange(0, 1);

		const int32 Pocket = RollRoulettePocket();
		const int32 PocketColor = RouletteColorOf(Pocket);

		R.Cash -= Bet;
		R.RoulettePlays++;

		int32 Won = 0;
		if (PocketColor == Color)
		{
			Won = Bet * (Color == 2 ? RouletteGreenMultiplier : 2);
			R.Cash += Won;
		}

		R.RouletteProfit += (Won - Bet);

		PushFeed(Won > 0
			? FString::Printf(TEXT("%s 在轮盘押%s %d 币，中了 %d 币"), *R.Name, *RouletteColorText(Color), Bet, Won)
			: FString::Printf(TEXT("%s 在轮盘押%s %d 币，输了"), *R.Name, *RouletteColorText(Color), Bet));

		UE_LOG(LogTemp, Log, TEXT("[Rival] %s 轮盘押%s %d → 摇出 %d（%s）%s %d 币"),
			*R.Name, *RouletteColorText(Color), Bet, Pocket, *RouletteColorText(PocketColor),
			Won > 0 ? TEXT("中") : TEXT("没中"), Won > 0 ? Won : Bet);

		R.NextActionAt = RivalClock + FMath::FRandRange(40.f, 120.f);
		return true;
	}

	// ---- 路径二：买开采权 → 下矿 → 卖 ----
	const int32 RightPrice = 4000;
	if (R.RightsToday < MaxMineRightsPerDay && R.Cash >= RightPrice)
	{
		R.Cash -= RightPrice;
		R.RightsToday++;
		R.TripsDone++;

		// 一次下矿的产量（按性格给不同区间）
		// v3.24：整体上调到"一季 500~700 g"，玩家一季约 1500~2200 g，
		// 这样他们靠 100% 的正规价才追得上玩家的量，排行榜才有压力。
		float Gained = 0.f;
		switch (R.Style)
		{
		case 1:  Gained = FMath::FRandRange(22.f, 35.f);  break;	// 独眼：波动最大
		case 2:  Gained = FMath::FRandRange(26.f, 30.f);  break;	// 疤脸：偏高但慢
		default: Gained = FMath::FRandRange(25.f, 29.f);  break;	// 铁头：平稳
		}
		R.StashGrams += Gained;

		// 卖不卖、卖给谁、能不能抢到窗口，全在 SellRivalStash 里
		SellRivalStash(R);
		RivalRepayIfAble(R);

		// 下一次行动的间隔（性格不同）
		const float Gap = (R.Style == 1)
			? FMath::FRandRange(120.f, 200.f)
			: (R.Style == 2 ? FMath::FRandRange(220.f, 340.f) : FMath::FRandRange(200.f, 320.f));
		R.NextActionAt = RivalClock + Gap;
		return true;
	}

	// ---- 路径三：连开采权都买不起了，就看手上囤的货能不能变现 ----
	if (R.StashGrams > 0.01f)
	{
		const float Before = R.StashGrams;
		SellRivalStash(R);
		RivalRepayIfAble(R);
		if (R.StashGrams < Before - 0.01f)
		{
			R.NextActionAt = RivalClock + FMath::FRandRange(40.f, 120.f);
			return true;
		}
	}

	// ---- 路径四：货也卖不掉、钱又不够 —— 去找黑社会借 ----
	// 和玩家同一个黑社会、同一个日息、同一个额度上限。
	// 没有这一条，"抢不到窗口的人"就会卡死在原地（疤脸之前就是这么僵住的）。
	if (R.Cash < RightPrice && R.RightsToday < MaxMineRightsPerDay)
	{
		const int32 Room = LoanLimit - R.GetLoanOwed();
		const int32 Amount = FMath::Min(6000, Room);		// 够买一两趟开采权 + 一点周转
		if (Amount >= 1000)
		{
			R.Cash += Amount;
			R.LoanBalance += static_cast<float>(Amount);

			UE_LOG(LogTemp, Log, TEXT("[Rival] %s 找黑社会借了 %d 币（现在欠 %d）→ 现金 %d"),
				*R.Name, Amount, R.GetLoanOwed(), R.Cash);
			PushFeed(FString::Printf(TEXT("%s 找黑社会借了 %d 币"), *R.Name, Amount));

			R.NextActionAt = RivalClock + FMath::FRandRange(60.f, 140.f);
			return true;
		}
	}

	// 什么都不成（没钱、没货，或者窗口还没开），等一会儿再说
	return false;
}

void UstudyGameInstance::RivalRepayIfAble(FRivalState& R)
{
	// 日息 10% 拖着不还，比亏本还狠 —— 所以手头一宽裕，他也会先还债。
	// 留 4000 现金当开采权的本钱，别把自己还成穷光蛋。
	if (R.LoanBalance <= 0.f || R.Cash <= 4000)
	{
		return;
	}

	const int32 Pay = FMath::Min(R.Cash - 4000, R.GetLoanOwed());
	if (Pay < 500)
	{
		return;
	}

	R.Cash -= Pay;
	R.LoanBalance = FMath::Max(0.f, R.LoanBalance - static_cast<float>(Pay));

	UE_LOG(LogTemp, Log, TEXT("[Rival] %s 还了 %d 币 → 还欠 %d，现金 %d"),
		*R.Name, Pay, R.GetLoanOwed(), R.Cash);
	PushFeed(FString::Printf(TEXT("%s 还了黑社会 %d 币"), *R.Name, Pay));
}

void UstudyGameInstance::SellRivalStash(FRivalState& R)
{
	if (R.StashGrams <= 0.01f)
	{
		return;
	}

	// ---- 独眼：只认黑市。不问窗口、不等价钱，卖了就砸 ----
	if (R.Style == 1)
	{
		const float Sold = R.StashGrams;
		// 他没有好感度系统，固定 0.65 折；同样受黑市硬地板约束（MinFencePrice）
		const float Unit = FMath::Max(650.f * BlackMarketMultiplier, MinFencePrice);
		R.Cash += FMath::RoundToInt(Sold * Unit);
		R.StashGrams = 0.f;
		ApplyBlackMarketDump(Sold);

		UE_LOG(LogTemp, Log, TEXT("[Rival] %s 卖了 %.1f g（黑市 %.0f 币/g）→ 现金 %d"),
			*R.Name, Sold, Unit, R.Cash);
		PushFeed(FString::Printf(TEXT("%s 卖了 %.1f g"), *R.Name, Sold));
		return;
	}

	// ---- 疤脸：非攒够一堆不出手 ----
	// 但"囤"有个前提：他还买得起开采权。否则会死锁 ——
	// stash 不到 40 g 不肯卖、又没钱下矿，就永远卡在原地，资产再也不动。
	// （实测：第 10 天起他的钱卡在 3 万上下，播报里一条他的消息都没有。）
	if (R.Style == 2 && R.StashGrams < 40.f && R.Cash >= 4000)
	{
		return;
	}

	// ---- 铁头/疤脸：等正规买家的窗口（双数天），而且和玩家抢同一个池子 ----
	// 谁先行动谁先舀 —— 所以他完全可能在你到柜台之前就把货交了。
	if ((DayIndex % 2 == 0) && BuyerQuotaGrams > 0.5f)
	{
		const float Sold = FMath::Min(R.StashGrams, BuyerQuotaGrams);
		BuyerQuotaGrams = FMath::Max(BuyerQuotaGrams - Sold, 0.f);
		R.StashGrams -= Sold;
		R.Cash += FMath::RoundToInt(Sold * 1000.f);

		// 卖给正规买家也一样砸黑市价 —— 这条对四个人是同一条规则。
		// 四条线一起往市场里倒金子，黑市价才会被真正压下去。
		ApplyBlackMarketDump(Sold);

		UE_LOG(LogTemp, Log, TEXT("[Rival] %s 抢在窗口交了 %.1f g（全额）→ 现金 %d，池子剩 %.1f g"),
			*R.Name, Sold, R.Cash, BuyerQuotaGrams);
		PushFeed(FString::Printf(TEXT("%s 抢先交给正规商人 %.0f g（正规商人的收购额还剩 %.0f g）"),
			*R.Name, Sold, BuyerQuotaGrams));
		return;
	}

	// 窗口没开、或者池子被别人舀空了。
	// 手上还有钱就继续囤着等下一个窗口；连开采权都买不起，才去黑市贱卖。
	if (R.Cash < 4000)		// 4000 = 路径二里的开采权价格
	{
		const float Sold = R.StashGrams;
		const float Unit = FMath::Max(650.f * BlackMarketMultiplier, MinFencePrice);
		R.Cash += FMath::RoundToInt(Sold * Unit);
		R.StashGrams = 0.f;
		ApplyBlackMarketDump(Sold);

		UE_LOG(LogTemp, Log, TEXT("[Rival] %s 等不到窗口，只能按黑市价卖 %.1f g（%.0f 币/g）→ 现金 %d"),
			*R.Name, Sold, Unit, R.Cash);
		PushFeed(FString::Printf(TEXT("%s 等不到窗口，把 %.0f g 贱卖了"), *R.Name, Sold));
	}
}

void UstudyGameInstance::CatchUpRivals(float ElapsedGameMinutes)
{
	if (ElapsedGameMinutes <= 1.f || Rivals.Num() == 0)
	{
		return;
	}

	// 玩家提前睡觉 = 放弃了今天剩下的白天。这段时间对手照样在干活，
	// 否则"睡觉跳天"就能把对手的时间冻结（还能白嫖货架和日价的刷新）。
	// 上限 8 次，和正常玩一天的行动次数同量级，防止睡觉刷出天文数字。
	constexpr int32 MaxActionsPerRival = 8;

	int32 TotalActions = 0;
	for (FRivalState& R : Rivals)
	{
		for (int32 n = 0; n < MaxActionsPerRival; ++n)
		{
			if (!StepRivalAction(R))
			{
				break;
			}
			++TotalActions;
		}
	}

	// 跳过的时间也要记进对手时钟，否则他们的节奏会一直落后
	RivalClock += ElapsedGameMinutes;

	// 新一天的第一次行动错开，别所有人同一帧一起动
	for (FRivalState& R : Rivals)
	{
		R.NextActionAt = FMath::Max(R.NextActionAt, RivalClock + FMath::FRandRange(10.f, 60.f));
	}

	UE_LOG(LogTemp, Log, TEXT("[Rival] 玩家跳过了 %.0f 游戏分钟，补跑 %d 次对手行动"),
		ElapsedGameMinutes, TotalActions);
}


// ==================== 工艺品 ====================

namespace
{
	/** 每个品类的标称金重区间 */
	struct FCategoryRange
	{
		const TCHAR* Name;
		float MinGrams;
		float MaxGrams;
	};

	const FCategoryRange GCategoryRanges[] =
	{
		// 【v3.21】整体 ÷4：原来金像是 250~600 g，一件卖 9 万多币，
		// 而玩家一天净赚 1~2 万 —— 8 件里 5 件整局都买不起，柜台等于只有 3 件。
		// 缩到 1/4 后：小件（金锁 3~10 g）第 1 天就买得起，大件（金像 62~150 g）天然
		// 留到第 2 天 —— 不需要再按天数硬锁，现金自己就是门槛。
		{ TEXT("金锁"),    3.f,  10.f },
		{ TEXT("金面具"),  5.f,  15.f },
		{ TEXT("金蛋"),    5.f,  15.f },
		{ TEXT("金蟾"),   12.f,  30.f },
		{ TEXT("金杯"),   15.f,  38.f },
		{ TEXT("金盾"),   20.f,  50.f },
		{ TEXT("金灯"),   20.f,  50.f },
		{ TEXT("金像"),   62.f, 150.f },
	};

	const TCHAR* GPitches[] =
	{
		TEXT("船上掉的货，不图钱"),
		TEXT("主家急用钱，抵给我的"),
		TEXT("上一任买家退货，我看着不像假的"),
		TEXT("拆了个旧教堂，顺手收的"),
		TEXT("别人拿来换酒钱的，我压了半个月"),
		TEXT("来路你别问，东西是真的"),
	};
}

FString UstudyGameInstance::GetCategoryName(int32 Category)
{
	if (Category < 0 || Category >= UE_ARRAY_COUNT(GCategoryRanges))
	{
		return TEXT("?");
	}
	return GCategoryRanges[Category].Name;
}

int32 UstudyGameInstance::GetRealValue(const FHandicraftItem& Item)
{
	// 正规渠道全价：标称金重 × 真实含金量 × 1000
	return FMath::RoundToInt(Item.NominalGrams * Item.RealPurity * 1000.f);
}

int32 UstudyGameInstance::GetCraftAssetValue(const FHandicraftItem& Item)
{
	// 账面口径：没鉴定过就只有黑商那句报价，按它估；鉴定过才用真实含金量
	const float Purity = Item.GetKnownPurity();
	return FMath::RoundToInt(Item.NominalGrams * Purity * 1000.f);
}

int32 UstudyGameInstance::SumCraftValue(const TArray<FHandicraftItem>& Items)
{
	int32 Total = 0;
	for (const FHandicraftItem& It : Items)
	{
		Total += GetCraftAssetValue(It);
	}
	return Total;
}

void UstudyGameInstance::GenerateShelf(int32 InDay, int32 Seed, TArray<FShelfSlot>& OutShelf, float MarketRate)
{
	OutShelf.Reset();

	// 固定种子（同一局同一天刷出同一张货架）
	// Unsigned mixing preserves existing solo seeds and avoids signed overflow for server-only random seeds.
	const uint32 MixedSeed = static_cast<uint32>(Seed) * 7919u + static_cast<uint32>(InDay) * 104729u + 1u;
	FRandomStream Rng(static_cast<int32>(MixedSeed));

	const int32 Count = UE_ARRAY_COUNT(GCategoryRanges);

	// ---- 1) 抽出 8 件的基础数据 ----
	float SumNominal = 0.f;
	float SumRealGrams = 0.f;

	OutShelf.SetNum(Count);
	for (int32 i = 0; i < Count; ++i)
	{
		FHandicraftItem& It = OutShelf[i].Item;
		It.Category = i;
		It.ItemId = InDay * 8 + i;
		It.NominalGrams = FMath::RoundToFloat(
			Rng.FRandRange(GCategoryRanges[i].MinGrams, GCategoryRanges[i].MaxGrams));

		// 真实含金量：55% 真金 / 28% 半真 / 17% 掺铜
		const float Roll = Rng.FRand();
		if (Roll < 0.55f)
		{
			It.RealPurity = Rng.FRandRange(0.88f, 1.00f);
		}
		else if (Roll < 0.83f)
		{
			It.RealPurity = Rng.FRandRange(0.45f, 0.80f);
		}
		else
		{
			It.RealPurity = Rng.FRandRange(0.02f, 0.35f);
		}

		It.SalesPitch = GPitches[Rng.RandRange(0, UE_ARRAY_COUNT(GPitches) - 1)];

		SumNominal += It.NominalGrams;
		SumRealGrams += It.RealPurity * It.NominalGrams;
	}

	// ---- 2) 真金配额：Σ(真实×标称) ≤ 0.52 × Σ标称 ----
	const float Quota = 0.52f * SumNominal;
	int32 Guard = 0;
	while (SumRealGrams > Quota && Guard++ < 200)
	{
		// 找当前"真实金重最大"的那件，往掺铜压
		int32 Worst = 0;
		float WorstGrams = -1.f;
		for (int32 i = 0; i < OutShelf.Num(); ++i)
		{
			const float G = OutShelf[i].Item.RealPurity * OutShelf[i].Item.NominalGrams;
			if (G > WorstGrams)
			{
				WorstGrams = G;
				Worst = i;
			}
		}

		FHandicraftItem& It = OutShelf[Worst].Item;
		const float OldGrams = It.RealPurity * It.NominalGrams;
		It.RealPurity = Rng.FRandRange(0.02f, 0.35f);
		SumRealGrams += (It.RealPurity * It.NominalGrams) - OldGrams;
	}

	// ---- 3) 黑商报价：主要往高了吹（他就是靠这个赚差价）----
	//    30% 照实说 / 10% 故意低报（捡漏位）/ 60% 吹 1.2~2.6 倍，上限 100%。
	//    为什么以前是 ±15% 双向：报价和"该卖多少钱"没关系，吹过头也没意义。
	//    现在报价直接决定卖价（见第 4 步），所以报价又必须"像那么回事"。
	for (FShelfSlot& Slot : OutShelf)
	{
		FHandicraftItem& It = Slot.Item;

		const float Roll = Rng.FRand();
		float Ratio = 1.f;
		if (Roll < 0.30f)
		{
			Ratio = 1.f;								// 老实报价
		}
		else if (Roll < 0.40f)
		{
			Ratio = Rng.FRandRange(0.75f, 1.0f);		// 低报：这件是漏
		}
		else
		{
			Ratio = Rng.FRandRange(1.20f, 2.60f);		// 吹
		}

		It.DeclaredPurity = FMath::Clamp(It.RealPurity * Ratio, 0.02f, 1.f);
	}

	// ---- 4) 买入价：报价 x 标称 x 金价 x 加价 ----
	//    玩家看到的价 = "他说的含金量"值多少钱，再加他一笔 5%~30% 的利润。
	//    这样价格和报价是自洽的（价 / 报价金价 ≈ 0.94），不会出现"报 60% 却卖得比 30% 还便宜"。
	for (FShelfSlot& Slot : OutShelf)
	{
		FHandicraftItem& It = Slot.Item;
		const float ClaimValue = It.NominalGrams * It.DeclaredPurity * 1000.f;
		It.Price = FMath::RoundToInt(ClaimValue * MarketRate * Rng.FRandRange(1.05f, 1.30f));
	}

	// ---- 5) 兜底：整架成本 ≥ 1.12 x 整架真实价值 ----
	//    只靠上面的随机加价，遇上"低报的漏特别多"的那天，全买下来转手卖给正规买家就净赚
	//    —— 那就成了无风险套利。这里统一放大，保证全买必亏（PRD D36）。
	//    放大的倍率通常是 0.9~1.3，对单件"看着贵不贵"影响很小，也不会泄露真实含金量。
	float SumRealValue = 0.f;
	float SumPrice = 0.f;
	for (const FShelfSlot& Slot : OutShelf)
	{
		SumRealValue += Slot.Item.NominalGrams * Slot.Item.RealPurity * 1000.f;
		SumPrice += static_cast<float>(Slot.Item.Price);
	}

	const float CostFloor = 1.12f * SumRealValue;
	if (SumPrice > 0.f && SumPrice < CostFloor)
	{
		const float Scale = CostFloor / SumPrice;
		for (FShelfSlot& Slot : OutShelf)
		{
			Slot.Item.Price = FMath::RoundToInt(Slot.Item.Price * Scale);
		}
	}

	// ---- 6) 清空买走状态 ----
	for (FShelfSlot& Slot : OutShelf)
	{
		Slot.bSold = false;
		Slot.BuyerName.Reset();
	}
}

void UstudyGameInstance::RefillShelfIfNeeded()
{
	if (Shelf.Num() > 0 && ShelfDay == DayIndex)
	{
		return;
	}

	// 先定今天的黑市基础价 —— 货架的卖价要按它算，顺序不能反
	BlackMarketDailyRate = FMath::FRandRange(0.55f, 0.75f);

	// 种子：同一天永远同一张货架（存档读档后也一致）
	const int32 Seed = DayIndex * 977 + 12345;
	GenerateShelf(DayIndex, Seed, Shelf, BlackMarketDailyRate);
	ShelfDay = DayIndex;

	UE_LOG(LogTemp, Log, TEXT("[Shelf] 第 %d 天的货架已生成（%d 件），黑市基础价 %.0f%%"),
		DayIndex, Shelf.Num(), BlackMarketDailyRate * 100.f);
}

// ==================== 掺假 / 好感度 / 播报 ====================

float UstudyGameInstance::GetFavorFactor() const
{
	return StudyRules::FenceTerms(FenceFavor).FavorFactor;
}

int32 UstudyGameInstance::GetFavorPercent() const
{
	return StudyRules::FenceTerms(FenceFavor).Percent;
}

FString UstudyGameInstance::GetFavorLabel() const
{
	return StudyRules::FenceTerms(FenceFavor).Label;
}

float UstudyGameInstance::GetFencePricePerGram() const
{
	return StudyRules::FencePricePerGram(BlackMarketDailyRate, BlackMarketMultiplier, FenceFavor);
}

float UstudyGameInstance::GetFenceFloorPrice() const
{
	return StudyRules::FenceTerms(FenceFavor).FloorPrice;
}

void UstudyGameInstance::RollDailyStrictness()
{
	// 第 1 天永不抽查（PRD 新手保护）
	FenceStrictness = (DayIndex <= 1) ? 0.f : FMath::FRandRange(0.05f, 1.f);
}

FString UstudyGameInstance::GetStrictnessHint() const
{
	return StudyEconomy::StrictnessHint(FenceStrictness);
}

FString UstudyGameInstance::GetFenceMoodLine() const
{
	return StudyEconomy::FenceMoodLine(GetFencePricePerGram());
}

float UstudyGameInstance::GetAdulterationCatchChance(float BrassGrams) const
{
	return GetAdulterationCatchChanceEx(GoldGrams, BrassGrams);
}

float UstudyGameInstance::GetAdulterationCatchChanceEx(float SellGrams, float BrassGrams) const
{
	return StudyEconomy::AdulterationCatchChance(SellGrams, BrassGrams, FenceStrictness);
}

FString UstudyGameInstance::GetAdulterationHint(float BrassGrams) const
{
	return GetAdulterationHintEx(GoldGrams, BrassGrams);
}

FString UstudyGameInstance::GetAdulterationHintEx(float SellGrams, float BrassGrams) const
{
	return StudyEconomy::AdulterationHint(SellGrams, BrassGrams, FenceStrictness);
}

void UstudyGameInstance::PushFeed(const FString& Line)
{
	if (Line.IsEmpty())
	{
		return;
	}

	// 一天最多留 12 条，免得刷屏
	if (TodayFeed.Num() < 12)
	{
		TodayFeed.Add(Line);
	}
}

TArray<FStudyFinalStanding> UstudyGameInstance::BuildAssetStandings() const
{
	float CarriedGrams = 0.f;
	if (const UWorld* W = GetWorld())
	{
		if (const APlayerController* PC = W->GetFirstPlayerController())
		{
			if (const AstudyCharacter* C = Cast<AstudyCharacter>(PC->GetPawn()))
			{
				CarriedGrams = C->GetCarriedGoldGrams();
			}
		}
	}
	TArray<FStudyFinalStanding> Rows;
	Rows.Add(StudyAssetRanking::MakeStanding(0, TEXT("你"), Cash, GoldGrams, StashedGoldGrams,
		CarriedGrams, SumCraftValue(HandicraftBag), LoanBalance + BankLoanBalance, GetFencePricePerGram()));
	// Simulated rivals have no separate goodwill field; use the shared default goodwill.
	const float RivalFencePrice = StudyRules::FencePricePerGram(BlackMarketDailyRate, BlackMarketMultiplier, 60);
	for (int32 i = 0; i < Rivals.Num(); ++i)
	{
		const FRivalState& R = Rivals[i];
		Rows.Add(StudyAssetRanking::MakeStanding(i + 1, R.Name, R.Cash, R.StashGrams, 0.f, 0.f,
			SumCraftValue(R.Handicraft), R.LoanBalance, RivalFencePrice));
	}
	StudyAssetRanking::SortAndRank(Rows);
	const int32 ChampionCount = Rows.FilterByPredicate([](const FStudyFinalStanding& Row) { return Row.Rank == 1; }).Num();
	for (FStudyFinalStanding& Row : Rows)
	{
		if (Row.Rank == 1) { Row.Title = ChampionCount > 1 ? TEXT("并列本季第一") : TEXT("本季第一"); }
	}
	// Preserve the original solo settlement's honorary titles as descriptive extras.
	auto GiveLeaderTitle = [&Rows](auto Getter, const TCHAR* Title)
	{
		FStudyFinalStanding* Best = nullptr;
		int64 BestValue = 0;
		for (FStudyFinalStanding& Row : Rows)
		{
			if (!Row.Title.IsEmpty()) { continue; }
			const int64 Value = Getter(Row);
			if (Value > BestValue) { Best = &Row; BestValue = Value; }
		}
		if (Best) { Best->Title = Title; }
	};
	GiveLeaderTitle([this](const FStudyFinalStanding& E) { return E.SlotIndex == 0 ? MyTrips : Rivals[E.SlotIndex - 1].TripsDone; }, TEXT("挖得最多的那个"));
	GiveLeaderTitle([this](const FStudyFinalStanding& E) { return E.SlotIndex == 0 ? HandicraftBag.Num() : Rivals[E.SlotIndex - 1].Handicraft.Num(); }, TEXT("柜台前的捡漏王"));
	GiveLeaderTitle([](const FStudyFinalStanding& E) { return E.Cash; }, TEXT("现金最多的那个"));
	GiveLeaderTitle([this](const FStudyFinalStanding& E)
	{
		const int32 Profit = E.SlotIndex == 0 ? RouletteProfit : Rivals[E.SlotIndex - 1].RouletteProfit;
		return Profit >= 3000 ? Profit : 0;
	}, TEXT("赌桌上的赢家"));
	for (FStudyFinalStanding& Row : Rows)
	{
		if (!Row.Title.IsEmpty()) { continue; }
		if (Row.SlotIndex == 0)
		{
			Row.Title = Row.LoanDebt > 0 ? TEXT("债台高筑") : FenceFavor >= 80 ? TEXT("黑市的老主顾") : TEXT("坚持到最后的人");
		}
		else
		{
			switch (Rivals[Row.SlotIndex - 1].Style)
			{
			case 0: Row.Title = TEXT("只买便宜货的铁头"); break;
			case 1: Row.Title = TEXT("敢下注的独眼"); break;
			case 2: Row.Title = TEXT("囤大件的疤脸"); break;
			default: Row.Title = TEXT("陪跑到最后"); break;
			}
		}
	}
	return Rows;
}

int64 UstudyGameInstance::GetMyAssetTotal() const
{
	const TArray<FStudyFinalStanding> Rows = BuildAssetStandings();
	const FStudyFinalStanding* Row = Rows.FindByPredicate([](const FStudyFinalStanding& E) { return E.SlotIndex == 0; });
	return Row ? Row->NetAssets : 0;
}

// ==================== 轮盘（玩家和 AI 共用同一套规则） ====================

int32 UstudyGameInstance::RouletteColorOf(int32 Pocket)
{
	return static_cast<int32>(StudyRouletteColorOf(Pocket));
}

int32 UstudyGameInstance::RollRoulettePocket()
{
	return StudyRules::RollRoulettePocket();
}

FString UstudyGameInstance::RouletteColorText(int32 Color)
{
	return Color >= 0 && Color <= 2 ? StudyRouletteColorName(static_cast<EStudyRouletteColor>(Color)) : TEXT("？");
}

// ==================== 黑社会的放数 ====================

bool UstudyGameInstance::TakeLoan(int32 Amount, bool bBank)
{
	const StudyRules::FLoanTerms Terms = StudyRules::LoanTerms(bBank);
	float& Balance = bBank ? BankLoanBalance : LoanBalance;
	if (IsDayOver() || !StudyRules::TryBorrowLoan(Cash, Balance, Amount, Terms.Limit)) { return false; }
	PushFeed(FString::Printf(TEXT("你向%s借了 %d 币"), Terms.Lender, Amount));
	return true;
}

bool UstudyGameInstance::RepayLoan(int32 Amount, bool bBank)
{
	if (IsDayOver()) { return false; }
	const int32 Pay = StudyRules::TryRepayLoan(Cash, bBank ? BankLoanBalance : LoanBalance, Amount);
	if (Pay <= 0) { return false; }
	PushFeed(FString::Printf(TEXT("你向%s还了 %d 币"), StudyRules::LoanTerms(bBank).Lender, Pay));
	return true;
}

void UstudyGameInstance::ApplyDailyInterest()
{
	// 对手的债先滚（他们不看播报，所以只记日志）
	for (FRivalState& R : Rivals)
	{
		if (R.LoanBalance <= 0.f)
		{
			continue;
		}
		const int32 Before = R.GetLoanOwed();
		R.LoanBalance *= (1.f + LoanDailyRate);
		UE_LOG(LogTemp, Log, TEXT("[Rival] %s 的利息 +%d → 欠款 %d"),
			*R.Name, R.GetLoanOwed() - Before, R.GetLoanOwed());
	}

	for (bool bBank : {false, true})
	{
		if (!HasLoan(bBank)) { continue; }
		const StudyRules::FLoanTerms Terms = StudyRules::LoanTerms(bBank);
		const int32 Before = GetLoanOwed(bBank);
		float& Balance = bBank ? BankLoanBalance : LoanBalance;
		Balance *= 1.f + Terms.DailyRate;
		PushFeed(FString::Printf(TEXT("%s利息 +%d 币，现欠 %d 币"), Terms.Lender, GetLoanOwed(bBank) - Before, GetLoanOwed(bBank)));
	}
}

int64 UstudyGameInstance::GetRivalAssetTotal(int32 Index) const
{
	if (!Rivals.IsValidIndex(Index)) { return 0; }
	const TArray<FStudyFinalStanding> Rows = BuildAssetStandings();
	const FStudyFinalStanding* Row = Rows.FindByPredicate([Index](const FStudyFinalStanding& E) { return E.SlotIndex == Index + 1; });
	return Row ? Row->NetAssets : 0;
}

int32 UstudyGameInstance::GetMyRank() const
{
	const TArray<FStudyFinalStanding> Rows = BuildAssetStandings();
	const FStudyFinalStanding* Row = Rows.FindByPredicate([](const FStudyFinalStanding& E) { return E.SlotIndex == 0; });
	return Row ? Row->Rank : 1;
}

void UstudyGameInstance::ComposeMorningReport()
{
	const int32 FinishedDay = DayIndex;
	const int32 MyRank = GetMyRank();

	// 保留单机原有事件上限、次日提示及排名口径；只复用正文排版。
	const int32 MaxLines = 12;
	TArray<FString> VisibleEvents = TodayFeed;
	const int32 Omitted = FMath::Max(0, VisibleEvents.Num() - MaxLines);
	VisibleEvents.SetNum(FMath::Min(VisibleEvents.Num(), MaxLines));

	FString TodayOutlook;
	const int32 Today = FinishedDay + 1;
	if (Today <= TotalDays)
	{
		TodayOutlook = FString::Printf(TEXT("\n今天（第 %d 天）："), Today);
		TodayOutlook += (Today % 2 == 0)
			? FString::Printf(TEXT("正规商人开窗口，收购额还剩 %d g；黑市换新货"),
				FMath::RoundToInt(FMath::Max(BuyerQuotaGrams, BuyerQuotaMinPerWindow)))
			: FString(TEXT("黑市换新货；正规商人明天才来"));
	}
	else
	{
		TodayOutlook = TEXT("\n今天是最后一天了。");
	}
	const FString Body = StudyDailyReport::Compose(FinishedDay, VisibleEvents, Omitted, GetMyAssetTotal(),
		MyRank, RankYesterday, LoanBalance, BankLoanBalance, TodayOutlook);

	PendingReport = Body;
	TodayFeed.Reset();
	RankYesterday = MyRank;

	UE_LOG(LogTemp, Log, TEXT("[Report] 第 %d 天收工，我的名次 %d，播报 %d 字"),
		FinishedDay, MyRank, Body.Len());
}

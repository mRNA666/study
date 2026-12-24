#pragma once
#include "CoreMinimal.h"
#include "StudyMineLevel.h"
#include "StudyGameRules.h"

// Shared presentation only: the caller supplies state and owns all transactions.
namespace StudyMerchantDialog
{
	inline FString RouletteMainBody(int32 Cash, int32 GreenMultiplier)
	{
		return FString::Printf(TEXT("「坐下玩一把？」\n\n现金：%d 币\n"
			"37 格：18 红 18 黑，0 是绿。\n红黑 1 赔 1，绿 %d 倍。"), Cash, GreenMultiplier);
	}

	inline TArray<FString> RouletteMainOptions() { return { TEXT("押一注"), TEXT("算了") }; }

	inline FString RouletteAmountBody(int32 Cash) { return FString::Printf(TEXT("押多少？\n\n现金：%d 币"), Cash); }

	inline FString RouletteColorBody(int32 Bet, int32 Cash, int32 GreenMultiplier)
	{
		return FString::Printf(TEXT("押注：%d 币\n现金：%d 币\n\n押哪个颜色？\n"
			"· 红 / 黑：中了返还 2 倍\n· 绿：中了返还 %d 倍"), Bet, Cash, GreenMultiplier);
	}

	inline TArray<FString> RouletteColorOptions(int32 GreenMultiplier)
	{
		return { TEXT("押红"), TEXT("押黑"), FString::Printf(TEXT("押绿（%d 倍）"), GreenMultiplier), TEXT("算了") };
	}

	// Number can be INDEX_NONE when single-player calibrated by surface colour only.
	inline FString RouletteResultBody(int32 Number, const FString& ResultColor, const FString& BetColor,
		int32 Bet, int32 Payout, int32 Cash)
	{
		const bool bWon = Payout > 0;
		FString Body = Number == INDEX_NONE
			? FString::Printf(TEXT("球停在%s格\n\n你押%s，%s\n\n"), *ResultColor, *BetColor, bWon ? TEXT("中了") : TEXT("没中"))
			: FString::Printf(TEXT("「%d —— %s」\n\n你押%s，%s\n\n"), Number, *ResultColor, *BetColor, bWon ? TEXT("中了") : TEXT("没中"));
		Body += bWon
			? FString::Printf(TEXT("返还 %d 币（押 %d）\n现金：%d 币"), Payout, Bet, Cash)
			: FString::Printf(TEXT("押的 %d 币没了\n现金：%d 币"), Bet, Cash);
		return Body;
	}

	inline const TCHAR* EmptyAppraiser() { return TEXT("你去买点好玩意儿回来再找我。"); }
	inline TArray<FString> Leave() { return { TEXT("离开") }; }

	inline FString MineBody(int32 Cash, int32 Bought, int32 MaxRights)
	{
		return FString::Printf(TEXT("现金：%d 币\n今天已买 %d / %d 次\n每次可开采 3 分钟，到点自动送回营地。"), Cash, Bought, MaxRights);
	}

	inline TArray<FString> MineOptions()
	{
		TArray<FString> Options;
		Options.Reserve(StudyMineLevel::MineCount + 1);
		for (int32 MineIndex = 0; MineIndex < StudyMineLevel::MineCount; ++MineIndex)
		{
			Options.Add(FString::Printf(TEXT("%s矿洞：-%d"), StudyMineLevel::MineName(MineIndex), StudyMineLevel::MinePrice(MineIndex)));
		}
		Options.Add(TEXT("离开"));
		return Options;
	}

	// Mines are ordered by rock tier; the first tool handles the first mine normally.
	inline int32 MineTierGap(int32 MineIndex, int32 ToolLevel)
	{
		const int32 Level = FMath::Clamp(ToolLevel, StudyRules::StartingMiningToolLevel, StudyRules::MaxMiningToolLevel);
		return FMath::Max(0, MineIndex + StudyRules::StartingMiningToolLevel - Level);
	}

	inline const TCHAR* MineWarning(int32 Gap)
	{
		if (Gap == 1) { return TEXT("我看了你的镐子，去这个矿洞可能稍微会有点困难。"); }
		if (Gap == 2) { return TEXT("我看了你的镐子，去这个矿洞很难挖动岩石。"); }
		return TEXT("你这哪来的破镐子，你先去铁匠那升升级再来找我吧，或者去其他矿洞看看。");
	}

	inline TArray<FString> MineConfirmOptions() { return { TEXT("继续前往"), TEXT("离开") }; }

	inline FString MiningToolStatus(int32 Level)
	{
		TArray<FString> Rocks;
		for (int32 MineIndex = 0; MineIndex < StudyMineLevel::MineCount; ++MineIndex)
		{
			if (MineTierGap(MineIndex, Level) == 0) { Rocks.Add(StudyMineLevel::MineName(MineIndex)); }
		}
		return FString::Printf(TEXT("%s\n可正常挖掘：%s"), StudyRules::MiningToolName(Level), *FString::Join(Rocks, TEXT("、")));
	}

	inline FString BlacksmithBody(int32 Level)
	{
		return TEXT("当前工具：") + MiningToolStatus(Level) + TEXT("\n\n越级挖掘更硬的岩石会更困难。");
	}

	inline TArray<FString> BlacksmithOptions(int32 Level)
	{
		if (Level >= StudyRules::MaxMiningToolLevel) { return Leave(); }
		const int32 Next = Level + 1;
		return { FString::Printf(TEXT("升级为%s（%d 币）"), StudyRules::MiningToolName(Next), StudyRules::MiningToolUpgradeCost(Level)), TEXT("离开") };
	}

	inline FString BankBody(int32 Cash, int32 Owed, int32 Limit, int32 Room, float DailyRate, int32 Interest)
	{
		FString Body = FString::Printf(TEXT("「手头紧？我这儿放数。日息 %d%%，利滚利。」\n\n现金：%d 币\n欠款：%d 币"), FMath::RoundToInt(DailyRate * 100.f), Cash, Owed);
		if (Owed > 0) { Body += FString::Printf(TEXT("（每天 ×%.2f，明天会 +%d）"), 1.f + DailyRate, Interest); }
		return Body + FString::Printf(TEXT("\n\n额度 %d 币，还能借 %d 币。"), Limit, Room);
	}

	inline FString EmergencyMineLoanBody(int32 Cash, int32 Owed, int32 Price, float DailyRate)
	{
		return FString::Printf(TEXT("「钱是没有了，额度也给你顶死了。」他把账本翻过去一页。\n\n"
			"「但我还能再借你 %d —— 够一趟开采权。这一趟我替你买了，直接送你下去。」\n"
			"「挖到了先还我。别想着跑，这镇子就这么大。」\n\n"
			"现金：%d 币\n欠款：%d 币（下去之后 %d 币）\n日息 %d%%，利滚利。"),
			Price, Cash, Owed, Owed + Price, FMath::RoundToInt(DailyRate * 100.f));
	}

	inline TArray<FString> EmergencyMineLoanOptions() { return { TEXT("行，我去"), TEXT("算了") }; }

	inline TArray<FString> BankOptions(bool bHasLoan)
	{
		TArray<FString> Options = { TEXT("贷款") };
		if (bHasLoan) { Options.Add(TEXT("还款")); }
		Options.Add(TEXT("离开"));
		return Options;
	}
}

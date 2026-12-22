#pragma once
#include "CoreMinimal.h"

// Shared presentation only: the caller supplies state and owns all transactions.
namespace StudyMerchantDialog
{
	inline const TCHAR* EmptyAppraiser() { return TEXT("你去买点好玩意儿回来再找我。"); }
	inline TArray<FString> Leave() { return { TEXT("离开") }; }

	inline FString MineBody(int32 Cash, int32 Bought, int32 MaxRights, int32 Price)
	{
		return FString::Printf(TEXT("现金：%d 币\n今天已买 %d / %d 次\n一次开采 %d 币，能挖 3 分钟，到点自动送回营地"), Cash, Bought, MaxRights, Price);
	}

	inline FString BankBody(int32 Cash, int32 Owed, int32 Limit, int32 Room, float DailyRate, int32 Interest)
	{
		FString Body = FString::Printf(TEXT("「手头紧？我这儿放数。日息 %d%%，利滚利。」\n\n现金：%d 币\n欠款：%d 币"), FMath::RoundToInt(DailyRate * 100.f), Cash, Owed);
		if (Owed > 0) { Body += FString::Printf(TEXT("（每天 ×%.2f，明天会 +%d）"), 1.f + DailyRate, Interest); }
		return Body + FString::Printf(TEXT("\n\n额度 %d 币，还能借 %d 币。"), Limit, Room);
	}

	inline TArray<FString> BankOptions(bool bHasLoan)
	{
		TArray<FString> Options = { TEXT("贷款") };
		if (bHasLoan) { Options.Add(TEXT("还款")); }
		Options.Add(TEXT("离开"));
		return Options;
	}
}
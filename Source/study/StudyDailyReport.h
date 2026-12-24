#pragma once
#include "CoreMinimal.h"

namespace StudyDailyReport
{
	// Both modes feed the original morning bulletin layout from their own settled state.
	inline FString Compose(int32 FinishedDay, const TArray<FString>& Events, int32 Omitted,
		int64 Assets, int32 Rank, int32 RankYesterday, int32 LoanOwed,
		int32 DailyLoanInterest, int32 DailyLoanRatePercent, const FString& TodayOutlook)
	{
		FString Body = FString::Printf(TEXT("第 %d 天 · 收工\n\n"), FinishedDay);
		if (Events.IsEmpty())
		{
			Body += TEXT("· 今天没什么动静，柜台冷冷清清。\n");
		}
		for (const FString& Event : Events)
		{
			Body += FString::Printf(TEXT("· %s\n"), *Event);
		}
		if (Omitted > 0)
		{
			Body += FString::Printf(TEXT("· …还有 %d 条\n"), Omitted);
		}
		Body += FString::Printf(TEXT("\n资产 %lld 币 · 第 %d 名"), Assets, Rank);
		if (RankYesterday > 0)
		{
			if (Rank < RankYesterday) { Body += FString::Printf(TEXT("（↑%d）"), RankYesterday - Rank); }
			else if (Rank > RankYesterday) { Body += FString::Printf(TEXT("（↓%d）"), Rank - RankYesterday); }
			else { Body += TEXT("（没变）"); }
		}
		if (LoanOwed > 0)
		{
			Body += FString::Printf(TEXT("\n欠黑社会 %d 币（日息 %d%%，明天还会 +%d）"),
				LoanOwed, DailyLoanRatePercent, DailyLoanInterest);
		}
		Body += TodayOutlook;
		return Body;
	}
}

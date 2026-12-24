#pragma once
#include "CoreMinimal.h"
#include "StudyGameRules.h"
#include "studyMatchTypes.h"

class AstudyGameState;

// One valuation and ranking policy for Tab, day reports and final settlement.
// Gold is valued using each player's current actual fence quote, not nominal gold price.
namespace StudyAssetRanking
{
	inline FStudyFinalStanding MakeStanding(int32 SlotIndex, const FString& Name, int32 Cash,
		float GoldGrams, float StashedGoldGrams, float CarriedGoldGrams, int32 CraftValue,
		float LoanBalance, float FencePricePerGram)
	{
		FStudyFinalStanding Row;
		Row.SlotIndex = SlotIndex;
		Row.Name = Name;
		Row.Cash = Cash;
		// Keep the stored/carried rounding boundary used in the live inventory.
		Row.GoldValue = FMath::RoundToInt64(static_cast<double>((GoldGrams + StashedGoldGrams) * FencePricePerGram))
			+ FMath::RoundToInt64(static_cast<double>(CarriedGoldGrams * FencePricePerGram));
		Row.CraftValue = CraftValue;
		Row.LoanDebt = FMath::RoundToInt64(static_cast<double>(LoanBalance));
		Row.NetAssets = Row.Cash + Row.GoldValue + Row.CraftValue - Row.LoanDebt;
		return Row;
	}

	inline int64 NetAssetTotal(int32 Cash, float GoldGrams, float StashedGoldGrams,
		float CarriedGoldGrams, int32 CraftValue, float LoanBalance, float FencePricePerGram)
	{
		return MakeStanding(INDEX_NONE, FString(), Cash, GoldGrams, StashedGoldGrams,
			CarriedGoldGrams, CraftValue, LoanBalance, FencePricePerGram).NetAssets;
	}

	// Equal assets share the same competition rank (1, 1, 3, ...).
	inline int32 RankForAssets(int64 AssetTotal, const TArray<int64>& AllAssets)
	{
		int32 Rank = 1;
		for (const int64 Other : AllAssets)
		{
			if (Other > AssetTotal) { ++Rank; }
		}
		return Rank;
	}

	inline void SortAndRank(TArray<FStudyFinalStanding>& Rows)
	{
		Rows.Sort([](const FStudyFinalStanding& A, const FStudyFinalStanding& B)
		{
			return A.NetAssets != B.NetAssets ? A.NetAssets > B.NetAssets : A.SlotIndex < B.SlotIndex;
		});
		int32 Rank = 0;
		for (int32 i = 0; i < Rows.Num(); ++i)
		{
			if (i == 0 || Rows[i].NetAssets != Rows[i - 1].NetAssets) { Rank = i + 1; }
			Rows[i].Rank = Rank;
		}
	}

	inline FString FormatOpponentAssets(int64 AssetTotal)
	{
		if (FMath::Abs(AssetTotal) >= 10000)
		{
			return FString::Printf(TEXT("约 %.1f 万"), static_cast<double>(AssetTotal) / 10000.0);
		}
		const int64 Rounded = FMath::RoundToInt64(static_cast<double>(AssetTotal) / 100.0) * 100;
		return FString::Printf(TEXT("约 %lld"), Rounded);
	}

	// Read the same four authoritative/replicated seats for final snapshots and live Tab.
	TArray<FStudyFinalStanding> BuildMultiplayerStandings(const AstudyGameState* GS);
}

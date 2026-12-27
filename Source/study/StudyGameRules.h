#pragma once

#include "CoreMinimal.h"

// Mode-independent defaults and pure calculations. State changes/authority stay with each mode.
namespace StudyRules
{
	inline constexpr int32 TotalDays = 12;
	inline constexpr int32 StartingCash = 4000;
	inline constexpr int32 MineRightPrice = 4000;
	inline constexpr int32 MaxMineRightsPerDay = 3;
	inline constexpr float MineDurationSeconds = 180.f;
	inline constexpr float MaxCarryWeightKg = 50.f;
	inline constexpr float DayStartMinutes = 8.f * 60.f;
	inline constexpr float DayEndMinutes = 20.f * 60.f;
	inline constexpr float RealSecondsPerGameHour = 60.f;
	inline constexpr float InitialBuyerQuotaGrams = 2000.f;
	inline constexpr float BuyerQuotaMinPerWindow = 300.f;
	inline constexpr int32 LateReturnFee = 2000;
	inline constexpr float LoanDailyRate = .10f;
	inline constexpr int32 LoanLimit = 100000;
	inline constexpr int32 BankLoanLimit = 20000;
	inline constexpr float BankLoanDailyRate = .04f;

	struct FLoanTerms
	{
		int32 Limit;
		float DailyRate;
		const TCHAR* Lender;
	};

	inline FLoanTerms LoanTerms(bool bBank)
	{
		return bBank ? FLoanTerms{ BankLoanLimit, BankLoanDailyRate, TEXT("银行") }
			: FLoanTerms{ LoanLimit, LoanDailyRate, TEXT("黑社会") };
	}
	inline constexpr int32 RouletteGreenPayout = 36;
	inline constexpr int32 BasePricePerGram = 1000;
	inline constexpr int32 BrassPricePerGram = 40;

	inline constexpr int32 StartingMiningToolLevel = 1;
	inline constexpr int32 MaxMiningToolLevel = 4;

	// Cost for exactly one upgrade from the current level; 0 means unavailable.
	inline constexpr int32 MiningToolUpgradeCost(int32 CurrentLevel)
	{
		constexpr int32 Costs[] = {8000, 15000, 50000};
		static_assert(UE_ARRAY_COUNT(Costs) == MaxMiningToolLevel - StartingMiningToolLevel);
		return CurrentLevel >= StartingMiningToolLevel && CurrentLevel < MaxMiningToolLevel
			? Costs[CurrentLevel - StartingMiningToolLevel] : 0;
	}

	inline const TCHAR* MiningToolName(int32 Level)
	{
		constexpr const TCHAR* Names[MaxMiningToolLevel] =
		{
			TEXT("铁镐"), TEXT("钢镐"), TEXT("合金钻"), TEXT("金刚石钻")
		};
		return Names[FMath::Clamp(Level, StartingMiningToolLevel, MaxMiningToolLevel) - 1];
	}

	struct FFenceTerms
	{
		float FavorFactor;
		float FloorPrice;
		int32 Percent;
		const TCHAR* Label;
	};

	inline FFenceTerms FenceTerms(int32 Favor)
	{
		if (Favor >= 80) { return {1.046f, 481.f, 68, TEXT("老主顾")}; }
		if (Favor >= 55) { return {1.000f, 460.f, 65, TEXT("熟人")}; }
		if (Favor >= 30) { return {0.892f, 440.f, 58, TEXT("生面孔")}; }
		return {0.769f, 420.f, 50, TEXT("麻烦精")};
	}

	inline float FencePricePerGram(float DailyRate, float MarketMultiplier, int32 Favor)
	{
		const FFenceTerms Terms = FenceTerms(Favor);
		const float Raw = static_cast<float>(BasePricePerGram) * DailyRate * MarketMultiplier * Terms.FavorFactor;
		return FMath::Max(Raw, Terms.FloorPrice);
	}

	inline float MarketMultiplierAfterSale(float Multiplier, float Grams)
	{
		return FMath::Clamp(Multiplier - Grams * .002f, .60f, 1.f);
	}

	inline float MarketMultiplierAfterRecovery(float Multiplier, float DeltaSeconds)
	{
		return FMath::Min(1.f, Multiplier + DeltaSeconds * .0012f);
	}

	inline int32 LoanRoom(float Balance, int32 Limit = LoanLimit)
	{
		return FMath::Max(0, Limit - FMath::RoundToInt(Balance));
	}

	inline int32 LoanInterest(float Balance, float Rate = LoanDailyRate)
	{
		return FMath::RoundToInt(Balance * Rate);
	}

	inline int32 RepaymentAmount(int32 Requested, int32 Cash, float Balance)
	{
		return FMath::Min3(Requested, Cash, FMath::CeilToInt(Balance));
	}

	inline float BalanceAfterRepayment(float Balance, int32 Paid)
	{
		// Both modes forgive the original sub-unit rounding remainder.
		const float Remaining = FMath::Max(0.f, Balance - static_cast<float>(Paid));
		return Remaining < 1.f ? 0.f : Remaining;
	}

	inline bool TryBorrowLoan(int32& Cash, float& Balance, int32 Amount, int32 Limit = LoanLimit)
	{
		if (Amount <= 0 || !FMath::IsFinite(Balance) || Amount > LoanRoom(Balance, Limit)
			|| static_cast<int64>(Cash) + Amount > MAX_int32) { return false; }
		Cash += Amount;
		Balance += static_cast<float>(Amount);
		return true;
	}

	inline int32 TryRepayLoan(int32& Cash, float& Balance, int32 Requested)
	{
		if (Requested <= 0 || !FMath::IsFinite(Balance) || Balance <= 0.f) { return 0; }
		const int32 Paid = RepaymentAmount(Requested, Cash, Balance);
		if (Paid <= 0) { return 0; }
		Cash -= Paid;
		Balance = BalanceAfterRepayment(Balance, Paid);
		return Paid;
	}

	inline bool CanTakeEmergencyMineLoan(int32 Cash, float Balance, int32 Price, int32 RightsToday, bool bDayOver)
	{
		return Price > 0 && Cash < Price && FMath::IsFinite(Balance) && LoanRoom(Balance) <= 0
			&& RightsToday < MaxMineRightsPerDay && !bDayOver;
	}

	// The normal single-player wager rules are shared in both modes. Only the
	// network authority and result delivery differ.
	inline bool CanPlaceRouletteBet(int32 Cash, int32 Bet, int32 Color, int32 GreenMultiplier)
	{
		if (Bet <= 0 || Bet > Cash || Color < 0 || Color > 2) { return false; }
		const int64 MaximumPayout = static_cast<int64>(Bet) * (Color == 2 ? FMath::Max(1, GreenMultiplier) : 2);
		return static_cast<int64>(Cash) - Bet + MaximumPayout <= MAX_int32;
	}

	inline int32 SettleRoulettePayout(int32& Cash, int32& Profit, int32 Bet, int32 Color, int32 FinalColor, int32 GreenMultiplier)
	{
		const int64 RawPayout = Color == FinalColor ? static_cast<int64>(Bet) * (Color == 2 ? FMath::Max(1, GreenMultiplier) : 2) : 0;
		const int32 Payout = static_cast<int32>(FMath::Clamp<int64>(RawPayout, 0, static_cast<int64>(MAX_int32) - Cash));
		Cash += Payout;
		Profit = static_cast<int32>(FMath::Clamp<int64>(static_cast<int64>(Profit) + Payout - Bet, MIN_int32, MAX_int32));
		return Payout;
	}

	inline int32 RollRoulettePocket()
	{
		return FMath::RandRange(0, 36);
	}
}

#pragma once
#include "CoreMinimal.h"
#include "studyMatchTypes.h"
#include "StudyGameRules.h"

class APlayerController;
class UstudyGameInstance;
class AstudyGameState;
class AstudyMultiplayerPlayerState;

// One read model for the existing solo/M2 UI, and one mutation model for local
// solo or authoritative server. Never write replicated values from a client.
namespace StudyEconomy
{
    inline constexpr int32 BrassCostPerGram = StudyRules::BrassPricePerGram;
    inline constexpr int32 AppraisalFee = 500;

    FString StrictnessHint(float Strictness);
    FString FenceMoodLine(float UnitPrice);
    float AdulterationCatchChance(float GoldGrams, float BrassGrams, float Strictness);
    FString AdulterationHint(float GoldGrams, float BrassGrams, float Strictness);

    struct FView
    {
        bool bValid = false;
        bool bMultiplayer = false;
        int32 Cash = 0;
        float GoldGrams = 0.f;
        int32 FenceFavor = 0;
        float BlackMarketDailyRate = 0.f;
        float BlackMarketMultiplier = 1.f;
        float FenceStrictness = 0.f;
        float BuyerQuotaGrams = 0.f;
        bool bBuyerRejectedToday = false;
        int32 DayIndex = 1;
        int32 ShelfDay = 0;
        float ClockMinutes = 0.f;
        const TArray<FHandicraftItem>* BagPtr = nullptr;
        const TArray<FShelfSlot>* ShelfPtr = nullptr;

        const TArray<FHandicraftItem>& Bag() const;
        const TArray<FShelfSlot>& Shelf() const;
        bool IsDayOver() const;
        float GetFencePricePerGram() const;
        FString GetFenceMoodLine() const { return FenceMoodLine(GetFencePricePerGram()); }
        FString GetStrictnessHint() const { return StrictnessHint(FenceStrictness); }
        FString GetAdulterationHintEx(float Gold, float Brass) const { return AdulterationHint(Gold, Brass, FenceStrictness); }
    };
    FView Read(const APlayerController* PC);

    struct FState
    {
        int32& Cash;
        float& GoldGrams;
        int32& FenceFavor;
        float& BlackMarketMultiplier;
        float& BuyerQuotaGrams;
        bool& bBuyerFirstPass;
        bool& bBuyerRejectedToday;
        TArray<FHandicraftItem>& Bag;
        TArray<FShelfSlot>& Shelf;
        float BlackMarketDailyRate;
        float FenceStrictness;
        int32 DayIndex;
        int32 ShelfDay;
        float ClockMinutes;
    };
    FState ForSolo(UstudyGameInstance& GI);
    FState ForServer(AstudyGameState& GS, AstudyMultiplayerPlayerState& PS);

    struct FResult
    {
        bool bSuccess = false;
        FString Body;     // original game dialogue
        FString Feed;     // subject-free, caller adds “你” / actual PlayerState name
    };

    // Item IDs are assigned by the shared shelf generator. Never accept a price,
    // appraisal value, payout or stock amount supplied by a client.
    FResult Execute(FState State, EStudyTradeAction Action, float Amount, float Brass,
        int32 ItemId, int32 ExpectedShelfDay, const FString& BuyerName);
}

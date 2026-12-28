#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "UObject/SoftObjectPath.h"
#include "StudyFoley.generated.h"

class USoundAttenuation;
class USoundConcurrency;
class USoundBase;
struct FStreamableHandle;

// Cosmetic one-shots, not gameplay state. See ArtSource/Audio/MineFoley for source WAVs.
UENUM()
enum class EStudyFoley : uint8
{
    JumpBoot, LandSoft, LandFirm, LandHeavy, PickSwing, HitSandstone, HitLimestone,
    HitShale, HitGranite, HitOre, HitResist, Rubble, NpcForeman, NpcSmith, NpcAppraiser,
    NpcBuyer, NpcBroker, NpcBank, NpcEnforcer, NpcGeneric, BedSettle, StepCamp, StepMine,
    Count UMETA(Hidden)
};

namespace StudyFoley
{
    // Called only where the listener should actually hear the event. Never sends an RPC.
    void PlayWorld(const UObject* WorldContext, EStudyFoley Cue, const FVector& Location, float Gain = 1.f);
    void PlayLocal(const UObject* WorldContext, EStudyFoley Cue, float Gain = 1.f);
}

UCLASS()
class STUDY_API UStudyFoleyBank final : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    void Play(UWorld* World, EStudyFoley Cue, const FVector* Position, float Gain);

private:
    struct FDeck
    {
        int32 First = 0;
        int32 Last = INDEX_NONE;
        TArray<int32> Remaining;
    };

    TArray<FSoftObjectPath> Paths;
    TArray<FDeck> Decks;
    TSharedPtr<FStreamableHandle> Preload;
    FRandomStream Rng;
    UPROPERTY(Transient) TArray<TObjectPtr<USoundAttenuation>> Spatial;
    UPROPERTY(Transient) TArray<TObjectPtr<USoundConcurrency>> Pools;
    USoundBase* Next(EStudyFoley Cue);
};

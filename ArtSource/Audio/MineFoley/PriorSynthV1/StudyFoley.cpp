#include "StudyFoley.h"
#include "Engine/AssetManager.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundConcurrency.h"
#include "Misc/Guid.h"

namespace StudyFoleyDetail
{
    enum EPool : uint8 { Body, Pick, Desk, NumPools };

    struct FSpec
    {
        const TCHAR* Key;
        uint8 Variants;
        EPool Pool;
        float Gain;
        float PitchScatter;
    };
    // Aim for clarity under simultaneous impacts, not for solo loudness.
    constexpr FSpec Specs[] = {
        {TEXT("JumpBoot"),4,Body,.82f,.035f},{TEXT("LandSoft"),4,Body,.69f,.035f},
        {TEXT("LandFirm"),4,Body,.85f,.03f},{TEXT("LandHeavy"),4,Body,.96f,.025f},
        {TEXT("PickSwing"),4,Pick,.63f,.035f},
        {TEXT("HitSandstone"),5,Pick,.88f,.029f},{TEXT("HitLimestone"),5,Pick,.85f,.026f},
        {TEXT("HitShale"),5,Pick,.86f,.029f},{TEXT("HitGranite"),5,Pick,.86f,.023f},
        {TEXT("HitOre"),4,Pick,.83f,.02f},{TEXT("HitResist"),4,Pick,.76f,.022f},
        {TEXT("Rubble"),4,Pick,.52f,.047f},
        {TEXT("NpcForeman"),2,Desk,.75f,.018f},{TEXT("NpcSmith"),2,Desk,.72f,.018f},
        {TEXT("NpcAppraiser"),2,Desk,.74f,.017f},{TEXT("NpcBuyer"),2,Desk,.73f,.018f},
        {TEXT("NpcBroker"),2,Desk,.72f,.017f},{TEXT("NpcBank"),2,Desk,.74f,.016f},
        {TEXT("NpcEnforcer"),2,Desk,.76f,.017f},{TEXT("NpcGeneric"),2,Desk,.70f,.02f},
        {TEXT("BedSettle"),4,Desk,.78f,.018f},
        {TEXT("StepCamp"),6,Body,.70f,.028f},{TEXT("StepMine"),6,Body,.73f,.024f}
    };
    static_assert(UE_ARRAY_COUNT(Specs) == static_cast<int32>(EStudyFoley::Count));
    void Route(const UObject* Context, EStudyFoley Cue, const FVector* Position, float Gain)
    {
        if (!GEngine || !Context || !FMath::IsFinite(Gain) || Gain <= 0.f ||
            static_cast<int32>(Cue) >= static_cast<int32>(EStudyFoley::Count)) { return; }
        UWorld* World = GEngine->GetWorldFromContextObject(Context, EGetWorldErrorMode::ReturnNull);
        if (!World || !World->AllowAudioPlayback() || World->GetNetMode() == NM_DedicatedServer) { return; }
        if (UGameInstance* GI = World->GetGameInstance())
        {
            if (UStudyFoleyBank* Bank = GI->GetSubsystem<UStudyFoleyBank>())
            {
                Bank->Play(World, Cue, Position, FMath::Clamp(Gain, 0.f, 1.5f));
            }
        }
    }
}

void StudyFoley::PlayWorld(const UObject* WorldContext, EStudyFoley Cue, const FVector& Location, float Gain)
{
    if (!Location.ContainsNaN()) { StudyFoleyDetail::Route(WorldContext, Cue, &Location, Gain); }
}

void StudyFoley::PlayLocal(const UObject* WorldContext, EStudyFoley Cue, float Gain)
{
    StudyFoleyDetail::Route(WorldContext, Cue, nullptr, Gain);
}

bool UStudyFoleyBank::ShouldCreateSubsystem(UObject* Outer) const
{
    return !IsRunningCommandlet() && !IsRunningDedicatedServer() && Super::ShouldCreateSubsystem(Outer);
}

void UStudyFoleyBank::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    using namespace StudyFoleyDetail;
    Rng.Initialize(static_cast<int32>(FGuid::NewGuid().A)); // Never touch game/economy RNG.
    Decks.SetNum(UE_ARRAY_COUNT(Specs));
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Specs); ++Index)
    {
        const FSpec& Spec = Specs[Index];
        Decks[Index].First = Paths.Num();
        for (int32 Take = 1; Take <= Spec.Variants; ++Take)
        {
            const FString Name = FString::Printf(TEXT("SW_MF_%s_%02d"), Spec.Key, Take);
            Paths.Emplace(FString::Printf(TEXT("/Game/Audio/MineFoley/%s.%s"), *Name, *Name));
        }
    }
    // Prewarm off the input path; retaining the handle keeps the tiny one-shots alive across level travel.
    Preload = UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths);
    constexpr float Inner[NumPools] = { 180.f, 220.f, 140.f };
    constexpr float Reach[NumPools] = { 1250.f, 2050.f, 750.f };
    constexpr int32 MaxVoices[NumPools] = { 10, 12, 3 };
    for (int32 Pool = 0; Pool < NumPools; ++Pool)
    {
        auto* Att = NewObject<USoundAttenuation>(this);
        auto& A = Att->Attenuation;
        A.bAttenuate = true; A.bSpatialize = true;
        A.AttenuationShape = EAttenuationShape::Sphere;
        A.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
        A.AttenuationShapeExtents = FVector(Inner[Pool], 0, 0);
        A.FalloffDistance = Reach[Pool] - Inner[Pool];
        A.bAttenuateWithLPF = true;
        A.LPFRadiusMin = 350.f; A.LPFRadiusMax = Reach[Pool];
        A.LPFFrequencyAtMin = 18500.f; A.LPFFrequencyAtMax = 4400.f;
        A.NonSpatializedRadiusStart = 30.f;
        Spatial.Add(Att);
        auto* Limit = NewObject<USoundConcurrency>(this);
        Limit->Concurrency.MaxCount = MaxVoices[Pool];
        Limit->Concurrency.ResolutionRule = Pool == Desk ?
            EMaxConcurrentResolutionRule::StopOldest : EMaxConcurrentResolutionRule::StopFarthestThenOldest;
        Limit->Concurrency.VoiceStealReleaseTime = .025f;
        Pools.Add(Limit);
    }
}

void UStudyFoleyBank::Deinitialize()
{
    Preload.Reset();
    Decks.Reset(); Paths.Reset(); Pools.Reset(); Spatial.Reset();
    Super::Deinitialize();
}

USoundBase* UStudyFoleyBank::Next(EStudyFoley Cue)
{
    using namespace StudyFoleyDetail;
    const int32 Index = static_cast<int32>(Cue);
    if (!Decks.IsValidIndex(Index)) { return nullptr; }
    FDeck& Deck = Decks[Index];
    const int32 Count = Specs[Index].Variants;
    if (Deck.Remaining.IsEmpty())
    {
        for (int32 I=0; I<Count; ++I) { Deck.Remaining.Add(I); }
        for (int32 I=Count-1; I>0; --I) { Deck.Remaining.Swap(I, Rng.RandRange(0,I)); }
        if (Count > 1 && Deck.Remaining.Last() == Deck.Last)
        {
            Deck.Remaining.Swap(Count-1, Rng.RandRange(0,Count-2));
        }
    }
    Deck.Last = Deck.Remaining.Pop(EAllowShrinking::No);
    const FSoftObjectPath& Path = Paths[Deck.First + Deck.Last];
    UObject* Object = Path.ResolveObject();
    if (!Object) { Object = Path.TryLoad(); } // First-frame fallback for an unusually early action.
    return Cast<USoundBase>(Object);
}

void UStudyFoleyBank::Play(UWorld* World, EStudyFoley Cue, const FVector* Position, float Gain)
{
    using namespace StudyFoleyDetail;
    if (!World || !Decks.IsValidIndex(static_cast<int32>(Cue))) { return; }
    const FSpec& Spec = Specs[static_cast<int32>(Cue)];
    USoundBase* Sound = Next(Cue);
    if (!Sound || !Pools.IsValidIndex(Spec.Pool) || !Spatial.IsValidIndex(Spec.Pool)) { return; }
    const float Level = Spec.Gain * Gain * Rng.FRandRange(.95f,1.04f);
    const float Pitch = Rng.FRandRange(1.f-Spec.PitchScatter,1.f+Spec.PitchScatter);
    if (Position)
    {
        UGameplayStatics::PlaySoundAtLocation(World, Sound, *Position, Level, Pitch, 0.f,
            Spatial[Spec.Pool], Pools[Spec.Pool]);
    }
    else if (Cue == EStudyFoley::BedSettle)
    {
        // Intentional: the blanket/cot tail may straddle a single-player day transition.
        UGameplayStatics::SpawnSound2D(World, Sound, Level, Pitch, 0.f, Pools[Spec.Pool], true, true);
    }
    else
    {
        UGameplayStatics::PlaySound2D(World, Sound, Level, Pitch, 0.f, Pools[Spec.Pool]);
    }
}
#include "StudyFootstepComponent.h"
#include "ClimbComponent.h"
#include "StudyFoley.h"
#include "StudyMineLevel.h"
#include "studyGameInstance.h"
#include "studyMultiplayerPlayerState.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"

UStudyFootstepComponent::UStudyFootstepComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PostPhysics;
    PrimaryComponentTick.TickInterval = 1.f / 40.f;
}

void UStudyFootstepComponent::BeginPlay()
{
    Super::BeginPlay();
    Walker = Cast<ACharacter>(GetOwner());
    if (!Walker.IsValid() || !GetWorld() || GetWorld()->GetNetMode() == NM_DedicatedServer)
    {
        SetComponentTickEnabled(false);
        return;
    }
    Climb = Walker->FindComponentByClass<UClimbComponent>();
    SinglePlayerMine = StudyMineLevel::FindMineIndex(GetWorld());
}

void UStudyFootstepComponent::TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* Tick)
{
    Super::TickComponent(Dt, TickType, Tick);
    ACharacter* C = Walker.Get();
    if (!IsValid(C) || !GetWorld()) { return; }
    UCharacterMovementComponent* Move = C->GetCharacterMovement();
    if (!Move) { return; }

    // Simulated capsules update in snapshots. Follow the visually smoothed mesh for
    // distance; still anchor the *sound* on the actual capsule floor.
    const bool bRemoteProxy = C->GetLocalRole() == ROLE_SimulatedProxy && C->GetMesh();
    const FVector Now = bRemoteProxy ? C->GetMesh()->GetComponentLocation() : C->GetActorLocation();
    const double Travel = FVector::Dist2D(PreviousLocation, Now);
    PreviousLocation = Now;

    bool bAudible = Move->IsMovingOnGround() && !(Climb.IsValid() && Climb->IsClimbing());
    int32 Area = SinglePlayerMine + 1; // camp=0; mines=1..4
    const UstudyGameInstance* GI = GetWorld()->GetGameInstance<UstudyGameInstance>();
    if (GI && GI->bMultiplayerMode)
    {
        const AstudyMultiplayerPlayerState* Source = C->GetPlayerState<AstudyMultiplayerPlayerState>();
        const APlayerController* PC = GetWorld()->GetFirstPlayerController();
        const AstudyMultiplayerPlayerState* Listener = (PC && PC->IsLocalController()) ?
            PC->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
        bAudible = bAudible && Source && Listener && Source->IsAlive() && Listener->IsAlive()
            && Source->Zone == Listener->Zone
            && (!Source->IsInMine() || (StudyMineLevel::IsValidMineIndex(Source->ActiveMineIndex)
                && Source->ActiveMineIndex == Listener->ActiveMineIndex));
        if (Source) { Area = Source->IsInMine() ? Source->ActiveMineIndex + 1 : 0; }
    }
    const float Speed = static_cast<float>(Move->Velocity.Size2D());
    if (!bAudible || !bTracking || Dt <= SMALL_NUMBER || Dt > .25f || Area != LastArea || Move->bJustTeleported ||
        Travel > FMath::Clamp(2.f * Speed * Dt + 16.f, 42.f, 150.f))
    {
        bTracking = bAudible; LastArea = Area; Phase = .46; IdleTime = 0.f;
        return;
    }
    if (Speed < 12.f || Travel < .4)
    {
        IdleTime += Dt;
        if (IdleTime >= .16f) { Phase = .46; }
        return;
    }
    IdleTime = 0.f;
    const float StepLength = C->bIsCrouched ?
        FMath::GetMappedRangeValueClamped(FVector2D(45.f, 150.f), FVector2D(38.f, 59.f), Speed) :
        FMath::GetMappedRangeValueClamped(FVector2D(90.f, 600.f), FVector2D(64.f, 180.f), Speed);
    Phase += Travel / StepLength;
    if (Phase < 1.0) { return; }
    // Never emit catch-up bursts after a hitch.
    Phase = FMath::Fmod(Phase, 1.0);
    bLeft = !bLeft;
    const UCapsuleComponent* Capsule = C->GetCapsuleComponent();
    const FVector Feet = C->GetActorLocation() - FVector(0, 0, Capsule ? Capsule->GetScaledCapsuleHalfHeight() - 4.f : 65.f)
        + C->GetActorRightVector() * (bLeft ? -8.f : 8.f);
    const float Weight = FMath::GetMappedRangeValueClamped(FVector2D(30.f, 600.f), FVector2D(.56f, 1.f), Speed)
        * (C->bIsCrouched ? .62f : 1.f);
    const EStudyFoley Step = Area == 0 ? EStudyFoley::StepCamp : EStudyFoley::StepMine;
    // Keep our own boots centered in headphones. Other miners still have positional footsteps.
    if (C->IsLocallyControlled()) { StudyFoley::PlayLocal(C, Step, Weight); }
    else { StudyFoley::PlayWorld(C, Step, Feet, Weight); }
}

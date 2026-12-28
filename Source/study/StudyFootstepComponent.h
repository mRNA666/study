#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "StudyFootstepComponent.generated.h"
class ACharacter;
class UClimbComponent;

// Cosmetic only: reconstruct distance-based cadence on each listener. No RPC per footstep.
UCLASS()
class STUDY_API UStudyFootstepComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UStudyFootstepComponent();
protected:
    virtual void BeginPlay() override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
private:
    TWeakObjectPtr<ACharacter> Walker;
    TWeakObjectPtr<UClimbComponent> Climb;
    FVector PreviousLocation = FVector::ZeroVector;
    double Phase = 0.;
    float IdleTime = 0.f;
    int32 SinglePlayerMine = INDEX_NONE;
    int32 LastArea = INDEX_NONE;
    bool bTracking = false;
    bool bLeft = false;
};

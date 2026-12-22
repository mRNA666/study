#pragma once
#include "Components/DynamicMeshComponent.h"
#include "StudyDigMeshComponent.generated.h"
UCLASS()
class STUDY_API UStudyDigMeshComponent : public UDynamicMeshComponent
{
	GENERATED_BODY()
public:
	DECLARE_DELEGATE_OneParam(FOnCookFinished, bool);
	FOnCookFinished OnCookFinished;
protected:
	virtual void FinishPhysicsAsyncCook(bool bSuccess, UBodySetup* FinishedBodySetup) override;
};

#include "StudyDigMeshComponent.h"
void UStudyDigMeshComponent::FinishPhysicsAsyncCook(bool bSuccess, UBodySetup* FinishedBodySetup)
{
	Super::FinishPhysicsAsyncCook(bSuccess, FinishedBodySetup);
	OnCookFinished.ExecuteIfBound(bSuccess && GetBodySetup() == FinishedBodySetup);
}

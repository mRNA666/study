#pragma once

#include "CoreMinimal.h"
#include "Components/Widget.h"
#include "StudyMineMinimap.generated.h"

class AMineGenerator;
class SStudyMineMinimap;

UCLASS()
class STUDY_API UStudyMineMinimap : public UWidget
{
	GENERATED_BODY()
public:
	void UpdateMap(const AMineGenerator& Mine, const FVector& Player, float Yaw);
	virtual void ReleaseSlateResources(bool bReleaseChildren) override;
protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
private:
	TSharedPtr<SStudyMineMinimap> MapSlate;
};

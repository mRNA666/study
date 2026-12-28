#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "StudyMenuPreviewCommandlet.generated.h"

// Editor-only, off-screen UMG artwork export. No map, game instance, or controller is created.
UCLASS()
class UStudyMenuPreviewCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UStudyMenuPreviewCommandlet();
	virtual int32 Main(const FString& Params) override;
};

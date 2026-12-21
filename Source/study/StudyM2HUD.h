#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "StudyM2HUD.generated.h"

class UStudyM2HUDWidget;

/**
 * M2 联机模式专用的 AHUD：给每个本地客户端创建最小准备 HUD。
 * Dedicated Server 没有本地 PlayerController，不会创建控件；旧单机仍使用 ABagHUD。
 */
UCLASS()
class STUDY_API AStudyM2HUD : public AHUD
{
	GENERATED_BODY()

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	UPROPERTY()
	TObjectPtr<UStudyM2HUDWidget> M2HUDWidget;
};

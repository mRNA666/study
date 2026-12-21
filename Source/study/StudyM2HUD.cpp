#include "StudyM2HUD.h"
#include "StudyM2HUDWidget.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"

void AStudyM2HUD::BeginPlay()
{
	Super::BeginPlay();

	// Dedicated Server 没有本地视图；-nullrhi -game 的客户端没有 Slate 画面，也不需要创建 UI。
	if (!PlayerOwner || !PlayerOwner->IsLocalPlayerController() || !FSlateApplication::IsInitialized())
	{
		return;
	}

	if (!M2HUDWidget)
	{
		M2HUDWidget = CreateWidget<UStudyM2HUDWidget>(PlayerOwner, UStudyM2HUDWidget::StaticClass());
		if (M2HUDWidget)
		{
			M2HUDWidget->AddToViewport(0);
			UE_LOG(LogTemp, Log, TEXT("[M2HUD] 已为本地玩家 %s 创建最小准备 HUD"), *PlayerOwner->GetName());
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("[M2HUD] 创建 UStudyM2HUDWidget 失败"));
		}
	}
}

void AStudyM2HUD::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// HUD 销毁时把本模式开过的鼠标模式恢复，避免影响切回旧单机/下一张图。
	if (PlayerOwner && PlayerOwner->bShowMouseCursor)
	{
		PlayerOwner->SetShowMouseCursor(false);
		PlayerOwner->SetInputMode(FInputModeGameOnly());
	}

	Super::EndPlay(EndPlayReason);
}

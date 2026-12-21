// Copyright Epic Games, Inc. All Rights Reserved.


#include "studyPlayerController.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "InputMappingContext.h"
#include "studyCameraManager.h"
#include "Blueprint/UserWidget.h"
#include "study.h"
#include "Widgets/Input/SVirtualJoystick.h"
#include "Framework/Application/SlateApplication.h"

AstudyPlayerController::AstudyPlayerController()
{
	// set the player camera manager class
	PlayerCameraManagerClass = AstudyCameraManager::StaticClass();
}

void AstudyPlayerController::BeginPlay()
{
	Super::BeginPlay();

	
	// only spawn touch controls on local player controllers
	if (ShouldUseTouchControls() && IsLocalPlayerController())
	{
		// spawn the mobile controls widget
		MobileControlsWidget = CreateWidget<UUserWidget>(this, MobileControlsWidgetClass);

		if (MobileControlsWidget)
		{
			// add the controls to the player screen
			MobileControlsWidget->AddToPlayerScreen(0);

		} else {

			UE_LOG(Logstudy, Error, TEXT("Could not spawn mobile controls widget."));

		}

	}
}

void AstudyPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	// only add IMCs for local player controllers
	if (IsLocalPlayerController())
	{
		// Add Input Mapping Context
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()))
		{
			for (UInputMappingContext* CurrentContext : DefaultMappingContexts)
			{
				Subsystem->AddMappingContext(CurrentContext, 0);
			}

			// only add these IMCs if we're not using mobile touch input
			if (!ShouldUseTouchControls())
			{
				for (UInputMappingContext* CurrentContext : MobileExcludedMappingContexts)
				{
					Subsystem->AddMappingContext(CurrentContext, 0);
				}
			}
		}
	}
	
}

bool AstudyPlayerController::ShouldUseTouchControls() const
{
	// are we on a mobile platform? Should we force touch?
	// 专用服务器没有本地屏幕，Slate 也没初始化；触屏检测必须在访问 Slate 之前拦掉。
	if (!IsLocalPlayerController() || !FSlateApplication::IsInitialized())
	{
		return false;
	}

	return SVirtualJoystick::ShouldDisplayTouchInterface() || bForceTouchControls;
}

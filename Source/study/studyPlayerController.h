// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "studyPlayerController.generated.h"

class UInputMappingContext;
class UUserWidget;

/**
 *  Simple first person Player Controller
 *  Manages the input mapping context.
 *  Overrides the Player Camera Manager class.
 */
UCLASS(abstract, config="Game")
class STUDY_API AstudyPlayerController : public APlayerController
{
	GENERATED_BODY()
	
public:

	/** Constructor */
	AstudyPlayerController();

	// ---------------- M2：客户端请求入口（服务器权威） ----------------

	/**
	 * UI / 蓝图 / 控制台调用：请求把自己的准备状态设为 bWantsReady。
	 * 这里只发 Server RPC，不在本地改 PlayerState；客户端看到的 bReady 永远是服务器复制的值。
	 */
	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RequestSetReady(bool bWantsReady);

	/** 控制台：StudyReady / StudyUnready / StudyState，便于无 UI 时调试状态复制。 */
	UFUNCTION(Exec)
	void StudyReady();

	UFUNCTION(Exec)
	void StudyUnready();

	UFUNCTION(Exec)
	void StudyState();

	/** 仅 -M2StateSmoke 冒烟：服务器让某个客户端发起一次真实的 Server RPC 准备请求。 */
	UFUNCTION(Client, Reliable)
	void ClientM2SmokeRequestReady(bool bWantsReady);

	/** 仅 -M2StateSmoke 冒烟：客户端打印全量快照，校验后把结果 ACK 回服务器。 */
	UFUNCTION(Client, Reliable)
	void ClientM2SmokeReportState(int32 Phase);

	/** 仅 -M2StateSmoke 冒烟：客户端把快照校验结果回传服务器。 */
	UFUNCTION(Server, Reliable)
	void ServerM2SmokeAck(int32 Phase, bool bSnapshotOk);

protected:

	/** Input Mapping Contexts */
	UPROPERTY(EditAnywhere, Category="Input|Input Mappings")
	TArray<UInputMappingContext*> DefaultMappingContexts;

	/** Input Mapping Contexts */
	UPROPERTY(EditAnywhere, Category="Input|Input Mappings")
	TArray<UInputMappingContext*> MobileExcludedMappingContexts;

	/** Mobile controls widget to spawn */
	UPROPERTY(EditAnywhere, Category="Input|Touch Controls")
	TSubclassOf<UUserWidget> MobileControlsWidgetClass;

	/** Pointer to the mobile controls widget */
	UPROPERTY()
	TObjectPtr<UUserWidget> MobileControlsWidget;

	/** If true, the player will use UMG touch controls even if not playing on mobile platforms */
	UPROPERTY(EditAnywhere, Config, Category = "Input|Touch Controls")
	bool bForceTouchControls = false;

	/** Gameplay initialization */
	virtual void BeginPlay() override;

	/** Input mapping context setup */
	virtual void SetupInputComponent() override;

	/** Returns true if the player should use UMG touch controls */
	bool ShouldUseTouchControls() const;

	/** 客户端 -> 服务器的准备请求。服务器只认这条连接对应的 PlayerState。 */
	UFUNCTION(Server, Reliable)
	void ServerSetReady(bool bWantsReady);

	/** 把本端看到的共享状态和全部 PlayerState 写进日志。 */
	void LogM2ClientSnapshot(const FString& Label) const;

	/** 校验本端快照是否符合 -M2StateSmoke 的某个阶段；不符合时输出第一条差异。 */
	bool ValidateM2ClientSnapshot(int32 Phase) const;

	/** M2 最小 HUD 的键盘入口：F = 准备/取消，Tab = 在鼠标模式与第一人称鼠标视角间切换。 */
	void OnM2ReadyKey();
	void OnM2CursorKey();
	void ToggleM2CursorMode();
};

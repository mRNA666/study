// Copyright Epic Games, Inc. All Rights Reserved.


#include "studyPlayerController.h"
#include "StudyRoomVoiceSubsystem.h"
#include "StudyReconnectSubsystem.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "InputMappingContext.h"
#include "studyCameraManager.h"
#include "Blueprint/UserWidget.h"
#include "study.h"
#include "Widgets/Input/SVirtualJoystick.h"
#include "Framework/Application/SlateApplication.h"
#include "Engine/World.h"
#include "studyMultiplayerGameMode.h"
#include "studyMultiplayerPlayerState.h"
#include "studyGameState.h"
#include "InputCoreTypes.h"
#include "EngineUtils.h"
#include "studyCharacter.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "TimerManager.h"
#include "DigVolume.h"
#include "MineGenerator.h"
#include "StudyMineLevel.h"
#include "DropItem.h"
#include "Merchant.h"
#include "StudyMerchantDialog.h"
#include "RouletteTable.h"
#include "studyGameInstance.h"
#include "BagHUD.h"
#include "StudyPlayerIdentity.h"
#include "StudySounds.h"
#include "Kismet/GameplayStatics.h"

namespace
{
	bool M2CanUseCampService(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* PS)
	{
		return GS && PS && GS->GetPhase() == EGamePhase::InProgress && PS->IsAlive() && PS->bConnectedToRoom && !PS->IsInMine();
	}

	bool M2CanUseMineManager(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* PS)
	{
		return M2CanUseCampService(GS, PS)
			&& PS->RightsBoughtToday < AstudyGameState::MaxMineRightsPerDay
			&& GS->GetClockMinutes() < AstudyGameState::DayEndMinutes - 0.01f;
	}

}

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

void AstudyPlayerController::ToggleSpeaking(bool bInSpeaking)
{
	// Only the local room voice subsystem enables capture according to the chosen mode.
	// The engine's handshake and any disable request must always remain safe.
	if (!bInSpeaking)
	{
		if (IsLocalController())
		{
			if (UStudyRoomVoiceSubsystem* Voice = GetWorld() ? GetWorld()->GetSubsystem<UStudyRoomVoiceSubsystem>() : nullptr)
			{
				Voice->ForceMute();
			}
		}
		Super::ToggleSpeaking(false);
	}
}

void AstudyPlayerController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// 只有拥有本地玩家实例的端会做本端网格就绪检查；Dedicated Server 的远程玩家在这里全部跳过。
	if (!IsLocalController() || !GetWorld())
	{
		return;
	}

	const AstudyGameState* GS = GetWorld()->GetGameState<AstudyGameState>();
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	if (LocalPS && LocalPS->GetSlotIndex() >= 0 && IdentitySubmittedFor.Get() != LocalPS)
	{
		if (const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
		{
			IdentitySubmittedFor = GetPlayerState<APlayerState>();
			ServerSetPlayerIdentity(GI->LocalPlayerName, GI->LocalNameColorIndex);
		}
	}
	if (!GS || !LocalPS)
	{
		return;
	}

	TryShowM2MorningReport();
	TryShowM2EconomyReceipt();
	TryShowM2BankTransferReceipts();

	// Warm only this endpoint's assets while still in the waiting room/camp.
	// The listen host shares the server's handle; remote clients don't stream a mine until they request entry.
	if (!HasAuthority() && !bM2MineAssetPreloadRequested)
	{
		bM2MineAssetPreloadRequested = true;
		M2MineAssetPreload = StudyMineLevel::PreloadMineAssets();
	}
	const int32 Revision = GS->M2MineRevision;
	const int32 MineIndex = M2RequestedMineIndex;
	if (M2MineClientStreamingRevision > 0
		&& (GS->GetM2MineVolumeCount(M2MineClientStreamingIndex) == INDEX_NONE
			|| M2MineClientStreamingRevision != Revision
			|| (bM2MineEntryPending && M2MineClientStreamingIndex != MineIndex)))
	{
		StudyMineLevel::ReleaseMine(GetWorld(), M2MineClientStreamingIndex);
		M2MineClientStreamingRevision = 0;
		M2MineClientStreamingIndex = INDEX_NONE;
	}
	const int32 Expected = GS->GetM2MineVolumeCount(MineIndex);
	if (GS->GetPhase() != EGamePhase::InProgress || Expected == INDEX_NONE || !bM2MineEntryPending)
	{
		return;
	}
	if (M2MineSeenRevision != Revision)
	{
		// 换日清场或新一天首次生成都会改版本；上一天已上报的标志必须作废。
		M2MineSeenRevision = Revision;
		bM2MineReadyReported = false;
		M2MineMeshProgress = 0.f;
	}

	if (bM2MineReadyReported || !StudyMineLevel::AreMineAssetsReady(M2MineAssetPreload)) { return; }
	if (!HasAuthority())
	{
		M2MineClientStreamingRevision = Revision;
		M2MineClientStreamingIndex = MineIndex;
	}
	bool bLoadFailed = false;
	ULevel* MineLevel = StudyMineLevel::EnsureMineLoaded(GetWorld(), MineIndex, bLoadFailed);
	if (bLoadFailed && bM2MineEntryPending)
	{
		bM2MineEntryPending = false;
		ServerRequestMineAction(false, MineIndex);
		UE_LOG(LogTemp, Error, TEXT("[M2Mine] 本端无法加载矿洞关卡，已取消下矿请求"));
	}
	if (!MineLevel || Expected <= 0) { return; }

	bool bFixturesReady = false;
	for (TActorIterator<AMineGenerator> It(GetWorld()); It; ++It)
	{
		if (It->GetLevel() == MineLevel && It->MineRevision == Revision && It->AreFixturesReady())
		{
			bFixturesReady = true;
			break;
		}
	}
	int32 Total = 0;
	int32 Ready = 0;
	for (TActorIterator<ADigVolume> It(GetWorld()); It; ++It)
	{
		if (It->GetLevel() != MineLevel || It->MineRevision != Revision) { continue; }
		++Total;
		if (It->IsMeshReadyForMineEntry())
		{
			++Ready;
		}
	}

	M2MineMeshProgress = FMath::Min(float(Ready) / Expected, .99f);
	if (!bFixturesReady || Total != Expected || Ready != Expected)
	{
		return;
	}

	bM2MineReadyReported = true;
	ServerM2MineMeshesReady(Revision, MineIndex);
	UE_LOG(LogTemp, Log,
		TEXT("[M2Mine] 客户端矿洞网格就绪：%d/%d 块，版本=%d，slot=%d，帧=%llu"),
		Ready, Expected, Revision, LocalPS->GetSlotIndex(),
		static_cast<unsigned long long>(GFrameCounter));
}

void AstudyPlayerController::ServerSetPlayerIdentity_Implementation(const FString& Name, uint8 ColorIndex)
{
	AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!PS || PS->GetSlotIndex() < 0 || bPlayerIdentityAccepted) { return; }
	bPlayerIdentityAccepted = true;
	const FString CleanName = StudyPlayerIdentity::SanitizeName(Name);
	if (!CleanName.IsEmpty()) { PS->SetPlayerName(CleanName); }
	PS->NameColorIndex = StudyPlayerIdentity::SanitizeColor(ColorIndex);
	PS->ForceNetUpdate();
}

bool AstudyPlayerController::IsM2MineEntryLoading() const
{
	return bM2MineEntryPending || (M2MineEntryCompletedAt >= 0.0
		&& FPlatformTime::Seconds() - M2MineEntryCompletedAt < StudyMineLevel::LoadingCompleteDisplaySeconds);
}

float AstudyPlayerController::GetM2MineEntryProgress(int32 Revision) const
{
	if (M2MineEntryCompletedAt >= 0.0) { return 1.f; }
	return M2MineSeenRevision == Revision ? M2MineMeshProgress : 0.f;
}

void AstudyPlayerController::ClientSetM2MineEntryPending_Implementation(bool bPending, bool bEnteredMine, int32 MineIndex)
{
	bM2MineEntryPending = bPending;
	if (bPending)
	{
		M2RequestedMineIndex = MineIndex;
		bM2MineReadyReported = false;
		M2MineMeshProgress = 0.f;
	}
	M2MineEntryCompletedAt = bEnteredMine ? FPlatformTime::Seconds() : -1.0;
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

	// M2 不再绑定 F/G/H/J/Tab 那套临时 HUD 按钮快捷键：
	// 营地交互统一回到角色原有的 E 键 → 附近商人 / 床 / 轮盘对话。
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

void AstudyPlayerController::RequestSetReady(bool bWantsReady)
{
	UE_LOG(LogTemp, Log, TEXT("[M2] RequestSetReady：本地发起请求 ready=%d | NetMode=%d | IsLocal=%d"),
		bWantsReady ? 1 : 0, static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0);

	// 不在本地改 PlayerState.bReady：服务器校验并修改后，由属性复制更新到这里。
	ServerSetReady(bWantsReady, FVector::ZeroVector);
}

void AstudyPlayerController::RequestMineAction(bool bEnterMine, int32 MineIndex)
{
	UE_LOG(LogTemp, Log, TEXT("[M2World] RequestMineAction：本地请求 %s | NetMode=%d | IsLocal=%d"),
		bEnterMine ? TEXT("下矿") : TEXT("提前回营地"), static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0);

	// 只发请求；扣钱、次数、Zone、传送全部由服务器校验后决定。
	ServerRequestMineAction(bEnterMine, MineIndex);
}

void AstudyPlayerController::ServerRequestMineAction_Implementation(bool bEnterMine, int32 MineIndex)
{
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] ServerRequestMineAction：当前不是 M2 联机 GameMode，忽略（%s）"), *GetNameSafe(this));
		return;
	}

	GM->HandleMineActionRequest(this, bEnterMine, MineIndex);
}

void AstudyPlayerController::ServerRequestMiningToolUpgrade_Implementation(int32 TargetLevel)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld()->GetAuthGameMode<AstudyMultiplayerGameMode>())
	{
		GM->HandleMiningToolUpgradeRequest(this, TargetLevel);
	}
}

void AstudyPlayerController::RequestUnload()
{
	UE_LOG(LogTemp, Log, TEXT("[M2Gold] RequestUnload：本地请求卸货 | NetMode=%d"), static_cast<int32>(GetNetMode()));
	ServerRequestUnload();
}

void AstudyPlayerController::RequestSellAllGold()
{
	UE_LOG(LogTemp, Log, TEXT("[M2Gold] RequestSellAllGold：本地请求卖金 | NetMode=%d"), static_cast<int32>(GetNetMode()));
	ServerRequestSellAllGold();
}

void AstudyPlayerController::RequestRouletteBet(int32 BetAmount, EStudyRouletteColor Color)
{
	UE_LOG(LogTemp, Log, TEXT("[M2Roulette] RequestRouletteBet：本地请求押 %s %d 币 | NetMode=%d | IsLocal=%d"),
		StudyRouletteColorName(Color), BetAmount, static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0);

	// 客户端只发请求；金额范围、次数、是否收工、随机结果与到账全部在服务器判定。
	// Only a roulette request may schedule its result dialog; opening another merchant cancels that presentation.
	bM2MayShowRouletteResult = true;
	ServerRequestRouletteBet(BetAmount, Color);
}

void AstudyPlayerController::RequestSellGoldToBuyer()
{
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] RequestSellGoldToBuyer：本地请求正规买家卖金 | NetMode=%d"), static_cast<int32>(GetNetMode()));
	ServerRequestSellGoldToBuyer();
}

void AstudyPlayerController::RequestBorrowLoan(int32 Amount, bool bBank)
{
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] RequestBorrowLoan：本地请求借 %d 币"), Amount);
	ServerRequestBorrowLoan(Amount, bBank);
}

void AstudyPlayerController::RequestRepayLoan(int32 Amount, bool bBank)
{
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] RequestRepayLoan：本地请求还 %d 币"), Amount);
	ServerRequestRepayLoan(Amount, bBank);
}

void AstudyPlayerController::ServerRequestUnload_Implementation()
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleUnloadRequest(this);
	}
}

void AstudyPlayerController::ServerRequestSellAllGold_Implementation()
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleSellAllGoldRequest(this);
	}
}

void AstudyPlayerController::ServerRequestRouletteBet_Implementation(int32 BetAmount, EStudyRouletteColor Color)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleRouletteBetRequest(this, BetAmount, Color);
	}
}

void AstudyPlayerController::ServerRequestSellGoldToBuyer_Implementation()
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleSellGoldToBuyerRequest(this);
	}
}

void AstudyPlayerController::ServerRequestBorrowLoan_Implementation(int32 Amount, bool bBank)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleBorrowLoanRequest(this, Amount, bBank);
	}
}

void AstudyPlayerController::ServerRequestRepayLoan_Implementation(int32 Amount, bool bBank)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleRepayLoanRequest(this, Amount, bBank);
	}
}

void AstudyPlayerController::ClientM2TeleportPawn_Implementation(FVector Location, FRotator Rotation)
{
	if (!IsLocalController())
	{
		return;
	}

	APawn* LocalPawn = GetPawn();
	if (!LocalPawn)
	{
		return;
	}

	if (ACharacter* LocalCharacter = Cast<ACharacter>(LocalPawn))
	{
		if (UCharacterMovementComponent* Move = LocalCharacter->GetCharacterMovement())
		{
			Move->StopMovementImmediately();
		}
	}

	LocalPawn->TeleportTo(Location, Rotation, false, true);
	SetControlRotation(Rotation);
	UE_LOG(LogTemp, Log, TEXT("[M2World] Client 收到服务器传送：本地 Pawn -> loc=%s rot=%s"),
		*Location.ToCompactString(), *Rotation.ToCompactString());
}

void AstudyPlayerController::ServerSetReady_Implementation(bool bWantsReady, FVector BedHint)
{
	// 这段只在服务器执行。即使客户端手改了本地 PlayerState，也影响不到这里读到的服务器副本。
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2] ServerSetReady：当前不是 M2 联机 GameMode，忽略请求（%s）"), *GetNameSafe(this));
		return;
	}

	GM->HandleReadyRequest(this, bWantsReady, BedHint);
}

void AstudyPlayerController::ServerM2MineMeshesReady_Implementation(int32 Revision, int32 MineIndex)
{
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	if (!GS || GS->M2MineRevision != Revision || GS->GetM2MineVolumeCount(MineIndex) <= 0)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2Mine] 忽略过期的客户端矿洞就绪 ACK：Revision=%d，当前=%d（%s）"),
			Revision, GS ? GS->M2MineRevision : -1, *GetNameSafe(this));
		return;
	}

	M2MineReadyRevision = Revision;
	M2ReadyMineIndex = MineIndex;
	const AstudyMultiplayerPlayerState* StudyPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	UE_LOG(LogTemp, Log, TEXT("[M2Mine] 服务器收到客户端矿洞就绪：%s slot=%d 版本=%d 矿块=%d"),
		*GetNameSafe(this), StudyPS ? StudyPS->GetSlotIndex() : -1, Revision, GS->GetM2MineVolumeCount(MineIndex));
}

void AstudyPlayerController::StudyReady()
{
	RequestSetReady(true);
}

void AstudyPlayerController::StudyUnready()
{
	RequestSetReady(false);
}

void AstudyPlayerController::StudyState()
{
	LogM2ClientSnapshot(TEXT("Console"));
}

void AstudyPlayerController::StudyMine()
{
	if (const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		RequestMineAction(!PS->IsInMine());
	}
}

void AstudyPlayerController::StudyUnload()
{
	RequestUnload();
}

void AstudyPlayerController::StudySellGold()
{
	RequestSellAllGold();
}

void AstudyPlayerController::CloseM2MerchantState()
{
	ResetM2BankTransferState();
	M2DialogMerchant = nullptr;
	M2DialogPage = EStudyM2DialogPage::None;
	M2DialogPendingMine = INDEX_NONE;
}

void AstudyPlayerController::ShowM2Message(const FString& Title, const FString& Body)
{
	CloseM2MerchantState();
	if (AstudyCharacter* M2Char = Cast<AstudyCharacter>(GetPawn()))
	{
		M2Char->SetDialogNumberEnabled(0.f);
		M2Char->SetDialogNumberEnabled2(0.f);
		M2Char->OpenOptionDialog(Title, Body, { TEXT("知道了") });
		M2Char->SetDialogMerchant(nullptr);
		if (Body.Len() > 220)
		{
			M2Char->SetDialogBodyScrollable(true);
		}
	}
}

void AstudyPlayerController::ClientM2Message_Implementation(const FString& Title, const FString& Body)
{
	if (!IsLocalController())
	{
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2Merchant] 收到服务器消息「%s」：%s"), *Title, *Body.ReplaceCharWithEscapedChar());
	// Even a late server rejection must not replace a bed/other merchant page.
	if (Title == TEXT("轮盘结果"))
	{
		const bool bMayShow = bM2MayShowRouletteResult;
		bM2MayShowRouletteResult = false;
		if (!bMayShow) { return; }
	}
	ShowM2Message(Title, Body);
}

void AstudyPlayerController::ClientM2MorningReport_Implementation(int32 FinishedDay, const FString& Body)
{
	// Reliable per-controller RPC. On reconnect the host replays the original seat's reports;
	// retain only an in-memory read cursor scoped to the reconnect credential (not a save file).
	const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	const UStudyReconnectSubsystem* Reconnect = GI ? GI->GetSubsystem<UStudyReconnectSubsystem>() : nullptr;
	const int32 ReadDay = Reconnect ? Reconnect->GetLastReadMorningDay() : 0;
	if (!IsLocalController() || FinishedDay <= FMath::Max(LastM2MorningReportReceivedDay, ReadDay)
		|| FinishedDay >= AstudyGameState::TotalDays || Body.IsEmpty())
	{
		return;
	}
	LastM2MorningReportReceivedDay = FinishedDay;
	M2PendingMorningReports.Add({ FinishedDay, Body });
	UE_LOG(LogTemp, Log, TEXT("[M2Report] Received day=%d chars=%d"), FinishedDay, Body.Len());
}

void AstudyPlayerController::TryShowM2MorningReport()
{
	if (!GetWorld()) { return; }
	AstudyCharacter* ReportCharacter = Cast<AstudyCharacter>(GetPawn());
	UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	// Mark read only after the modal has closed; a disconnect while it remains open leaves it unread.
	if (ActiveM2MorningReportDay > 0 && ReportCharacter && !ReportCharacter->IsDialogOpen())
	{
		if (UStudyReconnectSubsystem* Reconnect = GI ? GI->GetSubsystem<UStudyReconnectSubsystem>() : nullptr)
		{
			Reconnect->RememberReadMorningDay(ActiveM2MorningReportDay);
		}
		ActiveM2MorningReportDay = 0;
	}
	if (M2PendingMorningReports.IsEmpty()) { return; }
	const AstudyGameState* GS = GetWorld()->GetGameState<AstudyGameState>();
	const ABagHUD* HUD = Cast<ABagHUD>(GetHUD());
	const FM2PendingMorningReport& Pending = M2PendingMorningReports[0];
	if (!GS || GS->GetPhase() != EGamePhase::InProgress || GS->GetDayIndex() <= Pending.FinishedDay
		|| !ReportCharacter || !HUD || ReportCharacter->IsDialogOpen() || ReportCharacter->IsTransitioning()
		|| ReportCharacter->IsGameplayInputBlocked() || IsM2MineEntryLoading()
		|| HUD->IsMenuOpen() || HUD->IsHandicraftPanelOpen() || (GI && GI->bRoomTravelPending))
	{
		return;
	}

	// Do not leave stale merchant state/timers behind. This report has just one "知道了" option.
	CloseM2MerchantState();
	bM2MayShowRouletteResult = false;
	GetWorldTimerManager().ClearTimer(M2RouletteResultTimer);
	ReportCharacter->OpenMorningReport(Pending.Body);
	LastM2MorningReportShownDay = Pending.FinishedDay;
	ActiveM2MorningReportDay = Pending.FinishedDay;
	M2PendingMorningReports.RemoveAt(0);
	UE_LOG(LogTemp, Log, TEXT("[M2Report] Shown day=%d on morning=%d"),
		LastM2MorningReportShownDay, GS->GetDayIndex());
}

void AstudyPlayerController::ClientM2RouletteSpin_Implementation(const FStudyRouletteSpinPlan& Plan)
{
	if (!IsLocalController() || !GetWorld()) { return; }
	for (TActorIterator<ARouletteTable> It(GetWorld()); It; ++It)
	{
		if (It->GetLevel() == GetWorld()->PersistentLevel)
		{
			It->PlayM2ResultSpin(Plan);
			break;
		}
	}
}

void AstudyPlayerController::ClientM2RouletteOutcome_Implementation(const FString& Body, bool bWon)
{
	if (!IsLocalController() || !GetWorld()) { return; }
	FString Title = TEXT("轮盘赌台");
	float Remaining = 0.f;
	for (TActorIterator<ARouletteTable> It(GetWorld()); It; ++It)
	{
		if (It->GetLevel() != GetWorld()->PersistentLevel) { continue; }
		Title = It->DisplayName;
		Remaining = It->GetRemainingSpinSeconds();
		break;
	}
	const AstudyGameState* State = GetWorld()->GetGameState<AstudyGameState>();
	const int32 SpinDay = State ? State->GetDayIndex() : INDEX_NONE;
	FTimerDelegate Display = FTimerDelegate::CreateWeakLambda(this, [this, Title, Body, SpinDay, bWon]()
	{
		const AstudyGameState* ActualState = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
		const AstudyCharacter* Viewer = Cast<AstudyCharacter>(GetPawn());
		const bool bOtherDialog = Viewer && Viewer->IsDialogOpen() && Viewer->GetDialogTitle() != Title;
		const bool bMayShow = bM2MayShowRouletteResult;
		bM2MayShowRouletteResult = false;
		if (bWon) { UGameplayStatics::PlaySound2D(this, StudySounds::Cash(), 0.9f); }
		if (bMayShow && !bOtherDialog && ActualState && ActualState->GetPhase() == EGamePhase::InProgress
			&& ActualState->GetDayIndex() == SpinDay)
		{
			ShowM2Message(Title, Body);
		}
	});
	if (Remaining > 0.01f) { GetWorldTimerManager().SetTimer(M2RouletteResultTimer, Display, Remaining, false); }
	else { Display.ExecuteIfBound(); }
}

bool AstudyPlayerController::BeginM2MerchantInteraction(AMerchant* Merchant, AstudyCharacter* InCharacter)
{
	if (!Merchant || !InCharacter)
	{
		return false;
	}
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	if (!PS || !GS)
	{
		return false;
	}
	if (Merchant->Kind != EMerchantKind::Roulette)
	{
		bM2MayShowRouletteResult = false;
		GetWorldTimerManager().ClearTimer(M2RouletteResultTimer);
	}
	const bool bWaitingLobby = GS->GetPhase() == EGamePhase::WaitingToStart;
	if (GS->GetPhase() != EGamePhase::InProgress && !(bWaitingLobby && Merchant->Kind == EMerchantKind::Bed))
	{
		ShowM2Message(TEXT("营地"), bWaitingLobby
			? TEXT("房间正在等待开局，请先到床边准备；正式开始后商人们才营业。")
			: TEXT("对局已经锁定，商人们都收摊了。"));
		return true;
	}
	if (Merchant->HasCampAppearance() && !Merchant->IsHidden() && Merchant->IsInRange(InCharacter))
	{
		Merchant->PlayMerchantInteraction();
		ServerPlayCampMerchantInteraction(Merchant);
	}
	ResetM2BankTransferState();
	if (Merchant->UsesSharedEconomyDialog())
	{
		CloseM2MerchantState();
		return Merchant->Interact(InCharacter);
	}
	M2DialogMerchant = Merchant;
	M2DialogPendingMine = INDEX_NONE;
	M2DialogPage = EStudyM2DialogPage::MerchantMain;
	OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain);
	Merchant->PlayOpeningFoley(InCharacter);
	return true;
}

void AstudyPlayerController::ServerPlayCampMerchantInteraction_Implementation(AMerchant* Merchant)
{
	UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!World || !IsValid(Merchant) || Merchant->GetLevel() != World->PersistentLevel
		|| !GetPawn() || !M2CanUseCampService(GS, PS)
		|| Merchant->IsHidden() || !Merchant->HasCampAppearance())
	{
		return;
	}
	FVector ViewLocation;
	FRotator ViewRotation;
	GetPlayerViewPoint(ViewLocation, ViewRotation);
	if (Merchant->GetComponentsBoundingBox(true).ComputeSquaredDistanceToPoint(ViewLocation)
		<= FMath::Square(AMerchant::NpcInteractionReachCm))
	{
		Merchant->MulticastMerchantInteraction();
	}
}

void AstudyPlayerController::OpenM2MerchantPage(EStudyM2DialogPage Page, const FString& Warning)
{
	AstudyCharacter* M2Char = Cast<AstudyCharacter>(GetPawn());
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	AMerchant* Merchant = M2DialogMerchant.Get();
	if (!M2Char || !PS || !GS || !Merchant)
	{
		CloseM2MerchantState();
		return;
	}
	const bool bWaitingLobby = GS->GetPhase() == EGamePhase::WaitingToStart;
	if (GS->GetPhase() != EGamePhase::InProgress && !(bWaitingLobby && Merchant->Kind == EMerchantKind::Bed))
	{
		ShowM2Message(TEXT("营地"), bWaitingLobby
			? TEXT("房间正在等待开局，请先到床边准备；正式开始后商人们才营业。")
			: TEXT("对局已经锁定，商人们都收摊了。"));
		return;
	}

	M2DialogPage = Page;
	const bool bBank = Merchant->IsBankManager();
	const StudyRules::FLoanTerms Terms = StudyRules::LoanTerms(bBank);
	const FString Title = Merchant->DisplayName.IsEmpty() ? FString(TEXT("商人")) : Merchant->DisplayName;
	auto OpenOptions = [M2Char, Merchant, Title](const FString& Body, const TArray<FString>& Options)
	{
		M2Char->SetDialogNumberEnabled(0.f);
		M2Char->SetDialogNumberEnabled2(0.f);
		M2Char->OpenOptionDialog(Title, Body, Options);
		M2Char->SetDialogMerchant(Merchant);
		if (Body.Len() > 220)
		{
			M2Char->SetDialogBodyScrollable(true);
		}
	};
	auto OpenNumber = [M2Char, Merchant, Title](const FString& Body, int32 MaxValue, const FString& Label,
		const FString& Hint, const FString& Unit, float Prefill)
	{
		const float SafeMax = static_cast<float>(FMath::Max(MaxValue, 0));
		M2Char->SetDialogNumberStyle(Label, Hint, Unit);
		M2Char->SetDialogNumberEnabled(SafeMax);
		M2Char->SetDialogNumberEnabled2(0.f);
		M2Char->OpenNumberDialog(Title, Body, Hint, SafeMax);
		M2Char->SetDialogNumberPrefill(Prefill);
		M2Char->SetDialogMerchant(Merchant);
		if (Body.Len() > 220)
		{
			M2Char->SetDialogBodyScrollable(true);
		}
	};

	auto AppendWarning = [&Warning](FString& Body)
	{
		if (!Warning.IsEmpty())
		{
			Body = Warning + TEXT("\n\n") + Body;
		}
	};

	switch (Page)
	{
	case EStudyM2DialogPage::MineConfirm:
	{
		if (Merchant->Kind != EMerchantKind::BuyMineRight || !StudyMineLevel::IsValidMineIndex(M2DialogPendingMine))
		{
			CloseM2MerchantState();
			return;
		}
		const int32 Gap = StudyMerchantDialog::MineTierGap(M2DialogPendingMine, PS->MiningToolLevel);
		if (Gap <= 0 || !M2CanUseMineManager(GS, PS))
		{
			M2DialogPendingMine = INDEX_NONE;
			OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain);
			return;
		}
		OpenOptions(StudyMerchantDialog::MineWarning(Gap), StudyMerchantDialog::MineConfirmOptions());
		return;
	}
	case EStudyM2DialogPage::BankerBorrowAmount:
	{
		if (GS->GetClockMinutes() >= StudyRules::DayEndMinutes - 0.01f)
		{
			OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain, TEXT("贷款和还款已收工，只办理银行转账。"));
			return;
		}
		const int32 Room = StudyRules::LoanRoom(PS->LoanAt(bBank), Terms.Limit);
		if (Room <= 0)
		{
			if (bBank) { OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain, TEXT("银行额度已用完，请先还款。")); }
			else { OpenM2EmergencyMineLoanPage(); }
			return;
		}
		FString Body = FString::Printf(
			TEXT("最多还能借 %d 币。当前欠款 %d 币，手头现金 %d 币。\n日息 %d%%，利滚利，每天 08:00 滚一次。\n\n要借多少？"),
			Room, FMath::RoundToInt(PS->LoanAt(bBank)), PS->Cash, FMath::RoundToInt(Terms.DailyRate * 100.f));
		AppendWarning(Body);
		OpenNumber(Body, Room, TEXT("借"), TEXT("借款金额"), TEXT("币"), static_cast<float>(FMath::Min(1000, Room)));
		return;
	}
	case EStudyM2DialogPage::BankerRepayAmount:
	{
		if (GS->GetClockMinutes() >= StudyRules::DayEndMinutes - 0.01f)
		{
			OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain, TEXT("贷款和还款已收工，只办理银行转账。"));
			return;
		}
		const int32 Owed = FMath::CeilToInt(PS->LoanAt(bBank));
		const int32 Payable = FMath::Min(PS->Cash, Owed);
		if (Owed <= 0)
		{
			ShowM2Message(Title, TEXT("你在我这里没有欠款。"));
			return;
		}
		if (Payable <= 0)
		{
			ShowM2Message(Title, TEXT("你手头没有现金，拿什么还？"));
			return;
		}
		FString Body = FString::Printf(
			TEXT("当前欠款 %d 币，手头现金 %d 币；这次最多能还 %d 币。\n\n要还多少？"),
			Owed, PS->Cash, Payable);
		AppendWarning(Body);
		OpenNumber(Body, Payable, TEXT("还"), TEXT("还款金额"), TEXT("币"), static_cast<float>(FMath::Min(1000, Payable)));
		return;
	}
	case EStudyM2DialogPage::MerchantMain:
	default:
		break;
	}

	switch (Merchant->Kind)
	{
	case EMerchantKind::Blacksmith:
	{
		const int32 Level = PS->MiningToolLevel;
		OpenOptions(StudyMerchantDialog::BlacksmithBody(Level),
			StudyMerchantDialog::BlacksmithOptions(Level));
		return;
	}
	case EMerchantKind::MineGuide:
		if (PS->IsInMine())
		{
			OpenOptions(FString::Printf(TEXT("要提前上去吗？还是再挖一会儿。\n\n这里已经存放：%.1f g 黄金\n回到营地会自动结算。"), PS->StashedGoldGrams),
				{ TEXT("我要提前返回营地"), TEXT("继续挖矿") });
		}
		else
		{
			OpenOptions(TEXT("你现在不在矿洞里。"), { TEXT("知道了") });
		}
		return;
	case EMerchantKind::BuyMineRight:
	{
		FString Body = StudyMerchantDialog::MineBody(PS->Cash, PS->RightsBoughtToday, AstudyGameState::MaxMineRightsPerDay) + TEXT("\n\n");
		if (M2CanUseMineManager(GS, PS))
		{
			Body += TEXT("要现在买开采权下矿吗？");
			if (PS->IsReady()) { Body += TEXT("\n你已准备休息；重新下矿会自动取消准备。"); }
			AppendWarning(Body);
			OpenOptions(Body, StudyMerchantDialog::MineOptions());
		}
		else
		{
			if (PS->IsInMine()) { Body += TEXT("你已经在矿洞里了。"); }
			else if (PS->RightsBoughtToday >= AstudyGameState::MaxMineRightsPerDay) { Body += TEXT("今天的开采权已经用完了，明天再来。"); }
			else { Body += TEXT("已经到 20:00 收工时间了，明天再来。"); }
			AppendWarning(Body);
			OpenOptions(Body, { TEXT("离开") });
		}
		return;
	}
	case EMerchantKind::Bed:
	{
		if (GS->GetPhase() == EGamePhase::WaitingToStart)
		{
			FString Body = FString::Printf(
				TEXT("房间等待开始：第 1 天 08:00，时钟已冻结。\n已准备 %d/%d 人。\n\n"
					"在场玩家全部准备后开始计时，房主也可以独自开局。开局后仅允许原玩家重连。"),
				GS->GetReadyPlayerCount(), GS->ReadyTarget);
			if (PS->IsReady())
			{
				Body += TEXT("\n\n你已经准备好开局，正在等其他玩家。");
				OpenOptions(Body, { TEXT("取消准备"), TEXT("离开") });
			}
			else
			{
				Body += TEXT("\n\n要准备开局吗？");
				OpenOptions(Body, { TEXT("准备开局"), TEXT("离开") });
			}
			return;
		}

		FString Body = FString::Printf(TEXT("现在已经 第 %d/%d 天。\n已准备 %d/%d 人。\n\n"),
			GS->GetDayIndex(), AstudyGameState::TotalDays, GS->GetReadyPlayerCount(), GS->ReadyTarget);
		if (PS->IsReady())
		{
			Body += TEXT("你已经准备好了，正在等其他玩家。取消准备后可以继续在营地里活动。");
			OpenOptions(Body, { TEXT("取消准备"), TEXT("离开") });
		}
		else
		{
			Body += GS->GetDayIndex() >= AstudyGameState::TotalDays
				? TEXT("今天是最后一天。到 20:00 且全员上床后进行最终资产结算；可以提前准备。")
				: TEXT("全员上床后进入下一天。等待时按 E 可以起床。");
			OpenOptions(Body, { TEXT("上床睡觉"), TEXT("离开") });
		}
		return;
	}
	case EMerchantKind::BankManager:
	case EMerchantKind::Banker:
	{
		if (GS->GetClockMinutes() >= StudyRules::DayEndMinutes - 0.01f)
		{
			if (!bBank)
			{
				OpenOptions(TEXT("放贷处已收工，明天再来吧。"), { TEXT("离开") });
				return;
			}
			FString Body = FString::Printf(TEXT("贷款和还款已收工，银行行长仍可办理玩家间现金转账。\n\n当前现金：%d 币，手续费 0 币。"), PS->Cash);
			AppendWarning(Body);
			M2BankTransferMenuIndex = 0;
			OpenOptions(Body, { TEXT("转账"), TEXT("离开") });
			return;
		}
		const int32 Owed = FMath::CeilToInt(PS->LoanAt(bBank));
		const int32 Room = StudyRules::LoanRoom(PS->LoanAt(bBank), Terms.Limit);
		FString Body = StudyMerchantDialog::BankBody(PS->Cash, Owed, Terms.Limit, Room, Terms.DailyRate, StudyRules::LoanInterest(PS->LoanAt(bBank), Terms.DailyRate));
		AppendWarning(Body);
		TArray<FString> Options = StudyMerchantDialog::BankOptions(Owed > 0);
		if (bBank)
		{
			Body += TEXT("\n\n可办理玩家间现金转账，手续费 0 币。");
			M2BankTransferMenuIndex = Options.Num() - 1;
			Options.Insert(TEXT("转账"), M2BankTransferMenuIndex);
		}
		OpenOptions(Body, Options);
		return;
	}
	default:
		OpenOptions(TEXT("这个柜台现在还没有开放。"), { TEXT("知道了") });
		return;
	}
}

bool AstudyPlayerController::HandleM2DialogOption(AMerchant* Merchant, int32 Index)
{
	if (!Merchant || M2DialogPage == EStudyM2DialogPage::None || M2DialogMerchant.Get() != Merchant)
	{
		return false;
	}
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	if (!PS || !GS)
	{
		CloseM2MerchantState();
		return false;
	}

	if (HandleM2BankTransferOption(Merchant, Index) || HandleM2EmergencyMineLoanOption(Merchant, Index))
	{
		return true;
	}

	if (M2DialogPage == EStudyM2DialogPage::MineConfirm)
	{
		const int32 MineIndex = M2DialogPendingMine;
		CloseM2MerchantState();
		if (Index == 0 && Merchant->Kind == EMerchantKind::BuyMineRight && StudyMineLevel::IsValidMineIndex(MineIndex) && M2CanUseMineManager(GS, PS))
		{
			RequestMineAction(true, MineIndex);
		}
		return true;
	}

	// 其余页面只有 MerchantMain 会产生“选项”回调；金额页应走 HandleM2DialogNumber。
	if (M2DialogPage != EStudyM2DialogPage::MerchantMain)
	{
		return false;
	}

	switch (Merchant->Kind)
	{
	case EMerchantKind::Blacksmith:
		CloseM2MerchantState();
		if (Index == 0 && PS->MiningToolLevel < StudyRules::MaxMiningToolLevel && M2CanUseCampService(GS, PS))
		{
			ServerRequestMiningToolUpgrade(PS->MiningToolLevel + 1);
		}
		return true;
	case EMerchantKind::MineGuide:
		CloseM2MerchantState();
		if (Index == 0 && PS->IsInMine()) { RequestMineAction(false); }
		return true;
	case EMerchantKind::BuyMineRight:
		if (StudyMineLevel::IsValidMineIndex(Index) && M2CanUseMineManager(GS, PS))
		{
			if (StudyMerchantDialog::MineTierGap(Index, PS->MiningToolLevel) > 0)
			{
				M2DialogPendingMine = Index;
				OpenM2MerchantPage(EStudyM2DialogPage::MineConfirm);
				return true;
			}
			CloseM2MerchantState();
			RequestMineAction(true, Index);
		}
		else
		{
			CloseM2MerchantState();
		}
		return true;
	case EMerchantKind::Bed:
		if (Index == 0 && (GS->GetPhase() == EGamePhase::InProgress
			|| GS->GetPhase() == EGamePhase::WaitingToStart))
		{
			const bool bWantsReady = !PS->IsReady();
			const FVector BedHint = Merchant->GetActorLocation();
			CloseM2MerchantState();
			ServerSetReady(bWantsReady, BedHint);
			return true;
		}
		CloseM2MerchantState();
		return true;
	case EMerchantKind::BankManager:
	case EMerchantKind::Banker:
		if (Merchant->IsBankManager() && M2BankTransferMenuIndex != INDEX_NONE && Index == M2BankTransferMenuIndex)
		{
			OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferRecipient);
			return true;
		}
		if (GS->GetClockMinutes() >= StudyRules::DayEndMinutes - 0.01f)
		{
			if (M2BankTransferMenuIndex > 0 && Index >= 0 && Index < M2BankTransferMenuIndex)
			{
				OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain, TEXT("贷款和还款已收工，只办理银行转账。"));
			}
			else { CloseM2MerchantState(); }
			return true;
		}
		if (Index == 0)
		{
			OpenM2MerchantPage(EStudyM2DialogPage::BankerBorrowAmount);
		}
		else if (Index == 1 && FMath::CeilToInt(PS->LoanAt(Merchant->IsBankManager())) > 0)
		{
			if (PS->Cash <= 0)
			{
				ShowM2Message(Merchant->DisplayName, TEXT("你手头没有现金，拿什么还？"));
			}
			else
			{
				OpenM2MerchantPage(EStudyM2DialogPage::BankerRepayAmount);
			}
		}
		else
		{
			CloseM2MerchantState();
		}
		return true;
	default:
		CloseM2MerchantState();
		return true;
	}
}

bool AstudyPlayerController::HandleM2DialogNumber(AMerchant* Merchant, float Value)
{
	if (!Merchant || M2DialogPage == EStudyM2DialogPage::None || M2DialogMerchant.Get() != Merchant)
	{
		return false;
	}
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	if (!PS || !GS)
	{
		CloseM2MerchantState();
		return false;
	}

	const bool bBank = Merchant->IsBankManager();
	if (HandleM2BankTransferNumber(Value))
	{
		return true;
	}

	if ((M2DialogPage == EStudyM2DialogPage::BankerBorrowAmount || M2DialogPage == EStudyM2DialogPage::BankerRepayAmount)
		&& GS->GetClockMinutes() >= StudyRules::DayEndMinutes - 0.01f)
	{
		OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain, TEXT("贷款和还款已收工，本次没有扣款或记债。"));
		return true;
	}

	if (M2DialogPage == EStudyM2DialogPage::BankerBorrowAmount)
	{
		const int32 Room = StudyRules::LoanRoom(PS->LoanAt(bBank), StudyRules::LoanTerms(bBank).Limit);
		const int32 Amount = FMath::RoundToInt(Value);
		if (Room <= 0 || Amount <= 0 || Amount > Room)
		{
			OpenM2MerchantPage(EStudyM2DialogPage::BankerBorrowAmount,
				FString::Printf(TEXT("借款金额要在 1 ~ %d 币之间。"), Room));
			return true;
		}
		CloseM2MerchantState();
		RequestBorrowLoan(Amount, bBank);
		return true;
	}
	if (M2DialogPage == EStudyM2DialogPage::BankerRepayAmount)
	{
		const int32 Owed = FMath::CeilToInt(PS->LoanAt(Merchant->IsBankManager()));
		const int32 Payable = FMath::Min(PS->Cash, Owed);
		const int32 Amount = FMath::RoundToInt(Value);
		if (Payable <= 0 || Amount <= 0 || Amount > Payable)
		{
			OpenM2MerchantPage(EStudyM2DialogPage::BankerRepayAmount,
				FString::Printf(TEXT("还款金额要在 1 ~ %d 币之间。"), Payable));
			return true;
		}
		CloseM2MerchantState();
		RequestRepayLoan(Amount, bBank);
		return true;
	}
	return false;
}

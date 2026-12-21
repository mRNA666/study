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
#include "Engine/World.h"
#include "studyMultiplayerGameMode.h"
#include "studyMultiplayerPlayerState.h"
#include "studyGameState.h"
#include "InputCoreTypes.h"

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

	// M2 最小 HUD 的快捷键。只对拥有 AstudyMultiplayerPlayerState 的本地玩家生效，
	// 旧单机 Camp 没这类 PlayerState，两个处理函数会直接返回。
	if (IsLocalPlayerController() && InputComponent)
	{
		InputComponent->BindKey(EKeys::F, IE_Pressed, this, &AstudyPlayerController::OnM2ReadyKey);
		InputComponent->BindKey(EKeys::Tab, IE_Pressed, this, &AstudyPlayerController::OnM2CursorKey);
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

void AstudyPlayerController::RequestSetReady(bool bWantsReady)
{
	UE_LOG(LogTemp, Log, TEXT("[M2] RequestSetReady：本地发起请求 ready=%d | NetMode=%d | IsLocal=%d"),
		bWantsReady ? 1 : 0, static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0);

	// 不在本地改 PlayerState.bReady：服务器校验并修改后，由属性复制更新到这里。
	ServerSetReady(bWantsReady);
}

void AstudyPlayerController::ServerSetReady_Implementation(bool bWantsReady)
{
	// 这段只在服务器执行。即使客户端手改了本地 PlayerState，也影响不到这里读到的服务器副本。
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2] ServerSetReady：当前不是 M2 联机 GameMode，忽略请求（%s）"), *GetNameSafe(this));
		return;
	}

	GM->HandleReadyRequest(this, bWantsReady);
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

void AstudyPlayerController::OnM2ReadyKey()
{
	AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!PS)
	{
		return;
	}

	const bool bWantsReady = !PS->IsReady();
	UE_LOG(LogTemp, Log, TEXT("[M2HUD] 按 F：slot=%d 当前 ready=%d -> 请求 ready=%d"),
		PS->GetSlotIndex(), PS->IsReady() ? 1 : 0, bWantsReady ? 1 : 0);
	RequestSetReady(bWantsReady);
}

void AstudyPlayerController::OnM2CursorKey()
{
	// Tab 在旧单机里还由 Character 的 OnRankPressed 处理；这里只接管 M2 联机客户端。
	if (!GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		return;
	}

	ToggleM2CursorMode();
}

void AstudyPlayerController::ToggleM2CursorMode()
{
	const bool bEnterMouseMode = !bShowMouseCursor;
	SetShowMouseCursor(bEnterMouseMode);

	if (bEnterMouseMode)
	{
		FInputModeGameAndUI Mode;
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		Mode.SetHideCursorDuringCapture(false);
		SetInputMode(Mode);
	}
	else
	{
		SetInputMode(FInputModeGameOnly());
	}

	UE_LOG(LogTemp, Log, TEXT("[M2HUD] 鼠标模式 -> %s（Tab 切换；F 在任何模式下都可准备/取消）"),
		bEnterMouseMode ? TEXT("开") : TEXT("关"));
}

void AstudyPlayerController::LogM2ClientSnapshot(const FString& Label) const
{
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!GS)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2][%s] Client：没有 AstudyGameState（NetMode=%d）"),
			*Label, static_cast<int32>(GetNetMode()));
		return;
	}

	UE_LOG(LogTemp, Log,
		TEXT("[M2][%s] Client：NetMode=%d IsLocalController=%d LocalSlot=%d | Phase=%d Day=%d Clock=%.2f Ready=%d/%d Rate=%.3f Multiplier=%.3f Strict=%.3f Quota=%.1f ShelfDay=%d Shelf=%d"),
		*Label, static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0,
		LocalPS ? LocalPS->GetSlotIndex() : -1,
		static_cast<int32>(GS->GetPhase()), GS->GetDayIndex(), GS->GetClockMinutes(),
		GS->GetReadyPlayerCount(), AstudyGameState::MaxPlayers,
		GS->BlackMarketDailyRate, GS->BlackMarketMultiplier, GS->FenceStrictness,
		GS->BuyerQuotaGrams, GS->ShelfDay, GS->Shelf.Num());

	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		const AstudyMultiplayerPlayerState* PS = nullptr;
		for (APlayerState* Candidate : GS->PlayerArray)
		{
			const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(Candidate);
			if (StudyPS && StudyPS->GetSlotIndex() == Slot)
			{
				PS = StudyPS;
				break;
			}
		}

		if (!PS)
		{
			UE_LOG(LogTemp, Warning, TEXT("[M2][%s] Client：slot %d 缺失"), *Label, Slot);
			continue;
		}

		UE_LOG(LogTemp, Log,
			TEXT("[M2][%s] Client：slot=%d name=%s cash=%d gold=%.1f stash=%.2f bag=%d favor=%d loan=%.1f rights=%d bets=%d rejected=%d ready=%d alive=%d trips=%d profit=%d"),
			*Label, Slot, *PS->GetPlayerName(), PS->Cash, PS->GoldGrams, PS->StashedGoldGrams,
			PS->HandicraftBag.Num(), PS->FenceFavor, PS->LoanBalance,
			PS->RightsBoughtToday, PS->RouletteBetsToday, PS->bBuyerRejectedToday ? 1 : 0,
			PS->IsReady() ? 1 : 0, PS->IsAlive() ? 1 : 0, PS->MyTrips, PS->RouletteProfit);
	}
}

bool AstudyPlayerController::ValidateM2ClientSnapshot(int32 Phase) const
{
#if !UE_BUILD_SHIPPING
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	FString Failure;

	auto Expect = [&Failure](bool bCondition, const TCHAR* What)
	{
		if (!bCondition && Failure.IsEmpty())
		{
			Failure = What;
		}
	};

	Expect(GS != nullptr, TEXT("GameState 不存在"));
	Expect(LocalPS != nullptr && LocalPS->GetSlotIndex() >= 0 && LocalPS->GetSlotIndex() < AstudyGameState::MaxPlayers,
		TEXT("本地 PlayerState 没有有效座位号"));
	if (!GS || !LocalPS)
	{
		if (!Failure.IsEmpty())
		{
			UE_LOG(LogTemp, Warning, TEXT("[M2Smoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		}
		return false;
	}

	// ---------------- 共享状态 ----------------
	Expect(GS->GetPhase() == EGamePhase::InProgress, TEXT("共享 Phase 不是 InProgress"));
	Expect(GS->PlayerArray.Num() == AstudyGameState::MaxPlayers, TEXT("客户端看到的 PlayerArray 不是 4 人"));

	const int32 ExpectedDay = (Phase == 3) ? 2 : 1;
	Expect(GS->GetDayIndex() == ExpectedDay, TEXT("共享 DayIndex 与预期不符"));
	Expect(GS->GetClockMinutes() >= AstudyGameState::DayStartMinutes && GS->GetClockMinutes() <= AstudyGameState::DayEndMinutes,
		TEXT("共享 ClockMinutes 不在 08:00~20:00"));
	if (Phase == 3)
	{
		Expect(GS->GetClockMinutes() < AstudyGameState::DayStartMinutes + 40.f, TEXT("换天后时钟没有回到 08:00 附近"));
	}

	Expect(FMath::IsNearlyEqual(GS->BlackMarketDailyRate, 0.65f, 0.0001f), TEXT("共享 BlackMarketDailyRate 初始值不符"));
	Expect(FMath::IsNearlyEqual(GS->BlackMarketMultiplier, 1.f, 0.0001f), TEXT("共享 BlackMarketMultiplier 初始值不符"));
	Expect(FMath::IsNearlyEqual(GS->FenceStrictness, 0.f, 0.0001f), TEXT("共享 FenceStrictness 初始值不符"));
	Expect(FMath::IsNearlyEqual(GS->BuyerQuotaGrams, 2000.f, 0.0001f), TEXT("共享 BuyerQuotaGrams 初始值不符"));
	Expect(GS->ShelfDay == 0 && GS->Shelf.Num() == 0, TEXT("共享 Shelf 应为空且 ShelfDay=0"));

	// ---------------- 四名玩家的独立状态 ----------------
	const AstudyMultiplayerPlayerState* BySlot[AstudyGameState::MaxPlayers] = { nullptr, nullptr, nullptr, nullptr };
	int32 SeenReady = 0;
	for (APlayerState* Candidate : GS->PlayerArray)
	{
		const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(Candidate);
		Expect(StudyPS != nullptr, TEXT("PlayerArray 里有非 AstudyMultiplayerPlayerState"));
		if (!StudyPS)
		{
			continue;
		}

		const int32 Slot = StudyPS->GetSlotIndex();
		Expect(Slot >= 0 && Slot < AstudyGameState::MaxPlayers && BySlot[Slot] == nullptr,
			TEXT("PlayerState 的 SlotIndex 不是唯一的 0-3"));
		if (Slot >= 0 && Slot < AstudyGameState::MaxPlayers && BySlot[Slot] == nullptr)
		{
			BySlot[Slot] = StudyPS;
			if (StudyPS->IsReady())
			{
				SeenReady++;
			}
		}
	}

	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		Expect(BySlot[Slot] != nullptr, TEXT("缺少某个座位的 PlayerState"));
	}
	Expect(GS->GetReadyPlayerCount() == SeenReady, TEXT("共享 ReadyPlayerCount 与实际准备人数不一致"));

	const bool bSeeded = (Phase == 1 || Phase == 2 || Phase == 3);
	const bool bDayResetDone = (Phase == 3);
	const int32 ExpectedReadyCount = (Phase == 1) ? 1 : 0;
	Expect(GS->GetReadyPlayerCount() == ExpectedReadyCount, TEXT("共享 ReadyPlayerCount 与当前阶段预期不符"));

	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		const AstudyMultiplayerPlayerState* PS = BySlot[Slot];
		if (!PS)
		{
			continue;
		}

		const bool bSeededAssetPlayer = bSeeded && Slot == 1;
		const bool bPendingDailyMarkers = (Phase == 1 || Phase == 2) && Slot == 0;
		const bool bExpectedReady = (Phase == 1) && Slot == 0;
		const bool bAlive = PS->IsAlive();

		Expect(bAlive, TEXT("PlayerState bAlive 初始应为 true"));
		Expect(PS->IsReady() == bExpectedReady, TEXT("某人的 bReady 与阶段预期不符"));
		Expect(PS->RightsBoughtToday == (bPendingDailyMarkers ? 1 : 0), TEXT("RightsBoughtToday 未按预期复制/清零"));
		Expect(PS->RouletteBetsToday == (bPendingDailyMarkers ? 1 : 0), TEXT("RouletteBetsToday 未按预期复制/清零"));
		Expect(PS->bBuyerRejectedToday == bPendingDailyMarkers, TEXT("bBuyerRejectedToday 未按预期复制/清零"));

		if (bSeededAssetPlayer)
		{
			Expect(PS->Cash == 3456, TEXT("slot1 的 Cash 没有正确复制/跨天保留"));
			Expect(FMath::IsNearlyEqual(PS->GoldGrams, 12.5f, 0.001f), TEXT("slot1 的 GoldGrams 没有正确复制/跨天保留"));
			Expect(FMath::IsNearlyEqual(PS->StashedGoldGrams, 3.25f, 0.001f), TEXT("slot1 的 StashedGoldGrams 没有正确复制/跨天保留"));
			Expect(FMath::IsNearlyEqual(PS->LoanBalance, 1000.f, 0.001f), TEXT("slot1 的 LoanBalance 没有正确复制/跨天保留"));
			Expect(PS->FenceFavor == 48, TEXT("slot1 的 FenceFavor 没有正确复制/跨天保留"));
			Expect(PS->MyTrips == 2 && PS->RouletteProfit == -125, TEXT("slot1 的赛季统计没有正确复制/跨天保留"));
			Expect(PS->HandicraftBag.Num() == 1, TEXT("slot1 的工艺品背包数量不是 1"));
			if (PS->HandicraftBag.Num() == 1)
			{
				const FHandicraftItem& Item = PS->HandicraftBag[0];
				Expect(Item.Category == 2, TEXT("背包道具 Category 复制不符"));
				Expect(FMath::IsNearlyEqual(Item.NominalGrams, 10.f, 0.001f), TEXT("背包道具 NominalGrams 复制不符"));
				Expect(FMath::IsNearlyEqual(Item.RealPurity, 0.5f, 0.001f), TEXT("背包道具 RealPurity 复制不符"));
				Expect(FMath::IsNearlyEqual(Item.DeclaredPurity, 0.75f, 0.001f), TEXT("背包道具 DeclaredPurity 复制不符"));
				Expect(Item.Price == 4321, TEXT("背包道具 Price 复制不符"));
				Expect(Item.bAppraised, TEXT("背包道具 bAppraised 复制不符"));
				Expect(Item.SalesPitch == TEXT("M2 smoke item"), TEXT("背包道具 SalesPitch 复制不符"));
			}
		}
		else
		{
			Expect(PS->Cash == AstudyGameState::StartingCash, TEXT("非种子玩家的 Cash 初始值不是 4000"));
			Expect(FMath::IsNearlyEqual(PS->GoldGrams, 0.f, 0.001f), TEXT("非种子玩家的 GoldGrams 初始值不是 0"));
			Expect(FMath::IsNearlyEqual(PS->StashedGoldGrams, 0.f, 0.001f), TEXT("非种子玩家的 StashedGoldGrams 初始值不是 0"));
			Expect(FMath::IsNearlyEqual(PS->LoanBalance, 0.f, 0.001f), TEXT("非种子玩家的 LoanBalance 初始值不是 0"));
			Expect(PS->FenceFavor == AstudyGameState::StartingFenceFavor, TEXT("非种子玩家的 FenceFavor 初始值不是 60"));
			Expect(PS->MyTrips == 0 && PS->RouletteProfit == 0, TEXT("非种子玩家的赛季统计初始值不是 0"));
			Expect(PS->HandicraftBag.Num() == 0, TEXT("非种子玩家的工艺品背包初始值不是空"));
		}
	}

	// bSeededAssetPlayer 在 Phase 3 也必须仍然是 true（slot1 的资产跨天保留）。
	// 上面的分支已按 bSeeded 覆盖 Phase 3；这里用一条显式断言记录该规则。
	Expect(!bDayResetDone || (BySlot[1] && BySlot[1]->Cash == 3456), TEXT("换天后 slot1 的跨天资产丢失"));

	if (!Failure.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Smoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2Smoke] Client 校验通过 Phase=%d（本地 slot=%d）"), Phase, LocalPS->GetSlotIndex());
	return true;
#else
	return false;
#endif
}

void AstudyPlayerController::ClientM2SmokeRequestReady_Implementation(bool bWantsReady)
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTemp, Log, TEXT("[M2Smoke] 客户端收到服务器测试请求：调用 RequestSetReady(%d)"), bWantsReady ? 1 : 0);
	RequestSetReady(bWantsReady);
#endif
}

void AstudyPlayerController::ClientM2SmokeReportState_Implementation(int32 Phase)
{
#if !UE_BUILD_SHIPPING
	LogM2ClientSnapshot(FString::Printf(TEXT("ReportPhase%d"), Phase));
	const bool bSnapshotOk = ValidateM2ClientSnapshot(Phase);
	ServerM2SmokeAck(Phase, bSnapshotOk);
#endif
}

void AstudyPlayerController::ServerM2SmokeAck_Implementation(int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (GM)
	{
		GM->HandleM2SmokeAck(this, Phase, bSnapshotOk);
	}
#endif
}

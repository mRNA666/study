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
#include "EngineUtils.h"
#include "studyCharacter.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "TimerManager.h"
#include "DigVolume.h"
#include "DropItem.h"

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
		InputComponent->BindKey(EKeys::G, IE_Pressed, this, &AstudyPlayerController::OnM2MineKey);
		InputComponent->BindKey(EKeys::H, IE_Pressed, this, &AstudyPlayerController::OnM2UnloadKey);
		InputComponent->BindKey(EKeys::J, IE_Pressed, this, &AstudyPlayerController::OnM2SellKey);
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

void AstudyPlayerController::RequestMineAction(bool bEnterMine)
{
	UE_LOG(LogTemp, Log, TEXT("[M2World] RequestMineAction：本地请求 %s | NetMode=%d | IsLocal=%d"),
		bEnterMine ? TEXT("下矿") : TEXT("提前回营地"), static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0);

	// 只发请求；扣钱、次数、Zone、传送全部由服务器校验后决定。
	ServerRequestMineAction(bEnterMine);
}

void AstudyPlayerController::ServerRequestMineAction_Implementation(bool bEnterMine)
{
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] ServerRequestMineAction：当前不是 M2 联机 GameMode，忽略（%s）"), *GetNameSafe(this));
		return;
	}

	GM->HandleMineActionRequest(this, bEnterMine);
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
	ServerRequestRouletteBet(BetAmount, Color);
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

void AstudyPlayerController::OnM2MineKey()
{
	AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!PS)
	{
		return;
	}

	const bool bEnterMine = !PS->IsInMine();
	UE_LOG(LogTemp, Log, TEXT("[M2HUD] 按 G：slot=%d 当前 zone=%s -> 请求 %s"),
		PS->GetSlotIndex(), PS->IsInMine() ? TEXT("Mine") : TEXT("Camp"),
		bEnterMine ? TEXT("下矿") : TEXT("提前回营地"));
	RequestMineAction(bEnterMine);
}

void AstudyPlayerController::OnM2UnloadKey()
{
	if (!GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2HUD] 按 H：请求卸货"));
	RequestUnload();
}

void AstudyPlayerController::OnM2SellKey()
{
	if (!GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2HUD] 按 J：请求卖金"));
	RequestSellAllGold();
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
			TEXT("[M2][%s] Client：slot=%d name=%s cash=%d gold=%.1f stash=%.2f carry=%.1f/%.1f bag=%d favor=%d loan=%.1f rights=%d bets=%d betDone=%d rejected=%d ready=%d alive=%d trips=%d profit=%d zone=%s mineTime=%.1f stop=%.1f lastRoulette=%d:%d:%d/%d"),
			*Label, Slot, *PS->GetPlayerName(), PS->Cash, PS->GoldGrams, PS->StashedGoldGrams,
			PS->CarriedWeightKg, PS->CarriedGoldGrams, PS->HandicraftBag.Num(), PS->FenceFavor, PS->LoanBalance,
			PS->RightsBoughtToday, PS->RouletteBetsToday, PS->bMandatoryBetDone ? 1 : 0, PS->bBuyerRejectedToday ? 1 : 0,
			PS->IsReady() ? 1 : 0, PS->IsAlive() ? 1 : 0, PS->MyTrips, PS->RouletteProfit,
			PS->IsInMine() ? TEXT("Mine") : TEXT("Camp"), PS->MineTimeLeft, PS->MineStopClockMinutes,
			PS->bHasRouletteResult ? 1 : 0, PS->LastRouletteNumber, PS->LastRouletteBetAmount, PS->LastRoulettePayout);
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

	Expect(GS->BlackMarketDailyRate >= AstudyGameState::BlackMarketDailyRateMin - 0.0001f
		&& GS->BlackMarketDailyRate <= AstudyGameState::BlackMarketDailyRateMax + 0.0001f,
		TEXT("共享 BlackMarketDailyRate 不在 0.55~0.75 随机区间"));
	Expect(FMath::IsNearlyEqual(GS->BlackMarketMultiplier, 1.f, 0.0001f), TEXT("共享 BlackMarketMultiplier 初始值不符"));
	if (Phase == 3)
	{
		Expect(GS->FenceStrictness >= AstudyGameState::FenceStrictnessMin - 0.0001f
			&& GS->FenceStrictness <= AstudyGameState::FenceStrictnessMax + 0.0001f,
			TEXT("第 2 天 FenceStrictness 不在 0.05~1 随机区间"));
	}
	else
	{
		Expect(FMath::IsNearlyEqual(GS->FenceStrictness, 0.f, 0.0001f), TEXT("第 1 天 FenceStrictness 应为 0"));
	}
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
		Expect(PS->GetZone() == EStudyPlayerZone::Camp, TEXT("M2 状态冒烟期间不应有人离开营地"));
		Expect(PS->IsReady() == bExpectedReady, TEXT("某人的 bReady 与阶段预期不符"));
		Expect(PS->RightsBoughtToday == (bPendingDailyMarkers ? 1 : 0), TEXT("RightsBoughtToday 未按预期复制/清零"));
		Expect(PS->RouletteBetsToday == (bPendingDailyMarkers ? 1 : 0), TEXT("RouletteBetsToday 未按预期复制/清零"));
		Expect(PS->bBuyerRejectedToday == bPendingDailyMarkers, TEXT("bBuyerRejectedToday 未按预期复制/清零"));

		if (bSeededAssetPlayer)
		{
			Expect(PS->Cash == 3456, TEXT("slot1 的 Cash 没有正确复制/跨天保留"));
			Expect(FMath::IsNearlyEqual(PS->GoldGrams, 12.5f, 0.001f), TEXT("slot1 的 GoldGrams 没有正确复制/跨天保留"));
			Expect(FMath::IsNearlyEqual(PS->StashedGoldGrams, 3.25f, 0.001f), TEXT("slot1 的 StashedGoldGrams 没有正确复制/跨天保留"));
			// 旧冒烟在 slot1 种下 1000 欠款：第 1 天复制 1000，换天时按 v4.0 滚 10% 利息为 1100。
			Expect(FMath::IsNearlyEqual(PS->LoanBalance, (Phase == 3) ? 1100.f : 1000.f, 0.01f),
				TEXT("slot1 的 LoanBalance 没有正确复制/换天滚息"));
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

void AstudyPlayerController::LogM2WorldSnapshot(const FString& Label) const
{
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	if (!GS)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2WorldSmoke][%s] Client：没有 GameState"), *Label);
		return;
	}

	UE_LOG(LogTemp, Log,
		TEXT("[M2WorldSmoke][%s] Client：NetMode=%d Map=%s Day=%d Clock=%.2f Ready=%d/%d | 以下按座位列出复制状态与本端看到的角色位置"),
		*Label, static_cast<int32>(GetNetMode()), *World->GetMapName(), GS->GetDayIndex(), GS->GetClockMinutes(),
		GS->GetReadyPlayerCount(), AstudyGameState::MaxPlayers);

	for (int32 Seat = 0; Seat < AstudyGameState::MaxPlayers; ++Seat)
	{
		const AstudyMultiplayerPlayerState* PS = nullptr;
		for (APlayerState* Candidate : GS->PlayerArray)
		{
			const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(Candidate);
			if (StudyPS && StudyPS->GetSlotIndex() == Seat)
			{
				PS = StudyPS;
				break;
			}
		}

		FVector CharacterLocation = FVector::ZeroVector;
		bool bHasCharacter = false;
		for (TActorIterator<AstudyCharacter> It(World); It; ++It)
		{
			const AstudyMultiplayerPlayerState* CharPS = It->GetPlayerState<AstudyMultiplayerPlayerState>();
			if (CharPS && CharPS->GetSlotIndex() == Seat)
			{
				CharacterLocation = It->GetActorLocation();
				bHasCharacter = true;
				break;
			}
		}

		if (!PS)
		{
			UE_LOG(LogTemp, Warning, TEXT("[M2WorldSmoke][%s] Client：slot %d 没有 PlayerState"), *Label, Seat);
			continue;
		}

		UE_LOG(LogTemp, Log,
			TEXT("[M2WorldSmoke][%s] Client：slot=%d zone=%s cash=%d rights=%d trips=%d mineTime=%.1f stop=%.1f ready=%d pawnFound=%d loc=%s"),
			*Label, Seat, PS->IsInMine() ? TEXT("Mine") : TEXT("Camp"), PS->Cash,
			PS->RightsBoughtToday, PS->MyTrips, PS->MineTimeLeft, PS->MineStopClockMinutes,
			PS->IsReady() ? 1 : 0, bHasCharacter ? 1 : 0, *CharacterLocation.ToCompactString());
	}
}

bool AstudyPlayerController::ValidateM2WorldSnapshot(int32 Phase) const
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
	Expect(LocalPS != nullptr, TEXT("本地 PlayerState 不存在"));
	Expect(Phase >= 0 && Phase <= 4, TEXT("未知的共享世界冒烟阶段"));
	if (!GS || !LocalPS || Phase < 0 || Phase > 4)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2WorldSmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	Expect(World->GetMapName().Contains(TEXT("SharedWorld")), TEXT("当前客户端不在 SharedWorld 统一地图里"));
	Expect(GS->GetPhase() == EGamePhase::InProgress, TEXT("共享 Phase 不是 InProgress"));
	Expect(GS->PlayerArray.Num() == AstudyGameState::MaxPlayers, TEXT("客户端看到的 PlayerArray 不是 4 人"));
	Expect(GS->GetDayIndex() == (Phase == 4 ? 2 : 1), TEXT("DayIndex 与共享世界阶段预期不符"));
	Expect(GS->GetReadyPlayerCount() == 0, TEXT("共享世界冒烟期间 ReadyCount 应一直为 0"));

	// 每阶段预期：[Phase][Slot]。0=营地，1=矿洞。
	static const bool bMine[5][4] = {
		{ false, false, false, false },
		{ true,  false, false, false },
		{ false, true,  false, false },
		{ false, false, false, false },
		{ false, false, false, false }
	};
	static const int32 ExpectedCash[5][4] = {
		{ 4000, 4000, 4000, 4000 },
		{ 0,    4000, 4000, 4000 },
		{ 0,    0,    4000, 4000 },
		{ 0,    0,    4000, 4000 },
		{ 0,    0,    0,    4000 }
	};
	static const int32 ExpectedRights[5][4] = {
		{ 0, 0, 0, 0 },
		{ 1, 0, 0, 0 },
		{ 1, 1, 0, 0 },
		{ 1, 1, 0, 0 },
		{ 0, 0, 0, 0 }
	};
	static const int32 ExpectedTrips[5][4] = {
		{ 0, 0, 0, 0 },
		{ 1, 0, 0, 0 },
		{ 1, 1, 0, 0 },
		{ 1, 1, 0, 0 },
		{ 1, 1, 1, 0 }
	};

	const AstudyMultiplayerPlayerState* BySlot[AstudyGameState::MaxPlayers] = { nullptr, nullptr, nullptr, nullptr };
	for (APlayerState* Candidate : GS->PlayerArray)
	{
		const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(Candidate);
		Expect(StudyPS != nullptr, TEXT("PlayerArray 里有非 AstudyMultiplayerPlayerState"));
		if (!StudyPS)
		{
			continue;
		}
		const int32 Seat = StudyPS->GetSlotIndex();
		Expect(Seat >= 0 && Seat < AstudyGameState::MaxPlayers && BySlot[Seat] == nullptr,
			TEXT("PlayerState 的 SlotIndex 不是唯一的 0-3"));
		if (Seat >= 0 && Seat < AstudyGameState::MaxPlayers && BySlot[Seat] == nullptr)
		{
			BySlot[Seat] = StudyPS;
		}
	}

	for (int32 Seat = 0; Seat < AstudyGameState::MaxPlayers; ++Seat)
	{
		const AstudyMultiplayerPlayerState* PS = BySlot[Seat];
		Expect(PS != nullptr, TEXT("缺少某个座位的 PlayerState"));
		if (!PS)
		{
			continue;
		}

		const bool bExpectMine = bMine[Phase][Seat];
		Expect(PS->IsInMine() == bExpectMine, TEXT("某人的 Zone 与阶段预期不符"));
		Expect(PS->Cash == ExpectedCash[Phase][Seat], TEXT("某人的 Cash 与阶段预期不符"));
		Expect(PS->RightsBoughtToday == ExpectedRights[Phase][Seat], TEXT("某人的 RightsBoughtToday 与阶段预期不符"));
		Expect(PS->MyTrips == ExpectedTrips[Phase][Seat], TEXT("某人的 MyTrips 与阶段预期不符"));
		Expect(!PS->IsReady(), TEXT("共享世界冒烟期间有人处于已准备状态"));

		if (bExpectMine)
		{
			Expect(PS->MineTimeLeft > 150.f && PS->MineTimeLeft <= AstudyGameState::MineDurationSeconds,
				TEXT("矿洞倒计时不在预期的 150~180 秒窗口"));
			Expect(PS->MineStopClockMinutes > GS->GetClockMinutes(), TEXT("矿洞收工时间应晚于当前共享时钟"));
		}
		else
		{
			Expect(PS->MineTimeLeft == 0.f && PS->MineStopClockMinutes == 0.f, TEXT("不在矿洞的人不应有开采倒计时"));
		}

		// 位置也校验：每个客户端都应看到对应座位在正确区域（证明确实只传送了那个人）。
		FVector CharacterLocation = FVector::ZeroVector;
		bool bHasCharacter = false;
		for (TActorIterator<AstudyCharacter> It(World); It; ++It)
		{
			const AstudyMultiplayerPlayerState* CharPS = It->GetPlayerState<AstudyMultiplayerPlayerState>();
			if (CharPS && CharPS->GetSlotIndex() == Seat)
			{
				CharacterLocation = It->GetActorLocation();
				bHasCharacter = true;
				break;
			}
		}
		Expect(bHasCharacter, TEXT("客户端少看到了一个角色"));
		if (bHasCharacter)
		{
			if (bExpectMine)
			{
				Expect(CharacterLocation.Y > 6000.f
					&& FVector::Dist2D(CharacterLocation, FVector(0.f, 6500.f, 0.f)) < 450.f,
					TEXT("该在矿洞的角色没有出现在矿洞区域"));
			}
			else
			{
				Expect(FMath::Abs(CharacterLocation.Y) < 1500.f, TEXT("该在营地的角色没有出现在营地区域"));
			}
		}
	}

	if (!Failure.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2WorldSmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] Client 校验通过 Phase=%d（本地 slot=%d）"), Phase, LocalPS->GetSlotIndex());
	return true;
#else
	return false;
#endif
}

void AstudyPlayerController::ClientM2WorldSmokeMineAction_Implementation(bool bEnterMine)
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] 客户端收到服务器测试请求：RequestMineAction(%d)"), bEnterMine ? 1 : 0);
	RequestMineAction(bEnterMine);
#endif
}

void AstudyPlayerController::ClientM2WorldSmokeReport_Implementation(int32 Phase)
{
#if !UE_BUILD_SHIPPING
	// 最后一两个客户端可能还在接收初始复制（矿块多，重建本端网格需要时间）：
	// 本地 PlayerState 尚未到时先不 ACK，稍后重试同阶段报告，避免把“还在初始化”误判成状态错误。
	if (!GetPlayerState<AstudyMultiplayerPlayerState>() || !GetWorld() || !GetWorld()->GetGameState<AstudyGameState>())
	{
		FTimerHandle RetryHandle;
		GetWorldTimerManager().SetTimer(RetryHandle,
			FTimerDelegate::CreateWeakLambda(this, [this, Phase]() { ClientM2WorldSmokeReport(Phase); }), 0.5f, false);
		return;
	}

	LogM2WorldSnapshot(FString::Printf(TEXT("ReportPhase%d"), Phase));
	const bool bSnapshotOk = ValidateM2WorldSnapshot(Phase);
	ServerM2WorldSmokeAck(Phase, bSnapshotOk);
#endif
}

void AstudyPlayerController::ServerM2WorldSmokeAck_Implementation(int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (GM)
	{
		GM->HandleM2WorldSmokeAck(this, Phase, bSnapshotOk);
	}
#endif
}

void AstudyPlayerController::LogM2DigSnapshot(const FString& Label) const
{
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	int32 VolumeCount = 0;
	int32 HoleTotal = 0;
	for (TActorIterator<ADigVolume> It(World); It; ++It)
	{
		VolumeCount++;
		HoleTotal += It->DigHoles.Num();
	}
	int32 DropCount = 0;
	for (TActorIterator<ADropItem> It(World); It; ++It)
	{
		DropCount++;
	}
	UE_LOG(LogTemp, Log,
		TEXT("[M2DigSmoke][%s] Client：Map=%s LocalSlot=%d Volumes=%d TotalDigHoles=%d Drops=%d | LocalCarriedKg=%.3f LocalCarriedGold=%.3f"),
		*Label, World ? *World->GetMapName() : TEXT("?"), LocalPS ? LocalPS->GetSlotIndex() : -1,
		VolumeCount, HoleTotal, DropCount,
		LocalPS ? LocalPS->CarriedWeightKg : 0.f, LocalPS ? LocalPS->CarriedGoldGrams : 0.f);
}

bool AstudyPlayerController::ValidateM2DigSnapshot(int32 Phase, int32 ExpectedHoles, int32 ExpectedDrops, float ExpectedWeight, float ExpectedGold) const
{
#if !UE_BUILD_SHIPPING
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	FString Failure;
	int32 VolumeCount = 0;
	int32 HoleTotal = 0;
	for (TActorIterator<ADigVolume> It(World); It; ++It)
	{
		VolumeCount++;
		HoleTotal += It->DigHoles.Num();
	}
	int32 DropCount = 0;
	for (TActorIterator<ADropItem> It(World); It; ++It)
	{
		DropCount++;
	}
	const AstudyMultiplayerPlayerState* Slot0 = nullptr;
	if (GS)
	{
		for (APlayerState* Candidate : GS->PlayerArray)
		{
			const AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(Candidate);
			if (PS && PS->GetSlotIndex() == 0)
			{
				Slot0 = PS;
				break;
			}
		}
	}

	auto Expect = [&Failure](bool bCondition, const TCHAR* What)
	{
		if (!bCondition && Failure.IsEmpty()) { Failure = What; }
	};
	Expect(World && World->GetMapName().Contains(TEXT("SharedWorld")), TEXT("不在 SharedWorld"));
	Expect(VolumeCount > 0, TEXT("客户端没有收到任何复制的 DigVolume"));
	Expect(HoleTotal == ExpectedHoles, TEXT("客户端的 DigHoles 总数与服务器不一致"));
	Expect(DropCount == ExpectedDrops, TEXT("客户端的掉落物数量与服务器不一致"));
	Expect(Slot0 != nullptr, TEXT("看不到 slot0 的 PlayerState"));
	if (Slot0)
	{
		Expect(Slot0->IsInMine(), TEXT("slot0 应在矿洞"));
		Expect(FMath::IsNearlyEqual(Slot0->CarriedWeightKg, ExpectedWeight, 0.002f), TEXT("slot0 背负重量与服务器不一致"));
		Expect(FMath::IsNearlyEqual(Slot0->CarriedGoldGrams, ExpectedGold, 0.02f), TEXT("slot0 背负含金与服务器不一致"));
	}
	Expect(Phase >= 0 && Phase <= 2, TEXT("未知的 M2DigSmoke 阶段"));
	if (Phase == 0)
	{
		Expect(ExpectedHoles == 0 && ExpectedDrops == 0, TEXT("初始阶段服务器期望值不为 0"));
	}
	else if (Phase == 1)
	{
		Expect(ExpectedHoles > 0 && ExpectedDrops > 0, TEXT("挖掘阶段服务器未产生洞或掉落"));
	}
	else if (Phase == 2)
	{
		Expect(ExpectedHoles > 0 && ExpectedDrops >= 0 && ExpectedWeight > 0.f, TEXT("拾取阶段期望值异常"));
	}

	if (!Failure.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2DigSmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] Client 校验通过 Phase=%d（Volumes=%d holes=%d drops=%d LocalSlot=%d）"),
		Phase, VolumeCount, HoleTotal, DropCount, LocalPS ? LocalPS->GetSlotIndex() : -1);
	return true;
#else
	return false;
#endif
}

void AstudyPlayerController::ClientM2DigSmokeDig_Implementation(FVector AimPoint)
{
#if !UE_BUILD_SHIPPING
	if (AstudyCharacter* StudyCharacter = Cast<AstudyCharacter>(GetPawn()))
	{
		StudyCharacter->RequestDigAtAimPoint(AimPoint);
	}
#endif
}

void AstudyPlayerController::ClientM2DigSmokePickup_Implementation(ADropItem* TargetDrop)
{
#if !UE_BUILD_SHIPPING
	if (AstudyCharacter* StudyCharacter = Cast<AstudyCharacter>(GetPawn()))
	{
		StudyCharacter->RequestPickupDrop(TargetDrop);
	}
#endif
}

void AstudyPlayerController::ClientM2DigSmokeReport_Implementation(int32 Phase, int32 ExpectedHoles, int32 ExpectedDrops, float ExpectedWeight, float ExpectedGold)
{
#if !UE_BUILD_SHIPPING
	if (!GetPlayerState<AstudyMultiplayerPlayerState>() || !GetWorld() || !GetWorld()->GetGameState<AstudyGameState>())
	{
		FTimerHandle RetryHandle;
		GetWorldTimerManager().SetTimer(RetryHandle, FTimerDelegate::CreateWeakLambda(this,
			[this, Phase, ExpectedHoles, ExpectedDrops, ExpectedWeight, ExpectedGold]()
			{
				ClientM2DigSmokeReport(Phase, ExpectedHoles, ExpectedDrops, ExpectedWeight, ExpectedGold);
			}), 0.5f, false);
		return;
	}
	LogM2DigSnapshot(FString::Printf(TEXT("ReportPhase%d"), Phase));
	const bool bOk = ValidateM2DigSnapshot(Phase, ExpectedHoles, ExpectedDrops, ExpectedWeight, ExpectedGold);
	ServerM2DigSmokeAck(Phase, bOk);
#endif
}

void AstudyPlayerController::ServerM2DigSmokeAck_Implementation(int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleM2DigSmokeAck(this, Phase, bSnapshotOk);
	}
#endif
}

void AstudyPlayerController::ClientM2DigSmokeUnload_Implementation()
{
#if !UE_BUILD_SHIPPING
	RequestUnload();
#endif
}

void AstudyPlayerController::ClientM2DigSmokeSellAllGold_Implementation()
{
#if !UE_BUILD_SHIPPING
	RequestSellAllGold();
#endif
}

bool AstudyPlayerController::ValidateM2DailySnapshot(int32 Phase) const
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
	Expect(LocalPS != nullptr, TEXT("本地 PlayerState 不存在"));
	Expect(Phase == 1 || Phase == 2, TEXT("未知的 M2DailySmoke 阶段"));
	if (!GS || !LocalPS || (Phase != 1 && Phase != 2))
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2DailySmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	Expect(GS->GetPhase() == EGamePhase::InProgress, TEXT("Phase 不是 InProgress"));
	Expect(GS->PlayerArray.Num() == AstudyGameState::MaxPlayers, TEXT("客户端看到的 PlayerArray 不是 4 人"));
	Expect(GS->GetReadyPlayerCount() == 0, TEXT("共享 ReadyPlayerCount 应为 0"));
	Expect(GS->BlackMarketDailyRate >= AstudyGameState::BlackMarketDailyRateMin - 0.0001f
		&& GS->BlackMarketDailyRate <= AstudyGameState::BlackMarketDailyRateMax + 0.0001f,
		TEXT("黑市日价不在 0.55~0.75 区间"));
	Expect(FMath::IsNearlyEqual(GS->BlackMarketMultiplier, 1.f, 0.0001f), TEXT("市场乘数应为 1"));
	Expect(GS->ShelfDay == 0 && GS->Shelf.Num() == 0, TEXT("货架未迁入，仍应为空"));

	const AstudyMultiplayerPlayerState* BySlot[AstudyGameState::MaxPlayers] = { nullptr, nullptr, nullptr, nullptr };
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
			TEXT("SlotIndex 不是唯一的 0-3"));
		if (Slot >= 0 && Slot < AstudyGameState::MaxPlayers && BySlot[Slot] == nullptr)
		{
			BySlot[Slot] = StudyPS;
		}
	}
	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		Expect(BySlot[Slot] != nullptr, TEXT("缺少某个座位的 PlayerState"));
	}
	const AstudyMultiplayerPlayerState* S0 = BySlot[0];
	const AstudyMultiplayerPlayerState* S1 = BySlot[1];
	const AstudyMultiplayerPlayerState* S2 = BySlot[2];
	const AstudyMultiplayerPlayerState* S3 = BySlot[3];
	if (!S0 || !S1 || !S2 || !S3)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2DailySmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	if (Phase == 1)
	{
		// 第一注通过客户端 RPC 完成后的复制状态：slot0 已中 2 倍；slot1 已下矿并携带 25g。
		Expect(GS->GetDayIndex() == 1, TEXT("首注阶段应为第 1 天"));
		Expect(GS->GetClockMinutes() < AstudyGameState::DayEndMinutes - 0.01f, TEXT("首注阶段尚未到 20:00"));
		Expect(FMath::IsNearlyEqual(GS->FenceStrictness, 0.f, 0.0001f), TEXT("第 1 天严格度应为 0"));
		Expect(FMath::IsNearlyEqual(GS->BuyerQuotaGrams, 2000.f, 0.01f), TEXT("首注阶段买家额度应仍为 2000"));

		Expect(S0->Cash == 4500, TEXT("[首注] slot0 Cash 应为 4500"));
		Expect(S0->RouletteBetsToday == 1, TEXT("[首注] slot0 RouletteBetsToday 应为 1"));
		Expect(S0->bMandatoryBetDone, TEXT("[首注] slot0 强制注应已完成"));
		Expect(S0->RouletteProfit == 500, TEXT("[首注] slot0 RouletteProfit 应为 +500"));
		Expect(S0->bHasRouletteResult && S0->LastRouletteNumber == 1, TEXT("[首注] slot0 最近结果应为 1 号"));
		Expect(S0->LastRouletteBetAmount == 500 && S0->LastRouletteBetColor == EStudyRouletteColor::Red,
			TEXT("[首注] slot0 最近下注应为 红 500"));
		Expect(S0->LastRouletteResultColor == EStudyRouletteColor::Red && S0->LastRoulettePayout == 1000,
			TEXT("[首注] slot0 最近结果应为红/返还 1000"));
		Expect(!S0->IsInMine() && !S0->IsReady() && S0->RightsBoughtToday == 0, TEXT("[首注] slot0 应在营地、未准备、开采 0 次"));

		Expect(S1->Cash == 2000 && S1->IsInMine(), TEXT("[首注] slot1 应已下矿且现金 2000"));
		Expect(S1->RightsBoughtToday == 1 && S1->MyTrips == 1, TEXT("[首注] slot1 开采次数/总下矿应为 1"));
		Expect(FMath::IsNearlyEqual(S1->CarriedWeightKg, 5.f, 0.01f)
			&& FMath::IsNearlyEqual(S1->CarriedGoldGrams, 25.f, 0.01f),
			TEXT("[首注] slot1 背负/含金 5kg/25g 未正确复制"));
		Expect(S1->GoldGrams == 0.f && S1->StashedGoldGrams == 0.f, TEXT("[首注] slot1 不应已有库存/暂存黄金"));
		Expect(S1->RouletteBetsToday == 0 && !S1->bMandatoryBetDone, TEXT("[首注] slot1 不应已完成强制注"));

		Expect(S2->Cash == 4000 && S2->RouletteBetsToday == 0 && !S2->bMandatoryBetDone,
			TEXT("[首注] slot2 初始资产/强制注不符"));
		Expect(S3->Cash == 4000 && S3->RouletteBetsToday == 0 && !S3->bMandatoryBetDone,
			TEXT("[首注] slot3 初始资产/强制注不符"));
	}
	else
	{
		// 换天后的复制状态：市场重置、贷款滚息、金重/现金/盈亏保留、当日次数与轮盘结果清零。
		Expect(GS->GetDayIndex() == 2, TEXT("[次日] 应为第 2 天"));
		Expect(GS->GetClockMinutes() >= AstudyGameState::DayStartMinutes
			&& GS->GetClockMinutes() < AstudyGameState::DayStartMinutes + 45.f,
			TEXT("[次日] 时钟没有回到 08:00 附近"));
		Expect(GS->FenceStrictness >= AstudyGameState::FenceStrictnessMin - 0.0001f
			&& GS->FenceStrictness <= AstudyGameState::FenceStrictnessMax + 0.0001f,
			TEXT("[次日] 第 2 天严格度不在 0.05~1"));
		Expect(FMath::IsNearlyEqual(GS->BuyerQuotaGrams, 300.f, 0.01f), TEXT("[次日] 买家额度应补到 300"));

		Expect(S0->Cash == 4500 && FMath::IsNearlyEqual(S0->GoldGrams, 2.f, 0.001f), TEXT("[次日] slot0 现金/库存未保留"));
		Expect(S0->RouletteProfit == 500 && FMath::IsNearlyEqual(S0->LoanBalance, 1100.f, 0.01f),
			TEXT("[次日] slot0 盈亏/滚息后贷款不符"));
		Expect(S0->RouletteBetsToday == 0 && S0->RightsBoughtToday == 0 && !S0->bMandatoryBetDone && !S0->bBuyerRejectedToday,
			TEXT("[次日] slot0 当日次数/强制注/买家拒绝标记未重置"));
		Expect(!S0->bHasRouletteResult && S0->LastRouletteNumber == -1 && S0->LastRouletteBetAmount == 0
			&& S0->LastRoulettePayout == 0, TEXT("[次日] slot0 轮盘结果字段未清空"));

		Expect(S1->Cash == 0 && FMath::IsNearlyEqual(S1->GoldGrams, 25.f, 0.001f), TEXT("[次日] slot1 晚归后现金/入库黄金不符"));
		Expect(S1->StashedGoldGrams == 0.f && S1->CarriedWeightKg == 0.f && S1->CarriedGoldGrams == 0.f,
			TEXT("[次日] slot1 暂存/背负未清空"));
		Expect(!S1->IsInMine() && S1->RightsBoughtToday == 0 && S1->RouletteBetsToday == 0,
			TEXT("[次日] slot1 应回到营地且当日次数清零"));
		Expect(S1->bMandatoryBetDone && S1->MyTrips == 1, TEXT("[次日] slot1 应因现金为 0 自动完成强制注，且下矿总数保留"));

		Expect(S2->Cash == 21500 && S2->RouletteProfit == 17500, TEXT("[次日] slot2 现金/盈亏不符"));
		Expect(S2->RouletteBetsToday == 0 && !S2->bMandatoryBetDone, TEXT("[次日] slot2 当日下注清零但强制注不应沿用"));
		Expect(S3->Cash == 0 && S3->RouletteProfit == -300, TEXT("[次日] slot3 现金/盈亏不符"));
		Expect(S3->RouletteBetsToday == 0 && S3->bMandatoryBetDone, TEXT("[次日] slot3 现金为 0 应自动完成新一天强制注"));
	}

	if (!Failure.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2DailySmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] Client 校验通过 Phase=%d（本地 slot=%d）"), Phase, LocalPS->GetSlotIndex());
	return true;
#else
	return false;
#endif
}

void AstudyPlayerController::ClientM2DailySmokeBet_Implementation(int32 BetAmount, EStudyRouletteColor Color)
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 客户端收到测试请求：RequestRouletteBet(%s, %d)"),
		StudyRouletteColorName(Color), BetAmount);
	RequestRouletteBet(BetAmount, Color);
#endif
}

void AstudyPlayerController::ClientM2DailySmokeReady_Implementation(bool bWantsReady)
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 客户端收到测试请求：RequestSetReady(%d)"), bWantsReady ? 1 : 0);
	RequestSetReady(bWantsReady);
#endif
}

void AstudyPlayerController::ClientM2DailySmokeReport_Implementation(int32 Phase)
{
#if !UE_BUILD_SHIPPING
	if (!GetPlayerState<AstudyMultiplayerPlayerState>() || !GetWorld() || !GetWorld()->GetGameState<AstudyGameState>())
	{
		FTimerHandle RetryHandle;
		GetWorldTimerManager().SetTimer(RetryHandle, FTimerDelegate::CreateWeakLambda(this, [this, Phase]()
		{
			ClientM2DailySmokeReport(Phase);
		}), 0.5f, false);
		return;
	}
	LogM2ClientSnapshot(FString::Printf(TEXT("DailyReportPhase%d"), Phase));
	const bool bSnapshotOk = ValidateM2DailySnapshot(Phase);
	ServerM2DailySmokeAck(Phase, bSnapshotOk);
#endif
}

void AstudyPlayerController::ServerM2DailySmokeAck_Implementation(int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleM2DailySmokeAck(this, Phase, bSnapshotOk);
	}
#endif
}

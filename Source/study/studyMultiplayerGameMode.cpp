#include "studyMultiplayerGameMode.h"
#include "StudyLanRoomSubsystem.h"
#include "Misc/ScopeExit.h"
#include "studyMultiplayerPlayerState.h"
#include "studyGameState.h"
#include "studyPlayerController.h"
#include "studyCharacter.h"
#include "DigVolume.h"
#include "DropItem.h"
#include "MineGenerator.h"
#include "MineElevator.h"
#include "StudyMineLevel.h"
#include "StudyMerchantDialog.h"
#include "StudyDailyReport.h"
#include "StudyAssetRanking.h"
#include "RouletteTable.h"
#include "Engine/Level.h"
#include "Merchant.h"
#include "UnloadZone.h"
#include "BagHUD.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "studyGameInstance.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/OnlineReplStructs.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/World.h"
#include "Engine/TargetPoint.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	constexpr int32 MaxStudyPlayers = AstudyGameState::MaxPlayers;

	bool IsActiveMatchPlayer(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* PS)
	{
		return GS && PS && GS->PlayerArray.Contains(PS)
			&& GS->GetPhase() == EGamePhase::InProgress && PS->IsAlive() && PS->bConnectedToRoom
			&& PS->GetSlotIndex() >= 0 && PS->GetSlotIndex() < MaxStudyPlayers;
	}

	// Only host-launched developer harnesses may omit physical interactions. A normal
	// client (including the Exec entry points) must satisfy the server-side checks.
	bool IsLegacyInteractionSmoke()
	{
#if !UE_BUILD_SHIPPING
		return FParse::Param(FCommandLine::Get(), TEXT("M2StateSmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2WorldSmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2DigSmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2DailySmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2MineDailySmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2MerchantSmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2LobbySmoke"));
#else
		return false;
#endif
	}

	bool IsNearMerchant(APlayerController* PC, ULevel* ExpectedLevel, EMerchantKind Kind)
	{
		if (!PC || !PC->GetPawn() || !ExpectedLevel || !PC->GetWorld()) { return false; }
		FVector ViewLocation;
		FRotator ViewRotation;
		PC->GetPlayerViewPoint(ViewLocation, ViewRotation);
		const double ReachSquared = FMath::Square(static_cast<double>(AMerchant::NpcInteractionReachCm + 15.f));
		for (TActorIterator<AMerchant> It(PC->GetWorld()); It; ++It)
		{
			AMerchant* Counter = *It;
			if (!IsValid(Counter) || Counter->Kind != Kind || Counter->GetLevel() != ExpectedLevel
				|| Counter->IsHidden() || !Counter->GetActorEnableCollision()) { continue; }

			if (Kind == EMerchantKind::Bed)
			{
				// Bed is a proximity interaction, not an eye-height ray.
				if (Counter->IsInRange(PC->GetPawn())) { return true; }
				continue;
			}
			if (const AMineElevator* Elevator = Cast<AMineElevator>(Counter))
			{
				if (Elevator->IsCharacterInside(Cast<AstudyCharacter>(PC->GetPawn()))
					&& Elevator->ButtonFocusVolume
					&& Elevator->ButtonFocusVolume->Bounds.GetBox().ComputeSquaredDistanceToPoint(ViewLocation) <= ReachSquared)
				{
					return true;
				}
				continue;
			}
			const FBox Bounds = Counter->CampFocusVolume && Counter->CampFocusVolume->IsCollisionEnabled()
				? Counter->CampFocusVolume->Bounds.GetBox() : Counter->GetComponentsBoundingBox(true);
			if (Bounds.IsValid && Bounds.ComputeSquaredDistanceToPoint(ViewLocation) <= ReachSquared) { return true; }
		}
		return false;
	}

	bool IsAtUnloadZone(APawn* Pawn, ULevel* ExpectedLevel, bool bInMine)
	{
		if (!Pawn || !ExpectedLevel || !Pawn->GetWorld()) { return false; }
		for (TActorIterator<AUnloadZone> It(Pawn->GetWorld()); It; ++It)
		{
			const AUnloadZone* Zone = *It;
			if (IsValid(Zone) && Zone->GetLevel() == ExpectedLevel && Zone->bStashOnly == bInMine
				&& !Zone->IsHidden() && Zone->GetActorEnableCollision() && Zone->Trigger
				&& Zone->Trigger->IsCollisionEnabled() && Zone->Trigger->IsOverlappingActor(Pawn))
			{
				return true;
			}
		}
		if (bInMine)
		{
			for (TActorIterator<AMineElevator> It(Pawn->GetWorld()); It; ++It)
			{
				const AMineElevator* Elevator = *It;
				if (IsValid(Elevator) && Elevator->GetLevel() == ExpectedLevel && !Elevator->IsHidden()
					&& Elevator->GetActorEnableCollision() && Elevator->StashVolume
					&& Elevator->StashVolume->IsCollisionEnabled() && Elevator->StashVolume->IsOverlappingActor(Pawn))
				{
					return true;
				}
			}
		}
		return false;
	}

	auto MakeMerchantReply(AstudyPlayerController* PC, const TCHAR* Title)
	{
		return [PC, Title](const FString& Body)
		{
			if (PC) { PC->ClientM2Message(Title, Body); }
		};
	}
}

AstudyMultiplayerGameMode::AstudyMultiplayerGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	SharedMineGenerators.SetNum(StudyMineLevel::MineCount);

	// 用项目里现成的角色和控制器蓝图：输入动作 / InputMappingContext / 相机都在它们身上。
	static ConstructorHelpers::FClassFinder<APawn> CharacterBP(
		TEXT("/Game/FirstPerson/Blueprints/BP_FirstPersonCharacter"));
	if (CharacterBP.Succeeded())
	{
		DefaultPawnClass = CharacterBP.Class;
	}
	else
	{
		UE_LOG(LogTemp, Error, TEXT("[NetTest] 找不到 /Game/FirstPerson/Blueprints/BP_FirstPersonCharacter"));
	}

	static ConstructorHelpers::FClassFinder<APlayerController> ControllerBP(
		TEXT("/Game/FirstPerson/Blueprints/BP_FirstPersonPlayerController"));
	if (ControllerBP.Succeeded())
	{
		PlayerControllerClass = ControllerBP.Class;
	}
	else
	{
		UE_LOG(LogTemp, Error, TEXT("[NetTest] 找不到 /Game/FirstPerson/Blueprints/BP_FirstPersonPlayerController"));
	}

	// M2：共享状态放 AstudyGameState，会从服务器复制到所有客户端。
	GameStateClass = AstudyGameState::StaticClass();

	// 每人状态放 AstudyMultiplayerPlayerState；它是每名玩家独立的、会从服务器复制。
	PlayerStateClass = AstudyMultiplayerPlayerState::StaticClass();

	// M2 正式使用 Camp 后复用单人原有的 HUD / 对话界面（同一套商人交互外观）。
	// BagHUD / StudyHUDWidget 内部对多人状态做了适配，不再创建独立按钮式 M2 HUD。
	static ConstructorHelpers::FClassFinder<ABagHUD> HUDBP(TEXT("/Game/UI/BP_BagHUD"));
	if (HUDBP.Succeeded())
	{
		HUDClass = HUDBP.Class;
	}
	else
	{
		HUDClass = ABagHUD::StaticClass();
	}

	bStartPlayersAsSpectators = false;
	bPauseable = false; // A local network client's pause menu must never halt the shared match.
}

void AstudyMultiplayerGameMode::InitGameState()
{
	Super::InitGameState();

	// GameMode 只在服务器存在；GameState 此时已创建，但玩家还没有 Login。
	// 在这里重置共享状态，保证第一个连接进来的客户端拿到的就是第 1 天 08:00 的初始值。
	if (AstudyGameState* GS = GetGameState<AstudyGameState>())
	{
		GS->ResetForMatch();
		UE_LOG(LogTemp, Log, TEXT("[M2] InitGameState：GameStateClass=%s，共享状态已初始化"),
			*GetNameSafe(GS->GetClass()));
	}
	else
	{
		UE_LOG(LogTemp, Error, TEXT("[M2] InitGameState：GameState 不是 AstudyGameState！"));
	}
}

void AstudyMultiplayerGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!HasAuthority() || !GetWorld())
	{
		return;
	}

	// 自动化兼容：旧冒烟只关心开局后的状态；它们的房间仍经过真实 Waiting→全准备，
	// 只是由服务器在四人到齐后替测试客户端按下准备。新的 -M2LobbySmoke 不加这个捷径。
	if (AstudyGameState* SmokeGS = GetGameState<AstudyGameState>())
	{
		const bool bLegacyM2Smoke =
			FParse::Param(FCommandLine::Get(), TEXT("M2StateSmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2WorldSmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2DigSmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2DailySmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2MerchantSmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M2MineDailySmoke"))
			|| FParse::Param(FCommandLine::Get(), TEXT("M1NetSmoke"));
		if (bLegacyM2Smoke && SmokeGS->GetPhase() == EGamePhase::WaitingToStart
			&& HasFourValidPlayers() && GetNumPlayers() == MaxStudyPlayers)
		{
			AutoStartWaitingRoomForLegacySmoke();
		}
	}

	TickMinePreparation();
	// M2：共享时钟只在服务器推进，客户端靠 ClockMinutes 复制看到同一时间。
	TickSharedClock(DeltaSeconds);
	TickPendingMineEntries();
	TickMiningSessions(DeltaSeconds);
	TickReconnectLifecycle();

	// Ready may already have been pressed before the final clock cutoff, so evaluate once
	// the server has completed the 20:00 mining/late-return processing, even without another RPC.
	if (const AstudyGameState* GS = GetGameState<AstudyGameState>())
	{
		// Logout may leave everyone ready without another button press.
		if (GS->GetPhase() == EGamePhase::WaitingToStart && GS->AllPresentReady())
		{
			StartMatchFromWaitingRoom();
		}
		const bool bSleep = GS->GetPhase() == EGamePhase::InProgress && GS->AllPresentReady()
			&& (GS->GetDayIndex() < AstudyGameState::TotalDays || GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f);
		if (!bSleep) { AllAsleepSince = -1.0; }
		else if (AllAsleepSince < 0.0) { AllAsleepSince = GetWorld()->GetTimeSeconds(); }
		else if (GetWorld()->GetTimeSeconds() - AllAsleepSince >= 1.15) { TryAdvanceDay(); }
	}

	const float Now = GetWorld()->GetTimeSeconds();
	// Only the lobby harness can act while waiting for the match to start.
	if (const AstudyGameState* State = GetGameState<AstudyGameState>())
	{
		if (State->GetPhase() == EGamePhase::PreparingNextDay) { return; }
		if (State->GetPhase() == EGamePhase::WaitingToStart && !FParse::Param(FCommandLine::Get(), TEXT("M2LobbySmoke"))) { return; }
	}

	// 开发用 M1 冒烟测试：只有命令行带 -M1NetSmoke 才动作。
	// 四名玩家到齐后，服务器直接给每个角色加向外走的移动输入；客户端上的角色位置由复制更新。
	if (FParse::Param(FCommandLine::Get(), TEXT("M1NetSmoke")))
	{
		if (NetSmokeStartTime < 0.f)
		{
			if (GetNumPlayers() >= MaxStudyPlayers)
			{
				NetSmokeStartTime = Now;
				UE_LOG(LogTemp, Log, TEXT("[M1Smoke] 四人到齐，1 秒后开始推动角色"));
			}
		}
		else
		{
			const float Elapsed = Now - NetSmokeStartTime;
			if (Elapsed >= 1.f && !bNetSmokeLaunched)
			{
				bNetSmokeLaunched = true;
				for (TActorIterator<AstudyCharacter> It(GetWorld()); It; ++It)
				{
					AstudyCharacter* Character = *It;
					if (!Character)
					{
						continue;
					}

					// 向场地外侧弹开，四个角色从不同方向分开，方便在日志里看位置变化。
					// （Dedicated Server 上直接 AddMovementInput 不会被当作客户端输入处理，所以用 LaunchCharacter
					//  让服务器自己模拟一段移动，再由 CharacterMovement 复制到所有客户端。）
					FVector Dir = Character->GetActorLocation();
					Dir.Z = 0.f;
					if (!Dir.Normalize())
					{
						Dir = FVector(1.f, 0.f, 0.f);
					}
					Character->LaunchCharacter(Dir * 600.f, true, true);
				}

				UE_LOG(LogTemp, Log, TEXT("[M1Smoke] 已对四个角色调用 LaunchCharacter（速度 600 cm/s）"));
			}
		}
	}

	// 开发用 M2 冒烟测试：只在服务器命令行带 -M2StateSmoke 时运行。
	if (FParse::Param(FCommandLine::Get(), TEXT("M2StateSmoke")))
	{
		TickM2StateSmoke(Now);
	}

	if (FParse::Param(FCommandLine::Get(), TEXT("M2WorldSmoke")))
	{
		TickM2WorldSmoke(Now);
	}

	if (FParse::Param(FCommandLine::Get(), TEXT("M2DigSmoke")))
	{
		TickM2DigSmoke(Now);
	}

	if (FParse::Param(FCommandLine::Get(), TEXT("M2DailySmoke")))
	{
		TickM2DailySmoke(Now);
	}

	if (FParse::Param(FCommandLine::Get(), TEXT("M2MerchantSmoke")))
	{
		TickM2MerchantSmoke(Now);
	}

	if (FParse::Param(FCommandLine::Get(), TEXT("M2MineDailySmoke")))
	{
		TickM2MineDailySmoke(Now);
	}

	if (FParse::Param(FCommandLine::Get(), TEXT("M2LobbySmoke")))
	{
		TickM2LobbySmoke(Now);
	}
}

void AstudyMultiplayerGameMode::TickSharedClock(float DeltaSeconds)
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || GS->GetPhase() != EGamePhase::InProgress)
	{
		return;
	}

	GS->AdvanceClockBy(DeltaSeconds);
	GS->RecoverBlackMarket(DeltaSeconds);
}

bool AstudyMultiplayerGameMode::HasFourValidPlayers() const
{
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || GS->PlayerArray.Num() != MaxStudyPlayers)
	{
		return false;
	}

	bool bSeen[MaxStudyPlayers] = { false, false, false, false };
	for (const APlayerState* PlayerState : GS->PlayerArray)
	{
		const AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState);
		if (!PS)
		{
			return false;
		}

		const int32 Slot = PS->GetSlotIndex();
		if (Slot < 0 || Slot >= MaxStudyPlayers || bSeen[Slot])
		{
			return false;
		}
		bSeen[Slot] = true;
	}

	return bSeen[0] && bSeen[1] && bSeen[2] && bSeen[3];
}

AstudyMultiplayerPlayerState* AstudyMultiplayerGameMode::FindPlayerStateBySlot(int32 Slot) const
{
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || Slot < 0 || Slot >= MaxStudyPlayers)
	{
		return nullptr;
	}

	for (APlayerState* PlayerState : GS->PlayerArray)
	{
		AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState);
		if (PS && PS->GetSlotIndex() == Slot)
		{
			return PS;
		}
	}

	return nullptr;
}

void AstudyMultiplayerGameMode::LogServerSnapshot(const TCHAR* Label) const
{
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS)
	{
		return;
	}

	UE_LOG(LogTemp, Log,
		TEXT("[M2][%s] Server：Phase=%d Day=%d Clock=%.2f Ready=%d/%d Rate=%.3f Multiplier=%.3f Strict=%.3f Quota=%.1f ShelfDay=%d Shelf=%d"),
		Label, static_cast<int32>(GS->GetPhase()), GS->GetDayIndex(), GS->GetClockMinutes(),
		GS->GetReadyPlayerCount(), GS->ReadyTarget,
		GS->BlackMarketDailyRate, GS->BlackMarketMultiplier, GS->FenceStrictness,
		GS->BuyerQuotaGrams, GS->ShelfDay, GS->Shelf.Num());

	for (int32 Slot = 0; Slot < MaxStudyPlayers; ++Slot)
	{
		const AstudyMultiplayerPlayerState* PS = FindPlayerStateBySlot(Slot);
		if (!PS)
		{
			UE_LOG(LogTemp, Warning, TEXT("[M2][%s] Server：slot %d 缺失"), Label, Slot);
			continue;
		}

		UE_LOG(LogTemp, Log,
			TEXT("[M2][%s] Server：slot=%d name=%s cash=%d gold=%.1f stash=%.2f carry=%.1f/%.1f bag=%d favor=%d loan=%.1f rights=%d bets=%d rejected=%d ready=%d alive=%d trips=%d profit=%d zone=%s mineTime=%.1f stop=%.1f lastRoulette=%d:%d:%d/%d"),
			Label, Slot, *PS->GetPlayerName(), PS->Cash, PS->GoldGrams, PS->StashedGoldGrams,
			PS->CarriedWeightKg, PS->CarriedGoldGrams, PS->HandicraftBag.Num(), PS->FenceFavor, PS->LoanBalance,
			PS->RightsBoughtToday, PS->RouletteBetsToday, PS->bBuyerRejectedToday ? 1 : 0,
			PS->IsReady() ? 1 : 0, PS->IsAlive() ? 1 : 0, PS->MyTrips, PS->RouletteProfit,
			PS->IsInMine() ? TEXT("Mine") : TEXT("Camp"), PS->MineTimeLeft, PS->MineStopClockMinutes,
			PS->bHasRouletteResult ? 1 : 0, PS->LastRouletteNumber, PS->LastRouletteBetAmount, PS->LastRoulettePayout);
	}
}

bool AstudyMultiplayerGameMode::HandleReadyRequest(APlayerController* Requester, bool bWantsReady, FVector BedHint)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!GS || !PS || !GS->PlayerArray.Contains(PS))
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2] ReadyRequest 拒绝：请求者没有本局有效的 PlayerState（%s）"),
			*GetNameSafe(Requester));
		return false;
	}

	if (GS->GetPhase() == EGamePhase::Finished || GS->GetPhase() == EGamePhase::PreparingNextDay)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2] ReadyRequest 拒绝：%s 对局已结算锁定（Phase=%d）"),
			*PS->GetPlayerName(), static_cast<int32>(GS->GetPhase()));
		return false;
	}

	const int32 Slot = PS->GetSlotIndex();
	if (Slot < 0 || Slot >= MaxStudyPlayers)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2] ReadyRequest 拒绝：%s 尚未分配有效座位（slot=%d）"),
			*PS->GetPlayerName(), Slot);
		return false;
	}

	if (!PS->bConnectedToRoom || (bWantsReady && !PS->IsAlive()))
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2] ReadyRequest 拒绝：%s(slot %d) 已不在局内，不能准备"),
			*PS->GetPlayerName(), Slot);
		return false;
	}

	// 等待大厅的准备开局与正式开始后的准备换天分开。
	if (GS->GetPhase() == EGamePhase::WaitingToStart)
	{
		if (PS->IsReady() == bWantsReady)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2Lobby] ReadyRequest 幂等：%s(slot %d) ready=%d"),
				*PS->GetPlayerName(), Slot, bWantsReady ? 1 : 0);
			return true;
		}

		PS->SetReadyOnServer(bWantsReady);
		const int32 LobbyReadyCount = GS->RefreshReadyPlayerCount();
		UE_LOG(LogTemp, Log, TEXT("[M2Lobby] %s(slot %d) -> ready=%d | 准备开局 %d/%d"),
			*PS->GetPlayerName(), Slot, bWantsReady ? 1 : 0, LobbyReadyCount, GS->ReadyTarget);

		if (bWantsReady && GS->AllPresentReady())
		{
			StartMatchFromWaitingRoom();
		}
		return true;
	}

	// Lobby readiness uses the lobby control; in-match readiness is a deliberate camp-bed action.
	if (bWantsReady && !IsLegacyInteractionSmoke()
		&& (PS->IsInMine() || PendingMineEntries.Contains(Requester)
			|| !IsNearMerchant(Requester, GetWorld()->PersistentLevel, EMerchantKind::Bed)))
	{
		MakeMerchantReply(Cast<AstudyPlayerController>(Requester), TEXT("休息"))(TEXT("请先回营地，停止下矿排队并靠近床，再准备休息。"));
		return false;
	}

	if (PS->IsReady() == bWantsReady)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2] ReadyRequest 忽略：%s(slot %d) 已经是 ready=%d（幂等）"),
			*PS->GetPlayerName(), Slot, bWantsReady ? 1 : 0);
		return true;
	}

	// Only use the hint to choose among real nearby, unoccupied camp beds.
	if (bWantsReady && Requester->GetPawn())
	{
		AMerchant* Selected = nullptr;
		double Best = TNumericLimits<double>::Max();
		const FVector Reference = BedHint.IsZero() || BedHint.ContainsNaN() ? Requester->GetPawn()->GetActorLocation() : BedHint;
		for (TActorIterator<AMerchant> It(GetWorld()); It; ++It)
		{
			if (It->Kind != EMerchantKind::Bed || It->GetLevel() != GetWorld()->PersistentLevel ||
				It->IsHidden() || !It->GetActorEnableCollision() || !It->IsInRange(Requester->GetPawn())) { continue; }
			const FVector Anchor = It->GetActorLocation();
			const double Distance = FVector::DistSquared(Reference, Anchor);
			if (Distance >= Best) { continue; }
			bool bOccupied = false;
			for (const APlayerState* Entry : GS->PlayerArray)
			{
				const auto* Other = Cast<AstudyMultiplayerPlayerState>(Entry);
				if (Other && Other->IsInBed() && Other->SleepBed.GetLocation().Equals(Anchor, 5.0))
				{
					bOccupied = true;
					break;
				}
			}
			if (!bOccupied) { Selected = *It; Best = Distance; }
		}
		if (!Selected && !IsLegacyInteractionSmoke())
		{
			MakeMerchantReply(Cast<AstudyPlayerController>(Requester), TEXT("休息"))(TEXT("附近的床已经有人了，请换一张空床。"));
			return false;
		}
		if (Selected) { PS->SleepBed = FTransform(Selected->GetActorRotation(), Selected->GetActorLocation()); }
	}
	AllAsleepSince = -1.0;
	PS->SetReadyOnServer(bWantsReady);
	const int32 ReadyCount = GS->RefreshReadyPlayerCount();

	UE_LOG(LogTemp, Log, TEXT("[M2] ReadyRequest：%s(slot %d) -> ready=%d | ReadyCount=%d/%d"),
		*PS->GetPlayerName(), Slot, bWantsReady ? 1 : 0, ReadyCount, GS->ReadyTarget);


	return true;
}

void AstudyMultiplayerGameMode::StartMatchFromWaitingRoom()
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!HasAuthority() || !GS || GS->GetPhase() != EGamePhase::WaitingToStart
		|| !GS->AllPresentReady() || GetNumPlayers() != GS->ReadyTarget || !PendingReconnectProofs.IsEmpty())
	{
		return;
	}

	// Offline lobby placeholders never played this match and must not enter the ledger.
	const auto LobbyRoster = GS->PlayerArray;
	for (APlayerState* Entry : LobbyRoster)
	{
		if (auto* Idle = Cast<AstudyMultiplayerPlayerState>(Entry); Idle && !Idle->bConnectedToRoom)
		{
			GS->RemovePlayerState(Idle);
			Idle->Destroy();
		}
	}
	// 正式开始前统一重置一次：此前在大厅的移动/准备不产生任何经济或天数结果。
	for (APlayerState* PlayerState : GS->PlayerArray)
	{
		if (AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
		{
			PS->InitializeForMatch(PS->GetSlotIndex());
		}
	}

	M2TodayEvents.Reset();
	M2OmittedDailyEvents = 0;
	M2MorningPreviousRanks.Reset();
	GS->ResetForMatch();
	GS->SetPhase(EGamePhase::InProgress);
	GS->RefreshReadyPlayerCount();
	UE_LOG(LogTemp, Log,
		TEXT("[M2Lobby] 全员准备 -> 重置并正式开始：第 1 天 08:00，Phase=InProgress，准备数清零，时钟从这里开始走"));
}

AActor* AstudyMultiplayerGameMode::ChoosePlayerStart_Implementation(AController* Player)
{
	// Never select a streamed mine PlayerStart when logging into Camp.
	UWorld* World = GetWorld();
	if (!World) { return nullptr; }
	APawn* PawnToFit = GetDefaultPawnClassForController(Player) ?
		GetDefaultPawnClassForController(Player)->GetDefaultObject<APawn>() : nullptr;
	TArray<APlayerStart*> FreeStarts;
	TArray<APlayerStart*> OtherStarts;
	for (TActorIterator<APlayerStart> It(World); It; ++It)
	{
		APlayerStart* Start = *It;
		if (Start->GetLevel() != World->PersistentLevel) { continue; }
		if (!World->EncroachingBlockingGeometry(PawnToFit, Start->GetActorLocation(), Start->GetActorRotation()))
		{
			FreeStarts.Add(Start);
		}
		else
		{
			OtherStarts.Add(Start);
		}
	}
	if (!FreeStarts.IsEmpty()) { return FreeStarts[FMath::RandRange(0, FreeStarts.Num() - 1)]; }
	if (!OtherStarts.IsEmpty()) { return OtherStarts[FMath::RandRange(0, OtherStarts.Num() - 1)]; }
	return nullptr;
}

FTransform AstudyMultiplayerGameMode::FindM2SpawnTransform(EStudyPlayerZone Zone, int32 Slot, int32 MineIndex) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return FTransform::Identity;
	}

	const int32 SafeSlot = FMath::Clamp(Slot, 0, MaxStudyPlayers - 1);
	const bool bMine = (Zone == EStudyPlayerZone::Mine);
	const FName SpawnTag(*FString::Printf(TEXT("M2%sSpawn%d"), bMine ? TEXT("Mine") : TEXT("Camp"), SafeSlot));

	if (bMine)
	{
		const AMineGenerator* Mine = SharedMineGenerators[MineIndex].Get();
		// 矿洞里的站位用 TargetPoint（不是 PlayerStart，避免新玩家出生时被引擎随机选到矿洞）。
		for (TActorIterator<ATargetPoint> It(World); It; ++It)
		{
			if (IsValid(Mine) && It->GetLevel() == Mine->GetLevel() && It->ActorHasTag(SpawnTag))
			{
				return It->GetActorTransform();
			}
		}

		// The procedural entry lift occupies the generator origin, opens toward +X, and is
		// the shared arrival point. Keep the four capsule-sized positions inside its cab.
		return FTransform(FRotator::ZeroRotator,
			StudyMineLevel::SharedMineOrigin(MineIndex) + FVector(-38.f + 76.f * (SafeSlot % 2), -50.f + 100.f * (SafeSlot / 2), 130.f));
	}

	for (TActorIterator<APlayerStart> It(World); It; ++It)
	{
		if (It->GetLevel() == World->PersistentLevel && It->ActorHasTag(SpawnTag))
		{
			return It->GetActorTransform();
		}
	}

	// 没打 M2CampSpawn 标签时退回现存 PlayerStart 的自然顺序。
	int32 Index = 0;
	for (TActorIterator<APlayerStart> It(World); It; ++It)
	{
		if (It->GetLevel() != World->PersistentLevel) { continue; }
		if (Index++ == SafeSlot)
		{
			return It->GetActorTransform();
		}
	}

	return FTransform(FRotator::ZeroRotator,
		FVector(-250.f + 500.f * (SafeSlot % 2), -250.f + 500.f * (SafeSlot / 2), 130.f));
}

bool AstudyMultiplayerGameMode::TeleportPlayerToZone(AstudyMultiplayerPlayerState* PS, EStudyPlayerZone Zone, int32 MineIndex) const
{
	if (!PS)
	{
		return false;
	}

	APlayerController* PC = PS->GetPlayerController();
	APawn* Pawn = PC ? PC->GetPawn() : nullptr;
	if (!PC || !Pawn)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] 传送失败：slot=%d 没有可用的 PlayerController/Pawn"),
			PS->GetSlotIndex());
		return false;
	}

	const FTransform Destination = FindM2SpawnTransform(Zone, PS->GetSlotIndex(), MineIndex);
	FVector DestinationLocation = Destination.GetLocation();
	// Room spawn markers are authored for the standing capsule. A player can
	// buy a mine right or ride the lift while crouched. Preserve the same floor
	// clearance without forcing an unchecked stand or dropping from mid-air.
	if (const ACharacter* Character = Cast<ACharacter>(Pawn); Character && Character->IsCrouched())
	{
		const ACharacter* Defaults = Character->GetClass()->GetDefaultObject<ACharacter>();
		if (Defaults && Defaults->GetCapsuleComponent() && Character->GetCapsuleComponent())
		{
			DestinationLocation.Z -= Defaults->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()
				- Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
		}
	}
	const FRotator DestinationRotation = Destination.GetRotation().Rotator();
	if (!Pawn->TeleportTo(DestinationLocation, DestinationRotation, false, true))
	{
		return false;
	}

	if (AstudyCharacter* Character = Cast<AstudyCharacter>(Pawn))
	{
		if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
		{
			Move->StopMovementImmediately();
		}
	}
	PC->SetControlRotation(DestinationRotation);
	// CharacterMovement 对跨 60 米的大跳位置纠偏会因为 base 解析失败而被自治客户端忽略。
	// 同时让拥有者客户端本地 TeleportTo，下一次移动同步从新位置继续。
	if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(PC))
	{
		StudyPC->ClientM2TeleportPawn(DestinationLocation, DestinationRotation);
	}

	UE_LOG(LogTemp, Log, TEXT("[M2World] 传送：%s slot=%d -> %s | loc=%s | 同图不切关卡"),
		*PS->GetPlayerName(), PS->GetSlotIndex(),
		Zone == EStudyPlayerZone::Mine ? TEXT("矿洞") : TEXT("营地"),
		*Destination.GetLocation().ToCompactString());
	return true;
}

bool AstudyMultiplayerGameMode::HandleMineActionRequest(APlayerController* Requester, bool bEnterMine, int32 MineIndex,
	bool bEmergencyLoan)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!GS || !PS || !GS->PlayerArray.Contains(PS))
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：请求者没有本局有效 PlayerState（%s）"),
			*GetNameSafe(Requester));
		return false;
	}

	if (GS->GetPhase() != EGamePhase::InProgress)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：%s 不在对局进行阶段"), *PS->GetPlayerName());
		return false;
	}

	const int32 Slot = PS->GetSlotIndex();
	if (Slot < 0 || Slot >= MaxStudyPlayers || !PS->IsAlive() || !PS->bConnectedToRoom || !Requester->GetPawn())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：%s 座位或存活状态无效"), *PS->GetPlayerName());
		return false;
	}

	// 同一名玩家在等待生成/加载时重复点击不能重复排队或扣费；加载中回营地可以取消排队。
	if (bEnterMine && PendingMineEntries.Contains(Requester))
	{
		UE_LOG(LogTemp, Log, TEXT("[M2World] MineRequest 忽略：%s 已在等待进入矿洞"), *PS->GetPlayerName());
		return true;
	}
	if (!bEnterMine && RemovePendingMineEntry(Requester))
	{
		UE_LOG(LogTemp, Log, TEXT("[M2World] MineRequest 取消：%s 取消等待下矿，仍留在营地"), *PS->GetPlayerName());
		return true;
	}

	// 提前回营地：只影响请求者自己，不退款、不改已用次数。
	if (!bEnterMine)
	{
		if (!PS->IsInMine())
		{
			UE_LOG(LogTemp, Log, TEXT("[M2World] MineRequest 忽略：%s(slot %d) 本来就在营地"),
				*PS->GetPlayerName(), Slot);
			return false;
		}

		const AMineGenerator* ActiveMine = StudyMineLevel::IsValidMineIndex(PS->ActiveMineIndex)
			? SharedMineGenerators[PS->ActiveMineIndex].Get() : nullptr;
		if (!IsLegacyInteractionSmoke()
			&& (!IsValid(ActiveMine) || !IsNearMerchant(Requester, ActiveMine->GetLevel(), EMerchantKind::MineGuide)))
		{
			MakeMerchantReply(Cast<AstudyPlayerController>(Requester), TEXT("矿井电梯"))(TEXT("请先进入电梯，靠近控制台再返回营地。"));
			return false;
		}
		ReturnPlayerToCampOnServer(PS, TEXT("玩家主动提前回营地"));
		return true;
	}

	if (PS->IsInMine())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：%s(slot %d) 已经在矿洞里"),
			*PS->GetPlayerName(), Slot);
		return false;
	}

	// Emergency entry originates exclusively from the separately validated Banker
	// service. Normal purchases must originate at the camp mine manager.
	if (!bEmergencyLoan && !IsLegacyInteractionSmoke()
		&& !IsNearMerchant(Requester, GetWorld()->PersistentLevel, EMerchantKind::BuyMineRight))
	{
		MakeMerchantReply(Cast<AstudyPlayerController>(Requester), TEXT("矿长"))(TEXT("请先到营地矿长旁边购买开采权。"));
		return false;
	}

	if (PS->RightsBoughtToday >= AstudyGameState::MaxMineRightsPerDay)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：%s(slot %d) 今日已下矿 %d/%d 次"),
			*PS->GetPlayerName(), Slot, PS->RightsBoughtToday, AstudyGameState::MaxMineRightsPerDay);
		return false;
	}

	if (!StudyMineLevel::IsValidMineIndex(MineIndex)) { return false; }
	const int32 Price = StudyMineLevel::MinePrice(MineIndex);
	const bool bDayOver = GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f;
	if (bEmergencyLoan && (MineIndex != StudyMineLevel::SandstoneIndex || !PS->bConnectedToRoom
		|| !StudyRules::CanTakeEmergencyMineLoan(PS->Cash, PS->LoanBalance, Price,
			PS->RightsBoughtToday, bDayOver)))
	{
		return false;
	}
	if (!bEmergencyLoan && PS->Cash < Price)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：%s(slot %d) 现金 %d 不足 %d"),
			*PS->GetPlayerName(), Slot, PS->Cash, Price);
		if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester))
		{
			StudyPC->ClientM2Message(TEXT("矿长"), FString::Printf(TEXT("%s矿洞需要 %d 币，你还差 %d 币。"),
				StudyMineLevel::MineName(MineIndex), Price, Price - PS->Cash));
		}
		return false;
	}

	if (GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：%s(slot %d) 已到 20:00 收工时间"),
			*PS->GetPlayerName(), Slot);
		return false;
	}

	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	if (!StudyPC) { return false; }
	if (GS->M2MineVolumesByType.IsEmpty())
	{
		GS->M2MineVolumesByType.Init(INDEX_NONE, StudyMineLevel::MineCount);
	}
	if (GS->GetM2MineVolumeCount(MineIndex) == INDEX_NONE)
	{
		if (GS->M2MineRevision == 0) { ++GS->M2MineRevision; }
		GS->M2MineVolumesByType[MineIndex] = 0;
		GS->ForceNetUpdate();
	}

	// 首次请求由主循环发起流送。关卡异步加载期间保留请求，等本端就绪后再传送和扣费。
	// New paid mining activity cancels earlier readiness. Otherwise someone else could advance the
	// day while this player's newly purchased mining session is still in progress.
	if (PS->IsReady())
	{
		PS->SetReadyOnServer(false);
		GS->RefreshReadyPlayerCount();
		UE_LOG(LogTemp, Log, TEXT("[M2Ready] New mine request canceled earlier readiness for slot=%d"), Slot);
	}
	PendingMineEntries.Add(Requester, MineIndex);
	if (bEmergencyLoan)
	{
		PendingLoanMineEntries.Add(TWeakObjectPtr<APlayerController>(Requester));
	}
	else
	{
		PendingLoanMineEntries.Remove(TWeakObjectPtr<APlayerController>(Requester));
	}
	StudyPC->ClearM2MineReady();
	StudyPC->ClientSetM2MineEntryPending(true, false, MineIndex);
	UE_LOG(LogTemp, Log,
		TEXT("[M2World] EnterMine 排队：%s slot=%d | 等待共享矿洞与本端网格/碰撞就绪"),
		*PS->GetPlayerName(), Slot);
	return true;
}

bool AstudyMultiplayerGameMode::CompleteMineEntry(APlayerController* Requester, int32 MineIndex, bool bEmergencyLoan)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!GS || !PS || !GS->PlayerArray.Contains(PS) || GS->GetPhase() != EGamePhase::InProgress
		|| !PS->IsAlive() || !PS->bConnectedToRoom || PS->IsInMine()
		|| PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] EnterMine 取消：%s 状态已变化，不再符合下矿条件"), *GetNameSafe(Requester));
		return false;
	}
	if (!StudyMineLevel::IsValidMineIndex(MineIndex)) { return false; }
	const int32 Price = StudyMineLevel::MinePrice(MineIndex);
	const bool bDayOver = GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f;
	const bool bCanFundEntry = bEmergencyLoan
		? MineIndex == StudyMineLevel::SandstoneIndex && StudyRules::CanTakeEmergencyMineLoan(
			PS->Cash, PS->LoanBalance, Price, PS->RightsBoughtToday, bDayOver)
		: PS->Cash >= Price && PS->RightsBoughtToday < AstudyGameState::MaxMineRightsPerDay && !bDayOver;
	if (!bCanFundEntry)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] EnterMine 取消：%s 在等待期间已用完次数/现金不足/到收工时间"), *PS->GetPlayerName());
		return false;
	}

	const int32 Slot = PS->GetSlotIndex();
	const float GameMinutesPerRealSecond = 60.f / FMath::Max(AstudyGameState::RealSecondsPerGameHour, 1.f);
	const float StopClock = FMath::Min(
		GS->GetClockMinutes() + AstudyGameState::MineDurationSeconds * GameMinutesPerRealSecond,
		AstudyGameState::DayEndMinutes);

	// 先确认能传送到地图标记，再扣钱/改状态；传送失败不会白扣。
	if (!TeleportPlayerToZone(PS, EStudyPlayerZone::Mine, MineIndex))
	{
		return false;
	}

	const int32 CashPrice = bEmergencyLoan ? 0 : Price;
	PS->BeginMiningSessionOnServer(MineIndex, CashPrice, AstudyGameState::MineDurationSeconds, StopClock);
	if (bEmergencyLoan)
	{
		// Credit applies to the already-entered trip, exactly once. If an
		// entry was cancelled or failed to teleport, execution never reaches here.
		if (!PS->IsInMine())
		{
			return false;
		}
		PS->LoanBalance += static_cast<float>(Price);
		PS->ForceNetUpdate();
		AddM2DailyEvent(PS, FString::Printf(TEXT("黑社会替你买了一趟砂岩矿开采权，欠款 +%d 币"), Price));
		UE_LOG(LogTemp, Log, TEXT("[M2Bank] Emergency mine credit: slot=%d debt+%d cash unchanged=%d"),
			Slot, Price, PS->Cash);
	}

	UE_LOG(LogTemp, Log,
		TEXT("[M2World] EnterMine：%s slot=%d 扣 %d -> 现金 %d | 今日第 %d/%d 次 | 总下矿 %d 次 | 倒计时 %.0fs | 收工 %.1f | 仅传送本人"),
		*PS->GetPlayerName(), Slot, CashPrice, PS->Cash,
		PS->RightsBoughtToday, AstudyGameState::MaxMineRightsPerDay, PS->MyTrips,
		PS->MineTimeLeft, PS->MineStopClockMinutes);
	return true;
}

bool AstudyMultiplayerGameMode::RemovePendingMineEntry(APlayerController* Requester)
{
	PendingLoanMineEntries.Remove(TWeakObjectPtr<APlayerController>(Requester));
	if (PendingMineEntries.Remove(Requester) == 0)
	{
		return false;
	}
	if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester))
	{
		StudyPC->ClientSetM2MineEntryPending(false, false, INDEX_NONE);
	}
	return true;
}

void AstudyMultiplayerGameMode::CancelPendingMineEntries(int32 MineIndex)
{
	for (auto It = PendingMineEntries.CreateIterator(); It; ++It)
	{
		if (MineIndex != INDEX_NONE && It.Value() != MineIndex) { continue; }
		PendingLoanMineEntries.Remove(It.Key());
		if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(It.Key().Get()))
		{
			StudyPC->ClientSetM2MineEntryPending(false, false, INDEX_NONE);
		}
		It.RemoveCurrent();
	}
}

void AstudyMultiplayerGameMode::TickPendingMineEntries()
{
	if (PendingMineEntries.IsEmpty())
	{
		PendingLoanMineEntries.Reset();
		return;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || GS->GetPhase() != EGamePhase::InProgress
		|| GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f)
	{
		CancelPendingMineEntries();
		return;
	}
	for (auto It = PendingMineEntries.CreateIterator(); It; ++It)
	{
		AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(It.Key().Get());
		if (!IsValid(StudyPC))
		{
			PendingLoanMineEntries.Remove(It.Key());
			It.RemoveCurrent();
			continue;
		}
		const int32 MineIndex = It.Value();
		const AMineGenerator* Mine = SharedMineGenerators[MineIndex].Get();
		if (!IsValid(Mine) || !Mine->IsEntryReady()
			|| !StudyPC->HasM2MineMeshReadyForRevision(GS->M2MineRevision, MineIndex))
		{
			continue;
		}

		const bool bEmergencyLoan = PendingLoanMineEntries.Remove(It.Key()) > 0;
		It.RemoveCurrent();
		const bool bEnteredMine = CompleteMineEntry(StudyPC, MineIndex, bEmergencyLoan);
		StudyPC->ClientSetM2MineEntryPending(false, bEnteredMine, MineIndex);
		if (bEmergencyLoan && !bEnteredMine)
		{
			StudyPC->ClientM2Message(TEXT("黑社会"), TEXT("应急垫付未完成，可能已收工或条件变化。本次没有扣款或增加欠款。"));
		}
		if (bEnteredMine)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2World] EnterMine 完成：%s 的客户端已就绪，矿洞版本=%d"),
				*GetNameSafe(StudyPC), GS->M2MineRevision);
		}
	}
}

AMineGenerator* AstudyMultiplayerGameMode::EnsureSharedMineForToday(int32 MineIndex, bool& bLoadFailed)
{
	bLoadFailed = false;
	UWorld* World = GetWorld();
	if (!World || !HasAuthority())
	{
		return nullptr;
	}
	if (IsValid(SharedMineGenerators[MineIndex]))
	{
		return SharedMineGenerators[MineIndex].Get();
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || !StudyMineLevel::AreMineAssetsReady(SharedMineAssetPreload)) { return nullptr; }

	ULevel* MineLevel = StudyMineLevel::EnsureMineLoaded(World, MineIndex, bLoadFailed);
	if (!MineLevel) { return nullptr; } // Asynchronous streaming; TickMinePreparation retries.
	const FTransform MineTransform(FRotator::ZeroRotator, StudyMineLevel::SharedMineOrigin(MineIndex));
	FActorSpawnParameters SpawnParams;
	SpawnParams.OverrideLevel = MineLevel;
	SpawnParams.bDeferConstruction = true;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AMineGenerator* Mine = World->SpawnActor<AMineGenerator>(AMineGenerator::StaticClass(), MineTransform, SpawnParams);
	if (!Mine)
	{
		bLoadFailed = true;
		return nullptr;
	}

	// Share the same generator, material selection and fixtures with solo play.
	Mine->bContinuousMine = true;
	Mine->RockMaterial = StudyMineLevel::LoadRockMaterial(MineIndex);
	Mine->MineIndex = MineIndex;
	Mine->MineRevision = GS->M2MineRevision;
	Mine->FinishSpawning(MineTransform);
	SharedMineGenerators[MineIndex] = Mine;
	// The async planner has not published its chunk count yet. TickMinePreparation
	// publishes the expected count when the plan is ready, never a stale zero.
	GS->ForceNetUpdate();

	UE_LOG(LogTemp, Log,
		TEXT("[M2Mine] Planning %s for day %d, version=%d"),
		StudyMineLevel::MapPackage(MineIndex), GS->GetDayIndex(), GS->M2MineRevision);
	return Mine;
}

void AstudyMultiplayerGameMode::TickMinePreparation()
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS) { return; }
	if (GS->GetPhase() == EGamePhase::Finished)
	{
		// Freeze and replicate the final ledger first. Let the result overlay appear before
		// disposing of the large procedural cave; no new day or economy update is involved.
		if (FinalMineCleanupAt >= 0.0 && GetWorld()->GetTimeSeconds() >= FinalMineCleanupAt)
		{
			FinalMineCleanupAt = -1.0;
			ResetSharedMineForNewDay(true);
		}
		return;
	}
	if (GS->GetPhase() == EGamePhase::PreparingNextDay)
	{
		// Give the black transition time to reach and render on host/clients before destroying the old mine.
		if (GetWorld()->GetTimeSeconds() < NextDayMineResetAt) { return; }
		NextDayMineResetAt = -1.0;
		ResetSharedMineForNewDay();
		GS->SetPhase(EGamePhase::InProgress);
		GS->ForceNetUpdate();
		return;
	}
	if (GS->GetPhase() != EGamePhase::InProgress) { return; }
	for (int32 MineIndex = 0; MineIndex < GS->M2MineVolumesByType.Num(); ++MineIndex)
	{
		int32& Expected = GS->M2MineVolumesByType[MineIndex];
		if (Expected == INDEX_NONE) { continue; }
		bool bLoadFailed = false;
		const AMineGenerator* Mine = EnsureSharedMineForToday(MineIndex, bLoadFailed);
		if (bLoadFailed)
		{
			UE_LOG(LogTemp, Error, TEXT("[M2Mine] 加载 %s 失败"), StudyMineLevel::MapPackage(MineIndex));
			Expected = INDEX_NONE;
			StudyMineLevel::ReleaseMine(GetWorld(), MineIndex);
			CancelPendingMineEntries(MineIndex);
			GS->ForceNetUpdate();
		}
		else if (Mine && Expected != Mine->GetExpectedVolumeCount())
		{
			// Late arrivals also wait for chunks created by earlier digging.
			Expected = Mine->GetExpectedVolumeCount();
			GS->ForceNetUpdate();
		}
	}
}

void AstudyMultiplayerGameMode::ResetSharedMineForNewDay(bool bFinalCleanup)
{
	UWorld* World = GetWorld();
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!World || !HasAuthority())
	{
		return;
	}

	int32 VolumesBefore = 0;
	int32 HolesBefore = 0;
	for (TActorIterator<ADigVolume> It(World); It; ++It)
	{
		++VolumesBefore;
		HolesBefore += It->DigHoles.Num();
	}
	int32 DropsBefore = 0;
	for (TActorIterator<ADropItem> It(World); It; ++It)
	{
		++DropsBefore;
		It->Destroy();
	}

	// 生成器自己记录了运行时生出的矿块、外壳、平台等；先由它把这一批全部销毁。
	for (TObjectPtr<AMineGenerator>& Mine : SharedMineGenerators)
	{
		if (IsValid(Mine))
		{
			Mine->DestroyGeneratedActors();
			Mine->Destroy();
		}
		Mine = nullptr;
	}

	// 兜底：即使某个矿块没被生成器记录（旧存档/异常中断），也不能把上一天的矿体留到新一天。
	for (TActorIterator<ADigVolume> It(World); It; ++It)
	{
		if (IsValid(*It))
		{
			It->Destroy();
		}
	}

	const int32 CancelledRequests = PendingMineEntries.Num();
	CancelPendingMineEntries();
	StudyMineLevel::ReleaseSharedMines(World);

	if (GS)
	{
		// 清理旧实例并作废上一天的客户端 ACK；新实例将发布新的版本和预期数量。
		GS->M2MineVolumesByType.Reset();
		++GS->M2MineRevision;
		GS->ForceNetUpdate();
	}

	if (bFinalCleanup)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2Mine] 终局清理：矿块 %d、洞 %d、掉落 %d、取消等待下矿 %d；保留第12天最终资产快照"),
			VolumesBefore, HolesBefore, DropsBefore, CancelledRequests);
	}
	else
	{
		UE_LOG(LogTemp, Log,
			TEXT("[M2Mine] 换日清理：旧矿洞已清空（矿块 %d、洞 %d、掉落 %d、取消等待下矿 %d）| 第 %d 天首次下矿时再生成 | 版本=%d"),
			VolumesBefore, HolesBefore, DropsBefore, CancelledRequests,
			GS ? GS->GetDayIndex() : -1, GS ? GS->M2MineRevision : -1);
	}
}

void AstudyMultiplayerGameMode::HandleMiningToolUpgradeRequest(APlayerController* Requester, int32 TargetLevel)
{
	if (!Requester || !HasAuthority()) { return; }
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	const AstudyCharacter* Character = Cast<AstudyCharacter>(Requester->GetPawn());
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	if (!StudyPC || !Character || !IsActiveMatchPlayer(GS, PS) || PS->IsInMine()) { return; }

	const auto Notify = MakeMerchantReply(StudyPC, TEXT("铁匠"));
	if (TargetLevel > StudyRules::MaxMiningToolLevel || TargetLevel != PS->MiningToolLevel + 1)
	{
		Notify(TEXT("工具等级已变化，请重新和铁匠交谈。"));
		return;
	}

	UWorld* World = GetWorld();
	const FVector ViewLocation = Character->GetPawnViewLocation();
	for (TActorIterator<AMerchant> It(World); It; ++It)
	{
		if (It->Kind != EMerchantKind::Blacksmith || It->IsHidden() || It->GetLevel() != World->PersistentLevel
			|| It->GetComponentsBoundingBox(true).ComputeSquaredDistanceToPoint(ViewLocation) > FMath::Square(AMerchant::NpcInteractionReachCm))
		{
			continue;
		}

		const int32 Cost = StudyRules::MiningToolUpgradeCost(PS->MiningToolLevel);
		if (Cost <= 0) { return; }
		if (PS->Cash < Cost)
		{
			Notify(FString::Printf(TEXT("升级需要 %d 币，你还差 %d 币。"), Cost, Cost - PS->Cash));
			return;
		}
		PS->Cash -= Cost;
		PS->MiningToolLevel = TargetLevel;
		AddM2DailyEvent(PS, FString::Printf(TEXT("花 %d 币升级了%s"), Cost, StudyRules::MiningToolName(TargetLevel)));
		PS->ForceNetUpdate();
		Notify(TEXT("升级完成：") + StudyMerchantDialog::MiningToolStatus(TargetLevel));
		return;
	}
	Notify(TEXT("请到营地铁匠旁边再升级。"));
}

bool AstudyMultiplayerGameMode::HandleUnloadRequest(APlayerController* Requester)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!IsActiveMatchPlayer(GS, PS))
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Gold] Unload 拒绝：请求者状态无效/不在进行中"));
		return false;
	}

	ULevel* ExpectedLevel = GetWorld()->PersistentLevel;
	if (PS->IsInMine())
	{
		const AMineGenerator* ActiveMine = StudyMineLevel::IsValidMineIndex(PS->ActiveMineIndex)
			? SharedMineGenerators[PS->ActiveMineIndex].Get() : nullptr;
		ExpectedLevel = IsValid(ActiveMine) ? ActiveMine->GetLevel() : nullptr;
	}
	if (!IsLegacyInteractionSmoke() && !IsAtUnloadZone(Requester->GetPawn(), ExpectedLevel, PS->IsInMine()))
	{
		return false;
	}

	if (PS->CarriedWeightKg <= 0.f && PS->CarriedGoldGrams <= 0.f)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2Gold] Unload 忽略：%s 背上是空的"), *PS->GetPlayerName());
		return false;
	}

	const float DeliveredWeight = PS->CarriedWeightKg;
	const float DeliveredGold = FMath::Max(0.f, PS->CarriedGoldGrams);
	PS->CarriedWeightKg = 0.f;
	PS->CarriedGoldGrams = 0.f;
	if (PS->IsInMine())
	{
		// 矿洞卸货区 = 原单机的“暂存点”：先记入暂存，回营地时才并入仓库。
		PS->StashedGoldGrams += DeliveredGold;
		UE_LOG(LogTemp, Log,
			TEXT("[M2Gold] MineStash OK：%s slot=%d 在矿洞卸货区放下 %.2fkg，暂存 %.2fg（累计 %.2fg，回营后并入库存）"),
			*PS->GetPlayerName(), PS->GetSlotIndex(), DeliveredWeight, DeliveredGold, PS->StashedGoldGrams);
	}
	else
	{
		PS->GoldGrams += DeliveredGold;
		UE_LOG(LogTemp, Log,
			TEXT("[M2Gold] Unload OK：%s slot=%d 放下 %.2fkg，交回 %.2fg → 库存黄金 %.2fg"),
			*PS->GetPlayerName(), PS->GetSlotIndex(), DeliveredWeight, DeliveredGold, PS->GoldGrams);
	}
	return true;
}

bool AstudyMultiplayerGameMode::HandleSellAllGoldRequest(APlayerController* Requester)
{
	const auto* PS = Requester ? Requester->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
	return PS && HandleM2EconomyTradeRequest(Requester, nullptr, EStudyTradeAction::SellGold,
		PS->GoldGrams, 0.f, INDEX_NONE, 0, true);
}

bool AstudyMultiplayerGameMode::HandleRouletteBetRequest(APlayerController* Requester, int32 BetAmount, EStudyRouletteColor Color)
{
	if (!HasAuthority() || !Requester) { return false; }
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	const auto Notify = MakeMerchantReply(StudyPC, TEXT("轮盘结果"));
	if (!IsActiveMatchPlayer(GS, PS) || PS->IsInMine() || !Requester->GetPawn())
	{
		Notify(TEXT("回营地再来玩轮盘。"));
		return false;
	}
	ARouletteTable* Table = nullptr;
	for (TActorIterator<ARouletteTable> It(GetWorld()); It; ++It)
	{
		if (It->GetLevel() == GetWorld()->PersistentLevel && !It->IsHidden())
		{
			Table = *It;
			break;
		}
	}
	bool bSmoke = false;
#if !UE_BUILD_SHIPPING
	bSmoke = FParse::Param(FCommandLine::Get(), TEXT("M2DailySmoke"))
		|| FParse::Param(FCommandLine::Get(), TEXT("M2MerchantSmoke"));
#endif
	if (!Table || (!bSmoke && !Table->IsInRange(Requester->GetPawn())))
	{
		Notify(TEXT("请到轮盘旁边再下注。"));
		return false;
	}
	if (Table->IsSpinning())
	{
		Notify(TEXT("轮子还在转。等它停稳再说。"));
		return false;
	}
	if (!Table->HasPlayablePocketLayout())
	{
		Notify(TEXT("轮盘盘面尚未校准，本次不扣款。"));
		return false;
	}
	if (!StudyRules::CanPlaceRouletteBet(PS->Cash, BetAmount, static_cast<int32>(Color), Table->GreenMultiplier))
	{
		Notify(TEXT("赌注须大于 0，且不超过现金余额和可结算金额。"));
		return false;
	}
	const int32 ForceNumber = bSmoke ? M2DailySmokeForcedNumber : INDEX_NONE;
	if (!Table->StartM2AuthoritativeSpin(PS, BetAmount, Color, ForceNumber)) { return false; }
	const FStudyRouletteSpinPlan Plan = Table->GetSpinPlan();
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		AstudyPlayerController* ViewerPC = Cast<AstudyPlayerController>(It->Get());
		const auto* ViewerPS = ViewerPC ? ViewerPC->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
		if (ViewerPS && ViewerPS->bConnectedToRoom) { ViewerPC->ClientM2RouletteSpin(Plan); }
	}
	// Existing developer smoke harness uses deterministic forced outcomes. It
	// can finish the same trajectory immediately; production always waits.
	if (bSmoke && ForceNumber >= 0)
	{
		Table->FinishM2ForcedSmokeSpin();
	}
	return true;
}

void AstudyMultiplayerGameMode::CompleteM2RouletteSpin(AstudyMultiplayerPlayerState* PS, int32 Bet,
	EStudyRouletteColor Color, int32 ResultNumber, EStudyRouletteColor FinalColor, bool bFromSurface, int32 GreenMultiplier)
{
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	// A disconnected bettor still owns the already-paid stake; settle against the original
	// retained PlayerState, not against its connection, but never change assets after final lock.
	if (!HasAuthority() || !IsValid(PS) || !GS || GS->GetPhase() != EGamePhase::InProgress
		|| !GS->PlayerArray.Contains(PS) || Bet <= 0) { return; }
	const int32 Payout = StudyRules::SettleRoulettePayout(PS->Cash, PS->RouletteProfit, Bet,
		static_cast<int32>(Color), static_cast<int32>(FinalColor), GreenMultiplier);
	++PS->RouletteBetsToday;
	PS->RecordRouletteResultOnServer(Bet, Color, ResultNumber, FinalColor, Payout);
	PS->ForceNetUpdate();
	AddM2DailyEvent(PS, Payout > 0
		? FString::Printf(TEXT("在轮盘押%s %d 币，中了 %d 币"), StudyRouletteColorName(Color), Bet, Payout)
		: FString::Printf(TEXT("在轮盘押%s %d 币，输了"), StudyRouletteColorName(Color), Bet));
	const FString Body = StudyMerchantDialog::RouletteResultBody(bFromSurface ? INDEX_NONE : ResultNumber,
		StudyRouletteColorName(FinalColor), StudyRouletteColorName(Color), Bet, Payout, PS->Cash);
	if (AstudyPlayerController* PC = Cast<AstudyPlayerController>(PS->GetPlayerController()))
	{
		PC->ClientM2RouletteOutcome(Body, Payout > 0);
	}
	UE_LOG(LogTemp, Log, TEXT("[M2Roulette] Shared physical settlement slot=%d number=%d payout=%d cash=%d"),
		PS->GetSlotIndex(), ResultNumber, Payout, PS->Cash);
	// The next server tick resumes the sleep transition once all spins have settled.
}

bool AstudyMultiplayerGameMode::HandleSellGoldToBuyerRequest(APlayerController* Requester)
{
	const auto* PS = Requester ? Requester->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
	return PS && HandleM2EconomyTradeRequest(Requester, nullptr, EStudyTradeAction::SellGoldToBuyer,
		PS->GoldGrams, 0.f, INDEX_NONE, 0, true);
}

bool AstudyMultiplayerGameMode::HandleBorrowLoanRequest(APlayerController* Requester, int32 Amount, bool bBank)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	const StudyRules::FLoanTerms Terms = StudyRules::LoanTerms(bBank);
	const auto Notify = MakeMerchantReply(StudyPC, Terms.Lender);
	if (!IsActiveMatchPlayer(GS, PS) || PS->IsInMine())
	{
		Notify(TEXT("请回营地相应柜台再办理。"));
		return false;
	}
	if (GS->GetClockMinutes() >= StudyRules::DayEndMinutes - 0.01f)
	{
		Notify(TEXT("贷款和还款已经收工，明天再来吧。银行转账仍可办理。"));
		return false;
	}
	if ((bBank || !IsLegacyInteractionSmoke()) && !IsNearMerchant(Requester, GetWorld()->PersistentLevel,
		bBank ? EMerchantKind::BankManager : EMerchantKind::Banker))
	{
		Notify(TEXT("请靠近营地相应柜台办理。"));
		return false;
	}
	if (Amount <= 0)
	{
		Notify(TEXT("借钱总得借个正数。"));
		return false;
	}
	float& Balance = bBank ? PS->BankLoanBalance : PS->LoanBalance;
	const int32 Room = StudyRules::LoanRoom(Balance, Terms.Limit);
	if (Amount > Room)
	{
		Notify(FString::Printf(TEXT("最多还能借 %d 币。\n当前欠款 %d 币。"), Room, FMath::RoundToInt(Balance)));
		return false;
	}
	if (!StudyRules::TryBorrowLoan(PS->Cash, Balance, Amount, Terms.Limit))
	{
		Notify(TEXT("借款金额超过当前可记账上限或账户状态无效，本次未借款。"));
		return false;
	}
	PS->ForceNetUpdate();
	AddM2DailyEvent(PS, FString::Printf(TEXT("找%s借了 %d 币"), Terms.Lender, Amount));
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] Borrow OK：%s slot=%d 借 %d 币 | 现金=%d 欠款=%.1f"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), Amount, PS->Cash, Balance);
	Notify(FString::Printf(
		TEXT("借给你 %d 币。现在欠 %d 币，日息 %d%%，利滚利，每天早上滚一次。\n手头现金：%d 币。"),
		Amount, FMath::RoundToInt(Balance), FMath::RoundToInt(Terms.DailyRate * 100.f), PS->Cash));
	return true;
}

bool AstudyMultiplayerGameMode::HandleRepayLoanRequest(APlayerController* Requester, int32 Amount, bool bBank)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	const StudyRules::FLoanTerms Terms = StudyRules::LoanTerms(bBank);
	const auto Notify = MakeMerchantReply(StudyPC, Terms.Lender);
	if (!IsActiveMatchPlayer(GS, PS) || PS->IsInMine())
	{
		Notify(TEXT("请回营地相应柜台再办理。"));
		return false;
	}
	if (GS->GetClockMinutes() >= StudyRules::DayEndMinutes - 0.01f)
	{
		Notify(TEXT("贷款和还款已经收工，明天再来吧。银行转账仍可办理。"));
		return false;
	}
	if ((bBank || !IsLegacyInteractionSmoke()) && !IsNearMerchant(Requester, GetWorld()->PersistentLevel,
		bBank ? EMerchantKind::BankManager : EMerchantKind::Banker))
	{
		Notify(TEXT("请靠近营地相应柜台办理。"));
		return false;
	}
	float& Balance = bBank ? PS->BankLoanBalance : PS->LoanBalance;
	const int32 Owed = FMath::CeilToInt(Balance);
	if (Owed <= 0)
	{
		Notify(TEXT("你在我这里没有欠款。"));
		return false;
	}
	if (Amount <= 0)
	{
		Notify(TEXT("还款至少要是正数。"));
		return false;
	}
	const int32 Pay = StudyRules::TryRepayLoan(PS->Cash, Balance, Amount);
	if (Pay <= 0)
	{
		Notify(TEXT("你现在的现金不够还钱。"));
		return false;
	}
	PS->ForceNetUpdate();
	AddM2DailyEvent(PS, FString::Printf(TEXT("还了%s %d 币"), Terms.Lender, Pay));
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] Repay OK：%s slot=%d 还 %d 币 | 现金=%d 欠款=%.1f"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), Pay, PS->Cash, Balance);
	Notify(FString::Printf(TEXT("收了 %d 币，还剩欠款 %d 币。\n手头现金：%d 币。"),
		Pay, FMath::RoundToInt(Balance), PS->Cash));
	return true;
}

void AstudyMultiplayerGameMode::ReturnPlayerToCampOnServer(AstudyMultiplayerPlayerState* PS, const FString& Reason)
{
	if (!PS || !PS->IsInMine())
	{
		return;
	}

	const int32 Slot = PS->GetSlotIndex();
	const float Remaining = PS->MineTimeLeft;
	const float CarriedWeight = FMath::Max(0.f, PS->CarriedWeightKg);
	const float CarriedGold = FMath::Max(0.f, PS->CarriedGoldGrams);

	// 与原单机离矿的 CollectCarriedGoldFromPlayers 同口径：离开矿洞时还没放进暂存点的
	// 随身金也一起收进暂存；回营后与暂存合并，进入个人仓库。矿石重量清空。
	PS->StashedGoldGrams += CarriedGold;
	PS->CarriedGoldGrams = 0.f;
	PS->CarriedWeightKg = 0.f;

	const bool bMoved = TeleportPlayerToZone(PS, EStudyPlayerZone::Camp);
	PS->EndMiningSessionOnServer();

	// 回到营地：把矿洞暂存（含刚收的随身金）一次性并入库存黄金。
	const float SettledStash = FMath::Max(0.f, PS->StashedGoldGrams);
	PS->GoldGrams += SettledStash;
	PS->StashedGoldGrams = 0.f;
	if (SettledStash >= 0.05f)
	{
		AddM2DailyEvent(PS, FString::Printf(TEXT("从矿洞带回 %.1f g 黄金"), SettledStash));
	}

	UE_LOG(LogTemp, Log,
		TEXT("[M2World] ReturnToCamp：%s slot=%d 原因=%s | 剩余%.1fs | 传送=%d | 不退款 rights=%d cash=%d | 自动收金 %.1fkg/%.2fg → 库存 %.2fg（暂存清零）"),
		*PS->GetPlayerName(), Slot, *Reason, Remaining, bMoved ? 1 : 0, PS->RightsBoughtToday, PS->Cash,
		CarriedWeight, CarriedGold, PS->GoldGrams);
}

void AstudyMultiplayerGameMode::HandleLateReturnOnServer(AstudyMultiplayerPlayerState* PS)
{
	if (!PS || !PS->IsInMine())
	{
		return;
	}

	const int32 CashBefore = PS->Cash;
	const int32 Fee = FMath::Min(FMath::Max(CashBefore, 0), AstudyGameState::LateReturnFee);
	PS->Cash = FMath::Max(0, CashBefore - Fee);

	// 20:00 仍背在身上的含金先自动进暂存；人回到营地后立即并入个人仓库，不丢失。
	const float CarriedGold = FMath::Max(0.f, PS->CarriedGoldGrams);
	const float CarriedWeight = FMath::Max(0.f, PS->CarriedWeightKg);
	PS->StashedGoldGrams += CarriedGold;
	PS->CarriedGoldGrams = 0.f;
	PS->CarriedWeightKg = 0.f;

	ReturnPlayerToCampOnServer(PS, TEXT("20:00 收工时间到（晚归）"));
	AddM2DailyEvent(PS, FString::Printf(TEXT("20:00 晚归，被扣了 %d 币"), Fee));


	UE_LOG(LogTemp, Log,
		TEXT("[M2Daily] LateReturn：%s slot=%d 20:00 仍在矿洞 | 晚归费=%d 现金 %d->%d | 随身 %.2fkg/%.2fg 自动暂存并回营入库 -> 库存黄金 %.2fg 暂存=0"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), Fee, CashBefore, PS->Cash,
		CarriedWeight, CarriedGold, PS->GoldGrams);
}

void AstudyMultiplayerGameMode::TickMiningSessions(float DeltaSeconds)
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || GS->GetPhase() != EGamePhase::InProgress)
	{
		return;
	}

	const bool bDayOver = GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f;
	for (APlayerState* PlayerState : GS->PlayerArray)
	{
		AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState);
		if (!PS || !PS->IsInMine())
		{
			continue;
		}

		// 每个人分别扣自己的倒计时。到点只送这一个人回营地，其他人继续留在矿洞。
		PS->TickMiningSessionOnServer(DeltaSeconds);

		// 20:00 的判定优先于个人 180 秒自然到点：同一帧里两个条件同时成立，
		// 也属于“20:00 还在矿洞”，应扣晚归费（否则最后一秒进矿的人可以卡掉费用）。
		if (bDayOver)
		{
			HandleLateReturnOnServer(PS);
		}
		else if (PS->MineTimeLeft <= 0.f)
		{
			ReturnPlayerToCampOnServer(PS, TEXT("180 秒开采时间到"));
		}
	}
}

void AstudyMultiplayerGameMode::AddM2DailyEvent(AstudyMultiplayerPlayerState* Subject, const FString& Event)
{
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!HasAuthority() || !Subject || !GS || GS->GetPhase() != EGamePhase::InProgress || Event.IsEmpty())
	{
		return;
	}
	constexpr int32 MaxM2DailyEntries = 12 * AstudyGameState::MaxPlayers;
	if (M2TodayEvents.Num() >= MaxM2DailyEntries)
	{
		++M2OmittedDailyEvents;
		return;
	}
	FM2DailyEvent& Entry = M2TodayEvents.AddDefaulted_GetRef();
	Entry.Subject = Subject;
	Entry.SubjectName = Subject->GetPlayerName();
	if (Entry.SubjectName.IsEmpty())
	{
		Entry.SubjectName = FString::Printf(TEXT("玩家%d"), Subject->GetSlotIndex() + 1);
	}
	Entry.Event = Event;
}

void AstudyMultiplayerGameMode::DispatchM2MorningReports(int32 FinishedDay,
	const TMap<AstudyMultiplayerPlayerState*, int32>& InterestByPlayer)
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!HasAuthority() || !GS || GS->GetDayIndex() != FinishedDay + 1)
	{
		return;
	}

	struct FSnapshot
	{
		AstudyMultiplayerPlayerState* Player = nullptr;
		int64 AssetTotal = 0;
	};
	TArray<FSnapshot> Players;
	TArray<int64> AllAssets;
	for (APlayerState* State : GS->PlayerArray)
	{
		AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(State);
		if (!PS || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers || !PS->IsAlive())
		{
			continue;
		}
		const int64 Assets = StudyAssetRanking::NetAssetTotal(PS->Cash, PS->GoldGrams, PS->StashedGoldGrams,
			PS->CarriedGoldGrams, UstudyGameInstance::SumCraftValue(PS->HandicraftBag), PS->TotalLoanBalance(),
			GS->GetFencePricePerGram(PS->FenceFavor));
		Players.Add({ PS, Assets });
		AllAssets.Add(Assets);
	}

	const int32 Today = GS->GetDayIndex();
	FString TodayOutlook = FString::Printf(TEXT("\n今天（第 %d 天）："), Today);
	TodayOutlook += Today % 2 == 0
		? FString::Printf(TEXT("正规商人开窗口，收购额还剩 %d g；黑市换新货"), FMath::RoundToInt(GS->BuyerQuotaGrams))
		: FString(TEXT("黑市换新货；正规商人明天才来"));
	TodayOutlook += FString::Printf(TEXT("。黑市基础收购价 %.0f 币/g。"),
		GS->BlackMarketDailyRate * AstudyGameState::BasePricePerGram);

	for (const FSnapshot& Snapshot : Players)
	{
		AstudyMultiplayerPlayerState* PS = Snapshot.Player;
		const int32 Rank = StudyAssetRanking::RankForAssets(Snapshot.AssetTotal, AllAssets);

		TArray<FString> Events;
		Events.Reserve(M2TodayEvents.Num() + 1);
		for (const FM2DailyEvent& Entry : M2TodayEvents)
		{
			Events.Add((Entry.Subject.Get() == PS ? FString(TEXT("你")) : Entry.SubjectName) + Entry.Event);
		}
		// Current balance and overnight interest only appear in the owner's report.
		const int32 Interest = InterestByPlayer.FindRef(PS);
		const int32 Owed = FMath::RoundToInt(PS->TotalLoanBalance());
		if (Interest > 0)
		{
			Events.Add(FString::Printf(TEXT("利滚利 +%d 币，现在欠 %d 币"), Interest, Owed));
		}

		const TWeakObjectPtr<AstudyMultiplayerPlayerState> RankKey(PS);
		const int32 Yesterday = M2MorningPreviousRanks.FindRef(RankKey);
		const FString Body = StudyDailyReport::Compose(FinishedDay, Events, M2OmittedDailyEvents,
			Snapshot.AssetTotal, Rank, Yesterday, PS->LoanBalance, PS->BankLoanBalance, TodayOutlook);
		M2MorningPreviousRanks.Add(RankKey, Rank);
		PS->RememberMorningReportOnServer(FinishedDay, Body);
		if (AstudyPlayerController* PC = Cast<AstudyPlayerController>(PS->GetPlayerController()))
		{
			PC->ClientM2MorningReport(FinishedDay, Body);
			UE_LOG(LogTemp, Log, TEXT("[M2Report] Published day=%d slot=%d events=%d rank=%d previous=%d chars=%d"),
				FinishedDay, PS->GetSlotIndex(), Events.Num(), Rank, Yesterday, Body.Len());
		}
	}

	M2TodayEvents.Reset();
	M2OmittedDailyEvents = 0;
}

bool AstudyMultiplayerGameMode::TryAdvanceDay()
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || GS->GetPhase() != EGamePhase::InProgress)
	{
		return false;
	}

	GS->RefreshReadyPlayerCount();
	if (!GS->AllPresentReady())
	{
		return false;
	}

	const bool bLastDay = GS->GetDayIndex() >= AstudyGameState::TotalDays;
	if (bLastDay && GS->GetClockMinutes() < AstudyGameState::DayEndMinutes - 0.01f) { return false; }

	for (TActorIterator<ARouletteTable> It(GetWorld()); It; ++It)
	{
		if (It->IsSpinning()) { return false; }
	}

	if (bLastDay)
	{
		if (!bFinalDayReadyLogged)
		{
			// At the final 20:00 cutoff, cancel unpaid entries (including emergency credit),
			// then apply the same late-return cash/gold settlement as every other day.
			CancelPendingMineEntries();
			PendingLoanMineEntries.Reset();
			for (APlayerState* PlayerState : GS->PlayerArray)
			{
				if (AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
				{
					if (PS->IsInMine()) { HandleLateReturnOnServer(PS); }
				}
			}

			// All participating seat states remain in PlayerArray, including disconnected
			// players. Publish a single exact ledger only after all outstanding settlements.
			TArray<FStudyFinalStanding> Standings = StudyAssetRanking::BuildMultiplayerStandings(GS);
			if (!ensureMsgf(Standings.Num() >= GS->ReadyTarget && Standings.Num() <= MaxStudyPlayers, TEXT("Invalid final roster."))) { return false; }
			GS->SetFinalStandings(MoveTemp(Standings));
			bFinalDayReadyLogged = true;
			GS->SetPhase(EGamePhase::Finished);
			GS->ForceNetUpdate();
			FinalMineCleanupAt = GetWorld()->GetTimeSeconds() + 0.25;
			LogServerSnapshot(TEXT("第 12 天20:00终局"));
			UE_LOG(LogTemp, Log, TEXT("[M2Daily] FinalLock：第 %d 天20:00、全员准备并完成轮盘/矿洞结算，已发布最终资产快照；不生成第 13 天"),
				GS->GetDayIndex());
		}
		return false;
	}

	const int32 FromDay = GS->GetDayIndex();
	LogServerSnapshot(TEXT("换天前"));

	// 先收尾当日矿洞、滚利息，再推进共享日期；播报只读已经权威结算的结果。
	TMap<AstudyMultiplayerPlayerState*, int32> InterestByPlayer;
	for (APlayerState* PlayerState : GS->PlayerArray)
	{
		if (AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
		{
			if (PS->IsInMine())
			{
				// 任何人点准备换天都不能把别人留在旧一天：全员回营地，再由 BeginNewDay 清当日状态。
				ReturnPlayerToCampOnServer(PS, TEXT("全员换天，统一回营地"));
			}
			const float LoanBefore = PS->TotalLoanBalance();
			PS->BeginNewDayOnServer();
			InterestByPlayer.Add(PS, FMath::Max(0, FMath::RoundToInt(PS->TotalLoanBalance() - LoanBefore)));
		}
	}

	GS->BeginNewDay();
	// 全员睡觉后，在短暂黑屏期间清理旧矿洞。
	GS->SetPhase(EGamePhase::PreparingNextDay);
	GS->ForceNetUpdate();
	NextDayMineResetAt = GetWorld()->GetTimeSeconds() + 2.4;
	bFinalDayReadyLogged = false;
	DispatchM2MorningReports(FromDay, InterestByPlayer);

	UE_LOG(LogTemp, Log, TEXT("[M2] 换天：第 %d 天 -> 第 %d 天 %02d:%02d | ReadyCount=%d/%d"),
		FromDay, GS->GetDayIndex(),
		FMath::FloorToInt(GS->GetClockMinutes()) / 60, FMath::FloorToInt(GS->GetClockMinutes()) % 60,
		GS->GetReadyPlayerCount(), GS->ReadyTarget);
	LogServerSnapshot(TEXT("换天后"));
	return true;
}

void AstudyMultiplayerGameMode::PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage)
{
	ON_SCOPE_EXIT
	{
		if (auto* Rooms = GetGameInstance()->GetSubsystem<UStudyLanRoomSubsystem>())
		{
			Rooms->Record(Address + (ErrorMessage.IsEmpty() ? FString(TEXT("  H20  进房校验通过")) : TEXT("  H21  拒绝  ") + ErrorMessage.Left(100)));
		}
	};
	if (const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		const FString Supplied = UGameplayStatics::ParseOption(Options, TEXT("RoomCode"));
		const auto* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>();
		if (Rooms && Rooms->IsHostingRoom() && !Rooms->AcceptsCode(Supplied))
		{
			ErrorMessage = TEXT("房间码不匹配，请从加入游戏页重新输入。");
			UE_LOG(LogTemp, Warning, TEXT("[RoomCode] PreLogin rejected wrong code"));
			return;
		}
	}
	ErrorMessage = ValidateReconnectAdmission(Options);
	if (!ErrorMessage.IsEmpty()) { return; }
	if (GetNumPlayers() + PendingReconnectProofs.Num() >= MaxStudyPlayers)
	{
		ErrorMessage = TEXT("房间已满（最多 4 人）");
		UE_LOG(LogTemp, Warning, TEXT("[NetTest] 拒绝连接：%s（已有 %d 人）"), *Address, GetNumPlayers());
		return;
	}

	Super::PreLogin(Options, Address, UniqueId, ErrorMessage);
}

void AstudyMultiplayerGameMode::PostLogin(APlayerController* NewPlayer)
{
	// 基类会创建 PlayerState 并调用 HandleStartingNewPlayer（生成 Pawn）。
	Super::PostLogin(NewPlayer);

	if (StartReconnectProofIfNeeded(NewPlayer)) { return; }
	if (!NewPlayer)
	{
		return;
	}

	AstudyMultiplayerPlayerState* NewPS = NewPlayer->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!NewPS)
	{
		UE_LOG(LogTemp, Error, TEXT("[NetTest] PostLogin：%s 没有 AstudyMultiplayerPlayerState"), *NewPlayer->GetName());
		return;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();

	const int32 FreeSlot = FindFreeReconnectAwareSlot();
	if (FreeSlot == INDEX_NONE)
	{
		RejectReconnect(NewPlayer, TEXT("没有可用席位，请等待原房间。"));
		return;
	}

	NewPS->SetPlayerName(FString::Printf(TEXT("Player%d"), FreeSlot + 1));
	NewPS->InitializeForMatch(FreeSlot);
	IssueReconnectCredential(NewPS, NewPlayer);
	if (auto* Rooms = GetGameInstance()->GetSubsystem<UStudyLanRoomSubsystem>())
	{
		Rooms->Record(FString::Printf(TEXT("H22  %s 已入座 %d"), NewPlayer->IsLocalController() ? TEXT("房主") : *NewPlayer->GetPlayerNetworkAddress(), FreeSlot + 1));
	}

	if (GS)
	{
		GS->RefreshReadyPlayerCount();
	}

	UE_LOG(LogTemp, Log, TEXT("[NetTest] PostLogin：%s 入座 slot %d | 现在玩家数 %d / %d | Pawn=%s | Cash=%d Ready=%d"),
		*NewPS->GetPlayerName(), FreeSlot, GetNumPlayers(), MaxStudyPlayers,
		*GetNameSafe(NewPlayer->GetPawn()), NewPS->Cash, NewPS->IsReady() ? 1 : 0);
}

void AstudyMultiplayerGameMode::Logout(AController* Exiting)
{
	if (APlayerController* ExitingPC = Cast<APlayerController>(Exiting))
	{
		if (RemovePendingMineEntry(ExitingPC))
		{
			UE_LOG(LogTemp, Log, TEXT("[M2Mine] 等待下矿的玩家离开，已取消其排队请求：%s"), *GetNameSafe(ExitingPC));
		}
	}
	const FString LeavingName = Exiting && Exiting->PlayerState ? Exiting->PlayerState->GetPlayerName() : TEXT("?");
	AstudyMultiplayerPlayerState* LeavingPS = Exiting ? Cast<AstudyMultiplayerPlayerState>(Exiting->PlayerState) : nullptr;

	const bool bKeepForReconnect = KeepReconnectStateOnLogout(Exiting);
	if (LeavingPS)
	{
		LeavingPS->bConnectedToRoom = false;
		LeavingPS->SetReadyOnServer(false);
	}

	// Keep the original PC's state attached until GameSession finishes unregistering its connection.
	Super::Logout(Exiting);
	if (bKeepForReconnect && IsValid(LeavingPS) && Exiting)
	{
		// APlayerController::CleanupPlayerState destroys its PlayerState by default.
		// Detach only now; the original replicated actor remains part of the live match in GameState.
		Exiting->SetPlayerState(nullptr);
		LeavingPS->SetOwner(nullptr);
		LeavingPS->ForceNetUpdate();
	}

	int32 ReadyCount = 0;
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (GS)
	{
		ReadyCount = GS->RefreshReadyPlayerCount();
	}

	UE_LOG(LogTemp, Log, TEXT("[NetTest] Logout：%s 离开 | 剩余玩家数 %d | ReadyCount=%d/%d"),
		*LeavingName, GetNumPlayers(), ReadyCount, GS ? GS->ReadyTarget : 0);
}

void AstudyMultiplayerGameMode::BeginPlay()
{
	Super::BeginPlay();
	SharedMineAssetPreload = StudyMineLevel::PreloadMineAssets();

	// Camp 联机是在原单人营地上启动的：只关闭旧 GameInstance 里的 AI 对手名单和主菜单标记，
	// 不调用 ResetRun、不把任何单人玩法状态当成联机真值。所有联机真值仍在 GameState/PlayerState。
	if (UstudyGameInstance* GI = Cast<UstudyGameInstance>(UGameplayStatics::GetGameInstance(this)))
	{
		GI->bMainMenuDone = true;
		GI->bMultiplayerMode = true;
		GI->Rivals.Reset();
	}

	// GameMode 只在服务器存在。Listen Server 时 NetMode 是 NM_ListenServer；
	// 独立专用服务器是 NM_DedicatedServer。
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	UE_LOG(LogTemp, Log, TEXT("[NetTest] GameMode BeginPlay：NetMode=%d，最大人数=%d，默认 Pawn=%s，PC=%s，PS=%s，GS=%s"),
		static_cast<int32>(GetNetMode()), MaxStudyPlayers,
		*GetNameSafe(DefaultPawnClass.Get()), *GetNameSafe(PlayerControllerClass.Get()),
		*GetNameSafe(PlayerStateClass.Get()), *GetNameSafe(GS ? GS->GetClass() : nullptr));
}

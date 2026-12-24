#include "studyMultiplayerGameMode.h"
#include "studyMultiplayerPlayerState.h"
#include "studyGameState.h"
#include "studyPlayerController.h"
#include "studyCharacter.h"
#include "DigVolume.h"
#include "DropItem.h"
#include "MineGenerator.h"
#include "StudyMineLevel.h"
#include "StudyMerchantDialog.h"
#include "Engine/Level.h"
#include "Merchant.h"
#include "UnloadZone.h"
#include "BagHUD.h"
#include "Components/BoxComponent.h"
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
			&& GS->GetPhase() == EGamePhase::InProgress && PS->IsAlive()
			&& PS->GetSlotIndex() >= 0 && PS->GetSlotIndex() < MaxStudyPlayers;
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
		GS->GetReadyPlayerCount(), MaxStudyPlayers,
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
			TEXT("[M2][%s] Server：slot=%d name=%s cash=%d gold=%.1f stash=%.2f carry=%.1f/%.1f bag=%d favor=%d loan=%.1f rights=%d bets=%d betDone=%d rejected=%d ready=%d alive=%d trips=%d profit=%d zone=%s mineTime=%.1f stop=%.1f lastRoulette=%d:%d:%d/%d"),
			Label, Slot, *PS->GetPlayerName(), PS->Cash, PS->GoldGrams, PS->StashedGoldGrams,
			PS->CarriedWeightKg, PS->CarriedGoldGrams, PS->HandicraftBag.Num(), PS->FenceFavor, PS->LoanBalance,
			PS->RightsBoughtToday, PS->RouletteBetsToday, PS->bMandatoryBetDone ? 1 : 0, PS->bBuyerRejectedToday ? 1 : 0,
			PS->IsReady() ? 1 : 0, PS->IsAlive() ? 1 : 0, PS->MyTrips, PS->RouletteProfit,
			PS->IsInMine() ? TEXT("Mine") : TEXT("Camp"), PS->MineTimeLeft, PS->MineStopClockMinutes,
			PS->bHasRouletteResult ? 1 : 0, PS->LastRouletteNumber, PS->LastRouletteBetAmount, PS->LastRoulettePayout);
	}
}

bool AstudyMultiplayerGameMode::HandleReadyRequest(APlayerController* Requester, bool bWantsReady)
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

	if (bWantsReady && !PS->IsAlive())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2] ReadyRequest 拒绝：%s(slot %d) 已不在局内，不能准备"),
			*PS->GetPlayerName(), Slot);
		return false;
	}

	// 等待大厅：这里的准备是“准备开局”，不检查每日强制注；与正式开始后的准备换天分开。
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
			*PS->GetPlayerName(), Slot, bWantsReady ? 1 : 0, LobbyReadyCount, MaxStudyPlayers);

		if (bWantsReady && LobbyReadyCount == MaxStudyPlayers
			&& GetNumPlayers() == MaxStudyPlayers && HasFourValidPlayers())
		{
			StartMatchFromWaitingRoom();
		}
		return true;
	}

	if (bWantsReady)
	{
		// 每日强制注门槛：必须先实际完成一注（或现金为 0 自动完成），否则不能准备。
		PS->RefreshMandatoryBetDoneOnServer();
		if (!PS->HasCompletedMandatoryBet())
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[M2Daily] ReadyRequest 拒绝：%s(slot %d) 尚未完成今日强制注（已下注 %d 次，现金 %d）"),
				*PS->GetPlayerName(), Slot, PS->RouletteBetsToday, PS->Cash);
			return false;
		}
	}

	if (PS->IsReady() == bWantsReady)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2] ReadyRequest 忽略：%s(slot %d) 已经是 ready=%d（幂等）"),
			*PS->GetPlayerName(), Slot, bWantsReady ? 1 : 0);
		return true;
	}

	// 只信 Requester 连接对应的 PlayerState；请求里只有 bool，不接收客户端传来的座位号或钱数。
	PS->SetReadyOnServer(bWantsReady);
	const int32 ReadyCount = GS->RefreshReadyPlayerCount();

	UE_LOG(LogTemp, Log, TEXT("[M2] ReadyRequest：%s(slot %d) -> ready=%d | ReadyCount=%d/%d"),
		*PS->GetPlayerName(), Slot, bWantsReady ? 1 : 0, ReadyCount, MaxStudyPlayers);

	if (bWantsReady && ReadyCount == MaxStudyPlayers)
	{
		TryAdvanceDay();
	}

	return true;
}

void AstudyMultiplayerGameMode::StartMatchFromWaitingRoom()
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!HasAuthority() || !GS || GS->GetPhase() != EGamePhase::WaitingToStart
		|| !HasFourValidPlayers() || GetNumPlayers() != MaxStudyPlayers
		|| GS->RefreshReadyPlayerCount() != MaxStudyPlayers)
	{
		return;
	}

	// 正式开始前统一重置一次：此前在大厅的移动/准备不产生任何经济或天数结果。
	for (APlayerState* PlayerState : GS->PlayerArray)
	{
		if (AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
		{
			PS->InitializeForMatch(PS->GetSlotIndex());
		}
	}

	GS->ResetForMatch();
	GS->SetPhase(EGamePhase::InProgress);
	GS->RefreshReadyPlayerCount();
	UE_LOG(LogTemp, Log,
		TEXT("[M2Lobby] 四人全部准备 -> 重置并正式开始：第 1 天 08:00，Phase=InProgress，准备数清零，时钟从这里开始走"));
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
	const FVector DestinationLocation = Destination.GetLocation();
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

bool AstudyMultiplayerGameMode::HandleMineActionRequest(APlayerController* Requester, bool bEnterMine, int32 MineIndex)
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
	if (Slot < 0 || Slot >= MaxStudyPlayers || !PS->IsAlive())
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

		ReturnPlayerToCampOnServer(PS, TEXT("玩家主动提前回营地"));
		return true;
	}

	if (PS->IsInMine())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：%s(slot %d) 已经在矿洞里"),
			*PS->GetPlayerName(), Slot);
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
	if (PS->Cash < Price)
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
	PendingMineEntries.Add(Requester, MineIndex);
	StudyPC->ClearM2MineReady();
	StudyPC->ClientSetM2MineEntryPending(true, false, MineIndex);
	UE_LOG(LogTemp, Log,
		TEXT("[M2World] EnterMine 排队：%s slot=%d | 等待共享矿洞与本端网格/碰撞就绪"),
		*PS->GetPlayerName(), Slot);
	return true;
}

bool AstudyMultiplayerGameMode::CompleteMineEntry(APlayerController* Requester, int32 MineIndex)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!GS || !PS || !GS->PlayerArray.Contains(PS) || GS->GetPhase() != EGamePhase::InProgress
		|| !PS->IsAlive() || PS->IsInMine() || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] EnterMine 取消：%s 状态已变化，不再符合下矿条件"), *GetNameSafe(Requester));
		return false;
	}
	const int32 Price = StudyMineLevel::MinePrice(MineIndex);
	if (PS->RightsBoughtToday >= AstudyGameState::MaxMineRightsPerDay
		|| PS->Cash < Price
		|| GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f)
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

	PS->BeginMiningSessionOnServer(MineIndex, Price, AstudyGameState::MineDurationSeconds, StopClock);
	// 付完开采权后现金可能变成 0：按规则当天强制注自动视为完成（当天保持有效）。
	PS->RefreshMandatoryBetDoneOnServer();

	UE_LOG(LogTemp, Log,
		TEXT("[M2World] EnterMine：%s slot=%d 扣 %d -> 现金 %d | 今日第 %d/%d 次 | 总下矿 %d 次 | 倒计时 %.0fs | 收工 %.1f | 仅传送本人"),
		*PS->GetPlayerName(), Slot, Price, PS->Cash,
		PS->RightsBoughtToday, AstudyGameState::MaxMineRightsPerDay, PS->MyTrips,
		PS->MineTimeLeft, PS->MineStopClockMinutes);
	return true;
}

bool AstudyMultiplayerGameMode::RemovePendingMineEntry(APlayerController* Requester)
{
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

		It.RemoveCurrent();
		const bool bEnteredMine = CompleteMineEntry(StudyPC, MineIndex);
		StudyPC->ClientSetM2MineEntryPending(false, bEnteredMine, MineIndex);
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
	if (!GS) { return nullptr; }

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

void AstudyMultiplayerGameMode::ResetSharedMineForNewDay()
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

	UE_LOG(LogTemp, Log,
		TEXT("[M2Mine] 换日清理：旧矿洞已清空（矿块 %d、洞 %d、掉落 %d、取消等待下矿 %d）| 第 %d 天首次下矿时再生成 | 版本=%d"),
		VolumesBefore, HolesBefore, DropsBefore, CancelledRequests,
		GS ? GS->GetDayIndex() : -1, GS ? GS->M2MineRevision : -1);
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
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	const auto Notify = MakeMerchantReply(StudyPC, TEXT("黄金黑商"));
	if (!IsActiveMatchPlayer(GS, PS))
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Gold] Sell 拒绝：请求者状态无效/不在进行中"));
		Notify(TEXT("现在不能卖金。"));
		return false;
	}

	if (PS->IsInMine())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Gold] Sell 拒绝：%s 在矿洞，必须先回营地"), *PS->GetPlayerName());
		Notify(TEXT("回营地再来找我。"));
		return false;
	}

	if (GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Gold] Sell 拒绝：%s 已到 20:00 收工时间，黑市已收摊（次日再卖）"),
			*PS->GetPlayerName());
		Notify(TEXT("已经到 20:00，黑市收摊了，明天再来。"));
		return false;
	}

	if (PS->GoldGrams < 0.05f)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2Gold] Sell 忽略：%s 没有库存黄金"), *PS->GetPlayerName());
		Notify(TEXT("你身上没有库存黄金。"));
		return false;
	}

	const float Sold = PS->GoldGrams;
	const float UnitPrice = GS->GetFencePricePerGram(PS->FenceFavor);
	const int32 Earned = FMath::RoundToInt(Sold * UnitPrice);
	const int32 FavorBefore = PS->FenceFavor;
	const float MultiplierBefore = GS->BlackMarketMultiplier;

	// 与旧单机 SellGold 同一套规则：全部成交、入账、好感每 5g +1、卖量砸黑市价。
	PS->GoldGrams = 0.f;
	PS->Cash += Earned;
	PS->FenceFavor = FMath::Clamp(PS->FenceFavor + FMath::FloorToInt(Sold / 5.f), 0, 100);
	GS->ApplyBlackMarketDump(Sold);

	UE_LOG(LogTemp, Log,
		TEXT("[M2Gold] Sell OK：%s slot=%d 卖 %.2fg × %.2f币/g = +%d币 | 现金 %d | 好感 %d->%d | 砸价 %.3f->%.3f"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), Sold, UnitPrice, Earned,
		PS->Cash, FavorBefore, PS->FenceFavor, MultiplierBefore, GS->BlackMarketMultiplier);
	Notify(FString::Printf(
		TEXT("这 %.1f g 按 %.0f 币/g 收了：+%d 币。\n手头现金 %d 币，好感 %d -> %d。"),
		Sold, UnitPrice, Earned, PS->Cash, FavorBefore, PS->FenceFavor));
	return true;
}

bool AstudyMultiplayerGameMode::HandleRouletteBetRequest(APlayerController* Requester, int32 BetAmount, EStudyRouletteColor Color)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	const auto Notify = MakeMerchantReply(StudyPC, TEXT("轮盘结果"));
	if (!IsActiveMatchPlayer(GS, PS))
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Roulette] Bet 拒绝：请求者状态无效/不在进行中"));
		Notify(TEXT("现在不能下注。"));
		return false;
	}

	if (PS->IsInMine())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Roulette] Bet 拒绝：%s 在矿洞，必须回营地才能下注"), *PS->GetPlayerName());
		Notify(TEXT("回营地再来玩轮盘。"));
		return false;
	}

	const int32 ColorIndex = static_cast<int32>(Color);
	if (ColorIndex < 0 || ColorIndex > 2)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Roulette] Bet 拒绝：%s 传来无效颜色 %d"), *PS->GetPlayerName(), ColorIndex);
		Notify(TEXT("这个颜色不能押。"));
		return false;
	}

	PS->RefreshMandatoryBetDoneOnServer();
	const bool bAfterHours = GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f;

	// 20:00 后只允许还没完成强制注的人补做；已完成的人不能再加注。
	if (bAfterHours && PS->RouletteBetsToday >= 1)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[M2Roulette] Bet 拒绝：%s 已到 20:00 收工时间且已完成今日强制注，不能再加注"),
			*PS->GetPlayerName());
		Notify(TEXT("已经收工，今天已完成强制注，不能再加注了。"));
		return false;
	}

	if (PS->RouletteBetsToday >= AstudyGameState::RouletteMaxBetsPerDay)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Roulette] Bet 拒绝：%s 今日已下注 %d/%d 次，达到上限"),
			*PS->GetPlayerName(), PS->RouletteBetsToday, AstudyGameState::RouletteMaxBetsPerDay);
		Notify(FString::Printf(TEXT("今天的三注已经下满了（%d/%d）。"), PS->RouletteBetsToday, AstudyGameState::RouletteMaxBetsPerDay));
		return false;
	}

	if (PS->Cash <= 0)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2Roulette] Bet 拒绝：%s 现金为 0，已视为完成当日强制注"),
			*PS->GetPlayerName());
		Notify(TEXT("你身上一分钱都没有，今天强制注已自动视为完成。"));
		return false;
	}

	const int32 MinStake = AstudyGameState::GetRouletteMinStakeForCash(PS->Cash);
	const int32 MaxStake = AstudyGameState::GetRouletteMaxStakeForCash(PS->Cash);
	if (BetAmount < MinStake || BetAmount > MaxStake)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[M2Roulette] Bet 拒绝：%s 下注 %d 不在本注允许区间 [%d, %d]（下注前现金 %d）"),
			*PS->GetPlayerName(), BetAmount, MinStake, MaxStake, PS->Cash);
		Notify(FString::Printf(TEXT("这一注只能押 %d ~ %d 币。"), MinStake, MaxStake));
		return false;
	}

	const int32 CashBefore = PS->Cash;
	// 结果只在服务器生成；冒烟测试可临时指定号码，正式运行时始终由服务器随机。
	int32 Number = 0;
	if (M2DailySmokeForcedNumber >= 0 && M2DailySmokeForcedNumber <= 36)
	{
		Number = M2DailySmokeForcedNumber;
	}
	else
	{
		Number = StudyRules::RollRoulettePocket();
	}
	const EStudyRouletteColor ResultColor = StudyRouletteColorOf(Number);
	const bool bWon = (Color == ResultColor);
	const int32 PayoutMultiplier = (Color == EStudyRouletteColor::Green) ? 36 : 2;
	const int32 Payout = bWon ? BetAmount * PayoutMultiplier : 0;

	PS->Cash = CashBefore - BetAmount + Payout;
	PS->RouletteProfit += (Payout - BetAmount);
	PS->RouletteBetsToday++;
	PS->bMandatoryBetDone = true;
	PS->RecordRouletteResultOnServer(BetAmount, Color, Number, ResultColor, Payout);
	PS->RefreshMandatoryBetDoneOnServer();

	UE_LOG(LogTemp, Log,
		TEXT("[M2Roulette] Spin：%s slot=%d 押%s %d币 → 开%d号%s | %s 返还%d | 现金 %d->%d | 今日第%d/%d注 | 盈亏累计%d | 强制注=完成"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), StudyRouletteColorName(Color), BetAmount,
		Number, StudyRouletteColorName(ResultColor), bWon ? TEXT("中") : TEXT("没中"), Payout,
		CashBefore, PS->Cash, PS->RouletteBetsToday, AstudyGameState::RouletteMaxBetsPerDay, PS->RouletteProfit);
	// 结果已由服务器确定。先让所有客户端把轮盘转到同一号码，停稳后再给下注者弹结算文字；
	// 不再走“立刻弹结果”的 ClientM2Message，否则会看不到转动过程。
	if (UWorld* World = GetWorld())
	{
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			AstudyPlayerController* ViewerPC = Cast<AstudyPlayerController>(It->Get());
			if (ViewerPC)
			{
				ViewerPC->ClientM2RouletteSpin(
					BetAmount, Color, Number, Payout, PS->Cash, PS->RouletteBetsToday, ViewerPC == StudyPC);
			}
		}
	}
	return true;
}

bool AstudyMultiplayerGameMode::HandleSellGoldToBuyerRequest(APlayerController* Requester)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	const auto Notify = MakeMerchantReply(StudyPC, TEXT("正规买家"));

	if (!IsActiveMatchPlayer(GS, PS))
	{
		Notify(TEXT("现在不能交易。"));
		return false;
	}
	if (PS->IsInMine())
	{
		Notify(TEXT("回营地再来找我。"));
		return false;
	}
	if (GS->GetDayIndex() % 2 != 0)
	{
		Notify(TEXT("今天我不当班，双数日再来。"));
		return false;
	}
	if (GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f)
	{
		Notify(TEXT("已经收工了，明天再来。"));
		return false;
	}
	if (PS->bBuyerRejectedToday)
	{
		Notify(TEXT("今天你的货已经验过了，我不再收你的货。"));
		return false;
	}
	if (PS->GoldGrams < 0.05f)
	{
		Notify(TEXT("你身上没有可以卖的黄金。"));
		return false;
	}
	if (GS->BuyerQuotaGrams < 0.05f)
	{
		Notify(TEXT("这一季的额度已经被收满了。"));
		return false;
	}

	const float Sold = FMath::Min(PS->GoldGrams, GS->BuyerQuotaGrams);
	const int32 Earned = FMath::RoundToInt(Sold * static_cast<float>(AstudyGameState::BasePricePerGram));
	PS->GoldGrams = FMath::Max(0.f, PS->GoldGrams - Sold);
	PS->Cash += Earned;
	GS->BuyerQuotaGrams = FMath::Max(0.f, GS->BuyerQuotaGrams - Sold);
	GS->ApplyBlackMarketDump(Sold);

	UE_LOG(LogTemp, Log,
		TEXT("[M2Economy] BuyerSell OK：%s slot=%d 卖 %.2fg × 1000币/g = +%d币 | 现金=%d 剩余黄金=%.2fg 剩余额度=%.2fg"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), Sold, Earned, PS->Cash, PS->GoldGrams, GS->BuyerQuotaGrams);
	Notify(FString::Printf(
		TEXT("按申报重量收了 %.1f g，以 1,000 币/g 结算：+%d 币。\n本季剩余额度 %.1f g。"),
		Sold, Earned, GS->BuyerQuotaGrams));
	return true;
}

bool AstudyMultiplayerGameMode::HandleBorrowLoanRequest(APlayerController* Requester, int32 Amount)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	const auto Notify = MakeMerchantReply(StudyPC, TEXT("黑社会"));
	if (!IsActiveMatchPlayer(GS, PS))
	{
		Notify(TEXT("现在不谈生意。"));
		return false;
	}
	if (Amount <= 0)
	{
		Notify(TEXT("借钱总得借个正数。"));
		return false;
	}
	const int32 Room = StudyRules::LoanRoom(PS->LoanBalance);
	if (Amount > Room)
	{
		Notify(FString::Printf(TEXT("最多还能借 %d 币。\n当前欠款 %d 币。"), Room, FMath::RoundToInt(PS->LoanBalance)));
		return false;
	}
	PS->Cash += Amount;
	PS->LoanBalance += static_cast<float>(Amount);
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] Borrow OK：%s slot=%d 借 %d 币 | 现金=%d 欠款=%.1f"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), Amount, PS->Cash, PS->LoanBalance);
	Notify(FString::Printf(
		TEXT("借给你 %d 币。现在欠 %d 币，日息 10%%，利滚利，每天早上滚一次。\n手头现金：%d 币。"),
		Amount, FMath::RoundToInt(PS->LoanBalance), PS->Cash));
	return true;
}

bool AstudyMultiplayerGameMode::HandleRepayLoanRequest(APlayerController* Requester, int32 Amount)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	const auto Notify = MakeMerchantReply(StudyPC, TEXT("黑社会"));
	if (!IsActiveMatchPlayer(GS, PS))
	{
		Notify(TEXT("现在不谈生意。"));
		return false;
	}
	const int32 Owed = FMath::CeilToInt(PS->LoanBalance);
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
	const int32 Pay = StudyRules::RepaymentAmount(Amount, PS->Cash, PS->LoanBalance);
	if (Pay <= 0)
	{
		Notify(TEXT("你现在的现金不够还钱。"));
		return false;
	}
	PS->Cash -= Pay;
	PS->LoanBalance = StudyRules::BalanceAfterRepayment(PS->LoanBalance, Pay);
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] Repay OK：%s slot=%d 还 %d 币 | 现金=%d 欠款=%.1f"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), Pay, PS->Cash, PS->LoanBalance);
	Notify(FString::Printf(TEXT("收了 %d 币，还剩欠款 %d 币。\n手头现金：%d 币。"),
		Pay, FMath::RoundToInt(PS->LoanBalance), PS->Cash));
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

	PS->RefreshMandatoryBetDoneOnServer();

	UE_LOG(LogTemp, Log,
		TEXT("[M2Daily] LateReturn：%s slot=%d 20:00 仍在矿洞 | 晚归费=%d 现金 %d->%d | 随身 %.2fkg/%.2fg 自动暂存并回营入库 -> 库存黄金 %.2fg 暂存=0 | 强制注完成=%d"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), Fee, CashBefore, PS->Cash,
		CarriedWeight, CarriedGold, PS->GoldGrams, PS->HasCompletedMandatoryBet() ? 1 : 0);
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

bool AstudyMultiplayerGameMode::TryAdvanceDay()
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || GS->GetPhase() != EGamePhase::InProgress || !HasFourValidPlayers())
	{
		return false;
	}

	const int32 ReadyCount = GS->RefreshReadyPlayerCount();
	if (ReadyCount != MaxStudyPlayers)
	{
		return false;
	}

	for (APlayerState* PlayerState : GS->PlayerArray)
	{
		const AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState);
		if (!PS || !PS->HasCompletedMandatoryBet())
		{
			UE_LOG(LogTemp, Warning, TEXT("[M2Daily] 拒绝换天/锁定：仍有玩家未完成当日强制注"));
			return false;
		}
	}

	if (GS->GetDayIndex() >= AstudyGameState::TotalDays)
	{
		if (!bFinalDayReadyLogged)
		{
			bFinalDayReadyLogged = true;

			// 第 12 天全准备 = 终局锁定。先把还在矿洞的人送回营地（非晚归，不收晚归费），
			// 然后把阶段切到 Finished，所有玩法请求（挖矿/卖金/下注/准备）会统一拒绝。
			for (APlayerState* PlayerState : GS->PlayerArray)
			{
				if (AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
				{
					if (PS->IsInMine())
					{
						ReturnPlayerToCampOnServer(PS, TEXT("第 12 天终局锁定，统一回营地"));
					}
				}
			}

			GS->SetPhase(EGamePhase::Finished);
			LogServerSnapshot(TEXT("第 12 天全员准备"));
			UE_LOG(LogTemp, Log, TEXT("[M2Daily] FinalLock：第 %d 天全员完成强制注并准备，进入已结束/锁定阶段；不生成第 13 天（清盘/小黑屋/暗投待终局模块）"),
				GS->GetDayIndex());
		}
		return false;
	}

	const int32 FromDay = GS->GetDayIndex();
	LogServerSnapshot(TEXT("换天前"));

	// 先清每人的准备与当日状态，再推进共享日期。跨天资产（现金/金重/背包/好感/贷款）保留。
	for (APlayerState* PlayerState : GS->PlayerArray)
	{
		if (AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
		{
			if (PS->IsInMine())
			{
				// 任何人点准备换天都不能把别人留在旧一天：全员回营地，再由 BeginNewDay 清当日状态。
				ReturnPlayerToCampOnServer(PS, TEXT("全员换天，统一回营地"));
			}
			PS->BeginNewDayOnServer();
		}
	}

	GS->BeginNewDay();
	// 四人睡觉后，在短暂黑屏期间清理旧矿洞。
	GS->SetPhase(EGamePhase::PreparingNextDay);
	GS->ForceNetUpdate();
	NextDayMineResetAt = GetWorld()->GetTimeSeconds() + 0.25;
	bFinalDayReadyLogged = false;

	UE_LOG(LogTemp, Log, TEXT("[M2] 换天：第 %d 天 -> 第 %d 天 %02d:%02d | ReadyCount=%d/%d"),
		FromDay, GS->GetDayIndex(),
		FMath::FloorToInt(GS->GetClockMinutes()) / 60, FMath::FloorToInt(GS->GetClockMinutes()) % 60,
		GS->GetReadyPlayerCount(), MaxStudyPlayers);
	LogServerSnapshot(TEXT("换天后"));
	return true;
}

void AstudyMultiplayerGameMode::PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage)
{
	if (const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		const FString Supplied = UGameplayStatics::ParseOption(Options, TEXT("RoomCode"));
		if (!GI->M2RoomCode.IsEmpty() && Supplied != GI->M2RoomCode)
		{
			ErrorMessage = TEXT("房间码不匹配，请从加入游戏页重新输入。");
			UE_LOG(LogTemp, Warning, TEXT("[RoomCode] PreLogin rejected wrong code"));
			return;
		}
	}
	if (GetNumPlayers() >= MaxStudyPlayers)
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

	// 找 0-3 里还没被占用的座位号。
	bool bUsed[MaxStudyPlayers] = { false, false, false, false };
	if (GS)
	{
		for (APlayerState* ExistingPS : GS->PlayerArray)
		{
			if (const AstudyMultiplayerPlayerState* Existing = Cast<AstudyMultiplayerPlayerState>(ExistingPS))
			{
				const int32 Slot = Existing->GetSlotIndex();
				if (Slot >= 0 && Slot < MaxStudyPlayers)
				{
					bUsed[Slot] = true;
				}
			}
		}
	}

	int32 FreeSlot = INDEX_NONE;
	for (int32 i = 0; i < MaxStudyPlayers; ++i)
	{
		if (!bUsed[i])
		{
			FreeSlot = i;
			break;
		}
	}

	if (FreeSlot == INDEX_NONE)
	{
		UE_LOG(LogTemp, Error, TEXT("[NetTest] PostLogin：没有空座位，但 PreLogin 已经放行了 %s"), *NewPlayer->GetName());
		return;
	}

	NewPS->SetPlayerName(FString::Printf(TEXT("Player%d"), FreeSlot + 1));
	NewPS->InitializeForMatch(FreeSlot);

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

	// Logout 发生在 PlayerController::CleanupPlayerState 之前：此刻离场者的 PlayerState
	// 还在 GameState->PlayerArray 里。先把他的准备状态清掉再重算，避免 ReadyCount
	// 继续把已经掉线的人算进去（PlayerState 随后销毁时会从 PlayerArray 移除）。
	if (LeavingPS)
	{
		LeavingPS->SetReadyOnServer(false);
	}

	Super::Logout(Exiting);

	int32 ReadyCount = 0;
	if (AstudyGameState* GS = GetGameState<AstudyGameState>())
	{
		ReadyCount = GS->RefreshReadyPlayerCount();
	}

	UE_LOG(LogTemp, Log, TEXT("[NetTest] Logout：%s 离开 | 剩余玩家数 %d | ReadyCount=%d/%d"),
		*LeavingName, GetNumPlayers(), ReadyCount, MaxStudyPlayers);
}

void AstudyMultiplayerGameMode::BeginPlay()
{
	Super::BeginPlay();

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

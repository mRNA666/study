#include "studyMultiplayerGameMode.h"
#include "studyMultiplayerPlayerState.h"
#include "studyGameState.h"
#include "studyPlayerController.h"
#include "studyCharacter.h"
#include "DigVolume.h"
#include "DropItem.h"
#include "StudyM2HUD.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/OnlineReplStructs.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/World.h"
#include "Engine/TargetPoint.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	constexpr int32 MaxStudyPlayers = AstudyGameState::MaxPlayers;

	/** -M2StateSmoke 的服务器测试步骤。 */
	enum class EM2SmokeStep : int32
	{
		WaitPlayers = 0,
		WaitInitialAcks,
		SeedDelay,
		WaitOneReady,
		WaitReportsAfterOneReady,
		WaitZeroReady,
		WaitReportsAfterUnready,
		WaitAllReadyAdvance,
		WaitReportsAfterAdvance,
		Done,
		Failed
	};

	/** -M2WorldSmoke 的服务器测试步骤。 */
	enum class EM2WorldSmokeStep : int32
	{
		WaitPlayers = 0,
		WaitInitialAcks,
		WaitSlot0Enter,
		WaitReportsAfterSlot0,
		WaitSlot1Enter,
		WaitSlot0TimerExpire,
		WaitReportsAfterTimeout,
		WaitSlot1Leave,
		WaitReportsAfterLeave,
		WaitSlot2Enter,
		WaitAllReadyAdvance,
		WaitReportsAfterAdvance,
		Done,
		Failed
	};

	/** -M2DigSmoke 的服务器测试步骤。 */
	enum class EM2DigSmokeStep : int32
	{
		WaitPlayers = 0,
		WaitMineEntries,
		WaitReportsAfterSetup,
		WaitDig,
		WaitReportsAfterDig,
		WaitPickup,
		WaitReportsAfterPickup,
		WaitBackAtCamp,
		WaitUnload,
		WaitSell,
		Done,
		Failed
	};
}

AstudyMultiplayerGameMode::AstudyMultiplayerGameMode()
{
	PrimaryActorTick.bCanEverTick = true;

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

	// M2：每个本地客户端创建专用的最小准备 HUD（只读复制状态，按钮走 RequestSetReady）。
	// 旧 BagHUD / 单机 UI 不参与联机测试；Dedicated Server 不会创建控件。
	HUDClass = AStudyM2HUD::StaticClass();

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

	// M2：共享时钟只在服务器推进，客户端靠 ClockMinutes 复制看到同一时间。
	TickSharedClock(DeltaSeconds);
	TickMiningSessions(DeltaSeconds);

	const float Now = GetWorld()->GetTimeSeconds();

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
			TEXT("[M2][%s] Server：slot=%d name=%s cash=%d gold=%.1f stash=%.2f bag=%d favor=%d loan=%.1f rights=%d bets=%d rejected=%d ready=%d alive=%d trips=%d profit=%d zone=%s mineTime=%.1f stop=%.1f"),
			Label, Slot, *PS->GetPlayerName(), PS->Cash, PS->GoldGrams, PS->StashedGoldGrams,
			PS->HandicraftBag.Num(), PS->FenceFavor, PS->LoanBalance,
			PS->RightsBoughtToday, PS->RouletteBetsToday, PS->bBuyerRejectedToday ? 1 : 0,
			PS->IsReady() ? 1 : 0, PS->IsAlive() ? 1 : 0, PS->MyTrips, PS->RouletteProfit,
			PS->IsInMine() ? TEXT("Mine") : TEXT("Camp"), PS->MineTimeLeft, PS->MineStopClockMinutes);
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

	if (GS->GetPhase() != EGamePhase::InProgress)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2] ReadyRequest 拒绝：%s 当前不在对局进行阶段（Phase=%d）"),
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

FTransform AstudyMultiplayerGameMode::FindM2SpawnTransform(EStudyPlayerZone Zone, int32 Slot) const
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
		// 矿洞里的站位用 TargetPoint（不是 PlayerStart，避免新玩家出生时被引擎随机选到矿洞）。
		for (TActorIterator<ATargetPoint> It(World); It; ++It)
		{
			if (It->ActorHasTag(SpawnTag))
			{
				return It->GetActorTransform();
			}
		}

		// 地图没打标记时的坐标兜底：共享矿洞以 (0, 6500) 为中心。
		return FTransform(FRotator::ZeroRotator,
			FVector(-120.f + 240.f * (SafeSlot % 2), 6380.f + 240.f * (SafeSlot / 2), 130.f));
	}

	for (TActorIterator<APlayerStart> It(World); It; ++It)
	{
		if (It->ActorHasTag(SpawnTag))
		{
			return It->GetActorTransform();
		}
	}

	// 没打 M2CampSpawn 标签时退回现存 PlayerStart 的自然顺序。
	int32 Index = 0;
	for (TActorIterator<APlayerStart> It(World); It; ++It, ++Index)
	{
		if (Index == SafeSlot)
		{
			return It->GetActorTransform();
		}
	}

	return FTransform(FRotator::ZeroRotator,
		FVector(-250.f + 500.f * (SafeSlot % 2), -250.f + 500.f * (SafeSlot / 2), 130.f));
}

bool AstudyMultiplayerGameMode::TeleportPlayerToZone(AstudyMultiplayerPlayerState* PS, EStudyPlayerZone Zone) const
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

	const FTransform Destination = FindM2SpawnTransform(Zone, PS->GetSlotIndex());
	const FVector DestinationLocation = Destination.GetLocation();
	const FRotator DestinationRotation = Destination.GetRotation().Rotator();
	Pawn->TeleportTo(DestinationLocation, DestinationRotation, false, true);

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

bool AstudyMultiplayerGameMode::HandleMineActionRequest(APlayerController* Requester, bool bEnterMine)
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

	if (PS->Cash < AstudyGameState::MineRightPrice)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：%s(slot %d) 现金 %d 不足 %d"),
			*PS->GetPlayerName(), Slot, PS->Cash, AstudyGameState::MineRightPrice);
		return false;
	}

	if (GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] MineRequest 拒绝：%s(slot %d) 已到 20:00 收工时间"),
			*PS->GetPlayerName(), Slot);
		return false;
	}

	const float GameMinutesPerRealSecond = 60.f / FMath::Max(AstudyGameState::RealSecondsPerGameHour, 1.f);
	const float StopClock = FMath::Min(
		GS->GetClockMinutes() + AstudyGameState::MineDurationSeconds * GameMinutesPerRealSecond,
		AstudyGameState::DayEndMinutes);

	// 先确认能传送到地图标记，再扣钱/改状态；传送失败不会白扣。
	if (!TeleportPlayerToZone(PS, EStudyPlayerZone::Mine))
	{
		return false;
	}

	PS->BeginMiningSessionOnServer(AstudyGameState::MineRightPrice, AstudyGameState::MineDurationSeconds, StopClock);

	UE_LOG(LogTemp, Log,
		TEXT("[M2World] EnterMine：%s slot=%d 扣 %d -> 现金 %d | 今日第 %d/%d 次 | 总下矿 %d 次 | 倒计时 %.0fs | 收工 %.1f | 仅传送本人"),
		*PS->GetPlayerName(), Slot, AstudyGameState::MineRightPrice, PS->Cash,
		PS->RightsBoughtToday, AstudyGameState::MaxMineRightsPerDay, PS->MyTrips,
		PS->MineTimeLeft, PS->MineStopClockMinutes);
	return true;
}

bool AstudyMultiplayerGameMode::HandleUnloadRequest(APlayerController* Requester)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!GS || !PS || !GS->PlayerArray.Contains(PS) || GS->GetPhase() != EGamePhase::InProgress
		|| !PS->IsAlive() || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Gold] Unload 拒绝：请求者状态无效/不在进行中"));
		return false;
	}

	if (PS->IsInMine())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Gold] Unload 拒绝：%s 在矿洞，必须先回营地"), *PS->GetPlayerName());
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
	PS->GoldGrams += DeliveredGold;

	UE_LOG(LogTemp, Log,
		TEXT("[M2Gold] Unload OK：%s slot=%d 放下 %.2fkg，交回 %.2fg → 库存黄金 %.2fg"),
		*PS->GetPlayerName(), PS->GetSlotIndex(), DeliveredWeight, DeliveredGold, PS->GoldGrams);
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
	if (!GS || !PS || !GS->PlayerArray.Contains(PS) || GS->GetPhase() != EGamePhase::InProgress
		|| !PS->IsAlive() || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Gold] Sell 拒绝：请求者状态无效/不在进行中"));
		return false;
	}

	if (PS->IsInMine())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Gold] Sell 拒绝：%s 在矿洞，必须先回营地"), *PS->GetPlayerName());
		return false;
	}

	if (PS->GoldGrams < 0.05f)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2Gold] Sell 忽略：%s 没有库存黄金"), *PS->GetPlayerName());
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
	const bool bMoved = TeleportPlayerToZone(PS, EStudyPlayerZone::Camp);
	PS->EndMiningSessionOnServer();

	UE_LOG(LogTemp, Log, TEXT("[M2World] ReturnToCamp：%s slot=%d 原因=%s | 剩余%.1fs | 传送=%d | 不退款 rights=%d cash=%d"),
		*PS->GetPlayerName(), Slot, *Reason, Remaining, bMoved ? 1 : 0, PS->RightsBoughtToday, PS->Cash);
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

		if (PS->MineTimeLeft <= 0.f)
		{
			ReturnPlayerToCampOnServer(PS, TEXT("180 秒开采时间到"));
		}
		else if (bDayOver)
		{
			ReturnPlayerToCampOnServer(PS, TEXT("20:00 收工时间到"));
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

	if (GS->GetDayIndex() >= AstudyGameState::TotalDays)
	{
		if (!bFinalDayReadyLogged)
		{
			bFinalDayReadyLogged = true;
			LogServerSnapshot(TEXT("第 12 天全员准备"));
			UE_LOG(LogTemp, Warning, TEXT("[M2] 第 %d 天全员已准备：终局清盘/投票尚未接入，M2 底座不会生成第 13 天"),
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
	bFinalDayReadyLogged = false;

	UE_LOG(LogTemp, Log, TEXT("[M2] 换天：第 %d 天 -> 第 %d 天 %02d:%02d | ReadyCount=%d/%d"),
		FromDay, GS->GetDayIndex(),
		FMath::FloorToInt(GS->GetClockMinutes()) / 60, FMath::FloorToInt(GS->GetClockMinutes()) % 60,
		GS->GetReadyPlayerCount(), MaxStudyPlayers);
	LogServerSnapshot(TEXT("换天后"));
	return true;
}

void AstudyMultiplayerGameMode::SeedSmokeState()
{
	// 只用于 -M2StateSmoke：故意写几项非初始值，验证复制到所有客户端、跨天保留/清零。
	AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
	AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1);
	if (!Slot0 || !Slot1)
	{
		return;
	}

	// slot 0：当天状态（换天后应清零）。
	Slot0->RightsBoughtToday = 1;
	Slot0->RouletteBetsToday = 1;
	Slot0->bBuyerRejectedToday = true;

	// slot 1：跨天资产（换天后应原样保留，并复制到每个客户端）。
	Slot1->Cash = 3456;
	Slot1->GoldGrams = 12.5f;
	Slot1->StashedGoldGrams = 3.25f;
	Slot1->LoanBalance = 1000.f;
	Slot1->FenceFavor = 48;
	Slot1->MyTrips = 2;
	Slot1->RouletteProfit = -125;

	FHandicraftItem Item;
	Item.Category = 2;
	Item.NominalGrams = 10.f;
	Item.RealPurity = 0.5f;
	Item.DeclaredPurity = 0.75f;
	Item.Price = 4321;
	Item.bAppraised = true;
	Item.SalesPitch = TEXT("M2 smoke item");
	Slot1->HandicraftBag.Add(Item);

	UE_LOG(LogTemp, Log, TEXT("[M2Smoke] 已写入测试状态：slot0 当日次数/被拒标记；slot1 现金/金重/暂存/好感/贷款/背包/赛季统计"));
}

void AstudyMultiplayerGameMode::SendSmokeReports(int32 Phase)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;

	int32 Sent = 0;
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get());
		if (PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>())
		{
			PC->ClientM2SmokeReportState(Phase);
			Sent++;
		}
	}

	M2SmokeAckMask[Phase] = 0;
	M2SmokeAckOk[Phase] = true;
	M2SmokeDeadline = Now + 20.0;
	UE_LOG(LogTemp, Log, TEXT("[M2Smoke] 请求 %d 个客户端上报 Phase %d 完整快照"), Sent, Phase);
}

void AstudyMultiplayerGameMode::SendSmokeReadyRequest(AstudyMultiplayerPlayerState* Target, bool bWantsReady)
{
	if (!Target || !GetWorld())
	{
		return;
	}

	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get());
		if (PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>() == Target)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2Smoke] 服务器 -> slot %d 客户端：请求准备=%d（客户端收到后再发 Server RPC）"),
				Target->GetSlotIndex(), bWantsReady ? 1 : 0);
			PC->ClientM2SmokeRequestReady(bWantsReady);
			return;
		}
	}

	UE_LOG(LogTemp, Warning, TEXT("[M2Smoke] 找不到 slot %d 的 PlayerController"), Target->GetSlotIndex());
}

void AstudyMultiplayerGameMode::HandleM2SmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	if (!FParse::Param(FCommandLine::Get(), TEXT("M2StateSmoke")) || !Requester || Phase < 0 || Phase >= 4)
	{
		return;
	}

	const AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!PS)
	{
		return;
	}

	const int32 Slot = PS->GetSlotIndex();
	if (Slot < 0 || Slot >= MaxStudyPlayers)
	{
		return;
	}

	const int32 Bit = 1 << Slot;
	if ((M2SmokeAckMask[Phase] & Bit) == 0)
	{
		M2SmokeAckMask[Phase] |= Bit;
		M2SmokeAckOk[Phase] = M2SmokeAckOk[Phase] && bSnapshotOk;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2Smoke] ACK Phase=%d slot=%d snapshotOk=%d mask=0x%X allOk=%d"),
		Phase, Slot, bSnapshotOk ? 1 : 0, M2SmokeAckMask[Phase], M2SmokeAckOk[Phase] ? 1 : 0);
#endif
}

void AstudyMultiplayerGameMode::TickM2StateSmoke(float Now)
{
#if !UE_BUILD_SHIPPING
	if (!bM2SmokeStarted)
	{
		bM2SmokeStarted = true;
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::WaitPlayers);
		UE_LOG(LogTemp, Log, TEXT("[M2Smoke] 启用：等待 4 名真人连接并分配座位"));
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS)
	{
		return;
	}

	auto FailSmoke = [this, Now](const FString& Reason)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2Smoke] FAIL：%s（step=%d t=%.2f）"), *Reason, M2SmokeStep, Now);
		LogServerSnapshot(TEXT("失败时"));
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::Failed);
		M2SmokeDeadline = 0.0;
	};

	if (M2SmokeStep >= static_cast<int32>(EM2SmokeStep::WaitInitialAcks)
		&& M2SmokeStep <= static_cast<int32>(EM2SmokeStep::WaitReportsAfterAdvance)
		&& Now > M2SmokeDeadline)
	{
		FailSmoke(TEXT("等待客户端/状态条件超时"));
		return;
	}

	switch (static_cast<EM2SmokeStep>(M2SmokeStep))
	{
	case EM2SmokeStep::WaitPlayers:
	{
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxStudyPlayers)
		{
			M2SmokeNextActionTime = 0.0;
			return;
		}

		if (M2SmokeNextActionTime <= 0.0)
		{
			M2SmokeNextActionTime = Now + 2.0;
			UE_LOG(LogTemp, Log, TEXT("[M2Smoke] 四名玩家已到齐且座位 0-3 唯一，2 秒后开始初始快照"));
			return;
		}

		if (Now < M2SmokeNextActionTime)
		{
			return;
		}

		LogServerSnapshot(TEXT("初始"));
		SendSmokeReports(0);
		M2SmokeNextActionTime = 0.0;
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::WaitInitialAcks);
		break;
	}
	case EM2SmokeStep::WaitInitialAcks:
	{
		if (!AllSmokeAcksReceived(0))
		{
			return;
		}

		if (!M2SmokeAckOk[0])
		{
			FailSmoke(TEXT("至少一个客户端的初始状态快照不符合预期"));
			return;
		}

		UE_LOG(LogTemp, Log, TEXT("[M2Smoke] Phase 0 OK：4 个客户端都看到了初始共享状态与四人的独立初始状态"));
		SeedSmokeState();
		LogServerSnapshot(TEXT("写入测试状态后"));
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::SeedDelay);
		M2SmokeNextActionTime = Now + 0.75;
		break;
	}
	case EM2SmokeStep::SeedDelay:
	{
		if (Now < M2SmokeNextActionTime)
		{
			return;
		}

		AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
		if (!Slot0)
		{
			FailSmoke(TEXT("找不到 slot 0"));
			return;
		}

		SendSmokeReadyRequest(Slot0, true);
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::WaitOneReady);
		M2SmokeSatisfiedAt = -1.0;
		M2SmokeNextActionTime = 0.0;
		M2SmokeDeadline = Now + 15.0;
		break;
	}
	case EM2SmokeStep::WaitOneReady:
	{
		const AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
		if (!Slot0 || !Slot0->IsReady() || GS->GetReadyPlayerCount() != 1)
		{
			return;
		}

		if (M2SmokeSatisfiedAt < 0.0)
		{
			M2SmokeSatisfiedAt = Now + 1.0;
			LogServerSnapshot(TEXT("仅 slot0 准备"));
			return;
		}

		if (Now < M2SmokeSatisfiedAt)
		{
			return;
		}

		M2SmokeSatisfiedAt = -1.0;
		SendSmokeReports(1);
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::WaitReportsAfterOneReady);
		break;
	}
	case EM2SmokeStep::WaitReportsAfterOneReady:
	{
		if (!AllSmokeAcksReceived(1))
		{
			return;
		}

		if (!M2SmokeAckOk[1])
		{
			FailSmoke(TEXT("至少一个客户端没看到“仅 slot0 准备 + 测试状态复制”"));
			return;
		}

		UE_LOG(LogTemp, Log, TEXT("[M2Smoke] Phase 1 OK：4 个客户端都看到了 ReadyCount=1、仅 slot0 准备，以及每人不同的测试状态"));
		AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
		if (!Slot0)
		{
			FailSmoke(TEXT("找不到 slot 0"));
			return;
		}

		SendSmokeReadyRequest(Slot0, false);
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::WaitZeroReady);
		M2SmokeSatisfiedAt = -1.0;
		M2SmokeDeadline = Now + 15.0;
		break;
	}
	case EM2SmokeStep::WaitZeroReady:
	{
		const AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
		if (!Slot0 || Slot0->IsReady() || GS->GetReadyPlayerCount() != 0)
		{
			return;
		}

		if (M2SmokeSatisfiedAt < 0.0)
		{
			M2SmokeSatisfiedAt = Now + 1.0;
			LogServerSnapshot(TEXT("slot0 取消准备"));
			return;
		}

		if (Now < M2SmokeSatisfiedAt)
		{
			return;
		}

		M2SmokeSatisfiedAt = -1.0;
		SendSmokeReports(2);
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::WaitReportsAfterUnready);
		break;
	}
	case EM2SmokeStep::WaitReportsAfterUnready:
	{
		if (!AllSmokeAcksReceived(2))
		{
			return;
		}

		if (!M2SmokeAckOk[2])
		{
			FailSmoke(TEXT("至少一个客户端没看到“取消准备后 ReadyCount=0”"));
			return;
		}

		UE_LOG(LogTemp, Log, TEXT("[M2Smoke] Phase 2 OK：4 个客户端都看到了 ReadyCount=0、全员未准备"));
		for (int32 Slot = 0; Slot < MaxStudyPlayers; ++Slot)
		{
			if (AstudyMultiplayerPlayerState* PS = FindPlayerStateBySlot(Slot))
			{
				SendSmokeReadyRequest(PS, true);
			}
		}

		M2SmokeStep = static_cast<int32>(EM2SmokeStep::WaitAllReadyAdvance);
		M2SmokeSatisfiedAt = -1.0;
		M2SmokeDeadline = Now + 20.0;
		break;
	}
	case EM2SmokeStep::WaitAllReadyAdvance:
	{
		if (GS->GetDayIndex() != 2 || GS->GetReadyPlayerCount() != 0 || GS->GetPhase() != EGamePhase::InProgress)
		{
			return;
		}

		if (M2SmokeSatisfiedAt < 0.0)
		{
			M2SmokeSatisfiedAt = Now + 1.25;
			LogServerSnapshot(TEXT("四人准备后已换天"));
			return;
		}

		if (Now < M2SmokeSatisfiedAt)
		{
			return;
		}

		M2SmokeSatisfiedAt = -1.0;
		SendSmokeReports(3);
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::WaitReportsAfterAdvance);
		break;
	}
	case EM2SmokeStep::WaitReportsAfterAdvance:
	{
		if (!AllSmokeAcksReceived(3))
		{
			return;
		}

		if (!M2SmokeAckOk[3])
		{
			FailSmoke(TEXT("至少一个客户端没看到换天后的预期状态（第2天08:00、全员未准备、当日标记清零、跨天资产保留）"));
			return;
		}

		UE_LOG(LogTemp, Log, TEXT("[M2Smoke] Phase 3 OK：4 个客户端都看到了第 2 天 08:00、ReadyCount=0、当日状态清零、跨天资产保留"));
		UE_LOG(LogTemp, Log, TEXT("[M2Smoke] PASS：初始复制 / 单人准备 / 取消准备 / 四人准备换天 全部验证通过"));
		LogServerSnapshot(TEXT("最终"));
		M2SmokeStep = static_cast<int32>(EM2SmokeStep::Done);
		M2SmokeDeadline = 0.0;
		break;
	}
	case EM2SmokeStep::Done:
	case EM2SmokeStep::Failed:
	default:
		break;
	}
#endif
}

void AstudyMultiplayerGameMode::SendM2WorldReports(int32 Phase)
{
	if (!GetWorld())
	{
		return;
	}

	const double Now = GetWorld()->GetTimeSeconds();
	M2WorldSmokeAckMask[Phase] = 0;
	M2WorldSmokeAckOk[Phase] = true;

	int32 Sent = 0;
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get());
		if (PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>())
		{
			PC->ClientM2WorldSmokeReport(Phase);
			Sent++;
		}
	}

	M2WorldSmokeDeadline = Now + 20.0;
	UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] 请求 %d 个客户端上报 Phase %d 共享世界快照"), Sent, Phase);
}

void AstudyMultiplayerGameMode::SendM2WorldMineAction(AstudyMultiplayerPlayerState* Target, bool bEnterMine)
{
	if (!Target || !GetWorld())
	{
		return;
	}

	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get());
		if (PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>() == Target)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] 服务器 -> slot %d 客户端：请求下矿/回营地=%d（客户端收到后再发 Server RPC）"),
				Target->GetSlotIndex(), bEnterMine ? 1 : 0);
			PC->ClientM2WorldSmokeMineAction(bEnterMine);
			return;
		}
	}

	UE_LOG(LogTemp, Warning, TEXT("[M2WorldSmoke] 找不到 slot %d 的 PlayerController"), Target->GetSlotIndex());
}

void AstudyMultiplayerGameMode::HandleM2WorldSmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	if (!FParse::Param(FCommandLine::Get(), TEXT("M2WorldSmoke")) || !Requester || Phase < 0 || Phase >= 5)
	{
		return;
	}

	const AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!PS)
	{
		return;
	}

	const int32 Seat = PS->GetSlotIndex();
	if (Seat < 0 || Seat >= MaxStudyPlayers)
	{
		return;
	}

	const int32 Bit = 1 << Seat;
	if ((M2WorldSmokeAckMask[Phase] & Bit) == 0)
	{
		M2WorldSmokeAckMask[Phase] |= Bit;
		M2WorldSmokeAckOk[Phase] = M2WorldSmokeAckOk[Phase] && bSnapshotOk;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] ACK Phase=%d slot=%d snapshotOk=%d mask=0x%X allOk=%d"),
		Phase, Seat, bSnapshotOk ? 1 : 0, M2WorldSmokeAckMask[Phase], M2WorldSmokeAckOk[Phase] ? 1 : 0);
#endif
}

void AstudyMultiplayerGameMode::TickM2WorldSmoke(double Now)
{
#if !UE_BUILD_SHIPPING
	if (!bM2WorldSmokeStarted)
	{
		bM2WorldSmokeStarted = true;
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitPlayers);
		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] 启用：等待 4 名真人连接，验证同一世界内的独立下矿/回营地/换天"));
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS)
	{
		return;
	}

	auto FailWorldSmoke = [this, Now](const FString& Reason)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2WorldSmoke] FAIL：%s（step=%d t=%.2f）"), *Reason, M2WorldSmokeStep, Now);
		LogServerSnapshot(TEXT("共享世界冒烟失败时"));
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::Failed);
		M2WorldSmokeDeadline = 0.0;
	};

	if (M2WorldSmokeStep >= static_cast<int32>(EM2WorldSmokeStep::WaitInitialAcks)
		&& M2WorldSmokeStep <= static_cast<int32>(EM2WorldSmokeStep::WaitReportsAfterAdvance)
		&& Now > M2WorldSmokeDeadline)
	{
		FailWorldSmoke(TEXT("等待客户端/状态条件超时"));
		return;
	}

	switch (static_cast<EM2WorldSmokeStep>(M2WorldSmokeStep))
	{
	case EM2WorldSmokeStep::WaitPlayers:
	{
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxStudyPlayers)
		{
			M2WorldSmokeNextActionTime = 0.0;
			return;
		}
		if (M2WorldSmokeNextActionTime <= 0.0)
		{
			M2WorldSmokeNextActionTime = Now + 2.0;
			UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] 四名玩家到齐，2 秒后检查同一地图内的初始站位"));
			return;
		}
		if (Now < M2WorldSmokeNextActionTime)
		{
			return;
		}

		LogServerSnapshot(TEXT("共享世界初始"));
		SendM2WorldReports(0);
		M2WorldSmokeNextActionTime = 0.0;
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitInitialAcks);
		break;
	}
	case EM2WorldSmokeStep::WaitInitialAcks:
	{
		if (!AllWorldSmokeAcksReceived(0))
		{
			return;
		}
		if (!M2WorldSmokeAckOk[0])
		{
			FailWorldSmoke(TEXT("至少一个客户端的初始共享世界快照不符合预期"));
			return;
		}

		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] Phase 0 OK：4 个客户端都在 SharedWorld，四人均在营地，初始现金/次数正确"));
		if (AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0))
		{
			SendM2WorldMineAction(Slot0, true);
		}
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitSlot0Enter);
		M2WorldSmokeDeadline = Now + 20.0;
		M2WorldSmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2WorldSmokeStep::WaitSlot0Enter:
	{
		const AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
		const AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1);
		if (!Slot0 || !Slot1 || !Slot0->IsInMine() || Slot0->Cash != 0
			|| Slot0->RightsBoughtToday != 1 || Slot0->MyTrips != 1 || Slot1->IsInMine())
		{
			return;
		}
		if (M2WorldSmokeSatisfiedAt < 0.0)
		{
			M2WorldSmokeSatisfiedAt = Now + 1.0;
			LogServerSnapshot(TEXT("slot0 已下矿，其余人仍在营地"));
			return;
		}
		if (Now < M2WorldSmokeSatisfiedAt)
		{
			return;
		}

		M2WorldSmokeSatisfiedAt = -1.0;
		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] slot0 已进入矿洞并扣 4000/次数+1；其他三人仍在营地"));
		SendM2WorldReports(1);
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitReportsAfterSlot0);
		break;
	}
	case EM2WorldSmokeStep::WaitReportsAfterSlot0:
	{
		if (!AllWorldSmokeAcksReceived(1))
		{
			return;
		}
		if (!M2WorldSmokeAckOk[1])
		{
			FailWorldSmoke(TEXT("至少一个客户端没看到“仅 slot0 在矿洞/扣费正确/其他人仍在营地”"));
			return;
		}

		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] Phase 1 OK：全端看到仅 slot0 被单独传送到矿洞，其他三人位置/状态不变"));
		if (AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1))
		{
			SendM2WorldMineAction(Slot1, true);
		}
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitSlot1Enter);
		M2WorldSmokeDeadline = Now + 20.0;
		break;
	}
	case EM2WorldSmokeStep::WaitSlot1Enter:
	{
		AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
		AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1);
		if (!Slot0 || !Slot1 || !Slot0->IsInMine() || !Slot1->IsInMine()
			|| Slot1->Cash != 0 || Slot1->RightsBoughtToday != 1 || Slot1->MyTrips != 1)
		{
			return;
		}

		// 测试加速：让 slot0 的倒计时只剩 1.5 秒，验证 TickMiningSessions 到点只把他一个人送回营地。
		Slot0->MineTimeLeft = 1.5f;
		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] slot0 与 slot1 同时在矿洞；仅测试用：把 slot0 的 MineTimeLeft 压到 1.5 秒"));
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitSlot0TimerExpire);
		M2WorldSmokeDeadline = Now + 15.0;
		M2WorldSmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2WorldSmokeStep::WaitSlot0TimerExpire:
	{
		const AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
		const AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1);
		if (!Slot0 || !Slot1 || Slot0->IsInMine() || Slot1->IsInMine() == false)
		{
			return;
		}

		if (M2WorldSmokeSatisfiedAt < 0.0)
		{
			M2WorldSmokeSatisfiedAt = Now + 1.0;
			LogServerSnapshot(TEXT("slot0 倒计时到点自动回营地，slot1 仍在矿洞"));
			return;
		}
		if (Now < M2WorldSmokeSatisfiedAt)
		{
			return;
		}

		M2WorldSmokeSatisfiedAt = -1.0;
		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] 独立计时 OK：slot0 自动回营地，slot1 仍留在矿洞且倒计时未被重置"));
		SendM2WorldReports(2);
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitReportsAfterTimeout);
		break;
	}
	case EM2WorldSmokeStep::WaitReportsAfterTimeout:
	{
		if (!AllWorldSmokeAcksReceived(2))
		{
			return;
		}
		if (!M2WorldSmokeAckOk[2])
		{
			FailWorldSmoke(TEXT("至少一个客户端没看到“slot0 超时回营地、slot1 仍在矿洞”"));
			return;
		}

		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] Phase 2 OK：全端看到 slot0 单独超时回营地，slot1 仍在矿洞"));
		if (AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1))
		{
			SendM2WorldMineAction(Slot1, false);
		}
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitSlot1Leave);
		M2WorldSmokeDeadline = Now + 20.0;
		M2WorldSmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2WorldSmokeStep::WaitSlot1Leave:
	{
		const AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1);
		const AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
		if (!Slot1 || !Slot0 || Slot1->IsInMine() || Slot0->IsInMine()
			|| Slot1->Cash != 0 || Slot1->RightsBoughtToday != 1 || Slot1->MyTrips != 1)
		{
			return;
		}
		if (M2WorldSmokeSatisfiedAt < 0.0)
		{
			M2WorldSmokeSatisfiedAt = Now + 1.0;
			LogServerSnapshot(TEXT("slot1 主动提前回营地"));
			return;
		}
		if (Now < M2WorldSmokeSatisfiedAt)
		{
			return;
		}

		M2WorldSmokeSatisfiedAt = -1.0;
		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] slot1 主动提前回营地，不退款/次数保留"));
		SendM2WorldReports(3);
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitReportsAfterLeave);
		break;
	}
	case EM2WorldSmokeStep::WaitReportsAfterLeave:
	{
		if (!AllWorldSmokeAcksReceived(3))
		{
			return;
		}
		if (!M2WorldSmokeAckOk[3])
		{
			FailWorldSmoke(TEXT("至少一个客户端没看到“slot1 主动回营地、状态正确”"));
			return;
		}

		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] Phase 3 OK：全端看到 slot1 主动回营地，现金/次数保持"));
		if (AstudyMultiplayerPlayerState* Slot2 = FindPlayerStateBySlot(2))
		{
			SendM2WorldMineAction(Slot2, true);
		}
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitSlot2Enter);
		M2WorldSmokeDeadline = Now + 20.0;
		M2WorldSmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2WorldSmokeStep::WaitSlot2Enter:
	{
		const AstudyMultiplayerPlayerState* Slot2 = FindPlayerStateBySlot(2);
		if (!Slot2 || !Slot2->IsInMine() || Slot2->Cash != 0
			|| Slot2->RightsBoughtToday != 1 || Slot2->MyTrips != 1)
		{
			return;
		}

		if (M2WorldSmokeSatisfiedAt < 0.0)
		{
			M2WorldSmokeSatisfiedAt = Now + 0.8;
			LogServerSnapshot(TEXT("slot2 已下矿，即将四人全部准备换天"));
			return;
		}
		if (Now < M2WorldSmokeSatisfiedAt)
		{
			return;
		}

		M2WorldSmokeSatisfiedAt = -1.0;
		int32 SentReady = 0;
		for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get());
			if (PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>())
			{
				PC->ClientM2SmokeRequestReady(true);
				SentReady++;
			}
		}
		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] slot2 仍在矿洞；让 %d 个客户端请求准备，验证换天主控把在矿洞的人送回营地"), SentReady);
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitAllReadyAdvance);
		M2WorldSmokeDeadline = Now + 30.0;
		break;
	}
	case EM2WorldSmokeStep::WaitAllReadyAdvance:
	{
		const AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
		const AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1);
		const AstudyMultiplayerPlayerState* Slot2 = FindPlayerStateBySlot(2);
		const AstudyMultiplayerPlayerState* Slot3 = FindPlayerStateBySlot(3);
		if (!Slot0 || !Slot1 || !Slot2 || !Slot3
			|| GS->GetDayIndex() != 2 || GS->GetReadyPlayerCount() != 0
			|| Slot0->IsInMine() || Slot1->IsInMine() || Slot2->IsInMine() || Slot3->IsInMine()
			|| Slot0->MyTrips != 1 || Slot1->MyTrips != 1 || Slot2->MyTrips != 1 || Slot3->MyTrips != 0
			|| Slot0->RightsBoughtToday != 0 || Slot1->RightsBoughtToday != 0 || Slot2->RightsBoughtToday != 0 || Slot3->RightsBoughtToday != 0)
		{
			return;
		}

		if (M2WorldSmokeSatisfiedAt < 0.0)
		{
			M2WorldSmokeSatisfiedAt = Now + 1.25;
			LogServerSnapshot(TEXT("四人全准备换天：在矿洞的 slot2 已被送回营地"));
			return;
		}
		if (Now < M2WorldSmokeSatisfiedAt)
		{
			return;
		}

		M2WorldSmokeSatisfiedAt = -1.0;
		SendM2WorldReports(4);
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::WaitReportsAfterAdvance);
		break;
	}
	case EM2WorldSmokeStep::WaitReportsAfterAdvance:
	{
		if (!AllWorldSmokeAcksReceived(4))
		{
			return;
		}
		if (!M2WorldSmokeAckOk[4])
		{
			FailWorldSmoke(TEXT("至少一个客户端没看到“换天后全员回营地、次数清零、下矿总额保留、现金正确”"));
			return;
		}

		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] Phase 4 OK：全端看到第 2 天 08:00、全员营地、准备和当日次数清零、跨天现金/下矿统计保留"));
		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] PASS：同一张 SharedWorld 内，独立下矿/扣费、独立倒计时、提前回营地、全员换天清场全部通过"));
		LogServerSnapshot(TEXT("共享世界最终"));
		M2WorldSmokeStep = static_cast<int32>(EM2WorldSmokeStep::Done);
		M2WorldSmokeDeadline = 0.0;
		break;
	}
	case EM2WorldSmokeStep::Done:
	case EM2WorldSmokeStep::Failed:
	default:
		break;
	}
#endif
}

int32 AstudyMultiplayerGameMode::CountDigHoles() const
{
	int32 Total = 0;
	for (TActorIterator<ADigVolume> It(GetWorld()); It; ++It)
	{
		Total += It->DigHoles.Num();
	}
	return Total;
}

int32 AstudyMultiplayerGameMode::CountDrops() const
{
	int32 Count = 0;
	for (TActorIterator<ADropItem> It(GetWorld()); It; ++It)
	{
		Count++;
	}
	return Count;
}

ADropItem* AstudyMultiplayerGameMode::FindAnyDrop() const
{
	for (TActorIterator<ADropItem> It(GetWorld()); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

void AstudyMultiplayerGameMode::SendM2DigSmokeReports(int32 Phase, int32 ExpectedHoles, int32 ExpectedDrops, float ExpectedWeight, float ExpectedGold)
{
	if (!GetWorld())
	{
		return;
	}
	M2DigSmokeAckMask[Phase] = 0;
	M2DigSmokeAckOk[Phase] = true;
	int32 Sent = 0;
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		if (AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get()))
		{
			if (PC->GetPlayerState<AstudyMultiplayerPlayerState>())
			{
				PC->ClientM2DigSmokeReport(Phase, ExpectedHoles, ExpectedDrops, ExpectedWeight, ExpectedGold);
				Sent++;
			}
		}
	}
	M2DigSmokeDeadline = GetWorld()->GetTimeSeconds() + 25.0;
	UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 请求 %d 个客户端校验 Phase %d：holes=%d drops=%d weight=%.3f gold=%.3f"),
		Sent, Phase, ExpectedHoles, ExpectedDrops, ExpectedWeight, ExpectedGold);
}

void AstudyMultiplayerGameMode::SendM2DigSmokeDig(AstudyMultiplayerPlayerState* Target, const FVector& AimPoint)
{
	if (!Target || !GetWorld())
	{
		return;
	}
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		if (AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get()); PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>() == Target)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 服务器 -> slot %d 客户端：请求对 %s 挖一下"), Target->GetSlotIndex(), *AimPoint.ToCompactString());
			PC->ClientM2DigSmokeDig(AimPoint);
			return;
		}
	}
}

void AstudyMultiplayerGameMode::SendM2DigSmokePickup(AstudyMultiplayerPlayerState* Target, ADropItem* Drop)
{
	if (!Target || !Drop || !GetWorld())
	{
		return;
	}
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		if (AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get()); PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>() == Target)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 服务器 -> slot %d 客户端：请求捡起 %s（%.2fkg %.2fg）"),
				Target->GetSlotIndex(), *Drop->GetName(), Drop->WeightKg, Drop->GoldGrams);
			PC->ClientM2DigSmokePickup(Drop);
			return;
		}
	}
}

void AstudyMultiplayerGameMode::SendM2DigSmokeService(AstudyMultiplayerPlayerState* Target, bool bSellAllGold)
{
	if (!Target || !GetWorld())
	{
		return;
	}
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		if (AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get()); PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>() == Target)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 服务器 -> slot %d 客户端：请求 %s（客户端再发真实 Server RPC）"),
				Target->GetSlotIndex(), bSellAllGold ? TEXT("卖金") : TEXT("卸货"));
			if (bSellAllGold)
			{
				PC->ClientM2DigSmokeSellAllGold();
			}
			else
			{
				PC->ClientM2DigSmokeUnload();
			}
			return;
		}
	}
}

void AstudyMultiplayerGameMode::HandleM2DigSmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	if (!FParse::Param(FCommandLine::Get(), TEXT("M2DigSmoke")) || !Requester || Phase < 0 || Phase >= 3)
	{
		return;
	}
	const AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!PS)
	{
		return;
	}
	const int32 Seat = PS->GetSlotIndex();
	if (Seat < 0 || Seat >= MaxStudyPlayers)
	{
		return;
	}
	const int32 Bit = 1 << Seat;
	if ((M2DigSmokeAckMask[Phase] & Bit) == 0)
	{
		M2DigSmokeAckMask[Phase] |= Bit;
		M2DigSmokeAckOk[Phase] = M2DigSmokeAckOk[Phase] && bSnapshotOk;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] ACK Phase=%d slot=%d snapshotOk=%d mask=0x%X allOk=%d"),
		Phase, Seat, bSnapshotOk ? 1 : 0, M2DigSmokeAckMask[Phase], M2DigSmokeAckOk[Phase] ? 1 : 0);
#endif
}

void AstudyMultiplayerGameMode::TickM2DigSmoke(double Now)
{
#if !UE_BUILD_SHIPPING
	if (!bM2DigSmokeStarted)
	{
		bM2DigSmokeStarted = true;
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitPlayers);
		UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 启用：4 个客户端验证服务器权威挖矿 / 洞数组复制 / 掉落复制 / 拾取"));
	}
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS)
	{
		return;
	}
	auto FailDigSmoke = [this, Now](const FString& Reason)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2DigSmoke] FAIL：%s（step=%d t=%.2f）"), *Reason, M2DigSmokeStep, Now);
		UE_LOG(LogTemp, Error, TEXT("[M2DigSmoke] 失败时服务器统计：holes=%d drops=%d"), CountDigHoles(), CountDrops());
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::Failed);
		M2DigSmokeDeadline = 0.0;
	};
	if (M2DigSmokeStep >= static_cast<int32>(EM2DigSmokeStep::WaitMineEntries)
		&& M2DigSmokeStep <= static_cast<int32>(EM2DigSmokeStep::WaitSell)
		&& Now > M2DigSmokeDeadline)
	{
		FailDigSmoke(TEXT("等待下矿/挖掘/复制/拾取条件超时"));
		return;
	}

	switch (static_cast<EM2DigSmokeStep>(M2DigSmokeStep))
	{
	case EM2DigSmokeStep::WaitPlayers:
	{
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxStudyPlayers)
		{
			M2DigSmokeNextActionTime = 0.0;
			return;
		}
		if (M2DigSmokeNextActionTime <= 0.0)
		{
			M2DigSmokeNextActionTime = Now + 2.0;
			return;
		}
		if (Now < M2DigSmokeNextActionTime)
		{
			return;
		}
		LogServerSnapshot(TEXT("挖矿冒烟开始前"));
		SendM2WorldMineAction(FindPlayerStateBySlot(0), true);
		SendM2WorldMineAction(FindPlayerStateBySlot(1), true);
		M2DigSmokeNextActionTime = 0.0;
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitMineEntries);
		M2DigSmokeDeadline = Now + 30.0;
		M2DigSmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2DigSmokeStep::WaitMineEntries:
	{
		const AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		const AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
		if (!S0 || !S1 || !S0->IsInMine() || !S1->IsInMine())
		{
			return;
		}
		if (M2DigSmokeSatisfiedAt < 0.0)
		{
			M2DigSmokeSatisfiedAt = Now + 1.5;
			return;
		}
		if (Now < M2DigSmokeSatisfiedAt)
		{
			return;
		}
		M2DigSmokeSatisfiedAt = -1.0;
		UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] slot0/slot1 已下矿；服务器初始 holes=%d drops=%d"), CountDigHoles(), CountDrops());
		SendM2DigSmokeReports(0, 0, 0, 0.f, 0.f);
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitReportsAfterSetup);
		break;
	}
	case EM2DigSmokeStep::WaitReportsAfterSetup:
	{
		if (!(M2DigSmokeAckMask[0] == 0xF))
		{
			return;
		}
		if (!M2DigSmokeAckOk[0])
		{
			FailDigSmoke(TEXT("至少一个客户端没看到初始的 0 洞 / 0 掉落 / 0 背负"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] Phase 0 OK：4 个客户端都看到了 82 个已复制矿块、0 洞、0 掉落、无背负"));

		// 仅测试用：把矿石掉率临时设为 100%，让同一轮冒烟稳定产出一块含金矿石，
		// 以便后面的“卸货→卖金”一定有正的金重可验证。正常游戏不改 OreChance。
		for (TActorIterator<ADigVolume> It(GetWorld()); It; ++It)
		{
			It->OreChance = 1.0f;
		}

		// 负例：slot2 在营地发挖矿请求，服务器应因“不在矿洞”拒绝。
		SendM2DigSmokeDig(FindPlayerStateBySlot(2), FVector(-450.f, 0.f, 130.f));

		// 同帧连发两次同方向请求，验证服务器冷却只接受第一下。
		const FVector AimPoint(-450.f, 6380.f, 150.f);
		SendM2DigSmokeDig(FindPlayerStateBySlot(0), AimPoint);
		SendM2DigSmokeDig(FindPlayerStateBySlot(0), AimPoint);
		M2DigSmokeAttempts = 0;
		M2DigSmokeNextActionTime = Now + 1.0;
		M2DigSmokeSatisfiedAt = -1.0;
		M2DigSmokeDeadline = Now + 30.0;
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitDig);
		break;
	}
	case EM2DigSmokeStep::WaitDig:
	{
		const int32 Holes = CountDigHoles();
		const int32 Drops = CountDrops();
		if (Holes > 0 && Drops > 0)
		{
			if (M2DigSmokeSatisfiedAt < 0.0)
			{
				M2DigSmokeSatisfiedAt = Now + 0.8;
				UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 服务器已产生洞与掉落：holes=%d drops=%d；等待复制"), Holes, Drops);
				return;
			}
			if (Now < M2DigSmokeSatisfiedAt)
			{
				return;
			}
			M2DigSmokeSatisfiedAt = -1.0;
			SendM2DigSmokeReports(1, Holes, Drops, 0.f, 0.f);
			M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitReportsAfterDig);
			break;
		}
		if (Now >= M2DigSmokeNextActionTime)
		{
			if (M2DigSmokeAttempts >= 4)
			{
				FailDigSmoke(TEXT("多次有效挖矿请求后仍没有产生洞或掉落"));
				return;
			}
			M2DigSmokeAttempts++;
			M2DigSmokeNextActionTime = Now + 0.8;
			UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 服务器 holes=%d drops=%d，再次请求挖矿（第 %d 次重试）"), Holes, Drops, M2DigSmokeAttempts);
			SendM2DigSmokeDig(FindPlayerStateBySlot(0), FVector(-450.f, 6380.f, 150.f));
		}
		break;
	}
	case EM2DigSmokeStep::WaitReportsAfterDig:
	{
		if (M2DigSmokeAckMask[1] != 0xF)
		{
			return;
		}
		if (!M2DigSmokeAckOk[1])
		{
			FailDigSmoke(TEXT("至少一个客户端看到的 DigHoles 总数/掉落数量与服务器不一致"));
			return;
		}
		ADropItem* Drop = FindAnyDrop();
		if (!Drop)
		{
			FailDigSmoke(TEXT("客户端报告通过但服务器找不到任何 DropItem"));
			return;
		}
		M2DigSmokePendingWeight = Drop->WeightKg;
		M2DigSmokePendingGold = Drop->GoldGrams;
		M2DigSmokeDropsBeforePickup = CountDrops();
		UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] Phase 1 OK：4 个客户端洞/掉落数与服务器一致；准备拾取 %s"), *Drop->GetName());
		SendM2DigSmokePickup(FindPlayerStateBySlot(0), Drop);
		M2DigSmokeSatisfiedAt = -1.0;
		M2DigSmokeDeadline = Now + 25.0;
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitPickup);
		break;
	}
	case EM2DigSmokeStep::WaitPickup:
	{
		const AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		if (!S0)
		{
			return;
		}
		const bool bPicked = FMath::IsNearlyEqual(S0->CarriedWeightKg, M2DigSmokePendingWeight, 0.003f)
			&& FMath::IsNearlyEqual(S0->CarriedGoldGrams, M2DigSmokePendingGold, 0.03f)
			&& CountDrops() == M2DigSmokeDropsBeforePickup - 1;
		if (!bPicked)
		{
			return;
		}
		if (M2DigSmokeSatisfiedAt < 0.0)
		{
			// PlayerState 的同步频率比角色 Actor 低；给足时间让 Carried* 复制到 4 个客户端再校验。
			M2DigSmokeSatisfiedAt = Now + 1.8;
			UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 服务器拾取成功：背负 %.3fkg 含金 %.3fg；drops=%d"), S0->CarriedWeightKg, S0->CarriedGoldGrams, CountDrops());
			return;
		}
		if (Now < M2DigSmokeSatisfiedAt)
		{
			return;
		}
		SendM2DigSmokeReports(2, CountDigHoles(), CountDrops(), S0->CarriedWeightKg, S0->CarriedGoldGrams);
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitReportsAfterPickup);
		break;
	}
	case EM2DigSmokeStep::WaitReportsAfterPickup:
	{
		if (M2DigSmokeAckMask[2] != 0xF)
		{
			return;
		}
		if (!M2DigSmokeAckOk[2])
		{
			FailDigSmoke(TEXT("至少一个客户端没看到拾取后的掉落减少 / 背负重量含金与服务器一致"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] Phase 2 OK：全端看到掉落物已移除、slot0 背负重量/含金一致"));
		// 回营地 → 客户端请求卸货 → 客户端请求卖金，把“挖矿→拾取→卸货→变现”整条链在 M2 里跑通。
		SendM2WorldMineAction(FindPlayerStateBySlot(0), false);
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitBackAtCamp);
		M2DigSmokeDeadline = Now + 20.0;
		M2DigSmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2DigSmokeStep::WaitBackAtCamp:
	{
		const AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		if (!S0 || S0->IsInMine())
		{
			return;
		}
		if (M2DigSmokeSatisfiedAt < 0.0)
		{
			M2DigSmokeSatisfiedAt = Now + 0.8;
			UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] slot0 已回营地：背负 %.1fkg %.2fg，准备请求卸货"), S0->CarriedWeightKg, S0->CarriedGoldGrams);
			return;
		}
		if (Now < M2DigSmokeSatisfiedAt)
		{
			return;
		}
		M2DigSmokeSatisfiedAt = -1.0;
		SendM2DigSmokeService(FindPlayerStateBySlot(0), false);
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitUnload);
		M2DigSmokeDeadline = Now + 20.0;
		break;
	}
	case EM2DigSmokeStep::WaitUnload:
	{
		const AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		if (!S0 || S0->CarriedWeightKg > 0.001f || S0->CarriedGoldGrams > 0.001f
			|| !FMath::IsNearlyEqual(S0->GoldGrams, M2DigSmokePendingGold, 0.03f))
		{
			return;
		}
		if (M2DigSmokeSatisfiedAt < 0.0)
		{
			M2DigSmokeSatisfiedAt = Now + 0.8;
			UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 卸货成功：背包清空，库存黄金 %.2fg；等待复制"), S0->GoldGrams);
			return;
		}
		if (Now < M2DigSmokeSatisfiedAt)
		{
			return;
		}
		M2DigSmokeSatisfiedAt = -1.0;
		M2DigSmokeCashBeforeSell = S0->Cash;
		M2DigSmokeFavorBeforeSell = S0->FenceFavor;
		M2DigSmokeMultiplierBeforeSell = GS->BlackMarketMultiplier;
		UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] Phase 3 OK（服务器态）：卸货入库存；现金 %d，好感 %d，库存 %.2fg，准备请求卖金"),
			S0->Cash, S0->FenceFavor, S0->GoldGrams);
		SendM2DigSmokeService(FindPlayerStateBySlot(0), true);
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::WaitSell);
		M2DigSmokeDeadline = Now + 20.0;
		break;
	}
	case EM2DigSmokeStep::WaitSell:
	{
		const AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		if (!S0 || S0->GoldGrams > 0.001f || S0->Cash <= M2DigSmokeCashBeforeSell)
		{
			return;
		}
		if (M2DigSmokeSatisfiedAt < 0.0)
		{
			M2DigSmokeSatisfiedAt = Now + 0.4;
			UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] 卖金成功：库存清 0，现金 %d -> %d (+%d)，好感 %d -> %d，砸价乘数 %.4f -> %.4f"),
				M2DigSmokeCashBeforeSell, S0->Cash, S0->Cash - M2DigSmokeCashBeforeSell,
				M2DigSmokeFavorBeforeSell, S0->FenceFavor, M2DigSmokeMultiplierBeforeSell, GS->BlackMarketMultiplier);
			return;
		}
		if (Now < M2DigSmokeSatisfiedAt)
		{
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] Phase 4 OK（服务器态）：卸货→卖金完成，GoldGrams=0，Cash 已入账"));
		UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] PASS：服务器权威挖矿/洞复制/掉落复制/拾取/回营地/卸货/卖金 全链路验证通过（holes=%d drops=%d）"), CountDigHoles(), CountDrops());
		M2DigSmokeStep = static_cast<int32>(EM2DigSmokeStep::Done);
		M2DigSmokeDeadline = 0.0;
		break;
	}
	case EM2DigSmokeStep::Done:
	case EM2DigSmokeStep::Failed:
	default:
		break;
	}
#endif
}

void AstudyMultiplayerGameMode::PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage)
{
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

	// GameMode 只在服务器存在。Listen Server 时 NetMode 是 NM_ListenServer；
	// 独立专用服务器是 NM_DedicatedServer。
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	UE_LOG(LogTemp, Log, TEXT("[NetTest] GameMode BeginPlay：NetMode=%d，最大人数=%d，默认 Pawn=%s，PC=%s，PS=%s，GS=%s"),
		static_cast<int32>(GetNetMode()), MaxStudyPlayers,
		*GetNameSafe(DefaultPawnClass.Get()), *GetNameSafe(PlayerControllerClass.Get()),
		*GetNameSafe(PlayerStateClass.Get()), *GetNameSafe(GS ? GS->GetClass() : nullptr));
}

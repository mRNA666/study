#include "studyMultiplayerGameMode.h"
#include "studyMultiplayerPlayerState.h"
#include "studyGameState.h"
#include "studyPlayerController.h"
#include "studyCharacter.h"
#include "DigVolume.h"
#include "DropItem.h"
#include "MineGenerator.h"
#include "Merchant.h"
#include "BagHUD.h"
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

	/** -M2DailySmoke 的服务器测试步骤。 */
	enum class EM2DailySmokeStep : int32
	{
		WaitPlayers = 0,
		WaitFirstBet,
		ReportFirstBet,
		WaitReportFirstBet,
		WaitLateReturn,
		WaitDay2,
		ReportDay2,
		WaitReportDay2,
		WaitZeroCashReady,
		WaitZeroCashUnready,
		WaitFinalLocked,
		Done,
		Failed
	};

	/** -M2MerchantSmoke：真实 Camp 商人对话 -> 客户端选项/数字 -> Server RPC -> 服务器结算。 */
	enum class EM2MerchantSmokeStep : int32
	{
		WaitPlayers = 0,
		OpenMine, WaitOpenMine, ChooseMine, WaitMine, WaitBackCamp,
		OpenBed, WaitOpenBed, ChooseBed, WaitReady,
		OpenBedCancel, WaitOpenBedCancel, ChooseBedCancel, WaitUnready,
		SeedUnloadTeleport, WaitUnloadZone,
		OpenRoulette, WaitOpenRoulette, SubmitRouletteAmount, WaitRouletteColor, ChooseRouletteColor, WaitRouletteResult,
		OpenSell, WaitOpenSell, ChooseSell, WaitSellResult,
		OpenBankerBorrow, WaitOpenBankerBorrow, ChooseBankerBorrow, WaitBankerBorrowAmount, SubmitBorrowAmount, WaitBorrowResult,
		OpenBankerRepay, WaitOpenBankerRepay, ChooseBankerRepay, WaitBankerRepayAmount, SubmitRepayAmount, WaitRepayResult,
		OpenBuyer, WaitOpenBuyer, ChooseBuyer, WaitBuyerResult,
		OpenAppraiser, WaitOpenAppraiser, ChooseAppraiser, WaitAppraiserDone,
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

	if (FParse::Param(FCommandLine::Get(), TEXT("M2DailySmoke")))
	{
		TickM2DailySmoke(Now);
	}

	if (FParse::Param(FCommandLine::Get(), TEXT("M2MerchantSmoke")))
	{
		TickM2MerchantSmoke(Now);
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
	// 付完开采权后现金可能变成 0：按规则当天强制注自动视为完成（当天保持有效）。
	PS->RefreshMandatoryBetDoneOnServer();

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
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Requester);
	auto Notify = [StudyPC](const FString& Body)
	{
		if (StudyPC)
		{
			StudyPC->ClientM2Message(TEXT("黄金黑商"), Body);
		}
	};
	if (!GS || !PS || !GS->PlayerArray.Contains(PS) || GS->GetPhase() != EGamePhase::InProgress
		|| !PS->IsAlive() || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers)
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
	auto Notify = [StudyPC](const FString& Body)
	{
		if (StudyPC)
		{
			StudyPC->ClientM2Message(TEXT("轮盘结果"), Body);
		}
	};
	if (!GS || !PS || !GS->PlayerArray.Contains(PS) || GS->GetPhase() != EGamePhase::InProgress
		|| !PS->IsAlive() || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers)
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
		Number = FMath::RandRange(0, 36);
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
	Notify(FString::Printf(
		TEXT("押%s %d 币 → 开 %d 号%s，%s %d 币。\n手头现金 %d 币；今日已下注 %d/%d 注。"),
		StudyRouletteColorName(Color), BetAmount, Number, StudyRouletteColorName(ResultColor),
		bWon ? TEXT("命中返还") : TEXT("未中，返还"), Payout, PS->Cash,
		PS->RouletteBetsToday, AstudyGameState::RouletteMaxBetsPerDay));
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
	auto Notify = [StudyPC](const FString& Body)
	{
		if (StudyPC)
		{
			StudyPC->ClientM2Message(TEXT("正规买家"), Body);
		}
	};

	if (!GS || !PS || !GS->PlayerArray.Contains(PS) || GS->GetPhase() != EGamePhase::InProgress
		|| !PS->IsAlive() || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers)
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
	auto Notify = [StudyPC](const FString& Body)
	{
		if (StudyPC)
		{
			StudyPC->ClientM2Message(TEXT("黑社会"), Body);
		}
	};
	if (!GS || !PS || !GS->PlayerArray.Contains(PS) || GS->GetPhase() != EGamePhase::InProgress
		|| !PS->IsAlive() || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers)
	{
		Notify(TEXT("现在不谈生意。"));
		return false;
	}
	if (Amount <= 0)
	{
		Notify(TEXT("借钱总得借个正数。"));
		return false;
	}
	const int32 Room = FMath::Max(0, AstudyGameState::LoanLimit - FMath::RoundToInt(PS->LoanBalance));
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
	auto Notify = [StudyPC](const FString& Body)
	{
		if (StudyPC)
		{
			StudyPC->ClientM2Message(TEXT("黑社会"), Body);
		}
	};
	if (!GS || !PS || !GS->PlayerArray.Contains(PS) || GS->GetPhase() != EGamePhase::InProgress
		|| !PS->IsAlive() || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= MaxStudyPlayers)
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
	const int32 Pay = FMath::Min3(Amount, PS->Cash, Owed);
	if (Pay <= 0)
	{
		Notify(TEXT("你现在的现金不够还钱。"));
		return false;
	}
	PS->Cash -= Pay;
	PS->LoanBalance = FMath::Max(0.f, PS->LoanBalance - static_cast<float>(Pay));
	if (PS->LoanBalance < 1.f)
	{
		PS->LoanBalance = 0.f;
	}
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
	const bool bMoved = TeleportPlayerToZone(PS, EStudyPlayerZone::Camp);
	PS->EndMiningSessionOnServer();

	UE_LOG(LogTemp, Log, TEXT("[M2World] ReturnToCamp：%s slot=%d 原因=%s | 剩余%.1fs | 传送=%d | 不退款 rights=%d cash=%d"),
		*PS->GetPlayerName(), Slot, *Reason, Remaining, bMoved ? 1 : 0, PS->RightsBoughtToday, PS->Cash);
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

	const float Stashed = FMath::Max(0.f, PS->StashedGoldGrams);
	PS->GoldGrams += Stashed;
	PS->StashedGoldGrams = 0.f;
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

	// 这个冒烟只验证状态复制与换天，不是强制注冒烟：给四人设置“当日强制注已完成”的测试前置。
	// 真正的未下注拒绝/轮盘/20:00 门槛由 -M2DailySmoke 验证。
	for (APlayerState* PlayerState : GetGameState<AstudyGameState>()->PlayerArray)
	{
		if (AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
		{
			PS->bMandatoryBetDone = true;
		}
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

		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] Phase 0 OK：4 个客户端都在 Camp，四人均在营地，初始现金/次数正确"));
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
		// 本冒烟只验证“全员准备 -> 清场换天”，不重复验证轮盘；先给四人置当日强制注已完成，
		// 让准备请求能走到原本的换天路径。真实强制注门槛由 -M2DailySmoke 单独覆盖。
		for (APlayerState* PlayerState : GS->PlayerArray)
		{
			if (AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
			{
				PS->bMandatoryBetDone = true;
			}
		}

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
		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] slot2 仍在矿洞；已为四人置测试用“强制注完成”，让 %d 个客户端请求准备，验证换天主控把在矿洞的人送回营地"), SentReady);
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
		UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] PASS：同一张 Camp 地图内，独立下矿/扣费、独立倒计时、提前回营地、全员换天清场全部通过"));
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

void AstudyMultiplayerGameMode::SendM2DailySmokeReports(int32 Phase)
{
	if (!GetWorld())
	{
		return;
	}

	const double Now = GetWorld()->GetTimeSeconds();
	int32 Sent = 0;
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		AstudyPlayerController* PC = Cast<AstudyPlayerController>(It->Get());
		if (PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>())
		{
			PC->ClientM2DailySmokeReport(Phase);
			Sent++;
		}
	}

	M2DailySmokeAckMask[Phase] = 0;
	M2DailySmokeAckOk[Phase] = true;
	M2DailySmokeDeadline = Now + 20.0;
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 请求 %d 个客户端上报 Phase %d 每日闭环快照"), Sent, Phase);
}

void AstudyMultiplayerGameMode::SendM2DailySmokeBet(AstudyMultiplayerPlayerState* Target, int32 BetAmount, EStudyRouletteColor Color)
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
			UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 服务器 -> slot %d 客户端：请求轮盘下注 %s %d 币"),
				Target->GetSlotIndex(), StudyRouletteColorName(Color), BetAmount);
			PC->ClientM2DailySmokeBet(BetAmount, Color);
			return;
		}
	}
}

void AstudyMultiplayerGameMode::SendM2DailySmokeReady(AstudyMultiplayerPlayerState* Target, bool bWantsReady)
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
			UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 服务器 -> slot %d 客户端：请求准备=%d"),
				Target->GetSlotIndex(), bWantsReady ? 1 : 0);
			PC->ClientM2DailySmokeReady(bWantsReady);
			return;
		}
	}
}

#if !UE_BUILD_SHIPPING
void AstudyMultiplayerGameMode::HandleM2DailySmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk)
{
	if (!FParse::Param(FCommandLine::Get(), TEXT("M2DailySmoke")) || !Requester || Phase < 1 || Phase > 2)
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
	if ((M2DailySmokeAckMask[Phase] & Bit) == 0)
	{
		M2DailySmokeAckMask[Phase] |= Bit;
		M2DailySmokeAckOk[Phase] = M2DailySmokeAckOk[Phase] && bSnapshotOk;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] ACK Phase=%d slot=%d snapshotOk=%d mask=0x%X allOk=%d"),
		Phase, Slot, bSnapshotOk ? 1 : 0, M2DailySmokeAckMask[Phase], M2DailySmokeAckOk[Phase] ? 1 : 0);
}
#else
void AstudyMultiplayerGameMode::HandleM2DailySmokeAck(APlayerController* Requester, int32 Phase, bool bSnapshotOk)
{
}
#endif

void AstudyMultiplayerGameMode::RunM2DailySmokeInitialScenario()
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	auto Fail = [this, Now](const FString& Reason)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2DailySmoke] FAIL：%s（step=%d t=%.2f）"), *Reason, M2DailySmokeStep, Now);
		LogServerSnapshot(TEXT("每日冒烟失败时"));
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::Failed);
		M2DailySmokeDeadline = 0.0;
	};

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || !HasFourValidPlayers())
	{
		Fail(TEXT("初始 GameState 或四名玩家不完整"));
		return;
	}

	if (GS->BlackMarketDailyRate < AstudyGameState::BlackMarketDailyRateMin - 0.0001f
		|| GS->BlackMarketDailyRate > AstudyGameState::BlackMarketDailyRateMax + 0.0001f)
	{
		Fail(FString::Printf(TEXT("初始黑市日价 %.3f 不在 0.55~0.75"), GS->BlackMarketDailyRate));
		return;
	}
	if (!FMath::IsNearlyEqual(GS->BlackMarketMultiplier, 1.f, 0.0001f)
		|| !FMath::IsNearlyEqual(GS->FenceStrictness, 0.f, 0.0001f)
		|| !FMath::IsNearlyEqual(GS->BuyerQuotaGrams, 2000.f, 0.001f))
	{
		Fail(TEXT("初始乘数/严格度/买家额度不是 1/0/2000"));
		return;
	}
	M2DailySmokeInitialRate = GS->BlackMarketDailyRate;
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 初始市场 OK：第 1 天 黑市日价=%.3f 乘数=1 严格度=0 买家额度=2000"),
		GS->BlackMarketDailyRate);

	AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
	AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1);
	AstudyMultiplayerPlayerState* Slot2 = FindPlayerStateBySlot(2);
	AstudyMultiplayerPlayerState* Slot3 = FindPlayerStateBySlot(3);
	if (!Slot0 || !Slot1 || !Slot2 || !Slot3
		|| !Slot0->GetPlayerController() || !Slot1->GetPlayerController() || !Slot2->GetPlayerController() || !Slot3->GetPlayerController())
	{
		Fail(TEXT("找不到四名玩家的 PlayerState/PlayerController"));
		return;
	}
	APlayerController* PC0 = Slot0->GetPlayerController();
	APlayerController* PC1 = Slot1->GetPlayerController();

	// 负例 1：一注都没下，直接准备必须被拒。
	if (HandleReadyRequest(PC0, true) || Slot0->IsReady() || GS->GetReadyPlayerCount() != 0)
	{
		Fail(TEXT("未完成强制注时准备没有被服务器拒绝"));
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 负例 OK：未下注准备被拒"));

	const int32 CashBeforeInvalid = Slot0->Cash;
	if (HandleRouletteBetRequest(PC0, 499, EStudyRouletteColor::Red))
	{
		Fail(TEXT("下注 499（低于 500）没有被拒"));
		return;
	}
	if (HandleRouletteBetRequest(PC0, 2001, EStudyRouletteColor::Red))
	{
		Fail(TEXT("下注 2001（超过 4000 的 50% 上限 2000）没有被拒"));
		return;
	}
	if (HandleRouletteBetRequest(PC0, 500, static_cast<EStudyRouletteColor>(7)))
	{
		Fail(TEXT("非法颜色没有拒绝"));
		return;
	}
	if (Slot0->Cash != CashBeforeInvalid || Slot0->RouletteBetsToday != 0 || Slot0->HasCompletedMandatoryBet())
	{
		Fail(TEXT("非法下注改变了现金或强制注状态"));
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 负例 OK：499 / 2001 / 非法颜色都被拒，现金与次数未变"));

	// slot1：现金 6000 -> 下矿扣 4000 剩 2000 -> 20:00 晚归费 2000 扣到 0。
	Slot1->Cash = 6000;
	Slot1->StashedGoldGrams = 0.f;
	Slot1->CarriedWeightKg = 5.f;
	Slot1->CarriedGoldGrams = 25.f;
	if (!HandleMineActionRequest(PC1, true))
	{
		Fail(TEXT("slot1 下矿请求失败（晚归费用例前置）"));
		return;
	}
	if (!Slot1->IsInMine() || Slot1->Cash != 2000 || Slot1->RightsBoughtToday != 1 || Slot1->MyTrips != 1)
	{
		Fail(TEXT("slot1 下矿后现金/次数/Zone 不符合预期"));
		return;
	}
	if (HandleRouletteBetRequest(PC1, 500, EStudyRouletteColor::Red))
	{
		Fail(TEXT("在矿洞中的 slot1 下注没有被拒"));
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 前置 OK：slot1 已下矿（现金 6000->2000，携带 5kg/25g），矿洞下注被拒"));

	// 正例 1：通过真实客户端 RPC 下注 500 红，测试强制号码 1（红）→ 2 倍返还。
	M2DailySmokeForcedNumber = 1;
	SendM2DailySmokeBet(Slot0, 500, EStudyRouletteColor::Red);
	M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitFirstBet);
	M2DailySmokeDeadline = Now + 20.0;
	M2DailySmokeSatisfiedAt = -1.0;
}

bool AstudyMultiplayerGameMode::CheckM2DailySmokeDay2State() const
{
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2DailySmoke] Day2AssertionFailed：没有 GameState"));
		return false;
	}

	auto Expect = [GS](bool bCondition, const TCHAR* What)
	{
		if (!bCondition)
		{
			UE_LOG(LogTemp, Error, TEXT("[M2DailySmoke] Day2AssertionFailed：%s"), What);
		}
		return bCondition;
	};

	bool bOk = true;
	bOk &= Expect(GS->GetPhase() == EGamePhase::InProgress, TEXT("新一天后 Phase 不是 InProgress"));
	bOk &= Expect(GS->GetDayIndex() == 2, TEXT("没有换到第 2 天"));
	bOk &= Expect(GS->GetClockMinutes() >= AstudyGameState::DayStartMinutes
		&& GS->GetClockMinutes() < AstudyGameState::DayStartMinutes + 45.f, TEXT("新一天时钟没有回到 08:00 附近"));
	bOk &= Expect(GS->GetReadyPlayerCount() == 0, TEXT("换天后 ReadyCount 不为 0"));
	bOk &= Expect(GS->BlackMarketDailyRate >= AstudyGameState::BlackMarketDailyRateMin - 0.0001f
		&& GS->BlackMarketDailyRate <= AstudyGameState::BlackMarketDailyRateMax + 0.0001f, TEXT("新一天黑市日价不在 0.55~0.75"));
	bOk &= Expect(FMath::IsNearlyEqual(GS->BlackMarketMultiplier, 1.f, 0.0001f), TEXT("新一天市场乘数没有归 1"));
	bOk &= Expect(GS->FenceStrictness >= AstudyGameState::FenceStrictnessMin - 0.0001f
		&& GS->FenceStrictness <= AstudyGameState::FenceStrictnessMax + 0.0001f, TEXT("第 2 天严格度不在 0.05~1"));
	bOk &= Expect(FMath::IsNearlyEqual(GS->BuyerQuotaGrams, 300.f, 0.01f), TEXT("双数日买家额度不足 300 时没有补到 300"));
	bOk &= Expect(GS->ShelfDay == 0 && GS->Shelf.Num() == 0, TEXT("货架模块尚未迁入却伪造了货架"));

	const AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
	const AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
	const AstudyMultiplayerPlayerState* S2 = FindPlayerStateBySlot(2);
	const AstudyMultiplayerPlayerState* S3 = FindPlayerStateBySlot(3);
	bOk &= Expect(S0 && S1 && S2 && S3, TEXT("换天后缺少 PlayerState"));
	if (!S0 || !S1 || !S2 || !S3)
	{
		return false;
	}

	bOk &= Expect(S0->Cash == 4500 && S1->Cash == 0 && S2->Cash == 21500 && S3->Cash == 0,
		TEXT("换天后四人的现金与预期不符"));
	bOk &= Expect(FMath::IsNearlyEqual(S0->GoldGrams, 2.f, 0.001f) && FMath::IsNearlyEqual(S1->GoldGrams, 25.f, 0.001f)
		&& S2->GoldGrams == 0.f && S3->GoldGrams == 0.f, TEXT("换天后库存黄金与预期不符（晚归携带金未入库或跨天未保留）"));
	bOk &= Expect(S1->StashedGoldGrams == 0.f && S1->CarriedGoldGrams == 0.f && S1->CarriedWeightKg == 0.f,
		TEXT("晚归后 slot1 的暂存/背负没有清空"));
	bOk &= Expect(!S0->IsInMine() && !S1->IsInMine() && !S2->IsInMine() && !S3->IsInMine(), TEXT("新一天仍有人在矿洞"));
	bOk &= Expect(!S0->IsReady() && !S1->IsReady() && !S2->IsReady() && !S3->IsReady(), TEXT("新一天仍有人保持已准备"));
	bOk &= Expect(S0->RouletteProfit == 500 && S1->RouletteProfit == 0 && S2->RouletteProfit == 17500 && S3->RouletteProfit == -300,
		TEXT("换天后四人的轮盘盈亏与预期不符"));
	bOk &= Expect(S0->RightsBoughtToday == 0 && S1->RightsBoughtToday == 0 && S2->RightsBoughtToday == 0 && S3->RightsBoughtToday == 0,
		TEXT("新一天开采次数未清零"));
	bOk &= Expect(S0->RouletteBetsToday == 0 && S1->RouletteBetsToday == 0 && S2->RouletteBetsToday == 0 && S3->RouletteBetsToday == 0,
		TEXT("新一天下注次数未清零"));
	bOk &= Expect(S1->MyTrips == 1, TEXT("下矿总次数跨天没有保留"));
	bOk &= Expect(!S0->bMandatoryBetDone && S1->bMandatoryBetDone && !S2->bMandatoryBetDone && S3->bMandatoryBetDone,
		TEXT("新一天强制注完成标记不对（现金为 0 的 slot1/slot3 应自动完成）"));
	bOk &= Expect(FMath::IsNearlyEqual(S0->LoanBalance, 1100.f, 0.01f), TEXT("slot0 的 1000 欠款没有在第 2 天滚成 1100"));
	bOk &= Expect(!S0->bBuyerRejectedToday, TEXT("换天没有清掉正规买家拒绝标记"));
	bOk &= Expect(!S0->bHasRouletteResult && S0->LastRouletteNumber == -1 && S0->LastRouletteBetAmount == 0 && S0->LastRoulettePayout == 0
		&& !S2->bHasRouletteResult && S2->LastRouletteNumber == -1,
		TEXT("新一天没有清掉上一日的轮盘结果字段"));
	return bOk;
}

void AstudyMultiplayerGameMode::TickM2DailySmoke(double Now)
{
#if !UE_BUILD_SHIPPING
	if (!bM2DailySmokeStarted)
	{
		bM2DailySmokeStarted = true;
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitPlayers);
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 启用：等待 4 名真人，随后验证强制注/20:00晚归/每日重置/第12天锁定"));
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS)
	{
		return;
	}

	auto FailSmoke = [this, Now](const FString& Reason)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2DailySmoke] FAIL：%s（step=%d t=%.2f）"), *Reason, M2DailySmokeStep, Now);
		LogServerSnapshot(TEXT("失败时"));
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::Failed);
		M2DailySmokeDeadline = 0.0;
		M2DailySmokeForcedNumber = -1;
	};

	if (M2DailySmokeStep >= static_cast<int32>(EM2DailySmokeStep::WaitFirstBet)
		&& M2DailySmokeStep <= static_cast<int32>(EM2DailySmokeStep::WaitFinalLocked)
		&& Now > M2DailySmokeDeadline)
	{
		FailSmoke(TEXT("等待客户端/状态条件超时"));
		return;
	}

	switch (static_cast<EM2DailySmokeStep>(M2DailySmokeStep))
	{
	case EM2DailySmokeStep::WaitPlayers:
	{
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxStudyPlayers)
		{
			M2DailySmokeNextActionTime = 0.0;
			return;
		}
		if (M2DailySmokeNextActionTime <= 0.0)
		{
			M2DailySmokeNextActionTime = Now + 1.5;
			return;
		}
		if (Now < M2DailySmokeNextActionTime)
		{
			return;
		}
		M2DailySmokeNextActionTime = 0.0;
		LogServerSnapshot(TEXT("每日冒烟开始前"));
		RunM2DailySmokeInitialScenario();
		break;
	}
	case EM2DailySmokeStep::WaitFirstBet:
	{
		const AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		if (!S0 || S0->RouletteBetsToday != 1 || S0->Cash != 4500 || S0->RouletteProfit != 500
			|| !S0->bHasRouletteResult || S0->LastRouletteNumber != 1
			|| S0->LastRouletteBetAmount != 500 || S0->LastRouletteBetColor != EStudyRouletteColor::Red
			|| S0->LastRouletteResultColor != EStudyRouletteColor::Red || S0->LastRoulettePayout != 1000
			|| !S0->bMandatoryBetDone)
		{
			return;
		}
		if (M2DailySmokeSatisfiedAt < 0.0)
		{
			// PlayerState 复制频率较低；留 2 秒让四端都收到首注和 slot1 下矿/背负字段再校验。
			M2DailySmokeSatisfiedAt = Now + 2.0;
			return;
		}
		if (Now < M2DailySmokeSatisfiedAt)
		{
			return;
		}
		M2DailySmokeSatisfiedAt = -1.0;
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 第一注 OK：slot0 押红500 -> 开1号红，返还1000，现金4000->4500，强制注=完成"));
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::ReportFirstBet);
		break;
	}
	case EM2DailySmokeStep::ReportFirstBet:
	{
		SendM2DailySmokeReports(1);
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitReportFirstBet);
		break;
	}
	case EM2DailySmokeStep::WaitReportFirstBet:
	{
		if (!AllDailySmokeAcksReceived(1))
		{
			return;
		}
		if (!M2DailySmokeAckOk[1])
		{
			FailSmoke(TEXT("至少一个客户端看到的首注/强制注/结果复制不正确"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] Phase 1 OK：4 个客户端都看到 slot0 现金 4500、下注 1 次、强制注完成、轮盘结果 1号红/返还1000"));

		AstudyPlayerController* PC0 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(0)->GetPlayerController());
		AstudyPlayerController* PC1 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(1)->GetPlayerController());
		AstudyPlayerController* PC2 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(2)->GetPlayerController());
		AstudyPlayerController* PC3 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(3)->GetPlayerController());
		AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
		AstudyMultiplayerPlayerState* S2 = FindPlayerStateBySlot(2);
		AstudyMultiplayerPlayerState* S3 = FindPlayerStateBySlot(3);
		if (!PC0 || !PC1 || !PC2 || !PC3 || !S0 || !S1 || !S2 || !S3)
		{
			FailSmoke(TEXT("读取不到四人的 Controller/State"));
			return;
		}

		// 第 2 注：押红 500，测试号码 2（黑）→ 输掉；第 3 注：押黑 500，号码 2（黑）→ 中 2 倍。
		M2DailySmokeForcedNumber = 2;
		if (!HandleRouletteBetRequest(PC0, 500, EStudyRouletteColor::Red)
			|| S0->Cash != 4000 || S0->RouletteProfit != 0 || S0->RouletteBetsToday != 2 || S0->LastRoulettePayout != 0)
		{
			FailSmoke(TEXT("slot0 第 2 注（押红开黑）结算不符合预期"));
			return;
		}
		if (!HandleRouletteBetRequest(PC0, 500, EStudyRouletteColor::Black)
			|| S0->Cash != 4500 || S0->RouletteProfit != 500 || S0->RouletteBetsToday != 3 || S0->LastRoulettePayout != 1000)
		{
			FailSmoke(TEXT("slot0 第 3 注（押黑开黑）结算不符合预期"));
			return;
		}
		if (HandleRouletteBetRequest(PC0, 500, EStudyRouletteColor::Red))
		{
			FailSmoke(TEXT("slot0 第 4 注没有被“每日最多 3 注”拒绝"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 次数 OK：slot0 三注结算（+500/-500/+500，累计+500），第 4 注被拒"));

		// 准备第 2 天的断言种子：贷款滚息、买家拒绝标记清零、双数日额度补到 300、20:00 禁卖。
		S0->LoanBalance = 1000.f;
		S0->bBuyerRejectedToday = true;
		GS->BuyerQuotaGrams = 250.f;
		S0->GoldGrams = 2.f;	// 验证 20:00 黑市收摊拒绝卖金，且该库存跨天保留
		S3->Cash = 300;			// 现金不足 500：只能在 20:00 后全押 300
		S3->bMandatoryBetDone = false;

		// 把服务器时钟直接推到 20:00（仅测试用）。下一帧 TickMiningSessions 应处理 slot1 晚归。
		GS->SetClock(AstudyGameState::DayEndMinutes, GS->GetDayIndex());
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 已把共享时钟推到 20:00；slot1 仍在矿洞，等待晚归处理"));
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitLateReturn);
		M2DailySmokeDeadline = Now + 15.0;
		M2DailySmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2DailySmokeStep::WaitLateReturn:
	{
		const AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
		if (!S1 || S1->IsInMine() || S1->Cash != 0 || !S1->bMandatoryBetDone
			|| FMath::Abs(S1->GoldGrams - 25.f) > 0.001f || S1->StashedGoldGrams != 0.f
			|| S1->CarriedGoldGrams != 0.f || S1->CarriedWeightKg != 0.f)
		{
			return;
		}
		if (M2DailySmokeSatisfiedAt < 0.0)
		{
			M2DailySmokeSatisfiedAt = Now + 0.4;
			return;
		}
		if (Now < M2DailySmokeSatisfiedAt)
		{
			return;
		}
		M2DailySmokeSatisfiedAt = -1.0;
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 20:00 晚归 OK：slot1 强制回营、现金 2000->0（扣 2000）、携带 25g 自动入库存、暂存清零"));

		AstudyPlayerController* PC0 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(0)->GetPlayerController());
		AstudyPlayerController* PC2 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(2)->GetPlayerController());
		AstudyPlayerController* PC3 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(3)->GetPlayerController());
		AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		AstudyMultiplayerPlayerState* S2 = FindPlayerStateBySlot(2);
		AstudyMultiplayerPlayerState* S3 = FindPlayerStateBySlot(3);
		if (!PC0 || !PC2 || !PC3 || !S0 || !S2 || !S3)
		{
			FailSmoke(TEXT("20:00 后读取不到 slot0/2/3"));
			return;
		}

		// 20:00 后：已完成强制注的 slot0 不能再加注；未下注的 slot2 仍可补第一注。
		if (HandleRouletteBetRequest(PC0, 500, EStudyRouletteColor::Red))
		{
			FailSmoke(TEXT("20:00 后已完成强制注的 slot0 还能加注"));
			return;
		}
		M2DailySmokeForcedNumber = 0;
		if (!HandleRouletteBetRequest(PC2, 500, EStudyRouletteColor::Green)
			|| S2->Cash != 21500 || S2->RouletteProfit != 17500 || S2->RouletteBetsToday != 1
			|| S2->LastRouletteNumber != 0 || S2->LastRouletteResultColor != EStudyRouletteColor::Green
			|| S2->LastRoulettePayout != 18000 || !S2->bMandatoryBetDone)
		{
			FailSmoke(TEXT("20:00 后未下注的 slot2 押绿 500 / 开 0 号绿（36 倍）结算不符合预期"));
			return;
		}
		if (HandleRouletteBetRequest(PC2, 500, EStudyRouletteColor::Red))
		{
			FailSmoke(TEXT("20:00 后已经补完强制注的 slot2 还能继续加注"));
			return;
		}

		// 现金不足 500：押全部 300；测试开 1 号红，押黑输光 -> 现金 0，强制注由“实际下注”完成。
		M2DailySmokeForcedNumber = 1;
		if (!HandleRouletteBetRequest(PC3, 300, EStudyRouletteColor::Black)
			|| S3->Cash != 0 || S3->RouletteProfit != -300 || S3->RouletteBetsToday != 1
			|| S3->LastRouletteBetAmount != 300 || S3->LastRoulettePayout != 0 || !S3->bMandatoryBetDone)
		{
			FailSmoke(TEXT("现金不足 500 的 slot3 全押 300 结算不符合预期"));
			return;
		}
		if (HandleRouletteBetRequest(PC3, 300, EStudyRouletteColor::Red))
		{
			FailSmoke(TEXT("slot3 现金为 0 后还能下注"));
			return;
		}

		// 普通交易 20:00 收摊：有 2g 库存也不能卖。
		if (HandleSellAllGoldRequest(PC0))
		{
			FailSmoke(TEXT("20:00 后黑市还能卖金"));
			return;
		}
		if (S0->GoldGrams != 2.f || S0->Cash != 4500)
		{
			FailSmoke(TEXT("20:00 后卖金虽被拒但库存/现金被改动"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 20:00 规则 OK：已完成者禁加注；未完成者补第一注；全押 300 合法；黑市拒绝卖金未改状态"));

		// 四人现在都已满足强制注（slot0/2/3 实际下注，slot1 晚归后现金为 0 自动完成）→ 通过真实准备 RPC 换天。
		for (int32 Slot = 0; Slot < MaxStudyPlayers; ++Slot)
		{
			SendM2DailySmokeReady(FindPlayerStateBySlot(Slot), true);
		}
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitDay2);
		M2DailySmokeDeadline = Now + 25.0;
		M2DailySmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2DailySmokeStep::WaitDay2:
	{
		if (GS->GetDayIndex() != 2 || GS->GetReadyPlayerCount() != 0)
		{
			return;
		}
		if (!CheckM2DailySmokeDay2State())
		{
			FailSmoke(TEXT("换天后服务器状态不符合预期"));
			return;
		}
		if (M2DailySmokeSatisfiedAt < 0.0)
		{
			M2DailySmokeSatisfiedAt = Now + 2.2;
			return;
		}
		if (Now < M2DailySmokeSatisfiedAt)
		{
			return;
		}
		M2DailySmokeSatisfiedAt = -1.0;
		LogServerSnapshot(TEXT("第 2 天 08:00"));
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::ReportDay2);
		break;
	}
	case EM2DailySmokeStep::ReportDay2:
	{
		SendM2DailySmokeReports(2);
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitReportDay2);
		break;
	}
	case EM2DailySmokeStep::WaitReportDay2:
	{
		if (!AllDailySmokeAcksReceived(2))
		{
			return;
		}
		if (!M2DailySmokeAckOk[2])
		{
			FailSmoke(TEXT("至少一个客户端看到的第 2 天重置/强制注/轮盘结果复制不正确"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] Phase 2 OK：4 个客户端都看到第 2 天 08:00、市场重置、贷款 1100、库存/现金/盈亏保留、当日次数与轮盘结果清零"));

		AstudyPlayerController* PC1 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(1)->GetPlayerController());
		AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
		if (!PC1 || !S1)
		{
			FailSmoke(TEXT("第 2 天读取不到 slot1"));
			return;
		}
		if (HandleRouletteBetRequest(PC1, 500, EStudyRouletteColor::Red))
		{
			FailSmoke(TEXT("第 2 天现金为 0 的 slot1 仍能下注"));
			return;
		}
		// slot1 第 2 天现金 0、未实际下注，但“现金为 0 视为完成”，准备应直接成功。
		SendM2DailySmokeReady(S1, true);
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitZeroCashReady);
		M2DailySmokeDeadline = Now + 20.0;
		break;
	}
	case EM2DailySmokeStep::WaitZeroCashReady:
	{
		AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
		if (!S1 || !S1->IsReady() || GS->GetReadyPlayerCount() != 1)
		{
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 零现金 OK：slot1 现金为 0、下注 0 次仍可直接准备（服务器已接受）"));
		SendM2DailySmokeReady(S1, false);
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitZeroCashUnready);
		M2DailySmokeDeadline = Now + 20.0;
		break;
	}
	case EM2DailySmokeStep::WaitZeroCashUnready:
	{
		AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
		if (!S1 || S1->IsReady() || GS->GetReadyPlayerCount() != 0)
		{
			return;
		}

		// 仅测试：直接跳到第 12 天，给四人置测试用“强制注完成”，通过真实准备 RPC 验证终局锁定。
		GS->SetClock(AstudyGameState::DayStartMinutes, AstudyGameState::TotalDays);
		for (int32 Slot = 0; Slot < MaxStudyPlayers; ++Slot)
		{
			AstudyMultiplayerPlayerState* PS = FindPlayerStateBySlot(Slot);
			if (PS)
			{
				PS->bMandatoryBetDone = true;
			}
		}
		for (int32 Slot = 0; Slot < MaxStudyPlayers; ++Slot)
		{
			SendM2DailySmokeReady(FindPlayerStateBySlot(Slot), true);
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 测试跳到第 12 天，四人完成强制注并依次准备，等待终局锁定"));
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitFinalLocked);
		M2DailySmokeDeadline = Now + 25.0;
		break;
	}
	case EM2DailySmokeStep::WaitFinalLocked:
	{
		if (GS->GetPhase() != EGamePhase::Finished || GS->GetDayIndex() != AstudyGameState::TotalDays || GS->GetReadyPlayerCount() != 4)
		{
			return;
		}
		for (int32 Slot = 0; Slot < MaxStudyPlayers; ++Slot)
		{
			const AstudyMultiplayerPlayerState* PS = FindPlayerStateBySlot(Slot);
			if (!PS || !PS->IsReady() || PS->IsInMine() || !PS->IsAlive())
			{
				return;
			}
		}

		AstudyPlayerController* PC0 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(0)->GetPlayerController());
		AstudyPlayerController* PC2 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(2)->GetPlayerController());
		if (!PC0 || !PC2)
		{
			FailSmoke(TEXT("终局锁定后读取不到 Controller"));
			return;
		}
		if (HandleRouletteBetRequest(PC2, 500, EStudyRouletteColor::Red)
			|| HandleMineActionRequest(PC0, true)
			|| HandleSellAllGoldRequest(PC0)
			|| HandleReadyRequest(PC0, false))
		{
			FailSmoke(TEXT("第 12 天全员准备锁定后，仍接受了玩法请求"));
			return;
		}
		if (GS->GetDayIndex() != AstudyGameState::TotalDays || GS->GetPhase() != EGamePhase::Finished
			|| GS->GetReadyPlayerCount() != 4)
		{
			FailSmoke(TEXT("终局锁定后第 12 天/已结束阶段/准备人数被意外改动"));
			return;
		}

		M2DailySmokeForcedNumber = -1;
		LogServerSnapshot(TEXT("第 12 天锁定后"));
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] PASS：服务器权威轮盘/强制注门槛/20:00晚归与收摊/每日重置/第12天不生成第13天并锁定 全部验证通过"));
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::Done);
		M2DailySmokeDeadline = 0.0;
		break;
	}
	case EM2DailySmokeStep::Done:
	case EM2DailySmokeStep::Failed:
	default:
		break;
	}
#endif
}

void AstudyMultiplayerGameMode::SendM2MerchantSmokeOpen(AstudyMultiplayerPlayerState* Target, uint8 KindValue)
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
			PC->ClientM2MerchantSmokeOpen(KindValue);
			return;
		}
	}
}

void AstudyMultiplayerGameMode::SendM2MerchantSmokeChoose(AstudyMultiplayerPlayerState* Target, int32 Index)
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
			PC->ClientM2MerchantSmokeChoose(Index);
			return;
		}
	}
}

void AstudyMultiplayerGameMode::SendM2MerchantSmokeNumber(AstudyMultiplayerPlayerState* Target, float Value)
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
			PC->ClientM2MerchantSmokeNumber(Value);
			return;
		}
	}
}

void AstudyMultiplayerGameMode::SendM2MerchantSmokeTeleport(AstudyMultiplayerPlayerState* Target, const FVector& Location)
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
			PC->ClientM2MerchantSmokeTeleport(Location.X, Location.Y, Location.Z);
			return;
		}
	}
}

void AstudyMultiplayerGameMode::TickM2MerchantSmoke(double Now)
{
#if !UE_BUILD_SHIPPING
	if (!bM2MerchantSmokeStarted)
	{
		bM2MerchantSmokeStarted = true;
		M2MerchantSmokeStep = static_cast<int32>(EM2MerchantSmokeStep::WaitPlayers);
		UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 启用：Camp 商人对话 -> 选项/数字 -> Server RPC -> 服务器结算"));
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS)
	{
		return;
	}
	auto FailSmoke = [this, Now](const FString& Reason)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2MerchantSmoke] FAIL：%s（step=%d t=%.2f）"), *Reason, M2MerchantSmokeStep, Now);
		LogServerSnapshot(TEXT("商人冒烟失败时"));
		M2MerchantSmokeStep = static_cast<int32>(EM2MerchantSmokeStep::Failed);
		M2DailySmokeForcedNumber = -1;
	};
	if (M2MerchantSmokeStep >= static_cast<int32>(EM2MerchantSmokeStep::OpenMine)
		&& M2MerchantSmokeStep <= static_cast<int32>(EM2MerchantSmokeStep::WaitAppraiserDone)
		&& Now > M2MerchantSmokeDeadline)
	{
		FailSmoke(TEXT("等待商人对话/服务器状态超时"));
		return;
	}

	AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
	AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
	AstudyMultiplayerPlayerState* S2 = FindPlayerStateBySlot(2);
	AstudyMultiplayerPlayerState* S3 = FindPlayerStateBySlot(3);
	if (!S0 || !S1 || !S2 || !S3)
	{
		return;
	}

#define M2_MERCHANT_NEXT(STEP) do { M2MerchantSmokeStep = static_cast<int32>(EM2MerchantSmokeStep::STEP); } while (0)
	switch (static_cast<EM2MerchantSmokeStep>(M2MerchantSmokeStep))
	{
	case EM2MerchantSmokeStep::WaitPlayers:
	{
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxStudyPlayers)
		{
			M2MerchantSmokeNextActionTime = 0.0;
			return;
		}
		if (M2MerchantSmokeNextActionTime <= 0.0)
		{
			M2MerchantSmokeNextActionTime = Now + 2.5;
			return;
		}
		if (Now < M2MerchantSmokeNextActionTime)
		{
			return;
		}
		if (!GetWorld() || !GetWorld()->GetMapName().Contains(TEXT("Camp")))
		{
			FailSmoke(TEXT("当前不在 Camp 地图"));
			return;
		}
		int32 Counts[8] = { 0 };
		for (TActorIterator<AMerchant> It(GetWorld()); It; ++It)
		{
			const int32 K = static_cast<int32>(It->Kind);
			if (K >= 0 && K < 8)
			{
				Counts[K]++;
			}
		}
		if (Counts[0] < 1 || Counts[1] < 1 || Counts[3] < 1 || Counts[4] < 1 || Counts[5] < 1 || Counts[6] < 1 || Counts[7] < 1)
		{
			FailSmoke(FString::Printf(TEXT("Camp 商人种类不全：矿长%d 黑市%d 床%d 买家%d 鉴宝%d 轮盘%d 黑社会%d"),
				Counts[0], Counts[1], Counts[3], Counts[4], Counts[5], Counts[6], Counts[7]));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] Camp 商人齐全：矿长%d 黑市%d 床%d 买家%d 鉴宝%d 轮盘%d 黑社会%d"),
			Counts[0], Counts[1], Counts[3], Counts[4], Counts[5], Counts[6], Counts[7]);
		M2MerchantSmokeNextActionTime = Now + 0.3;
		M2MerchantSmokeDeadline = Now + 70.0;
		M2_MERCHANT_NEXT(OpenMine);
		return;
	}
	case EM2MerchantSmokeStep::OpenMine:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S0, static_cast<uint8>(EMerchantKind::BuyMineRight));
		M2MerchantSmokeNextActionTime = Now + 0.6;
		M2_MERCHANT_NEXT(WaitOpenMine);
		return;
	case EM2MerchantSmokeStep::WaitOpenMine:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S0, 0);
		M2_MERCHANT_NEXT(WaitMine);
		return;
	case EM2MerchantSmokeStep::WaitMine:
		if (S0->IsInMine() && S0->Cash == 0 && S0->RightsBoughtToday == 1)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 矿长对话 OK：选“买开采权并下矿” -> 服务器扣 4,000 并只传送 slot0 到 Camp 内共享矿洞"));
			SendM2WorldMineAction(S0, false);
			M2MerchantSmokeNextActionTime = Now + 0.6;
			M2_MERCHANT_NEXT(WaitBackCamp);
		}
		return;
	case EM2MerchantSmokeStep::WaitBackCamp:
		if (Now < M2MerchantSmokeNextActionTime || S0->IsInMine()) { return; }
		M2MerchantSmokeNextActionTime = Now + 0.3;
		M2_MERCHANT_NEXT(OpenBed);
		return;
	case EM2MerchantSmokeStep::OpenBed:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S0, static_cast<uint8>(EMerchantKind::Bed));
		M2MerchantSmokeNextActionTime = Now + 0.6;
		M2_MERCHANT_NEXT(WaitOpenBed);
		return;
	case EM2MerchantSmokeStep::WaitOpenBed:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S0, 0);
		M2_MERCHANT_NEXT(WaitReady);
		return;
	case EM2MerchantSmokeStep::WaitReady:
		if (S0->IsReady() && GS->GetReadyPlayerCount() == 1)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 床对话 OK：slot0 现金为 0 自动完成强制注，选项 0 让其准备成功"));
			M2MerchantSmokeNextActionTime = Now + 0.4;
			M2_MERCHANT_NEXT(OpenBedCancel);
		}
		return;
	case EM2MerchantSmokeStep::OpenBedCancel:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S0, static_cast<uint8>(EMerchantKind::Bed));
		M2MerchantSmokeNextActionTime = Now + 0.6;
		M2_MERCHANT_NEXT(WaitOpenBedCancel);
		return;
	case EM2MerchantSmokeStep::WaitOpenBedCancel:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S0, 0);
		M2_MERCHANT_NEXT(WaitUnready);
		return;
	case EM2MerchantSmokeStep::WaitUnready:
		if (!S0->IsReady() && GS->GetReadyPlayerCount() == 0)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 床对话 OK：再次交互选 0 -> 取消准备成功"));
			// 给 slot0 一点“背着矿回到营地”的测试携带量，等复制后由客户端走进卸货区自动请求卸货。
			S0->CarriedWeightKg = 5.f;
			S0->CarriedGoldGrams = 12.f;
			M2MerchantSmokeNextActionTime = Now + 2.2;
			M2_MERCHANT_NEXT(SeedUnloadTeleport);
		}
		return;
	case EM2MerchantSmokeStep::SeedUnloadTeleport:
		if (Now < M2MerchantSmokeNextActionTime)
		{
			return;
		}
		SendM2MerchantSmokeTeleport(S0, FVector(-120.f, 320.f, 120.f));
		M2MerchantSmokeNextActionTime = Now + 1.2;
		M2_MERCHANT_NEXT(WaitUnloadZone);
		return;
	case EM2MerchantSmokeStep::WaitUnloadZone:
		if (Now < M2MerchantSmokeNextActionTime)
		{
			return;
		}
		if (S0->CarriedWeightKg <= 0.001f && S0->CarriedGoldGrams <= 0.001f
			&& FMath::IsNearlyEqual(S0->GoldGrams, 12.f, 0.01f))
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 卸货区 OK：slot0 带着 5kg/12g 走进 Camp 红框 -> 自动 RequestUnload -> 背负清零，库存黄金 0->12g"));
			M2DailySmokeForcedNumber = 1;	// 轮盘测试开 1 号红
			M2MerchantSmokeNextActionTime = Now + 0.4;
			M2_MERCHANT_NEXT(OpenRoulette);
		}
		return;
	case EM2MerchantSmokeStep::OpenRoulette:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S1, static_cast<uint8>(EMerchantKind::Roulette));
		M2MerchantSmokeNextActionTime = Now + 0.6;
		M2_MERCHANT_NEXT(WaitOpenRoulette);
		return;
	case EM2MerchantSmokeStep::WaitOpenRoulette:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeNumber(S1, 500.f);
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(WaitRouletteColor);
		return;
	case EM2MerchantSmokeStep::WaitRouletteColor:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S1, 0);
		M2_MERCHANT_NEXT(WaitRouletteResult);
		return;
	case EM2MerchantSmokeStep::WaitRouletteResult:
		if (S1->RouletteBetsToday == 1 && S1->Cash == 4500 && S1->RouletteProfit == 500
			&& S1->LastRouletteNumber == 1 && S1->LastRoulettePayout == 1000 && S1->bMandatoryBetDone)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 轮盘对话 OK：数字页提交 500 -> 颜色页选押红 -> 服务器开 1 号红，现金 4000->4500"));
			// 给客户端复制 PS 的 GoldGrams 留时间：真实点击“卖金”的可用判断读的是复制状态。
			S2->GoldGrams = 10.f;
			M2MerchantSmokeNextActionTime = Now + 2.2;
			M2_MERCHANT_NEXT(OpenSell);
		}
		return;
	case EM2MerchantSmokeStep::OpenSell:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S2, static_cast<uint8>(EMerchantKind::SellGold));
		M2MerchantSmokeNextActionTime = Now + 0.6;
		M2_MERCHANT_NEXT(WaitOpenSell);
		return;
	case EM2MerchantSmokeStep::WaitOpenSell:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S2, 0);
		M2_MERCHANT_NEXT(WaitSellResult);
		return;
	case EM2MerchantSmokeStep::WaitSellResult:
		if (S2->GoldGrams <= 0.001f && S2->Cash > AstudyGameState::StartingCash)
		{
			M2MerchantSmokeCashAfterSell = S2->Cash;
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 黑市对话 OK：选项 0 整批卖出 10g -> 现金 4000->%d，库存清零"), S2->Cash);
			M2MerchantSmokeNextActionTime = Now + 2.0;
			M2_MERCHANT_NEXT(OpenBankerBorrow);
		}
		return;
	case EM2MerchantSmokeStep::OpenBankerBorrow:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S2, static_cast<uint8>(EMerchantKind::Banker));
		M2MerchantSmokeNextActionTime = Now + 0.6;
		M2_MERCHANT_NEXT(WaitOpenBankerBorrow);
		return;
	case EM2MerchantSmokeStep::WaitOpenBankerBorrow:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S2, 0);
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(WaitBankerBorrowAmount);
		return;
	case EM2MerchantSmokeStep::WaitBankerBorrowAmount:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeNumber(S2, 1000.f);
		M2_MERCHANT_NEXT(WaitBorrowResult);
		return;
	case EM2MerchantSmokeStep::WaitBorrowResult:
		if (FMath::IsNearlyEqual(S2->LoanBalance, 1000.f, 0.01f) && S2->Cash == M2MerchantSmokeCashAfterSell + 1000)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 黑社会对话 OK：选借钱并提交 1000 -> 现金 +1000、欠款 1000"));
			M2MerchantSmokeNextActionTime = Now + 2.0;
			M2_MERCHANT_NEXT(OpenBankerRepay);
		}
		return;
	case EM2MerchantSmokeStep::OpenBankerRepay:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S2, static_cast<uint8>(EMerchantKind::Banker));
		M2MerchantSmokeNextActionTime = Now + 0.6;
		M2_MERCHANT_NEXT(WaitOpenBankerRepay);
		return;
	case EM2MerchantSmokeStep::WaitOpenBankerRepay:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S2, 1);
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(WaitBankerRepayAmount);
		return;
	case EM2MerchantSmokeStep::WaitBankerRepayAmount:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeNumber(S2, 500.f);
		M2_MERCHANT_NEXT(WaitRepayResult);
		return;
	case EM2MerchantSmokeStep::WaitRepayResult:
		if (FMath::IsNearlyEqual(S2->LoanBalance, 500.f, 0.01f) && S2->Cash == M2MerchantSmokeCashAfterSell + 500)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 黑社会对话 OK：选还钱并提交 500 -> 现金 -500、欠款剩 500"));
			// 仅测试：跳到第 2 天让正规买家上班（不重置玩家，只验证商人上班日读共享 GameState）。
			GS->SetClock(AstudyGameState::DayStartMinutes, 2);
			S3->GoldGrams = 10.f;
			M2MerchantSmokeQuotaBefore = FMath::RoundToInt(GS->BuyerQuotaGrams);
			M2MerchantSmokeNextActionTime = Now + 2.2;
			M2_MERCHANT_NEXT(OpenBuyer);
		}
		return;
	case EM2MerchantSmokeStep::OpenBuyer:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S3, static_cast<uint8>(EMerchantKind::LegitBuyer));
		M2MerchantSmokeNextActionTime = Now + 0.7;
		M2_MERCHANT_NEXT(WaitOpenBuyer);
		return;
	case EM2MerchantSmokeStep::WaitOpenBuyer:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S3, 0);
		M2_MERCHANT_NEXT(WaitBuyerResult);
		return;
	case EM2MerchantSmokeStep::WaitBuyerResult:
		if (S3->Cash == AstudyGameState::StartingCash + 10000 && S3->GoldGrams <= 0.001f
			&& FMath::IsNearlyEqual(GS->BuyerQuotaGrams, static_cast<float>(M2MerchantSmokeQuotaBefore - 10), 0.01f))
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 正规买家 OK：第 2 天商人可见/可交互，选项 0 卖 10g -> 现金 4000->14000，共享额度 %d->%.1f"),
				M2MerchantSmokeQuotaBefore, GS->BuyerQuotaGrams);
			M2MerchantSmokeNextActionTime = Now + 0.5;
			M2_MERCHANT_NEXT(OpenAppraiser);
		}
		return;
	case EM2MerchantSmokeStep::OpenAppraiser:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S0, static_cast<uint8>(EMerchantKind::Appraiser));
		M2MerchantSmokeNextActionTime = Now + 0.6;
		M2_MERCHANT_NEXT(WaitOpenAppraiser);
		return;
	case EM2MerchantSmokeStep::WaitOpenAppraiser:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S0, 0);
		M2MerchantSmokeNextActionTime = Now + 0.9;
		M2_MERCHANT_NEXT(WaitAppraiserDone);
		return;
	case EM2MerchantSmokeStep::WaitAppraiserDone:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		M2DailySmokeForcedNumber = -1;
		LogServerSnapshot(TEXT("商人冒烟通过"));
		UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] PASS：Camp 原商人对话/选项/数字输入/卸货区 -> Server RPC -> 服务器权威结算 全链路通过（矿长/床/卸货区/轮盘/黑市/黑社会借还/正规买家/鉴宝入口）"));
		M2MerchantSmokeStep = static_cast<int32>(EM2MerchantSmokeStep::Done);
		return;
	default:
		return;
	}
#undef M2_MERCHANT_NEXT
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

	// Camp 联机是在原单人营地上启动的：只关闭旧 GameInstance 里的 AI 对手名单和主菜单标记，
	// 不调用 ResetRun、不把任何单人玩法状态当成联机真值。所有联机真值仍在 GameState/PlayerState。
	if (UstudyGameInstance* GI = Cast<UstudyGameInstance>(UGameplayStatics::GetGameInstance(this)))
	{
		GI->bMainMenuDone = true;
		GI->bMultiplayerMode = true;
		GI->Rivals.Reset();
	}

	// 不再使用 SharedWorld 关卡：在 Camp 远离营地的 (0,6500,0) 运行时布置共享矿洞，
	// 参数与之前共用世界的 82 块矿一致；四名玩家在同一张 Camp 地图内进出矿。
	if (UWorld* World = GetWorld())
	{
		bool bAlreadyHasMine = false;
		for (TActorIterator<AMineGenerator> It(World); It; ++It)
		{
			if (FVector::Dist2D(It->GetActorLocation(), FVector(0.f, 6500.f, 0.f)) < 300.f)
			{
				bAlreadyHasMine = true;
				break;
			}
		}
		if (!bAlreadyHasMine)
		{
			const FTransform MineTransform(FRotator::ZeroRotator, FVector(0.f, 6500.f, 0.f));
			AMineGenerator* Mine = World->SpawnActorDeferred<AMineGenerator>(
				AMineGenerator::StaticClass(), MineTransform, nullptr, nullptr,
				ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
			if (Mine)
			{
				Mine->RoomSizeCm = 600.f;
				Mine->BlockSizeCm = 200.f;
				Mine->BlockOverlapCm = 10.f;
				Mine->WallLayers = 2;
				Mine->WallThicknessBlocks = 1;
				Mine->bAddCeiling = true;
				Mine->bHasStashArea = false;
				Mine->BlockSampleStepCm = 10.f;
				Mine->BlocksPerFrame = 4;
				Mine->FinishSpawning(MineTransform);
				UE_LOG(LogTemp, Log, TEXT("[M2Camp] 已在 Camp 地图 (0,6500,0) 布置共享矿洞（82 块，沿用 M2 挖掘/复制参数）"));
			}
		}
	}

	// GameMode 只在服务器存在。Listen Server 时 NetMode 是 NM_ListenServer；
	// 独立专用服务器是 NM_DedicatedServer。
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	UE_LOG(LogTemp, Log, TEXT("[NetTest] GameMode BeginPlay：NetMode=%d，最大人数=%d，默认 Pawn=%s，PC=%s，PS=%s，GS=%s"),
		static_cast<int32>(GetNetMode()), MaxStudyPlayers,
		*GetNameSafe(DefaultPawnClass.Get()), *GetNameSafe(PlayerControllerClass.Get()),
		*GetNameSafe(PlayerStateClass.Get()), *GetNameSafe(GS ? GS->GetClass() : nullptr));
}

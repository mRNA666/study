#include "studyMultiplayerGameMode.h"
#include "studyMultiplayerPlayerState.h"
#include "studyGameState.h"
#include "studyPlayerController.h"
#include "studyCharacter.h"
#include "StudyM2HUD.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/OnlineReplStructs.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/World.h"
#include "EngineUtils.h"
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
}

void AstudyMultiplayerGameMode::TickSharedClock(float DeltaSeconds)
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || GS->GetPhase() != EGamePhase::InProgress)
	{
		return;
	}

	GS->AdvanceClockBy(DeltaSeconds);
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
			TEXT("[M2][%s] Server：slot=%d name=%s cash=%d gold=%.1f stash=%.2f bag=%d favor=%d loan=%.1f rights=%d bets=%d rejected=%d ready=%d alive=%d trips=%d profit=%d"),
			Label, Slot, *PS->GetPlayerName(), PS->Cash, PS->GoldGrams, PS->StashedGoldGrams,
			PS->HandicraftBag.Num(), PS->FenceFavor, PS->LoanBalance,
			PS->RightsBoughtToday, PS->RouletteBetsToday, PS->bBuyerRejectedToday ? 1 : 0,
			PS->IsReady() ? 1 : 0, PS->IsAlive() ? 1 : 0, PS->MyTrips, PS->RouletteProfit);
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

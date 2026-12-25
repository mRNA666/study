#include "studyMultiplayerGameMode.h"
#include "studyMultiplayerPlayerState.h"
#include "studyGameState.h"
#include "studyPlayerController.h"
#include "studyCharacter.h"
#include "DigVolume.h"
#include "DropItem.h"
#include "MineGenerator.h"
#include "MineElevator.h"
#include "StudyMineLevel.h"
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

// Existing development smoke routines; separate from production gameplay implementation.
namespace
{
	constexpr int32 MaxSmokePlayers = AstudyGameState::MaxPlayers;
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
		/** 当天首次下矿要等矿洞按需生成 + 本端建网格/碰撞，slot1 真正进入后才继续原有断言。 */
		WaitSlot1EntryForSetup,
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
		OpenSell, WaitOpenSell, ChooseSell, WaitHonestSell, WaitSellResult,
		OpenBankerBorrow, WaitOpenBankerBorrow, ChooseBankerBorrow, WaitBankerBorrowAmount, SubmitBorrowAmount, WaitBorrowResult,
		OpenBankerRepay, WaitOpenBankerRepay, ChooseBankerRepay, WaitBankerRepayAmount, SubmitRepayAmount, WaitRepayResult,
		OpenBuyer, WaitOpenBuyer, ChooseBuyer, WaitHonestBuyer, WaitBuyerResult,
		OpenAppraiser, WaitOpenAppraiser, ChooseAppraiser, WaitAppraiserDone,
		OpenTransfer, ChooseTransfer, ChooseTransferRecipient, SubmitTransferAmount, ConfirmTransfer, WaitTransferResult,
		Done,
		Failed
	};

	/** -M2MineDailySmoke：验证按需生成、同日共享、换日清空后再次按需重建。 */
	enum class EM2MineDailySmokeStep : int32
	{
		WaitPlayers = 0,
		WaitFirstEntry,
		WaitFirstDig,
		WaitDay2Reset,
		WaitSecondEntry,
		Done,
		Failed
	};

	/** -M2LobbySmoke：验证创建房间等待、时钟冻结、四人单独准备后才正式开始。 */
	enum class EM2LobbySmokeStep : int32
	{
		WaitPlayers = 0,
		WaitFrozenClock,
		WaitThreeReady,
		WaitStarted,
		Done,
		Failed
	};
}

void AstudyMultiplayerGameMode::AutoStartWaitingRoomForLegacySmoke()
{
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!HasAuthority() || !GS || GS->GetPhase() != EGamePhase::WaitingToStart)
	{
		return;
	}

	for (APlayerState* PlayerState : GS->PlayerArray)
	{
		if (AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
		{
			PS->SetReadyOnServer(true);
		}
	}
	GS->RefreshReadyPlayerCount();
	UE_LOG(LogTemp, Log, TEXT("[M2Lobby] 旧冒烟兼容：四人到齐，服务器替测试客户端全部准备开局"));
	StartMatchFromWaitingRoom();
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
	Item.AppraisedPurity = 0.5f;
	Item.ItemId = 999;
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
	if (Slot < 0 || Slot >= MaxSmokePlayers)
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
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxSmokePlayers)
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
		for (int32 Slot = 0; Slot < MaxSmokePlayers; ++Slot)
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
	if (Seat < 0 || Seat >= MaxSmokePlayers)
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
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxSmokePlayers)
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
			// PlayerState 的复制频率较低；给所有客户端多留一点时间收到 Zone=Camp 等更新，
			// 避免服务器状态已回营但快照还是上一帧（1.0s 曾出现刚好差 1ms 的时序抖动）。
			M2WorldSmokeSatisfiedAt = Now + 1.8;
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
	if (Seat < 0 || Seat >= MaxSmokePlayers)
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
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxSmokePlayers)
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
		UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] Phase 0 OK：4 个客户端都看到了 223 个已复制矿块、0 洞、0 掉落、无背负"));

		// 仅测试用：把矿石掉率临时设为 100%，让同一轮冒烟稳定产出一块含金矿石，
		// 以便后面的“卸货→卖金”一定有正的金重可验证。正常游戏不改 OreChance。
		for (TActorIterator<ADigVolume> It(GetWorld()); It; ++It)
		{
			It->OreChance = 1.0f;
		}

		// 负例：slot2 在营地发挖矿请求，服务器应因“不在矿洞”拒绝。
		SendM2DigSmokeDig(FindPlayerStateBySlot(2), FVector(-450.f, 0.f, 130.f));

		// 统一为原单人 8 米矿洞后，中心落点到墙面的距离超过 230cm 挖掘射程；
		// 测试把 slot0 向左侧墙移动体验距离（正常游戏由玩家自己走近矿壁）。
		if (APawn* DigPawn = FindPlayerStateBySlot(0) ? FindPlayerStateBySlot(0)->GetPawn() : nullptr)
		{
			DigPawn->SetActorLocation(FVector(-300.f, 6380.f, 130.f), false, nullptr, ETeleportType::TeleportPhysics);
		}

		// 同帧连发两次同方向请求，验证服务器冷却只接受第一下。
		const FVector AimPoint(-440.f, 6380.f, 150.f);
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
			SendM2DigSmokeDig(FindPlayerStateBySlot(0), FVector(-440.f, 6380.f, 150.f));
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
	if (Slot < 0 || Slot >= MaxSmokePlayers)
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

	// 新规则：有现金且从未下注也能准备，并可以取消。
	if (!HandleReadyRequest(PC0, true) || !Slot0->IsReady() || GS->GetReadyPlayerCount() != 1
		|| !HandleReadyRequest(PC0, false) || Slot0->IsReady() || GS->GetReadyPlayerCount() != 0)
	{
		Fail(TEXT("未下注玩家不能正常准备和取消准备"));
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 未下注且持有现金的玩家准备/取消准备 OK"));

	const int32 CashBeforeInvalid = Slot0->Cash;
	if (HandleRouletteBetRequest(PC0, 0, EStudyRouletteColor::Red))
	{
		Fail(TEXT("下注 0 没有被拒"));
		return;
	}
	if (HandleRouletteBetRequest(PC0, CashBeforeInvalid + 1, EStudyRouletteColor::Red))
	{
		Fail(TEXT("超过余额的下注没有被拒"));
		return;
	}
	if (HandleRouletteBetRequest(PC0, 500, static_cast<EStudyRouletteColor>(7)))
	{
		Fail(TEXT("非法颜色没有拒绝"));
		return;
	}
	if (Slot0->Cash != CashBeforeInvalid || Slot0->RouletteBetsToday != 0)
	{
		Fail(TEXT("非法下注改变了现金或下注次数"));
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 负例 OK：0 / 超余额 / 非法颜色都被拒，现金与次数未变"));

	// slot1：现金 6000 -> 下矿扣 4000 剩 2000 -> 20:00 晚归费 2000 扣到 0。
	Slot1->Cash = 6000;
	Slot1->StashedGoldGrams = 0.f;
	// Enter with an empty backpack; synthetic ore is acquired only after leaving the real cab.
	Slot1->CarriedWeightKg = 0.f;
	Slot1->CarriedGoldGrams = 0.f;
	if (!HandleMineActionRequest(PC1, true))
	{
		Fail(TEXT("slot1 下矿请求失败（晚归费用例前置）"));
		return;
	}
	if (!Slot1->IsInMine())
	{
		// 每日共享矿洞现在是当天首次有人下矿才生成：请求已受理并排队。
		// 等它真正完成（扣费、Zone、倒计时都只在完成时写入）后，再继续后面的晚归前置。
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::WaitSlot1EntryForSetup);
		M2DailySmokeDeadline = Now + 30.0;
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] slot1 下矿请求已排队，等待每日矿洞按需生成和客户端网格就绪"));
		return;
	}
	ContinueM2DailySmokeAfterSlot1Entry();
}

void AstudyMultiplayerGameMode::ContinueM2DailySmokeAfterSlot1Entry()
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	auto Fail = [this, Now](const FString& Reason)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2DailySmoke] FAIL：%s（step=%d t=%.2f）"), *Reason, M2DailySmokeStep, Now);
		LogServerSnapshot(TEXT("每日冒烟失败时"));
		M2DailySmokeStep = static_cast<int32>(EM2DailySmokeStep::Failed);
		M2DailySmokeDeadline = 0.0;
	};

	AstudyMultiplayerPlayerState* Slot0 = FindPlayerStateBySlot(0);
	AstudyMultiplayerPlayerState* Slot1 = FindPlayerStateBySlot(1);
	APlayerController* PC1 = Slot1 ? Slot1->GetPlayerController() : nullptr;
	if (!Slot0 || !Slot1 || !PC1)
	{
		Fail(TEXT("slot1 下矿完成后找不到 PlayerState/PlayerController"));
		return;
	}
	if (!Slot1->IsInMine() || Slot1->Cash != 2000 || Slot1->RightsBoughtToday != 1 || Slot1->MyTrips != 1)
	{
		Fail(TEXT("slot1 下矿后现金/次数/Zone 不符合预期"));
		return;
	}
	// The authoritative entry now correctly auto-stashes on overlap. To test carrying ore
	// until 20:00 (not preloading ore in camp), first walk the test pawn outside the actual cab.
	const AMineGenerator* Gen = StudyMineLevel::IsValidMineIndex(Slot1->ActiveMineIndex)
		? SharedMineGenerators[Slot1->ActiveMineIndex].Get() : nullptr;
	AMineElevator* Cab = nullptr;
	if (IsValid(Gen))
	{
		for (TActorIterator<AMineElevator> It(GetWorld()); It; ++It)
		{
			if (It->GetLevel() == Gen->GetLevel()) { Cab = *It; break; }
		}
	}
	APawn* MinerPawn = PC1->GetPawn();
	if (!Cab || !Cab->StashVolume || !MinerPawn) { Fail(TEXT("晚归测试找不到实际矿洞电梯")); return; }
	SendM2MerchantSmokeTeleport(Slot1, Cab->GetActorTransform().TransformPosition(FVector(0.f, 260.f, 140.f)));
	if (Cab->StashVolume->IsOverlappingActor(MinerPawn) || Slot1->GoldGrams > 0.f || Slot1->StashedGoldGrams > 0.f)
	{
		Fail(TEXT("晚归测试尚未走出电梯或存在意外库存")); return;
	}
	Slot1->CarriedWeightKg = 5.f;
	Slot1->CarriedGoldGrams = 25.f;
	Slot1->ForceNetUpdate();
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
	bOk &= Expect(GS->ShelfDay == GS->GetDayIndex() && GS->Shelf.Num() == 8, TEXT("共享货架未正确日更为八件"));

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
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 启用：等待 4 名真人，随后验证自愿下注/20:00晚归/每日重置/第12天锁定"));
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

	if (M2DailySmokeStep >= static_cast<int32>(EM2DailySmokeStep::WaitSlot1EntryForSetup)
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
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxSmokePlayers)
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
	case EM2DailySmokeStep::WaitSlot1EntryForSetup:
	{
		const AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
		if (S1 && S1->IsInMine())
		{
			UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] slot1 已完成首次按需下矿，继续验证晚归/每日重置"));
			ContinueM2DailySmokeAfterSlot1Entry();
		}
		break;
	}
	case EM2DailySmokeStep::WaitFirstBet:
	{
		const AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		if (!S0 || S0->RouletteBetsToday != 1 || S0->Cash != 4500 || S0->RouletteProfit != 500
			|| !S0->bHasRouletteResult || S0->LastRouletteNumber != 1
			|| S0->LastRouletteBetAmount != 500 || S0->LastRouletteBetColor != EStudyRouletteColor::Red
			|| S0->LastRouletteResultColor != EStudyRouletteColor::Red || S0->LastRoulettePayout != 1000)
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
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 第一注 OK：slot0 押红500 -> 开1号红，返还1000，现金4000->4500"));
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
			FailSmoke(TEXT("至少一个客户端看到的首注/结果复制不正确"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] Phase 1 OK：4 个客户端都看到 slot0 现金 4500、下注 1 次、轮盘结果 1号红/返还1000"));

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
		if (!HandleRouletteBetRequest(PC0, 100, EStudyRouletteColor::Black)
			|| !HandleRouletteBetRequest(PC0, 100, EStudyRouletteColor::Red)
			|| S0->RouletteBetsToday != 5 || S0->Cash != 4500 || S0->RouletteProfit != 500)
		{
			FailSmoke(TEXT("未按共同单人规则接受第4/5注和100币下注"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 共同轮盘规则 OK：无每日三注及500最低限制"));

		// 准备第 2 天的断言种子：贷款滚息、买家拒绝标记清零、双数日额度补到 300、20:00 禁卖。
		S0->LoanBalance = 1000.f;
		S0->bBuyerRejectedToday = true;
		GS->BuyerQuotaGrams = 250.f;
		S0->GoldGrams = 2.f;	// 验证 20:00 黑市收摊拒绝卖金，且该库存跨天保留
		S3->Cash = 300; // 现金不足 500 的自愿全押用例。
		// 收工前保留原有赔率、现金不足与零现金用例。
		M2DailySmokeForcedNumber = 0;
		if (!HandleRouletteBetRequest(PC2, 500, EStudyRouletteColor::Green)
			|| S2->Cash != 21500 || S2->RouletteProfit != 17500 || S2->RouletteBetsToday != 1
			|| S2->LastRouletteNumber != 0 || S2->LastRouletteResultColor != EStudyRouletteColor::Green
			|| S2->LastRoulettePayout != 18000)
		{
			FailSmoke(TEXT("slot2 押绿 500 / 开 0 号绿（36 倍）结算不符合预期"));
			return;
		}
		M2DailySmokeForcedNumber = 1;
		if (!HandleRouletteBetRequest(PC3, 300, EStudyRouletteColor::Black)
			|| S3->Cash != 0 || S3->RouletteProfit != -300 || S3->RouletteBetsToday != 1
			|| S3->LastRouletteBetAmount != 300 || S3->LastRoulettePayout != 0
			|| HandleRouletteBetRequest(PC3, 300, EStudyRouletteColor::Red))
		{
			FailSmoke(TEXT("现金不足 500 全押及随后零现金拒绝不符"));
			return;
		}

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
		if (!S1 || S1->IsInMine() || S1->Cash != 0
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

		// 与单人完全一致：20:00 后仍可自愿下注，零现金仍拒绝。
		APlayerController* PC1 = FindPlayerStateBySlot(1)->GetPlayerController();
		M2DailySmokeForcedNumber = 1;
		if (!HandleRouletteBetRequest(PC0, 100, EStudyRouletteColor::Red)
			|| !HandleRouletteBetRequest(PC0, 100, EStudyRouletteColor::Black)
			|| S0->Cash != 4500 || S0->RouletteProfit != 500 || S0->RouletteBetsToday != 7
			|| HandleRouletteBetRequest(PC3, 300, EStudyRouletteColor::Red)
			|| HandleRouletteBetRequest(PC1, 500, EStudyRouletteColor::Red))
		{
			FailSmoke(TEXT("20:00 后自愿下注或零现金校验不符合共同单人规则"));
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
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 20:00 规则 OK：轮盘仍可自愿下注；黑市拒绝卖金未改状态"));

		// 四人直接经准备 RPC 换天，其中 slot1 未下注。
		for (int32 Slot = 0; Slot < MaxSmokePlayers; ++Slot)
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
			FailSmoke(TEXT("至少一个客户端看到的第 2 天重置/轮盘结果复制不正确"));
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
		// slot1 第 2 天现金 0、未实际下注，也可以直接准备。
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

		// 直接跳到第 12 天收工时刻；不注入任何下注状态，四人准备即可锁定并冻结账本。
		GS->SetClock(AstudyGameState::DayEndMinutes, AstudyGameState::TotalDays);
		for (int32 Slot = 0; Slot < MaxSmokePlayers; ++Slot)
		{
			SendM2DailySmokeReady(FindPlayerStateBySlot(Slot), true);
		}
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 测试跳到第 12 天，四人未下注并依次准备，等待终局锁定"));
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
		for (int32 Slot = 0; Slot < MaxSmokePlayers; ++Slot)
		{
			const AstudyMultiplayerPlayerState* PS = FindPlayerStateBySlot(Slot);
			if (!PS || !PS->IsReady() || PS->IsInMine() || !PS->IsAlive())
			{
				return;
			}
		}

		const TArray<FStudyFinalStanding> FrozenRows = GS->GetFinalStandings();
		if (FrozenRows.Num() != MaxSmokePlayers)
		{
			FailSmoke(TEXT("终局未冻结完整四人账本"));
			return;
		}
		TSet<int32> FrozenSeats;
		for (int32 i = 0; i < FrozenRows.Num(); ++i)
		{
			const FStudyFinalStanding& Row = FrozenRows[i];
			const int32 ExpectedRank = (i > 0 && Row.NetAssets == FrozenRows[i - 1].NetAssets) ? FrozenRows[i - 1].Rank : i + 1;
			if (FrozenSeats.Contains(Row.SlotIndex) || Row.Rank != ExpectedRank
				|| Row.NetAssets != Row.Cash + Row.GoldValue + Row.CraftValue - Row.LoanDebt
				|| (i > 0 && Row.NetAssets > FrozenRows[i - 1].NetAssets))
			{
				FailSmoke(TEXT("终局账本的席位、资产或并列名次不正确"));
				return;
			}
			FrozenSeats.Add(Row.SlotIndex);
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

		const TArray<FStudyFinalStanding>& AfterRejectedRequests = GS->GetFinalStandings();
		if (AfterRejectedRequests.Num() != FrozenRows.Num()) { FailSmoke(TEXT("终局账本被改写")); return; }
		for (int32 i = 0; i < FrozenRows.Num(); ++i)
		{
			if (AfterRejectedRequests[i].Rank != FrozenRows[i].Rank || AfterRejectedRequests[i].SlotIndex != FrozenRows[i].SlotIndex
				|| AfterRejectedRequests[i].NetAssets != FrozenRows[i].NetAssets)
			{
				FailSmoke(TEXT("拒绝的交易请求改写了终局账本"));
				return;
			}
		}
		M2DailySmokeForcedNumber = -1;
		LogServerSnapshot(TEXT("第 12 天锁定后"));
		UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] PASS：服务器权威轮盘/自愿下注准备/20:00晚归与收摊/每日重置/第12天不生成第13天并锁定 全部验证通过"));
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
			if (APawn* Pawn = PC->GetPawn())
			{
				Pawn->TeleportTo(Location, Pawn->GetActorRotation(), false, true);
				Pawn->ForceNetUpdate();
			}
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
		&& M2MerchantSmokeStep <= static_cast<int32>(EM2MerchantSmokeStep::WaitTransferResult)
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

	auto FindCurrentCab = [this](const AstudyMultiplayerPlayerState* PS) -> AMineElevator*
	{
		if (!PS || !StudyMineLevel::IsValidMineIndex(PS->ActiveMineIndex)) { return nullptr; }
		const AMineGenerator* Gen = SharedMineGenerators[PS->ActiveMineIndex].Get();
		if (!IsValid(Gen)) { return nullptr; }
		for (TActorIterator<AMineElevator> It(GetWorld()); It; ++It)
		{
			if (It->GetLevel() == Gen->GetLevel()) { return *It; }
		}
		return nullptr;
	};
#define M2_MERCHANT_NEXT(STEP) do { M2MerchantSmokeStep = static_cast<int32>(EM2MerchantSmokeStep::STEP); } while (0)
	switch (static_cast<EM2MerchantSmokeStep>(M2MerchantSmokeStep))
	{
	case EM2MerchantSmokeStep::WaitPlayers:
	{
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxSmokePlayers)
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
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 矿长对话 OK：选“买开采权并下矿” -> 服务器扣 4,000、只传送 slot0 到 Camp 内共享矿洞"));
			// Player spawns in the cab. Step outside the actual open doorway before acquiring a load.
			AMineElevator* Cab = FindCurrentCab(S0);
			if (!Cab || !Cab->StashVolume) { FailSmoke(TEXT("测试未找到实际矿洞电梯")); return; }
			SendM2MerchantSmokeTeleport(S0, Cab->GetActorTransform().TransformPosition(FVector(0.f, 230.f, 140.f)));
			M2MerchantSmokeNextActionTime = Now + 1.0;
			M2_MERCHANT_NEXT(SeedUnloadTeleport);
		}
		return;
	case EM2MerchantSmokeStep::SeedUnloadTeleport:
		if (Now < M2MerchantSmokeNextActionTime)
		{
			return;
		}
		{
			AMineElevator* Cab = FindCurrentCab(S0);
			APlayerController* MinerPC = S0->GetPlayerController();
			APawn* MinerPawn = MinerPC ? MinerPC->GetPawn() : nullptr;
			if (!Cab || !Cab->StashVolume || !MinerPawn || Cab->StashVolume->IsOverlappingActor(MinerPawn))
			{
				FailSmoke(TEXT("测试玩家仍未走出卸货体积")); return;
			}
			S0->CarriedWeightKg = 5.f;
			S0->CarriedGoldGrams = 12.f;
			SendM2MerchantSmokeTeleport(S0, Cab->GetActorTransform().TransformPosition(FVector(0.f, 0.f, 140.f)));
		}
		M2MerchantSmokeNextActionTime = Now + 1.2;
		M2_MERCHANT_NEXT(WaitUnloadZone);
		return;
	case EM2MerchantSmokeStep::WaitUnloadZone:
		if (Now < M2MerchantSmokeNextActionTime)
		{
			return;
		}
		if (S0->IsInMine() && S0->CarriedWeightKg <= 0.001f && S0->CarriedGoldGrams <= 0.001f
			&& FMath::IsNearlyEqual(S0->StashedGoldGrams, 12.f, 0.01f) && S0->GoldGrams <= 0.001f)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 矿洞卸货区 OK：slot0 在矿洞入口红框触发 RequestUnload -> 背负清零，12g 只进暂存（库存仍 0）"));
			SendM2WorldMineAction(S0, false);
			M2MerchantSmokeNextActionTime = Now + 0.8;
			M2_MERCHANT_NEXT(WaitBackCamp);
		}
		return;
	case EM2MerchantSmokeStep::WaitBackCamp:
		if (Now < M2MerchantSmokeNextActionTime || S0->IsInMine()) { return; }
		if (S0->CarriedWeightKg > 0.001f || S0->StashedGoldGrams > 0.001f
			|| !FMath::IsNearlyEqual(S0->GoldGrams, 12.f, 0.01f))
		{
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 回营结算 OK：矿洞暂存的 12g 在回到营地后并入库存黄金（GoldGrams=12，暂存清零）"));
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
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 床对话 OK：slot0 未下注，选项 0 让其准备成功"));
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
		SendM2MerchantSmokeChoose(S1, 0); // 同单人：先选择“押一注”。
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(SubmitRouletteAmount);
		return;
	case EM2MerchantSmokeStep::SubmitRouletteAmount:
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
			&& S1->LastRouletteNumber == 1 && S1->LastRoulettePayout == 1000)
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 轮盘对话 OK：押一注 -> 数字页提交 500 -> 颜色页选押红 -> 服务器开 1 号红，现金 4000->4500"));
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
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(ChooseSell);
		return;
	case EM2MerchantSmokeStep::ChooseSell:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S2, 0); // 老老实实卖
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(WaitHonestSell);
		return;
	case EM2MerchantSmokeStep::WaitHonestSell:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S2, 0); // 卖出全部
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
			if (GS->Shelf.Num() != 8 || GS->Shelf[0].bSold)
			{
				FailSmoke(TEXT("当日共享货架缺少可购工艺品")); return;
			}
			const int32 ItemId = GS->Shelf[0].Item.ItemId;
			S0->Cash = GS->Shelf[0].Item.Price + 500;
			APlayerController* BuyerPC = S0->GetPlayerController();
			if (!HandleM2EconomyTradeRequest(BuyerPC, nullptr, EStudyTradeAction::BuyCraft, 0.f, 0.f, ItemId, GS->ShelfDay, true)
				|| !GS->Shelf[0].bSold || S0->HandicraftBag.Num() != 1 || S0->Cash != 500
				|| HandleM2EconomyTradeRequest(BuyerPC, nullptr, EStudyTradeAction::BuyCraft, 0.f, 0.f, ItemId, GS->ShelfDay, true))
			{
				FailSmoke(TEXT("货架购入或防二次销售校验失败")); return;
			}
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
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(ChooseBuyer);
		return;
	case EM2MerchantSmokeStep::ChooseBuyer:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S3, 0);
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(WaitHonestBuyer);
		return;
	case EM2MerchantSmokeStep::WaitHonestBuyer:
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
		if (S0->HandicraftBag.Num() != 1 || !S0->HandicraftBag[0].bAppraised
			|| S0->Cash != 0 || !FMath::IsNearlyEqual(S0->HandicraftBag[0].AppraisedPurity, S0->HandicraftBag[0].RealPurity)) { return; }
		// Actual transfer service guards, then use the real 20:00 bank UI/RPC flow.
		{
			APlayerController* SenderPC = S3->GetPlayerController();
			APawn* BankPawn = SenderPC ? SenderPC->GetPawn() : nullptr;
			AMerchant* BankActor = nullptr;
			for (TActorIterator<AMerchant> It(GetWorld()); It; ++It)
			{
				if (It->Kind == EMerchantKind::Banker && It->GetLevel() == GetWorld()->PersistentLevel && !It->IsHidden()) { BankActor = *It; break; }
			}
			if (!BankPawn || !BankActor || S3->Cash != 14000 || S1->Cash != 4500)
			{
				FailSmoke(TEXT("转账测试没有有效柜台或余额")); return;
			}
			const FVector Near = BankActor->GetActorLocation() + FVector(0.f, 100.f, 70.f);
			BankPawn->SetActorLocation(Near + FVector(6500.f, 0.f, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
			if (HandleBankTransferRequest(SenderPC, BankActor, S1, 1, 1))
			{
				FailSmoke(TEXT("远程银行转账未被拒绝")); return;
			}
			BankPawn->SetActorLocation(Near, false, nullptr, ETeleportType::TeleportPhysics);
			if (HandleBankTransferRequest(SenderPC, BankActor, S3, 3, 1)
				|| HandleBankTransferRequest(SenderPC, BankActor, S1, 0, 1)
				|| HandleBankTransferRequest(SenderPC, BankActor, S1, 1, 0)
				|| HandleBankTransferRequest(SenderPC, BankActor, S1, 1, -1)
				|| HandleBankTransferRequest(SenderPC, BankActor, S1, 1, 14001))
			{
				FailSmoke(TEXT("自己/错座位/非正整数/超额转账未被拒绝")); return;
			}
			S1->Cash = MAX_int32;
			const bool bOverflowAccepted = HandleBankTransferRequest(SenderPC, BankActor, S1, 1, 1);
			S1->Cash = 4500;
			if (bOverflowAccepted || S3->Cash != 14000 || S1->Cash != 4500)
			{
				FailSmoke(TEXT("转账拒绝或收款溢出保护破坏余额")); return;
			}
			GS->SetClock(AstudyGameState::DayEndMinutes, 2);
			if (HandleBorrowLoanRequest(SenderPC, 100) || HandleRepayLoanRequest(SenderPC, 100))
			{
				FailSmoke(TEXT("20点后银行仍接受普通贷款/还款")); return;
			}
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] 银行非法请求/溢出/收工后借还拒绝 OK；开始实际转账 UI"));
			M2MerchantSmokeNextActionTime = Now + 1.5;
			M2MerchantSmokeDeadline = Now + 30.0;
			M2_MERCHANT_NEXT(OpenTransfer);
		}
		return;
	case EM2MerchantSmokeStep::OpenTransfer:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeOpen(S3, static_cast<uint8>(EMerchantKind::Banker));
		M2MerchantSmokeNextActionTime = Now + 0.7;
		M2_MERCHANT_NEXT(ChooseTransfer);
		return;
	case EM2MerchantSmokeStep::ChooseTransfer:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S3, 0); // after 20:00: Transfer, Leave
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(ChooseTransferRecipient);
		return;
	case EM2MerchantSmokeStep::ChooseTransferRecipient:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S3, 1); // recipient order slots 0, 1, 2
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(SubmitTransferAmount);
		return;
	case EM2MerchantSmokeStep::SubmitTransferAmount:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeNumber(S3, 321.f);
		M2MerchantSmokeNextActionTime = Now + 0.5;
		M2_MERCHANT_NEXT(ConfirmTransfer);
		return;
	case EM2MerchantSmokeStep::ConfirmTransfer:
		if (Now < M2MerchantSmokeNextActionTime) { return; }
		SendM2MerchantSmokeChoose(S3, 0);
		M2_MERCHANT_NEXT(WaitTransferResult);
		return;
	case EM2MerchantSmokeStep::WaitTransferResult:
		if (S3->Cash != 13679 || S1->Cash != 4821) { return; }
		M2DailySmokeForcedNumber = -1;
		LogServerSnapshot(TEXT("商人及转账冒烟通过"));
		UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] PASS：Camp 商人对话/选项/数字输入/卸货区 -> Server RPC -> 权威结算全链路（矿长/床/卸货区/轮盘/黑市/借还/正规买家/鉴宝/20:00后321币零手续费转账）"));
		M2MerchantSmokeStep = static_cast<int32>(EM2MerchantSmokeStep::Done);
		return;
	default:
		return;
	}
#undef M2_MERCHANT_NEXT
#endif
}

void AstudyMultiplayerGameMode::TickM2LobbySmoke(double Now)
{
#if !UE_BUILD_SHIPPING
	if (!bM2LobbySmokeStarted)
	{
		bM2LobbySmokeStarted = true;
		M2LobbySmokeStep = static_cast<int32>(EM2LobbySmokeStep::WaitPlayers);
		UE_LOG(LogTemp, Log, TEXT("[M2LobbySmoke] 启用：验证创建房间后时钟冻结、前3人准备仍不开始、第4人准备才重置到第1天08:00正式开始"));
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS)
	{
		return;
	}
	auto FailSmoke = [this, Now](const FString& Reason)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2LobbySmoke] FAIL：%s（step=%d t=%.2f）"), *Reason, M2LobbySmokeStep, Now);
		M2LobbySmokeStep = static_cast<int32>(EM2LobbySmokeStep::Failed);
		M2LobbySmokeDeadline = 0.0;
	};
	if (M2LobbySmokeStep >= static_cast<int32>(EM2LobbySmokeStep::WaitFrozenClock)
		&& M2LobbySmokeStep <= static_cast<int32>(EM2LobbySmokeStep::WaitStarted)
		&& Now > M2LobbySmokeDeadline)
	{
		FailSmoke(TEXT("等待四人到齐/准备/开局超时"));
		return;
	}

	switch (static_cast<EM2LobbySmokeStep>(M2LobbySmokeStep))
	{
	case EM2LobbySmokeStep::WaitPlayers:
	{
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxSmokePlayers)
		{
			return;
		}
		if (M2LobbySmokeClockStartTime <= 0.0)
		{
			M2LobbySmokeClockStartTime = Now;
			M2LobbySmokeClockBefore = GS->GetClockMinutes();
			M2LobbySmokeStep = static_cast<int32>(EM2LobbySmokeStep::WaitFrozenClock);
			M2LobbySmokeDeadline = Now + 15.0;
			UE_LOG(LogTemp, Log, TEXT("[M2LobbySmoke] 四人已连入等待大厅：Phase=%d 第%d天 Clock=%.2f Ready=%d/4（先观察2秒）"),
				static_cast<int32>(GS->GetPhase()), GS->GetDayIndex(), M2LobbySmokeClockBefore, GS->GetReadyPlayerCount());
		}
		break;
	}
	case EM2LobbySmokeStep::WaitFrozenClock:
	{
		if (GS->GetPhase() != EGamePhase::WaitingToStart || GS->GetReadyPlayerCount() != 0
			|| GS->GetDayIndex() != 1 || !FMath::IsNearlyEqual(GS->GetClockMinutes(), 480.f, 0.001f)
			|| GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex) != INDEX_NONE)
		{
			// The current mine system is lazy: waiting rooms must not generate a mine.
			FailSmoke(FString::Printf(TEXT("等待大厅状态异常：Phase=%d Day=%d Clock=%.2f Ready=%d MineVolumes=%d"),
				static_cast<int32>(GS->GetPhase()), GS->GetDayIndex(), GS->GetClockMinutes(),
				GS->GetReadyPlayerCount(), GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex)));
			return;
		}
		if (Now - M2LobbySmokeClockStartTime < 2.0)
		{
			return;
		}

		AstudyPlayerController* PC0 = Cast<AstudyPlayerController>(FindPlayerStateBySlot(0) ? FindPlayerStateBySlot(0)->GetPlayerController() : nullptr);
		if (!PC0 || HandleMineActionRequest(PC0, true) || HandleRouletteBetRequest(PC0, 500, EStudyRouletteColor::Red)
			|| GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex) != INDEX_NONE)
		{
			FailSmoke(TEXT("等待大厅冻结期间仍接受了采矿权购买/轮盘下注"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2LobbySmoke] 等待大厅 OK：2秒内时钟保持第1天08:00不动，玩法和矿洞均未启动"));

		for (int32 Slot = 0; Slot < 3; ++Slot)
		{
			SendM2DailySmokeReady(FindPlayerStateBySlot(Slot), true);
		}
		M2LobbySmokeStep = static_cast<int32>(EM2LobbySmokeStep::WaitThreeReady);
		M2LobbySmokeDeadline = Now + 15.0;
		break;
	}
	case EM2LobbySmokeStep::WaitThreeReady:
	{
		if (GS->GetReadyPlayerCount() != 3)
		{
			return;
		}
		if (GS->GetPhase() != EGamePhase::WaitingToStart
			|| !FMath::IsNearlyEqual(GS->GetClockMinutes(), 480.f, 0.001f))
		{
			FailSmoke(TEXT("只有3人准备时房间却提前开始或时钟走了"));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2LobbySmoke] 3/4 已准备：仍为 WaitingToStart，第1天08:00没有变化；发送第4人的准备请求"));
		SendM2DailySmokeReady(FindPlayerStateBySlot(3), true);
		M2LobbySmokeStep = static_cast<int32>(EM2LobbySmokeStep::WaitStarted);
		M2LobbySmokeDeadline = Now + 15.0;
		break;
	}
	case EM2LobbySmokeStep::WaitStarted:
	{
		if (GS->GetPhase() != EGamePhase::InProgress)
		{
			return;
		}
		if (GS->GetDayIndex() != 1 || GS->GetReadyPlayerCount() != 0
			|| GS->GetClockMinutes() < 480.f || GS->GetClockMinutes() > 486.f)
		{
			FailSmoke(TEXT("四人准备后不是从第1天08:00开始，或准备数没有清零"));
			return;
		}
		for (int32 Slot = 0; Slot < MaxSmokePlayers; ++Slot)
		{
			const AstudyMultiplayerPlayerState* PS = FindPlayerStateBySlot(Slot);
			if (!PS || PS->IsReady() || PS->Cash != 4000 || PS->RightsBoughtToday != 0
				|| PS->MyTrips != 0 || PS->IsInMine())
			{
				FailSmoke(FString::Printf(TEXT("正式开始重置后 slot%d 的初始状态不正确"), Slot));
				return;
			}
		}
		UE_LOG(LogTemp, Log,
			TEXT("[M2LobbySmoke] PASS：4人准备前时钟冻结在480(08:00)；3/4不提前开局；第4人准备后重置到第1天08:00、Ready=0、现金4000、次数0，Phase=InProgress并开始计时（当前%.2f）"),
			GS->GetClockMinutes());
		M2LobbySmokeStep = static_cast<int32>(EM2LobbySmokeStep::Done);
		M2LobbySmokeDeadline = 0.0;
		break;
	}
	case EM2LobbySmokeStep::Done:
	case EM2LobbySmokeStep::Failed:
	default:
		break;
	}
#endif
}

void AstudyMultiplayerGameMode::TickM2MineDailySmoke(double Now)
{
#if !UE_BUILD_SHIPPING
	if (!bM2MineDailySmokeStarted)
	{
		bM2MineDailySmokeStarted = true;
		M2MineDailySmokeStep = static_cast<int32>(EM2MineDailySmokeStep::WaitPlayers);
		UE_LOG(LogTemp, Log, TEXT("[M2MineSmoke] 启用：验证加入房间预加载矿洞、同一天共用、换日重新预加载"));
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS)
	{
		return;
	}

	auto CountMineActors = [this](int32& OutGenerators, int32& OutVolumes, int32& OutHoles, int32& OutDrops)
	{
		OutGenerators = 0;
		OutVolumes = 0;
		OutHoles = 0;
		OutDrops = 0;
		for (TActorIterator<AMineGenerator> It(GetWorld()); It; ++It)
		{
			if (IsValid(*It) && !It->IsActorBeingDestroyed()) { ++OutGenerators; }
		}
		for (TActorIterator<ADigVolume> It(GetWorld()); It; ++It)
		{
			if (IsValid(*It) && !It->IsActorBeingDestroyed())
			{
				++OutVolumes;
				OutHoles += It->DigHoles.Num();
			}
		}
		for (TActorIterator<ADropItem> It(GetWorld()); It; ++It)
		{
			if (IsValid(*It) && !It->IsActorBeingDestroyed()) { ++OutDrops; }
		}
	};

	auto FailSmoke = [this, Now](const FString& Reason)
	{
		UE_LOG(LogTemp, Error, TEXT("[M2MineSmoke] FAIL：%s（step=%d t=%.2f）"), *Reason, M2MineDailySmokeStep, Now);
		M2MineDailySmokeStep = static_cast<int32>(EM2MineDailySmokeStep::Failed);
		M2MineDailySmokeDeadline = 0.0;
	};

	if (M2MineDailySmokeStep >= static_cast<int32>(EM2MineDailySmokeStep::WaitFirstEntry)
		&& M2MineDailySmokeStep <= static_cast<int32>(EM2MineDailySmokeStep::WaitSecondEntry)
		&& Now > M2MineDailySmokeDeadline)
	{
		FailSmoke(TEXT("等待按需生成/挖矿/换日重置/次日重建超时"));
		return;
	}

	int32 Generators = 0, Volumes = 0, Holes = 0, Drops = 0;
	CountMineActors(Generators, Volumes, Holes, Drops);

	switch (static_cast<EM2MineDailySmokeStep>(M2MineDailySmokeStep))
	{
	case EM2MineDailySmokeStep::WaitPlayers:
	{
		if (!HasFourValidPlayers() || GetNumPlayers() != MaxSmokePlayers)
		{
			M2MineDailySmokeSatisfiedAt = -1.0;
			return;
		}
		if (M2MineDailySmokeSatisfiedAt < 0.0)
		{
			M2MineDailySmokeSatisfiedAt = Now + 2.0;
			return;
		}
		if (Now < M2MineDailySmokeSatisfiedAt)
		{
			return;
		}
		if (GS->GetDayIndex() != 1 || GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex) != 223
			|| Generators != 1 || Volumes != 223 || Holes != 0 || Drops != 0)
		{
			FailSmoke(FString::Printf(TEXT("四人在营地等待时矿洞未正确预加载：Generators=%d Volumes=%d Holes=%d Drops=%d Expected=%d"),
				Generators, Volumes, Holes, Drops, GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex)));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2MineSmoke] 初始 OK：四人都已连入营地，矿洞预加载完成（223 块、无洞、无掉落）"));

		AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
		if (!S0 || !S1)
		{
			FailSmoke(TEXT("找不到 slot0/slot1"));
			return;
		}
		// 两人都通过真实客户端 Server RPC 请求下矿，验证同一天进入同一座共享矿洞。
		SendM2WorldMineAction(S0, true);
		SendM2WorldMineAction(S1, true);
		M2MineDailySmokeStep = static_cast<int32>(EM2MineDailySmokeStep::WaitFirstEntry);
		M2MineDailySmokeDeadline = Now + 35.0;
		M2MineDailySmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2MineDailySmokeStep::WaitFirstEntry:
	{
		AstudyMultiplayerPlayerState* S0 = FindPlayerStateBySlot(0);
		AstudyMultiplayerPlayerState* S1 = FindPlayerStateBySlot(1);
		if (!S0 || !S1 || !S0->IsInMine() || !S1->IsInMine())
		{
			return;
		}
		if (Generators != 1 || Volumes != 223 || Holes != 0 || Drops != 0
			|| !IsValid(SharedMineGenerators[StudyMineLevel::SandstoneIndex]) || GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex) != 223)
		{
			FailSmoke(FString::Printf(TEXT("首次按需下矿后矿洞不完整：Gen=%d Vol=%d Holes=%d Drops=%d Expected=%d"),
				Generators, Volumes, Holes, Drops, GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex)));
			return;
		}
		M2MineDailySmokeFirstRevision = GS->M2MineRevision;
		M2MineDailySmokeFirstGenerator = SharedMineGenerators[StudyMineLevel::SandstoneIndex];
		UE_LOG(LogTemp, Log,
			TEXT("[M2MineSmoke] 按需生成/同日共享 OK：slot0 与 slot1 都进入同一座矿洞（唯一生成器，223 块满矿，版本=%d），此前营地等待时已预加载"),
			M2MineDailySmokeFirstRevision);

		// 和采矿冒烟相同：站到新 8 米矿洞的左侧墙前再挖，230cm 射程才够得着。
		if (APawn* DigPawn = S0->GetPawn())
		{
			DigPawn->SetActorLocation(FVector(-300.f, 6380.f, 130.f), false, nullptr, ETeleportType::TeleportPhysics);
		}
		SendM2DigSmokeDig(S0, FVector(-440.f, 6380.f, 150.f));
		M2MineDailySmokeStep = static_cast<int32>(EM2MineDailySmokeStep::WaitFirstDig);
		M2MineDailySmokeDeadline = Now + 30.0;
		break;
	}
	case EM2MineDailySmokeStep::WaitFirstDig:
	{
		if (Holes <= 0 || Drops <= 0)
		{
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2MineSmoke] 第一天挖矿 OK：共享矿洞已产生 %d 个洞、%d 个掉落（用于验证次日是否清空）"), Holes, Drops);
		for (int32 Slot = 0; Slot < MaxSmokePlayers; ++Slot)
		{
			if (AstudyMultiplayerPlayerState* PS = FindPlayerStateBySlot(Slot))
			{
				SendM2DailySmokeReady(PS, true);
			}
		}
		M2MineDailySmokeStep = static_cast<int32>(EM2MineDailySmokeStep::WaitDay2Reset);
		M2MineDailySmokeDeadline = Now + 30.0;
		M2MineDailySmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2MineDailySmokeStep::WaitDay2Reset:
	{
		if (GS->GetDayIndex() != 2 || GS->GetReadyPlayerCount() != 0)
		{
			return;
		}
		for (int32 Slot = 0; Slot < MaxSmokePlayers; ++Slot)
		{
			const AstudyMultiplayerPlayerState* PS = FindPlayerStateBySlot(Slot);
			if (!PS || PS->IsInMine() || PS->IsReady())
			{
				return;
			}
		}
		if (M2MineDailySmokeSatisfiedAt < 0.0)
		{
			// 给 Destroy()/网络销毁一个缓冲，确认旧的矿体/掉落确实都清掉了。
			M2MineDailySmokeSatisfiedAt = Now + 0.6;
			return;
		}
		if (Now < M2MineDailySmokeSatisfiedAt)
		{
			return;
		}
		if (Generators != 1 || Volumes != 223 || Holes != 0 || Drops != 0 || GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex) != 223 || GS->M2MineRevision <= M2MineDailySmokeFirstRevision || M2MineDailySmokeFirstGenerator.Get() == SharedMineGenerators[StudyMineLevel::SandstoneIndex].Get())
		{
			FailSmoke(FString::Printf(TEXT("第 2 天重置不干净：Gen=%d Vol=%d Holes=%d Drops=%d Expected=%d"),
				Generators, Volumes, Holes, Drops, GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex)));
			return;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2MineSmoke] 每日重置 OK：进入第 2 天后旧矿洞已销毁且新满矿预加载完成（Expected=223）"));

		AstudyMultiplayerPlayerState* S2 = FindPlayerStateBySlot(2);
		if (!S2 || S2->Cash < AstudyGameState::MineRightPrice)
		{
			FailSmoke(TEXT("第 2 天找不到有足够现金下矿的 slot2"));
			return;
		}
		SendM2WorldMineAction(S2, true);
		M2MineDailySmokeStep = static_cast<int32>(EM2MineDailySmokeStep::WaitSecondEntry);
		M2MineDailySmokeDeadline = Now + 35.0;
		M2MineDailySmokeSatisfiedAt = -1.0;
		break;
	}
	case EM2MineDailySmokeStep::WaitSecondEntry:
	{
		const AstudyMultiplayerPlayerState* S2 = FindPlayerStateBySlot(2);
		if (!S2 || !S2->IsInMine())
		{
			return;
		}
		if (M2MineDailySmokeSatisfiedAt < 0.0)
		{
			M2MineDailySmokeSatisfiedAt = Now + 0.5;
			return;
		}
		if (Now < M2MineDailySmokeSatisfiedAt)
		{
			return;
		}
		if (Generators != 1 || Volumes != 223 || Holes != 0 || Drops != 0
			|| GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex) != 223
			|| GS->M2MineRevision <= M2MineDailySmokeFirstRevision
			|| M2MineDailySmokeFirstGenerator.Get() == SharedMineGenerators[StudyMineLevel::SandstoneIndex].Get())
		{
			FailSmoke(FString::Printf(TEXT("第 2 天首次下矿未生成全新矿洞：Gen=%d Vol=%d Holes=%d Drops=%d Expected=%d Rev=%d(旧=%d)"),
				Generators, Volumes, Holes, Drops, GS->GetM2MineVolumeCount(StudyMineLevel::SandstoneIndex),
				GS->M2MineRevision, M2MineDailySmokeFirstRevision));
			return;
		}
		UE_LOG(LogTemp, Log,
			TEXT("[M2MineSmoke] PASS：第 2 天换日时已预加载全新的 223 块满矿（洞 0、掉落 0，新生成器/新版本=%d）；每日共享矿洞状态刷新通过"),
			GS->M2MineRevision);
		M2MineDailySmokeStep = static_cast<int32>(EM2MineDailySmokeStep::Done);
		M2MineDailySmokeDeadline = 0.0;
		break;
	}
	case EM2MineDailySmokeStep::Done:
	case EM2MineDailySmokeStep::Failed:
	default:
		break;
	}
#endif
}

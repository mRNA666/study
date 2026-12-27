#include "studyMultiplayerGameMode.h"
#include "studyPlayerController.h"

#include "studyCharacter.h"
#include "studyGameState.h"
#include "studyGameInstance.h"
#include "studyMultiplayerPlayerState.h"
#include "Merchant.h"
#include "StudyMineLevel.h"
#include "StudyMerchantDialog.h"
#include "BagHUD.h"
#include "Engine/World.h"
#include "Engine/NetConnection.h"

namespace
{
	bool IsRoomParticipant(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* PS)
	{
		if (!GS || !IsValid(PS) || !PS->IsAlive() || PS->IsABot() || PS->IsInactive()
			|| !PS->bConnectedToRoom || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= AstudyGameState::MaxPlayers)
		{
			return false;
		}
		// A disconnected/replaced PlayerState is not a valid target, even if an old seat
		// number or network object reference is retained in a client's dialog.
		for (const APlayerState* Entry : GS->PlayerArray)
		{
			if (Entry == PS) { return true; }
		}
		return false;
	}

	bool CanUseTransferCounter(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* PS)
	{
		// The transfer counter remains open at 20:00. Terminal and day-transition
		// phases are intentionally excluded, regardless of the clock value.
		return IsRoomParticipant(GS, PS) && GS->GetPhase() == EGamePhase::InProgress && !PS->IsInMine();
	}

	bool IsOtherPayee(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* Sender,
		const AstudyMultiplayerPlayerState* Recipient, int32 ExpectedSlot)
	{
		return Sender && Recipient != Sender && IsRoomParticipant(GS, Recipient)
			&& Recipient->GetSlotIndex() == ExpectedSlot
			&& Sender->GetSlotIndex() != ExpectedSlot;
	}

	AstudyPlayerController* CurrentConnectedController(const AstudyMultiplayerPlayerState* PS)
	{
		AstudyPlayerController* PC = PS ? Cast<AstudyPlayerController>(PS->GetPlayerController()) : nullptr;
		if (!IsValid(PC) || PC->IsActorBeingDestroyed() || PC->GetPlayerState<AstudyMultiplayerPlayerState>() != PS)
		{
			return nullptr;
		}
		// Listen host has no NetConnection; remote players must have an open one.
		if (!PC->IsLocalController())
		{
			const UNetConnection* Connection = PC->GetNetConnection();
			if (!Connection || Connection->GetConnectionState() != USOCK_Open) { return nullptr; }
		}
		return PC;
	}

	bool IsAtCampCounter(UWorld* World, APawn* Pawn, AMerchant* Banker, EMerchantKind ExpectedKind)
	{
		if (!World || !IsValid(Pawn) || !IsValid(Banker) || Banker->GetWorld() != World
			|| Banker->GetLevel() != World->PersistentLevel || Banker->Kind != ExpectedKind
			|| Banker->IsHidden())
		{
			return false;
		}
		const FBox Bounds = Banker->GetComponentsBoundingBox(true);
		return Bounds.IsValid && Bounds.ComputeSquaredDistanceToPoint(Pawn->GetActorLocation())
			<= FMath::Square(AMerchant::NpcInteractionReachCm);
	}

	FString TransferPlayerLabel(const AstudyMultiplayerPlayerState* PS)
	{
		if (!PS) { return TEXT("玩家"); }
		const int32 Seat = PS->GetSlotIndex() + 1;
		const FString Name = PS->GetPlayerName().IsEmpty()
			? FString::Printf(TEXT("玩家%d"), Seat) : PS->GetPlayerName();
		return FString::Printf(TEXT("%s（%d号位）"), *Name, Seat);
	}

	FString WithTransferWarning(FString Body, const FString& Warning)
	{
		if (!Warning.IsEmpty()) { Body = Warning + TEXT("\n\n") + Body; }
		return Body;
	}
}

bool AstudyMultiplayerGameMode::HandleBankTransferRequest(APlayerController* Requester, AMerchant* Banker,
	AstudyMultiplayerPlayerState* Recipient, int32 RecipientSlot, int32 Amount)
{
	if (!HasAuthority() || !IsValid(Requester)) { return false; }

	AstudyPlayerController* SenderPC = Cast<AstudyPlayerController>(Requester);
	if (!SenderPC) { return false; }
	auto Reject = [SenderPC](const FString& Reason)
	{
		SenderPC->ClientM2Message(TEXT("银行行长"), Reason);
		return false;
	};

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* Sender = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!CanUseTransferCounter(GS, Sender) || CurrentConnectedController(Sender) != SenderPC
		|| FindPlayerStateBySlot(Sender->GetSlotIndex()) != Sender)
	{
		return Reject(TEXT("现在不能办理转账。请在对局进行中回营地办理。"));
	}

	// Requesting the RPC directly must not grant a remote banking service.
	// Proximity is checked on the server against the existing Banker actor and pawn.
	if (!IsAtCampCounter(GetWorld(), Requester->GetPawn(), Banker, EMerchantKind::BankManager))
	{
		return Reject(TEXT("请靠近营地银行行长柜台后办理转账。"));
	}

	if (!IsOtherPayee(GS, Sender, Recipient, RecipientSlot)
		|| FindPlayerStateBySlot(RecipientSlot) != Recipient)
	{
		return Reject(TEXT("收款人无效、已离场或不能向自己转账，请重新选择。"));
	}
	AstudyPlayerController* RecipientPC = CurrentConnectedController(Recipient);
	if (!RecipientPC || RecipientPC == SenderPC)
	{
		return Reject(TEXT("收款人已断开连接，请等他重新进入房间后办理。"));
	}
	if (Amount <= 0)
	{
		return Reject(TEXT("转账金额必须是正整数。"));
	}
	if (Sender->Cash < Amount)
	{
		return Reject(TEXT("你的现金余额不足，本次未扣款。"));
	}

	// Both balances are checked before either is mutated. The authoritative game
	// thread performs this cash-only transfer atomically, without any fee/tax.
	const int64 ReceiverAfter = static_cast<int64>(Recipient->Cash) + static_cast<int64>(Amount);
	if (Recipient->Cash < 0 || ReceiverAfter > static_cast<int64>(MAX_int32))
	{
		return Reject(TEXT("收款账户余额已达可记账上限，请减少转账金额。"));
	}

	const FString SenderLabel = TransferPlayerLabel(Sender);
	const FString RecipientLabel = TransferPlayerLabel(Recipient);
	Sender->Cash -= Amount;
	Recipient->Cash = static_cast<int32>(ReceiverAfter);
	Sender->ForceNetUpdate();
	Recipient->ForceNetUpdate();

	AddM2DailyEvent(Sender, FString::Printf(TEXT("通过银行转给%s %d 币（手续费 0）"), *RecipientLabel, Amount));
	AddM2DailyEvent(Recipient, FString::Printf(TEXT("收到%s转账 %d 币"), *SenderLabel, Amount));
	UE_LOG(LogTemp, Log, TEXT("[M2Bank] Transfer OK: %s -> %s amount=%d fee=0"),
		*SenderLabel, *RecipientLabel, Amount);
	SenderPC->ClientM2Message(TEXT("银行行长"), FString::Printf(
		TEXT("已向%s转账 %d 币。\n手续费 0 币，对方已即时到账，不可撤回。\n你的现金余额：%d 币。"),
		*RecipientLabel, Amount, Sender->Cash));
	// Sender uses the normal result dialog. The receiving player's own activity
	// must not be interrupted (e.g. while mining or submitting another order).
	RecipientPC->ClientM2BankTransferReceipt(FString::Printf(
		TEXT("收到%s转账 %d 币，已即时计入你的现金余额。"), *SenderLabel, Amount));
	return true;
}

void AstudyPlayerController::ServerRequestBankTransfer_Implementation(AMerchant* Banker,
	AstudyMultiplayerPlayerState* Recipient, int32 RecipientSlot, int32 Amount)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleBankTransferRequest(this, Banker, Recipient, RecipientSlot, Amount);
	}
}

void AstudyPlayerController::ResetM2BankTransferState()
{
	M2BankTransferMenuIndex = INDEX_NONE;
	M2TransferCandidates.Reset();
	M2TransferRecipient.Reset();
	M2TransferRecipientSlot = INDEX_NONE;
	M2TransferAmount = 0;
}

void AstudyPlayerController::OpenM2BankTransferPage(EStudyM2DialogPage Page, const FString& Warning)
{
	UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* Sender = GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyCharacter* BankCharacter = Cast<AstudyCharacter>(GetPawn());
	AMerchant* Banker = M2DialogMerchant.Get();
	if (!BankCharacter || !IsValid(Banker) || !Banker->IsBankManager() || !CanUseTransferCounter(GS, Sender))
	{
		ShowM2Message(TEXT("银行行长"), TEXT("现在不能办理转账。请在对局进行中回营地办理。"));
		return;
	}

	const FString Title = TEXT("银行行长 · 转账");
	M2DialogPage = Page;
	auto OpenOptions = [BankCharacter, Banker, &Title, &Warning](const FString& Body, const TArray<FString>& Options)
	{
		BankCharacter->SetDialogNumberEnabled(0.f);
		BankCharacter->SetDialogNumberEnabled2(0.f);
		BankCharacter->OpenOptionDialog(Title, WithTransferWarning(Body, Warning), Options);
		BankCharacter->SetDialogMerchant(Banker);
	};

	if (Page == EStudyM2DialogPage::BankerTransferRecipient)
	{
		M2TransferRecipient.Reset();
		M2TransferRecipientSlot = INDEX_NONE;
		M2TransferAmount = 0;
		M2TransferCandidates.Reset();
		TArray<FString> Options;

		// Freeze index-to-player mapping at the time of rendering. Do not re-index
		// a stale array when someone disconnects before the user clicks a button.
		// Slot order gives an unambiguous display even when nicknames are shared.
		for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
		{
			for (APlayerState* Entry : GS->PlayerArray)
			{
				AstudyMultiplayerPlayerState* Payee = Cast<AstudyMultiplayerPlayerState>(Entry);
				if (IsOtherPayee(GS, Sender, Payee, Slot))
				{
					M2TransferCandidates.Add(Payee);
					Options.Add(TransferPlayerLabel(Payee));
					break;
				}
			}
		}

		if (M2TransferCandidates.IsEmpty())
		{
			OpenOptions(TEXT("当前没有其他可收款的在线玩家。"), { TEXT("返回") });
			return;
		}
		Options.Add(TEXT("返回"));
		OpenOptions(FString::Printf(TEXT("当前现金：%d 币。\n现金转账免手续费、即时到账，不可撤回。\n请选择收款的真实在局玩家："),
			Sender->Cash), Options);
		return;
	}

	AstudyMultiplayerPlayerState* Payee = M2TransferRecipient.Get();
	if (!IsOtherPayee(GS, Sender, Payee, M2TransferRecipientSlot))
	{
		OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferRecipient, TEXT("原收款人已经不在线，请重新选择。"));
		return;
	}

	if (Page == EStudyM2DialogPage::BankerTransferAmount)
	{
		if (Sender->Cash <= 0)
		{
			OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferRecipient, TEXT("你当前没有可转出的现金。"));
			return;
		}
		const int32 Prefill = M2TransferAmount > 0
			? FMath::Min(M2TransferAmount, Sender->Cash) : FMath::Min(1000, Sender->Cash);
		const FString Body = FString::Printf(TEXT("收款人：%s\n当前现金：%d 币\n手续费：0 币\n\n请输入转账金额（整数）。"),
			*TransferPlayerLabel(Payee), Sender->Cash);
		BankCharacter->SetDialogNumberStyle(TEXT("转"), TEXT("转账金额"), TEXT("币"));
		BankCharacter->SetDialogNumberEnabled(static_cast<float>(Sender->Cash));
		BankCharacter->SetDialogNumberEnabled2(0.f);
		BankCharacter->OpenNumberDialog(Title, WithTransferWarning(Body, Warning), TEXT("转账金额"),
			static_cast<float>(Sender->Cash));
		BankCharacter->SetDialogNumberPrefill(static_cast<float>(Prefill));
		BankCharacter->SetDialogMerchant(Banker);
		return;
	}

	if (Page == EStudyM2DialogPage::BankerTransferConfirm)
	{
		if (M2TransferAmount <= 0 || M2TransferAmount > Sender->Cash)
		{
			OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferAmount, TEXT("你的余额已变化，请重新输入转账金额。"));
			return;
		}
		OpenOptions(FString::Printf(
			TEXT("请确认转账，操作不可撤回。\n\n收款人：%s\n转账金额：%d 币\n手续费：0 币\n实际到账：%d 币\n转账后你的现金：%d 币"),
			*TransferPlayerLabel(Payee), M2TransferAmount, M2TransferAmount, Sender->Cash - M2TransferAmount),
			{ TEXT("确认转账"), TEXT("修改金额"), TEXT("取消") });
	}
}

bool AstudyPlayerController::HandleM2BankTransferOption(AMerchant* Banker, int32 Index)
{
	if (M2DialogPage == EStudyM2DialogPage::BankerTransferRecipient)
	{
		if (!M2TransferCandidates.IsValidIndex(Index))
		{
			ResetM2BankTransferState();
			OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain);
			return true;
		}
		M2TransferRecipient = M2TransferCandidates[Index];
		const AstudyMultiplayerPlayerState* Payee = M2TransferRecipient.Get();
		M2TransferRecipientSlot = Payee ? Payee->GetSlotIndex() : INDEX_NONE;
		M2TransferAmount = 0;
		OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferAmount);
		return true;
	}
	if (M2DialogPage == EStudyM2DialogPage::BankerTransferConfirm)
	{
		if (Index == 1)
		{
			OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferAmount);
			return true;
		}
		if (Index != 0)
		{
			ResetM2BankTransferState();
			OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain);
			return true;
		}
		// Snapshot the exact selected network identity and confirmed cash amount
		// before closing the dialog; only the server can commit balances.
		AstudyMultiplayerPlayerState* Payee = M2TransferRecipient.Get();
		const int32 PayeeSlot = M2TransferRecipientSlot;
		const int32 Amount = M2TransferAmount;
		const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
		const AstudyMultiplayerPlayerState* Sender = GetPlayerState<AstudyMultiplayerPlayerState>();
		if (!CanUseTransferCounter(GS, Sender) || !IsOtherPayee(GS, Sender, Payee, PayeeSlot))
		{
			OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferRecipient, TEXT("收款人状态已变化，请重新选择。"));
			return true;
		}
		CloseM2MerchantState();
		ServerRequestBankTransfer(Banker, Payee, PayeeSlot, Amount);
		return true;
	}
	return false;
}

bool AstudyPlayerController::HandleM2BankTransferNumber(float Value)
{
	if (M2DialogPage != EStudyM2DialogPage::BankerTransferAmount) { return false; }
	const AstudyMultiplayerPlayerState* Sender = GetPlayerState<AstudyMultiplayerPlayerState>();
	const double Raw = static_cast<double>(Value);
	if (!Sender || !FMath::IsFinite(Raw) || Raw < 1.0 || Raw > static_cast<double>(MAX_int32)
		|| Raw > static_cast<double>(Sender->Cash))
	{
		OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferAmount, TEXT("请输入不超过你现金余额的正整数。"));
		return true;
	}
	const int32 Whole = static_cast<int32>(Raw);
	if (Raw != static_cast<double>(Whole))
	{
		OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferAmount, TEXT("转账金额必须是整数。"));
		return true;
	}
	M2TransferAmount = Whole;
	OpenM2BankTransferPage(EStudyM2DialogPage::BankerTransferConfirm);
	return true;
}

void AstudyPlayerController::ClientM2BankTransferReceipt_Implementation(const FString& Body)
{
	if (!IsLocalController() || Body.IsEmpty()) { return; }
	// Bound pending presentation so many small incoming transfers cannot create
	// an indefinitely growing queue. Every actual transfer is still settled and
	// recorded by the authoritative ledger.
	constexpr int32 MaxPendingReceiptLines = 24;
	if (M2PendingBankReceipts.Num() < MaxPendingReceiptLines)
	{
		M2PendingBankReceipts.Add(Body);
	}
	else
	{
		M2BankReceiptOverflow = FMath::Min(M2BankReceiptOverflow + 1, 1000000);
	}
	UE_LOG(LogTemp, Log, TEXT("[M2Bank] Incoming receipt: %s"), *Body);
}

void AstudyPlayerController::TryShowM2BankTransferReceipts()
{
	if (M2PendingBankReceipts.IsEmpty() || !GetWorld()) { return; }
	const AstudyGameState* GS = GetWorld()->GetGameState<AstudyGameState>();
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyCharacter* BankCharacter = Cast<AstudyCharacter>(GetPawn());
	const ABagHUD* HUD = Cast<ABagHUD>(GetHUD());
	const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	if (!CanUseTransferCounter(GS, PS) || !BankCharacter || !HUD
		|| BankCharacter->IsDialogOpen() || BankCharacter->IsTransitioning() || BankCharacter->IsGameplayInputBlocked()
		|| IsM2MineEntryLoading() || HUD->IsMenuOpen() || HUD->IsHandicraftPanelOpen()
		|| (GI && GI->bRoomTravelPending) || bM2MayShowRouletteResult)
	{
		return;
	}

	FString Body = FString::Join(M2PendingBankReceipts, TEXT("\n\n"));
	if (M2BankReceiptOverflow > 0)
	{
		Body += FString::Printf(TEXT("\n\n另有 %d 笔付款也已即时到账；请以当前现金余额和每日播报为准。"),
			M2BankReceiptOverflow);
	}
	M2PendingBankReceipts.Reset();
	M2BankReceiptOverflow = 0;
	ShowM2Message(TEXT("银行到账通知"), Body);
}


bool AstudyMultiplayerGameMode::HandleEmergencyMineLoanRequest(APlayerController* Requester, AMerchant* Banker)
{
	if (!HasAuthority() || !IsValid(Requester)) { return false; }
	AstudyPlayerController* SenderPC = Cast<AstudyPlayerController>(Requester);
	if (!SenderPC) { return false; }
	auto Reject = [SenderPC](const FString& Reason)
	{
		SenderPC->ClientM2Message(TEXT("黑社会"), Reason);
		return false;
	};

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* Sender = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	const int32 MineIndex = StudyMineLevel::SandstoneIndex;
	const int32 Price = StudyMineLevel::MinePrice(MineIndex);
	if (!CanUseTransferCounter(GS, Sender) || CurrentConnectedController(Sender) != SenderPC
		|| FindPlayerStateBySlot(Sender->GetSlotIndex()) != Sender)
	{
		return Reject(TEXT("现在不能垫付开采权。"));
	}
	if (!IsAtCampCounter(GetWorld(), Requester->GetPawn(), Banker, EMerchantKind::Banker))
	{
		return Reject(TEXT("请靠近营地黑社会柜台后办理。"));
	}
	if (PendingMineEntries.Contains(Requester))
	{
		// Idempotent for a repeated emergency confirmation; do not change the
		// funding mode of a normal queued purchase or charge a second time.
		if (PendingLoanMineEntries.Contains(TWeakObjectPtr<APlayerController>(Requester))) { return true; }
		return Reject(TEXT("你已经在等待下矿，不能再发起一笔申请。"));
	}
	const bool bDayOver = GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f;
	if (!StudyRules::CanTakeEmergencyMineLoan(Sender->Cash, Sender->LoanBalance, Price,
		Sender->RightsBoughtToday, bDayOver))
	{
		return Reject(TEXT("只有现金不足一趟砂岩矿、贷款额度已满且今天仍有开采次数、未到收工时间时，才能垫付。"));
	}
	// No cash or debt is mutated here. CompleteMineEntry performs the one
	// authoritative settlement only after the mine is ready and teleport succeeds.
	return HandleMineActionRequest(Requester, true, MineIndex, true);
}

void AstudyPlayerController::ServerRequestEmergencyMineLoan_Implementation(AMerchant* Banker)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleEmergencyMineLoanRequest(this, Banker);
	}
}

void AstudyPlayerController::OpenM2EmergencyMineLoanPage()
{
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* Sender = GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyCharacter* BankCharacter = Cast<AstudyCharacter>(GetPawn());
	AMerchant* Banker = M2DialogMerchant.Get();
	if (!BankCharacter || !IsValid(Banker) || Banker->Kind != EMerchantKind::Banker || !CanUseTransferCounter(GS, Sender))
	{
		ShowM2Message(TEXT("黑社会"), TEXT("现在不能垫付开采权。"));
		return;
	}

	const int32 Price = StudyMineLevel::MinePrice(StudyMineLevel::SandstoneIndex);
	const bool bDayOver = GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f;
	if (!StudyRules::CanTakeEmergencyMineLoan(Sender->Cash, Sender->LoanBalance, Price,
		Sender->RightsBoughtToday, bDayOver))
	{
		FString Reason = TEXT("你的欠款已经到额度上限，不能再借款了。");
		if (bDayOver) { Reason += TEXT("\n今天已经收工，明天再来。"); }
		else if (Sender->RightsBoughtToday >= AstudyGameState::MaxMineRightsPerDay)
		{
			Reason += TEXT("\n今天的开采权已经用完，借给你也下不去。");
		}
		ShowM2Message(Banker->DisplayName, Reason);
		return;
	}

	M2DialogPage = EStudyM2DialogPage::BankerEmergencyMineConfirm;
	BankCharacter->SetDialogNumberEnabled(0.f);
	BankCharacter->SetDialogNumberEnabled2(0.f);
	BankCharacter->OpenOptionDialog(Banker->DisplayName, StudyMerchantDialog::EmergencyMineLoanBody(
		Sender->Cash, FMath::CeilToInt(Sender->LoanBalance), Price, AstudyGameState::LoanDailyRate),
		StudyMerchantDialog::EmergencyMineLoanOptions());
	BankCharacter->SetDialogMerchant(Banker);
}

bool AstudyPlayerController::HandleM2EmergencyMineLoanOption(AMerchant* Banker, int32 Index)
{
	if (M2DialogPage != EStudyM2DialogPage::BankerEmergencyMineConfirm) { return false; }
	if (Index != 0)
	{
		OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain);
		return true;
	}
	CloseM2MerchantState();
	ServerRequestEmergencyMineLoan(Banker);
	return true;
}

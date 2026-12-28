#include "studyMultiplayerGameMode.h"
#include "StudyLanRoomSubsystem.h"
#include "studyMultiplayerPlayerState.h"
#include "studyPlayerController.h"
#include "studyGameInstance.h"
#include "studyGameState.h"
#include "StudyMineLevel.h"
#include "MineGenerator.h"
#include "StudyReconnectSubsystem.h"
#include "Engine/World.h"
#include "GameFramework/GameSession.h"
#include "GameFramework/Pawn.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"

namespace
{
	bool IsReconnectTravel(const FString& Options)
	{
		return UGameplayStatics::ParseOption(Options, TEXT("StudyReconnect")) == TEXT("1");
	}
}

FString AstudyMultiplayerGameMode::ValidateReconnectAdmission(const FString& Options) const
{
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS) { return TEXT("房间尚未准备好，请稍后再试。"); }
	const bool bLobby = GS->GetPhase() == EGamePhase::WaitingToStart;
	if (!IsReconnectTravel(Options))
	{
		return bLobby ? FString() : FString(TEXT("本局已经开始，只允许原玩家断线重连。"));
	}
	if (!bLobby)
	{
		for (const APlayerState* State : GS->PlayerArray)
		{
			const AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(State);
			if (PS && PS->GetSlotIndex() >= 0 && !PS->bConnectedToRoom && PS->ReconnectCredential.IsValid())
			{
				return FString(); // The controller still needs to prove ownership before it gets a seat.
			}
		}
		return TEXT("原连接尚未断开或没有可重连的席位，请稍后重试。");
	}
	return FString();
}

FString AstudyMultiplayerGameMode::InitNewPlayer(APlayerController* NewPlayer, const FUniqueNetIdRepl& UniqueId,
	const FString& Options, const FString& Portal)
{
	const FString AdmissionError = ValidateReconnectAdmission(Options);
	if (!AdmissionError.IsEmpty()) { return AdmissionError; }
	const FString Error = Super::InitNewPlayer(NewPlayer, UniqueId, Options, Portal);
	if (!Error.IsEmpty() || !IsReconnectTravel(Options)) { return Error; }

	AstudyMultiplayerPlayerState* Temporary = NewPlayer ? NewPlayer->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!Temporary || !GS) { return TEXT("无法建立重连验证，请重试。"); }
	// Do not let an unauthenticated connection enter the actual roster, rank list or ready count.
	Temporary->SetIsInactive(true);
	GS->RemovePlayerState(Temporary);
	PendingReconnectProofs.Add(NewPlayer, FPlatformTime::Seconds() + 12.0);
	return FString();
}

bool AstudyMultiplayerGameMode::MustSpectate_Implementation(APlayerController* NewPlayer) const
{
	return PendingReconnectProofs.Contains(NewPlayer) || Super::MustSpectate_Implementation(NewPlayer);
}

bool AstudyMultiplayerGameMode::PlayerCanRestart_Implementation(APlayerController* Player)
{
	return !PendingReconnectProofs.Contains(Player) && !PendingReconnectMines.Contains(Player)
		&& Super::PlayerCanRestart_Implementation(Player);
}

bool AstudyMultiplayerGameMode::StartReconnectProofIfNeeded(APlayerController* NewPlayer)
{
	if (!PendingReconnectProofs.Contains(NewPlayer)) { return false; }
	if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(NewPlayer))
	{
		StudyPC->ClientM2RequestReconnectProof();
	}
	else
	{
		RejectReconnect(NewPlayer, TEXT("重连控制器不可用，请重试。"));
	}
	return true;
}

void AstudyMultiplayerGameMode::RejectReconnect(APlayerController* Player, const FString& Reason)
{
	if (!Player) { return; }
	if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Player))
	{
		if (auto* Rooms = GetGameInstance()->GetSubsystem<UStudyLanRoomSubsystem>()) { Rooms->Record(TEXT("H23  重连拒绝  ") + Reason); }
		StudyPC->ClientM2ReconnectRejected(Reason);
	}
	if (!GameSession || !GameSession->KickPlayer(Player, FText::FromString(Reason)))
	{
		Player->ClientReturnToMainMenuWithTextReason(FText::FromString(Reason));
		Player->Destroy();
	}
}

int32 AstudyMultiplayerGameMode::FindFreeReconnectAwareSlot()
{
	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		if (!FindPlayerStateBySlot(Slot)) { return Slot; }
	}
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || GS->GetPhase() != EGamePhase::WaitingToStart) { return INDEX_NONE; }
	// Before the actual match, there are no match assets to protect. Let a new friend replace a
	// disconnected lobby seat if there is no unused seat. A started match never does this.
	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		if (AstudyMultiplayerPlayerState* Old = FindPlayerStateBySlot(Slot))
		{
			if (!Old->bConnectedToRoom && !Old->GetPlayerController())
			{
				Old->Destroy();
				return Slot;
			}
		}
	}
	return INDEX_NONE;
}

void AstudyMultiplayerGameMode::IssueReconnectCredential(AstudyMultiplayerPlayerState* PS, APlayerController* Player)
{
	if (!PS || !Player) { return; }
	if (!PS->ReconnectCredential.IsValid()) { PS->ReconnectCredential = FGuid::NewGuid(); }
	PS->bConnectedToRoom = true;
	PS->ForceNetUpdate();
	if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Player))
	{
		StudyPC->ClientM2ReconnectAccepted(PS->ReconnectCredential);
		// Reliable owner-only RPCs on this controller: acceptance establishes the same credential
		// before historical reports arrive; no other player can read this mailbox.
		PS->ReplayMorningReportsToOwner(StudyPC);
	}
}

bool AstudyMultiplayerGameMode::HandleReconnectProof(AstudyPlayerController* Requester, const FGuid& Credential)
{
	if (!Requester || !PendingReconnectProofs.Contains(Requester)) { return false; }
	AstudyGameState* GS = GetGameState<AstudyGameState>();
	AstudyMultiplayerPlayerState* Temporary = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!GS || !Temporary || Temporary->GetSlotIndex() != INDEX_NONE)
	{
		RejectReconnect(Requester, TEXT("重连状态无效，请重试。"));
		return false;
	}

	AstudyMultiplayerPlayerState* Original = nullptr;
	if (Credential.IsValid())
	{
		for (APlayerState* State : GS->PlayerArray)
		{
			AstudyMultiplayerPlayerState* Candidate = Cast<AstudyMultiplayerPlayerState>(State);
			if (Candidate && Candidate->ReconnectCredential == Credential)
			{
				Original = Candidate;
				break;
			}
		}
	}
	if (Original && (Original->bConnectedToRoom || Original->GetPlayerController()))
	{
		RejectReconnect(Requester, TEXT("原连接尚在线，请等待断线检测完成后重试。"));
		return false;
	}
	if (!Original)
	{
		// The host may have restarted into a new lobby, or that lobby seat may have been replaced.
		// Starting a *new* match is allowed only in its lobby, never replacing a started-match player.
		if (GS->GetPhase() != EGamePhase::WaitingToStart)
		{
			RejectReconnect(Requester, TEXT("本局不认可该重连凭据，请在原客户端和原房间重试。"));
			return false;
		}
		const int32 Slot = FindFreeReconnectAwareSlot();
		if (Slot == INDEX_NONE)
		{
			RejectReconnect(Requester, TEXT("等候大厅暂无空席，请稍后重试。"));
			return false;
		}
		PendingReconnectProofs.Remove(Requester);
		Temporary->SetIsInactive(false);
		GS->AddPlayerState(Temporary);
		Temporary->SetPlayerName(FString::Printf(TEXT("Player%d"), Slot + 1));
		Temporary->InitializeForMatch(Slot);
		IssueReconnectCredential(Temporary, Requester);
		RestartPlayer(Requester);
		GS->RefreshReadyPlayerCount();
		return false; // This is a genuinely new lobby player, so allow normal identity submission.
	}

	// The same authoritative player actor survives. Only its owning controller changes, not its
	// wallet, inventory, daily history, timers, readiness, slot or ranking.
	PendingReconnectProofs.Remove(Requester);
	Original->SetUniqueId(Temporary->GetUniqueId());
	Original->SetOwner(Requester);
	Requester->SetPlayerState(Original);
	Temporary->SetOwner(nullptr);
	Temporary->Destroy();
	if (auto* Rooms = GetGameInstance()->GetSubsystem<UStudyLanRoomSubsystem>()) { Rooms->Record(TEXT("H24  原玩家重连通过")); }
	Original->bConnectedToRoom = true;
	Original->ForceNetUpdate();

	if (Original->IsInMine() && StudyMineLevel::IsValidMineIndex(Original->ActiveMineIndex))
	{
		PendingReconnectMines.Add(Requester);
		Requester->ClearM2MineReady();
		Requester->ClientSetM2MineEntryPending(true, false, Original->ActiveMineIndex);
	}
	else
	{
		SpawnReconnectedPawn(Requester, Original, false);
	}
	IssueReconnectCredential(Original, Requester);
	GS->RefreshReadyPlayerCount();
	if (GS->GetPhase() == EGamePhase::WaitingToStart)
	{
		StartMatchFromWaitingRoom(); // Existing lobby guards still require all four live players and readiness.
	}
	UE_LOG(LogTemp, Log, TEXT("[M2Reconnect] Restored original seat %d | mine=%d"), Original->GetSlotIndex(), Original->IsInMine() ? 1 : 0);
	return true;
}

bool AstudyMultiplayerGameMode::KeepReconnectStateOnLogout(AController* Exiting)
{
	APlayerController* Player = Cast<APlayerController>(Exiting);
	if (!Player) { return false; }
	PendingReconnectProofs.Remove(Player);
	PendingReconnectMines.Remove(Player);
	AstudyMultiplayerPlayerState* PS = Player->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!PS || !GetWorld() || GetWorld()->bIsTearingDown || PS->GetSlotIndex() < 0
		|| !PS->ReconnectCredential.IsValid()) { return false; }
	PS->bConnectedToRoom = false;
	PS->ForceNetUpdate();
	return true; // Logout detaches it only after Super's session bookkeeping has run.
}

bool AstudyMultiplayerGameMode::IsAwaitingMineReconnect(APlayerController* Player) const
{
	return PendingReconnectMines.Contains(Player);
}

void AstudyMultiplayerGameMode::SpawnReconnectedPawn(AstudyPlayerController* Player, AstudyMultiplayerPlayerState* PS, bool bInMine)
{
	if (!Player || !PS || Player->GetPawn()) { return; }
	const EStudyPlayerZone Zone = bInMine ? EStudyPlayerZone::Mine : EStudyPlayerZone::Camp;
	const int32 MineIndex = bInMine ? PS->ActiveMineIndex : StudyMineLevel::SandstoneIndex;
	const AstudyGameState* GS = GetGameState<AstudyGameState>();
	const bool bSavedPositionUsable = PS->bHasReconnectTransform && PS->ReconnectZone == Zone
		&& (!bInMine || (GS && PS->ReconnectDay == GS->GetDayIndex() && PS->ReconnectMineIndex == MineIndex));
	const FTransform Fallback = FindM2SpawnTransform(Zone, PS->GetSlotIndex(), MineIndex);
	RestartPlayerAtTransform(Player, bSavedPositionUsable ? PS->ReconnectTransform : Fallback);
	if (!Player->GetPawn() && bSavedPositionUsable)
	{
		RestartPlayerAtTransform(Player, Fallback);
	}
	if (Player->GetPawn() && bSavedPositionUsable)
	{
		Player->SetControlRotation(PS->ReconnectViewRotation);
		Player->ClientSetRotation(PS->ReconnectViewRotation, true);
	}
	if (!Player->GetPawn() && bInMine)
	{
		ReturnPlayerToCampOnServer(PS, TEXT("重连位置不可用，安全返回营地"));
		RestartPlayerAtTransform(Player, FindM2SpawnTransform(EStudyPlayerZone::Camp, PS->GetSlotIndex(), StudyMineLevel::SandstoneIndex));
	}
	if (!Player->GetPawn()) { RestartPlayer(Player); }
}

void AstudyMultiplayerGameMode::TickReconnectLifecycle()
{
	const double Now = FPlatformTime::Seconds();
	TArray<TWeakObjectPtr<APlayerController>> ExpiredProofs;
	for (const auto& Entry : PendingReconnectProofs)
	{
		if (!Entry.Key.IsValid() || Now >= Entry.Value) { ExpiredProofs.Add(Entry.Key); }
	}
	for (const auto& Entry : ExpiredProofs)
	{
		if (APlayerController* Player = Entry.Get()) { RejectReconnect(Player, TEXT("重连身份验证超时，请重试。")); }
		PendingReconnectProofs.Remove(Entry);
	}

	AstudyGameState* GS = GetGameState<AstudyGameState>();
	if (!GS || GS->GetPhase() == EGamePhase::PreparingNextDay) { return; }
	for (auto It = PendingReconnectMines.CreateIterator(); It; ++It)
	{
		AstudyPlayerController* Player = Cast<AstudyPlayerController>((*It).Get());
		AstudyMultiplayerPlayerState* PS = Player ? Player->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
		if (!IsValid(Player) || !IsValid(PS)) { It.RemoveCurrent(); continue; }
		const bool bStillMining = PS->IsInMine() && StudyMineLevel::IsValidMineIndex(PS->ActiveMineIndex);
		const int32 MineIndex = bStillMining ? PS->ActiveMineIndex : INDEX_NONE;
		if (bStillMining)
		{
			const AMineGenerator* Mine = SharedMineGenerators[MineIndex].Get();
			if (!IsValid(Mine) || !Mine->IsEntryReady()
				|| !Player->HasM2MineMeshReadyForRevision(GS->M2MineRevision, MineIndex)) { continue; }
		}
		It.RemoveCurrent();
		// No CompleteMineEntry here: that is the *purchase* path. A returning player neither buys
		// another right nor resets the countdown. TickMiningSessions already settles expired trips.
		SpawnReconnectedPawn(Player, PS, bStillMining);
		Player->ClientSetM2MineEntryPending(false, PS->IsInMine() && Player->GetPawn(), MineIndex);
	}
}

void AstudyPlayerController::Destroyed()
{
	if (HasAuthority())
	{
		AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
		APawn* LocalPawn = GetPawn();
		const AstudyMultiplayerGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AstudyMultiplayerGameMode>() : nullptr;
		const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
		// Capture before APlayerController::Destroyed calls PawnLeavingGame and deletes the pawn.
		// A second disconnect while waiting for mine meshes must not overwrite the actual mining position.
		if (PS && LocalPawn && GM && GS && !GM->IsAwaitingMineReconnect(this))
		{
			PS->ReconnectTransform = FTransform(LocalPawn->GetActorRotation(), LocalPawn->GetActorLocation());
			PS->ReconnectViewRotation = GetControlRotation();
			PS->ReconnectZone = PS->Zone;
			PS->ReconnectMineIndex = PS->ActiveMineIndex;
			PS->ReconnectDay = GS->GetDayIndex();
			PS->bHasReconnectTransform = !PS->ReconnectTransform.ContainsNaN();
		}
	}
	Super::Destroyed();
}

void AstudyPlayerController::ClientM2ReconnectAccepted_Implementation(FGuid Credential)
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		if (UStudyReconnectSubsystem* Reconnect = GI->GetSubsystem<UStudyReconnectSubsystem>())
		{
			Reconnect->RememberCredential(Credential);
		}
		GI->bWaitingForHostJoin = false;
		GI->bRoomTravelPending = false;
		GI->bJoinFailedFallback = false;
		GI->LastJoinError.Reset();
	}
}

void AstudyPlayerController::ClientM2RequestReconnectProof_Implementation()
{
	FGuid Credential;
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		GI->bWaitingForHostJoin = true;
		GI->bRoomTravelPending = true;
		if (const UStudyReconnectSubsystem* Reconnect = GI->GetSubsystem<UStudyReconnectSubsystem>())
		{
			Credential = Reconnect->GetCredential();
		}
	}
	ServerM2ReconnectProof(Credential);
}

void AstudyPlayerController::ServerM2ReconnectProof_Implementation(FGuid Credential)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AstudyMultiplayerGameMode>() : nullptr)
	{
		if (GM->HandleReconnectProof(this, Credential))
		{
			bPlayerIdentityAccepted = true; // Preserve the original server-approved name and color.
		}
	}
}

void AstudyPlayerController::ClientM2ReconnectRejected_Implementation(const FString& Reason)
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		GI->bWaitingForHostJoin = true;
		GI->bRoomTravelPending = true;
		GI->LastJoinError = Reason;
	}
}


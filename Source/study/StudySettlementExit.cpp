#include "studyPlayerController.h"
#include "studyGameState.h"
#include "studyGameInstance.h"
#include "studyCharacter.h"
#include "StudyRoomVoiceSubsystem.h"
#include "StudyLanRoomSubsystem.h"
#include "StudyReconnectSubsystem.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"

void AstudyPlayerController::ReturnToMainMenuFromSettlement()
{
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	if (!IsLocalController() || !GS || GS->GetPhase() != EGamePhase::Finished || GS->GetFinalStandings().IsEmpty()) { return; }
	LeaveGameToMainMenu(false);
}

bool AstudyPlayerController::ReturnToMainMenuFromPause()
{
	UWorld* World = GetWorld();
	if (!World || !IsLocalController()) { return false; }
	const AstudyGameState* GS = World->GetGameState<AstudyGameState>();
	if (GS && GS->GetPhase() == EGamePhase::Finished)
	{
		return LeaveGameToMainMenu(false);
	}
	// A connected non-host may come back to the same room in this process.
	// A host/solo player ends the current match instead.
	return LeaveGameToMainMenu(World->GetNetMode() == NM_Client);
}

bool AstudyPlayerController::LeaveGameToMainMenu(bool bPreserveReconnect)
{
	UWorld* World = GetWorld();
	UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	if (!IsLocalController() || !World || !GI) { return false; }
	bPreserveReconnect = bPreserveReconnect && World->GetNetMode() == NM_Client;
	const FString PreviousRoomCode = GI->M2RoomCode.IsEmpty() ? GI->M2JoinCode : GI->M2RoomCode;
	GI->SaveHeadLightSetting();
	if (UStudyRoomVoiceSubsystem* Voice = World->GetSubsystem<UStudyRoomVoiceSubsystem>()) { Voice->ForceMute(); }
	if (!bPreserveReconnect)
	{
		if (UStudyReconnectSubsystem* Reconnect = GI->GetSubsystem<UStudyReconnectSubsystem>()) { Reconnect->ForgetCredential(); }
	}
	if (UStudyLanRoomSubsystem* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>())
	{
		Rooms->CancelSearch();
		Rooms->CloseHostedRoom(); // also cleans the local joined voice session, if this is a client
	}
	// Absolute travel strips listen/game-mode options. Clear the join-failure
	// flags before leaving so intentional departure opens the real main menu,
	// never the connection-failure page or the old solo game.
	GI->bRunStarted = false;
	GI->bRunFinished = false;
	GI->bMainMenuDone = false;
	GI->bMultiplayerMode = false;
	GI->bWaitingForHostJoin = false;
	GI->bRoomTravelPending = false;
	GI->bJoinFailedFallback = false;
	GI->M2RoomCode.Reset();
	GI->M2JoinCode = bPreserveReconnect ? PreviousRoomCode : FString();
	GI->M2JoinAddress.Reset();
	GI->LastJoinError.Reset();
	if (World->GetNetMode() == NM_Standalone) { UGameplayStatics::SetGamePaused(this, false); }
	UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/Camp")), true);
	return true;
}

void AstudyPlayerController::RestartSoloFromSettlement()
{
	if (!IsLocalController() || !GetWorld() || GetWorld()->GetNetMode() != NM_Standalone) { return; }
	if (AstudyCharacter* StudyPawn = Cast<AstudyCharacter>(GetPawn())) { StudyPawn->RequestRestart(); }
}

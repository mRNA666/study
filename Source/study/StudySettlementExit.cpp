#include "studyPlayerController.h"
#include "studyGameState.h"
#include "studyGameInstance.h"
#include "studyCharacter.h"
#include "StudyRoomVoiceSubsystem.h"
#include "StudyLanRoomSubsystem.h"
#include "StudyReconnectSubsystem.h"
#include "Kismet/GameplayStatics.h"

void AstudyPlayerController::ReturnToMainMenuFromSettlement()
{
	UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	if (!IsLocalController() || !GS || GS->GetPhase() != EGamePhase::Finished || GS->GetFinalStandings().IsEmpty() || !GI) { return; }
	if (UStudyRoomVoiceSubsystem* Voice = World->GetSubsystem<UStudyRoomVoiceSubsystem>()) { Voice->ForceMute(); }
	if (UStudyReconnectSubsystem* Reconnect = GI->GetSubsystem<UStudyReconnectSubsystem>()) { Reconnect->ForgetCredential(); }
	if (UStudyLanRoomSubsystem* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>())
	{
		Rooms->CancelSearch();
		Rooms->CloseHostedRoom(); // also cleans the local joined voice session, if this is a client
	}
	// Absolute local travel strips any listen/game-mode options and returns to the existing Camp main menu.
	// Clear the reconnect/failure branch before travel so an intentional leave is never treated as a failed join.
	GI->bRunStarted = false;
	GI->bRunFinished = false;
	GI->bMainMenuDone = false;
	GI->bMultiplayerMode = false;
	GI->bWaitingForHostJoin = false;
	GI->bRoomTravelPending = false;
	GI->bJoinFailedFallback = false;
	GI->M2RoomCode.Reset();
	GI->M2JoinCode.Reset();
	GI->LastJoinError.Reset();
	UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/Camp")), true);
}

void AstudyPlayerController::RestartSoloFromSettlement()
{
	if (!IsLocalController() || !GetWorld() || GetWorld()->GetNetMode() != NM_Standalone) { return; }
	if (AstudyCharacter* StudyPawn = Cast<AstudyCharacter>(GetPawn())) { StudyPawn->RequestRestart(); }
}

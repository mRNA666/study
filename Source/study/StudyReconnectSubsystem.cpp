#include "StudyReconnectSubsystem.h"
#include "studyGameInstance.h"
#include "Engine/Engine.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"

void UStudyReconnectSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	if (GEngine)
	{
		NetworkFailureHandle = GEngine->OnNetworkFailure().AddUObject(this, &UStudyReconnectSubsystem::OnNetworkFailure);
	}
}

void UStudyReconnectSubsystem::Deinitialize()
{
	if (GEngine && NetworkFailureHandle.IsValid())
	{
		GEngine->OnNetworkFailure().Remove(NetworkFailureHandle);
	}
	Super::Deinitialize();
}

FString UStudyReconnectSubsystem::MakeJoinURL(const FString& Address, const FString& RoomCode)
{
	if (CredentialRoomCode != RoomCode)
	{
		ForgetCredential();
		CredentialRoomCode = RoomCode;
	}
	// Travel URLs can be printed by the engine. Only a non-secret marker goes in the URL;
	// the actual credential will be sent via a reliable RPC on the new player's connection.
	return Address + TEXT("?RoomCode=") + RoomCode
		+ (ReconnectCredential.IsValid() ? TEXT("?StudyReconnect=1") : TEXT(""));
}

void UStudyReconnectSubsystem::RememberCredential(const FGuid& Credential)
{
	if (!Credential.IsValid()) { return; }
	// A new credential identifies a different original seat/match; never carry over the read cursor.
	if (ReconnectCredential != Credential) { LastReadMorningDay = 0; }
	ReconnectCredential = Credential;
	if (const UstudyGameInstance* GI = Cast<UstudyGameInstance>(GetGameInstance()))
	{
		CredentialRoomCode = GI->M2RoomCode.IsEmpty() ? GI->M2JoinCode : GI->M2RoomCode;
	}
}

void UStudyReconnectSubsystem::OnNetworkFailure(UWorld* World, UNetDriver* Driver, ENetworkFailure::Type, const FString&)
{
	UstudyGameInstance* GI = Cast<UstudyGameInstance>(GetGameInstance());
	if (!GI || !World || World->GetGameInstance() != GI || !Driver || Driver->GetNetMode() != NM_Client
		|| !GI->bMultiplayerMode || !ReconnectCredential.IsValid() || CredentialRoomCode.IsEmpty()
		|| CredentialRoomCode != GI->M2RoomCode) { return; }
	// UE's existing network-failure path will browse back to the local Camp map.
	// Mark this as a reconnect rather than a new single-player run.
	GI->M2JoinCode = CredentialRoomCode;
	GI->bWaitingForHostJoin = true;
	GI->bRoomTravelPending = true;
	GI->bMainMenuDone = false;
	if (GI->LastJoinError.IsEmpty())
	{
		GI->LastJoinError = TEXT("连接已中断。房主仍在线时，重新加入原房间即可恢复本局进度。");
	}
}


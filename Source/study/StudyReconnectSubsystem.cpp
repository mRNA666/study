#include "StudyReconnectSubsystem.h"
#include "StudyLanRoomSubsystem.h"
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

void UStudyReconnectSubsystem::OnNetworkFailure(UWorld* World, UNetDriver* Driver, ENetworkFailure::Type Failure, const FString& Error)
{
	UstudyGameInstance* GI = Cast<UstudyGameInstance>(GetGameInstance());
	// Pending client drivers can report timeouts before they own a UWorld.
	if (!World && Driver && GEngine)
	{
		if (const FWorldContext* Context = GEngine->GetWorldContextFromPendingNetGameNetDriver(Driver))
		{
			World = Context->World();
		}
	}
	if (GI && World && World->GetGameInstance() == GI && GI->bMultiplayerMode)
	{
		if (auto* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>())
		{
			Rooms->Record(FString::Printf(TEXT("N01  网络异常  %s"), ENetworkFailure::ToString(Failure)));
		}
	}
	if (GI && GI->bWaitingForHostJoin && GI->bMultiplayerMode && !GI->M2JoinCode.IsEmpty()
		&& World && World->GetGameInstance() == GI && GI->LastJoinError.IsEmpty())
	{
		if (Failure == ENetworkFailure::ConnectionTimeout)
		{
			GI->LastJoinError = FString::Printf(TEXT("N02  连接 %s 超时，请核对地址、房主防火墙和设备隔离设置。"), *GI->M2JoinAddress);
		}
		else if (Failure == ENetworkFailure::OutdatedClient || Failure == ENetworkFailure::OutdatedServer)
		{
			GI->LastJoinError = TEXT("N03  游戏版本不一致，请使用同一份游戏包。");
		}
		else if (Error.Contains(TEXT("本局已经开始")))
		{
			GI->LastJoinError = TEXT("N04  已开局，仅允许原玩家重连，请房主重新建房并等待所有人加入。");
		}
		else if (Error.Contains(TEXT("房间码不匹配")) || Error.Contains(TEXT("房间已满")))
		{
			GI->LastJoinError = Error.Contains(TEXT("房间已满")) ? TEXT("房间已满。") : TEXT("房间码不匹配，请核对房主地址和房间码。");
		}
		else
		{
			GI->LastJoinError = FString::Printf(TEXT("N05  连接中断（%s），请让房主按 F8 查看入房记录。"), ENetworkFailure::ToString(Failure));
		}
		if (auto* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>()) { Rooms->Record(GI->LastJoinError); }
	}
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


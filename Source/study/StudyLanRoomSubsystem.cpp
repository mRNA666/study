#include "StudyLanRoomSubsystem.h"
#include "Interfaces/OnlineSessionInterface.h"
#include "Interfaces/VoiceInterface.h"
#include "Engine/World.h"
#include "OnlineSessionSettings.h"
#include "OnlineSubsystemUtils.h"
#include "OnlineSubsystemNames.h"
#include "Misc/Guid.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"
#include "Interfaces/IPv4/IPv4Address.h"

namespace
{
	const FName RoomCodeKey(TEXT("STUDY_ROOM_CODE"));

	void StopDefaultRoomMicrophone(UWorld* World)
	{
		if (World)
		{
			const IOnlineVoicePtr Voice = Online::GetVoiceInterface(World);
			if (Voice.IsValid())
			{
				Voice->StopNetworkedVoice(0);
				Voice->ClearVoicePackets();
			}
		}
	}
	const FName RoomAddressesKey(TEXT("STUDY_LAN_ADDRESSES"));

	bool IsReachableLanCandidate(const FIPv4Address& IP)
	{
		// 198.18/15 is a benchmarking/fake-IP range often used by tunnel
		// adapters. Never advertise it as the preferred peer LAN address.
		return IP.A != 0 && IP.A != 127 && IP.A < 224
			&& !(IP.A == 198 && (IP.B == 18 || IP.B == 19));
	}

	TArray<FIPv4Address> LocalLanAddresses()
	{
		TArray<FIPv4Address> Result;
		if (ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM))
		{
			TArray<TSharedPtr<FInternetAddr>> Adapters;
			if (Sockets->GetLocalAdapterAddresses(Adapters))
			{
				for (const TSharedPtr<FInternetAddr>& Adapter : Adapters)
				{
					FIPv4Address IP;
					if (Adapter.IsValid() && FIPv4Address::Parse(Adapter->ToString(false), IP)
						&& IsReachableLanCandidate(IP))
					{
						Result.AddUnique(IP);
					}
				}
			}
		}
		return Result;
	}

	int32 AddressAffinity(const FIPv4Address& Host, const TArray<FIPv4Address>& Local)
	{
		int32 Best = 0;
		for (const FIPv4Address& Here : Local)
		{
			const int32 Score = Host == Here ? 100
				: Host.A == Here.A && Host.B == Here.B && Host.C == Here.C ? 90
				: Host.A == Here.A && Host.B == Here.B ? 65
				: Host.A == Here.A ? 20 : 0;
			Best = FMath::Max(Best, Score);
		}
		return Best;
	}

	FString PreferLanAddress(const FOnlineSessionSearchResult& Result, const FString& Resolved)
	{
		FString DefaultHost, Port, Advertised;
		FIPv4Address DefaultIP;
		if (!Resolved.Split(TEXT(":"), &DefaultHost, &Port, ESearchCase::CaseSensitive, ESearchDir::FromEnd)
			|| !FIPv4Address::Parse(DefaultHost, DefaultIP) || !Port.IsNumeric()
			|| !Result.Session.SessionSettings.Get(RoomAddressesKey, Advertised))
		{
			return Resolved;
		}
		const TArray<FIPv4Address> Local = LocalLanAddresses();
		if (Local.IsEmpty()) { return Resolved; }
		FString Chosen = DefaultHost;
		int32 Best = IsReachableLanCandidate(DefaultIP) ? AddressAffinity(DefaultIP, Local) : -1;
		TArray<FString> Candidates;
		Advertised.ParseIntoArray(Candidates, TEXT(","), true);
		for (const FString& Candidate : Candidates)
		{
			FIPv4Address IP;
			if (!FIPv4Address::Parse(Candidate, IP) || !IsReachableLanCandidate(IP)) { continue; }
			const int32 Score = AddressAffinity(IP, Local);
			// Only prefer a plausible common LAN. Never guess an unrelated gateway.
			if (Score >= 65 && Score > Best)
			{
				Best = Score;
				Chosen = IP.ToString();
			}
		}
		if (Chosen != DefaultHost)
		{
			UE_LOG(LogTemp, Log, TEXT("[RoomCode] PreferredLanAdapter score=%d"), Best);
		}
		return Chosen + TEXT(":") + Port;
	}
	const TCHAR* Alphabet = TEXT("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ");
}

FString UStudyLanRoomSubsystem::NormalizeCode(const FString& In)
{
	FString Result;
	Result.Reserve(6);
	for (TCHAR C : In)
	{
		C = FChar::ToUpper(C);
		if ((C >= TEXT('0') && C <= TEXT('9')) || (C >= TEXT('A') && C <= TEXT('Z')))
		{
			Result.AppendChar(C);
			if (Result.Len() == 6) { break; }
		}
	}
	return Result;
}

bool UStudyLanRoomSubsystem::IsValidCode(const FString& Code)
{
	return Code.Len() == 6 && Code == NormalizeCode(Code);
}

FString UStudyLanRoomSubsystem::GenerateCode()
{
	const FGuid Guid = FGuid::NewGuid();
	// Six independently derived alphanumeric digits: 36^6 possible rooms.
	// This is a convenience identifier, not an authentication secret.
	uint64 Value = (static_cast<uint64>(Guid.A) << 32u) | Guid.B;
	FString Code;
	Code.Reserve(6);
	for (int32 I = 0; I < 6; ++I)
	{
		Code.AppendChar(Alphabet[Value % 36u]);
		Value /= 36u;
	}
	return Code;
}

void UStudyLanRoomSubsystem::CreateRoom(const FString& Code, FCompletion Completion)
{
	if (!IsValidCode(Code) || CreateCompletion || FindCompletion)
	{
		Completion(false, TEXT("当前无法创建房间，请稍后重试。"));
		return;
	}
	Session = Online::GetSessionInterface(GetWorld());
	if (!Session.IsValid())
	{
		Completion(false, TEXT("本地房间服务不可用。"));
		return;
	}
	if (Session->GetNamedSession(NAME_GameSession))
	{
		Completion(false, TEXT("已有房间正在运行，请先退出当前房间。"));
		return;
	}

	FOnlineSessionSettings Settings;
	Settings.bIsLANMatch = true;
	Settings.bShouldAdvertise = true;
	Settings.bAllowJoinInProgress = true;
	Settings.bAllowInvites = false;
	Settings.bUsesPresence = false;
	Settings.NumPublicConnections = 4;
	Settings.NumPrivateConnections = 0;
	Settings.Set(RoomCodeKey, Code, EOnlineDataAdvertisementType::ViaOnlineService);
	TArray<FString> AdvertisedAddresses;
	for (const FIPv4Address& IP : LocalLanAddresses()) { AdvertisedAddresses.Add(IP.ToString()); }
	// Only LAN peers receive this list. The engine supplies the actual listen port;
	// no adapters or routes are altered by the game.
	Settings.Set(RoomAddressesKey, FString::Join(AdvertisedAddresses, TEXT(",")), EOnlineDataAdvertisementType::ViaOnlineService);
	UE_LOG(LogTemp, Log, TEXT("[RoomCode] LAN adapter candidates=%d"), AdvertisedAddresses.Num());

	CreateCompletion = MoveTemp(Completion);
	CreateHandle = Session->AddOnCreateSessionCompleteDelegate_Handle(
		FOnCreateSessionCompleteDelegate::CreateUObject(this, &UStudyLanRoomSubsystem::OnCreateComplete));
	UE_LOG(LogTemp, Log, TEXT("[RoomCode] CreateRoom code=%s LAN=1"), *Code);
	const bool bStarted = Session->CreateSession(0, NAME_GameSession, Settings);
	// The Null subsystem may invoke the callback synchronously, even on failure.
	if (!bStarted && CreateCompletion)
	{
		FinishCreate(false, TEXT("无法创建局域网房间，请检查网络后重试。"));
	}
}

void UStudyLanRoomSubsystem::OnCreateComplete(FName SessionName, bool bSuccess)
{
	if (SessionName != NAME_GameSession || !CreateCompletion) { return; }
	bOwnsHostSession = bSuccess;
	// Null auto-registers local talkers during CreateSession. Do not send in the menu.
	if (bSuccess) { StopDefaultRoomMicrophone(GetWorld()); }
	UE_LOG(LogTemp, Log, TEXT("[RoomCode] CreateComplete success=%d"), bSuccess ? 1 : 0);
	FinishCreate(bSuccess, bSuccess ? FString() : FString(TEXT("无法发布局域网房间，请重试。")));
}

void UStudyLanRoomSubsystem::FinishCreate(bool bSuccess, const FString& Message)
{
	if (Session.IsValid() && CreateHandle.IsValid())
	{
		Session->ClearOnCreateSessionCompleteDelegate_Handle(CreateHandle);
	}
	CreateHandle.Reset();
	FCompletion Completion = MoveTemp(CreateCompletion);
	CreateCompletion = nullptr;
	if (Completion) { Completion(bSuccess, Message); }
}

void UStudyLanRoomSubsystem::FindRoom(const FString& Code, FCompletion Completion)
{
	if (!IsValidCode(Code))
	{
		Completion(false, TEXT("请输入六位大写字母或数字的房间码。"));
		return;
	}
	if (FindCompletion || CreateCompletion)
	{
		Completion(false, TEXT("正在处理房间，请稍候。"));
		return;
	}
	Session = Online::GetSessionInterface(GetWorld());
	if (!Session.IsValid())
	{
		Completion(false, TEXT("局域网房间服务不可用。"));
		return;
	}

	CloseJoinedVoiceRoom();
	SearchingCode = Code;
	Search = MakeShared<FOnlineSessionSearch>();
	Search->bIsLanQuery = true;
	Search->MaxSearchResults = 200;
	FindCompletion = MoveTemp(Completion);
	FindHandle = Session->AddOnFindSessionsCompleteDelegate_Handle(
		FOnFindSessionsCompleteDelegate::CreateUObject(this, &UStudyLanRoomSubsystem::OnFindComplete));
	UE_LOG(LogTemp, Log, TEXT("[RoomCode] FindRoom code=%s"), *Code);
	const bool bStarted = Session->FindSessions(0, Search.ToSharedRef());
	if (!bStarted && FindCompletion)
	{
		FinishFind(false, TEXT("无法搜索局域网房间，请重试。"));
	}
}

void UStudyLanRoomSubsystem::OnFindComplete(bool bSuccess)
{
	if (!FindCompletion) { return; }
	if (!bSuccess || !Search.IsValid() || !Session.IsValid())
	{
		FinishFind(false, TEXT("搜索局域网房间失败，请重试。"));
		return;
	}

	TSet<FString> Addresses;
	TMap<FString, FOnlineSessionSearchResult> VoiceRoomsByAddress;
	bool bMatchingFull = false;
	for (const FOnlineSessionSearchResult& Result : Search->SearchResults)
	{
		FString FoundCode;
		if (!Result.Session.SessionSettings.Get(RoomCodeKey, FoundCode) || FoundCode != SearchingCode)
		{
			continue;
		}
		if (Result.Session.NumOpenPublicConnections <= 0)
		{
			bMatchingFull = true;
			continue;
		}
		FString Address;
		if (Session->GetResolvedConnectString(Result, NAME_GamePort, Address) && !Address.IsEmpty())
		{
			const FString Resolved = PreferLanAddress(Result, Address);
			Addresses.Add(Resolved);
			VoiceRoomsByAddress.Add(Resolved, Result);
		}
	}

	UE_LOG(LogTemp, Log, TEXT("[RoomCode] SearchComplete code=%s results=%d matches=%d full=%d"),
		*SearchingCode, Search->SearchResults.Num(), Addresses.Num(), bMatchingFull ? 1 : 0);
	if (Addresses.Num() == 1)
	{
		const FString Address = *Addresses.CreateConstIterator();
		// Keep the proven direct ClientTravel and server room-code validation unchanged.
		// Cache the matched LAN session only for the local VOIP interface after acceptance.
		if (const FOnlineSessionSearchResult* VoiceRoom = VoiceRoomsByAddress.Find(Address))
		{
			PendingVoiceRoom = MakeShared<FOnlineSessionSearchResult>(*VoiceRoom);
			PendingVoiceRoomCode = SearchingCode;
			bVoiceJoinAttempted = false;
		}
		FinishFind(true, Address);
	}
	else if (Addresses.Num() > 1)
	{
		FinishFind(false, TEXT("局域网内出现重复房间码，请让主机重新创建房间。"));
	}
	else if (bMatchingFull)
	{
		FinishFind(false, TEXT("该房间已满（最多四名玩家）。"));
	}
	else
	{
		FinishFind(false, TEXT("没有找到这个房间。请确认房间码正确、主机仍在线，且你们在同一个局域网。"));
	}
}

void UStudyLanRoomSubsystem::FinishFind(bool bSuccess, const FString& Message)
{
	if (Session.IsValid() && FindHandle.IsValid())
	{
		Session->ClearOnFindSessionsCompleteDelegate_Handle(FindHandle);
	}
	FindHandle.Reset();
	Search.Reset();
	SearchingCode.Reset();
	FCompletion Completion = MoveTemp(FindCompletion);
	FindCompletion = nullptr;
	if (Completion) { Completion(bSuccess, Message); }
}

void UStudyLanRoomSubsystem::CancelSearch()
{
	const bool bWasSearching = FindCompletion != nullptr;
	if (bWasSearching)
	{
		PendingVoiceRoom.Reset();
		PendingVoiceRoomCode.Reset();
	}
	if (Session.IsValid() && FindHandle.IsValid())
	{
		Session->ClearOnFindSessionsCompleteDelegate_Handle(FindHandle);
	}
	FindHandle.Reset();
	FindCompletion = nullptr;
	if (bWasSearching && Session.IsValid())
	{
		Session->CancelFindSessions();
	}
	Search.Reset();
	SearchingCode.Reset();
}

bool UStudyLanRoomSubsystem::EnsureJoinedVoiceRoom(const FString& RoomCode)
{
	UWorld* World = GetWorld();
	if (!World || World->GetNetMode() != NM_Client || RoomCode.IsEmpty())
	{
		return false;
	}
	const IOnlineSessionPtr CurrentSession = Online::GetSessionInterface(World);
	if (!CurrentSession.IsValid())
	{
		return false;
	}
	if (bOwnsJoinedVoiceRoom)
	{
		return CurrentSession->GetNamedSession(NAME_GameSession) != nullptr;
	}
	if (bVoiceJoinAttempted || !PendingVoiceRoom.IsValid() || PendingVoiceRoomCode != RoomCode ||
		CurrentSession->GetNamedSession(NAME_GameSession))
	{
		return false;
	}
	bVoiceJoinAttempted = true;
	// The configured Null subsystem's JoinSession is a synchronous, local metadata operation.
	// It does not initiate travel or bypass server PreLogin. Only confirmed-room players call this.
	const bool bJoined = CurrentSession->JoinSession(0, NAME_GameSession, *PendingVoiceRoom);
	StopDefaultRoomMicrophone(World);
	bOwnsJoinedVoiceRoom = bJoined && CurrentSession->GetNamedSession(NAME_GameSession) != nullptr;
	if (bOwnsJoinedVoiceRoom)
	{
		Session = CurrentSession;
	}
	PendingVoiceRoom.Reset();
	PendingVoiceRoomCode.Reset();
	UE_LOG(LogTemp, Log, TEXT("[RoomVoice] Local Null session ready=%d"), bOwnsJoinedVoiceRoom ? 1 : 0);
	return bOwnsJoinedVoiceRoom;
}

void UStudyLanRoomSubsystem::CloseJoinedVoiceRoom()
{
	PendingVoiceRoom.Reset();
	PendingVoiceRoomCode.Reset();
	bVoiceJoinAttempted = false;
	if (bOwnsJoinedVoiceRoom)
	{
		bOwnsJoinedVoiceRoom = false;
		StopDefaultRoomMicrophone(GetWorld());
		if (Session.IsValid() && Session->GetNamedSession(NAME_GameSession))
		{
			Session->DestroySession(NAME_GameSession);
		}
	}
}

void UStudyLanRoomSubsystem::CloseHostedRoom()
{
	CloseJoinedVoiceRoom();
	if (bOwnsHostSession && Session.IsValid())
	{
		bOwnsHostSession = false;
		Session->DestroySession(NAME_GameSession);
	}
}

void UStudyLanRoomSubsystem::Deinitialize()
{
	CancelSearch();
	if (Session.IsValid() && CreateHandle.IsValid())
	{
		Session->ClearOnCreateSessionCompleteDelegate_Handle(CreateHandle);
	}
	CreateHandle.Reset();
	CreateCompletion = nullptr;
	CloseHostedRoom();
	Session.Reset();
	Super::Deinitialize();
}

#include "StudyLanRoomSubsystem.h"
#include "Interfaces/OnlineSessionInterface.h"
#include "Interfaces/VoiceInterface.h"
#include "Engine/World.h"
#include "Engine/NetDriver.h"
#include "Engine/NetConnection.h"
#include "Engine/PendingNetGame.h"
#include "Engine/Engine.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "studyGameInstance.h"
#include "studyGameState.h"
#include "studyMultiplayerPlayerState.h"
#include "Common/UdpSocketBuilder.h"
#include "Containers/Ticker.h"
#include "Sockets.h"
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
	int32 ListenPort(UWorld* World)
	{
		UNetDriver* Driver = World && World->GetNetMode() == NM_ListenServer ? World->GetNetDriver() : nullptr;
		const auto Local = Driver ? Driver->GetLocalAddr() : nullptr;
		return Local ? Local->GetPort() : 0;
	}

	const TCHAR* Alphabet = TEXT("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ");
}

// Supplemental discovery. Keep UE's standard LAN beacon untouched for older peers.
// Request and reply have equal length. Only the UDP source can supply the host IP.
class FStudyLanProbe : public FTSTickerObjectBase
{
	static constexpr uint16 Port = 14002;
	static constexpr int32 Size = 28;
	TArray<FUniqueSocket> Sockets;
	TWeakObjectPtr<UStudyLanRoomSubsystem> Owner;
	uint8 Query[Size] = {'S','T','Q',1};
	bool bHosting;
	int32 SendsLeft = 3;
	double NextSend = 0;
	FString DirectIP;
	double NextLog = 0;

public:
	TSet<FString> Matches;

	FStudyLanProbe(UStudyLanRoomSubsystem* Rooms, const FString& Code, bool bHost, const FString& Target = FString())
		: FTSTickerObjectBase(0.08f), Owner(Rooms), bHosting(bHost)
	{
		if (!UStudyLanRoomSubsystem::IsValidCode(Code)) { return; }
		DirectIP = Target;
		if (!DirectIP.IsEmpty()) { Query[2] = 'D'; }
		const FGuid Id = FGuid::NewGuid();
		FMemory::Memcpy(Query + 4, &Id, 16);
		for (int32 i = 0; i < 6; ++i) { Query[20+i] = uint8(Code[i]); }
		auto AddSocket = [this](FSocket* Socket)
		{
			if (Socket) { Sockets.Emplace(Socket, FSocketDeleter(ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM))); }
		};
		if (bHost)
		{
			AddSocket(FUdpSocketBuilder(TEXT("Study LAN host")).AsNonBlocking().BoundToPort(Port).Build());
		}
		else
		{
			if (!DirectIP.IsEmpty())
			{
				AddSocket(FUdpSocketBuilder(TEXT("Study direct check")).AsNonBlocking().Build());
			}
			else for (const FIPv4Address& IP : LocalLanAddresses())
			{
				AddSocket(FUdpSocketBuilder(TEXT("Study LAN query")).AsNonBlocking().WithBroadcast().BoundToAddress(IP).Build());
			}
		}
		Rooms->Record(Sockets.IsEmpty() ? TEXT("D01  UDP 14002 套接字创建或绑定失败")
			: bHost ? TEXT("H01  已监听搜房 UDP 14002") : !DirectIP.IsEmpty() ? TEXT("D02  直连辅助检查 UDP 14002")
			: FString::Printf(TEXT("D03  从 %d 个网卡地址搜房"), Sockets.Num()));
		UE_LOG(LogTemp, Log, TEXT("[RoomCode] Supplemental discovery host=%d sockets=%d"), bHost, Sockets.Num());
	}

	virtual bool Tick(float) override
	{
		if (!Owner.IsValid() || Sockets.IsEmpty()) { return false; }
		const int32 GamePort = bHosting ? ListenPort(Owner->GetWorld()) : 0;
		if (bHosting && GamePort == 0) { return true; }
		const double Now = FPlatformTime::Seconds();
		const bool bSend = !bHosting && SendsLeft > 0 && Now >= NextSend;
		if (bSend) { --SendsLeft; NextSend = Now + 0.45; }
		auto Peer = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
		for (const auto& Socket : Sockets)
		{
			int32 Sent = 0;
			if (bSend)
			{
				if (DirectIP.IsEmpty()) { Peer->SetBroadcastAddress(); }
				else
				{
					bool bValid = false;
					Peer->SetIp(*DirectIP, bValid);
					if (!bValid) { return false; }
				}
				Peer->SetPort(Port);
				if (!Socket->SendTo(Query, Size, Sent, *Peer)) { Owner->Record(TEXT("D04  UDP 14002 查询发送失败")); }
			}
			for (int32 Budget = 0; Budget < 16; ++Budget)
			{
				uint8 Data[Size+1];
				int32 Read = 0;
				if (!Socket->RecvFrom(Data, sizeof(Data), Read, *Peer)) { break; }
				if (Read != Size) { continue; }
				const bool bCodeOK = FMemory::Memcmp(Data+20, Query+20, 6) == 0;
				if (bHosting)
				{
					const bool bDirect = Data[2] == 'D';
					if (bDirect) { Data[2] = 'Q'; }
					if (FMemory::Memcmp(Data, Query, 4) != 0) { continue; }
					if (Now >= NextLog)
					{
						NextLog = Now + 0.35;
						Owner->Record(FString::Printf(TEXT("H02  %s  %s  %s"), *Peer->ToString(false),
							bDirect ? TEXT("直连检查") : TEXT("搜房"), bCodeOK ? TEXT("房间码匹配") : TEXT("房间码不符")));
					}
					if (!bDirect && !bCodeOK) { continue; }
					Data[2] = bCodeOK ? 'R' : 'N';
					Data[26] = uint8(GamePort >> 8);
					Data[27] = uint8(GamePort);
					if (!Socket->SendTo(Data, Size, Sent, *Peer)) { Owner->Record(TEXT("H03  搜房回包发送失败")); }
				}
				else
				{
					const bool bNegative = Data[2] == 'N' && !DirectIP.IsEmpty();
					if (Peer->GetPort() != Port || (Data[2] != 'R' && !bNegative)) { continue; }
					Data[2] = Query[2];
					if (FMemory::Memcmp(Data, Query, 26) != 0) { continue; }
					const int32 RemotePort = Data[26] * 256 + Data[27];
					if (!DirectIP.IsEmpty())
					{
						if (Peer->ToString(false) != DirectIP) { continue; }
						Owner->ProbeReply(RemotePort, !bNegative);
						return false;
					}
					FIPv4Address IP;
					if (RemotePort && FIPv4Address::Parse(Peer->ToString(false), IP) && IsReachableLanCandidate(IP))
					{
						Matches.Add(FString::Printf(TEXT("%s:%d"), *IP.ToString(), RemotePort));
					}
				}
			}
		}
		return true;
	}
};

void UStudyLanRoomSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	LogPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Logs") /
		FString::Printf(TEXT("LAN-%u.log"), FPlatformProcess::GetCurrentProcessId()));
	Monitor = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UStudyLanRoomSubsystem::TickRoom), .25f);
	if (GEngine) { TravelErrors = GEngine->OnTravelFailure().AddUObject(this, &UStudyLanRoomSubsystem::OnTravelError); }
}

void UStudyLanRoomSubsystem::Record(const FString& Line)
{
	const FDateTime Stamp = FDateTime::Now();
	const FString Entry = Stamp.ToString(TEXT("%H:%M:%S")) + TEXT("  ") + Line;
	Recent.Add(Entry);
	if (Recent.Num() > 9) { Recent.RemoveAt(0); }
	// UE_LOG is normally compiled out in Shipping. Never persist URLs or credentials.
	if (bFileOK)
	{
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(LogPath), true);
		if (IFileManager::Get().FileSize(*LogPath) > 512 * 1024) { bFileOK = false; return; }
		bFileOK = FFileHelper::SaveStringToFile(Stamp.ToString(TEXT("%Y-%m-%d ")) + Entry + LINE_TERMINATOR,
			*LogPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append | FILEWRITE_AllowRead);
	}
}

FString UStudyLanRoomSubsystem::RoomHistory() const
{
	if (Recent.IsEmpty()) { return {}; }
	return FString::Printf(TEXT("联机诊断   PID %u   ·   F8 收起\n%s\n%s%s"), FPlatformProcess::GetCurrentProcessId(),
		*FString::Join(Recent, TEXT("\n")), bFileOK ? TEXT("") : TEXT("日志未写入  "), *LogPath);
}

void UStudyLanRoomSubsystem::WatchJoin(const FString& Address, const FString& Code)
{
	JoinStarted = FPlatformTime::Seconds();
	Stage = TEXT("C01  正在连接 ") + Address;
	Record(Stage);
	ProbeStatus.Reset();
	DirectProbe.Reset();
	FString IP, Port;
	FIPv4Address Parsed;
	if (Address.Split(TEXT(":"), &IP, &Port) && FIPv4Address::Parse(IP, Parsed) && IsReachableLanCandidate(Parsed))
	{
		DirectProbe = MakeShared<FStudyLanProbe>(this, Code, false, IP);
	}
}

void UStudyLanRoomSubsystem::ProbeReply(int32 ActualPort, bool bCodeOK)
{
	const auto* GI = Cast<UstudyGameInstance>(GetGameInstance());
	if (!GI || JoinStarted < 0) { return; }
	ProbeStatus = !bCodeOK ? TEXT("D07  对方回复房间码不匹配")
		: !GI->M2JoinAddress.EndsWith(FString::Printf(TEXT(":%d"), ActualPort))
		? FString::Printf(TEXT("D08  对方报告游戏端口为 %d，请核对"), ActualPort)
		: TEXT("D09  房主辅助端口有回复，房间码匹配");
	Record(ProbeStatus);
}

FString UStudyLanRoomSubsystem::JoinProgress() const
{
	if (JoinStarted < 0) { return bOwnsHostSession ? TEXT("正在启动房间……") : TEXT("正在同步角色……"); }
	return FString::Printf(TEXT("%s  ·  %d 秒\n%s"), *Stage, int32(FPlatformTime::Seconds() - JoinStarted), *ProbeStatus);
}

void UStudyLanRoomSubsystem::OnTravelError(UWorld* World, ETravelFailure::Type Type, const FString&)
{
	auto* GI = Cast<UstudyGameInstance>(GetGameInstance());
	if (!GI || World != GetWorld() || (!GI->bRoomTravelPending && JoinStarted < 0)) { return; }
	if (GI->LastJoinError.IsEmpty())
	{
		GI->LastJoinError = FString::Printf(TEXT("T01  地图切换失败（%d），请确认双方使用同一完整游戏包。"), int32(Type));
	}
	Record(GI->LastJoinError);
}

bool UStudyLanRoomSubsystem::TickRoom(float)
{
	auto* GI = Cast<UstudyGameInstance>(GetGameInstance());
	UWorld* World = GetWorld();
	if (!World || !GI || World->bIsTearingDown || !GEngine) { return true; }
	const double Now = FPlatformTime::Seconds();
	if (bOwnsHostSession)
	{
		const int32 Port = ListenPort(World);
		if (Port && Port != ActivePort)
		{
			ActivePort = Port;
			Record(FString::Printf(TEXT("H10  游戏 UDP %d 已监听  %s"), Port, *HostEndpoints()));
		}
		if (!Port && HostStarted >= 0 && Now - HostStarted > 10)
		{
			HostStarted = -1;
			Record(TEXT("H11  未检测到游戏监听端口，请重新建房"));
		}
		if (Port)
		{
			TSet<TWeakObjectPtr<UNetConnection>> Seen;
			for (UNetConnection* Conn : World->GetNetDriver()->ClientConnections)
			{
				if (!IsValid(Conn)) { continue; }
				Seen.Add(Conn);
				if (!Connections.Contains(Conn)) { Record(TEXT("H12  游戏连接已建立  ") + Conn->LowLevelGetRemoteAddress(false)); }
			}
			if (Seen.Num() < Connections.Num()) { Record(TEXT("H13  有游戏连接断开")); }
			Connections = MoveTemp(Seen);
		}
	}
	if (JoinStarted < 0) { return true; }
	const double Elapsed = Now - JoinStarted;
	const auto* PC = GI->GetFirstLocalPlayerController();
	const auto* PS = PC ? PC->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
	const bool bClient = World->GetNetMode() == NM_Client;
	const UPendingNetGame* Pending = GEngine->PendingNetGameFromWorld(World);
	const bool bAccepted = bClient || (Pending && Pending->bSuccessfullyConnected);
	if (GI->bJoinFailedFallback || !GI->bMultiplayerMode ||
		(bClient && PC && PC->GetPawn() && PS && PS->GetSlotIndex() >= 0 && World->GetGameState<AstudyGameState>() && !GI->bRoomTravelPending))
	{
		Record(GI->bJoinFailedFallback ? GI->LastJoinError : bClient ? TEXT("C04  已进入营地") : TEXT("C05  已取消"));
		DirectProbe.Reset();
		JoinStarted = -1;
		return true;
	}
	if (Elapsed > 3 && ProbeStatus.IsEmpty() && DirectProbe)
	{
		ProbeStatus = TEXT("D10  辅助端口未回复，继续尝试游戏连接");
		Record(ProbeStatus);
		DirectProbe.Reset();
	}
	if (bAccepted)
	{
		const FString Next = bClient ? TEXT("C03  正在同步角色和席位") : TEXT("C02  房主已允许连接，正在加载地图");
		if (Stage != Next) { Stage = Next; Record(Stage); }
	}
	if (Elapsed < (bAccepted ? 60.0 : 20.0) && GI->LastJoinError.IsEmpty()) { return true; }
	if (GI->LastJoinError.IsEmpty())
	{
		GI->LastJoinError = bAccepted ? TEXT("C21  已获准连接，但地图或角色同步超时。")
			: FString::Printf(TEXT("C20  连接 %s 超时。%s"), *GI->M2JoinAddress, *ProbeStatus);
	}
	Record(GI->LastJoinError);
	JoinStarted = -1;
	DirectProbe.Reset();
	GI->bWaitingForHostJoin = GI->bRoomTravelPending = true;
	GI->bMainMenuDone = false;
	if (Pending) { GEngine->CancelPending(World); }
	UGameplayStatics::OpenLevel(World, TEXT("/Game/Maps/Camp"), true);
	return true;
}

FString UStudyLanRoomSubsystem::HostEndpoints() const
{
	if (!bOwnsHostSession) { return {}; }
	const int32 Port = ListenPort(GetWorld());
	if (!Port) { return {}; }
	TArray<FString> Addresses;
	for (const FString& IP : HostIPs) { Addresses.Add(FString::Printf(TEXT("%s:%d"), *IP, Port)); }
	return FString::Join(Addresses, TEXT(" / "));
}

bool UStudyLanRoomSubsystem::PrepareDirectJoin(const FString& Input, const FString& Code, FString& Address)
{
	if (!IsValidCode(Code) || FindCompletion || CreateCompletion || bOwnsHostSession) { return false; }
	FString Host, Port;
	if (!Input.Split(TEXT(":"), &Host, &Port)) { Host = Input; Port = TEXT("7777"); }
	FIPv4Address IP;
	if (Host.Len() > 15 || !FIPv4Address::Parse(Host, IP) || IP.ToString() != Host ||
		!IsReachableLanCandidate(IP) || Port.IsEmpty() || Port.Len() > 5 || !Port.IsNumeric()) { return false; }
	const int32 Number = FCString::Atoi(*Port);
	if (Number < 1 || Number > 65535 || FString::FromInt(Number) != Port) { return false; }
	CloseJoinedVoiceRoom();
	bDirectVoice = true;
	PendingVoiceRoomCode = Code;
	Address = Host + TEXT(":") + Port;
	return true;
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

	Recent.Reset();
	Record(TEXT("H00  开始创建局域网房间"));
	HostIPs = AdvertisedAddresses;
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
	HostStarted = bSuccess ? FPlatformTime::Seconds() : -1;
	if (!bSuccess) { Record(TEXT("H04  发布失败，检查 UDP 14001 是否被占用")); }
	// Null auto-registers local talkers during CreateSession. Do not send in the menu.
	if (bSuccess)
	{
		StopDefaultRoomMicrophone(GetWorld());
		FString Code;
		if (const auto* Room = Session->GetNamedSession(NAME_GameSession);
			Room && Room->SessionSettings.Get(RoomCodeKey, Code))
		{
			Probe = MakeShared<FStudyLanProbe>(this, Code, true);
		}
	}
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
	if (FindCompletion || CreateCompletion || bOwnsHostSession)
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
	Probe = MakeShared<FStudyLanProbe>(this, Code, false);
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
		FinishFind(false, TEXT("无法启动搜房，请填写房主的直连地址。"));
	}
}

void UStudyLanRoomSubsystem::OnFindComplete(bool bSuccess)
{
	if (!FindCompletion) { return; }
	if (!bSuccess || !Search.IsValid() || !Session.IsValid())
	{
		FinishFind(false, TEXT("搜房失败，请填写房主的直连地址。"));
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
	if (Addresses.IsEmpty() && !bMatchingFull && Probe)
	{
		Addresses = Probe->Matches;
		UE_LOG(LogTemp, Log, TEXT("[RoomCode] Supplemental matches=%d"), Addresses.Num());
	}
	Record(FString::Printf(TEXT("D05  UE 返回 %d 个房间，匹配地址 %d，辅助回复 %d"), Search->SearchResults.Num(), Addresses.Num(), Probe ? Probe->Matches.Num() : 0));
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
		else
		{
			bDirectVoice = true;
			PendingVoiceRoomCode = SearchingCode;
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
		FinishFind(false, TEXT("D06  未收到匹配的房间。核对六位码，或同时填写房主 IP 和端口。"));
	}
}

void UStudyLanRoomSubsystem::FinishFind(bool bSuccess, const FString& Message)
{
	if (Session.IsValid() && FindHandle.IsValid())
	{
		Session->ClearOnFindSessionsCompleteDelegate_Handle(FindHandle);
	}
	FindHandle.Reset();
	if (!bOwnsHostSession) { Probe.Reset(); }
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
	if (!bOwnsHostSession) { Probe.Reset(); }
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
	if (bVoiceJoinAttempted || (!bDirectVoice && !PendingVoiceRoom.IsValid()) || PendingVoiceRoomCode != RoomCode ||
		CurrentSession->GetNamedSession(NAME_GameSession))
	{
		return false;
	}
	bVoiceJoinAttempted = true;
	// The configured Null subsystem's JoinSession is a synchronous, local metadata operation.
	// It does not initiate travel or bypass server PreLogin. Only confirmed-room players call this.
	bool bJoined = false;
	if (bDirectVoice)
	{
		// No search result exists on direct travel. Keep this client-only session private.
		FOnlineSessionSettings Local;
		Local.bIsLANMatch = false;
		Local.bShouldAdvertise = false;
		Local.NumPublicConnections = 4;
		bJoined = CurrentSession->CreateSession(0, NAME_GameSession, Local);
	}
	else
	{
		bJoined = CurrentSession->JoinSession(0, NAME_GameSession, *PendingVoiceRoom);
	}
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
	bDirectVoice = false;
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
		Record(TEXT("H99  房间已关闭"));
		ActivePort = 0;
		Connections.Reset();
		Probe.Reset();
		HostIPs.Reset();
		bOwnsHostSession = false;
		Session->DestroySession(NAME_GameSession);
	}
}

void UStudyLanRoomSubsystem::Deinitialize()
{
	FTSTicker::GetCoreTicker().RemoveTicker(Monitor);
	if (GEngine) { GEngine->OnTravelFailure().Remove(TravelErrors); }
	DirectProbe.Reset();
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

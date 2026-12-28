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

	bool IsReachableLanCandidate(const FIPv4Address& IP)
	{
		// 198.18/15 is a benchmarking/fake-IP range often used by tunnel
		// adapters. Never advertise it as the preferred peer LAN address.
		return IP.A != 0 && IP.A != 127 && IP.A < 224
			&& !(IP.A == 169 && IP.B == 254)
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
		// Prefer the OS default only if it is also a usable adapter on this machine.
		if (Result.Num() > 1)
		{
			Result.Sort([](const FIPv4Address& A, const FIPv4Address& B) { return A.Value < B.Value; });
			bool bBindAll = false;
			FIPv4Address Preferred;
			const auto Local = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->GetLocalHostAddr(*GWarn, bBindAll);
			if (FIPv4Address::Parse(Local->ToString(false), Preferred))
			{
				const int32 Idx = Result.IndexOfByKey(Preferred);
				if (Idx > 0) { Result.Swap(0, Idx); }
			}
		}
		return Result;
	}

	int32 ListenPort(UWorld* World)
	{
		UNetDriver* Driver = World && World->GetNetMode() == NM_ListenServer ? World->GetNetDriver() : nullptr;
		const auto Local = Driver ? Driver->GetLocalAddr() : nullptr;
		return Local ? Local->GetPort() : 0;
	}

	// Crockford Base32, most significant group first. The last symbol catches typos.
	constexpr TCHAR Alphabet[] = TEXT("0123456789ABCDEFGHJKMNPQRSTVWXYZ");
	constexpr int32 DefaultGamePort = 7777;

	FString EndpointCode(const FIPv4Address& IP, int32 Port)
	{
		if (!IsReachableLanCandidate(IP) || Port < 1 || Port > 65535) { return {}; }
		uint64 Payload = uint64(IP.A) << 24 | uint64(IP.B) << 16 | uint64(IP.C) << 8 | IP.D;
		const int32 Digits = Port == DefaultGamePort ? 7 : 10;
		if (Digits == 10) { Payload = (Payload << 16) | uint64(Port); }
		FString Result;
		uint32 Check = Digits;
		for (int32 I = Digits - 1; I >= 0; --I)
		{
			const uint32 Digit = (Payload >> (5 * I)) & 31;
			Result.AppendChar(Alphabet[Digit]);
			Check = (Check * 3 + Digit) & 31;
		}
		Result.AppendChar(Alphabet[Check]);
		return Result;
	}

	bool ReadEndpoint(const FString& Code, FString& Address)
	{
		if (Code.Len() != 8 && Code.Len() != 11) { return false; }
		uint64 Payload = 0;
		for (int32 I = 0; I < Code.Len() - 1; ++I)
		{
			const TCHAR* Digit = FCString::Strchr(Alphabet, Code[I]);
			if (!Digit || Digit - Alphabet >= 32) { return false; }
			Payload = (Payload << 5) | uint64(Digit - Alphabet);
		}
		const bool bCustom = Code.Len() == 11;
		const int32 Port = bCustom ? int32(Payload & 65535) : DefaultGamePort;
		if (bCustom) { Payload >>= 16; }
		if (Payload > MAX_uint32) { return false; }
		const FIPv4Address IP(uint8(Payload >> 24), uint8(Payload >> 16), uint8(Payload >> 8), uint8(Payload));
		if (EndpointCode(IP, Port) != Code) { return false; }
		Address = FString::Printf(TEXT("%s:%d"), *IP.ToString(), Port);
		return true;
	}
}

// The optional UDP diagnostic never gates the direct game connection.
class FStudyLanProbe : public FTSTickerObjectBase
{
	static constexpr uint16 Port = 14002;
	static constexpr int32 Size = 33;
	FUniqueSocket Socket;
	TWeakObjectPtr<UStudyLanRoomSubsystem> Owner;
	uint8 Query[Size] = {'S','T','D',2};
	FString DirectIP;
	int32 SendsLeft = 3;
	double NextSend = 0;
	double NextLog = 0;

public:
	explicit FStudyLanProbe(UStudyLanRoomSubsystem* Rooms, const FString& Target = {}, const FString& Code = {})
		: FTSTickerObjectBase(.08f), Owner(Rooms), DirectIP(Target)
	{
		const FGuid Id = FGuid::NewGuid();
		FMemory::Memcpy(Query + 4, &Id, 16);
		for (int32 I = 0; I < FMath::Min(Code.Len(), 11); ++I) { Query[20+I] = uint8(Code[I]); }
		FUdpSocketBuilder Builder(TEXT("Study LAN diagnostic"));
		Builder.AsNonBlocking();
		if (Target.IsEmpty()) { Builder.BoundToPort(Port); }
		Socket = FUniqueSocket(Builder.Build(), FSocketDeleter(ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)));
		Rooms->Record(!Socket ? TEXT("D01  辅助检查不可用，仍可直连")
			: Target.IsEmpty() ? TEXT("H01  已监听诊断 UDP 14002") : TEXT("D02  直连辅助检查 UDP 14002"));
	}

	virtual bool Tick(float) override
	{
		if (!Owner.IsValid() || !Socket) { return false; }
		const bool bHost = DirectIP.IsEmpty();
		const int32 GamePort = bHost ? ListenPort(Owner->GetWorld()) : 0;
		if (bHost && !GamePort) { return true; }
		const double Now = FPlatformTime::Seconds();
		auto Peer = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
		int32 Sent = 0;
		if (!bHost && SendsLeft > 0 && Now >= NextSend)
		{
			--SendsLeft;
			NextSend = Now + .45;
			bool bValid = false;
			Peer->SetIp(*DirectIP, bValid);
			Peer->SetPort(Port);
			if (!bValid || !Socket->SendTo(Query, Size, Sent, *Peer)) { Owner->Record(TEXT("D04  辅助查询发送失败")); }
		}
		for (int32 Budget = 0; Budget < 16; ++Budget)
		{
			uint8 Data[Size+1];
			int32 Read = 0;
			if (!Socket->RecvFrom(Data, sizeof(Data), Read, *Peer)) { break; }
			if (Read != Size) { continue; }
			if (bHost)
			{
				if (FMemory::Memcmp(Data, Query, 4) != 0) { continue; }
				FString Requested;
				for (int32 I = 20; I < 31 && Data[I]; ++I) { Requested.AppendChar(TCHAR(Data[I])); }
				const bool bOK = Owner->AcceptsCode(Requested);
				if (Now >= NextLog)
				{
					NextLog = Now + .35;
					Owner->Record(FString::Printf(TEXT("H02  %s  直连检查  %s"), *Peer->ToString(false),
						bOK ? TEXT("房间码匹配") : TEXT("房间码不符")));
				}
				Data[2] = bOK ? 'R' : 'N';
				Data[31] = uint8(GamePort >> 8);
				Data[32] = uint8(GamePort);
				if (!Socket->SendTo(Data, Size, Sent, *Peer)) { Owner->Record(TEXT("H03  辅助回包发送失败")); }
			}
			else
			{
				if (Peer->GetPort() != Port || Peer->ToString(false) != DirectIP || (Data[2] != 'R' && Data[2] != 'N')) { continue; }
				const bool bOK = Data[2] == 'R';
				Data[2] = 'D';
				if (FMemory::Memcmp(Data, Query, 31) != 0) { continue; }
				Owner->ProbeReply(Data[31] * 256 + Data[32], bOK);
				return false;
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
		*(HostCodes.IsEmpty() ? FString::Join(Recent, TEXT("\n")) : HostEndpoints() + TEXT("\n") + FString::Join(Recent, TEXT("\n"))), bFileOK ? TEXT("") : TEXT("日志未写入  "), *LogPath);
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
		DirectProbe = MakeShared<FStudyLanProbe>(this, IP, Code);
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
			HostCodes.Reset();
			for (const FString& Host : HostIPs)
			{
				FIPv4Address IP;
				if (FIPv4Address::Parse(Host, IP)) { HostCodes.Add(EndpointCode(IP, Port)); }
			}
			GI->M2RoomCode = HostCodes.IsEmpty() ? FString() : HostCodes[0];
			Probe.Reset();
			Probe = MakeShared<FStudyLanProbe>(this);
			Record(FString::Printf(TEXT("H10  游戏 UDP %d 已监听"), Port));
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
	for (int32 I = 0; I < HostCodes.Num(); ++I)
	{
		Addresses.Add(FString::Printf(TEXT("%s:%d  %s"), *HostIPs[I], Port, *DisplayCode(HostCodes[I])));
	}
	return FString::Join(Addresses, TEXT(" / "));
}

bool UStudyLanRoomSubsystem::PrepareDirectJoin(const FString& Code, FString& Address)
{
	if (CreateCompletion || bOwnsHostSession || !ReadEndpoint(Code, Address)) { return false; }
	CloseJoinedVoiceRoom();
	PendingVoiceRoomCode = Code;
	return true;
}

bool UStudyLanRoomSubsystem::AcceptsCode(const FString& Code) const
{
	return bOwnsHostSession && ActivePort > 0 && ActivePort == ListenPort(GetWorld()) && HostCodes.Contains(Code);
}

FString UStudyLanRoomSubsystem::NormalizeCode(const FString& In)
{
	FString Result;
	for (TCHAR C : In)
	{
		if (C == '-' || FChar::IsWhitespace(C)) { continue; }
		C = FChar::ToUpper(C);
		if (C == 'O') { C = '0'; }
		if (C == 'I' || C == 'L') { C = '1'; }
		Result.AppendChar(C);
		if (Result.Len() >= 12) { break; } // Keep overflow invalid, never truncate to a valid code.
	}
	return Result;
}

FString UStudyLanRoomSubsystem::DisplayCode(const FString& Code)
{
	return Code.Len() <= 4 ? Code : Code.Left(4) + TEXT("-") + Code.Mid(4,4)
		+ (Code.Len() > 8 ? TEXT("-") + Code.Mid(8) : FString());
}

void UStudyLanRoomSubsystem::CreateRoom(FCompletion Completion)
{
	if (CreateCompletion || bOwnsHostSession)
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
	// Null provides the local voice session only. No LAN beacon or discovery dependency.
	Settings.bIsLANMatch = false;
	Settings.bShouldAdvertise = false;
	Settings.bAllowJoinInProgress = true;
	Settings.NumPublicConnections = 4;
	HostIPs.Reset();
	for (const FIPv4Address& IP : LocalLanAddresses()) { HostIPs.Add(IP.ToString()); }
	if (HostIPs.IsEmpty())
	{
		Completion(false, TEXT("H05  没有可用的局域网 IPv4 地址，请连接 Wi-Fi 或网线后重试。"));
		return;
	}
	Recent.Reset();
	Record(TEXT("H00  开始创建局域网房间"));
	CreateCompletion = MoveTemp(Completion);
	CreateHandle = Session->AddOnCreateSessionCompleteDelegate_Handle(
		FOnCreateSessionCompleteDelegate::CreateUObject(this, &UStudyLanRoomSubsystem::OnCreateComplete));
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
	if (!bSuccess) { Record(TEXT("H04  创建本地会话失败")); }
	// Null auto-registers local talkers during CreateSession. Do not send in the menu.
	if (bSuccess)
	{
		StopDefaultRoomMicrophone(GetWorld());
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
	if (bVoiceJoinAttempted || PendingVoiceRoomCode != RoomCode ||
		CurrentSession->GetNamedSession(NAME_GameSession))
	{
		return false;
	}
	bVoiceJoinAttempted = true;
	FOnlineSessionSettings Local;
	Local.bIsLANMatch = false;
	Local.bShouldAdvertise = false;
	Local.NumPublicConnections = 4;
	const bool bJoined = CurrentSession->CreateSession(0, NAME_GameSession, Local);
	StopDefaultRoomMicrophone(World);
	bOwnsJoinedVoiceRoom = bJoined && CurrentSession->GetNamedSession(NAME_GameSession) != nullptr;
	if (bOwnsJoinedVoiceRoom)
	{
		Session = CurrentSession;
	}
	PendingVoiceRoomCode.Reset();
	UE_LOG(LogTemp, Log, TEXT("[RoomVoice] Local Null session ready=%d"), bOwnsJoinedVoiceRoom ? 1 : 0);
	return bOwnsJoinedVoiceRoom;
}

void UStudyLanRoomSubsystem::CloseJoinedVoiceRoom()
{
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
		Record(TEXT("H99  房间已关闭"));
		ActivePort = 0;
		Connections.Reset();
		Probe.Reset();
		HostIPs.Reset();
		HostCodes.Reset();
		bOwnsHostSession = false;
		Session->DestroySession(NAME_GameSession);
	}
}

void UStudyLanRoomSubsystem::Deinitialize()
{
	FTSTicker::GetCoreTicker().RemoveTicker(Monitor);
	if (GEngine) { GEngine->OnTravelFailure().Remove(TravelErrors); }
	DirectProbe.Reset();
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

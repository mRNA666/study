#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/EngineBaseTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "StudyLanRoomSubsystem.generated.h"

class FOnlineSessionSearch;
class FOnlineSessionSearchResult;
class IOnlineSession;
class FStudyLanProbe;

/**
 * A room code is an advertised LAN lookup key, not a public/cloud rendezvous
 * service. Discovery resolves it to the existing local listen server.
 */
UCLASS()
class STUDY_API UStudyLanRoomSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	using FCompletion = TFunction<void(bool, const FString&)>;
	static FString NormalizeCode(const FString& In);
	static bool IsValidCode(const FString& Code);
	static FString GenerateCode();

	void CreateRoom(const FString& Code, FCompletion Completion);
	void FindRoom(const FString& Code, FCompletion Completion);
	bool PrepareDirectJoin(const FString& Input, const FString& Code, FString& Address);
	FString HostEndpoints() const;
	void CancelSearch();
	void CloseHostedRoom();
	// After direct room travel succeeds, register the locally joined Null session for VOIP.
	bool EnsureJoinedVoiceRoom(const FString& RoomCode);
	void CloseJoinedVoiceRoom();

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	void Record(const FString& Line);
	void WatchJoin(const FString& Address, const FString& Code);
	FString JoinProgress() const;
	FString RoomHistory() const;
	void ProbeReply(int32 ActualPort, bool bCodeOK);

private:
	bool TickRoom(float);
	void OnTravelError(UWorld* World, ETravelFailure::Type Type, const FString& Detail);
	FTSTicker::FDelegateHandle Monitor;
	FDelegateHandle TravelErrors;
	TArray<FString> Recent;
	FString LogPath, Stage, ProbeStatus;
	double JoinStarted = -1, HostStarted = -1;
	int32 ActivePort = 0;
	bool bFileOK = true;
	TSet<TWeakObjectPtr<UNetConnection>> Connections;
	TSharedPtr<FStudyLanProbe> DirectProbe;

private:
	TSharedPtr<IOnlineSession, ESPMode::ThreadSafe> Session;
	TSharedPtr<FOnlineSessionSearch> Search;
	FDelegateHandle CreateHandle;
	FDelegateHandle FindHandle;
	FCompletion CreateCompletion;
	FCompletion FindCompletion;
	FString SearchingCode;
	TSharedPtr<FStudyLanProbe> Probe;
	TArray<FString> HostIPs;
	bool bDirectVoice = false;
	bool bOwnsHostSession = false;
	TSharedPtr<FOnlineSessionSearchResult> PendingVoiceRoom;
	FString PendingVoiceRoomCode;
	bool bOwnsJoinedVoiceRoom = false;
	bool bVoiceJoinAttempted = false;

	void OnCreateComplete(FName SessionName, bool bSuccess);
	void OnFindComplete(bool bSuccess);
	void FinishCreate(bool bSuccess, const FString& Message);
	void FinishFind(bool bSuccess, const FString& Message);
};

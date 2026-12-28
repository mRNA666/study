#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/EngineBaseTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "StudyLanRoomSubsystem.generated.h"

class IOnlineSession;
class FStudyLanProbe;

/** Local direct connections. Room codes encode a network endpoint, not identity. */
UCLASS()
class STUDY_API UStudyLanRoomSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	using FCompletion = TFunction<void(bool, const FString&)>;
	static FString NormalizeCode(const FString& In);
	static FString DisplayCode(const FString& Code);
	void CreateRoom(FCompletion Completion);
	bool PrepareDirectJoin(const FString& Code, FString& Address);
	bool AcceptsCode(const FString& Code) const;
	bool IsHostingRoom() const { return bOwnsHostSession; }
	FString HostEndpoints() const;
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

	TSharedPtr<IOnlineSession, ESPMode::ThreadSafe> Session;
	FDelegateHandle CreateHandle;
	FCompletion CreateCompletion;
	TSharedPtr<FStudyLanProbe> Probe;
	TArray<FString> HostIPs;
	TArray<FString> HostCodes;
	bool bOwnsHostSession = false;
	FString PendingVoiceRoomCode;
	bool bOwnsJoinedVoiceRoom = false;
	bool bVoiceJoinAttempted = false;

	void OnCreateComplete(FName SessionName, bool bSuccess);
	void FinishCreate(bool bSuccess, const FString& Message);
};

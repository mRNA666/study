#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "StudyLanRoomSubsystem.generated.h"

class FOnlineSessionSearch;
class FOnlineSessionSearchResult;
class IOnlineSession;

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
	void CancelSearch();
	void CloseHostedRoom();
	// After direct room travel succeeds, register the locally joined Null session for VOIP.
	bool EnsureJoinedVoiceRoom(const FString& RoomCode);
	void CloseJoinedVoiceRoom();

	virtual void Deinitialize() override;

private:
	TSharedPtr<IOnlineSession, ESPMode::ThreadSafe> Session;
	TSharedPtr<FOnlineSessionSearch> Search;
	FDelegateHandle CreateHandle;
	FDelegateHandle FindHandle;
	FCompletion CreateCompletion;
	FCompletion FindCompletion;
	FString SearchingCode;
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

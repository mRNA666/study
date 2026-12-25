#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineBaseTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "StudyReconnectSubsystem.generated.h"

class UNetDriver;

// Only a room-scoped reconnect credential and last-read bulletin cursor live here, in this process.
// No player assets, match snapshots or save files. The authoritative player stays on the host.
UCLASS()
class STUDY_API UStudyReconnectSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	FString MakeJoinURL(const FString& Address, const FString& RoomCode);
	void RememberCredential(const FGuid& Credential);
	FGuid GetCredential() const { return ReconnectCredential; }
	void ForgetCredential() { ReconnectCredential.Invalidate(); CredentialRoomCode.Reset(); LastReadMorningDay = 0; }
	int32 GetLastReadMorningDay() const { return ReconnectCredential.IsValid() ? LastReadMorningDay : 0; }
	void RememberReadMorningDay(int32 Day) { if (ReconnectCredential.IsValid()) { LastReadMorningDay = FMath::Max(LastReadMorningDay, Day); } }

private:
	void OnNetworkFailure(UWorld* World, UNetDriver* Driver, ENetworkFailure::Type Type, const FString& Error);
	FGuid ReconnectCredential;
	FString CredentialRoomCode;
	int32 LastReadMorningDay = 0;
	FDelegateHandle NetworkFailureHandle;
};


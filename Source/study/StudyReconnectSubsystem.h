#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineBaseTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "StudyReconnectSubsystem.generated.h"

class UNetDriver;

// Only an opaque, room-scoped credential lives here, in the current client process.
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
	void ForgetCredential() { ReconnectCredential.Invalidate(); CredentialRoomCode.Reset(); }

private:
	void OnNetworkFailure(UWorld* World, UNetDriver* Driver, ENetworkFailure::Type Type, const FString& Error);
	FGuid ReconnectCredential;
	FString CredentialRoomCode;
	FDelegateHandle NetworkFailureHandle;
};


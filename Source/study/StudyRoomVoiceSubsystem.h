#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Net/VoiceConfig.h"
#include "Interfaces/VoiceInterface.h"
#include "StudyRoomVoiceSubsystem.generated.h"

class APlayerController;
class AstudyMultiplayerPlayerState;
class AstudyGameState;
class UAudioComponent;
class USceneComponent;
class USoundWave;

/** Local-only receiver. Real voice samples remain entirely in UE's VOIP pipeline. */
UCLASS(Transient)
class STUDY_API UStudyProximityTalker : public UVOIPTalker
{
	GENERATED_BODY()

public:
	void UpdatePlayback(USceneComponent* Source, USoundAttenuation* SpatialSettings, float Gain);
	virtual void OnTalkingBegin(UAudioComponent* AudioComponent) override;
	virtual void OnTalkingEnd() override;
	virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
	float GetSpeechDisplayLevel(double Now) const;

private:
	void ApplyPlayback();
	void DetachMeter();
	void ClearMeter();
	void OnPlaybackEnvelope(const UAudioComponent* Source, const USoundWave* Wave, float Amplitude);
	FDelegateHandle EnvelopeHandle;
	double LastEnvelopeAt = -1.0;
	double LastVoicedAt = -1.0;
	float DisplayEnvelope = 0.f;
	TWeakObjectPtr<UAudioComponent> ActiveAudio;
	float DesiredGain = 0.f;
	float AppliedGain = -1.f;
};

/**
 * Room-scoped microphone state, proximity playback, and server-side far-voice routing.
 * No recorded clips, file logging, microphone sampling, or external voice services.
 */
UCLASS(Transient)
class STUDY_API UStudyRoomVoiceSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	// Editable project defaults in the implementation; Unreal distances are centimetres.
	static constexpr float FullVoiceDistanceCm = 400.f;
	static constexpr float MaxVoiceDistanceCm = 2400.f;
	static constexpr float ServerVoiceDistanceCm = 2500.f;

	virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return true; }

	static bool IsOpenMicSelected();
	void ApplyOpenMicSelection(bool bEnable);
	void ForceMute();
	bool IsMicrophoneOpen() const { return bTransmitting; }
	FString GetHudStatus() const;
	// Listener-local: no device sampling, network telemetry, or hard-coded speaking animation.
	float GetRemoteSpeechLevel(const AstudyMultiplayerPlayerState& Speaker) const;

private:
	void OnActivationChanged(bool bActive);
	void StopTransmit();
	void LeaveRoom();
	void RefreshRemoteTalkers(AstudyGameState& State, AstudyMultiplayerPlayerState& LocalState, APlayerController& PC);
	void UpdateServerVoiceRouting(AstudyGameState& State);
	void StartTransmit();
	float PlayerVoiceGain(const AstudyMultiplayerPlayerState& LocalState, const AstudyMultiplayerPlayerState& RemoteState) const;
	bool CanSendFrom(APlayerController& PC, const AstudyGameState& State) const;

	UPROPERTY(Transient)
	TObjectPtr<USoundAttenuation> SpatialAttenuation;
	UPROPERTY(Transient)
	TMap<FString, TObjectPtr<UStudyProximityTalker>> Talkers;
	TMap<FString, FUniqueNetIdPtr> RegisteredRemoteIds;
	TMap<TWeakObjectPtr<APlayerController>, TSet<FString>> ServerMuted;
	TWeakObjectPtr<APlayerController> LocalController;
	IOnlineVoicePtr Voice;

	FDelegateHandle ActivationHandle;
	double NextVoiceSetupTime = 0.0;
	double NextServerRoutingTime = 0.0;
	double NextRemoteUpdateTime = 0.0;
	int32 LocalUserIndex = INDEX_NONE;
	bool bEnteredRoom = false;
	bool bOpenMic = false;
	bool bRoomVoiceReady = false;
	bool bTransmitting = false;
	bool bMicUnavailable = false;
	bool bNeedKeyRelease = true;
	bool bLastKeyDown = false;
	bool bFreeStartAttempted = false;
	FString RemoteSpeakers;
};


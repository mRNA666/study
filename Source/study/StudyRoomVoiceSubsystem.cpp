#include "StudyRoomVoiceSubsystem.h"

#include "StudyLanRoomSubsystem.h"
#include "studyCharacter.h"
#include "studyGameInstance.h"
#include "studyGameState.h"
#include "studyMultiplayerPlayerState.h"
#include "BagHUD.h"
#include "Components/AudioComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/ConfigCacheIni.h"
#include "OnlineSubsystemUtils.h"
#include "Interfaces/OnlineSessionInterface.h"
#include "OnlineSessionSettings.h"
#include "Sound/SoundAttenuation.h"
#include "UnrealClient.h"

namespace
{
	const TCHAR* VoiceSettingsSection = TEXT("Study.RoomVoice");

	bool IsVoicePhase(const AstudyGameState& State)
	{
		return State.GetPhase() == EGamePhase::WaitingToStart || State.GetPhase() == EGamePhase::InProgress;
	}

	bool SameVoiceArea(const AstudyMultiplayerPlayerState& A, const AstudyMultiplayerPlayerState& B)
	{
		return A.GetZone() == B.GetZone() &&
			(!A.IsInMine() || (A.ActiveMineIndex != INDEX_NONE && A.ActiveMineIndex == B.ActiveMineIndex));
	}
}

void UStudyProximityTalker::UpdatePlayback(USceneComponent* Source, USoundAttenuation* SpatialSettings, float Gain)
{
	if (!IsValid(Source) || Settings.ComponentToAttachTo != Source || Gain <= 0.f)
	{
		ClearMeter();
	}
	Settings.ComponentToAttachTo = Source;
	Settings.AttenuationSettings = SpatialSettings;
	DesiredGain = IsValid(Source) ? FMath::Clamp(Gain, 0.f, 1.f) : 0.f;
	ApplyPlayback();
}

void UStudyProximityTalker::ApplyPlayback()
{
	if (UAudioComponent* Audio = ActiveAudio.Get())
	{
		if (IsValid(Settings.ComponentToAttachTo) && Audio->GetAttachParent() != Settings.ComponentToAttachTo)
		{
			Audio->AttachToComponent(Settings.ComponentToAttachTo, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
		}
		if (AppliedGain < 0.f || FMath::Abs(AppliedGain - DesiredGain) > 0.005f ||
			(DesiredGain <= 0.f && AppliedGain > 0.f))
		{
			Audio->SetVolumeMultiplier(DesiredGain);
			AppliedGain = DesiredGain;
		}
	}
}

void UStudyProximityTalker::OnTalkingBegin(UAudioComponent* AudioComponent)
{
	DetachMeter();
	ActiveAudio = AudioComponent;
	if (IsValid(AudioComponent))
	{
		// This is UE's decoded REMOTE playback component, never a local capture device.
		// USynthComponent already subscribes before playback begins, enabling this game-thread envelope.
		EnvelopeHandle = AudioComponent->OnAudioSingleEnvelopeValueNative.AddUObject(
			this, &UStudyProximityTalker::OnPlaybackEnvelope);
	}
	AppliedGain = -1.f;
	if (AudioComponent && Settings.AttenuationSettings)
	{
		AudioComponent->AdjustAttenuation(Settings.AttenuationSettings->Attenuation);
	}
	ApplyPlayback();
	Super::OnTalkingBegin(AudioComponent);
}

void UStudyProximityTalker::OnTalkingEnd()
{
	DetachMeter();
	AppliedGain = -1.f;
	Super::OnTalkingEnd();
}

void UStudyProximityTalker::ClearMeter()
{
	LastEnvelopeAt = -1.0;
	LastVoicedAt = -1.0;
	DisplayEnvelope = 0.f;
}

void UStudyProximityTalker::DetachMeter()
{
	if (UAudioComponent* Audio = ActiveAudio.Get())
	{
		Audio->OnAudioSingleEnvelopeValueNative.Remove(EnvelopeHandle);
	}
	EnvelopeHandle.Reset();
	ActiveAudio.Reset();
	ClearMeter();
}

void UStudyProximityTalker::OnComponentDestroyed(bool bDestroyingHierarchy)
{
	DetachMeter();
	Super::OnComponentDestroyed(bDestroyingHierarchy);
}

void UStudyProximityTalker::OnPlaybackEnvelope(const UAudioComponent* Source, const USoundWave*, float Amplitude)
{
	if (Source != ActiveAudio.Get() || DesiredGain <= 0.f || !FMath::IsFinite(Amplitude))
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	const bool bRecent = LastVoicedAt >= 0.0 && Now - LastVoicedAt < 0.16;
	// Hysteresis admits softer syllable tails once speech opens the gate, but not an open silent PTT.
	if (Amplitude >= (bRecent ? 0.003f : 0.007f))
	{
		LastVoicedAt = Now;
	}
	const bool bVoiced = LastVoicedAt >= 0.0 && Now - LastVoicedAt < 0.16;
	const float Db = 20.f * FMath::LogX(10.f, FMath::Max(Amplitude, 0.00001f));
	const float Target = bVoiced ? FMath::Clamp((Db + 51.f) / 37.f, 0.f, 1.f) : 0.f;
	const float Dt = LastEnvelopeAt >= 0.0 ? float(FMath::Clamp(Now - LastEnvelopeAt, 0.0, 0.20)) : 0.025f;
	const float TimeConstant = Target > DisplayEnvelope ? 0.025f : 0.085f;
	DisplayEnvelope += (Target - DisplayEnvelope) * (1.f - FMath::Exp(-Dt / TimeConstant));
	LastEnvelopeAt = Now;
}

float UStudyProximityTalker::GetSpeechDisplayLevel(double Now) const
{
	if (!ActiveAudio.IsValid() || DesiredGain <= 0.f || LastVoicedAt < 0.0 || LastEnvelopeAt < 0.0)
	{
		return 0.f;
	}
	// A timed-out packet stream must never leave a badge frozen, even if End arrives late.
	const float Fade = float(FMath::Clamp((0.22 - (Now - LastVoicedAt)) / 0.08, 0.0, 1.0));
	return DisplayEnvelope * Fade;
}

bool UStudyRoomVoiceSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UStudyRoomVoiceSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UStudyRoomVoiceSubsystem, STATGROUP_Tickables);
}

bool UStudyRoomVoiceSubsystem::IsOpenMicSelected()
{
	bool bEnabled = false;
	if (GConfig)
	{
		GConfig->GetBool(VoiceSettingsSection, TEXT("OpenMic"), bEnabled, GGameUserSettingsIni);
	}
	return bEnabled;
}

void UStudyRoomVoiceSubsystem::ApplyOpenMicSelection(bool bEnable)
{
	// Only an explicit settings click invokes this method. The settings menu itself is always muted.
	ForceMute();
	bOpenMic = bEnable;
	if (GConfig)
	{
		GConfig->SetBool(VoiceSettingsSection, TEXT("OpenMic"), bEnable, GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
}

void UStudyRoomVoiceSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	bOpenMic = IsOpenMicSelected();
	if (FSlateApplication::IsInitialized())
	{
		ActivationHandle = FSlateApplication::Get().OnApplicationActivationStateChanged().AddUObject(
			this, &UStudyRoomVoiceSubsystem::OnActivationChanged);
	}
}

void UStudyRoomVoiceSubsystem::Deinitialize()
{
	if (ActivationHandle.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().OnApplicationActivationStateChanged().Remove(ActivationHandle);
	}
	LeaveRoom();
	ServerMuted.Reset();
	Super::Deinitialize();
}

void UStudyRoomVoiceSubsystem::OnActivationChanged(bool bActive)
{
	if (!bActive)
	{
		ForceMute();
	}
}

void UStudyRoomVoiceSubsystem::ForceMute()
{
	StopTransmit();
	bNeedKeyRelease = true;
	bFreeStartAttempted = false;
}

void UStudyRoomVoiceSubsystem::StartTransmit()
{
	if (!Voice.IsValid() || LocalUserIndex != 0 || !bRoomVoiceReady || bTransmitting)
	{
		return;
	}
	// Null session registration prepares a capture device; do not request any capture
	// until the local user holds V or has explicitly selected free-mic in Settings.
	if (!Voice->RegisterLocalTalker(static_cast<uint32>(LocalUserIndex)))
	{
		Voice->StopNetworkedVoice(static_cast<uint8>(LocalUserIndex));
		Voice->ClearVoicePackets();
		bMicUnavailable = true;
		return;
	}
	Voice->StartNetworkedVoice(static_cast<uint8>(LocalUserIndex));
	bMicUnavailable = false;
	bTransmitting = true;
}

void UStudyRoomVoiceSubsystem::StopTransmit()
{
	if (bTransmitting && Voice.IsValid() && LocalUserIndex == 0)
	{
		Voice->StopNetworkedVoice(static_cast<uint8>(LocalUserIndex));
		Voice->ClearVoicePackets();
	}
	bTransmitting = false;
}

void UStudyRoomVoiceSubsystem::LeaveRoom()
{
	ForceMute();
	if (Voice.IsValid())
	{
		if (LocalUserIndex == 0)
		{
			Voice->StopNetworkedVoice(static_cast<uint8>(LocalUserIndex));
			Voice->ClearVoicePackets();
		}
		for (const auto& Entry : RegisteredRemoteIds)
		{
			if (Entry.Value.IsValid())
			{
				Voice->UnregisterRemoteTalker(*Entry.Value);
			}
		}
	}
	for (const auto& Entry : Talkers)
	{
		if (IsValid(Entry.Value))
		{
			Entry.Value->UpdatePlayback(nullptr, SpatialAttenuation, 0.f);
			Entry.Value->DestroyComponent();
		}
	}
	RegisteredRemoteIds.Reset();
	Talkers.Reset();
	RemoteSpeakers.Reset();
	Voice.Reset();
	if (bEnteredRoom && GetWorld() && GetWorld()->GetGameInstance())
	{
		if (UStudyLanRoomSubsystem* Rooms = GetWorld()->GetGameInstance()->GetSubsystem<UStudyLanRoomSubsystem>())
		{
			Rooms->CloseJoinedVoiceRoom();
		}
	}
	bEnteredRoom = false;
	bRoomVoiceReady = false;
	bMicUnavailable = false;
	LocalController.Reset();
	LocalUserIndex = INDEX_NONE;
	bLastKeyDown = false;
	NextVoiceSetupTime = 0.0;
	NextRemoteUpdateTime = 0.0;
}

bool UStudyRoomVoiceSubsystem::CanSendFrom(APlayerController& PC, const AstudyGameState& State) const
{
	UWorld* World = GetWorld();
	if (!World || World->IsPaused() || !IsVoicePhase(State) || PC.ShouldShowMouseCursor() ||
		!FSlateApplication::IsInitialized() || !FSlateApplication::Get().IsActive())
	{
		return false;
	}
	const ULocalPlayer* LP = PC.GetLocalPlayer();
	const UGameViewportClient* ViewportClient = LP ? LP->ViewportClient : nullptr;
	FViewport* Viewport = ViewportClient ? ViewportClient->Viewport : nullptr;
	if (!Viewport || !Viewport->HasFocus() || !Viewport->IsForegroundWindow())
	{
		return false;
	}
	const AstudyCharacter* Character = Cast<AstudyCharacter>(PC.GetPawn());
	if (!Character || Character->IsGameplayInputBlocked() || Character->IsDialogOpen())
	{
		return false;
	}
	const ABagHUD* HUD = Cast<ABagHUD>(PC.GetHUD());
	return !HUD || (!HUD->IsMenuOpen() && !HUD->IsHandicraftPanelOpen());
}

float UStudyRoomVoiceSubsystem::PlayerVoiceGain(const AstudyMultiplayerPlayerState& LocalState,
	const AstudyMultiplayerPlayerState& RemoteState) const
{
	const APawn* LocalPawn = LocalState.GetPawn();
	const APawn* RemotePawn = RemoteState.GetPawn();
	if (!LocalPawn || !RemotePawn || !SameVoiceArea(LocalState, RemoteState))
	{
		return 0.f;
	}
	const float DistanceCm = FVector::Distance(LocalPawn->GetActorLocation(), RemotePawn->GetActorLocation());
	const float T = FMath::Clamp((DistanceCm - FullVoiceDistanceCm) /
		(MaxVoiceDistanceCm - FullVoiceDistanceCm), 0.f, 1.f);
	// One predictable quadratic volume curve, not a second multiplication of built-in attenuation.
	return FMath::Square(1.f - T);
}

float UStudyRoomVoiceSubsystem::GetRemoteSpeechLevel(const AstudyMultiplayerPlayerState& Speaker) const
{
	const UWorld* World = GetWorld();
	APlayerController* PC = LocalController.Get();
	const AstudyMultiplayerPlayerState* Listener = PC ? PC->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
	const AstudyGameState* State = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const UstudyGameInstance* GI = World ? Cast<UstudyGameInstance>(World->GetGameInstance()) : nullptr;
	if (!bEnteredRoom || !bRoomVoiceReady || !Voice.IsValid() || !World || World->IsPaused() || !State ||
		!IsVoicePhase(*State) || !GI || !GI->bMultiplayerMode || GI->bRoomTravelPending || GI->bWaitingForHostJoin ||
		LocalUserIndex < 0 || !Listener || Listener == &Speaker || !Speaker.IsAlive() || !Speaker.GetUniqueId().IsValid() ||
		PlayerVoiceGain(*Listener, Speaker) <= 0.f)
	{
		return 0.f;
	}
	const FUniqueNetIdPtr Id = Speaker.GetUniqueId().GetUniqueNetId();
	if (!Id.IsValid() || PC->IsPlayerMuted(*Id) || Voice->IsMuted(uint32(LocalUserIndex), *Id)) { return 0.f; }
	const UStudyProximityTalker* Talker = Talkers.FindRef(Id->ToString());
	return IsValid(Talker) && Talker->GetOwner() == &Speaker ? Talker->GetSpeechDisplayLevel(FPlatformTime::Seconds()) : 0.f;
}

void UStudyRoomVoiceSubsystem::RefreshRemoteTalkers(AstudyGameState& State,
	AstudyMultiplayerPlayerState& LocalState, APlayerController& PC)
{
	if (!SpatialAttenuation)
	{
		SpatialAttenuation = NewObject<USoundAttenuation>(this);
		SpatialAttenuation->Attenuation.bSpatialize = true;
		SpatialAttenuation->Attenuation.bAttenuate = false; // Explicit gain above, while UE supplies spatial positioning.
	}
	TSet<FString> CurrentIds;
	TArray<FString> Speaking;
	for (APlayerState* Raw : State.PlayerArray)
	{
		AstudyMultiplayerPlayerState* Remote = Cast<AstudyMultiplayerPlayerState>(Raw);
		if (!IsValid(Remote) || Remote == &LocalState || !Remote->GetUniqueId().IsValid())
		{
			continue;
		}
		const FUniqueNetIdPtr Id = Remote->GetUniqueId().GetUniqueNetId();
		if (!Id.IsValid())
		{
			continue;
		}
		const FString Key = Id->ToString();
		CurrentIds.Add(Key);
		UStudyProximityTalker* Talker = Talkers.FindRef(Key);
		// Reconnect/seamless travel may assign the same NetId to a new PlayerState.
		if (IsValid(Talker) && Talker->GetOwner() != Remote)
		{
			Talker->UpdatePlayback(nullptr, SpatialAttenuation, 0.f);
			Talker->DestroyComponent();
			Talker = nullptr;
		}
		if (!IsValid(Talker))
		{
			Talker = NewObject<UStudyProximityTalker>(Remote);
			Talker->RegisterComponent();
			Talker->RegisterWithPlayerState(Remote);
			Talkers.Add(Key, Talker);
		}
		if (Voice.IsValid() && bRoomVoiceReady && !RegisteredRemoteIds.Contains(Key))
		{
			Voice->RegisterRemoteTalker(*Id);
			RegisteredRemoteIds.Add(Key, Id);
		}
		const float Gain = IsVoicePhase(State) ? PlayerVoiceGain(LocalState, *Remote) : 0.f;
		USceneComponent* Source = Remote->GetPawn() ? Remote->GetPawn()->GetRootComponent() : nullptr;
		Talker->UpdatePlayback(Source, SpatialAttenuation, Gain);
		if (GetRemoteSpeechLevel(*Remote) > 0.01f)
		{
			Speaking.Add(Remote->GetPlayerName());
		}
	}
	for (auto It = Talkers.CreateIterator(); It; ++It)
	{
		if (!CurrentIds.Contains(It.Key()))
		{
			if (IsValid(It.Value()))
			{
				It.Value()->UpdatePlayback(nullptr, SpatialAttenuation, 0.f);
				It.Value()->DestroyComponent();
			}
			if (const FUniqueNetIdPtr* Id = RegisteredRemoteIds.Find(It.Key()))
			{
				if (Voice.IsValid() && Id->IsValid())
				{
					Voice->UnregisterRemoteTalker(**Id);
				}
			}
			RegisteredRemoteIds.Remove(It.Key());
			It.RemoveCurrent();
		}
	}
	RemoteSpeakers = FString::Join(Speaking, TEXT(" / "));
}
void UStudyRoomVoiceSubsystem::UpdateServerVoiceRouting(AstudyGameState& State)
{
	UWorld* World = GetWorld();
	if (!World || World->GetNetMode() == NM_Client)
	{
		return;
	}
	TArray<APlayerController*> Players;
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* PC = It->Get();
		if (PC && PC->GetPlayerState<AstudyMultiplayerPlayerState>())
		{
			Players.Add(PC);
		}
	}
	TSet<TWeakObjectPtr<APlayerController>> Present;
	for (APlayerController* Listener : Players)
	{
		const AstudyMultiplayerPlayerState* Receiver = Listener->GetPlayerState<AstudyMultiplayerPlayerState>();
		const TWeakObjectPtr<APlayerController> Key(Listener);
		Present.Add(Key);
		TSet<FString>& OldMuted = ServerMuted.FindOrAdd(Key);
		TSet<FString> NewMuted;
		for (APlayerController* Sender : Players)
		{
			if (Sender == Listener)
			{
				continue;
			}
			const AstudyMultiplayerPlayerState* Speaker = Sender->GetPlayerState<AstudyMultiplayerPlayerState>();
			if (!Speaker || !Speaker->GetUniqueId().IsValid() || !Speaker->GetUniqueId().GetUniqueNetId().IsValid())
			{
				continue;
			}
			const FUniqueNetIdRepl& Id = Speaker->GetUniqueId();
			const FString SenderKey = Id.GetUniqueNetId()->ToString();
			const APawn* From = Sender->GetPawn();
			const APawn* To = Listener->GetPawn();
			const bool bBlock = !IsVoicePhase(State) || !Receiver || !From || !To ||
				!SameVoiceArea(*Receiver, *Speaker) ||
				FVector::DistSquared(From->GetActorLocation(), To->GetActorLocation()) >
					FMath::Square(ServerVoiceDistanceCm);
			if (bBlock)
			{
				NewMuted.Add(SenderKey);
				if (!OldMuted.Contains(SenderKey))
				{
					// This uses UE's gameplay mute reason only; it never removes a player's manual mute.
					Listener->GameplayMutePlayer(Id);
				}
			}
			else if (OldMuted.Contains(SenderKey))
			{
				Listener->GameplayUnmutePlayer(Id);
			}
		}
		OldMuted = MoveTemp(NewMuted);
	}
	for (auto It = ServerMuted.CreateIterator(); It; ++It)
	{
		if (!Present.Contains(It.Key()))
		{
			It.RemoveCurrent();
		}
	}
}

void UStudyRoomVoiceSubsystem::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	AstudyGameState* State = World->GetGameState<AstudyGameState>();
	const ENetMode NetMode = World->GetNetMode();
	if (NetMode != NM_Standalone && NetMode != NM_Client && State && Now >= NextServerRoutingTime)
	{
		NextServerRoutingTime = Now + 0.15;
		UpdateServerVoiceRouting(*State);
	}
	if (NetMode != NM_Client && NetMode != NM_ListenServer)
	{
		if (bEnteredRoom) { LeaveRoom(); }
		return;
	}
	UstudyGameInstance* GI = Cast<UstudyGameInstance>(World->GetGameInstance());
	APlayerController* PC = GI ? GI->GetFirstLocalPlayerController(World) : nullptr;
	AstudyMultiplayerPlayerState* LocalState = PC ? PC->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
	if (!GI || !GI->bMultiplayerMode || !PC || !PC->IsLocalController() || !PC->GetLocalPlayer() ||
		!State || !LocalState || LocalState->GetSlotIndex() < 0 || !LocalState->GetUniqueId().IsValid())
	{
		if (bEnteredRoom)
		{
			// A temporary Pawn/PlayerState loss cannot leave a microphone open.
			ForceMute();
		}
		return;
	}
	if (LocalController.IsValid() && LocalController.Get() != PC)
	{
		LeaveRoom();
	}
	bEnteredRoom = true;
	LocalController = PC;
	LocalUserIndex = PC->GetLocalPlayer()->GetControllerId();
	if (!bRoomVoiceReady && LocalUserIndex == 0 && Now >= NextVoiceSetupTime)
	{
		NextVoiceSetupTime = Now + 0.75;
		UStudyLanRoomSubsystem* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>();
		// A LAN client uses the existing direct travel to join gameplay. Subscribe its
		// local Null session only after the server accepted the connection.
		const bool bSessionReady = NetMode == NM_ListenServer || (Rooms && Rooms->EnsureJoinedVoiceRoom(GI->M2RoomCode));
		const IOnlineSessionPtr Session = Online::GetSessionInterface(World);
		if (bSessionReady && Session.IsValid() && Session->GetNamedSession(NAME_GameSession))
		{
			Voice = Online::GetVoiceInterface(World);
			if (Voice.IsValid())
			{
				// Session setup may register local talkers. Keep sending disabled.
				Voice->StopNetworkedVoice(static_cast<uint8>(LocalUserIndex));
				Voice->ClearVoicePackets();
				bRoomVoiceReady = true;
			}
		}
	}
	if (Now >= NextRemoteUpdateTime)
	{
		NextRemoteUpdateTime = Now + 0.08;
		RefreshRemoteTalkers(*State, *LocalState, *PC);
	}
	const bool bKeyDown = PC->IsInputKeyDown(EKeys::V);
	const bool bAllowed = bRoomVoiceReady && !GI->bRoomTravelPending && !GI->bWaitingForHostJoin &&
		CanSendFrom(*PC, *State);
	if (!bAllowed)
	{
		ForceMute();
		bLastKeyDown = bKeyDown;
		return;
	}
	if (bOpenMic)
	{
		if (!bTransmitting && !bFreeStartAttempted)
		{
			bFreeStartAttempted = true;
			StartTransmit();
		}
	}
	else
	{
		if (!bKeyDown)
		{
			StopTransmit();
			bNeedKeyRelease = false;
		}
		else if (!bNeedKeyRelease && !bLastKeyDown)
		{
			StartTransmit();
		}
	}
	bLastKeyDown = bKeyDown;
}

FString UStudyRoomVoiceSubsystem::GetHudStatus() const
{
	if (!bEnteredRoom)
	{
		return FString();
	}
	FString Status;
	if (!bRoomVoiceReady)
	{
		Status = TEXT("\u8bed\u97f3\uff1a\u8fde\u63a5\u4e2d\u6216\u4e0d\u53ef\u7528");
	}
	else if (bMicUnavailable)
	{
		Status = TEXT("\u9ea6\u514b\u98ce\u4e0d\u53ef\u7528");
	}
	else if (bTransmitting)
	{
		Status = bOpenMic ? TEXT("\u81ea\u7531\u9ea6\uff1a\u5df2\u5f00\u542f") :
			TEXT("\u9ea6\u514b\u98ce\uff1a\u5df2\u5f00\u542f\uff08\u677e\u5f00 V \u9759\u97f3\uff09");
	}
	else
	{
		Status = bOpenMic ? TEXT("\u81ea\u7531\u9ea6\uff1a\u5df2\u9759\u97f3") :
			TEXT("\u9ea6\u514b\u98ce\uff1a\u5df2\u9759\u97f3\uff08\u6309\u4f4f V \u53d1\u8a00\uff09");
	}
	if (!RemoteSpeakers.IsEmpty())
	{
		Status += FString::Printf(TEXT("  |  \u9644\u8fd1\u53d1\u8a00\uff1a%s"), *RemoteSpeakers);
	}
	return Status;
}


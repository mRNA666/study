// Visual-only mining presentation. The existing authoritative SDF dig remains
// unchanged; replicated tool level selects the same authored mesh on all views.

#include "studyCharacter.h"
#include "studyGameInstance.h"
#include "studyMultiplayerPlayerState.h"
#include "StudyPlayerIdentity.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimMontage.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Camera/CameraComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "TimerManager.h"

namespace
{
	const TCHAR* PickaxeNames[] =
	{
		TEXT("SM_Pickaxe_T1_Iron"),
		TEXT("SM_Pickaxe_T2_Steel"),
		TEXT("SM_Pickaxe_T3_Alloy"),
		TEXT("SM_Pickaxe_T4_Diamond")
	};
	static_assert(UE_ARRAY_COUNT(PickaxeNames) == StudyRules::MaxMiningToolLevel);

	template <typename T>
	T* MiningAsset(const TCHAR* Name)
	{
		return LoadObject<T>(nullptr, *FString::Printf(TEXT("/Game/Pickaxe/Animations/OneHand/%s.%s"), Name, Name));
	}

	UStaticMesh* LoadPickaxeVisual(int32 Level)
	{
		const TCHAR* Name = PickaxeNames[FMath::Clamp(Level, StudyRules::StartingMiningToolLevel, StudyRules::MaxMiningToolLevel) - 1];
		if (UStaticMesh* Optimized = LoadObject<UStaticMesh>(nullptr,
			*FString::Printf(TEXT("/Game/Pickaxe/Optimized/%s.%s"), Name, Name)))
		{
			return Optimized;
		}
		// Retain the original project assets as a visual fallback.
		return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Game/Pickaxe/%s.%s"), Name, Name));
	}

	bool HasGrip(const USkeletalMeshComponent* Mesh, FName Grip)
	{
		return Mesh && Mesh->GetSkeletalMeshAsset() && !Grip.IsNone() && Mesh->DoesSocketExist(Grip);
	}

	bool EnsureMiningAttachment(UStaticMeshComponent* Tool, USceneComponent* Parent, FName Socket,
		const FVector& Offset, const FRotator& Rotation, bool bForceLocalTransform = false)
	{
		if (!Tool || !Parent) { return false; }
		if (!Socket.IsNone() && !HasGrip(Cast<USkeletalMeshComponent>(Parent), Socket)) { return false; }
		const bool bChanged = Tool->GetAttachParent() != Parent || Tool->GetAttachSocketName() != Socket;
		if (bChanged && !Tool->AttachToComponent(Parent, FAttachmentTransformRules::SnapToTargetNotIncludingScale, Socket))
		{
			return false;
		}
		if (bChanged || bForceLocalTransform) { Tool->SetRelativeLocationAndRotation(Offset, Rotation); }
		return true;
	}

	const FVector FallbackFirstPersonLocation(42.f, 22.f, -24.f);
	const FRotator FallbackFirstPersonRotation(-25.f, 0.f, -15.f);
}

void AstudyCharacter::CreateMiningVisualComponents()
{
	// The authored grip contract is in original Manny hand_r coordinates. The
	// four UE imports keep shaft +Z but rotate the tool head span from X to Y.
	const FQuat AuthoredGrip(-0.09865408, -0.05746815, 0.99239522, -0.04600555);
	PickaxeGripRotation = (AuthoredGrip * FQuat(FVector::UpVector, HALF_PI)).Rotator();
	MiningFirstPersonArms = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MiningFirstPersonArms"));
	MiningFirstPersonArms->SetupAttachment(FirstPersonCameraComponent);
	MiningFirstPersonArms->SetOnlyOwnerSee(true);
	MiningFirstPersonArms->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::FirstPerson;
	MiningFirstPersonArms->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	MiningFirstPersonArms->SetGenerateOverlapEvents(false);
	MiningFirstPersonArms->SetCastShadow(false);
	MiningFirstPersonArms->SetVisibility(false);
	MiningFirstPersonArms->SetComponentTickEnabled(false);
	MiningFirstPersonArms->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;

	FirstPersonPickaxe = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("FirstPersonPickaxe"));
	// Default subobjects are registered before BeginPlay has loaded the arms mesh.
	// A socket on an empty component causes engine queries on every transform update,
	// forever on a dedicated server. Runtime rendering attaches only a verified grip.
	FirstPersonPickaxe->SetupAttachment(FirstPersonCameraComponent);
	FirstPersonPickaxe->SetOnlyOwnerSee(true);
	FirstPersonPickaxe->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::FirstPerson;
	FirstPersonPickaxe->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FirstPersonPickaxe->SetGenerateOverlapEvents(false);
	FirstPersonPickaxe->SetCastShadow(false);
	FirstPersonPickaxe->SetRelativeScale3D(FVector(PickaxeModelScale));
	FirstPersonPickaxe->SetVisibility(false);

	ThirdPersonPickaxe = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ThirdPersonPickaxe"));
	ThirdPersonPickaxe->SetupAttachment(GetCapsuleComponent());
	ThirdPersonPickaxe->SetOwnerNoSee(true);
	ThirdPersonPickaxe->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ThirdPersonPickaxe->SetGenerateOverlapEvents(false);
	ThirdPersonPickaxe->SetRelativeScale3D(FVector(PickaxeModelScale));
	ThirdPersonPickaxe->SetVisibility(false);
}

USkeletalMeshComponent* AstudyCharacter::GetMiningWorldMesh() const
{
	return GetMesh() && GetMesh()->GetSkeletalMeshAsset() ? GetMesh() : MultiplayerMannequinBody.Get();
}

void AstudyCharacter::InitializeMiningVisuals()
{
	if (GetNetMode() == NM_DedicatedServer) { return; }
	if (!MiningFirstPersonArms || !FirstPersonPickaxe || !ThirdPersonPickaxe) { return; }
	USkeletalMesh* Arms = MiningFirstPersonArms->GetSkeletalMeshAsset();
	if (!Arms)
	{
		Arms = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/PlayerMiner/SK_MinerArms.SK_MinerArms"));
		MiningFirstPersonArms->SetSkeletalMeshAsset(Arms);
	}
	MiningFPIdle = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_FP_Idle"));
	MiningFPSwing = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_FP_Swing"));
	MiningTPSwing = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_Swing"));
	MiningTPIdle = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_Idle"));
	MiningTPCrouchIdle = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_CrouchIdle"));
	MiningTPCrouchSwing = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_CrouchSwing"));
	MiningTPCrouchWalk = {
		MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_CrouchWalkFwd")),
		MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_CrouchWalkBack")),
		MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_CrouchWalkLeft")),
		MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_CrouchWalkRight"))
	};

	if (Arms)
	{
		MiningFirstPersonArms->SetComponentTickEnabled(false);
		// The arm rig and its socket tool get the same uniform visual scale as
		// the dressed player. Scale the original root-to-camera offset too, so the
		// proportion and screen-space framing remain unchanged after lowering the eyes.
		const float VisualScale = GetMesh() ? GetMesh()->GetRelativeScale3D().X : 1.f;
		MiningFirstPersonArms->SetRelativeScale3D(FVector(VisualScale));
		MiningFirstPersonArms->SetRelativeLocationAndRotation(MiningArmsCameraLocation * VisualScale, MiningArmsCameraRotation);
		MiningFirstPersonArms->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		// Hide the original owner-only pixels only when the dedicated arm rig
		// actually supplies the authored grip; do not hide a useful fallback mesh.
		if (HasGrip(MiningFirstPersonArms, PickaxeGripBone) && FirstPersonMesh && FirstPersonMesh->GetSkeletalMeshAsset())
		{
			FirstPersonMesh->SetVisibility(false, false);
			FirstPersonMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		}
	}
	// Reset old serialized/default attachments to socket-free parents first.
	// Refresh will defer owner-only hand binding until possession has resolved.
	EnsureMiningAttachment(FirstPersonPickaxe, FirstPersonCameraComponent, NAME_None,
		FallbackFirstPersonLocation, FallbackFirstPersonRotation, true);
	EnsureMiningAttachment(ThirdPersonPickaxe, GetCapsuleComponent(), NAME_None,
		FVector::ZeroVector, FRotator::ZeroRotator, true);
	// The grip stays fixed; scaling the mesh around its authored pivot
	// keeps the small tool centered in the right palm at every upgrade tier.
	const FVector HeldScale(FMath::Clamp(PickaxeModelScale, 0.2f, 1.5f));
	FirstPersonPickaxe->SetRelativeScale3D(HeldScale);
	ThirdPersonPickaxe->SetRelativeScale3D(HeldScale);
	RefreshMiningToolVisuals();
}

void AstudyCharacter::RefreshMiningToolVisuals()
{
	if (GetNetMode() == NM_DedicatedServer || !FirstPersonPickaxe || !ThirdPersonPickaxe || !MiningFirstPersonArms)
	{
		return;
	}
	int32 Level = StudyRules::StartingMiningToolLevel;
	int32 ColorIndex = INDEX_NONE;
	if (const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		Level = PS->MiningToolLevel; // Authoritative replicated level, also for other players.
		ColorIndex = PS->NameColorIndex;
	}
	else if (GetNetMode() == NM_Standalone)
	{
		if (const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
		{
			Level = GI->MiningToolLevel;
			ColorIndex = GI->LocalNameColorIndex;
		}
	}
	Level = FMath::Clamp(Level, StudyRules::StartingMiningToolLevel, StudyRules::MaxMiningToolLevel);
	if (DisplayedMiningToolLevel != Level)
	{
		UStaticMesh* Model = LoadPickaxeVisual(Level);
		FirstPersonPickaxe->SetStaticMesh(Model);
		ThirdPersonPickaxe->SetStaticMesh(Model);
		DisplayedMiningToolLevel = Level;
		UE_LOG(LogTemplateCharacter, Log, TEXT("[MiningVisual] %s level=%d model=%s"),
			*GetName(), Level, *GetNameSafe(Model));
	}
	USkeletalMeshComponent* Body = GetMiningWorldMesh();
	// The player state can arrive after the pawn, including when a seat reconnects.
	if (Body && ColorIndex != INDEX_NONE && ColorIndex != DisplayedMinerColor)
	{
		const FLinearColor Color = StudyPlayerIdentity::Color(ColorIndex);
		Body->SetVectorParameterValueOnMaterials(TEXT("MinerColor"), FVector(Color.R, Color.G, Color.B));
		DisplayedMinerColor = ColorIndex;
	}
	const FVector HeldScale(FMath::Clamp(PickaxeModelScale, 0.2f, 1.5f));
	const bool bWorldGripAttached = EnsureMiningAttachment(ThirdPersonPickaxe, Body, PickaxeGripBone,
		PickaxeGripLocation, PickaxeGripRotation);
	if (!bWorldGripAttached)
	{
		// No valid hand on the visible body: keep the hidden tool off its missing socket.
		EnsureMiningAttachment(ThirdPersonPickaxe, GetCapsuleComponent(), NAME_None,
			FVector::ZeroVector, FRotator::ZeroRotator);
	}
	ThirdPersonPickaxe->SetRelativeScale3D(HeldScale);
	ThirdPersonPickaxe->SetVisibility(!bInBed && bWorldGripAttached && ThirdPersonPickaxe->GetStaticMesh());

	const bool bLocal = !bInBed && IsLocallyControlled();
	const bool bShowArms = bLocal && HasGrip(MiningFirstPersonArms, PickaxeGripBone);
	USkeletalMeshComponent* OwnerGrip = bShowArms ? MiningFirstPersonArms.Get()
		: (bLocal && HasGrip(FirstPersonMesh, PickaxeGripBone) ? FirstPersonMesh : nullptr);
	bool bOwnerToolAttached = false;
	if (OwnerGrip)
	{
		bOwnerToolAttached = EnsureMiningAttachment(FirstPersonPickaxe, OwnerGrip, PickaxeGripBone,
			PickaxeGripLocation, PickaxeGripRotation);
	}
	if (!bOwnerToolAttached)
	{
		// No owner at spawn, remote pawn, or missing art: a plain camera attachment
		// cannot evaluate a hand bone. The local tool-only fallback stays visible.
		bOwnerToolAttached = EnsureMiningAttachment(FirstPersonPickaxe, FirstPersonCameraComponent, NAME_None,
			FallbackFirstPersonLocation, FallbackFirstPersonRotation);
	}
	FirstPersonPickaxe->SetRelativeScale3D(HeldScale);
	if (bMiningArmsLocallyActive != bShowArms)
	{
		bMiningArmsLocallyActive = bShowArms;
		MiningFirstPersonArms->SetVisibility(bShowArms);
		MiningFirstPersonArms->SetComponentTickEnabled(bShowArms);
		if (bShowArms) { ResumeMiningFirstPersonIdle(); }
	}
	FirstPersonPickaxe->SetVisibility(bLocal && bOwnerToolAttached && FirstPersonPickaxe->GetStaticMesh());
	if (Body && Body->GetSkeletalMeshAsset()) { UpdateMiningThirdPersonIdle(); }
}

void AstudyCharacter::ResumeMiningFirstPersonIdle()
{
	if (IsLocallyControlled() && MiningFPIdle && HasGrip(MiningFirstPersonArms, PickaxeGripBone))
	{
		MiningFirstPersonArms->PlayAnimation(MiningFPIdle, true);
	}
}

void AstudyCharacter::PlayMiningFirstPersonSwing()
{
	if (!IsLocallyControlled() || !GetWorld()) { return; }
	if (MiningFPSwing && HasGrip(MiningFirstPersonArms, PickaxeGripBone))
	{
		const double Now = GetWorld()->GetTimeSeconds();
		// PerformDig produces one event per original mining cooldown. Suppress
		// accidental repeat callbacks for that event without changing dig logic.
		if (Now - LastMiningFPSwingTime < FMath::Max(0.02f, DigCooldownSeconds * 0.75f)) { return; }
		LastMiningFPSwingTime = Now;
		PlayMiningThirdPersonSwing();
		const float Length = MiningFPSwing->GetPlayLength();
		const float Duration = FMath::Max(0.08f, FMath::Min(Length, DigCooldownSeconds));
		MiningFirstPersonArms->PlayAnimation(MiningFPSwing, false);
		MiningFirstPersonArms->SetPlayRate(Length / Duration);
		GetWorldTimerManager().SetTimer(MiningFPIdleTimer, this,
			&AstudyCharacter::ResumeMiningFirstPersonIdle, Duration, false);
	}
}

void AstudyCharacter::EnterMiningCrouchPresentation(USkeletalMeshComponent* Body)
{
	if (!Body || MiningCrouchPresentationBody.Get() == Body) { return; }
	LeaveMiningCrouchPresentation();
	MiningCrouchPresentationBody = Body;
	MiningStandingAnimClass = Body->GetAnimClass();
	MiningStandingAnimMode = static_cast<uint8>(Body->GetAnimationMode());
	MiningStandingTickOption = static_cast<uint8>(Body->VisibilityBasedAnimTickOption);
	bMiningStandingPostProcessDisabled = Body->GetDisablePostProcessBlueprint();
	bMiningStandingUpdateRateOptimized = Body->bEnableUpdateRateOptimizations;
	MiningTPIdleMontage = nullptr;
	MiningTPSwingMontage = nullptr;
	ActiveMiningTPLoop = nullptr;
	MiningCrouchSwingEndTime = -1.0;

	// ABP_Unarmed includes the mannequin's foot-IK Control Rig. Its standing
	// locomotion/IK graph must NOT reprocess the authored full-body kneel.
	// Bypass both the base animation graph and any mesh post-process animation.
	Body->SetDisablePostProcessBlueprint(true);
	Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	Body->bEnableUpdateRateOptimizations = false;
	Body->SetAnimationMode(EAnimationMode::AnimationSingleNode);
	UE_LOG(LogTemplateCharacter, Log,
		TEXT("[MiningPose] %s crouch: mesh=%s originalAnim=%s newAnim=%s postProcessDisabled=%d"),
		*GetName(), *GetNameSafe(Body), *GetNameSafe(MiningStandingAnimClass.Get()),
		*GetNameSafe(Body->GetAnimInstance()), Body->GetDisablePostProcessBlueprint());
}

void AstudyCharacter::LeaveMiningCrouchPresentation()
{
	if (USkeletalMeshComponent* Body = MiningCrouchPresentationBody.Get())
	{
		Body->SetDisablePostProcessBlueprint(bMiningStandingPostProcessDisabled);
		Body->VisibilityBasedAnimTickOption = static_cast<EVisibilityBasedAnimTickOption>(MiningStandingTickOption);
		Body->bEnableUpdateRateOptimizations = bMiningStandingUpdateRateOptimized;
		if (MiningStandingAnimClass && MiningStandingAnimMode == EAnimationMode::AnimationBlueprint)
		{
			// This reinitializes the original standing locomotion blueprint, once.
			Body->SetAnimInstanceClass(MiningStandingAnimClass.Get());
		}
		else
		{
			Body->SetAnimationMode(static_cast<EAnimationMode::Type>(MiningStandingAnimMode));
		}
		UE_LOG(LogTemplateCharacter, Log, TEXT("[MiningPose] %s stand: mesh=%s anim=%s"),
			*GetName(), *GetNameSafe(Body), *GetNameSafe(Body->GetAnimInstance()));
	}
	else if (!MiningCrouchPresentationBody.IsStale())
	{
		// No crouch presentation was active. Leave the standing idle/swing alone.
		return;
	}
	MiningCrouchPresentationBody.Reset();
	MiningStandingAnimClass = nullptr;
	MiningCrouchSwingEndTime = -1.0;
	ActiveMiningTPLoop = nullptr;
	MiningTPIdleMontage = nullptr;
	MiningTPSwingMontage = nullptr;
}

void AstudyCharacter::PlayMiningThirdPersonSwing()
{
	USkeletalMeshComponent* Body = GetMiningWorldMesh();
	if (!Body || !Body->GetSkeletalMeshAsset() || !GetWorld()) { return; }
	if (!bInBed && IsCrouched())
	{
		if (!MiningTPCrouchSwing) { return; }
		EnterMiningCrouchPresentation(Body);
		if (UAnimSingleNodeInstance* Single = Body->GetSingleNodeInstance())
		{
			const float Length = MiningTPCrouchSwing->GetPlayLength();
			const float Duration = FMath::Max(0.08f, FMath::Min(Length, DigCooldownSeconds));
			// One animation, one forward stroke. No competing slot montage or
			// locomotion restart is allowed until this clip's deadline.
			Single->SetAnimationAsset(MiningTPCrouchSwing, false, Length / Duration);
			Single->PlayAnim(false, Length / Duration);
			ActiveMiningTPLoop = nullptr;
			MiningCrouchSwingEndTime = GetWorld()->GetTimeSeconds() + Duration;
			UE_LOG(LogTemplateCharacter, Log, TEXT("[MiningPose] %s single-node swing=%s duration=%.3f"),
				*GetName(), *GetNameSafe(Single->GetCurrentAsset()), Duration);
		}
		return;
	}
	LeaveMiningCrouchPresentation();
	if (UAnimInstance* Anim = Body->GetAnimInstance(); Anim && MiningTPSwing)
	{
		const float Length = MiningTPSwing->GetPlayLength();
		const float Duration = FMath::Max(0.08f, FMath::Min(Length, DigCooldownSeconds));
		MiningTPSwingMontage = Anim->PlaySlotAnimationAsDynamicMontage(MiningTPSwing.Get(), TEXT("DefaultSlot"),
			0.025f, 0.055f, Length / Duration, 1);
	}
}

void AstudyCharacter::UpdateMiningThirdPersonIdle()
{
	USkeletalMeshComponent* Body = GetMiningWorldMesh();
	if (!Body || !Body->GetSkeletalMeshAsset()) { return; }
	const UCharacterMovementComponent* Movement = GetCharacterMovement();
	const FVector Velocity = GetVelocity();
	const float Speed = Velocity.Size2D();
	if (!bInBed && IsCrouched())
	{
		if (!MiningTPCrouchIdle) { return; }
		EnterMiningCrouchPresentation(Body);
		UAnimSingleNodeInstance* Single = Body->GetSingleNodeInstance();
		if (!Single) { return; }

		if (GetWorld() && MiningCrouchSwingEndTime > GetWorld()->GetTimeSeconds()
			&& Single->GetCurrentAsset() == MiningTPCrouchSwing)
		{
			return; // Preserve the full-body mining swing, including its kneeling legs.
		}
		MiningCrouchSwingEndTime = -1.0;
		UAnimSequence* Desired = MiningTPCrouchIdle;
		float Rate = 1.f;
		const int32 PrevDir = MiningTPCrouchWalk.IndexOfByKey(ActiveMiningTPLoop);
		const bool bAlreadyWalking = PrevDir != INDEX_NONE && ActiveMiningTPLoop != nullptr;
		// Simulated proxies receive actual replicated CharacterMovement velocity;
		// neither local input nor an Animation Blueprint's blend-space variables
		// decide whether their legs animate.
		if (Movement && Movement->IsMovingOnGround()
			&& Speed > (bAlreadyWalking ? 6.f : 12.f) && MiningTPCrouchWalk.Num() == 4)
		{
			const double Forward = FVector::DotProduct(Velocity, GetActorForwardVector());
			const double Right = FVector::DotProduct(Velocity, GetActorRightVector());
			int32 Direction = FMath::Abs(Forward) >= FMath::Abs(Right) ? (Forward >= 0.0 ? 0 : 1) : (Right >= 0.0 ? 3 : 2);
			const double PrevAxis = PrevDir < 2 ? FMath::Abs(Forward) : FMath::Abs(Right);
			const double NewAxis = Direction < 2 ? FMath::Abs(Forward) : FMath::Abs(Right);
			const bool bSameSign = PrevDir == 0 ? Forward > 0.0 : PrevDir == 1 ? Forward < 0.0 : PrevDir == 2 ? Right < 0.0 : Right > 0.0;
			if (bAlreadyWalking && bSameSign && PrevAxis * 1.18 >= NewAxis) { Direction = PrevDir; }
			if (MiningTPCrouchWalk[Direction])
			{
				Desired = MiningTPCrouchWalk[Direction];
				constexpr float StrideSpeeds[4] = {100.4f, 84.8f, 88.0f, 88.0f};
				Rate = FMath::Clamp(Speed / StrideSpeeds[Direction], 0.25f, 2.25f);
			}
		}
		if (Single->GetCurrentAsset() != Desired)
		{
			float StartPosition = 0.f;
			const bool bNextWalking = MiningTPCrouchWalk.Contains(Desired);
			if (bAlreadyWalking && bNextWalking && Single->GetCurrentAsset() == ActiveMiningTPLoop
				&& Single->GetLength() > KINDA_SMALL_NUMBER)
			{
				// Crossing a movement direction boundary retains the gait phase.
				// Preserve alternating foot motion rather than snapping to frame 0.
				StartPosition = FMath::Clamp(Single->GetCurrentTime() / Single->GetLength(), 0.f, 0.999f)
					* Desired->GetPlayLength();
			}
			Single->SetAnimationAsset(Desired, true, Rate);
			Single->PlayAnim(true, Rate, StartPosition);
			ActiveMiningTPLoop = Desired;
			UE_LOG(LogTemplateCharacter, Log, TEXT("[MiningPose] %s single-node loop=%s speed=%.1f rate=%.2f phase=%.3f"),
				*GetName(), *GetNameSafe(Single->GetCurrentAsset()), Speed, Rate, StartPosition);
		}
		else
		{
			// The normal skeletal component tick advances time independently.
			// In steady movement do not call PlayAnimation or reset the playhead.
			Single->SetPlayRate(Rate);
			if (!Single->IsPlaying()) { Single->SetPlaying(true); }
			ActiveMiningTPLoop = Desired;
		}
		return;
	}

	LeaveMiningCrouchPresentation();
	// Standing movement retains the preexisting ABP_Unarmed locomotion and
	// pickaxe idle/swing presentation. Crouched clips never enter this graph.
	UAnimInstance* Anim = Body->GetAnimInstance();
	if (!Anim) { return; }
	const bool bSwinging = MiningTPSwingMontage && Anim->Montage_IsActive(MiningTPSwingMontage);
	UAnimSequence* Desired = !bSwinging && Movement && Movement->IsMovingOnGround() && Speed < 8.f
		? MiningTPIdle.Get() : nullptr;
	if (!Desired || ActiveMiningTPLoop != Desired || !MiningTPIdleMontage || !Anim->Montage_IsActive(MiningTPIdleMontage))
	{
		if (MiningTPIdleMontage && Anim->Montage_IsActive(MiningTPIdleMontage))
		{
			Anim->Montage_Stop(0.09f, MiningTPIdleMontage);
		}
		MiningTPIdleMontage = nullptr;
		ActiveMiningTPLoop = Desired;
		if (Desired)
		{
			MiningTPIdleMontage = Anim->PlaySlotAnimationAsDynamicMontage(Desired, TEXT("DefaultSlot"),
				0.10f, 0.10f, 1.f, 9999);
		}
	}
}
void AstudyCharacter::MulticastMiningSwing_Implementation()
{
	if (GetNetMode() == NM_DedicatedServer || !GetWorld()) { return; }
	// The owning player already swung exactly once when PerformDig was
	// triggered. Even a slow server confirmation must never replay that swing.
	if (!IsLocallyControlled())
	{
		PlayMiningThirdPersonSwing();
	}
}


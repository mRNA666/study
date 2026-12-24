// Visual-only mining presentation. The existing authoritative SDF dig remains
// unchanged; replicated tool level selects the same authored mesh on all views.

#include "studyCharacter.h"
#include "studyGameInstance.h"
#include "studyMultiplayerPlayerState.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimMontage.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/SkeletalMeshComponent.h"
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
	FirstPersonPickaxe->SetupAttachment(MiningFirstPersonArms, PickaxeGripBone);
	FirstPersonPickaxe->SetOnlyOwnerSee(true);
	FirstPersonPickaxe->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::FirstPerson;
	FirstPersonPickaxe->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FirstPersonPickaxe->SetGenerateOverlapEvents(false);
	FirstPersonPickaxe->SetCastShadow(false);
	FirstPersonPickaxe->SetRelativeScale3D(FVector(PickaxeModelScale));
	FirstPersonPickaxe->SetVisibility(false);

	ThirdPersonPickaxe = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ThirdPersonPickaxe"));
	ThirdPersonPickaxe->SetupAttachment(MultiplayerMannequinBody, PickaxeGripBone);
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
	USkeletalMesh* Arms = MiningAsset<USkeletalMesh>(TEXT("SK_PlayerMiningArms"));
	MiningFPIdle = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_FP_Idle"));
	MiningFPSwing = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_FP_Swing"));
	MiningTPSwing = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_Swing"));
	MiningTPIdle = MiningAsset<UAnimSequence>(TEXT("AN_Pickaxe_TP_Idle"));

	if (Arms)
	{
		MiningFirstPersonArms->SetSkeletalMeshAsset(Arms);
		MiningFirstPersonArms->SetComponentTickEnabled(false);
		MiningFirstPersonArms->SetRelativeLocationAndRotation(MiningArmsCameraLocation, MiningArmsCameraRotation);
		MiningFirstPersonArms->SetAnimationMode(EAnimationMode::AnimationSingleNode);
		// A real body mesh can remain the camera/pose source; only its duplicate
		// first-person pixels are hidden when the dedicated hands are present.
		if (FirstPersonMesh && FirstPersonMesh->GetSkeletalMeshAsset())
		{
			FirstPersonMesh->SetVisibility(false, false);
			FirstPersonMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		}
		FirstPersonPickaxe->AttachToComponent(MiningFirstPersonArms,
			FAttachmentTransformRules::SnapToTargetNotIncludingScale, PickaxeGripBone);
		FirstPersonPickaxe->SetRelativeLocationAndRotation(PickaxeGripLocation, PickaxeGripRotation);
	}
	else if (FirstPersonMesh && FirstPersonMesh->GetSkeletalMeshAsset())
	{
		FirstPersonPickaxe->AttachToComponent(FirstPersonMesh,
			FAttachmentTransformRules::SnapToTargetNotIncludingScale, PickaxeGripBone);
		FirstPersonPickaxe->SetRelativeLocationAndRotation(PickaxeGripLocation, PickaxeGripRotation);
	}
	else if (FirstPersonCameraComponent)
	{
		// Missing art does not block play. Keep a visible tool-only fallback.
		FirstPersonPickaxe->AttachToComponent(FirstPersonCameraComponent, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
		FirstPersonPickaxe->SetRelativeLocationAndRotation(FVector(42.f, 22.f, -24.f), FRotator(-25.f, 0.f, -15.f));
	}
	if (USkeletalMeshComponent* Body = GetMiningWorldMesh())
	{
		if (Body->GetSkeletalMeshAsset())
		{
			ThirdPersonPickaxe->AttachToComponent(Body,
				FAttachmentTransformRules::SnapToTargetNotIncludingScale, PickaxeGripBone);
			ThirdPersonPickaxe->SetRelativeLocationAndRotation(PickaxeGripLocation, PickaxeGripRotation);
		}
	}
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
	if (const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		Level = PS->MiningToolLevel; // Authoritative replicated level, also for other players.
	}
	else if (GetNetMode() == NM_Standalone)
	{
		if (const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
		{
			Level = GI->MiningToolLevel;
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
	if (USkeletalMeshComponent* Body = GetMiningWorldMesh())
	{
		ThirdPersonPickaxe->SetVisibility(Body->GetSkeletalMeshAsset() && ThirdPersonPickaxe->GetStaticMesh());
	}
	const bool bLocal = IsLocallyControlled();
	const bool bShowArms = bLocal && MiningFirstPersonArms->GetSkeletalMeshAsset();
	if (bMiningArmsLocallyActive != bShowArms)
	{
		bMiningArmsLocallyActive = bShowArms;
		MiningFirstPersonArms->SetVisibility(bShowArms);
		MiningFirstPersonArms->SetComponentTickEnabled(bShowArms);
		if (bShowArms) { ResumeMiningFirstPersonIdle(); }
	}
	FirstPersonPickaxe->SetVisibility(bLocal && FirstPersonPickaxe->GetStaticMesh());
	if (!bLocal) { UpdateMiningThirdPersonIdle(); }
}

void AstudyCharacter::ResumeMiningFirstPersonIdle()
{
	if (IsLocallyControlled() && MiningFirstPersonArms && MiningFPIdle)
	{
		MiningFirstPersonArms->PlayAnimation(MiningFPIdle, true);
	}
}

void AstudyCharacter::PlayMiningFirstPersonSwing()
{
	if (!IsLocallyControlled() || !GetWorld()) { return; }
	if (MiningFirstPersonArms && MiningFPSwing && MiningFirstPersonArms->GetSkeletalMeshAsset())
	{
		const double Now = GetWorld()->GetTimeSeconds();
		// PerformDig produces one event per original mining cooldown. Suppress
		// accidental repeat callbacks for that event without changing dig logic.
		if (Now - LastMiningFPSwingTime < FMath::Max(0.02f, DigCooldownSeconds * 0.75f)) { return; }
		LastMiningFPSwingTime = Now;
		const float Length = MiningFPSwing->GetPlayLength();
		const float Duration = FMath::Max(0.08f, FMath::Min(Length, DigCooldownSeconds));
		MiningFirstPersonArms->PlayAnimation(MiningFPSwing, false);
		MiningFirstPersonArms->SetPlayRate(Length / Duration);
		GetWorldTimerManager().SetTimer(MiningFPIdleTimer, this,
			&AstudyCharacter::ResumeMiningFirstPersonIdle, Duration, false);
	}
}

void AstudyCharacter::PlayMiningThirdPersonSwing()
{
	if (USkeletalMeshComponent* Body = GetMiningWorldMesh())
	{
		if (UAnimInstance* Anim = Body->GetAnimInstance(); Anim && MiningTPSwing)
		{
			const float Length = MiningTPSwing->GetPlayLength();
			const float Duration = FMath::Max(0.08f, FMath::Min(Length, DigCooldownSeconds));
			MiningTPSwingMontage = Anim->PlaySlotAnimationAsDynamicMontage(MiningTPSwing, TEXT("DefaultSlot"),
				0.025f, 0.055f, Length / Duration, 1);
		}
	}
}

void AstudyCharacter::UpdateMiningThirdPersonIdle()
{
	USkeletalMeshComponent* Body = GetMiningWorldMesh();
	UAnimInstance* Anim = Body ? Body->GetAnimInstance() : nullptr;
	if (!Anim || !MiningTPIdle) { return; }
	const UCharacterMovementComponent* Movement = GetCharacterMovement();
	const bool bStanding = Movement && Movement->IsMovingOnGround()
		&& GetVelocity().SizeSquared2D() < FMath::Square(8.0);
	const bool bSwinging = MiningTPSwingMontage && Anim->Montage_IsActive(MiningTPSwingMontage);
	if (!bStanding || bSwinging)
	{
		if (MiningTPIdleMontage && Anim->Montage_IsActive(MiningTPIdleMontage))
		{
			Anim->Montage_Stop(0.10f, MiningTPIdleMontage);
		}
		MiningTPIdleMontage = nullptr;
		return;
	}
	if (!MiningTPIdleMontage || !Anim->Montage_IsActive(MiningTPIdleMontage))
	{
		// Only stationary remote players hold the two-hand idle pose. Walking,
		// jumping and climbing still use the existing ABP_Unarmed locomotion.
		MiningTPIdleMontage = Anim->PlaySlotAnimationAsDynamicMontage(
			MiningTPIdle, TEXT("DefaultSlot"), 0.10f, 0.10f, 1.f, 9999);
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

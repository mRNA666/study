// Copyright Epic Games, Inc. All Rights Reserved.

#include "studyCharacter.h"
#include "Animation/AnimInstance.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Components/SpotLightComponent.h"
#include "Engine/SkeletalMesh.h"
#include "EnhancedInputComponent.h"
#include "InputActionValue.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "BagHUD.h"
#include "GameFramework/PlayerController.h"
#include "DigVolume.h"
#include "StudyProceduralMine.h"
#include "StudyMineLevel.h"
#include "MineGenerator.h"
#include "MineElevator.h"
#include "UnloadZone.h"
#include "DropItem.h"
#include "studyGameState.h"
#include "studyGameInstance.h"
#include "studyGameMode.h"
#include "Engine/OverlapResult.h"
#include "Merchant.h"
#include "StudySounds.h"
#include "StudyFoley.h"
#include "StudyFootstepComponent.h"
#include "ClimbComponent.h"
#include "LadderActor.h"
#include "EngineUtils.h"
#include "UObject/ConstructorHelpers.h"
#include "study.h"
#include "studyMultiplayerPlayerState.h"
#include "studyPlayerController.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Net/UnrealNetwork.h"
#include "TimerManager.h"

DEFINE_LOG_CATEGORY(LogTemplateCharacter);

namespace
{
	// Art reference: original dressed miner measures 178.235 cm including the helmet.
	// Scale every axis and all socket children uniformly; the blacksmith is about 168 cm tall.
	constexpr float MinerVisualScale = 168.f / 178.235f;
	constexpr float MinerCapsuleHalfHeight = 86.f;
	constexpr float MinerEyeHeightFromFloor = 150.f;
	constexpr float MinerCrouchHalfHeight = 58.f;
	constexpr float MinerCrouchEyeHeightFromFloor = 101.f;
	constexpr float MinerCrouchSpeedRatio = 0.24f;
	constexpr float BaseHeadLightLumensLimit = 600.f;
	constexpr float MineExposureBias = -5.f;

	// Resolve only diggable surfaces analytically. All other blockers still use UE visibility
	// collision; ladders, fixed walls, merchants and players cannot be dug through.
	struct FStudyDigHit
	{
		ADigVolume* Primary = nullptr;
		FVector Point = FVector::ZeroVector;
		FVector Contact = FVector::ZeroVector;
		bool bGoldSurface = false;
		FVector AirPoint = FVector::ZeroVector;
		TArray<ADigVolume*> Volumes;
	};

	FStudyDigHit FindStudyDigHit(UWorld* World, AActor* Requester, const FVector& Start, const FVector& End)
	{
		FStudyDigHit Result;
		if (!World) { return Result; }
		const AstudyGameState* GS = World->GetGameState<AstudyGameState>();
		FCollisionQueryParams Params(SCENE_QUERY_STAT(DigOcclusion), false, Requester);
		if (StudyMineLevel::IsProceduralMineWorld(World) || (GS && GS->M2MineRevision > 0))
		{
			FBox TraceBounds(ForceInit); TraceBounds += Start; TraceBounds += End;
			// Crystal geometry can protrude outside its anchor's chunk.
			ADigVolume::QueryContinuousChunks(World, TraceBounds.ExpandBy(160.0), Result.Volumes);
			for (ADigVolume* Volume : Result.Volumes) { Params.AddIgnoredActor(Volume); }
		}
		else for (TActorIterator<ADigVolume> It(World); It; ++It)
		{
			ADigVolume* Volume = *It;
			Params.AddIgnoredActor(Volume); // Old / pending Chaos body is never the digging source of truth.
			if (Volume->MineRevision <= 0 || (GS && Volume->MineRevision == GS->M2MineRevision))
			{
				Result.Volumes.Add(Volume);
			}
		}
		FHitResult Blocker;
		const bool bBlocked = World->LineTraceSingleByChannel(Blocker, Start, End, ECC_Visibility, Params);
		double Nearest = bBlocked ? Blocker.Distance : FVector::Distance(Start, End) + 0.01;
		const FVector Direction = (End - Start).GetSafeNormal();
		const FVector TraceEnd = Start + Direction * FMath::Min(Nearest, FVector::Distance(Start, End));
		for (ADigVolume* Volume : Result.Volumes)
		{
			double Distance = 0.0;
			if (Volume->TraceDigSurface(Start, TraceEnd, Distance) && Distance < Nearest)
			{
				Nearest = Distance;
				Result.Primary = Volume;
			}
		}
		if (Result.Primary) { Result.Point = Start + Direction * Nearest; }
		// Compare the actual visible crystal surface with the nearest rock or
		// ordinary blocker, then excavate its exposed root instead of empty air.
		for (ADigVolume* Volume : Result.Volumes)
		{
			double Distance = 0.0;
			FVector Root;
			if (Volume->TraceGoldSurface(Start, TraceEnd, Distance, Root) && Distance < Nearest)
			{
				Nearest = Distance;
				Result.Primary = Volume;
				Result.Point = Root;
				Result.bGoldSurface = true;
			}
		}
		if (Result.Primary) { Result.AirPoint = Start; Result.Contact = Start + Direction * Nearest; }
		return Result;
	}

	float CarveStudyDigHit(const FStudyDigHit& Hit, float Radius, int32& OutCarved, float& TotalOre)
	{
		OutCarved = 0;
		TotalOre = 0.f;
		if (!Hit.Primary || Radius <= 0.f) { return 0.f; }
		float Total = 0.f;
		ADigVolume* DropSource = nullptr;
		TArray<ADigVolume*> Neighbors;
		TArray<StudyProceduralMine::FGoldNugget> ExposedGoldBeforeDig;
		if (Hit.Primary->bContinuousMine)
		{
			UWorld* World = Hit.Primary->GetWorld();
			if (!World) { return 0.f; }
			// Allocate previously implicit rock only where this brush needs it.
			for (TActorIterator<AMineGenerator> It(World); It; ++It)
			{
				if (It->bContinuousMine && It->GetLevel() == Hit.Primary->GetLevel())
				{
					if (!It->IsEntryReady()) { return 0.f; }
					It->EnsureContinuousChunksForBrush(Hit.Point, Radius);
					break;
				}
			}
			const FVector Reach(Radius + 160.f);
			ADigVolume::QueryContinuousChunks(World, FBox(Hit.Point - Reach, Hit.Point + Reach), Neighbors);
			Neighbors.RemoveAll([&Hit](const ADigVolume* Volume)
			{
				return Volume->GetLevel() != Hit.Primary->GetLevel();
			});
			// Snapshot the visible ore across every relevant chunk before the
			// first carve. Gold uncovered by this swing can only yield on a later swing.
			Hit.Primary->CollectMineableGold(Hit.Point, Radius, ExposedGoldBeforeDig);
			for (ADigVolume* Volume : Neighbors)
			{
				if (Volume != Hit.Primary) { Volume->CollectMineableGold(Hit.Point, Radius, ExposedGoldBeforeDig); }
			}
		}
		else { Neighbors = Hit.Volumes; }
		auto Carve = [&](ADigVolume* Volume)
		{
			float Ore = 0.f;
			const float Removed = Volume->CarveAt(Hit.Point, Radius, &Ore,
				Hit.Primary->bContinuousMine ? &ExposedGoldBeforeDig : nullptr);
			TotalOre += Ore;
			if (Removed > 0.f)
			{
				Total += Removed;
				++OutCarved;
				if (!DropSource) { DropSource = Volume; }
			}
		};
		Carve(Hit.Primary);
		for (ADigVolume* Volume : Neighbors)
		{
			if (Volume != Hit.Primary && (Volume->MayOverlapDigSphere(Hit.Point, Radius) ||
				(Hit.Primary->bContinuousMine && Volume->MayOverlapGoldBrush(Hit.Point, Radius))))
			{
				Carve(Volume);
			}
		}
		if (DropSource && Total > 0.f)
		{
			const float SphereVolume = static_cast<float>(4.0 / 3.0 * PI * FMath::Pow(static_cast<double>(Radius), 3.0));
			DropSource->SpawnDropForRemovedVolume(Total, SphereVolume, Hit.Point, DropSource->bContinuousMine ? TotalOre : -1.f, Hit.AirPoint);
		}
		return Total;
	}

	// Values on the wire are independent of the sound library's enum order.
	enum class EStudyContact : uint8 { None, Sandstone, Limestone, Shale, Granite, Ore, Resist };
	EStudyContact DescribeCarve(const FStudyDigHit& Hit, float Removed, float Ore)
	{
		if (Removed <= 0.f || !Hit.Primary) { return EStudyContact::None; }
		if (Hit.bGoldSurface && Ore > 0.f) { return EStudyContact::Ore; }
		switch (Hit.Primary->MineIndex)
		{
		case 1: return EStudyContact::Limestone;
		case 2: return EStudyContact::Shale;
		case 3: return EStudyContact::Granite;
		default: return EStudyContact::Sandstone;
		}
	}
	// OneHand animation impact is frame 6 of a 0.4 second clip (~0.167s).
	// The contact recordings contain a short natural lead-in; cue just before that pose.
	constexpr double MiningContactOffset = 0.155;
	// The four V2 ore strikes peak 36-37 ms into the recording. Target the 167 ms pose.
	constexpr double OreContactOffset = 0.130;
	double ContactOffsetFor(EStudyContact Kind)
	{
		return Kind == EStudyContact::Ore ? OreContactOffset : MiningContactOffset;
	}
	EStudyFoley StudyContactSound(EStudyContact Kind)
	{
		switch (Kind)
		{
		case EStudyContact::Sandstone: return EStudyFoley::HitSandstone;
		case EStudyContact::Limestone: return EStudyFoley::HitLimestone;
		case EStudyContact::Shale: return EStudyFoley::HitShale;
		case EStudyContact::Granite: return EStudyFoley::HitGranite;
		case EStudyContact::Ore: return EStudyFoley::HitOre;
		case EStudyContact::Resist: return EStudyFoley::HitResist;
		default: return EStudyFoley::Count;
		}
	}

	constexpr int32 UnknownFoleyArea = MIN_int32; // Camp = INDEX_NONE, a mine = its actual index.
	int32 StudyFoleyArea(const AstudyMultiplayerPlayerState* PS)
	{
		if (!PS || !PS->IsAlive()) { return UnknownFoleyArea; }
		if (!PS->IsInMine()) { return INDEX_NONE; }
		return PS->ActiveMineIndex >= 0 ? PS->ActiveMineIndex : UnknownFoleyArea;
	}
}



AstudyCharacter::AstudyCharacter()
{
	CreateDefaultSubobject<UStudyFootstepComponent>(TEXT("StudyFootstepFoley"));
	// ---- M1 联机骨架 ----
	// 角色需要被服务器复制到其他客户端；移动由 CharacterMovement 负责复制。
	bReplicates = true;
	GetCharacterMovement()->SetIsReplicated(true);

	// Set size for collision capsule
	GetCapsuleComponent()->InitCapsuleSize(34.f, MinerCapsuleHalfHeight);
	BaseEyeHeight = MinerEyeHeightFromFloor - MinerCapsuleHalfHeight;
	
	// Create the first person mesh that will be viewed only by this character's owner
	FirstPersonMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("First Person Mesh"));

	FirstPersonMesh->SetupAttachment(GetMesh());
	FirstPersonMesh->SetOnlyOwnerSee(true);
	FirstPersonMesh->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::FirstPerson;
	FirstPersonMesh->SetCollisionProfileName(FName("NoCollision"));

	// Create the Camera Component	
	FirstPersonCameraComponent = CreateDefaultSubobject<UCameraComponent>(TEXT("First Person Camera"));
	// Keep the gameplay eye height independent of skeleton animation and head socket
	// availability, including dedicated servers with no evaluated first-person mesh.
	FirstPersonCameraComponent->SetupAttachment(GetCapsuleComponent());
	FirstPersonCameraComponent->SetRelativeLocationAndRotation(FVector(0.f, 0.f, BaseEyeHeight), FRotator::ZeroRotator);
	FirstPersonCameraComponent->bUsePawnControlRotation = true;
	FirstPersonCameraComponent->bEnableFirstPersonFieldOfView = true;
	FirstPersonCameraComponent->bEnableFirstPersonScale = true;
	FirstPersonCameraComponent->FirstPersonFieldOfView = 70.0f;
	FirstPersonCameraComponent->FirstPersonScale = 0.6f;

	// configure the character comps
	GetMesh()->SetOwnerNoSee(true);
	GetMesh()->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::WorldSpaceRepresentation;

	GetMesh()->SetRelativeLocation(FVector(0.f, 0.f, -MinerCapsuleHalfHeight));
	GetMesh()->SetRelativeScale3D(FVector(MinerVisualScale));

	// Configure character movement
	GetCharacterMovement()->GetNavAgentPropertiesRef().bCanCrouch = true;
	GetCharacterMovement()->SetCrouchedHalfHeight(MinerCrouchHalfHeight);
	CrouchedEyeHeight = MinerCrouchEyeHeightFromFloor - MinerCrouchHalfHeight;
	GetCharacterMovement()->MaxWalkSpeedCrouched = GetCharacterMovement()->MaxWalkSpeed * MinerCrouchSpeedRatio;
	GetCharacterMovement()->BrakingDecelerationFalling = 1500.0f;
	GetCharacterMovement()->AirControl = 0.5f;

	// 记住空手时的移速，后面按负重往下调
	BaseMaxWalkSpeed = GetCharacterMovement()->MaxWalkSpeed;

	// 明确打开 Tick：准星焦点每帧要更新一次
	PrimaryActorTick.bCanEverTick = true;

	// 头灯：挂在第一人称相机上，跟着视角走。矿洞里没有它什么都看不见。
	HeadLight = CreateDefaultSubobject<USpotLightComponent>(TEXT("HeadLight"));
	HeadLight->SetupAttachment(FirstPersonCameraComponent);
	HeadLight->SetRelativeLocation(FVector(8.f, 0.f, -8.f));
	HeadLight->SetIntensityUnits(ELightUnits::Lumens);
	HeadLight->SetIntensity(HeadLightIntensity);
	HeadLight->SetAttenuationRadius(HeadLightRadiusCm);
	HeadLight->SetInnerConeAngle(16.f);
	HeadLight->SetOuterConeAngle(38.f);
	HeadLight->SetLightColor(FLinearColor(1.f, 0.94f, 0.82f));
	HeadLight->SetSpecularScale(0.25f);
	HeadLight->SetCastShadows(true);
	HeadLight->SetVisibility(false);

	MultiplayerMannequinBody = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MultiplayerMannequinBody"));
	MultiplayerMannequinBody->SetupAttachment(GetCapsuleComponent());
	MultiplayerMannequinBody->SetCollisionProfileName(FName("NoCollision"));
	MultiplayerMannequinBody->SetGenerateOverlapEvents(false);
	MultiplayerMannequinBody->SetOwnerNoSee(true);
	MultiplayerMannequinBody->SetVisibility(false);
	MultiplayerMannequinBody->SetRelativeRotation(FRotator(0.f, -90.f, 0.f));
	MultiplayerMannequinBody->SetRelativeLocation(FVector(0.f, 0.f, -MinerCapsuleHalfHeight));
	MultiplayerMannequinBody->SetRelativeScale3D(FVector(MinerVisualScale));
	MultiplayerMannequinBody->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;

	static ConstructorHelpers::FObjectFinder<USkeletalMesh> MinerMesh(
		TEXT("/Game/PlayerMiner/SK_PlayerMiner.SK_PlayerMiner"));
	if (MinerMesh.Succeeded())
	{
		MultiplayerMannequinBody->SetSkeletalMeshAsset(MinerMesh.Object);
		static ConstructorHelpers::FClassFinder<UAnimInstance> MinerAnimation(
			TEXT("/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed"));
		MultiplayerMannequinBody->SetAnimInstanceClass(MinerAnimation.Class);
	}

	CreateMiningVisualComponents();
}

void AstudyCharacter::ApplyMinerStature()
{
	UCapsuleComponent* Capsule = GetCapsuleComponent();
	Capsule->SetCapsuleSize(34.f, MinerCapsuleHalfHeight, false);
	GetCharacterMovement()->GetNavAgentPropertiesRef().bCanCrouch = true;
	GetCharacterMovement()->SetCrouchedHalfHeight(MinerCrouchHalfHeight);
	CrouchedEyeHeight = MinerCrouchEyeHeightFromFloor - MinerCrouchHalfHeight;
	BaseMaxWalkSpeed = GetCharacterMovement()->MaxWalkSpeed;
	GetCharacterMovement()->MaxWalkSpeedCrouched = BaseMaxWalkSpeed * MinerCrouchSpeedRatio;
	BaseEyeHeight = MinerEyeHeightFromFloor - MinerCapsuleHalfHeight;
	if (USkeletalMeshComponent* Body = GetMesh())
	{
		FVector Offset = Body->GetRelativeLocation();
		Offset.Z = -MinerCapsuleHalfHeight;
		Body->SetRelativeLocation(Offset);
		Body->SetRelativeScale3D(FVector(MinerVisualScale));
		CacheInitialMeshOffset(Offset, Body->GetRelativeRotation());
	}
	if (MultiplayerMannequinBody)
	{
		MultiplayerMannequinBody->SetRelativeLocation(FVector(0.f, 0.f, -MinerCapsuleHalfHeight));
		MultiplayerMannequinBody->SetRelativeScale3D(FVector(MinerVisualScale));
	}
	if (UCameraComponent* Cam = GetFirstPersonCameraComponent())
	{
		Cam->AttachToComponent(Capsule, FAttachmentTransformRules::KeepRelativeTransform);
		Cam->SetRelativeLocationAndRotation(FVector(0.f, 0.f, BaseEyeHeight), FRotator::ZeroRotator);
		Cam->SetRelativeScale3D(FVector::OneVector);
	}
	CameraBaseRelativeLocation = FVector(0.f, 0.f, BaseEyeHeight);
}

void AstudyCharacter::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	// Enforce the current design on legacy Blueprint instances which may serialize
	// the previous capsule, camera and mesh offsets. Never scale the actor/capsule.
	ApplyMinerStature();
}

void AstudyCharacter::RefreshStanceView()
{
	// The movement component has already resized and moved the capsule. Derive
	// the exact eye location from actual stance (not the key). This also keeps
	// authority-side GetPawnViewLocation and first-person traces consistent.
	BaseEyeHeight = IsCrouched() ? CrouchedEyeHeight : MinerEyeHeightFromFloor - MinerCapsuleHalfHeight;
	CameraBaseRelativeLocation = FVector(0.f, 0.f, BaseEyeHeight);
	if (FirstPersonCameraComponent)
	{
		FirstPersonCameraComponent->SetRelativeLocation(CameraBaseRelativeLocation);
	}
	if (MultiplayerMannequinBody)
	{
		// ACharacter moves its regular mesh automatically. The separate fallback
		// mesh must likewise remain planted at the bottom of the capsule.
		MultiplayerMannequinBody->SetRelativeLocation(FVector(0.f, 0.f, -GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight()));
	}
}

void AstudyCharacter::OnStartCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
	Super::OnStartCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);
	RefreshStanceView();
}

void AstudyCharacter::OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
	Super::OnEndCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);
	RefreshStanceView();
}

void AstudyCharacter::OnCrouchPressed()
{
	if (!IsLocallyControlled() || IsGameplayInputBlocked() || IsDialogOpen() || !GetCharacterMovement()) { return; }
	// A held key is a request, not a new replicated stance variable. The normal
	// compressed movement flags, server collision checks and bIsCrouched replication
	// implement both prediction and reconciliation; no bespoke RPC is necessary.
	if (!GetCharacterMovement()->IsMovingOnGround() && !GetCharacterMovement()->IsFalling()) { return; }
	bCrouchInputHeld = true;
	// Re-press while trapped below a roof: CanCrouch() rejects an already
	// crouched pawn, so explicitly retain the native request in that case.
	if (IsCrouched()) { GetCharacterMovement()->bWantsToCrouch = true; }
	else { Crouch(); }
}

void AstudyCharacter::OnCrouchReleased()
{
	bCrouchInputHeld = false;
	// Native UnCrouch queues a request. The movement component retries expansion
	// only when a standing capsule actually fits, so a low roof keeps us crouched.
	UnCrouch();
}

void AstudyCharacter::SetGameplayInputBlocked(bool bBlocked)
{
	bGameplayInputBlocked = bBlocked;
	if (bBlocked && bCrouchInputHeld) { OnCrouchReleased(); }
}

void AstudyCharacter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AstudyCharacter, bHeadLightOn);
}

void AstudyCharacter::PreRegisterAllComponents()
{
	// Old serialized Blueprint component templates can retain a socket name.
	// Clear only unresolved skeletal attachments before registration, when the
	// engine would otherwise call GetSocketInfoByName on a missing asset.
	const auto ClearUnresolvedSocket = [](USceneComponent* Child)
	{
		if (!Child || Child->IsRegistered() || Child->GetAttachSocketName().IsNone()) { return; }
		if (USkeletalMeshComponent* Parent = Cast<USkeletalMeshComponent>(Child->GetAttachParent()))
		{
			if (!Parent->GetSkeletalMeshAsset() || !Parent->DoesSocketExist(Child->GetAttachSocketName()))
			{
				Child->SetupAttachment(Parent, NAME_None);
			}
		}
	};
	ClearUnresolvedSocket(FirstPersonCameraComponent);
	ClearUnresolvedSocket(FirstPersonPickaxe);
	ClearUnresolvedSocket(ThirdPersonPickaxe);
	Super::PreRegisterAllComponents();
}

bool AstudyCharacter::CanHearFoleyArea(int32 SourceArea) const
{
	if (GetNetMode() == NM_DedicatedServer || !GetWorld()) { return false; }
	if (GetNetMode() == NM_Standalone) { return true; }
	const APlayerController* Listener = UGameplayStatics::GetPlayerController(this, 0);
	return SourceArea != UnknownFoleyArea && Listener
		&& SourceArea == StudyFoleyArea(Listener->GetPlayerState<AstudyMultiplayerPlayerState>());
}

void AstudyCharacter::EmitMovementFoley(uint8 Kind, const FVector& Location)
{
	if ((!HasAuthority() && !IsLocallyControlled()) || !GetWorld() || bClientUpdating || bInBed) { return; }
	const UClimbComponent* Climb = FindComponentByClass<UClimbComponent>();
	if (Climb && Climb->IsClimbing()) { return; }
	const int32 Area = StudyFoleyArea(GetPlayerState<AstudyMultiplayerPlayerState>());
	if (IsLocallyControlled() && CanHearFoleyArea(Area))
	{
		StudyFoley::PlayWorld(this, static_cast<EStudyFoley>(Kind), Location);
	}
	if (HasAuthority() && GetNetMode() != NM_Standalone && Area != UnknownFoleyArea)
	{
		MulticastMovementFoley(Location, Area, Kind);
	}
}

void AstudyCharacter::MulticastMovementFoley_Implementation(FVector_NetQuantize10 Location, int32 SourceArea, uint8 Kind)
{
	if (IsLocallyControlled() || !CanHearFoleyArea(SourceArea)) { return; }
	StudyFoley::PlayWorld(this, static_cast<EStudyFoley>(Kind), Location);
}

void AstudyCharacter::OnJumped_Implementation()
{
	Super::OnJumped_Implementation();
	const FVector Feet = GetActorLocation() - FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	EmitMovementFoley(static_cast<uint8>(EStudyFoley::JumpBoot), Feet);
}

void AstudyCharacter::Landed(const FHitResult& Hit)
{
	// CharacterMovement calls Landed before clearing falling velocity.
	const float Speed = FMath::Max(0.f, -static_cast<float>(GetVelocity().Z));
	if (GetWorld() && GetWorld()->GetTimeSeconds() >= SuppressLandingFoleyUntil && Speed >= 165.f)
	{
		const EStudyFoley Cue = Speed < 305.f ? EStudyFoley::LandSoft :
			(Speed < 610.f ? EStudyFoley::LandFirm : EStudyFoley::LandHeavy);
		EmitMovementFoley(static_cast<uint8>(Cue), Hit.ImpactPoint);
	}
	Super::Landed(Hit);
}

void AstudyCharacter::TeleportSucceeded(bool bIsATest)
{
	Super::TeleportSucceeded(bIsATest);
	if (!bIsATest && GetWorld())
	{
		SuppressLandingFoleyUntil = GetWorld()->GetTimeSeconds() + 0.40;
		LastMiningFoleySwingTime = -1.0;
	}
}

void AstudyCharacter::BeginPlay()
{
	Super::BeginPlay();
	SuppressLandingFoleyUntil = GetWorld()->GetTimeSeconds() + 0.40;

	if (MultiplayerMannequinBody)
	{
		USkeletalMesh* BodyMesh = GetMesh() ? GetMesh()->GetSkeletalMeshAsset() : nullptr;
		USkeletalMesh* MinerMesh = MultiplayerMannequinBody->GetSkeletalMeshAsset();
		// Older character blueprints may assign Manny directly to CharacterMesh0.
		if (BodyMesh && MinerMesh && BodyMesh->GetPathName() == TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"))
		{
			GetMesh()->SetSkeletalMeshAsset(MinerMesh);
		}
		const bool bShowMiner = !BodyMesh && MinerMesh;
		MultiplayerMannequinBody->SetRelativeLocation(FVector(0.f, 0.f, -GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight()));
		MultiplayerMannequinBody->SetVisibility(bShowMiner);
		MultiplayerMannequinBody->SetComponentTickEnabled(bShowMiner);
	}

#if !UE_BUILD_SHIPPING
	// M1 联机冒烟测试用：每个客户端都能从日志看到它拿到了几个角色（1 个自己 + 3 个远程）。
	UE_LOG(LogTemp, Log, TEXT("[NetTest] Character BeginPlay: %s | NetMode=%d | LocalRole=%d | LocallyControlled=%d"),
		*GetName(), static_cast<int32>(GetNetMode()), static_cast<int32>(GetLocalRole()), IsLocallyControlled() ? 1 : 0);
#endif

	// Capsule-centered eye height is already established in PostInitializeComponents.

	// 头灯参数走 UPROPERTY，方便在角色蓝图里调
	if (HeadLight)
	{
		HeadLight->SetRelativeLocation(HeadLightOffset);
		HeadLight->SetIntensityUnits(ELightUnits::Lumens);
		HeadLight->SetSpecularScale(0.25f);
		HeadLight->SetAttenuationRadius(HeadLightRadiusCm);
	}
	InitializeMiningVisuals();
	const UstudyGameInstance* GI = IsLocallyControlled() ? GetGameInstance<UstudyGameInstance>() : nullptr;
	SetHeadLightScale(GI ? GI->HeadLightScale : 1.f);
	if (GetNetMode() == NM_Standalone)
	{
		bHeadLightOn = GI && GI->bRunStarted && GI->bStandaloneHeadLightOn;
	}
	OnRep_HeadLightOn();

	// 记住相机原始相对位置：震屏是从这里偏移的，结束时要还原回来。
	// 必须放在设完 CameraOffset 之后。
	if (UCameraComponent* Cam = GetFirstPersonCameraComponent())
	{
		CameraBaseRelativeLocation = Cam->GetRelativeLocation();
	}

	// 预热音效缓存：第一次 LoadObject 要读盘，正好撞上第一下挖掘会听出延迟
	StudySounds::Pickup();

	// 装备栏的初始状态（镐子显示/隐藏）
}

void AstudyCharacter::PawnClientRestart()
{
	Super::PawnClientRestart();
	// Possession/return from UI can lose a release event; never carry a held
	// input over to a newly possessed pawn.
	if (bCrouchInputHeld) { OnCrouchReleased(); }
	RefreshStanceView();
	if (const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		SetHeadLightScale(GI->HeadLightScale);
		if (GetNetMode() == NM_Standalone)
		{
			bHeadLightOn = GI->bRunStarted && GI->bStandaloneHeadLightOn;
			OnRep_HeadLightOn();
		}
	}
}

void AstudyCharacter::UpdateBedPose()
{
	const auto* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	const auto* GS = GetWorld()->GetGameState<AstudyGameState>();
	const bool bSleep = PS && PS->IsInBed() && GS && GS->GetPhase() == EGamePhase::InProgress;
	if (!bSleep && !bInBed) { return; }
	USkeletalMeshComponent* Body = GetMiningWorldMesh();
	if (bSleep != bInBed)
	{
		bInBed = bSleep;
		OnRep_HeadLightOn();
		if (bSleep)
		{
			if (IsLocallyControlled()) { StudyFoley::PlayLocal(this, EStudyFoley::BedSettle); }
			if (Body) { AwakeBodyTransform = Body->GetRelativeTransform(); }
			OnCrouchReleased();
			if (HasAuthority() || IsLocallyControlled())
			{
				UnCrouch();
				GetCharacterMovement()->StopMovementImmediately();
				GetCharacterMovement()->DisableMovement();
			}
		}
		else
		{
			if (Body) { Body->SetRelativeTransform(AwakeBodyTransform); }
			if ((HasAuthority() || IsLocallyControlled()) && GetCharacterMovement()->MovementMode == MOVE_None)
			{
				GetCharacterMovement()->SetMovementMode(MOVE_Walking);
			}
		}
	}
	if (bSleep && Body)
	{
		// Bed +X points towards the aisle. Rotate the standing model face up,
		// anchoring its feet 84 cm from the centre. Keep the capsule beside the bed.
		const FTransform& Bed = PS->SleepBed;
		const FQuat Rotation = Bed.GetRotation() * FRotator(90, 0, 0).Quaternion() * AwakeBodyTransform.GetRotation();
		Body->SetWorldLocationAndRotation(Bed.TransformPosition(FVector(84, 0, 25)), Rotation);
	}
}

void AstudyCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	Super::CalcCamera(DeltaTime, OutResult);
	// Strong bloom/lens ghosts obscure faces, signs and rock detail even when
	// a lamp has sensible photometry. Keep their suppression local to the player view.
	FPostProcessSettings& PostProcess = OutResult.PostProcessSettings;
	PostProcess.bOverride_BloomIntensity = true;
	PostProcess.BloomIntensity = 0.06f;
	PostProcess.bOverride_LensFlareIntensity = true;
	PostProcess.LensFlareIntensity = 0.f;
	PostProcess.bOverride_LocalExposureHighlightContrastScale = true;
	PostProcess.LocalExposureHighlightContrastScale = 0.72f;
	PostProcess.bOverride_LocalExposureShadowContrastScale = true;
	PostProcess.LocalExposureShadowContrastScale = 0.66f;
	OutResult.PostProcessBlendWeight = 1.f;
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	if (PS && PS->IsInBed() && bInBed)
	{
		const float Breath = FMath::Sin(GetWorld()->GetTimeSeconds() * 1.45f);
		OutResult.Location = PS->SleepBed.TransformPosition(FVector(-64, 0, 41 + Breath));
		OutResult.Rotation = FRotator(39.f + Breath, PS->SleepBed.Rotator().Yaw, -5.f);
		PostProcess.bOverride_VignetteIntensity = true;
		PostProcess.VignetteIntensity = 0.89f;
		PostProcess.bOverride_ColorGain = true;
		PostProcess.ColorGain = FVector4(0.54, 0.61, 0.73, 1.0);
	}
	const bool bInMine = PS ? PS->IsInMine() : StudyMineLevel::IsProceduralMineWorld(GetWorld());
	if (!bInMine) { return; }
	// Do not lift the unlit cave shadows when the lamp is switched off.
	PostProcess.LocalExposureShadowContrastScale = 0.92f;

	// Keep the mine camera from adapting up when the player dims or switches off the lamp.
	PostProcess.bOverride_AutoExposureMethod = true;
	PostProcess.AutoExposureMethod = AEM_Manual;
	PostProcess.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	PostProcess.AutoExposureApplyPhysicalCameraExposure = false;
	PostProcess.bOverride_AutoExposureBias = true;
	PostProcess.AutoExposureBias = MineExposureBias;

}

void AstudyCharacter::ShowTransition(const FString& Text, float Seconds)
{
	TransitionText = Text;
	TransitionTimeLeft = FMath::Max(Seconds, 0.f);
}

void AstudyCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UpdateBedPose();
	RefreshMiningToolVisuals();

	if (TransitionTimeLeft > 0.f)
	{
		TransitionTimeLeft = FMath::Max(TransitionTimeLeft - DeltaSeconds, 0.f);
	}

#if !UE_BUILD_SHIPPING
	// 仅开发冒烟测试：-M1NetSmoke 时每秒打一次服务器/各客户端看到的角色位置。
	if (FParse::Param(FCommandLine::Get(), TEXT("M1NetSmoke")) && GetWorld())
	{
		const float Now = GetWorld()->GetTimeSeconds();
		if (Now >= NextNetSmokeLogTime)
		{
			NextNetSmokeLogTime = Now + 1.f;
			const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
			UE_LOG(LogTemp, Log, TEXT("[M1Smoke] %s | NetMode=%d | Slot=%d | LocallyControlled=%d | Loc=%s"),
				*GetName(), static_cast<int32>(GetNetMode()),
				PS ? PS->GetSlotIndex() : -1,
				IsLocallyControlled() ? 1 : 0,
				*GetActorLocation().ToCompactString());
		}
	}
#endif

	// 准星提示与震屏只用于本地视角；服务器挖掘和拾取有独立的射线校验。
	if (IsLocallyControlled())
	{
		// Slate dialogs, pause and focus changes can swallow IE_Released.
		const APlayerController* PC = Cast<APlayerController>(GetController());
		if (bCrouchInputHeld && (!PC || !PC->IsInputKeyDown(EKeys::LeftControl) || IsGameplayInputBlocked() || IsDialogOpen()))
		{
			OnCrouchReleased();
		}
		UpdateFocus();
		UpdateCameraShake(DeltaSeconds);
	}
}

void AstudyCharacter::UpdateFocus()
{
	FocusedDrop = nullptr;
	FocusedMerchant.Reset();
	bFocusingLadder = false;

	UCameraComponent* Cam = GetFirstPersonCameraComponent();
	UWorld* World = GetWorld();
	if (!Cam || !World)
	{
		return;
	}

	const FVector Start = Cam->GetComponentLocation();
	// Keep the previous independent ladder reach while using exact NPC/pickup bounds.
	constexpr float LadderReachCm = 330.f;
	const FVector End = Start + Cam->GetForwardVector() * FMath::Max3(GetInteractionReachCm(), AMerchant::NpcInteractionReachCm, LadderReachCm);

	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(PickupFocus), false, this);

	// 走 Visibility 通道：石头（DigVolume）和掉落物都会挡住它，
	// 所以被岩石遮住的石头不会被"隔墙识别"。
	if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params))
	{
		AActor* HitActor = Hit.GetActor();
		if (Hit.Distance <= GetInteractionReachCm())
		{
			FocusedDrop = Cast<ADropItem>(HitActor);
		}
		if (AMerchant* Merchant = Cast<AMerchant>(HitActor))
		{
			if (const AMineElevator* Elevator = Cast<AMineElevator>(Merchant))
			{
				// Only the red/green controller hit box has Visibility collision on the lift.
				// Require the player's body to be inside the cab, not merely aiming from outside.
				if (Elevator->IsCharacterInside(this)
					&& Hit.GetComponent() == Elevator->ButtonFocusVolume.Get()
					&& Hit.Distance <= AMerchant::NpcInteractionReachCm)
				{
					FocusedMerchant = Merchant;
				}
			}
			else if (!Merchant->IsHidden() && (Merchant->IsNpc()
				? Hit.Distance <= AMerchant::NpcInteractionReachCm
				: Merchant->IsInRange(this)))
			{
				FocusedMerchant = Merchant;
			}
		}
		else if (const UStaticMeshComponent* HitStaticMesh = Cast<UStaticMeshComponent>(Hit.GetComponent()))
		{
			// Camp's MinerCot is an independent visual actor beside the AMerchant Bed.
			// A hit on that exact prop belongs to the bed, even inside the roulette
			// table's overlapping proximity radius. Resolve the matching bed by location.
			const UStaticMesh* Asset = HitStaticMesh->GetStaticMesh();
			if (Asset && Asset->GetPathName() == TEXT("/Game/MineCamp/Props/Bed/SM_MinerCot.SM_MinerCot"))
			{
				double NearestBedDistance = FMath::Square(150.0);
				for (TActorIterator<AMerchant> It(World); It; ++It)
				{
					if (It->Kind != EMerchantKind::Bed || !It->IsInRange(this))
					{
						continue;
					}
					const double Dist = FVector::DistSquared2D(It->GetActorLocation(), HitStaticMesh->GetComponentLocation());
					if (Dist < NearestBedDistance)
					{
						NearestBedDistance = Dist;
						FocusedMerchant = *It;
					}
				}
			}
		}

		// 准星指到梯子 → HUD 显示"按 E 爬梯"
		bFocusingLadder = HitActor && Hit.Distance <= LadderReachCm
			&& (Cast<ALadderActor>(HitActor) != nullptr || HitActor->ActorHasTag(TEXT("Ladder")));
	}
}

void AstudyCharacter::TryPickup()
{
	UE_LOG(LogTemplateCharacter, Warning, TEXT("[Bag] 按了 E，准星对准的是：%s"),
		FocusedDrop ? *GetNameSafe(FocusedDrop) : TEXT("（没对准任何石头）"));

	// 只捡准星对准的那一块。没对准就什么都不做（不做"附近兜底"）。
	ADropItem* Best = FocusedDrop;
	if (!Best)
	{
		return;
	}

	// M2：客户端只上报自己瞄准的掉落物，是否在范围、背包容量、是否已被别人捡走全由服务器判定。
	if (GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		if (IsLocallyControlled())
		{
			RequestPickupDrop(Best);
		}
		return;
	}

	// 背包装不下就不捡（PRD：装满了就装不进去）
	if (CarriedWeightKg + Best->WeightKg > MaxCarryKg)
	{
		UE_LOG(LogTemplateCharacter, Warning,
			TEXT("[Bag] 背包装不下 %.3f kg（当前 %.3f / %.1f）"),
			Best->WeightKg, CarriedWeightKg, MaxCarryKg);
		return;
	}

	const float Added = Best->WeightKg;
	const float GoldGrams = Best->GoldGrams;
	const bool bRubble = Best->bIsRubble;

	CarriedWeightKg += Added;
	CarriedGoldGrams += GoldGrams;
	Best->Destroy();

	UpdateSpeedPenalty();

	// 拾取音效（Bag_Handle_1-5 开头有 90ms 静音，跳过它）
	UGameplayStatics::SpawnSound2D(this, StudySounds::Pickup(), 0.7f,
		FMath::FRandRange(0.95f, 1.08f), PickupSoundStartTime);

	UE_LOG(LogTemplateCharacter, Warning,
		TEXT("[Bag] 捡起 %.3f kg %s（黄金 %.4f g）→ %.3f / %.1f kg（%.0f%%）移速 x%.2f"),
		Added, bRubble ? TEXT("石渣") : TEXT("矿石"), GoldGrams,
		CarriedWeightKg, MaxCarryKg,
		(CarriedWeightKg / MaxCarryKg) * 100.0f,
		GetCharacterMovement()->MaxWalkSpeed / BaseMaxWalkSpeed);
	TryAutoUnloadAfterPickup();
}

void AstudyCharacter::TryAutoUnloadAfterPickup()
{
	// A new pickup inside a previously-entered unload volume generates no BeginOverlap.
	// Inspect only current overlaps, on the authority, and use the exact same zone entry service.
	if (!HasAuthority()) { return; }
	TArray<AActor*> Overlapping;
	GetOverlappingActors(Overlapping);
	for (AActor* Actor : Overlapping)
	{
		if (AMineElevator* Elevator = Cast<AMineElevator>(Actor))
		{
			if (Elevator->TryUnloadCharacter(this)) { return; }
		}
		else if (AUnloadZone* Zone = Cast<AUnloadZone>(Actor))
		{
			if (Zone->TryUnloadCharacter(this)) { return; }
		}
	}
}

float AstudyCharacter::UnloadAll(){
	const float Delivered = CarriedGoldGrams;
	if (CarriedWeightKg <= 0.f && Delivered <= 0.f)
	{
		return 0.f;
	}

	UE_LOG(LogTemplateCharacter, Warning,
		TEXT("[Bag] 卸货：放下 %.3f kg，交回 %.4f g 黄金"), CarriedWeightKg, Delivered);

	CarriedWeightKg = 0.f;
	CarriedGoldGrams = 0.f;
	UpdateSpeedPenalty();

	return Delivered;
}

void AstudyCharacter::RequestRestart()
{
	// R only restarts a finished solo run; never sever or restart a multiplayer room.
	const UWorld* World = GetWorld();
	if (!World || World->GetNetMode() != NM_Standalone || !IsLocallyControlled()) { return; }
	const AstudyGameState* GS = World->GetGameState<AstudyGameState>();
	if (!GS || GS->GetPhase() != EGamePhase::Finished)
	{
		return;
	}

	// 重新加载当前关卡。
	// GetCurrentLevelName 的第二个参数会把 PIE 前缀（UEDPIE_0_）去掉，
	// 不去的话在编辑器里会找不到关卡名。
	const FString LevelName = UGameplayStatics::GetCurrentLevelName(this, /*bRemovePrefixString*/ true);

	// 清掉"已开局"标记，这样新关卡 BeginPlay 时会 ResetRun 重开一局
	if (UstudyGameInstance* GI = Cast<UstudyGameInstance>(UGameplayStatics::GetGameInstance(this)))
	{
		GI->bRunStarted = false;
	}

	UE_LOG(LogTemplateCharacter, Warning, TEXT("[Match] 按 R 重开：%s"), *LevelName);
	UGameplayStatics::OpenLevel(this, FName(*LevelName));
}

void AstudyCharacter::UpdateSpeedPenalty()
{
	// PRD：背包越满走得越慢，装满时只剩 60%
	const float LoadRatio = FMath::Clamp(CarriedWeightKg / FMath::Max(MaxCarryKg, 1.f), 0.f, 1.f);
	const float Scale = FMath::Lerp(1.f, FullLoadSpeedScale, LoadRatio);

	if (UCharacterMovementComponent* MoveComp = GetCharacterMovement())
	{
		MoveComp->MaxWalkSpeed = BaseMaxWalkSpeed * Scale;
		MoveComp->MaxWalkSpeedCrouched = BaseMaxWalkSpeed * Scale * MinerCrouchSpeedRatio;
	}
}

void AstudyCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{	
	// Set up action bindings
	if (UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		// Jumping
		EnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Started, this, &AstudyCharacter::DoJumpStart);
		EnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Completed, this, &AstudyCharacter::DoJumpEnd);
		// Digging：按下挖一次并开始连挖，松开停止
		EnhancedInputComponent->BindAction(DigAction, ETriggerEvent::Started, this, &AstudyCharacter::DoDig);
		EnhancedInputComponent->BindAction(DigAction, ETriggerEvent::Completed, this, &AstudyCharacter::StopDigRepeat);
		// Moving
		EnhancedInputComponent->BindAction(MoveAction, ETriggerEvent::Triggered, this, &AstudyCharacter::MoveInput);

		// Looking/Aiming
		EnhancedInputComponent->BindAction(LookAction, ETriggerEvent::Triggered, this, &AstudyCharacter::LookInput);
		EnhancedInputComponent->BindAction(MouseLookAction, ETriggerEvent::Triggered, this, &AstudyCharacter::MouseLookInput);
	}
	else
	{
		UE_LOG(Logstudy, Error, TEXT("'%s' Failed to find an Enhanced Input Component! This template is built to use the Enhanced Input system. If you intend to use the legacy system, then you will need to update this C++ file."), *GetNameSafe(this));
	}

	// 按 E 拾取。
	// 这里用传统按键绑定（BindKey），不用建 IA 资产 —— 少一步编辑器配置。
	// 注意：ClimbComponent 也绑了 E（爬梯子）。两个绑定会同时响应，
	// 站在梯子旁边又踩着石头时会一起触发。以后要合并再说。
	if (PlayerInputComponent)
	{
		// E：按下立刻捡一块，按住每 PickupInterval 秒再捡一块
		PlayerInputComponent->BindKey(EKeys::E, IE_Pressed, this, &AstudyCharacter::OnPickupPressed);
		PlayerInputComponent->BindKey(EKeys::E, IE_Released, this, &AstudyCharacter::OnPickupReleased);

		// R：结算之后重开一局（其他阶段按了没反应）
		PlayerInputComponent->BindKey(EKeys::R, IE_Pressed, this, &AstudyCharacter::RequestRestart);

		// T：开关头灯（矿洞里黑，和 E 分开一个键）
		PlayerInputComponent->BindKey(EKeys::T, IE_Pressed, this, &AstudyCharacter::ToggleHeadLight);

		// Hold Left Ctrl to crouch. Releasing requests a collision-safe stand-up.
		PlayerInputComponent->BindKey(EKeys::LeftControl, IE_Pressed, this, &AstudyCharacter::OnCrouchPressed);
		PlayerInputComponent->BindKey(EKeys::LeftControl, IE_Released, this, &AstudyCharacter::OnCrouchReleased);

		// 对话：数字键选选项 / 输入数字，Enter 确认，Backspace 退格，Esc 取消
		PlayerInputComponent->BindKey(EKeys::Zero, IE_Pressed, this, &AstudyCharacter::DialogDigit0);
		PlayerInputComponent->BindKey(EKeys::One, IE_Pressed, this, &AstudyCharacter::DialogDigit1);
		PlayerInputComponent->BindKey(EKeys::Two, IE_Pressed, this, &AstudyCharacter::DialogDigit2);
		PlayerInputComponent->BindKey(EKeys::Three, IE_Pressed, this, &AstudyCharacter::DialogDigit3);
		PlayerInputComponent->BindKey(EKeys::Four, IE_Pressed, this, &AstudyCharacter::DialogDigit4);
		PlayerInputComponent->BindKey(EKeys::Five, IE_Pressed, this, &AstudyCharacter::DialogDigit5);
		PlayerInputComponent->BindKey(EKeys::Six, IE_Pressed, this, &AstudyCharacter::DialogDigit6);
		PlayerInputComponent->BindKey(EKeys::Seven, IE_Pressed, this, &AstudyCharacter::DialogDigit7);
		PlayerInputComponent->BindKey(EKeys::Eight, IE_Pressed, this, &AstudyCharacter::DialogDigit8);
		PlayerInputComponent->BindKey(EKeys::Nine, IE_Pressed, this, &AstudyCharacter::DialogDigit9);
		PlayerInputComponent->BindKey(EKeys::Enter, IE_Pressed, this, &AstudyCharacter::DialogConfirm);
		PlayerInputComponent->BindKey(EKeys::BackSpace, IE_Pressed, this, &AstudyCharacter::DialogBackspace);
		// Esc：没开对话框时开关设置菜单，开了就取消对话（在 OnEscapePressed 里分发）
		PlayerInputComponent->BindKey(EKeys::Escape, IE_Pressed, this, &AstudyCharacter::OnEscapePressed);

		// 对话列表翻页（工艺品卖货 / 听泉鉴宝）：↑↓ 一件一件，PageUp/Down 一页
		PlayerInputComponent->BindKey(EKeys::Up, IE_Pressed, this, &AstudyCharacter::DialogScrollUp);
		PlayerInputComponent->BindKey(EKeys::Down, IE_Pressed, this, &AstudyCharacter::DialogScrollDown);
		PlayerInputComponent->BindKey(EKeys::PageUp, IE_Pressed, this, &AstudyCharacter::DialogScrollPageUp);
		PlayerInputComponent->BindKey(EKeys::PageDown, IE_Pressed, this, &AstudyCharacter::DialogScrollPageDown);

		// 滚轮：对话框的鼠标用户也得能翻（FInputModeGameAndUI 下 Slate 不吃的轴事件会落到这里）
		PlayerInputComponent->BindAxisKey(EKeys::MouseWheelAxis, this, &AstudyCharacter::DialogScrollAxis);

		// Tab：资产排行（按住看，再按一下关）
		PlayerInputComponent->BindKey(EKeys::Tab, IE_Pressed, this, &AstudyCharacter::OnRankPressed);

		// B：工艺品背包
		PlayerInputComponent->BindKey(EKeys::B, IE_Pressed, this, &AstudyCharacter::OnBagPressed);
	}
}

void AstudyCharacter::OpenOptionDialog(const FString& Title, const FString& Body, const TArray<FString>& Options)
{
	DialogMode = EDialogMode::Options;
	DialogTitle = Title;
	DialogBody = Body;
	DialogOptions = Options;
	DialogPrompt.Reset();
	DialogInput.Reset();

	// 新对话默认不可滚：要滚的（每日播报）在这之后自己 SetDialogBodyScrollable(true)
	bDialogBodyScrollable = false;
}

void AstudyCharacter::OpenMorningReport(const FString& Body)
{
	// A report never retains a merchant target or number-entry widgets.
	CloseDialog();
	OpenOptionDialog(TEXT("醒 了"), Body, { TEXT("知道了") });
	SetDialogBodyScrollable(true);
}

void AstudyCharacter::OpenNumberDialog(const FString& Title, const FString& Body, const FString& Prompt, float MaxValue)
{
	DialogMode = EDialogMode::NumberInput;
	DialogTitle = Title;
	DialogBody = Body;
	DialogPrompt = Prompt;
	DialogMaxValue = FMath::Max(MaxValue, 0.f);
	DialogOptions.Reset();
	DialogInput.Reset();
}

void AstudyCharacter::CloseDialog()
{
	DialogMode = EDialogMode::None;
	DialogTitle.Reset();
	DialogBody.Reset();
	DialogPrompt.Reset();
	DialogInput.Reset();
	DialogOptions.Reset();
	DialogMaxValue = 0.f;
	DialogMaxValue2 = 0.f;
	DialogMerchant = nullptr;
	bDialogBodyScrollable = false;
}

void AstudyCharacter::OnDialogDigit(int32 Digit)
{
	if (DialogMode == EDialogMode::Options)
	{
		// 选项模式：1/2/3 直接选
		if (Digit >= 1 && Digit <= DialogOptions.Num())
		{
			DialogChoose(Digit - 1);
		}
		return;
	}

	if (DialogMode == EDialogMode::NumberInput)
	{
		// 数字模式：往输入框里塞
		if (DialogInput.Len() < 6)
		{
			DialogInput.AppendChar(static_cast<TCHAR>(TEXT('0') + Digit));
		}
		return;
	}
}

void AstudyCharacter::DialogBackspace()
{
	if (DialogMode != EDialogMode::NumberInput || DialogInput.IsEmpty())
	{
		return;
	}

	DialogInput.LeftChopInline(1);
}

void AstudyCharacter::DialogConfirm()
{
	if (DialogMode != EDialogMode::NumberInput)
	{
		return;
	}

	const float Value = FCString::Atof(*DialogInput);

	// 先关对话再回调，避免回调里又开新对话被清掉
	AMerchant* M = DialogMerchant;
	CloseDialog();

	if (M && Value >= 0.f)
	{
		if (GetPlayerState<AstudyMultiplayerPlayerState>() && !M->UsesSharedEconomyDialog())
		{
			if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(GetController()))
			{
				StudyPC->HandleM2DialogNumber(M, Value);
			}
			return;
		}
		M->OnDialogNumber(this, Value);
	}
}

void AstudyCharacter::DialogSubmitNumber(float Value)
{
	// 行内输入：不关对话 —— 让商人自己决定要不要重刷一遍内容。
	// 允许 0：卖黄金那个页面里，"掺 0 克黄铜"是一个合法输入。
	AMerchant* M = DialogMerchant;
	if (!M || Value < 0.f)
	{
		return;
	}

	if (GetPlayerState<AstudyMultiplayerPlayerState>() && !M->UsesSharedEconomyDialog())
	{
		if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(GetController()))
		{
			StudyPC->HandleM2DialogNumber(M, Value);
		}
		return;
	}

	M->OnDialogNumber(this, Value);
}

void AstudyCharacter::DialogSubmitNumber2(float Value)
{
	AMerchant* M = DialogMerchant;
	if (!M || Value < 0.f)
	{
		return;
	}

	if (GetPlayerState<AstudyMultiplayerPlayerState>() && !M->UsesSharedEconomyDialog())
	{
		if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(GetController()))
		{
			StudyPC->HandleM2DialogNumber(M, Value);
		}
		return;
	}

	M->OnDialogNumber2(this, Value);
}

void AstudyCharacter::SetDialogNumberPrefill(float Value, bool bSecond)
{
	// 整数就不显示小数点，10.0 g 看着别扭
	const bool bWhole = FMath::IsNearlyEqual(Value, FMath::RoundToFloat(Value), 0.05f);
	const FString Text = bWhole
		? FString::Printf(TEXT("%.0f"), Value)
		: FString::Printf(TEXT("%.1f"), Value);

	if (bSecond)
	{
		NumberPrefill2 = Text;
		++NumberPrefillVer2;
	}
	else
	{
		NumberPrefill1 = Text;
		++NumberPrefillVer1;
	}
}

const FString& AstudyCharacter::GetDialogNumberPrefill(bool bSecond) const
{
	return bSecond ? NumberPrefill2 : NumberPrefill1;
}

int32 AstudyCharacter::GetDialogNumberPrefillVersion(bool bSecond) const
{
	return bSecond ? NumberPrefillVer2 : NumberPrefillVer1;
}

void AstudyCharacter::DialogCancel()
{
	CloseDialog();
}

void AstudyCharacter::DialogChoose(int32 Index)
{
	if (DialogMode != EDialogMode::Options || !DialogOptions.IsValidIndex(Index))
	{
		return;
	}

	AMerchant* M = DialogMerchant;
	CloseDialog();

	if (M)
	{
		if (GetPlayerState<AstudyMultiplayerPlayerState>() && !M->UsesSharedEconomyDialog())
		{
			if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(GetController()))
			{
				StudyPC->HandleM2DialogOption(M, Index);
			}
			return;
		}
		M->OnDialogOption(this, Index);
	}
}

void AstudyCharacter::DialogScroll(int32 Delta)
{
	// 只有"选项列表"能翻；填数字的页面（报含金量 / 卖多少克）翻页没意义
	if (DialogMode != EDialogMode::Options || Delta == 0)
	{
		return;
	}

	AMerchant* M = DialogMerchant;
	if (M)
	{
		M->OnDialogScroll(this, Delta);
		return;
	}

	// 没有商人（每日播报这种）：翻页 = 滚正文
	if (bDialogBodyScrollable)
	{
		if (APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			if (ABagHUD* HUD = Cast<ABagHUD>(PC->GetHUD()))
			{
				HUD->ScrollDialogBody(Delta * 48.f);
			}
		}
	}
}

void AstudyCharacter::DialogScrollAxis(float Value)
{
	// 一次滚轮事件最多走一件：有的鼠标一档报 1.0，有的报 3.0，
	// 直接拿 Value 当步长会让"滚一格跳三件"。
	if (FMath::Abs(Value) < 0.01f)
	{
		return;
	}

	// 往上滚 = 看前面的（列表往上的方向）
	DialogScroll(Value > 0.f ? -1 : 1);
}

void AstudyCharacter::StudyTestShelf(int32 Count)
{
	Count = FMath::Clamp(Count, 1, 20000);

	double TotalCost = 0.0;
	double TotalReal = 0.0;
	int32 ProfitableShelves = 0;
	float MinRatio = 1.e9f;
	float MaxRatio = -1.e9f;

	for (int32 i = 0; i < Count; ++i)
	{
		TArray<FShelfSlot> TestShelf;
		UstudyGameInstance::GenerateShelf(1 + (i % 12), 100000 + i, TestShelf);

		double Cost = 0.0;
		double Real = 0.0;
		for (const FShelfSlot& S : TestShelf)
		{
			Cost += S.Item.Price;
			Real += UstudyGameInstance::GetRealValue(S.Item);
		}

		if (Cost <= 0.0)
		{
			continue;
		}

		TotalCost += Cost;
		TotalReal += Real;

		const float Ratio = static_cast<float>(Real / Cost);
		MinRatio = FMath::Min(MinRatio, Ratio);
		MaxRatio = FMath::Max(MaxRatio, Ratio);
		if (Ratio > 1.0f)
		{
			++ProfitableShelves;
		}
	}

	const double AvgRatio = (TotalCost > 0.0) ? (TotalReal / TotalCost) : 0.0;

	UE_LOG(LogTemp, Warning,
		TEXT("[ShelfTest] %d 张货架 | 平均变现/成本 = %.3f（平均亏 %.1f%%）| 最低 %.3f | 最高 %.3f | 能赚钱的张数 = %d"),
		Count, AvgRatio, (1.0 - AvgRatio) * 100.0, MinRatio, MaxRatio, ProfitableShelves);
}

bool AstudyCharacter::IsHandicraftPanelOpen() const
{
	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (const ABagHUD* HUD = Cast<ABagHUD>(PC->GetHUD()))
		{
			return HUD->IsHandicraftPanelOpen();
		}
	}
	return false;
}

void AstudyCharacter::StudySettle()
{
	// 调试用：立刻结算，不用真玩满 12 天（验证称号 / 四行名次）
	if (AstudyGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AstudyGameMode>() : nullptr)
	{
		UE_LOG(LogTemp, Log, TEXT("[Match] 控制台强制结算（StudySettle）"));
		GM->ForceSettle();
	}
}

void AstudyCharacter::StudyInputState()
{
	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Input] 没有 PlayerController，角色还没被 Possess"));
		return;
	}

	bool bPanel = false;
	bool bMenu = false;
	if (const ABagHUD* HUD = Cast<ABagHUD>(PC->GetHUD()))
	{
		bPanel = HUD->IsHandicraftPanelOpen();
		bMenu = HUD->IsMenuOpen();
	}

	UE_LOG(LogTemp, Warning,
		TEXT("[Input] 锁移动=%d 锁视角=%d 鼠标=%d | 货架/背包=%d 菜单=%d 对话=%d 屏蔽动作=%d"),
		PC->IsMoveInputIgnored() ? 1 : 0,
		PC->IsLookInputIgnored() ? 1 : 0,
		PC->bShowMouseCursor ? 1 : 0,
		bPanel ? 1 : 0,
		bMenu ? 1 : 0,
		IsDialogOpen() ? 1 : 0,
		bGameplayInputBlocked ? 1 : 0);
}

void AstudyCharacter::OnBagPressed()
{
	// Both modes read the same inventory presentation; networked mode never falls back to solo.
	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (ABagHUD* HUD = Cast<ABagHUD>(PC->GetHUD()))
		{
			HUD->ToggleBag();
		}
	}
}

void AstudyCharacter::OnRankPressed()
{
	// 两种模式共用 HUD 的 Tab 面板，数据源由面板根据当前世界选择。
	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (ABagHUD* HUD = Cast<ABagHUD>(PC->GetHUD()))
		{
			HUD->ToggleRank();
		}
	}
}

void AstudyCharacter::OnEscapePressed()
{
	// 有对话框时：ESC 还是「取消对话」
	if (IsDialogOpen())
	{
		DialogCancel();
		return;
	}

	// 没对话时：先关掉货架/背包面板，再开关 ESC 设置菜单
	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (ABagHUD* HUD = Cast<ABagHUD>(PC->GetHUD()))
		{
			if (!HUD->CloseHandicraftPanels())
			{
				HUD->TogglePauseMenu();
			}
		}
	}
}

void AstudyCharacter::SetHeadLightScale(float Scale)
{
	if (HeadLight)
	{
		// Preserve the 600 lm baseline and the complete, linear 0–200% user scale.
		const float BaseIntensity = FMath::Clamp(HeadLightIntensity, 0.f, BaseHeadLightLumensLimit);
		const float IntensityScale = FMath::Clamp(FMath::IsFinite(Scale) ? Scale : 1.f,
			0.f, UstudyGameInstance::MaxHeadLightScale);
		HeadLight->SetIntensity(BaseIntensity * IntensityScale);
	}
}

void AstudyCharacter::ToggleHeadLight()
{
	if (!HeadLight || !IsLocallyControlled())
	{
		return;
	}

	UGameplayStatics::PlaySound2D(this, StudySounds::Switch(), 0.7f);
	ServerToggleHeadLight();
}

void AstudyCharacter::ServerToggleHeadLight_Implementation()
{
	bHeadLightOn = !bHeadLightOn;
	if (GetNetMode() == NM_Standalone)
	{
		if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>()) { GI->bStandaloneHeadLightOn = bHeadLightOn; }
	}
	OnRep_HeadLightOn();
	ForceNetUpdate();

	UE_LOG(LogTemplateCharacter, Log, TEXT("[HeadLight] %s"), bHeadLightOn ? TEXT("开") : TEXT("关"));
}

void AstudyCharacter::OnRep_HeadLightOn()
{
	if (HeadLight)
	{
		HeadLight->SetVisibility(bHeadLightOn && !bInBed, true);
	}
}

void AstudyCharacter::OnPickupPressed()
{
	if (bInBed && !bGameplayInputBlocked && IsDialogOpen()) { CloseDialog(); return; }
	if (bInBed && !bGameplayInputBlocked)
	{
		if (auto* PC = Cast<AstudyPlayerController>(GetController())) { PC->RequestSetReady(false); }
		return;
	}
	// 面板/加载/结算期间 E 不响应（否则会和面板叠在一起）
	if (IsGameplayInputBlocked())
	{
		return;
	}

	// ① 对话开着的时候，E 只是关掉对话
	if (IsDialogOpen())
	{
		CloseDialog();
		return;
	}

	// ② 附近有商人：优先和他交互（营地里按 E 不该去捡石头）
	UpdateFocus();
	if (AMerchant* Nearby = FindNearbyMerchant())
	{
		if (GetPlayerState<AstudyMultiplayerPlayerState>())
		{
			if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(GetController()))
			{
				StudyPC->BeginM2MerchantInteraction(Nearby, this);
			}
			return;
		}
		Nearby->Interact(this);
		return;
	}

	// ③ 捡东西（准星对准的，或者附近最近的）
	TryPickup();

	// 按住 E 连续捡：每 PickupInterval 秒尝试捡一块
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().SetTimer(
			PickupRepeatHandle, this, &AstudyCharacter::TryPickup,
			FMath::Max(PickupInterval, 0.02f), /*bLoop*/ true);
	}
}

AMerchant* AstudyCharacter::FindNearbyMerchant() const
{
	if (AMerchant* Merchant = FocusedMerchant.Get())
	{
		return Merchant->IsHidden() ? nullptr : Merchant;
	}
	// The bed mesh can be a separate actor in older maps. Keep the proximity
	// interaction for furniture, but never override an aimed pickup or ladder.
	UWorld* World = GetWorld();
	if (!World || FocusedDrop || bFocusingLadder)
	{
		return nullptr;
	}

	// Furniture proximity volumes may overlap; pick the actual nearest target rather
	// than whichever actor the iterator happens to return first.
	AMerchant* Nearest = nullptr;
	double NearestDistSquared = TNumericLimits<double>::Max();
	for (TActorIterator<AMerchant> It(World); It; ++It)
	{
		if (!It->IsNpc() && It->IsInRange(this))
		{
			const double DistanceSquared = FVector::DistSquared2D(GetActorLocation(), It->GetActorLocation());
			if (DistanceSquared < NearestDistSquared)
			{
				Nearest = *It;
				NearestDistSquared = DistanceSquared;
			}
		}
	}
	return Nearest;
}

void AstudyCharacter::OnPickupReleased()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(PickupRepeatHandle);
	}
}

void AstudyCharacter::TriggerDigShake()
{
	// 没在震的时候才重新取基准位置（正在震时取会把偏移当成基准，越震越偏）
	if (ShakeTimeLeft <= 0.f)
	{
		if (UCameraComponent* Cam = GetFirstPersonCameraComponent())
		{
			CameraBaseRelativeLocation = Cam->GetRelativeLocation();
		}
	}

	ShakeTimeLeft = DigShakeDuration;
	ShakeTotalTime = FMath::Max(DigShakeDuration, 0.001f);
	ShakeAmplitude = DigShakeOffsetCm;
}

void AstudyCharacter::UpdateCameraShake(float DeltaSeconds)
{
	UCameraComponent* Cam = GetFirstPersonCameraComponent();
	if (!Cam || ShakeTimeLeft <= 0.f)
	{
		return;
	}

	ShakeTimeLeft -= DeltaSeconds;

	if (ShakeTimeLeft <= 0.f)
	{
		// 结束：还原到原位
		Cam->SetRelativeLocation(CameraBaseRelativeLocation);
		return;
	}

	// 越接近结束，幅度越小（线性衰减）
	const float Alpha = ShakeTimeLeft / ShakeTotalTime;
	const float Amp = ShakeAmplitude * Alpha;

	const FVector Offset(
		FMath::FRandRange(-Amp, Amp),
		FMath::FRandRange(-Amp, Amp),
		FMath::FRandRange(-Amp, Amp));

	Cam->SetRelativeLocation(CameraBaseRelativeLocation + Offset);
}


void AstudyCharacter::MoveInput(const FInputActionValue& Value)
{
	// get the Vector2D move axis
	FVector2D MovementVector = Value.Get<FVector2D>();

	// pass the axis values to the move input
	DoMove(MovementVector.X, MovementVector.Y);

}

void AstudyCharacter::LookInput(const FInputActionValue& Value)
{
	// get the Vector2D look axis
	FVector2D LookAxisVector = Value.Get<FVector2D>();

	// pass the axis values to the aim input
	DoAim(LookAxisVector.X, LookAxisVector.Y);

}

void AstudyCharacter::MouseLookInput(const FInputActionValue& Value)
{
	if (!IsLocallyControlled()) { return; }
	const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	const float Scale = GI ? GI->GetMouseLookSensitivity() : 1.f;
	const FVector2D MouseDelta = Value.Get<FVector2D>() * Scale;
	DoAim(MouseDelta.X, MouseDelta.Y);
}

void AstudyCharacter::DoAim(float Yaw, float Pitch)
{
	if (GetController())
	{
		// pass the rotation inputs
		AddControllerYawInput(Yaw);
		AddControllerPitchInput(Pitch);
	}
}

void AstudyCharacter::DoMove(float Right, float Forward)
{
	if (bInBed) { return; }
	if (GetController())
	{
		// pass the move inputs
		AddMovementInput(GetActorRightVector(), Right);
		AddMovementInput(GetActorForwardVector(), Forward);
	}
}

void AstudyCharacter::DoJumpStart()
{
	if (IsGameplayInputBlocked())
	{
		return;
	}

	// pass Jump to the character
	Jump();
}

void AstudyCharacter::DoJumpEnd()
{
	// pass StopJumping to the character
	StopJumping();
}
void AstudyCharacter::DoDig()
{
	if (IsGameplayInputBlocked())
	{
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// 只有"进行中"阶段才能挖。准备阶段和结算之后按左键不生效。
	// 取不到我们的 GameState 时（比如在别的测试地图里跑）不拦截，保持原行为。
	if (const AstudyGameState* GS = World->GetGameState<AstudyGameState>())
	{
		if (GS->GetPhase() != EGamePhase::InProgress)
		{
			return;
		}
	}

	// 冷却中：忽略这次（长按的循环计时器会自己再叫）
	const double Now = World->GetTimeSeconds();
	if (Now - LastDigTime < (double)DigCooldownSeconds)
	{
		return;
	}
	LastDigTime = Now;

	PerformDig();

	// 按住左键：每 DigCooldownSeconds 自动再挖一次
	World->GetTimerManager().SetTimer(
		DigRepeatHandle, this, &AstudyCharacter::DoDigRepeat, DigCooldownSeconds, /*bLoop*/ true);
}

void AstudyCharacter::DoDigRepeat()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// 阶段变了（结算了）：停掉连挖，别让它一直空转
	if (const AstudyGameState* GS = World->GetGameState<AstudyGameState>())
	{
		if (GS->GetPhase() != EGamePhase::InProgress)
		{
			World->GetTimerManager().ClearTimer(DigRepeatHandle);
			return;
		}
	}

	// 计时器回调：周期本身就等于冷却，所以这里不再检查
	LastDigTime = World->GetTimeSeconds();
	PerformDig();
}

void AstudyCharacter::StopDigRepeat()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(DigRepeatHandle);
	}
}

void AstudyCharacter::PerformDig()
{
	UCameraComponent* Cam = GetFirstPersonCameraComponent();
	UWorld* World = GetWorld();
	if (!Cam || !World) { return; }

	const FVector Start = Cam->GetComponentLocation();
	const FVector End = Start + Cam->GetForwardVector() * DigReachCm;
	if (GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		// No local old-collision hit is required; server resolves the authoritative direction and hit.
		if (IsLocallyControlled())
		{
			const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
			if (PS && PS->IsInMine() && PS->IsAlive())
			{
				LastMiningFoleySwingTime = World->GetTimeSeconds();
				PlayMiningFirstPersonSwing();
				StudyFoley::PlayLocal(this, EStudyFoley::PickSwing, 0.65f);
			}
			RequestDigAtAimPoint(End);
		}
		return;
	}
	const FStudyDigHit Hit = FindStudyDigHit(World, this, Start, End);
	if (!Hit.Primary) { return; }
	LastMiningFoleySwingTime = World->GetTimeSeconds();
	PlayMiningFirstPersonSwing();
	StudyFoley::PlayLocal(this, EStudyFoley::PickSwing, 0.65f);
	const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	const int32 ToolLevel = GI ? GI->MiningToolLevel : StudyRules::StartingMiningToolLevel;
	const float Radius = StudyMineLevel::DigRadiusCm(Hit.Primary->MineIndex, ToolLevel, DigRadiusCm);
	if (Radius <= 0.f)
	{
		QueueMiningContact(Hit.Contact, INDEX_NONE, static_cast<uint8>(EStudyContact::Resist),
			FMath::Max(0.0, MiningContactOffset - (World->GetTimeSeconds() - LastMiningFoleySwingTime)));
		return;
	}
	int32 Carved = 0;
	float Ore = 0.f;
	const float Removed = CarveStudyDigHit(Hit, Radius, Carved, Ore);
	if (Removed > 0.f)
	{
		const EStudyContact Kind = DescribeCarve(Hit, Removed, Ore);
		QueueMiningContact(Hit.Contact, INDEX_NONE, static_cast<uint8>(Kind),
			FMath::Max(0.0, ContactOffsetFor(Kind) - (World->GetTimeSeconds() - LastMiningFoleySwingTime)));
		TriggerDigShake();
	}
}

void AstudyCharacter::QueueMiningContact(const FVector& Contact, int32 SourceArea, uint8 ImpactKind, double Delay)
{
	const EStudyContact Kind = static_cast<EStudyContact>(ImpactKind);
	const EStudyFoley Cue = StudyContactSound(Kind);
	if (!GetWorld() || Cue == EStudyFoley::Count || !CanHearFoleyArea(SourceArea)) { return; }

	// Cosmetic timers only; the actual carve, loot and camera shake stay on their existing path.
	// Weak binding plus a fresh area/teleport check prevents old sounds from following a player.
	const double TeleportStamp = SuppressLandingFoleyUntil;
	auto Schedule = [this, Contact, SourceArea, TeleportStamp](EStudyFoley Sound, float Gain, double Wait)
	{
		auto Play = [this, Contact, SourceArea, TeleportStamp, Sound, Gain]()
		{
			if (SuppressLandingFoleyUntil != TeleportStamp || !CanHearFoleyArea(SourceArea)) { return; }
			if (GetNetMode() != NM_Standalone && StudyFoleyArea(GetPlayerState<AstudyMultiplayerPlayerState>()) != SourceArea) { return; }
			StudyFoley::PlayWorld(this, Sound, Contact, Gain);
		};
		if (Wait <= 0.0) { Play(); }
		else
		{
			FTimerHandle CueTimer;
			GetWorldTimerManager().SetTimer(CueTimer, FTimerDelegate::CreateWeakLambda(this, Play),
				static_cast<float>(Wait), false);
		}
	};

	Schedule(Cue, Kind == EStudyContact::Resist ? 0.72f : 0.94f, Delay);
	if (Kind == EStudyContact::Ore)
	{
		// A small separate fall of loose chips after a real ore strike, never another main hit.
		Schedule(EStudyFoley::Rubble, 0.37f, Delay + 0.070);
	}
}

void AstudyCharacter::MulticastMiningSwing_Implementation(FVector_NetQuantize10 Contact, int32 SourceArea, uint8 ImpactKind)
{
	if (GetNetMode() == NM_DedicatedServer || !GetWorld()) { return; }
	const bool bOwnerView = IsLocallyControlled();
	if (!bOwnerView) { PlayMiningThirdPersonSwing(); } // Local input already animated exactly once.
	if (!CanHearFoleyArea(SourceArea)) { return; }
	const double Offset = ContactOffsetFor(static_cast<EStudyContact>(ImpactKind));
	double Delay = Offset;
	if (bOwnerView)
	{
		// The owner already began the local swing. A late confirmation must not
		// restart that animation or incur another full impact delay.
		const double Age = GetWorld()->GetTimeSeconds() - LastMiningFoleySwingTime;
		const auto* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
		const bool bAmbiguousOldSwing = !HasAuthority() && PS
			&& PS->GetPingInMilliseconds() * 0.001f >= DigCooldownSeconds * 0.75f;
		Delay = (LastMiningFoleySwingTime >= 0.0 && Age >= 0.0 && !bAmbiguousOldSwing)
			? FMath::Max(0.0, Offset - Age) : 0.0;
	}
	else
	{
		StudyFoley::PlayWorld(this, EStudyFoley::PickSwing, GetPawnViewLocation(), 0.56f);
	}
	QueueMiningContact(Contact, SourceArea, ImpactKind, Delay);
}

void AstudyCharacter::RequestDigAtAimPoint(const FVector& AimPoint)
{
	// 客户端只发送请求；是否命中、冷却、挖哪些块、掉什么全部由服务器算。
	ServerRequestDig(AimPoint);
}

void AstudyCharacter::ClientPlayMineDigFeedback_Implementation()
{
	if (IsLocallyControlled()) { TriggerDigShake(); } // Sound comes only through confirmed contact.
}

void AstudyCharacter::RequestPickupDrop(ADropItem* TargetDrop)
{
	ServerRequestPickup(TargetDrop);
}

void AstudyCharacter::ServerRequestDig_Implementation(FVector_NetQuantize ImpactPoint)
{
	UWorld* World = GetWorld();
	AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	if (!World || !GS || !PS)
	{
		return;
	}

	if (GS->GetPhase() != EGamePhase::InProgress || !PS->IsAlive() || !PS->IsInMine() || PS->MineTimeLeft <= 0.f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Dig] 拒绝挖掘：%s slot=%d 不在有效的矿洞开采会话中"),
			*GetNameSafe(this), PS->GetSlotIndex());
		return;
	}

	const double Now = World->GetTimeSeconds();
	if (Now - LastServerDigTime < static_cast<double>(DigCooldownSeconds) * 0.9)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2Dig] 拒绝挖掘：%s 冷却中（%.2fs < %.2fs）"),
			*GetNameSafe(this), Now - LastServerDigTime, DigCooldownSeconds);
		return;
	}

	const FVector Start = GetPawnViewLocation();
	const FVector ToAim = FVector(ImpactPoint) - Start;
	const FVector Dir = ToAim.GetSafeNormal();
	if (Dir.IsNearlyZero() || ToAim.SizeSquared() < 100.0)
	{
		return;
	}

	// 服务器从自己的角色位置沿客户端报告的方向重新射线，不使用客户端上报的命中 Actor/坐标。
	const FVector End = Start + Dir * (DigReachCm + 25.f);
	const FStudyDigHit Hit = FindStudyDigHit(World, this, Start, End);
	ADigVolume* Primary = Hit.Primary;
	if (!Primary)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2Dig] rejected: no SDF diggable surface before blocker."));
		return;
	}
	LastServerDigTime = Now;
	const int32 Area = StudyFoleyArea(PS);
	const float Radius = StudyMineLevel::DigRadiusCm(Primary->MineIndex, PS->MiningToolLevel, DigRadiusCm);
	if (Radius <= 0.f)
	{
		MulticastMiningSwing(Hit.Contact, Area, static_cast<uint8>(EStudyContact::Resist));
		return;
	}
	const FVector ServerImpact = Hit.Point;
	int32 CarvedVolumes = 0;
	float Ore = 0.f;
	const float TotalRemovedCm3 = CarveStudyDigHit(Hit, Radius, CarvedVolumes, Ore);
	MulticastMiningSwing(Hit.Contact, Area, static_cast<uint8>(DescribeCarve(Hit, TotalRemovedCm3, Ore)));
	if (Primary->bContinuousMine && TotalRemovedCm3 > 0.f)
	{
		ClientPlayMineDigFeedback();
	}

	UE_LOG(LogTemp, Log,
		TEXT("[M2Dig] ServerDig OK：%s slot=%d 命中=%s impact=%s removed=%.0fcm3 挖到%d块 掉落=%d"),
		*GetNameSafe(this), PS->GetSlotIndex(), *Primary->GetName(), *ServerImpact.ToCompactString(),
		TotalRemovedCm3, CarvedVolumes, TotalRemovedCm3 > 0.f ? 1 : 0);
}

void AstudyCharacter::ServerRequestPickup_Implementation(ADropItem* TargetDrop)
{
	UWorld* World = GetWorld();
	AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	if (!World || !GS || !PS)
	{
		return;
	}

	if (GS->GetPhase() != EGamePhase::InProgress || !PS->IsAlive() || !PS->IsInMine())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Dig] 拒绝拾取：%s slot=%d 不在矿洞"), *GetNameSafe(this), PS->GetSlotIndex());
		return;
	}

	if (!IsValid(TargetDrop) || TargetDrop->IsActorBeingDestroyed())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Dig] 拒绝拾取：%s 目标已不存在（可能被别人先捡走）"), *GetNameSafe(this));
		return;
	}

	const FVector ViewLocation = GetPawnViewLocation();
	FVector TargetPoint = TargetDrop->GetActorLocation();
	float Dist = FVector::Dist(ViewLocation, TargetPoint);
	if (const UPrimitiveComponent* Body = TargetDrop->GetDropPhysicsComponent())
	{
		FVector ClosestPoint;
		const float SurfaceDistance = Body->GetClosestPointOnCollision(ViewLocation, ClosestPoint);
		if (SurfaceDistance >= 0.f)
		{
			Dist = SurfaceDistance;
			TargetPoint = ClosestPoint;
		}
	}
	// The client must actually hit within 300 cm; allow a small server-side
	// view/replication discrepancy rather than the previous 120 cm allowance.
	if (Dist > GetInteractionReachCm() + 25.f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Dig] 拒绝拾取：%s 距目标 %.0fcm，太远"), *GetNameSafe(this), Dist);
		return;
	}

	// 视线校验：从眼睛到掉落物碰撞表面，途中不能被岩石/别的 Actor 挡住。
	FHitResult Occlusion;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(M2PickupTrace), false, this);
	Params.AddIgnoredActor(this);
	Params.AddIgnoredActor(TargetDrop);
	const bool bBlocked = World->LineTraceSingleByChannel(
		Occlusion, ViewLocation, TargetPoint, ECC_Visibility, Params);
	if (bBlocked)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Dig] 拒绝拾取：%s 与目标之间有遮挡（%s）"),
			*GetNameSafe(this), *GetNameSafe(Occlusion.GetActor()));
		return;
	}

	if (PS->CarriedWeightKg + TargetDrop->WeightKg > MaxCarryKg + 0.01f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Dig] 拒绝拾取：%s 背包已满（%.3f + %.3f > %.1f kg）"),
			*GetNameSafe(this), PS->CarriedWeightKg, TargetDrop->WeightKg, MaxCarryKg);
		return;
	}

	const float AddedWeight = TargetDrop->WeightKg;
	const float AddedGold = TargetDrop->GoldGrams;
	PS->CarriedWeightKg += AddedWeight;
	PS->CarriedGoldGrams += AddedGold;

	UE_LOG(LogTemp, Log, TEXT("[M2Dig] Pickup OK：%s slot=%d 捡起 %s +%.3fkg +%.4fg → 背负 %.3f/%.1fkg 黄金 %.4fg"),
		*GetNameSafe(this), PS->GetSlotIndex(), *GetNameSafe(TargetDrop),
		AddedWeight, AddedGold, PS->CarriedWeightKg, MaxCarryKg, PS->CarriedGoldGrams);
	TargetDrop->Destroy();
	TryAutoUnloadAfterPickup();
}

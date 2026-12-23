#include "MineElevator.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Kismet/GameplayStatics.h"
#include "UObject/ConstructorHelpers.h"
#include "studyCharacter.h"
#include "studyGameInstance.h"
#include "studyMultiplayerPlayerState.h"
#include "studyPlayerController.h"

namespace
{
	void ConfigureSolidBox(UBoxComponent* Box)
	{
		Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Box->SetCollisionObjectType(ECC_WorldStatic);
		Box->SetCollisionResponseToAllChannels(ECR_Block);
		// The elevator mesh is a pure visual; these boxes only keep the player/drops in the
		// cab. Visibility is reserved for the button focus volume so it cannot swallow
		// aiming, pickup or interaction rays.
		Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore);
		Box->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
		Box->SetGenerateOverlapEvents(false);
		Box->SetCanEverAffectNavigation(false);
	}
}

AMineElevator::AMineElevator()
{
	// Inherit the existing mine-guide conversation, but never show the placeholder NPC body.
	Kind = EMerchantKind::MineGuide;
	DisplayName = TEXT("矿井电梯");
	bHideBody = true;
	InteractRadiusCm = NpcInteractionReachCm;
	if (BodyMesh)
	{
		BodyMesh->SetVisibility(false, true);
		BodyMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		BodyMesh->SetGenerateOverlapEvents(false);
	}

	ElevatorMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ElevatorMesh"));
	ElevatorMesh->SetupAttachment(GetRootComponent());
	static ConstructorHelpers::FObjectFinder<UStaticMesh> ElevatorAsset(
		TEXT("/Game/Elevator/SM_MineElevator.SM_MineElevator"));
	if (ElevatorAsset.Succeeded())
	{
		ElevatorMesh->SetStaticMesh(ElevatorAsset.Object);
	}
	ElevatorMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ElevatorMesh->SetGenerateOverlapEvents(false);
	ElevatorMesh->SetCanEverAffectNavigation(false);
	ElevatorMesh->SetAffectDistanceFieldLighting(false);
	ElevatorMesh->SetAffectDynamicIndirectLighting(false);
	ElevatorMesh->SetVisibleInRayTracing(false);

	// Source mesh coordinates are in cm: the plate top is local Z=26 and the clear cab spans
	// about +/-100 cm. Simple collision is slightly wider to clear the 34 cm capsule.
	FloorCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("FloorCollision"));
	FloorCollision->SetupAttachment(GetRootComponent());
	FloorCollision->SetRelativeLocation(FVector(0.f, 0.f, 21.f));
	FloorCollision->SetBoxExtent(FVector(108.f, 108.f, 5.f));
	ConfigureSolidBox(FloorCollision);

	auto MakeWall = [this](const TCHAR* Name, const FVector& Location, const FVector& Extent)
	{
		UBoxComponent* Wall = CreateDefaultSubobject<UBoxComponent>(Name);
		Wall->SetupAttachment(GetRootComponent());
		Wall->SetRelativeLocation(Location);
		Wall->SetBoxExtent(Extent);
		ConfigureSolidBox(Wall);
		return Wall;
	};
	BackWallCollision = MakeWall(TEXT("BackWallCollision"), FVector(0.f, -112.f, 160.f), FVector(112.f, 4.f, 132.f));
	LeftWallCollision = MakeWall(TEXT("LeftWallCollision"), FVector(-112.f, 0.f, 160.f), FVector(4.f, 112.f, 132.f));
	RightWallCollision = MakeWall(TEXT("RightWallCollision"), FVector(112.f, 0.f, 160.f), FVector(4.f, 112.f, 132.f));

	// In the imported FBX the red/green button station sits at local (-91,-91,187) cm,
	// on the inside of the back-left corner. A dedicated query box is more reliable than
	// tracing 229k decorative triangles, and narrow enough to require aiming at the panel.
	ButtonFocusVolume = CreateDefaultSubobject<UBoxComponent>(TEXT("ButtonFocusVolume"));
	ButtonFocusVolume->SetupAttachment(GetRootComponent());
	ButtonFocusVolume->SetRelativeLocation(FVector(-91.f, -91.f, 187.f));
	ButtonFocusVolume->SetBoxExtent(FVector(16.f, 16.f, 24.f));
	ButtonFocusVolume->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	ButtonFocusVolume->SetCollisionObjectType(ECC_WorldDynamic);
	ButtonFocusVolume->SetCollisionResponseToAllChannels(ECR_Ignore);
	ButtonFocusVolume->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	ButtonFocusVolume->SetGenerateOverlapEvents(false);
	ButtonFocusVolume->SetCanEverAffectNavigation(false);

	StashVolume = CreateDefaultSubobject<UBoxComponent>(TEXT("StashVolume"));
	StashVolume->SetupAttachment(GetRootComponent());
	StashVolume->SetRelativeLocation(FVector(0.f, 0.f, 140.f));
	StashVolume->SetBoxExtent(FVector(100.f, 100.f, 112.f));
	StashVolume->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	StashVolume->SetCollisionObjectType(ECC_WorldDynamic);
	StashVolume->SetCollisionResponseToAllChannels(ECR_Ignore);
	StashVolume->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	StashVolume->SetGenerateOverlapEvents(true);
	StashVolume->SetCanEverAffectNavigation(false);
}

void AMineElevator::BeginPlay()
{
	Super::BeginPlay();
	if (StashVolume)
	{
		StashVolume->OnComponentBeginOverlap.AddDynamic(this, &AMineElevator::OnStashBeginOverlap);
	}
}

bool AMineElevator::IsCharacterInside(const AstudyCharacter* Character) const
{
	if (!Character)
	{
		return false;
	}
	// InverseTransformPosition also removes the actor scale, so these limits are the FBX's
	// original centimetre coordinates (interior x/y about +/-100, floor at Z=26).
	const FVector Local = GetActorTransform().InverseTransformPosition(Character->GetActorLocation());
	return FMath::Abs(Local.X) <= 102.f && FMath::Abs(Local.Y) <= 104.f
		&& Local.Z >= 20.f && Local.Z <= 260.f;
}

void AMineElevator::OnStashBeginOverlap(UPrimitiveComponent* /*OverlappedComp*/, AActor* OtherActor,
	UPrimitiveComponent* /*OtherComp*/, int32 /*OtherBodyIndex*/, bool /*bFromSweep*/, const FHitResult& /*SweepResult*/)
{
	AstudyCharacter* Character = Cast<AstudyCharacter>(OtherActor);
	if (!Character)
	{
		return;
	}

	// M2: the locally controlled client asks the server to move carried gold into its
	// personal mine stash. The existing server RPC remains the single authority.
	if (const AstudyMultiplayerPlayerState* M2PS = Character->GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		if (!Character->IsLocallyControlled())
		{
			return;
		}
		if (M2PS->CarriedWeightKg <= 0.01f && M2PS->CarriedGoldGrams <= 0.01f)
		{
			return;
		}
		if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Character->GetController()))
		{
			UE_LOG(LogTemp, Log, TEXT("[Elevator] 走入电梯触发自动暂存请求：%s"),
				*GetNameSafe(Character));
			StudyPC->RequestUnload();
		}
		return;
	}

	// Standalone: identical destination and carry clearing as the old AUnloadZone stash.
	if (Character->GetCarriedWeightKg() <= 0.f && Character->GetCarriedGoldGrams() <= 0.f)
	{
		return;
	}
	const float Delivered = Character->UnloadAll();
	if (Delivered <= 0.f)
	{
		return;
	}
	if (UstudyGameInstance* GI = Cast<UstudyGameInstance>(UGameplayStatics::GetGameInstance(this)))
	{
		GI->StashedGoldGrams += Delivered;
		UE_LOG(LogTemp, Log, TEXT("[Elevator] 自动暂存 +%.1f g，累计 %.1f g（回到营地后结算）"),
			Delivered, GI->StashedGoldGrams);
	}
}

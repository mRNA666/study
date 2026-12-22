// Fill out your copyright notice in the Description page of Project Settings.


#include "DropItem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Net/UnrealNetwork.h"

ADropItem::ADropItem()
{
	PrimaryActorTick.bCanEverTick = false;
	// M2：由服务器权威生成/物理模拟，复制到客户端；客户端只读状态和显示。
	bReplicates = true;
	SetReplicateMovement(true);

	MeshComp = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("MeshComp"));
	SetRootComponent(MeshComp);

	ApplyDropCollisionPolicy();

	MeshComp->SetSimulatePhysics(true);

	// 阻尼：让石头滚两下就停，不会一直转个不停
	MeshComp->SetLinearDamping(0.8f);
	MeshComp->SetAngularDamping(4.0f);
}

void ADropItem::ApplyDropCollisionPolicy()
{
	// Ignore players completely; keep terrain physics and visibility-trace pickup.
	MeshComp->bUseDefaultCollision = false;
	MeshComp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	MeshComp->SetCollisionObjectType(ECC_PhysicsBody);
	MeshComp->SetCollisionResponseToAllChannels(ECR_Block);
	MeshComp->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	MeshComp->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	MeshComp->SetGenerateOverlapEvents(false);
	MeshComp->CanCharacterStepUpOn = ECB_No;
}

void ADropItem::BeginPlay()
{
	Super::BeginPlay();
	// Blueprint defaults can override the native constructor on either peer.
	ApplyDropCollisionPolicy();
}

void ADropItem::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ADropItem, WeightKg);
	DOREPLIFETIME(ADropItem, GoldContent);
	DOREPLIFETIME(ADropItem, GoldGrams);
	DOREPLIFETIME(ADropItem, bIsRubble);
	DOREPLIFETIME(ADropItem, VisualMesh);
	DOREPLIFETIME(ADropItem, VisualMaterial);
	DOREPLIFETIME(ADropItem, VisualScale);
}

void ADropItem::PostNetInit()
{
	Super::PostNetInit();
	if (!HasAuthority())
	{
		ApplyDropVisual();
	}
}

void ADropItem::OnRep_DropVisual()
{
	if (!HasAuthority())
	{
		ApplyDropVisual();
	}
}

void ADropItem::ApplyDropVisual()
{
	MeshComp->bUseDefaultCollision = false;
	if (VisualMesh)
	{
		MeshComp->SetStaticMesh(VisualMesh);
	}
	if (VisualMaterial)
	{
		MeshComp->SetMaterial(0, VisualMaterial);
	}
	if (!VisualScale.IsNearlyZero())
	{
		MeshComp->SetWorldScale3D(VisualScale);
	}
	ApplyDropCollisionPolicy();
}

void ADropItem::InitDrop(float InWeightKg, float InGoldContent, float TargetSizeCm,
	UMaterialInterface* InMaterial, float InGoldGrams)
{
	WeightKg = InWeightKg;
	GoldContent = InGoldContent;
	GoldGrams = InGoldGrams;
	bIsRubble = (GoldContent < 0.05f);

	// 废石过一会儿自己消失，免得地上堆满垃圾；含金矿永久保留（要背回去换钱的）
	if (bIsRubble && RubbleLifeSpan > 0.f)
	{
		SetLifeSpan(RubbleLifeSpan);
	}

	// 随机挑一个碎石模型（目标端通过 VisualMesh/VisualMaterial/VisualScale 复制一致外观）
	if (RockMeshes.Num() > 0)
	{
		const int32 Index = FMath::RandRange(0, RockMeshes.Num() - 1);
		VisualMesh = RockMeshes[Index];
	}

	// 材质：由生成者（ADigVolume）按"这座矿洞是什么岩层"传进来。
	// 不把材质写死在 SM_Rock_A~D 上，是为了换岩层时只改一个引用，不用去改四个模型资产。
	if (InMaterial)
	{
		RockMaterial = InMaterial;
	}
	VisualMaterial = RockMaterial;

	// --- 尺寸归一化 ---
	// 源模型有多大是不确定的（Blender 里可能按米做的），所以按模型包围盒缩放到目标尺寸。
	// 这样"大块 12cm"就一定是 12cm，不会出现"比洞还大"。
	float NormalizeScale = 1.0f;
	const UStaticMesh* Mesh = VisualMesh.Get();
	if (!Mesh)
	{
		Mesh = MeshComp->GetStaticMesh();
	}
	if (Mesh)
	{
		const FBoxSphereBounds Bounds = Mesh->GetBounds();
		const float MeshRadius = FMath::Max3(Bounds.BoxExtent.X, Bounds.BoxExtent.Y, Bounds.BoxExtent.Z);
		if (MeshRadius > KINDA_SMALL_NUMBER)
		{
			// BoxExtent 是"半尺寸"，所以最长边 = 2 * MeshRadius
			NormalizeScale = (TargetSizeCm * 0.5f) / MeshRadius;
		}
	}

	// --- 物理质量 ---
	// 不设的话，UE 会按体积 × 默认密度算，一块 5cm 的石头只有几十克，一碰就飞。
	// 这里直接用设计重量当质量。
	MeshComp->SetMassOverrideInKg(NAME_None, FMath::Max(InWeightKg, 0.05f), true);

	// 随机旋转 + 随机非等比缩放（同一个模型也能看起来像不同的石头）
	const FRotator RandomRot(
		FMath::FRandRange(0.0f, 360.0f),
		FMath::FRandRange(0.0f, 360.0f),
		FMath::FRandRange(0.0f, 360.0f));

	const FVector RandomScale(
		NormalizeScale * FMath::FRandRange(0.90f, 1.10f),
		NormalizeScale * FMath::FRandRange(0.80f, 1.00f),
		NormalizeScale * FMath::FRandRange(0.70f, 1.00f));

	SetActorRotation(RandomRot);
	VisualScale = RandomScale;
	ApplyDropVisual();

	// 掉下来时轻轻弹一下（很快衰减，不会乱飞）
	const FVector Impulse(
		FMath::FRandRange(-20.0f, 20.0f),
		FMath::FRandRange(-20.0f, 20.0f),
		FMath::FRandRange(30.0f, 60.0f));
	MeshComp->AddImpulse(Impulse, NAME_None, /*bVelChange*/ true);
}

FString ADropItem::GoldGradeWord(float InGoldContent)
{
	if (InGoldContent < 0.001f)
	{
		return TEXT("矿渣");
	}
	if (InGoldContent < 0.03f)
	{
		return TEXT("含金：微");
	}
	if (InGoldContent < 0.08f)
	{
		return TEXT("含金：中");
	}
	return TEXT("含金：富");
}

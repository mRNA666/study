// Fill out your copyright notice in the Description page of Project Settings.


#include "DropItem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "StudyGoldMaterial.h"
#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "CompGeom/ConvexHull3.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "PhysicsEngine/BodySetup.h"
#include "UObject/ConstructorHelpers.h"
#include "Net/UnrealNetwork.h"
#include "TimerManager.h"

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

AStudyProceduralGoldDrop::AStudyProceduralGoldDrop()
{
	MeshComp->SetSimulatePhysics(false);
	MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	MeshComp->SetVisibility(false);
	GoldMeshComp = CreateDefaultSubobject<UDynamicMeshComponent>(TEXT("GoldDropMesh"));
	SetRootComponent(GoldMeshComp);
	MeshComp->SetupAttachment(GoldMeshComp);
	GoldMeshComp->SetTangentsType(EDynamicMeshComponentTangentsMode::AutoCalculated);
	GoldMeshComp->CollisionType = CTF_UseSimpleAsComplex;
	GoldMeshComp->bEnableComplexCollision = false;
	GoldMeshComp->bUseAsyncCooking = false;
	GoldMeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	GoldMeshComp->SetLinearDamping(.8f);
	GoldMeshComp->SetAngularDamping(4.f);
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> GoldBase(
		TEXT("/Game/LevelPrototyping/Materials/M_FlatCol.M_FlatCol"));
	GoldMaterialParent = GoldBase.Object;
}

UPrimitiveComponent* ADropItem::GetDropPhysicsComponent() const
{
	return Cast<UPrimitiveComponent>(GetRootComponent());
}

void ADropItem::ApplyDropCollisionPolicy()
{
	// Ignore players completely; keep terrain physics and visibility-trace pickup.
	MeshComp->bUseDefaultCollision = false;
	UPrimitiveComponent* Body = GetDropPhysicsComponent();
	if (!Body) { return; }
	if (GoldMeshComp && GoldVisual.VolumeCm3 <= 0.f)
	{
		Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		return;
	}
	Body->SetCollisionEnabled(bPendingPhysics ? ECollisionEnabled::QueryOnly : ECollisionEnabled::QueryAndPhysics);
	Body->SetCollisionObjectType(ECC_PhysicsBody);
	if (bPendingPhysics)
	{
		// A waiting drop can be picked up but must not block another drop's
		// clearance query (two pending drops could otherwise deadlock).
		Body->SetCollisionResponseToAllChannels(ECR_Ignore);
		Body->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		Body->SetGenerateOverlapEvents(false);
		Body->CanCharacterStepUpOn = ECB_No;
		return;
	}
	Body->SetCollisionResponseToAllChannels(ECR_Block);
	Body->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
	Body->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	Body->SetGenerateOverlapEvents(false);
	Body->CanCharacterStepUpOn = ECB_No;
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
	DOREPLIFETIME(ADropItem, bPendingPhysics);
	DOREPLIFETIME(ADropItem, GoldVisual);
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

void ADropItem::BuildProceduralGoldVisual()
{
	using namespace UE::Geometry;
	if (!GoldMeshComp || GoldVisual.VolumeCm3 <= 0.f ||
		(BuiltGoldVisual.Seed == GoldVisual.Seed && BuiltGoldVisual.VolumeCm3 == GoldVisual.VolumeCm3)) { return; }

	FRandomStream Random(GoldVisual.Seed);
	TArray<FVector> Points;
	// Broad, irregular facets instead of spiked crystals. Flat top and
	// bottom rings make the silhouette look like a small broken gold nugget.
	const double StretchX = Random.FRandRange(.85f, 1.15f);
	const double StretchY = Random.FRandRange(.85f, 1.15f);
	const double StretchZ = Random.FRandRange(.75f, 1.10f);
	for (int32 Ring = 0; Ring < 3; ++Ring)
	{
		const int32 Count = Ring == 1 ? 6 : 5;
		const double AngleOffset = Random.FRandRange(0.f, 2.f * PI);
		const double Z = (Ring - 1) * .67 * StretchZ;
		for (int32 I = 0; I < Count; ++I)
		{
			const double Angle = AngleOffset + I * 2.0 * PI / Count + Random.FRandRange(-.10f, .10f);
			const double R = (Ring == 1 ? 1.0 : .69) * Random.FRandRange(.88f, 1.12f);
			Points.Emplace(FMath::Cos(Angle) * R * StretchX, FMath::Sin(Angle) * R * StretchY,
				Z + (Ring == 1 ? Random.FRandRange(-.13f, .13f) : 0.f));
		}
	}
	TConvexHull3<double> Hull;
	if (!Hull.Solve(Points.Num(), [&](int32 I) { return Points[I]; }) || !Hull.IsSolutionAvailable()) { return; }
	// Use an interior origin for a stable signed tetrahedral volume sum.
	FVector Center = FVector::ZeroVector;
	for (const FVector& P : Points) { Center += P; }
	Center /= Points.Num();
	for (FVector& P : Points) { P -= Center; }
	TArray<FIndex3i> Faces = Hull.GetTriangles();
	double Volume = 0.0;
	for (FIndex3i& Tri : Faces)
	{
		const FVector& A = Points[Tri.A]; const FVector& B = Points[Tri.B]; const FVector& C = Points[Tri.C];
		// UE's left-handed normal convention uses (C-A) cross (B-A).
		if (FVector::DotProduct(FVector::CrossProduct(C - A, B - A), (A + B + C)) < 0.0)
		{
			Swap(Tri.B, Tri.C);
		}
		Volume += FVector::DotProduct(Points[Tri.A], FVector::CrossProduct(Points[Tri.B], Points[Tri.C])) / 6.0;
	}
	Volume = FMath::Abs(Volume);
	if (Volume <= UE_SMALL_NUMBER) { return; }
	const double Scale = FMath::Pow(double(GoldVisual.VolumeCm3) / Volume, 1.0 / 3.0);
	FDynamicMesh3 Mesh;
	for (FVector& P : Points) { P *= Scale; Mesh.AppendVertex(P); }
	for (const FIndex3i& Tri : Faces) { Mesh.AppendTriangle(Tri.A, Tri.B, Tri.C); }
	Mesh.EnableAttributes();
	Mesh.Attributes()->EnableMaterialID();
	auto* Normals = Mesh.Attributes()->PrimaryNormals();
	auto* UV = Mesh.Attributes()->PrimaryUV();
	for (int32 Tid : Mesh.TriangleIndicesItr())
	{
		const FVector3f N(Mesh.GetTriNormal(Tid));
		const FIndex3i Tri = Mesh.GetTriangle(Tid);
		FIndex3i NE, UE;
		for (int32 K = 0; K < 3; ++K)
		{
			NE[K] = Normals->AppendElement(N);
			const FVector P = Mesh.GetVertex(Tri[K]) / FMath::Max(1.0, Scale);
			UE[K] = UV->AppendElement(FVector2f(P.X + P.Z, P.Y + P.Z));
		}
		Normals->SetTriangle(Tid, NE);
		UV->SetTriangle(Tid, UE);
		Mesh.Attributes()->GetMaterialID()->SetValue(Tid, 0);
	}
	// One matching convex hull for rigid body and pickup trace, not a
	// per-triangle physics cook or a differently sized invisible rock.
	FKAggregateGeom Collision;
	FKConvexElem Convex;
	Convex.VertexData = MoveTemp(Points);
	Convex.UpdateElemBox();
	Collision.ConvexElems.Add(MoveTemp(Convex));
	GoldMeshComp->SetDeferredCollisionUpdatesEnabled(true, false);
	GoldMeshComp->SetMesh(MoveTemp(Mesh));
	GoldMeshComp->SetSimpleCollisionShapes(Collision, false);
	GoldMeshComp->SetDeferredCollisionUpdatesEnabled(false, false);
	GoldMeshComp->UpdateCollision(false);
	GoldMeshComp->UpdateBounds();

	GoldMeshComp->SetMaterial(0, StudyGold::GetMaterial(GoldMaterialParent));
	BuiltGoldVisual = GoldVisual;
}

void ADropItem::ApplyDropVisual()
{
	if (GoldMeshComp)
	{
		if (GoldVisual.VolumeCm3 <= 0.f) { return; }
		BuildProceduralGoldVisual();
		ApplyDropCollisionPolicy();
		GoldMeshComp->SetMassOverrideInKg(NAME_None, FMath::Max(WeightKg, .001f), true);
		GoldMeshComp->SetSimulatePhysics(!bPendingPhysics);
		return;
	}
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
	MeshComp->SetSimulatePhysics(!bPendingPhysics);
}

void ADropItem::InitDrop(float InWeightKg, float InGoldContent, float TargetSizeCm,
	UMaterialInterface* InMaterial, float InGoldGrams, bool bDeferLaunch, float InOreVolumeCm3)
{
	if (bDeferLaunch)
	{
		bPendingPhysics = true;
		// A pending item must not be sent to peers before its final safe placement.
		SetReplicates(false);
		GetDropPhysicsComponent()->SetSimulatePhysics(false);
		SetActorEnableCollision(false);
		SetActorHiddenInGame(true);
	}
	WeightKg = InWeightKg;
	if (GoldMeshComp && InOreVolumeCm3 > 0.f)
	{
		// Numerical value and physical weight use the whole excavated gold-ore volume.
		// Only the silhouette volume is clamped; clamping it must not create/destroy value.
		WeightKg = StudyGoldDropRules::WeightKgFromOreVolume(InOreVolumeCm3);
		GoldVisual.Seed = FMath::RandRange(1, MAX_int32 - 1);
		GoldVisual.VolumeCm3 = StudyGoldDropRules::VisualVolumeCm3FromOreVolume(InOreVolumeCm3);
		GoldGrams = StudyGoldDropRules::GoldGramsFromOreVolume(InOreVolumeCm3);
		GoldContent = 0.f;
		bIsRubble = false;
		VisualScale = FVector::OneVector;
		SetActorRotation(FRotator(FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f), FMath::FRandRange(0.f, 360.f)));
		ApplyDropVisual();
		GoldMeshComp->UpdateBounds();
		if (!bDeferLaunch) { ActivateDropPhysics(FVector::UpVector); }
		return;
	}

	GoldContent = InGoldContent;
	GoldGrams = InGoldGrams;
	bIsRubble = (GoldGrams <= 0.f && GoldContent < 0.05f);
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
	MeshComp->UpdateBounds();
	if (bDeferLaunch) { return; }
	ActivateDropPhysics(FVector::UpVector);
}

	// 掉下来时轻轻弹一下（很快衰减，不会乱飞）
void ADropItem::ActivateDropPhysics(const FVector& AirDirection)
{
	if (!HasAuthority()) { return; }
	bPendingPhysics = false;
	SetActorHiddenInGame(false);
	SetActorEnableCollision(true);
	ApplyDropCollisionPolicy();
	UPrimitiveComponent* Body = GetDropPhysicsComponent();
	if (!Body) { return; }
	Body->SetSimulatePhysics(true);
	Body->SetEnableGravity(true);
	Body->SetUseCCD(true);
	Body->SetMassOverrideInKg(NAME_None, FMath::Max(WeightKg, .001f), true);
	Body->SetPhysicsLinearVelocity(FVector::ZeroVector);
	Body->SetPhysicsAngularVelocityInDegrees(FVector::ZeroVector);
	const FVector Impulse = AirDirection.GetSafeNormal() * 35.0 + FVector(0,0,12.0);
	Body->AddImpulse(Impulse, NAME_None, /*bVelChange*/ true);
	Body->WakeAllRigidBodies();
	SetReplicates(true);
	ForceNetUpdate();
}

void ADropItem::ShowPendingDrop()
{
	if (!HasAuthority()) { return; }
	// The item remains visible and pickable at its final drop position.
	// Only physics is held while the local collision body catches up.
	bPendingPhysics = true;
	if (UPrimitiveComponent* Body = GetDropPhysicsComponent()) { Body->SetSimulatePhysics(false); }
	SetActorHiddenInGame(false);
	SetActorEnableCollision(true);
	ApplyDropCollisionPolicy();
	SetReplicates(true);
	ForceNetUpdate();
}

void ADropItem::RetryPlacementUntilReady(TFunction<bool()> TryPlace)
{
	GetWorldTimerManager().SetTimer(PlacementRetryHandle, FTimerDelegate::CreateWeakLambda(this,
		[this, TryPlace = MoveTemp(TryPlace)]() mutable
		{
			if (TryPlace()) { GetWorldTimerManager().ClearTimer(PlacementRetryHandle); }
		}), .15f, true);
}

void ADropItem::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	GetWorldTimerManager().ClearTimer(PlacementRetryHandle);
	Super::EndPlay(EndPlayReason);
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

FString ADropItem::GetPickupDescription() const
{
	return GoldMeshComp ? TEXT("黄金") : GoldGradeWord(GoldContent);
}

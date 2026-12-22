// Fill out your copyright notice in the Description page of Project Settings.

#include "DigVolume.h"
#include "StudyDigMeshComponent.h"
#include "Async/Async.h"
#include "UDynamicMesh.h"
#include "Intersection/IntrRay3Triangle3.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/StaticMesh.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "DynamicMesh/MeshNormals.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "Generators/MarchingCubes.h"
#include "Selections/MeshConnectedComponents.h"
#include "HAL/PlatformTime.h"
#include "TimerManager.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"
#include "DropItem.h"
#include "StudySounds.h"
#include "Kismet/GameplayStatics.h"
#include "Net/UnrealNetwork.h"
#include "studyGameState.h"

DEFINE_LOG_CATEGORY(LogDig);

namespace
{
	// 用显式 double 常量：引擎的 PI 宏已废弃，UE_PI 是 float（会掉精度）
	constexpr double kPi = 3.14159265358979323846;

	/** 半径 R 的球体积（cm³） */
	double SphereVolumeCm3(double R)
	{
		return (4.0 / 3.0) * kPi * R * R * R;
	}

	// Shared worker limit for every world in this process (including multi-PIE).
	// Counter is acquired/released exclusively on the game thread.
	int32 GActiveDigMeshJobs = 0;
	constexpr int32 GMaxDigMeshJobs = 2;

}

struct FDigFieldView
{
	double SizeCm, SampleStepCm, NoiseAmplitudeCm, NoiseScale;
	int32 NoiseOctaves;
	bool bDirectionalNoise;
	FVector NoiseDirection;
	FTransform CachedToWorld;
	FVector GeneratorOrigin;
	TConstArrayView<FDigHole> DigHoles;
	double EvalFBM(const FVector3d& P, double Scale) const;
	double EvalSDF(const FVector3d& P) const;
};

static FDigFieldView MakeFieldView(const ADigVolume& V)
{
	return { V.SizeCm, V.SampleStepCm, V.NoiseAmplitudeCm, V.NoiseScale, V.NoiseOctaves,
		V.bDirectionalNoise, V.NoiseDirection, V.GetActorTransform(), V.GeneratorOrigin, V.DigHoles };
}

double FDigFieldView::EvalFBM(const FVector3d& P, double Scale) const
{
	double Sum = 0.0, OctaveAmp = 1.0, Freq = 1.0;
	const int32 Octaves = FMath::Clamp(NoiseOctaves, 1, 4);
	for (int32 i = 0; i < Octaves; ++i)
	{
		Sum += OctaveAmp * FMath::PerlinNoise3D(FVector(P.X * Scale * Freq,
			P.Y * Scale * Freq,
			P.Z * Scale * Freq));
		OctaveAmp *= 0.5;
		Freq *= 2.0;
	}
	return Sum;
}

double FDigFieldView::EvalSDF(const FVector3d& P) const
{
	const double H = SizeCm * 0.5;
	const FVector3d Q(FMath::Abs(P.X) - H,FMath::Abs(P.Y) - H,FMath::Abs(P.Z) - H);
	const FVector3d Outside(FMath::Max(Q.X, 0.0),FMath::Max(Q.Y, 0.0),FMath::Max(Q.Z, 0.0));
	const double Inside = FMath::Min(FMath::Max(Q.X, FMath::Max(Q.Y, Q.Z)), 0.0);
	const double BoxDist = Outside.Length() + Inside;

	// ---------------- 早退：离盒面远到"噪声掀不动"的点，直接返回 ----------------
	//
	// 噪声最多只能把表面从盒面推开 NoiseAmplitudeCm × 1.8 那么远，
	// 所以 BoxDist 超出这个范围的点，加不加噪声都还是同一个符号：
	//   · 远在盒子外面 → 一定是空气（洞只会把它推得更靠外）
	//   · 深在盒子里面 → 一定是实心（除非那里被挖了个洞）
	// MC 只会在"正负混着的格子"上生成面，所以这些点算不算噪声，结果网格一模一样。
	//
	// 一个 2 米块里约 2/3 的采样点属于这两种情况 —— 这是最省的一刀。
	const double MaxNoise = NoiseAmplitudeCm * 1.8;		// FBM 幅度上限（保守取值）
	const double SafeBand = MaxNoise + SampleStepCm;	// 再留一格，保证插值不会用到早退点

	if (BoxDist > SafeBand)
	{
		return BoxDist;
	}

	if (BoxDist < -SafeBand)
	{
		// 深处：先排查是不是被挖空了（洞的检查只算距离平方，比噪声便宜得多）
		bool bInsideHole = false;
		for (const FDigHole& Hole : DigHoles)
		{
			if ((P - Hole.Center).SizeSquared() < Hole.RadiusCm * Hole.RadiusCm)
			{
				bInsideHole = true;
				break;
			}
		}

		if (!bInsideHole)
		{
			return BoxDist;
		}
	}

	// 噪声用【世界坐标】：相邻块在同一个世界点上会算出同一个值，
	// 暴露面的起伏才能跨块连续（用局部坐标的话每块从自己原点起算，地面会出现锯齿）。
	// 变换用缓存好的那份 —— 这个函数一次重建要跑两万多次，别每次都去问 Actor 要变换。
	// 减去生成器世界原点：噪声使用“矿洞本地坐标”，同一份模板放到 Camp 任意位置
	// 都得到和烘焙时完全一致的表面；相邻矿块仍共享同一坐标系，不会出现接缝。
	const FVector3d WorldP = CachedToWorld.TransformPosition(P) - GeneratorOrigin;

	// 方向遮罩：只有朝向 NoiseDirection 的那一面才有起伏。
	// 其余五面保持纯粹的 BoxDist —— 在盒面上恰好等于 0，相邻块才能严丝合缝贴住。
	double NoiseValue = EvalFBM(WorldP, NoiseScale);
	if (bDirectionalNoise)
	{
		const FVector3d Dir = NoiseDirection.GetSafeNormal();
		const double T = (H > 0.0) ? (P.Dot(Dir) / H) : 0.0;

		// 关键：只保留"往空腔里凸"的成分（取负的绝对值）。
		// 表面永远是 盒面 + 0~N cm，不会凹到盒面以下 ——
		// 否则地板的起伏凹下去时，会和上方墙块平底之间露出一条缝。
		NoiseValue = -FMath::Abs(NoiseValue)
			* FMath::SmoothStep(0.35, 1.0, T);
	}

	const double StoneDist = BoxDist + NoiseValue * NoiseAmplitudeCm;
	double Result = StoneDist;

	for (const FDigHole& Hole : DigHoles)
	{
		// 只有 |P-C| < R - Result 时，这个洞才可能把 Result 往上推。
		// 用平方比较避免开根号；Result 单调变大，所以这个上界会越用越紧。
		const double Limit = Hole.RadiusCm - Result;
		if (Limit <= 0.0)
		{
			continue;
		}

		const FVector3d D = P - Hole.Center;
		const double DistSq = D.SizeSquared();
		if (DistSq >= Limit * Limit)
		{
			continue;
		}

		const double SphereDist = FMath::Sqrt(DistSq) - Hole.RadiusCm;
		Result = FMath::Max(Result, -SphereDist);
	}

	return Result;
}

struct FStudyDigMeshResult
{
	UE::Geometry::FDynamicMesh3 Mesh;
	FBox Bounds = FBox(ForceInit);
	FVector KeptCenter = FVector::ZeroVector;
	bool bHasKeptCenter = false;
	bool bPruned = false;
	double ComputeMs = 0.0;
};

static FStudyDigMeshResult BuildDigMesh(const FDigFieldView& Field, float DepletedSizeCm,
	FVector LastKeptCenter, bool bHasLastKeptCenter, bool bParallel)
{
	using namespace UE::Geometry;
	const double Started = FPlatformTime::Seconds();
	FStudyDigMeshResult Result;
	const double SizeCm = Field.SizeCm, SampleStepCm = Field.SampleStepCm, NoiseAmplitudeCm = Field.NoiseAmplitudeCm;
	const double H = SizeCm * 0.5;
	const double Amp = NoiseAmplitudeCm;

	// Each worker owns its generator, preventing races with other jobs or actors.
	FMarchingCubes MC;
	MC.Reset();

	MC.Implicit = [&Field](const FVector3d& P) -> double { return -Field.EvalSDF(P); };
	MC.IsoValue = 0.0;
	const double Pad = Amp * 2.0 + SampleStepCm * 2.0;
	MC.Bounds = FAxisAlignedBox3d(FVector3d(-H - Pad, -H - Pad, -H - Pad),
		FVector3d(H + Pad, H + Pad, H + Pad));
	MC.CubeSize = SampleStepCm;
	MC.bParallelCompute = bParallel;
	MC.bEnableValueCaching = false;

	MC.Generate();

	FDynamicMesh3& Mesh = Result.Mesh;
	if (!Mesh.Copy(&MC) || Mesh.TriangleCount() == 0) {
		// MC 一个三角形都没生成 —— 整个采样区域里没有"实体"了，说明石头被挖光。
		//
		// ⚠️ 这里绝对不能只 return：一旦 return，网格组件会保留上一次的网格，
		//    表现就是"挖到最后还剩一小块，而且它在别的地方"。必须显式清空。
		Mesh.Clear();
		return Result;
	}

	// ---- 选"主体"，删掉被挖断后浮在空中的碎块 ----
	//
	// 为什么不能简单选"三角形最多的那块"：
	//   挖的过程中两块的大小会交替，主体一跳，上一帧被删掉的碎块就会在下一帧
	//   "凭空出现"——因为每帧都是从 MC 重新生成全量网格，删除本身不是持久的。
	// 所以改成"离上一帧主体中心最近的那块"，让选择在时间上连续。
	int32 RemovedChunks = 0;
	{
		FMeshConnectedComponents Comp(&Mesh);
		Comp.FindConnectedTriangles();

		const int32 NumComp = Comp.Num();
		if (NumComp > 0)
		{
			// 先给每块算一个包围盒（顺便得到它的中心）
			TArray<FBox> Boxes;
			Boxes.SetNum(NumComp);
			for (int32 ci = 0; ci < NumComp; ++ci)
			{
				FBox B(ForceInit);
				for (int32 tid : Comp.GetComponent(ci).Indices)
				{
					const FIndex3i Tri = Mesh.GetTriangle(tid);
					B += Mesh.GetVertex(Tri.A);
					B += Mesh.GetVertex(Tri.B);
					B += Mesh.GetVertex(Tri.C);
				}
				Boxes[ci] = B;
			}

			// 选主体：有历史 → 追最近的一块；没有 → 取三角形最多的
			int32 KeepIndex = 0;
			if (bHasLastKeptCenter)
			{
				double BestDistSq = TNumericLimits<double>::Max();
				for (int32 ci = 0; ci < NumComp; ++ci)
				{
					if (!Boxes[ci].IsValid)
					{
						continue;
					}
					const double D = FVector::DistSquared(Boxes[ci].GetCenter(), LastKeptCenter);
					if (D < BestDistSq)
					{
						BestDistSq = D;
						KeepIndex = ci;
					}
				}
			}
			else
			{
				KeepIndex = Comp.GetLargestIndexByCount();
			}

			const FBox& KeepBox = Boxes[KeepIndex];
			Result.Bounds = KeepBox;
			bHasLastKeptCenter = (KeepBox.IsValid != 0);
			if (KeepBox.IsValid)
			{
				LastKeptCenter = KeepBox.GetCenter();
			}

			// 只剩一个打不着的小碎渣 → 当作挖空
			// （噪声会让表面起起伏伏，挖到最后经常在角落里剩一小块孤立实体）
			const double KeepMaxDim = KeepBox.IsValid ? KeepBox.GetSize().GetMax() : 0.0;
			if (DepletedSizeCm > 0.f && KeepMaxDim <= static_cast<double>(DepletedSizeCm))
			{
				Mesh.Clear();
				return Result;
			}

			if (NumComp > 1)
			{
				// 先把要删的三角形 ID 全部收集起来，再统一删。
				// （RemoveTriangle 只删单个，没有批量接口；删之前收集，避免边删边遍历）
				TArray<int32> ToRemove;
				for (int32 ci = 0; ci < NumComp; ++ci)
				{
					if (ci == KeepIndex)
					{
						continue;
					}
					RemovedChunks++;
					ToRemove.Append(Comp.GetComponent(ci).Indices);
				}

				for (int32 tid : ToRemove)
				{
					Mesh.RemoveTriangle(tid, /*bRemoveIsolatedVertices*/ false, /*bPreserveManifold*/ false);
				}

				// 清掉删三角形后留下的孤立顶点
				Mesh.CompactInPlace();
			}
		}
	}



	FMeshNormals::QuickComputeVertexNormals(Mesh);
	// Populate the actual attribute overlays consumed by both the dynamic renderer and the static baker.
	// Project each triangle along its dominant normal axis; an XY-only projection collapses vertical faces.
	Mesh.EnableAttributes();
	FMeshNormals::InitializeOverlayToPerVertexNormals(Mesh.Attributes()->PrimaryNormals(), true);
	FDynamicMeshUVOverlay* UV = Mesh.Attributes()->PrimaryUV();
	UV->ClearElements();
	TArray<FIndex3i> Projected;
	Projected.Init(FIndex3i(-1, -1, -1), Mesh.MaxVertexID());
	const FVector3d Offset = Field.CachedToWorld.GetLocation() - Field.GeneratorOrigin;
	for (int32 Tid : Mesh.TriangleIndicesItr())
	{
		const FIndex3i Tri = Mesh.GetTriangle(Tid);
		const FVector3d N = Mesh.GetTriNormal(Tid);
		const FVector3d AbsN(FMath::Abs(N.X), FMath::Abs(N.Y), FMath::Abs(N.Z));
		const int32 Axis = AbsN.X >= AbsN.Y && AbsN.X >= AbsN.Z ? 0 : (AbsN.Y >= AbsN.Z ? 1 : 2);
		FIndex3i E;
		for (int32 Corner = 0; Corner < 3; ++Corner)
		{
			const int32 Vid = Tri[Corner];
			int32& Id = Projected[Vid][Axis];
			if (Id == -1)
			{
				const FVector3d P = (Mesh.GetVertex(Vid) + Offset) / 100.0;
				const FVector2f Coord = Axis == 0 ? FVector2f(P.Y, P.Z) :
					(Axis == 1 ? FVector2f(P.X, P.Z) : FVector2f(P.X, P.Y));
				Id = UV->AppendElement(Coord);
			}
			E[Corner] = Id;
		}
		UV->SetTriangle(Tid, E);
	}

	Result.KeptCenter = LastKeptCenter;
	Result.bHasKeptCenter = bHasLastKeptCenter;
	Result.bPruned = RemovedChunks > 0;
	Result.ComputeMs = (FPlatformTime::Seconds() - Started) * 1000.0;
	return Result;
}

ADigVolume::ADigVolume()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	// M2：矿块只在服务器生成，洞的数组和几何参数复制给客户端，客户端本地重建显示网格。
	bReplicates = true;
	// 初始模板复制之后矿块几乎不变；只有 CarveAt 才 ForceNetUpdate。
	// 默认 100Hz 对全部矿块每帧做属性比较，是四人在线时服务器的额外负载。
	SetNetUpdateFrequency(2.f);
	SetMinNetUpdateFrequency(0.5f);
	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SetRootComponent(SceneRoot);
	// CharacterMovement may send this component as its movement base. It must
	// exist under the same network-addressable name on every peer, even before digging.
	UStudyDigMeshComponent* DigMesh = CreateDefaultSubobject<UStudyDigMeshComponent>(TEXT("MeshComp"));
	MeshComp = DigMesh;
	DigMesh->SetNetAddressable();
	DigMesh->bAutoRegister = false;
	DigMesh->SetupAttachment(SceneRoot);
	DigMesh->SetTangentsType(EDynamicMeshComponentTangentsMode::AutoCalculated);
	DigMesh->SetVisibility(false);
	DigMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	BakedMeshComp = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("BakedMeshComp"));
	BakedMeshComp->SetupAttachment(SceneRoot);
	BakedMeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	BakedMeshComp->SetVisibility(false);

	// 默认掉落物指向蓝图子类 BP_DropItem（它是 ADropItem 的子类，模型和外观都在蓝图里配）。
	// 用 FClassFinder 而不是 StaticClass()：外观是内容，不该写死在 C++ 里。
	// static 保证整个进程只查一次。
	static ConstructorHelpers::FClassFinder<ADropItem> DropItemBP(TEXT("/Game/Drop/BP_DropItem"));
	if (DropItemBP.Succeeded())
	{
		DropItemClass = DropItemBP.Class;
	}
}

void ADigVolume::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ADigVolume, RockMaterial);
	DOREPLIFETIME(ADigVolume, SizeCm);
	DOREPLIFETIME(ADigVolume, SampleStepCm);
	DOREPLIFETIME(ADigVolume, NoiseAmplitudeCm);
	DOREPLIFETIME(ADigVolume, NoiseScale);
	DOREPLIFETIME(ADigVolume, NoiseOctaves);
	DOREPLIFETIME(ADigVolume, bDirectionalNoise);
	DOREPLIFETIME(ADigVolume, NoiseDirection);
	DOREPLIFETIME(ADigVolume, DepletedSizeCm);
	DOREPLIFETIME(ADigVolume, DigHoles);
	DOREPLIFETIME(ADigVolume, ServerPruneState);
	DOREPLIFETIME(ADigVolume, BaselineMesh);
	DOREPLIFETIME(ADigVolume, GeneratorOrigin);
	DOREPLIFETIME(ADigVolume, MineRevision);
}

void ADigVolume::PostNetInit()
{
	Super::PostNetInit();

	if (!HasAuthority())
	{
		if (BaselineMesh)
		{
			// 先显示预烘焙的静态矿块；只有已经带洞的块才需要动态重建。
			ApplyBakedBaseline();
			if (DigHoles.Num() > 0)
			{
				QueueClientMeshRebuild();
			}
		}
		else
		{
			// 没有模板资产的旧路径：按当前逻辑排队重建。
			QueueClientMeshRebuild();
		}
		OnRep_ServerPruneState();
	}
}

void ADigVolume::OnRep_DigHoles()
{
	if (HasAuthority())
	{
		return;
	}

	bDepleted = false;
	if (BaselineMesh && DigHoles.Num() == 0)
	{
		ApplyBakedBaseline();
	}
	else
	{
		QueueClientMeshRebuild();
		OnRep_ServerPruneState();
	}
}

void ADigVolume::PublishPruneState(bool bEmpty)
{
	if (!HasAuthority() || MineRevision <= 0 || DigHoles.IsEmpty()) { return; }
	ServerPruneState.HoleCount = DigHoles.Num();
	ServerPruneState.Center = LastKeptCenter;
	ServerPruneState.bDepleted = bEmpty;
	ForceNetUpdate();
}

void ADigVolume::OnRep_ServerPruneState()
{
	if (HasAuthority() || ServerPruneState.HoleCount < 0 || ServerPruneState.HoleCount > DigHoles.Num()) { return; }
	if (ServerPruneState.bDepleted)
	{
		// An authoritative empty block cannot be resurrected by an older queued worker.
		++MeshRequestedVersion;
		MeshAppliedVersion = MeshRequestedVersion;
		bPendingClientMeshRebuild = false;
		SetActorTickEnabled(false);
		EnsureDynamicMeshComponent();
		MarkDepleted();
		bClientMeshBuilt = bClientPhysicsReady = true;
		LastConsumedPruneCount = ServerPruneState.HoleCount;
		return;
	}
	if (ServerPruneState.HoleCount <= LastConsumedPruneCount) { return; }
	LastConsumedPruneCount = ServerPruneState.HoleCount;
	const bool bDifferent = !bHasLastKeptCenter || !LastKeptCenter.Equals(ServerPruneState.Center, 1.0) || bDepleted;
	bHasLastKeptCenter = true;
	LastKeptCenter = ServerPruneState.Center;
	if (bDifferent)
	{
		bDepleted = false;
		RequestMeshRebuild();
	}
}

void ADigVolume::QueueClientMeshRebuild()
{
	if (!HasAuthority()) { RequestMeshRebuild(); }
}

void ADigVolume::ApplyBakedBaseline()
{
	if (!BaselineMesh || !BakedMeshComp)
	{
		return;
	}

	++MeshRequestedVersion;
	MeshAppliedVersion = MeshRequestedVersion;
	KeptBounds = FBox(ForceInit);
	bPrunedFragments = false;
	LastConsumedPruneCount = -1;
	bUsingBakedBaseline = true;
	bPendingClientMeshRebuild = false;
	bClientMeshBuilt = true;
	bClientPhysicsReady = true;
	bDepleted = false;

	// 动态网格是基础阶段的空壳；未挖过的块完全由静态资产负责渲染与碰撞。
	if (MeshComp)
	{
		// A movement-base reference can arrive before the local mesh worker completes.
		// Keep the empty component's transform valid without registering its render/body state.
		MeshComp->UpdateComponentToWorld();
		MeshComp->SetVisibility(false);
		MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(PhysicsTimerHandle);
	}

	// 这些是临时可挖的 223 块边界网格；不让 Lumen 为每一块在首次加载时同步烘网格卡/距离场。
	// 必须在 SetStaticMesh 之前关，避免登记渲染状态时已经开始构建派生数据。
	BakedMeshComp->SetAffectDistanceFieldLighting(false);
	BakedMeshComp->SetAffectDynamicIndirectLighting(false);
	BakedMeshComp->SetVisibleInRayTracing(false);
	BakedMeshComp->SetStaticMesh(BaselineMesh);
	BakedMeshComp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	BakedMeshComp->SetCollisionObjectType(ECC_WorldStatic);
	BakedMeshComp->SetCollisionResponseToAllChannels(ECR_Block);
	BakedMeshComp->SetGenerateOverlapEvents(false);
	BakedMeshComp->SetCanEverAffectNavigation(false);
	if (RockMaterial)
	{
		BakedMeshComp->SetMaterial(0, RockMaterial);
	}
	BakedMeshComp->SetVisibility(true);
	BakedMeshComp->MarkRenderStateDirty();
}

void ADigVolume::UseDynamicMeshForDig()
{
	if (!bUsingBakedBaseline)
	{
		return;
	}

	bUsingBakedBaseline = false;
	bClientMeshBuilt = false;
	bClientPhysicsReady = false;
	if (BakedMeshComp)
	{
		BakedMeshComp->SetVisibility(false);
	}
	EnsureDynamicMeshComponent();
	MeshComp->SetVisibility(true);
}

void ADigVolume::EnsureDynamicMeshComponent()
{
	if (MeshComp->IsRegistered())
	{
		return;
	}

	UStudyDigMeshComponent* DigMesh = CastChecked<UStudyDigMeshComponent>(MeshComp);
	DigMesh->OnCookFinished.BindUObject(this, &ADigVolume::OnCollisionCookFinished);
	// 刚创建时是空壳静态外观，等下面 RebuildMesh 填入被挖后的网格。
	MeshComp->SetVisibility(false);
	MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	MeshComp->RegisterComponent();
}

void ADigVolume::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bPendingClientMeshRebuild || bMeshJobRunning || bEndingPlay) { return; }
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	if (MineRevision > 0 && (!GS || MineRevision != GS->M2MineRevision)) { return; }
	if (GActiveDigMeshJobs < GMaxDigMeshJobs) { StartMeshJob(); }
}

void ADigVolume::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	bEndingPlay = true;
	++MeshRequestedVersion;
	if (UWorld* World = GetWorld()) { World->GetTimerManager().ClearTimer(PhysicsTimerHandle); }
	if (UStudyDigMeshComponent* DigMesh = Cast<UStudyDigMeshComponent>(MeshComp))
	{
		DigMesh->OnCookFinished.Unbind();
	}
	Super::EndPlay(EndPlayReason);
}

void ADigVolume::OnConstruction(const FTransform& Transform)
{
	// 远端客户端的网络 Actor 刚生成时也会走 OnConstruction，但此时还是 CDO 默认参数
	// （Size=100/Step=4），之后又会被复制的 210/10 参数重建一次 —— 前一次纯属白做。
	// 客户端交给 PostNetInit/OnRep + Tick 节流队列，只按最终复制参数重建一次。
	if (const UWorld* World = GetWorld())
	{
		if (World->IsGameWorld() && World->GetNetMode() == NM_Client)
		{
			return;
		}
	}

	// 有预烘焙矿块时，初始矿洞只是挂上静态资产：不跑 SDF / Marching Cubes / 碰撞烘焙。
	// 等这一块第一次被真正挖到（CarveAt→RebuildMesh），才切换到动态网格。
	if (BaselineMesh)
	{
		CachedToWorld = Transform;
		Super::OnConstruction(Transform);
		bHasLastKeptCenter = false;
		ApplyBakedBaseline();
		return;
	}

	// 调试打印会用 EvalSDF，所以这里先垫一份变换（RebuildMesh 里还会再刷一次）
	CachedToWorld = Transform;
	Super::OnConstruction(Transform);
	if (NoiseAmplitudeCm < 0.01f)
	{
		UE_LOG(LogDig, Warning, TEXT("[Dig] SDF center=%.2f face=%.2f out=%.2f corner=%.2f"),
			EvalSDF(FVector3d(0, 0, 0)),
			EvalSDF(FVector3d(50, 0, 0)),
			EvalSDF(FVector3d(60, 0, 0)),
			EvalSDF(FVector3d(60, 60, 60)));
	}
	// 重新评估：构造 / 改参数后允许再次挖掘，并重置"主体追踪"
	bDepleted = false;
	bHasLastKeptCenter = false;

	RebuildMesh();

	// 给网格套材质。
	// 必须走代码：UDynamicMeshComponent 的材质存在内部 BaseMaterials 数组，
	// 那个成员只标了 UPROPERTY()、没有 EditAnywhere，细节面板里没有材质槽，
	// 编辑器视口里也拖不上去。
	if (RockMaterial)
	{
		MeshComp->SetMaterial(0, RockMaterial);
	}

	// 关卡加载 / 编辑器里改参数时立即烘焙，保证一进游戏就有碰撞可打。
	// （游戏里挖洞走的是延迟烘焙，不走这里）
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(PhysicsTimerHandle);
	}
	FlushPhysics();
}

void ADigVolume::RebuildMesh()
{
	// Construction and the offline asset baker must still finish synchronously.
	++MeshRequestedVersion;
	ApplyMeshResult(BuildDigMesh(MakeFieldView(*this), DepletedSizeCm, LastKeptCenter, bHasLastKeptCenter, true),
		MeshRequestedVersion, false);
}

void ADigVolume::RequestMeshRebuild()
{
	++MeshRequestedVersion;
	bPendingClientMeshRebuild = true;
	bClientPhysicsReady = false;
	if (UWorld* World = GetWorld()) { World->GetTimerManager().ClearTimer(PhysicsTimerHandle); }
	SetActorTickEnabled(true);
}

void ADigVolume::StartMeshJob()
{
	check(IsInGameThread());
	bPendingClientMeshRebuild = false;
	bMeshJobRunning = true;
	++GActiveDigMeshJobs;
	const uint64 Version = MeshRequestedVersion;
	FDigFieldView Field = MakeFieldView(*this);
	// Worker owns all data. It never dereferences the Actor or a component.
	TArray<FDigHole> Holes = DigHoles;
	Field.DigHoles = {};
	const float MinSize = DepletedSizeCm;
	const FVector Center = LastKeptCenter;
	const bool bHasCenter = bHasLastKeptCenter;
	TWeakObjectPtr<ADigVolume> WeakThis(this);
	Async(EAsyncExecution::ThreadPool, [WeakThis, Version, Field, Holes = MoveTemp(Holes), MinSize, Center, bHasCenter]() mutable
	{
		Field.DigHoles = Holes;
		auto Result = MakeShared<FStudyDigMeshResult, ESPMode::ThreadSafe>(
			BuildDigMesh(Field, MinSize, Center, bHasCenter, false));
		AsyncTask(ENamedThreads::GameThread, [WeakThis, Version, Result]()
		{
			--GActiveDigMeshJobs;
			ADigVolume* Volume = WeakThis.Get();
			if (!Volume || Volume->bEndingPlay) { return; }
			Volume->bMeshJobRunning = false;
			if (Version == Volume->MeshRequestedVersion)
			{
				Volume->ApplyMeshResult(MoveTemp(*Result), Version, true);
			}
			else if (Volume->bPendingClientMeshRebuild)
			{
				// New holes arrived while building: discard stale geometry, coalesce to latest.
				Volume->SetActorTickEnabled(true);
			}
		});
	});
}

void ADigVolume::ApplyMeshResult(FStudyDigMeshResult&& Result, uint64 Version, bool bAsync)
{
	const double Started = FPlatformTime::Seconds();
	EnsureDynamicMeshComponent();
	MeshAppliedVersion = Version;
	bClientMeshBuilt = true;
	bClientPhysicsReady = false;
	bPendingClientMeshRebuild = false;
	SetActorTickEnabled(false);
	if (Result.Mesh.TriangleCount() == 0)
	{
		MarkDepleted();
		return;
	}

	bDepleted = false;
	UseDynamicMeshForDig();
	MeshComp->SetMaterial(0, RockMaterial);
	MeshComp->SetVisibility(true);
	MeshComp->SetDeferredCollisionUpdatesEnabled(true, false);
	MeshComp->SetMesh(MoveTemp(Result.Mesh));
	// Keep the prior body during the first static-to-dynamic transition.
	MeshComp->SetCollisionObjectType(ECC_WorldStatic);
	MeshComp->SetCollisionResponseToAllChannels(ECR_Block);
	if (!BakedMeshComp || BakedMeshComp->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
	{
		MeshComp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	}
	bHasLastKeptCenter = Result.bHasKeptCenter;
	LastKeptCenter = Result.KeptCenter;
	KeptBounds = Result.Bounds;
	bPrunedFragments = Result.bPruned;
	if (Result.bPruned) { PublishPruneState(false); }
	bClientMeshBuilt = true;
	if (bAsync)
	{
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimer(PhysicsTimerHandle, this, &ADigVolume::FlushPhysics, 0.35f, false);
		}
	}
	UE_LOG(LogDig, Log, TEXT("[DigAsync] mesh compute=%.2fms commit=%.2fms holes=%d version=%llu"),
		Result.ComputeMs, (FPlatformTime::Seconds() - Started) * 1000.0, DigHoles.Num(),
		static_cast<unsigned long long>(Version));
}

void ADigVolume::MarkDepleted()
{
	if (bDepleted)
	{
		return;
	}
	bDepleted = true;
	PublishPruneState(true);
	bUsingBakedBaseline = false;
	if (BakedMeshComp) { BakedMeshComp->SetVisibility(false); BakedMeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision); }
	bClientMeshBuilt = true;
	bClientPhysicsReady = true;

	UE_LOG(LogDig, Warning, TEXT("[Dig] 石头挖空（holes=%d），清空网格"), DigHoles.Num());

	// 先关掉"网格变化自动烘物理"，否则会拿空网格去烘一次
	MeshComp->SetDeferredCollisionUpdatesEnabled(true, false);

	UE::Geometry::FDynamicMesh3 EmptyMesh;
	MeshComp->SetMesh(MoveTemp(EmptyMesh));

	MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	// 取消还在排队的延迟烘焙
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(PhysicsTimerHandle);
	}
}

void ADigVolume::FlushPhysics()
{
	if (bUsingBakedBaseline || bDepleted || !MeshComp || bEndingPlay || bCollisionCookInFlight ||
		MeshAppliedVersion != MeshRequestedVersion) { return; }
	// No second cook while one is outstanding; the newest mesh is cooked after completion.
	const bool bAsync = HasActorBegunPlay() && GetWorld() && GetWorld()->IsGameWorld() && !bCollisionCookFailed;
	MeshComp->bUseAsyncCooking = bAsync;
	MeshComp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	MeshComp->SetComplexAsSimpleCollisionEnabled(true, false);
	CollisionCookingVersion = MeshAppliedVersion;
	bCollisionCookInFlight = bAsync;
	const double Started = FPlatformTime::Seconds();
	CollisionCookStarted = Started;
	MeshComp->UpdateCollision(false);
	if (!bAsync)
	{
		bCollisionCookFailed = false;
		MarkCollisionReady(CollisionCookingVersion);
	}
	UE_LOG(LogDig, Log, TEXT("[DigAsync] collision submit=%.2fms async=%d version=%llu"),
		(FPlatformTime::Seconds() - Started) * 1000.0, bAsync ? 1 : 0,
		static_cast<unsigned long long>(CollisionCookingVersion));
}

void ADigVolume::MarkCollisionReady(uint64 Version)
{
	if (bEndingPlay || bDepleted || bUsingBakedBaseline || !MeshComp) { return; }
	MeshComp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	if (BakedMeshComp) { BakedMeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision); }
	bClientPhysicsReady = Version == MeshRequestedVersion && Version == MeshAppliedVersion;
}

void ADigVolume::OnCollisionCookFinished(bool bSuccess)
{
	if (bEndingPlay || !bCollisionCookInFlight) { return; }
	bCollisionCookInFlight = false;
	UE_LOG(LogDig, Log, TEXT("[DigAsync] collision complete=%.2fms success=%d version=%llu"),
		(FPlatformTime::Seconds() - CollisionCookStarted) * 1000.0, bSuccess ? 1 : 0,
		static_cast<unsigned long long>(CollisionCookingVersion));
	if (bDepleted || bUsingBakedBaseline) { return; }
	if (bSuccess)
	{
		MarkCollisionReady(CollisionCookingVersion);
	}
	else
	{
		// Preserve the old body and retry synchronously once the newest mesh is ready.
		bCollisionCookFailed = true;
		UE_LOG(LogDig, Warning, TEXT("[DigAsync] async collision failed, using synchronous fallback."));
	}
	if (!bClientPhysicsReady && MeshAppliedVersion == MeshRequestedVersion)
	{
		if (UWorld* World = GetWorld())
		{
			if (!World->GetTimerManager().IsTimerActive(PhysicsTimerHandle))
			{
				World->GetTimerManager().SetTimer(PhysicsTimerHandle, this, &ADigVolume::FlushPhysics, 0.01f, false);
			}
		}
	}
}

double ADigVolume::EvalSDF(const FVector3d& P) const
{
	return MakeFieldView(*this).EvalSDF(P);
}

// Conservative broad phase in the same local coordinates used by Marching Cubes.
// Sample fixed small steps: FBM makes the field unsuitable for unrestricted sphere tracing.
static FBox DigFieldBounds(const ADigVolume& Volume)
{
	const double Extent = Volume.SizeCm * 0.5 + FMath::Abs(Volume.NoiseAmplitudeCm) * 2.0 + Volume.SampleStepCm;
	return FBox(FVector(-Extent), FVector(Extent));
}

bool ADigVolume::MayOverlapDigSphere(const FVector& WorldCenter, float RadiusCm) const
{
	if (bDepleted || bEndingPlay) { return false; }
	const FTransform Xf = GetActorTransform();
	const FVector LocalCenter = Xf.InverseTransformPosition(WorldCenter);
	const double MinScale = FMath::Max(Xf.GetScale3D().GetAbsMin(), 0.001);
	const double R = RadiusCm / MinScale;
	const FBox Bounds = KeptBounds.IsValid ? KeptBounds.ExpandBy(SampleStepCm) : DigFieldBounds(*this);
	return Bounds.ComputeSquaredDistanceToPoint(LocalCenter) <= R * R;
}

bool ADigVolume::TraceDigSurface(const FVector& Start, const FVector& End, double& OutDistance) const
{
	if (bDepleted || bEndingPlay) { return false; }
	const FTransform Xf = GetActorTransform();
	const FVector3d A = Xf.InverseTransformPosition(Start);
	const FVector3d B = Xf.InverseTransformPosition(End);
	const FVector3d Delta = B - A;
	const double Length = Delta.Length();
	const double WorldLength = FVector::Distance(Start, End);
	if (Length <= UE_SMALL_NUMBER || WorldLength <= UE_SMALL_NUMBER) { return false; }

	// A cut can only shrink a block. Retained bounds also exclude most discarded fragments.
	const FBox Bounds = KeptBounds.IsValid ? KeptBounds.ExpandBy(SampleStepCm) : DigFieldBounds(*this);
	double Entry = 0.0, Exit = 1.0;
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		if (FMath::Abs(Delta[Axis]) < UE_SMALL_NUMBER)
		{
			if (A[Axis] < Bounds.Min[Axis] || A[Axis] > Bounds.Max[Axis]) { return false; }
			continue;
		}
		double Near = (Bounds.Min[Axis] - A[Axis]) / Delta[Axis];
		double Far = (Bounds.Max[Axis] - A[Axis]) / Delta[Axis];
		if (Near > Far) { Swap(Near, Far); }
		Entry = FMath::Max(Entry, Near);
		Exit = FMath::Min(Exit, Far);
		if (Entry > Exit) { return false; }
	}

	// Only the mesh knows exactly which isolated components were discarded. Once that
	// mesh is current, use its triangles (not Chaos) for pruned blocks; otherwise use SDF.
	if (bPrunedFragments && MeshAppliedVersion == MeshRequestedVersion && MeshComp)
	{
		using namespace UE::Geometry;
		double Nearest = Exit * Length;
		bool bHit = false;
		const FRay3d Ray(A, Delta / Length);
		MeshComp->GetDynamicMesh()->ProcessMesh([&](const FDynamicMesh3& Mesh)
		{
			for (int32 Tid : Mesh.TriangleIndicesItr())
			{
				const FIndex3i T = Mesh.GetTriangle(Tid);
				FIntrRay3Triangle3d Query(Ray, FTriangle3d(Mesh.GetVertex(T.A), Mesh.GetVertex(T.B), Mesh.GetVertex(T.C)));
				if (Query.Find() && Query.RayParameter >= 0.0 && Query.RayParameter <= Nearest)
				{
					Nearest = Query.RayParameter;
					bHit = true;
				}
			}
		});
		if (bHit) { OutDistance = Nearest / Length * WorldLength; }
		return bHit;
	}

	const FDigFieldView Field = MakeFieldView(*this);
	const double Step = FMath::Clamp(static_cast<double>(SampleStepCm) * 0.2, 0.5, 2.0) / Length;
	double T = Entry;
	double Value = Field.EvalSDF(A + Delta * T);
	if (Value <= 0.0)
	{
		// The ray starts inside (e.g. camera clips a surface); only a forward entry is a valid hit.
		while (T < Exit && Value <= 0.0)
		{
			T = FMath::Min(T + Step, Exit);
			Value = Field.EvalSDF(A + Delta * T);
		}
	}
	while (T < Exit)
	{
		const double Prev = T;
		T = FMath::Min(T + Step, Exit);
		const double NextValue = Field.EvalSDF(A + Delta * T);
		if (Value > 0.0 && NextValue <= 0.0)
		{
			double Lo = Prev, Hi = T;
			for (int32 Iter = 0; Iter < 8; ++Iter)
			{
				const double Mid = (Lo + Hi) * 0.5;
				if (Field.EvalSDF(A + Delta * Mid) <= 0.0) { Hi = Mid; }
				else { Lo = Mid; }
			}
			OutDistance = Hi * WorldLength;
			return true;
		}
		Value = NextValue;
	}
	return false;
}

float ADigVolume::CarveAt(const FVector& WorldLocation, float RadiusCm)
{
	if (!HasAuthority())
	{
		return 0.f;
	}

	// 已经挖空：不再接受挖掘（洞列表也不再增长）
	if (bDepleted)
	{
		return 0.f;
	}

	// EvalSDF 里的 P 是"相对本 Actor 原点"的局部坐标，而射线给的是世界坐标。
	// Actor 一旦移动或旋转，两种坐标就不一样了，所以必须先转换。
	const FVector LocalPos = GetActorTransform().InverseTransformPosition(WorldLocation);

	// 先估算"这一下挖掉了多少体积"——必须在加洞之前算，否则量到的是挖完之后的状态
	const double RemovedVolume = EstimateRemovedVolume(LocalPos, RadiusCm);
	if (RemovedVolume <= 0.0) { return 0.f; }

	FDigHole NewHole;
	NewHole.Center = LocalPos;
	NewHole.RadiusCm = RadiusCm;
	DigHoles.Add(NewHole);

	RequestMeshRebuild();
	// 低 NetUpdateFrequency 下，挖洞后显式标记这一块立刻复制（洞数组/几何变化）。
	ForceNetUpdate();

	return static_cast<float>(RemovedVolume);
}

void ADigVolume::DigAt(const FVector& WorldLocation, float RadiusCm, bool bSpawnDrop)
{
	const float Removed = CarveAt(WorldLocation, RadiusCm);
	if (bSpawnDrop && Removed > 0.f)
	{
		SpawnDropForRemovedVolume(
			Removed,
			static_cast<float>(SphereVolumeCm3(static_cast<double>(RadiusCm))),
			WorldLocation);
	}
}

void ADigVolume::SpawnDropForRemovedVolume(float RemovedVolumeIn, float SphereVolumeIn, const FVector& WorldLocation)
{
	if (!HasAuthority())
	{
		return;
	}

	const double RemovedVolume = RemovedVolumeIn;
	const double SphereVolume = SphereVolumeIn;

	// ② 体积比例 → 三档 → 每档固定的重量
	const EDropSize Size = ClassifyDropSize(RemovedVolume, SphereVolume);
	const double Ratio = (SphereVolume > 0.0) ? (RemovedVolume / SphereVolume) : 0.0;

	const TCHAR* SizeName = TEXT("不掉（碎屑）");
	double WeightKg = 0.0;
	switch (Size)
	{
	case EDropSize::Small:  SizeName = TEXT("小块"); WeightKg = 0.3; break;
	case EDropSize::Medium: SizeName = TEXT("中块"); WeightKg = 1.0; break;
	case EDropSize::Large:  SizeName = TEXT("大块"); WeightKg = 2.5; break;
	default:                                             break;
	}

	// ③ 掷骰：这一下出矿还是出废石（DESIGN-dig §9.3）
	//    敲空气（None）不掷骰 —— 挥空不该消耗一次运气
	float Grade = 0.0f;
	bool bIsOre = false;
	if (Size != EDropSize::None)
	{
		const float Roll = FMath::FRand();
		bIsOre = (Roll < OreChance);
		if (bIsOre)
		{
			// Grade = Min + (Max - Min) * V^Skew
			// V^2 让低含金更常见：一半的矿石落在 Min ~ Min+25% 区间，十分之一是富矿
			const float V = FMath::FRand();
			Grade = MinGrade + (MaxGrade - MinGrade) * FMath::Pow(V, GradeSkew);
		}
	}

	UE_LOG(LogDig, Warning,
		TEXT("[Drop] 实心比=%.0f%% 挖掉=%.0f/%.0f cm³ → %s | 重量=%.1f kg | %s 含金=%.0f%% | 位置=%.1f,%.1f,%.1f"),
		Ratio * 100.0, RemovedVolume, SphereVolume, SizeName, WeightKg,
		Size == EDropSize::None ? TEXT("-") : (bIsOre ? TEXT("矿石") : TEXT("废石")),
		Grade * 100.0f,
		WorldLocation.X, WorldLocation.Y, WorldLocation.Z);

	// ④ 生成实物（由调用方决定要不要掉 —— 一次挥击只掉一块）
	if (Size != EDropSize::None && DropItemClass)
	{
		if (UWorld* World = GetWorld())
		{
			// 沿"从石头中心指向挖点"的方向往外挪一点，避免生成在岩石内部
			const FVector Outward = (WorldLocation - GetActorLocation()).GetSafeNormal();
			const FVector SpawnLoc = WorldLocation + Outward * 12.0f;

			FActorSpawnParameters SpawnParams;
			SpawnParams.OverrideLevel = GetLevel();
			SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

			if (ADropItem* Drop = World->SpawnActor<ADropItem>(
				DropItemClass, SpawnLoc, FRotator::ZeroRotator, SpawnParams))
			{
				// 目标尺寸（最长边，厘米）。三个值都能在石头 Actor 的细节面板里调
				const float TargetSizeCm =
					(Size == EDropSize::Small)  ? DropSizeSmallCm :
					(Size == EDropSize::Medium) ? DropSizeMediumCm : DropSizeLargeCm;

				// 外观按"是不是矿"分：矿石偏暖，废石纯灰（DESIGN-dig §9.4）
				UMaterialInterface* DropMat = bIsOre ? OreMaterial : RubbleMaterial;

				// 这块石头值多少黄金（DESIGN-dig §9.5）
				//   黄金克数 = 重量(kg) × 含金系数 × 每公斤产金 × 岩层倍率
				const float GoldGrams = static_cast<float>(WeightKg) * Grade * GramsPerKgOre * RockMultiplier;

				Drop->InitDrop(WeightKg, Grade, TargetSizeCm, DropMat, GoldGrams);

				// 石头落地音的"碎块"感（这个素材开头有 100ms 静音，跳过去）
				if (UWorld* DropWorld = GetWorld())
				{
					// 同上：改 2D，避开打包版的 3D 音效崩
					UGameplayStatics::SpawnSound2D(DropWorld, StudySounds::Debris(),
						0.55f, FMath::FRandRange(0.9f, 1.1f), 0.10f);
				}

				UE_LOG(LogDig, Warning, TEXT("[Drop] 已生成 %s（%.1f kg，%s，含金 %.0f%%，值 %.2f g）"),
					*GetNameSafe(Drop), WeightKg,
					bIsOre ? TEXT("矿石") : TEXT("废石"), Grade * 100.0f, GoldGrams);
			}
		}
	}
}

double ADigVolume::EstimateRemovedVolume(const FVector3d& Center, float RadiusCm) const
{
	// 在球内随机撒点，数有多少个是"实心"（SDF < 0），用比例乘球体积。
	// 64 个点的误差约 ±12%，判断档位够用；成本约等于 0。
	const int32 NumSamples = 64;
	const double R = (double)RadiusCm;
	const double SphereVolume = SphereVolumeCm3(R);

	int32 SolidCount = 0;
	for (int32 i = 0; i < NumSamples; ++i)
	{
		// 球内均匀采样：方向随机，半径按 cbrt(u) 分布（否则会挤在球心附近）
		const FVector3d Dir = FMath::VRand();
		const double SampleRadius = R * FMath::Pow((double)FMath::FRand(), 1.0 / 3.0);
		const FVector3d P = Center + Dir * SampleRadius;

		if ((!KeptBounds.IsValid || KeptBounds.ExpandBy(SampleStepCm).IsInsideOrOn(P)) && EvalSDF(P) < 0.0)
		{
			++SolidCount;
		}
	}

	return SphereVolume * (double(SolidCount) / double(NumSamples));
}

ADigVolume::EDropSize ADigVolume::ClassifyDropSize(double RemovedVolume, double SphereVolume) const
{
	if (SphereVolume <= 0.0)
	{
		return EDropSize::None;
	}

	// 按"挖掉体积 / 整个球体积"的比例判定，和半径无关：
	//   这一下有多少比例真的啃到了实心石头
	const double Ratio = RemovedVolume / SphereVolume;

	if (Ratio < 0.05) { return EDropSize::None; }    // 几乎全在空气里 → 碎屑，不掉
	if (Ratio < 0.33) { return EDropSize::Small; }   // 蹭到一点
	if (Ratio < 0.66) { return EDropSize::Medium; }  // 正常命中
	return EDropSize::Large;                          // 几乎整个球都在实心里
}

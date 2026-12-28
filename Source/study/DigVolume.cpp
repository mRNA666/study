// Fill out your copyright notice in the Description page of Project Settings.

#include "DigVolume.h"
#include "StudyProceduralMine.h"
#include "StudyMineLevel.h"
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
#include "HAL/PlatformMisc.h"
#include "TimerManager.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "StudyGoldMaterial.h"
#include "UObject/ConstructorHelpers.h"
#include "DropItem.h"
#include "StudyFoley.h"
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
	int32 ContinuousMeshJobLimit(float DeltaSeconds, bool bInitialBuild)
	{
		static const int32 Limit = FMath::Clamp(FPlatformMisc::NumberOfCoresIncludingHyperthreads() / 3, 2, 6);
		// Initial loading can span several worlds in one process. A slow shared frame
		// still leaves time for mesh workers while those worlds render and tick.
		return DeltaSeconds > .04f ? FMath::Min(Limit, bInitialBuild ? 4 : 2) : Limit;
	}
	// Keep initial work from every mine/world under one process-wide frame budget.
	// Geometry computation stays asynchronous; component registration, render updates and
	// collision submission cannot safely do that and are paced on the game thread instead.
	struct FMineFrameBudget
	{
		uint64 Frame = MAX_uint64;
		int32 Count = 0;
		double Seconds = 0.0;
		bool CanSpend(int32 MaxCount, double MaxSeconds)
		{
			if (Frame != GFrameCounter) { Frame = GFrameCounter; Count = 0; Seconds = 0.0; }
			return Count < MaxCount && Seconds < MaxSeconds;
		}
		void Record(double Started) { ++Count; Seconds += FPlatformTime::Seconds() - Started; }
	};
	FMineFrameBudget GInitialMeshCommitBudget;
	FMineFrameBudget GInitialCollisionSubmitBudget;
	using FContinuousChunkBuckets = TMap<FIntVector, TArray<TWeakObjectPtr<ADigVolume>>>;
	TMap<TWeakObjectPtr<UWorld>, FContinuousChunkBuckets> GContinuousChunkIndex;

	FIntVector ContinuousWorldCell(const FVector& P)
	{
		const double B = StudyProceduralMine::ChunkSize;
		return FIntVector(FMath::FloorToInt(P.X / B), FMath::FloorToInt(P.Y / B), FMath::FloorToInt(P.Z / B));
	}

}

void ADigVolume::RegisterContinuousChunk()
{
	if (!bContinuousMine || !GetWorld()) { return; }
	GContinuousChunkIndex.FindOrAdd(GetWorld()).FindOrAdd(ContinuousWorldCell(GetActorLocation())).AddUnique(this);
}

void ADigVolume::UnregisterContinuousChunk()
{
	if (!bContinuousMine || !GetWorld()) { return; }
	if (FContinuousChunkBuckets* Buckets = GContinuousChunkIndex.Find(GetWorld()))
	{
		const FIntVector Key = ContinuousWorldCell(GetActorLocation());
		if (auto* Bucket = Buckets->Find(Key))
		{
			Bucket->RemoveAll([this](const TWeakObjectPtr<ADigVolume>& V) { return !V.IsValid() || V.Get() == this; });
			if (Bucket->IsEmpty()) { Buckets->Remove(Key); }
		}
		if (Buckets->IsEmpty()) { GContinuousChunkIndex.Remove(GetWorld()); }
	}
}

void ADigVolume::QueryContinuousChunks(UWorld* World, const FBox& Bounds, TArray<ADigVolume*>& Out)
{
	Out.Reset();
	if (!World || !Bounds.IsValid) { return; }
	const FContinuousChunkBuckets* Buckets = GContinuousChunkIndex.Find(World);
	if (!Buckets) { return; }
	const FBox Expanded = Bounds.ExpandBy(StudyProceduralMine::ChunkSize * .5 + 5.0);
	const FIntVector Lo = ContinuousWorldCell(Expanded.Min), Hi = ContinuousWorldCell(Expanded.Max);
	for (int32 Z = Lo.Z; Z <= Hi.Z; ++Z)
	for (int32 Y = Lo.Y; Y <= Hi.Y; ++Y)
	for (int32 X = Lo.X; X <= Hi.X; ++X)
	{
		if (const auto* Bucket = Buckets->Find(FIntVector(X, Y, Z)))
		{
			for (const auto& V : *Bucket) { if (ADigVolume* Volume = V.Get()) { Out.Add(Volume); } }
		}
	}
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
	bool bContinuousMine;
	TOptional<StudyProceduralMine::FLayout> Layout;
	FVector MinePoint(const FVector& P) const { return CachedToWorld.TransformPosition(P) - GeneratorOrigin; }
	double EvalFBM(const FVector3d& P, double Scale) const;
	double EvalSDF(const FVector3d& P) const;
};

static FDigFieldView MakeFieldView(const ADigVolume& V)
{
	return { V.SizeCm, V.SampleStepCm, V.NoiseAmplitudeCm, V.NoiseScale, V.NoiseOctaves,
		V.bDirectionalNoise, V.NoiseDirection, V.GetActorTransform(), V.GeneratorOrigin, V.DigHoles, V.bContinuousMine,
		V.bContinuousMine ? TOptional<StudyProceduralMine::FLayout>(StudyProceduralMine::FLayout(V.ProceduralSeed, V.ProceduralScale)) : TOptional<StudyProceduralMine::FLayout>() };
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
	if (bContinuousMine)
	{
		double Result = Layout->RockDistance(MinePoint(P));
		for (const FDigHole& Hole : DigHoles)
		{
			Result = FMath::Max(Result, Hole.RadiusCm - FVector::Distance(P, Hole.Center));
		}
		return Result;
	}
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

// Fixed mineral SDF minus only the authoritative swings that hit this body.
static double RemainingGoldDistance(const FDigFieldView& Field, const StudyProceduralMine::FGoldNugget& Body, const FVector& P)
{
	double D = Body.Distance(Field.MinePoint(P));
	for (const FDigHole& Hole : Field.DigHoles)
	{
		if (Hole.GoldSeeds.Contains(Body.Seed)) { D = FMath::Max(D, Hole.RadiusCm - FVector::Distance(P, Hole.Center)); }
	}
	return D;
}

static void BuildFixedGoldMesh(const FDigFieldView& Field, UE::Geometry::FDynamicMesh3& Gold,
	TArray<StudyProceduralMine::FGoldNugget>& Bodies, TArray<FExposedMineGold>& Exposed)
{
	using namespace UE::Geometry;
	Field.Layout->CollectOwnedGoldNuggets(Field.CachedToWorld, Field.GeneratorOrigin, Field.SizeCm * .5, Bodies);
	TMap<FVector, TArray<int32>> Pockets;
	for (int32 I = 0; I < Bodies.Num(); ++I)
	{
		Pockets.FindOrAdd(Bodies[I].PocketAnchor).Add(I);
		Exposed.Add({Bodies[I], {}});
	}
	constexpr double Step = 3.125;
	for (const auto& Pocket : Pockets)
	{
		FBox Bounds(ForceInit);
		for (int32 I : Pocket.Value)
		{
			const auto& Body = Bodies[I];
			const FVector C = Field.CachedToWorld.InverseTransformPosition(Body.Center + Field.GeneratorOrigin);
			const FVector R(Body.BoundRadius() + Step);
			Bounds += C - R; Bounds += C + R;
		}
		// Absolute lattice origin and bounds remain invariant between digs.
		const auto Floor = [](double V) { return FMath::FloorToDouble(V / Step) * Step; };
		const auto Ceil = [](double V) { return FMath::CeilToDouble(V / Step) * Step; };
		Bounds.Min = FVector(Floor(Bounds.Min.X), Floor(Bounds.Min.Y), Floor(Bounds.Min.Z));
		Bounds.Max = FVector(Ceil(Bounds.Max.X), Ceil(Bounds.Max.Y), Ceil(Bounds.Max.Z));
		FMarchingCubes MC;
		MC.Reset(); MC.CubeSize = Step; MC.IsoValue = 0.0; MC.bParallelCompute = false; MC.bEnableValueCaching = true;
		MC.Bounds = FAxisAlignedBox3d(Bounds.Min, Bounds.Max);
		// Cache cut lists once per lobe rather than scanning the whole history per voxel.
		TArray<TArray<const FDigHole*>> Cuts;
		Cuts.SetNum(Pocket.Value.Num());
		for (int32 K = 0; K < Pocket.Value.Num(); ++K)
			for (const FDigHole& Hole : Field.DigHoles)
				if (Hole.GoldSeeds.Contains(Bodies[Pocket.Value[K]].Seed)) { Cuts[K].Add(&Hole); }
		const auto LobeDistance = [&](int32 K, const FVector& P, const FVector& MinePoint)
		{
			double D = Bodies[Pocket.Value[K]].Distance(MinePoint);
			for (const auto* Hole : Cuts[K]) { D = FMath::Max(D, Hole->RadiusCm - FVector::Distance(P, Hole->Center)); }
			return D;
		};
		MC.Implicit = [&](const FVector3d& P)
		{
			const FVector MinePoint = Field.MinePoint(P);
			double D = TNumericLimits<double>::Max();
			for (int32 K = 0; K < Pocket.Value.Num(); ++K) { D = FMath::Min(D, LobeDistance(K, P, MinePoint)); }
			return -D;
		};
		MC.Generate();
		FDynamicMesh3 Part;
		if (!Part.Copy(&MC) || Part.TriangleCount() == 0) { continue; }
		TArray<int32> VertexMap; VertexMap.Init(INDEX_NONE, Part.MaxVertexID());
		for (int32 Tid : Part.TriangleIndicesItr())
		{
			const FIndex3i Tri = Part.GetTriangle(Tid);
			const FVector P = (Part.GetVertex(Tri.A) + Part.GetVertex(Tri.B) + Part.GetVertex(Tri.C)) / 3.0;
			const double RockD = Field.EvalSDF(P + Part.GetTriNormal(Tid) * 1.0);
			// Keep a conservative hidden border for coarse rock meshing, but
			// don't send entirely buried geometry to the renderer or ray query.
			if (RockD < -Field.SampleStepCm) { continue; }
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				const int32 Vid = Tri[Corner];
				if (VertexMap[Vid] == INDEX_NONE) { VertexMap[Vid] = Gold.AppendVertex(Part.GetVertex(Vid)); }
			}
			Gold.AppendTriangle(VertexMap[Tri.A], VertexMap[Tri.B], VertexMap[Tri.C]);
			// Only currently exposed faces qualify for the next swing's reward.
			if (RockD < -1.5) { continue; }
			const FVector MinePoint = Field.MinePoint(P);
			for (int32 K = 0; K < Pocket.Value.Num(); ++K)
				if (LobeDistance(K, P, MinePoint) <= Step * .5) { Exposed[Pocket.Value[K]].SurfaceSamples.Add(P); }
		}
	}
	Exposed.RemoveAll([](const FExposedMineGold& E) { return E.SurfaceSamples.IsEmpty(); });
}

struct FStudyDigMeshResult
{
	UE::Geometry::FDynamicMesh3 Mesh;
	UE::Geometry::FDynamicMesh3 GoldMesh;
	TArray<FExposedMineGold> ExposedGold;
	TArray<StudyProceduralMine::FGoldNugget> GoldBodies;
	FBox Bounds = FBox(ForceInit);
	FVector KeptCenter = FVector::ZeroVector;
	bool bHasKeptCenter = false;
	bool bPruned = false;
	double ComputeMs = 0.0;
};

struct FRockFragment
{
	FBox Bounds = FBox(ForceInit);
	double SignedVolumeTimesSix = 0.0;
	bool bClosed = true;

	bool CanBeSmallFlake(double MinVolumeCm3) const
	{
		const FVector Dimensions = Bounds.GetSize();
		const double Thickness = Dimensions.GetMin();
		const double Length = Dimensions.GetMax();
		const double Width = Dimensions.X + Dimensions.Y + Dimensions.Z - Thickness - Length;
		return (Length <= 40.0 && Dimensions.X * Dimensions.Y * Dimensions.Z <= MinVolumeCm3)
			|| (Thickness <= 32.0 && Width <= 95.0 && Length <= 170.0);
	}

	bool IsSmallSolid(double MinVolumeCm3) const
	{
		// The rock field is inverted for Marching Cubes. This sign distinguishes rock from enclosed air.
		return bClosed && SignedVolumeTimesSix > 0.0
			&& (SignedVolumeTimesSix <= 6.0 * MinVolumeCm3 || CanBeSmallFlake(MinVolumeCm3));
	}
};

static FRockFragment MeasureRockFragment(const UE::Geometry::FDynamicMesh3& Mesh, TConstArrayView<int32> Triangles,
	double MinVolumeCm3)
{
	using namespace UE::Geometry;
	FRockFragment Fragment;
	for (int32 Tid : Triangles)
	{
		const FIndex3i Edges = Mesh.GetTriEdges(Tid);
		Fragment.bClosed &= !Mesh.IsBoundaryEdge(Edges.A) && !Mesh.IsBoundaryEdge(Edges.B) && !Mesh.IsBoundaryEdge(Edges.C);
		const FIndex3i Vertices = Mesh.GetTriangle(Tid);
		const FVector A = Mesh.GetVertex(Vertices.A);
		const FVector B = Mesh.GetVertex(Vertices.B);
		const FVector C = Mesh.GetVertex(Vertices.C);
		Fragment.Bounds += A;
		Fragment.Bounds += B;
		Fragment.Bounds += C;
		if (Fragment.bClosed)
		{
			Fragment.SignedVolumeTimesSix += FVector::DotProduct(A, FVector::CrossProduct(C, B));
		}
		else if (!Fragment.CanBeSmallFlake(MinVolumeCm3))
		{
			break;
		}
	}
	return Fragment;
}

static bool IsDetachedAcrossChunkBoundary(const FDigFieldView& Field, const UE::Geometry::FDynamicMesh3& Mesh,
	TConstArrayView<int32> Triangles, const FBox& Bounds, double MinVolumeCm3)
{
	using namespace UE::Geometry;
	// Sample the immutable rock in a small region on the original lattice. Only remove the
	// current piece if all its vertices belong to a closed fragment in that larger region.
	const double Step = Field.SampleStepCm;
	const double HalfSize = Field.SizeCm * .5;
	const auto Floor = [Step, HalfSize](double Value)
	{
		return FMath::FloorToDouble((Value + HalfSize) / Step) * Step - HalfSize;
	};
	const auto Ceil = [Step, HalfSize](double Value)
	{
		return FMath::CeilToDouble((Value + HalfSize) / Step) * Step - HalfSize;
	};
	const FBox SampleBounds = Bounds.ExpandBy(3.0 * Step);
	FMarchingCubes Probe;
	Probe.Reset();
	Probe.CubeSize = Step;
	Probe.bParallelCompute = false;
	Probe.bEnableValueCaching = true;
	Probe.Bounds = FAxisAlignedBox3d(
		FVector(Floor(SampleBounds.Min.X), Floor(SampleBounds.Min.Y), Floor(SampleBounds.Min.Z)),
		FVector(Ceil(SampleBounds.Max.X), Ceil(SampleBounds.Max.Y), Ceil(SampleBounds.Max.Z)) - FVector(Step * .5));
	Probe.Implicit = [&Field](const FVector3d& P) { return -Field.Layout->RockDistance(Field.MinePoint(P)); };
	Probe.Generate();
	FDynamicMesh3 ProbeMesh;
	if (!ProbeMesh.Copy(&Probe) || ProbeMesh.TriangleCount() == 0) { return false; }

	const auto VertexKey = [](const FVector& P)
	{
		return FIntVector(FMath::RoundToInt(P.X * 100.0), FMath::RoundToInt(P.Y * 100.0), FMath::RoundToInt(P.Z * 100.0));
	};
	TSet<FIntVector> CandidateVertices;
	for (int32 Tid : Triangles)
	{
		const FIndex3i Tri = Mesh.GetTriangle(Tid);
		for (int32 Corner = 0; Corner < 3; ++Corner) { CandidateVertices.Add(VertexKey(Mesh.GetVertex(Tri[Corner]))); }
	}
	FMeshConnectedComponents Components(&ProbeMesh);
	Components.FindConnectedTriangles();
	for (int32 Index = 0; Index < Components.Num(); ++Index)
	{
		const TArray<int32>& Piece = Components.GetComponent(Index).Indices;
		const FRockFragment Fragment = MeasureRockFragment(ProbeMesh, Piece, MinVolumeCm3);
		if (!Fragment.IsSmallSolid(MinVolumeCm3)) { continue; }
		TSet<FIntVector> Matched;
		for (int32 Tid : Piece)
		{
			const FIndex3i Tri = ProbeMesh.GetTriangle(Tid);
			for (int32 Corner = 0; Corner < 3; ++Corner)
			{
				const FIntVector Key = VertexKey(ProbeMesh.GetVertex(Tri[Corner]));
				if (CandidateVertices.Contains(Key)) { Matched.Add(Key); }
			}
		}
		if (Matched.Num() == CandidateVertices.Num()) { return true; }
	}
	return false;
}

static bool PruneSmallContinuousRockFragments(UE::Geometry::FDynamicMesh3& Mesh, const FDigFieldView& Field,
	double MinVolumeCm3)
{
	using namespace UE::Geometry;
	FMeshConnectedComponents Components(&Mesh);
	Components.FindConnectedTriangles();
	bool bPruned = false;
	for (int32 Index = 0; Index < Components.Num(); ++Index)
	{
		const TArray<int32>& Triangles = Components.GetComponent(Index).Indices;
		const FRockFragment Fragment = MeasureRockFragment(Mesh, Triangles, MinVolumeCm3);
		const double HalfSize = Field.SizeCm * .5;
		const bool bTouchesSeam = Fragment.Bounds.Min.GetMin() <= -HalfSize + UE_KINDA_SMALL_NUMBER
			|| Fragment.Bounds.Max.GetMax() >= HalfSize - UE_KINDA_SMALL_NUMBER;
		const bool bDetachedAtSeam = !Fragment.bClosed && Fragment.CanBeSmallFlake(MinVolumeCm3)
			&& bTouchesSeam
			&& IsDetachedAcrossChunkBoundary(Field, Mesh, Triangles, Fragment.Bounds, MinVolumeCm3);
		if (!Fragment.IsSmallSolid(MinVolumeCm3) && !bDetachedAtSeam) { continue; }
		for (int32 Tid : Triangles)
		{
			Mesh.RemoveTriangle(Tid, /*bRemoveIsolatedVertices*/ true, /*bPreserveManifold*/ false);
		}
		bPruned = true;
	}
	if (bPruned) { Mesh.CompactInPlace(); }
	return bPruned;
}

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
	if (Field.bContinuousMine)
	{
		// FMarchingCubes creates floor(width / step) + 1 cells per axis.
		// Stop at exactly H; no overlapping cells or artificial block faces.
		MC.Bounds = FAxisAlignedBox3d(FVector3d(-H), FVector3d(H - SampleStepCm * 0.5));
	}
	MC.bParallelCompute = bParallel;
	MC.bEnableValueCaching = Field.bContinuousMine;
	// Reuse horizontal layout/terrace evaluations across all Z lattice samples.
	// Root refinement and non-lattice points still evaluate the exact field.
	TArray<StudyProceduralMine::FLayout::FColumn> Columns;
	if (Field.bContinuousMine)
	{
		const int32 N = FMath::RoundToInt(SizeCm / SampleStepCm) + 1;
		Columns.Reserve(N * N);
		for (int32 Y = 0; Y < N; ++Y)
		for (int32 X = 0; X < N; ++X)
		{
			const FVector P = Field.MinePoint(FVector(X * SampleStepCm - H, Y * SampleStepCm - H, 0));
			Columns.Add(Field.Layout->MakeColumn(FVector2D(P.X,P.Y)));
		}
		MC.Implicit = [&Field, &Columns, N, H, SampleStepCm](const FVector3d& P)
		{
			const double X = (P.X + H) / SampleStepCm, Y = (P.Y + H) / SampleStepCm;
			const int32 IX = FMath::RoundToInt(X), IY = FMath::RoundToInt(Y);
			if (IX < 0 || IX >= N || IY < 0 || IY >= N || FMath::Abs(X - IX) > 1.e-6 || FMath::Abs(Y - IY) > 1.e-6)
				return -Field.EvalSDF(P);
			double D = Field.Layout->RockDistance(Field.MinePoint(P), Columns[IY * N + IX]);
			for (const FDigHole& Hole : Field.DigHoles) { D = FMath::Max(D, Hole.RadiusCm - FVector::Distance(P, Hole.Center)); }
			return -D;
		};
	}

	MC.Generate();

	FDynamicMesh3& Mesh = Result.Mesh;
	if (!Mesh.Copy(&MC) || Mesh.TriangleCount() == 0) {
		// MC 一个三角形都没生成 —— 整个采样区域里没有"实体"了，说明石头被挖光。
		//
		// ⚠️ 这里绝对不能只 return：一旦 return，网格组件会保留上一次的网格，
		//    表现就是"挖到最后还剩一小块，而且它在别的地方"。必须显式清空。
		Mesh.Clear();
		if (!Field.bContinuousMine) { return Result; }
	}

	// ---- 选"主体"，删掉被挖断后浮在空中的碎块 ----
	//
	// 为什么不能简单选"三角形最多的那块"：
	//   挖的过程中两块的大小会交替，主体一跳，上一帧被删掉的碎块就会在下一帧
	//   "凭空出现"——因为每帧都是从 MC 重新生成全量网格，删除本身不是持久的。
	// 所以改成"离上一帧主体中心最近的那块"，让选择在时间上连续。
	int32 RemovedChunks = 0;
	if (!Field.bContinuousMine)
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



	// Build the union of fixed mineral bodies; do not reposition or recreate crystals on the rock surface.
	if (Field.bContinuousMine)
	{
		if (DepletedSizeCm > 0.f && Mesh.TriangleCount() > 0)
		{
			// Reuse the old 15 cm depletion size as a cube-equivalent volume.
			const double Size = DepletedSizeCm;
			Result.bPruned = PruneSmallContinuousRockFragments(Mesh, Field, Size * Size * Size);
		}
		FDynamicMesh3& Gold = Result.GoldMesh;
		BuildFixedGoldMesh(Field, Gold, Result.GoldBodies, Result.ExposedGold);
		if (Gold.TriangleCount() > 0)
		{
			Gold.EnableAttributes();
			Gold.Attributes()->EnableMaterialID();
			auto* Normals = Gold.Attributes()->PrimaryNormals();
			auto* GoldUV = Gold.Attributes()->PrimaryUV();
			for (int32 Tid : Gold.TriangleIndicesItr())
			{
				Gold.Attributes()->GetMaterialID()->SetValue(Tid, 0);
				const FVector3f N(Gold.GetTriNormal(Tid));
				FIndex3i E, U;
				const FIndex3i Tri = Gold.GetTriangle(Tid);
				for (int32 I = 0; I < 3; ++I)
				{
					E[I] = Normals->AppendElement(N);
					const FVector P = Gold.GetVertex(Tri[I]) / 25.0;
					U[I] = GoldUV->AppendElement(FVector2f(P.X + P.Z, P.Y + P.Z));
				}
				Normals->SetTriangle(Tid, E); GoldUV->SetTriangle(Tid, U);
			}
		}
	}
	Result.bPruned |= RemovedChunks > 0;
	if (Mesh.TriangleCount() == 0)
	{
		Result.ComputeMs = (FPlatformTime::Seconds() - Started) * 1000.0;
		return Result;
	}
	FMeshNormals::QuickComputeVertexNormals(Mesh);
	if (Field.bContinuousMine)
	{
		// Shared scalar-field gradient keeps normals continuous across chunk edges.
		for (int32 Vid : Mesh.VertexIndicesItr())
		{
			const FVector P = Mesh.GetVertex(Vid);
			const FVector N(Field.EvalSDF(P + FVector(1,0,0)) - Field.EvalSDF(P - FVector(1,0,0)),
				Field.EvalSDF(P + FVector(0,1,0)) - Field.EvalSDF(P - FVector(0,1,0)),
				Field.EvalSDF(P + FVector(0,0,1)) - Field.EvalSDF(P - FVector(0,0,1)));
			Mesh.SetVertexNormal(Vid, FVector3f(N.GetSafeNormal()));
		}
	}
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
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> GoldMaterialBase(
		TEXT("/Game/LevelPrototyping/Materials/M_FlatCol.M_FlatCol"));
	GoldCrystalMaterialParent = GoldMaterialBase.Object;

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
	DOREPLIFETIME(ADigVolume, bContinuousMine);
	DOREPLIFETIME_CONDITION(ADigVolume, ProceduralSeed, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(ADigVolume, ProceduralScale, COND_InitialOnly);
	DOREPLIFETIME(ADigVolume, MineRevision);
}

void ADigVolume::PostNetInit()
{
	Super::PostNetInit();
	RegisterContinuousChunk();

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
	if (bEndingPlay) { return; }
	if (QueuedInitialMeshResult.IsValid())
	{
		const bool bStale = QueuedInitialMeshVersion != MeshRequestedVersion;
		if (!bStale && !GInitialMeshCommitBudget.CanSpend(4, .0025)) { return; }
		TSharedPtr<FStudyDigMeshResult, ESPMode::ThreadSafe> Result = MoveTemp(QueuedInitialMeshResult);
		bMeshJobRunning = false;
		--GActiveDigMeshJobs;
		if (!bStale)
		{
			const double Started = FPlatformTime::Seconds();
			ApplyMeshResult(MoveTemp(*Result), QueuedInitialMeshVersion, true);
			GInitialMeshCommitBudget.Record(Started);
		}
		return;
	}
	if (!bPendingClientMeshRebuild || bMeshJobRunning) { return; }
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	if (MineRevision > 0 && (!GS || MineRevision != GS->M2MineRevision)) { return; }
	const int32 Limit = bContinuousMine ? ContinuousMeshJobLimit(DeltaSeconds, !bClientMeshBuilt) : 2;
	if (GActiveDigMeshJobs < Limit) { StartMeshJob(); }
}

void ADigVolume::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UnregisterContinuousChunk();
	bEndingPlay = true;
	if (QueuedInitialMeshResult.IsValid())
	{
		QueuedInitialMeshResult.Reset();
		--GActiveDigMeshJobs;
		bMeshJobRunning = false;
	}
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
	if (bContinuousMine && bDeferInitialMesh) { return; }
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
			ADigVolume* Volume = WeakThis.Get();
			if (!Volume || Volume->bEndingPlay) { --GActiveDigMeshJobs; return; }
			if (Volume->bContinuousMine && Volume->MineRevision > 0 && !Volume->bClientMeshBuilt && Version == Volume->MeshRequestedVersion)
			{
				// Retain the worker slot until submission, bounding both pending CPU work and result memory.
				Volume->QueuedInitialMeshResult = Result;
				Volume->QueuedInitialMeshVersion = Version;
				Volume->SetActorTickEnabled(true);
				return;
			}
			--GActiveDigMeshJobs;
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
	const bool bInitialContinuousBuild = bContinuousMine && !bClientMeshBuilt;
	if (!bContinuousMine || Result.Mesh.TriangleCount() > 0 || MeshComp->IsRegistered()) { EnsureDynamicMeshComponent(); }
	MeshAppliedVersion = Version;
	bClientMeshBuilt = true;
	bClientPhysicsReady = false;
	bPendingClientMeshRebuild = false;
	SetActorTickEnabled(false);
	if (bContinuousMine)
	{
		bPrunedFragments = Result.bPruned;
		DisplayedGold = MoveTemp(Result.ExposedGold);
		OwnedGoldBodies = MoveTemp(Result.GoldBodies);
		if (Result.GoldMesh.TriangleCount() > 0)
		{
			if (!GoldMeshComp)
			{
				GoldMeshComp = NewObject<UDynamicMeshComponent>(this);
				GoldMeshComp->SetupAttachment(SceneRoot);
				GoldMeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				GoldMeshComp->SetGenerateOverlapEvents(false);
				GoldMeshComp->SetCanEverAffectNavigation(false);
				GoldMeshComp->SetDeferredCollisionUpdatesEnabled(true, false);
				GoldMeshComp->SetTangentsType(EDynamicMeshComponentTangentsMode::AutoCalculated);
				GoldMeshComp->RegisterComponent();
			}
			GoldMeshComp->SetMesh(MoveTemp(Result.GoldMesh));
			GoldMeshComp->SetMaterial(0, StudyGold::GetMaterial(GoldCrystalMaterialParent));
			GoldMeshComp->SetVisibility(true);
		}
		else if (GoldMeshComp)
		{
			GoldMeshComp->DestroyComponent();
			GoldMeshComp = nullptr;
		}
	}
	if (Result.Mesh.TriangleCount() == 0)
	{
		if (bContinuousMine)
		{
			// A solid interior chunk has NO isosurface yet, but may be mined later.
			if (MeshComp->IsRegistered())
			{
				MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				MeshComp->SetMesh(MoveTemp(Result.Mesh));
				MeshComp->SetVisibility(false);
			}
			bDepleted = false;
			bClientPhysicsReady = true;
			return;
		}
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
	if (Result.bPruned && !bContinuousMine) { PublishPruneState(false); }
	bClientMeshBuilt = true;
	if (bAsync)
	{
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().SetTimer(PhysicsTimerHandle, this, &ADigVolume::FlushPhysics, bInitialContinuousBuild ? 0.01f : 0.35f, false);
		}
	}
	UE_LOG(LogDig, Verbose, TEXT("[DigAsync] mesh compute=%.2fms commit=%.2fms holes=%d version=%llu"),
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
	if (bUsingBakedBaseline || bDepleted || !MeshComp || !MeshComp->IsRegistered() || bEndingPlay || bCollisionCookInFlight ||
		MeshAppliedVersion != MeshRequestedVersion) { return; }
	if (bContinuousMine && !MeshComp->IsVisible()) { return; }
	const bool bSharedInitialCook = bContinuousMine && MineRevision > 0 && DigHoles.IsEmpty() && GetWorld() && GetWorld()->IsGameWorld();
	if (bSharedInitialCook && !GInitialCollisionSubmitBudget.CanSpend(4, .0015))
	{
		PhysicsTimerHandle = GetWorld()->GetTimerManager().SetTimerForNextTick(this, &ADigVolume::FlushPhysics);
		return;
	}
	const double BudgetStarted = FPlatformTime::Seconds();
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
	if (bSharedInitialCook) { GInitialCollisionSubmitBudget.Record(BudgetStarted); }
	if (!bAsync)
	{
		bCollisionCookFailed = false;
		MarkCollisionReady(CollisionCookingVersion);
	}
	UE_LOG(LogDig, Verbose, TEXT("[DigAsync] collision submit=%.2fms async=%d version=%llu"),
		(FPlatformTime::Seconds() - Started) * 1000.0, bAsync ? 1 : 0,
		static_cast<unsigned long long>(CollisionCookingVersion));
}

void ADigVolume::MarkCollisionReady(uint64 Version)
{
	if (bEndingPlay || bDepleted || bUsingBakedBaseline || !MeshComp) { return; }
	if (bContinuousMine && !MeshComp->IsVisible()) { return; }
	MeshComp->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	if (BakedMeshComp) { BakedMeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision); }
	bClientPhysicsReady = Version == MeshRequestedVersion && Version == MeshAppliedVersion;
}

void ADigVolume::OnCollisionCookFinished(bool bSuccess)
{
	if (bEndingPlay || !bCollisionCookInFlight) { return; }
	bCollisionCookInFlight = false;
	// An older cook may finish after a continuous chunk lost its last surface.
	// Do not re-enable that obsolete body on an empty chunk.
	if (bContinuousMine && !MeshComp->IsVisible())
	{
		MeshComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		return;
	}
	UE_LOG(LogDig, Verbose, TEXT("[DigAsync] collision complete=%.2fms success=%d version=%llu"),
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
	if (Volume.bContinuousMine) { return FBox(FVector(-Volume.SizeCm * .5), FVector(Volume.SizeCm * .5)); }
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
	const double ExpandedR = R + (bContinuousMine ? 3.0 : 0.0);
	return Bounds.ComputeSquaredDistanceToPoint(LocalCenter) <= ExpandedR * ExpandedR;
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

bool ADigVolume::MayOverlapGoldBrush(const FVector& WorldCenter, float RadiusCm) const
{
	if (!bContinuousMine || bEndingPlay) { return false; }
	const FVector MinePoint = WorldCenter - GeneratorOrigin;
	for (const auto& Body : OwnedGoldBodies)
		if (FVector::DistSquared(MinePoint, Body.Center) <= FMath::Square(Body.BoundRadius() + RadiusCm + 3.0)) { return true; }
	return false;
}

bool ADigVolume::TraceGoldSurface(const FVector& Start, const FVector& End,
	double& OutDistance, FVector& OutDigPoint) const
{
	using namespace UE::Geometry;
	if (!bContinuousMine || bDepleted || bEndingPlay || !GoldMeshComp || DisplayedGold.IsEmpty()) { return false; }
	const FTransform Xf = GetActorTransform();
	const FVector A = Xf.InverseTransformPosition(Start), B = Xf.InverseTransformPosition(End);
	const FVector Delta = B - A;
	const double Length = Delta.Size(), WorldLength = FVector::Distance(Start, End);
	if (Length <= UE_SMALL_NUMBER || WorldLength <= UE_SMALL_NUMBER) { return false; }
	const FRay3d Ray(A, Delta / Length);
	const FDigFieldView Field = MakeFieldView(*this);
	double Nearest = Length;
	bool bHit = false;
	GoldMeshComp->GetDynamicMesh()->ProcessMesh([&](const FDynamicMesh3& Mesh)
	{
		for (int32 Tid : Mesh.TriangleIndicesItr())
		{
			const FIndex3i Tri = Mesh.GetTriangle(Tid);
			FIntrRay3Triangle3d Query(Ray, FTriangle3d(Mesh.GetVertex(Tri.A), Mesh.GetVertex(Tri.B), Mesh.GetVertex(Tri.C)));
			if (!Query.Find() || Query.RayParameter < 0.0 || Query.RayParameter > Nearest) { continue; }
			const FVector P = A + Delta * (Query.RayParameter / Length);
			if (Field.EvalSDF(P) < -1.5) { continue; }
			bool bStillPresent = false;
			for (const auto& E : DisplayedGold)
			{
				if (RemainingGoldDistance(Field, E.Nugget, P) <= 1.6) { bStillPresent = true; break; }
			}
			if (!bStillPresent) { continue; }
			Nearest = Query.RayParameter;
			OutDigPoint = Xf.TransformPosition(P);
			bHit = true;
		}
	});
	if (bHit) { OutDistance = Nearest / Length * WorldLength; }
	return bHit;
}

void ADigVolume::CollectMineableGold(const FVector& WorldLocation, float RadiusCm,
	TArray<StudyProceduralMine::FGoldNugget>& Out) const
{
	if (!bContinuousMine || !HasAuthority() || bDepleted || bEndingPlay || DisplayedGold.IsEmpty()) { return; }
	if (!MayOverlapGoldBrush(WorldLocation, RadiusCm)) { return; }
	const FDigFieldView Field = MakeFieldView(*this);
	const FVector LocalPos = Field.CachedToWorld.InverseTransformPosition(WorldLocation);
	for (const auto& Gold : DisplayedGold)
	{
		for (const FVector& P : Gold.SurfaceSamples)
		{
			if (FVector::DistSquared(LocalPos, P) >= FMath::Square(double(RadiusCm))) { continue; }
			if (RemainingGoldDistance(Field, Gold.Nugget, P) <= 1.6 && Field.EvalSDF(P) >= -2.0)
			{
				Out.Add(Gold.Nugget);
				break;
			}
		}
	}
}

float ADigVolume::CarveAt(const FVector& WorldLocation, float RadiusCm, float* OutOreVolume,
	const TArray<StudyProceduralMine::FGoldNugget>* ExposedGoldBeforeDig)
{
	if (OutOreVolume) { *OutOreVolume = 0.f; }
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
	if (bContinuousMine)
	{
		const bool bRockBrush = MayOverlapDigSphere(WorldLocation, RadiusCm);
		const bool bGoldBrush = MayOverlapGoldBrush(WorldLocation, RadiusCm);
		if (!bRockBrush && !bGoldBrush) { return 0.f; }
		const FDigFieldView Field = MakeFieldView(*this);
		const double RadiusSq = FMath::Square(double(RadiusCm));
		const FVector Low = LocalPos - FVector(RadiusCm), High = LocalPos + FVector(RadiusCm);
		TArray<StudyProceduralMine::FGoldNugget> LocalExposed;
		if (!ExposedGoldBeforeDig)
		{
			CollectMineableGold(WorldLocation, RadiusCm, LocalExposed);
			ExposedGoldBeforeDig = &LocalExposed;
		}
		FDigHole Hole; Hole.Center = LocalPos; Hole.RadiusCm = RadiusCm;
		TArray<const StudyProceduralMine::FGoldNugget*> NearbyBodies;
		if (bGoldBrush)
		{
			const FVector MinePos = Field.MinePoint(LocalPos);
			for (const auto& Body : OwnedGoldBodies)
			{
				if (FVector::DistSquared(MinePos, Body.Center) > FMath::Square(Body.BoundRadius() + RadiusCm + 3.0)) { continue; }
				NearbyBodies.Add(&Body);
				if (ExposedGoldBeforeDig->ContainsByPredicate([&](const auto& E) { return E.Seed == Body.Seed; })) { Hole.GoldSeeds.AddUnique(Body.Seed); }
			}
		}
		bool bOldRockCut = false;
		for (const FDigHole& Existing : DigHoles)
		{
			if (FVector::Distance(Existing.Center, LocalPos) + RadiusCm <= Existing.RadiusCm)
			{ bOldRockCut = true; break; }
		}
		if (bOldRockCut && Hole.GoldSeeds.IsEmpty()) { return 0.f; }
		// Rock volume is sampled on the original disjoint chunk lattice.
		constexpr double RockStep = 6.25;
		int32 Solid = 0;
		if (bRockBrush && !bOldRockCut)
		{
			const double H = SizeCm * .5;
			const int32 Count = FMath::RoundToInt(SizeCm / RockStep);
			const auto Cell = [H, Count](double X) { return FMath::Clamp(FMath::FloorToInt((X + H) / RockStep), 0, Count - 1); };
			for (int32 Z = Cell(Low.Z); Z <= Cell(High.Z); ++Z)
			for (int32 Y = Cell(Low.Y); Y <= Cell(High.Y); ++Y)
			for (int32 X = Cell(Low.X); X <= Cell(High.X); ++X)
			{
				const FVector P = FVector(X + .5, Y + .5, Z + .5) * RockStep - FVector(H);
				if (FVector::DistSquared(P, LocalPos) < RadiusSq && Field.EvalSDF(P) < 0.0) { ++Solid; }
			}
		}
		// The gold volume belongs to its pocket owner, not the surrounding rock
		// chunk. It may therefore be collected even after the sandstone is gone.
		constexpr double GoldStep = 3.125;
		int32 Gold = 0;
		if (!Hole.GoldSeeds.IsEmpty())
		{
			const auto Cell = [](double X) { return FMath::FloorToInt(X / GoldStep); };
			for (int32 Z = Cell(Low.Z); Z <= Cell(High.Z); ++Z)
			for (int32 Y = Cell(Low.Y); Y <= Cell(High.Y); ++Y)
			for (int32 X = Cell(Low.X); X <= Cell(High.X); ++X)
			{
				const FVector P = FVector(X + .5, Y + .5, Z + .5) * GoldStep;
				if (FVector::DistSquared(P, LocalPos) >= RadiusSq) { continue; }
				bool bRemoved = false, bSurvives = false;
				for (const auto* Body : NearbyBodies)
				{
					if (RemainingGoldDistance(Field, *Body, P) >= 0.0) { continue; }
					if (Hole.GoldSeeds.Contains(Body->Seed)) { bRemoved = true; }
					else { bSurvives = true; break; }
				}
				if (bRemoved && !bSurvives) { ++Gold; }
			}
		}
		// Even a rock-only swing changes which faces of a stored pocket are
		// exposed; keep it in the owner's history without cutting hidden ore.
		DigHoles.Add(MoveTemp(Hole));
		RequestMeshRebuild();
		ForceNetUpdate();
		const float OreVolume = Gold * GoldStep * GoldStep * GoldStep;
		if (OutOreVolume) { *OutOreVolume = OreVolume; }
		return FMath::Max(Solid * RockStep * RockStep * RockStep, double(OreVolume));
	}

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
	// Direct (non-ray) callers still need a direction derived from the actual surface.
	const FTransform Transform = GetActorTransform();
	const FVector P = Transform.InverseTransformPosition(WorldLocation);
	const FDigFieldView Field = MakeFieldView(*this);
	const FVector LocalNormal(Field.EvalSDF(P + FVector(2,0,0)) - Field.EvalSDF(P - FVector(2,0,0)),
		Field.EvalSDF(P + FVector(0,2,0)) - Field.EvalSDF(P - FVector(0,2,0)),
		Field.EvalSDF(P + FVector(0,0,2)) - Field.EvalSDF(P - FVector(0,0,2)));
	const FVector AirPoint = WorldLocation + Transform.TransformVectorNoScale(LocalNormal.GetSafeNormal()).GetSafeNormal() * 230.0;
	float OreVolume = 0.f;
	const float Removed = CarveAt(WorldLocation, RadiusCm, &OreVolume);
	if (bSpawnDrop && Removed > 0.f)
	{
		SpawnDropForRemovedVolume(
			Removed,
			static_cast<float>(SphereVolumeCm3(static_cast<double>(RadiusCm))),
			WorldLocation, bContinuousMine ? OreVolume : -1.f, AirPoint);
	}
}

namespace
{
	// Actual collision clearance, independent of whether a newer cook is pending.
	bool IsMiningDropCollisionClear(const ADropItem& Drop, const FVector& Center, float Radius)
	{
		UWorld* World = Drop.GetWorld();
		if (!World) { return false; }
		FCollisionQueryParams Params(SCENE_QUERY_STAT(MiningDropClearance), false, &Drop);
		FCollisionResponseParams Response;
		Response.CollisionResponse.SetResponse(ECC_Pawn, ECR_Ignore);
		Response.CollisionResponse.SetResponse(ECC_Camera, ECR_Ignore);
		return !World->OverlapBlockingTestByChannel(Center, FQuat::Identity, ECC_PhysicsBody,
			FCollisionShape::MakeSphere(Radius), Params, Response);
	}

	bool TryPlaceContinuousMiningDrop(const ADigVolume& Source, ADropItem& Drop, const FVector& Hit, const FVector& AirPoint, bool bRetry)
	{
		UPrimitiveComponent* DropBody = Drop.GetDropPhysicsComponent();
		if (!DropBody) { return false; }
		DropBody->UpdateBounds();
		const float Radius = FMath::Max(4.f, float(DropBody->Bounds.SphereRadius) + 2.f);
		const FVector CenterOffset = DropBody->Bounds.Origin - Drop.GetActorLocation();
		FVector Dir = (AirPoint - Hit).GetSafeNormal();
		if (Dir.IsNearlyZero()) { Dir = FVector::UpVector; }
		const StudyProceduralMine::FLayout Layout(Source.ProceduralSeed, Source.ProceduralScale);
		const double LocalReach = FMath::Max(75.0, double(Radius) + 35.0);
		const double Reach = FMath::Max(LocalReach, FVector::Distance(Hit, AirPoint));
		TArray<ADigVolume*> NearChunks;
		TArray<FDigHole> WorldHoles;
		FBox Search(Hit - FVector(LocalReach + Radius), Hit + FVector(LocalReach + Radius));
		Search += AirPoint;
		ADigVolume::QueryContinuousChunks(Source.GetWorld(), Search.ExpandBy(Radius), NearChunks);
		for (const ADigVolume* V : NearChunks)
		{
			if (!V || V->ProceduralSeed != Source.ProceduralSeed || !V->GeneratorOrigin.Equals(Source.GeneratorOrigin)) { continue; }
			for (const FDigHole& Hole : V->DigHoles)
			{
				const FVector Center = V->GetActorTransform().TransformPosition(Hole.Center);
				if (Search.ExpandBy(Hole.RadiusCm).IsInsideOrOn(Center))
				{
					FDigHole WorldHole = Hole;
					WorldHole.Center = Center;
					WorldHoles.Add(WorldHole);
				}
			}
		}
		const auto InAir = [&](const FVector& P)
		{
			if (Layout.RockDistance(P - Source.GeneratorOrigin) > 0.0) { return true; }
			for (const FDigHole& Hole : WorldHoles)
				if (FVector::DistSquared(P,Hole.Center) < FMath::Square(Hole.RadiusCm)) { return true; }
			return false;
		};
		TOptional<FVector> FirstAirCenter;
		TOptional<FVector> FirstOpenCenter;
		TOptional<FVector> ReadyCenter;
		const auto TryCandidate = [&](const FVector& Center)
		{
			if (!InAir(Center)) { return false; }
			if (!FirstOpenCenter.IsSet()) { FirstOpenCenter = Center; }
			for (int32 Z = -1; Z <= 1; ++Z)
			for (int32 Y = -1; Y <= 1; ++Y)
			for (int32 X = -1; X <= 1; ++X)
			{
				const FVector D(X,Y,Z);
				if (!D.IsNearlyZero() && !InAir(Center + D.GetSafeNormal() * Radius)) { return false; }
			}
			if (!FirstAirCenter.IsSet()) { FirstAirCenter = Center; }
			if (!IsMiningDropCollisionClear(Drop, Center, Radius)) { return false; }
			ReadyCenter = Center;
			return true;
		};
		// Restore the hit-relative 12 cm starting offset. A small upward or oblique
		// adjustment handles floor strikes and grazing angles without moving to the player.
		const FVector P = Hit - Source.GeneratorOrigin;
		const auto Field = [&](const FVector& Q) { return Layout.RockDistance(Q); };
		const FVector Normal = FVector(Field(P+FVector(3,0,0))-Field(P-FVector(3,0,0)),
			Field(P+FVector(0,3,0))-Field(P-FVector(0,3,0)),
			Field(P+FVector(0,0,3))-Field(P-FVector(0,0,3))).GetSafeNormal();
		const FVector Directions[] = { Dir, (Dir + FVector::UpVector).GetSafeNormal(), Normal,
			(Normal + FVector::UpVector).GetSafeNormal(), FVector::UpVector };
		// Use the actual procedural physics root. If the new terrain collision
		// is ready, release the drop at its existing position without moving it.
		if (bRetry && IsMiningDropCollisionClear(Drop, DropBody->Bounds.Origin, Radius))
		{
			TryCandidate(DropBody->Bounds.Origin);
		}
		for (double Distance = 12.0; Distance <= LocalReach && !ReadyCenter.IsSet(); Distance += 8.0)
		{
			for (const FVector& Direction : Directions)
			{
				if (!Direction.IsNearlyZero() && TryCandidate(Hit + Direction * Distance)) { break; }
			}
			// Prefer a nearby visible item over relocating it significantly just because
			// the physics mesh still reflects the pre-dig surface.
			if (!bRetry && FirstAirCenter.IsSet() && Distance > FVector::Distance(Hit, FirstAirCenter.GetValue()) + 16.0) { break; }
		}
		// Only investigate farther along the cleared mining ray if no local cavity
		// could fit the rock at all. Never search around or behind the player.
		if (!ReadyCenter.IsSet() && (bRetry || !FirstAirCenter.IsSet()))
		{
			for (double Distance = LocalReach + 8.0; Distance <= Reach; Distance += 8.0)
				if (TryCandidate(Hit + Dir * Distance) || (!bRetry && FirstAirCenter.IsSet())) { break; }
			if (!ReadyCenter.IsSet() && (bRetry || !FirstAirCenter.IsSet())) { TryCandidate(AirPoint); }
		}
		// Another nugget or a ledge may occupy the entire original ray. As a last
		// resort check small lateral offsets in the local cavity, not a new spawn.
		if (bRetry && !ReadyCenter.IsSet())
		{
			FVector Side, Vertical;
			Dir.FindBestAxisVectors(Side, Vertical);
			for (double Distance = 20.0; Distance <= LocalReach && !ReadyCenter.IsSet(); Distance += 20.0)
			{
				const FVector Base = Hit + Dir * Distance;
				const double Offset = Radius + 4.0;
				for (const FVector& Axis : {Side, -Side, Vertical, -Vertical})
				{
					if (TryCandidate(Base + Axis * Offset)) { break; }
				}
			}
		}
		if (ReadyCenter.IsSet())
		{
			Drop.SetActorLocation(ReadyCenter.GetValue() - CenterOffset, false, nullptr, ETeleportType::TeleportPhysics);
			Drop.ActivateDropPhysics(Dir);
			return true;
		}
		if (!bRetry)
		{
			const FVector Center = FirstAirCenter.Get(FirstOpenCenter.Get(Hit + Dir * 12.0));
			Drop.SetActorLocation(Center - CenterOffset, false, nullptr, ETeleportType::TeleportPhysics);
		}
		return false;
	}

	void PlaceContinuousMiningDrop(ADigVolume& Source, ADropItem& Drop, const FVector& Hit, const FVector& AirPoint)
	{
		if (TryPlaceContinuousMiningDrop(Source, Drop, Hit, AirPoint, false)) { return; }
		// Show the same pickup immediately. Recheck the current position and
		// search nearby cleared air if the old collision never clears that spot.
		Drop.ShowPendingDrop();
		const TWeakObjectPtr<ADropItem> Pending(&Drop);
		const TWeakObjectPtr<ADigVolume> SourceChunk(&Source);
		Drop.RetryPlacementUntilReady([Pending, SourceChunk, Hit, AirPoint]()
		{
			ADropItem* Item = Pending.Get();
			if (!Item) { return true; }
			const ADigVolume* Chunk = SourceChunk.Get();
			if (!Chunk) { return true; }
			return TryPlaceContinuousMiningDrop(*Chunk, *Item, Hit, AirPoint, true);
		});
	}
}

void ADigVolume::SpawnDropForRemovedVolume(float RemovedVolumeIn, float SphereVolumeIn, const FVector& WorldLocation, float OreVolumeCm3, TOptional<FVector> AirPoint)
{
	// Procedural rock only rewards actual newly removed gold-bearing material.
	if (!HasAuthority() || (bContinuousMine && OreVolumeCm3 <= 0.f))
	{
		return;
	}

	const double RemovedVolume = RemovedVolumeIn;
	const double SphereVolume = SphereVolumeIn;

	// 旧矿按岩石体积比例分档；程序化金块在 InitDrop 里按挖下的金矿体积计量。
	EDropSize Size = ClassifyDropSize(RemovedVolume, SphereVolume);
	if (bContinuousMine && OreVolumeCm3 > 0.f && Size == EDropSize::None) { Size = EDropSize::Small; }
	const double Ratio = (SphereVolume > 0.0) ? (RemovedVolume / SphereVolume) : 0.0;

	const TCHAR* SizeName = TEXT("不掉（碎屑）");
	double WeightKg = 0.0;
	if (!bContinuousMine)
	{
		switch (Size)
		{
		case EDropSize::Small:  SizeName = TEXT("小块"); WeightKg = 0.3; break;
		case EDropSize::Medium: SizeName = TEXT("中块"); WeightKg = 1.0; break;
		case EDropSize::Large:  SizeName = TEXT("大块"); WeightKg = 2.5; break;
		default:                                             break;
		}
	}

	// 旧版矿块按掉落档位掷骰。程序化黄金的产出来自实际切下的矿体。
	float Grade = 0.0f;
	const bool bIsOre = bContinuousMine || (Size != EDropSize::None && FMath::FRand() < OreChance);
	if (!bContinuousMine && bIsOre)
	{
		Grade = MinGrade + (MaxGrade - MinGrade) * FMath::Pow(FMath::FRand(), GradeSkew);
	}

	if (!bContinuousMine)
	{
		UE_LOG(LogDig, Warning,
			TEXT("[Drop] 实心比=%.0f%% 挖掉=%.0f/%.0f cm³ → %s | 重量=%.2f kg | %s | 位置=%.1f,%.1f,%.1f"),
			Ratio * 100.0, RemovedVolume, SphereVolume, SizeName, WeightKg,
			Size == EDropSize::None ? TEXT("-") : (bIsOre ? TEXT("矿石") : TEXT("废石")),
			WorldLocation.X, WorldLocation.Y, WorldLocation.Z);
	}

	// ④ 生成实物（由调用方决定要不要掉 —— 一次挥击只掉一块）
	if (Size != EDropSize::None && DropItemClass)
	{
		if (UWorld* World = GetWorld())
		{
			// 沿"从石头中心指向挖点"的方向往外挪一点，避免生成在岩石内部
			const FVector Outward = (WorldLocation - GetActorLocation()).GetSafeNormal();
			const FVector SafeSide = AirPoint.Get(WorldLocation + Outward * 230.0);
			const FVector SpawnLoc = WorldLocation + (bContinuousMine ? (SafeSide - WorldLocation).GetSafeNormal() : Outward) * 12.0;

			FActorSpawnParameters SpawnParams;
			SpawnParams.OverrideLevel = GetLevel();
			SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

			UClass* SpawnClass = bContinuousMine ? AStudyProceduralGoldDrop::StaticClass() : DropItemClass.Get();
			if (ADropItem* Drop = World->SpawnActor<ADropItem>(
				SpawnClass, SpawnLoc, FRotator::ZeroRotator, SpawnParams))
			{
				// 目标尺寸（最长边，厘米）。三个值都能在石头 Actor 的细节面板里调
				const float TargetSizeCm =
					(Size == EDropSize::Small)  ? DropSizeSmallCm :
					(Size == EDropSize::Medium) ? DropSizeMediumCm : DropSizeLargeCm;

				// 外观按"是不是矿"分：矿石偏暖，废石纯灰（DESIGN-dig §9.4）
				UMaterialInterface* DropMat = bIsOre ? OreMaterial : RubbleMaterial;

				const float LegacyGoldGrams = bContinuousMine ? 0.f : static_cast<float>(WeightKg) * Grade * GramsPerKgOre * RockMultiplier;

				Drop->InitDrop(WeightKg, Grade, TargetSizeCm, DropMat, LegacyGoldGrams, bContinuousMine,
					bContinuousMine ? OreVolumeCm3 : 0.f, StudyMineLevel::GoldDropMaxGrams(MineIndex));
				if (bContinuousMine)
				{
					PlaceContinuousMiningDrop(*this, *Drop, WorldLocation, SafeSide);
					UE_LOG(LogDig, Warning,
						TEXT("[Drop] 金矿体积=%.1f cm³ | 重量=%.3f kg | 黄金=%.4f g"),
						OreVolumeCm3, Drop->WeightKg, Drop->GoldGrams);
				}

				// Continuous mining contact is played once by the character, including on remote peers.
				// Keep the legacy stand-alone block drop spatial, never a host-only global sound.
				if (!bContinuousMine && GetNetMode() == NM_Standalone)
				{
					StudyFoley::PlayWorld(this, EStudyFoley::Rubble, Drop->GetActorLocation(), 0.38f);
				}

				UE_LOG(LogDig, Warning, TEXT("[Drop] 已生成 %s（%.3f kg，%s，值 %.4f g）"),
					*GetNameSafe(Drop), Drop->WeightKg,
					bIsOre ? TEXT("矿石") : TEXT("废石"), Drop->GoldGrams);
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

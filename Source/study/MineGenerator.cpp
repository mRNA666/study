// Fill out your copyright notice in the Description page of Project Settings.


#include "MineGenerator.h"
#include "StudyProceduralMine.h"
#include "MineTemplate.h"
#include "DigVolume.h"
#include "DropItem.h"
#include "LadderActor.h"
#include "UnloadZone.h"
#include "Merchant.h"
#include "Materials/MaterialInterface.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Components/SceneComponent.h"
#include "Components/TextRenderComponent.h"
#include "Net/UnrealNetwork.h"
#include "EngineUtils.h"
#include "Engine/Level.h"
#include "Async/Async.h"
#include "HAL/PlatformTime.h"

namespace
{
	// Every generated actor lives in the same level as its generator, in both standalone Mine1 and streamed Mine1.
	template<class T>
	T* SpawnMineActorDeferred(AMineGenerator* Generator, const FTransform& Transform)
	{
		FActorSpawnParameters Params;
		Params.OverrideLevel = Generator->GetLevel();
		Params.bDeferConstruction = true;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		return Generator->GetWorld()->SpawnActor<T>(T::StaticClass(), Transform, Params);
	}
}

AMineGenerator::AMineGenerator()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	bReplicates = true;
	bAlwaysRelevant = true;

	// 以前矿洞生成器只放在原点，可以没有根组件；现在它要和营地共处一张地图并摆在远处，
	// 没有根组件的话 Actor 的摆放位置不会保存/生效。Root 不影响原有几何生成。
	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SetRootComponent(SceneRoot);

}

void AMineGenerator::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(AMineGenerator, bContinuousMine, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, ProceduralSeed, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, ProceduralScale, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, MineRevision, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, RoomSizeCm, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, BlockSizeCm, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, WallLayers, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, WallThicknessBlocks, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, bAddCeiling, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, bHasStashArea, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, bSpawnStashServices, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, StashPlatformSizeCm, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, StashAlcoveHeightCm, COND_InitialOnly);
	DOREPLIFETIME_CONDITION(AMineGenerator, RockMaterial, COND_InitialOnly);
}

void AMineGenerator::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	++ContinuousPlanVersion;
	bPlanningContinuous = false;
	if (EndPlayReason == EEndPlayReason::Destroyed)
	{
		DestroyGeneratedActors();
	}
	Super::EndPlay(EndPlayReason);
}

void AMineGenerator::BeginPlay()
{
	Super::BeginPlay();

	// 掉落物默认指向蓝图子类（和 DigVolume 用同一个）
	if (!DropItemClass)
	{
		if (UClass* Found = LoadClass<ADropItem>(nullptr, TEXT("/Game/Drop/BP_DropItem.BP_DropItem_C")))
		{
			DropItemClass = Found;
		}
	}

	// 材质：代码生成的 Actor 没法在编辑器里指定，所以这里按内容路径兜底加载。
	// 想换材质就在蓝图子类里覆盖这些属性。
	if (!RockMaterial)
	{
		// 岩层：目前矿洞只做砂岩一种（PRD §2.12 的四档岩层以后再加）
		RockMaterial = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/Game/Rock/Texture/M_Rock_Sanst.M_Rock_Sanst"));
	}
	if (!OreMaterial)
	{
		OreMaterial = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/Game/Rock/Texture/M_Rock_Ore.M_Rock_Ore"));
	}
	if (!RubbleMaterial)
	{
		RubbleMaterial = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/Game/Rock/Texture/M_Rock_Rubble.M_Rock_Rubble"));
	}

	if (!RockMaterial || !OreMaterial || !RubbleMaterial)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[Mine] 材质没加载全：Rock=%d Ore=%d Rubble=%d"),
			RockMaterial ? 1 : 0, OreMaterial ? 1 : 0, RubbleMaterial ? 1 : 0);
	}

	if (bContinuousMine)
	{
		if (HasAuthority()) { BuildContinuousMine(); }
		else { FinishContinuousEntry(); bBuildFinished = true; SetActorTickEnabled(false); }
		return;
	}
	LoadedTemplate = LoadObject<UMineTemplate>(nullptr, UMineTemplate::GetDefaultAssetPath());
	if (LoadedTemplate && LoadedTemplate->Blocks.Num() > 0)
	{
		// 模板矿块只做静态网格组件初始化（不再跑 SDF），单块成本低很多：
		// 提高每帧挂载数量，避免 223 块被 30Hz 服务器节拍拖成近 4 秒加载。
		BlocksPerFrame = FMath::Max(BlocksPerFrame, 8);
	}

	if (HasAuthority())
	{
		// M2：可挖矿块只在服务器生成；ADigVolume 会作为复制 Actor 到客户端，
		// 客户端用复制下来的几何参数 + DigHoles 重建显示网格。
		BuildBlockList();
		if (LoadedTemplate && LoadedTemplate->Blocks.Num() == PendingBlocks.Num())
		{
			for (int32 Index = 0; Index < PendingBlocks.Num(); ++Index)
			{
				PendingBlocks[Index].TemplateMesh = LoadedTemplate->Blocks[Index].Mesh;
			}
			UE_LOG(LogTemp, Log, TEXT("[Mine] 使用预烘焙模板：%s（%d 块，初始矿块不再运行 SDF/MarchingCubes）"),
				*LoadedTemplate->GetPathName(), PendingBlocks.Num());
		}
		else if (LoadedTemplate)
		{
			UE_LOG(LogTemp, Warning, TEXT("[Mine] 模板块数不匹配：当前布局 %d，模板 %d；退回运行时生成"),
				PendingBlocks.Num(), LoadedTemplate->Blocks.Num());
		}
		if (PendingBlocks.Num() <= 0)
		{
			bBuildFinished = true;
		}
	}
	else
	{
		// 客户端不生成矿块，避免各端各挖各的。外围薄板仍在本端按同一坐标生成（纯背景/边界）。
		BuildBlockList(); // Compute the authoritative ladder hole center on clients too.
		PendingBlocks.Reset();
		bBuildFinished = true;
	}
	// Retire the legacy M2 entrance/camp zone on each peer; single-player stays unchanged.
	if (MineRevision > 0)
	{
		for (TActorIterator<AUnloadZone> It(GetWorld()); It; ++It)
		{
			AUnloadZone* Zone = *It;
			const FVector Offset = Zone->GetActorLocation() - GetActorLocation();
			if (Zone->GetActorLocation().Y < 1500.f || (FMath::Abs(Offset.Z) < 250.f && Offset.SizeSquared2D() < FMath::Square(1000.f)))
			{
				Zone->SetActorEnableCollision(false);
				Zone->SetActorHiddenInGame(true);
			}
		}
	}
	BuildStashArea();
	BuildOuterShell();
	bFixturesReady = true;

	UE_LOG(LogTemp, Log, TEXT("[Mine] 准备生成 %d 块（房间 %.0fcm / 块 %.0fcm / 步长 %.0fcm）"),
		PendingBlocks.Num(), RoomSizeCm, BlockSizeCm, BlockSampleStepCm);
}

void AMineGenerator::BuildBlockList()
{
	PendingBlocks.Reset();
	NextBlockIndex = 0;
	HoleCenter = FVector::ZeroVector;
	BuildBlockLayout(
		GetActorLocation(), RoomSizeCm, BlockSizeCm, WallLayers, WallThicknessBlocks,
		bAddCeiling, bHasStashArea, PendingBlocks, &HoleCenter);
}

namespace
{
	int32 MineRing(const FVector& P, const FVector& Origin)
	{
		const FVector D = P - Origin;
		return FMath::RoundToInt(FMath::Max(FMath::Abs(D.X), FMath::Abs(D.Y)) / StudyProceduralMine::ChunkSize);
	}
}

void AMineGenerator::ClearStreamingBarriers()
{
	for (UBoxComponent* Box : StreamingBarriers) { if (IsValid(Box)) { Box->DestroyComponent(); } }
	StreamingBarriers.Reset();
	if (IsValid(EntrySupport)) { EntrySupport->DestroyComponent(); }
	EntrySupport = nullptr;
}

void AMineGenerator::UpdateStreamingBarriers(int32 Ring)
{
	if (GetNetMode() != NM_Standalone || bBuildFinished) { return; }
	const double Edge = (Ring + .5) * StudyProceduralMine::ChunkSize - 45.0;
	while (StreamingBarriers.Num() < 4)
	{
		UBoxComponent* Box = NewObject<UBoxComponent>(this);
		Box->SetupAttachment(SceneRoot);
		Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Box->SetCollisionResponseToAllChannels(ECR_Ignore);
		Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
		Box->SetGenerateOverlapEvents(false);
		Box->SetCanEverAffectNavigation(false);
		Box->RegisterComponent();
		StreamingBarriers.Add(Box);
	}
	for (int32 I = 0; I < 4; ++I)
	{
		const bool bX = I < 2;
		const double Sign = I % 2 ? -1.0 : 1.0;
		UBoxComponent* Box = StreamingBarriers[I];
		Box->SetBoxExtent(bX ? FVector(10, Edge + 10, 1600) : FVector(Edge + 10, 10, 1600));
		Box->SetRelativeLocation(bX ? FVector(Sign * Edge, 0, 0) : FVector(0, Sign * Edge, 0));
		Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	}
}

void AMineGenerator::BuildContinuousMine()
{
	using namespace StudyProceduralMine;
	ProceduralSeed = static_cast<int32>(GetTypeHash(FGuid::NewGuid()));
	ContinuousStartedSeconds = FPlatformTime::Seconds();
	BlockSizeCm = ChunkSize;
	BlockSampleStepCm = SampleSpacing;
	BlockOverlapCm = 0.f;
	PendingBlocks.Reset();
	ContinuousChunks.Reset(); EmptyContinuousChunks.Reset(); PendingContinuousBuilds.Reset();
	NextBlockIndex = ReadyBlockIndex = EntryBlockCount = 0;
	ReadyRing = -1; bBuildFinished = bEntryReady = false; bPlanningContinuous = true;
	ClearStreamingBarriers();
	// Temporary pawn-only floor while the worker is planning the flat entry.
	EntrySupport = NewObject<UBoxComponent>(this);
	EntrySupport->SetupAttachment(SceneRoot);
	EntrySupport->SetBoxExtent(FVector(150,150,10));
	EntrySupport->SetRelativeLocation(FVector(0,0,-10));
	EntrySupport->SetCollisionResponseToAllChannels(ECR_Ignore);
	EntrySupport->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	EntrySupport->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	EntrySupport->SetGenerateOverlapEvents(false);
	EntrySupport->SetCanEverAffectNavigation(false);
	EntrySupport->RegisterComponent();
	const uint32 Version = ++ContinuousPlanVersion;
	const int32 Seed = ProceduralSeed;
	const FVector Origin = GetActorLocation();
	const TWeakObjectPtr<AMineGenerator> Weak(this);
	SetActorTickEnabled(true);
	Async(EAsyncExecution::ThreadPool, [Weak, Version, Seed, Origin]()
	{
		const double Start = FPlatformTime::Seconds();
		const FLayout Base(Seed);
		float Scale = static_cast<float>(FMath::Sqrt(TargetVoidVolumeCm3 / FMath::Max(1.0, Base.EstimateFootprintArea() * 300.0)));
		const double Estimated = FLayout(Seed, Scale).EstimateVoidVolume();
		if (Estimated > 0.0) { Scale *= static_cast<float>(FMath::Sqrt(TargetVoidVolumeCm3 / Estimated)); }
		const FLayout Layout(Seed, Scale);
		TArray<FBlockSpec> Blocks;
		TArray<FLayout::FColumn> Columns;
		const int32 MaxX = FMath::CeilToInt((Layout.Extent.X + 300) / ChunkSize);
		const int32 MaxY = FMath::CeilToInt((Layout.Extent.Y + 300) / ChunkSize);
		for (int32 Y = -MaxY; Y <= MaxY; ++Y)
		for (int32 X = -MaxX; X <= MaxX; ++X)
		{
			const FVector2D XY(X * ChunkSize, Y * ChunkSize);
			if (Layout.PlanarDistance(XY) > 210.0) { continue; }
			Layout.MakeChunkColumns(XY, Columns);
			for (int32 Z = -4; Z <= 5; ++Z)
			{
				const FVector P(XY.X, XY.Y, (Z + .5) * ChunkSize);
				if (!Layout.ChunkHasInnerSurface(P, Columns)) { continue; }
				FBlockSpec Spec; Spec.Location = Origin + P; Blocks.Add(Spec);
			}
		}
		Blocks.Sort([Origin](const FBlockSpec& A, const FBlockSpec& B)
		{
			const int32 RA = MineRing(A.Location, Origin), RB = MineRing(B.Location, Origin);
			return RA != RB ? RA < RB : FVector::DistSquared(A.Location, Origin) < FVector::DistSquared(B.Location, Origin);
		});
		const double Volume = Layout.EstimateVoidVolume() / 1000000.0;
		const double PlanMs = (FPlatformTime::Seconds() - Start) * 1000.0;
		AsyncTask(ENamedThreads::GameThread, [Weak, Version, Scale, Volume, PlanMs, Blocks = MoveTemp(Blocks)]() mutable
		{
			AMineGenerator* Mine = Weak.Get();
			if (!Mine || Mine->ContinuousPlanVersion != Version || !Mine->bPlanningContinuous) { return; }
			Mine->ProceduralScale = Scale;
			Mine->PendingBlocks = MoveTemp(Blocks);
			Mine->bPlanningContinuous = false;
			const FVector Base = Mine->GetActorLocation();
			for (const FBlockSpec& B : Mine->PendingBlocks)
			{
				if (MineRing(B.Location, Base) > 3) { break; }
				++Mine->EntryBlockCount;
			}
			if (Mine->GetNetMode() != NM_Standalone) { Mine->EntryBlockCount = Mine->PendingBlocks.Num(); }
			UE_LOG(LogTemp, Log, TEXT("[NewMine] plan %.0fms, %d inner chunks, entry %d, seed=%d scale=%.2f void=%.0fm3"), PlanMs,
				Mine->PendingBlocks.Num(), Mine->EntryBlockCount, Mine->ProceduralSeed, Scale, Volume);
		});
	});
}

void AMineGenerator::EnsureContinuousChunksForBrush(const FVector& Center, float Radius)
{
	if (!HasAuthority() || !bContinuousMine || !bEntryReady) { return; }
	using namespace StudyProceduralMine;
	const FVector Base = GetActorLocation() + FVector(0, 0, ChunkSize * .5);
	const FVector L = Center - Base;
	const double Reach = Radius + ChunkSize * .5 + 3.0;
	const FIntVector Lo(FMath::CeilToInt((L.X-Reach)/ChunkSize), FMath::CeilToInt((L.Y-Reach)/ChunkSize), FMath::CeilToInt((L.Z-Reach)/ChunkSize));
	const FIntVector Hi(FMath::FloorToInt((L.X+Reach)/ChunkSize), FMath::FloorToInt((L.Y+Reach)/ChunkSize), FMath::FloorToInt((L.Z+Reach)/ChunkSize));
	const FLayout Layout(ProceduralSeed, ProceduralScale);
	for (int32 Z = Lo.Z; Z <= Hi.Z; ++Z)
	for (int32 Y = Lo.Y; Y <= Hi.Y; ++Y)
	for (int32 X = Lo.X; X <= Hi.X; ++X)
	{
		const FIntVector Key(X,Y,Z);
		if (ContinuousChunks.Contains(Key) || EmptyContinuousChunks.Contains(Key)) { continue; }
		FBlockSpec Spec; Spec.Location = Base + FVector(X,Y,Z) * ChunkSize;
		if (!Layout.ChunkHasRock(Spec.Location - GetActorLocation())) { EmptyContinuousChunks.Add(Key); continue; }
		SpawnBlock(Spec, true);
	}
}

void AMineGenerator::BuildBlockLayout(
	const FVector& Base,
	float InRoomSizeCm,
	float InBlockSizeCm,
	int32 InWallLayers,
	int32 InWallThicknessBlocks,
	bool bInAddCeiling,
	bool bInHasStashArea,
	TArray<FBlockSpec>& OutBlocks,
	FVector* OutHoleCenter)
{
	OutBlocks.Reset();

	const float B = FMath::Max(InBlockSizeCm, 10.f);

	// 内部空间占多少格
	const int32 InnerCells = FMath::Max(FMath::FloorToInt(InRoomSizeCm / B), 2);
	// 墙厚几格（最少 1）
	const int32 Thick = FMath::Max(InWallThicknessBlocks, 1);
	// 整个网格 = 内部 + 两侧墙厚
	const int32 NumPerSide = InnerCells + Thick * 2;
	const float Half = (static_cast<float>(NumPerSide) * B) * 0.5f;
	const int32 LayerCount = FMath::Max(InWallLayers, 1);

	// 某个格子离外边界有几格（0 = 最外圈）
	auto RingIndex = [NumPerSide](int32 ix, int32 iy) -> int32
	{
		return FMath::Min(FMath::Min(ix, iy), FMath::Min(NumPerSide - 1 - ix, NumPerSide - 1 - iy));
	};

	// ---- 底面：每块的中心在 z = -B/2，所以顶面正好在 z = 0 ----
	for (int32 ix = 0; ix < NumPerSide; ++ix)
	{
		for (int32 iy = 0; iy < NumPerSide; ++iy)
		{
			const float X = -Half + B * 0.5f + ix * B;
			const float Y = -Half + B * 0.5f + iy * B;

			FBlockSpec Spec;
			Spec.Location = Base + FVector(X, Y, -B * 0.5f);
			Spec.ExposedDir = FVector(0.f, 0.f, 1.f);		// 地板：朝上
			OutBlocks.Add(Spec);
		}
	}

	// ---- 四面墙：从最外圈往里数 Thick 圈 ----
	for (int32 Layer = 0; Layer < LayerCount; ++Layer)
	{
		const float Z = B * 0.5f + Layer * B;
		for (int32 ix = 0; ix < NumPerSide; ++ix)
		{
			for (int32 iy = 0; iy < NumPerSide; ++iy)
			{
				if (RingIndex(ix, iy) >= Thick)
				{
					continue;	// 这格已经在内部空间里，不是墙
				}

				const float X = -Half + B * 0.5f + ix * B;
				const float Y = -Half + B * 0.5f + iy * B;

				// 暴露方向 = 朝向房间内侧的那一面
				// （厚的几圈里，暴露方向由“离哪边最近”决定；内圈贴不到空腔，
				//   但保留同一个规则，让它和外面那圈一致，挖起来不会突兀）
				FVector Dir;
				if (ix <= iy && ix <= NumPerSide - 1 - ix && ix <= NumPerSide - 1 - iy) { Dir = FVector(1.f, 0.f, 0.f); }
				else if (iy <= NumPerSide - 1 - ix && iy <= NumPerSide - 1 - iy) { Dir = FVector(0.f, 1.f, 0.f); }
				else if (NumPerSide - 1 - ix <= NumPerSide - 1 - iy) { Dir = FVector(-1.f, 0.f, 0.f); }
				else { Dir = FVector(0.f, -1.f, 0.f); }

				FBlockSpec Spec;
				Spec.Location = Base + FVector(X, Y, Z);
				Spec.ExposedDir = Dir;
				OutBlocks.Add(Spec);
			}
		}
	}

	// ---- 顶面：铺满整个网格（中间留一格给梯子） ----
	if (bInAddCeiling)
	{
		const float Z = B * 0.5f + LayerCount * B;
		const int32 HoleIx = bInHasStashArea ? NumPerSide / 2 : -1;
		const int32 HoleIy = HoleIx;

		for (int32 ix = 0; ix < NumPerSide; ++ix)
		{
			for (int32 iy = 0; iy < NumPerSide; ++iy)
			{
				const float X = -Half + B * 0.5f + ix * B;
				const float Y = -Half + B * 0.5f + iy * B;

				// 头顶这一格留给梯子：不铺石头，玩家从这儿爬上去
				if (ix == HoleIx && iy == HoleIy)
				{
					if (OutHoleCenter) { *OutHoleCenter = Base + FVector(X, Y, 0.f); }
					continue;
				}

				FBlockSpec Spec;
				Spec.Location = Base + FVector(X, Y, Z);
				Spec.ExposedDir = FVector(0.f, 0.f, -1.f);		// 天花板：朝下
				OutBlocks.Add(Spec);
			}
		}
	}
}

void AMineGenerator::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!HasAuthority())
	{
		SetActorTickEnabled(false);
		return;
	}
	if (bContinuousMine)
	{
		if (bPlanningContinuous) { return; }
		PendingContinuousBuilds.RemoveAll([](const TWeakObjectPtr<ADigVolume>& V) { return !V.IsValid() || V->IsMeshReadyForMineEntry(); });
		const FVector Origin = GetActorLocation();
		const auto KeyFor = [Origin, this](const FBlockSpec& Spec)
		{
			const FVector Grid = (Spec.Location - Origin - FVector(0,0,BlockSizeCm * .5)) / BlockSizeCm;
			return FIntVector(FMath::RoundToInt(Grid.X), FMath::RoundToInt(Grid.Y), FMath::RoundToInt(Grid.Z));
		};
		const double Start = FPlatformTime::Seconds();
		const int32 Budget = DeltaSeconds > .033f ? 3 : 8;
		for (int32 I = 0; I < Budget && PendingContinuousBuilds.Num() < 24 && NextBlockIndex < PendingBlocks.Num(); ++I)
		{
			const FBlockSpec& Spec = PendingBlocks[NextBlockIndex];
			if (!ContinuousChunks.Contains(KeyFor(Spec)))
			{
				if (ADigVolume* Vol = SpawnBlock(Spec, true)) { PendingContinuousBuilds.Add(Vol); }
				else { break; }
			}
			++NextBlockIndex;
			if (FPlatformTime::Seconds() - Start > .0025) { break; }
		}
		// Once a ring is collision-ready it stays open during later mining edits.
		while (ReadyBlockIndex < NextBlockIndex)
		{
			const auto* Found = ContinuousChunks.Find(KeyFor(PendingBlocks[ReadyBlockIndex]));
			if (!Found || !Found->IsValid() || !Found->Get()->IsMeshReadyForMineEntry()) { break; }
			++ReadyBlockIndex;
		}
		if (ReadyBlockIndex >= PendingBlocks.Num())
		{
			FinishContinuousEntry();
			bBuildFinished = true;
			ClearStreamingBarriers();
			SetActorTickEnabled(false);
			UE_LOG(LogTemp, Log, TEXT("[NewMine] Surface ready in %.2fs, %d active chunks"), FPlatformTime::Seconds() - ContinuousStartedSeconds, ContinuousChunks.Num());
			return;
		}
		if (ReadyBlockIndex >= EntryBlockCount)
		{
			const int32 Ring = MineRing(PendingBlocks[ReadyBlockIndex].Location, Origin) - 1;
			if (!bEntryReady)
			{
				FinishContinuousEntry();
				UE_LOG(LogTemp, Log, TEXT("[NewMine] Entry ready in %.2fs, %d/%d chunks"), FPlatformTime::Seconds() - ContinuousStartedSeconds, ReadyBlockIndex, PendingBlocks.Num());
			}
			if (Ring > ReadyRing) { ReadyRing = Ring; UpdateStreamingBarriers(Ring); }
		}
		return;
	}

	if (NextBlockIndex >= PendingBlocks.Num())
	{
		return;
	}

	const int32 Count = FMath::Max(BlocksPerFrame, 1);
	for (int32 i = 0; i < Count && NextBlockIndex < PendingBlocks.Num(); ++i, ++NextBlockIndex)
	{
		SpawnBlock(PendingBlocks[NextBlockIndex]);
	}

	if (NextBlockIndex >= PendingBlocks.Num())
	{
		bBuildFinished = true;
		UE_LOG(LogTemp, Log, TEXT("[Mine] 生成完毕：%d 块"), PendingBlocks.Num());
		SetActorTickEnabled(false);
	}
}

ADigVolume* AMineGenerator::SpawnBlock(const FBlockSpec& Spec, bool bDeferInitialMesh)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	const FTransform Xf(FRotator::ZeroRotator, Spec.Location);

	// 必须用 SpawnActorDeferred：DigVolume 在 OnConstruction 里就建网格，
	// 如果先 Spawn 再改参数，网格已经按默认值建好了。
	ADigVolume* Vol = SpawnMineActorDeferred<ADigVolume>(this, Xf);
	if (!Vol)
	{
		return nullptr;
	}

	Vol->SizeCm = BlockSizeCm + BlockOverlapCm;
	Vol->SampleStepCm = BlockSampleStepCm;
	Vol->bContinuousMine = bContinuousMine;
	Vol->ProceduralSeed = ProceduralSeed;
	Vol->ProceduralScale = ProceduralScale;
	Vol->bDeferInitialMesh = bDeferInitialMesh;
	if (bContinuousMine)
	{
		Vol->RockMultiplier = 2.5f;
		Vol->DepletedSizeCm = 0.f;
	}

	// 只让朝空腔的那一面起伏，其余五面平整 —— 这样相邻块能严丝合缝贴住
	Vol->bDirectionalNoise = true;
	Vol->NoiseDirection = Spec.ExposedDir;

	Vol->RockMaterial = RockMaterial;
	Vol->DropItemClass = DropItemClass;
	Vol->OreMaterial = OreMaterial;
	Vol->RubbleMaterial = RubbleMaterial;
	Vol->BaselineMesh = Spec.TemplateMesh;
	Vol->GeneratorOrigin = GetActorLocation();
	Vol->MineRevision = MineRevision;
	Vol->bAlwaysRelevant = MineRevision > 0 || bContinuousMine;

	Vol->FinishSpawning(Xf);
	GeneratedActors.Add(Vol);
	if (bContinuousMine)
	{
		const FVector Grid = (Spec.Location - GetActorLocation() - FVector(0,0,BlockSizeCm * .5)) / BlockSizeCm;
		ContinuousChunks.Add(FIntVector(FMath::RoundToInt(Grid.X), FMath::RoundToInt(Grid.Y), FMath::RoundToInt(Grid.Z)), Vol);
		Vol->RegisterContinuousChunk();
		if (bDeferInitialMesh) { Vol->ScheduleInitialMeshBuild(); }
	}
	return Vol;
}

void AMineGenerator::BuildOuterShell()
{
	UWorld* World = GetWorld();
	if (!World || !RockMaterial)
	{
		return;
	}

	UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!CubeMesh)
	{
		return;
	}

	const float B = FMath::Max(BlockSizeCm, 10.f);
	const int32 InnerCells = FMath::Max(FMath::FloorToInt(RoomSizeCm / B), 2);
	const int32 Thick = FMath::Max(WallThicknessBlocks, 1);
	const int32 NumPerSide = InnerCells + Thick * 2;
	const float Half = (static_cast<float>(NumPerSide) * B) * 0.5f;

	const float SlabThick = 50.f;		// 外壳板厚
	const float InnerPad = 5.f;			// 离石头表面留 5cm，避免和块面 z-fighting
	const float CenterOffset = Half + InnerPad + SlabThick * 0.5f;

	const float CeilTop = B * 0.5f + FMath::Max(WallLayers, 1) * B + B * 0.5f;
	const float BottomZ = -B - SlabThick;

	// 头顶有暂存平台时，外壳的顶板要让到平台上方
	const float TopZ = CeilTop + GetStashTopExtra() + SlabThick;
	const float Height = TopZ - BottomZ;
	const float CenterZ = (TopZ + BottomZ) * 0.5f;
	const float Side = 2.f * CenterOffset;

	// 立方体原始边长 100cm → 缩放 = 目标尺寸 / 100
	struct FSlabSpec
	{
		FVector Offset;
		FVector SizeCm;
	};

	TArray<FSlabSpec> Slabs;
	Slabs.Add({ FVector( CenterOffset, 0.f, CenterZ), FVector(SlabThick, Side, Height) });	// +X
	Slabs.Add({ FVector(-CenterOffset, 0.f, CenterZ), FVector(SlabThick, Side, Height) });	// -X
	Slabs.Add({ FVector(0.f,  CenterOffset, CenterZ), FVector(Side, SlabThick, Height) });	// +Y
	Slabs.Add({ FVector(0.f, -CenterOffset, CenterZ), FVector(Side, SlabThick, Height) });	// -Y
	Slabs.Add({ FVector(0.f, 0.f, BottomZ + SlabThick * 0.5f), FVector(Side, Side, SlabThick) });	// 底
	Slabs.Add({ FVector(0.f, 0.f, TopZ - SlabThick * 0.5f), FVector(Side, Side, SlabThick) });		// 顶

	const FVector Base = GetActorLocation();

	for (const FSlabSpec& Spec : Slabs)
	{
		const FTransform Xf(FRotator::ZeroRotator, Base + Spec.Offset, Spec.SizeCm / 100.f);

		AStaticMeshActor* Slab = SpawnMineActorDeferred<AStaticMeshActor>(this, Xf);
		if (!Slab)
		{
			continue;
		}

		if (UStaticMeshComponent* Comp = Slab->GetStaticMeshComponent())
		{
			// 运行时生成的组件必须是 Movable，静态光照在运行时不允许创建
			Comp->SetMobility(EComponentMobility::Movable);
			Comp->SetStaticMesh(CubeMesh);

			// 和矿洞的石头用同一套材质，挖穿时看到的是岩石而不是虚空
			Comp->SetMaterial(0, RockMaterial);
		}

		Slab->FinishSpawning(Xf);
		GeneratedActors.Add(Slab);
	}

	UE_LOG(LogTemp, Log, TEXT("[Mine] 外围空气墙已生成（%d 块，材质=%s）"),
		Slabs.Num(), *GetNameSafe(RockMaterial));
}

float AMineGenerator::GetStashTopExtra() const
{
	// 平台板厚 50 + 平台上方净空
	return bHasStashArea ? (50.f + FMath::Max(StashAlcoveHeightCm, 100.f)) : 0.f;
}

void AMineGenerator::SpawnRockSlab(const FVector& WorldOffset, const FVector& SizeCm)
{
	UWorld* World = GetWorld();
	if (!World || !RockMaterial)
	{
		return;
	}

	UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!CubeMesh)
	{
		return;
	}

	// 立方体原始边长 100cm → 缩放 = 目标尺寸 / 100
	const FTransform Xf(FRotator::ZeroRotator, GetActorLocation() + WorldOffset, SizeCm / 100.f);

	AStaticMeshActor* Slab = SpawnMineActorDeferred<AStaticMeshActor>(this, Xf);
	if (!Slab)
	{
		return;
	}

	if (UStaticMeshComponent* Comp = Slab->GetStaticMeshComponent())
	{
		// 运行时生成的组件必须是 Movable
		Comp->SetMobility(EComponentMobility::Movable);
		Comp->SetStaticMesh(CubeMesh);
		Comp->SetMaterial(0, RockMaterial);
	}

	Slab->FinishSpawning(Xf);
	GeneratedActors.Add(Slab);
}

void AMineGenerator::FinishContinuousEntry()
{
	if (bEntryReady) { return; }
	BuildContinuousEntryServices();
	if (IsValid(EntrySupport)) { EntrySupport->DestroyComponent(); EntrySupport = nullptr; }
	bEntryReady = true;
	bFixturesReady = true;
}

void AMineGenerator::BuildContinuousEntryServices()
{
	if (bContinuousServicesReady) { return; }
	bContinuousServicesReady = true;
	const FVector Origin = GetActorLocation();
	const FTransform GuideXf(FRotator(0, -30, 0), Origin + ContinuousGuideOffset());
	if (AMerchant* Guide = SpawnMineActorDeferred<AMerchant>(this, GuideXf))
	{
		Guide->Kind = EMerchantKind::MineGuide;
		Guide->DisplayName = TEXT("向导");
		Guide->InteractRadiusCm = 130.f;
		Guide->FinishSpawning(GuideXf);
		GeneratedActors.Add(Guide);
	}
	const FTransform StashXf(FRotator::ZeroRotator, Origin + ContinuousStashOffset() + FVector(0, 0, 6));
	if (AUnloadZone* Stash = SpawnMineActorDeferred<AUnloadZone>(this, StashXf))
	{
		Stash->bStashOnly = true;
		Stash->Trigger->SetBoxExtent(FVector(65, 65, 100));
		if (UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")))
		{
			Stash->Marker->SetStaticMesh(Mesh);
			Stash->Marker->SetRelativeScale3D(FVector(1.28, 1.28, .06));
			Stash->Marker->SetRelativeLocation(FVector(0, 0, 5));
			if (OreMaterial) { Stash->Marker->SetMaterial(0, OreMaterial); }
		}
		Stash->FinishSpawning(StashXf);
		UTextRenderComponent* Sign = NewObject<UTextRenderComponent>(Stash);
		Stash->AddInstanceComponent(Sign);
		Sign->SetupAttachment(Stash->GetRootComponent());
		Sign->SetRelativeLocation(FVector(0, 0, 95));
		Sign->SetRelativeRotation(FRotator(0, 45, 0));
		Sign->SetHorizontalAlignment(EHTA_Center);
		Sign->SetWorldSize(20.f);
		Sign->SetTextRenderColor(FColor(255, 211, 100));
		Sign->SetText(FText::FromString(TEXT("GOLD STASH")));
		Sign->RegisterComponent();
		GeneratedActors.Add(Stash);
	}
}

void AMineGenerator::BuildStashArea()
{
	if (!bHasStashArea || !RockMaterial)
	{
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	const float B = FMath::Max(BlockSizeCm, 10.f);
	const float CeilTopZ = (static_cast<float>(FMath::Max(WallLayers, 1)) + 1.f) * B;
	const float PlatformThick = 50.f;
	const float PlatformTopZ = CeilTopZ + PlatformThick;
	const float HalfSize = FMath::Max(StashPlatformSizeCm, B * 2.f) * 0.5f;
	const float WallThick = 40.f;
	const float AlcoveH = FMath::Max(StashAlcoveHeightCm, 100.f);

	// HoleCenter 是世界坐标；换算成相对本 Actor 的偏移
	const FVector Local = HoleCenter - GetActorLocation();

	(void)HalfSize;

	// ---- 梯子脚下 1×1 的岩石小平台 ----
	// 盖住梯子模型底部那圈灰底座，也让梯子看起来是"插在地上"的
	SpawnRockSlab(FVector(Local.X, Local.Y, -10.f), FVector(100.f, 100.f, 20.f));

	// ---- 平台：2m 宽 × 4m 长，从梯子旁边 20cm 处开始铺 ----
	// 爬梯子时人被锁在梯子 -X 侧 55cm（胶囊半径 34 → +X 边界在 -21），
	// 平台近边放到 +20：既不会压头，也不会和梯子撞（梯子 box 到 +12 为止）。
	const float PlatWidth = 200.f;		// Y 方向宽度
	const float PlatDepth = 400.f;		// X 方向长度（远离梯子的方向）
	const float PlatNearX = 16.f;		// 平台近边：梯子碰撞盒到 +12，留 4cm 就不会撞

	const float PlatCenterX = Local.X + PlatNearX + PlatDepth * 0.5f;
	const float PlatCenterY = Local.Y;

	SpawnRockSlab(FVector(PlatCenterX, PlatCenterY, CeilTopZ + PlatformThick * 0.5f),
		FVector(PlatDepth, PlatWidth, PlatformThick));

	// ---- 把整个"梯子通道 + 平台"封成一个房间 ----
	// 墙从天花板顶面（600）一直砌到顶盖（950），所以从梯子往上看到的是石头，不是虚空。
	const float WallBottom = CeilTopZ;					// 600
	const float WallTop = PlatformTopZ + AlcoveH;		// 950
	const float WallH = WallTop - WallBottom;
	const float WallZ = (WallTop + WallBottom) * 0.5f;

	const float RoomMinX = Local.X - 110.f;											// 梯子后方留 1.1 米
	const float RoomMaxX = PlatCenterX + PlatDepth * 0.5f;							// 平台末端
	const float RoomMinY = Local.Y - PlatWidth * 0.5f;								// 和平台同宽，墙贴死在平台边上
	const float RoomMaxY = Local.Y + PlatWidth * 0.5f;
	const float RoomLenX = RoomMaxX - RoomMinX;
	const float RoomLenY = RoomMaxY - RoomMinY;
	const float RoomCenterX = (RoomMinX + RoomMaxX) * 0.5f;
	const float RoomCenterY = (RoomMinY + RoomMaxY) * 0.5f;

	// 三面墙 + 一面远墙（近边 X- 是梯子通道，不能再堵）
	SpawnRockSlab(FVector(RoomMinX - WallThick * 0.5f, RoomCenterY, WallZ),
		FVector(WallThick, RoomLenY + WallThick * 2.f, WallH));
	SpawnRockSlab(FVector(RoomMaxX + WallThick * 0.5f, RoomCenterY, WallZ),
		FVector(WallThick, RoomLenY + WallThick * 2.f, WallH));
	SpawnRockSlab(FVector(RoomCenterX, RoomMinY - WallThick * 0.5f, WallZ),
		FVector(RoomLenX + WallThick * 2.f, WallThick, WallH));
	SpawnRockSlab(FVector(RoomCenterX, RoomMaxY + WallThick * 0.5f, WallZ),
		FVector(RoomLenX + WallThick * 2.f, WallThick, WallH));

	// ---- 顶盖 ----
	SpawnRockSlab(FVector(RoomCenterX, RoomCenterY, WallTop + WallThick * 0.5f),
		FVector(RoomLenX + WallThick * 2.f, RoomLenY + WallThick * 2.f, WallThick));

	// ---- 梯子：上端正好到平台顶面（不再冒出去）----
	{
		// 往 +X（朝平台方向）前移 10cm，让梯子正面贴上平台近边
		const float LadderForwardCm = 10.f;
		const FTransform LadderXf(FRotator::ZeroRotator,
			GetActorLocation() + FVector(Local.X + LadderForwardCm, Local.Y, -15.f));

		ALadderActor* Ladder = SpawnMineActorDeferred<ALadderActor>(this, LadderXf);
		if (Ladder)
		{
			Ladder->Height = PlatformTopZ + 15.f;

			if (UStaticMesh* LadderMesh = LoadObject<UStaticMesh>(nullptr,
				TEXT("/Game/DirtyGold/Art/Props/Mining/SM_Ladder_LOD0.SM_Ladder_LOD0")))
			{
				Ladder->Frame->SetStaticMesh(LadderMesh);
			}

			Ladder->FinishSpawning(LadderXf);
			GeneratedActors.Add(Ladder);
		}
	}

	// ---- 暂存点：平台最里面那个 2×2 的区域 ----
	if (bSpawnStashServices)
	{
		const FTransform StashXf(FRotator::ZeroRotator,
			GetActorLocation() + FVector(PlatCenterX + PlatDepth * 0.5f - 100.f, PlatCenterY, PlatformTopZ + 10.f));

		AUnloadZone* Stash = SpawnMineActorDeferred<AUnloadZone>(this, StashXf);
		if (Stash)
		{
			Stash->bStashOnly = true;

			// 缩到贴合 2×2 的格子，不要伸到平台外面
			if (Stash->Trigger)
			{
				Stash->Trigger->SetBoxExtent(FVector(95.f, 95.f, 110.f));
			}

			Stash->FinishSpawning(StashXf);
			GeneratedActors.Add(Stash);
		}
	}

	// ---- 矿洞向导：站在平台上、后背贴着左侧（-Y）墙，离梯子 1.5 米不挡路 ----
	if (bSpawnStashServices)
	{
		// 平台 Y 范围是 Local.Y ± PlatWidth/2；人形模型进深约 30cm，所以放在 Y-80 处，
		// 后背正好贴上 -Y 那面墙。
		const FTransform GuideXf(FRotator(0.f, 0.f, 0.f),
			GetActorLocation() + FVector(Local.X + 150.f, Local.Y - 80.f, PlatformTopZ));

		AMerchant* Guide = SpawnMineActorDeferred<AMerchant>(this, GuideXf);
		if (Guide)
		{
			Guide->Kind = EMerchantKind::MineGuide;
			Guide->DisplayName = TEXT("矿洞向导");
			// 交互半径缩到 130cm：不要隔着平台就能说话
			Guide->InteractRadiusCm = 130.f;
			Guide->FinishSpawning(GuideXf);
			GeneratedActors.Add(Guide);
		}
	}

	UE_LOG(LogTemp, Log, TEXT("[Mine] 头顶暂存平台已生成（平台 %.0fcm，净空 %.0fcm，洞在 %.0f,%.0f）"),
		StashPlatformSizeCm, AlcoveH, Local.X, Local.Y);
}

float AMineGenerator::GetBuildProgress() const
{
	if (bContinuousMine && !bEntryReady)
	{
		return bPlanningContinuous ? 0.f : FMath::Clamp(float(ReadyBlockIndex) / FMath::Max(1, EntryBlockCount), 0.f, 1.f);
	}
	if (PendingBlocks.Num() <= 0)
	{
		return 1.f;
	}
	const int32 Ready = bContinuousMine ? NextBlockIndex - PendingContinuousBuilds.Num() : NextBlockIndex;
	return FMath::Clamp(static_cast<float>(Ready) / static_cast<float>(PendingBlocks.Num()), 0.f, 1.f);
}

void AMineGenerator::DestroyGeneratedActors()
{
	++ContinuousPlanVersion;
	bPlanningContinuous = false;
	ClearStreamingBarriers();
	// Destroy() 后 Actor 在本帧末尾才真正移除；先清空数组引用，生成器随后被销毁时不再访问它们。
	TArray<TObjectPtr<AActor>> ActorsToDestroy = MoveTemp(GeneratedActors);
	GeneratedActors.Reset();
	for (AActor* Actor : ActorsToDestroy)
	{
		if (IsValid(Actor))
		{
			Actor->Destroy();
		}
	}
	PendingBlocks.Reset();
	ContinuousChunks.Reset(); EmptyContinuousChunks.Reset(); PendingContinuousBuilds.Reset();
	NextBlockIndex = 0;
	bBuildFinished = true;
	SetActorTickEnabled(false);
}

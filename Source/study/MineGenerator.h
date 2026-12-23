// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MineGenerator.generated.h"

class ADigVolume;
class ADropItem;
class UMaterialInterface;
class USceneComponent;
class UMineTemplate;
class UStaticMesh;
class UBoxComponent;

/**
 * 程序生成矿洞。
 *
 * 做法：房间是一个空腔，底面 / 四面墙 / 顶面都铺满可挖的 ADigVolume 块。
 * 玩家挖的就是这些块，挖穿了就是洞。
 *
 * 为什么块是 2 米、采样步长是 10 厘米（而不是 1 米 / 4 厘米）：
 *   DigVolume 的成本 ≈ (边长/步长)²。1m@4cm 一块约 12ms，一个 16×16m 的洞要上百块，
 *   一次生成要好几秒。2m@10cm 一块约 6ms、数量少一半，总成本降到能接受的范围。
 *   代价是挖出来的洞边缘更"方"，但对矿洞这种大表面反而无所谓。
 *
 * 生成是**分帧**的（每帧只生成几块），避免进场卡死。
 */
UCLASS()
class STUDY_API AMineGenerator : public AActor
{
	GENERATED_BODY()

public:
	AMineGenerator();
	// Continuous generator selected by the sandstone mine entry points.
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	bool bContinuousMine = false;
	UPROPERTY(Replicated)
	int32 ProceduralSeed = 0;
	UPROPERTY(Replicated)
	float ProceduralScale = 1.f;
	static FVector ContinuousGuideOffset() { return FVector(-140, 120, 0); }
	static FVector ContinuousStashOffset() { return FVector(-140, -120, 0); }
	void EnsureContinuousChunksForBrush(const FVector& Center, float Radius);
	// 0 = 单人；多人每次实例化时由服务器设置，避免换日时把旧矿块误计为新矿块。
	UPROPERTY(Replicated)
	int32 MineRevision = 0;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	bool AreFixturesReady() const { return bFixturesReady; }

	virtual void Tick(float DeltaSeconds) override;

	/** 根组件只用来保存关卡里摆放的 Actor 变换；矿洞几何仍按它的世界坐标生成。 */
	UPROPERTY(VisibleAnywhere, Category = "Mine")
	TObjectPtr<USceneComponent> SceneRoot;

	// ---------------- 尺寸 ----------------

	/** 矿洞内部边长（cm）。800 = 8 米见方 */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	float RoomSizeCm = 800.f;

	/** 可挖块的边长（cm） */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	float BlockSizeCm = 200.f;

	/**
	 * 块间重叠量（cm）。相邻块中心间距仍是 BlockSizeCm，
	 * 但每块的实际尺寸会加上这个值 —— 让它们互相插进对方身体里。
	 * 这样即使表面还有毫米级的误差，也会被重叠吃掉，看不到缝。
	 */
	UPROPERTY(EditAnywhere, Category = "Mine")
	float BlockOverlapCm = 10.f;

	/** 墙的【垂直】层数（每层 2 米）。2 = 4 米高的活动空间 */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	int32 WallLayers = 2;

	/**
	 * 墙的【水平厚度】，单位是块数（每块 2 米）。
	 * 1 = 只有最外一圈（2 米厚，挖约 45 下就穿到虚空）
	 * 2 = 两圈（4 米厚，约 90 下）
	 * 注意：加厚会把整个房间撑大，块数涨得很快 —— 多一圈，四周都要多一圈块。
	 */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine", meta = (ClampMin = "1"))
	int32 WallThicknessBlocks = 2;

	/** 是否加顶（关掉就是露天矿坑） */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	bool bAddCeiling = true;

	// ---------------- 头顶暂存平台 ----------------

	/** 天花板开一个洞，加梯子 + 平台 + 岩壁 + 矿石暂存点 */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	bool bHasStashArea = true;

	/**
	 * 是否在上层平台生成玩法服务（暂存卸货区 + 矿洞向导）。
	 * 单人和 M2 默认都在同一平台生成这些服务。
	 */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	bool bSpawnStashServices = true;

	/** 暂存平台的边长（cm） */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	float StashPlatformSizeCm = 700.f;

	/** 暂存平台上方的净空高度（cm） */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	float StashAlcoveHeightCm = 300.f;

	// ---------------- 性能 ----------------

	/** 每个块的采样步长（cm）。越大越省、洞越方 */
	UPROPERTY(EditAnywhere, Category = "Mine")
	float BlockSampleStepCm = 10.f;

	/** 每帧最多生成几块 */
	UPROPERTY(EditAnywhere, Category = "Mine")
	int32 BlocksPerFrame = 2;

	// ---------------- 内容 ----------------

	/** 挖出来的石头用什么类生成（留空则只打日志） */
	UPROPERTY(EditAnywhere, Category = "Mine")
	TSubclassOf<ADropItem> DropItemClass;

	/** 墙体材质（三平面岩石） */
	UPROPERTY(EditAnywhere, Replicated, Category = "Mine")
	TObjectPtr<UMaterialInterface> RockMaterial;

	/** 掉落物：矿石 / 废石 */
	UPROPERTY(EditAnywhere, Category = "Mine")
	TObjectPtr<UMaterialInterface> OreMaterial;

	UPROPERTY(EditAnywhere, Category = "Mine")
	TObjectPtr<UMaterialInterface> RubbleMaterial;

	/** 已经生成了多少块 / 总共多少块（蓝图/日志用） */
	UFUNCTION(BlueprintPure, Category = "Mine")
	float GetBuildProgress() const;

	/** 所有块都生成完了吗（HUD 的加载遮罩用它判断什么时候收起来） */
	UFUNCTION(BlueprintPure, Category = "Mine")
	bool IsBuildFinished() const { return bBuildFinished; }
	bool IsEntryReady() const { return bContinuousMine ? bEntryReady && bBuildFinished : bBuildFinished; }

	/** 本矿洞按参数一共会生成多少块矿体（M2 生成前把它复制给客户端用于就绪校验）。 */
	int32 GetTotalBlocks() const { return PendingBlocks.Num(); }
	int32 GetExpectedVolumeCount() const { return bContinuousMine ? FMath::Max(PendingBlocks.Num(), ContinuousChunks.Num()) : PendingBlocks.Num(); }

	/** 一块的摆放信息：相对/世界位置 + 哪一面朝空腔 + 可选预烘焙网格。 */
	struct FBlockSpec
	{
		FVector Location = FVector::ZeroVector;
		FVector ExposedDir = FVector(0.f, 0.f, 1.f);
		UStaticMesh* TemplateMesh = nullptr;
	};

	/**
	 * 唯一的矿洞分块布局算法：运行时生成、离线烘焙模板都调用这里。
	 * @param Base 矿洞原点；返回的 Location 已加上它。
	 * @param OutHoleCenter 可选：输出天花板梯子洞中心（世界坐标）。
	 */
	static void BuildBlockLayout(
		const FVector& Base,
		float InRoomSizeCm,
		float InBlockSizeCm,
		int32 InWallLayers,
		int32 InWallThicknessBlocks,
		bool bInAddCeiling,
		bool bInHasStashArea,
		TArray<FBlockSpec>& OutBlocks,
		FVector* OutHoleCenter = nullptr);

	/**
	 * M2 换日清理：只销毁本生成器生出的矿块 / 外壳 / 平台等，不负责矿洞外的世界 Actor。
	 * 调用后生成器本身由 GameMode 销毁，下一次有人下矿会重新生成一座全新的矿洞。
	 */
	void DestroyGeneratedActors();

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	/** 所有待生成的块 */
	TArray<FBlockSpec> PendingBlocks;
	TMap<FIntVector, TWeakObjectPtr<ADigVolume>> ContinuousChunks;
	TSet<FIntVector> EmptyContinuousChunks;
	TArray<TWeakObjectPtr<ADigVolume>> PendingContinuousBuilds;

	/** 运行时由本生成器生出的矿块、外壳、平台等；换日清理时逐个销毁，避免残留旧洞。 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<AActor>> GeneratedActors;

	/** 离线条目 `/Game/MineTemplates/Sandstone/MineTemplate`；有它时矿块直接取预烘焙静态网格。 */
	UPROPERTY(Transient)
	TObjectPtr<UMineTemplate> LoadedTemplate;

	int32 NextBlockIndex = 0;
	int32 ReadyBlockIndex = 0;
	uint32 ContinuousPlanVersion = 0;
	double ContinuousStartedSeconds = 0.0;
	bool bPlanningContinuous = false, bEntryReady = false;
	UPROPERTY(Transient) TObjectPtr<UBoxComponent> EntrySupport;
	void ClearEntrySupport();

	/** 全部块生成完毕（含"本来就没块"的情况） */
	bool bBuildFinished = false;
	bool bFixturesReady = false;

	/** 把房间拆成一堆块 */
	void BuildBlockList();
	void BuildContinuousMine();
	void BuildContinuousEntryServices();
	void FinishContinuousEntry();
	bool bContinuousServicesReady = false;

	/**
	 * 外围空气墙：6 块薄板把整个矿洞包起来，贴同一套岩石材质。
	 * 作用两个：
	 *   ① 挖穿墙之后看到的是岩石，不是虚空
	 *   ② 挡住玩家，不许跑出矿洞
	 */
	void BuildOuterShell();

	/** 生成一块 */
	ADigVolume* SpawnBlock(const FBlockSpec& Spec, bool bDeferInitialMesh = false);

	/** 头顶暂存平台：平台板 + 四面岩壁 + 梯子 + 暂存点 */
	void BuildStashArea();

	/** 天花板开洞那一格的中心（世界坐标） */
	FVector HoleCenter = FVector::ZeroVector;

	/** 暂存平台占用的额外高度（外壳顶板要让开） */
	float GetStashTopExtra() const;

	/** 造一块贴着岩石材质的薄板（平台、岩壁、外壳都用它） */
	void SpawnRockSlab(const FVector& WorldOffset, const FVector& SizeCm);
};

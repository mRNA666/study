#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "MineTemplate.generated.h"

class UStaticMesh;
class UMaterialInterface;

/** 一块预先烘焙好的矿块：相对矿洞原点的位置、暴露方向和完整基础网格资产。 */
USTRUCT(BlueprintType)
struct FMineTemplateBlock
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	FVector RelativeLocation = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	FVector ExposedDir = FVector(0.f, 0.f, 1.f);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	TObjectPtr<UStaticMesh> Mesh;
};

/**
 * 一种矿洞的共享初始模板。
 *
 * 单人和多人共用同一份：矿洞的初始矿块与碰撞在离线烘焙时算好，
 * 运行时直接生成静态网格；只有被挖过的块才切换成动态网格重建局部。
 */
UCLASS(BlueprintType)
class STUDY_API UMineTemplate : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	int32 Version = 1;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	FString TemplateId = TEXT("Sandstone");

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	float RoomSizeCm = 800.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	float BlockSizeCm = 200.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	float BlockOverlapCm = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	int32 WallLayers = 2;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	int32 WallThicknessBlocks = 2;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	float BlockSampleStepCm = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Mine Template")
	TArray<FMineTemplateBlock> Blocks;

	static const TCHAR* GetDefaultAssetPath()
	{
		return TEXT("/Game/MineTemplates/Sandstone/MineTemplate.MineTemplate");
	}
};

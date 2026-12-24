// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "DropItem.generated.h"

class UStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UDynamicMeshComponent;
class UPrimitiveComponent;

USTRUCT()
struct FProceduralGoldDropVisual
{
	GENERATED_BODY()
	UPROPERTY() int32 Seed = 0;
	UPROPERTY() float VolumeCm3 = 0.f;
};

/** Procedural gold drop size, weight and recoverable gold. */
namespace StudyGoldDropRules
{
	inline float YieldFractionFromOreVolume(float OreVolumeCm3)
	{
		// Rounded quartiles and 95th percentile from existing drop logs, with the
		// full 35 cm brush sphere as the upper endpoint (4/3 * pi * 35^3).
		static constexpr float Volumes[] = {0.f, 3500.f, 19000.f, 38000.f, 52000.f, 179594.38f};
		static constexpr float Fractions[] = {0.f, .25f, .5f, .75f, .95f, 1.f};
		for (int32 Index = 1; Index < UE_ARRAY_COUNT(Volumes); ++Index)
		{
			if (OreVolumeCm3 <= Volumes[Index])
			{
				const float Alpha = FMath::Clamp((OreVolumeCm3 - Volumes[Index - 1])
					/ (Volumes[Index] - Volumes[Index - 1]), 0.f, 1.f);
				return FMath::Lerp(Fractions[Index - 1], Fractions[Index], Alpha);
			}
		}
		return 1.f;
	}

	/** Finished volume used for the drop mesh. */
	inline float VisualVolumeCm3FromOreVolume(float OreVolumeCm3)
	{
		return FMath::Clamp(OreVolumeCm3 * .5f, 125.f, 8000.f);
	}
}

/**
 * 挖下来的一块石头。
 * 由 ADigVolume::DigAt 生成，带着重量和含金系数，等着玩家来捡。
 */
UCLASS()
class STUDY_API ADropItem : public AActor
{
	GENERATED_BODY()

public:
	ADropItem();
	virtual void PostNetInit() override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Drop")
	TObjectPtr<UStaticMeshComponent> MeshComp;

	/** 可用的碎石模型（SM_Rock_A~D 之类）。生成时随机挑一个，所以每块石头长得不一样 */
	UPROPERTY(EditAnywhere, Category = "Drop")
	TArray<TObjectPtr<UStaticMesh>> RockMeshes;

	/** 重量（kg）。程序化黄金按这一镐实际挖掉的金矿体积计算；旧矿石仍按档位。 */
	UPROPERTY(VisibleAnywhere, Replicated, BlueprintReadOnly, Category = "Drop")
	float WeightKg = 0.0f;

	/** 旧版矿石的含金系数。程序化黄金按体积计算克数。 */
	UPROPERTY(VisibleAnywhere, Replicated, BlueprintReadOnly, Category = "Drop")
	float GoldContent = 0.0f;

	/** 这块石头值多少黄金（克）。生成时就算好，卸货时直接累加，避免各处在重复算公式 */
	UPROPERTY(VisibleAnywhere, Replicated, BlueprintReadOnly, Category = "Drop")
	float GoldGrams = 0.0f;

	/** 是不是纯石渣（含金量太低，捡了只占重量） */
	UPROPERTY(VisibleAnywhere, Replicated, BlueprintReadOnly, Category = "Drop")
	bool bIsRubble = false;

	/** 废石多少秒后自动消失（含金矿不受影响，永久留在地上） */
	UPROPERTY(EditAnywhere, Category = "Drop")
	float RubbleLifeSpan = 30.f;

	/**
	 * 这块石头用什么材质。留空则用模型自带的（SM_Rock_A~D 里配的 M_Nat_Stone）。
	 * 正常流程是由 ADigVolume 按"这座矿洞是什么岩层"传进来。
	 */
	UPROPERTY(EditAnywhere, Category = "Drop")
	TObjectPtr<UMaterialInterface> RockMaterial;

	/**
	 * 含金系数 → 档位词（石渣 / 微 / 中 / 富）。
	 *
	 * 为什么不直接报百分比：DESIGN-dig §9.6 —— 保住「挖出来才知道」的赌感；
	 * 报精确数字玩家会去算期望，赌局就变成了算术题。
	 *
	 * 阈值按当前分布标定（不是旧的 2%~20%）：
	 *   石渣：无金    微：1%~3%（约 55%）    中：3%~8%（约 36%）    富：8% 以上（约 10%）
	 */
	UFUNCTION(BlueprintPure, Category = "Drop")
	static FString GoldGradeWord(float InGoldContent);
	FString GetPickupDescription() const;

	/**
	 * 初始化一块掉落的石头。
	 * @param InWeightKg      旧矿石重量（kg）。程序化黄金会按 InOreVolumeCm3 重算
	 * @param InGoldContent   含金系数 0~1
	 * @param TargetSizeCm    目标尺寸（最长边，厘米）。不管源模型多大都会缩放到这个尺寸
	 * @param InMaterial      材质（可选）。传 nullptr 就沿用模型自带的材质
	 * @param InGoldGrams     旧版矿石由 ADigVolume 计算的黄金克数
	 * @param InOreVolumeCm3  实际从岩壁切下的含金矿体积；决定重量、黄金克数，
	 *                        并单独控制外观网格体积（外观的限幅不影响数值）
	 * @param InProceduralGoldMaxGrams 矿种对应的单块程序化掉落黄金上限
	 */
	void InitDrop(float InWeightKg, float InGoldContent, float TargetSizeCm,
		UMaterialInterface* InMaterial = nullptr, float InGoldGrams = 0.0f, bool bDeferLaunch = false,
		float InOreVolumeCm3 = 0.f, float InProceduralGoldMaxGrams = 1.f);
	UPrimitiveComponent* GetDropPhysicsComponent() const;
	void ActivateDropPhysics(const FVector& AirDirection);
	void ShowPendingDrop();
	void RetryPlacementUntilReady(TFunction<bool()> TryPlace);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	FTimerHandle PlacementRetryHandle;
	void ApplyDropCollisionPolicy();

	UFUNCTION()
	void OnRep_DropVisual();

	void ApplyDropVisual();
	void BuildProceduralGoldVisual();

	UPROPERTY(VisibleAnywhere, Category = "Drop")
	TObjectPtr<UDynamicMeshComponent> GoldMeshComp;
	UPROPERTY()
	TObjectPtr<UMaterialInterface> GoldMaterialParent;
	UPROPERTY(ReplicatedUsing = OnRep_DropVisual)
	FProceduralGoldDropVisual GoldVisual;
	FProceduralGoldDropVisual BuiltGoldVisual;

	/** 服务器随机挑的模型 / 材质 / 比例，复制给客户端做一致的外观。 */
	UPROPERTY(ReplicatedUsing = OnRep_DropVisual)
	TObjectPtr<UStaticMesh> VisualMesh;

	UPROPERTY(ReplicatedUsing = OnRep_DropVisual)
	TObjectPtr<UMaterialInterface> VisualMaterial;

	UPROPERTY(ReplicatedUsing = OnRep_DropVisual)
	FVector VisualScale = FVector::OneVector;

	UPROPERTY(ReplicatedUsing = OnRep_DropVisual)
	bool bPendingPhysics = false;
};

// Same pickup actor/data contract as legacy rocks, with a permanent dynamic
// convex root so replicated physics never needs to switch root components.
UCLASS()
class STUDY_API AStudyProceduralGoldDrop : public ADropItem
{
	GENERATED_BODY()
public:
	AStudyProceduralGoldDrop();
};

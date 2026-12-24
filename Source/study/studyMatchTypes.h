// 《脏金》联机对局共用的数据类型。
//
// 这些 USTRUCT 会被 GameState / PlayerState 的复制数组直接携带（整个结构体作为属性值复制，
// USTRUCT 的成员自身不能标 Replicated）。旧的单机 UstudyGameInstance 也暂时使用同一套类型；
// M2 只搬状态归属，还没有把单机玩法逻辑整体搬到服务器上。

#pragma once

#include "CoreMinimal.h"
#include "studyMatchTypes.generated.h"

/** M2 统一共享世界里，玩家目前所在的区域（由服务器写、复制给客户端）。 */
UENUM(BlueprintType)
enum class EStudyPlayerZone : uint8
{
	Camp UMETA(DisplayName = "营地"),
	Mine UMETA(DisplayName = "矿洞")
};

/** M2 轮盘可押的三种颜色（0 号绿，其余 18 红 18 黑）。 */
UENUM(BlueprintType)
enum class EStudyRouletteColor : uint8
{
	Red		UMETA(DisplayName = "红"),
	Black	UMETA(DisplayName = "黑"),
	Green	UMETA(DisplayName = "绿")
};

/** Server chooses an identical physical trajectory for every viewer. */
USTRUCT()
struct FStudyRouletteSpinPlan
{
	GENERATED_BODY()
	UPROPERTY() int32 Number = 0;
	UPROPERTY() float StartYaw = 0.f;
	UPROPERTY() float TotalSpin = 0.f;
	UPROPERTY() float BallStartYaw = 0.f;
	UPROPERTY() float BallSweep = 0.f;
	UPROPERTY() float BallLandingYaw = 0.f;
	UPROPERTY() float LandingLocalYaw = 0.f;
	UPROPERTY() float Duration = 5.f;
};

/** Immutable, authoritative season ledger. All amounts are exact coins, not live estimates. */
USTRUCT(BlueprintType)
struct FStudyFinalStanding
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly, Category="Settlement") int32 SlotIndex = INDEX_NONE;
	UPROPERTY(BlueprintReadOnly, Category="Settlement") FString Name;
	UPROPERTY(BlueprintReadOnly, Category="Settlement") int64 Cash = 0;
	UPROPERTY(BlueprintReadOnly, Category="Settlement") int64 GoldValue = 0;
	UPROPERTY(BlueprintReadOnly, Category="Settlement") int64 CraftValue = 0;
	UPROPERTY(BlueprintReadOnly, Category="Settlement") int64 LoanDebt = 0;
	UPROPERTY(BlueprintReadOnly, Category="Settlement") int64 NetAssets = 0;
	UPROPERTY(BlueprintReadOnly, Category="Settlement") int32 Rank = 0;
	UPROPERTY(BlueprintReadOnly, Category="Settlement") FString Title;
	UPROPERTY(BlueprintReadOnly, Category="Settlement") bool bConnected = true;
};

/** 欧式轮盘号码 -> 颜色；与单人轮盘模型及 AI 共用真实红黑号码表。 */
inline EStudyRouletteColor StudyRouletteColorOf(int32 Number)
{
	if (Number == 0)
	{
		return EStudyRouletteColor::Green;
	}
	switch (Number)
	{
	case 1: case 3: case 5: case 7: case 9: case 12: case 14: case 16: case 18:
	case 19: case 21: case 23: case 25: case 27: case 30: case 32: case 34: case 36:
		return EStudyRouletteColor::Red;
	default:
		return EStudyRouletteColor::Black;
	}
}

inline const TCHAR* StudyRouletteColorName(EStudyRouletteColor Color)
{
	switch (Color)
	{
	case EStudyRouletteColor::Red:	return TEXT("红");
	case EStudyRouletteColor::Black:	return TEXT("黑");
	case EStudyRouletteColor::Green:	return TEXT("绿");
	default:							return TEXT("？");
	}
}

/**
 * 8 个工艺品品类（用现有 8 个模型命名）
 */
enum class EHandicraftCategory : uint8
{
	GoldLock = 0,	// 金锁
	GoldMask,		// 金面具
	GoldEgg,		// 金蛋
	GoldToad,		// 金蟾
	GoldGoblet,		// 金杯
	GoldShield,		// 金盾
	GoldLamp,		// 金灯
	GoldStatue,		// 金像
	Count
};

/** Unified economy action sent from the existing merchant/shelf UI. */
UENUM(BlueprintType)
enum class EStudyTradeAction : uint8
{
	SellGold,
	SellGoldToBuyer,
	BuyCraft,
	AppraiseCraft,
	SellCraftToFence,
	SellCraftToBuyer
};

/** 一件工艺品 */
USTRUCT(BlueprintType)
struct FHandicraftItem
{
	GENERATED_BODY()

	/** 0~7，对应 EHandicraftCategory */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	int32 Category = 0;

	/** 标称金重（g） */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	float NominalGrams = 0.f;

	/** 唯一货架编号（天数+品类）；旧选择不能误买/卖另一件。 */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	int32 ItemId = INDEX_NONE;

	/** 真值只存在于单人状态和服务器，未鉴定时绝不复制给客户端。 */
	UPROPERTY(NotReplicated, BlueprintReadOnly, Category = "Handicraft")
	float RealPurity = 0.f;

	/** 鉴定后才由服务器复制的真实含金量。 */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	float AppraisedPurity = 0.f;

	/** 黑商报的含金量 0~1（可能吹高） */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	float DeclaredPurity = 0.f;

	/** 买入价（币） */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	int32 Price = 0;

	/** 是否已经花 500 鉴定过 */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	bool bAppraised = false;

	/** 老板话术 */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	FString SalesPitch;

	float GetKnownPurity() const { return bAppraised ? (AppraisedPurity > 0.f ? AppraisedPurity : RealPurity) : DeclaredPurity; }
};

/** 货架上的一格（含"被谁买走了"） */
USTRUCT(BlueprintType)
struct FShelfSlot
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	FHandicraftItem Item;

	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	bool bSold = false;

	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	FString BuyerName;
};

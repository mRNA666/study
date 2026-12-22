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

	/** 真实含金量 0~1（玩家看不到，除非花 500 鉴定） */
	UPROPERTY(BlueprintReadOnly, Category = "Handicraft")
	float RealPurity = 0.f;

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

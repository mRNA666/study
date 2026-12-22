#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "MineTemplateBakerCommandlet.generated.h"

/**
 * 离线烘焙矿洞初始模板：
 *   UnrealEditor-Cmd.exe study.uproject -run=StudyMineTemplateBake
 *
 * 用现有 SDF + Marching Cubes 只算一次，并把每块矿的基础网格/碰撞保存成 UStaticMesh 资产，
 * 同时生成 UMineTemplate 清单。运行时单人和多人共用这份资产，不再重新生成初始矿块。
 */
UCLASS()
class UStudyMineTemplateBakeCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UStudyMineTemplateBakeCommandlet();
	virtual int32 Main(const FString& Params) override;
};

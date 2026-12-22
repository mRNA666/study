#include "MineTemplateBakerCommandlet.h"
#include "MineTemplate.h"

#if WITH_EDITOR

#include "AssetRegistry/AssetRegistryModule.h"
#include "DigVolume.h"
#include "MineGenerator.h"
#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GeometryScript/CreateNewAssetUtilityFunctions.h"
#include "GeometryScript/GeometryScriptTypes.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "UDynamicMesh.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"


UStudyMineTemplateBakeCommandlet::UStudyMineTemplateBakeCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;
	ShowErrorCount = true;
}

int32 UStudyMineTemplateBakeCommandlet::Main(const FString& Params)
{
	const FString TemplateDir = TEXT("/Game/MineTemplates/Sandstone");
	const FString ContentDir = FPackageName::LongPackageNameToFilename(TemplateDir, FPackageName::GetAssetPackageExtension());
	const FString ContentDirectory = FPaths::GetPath(ContentDir);
	// 只清理本命令生成的矿洞模板目录，方便改参数后重新烘焙。
	IFileManager::Get().DeleteDirectory(*ContentDirectory, false, true);
	IFileManager::Get().MakeDirectory(*ContentDirectory, true);

	TArray<AMineGenerator::FBlockSpec> Specs;
	const AMineGenerator* Defaults = GetDefault<AMineGenerator>();
	// 与运行时矿洞共用同一个布局函数，避免克隆一份分块算法后悄悄走样。
	AMineGenerator::BuildBlockLayout(
		FVector::ZeroVector, Defaults->RoomSizeCm, Defaults->BlockSizeCm, Defaults->WallLayers,
		Defaults->WallThicknessBlocks, Defaults->bAddCeiling, Defaults->bHasStashArea, Specs, nullptr);
	UE_LOG(LogTemp, Display, TEXT("[MineBake] 开始烘焙 %d 块矿洞模板 -> %s"), Specs.Num(), *TemplateDir);
	if (Specs.Num() != 223)
	{
		UE_LOG(LogTemp, Error, TEXT("[MineBake] 预期 223 块，实际 %d；中止"), Specs.Num());
		return 1;
	}

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, true, TEXT("MineTemplateBakeWorld"));
	if (!World)
	{
		UE_LOG(LogTemp, Error, TEXT("[MineBake] 无法创建烘焙用世界"));
		return 1;
	}
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	WorldContext.SetCurrentWorld(World);
	FURL URL;
	World->InitializeActorsForPlay(URL);

	FString TemplatePackageName = TEXT("/Game/MineTemplates/Sandstone/MineTemplate");
	UPackage* TemplatePackage = CreatePackage(*TemplatePackageName);
	UMineTemplate* Template = NewObject<UMineTemplate>(TemplatePackage, TEXT("MineTemplate"), RF_Public | RF_Standalone);
	Template->Version = 2;
	Template->TemplateId = TEXT("Sandstone");
	Template->RoomSizeCm = Defaults->RoomSizeCm;
	Template->BlockSizeCm = Defaults->BlockSizeCm;
	Template->BlockOverlapCm = Defaults->BlockOverlapCm;
	Template->WallLayers = Defaults->WallLayers;
	Template->WallThicknessBlocks = Defaults->WallThicknessBlocks;
	Template->BlockSampleStepCm = Defaults->BlockSampleStepCm;

	bool bAllOk = true;
	for (int32 Index = 0; Index < Specs.Num(); ++Index)
	{
		const AMineGenerator::FBlockSpec& Spec = Specs[Index];
		const FTransform Xf(FRotator::ZeroRotator, Spec.Location);
		ADigVolume* Vol = World->SpawnActorDeferred<ADigVolume>(
			ADigVolume::StaticClass(), Xf, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Vol)
		{
			bAllOk = false;
			break;
		}

		Vol->SizeCm = Defaults->BlockSizeCm + Defaults->BlockOverlapCm;
		Vol->SampleStepCm = Defaults->BlockSampleStepCm;
		Vol->bDirectionalNoise = true;
		Vol->NoiseDirection = Spec.ExposedDir;
		Vol->GeneratorOrigin = FVector::ZeroVector;
		Vol->FinishSpawning(Xf);

		const FString AssetName = FString::Printf(TEXT("SM_MineBlock_%03d"), Index);
		const FString AssetPath = FString::Printf(TEXT("%s/%s"), *TemplateDir, *AssetName);
		FGeometryScriptCreateNewStaticMeshAssetOptions Options;
		Options.bEnableRecomputeNormals = false;
		Options.bEnableRecomputeTangents = true;
		Options.bEnableNanite = false;
		Options.bEnableCollision = true;
		Options.CollisionMode = ECollisionTraceFlag::CTF_UseComplexAsSimple;
		EGeometryScriptOutcomePins Outcome = EGeometryScriptOutcomePins::Failure;
		UStaticMesh* BakedMesh = UGeometryScriptLibrary_CreateNewAssetFunctions::CreateNewStaticMeshAssetFromMesh(
			Vol->MeshComp->GetDynamicMesh(), AssetPath, Options, Outcome, nullptr);

		if (Outcome != EGeometryScriptOutcomePins::Success || !BakedMesh)
		{
			UE_LOG(LogTemp, Error, TEXT("[MineBake] 第 %d 块静态网格生成失败：%s"), Index, *AssetPath);
			bAllOk = false;
			Vol->Destroy();
			break;
		}

		// Geometry Script 会建好 UStaticMesh 和它的 Package，但在 commandlet 里不会自动落盘；
		// 每块单独保存成 .uasset，模板清单才能只引用资产路径。
		UPackage* MeshPackage = BakedMesh->GetOutermost();
		// 可挖矿块的碰撞/命中不使用 Lumen 距离场；不生成 DF，避免客户端首次载入每块时
		// 同步构建 42^3 距离场/网格卡（实测会把 223 块变成数秒卡顿）。
		BakedMesh->bGenerateMeshDistanceField = false;
		const FString MeshFilename = FPackageName::LongPackageNameToFilename(
			MeshPackage->GetName(), FPackageName::GetAssetPackageExtension());
		FSavePackageArgs MeshSaveArgs;
		MeshSaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		if (!UPackage::SavePackage(MeshPackage, BakedMesh, *MeshFilename, MeshSaveArgs))
		{
			UE_LOG(LogTemp, Error, TEXT("[MineBake] 第 %d 块静态网格保存失败：%s"), Index, *MeshFilename);
			bAllOk = false;
			Vol->Destroy();
			break;
		}

		FMineTemplateBlock& Block = Template->Blocks.AddDefaulted_GetRef();
		Block.RelativeLocation = Spec.Location;
		Block.ExposedDir = Spec.ExposedDir;
		Block.Mesh = BakedMesh;
		Vol->Destroy();

		if (Index % 16 == 0 || Index + 1 == Specs.Num())
		{
			UE_LOG(LogTemp, Display, TEXT("[MineBake] 进度 %d/%d"), Index + 1, Specs.Num());
		}
	}

	if (bAllOk)
	{
		FAssetRegistryModule::AssetCreated(Template);
		TemplatePackage->MarkPackageDirty();
		const FString TemplateFilename = FPackageName::LongPackageNameToFilename(
			TemplatePackageName, FPackageName::GetAssetPackageExtension());
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		bAllOk = UPackage::SavePackage(TemplatePackage, Template, *TemplateFilename, SaveArgs);
		UE_LOG(LogTemp, Display, TEXT("[MineBake] 模板清单保存%s：%s（%d 块）"),
			bAllOk ? TEXT("成功") : TEXT("失败"), *TemplateFilename, Template->Blocks.Num());
	}

	World->DestroyWorld(false);
	GEngine->DestroyWorldContext(World);
	UE_LOG(LogTemp, Display, TEXT("[MineBake] 结束：%s"), bAllOk ? TEXT("SUCCESS") : TEXT("FAILED"));
	return bAllOk ? 0 : 1;
}

#else

UStudyMineTemplateBakeCommandlet::UStudyMineTemplateBakeCommandlet() {}
int32 UStudyMineTemplateBakeCommandlet::Main(const FString& Params) { return 1; }

#endif

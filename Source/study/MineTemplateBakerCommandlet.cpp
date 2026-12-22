#include "MineTemplateBakerCommandlet.h"
#include "MineTemplate.h"

#if WITH_EDITOR

#include "AssetRegistry/AssetRegistryModule.h"
#include "DigVolume.h"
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

namespace
{
	struct FBakeBlockSpec
	{
		FVector Location = FVector::ZeroVector;
		FVector ExposedDir = FVector(0.f, 0.f, 1.f);
	};

	/** 与 AMineGenerator::BuildBlockList 的默认 Mine1 规格一致：8m 内空、墙厚 2 圈、有顶、顶部留梯子洞。 */
	void BuildCanonicalSpecs(TArray<FBakeBlockSpec>& OutSpecs)
	{
		const float RoomSizeCm = 800.f;
		const float B = 200.f;
		const int32 InnerCells = FMath::FloorToInt(RoomSizeCm / B);
		const int32 Thick = 2;
		const int32 NumPerSide = InnerCells + Thick * 2;
		const float Half = (static_cast<float>(NumPerSide) * B) * 0.5f;
		const int32 LayerCount = 2;

		auto RingIndex = [NumPerSide](int32 ix, int32 iy)
		{
			return FMath::Min(FMath::Min(ix, iy), FMath::Min(NumPerSide - 1 - ix, NumPerSide - 1 - iy));
		};

		// 底面
		for (int32 ix = 0; ix < NumPerSide; ++ix)
		{
			for (int32 iy = 0; iy < NumPerSide; ++iy)
			{
				FBakeBlockSpec Spec;
				Spec.Location = FVector(-Half + B * 0.5f + ix * B, -Half + B * 0.5f + iy * B, -B * 0.5f);
				Spec.ExposedDir = FVector(0.f, 0.f, 1.f);
				OutSpecs.Add(Spec);
			}
		}

		// 四面墙（两层）
		for (int32 Layer = 0; Layer < LayerCount; ++Layer)
		{
			const float Z = B * 0.5f + Layer * B;
			for (int32 ix = 0; ix < NumPerSide; ++ix)
			{
				for (int32 iy = 0; iy < NumPerSide; ++iy)
				{
					if (RingIndex(ix, iy) >= Thick)
					{
						continue;
					}
					FVector Dir;
					if (ix <= iy && ix <= NumPerSide - 1 - ix && ix <= NumPerSide - 1 - iy) { Dir = FVector(1.f, 0.f, 0.f); }
					else if (iy <= NumPerSide - 1 - ix && iy <= NumPerSide - 1 - iy) { Dir = FVector(0.f, 1.f, 0.f); }
					else if (NumPerSide - 1 - ix <= NumPerSide - 1 - iy) { Dir = FVector(-1.f, 0.f, 0.f); }
					else { Dir = FVector(0.f, -1.f, 0.f); }

					FBakeBlockSpec Spec;
					Spec.Location = FVector(-Half + B * 0.5f + ix * B, -Half + B * 0.5f + iy * B, Z);
					Spec.ExposedDir = Dir;
					OutSpecs.Add(Spec);
				}
			}
		}

		// 顶面：中间留一格给梯子
		const float Z = B * 0.5f + LayerCount * B;
		const int32 HoleIx = NumPerSide / 2;
		for (int32 ix = 0; ix < NumPerSide; ++ix)
		{
			for (int32 iy = 0; iy < NumPerSide; ++iy)
			{
				if (ix == HoleIx && iy == HoleIx)
				{
					continue;
				}
				FBakeBlockSpec Spec;
				Spec.Location = FVector(-Half + B * 0.5f + ix * B, -Half + B * 0.5f + iy * B, Z);
				Spec.ExposedDir = FVector(0.f, 0.f, -1.f);
				OutSpecs.Add(Spec);
			}
		}
	}
}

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

	TArray<FBakeBlockSpec> Specs;
	BuildCanonicalSpecs(Specs);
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
	Template->Version = 1;
	Template->TemplateId = TEXT("Sandstone");
	Template->RoomSizeCm = 800.f;
	Template->BlockSizeCm = 200.f;
	Template->BlockOverlapCm = 10.f;
	Template->WallLayers = 2;
	Template->WallThicknessBlocks = 2;
	Template->BlockSampleStepCm = 10.f;

	bool bAllOk = true;
	for (int32 Index = 0; Index < Specs.Num(); ++Index)
	{
		const FBakeBlockSpec& Spec = Specs[Index];
		const FTransform Xf(FRotator::ZeroRotator, Spec.Location);
		ADigVolume* Vol = World->SpawnActorDeferred<ADigVolume>(
			ADigVolume::StaticClass(), Xf, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Vol)
		{
			bAllOk = false;
			break;
		}

		Vol->SizeCm = 210.f;
		Vol->SampleStepCm = 10.f;
		Vol->bDirectionalNoise = true;
		Vol->NoiseDirection = Spec.ExposedDir;
		Vol->GeneratorOrigin = FVector::ZeroVector;
		Vol->FinishSpawning(Xf);

		const FString AssetName = FString::Printf(TEXT("SM_MineBlock_%03d"), Index);
		const FString AssetPath = FString::Printf(TEXT("%s/%s"), *TemplateDir, *AssetName);
		FGeometryScriptCreateNewStaticMeshAssetOptions Options;
		Options.bEnableRecomputeNormals = false;
		Options.bEnableRecomputeTangents = false;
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

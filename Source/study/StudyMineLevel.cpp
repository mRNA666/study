#include "StudyMineLevel.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"
#include "StudyGameRules.h"

namespace
{
	struct FMineDefinition
	{
		const TCHAR* Map;
		const TCHAR* RockMaterial;
		const TCHAR* Name;
		int32 Price;
		float GoldDropMaxGrams;
		float DigRadiusByToolCm[StudyRules::MaxMiningToolLevel];
	};
	constexpr FMineDefinition Mines[StudyMineLevel::MineCount] =
	{
		{ TEXT("/Game/Maps/newMine1"), TEXT("/Game/Rock/Texture/M_Rock_Sanst.M_Rock_Sanst"), TEXT("砂岩"), StudyRules::MineRightPrice, 1.f, { 35.f, 35.f, 35.f, 35.f } },
		{ TEXT("/Game/Maps/newMine2"), TEXT("/Game/Rock/Texture/M_Rock_Pale.M_Rock_Pale"), TEXT("石灰岩"), 8000, 2.f, { 20.f, 35.f, 35.f, 35.f } },
		{ TEXT("/Game/Maps/newMine3"), TEXT("/Game/Rock/Texture/M_Rock_Shale.M_Rock_Shale"), TEXT("页岩"), 12000, 3.5f, { 10.f, 20.f, 35.f, 35.f } },
		{ TEXT("/Game/Maps/newMine4"), TEXT("/Game/Rock/Texture/M_Rock_Granite.M_Rock_Granite"), TEXT("花岗岩"), 20000, 5.f, { 0.f, 10.f, 20.f, 35.f } }
	};

	FString MineInstanceName(int32 MineIndex)
	{
		return FPackageName::GetShortName(Mines[MineIndex].Map) + TEXT("_M2");
	}

	ULevelStreamingDynamic* FindMineStreaming(UWorld* World, const FString& InstanceName)
	{
		for (ULevelStreaming* Candidate : World->GetStreamingLevels())
		{
			if (Candidate && Candidate->GetWorldAssetPackageName().EndsWith(InstanceName))
			{
				return Cast<ULevelStreamingDynamic>(Candidate);
			}
		}
		return nullptr;
	}
}

const TCHAR* StudyMineLevel::MineName(int32 MineIndex)
{
	return Mines[MineIndex].Name;
}

int32 StudyMineLevel::MinePrice(int32 MineIndex)
{
	return Mines[MineIndex].Price;
}

float StudyMineLevel::GoldDropMaxGrams(int32 MineIndex)
{
	return IsValidMineIndex(MineIndex) ? Mines[MineIndex].GoldDropMaxGrams : Mines[SandstoneIndex].GoldDropMaxGrams;
}

float StudyMineLevel::DigRadiusCm(int32 MineIndex, int32 ToolLevel, float BaseRadiusCm)
{
	if (!IsValidMineIndex(MineIndex)) { return BaseRadiusCm; }
	const int32 ToolIndex = FMath::Clamp(ToolLevel, StudyRules::StartingMiningToolLevel, StudyRules::MaxMiningToolLevel) - 1;
	return FMath::Min(BaseRadiusCm, Mines[MineIndex].DigRadiusByToolCm[ToolIndex]);
}

int32 StudyMineLevel::FindMineIndex(const UWorld* World)
{
	if (!World) { return INDEX_NONE; }
	const FString Map = UWorld::RemovePIEPrefix(FPackageName::GetShortName(World->GetMapName()));
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Mines); ++Index)
	{
		if (Map.Equals(FPackageName::GetShortName(Mines[Index].Map), ESearchCase::IgnoreCase))
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

const TCHAR* StudyMineLevel::MapPackage(int32 MineIndex)
{
	return Mines[MineIndex].Map;
}

UMaterialInterface* StudyMineLevel::LoadRockMaterial(int32 MineIndex)
{
	return LoadObject<UMaterialInterface>(nullptr, Mines[MineIndex].RockMaterial);
}

TSharedPtr<FStreamableHandle> StudyMineLevel::PreloadMineAssets()
{
	TArray<FSoftObjectPath> Paths;
	for (const FMineDefinition& Mine : Mines)
	{
		Paths.Emplace(FString(Mine.RockMaterial));
	}
	Paths.Emplace(FString(TEXT("/Game/Rock/Texture/M_Rock_Ore.M_Rock_Ore")));
	Paths.Emplace(FString(TEXT("/Game/Rock/Texture/M_Rock_Rubble.M_Rock_Rubble")));
	Paths.Emplace(FString(TEXT("/Game/LevelPrototyping/Materials/M_FlatCol.M_FlatCol")));
	Paths.Emplace(FString(TEXT("/Game/Elevator/SM_MineElevator.SM_MineElevator")));
	Paths.Emplace(FString(TEXT("/Game/Drop/BP_DropItem.BP_DropItem_C")));
	return UAssetManager::GetStreamableManager().RequestAsyncLoad(MoveTemp(Paths), FStreamableDelegate(),
		FStreamableManager::DefaultAsyncLoadPriority);
}

bool StudyMineLevel::AreMineAssetsReady(const TSharedPtr<FStreamableHandle>& Handle)
{
	// A missing optional asset must not leave a player stuck on the loading screen;
	// existing construction fallbacks still handle missing content.
	return !Handle.IsValid() || Handle->HasLoadCompleted() || Handle->WasCanceled();
}

ULevel* StudyMineLevel::EnsureMineLoaded(UWorld* World, int32 MineIndex, bool& bLoadFailed)
{
	bLoadFailed = false;
	if (!World) { return nullptr; }

	// Server and all clients must use the exact same instance package name.
	const FString InstanceName = MineInstanceName(MineIndex);
	ULevelStreamingDynamic* Streaming = FindMineStreaming(World, InstanceName);
	if (!Streaming)
	{
		bool bSuccess = false;
		Streaming = ULevelStreamingDynamic::LoadLevelInstance(
			World, MapPackage(MineIndex), SharedMineOrigin(MineIndex), FRotator::ZeroRotator, bSuccess, InstanceName);
		if (!bSuccess || !Streaming)
		{
			bLoadFailed = true;
			return nullptr;
		}
		UE_LOG(LogTemp, Log, TEXT("[M2Mine] Requested streaming level %s"), *Streaming->GetWorldAssetPackageName());
	}
	Streaming->SetShouldBeLoaded(true);
	Streaming->SetShouldBeVisible(true);
	bLoadFailed = Streaming->GetLevelStreamingState() == ELevelStreamingState::FailedToLoad;
	return Streaming->IsLevelVisible() ? Streaming->GetLoadedLevel() : nullptr;
}

void StudyMineLevel::ReleaseMine(UWorld* World, int32 MineIndex)
{
	if (!World || !IsValidMineIndex(MineIndex)) { return; }
	if (ULevelStreamingDynamic* Streaming = FindMineStreaming(World, MineInstanceName(MineIndex)))
	{
		Streaming->SetShouldBeVisible(false);
		Streaming->SetShouldBeLoaded(false);
	}
}

void StudyMineLevel::ReleaseSharedMines(UWorld* World)
{
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Mines); ++Index)
	{
		ReleaseMine(World, Index);
	}
}

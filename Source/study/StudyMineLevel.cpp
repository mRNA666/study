#include "StudyMineLevel.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/World.h"

namespace
{
	const FString SandstoneInstanceName = TEXT("newMine1_M2");

	ULevelStreamingDynamic* FindSandstoneStreaming(UWorld* World)
	{
		for (ULevelStreaming* Candidate : World->GetStreamingLevels())
		{
			if (Candidate && Candidate->GetWorldAssetPackageName().EndsWith(SandstoneInstanceName))
			{
				return Cast<ULevelStreamingDynamic>(Candidate);
			}
		}
		return nullptr;
	}
}

bool StudyMineLevel::IsSandstoneWorld(const UWorld* World)
{
	return World && World->GetMapName().EndsWith(TEXT("newMine1"), ESearchCase::IgnoreCase);
}

ULevel* StudyMineLevel::EnsureSandstoneLoaded(UWorld* World, bool& bLoadFailed)
{
	bLoadFailed = false;
	if (!World) { return nullptr; }

	// Server and all clients must use the exact same instance package name.
	ULevelStreamingDynamic* Streaming = FindSandstoneStreaming(World);
	if (!Streaming)
	{
		bool bSuccess = false;
		Streaming = ULevelStreamingDynamic::LoadLevelInstance(
			World, SandstoneMapPackage, SandstoneOrigin(), FRotator::ZeroRotator, bSuccess, SandstoneInstanceName);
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

void StudyMineLevel::ReleaseSandstone(UWorld* World)
{
	if (ULevelStreamingDynamic* Streaming = FindSandstoneStreaming(World))
	{
		Streaming->SetShouldBeVisible(false);
		Streaming->SetShouldBeLoaded(false);
	}
}

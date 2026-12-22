#include "StudyMineLevel.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/World.h"

ULevel* StudyMineLevel::EnsureSandstoneLoaded(UWorld* World)
{
	if (!World) { return nullptr; }

	// Server and all clients must use the exact same instance package name.
	static const FString InstanceName = TEXT("Mine1_M2");
	static const FString MapPackage = TEXT("/Game/Maps/Mine1");
	ULevelStreamingDynamic* Streaming = nullptr;
	for (ULevelStreaming* Candidate : World->GetStreamingLevels())
	{
		if (Candidate && Candidate->GetWorldAssetPackageName().EndsWith(InstanceName))
		{
			Streaming = Cast<ULevelStreamingDynamic>(Candidate);
			break;
		}
	}
	if (!Streaming)
	{
		bool bSuccess = false;
		Streaming = ULevelStreamingDynamic::LoadLevelInstance(
			World, MapPackage, SandstoneOrigin(), FRotator::ZeroRotator, bSuccess, InstanceName);
		if (!bSuccess || !Streaming) { return nullptr; }
		UE_LOG(LogTemp, Log, TEXT("[M2Mine] Requested streaming level %s"), *Streaming->GetWorldAssetPackageName());
	}
	return Streaming->IsLevelVisible() ? Streaming->GetLoadedLevel() : nullptr;
}

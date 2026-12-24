#pragma once
#include "CoreMinimal.h"

struct FStreamableHandle;
class ULevel;
class UMaterialInterface;
class UWorld;

// Shared streaming identity and placement, independent of player/controller and daily mine revision.
namespace StudyMineLevel
{
	inline constexpr double LoadingCompleteDisplaySeconds = 0.2;
	// Keep the much larger procedural cave clear of the camp's terrain.
	inline constexpr int32 MineCount = 4;
	inline constexpr int32 SandstoneIndex = 0;
	inline bool IsValidMineIndex(int32 MineIndex) { return MineIndex >= 0 && MineIndex < MineCount; }
	inline FVector SharedMineOrigin(int32 MineIndex = SandstoneIndex) { return FVector(0.f, 20000.f + 30000.f * MineIndex, 0.f); }
	const TCHAR* MineName(int32 MineIndex);
	int32 MinePrice(int32 MineIndex);
	float GoldDropMaxGrams(int32 MineIndex);
	float DigRadiusCm(int32 MineIndex, int32 ToolLevel, float BaseRadiusCm);
	int32 FindMineIndex(const UWorld* World);
	inline bool IsProceduralMineWorld(const UWorld* World) { return FindMineIndex(World) != INDEX_NONE; }
	const TCHAR* MapPackage(int32 MineIndex);
	UMaterialInterface* LoadRockMaterial(int32 MineIndex);
	// Keep this handle for the match so initial mine creation never needs a cold synchronous asset load.
	TSharedPtr<FStreamableHandle> PreloadMineAssets();
	bool AreMineAssetsReady(const TSharedPtr<FStreamableHandle>& Handle);

	// Requests asynchronous load if necessary. Returns the visible child level only when ready.
	ULevel* EnsureMineLoaded(UWorld* World, int32 MineIndex, bool& bLoadFailed);
	void ReleaseMine(UWorld* World, int32 MineIndex);
	void ReleaseSharedMines(UWorld* World);
}

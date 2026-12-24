#pragma once
#include "CoreMinimal.h"

class ULevel;
class UWorld;

// Shared streaming identity and placement, independent of player/controller and daily mine revision.
namespace StudyMineLevel
{
	inline constexpr const TCHAR* SandstoneMapPackage = TEXT("/Game/Maps/newMine1");
	inline constexpr double LoadingCompleteDisplaySeconds = 0.2;
	// Keep the much larger procedural cave clear of the camp's terrain.
	inline FVector SandstoneOrigin() { return FVector(0.f, 20000.f, 0.f); }
	bool IsSandstoneWorld(const UWorld* World);

	// Requests asynchronous load if necessary. Returns the visible child level only when ready.
	ULevel* EnsureSandstoneLoaded(UWorld* World, bool& bLoadFailed);
	void ReleaseSandstone(UWorld* World);
}

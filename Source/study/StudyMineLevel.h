#pragma once
#include "CoreMinimal.h"

class ULevel;
class UWorld;

// Shared streaming identity and placement, independent of player/controller and daily mine revision.
namespace StudyMineLevel
{
	inline FVector SandstoneOrigin() { return FVector(0.f, 6500.f, 0.f); }

	// Requests asynchronous load if necessary. Returns the visible child level only when ready.
	ULevel* EnsureSandstoneLoaded(UWorld* World);
}

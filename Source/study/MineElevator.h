#pragma once

#include "CoreMinimal.h"
#include "Merchant.h"
#include "MineElevator.generated.h"

class UBoxComponent;
class UStaticMeshComponent;
class AstudyCharacter;

/**
 * The sandstone mine's lift cab. It replaces both generated entry services:
 *  - the red/green control station is the focused interaction for the old MineGuide dialog;
 *  - entering the cab automatically delivers carried gold to the mine stash.
 *
 * Every peer spawns this actor locally from its mine generator, like the old guide/stash actors.
 * The dialog still uses AMerchant::MineGuide; in M2 the PlayerController sends the existing
 * server-authoritative mine-leave request selected from that dialog.
 */
UCLASS()
class STUDY_API AMineElevator : public AMerchant
{
	GENERATED_BODY()

public:
	AMineElevator();

	/** The source FBX is 3.5 m tall; 0.9 fits the cab and its 3.10 m entry ceiling. */
	static constexpr float DefaultMeshScale = 0.9f;
	/** Sink the skids below the cave floor and keep the walkable plate a few cm above it. */
	static constexpr float DefaultBaseZOffsetCm = -20.f;
	/** Local +Y is the open doorway; -90 yaw makes it face world +X at the mine entry. */
	static constexpr float DefaultYawDegrees = -90.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Elevator")
	TObjectPtr<UStaticMeshComponent> ElevatorMesh;

	/** Simple collision for walking into/out of the cab; decorative mesh collision is disabled. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Elevator")
	TObjectPtr<UBoxComponent> FloorCollision;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Elevator")
	TObjectPtr<UBoxComponent> BackWallCollision;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Elevator")
	TObjectPtr<UBoxComponent> LeftWallCollision;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Elevator")
	TObjectPtr<UBoxComponent> RightWallCollision;

	/** Visibility-only hit box around the controller housing with the red and green buttons. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Elevator")
	TObjectPtr<UBoxComponent> ButtonFocusVolume;

	/** Overlap volume inside the cab that invokes the existing stash/unload flow. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Elevator")
	TObjectPtr<UBoxComponent> StashVolume;

	/** True only when the character's body is inside the cab, not when aiming from outside. */
	bool IsCharacterInside(const AstudyCharacter* Character) const;
	/** Also called after a pickup made while already overlapping the cab. */
	bool TryUnloadCharacter(AstudyCharacter* Character);

protected:
	virtual void BeginPlay() override;

	UFUNCTION()
	void OnStashBeginOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor,
		UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);
};

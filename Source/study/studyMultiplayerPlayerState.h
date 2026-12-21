#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerState.h"
#include "studyMultiplayerPlayerState.generated.h"

/**
 * M1 联机骨架的玩家状态。
 *
 * 目前只负责给四名真人分配一个稳定的座位号（0-3），后面的 HUD、投票、
 * 每名玩家的现金/金重/背包等数据都会以这个 PlayerState 为归属对象。
 * 注意：这里是 PlayerState，不是 GameInstance —— PlayerState 会从服务器复制到客户端。
 */
UCLASS()
class STUDY_API AstudyMultiplayerPlayerState : public APlayerState
{
	GENERATED_BODY()

public:
	AstudyMultiplayerPlayerState();

	/** 0-3；服务器在 PostLogin 时分配，客户端只读取复制下来的值 */
	UPROPERTY(ReplicatedUsing = OnRep_SlotIndex, BlueprintReadOnly, Category = "Multiplayer")
	int32 SlotIndex = -1;

	UFUNCTION(BlueprintPure, Category = "Multiplayer")
	int32 GetSlotIndex() const { return SlotIndex; }

	/** 只允许服务器调用 */
	void SetSlotIndex(int32 InSlotIndex);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

protected:
	UFUNCTION()
	void OnRep_SlotIndex();
};

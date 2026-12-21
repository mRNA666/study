#include "studyMultiplayerPlayerState.h"
#include "Net/UnrealNetwork.h"

AstudyMultiplayerPlayerState::AstudyMultiplayerPlayerState()
{
	// PlayerState 基类默认就会复制；这里写出来方便后面对照。
	bReplicates = true;
}

void AstudyMultiplayerPlayerState::SetSlotIndex(int32 InSlotIndex)
{
	if (!HasAuthority())
	{
		return;
	}

	if (SlotIndex == InSlotIndex)
	{
		return;
	}

	SlotIndex = InSlotIndex;

	// 服务器改自己的复制属性不会自动触发 RepNotify，手动调一次保持日志一致。
	OnRep_SlotIndex();
}

void AstudyMultiplayerPlayerState::OnRep_SlotIndex()
{
	UE_LOG(LogTemp, Log, TEXT("[NetTest] PlayerState slot: %d | %s"),
		SlotIndex, *GetPlayerName());
}

void AstudyMultiplayerPlayerState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(AstudyMultiplayerPlayerState, SlotIndex);
}

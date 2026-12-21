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

void AstudyMultiplayerPlayerState::InitializeForMatch(int32 InSlot)
{
	if (!HasAuthority())
	{
		return;
	}

	SetSlotIndex(InSlot);

	// 恢复每局初始值（赛季资产、成长、次数、准备、存活全部归零/初始）。
	Cash = AstudyGameState::StartingCash;
	GoldGrams = 0.f;
	StashedGoldGrams = 0.f;
	HandicraftBag.Reset();
	FenceFavor = AstudyGameState::StartingFenceFavor;
	LoanBalance = 0.f;
	bBuyerFirstPass = true;
	bBuyerRejectedToday = false;

	RightsBoughtToday = 0;
	RouletteBetsToday = 0;
	MineTimeLeft = 0.f;
	MineStopClockMinutes = 0.f;

	MyTrips = 0;
	RouletteProfit = 0;

	bReady = false;
	bAlive = true;

	UE_LOG(LogTemp, Log,
		TEXT("[M2] PlayerState InitializeForMatch：%s slot=%d cash=%d gold=%.1f bag=%d favor=%d loan=%.1f ready=%d alive=%d"),
		*GetPlayerName(), SlotIndex, Cash, GoldGrams, HandicraftBag.Num(), FenceFavor, LoanBalance,
		bReady ? 1 : 0, bAlive ? 1 : 0);
}

void AstudyMultiplayerPlayerState::BeginNewDayOnServer()
{
	if (!HasAuthority())
	{
		return;
	}

	const bool bWasReady = bReady;
	bReady = false;

	// 只清当日状态。现金、金重、工艺品背包、好感、贷款、存活与赛季统计都不动。
	RightsBoughtToday = 0;
	RouletteBetsToday = 0;
	bBuyerRejectedToday = false;
	MineTimeLeft = 0.f;
	MineStopClockMinutes = 0.f;

	UE_LOG(LogTemp, Log,
		TEXT("[M2] PlayerState NewDay：%s slot=%d ready=%d->0 rights=0 bets=0 mineTime=0 rejected=0 | 保留 cash=%d gold=%.1f bag=%d favor=%d loan=%.1f"),
		*GetPlayerName(), SlotIndex, bWasReady ? 1 : 0, Cash, GoldGrams, HandicraftBag.Num(), FenceFavor, LoanBalance);

	if (bWasReady)
	{
		OnRep_Ready();
	}
}

void AstudyMultiplayerPlayerState::SetReadyOnServer(bool bInReady)
{
	if (!HasAuthority() || bReady == bInReady)
	{
		return;
	}

	bReady = bInReady;
	OnRep_Ready();
}

void AstudyMultiplayerPlayerState::OnRep_SlotIndex()
{
	UE_LOG(LogTemp, Log, TEXT("[NetTest] PlayerState slot: %d | %s"),
		SlotIndex, *GetPlayerName());
}

void AstudyMultiplayerPlayerState::OnRep_Cash()
{
	UE_LOG(LogTemp, Log, TEXT("[M2] CashReplicated：%s slot=%d cash=%d"),
		*GetPlayerName(), SlotIndex, Cash);
}

void AstudyMultiplayerPlayerState::OnRep_Ready()
{
	UE_LOG(LogTemp, Log, TEXT("[M2] ReadyReplicated：%s slot=%d ready=%d"),
		*GetPlayerName(), SlotIndex, bReady ? 1 : 0);
}

void AstudyMultiplayerPlayerState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(AstudyMultiplayerPlayerState, SlotIndex);

	// 每人经济 / 成长
	DOREPLIFETIME(AstudyMultiplayerPlayerState, Cash);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, GoldGrams);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, StashedGoldGrams);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, HandicraftBag);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, FenceFavor);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, LoanBalance);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bBuyerFirstPass);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bBuyerRejectedToday);

	// 每人当日次数 / 开采会话 / 赛季统计
	DOREPLIFETIME(AstudyMultiplayerPlayerState, RightsBoughtToday);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, RouletteBetsToday);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, MineTimeLeft);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, MineStopClockMinutes);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, MyTrips);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, RouletteProfit);

	// 每人准备 / 存活
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bReady);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bAlive);
}

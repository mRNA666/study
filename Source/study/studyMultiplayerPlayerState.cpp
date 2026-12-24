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
	CarriedWeightKg = 0.f;
	CarriedGoldGrams = 0.f;
	HandicraftBag.Reset();
	FenceFavor = AstudyGameState::StartingFenceFavor;
	LoanBalance = 0.f;
	bBuyerFirstPass = true;
	bBuyerRejectedToday = false;

	RightsBoughtToday = 0;
	RouletteBetsToday = 0;
	bMandatoryBetDone = false;
	bHasRouletteResult = false;
	LastRouletteBetAmount = 0;
	LastRouletteBetColor = EStudyRouletteColor::Red;
	LastRouletteNumber = -1;
	LastRouletteResultColor = EStudyRouletteColor::Green;
	LastRoulettePayout = 0;
	MineTimeLeft = 0.f;
	MineStopClockMinutes = 0.f;
	Zone = EStudyPlayerZone::Camp;
	ActiveMineIndex = INDEX_NONE;
	MiningToolLevel = StudyRules::StartingMiningToolLevel;

	MyTrips = 0;
	RouletteProfit = 0;

	bReady = false;
	bAlive = true;

	UE_LOG(LogTemp, Log,
		TEXT("[M2] PlayerState InitializeForMatch：%s slot=%d cash=%d gold=%.1f bag=%d favor=%d loan=%.1f ready=%d alive=%d zone=Camp"),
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
	const bool bWasInMine = Zone != EStudyPlayerZone::Camp;
	const float LoanBefore = LoanBalance;
	float LoanInterest = 0.f;
	if (LoanBalance >= 1.f)
	{
		LoanBalance *= (1.f + AstudyGameState::LoanDailyRate);
		LoanInterest = LoanBalance - LoanBefore;
	}
	bReady = false;

	// 只清当日状态。现金、金重、工艺品背包、好感、存活与赛季统计都不动；
	// 欠款按 v4.0 规则每天先滚一次 10% 利息（本息一起滚入 LoanBalance）。
	RightsBoughtToday = 0;
	RouletteBetsToday = 0;
	bBuyerRejectedToday = false;
	bMandatoryBetDone = false;
	bHasRouletteResult = false;
	LastRouletteBetAmount = 0;
	LastRouletteBetColor = EStudyRouletteColor::Red;
	LastRouletteNumber = -1;
	LastRouletteResultColor = EStudyRouletteColor::Green;
	LastRoulettePayout = 0;
	MineTimeLeft = 0.f;
	MineStopClockMinutes = 0.f;
	Zone = EStudyPlayerZone::Camp;
	ActiveMineIndex = INDEX_NONE;
	RefreshMandatoryBetDoneOnServer();

	UE_LOG(LogTemp, Log,
		TEXT("[M2] PlayerState NewDay：%s slot=%d ready=%d->0 rights=0 bets=0 betDone=%d mineTime=0 rejected=0 | 保留 cash=%d gold=%.1f bag=%d favor=%d | 贷款 %.1f +利息%.1f -> %.1f"),
		*GetPlayerName(), SlotIndex, bWasReady ? 1 : 0, bMandatoryBetDone ? 1 : 0, Cash, GoldGrams,
		HandicraftBag.Num(), FenceFavor, LoanBefore, LoanInterest, LoanBalance);

	if (bWasReady)
	{
		OnRep_Ready();
	}
	if (bWasInMine)
	{
		OnRep_Zone();
	}
}

void AstudyMultiplayerPlayerState::RefreshMandatoryBetDoneOnServer()
{
	if (!HasAuthority() || bMandatoryBetDone || Cash > 0)
	{
		return;
	}

	// 当天现金为 0 就无法下注，按 v4.0 视为已经完成强制注；当天内一直有效。
	bMandatoryBetDone = true;
	UE_LOG(LogTemp, Log, TEXT("[M2Daily] BetRequirement：%s slot=%d 现金为 0，视为已完成当日强制注"),
		*GetPlayerName(), SlotIndex);
}

void AstudyMultiplayerPlayerState::RecordRouletteResultOnServer(int32 BetAmount, EStudyRouletteColor BetColor,
	int32 Number, EStudyRouletteColor ResultColor, int32 Payout)
{
	if (!HasAuthority())
	{
		return;
	}

	bHasRouletteResult = true;
	LastRouletteBetAmount = BetAmount;
	LastRouletteBetColor = BetColor;
	LastRouletteNumber = Number;
	LastRouletteResultColor = ResultColor;
	LastRoulettePayout = Payout;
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

void AstudyMultiplayerPlayerState::BeginMiningSessionOnServer(int32 MineIndex, int32 Price, float DurationSeconds, float StopClockMinutes)
{
	if (!HasAuthority() || Zone != EStudyPlayerZone::Camp)
	{
		return;
	}

	// 这些数值已在 GameMode::HandleMineActionRequest 校验过；这里只写本 PlayerState 的
	// 服务器副本，随后由属性复制发给所有客户端。
	Cash = FMath::Max(0, Cash - Price);
	RightsBoughtToday++;
	MyTrips++;
	Zone = EStudyPlayerZone::Mine;
	ActiveMineIndex = MineIndex;
	MineTimeLeft = FMath::Max(0.f, DurationSeconds);
	MineStopClockMinutes = FMath::Max(0.f, StopClockMinutes);

	OnRep_Cash();
	OnRep_Zone();
}

void AstudyMultiplayerPlayerState::TickMiningSessionOnServer(float DeltaSeconds)
{
	if (!HasAuthority() || Zone != EStudyPlayerZone::Mine)
	{
		return;
	}

	MineTimeLeft = FMath::Max(0.f, MineTimeLeft - FMath::Max(DeltaSeconds, 0.f));
}

void AstudyMultiplayerPlayerState::EndMiningSessionOnServer()
{
	if (!HasAuthority())
	{
		return;
	}

	const bool bWasInMine = Zone == EStudyPlayerZone::Mine;
	Zone = EStudyPlayerZone::Camp;
	ActiveMineIndex = INDEX_NONE;
	MineTimeLeft = 0.f;
	MineStopClockMinutes = 0.f;

	if (bWasInMine)
	{
		OnRep_Zone();
	}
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

void AstudyMultiplayerPlayerState::OnRep_Zone()
{
	UE_LOG(LogTemp, Log,
		TEXT("[M2World] ZoneReplicated：%s slot=%d zone=%s mineTime=%.1f stopClock=%.1f cash=%d rights=%d trips=%d"),
		*GetPlayerName(), SlotIndex,
		Zone == EStudyPlayerZone::Mine ? TEXT("Mine") : TEXT("Camp"),
		MineTimeLeft, MineStopClockMinutes, Cash, RightsBoughtToday, MyTrips);
}

void AstudyMultiplayerPlayerState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, NameColorIndex);

	DOREPLIFETIME(AstudyMultiplayerPlayerState, SlotIndex);

	// 每人经济 / 成长
	DOREPLIFETIME(AstudyMultiplayerPlayerState, Cash);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, GoldGrams);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, StashedGoldGrams);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, CarriedWeightKg);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, CarriedGoldGrams);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, HandicraftBag);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, FenceFavor);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, LoanBalance);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bBuyerFirstPass);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bBuyerRejectedToday);

	// 每人当日次数 / 开采会话 / 赛季统计
	DOREPLIFETIME(AstudyMultiplayerPlayerState, RightsBoughtToday);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, RouletteBetsToday);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bMandatoryBetDone);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bHasRouletteResult);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, LastRouletteBetAmount);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, LastRouletteBetColor);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, LastRouletteNumber);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, LastRouletteResultColor);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, LastRoulettePayout);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, MineTimeLeft);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, MineStopClockMinutes);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, Zone);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, ActiveMineIndex);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, MiningToolLevel);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, MyTrips);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, RouletteProfit);

	// 每人准备 / 存活
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bReady);
	DOREPLIFETIME(AstudyMultiplayerPlayerState, bAlive);
}

// Fill out your copyright notice in the Description page of Project Settings.


#include "studyGameState.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/PlayerState.h"
#include "studyMultiplayerPlayerState.h"

namespace
{
	const TCHAR* PhaseName(EGamePhase Phase)
	{
		switch (Phase)
		{
		case EGamePhase::WaitingToStart:	return TEXT("准备中");
		case EGamePhase::InProgress:		return TEXT("进行中");
		case EGamePhase::Finished:			return TEXT("已结束");
		case EGamePhase::PreparingNextDay: return TEXT("正在准备下一天");
		default:							return TEXT("未知");
		}
	}
}

void AstudyGameState::ResetForMatch()
{
	if (!HasAuthority())
	{
		return;
	}

	DayIndex = 1;
	ClockMinutes = DayStartMinutes;
	TimeRemaining = 0.f;
	ReadyPlayerCount = 0;

	// 第 1 天也按 v4.0 规则在 0.55~0.75 随机；第 1 天严格度固定 0。
	BlackMarketDailyRate = FMath::FRandRange(BlackMarketDailyRateMin, BlackMarketDailyRateMax);
	BlackMarketMultiplier = 1.f;
	FenceStrictness = 0.f;
	BuyerQuotaGrams = InitialBuyerQuotaGrams;
	ShelfDay = 0;
	Shelf.Reset();

	FinalCash = 0;
	FinalUnsoldCash = 0;
	FinalLoanDebt = 0;
	NoticeGoldGrams = 0.f;
	NoticeText.Reset();
	NoticeTimeLeft = 0.f;

	// 创建房间/进入地图只建立一个“等待开始”的房间：时钟和玩法都不启动。
	// 四名真人全部准备好后，由 GameMode::StartMatchFromWaitingRoom 再重置并发牌。
	SetPhase(EGamePhase::WaitingToStart);

	UE_LOG(LogTemp, Log, TEXT("[M2] GameState ResetForMatch：阶段=%s 第 %d 天 %02d:%02d 准备人数=%d/%d | 黑市日价=%.3f 乘数=1 严格度=0"),
		PhaseName(Phase), DayIndex,
		FMath::FloorToInt(ClockMinutes) / 60, FMath::FloorToInt(ClockMinutes) % 60,
		ReadyPlayerCount, MaxPlayers, BlackMarketDailyRate);
}

void AstudyGameState::SetPhase(EGamePhase NewPhase)
{
	// 只有服务器能改状态。客户端改会被下一次复制覆盖，所以干脆拒绝
	if (!HasAuthority())
	{
		return;
	}

	if (Phase == NewPhase)
	{
		return;
	}

	Phase = NewPhase;

	// 服务器上不会自动触发 OnRep（那只在复制时触发），手动调一次，
	// 保证“服务器”和“客户端”走同一段日志。
	OnRep_Phase();
}

void AstudyGameState::SetClock(float InMinutes, int32 InDay)
{
	if (!HasAuthority())
	{
		return;
	}

	const bool bDayChanged = (DayIndex != InDay);
	ClockMinutes = InMinutes;
	DayIndex = InDay;

	if (bDayChanged)
	{
		OnRep_DayIndex();
	}
}

void AstudyGameState::AdvanceClockBy(float DeltaRealSeconds)
{
	if (!HasAuthority() || Phase != EGamePhase::InProgress || DeltaRealSeconds <= 0.f)
	{
		return;
	}

	if (ClockMinutes >= DayEndMinutes)
	{
		return;
	}

	const float GameMinutesPerRealSecond = 60.f / FMath::Max(RealSecondsPerGameHour, 1.f);
	ClockMinutes = FMath::Min(ClockMinutes + DeltaRealSeconds * GameMinutesPerRealSecond, DayEndMinutes);
}

void AstudyGameState::BeginNewDay()
{
	if (!HasAuthority() || DayIndex >= TotalDays)
	{
		return;
	}

	DayIndex++;
	ClockMinutes = DayStartMinutes;
	TimeRemaining = 0.f;

	// 每天 08:00 的共享市场重置。随机数只在服务器上调用（本函数已经 HasAuthority 守卫）。
	// 货架/播报/工艺品还没迁到 M2，因此这里不伪造货物：只重置已经迁入的行情字段。
	BlackMarketDailyRate = FMath::FRandRange(BlackMarketDailyRateMin, BlackMarketDailyRateMax);
	BlackMarketMultiplier = 1.f;
	FenceStrictness = (DayIndex <= 1) ? 0.f : FMath::FRandRange(FenceStrictnessMin, FenceStrictnessMax);
	if (DayIndex % 2 == 0 && BuyerQuotaGrams < BuyerQuotaMinPerWindow)
	{
		BuyerQuotaGrams = BuyerQuotaMinPerWindow;
	}

	// 调用方已经把所有 PlayerState 的 bReady 清掉；这里再按真实玩家重算一次，
	// 让服务器和客户端看到的 ReadyPlayerCount 都是 0。
	RefreshReadyPlayerCount();

	// 服务器不会自动触发 RepNotify；手动打一条与客户端相同的日志。
	OnRep_DayIndex();

	UE_LOG(LogTemp, Log,
		TEXT("[M2Daily] DayReset：第 %d 天 08:00 | 黑市日价=%.3f 乘数=1.000 严格度=%.3f 买家额度=%.1f | 货架模块尚未迁入（仍为空）"),
		DayIndex, BlackMarketDailyRate, FenceStrictness, BuyerQuotaGrams);
}

int32 AstudyGameState::GetRouletteMinStakeForCash(int32 InCash)
{
	if (InCash <= 0)
	{
		return 0;
	}
	// 不足 500 时只能把剩余现金全部押上，不能只押一部分。
	return (InCash < RouletteMinBet) ? InCash : RouletteMinBet;
}

int32 AstudyGameState::GetRouletteMaxStakeForCash(int32 InCash)
{
	if (InCash <= 0)
	{
		return 0;
	}
	if (InCash < RouletteMinBet)
	{
		return InCash;
	}
	const int32 HalfCash = FMath::FloorToInt(static_cast<float>(InCash) * RouletteMaxStakeFraction);
	return FMath::Min(InCash, FMath::Max(RouletteMinBet, HalfCash));
}

int32 AstudyGameState::RefreshReadyPlayerCount()
{
	if (!HasAuthority())
	{
		return ReadyPlayerCount;
	}

	int32 Count = 0;
	for (const APlayerState* PlayerState : PlayerArray)
	{
		if (const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(PlayerState))
		{
			const int32 Slot = StudyPS->GetSlotIndex();
			if (Slot >= 0 && Slot < MaxPlayers && StudyPS->IsReady())
			{
				Count++;
			}
		}
	}

	if (ReadyPlayerCount != Count)
	{
		ReadyPlayerCount = Count;
		OnRep_ReadyPlayerCount();
	}

	return Count;
}

void AstudyGameState::SetTimeRemaining(float NewRemaining)
{
	if (!HasAuthority())
	{
		return;
	}

	TimeRemaining = FMath::Max(NewRemaining, 0.f);
}

float AstudyGameState::GetFencePricePerGram(int32 FenceFavor) const
{
	// 与旧单机 UstudyGameInstance::GetFencePricePerGram 的数值口径保持一致：
	// 好感四档 68/65/58/50 除以 65；地板跟着档位走。
	float FavorFactor = 0.769f;
	float FloorPrice = 420.f;
	if (FenceFavor >= 80) { FavorFactor = 1.046f; FloorPrice = 481.f; }
	else if (FenceFavor >= 55) { FavorFactor = 1.000f; FloorPrice = 460.f; }
	else if (FenceFavor >= 30) { FavorFactor = 0.892f; FloorPrice = 440.f; }

	const float Raw = static_cast<float>(BasePricePerGram) * BlackMarketDailyRate * BlackMarketMultiplier * FavorFactor;
	return FMath::Max(Raw, FloorPrice);
}

void AstudyGameState::ApplyBlackMarketDump(float Grams)
{
	if (!HasAuthority() || Grams <= 0.f)
	{
		return;
	}
	BlackMarketMultiplier = FMath::Clamp(BlackMarketMultiplier - Grams * 0.002f, 0.60f, 1.f);
}

void AstudyGameState::RecoverBlackMarket(float DeltaSeconds)
{
	if (!HasAuthority() || DeltaSeconds <= 0.f)
	{
		return;
	}
	BlackMarketMultiplier = FMath::Min(1.f, BlackMarketMultiplier + DeltaSeconds * 0.0012f);
}

void AstudyGameState::SetFinalCash(int32 InCash)
{
	if (HasAuthority())
	{
		FinalCash = InCash;
	}
}

void AstudyGameState::SetFinalUnsoldCash(int32 InCash)
{
	if (HasAuthority())
	{
		FinalUnsoldCash = InCash;
	}
}

void AstudyGameState::SetFinalLoanDebt(int32 InDebt)
{
	if (HasAuthority())
	{
		FinalLoanDebt = InDebt;
	}
}

void AstudyGameState::ShowGoldNotice(float Grams, float Seconds)
{
	if (!HasAuthority())
	{
		return;
	}

	NoticeGoldGrams = Grams;
	NoticeText.Reset();
	NoticeTimeLeft = Seconds;
}

void AstudyGameState::ShowTextNotice(const FString& Text, float Seconds)
{
	if (!HasAuthority())
	{
		return;
	}

	NoticeText = Text;
	NoticeGoldGrams = 0.f;
	NoticeTimeLeft = Seconds;
}

void AstudyGameState::TickNotice(float DeltaSeconds)
{
	if (!HasAuthority() || NoticeTimeLeft <= 0.f)
	{
		return;
	}

	NoticeTimeLeft = FMath::Max(NoticeTimeLeft - DeltaSeconds, 0.f);
}

void AstudyGameState::OnRep_Phase()
{
	UE_LOG(LogTemp, Log, TEXT("[Match] 阶段 -> %s"), PhaseName(Phase));
}

void AstudyGameState::OnRep_DayIndex()
{
	UE_LOG(LogTemp, Log, TEXT("[M2] DayReplicated：第 %d 天 %02d:%02d | 阶段=%s | 准备=%d/%d"),
		DayIndex,
		FMath::FloorToInt(ClockMinutes) / 60, FMath::FloorToInt(ClockMinutes) % 60,
		PhaseName(Phase), ReadyPlayerCount, MaxPlayers);
}

void AstudyGameState::OnRep_ReadyPlayerCount()
{
	UE_LOG(LogTemp, Log, TEXT("[M2] ReadyCountReplicated：%d / %d | 第 %d 天"),
		ReadyPlayerCount, MaxPlayers, DayIndex);
}

void AstudyGameState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(AstudyGameState, Phase);
	DOREPLIFETIME(AstudyGameState, TimeRemaining);
	DOREPLIFETIME(AstudyGameState, DayIndex);
	DOREPLIFETIME(AstudyGameState, ClockMinutes);
	DOREPLIFETIME(AstudyGameState, ReadyPlayerCount);
	DOREPLIFETIME(AstudyGameState, M2MineExpectedVolumes);
	DOREPLIFETIME(AstudyGameState, M2MineRevision);

	DOREPLIFETIME(AstudyGameState, BlackMarketDailyRate);
	DOREPLIFETIME(AstudyGameState, BlackMarketMultiplier);
	DOREPLIFETIME(AstudyGameState, FenceStrictness);
	DOREPLIFETIME(AstudyGameState, BuyerQuotaGrams);
	DOREPLIFETIME(AstudyGameState, ShelfDay);
	DOREPLIFETIME(AstudyGameState, Shelf);

	DOREPLIFETIME(AstudyGameState, FinalCash);
	DOREPLIFETIME(AstudyGameState, FinalUnsoldCash);
	DOREPLIFETIME(AstudyGameState, FinalLoanDebt);
	DOREPLIFETIME(AstudyGameState, NoticeGoldGrams);
	DOREPLIFETIME(AstudyGameState, NoticeText);
	DOREPLIFETIME(AstudyGameState, NoticeTimeLeft);
}

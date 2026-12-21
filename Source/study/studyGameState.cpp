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

	BlackMarketDailyRate = InitialBlackMarketDailyRate;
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

	SetPhase(EGamePhase::InProgress);

	UE_LOG(LogTemp, Log, TEXT("[M2] GameState ResetForMatch：阶段=%s 第 %d 天 %02d:%02d 准备人数=%d/%d"),
		PhaseName(Phase), DayIndex,
		FMath::FloorToInt(ClockMinutes) / 60, FMath::FloorToInt(ClockMinutes) % 60,
		ReadyPlayerCount, MaxPlayers);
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

	// 调用方已经把所有 PlayerState 的 bReady 清掉；这里再按真实玩家重算一次，
	// 让服务器和客户端看到的 ReadyPlayerCount 都是 0。
	RefreshReadyPlayerCount();

	// 服务器不会自动触发 RepNotify；手动打一条与客户端相同的日志。
	OnRep_DayIndex();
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

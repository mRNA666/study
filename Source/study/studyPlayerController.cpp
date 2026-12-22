// Copyright Epic Games, Inc. All Rights Reserved.


#include "studyPlayerController.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "InputMappingContext.h"
#include "studyCameraManager.h"
#include "Blueprint/UserWidget.h"
#include "study.h"
#include "Widgets/Input/SVirtualJoystick.h"
#include "Framework/Application/SlateApplication.h"
#include "Engine/World.h"
#include "studyMultiplayerGameMode.h"
#include "studyMultiplayerPlayerState.h"
#include "studyGameState.h"
#include "InputCoreTypes.h"
#include "EngineUtils.h"
#include "studyCharacter.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "TimerManager.h"
#include "DigVolume.h"
#include "MineGenerator.h"
#include "StudyMineLevel.h"
#include "DropItem.h"
#include "Merchant.h"
#include "StudyMerchantDialog.h"
#include "RouletteTable.h"

namespace
{
	bool M2CanUseMineManager(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* PS)
	{
		return GS && PS && GS->GetPhase() == EGamePhase::InProgress && PS->IsAlive() && !PS->IsInMine()
			&& PS->RightsBoughtToday < AstudyGameState::MaxMineRightsPerDay
			&& PS->Cash >= AstudyGameState::MineRightPrice
			&& GS->GetClockMinutes() < AstudyGameState::DayEndMinutes - 0.01f;
	}

	bool M2CanUseFence(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* PS)
	{
		return GS && PS && GS->GetPhase() == EGamePhase::InProgress && PS->IsAlive() && !PS->IsInMine()
			&& PS->GoldGrams >= 0.05f && GS->GetClockMinutes() < AstudyGameState::DayEndMinutes - 0.01f;
	}

	bool M2CanUseRoulette(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* PS)
	{
		if (!GS || !PS || GS->GetPhase() != EGamePhase::InProgress || !PS->IsAlive() || PS->IsInMine())
		{
			return false;
		}
		const bool bAfterHours = GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f;
		return PS->Cash > 0 && PS->RouletteBetsToday < AstudyGameState::RouletteMaxBetsPerDay
			&& (!bAfterHours || PS->RouletteBetsToday == 0);
	}

	bool M2CanUseBuyer(const AstudyGameState* GS, const AstudyMultiplayerPlayerState* PS)
	{
		return GS && PS && GS->GetPhase() == EGamePhase::InProgress && PS->IsAlive() && !PS->IsInMine()
			&& GS->GetDayIndex() % 2 == 0 && GS->GetClockMinutes() < AstudyGameState::DayEndMinutes - 0.01f
			&& !PS->bBuyerRejectedToday && PS->GoldGrams >= 0.05f && GS->BuyerQuotaGrams >= 0.05f;
	}
}

AstudyPlayerController::AstudyPlayerController()
{
	// set the player camera manager class
	PlayerCameraManagerClass = AstudyCameraManager::StaticClass();
}

void AstudyPlayerController::BeginPlay()
{
	Super::BeginPlay();

	
	// only spawn touch controls on local player controllers
	if (ShouldUseTouchControls() && IsLocalPlayerController())
	{
		// spawn the mobile controls widget
		MobileControlsWidget = CreateWidget<UUserWidget>(this, MobileControlsWidgetClass);

		if (MobileControlsWidget)
		{
			// add the controls to the player screen
			MobileControlsWidget->AddToPlayerScreen(0);

		} else {

			UE_LOG(Logstudy, Error, TEXT("Could not spawn mobile controls widget."));

		}

	}
}

void AstudyPlayerController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// 只有拥有本地玩家实例的端会做本端网格就绪检查；Dedicated Server 的远程玩家在这里全部跳过。
	if (!IsLocalController() || !GetWorld())
	{
		return;
	}

	const AstudyGameState* GS = GetWorld()->GetGameState<AstudyGameState>();
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!GS || !LocalPS)
	{
		return;
	}

	// Independently stream the same named Mine1 instance on each peer before reporting readiness.
	ULevel* MineLevel = StudyMineLevel::EnsureSandstoneLoaded(GetWorld());
	if (!MineLevel) { return; }

	const int32 Revision = GS->M2MineRevision;
	if (M2MineSeenRevision != Revision)
	{
		// 换日清场或新一天首次生成都会改版本；上一天已上报的标志必须作废。
		M2MineSeenRevision = Revision;
		bM2MineReadyReported = false;
	}

	if (bM2MineReadyReported || GS->M2MineExpectedVolumes <= 0)
	{
		return;
	}

	bool bFixturesReady = false;
	for (TActorIterator<AMineGenerator> It(GetWorld()); It; ++It)
	{
		if (It->GetLevel() == MineLevel && It->MineRevision == Revision && It->AreFixturesReady())
		{
			bFixturesReady = true;
			break;
		}
	}
	if (!bFixturesReady) { return; }

	int32 Total = 0;
	int32 Ready = 0;
	for (TActorIterator<ADigVolume> It(GetWorld()); It; ++It)
	{
		if (It->GetLevel() != MineLevel || It->MineRevision != Revision) { continue; }
		++Total;
		if (It->IsMeshReadyForMineEntry())
		{
			++Ready;
		}
	}

	if (Total != GS->M2MineExpectedVolumes || Ready != GS->M2MineExpectedVolumes)
	{
		return;
	}

	bM2MineReadyReported = true;
	ServerM2MineMeshesReady(Revision);
	UE_LOG(LogTemp, Log,
		TEXT("[M2Mine] 客户端矿洞网格就绪：%d/%d 块，版本=%d，slot=%d，帧=%llu"),
		Ready, GS->M2MineExpectedVolumes, Revision, LocalPS->GetSlotIndex(),
		static_cast<unsigned long long>(GFrameCounter));
}

void AstudyPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	// only add IMCs for local player controllers
	if (IsLocalPlayerController())
	{
		// Add Input Mapping Context
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()))
		{
			for (UInputMappingContext* CurrentContext : DefaultMappingContexts)
			{
				Subsystem->AddMappingContext(CurrentContext, 0);
			}

			// only add these IMCs if we're not using mobile touch input
			if (!ShouldUseTouchControls())
			{
				for (UInputMappingContext* CurrentContext : MobileExcludedMappingContexts)
				{
					Subsystem->AddMappingContext(CurrentContext, 0);
				}
			}
		}
	}

	// M2 不再绑定 F/G/H/J/Tab 那套临时 HUD 按钮快捷键：
	// 营地交互统一回到角色原有的 E 键 → 附近商人 / 床 / 轮盘对话。
}

bool AstudyPlayerController::ShouldUseTouchControls() const
{
	// are we on a mobile platform? Should we force touch?
	// 专用服务器没有本地屏幕，Slate 也没初始化；触屏检测必须在访问 Slate 之前拦掉。
	if (!IsLocalPlayerController() || !FSlateApplication::IsInitialized())
	{
		return false;
	}

	return SVirtualJoystick::ShouldDisplayTouchInterface() || bForceTouchControls;
}

void AstudyPlayerController::RequestSetReady(bool bWantsReady)
{
	UE_LOG(LogTemp, Log, TEXT("[M2] RequestSetReady：本地发起请求 ready=%d | NetMode=%d | IsLocal=%d"),
		bWantsReady ? 1 : 0, static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0);

	// 不在本地改 PlayerState.bReady：服务器校验并修改后，由属性复制更新到这里。
	ServerSetReady(bWantsReady);
}

void AstudyPlayerController::RequestMineAction(bool bEnterMine)
{
	UE_LOG(LogTemp, Log, TEXT("[M2World] RequestMineAction：本地请求 %s | NetMode=%d | IsLocal=%d"),
		bEnterMine ? TEXT("下矿") : TEXT("提前回营地"), static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0);

	// 只发请求；扣钱、次数、Zone、传送全部由服务器校验后决定。
	ServerRequestMineAction(bEnterMine);
}

void AstudyPlayerController::ServerRequestMineAction_Implementation(bool bEnterMine)
{
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2World] ServerRequestMineAction：当前不是 M2 联机 GameMode，忽略（%s）"), *GetNameSafe(this));
		return;
	}

	GM->HandleMineActionRequest(this, bEnterMine);
}

void AstudyPlayerController::RequestUnload()
{
	UE_LOG(LogTemp, Log, TEXT("[M2Gold] RequestUnload：本地请求卸货 | NetMode=%d"), static_cast<int32>(GetNetMode()));
	ServerRequestUnload();
}

void AstudyPlayerController::RequestSellAllGold()
{
	UE_LOG(LogTemp, Log, TEXT("[M2Gold] RequestSellAllGold：本地请求卖金 | NetMode=%d"), static_cast<int32>(GetNetMode()));
	ServerRequestSellAllGold();
}

void AstudyPlayerController::RequestRouletteBet(int32 BetAmount, EStudyRouletteColor Color)
{
	UE_LOG(LogTemp, Log, TEXT("[M2Roulette] RequestRouletteBet：本地请求押 %s %d 币 | NetMode=%d | IsLocal=%d"),
		StudyRouletteColorName(Color), BetAmount, static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0);

	// 客户端只发请求；金额范围、次数、是否收工、随机结果与到账全部在服务器判定。
	ServerRequestRouletteBet(BetAmount, Color);
}

void AstudyPlayerController::RequestSellGoldToBuyer()
{
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] RequestSellGoldToBuyer：本地请求正规买家卖金 | NetMode=%d"), static_cast<int32>(GetNetMode()));
	ServerRequestSellGoldToBuyer();
}

void AstudyPlayerController::RequestBorrowLoan(int32 Amount)
{
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] RequestBorrowLoan：本地请求借 %d 币"), Amount);
	ServerRequestBorrowLoan(Amount);
}

void AstudyPlayerController::RequestRepayLoan(int32 Amount)
{
	UE_LOG(LogTemp, Log, TEXT("[M2Economy] RequestRepayLoan：本地请求还 %d 币"), Amount);
	ServerRequestRepayLoan(Amount);
}

void AstudyPlayerController::ServerRequestUnload_Implementation()
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleUnloadRequest(this);
	}
}

void AstudyPlayerController::ServerRequestSellAllGold_Implementation()
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleSellAllGoldRequest(this);
	}
}

void AstudyPlayerController::ServerRequestRouletteBet_Implementation(int32 BetAmount, EStudyRouletteColor Color)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleRouletteBetRequest(this, BetAmount, Color);
	}
}

void AstudyPlayerController::ServerRequestSellGoldToBuyer_Implementation()
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleSellGoldToBuyerRequest(this);
	}
}

void AstudyPlayerController::ServerRequestBorrowLoan_Implementation(int32 Amount)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleBorrowLoanRequest(this, Amount);
	}
}

void AstudyPlayerController::ServerRequestRepayLoan_Implementation(int32 Amount)
{
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleRepayLoanRequest(this, Amount);
	}
}

void AstudyPlayerController::ClientM2TeleportPawn_Implementation(FVector Location, FRotator Rotation)
{
	if (!IsLocalController())
	{
		return;
	}

	APawn* LocalPawn = GetPawn();
	if (!LocalPawn)
	{
		return;
	}

	if (ACharacter* LocalCharacter = Cast<ACharacter>(LocalPawn))
	{
		if (UCharacterMovementComponent* Move = LocalCharacter->GetCharacterMovement())
		{
			Move->StopMovementImmediately();
		}
	}

	LocalPawn->TeleportTo(Location, Rotation, false, true);
	SetControlRotation(Rotation);
	UE_LOG(LogTemp, Log, TEXT("[M2World] Client 收到服务器传送：本地 Pawn -> loc=%s rot=%s"),
		*Location.ToCompactString(), *Rotation.ToCompactString());
}

void AstudyPlayerController::ServerSetReady_Implementation(bool bWantsReady)
{
	// 这段只在服务器执行。即使客户端手改了本地 PlayerState，也影响不到这里读到的服务器副本。
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (!GM)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2] ServerSetReady：当前不是 M2 联机 GameMode，忽略请求（%s）"), *GetNameSafe(this));
		return;
	}

	GM->HandleReadyRequest(this, bWantsReady);
}

void AstudyPlayerController::ServerM2MineMeshesReady_Implementation(int32 Revision)
{
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	if (!GS || GS->M2MineRevision != Revision)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2Mine] 忽略过期的客户端矿洞就绪 ACK：Revision=%d，当前=%d（%s）"),
			Revision, GS ? GS->M2MineRevision : -1, *GetNameSafe(this));
		return;
	}

	M2MineReadyRevision = Revision;
	const AstudyMultiplayerPlayerState* StudyPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	UE_LOG(LogTemp, Log, TEXT("[M2Mine] 服务器收到客户端矿洞就绪：%s slot=%d 版本=%d 矿块=%d"),
		*GetNameSafe(this), StudyPS ? StudyPS->GetSlotIndex() : -1, Revision, GS->M2MineExpectedVolumes);
}

void AstudyPlayerController::StudyReady()
{
	RequestSetReady(true);
}

void AstudyPlayerController::StudyUnready()
{
	RequestSetReady(false);
}

void AstudyPlayerController::StudyState()
{
	LogM2ClientSnapshot(TEXT("Console"));
}

void AstudyPlayerController::StudyMine()
{
	if (const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		RequestMineAction(!PS->IsInMine());
	}
}

void AstudyPlayerController::StudyUnload()
{
	RequestUnload();
}

void AstudyPlayerController::StudySellGold()
{
	RequestSellAllGold();
}

void AstudyPlayerController::CloseM2MerchantState()
{
	M2DialogMerchant = nullptr;
	M2DialogPage = EStudyM2DialogPage::None;
	M2DialogPendingStake = 0;
}

void AstudyPlayerController::ShowM2Message(const FString& Title, const FString& Body)
{
	CloseM2MerchantState();
	if (AstudyCharacter* M2Char = Cast<AstudyCharacter>(GetPawn()))
	{
		M2Char->OpenOptionDialog(Title, Body, { TEXT("知道了") });
		M2Char->SetDialogMerchant(nullptr);
		if (Body.Len() > 220)
		{
			M2Char->SetDialogBodyScrollable(true);
		}
	}
}

void AstudyPlayerController::ClientM2Message_Implementation(const FString& Title, const FString& Body)
{
	if (!IsLocalController())
	{
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2Merchant] 收到服务器消息「%s」：%s"), *Title, *Body.ReplaceCharWithEscapedChar());
	ShowM2Message(Title, Body);
}

void AstudyPlayerController::ClientM2RouletteSpin_Implementation(int32 BetAmount, EStudyRouletteColor BetColor,
	int32 ResultNumber, int32 Payout, int32 CashAfter, int32 BetsToday, bool bShowResult)
{
	if (!IsLocalController() || !GetWorld())
	{
		return;
	}

	ARouletteTable* Table = nullptr;
	for (TActorIterator<ARouletteTable> It(GetWorld()); It; ++It)
	{
		Table = *It;
		break;
	}

	const float Duration = Table ? FMath::Max(Table->SpinDuration, 0.f) : 0.f;
	if (Table && Duration > 0.f)
	{
		// 服务器已经把结果定死；这里只让本地同一张盘面按同一号码演完转动。
		Table->PlayM2ResultSpin(ResultNumber);
	}

	if (!bShowResult)
	{
		if (Duration > 0.f)
		{
			bM2RouletteSpinning = true;
			FTimerDelegate Clear = FTimerDelegate::CreateWeakLambda(this, [this]()
			{
				bM2RouletteSpinning = false;
			});
			GetWorldTimerManager().SetTimer(M2RouletteResultTimer, Clear, Duration, false);
		}
		return;
	}

	const EStudyRouletteColor ResultColor = StudyRouletteColorOf(ResultNumber);
	const FString Body = FString::Printf(
		TEXT("押%s %d 币 → 开 %d 号%s，%s %d 币。\n手头现金 %d 币；今日已下注 %d/%d 注。"),
		StudyRouletteColorName(BetColor), BetAmount, ResultNumber, StudyRouletteColorName(ResultColor),
		Payout > 0 ? TEXT("命中返还") : TEXT("未中，返还"), Payout, CashAfter,
		BetsToday, AstudyGameState::RouletteMaxBetsPerDay);

	if (Duration <= 0.f)
	{
		bM2RouletteSpinning = false;
		ShowM2Message(TEXT("轮盘结果"), Body);
		return;
	}

	bM2RouletteSpinning = true;
	FTimerDelegate ShowResult = FTimerDelegate::CreateWeakLambda(this, [this, Body]()
	{
		bM2RouletteSpinning = false;
		ShowM2Message(TEXT("轮盘结果"), Body);
	});
	GetWorldTimerManager().SetTimer(M2RouletteResultTimer, ShowResult, Duration, false);
}

bool AstudyPlayerController::BeginM2MerchantInteraction(AMerchant* Merchant, AstudyCharacter* InCharacter)
{
	if (!Merchant || !InCharacter)
	{
		return false;
	}
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	if (!PS || !GS)
	{
		return false;
	}
	if (Merchant->Kind == EMerchantKind::Roulette && bM2RouletteSpinning)
	{
		ShowM2Message(Merchant->DisplayName, TEXT("轮子还在转。\n\n等它停稳再说。"));
		return true;
	}
	const bool bWaitingLobby = GS->GetPhase() == EGamePhase::WaitingToStart;
	if (GS->GetPhase() != EGamePhase::InProgress && !(bWaitingLobby && Merchant->Kind == EMerchantKind::Bed))
	{
		ShowM2Message(TEXT("营地"), bWaitingLobby
			? TEXT("房间正在等待开局，请先到床边准备；正式开始后商人们才营业。")
			: TEXT("对局已经锁定，商人们都收摊了。"));
		return true;
	}
	M2DialogMerchant = Merchant;
	M2DialogPendingStake = 0;
	M2DialogPage = EStudyM2DialogPage::MerchantMain;
	OpenM2MerchantPage(EStudyM2DialogPage::MerchantMain);
	return true;
}

void AstudyPlayerController::OpenM2MerchantPage(EStudyM2DialogPage Page, const FString& Warning)
{
	AstudyCharacter* M2Char = Cast<AstudyCharacter>(GetPawn());
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	AMerchant* Merchant = M2DialogMerchant.Get();
	if (!M2Char || !PS || !GS || !Merchant)
	{
		CloseM2MerchantState();
		return;
	}
	const bool bWaitingLobby = GS->GetPhase() == EGamePhase::WaitingToStart;
	if (GS->GetPhase() != EGamePhase::InProgress && !(bWaitingLobby && Merchant->Kind == EMerchantKind::Bed))
	{
		ShowM2Message(TEXT("营地"), bWaitingLobby
			? TEXT("房间正在等待开局，请先到床边准备；正式开始后商人们才营业。")
			: TEXT("对局已经锁定，商人们都收摊了。"));
		return;
	}

	M2DialogPage = Page;
	const FString Title = Merchant->DisplayName.IsEmpty() ? FString(TEXT("商人")) : Merchant->DisplayName;
	auto OpenOptions = [M2Char, Merchant, Title](const FString& Body, const TArray<FString>& Options)
	{
		M2Char->OpenOptionDialog(Title, Body, Options);
		M2Char->SetDialogMerchant(Merchant);
		if (Body.Len() > 220)
		{
			M2Char->SetDialogBodyScrollable(true);
		}
	};
	auto OpenNumber = [M2Char, Merchant, Title](const FString& Body, int32 MaxValue, const FString& Label,
		const FString& Hint, const FString& Unit, float Prefill)
	{
		const float SafeMax = static_cast<float>(FMath::Max(MaxValue, 0));
		M2Char->SetDialogNumberStyle(Label, Hint, Unit);
		M2Char->SetDialogNumberEnabled(SafeMax);
		M2Char->OpenNumberDialog(Title, Body, Hint, SafeMax);
		M2Char->SetDialogNumberPrefill(Prefill);
		M2Char->SetDialogMerchant(Merchant);
		if (Body.Len() > 220)
		{
			M2Char->SetDialogBodyScrollable(true);
		}
	};

	auto AppendWarning = [&Warning](FString& Body)
	{
		if (!Warning.IsEmpty())
		{
			Body = Warning + TEXT("\n\n") + Body;
		}
	};

	switch (Page)
	{
	case EStudyM2DialogPage::RouletteAmount:
	{
		if (!M2CanUseRoulette(GS, PS))
		{
			ShowM2Message(Title, TEXT("现在不能下注：请确认你在营地、今日次数未满，并且 20:00 后只补尚未完成的第一注。"));
			return;
		}
		const int32 MinStake = AstudyGameState::GetRouletteMinStakeForCash(PS->Cash);
		const int32 MaxStake = AstudyGameState::GetRouletteMaxStakeForCash(PS->Cash);
		FString Body = FString::Printf(
			TEXT("押多少？\n手头现金 %d 币 · 今日已下注 %d/%d 注。\n本注允许 %d ~ %d 币；每天至少 1 注，单注不超过下注前现金的 50%%，现金不足 500 时只能全押。"),
			PS->Cash, PS->RouletteBetsToday, AstudyGameState::RouletteMaxBetsPerDay, MinStake, MaxStake);
		AppendWarning(Body);
		const int32 DefaultStake = FMath::Clamp(PS->Cash < AstudyGameState::RouletteMinBet ? MaxStake : 1000, MinStake, MaxStake);
		OpenNumber(Body, MaxStake, TEXT("押"), TEXT("赌注"), TEXT("币"), static_cast<float>(DefaultStake));
		return;
	}
	case EStudyM2DialogPage::RouletteColor:
	{
		FString Body = FString::Printf(
			TEXT("本注：%d 币。\n押红或黑命中返还 2 倍（含本金）；押绿命中返还 36 倍（含本金）。\n\n选一个颜色，买定离手。"),
			M2DialogPendingStake);
		AppendWarning(Body);
		OpenOptions(Body, { TEXT("押红（2 倍）"), TEXT("押黑（2 倍）"), TEXT("押绿（36 倍）"), TEXT("算了") });
		return;
	}
	case EStudyM2DialogPage::BankerBorrowAmount:
	{
		const int32 Room = FMath::Max(0, AstudyGameState::LoanLimit - FMath::RoundToInt(PS->LoanBalance));
		if (Room <= 0)
		{
			ShowM2Message(Title, TEXT("你的欠款已经到 20,000 币上限，不能再借了。"));
			return;
		}
		FString Body = FString::Printf(
			TEXT("最多还能借 %d 币。当前欠款 %d 币，手头现金 %d 币。\n日息 10%%，利滚利，每天 08:00 滚一次。\n\n要借多少？"),
			Room, FMath::RoundToInt(PS->LoanBalance), PS->Cash);
		AppendWarning(Body);
		OpenNumber(Body, Room, TEXT("借"), TEXT("借款金额"), TEXT("币"), static_cast<float>(FMath::Min(1000, Room)));
		return;
	}
	case EStudyM2DialogPage::BankerRepayAmount:
	{
		const int32 Owed = FMath::CeilToInt(PS->LoanBalance);
		const int32 Payable = FMath::Min(PS->Cash, Owed);
		if (Owed <= 0)
		{
			ShowM2Message(Title, TEXT("你在我这里没有欠款。"));
			return;
		}
		if (Payable <= 0)
		{
			ShowM2Message(Title, TEXT("你手头没有现金，拿什么还？"));
			return;
		}
		FString Body = FString::Printf(
			TEXT("当前欠款 %d 币，手头现金 %d 币；这次最多能还 %d 币。\n\n要还多少？"),
			Owed, PS->Cash, Payable);
		AppendWarning(Body);
		OpenNumber(Body, Payable, TEXT("还"), TEXT("还款金额"), TEXT("币"), static_cast<float>(FMath::Min(1000, Payable)));
		return;
	}
	case EStudyM2DialogPage::MerchantMain:
	default:
		break;
	}

	switch (Merchant->Kind)
	{
	case EMerchantKind::MineGuide:
		if (PS->IsInMine())
		{
			OpenOptions(FString::Printf(TEXT("要提前上去吗？还是再挖一会儿。\n\n这里已经存放：%.1f g 黄金\n回到营地会自动结算。"), PS->StashedGoldGrams),
				{ TEXT("我要提前返回营地"), TEXT("继续挖矿") });
		}
		else
		{
			OpenOptions(TEXT("你现在不在矿洞里。"), { TEXT("知道了") });
		}
		return;
	case EMerchantKind::BuyMineRight:
	{
		FString Body = StudyMerchantDialog::MineBody(PS->Cash, PS->RightsBoughtToday, AstudyGameState::MaxMineRightsPerDay, AstudyGameState::MineRightPrice) + TEXT("\n\n");
		if (M2CanUseMineManager(GS, PS))
		{
			Body += TEXT("要现在买开采权下矿吗？");
			AppendWarning(Body);
			OpenOptions(Body, { TEXT("买开采权并下矿（4,000 币）"), TEXT("离开") });
		}
		else
		{
			if (PS->IsInMine()) { Body += TEXT("你已经在矿洞里了。"); }
			else if (PS->RightsBoughtToday >= AstudyGameState::MaxMineRightsPerDay) { Body += TEXT("今天的开采权已经用完了，明天再来。"); }
			else if (PS->Cash < AstudyGameState::MineRightPrice) { Body += TEXT("手头现金不足 4,000 币。"); }
			else { Body += TEXT("已经到 20:00 收工时间了，明天再来。"); }
			AppendWarning(Body);
			OpenOptions(Body, { TEXT("离开") });
		}
		return;
	}
	case EMerchantKind::SellGold:
	{
		const float Price = GS->GetFencePricePerGram(PS->FenceFavor);
		const int32 Estimate = FMath::RoundToInt(PS->GoldGrams * Price);
		FString Body = FString::Printf(
			TEXT("库存黄金 %.1f g · 今日到手价 %.0f 币/g。\n全部卖出预计 +%d 币。\n\n"),
			PS->GoldGrams, Price, Estimate);
		if (M2CanUseFence(GS, PS))
		{
			Body += TEXT("今天要卖多少？联机版这一轮先开放按当前行情整批卖出。");
			AppendWarning(Body);
			OpenOptions(Body, {
				FString::Printf(TEXT("卖出全部库存黄金（%.1f g → %d 币）"), PS->GoldGrams, Estimate),
				TEXT("离开") });
		}
		else
		{
			if (PS->GoldGrams < 0.05f) { Body += TEXT("你身上没有库存黄金。"); }
			else { Body += TEXT("已经到 20:00 收工时间，黑市收摊了，明天再来。"); }
			AppendWarning(Body);
			OpenOptions(Body, { TEXT("离开") });
		}
		return;
	}
	case EMerchantKind::Bed:
	{
		if (GS->GetPhase() == EGamePhase::WaitingToStart)
		{
			FString Body = FString::Printf(
				TEXT("房间等待开始：第 1 天 08:00，时钟已冻结。\n已准备 %d/%d 人。\n\n"
					"四名真人全部准备后，才会重置状态并正式开始计时。"),
				GS->GetReadyPlayerCount(), AstudyGameState::MaxPlayers);
			if (PS->IsReady())
			{
				Body += TEXT("\n\n你已经准备好开局，正在等其他玩家。");
				OpenOptions(Body, { TEXT("取消准备"), TEXT("离开") });
			}
			else
			{
				Body += TEXT("\n\n要准备开局吗？");
				OpenOptions(Body, { TEXT("准备开局"), TEXT("离开") });
			}
			return;
		}

		FString Body = FString::Printf(TEXT("现在已经 第 %d/%d 天。\n已准备 %d/%d 人。\n\n"),
			GS->GetDayIndex(), AstudyGameState::TotalDays, GS->GetReadyPlayerCount(), AstudyGameState::MaxPlayers);
		if (PS->IsReady())
		{
			Body += TEXT("你已经准备好了，正在等其他玩家。取消准备后可以继续在营地里活动。");
			OpenOptions(Body, { TEXT("取消准备"), TEXT("离开") });
		}
		else if (!PS->HasCompletedMandatoryBet())
		{
			Body += TEXT("还没完成今天的强制注。\n每天至少下注 1 注（现金为 0 时自动视为完成），完成后再来休息。");
			OpenOptions(Body, { TEXT("离开") });
		}
		else
		{
			Body += TEXT("今天的强制注已经完成，可以准备等待四名玩家一起进入下一天。");
			OpenOptions(Body, { TEXT("准备（等待四人换天）"), TEXT("离开") });
		}
		return;
	}
	case EMerchantKind::LegitBuyer:
	{
		FString Body = FString::Printf(
			TEXT("现金收购黄金：1,000 币/g（双数日营业）。\n本季剩余额度 %.1f g · 你的库存 %.1f g。\n\n"),
			GS->BuyerQuotaGrams, PS->GoldGrams);
		if (M2CanUseBuyer(GS, PS))
		{
			const float Sold = FMath::Min(PS->GoldGrams, GS->BuyerQuotaGrams);
			const int32 Earned = FMath::RoundToInt(Sold * static_cast<float>(AstudyGameState::BasePricePerGram));
			Body += (Sold < PS->GoldGrams)
				? FString::Printf(TEXT("额度只够收 %.1f g，剩下 %.1f g 还留在你仓库里。"), Sold, PS->GoldGrams - Sold)
				: FString(TEXT("按这个重量成交。"));
			AppendWarning(Body);
			OpenOptions(Body, {
				FString::Printf(TEXT("卖给正规买家（%.1f g → %d 币）"), Sold, Earned),
				TEXT("离开") });
		}
		else
		{
			if (GS->GetDayIndex() % 2 != 0) { Body += TEXT("今天我不当班，双数日再来。"); }
			else if (GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f) { Body += TEXT("已经收工了，明天再来。"); }
			else if (PS->bBuyerRejectedToday) { Body += TEXT("今天你的货已经被验过了，我不再收你的货。"); }
			else if (PS->GoldGrams < 0.05f) { Body += TEXT("你身上没有可以卖的黄金。"); }
			else { Body += TEXT("这一季的额度已经收满了。"); }
			AppendWarning(Body);
			OpenOptions(Body, { TEXT("离开") });
		}
		return;
	}
	case EMerchantKind::Appraiser:
	{
		FString Body = PS->HandicraftBag.IsEmpty() ? StudyMerchantDialog::EmptyAppraiser() : TEXT("现在暂时无法鉴定工艺品，改天再来吧。");
		AppendWarning(Body);
		OpenOptions(Body, StudyMerchantDialog::Leave());
		return;
	}
	case EMerchantKind::Banker:
	{
		const int32 Owed = FMath::CeilToInt(PS->LoanBalance);
		const int32 Room = FMath::Max(0, AstudyGameState::LoanLimit - FMath::RoundToInt(PS->LoanBalance));
		FString Body = StudyMerchantDialog::BankBody(PS->Cash, Owed, AstudyGameState::LoanLimit, Room, AstudyGameState::LoanDailyRate, FMath::RoundToInt(PS->LoanBalance * AstudyGameState::LoanDailyRate));
		AppendWarning(Body);
		OpenOptions(Body, StudyMerchantDialog::BankOptions(Owed > 0));
		return;
	}
	case EMerchantKind::Roulette:
	{
		if (!M2CanUseRoulette(GS, PS))
		{
			FString Reason = TEXT("现在不能下注。");
			if (PS->IsInMine()) { Reason = TEXT("回营地再来玩轮盘。"); }
			else if (PS->Cash <= 0) { Reason = TEXT("你身上一分钱都没有，今天强制注已经自动视为完成。"); }
			else if (GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f) { Reason = TEXT("已经收工，今天已完成强制注，不能再加注。"); }
			else if (PS->RouletteBetsToday >= AstudyGameState::RouletteMaxBetsPerDay) { Reason = TEXT("今天的三注已经下满了，明天再来。"); }
			ShowM2Message(Title, Reason);
			return;
		}
		OpenM2MerchantPage(EStudyM2DialogPage::RouletteAmount, Warning);
		return;
	}
	default:
		OpenOptions(TEXT("这个柜台现在还没有开放。"), { TEXT("知道了") });
		return;
	}
}

bool AstudyPlayerController::HandleM2DialogOption(AMerchant* Merchant, int32 Index)
{
	if (!Merchant || M2DialogPage == EStudyM2DialogPage::None || M2DialogMerchant.Get() != Merchant)
	{
		return false;
	}
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	if (!PS || !GS)
	{
		CloseM2MerchantState();
		return false;
	}

	if (M2DialogPage == EStudyM2DialogPage::RouletteColor)
	{
		if (Index >= 0 && Index <= 2)
		{
			const int32 Stake = M2DialogPendingStake;
			const EStudyRouletteColor Color = static_cast<EStudyRouletteColor>(Index);
			CloseM2MerchantState();
			RequestRouletteBet(Stake, Color);
		}
		else
		{
			CloseM2MerchantState();
		}
		return true;
	}

	// 其余页面只有 MerchantMain 会产生“选项”回调；金额页应走 HandleM2DialogNumber。
	if (M2DialogPage != EStudyM2DialogPage::MerchantMain)
	{
		return false;
	}

	switch (Merchant->Kind)
	{
	case EMerchantKind::MineGuide:
		CloseM2MerchantState();
		if (Index == 0 && PS->IsInMine()) { RequestMineAction(false); }
		return true;
	case EMerchantKind::BuyMineRight:
		if (Index == 0 && M2CanUseMineManager(GS, PS))
		{
			CloseM2MerchantState();
			RequestMineAction(true);
		}
		else
		{
			CloseM2MerchantState();
		}
		return true;
	case EMerchantKind::SellGold:
		if (Index == 0 && M2CanUseFence(GS, PS))
		{
			CloseM2MerchantState();
			RequestSellAllGold();
		}
		else
		{
			CloseM2MerchantState();
		}
		return true;
	case EMerchantKind::Bed:
		if (Index == 0 && (GS->GetPhase() == EGamePhase::InProgress
			|| GS->GetPhase() == EGamePhase::WaitingToStart))
		{
			const bool bWantsReady = !PS->IsReady();
			if (GS->GetPhase() == EGamePhase::WaitingToStart
				|| PS->IsReady() || PS->HasCompletedMandatoryBet())
			{
				CloseM2MerchantState();
				RequestSetReady(bWantsReady);
				return true;
			}
		}
		CloseM2MerchantState();
		return true;
	case EMerchantKind::LegitBuyer:
		if (Index == 0 && M2CanUseBuyer(GS, PS))
		{
			CloseM2MerchantState();
			RequestSellGoldToBuyer();
		}
		else
		{
			CloseM2MerchantState();
		}
		return true;
	case EMerchantKind::Banker:
		if (Index == 0)
		{
			if (AstudyGameState::LoanLimit - FMath::RoundToInt(PS->LoanBalance) <= 0)
			{
				ShowM2Message(Merchant->DisplayName, TEXT("你的欠款已经到 20,000 币上限，不能再借了。"));
			}
			else
			{
				OpenM2MerchantPage(EStudyM2DialogPage::BankerBorrowAmount);
			}
		}
		else if (Index == 1 && FMath::CeilToInt(PS->LoanBalance) > 0)
		{
			if (PS->Cash <= 0)
			{
				ShowM2Message(Merchant->DisplayName, TEXT("你手头没有现金，拿什么还？"));
			}
			else
			{
				OpenM2MerchantPage(EStudyM2DialogPage::BankerRepayAmount);
			}
		}
		else
		{
			CloseM2MerchantState();
		}
		return true;
	default:
		CloseM2MerchantState();
		return true;
	}
}

bool AstudyPlayerController::HandleM2DialogNumber(AMerchant* Merchant, float Value)
{
	if (!Merchant || M2DialogPage == EStudyM2DialogPage::None || M2DialogMerchant.Get() != Merchant)
	{
		return false;
	}
	const AstudyMultiplayerPlayerState* PS = GetPlayerState<AstudyMultiplayerPlayerState>();
	const AstudyGameState* GS = GetWorld() ? GetWorld()->GetGameState<AstudyGameState>() : nullptr;
	if (!PS || !GS)
	{
		CloseM2MerchantState();
		return false;
	}

	if (M2DialogPage == EStudyM2DialogPage::RouletteAmount)
	{
		if (!M2CanUseRoulette(GS, PS))
		{
			ShowM2Message(Merchant->DisplayName, TEXT("现在不能下注。"));
			return true;
		}
		const int32 Amount = FMath::RoundToInt(Value);
		const int32 MinStake = AstudyGameState::GetRouletteMinStakeForCash(PS->Cash);
		const int32 MaxStake = AstudyGameState::GetRouletteMaxStakeForCash(PS->Cash);
		if (Amount < MinStake || Amount > MaxStake)
		{
			OpenM2MerchantPage(EStudyM2DialogPage::RouletteAmount,
				FString::Printf(TEXT("下注额必须在 %d ~ %d 币之间（现金不足 500 时只能全押剩余现金）。"), MinStake, MaxStake));
			return true;
		}
		M2DialogPendingStake = Amount;
		OpenM2MerchantPage(EStudyM2DialogPage::RouletteColor);
		return true;
	}
	if (M2DialogPage == EStudyM2DialogPage::BankerBorrowAmount)
	{
		const int32 Room = FMath::Max(0, AstudyGameState::LoanLimit - FMath::RoundToInt(PS->LoanBalance));
		const int32 Amount = FMath::RoundToInt(Value);
		if (Room <= 0 || Amount <= 0 || Amount > Room)
		{
			OpenM2MerchantPage(EStudyM2DialogPage::BankerBorrowAmount,
				FString::Printf(TEXT("借款金额要在 1 ~ %d 币之间。"), Room));
			return true;
		}
		CloseM2MerchantState();
		RequestBorrowLoan(Amount);
		return true;
	}
	if (M2DialogPage == EStudyM2DialogPage::BankerRepayAmount)
	{
		const int32 Owed = FMath::CeilToInt(PS->LoanBalance);
		const int32 Payable = FMath::Min(PS->Cash, Owed);
		const int32 Amount = FMath::RoundToInt(Value);
		if (Payable <= 0 || Amount <= 0 || Amount > Payable)
		{
			OpenM2MerchantPage(EStudyM2DialogPage::BankerRepayAmount,
				FString::Printf(TEXT("还款金额要在 1 ~ %d 币之间。"), Payable));
			return true;
		}
		CloseM2MerchantState();
		RequestRepayLoan(Amount);
		return true;
	}
	return false;
}

void AstudyPlayerController::LogM2ClientSnapshot(const FString& Label) const
{
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!GS)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2][%s] Client：没有 AstudyGameState（NetMode=%d）"),
			*Label, static_cast<int32>(GetNetMode()));
		return;
	}

	UE_LOG(LogTemp, Log,
		TEXT("[M2][%s] Client：NetMode=%d IsLocalController=%d LocalSlot=%d | Phase=%d Day=%d Clock=%.2f Ready=%d/%d Rate=%.3f Multiplier=%.3f Strict=%.3f Quota=%.1f ShelfDay=%d Shelf=%d"),
		*Label, static_cast<int32>(GetNetMode()), IsLocalController() ? 1 : 0,
		LocalPS ? LocalPS->GetSlotIndex() : -1,
		static_cast<int32>(GS->GetPhase()), GS->GetDayIndex(), GS->GetClockMinutes(),
		GS->GetReadyPlayerCount(), AstudyGameState::MaxPlayers,
		GS->BlackMarketDailyRate, GS->BlackMarketMultiplier, GS->FenceStrictness,
		GS->BuyerQuotaGrams, GS->ShelfDay, GS->Shelf.Num());

	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		const AstudyMultiplayerPlayerState* PS = nullptr;
		for (APlayerState* Candidate : GS->PlayerArray)
		{
			const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(Candidate);
			if (StudyPS && StudyPS->GetSlotIndex() == Slot)
			{
				PS = StudyPS;
				break;
			}
		}

		if (!PS)
		{
			UE_LOG(LogTemp, Warning, TEXT("[M2][%s] Client：slot %d 缺失"), *Label, Slot);
			continue;
		}

		UE_LOG(LogTemp, Log,
			TEXT("[M2][%s] Client：slot=%d name=%s cash=%d gold=%.1f stash=%.2f carry=%.1f/%.1f bag=%d favor=%d loan=%.1f rights=%d bets=%d betDone=%d rejected=%d ready=%d alive=%d trips=%d profit=%d zone=%s mineTime=%.1f stop=%.1f lastRoulette=%d:%d:%d/%d"),
			*Label, Slot, *PS->GetPlayerName(), PS->Cash, PS->GoldGrams, PS->StashedGoldGrams,
			PS->CarriedWeightKg, PS->CarriedGoldGrams, PS->HandicraftBag.Num(), PS->FenceFavor, PS->LoanBalance,
			PS->RightsBoughtToday, PS->RouletteBetsToday, PS->bMandatoryBetDone ? 1 : 0, PS->bBuyerRejectedToday ? 1 : 0,
			PS->IsReady() ? 1 : 0, PS->IsAlive() ? 1 : 0, PS->MyTrips, PS->RouletteProfit,
			PS->IsInMine() ? TEXT("Mine") : TEXT("Camp"), PS->MineTimeLeft, PS->MineStopClockMinutes,
			PS->bHasRouletteResult ? 1 : 0, PS->LastRouletteNumber, PS->LastRouletteBetAmount, PS->LastRoulettePayout);
	}
}

bool AstudyPlayerController::ValidateM2ClientSnapshot(int32 Phase) const
{
#if !UE_BUILD_SHIPPING
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	FString Failure;

	auto Expect = [&Failure](bool bCondition, const TCHAR* What)
	{
		if (!bCondition && Failure.IsEmpty())
		{
			Failure = What;
		}
	};

	Expect(GS != nullptr, TEXT("GameState 不存在"));
	Expect(LocalPS != nullptr && LocalPS->GetSlotIndex() >= 0 && LocalPS->GetSlotIndex() < AstudyGameState::MaxPlayers,
		TEXT("本地 PlayerState 没有有效座位号"));
	if (!GS || !LocalPS)
	{
		if (!Failure.IsEmpty())
		{
			UE_LOG(LogTemp, Warning, TEXT("[M2Smoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		}
		return false;
	}

	// ---------------- 共享状态 ----------------
	Expect(GS->GetPhase() == EGamePhase::InProgress, TEXT("共享 Phase 不是 InProgress"));
	Expect(GS->PlayerArray.Num() == AstudyGameState::MaxPlayers, TEXT("客户端看到的 PlayerArray 不是 4 人"));

	const int32 ExpectedDay = (Phase == 3) ? 2 : 1;
	Expect(GS->GetDayIndex() == ExpectedDay, TEXT("共享 DayIndex 与预期不符"));
	Expect(GS->GetClockMinutes() >= AstudyGameState::DayStartMinutes && GS->GetClockMinutes() <= AstudyGameState::DayEndMinutes,
		TEXT("共享 ClockMinutes 不在 08:00~20:00"));
	if (Phase == 3)
	{
		Expect(GS->GetClockMinutes() < AstudyGameState::DayStartMinutes + 40.f, TEXT("换天后时钟没有回到 08:00 附近"));
	}

	Expect(GS->BlackMarketDailyRate >= AstudyGameState::BlackMarketDailyRateMin - 0.0001f
		&& GS->BlackMarketDailyRate <= AstudyGameState::BlackMarketDailyRateMax + 0.0001f,
		TEXT("共享 BlackMarketDailyRate 不在 0.55~0.75 随机区间"));
	Expect(FMath::IsNearlyEqual(GS->BlackMarketMultiplier, 1.f, 0.0001f), TEXT("共享 BlackMarketMultiplier 初始值不符"));
	if (Phase == 3)
	{
		Expect(GS->FenceStrictness >= AstudyGameState::FenceStrictnessMin - 0.0001f
			&& GS->FenceStrictness <= AstudyGameState::FenceStrictnessMax + 0.0001f,
			TEXT("第 2 天 FenceStrictness 不在 0.05~1 随机区间"));
	}
	else
	{
		Expect(FMath::IsNearlyEqual(GS->FenceStrictness, 0.f, 0.0001f), TEXT("第 1 天 FenceStrictness 应为 0"));
	}
	Expect(FMath::IsNearlyEqual(GS->BuyerQuotaGrams, 2000.f, 0.0001f), TEXT("共享 BuyerQuotaGrams 初始值不符"));
	Expect(GS->ShelfDay == 0 && GS->Shelf.Num() == 0, TEXT("共享 Shelf 应为空且 ShelfDay=0"));

	// ---------------- 四名玩家的独立状态 ----------------
	const AstudyMultiplayerPlayerState* BySlot[AstudyGameState::MaxPlayers] = { nullptr, nullptr, nullptr, nullptr };
	int32 SeenReady = 0;
	for (APlayerState* Candidate : GS->PlayerArray)
	{
		const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(Candidate);
		Expect(StudyPS != nullptr, TEXT("PlayerArray 里有非 AstudyMultiplayerPlayerState"));
		if (!StudyPS)
		{
			continue;
		}

		const int32 Slot = StudyPS->GetSlotIndex();
		Expect(Slot >= 0 && Slot < AstudyGameState::MaxPlayers && BySlot[Slot] == nullptr,
			TEXT("PlayerState 的 SlotIndex 不是唯一的 0-3"));
		if (Slot >= 0 && Slot < AstudyGameState::MaxPlayers && BySlot[Slot] == nullptr)
		{
			BySlot[Slot] = StudyPS;
			if (StudyPS->IsReady())
			{
				SeenReady++;
			}
		}
	}

	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		Expect(BySlot[Slot] != nullptr, TEXT("缺少某个座位的 PlayerState"));
	}
	Expect(GS->GetReadyPlayerCount() == SeenReady, TEXT("共享 ReadyPlayerCount 与实际准备人数不一致"));

	const bool bSeeded = (Phase == 1 || Phase == 2 || Phase == 3);
	const bool bDayResetDone = (Phase == 3);
	const int32 ExpectedReadyCount = (Phase == 1) ? 1 : 0;
	Expect(GS->GetReadyPlayerCount() == ExpectedReadyCount, TEXT("共享 ReadyPlayerCount 与当前阶段预期不符"));

	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		const AstudyMultiplayerPlayerState* PS = BySlot[Slot];
		if (!PS)
		{
			continue;
		}

		const bool bSeededAssetPlayer = bSeeded && Slot == 1;
		const bool bPendingDailyMarkers = (Phase == 1 || Phase == 2) && Slot == 0;
		const bool bExpectedReady = (Phase == 1) && Slot == 0;
		const bool bAlive = PS->IsAlive();

		Expect(bAlive, TEXT("PlayerState bAlive 初始应为 true"));
		Expect(PS->GetZone() == EStudyPlayerZone::Camp, TEXT("M2 状态冒烟期间不应有人离开营地"));
		Expect(PS->IsReady() == bExpectedReady, TEXT("某人的 bReady 与阶段预期不符"));
		Expect(PS->RightsBoughtToday == (bPendingDailyMarkers ? 1 : 0), TEXT("RightsBoughtToday 未按预期复制/清零"));
		Expect(PS->RouletteBetsToday == (bPendingDailyMarkers ? 1 : 0), TEXT("RouletteBetsToday 未按预期复制/清零"));
		Expect(PS->bBuyerRejectedToday == bPendingDailyMarkers, TEXT("bBuyerRejectedToday 未按预期复制/清零"));

		if (bSeededAssetPlayer)
		{
			Expect(PS->Cash == 3456, TEXT("slot1 的 Cash 没有正确复制/跨天保留"));
			Expect(FMath::IsNearlyEqual(PS->GoldGrams, 12.5f, 0.001f), TEXT("slot1 的 GoldGrams 没有正确复制/跨天保留"));
			Expect(FMath::IsNearlyEqual(PS->StashedGoldGrams, 3.25f, 0.001f), TEXT("slot1 的 StashedGoldGrams 没有正确复制/跨天保留"));
			// 旧冒烟在 slot1 种下 1000 欠款：第 1 天复制 1000，换天时按 v4.0 滚 10% 利息为 1100。
			Expect(FMath::IsNearlyEqual(PS->LoanBalance, (Phase == 3) ? 1100.f : 1000.f, 0.01f),
				TEXT("slot1 的 LoanBalance 没有正确复制/换天滚息"));
			Expect(PS->FenceFavor == 48, TEXT("slot1 的 FenceFavor 没有正确复制/跨天保留"));
			Expect(PS->MyTrips == 2 && PS->RouletteProfit == -125, TEXT("slot1 的赛季统计没有正确复制/跨天保留"));
			Expect(PS->HandicraftBag.Num() == 1, TEXT("slot1 的工艺品背包数量不是 1"));
			if (PS->HandicraftBag.Num() == 1)
			{
				const FHandicraftItem& Item = PS->HandicraftBag[0];
				Expect(Item.Category == 2, TEXT("背包道具 Category 复制不符"));
				Expect(FMath::IsNearlyEqual(Item.NominalGrams, 10.f, 0.001f), TEXT("背包道具 NominalGrams 复制不符"));
				Expect(FMath::IsNearlyEqual(Item.RealPurity, 0.5f, 0.001f), TEXT("背包道具 RealPurity 复制不符"));
				Expect(FMath::IsNearlyEqual(Item.DeclaredPurity, 0.75f, 0.001f), TEXT("背包道具 DeclaredPurity 复制不符"));
				Expect(Item.Price == 4321, TEXT("背包道具 Price 复制不符"));
				Expect(Item.bAppraised, TEXT("背包道具 bAppraised 复制不符"));
				Expect(Item.SalesPitch == TEXT("M2 smoke item"), TEXT("背包道具 SalesPitch 复制不符"));
			}
		}
		else
		{
			Expect(PS->Cash == AstudyGameState::StartingCash, TEXT("非种子玩家的 Cash 初始值不是 4000"));
			Expect(FMath::IsNearlyEqual(PS->GoldGrams, 0.f, 0.001f), TEXT("非种子玩家的 GoldGrams 初始值不是 0"));
			Expect(FMath::IsNearlyEqual(PS->StashedGoldGrams, 0.f, 0.001f), TEXT("非种子玩家的 StashedGoldGrams 初始值不是 0"));
			Expect(FMath::IsNearlyEqual(PS->LoanBalance, 0.f, 0.001f), TEXT("非种子玩家的 LoanBalance 初始值不是 0"));
			Expect(PS->FenceFavor == AstudyGameState::StartingFenceFavor, TEXT("非种子玩家的 FenceFavor 初始值不是 60"));
			Expect(PS->MyTrips == 0 && PS->RouletteProfit == 0, TEXT("非种子玩家的赛季统计初始值不是 0"));
			Expect(PS->HandicraftBag.Num() == 0, TEXT("非种子玩家的工艺品背包初始值不是空"));
		}
	}

	// bSeededAssetPlayer 在 Phase 3 也必须仍然是 true（slot1 的资产跨天保留）。
	// 上面的分支已按 bSeeded 覆盖 Phase 3；这里用一条显式断言记录该规则。
	Expect(!bDayResetDone || (BySlot[1] && BySlot[1]->Cash == 3456), TEXT("换天后 slot1 的跨天资产丢失"));

	if (!Failure.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2Smoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2Smoke] Client 校验通过 Phase=%d（本地 slot=%d）"), Phase, LocalPS->GetSlotIndex());
	return true;
#else
	return false;
#endif
}

void AstudyPlayerController::ClientM2SmokeRequestReady_Implementation(bool bWantsReady)
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTemp, Log, TEXT("[M2Smoke] 客户端收到服务器测试请求：调用 RequestSetReady(%d)"), bWantsReady ? 1 : 0);
	RequestSetReady(bWantsReady);
#endif
}

void AstudyPlayerController::ClientM2SmokeReportState_Implementation(int32 Phase)
{
#if !UE_BUILD_SHIPPING
	// Camp 关卡比测试空图重，最后加入的客户端可能还没收到自己的 PlayerState 就收到报告请求。
	// 缺状态时稍后重试，不把“还在初始复制”误判成状态错误。
	if (!GetPlayerState<AstudyMultiplayerPlayerState>() || !GetWorld() || !GetWorld()->GetGameState<AstudyGameState>())
	{
		FTimerHandle RetryHandle;
		GetWorldTimerManager().SetTimer(RetryHandle, FTimerDelegate::CreateWeakLambda(this, [this, Phase]()
		{
			ClientM2SmokeReportState(Phase);
		}), 0.5f, false);
		return;
	}
	LogM2ClientSnapshot(FString::Printf(TEXT("ReportPhase%d"), Phase));
	const bool bSnapshotOk = ValidateM2ClientSnapshot(Phase);
	ServerM2SmokeAck(Phase, bSnapshotOk);
#endif
}

void AstudyPlayerController::ServerM2SmokeAck_Implementation(int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (GM)
	{
		GM->HandleM2SmokeAck(this, Phase, bSnapshotOk);
	}
#endif
}

void AstudyPlayerController::LogM2WorldSnapshot(const FString& Label) const
{
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	if (!GS)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2WorldSmoke][%s] Client：没有 GameState"), *Label);
		return;
	}

	UE_LOG(LogTemp, Log,
		TEXT("[M2WorldSmoke][%s] Client：NetMode=%d Map=%s Day=%d Clock=%.2f Ready=%d/%d | 以下按座位列出复制状态与本端看到的角色位置"),
		*Label, static_cast<int32>(GetNetMode()), *World->GetMapName(), GS->GetDayIndex(), GS->GetClockMinutes(),
		GS->GetReadyPlayerCount(), AstudyGameState::MaxPlayers);

	for (int32 Seat = 0; Seat < AstudyGameState::MaxPlayers; ++Seat)
	{
		const AstudyMultiplayerPlayerState* PS = nullptr;
		for (APlayerState* Candidate : GS->PlayerArray)
		{
			const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(Candidate);
			if (StudyPS && StudyPS->GetSlotIndex() == Seat)
			{
				PS = StudyPS;
				break;
			}
		}

		FVector CharacterLocation = FVector::ZeroVector;
		bool bHasCharacter = false;
		for (TActorIterator<AstudyCharacter> It(World); It; ++It)
		{
			const AstudyMultiplayerPlayerState* CharPS = It->GetPlayerState<AstudyMultiplayerPlayerState>();
			if (CharPS && CharPS->GetSlotIndex() == Seat)
			{
				CharacterLocation = It->GetActorLocation();
				bHasCharacter = true;
				break;
			}
		}

		if (!PS)
		{
			UE_LOG(LogTemp, Warning, TEXT("[M2WorldSmoke][%s] Client：slot %d 没有 PlayerState"), *Label, Seat);
			continue;
		}

		UE_LOG(LogTemp, Log,
			TEXT("[M2WorldSmoke][%s] Client：slot=%d zone=%s cash=%d rights=%d trips=%d mineTime=%.1f stop=%.1f ready=%d pawnFound=%d loc=%s"),
			*Label, Seat, PS->IsInMine() ? TEXT("Mine") : TEXT("Camp"), PS->Cash,
			PS->RightsBoughtToday, PS->MyTrips, PS->MineTimeLeft, PS->MineStopClockMinutes,
			PS->IsReady() ? 1 : 0, bHasCharacter ? 1 : 0, *CharacterLocation.ToCompactString());
	}
}

bool AstudyPlayerController::ValidateM2WorldSnapshot(int32 Phase) const
{
#if !UE_BUILD_SHIPPING
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	FString Failure;

	auto Expect = [&Failure](bool bCondition, const TCHAR* What)
	{
		if (!bCondition && Failure.IsEmpty())
		{
			Failure = What;
		}
	};

	Expect(GS != nullptr, TEXT("GameState 不存在"));
	Expect(LocalPS != nullptr, TEXT("本地 PlayerState 不存在"));
	Expect(Phase >= 0 && Phase <= 4, TEXT("未知的共享世界冒烟阶段"));
	if (!GS || !LocalPS || Phase < 0 || Phase > 4)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2WorldSmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	Expect(World->GetMapName().Contains(TEXT("Camp")), TEXT("当前客户端不在 Camp 地图里"));
	Expect(GS->GetPhase() == EGamePhase::InProgress, TEXT("共享 Phase 不是 InProgress"));
	Expect(GS->PlayerArray.Num() == AstudyGameState::MaxPlayers, TEXT("客户端看到的 PlayerArray 不是 4 人"));
	Expect(GS->GetDayIndex() == (Phase == 4 ? 2 : 1), TEXT("DayIndex 与共享世界阶段预期不符"));
	Expect(GS->GetReadyPlayerCount() == 0, TEXT("共享世界冒烟期间 ReadyCount 应一直为 0"));

	// 每阶段预期：[Phase][Slot]。0=营地，1=矿洞。
	static const bool bMine[5][4] = {
		{ false, false, false, false },
		{ true,  false, false, false },
		{ false, true,  false, false },
		{ false, false, false, false },
		{ false, false, false, false }
	};
	static const int32 ExpectedCash[5][4] = {
		{ 4000, 4000, 4000, 4000 },
		{ 0,    4000, 4000, 4000 },
		{ 0,    0,    4000, 4000 },
		{ 0,    0,    4000, 4000 },
		{ 0,    0,    0,    4000 }
	};
	static const int32 ExpectedRights[5][4] = {
		{ 0, 0, 0, 0 },
		{ 1, 0, 0, 0 },
		{ 1, 1, 0, 0 },
		{ 1, 1, 0, 0 },
		{ 0, 0, 0, 0 }
	};
	static const int32 ExpectedTrips[5][4] = {
		{ 0, 0, 0, 0 },
		{ 1, 0, 0, 0 },
		{ 1, 1, 0, 0 },
		{ 1, 1, 0, 0 },
		{ 1, 1, 1, 0 }
	};

	const AstudyMultiplayerPlayerState* BySlot[AstudyGameState::MaxPlayers] = { nullptr, nullptr, nullptr, nullptr };
	for (APlayerState* Candidate : GS->PlayerArray)
	{
		const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(Candidate);
		Expect(StudyPS != nullptr, TEXT("PlayerArray 里有非 AstudyMultiplayerPlayerState"));
		if (!StudyPS)
		{
			continue;
		}
		const int32 Seat = StudyPS->GetSlotIndex();
		Expect(Seat >= 0 && Seat < AstudyGameState::MaxPlayers && BySlot[Seat] == nullptr,
			TEXT("PlayerState 的 SlotIndex 不是唯一的 0-3"));
		if (Seat >= 0 && Seat < AstudyGameState::MaxPlayers && BySlot[Seat] == nullptr)
		{
			BySlot[Seat] = StudyPS;
		}
	}

	for (int32 Seat = 0; Seat < AstudyGameState::MaxPlayers; ++Seat)
	{
		const AstudyMultiplayerPlayerState* PS = BySlot[Seat];
		Expect(PS != nullptr, TEXT("缺少某个座位的 PlayerState"));
		if (!PS)
		{
			continue;
		}

		const bool bExpectMine = bMine[Phase][Seat];
		Expect(PS->IsInMine() == bExpectMine, TEXT("某人的 Zone 与阶段预期不符"));
		Expect(PS->Cash == ExpectedCash[Phase][Seat], TEXT("某人的 Cash 与阶段预期不符"));
		Expect(PS->RightsBoughtToday == ExpectedRights[Phase][Seat], TEXT("某人的 RightsBoughtToday 与阶段预期不符"));
		Expect(PS->MyTrips == ExpectedTrips[Phase][Seat], TEXT("某人的 MyTrips 与阶段预期不符"));
		Expect(!PS->IsReady(), TEXT("共享世界冒烟期间有人处于已准备状态"));

		if (bExpectMine)
		{
			Expect(PS->MineTimeLeft > 150.f && PS->MineTimeLeft <= AstudyGameState::MineDurationSeconds,
				TEXT("矿洞倒计时不在预期的 150~180 秒窗口"));
			Expect(PS->MineStopClockMinutes > GS->GetClockMinutes(), TEXT("矿洞收工时间应晚于当前共享时钟"));
		}
		else
		{
			Expect(PS->MineTimeLeft == 0.f && PS->MineStopClockMinutes == 0.f, TEXT("不在矿洞的人不应有开采倒计时"));
		}

		// 位置也校验：每个客户端都应看到对应座位在正确区域（证明确实只传送了那个人）。
		FVector CharacterLocation = FVector::ZeroVector;
		bool bHasCharacter = false;
		for (TActorIterator<AstudyCharacter> It(World); It; ++It)
		{
			const AstudyMultiplayerPlayerState* CharPS = It->GetPlayerState<AstudyMultiplayerPlayerState>();
			if (CharPS && CharPS->GetSlotIndex() == Seat)
			{
				CharacterLocation = It->GetActorLocation();
				bHasCharacter = true;
				break;
			}
		}
		Expect(bHasCharacter, TEXT("客户端少看到了一个角色"));
		if (bHasCharacter)
		{
			if (bExpectMine)
			{
				Expect(CharacterLocation.Y > 6000.f
					&& FVector::Dist2D(CharacterLocation, FVector(0.f, 6500.f, 0.f)) < 450.f,
					TEXT("该在矿洞的角色没有出现在矿洞区域"));
			}
			else
			{
				Expect(FMath::Abs(CharacterLocation.Y) < 1500.f, TEXT("该在营地的角色没有出现在营地区域"));
			}
		}
	}

	if (!Failure.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2WorldSmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] Client 校验通过 Phase=%d（本地 slot=%d）"), Phase, LocalPS->GetSlotIndex());
	return true;
#else
	return false;
#endif
}

void AstudyPlayerController::ClientM2WorldSmokeMineAction_Implementation(bool bEnterMine)
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTemp, Log, TEXT("[M2WorldSmoke] 客户端收到服务器测试请求：RequestMineAction(%d)"), bEnterMine ? 1 : 0);
	RequestMineAction(bEnterMine);
#endif
}

void AstudyPlayerController::ClientM2WorldSmokeReport_Implementation(int32 Phase)
{
#if !UE_BUILD_SHIPPING
	// 最后一两个客户端可能还在接收初始复制（矿块多，重建本端网格需要时间）：
	// 本地 PlayerState 尚未到时先不 ACK，稍后重试同阶段报告，避免把“还在初始化”误判成状态错误。
	if (!GetPlayerState<AstudyMultiplayerPlayerState>() || !GetWorld() || !GetWorld()->GetGameState<AstudyGameState>())
	{
		FTimerHandle RetryHandle;
		GetWorldTimerManager().SetTimer(RetryHandle,
			FTimerDelegate::CreateWeakLambda(this, [this, Phase]() { ClientM2WorldSmokeReport(Phase); }), 0.5f, false);
		return;
	}

	LogM2WorldSnapshot(FString::Printf(TEXT("ReportPhase%d"), Phase));
	const bool bSnapshotOk = ValidateM2WorldSnapshot(Phase);
	ServerM2WorldSmokeAck(Phase, bSnapshotOk);
#endif
}

void AstudyPlayerController::ServerM2WorldSmokeAck_Implementation(int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr;
	if (GM)
	{
		GM->HandleM2WorldSmokeAck(this, Phase, bSnapshotOk);
	}
#endif
}

void AstudyPlayerController::LogM2DigSnapshot(const FString& Label) const
{
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	int32 VolumeCount = 0;
	int32 HoleTotal = 0;
	for (TActorIterator<ADigVolume> It(World); It; ++It)
	{
		VolumeCount++;
		HoleTotal += It->DigHoles.Num();
	}
	int32 DropCount = 0;
	for (TActorIterator<ADropItem> It(World); It; ++It)
	{
		DropCount++;
	}
	UE_LOG(LogTemp, Log,
		TEXT("[M2DigSmoke][%s] Client：Map=%s LocalSlot=%d Volumes=%d TotalDigHoles=%d Drops=%d | LocalCarriedKg=%.3f LocalCarriedGold=%.3f"),
		*Label, World ? *World->GetMapName() : TEXT("?"), LocalPS ? LocalPS->GetSlotIndex() : -1,
		VolumeCount, HoleTotal, DropCount,
		LocalPS ? LocalPS->CarriedWeightKg : 0.f, LocalPS ? LocalPS->CarriedGoldGrams : 0.f);
}

bool AstudyPlayerController::ValidateM2DigSnapshot(int32 Phase, int32 ExpectedHoles, int32 ExpectedDrops, float ExpectedWeight, float ExpectedGold) const
{
#if !UE_BUILD_SHIPPING
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	FString Failure;
	int32 VolumeCount = 0;
	int32 HoleTotal = 0;
	for (TActorIterator<ADigVolume> It(World); It; ++It)
	{
		VolumeCount++;
		HoleTotal += It->DigHoles.Num();
	}
	int32 DropCount = 0;
	for (TActorIterator<ADropItem> It(World); It; ++It)
	{
		DropCount++;
	}
	const AstudyMultiplayerPlayerState* Slot0 = nullptr;
	if (GS)
	{
		for (APlayerState* Candidate : GS->PlayerArray)
		{
			const AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(Candidate);
			if (PS && PS->GetSlotIndex() == 0)
			{
				Slot0 = PS;
				break;
			}
		}
	}

	auto Expect = [&Failure](bool bCondition, const TCHAR* What)
	{
		if (!bCondition && Failure.IsEmpty()) { Failure = What; }
	};
	Expect(World && World->GetMapName().Contains(TEXT("Camp")), TEXT("不在 Camp"));
	Expect(VolumeCount > 0, TEXT("客户端没有收到任何复制的 DigVolume"));
	Expect(HoleTotal == ExpectedHoles, TEXT("客户端的 DigHoles 总数与服务器不一致"));
	Expect(DropCount == ExpectedDrops, TEXT("客户端的掉落物数量与服务器不一致"));
	Expect(Slot0 != nullptr, TEXT("看不到 slot0 的 PlayerState"));
	if (Slot0)
	{
		Expect(Slot0->IsInMine(), TEXT("slot0 应在矿洞"));
		Expect(FMath::IsNearlyEqual(Slot0->CarriedWeightKg, ExpectedWeight, 0.002f), TEXT("slot0 背负重量与服务器不一致"));
		Expect(FMath::IsNearlyEqual(Slot0->CarriedGoldGrams, ExpectedGold, 0.02f), TEXT("slot0 背负含金与服务器不一致"));
	}
	Expect(Phase >= 0 && Phase <= 2, TEXT("未知的 M2DigSmoke 阶段"));
	if (Phase == 0)
	{
		Expect(ExpectedHoles == 0 && ExpectedDrops == 0, TEXT("初始阶段服务器期望值不为 0"));
	}
	else if (Phase == 1)
	{
		Expect(ExpectedHoles > 0 && ExpectedDrops > 0, TEXT("挖掘阶段服务器未产生洞或掉落"));
	}
	else if (Phase == 2)
	{
		Expect(ExpectedHoles > 0 && ExpectedDrops >= 0 && ExpectedWeight > 0.f, TEXT("拾取阶段期望值异常"));
	}

	if (!Failure.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2DigSmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2DigSmoke] Client 校验通过 Phase=%d（Volumes=%d holes=%d drops=%d LocalSlot=%d）"),
		Phase, VolumeCount, HoleTotal, DropCount, LocalPS ? LocalPS->GetSlotIndex() : -1);
	return true;
#else
	return false;
#endif
}

void AstudyPlayerController::ClientM2DigSmokeDig_Implementation(FVector AimPoint)
{
#if !UE_BUILD_SHIPPING
	if (AstudyCharacter* StudyCharacter = Cast<AstudyCharacter>(GetPawn()))
	{
		StudyCharacter->RequestDigAtAimPoint(AimPoint);
	}
#endif
}

void AstudyPlayerController::ClientM2DigSmokePickup_Implementation(ADropItem* TargetDrop)
{
#if !UE_BUILD_SHIPPING
	if (AstudyCharacter* StudyCharacter = Cast<AstudyCharacter>(GetPawn()))
	{
		StudyCharacter->RequestPickupDrop(TargetDrop);
	}
#endif
}

void AstudyPlayerController::ClientM2DigSmokeReport_Implementation(int32 Phase, int32 ExpectedHoles, int32 ExpectedDrops, float ExpectedWeight, float ExpectedGold)
{
#if !UE_BUILD_SHIPPING
	if (!GetPlayerState<AstudyMultiplayerPlayerState>() || !GetWorld() || !GetWorld()->GetGameState<AstudyGameState>())
	{
		FTimerHandle RetryHandle;
		GetWorldTimerManager().SetTimer(RetryHandle, FTimerDelegate::CreateWeakLambda(this,
			[this, Phase, ExpectedHoles, ExpectedDrops, ExpectedWeight, ExpectedGold]()
			{
				ClientM2DigSmokeReport(Phase, ExpectedHoles, ExpectedDrops, ExpectedWeight, ExpectedGold);
			}), 0.5f, false);
		return;
	}
	LogM2DigSnapshot(FString::Printf(TEXT("ReportPhase%d"), Phase));
	const bool bOk = ValidateM2DigSnapshot(Phase, ExpectedHoles, ExpectedDrops, ExpectedWeight, ExpectedGold);
	ServerM2DigSmokeAck(Phase, bOk);
#endif
}

void AstudyPlayerController::ServerM2DigSmokeAck_Implementation(int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleM2DigSmokeAck(this, Phase, bSnapshotOk);
	}
#endif
}

void AstudyPlayerController::ClientM2DigSmokeUnload_Implementation()
{
#if !UE_BUILD_SHIPPING
	RequestUnload();
#endif
}

void AstudyPlayerController::ClientM2DigSmokeSellAllGold_Implementation()
{
#if !UE_BUILD_SHIPPING
	RequestSellAllGold();
#endif
}

bool AstudyPlayerController::ValidateM2DailySnapshot(int32 Phase) const
{
#if !UE_BUILD_SHIPPING
	const UWorld* World = GetWorld();
	const AstudyGameState* GS = World ? World->GetGameState<AstudyGameState>() : nullptr;
	const AstudyMultiplayerPlayerState* LocalPS = GetPlayerState<AstudyMultiplayerPlayerState>();
	FString Failure;
	auto Expect = [&Failure](bool bCondition, const TCHAR* What)
	{
		if (!bCondition && Failure.IsEmpty())
		{
			Failure = What;
		}
	};

	Expect(GS != nullptr, TEXT("GameState 不存在"));
	Expect(LocalPS != nullptr, TEXT("本地 PlayerState 不存在"));
	Expect(Phase == 1 || Phase == 2, TEXT("未知的 M2DailySmoke 阶段"));
	if (!GS || !LocalPS || (Phase != 1 && Phase != 2))
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2DailySmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	Expect(GS->GetPhase() == EGamePhase::InProgress, TEXT("Phase 不是 InProgress"));
	Expect(GS->PlayerArray.Num() == AstudyGameState::MaxPlayers, TEXT("客户端看到的 PlayerArray 不是 4 人"));
	Expect(GS->GetReadyPlayerCount() == 0, TEXT("共享 ReadyPlayerCount 应为 0"));
	Expect(GS->BlackMarketDailyRate >= AstudyGameState::BlackMarketDailyRateMin - 0.0001f
		&& GS->BlackMarketDailyRate <= AstudyGameState::BlackMarketDailyRateMax + 0.0001f,
		TEXT("黑市日价不在 0.55~0.75 区间"));
	Expect(FMath::IsNearlyEqual(GS->BlackMarketMultiplier, 1.f, 0.0001f), TEXT("市场乘数应为 1"));
	Expect(GS->ShelfDay == 0 && GS->Shelf.Num() == 0, TEXT("货架未迁入，仍应为空"));

	const AstudyMultiplayerPlayerState* BySlot[AstudyGameState::MaxPlayers] = { nullptr, nullptr, nullptr, nullptr };
	for (APlayerState* Candidate : GS->PlayerArray)
	{
		const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(Candidate);
		Expect(StudyPS != nullptr, TEXT("PlayerArray 里有非 AstudyMultiplayerPlayerState"));
		if (!StudyPS)
		{
			continue;
		}
		const int32 Slot = StudyPS->GetSlotIndex();
		Expect(Slot >= 0 && Slot < AstudyGameState::MaxPlayers && BySlot[Slot] == nullptr,
			TEXT("SlotIndex 不是唯一的 0-3"));
		if (Slot >= 0 && Slot < AstudyGameState::MaxPlayers && BySlot[Slot] == nullptr)
		{
			BySlot[Slot] = StudyPS;
		}
	}
	for (int32 Slot = 0; Slot < AstudyGameState::MaxPlayers; ++Slot)
	{
		Expect(BySlot[Slot] != nullptr, TEXT("缺少某个座位的 PlayerState"));
	}
	const AstudyMultiplayerPlayerState* S0 = BySlot[0];
	const AstudyMultiplayerPlayerState* S1 = BySlot[1];
	const AstudyMultiplayerPlayerState* S2 = BySlot[2];
	const AstudyMultiplayerPlayerState* S3 = BySlot[3];
	if (!S0 || !S1 || !S2 || !S3)
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2DailySmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	if (Phase == 1)
	{
		// 第一注通过客户端 RPC 完成后的复制状态：slot0 已中 2 倍；slot1 已下矿并携带 25g。
		Expect(GS->GetDayIndex() == 1, TEXT("首注阶段应为第 1 天"));
		Expect(GS->GetClockMinutes() < AstudyGameState::DayEndMinutes - 0.01f, TEXT("首注阶段尚未到 20:00"));
		Expect(FMath::IsNearlyEqual(GS->FenceStrictness, 0.f, 0.0001f), TEXT("第 1 天严格度应为 0"));
		Expect(FMath::IsNearlyEqual(GS->BuyerQuotaGrams, 2000.f, 0.01f), TEXT("首注阶段买家额度应仍为 2000"));

		Expect(S0->Cash == 4500, TEXT("[首注] slot0 Cash 应为 4500"));
		Expect(S0->RouletteBetsToday == 1, TEXT("[首注] slot0 RouletteBetsToday 应为 1"));
		Expect(S0->bMandatoryBetDone, TEXT("[首注] slot0 强制注应已完成"));
		Expect(S0->RouletteProfit == 500, TEXT("[首注] slot0 RouletteProfit 应为 +500"));
		Expect(S0->bHasRouletteResult && S0->LastRouletteNumber == 1, TEXT("[首注] slot0 最近结果应为 1 号"));
		Expect(S0->LastRouletteBetAmount == 500 && S0->LastRouletteBetColor == EStudyRouletteColor::Red,
			TEXT("[首注] slot0 最近下注应为 红 500"));
		Expect(S0->LastRouletteResultColor == EStudyRouletteColor::Red && S0->LastRoulettePayout == 1000,
			TEXT("[首注] slot0 最近结果应为红/返还 1000"));
		Expect(!S0->IsInMine() && !S0->IsReady() && S0->RightsBoughtToday == 0, TEXT("[首注] slot0 应在营地、未准备、开采 0 次"));

		Expect(S1->Cash == 2000 && S1->IsInMine(), TEXT("[首注] slot1 应已下矿且现金 2000"));
		Expect(S1->RightsBoughtToday == 1 && S1->MyTrips == 1, TEXT("[首注] slot1 开采次数/总下矿应为 1"));
		Expect(FMath::IsNearlyEqual(S1->CarriedWeightKg, 5.f, 0.01f)
			&& FMath::IsNearlyEqual(S1->CarriedGoldGrams, 25.f, 0.01f),
			TEXT("[首注] slot1 背负/含金 5kg/25g 未正确复制"));
		Expect(S1->GoldGrams == 0.f && S1->StashedGoldGrams == 0.f, TEXT("[首注] slot1 不应已有库存/暂存黄金"));
		Expect(S1->RouletteBetsToday == 0 && !S1->bMandatoryBetDone, TEXT("[首注] slot1 不应已完成强制注"));

		Expect(S2->Cash == 4000 && S2->RouletteBetsToday == 0 && !S2->bMandatoryBetDone,
			TEXT("[首注] slot2 初始资产/强制注不符"));
		Expect(S3->Cash == 4000 && S3->RouletteBetsToday == 0 && !S3->bMandatoryBetDone,
			TEXT("[首注] slot3 初始资产/强制注不符"));
	}
	else
	{
		// 换天后的复制状态：市场重置、贷款滚息、金重/现金/盈亏保留、当日次数与轮盘结果清零。
		Expect(GS->GetDayIndex() == 2, TEXT("[次日] 应为第 2 天"));
		Expect(GS->GetClockMinutes() >= AstudyGameState::DayStartMinutes
			&& GS->GetClockMinutes() < AstudyGameState::DayStartMinutes + 45.f,
			TEXT("[次日] 时钟没有回到 08:00 附近"));
		Expect(GS->FenceStrictness >= AstudyGameState::FenceStrictnessMin - 0.0001f
			&& GS->FenceStrictness <= AstudyGameState::FenceStrictnessMax + 0.0001f,
			TEXT("[次日] 第 2 天严格度不在 0.05~1"));
		Expect(FMath::IsNearlyEqual(GS->BuyerQuotaGrams, 300.f, 0.01f), TEXT("[次日] 买家额度应补到 300"));

		Expect(S0->Cash == 4500 && FMath::IsNearlyEqual(S0->GoldGrams, 2.f, 0.001f), TEXT("[次日] slot0 现金/库存未保留"));
		Expect(S0->RouletteProfit == 500 && FMath::IsNearlyEqual(S0->LoanBalance, 1100.f, 0.01f),
			TEXT("[次日] slot0 盈亏/滚息后贷款不符"));
		Expect(S0->RouletteBetsToday == 0 && S0->RightsBoughtToday == 0 && !S0->bMandatoryBetDone && !S0->bBuyerRejectedToday,
			TEXT("[次日] slot0 当日次数/强制注/买家拒绝标记未重置"));
		Expect(!S0->bHasRouletteResult && S0->LastRouletteNumber == -1 && S0->LastRouletteBetAmount == 0
			&& S0->LastRoulettePayout == 0, TEXT("[次日] slot0 轮盘结果字段未清空"));

		Expect(S1->Cash == 0 && FMath::IsNearlyEqual(S1->GoldGrams, 25.f, 0.001f), TEXT("[次日] slot1 晚归后现金/入库黄金不符"));
		Expect(S1->StashedGoldGrams == 0.f && S1->CarriedWeightKg == 0.f && S1->CarriedGoldGrams == 0.f,
			TEXT("[次日] slot1 暂存/背负未清空"));
		Expect(!S1->IsInMine() && S1->RightsBoughtToday == 0 && S1->RouletteBetsToday == 0,
			TEXT("[次日] slot1 应回到营地且当日次数清零"));
		Expect(S1->bMandatoryBetDone && S1->MyTrips == 1, TEXT("[次日] slot1 应因现金为 0 自动完成强制注，且下矿总数保留"));

		Expect(S2->Cash == 21500 && S2->RouletteProfit == 17500, TEXT("[次日] slot2 现金/盈亏不符"));
		Expect(S2->RouletteBetsToday == 0 && !S2->bMandatoryBetDone, TEXT("[次日] slot2 当日下注清零但强制注不应沿用"));
		Expect(S3->Cash == 0 && S3->RouletteProfit == -300, TEXT("[次日] slot3 现金/盈亏不符"));
		Expect(S3->RouletteBetsToday == 0 && S3->bMandatoryBetDone, TEXT("[次日] slot3 现金为 0 应自动完成新一天强制注"));
	}

	if (!Failure.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("[M2DailySmoke] Client 校验失败 Phase=%d：%s"), Phase, *Failure);
		return false;
	}

	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] Client 校验通过 Phase=%d（本地 slot=%d）"), Phase, LocalPS->GetSlotIndex());
	return true;
#else
	return false;
#endif
}

void AstudyPlayerController::ClientM2DailySmokeBet_Implementation(int32 BetAmount, EStudyRouletteColor Color)
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 客户端收到测试请求：RequestRouletteBet(%s, %d)"),
		StudyRouletteColorName(Color), BetAmount);
	RequestRouletteBet(BetAmount, Color);
#endif
}

void AstudyPlayerController::ClientM2DailySmokeReady_Implementation(bool bWantsReady)
{
#if !UE_BUILD_SHIPPING
	UE_LOG(LogTemp, Log, TEXT("[M2DailySmoke] 客户端收到测试请求：RequestSetReady(%d)"), bWantsReady ? 1 : 0);
	RequestSetReady(bWantsReady);
#endif
}

void AstudyPlayerController::ClientM2DailySmokeReport_Implementation(int32 Phase)
{
#if !UE_BUILD_SHIPPING
	if (!GetPlayerState<AstudyMultiplayerPlayerState>() || !GetWorld() || !GetWorld()->GetGameState<AstudyGameState>())
	{
		FTimerHandle RetryHandle;
		GetWorldTimerManager().SetTimer(RetryHandle, FTimerDelegate::CreateWeakLambda(this, [this, Phase]()
		{
			ClientM2DailySmokeReport(Phase);
		}), 0.5f, false);
		return;
	}
	LogM2ClientSnapshot(FString::Printf(TEXT("DailyReportPhase%d"), Phase));
	const bool bSnapshotOk = ValidateM2DailySnapshot(Phase);
	ServerM2DailySmokeAck(Phase, bSnapshotOk);
#endif
}

void AstudyPlayerController::ServerM2DailySmokeAck_Implementation(int32 Phase, bool bSnapshotOk)
{
#if !UE_BUILD_SHIPPING
	if (AstudyMultiplayerGameMode* GM = GetWorld() ? Cast<AstudyMultiplayerGameMode>(GetWorld()->GetAuthGameMode()) : nullptr)
	{
		GM->HandleM2DailySmokeAck(this, Phase, bSnapshotOk);
	}
#endif
}

void AstudyPlayerController::ClientM2MerchantSmokeOpen_Implementation(uint8 KindValue)
{
#if !UE_BUILD_SHIPPING
	AstudyCharacter* M2Char = Cast<AstudyCharacter>(GetPawn());
	if (!M2Char || !GetWorld())
	{
		return;
	}
	for (TActorIterator<AMerchant> It(GetWorld()); It; ++It)
	{
		if (static_cast<uint8>(It->Kind) == KindValue && !It->IsHidden())
		{
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] Client slot=%d 打开商人「%s」kind=%d"),
				GetPlayerState<AstudyMultiplayerPlayerState>() ? GetPlayerState<AstudyMultiplayerPlayerState>()->GetSlotIndex() : -1,
				*It->DisplayName, static_cast<int32>(KindValue));
			BeginM2MerchantInteraction(*It, M2Char);
			UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke]   对话标题=「%s」 选项=%d 正文=%s"),
				*M2Char->GetDialogTitle(), M2Char->GetDialogOptions().Num(), *M2Char->GetDialogBody().ReplaceCharWithEscapedChar());
			return;
		}
	}
	UE_LOG(LogTemp, Error, TEXT("[M2MerchantSmoke] Client MERCHANT_NOT_FOUND kind=%d"), static_cast<int32>(KindValue));
#endif
}

void AstudyPlayerController::ClientM2MerchantSmokeChoose_Implementation(int32 Index)
{
#if !UE_BUILD_SHIPPING
	AstudyCharacter* M2Char = Cast<AstudyCharacter>(GetPawn());
	if (!M2Char)
	{
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] Client slot=%d 对话「%s」点击选项 %d（%d 个选项）"),
		GetPlayerState<AstudyMultiplayerPlayerState>() ? GetPlayerState<AstudyMultiplayerPlayerState>()->GetSlotIndex() : -1,
		*M2Char->GetDialogTitle(), Index, M2Char->GetDialogOptions().Num());
	const TArray<FString>& Options = M2Char->GetDialogOptions();
	for (int32 i = 0; i < Options.Num(); ++i)
	{
		UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke]   [%d] %s"), i, *Options[i]);
	}
	M2Char->ChooseDialogOption(Index);
#endif
}

void AstudyPlayerController::ClientM2MerchantSmokeNumber_Implementation(float Value)
{
#if !UE_BUILD_SHIPPING
	AstudyCharacter* M2Char = Cast<AstudyCharacter>(GetPawn());
	if (!M2Char)
	{
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] Client slot=%d 对话「%s」提交数字 %.1f"),
		GetPlayerState<AstudyMultiplayerPlayerState>() ? GetPlayerState<AstudyMultiplayerPlayerState>()->GetSlotIndex() : -1,
		*M2Char->GetDialogTitle(), Value);
	M2Char->DialogSubmitNumber(Value);
#endif
}

void AstudyPlayerController::ClientM2MerchantSmokeTeleport_Implementation(float X, float Y, float Z)
{
#if !UE_BUILD_SHIPPING
	if (AstudyCharacter* M2Char = Cast<AstudyCharacter>(GetPawn()))
	{
		const FVector Destination(X, Y, Z);
		UE_LOG(LogTemp, Log, TEXT("[M2MerchantSmoke] Client 测试把本地 Pawn 移到卸货区 %s"), *Destination.ToCompactString());
		M2Char->TeleportTo(Destination, M2Char->GetActorRotation(), false, true);
	}
#endif
}

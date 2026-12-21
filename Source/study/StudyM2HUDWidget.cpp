#include "StudyM2HUDWidget.h"
#include "studyPlayerController.h"
#include "studyGameState.h"
#include "studyMultiplayerPlayerState.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "GameFramework/PlayerController.h"
#include "Styling/CoreStyle.h"

namespace
{
	const FLinearColor M2Gold(0.97f, 0.78f, 0.34f, 1.f);
	const FLinearColor M2WarmWhite(0.95f, 0.93f, 0.87f, 1.f);
	const FLinearColor M2Dim(0.61f, 0.66f, 0.71f, 1.f);
	const FLinearColor M2Green(0.45f, 0.88f, 0.58f, 1.f);

	/** 使用 CoreStyle 默认字体（带 CJK 回退）。 */
	FSlateFontInfo M2Font(int32 Size, bool bBold = false)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
	}

	UTextBlock* MakeM2Text(UWidgetTree* Tree, const FString& Str, int32 Size,
		const FLinearColor& Color, bool bBold = false)
	{
		UTextBlock* Text = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
		Text->SetText(FText::FromString(Str));
		Text->SetFont(M2Font(Size, bBold));
		Text->SetColorAndOpacity(FSlateColor(Color));
		return Text;
	}

	UBorder* MakeM2Panel(UWidgetTree* Tree)
	{
		UBorder* Panel = Tree->ConstructWidget<UBorder>(UBorder::StaticClass());
		Panel->SetBrushColor(FLinearColor(0.015f, 0.02f, 0.028f, 0.84f));
		Panel->SetPadding(FMargin(18.f, 13.f));
		Panel->SetVisibility(ESlateVisibility::HitTestInvisible);
		return Panel;
	}

	void PlaceM2(UCanvasPanel* Canvas, UWidget* Widget, const FVector2D& Anchor,
		const FVector2D& Align, const FVector2D& Position)
	{
		if (UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(Canvas->AddChildToCanvas(Widget)))
		{
			CanvasSlot->SetAnchors(FAnchors(Anchor.X, Anchor.Y));
			CanvasSlot->SetAlignment(Align);
			CanvasSlot->SetAutoSize(true);
			CanvasSlot->SetPosition(Position);
		}
	}
}

TSharedRef<SWidget> UStudyM2HUDWidget::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		BuildLayout();
	}
	return Super::RebuildWidget();
}

void UStudyM2HUDWidget::BuildLayout()
{
	UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
	Root->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	WidgetTree->RootWidget = Root;

	// ---------------- 左上：共享时间 + 本地玩家的资产 ----------------
	UBorder* InfoPanel = MakeM2Panel(WidgetTree);
	{
		UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());

		Box->AddChildToVerticalBox(MakeM2Text(WidgetTree, TEXT("脏金 · 联机状态底座"), 14, M2Dim, true));

		ClockText = MakeM2Text(WidgetTree, TEXT("第 1 / 12 天 · 08:00"), 27, M2WarmWhite, true);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(ClockText)))
		{
			S->SetPadding(FMargin(0.f, 3.f, 0.f, 0.f));
		}

		ReadySummaryText = MakeM2Text(WidgetTree, TEXT("已准备 0 / 4"), 20, M2Gold, true);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(ReadySummaryText)))
		{
			S->SetPadding(FMargin(0.f, 3.f, 0.f, 9.f));
		}

		LocalNameText = MakeM2Text(WidgetTree, TEXT("你 · 等待入座"), 18, M2Gold, true);
		Box->AddChildToVerticalBox(LocalNameText);

		LocalStateText = MakeM2Text(WidgetTree, TEXT("状态：等待玩家状态复制"), 16, M2Dim);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(LocalStateText)))
		{
			S->SetPadding(FMargin(0.f, 2.f, 0.f, 2.f));
		}

		LocalZoneText = MakeM2Text(WidgetTree, TEXT("位置：营地"), 17, M2WarmWhite, true);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(LocalZoneText)))
		{
			S->SetPadding(FMargin(0.f, 0.f, 0.f, 5.f));
		}

		LocalCashText = MakeM2Text(WidgetTree, TEXT("现金  4,000 币"), 19, M2Gold, true);
		Box->AddChildToVerticalBox(LocalCashText);

		LocalGoldText = MakeM2Text(WidgetTree, TEXT("金重  0.0 g"), 17, M2WarmWhite);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(LocalGoldText)))
		{
			S->SetPadding(FMargin(0.f, 2.f, 0.f, 0.f));
		}

		LocalCarryText = MakeM2Text(WidgetTree, TEXT("背负  0.0 / 50.0 kg · 含金 0.0 g"), 16, M2WarmWhite);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(LocalCarryText)))
		{
			S->SetPadding(FMargin(0.f, 2.f, 0.f, 0.f));
		}

		InfoPanel->SetContent(Box);
	}
	PlaceM2(Root, InfoPanel, FVector2D(0.f, 0.f), FVector2D(0.f, 0.f), FVector2D(28.f, 26.f));

	// ---------------- 右上：四个座位各自的准备状态 ----------------
	UBorder* RosterPanel = MakeM2Panel(WidgetTree);
	{
		UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		Box->AddChildToVerticalBox(MakeM2Text(WidgetTree, TEXT("本局玩家"), 14, M2Dim, true));

		for (int32 Seat = 0; Seat < AstudyGameState::MaxPlayers; ++Seat)
		{
			UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());

			UTextBlock* Name = MakeM2Text(WidgetTree, FString::Printf(TEXT("Player%d"), Seat + 1), 19, M2Dim, true);
			USizeBox* NameBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			NameBox->SetWidthOverride(158.f);
			NameBox->AddChild(Name);
			Row->AddChildToHorizontalBox(NameBox);

			UTextBlock* State = MakeM2Text(WidgetTree, TEXT("空位"), 18, M2Dim, true);
			USizeBox* StateBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			StateBox->SetWidthOverride(88.f);
			StateBox->AddChild(State);
			Row->AddChildToHorizontalBox(StateBox);

			if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(Row)))
			{
				S->SetPadding(FMargin(0.f, 4.f, 0.f, 0.f));
			}

			PlayerNameTexts.Add(Name);
			PlayerStateTexts.Add(State);
		}

		RosterPanel->SetContent(Box);
	}
	PlaceM2(Root, RosterPanel, FVector2D(1.f, 0.f), FVector2D(1.f, 0.f), FVector2D(-28.f, 26.f));

	// ---------------- 底部中央：准备按钮 + 操作提示 ----------------
	UVerticalBox* ActionBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	ActionBox->SetVisibility(ESlateVisibility::SelfHitTestInvisible);

	ReadyButton = WidgetTree->ConstructWidget<UStudyM2ReadyButton>(UStudyM2ReadyButton::StaticClass());
	ReadyButton->SetBackgroundColor(FLinearColor(0.95f, 0.75f, 0.28f, 1.f));
	ReadyButton->SetIsEnabled(false);
	ReadyButtonText = MakeM2Text(WidgetTree, TEXT("等待入座…"), 22, FLinearColor(0.05f, 0.05f, 0.06f, 1.f), true);
	ReadyButton->AddChild(ReadyButtonText);
	ReadyButton->OnClicked.AddDynamic(this, &UStudyM2HUDWidget::OnReadyButtonClicked);

	EnterMineButton = WidgetTree->ConstructWidget<UStudyM2ReadyButton>(UStudyM2ReadyButton::StaticClass());
	EnterMineButton->SetBackgroundColor(FLinearColor(0.16f, 0.44f, 0.54f, 1.f));
	EnterMineButton->SetIsEnabled(false);
	EnterMineButtonText = MakeM2Text(WidgetTree, TEXT("等待入座…"), 22, M2WarmWhite, true);
	EnterMineButton->AddChild(EnterMineButtonText);
	EnterMineButton->OnClicked.AddDynamic(this, &UStudyM2HUDWidget::OnEnterMineButtonClicked);

	UHorizontalBox* ButtonRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	ButtonRow->AddChildToHorizontalBox(ReadyButton);
	if (UHorizontalBoxSlot* S = Cast<UHorizontalBoxSlot>(ButtonRow->AddChildToHorizontalBox(EnterMineButton)))
	{
		S->SetPadding(FMargin(14.f, 0.f, 0.f, 0.f));
	}
	if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(ActionBox->AddChildToVerticalBox(ButtonRow)))
	{
		S->SetHorizontalAlignment(HAlign_Center);
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 8.f));
	}

	UnloadButton = WidgetTree->ConstructWidget<UStudyM2ReadyButton>(UStudyM2ReadyButton::StaticClass());
	UnloadButton->SetBackgroundColor(FLinearColor(0.48f, 0.35f, 0.18f, 1.f));
	UnloadButton->SetIsEnabled(false);
	UnloadButtonText = MakeM2Text(WidgetTree, TEXT("卸货（H）"), 19, M2WarmWhite, true);
	UnloadButton->AddChild(UnloadButtonText);
	UnloadButton->OnClicked.AddDynamic(this, &UStudyM2HUDWidget::OnUnloadButtonClicked);

	SellButton = WidgetTree->ConstructWidget<UStudyM2ReadyButton>(UStudyM2ReadyButton::StaticClass());
	SellButton->SetBackgroundColor(FLinearColor(0.20f, 0.46f, 0.27f, 1.f));
	SellButton->SetIsEnabled(false);
	SellButtonText = MakeM2Text(WidgetTree, TEXT("卖金（J）"), 19, M2WarmWhite, true);
	SellButton->AddChild(SellButtonText);
	SellButton->OnClicked.AddDynamic(this, &UStudyM2HUDWidget::OnSellButtonClicked);

	UHorizontalBox* ServiceRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	ServiceRow->AddChildToHorizontalBox(UnloadButton);
	if (UHorizontalBoxSlot* S = Cast<UHorizontalBoxSlot>(ServiceRow->AddChildToHorizontalBox(SellButton)))
	{
		S->SetPadding(FMargin(14.f, 0.f, 0.f, 0.f));
	}
	if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(ActionBox->AddChildToVerticalBox(ServiceRow)))
	{
		S->SetHorizontalAlignment(HAlign_Center);
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 8.f));
	}

	HintText = MakeM2Text(WidgetTree, TEXT("F 准备 · G 下矿/回营地 · H 卸货 · J 卖金 · Tab 鼠标模式"), 16, M2WarmWhite, true);
	HintText->SetJustification(ETextJustify::Center);
	HintText->SetShadowOffset(FVector2D(1.5f, 1.5f));
	HintText->SetShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, 0.95f));
	if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(ActionBox->AddChildToVerticalBox(HintText)))
	{
		S->SetHorizontalAlignment(HAlign_Center);
	}

	PlaceM2(Root, ActionBox, FVector2D(0.5f, 1.f), FVector2D(0.5f, 1.f), FVector2D(0.f, -24.f));
}

void UStudyM2HUDWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	Refresh();
}

void UStudyM2HUDWidget::Refresh()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	const AstudyGameState* GS = World->GetGameState<AstudyGameState>();
	AstudyPlayerController* PC = Cast<AstudyPlayerController>(GetOwningPlayer());
	const AstudyMultiplayerPlayerState* LocalPS = PC ? PC->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;

	if (!GS)
	{
		ClockText->SetText(FText::FromString(TEXT("等待共享状态…")));
		ReadySummaryText->SetText(FText::FromString(TEXT("已准备 -- / --")));
		LocalNameText->SetText(FText::FromString(TEXT("你 · 等待入座")));
		LocalStateText->SetText(FText::FromString(TEXT("状态：尚未连接")));
		LocalZoneText->SetText(FText::FromString(TEXT("位置：等待连接")));
		LocalCashText->SetText(FText::FromString(TEXT("现金  --")));
		LocalGoldText->SetText(FText::FromString(TEXT("金重  --")));
		LocalCarryText->SetText(FText::FromString(TEXT("背负  --")));
		ReadyButton->SetIsEnabled(false);
		ReadyButtonText->SetText(FText::FromString(TEXT("等待共享状态…")));
		EnterMineButton->SetIsEnabled(false);
		EnterMineButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
		EnterMineButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
		EnterMineButtonText->SetText(FText::FromString(TEXT("等待共享状态…")));
		UnloadButton->SetIsEnabled(false);
		UnloadButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
		UnloadButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
		UnloadButtonText->SetText(FText::FromString(TEXT("卸货（H）· 等待状态…")));
		SellButton->SetIsEnabled(false);
		SellButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
		SellButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
		SellButtonText->SetText(FText::FromString(TEXT("卖金（J）· 等待状态…")));
		return;
	}

	// ---------------- 共享：天数 / 时钟 / 已准备人数 ----------------
	const int32 TotalMinutes = FMath::FloorToInt(GS->GetClockMinutes());
	const int32 Hour = TotalMinutes / 60;
	const int32 Minute = TotalMinutes % 60;
	if (GS->GetPhase() == EGamePhase::InProgress)
	{
		ClockText->SetText(FText::FromString(FString::Printf(
			TEXT("第 %d / %d 天 · %02d:%02d"), GS->GetDayIndex(), AstudyGameState::TotalDays, Hour, Minute)));
	}
	else
	{
		const TCHAR* PhaseLabel = GS->GetPhase() == EGamePhase::WaitingToStart ? TEXT("等待开始") : TEXT("对局已结束");
		ClockText->SetText(FText::FromString(FString::Printf(TEXT("第 %d / %d 天 · %s"),
			GS->GetDayIndex(), AstudyGameState::TotalDays, PhaseLabel)));
	}

	const int32 ReadyCount = GS->GetReadyPlayerCount();
	const bool bAllReady = ReadyCount >= AstudyGameState::MaxPlayers;
	ReadySummaryText->SetText(FText::FromString(FString::Printf(
		TEXT("已准备 %d / %d"), ReadyCount, AstudyGameState::MaxPlayers)));
	ReadySummaryText->SetColorAndOpacity(FSlateColor(bAllReady ? M2Green : M2Gold));

	// ---------------- 本端玩家自己的状态 ----------------
	const bool bCanAct = PC && LocalPS && GS->GetPhase() == EGamePhase::InProgress;
	if (LocalPS)
	{
		const FString PlayerName = LocalPS->GetPlayerName().IsEmpty()
			? FString::Printf(TEXT("Player%d"), LocalPS->GetSlotIndex() + 1)
			: LocalPS->GetPlayerName();
		LocalNameText->SetText(FText::FromString(FString::Printf(TEXT("你 · %s"), *PlayerName)));

		if (LocalPS->IsReady())
		{
			LocalStateText->SetText(FText::FromString(TEXT("状态：已准备，等待其他玩家")));
			LocalStateText->SetColorAndOpacity(FSlateColor(M2Green));
		}
		else
		{
			LocalStateText->SetText(FText::FromString(TEXT("状态：未准备")));
			LocalStateText->SetColorAndOpacity(FSlateColor(M2Dim));
		}

		if (LocalPS->IsInMine())
		{
			const int32 LeftSec = FMath::Max(0, FMath::CeilToInt(LocalPS->MineTimeLeft));
			const int32 StopMin = FMath::FloorToInt(LocalPS->MineStopClockMinutes);
			LocalZoneText->SetText(FText::FromString(FString::Printf(
				TEXT("位置：矿洞 · 剩余 %02d:%02d · 收工 %02d:%02d"), LeftSec / 60, LeftSec % 60, StopMin / 60, StopMin % 60)));
			LocalZoneText->SetColorAndOpacity(FSlateColor(M2Gold));
		}
		else
		{
			LocalZoneText->SetText(FText::FromString(TEXT("位置：营地")));
			LocalZoneText->SetColorAndOpacity(FSlateColor(M2WarmWhite));
		}

		LocalCashText->SetText(FText::FromString(FString::Printf(
			TEXT("现金  %s 币"), *FText::AsNumber(LocalPS->Cash).ToString())));
		LocalGoldText->SetText(FText::FromString(FString::Printf(TEXT("库存黄金  %.1f g"), LocalPS->GoldGrams)));
		LocalCarryText->SetText(FText::FromString(FString::Printf(
			TEXT("背负  %.1f / %.1f kg · 含金 %.1f g"),
			LocalPS->CarriedWeightKg, AstudyGameState::MaxCarryWeightKg, LocalPS->CarriedGoldGrams)));

		ReadyButton->SetIsEnabled(bCanAct);
		if (LocalPS->IsReady())
		{
			ReadyButton->SetBackgroundColor(FLinearColor(0.26f, 0.30f, 0.34f, 1.f));
			ReadyButtonText->SetColorAndOpacity(FSlateColor(M2WarmWhite));
			ReadyButtonText->SetText(FText::FromString(TEXT("取消准备（F）")));
		}
		else
		{
			ReadyButton->SetBackgroundColor(FLinearColor(0.95f, 0.75f, 0.28f, 1.f));
			ReadyButtonText->SetColorAndOpacity(FSlateColor(FLinearColor(0.05f, 0.05f, 0.06f, 1.f)));
			ReadyButtonText->SetText(FText::FromString(bCanAct ? TEXT("我准备好了（F）") : TEXT("当前无法准备")));
		}

		// 下矿 / 回营地按钮：按当前复制的 Zone 和资源情况切换文字；所有校验仍以服务器为准。
		if (LocalPS->IsInMine())
		{
			EnterMineButton->SetIsEnabled(bCanAct);
			EnterMineButton->SetBackgroundColor(FLinearColor(0.28f, 0.32f, 0.36f, 1.f));
			EnterMineButtonText->SetColorAndOpacity(FSlateColor(M2WarmWhite));
			EnterMineButtonText->SetText(FText::FromString(TEXT("回营地（G）")));
		}
		else
		{
			const bool bHasRights = LocalPS->RightsBoughtToday < AstudyGameState::MaxMineRightsPerDay;
			const bool bCanPay = LocalPS->Cash >= AstudyGameState::MineRightPrice;
			const bool bShopOpen = GS->GetClockMinutes() < AstudyGameState::DayEndMinutes - 0.01f;
			const bool bCanEnter = bCanAct && bHasRights && bCanPay && bShopOpen;
			EnterMineButton->SetIsEnabled(bCanEnter);
			if (bCanEnter)
			{
				EnterMineButton->SetBackgroundColor(FLinearColor(0.16f, 0.44f, 0.54f, 1.f));
				EnterMineButtonText->SetColorAndOpacity(FSlateColor(M2WarmWhite));
				EnterMineButtonText->SetText(FText::FromString(FString::Printf(
					TEXT("下矿（G） · %s 币"), *FText::AsNumber(AstudyGameState::MineRightPrice).ToString())));
			}
			else
			{
				EnterMineButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
				EnterMineButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
				if (!bCanAct)
				{
					EnterMineButtonText->SetText(FText::FromString(TEXT("当前无法下矿")));
				}
				else if (!bHasRights)
				{
					EnterMineButtonText->SetText(FText::FromString(FString::Printf(
						TEXT("今日已下矿 %d/%d 次"), LocalPS->RightsBoughtToday, AstudyGameState::MaxMineRightsPerDay)));
				}
				else if (!bCanPay)
				{
					EnterMineButtonText->SetText(FText::FromString(TEXT("现金不足（下矿需 4,000）")));
				}
				else
				{
					EnterMineButtonText->SetText(FText::FromString(TEXT("已到收工时间")));
				}
			}
		}

		// 营地服务按钮：卸货、卖金都只是请求；从不允许在矿洞里直接卸货/卖金。
		const bool bAtCamp = !LocalPS->IsInMine();
		const bool bHasCargo = LocalPS->CarriedWeightKg > 0.01f || LocalPS->CarriedGoldGrams > 0.01f;
		const bool bCanUnload = bCanAct && bAtCamp && bHasCargo;
		UnloadButton->SetIsEnabled(bCanUnload);
		if (bCanUnload)
		{
			UnloadButton->SetBackgroundColor(FLinearColor(0.48f, 0.35f, 0.18f, 1.f));
			UnloadButtonText->SetColorAndOpacity(FSlateColor(M2WarmWhite));
			UnloadButtonText->SetText(FText::FromString(FString::Printf(
				TEXT("卸货（H）· %.1fkg / %.1fg"), LocalPS->CarriedWeightKg, LocalPS->CarriedGoldGrams)));
		}
		else
		{
			UnloadButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
			UnloadButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
			UnloadButtonText->SetText(FText::FromString(bAtCamp ? TEXT("卸货（H）· 背上没有矿石") : TEXT("卸货（H）· 回营地后")));
		}

		const bool bHasBankGold = LocalPS->GoldGrams >= 0.05f;
		const bool bCanSell = bCanAct && bAtCamp && bHasBankGold;
		SellButton->SetIsEnabled(bCanSell);
		if (bCanSell)
		{
			const float UnitPrice = GS->GetFencePricePerGram(LocalPS->FenceFavor);
			const int32 Estimate = FMath::RoundToInt(LocalPS->GoldGrams * UnitPrice);
			SellButton->SetBackgroundColor(FLinearColor(0.20f, 0.46f, 0.27f, 1.f));
			SellButtonText->SetColorAndOpacity(FSlateColor(M2WarmWhite));
			SellButtonText->SetText(FText::FromString(FString::Printf(
				TEXT("卖金（J）· %.1fg → %s 币"), LocalPS->GoldGrams, *FText::AsNumber(Estimate).ToString())));
		}
		else
		{
			SellButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
			SellButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
			SellButtonText->SetText(FText::FromString(bAtCamp ? TEXT("卖金（J）· 没有库存黄金") : TEXT("卖金（J）· 回营地后")));
		}
	}
	else
	{
		LocalNameText->SetText(FText::FromString(TEXT("你 · 等待入座")));
		LocalStateText->SetText(FText::FromString(TEXT("状态：等待玩家状态复制")));
		LocalStateText->SetColorAndOpacity(FSlateColor(M2Dim));
		LocalZoneText->SetText(FText::FromString(TEXT("位置：等待连接")));
		LocalZoneText->SetColorAndOpacity(FSlateColor(M2Dim));
		LocalCashText->SetText(FText::FromString(TEXT("现金  --")));
		LocalGoldText->SetText(FText::FromString(TEXT("金重  --")));
		LocalCarryText->SetText(FText::FromString(TEXT("背负  --")));
		ReadyButton->SetIsEnabled(false);
		ReadyButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
		ReadyButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
		ReadyButtonText->SetText(FText::FromString(TEXT("等待入座…")));
		EnterMineButton->SetIsEnabled(false);
		EnterMineButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
		EnterMineButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
		EnterMineButtonText->SetText(FText::FromString(TEXT("等待入座…")));
		UnloadButton->SetIsEnabled(false);
		UnloadButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
		UnloadButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
		UnloadButtonText->SetText(FText::FromString(TEXT("卸货（H）· 等待入座…")));
		SellButton->SetIsEnabled(false);
		SellButton->SetBackgroundColor(FLinearColor(0.2f, 0.22f, 0.25f, 1.f));
		SellButtonText->SetColorAndOpacity(FSlateColor(M2Dim));
		SellButtonText->SetText(FText::FromString(TEXT("卖金（J）· 等待入座…")));
	}

	// ---------------- 四人列表：按座位号取 PlayerArray 里的复制状态 ----------------
	const AstudyMultiplayerPlayerState* BySlot[AstudyGameState::MaxPlayers] = { nullptr, nullptr, nullptr, nullptr };
	for (APlayerState* PlayerState : GS->PlayerArray)
	{
		const AstudyMultiplayerPlayerState* StudyPS = Cast<AstudyMultiplayerPlayerState>(PlayerState);
		if (StudyPS && StudyPS->GetSlotIndex() >= 0 && StudyPS->GetSlotIndex() < AstudyGameState::MaxPlayers)
		{
			BySlot[StudyPS->GetSlotIndex()] = StudyPS;
		}
	}

	for (int32 Seat = 0; Seat < PlayerNameTexts.Num(); ++Seat)
	{
		const AstudyMultiplayerPlayerState* PS = BySlot[Seat];
		UTextBlock* NameText = PlayerNameTexts[Seat];
		UTextBlock* StateText = PlayerStateTexts[Seat];
		if (!NameText || !StateText)
		{
			continue;
		}

		if (!PS)
		{
			NameText->SetText(FText::FromString(FString::Printf(TEXT("  Player%d"), Seat + 1)));
			NameText->SetColorAndOpacity(FSlateColor(M2Dim));
			StateText->SetText(FText::FromString(TEXT("空位")));
			StateText->SetColorAndOpacity(FSlateColor(M2Dim));
			continue;
		}

		const bool bIsLocal = (PS == LocalPS);
		const FString PlayerName = PS->GetPlayerName().IsEmpty()
			? FString::Printf(TEXT("Player%d"), Seat + 1)
			: PS->GetPlayerName();
		NameText->SetText(FText::FromString(FString::Printf(TEXT("%s %s"), bIsLocal ? TEXT(">") : TEXT(" "), *PlayerName)));
		NameText->SetColorAndOpacity(FSlateColor(bIsLocal ? M2Gold : M2WarmWhite));

		if (!PS->IsAlive())
		{
			StateText->SetText(FText::FromString(TEXT("已出局")));
			StateText->SetColorAndOpacity(FSlateColor(M2Dim));
		}
		else if (PS->IsReady())
		{
			StateText->SetText(FText::FromString(TEXT("已准备")));
			StateText->SetColorAndOpacity(FSlateColor(M2Green));
		}
		else
		{
			StateText->SetText(FText::FromString(TEXT("未准备")));
			StateText->SetColorAndOpacity(FSlateColor(M2Dim));
		}
	}

	// ---------------- 操作提示：只根据本地 PlayerController 的鼠标模式显示 ----------------
	const bool bMouseMode = PC && PC->bShowMouseCursor;
	HintText->SetText(FText::FromString(bMouseMode
		? TEXT("鼠标模式：点击按钮操作 · 按 Tab 返回第一人称")
		: TEXT("F 准备 · G 下矿/回营地 · H 卸货 · J 卖金 · Tab 鼠标模式")));

	// 只在界面摘要变化时记一行，方便无截图环境核对“复制状态 -> 实际显示文本”。
	FString RosterSummary;
	for (int32 Seat = 0; Seat < PlayerStateTexts.Num(); ++Seat)
	{
		if (Seat > 0)
		{
			RosterSummary += TEXT(",");
		}
		RosterSummary += PlayerStateTexts[Seat] ? PlayerStateTexts[Seat]->GetText().ToString() : FString(TEXT("?"));
	}
	const FString HudSummary = FString::Printf(
		TEXT("Day=%d Ready=%d/%d LocalSlot=%d LocalReady=%d Cash=%d Gold=%.1f CarryKg=%.1f CarryGold=%.1f InMine=%d Button=\"%s\" MineButton=\"%s\" UnloadButton=\"%s\" SellButton=\"%s\" Enabled=%d Cursor=%d Roster=[%s] Hint=\"%s\""),
		GS->GetDayIndex(), ReadyCount, AstudyGameState::MaxPlayers,
		LocalPS ? LocalPS->GetSlotIndex() : -1, LocalPS && LocalPS->IsReady() ? 1 : 0,
		LocalPS ? LocalPS->Cash : 0, LocalPS ? LocalPS->GoldGrams : 0.f,
		LocalPS ? LocalPS->CarriedWeightKg : 0.f, LocalPS ? LocalPS->CarriedGoldGrams : 0.f,
		LocalPS && LocalPS->IsInMine() ? 1 : 0,
		*ReadyButtonText->GetText().ToString(), *EnterMineButtonText->GetText().ToString(),
		*UnloadButtonText->GetText().ToString(), *SellButtonText->GetText().ToString(),
		bCanAct ? 1 : 0, bMouseMode ? 1 : 0,
		*RosterSummary, *HintText->GetText().ToString());
	if (HudSummary != LastLoggedHudState)
	{
		LastLoggedHudState = HudSummary;
		UE_LOG(LogTemp, Log, TEXT("[M2HUD] 界面刷新：%s"), *HudSummary);
	}
}

void UStudyM2HUDWidget::OnReadyButtonClicked()
{
	AstudyPlayerController* PC = Cast<AstudyPlayerController>(GetOwningPlayer());
	if (!PC)
	{
		return;
	}

	const AstudyMultiplayerPlayerState* PS = PC->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!PS)
	{
		return;
	}

	// 当前按钮显示的是服务器已经复制下来的状态；点击只发请求，真正的切换在服务器做。
	const bool bWantsReady = !PS->IsReady();
	UE_LOG(LogTemp, Log, TEXT("[M2HUD] 准备按钮点击：slot=%d 当前 ready=%d -> 请求 ready=%d"),
		PS->GetSlotIndex(), PS->IsReady() ? 1 : 0, bWantsReady ? 1 : 0);
	PC->RequestSetReady(bWantsReady);
}

void UStudyM2HUDWidget::OnEnterMineButtonClicked()
{
	AstudyPlayerController* PC = Cast<AstudyPlayerController>(GetOwningPlayer());
	if (!PC)
	{
		return;
	}

	const AstudyMultiplayerPlayerState* PS = PC->GetPlayerState<AstudyMultiplayerPlayerState>();
	if (!PS)
	{
		return;
	}

	const bool bEnterMine = !PS->IsInMine();
	UE_LOG(LogTemp, Log, TEXT("[M2HUD] 下矿/回营地按钮点击：slot=%d 当前 zone=%s -> 请求 %s"),
		PS->GetSlotIndex(), PS->IsInMine() ? TEXT("Mine") : TEXT("Camp"),
		bEnterMine ? TEXT("下矿") : TEXT("回营地"));
	PC->RequestMineAction(bEnterMine);
}

void UStudyM2HUDWidget::OnUnloadButtonClicked()
{
	AstudyPlayerController* PC = Cast<AstudyPlayerController>(GetOwningPlayer());
	if (!PC)
	{
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2HUD] 卸货按钮点击：只发 RequestUnload 请求"));
	PC->RequestUnload();
}

void UStudyM2HUDWidget::OnSellButtonClicked()
{
	AstudyPlayerController* PC = Cast<AstudyPlayerController>(GetOwningPlayer());
	if (!PC)
	{
		return;
	}
	UE_LOG(LogTemp, Log, TEXT("[M2HUD] 卖金按钮点击：只发 RequestSellAllGold 请求"));
	PC->RequestSellAllGold();
}

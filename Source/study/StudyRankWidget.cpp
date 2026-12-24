// Fill out your copyright notice in the Description page of Project Settings.

#include "StudyRankWidget.h"
#include "UI/StudyUIFactory.h"
#include "studyCharacter.h"
#include "studyGameInstance.h"
#include "studyGameState.h"
#include "studyMultiplayerPlayerState.h"
#include "StudyAssetRanking.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Styling/CoreStyle.h"

namespace
{

	void RankUIRow(UVerticalBox* Box, UWidget* W, float PadY = 6.f)
	{
		if (UVerticalBoxSlot* Slot = Box->AddChildToVerticalBox(W))
		{
			Slot->SetPadding(FMargin(0.f, PadY));
			Slot->SetHorizontalAlignment(HAlign_Left);
		}
	}
}

TSharedRef<SWidget> UStudyRankWidget::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		BuildLayout();
	}
	return Super::RebuildWidget();
}

void UStudyRankWidget::BuildLayout()
{
	const FLinearColor Gold = StudyUI::Theme().Accent;
	const FLinearColor White = StudyUI::Theme().Text;
	const FLinearColor Dim = StudyUI::Theme().Muted;

	// 根：画布（全透明），中间放一块半透明面板
	UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
	WidgetTree->RootWidget = Canvas;

	PanelBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	StudyUI::Panel(PanelBorder, .92f);
	PanelBorder->SetPadding(FMargin(36.f, 26.f));

	RowBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	PanelBorder->SetContent(RowBox);

	if (UCanvasPanelSlot* CanvasSlot = Canvas->AddChildToCanvas(PanelBorder))
	{
		CanvasSlot->SetAnchors(FAnchors(0.5f, 0.5f));
		CanvasSlot->SetAlignment(FVector2D(0.5f, 0.5f));
		CanvasSlot->SetAutoSize(true);
		CanvasSlot->SetPosition(FVector2D::ZeroVector);
	}

	RankUIRow(RowBox, StudyUI::Text(WidgetTree, TEXT("资 产 排 行"), 34, Gold, true), 2.f);
	RankUIRow(RowBox, StudyUI::Text(WidgetTree, TEXT("按 Tab 关闭"), 18, Dim), 0.f);

	// 四行名次（文字在 Refresh 里填）
	for (int32 i = 0; i < 4; ++i)
	{
		UTextBlock* Line = StudyUI::Text(WidgetTree, TEXT(""), 28, White);
		RowTexts.Add(Line);
		RankUIRow(RowBox, Line, 4.f);
	}

	// 底部：黑市行情
	MarketText = StudyUI::Text(WidgetTree, TEXT(""), 20, Dim);
	RankUIRow(RowBox, MarketText, 10.f);

	SetVisibility(ESlateVisibility::Collapsed);
}

void UStudyRankWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);

	if (!bShown)
	{
		return;
	}

	RefreshAccum += InDeltaTime;
	if (RefreshAccum >= 0.3f)
	{
		RefreshAccum = 0.f;
		Refresh();
	}
}

void UStudyRankWidget::Toggle()
{
	if (bShown)
	{
		Hide();
	}
	else
	{
		Show();
	}
}

void UStudyRankWidget::Show()
{
	bShown = true;
	RefreshAccum = 0.f;
	SetVisibility(ESlateVisibility::HitTestInvisible);
	Refresh();
}

void UStudyRankWidget::Hide()
{
	bShown = false;
	SetVisibility(ESlateVisibility::Collapsed);
}

void UStudyRankWidget::Refresh()
{
	const UWorld* World = GetWorld();
	const APlayerController* PC = GetOwningPlayer();
	const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	if (!World)
	{
		return;
	}

	TArray<FStudyFinalStanding> List;
	int32 MySlot = 0;
	float FenceQuote = 0.f;
	float DailyRate = 0.f;
	float FenceFloor = 0.f;
	bool bHasMarket = false;
	const bool bMultiplayer = World->GetNetMode() != NM_Standalone;
	if (bMultiplayer)
	{
		const AstudyGameState* GS = World->GetGameState<AstudyGameState>();
		const AstudyMultiplayerPlayerState* Me = PC ? PC->GetPlayerState<AstudyMultiplayerPlayerState>() : nullptr;
		MySlot = Me ? Me->GetSlotIndex() : INDEX_NONE;
		if (GS)
		{
			List = StudyAssetRanking::BuildMultiplayerStandings(GS);
			if (Me)
			{
				FenceQuote = GS->GetFencePricePerGram(Me->FenceFavor);
				DailyRate = GS->BlackMarketDailyRate;
				FenceFloor = StudyRules::FenceTerms(Me->FenceFavor).FloorPrice;
				bHasMarket = true;
			}
		}
	}
	else if (GI)
	{
		List = GI->BuildAssetStandings();
		FenceQuote = GI->GetFencePricePerGram();
		DailyRate = GI->BlackMarketDailyRate;
		FenceFloor = GI->GetFenceFloorPrice();
		bHasMarket = true;
	}

	const FLinearColor Gold = StudyUI::Theme().Accent;
	const FLinearColor White = StudyUI::Theme().Text;
	for (int32 i = 0; i < RowTexts.Num(); ++i)
	{
		if (!RowTexts[i]) { continue; }
		if (List.IsValidIndex(i))
		{
			const FStudyFinalStanding& E = List[i];
			const bool bMe = E.SlotIndex == MySlot;
			FString Name = bMe ? FString(TEXT("你")) : E.Name;
			if (!bMe && !E.bConnected) { Name += TEXT("（离线）"); }
			const FString Amount = bMe ? FText::AsNumber(E.NetAssets).ToString() : StudyAssetRanking::FormatOpponentAssets(E.NetAssets);
			RowTexts[i]->SetText(FText::FromString(FString::Printf(TEXT("%d.  %-6s  %s"), E.Rank, *Name, *Amount)));
			RowTexts[i]->SetColorAndOpacity(FSlateColor(bMe ? Gold : White));
		}
		else
		{
			RowTexts[i]->SetText(FText::GetEmpty());
		}
	}

	if (MarketText)
	{
		// Quote actual transaction price for the local player, including goodwill floor.
		MarketText->SetText(bHasMarket ? FText::FromString(FString::Printf(
			TEXT("黑市价：%d 币/g（今日基础 %.0f%%，有人抛售还会被砸，地板 %d）"),
			FMath::RoundToInt(FenceQuote), DailyRate * 100.f, FMath::RoundToInt(FenceFloor)))
			: FText::FromString(TEXT("正在同步资产和市场行情…")));
	}
}

#include "StudySettlementWidget.h"
#include "UI/StudyUIFactory.h"
#include "studyPlayerController.h"
#include "studyGameState.h"

#include "Blueprint/WidgetTree.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Brushes/SlateColorBrush.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ButtonSlot.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScaleBox.h"
#include "Components/ScaleBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/World.h"

namespace
{
    FString Amount(int64 Value)
    {
        return FText::AsNumber(Value).ToString() + TEXT(" 币");
    }

    USizeBox* Sized(UWidgetTree* Tree, UWidget* Content, float Width, float Height = 0.f)
    {
        USizeBox* Box = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
        if (Width > 0.f) { Box->SetWidthOverride(Width); }
        if (Height > 0.f) { Box->SetHeightOverride(Height); }
        Box->AddChild(Content);
        return Box;
    }

    void AddVertical(UVerticalBox* Parent, UWidget* Content, FMargin Pad = FMargin(0.f),
        EHorizontalAlignment Align = HAlign_Fill)
    {
        if (UVerticalBoxSlot* Slot = Parent->AddChildToVerticalBox(Content))
        {
            Slot->SetPadding(Pad);
            Slot->SetHorizontalAlignment(Align);
        }
    }

    void AddHorizontal(UHorizontalBox* Parent, UWidget* Content, FMargin Pad = FMargin(0.f), bool bFill = false)
    {
        if (UHorizontalBoxSlot* Slot = Parent->AddChildToHorizontalBox(Content))
        {
            Slot->SetPadding(Pad);
            Slot->SetVerticalAlignment(VAlign_Center);
            if (bFill) { Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); }
        }
    }

    UBorder* Rule(UWidgetTree* Tree, const FLinearColor& Color, float Height)
    {
        UBorder* Line = Tree->ConstructWidget<UBorder>(UBorder::StaticClass());
        Line->SetBrush(FSlateColorBrush(Color));
        Line->SetBrushColor(FLinearColor::White);
        Line->SetContent(Sized(Tree, StudyUI::Text(Tree, TEXT(""), 1, Color), 0.f, Height));
        return Line;
    }

    UTextBlock* OneLine(UWidgetTree* Tree, const FString& Label, int32 Size,
        const FLinearColor& Color, bool bBold = false)
    {
        UTextBlock* Text = StudyUI::Text(Tree, Label, Size, Color, bBold);
        Text->SetTextOverflowPolicy(ETextOverflowPolicy::Ellipsis);
        Text->SetClipping(EWidgetClipping::ClipToBounds);
        return Text;
    }

    UTextBlock* DetailLine(UWidgetTree* Tree, UVerticalBox* Parent, const FString& Label,
        const FLinearColor& ValueColor, bool bBold = false)
    {
        UHorizontalBox* Row = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
        AddHorizontal(Row, Sized(Tree, StudyUI::Text(Tree, Label, 18, StudyUI::Theme().Muted, bBold), 126.f));
        UTextBlock* V = OneLine(Tree, TEXT("—"), bBold ? 24 : 21, ValueColor, bBold);
        V->SetJustification(ETextJustify::Right);
        AddHorizontal(Row, V, FMargin(4.f, 0.f, 0.f, 0.f), true);
        AddVertical(Parent, Row, FMargin(0.f, 7.f));
        return V;
    }

    FString NameOf(const FStudyFinalStanding& S, int32 MySlot, bool bIncludeYou = true)
    {
        FString Name = S.Name.IsEmpty() ? FString::Printf(TEXT("玩家%d"), S.SlotIndex + 1) : S.Name;
        if (bIncludeYou && S.SlotIndex == MySlot && Name != TEXT("你")) { Name += TEXT("（你）"); }
        if (!S.bConnected) { Name += TEXT(" · 离线"); }
        return Name;
    }
}

TSharedRef<SWidget> UStudySettlementWidget::RebuildWidget()
{
    if (WidgetTree && !WidgetTree->RootWidget) { BuildLayout(); }
    return Super::RebuildWidget();
}

void UStudySettlementWidget::NativeConstruct()
{
    Super::NativeConstruct();
    SetIsFocusable(true);
    SetVisibility(bPresented ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    if (bPresented) { RefreshLedger(); }
}

void UStudySettlementWidget::BuildLayout()
{
    const FStudyUIStyle& Theme = StudyUI::Theme();
    const FLinearColor Gold = Theme.Accent;
    const FLinearColor White = Theme.Text;
    const FLinearColor Dim = Theme.Muted;
    UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
    WidgetTree->RootWidget = Root;

    // Opaque mine-office backdrop. Fixed ledger layout scales uniformly to smaller screens.
    UBorder* Backdrop = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
    Backdrop->SetBrush(FSlateColorBrush(Theme.Canvas));
    Backdrop->SetBrushColor(FLinearColor::White);
    if (UCanvasPanelSlot* S = Root->AddChildToCanvas(Backdrop))
    {
        S->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
        S->SetOffsets(FMargin(0.f));
    }
    UScaleBox* Scale = WidgetTree->ConstructWidget<UScaleBox>(UScaleBox::StaticClass());
    Scale->SetStretch(EStretch::ScaleToFit);
    Scale->SetStretchDirection(EStretchDirection::DownOnly);
    if (UCanvasPanelSlot* S = Root->AddChildToCanvas(Scale))
    {
        S->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
        S->SetOffsets(FMargin(18.f));
    }
    UBorder* Ledger = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
    StudyUI::Panel(Ledger);
    Ledger->SetPadding(FMargin(30.f, 24.f));
    USizeBox* LedgerSize = Sized(WidgetTree, Ledger, 1150.f, 670.f);
    Scale->AddChild(LedgerSize);
    if (UScaleBoxSlot* S = Cast<UScaleBoxSlot>(LedgerSize->Slot))
    {
        S->SetHorizontalAlignment(HAlign_Center);
        S->SetVerticalAlignment(VAlign_Center);
    }
    UVerticalBox* Content = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
    Ledger->SetContent(Content);

    AddVertical(Content, Rule(WidgetTree, Gold, 3.f), FMargin(0.f, 0.f, 0.f, 10.f));
    AddVertical(Content, StudyUI::Text(WidgetTree, TEXT("D I R T Y   G O L D    /    矿 场 账 本  ·  第 12 天"), 15, Dim, true));
    AddVertical(Content, StudyUI::Text(WidgetTree, TEXT("最终资产结算清单"), 37, White, true), FMargin(0.f, 1.f, 0.f, 14.f));

    UBorder* Winner = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
    Winner->SetBrush(FSlateRoundedBoxBrush(FMath::Lerp(Theme.Surface, Gold, .14f), 5.f, Gold, 1.5f));
    Winner->SetBrushColor(FLinearColor::White);
    Winner->SetPadding(FMargin(16.f, 10.f));
    UHorizontalBox* WinnerRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
    Winner->SetContent(WinnerRow);
    UVerticalBox* WinnerNames = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
    AddVertical(WinnerNames, StudyUI::Text(WidgetTree, TEXT("本季最高净资产"), 16, Gold));
    WinnerText = OneLine(WidgetTree, TEXT("—"), 26, Gold, true);
    AddVertical(WinnerNames, WinnerText, FMargin(0.f, 3.f, 0.f, 0.f));
    AddHorizontal(WinnerRow, WinnerNames, FMargin(0.f), true);
    WinnerAmountText = OneLine(WidgetTree, TEXT("—"), 33, Gold, true);
    WinnerAmountText->SetJustification(ETextJustify::Right);
    AddHorizontal(WinnerRow, Sized(WidgetTree, WinnerAmountText, 354.f), FMargin(14.f, 0.f, 0.f, 0.f));
    AddVertical(Content, Winner, FMargin(0.f, 0.f, 0.f, 17.f));

    UHorizontalBox* Body = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
    UVerticalBoxSlot* BodySlot = Content->AddChildToVerticalBox(Body);
    BodySlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));

    UVerticalBox* Standings = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
    USizeBox* StandingsSize = Sized(WidgetTree, Standings, 640.f);
    AddHorizontal(Body, StandingsSize, FMargin(0.f, 0.f, 20.f, 0.f));
    UHorizontalBoxSlot* StandingSlot = Cast<UHorizontalBoxSlot>(StandingsSize->Slot);
    if (StandingSlot) { StandingSlot->SetVerticalAlignment(VAlign_Top); }
    AddVertical(Standings, StudyUI::Text(WidgetTree, TEXT("全部参赛者"), 23, White, true), FMargin(0.f, 0.f, 0.f, 5.f));
    AddVertical(Standings, StudyUI::Text(WidgetTree, TEXT("名次     玩家                          最终净资产  /  点击展开"), 15, Dim), FMargin(0.f, 0.f, 0.f, 8.f));
    for (int32 Index = 0; Index < 4; ++Index)
    {
        UButton* Btn = StudyUI::Button(WidgetTree, TEXT(""), EStudyButtonStyle::Secondary, 22);
        Btn->ClearChildren();
        UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
        UTextBlock* Rank = OneLine(WidgetTree, TEXT("—"), 24, White, true);
        Rank->SetJustification(ETextJustify::Center);
        UTextBlock* Name = OneLine(WidgetTree, TEXT("—"), 21, White, true);
        UTextBlock* Value = OneLine(WidgetTree, TEXT("—"), 22, White, true);
        Value->SetJustification(ETextJustify::Right);
        AddHorizontal(Row, Sized(WidgetTree, Rank, 54.f), FMargin(0.f, 0.f, 12.f, 0.f));
        AddHorizontal(Row, Name, FMargin(0.f, 0.f, 10.f, 0.f), true);
        AddHorizontal(Row, Sized(WidgetTree, Value, 260.f));
        if (UButtonSlot* RowButtonSlot = Cast<UButtonSlot>(Btn->AddChild(Row)))
        {
            RowButtonSlot->SetHorizontalAlignment(HAlign_Fill);
            RowButtonSlot->SetVerticalAlignment(VAlign_Center);
        }
        USizeBox* RowBox = Sized(WidgetTree, Btn, 640.f, 57.f);
        AddVertical(Standings, RowBox, FMargin(0.f, 0.f, 0.f, 7.f));
        RowBoxes.Add(RowBox); RowButtons.Add(Btn); RowRanks.Add(Rank); RowNames.Add(Name); RowAmounts.Add(Value);
        switch (Index)
        {
        case 0: Btn->OnClicked.AddDynamic(this, &UStudySettlementWidget::OnRow0); break;
        case 1: Btn->OnClicked.AddDynamic(this, &UStudySettlementWidget::OnRow1); break;
        case 2: Btn->OnClicked.AddDynamic(this, &UStudySettlementWidget::OnRow2); break;
        case 3: Btn->OnClicked.AddDynamic(this, &UStudySettlementWidget::OnRow3); break;
        default: break;
        }
    }
    AddVertical(Standings, StudyUI::Text(WidgetTree, TEXT("同资产并列同名次 · 终局已锁定，金额不再变化"), 15, Dim));

    UBorder* DetailPanel = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
    DetailPanel->SetBrush(FSlateRoundedBoxBrush(Theme.Surface, Theme.CornerRadius, Theme.Outline, Theme.OutlineWidth));
    DetailPanel->SetBrushColor(FLinearColor::White);
    DetailPanel->SetPadding(FMargin(16.f, 10.f));
    AddHorizontal(Body, DetailPanel, FMargin(0.f), true);
    UHorizontalBoxSlot* DetailSlot = Cast<UHorizontalBoxSlot>(DetailPanel->Slot);
    if (DetailSlot) { DetailSlot->SetVerticalAlignment(VAlign_Fill); }
    UVerticalBox* Details = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
    DetailPanel->SetContent(Details);
    AddVertical(Details, StudyUI::Text(WidgetTree, TEXT("个人资产明细"), 15, Dim, true));
    DetailsName = OneLine(WidgetTree, TEXT("—"), 23, White, true);
    AddVertical(Details, DetailsName, FMargin(0.f, 3.f, 0.f, 0.f));
    DetailsTitle = OneLine(WidgetTree, TEXT(""), 15, Gold);
    AddVertical(Details, DetailsTitle, FMargin(0.f, 1.f, 0.f, 3.f));
    AddVertical(Details, Rule(WidgetTree, Theme.Outline, 1.f), FMargin(0.f, 7.f));
    CashValue = DetailLine(WidgetTree, Details, TEXT("现金"), White);
    GoldValue = DetailLine(WidgetTree, Details, TEXT("黄金折现"), White);
    CraftValue = DetailLine(WidgetTree, Details, TEXT("工艺品账面"), White);
    DebtValue = DetailLine(WidgetTree, Details, TEXT("负债扣除"), Theme.Danger);
    AddVertical(Details, Rule(WidgetTree, Gold, 1.f), FMargin(0.f, 5.f));
    NetValue = DetailLine(WidgetTree, Details, TEXT("最终净资产"), Gold, true);
    AddVertical(Details, StudyUI::Text(WidgetTree, TEXT("黄金按本人当时黑市到手价折现"), 13, Dim), FMargin(0.f, 5.f, 0.f, 0.f));

    AddVertical(Content, Rule(WidgetTree, Theme.Outline, 1.f), FMargin(0.f, 14.f, 0.f, 11.f));
    UHorizontalBox* Footer = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
    FooterText = StudyUI::Text(WidgetTree, TEXT("结算结果已冻结"), 15, Dim);
    FooterText->SetAutoWrapText(true);
    AddHorizontal(Footer, FooterText, FMargin(0.f, 0.f, 12.f, 0.f), true);
    UButton* Restart = nullptr;
    RestartBox = StudyUI::SizedButton(WidgetTree, TEXT("再来一局（R）"), 190.f, 46.f, Restart, 19, EStudyButtonStyle::Secondary);
    RestartButton = Restart;
    AddHorizontal(Footer, RestartBox, FMargin(0.f, 0.f, 9.f, 0.f));
    UButton* Return = nullptr;
    USizeBox* ReturnBox = StudyUI::SizedButton(WidgetTree, TEXT("返回主菜单"), 190.f, 46.f, Return, 19, EStudyButtonStyle::Primary);
    ReturnButton = Return;
    AddHorizontal(Footer, ReturnBox);
    RestartButton->OnClicked.AddDynamic(this, &UStudySettlementWidget::OnRestartClicked);
    ReturnButton->OnClicked.AddDynamic(this, &UStudySettlementWidget::OnReturnClicked);
    AddVertical(Content, Footer);
}

void UStudySettlementWidget::Present(const TArray<FStudyFinalStanding>& Standings, int32 LocalSlot,
    bool bSolo, bool bHost)
{
    if (bPresented || Standings.IsEmpty()) { return; }
    Results = Standings;
    Results.Sort([](const FStudyFinalStanding& A, const FStudyFinalStanding& B)
    {
        return A.Rank != B.Rank ? A.Rank < B.Rank : A.SlotIndex < B.SlotIndex;
    });
    MySlot = LocalSlot;
    bSoloMode = bSolo;
    bHostMode = bHost;
    bPresented = true;
    SetVisibility(ESlateVisibility::Visible);
    RefreshLedger();
}

void UStudySettlementWidget::RefreshLedger()
{
    if (!WinnerText || Results.IsEmpty()) { return; }
    const FStudyUIStyle& Theme = StudyUI::Theme();
    TArray<FString> Winners;
    for (const FStudyFinalStanding& Result : Results)
    {
        if (Result.Rank == 1) { Winners.Add(NameOf(Result, MySlot, false)); }
    }
    FString WinnerLabel = Winners.Num() > 1 ? TEXT("并列冠军 · ") : TEXT("冠军 · ");
    WinnerLabel += FString::Join(Winners, TEXT(" / "));
    WinnerText->SetText(FText::FromString(WinnerLabel));
    WinnerText->SetToolTipText(FText::FromString(WinnerLabel));
    WinnerAmountText->SetText(FText::FromString(Amount(Results[0].NetAssets)));
    int32 InitialIndex = 0;
    for (int32 Index = 0; Index < RowButtons.Num(); ++Index)
    {
        const bool bValid = Results.IsValidIndex(Index);
        RowBoxes[Index]->SetVisibility(bValid ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
        if (!bValid) { continue; }
        const FStudyFinalStanding& Result = Results[Index];
        const bool bMe = Result.SlotIndex == MySlot;
        if (bMe) { InitialIndex = Index; }
        RowRanks[Index]->SetText(FText::AsNumber(Result.Rank));
        const FString Name = NameOf(Result, MySlot);
        RowNames[Index]->SetText(FText::FromString(Name));
        RowNames[Index]->SetToolTipText(FText::FromString(Name));
        RowAmounts[Index]->SetText(FText::FromString(Amount(Result.NetAssets)));
        const FLinearColor Color = bMe || Result.Rank == 1 ? Theme.Accent : Theme.Text;
        RowRanks[Index]->SetColorAndOpacity(FSlateColor(Color));
        RowNames[Index]->SetColorAndOpacity(FSlateColor(Color));
        RowAmounts[Index]->SetColorAndOpacity(FSlateColor(Color));
    }
    RestartBox->SetVisibility(bSoloMode ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    FooterText->SetText(FText::FromString(bHostMode
        ? TEXT("房主返回主菜单会结束房间，请确认其他玩家已查看结算。")
        : TEXT("所有金额均为终局快照。点击左侧任一玩家查看资产构成。")));
    SelectStanding(InitialIndex);
}

void UStudySettlementWidget::UpdateRowStyle(int32 Index)
{
    if (!RowButtons.IsValidIndex(Index) || !Results.IsValidIndex(Index)) { return; }
    const FStudyUIStyle& Theme = StudyUI::Theme();
    const FStudyFinalStanding& Result = Results[Index];
    const bool bSelected = SelectedIndex == Index;
    const bool bHighlighted = Result.SlotIndex == MySlot || Result.Rank == 1;
    const FLinearColor Fill = FMath::Lerp(Theme.Surface, Theme.Accent, bSelected ? .23f : (bHighlighted ? .09f : 0.f));
    const FLinearColor Edge = bSelected || bHighlighted ? Theme.Accent : Theme.Outline;
    const float Width = bSelected ? 2.f : Theme.OutlineWidth;
    FButtonStyle Style = RowButtons[Index]->GetStyle();
    Style.SetNormal(FSlateRoundedBoxBrush(Fill, Theme.CornerRadius, Edge, Width));
    Style.SetHovered(FSlateRoundedBoxBrush(FMath::Lerp(Fill, Theme.Text, .12f), Theme.CornerRadius, Theme.Accent, Width));
    Style.SetPressed(FSlateRoundedBoxBrush(FMath::Lerp(Fill, Theme.Canvas, .16f), Theme.CornerRadius, Theme.Accent, Width));
    RowButtons[Index]->SetStyle(Style);
}

void UStudySettlementWidget::SelectStanding(int32 Index)
{
    if (!Results.IsValidIndex(Index) || !DetailsName) { return; }
    SelectedIndex = Index;
    const FStudyFinalStanding& Selected = Results[Index];
    const FString Heading = FString::Printf(TEXT("第 %d 名 · %s"), Selected.Rank, *NameOf(Selected, MySlot));
    DetailsName->SetText(FText::FromString(Heading));
    DetailsName->SetToolTipText(FText::FromString(Heading));
    DetailsTitle->SetText(FText::FromString(Selected.Title.IsEmpty()
        ? (Selected.Rank == 1 ? FString(TEXT("本季冠军")) : FString(TEXT("终局资产已锁定"))) : Selected.Title));
    CashValue->SetText(FText::FromString(Amount(Selected.Cash)));
    GoldValue->SetText(FText::FromString(Amount(Selected.GoldValue)));
    CraftValue->SetText(FText::FromString(Amount(Selected.CraftValue)));
    DebtValue->SetText(FText::FromString(Amount(-Selected.LoanDebt)));
    NetValue->SetText(FText::FromString(Amount(Selected.NetAssets)));
    for (int32 Row = 0; Row < RowButtons.Num(); ++Row) { UpdateRowStyle(Row); }
}

void UStudySettlementWidget::OnReturnClicked()
{
    if (!bPresented || bLeaving) { return; }
    if (AstudyPlayerController* PC = Cast<AstudyPlayerController>(GetOwningPlayer()))
    {
        bLeaving = true;
        ReturnButton->SetIsEnabled(false);
        if (RestartButton) { RestartButton->SetIsEnabled(false); }
        PC->ReturnToMainMenuFromSettlement();
    }
}

void UStudySettlementWidget::OnRestartClicked()
{
    const UWorld* World = GetWorld();
    if (!bPresented || bLeaving || !bSoloMode || !World || World->GetNetMode() != NM_Standalone) { return; }
    if (AstudyPlayerController* PC = Cast<AstudyPlayerController>(GetOwningPlayer()))
    {
        bLeaving = true;
        ReturnButton->SetIsEnabled(false);
        RestartButton->SetIsEnabled(false);
        PC->RestartSoloFromSettlement();
    }
}

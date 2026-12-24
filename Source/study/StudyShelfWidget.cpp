// Fill out your copyright notice in the Description page of Project Settings.

#include "StudyShelfWidget.h"
#include "UI/StudyUIFactory.h"
#include "studyGameInstance.h"
#include "Merchant.h"
#include "StudySounds.h"
#include "StudyEconomy.h"
#include "studyPlayerController.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ButtonSlot.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Styling/CoreStyle.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "InputCoreTypes.h"


TSharedRef<SWidget> UStudyShelfWidget::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		BuildLayout();
	}
	return Super::RebuildWidget();
}

void UStudyShelfWidget::NativeConstruct()
{
	Super::NativeConstruct();
	if (!bOpen)
	{
		SetVisibility(ESlateVisibility::Collapsed);
	}
}

void UStudyShelfWidget::BuildLayout()
{
	const FLinearColor Gold = StudyUI::Theme().Accent;
	const FLinearColor White = StudyUI::Theme().Text;
	const FLinearColor Dim = StudyUI::Theme().Muted;

	UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
	WidgetTree->RootWidget = Canvas;

	PanelBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	StudyUI::Panel(PanelBorder, .96f);
	PanelBorder->SetPadding(FMargin(30.f, 22.f));

	if (UCanvasPanelSlot* CanvasSlot = Canvas->AddChildToCanvas(PanelBorder))
	{
		CanvasSlot->SetAnchors(FAnchors(0.5f, 0.5f));
		CanvasSlot->SetAlignment(FVector2D(0.5f, 0.5f));
		CanvasSlot->SetAutoSize(true);
		CanvasSlot->SetPosition(FVector2D::ZeroVector);
	}

	// 左：8 行货架 / 详情；右：抢货信息
	UHorizontalBox* Root = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	PanelBorder->SetContent(Root);

	// ---------------- 左列 ----------------
	ListBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());

	UTextBlock* Title = StudyUI::Text(WidgetTree, TEXT("柜台上的货"), 32, Gold, true);
	if (UVerticalBoxSlot* S = ListBox->AddChildToVerticalBox(Title))
	{
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
		S->SetHorizontalAlignment(HAlign_Left);
	}

	for (int32 i = 0; i < 8; ++i)
	{
		UButton* Btn = StudyUI::Button(WidgetTree, TEXT(""), EStudyButtonStyle::Secondary, 22);
		UTextBlock* Txt = CastChecked<UTextBlock>(Btn->GetChildAt(0));
		Txt->SetFont(StudyUI::Font(22));
		Txt->SetJustification(ETextJustify::Left);
		if (UButtonSlot* TextSlot = Cast<UButtonSlot>(Txt->Slot)) { TextSlot->SetHorizontalAlignment(HAlign_Left); }

		switch (i)
		{
		case 0: Btn->OnClicked.AddDynamic(this, &UStudyShelfWidget::Row0); break;
		case 1: Btn->OnClicked.AddDynamic(this, &UStudyShelfWidget::Row1); break;
		case 2: Btn->OnClicked.AddDynamic(this, &UStudyShelfWidget::Row2); break;
		case 3: Btn->OnClicked.AddDynamic(this, &UStudyShelfWidget::Row3); break;
		case 4: Btn->OnClicked.AddDynamic(this, &UStudyShelfWidget::Row4); break;
		case 5: Btn->OnClicked.AddDynamic(this, &UStudyShelfWidget::Row5); break;
		case 6: Btn->OnClicked.AddDynamic(this, &UStudyShelfWidget::Row6); break;
		default: Btn->OnClicked.AddDynamic(this, &UStudyShelfWidget::Row7); break;
		}

		RowButtons.Add(Btn);
		RowTexts.Add(Txt);

		USizeBox* Box = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		Box->SetWidthOverride(520.f);
		Box->SetHeightOverride(40.f);
		Box->AddChild(Btn);

		if (UVerticalBoxSlot* S = ListBox->AddChildToVerticalBox(Box))
		{
			S->SetPadding(FMargin(0.f, 2.f));
		}
	}

	{
		UButton* CloseBtn = StudyUI::Button(WidgetTree, TEXT("关  上  （Esc）"), EStudyButtonStyle::Secondary, 22);
		CloseBtn->OnClicked.AddDynamic(this, &UStudyShelfWidget::OnCloseClicked);

		USizeBox* Box = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		Box->SetWidthOverride(520.f);
		Box->SetHeightOverride(44.f);
		Box->AddChild(CloseBtn);
		if (UVerticalBoxSlot* S = ListBox->AddChildToVerticalBox(Box))
		{
			S->SetPadding(FMargin(0.f, 12.f, 0.f, 0.f));
		}
	}

	if (UHorizontalBoxSlot* S = Root->AddChildToHorizontalBox(ListBox))
	{
		S->SetVerticalAlignment(VAlign_Top);
		S->SetPadding(FMargin(0.f, 0.f, 36.f, 0.f));
	}

	// ---------------- 详情列 ----------------
	DetailBox = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());

	DetailText = StudyUI::Text(WidgetTree, TEXT(""), 22, White);
	DetailText->SetAutoWrapText(true);
	if (UVerticalBoxSlot* S = DetailBox->AddChildToVerticalBox(DetailText))
	{
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 16.f));
	}

	{
		UButton* BuyBtn = StudyUI::Button(WidgetTree, TEXT("买   下"), EStudyButtonStyle::Primary, 24);
		BuyBtn->OnClicked.AddDynamic(this, &UStudyShelfWidget::OnBuyClicked);

		USizeBox* Box = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		Box->SetWidthOverride(240.f);
		Box->SetHeightOverride(48.f);
		Box->AddChild(BuyBtn);
		if (UVerticalBoxSlot* S = DetailBox->AddChildToVerticalBox(Box))
		{
			S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
		}
	}
	{
		UButton* BackBtn = StudyUI::Button(WidgetTree, TEXT("返   回"), EStudyButtonStyle::Secondary, 24);
		BackBtn->OnClicked.AddDynamic(this, &UStudyShelfWidget::OnBackClicked);

		USizeBox* Box = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		Box->SetWidthOverride(240.f);
		Box->SetHeightOverride(48.f);
		Box->AddChild(BackBtn);
		if (UVerticalBoxSlot* S = DetailBox->AddChildToVerticalBox(Box))
		{
			S->SetPadding(FMargin(0.f));
		}
	}

	if (UHorizontalBoxSlot* S = Root->AddChildToHorizontalBox(DetailBox))
	{
		S->SetVerticalAlignment(VAlign_Top);
	}

	// ---------------- 右列：抢货信息 ----------------
	BuyerText = StudyUI::Text(WidgetTree, TEXT(""), 20, Dim);
	BuyerText->SetAutoWrapText(true);

	USizeBox* RightBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	RightBox->SetWidthOverride(280.f);
	RightBox->AddChild(BuyerText);

	if (UHorizontalBoxSlot* S = Root->AddChildToHorizontalBox(RightBox))
	{
		S->SetVerticalAlignment(VAlign_Top);
		S->SetPadding(FMargin(36.f, 40.f, 0.f, 0.f));
	}

	DetailBox->SetVisibility(ESlateVisibility::Collapsed);
	SetVisibility(ESlateVisibility::Collapsed);
}

// ---------------- 开关 ----------------

void UStudyShelfWidget::Open(AMerchant* InOwner)
{
	OwnerMerchant = InOwner;
	bOpen = true;
	PendingSlot = -1;
	PendingItemId = INDEX_NONE;
	bPurchasePending = false;
	RefreshAccum = 0.f;
	SetVisibility(ESlateVisibility::Visible);
	ShowList();
	Refresh();
	SetWidgetInputLocked(true);

	// 拿键盘焦点，这样 Esc 能关面板
	SetIsFocusable(true);
	SetKeyboardFocus();
}

void UStudyShelfWidget::ClosePanel()
{
	bOpen = false;
	PendingSlot = -1;
	PendingItemId = INDEX_NONE;
	bPurchasePending = false;
	RefreshAccum = 0.f;
	SetVisibility(ESlateVisibility::Collapsed);
	SetWidgetInputLocked(false);
}

void UStudyShelfWidget::SetWidgetInputLocked(bool bLocked)
{
	// 注意：这里只是"立刻生效"的即时反馈（开面板的同一帧就能点到按钮）。
	// 真正的权威是 UStudyHUDWidget::SyncInputMode —— 它每帧把 IgnoreMove/Look 用
	// Reset + Set 的绝对量重写一遍。因为 SetIgnoreMoveInput(false) 只是"计数减 1"，
	// 不是清零；只靠加/减配对，中间任何一条路径漏掉就会永久卡住玩家。
	APlayerController* PC = GetOwningPlayer();
	if (!PC)
	{
		return;
	}

	if (bLocked)
	{
		// 面板开着的时候：显示鼠标、锁住移动和视角，否则玩家还能到处走
		PC->SetShowMouseCursor(true);
		FInputModeGameAndUI Mode;
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		Mode.SetHideCursorDuringCapture(false);
		PC->SetInputMode(Mode);
		PC->SetIgnoreMoveInput(true);
		PC->SetIgnoreLookInput(true);
	}
	else
	{
		PC->SetIgnoreMoveInput(false);
		PC->SetIgnoreLookInput(false);
		PC->SetShowMouseCursor(false);
		PC->SetInputMode(FInputModeGameOnly());
	}
}

void UStudyShelfWidget::ShowList()
{
	if (ListBox) { ListBox->SetVisibility(ESlateVisibility::Visible); }
	if (DetailBox) { DetailBox->SetVisibility(ESlateVisibility::Collapsed); }
}

void UStudyShelfWidget::ShowDetail(int32 SlotIndex)
{
	const StudyEconomy::FView View = StudyEconomy::Read(GetOwningPlayer());
	if (!View.bValid || !View.Shelf().IsValidIndex(SlotIndex))
	{
		return;
	}

	const FShelfSlot& RowRef = View.Shelf()[SlotIndex];
	const FHandicraftItem& It = RowRef.Item;

	PendingSlot = SlotIndex;
	PendingItemId = It.ItemId;
	PendingShelfDay = View.ShelfDay;
	bPurchasePending = false;

	if (DetailText)
	{
		DetailText->SetText(FText::FromString(FString::Printf(
			TEXT("%s\n\n标称金重：%.0f g\n价    格：%d 币\n黑商说含金量：%.0f%%\n\n「%s」"),
			*UstudyGameInstance::GetCategoryName(It.Category),
			It.NominalGrams, It.Price, It.DeclaredPurity * 100.f, *It.SalesPitch)));
	}

	if (ListBox) { ListBox->SetVisibility(ESlateVisibility::Collapsed); }
	if (DetailBox) { DetailBox->SetVisibility(ESlateVisibility::Visible); }
}

// ---------------- 刷新 ----------------

void UStudyShelfWidget::Refresh()
{
	const StudyEconomy::FView View = StudyEconomy::Read(GetOwningPlayer());
	if (!View.bValid)
	{
		return;
	}

	RowSlotIndex.Reset();

	FString BuyerLog;
	int32 SoldCount = 0;

	for (int32 i = 0; i < RowButtons.Num(); ++i)
	{
		const bool bHas = View.Shelf().IsValidIndex(i);
		if (!bHas)
		{
			if (RowTexts[i]) { RowTexts[i]->SetText(FText::GetEmpty()); }
			if (RowButtons[i]) { RowButtons[i]->SetIsEnabled(false); }
			RowSlotIndex.Add(INDEX_NONE);
			continue;
		}

		const FShelfSlot& RowRef = View.Shelf()[i];
		RowSlotIndex.Add(i);

		if (RowTexts[i])
		{
			if (RowRef.bSold)
			{
				RowTexts[i]->SetText(FText::FromString(FString::Printf(
					TEXT("%d.  %s   —— 已被人买走"),
					i + 1, *UstudyGameInstance::GetCategoryName(RowRef.Item.Category))));
				RowTexts[i]->SetColorAndOpacity(FSlateColor(StudyUI::Theme().Muted));
				RowTexts[i]->SetOpacity(0.55f);
			}
			else
			{
				RowTexts[i]->SetText(FText::FromString(FString::Printf(
					TEXT("%d.  %s    %.0f g    报 %.0f%%    %d 币"),
					i + 1, *UstudyGameInstance::GetCategoryName(RowRef.Item.Category),
					RowRef.Item.NominalGrams, RowRef.Item.DeclaredPurity * 100.f, RowRef.Item.Price)));
				RowTexts[i]->SetColorAndOpacity(FSlateColor(StudyUI::Theme().Text));
				RowTexts[i]->SetOpacity(1.f);
			}
		}

		if (RowButtons[i])
		{
			RowButtons[i]->SetIsEnabled(!RowRef.bSold);
		}

		if (RowRef.bSold)
		{
			++SoldCount;
			BuyerLog += FString::Printf(TEXT("· %s 买走了 %s\n"),
				RowRef.BuyerName.IsEmpty() ? TEXT("有人") : *RowRef.BuyerName,
				*UstudyGameInstance::GetCategoryName(RowRef.Item.Category));
		}
	}

	if (BuyerText)
	{
		BuyerText->SetText(FText::FromString(SoldCount > 0
			? FString::Printf(TEXT("今天被买走的：\n\n%s"), *BuyerLog)
			: TEXT("今天还没人动过这柜子。\n\n（手快有，手慢无）")));
	}
}

// ---------------- 按钮 ----------------

void UStudyShelfWidget::PickRow(int32 Index)
{
	if (bPurchasePending) { return; }
	if (!RowSlotIndex.IsValidIndex(Index))
	{
		return;
	}
	const int32 SlotIndex = RowSlotIndex[Index];
	if (SlotIndex == INDEX_NONE)
	{
		return;
	}
	ShowDetail(SlotIndex);
}

void UStudyShelfWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (!bOpen) { return; }
	RefreshAccum += InDeltaTime;
	if (RefreshAccum >= 0.25f)
	{
		RefreshAccum = 0.f;
		Refresh();
	}
}

bool UStudyShelfWidget::HandlePurchaseResult(int32 ItemId, bool bSuccess, const FString& Body)
{
	if (!bOpen || !bPurchasePending || ItemId != PendingItemId) { return false; }
	bPurchasePending = false;
	if (bSuccess)
	{
		PendingSlot = INDEX_NONE;
		PendingItemId = INDEX_NONE;
		ShowList();
		Refresh();
	}
	else if (DetailText)
	{
		DetailText->SetText(FText::FromString(Body));
	}
	return true;
}

void UStudyShelfWidget::DoBuy()
{
	const StudyEconomy::FView View = StudyEconomy::Read(GetOwningPlayer());
	if (!View.bValid || bPurchasePending || !View.Shelf().IsValidIndex(PendingSlot)) { return; }
	const FShelfSlot& SelectedShelfItem = View.Shelf()[PendingSlot];
	if (SelectedShelfItem.bSold || PendingShelfDay != View.ShelfDay || SelectedShelfItem.Item.ItemId != PendingItemId)
	{
		ShowList();
		Refresh();
		return;
	}
	if (View.Cash < SelectedShelfItem.Item.Price)
	{
		if (DetailText) { DetailText->SetText(FText::FromString(FString::Printf(TEXT("钱不够。\n\n要 %d 币，你只有 %d 币。"), SelectedShelfItem.Item.Price, View.Cash))); }
		return;
	}
	if (View.bMultiplayer)
	{
		if (AstudyPlayerController* PC = Cast<AstudyPlayerController>(GetOwningPlayer()))
		{
			bPurchasePending = true;
			if (DetailText) { DetailText->SetText(FText::FromString(TEXT("正在确认购买……"))); }
			PC->RequestM2EconomyTrade(OwnerMerchant, EStudyTradeAction::BuyCraft, 0.f, 0.f, PendingItemId, PendingShelfDay);
		}
		return;
	}
	UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	if (!GI) { return; }
	const StudyEconomy::FResult Outcome = StudyEconomy::Execute(StudyEconomy::ForSolo(*GI), EStudyTradeAction::BuyCraft,
		0.f, 0.f, PendingItemId, PendingShelfDay, TEXT("你"));
	if (Outcome.bSuccess)
	{
		if (!Outcome.Feed.IsEmpty()) { GI->PushFeed(TEXT("你") + Outcome.Feed); }
		UGameplayStatics::PlaySound2D(this, StudySounds::Cash(), 0.8f);
		PendingSlot = INDEX_NONE;
		PendingItemId = INDEX_NONE;
		ShowList();
		Refresh();
	}
	else if (DetailText)
	{
		DetailText->SetText(FText::FromString(Outcome.Body));
	}
}

void UStudyShelfWidget::OnBuyClicked()
{
	DoBuy();
}

void UStudyShelfWidget::OnBackClicked()
{
	PendingSlot = -1;
	PendingItemId = INDEX_NONE;
	bPurchasePending = false;
	ShowList();
	Refresh();
}

FReply UStudyShelfWidget::NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	if (bOpen && InKeyEvent.GetKey() == EKeys::Escape)
	{
		ClosePanel();
		return FReply::Handled();
	}
	return Super::NativeOnKeyDown(InGeometry, InKeyEvent);
}

void UStudyShelfWidget::OnCloseClicked()
{
	ClosePanel();
}

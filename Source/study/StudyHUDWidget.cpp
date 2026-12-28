// Fill out your copyright notice in the Description page of Project Settings.


#include "StudyHUDWidget.h"
#include "StudyLanRoomSubsystem.h"
#include "HAL/PlatformApplicationMisc.h"
#include "StudyRoomVoiceSubsystem.h"
#include "UI/StudyUIFactory.h"
#include "studyCharacter.h"
#include "studyGameState.h"
#include "studyGameInstance.h"
#include "studyMultiplayerPlayerState.h"
#include "studyPlayerController.h"
#include "Merchant.h"
#include "MineGenerator.h"
#include "MineElevator.h"
#include "StudyMineMinimap.h"
#include "StudyMineLevel.h"
#include "StudyPlayerIdentity.h"
#include "DropItem.h"
#include "BagHUD.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/WidgetLayoutLibrary.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/NativeWidgetHost.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Rendering/DrawElements.h"
#include "Widgets/SLeafWidget.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/TextBlock.h"
#include "Components/Button.h"
#include "Components/Border.h"
#include "Components/ProgressBar.h"
#include "Components/EditableTextBox.h"
#include "Components/SizeBox.h"
#include "Components/ScrollBox.h"
#include "Styling/CoreStyle.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"

namespace
{

	// A small vector badge needs no font glyph, file, material or cooked UI texture.
	class SStudySpeechBadge final : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SStudySpeechBadge) {}
		SLATE_END_ARGS()
		void Construct(const FArguments&) {}
		void SetLevel(float Value)
		{
			const uint8 Quantized = uint8(FMath::RoundToInt(FMath::Clamp(Value, 0.f, 1.f) * 63.f));
			if (Level != Quantized)
			{
				Level = Quantized;
				Invalidate(EInvalidateWidgetReason::Paint);
			}
		}
	private:
		uint8 Level = 0;
		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(43.f, 24.f); }
		virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&,
			FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool) const override
		{
			const float Strength = float(Level) / 63.f;
			const FLinearColor Tint = Style.GetColorAndOpacityTint();
			const FPaintGeometry Paint = Geometry.ToPaintGeometry();
			static const FSlateRoundedBoxBrush Plate(FLinearColor(0.015f,0.024f,0.025f,0.90f), 9.f);
			FSlateDrawElement::MakeBox(Out, Layer, Paint, &Plate, ESlateDrawEffect::None, Plate.GetTint(Style) * Tint);
			const auto Stroke = [&](TArray<FVector2f> Path, FLinearColor Color, float Width)
			{
				FSlateDrawElement::MakeLines(Out, Layer + 1, Paint, MoveTemp(Path), ESlateDrawEffect::None,
					Color * Tint, true, Width);
			};
			// Capsule, cradle and stand: legible even without colour or an emoji/font.
			const FLinearColor Ink(0.83f, 0.99f, 0.88f, 1.f);
			Stroke({{11,7},{12,5},{14,4},{16,5},{17,7},{17,11},{16,13},{14,14},{12,13},{11,11},{11,7}}, Ink, 1.6f);
			Stroke({{8,11},{8.7f,14},{11,16},{14,17},{17,16},{19.3f,14},{20,11}}, Ink, 1.5f);
			Stroke({{14,17},{14,20}}, Ink, 1.5f);
			Stroke({{10.5f,20},{17.5f,20}}, Ink, 1.5f);
			// Arc width, height and opacity follow received energy, never a timer or transmit key.
			for (int32 I = 0; I < 3; ++I)
			{
				const float A = FMath::Clamp((Strength - 0.22f * float(I)) * 1.65f, 0.f, 1.f);
				if (A <= 0.f) { continue; }
				const float X = 23.f + 4.f * float(I), H = 2.0f + float(I) * 1.25f + 2.5f * A;
				Stroke({{X,12.f-H},{X+1.6f+A,12.f-H*0.5f},{X+2.f+1.8f*A,12.f},
					{X+1.6f+A,12.f+H*0.5f},{X,12.f+H}}, FLinearColor(0.39f,0.98f,0.68f,0.25f+0.75f*A), 1.5f);
			}
			return Layer + 1;
		}
	};

	void Place(UCanvasPanel* Canvas, UWidget* W, const FVector2D& Anchor, const FVector2D& Align,
		const FVector2D& Pos)
	{
		if (UCanvasPanelSlot* Slot = Cast<UCanvasPanelSlot>(Canvas->AddChildToCanvas(W)))
		{
			Slot->SetAnchors(FAnchors(Anchor.X, Anchor.Y));
			Slot->SetAlignment(Align);
			Slot->SetAutoSize(true);
			Slot->SetPosition(Pos);
		}
	}
}

// ---------------- 搭控件树 ----------------

TSharedRef<SWidget> UStudyHUDWidget::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		BuildLayout();
	}
	return Super::RebuildWidget();
}

void UStudyHUDWidget::BuildLayout()
{
	UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
	WidgetTree->RootWidget = Root;
	NameplateCanvas = WidgetTree->ConstructWidget<UCanvasPanel>();
	NameplateCanvas->SetVisibility(ESlateVisibility::HitTestInvisible);
	NameplateCanvas->SetClipping(EWidgetClipping::ClipToBounds);
	UCanvasPanelSlot* NameplateSlot = Root->AddChildToCanvas(NameplateCanvas);
	NameplateSlot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
	NameplateSlot->SetOffsets(FMargin(0.f));
	// Camp remains the persistent world in multiplayer; create the widget here
	// and only show it while the local player is actually inside the mine.
	{
		MineMinimap = WidgetTree->ConstructWidget<UStudyMineMinimap>();
		MineMinimap->SetVisibility(ESlateVisibility::Collapsed);
		MineMinimap->SetClipping(EWidgetClipping::ClipToBounds);
		Place(Root, MineMinimap, FVector2D(1, 0), FVector2D(1, 0), FVector2D(-24, 24));
	}

	const FStudyUIStyle& Theme = StudyUI::Theme();
	const FLinearColor Gold = Theme.Accent;
	const FLinearColor Dim = Theme.Muted;

	// ---------------- 左上角：天数 + 时间 ----------------
	ClockBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	StudyUI::Panel(ClockBorder, Theme.HUDOpacity);
	ClockBorder->SetPadding(FMargin(16.f, 8.f));
	{
		UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		ClockText = StudyUI::Text(WidgetTree, TEXT("第 1 天   08:00"), 24, Theme.Text, true);
		Box->AddChildToVerticalBox(ClockText);

		MineTimeText = StudyUI::Text(WidgetTree, TEXT(""), 18, Theme.Warning);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(MineTimeText)))
		{
			S->SetPadding(FMargin(0.f, 4.f, 0.f, 0.f));
		}

		M2StatusText = StudyUI::Text(WidgetTree, TEXT(""), 17, Theme.Muted);
		M2StatusText->SetVisibility(ESlateVisibility::Collapsed);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(M2StatusText)))
		{
			S->SetPadding(FMargin(0.f, 4.f, 0.f, 0.f));
		}

		VoiceStatusText = StudyUI::Text(WidgetTree, TEXT(""), 17, Theme.Muted);
		VoiceStatusText->SetVisibility(ESlateVisibility::Collapsed);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(VoiceStatusText)))
		{
			S->SetPadding(FMargin(0.f, 4.f, 0.f, 0.f));
		}
		ClockBorder->SetContent(Box);
	}
	Place(Root, ClockBorder, FVector2D(0.f, 0.f), FVector2D(0.f, 0.f), FVector2D(36.f, 36.f));

	// ---------------- 左下角：背包 / 金重 / 现金 ----------------
	UBorder* Panel = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	StudyUI::Panel(Panel, Theme.HUDOpacity);
	Panel->SetPadding(FMargin(18.f, 14.f));
	{
		UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());

		Box->AddChildToVerticalBox(StudyUI::Text(WidgetTree, TEXT("背包"), 16, Dim));

		// 重量 + 百分比
		UHorizontalBox* WRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		WeightText = StudyUI::Text(WidgetTree, TEXT("0.0 / 50.0 kg"), 26, Theme.Text, true);
		PctText = StudyUI::Text(WidgetTree, TEXT("0%"), 26, Theme.Success, true);
		WRow->AddChildToHorizontalBox(WeightText);
		if (UHorizontalBoxSlot* S = Cast<UHorizontalBoxSlot>(WRow->AddChildToHorizontalBox(PctText)))
		{
			S->SetPadding(FMargin(18.f, 0.f, 0.f, 0.f));
		}
		Box->AddChildToVerticalBox(WRow);

		// 载重条
		LoadBar = WidgetTree->ConstructWidget<UProgressBar>(UProgressBar::StaticClass());
		LoadBar->SetPercent(0.f);
		StudyUI::Progress(LoadBar, Theme.Success);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(LoadBar)))
		{
			S->SetPadding(FMargin(0.f, 6.f, 0.f, 10.f));
			S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		}

		// 仓库黄金（累计已交回的，只在回营地时变）
		UHorizontalBox* GoldRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		GoldRow->AddChildToHorizontalBox(StudyUI::Text(WidgetTree, TEXT("仓库黄金"), 16, Dim));
		GoldText = StudyUI::Text(WidgetTree, TEXT("0.0 g"), 24, Gold, true);
		if (UHorizontalBoxSlot* S = Cast<UHorizontalBoxSlot>(GoldRow->AddChildToHorizontalBox(GoldText)))
		{
			S->SetPadding(FMargin(16.f, 0.f, 0.f, 0.f));
		}
		Box->AddChildToVerticalBox(GoldRow);

		// 现金
		UHorizontalBox* CashRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		CashRow->AddChildToHorizontalBox(StudyUI::Text(WidgetTree, TEXT("现金"), 16, Dim));
		CashText = StudyUI::Text(WidgetTree, TEXT("0"), 24, Gold, true);
		if (UHorizontalBoxSlot* S = Cast<UHorizontalBoxSlot>(CashRow->AddChildToHorizontalBox(CashText)))
		{
			S->SetPadding(FMargin(16.f, 0.f, 0.f, 0.f));
		}
		Box->AddChildToVerticalBox(CashRow);

		Panel->SetContent(Box);
	}
	Place(Root, Panel, FVector2D(0.f, 1.f), FVector2D(0.f, 1.f), FVector2D(36.f, -36.f));

	// ---------------- 准星 ----------------
	UTextBlock* Cross = StudyUI::Text(WidgetTree, TEXT("+"), 22, FLinearColor(1.f, 1.f, 1.f, 0.75f));
	Place(Root, Cross, FVector2D(0.5f, 0.5f), FVector2D(0.5f, 0.5f), FVector2D(0.f, 0.f));

	// ---------------- 准星下方的提示 ----------------
	// 准星提示：必须是纯白 + 黑色阴影。
	// 原来用淡黄 (1, 0.9, 0.5)：和头灯照亮的黄褐色岩石**亮度几乎一样**，
	// 两者都"很亮"，人眼只能靠色相区分，一晃眼就看不见了。
	// 白字靠的是"高亮 + 周围一圈黑边"，在任何背景上都能读。
	HintText = StudyUI::Text(WidgetTree, TEXT(""), 20, FLinearColor(1.f, 1.f, 1.f, 1.f), true);
	HintText->SetShadowOffset(FVector2D(2.f, 2.f));
	HintText->SetShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, 0.95f));
	HintText->SetJustification(ETextJustify::Center);
	Place(Root, HintText, FVector2D(0.5f, 0.5f), FVector2D(0.5f, 0.f), FVector2D(0.f, 40.f));

	// ---------------- 一次性提示（本趟带回） ----------------
	NoticeText = StudyUI::Text(WidgetTree, TEXT(""), 26, Gold, true);
	Place(Root, NoticeText, FVector2D(0.5f, 0.32f), FVector2D(0.5f, 0.5f), FVector2D(0.f, 0.f));

	// ---------------- 对话框 ----------------
	DialogBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	StudyUI::Panel(DialogBorder, 0.98f);
	DialogBorder->SetPadding(FMargin(30.f, 22.f));
	DialogBorder->SetVisibility(ESlateVisibility::Collapsed);
	{
		UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());

		DialogTitleText = StudyUI::Text(WidgetTree, TEXT("商人"), 28, Gold, true);
		Box->AddChildToVerticalBox(DialogTitleText);

		DialogBodyText = StudyUI::Text(WidgetTree, TEXT(""), 18, Theme.Text);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(DialogBodyText)))
		{
			S->SetPadding(FMargin(0.f, 8.f, 0.f, 14.f));
		}

		// 正文的可滚动版（每日播报那种长文本）：SizeBox 卡最高高度 → ScrollBox → 文本。
		// 只有 Character->IsDialogBodyScrollable() 为真时显示，平时隐藏。
		BodyScrollSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		BodyScrollSize->SetMaxDesiredHeight(520.f);

		DialogBodyScroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass());
		DialogBodyScroll->SetScrollBarVisibility(ESlateVisibility::Visible);

		DialogBodyScrollText = StudyUI::Text(WidgetTree, TEXT(""), 18, Theme.Text);
		DialogBodyScroll->AddChild(DialogBodyScrollText);

		BodyScrollSize->SetContent(DialogBodyScroll);
		BodyScrollSize->SetVisibility(ESlateVisibility::Collapsed);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(BodyScrollSize)))
		{
			S->SetPadding(FMargin(0.f, 8.f, 0.f, 14.f));
		}

		// 选项按钮（最多 6 个，多余的隐藏）
		// 为什么是 6：UButton::OnClicked 是动态多播委托，只能绑 UFUNCTION ——
		// 每个按钮必须配一个独立的 OnOptionN，没法在循环里绑带下标的 lambda。
		// 6 = 5 件货 + 1 个「算了/离开」；货再多就翻页（↑↓ / 滚轮）。
		for (int32 i = 0; i < 6; ++i)
		{
			UButton* Btn = StudyUI::Button(WidgetTree, TEXT(""), EStudyButtonStyle::Secondary, 20);

			switch (i)
			{
			case 0: Btn->OnClicked.AddDynamic(this, &UStudyHUDWidget::OnOption1); break;
			case 1: Btn->OnClicked.AddDynamic(this, &UStudyHUDWidget::OnOption2); break;
			case 2: Btn->OnClicked.AddDynamic(this, &UStudyHUDWidget::OnOption3); break;
			case 3: Btn->OnClicked.AddDynamic(this, &UStudyHUDWidget::OnOption4); break;
			case 4: Btn->OnClicked.AddDynamic(this, &UStudyHUDWidget::OnOption5); break;
			default: Btn->OnClicked.AddDynamic(this, &UStudyHUDWidget::OnOption6); break;
			}

			Btn->SetVisibility(ESlateVisibility::Collapsed);
			if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(Btn)))
			{
				S->SetPadding(FMargin(0.f, 0.f, 0.f, 8.f));
			}

			OptionButtons.Add(Btn);
		}

		// 行内数字输入：卖 [____] g  [确认]
		NumberRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());

		NumberLabelText = StudyUI::Text(WidgetTree, TEXT("卖"), 20, Theme.Text, true);
		NumberRow->AddChildToHorizontalBox(NumberLabelText);

		NumberBox = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass());
		NumberBox->SetHintText(FText::FromString(TEXT("克数")));
		{
			USizeBox* Box2 = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			Box2->SetWidthOverride(130.f);
			Box2->AddChild(NumberBox);

			if (UHorizontalBoxSlot* S = Cast<UHorizontalBoxSlot>(NumberRow->AddChildToHorizontalBox(Box2)))
			{
				S->SetPadding(FMargin(8.f, 0.f, 8.f, 0.f));
			}
		}

		NumberUnitText = StudyUI::Text(WidgetTree, TEXT("g"), 20, Theme.Text, true);
		NumberRow->AddChildToHorizontalBox(NumberUnitText);

		NumberSubmitButton = StudyUI::Button(WidgetTree, TEXT("确 认"), EStudyButtonStyle::Primary, 18);
		NumberSubmitButton->OnClicked.AddDynamic(this, &UStudyHUDWidget::OnNumberSubmit);
		if (UHorizontalBoxSlot* S = Cast<UHorizontalBoxSlot>(NumberRow->AddChildToHorizontalBox(NumberSubmitButton)))
		{
			S->SetPadding(FMargin(14.f, 0.f, 0.f, 0.f));
		}

		NumberRow->SetVisibility(ESlateVisibility::Collapsed);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(NumberRow)))
		{
			S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
		}

		// 第二个行内输入：掺黄铜那页要同时填"卖多少 g"和"掺多少 g"
		NumberRow2 = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());

		NumberRow2->AddChildToHorizontalBox(
			StudyUI::Text(WidgetTree, TEXT("掺"), 20, Theme.Text, true));

		NumberBox2 = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass());
		NumberBox2->SetHintText(FText::FromString(TEXT("黄铜克数")));
		{
			USizeBox* BrassBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			BrassBox->SetWidthOverride(130.f);
			BrassBox->AddChild(NumberBox2);

			if (UHorizontalBoxSlot* S = Cast<UHorizontalBoxSlot>(NumberRow2->AddChildToHorizontalBox(BrassBox)))
			{
				S->SetPadding(FMargin(8.f, 0.f, 8.f, 0.f));
			}
		}

		NumberRow2->AddChildToHorizontalBox(
			StudyUI::Text(WidgetTree, TEXT("g"), 20, Theme.Text, true));

		NumberSubmitButton2 = StudyUI::Button(WidgetTree, TEXT("确认掺入"), EStudyButtonStyle::Primary, 18);
		NumberSubmitButton2->OnClicked.AddDynamic(this, &UStudyHUDWidget::OnNumberSubmit2);
		if (UHorizontalBoxSlot* S = Cast<UHorizontalBoxSlot>(NumberRow2->AddChildToHorizontalBox(NumberSubmitButton2)))
		{
			S->SetPadding(FMargin(14.f, 0.f, 0.f, 0.f));
		}

		NumberRow2->SetVisibility(ESlateVisibility::Collapsed);
		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(NumberRow2)))
		{
			S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
		}

		StudyUI::Input(NumberBox, 22, true);
		StudyUI::Input(NumberBox2, 22, true);

		// 不放开「关闭」按钮：商人自己都有"算了 / 不买了"，
		// 想直接走开就按 E（或 Esc）
		Box->AddChildToVerticalBox(
			StudyUI::Text(WidgetTree, TEXT("按  E  或  Esc  关闭"), 15, Theme.Muted));

		DialogBorder->SetContent(Box);
	}
	Place(Root, DialogBorder, FVector2D(0.5f, 0.62f), FVector2D(0.5f, 0.5f), FVector2D(0.f, 0.f));

	// ---------------- 矿洞加载遮罩（全屏，必须最后加，才能盖住所有东西） ----------------
	// Two anchored halves close towards the centre before the opaque day card.
	auto MakeLid = [this, Root](bool bUpper)
	{
		auto* Lid = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		Lid->SetBrushColor(FLinearColor(0.003f, 0.005f, 0.012f, 1.f));
		Lid->SetRenderTransformPivot(FVector2D(.5f, bUpper ? 0.f : 1.f));
		Lid->SetVisibility(ESlateVisibility::Collapsed);
		auto* SlotLid = Root->AddChildToCanvas(Lid);
		SlotLid->SetAnchors(FAnchors(0.f, bUpper ? 0.f : .499f, 1.f, bUpper ? .501f : 1.f));
		SlotLid->SetOffsets(FMargin(0.f));
		return Lid;
	};
	UpperLid = MakeLid(true);
	LowerLid = MakeLid(false);
	LoadingBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	LoadingBorder->SetBrushColor(FLinearColor(0.f, 0.f, 0.f, 1.f));
	LoadingBorder->SetHorizontalAlignment(HAlign_Center);
	LoadingBorder->SetVerticalAlignment(VAlign_Center);
	{
		UVerticalBox* Box = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());

		LoadingText = StudyUI::Text(WidgetTree, TEXT("正在开挖矿洞……"), 30,
			Theme.Text, true);
		Box->AddChildToVerticalBox(LoadingText);

		USizeBox* BarBox = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		BarBox->SetWidthOverride(400.f);
		BarBox->SetHeightOverride(14.f);

		LoadingBar = WidgetTree->ConstructWidget<UProgressBar>(UProgressBar::StaticClass());
		LoadingBar->SetPercent(0.f);
		StudyUI::Progress(LoadingBar, Theme.Accent);
		BarBox->AddChild(LoadingBar);

		if (UVerticalBoxSlot* S = Cast<UVerticalBoxSlot>(Box->AddChildToVerticalBox(BarBox)))
		{
			S->SetPadding(FMargin(0.f, 18.f, 0.f, 0.f));
			S->SetHorizontalAlignment(HAlign_Center);
		}

		LoadingBorder->SetContent(Box);
	}
	LoadingBorder->SetVisibility(ESlateVisibility::Collapsed);
	if (UCanvasPanelSlot* LoadSlot = Cast<UCanvasPanelSlot>(Root->AddChildToCanvas(LoadingBorder)))
	{
		// 四边贴满屏幕
		LoadSlot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
		LoadSlot->SetOffsets(FMargin(0.f));
	}
	NetPanel = WidgetTree->ConstructWidget<UBorder>();
	StudyUI::Panel(NetPanel, .94f);
	NetPanel->SetPadding(FMargin(16, 12));
	NetHistory = StudyUI::Text(WidgetTree, TEXT(""), 16, Theme.Text);
	NetHistory->SetWrapTextAt(550.f);
	NetPanel->SetContent(NetHistory);
	Place(Root, NetPanel, FVector2D(1,.5), FVector2D(1,.5), FVector2D(-20,0));
	NetPanel->SetVisibility(ESlateVisibility::Collapsed);
}

// ---------------- 每帧刷新 ----------------

AstudyCharacter* UStudyHUDWidget::GetStudyCharacter() const
{
	return Cast<AstudyCharacter>(GetOwningPlayerPawn());
}

AstudyGameState* UStudyHUDWidget::GetStudyState() const
{
	UWorld* World = GetWorld();
	return World ? World->GetGameState<AstudyGameState>() : nullptr;
}

void UStudyHUDWidget::NativeConstruct()
{
	Super::NativeConstruct();

	// 关键：每进一个新关卡都先把输入状态复位。
	// SetInputMode / SetIgnoreMoveInput / SetIgnoreLookInput 挂在 PlayerController 上，
	// 切关卡不会自动清掉 —— 上次对话/面板开着时切走，就会把 GameAndUI + 锁移动带过去。
	bLastInputModal = false;
	bWasDialogOpen = false;
	LastDisplayedClock.Reset();
	LastDisplayedLoad.Reset();
	LastDisplayedGold.Reset();
	LastDisplayedCash.Reset();
	SinglePlayerMineCompletedAt = -1.0;
	bWasLoading = StudyMineLevel::IsProceduralMineWorld(GetWorld());
	SetLoadingState(bWasLoading);
	SyncInputMode(bWasLoading);
}

void UStudyHUDWidget::NativeDestruct()
{
	// Widget 被销毁（关卡切换 / 结束播放）时也要把输入还回去
	SetLoadingState(false);
	SyncInputMode(false);
	Super::NativeDestruct();
}

void UStudyHUDWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (auto* PC = GetOwningPlayer())
	{
		if (PC->WasInputKeyJustPressed(EKeys::F7) && GetWorld()->GetNetMode() == NM_ListenServer)
		{
			if (const auto* GI = GetGameInstance<UstudyGameInstance>(); GI && !GI->M2RoomCode.IsEmpty())
			{
				FPlatformApplicationMisc::ClipboardCopy(*UStudyLanRoomSubsystem::DisplayCode(GI->M2RoomCode));
				CopyNoticeUntil = FPlatformTime::Seconds() + 2.0;
			}
		}
		const bool bDown = PC->IsInputKeyDown(EKeys::F8);
		if (bDown && !bNetKeyDown) { bNetOpen = !bNetOpen; }
		bNetKeyDown = bDown;
		if (NetPanel)
		{
			const auto* Rooms = GetGameInstance()->GetSubsystem<UStudyLanRoomSubsystem>();
			const FString History = bNetOpen && Rooms ? Rooms->RoomHistory() : FString();
			if (!History.IsEmpty() && NetHistory->GetText().ToString() != History) { NetHistory->SetText(FText::FromString(History)); }
			NetPanel->SetVisibility(History.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
		}
	}
	Refresh(InDeltaTime);
}

void UStudyHUDWidget::Refresh(float InDeltaTime)
{
	if (APlayerController* PC = GetOwningPlayer())
	{
		if (ABagHUD* BagHud = Cast<ABagHUD>(PC->GetHUD()))
		{
			BagHud->UpdateSettlementPanel();
			if (BagHud->IsSettlementOpen())
			{
				if (NameplateCanvas) { NameplateCanvas->SetVisibility(ESlateVisibility::Collapsed); }
				if (DialogBorder) { DialogBorder->SetVisibility(ESlateVisibility::Collapsed); }
				SetLoadingState(false);
				bWasLoading = false;
				SyncInputMode(false);
				return;
			}
		}
	}
	if (VoiceStatusText)
	{
		const UStudyRoomVoiceSubsystem* Voice = GetWorld() ? GetWorld()->GetSubsystem<UStudyRoomVoiceSubsystem>() : nullptr;
		const FString Status = Voice ? Voice->GetHudStatus() : FString();
		VoiceStatusText->SetVisibility(Status.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
		if (Status != LastVoiceStatus)
		{
			LastVoiceStatus = Status;
			VoiceStatusText->SetText(FText::FromString(Status));
		}
		VoiceStatusText->SetColorAndOpacity(Voice && Voice->IsMicrophoneOpen() ? StudyUI::Theme().Success : StudyUI::Theme().Muted);
	}
	AstudyCharacter* Character = GetStudyCharacter();
	AstudyGameState* GS = GetStudyState();
	const auto JoinLabel = [this]() -> FString
	{
		const auto* Rooms = GetGameInstance()->GetSubsystem<UStudyLanRoomSubsystem>();
		return Rooms ? Rooms->JoinProgress() : FString(TEXT("正在加入游戏……"));
	};
	const bool bProceduralMineWorld = StudyMineLevel::IsProceduralMineWorld(GetWorld());
	if (!Character)
	{
		if (NameplateCanvas) { NameplateCanvas->SetVisibility(ESlateVisibility::Collapsed); }
		if (bProceduralMineWorld && GetWorld()->GetNetMode() == NM_Standalone)
		{
			if (LoadingText) { LoadingText->SetText(FText::FromString(TEXT("正在开挖矿洞……"))); }
			if (LoadingBar) { LoadingBar->SetPercent(0.f); LoadingBar->SetVisibility(ESlateVisibility::Visible); }
			SetLoadingState(true);
			bWasLoading = true;
			SyncInputMode(true);
		}
		else if (GetWorld() && GetWorld()->GetNetMode() != NM_Standalone)
		{
			if (LoadingText) { LoadingText->SetText(FText::FromString(JoinLabel())); }
			if (LoadingBar) { LoadingBar->SetVisibility(ESlateVisibility::Collapsed); }
			SetLoadingState(true);
			bWasLoading = true;
			SyncInputMode(true);
		}
		return;
	}
	const AstudyMultiplayerPlayerState* M2PS = Character->GetPlayerState<AstudyMultiplayerPlayerState>();
	const bool bViewingMine = M2PS ? M2PS->IsInMine() : bProceduralMineWorld;
	if (MineMinimap && bViewingMine)
	{
		if (!CachedMineGen.IsValid())
		{
			for (TActorIterator<AMineGenerator> It(GetWorld()); It; ++It)
			{
				if (It->bContinuousMine && (!M2PS || (GS && M2PS->ActiveMineIndex != INDEX_NONE
					&& It->MineRevision == GS->M2MineRevision
					&& It->GetActorLocation().Equals(StudyMineLevel::SharedMineOrigin(M2PS->ActiveMineIndex)))))
				{
					CachedMineGen = *It;
					break;
				}
			}
		}
		const bool bReady = CachedMineGen.IsValid() && CachedMineGen->IsEntryReady();
		MineMinimap->SetVisibility(bReady ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
		if (bReady)
		{
			MineMinimap->UpdateMap(*CachedMineGen.Get(), Character->GetActorLocation(), Character->GetControlRotation().Yaw);
		}
	}
	else if (MineMinimap)
	{
		MineMinimap->SetVisibility(ESlateVisibility::Collapsed);
		if (M2PS) { CachedMineGen.Reset(); }
	}

	// ---- 时间 ----
	if (GS && ClockText)
	{
		const int32 Total = FMath::FloorToInt(GS->GetClockMinutes());
		const int32 Day = GS->GetDayIndex();
		const FIntPoint Clock(Day, Total);
		if (!LastDisplayedClock.IsSet() || LastDisplayedClock.GetValue() != Clock)
		{
			LastDisplayedClock = Clock;
			ClockText->SetText(FText::FromString(FString::Printf(TEXT("第 %d/%d 天    %02d:%02d"),
				Day, UstudyGameInstance::TotalDays, Total / 60, Total % 60)));
		}

		float StopClock = 0.f;
		if (M2PS)
		{
			StopClock = M2PS->MineStopClockMinutes;
		}
		else if (const UstudyGameInstance* GI = Cast<UstudyGameInstance>(UGameplayStatics::GetGameInstance(this)))
		{
			StopClock = GI->MineStopClockMinutes;
		}
		if (StopClock > 0.f)
		{
			const int32 Stop = FMath::FloorToInt(StopClock);
			MineTimeText->SetText(FText::FromString(FString::Printf(TEXT("开采至   %02d:%02d"), Stop / 60, Stop % 60)));
			MineTimeText->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
		else
		{
			MineTimeText->SetVisibility(ESlateVisibility::Collapsed);
		}

		if (M2StatusText)
		{
			if (M2PS)
			{
				FString M2Line;
				if (GS->GetPhase() == EGamePhase::Finished)
				{
					M2Line = TEXT("本局结束 · 正在同步最终资产清单……");
				}
				else if (GS->GetPhase() == EGamePhase::WaitingToStart)
				{
					M2Line = FString::Printf(TEXT("等待开局 · 准备：%d/%d · 到床边准备开局"), GS->GetReadyPlayerCount(), GS->ReadyTarget);
				}
				else if (GS->GetPhase() == EGamePhase::InProgress && GS->GetDayIndex() >= AstudyGameState::TotalDays)
				{
					const int32 Ready = GS->GetReadyPlayerCount();
					const bool bAtDeadline = GS->GetClockMinutes() >= AstudyGameState::DayEndMinutes - 0.01f;
					if (!bAtDeadline && GS->AllPresentReady())
					{
						const int32 RealSeconds = FMath::CeilToInt(FMath::Max(0.f, AstudyGameState::DayEndMinutes - GS->GetClockMinutes())
							* AstudyGameState::RealSecondsPerGameHour / 60.f);
						M2Line = FString::Printf(TEXT("最后一天 · 准备：%d/%d · 等待 20:00（还剩 %d分%02d秒）"), Ready, GS->ReadyTarget, RealSeconds / 60, RealSeconds % 60);
					}
					else if (bAtDeadline && GS->AllPresentReady())
					{
						M2Line = TEXT("最后一天 · 全员已准备 · 正在结算……");
					}
					else
					{
						M2Line = FString::Printf(TEXT("最后一天 · 20:00 全员准备后结算 · 准备：%d/%d"), Ready, GS->ReadyTarget);
					}
				}
				else
				{
					M2Line = FString::Printf(TEXT("准备：%d/%d · %s"),
						GS->GetReadyPlayerCount(), GS->ReadyTarget, M2PS && M2PS->IsInBed() ? TEXT("按 E 起床") : TEXT("到床边睡觉"));
				}
				if (const UstudyGameInstance* RoomGI = GetGameInstance<UstudyGameInstance>())
				{
					if (!RoomGI->M2RoomCode.IsEmpty())
					{
						M2Line = FString::Printf(TEXT("房间码：%s  ·  %s"), *UStudyLanRoomSubsystem::DisplayCode(RoomGI->M2RoomCode), *M2Line);
					}
					if (GetWorld()->GetNetMode() == NM_ListenServer)
					{
						M2Line += RoomGI->M2RoomCode.IsEmpty() ? TEXT("\n正在获取房间码  ·  F8 联机记录") : FPlatformTime::Seconds() < CopyNoticeUntil ? TEXT("\n房间码已复制") : TEXT("\nF7 复制房间码  ·  F8 联机记录");
					}
				}
				M2StatusText->SetText(FText::FromString(M2Line));
				M2StatusText->SetVisibility(ESlateVisibility::HitTestInvisible);
			}
			else
			{
				M2StatusText->SetVisibility(ESlateVisibility::Collapsed);
			}
		}
	}

	// ---- 背包 ----
	const float Weight = M2PS ? M2PS->CarriedWeightKg : Character->GetCarriedWeightKg();
	const float MaxWeight = M2PS ? static_cast<float>(AstudyGameState::MaxCarryWeightKg) : Character->GetMaxCarryKg();
	const float Ratio = M2PS ? FMath::Clamp(Weight / FMath::Max(MaxWeight, 1.f), 0.f, 1.f) : Character->GetLoadRatio();

	const FVector Load(Weight, MaxWeight, Ratio);
	if (!LastDisplayedLoad.IsSet() || LastDisplayedLoad.GetValue() != Load)
	{
		LastDisplayedLoad = Load;
		if (WeightText) { WeightText->SetText(FText::FromString(FString::Printf(TEXT("%.2f / %.1f kg"), Weight, MaxWeight))); }
		if (PctText) { PctText->SetText(FText::FromString(FString::Printf(TEXT("%.0f%%"), Ratio * 100.f))); }
		if (LoadBar) { LoadBar->SetPercent(FMath::Clamp(Ratio, 0.f, 1.f)); }
	}

	// 载重颜色：绿 → 黄 → 红
	const FStudyUIStyle& Theme = StudyUI::Theme();
	const FLinearColor LoadColor = (Ratio < 0.6f) ? Theme.Success : (Ratio < 0.9f ? Theme.Warning : Theme.Danger);

	if (LoadBar)
	{
		LoadBar->SetFillColorAndOpacity(LoadColor);
	}
	if (PctText)
	{
		PctText->SetColorAndOpacity(FSlateColor(LoadColor));
	}
	if (WeightText)
	{
		WeightText->SetColorAndOpacity(FSlateColor(LoadColor));
	}

	// ---- 仓库黄金 / 现金 ----
	// 金重（背包里背着的）不显示：矿洞里只该看到背包重量在变。
	// 交到暂存点/卸货区之后才累加进"仓库黄金"，回营地时统一结算。
	int32 Cash = 0;
	float StoredGold = 0.f;
	if (M2PS)
	{
		Cash = M2PS->Cash;
		StoredGold = M2PS->GoldGrams;
	}
	else if (UstudyGameInstance* GI = Cast<UstudyGameInstance>(UGameplayStatics::GetGameInstance(this)))
	{
		Cash = GI->Cash;
		StoredGold = GI->GoldGrams;
	}

	if (GoldText && (!LastDisplayedGold.IsSet() || LastDisplayedGold.GetValue() != StoredGold))
	{
		LastDisplayedGold = StoredGold;
		GoldText->SetText(FText::FromString(FString::Printf(TEXT("%.1f g"), StoredGold)));
	}
	if (CashText && (!LastDisplayedCash.IsSet() || LastDisplayedCash.GetValue() != Cash))
	{
		LastDisplayedCash = Cash;
		CashText->SetText(FText::AsNumber(Cash));
	}

	// ---- 准星提示（对准的掉落物 / 附近商人） ----
	if (HintText)
	{
		FString Hint;
		if (Character->IsFocusingLadder())
		{
			Hint = TEXT("按  E  爬梯");
		}
		else if (const ADropItem* Drop = Character->GetFocusedDrop())
		{
			// 只报档位词，不报重量也不报精确百分比：
			// 报重量会让"捡不捡"退化成算数，报百分比会毁掉"挖出来才知道"的赌感。
			Hint = FString::Printf(TEXT("按  E  拾取      %s"), *Drop->GetPickupDescription());
		}
		if (AMerchant* M = Character->GetNearbyMerchant())
		{
			// 床 / 轮盘用专门的提示语
			if (Cast<AMineElevator>(M))
			{
				Hint = TEXT("按  E  使用矿井电梯");
			}
			else if (M->Kind == EMerchantKind::Bed)
			{
				Hint = (M2PS && M2PS->IsReady()) ? TEXT("按  E  取消准备") : TEXT("按  E  准备 / 休息");
			}
			else if (M->Kind == EMerchantKind::Roulette)
			{
				Hint = TEXT("按  E  玩一把轮盘");
			}
			else
			{
				Hint = FString::Printf(TEXT("按  E  和「%s」说话"), *M->DisplayName);
			}
		}
		if (M2PS && M2PS->IsInBed()) { Hint = TEXT("按  E  起床"); }
		HintText->SetText(FText::FromString(Hint));
		HintText->SetVisibility(Hint.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	}

	// ---- 一次性提示 ----
	if (NoticeText && GS)
	{
		FString Msg;
		if (!GS->GetNoticeText().IsEmpty())
		{
			Msg = GS->GetNoticeText();
		}
		else if (GS->GetNoticeGoldGrams() > 0.f)
		{
			Msg = FString::Printf(TEXT("本趟带回   %.1f g   黄金"), GS->GetNoticeGoldGrams());
		}

		const bool bShow = (!Msg.IsEmpty() && GS->GetNoticeTimeLeft() > 0.f);

		if (bShow)
		{
			NoticeText->SetText(FText::FromString(Msg));
			NoticeText->SetColorAndOpacity(FSlateColor(StudyUI::WithOpacity(Theme.Accent,
				FMath::Clamp(GS->GetNoticeTimeLeft() / 1.5f, 0.f, 1.f))));
		}

		NoticeText->SetVisibility(bShow ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	}

	// ---- 加载遮罩 ----
	// 房间与换日过渡只显示提示，下矿时显示本端生成进度。
	{
		bool bLoading = false;
		bool bShowBar = false;

		const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
		const AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(GetOwningPlayer());
		const bool bM2World = GetWorld() && GetWorld()->GetNetMode() != NM_Standalone;
		const bool bNextDay = bM2World && GS && GS->GetPhase() == EGamePhase::PreparingNextDay;
		const bool bJoining = (GI && GI->bRoomTravelPending) || (bM2World && (!GS || !M2PS || !StudyPC));
		const bool bResting = M2PS && M2PS->IsInBed() && GS && GS->GetPhase() == EGamePhase::InProgress;
		const bool bClosing = bResting && GS->AllPresentReady() && GS->GetDayIndex() < AstudyGameState::TotalDays;
		const float Target = bClosing || bNextDay ? 1.f : bResting ? .22f + .045f * FMath::Sin(GetWorld()->GetTimeSeconds() * 1.45f) : 0.f;
		LidAmount = FMath::FInterpConstantTo(LidAmount, Target, InDeltaTime, bClosing ? 1.05f : 1.8f);
		for (UBorder* Lid : { UpperLid.Get(), LowerLid.Get() })
		{
			Lid->SetRenderScale(FVector2D(1.f, LidAmount));
			Lid->SetVisibility(LidAmount > .001f ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
		}
		SleepTransitionTime = bNextDay ? SleepTransitionTime + InDeltaTime : 0.f;
		if (LoadingText)
		{
			const float Fade = FMath::Min(SleepTransitionTime / .45f, (2.4f - SleepTransitionTime) / .45f);
			LoadingText->SetRenderOpacity(bNextDay ? FMath::Clamp(Fade, 0.f, 1.f) : 1.f);
		}
		if (bNextDay || bJoining)
		{
			if (Character->IsDialogOpen()) { Character->CloseDialog(); }
			if (ABagHUD* BagHud = Cast<ABagHUD>(StudyPC ? StudyPC->GetHUD() : nullptr)) { BagHud->CloseHandicraftPanels(); }
			bLoading = true;
			if (LoadingText) { LoadingText->SetText(FText::FromString(bNextDay ? FString::Printf(TEXT("第 %d 天   ·   08:00"), GS->GetDayIndex()) : JoinLabel())); }
		}
		else if (M2PS && StudyPC && GS && StudyPC->IsM2MineEntryLoading())
		{
			bLoading = bShowBar = true;
			if (LoadingText) { LoadingText->SetText(FText::FromString(TEXT("正在开挖矿洞……"))); }
			if (LoadingBar) { LoadingBar->SetPercent(StudyPC->GetM2MineEntryProgress(GS->M2MineRevision)); }
		}
		else if (Character->IsTransitioning())
		{
			bLoading = true;
			if (LoadingText)
			{
				LoadingText->SetText(FText::FromString(Character->GetTransitionText()));
			}
		}
		else if (!M2PS)
		{
			if (!CachedMineGen.IsValid())
			{
				if (UWorld* World = GetWorld())
				{
					for (TActorIterator<AMineGenerator> It(World); It; ++It)
					{
						CachedMineGen = *It;
						break;
					}
				}
			}

			const bool bMineReady = CachedMineGen.IsValid() && CachedMineGen->IsEntryReady();
			const double Now = FPlatformTime::Seconds();
			if (bProceduralMineWorld && bMineReady && SinglePlayerMineCompletedAt < 0.0)
			{
				SinglePlayerMineCompletedAt = Now;
			}
			const bool bShowingCompletion = bProceduralMineWorld && bMineReady
				&& Now - SinglePlayerMineCompletedAt < StudyMineLevel::LoadingCompleteDisplaySeconds;
			if ((bProceduralMineWorld || CachedMineGen.IsValid()) && (!bMineReady || bShowingCompletion))
			{
				bLoading = true;
				bShowBar = true;

				if (LoadingText)
				{
					LoadingText->SetText(FText::FromString(TEXT("正在开挖矿洞……")));
				}
				if (LoadingBar)
				{
					LoadingBar->SetPercent(CachedMineGen.IsValid() ? CachedMineGen->GetBuildProgress() : 0.f);
				}
			}
		}

		if (LoadingBar)
		{
			LoadingBar->SetVisibility(bShowBar ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
		}

		if (bLoading != bWasLoading)
		{
			SetLoadingState(bLoading);
			bWasLoading = bLoading;
		}
	}

	// ---- 对话框 ----
	const bool bDialogOpen = Character->IsDialogOpen();

	// 数字输入行的单位：卖金是 g，卖工艺品是 %。
	// 这里必须每帧比对字符串 —— 因为"选项页 → 数字页"是在同一个对话里切换的
	// （没有关闭再打开），只靠"对话框刚打开"那一下判断，单位会一直是上一次的 g。
	if (NumberUnitText)
	{
		const FString Unit = Character->GetDialogNumberUnit();
		if (!Unit.Equals(LastNumberUnit))
		{
			LastNumberUnit = Unit;
			NumberUnitText->SetText(FText::FromString(Unit));
		}

		// 行首字和输入框灰字也跟着换：卖金是「卖 / 克数」，工艺品报价是「卖 / 含量」。
		// 不换的话报含金量那一页会写成"卖 克数 %"，玩家会以为要填克数。
		const FString Label = Character->GetDialogNumberLabel();
		if (NumberLabelText && !Label.Equals(LastNumberLabel))
		{
			LastNumberLabel = Label;
			NumberLabelText->SetText(FText::FromString(Label));
		}

		const FString Hint = Character->GetDialogNumberHint();
		if (NumberBox && !Hint.Equals(LastNumberHint))
		{
			LastNumberHint = Hint;
			NumberBox->SetHintText(FText::FromString(Hint));
		}
	}

	bWasDialogOpen = bDialogOpen;

	// 输入模式/输入锁的切换统一由 SyncInputMode 每帧算一遍，这里不再单独处理

	if (DialogBorder)
	{
		DialogBorder->SetVisibility(bDialogOpen ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);

		if (bDialogOpen)
		{
			DialogTitleText->SetText(FText::FromString(Character->GetDialogTitle()));

			// 正文：短的直接摆；长的（每日播报）换成可滚动的那一版
			const bool bScrollBody = Character->IsDialogBodyScrollable();
			const FString& Body = Character->GetDialogBody();

			if (DialogBodyText)
			{
				DialogBodyText->SetVisibility(bScrollBody
					? ESlateVisibility::Collapsed
					: ESlateVisibility::SelfHitTestInvisible);

				if (!bScrollBody)
				{
					DialogBodyText->SetText(FText::FromString(Body));
				}
			}

			if (BodyScrollSize)
			{
				BodyScrollSize->SetVisibility(bScrollBody
					? ESlateVisibility::Visible
					: ESlateVisibility::Collapsed);
			}

			if (bScrollBody && DialogBodyScrollText)
			{
				// 换了一份新内容才重写 + 回到顶部（否则别打断玩家正在滚的位置）
				if (!Body.Equals(LastScrollBody))
				{
					LastScrollBody = Body;
					DialogBodyScrollText->SetText(FText::FromString(Body));

					if (DialogBodyScroll)
					{
						DialogBodyScroll->SetScrollOffset(0.f);
					}
				}
			}
			else
			{
				LastScrollBody.Reset();
			}

			const TArray<FString>& Options = Character->GetDialogOptions();
			for (int32 i = 0; i < OptionButtons.Num(); ++i)
			{
				UButton* Btn = OptionButtons[i];
				if (!Btn)
				{
					continue;
				}

				const bool bValid = Options.IsValidIndex(i);
				Btn->SetVisibility(bValid ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);

				if (bValid)
				{
					if (UTextBlock* Label = Cast<UTextBlock>(Btn->GetChildAt(0)))
					{
						Label->SetText(FText::FromString(Options[i]));
					}
				}
			}

			// 行内数字输入：只在商人允许"自己填克数"时出现
			if (NumberRow)
			{
				const bool bShowNumber = (Character->GetDialogGoldHeld() > 0.f);
				NumberRow->SetVisibility(bShowNumber ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);

				// 由隐到显 = 换了一页：清空上一次的字，让商人重新预填
				if (bShowNumber && !bNumberRowVisible)
				{
					if (NumberBox)
					{
						NumberBox->SetText(FText::GetEmpty());
					}
					AppliedPrefill1 = -1;
				}
				bNumberRowVisible = bShowNumber;

				// 商人要求预填（例如填超了，改成最大值）
				if (NumberBox && bShowNumber)
				{
					const int32 Ver = Character->GetDialogNumberPrefillVersion(false);
					if (Ver != AppliedPrefill1)
					{
						AppliedPrefill1 = Ver;
						NumberBox->SetText(FText::FromString(Character->GetDialogNumberPrefill(false)));
					}
				}
			}

			// 第二行（掺黄铜）
			if (NumberRow2)
			{
				const bool bShowNumber2 = (Character->GetDialogGoldHeld2() > 0.f);
				NumberRow2->SetVisibility(bShowNumber2 ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);

				if (bShowNumber2 && !bNumberRow2Visible)
				{
					if (NumberBox2)
					{
						NumberBox2->SetText(FText::GetEmpty());
					}
					AppliedPrefill2 = -1;
				}
				bNumberRow2Visible = bShowNumber2;

				if (NumberBox2 && bShowNumber2)
				{
					const int32 Ver2 = Character->GetDialogNumberPrefillVersion(true);
					if (Ver2 != AppliedPrefill2)
					{
						AppliedPrefill2 = Ver2;
						NumberBox2->SetText(FText::FromString(Character->GetDialogNumberPrefill(true)));
					}
				}
			}
		}
	}

	// 最后一步：按"现在到底开着什么界面"把输入状态重算一遍（绝对量写回，永远自愈）
	SyncInputMode(bWasLoading);
	RefreshNameplates(*Character, GS);
}

void UStudyHUDWidget::RefreshNameplates(AstudyCharacter& Viewer, const AstudyGameState* State)
{
	APlayerController* PC = GetOwningPlayer();
	if (!NameplateCanvas || !PC || !GetWorld()) { return; }
	const ABagHUD* HUD = Cast<ABagHUD>(PC->GetHUD());
	if (bWasLoading || (HUD && HUD->IsMenuOpen()) || (State && State->GetPhase() == EGamePhase::Finished))
	{
		NameplateCanvas->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	NameplateCanvas->SetVisibility(ESlateVisibility::HitTestInvisible);
	const AstudyMultiplayerPlayerState* LocalPS = Viewer.GetPlayerState<AstudyMultiplayerPlayerState>();
	const bool bInMine = LocalPS ? LocalPS->IsInMine() : StudyMineLevel::IsProceduralMineWorld(GetWorld());
	FVector ViewLocation;
	FRotator ViewRotation;
	PC->GetPlayerViewPoint(ViewLocation, ViewRotation);
	const FVector2D ViewSize = NameplateCanvas->GetCachedGeometry().GetLocalSize();
	TSet<TWeakObjectPtr<AActor>, DefaultKeyFuncs<TWeakObjectPtr<AActor>>, TInlineSetAllocator<16>> Visible;

	TSet<TWeakObjectPtr<AActor>, DefaultKeyFuncs<TWeakObjectPtr<AActor>>, TInlineSetAllocator<4>> VisibleBadges;
	const UStudyRoomVoiceSubsystem* Voice = GetWorld()->GetSubsystem<UStudyRoomVoiceSubsystem>();
	const auto PlaceName = [&](AActor& Target, const FString& Name, const FVector& Anchor,
		const FLinearColor& Color, float RangeCm, bool bThroughWalls) -> TOptional<FVector2D>
	{
		if (Name.IsEmpty() || FVector::DistSquared(ViewLocation, Anchor) > FMath::Square(double(RangeCm))) { return {}; }
		FVector2D Position;
		if (!UWidgetLayoutLibrary::ProjectWorldLocationToWidgetPosition(PC, Anchor, Position, true)
			|| Position.X < 0.f || Position.Y < 0.f || Position.X > ViewSize.X || Position.Y > ViewSize.Y)
		{
			return {};
		}
		if (!bThroughWalls)
		{
			FCollisionQueryParams Params(SCENE_QUERY_STAT(StudyNameplate), false, &Viewer);
			Params.AddIgnoredActor(&Target);
			if (GetWorld()->LineTraceTestByChannel(ViewLocation, Anchor, ECC_Visibility, Params)) { return {}; }
		}

		const TWeakObjectPtr<AActor> Key(&Target);
		UTextBlock* Label = Nameplates.FindOrAdd(Key).Get();
		if (!Label)
		{
			Label = StudyUI::Text(WidgetTree, Name, 16, Color, true);
			FSlateFontInfo Font = Label->GetFont();
			Font.OutlineSettings.OutlineSize = 2;
			Font.OutlineSettings.OutlineColor = FLinearColor(0.f, 0.f, 0.f, .9f);
			Label->SetFont(Font);
			Place(NameplateCanvas, Label, FVector2D::ZeroVector, FVector2D(.5f, 1.f), Position);
			Nameplates[Key] = Label;
		}
		else if (Label->GetText().ToString() != Name)
		{
			Label->SetText(FText::FromString(Name));
		}
		Label->SetColorAndOpacity(FSlateColor(Color));
		Label->SetVisibility(ESlateVisibility::HitTestInvisible);
		CastChecked<UCanvasPanelSlot>(Label->Slot)->SetPosition(Position);
		Visible.Add(Key);
		return Position;
	};

	if (LocalPS && State)
	{
		for (APlayerState* Entry : State->PlayerArray)
		{
			const AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(Entry);
			if (!PS || PS == LocalPS || !PS->IsAlive() || PS->IsInMine() != bInMine
				|| (bInMine && PS->ActiveMineIndex != LocalPS->ActiveMineIndex)) { continue; }
			if (AstudyCharacter* Character = Cast<AstudyCharacter>(PS->GetPawn()))
			{
				const double Height = Character->GetSimpleCollisionHalfHeight() + 23.0;
				const FVector NameAnchor = PS->IsInBed() ? PS->SleepBed.TransformPosition(FVector(-45, 0, 64))
					: Character->GetActorLocation() + FVector(0, 0, Height);
				const TOptional<FVector2D> Position = PlaceName(*Character, PS->GetPlayerName(), NameAnchor,
					StudyPlayerIdentity::Color(PS->NameColorIndex), bInMine ? 8000.f : 2500.f, bInMine);
				const float Level = Voice && Position.IsSet() ? Voice->GetRemoteSpeechLevel(*PS) : 0.f;
				if (Level <= 0.01f) { continue; }
				// Mine nameplates deliberately allow finding teammates through rock; do not also disclose
				// their speaking activity through opaque geometry. Aim at the body, not air above a low roof.
				if (bInMine)
				{
					FCollisionQueryParams Params(SCENE_QUERY_STAT(StudySpeechBadge), false, &Viewer);
					Params.AddIgnoredActor(Character);
					const FVector Head = Character->GetActorLocation() + FVector(0, 0, Height - 36.0);
					if (GetWorld()->LineTraceTestByChannel(ViewLocation, Head, ECC_Visibility, Params)) { continue; }
				}
				const TWeakObjectPtr<AActor> Key(Character);
				const UTextBlock* NameLabel = Nameplates.FindRef(Key).Get();
				const double LabelHeight = NameLabel ? FMath::Max(22.0, double(NameLabel->GetDesiredSize().Y)) : 22.0;
				const FVector2D BadgePosition = Position.GetValue() - FVector2D(0.0, LabelHeight + 2.0);
				if (BadgePosition.Y < 24.0) { continue; }
				UNativeWidgetHost* Host = SpeechBadges.FindOrAdd(Key).Get();
				if (!Host)
				{
					Host = WidgetTree->ConstructWidget<UNativeWidgetHost>();
					Place(NameplateCanvas, Host, FVector2D::ZeroVector, FVector2D(.5f, 1.f), BadgePosition);
					SpeechBadges[Key] = Host;
				}
				TSharedPtr<SStudySpeechBadge> Badge = StaticCastSharedPtr<SStudySpeechBadge>(Host->GetContent());
				if (!Badge) { Badge = SNew(SStudySpeechBadge); Host->SetContent(Badge.ToSharedRef()); }
				Badge->SetLevel(Level);
				CastChecked<UCanvasPanelSlot>(Host->Slot)->SetPosition(BadgePosition);
				Host->SetVisibility(ESlateVisibility::HitTestInvisible);
				VisibleBadges.Add(Key);
			}
		}
	}
	if (!bInMine)
	{
		for (TActorIterator<AMerchant> It(GetWorld()); It; ++It)
		{
			AMerchant* Merchant = *It;
			if (Merchant->IsHidden() || !Merchant->IsNpc() || Merchant->Kind == EMerchantKind::MineGuide) { continue; }
			FVector Center, Extent;
			Merchant->GetActorBounds(false, Center, Extent);
			PlaceName(*Merchant, Merchant->DisplayName, Center + FVector(0, 0, Extent.Z + 18.0),
				StudyUI::Theme().Accent, 1800.f, false);
		}
	}
	for (auto It = SpeechBadges.CreateIterator(); It; ++It)
	{
		UNativeWidgetHost* Host = It.Value().Get();
		if (!It.Key().IsValid() || !Host)
		{
			if (Host) { Host->RemoveFromParent(); }
			It.RemoveCurrent();
		}
		else if (!VisibleBadges.Contains(It.Key()))
		{
			Host->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
	for (auto It = Nameplates.CreateIterator(); It; ++It)
	{
		UTextBlock* Label = It.Value().Get();
		if (!It.Key().IsValid() || !Label)
		{
			if (Label) { Label->RemoveFromParent(); }
			It.RemoveCurrent();
		}
		else if (!Visible.Contains(It.Key()))
		{
			Label->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
}

// ---------------- 交互 ----------------

void UStudyHUDWidget::ScrollBodyBy(float Pixels)
{
	if (!DialogBodyScroll || FMath::IsNearlyZero(Pixels))
	{
		return;
	}

	const float End = FMath::Max(0.f, DialogBodyScroll->GetScrollOffsetOfEnd());
	DialogBodyScroll->SetScrollOffset(
		FMath::Clamp(DialogBodyScroll->GetScrollOffset() + Pixels, 0.f, End));
}

FReply UStudyHUDWidget::NativeOnMouseWheel(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	// 鼠标停在对话框上时滚轮会被 UMG 先吃掉（到不了视口的 MouseWheelAxis），
	// 所以这里再接一份：对话开着就把滚轮当翻页 / 滚正文。
	AstudyCharacter* Character = GetStudyCharacter();
	const float Delta = InMouseEvent.GetWheelDelta();
	if (Character && Character->IsDialogOpen() && FMath::Abs(Delta) > 0.01f)
	{
		// ① 长正文（每日播报）：滚正文本身
		if (Character->IsDialogBodyScrollable())
		{
			ScrollBodyBy(Delta > 0.f ? -48.f : 48.f);
			return FReply::Handled();
		}

		// ② 列表（卖工艺品 / 听泉鉴宝）：翻页。往上滚 = 看前面的
		Character->ScrollDialogList(Delta > 0.f ? -1 : 1);
		return FReply::Handled();
	}

	return Super::NativeOnMouseWheel(InGeometry, InMouseEvent);
}

void UStudyHUDWidget::ChooseOption(int32 Index)
{
	if (AstudyCharacter* Character = GetStudyCharacter())
	{
		Character->ChooseDialogOption(Index);
	}
}

void UStudyHUDWidget::OnNumberSubmit()
{
	AstudyCharacter* Character = GetStudyCharacter();
	if (!Character || !NumberBox)
	{
		return;
	}

	const float Value = FCString::Atof(*NumberBox->GetText().ToString());
	Character->DialogSubmitNumber(Value);
}

void UStudyHUDWidget::OnNumberSubmit2()
{
	AstudyCharacter* Character = GetStudyCharacter();
	if (!Character || !NumberBox2)
	{
		return;
	}

	const float Value = FCString::Atof(*NumberBox2->GetText().ToString());
	Character->DialogSubmitNumber2(Value);
}

void UStudyHUDWidget::OnDialogClose()
{
	if (AstudyCharacter* Character = GetStudyCharacter())
	{
		Character->CloseDialog();
	}
}

void UStudyHUDWidget::SetLoadingState(bool bLoading)
{
	if (LoadingBorder)
	{
		LoadingBorder->SetVisibility(bLoading ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}

	// 加载期间"不许动/不许挖不许捡"现在由 SyncInputMode 每帧算（Reset + SetIgnore* / 动作屏蔽），
	// 不再用 DisableInput / EnableInput —— 那两个是往输入组件"栈"里 Push/Pop，
	// 和其它地方交叉调用会把栈搞乱，典型症状就是界面关了却永远收不到输入。
}

void UStudyHUDWidget::SyncInputMode(bool bLoading)
{
	APlayerController* PC = GetOwningPlayer();
	if (!PC)
	{
		return;
	}

	AstudyCharacter* Character = GetStudyCharacter();
	AstudyGameState* GS = GetStudyState();

	// 会拦住玩家的六种情况：对话 / 货架 / 工艺品背包 / 暂停菜单 / 加载 / 对局结算
	bool bPanelOpen = false;
	bool bMenuOpen = false;
	bool bSettlementOpen = false;
	if (ABagHUD* BagHud = Cast<ABagHUD>(PC->GetHUD()))
	{
		bPanelOpen = BagHud->IsHandicraftPanelOpen();
		bMenuOpen = BagHud->IsMenuOpen();
		bSettlementOpen = BagHud->IsSettlementOpen();
		// A dialogue can arrive asynchronously (morning report, trade receipt, etc.).
		// Close the informational overlay before the actionable UI gets mouse input.
		if (!Character || Character->IsDialogOpen() || Character->IsTransitioning() || bPanelOpen || bMenuOpen
			|| bLoading || bSettlementOpen || (GS && GS->GetPhase() == EGamePhase::Finished))
		{
			BagHud->CloseRank();
		}
	}

	const bool bDialogOpen = (Character && Character->IsDialogOpen());
	const bool bMatchOver = (GS && GS->GetPhase() == EGamePhase::Finished);

	// 对话、面板、菜单及最终账本都需要鼠标；加载遮罩和快照同步阶段只锁动作。
	const bool bBlockActions = bLoading || bMatchOver || bPanelOpen || bMenuOpen;
	const bool bLockMove = bBlockActions || bDialogOpen;
	const bool bShowCursor = bDialogOpen || bPanelOpen || bMenuOpen || bSettlementOpen;

	// ---- ① 移动 / 视角：每帧先清零，再按当前状态加锁 ----
	// 绝对量写回，所以任何一方漏了配对都不会把玩家永久锁死。
	PC->ResetIgnoreMoveInput();
	PC->ResetIgnoreLookInput();
	if (bLockMove)
	{
		PC->SetIgnoreMoveInput(true);
		PC->SetIgnoreLookInput(true);
	}

	// 只在"锁"翻转的那一帧打日志：以后谁再把这个锁搞住，日志里一眼能看到是哪个界面干的
	if (bLockMove != bLastLockMove)
	{
		bLastLockMove = bLockMove;
		UE_LOG(LogTemp, Log,
			TEXT("[Input] 移动锁 %s   （货架/背包=%d 菜单=%d 对话=%d 加载=%d 结算=%d）"),
			bLockMove ? TEXT("开") : TEXT("关"),
			bPanelOpen ? 1 : 0, bMenuOpen ? 1 : 0, bDialogOpen ? 1 : 0,
			bLoading ? 1 : 0, bMatchOver ? 1 : 0);
	}

	// ---- ② 鼠标 / 输入模式：只在状态翻转的那一帧改，避免每帧 SetInputMode 打掉控件焦点 ----
	if (bShowCursor != bLastInputModal)
	{
		PC->SetShowMouseCursor(bShowCursor);

		if (bShowCursor)
		{
			FInputModeGameAndUI Mode;
			Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
			Mode.SetHideCursorDuringCapture(false);
			PC->SetInputMode(Mode);
		}
		else
		{
			PC->SetInputMode(FInputModeGameOnly());
		}

		bLastInputModal = bShowCursor;
	}

	// ---- ③ 动作级屏蔽：E / 跳跃 / 挖掘（这三条不吃 IgnoreMoveInput，只能在角色里挡）----
	if (Character)
	{
		Character->SetGameplayInputBlocked(bBlockActions);
	}
}

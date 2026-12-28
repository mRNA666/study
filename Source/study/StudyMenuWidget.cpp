// Fill out your copyright notice in the Description page of Project Settings.

#include "StudyMenuWidget.h"
#include "StudyRoomVoiceSubsystem.h"
#include "UI/StudyUIFactory.h"
#include "studyCharacter.h"
#include "studyPlayerController.h"
#include "studyGameInstance.h"
#include "StudyPlayerIdentity.h"
#include "StudyLanRoomSubsystem.h"
#include "StudyReconnectSubsystem.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ButtonSlot.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Brushes/SlateNoResource.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/ScaleBox.h"
#include "Components/ScaleBoxSlot.h"
#include "Engine/Texture2D.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/Slider.h"
#include "Components/Spacer.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Styling/CoreStyle.h"
#include "InputCoreTypes.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "AudioDevice.h"
#include "AudioDeviceHandle.h"

namespace
{
	// A single presentation canvas keeps the backdrop and text anchored left
	// even when the screen isn't 16:9. The picture uses independent cover scaling.
	constexpr float MenuWidth = 1600.f;
	constexpr float MenuHeight = 900.f;
	constexpr float MenuLeft = 72.f;
	constexpr float NavWidth = 434.f;
	const FLinearColor MenuGold(FColor(246, 218, 159));
	const FLinearColor MenuPaper(FColor(244, 234, 211));
	const FLinearColor MenuDim(FColor(210, 199, 179));
	const FLinearColor MenuLine(FColor(227, 170, 82));

	FSlateBrush MenuBrush(const FLinearColor& Fill, const FLinearColor& Edge, float Width)
	{
		return FSlateRoundedBoxBrush(Fill, 2.f, Edge, Width);
	}

	FSlateBrush MenuIdleBrush()
	{
		return MenuBrush(FLinearColor::Transparent, FLinearColor::Transparent, 0.f);
	}

	UTextBlock* MenuText(UWidgetTree* Tree, const FString& Label, int32 Size, const FLinearColor& Color, bool bBold = false)
	{
		UTextBlock* Text = StudyUI::Text(Tree, Label, Size, Color, bBold);
		Text->SetShadowOffset(FVector2D(1.3f, 1.8f));
		Text->SetShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, .82f));
		return Text;
	}

	USizeBox* MenuUIWidthBox(UWidgetTree* Tree, UWidget* W, float Width)
	{
		USizeBox* Box = Tree->ConstructWidget<USizeBox>();
		Box->SetWidthOverride(Width);
		Box->AddChild(W);
		return Box;
	}

	USizeBox* MenuUISizeBox(UWidgetTree* Tree, UWidget* W, float Width, float Height)
	{
		USizeBox* Box = MenuUIWidthBox(Tree, W, Width);
		Box->SetHeightOverride(Height);
		return Box;
	}

	void MenuUIRow(UVerticalBox* Box, UWidget* W, float PadY = 5.f)
	{
		if (UVerticalBoxSlot* Slot = Box->AddChildToVerticalBox(W))
		{
			Slot->SetPadding(FMargin(0.f, PadY));
			Slot->SetHorizontalAlignment(HAlign_Left);
		}
	}

	USizeBox* MakeButton(UWidgetTree* Tree, const FString& Label, float W, float H, UButton*& OutButton,
		int32 FontSize = 27, EStudyButtonStyle Role = EStudyButtonStyle::Secondary)
	{
		UButton* B = Tree->ConstructWidget<UButton>();
		const FLinearColor Edge = Role == EStudyButtonStyle::Danger ? FLinearColor(FColor(244, 176, 119)) : MenuLine;
		FButtonStyle Style = B->GetStyle();
		Style.SetNormal(MenuIdleBrush());
		Style.SetHovered(MenuBrush(FLinearColor(.040f, .026f, .011f, .46f), Edge, 1.5f));
		Style.SetPressed(MenuBrush(FLinearColor(.075f, .045f, .014f, .68f), Edge, 2.f));
		Style.SetDisabled(MenuIdleBrush());
		Style.SetNormalPadding(FMargin(14.f, 2.f));
		Style.SetPressedPadding(FMargin(14.f, 2.f));
		B->SetStyle(Style);
		B->SetBackgroundColor(FLinearColor::White);
		UTextBlock* Text = MenuText(Tree, Label, FontSize, MenuGold, true);
		if (UButtonSlot* Slot = Cast<UButtonSlot>(B->AddChild(Text)))
		{
			Slot->SetPadding(FMargin(0.f));
			Slot->SetHorizontalAlignment(HAlign_Left);
			Slot->SetVerticalAlignment(VAlign_Center);
		}
		OutButton = B;
		return MenuUISizeBox(Tree, B, W, H);
	}

	void MenuInput(UEditableTextBox* Box, int32 FontSize)
	{
		StudyUI::Input(Box, FontSize);
		FEditableTextBoxStyle Style = Box->GetWidgetStyle();
		const FLinearColor Surface(.025f, .019f, .012f, .85f);
		const FLinearColor Outline(FColor(116, 97, 69));
		Style.BackgroundImageNormal = MenuBrush(Surface, Outline, 1.f);
		Style.BackgroundImageHovered = MenuBrush(Surface, MenuLine, 1.f);
		Style.BackgroundImageFocused = MenuBrush(Surface, MenuGold, 1.5f);
		Style.BackgroundImageReadOnly = MenuBrush(Surface, Outline, 1.f);
		Style.ForegroundColor = MenuPaper;
		Style.FocusedForegroundColor = MenuPaper;
		Style.TextStyle.ColorAndOpacity = FSlateColor(MenuPaper);
		Box->SetWidgetStyle(Style);
		Box->SetForegroundColor(MenuPaper);
	}

	void PlaceLeft(UCanvasPanel* Canvas, UWidget* W, float Top = 103.f)
	{
		if (UCanvasPanelSlot* Slot = Canvas->AddChildToCanvas(W))
		{
			Slot->SetAnchors(FAnchors(0.f, 0.f));
			Slot->SetPosition(FVector2D(MenuLeft, Top));
			Slot->SetAutoSize(true);
		}
	}

	void FillCanvas(UCanvasPanel* Canvas, UWidget* W)
	{
		if (UCanvasPanelSlot* Slot = Canvas->AddChildToCanvas(W))
		{
			Slot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
			Slot->SetOffsets(FMargin(0.f));
		}
	}

	void AlignScaleBox(UScaleBox* Scale, UWidget* Child)
	{
		if (UScaleBoxSlot* Slot = Cast<UScaleBoxSlot>(Scale->AddChild(Child)))
		{
			Slot->SetHorizontalAlignment(HAlign_Left);
			Slot->SetVerticalAlignment(VAlign_Center);
		}
	}

	void Gap(UWidgetTree* Tree, UVerticalBox* Page, float Height)
	{
		USpacer* Spacer = Tree->ConstructWidget<USpacer>();
		Spacer->SetSize(FVector2D(0.f, Height));
		MenuUIRow(Page, Spacer, 0.f);
	}

	void PageHeading(UWidgetTree* Tree, UVerticalBox* Page, const FString& Title)
	{
		MenuUIRow(Page, MenuText(Tree, TEXT("脏金   /   DIRTY GOLD"), 22, MenuDim, true), 0.f);
		Gap(Tree, Page, 12.f);
		MenuUIRow(Page, MenuText(Tree, Title, 48, MenuGold, true), 0.f);
		Gap(Tree, Page, 24.f);
	}

	UBorder* ReadingPanel(UWidgetTree* Tree, UWidget* Content, float Padding = 16.f)
	{
		UBorder* Border = Tree->ConstructWidget<UBorder>();
		Border->SetBrush(MenuBrush(FLinearColor(.013f,.010f,.007f,.70f), FLinearColor(.25f,.18f,.10f,.48f), .65f));
		Border->SetPadding(FMargin(Padding));
		Border->SetContent(Content);
		return Border;
	}

	// The stock CoreStyle scroll arrows/shadows can become bright strips when
	// painted over this warm reading panel. Use only a restrained gold thumb.
	void MenuScrollStyle(UScrollBox* Scroll)
	{
		const FSlateNoResource NoShadow;
		const FSlateBrush Track = MenuBrush(FLinearColor(.025f, .018f, .010f, .26f), FLinearColor::Transparent, 0.f);
		const FSlateBrush Thumb = MenuBrush(FLinearColor(FColor(175, 132, 69, 215)), FLinearColor::Transparent, 0.f);
		const FSlateBrush ThumbActive = MenuBrush(MenuGold, FLinearColor::Transparent, 0.f);
		FScrollBoxStyle BoxStyle = Scroll->GetWidgetStyle();
		BoxStyle.SetBarThickness(6.f);
		BoxStyle.SetTopShadowBrush(NoShadow);
		BoxStyle.SetBottomShadowBrush(NoShadow);
		BoxStyle.SetLeftShadowBrush(NoShadow);
		BoxStyle.SetRightShadowBrush(NoShadow);
		Scroll->SetWidgetStyle(BoxStyle);
		FScrollBarStyle BarStyle = Scroll->GetWidgetBarStyle();
		BarStyle.SetVerticalBackgroundImage(Track);
		BarStyle.SetHorizontalBackgroundImage(Track);
		BarStyle.SetVerticalTopSlotImage(NoShadow);
		BarStyle.SetVerticalBottomSlotImage(NoShadow);
		BarStyle.SetHorizontalTopSlotImage(NoShadow);
		BarStyle.SetHorizontalBottomSlotImage(NoShadow);
		BarStyle.SetNormalThumbImage(Thumb);
		BarStyle.SetHoveredThumbImage(ThumbActive);
		BarStyle.SetDraggedThumbImage(ThumbActive);
		Scroll->SetWidgetBarStyle(BarStyle);
		Scroll->SetScrollbarThickness(FVector2D(6.f, 6.f));
		Scroll->SetScrollbarPadding(FMargin(7.f, 3.f, 1.f, 3.f));
	}

	const TCHAR* PageName(EStudyMenuPage Page)
	{
		switch (Page)
		{
		case EStudyMenuPage::Main: return TEXT("主菜单");
		case EStudyMenuPage::ModeSelect: return TEXT("选择模式");
		case EStudyMenuPage::Help: return TEXT("游戏说明");
		case EStudyMenuPage::Multiplayer: return TEXT("多人游戏");
		case EStudyMenuPage::JoinGame: return TEXT("加入游戏");
		case EStudyMenuPage::Settings: return TEXT("设置");
		case EStudyMenuPage::ReturnConfirm: return TEXT("确认返回主菜单");
		default: return TEXT("关闭");
		}
	}
}

// ---------------- 搭控件树 ----------------

TSharedRef<SWidget> UStudyMenuWidget::RebuildWidget()
{
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		BuildLayout();
	}
	return Super::RebuildWidget();
}

void UStudyMenuWidget::BuildLayout()
{
	RootBorder = WidgetTree->ConstructWidget<UBorder>();
	RootBorder->SetBrushColor(FLinearColor(FColor(23, 19, 15)));
	RootBorder->SetPadding(FMargin(0.f));
	WidgetTree->RootWidget = RootBorder;
	UCanvasPanel* Frame = WidgetTree->ConstructWidget<UCanvasPanel>();
	RootBorder->SetContent(Frame);
	Frame->SetClipping(EWidgetClipping::ClipToBounds);

	// The texture is a real camp render; only the left reading area is
	// softly defocused/shaded in the asset. Do not draw it over live gameplay.
	MenuBackgroundFrame = WidgetTree->ConstructWidget<UScaleBox>();
	MenuBackgroundFrame->SetStretch(EStretch::ScaleToFill);
	MenuBackgroundFrame->SetVisibility(ESlateVisibility::HitTestInvisible);
	MenuBackgroundFrame->SetClipping(EWidgetClipping::ClipToBounds);
	UImage* Backdrop = WidgetTree->ConstructWidget<UImage>();
	if (UTexture2D* CampImage = LoadObject<UTexture2D>(nullptr,
		TEXT("/Game/UI/Menu/T_MenuCampBackground.T_MenuCampBackground")))
	{
		Backdrop->SetBrushFromTexture(CampImage, true);
	}
	else
	{
		Backdrop->SetColorAndOpacity(FLinearColor::Transparent); // Remain readable if the asset is missing.
		Backdrop->SetDesiredSizeOverride(FVector2D(MenuWidth, MenuHeight));
	}
	AlignScaleBox(MenuBackgroundFrame, Backdrop);
	FillCanvas(Frame, MenuBackgroundFrame);

	UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>();
	UScaleBox* ContentScale = WidgetTree->ConstructWidget<UScaleBox>();
	ContentScale->SetStretch(EStretch::ScaleToFit);
	// The live canvas scales down for short/narrow windows instead of cropping
	// the last actionable row. Left align under the artwork's darkened strip.
	AlignScaleBox(ContentScale, MenuUISizeBox(WidgetTree, Canvas, MenuWidth, MenuHeight));
	FillCanvas(Frame, ContentScale);

	// Main: the four primary entries are immediately accessible.
	MainPage = WidgetTree->ConstructWidget<UVerticalBox>();
	PlaceLeft(Canvas, MainPage, 100.f);
	MenuUIRow(MainPage, MenuText(WidgetTree, TEXT("脏金"), 136, MenuGold, true), 0.f);
	MenuUIRow(MainPage, MenuText(WidgetTree, TEXT("D I R T Y    G O L D"), 20, MenuDim, true), 0.f);
	Gap(WidgetTree, MainPage, 42.f);
	{
		UButton* Btn = nullptr;
		MenuUIRow(MainPage, MakeButton(WidgetTree, TEXT("单人游戏"), NavWidth, 65.f, Btn, 34), 2.f);
		InitialButtons.Add(EStudyMenuPage::Main, Btn);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnSinglePlayerClicked);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MainPage, MakeButton(WidgetTree, TEXT("多人游戏"), NavWidth, 65.f, Btn, 34), 2.f);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnMultiplayerClicked);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MainPage, MakeButton(WidgetTree, TEXT("设置"), NavWidth, 65.f, Btn, 34), 2.f);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnSettingsClicked);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MainPage, MakeButton(WidgetTree, TEXT("退出游戏"), NavWidth, 65.f, Btn, 34), 2.f);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnQuitClicked);
	}
	Gap(WidgetTree, MainPage, 26.f);
	MenuUIRow(MainPage, MenuText(WidgetTree, TEXT("矿工身份   /   玩家名称"), 16, MenuDim), 1.f);
	{
		UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>();
		PlayerNameBox = WidgetTree->ConstructWidget<UEditableTextBox>();
		MenuInput(PlayerNameBox, 19);
		PlayerNameBox->SetHintText(FText::FromString(TEXT("用户名（24字内）")));
		PlayerNameBox->OnTextCommitted.AddDynamic(this, &UStudyMenuWidget::OnNameCommitted);
		if (UHorizontalBoxSlot* NameSlot = Row->AddChildToHorizontalBox(MenuUISizeBox(WidgetTree, PlayerNameBox, 262.f, 44.f)))
		{
			NameSlot->SetPadding(FMargin(0.f, 0.f, 8.f, 0.f));
		}
		UButton* ColorButton = nullptr;
		Row->AddChildToHorizontalBox(MakeButton(WidgetTree, TEXT("名字颜色"), 164.f, 44.f, ColorButton, 19));
		ColorButton->SetToolTipText(FText::FromString(TEXT("切换名字、矿帽、臂带和背包条带的颜色")));
		PlayerNameColorText = Cast<UTextBlock>(ColorButton->GetChildAt(0));
		ColorButton->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnNameColorClicked);
		MenuUIRow(MainPage, Row, 3.f);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MainPage, MakeButton(WidgetTree, TEXT("游戏说明  ›"), 244.f, 40.f, Btn, 20), 4.f);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnHelpClicked);
	}

	// Keep the earlier mode-select page valid for existing callers. It uses
	// exactly the same scene and typography, although Main now has direct entries.
	ModePage = WidgetTree->ConstructWidget<UVerticalBox>();
	PlaceLeft(Canvas, ModePage);
	PageHeading(WidgetTree, ModePage, TEXT("开始游戏"));
	{
		UButton* Btn = nullptr;
		MenuUIRow(ModePage, MakeButton(WidgetTree, TEXT("单人游戏"), NavWidth, 64.f, Btn, 31));
		InitialButtons.Add(EStudyMenuPage::ModeSelect, Btn);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnSinglePlayerClicked);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(ModePage, MakeButton(WidgetTree, TEXT("多人游戏"), NavWidth, 64.f, Btn, 31));
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnMultiplayerClicked);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(ModePage, MakeButton(WidgetTree, TEXT("‹  返回"), 240.f, 54.f, Btn, 23), 16.f);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnBackClicked);
	}

	// Help: full original copy, scrollable, with the same left-anchored heading.
	HelpPage = WidgetTree->ConstructWidget<UVerticalBox>();
	PlaceLeft(Canvas, HelpPage, 70.f);
	PageHeading(WidgetTree, HelpPage, TEXT("游戏说明"));
	{
		UScrollBox* Scroll = WidgetTree->ConstructWidget<UScrollBox>();
		MenuScrollStyle(Scroll);
		Scroll->SetScrollBarVisibility(ESlateVisibility::Visible);
		UTextBlock* Body = MenuText(WidgetTree,
			TEXT("《脏金》是一场为期 12 天的资产竞赛。\n\n")
			TEXT("【目标与模式】\n")
			TEXT("每人开局 4,000 币。买开采权下矿、挖金、变现与交易，第 12 天结束后以净资产排行分胜负。单人与你的三个模拟对手竞争；多人支持 1–4 名玩家，经济与界面规则相同。\n\n")
			TEXT("【挖矿】\n")
			TEXT("· 找矿长选择砂岩、石灰岩、页岩或花岗岩矿洞，开采权依次为 4,000、8,000、12,000、20,000 币，每天最多 3 次，每次可开采 180 秒。\n")
			TEXT("· 找铁匠升级镐子，费用依次为 8,000、15,000、50,000 币。越级挖岩石会更困难，矿长会在进入前提醒。\n")
			TEXT("· 按住鼠标左键挖矿，E 拾取；背包承重 50 kg，越重移动越慢。矿洞入口红框可卸货，回营自动收取暂存及随身的黄金。时间耗尽或 20:00 自动回营，晚归扣 2,000 币。\n\n")
			TEXT("【营地里的人】\n")
			TEXT("· 黄金黑商：整批、部分卖金或掺黄铜卖；假货可能被识破、罚款并掉好感。每天出售 8 件工艺品，先到先得。\n")
			TEXT("· 正规买家：双数日出现，以 1,000 币/g 收购；共享 2,000 g 初始配额，双数日低于 300 g 补到 300 g。掺黄铜可能被抽检。\n")
			TEXT("· 听泉鉴宝：花 500 币鉴定一件工艺品真实含金量。按 B 看个人工艺品背包，再选择出售渠道。\n")
			TEXT("· 放贷处：借还款，日息 10%，额度 100,000 币。\n")
			TEXT("· 银行：借还款，日息 4%，额度 20,000 币。多人可免费即时转账。\n")
			TEXT("· 轮盘赌台：完全自愿，输入不超过现金的正整数下注额。0 号绿、18 红、18 黑；命中红/黑返还 2 倍，绿返还 36 倍（均含本金）。不下注也能准备休息。\n")
			TEXT("· 床：单人睡觉，多人到床边准备开局，房主可独自开始。开局后全员上床进入下一天，等待时按 E 起床。\n· 20:00 后买卖金/工艺品、开采权和借还款收摊；仍可鉴宝、升级镐子、自愿轮盘及多人转账。\n\n")
			TEXT("【资产排行】\n")
			TEXT("按 Tab 查看名次与净资产：现金 + 库存/暂存/随身黄金（按本人当前黑市实际到手价折算）+ 工艺品账面价值 − 欠款。本人金额精确，其他人金额为约数，同资产并列。可边移动边查看；打开对话或操作面板时自动关闭，Esc 或再次 Tab 可关闭排行。\n\n")
			TEXT("【多人联机】\n")
			TEXT("同一局域网内用房间码加入房间（最多四人）。玩家共享营地、矿洞挖掘进度、货架与市场，资产单独计算。房主仍在线时，原玩家掉线可重新加入同一房间恢复原席位并补发未读日报。\n")
			TEXT("· 默认按住 V 说话、松开静音；设置可切换自由麦。距离越远声音越小，约 24 米外听不见；不同区域不通话。\n")
			TEXT("· 第 12 天结束后锁定对局并生成最终资产账本；多人必须到 20:00 且在线玩家都已准备，提前准备齐后会明确显示等待收工的倒计时。冠军/并列、所有参赛者金额和各项明细完全公开；点选名字查看明细，可返回主菜单。单人按 R 或点击再来一局；房主返回会结束房间。\n\n")
			TEXT("【操作】\n")
			TEXT("WASD 移动 · 左 Ctrl 按住下蹲/松开起身 · 空格跳跃 · 鼠标左键挖矿 · E 交互/拾取 · B 工艺品背包 · Tab 资产排行 · V 按住说话（多人） · T 头灯 · Esc 设置菜单。\n")
			TEXT("对话中：数字键选择选项 · 方向键/滚轮翻页并滚正文 · 回车确认 · Esc 或 E 关闭对话。"),
			19, MenuPaper);
		Body->SetAutoWrapText(true);
		Body->SetWrapTextAt(492.f);
		Scroll->AddChild(Body);
		UBorder* Panel = ReadingPanel(WidgetTree, MenuUISizeBox(WidgetTree, Scroll, 526.f, 488.f));
		MenuUIRow(HelpPage, Panel, 10.f);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(HelpPage, MakeButton(WidgetTree, TEXT("‹  返回"), 220.f, 52.f, Btn, 23), 5.f);
		InitialButtons.Add(EStudyMenuPage::Help, Btn);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnBackClicked);
	}

	// Multiplayer/room creation retain the original controls and callbacks.
	MultiplayerPage = WidgetTree->ConstructWidget<UVerticalBox>();
	PlaceLeft(Canvas, MultiplayerPage);
	PageHeading(WidgetTree, MultiplayerPage, TEXT("多人游戏"));
	{
		UButton* Btn = nullptr;
		MenuUIRow(MultiplayerPage, MakeButton(WidgetTree, TEXT("创建房间"), NavWidth, 65.f, Btn, 32));
		InitialButtons.Add(EStudyMenuPage::Multiplayer, Btn);
		HostButton = Btn;
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnHostClicked);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MultiplayerPage, MakeButton(WidgetTree, TEXT("加入游戏"), NavWidth, 65.f, Btn, 32));
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnJoinPageClicked);
	}
	HostStatusText = MenuText(WidgetTree, TEXT(""), 19, MenuDim);
	HostStatusText->SetAutoWrapText(true);
	HostStatusText->SetWrapTextAt(440.f);
	HostStatusText->SetVisibility(ESlateVisibility::Collapsed);
	MenuUIRow(MultiplayerPage, MenuUIWidthBox(WidgetTree, HostStatusText, 440.f), 7.f);
	{
		UButton* Btn = nullptr;
		MenuUIRow(MultiplayerPage, MakeButton(WidgetTree, TEXT("‹  返回"), 240.f, 54.f, Btn, 23), 16.f);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnBackClicked);
	}

	JoinPage = WidgetTree->ConstructWidget<UVerticalBox>();
	PlaceLeft(Canvas, JoinPage);
	PageHeading(WidgetTree, JoinPage, TEXT("加入游戏"));
	MenuUIRow(JoinPage, MenuText(WidgetTree, TEXT("输入房主分享的房间码"), 24, MenuPaper), 7.f);
	JoinCodeBox = WidgetTree->ConstructWidget<UEditableTextBox>();
	MenuInput(JoinCodeBox, 32);
	JoinCodeBox->SetHintText(FText::FromString(TEXT("房间码（8 或 11 位）")));
	JoinCodeBox->OnTextChanged.AddDynamic(this, &UStudyMenuWidget::OnJoinCodeChanged);
	JoinCodeBox->OnTextCommitted.AddDynamic(this, &UStudyMenuWidget::OnJoinCodeCommitted);
	MenuUIRow(JoinPage, MenuUISizeBox(WidgetTree, JoinCodeBox, 434.f,  60.f), 7.f);
	{
		UButton* Btn = nullptr;
		MenuUIRow(JoinPage, MakeButton(WidgetTree, TEXT("加入游戏"), NavWidth, 62.f, Btn, 30), 8.f);
		JoinButton = Btn;
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnJoinClicked);
	}
	JoinStatusText = MenuText(WidgetTree, TEXT(""), 19, MenuDim);
	JoinStatusText->SetAutoWrapText(true);
	JoinStatusText->SetWrapTextAt(434.f);
	JoinStatusText->SetVisibility(ESlateVisibility::Collapsed);
	MenuUIRow(JoinPage, MenuUIWidthBox(WidgetTree, JoinStatusText, 434.f), 4.f);
	UTextBlock* JoinHint = MenuText(WidgetTree, TEXT("同一局域网内直接加入，大小写和短横线均可忽略。"), 18, MenuDim);
	JoinHint->SetAutoWrapText(true);
	JoinHint->SetWrapTextAt(434.f);
	MenuUIRow(JoinPage, MenuUIWidthBox(WidgetTree, JoinHint, 434.f), 8.f);
	{
		UButton* Btn = nullptr;
		MenuUIRow(JoinPage, MakeButton(WidgetTree, TEXT("‹  返回"), 240.f, 54.f, Btn, 23), 16.f);
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnBackClicked);
	}

	// Settings content is one compact scroll panel shared by menu and pause.
	// Only the background and bottom exits depend on whether a match is active.
	PausePage = WidgetTree->ConstructWidget<UVerticalBox>();
	PlaceLeft(Canvas, PausePage, 70.f);
	PageHeading(WidgetTree, PausePage, TEXT("设置"));
	PauseHint = MenuText(WidgetTree, TEXT("单人暂停；联机时钟与游玩继续，仅锁定本机操作"), 18, MenuDim);
	PauseHint->SetWrapTextAt(500.f);
	MenuUIRow(PausePage, MenuUIWidthBox(WidgetTree, PauseHint, 500.f), 4.f);

	UVerticalBox* Controls = WidgetTree->ConstructWidget<UVerticalBox>();
	auto SliderRow = [this, Controls](const FString& Label, USlider*& Control, UTextBlock*& ValueText)
	{
		UVerticalBox* Section = WidgetTree->ConstructWidget<UVerticalBox>();
		UHorizontalBox* Heading = WidgetTree->ConstructWidget<UHorizontalBox>();
		UTextBlock* Name = MenuText(WidgetTree, Label, 23, MenuPaper, true);
		if (UHorizontalBoxSlot* S = Heading->AddChildToHorizontalBox(Name))
		{
			S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			S->SetVerticalAlignment(VAlign_Center);
		}
		ValueText = MenuText(WidgetTree, TEXT("100%"), 22, MenuGold, true);
		if (UHorizontalBoxSlot* S = Heading->AddChildToHorizontalBox(ValueText)) { S->SetVerticalAlignment(VAlign_Center); }
		MenuUIRow(Section, MenuUIWidthBox(WidgetTree, Heading, 458.f), 2.f);
		Control = WidgetTree->ConstructWidget<USlider>();
		Control->SetSliderBarColor(FLinearColor(FColor(138, 117, 86)));
		Control->SetSliderHandleColor(MenuGold);
		MenuUIRow(Section, MenuUISizeBox(WidgetTree, Control, 458.f, 34.f), 3.f);
		MenuUIRow(Controls, Section, 8.f);
	};
	{
		USlider* Slider = nullptr; UTextBlock* Value = nullptr;
		SliderRow(TEXT("主音量"), Slider, Value);
		VolumeSlider = Slider; VolumeValueText = Value;
		VolumeSlider->SetMinValue(0.f);
		VolumeSlider->SetMaxValue(1.f);
		VolumeSlider->SetStepSize(0.01f);
		VolumeSlider->SetValue(0.7f);
		VolumeSlider->OnValueChanged.AddDynamic(this, &UStudyMenuWidget::OnVolumeChanged);
	}
	{
		USlider* Slider = nullptr; UTextBlock* Value = nullptr;
		SliderRow(TEXT("头灯亮度"), Slider, Value);
		HeadLightSlider = Slider; HeadLightValueText = Value;
		HeadLightSlider->SetMinValue(0.f);
		HeadLightSlider->SetMaxValue(UstudyGameInstance::MaxHeadLightScale);
		HeadLightSlider->SetStepSize(0.05f);
		HeadLightSlider->SetValue(1.f);
		HeadLightSlider->OnValueChanged.AddDynamic(this, &UStudyMenuWidget::OnHeadLightChanged);
	}
	{
		USlider* Slider = nullptr; UTextBlock* Value = nullptr;
		SliderRow(TEXT("鼠标灵敏度"), Slider, Value);
		MouseLookSensitivitySlider = Slider; MouseLookSensitivityValueText = Value;
		MouseLookSensitivitySlider->SetMinValue(UstudyGameInstance::MinMouseLookSensitivity);
		MouseLookSensitivitySlider->SetMaxValue(UstudyGameInstance::MaxMouseLookSensitivity);
		MouseLookSensitivitySlider->SetStepSize(0.01f);
		MouseLookSensitivitySlider->MouseUsesStep = true;
		MouseLookSensitivitySlider->SetValue(1.f);
		MouseLookSensitivitySlider->OnValueChanged.AddDynamic(this, &UStudyMenuWidget::OnMouseLookSensitivityChanged);
		MouseLookSensitivitySlider->OnMouseCaptureEnd.AddDynamic(this, &UStudyMenuWidget::OnMouseLookSensitivityCommitted);
		MouseLookSensitivitySlider->OnControllerCaptureEnd.AddDynamic(this, &UStudyMenuWidget::OnMouseLookSensitivityCommitted);
	}
	{
		MenuUIRow(Controls, MenuText(WidgetTree, TEXT("语音模式"), 23, MenuPaper, true), 5.f);
		UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>();
		UButton* PushToTalk = nullptr;
		UButton* OpenMic = nullptr;
		Row->AddChildToHorizontalBox(MakeButton(WidgetTree, TEXT("按键说话"), 176.f, 44.f, PushToTalk, 21));
		Row->AddChildToHorizontalBox(MakeButton(WidgetTree, TEXT("自由麦"), 144.f, 44.f, OpenMic, 21));
		PushToTalk->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnVoicePushToTalkClicked);
		OpenMic->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnVoiceOpenMicClicked);
		MenuUIRow(Controls, Row, 3.f);
		VoiceModeValueText = MenuText(WidgetTree, TEXT("按住 V 发言"), 20, MenuGold);
		MenuUIRow(Controls, VoiceModeValueText, 3.f);
		UTextBlock* VoiceHint = MenuText(WidgetTree, TEXT("局内近距离语音：4 米内正常，24 米外静音；菜单或失焦自动关麦。"), 17, MenuDim);
		VoiceHint->SetAutoWrapText(true);
		VoiceHint->SetWrapTextAt(458.f);
		MenuUIRow(Controls, MenuUIWidthBox(WidgetTree, VoiceHint, 458.f), 4.f);
	}
	UScrollBox* SettingsScroll = WidgetTree->ConstructWidget<UScrollBox>();
	MenuScrollStyle(SettingsScroll);
	SettingsScroll->SetScrollBarVisibility(ESlateVisibility::Visible);
	SettingsScroll->AddChild(Controls);
	MenuUIRow(PausePage, ReadingPanel(WidgetTree, MenuUISizeBox(WidgetTree, SettingsScroll, 486.f, 425.f)), 6.f);
	{
		UButton* Btn = nullptr;
		MenuUIRow(PausePage, MakeButton(WidgetTree, TEXT("继续游戏"), 300.f, 55.f, Btn, 25), 4.f);
		InitialButtons.Add(EStudyMenuPage::Settings, Btn);
		SettingsBackText = Cast<UTextBlock>(Btn->GetChildAt(0));
		Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnResumeClicked);
		UButton* LeaveButton = nullptr;
		ReturnMainButtonBox = MakeButton(WidgetTree, TEXT("返回主菜单"), 300.f, 55.f, LeaveButton, 25);
		MenuUIRow(PausePage, ReturnMainButtonBox, 4.f);
		LeaveButton->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnRequestReturnMainClicked);
	}

	ReturnConfirmPage = WidgetTree->ConstructWidget<UVerticalBox>();
	PlaceLeft(Canvas, ReturnConfirmPage);
	PageHeading(WidgetTree, ReturnConfirmPage, TEXT("返回主菜单？"));
	ReturnConfirmBody = MenuText(WidgetTree, TEXT(""), 23, MenuPaper);
	ReturnConfirmBody->SetAutoWrapText(true);
	ReturnConfirmBody->SetWrapTextAt(442.f);
	MenuUIRow(ReturnConfirmPage, ReadingPanel(WidgetTree, MenuUIWidthBox(WidgetTree, ReturnConfirmBody, 450.f)), 8.f);
	{
		UButton* CancelButton = nullptr;
		MenuUIRow(ReturnConfirmPage, MakeButton(WidgetTree, TEXT("取消，继续游戏"), NavWidth, 59.f, CancelButton, 25), 8.f);
		InitialButtons.Add(EStudyMenuPage::ReturnConfirm, CancelButton);
		CancelButton->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnBackClicked);
		UButton* LeaveButton = nullptr;
		MenuUIRow(ReturnConfirmPage, MakeButton(WidgetTree, TEXT("确认返回主菜单"), NavWidth, 59.f, LeaveButton, 25, EStudyButtonStyle::Danger), 8.f);
		ConfirmReturnButton = LeaveButton;
		LeaveButton->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnConfirmReturnMainClicked);
	}

	MenuButtons.Reset();
	WidgetTree->ForEachWidget([this](UWidget* Widget)
	{
		if (UButton* Button = Cast<UButton>(Widget)) { MenuButtons.Add(Button); }
	});
	ApplyPagePresentation(EStudyMenuPage::None, true);
}

// ---------------- 生命周期 ----------------

void UStudyMenuWidget::NativeConstruct()
{
	Super::NativeConstruct();
	SetIsFocusable(true);
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		if (VolumeSlider) { VolumeSlider->SetValue(GI->MasterVolume); }
		if (HeadLightSlider) { HeadLightSlider->SetValue(GI->HeadLightScale); }
		if (MouseLookSensitivitySlider) { MouseLookSensitivitySlider->SetValue(GI->GetMouseLookSensitivity()); }
	}
	UpdateLabels();
	RefreshIdentityControls();
	if (!bMenuOpen)
	{
		SetVisibility(ESlateVisibility::Collapsed);
	}
}

FReply UStudyMenuWidget::NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	if (InKeyEvent.GetKey() == EKeys::Escape && bMenuOpen)
	{
		if (CurrentPage == EStudyMenuPage::Main)
		{
			return FReply::Handled();
		}
		if (CurrentPage == EStudyMenuPage::Settings && !bSettingsFromMain)
		{
			CloseMenu();
		}
		else if (CurrentPage == EStudyMenuPage::Settings)
		{
			GoBack();
		}
		else
		{
			GoBack();
		}
		return FReply::Handled();
	}
	return Super::NativeOnKeyDown(InGeometry, InKeyEvent);
}

// ---------------- 页面切换 ----------------

void UStudyMenuWidget::ShowMainMenu()
{
	static bool bJoinFailSmokeAttempted = false;
	bSettingsFromMain = false;
	ShowPage(EStudyMenuPage::Main);

	// 开发冒烟：-M2MenuSingleSmoke 自动点击“开始游戏 -> 单人游戏”，确认旧单机 AI 流程仍能启动。
	if (FParse::Param(FCommandLine::Get(), TEXT("M2MenuSingleSmoke")))
	{
		UE_LOG(LogTemp, Log, TEXT("[MenuSmoke] 自动走：主菜单 -> 开始游戏 -> 单人游戏"));
		ShowPage(EStudyMenuPage::ModeSelect);
		OnSinglePlayerClicked();
		return;
	}

	// 开发冒烟：-M2MenuHostSmoke 时自动走 开始游戏 -> 多人游戏 -> 创建房间，
	// 验证菜单回调与 ServerTravel 到 Camp + studyMultiplayerGameMode 的链路。
	if (FParse::Param(FCommandLine::Get(), TEXT("M2MenuHostSmoke")))
	{
		UE_LOG(LogTemp, Log, TEXT("[MenuSmoke] 自动走：主菜单 -> 开始游戏 -> 多人游戏 -> 创建房间"));
		ShowPage(EStudyMenuPage::ModeSelect);
		ShowPage(EStudyMenuPage::Multiplayer);
		StartHost();
		return;
	}

	// 项目内端到端冒烟：经过真实的加入代码页面和加入回调。
	const bool bInvalidSmoke = FParse::Param(FCommandLine::Get(), TEXT("M2MenuJoinInvalidSmoke"));
	const bool bNotFoundSmoke = FParse::Param(FCommandLine::Get(), TEXT("M2MenuJoinFailSmoke"));
	const bool bJoinSmoke = FParse::Param(FCommandLine::Get(), TEXT("M2MenuJoinSmoke"));
	if ((bInvalidSmoke || bNotFoundSmoke || bJoinSmoke) && !bJoinFailSmokeAttempted)
	{
		bJoinFailSmokeAttempted = true;
		FString SmokeCode;
		if (!FParse::Value(FCommandLine::Get(), TEXT("M2JoinCode="), SmokeCode))
		{
			SmokeCode = bInvalidSmoke ? TEXT("AB12") : (bNotFoundSmoke ? TEXT("ZZZZZZ") : TEXT("M2TEST"));
		}
		if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
		{
			GI->M2JoinCode = SmokeCode;
		}
		ShowPage(EStudyMenuPage::JoinGame);
		UE_LOG(LogTemp, Log, TEXT("[MenuSmoke] JoinCode=%s"), *SmokeCode);
		JoinCodeBox->SetText(FText::FromString(SmokeCode));
		OnJoinClicked();
	}
}

void UStudyMenuWidget::ShowJoinFailedPage()
{
	const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	ShowPage(GI && !GI->M2JoinCode.IsEmpty() ? EStudyMenuPage::JoinGame : EStudyMenuPage::Multiplayer);
}

void UStudyMenuWidget::ShowPauseMenu()
{
	bSettingsFromMain = false;
	ShowPage(EStudyMenuPage::Settings);
}

void UStudyMenuWidget::TogglePauseMenu()
{
	if (bReturningToMainMenu) { return; }
	if (bMenuOpen)
	{
		if (CurrentPage == EStudyMenuPage::Settings && !bSettingsFromMain)
		{
			CloseMenu();
		}
		else if (CurrentPage != EStudyMenuPage::Main)
		{
			GoBack();
		}
		return;
	}
	ShowPauseMenu();
}

void UStudyMenuWidget::ApplyPagePresentation(EStudyMenuPage Page, bool bFromMain)
{
	if (MainPage) { MainPage->SetVisibility(Page == EStudyMenuPage::Main ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (ModePage) { ModePage->SetVisibility(Page == EStudyMenuPage::ModeSelect ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (HelpPage) { HelpPage->SetVisibility(Page == EStudyMenuPage::Help ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (MultiplayerPage) { MultiplayerPage->SetVisibility(Page == EStudyMenuPage::Multiplayer ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (JoinPage) { JoinPage->SetVisibility(Page == EStudyMenuPage::JoinGame ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (PausePage) { PausePage->SetVisibility(Page == EStudyMenuPage::Settings ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (ReturnConfirmPage) { ReturnConfirmPage->SetVisibility(Page == EStudyMenuPage::ReturnConfirm ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (ReturnMainButtonBox)
	{
		ReturnMainButtonBox->SetVisibility(Page == EStudyMenuPage::Settings && !bFromMain
			? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}
	if (PauseHint)
	{
		PauseHint->SetText(FText::FromString(bFromMain
			? TEXT("音量、头灯、鼠标与语音")
			: TEXT("单人暂停；联机继续，仅锁定本机操作")));
	}
	if (SettingsBackText) { SettingsBackText->SetText(FText::FromString(bFromMain ? TEXT("‹  返回") : TEXT("继续游戏"))); }

	const bool bPauseStyle = ((Page == EStudyMenuPage::Settings || Page == EStudyMenuPage::ReturnConfirm) && !bFromMain);
	if (MenuBackgroundFrame)
	{
		MenuBackgroundFrame->SetVisibility(bPauseStyle ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	}
	if (RootBorder)
	{
		// No menu camp in a live match. Keep its current scene visible through
		// the same warm-dark overlay and compact reading panel.
		RootBorder->SetBrushColor(StudyUI::WithOpacity(FLinearColor(FColor(23, 19, 15)), bPauseStyle ? .68f : 1.f));
	}
	if (const TWeakObjectPtr<UButton>* Default = InitialButtons.Find(Page))
	{
		HighlightMenuButton(Default->Get());
	}
	else { HighlightMenuButton(nullptr); }
}

void UStudyMenuWidget::HighlightMenuButton(UButton* Button)
{
	if (HighlightedButton.Get() == Button) { return; }
	if (UButton* Previous = HighlightedButton.Get())
	{
		FButtonStyle Style = Previous->GetStyle();
		Style.SetNormal(MenuIdleBrush());
		Previous->SetStyle(Style);
	}
	HighlightedButton = Button;
	if (Button)
	{
		FButtonStyle Style = Button->GetStyle();
		Style.SetNormal(Style.Hovered);
		Button->SetStyle(Style);
	}
}

void UStudyMenuWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (!bMenuOpen) { return; }
	UButton* Focused = nullptr;
	for (const TWeakObjectPtr<UButton>& Candidate : MenuButtons)
	{
		UButton* Button = Candidate.Get();
		if (!Button || !Button->GetIsEnabled()) { continue; }
		if (Button->IsHovered())
		{
			HighlightMenuButton(Button);
			return;
		}
		if (Button->HasKeyboardFocus()) { Focused = Button; }
	}
	HighlightMenuButton(Focused);
}

#if WITH_EDITOR
void UStudyMenuWidget::PrepareEditorPreview(EStudyMenuPage Page, bool bFromMain)
{
	// Design-time render only; never touch a real owning PC or the game instance.
	if (GetOwningPlayer()) { return; }
	bSettingsFromMain = bFromMain;
	bMenuOpen = true;
	CurrentPage = Page;
	TakeWidget();
	if (ReturnConfirmBody && Page == EStudyMenuPage::ReturnConfirm)
	{
		ReturnConfirmBody->SetText(FText::FromString(TEXT("当前单人对局将结束。进度不会保存，下一次游戏将重新开始。")));
	}
	ApplyPagePresentation(Page, bFromMain);
	UpdateLabels();
	SetVisibility(ESlateVisibility::Visible);
}
#endif

void UStudyMenuWidget::ShowPage(EStudyMenuPage Page)
{
	if (CurrentPage == EStudyMenuPage::Settings && Page != EStudyMenuPage::Settings)
	{
		if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>()) { GI->SaveLocalSettings(); }
	}
	bMenuOpen = true;
	if (UStudyRoomVoiceSubsystem* Voice = GetWorld() ? GetWorld()->GetSubsystem<UStudyRoomVoiceSubsystem>() : nullptr)
	{
		Voice->ForceMute();
	}
	CurrentPage = Page;
	SetVisibility(ESlateVisibility::Visible);

	ApplyPagePresentation(Page, bSettingsFromMain);

	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		if (Page == EStudyMenuPage::Settings)
		{
			if (VolumeSlider) { VolumeSlider->SetValue(GI->MasterVolume); }
			if (HeadLightSlider) { HeadLightSlider->SetValue(GI->HeadLightScale); }
			if (MouseLookSensitivitySlider) { MouseLookSensitivitySlider->SetValue(GI->GetMouseLookSensitivity()); }
		}
		if (Page == EStudyMenuPage::Multiplayer)
		{
			SetHostStatus(GI->M2JoinCode.IsEmpty() ? GI->LastJoinError : FString(), bHostCreating);
		}
		if (Page == EStudyMenuPage::JoinGame && JoinCodeBox)
		{
			JoinCodeBox->SetText(FText::FromString(GI->M2JoinCode));
			SetJoinStatus(GI->LastJoinError);
		}
	}

	SetInputLocked(true);
	UpdateLabels();
	// A settings page is local UI, not a shared match pause. A listen host
	// otherwise freezes every player, the clock and pending transactions.
	if (GetWorld() && GetWorld()->GetNetMode() == NM_Standalone)
	{
		UGameplayStatics::SetGamePaused(this, true);
	}
	if (Page == EStudyMenuPage::JoinGame && JoinCodeBox) { JoinCodeBox->SetKeyboardFocus(); }
	else if (const TWeakObjectPtr<UButton>* Default = InitialButtons.Find(Page))
	{
		if (UButton* Button = Default->Get(); Button && Button->GetIsEnabled()) { Button->SetKeyboardFocus(); }
		else { SetKeyboardFocus(); }
	}
	else { SetKeyboardFocus(); }
	UE_LOG(LogTemp, Log, TEXT("[Menu] 页面 -> %s | 设置来自主菜单=%d"), PageName(Page), bSettingsFromMain ? 1 : 0);
}

void UStudyMenuWidget::GoBack()
{
	if (bHostCreating || bReturningToMainMenu) { return; }
	switch (CurrentPage)
	{
	case EStudyMenuPage::ModeSelect:
	case EStudyMenuPage::Help:
		ShowPage(EStudyMenuPage::Main);
		break;
	case EStudyMenuPage::Multiplayer:
		ShowPage(bMultiplayerFromModeSelect ? EStudyMenuPage::ModeSelect : EStudyMenuPage::Main);
		break;
	case EStudyMenuPage::JoinGame:
		if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
		{
			GI->LastJoinError.Reset();
		}
		ShowPage(EStudyMenuPage::Multiplayer);
		break;
	case EStudyMenuPage::ReturnConfirm:
		ShowPage(EStudyMenuPage::Settings);
		break;
	case EStudyMenuPage::Settings:
		if (bSettingsFromMain)
		{
			ShowPage(EStudyMenuPage::Main);
		}
		else
		{
			CloseMenu();
		}
		break;
	default:
		break;
	}
}

void UStudyMenuWidget::CloseMenu()
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>()) { GI->SaveLocalSettings(); }
	bMenuOpen = false;
	CurrentPage = EStudyMenuPage::None;
	bSettingsFromMain = false;
	SetVisibility(ESlateVisibility::Collapsed);
	SetInputLocked(false);
	ApplySettings();
	if (GetWorld() && GetWorld()->GetNetMode() == NM_Standalone)
	{
		UGameplayStatics::SetGamePaused(this, false);
	}
}

void UStudyMenuWidget::SetInputLocked(bool bLocked)
{
	APlayerController* PC = GetOwningPlayer();
	if (!PC)
	{
		return;
	}
	if (bLocked)
	{
		PC->SetShowMouseCursor(true);
		FInputModeGameAndUI Mode;
		Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		Mode.SetHideCursorDuringCapture(false);
		PC->SetInputMode(Mode);
		if (!bMenuInputLockApplied)
		{
			PC->SetIgnoreMoveInput(true);
			PC->SetIgnoreLookInput(true);
			bMenuInputLockApplied = true;
		}
	}
	else
	{
		PC->SetShowMouseCursor(false);
		PC->SetInputMode(FInputModeGameOnly());
		if (bMenuInputLockApplied)
		{
			PC->SetIgnoreMoveInput(false);
			PC->SetIgnoreLookInput(false);
			bMenuInputLockApplied = false;
		}
	}
}

// ---------------- 设置 ----------------

void UStudyMenuWidget::UpdateLabels()
{
	if (VoiceModeValueText)
	{
		VoiceModeValueText->SetText(FText::FromString(UStudyRoomVoiceSubsystem::IsOpenMicSelected()
			? TEXT("当前：自由麦") : TEXT("当前：按住 V")));
	}
	if (VolumeValueText && VolumeSlider)
	{
		VolumeValueText->SetText(FText::FromString(FString::Printf(TEXT("%.0f%%"), VolumeSlider->GetValue() * 100.f)));
	}
	if (HeadLightValueText && HeadLightSlider)
	{
		HeadLightValueText->SetText(FText::FromString(FString::Printf(TEXT("%.0f%%"), HeadLightSlider->GetValue() * 100.f)));
	}
	if (MouseLookSensitivityValueText && MouseLookSensitivitySlider)
	{
		MouseLookSensitivityValueText->SetText(FText::FromString(FString::Printf(TEXT("%.0f%%"), MouseLookSensitivitySlider->GetValue() * 100.f)));
	}
	if (SettingsBackText && CurrentPage == EStudyMenuPage::Settings)
	{
		SettingsBackText->SetText(FText::FromString(bSettingsFromMain ? TEXT("‹  返回") : TEXT("继续游戏")));
	}
}

void UStudyMenuWidget::OnVoicePushToTalkClicked()
{
	if (UStudyRoomVoiceSubsystem* Voice = GetWorld() ? GetWorld()->GetSubsystem<UStudyRoomVoiceSubsystem>() : nullptr)
	{
		Voice->ApplyOpenMicSelection(false);
	}
	UpdateLabels();
}

void UStudyMenuWidget::OnVoiceOpenMicClicked()
{
	if (UStudyRoomVoiceSubsystem* Voice = GetWorld() ? GetWorld()->GetSubsystem<UStudyRoomVoiceSubsystem>() : nullptr)
	{
		Voice->ApplyOpenMicSelection(true);
	}
	UpdateLabels();
}

void UStudyMenuWidget::ApplySettings()
{
	UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	if (!GI)
	{
		return;
	}
	if (GEngine && GEngine->GetAudioDeviceManager())
	{
		FAudioDeviceHandle Handle = FAudioDevice::GetMainAudioDevice();
		if (FAudioDevice* Device = Handle.GetAudioDevice())
		{
			Device->SetTransientPrimaryVolume(FMath::Clamp(GI->MasterVolume, 0.f, 1.f));
		}
	}
	if (AstudyCharacter* Char = Cast<AstudyCharacter>(GetOwningPlayerPawn()))
	{
		Char->SetHeadLightScale(GI->HeadLightScale);
	}
}

void UStudyMenuWidget::OnVolumeChanged(float Value)
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		GI->MasterVolume = FMath::Clamp(Value, 0.f, 1.f);
	}
	UpdateLabels();
	ApplySettings();
}

void UStudyMenuWidget::OnMouseLookSensitivityChanged(float Value)
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		// Do not alter input mappings or controller scale: the mouse action reads this directly.
		GI->SetMouseLookSensitivity(Value);
	}
	UpdateLabels();
}

void UStudyMenuWidget::OnMouseLookSensitivityCommitted()
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		GI->SaveLocalSettings();
	}
}

void UStudyMenuWidget::OnHeadLightChanged(float Value)
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		GI->SetHeadLightSetting(Value);
	}
	UpdateLabels();
	ApplySettings();
}

// ---------------- 按钮 ----------------

void UStudyMenuWidget::OnStartClicked()
{
	if (PlayerNameBox) { OnNameCommitted(PlayerNameBox->GetText(), ETextCommit::Default); }
	ShowPage(EStudyMenuPage::ModeSelect);
}

void UStudyMenuWidget::OnNameCommitted(const FText& Text, ETextCommit::Type)
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		GI->SavePlayerIdentity(Text.ToString(), GI->LocalNameColorIndex);
		RefreshIdentityControls();
	}
}

void UStudyMenuWidget::OnNameColorClicked()
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		const FString Name = PlayerNameBox ? PlayerNameBox->GetText().ToString() : GI->LocalPlayerName;
		GI->SavePlayerIdentity(Name, (GI->LocalNameColorIndex + 1) % StudyPlayerIdentity::ColorCount);
		RefreshIdentityControls();
	}
}

void UStudyMenuWidget::RefreshIdentityControls()
{
	const UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	if (!GI) { return; }
	if (PlayerNameBox) { PlayerNameBox->SetText(FText::FromString(GI->LocalPlayerName)); }
	if (PlayerNameColorText)
	{
		static const TCHAR* ColorNames[] = {TEXT("颜色：白"), TEXT("颜色：蓝"), TEXT("颜色：绿"), TEXT("颜色：金"), TEXT("颜色：紫")};
		const uint8 Index = StudyPlayerIdentity::SanitizeColor(GI->LocalNameColorIndex);
		PlayerNameColorText->SetText(FText::FromString(ColorNames[Index]));
		PlayerNameColorText->SetColorAndOpacity(FSlateColor(StudyPlayerIdentity::Color(Index)));
	}
}

void UStudyMenuWidget::OnSinglePlayerClicked()
{
	// The direct main-page entry still commits the identity, exactly as the
	// previous "start game" entry did before selecting a mode.
	if (CurrentPage == EStudyMenuPage::Main && PlayerNameBox) { OnNameCommitted(PlayerNameBox->GetText(), ETextCommit::Default); }
	// 单人游戏：保留原来的单机 GameMode、GameInstance 和三个 AI 对手。
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		GI->bMainMenuDone = true;
		GI->bMultiplayerMode = false;
		GI->M2RoomCode.Reset();
		if (UStudyLanRoomSubsystem* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>()) { Rooms->CloseHostedRoom(); }
		GI->bWaitingForHostJoin = false;
		GI->bRoomTravelPending = false;
		GI->bJoinFailedFallback = false;
		GI->LastJoinError.Reset();
	}
	UE_LOG(LogTemp, Log, TEXT("[Menu] 选择：单人游戏（三个 AI 对手）"));
	CloseMenu();
}

void UStudyMenuWidget::OnMultiplayerClicked()
{
	if (CurrentPage == EStudyMenuPage::Main && PlayerNameBox) { OnNameCommitted(PlayerNameBox->GetText(), ETextCommit::Default); }
	bMultiplayerFromModeSelect = CurrentPage == EStudyMenuPage::ModeSelect;
	ShowPage(EStudyMenuPage::Multiplayer);
}

void UStudyMenuWidget::OnHelpClicked()
{
	ShowPage(EStudyMenuPage::Help);
}

void UStudyMenuWidget::OnSettingsClicked()
{
	bSettingsFromMain = true;
	ShowPage(EStudyMenuPage::Settings);
}

void UStudyMenuWidget::OnBackClicked()
{
	GoBack();
}

void UStudyMenuWidget::OnHostClicked()
{
	StartHost();
}

void UStudyMenuWidget::OnJoinPageClicked()
{
	ShowPage(EStudyMenuPage::JoinGame);
}

void UStudyMenuWidget::OnJoinCodeChanged(const FText& Text)
{
	if (bUpdatingJoinCode || !JoinCodeBox) { return; }
	const FString Raw = Text.ToString();
	const FString Code = UStudyLanRoomSubsystem::NormalizeCode(Raw);
	if (Raw != Code)
	{
		TGuardValue<bool> Guard(bUpdatingJoinCode, true);
		JoinCodeBox->SetText(FText::FromString(Code));
	}
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>()) { GI->M2JoinCode = Code; }
	SetJoinStatus(FString());
}

void UStudyMenuWidget::OnJoinCodeCommitted(const FText& Text, ETextCommit::Type CommitMethod)
{
	if (CommitMethod == ETextCommit::OnEnter && CurrentPage == EStudyMenuPage::JoinGame)
	{
		StartJoin();
	}
}

void UStudyMenuWidget::OnJoinClicked()
{
	StartJoin();
}

void UStudyMenuWidget::SetHostStatus(const FString& Status, bool bPending)
{
	if (HostStatusText)
	{
		HostStatusText->SetText(FText::FromString(Status));
		HostStatusText->SetColorAndOpacity(FSlateColor(bPending ? StudyUI::Theme().Accent : StudyUI::Theme().Danger));
		HostStatusText->SetVisibility(Status.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	}
	if (HostButton) { HostButton->SetIsEnabled(!bPending); }
}

void UStudyMenuWidget::SetJoinStatus(const FString& Status, bool bPending)
{
	if (JoinStatusText)
	{
		JoinStatusText->SetText(FText::FromString(Status));
		JoinStatusText->SetColorAndOpacity(FSlateColor(bPending ? StudyUI::Theme().Accent : StudyUI::Theme().Danger));
		JoinStatusText->SetVisibility(Status.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	}
	if (JoinButton) { JoinButton->SetIsEnabled(!bPending); }
	if (JoinCodeBox) { JoinCodeBox->SetIsEnabled(!bPending); }
}

void UStudyMenuWidget::StartHost()
{
	UWorld* World = GetWorld();
	UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	UStudyLanRoomSubsystem* Rooms = GI ? GI->GetSubsystem<UStudyLanRoomSubsystem>() : nullptr;
	if (!World || !GI || !Rooms || bHostCreating) { return; }
	bHostCreating = true;
	GI->M2JoinCode.Reset();
	GI->LastJoinError.Reset();
	SetHostStatus(TEXT("正在创建房间……"), true);
	const TWeakObjectPtr<UStudyMenuWidget> Weak(this);
	Rooms->CreateRoom([Weak](bool bSuccess, const FString& Error)
	{
		UStudyMenuWidget* Menu = Weak.Get();
		if (!Menu) { return; }
		Menu->bHostCreating = false;
		UstudyGameInstance* Instance = Menu->GetGameInstance<UstudyGameInstance>();
		UWorld* CurrentWorld = Menu->GetWorld();
		if (!Instance || !CurrentWorld) { return; }
		if (!bSuccess)
		{
			Instance->LastJoinError = Error;
			Menu->SetHostStatus(Error);
			return;
		}
		Instance->bMainMenuDone = true;
		Instance->bMultiplayerMode = true;
		Instance->bWaitingForHostJoin = false;
		Instance->bRoomTravelPending = true;
		Instance->bJoinFailedFallback = false;
		Instance->M2RoomCode.Reset(); // Generated only after the actual game port is bound.
		Instance->M2JoinAddress.Reset();
		Instance->LastJoinError.Reset();
		Menu->CloseMenu();
		FTimerHandle TravelTimer;
		CurrentWorld->GetTimerManager().SetTimer(TravelTimer, FTimerDelegate::CreateWeakLambda(CurrentWorld, [Weak, CurrentWorld]()
		{
			if (!CurrentWorld->ServerTravel(TEXT("/Game/Maps/Camp?listen?game=/Script/study.studyMultiplayerGameMode")))
			{
				if (UStudyMenuWidget* Existing = Weak.Get())
				{
					if (UstudyGameInstance* Failed = Existing->GetGameInstance<UstudyGameInstance>())
					{
						Failed->bMainMenuDone = false;
						Failed->bRoomTravelPending = false;
						Failed->M2RoomCode.Reset();
						Failed->LastJoinError = TEXT("无法启动本地服务器，请重试。");
						if (UStudyLanRoomSubsystem* Service = Failed->GetSubsystem<UStudyLanRoomSubsystem>()) { Service->CloseHostedRoom(); }
					}
					Existing->ShowPage(EStudyMenuPage::Multiplayer);
				}
			}
		}), 0.15f, false);
	});
}

void UStudyMenuWidget::StartJoin()
{
	UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	UStudyLanRoomSubsystem* Rooms = GI ? GI->GetSubsystem<UStudyLanRoomSubsystem>() : nullptr;
	if (!GI || !Rooms || !GetOwningPlayer() || GI->bRoomTravelPending || !JoinCodeBox) { return; }
	const FString Code = UStudyLanRoomSubsystem::NormalizeCode(JoinCodeBox->GetText().ToString());
	GI->M2JoinCode = Code;
	if (Code.Len() != 8 && Code.Len() != 11)
	{
		SetJoinStatus(Code.Len() == 6 ? TEXT("J01  旧版六位码已停用，请使用同一新版游戏。") : TEXT("J01  请输入完整的 8 位或 11 位房间码。"));
		return;
	}
	FString Endpoint;
	if (!Rooms->PrepareDirectJoin(Code, Endpoint))
	{
		SetJoinStatus(TEXT("J02  房间码校验失败，请核对房主当前显示的房间码。"));
		return;
	}
	StartJoinTravel(Endpoint, Code);
}

void UStudyMenuWidget::StartJoinTravel(const FString& Address, const FString& Code)
{
	APlayerController* PC = GetOwningPlayer();
	UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	if (!PC || !GI) { return; }
	GI->bMainMenuDone = false;
	GI->bMultiplayerMode = true;
	GI->M2JoinAddress = Address;
	if (auto* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>()) { Rooms->WatchJoin(Address, Code); }
	GI->M2RoomCode = Code;
	GI->M2JoinCode = Code;
	GI->bWaitingForHostJoin = true;
	GI->bRoomTravelPending = true;
	GI->bJoinFailedFallback = false;
	GI->LastJoinError.Reset();
	UE_LOG(LogTemp, Log, TEXT("[RoomCode] JoinTravel code=%s address=%s"), *Code, *Address);
	CloseMenu();
	UStudyReconnectSubsystem* Reconnect = GI->GetSubsystem<UStudyReconnectSubsystem>();
	const FString URL = Reconnect ? Reconnect->MakeJoinURL(Address, Code) : Address + TEXT("?RoomCode=") + Code;
	FTimerHandle TravelTimer;
	PC->GetWorldTimerManager().SetTimer(TravelTimer, FTimerDelegate::CreateWeakLambda(PC, [PC, URL]()
	{
		PC->ClientTravel(URL, TRAVEL_Absolute);
	}), 0.15f, false);
}

void UStudyMenuWidget::OnResumeClicked()
{
	if (bSettingsFromMain)
	{
		ShowPage(EStudyMenuPage::Main);
		return;
	}
	CloseMenu();
}

void UStudyMenuWidget::OnRequestReturnMainClicked()
{
	const UWorld* World = GetWorld();
	if (CurrentPage != EStudyMenuPage::Settings || bSettingsFromMain || bReturningToMainMenu || !World) { return; }
	const ENetMode Mode = World->GetNetMode();
	if (ReturnConfirmBody)
	{
		const TCHAR* Warning = Mode == NM_ListenServer
			? TEXT("你是房主。返回会结束当前房间，其他玩家也会断开，本局无法恢复。")
			: Mode == NM_Client
			? TEXT("你将离开当前房间。只要原房主仍在线，可重新输入原房间码恢复自己的席位。")
			: TEXT("当前单人对局将结束。进度不会保存，下一次游戏将重新开始。");
		ReturnConfirmBody->SetText(FText::FromString(Warning));
	}
	ShowPage(EStudyMenuPage::ReturnConfirm);
}

void UStudyMenuWidget::OnConfirmReturnMainClicked()
{
	if (CurrentPage != EStudyMenuPage::ReturnConfirm || bReturningToMainMenu) { return; }
	AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(GetOwningPlayer());
	if (!StudyPC) { return; }
	ApplySettings();
	bReturningToMainMenu = true;
	if (ConfirmReturnButton) { ConfirmReturnButton->SetIsEnabled(false); }
	if (!StudyPC->ReturnToMainMenuFromPause())
	{
		bReturningToMainMenu = false;
		if (ConfirmReturnButton) { ConfirmReturnButton->SetIsEnabled(true); }
		if (ReturnConfirmBody) { ReturnConfirmBody->SetText(FText::FromString(TEXT("暂时无法离开，请稍后重试。"))); }
	}
}

void UStudyMenuWidget::OnQuitClicked()
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>()) { GI->SaveLocalSettings(); }
	ApplySettings();
	UKismetSystemLibrary::QuitGame(this, GetOwningPlayer(), EQuitPreference::Quit, false);
}

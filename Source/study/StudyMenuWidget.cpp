// Fill out your copyright notice in the Description page of Project Settings.

#include "StudyMenuWidget.h"
#include "UI/StudyUIFactory.h"
#include "studyCharacter.h"
#include "studyGameInstance.h"
#include "StudyPlayerIdentity.h"
#include "StudyLanRoomSubsystem.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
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

	USizeBox* MakeButton(UWidgetTree* Tree, const FString& Label, float W, float H, UButton*& OutButton,
		int32 FontSize = 26, EStudyButtonStyle Role = EStudyButtonStyle::Secondary)
	{
		return StudyUI::SizedButton(Tree, Label, W, H, OutButton, FontSize, Role);
	}

	USizeBox* MenuUIWidthBox(UWidgetTree* Tree, UWidget* W, float Width)
	{
		USizeBox* Box = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		Box->SetWidthOverride(Width);
		Box->AddChild(W);
		return Box;
	}

	void MenuUIRow(UVerticalBox* Box, UWidget* W, float PadY = 10.f)
	{
		if (UVerticalBoxSlot* Slot = Box->AddChildToVerticalBox(W))
		{
			Slot->SetPadding(FMargin(0.f, PadY));
			Slot->SetHorizontalAlignment(HAlign_Center);
		}
	}

	void PlaceCenter(UCanvasPanel* Canvas, UWidget* W)
	{
		if (UCanvasPanelSlot* Slot = Canvas->AddChildToCanvas(W))
		{
			Slot->SetAnchors(FAnchors(0.5f, 0.5f));
			Slot->SetAlignment(FVector2D(0.5f, 0.5f));
			Slot->SetAutoSize(true);
			Slot->SetPosition(FVector2D::ZeroVector);
		}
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
	const FStudyUIStyle& Theme = StudyUI::Theme();
	const FLinearColor Gold = Theme.Accent;
	const FLinearColor Dim = Theme.Muted;
	const FLinearColor WarmWhite = Theme.Text;

	RootBorder = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
	RootBorder->SetBrushColor(Theme.Canvas);
	RootBorder->SetPadding(FMargin(0.f));
	WidgetTree->RootWidget = RootBorder;

	UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass());
	RootBorder->SetContent(Canvas);

	// ---------------- 主菜单：大标题不变，下面四个入口 ----------------
	MainPage = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	PlaceCenter(Canvas, MainPage);
	MenuUIRow(MainPage, StudyUI::Text(WidgetTree, TEXT("脏  金"), 88, Gold, true), 0.f);
	MenuUIRow(MainPage, StudyUI::Text(WidgetTree, TEXT("D I R T Y   G O L D"), 20, Dim), 4.f);

	{
		USpacer* GapMain = WidgetTree->ConstructWidget<USpacer>(USpacer::StaticClass());
		GapMain->SetSize(FVector2D(0.f, 42.f));
		MenuUIRow(MainPage, GapMain, 0.f);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MainPage, MakeButton(WidgetTree, TEXT("开始游戏"), 360.f, 64.f, Btn, 26, EStudyButtonStyle::Primary));
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnStartClicked); }
	}
	{
		UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>();
		PlayerNameBox = WidgetTree->ConstructWidget<UEditableTextBox>();
		StudyUI::Input(PlayerNameBox, 19);
		PlayerNameBox->SetHintText(FText::FromString(TEXT("用户名（最多 24 字符）")));
		PlayerNameBox->OnTextCommitted.AddDynamic(this, &UStudyMenuWidget::OnNameCommitted);
		UHorizontalBoxSlot* NameSlot = Row->AddChildToHorizontalBox(MenuUIWidthBox(WidgetTree, PlayerNameBox, 219.f));
		NameSlot->SetVerticalAlignment(VAlign_Fill);
		NameSlot->SetPadding(FMargin(0.f, 0.f, 8.f, 0.f));

		UButton* ColorButton = nullptr;
		Row->AddChildToHorizontalBox(MakeButton(WidgetTree, TEXT("名字颜色"), 133.f, 44.f, ColorButton, 18));
		if (ColorButton)
		{
			PlayerNameColorText = Cast<UTextBlock>(ColorButton->GetChildAt(0));
			ColorButton->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnNameColorClicked);
		}
		MenuUIRow(MainPage, Row, 2.f);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MainPage, MakeButton(WidgetTree, TEXT("游戏说明"), 360.f, 64.f, Btn));
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnHelpClicked); }
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MainPage, MakeButton(WidgetTree, TEXT("设置"), 360.f, 64.f, Btn));
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnSettingsClicked); }
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MainPage, MakeButton(WidgetTree, TEXT("退出游戏"), 360.f, 64.f, Btn, 26, EStudyButtonStyle::Danger));
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnQuitClicked); }
	}

	// ---------------- 开始游戏 -> 单人 / 多人 ----------------
	ModePage = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	PlaceCenter(Canvas, ModePage);
	MenuUIRow(ModePage, StudyUI::Text(WidgetTree, TEXT("开始游戏"), 56, Gold, true), 0.f);
	{
		USpacer* Gap = WidgetTree->ConstructWidget<USpacer>(USpacer::StaticClass());
		Gap->SetSize(FVector2D(0.f, 24.f));
		MenuUIRow(ModePage, Gap, 0.f);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(ModePage, MakeButton(WidgetTree, TEXT("单人游戏"), 360.f, 66.f, Btn));
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnSinglePlayerClicked); }
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(ModePage, MakeButton(WidgetTree, TEXT("多人游戏"), 360.f, 66.f, Btn));
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnMultiplayerClicked); }
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(ModePage, MakeButton(WidgetTree, TEXT("返回"), 240.f, 52.f, Btn, 22), 14.f);
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnBackClicked); }
	}

	// ---------------- 游戏说明 ----------------
	HelpPage = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	PlaceCenter(Canvas, HelpPage);
	MenuUIRow(HelpPage, StudyUI::Text(WidgetTree, TEXT("游戏说明"), 50, Gold, true), 0.f);
	{
		USizeBox* TextSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		TextSize->SetWidthOverride(940.f);
		TextSize->SetHeightOverride(470.f);

		UScrollBox* Scroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass());
		Scroll->SetScrollBarVisibility(ESlateVisibility::Visible);

		UTextBlock* Body = StudyUI::Text(WidgetTree,
			TEXT("《脏金》是一场为期 12 天的淘金冒险。\n\n")
			TEXT("【单人游戏】\n")
			TEXT("你揣着 4,000 币进入营地。买开采权下矿、挖金、变现、交易，和三个模拟对手铁头、独眼、疤脸争抢同一批货和正规买家额度。第 12 天结束时，资产最多的人获胜。\n\n")
			TEXT("【挖矿】\n")
			TEXT("· 在营地找矿长选矿洞，开采权从 4,000 币起，每天最多买 3 次，每次可开采 180 秒。\n")
			TEXT("· 在矿洞里按住鼠标左键挖矿，按 E 拾取掉落物；空手 E 还能与附近商人交互。\n")
			TEXT("· 背包承重上限 50 kg，越重移动越慢。挖出的矿岩洞和掉落物全队共享。\n")
			TEXT("· 离开矿洞的方式：在开采时间内回到营地；时间耗尽或 20:00 会被强制送回，20:00 还在矿洞会被收晚归费。\n\n")
			TEXT("【营地里的人】（完整规则目前属于单人游戏）\n")
			TEXT("· 黄金黑商：收购黄金，可全部卖、部分卖或掺黄铜卖；掺假会被掂量或抽查，被抓会按真金折价并掉好感。\n")
			TEXT("· 正规买家：双数日出现，按申报重量以 1,000 币/g 收购；全队共用 2,000 g 额度，掺黄铜会被抽检。\n")
			TEXT("· 听泉鉴宝：花 500 币鉴定一件工艺品的真实含金量。黑市柜台每天有 8 件工艺品，报价有高有低，每晚换新。\n")
			TEXT("· 黑社会：可以借钱和还钱；日息 10%，利滚利，欠款上限 20,000 币。\n")
			TEXT("· 轮盘赌台：0 绿、18 红、18 黑。押红或黑命中返还 2 倍（含本金），押绿命中返还 36 倍。\n")
			TEXT("· 床：睡到下一天，时间回到 08:00，并在新的一天收到昨日播报。\n\n")
			TEXT("【多人游戏】\n")
			TEXT("四名真人共用一个营地。其他玩家输入六位房间码加入，选择同一矿洞的玩家共享当天的挖掘进度。\n")
			TEXT("· 走到原营地 NPC 前按 E 交互：矿长买开采权下矿、床准备/取消准备、黄金黑商按当前行情整批卖金、正规买家双数日按 1,000 币/g 收金、黑社会借还钱、轮盘输入金额后选颜色。\n")
			TEXT("· 矿洞入口的红框是卸货区：走进去把石头和含金暂存，回到营地时自动并入库存黄金；直接从矿洞回营地也会自动收取随身金。每天至少下注 1 注才能准备；20:00 还在矿洞会被收晚归费并自动入库，黑市收摊。\n")
			TEXT("· 多人版目前暂未开放工艺品、听泉鉴宝鉴定、黑市掺黄铜和部分卖金；四人全部准备后进入下一天，第 12 天只锁定对局，等待后续终局规则。\n\n")
			TEXT("【操作】\n")
			TEXT("WASD 移动 · 空格跳跃 · 鼠标左键挖矿 · E 交互/拾取 · B 工艺品背包 · Tab 资产排行 · T 头灯 · Esc 设置菜单。\n")
			TEXT("对话中：数字键选择选项 · 方向键/滚轮翻页并滚正文 · 回车确认 · Esc 或 E 关闭对话。"),
			16, WarmWhite);
		Body->SetAutoWrapText(true);
		Body->SetWrapTextAt(900.f);
		// 保持 Slate 默认的整数行高。这里原先设 1.15 会让字体行高累计成 18.4px 的浮点误差，
		// 首次打开说明页时 Slate TextLayout 校验失败并触发 ensure（开发版栈回溯实测卡约 0.55 秒）。
		Scroll->AddChild(Body);
		TextSize->AddChild(Scroll);

		UBorder* Panel = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		StudyUI::Panel(Panel);
		Panel->SetPadding(FMargin(22.f, 16.f));
		Panel->SetContent(TextSize);
		MenuUIRow(HelpPage, Panel, 12.f);
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(HelpPage, MakeButton(WidgetTree, TEXT("返回"), 240.f, 52.f, Btn, 22), 6.f);
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnBackClicked); }
	}

	// ---------------- 多人游戏：仅三个入口 ----------------
	MultiplayerPage = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	PlaceCenter(Canvas, MultiplayerPage);
	MenuUIRow(MultiplayerPage, StudyUI::Text(WidgetTree, TEXT("多人游戏"), 54, Gold, true), 10.f);
	{
		UButton* Btn = nullptr;
		MenuUIRow(MultiplayerPage, MakeButton(WidgetTree, TEXT("创建房间"), 380.f, 64.f, Btn, 26, EStudyButtonStyle::Primary), 10.f);
		HostButton = Btn;
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnHostClicked); }
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MultiplayerPage, MakeButton(WidgetTree, TEXT("加入游戏"), 380.f, 64.f, Btn, 26, EStudyButtonStyle::Primary), 10.f);
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnJoinPageClicked); }
	}
	{
		UButton* Btn = nullptr;
		MenuUIRow(MultiplayerPage, MakeButton(WidgetTree, TEXT("返回"), 380.f, 64.f, Btn, 26), 10.f);
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnBackClicked); }
	}
	HostStatusText = StudyUI::Text(WidgetTree, TEXT(""), 17, Dim);
	HostStatusText->SetAutoWrapText(true);
	HostStatusText->SetVisibility(ESlateVisibility::Collapsed);
	MenuUIRow(MultiplayerPage, HostStatusText, 8.f);

	// ---------------- 加入：单独输入六码 ----------------
	JoinPage = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	PlaceCenter(Canvas, JoinPage);
	MenuUIRow(JoinPage, StudyUI::Text(WidgetTree, TEXT("加入游戏"), 54, Gold, true), 10.f);
	MenuUIRow(JoinPage, StudyUI::Text(WidgetTree, TEXT("输入主机分享的六位房间码（数字或大写字母）"), 20, WarmWhite), 8.f);
	JoinCodeBox = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass());
	StudyUI::Input(JoinCodeBox, 32);
	JoinCodeBox->SetHintText(FText::FromString(TEXT("例如 A7K2Q9")));
	JoinCodeBox->OnTextChanged.AddDynamic(this, &UStudyMenuWidget::OnJoinCodeChanged);
	JoinCodeBox->OnTextCommitted.AddDynamic(this, &UStudyMenuWidget::OnJoinCodeCommitted);
	MenuUIRow(JoinPage, MenuUIWidthBox(WidgetTree, JoinCodeBox, 380.f), 8.f);
	{
		UButton* Btn = nullptr;
		MenuUIRow(JoinPage, MakeButton(WidgetTree, TEXT("加入游戏"), 380.f, 64.f, Btn, 26, EStudyButtonStyle::Primary), 8.f);
		JoinButton = Btn;
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnJoinClicked); }
	}
	JoinStatusText = StudyUI::Text(WidgetTree, TEXT(""), 17, Dim);
	JoinStatusText->SetAutoWrapText(true);
	JoinStatusText->SetVisibility(ESlateVisibility::Collapsed);
	MenuUIRow(JoinPage, JoinStatusText, 4.f);
	MenuUIRow(JoinPage, StudyUI::Text(WidgetTree, TEXT("主机需保持运行；当前支持同一局域网。"), 16, Dim), 6.f);
	{
		UButton* Btn = nullptr;
		MenuUIRow(JoinPage, MakeButton(WidgetTree, TEXT("返回"), 240.f, 52.f, Btn, 22), 8.f);
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnBackClicked); }
	}

	// ---------------- 设置 / ESC 暂停页 ----------------
	PausePage = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	PlaceCenter(Canvas, PausePage);
	MenuUIRow(PausePage, StudyUI::Text(WidgetTree, TEXT("设  置"), 56, Gold, true), 0.f);
	{
		USpacer* GapPause = WidgetTree->ConstructWidget<USpacer>(USpacer::StaticClass());
		GapPause->SetSize(FVector2D(0.f, 26.f));
		MenuUIRow(PausePage, GapPause, 0.f);
	}
	{
		UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		VolumeSlider = WidgetTree->ConstructWidget<USlider>(USlider::StaticClass());
		StudyUI::Slider(VolumeSlider);
		VolumeSlider->SetMinValue(0.f);
		VolumeSlider->SetMaxValue(1.f);
		VolumeSlider->SetStepSize(0.01f);
		VolumeSlider->SetValue(0.7f);
		VolumeSlider->OnValueChanged.AddDynamic(this, &UStudyMenuWidget::OnVolumeChanged);
		VolumeValueText = StudyUI::Text(WidgetTree, TEXT("70%"), 24, Dim);

		if (UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(MenuUIWidthBox(WidgetTree, StudyUI::Text(WidgetTree, TEXT("主音量"), 24, Dim), 150.f)))
		{
			S->SetVerticalAlignment(VAlign_Center);
		}
		if (UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(MenuUIWidthBox(WidgetTree, VolumeSlider, 320.f)))
		{
			S->SetVerticalAlignment(VAlign_Center);
		}
		if (UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(VolumeValueText))
		{
			S->SetVerticalAlignment(VAlign_Center);
			S->SetPadding(FMargin(16.f, 0.f, 0.f, 0.f));
		}
		MenuUIRow(PausePage, Row, 12.f);
	}
	{
		UHorizontalBox* Row = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		HeadLightSlider = WidgetTree->ConstructWidget<USlider>(USlider::StaticClass());
		StudyUI::Slider(HeadLightSlider);
		HeadLightSlider->SetMinValue(0.f);
		HeadLightSlider->SetMaxValue(1.f);
		HeadLightSlider->SetStepSize(0.05f);
		HeadLightSlider->SetValue(1.f);
		HeadLightSlider->OnValueChanged.AddDynamic(this, &UStudyMenuWidget::OnHeadLightChanged);
		HeadLightValueText = StudyUI::Text(WidgetTree, TEXT("100%"), 24, Dim);

		if (UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(MenuUIWidthBox(WidgetTree, StudyUI::Text(WidgetTree, TEXT("头灯亮度"), 24, Dim), 150.f)))
		{
			S->SetVerticalAlignment(VAlign_Center);
		}
		if (UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(MenuUIWidthBox(WidgetTree, HeadLightSlider, 320.f)))
		{
			S->SetVerticalAlignment(VAlign_Center);
		}
		if (UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(HeadLightValueText))
		{
			S->SetVerticalAlignment(VAlign_Center);
			S->SetPadding(FMargin(16.f, 0.f, 0.f, 0.f));
		}
		MenuUIRow(PausePage, Row, 12.f);
	}
	{
		USpacer* Gap = WidgetTree->ConstructWidget<USpacer>(USpacer::StaticClass());
		Gap->SetSize(FVector2D(0.f, 22.f));
		MenuUIRow(PausePage, Gap, 0.f);
	}
	{
		UButton* Btn = nullptr;
		USizeBox* Box = MakeButton(WidgetTree, TEXT("返回"), 340.f, 62.f, Btn);
		SettingsBackText = Btn ? Cast<UTextBlock>(Btn->GetChildAt(0)) : nullptr;
		MenuUIRow(PausePage, Box);
		if (Btn) { Btn->OnClicked.AddDynamic(this, &UStudyMenuWidget::OnResumeClicked); }
	}

	MainPage->SetVisibility(ESlateVisibility::Collapsed);
	ModePage->SetVisibility(ESlateVisibility::Collapsed);
	HelpPage->SetVisibility(ESlateVisibility::Collapsed);
	MultiplayerPage->SetVisibility(ESlateVisibility::Collapsed);
	JoinPage->SetVisibility(ESlateVisibility::Collapsed);
	PausePage->SetVisibility(ESlateVisibility::Collapsed);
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

void UStudyMenuWidget::ShowPage(EStudyMenuPage Page)
{
	bMenuOpen = true;
	CurrentPage = Page;
	SetVisibility(ESlateVisibility::Visible);

	if (MainPage) { MainPage->SetVisibility(Page == EStudyMenuPage::Main ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (ModePage) { ModePage->SetVisibility(Page == EStudyMenuPage::ModeSelect ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (HelpPage) { HelpPage->SetVisibility(Page == EStudyMenuPage::Help ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (MultiplayerPage) { MultiplayerPage->SetVisibility(Page == EStudyMenuPage::Multiplayer ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (JoinPage) { JoinPage->SetVisibility(Page == EStudyMenuPage::JoinGame ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }
	if (PausePage) { PausePage->SetVisibility(Page == EStudyMenuPage::Settings ? ESlateVisibility::Visible : ESlateVisibility::Collapsed); }

	const bool bPauseStyle = (Page == EStudyMenuPage::Settings && !bSettingsFromMain);
	if (RootBorder)
	{
		RootBorder->SetBrushColor(StudyUI::WithOpacity(StudyUI::Theme().Canvas, bPauseStyle ? 0.62f : 1.f));
	}

	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		if (Page == EStudyMenuPage::Settings)
		{
			if (VolumeSlider) { VolumeSlider->SetValue(GI->MasterVolume); }
			if (HeadLightSlider) { HeadLightSlider->SetValue(GI->HeadLightScale); }
		}
		if (Page == EStudyMenuPage::Multiplayer)
		{
			SetHostStatus(GI->M2JoinCode.IsEmpty() ? GI->LastJoinError : FString(), bHostCreating);
		}
		if (Page == EStudyMenuPage::JoinGame && JoinCodeBox)
		{
			JoinCodeBox->SetText(FText::FromString(GI->M2JoinCode));
			SetJoinStatus(bJoinSearching ? TEXT("正在查找房间，请稍候……") : GI->LastJoinError, bJoinSearching);
		}
	}

	SetInputLocked(true);
	UpdateLabels();
	UGameplayStatics::SetGamePaused(this, true);
	if (Page == EStudyMenuPage::JoinGame && JoinCodeBox) { JoinCodeBox->SetKeyboardFocus(); }
	else { SetKeyboardFocus(); }
	UE_LOG(LogTemp, Log, TEXT("[Menu] 页面 -> %s | 设置来自主菜单=%d"), PageName(Page), bSettingsFromMain ? 1 : 0);
}

void UStudyMenuWidget::GoBack()
{
	if (bHostCreating) { return; }
	switch (CurrentPage)
	{
	case EStudyMenuPage::ModeSelect:
	case EStudyMenuPage::Help:
		ShowPage(EStudyMenuPage::Main);
		break;
	case EStudyMenuPage::Multiplayer:
		ShowPage(EStudyMenuPage::ModeSelect);
		break;
	case EStudyMenuPage::JoinGame:
		if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
		{
			if (UStudyLanRoomSubsystem* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>()) { Rooms->CancelSearch(); }
			GI->LastJoinError.Reset();
		}
		bJoinSearching = false;
		ShowPage(EStudyMenuPage::Multiplayer);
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
	bMenuOpen = false;
	CurrentPage = EStudyMenuPage::None;
	bSettingsFromMain = false;
	SetVisibility(ESlateVisibility::Collapsed);
	SetInputLocked(false);
	ApplySettings();
	UGameplayStatics::SetGamePaused(this, false);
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
	if (VolumeValueText && VolumeSlider)
	{
		VolumeValueText->SetText(FText::FromString(FString::Printf(TEXT("%.0f%%"), VolumeSlider->GetValue() * 100.f)));
	}
	if (HeadLightValueText && HeadLightSlider)
	{
		HeadLightValueText->SetText(FText::FromString(FString::Printf(TEXT("%.0f%%"), HeadLightSlider->GetValue() * 100.f)));
	}
	if (SettingsBackText && CurrentPage == EStudyMenuPage::Settings)
	{
		SettingsBackText->SetText(FText::FromString(TEXT("返回")));
	}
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

void UStudyMenuWidget::OnHeadLightChanged(float Value)
{
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		GI->HeadLightScale = FMath::Clamp(Value, 0.f, 1.f);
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
	// 单人游戏：保留原来的单机 GameMode、GameInstance 和三个 AI 对手。
	if (UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>())
	{
		GI->bMainMenuDone = true;
		GI->bMultiplayerMode = false;
		GI->M2RoomCode.Reset();
		if (UStudyLanRoomSubsystem* Rooms = GI->GetSubsystem<UStudyLanRoomSubsystem>()) { Rooms->CloseHostedRoom(); Rooms->CancelSearch(); }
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
	if (!bJoinSearching) { SetJoinStatus(FString()); }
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
	FString Code = UStudyLanRoomSubsystem::GenerateCode();
	// Deterministic room identifier is available only to project smoke runs.
	FString SmokeCode;
	if (FParse::Param(FCommandLine::Get(), TEXT("M2MenuHostSmoke"))
		&& FParse::Value(FCommandLine::Get(), TEXT("M2TestRoomCode="), SmokeCode)
		&& UStudyLanRoomSubsystem::IsValidCode(SmokeCode))
	{
		Code = SmokeCode;
	}
	bHostCreating = true;
	GI->M2JoinCode.Reset();
	GI->LastJoinError.Reset();
	SetHostStatus(TEXT("正在创建房间……"), true);
	const TWeakObjectPtr<UStudyMenuWidget> Weak(this);
	Rooms->CreateRoom(Code, [Weak, Code](bool bSuccess, const FString& Error)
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
		Instance->M2RoomCode = Code;
		Instance->M2JoinAddress.Reset();
		Instance->LastJoinError.Reset();
		UE_LOG(LogTemp, Log, TEXT("[RoomCode] HostTravel code=%s"), *Code);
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
	if (!GI || !Rooms || !GetOwningPlayer() || bJoinSearching || !JoinCodeBox) { return; }
	const FString Code = JoinCodeBox->GetText().ToString();
	GI->M2JoinCode = Code;
	if (!UStudyLanRoomSubsystem::IsValidCode(Code))
	{
		SetJoinStatus(TEXT("请输入完整的六位房间码。"));
		UE_LOG(LogTemp, Log, TEXT("[RoomCode] InvalidCode length=%d"), Code.Len());
		return;
	}
	bJoinSearching = true;
	GI->LastJoinError.Reset();
	SetJoinStatus(TEXT("正在查找房间，请稍候……"), true);
	const TWeakObjectPtr<UStudyMenuWidget> Weak(this);
	Rooms->FindRoom(Code, [Weak, Code](bool bSuccess, const FString& Result)
	{
		UStudyMenuWidget* Menu = Weak.Get();
		if (!Menu || Menu->CurrentPage != EStudyMenuPage::JoinGame) { return; }
		Menu->bJoinSearching = false;
		if (!bSuccess)
		{
			if (UstudyGameInstance* Instance = Menu->GetGameInstance<UstudyGameInstance>()) { Instance->LastJoinError = Result; }
			Menu->SetJoinStatus(Result);
			UE_LOG(LogTemp, Warning, TEXT("[RoomCode] JoinNotFoundOrFailed code=%s"), *Code);
			return;
		}
		Menu->StartJoinTravel(Result, Code);
	});
}

void UStudyMenuWidget::StartJoinTravel(const FString& Address, const FString& Code)
{
	APlayerController* PC = GetOwningPlayer();
	UstudyGameInstance* GI = GetGameInstance<UstudyGameInstance>();
	if (!PC || !GI) { return; }
	GI->bMainMenuDone = false;
	GI->bMultiplayerMode = true;
	GI->M2JoinAddress = Address; // Internal resolved address, not user input.
	GI->M2RoomCode = Code;
	GI->M2JoinCode = Code;
	GI->bWaitingForHostJoin = true;
	GI->bRoomTravelPending = true;
	GI->bJoinFailedFallback = false;
	GI->LastJoinError.Reset();
	UE_LOG(LogTemp, Log, TEXT("[RoomCode] JoinTravel code=%s address=%s"), *Code, *Address);
	CloseMenu();
	const FString URL = Address + TEXT("?RoomCode=") + Code;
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

void UStudyMenuWidget::OnQuitClicked()
{
	ApplySettings();
	UKismetSystemLibrary::QuitGame(this, GetOwningPlayer(), EQuitPreference::Quit, false);
}

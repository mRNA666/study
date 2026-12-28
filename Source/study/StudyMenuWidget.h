// Fill out your copyright notice in the Description page of Project Settings.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "StudyMenuWidget.generated.h"

class UBorder;
class UButton;
class UCanvasPanel;
class UEditableTextBox;
class UTextBlock;
class UVerticalBox;
class USlider;
class USizeBox;
class UScaleBox;

/** 主菜单当前显示的页。 */
enum class EStudyMenuPage : uint8
{
	None,
	Main,
	ModeSelect,
	Help,
	Multiplayer,
	JoinGame,
	Settings,
	ReturnConfirm
};

/**
 * 主菜单 + 模式选择 + 游戏说明 + 多人游戏入口 + ESC 设置菜单。
 *
 * 全部用 C++ 建树，不依赖 UMG 资产。单人菜单暂停世界；多人菜单仅锁定本机输入。
 * 关闭后恢复输入并应用音量/头灯设置。
 */
UCLASS()
class STUDY_API UStudyMenuWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 开场主菜单（不透明的黑底）。 */
	void ShowMainMenu();

	/** ESC 设置菜单（半透明，能看见后面的游戏画面）。 */
	void ShowPauseMenu();

	/** 加入失败回退后直接打开多人游戏页，显示错误并保留地址供重试。 */
	void ShowJoinFailedPage();

	/** 全部隐藏 + 解除暂停 + 应用设置。 */
	void CloseMenu();

	/** ESC：菜单没开就开设置页，开了就在设置页关闭/返回。 */
	void TogglePauseMenu();

	bool IsMenuOpen() const { return bMenuOpen; }

	/** 把当前的音量 / 头灯亮度应用到游戏。 */
	void ApplySettings();

#if WITH_EDITOR
	/** Pure transient menu presentation for editor-only UMG image rendering. */
	void PrepareEditorPreview(EStudyMenuPage Page, bool bFromMain = true);
#endif

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;
	virtual FReply NativeOnKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;

	UFUNCTION() void OnStartClicked();
	UFUNCTION() void OnNameCommitted(const FText& Text, ETextCommit::Type CommitMethod);
	UFUNCTION() void OnNameColorClicked();
	void RefreshIdentityControls();
	UFUNCTION() void OnSinglePlayerClicked();
	UFUNCTION() void OnMultiplayerClicked();
	UFUNCTION() void OnHelpClicked();
	UFUNCTION() void OnSettingsClicked();
	UFUNCTION() void OnBackClicked();
	UFUNCTION() void OnHostClicked();
	UFUNCTION() void OnJoinPageClicked();
	UFUNCTION() void OnJoinCodeChanged(const FText& Text);
	UFUNCTION() void OnJoinCodeCommitted(const FText& Text, ETextCommit::Type CommitMethod);
	UFUNCTION() void OnJoinClicked();
	UFUNCTION() void OnResumeClicked();
	UFUNCTION() void OnRequestReturnMainClicked();
	UFUNCTION() void OnConfirmReturnMainClicked();
	UFUNCTION() void OnQuitClicked();
	UFUNCTION() void OnVolumeChanged(float Value);
	UFUNCTION() void OnHeadLightChanged(float Value);
	UFUNCTION() void OnMouseLookSensitivityChanged(float Value);
	UFUNCTION() void OnMouseLookSensitivityCommitted();
	UFUNCTION() void OnVoicePushToTalkClicked();
	UFUNCTION() void OnVoiceOpenMicClicked();

	void BuildLayout();
	void ShowPage(EStudyMenuPage Page);
	void ApplyPagePresentation(EStudyMenuPage Page, bool bFromMain);
	void HighlightMenuButton(UButton* Button);
	void GoBack();
	void SetInputLocked(bool bLocked);
	void UpdateLabels();
	void StartHost();
	void StartJoin();
	void StartJoinTravel(const FString& Address, const FString& Code);
	void SetJoinStatus(const FString& Status, bool bPending = false);
	void SetHostStatus(const FString& Status, bool bPending = false);

	/** 整块黑底（主菜单系列页不透明 / ESC 设置页半透明）。 */
	UPROPERTY() TObjectPtr<UBorder> RootBorder;
	UPROPERTY() TObjectPtr<UScaleBox> MenuBackgroundFrame;
	UPROPERTY() TObjectPtr<UTextBlock> PauseHint;
	TArray<TWeakObjectPtr<UButton>> MenuButtons;
	TMap<EStudyMenuPage, TWeakObjectPtr<UButton>> InitialButtons;
	TWeakObjectPtr<UButton> HighlightedButton;

	UPROPERTY() TObjectPtr<UVerticalBox> MainPage;
	UPROPERTY() TObjectPtr<UEditableTextBox> PlayerNameBox;
	UPROPERTY() TObjectPtr<UTextBlock> PlayerNameColorText;
	UPROPERTY() TObjectPtr<UVerticalBox> ModePage;
	UPROPERTY() TObjectPtr<UVerticalBox> HelpPage;
	UPROPERTY() TObjectPtr<UVerticalBox> MultiplayerPage;
	UPROPERTY() TObjectPtr<UVerticalBox> JoinPage;
	UPROPERTY() TObjectPtr<UVerticalBox> PausePage;
	UPROPERTY() TObjectPtr<UVerticalBox> ReturnConfirmPage;
	UPROPERTY() TObjectPtr<USizeBox> ReturnMainButtonBox;
	UPROPERTY() TObjectPtr<UButton> ConfirmReturnButton;
	UPROPERTY() TObjectPtr<UTextBlock> ReturnConfirmBody;

	UPROPERTY() TObjectPtr<USlider> VolumeSlider;
	UPROPERTY() TObjectPtr<USlider> HeadLightSlider;
	UPROPERTY() TObjectPtr<USlider> MouseLookSensitivitySlider;
	UPROPERTY() TObjectPtr<UTextBlock> VolumeValueText;
	UPROPERTY() TObjectPtr<UTextBlock> HeadLightValueText;
	UPROPERTY() TObjectPtr<UTextBlock> MouseLookSensitivityValueText;
	UPROPERTY() TObjectPtr<UTextBlock> VoiceModeValueText;
	UPROPERTY() TObjectPtr<UTextBlock> SettingsBackText;
	UPROPERTY() TObjectPtr<UEditableTextBox> JoinCodeBox;
	UPROPERTY() TObjectPtr<UButton> HostButton;
	UPROPERTY() TObjectPtr<UTextBlock> HostStatusText;
	UPROPERTY() TObjectPtr<UButton> JoinButton;
	UPROPERTY() TObjectPtr<UTextBlock> JoinStatusText;

	bool bMultiplayerFromModeSelect = false;
	bool bHostCreating = false;
	bool bUpdatingJoinCode = false;
	bool bMenuInputLockApplied = false;
	bool bMenuOpen = false;
	bool bReturningToMainMenu = false;
	EStudyMenuPage CurrentPage = EStudyMenuPage::None;

	/** true = 设置页是从主菜单点“设置”进来的，返回时回主菜单而不是继续游戏。 */
	bool bSettingsFromMain = false;
};

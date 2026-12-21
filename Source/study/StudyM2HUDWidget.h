#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "studyMatchTypes.h"
#include "StudyM2HUDWidget.generated.h"

class UTextBlock;

/** 只用于 HUD 的准备按钮：鼠标可点，但不抢键盘焦点（否则 Tab 会被 UMG 导航吃掉）。 */
UCLASS()
class STUDY_API UStudyM2ReadyButton : public UButton
{
	GENERATED_BODY()

public:
	UStudyM2ReadyButton()
	{
		InitIsFocusable(false);
	}
};

/**
 * M2 联机测试场的最小 HUD。
 *
 * 只读 GameState / PlayerState，并把“准备”按钮接到 PlayerController::RequestSetReady。
 * 不直接改任何游戏状态：服务器复制回 bReady 后，下一次 Refresh 才更新按钮和四人列表。
 * 所有控件都在 C++ 里搭，不依赖蓝图或额外美术资源；旧单机仍使用 StudyHUDWidget。
 */
UCLASS()
class STUDY_API UStudyM2HUDWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** 准备按钮：只发请求，不在本地改 bReady。 */
	UFUNCTION()
	void OnReadyButtonClicked();

	/** 下矿 / 提前回营地按钮：同样只发请求，状态由服务器复制回来。 */
	UFUNCTION()
	void OnEnterMineButtonClicked();

	UFUNCTION()
	void OnUnloadButtonClicked();

	UFUNCTION()
	void OnSellButtonClicked();

	/** 轮盘下注额 -/+（只改本地 UI 选中额，不直接改任何玩法状态）。 */
	UFUNCTION()
	void OnRouletteMinusClicked();

	UFUNCTION()
	void OnRoulettePlusClicked();

	/** 三种颜色的下注按钮：只调用 PlayerController::RequestRouletteBet，结果等服务器复制。 */
	UFUNCTION()
	void OnRouletteRedClicked();

	UFUNCTION()
	void OnRouletteBlackClicked();

	UFUNCTION()
	void OnRouletteGreenClicked();

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

	void BuildLayout();
	void Refresh();
	void SubmitRouletteBet(EStudyRouletteColor Color);

private:
	UPROPERTY() TObjectPtr<UTextBlock> ClockText;
	UPROPERTY() TObjectPtr<UTextBlock> ReadySummaryText;

	UPROPERTY() TObjectPtr<UTextBlock> LocalNameText;
	UPROPERTY() TObjectPtr<UTextBlock> LocalStateText;
	UPROPERTY() TObjectPtr<UTextBlock> LocalZoneText;
	UPROPERTY() TObjectPtr<UTextBlock> LocalCashText;
	UPROPERTY() TObjectPtr<UTextBlock> LocalGoldText;
	UPROPERTY() TObjectPtr<UTextBlock> LocalCarryText;
	UPROPERTY() TObjectPtr<UTextBlock> MarketText;
	UPROPERTY() TObjectPtr<UTextBlock> MandatoryBetText;
	UPROPERTY() TObjectPtr<UTextBlock> RouletteResultText;

	UPROPERTY() TArray<TObjectPtr<UTextBlock>> PlayerNameTexts;
	UPROPERTY() TArray<TObjectPtr<UTextBlock>> PlayerStateTexts;

	UPROPERTY() TObjectPtr<UButton> ReadyButton;
	UPROPERTY() TObjectPtr<UTextBlock> ReadyButtonText;
	UPROPERTY() TObjectPtr<UButton> EnterMineButton;
	UPROPERTY() TObjectPtr<UTextBlock> EnterMineButtonText;
	UPROPERTY() TObjectPtr<UButton> UnloadButton;
	UPROPERTY() TObjectPtr<UTextBlock> UnloadButtonText;
	UPROPERTY() TObjectPtr<UButton> SellButton;
	UPROPERTY() TObjectPtr<UTextBlock> SellButtonText;
	UPROPERTY() TObjectPtr<UButton> RouletteMinusButton;
	UPROPERTY() TObjectPtr<UButton> RoulettePlusButton;
	UPROPERTY() TObjectPtr<UTextBlock> RouletteStakeText;
	UPROPERTY() TObjectPtr<UButton> RouletteRedButton;
	UPROPERTY() TObjectPtr<UButton> RouletteBlackButton;
	UPROPERTY() TObjectPtr<UButton> RouletteGreenButton;
	UPROPERTY() TObjectPtr<UTextBlock> RouletteRedText;
	UPROPERTY() TObjectPtr<UTextBlock> RouletteBlackText;
	UPROPERTY() TObjectPtr<UTextBlock> RouletteGreenText;
	UPROPERTY() TObjectPtr<UTextBlock> HintText;

	/** 轮盘 UI 当前选中的筹码数；实际能否下注与结算永远由服务器决定。 */
	int32 SelectedRouletteStake = 500;

	/** 上一次写日志的界面摘要：只在状态变化时打日志，不按帧刷屏。 */
	FString LastLoggedHudState;
};

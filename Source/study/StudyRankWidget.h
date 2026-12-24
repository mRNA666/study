// Fill out your copyright notice in the Description page of Project Settings.
#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "StudyRankWidget.generated.h"

class UBorder;
class UTextBlock;
class UVerticalBox;

/**
 * Tab 资产排行面板。
 *
 * 单人和多人复用：现金 + 仓库/暂存/随身黄金按个人实际黑市价折算 + 工艺品账面价值 − 欠款。
 * 精确名次、自身精确金额、其他参赛者约数；模式只决定从哪份状态取数。
 */
UCLASS()
class STUDY_API UStudyRankWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	/** Tab：显示/隐藏 */
	void Toggle();

	void Show();
	void Hide();

	bool IsShown() const { return bShown; }

	/** 重新算名次、刷新文字 */
	void Refresh();

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

	void BuildLayout();

	UPROPERTY()
	TObjectPtr<UBorder> PanelBorder;

	UPROPERTY()
	TObjectPtr<UVerticalBox> RowBox;

	UPROPERTY()
	TArray<TObjectPtr<UTextBlock>> RowTexts;

	UPROPERTY()
	TObjectPtr<UTextBlock> MarketText;

	bool bShown = false;

	/** 显示时每 0.3 秒刷一次就够了，不用每帧排序 */
	float RefreshAccum = 0.f;
};

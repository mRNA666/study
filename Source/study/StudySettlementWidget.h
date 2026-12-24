#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "studyMatchTypes.h"
#include "StudySettlementWidget.generated.h"

class UBorder;
class UButton;
class USizeBox;
class UTextBlock;

/** Immutable final ledger. Solo and multiplayer display the same authoritative snapshot. */
UCLASS()
class STUDY_API UStudySettlementWidget : public UUserWidget
{
    GENERATED_BODY()

public:
    void Present(const TArray<FStudyFinalStanding>& Standings, int32 LocalSlot, bool bSolo, bool bHost);
    bool IsPresented() const { return bPresented; }

protected:
    virtual TSharedRef<SWidget> RebuildWidget() override;
    virtual void NativeConstruct() override;

private:
    void BuildLayout();
    void RefreshLedger();
    void SelectStanding(int32 Index);
    void UpdateRowStyle(int32 Index);

    UFUNCTION() void OnRow0() { SelectStanding(0); }
    UFUNCTION() void OnRow1() { SelectStanding(1); }
    UFUNCTION() void OnRow2() { SelectStanding(2); }
    UFUNCTION() void OnRow3() { SelectStanding(3); }
    UFUNCTION() void OnReturnClicked();
    UFUNCTION() void OnRestartClicked();

    UPROPERTY() TArray<FStudyFinalStanding> Results;
    UPROPERTY() TObjectPtr<UTextBlock> WinnerText;
    UPROPERTY() TObjectPtr<UTextBlock> WinnerAmountText;
    UPROPERTY() TArray<TObjectPtr<USizeBox>> RowBoxes;
    UPROPERTY() TArray<TObjectPtr<UButton>> RowButtons;
    UPROPERTY() TArray<TObjectPtr<UTextBlock>> RowRanks;
    UPROPERTY() TArray<TObjectPtr<UTextBlock>> RowNames;
    UPROPERTY() TArray<TObjectPtr<UTextBlock>> RowAmounts;
    UPROPERTY() TObjectPtr<UTextBlock> DetailsName;
    UPROPERTY() TObjectPtr<UTextBlock> DetailsTitle;
    UPROPERTY() TObjectPtr<UTextBlock> CashValue;
    UPROPERTY() TObjectPtr<UTextBlock> GoldValue;
    UPROPERTY() TObjectPtr<UTextBlock> CraftValue;
    UPROPERTY() TObjectPtr<UTextBlock> DebtValue;
    UPROPERTY() TObjectPtr<UTextBlock> NetValue;
    UPROPERTY() TObjectPtr<UTextBlock> FooterText;
    UPROPERTY() TObjectPtr<USizeBox> RestartBox;
    UPROPERTY() TObjectPtr<UButton> RestartButton;
    UPROPERTY() TObjectPtr<UButton> ReturnButton;

    int32 MySlot = INDEX_NONE;
    int32 SelectedIndex = INDEX_NONE;
    bool bSoloMode = false;
    bool bHostMode = false;
    bool bPresented = false;
    bool bLeaving = false;
};

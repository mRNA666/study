#include "studyMultiplayerGameMode.h"
#include "studyMultiplayerPlayerState.h"
#include "studyPlayerController.h"
#include "studyGameState.h"
#include "studyCharacter.h"
#include "StudyEconomy.h"
#include "Merchant.h"
#include "BagHUD.h"
#include "StudySounds.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

bool AstudyMultiplayerGameMode::HandleM2EconomyTradeRequest(APlayerController* Requester, AMerchant* Merchant,
    EStudyTradeAction Action, float Amount, float Brass, int32 ItemId, int32 ShelfDay, bool bLegacyEntry)
{
    if (!HasAuthority() || !Requester) { return false; }
    AstudyGameState* GS = GetGameState<AstudyGameState>();
    AstudyMultiplayerPlayerState* PS = Requester->GetPlayerState<AstudyMultiplayerPlayerState>();
    AstudyPlayerController* PC = Cast<AstudyPlayerController>(Requester);
    EMerchantKind Expected;
    switch (Action)
    {
    case EStudyTradeAction::SellGold:
    case EStudyTradeAction::BuyCraft:
    case EStudyTradeAction::SellCraftToFence: Expected = EMerchantKind::SellGold; break;
    case EStudyTradeAction::SellGoldToBuyer:
    case EStudyTradeAction::SellCraftToBuyer: Expected = EMerchantKind::LegitBuyer; break;
    case EStudyTradeAction::AppraiseCraft: Expected = EMerchantKind::Appraiser; break;
    default: return false;
    }
    const FString Title = Expected == EMerchantKind::SellGold ? TEXT("黄金黑商")
        : (Expected == EMerchantKind::LegitBuyer ? TEXT("正规买家") : TEXT("听泉鉴宝"));
    auto Reply = [&](bool bSuccess, const FString& Body)
    {
        if (PC) { PC->ClientM2EconomyResult(Action, ItemId, Title, bSuccess, Body); }
    };
    if (!GS || !PS || !PC || !PS->bConnectedToRoom || !PS->IsAlive() || !GS->PlayerArray.Contains(PS)
        || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= AstudyGameState::MaxPlayers
        || GS->GetPhase() != EGamePhase::InProgress || PS->IsInMine() || !Requester->GetPawn())
    {
        Reply(false, TEXT("现在不能交易，请回营地。"));
        return false;
    }
    // A legacy debug/smoke command may omit an actor. It still delegates to
    // this exact transaction service; a normal client must be near the counter.
    bool bSmoke = false;
#if !UE_BUILD_SHIPPING
    bSmoke = FParse::Param(FCommandLine::Get(), TEXT("M2MerchantSmoke"))
        || (bLegacyEntry && (FParse::Param(FCommandLine::Get(), TEXT("M2DailySmoke"))
            || FParse::Param(FCommandLine::Get(), TEXT("M2LobbySmoke"))
            || FParse::Param(FCommandLine::Get(), TEXT("M2WorldSmoke"))));
#endif
    if (!Merchant && bLegacyEntry && !bSmoke)
    {
        for (TActorIterator<AMerchant> It(GetWorld()); It; ++It)
        {
            if (It->Kind == Expected && !It->IsHidden() && It->GetLevel() == GetWorld()->PersistentLevel)
            {
                Merchant = *It; break;
            }
        }
    }
    if (!bSmoke)
    {
        FVector ViewLocation;
        FRotator ViewRotation;
        Requester->GetPlayerViewPoint(ViewLocation, ViewRotation);
        if (!IsValid(Merchant) || Merchant->Kind != Expected || Merchant->IsHidden()
            || Merchant->GetLevel() != GetWorld()->PersistentLevel
            || Merchant->GetComponentsBoundingBox(true).ComputeSquaredDistanceToPoint(ViewLocation)
                > FMath::Square(AMerchant::NpcInteractionReachCm + 15.f))
        {
            Reply(false, TEXT("请到对应商人旁边再交易。"));
            return false;
        }
    }

    const StudyEconomy::FResult Outcome = StudyEconomy::Execute(StudyEconomy::ForServer(*GS, *PS),
        Action, Amount, Brass, ItemId, ShelfDay, PS->GetPlayerName());
    if (Outcome.bSuccess)
    {
        AddM2DailyEvent(PS, Outcome.Feed);
        PS->ForceNetUpdate();
        GS->ForceNetUpdate();
        UE_LOG(LogTemp, Log, TEXT("[M2Economy] Shared trade accepted slot=%d action=%d cash=%d gold=%.2f bag=%d"),
            PS->GetSlotIndex(), static_cast<int32>(Action), PS->Cash, PS->GoldGrams, PS->HandicraftBag.Num());
    }
    Reply(Outcome.bSuccess, Outcome.Body);
    return Outcome.bSuccess;
}

void AstudyPlayerController::RequestM2EconomyTrade(AMerchant* Merchant, EStudyTradeAction Action, float Amount,
    float Brass, int32 ItemId, int32 ShelfDay)
{
    if (!IsLocalController()) { return; }
    ServerM2EconomyTrade(Merchant, Action, Amount, Brass, ItemId, ShelfDay);
}

void AstudyPlayerController::ServerM2EconomyTrade_Implementation(AMerchant* Merchant, EStudyTradeAction Action,
    float Amount, float Brass, int32 ItemId, int32 ShelfDay)
{
    if (AstudyMultiplayerGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AstudyMultiplayerGameMode>() : nullptr)
    {
        GM->HandleM2EconomyTradeRequest(this, Merchant, Action, Amount, Brass, ItemId, ShelfDay, false);
    }
}

void AstudyPlayerController::ClientM2EconomyResult_Implementation(EStudyTradeAction Action, int32 ItemId,
    const FString& Title, bool bSuccess, const FString& Body)
{
    if (!IsLocalController()) { return; }
    if (bSuccess) { UGameplayStatics::PlaySound2D(this, StudySounds::Cash(), 0.9f); }
    if (Action == EStudyTradeAction::BuyCraft)
    {
        if (ABagHUD* HUD = Cast<ABagHUD>(GetHUD()))
        {
            if (HUD->HandleShelfPurchaseResult(ItemId, bSuccess, Body)) { return; }
        }
    }
    // Receipts wait for a different dialogue/menu to close instead of leaking
    // numeric widgets or overwriting a bed/report interaction.
    M2PendingEconomicMessages.Add({Title, Body});
    TryShowM2EconomyReceipt();
}

void AstudyPlayerController::TryShowM2EconomyReceipt()
{
    if (M2PendingEconomicMessages.IsEmpty() || !GetWorld()) { return; }
    const AstudyGameState* GS = GetWorld()->GetGameState<AstudyGameState>();
    AstudyCharacter* ReceiptCharacter = Cast<AstudyCharacter>(GetPawn());
    const ABagHUD* HUD = Cast<ABagHUD>(GetHUD());
    if (!GS || GS->GetPhase() != EGamePhase::InProgress || !ReceiptCharacter || !HUD
        || ReceiptCharacter->IsDialogOpen() || ReceiptCharacter->IsTransitioning()
        || ReceiptCharacter->IsGameplayInputBlocked() || HUD->IsMenuOpen() || HUD->IsHandicraftPanelOpen()) { return; }
    const FM2EconomyMessage Pending = M2PendingEconomicMessages[0];
    M2PendingEconomicMessages.RemoveAt(0);
    ShowM2Message(Pending.Title, Pending.Body);
}

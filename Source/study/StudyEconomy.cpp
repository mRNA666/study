#include "StudyEconomy.h"
#include "StudyGameRules.h"
#include "studyGameInstance.h"
#include "studyGameState.h"
#include "studyMultiplayerPlayerState.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"

namespace StudyEconomy
{
    FString StrictnessHint(float Strictness)
    {
        if (Strictness < 0.10f) { return TEXT("他今天在打瞌睡，称得松"); }
        if (Strictness < 0.40f) { return TEXT("跟平时一样，称得不算细"); }
        if (Strictness < 0.75f) { return TEXT("他今天手挺勤，翻来覆去地看"); }
        return TEXT("他今天一直盯着秤，眼睛没离开过");
    }

    FString FenceMoodLine(float Unit)
    {
        if (Unit >= 720.f) { return TEXT("「高价回收，急需黄金。」他把铜盘往前一推，「有多少拿多少来。」"); }
        if (Unit >= 640.f) { return TEXT("「今天行情好。」他敲了两下秤沿，「要出手就趁现在。」"); }
        if (Unit >= 560.f) { return TEXT("「老价钱。」他连头都没抬，「卖就快点，后面还排着人。」"); }
        if (Unit >= 500.f) { return TEXT("「这两天送货的人多。」他掂了掂你的袋子，「价我压一点，你也别嫌。」"); }
        return TEXT("「就这个价，你爱卖不卖。」他把秤往柜台上一搁，不再看你。");
    }

    float AdulterationCatchChance(float Gold, float Brass, float Strictness)
    {
        if (Gold <= 0.f || Brass <= 0.f) { return 0.f; }
        const float R = Brass / (Gold + Brass);
        const float T = FMath::Clamp((R - 0.15f) / 0.25f, 0.f, 1.f);
        const float Spot = FMath::Clamp(Strictness * R, 0.f, 1.f);
        return 1.f - (1.f - T * T) * (1.f - Spot);
    }

    FString AdulterationHint(float Gold, float Brass, float Strictness)
    {
        const float P = AdulterationCatchChance(Gold, Brass, Strictness);
        if (P < 0.10f) { return TEXT("很可能发现不了"); }
        if (P < 0.30f) { return TEXT("可能被抓"); }
        if (P < 0.60f) { return TEXT("这很容易被抓"); }
        return TEXT("这一掂量就能分出来");
    }

    const TArray<FHandicraftItem>& FView::Bag() const
    {
        static const TArray<FHandicraftItem> Empty;
        return BagPtr ? *BagPtr : Empty;
    }

    const TArray<FShelfSlot>& FView::Shelf() const
    {
        static const TArray<FShelfSlot> Empty;
        return ShelfPtr ? *ShelfPtr : Empty;
    }

    bool FView::IsDayOver() const { return ClockMinutes >= StudyRules::DayEndMinutes - 0.01f; }
    float FView::GetFencePricePerGram() const { return StudyRules::FencePricePerGram(BlackMarketDailyRate, BlackMarketMultiplier, FenceFavor); }

    FView Read(const APlayerController* PC)
    {
        FView Out;
        if (!PC || !PC->GetWorld()) { return Out; }
        // A networked world must never silently fall back to single-player balances.
        if (PC->GetNetMode() != NM_Standalone)
        {
            const auto* PS = PC->GetPlayerState<AstudyMultiplayerPlayerState>();
            const auto* GS = PC->GetWorld()->GetGameState<AstudyGameState>();
            if (!PS || !GS) { return Out; }
            Out.bValid = true; Out.bMultiplayer = true;
            Out.Cash = PS->Cash; Out.GoldGrams = PS->GoldGrams; Out.FenceFavor = PS->FenceFavor;
            Out.bBuyerRejectedToday = PS->bBuyerRejectedToday;
            Out.BlackMarketDailyRate = GS->BlackMarketDailyRate; Out.BlackMarketMultiplier = GS->BlackMarketMultiplier;
            Out.FenceStrictness = GS->FenceStrictness; Out.BuyerQuotaGrams = GS->BuyerQuotaGrams;
            Out.DayIndex = GS->GetDayIndex(); Out.ShelfDay = GS->ShelfDay; Out.ClockMinutes = GS->GetClockMinutes();
            Out.BagPtr = &PS->HandicraftBag; Out.ShelfPtr = &GS->Shelf;
            return Out;
        }
        const auto* GI = Cast<UstudyGameInstance>(UGameplayStatics::GetGameInstance(PC));
        if (!GI) { return Out; }
        Out.bValid = true;
        Out.Cash = GI->Cash; Out.GoldGrams = GI->GoldGrams; Out.FenceFavor = GI->FenceFavor;
        Out.bBuyerRejectedToday = GI->bBuyerRejectedToday;
        Out.BlackMarketDailyRate = GI->BlackMarketDailyRate; Out.BlackMarketMultiplier = GI->BlackMarketMultiplier;
        Out.FenceStrictness = GI->FenceStrictness; Out.BuyerQuotaGrams = GI->BuyerQuotaGrams;
        Out.DayIndex = GI->DayIndex; Out.ShelfDay = GI->ShelfDay; Out.ClockMinutes = GI->ClockMinutes;
        Out.BagPtr = &GI->HandicraftBag; Out.ShelfPtr = &GI->Shelf;
        return Out;
    }

    FState ForSolo(UstudyGameInstance& GI)
    {
        return { GI.Cash, GI.GoldGrams, GI.FenceFavor, GI.BlackMarketMultiplier, GI.BuyerQuotaGrams,
            GI.bBuyerFirstPass, GI.bBuyerRejectedToday, GI.HandicraftBag, GI.Shelf, GI.BlackMarketDailyRate,
            GI.FenceStrictness, GI.DayIndex, GI.ShelfDay, GI.ClockMinutes };
    }

    FState ForServer(AstudyGameState& GS, AstudyMultiplayerPlayerState& PS)
    {
        check(GS.HasAuthority() && PS.HasAuthority());
        return { PS.Cash, PS.GoldGrams, PS.FenceFavor, GS.BlackMarketMultiplier, GS.BuyerQuotaGrams,
            PS.bBuyerFirstPass, PS.bBuyerRejectedToday, PS.HandicraftBag, GS.Shelf, GS.BlackMarketDailyRate,
            GS.FenceStrictness, GS.GetDayIndex(), GS.ShelfDay, GS.GetClockMinutes() };
    }

    static FResult Error(const FString& Body) { return { false, Body, FString() }; }
    static FResult Success(const FString& Body, const FString& Feed) { return { true, Body, Feed }; }
    static bool CanAddCash(int32 Cash, int64 Earned) { return Earned >= 0 && static_cast<int64>(Cash) + Earned <= MAX_int32; }

    static FResult GoldSale(FState S, float RequestedGold, float RequestedBrass, bool bToLegit)
    {
        if (!FMath::IsFinite(RequestedGold) || !FMath::IsFinite(RequestedBrass) || RequestedGold <= 0.f || RequestedBrass < 0.f)
        {
            return Error(TEXT("克数得填大于 0 的数。"));
        }
        const float Total = S.GoldGrams;
        if (Total < 0.05f) { return Error(TEXT("你身上没金子。\n\n先去矿里挖一趟再回来。")); }
        const float G = FMath::Clamp(RequestedGold, 0.f, Total);
        const float Brass = FMath::Clamp(RequestedBrass, 0.f, Total * 2.f);
        const float Declared = G + Brass;
        const float Ratio = Brass / Declared;
        const double BrassCostRaw = Brass * static_cast<float>(BrassCostPerGram);
        if (BrassCostRaw > MAX_int32 || FMath::RoundToInt64(BrassCostRaw) > S.Cash)
        {
            return Error(TEXT("你的钱不够买这么多黄铜。"));
        }
        const int32 BrassCost = static_cast<int32>(FMath::RoundToInt64(BrassCostRaw));
        const int32 CashAfterBrass = FMath::Max(0, S.Cash - BrassCost);
        if (bToLegit)
        {
            const bool bSpot = Brass > 0.01f && !S.bBuyerFirstPass
                && FMath::FRand() < FMath::Clamp(0.10f + Ratio, 0.f, 0.95f);
            if (bSpot)
            {
                S.Cash = CashAfterBrass;
                S.bBuyerRejectedToday = true;
                return Success(FString::Printf(TEXT("（他剪了一小块丢进坩埚，看了一会儿，没说话）\n\n"
                    "「这一包我不收。」他把袋子推回来。\n\n"
                    "金重退回 %.1f g，黄铜那 %d 币白花了。今天这个窗口对你不开了。"), G, BrassCost),
                    TEXT("在正规买家那儿被抽检出来，整包退回"));
            }
            const float Accepted = FMath::Min(Declared, S.BuyerQuotaGrams);
            const float AcceptedRatio = FMath::Clamp(Accepted / Declared, 0.f, 1.f);
            const int64 Earned64 = FMath::RoundToInt64(Accepted * static_cast<float>(StudyRules::BasePricePerGram));
            if (!CanAddCash(CashAfterBrass, Earned64)) { return Error(TEXT("这笔交易超过现金上限。")); }
            const int32 Earned = static_cast<int32>(Earned64);
            S.GoldGrams = FMath::Max(Total - G, 0.f);
            if (Accepted < Declared - 0.01f) { S.GoldGrams += G * (1.f - AcceptedRatio); }
            S.Cash = CashAfterBrass + Earned;
            S.BuyerQuotaGrams = FMath::Max(S.BuyerQuotaGrams - Accepted, 0.f);
            S.BlackMarketMultiplier = StudyRules::MarketMultiplierAfterSale(S.BlackMarketMultiplier, Accepted);
            S.bBuyerFirstPass = false;
            return Success(FString::Printf(TEXT("（他过了秤，按你申报的 %.1f g 记账）\n\n收了 %.1f g，给你 %d 币。"),
                Declared, Accepted, Earned), FString::Printf(TEXT("把 %.1f g 卖给正规买家，+%d 币"), Accepted, Earned));
        }

        const float Unit = StudyRules::FencePricePerGram(S.BlackMarketDailyRate, S.BlackMarketMultiplier, S.FenceFavor);
        const bool bCaught = Brass > 0.01f && FMath::FRand() < AdulterationCatchChance(G, Brass, S.FenceStrictness);
        int64 Earned64 = FMath::RoundToInt64((bCaught ? G : Declared) * Unit);
        if (bCaught) { Earned64 = FMath::Max<int64>(0, Earned64 - FMath::RoundToInt64(static_cast<float>(Earned64) * 0.15f)); }
        if (!CanAddCash(CashAfterBrass, Earned64)) { return Error(TEXT("这笔交易超过现金上限。")); }
        const int32 Earned = static_cast<int32>(Earned64);
        S.GoldGrams = FMath::Max(Total - G, 0.f);
        S.Cash = CashAfterBrass + Earned;
        if (bCaught)
        {
            const int32 Drop = Ratio > 0.30f ? 8 : (Ratio > 0.15f ? 5 : 2);
            S.FenceFavor = FMath::Clamp(S.FenceFavor - Drop, 0, 100);
            return Success(FString::Printf(TEXT("他把袋子往秤上一扔，手一掂就放下了。\n\n"
                "「你这手感不对。」\n\n他倒出来过了秤，只算 %.1f g 真金，还扣了 15%% 的罚款。\n"
                "到手 %d 币（黄铜那 %d 币也白花了）。\n好感 −%d，现在他是%s。"),
                G, Earned, BrassCost, Drop, StudyRules::FenceTerms(S.FenceFavor).Label),
                FString::Printf(TEXT("在黑市掺了黄铜被当场识破（好感 −%d）"), Drop));
        }
        S.FenceFavor = FMath::Clamp(S.FenceFavor + FMath::FloorToInt(Declared / 5.f), 0, 100);
        S.BlackMarketMultiplier = StudyRules::MarketMultiplierAfterSale(S.BlackMarketMultiplier, Declared);
        return Success(FString::Printf(TEXT("他没多问，过了秤就付钱。\n\n申报 %.1f g，按 %.0f 币/g 给你 %d 币。"), Declared, Unit, Earned),
            FString::Printf(TEXT("把 %.1f g 卖给黑市，+%d 币"), Declared, Earned));
    }

    static FString AppraisalLine(float Purity)
    {
        if (Purity >= 0.85f) { return TEXT("这个东西很开门啊！"); }
        if (Purity >= 0.60f) { return TEXT("这个东西不错。"); }
        if (Purity >= 0.40f) { return TEXT("这个东西一般般。"); }
        return TEXT("这个啥呀，就一破烂。");
    }

    FResult Execute(FState S, EStudyTradeAction Action, float Amount, float Brass,
        int32 ItemId, int32 ExpectedShelfDay, const FString& BuyerName)
    {
        const bool bToBuyer = Action == EStudyTradeAction::SellGoldToBuyer || Action == EStudyTradeAction::SellCraftToBuyer;
        // Keep the original single-player appraiser behaviour; other counters close at 20:00.
        if (Action != EStudyTradeAction::AppraiseCraft && S.ClockMinutes >= StudyRules::DayEndMinutes - 0.01f)
        {
            return Error(TEXT("今天太晚了，明天再来吧。"));
        }
        if (bToBuyer)
        {
            if (S.DayIndex % 2 != 0) { return Error(TEXT("我今天不收货。明天再来吧。")); }
            if (S.bBuyerRejectedToday) { return Error(TEXT("今天这个窗口对你不开了，等下一个窗口。")); }
            if (S.BuyerQuotaGrams < 0.5f) { return Error(TEXT("这一季的收购额度已经卖满了。")); }
        }
        if (Action == EStudyTradeAction::SellGold || Action == EStudyTradeAction::SellGoldToBuyer)
        {
            return GoldSale(S, Amount, Brass, bToBuyer);
        }

        if (Action == EStudyTradeAction::BuyCraft)
        {
            if (ExpectedShelfDay != S.DayIndex || S.ShelfDay != S.DayIndex)
            {
                return Error(TEXT("柜台已经换新货了，请重新选择。"));
            }
            FShelfSlot* Slot = S.Shelf.FindByPredicate([ItemId](const FShelfSlot& Candidate){ return Candidate.Item.ItemId == ItemId; });
            if (!Slot || Slot->bSold || ItemId < 0) { return Error(TEXT("这件货已经被买走了。")); }
            if (Slot->Item.Price < 0 || S.Cash < Slot->Item.Price)
            {
                return Error(FString::Printf(TEXT("钱不够。\n\n要 %d 币，你只有 %d 币。"), Slot->Item.Price, S.Cash));
            }
            S.Cash -= Slot->Item.Price;
            FHandicraftItem Bought = Slot->Item;
            Bought.bAppraised = false;
            Bought.AppraisedPurity = 0.f;
            S.Bag.Add(Bought);
            Slot->bSold = true;
            Slot->BuyerName = BuyerName;
            return Success(TEXT("买下了。"), FString::Printf(TEXT("花 %d 币买下%s"), Bought.Price, *UstudyGameInstance::GetCategoryName(Bought.Category)));
        }

        const int32 BagIndex = S.Bag.IndexOfByPredicate([ItemId](const FHandicraftItem& It){ return It.ItemId == ItemId; });
        if (ItemId < 0 || !S.Bag.IsValidIndex(BagIndex)) { return Error(TEXT("这件工艺品已经不在你背包里了。")); }
        FHandicraftItem& It = S.Bag[BagIndex];
        if (Action == EStudyTradeAction::AppraiseCraft)
        {
            if (It.bAppraised) { return Error(TEXT("这件已经鉴定过了。")); }
            if (S.Cash < AppraisalFee) { return Error(TEXT("鉴宝需要 500 币，你还没有足够现金。")); }
            S.Cash -= AppraisalFee;
            It.bAppraised = true;
            It.AppraisedPurity = It.RealPurity;
            return Success(FString::Printf(TEXT("（他把东西翻来覆去看了半天，又掂了掂）\n\n「%s」\n\n真实含金量：%.0f%%"),
                *AppraisalLine(It.RealPurity), It.RealPurity * 100.f),
                FString::Printf(TEXT("找听泉鉴宝鉴定了%s"), *UstudyGameInstance::GetCategoryName(It.Category)));
        }

        const FString ItemName = UstudyGameInstance::GetCategoryName(It.Category);
        const float Real = It.RealPurity;
        if (Action == EStudyTradeAction::SellCraftToBuyer)
        {
            const int64 Earned = FMath::RoundToInt64(It.NominalGrams * Real * static_cast<float>(StudyRules::BasePricePerGram));
            if (!CanAddCash(S.Cash, Earned)) { return Error(TEXT("这笔交易超过现金上限。")); }
            S.Cash += static_cast<int32>(Earned);
            S.Bag.RemoveAt(BagIndex);
            return Success(FString::Printf(TEXT("（他当着你的面过了秤、化了点边角料）\n\n成色 %.0f%%。\n按全价给你 %d 币。"),
                Real * 100.f, static_cast<int32>(Earned)),
                FString::Printf(TEXT("把%s卖给正规买家，+%d 币"), *ItemName, static_cast<int32>(Earned)));
        }
        if (Action != EStudyTradeAction::SellCraftToFence || !FMath::IsFinite(Amount) || Amount <= 0.f || Amount > 1.f)
        {
            return Error(TEXT("含金量报价必须大于 0 且不超过 100%。"));
        }
        const float Reported = Amount;
        const float Gap = Reported - Real;
        const bool bInspected = FMath::FRand() < FMath::Clamp(0.72f - 0.0052f * S.FenceFavor, 0.10f, 0.80f);
        const bool bCaught = bInspected && Gap > 0.005f;
        const bool bBargain = bInspected && Gap < -0.02f;
        const int64 Earned64 = FMath::RoundToInt64(It.NominalGrams * (bCaught ? Real : Reported)
            * static_cast<float>(StudyRules::BasePricePerGram) * S.BlackMarketDailyRate * 0.95f);
        if (!CanAddCash(S.Cash, Earned64)) { return Error(TEXT("这笔交易超过现金上限。")); }
        const int32 Earned = static_cast<int32>(Earned64);
        FString Verdict;
        if (!bInspected)
        {
            Verdict = FString::Printf(TEXT("「行，收下了。」\n\n他没多看，直接过了秤。\n按 %.0f%% 算，给你 %d 币。"), Reported * 100.f, Earned);
        }
        else if (bBargain)
        {
            S.FenceFavor = FMath::Clamp(S.FenceFavor + 1, 0, 100);
            Verdict = FString::Printf(TEXT("「哟——」他把东西凑到灯下又看了看，「这成色比你报的还好啊。」\n\n"
                "「你自己都没看出来吧？行，就按你说的价，我收了。」\n\n按 %.0f%% 算，给你 %d 币。\n（好感度 +1，他捡漏了）"), Reported * 100.f, Earned);
        }
        else if (bCaught)
        {
            S.FenceFavor = FMath::Clamp(S.FenceFavor - 5, 0, 100);
            Verdict = FString::Printf(TEXT("「你小子拿这玩意儿糊弄我？」\n\n他当场砸开看了一眼。\n真实含金量 %.0f%%，按这个给你 %d 币。\n（好感度 -5）"), Real * 100.f, Earned);
        }
        else
        {
            Verdict = FString::Printf(TEXT("「……嗯，成色跟你说的一样。」\n\n他过了秤，按 %.0f%% 算，给你 %d 币。"), Reported * 100.f, Earned);
        }
        S.Cash += Earned;
        S.Bag.RemoveAt(BagIndex);
        return Success(Verdict, bCaught ? FString::Printf(TEXT("卖%s时报高含金量，被黑商识破"), *ItemName)
            : FString::Printf(TEXT("把%s卖给黑商，+%d 币"), *ItemName, Earned));
    }
}

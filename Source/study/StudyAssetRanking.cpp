#include "StudyAssetRanking.h"
#include "studyGameState.h"
#include "studyGameInstance.h"
#include "studyMultiplayerPlayerState.h"

TArray<FStudyFinalStanding> StudyAssetRanking::BuildMultiplayerStandings(const AstudyGameState* GS)
{
	TArray<FStudyFinalStanding> Rows;
	if (!GS) { return Rows; }
	TSet<int32> Seen;
	for (const APlayerState* State : GS->PlayerArray)
	{
		const AstudyMultiplayerPlayerState* PS = Cast<AstudyMultiplayerPlayerState>(State);
		if (!PS || !PS->IsAlive() || PS->GetSlotIndex() < 0 || PS->GetSlotIndex() >= AstudyGameState::MaxPlayers
			|| Seen.Contains(PS->GetSlotIndex())) { continue; }
		const int32 Seat = PS->GetSlotIndex();
		Seen.Add(Seat);
		const FString Name = PS->GetPlayerName().IsEmpty() ? FString::Printf(TEXT("玩家%d"), Seat + 1) : PS->GetPlayerName();
		FStudyFinalStanding& Row = Rows.Add_GetRef(MakeStanding(Seat, Name, PS->Cash, PS->GoldGrams,
			PS->StashedGoldGrams, PS->CarriedGoldGrams, UstudyGameInstance::SumCraftValue(PS->HandicraftBag),
			PS->TotalLoanBalance(), GS->GetFencePricePerGram(PS->FenceFavor)));
		Row.bConnected = PS->bConnectedToRoom;
	}
	SortAndRank(Rows);
	return Rows;
}

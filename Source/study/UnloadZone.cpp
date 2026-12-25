// Fill out your copyright notice in the Description page of Project Settings.


#include "UnloadZone.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Kismet/GameplayStatics.h"
#include "studyCharacter.h"
#include "studyGameInstance.h"
#include "studyMultiplayerPlayerState.h"
#include "studyPlayerController.h"
#include "studyMultiplayerGameMode.h"
#include "Engine/World.h"

AUnloadZone::AUnloadZone()
{
	PrimaryActorTick.bCanEverTick = false;

	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
	SetRootComponent(Trigger);

	Trigger->SetBoxExtent(FVector(150.f, 150.f, 100.f));

	// 触发体：只跟 Pawn 做 Overlap，不挡路
	Trigger->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Trigger->SetCollisionObjectType(ECC_WorldDynamic);
	Trigger->SetCollisionResponseToAllChannels(ECR_Ignore);
	Trigger->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	Trigger->SetGenerateOverlapEvents(true);

	Marker = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Marker"));
	Marker->SetupAttachment(Trigger);
	Marker->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Marker->SetGenerateOverlapEvents(false);
}

void AUnloadZone::BeginPlay()
{
	Super::BeginPlay();

	if (Trigger)
	{
		Trigger->OnComponentBeginOverlap.AddDynamic(this, &AUnloadZone::OnTriggerBeginOverlap);
	}
}

void AUnloadZone::OnTriggerBeginOverlap(UPrimitiveComponent* /*OverlappedComp*/, AActor* OtherActor,
	UPrimitiveComponent* /*OtherComp*/, int32 /*OtherBodyIndex*/, bool /*bFromSweep*/, const FHitResult& /*SweepResult*/)
{
	TryUnloadCharacter(Cast<AstudyCharacter>(OtherActor));
}

bool AUnloadZone::TryUnloadCharacter(AstudyCharacter* Character)
{
	if (!Character || IsHidden() || !GetActorEnableCollision() || !Trigger
		|| !Trigger->IsCollisionEnabled() || !Trigger->IsOverlappingActor(Character)) { return false; }
	if (GetNetMode() != NM_Standalone)
	{
		const AstudyMultiplayerPlayerState* PS = Character->GetPlayerState<AstudyMultiplayerPlayerState>();
		if (Character->HasAuthority() && PS && PS->IsInMine() == bStashOnly)
		{
			if (AstudyMultiplayerGameMode* GM = GetWorld()->GetAuthGameMode<AstudyMultiplayerGameMode>())
			{
				return GM->HandleUnloadRequest(Cast<APlayerController>(Character->GetController()));
			}
		}
		return false;
	}
	UstudyGameInstance* GI = Cast<UstudyGameInstance>(UGameplayStatics::GetGameInstance(this));
	if (!GI || (Character->GetCarriedWeightKg() <= 0.f && Character->GetCarriedGoldGrams() <= 0.f)) { return false; }
	const float Delivered = Character->UnloadAll();
	if (Delivered <= 0.f) { return true; }
	if (bStashOnly)
	{
		GI->StashedGoldGrams += Delivered;
		UE_LOG(LogTemp, Log, TEXT("[Stash] 暂存 +%.1f g，累计 %.1f g（回营地后结算）"), Delivered, GI->StashedGoldGrams);
	}
	else
	{
		GI->GoldGrams += Delivered;
		GI->UnloadCount++;
		UE_LOG(LogTemp, Log, TEXT("[Bag] 营地卸货：+%.1f g，可售金重 %.1f g，累计卸货 %d 趟"), Delivered, GI->GoldGrams, GI->UnloadCount);
	}
	return true;
}

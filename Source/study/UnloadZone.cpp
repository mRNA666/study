// Fill out your copyright notice in the Description page of Project Settings.


#include "UnloadZone.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Kismet/GameplayStatics.h"
#include "studyCharacter.h"
#include "studyGameInstance.h"
#include "studyMultiplayerPlayerState.h"
#include "studyPlayerController.h"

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
	AstudyCharacter* Character = Cast<AstudyCharacter>(OtherActor);
	if (!Character)
	{
		return;
	}

	// M2 矿洞卸货区（暂存点）：只有拥有者客户端发请求，由服务器把携带金转入个人暂存，回营后并入仓库。
	if (const AstudyMultiplayerPlayerState* M2PS = Character->GetPlayerState<AstudyMultiplayerPlayerState>())
	{
		if (!Character->IsLocallyControlled())
		{
			return;
		}
		if (M2PS->CarriedWeightKg > 0.01f || M2PS->CarriedGoldGrams > 0.01f)
		{
			if (AstudyPlayerController* StudyPC = Cast<AstudyPlayerController>(Character->GetController()))
			{
				UE_LOG(LogTemp, Log, TEXT("[M2Gold] 进入%s卸货区：发 RequestUnload（矿洞内进暂存，回营后入库存）"),
					M2PS->IsInMine() ? TEXT("矿洞") : TEXT("营地"));
				StudyPC->RequestUnload();
			}
		}
		return;
	}

	// 背包是空的：不重复处理（也避免刷日志）
	if (Character->GetCarriedWeightKg() <= 0.f)
	{
		return;
	}

	// 清空背包并拿到这次交回的黄金克数
	const float Delivered = Character->UnloadAll();
	if (Delivered <= 0.f)
	{
		return;
	}

	UstudyGameInstance* GI = Cast<UstudyGameInstance>(UGameplayStatics::GetGameInstance(this));
	if (!GI)
	{
		return;
	}

	// 单机版：真值在 GameInstance 里。M2 联机版必须改走各自 PlayerState 的服务器权威入口，
	// 不能再把一个人的收益写到共享 GameState。
	if (bStashOnly)
	{
		// 矿洞里的暂存点：先存进 GameInstance，等玩家回到营地才一次性结算。
		// 切关卡会销毁 GameState，所以必须存到 GameInstance 才活得下来。
		GI->StashedGoldGrams += Delivered;
		UE_LOG(LogTemp, Log, TEXT("[Stash] 暂存 +%.1f g，累计 %.1f g（回营地后结算）"),
			Delivered, GI->StashedGoldGrams);
		return;
	}

	// 营地卸货：进入玩家可出售的金重，并记一次卸货。
	GI->GoldGrams += Delivered;
	GI->UnloadCount++;
	UE_LOG(LogTemp, Log, TEXT("[Bag] 营地卸货：+%.1f g，可售金重 %.1f g，累计卸货 %d 趟"),
		Delivered, GI->GoldGrams, GI->UnloadCount);
}

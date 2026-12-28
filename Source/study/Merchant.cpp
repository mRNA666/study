// Fill out your copyright notice in the Description page of Project Settings.


#include "Merchant.h"
#include "StudyFoley.h"
#include "studyCharacter.h"
#include "studyGameInstance.h"
#include "StudyRun.h"
#include "studyGameState.h"
#include "studyGameMode.h"
#include "StudySounds.h"
#include "StudyMerchantDialog.h"
#include "StudyEconomy.h"
#include "RouletteTable.h"
#include "EngineUtils.h"
#include "studyPlayerController.h"
#include "StudyMineLevel.h"
#include "BagHUD.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/StaticMesh.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/AnimSequence.h"
#include "UObject/ConstructorHelpers.h"
#include "Kismet/GameplayStatics.h"
#include "TimerManager.h"

AMerchant::AMerchant()
{
	// 默认不 tick；只有配了 MinDay 的（比如正规买家）才需要每帧检查日子
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;

	// 【B 方案】身体不依赖任何项目内模型，只用引擎自带的圆柱 ——
	// 这样别人 clone 下来就能看见商人。原来引用的是
	// /Game/Characters/Mannequins/.../SKM_Manny_Simple，而 Content/Characters 在 .gitignore 里，
	// 仓库里没有那个网格 → clone 后 ConstructorHelpers 失败，商人变成一个看不见的空 actor。
	//
	// 结构：SceneRoot 在脚下（actor 原点 = 地面），圆柱子组件抬 90cm 当身体。
	USceneComponent* SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(SceneRoot);

	// 注意：成员名必须叫 BodyMesh 而不是 Body —— 很多函数里有局部变量 FString Body（对话正文），
	// 叫 Body 会撞名字（C4458 变量遮蔽），而且读代码时容易看错。
	BodyMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	BodyMesh->SetupAttachment(SceneRoot);
	BodyMesh->SetRelativeLocation(FVector(0.f, 0.f, 90.f));		// 100cm 高的圆柱，中心抬到 90
	BodyMesh->SetRelativeScale3D(FVector(0.3f, 0.3f, 1.8f));	// → 直径 60 × 高 180，人形比例

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderMesh(
		TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));

	if (CylinderMesh.Succeeded())
	{
		BodyMesh->SetStaticMesh(CylinderMesh.Object);
	}

	// 挡路用：玩家不能从商人身体里穿过去
	BodyMesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	BodyMesh->SetCollisionResponseToAllChannels(ECR_Block);

	CampVisual = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("CampVisual"));
	CampVisual->SetupAttachment(SceneRoot);
	CampVisual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	CampVisual->SetGenerateOverlapEvents(false);
	CampVisual->SetVisibility(false);
	CampVisual->SetAnimationMode(EAnimationMode::AnimationSingleNode);

	CampFocusVolume = CreateDefaultSubobject<UBoxComponent>(TEXT("CampFocusVolume"));
	CampFocusVolume->SetupAttachment(SceneRoot);
	CampFocusVolume->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	CampFocusVolume->SetGenerateOverlapEvents(false);
	CampFocusVolume->SetCollisionResponseToAllChannels(ECR_Ignore);
	CampFocusVolume->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	CampFocusVolume->SetCanEverAffectNavigation(false);
	CampFocusVolume->SetHiddenInGame(true);
}

namespace
{
	const TCHAR* CampRole(EMerchantKind Kind)
	{
		switch (Kind)
		{
		case EMerchantKind::BuyMineRight: return TEXT("MineForeman");
		case EMerchantKind::SellGold: return TEXT("GoldBroker");
		case EMerchantKind::LegitBuyer: return TEXT("LicensedBuyer");
		case EMerchantKind::Appraiser: return TEXT("AntiqueAppraiser");
		case EMerchantKind::Banker: return TEXT("CampEnforcer");
		case EMerchantKind::Blacksmith: return TEXT("Blacksmith");
		default: return nullptr;
		}
	}

	template<typename T>
	T* LoadCampAsset(const TCHAR* Role, const FString& Asset)
	{
		return LoadObject<T>(nullptr, *FString::Printf(TEXT("/Game/MineCamp/NPC/%s/%s.%s"), Role, *Asset, *Asset));
	}
}

bool AMerchant::HasCampAppearance() const
{
	return CampVisual && CampVisual->GetSkeletalMeshAsset() && CampInteract;
}

void AMerchant::RefreshCampAppearance()
{
	if (!CampVisual || !BodyMesh || !CampFocusVolume)
	{
		return;
	}
	const TCHAR* AssetRole = CampRole(Kind);
	USkeletalMesh* Mesh = AssetRole ? LoadCampAsset<USkeletalMesh>(AssetRole, FString(TEXT("SK_")) + AssetRole) : nullptr;
	CampIdle = Mesh ? LoadCampAsset<UAnimSequence>(AssetRole, FString(TEXT("AN_")) + AssetRole + TEXT("_Idle")) : nullptr;
	CampInteract = Mesh ? LoadCampAsset<UAnimSequence>(AssetRole, FString(TEXT("AN_")) + AssetRole + TEXT("_Interact")) : nullptr;
	// If content is absent, retain the original collider/visible placeholder.
	BodyMesh->SetVisibility(!Mesh && !bHideBody);
	CampVisual->SetSkeletalMeshAsset(Mesh);
	// Existing Camp actors were scaled to stretch their old cylinders. Do not
	// inherit that non-uniform scale on the authored character or collider.
	CampVisual->SetAbsolute(false, false, true);
	CampVisual->SetWorldScale3D(FVector::OneVector);
	CampFocusVolume->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	if (IsBankManager())
	{
		// The banker's sculpt is the level-authored BodyMesh, with the same aim target as other merchants.
		CampFocusVolume->SetRelativeLocation(FVector(0, 0, 97));
		CampFocusVolume->SetBoxExtent(FVector(49, 49, 97));
		CampFocusVolume->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	}
	else if (Mesh && BodyMesh->GetStaticMesh())
	{
		const FBoxSphereBounds VisualBounds = Mesh->GetBounds();
		const FVector ColliderExtent = BodyMesh->GetStaticMesh()->GetBounds().BoxExtent;
		const float ParentZ = FMath::Max(KINDA_SMALL_NUMBER, FMath::Abs(GetActorScale3D().Z));
		BodyMesh->SetAbsolute(false, false, true);
		BodyMesh->SetRelativeLocation(FVector(0.f, 0.f, VisualBounds.Origin.Z / ParentZ));
		BodyMesh->SetWorldScale3D(FVector(
			30.f / FMath::Max(1.f, ColliderExtent.X),
			30.f / FMath::Max(1.f, ColliderExtent.Y),
			VisualBounds.BoxExtent.Z / FMath::Max(1.f, ColliderExtent.Z)));

		// Cover the head and shoulders at a level aiming angle, including
		// shorter NPCs. This does not enlarge their movement collision.
		const double Bottom = FMath::Min(0.0, VisualBounds.Origin.Z - VisualBounds.BoxExtent.Z);
		const double Top = FMath::Max(195.0, VisualBounds.Origin.Z + VisualBounds.BoxExtent.Z + 12.0);
		const double Radius = FMath::Clamp(
			FMath::Max(VisualBounds.BoxExtent.X, VisualBounds.BoxExtent.Y) + 8.0, 38.0, 58.0);
		CampFocusVolume->SetAbsolute(false, false, true);
		CampFocusVolume->SetWorldScale3D(FVector::OneVector);
		CampFocusVolume->SetRelativeLocation(FVector(0.0, 0.0, (Top + Bottom) / (2.0 * ParentZ)));
		CampFocusVolume->SetBoxExtent(FVector(Radius, Radius, (Top - Bottom) / 2.0));
		CampFocusVolume->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	}
	CampVisual->SetRelativeRotation(FRotator(0.f, VisualYawOffset, 0.f));
	CampVisual->SetVisibility(Mesh != nullptr);
	ResumeCampIdle();
}

void AMerchant::ResumeCampIdle()
{
	if (CampVisual && CampIdle)
	{
		CampVisual->PlayAnimation(CampIdle, true);
	}
}

void AMerchant::PlayMerchantInteraction()
{
	if (!HasCampAppearance() || IsHidden() || !GetWorld()
		|| GetWorldTimerManager().IsTimerActive(CampInteractTimer))
	{
		return;
	}
	CampVisual->PlayAnimation(CampInteract, false);
	GetWorldTimerManager().SetTimer(CampInteractTimer, this, &AMerchant::ResumeCampIdle,
		FMath::Max(0.05f, CampInteract->GetPlayLength()), false);
}

void AMerchant::MulticastMerchantInteraction_Implementation()
{
	PlayMerchantInteraction();
}

void AMerchant::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	// 床不显示机器人：在编辑器里勾了 bHideBody 就立刻生效
	if (BodyMesh)
	{
		BodyMesh->SetVisibility(!bHideBody);
	}
	RefreshCampAppearance();

	// 黑社会：旧名字（商人 / 银行行长）自动换成新称呼；你自己起的名不会被覆盖
	if (Kind == EMerchantKind::Banker
		&& (DisplayName.Equals(TEXT("商人"))
			|| DisplayName.Equals(TEXT("银行行长"))
			|| DisplayName.IsEmpty()))
	{
		DisplayName = TEXT("黑社会");
	}
	if (IsBankManager() && (DisplayName.IsEmpty() || DisplayName == TEXT("商人"))) { DisplayName = TEXT("银行行长"); }
	if (Kind == EMerchantKind::Blacksmith && (DisplayName.IsEmpty() || DisplayName == TEXT("商人")))
	{
		DisplayName = TEXT("铁匠");
	}
}

void AMerchant::BeginPlay()
{
	Super::BeginPlay();
	RefreshCampAppearance();
	if (GetNetMode() != NM_Client && GetNetMode() != NM_Standalone && HasAuthority() && HasCampAppearance())
	{
		SetReplicates(true);
	}

	// 配了 MinDay 的 NPC（正规买家）需要每帧检查日子，见 UpdateDayGate 的注释
	if (MinDay > 0)
	{
		SetActorTickEnabled(true);
		UpdateDayGate();
	}
}

void AMerchant::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (MinDay > 0)
	{
		UpdateDayGate();
	}
}

void AMerchant::UpdateDayGate()
{
	// 为什么每帧算、而不是在 BeginPlay 里算一次：
	//   按 R 重开时，"把天数重置成 1"发生在 GameMode::BeginPlay 里，
	//   而关卡里各个 Actor 的 BeginPlay 顺序是不保证的 ——
	//   如果商人先跑，它看到的还是上一局的第 2 天，于是不会藏起来。
	//   每帧对一次就永远不会错。
	UstudyGameInstance* GI = GetRun(this);
	if (!GI)
	{
		return;
	}

	// M2 联机：正规买家的上班日由服务器复制的 GameState.DayIndex 决定，不能读旧单机 GI。
	int32 CurrentDay = GI->DayIndex;
	if (UWorld* World = GetWorld())
	{
		if (World->GetNetMode() != NM_Standalone)
		{
			if (const AstudyGameState* GS = World->GetGameState<AstudyGameState>())
			{
				CurrentDay = GS->GetDayIndex();
			}
		}
	}

	// 正规买家只做双数天（第 2/4/6/8/10/12 天）—— 除了对话里说"明天再来"，人也藏起来
	const bool bOddDay = (CurrentDay % 2) == 1;
	const bool bShouldHide = (CurrentDay < MinDay)
		|| (Kind == EMerchantKind::LegitBuyer && bOddDay);
	if (bShouldHide != IsHidden())
	{
		SetActorHiddenInGame(bShouldHide);
		SetActorEnableCollision(!bShouldHide);
	}
}

bool AMerchant::IsInRange(const AActor* Other) const
{
	if (!Other || IsHidden())
	{
		return false;
	}

	if (IsNpc())
	{
		const AstudyCharacter* Character = Cast<AstudyCharacter>(Other);
		return Character && Character->GetNearbyMerchant() == this;
	}

	// Beds and roulette tables retain their existing proximity interaction.
	return FVector::DistSquared(Other->GetActorLocation(), GetActorLocation())
		<= FMath::Square(InteractRadiusCm + 100.f);
}

bool AMerchant::Interact(AstudyCharacter* Character)
{
	if (!Character || !IsInRange(Character) || IsHidden())
	{
		return false;
	}

	OpenSharedDialogue(Character);
	return true;
}

void AMerchant::OpenSharedDialogue(AstudyCharacter* Character)
{
	if (!Character) { return; }
	PlayMerchantInteraction();
	Character->SetDialogMerchant(this);
	FailedMinePrice = 0;
	MineAwaitingConfirmation = INDEX_NONE;
	SellFlow = 0;
	PendingBrass = 0.f;

	// 每次重新搭话都从第一页、主菜单开始。
	// （不清 CraftFlow 的话：上次用 ESC 关掉卖货页，这次点他会直接跳进卖货列表。）
	ListScroll = 0;
	CraftFlow = 0;
	PendingCraftSell = INDEX_NONE;
	CraftCandidates.Reset();
	AppraiseCandidates.Reset();

	// 黑社会页面的进度也归零
	BankFlow = 0;
	BankWarning.Reset();

	ResetSharedDialogState();
	BuildDialog(Character);
	PlayOpeningFoley(Character);
}

void AMerchant::PlayOpeningFoley(AstudyCharacter* Character) const
{
	// Called at initial entry only, after the owning player actually has a dialog.
	// Merchant gesture multicasts, menu refreshes and other players do not play a second copy.
	if (!Character || !Character->IsLocallyControlled() || !Character->IsDialogOpen()
		|| IsHidden() || !IsInRange(Character))
	{
		return;
	}

	EStudyFoley Cue;
	switch (Kind)
	{
	case EMerchantKind::BuyMineRight: Cue = EStudyFoley::NpcForeman; break;
	case EMerchantKind::Blacksmith:   Cue = EStudyFoley::NpcSmith; break;
	case EMerchantKind::Appraiser:    Cue = EStudyFoley::NpcAppraiser; break;
	case EMerchantKind::LegitBuyer:   Cue = EStudyFoley::NpcBuyer; break;
	case EMerchantKind::SellGold:     Cue = EStudyFoley::NpcBroker; break;
	case EMerchantKind::BankManager:  Cue = EStudyFoley::NpcBank; break;
	case EMerchantKind::Banker:       Cue = EStudyFoley::NpcEnforcer; break;
	case EMerchantKind::MineGuide:    Cue = EStudyFoley::NpcGeneric; break;
	default: return; // A bed or roulette table isn't a person.
	}
	StudyFoley::PlayLocal(Character, Cue);
}

// ---------------- 对话内容 ----------------

namespace
{
	StudyEconomy::FView MerchantEconomyView(const AstudyCharacter* Character)
	{
		return StudyEconomy::Read(Character ? Cast<APlayerController>(Character->GetController()) : nullptr);
	}

	FString GoldVendorClosureReason(EMerchantKind Kind, const StudyEconomy::FView& View)
	{
		if (Kind != EMerchantKind::SellGold && Kind != EMerchantKind::LegitBuyer) { return FString(); }
		if (View.IsDayOver()) { return TEXT("今天太晚了，明天再来吧。"); }
		if (Kind == EMerchantKind::LegitBuyer)
		{
			if (View.DayIndex % 2 != 0) { return TEXT("「我今天不收货。明天再来吧。」\n\n（正规买家每两天来一趟）"); }
			if (View.bBuyerRejectedToday) { return TEXT("「刚才那一包我抽了样，你还是带回去吧。」\n\n（今天这个窗口对你不开了，等下一个窗口）"); }
			if (View.BuyerQuotaGrams < 0.5f) { return TEXT("「我的收购任务完成了，两天之后再来吧。」\n\n（这个窗口的额度已经卖满了 —— 其他人可能先动手了）"); }
		}
		return FString();
	}

	/** 一页摆几件（UI 一共 6 个按钮，最后一个固定留给「算了/离开」） */
	constexpr int32 GCraftListMax = 5;

	bool HasUnsettledSoloRoulette(UWorld* World)
	{
		if (!World || World->GetNetMode() != NM_Standalone) { return false; }
		for (TActorIterator<ARouletteTable> It(World); It; ++It)
		{
			if (It->IsSpinning()) { return true; }
		}
		return false;
	}

	/** 背包里还没鉴定过的下标（全部，翻页时再切片） */
	void CollectUnappraised(const TArray<FHandicraftItem>& Bag, TArray<int32>& Out)
	{
		Out.Reset();
		for (int32 i = 0; i < Bag.Num(); ++i)
		{
			if (!Bag[i].bAppraised)
			{
				Out.Add(Bag[i].ItemId);
			}
		}
	}

	/** 列表头那一行：「第 3–7 件 / 共 12 件」 */
	FString MakeRangeLine(int32 Scroll, int32 Shown, int32 Total)
	{
		if (Total <= Shown)
		{
			return FString();
		}

		return FString::Printf(TEXT("「第 %d–%d 件 / 共 %d 件」↑↓ 或滚轮翻页\n\n"),
			Scroll + 1, Scroll + Shown, Total);
	}
}

void AMerchant::BuildDialog(AstudyCharacter* Character)
{
	UstudyGameInstance* GI = GetRun(this);
	if (!GI || !Character)
	{
		return;
	}

	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (UsesSharedEconomyDialog() && !View.bValid) { return; }

	// 回到主菜单：第二行输入框（掺黄铜）一定收起来；子页面会自己再打开
	Character->SetDialogNumberEnabled2(0.f);

	// 必须在这里重新认领发起者：
	// 玩家点一次选项后，DialogChoose 会先 CloseDialog()（那一步把 DialogMerchant 清成了 nullptr），
	// 然后才回调 OnDialogOption → 里面可能又调 BuildDialog 重刷对话框。
	// 不重新认领的话，重刷出来的对话框是"没有主人"的，之后点任何选项都没反应。
	Character->SetDialogMerchant(this);

	if (Kind == EMerchantKind::Blacksmith)
	{
		Character->SetDialogNumberEnabled(0.f);
		const int32 Level = GI->MiningToolLevel;
		Character->OpenOptionDialog(DisplayName,
			StudyMerchantDialog::BlacksmithBody(Level),
			StudyMerchantDialog::BlacksmithOptions(Level));
		return;
	}

	// Market conditions may change between pages; a closed-window notice is never an actionable sale menu.
	bGoldVendorClosedPage = false;
	const FString ClosedReason = GoldVendorClosureReason(Kind, View);
	if (!ClosedReason.IsEmpty())
	{
		bGoldVendorClosedPage = true;
		SellFlow = 0;
		CraftFlow = 0;
		PendingCraftSell = INDEX_NONE;
		PendingBrass = 0.f;
		Character->SetDialogNumberEnabled(0.f);
		Character->OpenOptionDialog(DisplayName, ClosedReason, { TEXT("知道了") });
		return;
	}

	// 工艺品卖货列表（自己一套选项，不和其他商人的菜单混）
	if (CraftFlow != 0)
	{
		BuildCraftSellList(Character, CraftFlow == 2);
		return;
	}

	// ---- 听泉鉴宝 ----
	if (Kind == EMerchantKind::Appraiser)
	{
		Character->SetDialogNumberEnabled(0.f);

		const int32 FEE = StudyEconomy::AppraisalFee;

		if (View.Bag().Num() == 0)
		{
			AppraiseCandidates.Reset();
			Character->OpenOptionDialog(DisplayName, StudyMerchantDialog::EmptyAppraiser(), StudyMerchantDialog::Leave());
			return;
		}

		// 全部没鉴定的（翻页从这里切片）
		CollectUnappraised(View.Bag(), AppraiseCandidates);

		if (AppraiseCandidates.Num() == 0)
		{
			Character->OpenOptionDialog(DisplayName,
				TEXT("你这些我都看过了，我没什么可说的。"),
				{ TEXT("离开") });
			return;
		}

		if (View.Cash < FEE)
		{
			AppraiseCandidates.Reset(); // the only button says Leave; it is not an item
			Character->OpenOptionDialog(DisplayName,
				FString::Printf(TEXT("看一件 %d 币。你口袋里只有 %d 币，先去挣够钱再来。"), FEE, View.Cash),
				{ TEXT("离开") });
			return;
		}

		const int32 Total = AppraiseCandidates.Num();
		ListScroll = FMath::Clamp(ListScroll, 0, FMath::Max(0, Total - GCraftListMax));

		// 这一页摆哪几件（按钮序号 1..5 对应这一页的第 1..5 件）
		TArray<int32> Page;
		for (int32 n = ListScroll; n < Total && Page.Num() < GCraftListMax; ++n)
		{
			Page.Add(AppraiseCandidates[n]);
		}

		FString DlgBody = MakeRangeLine(ListScroll, Page.Num(), Total);
		DlgBody += FString::Printf(TEXT("拿一件给我瞧瞧。看一件 %d 币。\n\n"), FEE);

		TArray<FString> Options;
		for (int32 n = 0; n < Page.Num(); ++n)
		{
			const FHandicraftItem* Found = View.Bag().FindByPredicate([&Page, n](const FHandicraftItem& Item){ return Item.ItemId == Page[n]; });
			if (!Found) { continue; }
			const FHandicraftItem& It = *Found;
			DlgBody += FString::Printf(TEXT("%d. %s   标称 %.0f g   黑商报 %.0f%%\n"),
				n + 1, *UstudyGameInstance::GetCategoryName(It.Category), It.NominalGrams,
				It.DeclaredPurity * 100.f);
			Options.Add(FString::Printf(TEXT("鉴：%s（%.0f g，报 %.0f%%）"),
				*UstudyGameInstance::GetCategoryName(It.Category), It.NominalGrams,
				It.DeclaredPurity * 100.f));
		}
		Options.Add(TEXT("离开"));

		Character->OpenOptionDialog(DisplayName, DlgBody, Options);
		return;
	}

	// ---- 床：睡到下一天（晚上才用，所以不参与"太晚了"封锁） ----
	if (Kind == EMerchantKind::Bed)
	{
		Character->SetDialogNumberEnabled(0.f);

		const bool bLastDay = (GI->DayIndex >= UstudyGameInstance::TotalDays);

		TArray<FString> Options;
		Options.Add(bLastDay
			? TEXT("睡觉 —— 收工结算")
			: FString::Printf(TEXT("睡觉，进入第 %d 天"), GI->DayIndex + 1));
		Options.Add(TEXT("再等等"));

		Character->OpenOptionDialog(
			DisplayName,
			bLastDay
				? TEXT("今天是最后一天了，睡下去这一局就结束。")
				: FString::Printf(TEXT("第 %d 天要过去了，睡一觉天就亮了。"), GI->DayIndex),
			Options);
		return;
	}

	// ---- 20:00 之后，所有商人都收摊 ----
	if (UsesSharedEconomyDialog() ? View.IsDayOver() : GI->IsDayOver())
	{
		Character->SetDialogNumberEnabled(0.f);

		TArray<FString> Options;
		Options.Add(TEXT("知道了"));

		Character->OpenOptionDialog(DisplayName, TEXT("今天太晚了，明天再来吧。"), Options);
		return;
	}

	// ---- 黑社会：借钱 / 还钱 ----
	// （和别的 NPC 一样，就是 AMerchant + Kind，不用单独写类；在关卡里复制一个圆柱改 Kind 即可）
	if (Kind == EMerchantKind::Banker || IsBankManager())
	{
		BuildBankDialog(Character);
		return;
	}

	// ---- 正规买家：全额收，每两天开一次窗口 ----
	if (Kind == EMerchantKind::LegitBuyer)
	{
		SellFlow = 0;
		PendingBrass = 0.f;
		Character->SetDialogNumberEnabled(0.f);

		TArray<FString> Options;
		Options.Add(TEXT("卖黄金"));
		Options.Add(TEXT("卖工艺品"));
		Options.Add(TEXT("算了"));

		Character->OpenOptionDialog(DisplayName,
			FString::Printf(
				TEXT("正规价：100%%（不压价）\n本季还能收：%.1f g（四个人共用一个池子，先到先得）\n你手上有：%.1f g\n现金：%d 币\n\n他每次都抽检，掺了黄铜被抽到这一趟就白跑。"),
				View.BuyerQuotaGrams, View.GoldGrams, View.Cash),
			Options);
		return;
	}

	// ---- 矿洞向导 ----
	if (Kind == EMerchantKind::MineGuide)
	{
		Character->SetDialogNumberEnabled(0.f);

		FString GuideBody = TEXT("要提前上去吗？还是再挖一会儿。");
		if (bStashRevealed)
		{
			GuideBody += FString::Printf(TEXT("\n\n这里已经存放：%.1f g 黄金"), GI->StashedGoldGrams);
			GuideBody += TEXT("\n回到营地会自动结算。");
		}

		TArray<FString> Options;
		Options.Add(TEXT("我要提前返回营地"));
		Options.Add(TEXT("这里已经放了多少黄金？"));

		Character->OpenOptionDialog(DisplayName, GuideBody, Options);
		return;
	}

	// ---- 收黄金 ----
	if (Kind == EMerchantKind::SellGold)
	{
		SellFlow = 0;
		PendingBrass = 0.f;
		Character->SetDialogNumberEnabled(0.f);		// 主菜单不显示输入框，进「卖黄金」页才有

		TArray<FString> Options;
		Options.Add(TEXT("卖黄金"));
		Options.Add(TEXT("购买工艺品（看看柜台）"));
		Options.Add(TEXT("卖工艺品"));
		Options.Add(TEXT("算了"));

		Character->OpenOptionDialog(
			DisplayName,
			FString::Printf(
				TEXT("%s\n\n手上的金重：%.1f g\n他给你的价：%.0f 币/g\n好感度：%d\n%s\n现金：%d 币%s"),
				*View.GetFenceMoodLine(),
				View.GoldGrams, View.GetFencePricePerGram(), View.FenceFavor,
				*View.GetStrictnessHint(), View.Cash,
				View.GoldGrams < 0.05f ? TEXT("\n（身上没金子，先去矿里挖一趟）") : TEXT("")),
			Options);
		return;
	}

	// ---- 卖开采权（没有数字输入） ----
	Character->SetDialogNumberEnabled(0.f);
	const bool bSoldOut = (GI->RightsBoughtToday >= UstudyGameInstance::MaxMineRightsPerDay);

	TArray<FString> Options;
	if (bSoldOut)
	{
		Options.Add(TEXT("今天的开采权卖完了，明天再来"));
		Options.Add(TEXT("知道了"));
	}
	else
	{
		Options = StudyMerchantDialog::MineOptions();
	}

	// 钱不够的提示写在正文最前面，一眼能看到
	FString BuyBody;
	if (FailedMinePrice > GI->Cash)
	{
		BuyBody = FString::Printf(TEXT("现金不足，还差 %d 币。\n\n"), FailedMinePrice - GI->Cash);
	}

	BuyBody += StudyMerchantDialog::MineBody(GI->Cash, GI->RightsBoughtToday, UstudyGameInstance::MaxMineRightsPerDay);

	Character->OpenOptionDialog(DisplayName, BuyBody, Options);
}

void AMerchant::OnDialogOption(AstudyCharacter* Character, int32 Index)
{
	UstudyGameInstance* GI = GetRun(this);
	if (!GI || !Character)
	{
		return;
	}

	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (UsesSharedEconomyDialog() && !View.bValid) { return; }

	if (Kind == EMerchantKind::Blacksmith)
	{
		if (GetNetMode() == NM_Standalone && Index == 0 && GI->MiningToolLevel < StudyRules::MaxMiningToolLevel)
		{
			const int32 Cost = StudyRules::MiningToolUpgradeCost(GI->MiningToolLevel);
			if (Cost <= 0) { return; }
			if (GI->Cash < Cost)
			{
				ShowResult(Character, FString::Printf(TEXT("升级需要 %d 币，你还差 %d 币。"), Cost, Cost - GI->Cash));
				return;
			}
			GI->Cash -= Cost;
			const int32 Level = ++GI->MiningToolLevel;
			ShowResult(Character, TEXT("升级完成：") + StudyMerchantDialog::MiningToolStatus(Level));
		}
		return;
	}

	const FString ClosedReason = GoldVendorClosureReason(Kind, View);
	if (bGoldVendorClosedPage || !ClosedReason.IsEmpty())
	{
		const bool bWasNotice = bGoldVendorClosedPage;
		bGoldVendorClosedPage = false;
		SellFlow = 0;
		CraftFlow = 0;
		PendingCraftSell = INDEX_NONE;
		if (!bWasNotice && !ClosedReason.IsEmpty()) { ShowResult(Character, ClosedReason); }
		return;
	}

	// 黑社会：自己一套页面（贷款 / 还款）
	if (Kind == EMerchantKind::Banker || IsBankManager())
	{
		if (GI->IsDayOver())
		{
			if (BankFlow != 0) { ShowResult(Character, TEXT("贷款和还款已收工，明天再来吧。")); }
			BankFlow = 0;
			return;
		}
		HandleBankOption(Character, Index);
		return;
	}

	if (CraftFlow != 0)
	{
		HandleCraftSellOption(Character, Index);
		return;
	}

	// ---- 卖黄金的三级页面 ----
	if (SellFlow == 1)		// 入口页：老老实实卖 / 掺点黄铜卖 / 上一步
	{
		if (Index == 0) { BuildHonestSellPage(Character); return; }
		if (Index == 1) { BuildAdulteratedSellPage(Character); return; }

		SellFlow = 0;
		BuildDialog(Character);		// 上一步
		return;
	}

	if (SellFlow == 2)		// 老实卖页：卖出全部 / 上一步
	{
		if (Index == 0)
		{
			SettleGoldSale(Character, View.GoldGrams, 0.f, Kind == EMerchantKind::LegitBuyer);
			return;
		}

		OpenGoldSellPage(Character);
		return;
	}

	if (SellFlow == 3)		// 掺着卖页：就这么卖 / 上一步
	{
		if (Index == 0)
		{
			if (!bSellGramsFilled || !bBrassFilled)
			{
				ShowResult(Character, TEXT("两行都要填：先填卖多少克黄金，再填掺多少克黄铜。"));
				return;
			}

			SettleGoldSale(Character, PendingSellGrams, PendingBrass, Kind == EMerchantKind::LegitBuyer);
			return;
		}

		OpenGoldSellPage(Character);
		return;
	}

	// ---- 听泉鉴宝 ----
	if (Kind == EMerchantKind::Appraiser)
	{
		const int32 Slot = ListScroll + Index;
		if (Index < 0 || Index >= GCraftListMax || !AppraiseCandidates.IsValidIndex(Slot))
		{
			Character->CloseDialog();
			return;
		}
		SubmitSharedTrade(Character, EStudyTradeAction::AppraiseCraft, 0.f, 0.f, AppraiseCandidates[Slot]);
		return;
	}

	if (Kind == EMerchantKind::Bed)
	{
		if (Index == 0)
		{
			// A map change would destroy the physical roulette actor and lose its paid stake.
			if (HasUnsettledSoloRoulette(GetWorld()))
			{
				ShowResult(Character, TEXT("轮盘还有一注没结算，等轮子停稳再休息吧。"));
				return;
			}
			// 先黑屏 1.5 秒，再真的睡/结算 —— 给玩家一个"时间过去了"的感觉
			if (Character->IsLocallyControlled())
			{
				StudyFoley::PlayLocal(Character, EStudyFoley::BedSettle);
			}
			Character->ShowTransition(TEXT("睡觉中 zzzzz"), 1.5f);

			FTimerHandle SleepHandle;
			GetWorldTimerManager().SetTimer(SleepHandle,
				FTimerDelegate::CreateWeakLambda(this, [this]()
				{
					UstudyGameInstance* Run = GetRun(this);
					if (!Run)
					{
						return;
					}

					// 最后一天：睡觉 = 收工结算，不进第 3 天
					if (Run->DayIndex >= UstudyGameInstance::TotalDays)
					{
						if (AstudyGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AstudyGameMode>() : nullptr)
						{
							UE_LOG(LogTemp, Log, TEXT("[Merchant] 最后一天睡觉 → 结算"));
							GM->ForceSettle();
						}
						return;
					}

					Run->SleepToNextDay();
					UE_LOG(LogTemp, Log, TEXT("[Merchant] 睡到第 %d 天"), Run->DayIndex);
					UGameplayStatics::OpenLevel(this, FName(TEXT("Camp")));
				}),
				1.5f, false);
		}
		return;
	}

	// ---- 正规买家 ----
	if (Kind == EMerchantKind::LegitBuyer)
	{
		if (Index == 1)
		{
			CraftFlow = 2;
			BuildDialog(Character);
			return;
		}
		if (Index == 0)
		{
			OpenGoldSellPage(Character);
		}
		return;
	}

	// 20:00 之后所有对话只有"知道了"，点了不做任何事
	if (UsesSharedEconomyDialog() ? View.IsDayOver() : GI->IsDayOver())
	{
		return;
	}

	// ---- 矿洞向导 ----
	if (Kind == EMerchantKind::MineGuide)
	{
		if (Index == 0)
		{
			// 提前返回营地：清掉开采倒计时，免得刚回去又被强制传送
			GI->MineTimeLeft = 0.f;
			GI->MineStopClockMinutes = 0.f;

			UE_LOG(LogTemp, Log, TEXT("[Merchant] %s：提前返回营地"), *DisplayName);

			// 先黑屏 1.5 秒再传送
			Character->ShowTransition(TEXT("返回营地......"), 1.5f);

			FTimerHandle TravelHandle;
			GetWorldTimerManager().SetTimer(TravelHandle,
				FTimerDelegate::CreateWeakLambda(this, [this]()
				{
					// 走之前把背包里没交的黄金一起带走
					UstudyGameInstance::CollectCarriedGoldFromPlayers(GetWorld());
					UGameplayStatics::OpenLevel(this, FName(TEXT("Camp")));
				}),
				1.5f, false);
		}
		else if (Index == 1)
		{
			bStashRevealed = true;
			BuildDialog(Character);
		}
		return;
	}

	// ---- 收黄金 ----
	if (Kind == EMerchantKind::SellGold)
	{
		if (Index == 1)
		{
			// 先关对话框（它会把输入模式设回 GameOnly），再开面板
			Character->CloseDialog();
			if (APlayerController* PC = Cast<APlayerController>(Character->GetController()))
			{
				if (ABagHUD* HUD = Cast<ABagHUD>(PC->GetHUD()))
				{
					HUD->OpenShelf(this);
				}
			}
			return;
		}
		if (Index == 2)
		{
			CraftFlow = 1;
			BuildDialog(Character);
			return;
		}
		if (Index != 0)
		{
			return;
		}
		if (Index == 0)
		{
			// 进「卖黄金」页：先填掺多少黄铜，再确认
			OpenGoldSellPage(Character);
		}
		return;
	}

	// ---- 卖开采权 ----
	int32 MineIndex = Index;
	const bool bConfirming = MineAwaitingConfirmation != INDEX_NONE;
	if (bConfirming)
	{
		MineIndex = MineAwaitingConfirmation;
		MineAwaitingConfirmation = INDEX_NONE;
		if (Index != 0) { return; } // Leave: no purchase, quota use or travel.
	}
	if (!StudyMineLevel::IsValidMineIndex(MineIndex))
	{
		return;
	}

	if (GI->RightsBoughtToday >= UstudyGameInstance::MaxMineRightsPerDay)
	{
		UE_LOG(LogTemp, Log, TEXT("[Merchant] %s：今天的开采权已经卖完了"), *DisplayName);
		return;
	}

	const int32 Gap = StudyMerchantDialog::MineTierGap(MineIndex, GI->MiningToolLevel);
	if (!bConfirming && Gap > 0)
	{
		MineAwaitingConfirmation = MineIndex;
		Character->OpenOptionDialog(DisplayName, StudyMerchantDialog::MineWarning(Gap), StudyMerchantDialog::MineConfirmOptions());
		Character->SetDialogMerchant(this);
		return;
	}

	if (HasUnsettledSoloRoulette(GetWorld()))
	{
		ShowResult(Character, TEXT("轮盘还有一注没结算，等轮子停稳再下矿吧。开采权尚未付款。"));
		return;
	}
	// 钱不够：标一下，让对话框弹提示
	if (!BuyMineRight(MineIndex))
	{
		FailedMinePrice = StudyMineLevel::MinePrice(MineIndex);
		BuildDialog(Character);
	}
}


// ==================== 工艺品交易 ====================

void AMerchant::BuildCraftSellList(AstudyCharacter* Character, bool bToLegit)
{
	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (!View.bValid || !Character)
	{
		return;
	}

	Character->SetDialogMerchant(this);
	Character->SetDialogNumberEnabled(0.f);

	CraftCandidates.Reset();

	if (View.Bag().Num() == 0)
	{
		// 必须用 ShowResult：它会把 DialogMerchant 摘掉。
		// 不摘的话点「知道了」会被当成又点了菜单第 0 项（卖黄金），
		// 于是刚说完"没有工艺品"，紧接着又弹一句"你身上没金子"。
		CraftFlow = 0;
		ShowResult(Character, TEXT("你身上一件工艺品都没有。\n\n先去黑市柜台上看看？"));
		return;
	}

	const int32 Total = View.Bag().Num();
	ListScroll = FMath::Clamp(ListScroll, 0, FMath::Max(0, Total - GCraftListMax));

	// 这一页摆哪几件（按背包顺序）
	for (int32 i = ListScroll; i < Total && CraftCandidates.Num() < GCraftListMax; ++i)
	{
		CraftCandidates.Add(View.Bag()[i].ItemId);
	}

	FString CraftBody = MakeRangeLine(ListScroll, CraftCandidates.Num(), Total);

	CraftBody += bToLegit
		? TEXT("他戴上眼镜，把东西翻过来看背面。\n「我这儿是要过秤验成色的，报虚的没用。」\n\n")
		: TEXT("「我这可是会验含量的，你小子不要骗我。」\n\n");

	TArray<FString> Options;
	for (int32 n = 0; n < CraftCandidates.Num(); ++n)
	{
		const FHandicraftItem* Found = View.Bag().FindByPredicate([this, n](const FHandicraftItem& Item){ return Item.ItemId == CraftCandidates[n]; });
		if (!Found) { continue; }
		const FHandicraftItem& It = *Found;
		CraftBody += FString::Printf(TEXT("%d. %s   标称 %.0f g   %s\n"),
			n + 1, *UstudyGameInstance::GetCategoryName(It.Category), It.NominalGrams,
			It.bAppraised
				? *FString::Printf(TEXT("真实 %.0f%%"), It.GetKnownPurity() * 100.f)
				: *FString::Printf(TEXT("黑商报 %.0f%%"), It.DeclaredPurity * 100.f));

		Options.Add(FString::Printf(TEXT("卖：%s（%.0f g）"),
			*UstudyGameInstance::GetCategoryName(It.Category), It.NominalGrams));
	}
	Options.Add(TEXT("算了"));

	Character->OpenOptionDialog(DisplayName, CraftBody, Options);
}

void AMerchant::HandleCraftSellOption(AstudyCharacter* Character, int32 Index)
{
	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (!View.bValid || !Character)
	{
		return;
	}

	if (!CraftCandidates.IsValidIndex(Index))
	{
		CraftFlow = 0;
		BuildDialog(Character);
		return;
	}

	const int32 ItemId = CraftCandidates[Index];
	const FHandicraftItem* SelectedItem = View.Bag().FindByPredicate([ItemId](const FHandicraftItem& Item){ return Item.ItemId == ItemId; });
	if (!SelectedItem)
	{
		CraftFlow = 0;
		BuildDialog(Character);
		return;
	}

	if (CraftFlow == 2)
	{
		SellHandicraftToLegit(Character, ItemId);
		return;
	}

	// 黑市：先让玩家自己报含金量
	PendingCraftSell = ItemId;
	CraftFlow = 0;
	Character->SetDialogNumberStyle(TEXT("卖"), TEXT("含量"), TEXT("%"));

	const FHandicraftItem& It = *SelectedItem;
	Character->OpenNumberDialog(
		DisplayName,
		FString::Printf(TEXT("%s，标称 %.0f g。\n\n你打算报多少含金量？（0-100）\n%s"),
			*UstudyGameInstance::GetCategoryName(It.Category), It.NominalGrams,
			It.bAppraised
				? *FString::Printf(TEXT("（你鉴定过：真实 %.0f%%）"), It.GetKnownPurity() * 100.f)
				: *FString::Printf(TEXT("（你只有黑商那句：%.0f%%）"), It.DeclaredPurity * 100.f)),
		TEXT("报个含金量（0-100）"),
		100.f);

	// 关键：DialogChoose 先 CloseDialog 把 DialogMerchant 清空了，
	// 这里必须重新认领，否则「确认卖出」时找不到商人，点了没反应。
	Character->SetDialogMerchant(this);
}

void AMerchant::OnDialogScroll(AstudyCharacter* Character, int32 Delta)
{
	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (!View.bValid || !Character || Delta == 0)
	{
		return;
	}

	// 现在看的是哪张列表？（只有这两张能翻页）
	int32 Total = 0;
	if (CraftFlow != 0)
	{
		Total = View.Bag().Num();
	}
	else if (Kind == EMerchantKind::Appraiser)
	{
		Total = AppraiseCandidates.Num();
	}
	else
	{
		return;	// 菜单 / 填数字 / 结算页：翻页没意义
	}

	const int32 MaxScroll = FMath::Max(0, Total - GCraftListMax);
	if (MaxScroll <= 0)
	{
		return;	// 一页就装得下
	}

	const int32 NewScroll = FMath::Clamp(ListScroll + Delta, 0, MaxScroll);
	if (NewScroll == ListScroll)
	{
		return;	// 已经顶到头了：不重刷，免得闪
	}

	ListScroll = NewScroll;
	BuildDialog(Character);
}

void AMerchant::SellHandicraftToFence(AstudyCharacter* Character, int32 ItemId, float Reported01)
{
	CraftFlow = 0;
	SubmitSharedTrade(Character, EStudyTradeAction::SellCraftToFence, Reported01, 0.f, ItemId);
}

void AMerchant::SellHandicraftToLegit(AstudyCharacter* Character, int32 ItemId)
{
	CraftFlow = 0;
	SubmitSharedTrade(Character, EStudyTradeAction::SellCraftToBuyer, 0.f, 0.f, ItemId);
}

void AMerchant::OnDialogNumber2(AstudyCharacter* Character, float Value)
{
	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (!View.bValid || !Character)
	{
		return;
	}

	const FString ClosedReason = GoldVendorClosureReason(Kind, View);
	if (!ClosedReason.IsEmpty())
	{
		SellFlow = 0;
		CraftFlow = 0;
		PendingCraftSell = INDEX_NONE;
		ShowResult(Character, ClosedReason);
		return;
	}

	// 掺着卖页：第二行 = 掺多少克黄铜（买不起就压到买得起的量并提示）
	if (SellFlow == 3)
	{
		const float MaxBrass = FMath::Min(View.Cash / static_cast<float>(StudyEconomy::BrassCostPerGram), View.GoldGrams * 2.f);
		float BrassValue = FMath::Max(Value, 0.f);

		if (BrassValue > MaxBrass + 0.01f)
		{
			SellWarning = FString::Printf(TEXT("这次最多可掺 %.1f g 黄铜（受现金和金重限制）"), MaxBrass);
			Character->SetDialogNumberPrefill(MaxBrass, true);
			BrassValue = MaxBrass;
		}

		PendingBrass = BrassValue;
		bBrassFilled = true;
		BuildAdulteratedSellPage(Character);
	}
}

void AMerchant::OnDialogNumber(AstudyCharacter* Character, float Value)
{
	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (!View.bValid)
	{
		return;
	}

	const FString ClosedReason = GoldVendorClosureReason(Kind, View);
	if (!ClosedReason.IsEmpty())
	{
		SellFlow = 0;
		CraftFlow = 0;
		PendingCraftSell = INDEX_NONE;
		ShowResult(Character, ClosedReason);
		return;
	}

	// 黑社会：这个数字是"借多少 / 还多少"
	if (Kind == EMerchantKind::Banker || IsBankManager())
	{
		HandleBankNumber(Character, Value);
		return;
	}

	// 老实卖页：填多少克就卖多少克，不掺
	if (SellFlow == 2)
	{
		if (Value > View.GoldGrams + 0.01f)
		{
			// 填超了：不给卖，提示一句，并把输入框改成最大值
			SellWarning = FString::Printf(TEXT("你哪有这么多黄金（手上只有 %.1f g）"), View.GoldGrams);
			Character->SetDialogNumberPrefill(View.GoldGrams, false);
			BuildHonestSellPage(Character);
			return;
		}

		SettleGoldSale(Character, FMath::Clamp(Value, 0.f, View.GoldGrams), 0.f,
			Kind == EMerchantKind::LegitBuyer);
		return;
	}

	// 掺着卖页：第一行 = 卖多少克黄金
	if (SellFlow == 3)
	{
		if (Value > View.GoldGrams + 0.01f)
		{
			SellWarning = FString::Printf(TEXT("你哪有这么多黄金（手上只有 %.1f g）"), View.GoldGrams);
			Character->SetDialogNumberPrefill(View.GoldGrams, false);
			BuildAdulteratedSellPage(Character);
			return;
		}

		PendingSellGrams = FMath::Clamp(Value, 0.f, View.GoldGrams);
		bSellGramsFilled = true;
		BuildAdulteratedSellPage(Character);
		return;
	}

	// 工艺品报价（0-100）
	if (PendingCraftSell >= 0)
	{
		if (Value <= 0.f)
		{
			return;
		}

		const int32 BagIndex = PendingCraftSell;
		PendingCraftSell = -1;
		SellHandicraftToFence(Character, BagIndex, FMath::Clamp(Value, 0.f, 100.f) / 100.f);
		return;
	}

	// All gold sales use the same validated settlement, including older numeric UI entries.
	if (Kind == EMerchantKind::SellGold || Kind == EMerchantKind::LegitBuyer)
	{
		SettleGoldSale(Character, Value, 0.f, Kind == EMerchantKind::LegitBuyer);
	}
}

// ==================== 卖黄金：掺假 ====================

void AMerchant::OpenGoldSellPage(AstudyCharacter* Character)
{
	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (!View.bValid || !Character)
	{
		return;
	}

	// 没金子就明说一句，不要静悄悄地把菜单重画一遍（那样看起来像"点了没反应"）
	if (View.GoldGrams < 0.05f)
	{
		SellFlow = 0;
		SellWarning.Reset();
		ShowResult(Character, TEXT("你身上没金子。\n\n先去矿里挖一趟再回来。"));
		return;
	}

	const bool bToLegit = (Kind == EMerchantKind::LegitBuyer);

	SellFlow = 1;
	PendingBrass = 0.f;
	PendingSellGrams = 0.f;
	bSellGramsFilled = false;
	bBrassFilled = false;
	SellWarning.Reset();

	Character->SetDialogNumberEnabled(0.f);
	Character->SetDialogNumberEnabled2(0.f);

	TArray<FString> Options;
	Options.Add(TEXT("老老实实卖"));
	Options.Add(TEXT("掺点黄铜卖"));
	Options.Add(TEXT("上一步"));

	FString Body = FString::Printf(TEXT("手上的金重：%.1f g\n"), View.GoldGrams);

	if (bToLegit)
	{
		Body += FString::Printf(
			TEXT("他按正规价 100%% 收，本季还剩 %.1f g 的额度。\n"
				 "他每次都抽检 —— 掺了黄铜被抽到，这一包退回来，今天这个窗口就没了。"),
			View.BuyerQuotaGrams);
	}
	else
	{
		Body += FString::Printf(
			TEXT("%s\n\n他给你的价：%.0f 币/g\n好感度 %d\n%s"),
			*View.GetFenceMoodLine(), View.GetFencePricePerGram(), View.FenceFavor, *View.GetStrictnessHint());
	}

	Body += FString::Printf(TEXT("\n\n黄铜 %d 币/g，按掺进去的克数现钱扣。"),
		UstudyGameInstance::BrassPricePerGram);

	Character->OpenOptionDialog(DisplayName, Body, Options);
	Character->SetDialogMerchant(this);
}

void AMerchant::BuildHonestSellPage(AstudyCharacter* Character)
{
	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (!View.bValid || !Character)
	{
		return;
	}

	const bool bToLegit = (Kind == EMerchantKind::LegitBuyer);
	const float Unit = bToLegit ? static_cast<float>(AstudyGameState::BasePricePerGram)
								: View.GetFencePricePerGram();

	SellFlow = 2;
	PendingBrass = 0.f;
	bSellGramsFilled = false;
	bBrassFilled = false;

	Character->SetDialogNumberStyle(TEXT("卖"), TEXT("克数"), TEXT("g"));
	Character->SetDialogNumberEnabled(View.GoldGrams);	// 第一行：卖多少 g
	Character->SetDialogNumberEnabled2(0.f);

	// 默认就填最大值：一次卖光是最常见的操作，玩家按一下确认就行
	Character->SetDialogNumberPrefill(View.GoldGrams, false);

	TArray<FString> Options;
	Options.Add(TEXT("卖出全部"));
	Options.Add(TEXT("上一步"));

	FString Body;
	if (!SellWarning.IsEmpty())
	{
		Body = FString::Printf(TEXT("⚠ %s\n\n"), *SellWarning);
		SellWarning.Reset();
	}

	Body += FString::Printf(
		TEXT("手上的金重：%.1f g\n单价：%.0f 币/g\n\n"
			 "上面那行填要卖多少克（已替你填成全部，改小就卖一部分）。\n不掺黄铜，一手交一手验。"),
		View.GoldGrams, Unit);

	Character->OpenOptionDialog(DisplayName, Body, Options);
	Character->SetDialogMerchant(this);
}

void AMerchant::BuildAdulteratedSellPage(AstudyCharacter* Character)
{
	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (!View.bValid || !Character)
	{
		return;
	}

	const bool bToLegit = (Kind == EMerchantKind::LegitBuyer);
	const float Unit = bToLegit ? static_cast<float>(AstudyGameState::BasePricePerGram)
								: View.GetFencePricePerGram();

	SellFlow = 3;

	// 第一行填"卖多少 g"，第二行填"掺多少 g"
	Character->SetDialogNumberStyle(TEXT("卖"), TEXT("克数"), TEXT("g"));
	Character->SetDialogNumberEnabled(View.GoldGrams);
	Character->SetDialogNumberEnabled2(FMath::Max(1.f, FMath::Min(View.GoldGrams * 2.f, View.Cash / static_cast<float>(StudyEconomy::BrassCostPerGram))));

	// 第一行默认填满（卖光最常见）；填过什么就回显什么
	Character->SetDialogNumberPrefill(bSellGramsFilled ? PendingSellGrams : View.GoldGrams, false);
	if (bBrassFilled)
	{
		Character->SetDialogNumberPrefill(PendingBrass, true);
	}

	TArray<FString> Options;
	Options.Add(TEXT("就这么卖"));
	Options.Add(TEXT("上一步"));

	const float SellG = bSellGramsFilled ? PendingSellGrams : 0.f;
	const float BrassG = bBrassFilled ? PendingBrass : 0.f;
	const float Declared = SellG + BrassG;
	const int32 BrassCost = FMath::RoundToInt(BrassG * UstudyGameInstance::BrassPricePerGram);
	const int32 Gain = FMath::RoundToInt(Declared * Unit) - FMath::RoundToInt(SellG * Unit);

	FString Body;
	if (!SellWarning.IsEmpty())
	{
		Body = FString::Printf(TEXT("⚠ %s\n\n"), *SellWarning);
		SellWarning.Reset();
	}

	Body += FString::Printf(
		TEXT("手上的金重：%.1f g\n单价：%.0f 币/g\n\n"
			 "① 第一行填要卖多少克：%s\n"
			 "② 第二行填掺多少克黄铜：%s\n\n"
			 "黄铜 %d 币/g，按掺入克数现钱扣。"),
		View.GoldGrams, Unit,
		bSellGramsFilled ? *FString::Printf(TEXT("%.1f g"), SellG) : TEXT("还没填"),
		bBrassFilled ? *FString::Printf(TEXT("%.1f g"), BrassG) : TEXT("还没填"),
		UstudyGameInstance::BrassPricePerGram);

	if (bSellGramsFilled && bBrassFilled)
	{
		Body += FString::Printf(
			TEXT("\n申报 %.1f g → 约多拿 %d 币（铜费 %d 币）"), Declared, Gain, BrassCost);

		if (BrassG > 0.01f)
		{
			Body += FString::Printf(TEXT("\n风险：%s"), *View.GetAdulterationHintEx(SellG, BrassG));
		}
	}
	else
	{
		Body += TEXT("\n两行都填了才能卖。");
	}

	Character->OpenOptionDialog(DisplayName, Body, Options);
	Character->SetDialogMerchant(this);
}

void AMerchant::ShowResult(AstudyCharacter* Character, const FString& Body)
{
	if (!Character)
	{
		return;
	}

	Character->SetDialogNumberEnabled(0.f);
	Character->SetDialogNumberEnabled2(0.f);
	Character->OpenOptionDialog(DisplayName, Body, { TEXT("知道了") });

	// 关键：结果页不挂商人。否则点「知道了」会被当成又点了菜单第 0 项
	Character->SetDialogMerchant(nullptr);
}

void AMerchant::SettleGoldSale(AstudyCharacter* Character, float SellGrams, float BrassGrams, bool bToLegit)
{
	SellFlow = 0;
	SellWarning.Reset();
	PendingBrass = 0.f;
	PendingSellGrams = 0.f;
	bSellGramsFilled = false;
	bBrassFilled = false;
	SubmitSharedTrade(Character, bToLegit ? EStudyTradeAction::SellGoldToBuyer : EStudyTradeAction::SellGold, SellGrams, BrassGrams);
}

void AMerchant::SubmitSharedTrade(AstudyCharacter* Character, EStudyTradeAction Action, float Amount, float Brass, int32 ItemId)
{
	if (!Character) { return; }
	AstudyPlayerController* PC = Cast<AstudyPlayerController>(Character->GetController());
	const StudyEconomy::FView View = MerchantEconomyView(Character);
	if (!PC || !View.bValid) { return; }
	if (View.bMultiplayer)
	{
		Character->CloseDialog();
		PC->RequestM2EconomyTrade(this, Action, Amount, Brass, ItemId, View.ShelfDay);
		return;
	}
	UstudyGameInstance* GI = GetRun(this);
	if (!GI) { return; }
	const StudyEconomy::FResult Outcome = StudyEconomy::Execute(StudyEconomy::ForSolo(*GI), Action, Amount, Brass,
		ItemId, GI->ShelfDay, TEXT("你"));
	if (Outcome.bSuccess)
	{
		if (!Outcome.Feed.IsEmpty()) { GI->PushFeed(TEXT("你") + Outcome.Feed); }
		UGameplayStatics::PlaySound2D(this, StudySounds::Cash(), 0.9f);
	}
	ShowResult(Character, Outcome.Body);
}

bool AMerchant::BuyMineRight(int32 MineIndex)
{
	UstudyGameInstance* GI = GetRun(this);
	if (!GI)
	{
		return false;
	}

	const int32 Price = StudyMineLevel::MinePrice(MineIndex);
	if (GI->Cash < Price)
	{
		UE_LOG(LogTemp, Log, TEXT("[Merchant] %s：金钱不够（要 %d，只有 %d）"), *DisplayName, Price, GI->Cash);
		return false;
	}

	GI->Cash -= Price;
	GI->RightsBoughtToday++;
	GI->MyTrips++;

	// 2D：柜台就在面前，不需要衰减定位
	UGameplayStatics::PlaySound2D(this, StudySounds::Cash(), 0.9f);

	EnterMine(MineIndex);

	const int32 StartH = FMath::FloorToInt(GI->ClockMinutes / 60.f);
	const int32 StartM = FMath::FloorToInt(GI->ClockMinutes) % 60;
	const int32 StopH = FMath::FloorToInt(GI->MineStopClockMinutes / 60.f);
	const int32 StopM = FMath::FloorToInt(GI->MineStopClockMinutes) % 60;

	UE_LOG(LogTemp, Log, TEXT("[Merchant] %s：开采权买到（今天第 %d/%d 次，花了 %d 币），%02d:%02d 采到 %02d:%02d"),
		*DisplayName, GI->RightsBoughtToday, UstudyGameInstance::MaxMineRightsPerDay, Price,
		StartH, StartM, StopH, StopM);

	return true;
}

void AMerchant::EnterMine(int32 MineIndex)
{
	UstudyGameInstance* GI = GetRun(this);
	if (!GI)
	{
		return;
	}

	// 一次开采 3 分钟（真实时间）。
	// 换算成游戏分钟必须跟着流速走：游戏分钟 = 真实秒 × (60 / RealSecondsPerGameHour)。
	// 写死 +180 只在"1 真实秒 = 1 游戏分钟"时才对，改流速就全错了。
	const float GameMinutesPerSecond = 60.f / FMath::Max(UstudyGameInstance::RealSecondsPerGameHour, 1.f);

	GI->MineTimeLeft = UstudyGameInstance::MineDurationSeconds;

	// 收工时间不能超过当天收工点（20:00）—— 否则会显示成"26:16"这种不存在的钟点
	GI->MineStopClockMinutes = FMath::Min(
		GI->ClockMinutes + UstudyGameInstance::MineDurationSeconds * GameMinutesPerSecond,
		UstudyGameInstance::DayEndMinutes);

	UGameplayStatics::OpenLevel(this, FName(StudyMineLevel::MapPackage(MineIndex)));
}

bool AMerchant::GoMineOnLoan(AstudyCharacter* Character)
{
	UstudyGameInstance* GI = GetRun(this);
	if (!GI)
	{
		return false;
	}

	if (!StudyRules::CanTakeEmergencyMineLoan(GI->Cash, GI->LoanBalance, MineRightPrice, GI->RightsBoughtToday, GI->IsDayOver()))
	{
		BankWarning = TEXT("现在不符合应急垫付条件。");
		BankFlow = 0;
		BuildBankDialog(Character);
		return false;
	}

	if (HasUnsettledSoloRoulette(GetWorld()))
	{
		BankFlow = 0;
		ShowResult(Character, TEXT("轮盘还有一注没结算，等轮子停稳再办理。现在没有增加欠款。"));
		return false;
	}

	// 这 4000 不走现金：等于他直接替你把这一趟开采权买了，钱记在账上。
	GI->LoanBalance += static_cast<float>(MineRightPrice);
	GI->RightsBoughtToday++;
	GI->MyTrips++;

	UE_LOG(LogTemp, Log, TEXT("[Bank] 黑社会垫了一趟开采权（%d 币记债）→ 欠款 %d，现金 %d"),
		MineRightPrice, GI->GetLoanOwed(), GI->Cash);
	GI->PushFeed(FString::Printf(TEXT("黑社会替你买了一趟开采权，欠款 +%d"), MineRightPrice));

	UGameplayStatics::PlaySound2D(this, StudySounds::Cash(), 0.9f);

	EnterMine(StudyMineLevel::SandstoneIndex);
	return true;
}

// ==================== 黑社会（放数） ====================
//
// 和别的 NPC 一样：AMerchant + Kind == Banker，在关卡里复制一个圆柱改 Kind 即可。
// 页面结构复用"卖黄金"那套两级页：一个选项页 + 一个行内数字输入行。
//   0 主菜单：没欠款 [贷款][离开]；有欠款 [贷款][还款][离开]
//   1 贷款页：数字行「借 ___ 币」+ [上一步]（填好点数字行上的「确认」）
//   2 还款页：显示未还金额，数字行「还 ___ 币」+ [全部还清][上一步]
// 数值（日息 / 额度上限 / 结算扣款）都在 UstudyGameInstance 里。

void AMerchant::BuildBankDialog(AstudyCharacter* Character)
{
	UstudyGameInstance* GI = GetRun(this);
	if (!GI || !Character)
	{
		return;
	}

	if (GI->IsDayOver())
	{
		BankFlow = 0;
		ShowResult(Character, TEXT("贷款和还款已收工，明天再来吧。"));
		return;
	}

	// DialogChoose 会先关对话（清掉 DialogMerchant）再回调，所以这里必须重新认领
	Character->SetDialogMerchant(this);
	Character->SetDialogNumberEnabled2(0.f);

	const StudyRules::FLoanTerms Terms = StudyRules::LoanTerms(IsBankManager());
	const int32 Rate = FMath::RoundToInt(Terms.DailyRate * 100.f);
	const FString Mult = FString::Printf(TEXT("%.2f"), 1.f + Terms.DailyRate);

	// ---------- 主菜单 ----------
	if (BankFlow == 0)
	{
		Character->SetDialogNumberEnabled(0.f);

		FString Body;
		if (!BankWarning.IsEmpty())
		{
			Body += FString::Printf(TEXT("⚠ %s\n\n"), *BankWarning);
			BankWarning.Reset();
		}

		Body += StudyMerchantDialog::BankBody(GI->Cash, GI->GetLoanOwed(IsBankManager()), Terms.Limit, GI->GetLoanRoom(IsBankManager()), Terms.DailyRate, GI->GetLoanDailyInterest(IsBankManager()));
		Body += TEXT("\n十二天到期还不清，结算的时候我直接从你的钱里扣。");
		Character->OpenOptionDialog(DisplayName, Body, StudyMerchantDialog::BankOptions(GI->HasLoan(IsBankManager())));
		return;
	}

	// ---------- 应急页：额度顶死 + 连一趟开采权都买不起 ----------
	// 玩家走到这一步是真的没路走了：不能借、不能挖、也没有货可卖。
	// 他不白给钱 —— 他替你买一趟开采权，钱直接记在账上，然后把你送下去。
	if (BankFlow == 3)
	{
		Character->SetDialogNumberEnabled(0.f);

		if (GI->RightsBoughtToday >= UstudyGameInstance::MaxMineRightsPerDay)
		{
			Character->OpenOptionDialog(DisplayName,
				TEXT("「今天的开采权你也用完了，我借给你也下不去。」\n\n"
					 "（明天再来找我，或者先去把身上的金卖了）"),
				{ TEXT("知道了") });
			return;
		}

		Character->OpenOptionDialog(DisplayName,
			StudyMerchantDialog::EmergencyMineLoanBody(GI->Cash, GI->GetLoanOwed(IsBankManager()), MineRightPrice, Terms.DailyRate),
			StudyMerchantDialog::EmergencyMineLoanOptions());
		return;
	}

	// ---------- 贷款页 ----------
	if (BankFlow == 1)
	{
		const int32 Room = GI->GetLoanRoom(IsBankManager());

		// 已经顶到额度了：别让玩家填一个注定失败的数，直接说清楚
		if (Room <= 0)
		{
			// 顶死额度 + 连一趟开采权都买不起 → 换成"我替你买一趟"的应急页
			if (!IsBankManager() && GI->Cash < MineRightPrice)
			{
				BankFlow = 3;
				BuildBankDialog(Character);
				return;
			}

			BankWarning = FString::Printf(TEXT("你已经欠了 %d 币，到额度上限了，先还上再说。"), GI->GetLoanOwed(IsBankManager()));
			BankFlow = 0;
			BuildBankDialog(Character);
			return;
		}

		Character->SetDialogNumberStyle(TEXT("借"), TEXT("金额"), TEXT("币"));
		Character->SetDialogNumberEnabled(static_cast<float>(Room));

		FString Body;
		if (!BankWarning.IsEmpty())
		{
			Body += FString::Printf(TEXT("⚠ %s\n\n"), *BankWarning);
			BankWarning.Reset();
		}

		Body += FString::Printf(
			TEXT("「借多少？」\n\n"
				 "现金：%d 币\n"
				 "已欠：%d 币\n"
				 "日息 %d%% —— 每天醒来欠款 ×%s\n"
				 "还能借：%d 币\n\n"
				 "填好金额后，点下面那行的「确认」。"),
			GI->Cash, GI->GetLoanOwed(IsBankManager()), Rate, *Mult, Room);

		Character->OpenOptionDialog(DisplayName, Body, { TEXT("上一步") });
		Character->SetDialogNumberPrefill(static_cast<float>(FMath::Min(1000, FMath::Max(Room, 1))));
		Character->SetDialogMerchant(this);
		return;
	}

	// ---------- 还款页 ----------
	Character->SetDialogNumberStyle(TEXT("还"), TEXT("金额"), TEXT("币"));

	const int32 Owed = GI->GetLoanOwed(IsBankManager());
	const int32 Payable = FMath::Min(GI->Cash, Owed);
	Character->SetDialogNumberEnabled(static_cast<float>(FMath::Max(Payable, 0)));

	FString Body;
	if (!BankWarning.IsEmpty())
	{
		Body += FString::Printf(TEXT("⚠ %s\n\n"), *BankWarning);
		BankWarning.Reset();
	}

	Body += FString::Printf(
		TEXT("「还多少？」\n\n"
			 "现金：%d 币\n"
			 "未还：%d 币\n"
			 "日息 %d%%（明天会 +%d）\n\n"
			 "填好金额点「确认」；也可以点「全部还清」一次结清。"),
		GI->Cash, Owed, Rate, GI->GetLoanDailyInterest(IsBankManager()));

	if (GI->Cash <= 0)
	{
		Body += TEXT("\n\n（你一分钱都没有，我可不做慈善。）");
	}

	TArray<FString> Options;
	Options.Add(TEXT("全部还清"));
	Options.Add(TEXT("上一步"));

	Character->OpenOptionDialog(DisplayName, Body, Options);
	Character->SetDialogNumberPrefill(static_cast<float>(FMath::Max(Payable, 0)));
	Character->SetDialogMerchant(this);
}

void AMerchant::HandleBankOption(AstudyCharacter* Character, int32 Index)
{
	UstudyGameInstance* GI = GetRun(this);
	if (!GI || !Character)
	{
		return;
	}

	// 应急页：[行，我去] [算了]
	if (BankFlow == 3)
	{
		if (Index == 0)
		{
			GoMineOnLoan(Character);
			return;
		}

		BankFlow = 0;
		BuildBankDialog(Character);
		return;
	}

	// 贷款页：只有「上一步」
	if (BankFlow == 1)
	{
		BankFlow = 0;
		BuildBankDialog(Character);
		return;
	}

	// 还款页：[全部还清] [上一步]
	if (BankFlow == 2)
	{
		if (Index == 0)
		{
			const int32 Pay = FMath::Min(GI->Cash, GI->GetLoanOwed(IsBankManager()));
			if (Pay > 0)
			{
				GI->RepayLoan(Pay, IsBankManager());
				UGameplayStatics::PlaySound2D(this, StudySounds::Cash(), 0.8f);
			}
			else
			{
				BankWarning = TEXT("你手上的现金不够还。");
			}
		}

		BankFlow = 0;
		BuildBankDialog(Character);
		return;
	}

	// 主菜单：[贷款] [还款] [离开]
	if (Index == 0)
	{
		BankFlow = 1;
		BuildBankDialog(Character);
		return;
	}

	if (GI->HasLoan(IsBankManager()) && Index == 1)
	{
		BankFlow = 2;
		BuildBankDialog(Character);
		return;
	}

	// 「离开」：DialogChoose 已经把对话关掉了
	BankFlow = 0;
}

void AMerchant::HandleBankNumber(AstudyCharacter* Character, float Value)
{
	UstudyGameInstance* GI = GetRun(this);
	if (!GI || !Character)
	{
		return;
	}

	if (GI->IsDayOver())
	{
		BankFlow = 0;
		ShowResult(Character, TEXT("贷款和还款已收工，本次没有扣款或记债。"));
		return;
	}
	const int32 Amount = FMath::RoundToInt(Value);

	// 贷款页：额度上限 = 欠款总额不许超过 LoanLimit
	if (BankFlow == 1)
	{
		if (Amount <= 0)
		{
			BankWarning = TEXT("借款金额得大于 0。");
		}
		else if (Amount > GI->GetLoanRoom(IsBankManager()))
		{
			BankWarning = FString::Printf(TEXT("最多还能借 %d 币。"), GI->GetLoanRoom(IsBankManager()));
		}
		else
		{
			if (GI->TakeLoan(Amount, IsBankManager()))
			{
				UGameplayStatics::PlaySound2D(this, StudySounds::Cash(), 0.8f);
				BankFlow = 0;
			}
			else { BankWarning = TEXT("借款金额超过当前可记账上限，本次未借款。"); }
		}

		BuildBankDialog(Character);
		return;
	}

	// 还款页：自动夹在"手上的现金"和"实际欠款"之间（填超了不报错，直接还满）
	if (BankFlow == 2)
	{
		const int32 Payable = FMath::Min(GI->Cash, GI->GetLoanOwed(IsBankManager()));

		if (Amount <= 0)
		{
			BankWarning = TEXT("还款金额得大于 0。");
		}
		else if (Payable <= 0)
		{
			BankWarning = TEXT("你手上的现金不够还。");
		}
		else
		{
			GI->RepayLoan(FMath::Min(Amount, Payable), IsBankManager());
			UGameplayStatics::PlaySound2D(this, StudySounds::Cash(), 0.8f);
			BankFlow = 0;
		}

		BuildBankDialog(Character);
		return;
	}

	// 主菜单不该走到这里
	BuildBankDialog(Character);
}

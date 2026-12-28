// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "studyMatchTypes.h"
#include "studyPlayerController.generated.h"

class UInputMappingContext;
class UUserWidget;
class ADropItem;
class AMerchant;
class AstudyCharacter;
class AstudyMultiplayerPlayerState;
struct FStreamableHandle;

/** M2 商人对话当前的客户端页面（仅 UI 状态，不是玩法真值）。 */
enum class EStudyM2DialogPage : uint8
{
	None,
	MerchantMain,
	MineConfirm,
	BankerBorrowAmount,
	BankerRepayAmount,
	BankerTransferRecipient,
	BankerTransferAmount,
	BankerTransferConfirm,
	BankerEmergencyMineConfirm
};

/**
 *  Simple first person Player Controller
 *  Manages the input mapping context.
 *  Overrides the Player Camera Manager class.
 */
UCLASS(abstract, config="Game")
class STUDY_API AstudyPlayerController : public APlayerController
{
	GENERATED_BODY()
	
public:

	/** Constructor */
	AstudyPlayerController();

	/** Local buttons on the immutable final ledger; never change the server's outcome. */
	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void ReturnToMainMenuFromSettlement();
	/** Explicitly confirmed leave from the in-game settings menu. */
	bool ReturnToMainMenuFromPause();
	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RestartSoloFromSettlement();

	/** M2：本端检查每日共享矿洞的矿块网格是否全部建好，全部就绪后向服务器上报。 */
	virtual void Tick(float DeltaSeconds) override;
	virtual void Destroyed() override;
	// Native automatic/console voice enable cannot bypass the room-scoped microphone mode.
	virtual void ToggleSpeaking(bool bInSpeaking) override;

	/** 服务器端查询：这名玩家是否已确认“当前版本”的矿洞网格/碰撞全部就绪。 */
	bool HasM2MineMeshReadyForRevision(int32 Revision, int32 MineIndex) const
	{
		return Revision > 0 && M2MineReadyRevision == Revision && M2ReadyMineIndex == MineIndex;
	}
	void ClearM2MineReady() { M2MineReadyRevision = 0; }
	bool IsM2MineEntryLoading() const;
	float GetM2MineEntryProgress(int32 Revision) const;

	UFUNCTION(Client, Reliable)
	void ClientSetM2MineEntryPending(bool bPending, bool bEnteredMine, int32 MineIndex);

	// Opaque reconnect credentials are exchanged only on their owning connection, never in URLs.
	UFUNCTION(Client, Reliable)
	void ClientM2ReconnectAccepted(FGuid Credential);
	UFUNCTION(Client, Reliable)
	void ClientM2RequestReconnectProof();
	UFUNCTION(Server, Reliable)
	void ServerM2ReconnectProof(FGuid Credential);
	UFUNCTION(Client, Reliable)
	void ClientM2ReconnectRejected(const FString& Reason);

	// ---------------- M2：客户端请求入口（服务器权威） ----------------

	/**
	 * UI / 蓝图 / 控制台调用：请求把自己的准备状态设为 bWantsReady。
	 * 这里只发 Server RPC，不在本地改 PlayerState；客户端看到的 bReady 永远是服务器复制的值。
	 */
	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RequestSetReady(bool bWantsReady);

	/**
	 * UI / 蓝图 / 控制台调用：bEnterMine=true 请求下矿，false 请求提前回营地。
	 * 只发 Server RPC；传送、扣费、次数、会话时间都以服务器校验和复制为准。
	 */
	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RequestMineAction(bool bEnterMine, int32 MineIndex = 0);

	/** UI / 蓝图 / 控制台：请求在营地把背上的石头卸下（服务器校验并转入库存黄金）。 */
	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RequestUnload();

	/** UI / 蓝图 / 控制台：请求在营地按当前黑市行情卖出全部库存黄金。 */
	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RequestSellAllGold();

	/** UI / 蓝图 / 控制台：请求在营地按金额与颜色下注一次轮盘（服务器校验金额/次数并生成结果）。 */
	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RequestRouletteBet(int32 BetAmount, EStudyRouletteColor Color);
	void RequestM2EconomyTrade(AMerchant* Merchant, EStudyTradeAction Action, float Amount, float Brass, int32 ItemId, int32 ShelfDay);

	/** M2 营地服务（也走 Server RPC）：正规买家卖黄金 / 黑社会借还贷款。 */
	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RequestSellGoldToBuyer();

	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RequestBorrowLoan(int32 Amount, bool bBank = false);

	UFUNCTION(BlueprintCallable, Category = "Study|Match")
	void RequestRepayLoan(int32 Amount, bool bBank = false);

	/** M2：E 交互时由角色调用，打开与该商人同风格的对话页。 */
	bool BeginM2MerchantInteraction(AMerchant* Merchant, AstudyCharacter* InCharacter);
	bool HandleM2DialogOption(AMerchant* Merchant, int32 Index);
	bool HandleM2DialogNumber(AMerchant* Merchant, float Value);
	void ShowM2Message(const FString& Title, const FString& Body);

	/** M2：服务器 -> 指定客户端的单人消息（结果/拒绝原因）；只显示在收到消息的那名玩家屏幕上。 */
	UFUNCTION(Client, Reliable)
	void ClientM2Message(const FString& Title, const FString& Body);

	/** Queue a private incoming transfer receipt until it can be shown without interrupting play. */
	UFUNCTION(Client, Reliable)
	void ClientM2BankTransferReceipt(const FString& Body);

	/** The server sends one personalized report per completed day to its owning connection. */
	UFUNCTION(Client, Reliable)
	void ClientM2MorningReport(int32 FinishedDay, const FString& Body);

	/** Same physical wheel trajectory, then a private result after authoritative settlement. */
	UFUNCTION(Client, Reliable)
	void ClientM2RouletteSpin(const FStudyRouletteSpinPlan& Plan);
	UFUNCTION(Client, Reliable)
	void ClientM2RouletteOutcome(const FString& Body, bool bWon);
	UFUNCTION(Client, Reliable)
	void ClientM2EconomyResult(EStudyTradeAction Action, int32 ItemId, const FString& Title, bool bSuccess, const FString& Body);

	/**
	 * 服务器命令拥有者客户端把自己的 Pawn 瞬移到目标区域（长距离同图传送）。
	 * 仅靠 CharacterMovement 的普通位置纠偏在跨区域大跳时会被客户端以
	 * “base 未解析”为由忽略，所以由服务器显式发一条 Reliable Client RPC 让本地 Pawn TeleportTo。
	 */
	UFUNCTION(Client, Reliable)
	void ClientM2TeleportPawn(FVector Location, FRotator Rotation);

	/** 控制台：StudyReady / StudyUnready / StudyState，便于无 UI 时调试状态复制。 */
	UFUNCTION(Exec)
	void StudyReady();

	UFUNCTION(Exec)
	void StudyUnready();

	UFUNCTION(Exec)
	void StudyState();

	/** 控制台：按当前复制下来的所在区域，切换请求下矿 / 提前回营地。 */
	UFUNCTION(Exec)
	void StudyMine();

	UFUNCTION(Exec)
	void StudyUnload();

	UFUNCTION(Exec)
	void StudySellGold();

	/** 仅 -M2StateSmoke 冒烟：服务器让某个客户端发起一次真实的 Server RPC 准备请求。 */
	UFUNCTION(Client, Reliable)
	void ClientM2SmokeRequestReady(bool bWantsReady);

	/** 仅 -M2StateSmoke 冒烟：客户端打印全量快照，校验后把结果 ACK 回服务器。 */
	UFUNCTION(Client, Reliable)
	void ClientM2SmokeReportState(int32 Phase);

	/** 仅 -M2StateSmoke 冒烟：客户端把快照校验结果回传服务器。 */
	UFUNCTION(Server, Reliable)
	void ServerM2SmokeAck(int32 Phase, bool bSnapshotOk);

	/** 仅 -M2WorldSmoke：服务器让某个客户端发起一次真实的下矿 / 回营地请求。 */
	UFUNCTION(Client, Reliable)
	void ClientM2WorldSmokeMineAction(bool bEnterMine);

	/** 仅 -M2WorldSmoke：客户端打印并校验统一共享世界快照，再把结果 ACK 回服务器。 */
	UFUNCTION(Client, Reliable)
	void ClientM2WorldSmokeReport(int32 Phase);

	/** 仅 -M2WorldSmoke：客户端把共享世界快照校验结果回传服务器。 */
	UFUNCTION(Server, Reliable)
	void ServerM2WorldSmokeAck(int32 Phase, bool bSnapshotOk);

	/** 仅 -M2DigSmoke：服务器让客户端对指定目标点发起一次真实的挖矿请求。 */
	UFUNCTION(Client, Reliable)
	void ClientM2DigSmokeDig(FVector AimPoint);

	/** 仅 -M2DigSmoke：服务器让客户端请求捡起某个已复制的掉落物。 */
	UFUNCTION(Client, Reliable)
	void ClientM2DigSmokePickup(ADropItem* TargetDrop);

	/** 仅 -M2DigSmoke：客户端上报复制后的洞/掉落/背负统计并校验。 */
	UFUNCTION(Client, Reliable)
	void ClientM2DigSmokeReport(int32 Phase, int32 ExpectedHoles, int32 ExpectedDrops, float ExpectedWeight, float ExpectedGold);

	UFUNCTION(Server, Reliable)
	void ServerM2DigSmokeAck(int32 Phase, bool bSnapshotOk);

	UFUNCTION(Client, Reliable)
	void ClientM2DigSmokeUnload();

	UFUNCTION(Client, Reliable)
	void ClientM2DigSmokeSellAllGold();

	/** 仅 -M2DailySmoke：服务器让某个客户端发起一次真实的轮盘下注/准备 Server RPC。 */
	UFUNCTION(Client, Reliable)
	void ClientM2DailySmokeBet(int32 BetAmount, EStudyRouletteColor Color);

	UFUNCTION(Client, Reliable)
	void ClientM2DailySmokeReady(bool bWantsReady);

	/** 仅 -M2DailySmoke：客户端校验复制下来的新状态并回传 ACK。 */
	UFUNCTION(Client, Reliable)
	void ClientM2DailySmokeReport(int32 Phase);

	UFUNCTION(Server, Reliable)
	void ServerM2DailySmokeAck(int32 Phase, bool bSnapshotOk);

	/** 仅 -M2MerchantSmoke：按服务器测试脚本打开商人对话、点击选项/提交金额。 */
	UFUNCTION(Client, Reliable)
	void ClientM2MerchantSmokeOpen(uint8 KindValue);

	UFUNCTION(Client, Reliable)
	void ClientM2MerchantSmokeChoose(int32 Index);

	UFUNCTION(Client, Reliable)
	void ClientM2MerchantSmokeNumber(float Value);

	/** 仅 -M2MerchantSmoke：把本端 Pawn 移进矿洞卸货区，验证 AUnloadZone 自动触发 RequestUnload。 */
	UFUNCTION(Client, Reliable)
	void ClientM2MerchantSmokeTeleport(float X, float Y, float Z);

protected:
	bool LeaveGameToMainMenu(bool bPreserveReconnect);

	/** Input Mapping Contexts */
	UPROPERTY(EditAnywhere, Category="Input|Input Mappings")
	TArray<UInputMappingContext*> DefaultMappingContexts;

	/** Input Mapping Contexts */
	UPROPERTY(EditAnywhere, Category="Input|Input Mappings")
	TArray<UInputMappingContext*> MobileExcludedMappingContexts;

	/** Mobile controls widget to spawn */
	UPROPERTY(EditAnywhere, Category="Input|Touch Controls")
	TSubclassOf<UUserWidget> MobileControlsWidgetClass;

	/** Pointer to the mobile controls widget */
	UPROPERTY()
	TObjectPtr<UUserWidget> MobileControlsWidget;

	/** If true, the player will use UMG touch controls even if not playing on mobile platforms */
	UPROPERTY(EditAnywhere, Config, Category = "Input|Touch Controls")
	bool bForceTouchControls = false;

	/** Gameplay initialization */
	virtual void BeginPlay() override;

	/** Input mapping context setup */
	virtual void SetupInputComponent() override;

	/** Returns true if the player should use UMG touch controls */
	bool ShouldUseTouchControls() const;

	/** 客户端 -> 服务器的准备请求。服务器只认这条连接对应的 PlayerState。 */
	UFUNCTION(Server, Reliable)
	void ServerSetReady(bool bWantsReady, FVector BedHint);

	/** 客户端 -> 服务器的下矿 / 回营地请求。服务器只认这条连接对应的 PlayerState。 */
	UFUNCTION(Server, Reliable)
	void ServerRequestMineAction(bool bEnterMine, int32 MineIndex);

	UFUNCTION(Server, Reliable)
	void ServerRequestMiningToolUpgrade(int32 TargetLevel);

	/** Cosmetic only: server validates the approached camp merchant, then broadcasts the gesture. */
	UFUNCTION(Server, Unreliable)
	void ServerPlayCampMerchantInteraction(AMerchant* Merchant);

	/** 客户端 -> 服务器：本端当前版本的共享矿洞已全部建好网格并烘焙碰撞，可以传送了。 */
	UFUNCTION(Server, Reliable)
	void ServerM2MineMeshesReady(int32 Revision, int32 MineIndex);

	UFUNCTION(Server, Reliable)
	void ServerSetPlayerIdentity(const FString& Name, uint8 ColorIndex);

	UFUNCTION(Server, Reliable)
	void ServerRequestUnload();

	UFUNCTION(Server, Reliable)
	void ServerRequestSellAllGold();

	UFUNCTION(Server, Reliable)
	void ServerRequestRouletteBet(int32 BetAmount, EStudyRouletteColor Color);
	UFUNCTION(Server, Reliable)
	void ServerM2EconomyTrade(AMerchant* Merchant, EStudyTradeAction Action, float Amount, float Brass, int32 ItemId, int32 ShelfDay);

	UFUNCTION(Server, Reliable)
	void ServerRequestSellGoldToBuyer();

	UFUNCTION(Server, Reliable)
	void ServerRequestBorrowLoan(int32 Amount, bool bBank);

	UFUNCTION(Server, Reliable)
	void ServerRequestRepayLoan(int32 Amount, bool bBank);

	UFUNCTION(Server, Reliable)
	void ServerRequestBankTransfer(AMerchant* Banker, AstudyMultiplayerPlayerState* Recipient,
		int32 RecipientSlot, int32 Amount);

	UFUNCTION(Server, Reliable)
	void ServerRequestEmergencyMineLoan(AMerchant* Banker);

	/** 把本端看到的共享状态和全部 PlayerState 写进日志。 */
	void LogM2ClientSnapshot(const FString& Label) const;

	/** 校验本端快照是否符合 -M2StateSmoke 的某个阶段；不符合时输出第一条差异。 */
	bool ValidateM2ClientSnapshot(int32 Phase) const;

	/** 逐行打印客户端看到的 Zone、每人倒计时、四个角色位置（共享世界验证用）。 */
	void LogM2WorldSnapshot(const FString& Label) const;

	/** 校验 -M2WorldSmoke 的某阶段快照。 */
	bool ValidateM2WorldSnapshot(int32 Phase) const;

	/** 打一行客户端本地看到的 DigHoles 总数、掉落物数、本端背负。 */
	void LogM2DigSnapshot(const FString& Label) const;

	/** 校验 -M2DigSmoke 的某阶段复制结果。 */
	bool ValidateM2DigSnapshot(int32 Phase, int32 ExpectedHoles, int32 ExpectedDrops, float ExpectedWeight, float ExpectedGold) const;

	/** 校验 -M2DailySmoke 的首注 / 次日快照（轮盘结果、重置与跨天资产）。 */
	bool ValidateM2DailySnapshot(int32 Phase) const;

	/** 按当前客户端页面与复制的 PS/GS 状态重建商人对话。 */
	void OpenM2MerchantPage(EStudyM2DialogPage Page, const FString& Warning = FString());
	void CloseM2MerchantState();
	void TryShowM2MorningReport();
	void TryShowM2BankTransferReceipts();
	void ResetM2BankTransferState();
	void OpenM2BankTransferPage(EStudyM2DialogPage Page, const FString& Warning = FString());
	bool HandleM2BankTransferOption(AMerchant* Banker, int32 Index);
	bool HandleM2BankTransferNumber(float Value);
	void OpenM2EmergencyMineLoanPage();
	bool HandleM2EmergencyMineLoanOption(AMerchant* Banker, int32 Index);
	struct FM2PendingMorningReport
	{
		int32 FinishedDay = 0;
		FString Body;
	};
	TArray<FM2PendingMorningReport> M2PendingMorningReports;
	int32 LastM2MorningReportReceivedDay = 0;
	int32 LastM2MorningReportShownDay = 0;
	int32 ActiveM2MorningReportDay = 0; // acknowledged when the player dismisses the report

	TWeakObjectPtr<AMerchant> M2DialogMerchant;
	EStudyM2DialogPage M2DialogPage = EStudyM2DialogPage::None;
	int32 M2DialogPendingMine = INDEX_NONE;
	int32 M2BankTransferMenuIndex = INDEX_NONE;
	TArray<TWeakObjectPtr<AstudyMultiplayerPlayerState>> M2TransferCandidates;
	TWeakObjectPtr<AstudyMultiplayerPlayerState> M2TransferRecipient;
	int32 M2TransferRecipientSlot = INDEX_NONE;
	int32 M2TransferAmount = 0;
	TArray<FString> M2PendingBankReceipts;
	int32 M2BankReceiptOverflow = 0;
	FTimerHandle M2RouletteResultTimer;
	bool bM2MayShowRouletteResult = false;
	struct FM2EconomyMessage { FString Title; FString Body; };
	TArray<FM2EconomyMessage> M2PendingEconomicMessages;
	void TryShowM2EconomyReceipt();

	// ---------------- M2 每日共享矿洞：客户端就绪握手 ----------------
	/** 本端最近一次看到的矿洞实例版本；版本变化时重新等待本端全部矿块就绪。 */
	int32 M2MineSeenRevision = 0;
	TSharedPtr<FStreamableHandle> M2MineAssetPreload;
	bool bM2MineAssetPreloadRequested = false;
	int32 M2MineClientStreamingRevision = 0;
	int32 M2MineClientStreamingIndex = INDEX_NONE;
	int32 M2RequestedMineIndex = INDEX_NONE;
	TWeakObjectPtr<APlayerState> IdentitySubmittedFor;
	bool bPlayerIdentityAccepted = false;
	/** 仅客户端：当前版本是否已经上报过就绪（每个版本只报一次）。 */
	bool bM2MineReadyReported = false;
	float M2MineMeshProgress = 0.f;
	bool bM2MineEntryPending = false;
	double M2MineEntryCompletedAt = -1.0;
	/** 服务器副本上记录的、该连接已 ACK 的矿洞版本。 */
	int32 M2MineReadyRevision = 0;
	int32 M2ReadyMineIndex = INDEX_NONE;
};

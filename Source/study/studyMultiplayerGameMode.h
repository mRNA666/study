#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "studyMultiplayerGameMode.generated.h"

class AstudyMultiplayerPlayerState;

/**
 * M1 联机骨架用的最小 GameMode。
 *
 * 它只做三件事：
 *   1. 用现成的 BP_FirstPersonCharacter / BP_FirstPersonPlayerController 当默认角色与控制器；
 *   2. 把 PlayerState 换成 AstudyMultiplayerPlayerState，并给每个真人分配 0-3 的座位号；
 *   3. 房间最多 4 名真人。
 *
 * 这里刻意不初始化 UstudyGameInstance 的玩法状态，也不带旧的 BagHUD / Merchant 流程。
 * 单机版仍走原来的 BP_FirstPersonGameMode；等联机骨架验证完，再进入 M2 把状态搬过来。
 */
UCLASS()
class STUDY_API AstudyMultiplayerGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AstudyMultiplayerGameMode();

	virtual void Tick(float DeltaSeconds) override;
	virtual void PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;

protected:
	virtual void BeginPlay() override;

private:
	/** 仅命令行带 -M1NetSmoke 时启用：四人齐后让服务器推角色移动，配合客户端日志验证复制。 */
	float NetSmokeStartTime = -1.f;
	bool bNetSmokeLaunched = false;
};

#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "Engine/DeveloperSettings.h"
#include "StudyUITheme.generated.h"

/** Visual tokens only. Gameplay, input and network state stay in the widgets. */
USTRUCT(BlueprintType)
struct STUDY_API FStudyUIStyle
{
	GENERATED_BODY()

	FStudyUIStyle();

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Canvas;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Panel;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Surface;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Outline;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Accent;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Text;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Muted;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor OnAccent;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Success;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Warning;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Palette") FLinearColor Danger;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Layout", meta=(ClampMin="0", ClampMax="24")) float CornerRadius = 4.f;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Layout", meta=(ClampMin="0", ClampMax="4")) float OutlineWidth = 1.f;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Layout", meta=(ClampMin="0.25", ClampMax="1")) float HUDOpacity = .76f;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Typography", meta=(ClampMin="0.85", ClampMax="1.15")) float FontScale = 1.f;
};

/** Optional reusable theme assets (Content Browser -> Data Asset -> StudyUITheme). */
UCLASS(BlueprintType)
class STUDY_API UStudyUITheme : public UDataAsset
{
	GENERATED_BODY()
public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Theme") FStudyUIStyle Style;
};

/** Immediately usable defaults; an optional asset can override them project-wide. */
UCLASS(Config=Game, DefaultConfig, meta=(DisplayName="Dirty Gold UI Theme"))
class STUDY_API UStudyUISettings : public UDeveloperSettings
{
	GENERATED_BODY()
public:
	UPROPERTY(Config, EditAnywhere, Category="Theme") FStudyUIStyle DefaultStyle;
	UPROPERTY(Config, EditAnywhere, Category="Theme") TSoftObjectPtr<UStudyUITheme> ThemeOverride;

	virtual FName GetCategoryName() const override { return FName(TEXT("Game")); }
	static const FStudyUIStyle& GetStyle();

private:
	// Keep the selected theme alive; avoid repeated asset loading on HUD refresh.
	UPROPERTY(Transient) TObjectPtr<UStudyUITheme> CachedTheme;
	FSoftObjectPath CachedPath;
};

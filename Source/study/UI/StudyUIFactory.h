#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "StudyUITheme.h"

class UWidgetTree;
class UTextBlock;
class UButton;
class UBorder;
class UProgressBar;
class UEditableTextBox;
class USlider;
class USizeBox;

enum class EStudyButtonStyle : uint8 { Primary, Secondary, Danger };

/** Native UMG factory. Owns appearance only, never delegates or game state. */
namespace StudyUI
{
	inline const FStudyUIStyle& Theme() { return UStudyUISettings::GetStyle(); }
	FLinearColor WithOpacity(FLinearColor Color, float Opacity);
	FSlateFontInfo Font(int32 Size, bool bBold = false);
	UTextBlock* Text(UWidgetTree* Tree, const FString& Label, int32 Size, const FLinearColor& Color, bool bBold = false);
	UButton* Button(UWidgetTree* Tree, const FString& Label, EStudyButtonStyle Role, int32 Size = 24);
	USizeBox* SizedButton(UWidgetTree* Tree, const FString& Label, float Width, float Height, UButton*& OutButton,
		int32 Size = 24, EStudyButtonStyle Role = EStudyButtonStyle::Secondary);
	void Panel(UBorder* Border, float Opacity = 1.f);
	void Progress(UProgressBar* Bar, const FLinearColor& Fill);
	void Input(UEditableTextBox* Box, int32 Size, bool bNumeric = false);
	void Slider(USlider* Control);
}

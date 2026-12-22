#include "StudyUIFactory.h"
#include "Blueprint/WidgetTree.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ButtonSlot.h"
#include "Components/EditableTextBox.h"
#include "Components/ProgressBar.h"
#include "Components/SizeBox.h"
#include "Components/Slider.h"
#include "Components/TextBlock.h"
#include "Styling/CoreStyle.h"

namespace
{
	FSlateBrush Rounded(const FLinearColor& Fill, const FLinearColor& Edge, float Width, float Radius)
	{
		return FSlateRoundedBoxBrush(Fill, FMath::Max(0.f, Radius), Edge, FMath::Max(0.f, Width));
	}
}

FLinearColor StudyUI::WithOpacity(FLinearColor Color, float Opacity)
{
	Color.A *= FMath::Clamp(Opacity, 0.f, 1.f);
	return Color;
}

FSlateFontInfo StudyUI::Font(int32 Size, bool bBold)
{
	// Keep the existing CoreStyle font and Chinese fallback. Always use integer sizes.
	return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular",
		FMath::Max(1, FMath::RoundToInt(Size * Theme().FontScale)));
}

UTextBlock* StudyUI::Text(UWidgetTree* Tree, const FString& Label, int32 Size, const FLinearColor& Color, bool bBold)
{
	UTextBlock* T = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
	T->SetText(FText::FromString(Label));
	T->SetFont(Font(Size, bBold));
	T->SetColorAndOpacity(FSlateColor(Color));
	return T;
}

UButton* StudyUI::Button(UWidgetTree* Tree, const FString& Label, EStudyButtonStyle Role, int32 Size)
{
	const FStudyUIStyle& S = Theme();
	const bool bPrimary = Role == EStudyButtonStyle::Primary;
	const bool bDanger = Role == EStudyButtonStyle::Danger;
	const FLinearColor Base = bPrimary ? S.Accent : (bDanger ? FMath::Lerp(S.Surface, S.Danger, .22f) : S.Surface);
	const FLinearColor Edge = bPrimary ? S.Accent : (bDanger ? S.Danger : S.Outline);
	UButton* B = Tree->ConstructWidget<UButton>(UButton::StaticClass());
	FButtonStyle Style = B->GetStyle();
	Style.SetNormal(Rounded(Base, Edge, S.OutlineWidth, S.CornerRadius));
	Style.SetHovered(Rounded(FMath::Lerp(Base, S.Text, .12f), bDanger ? S.Danger : S.Accent, S.OutlineWidth, S.CornerRadius));
	Style.SetPressed(Rounded(FMath::Lerp(Base, S.Canvas, .18f), Edge, S.OutlineWidth, S.CornerRadius));
	Style.SetDisabled(Rounded(bPrimary ? FMath::Lerp(S.Accent, S.Surface, .35f) : S.Panel, S.Outline, S.OutlineWidth, S.CornerRadius));
	Style.SetNormalPadding(FMargin(12.f, 6.f));
	Style.SetPressedPadding(FMargin(12.f, 7.f, 12.f, 5.f));
	B->SetStyle(Style);
	B->SetBackgroundColor(FLinearColor::White);
	UTextBlock* T = Text(Tree, Label, Size, bPrimary ? S.OnAccent : S.Text, true);
	T->SetJustification(ETextJustify::Center);
	if (UButtonSlot* Slot = Cast<UButtonSlot>(B->AddChild(T)))
	{
		Slot->SetHorizontalAlignment(HAlign_Center);
		Slot->SetVerticalAlignment(VAlign_Center);
		Slot->SetPadding(FMargin(0.f));
	}
	return B;
}

USizeBox* StudyUI::SizedButton(UWidgetTree* Tree, const FString& Label, float Width, float Height,
	UButton*& OutButton, int32 Size, EStudyButtonStyle Role)
{
	OutButton = Button(Tree, Label, Role, Size);
	USizeBox* Box = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
	Box->SetWidthOverride(Width);
	Box->SetHeightOverride(Height);
	Box->AddChild(OutButton);
	return Box;
}

void StudyUI::Panel(UBorder* Border, float Opacity)
{
	const FStudyUIStyle& S = Theme();
	Border->SetBrush(Rounded(WithOpacity(S.Panel, Opacity), WithOpacity(S.Outline, Opacity), S.OutlineWidth, S.CornerRadius));
	Border->SetBrushColor(FLinearColor::White);
}

void StudyUI::Progress(UProgressBar* Bar, const FLinearColor& Fill)
{
	const FStudyUIStyle& S = Theme();
	FProgressBarStyle Style = Bar->GetWidgetStyle();
	Style.SetBackgroundImage(Rounded(S.Surface, S.Outline, S.OutlineWidth, 2.f));
	Style.SetFillImage(Rounded(FLinearColor::White, FLinearColor::Transparent, 0.f, 2.f));
	Bar->SetWidgetStyle(Style);
	Bar->SetFillColorAndOpacity(Fill);
}

void StudyUI::Input(UEditableTextBox* Box, int32 Size, bool bNumeric)
{
	const FStudyUIStyle& S = Theme();
	FEditableTextBoxStyle Style = Box->GetWidgetStyle();
	const FLinearColor Fill = bNumeric ? S.Accent : S.Surface;
	const FLinearColor Foreground = bNumeric ? S.OnAccent : S.Text;
	Style.BackgroundImageNormal = Rounded(Fill, S.Outline, S.OutlineWidth, S.CornerRadius);
	Style.BackgroundImageHovered = Rounded(Fill, S.Accent, S.OutlineWidth, S.CornerRadius);
	Style.BackgroundImageFocused = Rounded(Fill, S.Text, S.OutlineWidth, S.CornerRadius);
	Style.BackgroundImageReadOnly = Rounded(S.Panel, S.Outline, S.OutlineWidth, S.CornerRadius);
	Style.BackgroundColor = FLinearColor::White;
	Style.ForegroundColor = Foreground;
	Style.FocusedForegroundColor = Foreground;
	Style.ReadOnlyForegroundColor = S.Muted;
	Style.TextStyle.ColorAndOpacity = FSlateColor(Foreground);
	Style.TextStyle.Font = Font(Size, bNumeric);
	Style.Padding = FMargin(12.f, 6.f);
	Box->SetWidgetStyle(Style);
	Box->SetForegroundColor(Foreground);
	if (bNumeric) { Box->SetJustification(ETextJustify::Center); }
}

void StudyUI::Slider(USlider* Control)
{
	Control->SetSliderBarColor(Theme().Outline);
	Control->SetSliderHandleColor(Theme().Accent);
}

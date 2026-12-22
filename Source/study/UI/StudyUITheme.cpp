#include "StudyUITheme.h"

FStudyUIStyle::FStudyUIStyle()
	: Canvas(FColor(20, 20, 20)), Panel(FColor(29, 29, 29)), Surface(FColor(48, 49, 49)),
	  Outline(FColor(105, 94, 75)), Accent(FColor(198, 161, 91)), Text(FColor(235, 227, 212)),
	  Muted(FColor(174, 169, 157)), OnAccent(FColor(25, 22, 17)), Success(FColor(130, 205, 155)),
	  Warning(FColor(240, 190, 93)), Danger(FColor(230, 116, 98))
{
}

const FStudyUIStyle& UStudyUISettings::GetStyle()
{
	UStudyUISettings* Settings = GetMutableDefault<UStudyUISettings>();
	const FSoftObjectPath Path = Settings->ThemeOverride.ToSoftObjectPath();
	if (Settings->CachedPath != Path)
	{
		Settings->CachedPath = Path;
		Settings->CachedTheme = Path.IsNull() ? nullptr : Settings->ThemeOverride.LoadSynchronous();
	}
	return Settings->CachedTheme ? Settings->CachedTheme->Style : Settings->DefaultStyle;
}

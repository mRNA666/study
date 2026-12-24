#pragma once

#include "CoreMinimal.h"

namespace StudyPlayerIdentity
{
	inline constexpr int32 MaxNameLength = 24;
	inline constexpr int32 ColorCount = 5;

	inline uint8 SanitizeColor(int32 Index)
	{
		return static_cast<uint8>(FMath::Clamp(Index, 0, ColorCount - 1));
	}

	inline FLinearColor Color(int32 Index)
	{
		static const FColor Palette[ColorCount] = {
			FColor(245, 245, 240), FColor(120, 209, 255), FColor(147, 238, 169),
			FColor(255, 206, 116), FColor(225, 169, 255)
		};
		return FLinearColor(Palette[SanitizeColor(Index)]);
	}

	inline FString SanitizeName(const FString& Input)
	{
		FString Name;
		Name.Reserve(MaxNameLength);
		for (TCHAR Character : Input)
		{
			if (Character < 32 || (Character >= 127 && Character <= 159)
				|| (Character >= 0x200B && Character <= 0x200F)
				|| (Character >= 0x2028 && Character <= 0x202E)
				|| (Character >= 0x2060 && Character <= 0x206F) || Character == 0xFEFF)
			{
				continue;
			}
			if (Name.IsEmpty() && FChar::IsWhitespace(Character)) { continue; }
			Name.AppendChar(Character);
			if (Name.Len() == MaxNameLength) { break; }
		}
		if (!Name.IsEmpty() && Name[Name.Len() - 1] >= 0xD800 && Name[Name.Len() - 1] <= 0xDBFF)
		{
			Name.LeftChopInline(1);
		}
		Name.TrimEndInline();
		return Name;
	}
}

#pragma once

#include "CoreMinimal.h"
#include "Materials/MaterialInstanceDynamic.h"

namespace StudyGold
{
	// One PBR material for exposed ore and procedural gold drops.
	inline UMaterialInterface* GetMaterial(UMaterialInterface* Parent)
	{
		static TWeakObjectPtr<UMaterialInstanceDynamic> SharedMaterial;
		if (UMaterialInstanceDynamic* Existing = SharedMaterial.Get())
		{
			return Existing;
		}
		if (Parent)
		{
			if (UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(Parent, GetTransientPackage()))
			{
				Material->SetVectorParameterValue(TEXT("Base Color"), FLinearColor(.95f, .42f, .012f, 1.f));
				Material->SetScalarParameterValue(TEXT("Metallic"), .68f);
				Material->SetScalarParameterValue(TEXT("Roughness"), .23f);
				SharedMaterial = Material;
				return Material;
			}
		}
		return LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Rock/Texture/M_Rock_Ore.M_Rock_Ore"));
	}
}

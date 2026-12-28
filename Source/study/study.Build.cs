// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class study : ModuleRules
{
	public study(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"AIModule",
			"StateTreeModule",
			"GameplayStateTreeModule",
			"UMG",
			"Slate",
			"SlateCore",
			"DeveloperSettings",

			// Dynamic mesh / SDF digging:
			//   GeometryCore      -> FDynamicMesh3, FMarchingCubes
			//   GeometryFramework -> UDynamicMeshComponent
			"GeometryCore",
			"GeometryFramework"
		});

		PrivateDependencyModuleNames.AddRange(new string[] {
			"AssetRegistry",
			"OnlineSubsystem",
			"OnlineSubsystemUtils",
			"ApplicationCore",
			"Sockets",
			"Networking"
		});

		// 矿洞初始网格的离线烘焙工具（UStudyMineTemplateBakeCommandlet）。
		// 只在编辑器构建中存在；打包后的游戏仅加载已经烘好的模板资产。
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new string[] {
				"UnrealEd",
				"GeometryScriptingCore",
				"GeometryScriptingEditor",
				"RenderCore",
				"SlateRHIRenderer",
				"RHI",
				"ImageCore"
			});
		}

		PublicIncludePaths.AddRange(new string[] {
			"study",
			"study/Variant_Horror",
			"study/Variant_Horror/UI",
			"study/Variant_Shooter",
			"study/Variant_Shooter/AI",
			"study/Variant_Shooter/UI",
			"study/Variant_Shooter/Weapons"
		});

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });

		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}

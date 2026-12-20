using UnrealBuildTool;

public class SwashShoreEditor : ModuleRules
{
	public SwashShoreEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"SwashShore",
			"Water",
			"WaterEditor",
			"Landscape",
			"UnrealEd"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"RenderCore",
			"RHI",
			"Slate",
			"SlateCore",
			"ImageWrapper",
			"AssetRegistry",
			"LandscapeEditor",
			"Foliage",
			"StaticMeshDescription",
			"MeshDescription",
			"Niagara",
			"NiagaraCore",
			"NiagaraEditor",
			"NiagaraShader"
		});
	}
}

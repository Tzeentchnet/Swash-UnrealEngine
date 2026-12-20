using UnrealBuildTool;

public class SwashShore : ModuleRules
{
	public SwashShore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"RHI",
			"RenderCore",
			"Renderer",
			"Projects",
			"Water",
			"Landscape",
			"Niagara"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"NiagaraCore",
			"NiagaraShader",
			"VectorVM"
		});
	}
}

using UnrealBuildTool;

public class UnrealShore : ModuleRules
{
	public UnrealShore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"SwashShore",
			"Water",
			"Landscape"
		});
	}
}

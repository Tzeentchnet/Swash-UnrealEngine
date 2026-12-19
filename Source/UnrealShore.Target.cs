using UnrealBuildTool;
using System.Collections.Generic;

public class UnrealShoreTarget : TargetRules
{
	public UnrealShoreTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("UnrealShore");
	}
}

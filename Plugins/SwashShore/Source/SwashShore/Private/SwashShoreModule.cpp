#include "SwashShoreModule.h"
#include "Interfaces/IPluginManager.h"
#include "ShaderCore.h"
#include "Misc/Paths.h"

IMPLEMENT_MODULE(FSwashShoreModule, SwashShore)

void FSwashShoreModule::StartupModule()
{
	TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("SwashShore"));
	if (Plugin.IsValid())
	{
		FString ShaderDir = FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shaders"));
		AddShaderSourceDirectoryMapping(TEXT("/Plugin/SwashShore"), ShaderDir);
	}
}

void FSwashShoreModule::ShutdownModule()
{
}

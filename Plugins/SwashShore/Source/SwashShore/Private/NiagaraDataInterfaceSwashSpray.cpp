#include "NiagaraDataInterfaceSwashSpray.h"

#include "EngineUtils.h"
#include "Misc/LargeWorldRenderPosition.h"
#include "NiagaraCompileHashVisitor.h"
#include "NiagaraGpuComputeDispatchInterface.h"
#include "NiagaraShaderParametersBuilder.h"
#include "NiagaraSystemInstance.h"
#include "NiagaraTypes.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RHIStaticStates.h"
#include "SwashShoreSimulationActor.h"
#include "SwashSimulationRenderer.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(NiagaraDataInterfaceSwashSpray)

#define LOCTEXT_NAMESPACE "NiagaraDataInterfaceSwashSpray"

static const TCHAR* SwashSprayTemplateShaderFile = TEXT("/Plugin/SwashShore/Private/NiagaraDataInterfaceSwashSpray.ush");
const FName UNiagaraDataInterfaceSwashSpray::LaunchName(TEXT("Launch"));
const FName UNiagaraDataInterfaceSwashSpray::MoveName(TEXT("Move"));

namespace SwashSprayDI
{
	/** What the render thread needs of the simulation each frame. */
	struct FRenderData
	{
		TSharedPtr<FSwashSimulationGPUResources, ESPMode::ThreadSafe> Resources;
		FVector4f Domain = FVector4f::Zero();     // sim origin x, y (m), extent (m), cells per side
		FVector4f Wind = FVector4f::Zero();       // wind x, y (m/s), shutter (s), active
		FVector3f TileOffset = FVector3f::ZeroVector;
	};

	struct FGameThreadData
	{
		TWeakObjectPtr<ASwashShoreSimulationActor> Simulation;
		FRenderData Render;
	};

	struct FProxy : public FNiagaraDataInterfaceProxy
	{
		virtual int32 PerInstanceDataPassedToRenderThreadSize() const override { return sizeof(FRenderData); }

		virtual void ConsumePerInstanceDataFromGameThread(void* PerInstanceData, const FNiagaraSystemInstanceID& Instance) override
		{
			FRenderData* Incoming = static_cast<FRenderData*>(PerInstanceData);
			InstanceData_RT.FindOrAdd(Instance) = *Incoming;
			Incoming->~FRenderData();
		}

		TMap<FNiagaraSystemInstanceID, FRenderData> InstanceData_RT;
	};

	static ASwashShoreSimulationActor* FindSimulation(FNiagaraSystemInstance* SystemInstance)
	{
		if (USceneComponent* Attach = SystemInstance->GetAttachComponent())
		{
			if (ASwashShoreSimulationActor* Owner = Cast<ASwashShoreSimulationActor>(Attach->GetOwner()))
			{
				return Owner;
			}
		}
		if (UWorld* World = SystemInstance->GetWorld())
		{
			for (TActorIterator<ASwashShoreSimulationActor> It(World); It; ++It)
			{
				return *It;
			}
		}
		return nullptr;
	}

	static FRDGTextureRef RegisterPooled(FRDGBuilder& GraphBuilder, const TRefCountPtr<IPooledRenderTarget>& Pooled, const TCHAR* Name)
	{
		if (FRDGTextureRef Found = GraphBuilder.FindExternalTexture(Pooled->GetRHI()))
		{
			return Found;
		}
		return GraphBuilder.RegisterExternalTexture(Pooled, Name);
	}

	static FRDGTextureRef RegisterRHI(FRDGBuilder& GraphBuilder, FRHITexture* Texture, const TCHAR* Name)
	{
		if (FRDGTextureRef Found = GraphBuilder.FindExternalTexture(Texture))
		{
			return Found;
		}
		return GraphBuilder.RegisterExternalTexture(CreateRenderTarget(Texture, Name));
	}
}

UNiagaraDataInterfaceSwashSpray::UNiagaraDataInterfaceSwashSpray(FObjectInitializer const& ObjectInitializer)
	: Super(ObjectInitializer)
{
	Proxy.Reset(new SwashSprayDI::FProxy());
}

void UNiagaraDataInterfaceSwashSpray::PostInitProperties()
{
	Super::PostInitProperties();
	if (HasAnyFlags(RF_ClassDefaultObject))
	{
		const ENiagaraTypeRegistryFlags Flags = ENiagaraTypeRegistryFlags::AllowAnyVariable | ENiagaraTypeRegistryFlags::AllowParameter;
		FNiagaraTypeRegistry::Register(FNiagaraTypeDefinition(GetClass()), Flags);
	}
}

#if WITH_EDITORONLY_DATA
void UNiagaraDataInterfaceSwashSpray::GetFunctionsInternal(TArray<FNiagaraFunctionSignature>& OutFunctions) const
{
	FNiagaraFunctionSignature Base;
	Base.bMemberFunction = true;
	Base.bRequiresContext = false;
	Base.bSupportsCPU = false;
	Base.bSupportsGPU = true;
	Base.Inputs.Emplace(FNiagaraTypeDefinition(GetClass()), TEXT("SwashSpray"));

	{
		FNiagaraFunctionSignature& Sig = OutFunctions.Add_GetRef(Base);
		Sig.Name = LaunchName;
		Sig.bWriteFunction = true;
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetBoolDef(), TEXT("Valid"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetPositionDef(), TEXT("Position"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetVec3Def(), TEXT("Velocity"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Lifetime"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetIntDef(), TEXT("Kind"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Radius"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Air"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Seed"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetVec3Def(), TEXT("Axis"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetVec2Def(), TEXT("Stretch"));
		Sig.SetDescription(LOCTEXT("LaunchDesc", "Claims one spray particle the surf launched this frame. Valid is false once this frame's launches are used up."));
	}
	{
		FNiagaraFunctionSignature& Sig = OutFunctions.Add_GetRef(Base);
		Sig.Name = MoveName;
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetPositionDef(), TEXT("Position"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetVec3Def(), TEXT("Velocity"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Age"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Lifetime"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetIntDef(), TEXT("Kind"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Radius"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Air"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Seed"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetVec3Def(), TEXT("Axis"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetVec2Def(), TEXT("Stretch"));
		Sig.Inputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("DeltaTime"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetBoolDef(), TEXT("Alive"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetPositionDef(), TEXT("Position"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetVec3Def(), TEXT("Velocity"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Age"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetFloatDef(), TEXT("Radius"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetVec2Def(), TEXT("SpriteSize"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetVec3Def(), TEXT("Alignment"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetColorDef(), TEXT("Color"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetVec4Def(), TEXT("Dynamic0"));
		Sig.Outputs.Emplace(FNiagaraTypeDefinition::GetVec4Def(), TEXT("Dynamic1"));
		Sig.SetDescription(LOCTEXT("MoveDesc", "Flies a spray particle for DeltaTime (drag, wind, landing on water, sand or stone) and gives what its sprite needs."));
	}
}

bool UNiagaraDataInterfaceSwashSpray::AppendCompileHash(FNiagaraCompileHashVisitor* InVisitor) const
{
	bool bSuccess = Super::AppendCompileHash(InVisitor);
	InVisitor->UpdateShaderFile(SwashSprayTemplateShaderFile);
	InVisitor->UpdateShaderFile(TEXT("/Plugin/SwashShore/Private/SwashSprayCommon.ush"));
	bSuccess &= InVisitor->UpdateShaderParameters<FShaderParameters>();
	return bSuccess;
}

void UNiagaraDataInterfaceSwashSpray::GetParameterDefinitionHLSL(const FNiagaraDataInterfaceGPUParamInfo& ParamInfo, FString& OutHLSL)
{
	const TMap<FString, FStringFormatArg> TemplateArgs =
	{
		{ TEXT("ParameterName"), ParamInfo.DataInterfaceHLSLSymbol },
	};
	AppendTemplateHLSL(OutHLSL, SwashSprayTemplateShaderFile, TemplateArgs);
}

bool UNiagaraDataInterfaceSwashSpray::GetFunctionHLSL(const FNiagaraDataInterfaceGPUParamInfo& ParamInfo, const FNiagaraDataInterfaceGeneratedFunction& FunctionInfo, int FunctionInstanceIndex, FString& OutHLSL)
{
	return FunctionInfo.DefinitionName == LaunchName || FunctionInfo.DefinitionName == MoveName;
}
#endif

int32 UNiagaraDataInterfaceSwashSpray::PerInstanceDataSize() const
{
	return sizeof(SwashSprayDI::FGameThreadData);
}

bool UNiagaraDataInterfaceSwashSpray::InitPerInstanceData(void* PerInstanceData, FNiagaraSystemInstance* SystemInstance)
{
	new (PerInstanceData) SwashSprayDI::FGameThreadData();
	return true;
}

void UNiagaraDataInterfaceSwashSpray::DestroyPerInstanceData(void* PerInstanceData, FNiagaraSystemInstance* SystemInstance)
{
	static_cast<SwashSprayDI::FGameThreadData*>(PerInstanceData)->~FGameThreadData();
	ENQUEUE_RENDER_COMMAND(SwashSprayDI_RemoveInstance)(
		[RT_Proxy = GetProxyAs<SwashSprayDI::FProxy>(), RT_InstanceID = SystemInstance->GetId()](FRHICommandListImmediate&)
		{
			RT_Proxy->InstanceData_RT.Remove(RT_InstanceID);
		});
}

bool UNiagaraDataInterfaceSwashSpray::PerInstanceTick(void* PerInstanceData, FNiagaraSystemInstance* SystemInstance, float DeltaSeconds)
{
	SwashSprayDI::FGameThreadData* Data = static_cast<SwashSprayDI::FGameThreadData*>(PerInstanceData);
	if (!Data->Simulation.IsValid())
	{
		Data->Simulation = SwashSprayDI::FindSimulation(SystemInstance);
	}
	SwashSprayDI::FRenderData& Render = Data->Render;
	Render = SwashSprayDI::FRenderData();
	Render.TileOffset = SystemInstance->GetLWCTile() * FLargeWorldRenderScalar::GetTileSize();
	if (ASwashShoreSimulationActor* Simulation = Data->Simulation.Get())
	{
		const FVector Origin = Simulation->GetActorLocation();
		const float WindRad = FMath::DegreesToRadians(Simulation->WindSettings.WindDirectionDegrees);
		Render.Resources = Simulation->GetGPUResources();
		Render.Domain = FVector4f(float(Origin.X) * 0.01f, float(Origin.Y) * 0.01f, Simulation->SimExtentMeters, float(Simulation->GridResolution));
		Render.Wind = FVector4f(
			Simulation->WindSettings.WindSpeed * FMath::Cos(WindRad),
			Simulation->WindSettings.WindSpeed * FMath::Sin(WindRad),
			Shutter,
			(Simulation->bSpray && Render.Resources.IsValid()) ? 1.0f : 0.0f);
	}
	return false;
}

int32 UNiagaraDataInterfaceSwashSpray::PerInstanceDataPassedToRenderThreadSize() const
{
	return sizeof(SwashSprayDI::FRenderData);
}

void UNiagaraDataInterfaceSwashSpray::ProvidePerInstanceDataForRenderThread(void* DataForRenderThread, void* PerInstanceData, const FNiagaraSystemInstanceID& SystemInstance)
{
	const SwashSprayDI::FGameThreadData* Data = static_cast<const SwashSprayDI::FGameThreadData*>(PerInstanceData);
	new (DataForRenderThread) SwashSprayDI::FRenderData(Data->Render);
}

bool UNiagaraDataInterfaceSwashSpray::Equals(const UNiagaraDataInterface* Other) const
{
	if (!Super::Equals(Other))
	{
		return false;
	}
	return CastChecked<const UNiagaraDataInterfaceSwashSpray>(Other)->Shutter == Shutter;
}

bool UNiagaraDataInterfaceSwashSpray::CopyToInternal(UNiagaraDataInterface* Destination) const
{
	if (!Super::CopyToInternal(Destination))
	{
		return false;
	}
	CastChecked<UNiagaraDataInterfaceSwashSpray>(Destination)->Shutter = Shutter;
	return true;
}

void UNiagaraDataInterfaceSwashSpray::BuildShaderParameters(FNiagaraShaderParametersBuilder& ShaderParametersBuilder) const
{
	ShaderParametersBuilder.AddNestedStruct<FShaderParameters>();
}

void UNiagaraDataInterfaceSwashSpray::SetShaderParameters(const FNiagaraDataInterfaceSetShaderParametersContext& Context) const
{
	SwashSprayDI::FProxy& DIProxy = Context.GetProxy<SwashSprayDI::FProxy>();
	const SwashSprayDI::FRenderData* Data = DIProxy.InstanceData_RT.Find(Context.GetSystemInstanceID());
	FRDGBuilder& GraphBuilder = Context.GetGraphBuilder();
	const FNiagaraGpuComputeDispatchInterface& Dispatch = Context.GetComputeDispatchInterface();
	FShaderParameters* Parameters = Context.GetParameterNestedStruct<FShaderParameters>();

	const FSwashSimulationGPUResources* Res = (Data && Data->Resources.IsValid()) ? Data->Resources.Get() : nullptr;
	const bool bReady = Res
		&& Res->SprayLaunches.IsValid() && Res->SprayCounter.IsValid()
		&& Res->WaterState[0].IsValid() && Res->SandState[0].IsValid()
		&& Res->TerrainHeightRHI.IsValid() && Res->SolidHeightRHI.IsValid();

	Parameters->Domain = Data ? Data->Domain : FVector4f(0.0f, 0.0f, 1.0f, 1.0f);
	Parameters->Wind = Data ? Data->Wind : FVector4f::Zero();
	Parameters->Wind.W = (bReady && Parameters->Wind.W > 0.5f) ? 1.0f : 0.0f;
	Parameters->TileOffset = Data ? Data->TileOffset : FVector3f::ZeroVector;
	Parameters->Capacity = uint32(SwashSprayLaunchCapacity);
	Parameters->Sampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();

	if (bReady)
	{
		FRDGBufferRef Launches = GraphBuilder.RegisterExternalBuffer(Res->SprayLaunches, TEXT("Swash.SprayLaunches"));
		FRDGBufferRef Counter = GraphBuilder.RegisterExternalBuffer(Res->SprayCounter, TEXT("Swash.SprayCounter"));
		Parameters->Launches = GraphBuilder.CreateSRV(Launches, PF_A32B32G32R32F);
		Parameters->Counter = GraphBuilder.CreateUAV(Counter, PF_R32_UINT);
		Parameters->WaterState = SwashSprayDI::RegisterPooled(GraphBuilder, Res->WaterState[0], TEXT("Swash.Water0"));
		Parameters->SandState = SwashSprayDI::RegisterPooled(GraphBuilder, Res->SandState[0], TEXT("Swash.Sand0"));
		Parameters->Terrain = SwashSprayDI::RegisterRHI(GraphBuilder, Res->TerrainHeightRHI, TEXT("Swash.TerrainHeight"));
		Parameters->Solids = SwashSprayDI::RegisterRHI(GraphBuilder, Res->SolidHeightRHI, TEXT("Swash.SolidHeight"));
	}
	else
	{
		FRDGTextureRef Black = Dispatch.GetBlackTexture(GraphBuilder, ETextureDimension::Texture2D);
		Parameters->Launches = Dispatch.GetEmptyBufferSRV(GraphBuilder, PF_A32B32G32R32F);
		Parameters->Counter = Dispatch.GetEmptyBufferUAV(GraphBuilder, PF_R32_UINT);
		Parameters->WaterState = Black;
		Parameters->SandState = Black;
		Parameters->Terrain = Black;
		Parameters->Solids = Black;
	}
}

#undef LOCTEXT_NAMESPACE

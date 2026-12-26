#include "SwashSimulationRenderer.h"

#include "GlobalShader.h"
#include "PipelineStateCache.h"
#include "RHIStaticStates.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RHIGPUReadback.h"
#include "ShaderParameterStruct.h"
#include "TextureResource.h"
#include "Engine/TextureRenderTarget2D.h"

#define SWASH_SHADER_SWELL_COUNT SwashSwellCount

// ---------------------------------------------------------------------------
// Shader Declarations
// ---------------------------------------------------------------------------

class FSwashInitSpectrumCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashInitSpectrumCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashInitSpectrumCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, PatchSizeMeters)
		SHADER_PARAMETER(float, Gravity)
		SHADER_PARAMETER(float, WindSpeed)
		SHADER_PARAMETER(float, WindDirRad)
		SHADER_PARAMETER(float, FetchMeters)
		SHADER_PARAMETER(float, WaterDepthMeters)
		SHADER_PARAMETER(float, ChoppyScale)
		SHADER_PARAMETER(float, TimeSeconds)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutH0Tex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashInitSpectrumCS, "/Plugin/SwashShore/Private/SwashFFT.usf", "CS_InitSpectrum", SF_Compute);

class FSwashUpdateSpectrumCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashUpdateSpectrumCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashUpdateSpectrumCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, PatchSizeMeters)
		SHADER_PARAMETER(float, Gravity)
		SHADER_PARAMETER(float, WaterDepthMeters)
		SHADER_PARAMETER(float, TimeSeconds)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, InH0Tex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutFreqHTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutFreqDxTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutFreqDyTex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashUpdateSpectrumCS, "/Plugin/SwashShore/Private/SwashFFT.usf", "CS_UpdateSpectrum", SF_Compute);

class FSwashFFTHorizontalCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashFFTHorizontalCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashFFTHorizontalCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(float, ChoppyScale)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, InFreqHTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, InFreqDxTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, InFreqDyTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutTempHTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutTempDxTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutTempDyTex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashFFTHorizontalCS, "/Plugin/SwashShore/Private/SwashFFT.usf", "CS_FFTHorizontal", SF_Compute);

class FSwashFFTVerticalCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashFFTVerticalCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashFFTVerticalCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(float, ChoppyScale)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, InTempHTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, InTempDxTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, InTempDyTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutTempHTex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashFFTVerticalCS, "/Plugin/SwashShore/Private/SwashFFT.usf", "CS_FFTVertical", SF_Compute);

class FSwashFFTFinalizeCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashFFTFinalizeCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashFFTFinalizeCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(float, PatchSizeMeters)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, InTempHTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutDisplacementTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutNormalTex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashFFTFinalizeCS, "/Plugin/SwashShore/Private/SwashFFT.usf", "CS_FFTFinalize", SF_Compute);

// Shallow Water Passes
class FSwashWaterPrepareCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashWaterPrepareCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashWaterPrepareCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, Dx)
		SHADER_PARAMETER(float, FrameDt)
		SHADER_PARAMETER(float, SeaLevelMeters)
		SHADER_PARAMETER(float, SeepGain)
		SHADER_PARAMETER(uint32, ResetFlag)
		SHADER_PARAMETER(FVector2f, SimOriginMeters)
		SHADER_PARAMETER(uint32, ImpulseCount)
		SHADER_PARAMETER_ARRAY(FVector4f, ImpulsePosRadLift, [SWASH_SHADER_MAX_IMPULSES])
		SHADER_PARAMETER_ARRAY(FVector4f, ImpulseVelFoam, [SWASH_SHADER_MAX_IMPULSES])
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateIn)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, WaterStateOut)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float>, TerrainHeightTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float>, SolidHeightTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, SandStateTex)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashWaterPrepareCS, "/Plugin/SwashShore/Private/SwashWaterSim.usf", "CS_WaterPrepare", SF_Compute);

class FSwashWaterMomentumCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashWaterMomentumCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashWaterMomentumCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, Dx)
		SHADER_PARAMETER(float, Dt)
		SHADER_PARAMETER(float, Gravity)
		SHADER_PARAMETER(float, Manning)
		SHADER_PARAMETER(float, CalmViscosity)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateIn)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, WaterStateOut)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashWaterMomentumCS, "/Plugin/SwashShore/Private/SwashWaterSim.usf", "CS_WaterMomentum", SF_Compute);

class FSwashWaterContinuityCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashWaterContinuityCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashWaterContinuityCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, Dx)
		SHADER_PARAMETER(float, Dt)
		SHADER_PARAMETER(float, SimTime)
		SHADER_PARAMETER(float, SeaLevelMeters)
		SHADER_PARAMETER(float, RimMeters)
		SHADER_PARAMETER(float, SwellGain)
		SHADER_PARAMETER(float, ShelfDepth)
		SHADER_PARAMETER(FVector2f, SimOriginMeters)
		SHADER_PARAMETER_ARRAY(FVector4f, SwellWaves, [SWASH_SHADER_SWELL_COUNT])
		SHADER_PARAMETER_ARRAY(FVector4f, SwellAmps, [SWASH_SHADER_SWELL_COUNT])
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateIn)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, WaterStateOut)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashWaterContinuityCS, "/Plugin/SwashShore/Private/SwashWaterSim.usf", "CS_WaterContinuity", SF_Compute);

// Breaking roller: composed surface + steep drops per front block
class FSwashFrontComposeCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashFrontComposeCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashFrontComposeCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, Dx)
		SHADER_PARAMETER(float, SeaLevelMeters)
		SHADER_PARAMETER(uint32, FrontBlock)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float>, TerrainHeightTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, SandStateTex)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, BaseOutTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, FrontOutTex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashFrontComposeCS, "/Plugin/SwashShore/Private/SwashSurfFoam.usf", "CS_FrontCompose", SF_Compute);

// Breaking roller: fronts, jump speed & strength, spread over the face, carried in the roller's frame
class FSwashRollerSpreadCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashRollerSpreadCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashRollerSpreadCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, Dx)
		SHADER_PARAMETER(float, FrameDt)
		SHADER_PARAMETER(float, Gravity)
		SHADER_PARAMETER(float, SeaLevelMeters)
		SHADER_PARAMETER(uint32, ResetFlag)
		SHADER_PARAMETER(uint32, FrontBlock)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, FrontInTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, ZoneInTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, RollerInTex)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, ZoneOutTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, RollerOutTex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashRollerSpreadCS, "/Plugin/SwashShore/Private/SwashSurfFoam.usf", "CS_RollerSpread", SF_Compute);

// Surf, Foam & Composition Passes
class FSwashSurfFoamCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashSurfFoamCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashSurfFoamCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, Dx)
		SHADER_PARAMETER(float, FrameDt)
		SHADER_PARAMETER(float, SimTime)
		SHADER_PARAMETER(float, Gravity)
		SHADER_PARAMETER(float, SeaLevelMeters)
		SHADER_PARAMETER(float, FoamGain)
		SHADER_PARAMETER(float, FoamLife)
		SHADER_PARAMETER(uint32, DriftResetMask)
		SHADER_PARAMETER(uint32, ResetFlag)
		SHADER_PARAMETER(FVector2f, SimOriginMeters)
		SHADER_PARAMETER(uint32, RaftBlock)
		SHADER_PARAMETER(uint32, ImpulseCount)
		SHADER_PARAMETER_ARRAY(FVector4f, ImpulsePosRadLift, [SWASH_SHADER_MAX_IMPULSES])
		SHADER_PARAMETER_ARRAY(FVector4f, ImpulseVelFoam, [SWASH_SHADER_MAX_IMPULSES])
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, FoamInTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, DriftInTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float>, TerrainHeightTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float>, SolidHeightTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, SandStateTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, RaftInTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float2>, BaseInTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, ZoneInTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, RollerInTex)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, FoamOutTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, DriftOutTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, FlowOutTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, RollerRenderOutTex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashSurfFoamCS, "/Plugin/SwashShore/Private/SwashSurfFoam.usf", "CS_SurfFoam", SF_Compute);

// Foam raft velocity: wet-weighted mean flow per block of ~37 cm, blurred across blocks
class FSwashRaftCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashRaftCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashRaftCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(uint32, RaftBlock)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, FlowInTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, RaftOutTex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashRaftCS, "/Plugin/SwashShore/Private/SwashSurfFoam.usf", "CS_Raft", SF_Compute);

class FSwashComposeSurfaceCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashComposeSurfaceCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashComposeSurfaceCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, Dx)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, FoamInTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float>, TerrainHeightTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, SandStateTex)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, SurfaceOutTex)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, FoamRenderOutTex)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashComposeSurfaceCS, "/Plugin/SwashShore/Private/SwashSurfFoam.usf", "CS_ComposeSurface", SF_Compute);

// Spray thrown by the surf: rock hits and roller spill, appended to the launch buffer for NS_SwashSpray
class FSwashSprayEmitCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashSprayEmitCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashSprayEmitCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, Dx)
		SHADER_PARAMETER(FVector2f, SimOriginMeters)
		SHADER_PARAMETER(float, FrameDt)
		SHADER_PARAMETER(float, Gravity)
		SHADER_PARAMETER(FVector3f, EyeMeters)
		SHADER_PARAMETER(FVector2f, WindMeters)
		SHADER_PARAMETER(float, SprayGain)
		SHADER_PARAMETER(uint32, SprayFrameSeed)
		SHADER_PARAMETER(uint32, SampleGrid)
		SHADER_PARAMETER(uint32, LaunchCapacity)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, FlowTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, RollerTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float>, SolidHeightTex)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<float4>, LaunchOut)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, LaunchCounter)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashSprayEmitCS, "/Plugin/SwashShore/Private/SwashSpray.usf", "CS_SprayEmit", SF_Compute);

// Sand Wetness & Dynamic Bed Pass
class FSwashSandUpdateCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FSwashSandUpdateCS);
	SHADER_USE_PARAMETER_STRUCT(FSwashSandUpdateCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(float, Dx)
		SHADER_PARAMETER(float, FrameDt)
		SHADER_PARAMETER(float, SimTime)
		SHADER_PARAMETER(float, SeaLevelMeters)
		SHADER_PARAMETER(uint32, ResetFlag)
		SHADER_PARAMETER(FVector2f, SimOriginMeters)
		SHADER_PARAMETER(uint32, SandOpCount)
		SHADER_PARAMETER_ARRAY(FVector4f, SandOpPosRadAmt, [SWASH_SHADER_MAX_SAND_OPS])
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, SandStateIn)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, WaterStateTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, FoamTex)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float>, TerrainHeightTex)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, SandStateOut)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSwashSandUpdateCS, "/Plugin/SwashShore/Private/SwashSandSim.usf", "CS_SandUpdate", SF_Compute);

// ---------------------------------------------------------------------------
// Resource Management & RDG Pipeline
// ---------------------------------------------------------------------------

FSwashSimulationGPUResources::FSwashSimulationGPUResources() = default;
FSwashSimulationGPUResources::~FSwashSimulationGPUResources() = default;

void FSwashSimulationGPUResources::ReleaseAll()
{
	SprayLaunches.SafeRelease();
	SprayCounter.SafeRelease();
	SprayReadback.Reset();
	bSprayReadbackPending = false;
	WaterState[0].SafeRelease();
	WaterState[1].SafeRelease();
	FoamState[0].SafeRelease();
	FoamState[1].SafeRelease();
	DriftState[0].SafeRelease();
	DriftState[1].SafeRelease();
	SandState[0].SafeRelease();
	SandState[1].SafeRelease();
	RaftState.SafeRelease();
	ZoneState[0].SafeRelease();
	ZoneState[1].SafeRelease();
	RollerState[0].SafeRelease();
	RollerState[1].SafeRelease();
	TerrainHeightRHI.SafeRelease();
	SolidHeightRHI.SafeRelease();
	FFTH0.SafeRelease();
	AllocatedGridSize = 0;
	bFFTInitialized = false;
}

static FRDGTextureRef EnsurePooledTexture(
	FRDGBuilder& GraphBuilder,
	TRefCountPtr<IPooledRenderTarget>& PooledTarget,
	const TCHAR* Name,
	int32 Size,
	EPixelFormat Format,
	bool& bOutNewlyCreated)
{
	if (!PooledTarget.IsValid() || PooledTarget->GetDesc().Extent.X != Size)
	{
		FRDGTextureDesc Desc = FRDGTextureDesc::Create2D(
			FIntPoint(Size, Size),
			Format,
			FClearValueBinding::None,
			TexCreate_ShaderResource | TexCreate_UAV);
		FRDGTextureRef NewTex = GraphBuilder.CreateTexture(Desc, Name);
		AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(NewTex), FVector4f::Zero());
		bOutNewlyCreated = true;
		return NewTex;
	}
	bOutNewlyCreated = false;
	return GraphBuilder.RegisterExternalTexture(PooledTarget, Name);
}

static void CopyRDGToRenderTarget(
	FRDGBuilder& GraphBuilder,
	FRDGTextureRef SrcRDG,
	FTextureRenderTargetResource* DestRTRes,
	const TCHAR* DebugName)
{
	if (!DestRTRes || !DestRTRes->GetRenderTargetTexture().IsValid())
	{
		return;
	}
	FRDGTextureRef DestRDG = RegisterExternalTexture(GraphBuilder, DestRTRes->GetRenderTargetTexture(), DebugName);
	AddCopyTexturePass(GraphBuilder, SrcRDG, DestRDG);
}

void FSwashSimulationRenderer::EnqueueSimulationStep(
	TSharedPtr<FSwashSimulationGPUResources, ESPMode::ThreadSafe> GPUResources,
	FSwashSimulationFrameInput&& InInput)
{
	if (!GPUResources.IsValid())
	{
		return;
	}

	ENQUEUE_RENDER_COMMAND(SwashSimulationStep)(
		[GPUResources, Input = MoveTemp(InInput)](FRHICommandListImmediate& RHICmdList) mutable
		{
			FRDGBuilder GraphBuilder(RHICmdList, RDG_EVENT_NAME("SwashShoreSimulation"));
			FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
			FRHISamplerState* LinearClamp = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();

			const int32 GridSize = FMath::Clamp(Input.GridSize, 64, 1024);
			if (GPUResources->AllocatedGridSize != GridSize)
			{
				GPUResources->WaterState[0].SafeRelease();
				GPUResources->WaterState[1].SafeRelease();
				GPUResources->FoamState[0].SafeRelease();
				GPUResources->FoamState[1].SafeRelease();
				GPUResources->DriftState[0].SafeRelease();
				GPUResources->DriftState[1].SafeRelease();
				GPUResources->SandState[0].SafeRelease();
				GPUResources->SandState[1].SafeRelease();
				GPUResources->RaftState.SafeRelease();
				GPUResources->ZoneState[0].SafeRelease();
				GPUResources->ZoneState[1].SafeRelease();
				GPUResources->RollerState[0].SafeRelease();
				GPUResources->RollerState[1].SafeRelease();
				GPUResources->TerrainHeightRHI.SafeRelease();
				GPUResources->SolidHeightRHI.SafeRelease();
				GPUResources->AllocatedGridSize = GridSize;
				Input.bReset = true;
			}

			// Ensure TerrainHeightRHI & SolidHeightRHI exist and upload CPU data BEFORE GraphBuilder passes
			if (!GPUResources->TerrainHeightRHI.IsValid())
			{
				const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(TEXT("Swash.TerrainHeight"), GridSize, GridSize, PF_R32_FLOAT)
					.SetFlags(ETextureCreateFlags::ShaderResource);
				GPUResources->TerrainHeightRHI = RHICmdList.CreateTexture(Desc);
				TArray<float> ZeroHeights;
				ZeroHeights.SetNumZeroed(GridSize * GridSize);
				RHICmdList.UpdateTexture2D(GPUResources->TerrainHeightRHI, 0, FUpdateTextureRegion2D(0, 0, 0, 0, GridSize, GridSize), GridSize * sizeof(float), reinterpret_cast<const uint8*>(ZeroHeights.GetData()));
			}
			if (!GPUResources->SolidHeightRHI.IsValid())
			{
				const FRHITextureCreateDesc Desc = FRHITextureCreateDesc::Create2D(TEXT("Swash.SolidHeight"), GridSize, GridSize, PF_R32_FLOAT)
					.SetFlags(ETextureCreateFlags::ShaderResource);
				GPUResources->SolidHeightRHI = RHICmdList.CreateTexture(Desc);
				TArray<float> EmptySolids;
				EmptySolids.Init(-1000.0f, GridSize * GridSize);
				RHICmdList.UpdateTexture2D(GPUResources->SolidHeightRHI, 0, FUpdateTextureRegion2D(0, 0, 0, 0, GridSize, GridSize), GridSize * sizeof(float), reinterpret_cast<const uint8*>(EmptySolids.GetData()));
			}

			if (Input.bUploadTerrainAndSolids && Input.TerrainHeightMeters.Num() == GridSize * GridSize)
			{
				RHICmdList.UpdateTexture2D(
					GPUResources->TerrainHeightRHI,
					0,
					FUpdateTextureRegion2D(0, 0, 0, 0, GridSize, GridSize),
					GridSize * sizeof(float),
					reinterpret_cast<const uint8*>(Input.TerrainHeightMeters.GetData()));

				if (Input.SolidHeightMeters.Num() == GridSize * GridSize)
				{
					RHICmdList.UpdateTexture2D(
						GPUResources->SolidHeightRHI,
						0,
						FUpdateTextureRegion2D(0, 0, 0, 0, GridSize, GridSize),
						GridSize * sizeof(float),
						reinterpret_cast<const uint8*>(Input.SolidHeightMeters.GetData()));
				}
			}

			bool bAnyNew = false;
			bool bTmp = false;
			FRDGTextureRef WaterRDG[2] = {
				EnsurePooledTexture(GraphBuilder, GPUResources->WaterState[0], TEXT("Swash.Water0"), GridSize, PF_A32B32G32R32F, bTmp),
				EnsurePooledTexture(GraphBuilder, GPUResources->WaterState[1], TEXT("Swash.Water1"), GridSize, PF_A32B32G32R32F, bTmp)
			};
			bAnyNew |= bTmp;
			FRDGTextureRef FoamRDG[2] = {
				EnsurePooledTexture(GraphBuilder, GPUResources->FoamState[0], TEXT("Swash.Foam0"), GridSize, PF_FloatRGBA, bTmp),
				EnsurePooledTexture(GraphBuilder, GPUResources->FoamState[1], TEXT("Swash.Foam1"), GridSize, PF_FloatRGBA, bTmp)
			};
			bAnyNew |= bTmp;
			FRDGTextureRef DriftRDG[2] = {
				EnsurePooledTexture(GraphBuilder, GPUResources->DriftState[0], TEXT("Swash.Drift0"), GridSize, PF_A32B32G32R32F, bTmp),
				EnsurePooledTexture(GraphBuilder, GPUResources->DriftState[1], TEXT("Swash.Drift1"), GridSize, PF_A32B32G32R32F, bTmp)
			};
			bAnyNew |= bTmp;
			FRDGTextureRef SandRDG[2] = {
				EnsurePooledTexture(GraphBuilder, GPUResources->SandState[0], TEXT("Swash.Sand0"), GridSize, PF_FloatRGBA, bTmp),
				EnsurePooledTexture(GraphBuilder, GPUResources->SandState[1], TEXT("Swash.Sand1"), GridSize, PF_FloatRGBA, bTmp)
			};
			bAnyNew |= bTmp;

			// Foam raft velocity per block of ~37 cm (upstream RAFT_BLOCK). Starts at zero, which leaves the
			// drift on the plain surface velocity; never forces a simulation reset by itself.
			const uint32 RaftBlock = uint32(FMath::Max(2, FMath::RoundToInt(0.375f * float(GridSize) / FMath::Max(Input.SimExtentMeters, 1.0f))));
			const int32 RaftSize = FMath::DivideAndRoundUp(GridSize, int32(RaftBlock));
			FRDGTextureRef RaftRDG = EnsurePooledTexture(GraphBuilder, GPUResources->RaftState, TEXT("Swash.Raft"), RaftSize, PF_FloatRGBA, bTmp);

			// Breaking-roller blocks of 28 to 38 cm (upstream FRONT_BLOCK: fine enough to follow a front, coarse
			// enough to reach a metre behind it cheaply). The compose kernel packs (8 / FrontBlock)^2 blocks per
			// 8 x 8 group, so FrontBlock is 2, 4 or 8: 2 at the default 15.6 cm cells. Like the raft, the roller
			// starts at zero and never forces a reset by itself.
			const float CellMeters = FMath::Max(Input.SimExtentMeters, 1.0f) / float(GridSize);
			uint32 FrontBlock = 2u;
			for (uint32 Candidate : { 4u, 8u })
			{
				if (FMath::Abs(float(Candidate) * CellMeters - 0.33f) < FMath::Abs(float(FrontBlock) * CellMeters - 0.33f))
				{
					FrontBlock = Candidate;
				}
			}
			const int32 FrontBlocks = FMath::DivideAndRoundUp(GridSize, int32(FrontBlock));
			FRDGTextureRef ZoneRDG[2] = {
				EnsurePooledTexture(GraphBuilder, GPUResources->ZoneState[0], TEXT("Swash.Zone0"), FrontBlocks, PF_FloatRGBA, bTmp),
				EnsurePooledTexture(GraphBuilder, GPUResources->ZoneState[1], TEXT("Swash.Zone1"), FrontBlocks, PF_FloatRGBA, bTmp)
			};
			FRDGTextureRef RollerRDG[2] = {
				EnsurePooledTexture(GraphBuilder, GPUResources->RollerState[0], TEXT("Swash.Roller0"), FrontBlocks, PF_FloatRGBA, bTmp),
				EnsurePooledTexture(GraphBuilder, GPUResources->RollerState[1], TEXT("Swash.Roller1"), FrontBlocks, PF_FloatRGBA, bTmp)
			};

			FRDGTextureRef TerrainRDG = RegisterExternalTexture(GraphBuilder, GPUResources->TerrainHeightRHI, TEXT("Swash.TerrainHeight"));
			FRDGTextureRef SolidRDG = RegisterExternalTexture(GraphBuilder, GPUResources->SolidHeightRHI, TEXT("Swash.SolidHeight"));

			const bool bDoReset = Input.bReset || bAnyNew;

			// -----------------------------------------------------------------
			// 1. Tessendorf 2004 + Elfouhaily FFT Wind Waves (256x256)
			// -----------------------------------------------------------------
			constexpr int32 FFTSize = FSwashSimulationGPUResources::FFTSize;
			bool bNewFFT = false;
			FRDGTextureRef FFTH0RDG = EnsurePooledTexture(GraphBuilder, GPUResources->FFTH0, TEXT("Swash.FFTH0"), FFTSize, PF_A32B32G32R32F, bNewFFT);
			const float WindDirRad = FMath::DegreesToRadians(Input.WindSettings.WindDirectionDegrees);

			if (!GPUResources->bFFTInitialized || bNewFFT || Input.bReinitFFT)
			{
				TShaderMapRef<FSwashInitSpectrumCS> InitCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashInitSpectrumCS::FParameters>();
				Params->GridSize = FFTSize;
				Params->PatchSizeMeters = Input.WindSettings.PatchSizeMeters;
				Params->Gravity = Input.Gravity;
				Params->WindSpeed = Input.WindSettings.WindSpeed;
				Params->WindDirRad = WindDirRad;
				Params->FetchMeters = Input.WindSettings.FetchMeters;
				Params->WaterDepthMeters = FMath::Max(Input.ShelfDepthMeters, 1.0f);
				Params->ChoppyScale = Input.WindSettings.ChoppyScale;
				Params->TimeSeconds = Input.SimTime;
				Params->OutH0Tex = GraphBuilder.CreateUAV(FFTH0RDG);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.FFT.InitSpectrum"), InitCS, Params, FIntVector(FFTSize / 8, FFTSize / 8, 1));
				GPUResources->bFFTInitialized = true;
			}

			FRDGTextureDesc FFTComplexDesc = FRDGTextureDesc::Create2D(FIntPoint(FFTSize, FFTSize), PF_A32B32G32R32F, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV);
			FRDGTextureRef FreqH = GraphBuilder.CreateTexture(FFTComplexDesc, TEXT("Swash.FFT.FreqH"));
			FRDGTextureRef FreqDx = GraphBuilder.CreateTexture(FFTComplexDesc, TEXT("Swash.FFT.FreqDx"));
			FRDGTextureRef FreqDy = GraphBuilder.CreateTexture(FFTComplexDesc, TEXT("Swash.FFT.FreqDy"));
			FRDGTextureRef TempH = GraphBuilder.CreateTexture(FFTComplexDesc, TEXT("Swash.FFT.TempH"));
			FRDGTextureRef TempDx = GraphBuilder.CreateTexture(FFTComplexDesc, TEXT("Swash.FFT.TempDx"));
			FRDGTextureRef TempDy = GraphBuilder.CreateTexture(FFTComplexDesc, TEXT("Swash.FFT.TempDy"));
			FRDGTextureRef TempFinalH = GraphBuilder.CreateTexture(FFTComplexDesc, TEXT("Swash.FFT.TempFinalH"));

			FRDGTextureDesc FFTOutDesc = FRDGTextureDesc::Create2D(FIntPoint(FFTSize, FFTSize), PF_FloatRGBA, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV);
			FRDGTextureRef FFTDisplacementRDG = GraphBuilder.CreateTexture(FFTOutDesc, TEXT("Swash.FFT.Displacement"));
			FRDGTextureRef FFTNormalRDG = GraphBuilder.CreateTexture(FFTOutDesc, TEXT("Swash.FFT.Normal"));

			{
				TShaderMapRef<FSwashUpdateSpectrumCS> UpdateCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashUpdateSpectrumCS::FParameters>();
				Params->GridSize = FFTSize;
				Params->PatchSizeMeters = Input.WindSettings.PatchSizeMeters;
				Params->Gravity = Input.Gravity;
				Params->WaterDepthMeters = FMath::Max(Input.ShelfDepthMeters, 1.0f);
				Params->TimeSeconds = Input.SimTime;
				Params->InH0Tex = GraphBuilder.CreateSRV(FFTH0RDG);
				Params->OutFreqHTex = GraphBuilder.CreateUAV(FreqH);
				Params->OutFreqDxTex = GraphBuilder.CreateUAV(FreqDx);
				Params->OutFreqDyTex = GraphBuilder.CreateUAV(FreqDy);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.FFT.UpdateSpectrum"), UpdateCS, Params, FIntVector(FFTSize / 8, FFTSize / 8, 1));
			}

			{
				TShaderMapRef<FSwashFFTHorizontalCS> HorizCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashFFTHorizontalCS::FParameters>();
				Params->ChoppyScale = Input.WindSettings.ChoppyScale;
				Params->InFreqHTex = GraphBuilder.CreateSRV(FreqH);
				Params->InFreqDxTex = GraphBuilder.CreateSRV(FreqDx);
				Params->InFreqDyTex = GraphBuilder.CreateSRV(FreqDy);
				Params->OutTempHTex = GraphBuilder.CreateUAV(TempH);
				Params->OutTempDxTex = GraphBuilder.CreateUAV(TempDx);
				Params->OutTempDyTex = GraphBuilder.CreateUAV(TempDy);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.FFT.Horizontal"), HorizCS, Params, FIntVector(1, FFTSize, 1));
			}

			{
				TShaderMapRef<FSwashFFTVerticalCS> VertCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashFFTVerticalCS::FParameters>();
				Params->ChoppyScale = Input.WindSettings.ChoppyScale;
				Params->InTempHTex = GraphBuilder.CreateSRV(TempH);
				Params->InTempDxTex = GraphBuilder.CreateSRV(TempDx);
				Params->InTempDyTex = GraphBuilder.CreateSRV(TempDy);
				Params->OutTempHTex = GraphBuilder.CreateUAV(TempFinalH);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.FFT.Vertical"), VertCS, Params, FIntVector(FFTSize, 1, 1));
			}

			{
				TShaderMapRef<FSwashFFTFinalizeCS> FinCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashFFTFinalizeCS::FParameters>();
				Params->PatchSizeMeters = Input.WindSettings.PatchSizeMeters;
				Params->InTempHTex = GraphBuilder.CreateSRV(TempFinalH);
				Params->OutDisplacementTex = GraphBuilder.CreateUAV(FFTDisplacementRDG);
				Params->OutNormalTex = GraphBuilder.CreateUAV(FFTNormalRDG);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.FFT.Finalize"), FinCS, Params, FIntVector(FFTSize / 8, FFTSize / 8, 1));
			}

			// -----------------------------------------------------------------
			// 2. Shallow Water Simulation Sub-Steps
			// -----------------------------------------------------------------
			const int32 Groups = FMath::DivideAndRoundUp(GridSize, 8);
			const float Dx = Input.SimExtentMeters / float(GridSize);
			const int32 NumSubSteps = FMath::Clamp(Input.SubSteps, 1, 20);
			const float SubDt = Input.FrameDt / float(NumSubSteps);

			int32 WaterIdx = 0; // current read index

			// Pack impulses
			const uint32 ImpulseCount = FMath::Min<uint32>(Input.Impulses.Num(), SWASH_SHADER_MAX_IMPULSES);
			FVector4f ImpulsePosRadLift[SWASH_SHADER_MAX_IMPULSES];
			FVector4f ImpulseVelFoam[SWASH_SHADER_MAX_IMPULSES];
			for (uint32 k = 0; k < ImpulseCount; ++k)
			{
				const FSwashWaterImpulse& Imp = Input.Impulses[k];
				ImpulsePosRadLift[k] = FVector4f(float(Imp.WorldXYMeters.X), float(Imp.WorldXYMeters.Y), Imp.RadiusMeters, Imp.LiftMeters);
				ImpulseVelFoam[k] = FVector4f(float(Imp.PushVelocity.X), float(Imp.PushVelocity.Y), Imp.RadialSpeed, Imp.FoamAmount);
			}

			// Prepare pass
			{
				TShaderMapRef<FSwashWaterPrepareCS> PrepareCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashWaterPrepareCS::FParameters>();
				Params->GridSize = GridSize;
				Params->Dx = Dx;
				Params->FrameDt = Input.FrameDt;
				Params->SeaLevelMeters = Input.SeaLevelMeters;
				Params->SeepGain = Input.SeepGain;
				Params->ResetFlag = bDoReset ? 1u : 0u;
				Params->SimOriginMeters = Input.SimOriginMeters;
				Params->ImpulseCount = ImpulseCount;
				for (uint32 k = 0; k < ImpulseCount; ++k)
				{
					Params->ImpulsePosRadLift[k] = ImpulsePosRadLift[k];
					Params->ImpulseVelFoam[k] = ImpulseVelFoam[k];
				}
				Params->WaterStateIn = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
				Params->WaterStateOut = GraphBuilder.CreateUAV(WaterRDG[1 - WaterIdx]);
				Params->TerrainHeightTex = GraphBuilder.CreateSRV(TerrainRDG);
				Params->SolidHeightTex = GraphBuilder.CreateSRV(SolidRDG);
				Params->SandStateTex = GraphBuilder.CreateSRV(SandRDG[0]);
				Params->LinearClampSampler = LinearClamp;

				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Water.Prepare"), PrepareCS, Params, FIntVector(Groups, Groups, 1));
				WaterIdx = 1 - WaterIdx;
			}

			// Pack Swell components
			FVector4f SwellWavesArr[SWASH_SHADER_SWELL_COUNT];
			FVector4f SwellAmpsArr[SWASH_SHADER_SWELL_COUNT];
			for (int32 i = 0; i < SWASH_SHADER_SWELL_COUNT; ++i)
			{
				if (i < Input.SwellComponents.Num())
				{
					SwellWavesArr[i] = Input.SwellComponents[i].Wave;
					SwellAmpsArr[i] = Input.SwellComponents[i].Amp;
				}
				else
				{
					SwellWavesArr[i] = FVector4f::Zero();
					SwellAmpsArr[i] = FVector4f::Zero();
				}
			}

			for (int32 Step = 0; Step < NumSubSteps; ++Step)
			{
				const float StepTime = float(Step + 1 - NumSubSteps) * SubDt; // phases are wrapped at frame end

				// Momentum
				{
					TShaderMapRef<FSwashWaterMomentumCS> MomCS(ShaderMap);
					auto* Params = GraphBuilder.AllocParameters<FSwashWaterMomentumCS::FParameters>();
					Params->GridSize = GridSize;
					Params->Dx = Dx;
					Params->Dt = SubDt;
					Params->Gravity = Input.Gravity;
					Params->Manning = Input.Manning;
					Params->CalmViscosity = Input.CalmViscosity;
					Params->WaterStateIn = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
					Params->WaterStateOut = GraphBuilder.CreateUAV(WaterRDG[1 - WaterIdx]);
					FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Water.Momentum"), MomCS, Params, FIntVector(Groups, Groups, 1));
					WaterIdx = 1 - WaterIdx;
				}

				// Continuity + Offshore Cnoidal Swell Relaxation
				{
					TShaderMapRef<FSwashWaterContinuityCS> ContCS(ShaderMap);
					auto* Params = GraphBuilder.AllocParameters<FSwashWaterContinuityCS::FParameters>();
					Params->GridSize = GridSize;
					Params->Dx = Dx;
					Params->Dt = SubDt;
					Params->SimTime = StepTime;
					Params->SeaLevelMeters = Input.SeaLevelMeters;
					Params->RimMeters = Input.RimMeters;
					Params->SwellGain = Input.SwellGain;
					Params->ShelfDepth = Input.ShelfDepthMeters;
					Params->SimOriginMeters = Input.SimOriginMeters;
					for (int32 i = 0; i < SWASH_SHADER_SWELL_COUNT; ++i)
					{
						Params->SwellWaves[i] = SwellWavesArr[i];
						Params->SwellAmps[i] = SwellAmpsArr[i];
					}
					Params->WaterStateIn = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
					Params->WaterStateOut = GraphBuilder.CreateUAV(WaterRDG[1 - WaterIdx]);
					FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Water.Continuity"), ContCS, Params, FIntVector(Groups, Groups, 1));
					WaterIdx = 1 - WaterIdx;
				}
			}

			// -----------------------------------------------------------------
			// 3. Surf, Breaking Foam, Drift & Sand Wetness Update
			// -----------------------------------------------------------------
			FRDGTextureRef FlowRDG = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(FIntPoint(GridSize, GridSize), PF_FloatRGBA, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("Swash.Flow"));
			FRDGTextureRef BaseRDG = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(FIntPoint(GridSize, GridSize), PF_G32R32F, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("Swash.SurfaceBase"));
			FRDGTextureRef FrontRDG = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(FIntPoint(FrontBlocks, FrontBlocks), PF_FloatRGBA, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("Swash.Fronts"));
			FRDGTextureRef RollerRenderOutRDG = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(FIntPoint(GridSize, GridSize), PF_FloatRGBA, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("Swash.RollerOut"));

			// Breaking roller: the surface before the faces and the steep drops in it, per front block
			{
				TShaderMapRef<FSwashFrontComposeCS> ComposeFrontCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashFrontComposeCS::FParameters>();
				Params->GridSize = GridSize;
				Params->Dx = Dx;
				Params->SeaLevelMeters = Input.SeaLevelMeters;
				Params->FrontBlock = FrontBlock;
				Params->WaterStateTex = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
				Params->TerrainHeightTex = GraphBuilder.CreateSRV(TerrainRDG);
				Params->SandStateTex = GraphBuilder.CreateSRV(SandRDG[0]);
				Params->LinearClampSampler = LinearClamp;
				Params->BaseOutTex = GraphBuilder.CreateUAV(BaseRDG);
				Params->FrontOutTex = GraphBuilder.CreateUAV(FrontRDG);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Surf.FrontCompose"), ComposeFrontCS, Params, FIntVector(Groups, Groups, 1));
			}

			// Fronts and their rollers, spread back over each face and carried with the bore
			{
				TShaderMapRef<FSwashRollerSpreadCS> SpreadCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashRollerSpreadCS::FParameters>();
				Params->GridSize = GridSize;
				Params->Dx = Dx;
				Params->FrameDt = Input.FrameDt;
				Params->Gravity = Input.Gravity;
				Params->SeaLevelMeters = Input.SeaLevelMeters;
				Params->ResetFlag = bDoReset ? 1u : 0u;
				Params->FrontBlock = FrontBlock;
				Params->WaterStateTex = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
				Params->FrontInTex = GraphBuilder.CreateSRV(FrontRDG);
				Params->ZoneInTex = GraphBuilder.CreateSRV(ZoneRDG[0]);
				Params->RollerInTex = GraphBuilder.CreateSRV(RollerRDG[0]);
				Params->LinearClampSampler = LinearClamp;
				Params->ZoneOutTex = GraphBuilder.CreateUAV(ZoneRDG[1]);
				Params->RollerOutTex = GraphBuilder.CreateUAV(RollerRDG[1]);
				const int32 FrontGroups = FMath::DivideAndRoundUp(FrontBlocks, 8);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Surf.RollerSpread"), SpreadCS, Params, FIntVector(FrontGroups, FrontGroups, 1));
			}

			{
				TShaderMapRef<FSwashSurfFoamCS> FoamCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashSurfFoamCS::FParameters>();
				Params->GridSize = GridSize;
				Params->Dx = Dx;
				Params->FrameDt = Input.FrameDt;
				Params->SimTime = Input.SimTime;
				Params->Gravity = Input.Gravity;
				Params->SeaLevelMeters = Input.SeaLevelMeters;
				Params->FoamGain = Input.FoamGain;
				Params->FoamLife = Input.FoamLife;
				Params->DriftResetMask = Input.DriftResetMask;
				Params->RaftBlock = RaftBlock;
				Params->ResetFlag = bDoReset ? 1u : 0u;
				Params->SimOriginMeters = Input.SimOriginMeters;
				Params->ImpulseCount = ImpulseCount;
				for (uint32 k = 0; k < ImpulseCount; ++k)
				{
					Params->ImpulsePosRadLift[k] = ImpulsePosRadLift[k];
					Params->ImpulseVelFoam[k] = ImpulseVelFoam[k];
				}
				Params->WaterStateTex = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
				Params->FoamInTex = GraphBuilder.CreateSRV(FoamRDG[0]);
				Params->DriftInTex = GraphBuilder.CreateSRV(DriftRDG[0]);
				Params->TerrainHeightTex = GraphBuilder.CreateSRV(TerrainRDG);
				Params->SolidHeightTex = GraphBuilder.CreateSRV(SolidRDG);
				Params->SandStateTex = GraphBuilder.CreateSRV(SandRDG[0]);
				Params->RaftInTex = GraphBuilder.CreateSRV(RaftRDG);
				Params->BaseInTex = GraphBuilder.CreateSRV(BaseRDG);
				Params->ZoneInTex = GraphBuilder.CreateSRV(ZoneRDG[1]);
				Params->RollerInTex = GraphBuilder.CreateSRV(RollerRDG[1]);
				Params->LinearClampSampler = LinearClamp;
				Params->FoamOutTex = GraphBuilder.CreateUAV(FoamRDG[1]);
				Params->DriftOutTex = GraphBuilder.CreateUAV(DriftRDG[1]);
				Params->FlowOutTex = GraphBuilder.CreateUAV(FlowRDG);
				Params->RollerRenderOutTex = GraphBuilder.CreateUAV(RollerRenderOutRDG);

				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Surf.Foam"), FoamCS, Params, FIntVector(Groups, Groups, 1));
			}

			// Spray thrown by the surf this frame. The launch buffer persists so NS_SwashSpray can claim the
			// launches later in the frame; the counter restarts every step, so nothing is spawned twice.
			{
				constexpr uint32 SprayFloat4sPerLaunch = 4u;
				FRDGBufferRef SprayLaunchRDG = nullptr;
				if (GPUResources->SprayLaunches.IsValid())
				{
					SprayLaunchRDG = GraphBuilder.RegisterExternalBuffer(GPUResources->SprayLaunches, TEXT("Swash.SprayLaunches"));
				}
				else
				{
					SprayLaunchRDG = GraphBuilder.CreateBuffer(
						FRDGBufferDesc::CreateBufferDesc(sizeof(FVector4f), SwashSprayLaunchCapacity * SprayFloat4sPerLaunch),
						TEXT("Swash.SprayLaunches"));
				}
				FRDGBufferRef SprayCounterRDG = nullptr;
				if (GPUResources->SprayCounter.IsValid())
				{
					SprayCounterRDG = GraphBuilder.RegisterExternalBuffer(GPUResources->SprayCounter, TEXT("Swash.SprayCounter"));
				}
				else
				{
					SprayCounterRDG = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateBufferDesc(sizeof(uint32), 2), TEXT("Swash.SprayCounter"));
				}
				FRDGBufferUAVRef SprayCounterUAV = GraphBuilder.CreateUAV(SprayCounterRDG, PF_R32_UINT);
				AddClearUAVPass(GraphBuilder, SprayCounterUAV, 0u);

				// Counts of a few frames ago, for SimCheck and the spray timeline. A new copy is only queued once the
				// last one has been read: queuing every frame would move its fence on before it is ever reached.
				if (!GPUResources->SprayReadback.IsValid())
				{
					GPUResources->SprayReadback = MakeUnique<FRHIGPUBufferReadback>(TEXT("Swash.SprayReadback"));
				}
				else if (GPUResources->bSprayReadbackPending && GPUResources->SprayReadback->IsReady())
				{
					GPUResources->bSprayReadbackPending = false;
					const uint32* Counts = static_cast<const uint32*>(GPUResources->SprayReadback->Lock(sizeof(uint32)));
					GPUResources->SprayLastAttempts.store(Counts ? Counts[0] : 0u);
					const uint32 Launched = Counts ? FMath::Min<uint32>(Counts[0], uint32(SwashSprayLaunchCapacity)) : 0u;
					GPUResources->SprayReadback->Unlock();
					GPUResources->SprayLastLaunches.store(Launched);
					GPUResources->SpraySampledLaunches.fetch_add(Launched);
					GPUResources->SpraySamples.fetch_add(1u);
					if (Launched > GPUResources->SprayPeakLaunches.load())
					{
						GPUResources->SprayPeakLaunches.store(Launched);
					}
				}

				if (Input.bSprayEnabled && !bDoReset)
				{
					TShaderMapRef<FSwashSprayEmitCS> SprayCS(ShaderMap);
					auto* Params = GraphBuilder.AllocParameters<FSwashSprayEmitCS::FParameters>();
					constexpr uint32 SampleGrid = 256u; // upstream GRID
					Params->GridSize = GridSize;
					Params->Dx = Dx;
					Params->SimOriginMeters = Input.SimOriginMeters;
					Params->FrameDt = Input.FrameDt;
					Params->Gravity = Input.Gravity;
					Params->EyeMeters = Input.SprayEyeMeters;
					Params->WindMeters = Input.SprayWindMeters;
					Params->SprayGain = Input.SprayGain;
					Params->SprayFrameSeed = GPUResources->SprayFrame * 7919u;
					Params->SampleGrid = SampleGrid;
					Params->LaunchCapacity = uint32(SwashSprayLaunchCapacity);
					Params->WaterStateTex = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
					Params->FlowTex = GraphBuilder.CreateSRV(FlowRDG);
					Params->RollerTex = GraphBuilder.CreateSRV(RollerRenderOutRDG);
					Params->SolidHeightTex = GraphBuilder.CreateSRV(SolidRDG);
					Params->LinearClampSampler = LinearClamp;
					Params->LaunchOut = GraphBuilder.CreateUAV(SprayLaunchRDG, PF_A32B32G32R32F);
					Params->LaunchCounter = SprayCounterUAV;
					FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Spray.Emit"), SprayCS, Params, FIntVector(SampleGrid / 8, SampleGrid / 8, 1));
				}
				else if (!GPUResources->SprayLaunches.IsValid())
				{
					// First frame without spray: the buffer is still written once so it can be extracted.
					AddClearUAVFloatPass(GraphBuilder, GraphBuilder.CreateUAV(SprayLaunchRDG, PF_A32B32G32R32F), 0.0f);
				}
				if (!GPUResources->bSprayReadbackPending)
				{
					AddEnqueueCopyPass(GraphBuilder, GPUResources->SprayReadback.Get(), SprayCounterRDG, sizeof(uint32));
					GPUResources->bSprayReadbackPending = true;
				}
				++GPUResources->SprayFrame;

				GraphBuilder.QueueBufferExtraction(SprayLaunchRDG, &GPUResources->SprayLaunches);
				GraphBuilder.QueueBufferExtraction(SprayCounterRDG, &GPUResources->SprayCounter);
			}

			// Raft velocity from this frame's flow, for the drift of the next one
			{
				TShaderMapRef<FSwashRaftCS> RaftCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashRaftCS::FParameters>();
				Params->GridSize = GridSize;
				Params->RaftBlock = RaftBlock;
				Params->WaterStateTex = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
				Params->FlowInTex = GraphBuilder.CreateSRV(FlowRDG);
				Params->RaftOutTex = GraphBuilder.CreateUAV(RaftRDG);
				const int32 RaftGroups = FMath::DivideAndRoundUp(RaftSize, 8);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Surf.Raft"), RaftCS, Params, FIntVector(RaftGroups, RaftGroups, 1));
			}

			// Sand update reads FoamRDG[1] and writes SandRDG[1]
			{
				TShaderMapRef<FSwashSandUpdateCS> SandCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashSandUpdateCS::FParameters>();
				Params->GridSize = GridSize;
				Params->Dx = Dx;
				Params->FrameDt = Input.FrameDt;
				Params->SimTime = Input.SimTime;
				Params->SeaLevelMeters = Input.SeaLevelMeters;
				Params->ResetFlag = bDoReset ? 1u : 0u;
				Params->SimOriginMeters = Input.SimOriginMeters;
				const uint32 SandOpCount = FMath::Min<uint32>(Input.SandOps.Num(), SWASH_SHADER_MAX_SAND_OPS);
				Params->SandOpCount = SandOpCount;
				for (uint32 k = 0; k < SandOpCount; ++k)
				{
					const FSwashSandOp& Op = Input.SandOps[k];
					Params->SandOpPosRadAmt[k] = FVector4f(float(Op.WorldXYMeters.X), float(Op.WorldXYMeters.Y), Op.RadiusMeters, Op.DeltaMeters);
				}
				Params->SandStateIn = GraphBuilder.CreateSRV(SandRDG[0]);
				Params->WaterStateTex = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
				Params->FoamTex = GraphBuilder.CreateSRV(FoamRDG[1]);
				Params->TerrainHeightTex = GraphBuilder.CreateSRV(TerrainRDG);
				Params->LinearClampSampler = LinearClamp;
				Params->SandStateOut = GraphBuilder.CreateUAV(SandRDG[1]);

				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Sand.Update"), SandCS, Params, FIntVector(Groups, Groups, 1));
			}

			// Compose final SurfaceRT & FoamRT for Unreal Water/Landscape Materials
			FRDGTextureRef SurfaceOutRDG = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(FIntPoint(GridSize, GridSize), PF_A32B32G32R32F, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("Swash.SurfaceOut"));
			FRDGTextureRef FoamRenderOutRDG = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(FIntPoint(GridSize, GridSize), PF_FloatRGBA, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("Swash.FoamRenderOut"));

			{
				TShaderMapRef<FSwashComposeSurfaceCS> ComposeCS(ShaderMap);
				auto* Params = GraphBuilder.AllocParameters<FSwashComposeSurfaceCS::FParameters>();
				Params->GridSize = GridSize;
				Params->Dx = Dx;
				Params->WaterStateTex = GraphBuilder.CreateSRV(WaterRDG[WaterIdx]);
				Params->FoamInTex = GraphBuilder.CreateSRV(FoamRDG[1]);
				Params->TerrainHeightTex = GraphBuilder.CreateSRV(TerrainRDG);
				Params->SandStateTex = GraphBuilder.CreateSRV(SandRDG[1]);
				Params->LinearClampSampler = LinearClamp;
				Params->SurfaceOutTex = GraphBuilder.CreateUAV(SurfaceOutRDG);
				Params->FoamRenderOutTex = GraphBuilder.CreateUAV(FoamRenderOutRDG);
				FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Swash.Surf.Compose"), ComposeCS, Params, FIntVector(Groups, Groups, 1));
			}

			// Copy outputs to Unreal UTextureRenderTarget2D targets
			CopyRDGToRenderTarget(GraphBuilder, SurfaceOutRDG, Input.SurfaceRT, TEXT("Swash.RT.Surface"));
			CopyRDGToRenderTarget(GraphBuilder, FoamRenderOutRDG, Input.FoamRT, TEXT("Swash.RT.Foam"));
			CopyRDGToRenderTarget(GraphBuilder, DriftRDG[1], Input.DriftRT, TEXT("Swash.RT.Drift"));
			CopyRDGToRenderTarget(GraphBuilder, SandRDG[1], Input.SandStateRT, TEXT("Swash.RT.SandState"));
			CopyRDGToRenderTarget(GraphBuilder, FFTDisplacementRDG, Input.FFTDisplacementRT, TEXT("Swash.RT.FFTDisplacement"));
			CopyRDGToRenderTarget(GraphBuilder, FFTNormalRDG, Input.FFTNormalRT, TEXT("Swash.RT.FFTNormal"));
			CopyRDGToRenderTarget(GraphBuilder, RollerRenderOutRDG, Input.RollerRT, TEXT("Swash.RT.Roller"));

			// Extract persistent pooled buffers for next frame
			GraphBuilder.QueueTextureExtraction(WaterRDG[WaterIdx], &GPUResources->WaterState[0]);
			GraphBuilder.QueueTextureExtraction(WaterRDG[1 - WaterIdx], &GPUResources->WaterState[1]);
			GraphBuilder.QueueTextureExtraction(FoamRDG[1], &GPUResources->FoamState[0]);
			GraphBuilder.QueueTextureExtraction(FoamRDG[0], &GPUResources->FoamState[1]);
			GraphBuilder.QueueTextureExtraction(DriftRDG[1], &GPUResources->DriftState[0]);
			GraphBuilder.QueueTextureExtraction(DriftRDG[0], &GPUResources->DriftState[1]);
			GraphBuilder.QueueTextureExtraction(SandRDG[1], &GPUResources->SandState[0]);
			GraphBuilder.QueueTextureExtraction(SandRDG[0], &GPUResources->SandState[1]);
			GraphBuilder.QueueTextureExtraction(RaftRDG, &GPUResources->RaftState);
			GraphBuilder.QueueTextureExtraction(ZoneRDG[1], &GPUResources->ZoneState[0]);
			GraphBuilder.QueueTextureExtraction(ZoneRDG[0], &GPUResources->ZoneState[1]);
			GraphBuilder.QueueTextureExtraction(RollerRDG[1], &GPUResources->RollerState[0]);
			GraphBuilder.QueueTextureExtraction(RollerRDG[0], &GPUResources->RollerState[1]);
			GraphBuilder.QueueTextureExtraction(FFTH0RDG, &GPUResources->FFTH0);

			GraphBuilder.Execute();
		});
}

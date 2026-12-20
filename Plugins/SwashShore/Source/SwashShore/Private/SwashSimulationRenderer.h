#pragma once

#include "CoreMinimal.h"
#include "RenderGraphResources.h"
#include "SwashSimulationTypes.h"
#include <atomic>

class FRHIGPUBufferReadback;
class UTextureRenderTarget2D;

/** Most spray particles one frame of surf can launch (CS_SprayEmit); NS_SwashSpray spawns as many per frame. */
static constexpr int32 SwashSprayLaunchCapacity = 6144;

struct FSwashSimulationFrameInput
{
	int32 GridSize = 512;
	float SimExtentMeters = 80.0f;
	FVector2f SimOriginMeters = FVector2f::ZeroVector;
	float FrameDt = 1.0f / 60.0f;
	float SimTime = 0.0f;
	float SeaLevelMeters = 0.0f;
	float Gravity = 9.81f;
	float Manning = 0.021f;
	float CalmViscosity = 0.012f;
	float RimMeters = 6.0f;
	float SwellGain = 1.0f;
	float ShelfDepthMeters = 2.2f;
	float SeepGain = 1.0f;
	float FoamGain = 1.0f;
	float FoamLife = 5.5f;
	uint32 DriftResetMask = 0u;
	bool bReset = false;
	bool bReinitFFT = false;
	int32 SubSteps = 6;

	FSwashWindSettings WindSettings;

	// Spray (CS_SprayEmit): the viewer, around whom the surf is sampled finely, wind 10 m up, and the gain.
	bool bSprayEnabled = false;
	FVector3f SprayEyeMeters = FVector3f::ZeroVector;
	FVector2f SprayWindMeters = FVector2f::ZeroVector;
	float SprayGain = 1.0f;

	TArray<FSwashSwellComponent> SwellComponents;
	TArray<FSwashWaterImpulse> Impulses;
	TArray<FSwashSandOp> SandOps;

	bool bUploadTerrainAndSolids = false;
	TArray<float> TerrainHeightMeters;
	TArray<float> SolidHeightMeters;

	FTextureRenderTargetResource* SurfaceRT = nullptr;
	FTextureRenderTargetResource* FoamRT = nullptr;
	FTextureRenderTargetResource* DriftRT = nullptr;
	FTextureRenderTargetResource* SandStateRT = nullptr;
	FTextureRenderTargetResource* FFTDisplacementRT = nullptr;
	FTextureRenderTargetResource* FFTNormalRT = nullptr;
	FTextureRenderTargetResource* RollerRT = nullptr;
};

/**
 * Render-thread persistent GPU state for a single SwashShore simulation instance.
 * Owns ping-pong RDG pooled render targets so all physics stays in GPU memory.
 */
class FSwashSimulationGPUResources
{
public:
	static constexpr int32 FFTSize = 256;

	int32 AllocatedGridSize = 0;

	TRefCountPtr<IPooledRenderTarget> WaterState[2];
	TRefCountPtr<IPooledRenderTarget> FoamState[2];
	TRefCountPtr<IPooledRenderTarget> DriftState[2];
	TRefCountPtr<IPooledRenderTarget> SandState[2];
	TRefCountPtr<IPooledRenderTarget> RaftState; // foam raft velocity per block, read next frame
	TRefCountPtr<IPooledRenderTarget> ZoneState[2];   // breaking fronts per block: where faces go, a few frames of memory
	TRefCountPtr<IPooledRenderTarget> RollerState[2]; // breaking roller per block, travelling with the bore
	FTextureRHIRef TerrainHeightRHI;
	FTextureRHIRef SolidHeightRHI;

	TRefCountPtr<IPooledRenderTarget> FFTH0;
	bool bFFTInitialized = false;

	// Spray launched by the surf this frame, read by the Niagara data interface later in the same frame:
	// SwashSprayLaunchCapacity launches of 4 float4 (SwashSprayCommon.ush), and the counter
	// [0] launches written, [1] launches claimed by spawned particles.
	TRefCountPtr<FRDGPooledBuffer> SprayLaunches;
	TRefCountPtr<FRDGPooledBuffer> SprayCounter;
	uint32 SprayFrame = 0;

	// Launch counts read back for diagnostics, a few frames late.
	TUniquePtr<FRHIGPUBufferReadback> SprayReadback;
	bool bSprayReadbackPending = false;
	std::atomic<uint32> SprayLastLaunches{ 0 };
	std::atomic<uint32> SprayPeakLaunches{ 0 };
	std::atomic<uint64> SpraySampledLaunches{ 0 }; // sum over the frames read back
	std::atomic<uint32> SpraySamples{ 0 };

	FSwashSimulationGPUResources();
	~FSwashSimulationGPUResources();
	void ReleaseAll();
};

class FSwashSimulationRenderer
{
public:
	static void EnqueueSimulationStep(TSharedPtr<FSwashSimulationGPUResources, ESPMode::ThreadSafe> GPUResources, FSwashSimulationFrameInput&& Input);
};

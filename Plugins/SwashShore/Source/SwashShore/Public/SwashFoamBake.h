#pragma once

#include "CoreMinimal.h"

/** One baked layer, mip 0 only, as linear floats in row-major order. */
struct FSwashFoamBakeImage
{
	int32 Width = 0;
	int32 Height = 0;
	TArray<FLinearColor> Pixels;
};

/**
 * The foam look-up textures of Zicore/swash (src/render/foam/foamTextures.ts). All tile and are
 * independent of the simulation; USwashFoamTextureSubsystem bakes them once per process.
 */
struct FSwashFoamBakeResult
{
	/** Gaussian rank G of the lace field, dG/dx and dG/dz per metre, G squared. Stored as RGBA16F. */
	FSwashFoamBakeImage Lace;
	/** Bubble height, position in the bubble (0..1, 0.5 = middle), pop order. Already quantised for RGBA8. */
	FSwashFoamBakeImage Raft;
	/** Offset from the bubble centre in mm, distance to its edge in mm (> 0 inside), pop order. Stored as RGBA16F. */
	FSwashFoamBakeImage Dome;
	/** 64 x 16: mean white, film, pit and dim share per thickness (x) and its spread inside a pixel (y). */
	FSwashFoamBakeImage Response;
};

/**
 * Runs the foam bake on the GPU (SwashFoamBake.usf) and reads every layer back.
 * Call on the game thread; blocks until the GPU is done.
 * Size: texels per edge of the raft and lace layers (1024 or 2048); the dome layer is always 1024.
 */
SWASHSHORE_API bool SwashBakeFoamTextures(int32 Size, uint32 Salt, FSwashFoamBakeResult& Out);

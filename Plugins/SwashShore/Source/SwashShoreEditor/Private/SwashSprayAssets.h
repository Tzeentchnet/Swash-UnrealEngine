#pragma once

#include "CoreMinimal.h"

class UMaterial;
class UMaterialInterface;
class UMaterialParameterCollection;
class UNiagaraSystem;
class UTexture2D;

/**
 * Spray assets of Phase 2 Step 4, made by the demo builder commandlet:
 * T_SwashDropPhase (optics.ts phaseTable), T_SwashSprayVeil (veil.wgsl), M_SwashSpray, the module scripts
 * NMS_SwashSprayLaunch / NMS_SwashSprayMove and the GPU system NS_SwashSpray.
 */
namespace SwashSprayAssets
{
	/** 512 x 1 RGBA16F: radiance of a whole clear drop per unit sun illuminance over the scattering angle / pi. */
	UTexture2D* BakeDropPhaseTexture();

	/** 512 x 512 RGBA8, tiling, box filtered mips: lumps, threads, drops and ripples of torn water. */
	UTexture2D* BakeVeilTexture();

	/** Unlit translucent material for Niagara sprites (Dynamic Parameters 0 and 1, Particle Color). */
	UMaterial* BuildSprayMaterial(UMaterialParameterCollection* MPC, UTexture2D* PhaseTex, UTexture2D* VeilTex);

	/**
	 * The GPU spray system: each frame it spawns as many particles as the launch buffer holds; each claims a launch
	 * (UNiagaraDataInterfaceSwashSpray) or dies, and flies with Move. Bounds are around the owning component.
	 * Logs NiagaraCheck with the compile results.
	 */
	UNiagaraSystem* BuildSpraySystem(UMaterialInterface* SprayMaterial, const FBox& LocalBounds);
}

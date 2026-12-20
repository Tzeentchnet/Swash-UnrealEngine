#pragma once

#include "CoreMinimal.h"
#include "Subsystems/EngineSubsystem.h"
#include "SwashFoamTextures.generated.h"

class UTexture2D;

/**
 * Owns the foam look-up textures (Zicore/swash foamTextures.ts). They tile, do not depend on the
 * simulation, and take well under a second to bake on the GPU, so they are baked once per process
 * into transient textures instead of being stored as assets (the lace alone would be 43 MB).
 * ASwashShoreSimulationActor binds them to its materials.
 */
UCLASS()
class SWASHSHORE_API USwashFoamTextureSubsystem : public UEngineSubsystem
{
	GENERATED_BODY()

public:
	/** The subsystem of the running engine, or null before the engine exists. */
	static USwashFoamTextureSubsystem* Get();

	/**
	 * Bakes the textures the first time it is called (blocks the game thread until the GPU is done),
	 * then returns at once. False where nothing can render (-nullrhi, cooking) or the bake failed.
	 */
	bool EnsureBaked();

	/** Gaussian rank G of the lace field, dG/dx and dG/dz per metre, G squared. RGBA16F, mipped, 2048^2. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> Lace = nullptr;

	/** Bubble height, position in the bubble, pop order. RGBA8 (linear), mipped, 2048^2. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> Raft = nullptr;

	/** Offset from the bubble centre (mm), distance to its edge (mm), pop order. RGBA16F, mipped, 1024^2. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> Dome = nullptr;

	/** White, film, pit and dim share per thickness and its spread inside a pixel. RGBA16F, 64 x 16. */
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> Response = nullptr;

private:
	bool bAttempted = false;
	bool bBaked = false;
};

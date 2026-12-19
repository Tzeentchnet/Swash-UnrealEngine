#pragma once

#include "CoreMinimal.h"
#include "WaterWaves.h"
#include "SwashSimulationTypes.h"
#include "SwashWaterWaves.generated.h"

/**
 * Native Unreal WaterWaves implementation matching Zicore/swash's 12-component dual-storm cnoidal swell spectrum.
 * Allows AWaterBodyOcean buoyancy, queries, and offshore waves to match the GPU shallow-water boundary seamlessly.
 */
UCLASS(BlueprintType, EditInlineNew)
class SWASHSHORE_API USwashWaterWaves : public UWaterWaves
{
	GENERATED_BODY()

public:
	USwashWaterWaves();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell")
	FSwashSwellSettings SwellSettings;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell")
	float SwellGain = 1.0f;

	/** Builds the 12 spectral wave components (1 groundswell + 11 younger JONSWAP components). */
	void BuildSwellComponents(TArray<FSwashSwellComponent>& OutComponents) const;

	//~ Begin UWaterWavesBase Interface
	virtual float GetMaxWaveHeight() const override;
	virtual float GetWaveHeightAtPosition(const FVector& InPosition, float InWaterDepth, float InTime, FVector& OutNormal) const override;
	virtual float GetSimpleWaveHeightAtPosition(const FVector& InPosition, float InWaterDepth, float InTime) const override;
	virtual float GetWaveAttenuationFactor(const FVector& InPosition, float InWaterDepth, float InTargetWaveMaskDepth) const override;
	//~ End UWaterWavesBase Interface

#if WITH_EDITOR
	virtual void PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

private:
	void EnsureCacheValid() const;
	float EvaluateCnoidalHeightAt(const FVector2D& WorldMeters, float TimeSeconds) const;

	mutable TArray<FSwashSwellComponent> CachedComponents;
	mutable uint32 CachedHash = 0;
};

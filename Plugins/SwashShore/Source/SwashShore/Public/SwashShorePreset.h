#pragma once

#include "Engine/DataAsset.h"
#include "SwashSimulationTypes.h"
#include "SwashShorePreset.generated.h"

/** Reusable weather and spray settings, independent of a level's scene and texture bindings. */
UCLASS(BlueprintType)
class SWASHSHORE_API USwashShorePreset : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Swash")
	FSwashSwellSettings Swell;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Swash", meta = (ClampMin = "0"))
	float SwellGain = 1;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Swash")
	FSwashWindSettings Wind;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Swash")
	bool bSpray = true;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Swash", meta = (ClampMin = "0", ClampMax = "4"))
	float SprayGain = 1;
};

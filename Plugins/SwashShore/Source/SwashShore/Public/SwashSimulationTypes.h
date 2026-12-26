#pragma once

#include "CoreMinimal.h"
#include "SwashSimulationTypes.generated.h"

inline constexpr int32 SwashSprayLaunchCapacity = 6144;
inline constexpr int32 SwashSwellCount = 12;

USTRUCT(BlueprintType)
struct SWASHSHORE_API FSwashSwellSettings
{
	GENERATED_BODY()

	/** Significant wave height (m) on the offshore shelf (4 * std dev). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell", meta = (ClampMin = "0.0", ClampMax = "2.5"))
	float SignificantHeightMeters = 0.44f;

	/** Peak period of the primary groundswell (seconds). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell", meta = (ClampMin = "3.0", ClampMax = "18.0"))
	float PeriodSeconds = 7.7f;

	/** Mean propagation azimuth in degrees (0 = +X onshore, 90 = +Y alongshore). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell", meta = (ClampMin = "-60.0", ClampMax = "60.0"))
	float DirectionDegrees = -9.0f;

	/** Directional spreading s_max of the younger swell (25 = young swell, 75 = old swell). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell", meta = (ClampMin = "2.0", ClampMax = "100.0"))
	float Spreading = 25.0f;

	/** JONSWAP peak enhancement gamma for the younger swell. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell", meta = (ClampMin = "1.0", ClampMax = "12.0"))
	float Peakedness = 7.0f;

	/** Energy share of the regular groundswell (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell", meta = (ClampMin = "0.1", ClampMax = "1.0"))
	float Regularity = 0.90f;

	/** Crossing angle between groundswell and younger swell (degrees). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell", meta = (ClampMin = "0.0", ClampMax = "75.0"))
	float CrossingDegrees = 45.0f;

	/** Peak frequency ratio of the younger swell relative to the groundswell. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell", meta = (ClampMin = "1.0", ClampMax = "1.5"))
	float YoungPeakRatio = 1.15f;

	/** Offshore shelf depth (m) for cnoidal dispersion & Ursell number. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell", meta = (ClampMin = "0.5", ClampMax = "15.0"))
	float ShelfDepthMeters = 2.2f;
};

USTRUCT(BlueprintType)
struct SWASHSHORE_API FSwashWindSettings
{
	GENERATED_BODY()

	/** Wind speed at 10m elevation (m/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Wind", meta = (ClampMin = "0.5", ClampMax = "25.0"))
	float WindSpeed = 7.5f;

	/** Wind direction in degrees (0 = +X onshore). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Wind")
	float WindDirectionDegrees = -15.0f;

	/** Wind fetch distance (m). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Wind", meta = (ClampMin = "300.0", ClampMax = "200000.0"))
	float FetchMeters = 12000.0f;

	/** Tileable Tessendorf FFT patch size (m). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Wind", meta = (ClampMin = "8.0", ClampMax = "256.0"))
	float PatchSizeMeters = 36.0f;

	/** Horizontal choppy wave displacement scale. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Wind", meta = (ClampMin = "0.0", ClampMax = "2.5"))
	float ChoppyScale = 1.1f;
};

USTRUCT(BlueprintType)
struct SWASHSHORE_API FSwashWaterImpulse
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash")
	FVector2D WorldXYMeters = FVector2D::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash")
	float RadiusMeters = 1.0f;

	/** Water column lift in meters (positive splash / negative crater). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash")
	float LiftMeters = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash")
	FVector2D PushVelocity = FVector2D::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash")
	float RadialSpeed = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash")
	float FoamAmount = 0.0f;
};

USTRUCT(BlueprintType)
struct SWASHSHORE_API FSwashSandOp
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash")
	FVector2D WorldXYMeters = FVector2D::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash")
	float RadiusMeters = 1.5f;

	/** Sand height change in meters (+heap / -dig). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash")
	float DeltaMeters = 0.0f;
};

struct FSwashSwellComponent
{
	FVector4f Wave = FVector4f::Zero(); // kx, ky, omega, phase0
	FVector4f Amp = FVector4f::Zero();  // amp, speedFactor (c/h), dirX, dirY
};

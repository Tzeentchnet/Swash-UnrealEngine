#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SwashSimulationTypes.h"
#include "SwashShoreSimulationActor.generated.h"

class ADirectionalLight;
class ALandscapeProxy;
class AWaterBodyOcean;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UMaterialParameterCollection;
class UNiagaraComponent;
class UNiagaraSystem;
class USwashWaterWaves;
class USwashShorePreset;
class UWaterWavesBase;
class UTextureRenderTarget2D;
class FSwashSimulationGPUResources;

/** Spray launched by the surf, read back from the GPU a few frames late (diagnostics). */
USTRUCT(BlueprintType)
struct SWASHSHORE_API FSwashSprayStats
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Swash|Spray")
	int32 LastAttempts = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Swash|Spray")
	int32 LastDropped = 0;

	/** Launches in the last frame read back. */
	UPROPERTY(BlueprintReadOnly, Category = "Swash|Spray")
	int32 LastLaunches = 0;

	/** Most launches in one frame since the simulation started. */
	UPROPERTY(BlueprintReadOnly, Category = "Swash|Spray")
	int32 PeakLaunches = 0;

	/** Mean launches per frame over the frames read back. */
	UPROPERTY(BlueprintReadOnly, Category = "Swash|Spray")
	float MeanLaunches = 0.0f;

	/** Frames read back so far. */
	UPROPERTY(BlueprintReadOnly, Category = "Swash|Spray")
	int32 Samples = 0;

	/**
	 * Niagara's particle count for SpraySystem. For a GPU emitter this is the last GPU readback plus the spawns
	 * since, so it includes the per-frame spawn budget whether or not a spawn found a launch: it shows that the
	 * system runs, not how much spray is flying.
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Swash|Spray")
	int32 Particles = 0;
};

/**
 * Main simulation controller adapting Zicore/swash + Tessendorf FFT to Unreal Engine 5.8 Water & Landscape.
 * Samples ALandscapeProxy & solid coastal obstacles, runs the GPU shallow-water/surf/sand/FFT compute pipeline,
 * updates MPC_SwashShore, and synchronizes wave parameters with AWaterBodyOcean's USwashWaterWaves.
 */
UCLASS(Blueprintable)
class SWASHSHORE_API ASwashShoreSimulationActor : public AActor
{
	GENERATED_BODY()

public:
	ASwashShoreSimulationActor();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Domain", meta = (ClampMin = "16.0", ClampMax = "256.0"))
	float SimExtentMeters = 80.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Domain", meta = (ClampMin = "128", ClampMax = "1024"))
	int32 GridResolution = 512;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Domain")
	float SeaLevelZ = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell")
	FSwashSwellSettings SwellSettings;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Swell")
	float SwellGain = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Wind")
	FSwashWindSettings WindSettings;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Physics", meta = (ClampMin = "0.005", ClampMax = "0.08"))
	float ManningRoughness = 0.021f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Physics", meta = (ClampMin = "0.0", ClampMax = "0.05"))
	float CalmViscosity = 0.012f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Physics", meta = (ClampMin = "2.0", ClampMax = "16.0"))
	float RimMeters = 6.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Physics", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float SeepGain = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Foam", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float FoamGain = 1.15f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Foam", meta = (ClampMin = "1.0", ClampMax = "15.0"))
	float FoamLife = 6.0f;

	/** Spray thrown by the surf (rock hits, roller spill), drawn by SpraySystem. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Spray")
	bool bSpray = true;

	/** Scales the spray the surf makes on its own (upstream surfGain); 0 throws none. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Spray", meta = (ClampMin = "0.0", ClampMax = "4.0"))
	float SprayGain = 1.0f;

	/** Niagara system that draws the spray (NS_SwashSpray); its Swash Spray data interface reads this simulation. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Spray")
	TObjectPtr<UNiagaraSystem> SpraySystem = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Scene")
	TObjectPtr<ALandscapeProxy> TargetLandscape = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Scene")
	TObjectPtr<AWaterBodyOcean> TargetOcean = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Scene")
	TObjectPtr<UMaterialParameterCollection> TargetMPC = nullptr;

	/** Sun for the foam look (crescents, self-shadowing, glints). Found in the level if left empty. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Scene")
	TObjectPtr<ADirectionalLight> TargetSun = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|RenderTargets")
	TObjectPtr<UTextureRenderTarget2D> SurfaceRT = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|RenderTargets")
	TObjectPtr<UTextureRenderTarget2D> FoamRT = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|RenderTargets")
	TObjectPtr<UTextureRenderTarget2D> DriftRT = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|RenderTargets")
	TObjectPtr<UTextureRenderTarget2D> SandStateRT = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|RenderTargets")
	TObjectPtr<UTextureRenderTarget2D> FFTDisplacementRT = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|RenderTargets")
	TObjectPtr<UTextureRenderTarget2D> FFTNormalRT = nullptr;

	/** Breaking roller per cell: carrier velocity (m/s), local intensity on the face, strength. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|RenderTargets")
	TObjectPtr<UTextureRenderTarget2D> RollerRT = nullptr;

	/** Optional dynamic material instances to receive live render target bindings automatically. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Scene")
	TArray<TObjectPtr<UMaterialInstanceDynamic>> BoundMaterialInstances;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Simulation")
	bool bSimulateInEditor = true;

	UPROPERTY(BlueprintReadOnly, Category = "Swash|Simulation")
	double SimulatedTime = 0.0;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Swash|Scene")
	int32 SolidCells = 0;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Swash|Scene")
	int32 TerrainFallbackCells = 0;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "Swash|Scene")
	bool bTerrainStale = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Simulation")
	bool bPaused = false;

	UFUNCTION(BlueprintCallable, CallInEditor, Category = "Swash")
	void SingleStep() { StepSimulation(1.0f / 60.0f); }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swash|Scene")
	TObjectPtr<USwashShorePreset> Preset;

	UFUNCTION(BlueprintCallable, CallInEditor, Category = "Swash")
	void ApplyPreset();

#if WITH_EDITOR
	/** Apply the plugin's Coast assets to the assigned ocean, its Water Zone and the landscape. */
	UFUNCTION(CallInEditor, Category = "Swash")
	void ApplyCoastMaterialsAndTargets();
#endif

	/** Explicitly install ocean-owned Swash waves, preserving the previous source for restore. */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "Swash")
	void BindOceanWaves();

	UFUNCTION(BlueprintCallable, CallInEditor, Category = "Swash")
	void RestoreOceanWaves();

	static bool CanSimulate();

	/** Resets water & sand to initial sea-level equilibrium on the next step. */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "Swash")
	void ResetSimulation();

	/** Re-samples ALandscapeProxy and actors tagged "SwashSolid" into the GPU heightfields. */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "Swash")
	void CaptureTerrainAndSolids();

	/** Advances the GPU simulation by DeltaSeconds (clamped for stability). */
	UFUNCTION(BlueprintCallable, Category = "Swash")
	void StepSimulation(float DeltaSeconds);

	/** Adds a splash/wave/push impulse at a world XY location (in UE cm). */
	UFUNCTION(BlueprintCallable, Category = "Swash")
	void AddWaterImpulse(FVector WorldLocation, float RadiusCm = 120.0f, float LiftCm = 18.0f, FVector2D PushVelocityCmPerSec = FVector2D::ZeroVector, float RadialSpeedCmPerSec = 160.0f, float FoamAmount = 0.9f);

	/** Digs (negative) or heaps (positive) beach sand at a world XY location (in UE cm). */
	UFUNCTION(BlueprintCallable, Category = "Swash")
	void ModifySandHeight(FVector WorldLocation, float RadiusCm = 180.0f, float DeltaCm = -35.0f);

	/** Ensures all 7 output RenderTargets exist with the proper formats and resolutions. */
	UFUNCTION(BlueprintCallable, Category = "Swash")
	void EnsureRenderTargets();

	/** Updates MPC_SwashShore and any bound material instances (including TargetOcean's MID). */
	void PushMaterialParameters();

	/** Spray launched by the surf, read back from the GPU a few frames late. */
	UFUNCTION(BlueprintCallable, Category = "Swash|Spray")
	FSwashSprayStats GetSprayStats() const;

	/** The render-thread state of this simulation, for the spray data interface. */
	TSharedPtr<FSwashSimulationGPUResources, ESPMode::ThreadSafe> GetGPUResources() const { return GPUResources; }

	/** The Niagara component drawing SpraySystem, created on the first step. */
	UNiagaraComponent* GetSprayComponent() const { return SprayComponent; }

	//~ Begin AActor Interface
	virtual void BeginPlay() override;
	virtual void Destroyed() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool ShouldTickIfViewportsOnly() const override { return bSimulateInEditor; }
#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif
	//~ End AActor Interface

private:
	void DiscoverSun();
	void ValidateSettings();
	void PrepareRenderTargets();
	bool CanDriveDomain();
	bool DomainChanged() const;
	uint32 GetSolidSignature() const;
	void ReleaseWaveDriver();
	void UpdateSpectrumParameters();
	void SyncOceanWaves();
	void EnsureSprayComponent();
	FVector GetViewerLocation() const;

	UPROPERTY(Transient)
	TObjectPtr<UNiagaraComponent> SprayComponent = nullptr;

	TSharedPtr<FSwashSimulationGPUResources, ESPMode::ThreadSafe> GPUResources;
	UPROPERTY(Transient)
	TObjectPtr<USwashWaterWaves> CachedWaveAsset = nullptr;

	UPROPERTY()
	TObjectPtr<AWaterBodyOcean> BoundOcean;

	UPROPERTY()
	TObjectPtr<UWaterWavesBase> PreviousWaves;

	UPROPERTY()
	TObjectPtr<USwashWaterWaves> InstalledWaves;

	TWeakObjectPtr<USwashWaterWaves> DrivenWaves;
	TWeakObjectPtr<ALandscapeProxy> CapturedLandscape;
	FVector CapturedOrigin = FVector::ZeroVector;
	float CapturedExtent = 0;
	float CapturedSeaLevel = 0;
	double NextSceneCheck = 0;
	uint32 CapturedSolids = 0;
	FSwashWindSettings LastWind;
	float LastShelfDepth = 0;
	bool bReportedConflict = false;
	TArray<float> CachedTerrainMeters;
	TArray<float> CachedSolidsMeters;
	TArray<FSwashWaterImpulse> PendingImpulses;
	TArray<FSwashSandOp> PendingSandOps;

	bool bPendingReset = true;
	bool bPendingTerrainUpload = true;
	bool bPendingFFTReinit = true;
	float DriftClock = 0.0f;
	uint32 PrevDriftHalf = 0u;
};

#include "SwashShoreSimulationActor.h"
#include "SwashFoamTextures.h"
#include "SwashShorePreset.h"
#if WITH_EDITOR
#include "WaterZoneActor.h"
#include "WaterMeshComponent.h"
#endif
#include "SwashSimulationRenderer.h"
#include "SwashWaterWaves.h"

#include "Algo/AnyOf.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "LandscapeProxy.h"
#include "LandscapeSubsystem.h"
#include "GlobalShader.h"
#include "Misc/App.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialParameterCollection.h"
#include "NiagaraComponent.h"
#include "NiagaraEmitterInstance.h"
#include "NiagaraSystemInstance.h"
#include "NiagaraSystemInstanceController.h"
#include "NiagaraSystem.h"
#include "WaterBodyOceanActor.h"
#include "WaterBodyOceanComponent.h"

static constexpr float SwashDriftPeriodSeconds = 2.4f;



ASwashShoreSimulationActor::ASwashShoreSimulationActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);
}

void ASwashShoreSimulationActor::BeginPlay()
{
	Super::BeginPlay();

	ResetSimulation();
}

bool ASwashShoreSimulationActor::CanSimulate()
{
	return FApp::CanEverRender() && !GUsingNullRHI && GMaxRHIFeatureLevel >= ERHIFeatureLevel::SM5
		&& GMaxRHIShaderPlatform < SP_NumPlatforms && GGlobalShaderMap[GMaxRHIShaderPlatform] != nullptr;
}

bool ASwashShoreSimulationActor::CanDriveDomain()
{
	if (!GetWorld() || !CanSimulate())
	{
		return false;
	}
	// Only game-thread callers register. Prefer a game world to an editor preview sharing saved targets.
	static TArray<TWeakObjectPtr<ASwashShoreSimulationActor>> Active;
	Active.RemoveAll([](const auto& Entry)
	{
		return !Entry.IsValid() || !Entry->GetWorld() || Entry->IsActorBeingDestroyed();
	});
	bool bConflict = false;
	const UTextureRenderTarget2D* Targets[] = { SurfaceRT, FoamRT, DriftRT, SandStateRT, FFTDisplacementRT, FFTNormalRT, RollerRT };
	for (const auto& Entry : Active)
	{
		const ASwashShoreSimulationActor* Other = Entry.Get();
		if (Other == this) { continue; }
		const bool bSameWorld = Other->GetWorld() == GetWorld();
		const bool bShared = Algo::AnyOf(Targets, [Other](const UTextureRenderTarget2D* RT)
		{
			return RT && (RT == Other->SurfaceRT || RT == Other->FoamRT || RT == Other->DriftRT
				|| RT == Other->SandStateRT || RT == Other->FFTDisplacementRT || RT == Other->FFTNormalRT || RT == Other->RollerRT);
		});
		if ((bSameWorld || bShared) && (!GetWorld()->IsGameWorld() || Other->GetWorld()->IsGameWorld()))
		{
			bConflict = true;
			break;
		}
	}
	if (!bConflict) { Active.AddUnique(this); }
	else { Active.Remove(this); }
	if (bConflict && !bReportedConflict)
	{
		UE_LOG(LogTemp, Warning, TEXT("SwashShore: %s paused. Only one domain per world and per render target set is supported."), *GetPathName());
	}
	bReportedConflict = bConflict;
	return !bConflict;
}

void ASwashShoreSimulationActor::ValidateSettings()
{
	GridResolution = FMath::Clamp(GridResolution, 128, 1024);
	auto Limit = [](float& Value, float Min, float Max)
	{
		Value = FMath::IsFinite(Value) ? FMath::Clamp(Value, Min, Max) : Min;
	};
	Limit(SimExtentMeters, 16, 256);
	if (!FMath::IsFinite(SeaLevelZ)) { SeaLevelZ = 0; }
	Limit(SwellSettings.SignificantHeightMeters, 0, 2.5f);
	Limit(SwellSettings.PeriodSeconds, 3, 18);
	Limit(SwellSettings.DirectionDegrees, -60, 60);
	Limit(SwellSettings.Spreading, 2, 100);
	Limit(SwellSettings.Peakedness, 1, 12);
	Limit(SwellSettings.Regularity, 0.1f, 1);
	Limit(SwellSettings.CrossingDegrees, 0, 75);
	Limit(SwellSettings.YoungPeakRatio, 1, 1.5f);
	Limit(SwellSettings.ShelfDepthMeters, 0.5f, 15);
	Limit(SwellGain, 0, 100);
	Limit(WindSettings.WindSpeed, 0.5f, 25);
	if (!FMath::IsFinite(WindSettings.WindDirectionDegrees)) { WindSettings.WindDirectionDegrees = 0; }
	Limit(WindSettings.FetchMeters, 300, 200000);
	Limit(WindSettings.PatchSizeMeters, 8, 256);
	Limit(WindSettings.ChoppyScale, 0, 2.5f);
	Limit(ManningRoughness, 0.005f, 0.08f);
	Limit(CalmViscosity, 0, 0.05f);
	Limit(RimMeters, 2, 16);
	Limit(SeepGain, 0, 3);
	Limit(FoamGain, 0, 3);
	Limit(FoamLife, 1, 15);
	Limit(SprayGain, 0, 4);
}

void ASwashShoreSimulationActor::EnsureSprayComponent()
{
	const bool bWanted = bSpray && SpraySystem != nullptr && GetWorld() != nullptr;
	if (!bWanted)
	{
		if (SprayComponent && SprayComponent->IsActive())
		{
			SprayComponent->Deactivate();
		}
		return;
	}
	if (!SprayComponent)
	{
		// Transient, so neither the editor nor the map keeps it: every simulation makes its own on its first step.
		SprayComponent = NewObject<UNiagaraComponent>(this, TEXT("SprayComponent"), RF_Transient);
		SprayComponent->SetupAttachment(GetRootComponent());
		SprayComponent->SetAutoActivate(false);
		SprayComponent->SetAsset(SpraySystem);
		SprayComponent->RegisterComponent();
	}
	else if (SprayComponent->GetAsset() != SpraySystem)
	{
		SprayComponent->SetAsset(SpraySystem);
	}
	if (!SprayComponent->IsActive())
	{
		SprayComponent->Activate(true);
	}
}

FVector ASwashShoreSimulationActor::GetViewerLocation() const
{
	// The spray is sampled finely around the viewer: the camera of the last frame drawn, in the game and the editor.
	if (const UWorld* World = GetWorld())
	{
		if (World->ViewLocationsRenderedLastFrame.Num() > 0)
		{
			return World->ViewLocationsRenderedLastFrame[0];
		}
	}
	return GetActorLocation() + FVector(0.0, 0.0, SeaLevelZ + 300.0);
}

FSwashSprayStats ASwashShoreSimulationActor::GetSprayStats() const
{
	FSwashSprayStats Stats;
	if (GPUResources.IsValid())
	{
		Stats.LastAttempts = int32(GPUResources->SprayLastAttempts.load());
		Stats.LastLaunches = FMath::Min(Stats.LastAttempts, SwashSprayLaunchCapacity);
		Stats.LastDropped = Stats.LastAttempts - Stats.LastLaunches;
		Stats.PeakLaunches = int32(GPUResources->SprayPeakLaunches.load());
		const uint32 Samples = GPUResources->SpraySamples.load();
		Stats.Samples = int32(Samples);
		Stats.MeanLaunches = Samples > 0 ? float(double(GPUResources->SpraySampledLaunches.load()) / double(Samples)) : 0.0f;
	}
	if (SprayComponent)
	{
		if (FNiagaraSystemInstanceControllerConstPtr Controller = SprayComponent->GetSystemInstanceController())
		{
			if (FNiagaraSystemInstance* Instance = Controller->GetSystemInstance_Unsafe())
			{
				for (const FNiagaraEmitterInstanceRef& Emitter : Instance->GetEmitters())
				{
					Stats.Particles += Emitter->GetNumParticles();
				}
			}
		}
	}
	return Stats;
}

void ASwashShoreSimulationActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (BoundOcean) { RestoreOceanWaves(); }
	ReleaseWaveDriver();
	if (SprayComponent)
	{
		SprayComponent->DestroyComponent();
		SprayComponent = nullptr;
	}
	if (GPUResources.IsValid())
	{
		TSharedPtr<FSwashSimulationGPUResources, ESPMode::ThreadSafe> ResCopy = GPUResources;
		ENQUEUE_RENDER_COMMAND(SwashReleaseResources)(
			[ResCopy](FRHICommandListImmediate& RHICmdList)
			{
				ResCopy->ReleaseAll();
			});
	}
	GPUResources.Reset();
	bPendingTerrainUpload = true;
	bPendingFFTReinit = true;
	Super::EndPlay(EndPlayReason);
}

void ASwashShoreSimulationActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (BoundOcean && BoundOcean != TargetOcean) { RestoreOceanWaves(); }
	if (DrivenWaves.IsValid() && (!IsValid(TargetOcean) || TargetOcean->GetWaterWaves() != DrivenWaves.Get()))
	{
		ReleaseWaveDriver();
	}
	if (!bPaused) { StepSimulation(DeltaSeconds); }
}

void ASwashShoreSimulationActor::DiscoverSun()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (!TargetSun)
	{
		// Prefer the light that drives the sky atmosphere; otherwise the first directional light.
		for (TActorIterator<ADirectionalLight> It(World); It; ++It)
		{
			const UDirectionalLightComponent* Comp = Cast<UDirectionalLightComponent>(It->GetLightComponent());
			if (!TargetSun || (Comp && Comp->IsUsedAsAtmosphereSunLight()))
			{
				TargetSun = *It;
			}
		}
	}
}

static UTextureRenderTarget2D* EnsureRT(
	UObject* Outer,
	TObjectPtr<UTextureRenderTarget2D>& Slot,
	const TCHAR* Name,
	int32 Size,
	ETextureRenderTargetFormat Format,
	TextureAddress AddressMode)
{
	if (Slot && Slot->SizeX == Size && Slot->SizeY == Size && Slot->RenderTargetFormat == Format)
	{
		return Slot;
	}
	if (!Slot)
	{
		Slot = NewObject<UTextureRenderTarget2D>(Outer, Name, RF_Transient);
	}
	Slot->RenderTargetFormat = Format;
	Slot->ClearColor = FLinearColor::Black;
	Slot->bAutoGenerateMips = false;
	Slot->bCanCreateUAV = false;
	Slot->AddressX = AddressMode;
	Slot->AddressY = AddressMode;
	Slot->Filter = TF_Bilinear;
	Slot->InitAutoFormat(Size, Size);
	Slot->UpdateResourceImmediate(true);
	return Slot;
}

void ASwashShoreSimulationActor::EnsureRenderTargets()
{
	if (!CanDriveDomain()) { return; }
	ValidateSettings();
	PrepareRenderTargets();
}

void ASwashShoreSimulationActor::PrepareRenderTargets()
{
	const int32 GridSize = GridResolution;
	EnsureRT(this, SurfaceRT, TEXT("RT_SwashSurface"), GridSize, RTF_RGBA32f, TA_Clamp);
	EnsureRT(this, FoamRT, TEXT("RT_SwashFoam"), GridSize, RTF_RGBA16f, TA_Clamp);
	EnsureRT(this, DriftRT, TEXT("RT_SwashDrift"), GridSize, RTF_RGBA32f, TA_Clamp);
	EnsureRT(this, SandStateRT, TEXT("RT_SwashSandState"), GridSize, RTF_RGBA16f, TA_Clamp);
	EnsureRT(this, FFTDisplacementRT, TEXT("RT_SwashFFTDisp"), FSwashSimulationGPUResources::FFTSize, RTF_RGBA16f, TA_Wrap);
	EnsureRT(this, FFTNormalRT, TEXT("RT_SwashFFTNormal"), FSwashSimulationGPUResources::FFTSize, RTF_RGBA16f, TA_Wrap);
	EnsureRT(this, RollerRT, TEXT("RT_SwashRoller"), GridSize, RTF_RGBA16f, TA_Clamp);
}

void ASwashShoreSimulationActor::ResetSimulation()
{
	bPendingReset = true;
	SimulatedTime = 0.0f;
	DriftClock = 0.0f;
	PrevDriftHalf = 0;
}

bool ASwashShoreSimulationActor::DomainChanged() const
{
	return CachedTerrainMeters.Num() != GridResolution * GridResolution || CapturedOrigin != GetActorLocation()
		|| CapturedExtent != SimExtentMeters || CapturedSeaLevel != SeaLevelZ
		|| CapturedLandscape.IsStale() || CapturedLandscape.Get() != TargetLandscape;
}

uint32 ASwashShoreSimulationActor::GetSolidSignature() const
{
	uint32 Hash = 0;
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		if (It->ActorHasTag(TEXT("SwashSolid")))
		{
			const FBox Bounds = It->GetComponentsBoundingBox(true);
			Hash ^= HashCombine(GetTypeHash(It->GetUniqueID()), HashCombine(GetTypeHash(It->GetActorRotation().Euler()),
				HashCombine(GetTypeHash(Bounds.Min), GetTypeHash(Bounds.Max))));
		}
	}
	return Hash;
}

void ASwashShoreSimulationActor::CaptureTerrainAndSolids()
{
	ValidateSettings();
	const int32 GridSize = GridResolution;
	TerrainFallbackCells = 0;
	CapturedOrigin = GetActorLocation();
	CapturedExtent = SimExtentMeters;
	CapturedSeaLevel = SeaLevelZ;
	CapturedLandscape = TargetLandscape;
	bTerrainStale = false;
	ResetSimulation();
	CachedTerrainMeters.SetNumUninitialized(GridSize * GridSize);
	CachedSolidsMeters.Init(-1000.0f, GridSize * GridSize);

	const FVector OriginCm = GetActorLocation();
	const float ExtentCm = SimExtentMeters * 100.0f;
	const float DxCm = ExtentCm / float(GridSize);

	UWorld* World = GetWorld();

#if WITH_EDITOR
	if (World && !World->IsGameWorld())
	{
		CapturedSolids = GetSolidSignature();
		if (ULandscapeSubsystem* Landscapes = World->GetSubsystem<ULandscapeSubsystem>())
		{
			auto& Changes = Landscapes->OnLandscapeProxyComponentDataChanged();
			Changes.RemoveAll(this);
			Changes.AddWeakLambda(this, [this](ALandscapeProxy* Proxy, const FLandscapeProxyComponentDataChangedParams&)
			{
				if (Proxy == TargetLandscape) { bTerrainStale = true; }
			});
		}
	}
#endif

	// Gather coastal boulders/obstacles tagged "SwashSolid"
	TArray<AActor*> SolidActors;
	TArray<FBox2D> SolidBoxes;
	if (World)
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Actor = *It;
			if (Actor && Actor->Tags.Contains(TEXT("SwashSolid")))
			{
				FBox Bounds = Actor->GetComponentsBoundingBox(true);
				if (Bounds.IsValid)
				{
					SolidActors.Add(Actor);
					SolidBoxes.Add(FBox2D(FVector2D(Bounds.Min.X, Bounds.Min.Y), FVector2D(Bounds.Max.X, Bounds.Max.Y)));
				}
			}
		}
	}

	const float SeaMeters = SeaLevelZ * 0.01f;
	for (int32 j = 0; j < GridSize; ++j)
	{
		const float WorldY = OriginCm.Y + (float(j) + 0.5f - 0.5f * float(GridSize)) * DxCm;
		for (int32 i = 0; i < GridSize; ++i)
		{
			const float WorldX = OriginCm.X + (float(i) + 0.5f - 0.5f * float(GridSize)) * DxCm;
			float TerrainM = SeaMeters - 2.0f;

			if (IsValid(TargetLandscape))
			{
				TOptional<float> H = TargetLandscape->GetHeightAtLocation(FVector(WorldX, WorldY, OriginCm.Z));
				if (H.IsSet())
				{
					TerrainM = H.GetValue() * 0.01f;
				}
				else { ++TerrainFallbackCells; }
			}
			else
			{
				++TerrainFallbackCells;
				// Fallback analytical gentle beach if no landscape is present yet
				float LocalXM = (WorldX - OriginCm.X) * 0.01f;
				TerrainM = SeaMeters + LocalXM * 0.08f;
			}

			const int32 Idx = j * GridSize + i;
			CachedTerrainMeters[Idx] = TerrainM;

			// Sample boulders only inside their 2D AABB
			if (World && SolidBoxes.Num() > 0)
			{
				FVector2D P2D(WorldX, WorldY);
				bool bInsideAny = false;
				for (const FBox2D& Box : SolidBoxes)
				{
					if (Box.IsInside(P2D))
					{
						bInsideAny = true;
						break;
					}
				}
				if (bInsideAny)
				{
					FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(SwashSolidTrace), true);
					TArray<FHitResult> Hits;
					World->LineTraceMultiByChannel(
						Hits,
						FVector(WorldX, WorldY, OriginCm.Z + 3000.0f),
						FVector(WorldX, WorldY, TerrainM * 100.0f - 100.0f),
						ECC_WorldStatic,
						QueryParams);
					for (const FHitResult& Hit : Hits)
					{
						if (Hit.GetActor() && Hit.GetActor()->Tags.Contains(TEXT("SwashSolid")))
						{
							CachedSolidsMeters[Idx] = FMath::Max(CachedSolidsMeters[Idx], float(Hit.ImpactPoint.Z) * 0.01f);
						}
					}
				}
			}
		}
	}

	SolidCells = 0;
	float SolidTop = -1000.0f;
	for (const float Top : CachedSolidsMeters)
	{
		SolidCells += Top > -999.0f;
		SolidTop = FMath::Max(SolidTop, Top);
	}
	UE_LOG(LogTemp, Display, TEXT("SwashShore: captured terrain and %d solid actors (%d cells, highest top %.2f m)"), SolidActors.Num(), SolidCells, SolidTop);

	if (TerrainFallbackCells || (SolidActors.Num() && !SolidCells))
	{
		UE_LOG(LogTemp, Warning, TEXT("SwashShore: %d fallback terrain samples, %d occupied solid cells. Check scene bindings and collision."), TerrainFallbackCells, SolidCells);
	}
	bPendingTerrainUpload = true;
}

void ASwashShoreSimulationActor::ReleaseWaveDriver()
{
	if (DrivenWaves.IsValid() && DrivenWaves->Driver.Get() == CachedWaveAsset)
	{
		DrivenWaves->Driver.Reset();
	}
	DrivenWaves.Reset();
}

void ASwashShoreSimulationActor::Destroyed()
{
	if (BoundOcean) { RestoreOceanWaves(); }
	ReleaseWaveDriver();
	Super::Destroyed();
}

void ASwashShoreSimulationActor::RestoreOceanWaves()
{
	ReleaseWaveDriver();
	Modify();
	if (IsValid(BoundOcean) && InstalledWaves && BoundOcean->GetWaterWaves() == InstalledWaves)
	{
		BoundOcean->Modify();
		BoundOcean->SetWaterWaves(PreviousWaves);
	}
	BoundOcean = nullptr;
	PreviousWaves = nullptr;
	InstalledWaves = nullptr;
}

void ASwashShoreSimulationActor::ApplyPreset()
{
	if (!Preset) { return; }
	Modify();
	SwellSettings = Preset->Swell;
	SwellGain = Preset->SwellGain;
	WindSettings = Preset->Wind;
	bSpray = Preset->bSpray;
	SprayGain = Preset->SprayGain;
	ValidateSettings();
}

#if WITH_EDITOR
void ASwashShoreSimulationActor::ApplyCoastMaterialsAndTargets()
{
	auto* Ocean = IsValid(TargetOcean) ? TargetOcean->GetWaterBodyComponent() : nullptr;
	AWaterZone* Zone = Ocean ? Ocean->GetWaterZone() : nullptr;
	if (!Zone || !Zone->GetWaterMeshComponent() || !IsValid(TargetLandscape) || Zone->GetWorld() != GetWorld()
		|| TargetLandscape->GetWorld() != GetWorld() || !CanDriveDomain())
	{
		UE_LOG(LogTemp, Warning, TEXT("SwashShore: assign an ocean with a Water Zone and a Landscape first."));
		return;
	}
	// Resolve the entire set before making any changes to the level.
	const FString Root = TEXT("/SwashShore/Generated/Coast");
	auto Load = [&Root]<typename T>(TObjectPtr<T>& Out, const TCHAR* Name)
	{
		const FString Path = (Root / Name) + TEXT(".") + Name;
		Out = LoadObject<T>(nullptr, *Path);
		return Out != nullptr;
	};
	TObjectPtr<UMaterialInterface> OceanMat, BeachMat;
	TObjectPtr<UMaterialParameterCollection> Collection;
	TObjectPtr<UNiagaraSystem> Spray;
	TObjectPtr<UTextureRenderTarget2D> Surface, Foam, Drift, Sand, Disp, Normal, Roller;
	if (!Load(OceanMat, TEXT("M_SwashOcean")) || !Load(BeachMat, TEXT("M_SwashBeachLandscape"))
		|| !Load(Collection, TEXT("MPC_SwashShore")) || !Collection->GetParameterId(TEXT("SwashSpectrum")).IsValid()
		|| !Load(Spray, TEXT("NS_SwashSpray")) || !Load(Surface, TEXT("RT_SwashSurface")) || !Load(Foam, TEXT("RT_SwashFoam"))
		|| !Load(Drift, TEXT("RT_SwashDrift")) || !Load(Sand, TEXT("RT_SwashSandState")) || !Load(Disp, TEXT("RT_SwashFFTDisp"))
		|| !Load(Normal, TEXT("RT_SwashFFTNormal")) || !Load(Roller, TEXT("RT_SwashRoller")))
	{
		UE_LOG(LogTemp, Error, TEXT("SwashShore: incomplete Coast assets. Scene bindings unchanged."));
		return;
	}
	Modify();
	TargetMPC = Collection;
	SpraySystem = Spray;
	SurfaceRT = Surface;
	FoamRT = Foam;
	DriftRT = Drift;
	SandStateRT = Sand;
	FFTDisplacementRT = Disp;
	FFTNormalRT = Normal;
	RollerRT = Roller;
	Ocean->Modify();
	Ocean->SetWaterMaterial(OceanMat);
	Zone->GetWaterMeshComponent()->Modify();
	Zone->GetWaterMeshComponent()->FarDistanceMaterial = OceanMat;
	Zone->MarkForRebuild(EWaterZoneRebuildFlags::All);
	TargetLandscape->Modify();
	TargetLandscape->LandscapeMaterial = BeachMat;
	FPropertyChangedEvent Event(ALandscapeProxy::StaticClass()->FindPropertyByName(
		GET_MEMBER_NAME_CHECKED(ALandscapeProxy, LandscapeMaterial)));
	TargetLandscape->PostEditChangeProperty(Event);
	bTerrainStale = true;
}
#endif

void ASwashShoreSimulationActor::BindOceanWaves()
{
	if (!IsValid(TargetOcean) || TargetOcean->GetWorld() != GetWorld() || !CanDriveDomain()) { return; }
	RestoreOceanWaves();
	BoundOcean = TargetOcean;
	BoundOcean->Modify();
	PreviousWaves = BoundOcean->GetWaterWaves();
	InstalledWaves = NewObject<USwashWaterWaves>(BoundOcean, NAME_None, RF_Transactional);
	ValidateSettings();
	InstalledWaves->SwellSettings = SwellSettings;
	InstalledWaves->SwellGain = SwellGain;
	BoundOcean->SetWaterWaves(InstalledWaves);
	SyncOceanWaves();
}

void ASwashShoreSimulationActor::SyncOceanWaves()
{
	if (BoundOcean && BoundOcean != TargetOcean) { RestoreOceanWaves(); }
	if (!CachedWaveAsset)
	{
		CachedWaveAsset = NewObject<USwashWaterWaves>(this, NAME_None, RF_Transient);
	}
	CachedWaveAsset->SwellSettings = SwellSettings;
	CachedWaveAsset->SwellGain = SwellGain;
	CachedWaveAsset->SimulationTime = SimulatedTime;
	USwashWaterWaves* Source = IsValid(TargetOcean) ? Cast<USwashWaterWaves>(TargetOcean->GetWaterWaves()) : nullptr;
	if (DrivenWaves.Get() != Source) { ReleaseWaveDriver(); }
	if (Source && Source->GetOuter() == TargetOcean && TargetOcean->GetWorld() == GetWorld())
	{
		DrivenWaves = Source;
		Source->Driver = CachedWaveAsset;
	}
}

void ASwashShoreSimulationActor::AddWaterImpulse(FVector WorldLocation, float RadiusCm, float LiftCm, FVector2D PushVelocityCmPerSec, float RadialSpeedCmPerSec, float FoamAmount)
{
	FSwashWaterImpulse Imp;
	Imp.WorldXYMeters = FVector2D(WorldLocation.X * 0.01f, WorldLocation.Y * 0.01f);
	Imp.RadiusMeters = FMath::Max(RadiusCm * 0.01f, 0.1f);
	Imp.LiftMeters = LiftCm * 0.01f;
	Imp.PushVelocity = PushVelocityCmPerSec * 0.01f;
	Imp.RadialSpeed = RadialSpeedCmPerSec * 0.01f;
	Imp.FoamAmount = FoamAmount;
	PendingImpulses.Add(Imp);
}

void ASwashShoreSimulationActor::ModifySandHeight(FVector WorldLocation, float RadiusCm, float DeltaCm)
{
	FSwashSandOp Op;
	Op.WorldXYMeters = FVector2D(WorldLocation.X * 0.01f, WorldLocation.Y * 0.01f);
	Op.RadiusMeters = FMath::Max(RadiusCm * 0.01f, 0.1f);
	Op.DeltaMeters = DeltaCm * 0.01f;
	PendingSandOps.Add(Op);
}

void ASwashShoreSimulationActor::PushMaterialParameters()
{
	UWorld* World = GetWorld();
	const FVector OriginCm = GetActorLocation();
	const float ExtentCm = SimExtentMeters * 100.0f;
	const float Phase = FMath::Fmod(DriftClock, SwashDriftPeriodSeconds) / SwashDriftPeriodSeconds;
	// Phase A restarts at Phase 0, B at 0.5. The foam look reads weightB = 1 - DriftMix = |1 - 2 Phase|
	// (upstream driftMix): all weight on B when A restarts and on A when B restarts. foam_phase_weight
	// times each patch's switch against this linear ramp.
	const float DriftMix = 1.0f - FMath::Abs(1.0f - 2.0f * Phase);

	// Sun for the foam look: unit vector towards the sun, and its colour times illuminance (lux).
	FVector SunDir(0.26f, -0.08f, 0.96f);
	FLinearColor SunRadiance(10.0f, 9.2f, 8.1f, 1.0f);
	if (TargetSun)
	{
		if (const ULightComponent* SunComp = TargetSun->GetLightComponent())
		{
			SunDir = -SunComp->GetDirection();
			SunRadiance = SunComp->GetColoredLightBrightness() * (SunComp->IsVisible() ? 1.0f : 0.0f);
		}
	}

	if (World && TargetMPC)
	{
		UpdateSpectrumParameters();
		UKismetMaterialLibrary::SetVectorParameterValue(
			World, TargetMPC, TEXT("SimOriginAndExtent"),
			FLinearColor(OriginCm.X, OriginCm.Y, ExtentCm, float(GridResolution)));
		UKismetMaterialLibrary::SetVectorParameterValue(
			World, TargetMPC, TEXT("SeaLevelAndTime"),
			FLinearColor(SeaLevelZ, SimulatedTime, SwellSettings.SignificantHeightMeters * SwellGain * 100.0f, SwellSettings.PeriodSeconds));
		UKismetMaterialLibrary::SetVectorParameterValue(
			World, TargetMPC, TEXT("DriftAndFoamParams"),
			FLinearColor(DriftMix, RimMeters * 100.0f, WindSettings.PatchSizeMeters * 100.0f, FoamGain));
		UKismetMaterialLibrary::SetVectorParameterValue(
			World, TargetMPC, TEXT("SunDirection"),
			FLinearColor(float(SunDir.X), float(SunDir.Y), float(SunDir.Z), 0.0f));
		UKismetMaterialLibrary::SetVectorParameterValue(
			World, TargetMPC, TEXT("SunRadiance"), SunRadiance);
	}

	// Baked once per process the first time any simulation pushes its parameters (blocks well under a second).
	USwashFoamTextureSubsystem* FoamTextures = USwashFoamTextureSubsystem::Get();
	if (FoamTextures && !FoamTextures->EnsureBaked())
	{
		FoamTextures = nullptr;
	}

	auto BindToMID = [this, FoamTextures](UMaterialInstanceDynamic* MID)
	{
		if (!MID)
		{
			return;
		}
		if (FoamTextures)
		{
			MID->SetTextureParameterValue(TEXT("SwashFoamLaceTex"), FoamTextures->Lace);
			MID->SetTextureParameterValue(TEXT("SwashFoamRaftTex"), FoamTextures->Raft);
			MID->SetTextureParameterValue(TEXT("SwashFoamDomeTex"), FoamTextures->Dome);
			MID->SetTextureParameterValue(TEXT("SwashFoamResponseTex"), FoamTextures->Response);
		}
		if (SurfaceRT) { MID->SetTextureParameterValue(TEXT("SwashSurfaceTex"), SurfaceRT); }
		if (FoamRT) { MID->SetTextureParameterValue(TEXT("SwashFoamTex"), FoamRT); }
		if (DriftRT) { MID->SetTextureParameterValue(TEXT("SwashDriftTex"), DriftRT); }
		if (SandStateRT) { MID->SetTextureParameterValue(TEXT("SwashSandStateTex"), SandStateRT); }
		if (FFTDisplacementRT) { MID->SetTextureParameterValue(TEXT("SwashFFTDispTex"), FFTDisplacementRT); }
		if (FFTNormalRT) { MID->SetTextureParameterValue(TEXT("SwashFFTNormalTex"), FFTNormalRT); }
		if (RollerRT) { MID->SetTextureParameterValue(TEXT("SwashRollerTex"), RollerRT); }
	};

	if (IsValid(TargetOcean) && TargetOcean->GetWorld() == World && TargetOcean->GetWaterBodyComponent())
	{
		BindToMID(TargetOcean->GetWaterBodyComponent()->GetWaterMaterialInstance());
	}
	for (UMaterialInstanceDynamic* MID : BoundMaterialInstances)
	{
		BindToMID(MID);
	}
}

void ASwashShoreSimulationActor::UpdateSpectrumParameters()
{
	// Legacy demo collections only expose significant height and period.
	if (!CachedWaveAsset || !TargetMPC->GetParameterId(TEXT("SwashSpectrum")).IsValid()) { return; }
	UKismetMaterialLibrary::SetVectorParameterValue(GetWorld(), TargetMPC, TEXT("SwashSpectrum"),
		FLinearColor(SwellSettings.ShelfDepthMeters, SwellGain, 0, 0));
	int32 Index = 0;
	for (const auto& Component : CachedWaveAsset->GetSwellComponents())
	{
		const FVector4f& W = Component.Wave;
		const FName Name(*FString::Printf(TEXT("SwashWave%d"), Index++));
		UKismetMaterialLibrary::SetVectorParameterValue(GetWorld(), TargetMPC, Name,
			FLinearColor(W.X, W.Y, Component.Amp.X, W.W - float(FMath::Fmod(W.Z * SimulatedTime, UE_TWO_PI))));
	}
}

void ASwashShoreSimulationActor::StepSimulation(float DeltaSeconds)
{
	if (!FMath::IsFinite(DeltaSeconds) || DeltaSeconds <= 0 || !CanDriveDomain()) { return; }
	ValidateSettings();
	if (!GPUResources.IsValid())
	{
		GPUResources = MakeShared<FSwashSimulationGPUResources, ESPMode::ThreadSafe>();
	}
	DiscoverSun();
	PrepareRenderTargets();
	if (DomainChanged()) { CaptureTerrainAndSolids(); }
#if WITH_EDITOR
	if (!GetWorld()->IsGameWorld() && FPlatformTime::Seconds() >= NextSceneCheck)
	{
		NextSceneCheck = FPlatformTime::Seconds() + 0.5;
		bTerrainStale |= CapturedSolids != GetSolidSignature();
	}
#endif
	bPendingFFTReinit |= LastWind.WindSpeed != WindSettings.WindSpeed
		|| LastWind.FetchMeters != WindSettings.FetchMeters || LastWind.PatchSizeMeters != WindSettings.PatchSizeMeters
		|| LastWind.WindDirectionDegrees != WindSettings.WindDirectionDegrees || LastShelfDepth != SwellSettings.ShelfDepthMeters;
	LastWind = WindSettings;
	LastShelfDepth = SwellSettings.ShelfDepthMeters;

	const float FrameDt = FMath::Min(DeltaSeconds, 1.0f / 24.0f);
	const float Dx = SimExtentMeters / float(FMath::Max(GridResolution, 64));
	const float MaxDepth = FMath::Max(SwellSettings.ShelfDepthMeters + 2.0f, 4.5f);
	const float WaveSpeed = FMath::Sqrt(9.81f * MaxDepth);
	const int32 MinSubSteps = FMath::CeilToInt((WaveSpeed * FrameDt) / (0.45f * Dx));
	const int32 SubSteps = FMath::Clamp(MinSubSteps, 4, 16);

	DriftClock += FrameDt;
	const uint32 HalfIndex = uint32(FMath::FloorToInt(DriftClock / (0.5f * SwashDriftPeriodSeconds)));
	uint32 DriftResetMask = 0u;
	if (HalfIndex != PrevDriftHalf)
	{
		DriftResetMask = ((HalfIndex & 1u) == 0u) ? 1u : 2u;
		PrevDriftHalf = HalfIndex;
	}

	SimulatedTime += FrameDt;
	SyncOceanWaves();

	FSwashSimulationFrameInput FrameInput;
	FrameInput.GridSize = GridResolution;
	FrameInput.SimExtentMeters = SimExtentMeters;
	FrameInput.SimOriginMeters = FVector2f(float(GetActorLocation().X) * 0.01f, float(GetActorLocation().Y) * 0.01f);
	FrameInput.FrameDt = FrameDt;
	FrameInput.SimTime = SimulatedTime;
	FrameInput.SeaLevelMeters = SeaLevelZ * 0.01f;
	FrameInput.Gravity = 9.81f;
	FrameInput.Manning = ManningRoughness;
	FrameInput.CalmViscosity = CalmViscosity;
	FrameInput.RimMeters = RimMeters;
	FrameInput.SwellGain = SwellGain;
	FrameInput.ShelfDepthMeters = SwellSettings.ShelfDepthMeters;
	FrameInput.SeepGain = SeepGain;
	FrameInput.FoamGain = FoamGain;
	FrameInput.FoamLife = FoamLife;
	FrameInput.DriftResetMask = DriftResetMask;
	FrameInput.bReset = bPendingReset;
	FrameInput.bReinitFFT = bPendingFFTReinit;
	FrameInput.SubSteps = SubSteps;
	FrameInput.WindSettings = WindSettings;

	EnsureSprayComponent();
	FrameInput.bSprayEnabled = bSpray && SprayGain > 0.0f;
	FrameInput.SprayGain = SprayGain;
	FrameInput.SprayEyeMeters = FVector3f(GetViewerLocation() * 0.01);
	{
		const float WindRad = FMath::DegreesToRadians(WindSettings.WindDirectionDegrees);
		FrameInput.SprayWindMeters = FVector2f(FMath::Cos(WindRad), FMath::Sin(WindRad)) * WindSettings.WindSpeed;
	}

	FrameInput.SwellComponents = CachedWaveAsset->GetSwellComponents();
	for (auto& Component : FrameInput.SwellComponents)
	{
		Component.Wave.W -= float(FMath::Fmod(Component.Wave.Z * SimulatedTime, UE_TWO_PI));
	}

	// Reset initializes the fields. Preserve all commands until a normal frame can consume them.
	if (!bPendingReset)
	{
		const int32 NumImpulses = FMath::Min(PendingImpulses.Num(), SWASH_SHADER_MAX_IMPULSES);
		const int32 NumSand = FMath::Min(PendingSandOps.Num(), SWASH_SHADER_MAX_SAND_OPS);
		FrameInput.Impulses.Append(PendingImpulses.GetData(), NumImpulses);
		FrameInput.SandOps.Append(PendingSandOps.GetData(), NumSand);
		PendingImpulses.RemoveAt(0, NumImpulses, EAllowShrinking::No);
		PendingSandOps.RemoveAt(0, NumSand, EAllowShrinking::No);
	}

	if (bPendingTerrainUpload)
	{
		FrameInput.bUploadTerrainAndSolids = true;
		FrameInput.TerrainHeightMeters = CachedTerrainMeters;
		FrameInput.SolidHeightMeters = CachedSolidsMeters;
		bPendingTerrainUpload = false;
	}

	FrameInput.SurfaceRT = SurfaceRT ? SurfaceRT->GameThread_GetRenderTargetResource() : nullptr;
	FrameInput.FoamRT = FoamRT ? FoamRT->GameThread_GetRenderTargetResource() : nullptr;
	FrameInput.DriftRT = DriftRT ? DriftRT->GameThread_GetRenderTargetResource() : nullptr;
	FrameInput.SandStateRT = SandStateRT ? SandStateRT->GameThread_GetRenderTargetResource() : nullptr;
	FrameInput.FFTDisplacementRT = FFTDisplacementRT ? FFTDisplacementRT->GameThread_GetRenderTargetResource() : nullptr;
	FrameInput.FFTNormalRT = FFTNormalRT ? FFTNormalRT->GameThread_GetRenderTargetResource() : nullptr;
	FrameInput.RollerRT = RollerRT ? RollerRT->GameThread_GetRenderTargetResource() : nullptr;

	FSwashSimulationRenderer::EnqueueSimulationStep(GPUResources, MoveTemp(FrameInput));

	bPendingReset = false;
	bPendingFFTReinit = false;

	PushMaterialParameters();
}

#if WITH_EDITOR
void ASwashShoreSimulationActor::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	if (BoundOcean && BoundOcean != TargetOcean) { RestoreOceanWaves(); }
	ValidateSettings();
	bTerrainStale |= DomainChanged();
}
#endif

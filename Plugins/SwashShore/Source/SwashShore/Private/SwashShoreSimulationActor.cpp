#include "SwashShoreSimulationActor.h"
#include "SwashFoamTextures.h"
#include "SwashSimulationRenderer.h"
#include "SwashWaterWaves.h"

#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "LandscapeProxy.h"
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

	if (!GPUResources.IsValid())
	{
		GPUResources = MakeShared<FSwashSimulationGPUResources, ESPMode::ThreadSafe>();
	}
	AutoDiscoverSceneActors();
	EnsureRenderTargets();
	CaptureTerrainAndSolids();
	SyncOceanWaves();
	bPendingReset = true;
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
		Stats.LastLaunches = int32(GPUResources->SprayLastLaunches.load());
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
	Super::EndPlay(EndPlayReason);
}

void ASwashShoreSimulationActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	StepSimulation(DeltaSeconds);
}

void ASwashShoreSimulationActor::AutoDiscoverSceneActors()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (!TargetLandscape)
	{
		for (TActorIterator<ALandscapeProxy> It(World); It; ++It)
		{
			TargetLandscape = *It;
			break;
		}
	}

	if (!TargetOcean)
	{
		for (TActorIterator<AWaterBodyOcean> It(World); It; ++It)
		{
			TargetOcean = *It;
			break;
		}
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
	const int32 GridSize = FMath::Clamp(GridResolution, 64, 1024);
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
}

void ASwashShoreSimulationActor::CaptureTerrainAndSolids()
{
	AutoDiscoverSceneActors();
	const int32 GridSize = FMath::Clamp(GridResolution, 64, 1024);
	CachedTerrainMeters.SetNumUninitialized(GridSize * GridSize);
	CachedSolidsMeters.Init(-1000.0f, GridSize * GridSize);

	const FVector OriginCm = GetActorLocation();
	const float ExtentCm = SimExtentMeters * 100.0f;
	const float DxCm = ExtentCm / float(GridSize);

	UWorld* World = GetWorld();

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

			if (TargetLandscape)
			{
				TOptional<float> H = TargetLandscape->GetHeightAtLocation(FVector(WorldX, WorldY, OriginCm.Z));
				if (H.IsSet())
				{
					TerrainM = H.GetValue() * 0.01f;
				}
			}
			else
			{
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

	int32 SolidCells = 0;
	float SolidTop = -1000.0f;
	for (const float Top : CachedSolidsMeters)
	{
		SolidCells += Top > -999.0f;
		SolidTop = FMath::Max(SolidTop, Top);
	}
	UE_LOG(LogTemp, Display, TEXT("SwashShore: captured terrain and %d solid actors (%d cells, highest top %.2f m)"), SolidActors.Num(), SolidCells, SolidTop);

	bPendingTerrainUpload = true;
}

void ASwashShoreSimulationActor::SyncOceanWaves()
{
	if (!TargetOcean)
	{
		return;
	}
	if (!CachedWaveAsset)
	{
		CachedWaveAsset = Cast<USwashWaterWaves>(TargetOcean->GetWaterWaves());
		if (!CachedWaveAsset)
		{
			CachedWaveAsset = NewObject<USwashWaterWaves>(this, TEXT("SwashOceanWaves"));
			TargetOcean->SetWaterWaves(CachedWaveAsset);
		}
	}
	if (CachedWaveAsset)
	{
		CachedWaveAsset->SwellSettings = SwellSettings;
		CachedWaveAsset->SwellGain = SwellGain;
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
		UKismetMaterialLibrary::SetVectorParameterValue(
			World, TargetMPC, TEXT("SimOriginAndExtent"),
			FLinearColor(OriginCm.X, OriginCm.Y, ExtentCm, float(GridResolution)));
		UKismetMaterialLibrary::SetVectorParameterValue(
			World, TargetMPC, TEXT("SeaLevelAndTime"),
			FLinearColor(SeaLevelZ, SimulatedTime, SwellSettings.SignificantHeightMeters * 100.0f, SwellSettings.PeriodSeconds));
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

	if (TargetOcean && TargetOcean->GetWaterBodyComponent())
	{
		BindToMID(TargetOcean->GetWaterBodyComponent()->GetWaterMaterialInstance());
	}
	for (UMaterialInstanceDynamic* MID : BoundMaterialInstances)
	{
		BindToMID(MID);
	}
}

void ASwashShoreSimulationActor::StepSimulation(float DeltaSeconds)
{
	if (!GPUResources.IsValid())
	{
		GPUResources = MakeShared<FSwashSimulationGPUResources, ESPMode::ThreadSafe>();
	}
	AutoDiscoverSceneActors();
	EnsureRenderTargets();

	if (CachedTerrainMeters.Num() != GridResolution * GridResolution)
	{
		CaptureTerrainAndSolids();
	}

	const float FrameDt = FMath::Clamp(DeltaSeconds, 1.0f / 240.0f, 1.0f / 24.0f);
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

	if (!CachedWaveAsset)
	{
		SyncOceanWaves();
	}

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

	if (CachedWaveAsset)
	{
		CachedWaveAsset->BuildSwellComponents(FrameInput.SwellComponents);
	}
	else
	{
		USwashWaterWaves* TempWaves = NewObject<USwashWaterWaves>(GetTransientPackage());
		TempWaves->SwellSettings = SwellSettings;
		TempWaves->SwellGain = SwellGain;
		TempWaves->BuildSwellComponents(FrameInput.SwellComponents);
	}

	FrameInput.Impulses = MoveTemp(PendingImpulses);
	PendingImpulses.Reset();
	FrameInput.SandOps = MoveTemp(PendingSandOps);
	PendingSandOps.Reset();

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
	SimulatedTime += FrameDt;

	PushMaterialParameters();
}

#if WITH_EDITOR
void ASwashShoreSimulationActor::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	const FName PropName = PropertyChangedEvent.GetPropertyName();
	if (PropName == GET_MEMBER_NAME_CHECKED(ASwashShoreSimulationActor, WindSettings))
	{
		bPendingFFTReinit = true;
	}
	if (PropName == GET_MEMBER_NAME_CHECKED(ASwashShoreSimulationActor, GridResolution) ||
		PropName == GET_MEMBER_NAME_CHECKED(ASwashShoreSimulationActor, SimExtentMeters))
	{
		EnsureRenderTargets();
		CaptureTerrainAndSolids();
		bPendingReset = true;
	}
	if (PropName == GET_MEMBER_NAME_CHECKED(ASwashShoreSimulationActor, SwellSettings) ||
		PropName == GET_MEMBER_NAME_CHECKED(ASwashShoreSimulationActor, SwellGain))
	{
		SyncOceanWaves();
	}
}
#endif

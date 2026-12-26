#include "SwashCaptureTour.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "SwashShoreSimulationActor.h"

bool USwashCaptureTour::ShouldCreateSubsystem(UObject* Outer) const
{
	return (FParse::Param(FCommandLine::Get(), TEXT("SwashCaptureTour"))
		|| FParse::Param(FCommandLine::Get(), TEXT("SwashSmokeTest"))) && Super::ShouldCreateSubsystem(Outer);
}

bool USwashCaptureTour::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId USwashCaptureTour::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USwashCaptureTour, STATGROUP_Tickables);
}

void USwashCaptureTour::Tick(float DeltaTime)
{
	// Poses match the SwashDemoBuilder capture shots. Each view is held for three seconds before its
	// screenshot so auto exposure and temporal AA settle after the camera cut; the first view waits
	// until several swell periods have reached the beach.
	static const FStep BeachSteps[] =
	{
		{ 22.0, EStep::Pose,   FVector(1950.0, -2500.0, 720.0), FRotator(-14.0f, 134.0f, 0.0f), 68.0f, nullptr },
		{ 25.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("01_shoreline_overview") },
		{ 26.0, EStep::Pose,   FVector(750.0, -320.0, 280.0), FRotator(-13.0f, 152.0f, 0.0f), 60.0f, nullptr },
		{ 29.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("02_breaking_wave_swash") },
		{ 30.0, EStep::Pose,   FVector(1150.0, -50.0, 220.0), FRotator(-15.0f, 176.0f, 0.0f), 55.0f, nullptr },
		{ 33.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("03_wet_sand_recede") },
		{ 34.0, EStep::Dig,    FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, nullptr },
		{ 34.0, EStep::Pose,   FVector(1250.0, -480.0, 340.0), FRotator(-22.0f, 148.0f, 0.0f), 56.0f, nullptr },
		{ 38.5, EStep::Splash, FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, nullptr },
		{ 40.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("04_interactive_sand_channel") },
		{ 41.0, EStep::Pose,   FVector(600.0, 0.0, 520.0), FRotator(-11.0f, 180.0f, 0.0f), 68.0f, nullptr },
		{ 44.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("05_offshore_fft_horizon") },
		{ 46.0, EStep::Quit,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, nullptr },
	};
	// SwashSprayDemo: the reef in the inner surf. Spray comes in bursts as each bore reaches the rocks,
	// so every view takes a series of shots.
	static const FStep SpraySteps[] =
	{
		{ 22.0, EStep::Pose,   FVector(-100.0, 0.0, 160.0), FRotator(-6.0f, 180.0f, 0.0f), 50.0f, nullptr },
		{ 25.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_01_reef_a") },
		{ 26.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_01_reef_b") },
		{ 27.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_01_reef_c") },
		{ 28.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_01_reef_d") },
		{ 29.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_01_reef_e") },
		{ 30.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_01_reef_f") },
		{ 31.0, EStep::Pose,   FVector(-950.0, -1300.0, 170.0), FRotator(-5.0f, 84.0f, 0.0f), 45.0f, nullptr },
		{ 34.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_02_flank_a") },
		{ 35.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_02_flank_b") },
		{ 36.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_02_flank_c") },
		{ 37.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_02_flank_d") },
		{ 38.0, EStep::Pose,   FVector(400.0, -900.0, 450.0), FRotator(-15.0f, 144.0f, 0.0f), 55.0f, nullptr },
		{ 41.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_03_overview_a") },
		{ 42.5, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_03_overview_b") },
		{ 44.0, EStep::Shot,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, TEXT("spray_03_overview_c") },
		{ 46.0, EStep::Quit,   FVector::ZeroVector, FRotator::ZeroRotator, 0.0f, nullptr },
	};

	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	const bool bSprayDemo = World && World->GetMapName().Contains(TEXT("SwashSprayDemo"));
	const FStep* Steps = bSprayDemo ? SpraySteps : BeachSteps;
	const int32 NumSteps = bSprayDemo ? UE_ARRAY_COUNT(SpraySteps) : UE_ARRAY_COUNT(BeachSteps);
	if (NextStep >= NumSteps)
	{
		return;
	}

	ASwashShoreSimulationActor* Sim = nullptr;
	for (TActorIterator<ASwashShoreSimulationActor> It(World); It; ++It) { Sim = *It; break; }

	if (!Sim || !PC || Sim->SimulatedTime <= 0)
	{
		if (World && World->GetTimeSeconds() > 15.0)
		{
			UE_LOG(LogTemp, Error, TEXT("SwashCaptureTour: simulation or player failed to start"));
			FPlatformMisc::RequestExitWithStatus(false, 2);
		}
		return;
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("SwashSmokeTest")))
	{
		if (Sim->SimulatedTime >= 3.0)
		{
			const FSwashSprayStats Spray = Sim->GetSprayStats();
			const bool bPassed = Sim->SolidCells > 0 && !Sim->TerrainFallbackCells && Spray.Samples > 0 && Spray.Particles > 0;
			UE_LOG(LogTemp, Display, TEXT("SwashSmokeTest: passed=%d solids=%d fallback=%d samples=%d particles=%d attempts=%d accepted=%d dropped=%d"),
				bPassed, Sim->SolidCells, Sim->TerrainFallbackCells, Spray.Samples, Spray.Particles, Spray.LastAttempts, Spray.LastLaunches, Spray.LastDropped);
			NextStep = NumSteps;
			FPlatformMisc::RequestExitWithStatus(false, bPassed ? 0 : 3);
		}
		return;
	}

	if (StartTime < 0.0)
	{
		StartTime = Sim->SimulatedTime;
		OutputDir = FPaths::ProjectSavedDir() / TEXT("SwashCaptureTour");
		FParse::Value(FCommandLine::Get(), TEXT("SwashCaptureTourDir="), OutputDir);
		OutputDir = FPaths::ConvertRelativePathToFull(OutputDir);
		// On-screen engine messages (e.g. renderer warnings) are not part of the pictures.
		PC->ConsoleCommand(TEXT("DisableAllScreenMessages"));
		// The default pawn (a sphere) would otherwise stand in some of the views.
		if (APawn* Pawn = PC->GetPawn())
		{
			Pawn->SetActorHiddenInGame(true);
		}
		UE_LOG(LogTemp, Display, TEXT("SwashCaptureTour: writing to %s"), *OutputDir);
	}

	const double Elapsed = Sim->SimulatedTime - StartTime;
	while (NextStep < NumSteps && Elapsed >= Steps[NextStep].Time)
	{
		Run(Steps[NextStep++], PC, Sim);
	}
}

void USwashCaptureTour::Run(const FStep& Step, APlayerController* PC, ASwashShoreSimulationActor* Sim)
{
	switch (Step.Kind)
	{
	case EStep::Pose:
		if (!Camera)
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transient;
			Camera = GetWorld()->SpawnActor<ACameraActor>(Step.Location, Step.Rotation, Params);
			Camera->GetCameraComponent()->bConstrainAspectRatio = false;
			PC->SetViewTarget(Camera);
		}
		Camera->SetActorLocationAndRotation(Step.Location, Step.Rotation);
		Camera->GetCameraComponent()->SetFieldOfView(Step.FieldOfView);
		if (PC->PlayerCameraManager)
		{
			PC->PlayerCameraManager->SetGameCameraCutThisFrame();
		}
		break;

	case EStep::Shot:
	{
		const FString File = OutputDir / FString(Step.Name) + TEXT(".png");
		PC->ConsoleCommand(FString::Printf(TEXT("HighResShot 1920x1080 filename=\"%s\""), *File));
		UE_LOG(LogTemp, Display, TEXT("SwashCaptureTour: %s"), *File);
		if (Sim)
		{
			const FSwashSprayStats Spray = Sim->GetSprayStats();
			UE_LOG(LogTemp, Display, TEXT("SwashCaptureTour: SprayCheck particles=%d launches last=%d peak=%d mean=%.1f per frame"),
				Spray.Particles, Spray.LastLaunches, Spray.PeakLaunches, Spray.MeanLaunches);
		}
		break;
	}

	case EStep::Dig:
		// Same edits as the SwashDemoBuilder shot 4: two dug pits joined into a channel and a heaped berm.
		if (Sim)
		{
			Sim->ModifySandHeight(FVector(550.0, 50.0, 0.0), 260.0f, -55.0f);
			Sim->ModifySandHeight(FVector(250.0, 50.0, 0.0), 220.0f, -45.0f);
			Sim->ModifySandHeight(FVector(780.0, -180.0, 0.0), 180.0f, 40.0f);
		}
		break;

	case EStep::Splash:
		if (Sim)
		{
			Sim->AddWaterImpulse(FVector(250.0, 50.0, 0.0), 160.0f, 22.0f, FVector2D(150.0, 0.0), 180.0f, 1.2f);
		}
		break;

	case EStep::Quit:
		UE_LOG(LogTemp, Display, TEXT("SwashCaptureTour: done"));
		PC->ConsoleCommand(TEXT("quit"));
		break;
	}
}

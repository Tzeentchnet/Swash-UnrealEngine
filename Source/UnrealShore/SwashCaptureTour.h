#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SwashCaptureTour.generated.h"

class ACameraActor;
class ASwashShoreSimulationActor;

/**
 * Opt-in screenshot tour of the demo, used for the README pictures. Only created when the game runs
 * with -SwashCaptureTour: holds a fixed camera at each of the five demo views in turn, saves an
 * engine screenshot of the rendered scene (HighResShot, 1920x1080), then quits.
 * On SwashSprayDemo it takes series of shots of the reef instead.
 * -SwashCaptureTourDir=<folder> picks the output folder (default Saved/SwashCaptureTour).
 */
UCLASS()
class USwashCaptureTour : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	enum class EStep : uint8 { Pose, Shot, Dig, Splash, Quit };

	struct FStep
	{
		double Time;          // seconds of game time since the tour started
		EStep Kind;
		FVector Location;
		FRotator Rotation;
		float FieldOfView;
		const TCHAR* Name;
	};

	void Run(const FStep& Step, APlayerController* PC, ASwashShoreSimulationActor* Sim);

	UPROPERTY(Transient)
	TObjectPtr<ACameraActor> Camera;

	FString OutputDir;
	double StartTime = -1.0;
	int32 NextStep = 0;
};

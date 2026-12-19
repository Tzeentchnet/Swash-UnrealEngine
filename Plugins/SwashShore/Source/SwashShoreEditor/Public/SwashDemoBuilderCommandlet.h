#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "SwashDemoBuilderCommandlet.generated.h"

/**
 * Builds MPC_SwashShore, M_SwashOcean, M_SwashBeachLandscape, M_SwashBoulder, SM_GraniteBoulder,
 * and /Game/Maps/SwashBeachDemo, then steps the live GPU simulation and captures PNG screenshots.
 */
UCLASS()
class USwashDemoBuilderCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	USwashDemoBuilderCommandlet();

	virtual int32 Main(const FString& Params) override;
};

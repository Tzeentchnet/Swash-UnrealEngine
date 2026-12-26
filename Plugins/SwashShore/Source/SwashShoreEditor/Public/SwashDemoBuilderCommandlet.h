#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "SwashDemoBuilderCommandlet.generated.h"

/**
 * Validates a demo by default. -BuildDemo creates an isolated new set.
 * -RunChecks and -CaptureScreenshots require commandlet rendering.
 */
UCLASS()
class USwashDemoBuilderCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	USwashDemoBuilderCommandlet();

	virtual int32 Main(const FString& Params) override;
};

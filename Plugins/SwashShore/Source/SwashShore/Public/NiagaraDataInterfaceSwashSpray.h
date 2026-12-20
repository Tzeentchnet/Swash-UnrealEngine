#pragma once

#include "CoreMinimal.h"
#include "NiagaraDataInterface.h"
#include "NiagaraDataInterfaceSwashSpray.generated.h"

/**
 * Feeds NS_SwashSpray from the SwashShore simulation (GPU emitters only).
 *
 * Launch (particle spawn): claims one of the launches CS_SprayEmit wrote this frame (rock hits and roller
 * spill, port of upstream spray_surf), or dies. Move (particle update): flight with drag and wind, landing on
 * water, sand or stone (upstream spray_move), and the sprite size, alignment and dynamic parameters M_SwashSpray
 * reads. The simulation is the ASwashShoreSimulationActor that owns the Niagara component, or else the first
 * one in the world.
 */
UCLASS(EditInlineNew, Category = "Water", meta = (DisplayName = "Swash Spray"))
class SWASHSHORE_API UNiagaraDataInterfaceSwashSpray : public UNiagaraDataInterface
{
	GENERATED_UCLASS_BODY()

public:
	BEGIN_SHADER_PARAMETER_STRUCT(FShaderParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(Buffer<float4>, Launches)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWBuffer<uint>, Counter)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, WaterState)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, Terrain)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, SandState)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, Solids)
		SHADER_PARAMETER_SAMPLER(SamplerState, Sampler)
		SHADER_PARAMETER(FVector4f, Domain)
		SHADER_PARAMETER(FVector4f, Wind)
		SHADER_PARAMETER(FVector3f, TileOffset)
		SHADER_PARAMETER(uint32, Capacity)
	END_SHADER_PARAMETER_STRUCT()

	/** Seconds the virtual shutter stays open: sets the length of the streaks drawn behind fast drops. */
	UPROPERTY(EditAnywhere, Category = "Spray", meta = (ClampMin = "0.0", ClampMax = "0.05"))
	float Shutter = 1.0f / 110.0f;

	static const FName LaunchName;
	static const FName MoveName;

	//~ UObject interface
	virtual void PostInitProperties() override;
	//~ UNiagaraDataInterface interface
	virtual bool CanExecuteOnTarget(ENiagaraSimTarget Target) const override { return Target == ENiagaraSimTarget::GPUComputeSim; }
	virtual int32 PerInstanceDataSize() const override;
	virtual bool InitPerInstanceData(void* PerInstanceData, FNiagaraSystemInstance* SystemInstance) override;
	virtual void DestroyPerInstanceData(void* PerInstanceData, FNiagaraSystemInstance* SystemInstance) override;
	virtual bool HasPreSimulateTick() const override { return true; }
	virtual bool PerInstanceTick(void* PerInstanceData, FNiagaraSystemInstance* SystemInstance, float DeltaSeconds) override;
	virtual int32 PerInstanceDataPassedToRenderThreadSize() const override;
	virtual void ProvidePerInstanceDataForRenderThread(void* DataForRenderThread, void* PerInstanceData, const FNiagaraSystemInstanceID& SystemInstance) override;
	virtual bool Equals(const UNiagaraDataInterface* Other) const override;
#if WITH_EDITORONLY_DATA
	virtual bool AppendCompileHash(FNiagaraCompileHashVisitor* InVisitor) const override;
	virtual void GetParameterDefinitionHLSL(const FNiagaraDataInterfaceGPUParamInfo& ParamInfo, FString& OutHLSL) override;
	virtual bool GetFunctionHLSL(const FNiagaraDataInterfaceGPUParamInfo& ParamInfo, const FNiagaraDataInterfaceGeneratedFunction& FunctionInfo, int FunctionInstanceIndex, FString& OutHLSL) override;
#endif
	virtual void BuildShaderParameters(FNiagaraShaderParametersBuilder& ShaderParametersBuilder) const override;
	virtual void SetShaderParameters(const FNiagaraDataInterfaceSetShaderParametersContext& Context) const override;

protected:
#if WITH_EDITORONLY_DATA
	virtual void GetFunctionsInternal(TArray<FNiagaraFunctionSignature>& OutFunctions) const override;
#endif
	virtual bool CopyToInternal(UNiagaraDataInterface* Destination) const override;
};

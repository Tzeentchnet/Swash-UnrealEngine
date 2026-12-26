#include "SwashDemoBuilderCommandlet.h"
#include "SwashDemoAssetUtils.h"
#include "SwashSprayAssets.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SceneCapture2D.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "ImageUtils.h"
#include "Landscape.h"
#include "LandscapeDataAccess.h"
#include "LandscapeInfo.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCameraPositionWS.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionSingleLayerWaterMaterialOutput.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialParameterCollection.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/BodySetup.h"
#include "RenderingThread.h"
#include "ShaderCompiler.h"
#include "StaticMeshAttributes.h"
#include "NiagaraSystem.h"
#include "SwashShoreSimulationActor.h"
#include "SwashWaterWaves.h"
#include "TextureResource.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "WaterBodyOceanActor.h"
#include "WaterBodyOceanComponent.h"
#include "WaterMeshComponent.h"
#include "WaterSplineComponent.h"
#include "WaterSubsystem.h"
#include "WaterZoneActor.h"

namespace SwashDemoHelpers
{
	static UTextureRenderTarget2D* CreateSavedRenderTarget(
		const FString& AssetName,
		int32 Size,
		ETextureRenderTargetFormat Format,
		TextureAddress AddressMode)
	{
		UTextureRenderTarget2D* RT = CreateDemoAsset<UTextureRenderTarget2D>(AssetName);
		RT->RenderTargetFormat = Format;
		RT->ClearColor = FLinearColor::Black;
		RT->bAutoGenerateMips = false;
		RT->bCanCreateUAV = false;
		RT->AddressX = AddressMode;
		RT->AddressY = AddressMode;
		RT->Filter = TF_Bilinear;
		RT->SRGB = false;
		RT->InitAutoFormat(Size, Size);
		RT->UpdateResourceImmediate(true);
		return RT;
	}

	/**
	 * Default for the foam look-up texture parameters of M_SwashOcean: a 4x4 linear RGBA16F of zeros.
	 * The real textures are baked at run time (USwashFoamTextureSubsystem) and bound by the simulation actor.
	 */
	static UTexture2D* CreateFoamPlaceholderTexture()
	{
		TArray<FFloat16Color> Pixels;
		Pixels.Init(FFloat16Color(FLinearColor::Transparent), 16);
		UTexture2D* Tex = CreateDemoAsset<UTexture2D>(TEXT("T_SwashFoamPlaceholder"));
		Tex->PreEditChange(nullptr);
		Tex->Source.Init(4, 4, 1, 1, TSF_RGBA16F, reinterpret_cast<const uint8*>(Pixels.GetData()));
		Tex->SRGB = false;
		Tex->CompressionSettings = TC_HDR;
		Tex->MipGenSettings = TMGS_NoMipmaps;
		Tex->PostEditChange();
		return Tex;
	}

	/** A texture object parameter bound at run time, for Custom nodes that sample it themselves. */
	static UMaterialExpressionTextureObjectParameter* AddTextureParamObject(UMaterial* Mat, const FName& ParamName, UTexture* Default, int32 PosX, int32 PosY)
	{
		auto* Node = NewObject<UMaterialExpressionTextureObjectParameter>(Mat);
		Node->ParameterName = ParamName;
		Node->Texture = Default;
		Node->SamplerType = SAMPLERTYPE_LinearColor;
		Node->MaterialExpressionEditorX = PosX;
		Node->MaterialExpressionEditorY = PosY;
		Mat->GetExpressionCollection().AddExpression(Node);
		return Node;
	}

	static UMaterialExpressionTextureSampleParameter2D* AddRTParamSample(
		UMaterial* Mat,
		const FName& ParamName,
		UTextureRenderTarget2D* DefaultRT,
		UMaterialExpression* UVExpr,
		UMaterialExpression* MipZeroExpr,
		int32 PosX,
		int32 PosY)
	{
		auto* Node = NewObject<UMaterialExpressionTextureSampleParameter2D>(Mat);
		Node->ParameterName = ParamName;
		Node->Texture = DefaultRT;
		Node->SamplerType = SAMPLERTYPE_LinearColor;
		Node->SamplerSource = SSM_Clamp_WorldGroupSettings;
		Node->MipValueMode = TMVM_MipLevel;
		Node->Coordinates.Connect(0, UVExpr);
		Node->MipValue.Connect(0, MipZeroExpr);
		Node->MaterialExpressionEditorX = PosX;
		Node->MaterialExpressionEditorY = PosY;
		Mat->GetExpressionCollection().AddExpression(Node);
		return Node;
	}

	static UMaterialExpressionCollectionParameter* AddMPCParam(
		UMaterial* Mat,
		UMaterialParameterCollection* MPC,
		const FName& ParamName,
		int32 PosX,
		int32 PosY)
	{
		auto* Node = NewObject<UMaterialExpressionCollectionParameter>(Mat);
		Node->Collection = MPC;
		Node->ParameterName = ParamName;
		Node->ParameterId = MPC->GetParameterId(ParamName);
		Node->MaterialExpressionEditorX = PosX;
		Node->MaterialExpressionEditorY = PosY;
		Mat->GetExpressionCollection().AddExpression(Node);
		return Node;
	}

	static UMaterialExpressionCustom* AddCustomNode(
		UMaterial* Mat,
		const FString& Desc,
		ECustomMaterialOutputType OutType,
		const FString& Code,
		const TArray<TPair<FName, UMaterialExpression*>>& Inputs,
		const TArray<TPair<FName, ECustomMaterialOutputType>>& ExtraOutputs,
		int32 PosX,
		int32 PosY)
	{
		auto* Custom = NewObject<UMaterialExpressionCustom>(Mat);
		Custom->Description = Desc;
		Custom->OutputType = OutType;
		Custom->Code = Code;
		for (const auto& Pair : Inputs)
		{
			FCustomInput In;
			In.InputName = Pair.Key;
			if (Pair.Value)
			{
				// UMaterialExpressionTextureSample outputs: 0=RGB (float3), 5=RGBA (float4).
				// A TextureObjectParameter derives from TextureSample but has a single output (the object).
				const bool bSample = Pair.Value->IsA<UMaterialExpressionTextureSample>()
					&& !Pair.Value->IsA<UMaterialExpressionTextureObjectParameter>();
				const int32 OutPin = bSample ? 5 : 0;
				In.Input.Connect(OutPin, Pair.Value);
			}
			Custom->Inputs.Add(In);
		}
		for (const auto& OutPair : ExtraOutputs)
		{
			FCustomOutput Out;
			Out.OutputName = OutPair.Key;
			Out.OutputType = OutPair.Value;
			Custom->AdditionalOutputs.Add(Out);
		}
		Custom->RebuildOutputs();
		Custom->MaterialExpressionEditorX = PosX;
		Custom->MaterialExpressionEditorY = PosY;
		Mat->GetExpressionCollection().AddExpression(Custom);
		return Custom;
	}

	// Builds a shared HLSL UV helper node: outputs float4(SimUV.xy, FFTUV.xy, DomainMask, RimMask) -> actually let's output SimUV in Output 0 and FFTUV in AdditionalOutput!
	static void BuildUVNodes(
		UMaterial* Mat,
		UMaterialParameterCollection* MPC,
		UMaterialExpression*& OutSimUVNode,
		UMaterialExpression*& OutFFTUVNode,
		UMaterialExpression*& OutWorldPosNode,
		UMaterialExpression*& OutMPCOriginNode,
		UMaterialExpression*& OutMPCSeaNode,
		UMaterialExpression*& OutMPCFoamNode,
		UMaterialExpression*& OutZeroNode)
	{
		auto* WorldPos = NewObject<UMaterialExpressionWorldPosition>(Mat);
		WorldPos->WorldPositionShaderOffset = WPT_ExcludeAllShaderOffsets;
		WorldPos->MaterialExpressionEditorX = -1200;
		WorldPos->MaterialExpressionEditorY = -200;
		Mat->GetExpressionCollection().AddExpression(WorldPos);

		auto* Zero = NewObject<UMaterialExpressionConstant>(Mat);
		Zero->R = 0.0f;
		Zero->MaterialExpressionEditorX = -1200;
		Zero->MaterialExpressionEditorY = 0;
		Mat->GetExpressionCollection().AddExpression(Zero);

		auto* MPCOrigin = AddMPCParam(Mat, MPC, TEXT("SimOriginAndExtent"), -1200, 120);
		auto* MPCSea = AddMPCParam(Mat, MPC, TEXT("SeaLevelAndTime"), -1200, 240);
		auto* MPCFoam = AddMPCParam(Mat, MPC, TEXT("DriftAndFoamParams"), -1200, 360);

		FString UVCode = TEXT(R"(
			float2 originCm = OriginExtent.xy;
			float extentCm = max(OriginExtent.z, 100.0f);
			return clamp((WorldPos.xy - originCm) / extentCm + 0.5f, 0.0f, 1.0f);
		)");

		auto* UVCustom = AddCustomNode(
			Mat,
			TEXT("ComputeSimUV"),
			CMOT_Float2,
			UVCode,
			{ { TEXT("WorldPos"), WorldPos }, { TEXT("OriginExtent"), MPCOrigin } },
			{},
			-900, -100);

		// Expose FFTUV via a tiny passthrough custom node or connect directly to output index 1
		// Since AddRTParamSample connects output index 0, wrap FFTUV in a 1-line adapter node:
		// Wait: let's add a tiny passthrough or allow output index! Simpler: separate FFTUV custom node:
		FString FFTUVCode = TEXT("float patchCm = max(DriftFoam.z, 500.0f); return frac(WorldPos.xy / patchCm);");
		auto* FFTUVNode = AddCustomNode(
			Mat,
			TEXT("ComputeFFTUV"),
			CMOT_Float2,
			FFTUVCode,
			{ { TEXT("WorldPos"), WorldPos }, { TEXT("DriftFoam"), MPCFoam } },
			{},
			-900, 120);

		OutSimUVNode = UVCustom;
		OutFFTUVNode = FFTUVNode;
		OutWorldPosNode = WorldPos;
		OutMPCOriginNode = MPCOrigin;
		OutMPCSeaNode = MPCSea;
		OutMPCFoamNode = MPCFoam;
		OutZeroNode = Zero;
	}

	static UMaterial* BuildOceanMaterial(
		UMaterialParameterCollection* MPC,
		UTextureRenderTarget2D* SurfaceRT,
		UTextureRenderTarget2D* FoamRT,
		UTextureRenderTarget2D* DriftRT,
		UTextureRenderTarget2D* FFTDispRT,
		UTextureRenderTarget2D* FFTNormRT,
		UTextureRenderTarget2D* RollerRT,
		UTexture2D* FoamPlaceholder)
	{
		UMaterial* Mat = CreateDemoAsset<UMaterial>(TEXT("M_SwashOcean"));
		Mat->MaterialDomain = MD_Surface;
		Mat->BlendMode = BLEND_Opaque;
		Mat->SetShadingModel(MSM_SingleLayerWater);
		Mat->bTangentSpaceNormal = false;
		Mat->TwoSided = false;

		UMaterialExpression* SimUV = nullptr;
		UMaterialExpression* FFTUV = nullptr;
		UMaterialExpression* WorldPos = nullptr;
		UMaterialExpression* MPCOrigin = nullptr;
		UMaterialExpression* MPCSea = nullptr;
		UMaterialExpression* MPCFoam = nullptr;
		UMaterialExpression* Zero = nullptr;
		BuildUVNodes(Mat, MPC, SimUV, FFTUV, WorldPos, MPCOrigin, MPCSea, MPCFoam, Zero);

		FString FFTUV2Code = TEXT("float patchCm = max(DriftFoam.z, 500.0f) * 0.41f; float2 r = float2(WorldPos.x * 0.8f - WorldPos.y * 0.6f, WorldPos.x * 0.6f + WorldPos.y * 0.8f); return frac(r / patchCm);");
		auto* FFTUV2Node = AddCustomNode(
			Mat,
			TEXT("ComputeFFTUV2"),
			CMOT_Float2,
			FFTUV2Code,
			{ { TEXT("WorldPos"), WorldPos }, { TEXT("DriftFoam"), MPCFoam } },
			{},
			-900, 260);

		auto* CamPos = NewObject<UMaterialExpressionCameraPositionWS>(Mat);
		CamPos->MaterialExpressionEditorX = -900;
		CamPos->MaterialExpressionEditorY = 400;
		Mat->GetExpressionCollection().AddExpression(CamPos);

		auto* SurfSample = AddRTParamSample(Mat, TEXT("SwashSurfaceTex"), SurfaceRT, SimUV, Zero, -600, -320);
		auto* FoamSample = AddRTParamSample(Mat, TEXT("SwashFoamTex"), FoamRT, SimUV, Zero, -600, -140);
		// Breaking roller per cell: carrier velocity (m/s) and local intensity on the face (CS_SurfFoam).
		auto* RollerSample = AddRTParamSample(Mat, TEXT("SwashRollerTex"), RollerRT, SimUV, Zero, -600, -40);
		// The foam look samples the simulation fields itself (quadratic B-spline with its gradient).
		auto* FoamObj = AddTextureParamObject(Mat, TEXT("SwashFoamTex"), FoamRT, -600, 40);
		auto* DriftObj = AddTextureParamObject(Mat, TEXT("SwashDriftTex"), DriftRT, -600, 100);
		// Baked at run time by USwashFoamTextureSubsystem; ASwashShoreSimulationActor binds them.
		auto* LaceObj = AddTextureParamObject(Mat, TEXT("SwashFoamLaceTex"), FoamPlaceholder, -600, 760);
		auto* RaftObj = AddTextureParamObject(Mat, TEXT("SwashFoamRaftTex"), FoamPlaceholder, -600, 820);
		auto* DomeObj = AddTextureParamObject(Mat, TEXT("SwashFoamDomeTex"), FoamPlaceholder, -600, 880);
		auto* ResponseObj = AddTextureParamObject(Mat, TEXT("SwashFoamResponseTex"), FoamPlaceholder, -600, 940);
		auto* MPCSun = AddMPCParam(Mat, MPC, TEXT("SunDirection"), -900, 540);
		auto* MPCSunRadiance = AddMPCParam(Mat, MPC, TEXT("SunRadiance"), -900, 600);
		auto* FFTDispSample = AddRTParamSample(Mat, TEXT("SwashFFTDispTex"), FFTDispRT, FFTUV, Zero, -600, 220);
		FFTDispSample->SamplerSource = SSM_Wrap_WorldGroupSettings;
		auto* FFTNormSample = AddRTParamSample(Mat, TEXT("SwashFFTNormalTex"), FFTNormRT, FFTUV, Zero, -600, 400);
		FFTNormSample->SamplerSource = SSM_Wrap_WorldGroupSettings;
		auto* FFTNormSample2 = AddRTParamSample(Mat, TEXT("SwashFFTNormalTex"), FFTNormRT, FFTUV2Node, Zero, -600, 580);
		FFTNormSample2->SamplerSource = SSM_Wrap_WorldGroupSettings;

		// WPO Custom Node: blends inside-domain shallow-water surface + FFT ripples with outside-domain cnoidal swell + FFT
		FString WPOCode = TEXT(R"(
			float2 originCm = OriginExtent.xy;
			float extentCm = max(OriginExtent.z, 100.0f);
			float2 relCm = WorldPos.xy - originCm;
			float edgeDistCm = 0.5f * extentCm - max(abs(relCm.x), abs(relCm.y));
			float rimCm = max(DriftFoam.y, 200.0f);
			float domainMask = smoothstep(0.0f, rimCm * 0.85f, edgeDistCm);

			float seaZ = SeaTime.x;
			float4 packed[SWASH_SWELL_COUNT] = { Wave0, Wave1, Wave2, Wave3, Wave4, Wave5,
				Wave6, Wave7, Wave8, Wave9, Wave10, Wave11 };
			float4 waves[SWASH_SWELL_COUNT], amps[SWASH_SWELL_COUNT];
			[unroll] for (int i = 0; i < SWASH_SWELL_COUNT; ++i)
			{
				// Phase includes the simulation clock. Only the height is needed here.
				waves[i] = float4(packed[i].xy, 0, packed[i].w);
				amps[i] = float4(packed[i].z, 0, 0, 0);
			}
			float offshoreSwellCm = 100.0f * EvaluateCnoidalSwell(
				WorldPos.xy * 0.01f, 0, Spectrum.x, Spectrum.y, waves, amps).Height;

			float3 fftDispCm = FFTDisp.xyz * 100.0f;
			float insideDepthM = Surf.g;
			float insideFFTWeight = smoothstep(0.12f, 1.4f, insideDepthM) * (1.0f - 0.65f * saturate(Foam.r));

			// Surf.r is pushed cleanly below dry bed when depth <= 0.0004m
			float insideZ = Surf.r + fftDispCm.z * insideFFTWeight;
			float outsideZ = seaZ + offshoreSwellCm + fftDispCm.z;
			float targetZ = lerp(outsideZ, insideZ, domainMask);

			float chopWeight = lerp(1.0f, insideFFTWeight, domainMask);
			return float3(fftDispCm.x * chopWeight, fftDispCm.y * chopWeight, targetZ - WorldPos.z);
		)");

		TArray<TPair<FName, UMaterialExpression*>> WPOInputs = {
			{ TEXT("WorldPos"), WorldPos }, { TEXT("OriginExtent"), MPCOrigin },
			{ TEXT("SeaTime"), MPCSea }, { TEXT("DriftFoam"), MPCFoam },
			{ TEXT("Surf"), SurfSample }, { TEXT("Foam"), FoamSample }, { TEXT("FFTDisp"), FFTDispSample },
			{ TEXT("Spectrum"), AddMPCParam(Mat, MPC, TEXT("SwashSpectrum"), -1200, -400) }
		};
		for (int32 Index = 0; Index < SwashSwellCount; ++Index)
		{
			WPOInputs.Emplace(FName(*FString::Printf(TEXT("Wave%d"), Index)),
				AddMPCParam(Mat, MPC, FName(*FString::Printf(TEXT("SwashWave%d"), Index)), -1200, -300 + Index * 90));
		}
		auto* WPONode = AddCustomNode(Mat, TEXT("SwashOceanWPO"), CMOT_Float3, WPOCode, WPOInputs, {}, -220, -280);
		WPONode->IncludeFilePaths.Add(TEXT("/Plugin/SwashShore/Private/SwashCommon.ush"));

		// Pixel Shading Custom Node (BaseColor, Roughness, Normal, Scattering, Absorption, Caustics, Opacity, Emissive).
		// The foam is upstream's baked foam look (SwashFoamLook.ush, from Zicore/swash foam.wgsl).
		FString ShadeCode = TEXT(R"(
			float2 originCm = OriginExtent.xy;
			float extentCm = max(OriginExtent.z, 100.0f);
			float2 relCm = WorldPos.xy - originCm;
			float2 worldM = WorldPos.xy * 0.01f;
			float edgeDistCm = 0.5f * extentCm - max(abs(relCm.x), abs(relCm.y));
			float rimCm = max(DriftFoam.y, 200.0f);
			float domainMask = smoothstep(0.0f, rimCm * 0.85f, edgeDistCm);
			float2 simUV = clamp(relCm / extentCm + 0.5f, 0.0f, 1.0f);
			float cellsPerMetre = max(OriginExtent.w, 1.0f) / (extentCm * 0.01f);

			float depthM = lerp(3.5f, Surf.g, domainMask);
			float bubbles = Foam.g * domainMask;
			float suspSand = Foam.b * domainMask;

			// World-space water normal: shallow-water slope + multi-scale distance-attenuated FFT ripples
			float camDistM = length(WorldPos - CamPos) * 0.01f;
			float distAtten = exp(-camDistM * 0.004f);
			// The sim slope only inside the domain: outside, the clamped lookup would stretch the edge cells'
			// normal over all the open water beyond, which then flashes with every swell passing the edge.
			float3 swNormal = normalize(float3(float2(Surf.b, Surf.a) * domainMask, 1.0f));
			float3 fftN1 = normalize(FFTNorm.xyz);
			float3 fftN2 = normalize(FFTNorm2.xyz);
			float2 fftTilt = fftN1.xy * 0.65f + float2(fftN2.x * 0.8f + fftN2.y * 0.6f, -fftN2.x * 0.6f + fftN2.y * 0.8f) * 0.35f;
			float shallowRippleMask = lerp(0.18f, 1.0f, smoothstep(0.01f, 0.65f, depthM));
			float fftWeight = lerp(1.0f, shallowRippleMask, domainMask) * distAtten;
			float3 waterNormal = normalize(swNormal + float3(fftTilt, 0.0f) * 0.90f * fftWeight);

			// Foam: the simulated density against the baked lace that drifts with the water. Offshore,
			// the FFT whitecaps stand in for the density the solver does not make (upstream waves.whitecap).
			float whitecap = saturate((FFTNorm.w - 0.30f) * 0.80f) * smoothstep(0.80f, 2.50f, depthM);
			float3 viewDir = normalize(CamPos - WorldPos);
			float3 sunDir = normalize(Sun.xyz + float3(0.0f, 0.0f, 1e-4f));
			float weightB = 1.0f - saturate(DriftFoam.x);
			float detail = 1.0f - smoothstep(30.0f, 50.0f, camDistM);
			// The roller's carrier (zero outside the simulated square) and its intensity on the turning face.
			float3 roller = float3(Roller.xy * step(0.001f, domainMask), Roller.z * domainMask);
			FSwashFoamShading fs = SwashFoamShade(
				FoamObj, DriftObj, DriftObjSampler,
				LaceTex, LaceTexSampler, RaftTex, DomeTex, ResponseTex,
				simUV, cellsPerMetre, worldM, domainMask, whitecap, depthM,
				ddx(worldM), ddy(worldM), waterNormal, sunDir, viewDir, SeaTime.y, weightB, detail, roller);
			// The water mesh sinks below dry sand, so foam can only show where there is water.
			float foamCov = fs.Coverage * lerp(1.0f, smoothstep(0.0004f, 0.003f, depthM), domainMask);

			OutNormal = normalize(lerp(waterNormal, fs.Normal, foamCov));
			// SLW Opacity mixes between the volumetric water BSDF (0) and the opaque foam BRDF (1)
			OutOpacity = foamCov;
			float waterRough = lerp(0.022f, 0.16f, saturate(camDistM / 300.0f));
			OutRoughness = lerp(waterRough, fs.Roughness, foamCov);
			OutEmissive = fs.Emissive * SunRad.rgb * foamCov;

			// SingleLayerWater absorption & scattering (1/cm): crystal-clear shallow swash -> coastal emerald-teal -> deep blue
			float bubbleScatter = saturate(bubbles) * 0.012f + foamCov * 0.005f;
			float sandScatter = saturate(suspSand) * 0.010f;
			OutScattering = float3(0.00025f, 0.0011f, 0.0013f)
			              + bubbleScatter * float3(0.75f, 0.88f, 0.92f)
			              + sandScatter * float3(0.65f, 0.52f, 0.32f);

			OutAbsorption = float3(0.0042f, 0.0014f, 0.0011f) + saturate(suspSand) * float3(0.0035f, 0.0045f, 0.0060f);

			// Subtle shallow-water caustics where the ripples converge + soft foam shadowing on the seabed
			float caust = smoothstep(0.05f, 0.25f, length(fftTilt)) * smoothstep(2.2f, 0.10f, depthM) * (1.0f - foamCov);
			float foamShadow = lerp(1.0f, 0.58f, saturate(foamCov * 0.85f + bubbles * 0.30f));
			OutCaustics = (float3(1.0f, 1.0f, 1.0f) + caust * float3(0.32f, 0.42f, 0.46f)) * foamShadow;

			return fs.Albedo;
		)");

		auto* ShadeNode = AddCustomNode(
			Mat,
			TEXT("SwashOceanShade"),
			CMOT_Float3,
			ShadeCode,
			{
				{ TEXT("WorldPos"), WorldPos },
				{ TEXT("CamPos"), CamPos },
				{ TEXT("OriginExtent"), MPCOrigin },
				{ TEXT("SeaTime"), MPCSea },
				{ TEXT("DriftFoam"), MPCFoam },
				{ TEXT("Sun"), MPCSun },
				{ TEXT("SunRad"), MPCSunRadiance },
				{ TEXT("Surf"), SurfSample },
				{ TEXT("Foam"), FoamSample },
				{ TEXT("Roller"), RollerSample },
				{ TEXT("FFTNorm"), FFTNormSample },
				{ TEXT("FFTNorm2"), FFTNormSample2 },
				{ TEXT("FoamObj"), FoamObj },
				{ TEXT("DriftObj"), DriftObj },
				{ TEXT("LaceTex"), LaceObj },
				{ TEXT("RaftTex"), RaftObj },
				{ TEXT("DomeTex"), DomeObj },
				{ TEXT("ResponseTex"), ResponseObj }
			},
			{
				{ TEXT("OutRoughness"), CMOT_Float1 },
				{ TEXT("OutNormal"), CMOT_Float3 },
				{ TEXT("OutScattering"), CMOT_Float3 },
				{ TEXT("OutAbsorption"), CMOT_Float3 },
				{ TEXT("OutCaustics"), CMOT_Float3 },
				{ TEXT("OutOpacity"), CMOT_Float1 },
				{ TEXT("OutEmissive"), CMOT_Float3 }
			},
			-180, 120);
		ShadeNode->IncludeFilePaths.Add(TEXT("/Plugin/SwashShore/Private/SwashFoamLook.ush"));

		auto* MetallicZero = NewObject<UMaterialExpressionConstant>(Mat);
		MetallicZero->R = 0.0f;
		MetallicZero->MaterialExpressionEditorX = 120;
		MetallicZero->MaterialExpressionEditorY = 60;
		Mat->GetExpressionCollection().AddExpression(MetallicZero);

		auto* SpecConst = NewObject<UMaterialExpressionConstant>(Mat);
		SpecConst->R = 0.25f;
		SpecConst->MaterialExpressionEditorX = 120;
		SpecConst->MaterialExpressionEditorY = 120;
		Mat->GetExpressionCollection().AddExpression(SpecConst);

		auto* PhaseGConst = NewObject<UMaterialExpressionConstant>(Mat);
		PhaseGConst->R = 0.65f;
		PhaseGConst->MaterialExpressionEditorX = 120;
		PhaseGConst->MaterialExpressionEditorY = 420;
		Mat->GetExpressionCollection().AddExpression(PhaseGConst);

		auto* SLWOutput = NewObject<UMaterialExpressionSingleLayerWaterMaterialOutput>(Mat);
		SLWOutput->MaterialExpressionEditorX = 280;
		SLWOutput->MaterialExpressionEditorY = 320;
		SLWOutput->ScatteringCoefficients.Connect(3, ShadeNode);
		SLWOutput->AbsorptionCoefficients.Connect(4, ShadeNode);
		SLWOutput->PhaseG.Connect(0, PhaseGConst);
		SLWOutput->ColorScaleBehindWater.Connect(5, ShadeNode);
		Mat->GetExpressionCollection().AddExpression(SLWOutput);

		UMaterialEditorOnlyData* EdData = Mat->GetEditorOnlyData();
		EdData->BaseColor.Connect(0, ShadeNode);
		EdData->Metallic.Connect(0, MetallicZero);
		EdData->Specular.Connect(0, SpecConst);
		EdData->Roughness.Connect(1, ShadeNode);
		EdData->Normal.Connect(2, ShadeNode);
		EdData->Opacity.Connect(6, ShadeNode);
		EdData->EmissiveColor.Connect(7, ShadeNode);
		EdData->WorldPositionOffset.Connect(0, WPONode);

		Mat->SetMaterialUsage(MATUSAGE_Water);
		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
		return Mat;
	}

	static UMaterial* BuildLandscapeMaterial(
		UMaterialParameterCollection* MPC,
		UTextureRenderTarget2D* SurfaceRT,
		UTextureRenderTarget2D* FoamRT,
		UTextureRenderTarget2D* SandStateRT)
	{
		UMaterial* Mat = CreateDemoAsset<UMaterial>(TEXT("M_SwashBeachLandscape"));
		Mat->MaterialDomain = MD_Surface;
		Mat->BlendMode = BLEND_Opaque;
		Mat->SetShadingModel(MSM_DefaultLit);
		Mat->bTangentSpaceNormal = false;

		UMaterialExpression* SimUV = nullptr;
		UMaterialExpression* FFTUV = nullptr;
		UMaterialExpression* WorldPos = nullptr;
		UMaterialExpression* MPCOrigin = nullptr;
		UMaterialExpression* MPCSea = nullptr;
		UMaterialExpression* MPCFoam = nullptr;
		UMaterialExpression* Zero = nullptr;
		BuildUVNodes(Mat, MPC, SimUV, FFTUV, WorldPos, MPCOrigin, MPCSea, MPCFoam, Zero);

		auto* CamPos = NewObject<UMaterialExpressionCameraPositionWS>(Mat);
		CamPos->MaterialExpressionEditorX = -900;
		CamPos->MaterialExpressionEditorY = 320;
		Mat->GetExpressionCollection().AddExpression(CamPos);

		auto* VertNormal = NewObject<UMaterialExpressionVertexNormalWS>(Mat);
		VertNormal->MaterialExpressionEditorX = -900;
		VertNormal->MaterialExpressionEditorY = 440;
		Mat->GetExpressionCollection().AddExpression(VertNormal);

		auto* SimUVPX = AddCustomNode(
			Mat,
			TEXT("ComputeSimUV_PX"),
			CMOT_Float2,
			TEXT("float stepUv = 1.35f / max(OriginExtent.w, 64.0f); return clamp(SimUV + float2(stepUv, 0.0f), 0.0f, 1.0f);"),
			{ { TEXT("SimUV"), SimUV }, { TEXT("OriginExtent"), MPCOrigin } },
			{},
			-820, 480);

		auto* SimUVMX = AddCustomNode(
			Mat,
			TEXT("ComputeSimUV_MX"),
			CMOT_Float2,
			TEXT("float stepUv = 1.35f / max(OriginExtent.w, 64.0f); return clamp(SimUV - float2(stepUv, 0.0f), 0.0f, 1.0f);"),
			{ { TEXT("SimUV"), SimUV }, { TEXT("OriginExtent"), MPCOrigin } },
			{},
			-820, 600);

		auto* SimUVPY = AddCustomNode(
			Mat,
			TEXT("ComputeSimUV_PY"),
			CMOT_Float2,
			TEXT("float stepUv = 1.35f / max(OriginExtent.w, 64.0f); return clamp(SimUV + float2(0.0f, stepUv), 0.0f, 1.0f);"),
			{ { TEXT("SimUV"), SimUV }, { TEXT("OriginExtent"), MPCOrigin } },
			{},
			-820, 720);

		auto* SimUVMY = AddCustomNode(
			Mat,
			TEXT("ComputeSimUV_MY"),
			CMOT_Float2,
			TEXT("float stepUv = 1.35f / max(OriginExtent.w, 64.0f); return clamp(SimUV - float2(0.0f, stepUv), 0.0f, 1.0f);"),
			{ { TEXT("SimUV"), SimUV }, { TEXT("OriginExtent"), MPCOrigin } },
			{},
			-820, 840);

		auto* SurfSample = AddRTParamSample(Mat, TEXT("SwashSurfaceTex"), SurfaceRT, SimUV, Zero, -600, -240);
		auto* FoamSample = AddRTParamSample(Mat, TEXT("SwashFoamTex"), FoamRT, SimUV, Zero, -600, -60);
		auto* SandSample = AddRTParamSample(Mat, TEXT("SwashSandStateTex"), SandStateRT, SimUV, Zero, -600, 120);
		auto* SandPXSample = AddRTParamSample(Mat, TEXT("SwashSandStateTex"), SandStateRT, SimUVPX, Zero, -600, 300);
		auto* SandMXSample = AddRTParamSample(Mat, TEXT("SwashSandStateTex"), SandStateRT, SimUVMX, Zero, -600, 480);
		auto* SandPYSample = AddRTParamSample(Mat, TEXT("SwashSandStateTex"), SandStateRT, SimUVPY, Zero, -600, 660);
		auto* SandMYSample = AddRTParamSample(Mat, TEXT("SwashSandStateTex"), SandStateRT, SimUVMY, Zero, -600, 840);

		FString SandWPOCode = TEXT(R"(
			float2 originCm = OriginExtent.xy;
			float extentCm = max(OriginExtent.z, 100.0f);
			float2 relCm = WorldPos.xy - originCm;
			float edgeDistCm = 0.5f * extentCm - max(abs(relCm.x), abs(relCm.y));
			float domainMask = smoothstep(0.0f, 300.0f, edgeDistCm);
			float deltaCm = Sand.a * 100.0f * domainMask;
			return float3(0.0f, 0.0f, deltaCm);
		)");

		auto* WPONode = AddCustomNode(
			Mat,
			TEXT("SwashSandWPO"),
			CMOT_Float3,
			SandWPOCode,
			{
				{ TEXT("WorldPos"), WorldPos },
				{ TEXT("OriginExtent"), MPCOrigin },
				{ TEXT("Sand"), SandSample }
			},
			{},
			-240, -200);

		FString SandShadeCode = FString(TEXT(R"(
			float2 originCm = OriginExtent.xy;
			float extentCm = max(OriginExtent.z, 100.0f);
			float gridN = max(OriginExtent.w, 64.0f);
			float2 relCm = WorldPos.xy - originCm;
			float edgeDistCm = 0.5f * extentCm - max(abs(relCm.x), abs(relCm.y));
			float domainMask = smoothstep(0.0f, 300.0f, edgeDistCm);

			float2 worldM = WorldPos.xy * 0.01f;
			float camDistM = length(WorldPos - CamPos) * 0.01f;
			float seaZ = SeaTime.x;
			float simTime = SeaTime.y;
			float spanM = 2.0f * 1.35f * (extentCm * 0.01f / gridN);

			// Outside domain: static equilibrium wetness near sea level
			float fallbackWet = smoothstep(35.0f, -5.0f, WorldPos.z - seaZ);
			float wet = saturate(lerp(fallbackWet, Sand.r, domainMask));
			float swashMark = saturate(lerp(0.0f, Sand.g, domainMask));
			float waterDepthM = max(lerp(0.0f, Surf.g, domainMask), 0.0f);
			float submerged = smoothstep(0.006f, 0.045f, waterDepthM);

			// True spatial gradients of dynamic WPO sand deformation, wetness, and smoothed swash marks
			float2 wpoSlope = float2(SandPX.a - SandMX.a, SandPY.a - SandMY.a) * (domainMask / max(spanM, 1e-3f));
			float2 gradWet = float2(SandPX.r - SandMX.r, SandPY.r - SandMY.r) * (domainMask / max(spanM, 1e-3f));
			float mAvg = 0.25f * (SandPX.g + SandMX.g + SandPY.g + SandMY.g) * domainMask;

			// Multi-scale rotated granular sand noise (wrapped sin-less hash + analytic world-space gradient)
			float freqs[5] = { 0.45f, 1.80f, 14.0f, 46.0f, 135.0f };
			float amps[5]  = { 0.26f, 0.16f, 0.38f, 0.36f, 0.32f };
			float2 basisX = float2(1.0f, 0.0f);
			float2 basisY = float2(0.0f, 1.0f);
			float macroSort = 0.0f;
			float grainSignal = 0.0f;
			float2 grainGrad = float2(0.0f, 0.0f);

			[unroll] for (int oct = 0; oct < 5; ++oct)
			{
				float freq = freqs[oct];
				float amp = amps[oct];
				float octFade = exp(-pow(camDistM * freq * 0.00075f, 2.0f));
				float2 pRot = float2(dot(worldM, basisX), dot(worldM, basisY));
				float2 gp = pRot * freq;
				float2 gi = floor(gp);
				float2 gf = frac(gp);
				float2 gci = gi - floor(gi * (1.0f / 2048.0f)) * 2048.0f;
				float2 gci1 = gci + float2(1.0f, 1.0f);
				gci1 = gci1 - floor(gci1 * (1.0f / 2048.0f)) * 2048.0f;

				float2 gu = gf * gf * (3.0f - 2.0f * gf);
				float2 dgu = 6.0f * gf * (1.0f - gf);

				float3 p00 = frac(float3(gci.x, gci.y, gci.x) * 0.1031f); p00 += dot(p00, p00.yzx + 33.33f);
				float h00 = frac((p00.x + p00.y) * p00.z);
				float3 p10 = frac(float3(gci1.x, gci.y, gci1.x) * 0.1031f); p10 += dot(p10, p10.yzx + 33.33f);
				float h10 = frac((p10.x + p10.y) * p10.z);
				float3 p01 = frac(float3(gci.x, gci1.y, gci.x) * 0.1031f); p01 += dot(p01, p01.yzx + 33.33f);
				float h01 = frac((p01.x + p01.y) * p01.z);
				float3 p11 = frac(float3(gci1.x, gci1.y, gci1.x) * 0.1031f); p11 += dot(p11, p11.yzx + 33.33f);
				float h11 = frac((p11.x + p11.y) * p11.z);

				float a0 = h00;
				float b0 = h10 - h00;
				float c0 = h01 - h00;
				float d0 = h00 - h10 - h01 + h11;
				float val = (a0 + b0 * gu.x + c0 * gu.y + d0 * gu.x * gu.y - 0.5f) * amp * octFade;
				float2 dRot = float2((b0 + d0 * gu.y) * dgu.x, (c0 + d0 * gu.x) * dgu.y) * (amp * octFade * (0.45f + 0.15f * float(oct)));

				if (oct < 2)
				{
					macroSort += val;
				}
				else
				{
					grainSignal += val;
					grainGrad += basisX * dRot.x + basisY * dRot.y;
				}

				float2 nextX = float2(basisX.x * 0.8f - basisX.y * 0.6f, basisX.x * 0.6f + basisX.y * 0.8f);
				float2 nextY = float2(-nextX.y, nextX.x);
				basisX = nextX;
				basisY = nextY;
			}

			// Millimeter quartz/shell flecks and dark heavy-mineral specks in close-up
			float2 fCell = floor(worldM * 190.0f);
			fCell = fCell - floor(fCell * (1.0f / 2048.0f)) * 2048.0f;
			float3 fp3 = frac(float3(fCell.x, fCell.y, fCell.x) * 0.1031f); fp3 += dot(fp3, fp3.yzx + 33.33f);
			float fineH = frac((fp3.x + fp3.y) * fp3.z);
			float fineFade = smoothstep(18.0f, 3.5f, camDistM);
			float lightFleck = smoothstep(0.74f, 0.94f, fineH) * fineFade;
			float darkSpeck = smoothstep(0.24f, 0.04f, fineH) * fineFade;

			// Desaturated natural coastal buff-taupe quartz-feldspar sand (linear RGB)
			float3 dryBase = lerp(float3(0.275f, 0.254f, 0.225f), float3(0.332f, 0.308f, 0.274f), saturate(0.5f + 0.85f * macroSort));
			float duneTint = smoothstep(180.0f, 350.0f, WorldPos.z - seaZ);
			dryBase = lerp(dryBase, float3(0.258f, 0.242f, 0.218f), duneTint * 0.60f);
			float3 drySand = dryBase * (1.0f + grainSignal * 0.24f) * (1.0f - 0.28f * darkSpeck) + lightFleck * float3(0.052f, 0.050f, 0.045f);

			// Two-stage physical wetting: capillary damp darkening -> pore-saturated film darkening (neutral taupe, no caramel shift)
			float dampMask = smoothstep(0.04f, 0.56f, wet);
			float filmMask = smoothstep(0.54f, 0.93f, wet);
			float3 dampSand = drySand * float3(0.45f, 0.445f, 0.44f);
			float3 wetSand = drySand * float3(0.35f, 0.35f, 0.355f);
			float3 sandCol = lerp(lerp(drySand, dampSand, dampMask), wetSand, filmMask);
		)")) + TEXT(R"(
			// Geometric landscape slope used strictly for world-space normal (never inside UV projections)
			float3 geoN = normalize(VertNormal);
			float2 baseSlope = -geoN.xy / max(geoN.z, 0.18f);

			// Distortion-free world-space domain-warped fBM for sinuous lacy tide lines & feathery stranded foam
			float2 wUv = float2(worldM.x * 5.6f, worldM.y * 1.65f);
			wUv.x += 0.70f * sin(worldM.y * 2.2f + cos(worldM.x * 2.6f)) + 0.32f * cos(worldM.y * 5.4f - worldM.x * 3.7f);
			wUv.y += 0.42f * cos(worldM.x * 3.1f + sin(worldM.y * 1.8f));

			float fbmWisp = 0.0f;
			float fbmFine = 0.0f;
			float wAmp = 0.52f;
			float2 wp = wUv;
			[unroll] for (int wo = 0; wo < 4; ++wo)
			{
				float2 wci = floor(wp);
				float2 wcf = frac(wp);
				float2 wcu = wcf * wcf * (3.0f - 2.0f * wcf);
				float2 wc0 = wci - floor(wci * (1.0f / 2048.0f)) * 2048.0f;
				float2 wc1 = wc0 + float2(1.0f, 1.0f);
				wc1 = wc1 - floor(wc1 * (1.0f / 2048.0f)) * 2048.0f;

				float3 q00 = frac(float3(wc0.x, wc0.y, wc0.x) * 0.1031f); q00 += dot(q00, q00.yzx + 33.33f);
				float wh00 = frac((q00.x + q00.y) * q00.z);
				float3 q10 = frac(float3(wc1.x, wc0.y, wc1.x) * 0.1031f); q10 += dot(q10, q10.yzx + 33.33f);
				float wh10 = frac((q10.x + q10.y) * q10.z);
				float3 q01 = frac(float3(wc0.x, wc1.y, wc0.x) * 0.1031f); q01 += dot(q01, q01.yzx + 33.33f);
				float wh01 = frac((q01.x + q01.y) * q01.z);
				float3 q11 = frac(float3(wc1.x, wc1.y, wc1.x) * 0.1031f); q11 += dot(q11, q11.yzx + 33.33f);
				float wh11 = frac((q11.x + q11.y) * q11.z);

				float wnv = lerp(lerp(wh00, wh10, wcu.x), lerp(wh01, wh11, wcu.x), wcu.y);
				fbmWisp += wAmp * wnv;
				if (wo >= 2)
				{
					fbmFine += (wAmp * 4.8f) * wnv;
				}
				wp = float2(wp.x * 1.68f - wp.y * 1.24f, wp.x * 1.24f + wp.y * 1.68f) + float2(13.7f, 29.3f);
				wAmp *= 0.50f;
			}
			fbmWisp = saturate(fbmWisp);
			fbmFine = saturate(fbmFine);

			float wispRidge1 = pow(saturate(1.0f - abs(fbmWisp * 2.0f - 1.0f)), 2.4f);
			float wispRidge2 = pow(saturate(1.0f - abs(fbmFine * 2.0f - 1.0f)), 2.2f);
			float wispFroth = smoothstep(0.42f, 0.78f, fbmWisp * 0.58f + fbmFine * 0.42f);

			// High-frequency non-circular aerated micro-froth grain (smooth value noise at 95/m)
			float2 mfP = worldM * 95.0f;
			float2 mfI = floor(mfP);
			float2 mfF = frac(mfP);
			float2 mfU = mfF * mfF * (3.0f - 2.0f * mfF);
			float2 mc0 = mfI - floor(mfI * (1.0f / 2048.0f)) * 2048.0f;
			float2 mc1 = mc0 + float2(1.0f, 1.0f);
			mc1 = mc1 - floor(mc1 * (1.0f / 2048.0f)) * 2048.0f;
			float3 mp00 = frac(float3(mc0.x, mc0.y, mc0.x) * 0.1031f); mp00 += dot(mp00, mp00.yzx + 33.33f);
			float3 mp10 = frac(float3(mc1.x, mc0.y, mc1.x) * 0.1031f); mp10 += dot(mp10, mp10.yzx + 33.33f);
			float3 mp01 = frac(float3(mc0.x, mc1.y, mc0.x) * 0.1031f); mp01 += dot(mp01, mp01.yzx + 33.33f);
			float3 mp11 = frac(float3(mc1.x, mc1.y, mc1.x) * 0.1031f); mp11 += dot(mp11, mp11.yzx + 33.33f);
			float mVal = lerp(
				lerp(frac((mp00.x + mp00.y) * mp00.z), frac((mp10.x + mp10.y) * mp10.z), mfU.x),
				lerp(frac((mp01.x + mp01.y) * mp01.z), frac((mp11.x + mp11.y) * mp11.z), mfU.x),
				mfU.y);
			float microFade = exp(-pow(camDistM * 95.0f * 0.00075f, 2.0f));
			float frothMicro = lerp(0.82f, 0.55f + 0.45f * mVal, microFade);

			float SmoothedMark = saturate(0.40f * swashMark + 0.60f * mAvg);
			float wetEdgeBand = smoothstep(0.04f, 0.22f, wet) * smoothstep(0.92f, 0.40f, wet) * domainMask;
			float wetCoord = wet * 13.0f + (fbmWisp - 0.5f) * 2.4f + (fbmFine - 0.5f) * 0.9f;
			float contourWave = pow(saturate(0.5f + 0.5f * cos(wetCoord * 3.14159265f)), 5.0f);
			float liveLip = saturate(Foam.r * 0.95f) * smoothstep(0.0002f, 0.003f, waterDepthM) * smoothstep(0.026f, 0.005f, waterDepthM) * domainMask;

			// Bleached shell-grit / fine detritus tide-line trace
			float tideBand = saturate(SmoothedMark * 1.10f + wetEdgeBand * contourWave * 0.55f) * (1.0f - submerged);
			float gritPattern = saturate(wispRidge1 * 0.62f + wispRidge2 * 0.42f + contourWave * 0.38f);
			float gritAlpha = saturate(tideBand * smoothstep(0.24f, 0.78f, gritPattern)) * 0.48f;
			sandCol = lerp(sandCol, float3(0.425f, 0.404f, 0.370f), gritAlpha);

			// Wispy stranded seafoam filaments & frothy tide lines
			float foamSignal = max(SmoothedMark * 1.30f, liveLip) * (1.0f - submerged * 0.85f);
			float strandMask = saturate(wispRidge1 * 0.68f + wispRidge2 * 0.42f + contourWave * 0.46f);
			float thinWisps = smoothstep(0.05f, 0.36f, foamSignal) * smoothstep(0.34f, 0.82f, strandMask + foamSignal * 0.22f);
			float thickWisps = smoothstep(0.30f, 0.80f, foamSignal) * wispFroth * (0.50f + 0.50f * contourWave);
			float foamWispAlpha = saturate(max(thinWisps * 0.84f, thickWisps) * frothMicro * 0.90f);
			float3 strandedFoamCol = lerp(float3(0.72f, 0.715f, 0.695f), float3(0.89f, 0.89f, 0.875f), saturate(foamSignal));
			sandCol = lerp(sandCol, strandedFoamCol, foamWispAlpha);

			// Subtle non-grid organic underwater caustics when submerged in clear shallow water
			float2 cUv = worldM * 2.1f + float2(sin(worldM.y * 1.4f + simTime * 1.1f), cos(worldM.x * 1.3f - simTime * 0.9f)) * 0.65f;
			float cWaveA = sin(cUv.x * 2.7f + cUv.y * 1.9f + simTime * 1.5f);
			float cWaveB = sin(cUv.x * 1.8f - cUv.y * 2.9f - simTime * 1.2f);
			float caust = pow(saturate(0.5f + 0.5f * cWaveA * cWaveB), 3.0f);
			float caustMask = smoothstep(0.02f, 0.18f, waterDepthM) * smoothstep(2.0f, 0.3f, waterDepthM) * (1.0f - saturate(Foam.r * domainMask));
			sandCol *= 1.0f + caust * 0.16f * caustMask;

			// Roughness & Specular: matte dry sand, mirror-like wet film (Toksvig distance floor), no double specular underwater
			float wetFilmRough = lerp(0.075f, 0.16f, saturate(camDistM / 90.0f));
			float rough = lerp(lerp(0.90f, 0.50f, dampMask), wetFilmRough, filmMask);
			rough = lerp(rough, 0.68f, submerged);
			rough = lerp(rough, 0.78f, gritAlpha);
			rough = lerp(rough, 0.56f, foamWispAlpha);
			OutRoughness = rough;

			float spec = lerp(lerp(0.27f, 0.30f, dampMask), 0.36f, filmMask);
			spec = lerp(spec, 0.22f, submerged);
			spec = lerp(spec, 0.32f, foamWispAlpha);
			OutSpecular = spec;

			// True world-space normal: geometric landscape slope + dynamic WPO slope + distortion-free wind ripples / grain / foam micro-relief
			float windMask = pow(saturate(1.0f - wet * 1.45f), 2.0f) * (1.0f - submerged) * smoothstep(45.0f, 10.0f, camDistM);
			float ripPhase = worldM.x * 32.0f + worldM.y * 4.5f + 2.6f * sin(worldM.y * 1.7f + macroSort * 3.2f) + 1.1f * cos(worldM.x * 2.3f - worldM.y * 2.9f);
			float2 ripDir = normalize(float2(1.0f, 0.14f + 0.12f * cos(worldM.y * 1.7f)));
			float ripSlope = cos(ripPhase + 0.38f * sin(ripPhase)) * 0.095f * windMask;
			float2 swashUndul = float2(cos(worldM.x * 2.1f + sin(worldM.y * 1.7f)), sin(worldM.y * 2.4f - cos(worldM.x * 1.5f))) * 0.012f * (1.0f - filmMask * 0.45f);
			float grainNormWeight = lerp(0.24f, 0.022f, filmMask) * (1.0f - submerged * 0.6f);
			float2 wetDir = (dot(gradWet, gradWet) > 1e-6f) ? normalize(-gradWet) : float2(1.0f, 0.0f);
			float2 foamSlope = (wetDir * (wispRidge1 - 0.5f) + float2(-wetDir.y, wetDir.x) * (wispRidge2 - 0.5f)) * (0.12f * foamWispAlpha);

			float2 microSlope = ripDir * ripSlope + swashUndul + grainGrad * grainNormWeight;
			float2 totalSlope = baseSlope + wpoSlope + microSlope + foamSlope;
			OutNormal = normalize(float3(-totalSlope.x, -totalSlope.y, 1.0f));

			return sandCol;
		)");

		auto* ShadeNode = AddCustomNode(
			Mat,
			TEXT("SwashSandShade"),
			CMOT_Float3,
			SandShadeCode,
			{
				{ TEXT("WorldPos"), WorldPos },
				{ TEXT("CamPos"), CamPos },
				{ TEXT("VertNormal"), VertNormal },
				{ TEXT("OriginExtent"), MPCOrigin },
				{ TEXT("SeaTime"), MPCSea },
				{ TEXT("Surf"), SurfSample },
				{ TEXT("Foam"), FoamSample },
				{ TEXT("Sand"), SandSample },
				{ TEXT("SandPX"), SandPXSample },
				{ TEXT("SandMX"), SandMXSample },
				{ TEXT("SandPY"), SandPYSample },
				{ TEXT("SandMY"), SandMYSample }
			},
			{
				{ TEXT("OutSpecular"), CMOT_Float1 },
				{ TEXT("OutRoughness"), CMOT_Float1 },
				{ TEXT("OutNormal"), CMOT_Float3 }
			},
			-200, 120);

		UMaterialEditorOnlyData* EdData = Mat->GetEditorOnlyData();
		EdData->BaseColor.Connect(0, ShadeNode);
		EdData->Specular.Connect(1, ShadeNode);
		EdData->Roughness.Connect(2, ShadeNode);
		EdData->Normal.Connect(3, ShadeNode);
		EdData->WorldPositionOffset.Connect(0, WPONode);

		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
		return Mat;
	}

	static UMaterial* BuildBoulderMaterial(
		UMaterialParameterCollection* MPC,
		UTextureRenderTarget2D* FoamRT)
	{
		UMaterial* Mat = CreateDemoAsset<UMaterial>(TEXT("M_SwashBoulder"));
		Mat->MaterialDomain = MD_Surface;
		Mat->BlendMode = BLEND_Opaque;
		Mat->SetShadingModel(MSM_DefaultLit);
		Mat->bTangentSpaceNormal = false;

		UMaterialExpression* SimUV = nullptr;
		UMaterialExpression* FFTUV = nullptr;
		UMaterialExpression* WorldPos = nullptr;
		UMaterialExpression* MPCOrigin = nullptr;
		UMaterialExpression* MPCSea = nullptr;
		UMaterialExpression* MPCFoam = nullptr;
		UMaterialExpression* Zero = nullptr;
		BuildUVNodes(Mat, MPC, SimUV, FFTUV, WorldPos, MPCOrigin, MPCSea, MPCFoam, Zero);

		auto* FoamSample = AddRTParamSample(Mat, TEXT("SwashFoamTex"), FoamRT, SimUV, Zero, -600, 0);

		FString RockCode = TEXT(R"(
			float3 p = WorldPos * 0.014f;
			// Smooth multi-frequency granite marbling (no discrete voxel floor blocks)
			float m1 = 0.5f + 0.5f * sin(p.x * 2.4f + cos(p.y * 2.9f + p.z * 1.7f)) * cos(p.y * 2.6f - sin(p.z * 2.3f));
			float m2 = 0.5f + 0.5f * sin(p.x * 6.8f - p.z * 5.3f + sin(p.y * 6.1f)) * cos(p.y * 7.4f + p.x * 4.9f);
			float m3 = 0.5f + 0.5f * sin((p.x + p.y) * 19.0f) * cos((p.y - p.z) * 21.0f);
			float3 dryRock = lerp(float3(0.22f, 0.20f, 0.18f), float3(0.38f, 0.35f, 0.32f), 0.50f * m1 + 0.32f * m2 + 0.18f * m3);

			// Foam.a stores dynamic rock wetline Z in cm from CS_SurfFoam
			float wetlineZ = Foam.a;
			float wetFactor = smoothstep(wetlineZ + 14.0f, wetlineZ - 4.0f, WorldPos.z);

			float3 wetRock = dryRock * float3(0.38f, 0.37f, 0.36f);
			float3 col = lerp(dryRock, wetRock, wetFactor);
			OutRoughness = lerp(0.85f, 0.14f, wetFactor);
			return col;
		)");

		auto* RockNode = AddCustomNode(
			Mat,
			TEXT("SwashBoulderShade"),
			CMOT_Float3,
			RockCode,
			{
				{ TEXT("WorldPos"), WorldPos },
				{ TEXT("Foam"), FoamSample }
			},
			{
				{ TEXT("OutRoughness"), CMOT_Float1 }
			},
			-220, 60);

		UMaterialEditorOnlyData* EdData = Mat->GetEditorOnlyData();
		EdData->BaseColor.Connect(0, RockNode);
		EdData->Roughness.Connect(1, RockNode);

		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
		return Mat;
	}

	// Builds a procedural coastal granite boulder UStaticMesh with collision so SwashSolid traces hit its true shape.
	static UStaticMesh* BuildGraniteBoulderMesh(UMaterialInterface* RockMat)
	{
		UStaticMesh* Mesh = CreateDemoAsset<UStaticMesh>(TEXT("SM_GraniteBoulder"));

		// Subdivided icosphere (3 subdivisions => 642 verts, 1280 tris)
		TArray<FVector3f> Verts;
		TArray<FIntVector> Tris;
		const float Phi = (1.0f + FMath::Sqrt(5.0f)) * 0.5f;
		auto AddNorm = [&Verts](float x, float y, float z)
		{
			Verts.Add(FVector3f(x, y, z).GetSafeNormal());
		};
		AddNorm(-1, Phi, 0); AddNorm(1, Phi, 0); AddNorm(-1, -Phi, 0); AddNorm(1, -Phi, 0);
		AddNorm(0, -1, Phi); AddNorm(0, 1, Phi); AddNorm(0, -1, -Phi); AddNorm(0, 1, -Phi);
		AddNorm(Phi, 0, -1); AddNorm(Phi, 0, 1); AddNorm(-Phi, 0, -1); AddNorm(-Phi, 0, 1);

		Tris = {
			{0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},
			{1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
			{3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},
			{4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1}
		};

		for (int32 Sub = 0; Sub < 4; ++Sub)
		{
			TMap<uint64, int32> MidCache;
			auto GetMid = [&](int32 A, int32 B) -> int32
			{
				uint64 Key = (uint64(FMath::Min(A, B)) << 32) | uint32(FMath::Max(A, B));
				if (int32* Found = MidCache.Find(Key))
				{
					return *Found;
				}
				int32 NewIdx = Verts.Add(((Verts[A] + Verts[B]) * 0.5f).GetSafeNormal());
				MidCache.Add(Key, NewIdx);
				return NewIdx;
			};

			TArray<FIntVector> NextTris;
			NextTris.Reserve(Tris.Num() * 4);
			for (const FIntVector& T : Tris)
			{
				int32 ab = GetMid(T.X, T.Y);
				int32 bc = GetMid(T.Y, T.Z);
				int32 ca = GetMid(T.Z, T.X);
				NextTris.Add({ T.X, ab, ca });
				NextTris.Add({ T.Y, bc, ab });
				NextTris.Add({ T.Z, ca, bc });
				NextTris.Add({ ab, bc, ca });
			}
			Tris = MoveTemp(NextTris);
		}

		// Displace into craggy coastal granite boulder (unit radius ~100 cm)
		for (FVector3f& V : Verts)
		{
			float f1 = FMath::Sin(V.X * 2.7f + 0.5f) * FMath::Cos(V.Y * 3.1f - 0.3f) * FMath::Sin(V.Z * 2.3f + 1.1f);
			float f2 = FMath::Sin(V.X * 6.4f + V.Z * 4.2f) * FMath::Cos(V.Y * 5.9f - V.X * 3.1f);
			float Ridge = 1.0f - FMath::Abs(f1);
			float Radius = 100.0f * (0.83f + 0.17f * Ridge + 0.05f * f2);
			V *= Radius;
			V.Z *= 0.68f;
			if (V.Z < -35.0f)
			{
				V.Z = -35.0f + (V.Z + 35.0f) * 0.3f;
			}
		}

		// Compute smooth vertex normals
		TArray<FVector3f> Normals;
		Normals.Init(FVector3f::ZeroVector, Verts.Num());
		for (const FIntVector& T : Tris)
		{
			FVector3f E1 = Verts[T.Y] - Verts[T.X];
			FVector3f E2 = Verts[T.Z] - Verts[T.X];
			FVector3f FN = FVector3f::CrossProduct(E1, E2);
			Normals[T.X] += FN;
			Normals[T.Y] += FN;
			Normals[T.Z] += FN;
		}
		for (FVector3f& N : Normals)
		{
			N = N.GetSafeNormal();
		}

		FMeshDescription MeshDesc;
		FStaticMeshAttributes Attrs(MeshDesc);
		Attrs.Register();

		TVertexAttributesRef<FVector3f> Positions = Attrs.GetVertexPositions();
		TVertexInstanceAttributesRef<FVector3f> InstanceNormals = Attrs.GetVertexInstanceNormals();
		TVertexInstanceAttributesRef<FVector2f> InstanceUVs = Attrs.GetVertexInstanceUVs();
		InstanceUVs.SetNumChannels(1);

		FPolygonGroupID PolyGroup = MeshDesc.CreatePolygonGroup();
		TArray<FVertexID> VertexIDs;
		VertexIDs.Reserve(Verts.Num());
		for (const FVector3f& P : Verts)
		{
			FVertexID VID = MeshDesc.CreateVertex();
			Positions[VID] = P;
			VertexIDs.Add(VID);
		}

		for (const FIntVector& T : Tris)
		{
			TArray<FVertexInstanceID> TriInst;
			int32 Idx[3] = { T.X, T.Z, T.Y }; // outward CCW winding for UE
			for (int32 c = 0; c < 3; ++c)
			{
				FVertexInstanceID VI = MeshDesc.CreateVertexInstance(VertexIDs[Idx[c]]);
				InstanceNormals[VI] = Normals[Idx[c]];
				InstanceUVs.Set(VI, 0, FVector2f(Verts[Idx[c]].X * 0.005f + 0.5f, Verts[Idx[c]].Y * 0.005f + 0.5f));
				TriInst.Add(VI);
			}
			MeshDesc.CreatePolygon(PolyGroup, TriInst);
		}

		TArray<const FMeshDescription*> Descs;
		Descs.Add(&MeshDesc);
		Mesh->SetStaticMaterials({ FStaticMaterial(RockMat, TEXT("Granite")) });
		UStaticMesh::FBuildMeshDescriptionsParams Params;
		Params.bFastBuild = false;
		Params.bAllowCpuAccess = true;
		Params.bBuildSimpleCollision = true;
		Mesh->bAllowCPUAccess = true;
		Mesh->BuildFromMeshDescriptions(Descs, Params);
		Mesh->CreateBodySetup();
		if (UBodySetup* BS = Mesh->GetBodySetup())
		{
			BS->CollisionTraceFlag = CTF_UseComplexAsSimple;
			BS->InvalidatePhysicsData();
			BS->CreatePhysicsMeshes();
		}
		return Mesh;
	}

	// Natural coastal beach profile (in UE cm, Z=0 is mean sea level):
	// X < 0 = offshore shelf & breaking sandbar; X = 0 = shoreline; X > 0 = foreshore swash slope & backshore dunes.
	static float EvaluateBeachHeightCm(float WorldXCm, float WorldYCm)
	{
		float X = WorldXCm * 0.01f; // meters
		float Y = WorldYCm * 0.01f;

		// Subtle shoreline bay curvature
		float ShoreCurve = 1.6f * FMath::Sin(Y * 0.045f) + 0.7f * FMath::Cos(Y * 0.11f);
		float Xs = X - ShoreCurve;

		float HeightM = 0.0f;
		if (Xs >= 0.0f)
		{
			// Foreshore swash slope (~1:12) rising into gentle berm & dunes
			HeightM = Xs * 0.088f + 0.0022f * Xs * Xs;
			// Backshore dune undulation above 2.0m
			float DuneWeight = FMath::SmoothStep(16.0f, 36.0f, Xs);
			HeightM += DuneWeight * (0.9f * FMath::Sin(Y * 0.13f + 0.8f) * FMath::Cos(Xs * 0.09f) + 0.5f);
		}
		else
		{
			// Submerged foreshore + curved shallow sandbar around Xs = -16m that trips swells into natural breaking bores!
			float OffshoreSlope = Xs * 0.085f;
			float Sandbar = (0.56f + 0.18f * FMath::Cos(Y * 0.085f)) * FMath::Exp(-FMath::Square((Xs + 17.5f) / 6.5f));
			// FMath::SmoothStep needs A < B: the drop starts 24 m out and is complete at 60 m.
			float DeepDrop = -1.8f * FMath::SmoothStep(24.0f, 60.0f, -Xs);
			HeightM = FMath::Max(OffshoreSlope + Sandbar + DeepDrop, -4.8f);
		}

		// Subtle natural cusp undulation along shore
		HeightM += 0.08f * FMath::Sin(Y * 0.28f) * FMath::Exp(-FMath::Square(Xs / 14.0f));
		return HeightM * 100.0f;
	}

	static void BeginCommandletFrame(UWorld* World)
	{
	}

	static void EndCommandletFrame(UWorld* World)
	{
		if (World)
		{
			World->SendAllEndOfFrameUpdates();
		}
		const uint64 Frame = ++GFrameCounter;
		ENQUEUE_RENDER_COMMAND(SwashEndFrameRT)(
			[Frame](FRHICommandListImmediate& RHICmdList)
			{
				GFrameCounterRenderThread = Frame;
				RHICmdList.EndFrame();
			});
		FlushRenderingCommands();
	}

	static bool IsFiniteColor(const FLinearColor& C)
	{
		return FMath::IsFinite(C.R) && FMath::IsFinite(C.G) && FMath::IsFinite(C.B) && FMath::IsFinite(C.A);
	}

	static bool ReadField(UTextureRenderTarget2D* Target, int32 Size, TArray<FLinearColor>& Values)
	{
		auto* Resource = Target ? Target->GameThread_GetRenderTargetResource() : nullptr;
		if (!Resource || !Resource->ReadLinearColorPixels(Values, FReadSurfaceDataFlags(RCM_MinMax))
			|| Values.Num() != Size * Size || Values.ContainsByPredicate([](const auto& C) { return !IsFiniteColor(C); }))
		{
			UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: failed, incomplete or nonfinite readback for %s"), *GetNameSafe(Target));
			return false;
		}
		return true;
	}

	static bool ValidateDemo(UWorld* World, ASwashShoreSimulationActor*& Sim, AWaterZone*& Zone)
	{
		int32 Tagged = 0;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (auto* Candidate = Cast<ASwashShoreSimulationActor>(*It))
			{
				if (Sim) { UE_LOG(LogTemp, Error, TEXT("Multiple Swash simulations")); return false; }
				Sim = Candidate;
			}
			if (It->IsA<AWaterZone>()) { Zone = CastChecked<AWaterZone>(*It); }
			Tagged += It->ActorHasTag(TEXT("SwashSolid"));
		}
		if (!Sim || !Zone || !Zone->GetWaterMeshComponent() || !Sim->TargetOcean || !Sim->TargetLandscape
			|| !Sim->TargetMPC || !Sim->SpraySystem || !Tagged || !Sim->TargetOcean->GetWaterBodyComponent()
			|| !Cast<USwashWaterWaves>(Sim->TargetOcean->GetWaterWaves()))
		{
			UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: missing simulation, zone, ocean, Swash waves, landscape, collection, spray or tagged rocks"));
			return false;
		}
		const FString Root = FPackageName::GetLongPackagePath(Sim->TargetMPC->GetPackage()->GetName());
		auto Check = [&Root](UObject* Object, const TCHAR* Name)
		{
			if (!Object || Object->GetPackage()->GetName() != Root / Name)
			{
				UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: expected %s/%s, found %s"), *Root, Name, *GetPathNameSafe(Object));
				return false;
			}
			return true;
		};
		if (!Check(Sim->TargetMPC, TEXT("MPC_SwashShore")) || !Check(Sim->SpraySystem, TEXT("NS_SwashSpray"))
			|| !Check(Sim->TargetOcean->GetWaterBodyComponent()->GetWaterMaterial(), TEXT("M_SwashOcean"))
			|| !Check(Zone->GetWaterMeshComponent()->FarDistanceMaterial, TEXT("M_SwashOcean"))
			|| !Check(Sim->TargetLandscape->LandscapeMaterial, TEXT("M_SwashBeachLandscape"))
			|| !Check(Sim->SurfaceRT, TEXT("RT_SwashSurface")) || !Check(Sim->FoamRT, TEXT("RT_SwashFoam"))
			|| !Check(Sim->DriftRT, TEXT("RT_SwashDrift")) || !Check(Sim->SandStateRT, TEXT("RT_SwashSandState"))
			|| !Check(Sim->FFTDisplacementRT, TEXT("RT_SwashFFTDisp")) || !Check(Sim->FFTNormalRT, TEXT("RT_SwashFFTNormal"))
			|| !Check(Sim->RollerRT, TEXT("RT_SwashRoller"))) { return false; }
		for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
		{
			if (It->ActorHasTag(TEXT("SwashSolid")) && !Check(It->GetStaticMeshComponent()->GetMaterial(0), TEXT("M_SwashBoulder")))
			{
				return false;
			}
		}
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: validated %s, %d tagged solids, assets %s"), *World->GetName(), Tagged, *Root);
		return true;
	}

	// Isolate a single downwind Fourier mode from the real GPU tile. For an inverse transform with
	// positive twiddles, H(t+dt) rotates clockwise and horizontal displacement is +i times H.
	static bool CheckFFT(ASwashShoreSimulationActor& Sim, bool bAlongY)
	{
		Sim.WindSettings.WindDirectionDegrees = bAlongY ? 90.0f : 0.0f;
		Sim.WindSettings.WindSpeed = 9.0f;
		Sim.WindSettings.ChoppyScale = 1;
		constexpr int32 Size = 256;
		constexpr int32 Mode = 5;
		constexpr float Dt = 1.0f / 30.0f;
		FVector2D H[2], D[2];
		for (int32 Frame = 0; Frame < 2; ++Frame)
		{
			Sim.StepSimulation(Dt);
			FlushRenderingCommands();
			TArray<FLinearColor> Values;
			if (!ReadField(Sim.FFTDisplacementRT, Size, Values)) { return false; }
			H[Frame] = D[Frame] = FVector2D::ZeroVector;
			for (int32 I = 0; I < Size; ++I)
			{
				const double Phase = -UE_TWO_PI * Mode * I / Size;
				const FVector2D Weight(FMath::Cos(Phase), FMath::Sin(Phase));
				for (int32 J = 0; J < Size; ++J)
				{
					const FLinearColor& C = Values[bAlongY ? I * Size + J : J * Size + I];
					H[Frame] += Weight * C.B;
					D[Frame] += Weight * (bAlongY ? C.G : C.R);
				}
			}
		}
		const double Angle = FMath::Atan2(H[0] ^ H[1], H[0] | H[1]);
		const double K = UE_TWO_PI * Mode / Sim.WindSettings.PatchSizeMeters;
		const double Expected = -Dt * FMath::Sqrt(9.81 * K * (1 + FMath::Square(K / 370.0)) * FMath::Tanh(K * Sim.SwellSettings.ShelfDepthMeters));
		UE_LOG(LogTemp, Display, TEXT("Swash checks: wind %.0f phase %.6f expected %.6f"), Sim.WindSettings.WindDirectionDegrees, Angle, Expected);
		return H[0].Size() > 0.01 && FMath::Abs(Angle - Expected) < 0.005
			&& (D[0] - FVector2D(-H[0].Y, H[0].X)).Size() < H[0].Size() * 0.01;
	}

	// Exercises the same public entry points as Blueprint. The loaded world is discarded without saving.
	static bool RunChecks(ASwashShoreSimulationActor& Sim)
	{
		Sim.bSpray = false;
		Sim.SwellGain = 0;
		Sim.SeepGain = 0;
		Sim.ResetSimulation();
		Sim.StepSimulation(0);
		if (Sim.SimulatedTime != 0) { return false; }
		Sim.SingleStep();
		FlushRenderingCommands();
		const int32 N = Sim.GridResolution;
		TArray<FLinearColor> Clean, Water, Sand;
		if (!ReadField(Sim.SurfaceRT, N, Clean)) { return false; }
		TArray<int32> Cells;
		Sim.ResetSimulation();
		for (int32 I = 0; I < 17; ++I)
		{
			const int32 X = N / 4;
			const int32 Y = (I + 2) * N / 21;
			Cells.Add(Y * N + X);
			const FVector Position = Sim.GetActorLocation() + FVector(X + 0.5 - N * 0.5, Y + 0.5 - N * 0.5, 0) * (100 * Sim.SimExtentMeters / N);
			Sim.AddWaterImpulse(Position, 75, 12, FVector2D::ZeroVector, 0);
			if (I < 9) { Sim.ModifySandHeight(Position, 75, -20); }
		}
		for (int32 Frame = 0; Frame < 3; ++Frame)
		{
			Sim.SingleStep();
			FlushRenderingCommands();
			if (!ReadField(Sim.SurfaceRT, N, Water) || !ReadField(Sim.SandStateRT, N, Sand)) { return false; }
			for (int32 I = 0; I < Cells.Num(); ++I)
			{
				const int32 Cell = Cells[I];
				const bool bLifted = Water[Cell].G - Clean[Cell].G > 0.04f;
				const bool bDug = Sand[Cell].A < -0.1f;
				if (bLifted != (I < Frame * 16) || bDug != (I < FMath::Min(9, Frame * 8)))
				{
					UE_LOG(LogTemp, Error, TEXT("Swash checks: frame %d command %d depth change %.5f sand %.5f"), Frame, I, Water[Cell].G - Clean[Cell].G, Sand[Cell].A);
					return false;
				}
			}
		}
		Sim.ResetSimulation();
		Sim.SingleStep();
		FlushRenderingCommands();
		if (!ReadField(Sim.SurfaceRT, N, Water) || !ReadField(Sim.SandStateRT, N, Sand)) { return false; }
		for (int32 I = 0; I < Clean.Num(); ++I)
		{
			if (!Clean[I].Equals(Water[I], 1.e-5f) || Sand[I].A != 0) { return false; }
		}

		auto* Source = CastChecked<USwashWaterWaves>(Sim.TargetOcean->GetWaterWaves());
		const FVector P(-2800, 240, 0);
		if (Source->GetSimpleWaveHeightAtPosition(P, 110, 123) != 0) { return false; }
		Sim.SwellGain = 1.25f;
		Sim.SwellSettings.PeriodSeconds = 11;
		Sim.SwellSettings.DirectionDegrees = 24;
		Sim.SwellSettings.ShelfDepthMeters = 4;
		Sim.SingleStep();
		auto* Reference = NewObject<USwashWaterWaves>();
		Reference->SwellSettings = Sim.SwellSettings;
		Reference->SwellGain = Sim.SwellGain;
		FVector Normal;
		const float Expected = Reference->GetSimpleWaveHeightAtPosition(P, 1000, Sim.SimulatedTime);
		if (!FMath::IsNearlyEqual(Source->GetWaveHeightAtPosition(P, 110, 123, Normal), Expected, 0.001f)
			|| !FMath::IsNearlyEqual(Source->GetSimpleWaveHeightAtPosition(P, 110, 123), Expected, 0.001f)
			|| Source->GetWaveAttenuationFactor(P, 110, 220) != 0.5f) { return false; }
		Sim.BindOceanWaves();
		if (Sim.TargetOcean->GetWaterWaves() == Source) { return false; }
		AWaterBodyOcean* Original = Sim.TargetOcean;
		Sim.TargetOcean = nullptr;
		Sim.SingleStep();
		if (Original->GetWaterWaves() != Source || Source->Driver.IsValid()) { return false; }
		Sim.TargetOcean = Original;
		Sim.SimExtentMeters -= 1;
		Sim.SingleStep();
		if (Sim.SimulatedTime > 0.017 || Sim.bTerrainStale) { return false; }
		return CheckFFT(Sim, false) && CheckFFT(Sim, true);
	}

	static bool CaptureViewToPNG(
		UWorld* World,
		const FVector& EyeLocation,
		const FRotator& EyeRotation,
		float FOVDeg,
		const FString& OutFilePath)
	{
		constexpr int32 Width = 1920;
		constexpr int32 Height = 1080;

		UTextureRenderTarget2D* CaptureRT = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
		CaptureRT->RenderTargetFormat = RTF_RGBA16f;
		CaptureRT->ClearColor = FLinearColor::Black;
		CaptureRT->bAutoGenerateMips = false;
		CaptureRT->InitAutoFormat(Width, Height);
		CaptureRT->UpdateResourceImmediate(true);

		ASceneCapture2D* CaptureActor = World->SpawnActor<ASceneCapture2D>(EyeLocation, EyeRotation);
		USceneCaptureComponent2D* CaptureComp = CaptureActor ? CaptureActor->GetCaptureComponent2D() : nullptr;
		if (!CaptureComp)
		{
			return false;
		}
		CaptureComp->SetWorldLocationAndRotation(EyeLocation, EyeRotation);
		CaptureComp->UpdateComponentToWorld();
		CaptureComp->TextureTarget = CaptureRT;
		CaptureComp->CaptureSource = ESceneCaptureSource::SCS_FinalToneCurveHDR;
		CaptureComp->FOVAngle = FOVDeg;
		CaptureComp->bCaptureEveryFrame = false;
		CaptureComp->bCaptureOnMovement = false;
		CaptureComp->bAlwaysPersistRenderingState = true;
		CaptureComp->ShowFlags.SetVolumetricFog(true);
		CaptureComp->ShowFlags.SetAtmosphere(true);
		CaptureComp->ShowFlags.SetSkyLighting(true);
		CaptureComp->ShowFlags.SetEyeAdaptation(false);
		CaptureComp->MarkRenderStateDirty();

		// Render warm-up frames while ticking WaterSubsystem
		UWaterSubsystem* WaterSub = UWaterSubsystem::GetWaterSubsystem(World);
		for (int32 i = 0; i < 6; ++i)
		{
			BeginCommandletFrame(World);
			if (WaterSub)
			{
				WaterSub->Tick(1.0f / 60.0f);
			}
			World->SendAllEndOfFrameUpdates();
			CaptureComp->CaptureScene();
			EndCommandletFrame(World);
		}

		FTextureRenderTargetResource* RTRes = CaptureRT->GameThread_GetRenderTargetResource();
		TArray<FLinearColor> HDRPixels;
		if (!RTRes || !RTRes->ReadLinearColorPixels(HDRPixels) || HDRPixels.Num() != Width * Height)
		{
			UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: ReadLinearColorPixels failed for %s"), *OutFilePath);
			CaptureActor->Destroy();
			return false;
		}

		TArray<FColor> Pixels;
		Pixels.SetNumUninitialized(Width * Height);
		uint64 SumRGB = 0;
		for (int32 idx = 0; idx < Width * Height; ++idx)
		{
			if (!IsFiniteColor(HDRPixels[idx]))
			{
				CaptureActor->Destroy();
				return false;
			}
			FColor C = HDRPixels[idx].ToFColor(true); // sRGB encode
			C.A = 255;
			Pixels[idx] = C;
			SumRGB += C.R + C.G + C.B;
		}
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: Captured %s (WorldScene=%d, CompReg=%d, SumRGB=%llu, Center=%d,%d,%d)"),
			*OutFilePath,
			(World && World->Scene) ? 1 : 0,
			CaptureComp->IsRegistered() ? 1 : 0,
			SumRGB,
			Pixels[(Height / 2) * Width + (Width / 2)].R,
			Pixels[(Height / 2) * Width + (Width / 2)].G,
			Pixels[(Height / 2) * Width + (Width / 2)].B);

		TArray64<uint8> PNGBytes;
		FImageUtils::PNGCompressImageArray(Width, Height, Pixels, PNGBytes);
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutFilePath), true);
		bool bSaved = SumRGB > 0 && !PNGBytes.IsEmpty() && FFileHelper::SaveArrayToFile(PNGBytes, *OutFilePath);

		CaptureActor->Destroy();
		return bSaved;
	}
}

USwashDemoBuilderCommandlet::USwashDemoBuilderCommandlet()
{
	IsClient = true;
	IsEditor = true;
	IsServer = false;
	LogToConsole = true;
}

int32 USwashDemoBuilderCommandlet::Main(const FString& Params)
{
	const bool bBuildDemo = FParse::Param(*Params, TEXT("BuildDemo"));
	const bool bRunChecks = FParse::Param(*Params, TEXT("RunChecks"));
	const bool bCapture = FParse::Param(*Params, TEXT("CaptureScreenshots"));

	if (bBuildDemo && (FParse::Param(*Params, TEXT("SkipBuild")) || FParse::Param(*Params, TEXT("ValidateOnly"))))
	{
		UE_LOG(LogTemp, Error, TEXT("-BuildDemo conflicts with -SkipBuild or -ValidateOnly"));
		return 1;
	}
	if (FParse::Param(*Params, TEXT("ValidateOnly")) && (bCapture || bRunChecks))
	{
		UE_LOG(LogTemp, Error, TEXT("-ValidateOnly conflicts with -CaptureScreenshots or -RunChecks"));
		return 1;
	}
	if (bRunChecks && (bBuildDemo || bCapture))
	{
		UE_LOG(LogTemp, Error, TEXT("Run -RunChecks separately from builds and captures"));
		return 1;
	}
	if ((bBuildDemo || bCapture || bRunChecks) && !ASwashShoreSimulationActor::CanSimulate())
	{
		UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: rendering required. Use -AllowCommandletRendering -RenderOffscreen with SM5 or newer."));
		return 1;
	}

	// Ensure UWaterMeshComponent creates its SceneProxy immediately in commandlet captures without skipping for async PSO precaching
	if (IConsoleVariable* PSOStrategyCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.PSOPrecache.ProxyCreationStrategy")))
	{
		PSOStrategyCVar->Set(0, ECVF_SetByCode);
	}
	// Use CPU WaterQuadTree path so indirect-draw GPU traversal isn't skipped by SceneCapture2D
	if (IConsoleVariable* GPUQuadTreeCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Water.WaterMesh.GPUQuadTree")))
	{
		GPUQuadTreeCVar->Set(0, ECVF_SetByCode);
	}

	// -SprayDemo: a rocky reef in the inner surf under bigger swell and a fresh breeze, to show the spray.
	const bool bSprayDemo = FParse::Param(*Params, TEXT("SprayDemo"));
	const FString MapName = bSprayDemo ? TEXT("SwashSprayDemo") : TEXT("SwashBeachDemo");
	FString SetName;
	FParse::Value(*Params, TEXT("-SetName="), SetName);
	if (bBuildDemo && SetName.IsEmpty()) { SetName = FGuid::NewGuid().ToString(EGuidFormats::Digits); }
	for (const TCHAR C : SetName)
	{
		if (!FChar::IsAlnum(C) && C != TEXT('_'))
		{
			UE_LOG(LogTemp, Error, TEXT("SetName must contain only letters, digits or underscores"));
			return 1;
		}
	}
	const FString SetRoot = TEXT("/Game/SwashGenerated/") + SetName;
	const FString MapPackageName = (SetName.IsEmpty() ? FString(TEXT("/Game")) : SetRoot) / TEXT("Maps") / MapName;
	if (bBuildDemo)
	{
		using namespace SwashDemoHelpers;
		StagedAssets.Reset();
		AssetRoot = FParse::Param(*Params, TEXT("PluginContent")) ? TEXT("/SwashShore/Generated/") + SetName : SetRoot / TEXT("Runtime");
		for (const FString& Root : { SetRoot, AssetRoot })
		{
			const FString Directory = FPackageName::LongPackageNameToFilename(Root);
			if (!FPackageName::IsValidLongPackageName(Root) || FPaths::DirectoryExists(Directory) || FPaths::FileExists(Directory))
			{
				UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: refusing existing or invalid output %s. Choose a new -SetName."), *Root);
				return 1;
			}
		}
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: staging %s with %s"), *MapPackageName, *AssetRoot);
	}

	FString OutputDir = FPaths::ProjectSavedDir() / TEXT("SwashDemoCaptures");
	FParse::Value(*Params, TEXT("-OutputDir="), OutputDir);

	UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: BuildDemo=%d Capture=%d Map=%s OutputDir=%s"),
		bBuildDemo ? 1 : 0, bCapture ? 1 : 0, *MapName, *OutputDir);

	UWorld* World = nullptr;
	ON_SCOPE_EXIT
	{
		if (World)
		{
			World->CleanupWorld();
			World->RemoveFromRoot();
		}
		SwashDemoHelpers::StagedAssets.Reset();
	};
	ASwashShoreSimulationActor* ValidatedSim = nullptr;
	AWaterZone* ValidatedZone = nullptr;

	if (bBuildDemo)
	{
		// 1. Create MPC_SwashShore
		UMaterialParameterCollection* MPC = SwashDemoHelpers::CreateDemoAsset<UMaterialParameterCollection>(TEXT("MPC_SwashShore"));
		MPC->PreEditChange(nullptr);
		auto AddVecParam = [MPC](const FName& Name, const FLinearColor& Default)
		{
			FCollectionVectorParameter P;
			P.ParameterName = Name;
			P.DefaultValue = Default;
			P.Id = FGuid::NewGuid();
			MPC->VectorParameters.Add(P);
		};
		AddVecParam(TEXT("SimOriginAndExtent"), FLinearColor(-1000.0f, 0.0f, 8000.0f, 512.0f));
		AddVecParam(TEXT("SeaLevelAndTime"), FLinearColor(0.0f, 0.0f, 44.0f, 7.7f));
		AddVecParam(TEXT("DriftAndFoamParams"), FLinearColor(0.0f, 600.0f, 3600.0f, 1.15f));
		{
			// Foam look sun: unit vector towards the demo sun, and its colour times illuminance (lux).
			const FVector ToSun = -FRotator(-16.0f, -18.0f, 0.0f).Vector();
			AddVecParam(TEXT("SunDirection"), FLinearColor(float(ToSun.X), float(ToSun.Y), float(ToSun.Z), 0.0f));
			AddVecParam(TEXT("SunRadiance"), FLinearColor::MakeFromColorTemperature(5200.0f) * 10.0f);
		}
		AddVecParam(TEXT("SwashSpectrum"), FLinearColor(2.2f, 1, 0, 0));
		for (int32 Index = 0; Index < SwashSwellCount; ++Index)
		{
			AddVecParam(FName(*FString::Printf(TEXT("SwashWave%d"), Index)), FLinearColor::Transparent);
		}
		MPC->PostEditChange();

		// 2. Create persistent RenderTarget assets
		UTextureRenderTarget2D* SurfaceRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashSurface"), 512, RTF_RGBA32f, TA_Clamp);
		UTextureRenderTarget2D* FoamRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashFoam"), 512, RTF_RGBA16f, TA_Clamp);
		UTextureRenderTarget2D* DriftRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashDrift"), 512, RTF_RGBA32f, TA_Clamp);
		UTextureRenderTarget2D* SandStateRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashSandState"), 512, RTF_RGBA16f, TA_Clamp);
		UTextureRenderTarget2D* FFTDispRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashFFTDisp"), 256, RTF_RGBA16f, TA_Wrap);
		UTextureRenderTarget2D* FFTNormRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashFFTNormal"), 256, RTF_RGBA16f, TA_Wrap);
		UTextureRenderTarget2D* RollerRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashRoller"), 512, RTF_RGBA16f, TA_Clamp);

		// 3. Build Materials & Boulder Mesh
		UTexture2D* FoamPlaceholder = SwashDemoHelpers::CreateFoamPlaceholderTexture();
		UMaterial* OceanMat = SwashDemoHelpers::BuildOceanMaterial(MPC, SurfaceRT, FoamRT, DriftRT, FFTDispRT, FFTNormRT, RollerRT, FoamPlaceholder);
		UMaterial* LandscapeMat = SwashDemoHelpers::BuildLandscapeMaterial(MPC, SurfaceRT, FoamRT, SandStateRT);
		UMaterial* BoulderMat = SwashDemoHelpers::BuildBoulderMaterial(MPC, FoamRT);
		UStaticMesh* BoulderMesh = SwashDemoHelpers::BuildGraniteBoulderMesh(BoulderMat);
		// Spray (Phase 2 Step 4): drop optics and torn-water pattern, the sprite material.
		UTexture2D* DropPhase = SwashSprayAssets::BakeDropPhaseTexture();
		UTexture2D* SprayVeil = SwashSprayAssets::BakeVeilTexture();
		UMaterial* SprayMat = SwashSprayAssets::BuildSprayMaterial(MPC, DropPhase, SprayVeil);

		// Wait for material shaders to finish compiling before rendering
		if (GShaderCompilingManager)
		{
			GShaderCompilingManager->FinishAllCompilation();
		}
		for (UMaterial* Built : { OceanMat, LandscapeMat, BoulderMat, SprayMat })
		{
			FMaterialResource* Res = Built ? Built->GetMaterialResource(GMaxRHIShaderPlatform) : nullptr;
			if (!Res)
			{
				UE_LOG(LogTemp, Error, TEXT("Missing material resource for %s"), *GetNameSafe(Built));
				return 2;
			}
			// Editor shader maps may initially contain only on-demand permutations.
			if (!Res->IsGameThreadShaderMapComplete())
			{
				Res->CacheShaders(EMaterialShaderPrecompileMode::Synchronous);
				Res->FinishCompilation();
			}
			for (const FString& Err : Res->GetCompileErrors())
			{
				UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: %s: %s"), *Built->GetName(), *Err);
			}
			UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: MaterialCheck %s Errors=%d ShaderMapComplete=%d"),
				*Built->GetName(), Res->GetCompileErrors().Num(), Res->IsGameThreadShaderMapComplete() ? 1 : 0);
			const auto* ShaderMap = Res->GetGameThreadShaderMap();
			if (!ShaderMap || !ShaderMap->IsValidForRendering() || !ShaderMap->CompiledSuccessfully() || Res->GetCompileErrors().Num())
			{
				UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: no usable shader map for %s"), *Built->GetName());
				return 2;
			}
		}

		// The spray system, around the simulated square (component space of the simulation actor).
		UNiagaraSystem* SpraySystem = SwashSprayAssets::BuildSpraySystem(SprayMat, FBox(FVector(-15000.0, -15000.0, -1500.0), FVector(15000.0, 15000.0, 2500.0)));

		// 4. Create World & Save Map
		if (!SpraySystem || FPackageName::DoesPackageExist(MapPackageName)) { return 2; }
		UPackage* MapPackage = CreatePackage(*MapPackageName);
		World = UWorld::CreateWorld(EWorldType::Editor, false, FName(*MapName), MapPackage);
		if (!World) { return 2; }
		World->AddToRoot();

		// 4A. Create WaterZone & WaterBodyOcean FIRST (deferred so bAffectsLandscape=false before WaterBrush triggers)
		AWaterZone* WaterZone = World->SpawnActor<AWaterZone>(FVector(0.0f, 0.0f, 0.0f), FRotator::ZeroRotator);
		if (!WaterZone) { return 2; }
		WaterZone->SetZoneExtent(FVector2D(120000.0, 120000.0));
		WaterZone->SetRenderTargetResolution(FIntPoint(512, 512));
		if (UWaterMeshComponent* WaterMesh = WaterZone->GetWaterMeshComponent())
		{
			WaterMesh->SetTileSize(600.0f);
			WaterMesh->FarDistanceMaterial = OceanMat;
			WaterMesh->FarDistanceMeshExtent = 400000.0f;
		}

		FTransform OceanXform(FRotator::ZeroRotator, FVector(0.0f, 0.0f, 0.0f));
		AWaterBodyOcean* Ocean = World->SpawnActorDeferred<AWaterBodyOcean>(AWaterBodyOcean::StaticClass(), OceanXform);
		if (!Ocean) { return 2; }
		if (Ocean)
		{
			if (UWaterBodyOceanComponent* OceanComp = Cast<UWaterBodyOceanComponent>(Ocean->GetWaterBodyComponent()))
			{
				OceanComp->bAffectsLandscape = false;
				OceanComp->SetWaterMaterial(OceanMat);
			}
			Ocean->FinishSpawning(OceanXform);
		}
		if (Ocean)
		{
			if (UWaterBodyOceanComponent* OceanComp = Cast<UWaterBodyOceanComponent>(Ocean->GetWaterBodyComponent()))
			{
				OceanComp->bAffectsLandscape = false;
				OceanComp->SetWaterMaterial(OceanMat);
				OceanComp->SetOceanExtent(FVector2D(120000.0, 120000.0));

				// Place island spline far inland behind the backshore dunes (+95m..+115m) so the WaterMesh
				// covers the entire foreshore swash run-up zone continuously!
				if (UWaterSplineComponent* Spline = OceanComp->GetWaterSpline())
				{
					Spline->ClearSplinePoints(false);
					Spline->AddSplinePoint(FVector(9500.0f, -1500.0f, 0.0f), ESplineCoordinateSpace::Local, false);
					Spline->AddSplinePoint(FVector(11500.0f, -1500.0f, 0.0f), ESplineCoordinateSpace::Local, false);
					Spline->AddSplinePoint(FVector(11500.0f, 1500.0f, 0.0f), ESplineCoordinateSpace::Local, false);
					Spline->AddSplinePoint(FVector(9500.0f, 1500.0f, 0.0f), ESplineCoordinateSpace::Local, false);
					Spline->SetClosedLoop(true, true);
				}
			}

			USwashWaterWaves* SwashWaves = NewObject<USwashWaterWaves>(Ocean, TEXT("SwashOceanWaves"));
			Ocean->SetWaterWaves(SwashWaves);
		}

		// 4B. Create Coastal Landscape (253x253 vertices = 252m x 252m at 1m spacing, centered at X=0, Y=0)
		constexpr int32 SubsectionSizeQuads = 63;
		constexpr int32 NumSubsections = 1;
		constexpr int32 ComponentCount = 4;
		constexpr int32 SizeX = ComponentCount * SubsectionSizeQuads * NumSubsections + 1; // 253
		constexpr int32 SizeY = SizeX;

		TArray<uint16> HeightData;
		HeightData.SetNumUninitialized(SizeX * SizeY);
		const float HalfWorldCm = 0.5f * float(SizeX - 1) * 100.0f;

		for (int32 Y = 0; Y < SizeY; ++Y)
		{
			float WorldYCm = float(Y) * 100.0f - HalfWorldCm;
			for (int32 X = 0; X < SizeX; ++X)
			{
				float WorldXCm = float(X) * 100.0f - HalfWorldCm;
				float ZCm = SwashDemoHelpers::EvaluateBeachHeightCm(WorldXCm, WorldYCm);
				int32 H = FMath::Clamp(FMath::RoundToInt(32768.0f + (ZCm * 0.01f) * LANDSCAPE_INV_ZSCALE), 0, 65535);
				HeightData[Y * SizeX + X] = uint16(H);
			}
		}

		ALandscape* Landscape = World->SpawnActor<ALandscape>(FVector(-HalfWorldCm, -HalfWorldCm, 0.0f), FRotator::ZeroRotator);
		if (!Landscape) { return 2; }
		Landscape->LandscapeMaterial = LandscapeMat;
		Landscape->SetActorScale3D(FVector(100.0, 100.0, 100.0));

		TMap<FGuid, TArray<uint16>> HeightDataPerLayers;
		HeightDataPerLayers.Add(FGuid(), MoveTemp(HeightData));
		TMap<FGuid, TArray<FLandscapeImportLayerInfo>> MaterialLayerDataPerLayers;
		MaterialLayerDataPerLayers.Add(FGuid(), TArray<FLandscapeImportLayerInfo>());

		Landscape->Import(
			FGuid::NewGuid(),
			0, 0, SizeX - 1, SizeY - 1,
			NumSubsections, SubsectionSizeQuads,
			HeightDataPerLayers, nullptr, MaterialLayerDataPerLayers,
			ELandscapeImportAlphamapType::Additive,
			TArrayView<const FLandscapeLayer>());

		ULandscapeInfo::RecreateLandscapeInfo(World, true);
		if (GShaderCompilingManager)
		{
			GShaderCompilingManager->FinishAllCompilation();
		}

		// 4C. Coastal Granite Boulders (tagged SwashSolid so waves splash & climb their flanks)
		struct FBoulderPlacement { FVector2D XYCm; FVector Scale; float YawDeg; };
		const TArray<FBoulderPlacement> SprayReef = {
			// A broken reef across the inner surf, where the bores from the sandbar run in, and a few rocks on the shore.
			{ FVector2D(-850.0, -420.0), FVector(3.2, 2.6, 2.6), 20.0f },
			{ FVector2D(-780.0, 160.0), FVector(2.6, 2.2, 2.3), -40.0f },
			{ FVector2D(-900.0, 640.0), FVector(2.9, 2.5, 2.4), 75.0f },
			{ FVector2D(-620.0, -980.0), FVector(2.4, 2.0, 2.1), 110.0f },
			{ FVector2D(-560.0, 420.0), FVector(1.9, 1.7, 1.8), 5.0f },
			{ FVector2D(-480.0, -220.0), FVector(2.2, 1.9, 1.9), -70.0f },
			{ FVector2D(-650.0, 1150.0), FVector(2.7, 2.3, 2.2), 35.0f },
			{ FVector2D(-300.0, 880.0), FVector(1.6, 1.5, 1.4), 140.0f },
			{ FVector2D(-260.0, -620.0), FVector(1.7, 1.6, 1.5), -15.0f },
			{ FVector2D(150.0, -1300.0), FVector(2.4, 2.1, 1.9), 60.0f },
			// An outer row just inside the sandbar, where the freshly broken bores still carry their rollers.
			{ FVector2D(-1300.0, -150.0), FVector(3.0, 2.6, 2.7), 50.0f },
			{ FVector2D(-1250.0, 520.0), FVector(2.6, 2.3, 2.5), -25.0f },
			{ FVector2D(-1350.0, -820.0), FVector(2.8, 2.4, 2.6), 95.0f },
		};
		const TArray<FBoulderPlacement> BeachBoulders = {
			{ FVector2D(-350.0, -750.0), FVector(2.8, 2.3, 2.2), 18.0f },
			{ FVector2D(-180.0, -520.0), FVector(1.7, 1.5, 1.4), 65.0f },
			{ FVector2D(420.0,  680.0), FVector(3.1, 2.6, 2.4), -35.0f },
			{ FVector2D(180.0,  1220.0), FVector(1.6, 1.9, 1.3), 110.0f },
			{ FVector2D(-720.0, 220.0), FVector(2.5, 2.1, 2.0), 42.0f },
			{ FVector2D(680.0, -1100.0), FVector(2.2, 2.0, 1.8), -80.0f },
			{ FVector2D(-480.0, 1350.0), FVector(2.9, 2.4, 2.1), 15.0f },
		};
		const TArray<FBoulderPlacement>& Boulders = bSprayDemo ? SprayReef : BeachBoulders;
		for (int32 b = 0; b < Boulders.Num(); ++b)
		{
			const FBoulderPlacement& BP = Boulders[b];
			float GroundZ = SwashDemoHelpers::EvaluateBeachHeightCm(BP.XYCm.X, BP.XYCm.Y);
			AStaticMeshActor* RockActor = World->SpawnActor<AStaticMeshActor>(
				FVector(BP.XYCm.X, BP.XYCm.Y, GroundZ - 5.0f),
				FRotator(0.0f, BP.YawDeg, 0.0f));
			RockActor->SetActorScale3D(BP.Scale);
			RockActor->Tags.Add(TEXT("SwashSolid"));
			if (UStaticMeshComponent* SMC = RockActor->GetStaticMeshComponent())
			{
				SMC->SetMobility(EComponentMobility::Static);
				SMC->SetStaticMesh(BoulderMesh);
				SMC->SetMaterial(0, BoulderMat);
			}
		}

		// 4D. Natural Late-Afternoon Golden-Hour Coastal Lighting & Atmosphere
		ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(FVector(0.0f, 0.0f, 500.0f), FRotator(-16.0f, -18.0f, 0.0f));
		if (UDirectionalLightComponent* SunComp = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
		{
			SunComp->SetIntensity(10.0f);
			SunComp->SetLightColor(FLinearColor(1.0f, 0.93f, 0.82f));
			SunComp->bAtmosphereSunLight = true;
			SunComp->bUseTemperature = true;
			SunComp->Temperature = 5200.0f;
		}

		ASkyAtmosphere* SkyAtmos = World->SpawnActor<ASkyAtmosphere>();
		if (USkyAtmosphereComponent* SkyAtmosComp = SkyAtmos ? SkyAtmos->GetComponent() : nullptr)
		{
			SkyAtmosComp->SetMieScatteringScale(0.0035f);
			SkyAtmosComp->SetMieAnisotropy(0.78f);
		}

		ASkyLight* SkyLight = World->SpawnActor<ASkyLight>();
		if (USkyLightComponent* SkyComp = SkyLight->GetLightComponent())
		{
			SkyComp->bRealTimeCapture = true;
			SkyComp->bLowerHemisphereIsBlack = false;
			SkyComp->Intensity = 1.15f;
			SkyComp->RecaptureSky();
		}

		AExponentialHeightFog* Fog = World->SpawnActor<AExponentialHeightFog>();
		if (UExponentialHeightFogComponent* FogComp = Fog->GetComponent())
		{
			FogComp->SetFogDensity(0.00012f);
			FogComp->SetFogHeightFalloff(0.08f);
			FogComp->SetStartDistance(4000.0f);
			FogComp->SetFogInscatteringColor(FLinearColor(0.62f, 0.74f, 0.86f));
		}

		APostProcessVolume* PPV = World->SpawnActor<APostProcessVolume>();
		PPV->bUnbound = true;
		PPV->Settings.bOverride_AutoExposureMethod = true;
		PPV->Settings.AutoExposureMethod = EAutoExposureMethod::AEM_Histogram;
		PPV->Settings.bOverride_AutoExposureMinBrightness = true;
		PPV->Settings.AutoExposureMinBrightness = 0.7f;
		PPV->Settings.bOverride_AutoExposureMaxBrightness = true;
		PPV->Settings.AutoExposureMaxBrightness = 1.5f;
		PPV->Settings.bOverride_AutoExposureSpeedUp = true;
		PPV->Settings.AutoExposureSpeedUp = 100.0f;
		PPV->Settings.bOverride_AutoExposureSpeedDown = true;
		PPV->Settings.AutoExposureSpeedDown = 100.0f;
		PPV->Settings.bOverride_AutoExposureBias = true;
		PPV->Settings.AutoExposureBias = 0.0f;
		PPV->Settings.bOverride_BloomIntensity = true;
		PPV->Settings.BloomIntensity = 0.25f;

		// 4E. Spawn ASwashShoreSimulationActor centered on the shoreline (-10m..+70m? Center at X = -10m so -50m offshore sandbar to +30m beach dunes!)
		ASwashShoreSimulationActor* SwashActor = World->SpawnActor<ASwashShoreSimulationActor>(FVector(-1000.0f, 0.0f, 0.0f), FRotator::ZeroRotator);
		if (!SwashActor) { return 2; }
		SwashActor->SimExtentMeters = 80.0f;
		SwashActor->GridResolution = 512;
		SwashActor->SeaLevelZ = 0.0f;
		SwashActor->TargetLandscape = Landscape;
		SwashActor->TargetOcean = Ocean;
		SwashActor->TargetMPC = MPC;
		SwashActor->SurfaceRT = SurfaceRT;
		SwashActor->FoamRT = FoamRT;
		SwashActor->DriftRT = DriftRT;
		SwashActor->SandStateRT = SandStateRT;
		SwashActor->FFTDisplacementRT = FFTDispRT;
		SwashActor->FFTNormalRT = FFTNormRT;
		SwashActor->RollerRT = RollerRT;
		SwashActor->SwellSettings.SignificantHeightMeters = 0.48f;
		SwashActor->SwellSettings.PeriodSeconds = 7.7f;
		SwashActor->SwellSettings.DirectionDegrees = -9.0f;
		SwashActor->WindSettings.WindSpeed = 4.2f;
		SwashActor->WindSettings.ChoppyScale = 0.52f;
		SwashActor->RimMeters = 10.0f;
		SwashActor->FoamGain = 0.85f;
		SwashActor->SpraySystem = SpraySystem;
		if (bSprayDemo)
		{
			// Bigger, longer swell breaks harder on the sandbar and drives bores into the reef; the breeze carries mist.
			SwashActor->SwellSettings.SignificantHeightMeters = 0.85f;
			SwashActor->SwellSettings.PeriodSeconds = 9.0f;
			SwashActor->WindSettings.WindSpeed = 7.5f;
			SwashActor->SprayGain = 4.0f;
		}

		// Rebuild WaterZone & WaterBodyOcean
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: [1] OceanComp->UpdateAll"));
		if (UWaterBodyOceanComponent* OceanComp = Cast<UWaterBodyOceanComponent>(Ocean->GetWaterBodyComponent()))
		{
			OceanComp->UpdateAll(FOnWaterBodyChangedParams());
			OceanComp->UpdateWaterBodyRenderData();
			OceanComp->UpdateWaterZones();
		}
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: [2] WaterZone->Update"));
		WaterZone->MarkForRebuild(EWaterZoneRebuildFlags::All);
		WaterZone->Update();
		if (GShaderCompilingManager)
		{
			GShaderCompilingManager->FinishAllCompilation();
		}
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: [3] Flush before SavePackage"));
		FlushRenderingCommands();

		if (!SwashDemoHelpers::ValidateDemo(World, ValidatedSim, ValidatedZone)) { return 2; }
		for (UObject* Asset : SwashDemoHelpers::StagedAssets)
		{
			if (!SwashDemoHelpers::SaveAssetPackage(Asset)) { return 2; }
		}

		// Publish the map last.
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: [4] SavePackage"));
		World->SetFlags(RF_Public | RF_Standalone);
		FString MapFile = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(MapFile), true);
		if (FPaths::FileExists(MapFile)) { return 2; }
		FSavePackageArgs MapSaveArgs;
		MapSaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		MapSaveArgs.SaveFlags = SAVE_None;
		const bool bMapSaved = UPackage::SavePackage(MapPackage, World, *MapFile, MapSaveArgs);
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: Saved=%d demo map to %s"), bMapSaved ? 1 : 0, *MapFile);
		if (!bMapSaved) { return 2; }
	}
	else
	{
		FString MapFile = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
		UPackage* LoadedPkg = LoadPackage(nullptr, *MapPackageName, LOAD_None);
		World = LoadedPkg ? UWorld::FindWorldInPackage(LoadedPkg) : nullptr;
		// A loaded map is not initialized: without InitWorld its persistent level is not registered and
		// TActorIterator finds no actors, so -SkipBuild captures silently did nothing.
		if (World)
		{
			World->AddToRoot();
			World->WorldType = EWorldType::Editor;
			if (!World->bIsWorldInitialized)
			{
				World->InitWorld(UWorld::InitializationValues()
					.AllowAudioPlayback(false)
					.RequiresHitProxies(false)
					.CreateNavigation(false)
					.CreateAISystem(false)
					.ShouldSimulatePhysics(false)
					.SetTransactional(false));
			}
		}
	}

	if (!World || (!bBuildDemo && !SwashDemoHelpers::ValidateDemo(World, ValidatedSim, ValidatedZone)))
	{
		UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: failed validation of %s"), *MapPackageName);
		return 3;
	}

	if (bRunChecks)
	{
		World->UpdateWorldComponents(true, false);
		if (!SwashDemoHelpers::RunChecks(*ValidatedSim))
		{
			UE_LOG(LogTemp, Error, TEXT("Swash simulation checks failed"));
			return 6;
		}
		UE_LOG(LogTemp, Display, TEXT("Swash simulation checks passed"));
	}

	if (bCapture)
	{
		World->UpdateWorldComponents(true, false);
		ASwashShoreSimulationActor* SwashActor = ValidatedSim;
		AWaterZone* WaterZone = ValidatedZone;
		bool bCaptured = true;
		{
			SwashActor->EnsureRenderTargets();
			SwashActor->CaptureTerrainAndSolids();
			if (!SwashActor->SolidCells)
			{
				UE_LOG(LogTemp, Warning, TEXT("No solid coverage. This capture cannot validate rock interaction."));
				if (FParse::Param(*Params, TEXT("RequireSolids"))) { return 4; }
			}
			SwashActor->ResetSimulation();

			if (GShaderCompilingManager)
			{
				GShaderCompilingManager->FinishAllCompilation();
			}

			// Warm up GPU simulation for 14.5 seconds (870 frames at 60Hz) so multiple wave trains break & wet the beach
			UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: Stepping live GPU simulation (14.5s = 870 frames)..."));
			// Diagnostics: -FoamTimeline steps 60 s and logs offshore foam every second.
			const bool bFoamTimeline = FParse::Param(*Params, TEXT("FoamTimeline"));
			const int32 WarmFrames = bFoamTimeline ? 3600 : 870;
			for (int32 Frame = 0; Frame < WarmFrames; ++Frame)
			{
				SwashActor->StepSimulation(1.0f / 60.0f);
				if (bFoamTimeline && (Frame % 60) == 59 && SwashActor->FoamRT)
				{
					FlushRenderingCommands();
					TArray<FLinearColor> F, R;
					if (!SwashDemoHelpers::ReadField(SwashActor->FoamRT, SwashActor->GridResolution, F)
						|| !SwashDemoHelpers::ReadField(SwashActor->RollerRT, SwashActor->GridResolution, R)) { return 4; }
					const int32 N = FMath::RoundToInt(FMath::Sqrt(float(F.Num())));
					FString Line;
					for (int32 Band = 0; Band < 10; ++Band) // X -50 .. 0 m in 5 m bands
					{
						double Sum = 0; int32 Above = 0, Thick = 0, Rolling = 0, Count = 0;
						for (int32 y = 0; y < N; ++y)
						{
							for (int32 x = Band * N / 16; x < (Band + 1) * N / 16; ++x)
							{
								const float D = F[y * N + x].R; Sum += D; Above += D >= 0.004f; Thick += D >= 0.1f; ++Count;
								Rolling += R[y * N + x].B >= 0.05f;
							}
						}
						Line += FString::Printf(TEXT(" %3d/%3d/%3.1f"), FMath::RoundToInt(100.0 * Above / Count), FMath::RoundToInt(100.0 * Thick / Count), 100.0 * Rolling / Count);
					}
					UE_LOG(LogTemp, Display, TEXT("FoamTimeline t=%2ds  %%>=0.004/%%>=0.1/%%roller>=0.05 per 5m band from X=-50:%s"), (Frame + 1) / 60, *Line);
				}
				if ((Frame % 30) == 0)
				{
					FlushRenderingCommands();
				}
			}
			SwashDemoHelpers::BeginCommandletFrame(World);
			SwashDemoHelpers::EndCommandletFrame(World);
			{
				FlushRenderingCommands();
				const FSwashSprayStats Spray = SwashActor->GetSprayStats();
				UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: SprayCheck System=%s Particles=%d Launches last=%d peak=%d mean=%.1f per frame (%d frames read back)"),
					SwashActor->SpraySystem ? *SwashActor->SpraySystem->GetName() : TEXT("none"), Spray.Particles, Spray.LastLaunches, Spray.PeakLaunches, Spray.MeanLaunches, Spray.Samples);
			}

			// Read back simulation RT summary to verify compute shaders wrote real water & foam
			{
				TArray<FLinearColor> SurfVals, FoamVals, SandVals, RollerVals, Scratch;
				const int32 Size = SwashActor->GridResolution;
				if (!SwashDemoHelpers::ReadField(SwashActor->SurfaceRT, Size, SurfVals)
					|| !SwashDemoHelpers::ReadField(SwashActor->FoamRT, Size, FoamVals)
					|| !SwashDemoHelpers::ReadField(SwashActor->SandStateRT, Size, SandVals)
					|| !SwashDemoHelpers::ReadField(SwashActor->RollerRT, Size, RollerVals)
					|| !SwashDemoHelpers::ReadField(SwashActor->DriftRT, Size, Scratch)
					|| !SwashDemoHelpers::ReadField(SwashActor->FFTDisplacementRT, 256, Scratch)
					|| !SwashDemoHelpers::ReadField(SwashActor->FFTNormalRT, 256, Scratch)) { return 4; }
				float MaxDepth = 0.0f, MaxFoam = 0.0f, MaxWet = 0.0f, MaxRoller = 0.0f, MaxCarrier = 0.0f;
				for (const FLinearColor& C : SurfVals) { MaxDepth = FMath::Max(MaxDepth, C.G); }
				for (const FLinearColor& C : FoamVals) { MaxFoam = FMath::Max(MaxFoam, C.R); }
				for (const FLinearColor& C : SandVals) { MaxWet = FMath::Max(MaxWet, C.R); }
				for (const FLinearColor& C : RollerVals)
				{
					MaxRoller = FMath::Max(MaxRoller, C.B);
					if (C.B >= 0.05f) { MaxCarrier = FMath::Max(MaxCarrier, FMath::Sqrt(C.R * C.R + C.G * C.G)); }
				}
				UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: SimCheck MaxDepth=%.3fm MaxFoam=%.3f MaxWet=%.3f MaxRoller=%.3f MaxRollerSpeed=%.2fm/s (SurfSamples=%d)"),
					MaxDepth, MaxFoam, MaxWet, MaxRoller, MaxCarrier, SurfVals.Num());
				if (MaxDepth <= 0 || MaxFoam <= 0 || MaxWet <= 0) { return 4; }
				const bool bRollerBand = RollerVals.Num() == FoamVals.Num();

				// Foam profile across the shore: 16 bands along sim u (world +X, i.e. offshore -> beach).
				const int32 N = FMath::RoundToInt(FMath::Sqrt(float(FoamVals.Num())));
				if (N > 0 && FoamVals.Num() == N * N && SurfVals.Num() == N * N)
				{
					const float X0 = SwashActor->GetActorLocation().X * 0.01f - 0.5f * SwashActor->SimExtentMeters;
					for (int32 Band = 0; Band < 16; ++Band)
					{
						double SumR = 0, SumG = 0, SumDepth = 0; int32 Above = 0, Wet = 0, Rolling = 0, Count = 0;
						for (int32 y = 0; y < N; ++y)
						{
							for (int32 x = Band * N / 16; x < (Band + 1) * N / 16; ++x)
							{
								const FLinearColor& F = FoamVals[y * N + x];
								SumR += F.R; SumG += F.G; Above += F.R >= 0.004f ? 1 : 0; ++Count;
								if (SurfVals[y * N + x].G > 0.004f) { SumDepth += SurfVals[y * N + x].G; ++Wet; }
								Rolling += bRollerBand && RollerVals[y * N + x].B >= 0.05f;
							}
						}
						UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: FoamBand X=%6.1fm density=%.4f above0.004=%5.1f%% bubbles=%.4f depth=%.2fm wet=%5.1f%% roller=%4.1f%%"),
							X0 + (Band + 0.5f) * SwashActor->SimExtentMeters / 16.0f, SumR / Count, 100.0 * Above / Count, SumG / Count,
							Wet ? SumDepth / Wet : 0.0, 100.0 * Wet / Count, 100.0 * Rolling / Count);
					}
				}
			}

			if (WaterZone)
			{
				SwashDemoHelpers::BeginCommandletFrame(World);
				WaterZone->MarkForRebuild(EWaterZoneRebuildFlags::All);
				WaterZone->Update();
				SwashDemoHelpers::EndCommandletFrame(World);
			}

			USkyLightComponent::UpdateSkyCaptureContents(World);
			World->SendAllEndOfFrameUpdates();

			// Shot 1: Shoreline Overview Panorama
			bCaptured &= SwashDemoHelpers::CaptureViewToPNG(
				World,
				FVector(1950.0, -2500.0, 720.0),
				FRotator(-14.0f, 134.0f, 0.0f),
				68.0f,
				OutputDir / TEXT("01_shoreline_overview.png"));

			// Advance 1.6s for fresh breaking wave crest near boulders
			for (int32 f = 0; f < 96; ++f) { SwashActor->StepSimulation(1.0f / 60.0f); }
			FlushRenderingCommands();

			// Shot 2: Breaking Bore & Swash Between Granite Boulders
			bCaptured &= SwashDemoHelpers::CaptureViewToPNG(
				World,
				FVector(750.0, -320.0, 280.0),
				FRotator(-13.0f, 152.0f, 0.0f),
				60.0f,
				OutputDir / TEXT("02_breaking_wave_swash.png"));

			// Advance 2.2s so the swash sheet recedes, exposing glossy wet sand & foam lace swash marks
			for (int32 f = 0; f < 132; ++f) { SwashActor->StepSimulation(1.0f / 60.0f); }
			FlushRenderingCommands();

			// Shot 3: Glistening Wet Sand & Stranded Swash Marks
			bCaptured &= SwashDemoHelpers::CaptureViewToPNG(
				World,
				FVector(1150.0, -50.0, 220.0),
				FRotator(-15.0f, 176.0f, 0.0f),
				55.0f,
				OutputDir / TEXT("03_wet_sand_recede.png"));

			// Shot 4: Interactive Sand Digging + Incoming Wave Splash Impulse
			SwashActor->ModifySandHeight(FVector(550.0, 50.0, 0.0), 260.0f, -55.0f);
			SwashActor->ModifySandHeight(FVector(250.0, 50.0, 0.0), 220.0f, -45.0f);
			SwashActor->ModifySandHeight(FVector(780.0, -180.0, 0.0), 180.0f, 40.0f);
			for (int32 f = 0; f < 180; ++f)
			{
				if (f == 90)
				{
					SwashActor->AddWaterImpulse(FVector(250.0, 50.0, 0.0), 160.0f, 22.0f, FVector2D(150.0, 0.0), 180.0f, 1.2f);
				}
				SwashActor->StepSimulation(1.0f / 60.0f);
			}
			FlushRenderingCommands();

			bCaptured &= SwashDemoHelpers::CaptureViewToPNG(
				World,
				FVector(1250.0, -480.0, 340.0),
				FRotator(-22.0f, 148.0f, 0.0f),
				56.0f,
				OutputDir / TEXT("04_interactive_sand_channel.png"));

			// Shot 5: Offshore FFT Wind Waves + Cnoidal Swell Horizon Seam
			bCaptured &= SwashDemoHelpers::CaptureViewToPNG(
				World,
				FVector(600.0, 0.0, 520.0),
				FRotator(-11.0f, 180.0f, 0.0f),
				68.0f,
				OutputDir / TEXT("05_offshore_fft_seam.png"));

			if (!bCaptured)
			{
				UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: incomplete screenshot capture"));
				return 5;
			}
			UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: Captured 5 screenshots to %s"), *OutputDir);
		}
	}

	return 0;
}

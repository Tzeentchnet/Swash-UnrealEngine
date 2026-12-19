#include "SwashDemoBuilderCommandlet.h"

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
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionSingleLayerWaterMaterialOutput.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialParameterCollection.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "PhysicsEngine/BodySetup.h"
#include "RenderingThread.h"
#include "ShaderCompiler.h"
#include "StaticMeshAttributes.h"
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
	template <typename T>
	static T* CreateOrReplaceAsset(const FString& PackagePath, const FString& AssetName)
	{
		FString FullPackageName = PackagePath / AssetName;
		FString PackageFileName = FPackageName::LongPackageNameToFilename(FullPackageName, FPackageName::GetAssetPackageExtension());
		if (FPaths::FileExists(PackageFileName))
		{
			IFileManager::Get().Delete(*PackageFileName, false, true);
		}
		UPackage* Package = CreatePackage(*FullPackageName);

		if (UObject* Existing = StaticFindObject(nullptr, Package, *AssetName))
		{
			Existing->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
		}

		T* Asset = NewObject<T>(Package, *AssetName, RF_Public | RF_Standalone | RF_MarkAsRootSet);
		FAssetRegistryModule::AssetCreated(Asset);
		Package->MarkPackageDirty();
		return Asset;
	}

	static bool SaveAssetPackage(UObject* Asset)
	{
		if (!Asset)
		{
			return false;
		}
		UPackage* Package = Asset->GetOutermost();
		Package->MarkPackageDirty();
		FString PackageFileName = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(PackageFileName), true);
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_None;
		const bool bSaved = UPackage::SavePackage(Package, Asset, *PackageFileName, SaveArgs);
		if (!bSaved)
		{
			UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: FAILED to save asset %s"), *PackageFileName);
		}
		return bSaved;
	}

	static UTextureRenderTarget2D* CreateSavedRenderTarget(
		const FString& AssetName,
		int32 Size,
		ETextureRenderTargetFormat Format,
		TextureAddress AddressMode)
	{
		UTextureRenderTarget2D* RT = CreateOrReplaceAsset<UTextureRenderTarget2D>(TEXT("/Game/Swash"), AssetName);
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
		SaveAssetPackage(RT);
		return RT;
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
				// UMaterialExpressionTextureSample outputs: 0=RGB (float3), 5=RGBA (float4)
				const int32 OutPin = Pair.Value->IsA<UMaterialExpressionTextureSample>() ? 5 : 0;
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
		UTextureRenderTarget2D* FFTDispRT,
		UTextureRenderTarget2D* FFTNormRT)
	{
		UMaterial* Mat = CreateOrReplaceAsset<UMaterial>(TEXT("/Game/Swash"), TEXT("M_SwashOcean"));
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

		auto* SurfSample = AddRTParamSample(Mat, TEXT("SwashSurfaceTex"), SurfaceRT, SimUV, Zero, -600, -320);
		auto* FoamSample = AddRTParamSample(Mat, TEXT("SwashFoamTex"), FoamRT, SimUV, Zero, -600, -80);
		auto* FFTDispSample = AddRTParamSample(Mat, TEXT("SwashFFTDispTex"), FFTDispRT, FFTUV, Zero, -600, 160);
		FFTDispSample->SamplerSource = SSM_Wrap_WorldGroupSettings;
		auto* FFTNormSample = AddRTParamSample(Mat, TEXT("SwashFFTNormalTex"), FFTNormRT, FFTUV, Zero, -600, 380);
		FFTNormSample->SamplerSource = SSM_Wrap_WorldGroupSettings;

		// WPO Custom Node: blends inside-domain shallow-water surface + FFT ripples with outside-domain cnoidal swell + FFT
		FString WPOCode = TEXT(R"(
			float2 originCm = OriginExtent.xy;
			float extentCm = max(OriginExtent.z, 100.0f);
			float2 relCm = WorldPos.xy - originCm;
			float edgeDistCm = 0.5f * extentCm - max(abs(relCm.x), abs(relCm.y));
			float rimCm = max(DriftFoam.y, 200.0f);
			float domainMask = smoothstep(0.0f, rimCm * 0.75f, edgeDistCm);

			float seaZ = SeaTime.x;
			float simTime = SeaTime.y;
			float swellAmp = SeaTime.z * 0.42f;
			float period = max(SeaTime.w, 3.0f);

			// Offshore primary cnoidal-like swell wave matching SwashWaterWaves orientation (-9 deg)
			float2 worldM = WorldPos.xy * 0.01f;
			float kOff = 0.168f;
			float omega = 6.2831853f / period;
			float2 dir0 = float2(0.9877f, -0.1564f);
			float phase = dot(dir0 * kOff, worldM) - omega * simTime;
			float offshoreSwellCm = swellAmp * (cos(phase) + 0.16f * cos(2.0f * phase) + 0.03f * cos(3.0f * phase));

			// Secondary crossing wave
			float2 dir1 = float2(0.74f, 0.67f);
			float phase1 = dot(dir1 * (kOff * 1.15f), worldM) - (omega * 1.15f) * simTime + 1.1f;
			offshoreSwellCm += swellAmp * 0.30f * cos(phase1);

			float3 fftDispCm = FFTDisp.xyz * 100.0f;
			float insideDepthM = Surf.g;
			float insideFFTWeight = smoothstep(0.12f, 1.4f, insideDepthM) * (1.0f - 0.65f * saturate(Foam.r));

			// Surf.r is already pushed 15cm below dry bed when depth <= 0.0004m
			float insideZ = Surf.r + fftDispCm.z * insideFFTWeight;
			float outsideZ = seaZ + offshoreSwellCm + fftDispCm.z;
			float targetZ = lerp(outsideZ, insideZ, domainMask);

			float chopWeight = lerp(1.0f, insideFFTWeight, domainMask);
			return float3(fftDispCm.x * chopWeight, fftDispCm.y * chopWeight, targetZ - WorldPos.z);
		)");

		auto* WPONode = AddCustomNode(
			Mat,
			TEXT("SwashOceanWPO"),
			CMOT_Float3,
			WPOCode,
			{
				{ TEXT("WorldPos"), WorldPos },
				{ TEXT("OriginExtent"), MPCOrigin },
				{ TEXT("SeaTime"), MPCSea },
				{ TEXT("DriftFoam"), MPCFoam },
				{ TEXT("Surf"), SurfSample },
				{ TEXT("Foam"), FoamSample },
				{ TEXT("FFTDisp"), FFTDispSample }
			},
			{},
			-220, -280);

		// Pixel Shading Custom Node (BaseColor, Roughness, Normal, Scattering, Absorption)
		FString ShadeCode = TEXT(R"(
			float2 originCm = OriginExtent.xy;
			float extentCm = max(OriginExtent.z, 100.0f);
			float2 relCm = WorldPos.xy - originCm;
			float2 worldM = WorldPos.xy * 0.01f;
			float edgeDistCm = 0.5f * extentCm - max(abs(relCm.x), abs(relCm.y));
			float noiseEdgeCm = 450.0f * sin(worldM.x * 0.24f + cos(worldM.y * 0.19f)) * cos(worldM.y * 0.21f);
			float domainMask = smoothstep(0.0f, 1300.0f, edgeDistCm + noiseEdgeCm);

			float depthM = lerp(3.5f, Surf.g, domainMask);
			float foamRaw = lerp(FFTNorm.w * 0.32f, Foam.r, domainMask);
			float bubbles = lerp(0.0f, Foam.g, domainMask);
			float suspSand = lerp(0.0f, Foam.b, domainMask);

			// True 2-scale 2D Voronoi cellular seafoam lace (no orthogonal sin*cos waffle grid)
			float2 warp = float2(
				sin(worldM.x * 0.85f + cos(worldM.y * 0.72f)),
				cos(worldM.y * 0.81f - sin(worldM.x * 0.68f))
			) * 0.45f;

			float2 vUv1 = worldM * 5.8f + warp;
			float2 vCell1 = floor(vUv1);
			float2 vFrac1 = frac(vUv1);
			float d1a = 8.0f, d2a = 8.0f;
			[unroll] for (int vy1 = -1; vy1 <= 1; ++vy1)
			{
				[unroll] for (int vx1 = -1; vx1 <= 1; ++vx1)
				{
					float2 g = float2((float)vx1, (float)vy1);
					float2 cc = vCell1 + g;
					float2 h2 = frac(sin(float2(dot(cc, float2(127.1f, 311.7f)), dot(cc, float2(269.5f, 183.3f)))) * 43758.5453f);
					float2 r = g + (0.15f + 0.70f * h2) - vFrac1;
					float d = dot(r, r);
					if (d < d1a) { d2a = d1a; d1a = d; }
					else if (d < d2a) { d2a = d; }
				}
			}
			float vorEdge1 = 1.0f - smoothstep(0.03f, 0.40f, sqrt(d2a) - sqrt(d1a));

			float2 vUv2 = float2(worldM.x * 0.707f - worldM.y * 0.707f, worldM.x * 0.707f + worldM.y * 0.707f) * 14.5f - warp * 1.4f;
			float2 vCell2 = floor(vUv2);
			float2 vFrac2 = frac(vUv2);
			float d1b = 8.0f, d2b = 8.0f;
			[unroll] for (int vy2 = -1; vy2 <= 1; ++vy2)
			{
				[unroll] for (int vx2 = -1; vx2 <= 1; ++vx2)
				{
					float2 g = float2((float)vx2, (float)vy2);
					float2 cc = vCell2 + g;
					float2 h2 = frac(sin(float2(dot(cc, float2(113.5f, 271.9f)), dot(cc, float2(307.1f, 149.7f)))) * 43758.5453f);
					float2 r = g + (0.15f + 0.70f * h2) - vFrac2;
					float d = dot(r, r);
					if (d < d1b) { d2b = d1b; d1b = d; }
					else if (d < d2b) { d2b = d; }
				}
			}
			float vorEdge2 = 1.0f - smoothstep(0.04f, 0.44f, sqrt(d2b) - sqrt(d1b));
			float wisp = 0.58f + 0.42f * sin(worldM.x * 1.1f + cos(worldM.y * 0.9f)) * cos(worldM.y * 1.2f - sin(worldM.x * 0.8f));
			float lacePattern = saturate(0.60f * vorEdge1 + 0.40f * vorEdge2);

			// Thick frothy whitewater on active breaking crests -> wispy Voronoi lace in trailing swash
			float thickFoam = smoothstep(0.92f, 1.72f, foamRaw * (0.76f + 0.36f * wisp));
			float laceFoam = smoothstep(0.06f, 0.75f, foamRaw) * smoothstep(0.26f, 0.84f, lacePattern * wisp + foamRaw * 0.22f);
			float whitecap = saturate((FFTNorm.w - 0.16f) * 1.35f * smoothstep(0.45f, 2.0f, depthM));
			float foamCov = saturate(max(thickFoam, laceFoam) + whitecap * 0.60f);
			foamCov *= lerp(1.0f, smoothstep(0.001f, 0.008f, depthM), domainMask);

			// World-space surface normal: shallow-water slope + distance-attenuated FFT wind ripples + foam micro-bump
			float distAtten = 1.0f / (1.0f + length(WorldPos.xy) * 0.000018f);
			float3 swNormal = normalize(float3(Surf.b, Surf.a, 1.0f));
			float3 fftNormal = normalize(FFTNorm.xyz);
			float fftWeight = lerp(1.0f, smoothstep(0.05f, 0.85f, depthM), domainMask) * distAtten;
			float3 waterNormal = normalize(lerp(swNormal, normalize(swNormal + float3(fftNormal.xy, 0.0f) * 1.25f), fftWeight));
			float3 foamPerturb = normalize(float3((vorEdge2 - 0.5f) * 0.28f, (vorEdge1 - 0.5f) * 0.28f, 1.0f));
			OutNormal = normalize(lerp(waterNormal, foamPerturb, foamCov * 0.45f));

			// Clean SLW uses BaseColor = 0 (pure refractive/reflective water); only foam adds diffuse whitewater
			float3 foamColor = lerp(float3(0.84f, 0.89f, 0.92f), float3(0.98f, 0.99f, 1.00f), thickFoam);
			float3 baseCol = lerp(float3(0.0f, 0.0f, 0.0f), foamColor, foamCov);

			OutRoughness = lerp(0.025f, 0.55f, foamCov);

			// SingleLayerWater absorption & scattering (1/cm): crystal-clear shallow swash -> emerald shallows -> deep coastal blue
			float bubbleScatter = saturate(bubbles) * 0.018f + foamCov * 0.008f;
			float sandScatter = saturate(suspSand) * 0.010f;
			OutScattering = float3(0.0006f, 0.0030f, 0.0038f)
			              + bubbleScatter * float3(0.85f, 0.95f, 1.0f)
			              + sandScatter * float3(0.85f, 0.68f, 0.40f);

			OutAbsorption = float3(0.0135f, 0.0036f, 0.0024f) + saturate(suspSand) * float3(0.006f, 0.008f, 0.011f);

			// Subtle animated shallow-water caustics behind water
			float caust = pow(saturate(vorEdge1 * 0.85f), 2.0f) * smoothstep(2.4f, 0.12f, depthM) * (1.0f - foamCov);
			OutCaustics = float3(1.0f, 1.0f, 1.0f) + caust * float3(0.45f, 0.58f, 0.65f);

			return baseCol;
		)");

		auto* ShadeNode = AddCustomNode(
			Mat,
			TEXT("SwashOceanShade"),
			CMOT_Float3,
			ShadeCode,
			{
				{ TEXT("WorldPos"), WorldPos },
				{ TEXT("OriginExtent"), MPCOrigin },
				{ TEXT("DriftFoam"), MPCFoam },
				{ TEXT("Surf"), SurfSample },
				{ TEXT("Foam"), FoamSample },
				{ TEXT("FFTNorm"), FFTNormSample }
			},
			{
				{ TEXT("OutRoughness"), CMOT_Float1 },
				{ TEXT("OutNormal"), CMOT_Float3 },
				{ TEXT("OutScattering"), CMOT_Float3 },
				{ TEXT("OutAbsorption"), CMOT_Float3 },
				{ TEXT("OutCaustics"), CMOT_Float3 }
			},
			-180, 120);

		auto* MetallicZero = NewObject<UMaterialExpressionConstant>(Mat);
		MetallicZero->R = 0.0f;
		MetallicZero->MaterialExpressionEditorX = 120;
		MetallicZero->MaterialExpressionEditorY = 60;
		Mat->GetExpressionCollection().AddExpression(MetallicZero);

		auto* SpecConst = NewObject<UMaterialExpressionConstant>(Mat);
		SpecConst->R = 0.55f;
		SpecConst->MaterialExpressionEditorX = 120;
		SpecConst->MaterialExpressionEditorY = 120;
		Mat->GetExpressionCollection().AddExpression(SpecConst);

		auto* PhaseGConst = NewObject<UMaterialExpressionConstant>(Mat);
		PhaseGConst->R = 0.72f;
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
		EdData->WorldPositionOffset.Connect(0, WPONode);

		Mat->SetMaterialUsage(MATUSAGE_Water);
		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
		SaveAssetPackage(Mat);
		return Mat;
	}

	static UMaterial* BuildLandscapeMaterial(
		UMaterialParameterCollection* MPC,
		UTextureRenderTarget2D* SurfaceRT,
		UTextureRenderTarget2D* FoamRT,
		UTextureRenderTarget2D* SandStateRT)
	{
		UMaterial* Mat = CreateOrReplaceAsset<UMaterial>(TEXT("/Game/Swash"), TEXT("M_SwashBeachLandscape"));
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

		auto* SurfSample = AddRTParamSample(Mat, TEXT("SwashSurfaceTex"), SurfaceRT, SimUV, Zero, -600, -240);
		auto* FoamSample = AddRTParamSample(Mat, TEXT("SwashFoamTex"), FoamRT, SimUV, Zero, -600, 0);
		auto* SandSample = AddRTParamSample(Mat, TEXT("SwashSandStateTex"), SandStateRT, SimUV, Zero, -600, 240);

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

		FString SandShadeCode = TEXT(R"(
			float2 originCm = OriginExtent.xy;
			float extentCm = max(OriginExtent.z, 100.0f);
			float2 relCm = WorldPos.xy - originCm;
			float edgeDistCm = 0.5f * extentCm - max(abs(relCm.x), abs(relCm.y));
			float domainMask = smoothstep(0.0f, 300.0f, edgeDistCm);

			float2 worldM = WorldPos.xy * 0.01f;
			float seaZ = SeaTime.x;
			float simTime = SeaTime.y;

			// Outside domain: static equilibrium wetness near sea level
			float fallbackWet = smoothstep(35.0f, -5.0f, WorldPos.z - seaZ);
			float wet = lerp(fallbackWet, Sand.r, domainMask);
			float swashMark = lerp(0.0f, Sand.g, domainMask);
			float waterDepthM = lerp(0.0f, Surf.g, domainMask);

			// Smooth multi-scale sand grain & beach wind-ripple detail (no discrete floor() grid blocks)
			float2 sg1 = worldM * 24.0f;
			float2 sg2 = float2(worldM.x * 0.7f - worldM.y * 0.7f, worldM.x * 0.7f + worldM.y * 0.7f) * 52.0f;
			float grainA = 0.5f + 0.5f * sin(sg1.x + sin(sg1.y * 1.3f)) * cos(sg1.y - sin(sg1.x * 0.9f));
			float grainB = 0.5f + 0.5f * sin(sg2.x * 1.7f) * cos(sg2.y * 1.9f);

			float3 drySand = float3(0.41f, 0.33f, 0.21f) * (0.91f + 0.12f * grainA + 0.06f * grainB);
			// Backshore dune grass/pebble tint far above high-water mark (+2.8m+)
			float duneTint = smoothstep(220.0f, 360.0f, WorldPos.z - seaZ);
			drySand = lerp(drySand, float3(0.34f, 0.30f, 0.20f), duneTint * 0.55f);

			// Wet sand physics: water film fills pore space -> internal reflection darkens albedo & drops roughness
			float3 wetSand = drySand * float3(0.32f, 0.29f, 0.26f);
			float3 sandCol = lerp(drySand, wetSand, saturate(wet));

			// True 2D Voronoi stranded foam lace (swash marks along the receding waterline)
			float2 swWarp = float2(
				sin(worldM.x * 1.4f + cos(worldM.y * 1.1f)),
				cos(worldM.y * 1.3f - sin(worldM.x * 1.2f))
			) * 0.40f;
			float2 sUv = worldM * 8.5f + swWarp;
			float2 sCell = floor(sUv);
			float2 sFrac = frac(sUv);
			float sd1 = 8.0f, sd2 = 8.0f;
			[unroll] for (int sy = -1; sy <= 1; ++sy)
			{
				[unroll] for (int sx = -1; sx <= 1; ++sx)
				{
					float2 g = float2((float)sx, (float)sy);
					float2 cc = sCell + g;
					float2 h2 = frac(sin(float2(dot(cc, float2(127.1f, 311.7f)), dot(cc, float2(269.5f, 183.3f)))) * 43758.5453f);
					float2 r = g + (0.15f + 0.70f * h2) - sFrac;
					float d = dot(r, r);
					if (d < sd1) { sd2 = sd1; sd1 = d; }
					else if (d < sd2) { sd2 = d; }
				}
			}
			float swVor = 1.0f - smoothstep(0.04f, 0.42f, sqrt(sd2) - sqrt(sd1));
			float markAlpha = saturate(swashMark * smoothstep(0.22f, 0.78f, swVor + swashMark * 0.25f)) * 0.85f;
			sandCol = lerp(sandCol, float3(0.84f, 0.83f, 0.80f), markAlpha);

			// Underwater sand caustics when submerged in shallow water
			float caust = pow(saturate(sin(worldM.x * 5.5f + simTime * 1.4f) * cos(worldM.y * 5.5f - simTime * 1.1f) * 0.5f + 0.5f), 4.0f);
			sandCol *= 1.0f + caust * 0.35f * smoothstep(0.02f, 0.18f, waterDepthM) * smoothstep(2.0f, 0.3f, waterDepthM);

			// Wet sand becomes glossy (roughness ~ 0.12) for glistening sky/sun specular reflections
			float rough = lerp(0.86f, 0.12f, smoothstep(0.15f, 0.80f, wet));
			rough = lerp(rough, 0.64f, markAlpha);
			OutRoughness = rough;

			// Micro-normal (ripples fade when saturated by swash)
			float ripAmp = lerp(0.075f, 0.015f, wet);
			float nx = cos(worldM.x * 16.0f + sin(worldM.y * 2.5f) * 2.2f) * ripAmp + (grainA - 0.5f) * 0.04f * (1.0f - wet);
			float ny = (grainB - 0.5f) * 0.04f * (1.0f - wet);
			OutNormal = normalize(float3(nx, ny, 1.0f));

			return sandCol;
		)");

		auto* ShadeNode = AddCustomNode(
			Mat,
			TEXT("SwashSandShade"),
			CMOT_Float3,
			SandShadeCode,
			{
				{ TEXT("WorldPos"), WorldPos },
				{ TEXT("OriginExtent"), MPCOrigin },
				{ TEXT("SeaTime"), MPCSea },
				{ TEXT("Surf"), SurfSample },
				{ TEXT("Sand"), SandSample }
			},
			{
				{ TEXT("OutRoughness"), CMOT_Float1 },
				{ TEXT("OutNormal"), CMOT_Float3 }
			},
			-200, 120);

		auto* SpecConst = NewObject<UMaterialExpressionConstant>(Mat);
		SpecConst->R = 0.55f;
		SpecConst->MaterialExpressionEditorX = 120;
		SpecConst->MaterialExpressionEditorY = 80;
		Mat->GetExpressionCollection().AddExpression(SpecConst);

		UMaterialEditorOnlyData* EdData = Mat->GetEditorOnlyData();
		EdData->BaseColor.Connect(0, ShadeNode);
		EdData->Specular.Connect(0, SpecConst);
		EdData->Roughness.Connect(1, ShadeNode);
		EdData->Normal.Connect(2, ShadeNode);
		EdData->WorldPositionOffset.Connect(0, WPONode);

		Mat->SetMaterialUsage(MATUSAGE_Water);
		Mat->PreEditChange(nullptr);
		Mat->PostEditChange();
		SaveAssetPackage(Mat);
		return Mat;
	}

	static UMaterial* BuildBoulderMaterial(
		UMaterialParameterCollection* MPC,
		UTextureRenderTarget2D* FoamRT)
	{
		UMaterial* Mat = CreateOrReplaceAsset<UMaterial>(TEXT("/Game/Swash"), TEXT("M_SwashBoulder"));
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
		SaveAssetPackage(Mat);
		return Mat;
	}

	// Builds a procedural coastal granite boulder UStaticMesh with collision so SwashSolid traces hit its true shape.
	static UStaticMesh* BuildGraniteBoulderMesh(UMaterialInterface* RockMat)
	{
		UStaticMesh* Mesh = CreateOrReplaceAsset<UStaticMesh>(TEXT("/Game/Swash"), TEXT("SM_GraniteBoulder"));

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
		SaveAssetPackage(Mesh);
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
			float DeepDrop = -1.8f * FMath::SmoothStep(-24.0f, -60.0f, Xs);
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
		bool bSaved = FFileHelper::SaveArrayToFile(PNGBytes, *OutFilePath);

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
	const bool bBuildDemo = FParse::Param(*Params, TEXT("BuildDemo")) || !FParse::Param(*Params, TEXT("SkipBuild"));
	const bool bCapture = FParse::Param(*Params, TEXT("CaptureScreenshots"));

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

	FString OutputDir = TEXT("e:/tests/UnrealShore_20261218/screenshots");
	FParse::Value(*Params, TEXT("-OutputDir="), OutputDir);

	UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: BuildDemo=%d Capture=%d OutputDir=%s"),
		bBuildDemo ? 1 : 0, bCapture ? 1 : 0, *OutputDir);

	UWorld* World = nullptr;
	const FString MapPackageName = TEXT("/Game/Maps/SwashBeachDemo");

	if (bBuildDemo)
	{
		// 1. Create MPC_SwashShore
		UMaterialParameterCollection* MPC = SwashDemoHelpers::CreateOrReplaceAsset<UMaterialParameterCollection>(TEXT("/Game/Swash"), TEXT("MPC_SwashShore"));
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
		MPC->PostEditChange();
		SwashDemoHelpers::SaveAssetPackage(MPC);

		// 2. Create persistent RenderTarget assets
		UTextureRenderTarget2D* SurfaceRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashSurface"), 512, RTF_RGBA32f, TA_Clamp);
		UTextureRenderTarget2D* FoamRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashFoam"), 512, RTF_RGBA16f, TA_Clamp);
		UTextureRenderTarget2D* SandStateRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashSandState"), 512, RTF_RGBA16f, TA_Clamp);
		UTextureRenderTarget2D* FFTDispRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashFFTDisp"), 256, RTF_RGBA16f, TA_Wrap);
		UTextureRenderTarget2D* FFTNormRT = SwashDemoHelpers::CreateSavedRenderTarget(TEXT("RT_SwashFFTNormal"), 256, RTF_RGBA16f, TA_Wrap);

		// 3. Build Materials & Boulder Mesh
		UMaterial* OceanMat = SwashDemoHelpers::BuildOceanMaterial(MPC, SurfaceRT, FoamRT, FFTDispRT, FFTNormRT);
		UMaterial* LandscapeMat = SwashDemoHelpers::BuildLandscapeMaterial(MPC, SurfaceRT, FoamRT, SandStateRT);
		UMaterial* BoulderMat = SwashDemoHelpers::BuildBoulderMaterial(MPC, FoamRT);
		UStaticMesh* BoulderMesh = SwashDemoHelpers::BuildGraniteBoulderMesh(BoulderMat);

		// Wait for material shaders to finish compiling before rendering
		if (GShaderCompilingManager)
		{
			GShaderCompilingManager->FinishAllCompilation();
		}

		// 4. Create World & Save Map
		FString MapFilePreDelete = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
		if (FPaths::FileExists(MapFilePreDelete))
		{
			IFileManager::Get().Delete(*MapFilePreDelete, false, true);
		}
		UPackage* MapPackage = CreatePackage(*MapPackageName);
		World = UWorld::CreateWorld(EWorldType::Editor, false, TEXT("SwashBeachDemo"), MapPackage);
		World->AddToRoot();

		// 4A. Create WaterZone & WaterBodyOcean FIRST (deferred so bAffectsLandscape=false before WaterBrush triggers)
		AWaterZone* WaterZone = World->SpawnActor<AWaterZone>(FVector(0.0f, 0.0f, 0.0f), FRotator::ZeroRotator);
		WaterZone->SetZoneExtent(FVector2D(30000.0, 30000.0));
		WaterZone->SetRenderTargetResolution(FIntPoint(512, 512));
		if (UWaterMeshComponent* WaterMesh = WaterZone->GetWaterMeshComponent())
		{
			WaterMesh->SetTileSize(600.0f);
			WaterMesh->FarDistanceMaterial = OceanMat;
			WaterMesh->FarDistanceMeshExtent = 400000.0f;
		}

		FTransform OceanXform(FRotator::ZeroRotator, FVector(0.0f, 0.0f, 0.0f));
		AWaterBodyOcean* Ocean = World->SpawnActorDeferred<AWaterBodyOcean>(AWaterBodyOcean::StaticClass(), OceanXform);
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
				OceanComp->SetOceanExtent(FVector2D(30000.0, 30000.0));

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
		const TArray<FBoulderPlacement> Boulders = {
			{ FVector2D(-350.0, -750.0), FVector(2.8, 2.3, 2.2), 18.0f },
			{ FVector2D(-180.0, -520.0), FVector(1.7, 1.5, 1.4), 65.0f },
			{ FVector2D(420.0,  680.0), FVector(3.1, 2.6, 2.4), -35.0f },
			{ FVector2D(180.0,  1220.0), FVector(1.6, 1.9, 1.3), 110.0f },
			{ FVector2D(-720.0, 220.0), FVector(2.5, 2.1, 2.0), 42.0f },
			{ FVector2D(680.0, -1100.0), FVector(2.2, 2.0, 1.8), -80.0f },
			{ FVector2D(-480.0, 1350.0), FVector(2.9, 2.4, 2.1), 15.0f },
		};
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

		// 4D. Natural Late-Afternoon Coastal Lighting & Atmosphere
		ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(FVector(0.0f, 0.0f, 500.0f), FRotator(-26.0f, -152.0f, 0.0f));
		if (UDirectionalLightComponent* SunComp = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
		{
			SunComp->SetIntensity(8.5f);
			SunComp->SetLightColor(FLinearColor(1.0f, 0.90f, 0.76f));
			SunComp->bAtmosphereSunLight = true;
			SunComp->bUseTemperature = true;
			SunComp->Temperature = 5400.0f;
		}

		World->SpawnActor<AActor>(ASkyAtmosphere::StaticClass());
		ASkyLight* SkyLight = World->SpawnActor<ASkyLight>();
		if (USkyLightComponent* SkyComp = SkyLight->GetLightComponent())
		{
			SkyComp->bRealTimeCapture = true;
			SkyComp->bLowerHemisphereIsBlack = false;
			SkyComp->Intensity = 1.25f;
			SkyComp->RecaptureSky();
		}

		AExponentialHeightFog* Fog = World->SpawnActor<AExponentialHeightFog>();
		if (UExponentialHeightFogComponent* FogComp = Fog->GetComponent())
		{
			FogComp->SetFogDensity(0.00025f);
			FogComp->SetFogHeightFalloff(0.05f);
			FogComp->SetFogInscatteringColor(FLinearColor(0.55f, 0.70f, 0.88f));
		}

		APostProcessVolume* PPV = World->SpawnActor<APostProcessVolume>();
		PPV->bUnbound = true;
		PPV->Settings.bOverride_AutoExposureMethod = true;
		PPV->Settings.AutoExposureMethod = EAutoExposureMethod::AEM_Histogram;
		PPV->Settings.bOverride_AutoExposureMinBrightness = true;
		PPV->Settings.AutoExposureMinBrightness = 0.6f;
		PPV->Settings.bOverride_AutoExposureMaxBrightness = true;
		PPV->Settings.AutoExposureMaxBrightness = 1.4f;
		PPV->Settings.bOverride_AutoExposureSpeedUp = true;
		PPV->Settings.AutoExposureSpeedUp = 100.0f;
		PPV->Settings.bOverride_AutoExposureSpeedDown = true;
		PPV->Settings.AutoExposureSpeedDown = 100.0f;
		PPV->Settings.bOverride_AutoExposureBias = true;
		PPV->Settings.AutoExposureBias = 0.25f;

		// 4E. Spawn ASwashShoreSimulationActor centered on the shoreline (-10m..+70m? Center at X = -10m so -50m offshore sandbar to +30m beach dunes!)
		ASwashShoreSimulationActor* SwashActor = World->SpawnActor<ASwashShoreSimulationActor>(FVector(-1000.0f, 0.0f, 0.0f), FRotator::ZeroRotator);
		SwashActor->SimExtentMeters = 80.0f;
		SwashActor->GridResolution = 512;
		SwashActor->SeaLevelZ = 0.0f;
		SwashActor->TargetLandscape = Landscape;
		SwashActor->TargetOcean = Ocean;
		SwashActor->TargetMPC = MPC;
		SwashActor->SurfaceRT = SurfaceRT;
		SwashActor->FoamRT = FoamRT;
		SwashActor->SandStateRT = SandStateRT;
		SwashActor->FFTDisplacementRT = FFTDispRT;
		SwashActor->FFTNormalRT = FFTNormRT;
		SwashActor->SwellSettings.SignificantHeightMeters = 0.65f;
		SwashActor->SwellSettings.PeriodSeconds = 7.4f;
		SwashActor->SwellSettings.DirectionDegrees = -9.0f;
		SwashActor->WindSettings.WindSpeed = 8.0f;
		SwashActor->RimMeters = 10.0f;
		SwashActor->FoamGain = 0.90f;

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

		// Save Map
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: [4] SavePackage"));
		World->SetFlags(RF_Public | RF_Standalone);
		FString MapFile = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(MapFile), true);
		FSavePackageArgs MapSaveArgs;
		MapSaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		MapSaveArgs.SaveFlags = SAVE_None;
		const bool bMapSaved = UPackage::SavePackage(MapPackage, World, *MapFile, MapSaveArgs);
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: Saved=%d demo map to %s"), bMapSaved ? 1 : 0, *MapFile);
	}
	else
	{
		FString MapFile = FPackageName::LongPackageNameToFilename(MapPackageName, FPackageName::GetMapPackageExtension());
		UPackage* LoadedPkg = LoadPackage(nullptr, *MapPackageName, LOAD_None);
		World = UWorld::FindWorldInPackage(LoadedPkg);
	}

	if (bCapture && World)
	{
		World->UpdateWorldComponents(true, false);

		ASwashShoreSimulationActor* SwashActor = nullptr;
		AWaterZone* WaterZone = nullptr;
		for (TActorIterator<ASwashShoreSimulationActor> It(World); It; ++It) { SwashActor = *It; break; }
		for (TActorIterator<AWaterZone> It(World); It; ++It) { WaterZone = *It; break; }

		if (SwashActor)
		{
			SwashActor->EnsureRenderTargets();
			SwashActor->CaptureTerrainAndSolids();
			SwashActor->ResetSimulation();

			if (GShaderCompilingManager)
			{
				GShaderCompilingManager->FinishAllCompilation();
			}

			// Warm up GPU simulation for 14.5 seconds (870 frames at 60Hz) so multiple wave trains break & wet the beach
			UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: Stepping live GPU simulation (14.5s = 870 frames)..."));
			for (int32 Frame = 0; Frame < 870; ++Frame)
			{
				SwashActor->StepSimulation(1.0f / 60.0f);
				if ((Frame % 30) == 0)
				{
					FlushRenderingCommands();
				}
			}
			SwashDemoHelpers::BeginCommandletFrame(World);
			SwashDemoHelpers::EndCommandletFrame(World);

			// Read back simulation RT summary to verify compute shaders wrote real water & foam
			if (SwashActor->SurfaceRT && SwashActor->FoamRT && SwashActor->SandStateRT)
			{
				TArray<FLinearColor> SurfVals, FoamVals, SandVals;
				SwashActor->SurfaceRT->GameThread_GetRenderTargetResource()->ReadLinearColorPixels(SurfVals);
				SwashActor->FoamRT->GameThread_GetRenderTargetResource()->ReadLinearColorPixels(FoamVals);
				SwashActor->SandStateRT->GameThread_GetRenderTargetResource()->ReadLinearColorPixels(SandVals);
				float MaxDepth = 0.0f, MaxFoam = 0.0f, MaxWet = 0.0f;
				for (const FLinearColor& C : SurfVals) { MaxDepth = FMath::Max(MaxDepth, C.G); }
				for (const FLinearColor& C : FoamVals) { MaxFoam = FMath::Max(MaxFoam, C.R); }
				for (const FLinearColor& C : SandVals) { MaxWet = FMath::Max(MaxWet, C.R); }
				UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: SimCheck MaxDepth=%.3fm MaxFoam=%.3f MaxWet=%.3f (SurfSamples=%d)"),
					MaxDepth, MaxFoam, MaxWet, SurfVals.Num());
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
			SwashDemoHelpers::CaptureViewToPNG(
				World,
				FVector(1950.0, -2500.0, 720.0),
				FRotator(-14.0f, 134.0f, 0.0f),
				68.0f,
				OutputDir / TEXT("01_shoreline_overview.png"));

			// Advance 1.6s for fresh breaking wave crest near boulders
			for (int32 f = 0; f < 96; ++f) { SwashActor->StepSimulation(1.0f / 60.0f); }
			FlushRenderingCommands();

			// Shot 2: Breaking Bore & Swash Between Granite Boulders
			SwashDemoHelpers::CaptureViewToPNG(
				World,
				FVector(750.0, -320.0, 280.0),
				FRotator(-13.0f, 152.0f, 0.0f),
				60.0f,
				OutputDir / TEXT("02_breaking_wave_swash.png"));

			// Advance 2.2s so the swash sheet recedes, exposing glossy wet sand & foam lace swash marks
			for (int32 f = 0; f < 132; ++f) { SwashActor->StepSimulation(1.0f / 60.0f); }
			FlushRenderingCommands();

			// Shot 3: Glistening Wet Sand & Stranded Swash Marks
			SwashDemoHelpers::CaptureViewToPNG(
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

			SwashDemoHelpers::CaptureViewToPNG(
				World,
				FVector(1250.0, -480.0, 340.0),
				FRotator(-22.0f, 148.0f, 0.0f),
				56.0f,
				OutputDir / TEXT("04_interactive_sand_channel.png"));

			// Shot 5: Offshore FFT Wind Waves + Cnoidal Swell Horizon Seam
			SwashDemoHelpers::CaptureViewToPNG(
				World,
				FVector(600.0, 0.0, 520.0),
				FRotator(-11.0f, 180.0f, 0.0f),
				68.0f,
				OutputDir / TEXT("05_offshore_fft_seam.png"));

			UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: Captured 5 screenshots to %s"), *OutputDir);
		}
	}

	if (World && bBuildDemo)
	{
		World->CleanupWorld();
		World->RemoveFromRoot();
	}

	return 0;
}

// Copyright UnrealShore. The texture bakes port Zicore/swash src/render/spray/optics.ts and veil.wgsl (MIT).

#include "SwashSprayAssets.h"

#include "SwashDemoAssetUtils.h"

#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "Engine/Texture2D.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionDepthFade.h"
#include "Materials/MaterialExpressionDynamicParameter.h"
#include "Materials/MaterialExpressionParticleColor.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialParameterCollection.h"
#include "NiagaraDataInterfaceSwashSpray.h"
#include "NiagaraEditorUtilities.h"
#include "NiagaraEmitter.h"
#include "NiagaraEmitterFactoryNew.h"
#include "NiagaraEmitterHandle.h"
#include "NiagaraGraph.h"
#include "NiagaraNodeFunctionCall.h"
#include "NiagaraNodeInput.h"
#include "NiagaraNodeOutput.h"
#include "NiagaraScript.h"
#include "NiagaraScriptSource.h"
#include "NiagaraShared.h"
#include "NiagaraSpriteRendererProperties.h"
#include "NiagaraSystem.h"
#include "NiagaraSystemFactoryNew.h"
#include "ViewModels/Stack/NiagaraParameterHandle.h"
#include "ViewModels/Stack/NiagaraStackGraphUtilities.h"

class UNiagaraNodeParameterMapBase;

namespace SwashSprayAssetsPrivate
{
	/** Launches the surf can make in one frame: SwashSprayLaunchCapacity in SwashSimulationRenderer.h. */
	static constexpr int32 LaunchesPerFrame = 6144;

	// ------------------------------------------------------------------------------------------------ phase (optics.ts)

	/** Port of optics.ts phaseTable for one index of refraction; writes channel Channel of Out (RGBA). */
	static void PhaseChannel(double N, int32 Channel, int32 Size, int32 Rays, TArray<float>& Out)
	{
		TArray<double> Energy;
		Energy.SetNumZeroed(Size);
		for (int32 K = 0; K < Rays; ++K)
		{
			const double B = FMath::Sqrt((K + 0.5) / Rays);
			const double I = FMath::Asin(B);
			const double R = FMath::Asin(B / N);
			const double C = FMath::Cos(I);
			const double T = FMath::Cos(R);
			const double Fresnel[2] = { FMath::Square((C - N * T) / (C + N * T)), FMath::Square((N * C - T) / (N * C + T)) };
			for (int32 P = 0; P < 4; ++P)
			{
				double Share = 0.0;
				for (const double F : Fresnel)
				{
					Share += 0.5 * (P == 0 ? F : FMath::Square(1.0 - F) * FMath::Pow(F, double(P - 1)));
				}
				double Angle = P == 0
					? UE_DOUBLE_PI - 2.0 * I
					: FMath::Fmod(FMath::Abs(2.0 * (I - R) + (P - 1) * (UE_DOUBLE_PI - 2.0 * R)), 2.0 * UE_DOUBLE_PI);
				if (Angle > UE_DOUBLE_PI)
				{
					Angle = 2.0 * UE_DOUBLE_PI - Angle;
				}
				Energy[FMath::Min(Size - 1, FMath::FloorToInt32(Angle / UE_DOUBLE_PI * Size))] += Share / Rays;
			}
		}
		TArray<double> Raw;
		Raw.SetNumUninitialized(Size);
		for (int32 J = 0; J < Size; ++J)
		{
			const double Solid = 2.0 * UE_DOUBLE_PI * (FMath::Cos(J * UE_DOUBLE_PI / Size) - FMath::Cos((J + 1) * UE_DOUBLE_PI / Size));
			Raw[J] = Energy[J] / Solid;
		}
		// Real drops wobble and differ in size: soften by about 1.6 degrees and add a little light from the side.
		const double Sigma = 1.6 / 180.0 * Size;
		for (int32 J = 0; J < Size; ++J)
		{
			double Sum = 0.0;
			double Weight = 0.0;
			for (int32 D = -FMath::CeilToInt32(3.0 * Sigma); D <= 3.0 * Sigma; ++D)
			{
				const double W = FMath::Exp(-0.5 * D * D / (Sigma * Sigma));
				const int32 At = FMath::Abs(J + D) >= Size ? 2 * Size - 1 - (J + D) : FMath::Abs(J + D);
				Sum += W * Raw[At];
				Weight += W;
			}
			Out[J * 4 + Channel] = float(Sum / Weight + 0.006);
		}
	}

	// ------------------------------------------------------------------------------------------------ veil (veil.wgsl)

	static FVector2f VeilHash(FIntPoint I, FIntPoint Period, int32 Salt)
	{
		const int32 WX = ((I.X % Period.X) + Period.X) % Period.X;
		const int32 WY = ((I.Y % Period.Y) + Period.Y) % Period.Y;
		uint32 S = (uint32(WX) * 1597334677u) ^ (uint32(WY) * 3812015801u) ^ (uint32(Salt) * 2798796415u);
		S = (S ^ (S >> 15u)) * 2246822519u;
		S = (S ^ (S >> 13u)) * 3266489917u;
		S ^= S >> 16u;
		return FVector2f(float(S & 65535u), float(S >> 16u)) / 65535.0f;
	}

	static float VeilNoise(FVector2f P, FIntPoint Period, int32 Salt)
	{
		const FIntPoint I(FMath::FloorToInt32(P.X), FMath::FloorToInt32(P.Y));
		const FVector2f F(P.X - FMath::Floor(P.X), P.Y - FMath::Floor(P.Y));
		auto Fade = [](float X) { return X * X * X * (X * (X * 6.0f - 15.0f) + 10.0f); };
		const FVector2f U(Fade(F.X), Fade(F.Y));
		float N[4];
		for (int32 K = 0; K < 4; ++K)
		{
			const FIntPoint O(K & 1, K >> 1);
			const float A = VeilHash(I + O, Period, Salt).X * 6.2831853f;
			N[K] = FMath::Cos(A) * (F.X - O.X) + FMath::Sin(A) * (F.Y - O.Y);
		}
		return 1.5f * FMath::Lerp(FMath::Lerp(N[0], N[1], U.X), FMath::Lerp(N[2], N[3], U.X), U.Y);
	}

	static float VeilSum(FVector2f UV, FIntPoint Period, int32 Octaves, int32 Salt)
	{
		FIntPoint Q = Period;
		float A = 0.56f;
		float S = 0.0f;
		for (int32 K = 0; K < Octaves; ++K)
		{
			S += A * VeilNoise(FVector2f(UV.X * Q.X, UV.Y * Q.Y), Q, Salt + K * 17);
			Q *= 2;
			A *= 0.55f;
		}
		return S;
	}

	static float VeilDrops(FVector2f UV, FIntPoint Period, int32 Salt)
	{
		const FVector2f P(UV.X * Period.X, UV.Y * Period.Y);
		const FIntPoint I(FMath::FloorToInt32(P.X), FMath::FloorToInt32(P.Y));
		float Best = 0.0f;
		for (int32 Y = -1; Y <= 1; ++Y)
		{
			for (int32 X = -1; X <= 1; ++X)
			{
				const FIntPoint C = I + FIntPoint(X, Y);
				const FVector2f H = VeilHash(C, Period, Salt);
				const float Size = FMath::Lerp(0.16f, 0.62f, FMath::Pow(VeilHash(C, Period, Salt + 5).X, 2.5f));
				const FVector2f Off = P - FVector2f(float(C.X), float(C.Y)) - H;
				Best = FMath::Max(Best, (1.0f - Off.Size() / Size) * FMath::Lerp(0.55f, 1.0f, VeilHash(C, Period, Salt + 9).Y));
			}
		}
		return Best;
	}

	// ------------------------------------------------------------------------------------------------ material

	static UMaterialExpressionCustom* AddCustom(UMaterial* Mat, const FString& Desc, const FString& Code,
		const TArray<TTuple<FName, UMaterialExpression*, int32>>& Inputs, const TArray<TPair<FName, ECustomMaterialOutputType>>& Extra,
		int32 PosX, int32 PosY)
	{
		auto* Custom = NewObject<UMaterialExpressionCustom>(Mat);
		Custom->Description = Desc;
		Custom->OutputType = CMOT_Float3;
		Custom->Code = Code;
		for (const auto& In : Inputs)
		{
			FCustomInput Input;
			Input.InputName = In.Get<0>();
			Input.Input.Connect(In.Get<2>(), In.Get<1>());
			Custom->Inputs.Add(Input);
		}
		for (const auto& Out : Extra)
		{
			FCustomOutput Output;
			Output.OutputName = Out.Key;
			Output.OutputType = Out.Value;
			Custom->AdditionalOutputs.Add(Output);
		}
		Custom->RebuildOutputs();
		Custom->MaterialExpressionEditorX = PosX;
		Custom->MaterialExpressionEditorY = PosY;
		Mat->GetExpressionCollection().AddExpression(Custom);
		return Custom;
	}

	template <typename T>
	static T* AddExpression(UMaterial* Mat, int32 PosX, int32 PosY)
	{
		T* Node = NewObject<T>(Mat);
		Node->MaterialExpressionEditorX = PosX;
		Node->MaterialExpressionEditorY = PosY;
		Mat->GetExpressionCollection().AddExpression(Node);
		return Node;
	}

	// ------------------------------------------------------------------------------------------------ Niagara graphs

	/**
	 * Places a node the way the Niagara editor does (FGraphNodeCreator): Init runs before its pins exist.
	 * Map get and set nodes are created by class, as their headers are private to NiagaraEditor.
	 */
	static UEdGraphNode* AddGraphNode(UNiagaraGraph* Graph, UClass* Class, TFunctionRef<void(UEdGraphNode&)> Init)
	{
		UEdGraphNode* Node = NewObject<UEdGraphNode>(Graph, Class, NAME_None, RF_Transactional);
		Graph->AddNode(Node, false, false);
		Init(*Node);
		Node->CreateNewGuid();
		Node->PostPlacedNewNode();
		if (Node->Pins.Num() == 0)
		{
			Node->AllocateDefaultPins();
		}
		return Node;
	}

	static UEdGraphPin* FindPin(UEdGraphNode* Node, FName Name, EEdGraphPinDirection Direction)
	{
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin && Pin->Direction == Direction && Pin->PinName == Name)
			{
				return Pin;
			}
		}
		return nullptr;
	}

	/** One module: Input map -> Get -> data interface function -> Set -> Output map. */
	struct FModuleWiring
	{
		UNiagaraGraph* Graph = nullptr;
		UEdGraphNode* MapGet = nullptr;
		UEdGraphNode* MapSet = nullptr;
		UNiagaraNodeFunctionCall* Call = nullptr;
		FString Name;
		int32 Failures = 0;

		bool Link(UEdGraphPin* A, UEdGraphPin* B, const FString& What)
		{
			if (!A || !B || !Graph->GetSchema()->TryCreateConnection(A, B))
			{
				UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: %s: cannot connect %s"), *Name, *What);
				++Failures;
				return false;
			}
			return true;
		}

		/** Reads Variable from the map into the function input CallInput. */
		void Read(const FNiagaraVariable& Variable, FName CallInput)
		{
			FNiagaraStackGraphUtilities::AddNewVariableToParameterMapNode(reinterpret_cast<UNiagaraNodeParameterMapBase*>(MapGet), false, Variable);
			Link(FindPin(MapGet, Variable.GetName(), EGPD_Output), FindPin(Call, CallInput, EGPD_Input),
				FString::Printf(TEXT("%s -> %s"), *Variable.GetName().ToString(), *CallInput.ToString()));
		}

		/** Writes the function output CallOutput to Variable. */
		void Write(FName CallOutput, const FNiagaraVariable& Variable)
		{
			FNiagaraStackGraphUtilities::AddNewVariableToParameterMapNode(reinterpret_cast<UNiagaraNodeParameterMapBase*>(MapSet), true, Variable);
			Link(FindPin(Call, CallOutput, EGPD_Output), FindPin(MapSet, Variable.GetName(), EGPD_Input),
				FString::Printf(TEXT("%s -> %s"), *CallOutput.ToString(), *Variable.GetName().ToString()));
		}

		/** Writes a constant to Variable. */
		void WriteDefault(const FNiagaraVariable& Variable, const FString& Value)
		{
			FNiagaraStackGraphUtilities::AddNewVariableToParameterMapNode(reinterpret_cast<UNiagaraNodeParameterMapBase*>(MapSet), true, Variable);
			if (UEdGraphPin* Pin = FindPin(MapSet, Variable.GetName(), EGPD_Input))
			{
				Pin->DefaultValue = Value;
			}
			else
			{
				++Failures;
			}
		}
	};

	static UNiagaraScript* BuildModule(const FString& AssetName, FName FunctionName, const FString& Description,
		TFunctionRef<void(FModuleWiring&)> Wire)
	{
		UClass* MapGetClass = FindObject<UClass>(nullptr, TEXT("/Script/NiagaraEditor.NiagaraNodeParameterMapGet"));
		UClass* MapSetClass = FindObject<UClass>(nullptr, TEXT("/Script/NiagaraEditor.NiagaraNodeParameterMapSet"));
		if (!MapGetClass || !MapSetClass)
		{
			UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: Niagara map get/set node classes not found"));
			return nullptr;
		}

		TArray<FNiagaraFunctionSignature> Signatures;
		GetDefault<UNiagaraDataInterfaceSwashSpray>()->GetFunctionSignatures(Signatures);
		const FNiagaraFunctionSignature* Signature = Signatures.FindByPredicate([FunctionName](const FNiagaraFunctionSignature& S) { return S.Name == FunctionName; });
		if (!Signature)
		{
			UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: Swash Spray data interface has no function %s"), *FunctionName.ToString());
			return nullptr;
		}

		UNiagaraScript* Script = SwashDemoHelpers::CreateOrReplaceAsset<UNiagaraScript>(TEXT("/Game/Swash"), AssetName);
		Script->Usage = ENiagaraScriptUsage::Module;
		if (FVersionedNiagaraScriptData* Data = Script->GetLatestScriptData())
		{
			Data->ModuleUsageBitmask = (1 << int32(ENiagaraScriptUsage::ParticleSpawnScript))
				| (1 << int32(ENiagaraScriptUsage::ParticleSpawnScriptInterpolated))
				| (1 << int32(ENiagaraScriptUsage::ParticleUpdateScript));
			Data->Description = FText::FromString(Description);
		}

		UNiagaraScriptSource* Source = NewObject<UNiagaraScriptSource>(Script, NAME_None, RF_Transactional);
		UNiagaraGraph* Graph = NewObject<UNiagaraGraph>(Source, NAME_None, RF_Transactional);
		Source->NodeGraph = Graph;

		UNiagaraNode* Output = Cast<UNiagaraNode>(AddGraphNode(Graph, UNiagaraNodeOutput::StaticClass(), [](UEdGraphNode& Node)
		{
			UNiagaraNodeOutput& Out = static_cast<UNiagaraNodeOutput&>(Node);
			Out.SetUsage(ENiagaraScriptUsage::Module);
			Out.Outputs.Add(FNiagaraVariable(FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("Output")));
		}));
		UNiagaraNode* Input = Cast<UNiagaraNode>(AddGraphNode(Graph, UNiagaraNodeInput::StaticClass(), [](UEdGraphNode& Node)
		{
			UNiagaraNodeInput& In = static_cast<UNiagaraNodeInput&>(Node);
			In.Input = FNiagaraVariable(FNiagaraTypeDefinition::GetParameterMapDef(), TEXT("MapIn"));
			In.Usage = ENiagaraInputNodeUsage::Parameter;
		}));

		FModuleWiring W;
		W.Graph = Graph;
		W.Name = AssetName;
		W.MapGet = AddGraphNode(Graph, MapGetClass, [](UEdGraphNode&) {});
		W.MapSet = AddGraphNode(Graph, MapSetClass, [](UEdGraphNode&) {});
		W.Call = Cast<UNiagaraNodeFunctionCall>(AddGraphNode(Graph, UNiagaraNodeFunctionCall::StaticClass(), [Signature](UEdGraphNode& Node)
		{
			static_cast<UNiagaraNodeFunctionCall&>(Node).Signature = *Signature;
		}));
		UNiagaraNode* Get = Cast<UNiagaraNode>(W.MapGet);
		UNiagaraNode* Set = Cast<UNiagaraNode>(W.MapSet);

		W.Link(Input->GetOutputPin(0), Get->GetInputPin(0), TEXT("MapIn -> Get"));
		W.Link(Input->GetOutputPin(0), Set->GetInputPin(0), TEXT("MapIn -> Set"));
		W.Link(Set->GetOutputPin(0), Output->GetInputPin(0), TEXT("Set -> Output"));
		W.Read(FNiagaraVariable(FNiagaraTypeDefinition(UNiagaraDataInterfaceSwashSpray::StaticClass()), TEXT("User.SwashSpray")), TEXT("SwashSpray"));
		Wire(W);

		Script->SetLatestSource(Source);
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: ModuleCheck %s Nodes=%d LinkFailures=%d"), *AssetName, Graph->Nodes.Num(), W.Failures);
		SwashDemoHelpers::SaveAssetPackage(Script);
		return Script;
	}

	static UNiagaraNodeOutput* FindOutputNode(UNiagaraGraph* Graph, ENiagaraScriptUsage Usage)
	{
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			UNiagaraNodeOutput* Out = Cast<UNiagaraNodeOutput>(Node);
			if (Out && Out->GetUsage() == Usage)
			{
				return Out;
			}
		}
		return nullptr;
	}

	/** Logs the result of a compiled script; returns its error count. */
	static int32 LogScriptCompile(const TCHAR* Label, UNiagaraScript* Script)
	{
		if (!Script)
		{
			return 0;
		}
		int32 Errors = 0;
		for (const FNiagaraCompileEvent& Event : Script->GetVMExecutableData().LastCompileEvents)
		{
			if (Event.Severity == FNiagaraCompileEventSeverity::Error)
			{
				++Errors;
				UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: NS_SwashSpray %s: %s"), Label, *Event.Message);
			}
			else if (Event.Severity == FNiagaraCompileEventSeverity::Warning)
			{
				UE_LOG(LogTemp, Warning, TEXT("SwashDemoBuilder: NS_SwashSpray %s: %s"), Label, *Event.Message);
			}
		}
		if (const FNiagaraShaderScript* Shader = Script->GetRenderThreadScript())
		{
			for (const FString& Error : Shader->GetCompileErrors())
			{
				++Errors;
				UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: NS_SwashSpray %s shader: %s"), Label, *Error);
			}
		}
		UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: NiagaraCheck %s Status=%d Errors=%d"), Label, int32(Script->GetLastCompileStatus()), Errors);
		return Errors;
	}
}

using namespace SwashSprayAssetsPrivate;

UTexture2D* SwashSprayAssets::BakeDropPhaseTexture()
{
	const int32 Size = 512;
	TArray<float> Table;
	Table.SetNumZeroed(Size * 4);
	const double Index[3] = { 1.3312, 1.3340, 1.3395 };
	for (int32 Channel = 0; Channel < 3; ++Channel)
	{
		PhaseChannel(Index[Channel], Channel, Size, 60000, Table);
	}
	TArray<FFloat16Color> Pixels;
	Pixels.SetNumUninitialized(Size);
	for (int32 J = 0; J < Size; ++J)
	{
		Pixels[J] = FFloat16Color(FLinearColor(Table[J * 4 + 0], Table[J * 4 + 1], Table[J * 4 + 2], 1.0f));
	}
	UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: DropPhase forward=%.3f side(90)=%.4f rainbow(138)=%.4f back=%.4f"),
		Table[0 * 4 + 1], Table[(Size / 2) * 4 + 1], Table[int32(138.0f / 180.0f * Size) * 4 + 1], Table[(Size - 1) * 4 + 1]);

	UTexture2D* Tex = SwashDemoHelpers::CreateOrReplaceAsset<UTexture2D>(TEXT("/Game/Swash"), TEXT("T_SwashDropPhase"));
	Tex->PreEditChange(nullptr);
	Tex->Source.Init(Size, 1, 1, 1, TSF_RGBA16F, reinterpret_cast<const uint8*>(Pixels.GetData()));
	Tex->SRGB = false;
	Tex->CompressionSettings = TC_HDR;
	Tex->MipGenSettings = TMGS_NoMipmaps;
	Tex->AddressX = TA_Clamp;
	Tex->AddressY = TA_Clamp;
	Tex->Filter = TF_Bilinear;
	Tex->NeverStream = true;
	Tex->PostEditChange();
	SwashDemoHelpers::SaveAssetPackage(Tex);
	return Tex;
}

UTexture2D* SwashSprayAssets::BakeVeilTexture()
{
	const int32 Size = 512;
	TArray<FColor> Pixels;
	Pixels.SetNumUninitialized(Size * Size);
	ParallelFor(Size, [&Pixels, Size](int32 Y)
	{
		for (int32 X = 0; X < Size; ++X)
		{
			const FVector2f UV((X + 0.5f) / Size, (Y + 0.5f) / Size);
			const FVector2f Warp = FVector2f(VeilSum(UV, FIntPoint(5, 5), 2, 3), VeilSum(UV, FIntPoint(5, 5), 2, 41)) * 0.05f;
			const float Lumps = VeilSum(UV + Warp, FIntPoint(6, 8), 4, 71);
			// Threads: ridges of a noise that is stretched along the flow.
			const float A = 1.0f - FMath::Abs(VeilSum(UV + Warp * 1.4f, FIntPoint(5, 20), 3, 113)) * 2.6f;
			const float B = 1.0f - FMath::Abs(VeilSum(UV - Warp, FIntPoint(9, 34), 2, 157)) * 2.6f;
			const float Drops = FMath::Max(VeilDrops(UV, FIntPoint(16, 16), 201),
				FMath::Max(VeilDrops(UV, FIntPoint(27, 27), 233) * 0.9f, VeilDrops(UV, FIntPoint(44, 44), 277) * 0.75f));
			const float Fine = VeilSum(UV + Warp * 0.6f, FIntPoint(20, 28), 3, 311);
			const FLinearColor Texel(
				0.5f + 0.62f * Lumps,
				0.5f + 0.5f * (0.62f * A + 0.38f * B - 0.35f),
				FMath::Max(Drops, 0.0f),
				0.5f + 0.55f * Fine);
			auto Byte = [](float V) { return uint8(FMath::RoundToInt32(FMath::Clamp(V, 0.0f, 1.0f) * 255.0f)); };
			Pixels[Y * Size + X] = FColor(Byte(Texel.R), Byte(Texel.G), Byte(Texel.B), Byte(Texel.A));
		}
	});

	UTexture2D* Tex = SwashDemoHelpers::CreateOrReplaceAsset<UTexture2D>(TEXT("/Game/Swash"), TEXT("T_SwashSprayVeil"));
	Tex->PreEditChange(nullptr);
	Tex->Source.Init(Size, Size, 1, 1, TSF_BGRA8, reinterpret_cast<const uint8*>(Pixels.GetData()));
	Tex->SRGB = false;
	Tex->CompressionSettings = TC_VectorDisplacementmap;
	Tex->MipGenSettings = TMGS_SimpleAverage;
	Tex->AddressX = TA_Wrap;
	Tex->AddressY = TA_Wrap;
	Tex->Filter = TF_Trilinear;
	Tex->NeverStream = true;
	Tex->PostEditChange();
	SwashDemoHelpers::SaveAssetPackage(Tex);
	return Tex;
}

UMaterial* SwashSprayAssets::BuildSprayMaterial(UMaterialParameterCollection* MPC, UTexture2D* PhaseTex, UTexture2D* VeilTex)
{
	UMaterial* Mat = SwashDemoHelpers::CreateOrReplaceAsset<UMaterial>(TEXT("/Game/Swash"), TEXT("M_SwashSpray"));
	Mat->BlendMode = BLEND_Translucent;
	Mat->SetShadingModel(MSM_Unlit);
	Mat->SetMaterialUsage(MATUSAGE_NiagaraSprites);
	Mat->TwoSided = true;

	auto* Dyn0 = AddExpression<UMaterialExpressionDynamicParameter>(Mat, -900, -300);
	Dyn0->ParameterIndex = 0;
	Dyn0->ParamNames = { TEXT("Kind"), TEXT("Air"), TEXT("Seed"), TEXT("AgeOverLife") };
	Dyn0->DefaultValue = FLinearColor(0.0f, 0.0f, 0.5f, 0.0f);
	auto* Dyn1 = AddExpression<UMaterialExpressionDynamicParameter>(Mat, -900, -120);
	Dyn1->ParameterIndex = 1;
	Dyn1->ParamNames = { TEXT("RadiusM"), TEXT("Tear"), TEXT("Shape"), TEXT("Aspect") };
	Dyn1->DefaultValue = FLinearColor(0.001f, 0.0f, 1.0f, 1.0f);
	auto* PColor = AddExpression<UMaterialExpressionParticleColor>(Mat, -900, 60);
	auto* UV = AddExpression<UMaterialExpressionTextureCoordinate>(Mat, -900, 160);
	auto* CamVec = AddExpression<UMaterialExpressionCameraVectorWS>(Mat, -900, 240);
	auto* Time = AddExpression<UMaterialExpressionTime>(Mat, -900, 320);
	auto* Fade = AddExpression<UMaterialExpressionDepthFade>(Mat, -900, 400);
	Fade->FadeDistanceDefault = 25.0f;

	auto* Sun = AddExpression<UMaterialExpressionCollectionParameter>(Mat, -900, 480);
	Sun->Collection = MPC;
	Sun->ParameterName = TEXT("SunDirection");
	Sun->ParameterId = MPC->GetParameterId(Sun->ParameterName);
	auto* SunRad = AddExpression<UMaterialExpressionCollectionParameter>(Mat, -900, 560);
	SunRad->Collection = MPC;
	SunRad->ParameterName = TEXT("SunRadiance");
	SunRad->ParameterId = MPC->GetParameterId(SunRad->ParameterName);

	auto* Phase = AddExpression<UMaterialExpressionTextureObjectParameter>(Mat, -900, 640);
	Phase->ParameterName = TEXT("DropPhase");
	Phase->Texture = PhaseTex;
	Phase->SamplerType = SAMPLERTYPE_LinearColor;
	auto* Veil = AddExpression<UMaterialExpressionTextureObjectParameter>(Mat, -900, 760);
	Veil->ParameterName = TEXT("SprayVeil");
	Veil->Texture = VeilTex;
	Veil->SamplerType = SAMPLERTYPE_LinearColor;

	// Outputs of the particle expressions: 5 = RGBA; collection parameters and the rest: 0.
	auto* Shade = AddCustom(Mat, TEXT("SwashSprayShade"),
		TEXT("float Alpha;\n")
		TEXT("float3 C = SwashSprayShade(Dyn0, Dyn1, PColor, UV, CamVec, Sun.xyz, SunRad.rgb, PhaseTex, PhaseTexSampler, VeilTex, VeilTexSampler, TimeS, Fade, Alpha);\n")
		TEXT("OutOpacity = Alpha;\n")
		TEXT("return C;\n"),
		{
			{ TEXT("Dyn0"), Dyn0, 5 },
			{ TEXT("Dyn1"), Dyn1, 5 },
			{ TEXT("PColor"), PColor, 5 },
			{ TEXT("UV"), UV, 0 },
			{ TEXT("CamVec"), CamVec, 0 },
			{ TEXT("Sun"), Sun, 0 },
			{ TEXT("SunRad"), SunRad, 0 },
			{ TEXT("PhaseTex"), Phase, 0 },
			{ TEXT("VeilTex"), Veil, 0 },
			{ TEXT("TimeS"), Time, 0 },
			{ TEXT("Fade"), Fade, 0 },
		},
		{ { TEXT("OutOpacity"), CMOT_Float1 } },
		-400, 0);
	Shade->IncludeFilePaths.Add(TEXT("/Plugin/SwashShore/Private/SwashSprayLook.ush"));

	UMaterialEditorOnlyData* EdData = Mat->GetEditorOnlyData();
	EdData->EmissiveColor.Connect(0, Shade);
	EdData->Opacity.Connect(1, Shade);

	Mat->PreEditChange(nullptr);
	Mat->PostEditChange();
	SwashDemoHelpers::SaveAssetPackage(Mat);
	return Mat;
}

UNiagaraSystem* SwashSprayAssets::BuildSpraySystem(UMaterialInterface* SprayMaterial, const FBox& LocalBounds)
{
	const FNiagaraTypeDefinition FloatT = FNiagaraTypeDefinition::GetFloatDef();
	const FNiagaraTypeDefinition Vec2T = FNiagaraTypeDefinition::GetVec2Def();
	const FNiagaraTypeDefinition Vec3T = FNiagaraTypeDefinition::GetVec3Def();
	const FNiagaraTypeDefinition Vec4T = FNiagaraTypeDefinition::GetVec4Def();
	const FNiagaraTypeDefinition IntT = FNiagaraTypeDefinition::GetIntDef();
	const FNiagaraTypeDefinition BoolT = FNiagaraTypeDefinition::GetBoolDef();
	const FNiagaraTypeDefinition PosT = FNiagaraTypeDefinition::GetPositionDef();
	const FNiagaraTypeDefinition ColorT = FNiagaraTypeDefinition::GetColorDef();

	const FNiagaraVariable Alive(BoolT, TEXT("DataInstance.Alive"));
	const FNiagaraVariable Position(PosT, TEXT("Particles.Position"));
	const FNiagaraVariable Velocity(Vec3T, TEXT("Particles.Velocity"));
	const FNiagaraVariable Lifetime(FloatT, TEXT("Particles.Lifetime"));
	const FNiagaraVariable Age(FloatT, TEXT("Particles.Age"));
	const FNiagaraVariable Kind(IntT, TEXT("Particles.SprayKind"));
	const FNiagaraVariable Radius(FloatT, TEXT("Particles.SprayRadius"));
	const FNiagaraVariable Air(FloatT, TEXT("Particles.SprayAir"));
	const FNiagaraVariable Seed(FloatT, TEXT("Particles.SpraySeed"));
	const FNiagaraVariable Axis(Vec3T, TEXT("Particles.SprayAxis"));
	const FNiagaraVariable Stretch(Vec2T, TEXT("Particles.SprayStretch"));

	UNiagaraScript* LaunchModule = BuildModule(TEXT("NMS_SwashSprayLaunch"), UNiagaraDataInterfaceSwashSpray::LaunchName,
		TEXT("Claims one launch of the surf (CS_SprayEmit) for this particle, or kills it."),
		[&](FModuleWiring& W)
		{
			W.Write(TEXT("Valid"), Alive);
			W.Write(TEXT("Position"), Position);
			W.Write(TEXT("Velocity"), Velocity);
			W.Write(TEXT("Lifetime"), Lifetime);
			W.Write(TEXT("Kind"), Kind);
			W.Write(TEXT("Radius"), Radius);
			W.Write(TEXT("Air"), Air);
			W.Write(TEXT("Seed"), Seed);
			W.Write(TEXT("Axis"), Axis);
			W.Write(TEXT("Stretch"), Stretch);
			W.WriteDefault(Age, TEXT("0.0"));
		});

	UNiagaraScript* MoveModule = BuildModule(TEXT("NMS_SwashSprayMove"), UNiagaraDataInterfaceSwashSpray::MoveName,
		TEXT("Flies a spray particle (drag, wind, landing) and sets what its sprite needs."),
		[&](FModuleWiring& W)
		{
			W.Read(Position, TEXT("Position"));
			W.Read(Velocity, TEXT("Velocity"));
			W.Read(Age, TEXT("Age"));
			W.Read(Lifetime, TEXT("Lifetime"));
			W.Read(Kind, TEXT("Kind"));
			W.Read(Radius, TEXT("Radius"));
			W.Read(Air, TEXT("Air"));
			W.Read(Seed, TEXT("Seed"));
			W.Read(Axis, TEXT("Axis"));
			W.Read(Stretch, TEXT("Stretch"));
			W.Read(FNiagaraVariable(FloatT, TEXT("Engine.DeltaTime")), TEXT("DeltaTime"));
			W.Write(TEXT("Alive"), Alive);
			W.Write(TEXT("Position"), Position);
			W.Write(TEXT("Velocity"), Velocity);
			W.Write(TEXT("Age"), Age);
			W.Write(TEXT("Radius"), Radius);
			W.Write(TEXT("SpriteSize"), FNiagaraVariable(Vec2T, TEXT("Particles.SpriteSize")));
			W.Write(TEXT("Alignment"), FNiagaraVariable(Vec3T, TEXT("Particles.SpriteAlignment")));
			W.Write(TEXT("Color"), FNiagaraVariable(ColorT, TEXT("Particles.Color")));
			W.Write(TEXT("Dynamic0"), FNiagaraVariable(Vec4T, TEXT("Particles.DynamicMaterialParameter")));
			W.Write(TEXT("Dynamic1"), FNiagaraVariable(Vec4T, TEXT("Particles.DynamicMaterialParameter1")));
		});

	UNiagaraScript* EmitterState = LoadObject<UNiagaraScript>(nullptr, TEXT("/Niagara/Modules/Emitter/EmitterState.EmitterState"));
	UNiagaraScript* SpawnPerFrame = LoadObject<UNiagaraScript>(nullptr, TEXT("/Niagara/Modules/Emitter/SpawnPerFrame.SpawnPerFrame"));
	if (!LaunchModule || !MoveModule || !EmitterState || !SpawnPerFrame)
	{
		UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: spray modules missing (Launch=%d Move=%d EmitterState=%d SpawnPerFrame=%d)"),
			LaunchModule != nullptr, MoveModule != nullptr, EmitterState != nullptr, SpawnPerFrame != nullptr);
		return nullptr;
	}

	UNiagaraSystem* System = SwashDemoHelpers::CreateOrReplaceAsset<UNiagaraSystem>(TEXT("/Game/Swash"), TEXT("NS_SwashSpray"));
	UNiagaraSystemFactoryNew::InitializeSystem(System, true);

	// An empty emitter, copied into the system without a parent; the copy is then set up in place.
	UNiagaraEmitter* Template = NewObject<UNiagaraEmitter>(GetTransientPackage(), TEXT("SwashSpray"), RF_Transactional);
	UNiagaraEmitterFactoryNew::InitializeEmitter(Template, false);
	Template->bIsInheritable = false;
	FNiagaraEditorUtilities::AddEmitterToSystem(*System, *Template, Template->GetExposedVersion().VersionGuid, true);
	if (System->GetEmitterHandles().Num() != 1)
	{
		UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: NS_SwashSpray has %d emitters"), System->GetEmitterHandles().Num());
		return nullptr;
	}

	FVersionedNiagaraEmitter Versioned = System->GetEmitterHandle(0).GetInstance();
	UNiagaraEmitter* Emitter = Versioned.Emitter;
	FVersionedNiagaraEmitterData* Data = Versioned.GetEmitterData();
	Data->SimTarget = ENiagaraSimTarget::GPUComputeSim;
	Data->bLocalSpace = false;
	Data->bDeterminism = false;
	Data->CalculateBoundsMode = ENiagaraEmitterCalculateBoundMode::Fixed;
	Data->FixedBounds = LocalBounds;
	Data->InterpolatedSpawnMode = ENiagaraInterpolatedSpawnMode::NoInterpolation;
	Data->SpawnScriptProps.Script->SetUsage(ENiagaraScriptUsage::ParticleSpawnScript);

	UNiagaraScriptSource* Source = Cast<UNiagaraScriptSource>(Data->GraphSource);
	UNiagaraNodeOutput* EmitterUpdateOut = Source ? FindOutputNode(Source->NodeGraph, ENiagaraScriptUsage::EmitterUpdateScript) : nullptr;
	UNiagaraNodeOutput* SpawnOut = Source ? FindOutputNode(Source->NodeGraph, ENiagaraScriptUsage::ParticleSpawnScript) : nullptr;
	UNiagaraNodeOutput* UpdateOut = Source ? FindOutputNode(Source->NodeGraph, ENiagaraScriptUsage::ParticleUpdateScript) : nullptr;
	if (!EmitterUpdateOut || !SpawnOut || !UpdateOut)
	{
		UE_LOG(LogTemp, Error, TEXT("SwashDemoBuilder: NS_SwashSpray emitter graph has no output nodes"));
		return nullptr;
	}

	FNiagaraStackGraphUtilities::AddScriptModuleToStack(EmitterState, *EmitterUpdateOut);
	if (UNiagaraNodeFunctionCall* Spawn = FNiagaraStackGraphUtilities::AddScriptModuleToStack(SpawnPerFrame, *EmitterUpdateOut))
	{
		// Every frame as many particles as the launch buffer can hold; those that find no launch die at once.
		const FNiagaraParameterHandle Handle = FNiagaraParameterHandle::CreateAliasedModuleParameterHandle(FNiagaraParameterHandle(TEXT("Module.Spawn Count")), Spawn);
		UEdGraphPin& Count = FNiagaraStackGraphUtilities::GetOrCreateStackFunctionInputOverridePin(*Spawn, Handle, IntT, FGuid(), FGuid());
		Count.DefaultValue = FString::FromInt(LaunchesPerFrame);
	}
	FNiagaraStackGraphUtilities::AddScriptModuleToStack(LaunchModule, *SpawnOut);
	FNiagaraStackGraphUtilities::AddScriptModuleToStack(MoveModule, *UpdateOut);

	UNiagaraSpriteRendererProperties* Sprite = NewObject<UNiagaraSpriteRendererProperties>(Emitter, TEXT("SprayRenderer"), RF_Transactional);
	Sprite->Material = SprayMaterial;
	Sprite->Alignment = ENiagaraSpriteAlignment::CustomAlignment;
	Sprite->FacingMode = ENiagaraSpriteFacingMode::FaceCamera;
	Sprite->SortMode = ENiagaraSortMode::ViewDistance;
	Sprite->PixelCoverageMode = ENiagaraRendererPixelCoverageMode::Enabled_A;
	Sprite->bCastShadows = false;
	Emitter->AddRenderer(Sprite, Versioned.Version);

	// The data interface reaches the simulation through the component's owner (see UNiagaraDataInterfaceSwashSpray).
	const FNiagaraVariable UserSpray(FNiagaraTypeDefinition(UNiagaraDataInterfaceSwashSpray::StaticClass()), TEXT("User.SwashSpray"));
	FNiagaraUserRedirectionParameterStore& Exposed = System->GetExposedParameters();
	Exposed.AddParameter(UserSpray, true, true);
	Exposed.SetDataInterface(NewObject<UNiagaraDataInterfaceSwashSpray>(System, TEXT("SwashSprayDI"), RF_Transactional), UserSpray);

	System->RequestCompile(false);
	System->WaitForCompilationComplete(true, false);

	int32 Errors = LogScriptCompile(TEXT("SystemSpawn"), System->GetSystemSpawnScript())
		+ LogScriptCompile(TEXT("SystemUpdate"), System->GetSystemUpdateScript())
		+ LogScriptCompile(TEXT("GPUCompute"), Data->GetGPUComputeScript());
	UE_LOG(LogTemp, Display, TEXT("SwashDemoBuilder: NiagaraCheck NS_SwashSpray Errors=%d Valid=%d"), Errors, System->IsValid() ? 1 : 0);

	SwashDemoHelpers::SaveAssetPackage(System);
	return System;
}

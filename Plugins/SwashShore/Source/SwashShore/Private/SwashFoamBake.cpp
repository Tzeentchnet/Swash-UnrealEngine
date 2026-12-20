// Copyright UnrealShore. Port of Zicore/swash src/render/foam/foamTextures.ts (339d120, MIT).

#include "SwashFoamBake.h"

#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "RHIGPUReadback.h"
#include "ShaderParameterStruct.h"

// ---------------------------------------------------------------------------
// Shaders: every entry point of SwashFoamBake.usf shares one parameter struct.
// ---------------------------------------------------------------------------

BEGIN_SHADER_PARAMETER_STRUCT(FSwashFoamBakeParameters, )
	SHADER_PARAMETER(uint32, Grid)
	SHADER_PARAMETER(uint32, Size)
	SHADER_PARAMETER(uint32, Salt)
	SHADER_PARAMETER(float, Tile)
	SHADER_PARAMETER(float, RMin)
	SHADER_PARAMETER(float, RMax)
	SHADER_PARAMETER(float, RPow)
	SHADER_PARAMETER(float, Keep)
	SHADER_PARAMETER(float, Contact)
	SHADER_PARAMETER(float, Attract)
	SHADER_PARAMETER(float, Reach)
	SHADER_PARAMETER(float, Roam)
	SHADER_PARAMETER(float, Cluster)
	SHADER_PARAMETER(float, ClusterFreq)
	SHADER_PARAMETER(float, Smoothing)
	SHADER_PARAMETER(float, SolidOnly)
	SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, DiscsIn)
	SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, DiscsOut)
	SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, RawTex)
	SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, RawOut)
	SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, Bins)
	SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float>, CdfOut)
	SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float>, Cdf)
	SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, DstOut)
	SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, CurveOut)
	SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, Curve)
END_SHADER_PARAMETER_STRUCT()

// The bake runs once per process at level start (USwashFoamTextureSubsystem), in editor and game alike.
#define SWASH_FOAM_BAKE_SHADER(ClassName, EntryName) \
	class ClassName : public FGlobalShader \
	{ \
	public: \
		DECLARE_GLOBAL_SHADER(ClassName); \
		using FParameters = FSwashFoamBakeParameters; \
		SHADER_USE_PARAMETER_STRUCT(ClassName, FGlobalShader); \
		static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters) \
		{ \
			return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5); \
		} \
	}; \
	IMPLEMENT_GLOBAL_SHADER(ClassName, "/Plugin/SwashShore/Private/SwashFoamBake.usf", EntryName, SF_Compute);

SWASH_FOAM_BAKE_SHADER(FSwashFoamSeedCS, "CS_Seed")
SWASH_FOAM_BAKE_SHADER(FSwashFoamRelaxCS, "CS_Relax")
SWASH_FOAM_BAKE_SHADER(FSwashFoamSeparateCS, "CS_Separate")
SWASH_FOAM_BAKE_SHADER(FSwashFoamRasterRaftCS, "CS_RasterRaft")
SWASH_FOAM_BAKE_SHADER(FSwashFoamRasterDomeCS, "CS_RasterDome")
SWASH_FOAM_BAKE_SHADER(FSwashFoamRasterLaceCS, "CS_RasterLace")
SWASH_FOAM_BAKE_SHADER(FSwashFoamHistogramCS, "CS_Histogram")
SWASH_FOAM_BAKE_SHADER(FSwashFoamCumulateCS, "CS_Cumulate")
SWASH_FOAM_BAKE_SHADER(FSwashFoamFinishRaftCS, "CS_FinishRaft")
SWASH_FOAM_BAKE_SHADER(FSwashFoamRankLaceCS, "CS_RankLace")
SWASH_FOAM_BAKE_SHADER(FSwashFoamFinishLaceCS, "CS_FinishLace")
SWASH_FOAM_BAKE_SHADER(FSwashFoamRespondCS, "CS_Respond")
SWASH_FOAM_BAKE_SHADER(FSwashFoamRespondTableCS, "CS_RespondTable")

#undef SWASH_FOAM_BAKE_SHADER

namespace SwashFoamBake
{
	static constexpr int32 Bins = 4096;
	static constexpr int32 ResponseW = 64;
	static constexpr int32 ResponseH = 16;

	// Tile sizes must agree with foam_RAFT_TILE, foam_DOME_TILE and foam_LACE_TILE in SwashFoamLook.ush.
	static constexpr float RaftTile = 0.78f;
	static constexpr float DomeTile = 1.4f;
	static constexpr float LaceTile = 6.4f;

	struct FLayer
	{
		uint32 Grid, Size, Salt;
		float Tile, RMin, RMax, RPow, Keep, Contact, Attract, Reach, Roam, Cluster, ClusterFreq, Smoothing, SolidOnly;
	};

	static FSwashFoamBakeParameters* NewParams(FRDGBuilder& GB, const FLayer& L)
	{
		FSwashFoamBakeParameters* P = GB.AllocParameters<FSwashFoamBakeParameters>();
		P->Grid = L.Grid;
		P->Size = L.Size;
		P->Salt = L.Salt;
		P->Tile = L.Tile;
		P->RMin = L.RMin;
		P->RMax = L.RMax;
		P->RPow = L.RPow;
		P->Keep = L.Keep;
		P->Contact = L.Contact;
		P->Attract = L.Attract;
		P->Reach = L.Reach;
		P->Roam = L.Roam;
		P->Cluster = L.Cluster;
		P->ClusterFreq = L.ClusterFreq;
		P->Smoothing = L.Smoothing;
		P->SolidOnly = L.SolidOnly;
		return P;
	}

	template <typename TShader>
	static void Run(FRDGBuilder& GB, FGlobalShaderMap* ShaderMap, const TCHAR* Name, FSwashFoamBakeParameters* P, int32 ThreadsX, int32 ThreadsY, int32 GroupSize)
	{
		TShaderMapRef<TShader> CS(ShaderMap);
		FComputeShaderUtils::AddPass(GB, RDG_EVENT_NAME("SwashFoamBake.%s", Name), CS, P,
			FIntVector(FMath::DivideAndRoundUp(ThreadsX, GroupSize), FMath::DivideAndRoundUp(ThreadsY, GroupSize), 1));
	}

	static FRDGTextureRef NewTexture(FRDGBuilder& GB, int32 W, int32 H, const TCHAR* Name)
	{
		return GB.CreateTexture(
			FRDGTextureDesc::Create2D(FIntPoint(W, H), PF_A32B32G32R32F, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV),
			Name);
	}

	/** Seeds one disc per cell and lets them push each other into a packing. */
	static FRDGBufferRef Pack(FRDGBuilder& GB, FGlobalShaderMap* SM, const FLayer& L, int32 Steps, bool bSeparate)
	{
		const int32 N = int32(L.Grid * L.Grid);
		FRDGBufferRef A = GB.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), N), TEXT("SwashFoamBake.Discs.A"));
		FRDGBufferRef B = GB.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), N), TEXT("SwashFoamBake.Discs.B"));
		{
			FSwashFoamBakeParameters* P = NewParams(GB, L);
			P->DiscsOut = GB.CreateUAV(A);
			Run<FSwashFoamSeedCS>(GB, SM, TEXT("Seed"), P, int32(L.Grid), int32(L.Grid), 8);
		}
		for (int32 Step = 0; Step < Steps; ++Step)
		{
			FSwashFoamBakeParameters* P = NewParams(GB, L);
			P->DiscsIn = GB.CreateSRV(A);
			P->DiscsOut = GB.CreateUAV(B);
			Run<FSwashFoamRelaxCS>(GB, SM, TEXT("Relax"), P, int32(L.Grid), int32(L.Grid), 8);
			Swap(A, B);
		}
		if (!bSeparate)
		{
			return A;
		}
		FSwashFoamBakeParameters* P = NewParams(GB, L);
		P->DiscsIn = GB.CreateSRV(A);
		P->DiscsOut = GB.CreateUAV(B);
		Run<FSwashFoamSeparateCS>(GB, SM, TEXT("Separate"), P, int32(L.Grid), int32(L.Grid), 8);
		return B;
	}

	/** Histogram of Raw.w (over solid texels only for the raft) and its smoothed cumulative distribution. */
	static FRDGBufferRef Rank(FRDGBuilder& GB, FGlobalShaderMap* SM, const FLayer& L, FRDGTextureRef Raw)
	{
		FRDGBufferRef BinBuf = GB.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Bins), TEXT("SwashFoamBake.Bins"));
		FRDGBufferRef CdfBuf = GB.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(float), Bins + 1), TEXT("SwashFoamBake.Cdf"));
		FRDGBufferUAVRef BinUAV = GB.CreateUAV(BinBuf);
		AddClearUAVPass(GB, BinUAV, 0u);
		{
			FSwashFoamBakeParameters* P = NewParams(GB, L);
			P->RawTex = GB.CreateSRV(FRDGTextureSRVDesc::Create(Raw));
			P->Bins = BinUAV;
			Run<FSwashFoamHistogramCS>(GB, SM, TEXT("Histogram"), P, int32(L.Size), int32(L.Size), 8);
		}
		{
			FSwashFoamBakeParameters* P = NewParams(GB, L);
			P->Bins = BinUAV;
			P->CdfOut = GB.CreateUAV(CdfBuf);
			Run<FSwashFoamCumulateCS>(GB, SM, TEXT("Cumulate"), P, 1, 1, 1);
		}
		return CdfBuf;
	}

	struct FReadback
	{
		TUniquePtr<FRHIGPUTextureReadback> Readback;
		int32 Width = 0;
		int32 Height = 0;
		FSwashFoamBakeImage* Target = nullptr;
	};

	static void Enqueue(FRDGBuilder& GB, TArray<FReadback>& Readbacks, FRDGTextureRef Tex, int32 W, int32 H, FSwashFoamBakeImage* Target)
	{
		FReadback& R = Readbacks.AddDefaulted_GetRef();
		R.Readback = MakeUnique<FRHIGPUTextureReadback>(TEXT("SwashFoamBake.Readback"));
		R.Width = W;
		R.Height = H;
		R.Target = Target;
		AddEnqueueCopyPass(GB, R.Readback.Get(), Tex);
	}

	/** Runs one stage as its own graph and GPU submission, then copies its results out (render thread). */
	static bool Finish(FRHICommandListImmediate& RHICmdList, FRDGBuilder& GB, TArray<FReadback>& Readbacks)
	{
		GB.Execute();
		RHICmdList.SubmitAndBlockUntilGPUIdle();
		bool bOk = true;
		for (FReadback& R : Readbacks)
		{
			const double Start = FPlatformTime::Seconds();
			while (!R.Readback->IsReady() && FPlatformTime::Seconds() - Start < 30.0)
			{
				FPlatformProcess::Sleep(0.001f);
			}
			if (!R.Readback->IsReady())
			{
				bOk = false;
				continue;
			}
			int32 RowPitch = 0;
			const FLinearColor* Src = static_cast<const FLinearColor*>(R.Readback->Lock(RowPitch));
			if (!Src)
			{
				bOk = false;
				continue;
			}
			R.Target->Width = R.Width;
			R.Target->Height = R.Height;
			R.Target->Pixels.SetNumUninitialized(R.Width * R.Height);
			for (int32 Y = 0; Y < R.Height; ++Y)
			{
				FMemory::Memcpy(&R.Target->Pixels[Y * R.Width], Src + int64(Y) * RowPitch, R.Width * sizeof(FLinearColor));
			}
			R.Readback->Unlock();
		}
		return bOk;
	}
}

bool SwashBakeFoamTextures(int32 Size, uint32 Salt, FSwashFoamBakeResult& Out)
{
	using namespace SwashFoamBake;
	check(IsInGameThread());
	Size = (Size >= 2048) ? 2048 : 1024;

	// Layer settings from foamTextures.ts.
	// Cells of 6.5 mm, bubbles of 3.4 to 8.6 mm (mean 5.3), about 22 000 per square metre.
	const FLayer Raft = { 120u, uint32(Size), Salt, RaftTile, 0.26f, 0.66f, 1.7f, 0.95f, 0.80f, 0.15f, 0.4f, 1.6f, 0.0f, 8.0f, 0.0f, 1.0f };
	// Cells of 2.7 cm, bubbles of 9 to 33 mm, median about 18. Many candidates; the shader shows a subset per tile.
	const FLayer Dome = { 52u, 1024u, Salt + 1u, DomeTile, 0.16f, 0.62f, 1.3f, 0.9f, 1.0f, 0.35f, 0.5f, 1.2f, 0.4f, 9.0f, 0.0f, 0.0f };
	// Cells of 13 cm, holes of 5 to 38 cm. Groups of holes open together over stretches of about 80 cm.
	const FLayer Lace = { 48u, uint32(Size), Salt + 2u, LaceTile, 0.20f, 1.45f, 2.2f, 1.0f, 0.97f, 0.1f, 0.3f, 1.2f, 0.4f, 8.0f, 12.0f, 0.0f };

	TSharedRef<bool> bOk = MakeShared<bool>(true);
	FSwashFoamBakeResult* Result = &Out;

	// Raft of small bubbles, and the response table that averages it.
	ENQUEUE_RENDER_COMMAND(SwashFoamBakeRaft)([Raft, Result, bOk](FRHICommandListImmediate& RHICmdList)
	{
		FGlobalShaderMap* SM = GetGlobalShaderMap(GMaxRHIFeatureLevel);
		FRDGBuilder GB(RHICmdList, RDG_EVENT_NAME("SwashFoamBake.Raft"));
		TArray<FReadback> Readbacks;
		const int32 N = int32(Raft.Size);

		FRDGBufferRef Discs = Pack(GB, SM, Raft, 24, false);
		FRDGTextureRef Raw = NewTexture(GB, N, N, TEXT("SwashFoamBake.Raft.Raw"));
		{
			FSwashFoamBakeParameters* P = NewParams(GB, Raft);
			P->DiscsIn = GB.CreateSRV(Discs);
			P->RawOut = GB.CreateUAV(Raw);
			Run<FSwashFoamRasterRaftCS>(GB, SM, TEXT("RasterRaft"), P, N, N, 8);
		}
		FRDGBufferRef Cdf = Rank(GB, SM, Raft, Raw);
		FRDGTextureRef Final = NewTexture(GB, N, N, TEXT("SwashFoamBake.Raft"));
		{
			FSwashFoamBakeParameters* P = NewParams(GB, Raft);
			P->RawTex = GB.CreateSRV(FRDGTextureSRVDesc::Create(Raw));
			P->Cdf = GB.CreateSRV(Cdf);
			P->DstOut = GB.CreateUAV(Final);
			Run<FSwashFoamFinishRaftCS>(GB, SM, TEXT("FinishRaft"), P, N, N, 8);
		}
		FRDGBufferRef Curve = GB.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), 64 * 64), TEXT("SwashFoamBake.Curve"));
		{
			FSwashFoamBakeParameters* P = NewParams(GB, Raft);
			P->RawTex = GB.CreateSRV(FRDGTextureSRVDesc::Create(Final));
			P->CurveOut = GB.CreateUAV(Curve);
			Run<FSwashFoamRespondCS>(GB, SM, TEXT("Respond"), P, 64, 64, 8);
		}
		FRDGTextureRef Response = NewTexture(GB, ResponseW, ResponseH, TEXT("SwashFoamBake.Response"));
		{
			FSwashFoamBakeParameters* P = NewParams(GB, Raft);
			P->Curve = GB.CreateSRV(Curve);
			P->DstOut = GB.CreateUAV(Response);
			Run<FSwashFoamRespondTableCS>(GB, SM, TEXT("RespondTable"), P, ResponseW, ResponseH, 4);
		}
		Enqueue(GB, Readbacks, Final, N, N, &Result->Raft);
		Enqueue(GB, Readbacks, Response, ResponseW, ResponseH, &Result->Response);
		*bOk &= Finish(RHICmdList, GB, Readbacks);
	});

	// Sparse large bubbles.
	ENQUEUE_RENDER_COMMAND(SwashFoamBakeDome)([Dome, Result, bOk](FRHICommandListImmediate& RHICmdList)
	{
		FGlobalShaderMap* SM = GetGlobalShaderMap(GMaxRHIFeatureLevel);
		FRDGBuilder GB(RHICmdList, RDG_EVENT_NAME("SwashFoamBake.Dome"));
		TArray<FReadback> Readbacks;
		const int32 N = int32(Dome.Size);

		FRDGBufferRef Discs = Pack(GB, SM, Dome, 60, true);
		FRDGTextureRef Final = NewTexture(GB, N, N, TEXT("SwashFoamBake.Dome"));
		{
			FSwashFoamBakeParameters* P = NewParams(GB, Dome);
			P->DiscsIn = GB.CreateSRV(Discs);
			P->DstOut = GB.CreateUAV(Final);
			Run<FSwashFoamRasterDomeCS>(GB, SM, TEXT("RasterDome"), P, N, N, 8);
		}
		Enqueue(GB, Readbacks, Final, N, N, &Result->Dome);
		*bOk &= Finish(RHICmdList, GB, Readbacks);
	});

	// Lace: the network of holes, ranked to a Gaussian and steepened towards the run-up.
	ENQUEUE_RENDER_COMMAND(SwashFoamBakeLace)([Lace, Result, bOk](FRHICommandListImmediate& RHICmdList)
	{
		FGlobalShaderMap* SM = GetGlobalShaderMap(GMaxRHIFeatureLevel);
		FRDGBuilder GB(RHICmdList, RDG_EVENT_NAME("SwashFoamBake.Lace"));
		TArray<FReadback> Readbacks;
		const int32 N = int32(Lace.Size);

		FRDGBufferRef Discs = Pack(GB, SM, Lace, 60, false);
		FRDGTextureRef Raw = NewTexture(GB, N, N, TEXT("SwashFoamBake.Lace.Raw"));
		{
			FSwashFoamBakeParameters* P = NewParams(GB, Lace);
			P->DiscsIn = GB.CreateSRV(Discs);
			P->RawOut = GB.CreateUAV(Raw);
			Run<FSwashFoamRasterLaceCS>(GB, SM, TEXT("RasterLace"), P, N, N, 8);
		}
		FRDGBufferRef Cdf = Rank(GB, SM, Lace, Raw);
		FRDGTextureRef Ranked = NewTexture(GB, N, N, TEXT("SwashFoamBake.Lace.Ranked"));
		{
			FSwashFoamBakeParameters* P = NewParams(GB, Lace);
			P->RawTex = GB.CreateSRV(FRDGTextureSRVDesc::Create(Raw));
			P->Cdf = GB.CreateSRV(Cdf);
			P->RawOut = GB.CreateUAV(Ranked);
			Run<FSwashFoamRankLaceCS>(GB, SM, TEXT("RankLace"), P, N, N, 8);
		}
		FRDGTextureRef Final = NewTexture(GB, N, N, TEXT("SwashFoamBake.Lace"));
		{
			FSwashFoamBakeParameters* P = NewParams(GB, Lace);
			P->RawTex = GB.CreateSRV(FRDGTextureSRVDesc::Create(Ranked));
			P->DstOut = GB.CreateUAV(Final);
			Run<FSwashFoamFinishLaceCS>(GB, SM, TEXT("FinishLace"), P, N, N, 8);
		}
		Enqueue(GB, Readbacks, Final, N, N, &Result->Lace);
		*bOk &= Finish(RHICmdList, GB, Readbacks);
	});

	FlushRenderingCommands();
	return *bOk
		&& Out.Raft.Pixels.Num() > 0 && Out.Response.Pixels.Num() > 0
		&& Out.Dome.Pixels.Num() > 0 && Out.Lace.Pixels.Num() > 0;
}

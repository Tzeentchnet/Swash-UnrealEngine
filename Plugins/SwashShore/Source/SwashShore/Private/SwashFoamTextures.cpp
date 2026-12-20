#include "SwashFoamTextures.h"

#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Misc/App.h"
#include "SwashFoamBake.h"
#include "TextureResource.h"

namespace SwashFoamTextures
{
	/**
	 * A transient, never-streamed texture holding one baked layer and its full mip chain. Mips are a
	 * box filter, which suits these linear quantities (upstream's `mip` kernel). As UTexture2D::CreateTransient,
	 * with every mip allocated.
	 */
	static UTexture2D* CreateTexture(const FSwashFoamBakeImage& Image, const TCHAR* Name, bool bUnorm8, bool bMips)
	{
		if (Image.Width <= 0 || Image.Height <= 0 || Image.Pixels.Num() != Image.Width * Image.Height)
		{
			return nullptr;
		}

		const EPixelFormat Format = bUnorm8 ? PF_B8G8R8A8 : PF_FloatRGBA;
		UTexture2D* Tex = NewObject<UTexture2D>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UTexture2D::StaticClass(), FName(Name)), RF_Transient);
		Tex->SetPlatformData(new FTexturePlatformData());
		FTexturePlatformData* Data = Tex->GetPlatformData();
		Data->SizeX = Image.Width;
		Data->SizeY = Image.Height;
		Data->SetNumSlices(1);
		Data->PixelFormat = Format;
		Tex->bNotOfflineProcessed = true;

		TArray<FLinearColor> Level = Image.Pixels;
		int32 W = Image.Width;
		int32 H = Image.Height;
		for (;;)
		{
			FTexture2DMipMap* Mip = new FTexture2DMipMap(W, H, 1);
			Data->Mips.Add(Mip);
			Mip->BulkData.Lock(LOCK_READ_WRITE);
			if (bUnorm8)
			{
				FColor* Dst = reinterpret_cast<FColor*>(Mip->BulkData.Realloc(int64(W) * H * sizeof(FColor)));
				for (int32 I = 0; I < W * H; ++I)
				{
					Dst[I] = Level[I].QuantizeRound(); // linear, no sRGB
				}
			}
			else
			{
				FFloat16Color* Dst = reinterpret_cast<FFloat16Color*>(Mip->BulkData.Realloc(int64(W) * H * sizeof(FFloat16Color)));
				for (int32 I = 0; I < W * H; ++I)
				{
					Dst[I] = FFloat16Color(Level[I]);
				}
			}
			Mip->BulkData.Unlock();

			if (!bMips || (W == 1 && H == 1))
			{
				break;
			}
			const int32 NW = FMath::Max(W / 2, 1);
			const int32 NH = FMath::Max(H / 2, 1);
			TArray<FLinearColor> Next;
			Next.SetNumUninitialized(NW * NH);
			for (int32 Y = 0; Y < NH; ++Y)
			{
				const int32 Y0 = FMath::Min(2 * Y, H - 1), Y1 = FMath::Min(2 * Y + 1, H - 1);
				for (int32 X = 0; X < NW; ++X)
				{
					const int32 X0 = FMath::Min(2 * X, W - 1), X1 = FMath::Min(2 * X + 1, W - 1);
					Next[Y * NW + X] = (Level[Y0 * W + X0] + Level[Y0 * W + X1] + Level[Y1 * W + X0] + Level[Y1 * W + X1]) * 0.25f;
				}
			}
			Level = MoveTemp(Next);
			W = NW;
			H = NH;
		}

		Tex->SRGB = false;
		Tex->NeverStream = true;
		Tex->LODGroup = TEXTUREGROUP_World;
		Tex->AddressX = bMips ? TA_Wrap : TA_Clamp;
		Tex->AddressY = bMips ? TA_Wrap : TA_Clamp;
		Tex->Filter = bMips ? TF_Default : TF_Bilinear; // default = the world group's anisotropic trilinear filter
		Tex->UpdateResource();
		return Tex;
	}
}

USwashFoamTextureSubsystem* USwashFoamTextureSubsystem::Get()
{
	return GEngine ? GEngine->GetEngineSubsystem<USwashFoamTextureSubsystem>() : nullptr;
}

bool USwashFoamTextureSubsystem::EnsureBaked()
{
	if (bAttempted)
	{
		return bBaked;
	}
	bAttempted = true;
	if (!FApp::CanEverRender())
	{
		return false;
	}

	const double Start = FPlatformTime::Seconds();
	FSwashFoamBakeResult Baked;
	if (!SwashBakeFoamTextures(2048, 1u, Baked))
	{
		UE_LOG(LogTemp, Error, TEXT("SwashShore: foam texture bake failed; foam renders without its baked look."));
		return false;
	}
	const double GpuDone = FPlatformTime::Seconds();

	Lace = SwashFoamTextures::CreateTexture(Baked.Lace, TEXT("SwashFoamLace"), false, true);
	Raft = SwashFoamTextures::CreateTexture(Baked.Raft, TEXT("SwashFoamRaft"), true, true);
	Dome = SwashFoamTextures::CreateTexture(Baked.Dome, TEXT("SwashFoamDome"), false, true);
	Response = SwashFoamTextures::CreateTexture(Baked.Response, TEXT("SwashFoamResponse"), false, false);
	bBaked = Lace && Raft && Dome && Response;

	// Sanity read-out: the lace is a Gaussian rank (mean ~0, deviation ~1); the response is a set of shares.
	double Sum = 0.0, Sum2 = 0.0;
	for (const FLinearColor& C : Baked.Lace.Pixels)
	{
		Sum += C.R;
		Sum2 += double(C.R) * C.R;
	}
	const double N = FMath::Max(1, Baked.Lace.Pixels.Num());
	const FLinearColor Thick = Baked.Response.Pixels.IsValidIndex(48) ? Baked.Response.Pixels[48] : FLinearColor::Black;
	UE_LOG(LogTemp, Display, TEXT("SwashShore: foam textures baked in %.2fs (GPU %.2fs). LaceMean=%.3f LaceStd=%.3f ResponseT2.4=(white %.3f film %.3f pit %.3f dim %.3f)"),
		FPlatformTime::Seconds() - Start, GpuDone - Start, Sum / N, FMath::Sqrt(FMath::Max(Sum2 / N - FMath::Square(Sum / N), 0.0)),
		Thick.R, Thick.G, Thick.B, Thick.A);
	return bBaked;
}

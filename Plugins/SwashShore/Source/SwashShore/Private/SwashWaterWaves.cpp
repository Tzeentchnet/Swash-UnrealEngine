#include "SwashWaterWaves.h"
#include "Misc/Crc.h"

namespace SwashSwellMath
{
	static constexpr float Gravity = 9.81f;
	static constexpr int32 SwellCount = SwashSwellCount;
	static constexpr int32 SwellHarmonics = 6;
	static constexpr float SwellPeakQ = 0.15f;
	static constexpr float MaxAngleLimitRad = PI * 0.25f;

	static float SolveWavenumber(float Omega, float Depth)
	{
		float Deep = (Omega * Omega) / Gravity;
		float K = Deep / FMath::Sqrt(FMath::Tanh(FMath::Max(Deep * Depth, 1e-6f)));
		for (int32 Iter = 0; Iter < 6; ++Iter)
		{
			float T = FMath::Tanh(K * Depth);
			float F = Gravity * K * T - Omega * Omega;
			float Df = Gravity * (T + K * Depth * (1.0f - T * T));
			K -= F / FMath::Max(Df, 1e-6f);
		}
		return FMath::Max(K, 1e-4f);
	}

	static float Jonswap(float FreqRatio, float Gamma)
	{
		if (FreqRatio <= 0.0f)
		{
			return 0.0f;
		}
		float Sigma = (FreqRatio <= 1.0f) ? 0.07f : 0.09f;
		return FMath::Pow(FreqRatio, -5.0f)
			* FMath::Exp(-1.25f * FMath::Pow(FreqRatio, -4.0f))
			* FMath::Pow(Gamma, FMath::Exp(-FMath::Square(FreqRatio - 1.0f) / (2.0f * Sigma * Sigma)));
	}

	static void ComputeEqualEnergyFrequencies(float Gamma, int32 Count, float BandLo, float BandHi, TArray<float>& OutFreqs)
	{
		constexpr int32 N = 400;
		float Step = (BandHi - BandLo) / float(N);
		TArray<double> Cdf;
		Cdf.SetNumZeroed(N + 1);
		for (int32 i = 1; i <= N; ++i)
		{
			double f0 = Jonswap(BandLo + float(i - 1) * Step, Gamma);
			double f1 = Jonswap(BandLo + float(i) * Step, Gamma);
			Cdf[i] = Cdf[i - 1] + 0.5 * (f0 + f1) * Step;
		}

		OutFreqs.Reset(Count);
		int32 Cursor = 1;
		for (int32 j = 0; j < Count; ++j)
		{
			double Target = ((double(j) + 0.5) / double(Count)) * Cdf[N];
			while (Cursor < N && Cdf[Cursor] < Target)
			{
				++Cursor;
			}
			double Denom = FMath::Max(Cdf[Cursor] - Cdf[Cursor - 1], 1e-12);
			double T = (Target - Cdf[Cursor - 1]) / Denom;
			OutFreqs.Add(BandLo + Step * (float(Cursor - 1) + float(T)));
		}
	}

	static float SpreadQuantile(float S, float U)
	{
		constexpr int32 N = 360;
		TArray<double> Cdf;
		Cdf.SetNumZeroed(N + 1);
		auto Density = [S](int32 i) -> double
		{
			double Theta = -PI + (2.0 * PI * double(i)) / double(N);
			return FMath::Pow(FMath::Abs(FMath::Cos(0.5 * Theta)), 2.0 * double(S));
		};
		for (int32 i = 1; i <= N; ++i)
		{
			Cdf[i] = Cdf[i - 1] + 0.5 * (Density(i - 1) + Density(i));
		}
		double Target = double(U) * Cdf[N];
		int32 i = 1;
		while (i < N && Cdf[i] < Target)
		{
			++i;
		}
		double Denom = FMath::Max(Cdf[i] - Cdf[i - 1], 1e-12);
		double T = (Target - Cdf[i - 1]) / Denom;
		return float(-PI + (2.0 * PI / double(N)) * (double(i - 1) + T));
	}
}

USwashWaterWaves::USwashWaterWaves()
{
}

void USwashWaterWaves::BuildSwellComponents(TArray<FSwashSwellComponent>& OutComponents) const
{
	OutComponents.Reset(SwashSwellMath::SwellCount);

	const float Hs = FMath::Max(SwellSettings.SignificantHeightMeters, 0.0f);
	const float Period = FMath::Max(SwellSettings.PeriodSeconds, 1.0f);
	const float Depth = FMath::Max(SwellSettings.ShelfDepthMeters, 0.5f);
	const float Regular = FMath::Clamp(SwellSettings.Regularity, 0.05f, 1.0f);
	const float DirRad = FMath::DegreesToRadians(SwellSettings.DirectionDegrees);
	const float CrossRad = FMath::DegreesToRadians(SwellSettings.CrossingDegrees);

	// Total RMS variance: m0 = (Hs / 4)^2 => sum(0.5 * A_i^2) = m0
	const float TotalStd = Hs * 0.25f;
	const float GroundAmp = FMath::Sqrt(2.0f * Regular) * TotalStd;
	const float YoungEnergy = (1.0f - Regular) * TotalStd * TotalStd;

	const float SideBlend = 0.05f;
	const float SignSide = (DirRad >= 0.0f) ? 1.0f : -1.0f;
	const float SmoothSide = SignSide * FMath::SmoothStep(0.0f, SideBlend, FMath::Abs(DirRad));
	const float GroundAngle = FMath::Clamp(DirRad + SmoothSide * (1.0f - Regular) * CrossRad, -SwashSwellMath::MaxAngleLimitRad, SwashSwellMath::MaxAngleLimitRad);
	const float YoungMeanAngle = DirRad - SmoothSide * Regular * CrossRad;

	// Component 0: Primary long-crested groundswell
	{
		float Omega0 = (2.0f * PI) / Period;
		float K0 = SwashSwellMath::SolveWavenumber(Omega0, Depth);
		float C0 = Omega0 / K0;
		float DirX = FMath::Cos(GroundAngle);
		float DirY = FMath::Sin(GroundAngle);

		FSwashSwellComponent Comp;
		Comp.Wave = FVector4f(K0 * DirX, K0 * DirY, Omega0, 0.0f);
		Comp.Amp = FVector4f(GroundAmp, C0 / Depth, DirX, DirY);
		OutComponents.Add(Comp);
	}

	// Components 1..11: Crossing younger JONSWAP swell with Mitsuyasu directional spreading
	constexpr int32 YoungCount = SwashSwellMath::SwellCount - 1;
	TArray<float> FreqRatios;
	SwashSwellMath::ComputeEqualEnergyFrequencies(SwellSettings.Peakedness, YoungCount, 0.85f, 1.25f, FreqRatios);

	const float YoungPeakOmega = ((2.0f * PI) / Period) * SwellSettings.YoungPeakRatio;
	const float YoungAmpEach = FMath::Sqrt(2.0f * (YoungEnergy / float(YoungCount)));
	const float Golden = 0.61803398875f;

	for (int32 idx = 0; idx < YoungCount; ++idx)
	{
		float F = FreqRatios[idx];
		float Omega = YoungPeakOmega * F;
		float K = SwashSwellMath::SolveWavenumber(Omega, Depth);
		float C = Omega / K;

		float S = SwellSettings.Spreading * ((F <= 1.0f) ? FMath::Pow(F, 5.0f) : FMath::Pow(F, -2.5f));
		float U = FMath::Frac((float(idx) + 0.5f) * Golden);
		float DeltaTheta = SwashSwellMath::SpreadQuantile(FMath::Max(S, 1.0f), U);
		float Angle = FMath::Clamp(YoungMeanAngle + DeltaTheta * 0.55f, -SwashSwellMath::MaxAngleLimitRad, SwashSwellMath::MaxAngleLimitRad);

		float DirX = FMath::Cos(Angle);
		float DirY = FMath::Sin(Angle);
		float Phase0 = FMath::Frac(float(idx + 1) * 0.381966f) * (2.0f * PI) - PI;

		FSwashSwellComponent Comp;
		Comp.Wave = FVector4f(K * DirX, K * DirY, Omega, Phase0);
		Comp.Amp = FVector4f(YoungAmpEach, C / Depth, DirX, DirY);
		OutComponents.Add(Comp);
	}
}

void USwashWaterWaves::EnsureCacheValid() const
{
	uint32 Hash = FCrc::MemCrc32(&SwellSettings, sizeof(FSwashSwellSettings));
	if (Hash != CachedHash || CachedComponents.Num() != SwashSwellMath::SwellCount)
	{
		BuildSwellComponents(CachedComponents);
		CachedHash = Hash;
	}
}

const TArray<FSwashSwellComponent>& USwashWaterWaves::GetSwellComponents() const
{
	EnsureCacheValid();
	return CachedComponents;
}

float USwashWaterWaves::EvaluateCnoidalHeightAt(const FVector2D& WorldMeters, double TimeSeconds) const
{
	EnsureCacheValid();
	if (SwellGain <= 1e-5f || CachedComponents.Num() == 0)
	{
		return 0.0f;
	}

	const FVector4f& W0 = CachedComponents[0].Wave;
	float Phase0 = W0.X * float(WorldMeters.X) + W0.Y * float(WorldMeters.Y) + W0.W - float(FMath::Fmod(W0.Z * TimeSeconds, UE_TWO_PI));

	float SumC = 0.0f;
	float SumS = 0.0f;
	for (const FSwashSwellComponent& Comp : CachedComponents)
	{
		float Phase = Comp.Wave.X * float(WorldMeters.X) + Comp.Wave.Y * float(WorldMeters.Y) + Comp.Wave.W - float(FMath::Fmod(Comp.Wave.Z * TimeSeconds, UE_TWO_PI));
		float Rel = Phase - Phase0;
		float Amp = Comp.Amp.X * SwellGain;
		SumC += Amp * FMath::Cos(Rel);
		SumS += Amp * FMath::Sin(Rel);
	}

	float LocalAmp = FMath::Sqrt(SumC * SumC + SumS * SumS);
	if (LocalAmp < 1e-6f)
	{
		return 0.0f;
	}

	float LocalPhase = Phase0 + FMath::Atan2(SumS, SumC);
	float K0 = FMath::Max(FMath::Sqrt(W0.X * W0.X + W0.Y * W0.Y), 0.05f);
	float L = (2.0f * PI) / K0;
	float D = FMath::Max(SwellSettings.ShelfDepthMeters, 0.25f);
	float U = (2.0f * LocalAmp * L * L) / (D * D * D);
	float T = FMath::Clamp((U - 10.0f) / 30.0f, 0.0f, 1.0f);
	float Blend = T * T * (3.0f - 2.0f * T);
	float Q = FMath::Min((U / 210.0f) * (1.0f - Blend) + FMath::Exp((-2.0f * PI * PI) / FMath::Sqrt(3.0f * FMath::Max(U, 1e-4f))) * Blend, SwashSwellMath::SwellPeakQ);

	float Weights[SwashSwellMath::SwellHarmonics];
	float OddSum = 0.0f;
	float QPow = 1.0f;
	float Q2 = Q * Q;
	for (int32 n = 1; n <= SwashSwellMath::SwellHarmonics; ++n)
	{
		float Q2n = FMath::Pow(FMath::Max(Q, 1e-6f), 2.0f * float(n));
		float W = (float(n) * QPow * (1.0f - Q2)) / FMath::Max(1.0f - Q2n, 1e-5f);
		Weights[n - 1] = W;
		if ((n & 1) == 1)
		{
			OddSum += W;
		}
		QPow *= Q;
	}

	float Eta = 0.0f;
	float InvOdd = 1.0f / FMath::Max(OddSum, 1e-5f);
	for (int32 n = 1; n <= SwashSwellMath::SwellHarmonics; ++n)
	{
		Eta += (Weights[n - 1] * InvOdd) * FMath::Cos(float(n) * LocalPhase);
	}

	return LocalAmp * Eta;
}

float USwashWaterWaves::GetMaxWaveHeight() const
{
	if (const USwashWaterWaves* Source = Driver.Get())
	{
		return Source->GetMaxWaveHeight();
	}
	return SwellSettings.SignificantHeightMeters * 100.0f * 0.75f * SwellGain;
}

float USwashWaterWaves::GetSimpleWaveHeightAtPosition(const FVector& InPosition, float InWaterDepth, float InTime) const
{
	if (const USwashWaterWaves* Source = Driver.Get())
	{
		return Source->GetSimpleWaveHeightAtPosition(InPosition, InWaterDepth, InTime);
	}
	return EvaluateCnoidalHeightAt(FVector2D(InPosition.X * 0.01f, InPosition.Y * 0.01f), SimulationTime.Get(double(InTime))) * 100.0f;
}

float USwashWaterWaves::GetWaveHeightAtPosition(const FVector& InPosition, float InWaterDepth, float InTime, FVector& OutNormal) const
{
	if (const USwashWaterWaves* Source = Driver.Get())
	{
		return Source->GetWaveHeightAtPosition(InPosition, InWaterDepth, InTime, OutNormal);
	}
	FVector2D PosM(InPosition.X * 0.01f, InPosition.Y * 0.01f);
	float Hc = EvaluateCnoidalHeightAt(PosM, SimulationTime.Get(double(InTime)));
	constexpr float EpsM = 0.25f;
	float Hx = EvaluateCnoidalHeightAt(PosM + FVector2D(EpsM, 0.0f), SimulationTime.Get(double(InTime)));
	float Hy = EvaluateCnoidalHeightAt(PosM + FVector2D(0.0f, EpsM), SimulationTime.Get(double(InTime)));
	OutNormal = FVector(-(Hx - Hc) / EpsM, -(Hy - Hc) / EpsM, 1.0f).GetSafeNormal();
	return Hc * 100.0f;
}

float USwashWaterWaves::GetWaveAttenuationFactor(const FVector& InPosition, float InWaterDepth, float InTargetWaveMaskDepth) const
{
	return FMath::Clamp(InWaterDepth / FMath::Max(InTargetWaveMaskDepth, 10.0f), 0.0f, 1.0f);
}

#if WITH_EDITOR
void USwashWaterWaves::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	CachedHash = 0;
	OnUpdateWavesData.Broadcast(this, PropertyChangedEvent.ChangeType);
}
#endif

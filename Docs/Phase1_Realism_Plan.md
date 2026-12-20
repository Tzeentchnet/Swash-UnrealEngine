# Phase 1 Realism Plan: Water Optics, Advected Foam, Calm Coastal FFT & Golden-Hour Lighting

## 1. Root-Cause Findings (`Docs/Screenshots/01..05.png` vs. `Zicore/swash` Reference)

Comparing the current UnrealShore captures against the original `Zicore/swash` reference identified four primary Phase 1 visual gaps in the water, foam, FFT, and lighting pipeline:

1. **Opaque Black Water (`M_SwashOcean` missing `Opacity` connection)**
   - `M_SwashOcean` uses `MSM_SingleLayerWater` with `BaseColor = (0,0,0)` on clear water, but `EdData->Opacity` was left unconnected.
   - In UE5 `SingleLayerWater`, `Opacity` defaults to `1.0`, blending 100% toward the opaque surface BRDF (black `BaseColor`) instead of the volumetric water BSDF. Combined with overly strong absorption (`0.0135, 0.0036, 0.0024`), high `Specular` (`0.55`), and `dryDropZ` plunging `16 cm` at dry boundaries, even shallow swash rendered opaque black with no seabed visibility.

2. **Static "Giraffe-Spot" Voronoi Foam (Unused `DriftOutTex`)**
   - `CS_SurfFoam` (`SwashSurfFoam.usf`) already computes dual-phase flow-advected coordinates in `DriftOutTex` (`PF_A32B32G32R32F`), and `ASwashShoreSimulationActor` already pushes `DriftMix` into `MPC_SwashShore`.
   - However, `FSwashSimulationRenderer` never copied `DriftRDG[1]` to a RenderTarget, so `M_SwashOcean` evaluated static two-scale Voronoi borders in stationary world space—producing uniform polygon cutouts instead of feathery, flow-streaked coastal foam.

3. **Distant Specular Sparkle, Stormy Chop & Mid-Ocean Seam**
   - `RT_SwashFFTNormal` sampled at mip 0 without camera-distance normal attenuation or roughness growth caused intense distant black-and-white specular aliasing (`05_offshore_fft_seam.png`).
   - `WindSpeed = 8.0 m/s`, `ChoppyScale = 1.1`, and `whitecap = saturate((0.65 - J) * 2.5)` produced rough, whitecapped open-ocean chop instead of calm coastal ripples.
   - The `300m x 300m` `WaterZone` / `WaterBodyOcean` extent created a visible mid-ocean transition to `FarDistanceMesh`.

4. **Flat Front-Lit Sun & Muddy Sky**
   - Sun at `FRotator(-26, -152, 0)` illuminated from behind the camera, flattening relief and missing translucent wave crest backlighting, long cross-beach shadows, and crisp azure coastal sky gradients.

---

## 2. Phase 1 Changes

### A. Export Dual-Phase Drift RenderTarget (`RT_SwashDrift`)
- Add `DriftRT` (`UTextureRenderTarget2D`, `RTF_RGBA32f`, `TA_Clamp`) to `ASwashShoreSimulationActor` (`SwashShoreSimulationActor.h/.cpp`) and `FSwashSimulationFrameInput` (`SwashSimulationRenderer.h`).
- Copy `DriftRDG[1]` (`PF_A32B32G32R32F`) to `Input.DriftRT` in `FSwashSimulationRenderer::EnqueueSimulationStep` (`SwashSimulationRenderer.cpp`).
- Bind `SwashDriftTex` to `TargetOcean` and `BoundMaterialInstances` in `PushMaterialParameters()`.

### B. Shallow-Water Edge & FFT Whitecap Tuning
- **`SwashSurfFoam.usf` (`CS_ComposeSurface`)**:
  - Reduce `dryDropZ` from `(minBed - 0.16f) * 100.0f` to `(minBed - 0.05f) * 100.0f` for a feather-thin shoreline edge.
  - Smoothly blend shallow-tip normals toward `(0, 0, 1)` when `hC < 0.018m`.
- **`SwashFFT.usf` (`CS_FFTFinalize`)**:
  - Tighten Jacobian whitecap threshold from `saturate((0.65f - J) * 2.5f)` to `saturate((0.35f - J) * 1.8f)` to suppress false offshore whitecaps in calm coastal conditions.

### C. `M_SwashOcean` Optics, Advected Foam & Distance Anti-Aliasing
- **Create & wire `RT_SwashDrift`** in `SwashDemoBuilderCommandlet.cpp`.
- **SingleLayerWater Optics**:
  - Add `OutOpacity` output pin (`saturate(foamCov * 0.96f)`) and connect `EdData->Opacity` so clear water is `Opacity = 0` (full volumetric refraction/transmission) and dense foam transitions smoothly to opaque whitewater.
  - Set `Specular = 0.25f` (IOR `1.333`, $F_0 \approx 0.02$) and `PhaseG = 0.65f`.
  - Tune `OutAbsorption = (0.0042, 0.0014, 0.0011)` (+ suspended sand) and `OutScattering = (0.00025, 0.0011, 0.0013)` (+ bubbles/sand) so shallow swash is glass-clear and steeper waves glow coastal emerald-teal.
  - Add soft foam seabed shadowing into `ColorScaleBehindWater` (`OutCaustics`).
- **Dual-Phase Flow-Advected Wispy Foam**:
  - Sample `SwashDriftTex` and cross-fade domain-warped fBM + fine cellular reticulation across `uvA = worldM - driftM.xy` and `uvB = worldM - driftM.zw` using `DriftMix` (`DriftFoam.x`).
- **Multi-Scale FFT Normals & Distance Anti-Aliasing**:
  - Add a second rotated/scaled FFT normal sample (`FFTUV2`) to eliminate offshore tiling.
  - Attenuate FFT normal strength with camera distance (`exp(-camDistM * 0.004f)`), retain subtle micro-ripples in thin swash, and increase water roughness smoothly with distance (`0.022` to `0.16`) to eliminate distant sparkle.

### D. Horizon Seam & Golden-Hour Cross-Lighting
- Expand `WaterZone` and `WaterBodyOcean` extents to `120000 x 120000` cm (`1.2 km x 1.2 km`).
- Tune `SwashBeachDemo` wave/wind defaults (`SignificantHeightMeters = 0.48f`, `PeriodSeconds = 7.7f`, `WindSpeed = 4.2f`, `ChoppyScale = 0.52f`, `FoamGain = 0.85f`).
- Position `DirectionalLight` at `FRotator(-16.0f, -18.0f, 0.0f)` (`Intensity = 10.0f`, `Temperature = 5200.0f`), configure `ASkyAtmosphere` (`MieScatteringScale = 0.0035f`, `MieAnisotropy = 0.78f`), `ASkyLight` (`Intensity = 1.15f`), `AExponentialHeightFog`, and `APostProcessVolume` (`AutoExposureBias = 0.0f`, `BloomIntensity = 0.25f`).

---

## 3. Verification Criteria
1. `UnrealShoreEditor` builds cleanly via `Build.bat` with exit code `0`.
2. `SwashDemoBuilder` commandlet regenerates `RT_SwashDrift`, `M_SwashOcean`, and `SwashBeachDemo.umap` with exit code `0` and zero HLSL/RDG validation errors.
3. All modified and newly generated assets are verified via `git status`.

# UnrealShore (`SwashShore`)

Real-time GPU **ocean, breaking surf, swash, and wet/deformable sand** simulation for **Unreal Engine 5.8**, adapted from [Zicore/swash](https://github.com/Zicore/swash) ([project notes](https://zicore.dev/projects/swash)) and Jerry Tessendorf's [*Simulating Ocean Water* (2004)](https://jtessen.people.clemson.edu/reports/papers_files/coursenotes2004.pdf) to work natively with UE 5.8's **Water** (`AWaterZone`, `AWaterBodyOcean`, `UWaterWaves`) and **Landscape** (`ALandscape`) systems.

---

## Screenshots

| Shoreline Overview Panorama | Breaking Bore & Boulder Swash |
| :---: | :---: |
| ![Shoreline Overview](Docs/Screenshots/01_shoreline_overview.png) | ![Breaking Wave Swash](Docs/Screenshots/02_breaking_wave_swash.png) |

| Receding Swash & Wet Sand Swash Marks | Interactive Dug Sand Channel & Splash |
| :---: | :---: |
| ![Wet Sand & Swash Marks](Docs/Screenshots/03_wet_sand_recede.png) | ![Interactive Sand Channel](Docs/Screenshots/04_interactive_sand_channel.png) |

| Surf-to-Offshore FFT & Cnoidal Swell Horizon |
| :---: |
| ![Offshore FFT & Horizon Seam](Docs/Screenshots/05_offshore_fft_seam.png) |

---

## Key Features & Adaptation Architecture

1. **Shallow-Water Surf & Swash Zone (`SwashWaterSim.usf`)**:
   - Solves 2D non-linear shallow-water equations on a `512x512` GPU grid (default `80m x 80m`, `Dx = 15.625cm`) using Stelling & Duinmeijer (2003) momentum-conserving upwind face depths, Manning bed friction, calm-water viscosity, and groundwater seepage.
   - Couples a 12-component cnoidal groundswell + JONSWAP younger swell relaxation zone along the offshore boundary (`CS_WaterPrepare`, `CS_WaterMomentum`, `CS_WaterContinuity`).
2. **Tessendorf 2004 GPU FFT Wind Waves (`SwashFFT.usf`)**:
   - Synthesizes a tileable `256x256` spectral ocean displacement (`RT_SwashFFTDisp`) and surface normal/Jacobian-folding whitecap map (`RT_SwashFFTNormal`) using Stockham radix-2 GPU IFFT compute passes (`CS_InitSpectrum`, `CS_UpdateSpectrum`, `CS_FFTHorizontal`, `CS_FFTVertical`, `CS_FFTFinalize`).
   - Attenuates smoothly in very shallow surf while blending seamlessly with `AWaterBodyOcean`'s far-distance mesh to the horizon.
3. **Breaking Bore Foam, Splash & Rock Wetline (`SwashSurfFoam.usf`)**:
   - Detects breaking wave bores via surface-rise celerity vs local gravity wave speed, solid obstacle slams (`SwashSolid` boulders), and advancing swash tips (`CS_SurfFoam`).
   - Advects foam, subsurface bubbles, suspended sediment, and rock wetlines (`Foam.a` climb height) via Catmull-Rom 9-tap sharp advection, rendered in `M_SwashOcean` using UE `MSM_SingleLayerWater` + 2-scale 2D Voronoi cellular seafoam lace (`CS_ComposeSurface`).
4. **Wet Sand, Swash Marks & Deformable Topography (`SwashSandSim.usf`)**:
   - Tracks pore saturation wetness (`Sand.r`), capillary wicking, patchy drainage, stranded swash-mark foam lace (`Sand.g`), infiltration/exfiltration seepage (`Sand.b`), and interactive sand height deltas (`Sand.a`) with moisture-dependent angle-of-repose slumping (`CS_SandUpdate`).
   - Drives `ALandscape` vertex displacement, wet-sand albedo darkening, glossy specular reflections, and underwater caustics in `M_SwashBeachLandscape`.
5. **Native UE 5.8 Water & Landscape Integration (`SwashShore` plugin)**:
   - `USwashWaterWaves` (`UWaterWaves` subclass) exposes the matching 12-component wave spectrum directly to `AWaterBodyOcean` (`TargetOcean->SetWaterWaves(...)`) while avoiding spline interference with `ALandscape` (`bAffectsLandscape = false`).
   - `ASwashShoreSimulationActor` auto-discovers `ALandscapeProxy` and `AWaterBodyOcean` in the level, samples landscape elevations + actors tagged `SwashSolid`, dispatches RDG compute passes via `FSwashSimulationRenderer`, writes live RenderTargets, and updates `MPC_SwashShore`.

---

## Project Layout

```text
UnrealShore/
├── UnrealShore.uproject
├── Config/
│   ├── DefaultEngine.ini
│   ├── DefaultGame.ini
│   └── DefaultInput.ini
├── Content/
│   ├── Maps/SwashBeachDemo.umap
│   └── Swash/
│       ├── MPC_SwashShore.uasset
│       ├── M_SwashOcean.uasset
│       ├── M_SwashBeachLandscape.uasset
│       ├── M_SwashBoulder.uasset
│       ├── SM_GraniteBoulder.uasset
│       └── RT_Swash*.uasset (Surface, Foam, SandState, FFTDisp, FFTNormal)
├── Docs/Screenshots/
│   └── 01_shoreline_overview.png .. 05_offshore_fft_seam.png
├── Plugins/SwashShore/
│   ├── SwashShore.uplugin
│   ├── Shaders/Private/
│   │   ├── SwashCommon.ush
│   │   ├── SwashFFT.usf
│   │   ├── SwashWaterSim.usf
│   │   ├── SwashSurfFoam.usf
│   │   └── SwashSandSim.usf
│   └── Source/
│       ├── SwashShore/         # Runtime simulation actor, RDG renderer, USwashWaterWaves
│       └── SwashShoreEditor/   # SwashDemoBuilderCommandlet
└── Source/
    ├── UnrealShore/
    ├── UnrealShore.Target.cs
    └── UnrealShoreEditor.Target.cs
```

---

## Interactive C++ & Blueprint API (`ASwashShoreSimulationActor`)

- `ModifySandHeight(FVector WorldLocation, float RadiusCm, float DeltaCm)` — Digs trenches (`DeltaCm < 0`) or heaps sand berms (`DeltaCm > 0`) in real time with moisture-dependent repose slumping and landscape WPO updates.
- `AddWaterImpulse(FVector WorldLocation, float RadiusCm, float LiftCm, FVector2D PushVelocityCmPerSec, float RadialSpeedCmPerSec, float FoamAmount)` — Injects splashes, wakes, and breaking impulses directly into the GPU shallow-water and foam buffers.
- `CaptureTerrainAndSolids()` / `ResetSimulation()` / `StepSimulation(float DeltaSeconds)` — Re-samples `ALandscapeProxy` + `SwashSolid` static meshes or steps/resets the GPU state from C++, Blueprint, or Editor Python.
- `SwellSettings` (`FSwashSwellSettings`) & `WindSettings` (`FSwashWindSettings`) — Live-editable wave height, period, azimuth, directional spreading, JONSWAP peakedness, wind speed, fetch, and choppy scale.

---

## Building & Running (Unreal Engine 5.8)

1. **Build `UnrealShoreEditor`** (requires UE 5.8 and MSVC Build Tools):
   ```powershell
   E:\EpicGames\UE_5.8\Engine\Build\BatchFiles\Build.bat UnrealShoreEditor Win64 Development -Project="f:\GitHub\UnrealShore\UnrealShore.uproject" -WaitMutex -FromMsBuild
   ```
2. **Open the Demo Scene in Unreal Editor**:
   Launch `UnrealEditor.exe "f:\GitHub\UnrealShore\UnrealShore.uproject"` and open `/Game/Maps/SwashBeachDemo` (simulations run live in the viewport via `bSimulateInEditor = true` or during PIE).
3. **Regenerate Demo Assets / Map via Commandlet** (optional):
   ```powershell
   E:\EpicGames\UE_5.8\Engine\Binaries\Win64\UnrealEditor-Cmd.exe "f:\GitHub\UnrealShore\UnrealShore.uproject" -run=SwashDemoBuilder -BuildDemo -AllowCommandletRendering -RenderOffscreen -unattended -nop4 -nosplash -NoSound
   ```
   (Note: offline `SceneCapture2D` inside commandlet mode omits `UWaterMeshComponent` / `SingleLayerWater` passes, so full-scene screenshots should be captured in the main Editor viewport loop.)

---

## Credits & References

- Original WebGPU implementation: [Zicore/swash](https://github.com/Zicore/swash) (MIT) and [Swash project writeup](https://zicore.dev/projects/swash)
- Spectral ocean waves: Jerry Tessendorf, [*Simulating Ocean Water* (SIGGRAPH 2004 Course Notes)](https://jtessen.people.clemson.edu/reports/papers_files/coursenotes2004.pdf)
- Wetting-and-drying shallow-water scheme: Stelling & Duinmeijer (2003), momentum-conserving upwind face depths

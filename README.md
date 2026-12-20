# UnrealShore (`SwashShore`)

Real-time GPU **ocean, breaking surf, swash, and wet/deformable sand** simulation for **Unreal Engine 5.8**, adapted from [Zicore/swash](https://github.com/Zicore/swash) ([project notes](https://zicore.dev/projects/swash)) and Jerry Tessendorf's [*Simulating Ocean Water* (2004)](https://jtessen.people.clemson.edu/reports/papers_files/coursenotes2004.pdf) to work natively with UE 5.8's **Water** (`AWaterZone`, `AWaterBodyOcean`, `UWaterWaves`) and **Landscape** (`ALandscape`) systems.

---

## Screenshots

In-game captures (standalone game, 1920×1080), taken with the capture tour described under [Building & Running](#5-offline-simulation-check-and-captures-optional).

| Shoreline Overview Panorama | Breaking Bore & Boulder Swash |
| :---: | :---: |
| ![Shoreline Overview](Docs/Screenshots/01_shoreline_overview.png) | ![Breaking Wave Swash](Docs/Screenshots/02_breaking_wave_swash.png) |

| Receding Swash & Wet Sand Swash Marks | Interactive Dug Sand Channel & Splash |
| :---: | :---: |
| ![Wet Sand & Swash Marks](Docs/Screenshots/03_wet_sand_recede.png) | ![Interactive Sand Channel](Docs/Screenshots/04_interactive_sand_channel.png) |

| Offshore FFT Wind Waves & Cnoidal Swell to the Horizon |
| :---: |
| ![Offshore FFT & Horizon](Docs/Screenshots/05_offshore_fft_horizon.png) |

---

## Key Features & Adaptation Architecture

1. **Shallow-Water Surf & Swash Zone (`SwashWaterSim.usf`)**:
   - Solves 2D non-linear shallow-water equations on a `512x512` GPU grid (default `80m x 80m`, `Dx = 15.625cm`) using Stelling & Duinmeijer (2003) momentum-conserving upwind face depths, Manning bed friction, calm-water viscosity, and groundwater seepage.
   - Couples a 12-component cnoidal groundswell + JONSWAP younger swell relaxation zone along the offshore boundary (`CS_WaterPrepare`, `CS_WaterMomentum`, `CS_WaterContinuity`).
2. **Tessendorf 2004 GPU FFT Wind Waves (`SwashFFT.usf`)**:
   - Synthesizes a tileable `256x256` spectral ocean displacement (`RT_SwashFFTDisp`) and surface normal/Jacobian-folding whitecap map (`RT_SwashFFTNormal`) using Stockham radix-2 GPU IFFT compute passes (`CS_InitSpectrum`, `CS_UpdateSpectrum`, `CS_FFTHorizontal`, `CS_FFTVertical`, `CS_FFTFinalize`).
   - Attenuates smoothly in very shallow surf while blending seamlessly with `AWaterBodyOcean`'s far-distance mesh to the horizon.
3. **Breaking Bore Foam, Splash & Rock Wetline (`SwashSurfFoam.usf`)**:
   - Detects breaking wave bores via surface-rise celerity vs local gravity wave speed, solid obstacle slams (`SwashSolid` boulders), and advancing swash tips (`CS_SurfFoam`). A depth limit (crest height above sea level ≥ ~0.2–0.4 of the still-water depth) keeps the dispersion-free solver from reading steepened offshore swell as breaking.
   - Advects foam, subsurface bubbles, suspended sediment, and rock wetlines (`Foam.a` climb height) via Catmull-Rom 9-tap sharp advection, rendered in `M_SwashOcean` using UE `MSM_SingleLayerWater`.
   - Breaking roller ported from upstream (`CS_FrontCompose`, `CS_RollerSpread`): steep drops are found per ~31 cm block. Each front's speed comes from the shallow-water jump condition, and its strength needs converging flow over wet ground. The roller is spread back over a face whose width follows its height and carried in its own moving frame. On the turning face foam refills within ~50 ms and rides over the backwash with the roller, and `RT_SwashRoller` lets the foam look draw fresh clusters in the roller's frame.
   - Foam look ported from upstream's `foam.wgsl` (`SwashFoamLook.ush`): the foam density is compared against a baked, drift-advected lace, with millimetre-scale bubble rafts, large domes and a sub-pixel response table. These look-up textures are baked on the GPU once per process at level start (`SwashFoamBake.usf`, `USwashFoamTextureSubsystem`, about half a second) instead of being stored as assets.
4. **Spray via Niagara (`SwashSpray.usf`, `NS_SwashSpray`)**:
   - Port of upstream's surf spray (`sim.wgsl` `spray_surf`). Each frame `CS_SprayEmit` samples the surf on a grid that is fine around the viewer and coarse far away. Water driven into `SwashSolid` stones throws tongues of torn sheet, strings and drops up their faces, with low wings along the flanks and mist on hard hits. Breaking rollers spill tongues forward at `sqrt(g · jump)`, with wind-dependent mist.
   - Launches go to a GPU buffer. The GPU Niagara system `NS_SwashSpray` reads it through the `Swash Spray` data interface (`UNiagaraDataInterfaceSwashSpray`): every frame each spawned particle claims one launch or dies. Each particle then flies with drag and wind, sticks to or bounces off stones, and lands on water or sand.
   - `M_SwashSpray` draws drops with the geometric optics of a water ball (`T_SwashDropPhase`: forward glare and a hint of a rainbow), milky water as a diffuse ball, and torn sheets that fray into threads and beads (`T_SwashSprayVeil`). Both textures are baked by the commandlet.
5. **Wet Sand, Swash Marks & Deformable Topography (`SwashSandSim.usf`)**:
   - Tracks pore saturation wetness (`Sand.r`), capillary wicking, patchy drainage, stranded swash-mark foam lace (`Sand.g`), infiltration/exfiltration seepage (`Sand.b`), and interactive sand height deltas (`Sand.a`) with moisture-dependent angle-of-repose slumping (`CS_SandUpdate`).
   - Drives `ALandscape` vertex displacement, wet-sand albedo darkening, glossy specular reflections, and underwater caustics in `M_SwashBeachLandscape`.
6. **Native UE 5.8 Water & Landscape Integration (`SwashShore` plugin)**:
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
│   ├── Maps/SwashSprayDemo.umap   # reef of boulders in the inner surf, for the spray
│   └── Swash/
│       ├── MPC_SwashShore.uasset
│       ├── M_SwashOcean.uasset
│       ├── M_SwashBeachLandscape.uasset
│       ├── M_SwashBoulder.uasset
│       ├── M_SwashSpray.uasset, NS_SwashSpray.uasset, NMS_SwashSprayLaunch/Move.uasset
│       ├── T_SwashDropPhase.uasset, T_SwashSprayVeil.uasset  (baked by the commandlet)
│       ├── SM_GraniteBoulder.uasset
│       ├── T_SwashFoamPlaceholder.uasset  (stand-in until the foam textures are baked at runtime)
│       └── RT_Swash*.uasset (Surface, Foam, Drift, SandState, FFTDisp, FFTNormal, Roller)
├── Docs/
│   ├── Phase1_Realism_Plan.md, Phase2_Foam_Spray_Plan.md, Shore_Simulation_Literature.md
│   └── Screenshots/01_shoreline_overview.png .. 05_offshore_fft_horizon.png
├── Plugins/SwashShore/
│   ├── SwashShore.uplugin
│   ├── Shaders/Private/
│   │   ├── SwashCommon.ush
│   │   ├── SwashFFT.usf
│   │   ├── SwashWaterSim.usf
│   │   ├── SwashSurfFoam.usf
│   │   ├── SwashSandSim.usf
│   │   ├── SwashFoamBake.usf    # GPU bake of the foam look-up textures
│   │   ├── SwashFoamLook.ush    # foam look library (port of upstream foam.wgsl)
│   │   ├── SwashSpray.usf       # spray launches from the surf (port of upstream spray_surf)
│   │   ├── NiagaraDataInterfaceSwashSpray.ush  # spray flight, template of the Niagara data interface
│   │   └── SwashSprayLook.ush   # spray look for M_SwashSpray
│   └── Source/
│       ├── SwashShore/         # Runtime simulation actor, RDG renderer, USwashWaterWaves, foam bake subsystem, spray data interface
│       └── SwashShoreEditor/   # SwashDemoBuilderCommandlet, spray asset builder
└── Source/
    ├── UnrealShore/            # demo game module, incl. the -SwashCaptureTour screenshot tour
    ├── UnrealShore.Target.cs
    └── UnrealShoreEditor.Target.cs
```

---

## Interactive C++ & Blueprint API (`ASwashShoreSimulationActor`)

- `ModifySandHeight(FVector WorldLocation, float RadiusCm, float DeltaCm)` — Digs trenches (`DeltaCm < 0`) or heaps sand berms (`DeltaCm > 0`) in real time with moisture-dependent repose slumping and landscape WPO updates.
- `AddWaterImpulse(FVector WorldLocation, float RadiusCm, float LiftCm, FVector2D PushVelocityCmPerSec, float RadialSpeedCmPerSec, float FoamAmount)` — Injects splashes, wakes, and breaking impulses directly into the GPU shallow-water and foam buffers.
- `CaptureTerrainAndSolids()` / `ResetSimulation()` / `StepSimulation(float DeltaSeconds)` — Re-samples `ALandscapeProxy` + `SwashSolid` static meshes or steps/resets the GPU state from C++, Blueprint, or Editor Python.
- `bSpray`, `SprayGain`, `SpraySystem` — Turn the surf spray on or off, scale how much the surf throws, and choose the Niagara system that draws it (`NS_SwashSpray`; the actor creates its component). `GetSprayStats()` returns the launches read back from the GPU.
- `SwellSettings` (`FSwashSwellSettings`) & `WindSettings` (`FSwashWindSettings`) — Live-editable wave height, period, azimuth, directional spreading, JONSWAP peakedness, wind speed, fetch, and choppy scale.

---

## Building & Running the Demo (Unreal Engine 5.8)

### Prerequisites
- Windows 10/11 x64 and a DirectX 12 (SM6) GPU.
- **Unreal Engine 5.8**, from the Epic Games Launcher or built from source. Below, `<UE_ROOT>` is the engine folder, for example `C:\Program Files\Epic Games\UE_5.8`.
- **Visual Studio 2022** (or its Build Tools) with the *Desktop development with C++* and *Game development with C++* workloads and a Windows 10/11 SDK.
- The engine plugins `Water`, `Landmass`, `EditorScriptingUtilities` and `PythonScriptPlugin` (shipped with the engine and enabled by `UnrealShore.uproject`), and `Niagara` (enabled by the `SwashShore` plugin).

### 1. Get the code
```powershell
git clone https://github.com/Tzeentchnet/Swash-UnrealEngine.git UnrealShore
cd UnrealShore
```
Below, `<PROJECT>` is the full path of `UnrealShore.uproject` in that folder.

### 2. Build the editor target
```powershell
& "<UE_ROOT>\Engine\Build\BatchFiles\Build.bat" UnrealShoreEditor Win64 Development -Project="<PROJECT>" -WaitMutex
```
It should end with `Result: Succeeded`. Alternatively, double-click `UnrealShore.uproject` and accept the prompt to rebuild the missing modules, or right-click it → *Generate Visual Studio project files* and build `UnrealShoreEditor` / `Development Editor` in Visual Studio.

### 3. Run the demo
- **In the editor:** open `UnrealShore.uproject`. `/Game/Maps/SwashBeachDemo` is the startup map. The simulation runs live in the viewport (`bSimulateInEditor`); press **Play** to run it in PIE.
- **As a standalone game window** (no editor UI, the closest to a shipped build):
  ```powershell
  & "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor.exe" "<PROJECT>" -game -windowed -ResX=1600 -ResY=900
  ```
  Fly with **WASD** and the mouse, **E / Q** up and down. The `` ` `` key opens the console; `quit` exits.
- **Spray demo:** add `/Game/Maps/SwashSprayDemo` after `"<PROJECT>"` (or open that map in the editor). Its 13 boulders stand in the inner surf under a bigger swell (Hs 0.85 m, 9 s), with a 7.5 m/s wind and `SprayGain` 4. The bores throw tongues, strings and drops off the rock faces.

On the first simulation step the log shows `SwashShore: foam textures baked in …`: the foam look-up textures are generated on the GPU then (about half a second, once per process).

### 4. Regenerate the demo content (after changing materials or the demo layout)
The materials, `MPC_SwashShore`, render targets, spray textures, the spray Niagara system, landscape, boulders and the map are generated by the `SwashDemoBuilder` commandlet in `SwashShoreEditor`. Edits to the material code in `SwashDemoBuilderCommandlet.cpp` only take effect after this step. Close the editor first; it re-saves the assets.
```powershell
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<PROJECT>" -run=SwashDemoBuilder -BuildDemo -AllowCommandletRendering -RenderOffscreen -unattended -nop4 -nosplash -NoSound
```
Add `-SprayDemo` to build `/Game/Maps/SwashSprayDemo` instead of the beach map; the shared assets are re-saved either way. The log ends with `MaterialCheck M_SwashOcean Errors=0 ShaderMapComplete=1` (and the same for the landscape, boulder and spray materials), `NiagaraCheck NS_SwashSpray Errors=0 Valid=1` and `Success - 0 error(s)`.

### 5. Offline simulation check and captures (optional)
```powershell
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<PROJECT>" -run=SwashDemoBuilder -SkipBuild -CaptureScreenshots -AllowCommandletRendering -RenderOffscreen -unattended -nop4 -nosplash -NoSound
```
- Steps the GPU simulation for 14.5 s without re-saving assets, logs `SimCheck` (max depth, foam, wetness), `SprayCheck` (spray launches per frame) and a `FoamBand` foam/depth profile across the shore, and writes five captures to `Saved/SwashDemoCaptures` (`-OutputDir=<folder>` to change).
- Add `-FoamTimeline` to step 60 s instead and log the share of offshore cells with foam, and with a breaking roller, every second (useful when tuning breaking).
- The captures use `SceneCapture2D`, which lights the `SingleLayerWater` surface differently from the game (some views show the water black). Niagara does not run in the commandlet, so no spray is drawn. The boulders are not found by the line traces of the loaded commandlet world either (`captured terrain and 7 solid actors (0 cells …)`), so there are no stones in this simulation and no rock spray. Judge the look in the editor or the standalone game.

**In-game captures (the README screenshots):** run the standalone game with `-SwashCaptureTour`. It holds a fixed camera at the five demo views, digs the sand channel and splashes it for shot 4, saves each view with `HighResShot` at 1920×1080 (the rendered scene only, no UI or on-screen messages), logs a `SprayCheck` line at each shot and quits after about 46 s:
```powershell
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor.exe" "<PROJECT>" -game -windowed -ResX=1600 -ResY=900 -SwashCaptureTour
```
On `/Game/Maps/SwashSprayDemo` (put the map before `-game`), the tour takes its spray series instead: `spray_01_reef_*` looking out to sea through the reef, `spray_02_flank_*` side-on along it, and `spray_03_overview_*`. The pictures land in `Saved/SwashCaptureTour` (`-SwashCaptureTourDir=<folder>` to change); copy them to `Docs/Screenshots` to update the README. Poses and timing are in `Source/UnrealShore/SwashCaptureTour.cpp`.

### Troubleshooting
- **`Unable to build while Live Coding is active`:** close the editor and any running game, or press `Ctrl+Alt+F11` in the editor to use Live Coding instead.
- **Commandlet crashes with `Assertion failed: GGlobalShaderMap[Platform]`:** `-AllowCommandletRendering -RenderOffscreen` are missing; the commandlet needs the renderer.
- **Map path rewritten to `C:/Program Files/Git/Game/...`:** Git Bash converts arguments starting with `/`. Use PowerShell or `cmd`, or leave the map out (it is the default map).
- **Red "Lumen is enabled, but has no ray tracing data" text:** the project uses Lumen without mesh distance fields. It does not affect the simulation; enable *Generate Mesh Distance Fields* (or hardware ray tracing) in Project Settings → Rendering to remove it.

---

## Credits & References

- Original WebGPU implementation: [Zicore/swash](https://github.com/Zicore/swash) (MIT) and [Swash project writeup](https://zicore.dev/projects/swash)
- Spectral ocean waves: Jerry Tessendorf, [*Simulating Ocean Water* (SIGGRAPH 2004 Course Notes)](https://jtessen.people.clemson.edu/reports/papers_files/coursenotes2004.pdf)
- Wetting-and-drying shallow-water scheme: Stelling & Duinmeijer (2003), momentum-conserving upwind face depths

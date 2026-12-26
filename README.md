# UnrealShore (`SwashShore`)

Real-time GPU **ocean, breaking surf, swash, and wet/deformable sand** simulation for **Unreal Engine 5.8**, adapted from [Zicore/swash](https://github.com/Zicore/swash) ([project notes](https://zicore.dev/projects/swash)) and Jerry Tessendorf's [*Simulating Ocean Water* (2004)](https://jtessen.people.clemson.edu/reports/papers_files/coursenotes2004.pdf) to work natively with UE 5.8's **Water** (`AWaterZone`, `AWaterBodyOcean`, `UWaterWaves`) and **Landscape** (`ALandscape`) systems.

---

## Screenshots

The [in-game capture tour](#5-simulation-checks-and-captures) recorded both demo maps at 1920×1080 in a packaged Win64 Development build of Unreal Engine 5.8.4.

### SwashBeachDemo

![Waves washing around boulders along the sandy shoreline](Docs/Screenshots/01_shoreline_overview.png)

| Breaking wave | Receding swash |
| :---: | :---: |
| ![A wave breaks around a boulder](Docs/Screenshots/02_breaking_wave_swash.png) | ![Retreating foam exposes a band of reflective wet sand](Docs/Screenshots/03_wet_sand_recede.png) |

| Sand channel | Offshore wind waves |
| :---: | :---: |
| ![Swash fills a channel dug during the tour](Docs/Screenshots/04_interactive_sand_channel.png) | ![Wind waves extend from the surf to the horizon](Docs/Screenshots/05_offshore_fft_horizon.png) |

### SwashSprayDemo

![A wave reaches the outer row of reef boulders](Docs/Screenshots/spray_03_overview_a.png)

| Looking out to sea | Along the reef |
| :---: | :---: |
| ![Whitewater surges through a gap between rocks](Docs/Screenshots/spray_01_reef_a.png) | ![Spray rises above the rocks as the wave moves along the reef](Docs/Screenshots/spray_02_flank_b.png) |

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
   - `ASwashShoreSimulationActor` uses explicitly assigned Landscape and ocean targets, samples landscape elevations + actors tagged `SwashSolid`, dispatches RDG compute passes via `FSwashSimulationRenderer`, writes live RenderTargets, and updates `MPC_SwashShore`.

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
│   └── Screenshots/            # five beach views and three reef views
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

### 4. Validate or generate a demo

Running `SwashDemoBuilder` with no mode flags validates the supplied beach without saving packages. Add `-SprayDemo` to select the reef. `-SkipBuild` remains valid. Combining `-BuildDemo` with `-SkipBuild` or `-ValidateOnly` fails.

```powershell
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<PROJECT>" -run=SwashDemoBuilder -ValidateOnly -nullrhi -unattended -nop4 -NoSound
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<PROJECT>" -run=SwashDemoBuilder -BuildDemo -SetName=BeachTrial -AllowCommandletRendering -RenderOffscreen -unattended -nop4 -nosplash -NoSound
```

Only `-BuildDemo` creates content. The example stages assets in memory, validates them, then saves under `/Game/SwashGenerated/BeachTrial/Runtime` and publishes `/Game/SwashGenerated/BeachTrial/Maps/SwashBeachDemo` last. Omit `-SetName` for a new GUID. Use letters, digits and underscores. Existing output folders are refused. If a save fails, inspect the incomplete new folder and retry with a fresh name. Use the same `-SetName` for later validation or capture. Keep authored maps, child materials and Niagara variants outside generated folders.

`-PluginContent` places the runtime assets under `/SwashShore/Generated/<SetName>` and leaves the map in the project. The supplied project maps retain their original material graphs. Newly generated ocean materials share the solver's 12 wave components, phase and clock. The original material only receives the gain-adjusted height, period and clock.

### Authoring one beach

1. Place one simulation actor. Assign the Landscape and ocean explicitly. The sun can be assigned or discovered. Match `SeaLevelZ` to the ocean in absolute centimeters. The domain is an axis-aligned square. Set up the water zone and ocean spline before preview.
2. **Apply Coast Materials And Targets** assigns the plugin's Coast collection, seven render targets, spray system and materials to the simulation, ocean, far mesh and Landscape. It changes those material assignments. Save a copy of an authored level before applying it. Tag rock actors `SwashSolid`, enable complex query collision blocking WorldStatic, and assign the matching boulder material.
3. **Bind Ocean Waves** explicitly installs a Swash wave source on the ocean. **Restore Ocean Waves** restores its previous source if the installed one is still there. An existing ocean-owned Swash source follows the selected simulation automatically. CPU Water queries report analytic swell only. They omit FFT detail, obstacles, run-up and local interactions.
4. Use **Capture Terrain And Solids** after sculpting, moving rocks or streaming collision. Check **Terrain Stale**, **Terrain Fallback Cells** and **Solid Cells**. Moving or resizing the domain, changing sea level or switching Landscape recaptures and resets on the next step. Without a Landscape the actor uses a synthetic beach. Missing samples on an assigned Landscape use sea level minus two meters.
5. Pause and use **Single Step** to advance 1/60 s. A reset initializes the fields on the next step. Commands queued during initialization wait for the next normal step, then drain in order at 16 impulses and 8 sand edits per step. Sand changes are transient and do not update collision. Create a `SwashShorePreset` data asset to reuse swell, wind and spray settings, then select it and click **Apply Preset**.

One simulation can run per world. Separate game worlds require separate render target sets. A game world takes priority over editor preview when sharing targets. Use separate processes for independent previews of the same map.

### 5. Simulation checks and captures

The first command checks reset, input queues, live swell settings, depth attenuation, wave ownership and GPU wind direction. The second checks actual rock coverage, terrain sampling and Niagara activity in game mode. Both exit automatically and return a nonzero status on failure.

```powershell
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<PROJECT>" -run=SwashDemoBuilder -RunChecks -AllowCommandletRendering -RenderOffscreen -unattended -nop4 -NoSound
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<PROJECT>" /Game/Maps/SwashSprayDemo -game -SwashSmokeTest -RenderOffscreen -unattended -nop4 -NoSound
```

To exercise the full workflow after building the editor, run `.\Scripts\Test-SwashDemo.ps1 -EngineRoot "<UE_ROOT>"` in PowerShell. It creates a disposable host under `Saved`, generates plugin assets and a beach, checks refusal and gameplay paths, hides a dependency in that copy to verify failure, and checks map and material hashes.

For diagnostic screenshots, `-CaptureScreenshots` is read-only with respect to packages. Add `-RequireSolids` to fail if collision traces find no solid cells.

```powershell
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" "<PROJECT>" -run=SwashDemoBuilder -SkipBuild -CaptureScreenshots -AllowCommandletRendering -RenderOffscreen -unattended -nop4 -nosplash -NoSound
```
- Steps the GPU simulation for 14.5 s without re-saving assets, logs `SimCheck` (max depth, foam, wetness), `SprayCheck` (spray launches per frame) and a `FoamBand` foam/depth profile across the shore, and writes five captures to `Saved/SwashDemoCaptures` (`-OutputDir=<folder>` to change).
- Add `-FoamTimeline` to step 60 s instead and log the share of offshore cells with foam, and with a breaking roller, every second (useful when tuning breaking).
- The captures use `SceneCapture2D`, which lights the `SingleLayerWater` surface differently from the game (some views show the water black). Niagara does not run in the commandlet, so no spray is drawn. Solid coverage can vary with collision readiness when loading a commandlet world. Check the occupied cell count and use the game smoke test to confirm the rocks participate. Judge the look in the editor or the standalone game.

**In-game captures** — Run each map with `-SwashCaptureTour` to reproduce the [gallery](#screenshots). Each tour saves 1920×1080 PNGs without UI using `HighResShot`, logs a `SprayCheck` line per shot and quits after 46 simulated seconds.

```powershell
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor.exe" "<PROJECT>" /Game/Maps/SwashBeachDemo -game -windowed -ResX=1280 -ResY=720 -SwashCaptureTour
& "<UE_ROOT>\Engine\Binaries\Win64\UnrealEditor.exe" "<PROJECT>" /Game/Maps/SwashSprayDemo -game -windowed -ResX=1280 -ResY=720 -SwashCaptureTour
```

The beach tour captures five views and digs and splashes a channel for shot 4. The reef tour captures 13 frames from three angles. To refresh this gallery, copy all five beach PNGs and `spray_01_reef_a.png`, `spray_02_flank_b.png` and `spray_03_overview_a.png` from `Saved/SwashCaptureTour` to `Docs/Screenshots`. Use `-SwashCaptureTourDir=<folder>` to change the output directory. [SwashCaptureTour.cpp](Source/UnrealShore/SwashCaptureTour.cpp) defines the camera positions and timing.

### Troubleshooting
- **`Unable to build while Live Coding is active`:** close the editor and any running game, or press `Ctrl+Alt+F11` in the editor to use Live Coding instead.
- **Commandlet reports that rendering is required:** `-AllowCommandletRendering -RenderOffscreen` are missing; generation, simulation checks and captures need the renderer. Validation alone can use `-nullrhi`.
- **Map path rewritten to `C:/Program Files/Git/Game/...`:** Git Bash converts arguments starting with `/`. Use PowerShell or `cmd`, or leave the map out (it is the default map).
- **Red "Lumen is enabled, but has no ray tracing data" text:** the project uses Lumen without mesh distance fields. It does not affect the simulation; enable *Generate Mesh Distance Fields* (or hardware ray tracing) in Project Settings → Rendering to remove it.

---

## Credits & References

SwashShore adapts Zicore’s [Swash WebGPU implementation](https://github.com/Zicore/swash) (MIT). See the [project writeup](https://zicore.dev/projects/swash), the [revision reviewed for the audit](https://github.com/Zicore/swash/tree/339d120f44c268ef43c3d9b30b94b7cc63fcadc8) and its [upstream credits](https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/CREDITS.md).

### Simulation and rendering

| Technique | Reference |
| --- | --- |
| Shallow-water flow and wetting fronts | Stelling & Duinmeijer (2003), [*A staggered conservative scheme for every Froude number in rapidly varied shallow water flows*](https://doi.org/10.1002/fld.537) |
| FFT ocean synthesis | Jerry Tessendorf (2004), [*Simulating Ocean Water*](https://jtessen.people.clemson.edu/reports/papers_files/coursenotes2004.pdf) |
| JONSWAP peak in the swell spectrum | Hasselmann et al. (1973), [Joint North Sea Wave Project report](https://repository.tudelft.nl/record/uuid%3Af204e188-13b9-49d8-a6dc-4fb7c20562fc) |
| Directional spreading of the swell | Mitsuyasu et al. (1975), [*Observations of the Directional Spectrum of Ocean Waves Using a Cloverleaf Buoy*](https://journals.ametsoc.org/doi/10.1175/1520-0485%281975%29005%3C0750%3AOOTDSO%3E2.0.CO%3B2) |
| Basis for the simplified wind-wave spectrum | Elfouhaily et al. (1997), [*A unified directional spectrum for long and short wind-driven waves*](https://doi.org/10.1029/97JC00467) |
| Blending two phases of a flow map | Alex Vlachos (2010), [*Water Flow in Portal 2*](https://cdn.fastly.steamstatic.com/apps/valve/2010/siggraph2010_vlachos_waterflow.pdf) |

### Related projects and workflows

The audit used these references to compare authoring workflows, simulation methods and visual results.

- **Unreal Engine** — Epic’s [Baked River Simulations](https://dev.epicgames.com/community/learning/tutorials/Y5J6/unreal-engine-baked-river-simulations-overview-and-quick-start), [shallow-water collision tracking](https://dev.epicgames.com/documentation/unreal-engine/API/Plugins/WaterAdvanced/FShallowWaterCollisionContext) and [Water Buoyancy Component](https://dev.epicgames.com/documentation/unreal-engine/water-buoyancy-component-in-unreal-engine?application_version=5.8) cover domain setup and interaction with actors.
- **Ocean rendering and queries** — [InfinityOcean](https://github.com/haolange/InfinityOcean) illustrates FFT ocean rendering in Unreal. Crest documents [water inputs](https://crest.readthedocs.io/en/stable/user/water-inputs.html) and [surface queries for buoyancy](https://crest.readthedocs.io/en/4.20.1/user/collision-shape-and-buoyancy-physics.html) in Unity.
- **Coastal models** — [CelerisAi](https://github.com/wrenteria/CelerisAi) and [Celeris](https://github.com/SasanTV/Celeris/releases) offer other ways to study wave breaking and run-up.
- **Visual reference** — [Coastal Simulation](https://github.com/iamtechartist/coastal-simulation) shows shoreline transitions, spray and wet sand.

For more detail, see the [shore simulation literature survey](Docs/Shore_Simulation_Literature.md) and [foam and spray implementation notes](Docs/Phase2_Foam_Spray_Plan.md).

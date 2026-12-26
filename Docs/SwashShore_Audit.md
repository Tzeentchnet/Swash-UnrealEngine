# SwashShore implementation and authoring audit

25 December 2026 · UnrealShore `e4fec3e` · UE 5.8.4 on Win64 · [Zicore/swash at 339d120](https://github.com/Zicore/swash/tree/339d120f44c268ef43c3d9b30b94b7cc63fcadc8)

**Decision** — Use the supplied maps for a single, stationary beach with visual interaction. Protect authored assets and fix scene synchronization before rolling the plugin out to level designers. Treat gameplay buoyancy in the surf and physically persistent terrain as separate deliverables.

The GPU pipeline is substantial. The game module supplies a camera tour, while the runtime plugin owns the solver, Water integration, foam bake and Niagara data interface. The editor plugin builds the assets that make those systems work together. The most consequential gaps appear when someone edits the demo, copies the plugin into another project or tries to query what the GPU drew.

**Protect existing work.** The demo commandlet defaults to rebuilding. A capture without `-SkipBuild` can delete the selected map and replace the assets shared by both demos. Keep hand edits outside the generated paths. See [editing a level today](#editing-a-level-today).

## Evidence from this checkout

Both runs used UE 5.8.4 (58902052), Win64 D3D12 SM6, RTX 5070, existing editor binaries and checked-in maps. Both exited with code 0. The commandlet loaded the map with `BuildDemo=0`. No generated content was replaced. Logs and captures are local under `Saved` and excluded from source control.

| Check | Result | Interpretation |
|---|---|---|
| UE Build.bat, `UnrealShore Win64 Development` | Succeeded, including runtime module compilation and game executable link. | Confirms the non-editor target builds. Asset cooking and distribution still need verification. |
| Beach commandlet, `-run=SwashDemoBuilder -SkipBuild -CaptureScreenshots -AllowCommandletRendering -RenderOffscreen` | 870 steps at 60 Hz. 262,144 surface samples. Max depth 5.025 m, foam 1.131, wetness 1.000, roller 1.324. Five PNGs. One warning about deleting an old AutoSDK log backup. | Water and surf produced signals. Seven tagged actors yielded **zero solid cells**. Spray launches averaged 31.4 over only 21 readbacks, with zero Niagara particles. The second capture showed a dark offshore band and no boulders. |
| Spray map, `/Game/Maps/SwashSprayDemo -game -SwashCaptureTour -RenderOffscreen` | 13 actors, **6,570 solid cells**, highest top 1.48 m. All 13 PNGs written. Final sampled mean 196.0 launches per frame, peak 3,734. | The reef close-up shows airborne spray and foam at the boulders. The overview shows broad glossy highlights on smooth rocks. Expose dry/wet roughness and detail normals to artists. The sampled peak cannot rule out overflow between readbacks. |
| Same-map historical cross-check | Earlier beach game tour in `Saved/Logs/UnrealShore.log` on 20 December recorded 7 actors and 3,683 cells. | This supports the documented commandlet limitation. The two fresh runs used different scenes, so their launch rates are not a comparative benchmark. |

The fresh logs are `Saved/Logs/SwashAuditBeach.log` and `Saved/Logs/SwashAuditReef.log`. The matching image directories are `Saved/SwashAuditBeach` and `Saved/SwashAuditReef`. Foam initialization logged 0.52 s and 0.18 s respectively. These are individual observations during concurrent work.

The live editor change paths, migration, multi-world behavior and reset edge cases were traced in source. They still need interactive regression tests. No cook, packaged launch, unattended asset regeneration or side-by-side numerical upstream run was performed.

## Upstream coverage

The [15-commit comparison](https://github.com/Zicore/swash/compare/f7cdc8429452fd90d25c84b8c14ef0cdf2833f97...339d120f44c268ef43c3d9b30b94b7cc63fcadc8) starts at the original public revision. The [Phase 2 plan](Phase2_Foam_Spray_Plan.md) already reviewed that interval. Its opening inventory predates the work described later in the file. The remote HEAD matched its endpoint at audit time. This is a source comparison of a separately developed port. Counting commits would misrepresent coverage.

| Area | What ships here | Material difference from upstream |
|---|---|---|
| [Water solver][water] and [stepping][step] | **Substantial.** Staggered wet/dry grid, upwind flux, friction, seepage, cnoidal boundary forcing and impulses in `SwashWaterSim.usf`. | Depth estimate from shelf settings, bounded frame step and 4–16 substeps. Upstream uses measured depth, pending source volume and a ledger. A Gaussian lift in wet cells cannot dose or withdraw a known volume or fill a dry cell. |
| [Long waves][long] and [sea sampling][sea] | **Partial.** Twelve components, directional JONSWAP younger swell, finite-depth dispersion and six-harmonic shaping in `SwashWaterWaves.cpp` and `SwashCommon.ush`. | Direction quantiles, spread narrowing and phase seeds differ. Upstream shares one sea evaluator with the open water, wraps phase on CPU and accounts for island shelter. The generated ocean takes a separate path here. |
| [Wind waves][wind] | **Partial.** One 256² FFT, displacement, normal and Jacobian whitecaps. A second rotated normal sample adds detail. | Upstream uses three or four distinct spectral bands, slope statistics, bounded time and wind-dependent whitecap coverage. Sampling one tile twice preserves its limited band. Check travel direction before adding cascades. |
| [Surf][surf] and [foam][foam] | **Substantial.** Front detection, moving roller, rapid foam replenishment, raft drift, strain relaxation, two phases, lace, rafts, domes and response bake all exist. | The roller changes appearance and launches spray. `CS_ComposeSurface` smooths the solver height. Upstream also redistributes the jump into a drawn face, reduces it for distance and [lifts geometry with the foam pattern][material]. There is no equivalent folded face here. |
| [Spray][spray] | **Substantial for surf.** `CS_SprayEmit` feeds Niagara through a GPU buffer. Drops, strings, veils and mist have flight, contact and sprite shading. | Upstream also has event-driven ejection, impact crowns and jets, sand particles and landing feedback. Unlit sprites simplify lighting and refraction. A water impulse does not guarantee a crown or landing ring. |
| [Sand][sand] and [strength law][law] | **Partial.** Wetness, wash marks, seepage, height edits, saturated weakening, local smoothing and slumping in one update. | The neighbour-average rule has no paired volume transfers. It measures deviation from the mean, so an interior planar slope has zero deviation even above repose. There is no equivalent packing, tool inventory, body load, displaced material transport or conserved dig-and-pour workflow. |
| [Solids][solid] and [impacts][impact] | **Limited.** Each tagged static obstacle contributes one top height per captured cell. Wetlines, flow deflection and rock spray use this information. | The upstream contact/overhang changes need underside and moving-body information. A bridge-shaped rock here blocks its whole column. There is no two-way rigid body coupling, moving wake, settling, lift or player tool loop. |
| [Rendering and application][up] | **UE substitutions and separate scope.** Water mesh, Single Layer Water, Landscape, scene lighting and the capture tour cover the demonstration. | No Swash-specific underwater view coupled to the solver, surf audio synthesis, interactive tool inventory, photo/settings UI, ecological scatter pipeline or equivalent quality tiers. Browser controls and scenery can stay outside the plugin unless a playable sandbox is the goal. |
| [Numerical checks][checks] | **Limited.** GPU summaries, cross-shore bands, timed captures and compile logging. | No tracked automation suite implementing the upstream analytic checks or enforcing tolerances. A good screenshot cannot establish conservation, shoreline timing or query accuracy. |

## Findings in priority order

Severity reflects effects on a team editing and shipping a level. Source findings below are independent of the smoke runs. Line references use the audited revision.

### 1. Critical for authors — regeneration can erase work

[Builder lines 1261–1365, 1611–1619][builder] select build by default, even with `-CaptureScreenshots` alone. Explicit `-BuildDemo` also wins over `-SkipBuild`. [CreateOrReplaceAsset lines 14–33][utils] delete the previous file before creating the replacement and rename existing objects without redirectors or a transaction. The selected map is separately deleted before world creation. Both maps share the same 19 project assets, including the Niagara graphs. A failed rebuild can leave a partial set. Copying just the map leaves its dependencies exposed.

**First change** — Require explicit build intent, reject conflicting flags, default to a new output folder and refuse to overwrite unrelated assets. Separate reusable parents and generated data from authored material instances, Niagara variants and maps. Stage and validate before replacement. Test refusal and failed generation in a disposable copy with a hand-edited material and map. Their hashes must survive.

### 2. High — common edits leave stale state or change another ocean

- [Actor lines 340–359, 463–546, 572–592][actor] copy swell into a cached wave object only on selected paths. The editor compares `GetPropertyName()` to the containing structs. A nested leaf such as `PeriodSeconds` can miss that branch. UE 5.8 `UnrealType.h` lines 7065–7076 distinguish the leaf from `GetMemberPropertyName()`. Blueprint field writes also bypass the editor callback. The MPC can update while the boundary still uses the previous spectrum.
- [Renderer lines 650–698][renderer] bake wind, fetch, patch size and shelf depth into H0. Only the wind editor branch requests reinitialization after startup. Changing shelf depth can update dispersion while leaving the old amplitudes. Reset alone does not rebuild H0.
- The actor discovers the first ocean and Landscape when unassigned. It can replace existing Water Waves during viewport ticks, creates the fallback object with the simulation as outer, caches it across target changes and never restores the former binding. The builder instead creates the wave object on the ocean. A user retargeting the actor can change which material receives textures while leaving the original ocean linked to its waves.
- Grid count is the automatic terrain cache check during stepping. Translating the actor, sculpting, moving a rock or streaming collision in keeps stale samples until recapture. The extent editor branch recaptures, but a Blueprint extent write skips it. Missing Landscape samples silently use sea level minus 2 m. No Landscape at all selects an analytical beach.

**Fix and test** — Compare a validated settings snapshot before dispatch for every entry point. Rebuild only affected caches, use explicit target ownership, release old bindings, and show stale terrain plus a recapture action. Compare nested Details edits and Blueprint writes with a fresh load at the same settings. Test moving the domain and switching between two oceans with existing wave assets.

### 3. High — three water surfaces disagree

1. [CPU waves lines 242–263][waves] attenuate both query variants internally over 220 cm. Installed UE 5.8.4 `Water/Source/Runtime/Private/WaterBodyComponent.cpp` lines 2021–2049 and 2090–2094 also apply the configured attenuation. With a 220 cm mask and 110 cm depth, unit input becomes 0.25 instead of 0.5. The normal is also computed from reduced heights before UE blends it. Give one layer responsibility for attenuation.
2. The [GPU rim][waterue] uses the actor's spectrum. The [generated open ocean lines 331–369][builder] has two hard-coded directions and a fixed primary wavenumber of 0.168 rad/m. Its amplitude uses significant height without `SwellGain`. At zero gain and nonzero height, swell remains outside the grid. A spatial blend hides the discontinuity without synchronizing phase. Share one evaluator, phase origin and clock between the rim and material.
3. UE queries only evaluate analytic swell. They cannot see FFT displacement, solved run-up, dry cells, obstacles, impulses or changed sand. Water uses its own reference time. The actor advances a clamped clock, so at 15 fps it advances only 0.625 simulated seconds each real second. Even a zero delta advances by 1/240 s. The capture tour schedules against world time.

**Acceptance** — Compare CPU and GPU analytic samples at identical positions and times, including zero gain, rotated swell, a changed period and a long session. Then compare a floating test object with the visible surface inside, across and outside the rim. For gameplay, expose batched asynchronous probes with sample time, validity, surface Z, depth, velocity and normal. Keep the analytic fallback explicit outside the patch. Reject dry samples using depth because the render height deliberately sinks below dry ground.

### 4. High for directional authoring — FFT wind waves travel backwards

[FFT lines 99–103, 158–165, 182–252][fft] favor wave vectors along the specified wind, then advance the positive mode with positive temporal phase and use positive inverse-transform twiddles. With increasing world X mapped to increasing U, the resulting crest follows `kx + ωt = constant`. Spray uses the positive wind vector. [Upstream spectral_fields][windshader] uses a negative temporal phase on the positive mode.

I reproduced the eight Stockham stages in a CPU calculation with a unit positive X mode, its conjugate and both shader sign flips. For phases 0, π/4 and π/2 the crest moved from texel 128 to 96 to 64. This checks the algebra independently of the GPU. Reverse the temporal signs as a pair, check horizontal chop against the crest and verify 0° and 90° with a single-mode GPU readback. The extra input sign shifts the tile origin.

### 5. High for reuse — the sample project supplies the content contract

[SwashShore.uplugin][plugin] declares runtime and editor modules and enables Water, Landmass and Niagara. [Startup][startup] maps the shader directory early. The plugin has no tracked Content directory. The materials, parameter collection, render targets, boulder and Niagara assets live under `/Game/Swash`. The two maps and [game capture subsystem][tour] are also project-owned. Copying only the plugin leaves a newly placed actor without the collection, spray system or matching materials.

[Actor lines 186–224 and 383–461][actor] can create transient targets and update the ocean dynamic material and explicitly bound dynamic instances. They do not install the right parent materials or bind every Landscape, boulder and far mesh automatically. Generated materials reference saved textures and a specific collection. Two demo-configured actors in one world write the same collection values and targets. Changing resolution can reinitialize those shared targets. Separate simulation buffers do not isolate the visible result. An unattached [Niagara interface lines 55–71][di] also falls back to the first simulation.

**Recommended model** — Distribute reusable assets under the plugin mount and make samples optional. Offer a setup action for an existing Water Zone, ocean, Landscape and light. Validate bindings and asset versions before preview. Enforce one domain per world initially, or use per-domain targets and material parameters throughout. Test a clean host without `/Game/Swash`, two PIE worlds and two actors at different resolutions. Verify the far mesh and Landscape as well as the ocean.

### 6. High for interaction — reset depends on history and input can vanish

[Water prepare lines 60–100][waterue] includes the previous sand delta in its bed even on reset. [Sand update lines 48–55][sandue] clears that delta later in the graph. A previously dug hole can therefore start with extra water. Both shaders skip their interaction loops on the reset frame, including the first simulation step. [Actor lines 540–545][actor] already transferred the queues. [Renderer lines 746 and 1054][renderer] silently cap each step at 16 impulses and 8 sand edits and never return the excess.

**Acceptance** — Compare a clean start to dig → reset at the same time with forcing disabled. Check water depth and bed as well as sand. Initialize sand before water or ignore old deltas on reset. Define first-frame semantics and defer excess commands or return an explicit rejection. Submit 17 separated impulses and 9 digs and account for each request.

### 7. Medium — cost, scale and diagnostics need limits

- A full capture at 512² requests 262,144 Landscape heights with a valid target, plus bounds checks and complex traces. At 1024² it requests 1,048,576 heights. Debounce changes, track dirty rectangles, show fallback counts and allow static input bakes. Cache spectrum components instead of recomputing their distribution integrals each tick. The no-ocean path also allocates a temporary waves UObject every step.
- [Foam bake][bake] reads data back and flushes rendering. [Texture creation][textures] builds mips on CPU and uploads again. Prewarm or cache this work. [Simulation dispatch][renderer] assumes a usable shader map. Add a render-capability check before allocating or queuing work and test headless use if supported.
- [Spray builder lines 45–46 and 651–681][spraybuilder] and the [renderer header][renderheader] duplicate a 6,144 launch budget. The builder supplies fixed bounds of ±50 m horizontally while the domain can span 256 m. Check visibility at the edge of a large patch. Count attempted, accepted and dropped launches separately. Current readbacks clamp to capacity and [particle counts][actorheader] include spawn attempts.
- [Builder lines 1342–1352 and 1623–1839][builder] check for a shader map pointer and log maxima. Missing resources can skip checks, absent actors can skip captures and `Main` ends with zero. Engine logged errors can still fail a run. Require expected actors, readback sizes, finite values, successful file writes and explicit nonzero returns on failure. A commandlet run with zero solid cells cannot certify rock interaction.

## Editing a level today

**Safest starting point** — Duplicate a demo map under a new name and keep changes outside the builder's paths. For a new project, include the plugin and migrate the chosen map with its dependencies. Review any existing `/Game/Swash` names first. Keep the generated parents under source control. Use child material instances and separate Niagara copies for custom work. A child still inherits changes to its parent. For complete independence duplicate and rebind that dependency chain.

| Task | Current procedure and limits |
|---|---|
| Lay out the shore | Use a stationary, world-XY square. The demos center at X = −1,000 cm, Y = 0, extent 80 m and 512² cells. SeaLevelZ is absolute cm. Match the ocean height separately. Actor yaw does not rotate sampling or swell. The demo puts land toward +X. Keep the ocean spline opening away from the run-up and check Water Zone coverage. The [builder][builder] (lines 1368–1441) sets `bAffectsLandscape=false` and assigns the far material. Runtime discovery does not repeat that setup. |
| Connect the look | Explicitly assign the targets, `MPC_SwashShore`, `NS_SwashSpray`, and all seven `RT_Swash*` assets from the same set. Use `M_SwashOcean` on the ocean and far mesh, `M_SwashBeachLandscape` on the Landscape and `M_SwashBoulder` for rock wetlines. The four detailed foam textures are runtime outputs. The placeholder is intentional. |
| Place or move rocks | Tag the **actor** `SwashSolid`, enable query collision that blocks the WorldStatic trace channel and verify its complex geometry. Capture traces start 30 m above the simulation actor. A first blocking hit can hide the intended actor. Confirm both the logged actor count and **occupied cell count**. |
| Sculpt or relocate | Use Landscape tools for saved terrain. Recapture after collision updates with `CaptureTerrainAndSolids()`, then reset for a clean preview. These are Blueprint calls without `CallInEditor` buttons. An Editor Utility can invoke them, or start a fresh play session to recapture. `ResetSimulation()` alone reuses cached terrain. |
| Tune and interact | Compare changes in a fresh play session until live invalidation is fixed. The spray map is a useful stronger preset. Its height, period, wind and spray gain are 0.85 m, 9 s, 7.5 m/s and 4. `ModifySandHeight` changes a transient ±1.8 m field. [Landscape displacement lines 615–623][builder] moves rendered vertices, with 1 m spacing in the demo. It does not update the saved heightmap, collision or navigation. Use a downward trace to check the difference before relying on foot placement. |
| Change generated content | Material graph code lives in the commandlet and [spray builder][spraybuilder]. Recompiling C++ alone leaves existing graphs untouched. Rebuild in a disposable checkout and review the asset diff. For diagnostics use both `-SkipBuild` and `-CaptureScreenshots`, with a separate output directory. |

The [editor module][editor] registers no custom tools. The most useful first UI is a Details panel with domain bounds, an explicit bind/restore action, stale-input warnings, recapture, pause, single step, reset and a depth/solids overlay. Save wave, wind and spray presets in data assets. If persistent sand sculpting is required, preview a brush in the viewport and commit deltas explicitly to a named Landscape edit layer with undo/redo. Keep gameplay deformation transient by default.

## Suggested delivery order

1. **Protect content and make failures visible.** Make regeneration opt-in, add a read-only validator and run a game-mode test that requires actual solid coverage. Validate a clean project with the example assets and a deliberately broken binding.
2. **Make one editable beach reliable.** Fix invalidation, wave ownership, reset order, input handling, attenuation and FFT direction. Repeat the same preset from Details and Blueprint. Confirm consistent results after undo, save, reopen and PIE.
3. **Make it portable.** Separate sample and runtime content, add the setup panel and presets, then cook both maps and launch without the editor. Check shader availability, Niagara, texture bindings, collision and teardown. Profile the 512² and 1024² grids separately before choosing quality defaults.
4. **Choose the next parity work by use case.** Gameplay benefits first from surface probes, registered moving solids and conserved sources. A visual showcase benefits first from a shared offshore spectrum, better front geometry, richer rock shading and spray landing feedback. Persistent sand editing needs its own saved terrain and collision workflow.

## Related projects worth using

| Reference | First useful experiment | Boundary |
|---|---|---|
| [Epic Baked River Simulations](https://dev.epicgames.com/community/learning/tutorials/Y5J6/unreal-engine-baked-river-simulations-overview-and-quick-start) | Model the authoring flow on selecting existing water bodies, previewing a domain and baking to an asset. Bake static bathymetry and obstacle coverage first. | A static river flow texture cannot capture a transient breaking shore. |
| [Epic Water Advanced collision tracking](https://dev.epicgames.com/documentation/unreal-engine/API/Plugins/WaterAdvanced/FShallowWaterCollisionContext) and [Water buoyancy example](https://dev.epicgames.com/documentation/unreal-engine/water-buoyancy-component-in-unreal-engine?application_version=5.8) | Compare registering an impact or moving actor with repeated world traces. Run `BP_BuoyancyExample` across the rim as a visible query test. | These are integration examples. Swash has its own RDG state and would need an explicit data bridge. |
| [Crest inputs](https://crest.readthedocs.io/en/stable/user/water-inputs.html) and [surface queries](https://crest.readthedocs.io/en/4.20.1/user/collision-shape-and-buoyancy-physics.html) | Prototype a spline flow or foam input plus batched GPU height probes. Expose sample age and make any baked fallback explicit. | Unity architecture reference. A baked spectral fallback omits dynamic surf. |
| [InfinityOcean](https://github.com/haolange/InfinityOcean) | Compare UE FFT displacement and distance LOD with the current Water mesh before investing in a custom near-shore mesh. | Its README lists physics readback under development. Verify compatibility and licensing before reuse. |
| [CelerisAi](https://github.com/wrenteria/CelerisAi) and [Celeris releases](https://github.com/SasanTV/Celeris/releases) | Match a beach profile and incident wave, then compare gauge arrivals, run-up and breaking location. Use a dissipation overlay when tuning the detector. | Different numerical models. Establish analytical tests first and treat cross-model differences as leads. |
| [Coastal Simulation](https://github.com/iamtechartist/coastal-simulation) | Compare fixed-camera shoreline transitions, spray scale and wet-sand readability. | Visual reference only. Common subject matter is insufficient evidence of independent numerical validation. |

Prefer [upstream water tests][checks] for direct parity. Start with the lake at rest, wet and dry dam breaks, oscillating bowl and CPU/GPU swell checks. Add stone film, lift and overhang cases when the input representation can support them. The upstream code carries MIT terms. Consult its [asset credits][credits] separately before adopting third-party scenery.

[up]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/README.md
[water]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/sim/water.wgsl
[step]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/sim/Water.ts
[long]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/ocean/longwaves.ts
[sea]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/ocean/seaSample.ts
[wind]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/ocean/WindWaves.ts
[windshader]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/ocean/windwaves.wgsl#L169-L184
[surf]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/sim/surf.wgsl
[foam]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/shaders/foam.wgsl
[material]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/render/materials/water.wgsl
[spray]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/render/spray/sim.wgsl
[sand]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/sim/sand/grid.wgsl
[law]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/sim/sand/law.ts
[solid]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/sim/SolidMap.ts
[impact]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/src/physics/splash.ts
[checks]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/lab/water/tests.ts
[credits]: https://github.com/Zicore/swash/blob/339d120f44c268ef43c3d9b30b94b7cc63fcadc8/CREDITS.md

[builder]: ../Plugins/SwashShore/Source/SwashShoreEditor/Private/SwashDemoBuilderCommandlet.cpp
[editor]: ../Plugins/SwashShore/Source/SwashShoreEditor/Private/SwashShoreEditorModule.cpp
[utils]: ../Plugins/SwashShore/Source/SwashShoreEditor/Private/SwashDemoAssetUtils.h
[spraybuilder]: ../Plugins/SwashShore/Source/SwashShoreEditor/Private/SwashSprayAssets.cpp
[plugin]: ../Plugins/SwashShore/SwashShore.uplugin
[startup]: ../Plugins/SwashShore/Source/SwashShore/Private/SwashShoreModule.cpp
[actor]: ../Plugins/SwashShore/Source/SwashShore/Private/SwashShoreSimulationActor.cpp
[actorheader]: ../Plugins/SwashShore/Source/SwashShore/Public/SwashShoreSimulationActor.h
[renderer]: ../Plugins/SwashShore/Source/SwashShore/Private/SwashSimulationRenderer.cpp
[renderheader]: ../Plugins/SwashShore/Source/SwashShore/Private/SwashSimulationRenderer.h
[waves]: ../Plugins/SwashShore/Source/SwashShore/Private/SwashWaterWaves.cpp
[di]: ../Plugins/SwashShore/Source/SwashShore/Private/NiagaraDataInterfaceSwashSpray.cpp
[bake]: ../Plugins/SwashShore/Source/SwashShore/Private/SwashFoamBake.cpp
[textures]: ../Plugins/SwashShore/Source/SwashShore/Private/SwashFoamTextures.cpp
[waterue]: ../Plugins/SwashShore/Shaders/Private/SwashWaterSim.usf
[sandue]: ../Plugins/SwashShore/Shaders/Private/SwashSandSim.usf
[fft]: ../Plugins/SwashShore/Shaders/Private/SwashFFT.usf
[tour]: ../Source/UnrealShore/SwashCaptureTour.cpp

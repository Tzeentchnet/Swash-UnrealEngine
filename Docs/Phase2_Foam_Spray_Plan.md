# Phase 2 Plan: Upstream Foam Texturing, Breaking Roller & Spray

Review of [Zicore/swash](https://github.com/Zicore/swash) from its first public commit (`f7cdc84`) to `339d120` (2026-12-18, 15 commits), and what to adapt into `SwashShore`. Upstream is MIT, as is this port.

---

## 1. Where the Port Stands

`CS_SurfFoam` (`SwashSurfFoam.usf`) is a near line-for-line port of upstream's `foam()` kernel in `src/sim/surf.wgsl` as of `f7cdc84`. What the port left out was already in upstream at that commit, not added later:

| Upstream (present since `f7cdc84`) | Port today |
| --- | --- |
| Baked, tileable foam textures (`src/render/foam/foamBake.wgsl`) and the runtime foam look library (`src/shaders/foam.wgsl`) | Procedural fBM + Voronoi Custom node in `M_SwashOcean` (replaced in Step 2) |
| Drift advected by a smoothed **raft velocity** (`raft` kernel, `foam_RAFT_FOLLOW = 0.8`) | Drift advected by the raw cell velocity |
| **Drift relaxation** where a phase is stretched beyond ~2:1 (`foam_drift_relax`) | None: lace tears into threads in shear |
| Drift phase **restarts from zero** (`foam_drift_restart`) | Restarts at `(DriftCycle, 0)` and skips dry cells |

Upstream commits after `f7cdc84`, and their relevance:

| Commit | Change | Relevance |
| --- | --- | --- |
| `4b8e6a3`, `8af6e75` | Breaking **roller**: bore fronts detected per block, speed from the shallow-water jump condition, roller texture (velocity, strength). Foam refills across the turning face, rides over the backwash, spray launches at roller speed | **High**, Step 3 |
| `0a0121b` | Foam look retune: thickness profile, light through thin bubble layers, baked response | Included by porting `foam.wgsl` at HEAD (Step 2) |
| `53ad8fc` | Sand slope law: saturated sand below the ground water runs at 17°, cuts below the table are soaked | **Cheap**, Step 1 |
| `3ff9796` | Thrown stone gives one outward push on entry, gravity closes the cavity | Low: possible `AddImpulse` refinement |
| `4aac297`, `ea09243`, `1b6b4b7`, `34f6a28`, `4c1b04d`, `3edcee5` | Water and sand under overhanging, settling and lifting rocks | N/A: our solids are a static heightfield without undersides |
| `1178871`, `c67b1a6`, `339d120` | Stone pool limits, UI, README | N/A |
| `a49e837` | `atan2(0,0)` NaN on Metal | Already guarded (`SwashCommon.ush` returns early on zero amplitude) |

---

## 2. Step 1: Solver-Side Drift & Sand Fixes

**Status: done** (`d3c9e8f`).

Prerequisite for the baked foam look: without it the lace is drawn into threads and phase switches show.

### A. Raft velocity (`SwashSurfFoam.usf`, `SwashSimulationRenderer.cpp/.h`)
- `CS_SurfFoam` writes a transient **flow** texture: `float4(vel, max(breaking, 0.8 * slam), rise)`. Step 4 spray emission reuses it.
- New `CS_Raft`: per block of `RaftBlock = max(2, round(0.375 / Dx))` cells (2 at the default 15.6 cm grid), wet-weighted mean surface velocity, premultiplied `(vel * wet, wet)`, then a 3×3 blur across blocks in groupshared memory. Written to the persistent pooled `RaftState` (`PF_FloatRGBA`, `ceil(GridSize / RaftBlock)`²).
- Order per frame: `CS_SurfFoam` reads last frame's raft, then `CS_Raft` writes this frame's.
- The drift moves with `lerp(surfaceVel, raftVel, 0.8 * along)`. The raft is sampled as a cubic B-spline in 4 bilinear taps. `along` is the wet or solid share, so dry spots and stones amid moving water travel with it.

### B. Drift relaxation & restart
- `SwashDriftRelax`: compare the drift `reach = 0.094 * sqrt(dt * 60)` m upstream along ±x and ±y (dry neighbours stand in with the centre). Where either phase's principal-strain ratio exceeds 1.6–3.0, pull it toward the neighbour mean (up to 0.8).
- Reset phase A or B to **zero** on its reset frame, on every cell, wet or dry. Still or stranded foam then carries the same pattern in both phases, which the Step 2 look relies on (`foam_likeness`). `DriftCycle` is removed.

### C. Saturated sand (`SwashSandSim.usf`)
- Upstream law (`sandsim_strength`), without the Culmann wall-height term (we have no packing state):
  - `soaked = max(smoothstep(0.84, 0.985, wet), smoothstep(0.004, 0.025, depth))`
  - dry repose `tan 34° = 0.675`, soaked `tan 17° = 0.31`
  - capillary cohesion `smoothstep(0.03, 0.20, wet)` holds damp sand up to the existing `1.25` limit; soaking removes it.
- A cut below the water table lays bare soaked sand: `targetWet = max(targetWet, smoothstep(0, -0.05, height - waterTable))`.

---

## 3. Step 2: Baked Foam Look in `M_SwashOcean`

**Status: done.** Differences from the plan below:
- **Baked at runtime, not stored as assets.** `USwashFoamTextureSubsystem` (`SwashFoamTextures.h/.cpp`, an engine subsystem) runs the `SwashFoamBake.usf` passes (`SwashBakeFoamTextures`, `SwashFoamBake.h/.cpp`) the first time a simulation pushes its material parameters, builds the mip chains on the CPU and keeps the four textures as transient `UTexture2D`s. It takes about 0.2–0.6 s once per process and the actor binds the textures to the ocean MIDs. As assets, the 2048² RGBA16F lace alone was 38 MB. `M_SwashOcean` holds `T_SwashFoamPlaceholder` (4×4) as the parameter default.
- **Lace orientation:** the "steepened toward the beach" ranking runs along +X (texture u), because the demo beach rises along +X.
- **Whitecaps:** the FFT Jacobian whitecap is passed as extra density, `saturate((FFTNorm.w − 0.30) · 0.80) · smoothstep(0.8, 2.5, depth)`, standing in for upstream's `waves.whitecap`.
- **Cost control:** `detail = 1 − smoothstep(30 m, 50 m, camera distance)` turns off glints and foam self-shadowing; raft, froth and domes drop out by themselves once their bubbles are smaller than a pixel. `foam_height` WPO is not ported.
- **Sun:** `SunDirection` and `SunRadiance` in `MPC_SwashShore`, pushed by the actor from the level's sun (`ADirectionalLight`, preferring the atmosphere sun light).

Fixes found while checking the new look in the running game (not part of the plan):
- **Depth-limited breaking** (`CS_SurfFoam`): the shallow-water solver has no dispersion, so the 0.48 m swell steepened into fronts the bore test read as breaking 30–45 m offshore in 3–4 m of water, every wave period. Breaking now also needs the crest above sea level to reach a share of the still-water depth, `smoothstep(0.18, 0.40, (z − SeaLevel) / max(SeaLevel − bed, 0.05))`. `SeaLevelMeters` is now bound for this pass (it was declared but read 0).
- **Domain-masked sim normal** (`SwashOceanShade`): outside the simulated square the clamped `RT_SwashSurface` lookup stretched the edge cells' slope over all open water beyond, which flashed pale cyan with every swell passing the edge. The sim slope is now weighted by `domainMask`, like every other simulation input.
- **Diagnostics:** the `SwashDemoBuilder` capture run logs a `FoamBand` foam/depth profile across the shore, and `-FoamTimeline` logs the offshore foam share every second over 60 s.

### A. Bake once in `SwashDemoBuilderCommandlet` → `Content/Swash/T_SwashFoam*`
Port `foamBake.wgsl` to an HLSL global-shader set (`SwashFoamBake.usf`), dispatched through RDG and read back into `UTexture2D` assets (mips by box filter, which suits these linear quantities):

| Texture | Size / format | Content |
| --- | --- | --- |
| `T_SwashFoamLace` | 2048², RGBA16F | Gaussian rank G of the hole network, ∇G per metre, G²; steepened toward the beach |
| `T_SwashFoamRaft` | 2048², RGBA8 | Dense small bubbles (3–9 mm): height, position in bubble, pop order |
| `T_SwashFoamDome` | 1024², RGBA16F | Sparse large bubbles (9–33 mm) as exact distance data (sharp edges up close) |
| `T_SwashFoamResponse` | 64×16, RGBA16F | Mean white/film/pit/dim share per thickness and sub-pixel spread (distance anti-aliasing) |

Bake pipeline per layer: seed discs → relax (24–60 iterations) → rasterize → histogram + CDF rank → finish → mips. Tile sizes come from `foam_RAFT_TILE = 0.78 m`, `foam_DOME_TILE = 1.4 m` and `foam_LACE_TILE = 6.4 m`.

### B. Runtime library → `Shaders/Private/SwashFoamLook.ush`
- Translate `foam.wgsl` (pure functions, no bindings) to HLSL and include it from the `SwashOceanShade` Custom node (`IncludeFilePaths`). Pass the four textures as TextureObject inputs.
- **Watch the matrix convention:** WGSL `mat2x2f(c0, c1)` is column-major. Keep Jacobians as explicit column pairs in HLSL.
- Inputs:
  - **Drift phases:** `posA/B = world − drift.xy/zw` from `RT_SwashDrift`.
  - **Jacobians:** `foam_spline` derivatives of `RT_SwashDrift`, 4 bilinear taps.
  - **Phase weight:** `weightB = 1 − DriftMix`.
  - **Density:** `Foam.r`.
  - **Pixel footprint:** `ddx/ddy(world)`.
  - **Time:** `SeaLevelAndTime.y`.
  - **Roller:** zero until Step 3.
  - **Sun direction:** new `MPC_SwashShore` param `SunDirection`, pushed by the actor from the level's `ADirectionalLight`.
- Output mapping to SingleLayerWater (UE does the lighting; `foam_shade` is not ported):
  - `coverage` → Opacity
  - white/film/pit/dim weights → BaseColor albedo mix
  - `slope`, `filmSlope` → Normal
  - `gloss` → Roughness
  - `sparkle` and glints → optional Emissive
  - `foam_height` → optional WPO
- Replace the fBM + Voronoi block in `SwashOceanShade`. Keep the absorption, scattering and caustics outputs.
- Cost control: beyond ~40 m only the lace + response path, skipping raft, dome, froth and glints.

---

## 4. Step 3: Breaking Roller

**Status: first pass done.** Not yet judged at length in the running game. Differences from the plan below:
- **Block size in metres, not cells.** Upstream sizes front blocks at 28–38 cm (4 cells on its finer grid). At our 15.6 cm cells that is `FrontBlock = 2` (31 cm), picked from {2, 4, 8} by the renderer. A 4×4 block would be 62 cm and sample the jump twice as far out.
- **Passes:**
  - `CS_FrontCompose` writes the transient composed surface `Swash.SurfaceBase` (RG32F; exposed stone, meaning raised bed with less than a 4 mm film, has depth `−1 − h`) and the per-block `Swash.Fronts`. Front levels are stored relative to sea level, so the half-float map keeps centimetres at any world height.
  - `CS_RollerSpread` writes the persistent ping-pong `ZoneState` and `RollerState` (`ceil(GridSize / FrontBlock)`², RGBA16F).
  - `CS_SurfFoam` evaluates the intensity half of upstream `front_face` (taps along the face, surge and chop eddies) without reshaping the surface, and writes `RT_SwashRoller` (carrier velocity, intensity, strength).
- **Depth-limited roller.** `front_motion` strength gets the same crest-over-depth gate (`smoothstep(0.18, 0.40, …)`) and edge fade as `breaking`, or the dispersion-free solver's steepened offshore swell would grow rollers. Over 60 s of `-FoamTimeline` the roller (intensity ≥ 0.05) covers 0% of every band from X = −50 to −5 m and up to 2.6% of the −5 to 0 m band as each bore arrives. Peak intensity is 0.58, peak carrier speed 2.9 m/s.
- **Hidden stone interior.** Beyond the contact line `compose_cell` keeps the stone's own level instead of relaxing last frame's surface. Only upstream's drawn faces need that.
- **Look:** `SwashFoamShade` takes the roller, so `foam_turn` draws fresh clusters in the roller's frame. `M_SwashOcean` samples `RT_SwashRoller`.
- **Diagnostics:** `SimCheck` logs `MaxRoller` and `MaxRollerSpeed`, `FoamBand` logs a `roller` share, and `-FoamTimeline` lines carry a third number per band, the roller share.

Port from `surf.wgsl` at HEAD. The `faces` pass that reshapes the drawn bore is not needed at first.
- **Front detection** in a new block reduction after compose: per 4×4-cell block, the highest and lowest level across steep (`> 0.2`) drops from water, the steepest slope, and the drop direction (groupshared atomics on float bits).
- **`CS_RollerSpread`**: find fronts and their jump speed `u·n + sqrt(g/2 · h_ahead (h + h_ahead) / h)`. Strength needs converging flow over wet ground. Spread each front back over its face width `clamp(lerp(1.5, 2.7, strength) · height + 0.05, 2.5 Dx, 1.1 m)`. Advect the previous roller in its own frame (memory ~0.12 s). Write persistent `RollerState` (velocity·w, strength, coverage) and `ZoneState`.
- **Foam use** in `CS_SurfFoam`:
  - refill toward capacity `(1.1 · FoamGain, 0.6) · face` in ~50 ms;
  - take foam from the roller-upstream point (rides over the backwash);
  - damp the direct `breaking` source under a strong roller;
  - the drift follows the roller carrier.
- **Look**: export `RT_SwashRoller` so `foam_turn` gives fresh clusters in the roller's frame.

---

## 5. Step 4: Spray via Niagara

**Status: first pass done.** Not yet judged at length in the running game. Differences from the plan below:
- **Launches are computed on the simulation side, not in Niagara.** Instead of exporting the flow texture, `CS_SprayEmit` (`SwashSpray.usf`, a port of `spray_surf`) runs in the simulation's render graph after `CS_SurfFoam`. It reads the transient flow, `RT_SwashRoller`, the water state and the stone heights. Upstream's rules need a random number of events per sample and several pieces per event (a tongue is 4–6 scraps plus flicks), which a spawn module reading textures cannot express. The pass appends launches (position, radius, velocity, life, axis, seed, stretch, kind, air) to a persistent buffer of 6144.
- **Data interface `UNiagaraDataInterfaceSwashSpray`** (GPU only, `NiagaraDataInterfaceSwashSpray.ush`):
  - `Launch` claims the next launch with an atomic counter, or returns `Valid = false` with a negative lifetime.
  - `Move` ports `spray_move`: drag (Schiller–Naumann), wind with height, mist that follows the air, and torn sheets with more drag. Drops stick to stones (55 %) or bounce off them, and land on, or are swallowed by, water or sand. `Move` also gives the sprite its size, alignment, opacity and two dynamic parameters.
  - The interface finds the simulation through the component's owner (else the first simulation actor in the world) and binds its pooled GPU resources.
- **`NS_SwashSpray`** is built by the commandlet (`SwashSprayAssets.cpp`), with the module scripts `NMS_SwashSprayLaunch` and `NMS_SwashSprayMove` written as graphs. It is one GPU emitter: `EmitterState`, `SpawnPerFrame` 6144, the two modules, and a sprite renderer aligned to `SpriteAlignment` and sorted by distance. Pixel coverage keeps sub-pixel drops from flickering, which upstream does with `SPRAY_MIN_PX`. Spawns that find no launch die in the spawn script. `ASwashShoreSimulationActor::SpraySystem` names the system, and the actor creates the component.
- **Kinds ported:** drop, string, torn sheet (veil) and mist. Not ported: the sand kinds (thrown sand, sheaf, heap) and the crown and jet sheets of thrown stones.
- **Look, `M_SwashSpray`** (unlit translucent, `SwashSprayLook.ush`):
  - The drop phase lookup and `spray_white` are as planned. Strings show beads joined by a thread until they tear. Torn sheets threshold the veil pattern by age, as in `drops.wgsl`. Mist is a wisp of the veil pattern.
  - Simplifications: no shadows (upstream uses the shadow map and the wave's own shade). Sky and ground light are estimated from `SunRadiance`. Clear water is drawn mostly transparent instead of refracting the picture behind it. Large drops are not drawn as glass balls.
- **Seen so far:** a temporary test fountain in view of shot 02 showed drops, strings, a milky tongue and mist drawn as intended. The first runs showed almost no natural spray. Two demo bugs, not the spray, were the cause:
  - **Terrain:** `EvaluateBeachHeightCm` called `FMath::SmoothStep(-24, -60, Xs)`. UE's `SmoothStep` needs A < B and returned 1 for every Xs > −60, so the whole foreshore lay 1.8 m too deep, with an underwater step at the waterline. The sandbar never tripped the swell, and every boulder in the water was submerged. It is now `SmoothStep(24, 60, -Xs)`.
  - **Water over stones:** `CS_ComposeSurface` dropped dry cells 5 cm below the lowest neighbouring bed. On a boulder that bed is the stone's top, so a water-shaded skin covered every exposed stone. Dry cells on stone now drop to the sand under it, inside the rock.
  - With both fixed, the beach tour launches about 34 pieces per frame (peaks about 500). The spray demo (`-BuildDemo -SprayDemo`, map `SwashSprayDemo`) launches about 210 per frame, with peaks near the 6144 buffer. Its tour shows tongues and drop bursts off the rock faces as each bore arrives.
- **Diagnostics:** the commandlet logs `ModuleCheck` and `NiagaraCheck` when it builds the system. `SprayCheck` (launches read back from the GPU) is logged after the commandlet's warm-up and at each capture-tour shot. In the commandlet, Niagara does not run. Its loaded world also finds none of the boulders with line traces (`… 0 cells`), so it has no stone hits; the game does.
- Landing rings and specks: not done.

Upstream's spray is a bespoke WebGPU particle system (compacted pool, 7 particle kinds, own quad rendering with depth and shadows, landing marks). Rebuild it in Niagara rather than porting it.
- **Bake in the commandlet:**
  - `T_SwashDropPhase` (512×1 RGB): port `optics.ts` `phaseTable`, geometric optics of a water ball with Fresnel and dispersion at n = 1.3312 / 1.3340 / 1.3395, softened 1.6°.
  - `T_SwashSprayVeil` (512² RGBA8, tiling): port `veil.wgsl`, giving lumps, threads, drop cones and ripples.
- **Export** the flow texture from Step 1 and the roller texture from Step 3 as render targets. Add the `Niagara` plugin dependency.
- **`NS_SwashSpray`**, a GPU emitter sampling the Swash render targets; emission rules from `src/render/spray/sim.wgsl` lines 590–710:
  - *Rock hits:* tongues and flicks scaled by velocity into the wall and obstacle height above the water (reach `0.03 + lerp(1.2, 3.0, face) · rise`), wings along the flanks, mist above 1.5 m/s.
  - *Roller spill:* launch along the roller direction at `sqrt(g · jump)`. Most arcs are short over the foot; occasional tips clear the crest. Wind-dependent mist.
- **Drop material:**
  - Phase lookup by `acos(dot(view, sun)) / π` gives forward-scatter glare and a rainbow hint.
  - Milky water uses `spray_white`.
  - Torn sheets threshold the veil texture by age.
- Landing rings and specks: later, via Niagara collision events.

---

## 6. Verification
1. `UnrealShoreEditor Win64 Development` builds via `Build.bat` with exit code `0`.
2. `SwashDemoBuilder -SkipBuild -CaptureScreenshots -AllowCommandletRendering -RenderOffscreen` compiles all global shaders without errors, runs the simulation and writes captures, without re-saving assets.
3. Step 2 onward: `SwashDemoBuilder -BuildDemo` regenerates `M_SwashOcean` (`MaterialCheck … Errors=0 ShaderMapComplete=1`); the foam textures are baked when the simulation starts (`SwashShore: foam textures baked in …`).
4. The look is judged in the running game or editor, not in the commandlet captures: `SceneCapture2D` lights `SingleLayerWater` differently.
5. Step 4 onward: `-BuildDemo` also logs `MaterialCheck M_SwashSpray Errors=0 ShaderMapComplete=1` and `NiagaraCheck NS_SwashSpray Errors=0 Valid=1`; the capture tour logs `SprayCheck` with launches above zero.

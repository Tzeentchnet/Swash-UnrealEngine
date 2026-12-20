# Shore Simulation Literature & Research Survey

This document surveys academic papers, coastal engineering frameworks, and real-time game rendering techniques relevant to **UnrealShore (`SwashShore`)**. It complements the project's existing baseline (see [README.md](../README.md) and [Phase1_Realism_Plan.md](Phase1_Realism_Plan.md)) by cataloging alternative and follow-on methods for hydrodynamics, wave spectra, breaking waves, foam/optics, wet sand, and sediment transport.

---

## 1. Current Baseline in `UnrealShore`

| Subsystem | Current Implementation | Core Reference |
| :--- | :--- | :--- |
| Surf & Swash Hydrodynamics | 2D nonlinear shallow-water equations (SWE), `512x512` GPU grid, upwind face depths, Manning friction, groundwater seepage | Stelling & Duinmeijer (2003); Zicore/swash |
| Offshore Wave Synthesis | Tileable `256x256` Stockham radix-2 GPU IFFT + 12-component cnoidal groundswell & JONSWAP swell relaxation | Tessendorf (2004) |
| Foam, Bubbles & Advection | Bore detection via surface-rise celerity, Catmull-Rom 9-tap advection, dual-phase drift flow maps | Vlachos (2010) style dual-phase cross-fade |
| Wet Sand & Deformation | Pore saturation wetness, capillary wicking, swash-mark lace, moisture-dependent angle-of-repose slumping | Zicore/swash |
| Rendering | UE 5.8 `MSM_SingleLayerWater` + multi-scale FFT normals + distance roughness attenuation | Phase 1 plan (inspired by Bruneton et al. 2010) |

---

## 2. Shallow-Water, Non-Hydrostatic & Boussinesq Solvers

Traditional 2D shallow-water equations (SWE) are hydrostatic and **non-dispersive**: all wave frequencies travel at the same shallow-water phase speed $c = \sqrt{g h}$. The literature below covers alternative solvers that improve wetting/drying stability, GPU throughput, or frequency dispersion.

### Computer Graphics & Real-Time GPU Solvers

- **Brodtkorb et al. (2010, 2012) — *Fast Shallow Water Simulation on GPUs***
  - **Key idea:** Implements the **Kurganov-Petrova (2007)** central-upwind finite-volume scheme on GPUs for wave propagation and flooding.
  - **Why it matters:** Well-balanced and positivity-preserving variants (e.g., Bollermann et al.) handle dry-bed boundaries without negative water depths or spurious shoreline oscillations.
  - **Related benchmarks:** *Comparison of Fast Shallow-Water Schemes on Real-World Floods* (*Journal of Hydraulic Engineering*) and *Comparison of an Explicit and Implicit Time Integration Method on GPUs for Shallow Water Flows on Structured Grids* (MDPI, 2023) compare KP07, wetting-drying front stability, and explicit vs. implicit time stepping on structured GPU grids.

- **Stelling & Zijlema (2003) — *An accurate and efficient finite-difference algorithm for non-hydrostatic free-surface flow with application to wave propagation***
  - **Key idea:** Extends SWE with a non-hydrostatic pressure correction (Poisson solve) to capture coastal wave dispersion without higher-order Boussinesq derivatives.
  - **Follow-on:** **Cui, Pietrzak, & Stelling (2014)** (*Optimal dispersion with minimized Poisson equations for non-hydrostatic free surface flows*) and **Casulli & Stelling (2013)** further reduce Poisson solve overhead for free-surface coastal flows with wetting and drying.

- **Jeschke & Wojtan (2023) — *Generalizing Shallow Water Simulations with Dispersive Surface Waves***
  - **Venue:** *ACM Transactions on Graphics* (SIGGRAPH 2023).
  - **Key idea:** Partitions waves on a 2D heightfield into a **bulk flow** (standard shallow-water regime) and **surface waves** (incorporating Airy-theory frequency dispersion).
  - **Why it matters:** Bridges cheap 2D heightfields and complex dispersive phenomena—such as deep-ocean swell shoaling onto a beach, dispersive reflections, and boat wakes—without requiring a full 3D Navier-Stokes solver.

### Coastal Engineering GPU & Phase-Resolving Frameworks

| Model | Governing Equations | GPU / Execution Model | Interactive? | Strengths & Trade-offs |
| :--- | :--- | :--- | :--- | :--- |
| **Celeris** (`Celeris Base` / `Celeris-WebGPU`) | Extended Boussinesq (hybrid finite-volume / finite-difference) | Direct3D HLSL, Unity Compute Shaders, WebGPU | **Yes** (faster than real time) | Designed specifically for interactive nearshore wave modeling, moving wet/dry shorelines, and live bathymetry/breakwater editing on consumer GPUs. |
| **SWASH** (*Simulating WAves till SHore*, TU Delft) | Non-hydrostatic, multi-layer terrain-following shallow water | OpenMP/MPI CPU (frequently coupled with GPU SPH like *DualSPHysics*) | No (batch/HPC) | Captures frequency dispersion via vertical layering rather than high-order derivatives; gold-standard reference for surf-beat, breaking, and swash vertical velocity profiles. |
| **FUNWAVE** (`FUNWAVE-TVD` / `FUNWAVE-GPU`) | Fully nonlinear Boussinesq with TVD shock capturing | CUDA multi-GPU (`FUNWAVE-GPU`, batched tridiagonal solvers) | No (HPC) | Uses shock-capturing TVD (similar to SWE) for roller dynamics/breaking dissipation and HLL Riemann solvers for robust shoreline inundation. |

---

## 3. Wave Spectra, Shoaling, Refraction & Hybrid Surface Models

Open-ocean FFT grids (Tessendorf 2004) are tileable and fast, but do not natively handle spatially varying depth, refraction around headlands, or localized obstacles.

- **Bouws, Günther, Rosenthal, & Vincent (1985) — TMA Finite-Depth Spectrum**
  - **Data origin:** **T**exel, **M**ARSEN, and **A**RSLOE field datasets.
  - **Key idea:** Multiplies the deep-water **JONSWAP** spectrum by a depth-dependent attenuation factor (Kitaigorodskii scaling) to model depth-limited wave growth, bottom friction, shoaling, and dissipation in finite coastal water.
  - **Relevance:** Directly applicable to replacing or shaping the offshore JONSWAP spectrum in `SwashFFT.usf` / `USwashWaterWaves` for shallow coastal shelves.

- **Horvath (2015) — *Empirical Directional Wave Spectra for Computer Graphics***
  - **Key idea:** Extends Tessendorf-style Fourier synthesis with empirical oceanographic spectra—including the **TMA spectrum**—multiple directional spreading functions, and a continuous **"swell" parameter** for natural wavelength-dependent elongation.

- **Gamito & Musgrave (2002) — *An Accurate Model of Wave Refraction Over Shallow Water***
  - **Venue:** *Computers & Graphics*, 26(2), 291–307.
  - **Key idea:** Models shallow-water wave refraction over arbitrary seabeds using Fermat's principle of least time (shortest path) for wavefront propagation.

- **Hinsinger, Neyret, & Cani (2002) — *Interactive Animation of Ocean Waves***
  - **Venue:** ACM SIGGRAPH / Eurographics Symposium on Computer Animation (SCA '02).
  - **Key idea:** Adaptive camera-frustum LOD that allocates wave geometry to the visible ocean and matches wavelength resolution to viewing distance for unbounded deep-water scenes.

- **Tessendorf — *eWave: Using an Exponential Solver on the iWave Problem***
  - **Key idea:** Reformulates the linear interactive wave equation (`iWave`) as two first-order ODEs (displacement and velocity potential) integrated with an **exponential time solver**, eliminating classic numerical instability and ringing artifacts while retaining real-time speed.

- **Yuksel, House, & Keyser (2007) — *Wave Particles***
  - **Venue:** *ACM Transactions on Graphics* (SIGGRAPH 2007).
  - **Key idea:** Unconditionally stable Lagrangian 2D particles that carry surface deformation kernels and are rasterized into a horizontally warped heightfield on the GPU. Excels at real-time wakes, reflections, and two-way rigid-body coupling.

- **Jeschke & Wojtan (2017) — *Water Wave Packets***
  - **Venue:** *ACM Transactions on Graphics* (SIGGRAPH 2017).
  - **Key idea:** Tracks Lagrangian packets representing entire *wave train groups* (wave energy, frequency dispersion, wavelength spectra) rather than single crests, capturing interference and changing boundaries in real time.

- **Jeschke, Skřivan, Müller, Chentanez, Macklin, & Wojtan (2018) — *Water Surface Wavelets***
  - **Venue:** *ACM Transactions on Graphics* (SIGGRAPH 2018).
  - **Key idea:** Discretizes liquid motion into amplitude-like functions over **space, frequency, and direction** (wavelet transform), bridging Fourier efficiency with dynamic obstacle interaction across large domains without strict CFL/Nyquist grid bottlenecks.

---

## 4. Breaking Waves, Plunging Crests & Surf Similarity

Standard 2D heightfields are single-valued per $(x, z)$ coordinate and therefore cannot directly represent overturning plunging tubes or air pockets.

### Surf Similarity / Iribarren Number ($\xi_0$)

In coastal engineering, breaking style is predicted by the dimensionless **Iribarren number** (surf similarity parameter):

$$\xi_0 = \frac{\tan \beta}{\sqrt{H_0 / L_0}}$$

where $\beta$ is the beach slope angle, $H_0$ is deep-water wave height, and $L_0 = g T^2 / (2\pi)$ is deep-water wavelength for wave period $T$.

| Breaker Type | Typical $\xi_0$ Range | Conditions & Visual Behavior |
| :--- | :--- | :--- |
| **Spilling** | $\xi_0 < 0.4$ | Gentle slope and/or steep waves. Crest gently spills foam down the front face across a wide surf zone; energy dissipates gradually. |
| **Plunging** | $0.4 < \xi_0 < 2.0$ | Intermediate slope and wave steepness. Crest curls over and plunges violently into the trough, trapping an air pocket with strong splash/spray. |
| **Collapsing** | $\xi_0 \ge 2.0$ (transitional) | Steeper slope with low wave steepness. Base collapses right on the slope face while the top stays relatively unbroken. |
| **Surging** | $\xi_0 > 2.0$ | Very steep beach/structure or long-period low-steepness swell. Wave surges smoothly up and down the face; most energy is **reflected** offshore. |

*Application note:* Computing $\xi_0$ from the local landscape slope and incoming swell parameters lets a real-time system dynamically modulate foam generation, splash intensity, and optional overturning crest geometry along varying beaches.

### Breaking Wave Papers in Computer Graphics

- **Thürey, Müller-Fischer, Schirm, & Gross (2007) — *Real-time Breaking Waves for Shallow Water Simulations***
  - **Venue:** Pacific Graphics 2007.
  - **Key idea:** Detects steep wave fronts on a 2D shallow-water heightfield, spawns connected **particle sheets** to form overturning plunging crests, and re-absorbs them as splash/foam particles on impact, supporting real-time two-way rigid-body coupling.

- **Mihalef, Metaxas, & Sussman (2004) — *Animation and Control of Breaking Waves***
  - **Venue:** ACM SIGGRAPH / Eurographics Symposium on Computer Animation (SCA '04).
  - **Key idea:** Focused on directable, high-fidelity breaking wave animation and control (offline/hybrid fluid simulation).

- **Gonzato & Le Saëc (2000) — *On modelling and rendering ocean scenes***
  - **Key idea:** Phenomenological wave profile modifications and rendering techniques addressing coastal wave steepening, plunging/breaking shapes, and ocean optics.

---

## 5. Foam, Spray, Bubbles, Flow Maps & Ocean Optics

- **Ihmsen, Akinci, Akinci, & Teschner (2012) — *Unified Spray, Foam and Air Bubbles for Particle-Based Fluids***
  - **Key idea:** Post-processing Lagrangian diffuse-particle framework that classifies secondary particles as **spray** (airborne), **foam** (surface), or **bubbles** (submerged) based on local fluid neighbor density and emission criteria (trapped air, wave crests, kinetic energy). Useful conceptually even when driving Niagara/GPU particle bursts from an Eulerian SWE foam buffer.

- **Vlachos (2010) — *Water Flow in Portal 2* (Flow Mapping)**
  - **Venue:** SIGGRAPH 2010 (*Advances in Real-Time Rendering in 3D Graphics and Games*).
  - **Key idea:** Distorts normal/detail maps along a 2D vector **flow map** and blends two **phase-shifted layers** (cross-faded cyclically) to prevent UV stretching and visual pulsing. Already adapted in `SwashSurfFoam.usf` via `RT_SwashDrift`.

- **Bruneton, Neyret, & Holzschuch (2010) — *Real-time Realistic Ocean Lighting using Seamless Transitions from Geometry to BRDF***
  - **Venue:** Eurographics 2010.
  - **Key idea:** Solves horizon specular aliasing by hierarchically shifting wave detail across distance: explicit 3D geometry (near) → normal maps (mid) → **anisotropic BRDF slope variance** (far).
  - **Relevance:** Directly explains and motivates mip-filtered slope variance / distance roughness growth to eliminate distant specular sparkle in `M_SwashOcean`.

---

## 6. Wet Sand Optics, Coupled Sand-Water Simulation & Morphology

### Optical Darkening of Wet Sand

Dry sand looks bright because of high refractive-index contrast between grains ($n \approx 1.5\text{–}1.6$) and air ($n = 1.0$). Adding water ($n \approx 1.33$) darkens the surface via two complementary mechanisms:

1. **Twomey, Bohren, & Mergenthaler (1986) — Reduced Index Contrast & Forward Scattering**
   - Lower refractive-index jump at grain boundaries reduces back-scattering, sending light deeper along longer, more forward-scattered internal paths where absorption probability is higher.
2. **Lekner & Dorf (1988) — *Why some things are darker when wet*** (building on Ångström, 1925)
   - A thin liquid film traps light exiting the rough substrate via **total internal reflection** beyond the critical angle at the water-air interface, bouncing it back into the sand for further absorption.
3. **Jensen, Legakis, & Dorsey (1999) — *Rendering of Wet Materials***
   - Couples a smooth air-water **surface film Fresnel/specular layer** with an internal **subsurface scattering** model, distinguishing materials that darken uniformly (sand, asphalt) from translucent ones (wet paper, cloth).

### Coupled Sand-Water, Erosion & Coastal Morphodynamics

- **Mei, Decaudin, & Hu (2007) — *Fast Hydraulic Erosion Simulation and Visualization on GPU***
  - **Venue:** Pacific Graphics 2007.
  - **Key idea:** Virtual-pipes shallow-water GPU model coupled with sediment transport capacity, dissolution, and deposition for interactive real-time terrain erosion.

- **Tampubolon, Gast, Klár, Fu, Teran, Jiang, & Museth (2017) — *Multi-species Simulation of Porous Sand and Water Mixtures***
  - **Venue:** *ACM Transactions on Graphics* (SIGGRAPH 2017).
  - **Key idea:** Two-phase **Material Point Method (MPM)** mixture theory modeling momentum exchange between porous sand and water (saturated/unsaturated transitions, landslides, debris flows). Offline/high-end reference.

- **Wu et al. — *Real-time Height-field Simulation of Sand and Water Mixtures***
  - **Key idea:** Uses height-field **single- and two-layer SWE** representations where water flow is coupled with deformable sand beds, demonstrating real-time beach waves eroding sand shapes, internal seepage erosion, and sand-dam breaching.

- **Xiao, Wang, Yang, Desbrun, & Li (2026) — *Volume-Preserving LBM-MPM Coupling for Air-Water-Sand Mixtures***
  - **Venue:** *ACM Transactions on Graphics* (SIGGRAPH 2026).
  - **Key idea:** Unifies a weakly-compressible two-phase **Lattice Boltzmann Method (LBM)** for air/water with **MPM** for granular sand, including water retention and volume conservation for accurate infiltration, mobilization, settling, and erosive collapse.

- **Werner & Fink (1993) — *Beach Cusps as Self-Organized Patterns***
  - **Venue:** *Science*, 260(5110), 968–971. DOI: `10.1126/science.260.5110.968`.
  - **Key idea:** Demonstrates via swash-zone simulation that rhythmic **beach cusps** emerge from internal morphodynamic positive/negative feedback between swash flow acceleration, alongshore surface gradients, and sediment transport—without needing pre-existing standing edge waves.

---

## 7. AAA Game & Industry References

- ***Sea of Thieves* (Rare, GDC / SIGGRAPH tech art talks):** Stylized open-world ocean built on Tessendorf FFT waves combined with GPU surface fluid simulation, custom foam blending, and interactive ship/shore displacement.
- ***Assassin's Creed III & IV* (Ubisoft):** Multi-layered water LOD transitioning from deep ocean to shallow shorelines, Beaufort-wind-scale parameterization, and backlit wave subsurface scattering approximations.
- ***Uncharted* Series (Naughty Dog, GDC — *Water Technology of Uncharted*):** Dynamic shoreline interactions, river rapids, and fluid/foam blending using flow maps and wave particle simulations.

---

## 8. Potential Future Directions for `UnrealShore`

1. **Finite-Depth TMA Spectrum (Bouws et al. 1985; Horvath 2015):** Replace or attenuate the offshore JONSWAP spectrum using depth-dependent Kitaigorodskii scaling and add Horvath's swell elongation control in `SwashFFT.usf` / `USwashWaterWaves`.
2. **BRDF Slope-Variance Filtering (Bruneton et al. 2010):** Upgrade simple distance roughness growth in `M_SwashOcean` with mip-aware normal variance / anisotropic roughness so low-angle golden-hour sun glints stay energy-conserving toward the horizon.
3. **Iribarren-Driven Breaker Zones & Plunging Sheets (Thürey et al. 2007):** Compute local $\xi_0$ from the sampled landscape gradient and incoming swell steepness to spawn Niagara spray/bubble bursts (Ihmsen et al. 2012 criteria) or localized plunging-sheet geometry on steep sandbars.
4. **SWE Solver Comparison (Kurganov-Petrova / Stelling & Zijlema):** Benchmark KP07 positivity-preserving fluxes for extreme shoreline slopes and consider optional dispersive surface-wave partitioning (Jeschke & Wojtan 2023) for sharper offshore-to-surf group behavior.
5. **Real-Time Swash Sediment Transport (Mei et al. 2007; Wu et al.):** Extend `SwashSandSim.usf` with suspended-sediment pickup/deposition capacity driven by SWE shear velocity so waves gradually carve berms, fill dug channels, and deposit swash bars.
6. **Physically Based Wet-Sand Darkening (Lekner & Dorf 1988; Jensen et al. 1999):** Replace linear albedo darkening in `M_SwashBeachLandscape` with a saturation-dependent internal-reflection darkening curve plus a smooth clear-coat/specular water film as pore saturation approaches 1.0.

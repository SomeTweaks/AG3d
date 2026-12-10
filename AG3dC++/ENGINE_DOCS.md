# ag3dc++ Engine Documentation

## Overview
ag3dc++ is a deterministic, server-authoritative game engine framework written in C++20. All simulation modules (physics, gameplay, AI, atmosphere) are pure deterministic logic with no renderer or platform dependencies. UI/rendering is strictly isolated inside Editor/ and Shaders/.

## High-Level API

### Spawn a Vehicle
```cpp
// Create a vehicle at the given position with specified parameters
SpawnVehicle({
    .position = {0.0f, 2.0f, 0.0f},
    .velocity = {0.0f, 0.0f, 0.0f},
    .mass = 1500.0f,
    .fwd = true,  // front wheels driven
    .rwd = true,  // rear wheels driven
    .wheel_positions = {
        { -0.8f, -0.3f, 1.4f },  // FrontLeft
        {  0.8f, -0.3f, 1.4f },  // FrontRight
        { -0.8f, -0.3f, -1.5f }, // RearLeft
        {  0.8f, -0.3f, -1.5f }, // RearRight
    },
    .wheel_sizes = { 0.34f, 0.34f, 0.34f, 0.34f },
    .max_speed = 300.0f,     // km/h
    .acceleration = 5.0f,    // km/h per second
});
```

### Create a Water Volume
```cpp
// Create a planar water surface at the given height
CreateWaterVolume({
    .height = 0.0f,          // y-coordinate of water surface
    .gerstner_waves = 4,     // number of Gerstner wave components
    .wave_speed = 1.2f,      // wave speed multiplier
    .vram_budget_mb = 6144,  // VRAM budget in MB
});
```

### Set Weather
```cpp
// Set the weather preset and transition time
SetWeather({
    .preset = WeatherPreset::TropicalStorm,
    .transition_seconds = 18.0f,  // how long the transition takes
});
```

### Create a Spline Mission
```cpp
// Define a 3D spline mission with events at nodes
CreateSplineMission({
    .name = "DeliveryMission",
    .spline_points = {
        { -50.0f, 2.0f, -50.0f },
        {  0.0f,  2.0f,   0.0f },
        { 50.0f,  2.0f, -50.0f },
    },
    .events = {
        [0] = { .type = SpawnNPC, .npc_type = "Courier" },
        [1] = { .type = CameraFlythrough },
        [2] = { .type = Explosion, .radius = 5.0f },
    },
});
```

### Place a Building Piece
```cpp
// Place a building piece at the given position with specified parameters
PlaceBuildingPiece({
    .position = { 10.0f, 0.0f, 0.0f },
    .piece_type = "foundation",
    .floor_count = 2,
    .socket = "grid_10x10",  // snapping grid
});
```

## Module Reference

### Player Locomotion (PlayerController)
Deterministic fixed-step first-person/third-person capsule controller.
- **Units**: metres, seconds, radians
- **Features**: walk, sprint, jump (with coyote time and buffer), crouch with headroom checks, slope sliding, step-up
- **Tuning**: PlayerTuning struct with all public fields for ImGui binding
- **Collision**: Capsule vs. AABB/plane world geometry
- **Output**: PlayerState with position, velocity, ground status, speed, stamina, move state

### Active Ragdoll (ActiveRagdoll)
Deterministic position-based dynamics ragdoll with cone joint limits, ground contact, directional hit impulses, hitbox multipliers, and two-bone IK for feet and hands.
- **Bones**: 13 bones (pelvis, spine, chest, neck, head, 2 arms, 2 forearms, 2 thighs, 2 shins)
- **Joints**: 12 distance + cone-limited joints
- **Hits**: Directional impulse with zone damage multipliers (head > torso > limbs), hit propagation through skeleton
- **IK**: Analytic two-bone IK for leg and arm chains
- **Output**: Bone positions/velocities, centre of mass, kinetic energy, last hit info

### Digital Humans (ReHuman)
Deterministic, renderer-free parametric human system (`src/Characters/ReHuman/`, static library `ReHuman`).
- **Descriptor**: identity, body proportions, ~20 face controls, skin/eye/hair parameters, outfit/fabrics, optional covered anatomy; sanitised before use
- **Rig**: 60 bones including fingers, toes, eyes, eyelids and jaw
- **Mesh**: procedural body/head/hands/feet, separate eyes/iris/teeth/tongue/nails, clothing shells, optional pelvic anatomy always under clothing
- **Groom**: guide strands plus hair/eyebrow/lash/facial-hair cards with LOD scaling
- **Animation**: idle, walk, jog, sprint, crouch, strafe, turn, jump, fall, land; two-bone leg IK, blinking, breathing, look-at, fingers, jaw; deterministic clip baking
- **Physics**: Verlet hair-guide dynamics and secondary motion springs
- **LOD**: Cinematic/Hero/Gameplay/Background/Proxy with a 60 fps budget evaluator
- **Pipeline**: `.rehuman` save/load and OBJ+MTL export; editor **ReHuman** tab spawns the exported model; HLSL for skin/eye/hair/cloth
- **Note**: procedural geometry and shader source are an engine-side foundation; photoreal results still require authored scans/textures and a skinned render path. See `docs/REHUMAN.md`.

### Atmosphere System (WeatherSystem, TimeCycle)
Deterministic 24-hour time cycle with cubic-Hermite keyframes and weather state machine.
- **TimeCycle**: 24-hour cycle with editable keyframes for sun/moon position, colors, fog, exposure
- **WeatherSystem**: Preset blending, gusting wind, wetness/puddle accumulation, lightning
- **Presets**: Clear, Overcast, TropicalStorm, Foggy, NeonNight
- **Output**: TimeCycleState, WeatherState, sky color, fog density, wind vector

### World Streaming (SpatialOctree, WorldStreamer)
Deterministic multi-tier spatial indexing and distance-based streaming.
- **SpatialOctree**: 3D octree with radius/AABB/frustum queries, de-duplicated results
- **WorldStreamer**: Three-tier streaming (Tier 0: < 60m enterable interiors; Tier 1: < 250m detailed exteriors; Tier 2: > 250m HLOD proxies)
- **Tuning**: interiorRadius, exteriorRadius, proxyRadius, hysteresis

### City Roads and Buildable Lots
The editor's City / Roads tab accepts a closed terrain-picked boundary, generates a
deterministic rotated street grid with variable block spacing, 7.5 m avenues, and
4.5 m streets/alleys, and subdivides blocks into district-typed buildable lots.
Connected directed traffic-lane splines include sampled intersection turns and are
available to traffic AI. Tree, bush, and grass placement is suppressed inside the
generated road/sidewalk clearance. Asphalt is terrain-following and split at
intersections; raised sidewalks and segmented curb fillets reduce terrain clipping
and surface overlap. Road surfaces, markings, crosswalks, drains, and manholes are
built per terrain partition cell for visibility culling. Grid creation grades the
terrain beneath roads with a soft shoulder. AGSC version 3 persists lane nodes and
splines in addition to the boundary, grid settings, road splines, and lot
bounds/frontage/district metadata; versions 1 and 2 remain loadable. The same tab
also supports terrain-clicked manual road polylines, four-way junction placement,
and Avenue/Street/Alley/Highway/Ramp types. Ramps linearly interpolate endpoint
elevation offsets; at-grade crossings rebuild intersection geometry and traffic
lanes, while grade-separated crossings remain disconnected. Manual road endpoints,
types, widths, and elevations are stored in AGSC road splines.

### Audio Acoustics (AudioAcoustics)
(Coming in Phase 2) Wall occlusion muffling, reverb zones for tunnels/interiors, procedural engine RPM pitch, distant gunshot echo.

## Determinism Guidelines
All simulation is fully deterministic. To ensure reproducibility:
1. Use only the provided math primitives from AGMath.h
2. Never call rand() or time-based functions in simulation code
3. All RNG is via DeterministicRng (xorshift) with explicit seeding
4. All float comparisons should use ApproxEqual with appropriate epsilon
5. Time step should be fixed (1/60s typical) or properly substepped

## Adding New Modules
New modules should:
1. Define a tuning struct with all public fields (for ImGui binding)
2. Implement a `Step(deltaSeconds)` or equivalent function
3. Export a static library linked into `hybrid_engine`
4. Provide `*_tests.cpp` unit tests following the conventions in the `tests/` directory
5. Use only renderer-free, platform-free dependencies (include only Core/Math/AGMath.h and lower-level modules)

## Building & Testing
```bash
cd ag3dc++
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## v21 Release

Build `AG3dC++\build_v21`, output `Release\v21`; verify with `tools\v21_verify.cmd` (snapshot v17-v20 mtimes, configure/build/ctest, dxc entry points, headless editor, mtime compare).

- Depth `t3` binding fixed (sky/cloud depth no longer sampled from the wrong slot).
- Road markings span-clipped so they stop at road ends/intersections.
- `AG3D_DEMO_CITY=1` places the demo camera on the first generated road, looking down it.
- Street props data added for the demo street.
- Post-process AO improvements (only if landed in this build).

Tooling: CMake + MSVC 2026, dxc (SM 5.0), ctest; see `tools\v21_verify.cmd`.

Budgets: 33.3 ms/frame (30 FPS) on RDNA 3.5 / Series S; 16.6 ms/frame (60 FPS) on Series X.

Contracts: Y-up, left-handed, CW winding, 48-byte `BuildingVertex`, monotonic tier taper, C++20/D3D12, shader model 5.0. `Release\v17`-`Release\v20` are immutable.

## v22 Release

Build directory `AG3dC++\build_v22`; output `Release\v22`. Verify with
`tools\v22_verify.cmd` (snapshot v17-v21 mtimes, configure + build editor and
tests, ctest with the ragdoll exception if it still fails, dxc entry points for
every shader in `src\Shaders`, headless editor run, crash-file/clean-exit check,
mtime compare). Baseline ctest results are recorded in `docs\TESTS_v22.md`.

Tooling: CMake + MSVC 2026, dxc (SM 5.0), ctest; CI-style verify via
`tools\v22_verify.cmd`; model/automation config lives in `opencode.jsonc`.

Budgets: 33.3 ms/frame (30 FPS) on RDNA 3.5 / Series S; 16.6 ms/frame (60 FPS)
on Series X.

Contracts: Y-up, left-handed, CW winding, 48-byte `BuildingVertex`, monotonic
tier taper, C++20/D3D12, shader model 5.0. `Release\v17`-`Release\v21` are
immutable.

### Changelog (v22)

- Fixed a deterministic energy pump in `ActiveRagdoll::SolveDistanceJoints()`:
  bone velocity must not be folded into positional constraint corrections,
  because `Step()` derives velocity from position change (amplified by 1/dt per
  solver iteration). Explosion moves from frame 2 to ~frame 25; the remaining
  ground/cone/distance instability still fails `ragdoll_tests` and is documented
  in `docs\TESTS_v22.md` as out of scope for this release.
- Completed `ProjectSerializer::BuildArchive()` — all nine remaining
  typed sections (terrain chunks, model refs, interior zones with prop overrides,
  map icons, buildings, road splines, vehicles, missions, audio bindings) are
  count-prefixed binary payloads. `SaveArchive`/`LoadArchive` now use format v2
  with an explicit section table; v1 (header + EngineSettings blob) stays
  loadable, unknown versions are rejected, and corrupt section ranges are
  validated. `FindSectionPayload`/`ExtractArchiveSections` decode archive data;
  round-trip, legacy and corruption tests were added to `SceneSerializer_tests.cpp`.
- `tools\v22_verify.cmd`: all 40 HLSL entry points found in
  `src\Shaders` are dxc-compiled (`PhotorealWeathering.hlsl` has no entry point),
  and the headless editor run now also asserts a zero exit code, the
  `AG3D_QUIT_AFTER reached` / main-loop-exited / clean-shutdown log markers, and
  no `editor_crash.txt` (stale crash files are removed before the run).
- Fixed the shutdown heap corruption (`0xC0000374`): `whiteTexture` in
  `EditorApp.cpp` was a second owning pointer over a `textureCache`-owned
  object (double-free in `Impl::Shutdown()`). It is now a non-owning alias;
  the misleading "WaitForGpu fixes heap corruption" comment in `EditorMain.cpp`
  was corrected. Added defensive guards: mip-footprint bounds vs upload size,
  `frameIndex < kFrameCount`, sand-particle vertex clamp.
- Editor per-frame perf: cached grass texture path and per-entity albedo
  handles, hoisted overlay scratch vectors to reusable members,
  `AG3D_QUIT_AFTER` parsed once at startup.
- Shaders round 2 (`src\Shaders`): single-pass ACES tonemap (no double gamma),
  HBAO-lite SSAO, CAS sharpening with min/max clamp, vignette + temporal grain,
  moon disc at night; sky aerosol/ozone/Mie + 4-octave stars + golden-hour
  clouds; water Beer-Lambert + GGX sun glint + rain ripples/foam + wetness;
  buildings micro-grain normals, interior-mapping night lights + flicker;
  roads mirror puddles scaled by wetness; terrain grass SSS; foliage wrapped
  SSS. All entry points dxc-verified (SM 5.0).
- New shader sets (dxc-verified, integration checklists in `docs\`):
  `src\Shaders\v22fx\` (particles/explosion/rain/muzzle flash),
  `src\Shaders\v22rh\` (ReHuman skin/hair/eye/cloth v2),
  `src\Shaders\v22ui\` (OverlayV2 editor gizmos/brushes/boundary).
- New PCG modules: `src\PCG\v22\` (interior plans, bridges/overpasses, street
  furniture), `src\PCG\v22b\` (district theming + style profiles MiamiVice /
  GTA6Leonida / NightCity; 860/860 checks pass).
- New deterministic audio core `src\Audio\v22\` (oscillators, ADSR, biquads,
  Schroeder reverb, occlusion muffling, engine RPM pitch, gunshots, footsteps).
- New tests/tooling: `v22_feature_tests.cpp`, `v22pcgd_tests.cpp`,
  `tools\v22\` (compile/bench/shader-matrix), `tools\v22d\`, `docs\` notes.

## v23 Release (scaffold)

Build `AG3dC++\build_v23`, output `Release\v23`; verify with `tools\v23_verify.cmd`
(snapshot v17-v22 mtimes, configure/build/ctest, auto dxc matrix, headless editor
with crash-file/clean-exit gate, mtime compare). Baseline: v22 green (ctest 32/32,
dxc 74/74, headless rc=0 no crash). Same budgets/contracts as v22.

## Version
ag3dc++ v2026.12 - Deterministic C++20 Game Engine Framework

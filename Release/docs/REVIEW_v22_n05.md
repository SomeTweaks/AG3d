# AG3D v22 n05 Review Report

**Scope:** ROUND 8 - DETERMINISM sweep across **all of `AG3dC++\src\`** (150 files),
one file per step, plus full dump re-read (`Release\dumps\dump1/2/3.txt` -
46,626 / 49,059 / 51,731 lines, 285 embedded files inventoried and
machine-diffed against disk) and a security pass (ROUND 2).
**Test artifact:** `AG3dC++\v22r_n05_tests.cpp` (new, standalone; 4112 checks,
**0 failures**, 3 documented deviations).
**Report file:** `Release\docs\REVIEW_v22_n05.md` (this file only).

## Dump coverage note

All 285 embedded files were extracted and byte-compared against disk:
**255 byte-identical**, 30 drifted (16 engine `src\` files). The drifted
files are the **newer** versions on disk (post-dump fixes: SpatialSpline
last-segment endpoint, BallisticsV22 marched sweep, DistrictTheming weighted
sampling, PropLibrary weight truncation, WheelSlicer bounds guard,
InteractiveWorldMap length-prefixed ids, GridNav by-value cache Lookup,
GameplayCamera dt clamp, EditorMain crash-handler snprintf). All findings
cite the **current on-disk files** (authoritative).

## Method (ROUND 8 - determinism, all src\)

- Pattern sweep over all 150 `src\` .cpp/.h: `std::rand`, `srand`,
  `time()`, `<random>` engines, `unordered_*` iteration, `std::sort`
  comparators, clocks, threads, `static` state, `powf/long double`.
- End-to-end read of every small/medium file (<= ~1000 lines) in
  Core, World, PCG, Physics, AI, Gameplay, Camera, Environment, ReHuman,
  Assets, Audio, Renderer, Editor tools.
- Targeted reads of every flagged site in the six large files
  (`EditorApp.cpp` 13.9k, `BuildingGenerator.cpp` 4.2k,
  `CityRoadGridGenerator.cpp` 1.9k, `ReHumanMesh.cpp` 1.8k,
  `TrafficVehicle.cpp` 1.2k, `EditorMain.cpp` 1.5k).
- Shaders scanned for GPU non-determinism (`groupshared`, `Interlocked`,
  wave ops): **zero hits** - no race patterns in any of the 30 .hlsl/.hlsli.

## Findings (ROUND 8 - determinism)

### DET-1 (MEDIUM) - SpatialSpline first-segment clamp still drops p[1]
- Files: `src\Core\Spline\SpatialSpline.cpp:168-173` (PointOnSegment) and
  `:209-213` (TangentOnSegment); header doc `SpatialSpline.h:29-30`.
- e04 S1 was only half-fixed on disk: the last segment now ends on
  `p[last]` (`:181`, `:220` - correct), but the first-segment window is
  still `(p0, p1, p2, p3) = (p[0], p[0], p[2], p[3])` - it skips `p[1]`
  inside the first span, so the curve overshoots toward `p[2]` for
  `t in (0, 1/(n-1))` and the tangent is discontinuous at `t = 1/(n-1)`
  (left limit p[2], right value p[1]). Endpoint contract itself holds
  (`Evaluate(k/(n-1)) == p[k]` verified in `v22r_n05_tests` D3).
- Fix plan: first-segment window must be `(p[0], p[0], p[1], p[2])`, i.e.
  `p2 = p.size() > 2 ? p[1] : p[1]` -> `p2 = p[1]`, `p3 = p[2]` (mirroring
  the fixed last-segment clamp). Keep the endpoint regression checks.

### DET-2 (MEDIUM) - ProceduralAnimator.cpp: every function signature is inside a comment
- File: `src\Gameplay\Animation\ProceduralAnimator.cpp:10, 38, 44, 51, 77,
  199, 295, 304`.
- Each definition reads
  `// ---------...---------ProceduralAnimator::Advance(float dt)` - the
  banner comment swallowed the newline before the signature, so the
  translation unit cannot compile (orphaned mem-initializers/bodies).
  The file is necessarily excluded from every build; the post-dump gait
  double-step fix present in the bodies is **dead code**, and adding this
  file to CMake will break the build.
- Fix plan: insert newlines after each banner line (restore the 8
  signatures), add the file to the test build, and extend
  `v22r_n05_tests` with an Advance() reproducibility check.

### DET-3 (MEDIUM) - TerrainSystem::FlattenRoad flattens in the wrong place
- File: `src\World\Terrain\TerrainSystem.cpp:380`.
- `samplePos = p0 + dir * (i * segLen / (roadSpline.size() - 1)) + right * offset`
  uses the **segment index** `i` as the along-segment distance. The
  intended parametrization is inside segment `i`: `lerp(p0, p1, s)`.
  As written, every segment's flattening strip stays within
  `(i * segLen / (n-1)) <= segLen` of `p0` - for long splines the road is
  only flattened near each segment start, and terrain elsewhere is left
  untouched (silent wrong edit; deterministic but incorrect).
- Fix plan: compute `samplePos = p0 + (p1 - p0) * s + right * offset` for
  `s in [0,1]` over `numSamples`, and loop segments as today. Add a
  heightmap regression test on a synthetic 3-point spline.

### DET-4 (MEDIUM) - TerrainSystem.h declares three functions defined nowhere
- Files: `src\World\Terrain\TerrainSystem.h:53` (`SampleHeightLocal`),
  `:76` (`GetChunkIdForPosition`), `:87` (`BuildCoastline`).
- No definitions exist anywhere in the tree (grep over all .cpp; only a
  comment in `v22r_e12_tests.cpp:414` notes it). Same linker-trap class
  as e04 RC1 (RockstarCamera). First caller gets LNK2019.
- Fix plan: implement (SampleHeightLocal is trivial bilinear over the
  chunk heightmap) or delete the declarations.

### DET-5 (LOW) - NextInt / Range modulo bias
- Files: `src\Core\Math\AGMath.h:894-900`, clone
  `src\PCG\BuildingGenerator.cpp:130-134`.
- `NextUInt32() % span` introduces modulo bias (2^32 not divisible by
  most spans). Deterministic but statistically skewed; two more clones of
  the same pattern exist in `AIMath.h:142-166` (NextInt absent there).
- Fix plan: Lemire's multiply-shift
  (`(uint64_t)NextUInt32() * span >> 32`) in one shared header; or accept
  and document.

### DET-6 (LOW) - DistrictTheming::SelectArchetype dead fallback + zero-weight tail
- File: `src\PCG\v22b\DistrictTheming.cpp:288-309`.
- The post-dump weighted-sampling fix is present and correct, but the
  final `return static_cast<BuildingArchetype>(kArchetypeCount - 1);`
  (:299) makes the "largest weight" fallback below it (:300-309) dead
  code. If float rounding makes `r == total`, the caller receives the
  **last** archetype even when its weight is 0.0f.
- Fix plan: return the pre-computed `best` (largest-weight index) instead
  of `kArchetypeCount - 1`, delete the dead lines.

### DET-7 (LOW, security-adjacent) - EngineSettings blob padding is indeterminate
- File: `src\Core\ProjectSerializer\ProjectSerializer.cpp:591-606`
  (e04 PS1 still open).
- `SerializeEngineSettingsPayload` memcpy's the whole struct including
  padding bytes; padding is indeterminately valued, so two saves of an
  identical EngineSettings can produce different `.agproj` bytes - a
  hard reproducibility violation for archived projects, in addition to
  the e04 versioning/bool-UB issues.
- Fix plan: field-wise serialization + `settings_payload_version` (e04
  PS1 plan), which also removes the padding from the format.

### DET-8 (LOW) - EngineSettings float persistence still lossy/locale-bound
- File: `src\Core\EngineSettings\EngineSettings.h:151-231` (e04 E2 open).
- 6-significant-digit `operator<<` writes break bit-exact round-trip and
  depend on the global locale. `QualityPresets.cpp:139-153` already has
  the exact shortest-round-trip formatter to reuse.

### DET-9 (INFO) - Four parallel math/RNG stacks
- `Core\Math\AGMath.h`, `World\Streaming\WorldMath.h`,
  `AI\AIMath.h`, `PCG\BuildingGenerator.cpp:110-140` (+ the
  `LandscapeVector3/Plane` trio in
  `World\Terrain\LandscapeWorldPartition.h:9-23`).
- Streams are deliberately identical (xorshift32, seed 0 -> 0x6D2B79F5;
  see BuildingGenerator.cpp:113-115) and the n05 tests pin the AGMath
  stream. Risk is future divergence; consolidate on AGMath when touched.

### DET-10 (INFO) - Stale/vestigial artifacts
- `src\PCG\BuildingGenerator.h:37` includes `<random>`; unused (custom
  xorshift32 only).
- `src\World\Pathfinding\v22\GridNav.h:101` says tie-breaking is
  "via a seeded DeterministicRng"; the implementation ignores rng and uses
  insertion-order tie-breaks (GridNav.cpp:159, verified by test D5).
- `src\World\Terrain\TerrainSystem.h:9` includes `<unordered_map>` while
  the only container is `std::map` (:62).
- `src\World\Terrain\TerrainSystem.cpp:440` `SampleWorldHeight` hides a
  function-local `static TerrainSystem` (read-only after init; hidden
  global singleton contrary to the engine's no-static-state convention).

## Verified deterministic (no findings)

Core: AGMath (RNG/matrices/intersections), QualityPresets (const tables,
snprintf round-trip), SceneSerializer (fixed field order, NaN rejection,
AGPAK directory order preserved), ProjectSerializer sections (std::map
overrides), SpatialSpline event order (placeholder comparator is a valid
weak ordering). World: WorldStreamer (every unordered_map pass followed by
id-sort :209-214/:264/:220-224), SpatialOctree (sort+unique :339),
GridNav (integer costs, insertion-counter tie-break :177-179, by-value
cache copy :286), InteractiveWorldMap (vector order; dump-era dangling
pointer bug fixed on disk), LandscapeWorldPartition, WorldMath.
PCG: BuildingGenerator (single xorshift32 from params.seed, fixed loop
order, per-damage-counter debris re-seed :3866, GenerateCity :4088-4166),
CityRoadGridGenerator (all randomness = stateless salted Hash01; sort
comparators are valid strict weak orderings), DistrictTheming,
CityStyleProfile, PropLibrary, StreetFurniture, BridgeGenerator,
InteriorGenerator. Physics: ActiveRagdoll, BuoyancyV22 (fixed substeps,
vector-order samples), ReHumanPhysics (clamped-dt Verlet, finite guards).
AI: Perception (threat tie-break by id :228), TaskFSM, PopulationSpawner
(seeded rng, deterministic despawn order), RoadNetwork (traffic lights
from accumulated sim timer, not wall clock), TrafficVehicle (per-vehicle
seeded rng :72, sticky reservation owner :709-754).
Gameplay: BallisticsV22 (fixed-timestep accumulator, marched sweep +
compile-time 12-step bisection, quantized history hash, tracer wobble =
f(seed, tick)), WeaponTuningV22 (tables), GameplayMath, Projectile, Weapon,
Explosion, MissionRunner, PickupSpawner, BaseBuilding (m_gridHash is a
lookup-only cache), ProceduralAnimator (bodies; see DET-2).
Environment: TimeCycle (curves + celestial math, no wall clock),
WeatherSystem, AtmosphereMath. Camera: CameraMath, GameplayCamera (disk
dt-clamp present), CameraEffects. ReHuman: Skeleton/Animator/Groom/
Materials/Lod/Serializer/Character - deterministic; ReHumanMesh weight
sorts (:200, :271) are per-binary deterministic (INFO: tie-break by bone
index would make generated assets cross-compiler stable). Audio:
SoundManager, AudioV22 - no rng/time. Assets: ModelImporter. Editor:
EditorApp content sort (:4972) and road-cut sorts (:6870, :13184) valid;
cloud-noise worker threads write disjoint z-slices of pure per-voxel
functions (:3617-3667) - bit-identical output for any worker count;
EditorMain clocks used only for pacing/profiling; sim dt is caller-fed.
Renderer: D3D12Device, Renderer, DebugLineBatcher. Shaders: no
groupshared/Interlocked/wave hazards.

## Test results (v22r_n05_tests.cpp)

Build (from `AG3dC++\`, MSVC 2022):
`cl /nologo /std:c++20 /EHsc /O2 /I . /I src v22r_n05_tests.cpp
src\PCG\BuildingGenerator.cpp src\World\Pathfinding\v22\GridNav.cpp
src\Core\Spline\SpatialSpline.cpp src\Gameplay\Weapons\v22\BallisticsV22.cpp
src\Physics\PropDestruction\PropDestruction.cpp src\Core\SceneSerializer.cpp
src\World\Map\InteractiveWorldMap.cpp`
Result: **4112 checks, 0 failures** (exit 0). Covered:
- D1: `DeterministicRng` stream equality + zero-seed mapping + `NextFloat01`
  range over 4096 draws (AGMath.h:872-907).
- D2: `NextInt` range coverage (soft bias check, cf. DET-5).
- D3: spline endpoint contract `Evaluate(k/(n-1)) == p[k]`, `Evaluate(1)`
  ends on the last control point (last-segment fix verified; first-segment
  interior deviation documented as DET-1).
- D4: `cascade_split` with a 3-element array parses without throwing -
  this **retracts** the count-based throw hypothesis; the real throwing
  triggers of the unguarded `std::stof` chain are `[]`, `[,]` and any
  non-numeric value (E1 class, EngineSettings.h:264-274, 246-310).
- D5: GridNav A* reproducible and consumes **no** rng (insertion-order
  tie-break), GridNav.cpp:159.
- D6: BallisticSim two-replay quantized history-hash equality over 120
  fixed ticks (BallisticsV22.cpp:430-447).
- D7: const `CheckBreak` callable with hidden `mutable` mutation
  (PropDestruction.h:66 - SEC-N2).
- D8: `Building::Generate` bit-identical LOD0 vertices/indices for equal
  (style, seed, footprint, floors).
- S1: DistrictStyle 0..13 round-trips through AGSC save AND load
  (disk SceneSerializer.cpp:626 accepts the v22 range; e04 SS2 load-half
  is fixed on disk - save-side asymmetry for style > 13 remains).
- S2: hostile `.map` (count = 0xFFFFFFF0) reaches `resize` before any
  bounds/stream validation (SEC-N1; documented, exception caught).

## ROUND 2 - Security pass

Untrusted inputs reaching the audited surfaces: `.AGSC`, `.AGPAK`,
`.agproj`, `settings.ini`, preset INI, `.map` (world map), base-building
save files, OBJ/GLB via ModelImporter. Core serialization remains
strongly hardened (bounds-checked readers, magic+version+exact-size
headers, 2 GiB caps, AGPAK overlap detection). New/open gaps:

### SEC-N1 (MEDIUM) - InteractiveWorldMap::LoadMap trusts file counts
- File: `src\World\Map\InteractiveWorldMap.cpp:84-109`.
- `f.read(count)` is unchecked, then `m_icons.resize(count)` executes
  before any validation (:87-89); `labelLen` is likewise unbounded
  (:92-94) and `&label[0]` is taken on a possibly-empty string; no
  magic/version header, no trailing-byte check, native-endian raw floats.
  A hostile/currupt `.map` can demand a multi-GB allocation or leave the
  stream failed mid-loop with partially-resized state.
- Fix plan: cap count (e.g. 1e6) and labelLen/idLen (1 MiB as already
  done for id at :98), check `f` after every read, add a 4-byte magic +
  version, and clear `m_icons` on any failure (already done for the id
  path).

### SEC-N2 (LOW) - PropDestruction::CheckBreak mutates through const
- Files: `src\Physics\PropDestruction\PropDestruction.h:66`
  (`mutable float m_crackProgress`), `.cpp:31-37`.
- A const query accumulates crack progress via the mutable member; two
  concurrent callers race (UB), and the API hides a state change behind a
  read-only signature.
- Fix plan: split `CheckBreak` (pure) from `AccumulateCrack` (mutating),
  or drop `mutable` and make the mutation explicit.

### SEC-N3 (LOW) - BaseBuilding::SaveBase packs raw float bit patterns
- File: `src\Gameplay\Building\BaseBuilding.cpp:101-120` (+ load path).
- `reinterpret_cast<const uint32_t*>(&piece.position.x)` writes float
  bits without any finite check; a NaN position round-trips and later
  poisons placement math. Fixed 256-piece cap silently truncates
  (`piecesToPack`, :98-99) without an error return.
- Fix plan: `std::memcpy` + `isfinite` rejection on save; error return
  when `m_pieces.size() > maxPieces`.

### SEC-N4 (carry-over, still open) - Editor resolveAsset accepts absolute/UNC paths
- `src\Editor\EditorApp.cpp:5572-5603` (e04 SEC-1): unchanged; crafted
  AGSC entity paths still direct loaders at arbitrary existing files.

### SEC-N5 (carry-over, still open) - SceneSerializer allocation amplification
- `src\Core\SceneSerializer.cpp:500-513` (roads), `:515-533` (city lots),
  `:617-644` (building impacts): `resize` before read with per-category
  caps only; the lane-spline running-total pattern (:592-608) should be
  applied to all three (e04 SS1).

### SEC-N6 (carry-over, narrowed) - AGSC save/load style asymmetry
- e04 SS2: the **load** side now accepts DistrictStyle 0..13
  (`SceneSerializer.cpp:624-626`), but **save** still accepts any u32
  style (SerializeScenePayload writes `building.style` unvalidated,
  :380-394) and negative `floors` (written as u32, :389) - a document can
  still be saved and then rejected by `floors > 256` / `style > 13` on
  load. Apply the same bounds in SerializeScenePayload.

Security verdict: no memory-unsafety found in the deterministic Core/PCG
parsers; the realistic risks are DoS-by-allocation (SEC-N1, SEC-N5) and
path-based file access (SEC-N4).

## ROUND 3 - Cross-cutting consistency sweep

- Declared-vs-defined: `TerrainSystem.h` trio (DET-4) and the known
  RockstarCamera stub (e04 RC1) are the only linker traps found; all
  other `src\` header declarations have definitions in-tree.
- `<random>` include (DET-10) is the only third-party engine dependency
  in the deterministic PCG path; no engine file calls `std::rand`,
  `srand`, `time()`, `GetTickCount` or `random_device` (sweep over all
  150 files; only EditorMain uses `QueryPerformanceCounter` /
  `steady_clock` for pacing and profiling logs, never for simulation
  state).
- Threads: the only worker pool is the EditorApp cloud-noise generator
  (disjoint writes, deterministic output); `EditorMain`'s crash handler
  writes only to the log buffer. No simulation module spawns threads.
- Locale: `QualityPresets` is locale-free by design (snprintf/strtof +
  classic-locale assumption documented at :138); `EngineSettings`
  save/load and `InteractiveWorldMap` remain locale/endian-sensitive
  (DET-8, SEC-N1/N3).
- FP environment: no `/fp:fast` in any `tools\*.cmd` build script
  (checked v21_verify.cmd, v22_verify.cmd, v22\compile_v22_tests.cmd,
  v22d\run_tests.cmd, v22e\run_all.cmd); test builds use default
  `/fp:precise`. Cross-compiler bit-exactness relies on the quantized
  history-hash approach (BallisticsV22) - recommend the same quantize
  helper for any future golden pins (GridNav `FNVHash` already hashes
  the raw grid bytes, which is exact).

## ROUND 4 - Exhaustion confirmation

- All 150 `src\` files pattern-swept (rand/time/unordered/clock/thread/
  static/sort); every flagged site was read in context.
- End-to-end reads this round: Core (14/14), World (17/17), PCG (16/16),
  Physics (15/15), AI (12/12), Gameplay (20/20), Camera (6/6),
  Environment (6/6), Assets (2/2), Audio (4/4), Renderer (3/3),
  ReHuman (18/18), Editor tools (4/4) + flagged sites of EditorApp.cpp,
  EditorMain.cpp; 30/30 shader files scanned.
- Vendored third-party (`imgui*`, `imstb_*`, `stb_image.h`) and
  `Website\*.html`/`docs\*.md` are out of scope for engine determinism
  and were not line-audited (inventoried in the dumps).
- Dumps 1-3: 285 embedded files inventoried; 255 byte-identical to disk,
  30 drifted (16 engine files - disk newer, fixes noted above).
- Beyond the findings above and the e04 carry-overs, no further
  determinism defects found in `src\`. Rounds close: exhausted.

## Summary

Round 8 (determinism) + security re-pass produced **9 new/carry-over
actionable findings**: 3 MEDIUM (DET-1 spline first-segment clamp,
DET-2 ProceduralAnimator comment-swallowed TU, DET-3 FlattenRoad wrong
parametrization), 3 MEDIUM-adjacent (DET-4 undefined trio, SEC-N1 map
loader counts, SEC-N5 scene allocation amplification), 8 LOW/INFO
(DET-5..10, SEC-N2/N3/N4/N6). Highest-priority fixes:
(1) restore ProceduralAnimator.cpp signatures and wire it into a build
(DET-2) - the file is silently dead today;
(2) TerrainSystem FlattenRoad parametrization (DET-3) + the three
undefined TerrainSystem functions (DET-4);
(3) SpatialSpline first-segment clamp (DET-1);
(4) bound InteractiveWorldMap::LoadMap counts (SEC-N1);
(5) running-total allocation caps in SceneSerializer (SEC-N5).
The engine's determinism discipline is otherwise strong and uniform:
stateless salted-hash randomness, seeded xorshift32 everywhere, sorted
unordered-container outputs, fixed timesteps, quantized golden hashes.
Test harness `v22r_n05_tests.cpp` (4112 checks / 0 failures / 3
documented deviations) should be added to the CMake test target so the
D3/D5/D6 replay contracts fail CI on any regression.

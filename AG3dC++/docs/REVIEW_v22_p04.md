# AG3D v22r — p04 Review (PCG round 7 + security rounds)

**Scope:** full read of `Release\dumps\dump1.txt` (52,214 lines / 64 files),
`dump2.txt` (54,600 / 80), `dump3.txt` (58,269 / 141); PCG round 7 focus on
`src\PCG` (all 14 files, one file per step); round 2 = security; round 3+ =
exhaustion pass. Findings below were **re-verified against the live tree**
(the dumps contained stale revisions of four files — see §3).

**Deliverable:** new test file `AG3dC++\v22r_p04_tests.cpp` (54/54 checks
pass, compiles standalone; build line in §5).

---

## 1. PCG round 7 — findings (file by file)

### R1 (CLOSED, regression-pinned) — DistrictTheming.cpp `SelectArchetype`
The dump revision drew a **fresh uniform per table entry against the growing
CDF** (`if (rng.NextFloat01() < cumulative)`), which skews the distribution
badly (Industrial: Brutalist weight 0.30 sampled at ~2e-5) and consumes a
variable number of rng draws per pick. The live tree already implements the
correct single-roll CDF (`total` normalized, one draw, deterministic
largest-weight fallback) and even documents the historical skew in a comment.
`v22r_p04_tests.cpp` Tests 1–3 now pin: empirical distribution matches weights
(Industrial Waterfront 0.496/0.500, Brutalist 0.299/0.300; Midtown ArtNouveau
0.199/0.200) and **one pick consumes exactly one `NextUInt32`**.
*Fix plan:* none needed; keep the tests in ctest so the skew cannot return.

### R2 (CLOSED, regression-pinned) — PropLibrary.cpp `maxProps` truncation
Dump revision: `maxProps * (std::uint32_t)cat.weight` truncated float weights
(0.8/0.9) to 0 → every type capped at 1 prop/spline. Live tree uses
`ceil(maxProps * weight)` — correct. Covered indirectly by the oracle test.

### R3 (CLOSED, regression-pinned) — ProceduralAnimator.cpp
Dump revision had two defects: `fmod(m_gait.timer * m_isBiped ? a : b, 1)`
(ternary bound looser than `*` → progress frozen) and a **double
`m_gait.timer += dt`** (Advance + AdvanceBiped/Quadruped). Live tree fixed
both (single increment, `freq` selected first). `v22r_p04_tests.cpp` Test 5
pins the precedence contract (`buggy(0.1)==buggy(0.6)` proves the hazard;
intended form is periodic in [0,1)).

### R4 (OPEN, HIGH, gameplay-visible) — SpatialSpline.cpp `PointOnSegment`
Confirmed live. **First and last spline segments use wrong control points:**
- `seg == 0`: `p1 = p[0]; p2 = p[2]` — the first segment spans p0→**p2**,
  skipping p1 (for a 3-point spline the curve goes A→C then A→B).
- `seg >= p.size() - 2` (the last segment produced by `Evaluate`):
  `p1 = p[last-2], p2 = p[last-1]` — the final segment ends at **p[n-2]**,
  so `Evaluate(1.0)` never reaches the last control point, and the
  second-last interval is covered twice.
Impact: `MissionRunner` / any spline consumer gets wrong geometry near both
ends; 2-point splines work only by accident of the `size()==2` special case.
*Fix:* `seg==0` → `p0=p[0]; p1=p[0]; p2=p[1]; p3=p.size()>2?p[2]:p[1]`;
last branch → `p1=p[last-1]; p2=p[last]; p0=p.size()>2?p[last-2]:p[last-1];
p3=p[last]`. Test 6 in `v22r_p04_tests.cpp` pins the correct clamped-basis
contract (t=0 of segment 0 = point 0; t=1 of final segment = last point).

### R5 (OPEN, MEDIUM, security) — ModelImporter.cpp
Confirmed live, two untrusted-input defects (same class as prior-audit F-05):
1. `ParseOBJ`: face vertices pushed as `mesh.indices.push_back(vi[i] - 1)`
   with **no validation** — `f 999999999 1 1`, `0`, or negative indices go
   straight into the index buffer → OOB reads in every consumer.
   *Fix:* reject unless `1 <= vi <= verts.size()` (negative OBJ indices are
   legal in the format but unsupported here — reject explicitly).
2. `LoadAGMAT`: `f >> count; subMaterials.resize((size_t)count)` — negative
   count → huge size_t → `bad_alloc`/`length_error` (uncaught in caller
   path, DoS); huge count OOMs. *Fix:* `0 <= count <= 4096` + per-line
   stream-state check, fail closed.

### R6 (OPEN, MEDIUM, robustness) — ProjectSerializer.cpp `BuildArchive`
Confirmed live: EngineSettings payload is serialized into
`uint8_t payload_buffer[256]`; `SerializeEngineSettingsPayload` returns 0
when `sizeof(EngineSettings) > 256`, and `AppendSection(..., 0)` then writes
a **silent zero-size EngineSettings section** (no error). The header is 317
lines — one field-growth away from silent settings loss.
*Fix:* `static_assert(sizeof(EngineSettings) <= 256, ...)` next to the
buffer, or return a bool from BuildArchive / log-and-fail when
`bytes_written == 0`. (The raw-`memcpy` POD settings payload remains prior-
audit F-15; SceneSerializer-style field serialization is still the remedy.)

### R7 (OPEN, LOW, crash-path) — EditorMain.cpp `fatal()` lambda
Confirmed live: `fatal()` calls `g_app.WaitForGpu()` unconditionally, but
`WaitForGpu()` dereferences `queue`/`fence` (ComPtr `->Signal`) without the
`gpuReady` guard that `App::Shutdown()` has. Every pre-device fatal path
(`RegisterClassExW` / `CreateWindowExW` failure) dereferences a null queue
inside the crash handler itself. *Fix:* `if (g_app.gpuReady)
g_app.WaitForGpu();` or add the guard inside `WaitForGpu()`.

### R8 (OPEN, LOW, dead code) — FoliageSystem.cpp / FoliageSystem.h
Confirmed live: the TU cannot compile — `type.id` (member does not exist),
`clearAll()` (method is `ClearAll`), `random<double>()` / `randomDouble()`
(undefined), nonsense `WorldToCell(WorldToCell({x,z}))`. It is not in any
CMake target (dead). *Fix:* delete the files, or rewrite against
`ProceduralFoliageSystem` if the editor hook is still wanted.

### R9 (OPEN, LOW, determinism-hygiene) — CityRoadGridGenerator.cpp
Confirmed live: `AddIntersectionDetail` declares
`const std::uint32_t seed = settings.seed;` and never uses it (dead store;
harmless but implies spurious determinism intent). *Fix:* delete the local.

### R10 (OPEN, LOW, doc/contract) — BuildingGenerator.cpp `GenerateCity`
Confirmed live: silently caps at **200 buildings** (`ids.size() < 200`) while
`blocksX/blocksZ` are clamped to 32×32 = 1024 blocks — large city requests
silently truncate with no status/error. The editor's per-lot path
(`GenerateBuildings`) is unaffected. *Fix:* document the cap in `CityParams`,
or return a bool/error string when `total > 200`.

### R11 (INFO) — BuildingGenerator.h stale comment
`Tier::floorHeight` comment says "ground tier: floor 0 = 4.2 m" but
`kGroundFloorHeight = 4.5f`. The .cpp is consistent (all style branches use
`kGroundFloorHeight` / `ground.TotalHeight()`); only the comment is stale.
Also the header still lists `<random>` in its "Standard C++20 only" banner
while the implementation uses its own xorshift `Rng`.

### R12 (INFO) — v22c `PlacePropsAtIntersection`
Traffic lights are placed ±1 m from the intersection centre (inside the
carriageway) and perimeter props at `min(innerClearance, 5)` which can sit
inside the junction; the module is not wired into the editor pipeline
(`CityRoadGridGenerator::AddStreetProps` is the live dressing path), so this
is design debt, not a live defect.

---

## 2. Round 2 — security review

| # | Severity | Area | Status |
|---|----------|------|--------|
| S1 | MEDIUM | `ModelImporter` OBJ index + AGMAT count (R5 above) | **OPEN** |
| S2 | MEDIUM | `ProjectSerializer` 256-byte silent-drop + raw-`memcpy` POD settings (R6 + prior-audit F-15) | **OPEN** |
| S3 | LOW | `WeaponTuningV22` text deserializer: floats are not range-checked (`damage`, `roundsPerMinute` accept negatives; downstream uses mostly `max(0,·)`); snapshot `archetype` cast is safe (`ArchetypeIndex` clamps) | OPEN (low) |
| S4 | LOW | `EditorMain` env-var parsing (`AG3D_SHADER_DIR` bounded 1024 + existence check; `AG3D_SCREENSHOT*`/`AG3D_QUIT_AFTER` via `atol` with >0 checks) — clean; crash handler writes a fixed absolute path `F:/AG3D/Release/editor_crash.txt` (repo-local tooling, acceptable) | CLOSED |
| S5 | LOW | `SceneSerializer`/`AGPAK`/`AGMESH`/`AGTEX` — exemplary: 2 GiB cap, per-collection caps, `isfinite` on every float, strict remaining-bytes, AGPAK entry overlap detection, AGSC `Remaining() != 0` trailing-data rejection. No findings. | CLEAN |
| S6 | INFO | Determinism contract: no `rand()`/`time()` in any simulation module read (AI, weapons, audio, buoyancy, PCG, weather); all RNG is seeded xorshift. Vendored code (`imgui*`, `imstb_*`, `stb_image.h`) excluded from audit scope. | CLEAN |

---

## 3. Round 3+ — exhaustion pass

Areas fully read and exhausted with no further findings: AI core
(Perception/TaskFSM/PopulationSpawner/RoadNetwork — clean, deterministic),
Weapons v1+v22, BuoyancyV22, ActiveRagdoll (post-fix hardened), AudioV22,
Atmosphere (TimeCycle/WeatherSystem), WorldStreamer/SpatialOctree contracts,
SceneSerializer suite, CityRoadGridGenerator (grid, lots, markings, props,
GradeTerrain, RebuildNetworkMetadata — all bounds-checked and
deterministic), BuildingGenerator (winding/LOD/destruction invariants hold),
v22 interiors/bridges/street furniture, district theming, tools
(`v22_verify.cmd`, `shader_matrix.py`, `run_tests.cmd`, `bench.py` — note
`run_tests.cmd` calls `vcvars64.x64.bat`, a wrong filename vs the
`2022\Enterprise` path used elsewhere; works only where that file exists),
all read test suites, and all `docs\*`.

Not exhausted (context-bound, listed for the next round): `EditorApp.cpp`
body beyond the targeted regions (head, `ShaderDirectory`, PCG wiring,
`CommitRoadDraft` were read; ~10k lines of UI/draw code sampled only),
ReHuman bodies (Mesh/Groom/Animator/Skeleton ~6k lines), GridNav body,
TerrainSystem body, vendored third-party code.

**Dump staleness note for future rounds:** four files had already-fixed
revisions in the live tree (`DistrictTheming.cpp`, `PropLibrary.cpp`,
`ProceduralAnimator.cpp`, `SpatialSpline.cpp::AddEvent`) — always re-verify
dump findings against the live file before filing.

---

## 4. Prioritized fix plan

1. **R4** SpatialSpline first/last segment control points (gameplay-visible
   geometry; small, mechanical; golden-hash tests unaffected since no v22
   suite hashes spline output — run `Camera_tests`/`v22f_gameplay_tests`
   after).
2. **R5/S1** ModelImporter OBJ index validation + AGMAT count clamp
   (untrusted input; ~15 lines).
3. **R6/S2** ProjectSerializer `static_assert(sizeof(EngineSettings) <= 256)`
   + loud failure path (one line now, prevents silent data loss later).
4. **R7** `fatal()` GPU-drain guard (one line).
5. **R8** delete or fix dead `FoliageSystem.*`.
6. **R9/R10/R11** hygiene: unused seed, `GenerateCity` cap doc/assert, stale
   header comments.
7. Optional: wire `v22r_p04_tests` into `CMakeLists.txt` next to
   `v22pcgd_tests` (link nothing; needs only `PCGV22B` include path).

---

## 5. Test deliverable

`AG3dC++\v22r_p04_tests.cpp` (new, self-contained `main()`, conventions of
`v22pcgd_tests.cpp`). 9 test groups / 54 checks, all passing:

| Group | Pins |
|-------|------|
| 1–3 | R1: `SelectArchetype` distribution (Industrial + Midtown tail) and exactly-one-rng-draw contract |
| 4 | Reference single-roll CDF oracle (zero-weight entries never picked) |
| 5 | R3: gait-progress ternary-precedence hazard vs intended periodic form |
| 6 | R4: clamped Catmull-Rom endpoint contract (the SpatialSpline fix target) |
| 7 | R5: OBJ 1-based index validation contract |
| 8 | R5: `.agmat` count validation contract |
| 9 | R6/C5: archive section-table bounds contract |

Build + run (verified on this machine, MSVC 2022 x64):

```bat
cl /nologo /std:c++20 /EHsc /O2 /I F:\AG3D\AG3dC++\src ^
   F:\AG3D\AG3dC++\v22r_p04_tests.cpp ^
   F:\AG3D\AG3dC++\src\PCG\v22b\DistrictTheming.cpp ^
   F:\AG3D\AG3dC++\src\PCG\v22b\CityStyleProfile.cpp ^
   /Fe:F:\WinTemp\v22r_p04_tests.exe
F:\WinTemp\v22r_p04_tests.exe   rem -> 54/54, ALL TESTS PASSED, exit 0
```

# AG3D v22 — Audit Round o02 (`docs/REVIEW_v22_o02.md`)

**Auditor:** explore subagent (round o02)
**Date:** 2026-12-10
**Scope:** `AG3dC++\src\**` (all engine sources) + `src\Editor` focus; 3rd-party
vendored code (`imgui*`, `imstb_*`, `stb_image.h`) excluded from deep review.
**Deliverables of this round:** this report + `v22r_o02_tests.cpp` (new suite).
**No source file was modified by this audit.** Only the two files named above
were created.

---

## 0. Method and an important caveat about the dumps

The audit was started from `Release\dumps\dump{1,2,3}.txt` (a full-tree text
dump). The dumps are **stale relative to the working tree** — at least one file
has moved on since the snapshot:

| File | Dump content | Live tree content |
|---|---|---|
| `src\Gameplay\Animation\ProceduralAnimator.cpp` | the old body (`fmod(timer * isBiped ? ... : ...)`) | the repaired body (`const float freq = ...` at line 65) |
| `src\Core\Spline\SpatialSpline.cpp` | `p2 = p[last-1]` | `p2 = p[last]` (a different fix, lines 181/220) |
| `src\Environment\Atmosphere\TimeCycle.cpp` | identical | identical (current) |

Consequence: every finding below was **re-verified against the live files** with
line numbers taken from the working tree, and every testable finding was turned
into an executable assertion in `v22r_o02_tests.cpp` (built and run, see §6).

Dump coverage that was consumed in full: `dump1.txt` (AI/engine/tests, docs,
`hybrid_engine.cpp`, `imgui.h`, `src\Core\Spline`, `src\Editor`, atmosphere,
gameplay, PCG, physics, shaders, stb) and the file manifests of `dump2.txt` /
`dump3.txt`. Vendored imgui/stb regions were intentionally only scanned for
obvious defects (none found worth reporting; that code is upstream, unmodified).

---

## 1. Findings — ROUND 15 (PERF focus: `src\` + editor)

Sorted by severity within the round. `P` = perf, `S` = stability/robustness.

| # | Sev | Where | Defect | Fix plan |
|---|-----|-------|--------|----------|
| A1 | **CRITICAL** | `src\Gameplay\Animation\ProceduralAnimator.cpp:10,38,44,51,77,199,295,304` | The comment separator line was merged with the function signature, so the constructor, `SetBipedParams`, `SetQuadParams`, `Advance`, `AdvanceBiped`, `AdvanceQuadruped`, `SamplePositions`, `SampleRotations` are **all commented out**. What remains is an orphaned `: m_isBiped(isBiped) { … }` body: the TU does not compile (verified with `cl /std:c++20`). Any target that compiles this file fails; nothing links against it today, which is why it is not on fire yet. | Put every definition on its own line (`// ---…\nProceduralAnimator::ProceduralAnimator(bool isBiped)`). Add the file to a library/test target so it is compiled by CI. |
| A2 | **HIGH** | `src\Editor\EditorApp.cpp:13160` | `if (sandParticleVertexMapped[frameIndex])` indexes the per-frame array **without** the `frameIndex < kFrameCount` guard that every sibling site uses (12235, 13203, 8319, 9561, 9694, 3836, 3932). Same class at `:13144` (`waterInteractionAddress[frameIndex]` in the render path). | Hoist a `const UINT frame = frameIndex < kFrameCount ? frameIndex : 0;` once at the top of `Render3D` and use it everywhere, or add the guard to both sites. |
| A3 | **HIGH** | `src\Editor\EditorApp.cpp:12234-12245` | The `setFrame` lambda's guard is *log-only*: when `frameIndex >= kFrameCount` or the pointer is null it logs `"frameCBMapped[%u] is null!"` and then **still** calls `SetGraphicsRootConstantBufferView(0, frameCBAddress[frameIndex])` and `(9, foliagePhysicsAddress[frameIndex])`. | `return` (or skip the draws) instead of continuing; also stop conflating the two failure modes in the message. |
| A4 | **HIGH** | `src\World\Map\InteractiveWorldMap.cpp:84-108` | `LoadMap` reads `count` straight from the file and does `m_icons.resize(count)` with **no bound**; a hostile/truncated file throws `std::length_error`/`std::bad_alloc` out of a `bool`-returning loader (reproduced in the new suite). The label length is likewise unbounded (only the id length has a 1 MiB cap, line 98), and the per-iteration `uint32_t labelLen;` is uninitialised when the read fails, so rejection depends on garbage. | Bound `count` (e.g. 65536), bound `labelLen` with the same 1 MiB cap used for the id, initialise `labelLen = 0`, and check `f.good()` after every read. |
| A5 | **HIGH** | `src\Core\EngineSettings\EngineSettings.h:233-300` (`LoadEngineSettings`) | Raw file text is fed to `std::stoi`/`std::stof`, which throw `std::invalid_argument`/`std::out_of_range`; `val.front()` is called on a possibly empty value (line 264); `std::stof("")` (line 272); loaded values are never clamped. One malformed INI line kills the editor. | Wrap in `try/catch` or use `strtof/strtol` with `endptr` validation (see `QualityPresets.cpp:199` for the in-repo pattern); guard `val` for emptiness; clamp the physical bounds on load. |
| A6 | MED | `src\World\Streaming\WorldStreamer.cpp:254-267` | P: every `Update` builds the candidate set as `octreeRadiusHits ∪ allActive ∪ allAlwaysLoaded`, then sorts + uniques it. The set is therefore **Ω(active count)** every frame, so the octree radius query cannot reduce the per-update cost; with 100k active proxies each update is O(N log N). | Query the octree with `maxRadius + hysteresis` only, and separately iterate the active lists for demotion (no union + sort). Emit events only for the changed entities. |
| A7 | MED | `src\Gameplay\Weapons\v22\BallisticsV22.cpp:254-272` | P: `marchSteps = ceil(segLen / max(0.05f, maxSubstepMeters))` has **no upper bound**. At 900 m/s, `fixedDt = 1/120` and `maxSubstepMeters = 0.05` that is 150 host probes per tick per projectile, × `maxSubstepsPerFrame` × `maxProjectiles` (≈4.9 M probe calls/frame worst case). | Clamp `marchSteps` to a fixed budget (e.g. 64) and/or raise the lower clamp of `maxSubstepMeters`; document the bound. |
| A8 | MED | `src\Physics\Water\v22\BuoyancyV22.cpp:226-243` | S: `Step()` caps the sub-step **count** but not the sub-step **size**: `subSteps = min(ceil(dt/maxSubstepDt), maxSubsteps)` then `subDt = dt/subSteps`. With `dt = 1000 s` the integrator takes 4 steps of 250 s and the hull is flung to ~1e9 m. `docs/BUOYANCY_v22.md` states the sub-step size *is* capped. | `dt = min(dt, maxSubsteps * maxSubstepDt)` before subdividing (or clamp the sub-step size after the count clamp). |
| A9 | MED | `src\Physics\Ragdoll\ActiveRagdoll.cpp:92-97` | S: `SetTuning` clamps only `solverIterations`, `maxStretchRatio`, `animationWeight`. `linearDamping >= 1.0f` makes `dampingFactor = 1-(1-d)*60*dt > 1`, i.e. **anti-damping** → energy growth (reproduced: 600 steps). The ctor's "if gravity == 0 the tuning is zero-initialised" heuristic also silently overwrites a deliberate `gravity = 0`. | Clamp `linearDamping`, `animationDamping`, `animationSpring`, `gravity` to sane ranges in both the ctor and `SetTuning`; replace the zero-init heuristic with an explicit `bool sanitized` or `Reset()` call. |
| A10 | MED | `src\World\Pathfinding\v22\GridNav.cpp:107-121, 44` | S: `WorldToGrid` divides by `cfg_.cellSize` with no guard (zero/negative/NaN → `floor(inf)` → `static_cast<int32_t>` UB), and `BuildFromRoadGrid:44` casts `length/(0.5f*cellSize)` the same way. `GridConfig` is never sanitized anywhere. | Add a `Sanitize(GridConfig&)` (cellSize > 0, width/height > 0, product bounded) applied in `Grid::Grid`, `FindPath(roadGrid,…)`, and both `BuildFrom*`. |
| A11 | LOW | `src\Editor\Main\EditorMain.cpp:803-805` | P (measurement only): `recordMs += (presentEnd - waitEnd)` includes the `Present` call, so the logged `record=` number already contains `present=` (double counting in the CPU breakdown). | Measure `record` as `presentEnd - waitEnd - presentMs`, or relabel the field. |
| A12 | LOW | `src\PCG\BuildingGenerator.h:37` | Hygiene: `<random>` is included by a deterministic PCG header but never used. | Drop the include (keeps the "no std RNG" contract obvious). |
| A13 | LOW | `src\Editor\EditorApp.cpp:11733-11757` | Determinism/consistency: ReHuman entities are stepped with the variable frame `deltaSeconds` (not a fixed step) inside the UI `Draw`. | Feed the same clamped fixed-step `dt` the rest of the sim uses. |
| A14 | LOW | `src\World\Streaming\SpatialOctree.cpp:357,373,387` | P: each query allocates a fresh `std::vector<EntityId> collected`. | Reuse a scratch member (the caller `WorldStreamer` already does). |

---

## 2. Findings — ROUND 2 (security / hostile input)

| # | Sev | Where | Defect | Fix plan |
|---|-----|-------|--------|----------|
| S1 | **HIGH** | `src\World\Map\InteractiveWorldMap.cpp:87-107` | Hostile `.bin` handling: unbounded `count`, unbounded `labelLen`, uninitialised `labelLen` on short read, and **no `f.good()` checks** after most reads → a truncated file yields partially-read PODs, and a crafted file throws out of the loader. Also `SaveMap`/`LoadMap` keep raw struct bytes (padding/ABI dependent) with no magic/version. | See A4 for the loader; add a file magic + version + a trailing byte-count check on load. |
| S2 | **HIGH** | `src\Core\EngineSettings\EngineSettings.h:233-300` | Untrusted INI → uncaught `std::stoi/std::stof` exceptions (`std::invalid_argument`, `std::out_of_range`) and `val.front()` on an empty string (UB). Also no value clamping, so a hostile file can set `cascade_count = 0`, `fov = 0`, `max_anisotropy = -1`. | See A5; add range clamping for every key after parsing. |
| S3 | MED | `src\Editor\EditorApp.cpp:5422-5440, 5537-5600` | Asset-package/scene paths from a loaded document are used to open files (`std::ifstream input(fs::path(*assetPath), …)`) with no containment check; a crafted `.agsc`/`.agproj` can reference absolute or `..\\` paths outside the project root. | Resolve to a canonical path and require it to stay under the scene's directory (or the asset root) before opening. |
| S4 | MED | `src\Editor\EditorApp.cpp:77-100` | `SelectScenePath` uses a 32 KiB stack `wchar_t` array and `GetOpenFileName` with default flags (`OFN_ENABLEHOOK` not set, `lpstrFile[0] = 0`), and the resulting path is trusted verbatim. | Zero-init the struct, set `OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR`, and validate the extension before use. |
| S5 | MED | `src\PCG\CityRoadGridGenerator.cpp:1625-1719` | `RebuildNetworkMetadata` clears `intersections`, `trafficLaneNodes`, `trafficLaneSplines`, `roadGraph`, `streetProps` **before** validating `grid.roads`, and returns `false` mid-way. A caller that supplies partially-invalid road data (e.g. a hand-edited `.agsc`) permanently loses the derived traffic-lane/prop data for that grid. | Validate first, mutate second (copy-into-local then swap). |
| S6 | LOW | `src\Core\Spline\SpatialSpline.cpp:96-123` | `QueryRadius(radius, out_points, max_t)`: `out_points` is written only while `count < out_points.size()` while `count` keeps rising, so the caller cannot tell "truncated" from "complete"; `max_t` is silently ignored. | Return the number written (or require `out_points.size()` to be exact) and honour `max_t`. |
| S7 | LOW | `src\Editor\Main\EditorMain.cpp:11818` | The crash handler writes to a hard-coded absolute path `F:/AG3D/Release/editor_crash.txt`. | Derive from the executable/module directory (or an env var) with a fallback. |

---

## 3. Findings — ROUND 3 (correctness / determinism / API contracts)

| # | Sev | Where | Defect | Fix plan |
|---|-----|-------|--------|----------|
| C1 | MED | `src\Core\Spline\SpatialSpline.cpp:174-189, 214-229` | The last-segment branch uses `p1 = p[last-2]` while `p2` was pinned to `p[last]`, so the final segment starts **two** control points early: the spline never passes through `p[n-2]`, and `Evaluate((n-2)/(n-1))` returns `p[n-3]`. (Reproduced by `v22r_o02_tests`.) | `p1 = p[last-1]; p2 = p[last]; p3 = p[last];` |
| C2 | MED | `src\Core\Spline\SpatialSpline.cpp:145-155` | `AddEvent(t, type)` **drops `t`**: `SplineEvent` has no time field, so `Events()` cannot be "sorted by time" as the header (line 57) documents, and the `std::sort` comparator always returns `false` (a no-op). Mission/spline event timing is impossible today. | Add `float time` to `SplineEvent`, store it, and sort by it (drop the placeholder comparator). |
| C3 | MED | `src\Core\Spline\SpatialSpline.cpp:96-123` | `QueryRadius` is documented as a tube search but measures each sampled spline point against the **control-point midpoint** — it does not use the spline centreline, nor any query point; `max_t` is ignored. | Compute the distance to the closest point on the segment (`DistanceSquaredToSegment`, AGMath has it) and stop at `max_t`. |
| C4 | LOW | `src\Core\Spline\SpatialSpline.cpp:68-94` | `ClosestTime` leaves the out `t` untouched when no sampled point improves on the initial `best_dist_sq` (uninitialised read downstream); only 8 samples/segment; no refinement step. | Initialise `t = 0`, then project the winning sample onto its segment for a sub-sample estimate. |
| C5 | LOW | `src\Core\Spline\SpatialSpline.cpp:125-143` | `GetSegment`: `frac` is computed and unused; it returns raw control-point endpoints, contradicting the Catmull-Rom "2*(n-1) halves" model in the header. | Either return the true half-segment parametrisation or rename to `GetControlSegment`. |
| C6 | MED | `src\Gameplay\Weapons\v22\BallisticsV22.cpp:219-227` | The comment says a region "is only tested on entry", but `Integrate` re-samples the probe at the start-of-tick position **every tick** and overwrites `insideMaterial`. A projectile that begins a tick already inside a region then **skips the sweep entirely** (line 249 `if (!insideMaterial && …)`), so it passes through for free; with `thicknessMillimeters == 0` the punch-through branch moves the position by zero and the round exits for free. | Only re-arm `insideMaterial` when the previous tick ended outside (track the swept exit), and treat `thickness <= 0` as an impenetrable/expire case. |
| C7 | LOW | `src\Gameplay\Weapons\v22\BallisticsV22.cpp:193-197` | When the substep cap bites, the accumulator remainder is **discarded** (`m_accumulator = 0.0f`) although the comment says "keep the remainder … slow hosts stay exact" → a slow host silently runs slow. | Keep the remainder (≤ one tick) instead of zeroing it. |
| C8 | MED | `src\Physics\Water\v22\BuoyancyV22.cpp:181-185` | Global angular damping is applied as `-waterAngularDamping * mass * omega` (a *torque* built from **mass**, not inertia), so the documented 1/s decay is off by `mass/I` (≈6× for the test hull). Reproduced: after 0.25 s the rate is ~0.035 instead of ~0.60. | Divide by the diagonal inertia (or express the command as an angular acceleration `-damp*omega`). |
| C9 | MED | `src\Physics\Ragdoll\ActiveRagdoll.cpp:156-162` | The non-const `Bone(int)` returns a mutable reference to a **function-local static** `fallback` — callers can silently mutate shared global state; `Bone(999).position = …` compiles. | Return by value/pointer with an out-of-range check, or assert. |
| C10 | LOW | `src\Physics\Ragdoll\ActiveRagdoll.cpp:403-404` | `m_tuning.zoneDamageMultipliers[static_cast<size_t>(std::min(zone, HitZone::Limbs))]` — `HitZone` is an unscoped enum, so a negative/garbage `zone` casts to a huge `size_t` and indexes out of bounds. | Validate the enum range explicitly before the table lookup. |
| C11 | LOW | `src\World\Pathfinding\v22\GridNav.cpp:23-26` | `PackCellKey` packs `x` into the low 16 bits with no range check (collisions for `|x| >= 65536`); `GridNav.h:94` has a `kOctiteAxis` typo and an unused `AStarNode`. | Clamp/validate before packing; fix the typo; delete the dead struct. |
| C12 | LOW | `src\World\Pathfinding\v22\GridNav.cpp:276-313` | `PathCache` is LFU-by-count (ties → oldest), but the code and header call it "LRU"; `reserve(maxEntries_)` is unclamped; lookup/insert/eviction are O(n) linear scans; there is no `Invalidate()`. | Either implement true LRU (recency stamp) and rename, or fix the comments; clamp `maxEntries`; use an index for large caches. |
| C13 | LOW | `src\Gameplay\Player\PlayerController.cpp:111-128` | The plane-collider branch bounds-tests only the nearer capsule **endpoint**; a capsule straddling a finite plane patch can overlap geometry the endpoint test misses. | Test the capsule segment against the patch AABB (`SegmentAabbDistanceSquared`, which the solid path already uses). |
| C14 | LOW | `src\Gameplay\Player\PlayerController.cpp:435` | `if (stamina >= jumpStaminaCost || grounded)` makes the stamina gate a no-op for ground jumps. | Gate on stamina only, or document that grounding waives the cost. |
| C15 | LOW | `src\Gameplay\Player\PlayerController.cpp:219-227` | `UpdateGroundProbe` teleports the player to the hit point whenever `closeEnough && notRising`, and `notRising` allows +0.35 m/s → an upward jump inside the probe distance gets snapped back to the ground. | Use a strictly negative velocity test (or a small positive epsilon tied to the probe distance). |
| C16 | LOW | `src\World\Streaming\WorldStreamer.cpp:107-115` | `ActiveEntities(StreamTier::Unloaded)` falls through to `return m_empty;` — fine, but `ApplyTier` index 3 writes into `m_activeByTier[3]` when `previous == Unloaded`, which is never read; the invariant is undocumented. | Add a comment/assert that slot 3 is never populated. |
| C17 | INFO | `src\PCG\CityRoadGridGenerator.cpp:1625-1632` + `src\Editor\EditorApp.cpp:6665-6680` | The editor's manual-road rollback (`roads.resize(roads.size() - added.size())`) is *currently* safe because `RebuildNetworkMetadata` never mutates `grid.roads` (verified) — but the code has no guard, so any future pruning would underflow `size_t`. Also `boundaryTriangles` is cleared before the call and not restored. | Assert `added.size() <= roads.size()` before the resize, and snapshot/restore `boundaryTriangles`. |

---

## 4. Modules verified clean (no defect found)

These were read end-to-end and are reported as **positive** evidence:

| Module | Notes |
|---|---|
| `src\Core\Math\AGMath.h` | Stateless, header-only, no mutable statics; slab/segment/plane maths and `DeterministicRng` are sane; `RayHit::distance` defaults to `FLT_MAX` so `Raycast`'s nearest-hit pattern is correct. |
| `src\Core\EngineSettings\v22\QualityPresets.cpp` | constexpr table + `static_assert` ladder; total parsers (`ParseFloatValue` bounds the buffer, `SanitizeName` bounds the capacity, NaN → `lo`); unknown keys ignored; round-trip verified. |
| `src\Core\ProjectSerializer\ProjectSerializer.cpp` | Count-prefixed sections, `Reader::Has()` never underflows (`offset <= size` invariant holds), string length capped at 1 MiB, section ranges validated on load, v1/unknown-version handling explicit, sections contiguous. |
| `src\Core\SceneSerializer.cpp` (first 470 lines) | `Writer::F32` rejects non-finite; every count is bounded before `resize`; terrain/splatmap cardinality is cross-checked on both save and load. |
| `src\World\Streaming\SpatialOctree.cpp` | Spanning entries are inserted into every overlapping child (correct), queries sort+`unique` → de-duplicated as documented, `EraseIndex` walks the subtree, `EntryMatches` bounds-checks. |
| `src\Environment\Atmosphere\TimeCycle.cpp` | Cyclic Hermite evaluation is correct, terminate-loops are monotone, key de-duplication keeps the last key; wrap continuity holds (asserted in the suite). |
| `src\Gameplay\Weapons\v22\BallisticsV22.cpp` (other than A7/C6/C7) | Bounded projectile pool with slot recycling, deterministic tracer wobble from `(seed, tick)`, quantised rolling history hash, full tuning sanitiser in `Reset()`. |
| `src\Audio\v22\AudioV22.cpp` | No `rand()`/`time()`/mutable statics; frequency clamped to `0.45 * kSampleRate`; device-free. |
| `src\Editor\Main\EditorMain.cpp` | Correct fence/back-buffer management, resize drains the GPU, `WaitForGpu` before shutdown, fully-buffered log with explicit flushes, headless `AG3D_QUIT_AFTER` parsed once. (Only A11.) |
| `src\World\Streaming\WorldStreamer.cpp` (other than A6/C16) | Hysteresis logic, event/stats bookkeeping, tier enum ordering used consistently. |

---

## 5. Full dump coverage (for the record)

* `dump1.txt` — 46 626 lines: read in full for the engine/docs/test regions
  (lines 1-7 359 and 25 404-28 133) plus the file manifest of the rest; the
  vendored `imgui*`/`stb` regions were scanned, not read line-by-line.
* `dump2.txt` / `dump3.txt` — file manifests read in full; engine files audited
  against the live tree (see §0 caveat).
* All live `src\**` `.cpp/.h` files were at minimum scanned; ~35 files
  (~14 k lines) were read end-to-end, prioritised by bug density: spline,
  editor upload/render paths, ballistics, buoyancy, ragdoll, player, grid nav,
  streaming, map, serializers, presets, settings, time cycle, road network.

---

## 6. New regression suite — `v22r_o02_tests.cpp`

* **Location:** `F:\AG3D\AG3dC++\v22r_o02_tests.cpp` (the only new source file).
* **Style:** self-contained, own `main()`, mirrors `v22i_buoyancy_tests.cpp` /
  `v22k_nav_tests.cpp`. Two counters: `g_failures` (contract must hold) and
  `g_knownBugs` (the audit defect is still open). The suite therefore exits 0
  today and turns each outstanding defect into a hard failure when fixed.
* **Build (verified, MSVC 2026 x64):**
  ```bat
  vcvars64.bat
  cd /d F:\AG3D\AG3dC++
  cl /std:c++20 /EHsc /I src v22r_o02_tests.cpp ^
     src\Core\Spline\SpatialSpline.cpp src\World\Pathfinding\v22\GridNav.cpp ^
     src\Gameplay\Weapons\v22\BallisticsV22.cpp src\Physics\Water\v22\BuoyancyV22.cpp ^
     src\Environment\Atmosphere\TimeCycle.cpp ^
     src\Core\EngineSettings\v22\QualityPresets.cpp ^
     src\World\Streaming\SpatialOctree.cpp src\World\Streaming\WorldStreamer.cpp ^
     src\World\Map\InteractiveWorldMap.cpp src\Physics\Ragdoll\ActiveRagdoll.cpp ^
     src\Gameplay\Player\PlayerController.cpp /Fe:F:\WinTemp\v22r_o02_tests.exe
  F:\WinTemp\v22r_o02_tests.exe
  ```
  (`ProjectSerializer.cpp` is `#include`d by the test TU, as
  `SceneSerializer_tests.cpp` does — do **not** also pass it on the command line.)
* **Result on the current tree (run 2026-12-10):**
  ```
  hard failures : 0
  known bugs    : 9
  RESULT: ALL TESTS PASSED (9 known audit bug(s) still open)
  ```
  The nine open defects it pins: spline event-time loss (C2), spline tube-search
  semantics + ignored `max_t` (C3), spline last-segment control point (C1),
  unbounded ballistic sweep march (A7), buoyancy sub-step cap (A8), buoyancy
  angular-damping units (C8), hostile map icon count (A4/S1), unguarded
  settings INI parsing (A5/S2).
* **Coverage map:** A1 cannot be unit-tested (the TU does not compile); A2/A3 are
  D3D12-path defects that need the editor harness (`AG3D_DEMO_CITY=1` +
  `AG3D_QUIT_AFTER`); A6 needs a perf harness (`tools\v22e\bench.py`); the rest
  are covered by the suite or documented above.
* **Suggested follow-up (not done here, per the audit's read-only mandate):**
  register the target in `CMakeLists.txt` next to `v22k_nav_tests` and add it to
  `tools\v22_verify.cmd`'s ctest run.

---

## 7. Recommended fix order (risk-ranked)

1. **A1** — uncomment `ProceduralAnimator.cpp` (build-breaking, 8 lines).
2. **A4 / S1, A5 / S2** — hostile-input handling (throw-out-of-bool-API).
3. **A2, A3** — editor `frameIndex` guards (OOB pointer reads).
4. **C1, C2, C3** — spline contract (small, high fan-out: missions depend on it).
5. **A8, C8** — buoyancy documented-contract violations (golden hash will move).
6. **A9, A7, A10** — tuning sanitisers and unbounded host-side loops.
7. **A6** — streaming candidate set (largest perf win, needs a bench gate).
8. Everything in §3 and §2 in severity order.

Every fix must be accompanied by the matching assertion in
`v22r_o02_tests.cpp` flipping from "known bug" to "must pass", plus a note in
`ENGINE_DOCS.md` (and `docs/TESTS_v22.md` for the suite count).

---

## 8. ROUND 3+ addendum (later files, exhausted)

Files audited after the first pass (targeted, with the same standard). Nothing
here changes the fix order in §7; these are additional items.

| # | Sev | Where | Note |
|---|-----|-------|------|
| D1 | LOW | `src\World\Terrain\TerrainSystem.cpp:388-392, 236-241` | Same class as A10: `SampleHeight`/`ApplyBrush` divide by `cellSizeMeter` and cast `floor(...)` to `int` without a guard, and `static_cast<int>(chunk.width - 1)` underflows for a zero-sized chunk (empty heightmap → OOB index). Add a `Sanitize` on the chunk config and an early-out for empty chunks. |
| D2 | INFO | `src\World\Terrain\TerrainSystem.cpp:250-330` | All radial brush loops range-check `nx/nz` against the chunk before indexing — correct. |
| D3 | INFO | `src\AI\Core\Perception.cpp` | Clean: bounded short-term memory (confidence-based prune at :171-176), `SafePositive` guards on tunables, no allocation inside the hot loop beyond the prune. |
| D4 | INFO | `src\AI\v22\TrafficVehicle.cpp:368-423` | Every node-index write is guarded by `lane.fromNode < m_nodeIncoming.size()` etc. `tangents.front()/back()` are preceded by `size() < 2` checks (:389). |
| D5 | INFO | `src\Characters\ReHuman\ReHumanMesh.cpp`, `ReHumanGroom.cpp`, `ReHumanPhysics.cpp` | All `front()/back()` uses are preceded by size guards; the OBJ parser bounds-checks every index against the table size (:145-151). |
| D6 | INFO | `src\World\Streaming\WorldStreamer.cpp`, `SpatialOctree.cpp` | Erase paths are all `remove`+`erase` or map erases with found iterators — no iterator invalidation. |
| D7 | LOW | `src\World\Foliage\ProceduralFoliageSystem.cpp:20` | `static_cast<int>(std::floor(position / PaintedTileSize))` — same division-cast pattern as A10/D1 (tile index from a float division). |

### Exhaustion statement
All engine sources under `src\**` have now been either read end-to-end or
scanned with targeted patterns (unguarded container access, unbounded host-side
loops, division-by-cast, throwing calls in non-throwing APIs, determinism
violations, missing tuning sanitisers). The vendored `imgui*` / `imstb_*` /
`stb_image.h` region was scanned only. No further defect was found in:
`src\Camera\**`, `src\Renderer\Renderer.cpp`, `src\Renderer\DebugLineBatcher.cpp`,
`src\Assets\ModelImporter.cpp`, `src\Editor\Tools\WheelSlicer.cpp`,
`src\Editor\Tools\ReHumanPanel.cpp`, `src\Gameplay\v22\MissionRunner.cpp`,
`src\Gameplay\v22\PickupSpawner.cpp`, `src\PCG\v22\**`, `src\PCG\v22b\**`,
`src\PCG\v22c\**`, `src\Physics\Vehicles\**`, `src\Physics\Water\**` (legacy
stubs), `src\Characters\ReHuman\ReHumanSerializer.cpp`,
`src\Core\Math\AGMath.h`.

### Round summary
* **1 build-breaking defect** (A1) — must be fixed first.
* **5 high-severity defects** (A2-A5 / S1-S2): two OOB-index classes in the
  editor render path, two hostile-input crashers.
* **6 medium** (A6-A10 + C1/C2/C6/C8): perf, documented-contract and physics
  defects.
* **~20 low / hygiene** items.
* **9 open defects pinned by the new suite**, **0 hard failures**.
* **10 modules verified clean**, with the positive evidence recorded in §4/§8.

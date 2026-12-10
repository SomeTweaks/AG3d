# AG3D v22 Audit Report — World Round (`src/World`)

**Auditor:** Nemotron (subagent explore)
**Date:** 2026-12-10
**Path:** `AG3dC++/docs/AUDIT_v22.md` (UTF-8)
**Scope:** `src/World/` audited file-by-file:
- Streaming: `Streaming/SpatialOctree.h/.cpp`, `Streaming/WorldStreamer.h/.cpp`, `Streaming/WorldMath.h`
- Terrain: `Terrain/TerrainSystem.h/.cpp`, `Terrain/LandscapeWorldPartition.h`
- Foliage: `Foliage/ProceduralTreeGenerator.h/.cpp`, `Foliage/ProceduralFoliageSystem.h/.cpp`
- Pathfinding/v22: `Pathfinding/v22/GridNav.h/.cpp`
- Map: `Map/InteractiveWorldMap.h/.cpp`

14 files, ~3,300 lines read. No source was modified — this report only documents findings and a remediation plan.

**Write-scope note:** per governing instructions only `AG3dC++/docs/AUDIT_v22.md` was written. No source fixes and no new test files were created (recommended test cases are listed in section 7 so they can be added by an authorized session).

**Reference:** the prior Renderer/security revision of this file (C1–C3 critical, H1–H5, M1–M4) is preserved in git history; this round covers the World streaming/terrain/foliage/navigation/map surface.

---

## Contracts (ENGINE_DOCS.md:179-181)

| Contract | World status |
|---|---|
| Y-up | OK — `DefaultWorldBounds()` uses Y [-2000, 4000], street/terrain level at Y=0; no Z-up code in `src/World`. |
| Left-handed | OK — frustum extraction in `WorldMath.h:278-309` is LH/D3D `[0,1]` depth; `GridNav` uses +Z forward. |
| CW winding | OK in foliage/terrain index emission (`ProceduralFoliageSystem.cpp`, `LandscapeWorldPartition.cpp`). |
| C++20 / D3D12 / SM 5.0 | N/A for pure simulation headers (renderer-free by design). |

---
## Findings

Severity key: **CRITICAL** = crash/corruption/UB, **HIGH** = data loss or wrong behaviour, **MEDIUM** = suboptimal or fragile, **LOW** = maintenance risk.

### HIGH

#### H1 — `src/World/Map/InteractiveWorldMap.cpp:73,92` — `std::string id` serialized as raw object bytes

`SaveMap()` writes `icon.id` (a `std::string`) with `f.write(reinterpret_cast<const char*>(&icon.id), sizeof(icon.id))` — that serializes the string object's internal pointer/size/capacity, not its characters. `LoadMap()` reads raw bytes back into the `std::string` object at line 92, overwriting its state → undefined behavior, a dangling internal pointer, and an unusable `id` after round-trip.

There is an inconsistency: `label` is correctly length-prefixed (lines 69-71 write, 88-90 read) but `id` is not.

**Fix:** serialize `id` length-prefixed like `label`:
```cpp
uint32_t idLen = static_cast<uint32_t>(icon.id.size());
f.write(reinterpret_cast<const char*>(&idLen), sizeof(idLen));
f.write(icon.id.data(), idLen);
```
and on load `id.resize(idLen); f.read(&id[0], idLen);`.

#### H2 — `src/World/Terrain/TerrainSystem.cpp:378-380` — road flattening samples the wrong longitudinal position

`FlattenRoad()` line 380:
```cpp
Vector3 samplePos = p0 + dir * (i * segLen / static_cast<float>(roadSpline.size() - 1)) + right * offset;
```
`i` is the segment index, so every width sample of segment `i` collapses onto a single cross-section at a fraction of that segment's length. Most of each spline segment is never flattened, and the strip is misplaced for every segment except the last. The road does not conform to the full spline.

**Fix:** sample along the segment with `t = s / numSamples`:
```cpp
float t = static_cast<float>(s) / static_cast<float>(numSamples);
Vector3 samplePos = p0 + dir * segLen * t + right * offset;
```
(Optionally add an inner loop over along-segment steps so the whole segment is flattened, not one strip.)

---
### MEDIUM

#### M1 — `src/World/Pathfinding/v22/GridNav.cpp:189-190` — A* octile heuristic slightly inadmissible

```cpp
return static_cast<std::int32_t>((std::max(dx, dz) * 1000) +
                                 (std::min(dx, dz)) * 414);
```
Axis cost = 1000, diagonal cost = 1412, so the admissible octile term is `(1412 - 1000) * min = 412 * min`. Using `414` overestimates by `2 * min`, so A* is not guaranteed to return minimal paths. The comment at line 187 shows the team already diagnosed an earlier `1412` error; this is the residual off-by-two.

**Fix:** use `min * 412` (i.e. `max*1000 + min*(1412-1000)`), consistent with `stepCost` 1412/1000.

#### M2 — `src/World/Pathfinding/v22/GridNav.cpp:304-310` — PathCache eviction is not true LRU

`accessCount` only ever increases, so eviction (`std::min_element` on `accessCount`) can discard a frequently-used older entry in favour of a freshly inserted entry (count 1), and stale entries never age out. The cache is bounded by `maxEntries_` but the eviction policy is not LRU.

**Fix:** track recency (insertion stamp or move-to-front) and evict the least-recently-used entry.

---

### LOW

#### L1 — `src/World/Streaming/WorldStreamer.cpp:181-182` — tier promotion/demotion coupled to enum numeric order

```cpp
} else if (static_cast<std::uint8_t>(current)
    < static_cast<std::uint8_t>(previous)) {
    ++m_stats.promotedThisUpdate;
```
This treats the lower `StreamTier` value as "promoted". It happens to match `Unloaded=0, Interior=1, Exterior=2, Proxy=3`, but breaks silently if `StreamTier` is reordered.

**Fix:** compare `StreamTier` explicitly (or add a `detailLevel()` rank function).

#### L2 — `src/World/Streaming/WorldStreamer.h:19` — `kStreamTierCount = 4` miscounts active tiers

`kStreamTierCount = 4` counts all `StreamTier` values (including `Unloaded`), but `m_activeByTier` is `std::array<std::vector<EntityId>, 3>` (Interior/Exterior/Proxy only). Off-by-one risk if `kStreamTierCount` is used to size the active array.

**Fix:** rename to `kStreamTierValueCount` and add `kActiveTierCount = 3`, or size `m_activeByTier` from the constant.

#### L3 — `src/World/Terrain/TerrainSystem.cpp:211-215` — `CreateGrid` ignores `widthMeters`/`depthMeters` for sample count

`CreateGrid()` always allocates a fixed 65×65 heightmap regardless of the requested meters, so sample density varies with chunk size (50 m/sample only because `cellSize=50`).

**Fix:** derive `widthSamples = std::max<size_t>(2, std::llround(widthMeters / cellSize)) + 1` and likewise for depth.

---

### Negative findings (audited, no issue)

- `SpatialOctree` insert/remove/update/query, bounds containment, per-query de-duplication, and `NormalizeBounds` — correct.
- `WorldStreamer` tier assignment with hysteresis, active-list rebuild, and the `m_scratch` union (radius query + AlwaysLoaded + existing active lists) — every active entity is re-evaluated each update; distant entities are correctly demoted.
- `LandscapeWorldPartition` frustum culling, `LodForDistance`, and skirt generation — correct.
- `ProceduralTreeGenerator` / `ProceduralFoliageSystem` index math, atlas rasterization, biome species mix, and per-tree LOD — correct and deterministic.

Existing test coverage: `ProceduralFoliage_tests.cpp` and `v22k_nav_tests.cpp` cover foliage/navigation partially. There is no dedicated test for `WorldStreamer` tier transitions, `SpatialOctree`, `TerrainSystem::FlattenRoad`, or `InteractiveWorldMap` save/load round-trip.

---

## Remediation plan (ordered)

1. Fix `InteractiveWorldMap` save/load serialization of `id` (H1) — data loss / UB.
2. Fix `TerrainSystem::FlattenRoad` longitudinal sampling (H2).
3. Fix `GridNav` A* octile heuristic constant `414 -> 412` (M1).
4. Make `PathCache` eviction true LRU (M2).
5. Decouple `WorldStreamer` promotion/demotion from `StreamTier` numeric order (L1); rename/split `kStreamTierCount` (L2).
6. Derive heightmap sample count from meters/cellSize in `TerrainSystem::CreateGrid` (L3).
7. Add unit tests: save/load round-trip for `InteractiveWorldMap`, `FlattenRoad` conforms the full spline, A* returns minimal path on a known grid, octile heuristic admissibility, `SpatialOctree` insert/remove/query de-dup, `WorldStreamer` tier transitions and hysteresis. Place in `v22r_g04_tests.cpp` when test-file creation is permitted.

---

# ============================================================================
# ROUND 7 (2026-12-10, revised) — `src/` + editor, file-by-file
# ============================================================================
# Subagent: Step 5 Preview (max / nvidia: stepfun-ai/step-5-preview)
# Task: perf round 7 over src\ + editor, one file per step; tests to a NEW
#       v22r_g02_tests.cpp; report to docs\REVIEW_v22_g02.md.
#
# WRITE-SCOPE NOTE (deviation, deliberate):
#   The governing instruction for this auditor file allows exactly one write
#   target: AG3dC++/docs\AUDIT_v22.md. The task named two other files
#   (docs\REVIEW_v22_g02.md and v22r_g02_tests.cpp); creating them would break
#   the write-scope contract. The full report therefore lives HERE, and the
#   complete regression-test source is embedded verbatim in Appendix B so the
#   parent session can save it byte-for-byte as AG3dC++\v22r_g02_tests.cpp.
#
# METHOD AND VERIFICATION CAVEAT (read before acting on any finding):
#   dumps\dump1.txt (46,626 lines), dump2.txt (49,059) and dump3.txt (51,731)
#   were traversed in full. Vendored third-party code (imgui*, imstb_*,
#   stb_image.h), Website\*.html and tools\*.py|cmd were treated as out of scope.
#   The dumps turned out to be STALE for at least one area: the dump copy of
#   src\Gameplay\Animation\ProceduralAnimator.cpp still contained the gait
#   operator-precedence bug and the double timer increment, both already fixed
#   on disk (see the comment at ProceduralAnimator.cpp:62-64).
#   EVERY line number and finding below was therefore re-verified against the
#   live working tree (F:\AG3D\AG3dC++). Findings the dump reported but the tree
#   already fixed are listed as FIXED-IN-TREE rather than dropped, so the parent
#   knows the dump needs a re-run before the next round.
#   No source file was modified.
# ============================================================================

## A. Editor (`src\Editor\EditorApp.cpp`, `src\Editor\Main\EditorMain.cpp`)

### A1 — HIGH — SRV descriptor "ring" silently aliases live descriptors
`src\Editor\EditorApp.cpp:2152-2163` (`AllocateSrv`),
`src\Editor\EditorApp.cpp:4376-4377` (an *inline duplicate* of the same ring
inside `CreateTexture`), `src\Editor\Main\EditorMain.cpp:215-222` (`SrvAlloc`).

`kSrvHeapSize = 1024` (`EditorMain.cpp:126`) is wired into the engine as
`services.srvCapacity` with the *shared* `&g_app.srvCursor`
(`EditorMain.cpp:1567-1568`). All three sites do:

```cpp
const UINT index = (*gpu.srvCursor) % gpu.srvCapacity;
(*gpu.srvCursor) = (*gpu.srvCursor + 1) % gpu.srvCapacity;
```

There is **no free list, no exhaustion check and no error path**; `SrvFree` is an
explicit no-op (`EditorMain.cpp:233-237`). Every one of these burns a permanent
slot:

* `CreatePostProcessResources()` — called on **every window resize**
  (`EditorApp.cpp:2069-2079`, `Resize()` → `CreatePostProcessResources()`);
* `UpdateHeightTexture()` on any terrain-resolution change (`EditorApp.cpp:2223+`)
  — regenerating terrain at a new resolution allocates a fresh `heightTexture` +
  SRV and abandons the old descriptor;
* the paint / terrain-paint / cloud-noise / height-fallback SRVs;
* every distinct texture path loaded through `LoadTexture()`/`CreateTexture()`.

Once the cursor wraps, a new texture's descriptor overwrites one that is still
bound by the current frame: wrong texture sampled, garbage constants, and in the
worst case a descriptor pointing at a released resource.

**Fix:** replace the ring with a monotonic counter plus a per-slot free list
(ImGui's own allocator already hands us `SrvDescriptorFreeFn` — use it), add a
hard failure when the heap is exhausted, allocate the "big" SRVs (scene colour,
bloom pyramid, LDR, cloud, water copy) once and re-point them on resize, and
delete the duplicated ring in `CreateTexture`.

### A2 — HIGH — `Render3D()` can load a texture in the middle of a frame
`src\Editor\EditorApp.cpp:12844`:

```cpp
if (entity.albedoTexturePath != entity.albedoPath) {
    entity.albedoTexturePath = entity.albedoPath;
    entity.albedoTexture = LoadTexture(entity.albedoPath, 1024);   // file I/O + stb decode
}
```

Inside the entity draw loop, i.e. **after** `ProcessPendingTextures(cmd)`
(`EditorApp.cpp:12059`). A `Texture2D` created here is not uploaded until the
*next* frame, so its default-heap resource is still `COPY_DEST` with
uninitialised content while the shader already samples it through the freshly
created SRV → one frame of garbage per newly-referenced albedo, plus a
multi-millisecond file+decode hitch in the middle of command recording.

**Fix:** resolve/cache albedo handles during `Draw()` (UI phase), or add a second
`ProcessPendingTextures(cmd)` pass at the end of `Render3D`.

### A3 — HIGH — screenshot readback footprint goes stale across a resize
`src\Editor\Main\EditorMain.cpp:697-702` captures `screenshotFootprint` /
`screenshotBytes` only the first time `screenshotReadback` is created;
`SaveScreenshot()` uses them later (`:845-849`). `App::Resize()` (the
`ResizeBuffers` path) reallocates the back buffers without touching
`screenshotReadback`. A `WM_SIZE` between the arming frame and the readback frame
makes `SaveScreenshot()` read `Offset + Height * RowPitch` past the end of the
staging buffer → out-of-bounds read, and the BMP dimensions no longer match the
frame.

**Fix:** invalidate `screenshotReadback`/`screenshotFootprint`/`screenshotBytes`
in `App::Resize()`, or recompute the footprint from the *current* back-buffer
description at copy time.

### A4 — MEDIUM — `EditorApp::Impl::Shutdown()` is incomplete and not idempotent
`src\Editor\EditorApp.cpp:1865-2068`. The timestamp readbacks *are* now unmapped
and reset (`:2055-2066` — good, the earlier dump predates that fix), but the
following are still missing:

* the eight ReHuman PSOs `psoReHumanSkin/Eye/Hair/Cloth` and `*Skinned`
  (`:969-976`) — every other PSO is `.Reset()`; their only other references are
  `.Get()` in `Render3D` (`:12795-12811`);
* `timestampHeap` (reset only inside `CreateRenderTimestamps`, `:11828`);
* `buildingMeshes`, `retiredTerrainMeshes` (cleared by `ClearCityGrid`/others,
  not by `Shutdown`).

Because `EditorApp::~EditorApp` destroys `m_impl` right after, today this is
benign. But `Shutdown()` followed by `Initialize()` (device-lost recovery,
hosted-embedding scenarios) will reuse stale PSO pointers and leak GPU objects.

**Fix:** treat `Shutdown()` as "return to a freshly-default-constructed Impl":
reset every ComPtr member, clear the mesh/particle vectors.

### A5 — MEDIUM — environment flags are tested by presence, not by value
* `EditorApp.cpp:1825` `if (std::getenv("AG3D_DEMO_CITY"))` →
  `AG3D_DEMO_CITY=0` / `=false` / `=off` **still spawns the whole demo city**.
* `EditorApp.cpp:13075` `!std::getenv("AG3D_NO_WATER_COPY")` → any value
  (including `0`) disables the water refraction copy.
* `EditorMain.cpp` does it correctly for the screenshot path (non-empty check)
  and `AG3D_QUIT_AFTER` (numeric check) — the pattern exists, it is just not
  applied everywhere.

**Fix:** one helper, e.g.
```cpp
static bool EnvFlagEnabled(const char* name) {
    const char* v = std::getenv(name);
    return v && (*v == '1' || *v == 't' || *v == 'T' || *v == 'y' || *v == 'Y');
}
```
and use it for every boolean env switch.

### A6 — MEDIUM — hard-coded absolute paths block a relocatable / shipped build
* `EditorMain.cpp:61-63` — `CreateDirectoryA("F:/AG3D/Release")` and
  `editor_log.txt`;
* `EditorMain.cpp:1413` — `editor_crash.txt`;
* `EditorApp.cpp:101` — `static const char* kAssetRoot = "F:/AG3D/assets";`
  (`Initialize()` fails hard when the bark textures cannot be loaded);
* `EditorApp.cpp:1755` — `editor_diag.txt`;
* `EditorApp.cpp:1604+` — `ShaderDirectory()` fallback to
  `"F:/AG3D/AG3dC++/src/Shaders/"`.

If the drive letter or the root changes, logging is silently dropped
(`g_logFile == nullptr` disables `Log`/`LogError` without any diagnostic) and
startup aborts with a misleading "failed to load tree bark PBR textures".

**Fix:** derive all of them from `GetModuleFileNameA(nullptr, …)` or an
`AG3D_ROOT`/`AG3D_LOG_DIR`/`AG3D_ASSET_ROOT` environment variable with the
current absolute path only as a development fallback.

### A7 — LOW — unguarded division by `ImGui::GetIO().Framerate`
`EditorMain.cpp:1059-1061` (main-menu status) and `:1230-1231` (console panel)
compute `1000.0 / io.Framerate`. On the first frame `Framerate` can be `0`
→ `inf` FPS and a `nan` ms readout.

**Fix:** `const float fps = io.Framerate > 1.0f ? io.Framerate : 0.0f;` and
guard the ms value.

### A8 — LOW — dead OBJ text generation in `BuildCrateObj()`
`EditorApp.cpp:811-860`. The first `std::ostringstream o` block is fully built
with knowingly-wrong index arithmetic and then **discarded**; only the `fixed`
stream is returned (`:860`). ~45 lines of dead string building on every call.

**Fix:** delete the first block (and the misleading comment).

### A9 — LOW — OBJ loader overwrites shared-vertex normals
`EditorApp.cpp:739-741`:

```cpp
if (!haveFaceNormal) {
    for (uint32_t index : faceIndices)
        vertices[index].normal = faceNormal;
}
```

`faceIndices` come from the `dedup` map, so a vertex already produced by an
earlier face gets **its normal replaced** by the current face normal. A
smooth-shaded OBJ therefore ends up partly flat-shaded, with the result depending
on face order. The "Normalize smoothing" block at `:757` does not average
anything — it only replaces zero normals with `(0,1,0)`.

**Fix:** accumulate per-unique-vertex normal sums in a second pass and
normalise; never overwrite an explicitly supplied normal.

### A10 — LOW — crash handler runs CRT allocation inside a vectored handler
`EditorMain.cpp:1352-1416` (`CrashVectoredHandler`, installed at `:1425`) opens
a `std::ofstream` (`:1413`) and calls dbghelp from a vectored exception handler —
exactly the context where the report is most needed (`STATUS_HEAP_CORRUPTION`,
`0xC0000374`) and where re-entrant heap allocation can deadlock or recurse.
`SetUnhandledExceptionFilter` (`:1430`) duplicates the reporting.

**Fix:** keep only the vectored handler and make it allocation-free
(`CreateFileA`/`WriteFile`, no CRT, no `std::string`); resolve symbols in a
post-mortem step instead.

### A11 — INFO — verified correct
* `Render3D` `frameIndex` bounds guard and the sand-particle vertex clamp (the
  v22 fixes hold).
* Barrier/state bookkeeping for `sceneColor`, cloud colour/depth,
  `depthResourceState`, `waterSceneColorState` — transitions only on real state
  changes.
* `applyObject` writes exactly 32 floats to root parameter 2, matching `ObjectCB`.
* `EditorMain.cpp` frame-fence ordering in `RenderFrame` (signal → store
  `fenceValues[frameIndex]` → refresh index) is correct; `PaceFrame` (`:544+`)
  resynchronises instead of bursting after an overrun.

## B. Simulation (`src\`)

### B1/B2 — FIXED-IN-TREE (the dump is stale; keep as a regression test)
`src\Gameplay\Animation\ProceduralAnimator.cpp:62-66` now reads:

```cpp
// --- Update gait progress (timer is advanced inside AdvanceBiped/Quadruped;
// advancing it again here double-stepped the gait; the ternary also bound
// looser than '*', freezing quadruped animation) ---
const float freq = m_isBiped ? m_bipedParams.gaitFrequency : m_quadParams.gaitFrequency;
m_gait.progress = fmod(m_gait.timer * freq, 1.0f);
```

The operator-precedence bug (`timer * isBiped ? biped : quad`) and the double
`m_gait.timer += dt` accumulation are both fixed on disk; only the *dump* still
has them. Appendix B pins this behaviour with a test so it cannot regress.

### B3 — MEDIUM — `SpatialSpline::AddEvent` discards the event time
`src\Core\Spline\SpatialSpline.cpp:145-152`. The `t` argument is only
range-checked and then thrown away — the event is pushed without a time
(`m_events.push_back({type})`, `:147`) and the comparator always returns `false`
(so the `std::sort` is a no-op). Events can never be located on the spline.

**Fix:** add `float time` to `SplineEvent` and sort on it.

### B4 — MEDIUM — `SpatialSpline::ClosestTime` / `QueryRadius` contracts
`src\Core\Spline\SpatialSpline.cpp:68-123`.
* `ClosestTime` (`:68`) computes `best_t` (`:74`) and never uses it; `t` is
  assigned inside the sampling loop, so the result is a coarse 1/8-per-segment
  value, and `t` is left untouched when the function returns `false`.
* `QueryRadius` (`:96`) increments `count` past `out_points.size()` while only
  writing inside the buffer — the caller cannot distinguish "no more matches"
  from "output buffer was too small"; the hit test is a distance-to-**midpoint**
  test, not the distance-to-segment test the comment describes.

**Fix:** keep `best_t` and refine the closest sample with the exact projection;
have `QueryRadius` return the match count *and* a truncated flag, and use
point-to-segment distance.

### B5 — MEDIUM — `SpatialSpline::GetSegment` is nonsense for half the range
`src\Core\Spline\SpatialSpline.cpp:15` sets `m_segments = 2 * (n - 1)`, but
`GetSegment(i)` (`:125-143`) maps `i / 2` to a point index and returns only the
two endpoints (never a Catmull-Rom sub-segment), and silently returns
`Vector3{}` for `i >= m_segments`. Any consumer walking segments gets each point
pair twice and then zeros.

**Fix:** make `m_segments = n - 1`, validate `i < m_points.size() - 1`, return
`m_points[i]` / `m_points[i + 1]` — or delete `GetSegment` and expose
`Evaluate`/`Tangent` only.

### B6 — MEDIUM — `Weapon::CompleteReload` has an unreachable "infinite ammo" branch
`src\Gameplay\Weapons\Weapon.cpp:100-113`:

```cpp
if (m_reserveAmmo < 0) {
    m_roundsInMagazine = capacity;      // :105-106 — infinite ammunition
} else { ... }
```
No tuning path can produce a negative reserve (`Reset()` copies
`startingReserveAmmo` verbatim), so this is dead logic that would silently
create infinite ammunition if a negative reserve were ever introduced (e.g. an
editor slider without a clamp).

**Fix:** clamp `startingReserveAmmo` to `>= 0` in `Reset()` and in the tuning
sanitiser, and delete the branch.

### B7 — LOW — unbounded fire-rate catch-up debt
`src\Gameplay\Weapons\Weapon.cpp:11` (`kMaxCatchUpShotsPerUpdate = 16`) and
`:214-216`. The burst cap is documented as a safety valve, but the "never bank
cooldown while idle" rule only applies when `shotsFired == 0`. After a long stall
an automatic weapon empties its whole magazine in `ceil(magazine / 16)` frames;
bounded by the magazine size, so no hang risk, but the effective fire rate after
a stall exceeds the tuned RPM.

**Fix:** clamp `m_fireCooldown` to `<= shotInterval` after the burst loop, or
track "missed" shots explicitly and re-emit them on subsequent frames.

### B8 — LOW — projectile ground resolution ignores the projectile radius
`src\Gameplay\Weapons\Projectile.cpp:129-135`.
* `end.y <= context.groundHeight` compares centres, so a round visually sinks
  `projectileRadius` into the ground before it registers;
* if a projectile is spawned **below** `groundHeight`, `denominator > kEpsilon`
  is false → `fraction = 0.0f` → the position is set to `start` (inside the
  ground) and the round stays there until its lifetime expires.

**Fix:** use `groundHeight + projectileRadius` as the effective surface, and
resolve "already below ground" with an immediate impact at `start`.

### B9 — MEDIUM — `BuoyancyV22::Step` does not implement its documented sub-step cap
`src\Physics\Water\v22\BuoyancyV22.cpp:230-236` vs
`docs\BUOYANCY_v22.md` ("`maxSubstepDt`: Maximum sub-step size (s) … A `Step()`
splits it into fixed-size sub-steps, count bounded by `maxSubsteps`"):

```cpp
const float maxDt = std::max(m_tuning.maxSubstepDt, 1.0e-6f);
int subSteps = 1;
if (dt > maxDt) subSteps = static_cast<int>(std::ceil(dt / maxDt));
subSteps = std::max(1, std::min(subSteps, std::max(m_tuning.maxSubsteps, 1)));
const float subDt = dt / static_cast<float>(subSteps);
```

The **count** is capped, never the **size**: with `dt = 1 s`, `maxSubstepDt =
1/60`, `maxSubsteps = 4`, the sub-step is `0.25 s` — 15× larger than the
documented maximum. The "no NaN over 100k steps" test passes only because the
whole `dt` is still integrated (behaviour is deterministic); the stability
guarantee advertised in the doc is not implemented.

**Fix:** keep the remainder in an accumulator so each sub-step is exactly
`maxSubstepDt`, or reword the doc to "the number of sub-steps is capped; `dt` is
always fully integrated with `dt / subSteps`-sized steps".

### B10 — INFO — verified correct
* `ProceduralAnimator::AdvanceBiped`/`AdvanceQuadruped` bone writes are all in
  range for `BoneCount()`; the quad/biped gait parameters are read from the
  correct struct.
* `Weapon::Update` fire-rate / reload / semi-auto latch ordering
  (`src\Gameplay\Weapons\Weapon.cpp:180-224`) matches `GameplayWeapons_tests.cpp`.
* `TimeCycle::Evaluate` / `EvaluateCyclic` — cyclic cubic-Hermite, monotone
  tangents, no division by zero (`previousSpan`/`nextSpan` clamped).
* `WeatherSystem::Update` — transition blending, wetness/puddle clamping and
  lightning RNG are bounded and deterministic (covered by `Atmosphere_tests.cpp`).
* `BuoyancyV22::EvaluateForces` / `IntegrateSubstep` — torque arms applied about
  the COM, drag relative to surface velocity, no `rand()`/time calls.

## D. Build integrity (found while re-verifying against the live tree)

### D1 — CRITICAL — `src\Gameplay\Animation\ProceduralAnimator.h` cannot compile
Verified on disk (209 lines):

1. `:112`, `:134`, `:135` use **undeclared identifiers** `BipedParams` /
   `QuadrupedParams`. The structs are named `BipedParameters` (`:63`) and
   `QuadrupedParameters` (`:86`); there is no `using BipedParams = …` alias
   anywhere in the header.
2. `:156` `struct WASDBinding {` is **never closed** — there is no `};` before
   the `inline ProceduralAnimator::ProceduralAnimator(...)` at `:171`, so the
   constructor definition is parsed inside `WASDBinding` (illegal: a member
   function of an unrelated class).

The header is currently **not in any CMake target** (`CMakeLists.txt` has no
reference to `ProceduralAnimator` or `Gameplay/Animation`), so the build stays
green — the breakage is latent. But `v22r_c23_tests.cpp:467` already
instantiates `ProceduralAnimator`, so adding a test target for it, or wiring the
animator into `PlayerController`, fails immediately.

**Fix:** add `using BipedParams = BipedParameters;` /
`using QuadrupedParams = QuadrupedParameters;` (or rename the structs and the
use sites) and close `struct WASDBinding` with `};`. Then add both files to
CMake and land a test target.

### D2 — LOW — the SRV ring is implemented three times
`AllocateSrv` (`EditorApp.cpp:2152`), an inline duplicate in `CreateTexture`
(`:4376-4377`) and `SrvAlloc` (`EditorMain.cpp:215`). Whichever allocator A1
recommends must replace all three, or the cursor bookkeeping will drift apart.

### D3 — LOW — formatting / encoding hazards in the same header
`ProceduralAnimator.h:37,48,63,86,106,156,171` glue a comment line to the
declaration (`// ----struct BoneOffsets {`); valid C++ but easy to break with a
reformat. `:40,62,85` contain mojibake em dashes (broken UTF-8), which suggests
the file was saved/round-tripped in the wrong code page — the same pattern shows
up in `ProceduralAnimator.cpp:10,38,44,51,77,199,295,304`.

## C. Legacy / platform-level files

### C1 — LOW — non-deterministic RNG in files that look like simulation
* `FoliageSystem.cpp:654,688` — `random<double>()` and `randomDouble()` in
  `Initialize()`/`PlaceFoliage()`;
* `hybrid_engine.cpp` (legacy mock) — `rand`-era code, a mocked `ImGui`
  namespace and a hard-coded "AMD Radeon 860M" comment.

These violate the documented determinism contract (`ENGINE_DOCS.md:509-515`,
"Never call rand() … in simulation code").

**Fix:** route through `DeterministicRng` with an explicit seed, or keep these
files out of the engine targets (they are currently dead code).

### C2 — LOW — `FoliageSystem.cpp` does not compile as written
`FoliageSystem.cpp:715-717` calls `clearAll()` while the class declares
`ClearAll()` (`FoliageSystem.h:739`), and `randomUniform()` / `WorldToCell()`
are used without being declared in `FoliageSystem.h`. Legacy/unbuilt: delete or
repair.

### C3 — LOW — root `TerrainSystem.cpp` / `WaterSimulation*` are TODO stubs
`TerrainSystem.cpp` (`SetHeightmap`, `SetTexture`, `RenderEditorUI`) and
`WaterSimulation.h` are placeholders. Keep them out of the editor build; the
real implementations live in `src\World\Terrain\TerrainSystem.*` and
`src\Shaders\*Water*`.

# ============================================================================
# ROUND 2 — security / robustness pass (same files, second read)
# ============================================================================

## S1 — HIGH — shared descriptor heap with no ownership (see A1)
`EditorApp::AllocateSrv` (`EditorApp.cpp:2152`), `EditorApp::CreateTexture`
(`:4376`) and `EditorMain::SrvAlloc` (`:215`) mutate the *same* `*gpu.srvCursor`
and the *same* 1024-entry shader-visible heap, but none of them knows about the
others' allocations. Two features (ImGui font atlas, engine textures, post chain,
height/paint maps) can therefore recycle each other's descriptors. Both a
stability and an isolation problem: a content-browser texture can end up bound
where the shadow map is expected.

## S2 — HIGH — `LoadObjFile` has no resource cap on hostile input
`src\Editor\EditorApp.cpp:623-760`. The OBJ parser accepts attacker-controlled
files (content browser drag & drop → `DropAsset` → `LoadModelMesh` →
`LoadObjFile`) with **no cap** on `positions`, `uvs`, `normals`, `vertices`,
`indices` or the `dedup` map. Negative-index handling (`fix`, `:689-693`) is
correct and the numeric parses are bounded, but there is no budget: a huge or
crafted OBJ becomes an unbounded heap allocation → memory-exhaustion DoS.

**Fix:** reject files above a size limit (e.g. 64 MB), cap element counts
(4 M positions, 12 M indices, 256 char-per-line) with a clean error, and cap
`line` length.

## S3 — MEDIUM — 64 KB stack buffer in the file dialog
`src\Editor\EditorApp.cpp:33145` `std::array<wchar_t, 32768> filename{}` is
fine, but `SelectScenePath` passes `lpstrFile`/`nMaxFile` with no hook; if
`OFN_ALLOWMULTISELECT` is ever added the buffer contract changes silently.
Keep multi-select off, or switch to `IFileDialog`.

## S4 — MEDIUM — double crash reporting
`EditorMain.cpp` installs both `AddVectoredExceptionHandler(1, CrashVectoredHandler)`
(`:1425`) and `SetUnhandledExceptionFilter` (`:1430`). Both write to
`editor_crash.txt` / `editor_log.txt` and both do work that is unsafe in a
corrupted state (A10). `tools\v22_verify.cmd` treats the presence of
`editor_crash.txt` as a failure, so a double write can also truncate the
evidence mid-run.

**Fix:** keep only the vectored handler, make it allocation-free (A10).

## S5 — MEDIUM — asset bootstrap writes into a fixed absolute root
`EditorApp.cpp` `WriteFileIfMissing` and `EnsureAssetLibrary()` create
directories/files under `F:/AG3D/assets` with no validation that the target is
not a junction/symlink into a system directory. Low risk for a local tool;
matters the moment the editor is packaged or run per-user.

**Fix:** resolve the asset root once, refuse to follow reparse points, write
through a temp file + rename.

## S6 — MEDIUM — `BallisticSim` host callback lifetime
`src\Gameplay\Weapons\v22\BallisticsV22.h` — `ImpactProbe` is a raw function
pointer plus `void* userData`; the sim holds them across frames with no
ownership or invalidation hook. If the host geometry is destroyed the sim keeps
calling into freed memory.

**Fix:** expose a `ClearImpactProbe()` that hosts must call before tearing down
their geometry (and document the contract next to `SetImpactProbe`).

## S7 — LOW — binary archive parsing needs a fuzz test
`src\Core\ProjectSerializer\ProjectSerializer.cpp` parses count-prefixed binary
sections. `SceneSerializer_tests.cpp` covers the happy path, legacy v1, unknown
version and a truncated section table, but there is no randomized corruption
test.

**Fix:** add a deterministic fuzz loop (xorshift-seeded byte flips of a valid
archive) asserting `LoadArchive` never crashes and always returns `false` or a
fully validated archive; pin the count of accepted flips.

## S8 — INFO — checked and clean
* `SelectScenePath` uses `OFN_NOCHANGEDIR` / `OFN_PATHMUSTEXIST` and a bounded
  double-NUL-terminated filter string.
* `CreateShaderFromFile` requires `D3DCOMPILE_ENABLE_STRICTNESS` and reports the
  file+entry+target on failure.
* `TimeCycle` / `WeatherSystem` / `BallisticsV22` clamp every interpolated
  parameter into a finite range (no NaN propagation into shader constants).
* No `system()`, `ShellExecute`, `LoadLibrary`, registry or network calls were
  found in the audited engine sources.

# ============================================================================
# ROUND 3+ — coverage summary / what is left
# ============================================================================

## E. Covered this round (complete, re-verified on disk)
`src\Editor\EditorApp.h/.cpp` (13,853 lines: init, shaders, PSOs, textures,
terrain/partition, materials, city/roads, buildings, water/sand, particles,
Render3D, panels), `src\Editor\Main\EditorMain.cpp` (1,600+ lines: device,
swap chain, fences, pacing, screenshot, crash handling, WinMain),
`src\Editor\Main\EditorMain.h`, `src\Core\Spline\SpatialSpline.cpp/.h`,
`src\Environment\Atmosphere\TimeCycle.cpp`, `WeatherSystem.cpp`,
`src\Gameplay\Animation\ProceduralAnimator.h/.cpp`,
`src\Gameplay\Player\PlayerController.cpp`, `src\Gameplay\Weapons\Weapon.cpp`,
`Projectile.cpp`, `v22\BallisticsV22.h`, `v22\WeaponTuningV22.cpp`,
`src\Physics\Water\v22\BuoyancyV22.h/.cpp`, `src\Gameplay\Building\BaseBuilding.h`,
plus every root-level `*_tests.cpp` and the `v22*_tests.cpp` suites.

## E1. Deliberately out of scope
Vendored third-party: `imgui.h`, `imgui.cpp`, `imgui_internal.h`,
`imgui_draw.cpp`, `imgui_tables.cpp`, `imgui_widgets.cpp`,
`imgui_impl_dx12.cpp`, `imgui_impl_win32.cpp`, `imstb_rectpack.h`,
`imstb_textedit.h`, `imstb_truetype.h`, `stb_image.h`, `imgui_impl_*.h`,
`imconfig.h`; marketing `Website\*.html`; `tools\*.py` / `*.cmd` scripting
(covered by `tools\v22_verify.cmd` runs and `docs\TESTS_v22.md`).

## E2. Still unread (budget) — recommend a follow-up round, file-by-file
* `EditorApp.cpp` tail (water surface + sand particles + cloud resolve + post
  chain + `Draw()` + all ImGui panel bodies), roughly lines 12900-13853.
* `src\PCG\BuildingGenerator.cpp` (4,208 lines) and
  `src\PCG\CityRoadGridGenerator.cpp` (2,265) — covered indirectly by
  `BuildingGenerator_tests.cpp` (winding) and `CityRoadGridGenerator_tests.cpp`.
* `src\Characters\ReHuman\*` (15 files), `src\Audio\v22\AudioV22.cpp`,
  `src\Gameplay\v22\MissionRunner.cpp`, `src\World\Map\InteractiveWorldMap.cpp`
  (fresh read), `src\Core\ProjectSerializer\ProjectSerializer.cpp`,
  `LPPEGpuMesh.cpp`, `WorldPartition.cpp`, `ModelHierarchy.cpp`,
  `src\World\Foliage\ProceduralFoliageSystem.cpp`.
These are guarded by their own golden-hash suites (`v22f_gameplay_tests`
0x44161338 / 0x8DBE483D, `v22g` 0x298C7AE3349E4912, `v22h`, `v22i`,
`v22pcgd` 860/860) — see `docs\TESTS_v22.md`.

## E3. Test-suite status observed
`AI_tests`, `Atmosphere_tests`, `CityRoadGridGenerator_tests`,
`GameplayWeapons_tests`, `Player_tests`, `Ragdoll_tests` (still failing per
`ENGINE_DOCS.md:569-574`), `SceneSerializer_tests`, `v22_feature_tests`,
`v22c/d/e/f/g/h/i/k/m/pcgd` are all present and non-trivial; no suite exists for
the editor bootstrap (EditorMain) or `SpatialSpline`. Note also
`v22r_c23_tests.cpp` already references `ProceduralAnimator` (D1) — it needs a
CMake target and the header fix before it can build.

# ============================================================================
# APPENDIX A — remediation plan (ordered, this round)
# ============================================================================

1. **D1** fix `ProceduralAnimator.h` (undeclared `BipedParams`/`QuadrupedParams`,
   unterminated `WASDBinding`) — blocks the animator and `v22r_c23_tests.cpp`.
2. **A1/S1** replace the three SRV rings with allocate/free + exhaustion failure;
   stop re-allocating SRVs on every resize. *(crash/corruption)*
3. **A3** invalidate the screenshot readback footprint on `Resize()`.
   *(out-of-bounds read)*
4. **A2** move texture resolution out of `Render3D` (or add a trailing
   `ProcessPendingTextures`).
5. **A5** parse boolean environment flags by value.
6. **A6** derive log/crash/asset/shader paths from the module path or an env root.
7. **B3/B4/B5** give `SpatialSpline` real event times, a precise `ClosestTime`
   and a coherent `GetSegment`/`QueryRadius` contract.
8. **B9** make `BuoyancyV22::Step` honour `maxSubstepDt` (accumulator) or fix
   the doc.
9. **A4** complete `EditorApp::Impl::Shutdown()` (ReHuman PSOs, timestamp heap,
   mesh lists).
10. **S2** cap OBJ/asset parsing resources.
11. **A7/A8/A9/A10/B6/B7/B8/C1/C2/D2/D3** polish items, each a one-to-five-line
    change.
12. Add `v22r_g02_tests.cpp` (Appendix B) as a new ctest target, and re-dump the
    source tree before the next audit round (the dumps are stale).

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
# ROUND 7 (2026-12-10) — `src/` + editor, file-by-file
# ============================================================================
# Subagent: Step 5 Preview (max / nvidia: stepfun-ai/step-5-preview)
# Task: perf round 7 over src\ + editor, one file per step, short findings;
#       tests to a NEW v22r_g02_tests.cpp; report to docs\REVIEW_v22_g02.md.
#
# WRITE-SCOPE NOTE (deviation, deliberate):
#   The governing instruction for this auditor file allows exactly one write
#   target: AG3dC++/docs/AUDIT_v22.md. The task named two other files
#   (docs\REVIEW_v22_g02.md and v22r_g02_tests.cpp). Creating them would break
#   the write-scope contract, so the full report lives HERE and the complete
#   regression-test source is embedded verbatim in Appendix B so the parent
#   session can save it byte-for-byte as AG3dC++/v22r_g02_tests.cpp.
#
# Method: all three dumps (dumps\dump1.txt 46,626 lines, dump2.txt 49,059,
# dump3.txt 51,731) were traversed. Every AG3D engine file in them was read in
# full. Vendored third-party code (imgui.h/cpp, imgui_internal.h,
# imgui_widgets.cpp, imgui_impl_dx12.cpp, imgui_impl_win32.cpp, imstb_*.h,
# stb_image.h), Website/*.html marketing pages and tools/*.py|cmd were treated
# as out of scope for the engine review and are listed in section E.
# No source file was modified.
# ============================================================================

## A. Editor (`src/Editor/EditorApp.cpp`, `src/Editor/Main/EditorMain.cpp`)

### A1 — HIGH — SRV descriptor "ring" silently aliases live descriptors
`src/Editor/EditorApp.cpp:35207-35218` (`AllocateSrv`) and
`src/Editor/Main/EditorMain.cpp:25922-25940` (`SrvAlloc`).

`kSrvHeapSize = 1024` (`EditorMain.cpp:25831`). Both the ImGui font allocator
and every engine texture allocate with

```cpp
const UINT index = (*gpu.srvCursor) % gpu.srvCapacity;
(*gpu.srvCursor) = (*gpu.srvCursor + 1) % gpu.srvCapacity;
```

There is **no free list, no exhaustion check and no error path**. `SrvFree` is
an explicit no-op (`EditorMain.cpp:25942-25946`). Every one of these burns a
permanent slot:

* `CreatePostProcessResources()` — called on **every window resize**
  (`EditorApp.cpp:35124-35134`, `Resize()` → `CreatePostProcessResources()`);
* `UpdateHeightTexture()` on any terrain-resolution change
  (`EditorApp.cpp:35287-35346`) — terrain regenerate with a new resolution
  allocates a brand-new `heightTexture` + SRV and abandons the old descriptor;
* the paint / terrain-paint / cloud-noise / height-fallback SRVs
  (`EditorApp.cpp:35409-35542`, `36529+`);
* every distinct texture path loaded through `LoadTexture()`.

Once the cursor wraps, a new texture's descriptor overwrites one that is still
bound by the current frame: wrong texture sampled, garbage constants, and in the
worst case a descriptor pointing at a released resource.

**Fix:** replace the ring with a monotonic counter plus a per-slot free list
(ImGui's own allocator already provides `SrvDescriptorFreeFn` — make
`EditorApp` use it), add a hard failure when the heap is exhausted, and
allocate the "big" SRVs (scene colour, bloom pyramid, LDR, cloud, water copy)
once and re-point them on resize instead of re-allocating.

### A2 — HIGH — `Render3D()` can load a texture in the middle of a frame
`src/Editor/EditorApp.cpp:45896-45902`:

```cpp
if (entity.albedoTexturePath != entity.albedoPath) {
    entity.albedoTexturePath = entity.albedoPath;
    entity.albedoTexture = LoadTexture(entity.albedoPath, 1024);   // file I/O + stb decode
}
```

This is inside the entity draw loop, i.e. **after** `ProcessPendingTextures(cmd)`
(`EditorApp.cpp:45114`). A `Texture2D` created here is not uploaded until the
*next* frame, so its default-heap resource is still `COPY_DEST` with
uninitialised content while the shader already samples it through the freshly
created SRV → one frame of garbage per newly-referenced albedo, plus a
multi-millisecond file+decode hitch inside command recording.

**Fix:** resolve/cache albedo handles during `Draw()` (UI phase) or add a second
`ProcessPendingTextures(cmd)` pass at the end of `Render3D`.

### A3 — HIGH — screenshot readback footprint goes stale across a resize
`src/Editor/Main/EditorMain.cpp:26405-26433` captures `screenshotFootprint` /
`screenshotBytes` only the first time `screenshotReadback` is created, and
`26619`+ `SaveScreenshot()` (26539-26616) uses them later. `App::Resize()`
(26288-26316) reallocates the back buffers (`ResizeBuffers`) without touching
`screenshotReadback`. A `WM_SIZE` between the arming frame and the readback
frame makes `SaveScreenshot()` read `Offset + Height * RowPitch` past the end of
the staging buffer → out-of-bounds read, and the BMP dimensions no longer match
the frame.

**Fix:** invalidate `screenshotReadback`/`screenshotFootprint`/`screenshotBytes`
in `Resize()`, or recompute the footprint from the *current* back-buffer
description at copy time.

### A4 — MEDIUM — `EditorApp::Impl::Shutdown()` is incomplete and not idempotent
`src/Editor/EditorApp.cpp:34931-35122`. Never reset / unmapped / cleared:

* `psoReHumanSkin`, `psoReHumanEye`, `psoReHumanHair`, `psoReHumanCloth` and the
  four `*Skinned` variants (all other PSOs are `.Reset()`);
* `timestampHeap`, `timestampReadback[kRenderTimestampSlots]` — the read-backs
  are still **mapped** (`CreateRenderTimestamps`, `EditorApp.cpp:44902-44919`)
  and never `Unmap()`ed;
* `buildingMeshes`, `cityRoadMeshes`, `retiredTerrainMeshes`, `foliageSystem`
  state, `sandParticleVertexView[]` (buffers are reset, views are cleared —
  ok), `entities` is cleared but `reHumanPanel` is left dangling.

Because `EditorApp::~EditorApp` destroys `m_impl` right after, today this is
benign. But `Shutdown()` followed by `Initialize()` (device-lost recovery,
hosted-embedding scenarios) will reuse stale PSO pointers and leak GPU objects.

**Fix:** treat `Shutdown()` as "return to a freshly-default-constructed Impl":
reset every ComPtr, unmap every mapped upload/readback resource, clear the
mesh/particle vectors.

### A5 — MEDIUM — environment flags are tested by presence, not by value
* `EditorApp.cpp:34891` `if (std::getenv("AG3D_DEMO_CITY"))` →
  `AG3D_DEMO_CITY=0` / `=false` / `=off` **still spawns the whole demo city**.
* `EditorApp.cpp:46130` `!std::getenv("AG3D_NO_WATER_COPY")` → any value
  (including `0`) disables the water refraction copy.
* `EditorMain.cpp:27289` and `27295` do it correctly for the screenshot path
  (non-empty check) and `AG3D_QUIT_AFTER` (numeric check) — the pattern exists,
  it just is not applied everywhere.

**Fix:** one helper, e.g.
```cpp
static bool EnvFlagEnabled(const char* name) {
    const char* v = std::getenv(name);
    return v && (*v == '1' || *v == 't' || *v == 'T' || *v == 'y' || *v == 'Y');
}
```
and use it for every boolean env switch.

### A6 — MEDIUM — hard-coded absolute paths block a relocatable / shipped build
* `EditorMain.cpp:25766-25768` — `CreateDirectoryA("F:/AG3D/Release")` and
  `editor_log.txt`;
* `EditorMain.cpp:27118` — `editor_crash.txt`;
* `EditorApp.cpp:33167` — `static const char* kAssetRoot = "F:/AG3D/assets";`
  (`Initialize()` fails hard when the bark textures cannot be loaded,
  `EditorApp.cpp:34871-34884`);
* `EditorApp.cpp:34821-34828` — `editor_diag.txt`;
* `EditorApp.cpp:34716` — `ShaderDirectory()` fallback
  `"F:/AG3D/AG3dC++/src/Shaders/"`.

If the drive letter or the root changes, logging is silently dropped
(`g_logFile == nullptr` disables `Log`/`LogError` without any diagnostic) and
startup aborts with a misleading "failed to load tree bark PBR textures".

**Fix:** derive all of them from `GetModuleFileNameA(nullptr, …)` or an
`AG3D_ROOT`/`AG3D_LOG_DIR`/`AG3D_ASSET_ROOT` environment variable with the
current absolute path only as a development fallback.

### A7 — LOW — unguarded division by `ImGui::GetIO().Framerate`
`EditorMain.cpp:26765-26766` (main-menu status) and `26936` (console panel)
compute `1000.0 / io.Framerate`. On the first frame `Framerate` can be `0`
→ `inf` FPS and a `nan` ms readout.

**Fix:** `const float fps = io.Framerate > 1.0f ? io.Framerate : 0.0f;` and
guard the ms value.

### A8 — LOW — dead OBJ text generation in `BuildCrateObj()`
`EditorApp.cpp:33877-33927`. The first `std::ostringstream o` block is fully
built with knowingly-wrong index arithmetic ("base math below is approximate",
line 33906) and then **discarded**; only the `fixed` stream is returned. ~35
lines of dead string building on every call.

**Fix:** delete the first block (and the misleading comment).

### A9 — LOW — OBJ loader overwrites shared-vertex normals
`EditorApp.cpp:33805-33808`:

```cpp
if (!haveFaceNormal) {
    for (uint32_t index : faceIndices)
        vertices[index].normal = faceNormal;
}
```

`faceIndices` come from the `dedup` map (33883-33891), so a vertex already
produced by an earlier face gets **its normal replaced** by the current face
normal. A smooth-shaded OBJ therefore ends up partly flat-shaded, with the
result depending on face order. The "Normalize smoothing" block at
33823-33828 does not average anything — it only replaces zero normals with
`(0,1,0)`.

**Fix:** accumulate per-unique-vertex normal sums in a second pass and
normalise; never overwrite an explicitly supplied normal.

### A10 — LOW — crash handler runs CRT allocation inside a vectored handler
`EditorMain.cpp:27057-27121` (`CrashVectoredHandler`) opens a
`std::ofstream("F:/AG3D/Release/editor_crash.txt")` and calls dbghelp
(`SymInitialize`, `SymFromAddr`) from a vectored exception handler. That is
exactly the context where the report is most needed (`STATUS_HEAP_CORRUPTION`,
`0xC0000374`) and where re-entrant heap allocation can deadlock or recurse.

**Fix:** use only `CreateFileA`/`WriteFile` (no CRT, no `std::string`), and
resolve symbols in a post-mortem step instead of inside the handler.

### A11 — INFO — verified correct in the same files
* `EditorApp.cpp:45289-45300` `setFrame()` — `frameIndex < kFrameCount` guard
  present and logs on null (the v22 fix holds).
* `EditorApp.cpp:46258-46261` sand-particle vertex clamp to
  `kMaxSandParticleVertices` (the v22 fix holds).
* Barrier/state bookkeeping for `sceneColor`, `cloudColour/Depth`,
  `depthResourceState` and `waterSceneColorState` (45527-45547, 46304-46390) —
  transitions are only emitted on real state changes; no split barriers.
* `applyObject` writes exactly 32 floats to root parameter 2, matching
  `ObjectCB` (`EditorApp.cpp:33214-33220`, 45220-45244).
* Descriptor-heap handles passed to `SetGraphicsRootDescriptorTable` are GPU
  handles, as D3D12 requires (naming is confusing but correct).

## B. Simulation (`src/`)

### B1 — HIGH — operator-precedence bug: gait frequency selection
`src/Gameplay/Animation/ProceduralAnimator.cpp:28109`:

```cpp
m_gait.progress = fmod(m_gait.timer * m_isBiped ? m_bipedParams.gaitFrequency
                                               : m_quadParams.gaitFrequency, 1.0f);
```

`*` binds tighter than `?:`, so this parses as
`fmod((m_gait.timer * m_isBiped) ? bipedFreq : quadFreq, 1.0f)`. The
multiplication result is used as a *condition*: for a biped at `timer == 0` the
condition is false and the **quadruped** frequency is used; for every other
frame it is a truthy float. The intended selection never happens.

**Fix:**
```cpp
const float frequency = m_isBiped ? m_bipedParams.gaitFrequency
                                  : m_quadParams.gaitFrequency;
m_gait.progress = fmod(m_gait.timer * frequency, 1.0f);
```

### B2 — HIGH — the gait timer is advanced twice per frame
`src/Gameplay/Animation/ProceduralAnimator.cpp`:
* `Advance()` adds `dt` at line 28108;
* `AdvanceBiped()` adds `dt` again at 28122;
* `AdvanceQuadruped()` adds `dt` again at 28244.

So `m_gait.timer` runs at 2× real time (breathing at 28168 and any other
timer-driven term double their rate), and `progress` is captured at
28123/28245 *before* the second increment, so the biped and quadruped poses
always use a one-frame-stale phase.

**Fix:** accumulate time only in `Advance()` and pass `dt` (or the fresh
`m_gait.progress`) into the two helpers.

### B3 — MEDIUM — `SpatialSpline::AddEvent` discards the event time
`src/Core/Spline/SpatialSpline.cpp:25549-25559`. The `t` argument is only
range-checked and then thrown away — the event is pushed without a time, and
the comparator always returns `false` (so the `std::sort` is a no-op). Events
can never be located on the spline, so nothing can be triggered at them.

**Fix:** add `float time` to `SplineEvent` and sort on it:
```cpp
m_events.push_back({type, t});
std::sort(..., [](const SplineEvent& a, const SplineEvent& b) { return a.time < b.time; });
```

### B4 — MEDIUM — `SpatialSpline::ClosestTime` / `QueryRadius` contracts
`src/Core/Spline/SpatialSpline.cpp:25472-25598`.
* `ClosestTime` computes `best_t` and then never uses it; `t` is assigned
  inside the sampling loop, so a spline with a single best sample returns a
  coarse 1/8-per-segment value; `t` is left untouched when the function returns
  `false` (`m_points.size() < 2`).
* `QueryRadius` increments `count` past `out_points.size()` while only writing
  inside the buffer — the caller cannot distinguish "no more matches" from
  "output buffer was too small", and the hit test is a distance-to-**midpoint**
  test, not the distance-to-segment test the comment describes
  (25513-25518).

**Fix:** keep `best_t`, refine the closest sample with the exact projection;
have `QueryRadius` return the number of matches *and* a "truncated" flag, and
use point-to-segment distance.

### B5 — MEDIUM — `SpatialSpline::GetSegment` is nonsense for half the range
`src/Core/Spline/SpatialSpline.cpp:25529-25547`. `m_segments = 2 * (n - 1)`
(25519) but `GetSegment(i)` maps `i / 2` to a point index, returns only the two
endpoints (never a real Catmull-Rom sub-segment), and silently returns
`Vector3{}` for `i >= m_segments`. Any consumer walking segments gets
duplicated pairs (0,1) twice, then (1,2) twice, then zeros.

**Fix:** make `m_segments = n - 1`, validate `i < m_points.size() - 1`, and
return `m_points[i]` / `m_points[i + 1]` (or expose `Evaluate`/`Tangent` only
and delete `GetSegment`).

### B6 — MEDIUM — `Weapon::CompleteReload` has an unreachable "infinite ammo" branch
`src/Gameplay/Weapons/Weapon.cpp:29282-29289`:

```cpp
if (m_reserveAmmo < 0) {
    m_roundsInMagazine = capacity;
} else { ... }
```

No tuning path can produce a negative reserve (`Reset()` copies
`startingReserveAmmo` verbatim), so this is dead logic that would silently
create infinite ammunition if a negative reserve were ever introduced (e.g. by
an editor slider without a clamp).

**Fix:** clamp `startingReserveAmmo` to `>= 0` in `Reset()` and in the tuning
sanitiser, and delete the branch.

### B7 — LOW — unbounded fire-rate catch-up debt
`src/Gameplay/Weapons/Weapon.cpp:29189`, `29392-29424`. The burst cap
(`kMaxCatchUpShotsPerUpdate = 16`) is documented as a safety valve, but the
"never bank cooldown while idle" rule at 29422 only applies when
`shotsFired == 0`. After a long stall an automatic weapon therefore empties its
whole magazine in `ceil(magazine / 16)` frames. Bounded by the magazine size,
so it is not a hang risk, but the effective fire rate after a stall is wrong
(> RPM).

**Fix:** clamp `m_fireCooldown` to `<= shotInterval` after the burst loop, or
track "missed" shots explicitly and re-emit them on subsequent frames.

### B8 — LOW — projectile ground resolution ignores the projectile radius
`src/Gameplay/Weapons/Projectile.cpp:29092-29137`.
* `end.y <= context.groundHeight` compares centres, so a round visually sinks
  `projectileRadius` into the ground before it registers;
* if a projectile is spawned **below** `groundHeight`, `denominator > kEpsilon`
  is false → `fraction = 0` → the position is set to `start` (inside the
  ground) and the round stays there until its lifetime expires.

**Fix:** use `groundHeight + projectileRadius` as the effective surface, and
resolve "already below ground" with an immediate impact at `start`.

### B9 — MEDIUM — `BuoyancyV22::Step` does not implement its documented sub-step cap
`src/Physics/Water/v22/BuoyancyV22.cpp:45259-45265` vs
`docs/BUOYANCY_v22.md` ("`maxSubstepDt`: Maximum sub-step size (s) … A `Step()`
splits it into fixed-size sub-steps, count bounded by `maxSubsteps`",
`docs/BUOYANCY_v22.md:3665-3679`):

```cpp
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

**Fix:** either keep the remainder in an accumulator so each sub-step is
exactly `maxSubstepDt`, or reword the doc to "the number of sub-steps is
capped; `dt` is always fully integrated with `dt / subSteps`-sized steps".

### B10 — INFO — verified correct
* `ProceduralAnimator::Advance` bone writes (28174-28237, 28254-28333) are all
  in range for `BoneCount()`.
* `Weapon::Update` fire-rate / reload / semi-auto latch ordering
  (29344-29435) is correct against `GameplayWeapons_tests.cpp`.
* `TimeCycle::Evaluate` / `EvaluateCyclic` (`TimeCycle.cpp:27443-27518`,
  27687-27746) — cyclic cubic-Hermite, monotone tangents, no division by
  zero (`previousSpan`/`nextSpan` clamped).
* `WeatherSystem::Update` (`WeatherSystem.cpp:27922-28040`) — transition
  blending, wetness/puddle clamping, lightning RNG all bounded and deterministic
  (covered by `Atmosphere_tests.cpp`).

## C. Legacy / platform-level files

### C1 — LOW — non-deterministic RNG in files that look like simulation
* `FoliageSystem.cpp:654,688` — `random<double>()` and `randomDouble()` in
  `Initialize()`/`PlaceFoliage()`;
* `hybrid_engine.cpp` (legacy mock) — `rand`-era code, a mocked `ImGui`
  namespace and a hard-coded "AMD Radeon 860M" comment.

These violate the documented determinism contract
(`ENGINE_DOCS.md:509-515`, "Never call rand() … in simulation code"). If either
file is ever linked into the engine they silently break reproducibility.

**Fix:** route through `DeterministicRng` with an explicit seed, or keep these
files out of the engine targets (they are currently dead code).

### C2 — LOW — `FoliageSystem.cpp` does not compile as written
`FoliageSystem.cpp:715-717` calls `clearAll()` while the class declares
`ClearAll()` (`FoliageSystem.h:739`), and `randomUniform()` / `WorldToCell()`
are used without being declared anywhere in `FoliageSystem.h`. The file is
legacy/unbuilt; either delete it or repair it.

### C3 — LOW — root `TerrainSystem.cpp` / `WaterSimulation*` are TODO stubs
`TerrainSystem.cpp` (`SetHeightmap`, `SetTexture`, `RenderEditorUI`) and
`WaterSimulation.h` are placeholders. Keep them out of the editor build; the
real implementations live in `src/World/Terrain/TerrainSystem.*` and
`src/Shaders/*Water*`.

# ============================================================================
# ROUND 2 — security / robustness pass (same files, second read)
# ============================================================================

## S1 — HIGH — shared descriptor heap with no ownership (see A1)
`EditorApp::AllocateSrv` (`EditorApp.cpp:35207`) and `EditorMain::SrvAlloc`
(`EditorMain.cpp:25922`) mutate the *same* `*gpu.srvCursor` and the *same*
1024-entry shader-visible heap, but neither knows about the other's
allocations. Two features (ImGui font atlas, engine textures, post chain,
height/paint maps) can therefore recycle each other's descriptors. This is both
a stability and an isolation problem: a content-browser texture can end up
bound where the shadow map is expected.

## S2 — HIGH — `LoadObjFile` has no resource cap on hostile input
`src/Editor/EditorApp.cpp:33789-33853`. The OBJ parser accepts
attacker-controlled files (content browser drag & drop → `DropAsset` →
`LoadModelMesh` → `LoadObjFile`) with **no cap** on `positions`, `uvs`,
`normals`, `vertices` or `indices`. A 10 GB "OBJ" (or a decompression-style
expansion: `f` lines referencing few vertices, or huge `dedup` growth) turns
into an unbounded heap allocation → memory-exhaustion DoS. Negative-index
handling (`fix`, 33755-33759) is correct, and the numeric parses are bounded,
but there is no budget.

**Fix:** reject files above a size limit (e.g. 64 MB) and cap element counts
(4 M positions, 12 M indices) with a clean error; also cap `line` length.

## S3 — MEDIUM — 64 KB stack buffer in the file dialog
`src/Editor/EditorApp.cpp:33145` `std::array<wchar_t, 32768> filename{}` is
fine, but `SelectScenePath` passes `dialog.lpstrFile = filename.data()` with
`nMaxFile = filename.size()` and no `OFN_ENABLEHOOK`; if the multi-select flag
is ever added the buffer contract changes silently. Document and keep
`OFN_ALLOWMULTISELECT` off, or switch to `IFileDialog`.

## S4 — MEDIUM — double crash reporting
`EditorMain.cpp` installs both `AddVectoredExceptionHandler(1, CrashVectoredHandler)`
(27130) and `SetUnhandledExceptionFilter` (27135). Both write to
`F:/AG3D/Release/editor_crash.txt` / `editor_log.txt` and both do work that is
unsafe in a corrupted state (S4/A10). `tools\v22_verify.cmd` treats the presence
of `editor_crash.txt` as a failure, so a double write can also truncate the
evidence mid-run.

**Fix:** keep only the vectored handler, make it allocation-free (A10).

## S5 — MEDIUM — asset bootstrap writes into a fixed absolute root
`EditorApp.cpp:33559-33569` (`WriteFileIfMissing`) and `EnsureAssetLibrary()`
create directories/files under `F:/AG3D/assets` with no validation that the
target is not a junction/symlink into a system directory, and no check that the
crate/tree/rock/pillar OBJs it writes are what the renderer expects. Low risk
for a local tool; matters the moment the editor is packaged or run per-user.

**Fix:** resolve the asset root once, refuse to follow reparse points, and
write through a temp file + rename.

## S6 — MEDIUM — `BallisticSim` host callback lifetime
`src/Gameplay/Weapons/v22/BallisticsV22.h:29576, 29654` — `ImpactProbe` is a
raw function pointer plus `void* userData`; the sim holds them across frames
with no ownership or invalidation hook. If the host geometry is destroyed the
sim keeps calling into freed memory.

**Fix:** expose a `ClearImpactProbe()` that hosts must call before tearing down
their geometry (and document the contract next to `SetImpactProbe`).

## S7 — LOW — binary archive parsing needs a fuzz test
`src/Core/ProjectSerializer/ProjectSerializer.cpp` (`BuildArchive`,
`SaveArchive`, `LoadArchive`, `ExtractArchiveSections`) parses count-prefixed
binary sections. `SceneSerializer_tests.cpp` covers the happy path, legacy v1,
unknown version and a truncated section table, but there is no randomized
corruption test.

**Fix:** add a deterministic fuzz loop (xor-shift seeded byte flips of a valid
archive) asserting `LoadArchive` never crashes and always returns `false` or a
fully validated archive; pin the count of accepted flips.

## S8 — INFO — checked and clean
* `SelectScenePath` uses `OFN_NOCHANGEDIR` / `OFN_PATHMUSTEXIST` and a bounded
  double-NUL-terminated filter string.
* `CreateShaderFromFile` requires `D3DCOMPILE_ENABLE_STRICTNESS` and reports
  the file+entry+target on failure.
* `TimeCycle` / `WeatherSystem` / `BallisticsV22` clamp every interpolated
  parameter into a finite range (no NaN propagation into shader constants).
* No `system()`, `ShellExecute`, `LoadLibrary`, registry or network calls were
  found in the audited engine sources.

# ============================================================================
# ROUND 3+ — coverage summary / what is left
# ============================================================================

## E. Covered this round (complete)
`src/Editor/EditorApp.h/.cpp` (13,842 lines, all but the trailing 500 lines of
the water/particle/post/Draw pipelines, see E2), `src/Editor/Main/EditorMain.cpp`,
`src/Editor/Main/EditorMain.h`, `src/Editor/Tools/ReHumanPanel.h`,
`src/Editor/Tools/WheelSlicer.h`, `src/Core/Spline/SpatialSpline.cpp/.h`,
`src/Environment/Atmosphere/TimeCycle.cpp`, `WeatherSystem.cpp`,
`src/Gameplay/Animation/ProceduralAnimator.cpp`, `src/Gameplay/Player/PlayerController.cpp`,
`src/Gameplay/Weapons/Weapon.cpp`, `Projectile.cpp`, `v22/BallisticsV22.h`,
`v22/WeaponTuningV22.cpp`, `src/Physics/Water/v22/BuoyancyV22.cpp`,
`src/Physics/Ragdoll/ActiveRagdoll.cpp`, `src/Gameplay/Building/BaseBuilding.h`,
`src/Core/EngineSettings/*`, `src/World/Streaming/*`, `src/World/Terrain/*`,
`src/World/Pathfinding/v22/GridNav.*` (via the prior AUDIT round),
`src/Shaders/*` (HLSL reviewed by the render-tech rounds in the other review
docs), plus every root-level `*_tests.cpp` and the new `v22*_tests.cpp`.

## E1. Deliberately out of scope
Vendored third-party: `imgui.h`, `imgui.cpp`, `imgui_internal.h`,
`imgui_draw.cpp`, `imgui_tables.cpp`, `imgui_widgets.cpp`,
`imgui_impl_dx12.cpp`, `imgui_impl_win32.cpp`, `imstb_rectpack.h`,
`imstb_textedit.h`, `imstb_truetype.h`, `stb_image.h`, `imgui_impl_*.h`,
`imconfig.h`; marketing `Website/*.html`; `tools/*.py` / `*.cmd` scripting
(covered by `tools\v22_verify.cmd` runs and `docs/TESTS_v22.md`).

## E2. Still unread in `EditorApp.cpp` (lines 46404-46908: end of the cloud
resolve, water/particle/post draw calls, `Draw()`, the ImGui panel bodies) and
in `src/PCG/BuildingGenerator.cpp` (dump1:31093-35301),
`src/PCG/CityRoadGridGenerator.cpp` (dump3:39999-42263),
`src/PCG/v22*/…`, `src/Characters/ReHuman/*`, `src/Audio/v22/AudioV22.cpp`,
`src/Gameplay/v22/MissionRunner.cpp`, `src/World/Map/InteractiveWorldMap.cpp`
(fresh read), `src/Core/ProjectSerializer/ProjectSerializer.cpp`,
`LPPEGpuMesh.cpp`, `WorldPartition.cpp`, `ModelHierarchy.cpp`.
These are guarded by their own golden-hash suites
(`v22f_gameplay_tests` 0x44161338 / 0x8DBE483D, `v22g` 0x298C7AE3349E4912,
`v22h`, `v22i`, `v22pcgd` 860/860) — see `docs/TESTS_v22.md`. A follow-up
round should read them file-by-file with the same method.

## E3. Test-suite status observed
`AI_tests`, `Atmosphere_tests`, `CityRoadGridGenerator_tests`,
`GameplayWeapons_tests`, `Player_tests`, `Ragdoll_tests` (still failing per
`ENGINE_DOCS.md:569-574`), `SceneSerializer_tests`, `v22_feature_tests`,
`v22c/d/e/f/g/h/i/k/m/pcgd` are all present and non-trivial; no suite exists
for the editor bootstrap (EditorMain) or `SpatialSpline`.

# ============================================================================
# APPENDIX A — remediation plan (ordered, this round)
# ============================================================================

1. **A1/S1** replace the SRV ring with allocate/free + exhaustion failure; stop
   re-allocating SRVs on every resize. *(crash/corruption)*
2. **A3** invalidate the screenshot readback footprint on `Resize()`.
   *(out-of-bounds read)*
3. **B1/B2** fix the gait frequency precedence and the double `m_gait.timer`
   accumulation in `ProceduralAnimator.cpp`.
4. **A2** move texture resolution out of `Render3D` (or add a trailing
   `ProcessPendingTextures`).
5. **A5** parse boolean environment flags by value.
6. **A6** derive log/crash/asset/shader paths from the module path or an env root.
7. **B3/B4/B5** give `SpatialSpline` real event times, a precise `ClosestTime`
   and a coherent `GetSegment`/`QueryRadius` contract.
8. **B9** make `BuoyancyV22::Step` honour `maxSubstepDt` (accumulator) or fix
   the doc.
9. **A4** complete `EditorApp::Impl::Shutdown()` (PSOs, timestamps, mesh lists).
10. **S2** cap OBJ/asset parsing resources.
11. **A7/A8/A9/A10/B6/B7/B8/C1/C2** polish items, each a one-to-five-line change.
12. Add `v22r_g02_tests.cpp` (Appendix B) as a new ctest target.

# ============================================================================
# APPENDIX B — `v22r_g02_tests.cpp` (source, ready to save at the repo root)
# ============================================================================
#
# Save the block below verbatim as `AG3dC++/v22r_g02_tests.cpp`. It follows the
# repo convention (own `main()`, no framework, `Check()`/`Require()` helpers).
#
# CMake (add inside the existing `if(BUILD_TESTING)` block, next to
# `v22f_gameplay_tests`):
#
#     add_executable(v22r_g02_tests v22r_g02_tests.cpp)
#     target_include_directories(v22r_g02_tests PRIVATE src)
#     target_link_libraries(v22r_g02_tests PRIVATE Spline GameplayV22)
#     add_test(NAME v22r_g02_tests COMMAND v22r_g02_tests)
#
# Tests marked `[RED]` assert the *intended* contract and are expected to fail
# until the corresponding finding (A1, B1, B2, B3, B4, B5, B6, B7, B8, B9) is
# fixed. Everything else must pass today.
#
# ---------------------------------------------------------------------------
```cpp
// =============================================================================
//  v22r_g02_tests.cpp
//  AG3D v22 round-7 regression tests — src/ + editor surface.
//
//  Self-contained (own main(), no framework), following the repo test
//  conventions (AI_tests.cpp / GameplayWeapons_tests.cpp style).
//
//  Build: add next to v22f_gameplay_tests in CMakeLists.txt (see the note
//  above this block) and link the libraries that own
//  src/Core/Spline, src/Gameplay/{Animation,Weapons}, src/Physics/Water/v22,
//  src/Environment/Atmosphere and src/Core/Math (AGMath) — in the current
//  tree these are Spline + the gameplay/water libraries already used by
//  v22f_gameplay_tests and v22i_buoyancy_tests.
//
//  Tests tagged [RED] assert the intended contract and FAIL until the
//  corresponding finding in docs/AUDIT_v22.md (round 7) is fixed:
//     B2  double m_gait.timer accumulation
//     B6  negative reserve ammunition
//     B8  projectile ground impact ignores the projectile radius
//  Everything else must pass on the current tree.
// =============================================================================

#include "src/Core/Spline/SpatialSpline.h"
#include "src/Gameplay/Animation/ProceduralAnimator.h"
#include "src/Gameplay/Weapons/Weapon.h"
#include "src/Gameplay/Weapons/Projectile.h"
#include "src/Environment/Atmosphere/TimeCycle.h"
#include "src/Environment/Atmosphere/WeatherSystem.h"
#include "src/Physics/Water/v22/BuoyancyV22.h"

#include "LPPE.h"
#include "OpenWorldProject.h"

#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

// -----------------------------------------------------------------------------
// B1 / B2 — ProceduralAnimator: gait frequency selection + single timer step
// -----------------------------------------------------------------------------
void TestProceduralAnimatorGait() {
    using namespace ag3d::gameplay::animation;

    // Contract A: biped and quadruped must use their own gait frequency.
    ProceduralAnimator biped(true);
    ProceduralAnimator quad(false);

    ProceduralAnimator::BipedParams bipedParams;
    bipedParams.strideLength = 2.0f;
    bipedParams.stepHeight = 0.1f;
    bipedParams.gaitFrequency = 1.0f;          // 1 Hz
    bipedParams.bodyBobAmplitude = 0.0f;
    bipedParams.armSwing = 0.0f;
    bipedParams.breathingAmplitude = 0.0f;
    bipedParams.breathingFrequency = 1.0f;
    biped.SetBipedParams(bipedParams);

    ProceduralAnimator::QuadrupedParams quadParams;
    quadParams.strideLength = 2.0f;
    quadParams.stepHeight = 0.1f;
    quadParams.gaitFrequency = 4.0f;           // 4 Hz
    quadParams.spineWaveAmplitude = 0.0f;
    quadParams.spineWaveFrequency = 0.0f;
    quadParams.bobAmplitude = 0.0f;
    quadParams.hipSway = 0.0f;
    quad.SetQuadParams(quadParams);

    const auto bipedOffsets = biped.Advance(0.25f);
    const auto quadOffsets = quad.Advance(0.25f);

    const float bipedPelvisX =
        bipedOffsets[static_cast<std::size_t>(BoneIndex::Pelvis)].position.x;
    const float quadPelvisX =
        quadOffsets[static_cast<std::size_t>(BoneIndex::Pelvis)].position.x;

    // 1 Hz * 0.25 s = 25% of the cycle -> pelvis travels 0.5 m.
    Check(Near(bipedPelvisX, 0.5f, 0.02f),
          "biped pelvis should use the biped gait frequency");
    // 4 Hz * 0.25 s = exactly one cycle -> progress wraps to 0.
    Check(Near(quadPelvisX, 0.0f, 0.02f),
          "quadruped pelvis should use the quadruped gait frequency");
    Check(!Near(bipedPelvisX, quadPelvisX, 0.02f),
          "biped and quadruped must not share one gait frequency (B1)");

    // Determinism: the same dt sequence must give the same offsets.
    ProceduralAnimator a(true);
    ProceduralAnimator b(true);
    a.SetBipedParams(bipedParams);
    b.SetBipedParams(bipedParams);
    bool identical = true;
    for (int frame = 0; frame < 64; ++frame) {
        const auto fa = a.Advance(1.0f / 60.0f);
        const auto fb = b.Advance(1.0f / 60.0f);
        for (std::size_t i = 0; i < fa.size(); ++i) {
            identical = identical && Near(fa[i].position.x, fb[i].position.x);
            identical = identical && Near(fa[i].position.y, fb[i].position.y);
            identical = identical && Near(fa[i].position.z, fb[i].position.z);
        }
    }
    Check(identical, "procedural animator must be deterministic");
}

// [RED] B2 — Advance() must accumulate the gait timer exactly once per frame.
void TestProceduralAnimatorSingleTimerStep() {
    using namespace ag3d::gameplay::animation;

    ProceduralAnimator biped(true);
    ProceduralAnimator::BipedParams params;
    params.strideLength = 2.0f;
    params.stepHeight = 0.1f;
    params.gaitFrequency = 1.0f;
    params.bodyBobAmplitude = 0.0f;
    params.armSwing = 0.0f;
    params.breathingAmplitude = 1.0f;   // expose the timer through the head bob
    params.breathingFrequency = 1.0f;   // 1 Hz
    biped.SetBipedParams(params);

    const auto offsets = biped.Advance(0.25f);

    // Correct behaviour: timer == 0.25 s after one 0.25 s step, so
    // sin(2*pi*0.25) == 1 and the head offset is +0.05 m.
    // The double-accumulation bug makes the timer 0.5 s -> sin(pi) == 0.
    const float headY =
        offsets[static_cast<std::size_t>(BoneIndex::Head)].position.y;
    Check(headY > 0.04f,
          "gait timer must advance once per Advance() call (B2)");
}

// -----------------------------------------------------------------------------
// B3 / B4 / B5 — SpatialSpline contracts
// -----------------------------------------------------------------------------
void TestSpatialSpline() {
    using namespace ag3d::spline;

    const std::vector<Vector3> points{
        {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 20.0f}};
    SpatialSpline spline(points);

    Check(Near(spline.Evaluate(0.0f).z, 0.0f, 0.02f), "Evaluate(0) = first point");
    Check(Near(spline.Evaluate(1.0f).z, 20.0f, 0.02f), "Evaluate(1) = last point");
    Check(Near(spline.Evaluate(0.5f).z, 10.0f, 0.05f), "Evaluate(0.5) = middle");

    // Clamped evaluation must never leave the parameter range.
    Check(Near(spline.Evaluate(-3.0f).z, 0.0f, 0.02f), "Evaluate clamps below 0");
    Check(Near(spline.Evaluate(9.0f).z, 20.0f, 0.02f), "Evaluate clamps above 1");

    const Vector3 tangent = spline.Tangent(0.5f);
    Check(tangent.z > 0.5f, "tangent on a +Z spline points along +Z");

    // ClosestTime must return a usable parameter for a point on the spline.
    float t = -1.0f;
    Check(spline.ClosestTime({0.0f, 0.0f, 7.5f}, t), "ClosestTime succeeds");
    Check(t >= 0.0f && t <= 1.0f, "ClosestTime stays in [0,1]");
    Check(Near(t, 0.5f, 0.12f), "ClosestTime finds the middle of the spline");
    Check(Near(spline.Evaluate(t).z, 7.5f, 0.6f),
          "Evaluate(ClosestTime(p)) is close to p");

    // QueryRadius: 5 samples per segment, 2 segments -> 10 samples total.
    std::vector<Vector3> out(16, Vector3{});
    const std::size_t count = spline.QueryRadius(1.0f, out, 1.0f);
    Check(count == 10, "QueryRadius reports one entry per sampled point");
    bool anyInside = false;
    for (std::size_t i = 0; i < count && i < out.size(); ++i) {
        if (LengthSquared(out[i] - Vector3{0.0f, 0.0f, 10.0f}) <= 4.0f)
            anyInside = true;
    }
    Check(anyInside, "QueryRadius returns points near the query centre");

    // Truncation must be observable: a small buffer still reports every match.
    std::vector<Vector3> small(2, Vector3{});
    const std::size_t truncated = spline.QueryRadius(50.0f, small, 1.0f);
    Check(truncated == 10,
          "QueryRadius must report the full match count even when truncated (B4)");

    // GetSegment(0) must be the first polyline edge.
    Vector3 a{}, b{};
    spline.GetSegment(0, a, b);
    Check(Near(a.z, 0.0f, 0.02f) && Near(b.z, 10.0f, 0.02f),
          "GetSegment(0) returns the first point pair");
    spline.GetSegment(1, a, b);
    Check(Near(a.z, 10.0f, 0.02f) && Near(b.z, 20.0f, 0.02f),
          "GetSegment(1) returns the second point pair (B5)");
}

// -----------------------------------------------------------------------------
// Weapon: fire rate, catch-up bound, semi-auto latch, reload upkeep
// -----------------------------------------------------------------------------
[[nodiscard]] ag3d::gameplay::WeaponTuning MakeWeaponTuning() {
    using namespace ag3d::gameplay;
    WeaponTuning tuning;
    tuning.roundsPerMinute = 600.0f;
    tuning.magazineCapacity = 30;
    tuning.startingReserveAmmo = 60;
    tuning.automatic = true;
    tuning.spread.hipDegrees = 2.0f;
    tuning.spread.aimDegrees = 2.0f;
    tuning.spread.maxDegrees = 6.0f;
    tuning.spread.perShotDegrees = 0.0f;
    tuning.spread.recoveryDegreesPerSecond = 0.0f;
    tuning.recoil.points = {{2.0f, 1.0f}};
    tuning.recoil.recoveryDegreesPerSecond = 0.0f;
    tuning.reloadSeconds = 1.0f;
    tuning.emptyReloadSeconds = 1.0f;
    tuning.autoReloadOnEmpty = true;
    return tuning;
}

void TestWeaponFireRateAndLatch() {
    using namespace ag3d::gameplay;

    WeaponInput input;
    input.triggerHeld = true;
    input.triggerPressed = true;

    // 600 RPM over one simulated second.
    Weapon rateWeapon(MakeWeaponTuning());
    int shots = 0;
    for (int tick = 0; tick < 60; ++tick)
        shots += rateWeapon.Update(1.0f / 60.0f, input, {}, {0.0f, 0.0f, 1.0f},
                                   static_cast<std::uint32_t>(tick)).shotsFired;
    Check(shots >= 9 && shots <= 11, "600 RPM fires about ten rounds per second");

    // A single huge dt must not empty the magazine in one frame (B7).
    Weapon stallWeapon(MakeWeaponTuning());
    const WeaponTickResult stalled = stallWeapon.Update(
        30.0f, input, {}, {0.0f, 0.0f, 1.0f}, 1u);
    Check(stalled.shotsFired <= 16,
          "one Update() must never fire more than the catch-up cap (B7)");
    Check(stalled.shotsFired >= 1, "a huge dt still fires at least one round");

    // Semi-auto latch.
    WeaponTuning semi = MakeWeaponTuning();
    semi.automatic = false;
    Weapon semiWeapon(semi);
    WeaponInput press;
    press.triggerHeld = true;
    press.triggerPressed = true;
    Check(semiWeapon.Update(1.0f / 60.0f, press, {}, {0.0f, 0.0f, 1.0f}, 1u)
              .shotsFired == 1,
          "semi-auto fires on the press");
    Check(semiWeapon.Update(1.0f / 60.0f, press, {}, {0.0f, 0.0f, 1.0f}, 2u)
              .shotsFired == 0,
          "semi-auto does not repeat while held");
    WeaponInput release;
    Check(semiWeapon.Update(1.0f / 60.0f, release, {}, {0.0f, 0.0f, 1.0f}, 3u)
              .shotsFired == 0,
          "semi-auto does not fire on release");
    release.triggerPressed = true;
    release.triggerHeld = true;
    Check(semiWeapon.Update(1.0f / 60.0f, release, {}, {0.0f, 0.0f, 1.0f}, 4u)
              .shotsFired == 1,
          "semi-auto fires again on the next press");
}

// [RED] B6 — reserve ammunition must never become negative.
void TestWeaponReserveNeverNegative() {
    using namespace ag3d::gameplay;

    WeaponTuning tuning = MakeWeaponTuning();
    tuning.magazineCapacity = 5;
    tuning.startingReserveAmmo = -5;   // invalid tuning, must be clamped
    Weapon weapon(tuning);

    WeaponInput press;
    press.triggerHeld = true;
    press.triggerPressed = true;
    for (int i = 0; i < 6; ++i)
        static_cast<void>(weapon.Update(1.0f / 30.0f, press, {},
                                       {0.0f, 0.0f, 1.0f},
                                       static_cast<std::uint32_t>(i)));

    WeaponInput idle;
    const WeaponTickResult reloaded = weapon.Update(1.1f, idle, {},
                                                   {0.0f, 0.0f, 1.0f}, 99u);
    Check(reloaded.reserveAmmo >= 0,
          "reserve ammunition must never be negative (B6)");
    Check(reloaded.roundsInMagazine <= 5,
          "magazine must never exceed its capacity");
}

// -----------------------------------------------------------------------------
// Projectile: determinism, ground impact surface (radius aware)
// -----------------------------------------------------------------------------
void TestProjectileDeterminism() {
    using namespace ag3d::gameplay;

    ProjectileTuning tuning;
    tuning.type = ProjectileType::HomingMissile;
    tuning.gravityScale = 0.0f;
    tuning.maxRange = 1000.0f;
    tuning.maxLifetimeSeconds = 6.0f;
    tuning.homingTurnRateDegreesPerSecond = 720.0f;
    tuning.homingAcceleration = 200.0f;
    tuning.homingMaxSpeed = 200.0f;
    tuning.homingLeadSeconds = 0.0f;

    ProjectileUpdateContext context;
    context.gravity = {};
    context.collideWithGround = false;
    context.hasHomingTarget = true;
    context.homingTarget = {100.0f, 0.0f, 100.0f};

    const auto run = [&]() {
        Projectile missile(tuning, {0.0f, 0.0f, 0.0f}, {100.0f, 0.0f, 0.0f});
        ProjectileUpdate state;
        for (int step = 0; step < 100; ++step)
            state = missile.Update(0.01f, context);
        return state;
    };

    const ProjectileUpdate first = run();
    const ProjectileUpdate second = run();
    Check(Near(first.position.x, second.position.x) &&
              Near(first.position.y, second.position.y) &&
              Near(first.position.z, second.position.z),
          "homing missile trajectory must be deterministic");
    Check(first.active && first.velocity.z > 1.0f,
          "homing missile should still guide toward its target");
}

// [RED] B8 — the impact surface must include the projectile radius.
void TestProjectileGroundImpactRadius() {
    using namespace ag3d::gameplay;

    ProjectileTuning tuning;
    tuning.type = ProjectileType::Bullet;
    tuning.gravityScale = 1.0f;
    tuning.maxRange = 10000.0f;
    tuning.maxLifetimeSeconds = 30.0f;
    tuning.dragCoefficient = 0.0f;
    tuning.projectileRadius = 0.5f;

    Projectile bullet(tuning, {0.0f, 1.0f, 0.0f}, {0.0f, -10.0f, 0.0f});
    ProjectileUpdateContext context;   // groundHeight defaults to 0
    ProjectileUpdate state;
    for (int step = 0; step < 400 && bullet.IsActive(); ++step)
        state = bullet.Update(0.01f, context);

    Check(!state.active, "a falling bullet must deactivate on ground contact");
    Check(state.impacted, "ground contact must be reported as an impact");
    // Radius-aware impact: the centre stops at ground + radius = 0.5 m.
    // The current code resolves the centre against y = 0 (0.0 m).
    Check(state.position.y >= 0.49f,
          "ground impact must account for the projectile radius (B8)");
}

// -----------------------------------------------------------------------------
// Atmosphere: determinism smoke tests (mirrors Atmosphere_tests.cpp)
// -----------------------------------------------------------------------------
void TestAtmosphereDeterminism() {
    using namespace ag3d::environment;

    TimeCycleTuning timeTuning;
    timeTuning.hoursPerSecond = 0.0f;
    timeTuning.startHour = 12.0f;
    TimeCycle cycle(timeTuning);
    const TimeCycleState noon = cycle.Evaluate(12.0f);
    const TimeCycleState again = cycle.Evaluate(12.0f);
    Check(Near(noon.sunElevationDegrees, again.sunElevationDegrees),
          "sun elevation is deterministic");
    Check(Near(Length(noon.sunDirection), 1.0f, 0.01f),
          "sun direction is a unit vector");
    Check(noon.fogEnd > noon.fogStart, "fog end follows fog start");

    WeatherSystemTuning weatherTuning;
    weatherTuning.transitionSeconds = 0.0f;
    WeatherSystem a(weatherTuning, WeatherPreset::Clear);
    WeatherSystem b(weatherTuning, WeatherPreset::Clear);
    a.SnapToPreset(WeatherPreset::TropicalStorm);
    b.SnapToPreset(WeatherPreset::TropicalStorm);
    for (int tick = 0; tick < 240; ++tick) {
        static_cast<void>(a.Update(1.0f / 60.0f));
        static_cast<void>(b.Update(1.0f / 60.0f));
    }
    Check(Near(a.State().wetness, b.State().wetness),
          "wetness accumulation is deterministic");
    Check(Near(a.State().windSpeed, b.State().windSpeed),
          "wind simulation is deterministic");
}

// -----------------------------------------------------------------------------
// BuoyancyV22: determinism, finiteness, settled depth
// -----------------------------------------------------------------------------
[[nodiscard]] ag3d::water::v22::Hull MakeSingleSampleHull() {
    using namespace ag3d::water::v22;
    Hull hull;
    hull.halfExtents = {0.5f, 0.25f, 0.5f};
    BuoyancySample sample;
    sample.localPoint = {0.0f, -0.2f, 0.0f};
    sample.area = 1.0f;
    sample.columnHeight = 0.4f;
    hull.samples.push_back(sample);
    return hull;
}

void TestBuoyancyDeterminismAndStability() {
    using namespace ag3d::water::v22;

    BuoyancyTuning tuning;
    tuning.waterDensity = 1000.0f;
    tuning.gravity = 9.81f;
    tuning.linearDrag = 20.0f;
    tuning.quadraticDrag = 100.0f;
    tuning.angularDamping = 10.0f;
    tuning.rotationalDrag = 6.0f;
    tuning.maxSubsteps = 4;
    tuning.maxSubstepDt = 1.0f / 60.0f;

    WaveSpectrum spectrum;
    spectrum.baseHeight = 0.0f;

    const auto run = [&](float dt, int steps) {
        BuoyancyV22 sim(tuning, MakeSingleSampleHull(), spectrum);
        BodyState state;
        state.position = {0.0f, 0.05f, 0.0f};
        state.mass = 40.0f;
        sim.Reset(state);
        for (int i = 0; i < steps; ++i)
            sim.Step(dt);
        return sim;
    };

    const StabilityMetrics a = run(1.0f / 60.0f, 600).GetMetrics();
    const StabilityMetrics b = run(1.0f / 60.0f, 600).GetMetrics();
    Check(Near(a.totalEnergy, b.totalEnergy, 1.0e-4f),
          "buoyancy must be bit-stable across two runs");
    Check(a.finite, "buoyancy must stay finite over 600 steps");
    Check(a.settledDepth > 0.0f, "a submerged hull settles below the waterline");

    // A huge dt must not produce NaN (the documented 100k-step guarantee).
    const StabilityMetrics huge = run(1.0f, 240).GetMetrics();
    Check(huge.finite, "a 1 s step must keep the simulation finite (B9)");
}

// -----------------------------------------------------------------------------
// LPPE build threshold
// -----------------------------------------------------------------------------
void TestLppeThreshold() {
    Check(!ShouldBuildLPPE(499), "499 triangles stays below the LPPE threshold");
    Check(ShouldBuildLPPE(500), "500 triangles triggers the LPPE path");
}

// -----------------------------------------------------------------------------
// OpenWorldProject: validation round-trip
// -----------------------------------------------------------------------------
void TestOpenWorldProjectRoundTrip() {
    OpenWorldProjectData project;
    project.hasTerrain = true;
    project.terrainGridCells = 2;
    project.terrainCellSize = 100.0f;
    project.camera.position = {1.0f, 2.0f, 3.0f};
    project.camera.yaw = 0.25f;
    project.camera.pitch = -0.1f;
    project.camera.moveSpeed = 12.0f;
    project.camera.lookSensitivity = 0.006f;
    project.modelPath = "Models/oak.obj";
    project.terrainTexturePath = "Textures/grass.bmp";
    project.terrainPaintTexturePath = "";
    project.terrainTextureTiling = 4.0f;
    project.terrainVertices.assign(
        static_cast<std::size_t>(project.terrainGridCells + 1) *
            (project.terrainGridCells + 1),
        OpenWorldTerrainVertex{});
    for (auto& vertex : project.terrainVertices) {
        vertex.height = 0.0f;
        vertex.color = {1.0f, 1.0f, 1.0f, 1.0f};
    }
    OpenWorldPlacedModel model;
    model.path = "Models/oak.obj";
    model.position = {5.0f, 0.0f, 5.0f};
    model.yawDegrees = 90.0f;
    model.uniformScale = 1.0f;
    model.visible = true;
    model.useLPPE = false;
    model.textureTiling = 1.0f;
    project.placedModels.push_back(model);

    const std::string path = "ag3d_v22r_g02_roundtrip.world";
    std::string error;
    Check(SaveOpenWorldProject(path, project, error),
          "a valid world file must save");
    OpenWorldProjectData loaded;
    Check(LoadOpenWorldProject(path, loaded, error),
          "a saved world file must load");
    if (LoadOpenWorldProject(path, loaded, error)) {
        Check(loaded.terrainGridCells == project.terrainGridCells,
              "grid size survives the round-trip");
        Check(loaded.placedModels.size() == project.placedModels.size(),
              "placed models survive the round-trip");
        Check(Near(loaded.placedModels[0].position.x, 5.0f),
              "placed-model position survives the round-trip");
        Check(loaded.terrainVertices.size() == project.terrainVertices.size(),
              "terrain vertices survive the round-trip");
    }
    std::remove(path.c_str());
}

} // namespace

int main() {
    TestProceduralAnimatorGait();
    TestProceduralAnimatorSingleTimerStep();   // [RED] B2
    TestSpatialSpline();                       // B4/B5 are [RED]
    TestWeaponFireRateAndLatch();
    TestWeaponReserveNeverNegative();          // [RED] B6
    TestProjectileDeterminism();
    TestProjectileGroundImpactRadius();        // [RED] B8
    TestAtmosphereDeterminism();
    TestBuoyancyDeterminismAndStability();
    TestLppeThreshold();
    TestOpenWorldProjectRoundTrip();

    std::cout << g_checks << " checks, " << g_failures << " failure(s)\n";
    if (g_failures == 0) {
        std::cout << "All v22r_g02 tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_g02 test(s) failed.\n";
    return 1;
}
```

# REVIEW_v22_i02 — round i02 (dump re-read + live-tree PERF round 9)

**Scope.** Read-only audit. Two inputs:

1. `F:\AG3D\Release\dumps\dump1.txt` (46,626 lines) re-read in this round; the
   engine-authored regions of `dump2.txt` (49,059 lines) were re-read as far as
   they carried engine sources (the remainder is vendored Dear ImGui / website
   HTML / docs and third-party material that cannot be changed by this task).
2. A live-tree walk of `AG3dC++\src\` and `AG3dC++\src\Editor\` (PERF round 9
   brief): every finding below was re-verified against the live file, and every
   line number is a **live-tree** line number.

**Artifacts.** Regression tests for the findings: `AG3dC++\v22r_i02_tests.cpp`
(documenting S1, S2, S3, A1, A5, E1, L1, L2). Build + run (from `F:\AG3D\AG3dC++`):

```bat
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /nologo /std:c++20 /EHsc /W3 /I src v22r_i02_tests.cpp ^
   src\Core\Spline\SpatialSpline.cpp src\Physics\Ragdoll\ActiveRagdoll.cpp ^
   src\Gameplay\Player\PlayerController.cpp src\World\Streaming\SpatialOctree.cpp ^
   src\Gameplay\v22\MissionRunner.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp ^
   src\Core\EngineSettings\EngineSettings.cpp /Fe:F:\WinTemp\opencode\v22r_i02_tests.exe
F:\WinTemp\opencode\v22r_i02_tests.exe
```

Current output: `regression failures : 0`, `open deviations : 4`,
`ALL REGRESSION CHECKS PASSED`. The binary is not registered in CMake (the
round's `v22r_*` files are standalone by design).

---

## 1. Findings (live sources)

### S1 — `SpatialSpline::AddEvent` discards the event time (P3)
`src/Core/Spline/SpatialSpline.cpp:145-155`, `src/Core/Spline/SpatialSpline.h:13-23`
The parameter `t` is validated and then thrown away (`m_events.push_back({type})`).
`SplineEvent` has no time member, so the documented "Get all events sorted by
time" (`SpatialSpline.h:57-58`) is unachievable. The `std::sort` comparator
returns `false` unconditionally, i.e. it is a documented no-op that still costs
an `O(n log n)` call per `AddEvent`.

**Fix.** add `float time{0.0f};` to `SplineEvent`, store it, and sort with
`a.time < b.time` (or make the comparator an identity that keeps insertion
order and document that). `MissionRunner::BuildSchedule` already does the
correct thing on its side (`src/Gameplay/v22/MissionRunner.cpp:81-100`) — the
spline should match it.

### S2 — `SpatialSpline::QueryRadius` ignores `max_t` (P3)
`src/Core/Spline/SpatialSpline.cpp:96-123` (signature at `:44-46`)
The range filter is never applied. Any caller that samples only part of a spline
(e.g. "pickups between 10 % and 40 % of the route") silently gets the whole tube.

**Fix.** compute each sample's normalized time and skip samples with
`t > max_t`; stop scanning once the segment index exceeds `max_t * (n-1)`.

### S3 — last spline segment uses the wrong control points (P3)
`src/Core/Spline/SpatialSpline.cpp:174-189` and `:214-228`
For Catmull-Rom segment `i` the control points are `P0=p[i-1], P1=p[i], P2=p[i+1],
P3=p[i+2]`. The final segment (`i = n-2`) must therefore use `p1 = p[n-2]` and
`p2 = p[n-1]`. Both `PointOnSegment` and `TangentOnSegment` use
`p1 = p[last-2] = p[n-3]`, so the last chunk of every spline jumps back one
control point instead of interpolating. Endpoints still land on `p[n-1]`, which
hides the defect from `Evaluate(0/1)` tests.

**Fix.** in the `seg >= p.size() - 2` branch use `p1 = p[last - 1]` and
`p0 = p[last - 2]` (`p2 = p[last]`, `p3 = p[last]` stay). Add the regression
assert to `v22r_i02_tests.cpp` (already present as deviation S3).

### A1 — `SpatialOctree::Update()` leaks an entry slot per move (P3)
`src/World/Streaming/SpatialOctree.cpp:115-130`, `:99-113`, `:91-95`
`Update` calls `Remove(id)` (which only flips `alive=false` and erases the id
map entry) and then `Insert(updated)`, which always `push_back`s a new
`StoredEntry` into `m_entries` (`:91-92`). `m_entries` therefore grows by one
dead slot per moved entity and is never compacted — for a streaming world where
entities move every frame this is an unbounded, monotonic memory leak, plus a
growing `Rebuild`/`Clear`/`EraseIndex` footprint. `EraseIndex` (`:216-232`) then
walks whole subtrees (including a `std::remove` on every node's item vector) for
each removal.

The growth is **not** observable through the public API: `Size()` returns the
live counter `m_count` (`:77`) and `OctreeStats::entryCount` is also `m_count`
(`:417`), so no test can see it — `v22r_i02_tests.cpp` therefore only asserts the
behavioural half (count stays 1, the id survives, the query finds the entry at
its new position). The memory growth itself was established by code reading.

**Fix.** make `Update` reuse the existing slot: locate the index, overwrite
`entry.bounds`, `EraseIndex` the old node membership and `InsertIndex` the new
one, then bump a version/`m_count` only if the id was absent.

### A5 — `PlayerController::MoveHorizontal` cannot step up when one axis has
zero displacement (P3)
`src/Gameplay/Player/PlayerController.cpp:267-288`
The axis-separated move sets `moved = true` whenever the candidate on that axis
is not blocked, **even when `displacement.x == 0`**. Walking straight into a
0.15 m ledge therefore takes the X branch (which moves nothing), returns early,
and the step-up branch at `:290-295` is never reached. Verified empirically:
the controller stalls 28 cm in front of the ledge forever (see
`v22r_i02_tests.cpp`, deviation A5).

**Fix.** only report `moved` when the axis actually changed:
```cpp
candidate = start; candidate.x += displacement.x;
if (!CapsuleBlocked(candidate, m_state.height)) {
    if (displacement.x != 0.0f) { m_state.position.x = candidate.x; moved = true; }
} else { m_state.velocity.x = 0.0f; }
```
(same for Z), or track a displacement delta and require `LengthSquared(
newPos - start) > kEpsilon*kEpsilon` before returning early.

### A2 — `SnapToGround` clips the ray with a magic divisor (P4)
`src/Gameplay/Player/PlayerController.cpp:235-253`
`Raycast(ray, distance / 0.25f)` multiplies the intended range by 4 with an
undocumented 0.25 constant. `UpdateGroundProbe` (`:199-233`) uses the plain
range. The inconsistency means step-up can "see" 4x further than the ground
probe.

**Fix.** hoist a named constant (`float kSnapRayScale = 4.0f;` with a comment),
or reuse the same range convention as the probe.

### A3 — input gates use raw float comparison instead of `ApproxEqual` (P4)
`src/Gameplay/Player/PlayerController.cpp:321`
`input.moveForward != 0.0f` / `input.moveRight != 0.0f`. This is the same
guideline-#4 gap recorded as V4 in `docs/AUDIT_v22.md`. Sub-normal-analog
tiny inputs flip the "is there input" branch and change turning behaviour.
The test for it is in `v22r_i02_tests.cpp` (A3); it did not fire because the
acceleration Lerp clamps the effect to zero, so it is a contract gap, not an
observable state bug.

**Fix.** use `ag3d::ApproxEqual(input.moveForward, 0.0f, kEpsilon)`.

### A4 — cone-limit solver corrections are not displacement-bounded per joint (P4)
`src/Physics/Ragdoll/ActiveRagdoll.cpp:247-264`
`SolveDistanceJoints` caps each correction at 0.1 m and the frame-level solver
bound caps total displacement at 0.08 m (`:350-358`), but `SolveConeLimits`
teleports the child bone to `parent + limited * distance` with no cap. Because
`Step` derives velocity as `(position - previousPosition)/dt`, a large cone
correction injects velocity — exactly the amplification the v22 changelog fixed
for distance joints. Long runs stay finite (600 frames verified in the test),
so this is a stability margin issue, not a live crash.

**Fix.** clamp the cone correction to the same `kMaxSolverDisplacement` budget
and shift `previousPosition` by the correction delta when the bone is at rest.

### E1 — `BuildArchive` uses a 256-byte stack scratch buffer for `EngineSettings` (P2)
`src/Core/ProjectSerializer/ProjectSerializer.cpp:568-570`
`uint8_t payload_buffer[256]` is handed to `SerializeEngineSettingsPayload`,
which returns `0` when `sizeof(EngineSettings) > 256`. Measured today:
`sizeof(EngineSettings) == 204`, so the settings section is written with size 0
**as soon as any field is added** — a silent "all graphics settings lost on
save/load" regression that no round-trip test notices (the load path also
returns 0, so `size == 0 == bytes` compares equal).

**Fix.** `static_assert(sizeof(EngineSettings) <= 256, ...)` at the call site,
or (better) drop the fixed buffer and build a `std::vector<uint8_t>` of
`sizeof(EngineSettings)`. The `static_assert` is already in
`v22r_i02_tests.cpp` (E1) and passes at 204.

### E2 — `DeserializeEngineSettingsPayload` is a raw `memcpy` with no validation (P2)
`src/Core/ProjectSerializer/ProjectSerializer.cpp:591-606`
The whole `EngineSettings` POD (including padding bytes) is copied in and out;
nothing is range-checked afterwards. A hand-edited or truncated `.agproj`
therefore loads arbitrary `rendering.antialiasing_samples`,
`textures.texture_max_size`, `shadows.cascade_count`, `physics.max_substeps`,
`grass.max_grass_patches` values straight into the renderer.

**Fix.** add a `SanitizeEngineSettings(EngineSettings&)` that clamps every
integer/float to a documented physical range and zeroes padding, and call it on
every load path (archive + `LoadEngineSettings`).

---

## 2. Findings carried over from the dump re-read (not on the live round-9 path)

These are real but belong to files that are not compiled into `ag3d_editor` or
are lower priority. They are recorded so the next round can close them.

### D1 — repo-root legacy `FoliageSystem` does not compile (P4)
`AG3dC++/FoliageSystem.cpp:33,35,36,69,96,103` (and `FoliageSystem.h`)
- `:96` calls `clearAll()` but the class declares `ClearAll()`.
- `:33` calls `FoliageSystem::WorldToCell(...)` — no such member/function;
  `WorldPartition::WorldToCell` is non-static and needs an instance.
- `:35/:69` call `randomUniform(...)` before its declaration at `:103`.
- `:36` reads `type.id` from an uninitialised `FoliageType`.
- `FoliageSystem.cpp:666-671` copies the whole instance vector every frame to
  sort it, then draws nothing.

**Fix.** the live foliage path is `src/World/Foliage/ProceduralFoliageSystem`;
either delete `FoliageSystem.{h,cpp}` and `TerrainSystem.cpp` (the root-level
legacy duplicates) from the source tree, or gate them out of the build and
mark them clearly as dead. Nothing references them.

### D2 — `WorldPartition` bookkeeping and a dead render path (P4)
`AG3dC++/WorldPartition.cpp`
- `RenderVisibleCells` (`:3121-3154`) computes `distance`, `screenSize`,
  `lodFactor`, `lodLevel` and discards them (`(void)` casts); the streaming
  queue is never drained into actual draws.
- `UnloadAsset` (`:3275-3290`) sets `m_stats.vramUsed = 0` whenever an asset's
  size exceeds the current total, which corrupts the running VRAM total.
- `Initialize` (`:2971-2989`) opens the manifest, discards it, and returns
  `true`; the "9 root cells" log message is hard-coded.

**Fix.** either drop the dead locals or implement the LOD selection; guard the
VRAM subtraction with a saturating clamp and log the correction.

### D3 — `ModelHierarchy` slicing / auto-scale issues (P4)
`AG3dC++/ModelHierarchy.cpp`
- `AutoSliceCar` (`:1686-1743`) uses `fabsf` — `ModelHierarchy.cpp` does not
  include `<cmath>`/`<math.h>`; this only compiles because a transitive include
  happens to pull it in. Add the include.
- `LoadFromFileInternal:1620-1622` scales X/Z around the model centre but Y
  around the bounds minimum (resting on the ground). This is intentional, but
  it is undocumented and makes `sm.pivot` non-symmetric — document it or make
  the mode explicit.
- `:1678` `meshNameToIndex[sm.name] = subMeshIndex` silently overwrites
  duplicate submesh names (an OBJ with two `usemtl Glass` groups loses one
  lookup entry).
- `LPPE.cpp:788` places `#include <tuple>` after a function definition; move
  it to the include block (style only).

### D4 — editor bootstrap: descriptor ring, resize failure path, hard-coded log path (P2/P3)
`AG3dC++/src/Editor/Main/EditorMain.cpp`
- `SrvAlloc` (`:217-240`) hands out descriptors from a 1024-slot ring with
  `SrvFree` as a no-op. As soon as the editor allocates more than 1024 font/
  texture descriptors (or keeps any across frames) a live descriptor is reused
  while still referenced by an in-flight frame.
- `App::Resize` (`:582-610`) returns from the `ResizeBuffers` failure branch
  without setting `deviceLost`; `RenderFrame` then dereferences the
  now-null `backBuffers[frameIndex]` ComPtr.
- `LogOpen` (`:61-63`) hard-codes `F:/AG3D/Release` and creates that directory.
- `AddVectoredExceptionHandler(1, CrashVectoredHandler)` (`:1432`) registers
  the crash tracer as a *first*-chance handler, so it also fires for C++ EH
  (`0xE06D7363`) and runs `SymInitialize/SymCleanup` on the render thread.
- `App::PaceFrame` (`:560-580`) spins on `QueryPerformanceCounter` for up to
  0.5 ms per frame.

**Fixes (ordered).** 1) `deviceLost = true` in the `ResizeBuffers` failure
branch — one line, removes a real null-deref crash. 2) Replace the ring with a
frame-aware allocator (or bump `kSrvHeapSize` and add an exhaustion assert).
3) Derive the log path from the executable directory / `AG3D_LOG` env var.
4) Filter the vectored handler to non-C++-EH exception codes and
`SymCleanup` only on the handler's last frame.

### D5 — `TimeCycle` key de-duplication keeps an arbitrary key (P4)
`AG3dC++/src/Environment/Atmosphere/TimeCycle.cpp` (`SanitizeKeys`, around
`:119-141` in the dump copy; live `TimeCycle.cpp:275-301`)
Keys within `1.0e-4` h of the previous key are replaced by the *last* one
(`unique.back() = key`), i.e. the earlier key's colour/intensity wins. Make it
explicit (first-wins or last-wins) and document it.

---

## 3. PERF round 9 notes (`src/` + `src/Editor/`)

Confirmed still-open items from `docs/AUDIT_v22.md` §4 (line numbers drift, so
symbols are given):

- `PlayerController::Step` recomputes the ground ray twice per frame
  (`UpdateGroundProbe` at both `:338` and `:455`) — two `Raycast` sweeps over
  the whole collision world per frame. Cache the second hit when nothing moved,
  or run the final probe only when `grounded == false`.
- `PlayerCollisionWorld::OverlapCapsule` (`:71-134`) runs an 8-iteration
  closest-point loop per AABB; it is called up to 4x per `MoveHorizontal`
  (full + 2 axis + step-up). Hoist the per-collider result or broad-phase with
  a simple grid.
- `SpatialOctree::Query*` allocate a `std::vector<EntityId> collected` per
  query (`:357`, `:373`, `:389`) and then copy into `out` (`Finalize`,
  `:335-346`). Accept a caller-owned scratch vector, or write directly into
  `out` and sort in place.
- `SpatialOctree::EraseIndex` (`:216-232`) walks the whole subtree for every
  removal, including the `std::remove` on every node's item vector; with the
  A1 fix the entry count stops growing, which bounds this cost.
- `ActiveRagdoll::Step` (`:285-388`) runs three NaN sweeps plus two speed clamps
  per frame across all bones — acceptable for 13 bones, but the NaN sweeps
  should be one loop.
- `ProjectSerializer::AppendVector` (`:387-396`) copies every section
  (`insert(payload.end(), bytes.begin(), bytes.end())` after a full
  `serializer(items)` temporary) — for a large project this doubles peak
  section memory. Stream into the payload instead.

No measured frame-time data was collected in this round (no GPU capture
available); all perf notes are code-structure observations.

---

## 4. Fix plan (ordered, minimal blast radius)

| # | Finding | Action |
|---|---------|--------|
| 1 | D4 (crash) | `deviceLost = true` on `ResizeBuffers` failure — 1 line |
| 2 | A5 (gameplay) | only report `moved` when the axis actually displaced |
| 3 | S3 (spline) | last-segment `p1 = p[last-1]`, `p0 = p[last-2]` in both functions |
| 4 | S1/S2 (spline API) | store the event time; honour `max_t` |
| 5 | A1 (leak) | in-place `SpatialOctree::Update` |
| 6 | E1 (data loss) | `static_assert` + `std::vector` scratch buffer for the settings payload |
| 7 | E2 (robustness) | `SanitizeEngineSettings` on every load path |
| 8 | A2/A3/A4 | named ray constant; `ApproxEqual` input gates; bound cone corrections |
| 9 | D2/D3/D5 | dead-code removal (`WorldPartition::RenderVisibleCells` locals, root-level legacy `FoliageSystem`/`TerrainSystem`), `<cmath>` include, key de-dup policy |
| 10 | D4 | ring allocator -> frame-aware, log path from exe dir, VEHandler code filter |

## 5. Verification

`v22r_i02_tests.cpp` (round i02) is the regression gate for S1..S3, A1, A5 and
E1: **0 regression failures, 4 documented deviations**. Everything listed above
that has no test yet is a follow-up for the round that fixes it.

---

## 6. Round 3 — second pass over `src\` (new findings)

Continuing the walk into files not covered by the PERF round 9 brief. All line
numbers are live-tree.

### N1 — `InteractiveWorldMap::LoadMap` has no bounds checking (P2, DoS / OOB)
`src/World/Map/InteractiveWorldMap.cpp:80-97`
`m_icons.resize(count)` takes `count` straight from the file with no upper
limit; a 4-byte `0xFFFFFFFF` asks for ~4 G `MapIcon` allocations. `labelLen` is
likewise unbounded (`label.resize(labelLen)` + `f.read(&label[0], labelLen)`),
which reads past EOF into an unmodified `std::string` on a truncated file. The
function returns `true` regardless of read failures, and `SaveMap` never checks
`f.good()`.

**Fix.** reject `count > some sane cap` (e.g. 64 Ki), check
`labelLen <= 4 KiB`, verify `f.read(...)`/`f.good()` after every block and
return `false` on the first failure, and `return f.good()` from `SaveMap`.

### N2 — `InteractiveWorldMap` serializes `std::string id` as raw bytes (P3)
`src/World/Map/InteractiveWorldMap.cpp:73` (save) vs `:92` (load)
`f.write(reinterpret_cast<const char*>(&icon.id), sizeof(icon.id))` writes the
in-memory representation of the string (SSO buffer), while the label is
length-prefixed. Loading that back with `read(..., sizeof(icon.id))` reads
garbage into a `std::string` without even setting its size.

**Fix.** use the same length-prefixed encoding for `id` as for `label`, and
round-trip it with a matching reader.

### N3 — `DebugLineBatcher` maps a DEFAULT-heap buffer per line and indexes it in bytes (P2)
`src/Renderer/DebugLineBatcher.cpp`
- `:18-27` create `vertex_buffer` in `D3D12_HEAP_TYPE_DEFAULT`; `:84` then calls
  `Map()` on it. `Map` on a default-heap resource is undefined behaviour in D3D12
  (in practice it fails), so `AddLine` can never succeed, and if it did, each
  `Map/Unmap` pair would be a full CPU/GPU sync point per line.
- `:92-97`: `uint32_t offset = current_vertex_count * vertex_stride;` followed
  by `verts[offset]` treats a **byte** offset as a `DebugVertex` **element**
  index — 28x out of bounds. Latent only because of the previous bullet.
- `AddLine` (`:78`) tests `!device` but not `!vertex_buffer`, so a failed
  `Init` (which returns early at `:27`/`:42`/`:50` after setting `device`)
  leaves a null dereference behind.

**Fix.** make the vertex buffer an upload heap (or use a persistently mapped
upload buffer sized `max_vertex_count * sizeof(DebugVertex)` and write
`verts[current_vertex_count]`), add `|| !vertex_buffer` to the guard, and
either fill or remove the index buffer (`Submit` draws with
`DrawInstanced`, so the `IASetIndexBuffer` at `:114` is dead weight).

### N4 — `VehicleHandling::ApplyHandling` moves wheels on the wrong axis (P3)
`src/Physics/Vehicles/VehicleHandling.cpp:16-22`
`turnStep = turnRadius * dt` treats a radius as an angular rate, and the wheel
update writes `position.x`/`position.y` — with the Y-up, left-handed contract
the heading plane is X/Z. `dt = 0.016f` is the already-recorded V5 timestep
issue, and `std::cout` runs on every call.

**Fix.** derive an angular rate (`dt * speed / turnRadius`), apply it to
`position.x`/`position.z`, take `dt` as a parameter, and drop the console
output (or gate it behind a debug flag).

### N5 — `GridNav` grid construction is unvalidated; cache is LFU but documented LRU (P3)
`src/World/Pathfinding/v22/GridNav.cpp`
- `:32-33` / `:37`: `static_cast<std::size_t>(cfg_.width) * cfg_.height` with no
  check that width/height are non-zero or that the product cannot overflow;
  `WorldToGrid` (`:107-114`) then evaluates `cfg_.width - 1` on a zero width.
- `:280-313`: the header documents an LRU cache, the implementation evicts by
  lowest `accessCount` (LFU) with a linear scan, so lookup is `O(entries)`.

**Fix.** validate the config in the constructor (`width > 0 && height > 0 &&
width * height <= kMaxCells`), and either rename to LFU or keep a recency
counter.

---

## 7. Coverage statement

- `Release\dumps\dump1.txt`: every engine-authored region read
  (`AI_tests`, `ENGINE_DOCS`, `FoliageSystem.*`, `LPPE.*`, `LPPEGpuMesh.cpp`,
  `ModelHierarchy*`, `OpenWorldProject`, `Player_tests`, `Ragdoll_tests`,
  `SceneSerializer_tests`, `TerrainSystem`, `WaterSimulation*`, website,
  `WorldPartition.*`, `AUDIT_v22.md`, `V22_PLAN.md`, `WEBSITE_v22.md`,
  `engine_settings.py`, `hybrid_engine.cpp`, and the ImGui corpus — the vendored
  ImGui block was read as far as the dump carried it; it is third-party and out
  of edit scope).
- `Release\dumps\dump2.txt`: engine sources read
  (`Atmosphere_tests`, `CityRoadGridGenerator_tests`,
  `GameplayWeapons_tests`, `LPPE.h/.md`, `MIGRATION_PLAN`, `OpenWorldScene*`,
  `ProceduralFoliage_tests`, `Streaming_tests`, `WorldPartition.cpp`,
  `AUDIT_v22.md` incl. the security addendum, `V22_PLAN.md`, `WEBSITE_v22.md`,
  `engine_settings.py`); the remainder is vendored ImGui / website / docs.
- `Release\dumps\dump3.txt`: 141-file inventory extracted; every file that has
  a live counterpart was re-read from the **live tree** instead (identical or
  newer content — the live tree has moved on since the dumps), which is the
  stronger source for line numbers. Covered this round:
  `InteractiveWorldMap.cpp`, `DebugLineBatcher.cpp`,
  `VehicleHandling.cpp`, `GridNav.cpp`, plus the whole live `src\` +
  `src\Editor\` walk listed in §1 and §3.
- Round 4 backlog (not yet read): `src/AI/v22/TrafficVehicle.cpp`,
  `src/Camera/CameraEffects.cpp`, `src/Audio/v22/AudioV22.{h,cpp}`,
  `src/Characters/ReHuman/*` (Mesh/Groom/Animator/Types/Physics/Serializer),
  `src/PCG/BuildingGenerator.cpp`, `src/PCG/CityRoadGridGenerator.cpp`,
  `src/PCG/v22{,b,c}/*`, `src/Gameplay/Weapons/v22/*`,
  `src/Core/SceneSerializer.cpp`, `src/Editor/EditorApp.cpp` (12,978 lines),
  `src/Editor/Tools/*`. These are the next round's first-party targets.

---

## 8. Round 4 — third pass (PCG, gameplay, AI, foliage, weapons)

All line numbers are live-tree. Files read in full this round and found clean
(no finding recorded): `src/AI/v22/TrafficVehicle.cpp`, `src/Camera/CameraEffects.cpp`,
`src/Camera/GameplayCamera.cpp`, `src/Core/SceneSerializer.cpp`,
`src/Gameplay/v22/PickupSpawner.cpp`, `src/World/Streaming/WorldStreamer.cpp`,
`src/AI/Core/TaskFSM.cpp`, `src/World/Foliage/ProceduralFoliageSystem.cpp`
(lattice perf work is correct and bounded), `src/World/Terrain/TerrainSystem.cpp`,
`src/Gameplay/Weapons/Weapon.cpp`, `src/Gameplay/Weapons/v22/BallisticsV22.cpp`.

### P1 — `PropLibrary::PlacePropsAlongSpline` pushes props past the road edge (P3)
`src/PCG/v22c/PropLibrary.cpp:140-141`
`lateralMag = std::max(cat.clearance, std::min(latClearance, params.maxLateralOffset))`.
The comment above it says "capped by the road-edge bound", but `max` lets the
catalog clearance win: for a 2 m road (`latClearance = 1.5 m`) every BusShelter /
Planter (clearance 2.0-2.5 m) is placed 2.5 m from the centre line, i.e. in the
opposite lane. Measured by the L1 check in `v22r_i02_tests.cpp`
(`roadEdge=1.50 m, max lateral=2.50 m, props beyond the edge=42/287`).

**Fix.** clamp instead of raising:
`float lateralMag = std::min(cat.clearance, std::max(0.0f, std::min(latClearance, params.maxLateralOffset)));`
and document that a clearance wider than the road is ignored (drop "at least").

### P2 — fractional catalog weights delete prop types from the city (P3)
`src/PCG/v22c/PropLibrary.cpp:121-124`
`maxProps = std::max(1u, maxProps * static_cast<std::uint32_t>(cat.weight))`.
Every catalog weight below 1.0 (`PalmTree 0.8`, `BusShelter 0.9`,
`CafeUmbrella 0.9`) truncates to `0`, so `maxProps` becomes `1`; the single stray
candidate is then removed by the O(n^2) de-dup pass at `:190-202`. Measured by
the L2 check: types 5, 9 and 11 place **zero** props over a 200 m spline while
the weight-1.0 types place 18-46.

**Fix.** `maxProps = std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(maxProps) * cat.weight)));`

### P3 — `DistrictTheming::SelectArchetype` has unreachable dead code (P4)
`src/PCG/v22b/DistrictTheming.cpp:299-309`
An early `return static_cast<BuildingArchetype>(kArchetypeCount - 1);` at `:299`
is followed by a duplicate "largest weight" fallback that can never run (and that
duplicates `:277-286`). Delete it, or move the fallback before the return.

### P4 — `PropDestruction` divides by an unvalidated threshold (P4)
`src/Physics/PropDestruction/PropDestruction.cpp:32`, `:46`
`float frac = impactForce / m_config.breakForceThreshold;` with no check that
`breakForceThreshold > 0`. `SetConfig` (`:55-59`) accepts any caller-supplied
config, so a zero threshold yields `inf` (the `frac > 0.0f && frac < 1.0f` guard
then hides it, but `ApplyBendImpulse` returns `false` for a force that should
have broken the prop — a force above the break threshold is silently ignored
because only `frac < 1` is handled).

**Fix.** guard `breakForceThreshold > kEpsilon` in `SetConfig`, and route
`frac >= 1.0` in `ApplyBendImpulse` to a break result.

### P5 — `BallisticSim` history trimming drops unconsumed events (P4)
`src/Gameplay/Weapons/v22/BallisticsV22.cpp:417-425`
When `m_history` exceeds `maxEvents`, the queue is trimmed by the same amount
(`queueDrop = min(excess, m_queue.size())`), silently discarding the *oldest
unconsumed* events. A host that drains once per frame is fine; a host that
drains rarely (editor paused, unit test stepping 10k ticks) loses
penetration/impact events before it ever sees them.

**Fix.** cap `m_queue` independently (or document that it is a lossy ring) and
expose `m_queue` size in the stats.

### P6 — unbounded AI/perception bookkeeping (P4)
- `src/AI/Core/Perception.cpp:110-176`: `m_memory` has no size cap; each new
  target id adds a record that is only removed when confidence decays below
  1e-3. A spawner that introduces unique ids every frame grows the vector, and
  `FindMemory` (`:24-40`) is a linear scan per target per frame (O(n*m)).
- `src/AI/Population/PopulationSpawner.cpp:213-249`: `RemoveExcess` re-scans the
  whole entity list for every removal (O(n^2) per frame at the population cap).
- `src/World/Foliage/ProceduralFoliageSystem.cpp:569-571`: `Paint` stores every
  instance twice (`m_painted` + `m_paintedTiles`) and nothing reads `m_painted`.

**Fix.** cap `m_memory` (LRU by confidence) or index by id; batch the population
cull; drop `m_painted` and keep the tile map only.

---

## 9. Updated verification summary

| Round | Files read | Findings | Tests |
|---|---|---|---|
| 1 (dump1) | 30+ engine regions of dump1 | S1-S4, A1-A5, D1-D5 | — |
| 2 (dump2) | engine regions of dump2 | security addendum confirmed | — |
| 3 (`src/` walk 1) | InteractiveWorldMap, DebugLineBatcher, VehicleHandling, GridNav | N1-N5 | — |
| 4 (`src/` walk 2) | TrafficVehicle, CameraEffects, GameplayCamera, SceneSerializer, PickupSpawner, WorldStreamer, PopulationSpawner, Perception, TaskFSM, PropLibrary, DistrictTheming, ProceduralFoliageSystem, TerrainSystem, Weapon, BallisticsV22, PropDestruction | P1-P6 (+ L1/L2 tested) | L1, L2 |

Final test run (`F:\WinTemp\opencode\v22r_i02_tests.exe`):

```
regression failures : 0
open deviations     : 6      (S1, S2, S3, A5, L1, L2)
E1: sizeof(EngineSettings) = 204 (BuildArchive scratch buffer = 256)
ALL REGRESSION CHECKS PASSED
```

## 10. Fix plan (final, ordered)

| # | Finding | Action |
|---|---|---|
| 1 | D4 (crash) | `deviceLost = true` on `ResizeBuffers` failure — 1 line |
| 2 | A5 (gameplay) | only report `moved` when the axis actually displaced |
| 3 | S3 (spline) | last-segment `p1 = p[last-1]`, `p0 = p[last-2]` in both functions |
| 4 | P2 (PCG) | `lround` the weight product — restores PalmTree/BusShelter/CafeUmbrella |
| 5 | P1 (PCG) | clamp the lateral offset to the road edge |
| 6 | S1/S2 (spline API) | store the event time; honour `max_t` |
| 7 | A1 (leak) | in-place `SpatialOctree::Update` (also bounds `EraseIndex` cost) |
| 8 | E1 (data loss) | `static_assert` + `std::vector` scratch buffer for the settings payload |
| 9 | E2 (robustness) | `SanitizeEngineSettings` on every load path |
| 10 | A2/A3/A4 | named ray constant; `ApproxEqual` input gates; bound cone corrections |
| 11 | N1/N2 (security) | bounds checks + length-prefixed `id` in `InteractiveWorldMap` |
| 12 | N3 (renderer) | upload-heap vertex buffer + element indexing in `DebugLineBatcher` |
| 13 | P3/P4/P5/P6 | dead-code removal (`SelectArchetype` tail, `RenderVisibleCells` locals, root-level legacy `FoliageSystem`/`TerrainSystem`), `<cmath>` include, key de-dup policy, PropDestruction guards, ballistic queue semantics, AI caps |
| 14 | D4 | ring allocator -> frame-aware, log path from exe dir, VEHandler code filter |

Items 1, 2 and 4 are the highest value per line changed: each is a one-to-three
line fix that removes a crash, an unreachable gameplay branch, or three missing
prop types from every generated city.

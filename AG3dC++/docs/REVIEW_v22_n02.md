# REVIEW v22 n02 — PERF round 14 (`src\` + editor)

Auditor: AG3D perf round 14 (C++20 / D3D12).
Scope: `src\` simulation + renderer-facing modules and the editor frame loop.
Companion test: `AG3dC++\v22r_n02_tests.cpp` (119 checks, MSVC `/W4`, all passing).

## Method

* Walked the editor frame loop first (`EditorApp::Impl::Draw` -> `DrawScenePanel`
  -> `HandleViewport` -> `Render3D`), then every function `Render3D` calls per
  frame, then the pure-logic modules the editor and `hybrid_engine` consume.
* Per-file passes: `src\Editor\EditorApp.cpp` (13.8k lines), `src\Editor\Main\EditorMain.cpp`,
  `src\World\Streaming\{WorldStreamer,SpatialOctree}.cpp`, `src\AI\v22\TrafficVehicle.cpp`,
  `src\AI\Population\PopulationSpawner.cpp`, `src\PCG\CityRoadGridGenerator.cpp`,
  `LPPE.cpp`, `LPPEGpuMesh.cpp`, plus the shader/PCG files touched by the frame loop.
* Every claim below was read in the source. Where a previous round already fixed
  something, it is listed under "Claims disproven" so nobody re-does it.

## Findings

### P1

**P1-1 `src\Editor\EditorApp.cpp:7764-7769, 7787-7853` — sand-LOD patch rebuild every 8 m of camera travel.**
`UpdateTerrainPartition()` snaps the patch centre to an **8 m** grid
(`std::round(cameraPosition.x / 8.0f) * 8.0f`, line 7764-7765) and rebuilds the
local sand LOD whenever that snap changes. The rebuild is a 129x129 vertex grid
(32 m x 32 m at 0.25 m spacing) whose inner loop calls `SampleTerrainHeight`
**five times per vertex** (lines 7796-7804) — ~83,200 bilinear samples — and then
`CreateMesh()` (4473) allocates **two new committed upload resources** and
memcpys ~1.6 MB of vertices plus ~0.9 MB of indices. The previous mesh is retired
for two frames (7857-7861).
Impact: a visible hitch roughly every 8 m of flight, i.e. several times per second
while walking, and a steady churn of upload-heap allocations.
Fix plan:
1. Raise the snap to 32 m (the patch is only 32 m across, so an 8 m snap buys
   nothing but rebuilds) and/or gate on `terrain.revision` + a distance threshold.
2. Compute the height grid once into a `std::vector<float>` and derive the
   normals from neighbouring grid samples (central differences) instead of four
   extra `SampleTerrainHeight` calls per vertex.
3. Reuse one persistent vertex/index buffer pair and `memcpy` into the mapped
   upload heap instead of creating new resources per rebuild.

**P1-2 `src\Editor\EditorApp.cpp:13075` (and `10872-10873`) — `std::getenv` inside the render loop.**
`const bool useWaterSceneColor = ... && !std::getenv("AG3D_NO_WATER_COPY");`
is evaluated **every frame** in `Render3D`. The same pattern appears in the UI
path: `std::getenv("AG3D_RAYTEST")` (10872) is re-evaluated every frame until the
one-shot self-test fires.
`getenv` is a CRT environment-block scan; it is not free and it is on the frame
critical path for no benefit — the value cannot change after startup.
Fix plan: parse both into `bool` members in `Impl::Initialize()` (the same
treatment `AG3D_QUIT_AFTER` already got in `EditorMain.cpp:1612`, and which the
v22 changelog calls out as a completed perf item).

**P1-3 `src\AI\v22\TrafficVehicle.cpp:832` — `FindLeader()` is O(V) per vehicle, called once per substep.**
`FindLeader()` scans `m_vehicles` (832) for every vehicle, and `UpdateVehicle()`
calls it once per substep (1026) with up to `maxSubStepsPerStep` (8) substeps per
frame. That is **O(V^2) per substep, O(8 V^2) per frame**. `IsLaneClear()`
(857-869) adds another O(V) per lane-change evaluation, and `ChooseSuccessor` is
re-evaluated per hop inside the same scan (823-830).
Impact: with a 200-vehicle city population the AI tick alone costs 320,000
iterations per frame; this is the single largest CPU line item outside the
renderer for the editor's traffic scenarios.
Fix plan: keep a per-lane index (`std::vector<std::multimap<float, EntityId>>`
keyed by `distanceAlong`, or a sorted vector rebuilt once per step) and answer
"nearest vehicle ahead in lane L within D" with a binary search; invalidate the
index lazily when a vehicle changes lane. Alternatively hoist the whole
leader scan out of the substep loop when no vehicle crossed a lane boundary.

### P2

**P2-1 `src\World\Streaming\WorldStreamer.cpp:260-282` — per-frame sort of the candidate set even when nothing moved.**
`Update()` appends every active id from the three tier lists plus every
always-loaded entity into `m_scratch`, then `std::sort` + `std::unique` (264-267),
then does one `m_entities.find()` per id (269-282). The three lists are already
individually sorted and pairwise disjoint (asserted by the new test), so the
sort+unique is pure overhead; only the `AlwaysLoaded` duplicates really need
de-duplication.
Fix plan: (a) remember the previous viewer position and bail out early when it
has not changed by more than an epsilon; (b) replace sort+unique with a 4-way
merge; (c) `m_scratch.reserve(m_entities.size())` once in `RebuildIndex()`.

**P2-2 `src\World\Streaming\SpatialOctree.cpp:357, 373, 387, 335-346` — a fresh heap allocation per query.**
`QueryRadius`/`QueryAabb`/`QueryFrustum` each allocate a local
`std::vector<EntityId> collected`, then `Finalize()` sorts, de-duplicates and
**copies** it into `out`. `WorldStreamer::Update` performs one such query per
frame, and every render-side relevance query would pay the same.
Fix plan: hoist `collected` into a `mutable` scratch member (or `thread_local`
for the const query path) and make `Finalize` write in place when
`clearOutput` is true.

**P2-3 `src\World\Streaming\SpatialOctree.cpp:216-232` — `EraseIndex()` walks the whole tree.**
`EraseIndex()` recurses into all eight children unconditionally, so every
`Remove()`/`Update()` is O(nodes) instead of O(depth). `SpatialOctree::Update()`
(115-130) does Remove + Insert, i.e. two traversals.
Fix plan: pass the erased entry's bounds and early-out with
`if (!m_nodes[nodeIndex].bounds.Overlaps(entryBounds)) return;`.

**P2-4 `src\Editor\EditorApp.cpp:8497-8535` — `RaycastTerrain()` has no early-out.**
The march steps 2 m up to 8000 m (up to 4000 iterations x one height sample each)
and never rejects rays that point away from the terrain or leave its XZ extent.
It runs every frame whenever a brush mode is active (11253, 11318, 11391, 11403),
which includes the foliage brush and both paint modes.
Fix plan: (a) `if (direction.y >= 0.0f) return false;` — a surface ray cannot hit
a height field from above unless it starts below it; (b) intersect the terrain
AABB analytically first; (c) widen the step to 4 m and keep the bisection.

**P2-5 `LPPEGpuMesh.cpp:64-116` — geometry stays in an UPLOAD heap.**
`LPPEGpuMesh::Upload()` creates the vertex and index buffers with
`D3D12_HEAP_TYPE_UPLOAD` (10-35) and never copies them into a `DEFAULT` heap
resource, so every draw reads them over PCIe from system memory. Latent today
(the class is only used by `LPPE_tests.cpp` and `WorldPartition::RegisterLPPEMesh`),
but it will be a hard 30 FPS blocker the moment the renderer draws an LPPE mesh.
Fix plan: create a `DEFAULT` heap destination, record a `CopyResource` on a
command list, keep the upload buffer alive until the copy fence completes, then
release it (the pattern `CreateMesh` in the editor uses).

**P2-6 `src\Editor\EditorApp.cpp:10236, 10263, 11571, 4450-4455, 11542` — per-frame string churn in the UI and the texture lookup.**
`FileName(fs::path(entity.sourcePath)).c_str()` builds two `std::string`s per
entity per frame in the inspector; `FormatSize(entry.size).c_str()` does one per
hovered browser row; `LoadTexture()` rebuilds its cache key
(`path + "#" + std::to_string(maxDimension)`) on every call — once per frame for
the grass texture (12051) and once per visible browser thumbnail (11542).
Fix plan: cache `albedoDisplayName` / `sourceDisplayName` on the entity when the
path changes (the albedo *texture* is already cached this way, see
`Entity::albedoTexture` 256-259); format the tooltip into a stack buffer; cache
the grass texture key in a member next to `grassTexturePath`.

### P3

**P3-1 `src\Editor\EditorApp.cpp:12993, 13027-13037` — building frame params computed twice.**
`buildingFrameParams(building, frameParams)` runs in the opaque pass (12993) and
again for every visible building in the glass pass (13037), together with a
repeat of `building.Params()`, `WorldBounds` and the position/rotation unpacking.
Fix: store `{frameParams, position, rotation}` in the `VisibleBuilding` scratch
entry (298-301) during the first pass.

**P3-2 `src\AI\Population\PopulationSpawner.cpp:107-159` — separation scan is O(entities) per anchor.**
`IsValidSpawnPosition()` linearly scans every live entity per candidate anchor and
`FindSpawnCandidate()` loops every anchor, so a failed spawn attempt costs
O(anchors x entities). Mitigation that costs nothing: skip the scan entirely when
`separationRadius <= 0`, and keep the live entity positions in a coarse spatial
hash when the radius is non-zero.

**P3-3 `LPPE.cpp:870-926` — 12 `Quantize()` calls per vertex, each an `int64` division.**
`Simplify()` quantizes position/UV/normal/colour separately for every source
vertex, and `BuildLargeMeshLOD()` retries it three times (1050-1061) with a
250,000-vertex budget — up to ~9M int64 divisions per large mesh.
Fix: multiply by pre-computed reciprocals; drop the UV/colour keys for
`coarseAttributes` builds.

**P3-4 `LPPEGpuMesh.cpp:118-147` — `std::function` invoked per cluster.**
`DrawLevel()` calls the caller's `std::function` once per cluster; make it a
template parameter so the per-cluster call inlines.

**P3-5 `src\PCG\CityRoadGridGenerator.cpp:422-427, 580-581, 738-766` — O(Lu x Lv) and O(roads x intersections) generation passes.**
The grid enumerates every u-line against every v-line, and the road-splitting
loop iterates every intersection for every road. For a 5 km boundary with 7.5 m
avenues that is ~40 x 40 line pairs and hundreds of road/intersection pairs — the
dominant cost of "Generate City Grid". Fix: reuse the per-axis sweep that already
produces the interval lists, and bucket intersections by road index.

**P3-6 `src\PCG\CityRoadGridGenerator.cpp:576, 772, 1313` — unused locals (C4189).**
Cosmetic, but they pollute the perf build log that the verification step greps.

## Claims disproven (already fixed — do not re-open)

* `EditorApp.cpp:11996-12034` — the per-entity world matrix, inverse and world
  AABB are rebuilt exactly once per frame and reused by the shadow pass, the
  frustum test, the water queries and the object constants. Verified.
* `EditorApp.cpp:1183, 1248, 12937, 13179, 13600, 13664` — the overlay, particle
  and building scratch vectors are members, cleared (not reallocated) per frame.
  Verified.
* `EditorApp.cpp:8038-8057, 7903-7905` — the grass patch disc is snapped to a
  12 m grid and the per-frame cell build budget (2 grass / 4 tree / 8 terrain) is
  in place. Verified.
* `EditorApp.cpp:12039-12045, 1000-1005` — the GPU height field is only
  re-uploaded when `terrain.revision` changes. Verified.
* `EditorApp.cpp:12297-12319` — the shadow pass culls casters against the light
  frustum. Verified.
* `EditorApp.cpp:13099-13119` — the water refraction copy is limited to the
  scissor rectangle, not the whole backbuffer. Verified.
* `EditorMain.cpp:1612-1616, 1706-1709` — `AG3D_QUIT_AFTER` is parsed once and
  the log is flushed once a second, not per frame. Verified (but see P1-2 for the
  two `getenv` calls that were left behind).
* `WorldStreamer.cpp:36, 246` — `m_scratch` is cleared and reused, not allocated
  per update. Verified.
* `TrafficVehicle.cpp:448-487` — lane sampling uses `std::upper_bound` over a
  precomputed cumulative table, not a linear scan. Verified.

## Test coverage

`AG3dC++\v22r_n02_tests.cpp` (standalone `main()`, no framework) builds the
following regression guards and passes **119/119** checks:

* `PopulationSpawner` — anchor rotation is a round-robin (no restart at 0),
  anchors inside the separation radius are rejected, determinism for a fixed seed.
* `WorldStreamer` — an entity is in exactly one active tier list (the invariant
  the per-frame sort relies on), hysteresis, always-loaded landmarks, event
  bookkeeping, register/unregister counts.
* `SpatialOctree` — query results are sorted, de-duplicated and match a brute
  force answer; layer masking; `Update()`/`Remove()` leave the index consistent.
* `TrafficNetwork` — the follower never passes the leader, respects
  `hardMinimumGap + vehicleLength`, converges on the leader's speed; a vehicle
  with nobody ahead reports no leader; two identical networks stay bit-identical.
* `LPPE` — level 0 holds the source triangle count, later levels are strictly
  coarser and never grow, cluster ranges stay inside the mesh.

Build:

```
call vcvars64.bat
cl /nologo /std:c++20 /EHsc /W4 /I F:\AG3D\AG3dC++ /I F:\AG3D\AG3dC++\src ^
   v22r_n02_tests.cpp ^
   src\AI\Population\PopulationSpawner.cpp src\World\Streaming\WorldStreamer.cpp ^
   src\World\Streaming\SpatialOctree.cpp src\AI\v22\TrafficVehicle.cpp ^
   src\PCG\CityRoadGridGenerator.cpp LPPE.cpp
v22r_n02_tests.exe
```

## Next round

Round 2 (security) and round 3+ continue from the same file list: input
validation on the archive/scene loaders, the `AG3D_QUIT_AFTER`/env surface, the
`ContentEntry` D&D payload (`EditorApp.cpp:10920`) and the `.rehuman`
serializer. The P1 items above are the ones worth landing before the 30 FPS
budget measurement is re-run.

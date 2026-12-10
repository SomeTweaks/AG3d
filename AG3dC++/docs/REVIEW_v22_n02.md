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
memcpys 16,641 vertices x 48 B (~0.8 MB) plus 98,304 indices x 4 B (~0.39 MB).
The previous mesh is retired for two frames (7857-7861).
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
following regression guards and passes **143/143** checks:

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
* Security (round 2) — `LoadScene` rejects an empty, truncated, over-cap,
  inconsistent and garbage AGSC file while a default scene still round-trips;
  `DecodeMeshAsset` rejects a bad version, out-of-range byte counts and an
  invalid index stride; `LoadAssetPackage` rejects overlapping payload ranges
  and a directory that does not cover its entries.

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

Round 2 (security) is complete — see the section above. Round 3+ continues from
the same file list:
1. Shader/HLSL round: the same `Render3D` pass order, but reading
   `src\Shaders\*` for redundant work (fullscreen passes that can be folded,
   double gamma, per-pixel `pow`/`sqrt` in the composite).
2. PCG generation round: `CityRoadGridGenerator.cpp` + `BuildingGenerator.cpp`
   + `ProceduralFoliageSystem.cpp`, with the generation cost measured as a
   number (the tools in `tools\v22e\` already have the harness).
3. Memory round: upload-heap churn (`CreateMesh`, `CreateUploadResource`),
   `retiredTerrainMeshes` lifetimes and the `Texture2D` upload footprint.

Landing order for this review: **P1-1** (sand-LOD rebuild) and **P1-2**
(`getenv` in the render loop) are one-line-ish and directly move the frame
time; **P1-3** (traffic O(V^2)) is the largest structural win and should be done
before the 30 FPS measurement is re-run; **S2-1** is a two-line robustness fix
that should land with them.

---

# Round 2 — security (`src\` + editor)

Same file list as round 14, re-read for the trust boundaries instead of the hot
paths. The editor has no network surface and no process-spawning calls, so the
real attack surface is (a) the binary scene/asset loaders, (b) the file-system
surface exposed by the content browser and drag-and-drop, and (c) the env-var
configuration the build harness uses.

## Findings

**S2-1 (P2) `src\Editor\EditorApp.cpp:10919-10921` — ImGui drag-drop payload size is used unvalidated.**
```cpp
const std::string path(static_cast<const char*>(payload->Data),
                       static_cast<size_t>(payload->DataSize) - 1);
```
`ImGuiPayload::DataSize` is an `int`. A payload of type `AG3D_ASSET` with
`DataSize == 0` (legal in ImGui: `SetDragDropPayload(type, nullptr, 0, cond)`)
makes `static_cast<size_t>(0) - 1` equal `SIZE_MAX`, so the `std::string`
constructor is asked for `SIZE_MAX` bytes: either a `std::length_error` thrown
out of `DrawScenePanel()` (which is not inside any try-block, i.e. `terminate`)
or a multi-gigabyte read from a few bytes of payload. A non-NUL-terminated
payload is read past its end for the same reason.
Fix: `if (payload->DataSize < 1) break;` and build the path with an explicit
bounded length, e.g.
`const std::string path(static_cast<const char*>(payload->Data),
                        static_cast<size_t>(payload->DataSize - 1));`
plus a `path.c_str()[path.size()] == '\0'` check or `strnlen`.

**S2-2 (P2) `src\Editor\EditorApp.cpp:11674-11694` and `11638-11771` — arbitrary file load from a data-driven path.**
`DropAsset()` and `ActivateContentEntry()` hand any string they are given to
`AddModelEntity()` / `AddAudioEntity()` / `LoadTexture()`, which open and parse
it. There is no canonicalisation (`fs::weakly_canonical`), no confinement to
`kAssetRoot`, and no extension/content cross-check beyond
`ClassifyExtension()` on the file name. The path string itself comes from a
drag-drop payload (see S2-1) or from a directory listing.
Impact today: limited, because the only writer of those strings is the app's own
content browser. It is however a one-line hardening away from a real hole if the
payload source is ever widened (another window, a script, a modified scene file
that stores `entity.sourcePath` — which `LoadSceneFromPath` *does* persist and
re-load at 5606+).
Fix: resolve the path, require `weakly_canonical(path)` to start with
`weakly_canonical(kAssetRoot)`, and re-check the extension after resolution
(not before) to defeat `model.obj.exe` and `..\..\` tricks.

**S2-3 (P3) `src\Editor\EditorApp.cpp:11454-11462` — the content browser is confined by string length, not by path prefix.**
```cpp
fs::path parent = currentDirectory.parent_path();
if (parent.empty() || parent.string().size() < assetRoot.string().size())
    parent = assetRoot;
```
`fs::path::parent_path()` is purely lexical: it does not normalise `..`, and the
comparison is a length test against `"F:/AG3D/assets"` rather than a prefix test.
Any path that reaches `currentDirectory` with an unnormalised `..` component
escapes the asset root. Directory listings never contain `..`, so the practical
route is a symlink/junction inside the assets folder, or a future code path that
sets `currentDirectory` from file content (a scene file already stores asset
paths).
Fix: `const fs::path root = fs::weakly_canonical(assetRoot);
const fs::path here = fs::weakly_canonical(currentDirectory);
if (here != root && here.native().compare(0, root.native().size(), root.native()) != 0)
    currentDirectory = root; else currentDirectory = here.parent_path();`

**S2-4 (P3) `src\Editor\EditorApp.cpp:101, 1650` — hard-coded absolute paths in a shipped binary.**
`static const char* kAssetRoot = "F:/AG3D/assets";` and the shader-directory
fallback `const std::string source = "F:/AG3D/AG3dC++/src/Shaders/";` (1650) make
the editor non-relocatable and let it pick up shaders from a writable *source*
directory. The env-var lookup directly above (1614-1643) is the correct
mechanism and is used properly (size query, then resize).
Fix: make both overridable by an env var / command-line argument and default to
a path derived from `GetModuleFileNameA`.

**S2-5 (P3) `src\Editor\EditorApp.cpp:623-787` (`LoadObjFile`) and `src\Assets\ModelImporter.cpp` — no file-size cap on model parsing.**
Both loaders stream a whole OBJ line by line and grow `positions` / `vertices`
plus a `std::unordered_map<std::string, uint32_t> dedup` without any bound, so a
hostile multi-gigabyte OBJ placed in the assets folder is a memory-exhaustion
vector (the D3D12 side is fine; the CPU side is not).
Fix: cap `std::filesystem::file_size(path)` (e.g. 256 MiB) before opening, and
bound the vertex/index counts against the D3D12 input-assembler limit.

**S2-6 (P3) `src\Editor\EditorApp.cpp:5582` — a cache directory named with `std::hash<std::string>`.**
The extracted asset cache directory uses `std::hash<std::string>` of the asset
path. `std::hash` is not collision-resistant (and is randomised per process on
some standard libraries), so two different asset names can map to the same
directory and the wrong cached file can be served on a later run.
Fix: use a stable hex-encoded FNV-1a/xxHash of the path, and store the original
name plus its byte length next to the payload so a collision is detected.

**S2-7 (P3) `src\Editor\Main\EditorMain.cpp:1598, 1613` — unchecked `std::atol` on environment values.**
`AG3D_SCREENSHOT_FRAME` and `AG3D_QUIT_AFTER` are converted with `atol`, which
returns 0 on overflow and has no error channel. Both call sites clamp (`> 0`),
so the impact is limited to a silently ignored value, but the headless harness
depends on these numbers.
Fix: `strtol` with an `endptr` and an `errno` check.

## Claims disproven (already hardened — do not re-open)

* `src\Core\SceneSerializer.cpp` is the strongest part of the attack surface and
  it is already tight: `ReadFile` caps at `kMaxFileBytes` (2 GiB, line 156), the
  `Reader` is bounds-checked on every access (`Has()`, line 139-141), `String()`
  rejects lengths above `kMaxStringBytes` and beyond the buffer (113), the
  terrain sample count is capped at 2^24 and cross-checked against the declared
  resolution (406-416), entity/road/lot/building counts all go through
  `ValidCount(..., kMax...)` (472), the mesh payload validates version, strides,
  divisibility and that `vertexBytes`/`indexBytes` fit the buffer (740-750),
  and the AGPAK loader rejects out-of-range offsets, duplicate names and
  overlapping payload ranges (925-951). Verified by the new tests.
* `LoadSceneFromPath` (`EditorApp.cpp:5544-5560`) validates terrain dimensions
  and rejects absolute or non-bare-file AGPAK references. Verified.
* No `system` / `popen` / `ShellExecute` / `WinExec` / `CreateProcess` anywhere
  in `src\` or `src\Editor\`. Verified by grep.
* The crash handler (`EditorMain.cpp:1352-1400`) uses bounded
  `_snprintf_s(..., _TRUNCATE, ...)` and fixed-size buffers. Verified.
* The extracted-asset cache directory is built from the scene path, which the
  user picks in a file dialog; it is not attacker-controlled from scene content.


---

# Round 3 — shaders (`src\Shaders`)

Re-read of the pass order used by `EditorApp::Impl::Render3D`
(`EditorApp.cpp:2563-2660` decides which entry points exist) looking for
redundant fullscreen work rather than for visual bugs.

**S3-1 (P2) `src\Shaders\PostProcess.hlsl:491-497, 561-565, 619-623` — the depth silhouette gate is computed three times.**
`ComputeGodRays()`, `CompositeSunDisc()` and `CompositeMoonDisc()` each evaluate
the identical 5-tap cross of `DepthSkyFactor(sceneUV + ...)` to build `localSky`
and `pixelGate`. Per sky pixel that is 15 depth texture samples where 5 would do,
plus 10 more for the sun and moon visibility crosses (586-587, 645-650) — up to
25 depth samples and ~25 texture fetches for a single composite pixel.
Fix: compute the gate once in `PSComposite` (it only depends on `sceneUV` and
`texel`) and pass it in:
`float3 CompositeSunDisc(float2 uv, float2 texel, float silhouetteGate)`.
Hoisting also removes the duplicated `postC`/`postE` maths in the three helpers.

**S3-2 (P2) `src\Shaders\AtmosphereSky.hlsl:103-107, 155-159, 89, 341` — ~25 high-exponent `pow()` in the per-pixel sky path.**
`pow(muSun, 1024.0f)`, `pow(muSun, 128.0f)`, `pow(muSun, 48.0f)`,
`pow(cosTheta, 1200.0f)`, `pow(cosTheta, 300.0f)`, `pow(cosTheta, 64.0f)` and
friends. A non-power-of-two / large exponent lowers to `exp2(y*log2(x))`, i.e.
two transcendental instructions per call. The sky pass covers the full screen
when the camera looks up.
Fix: use squaring chains for the integer exponents
(`x2=x*x; x4=x2*x2; x16=x4*x4; x64=x16*x16*x16*x16; ...`) and an explicit
`exp2(n*log2(x))` for the genuinely fractional ones. Net effect is roughly a
2-4x cheaper sky/glow term with identical output.

**S3-3 (P3) `src\Shaders\AtmosphereSky.hlsl:354, 410, 446-447, 474` — dynamic cloud-march bounds plus `exp()` per light step.**
The raymarch already runs at half resolution (the right call, documented at
307-312), but `stepCount` / `lightStepCount` are not compile-time constants, so
the loop cannot be unrolled, and each of the 3 light steps per view step costs
two `exp()` calls.
Fix: make the step counts `static const int` with `[unroll]`, and replace the
two `exp()` per light step with an extinction LUT sampled by optical depth.

**S3-4 (P3) `src\Shaders\PostProcess.hlsl:698-700` — chromatic aberration samples the scene three times even when `caAmount` is zero.**
`caAmount = dot(caDir, caDir) * 0.0012` is 0 at the exact centre and tiny over a
large part of the frame, where `.r` and `.b` sample the same texel as `.g`.
Fix: `if (caAmount < 1e-6f) color = SceneColor.SampleLevel(...).rgb; else { ... }`.

**S3-5 (P3) `src\Shaders\ProceduralWater.hlsl:163-178` — the water normal costs 8 simulation-state fetches per pixel.**
The finite-difference normal fetches the four edges *and* the four corners.
A 4-tap cross (central differences) halves the fetch count for a very small
change in the normal detail.

**S3-6 (P3) `src\Shaders\Terrain.hlsl:92-108` — `[loop]` over a dynamic collider count with dynamic indexing.**
`for (int i = 0; i < (int)FoliageParameters.z; ++i) FoliageColliders[i];` cannot
unroll and forces the collider array out of immediate storage. The count is 1-2
in practice, so the runtime cost is small, but the loop is the reason the wind
sway term shows up in the vertex-shader profile.
Fix: clamp the bound to a small constant (`min(count, 8)`) and sort colliders by
relevance on the CPU when filling the CB (`FoliagePhysicsCB::colliders`).

**Claims disproven (shader round).**
* `Terrain.hlsl:549-564` — the cloud-shadow march was already cut from 6 noise
  fetches per pixel to 2, with the reasoning documented in place. Verified.
* `PostProcess.hlsl:341, 422, 439, 484, 518, 527, 608` — SSAO, DoF, god rays and
  both discs all early-out for sky / low-CoC / occluded pixels before their
  sample loops. Verified.
* `PostProcess.hlsl:378-385, 447-448, 514, 586, 645` — every fixed-size loop is
  already `[unroll]`. Verified.
* `EditorApp.cpp:13243-13267` — the cloud raymarch really is half resolution and
  the resolve hides the cloud behind scene depth. Verified.

---

# Round 4 — PCG generation

Generation is not per-frame, but "Generate City Grid" / "Generate Buildings" block
the editor, so their asymptotics are in scope for the same round.

**S3-7 (P2) `src\PCG\CityRoadGridGenerator.cpp:422-427 and 580-581` — O(Lu x Lv) grid intersection enumeration.**
Every u-line is paired with every v-line. A 5 km boundary with the default 7.5 m
avenues yields ~40 x 40 = 1,600 pairs per grid build; the same work is repeated
for the lane graph (580-581).
Fix: walk the two sorted axis lists in lockstep (the interval lists are already
produced by the sweep at 373-411) instead of a full cross product.

**S3-8 (P2) `src\PCG\CityRoadGridGenerator.cpp:738-766` — O(roads x intersections) road splitting.**
For each road the generator loops every intersection to collect cut distances.
With 200 roads and 500 intersections that is 100,000 distance evaluations per
grid build, and it is quadratic in the boundary size.
Fix: bucket intersections by road index when the grid is built (or sort the
intersections by road and iterate only the matching bucket).

**S3-9 (P3) `src\PCG\CityRoadGridGenerator.cpp:576, 772, 1313` — unused locals (C4189).**
They pollute the perf build log that `tools\v22_verify.cmd` greps.

**Claims disproven (PCG round).**
* `CityRoadGridGenerator.cpp:219-256` — the earcut triangulation is guarded by
  `remaining.size() > 3` and the `candidate` loop breaks correctly; it is O(n^2)
  only for degenerate polygons, which the boundary picker does not produce.
  Verified.
* `BuildingGenerator` LOD meshes are built once per building and uploaded per LOD
  (`EditorApp.cpp:12975-12982`), not per frame. Verified.

## Round summary

| Round | Scope | Findings | Tests |
|-------|-------|----------|-------|
| 14 (perf) | `src\` + editor frame loop | 3 P1, 6 P2, 8 P3 | 119 checks |
| 2 (security) | loaders, file surface, env | 1 P2, 6 P3 | +24 checks (143 total) |
| 3 (shaders) | `src\Shaders` | 2 P2, 4 P3 | — (GPU-side, no unit test) |
| 4 (PCG) | `CityRoadGridGenerator` | 2 P2, 1 P3 | — |

Highest-value fixes, in landing order: **P1-1** (sand-LOD rebuild snap),
**P1-2** (`getenv` in the render loop), **S2-1** (drag-drop payload length),
**P1-3** (traffic O(V^2)), **S3-1** (duplicate depth gate in the composite).

---

# Round 5 — coverage sweep over the remaining `src\` modules

A pass over the modules not yet read in this review (`src\Assets`,
`src\AI\Core`, `src\Core`, `src\Audio`, `src\World\Terrain`,
`src\Gameplay`, `src\Characters`) looking for the same two classes of defect:
per-frame asymptotics and memory-safety in a loader.

**S5-1 (P2) `src\Assets\ModelImporter.cpp:55-69` — the OBJ importer under-fills `texcoords`.**
```cpp
size_t expectedNormals = mesh.indices.size() / 3 * 3;   // 3 per triangle: right
size_t expectedUVs     = mesh.indices.size() / 3 * 2;   // 2 per triangle: wrong
...
if (mesh.texcoords.size() / 2 < numTris)
    mesh.texcoords.resize(numTris * 2, Vector2{0.0f, 0.0f});
```
`indices` holds three corners per triangle, so the per-corner attribute arrays
must hold `indices.size()` entries. Normals get `numTris * 3` (correct);
texcoords get `numTris * 2`, so the third corner of every triangle reads past
the end of the vector, and the two `while` loops at 58-61 that should keep the
arrays filled compare `texcoords.size() / 2` (an already-per-UV count) against
`indices.size() / 2`, which is wrong in the other direction.
Symptom already visible in the tree: `v22r_b13_tests.cpp:104` has to bounds-guard
`best->texcoords[i]` before using it.
Fix:
```cpp
mesh.normals.resize(mesh.indices.size(), Vector3{0.0f, 1.0f, 0.0f});
mesh.texcoords.resize(mesh.indices.size(), Vector2{0.0f, 0.0f});
```
and delete the two `while` loops; drop the `expectedUVs` local.
Severity is P2 rather than P1 only because every current consumer is guarded.

**S5-2 (P1-3b) `src\AI\v22\TrafficVehicle.cpp:1186-1202` — `FindVehicle()` is a linear scan, called from the per-substep path.**
`HasReservation()` (762-770) calls `FindVehicle()`, and `UpdateVehicle()` calls
`HasReservation()` for every vehicle every substep (1074). So the O(V^2) from
P1-3 has a second, independent contributor, and the same scan also sits in
`RequestReservation()` (749) and `ReleaseReservation()`.
Fix: one `std::unordered_map<std::uint32_t, std::size_t>` id -> index built in
`Rebuild()` fixes `FindVehicle`, `FindLeader` and the reservation API together.

**S5-3 (P3) `src\Editor\EditorApp.cpp:792-809` — `ObjBuilder::End()` copies the whole stream to count newlines.**
`base += std::count(out.str().begin(), out.str().end(), '\n')` materialises the
accumulated text just to count lines. The struct is currently unused
(`BuildCrateObj` builds its own stream), so either delete it or track the line
count incrementally.

**Claims disproven (round 5).**
* `src\AI\Core\Perception.cpp:179` — `frame.stimuli.reserve(m_memory.size())`
  is a correct, once-per-frame reservation. Verified.
* `src\AI\Population\RoadNetwork.cpp:176, 261` — the `std::find` calls scan the
  per-lane successor/branch lists, which are single-digit, from setup code.
  Verified.
* `src\World\Terrain\TerrainSystem.cpp:11` — the cell vector is reserved once
  with the grid dimensions; `EditorApp.cpp:6045` resizes
  `partitionMeshes` to the cell count only when the count changes. Verified.
* `src\Audio\SoundManager.cpp:12, 37` — slot storage grows by 16 and is capped
  by the mixer slot count. Verified.
* `src\Core\Spline\SpatialSpline.cpp:149` — the event sort happens on save, not
  per frame. Verified.
* `src\AI\v22\TrafficVehicle.cpp:132-141, 180` — lane/base arrays are sized and
  sorted once in `Rebuild()`. Verified.


---

# Round 6 — verification of the cited lines

Re-read of every line number quoted above against the working tree, plus a
re-run of the test binary.

* P1-1 `EditorApp.cpp:7764-7769` (8 m snap), `7796-7804` (5 height samples per
  vertex), `7787-7853` (129x129 grid, `intervalsX = ceil(32 / 0.25) = 128`),
  `7857-7861` (retire for `kFrameCount` frames) — all confirmed, and the byte
  counts in the finding are the measured 48-byte vertex / 4-byte index strides.
* P1-2 `EditorApp.cpp:13075` (per-frame `getenv("AG3D_NO_WATER_COPY")`) and
  `10872-10873` (per-frame `getenv("AG3D_RAYTEST")`) — confirmed.
* P1-3 `TrafficVehicle.cpp:832` (O(V) leader scan), `823-830` (successor chain
  built inside the same scan), `857-869` (`IsLaneClear`), `1186-1202` +
  `762-770` + `1074` (the second O(V) contributor) — confirmed.
* S2-1 `EditorApp.cpp:10919-10921` (`static_cast<size_t>(payload->DataSize) - 1`)
  — confirmed, including that `AcceptDragDropPayload("AG3D_ASSET")` can return a
  zero-sized payload.
* S3-1 `PostProcess.hlsl:491-497` (god rays), `561-565` (sun disc), `619-623`
  (moon disc) — three textually identical 5-tap gates on the same `uv`.
* S3-2 `AtmosphereSky.hlsl:103-107` and `155-159` — the `pow()` chains quoted.
* S5-1 `ModelImporter.cpp:55-69` — the `numTris * 2` texcoord sizing confirmed,
  and `v22r_b13_tests.cpp:104` is the guard that papers over it.
* `v22r_n02_tests.exe`: rebuilt with `/W4` — **143 checks, 0 failures, 0 warnings
  from the test file**.

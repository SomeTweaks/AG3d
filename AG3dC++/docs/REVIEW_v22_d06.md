# REVIEW_v22_d06 â€” Editor audit (respawn of D06, exact dump paths honoured)

**Scope:** `src/Editor` â€” `EditorApp.cpp` (13,839 lines), `EditorApp.h`,
`Main/EditorMain.cpp` (1,724 lines), `Main/EditorMain.h`,
`Tools/ReHumanPanel.{h,cpp}` (425 lines), `Tools/WheelSlicer.{h,cpp}` (417 lines).
Cross-checked against `F:\AG3D\Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`
(the dumps are source snapshots of this tree; the editor files exist verbatim in
them â€” `EditorApp.cpp` dump2:33066-46907, `EditorMain.cpp` dump1:25705-27431,
`Tools/*` dump3:34736-35693 â€” so the disk files were used as the single source of
truth for line numbers), plus `src/Core/SceneSerializer.{h,cpp}`,
`src/Characters/ReHuman/ReHumanCharacter.{h,cpp}` and `CMakeLists.txt` for context.

**Focus of this round:** ownership/lifetime, per-frame allocations, shutdown
order, then security.

**Tests:** `AG3dC++/v22r_d06_tests.cpp` (new file, nothing existing was touched).
Headless, D3D12-free, 41 checks, **41/41 pass** with MSVC v14.51 (VS 18):

```
cl /std:c++20 /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS /Isrc ^
   v22r_d06_tests.cpp src/Core/SceneSerializer.cpp
```

Opt-in WheelSlicer contract tests: add `-DAG3D_TEST_ENABLE_WHEELSLICER`
**after** fixing F4 (the file does not compile today). The opt-in block itself
compiles clean.

---

## Summary

| # | Severity | Finding | Location |
|---|----------|---------|----------|
| F1 | P1 crash | `WaitForGpu()` null-deref inside the fatal startup path | EditorMain.cpp:523 (+ callers 1492,1509,1526,1530,1544,1559,1575) |
| F2 | P1 crash | failed `Texture2D` cached and served as valid â†’ null descriptor bound | EditorApp.cpp:4281-4285, 4305-4310, 4357-4365 |
| F3 | P1 heap-overflow write | `cityBoundaryDraggedNode` used without an upper bound | EditorApp.cpp:11171-11180 |
| F4 | P1 build blocker | `WheelSlicer.cpp` does not compile; dead mis-indexed pass; dual-meaning `chassis_indices` | WheelSlicer.cpp:157-218, 302, 314-327, 358-380 |
| F5 | P2 GPU-use-after-free | `RebuildWaterMesh()` releases in-flight VB/IB with no retirement | EditorApp.cpp:8554-8615 |
| F6 | P2 | `Resize()` ignores three creation failures â†’ stale/null post targets | EditorApp.cpp:2058-2068 |
| F7 | P2 | unbounded SRV descriptor ring, no wrap detection â†’ silent texture aliasing | EditorMain.cpp:126,217-241; EditorApp.cpp:4376-4381 |
| F8 | P2 availability | `stbi_load` runs before the 2 GB size check on save | EditorApp.cpp:5478-5487 |
| F9 | P2 availability | `LoadObjFile` has no size/vertex caps | EditorApp.cpp:623-787 |
| F10 | P3 | `Shutdown()` leaves dangling cache aliases (`treeBark*`, `grassTexture`, `proceduralTerrainTexture`) | EditorApp.cpp:1865-2056 |
| F11 | P3 | `Shutdown()` misses timestamp readback ring + 8 ReHuman PSOs | EditorApp.cpp:1865-2056, 969-976, 1394-1395 |
| F12 | P3 | use-after-move of the ReHuman panel preview, no auto-rebuild | ReHumanPanel.cpp:421-423; EditorApp.cpp:10192-10193 |
| F13 | P3 | drag-drop payload `DataSize - 1` underflow | EditorApp.cpp:10920-10921 |
| F14 | P3 | per-frame `std::getenv` in hot paths | EditorApp.cpp:13064, 10873 |
| F15 | P3 | all static geometry lives in upload heaps; ~10 MB churn per Water-tab drag frame | EditorApp.cpp:4462-4501, 8554-8615 |
| F16 | P3 | `RecomputeCamera()` runs twice per frame | EditorApp.cpp:10871, 10874 |
| F17..F24 | P4 | hardcoded dev paths, dead `WorldEditorUI`, unbounded title conversion, editor absent from CMakeLists, hand-written log decls, crash-handler I/O, unchecked ReHuman submesh indices, scene-load cache noise | see details |

Not defects (verified, do not "fix"): shutdown ordering (GPU drain â†’ editor â†’
D3D â†’ window â†’ log) is correct; `retiredTerrainMeshes` deferral works for
terrain/city/building meshes; scene serializer rejects non-finite floats and
inconsistent terrain (SceneSerializer.cpp:211-217, 265-266); `RefreshEntries`
uses the non-throwing `directory_iterator` overload.

---

## P1 â€” crash / heap corruption

### F1. `App::WaitForGpu()` dereferences a null queue/device inside the fatal path

`EditorMain.cpp:523-536`:

```cpp
void App::WaitForGpu() {
    const UINT64 value = ++fenceCounter;
    if (FAILED(queue->Signal(fence.Get(), value)))   // queue may be null
```

`fatal()` (1466-1478) unconditionally calls `g_app.WaitForGpu()` (1471) before
`g_editor.Shutdown()` / `g_app.Shutdown()`. Every early-startup failure reaches
`fatal()`: window-class registration (1492), window creation (1509),
`CreateDevice` (1526), `CreateSwapChain` (1530), ImGui Win32 init (1544), ImGui
DX12 init (1559), editor init (1575). For all of those except the ImGui/editor
ones, `queue` (and `fence`) are still null â€” `queue->Signal(...)` is a call
through a null `ComPtr`, i.e. an access violation **inside the error handler**.
The operator never sees the message box, and `editor_log.txt` never receives the
reason â€” the exact opposite of what the "every startup step is logged" design
promises (EditorMain.cpp:14-15).

**Fix:** mirror the guard `WaitForFrame()` already has (513):

```cpp
void App::WaitForGpu() {
    if (!queue || !fence)
        return;
    ...
```

### F2. Failed textures are cached and then served as valid objects

`EditorApp.cpp:4236-4395` `CreateTexture()`. On all three failure paths the
half-built object is pushed into the cache and `nullptr` is returned:

* 4281-4285 â€” `CreateCommittedResource` failed (`resource == nullptr`);
* 4305-4310 â€” upload buffer creation failed;
* 4357-4365 â€” driver footprint rejected.

`LoadTexture()` (4439-4460) and `CreateTexture()`'s own fast path (4238-4241)
then short-circuit on `find(key) != end()` and return
`found->second.get()` â€” a **non-null pointer to an invalid `Texture2D`**
(`resource == nullptr`, `uploaded == false`, `gpuHandle == {0}`). Every caller
tests only for null and treats the result as a live texture:

* `Render3D` 12038-12045: `grass = LoadTexture(grassTexturePath, 512)`; if the
  procedural fallback also failed, `grass` is the invalid cached object and
  `grassHandle` becomes a **null descriptor handle** (12083);
* `Render3D` 12829-12839: per-entity albedo cache does the same;
* `CreateProceduralTerrainTexture` (4386-4438) returns the same trap on retry.

Binding a descriptor table whose GPU VA is 0 is rejected by the D3D12 debug
layer and can remove the device on some drivers; at minimum it produces
undefined sampling. Trigger: texture allocation failure (memory pressure, a
driver refusing the mip chain).

**Fix:** on failure do **not** insert into `textureCache` (or insert `nullptr`,
which is what the `stbi_load` failure path at 4450 already does â€” the two paths
currently disagree, which is the root of the confusion). Optionally log
`key` + `error`.

### F3. `cityBoundaryDraggedNode` has no upper bound â†’ 8-byte OOB write

`EditorApp.cpp:11171-11180`:

```cpp
if (cityBoundaryDraggedNode >= 0) {
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        cityBoundaryDraggedNode = -1;
    } else if (hovered) {
        ...
        auto& node = cityBoundary[static_cast<std::size_t>(cityBoundaryDraggedNode)];
        node = {hit.x, hit.z};          // OOB write when the boundary shrank
```

The index is reset to -1 by the clear/generate buttons (6180, 10575, 10660,
10677) and on mouse-up (11173) â€” but **`LoadSceneFromPath` replaces
`cityBoundary` (5813-5814) without resetting the drag index**. Reproduce: start
dragging a boundary node (hold LMB), then load a scene whose boundary has fewer
points (the modal file dialog swallows the mouse-up), then move the cursor over
the viewport while still holding LMB. `cityBoundary` is empty or smaller and
`operator[]` writes two user-controlled floats past the buffer (into `nullptr`
when empty).

**Fix:** bounds-check at the top of the block:

```cpp
if (cityBoundaryDraggedNode >= 0) {
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
        cityBoundaryDraggedNode >= static_cast<int>(cityBoundary.size())) {
        cityBoundaryDraggedNode = -1;
    } else if (hovered) { ... }
```
and also reset `cityBoundaryDraggedNode = -1;` in `LoadSceneFromPath`
(next to 5813). The same guard style already exists for `selectedEntity`
(e.g. 10981-10984, 13605-13607) â€” this is the one place it was forgotten.

### F4. `WheelSlicer.cpp` â€” does not compile, plus a real contract bug

* **302** â€” `for (std::size_t existing : /* comment */) {` is a range-for with
  **no range expression**: `error C2134`/hard syntax error. The file cannot be
  compiled by anyone, in any configuration.
* **157-218** â€” a whole first pass classifies triangles and throws the result
  away (`best_class[4]` unused). Worse, the "mark all three vertices" loop
  (214-217) forms `int& mark = vertex_wheel[v];` for `v = 0..2` instead of the
  triangle's `i0/i1/i2`. Forming a reference past the end is UB; with two
  vertices and a degenerate triangle this is a genuine (if theoretical) OOB
  reference.
* **314-327 vs 358-380** â€” `result.chassis_indices` is filled **twice with two
  incompatible meanings**: 325 pushes `tri` (the raw triangle-start offset in
  the *caller's* index buffer), then 375-377 push remapped indices. Meanwhile
  `result.chassis_vertices` (335-354) is only assigned into the *local*
  `chassis_unique_verts` and is **never moved into the result** â€” it stays
  empty. Any consumer that indexes `chassis_vertices[...]` with
  `chassis_indices[i]` reads out of bounds (the first entries are offsets, the
  rest index an empty vector).

**Fix:** delete the dead first pass (157-218); choose ONE meaning for
`chassis_indices` (remapped, after `result.chassis_vertices =
std::move(chassis_unique_verts)`); add the missing `result.chassis_vertices`
assignment. The file is not in `CMakeLists.txt` (see F20), so today it is dead
code â€” but the moment anyone wires it in, it breaks the build and then the
consumer.
---

## P2 — serious

### F5. `RebuildWaterMesh()` releases buffers the GPU may still be reading

`EditorApp.cpp:8554-8615` rebuilds a 385x385 vertex grid (148,225 vertices ˜
7 MB) + 884,736 indices (˜3.5 MB) and writes into the member `water.mesh` via
`CreateMesh`, whose `outMesh.vertexBuffer` / `indexBuffer` **ComPtr assignment
releases the previous resources immediately**. Every other rebuild path defers
the release by two frames through `retiredTerrainMeshes`:

* terrain: 6015-6021, 8003-8008;
* city roads: 6779-6784;
* buildings: 6240-6243.

`RebuildWaterMesh()` is called from `CreateWater` (8550), `LoadSceneFromPath`
(5808) and — the dangerous one — the Water tab (10504), i.e. **every frame
while a slider is dragged**. The main loop only guarantees that the frame 2
frames ago completed (`WaitForFrame`, EditorMain.cpp:512-521), so at the moment
of release the previous frame's command list can still be executing and reading
those buffers. Debug layer: "resource still in use"; some drivers: TDR /
device-removed.

**Fix:** route it through the same retirement the terrain uses:

```cpp
if (water.mesh.indexCount > 0) {
    retiredTerrainMeshes.push_back({std::move(water.mesh), terrainRenderSerial + kFrameCount});
}
water.mesh = GpuMesh{};
if (!CreateMesh(vertices, indices, water.mesh)) { ... }
```
Also consider only touching the Y coordinate when `water.level` changes (F15).

### F6. `Resize()` ignores three creation failures

`EditorApp.cpp:2058-2068`:

```cpp
if (ready) {
    CreateDepthBuffer();                 // return value dropped
    CreatePostProcessResources();        // return value dropped
    CreateWaterSceneColorTexture();      // return value dropped
}
```

`CreatePostProcessResources` (4092-4245) *starts* by resetting
`sceneColorTexture`, all four `bloomTexture[i]`, `ldrTexture`,
`cloudColorTexture`, `cloudDepthTexture` (4108-4114) and then can fail midway.
When it does, `postProcessReady` stays `true` while the resources are null, and
the next `Render3D` binds `sceneColorSrvGpu` / `bloomSrvGpu[i]` — descriptors
that still point at destroyed resources.

**Fix:** check each result, `log` + set `postProcessReady = false` /
`cloudBufferReady = false` and surface the error through `error` + `SetStatus`
(ideally escalate to the bootstrap's fatal path, which already drains the GPU).

### F7. SRV descriptor ring has no accounting — silent aliasing after ~1024 textures

`EditorMain.cpp:126` `kSrvHeapSize = 1024`, shared by the ImGui backend
(`SrvAlloc` 217-235) and the editor (`AllocateSrv` 2141-2153;
`CreateTexture` 4376-4381). Every distinct `(path, maxDimension)` pair
permanently consumes one slot — `SrvFree` is a deliberate no-op (237-241). A
long editing session that assigns many albedo textures wraps the ring and
**overwrites a live texture's descriptor with a newer one** (or the font
atlas's). There is no high-water marker and no warning.

**Fix:** keep `srvHighWater` + a one-shot `LogError` when the cursor wraps, and
either fail the texture load or grow the heap (it is created once at start-up).

### F8. `stbi_load` runs before the 2 GB check on save

`EditorApp.cpp:5478-5487`: a scene save re-decodes every entity albedo with
`stbi_load(...)` and only *then* checks `pixelBytes <= 2 GB`. Assigning a huge
image (e.g. 46000x46000 PNG = 8.4 GB decoded) and saving the scene OOMs the
process before the guard fires.

**Fix:** `stbi_info` first and reject anything above a sane cap (16384²,
i.e. 1 GB decoded), or lower the check to the actually supported maximum.

### F9. `LoadObjFile` has no caps

`EditorApp.cpp:623-787`: no file-size, line-count or vertex-count limit. A
multi-GB OBJ exhausts memory; `static_cast<uint32_t>(vertices.size())`
(721) silently wraps above 4G vertices, corrupting the dedup indices.

**Fix:** cap vertices (e.g. 16M) and indices, and fail with
`outError = "model exceeds the editor vertex limit"`.

---

## P3 — hygiene / latent

### F10. `Shutdown()` leaves dangling cache aliases

`EditorApp.cpp:1865-2056` clears `textureCache` (1868) and `meshCache` (1869)
but only resets three of the raw cache pointers: `foliageAtlas`,
`grassBladeMaskAtlas` (1904-1905) and `whiteTexture` (2055). Still pointing into
freed `Texture2D` objects afterwards: `treeBarkAlbedo/Normal/Roughness/Height`
(1192-1195), `grassTexture` (1161), `proceduralTerrainTexture` (1163). Today
`~EditorApp` destroys `m_impl` immediately after, so nothing dereferences them —
but `Impl` is one refactor away from an instant UAF, and `Resize()`/
`Initialize()` already assume a clean state.

**Fix:** reset every cache-aliasing pointer in `Shutdown()` (a single
`= nullptr` sweep, mirroring 1904-1905).

### F11. `Shutdown()` omits the timestamp ring and the ReHuman pipelines

`timestampReadback[kRenderTimestampSlots]` / `timestampMapped[]` (1394-1395)
are persistently mapped (11858) and never unmapped or reset; the eight ReHuman
PSOs (969-976) are never reset. Both are only released when `~Impl` runs. The
same function is otherwise exhaustive about unmapping every other persistent
mapping — the omission looks accidental, not deliberate.

### F12. ReHuman panel preview is moved out and left moved-from

`ReHumanPanel.cpp:421-423` `GetReHumanCharacter()` does
`std::make_shared<ReHumanCharacter>(std::move(state.preview))`.
`EditorApp.cpp:10192-10193` calls it when "Create in scene" is pressed, but the
panel state (and its drawing) keeps living. The next frame
`DrawReHumanPanel` calls `state.preview.GetStats()` on a moved-from object.
`ReHumanCharacter`'s move constructor *does* reset `other.m_built = false`
(ReHumanCharacter.cpp:23), so it degrades to "empty stats" rather than a UAF —
but `dirty` stays `false`, so nothing rebuilds the preview and the panel shows
zeros until the user presses Rebuild.

**Fix:** `state.dirty = true;` after handing the character out (or rebuild in
place). Covered by the audit tests as a documented contract.

### F13. Drag-drop payload length underflow

`EditorApp.cpp:10920-10921`:

```cpp
const std::string path(static_cast<const char*>(payload->Data),
                       static_cast<size_t>(payload->DataSize) - 1);
```

`DataSize == 0` underflows to `SIZE_MAX` ? `std::string(ptr, SIZE_MAX)` ?
`length_error`/OOM. The "AG3D_ASSET" payload is internal and always non-empty
today, so it is latent — but it is an unchecked trust boundary on input data.

**Fix:** `if (!payload->Data) return; const std::size_t n = payload->DataSize ? payload->DataSize - 1 : 0;`
(asserted by `TestDragDropPayloadGuard` in the test file).

### F14. Per-frame `std::getenv`

`EditorApp.cpp:13064` (`useWaterSceneColor`, every `Render3D`) and 10873
(`AG3D_RAYTEST`, every `DrawScenePanel`). `std::getenv` linear-scans and takes
the CRT environment lock; `EditorMain.cpp:1602-1603` already documents the right
pattern (parse once at startup). Hoist both into `Impl` members in
`Initialize`.

### F15. Upload-heap residency + per-drag-frame churn

`CreateMesh` (4462-4501) and `CreateReHumanMesh` (4504-4558) create the
vertex/index buffers in `D3D12_HEAP_TYPE_UPLOAD` (1668) and never copy to
`DEFAULT`. All scene geometry — terrain cells, grass, trees, roads, the
148k-vertex water mesh, every model — stays in write-combined system memory for
the process lifetime: slower vertex fetches, wasted PCIe bandwidth, pinned RAM.
Compounding F5, the water rebuild re-uploads ~10 MB per drag frame.

**Fix:** staging ? `CopyResource` into a `DEFAULT` heap buffer for static
geometry (the textures already do the right thing at 4339-4374); skip the rebuild
when only `water.level` changed.

### F16. `RecomputeCamera()` twice per frame

`EditorApp.cpp:10871` and 10874 call it either side of `HandleViewport`, which
also calls it internally at 11134. `RecomputeCamera` rebuilds view/proj/invVP
matrices; the first call's result is overwritten. Keep one call before and rely
on the internal one after input handling.

---

## P4 — cleanup

* **F17** Hardcoded absolute developer paths: `EditorMain.cpp:61-63`
  (`F:/AG3D/Release` log + `CreateDirectoryA`), 1413 (`editor_crash.txt`);
  `EditorApp.cpp:101` (`kAssetRoot = "F:/AG3D/assets"`), 1755-1763
  (`editor_diag.txt`), 1650 (shader fallback). Derive from the module path (the
  pattern already exists in `ShaderDirectory()`, 1634-1647) with env overrides.
* **F18** Dead second editor UI: `EditorMain.cpp:1004-1297` (`WorldEditorUI`,
  `g_ui` at 1299) duplicates the outliner/inspector/viewport and is never drawn
  — `WinMain` only calls `g_editor.Draw`. ~290 lines of dead code.
* **F19** `EditorMain.cpp:1498-1501`: `MultiByteToWideChar(..., windowTitle, len)`
  passes the exact required length with no clamp; safe only because the build
  string is ~40 characters. Clamp to `sizeof(windowTitle)/sizeof(windowTitle[0])`.
* **F20** The editor is not in `CMakeLists.txt` (engine sources end at 296; test
  executables start at 307; no `src/Editor/**` anywhere) and no tracked script
  references it (`build_all.py`, `tools/*.py` only mention the shader list and
  the log path). Whatever project file builds the editor is outside the repo, so
  none of these fixes can be CI-verified today. `WheelSlicer.cpp` is referenced
  by nothing at all — see F4.
* **F21** `EditorApp.cpp:6-12` hand-declares `ag3d::Log/LogFlush/LogError/
  SetLogVerbose/LogVerboseEnabled` instead of sharing a header with
  `EditorMain.cpp` (57-120). Any signature drift is silent UB at the call site.
  Add a small `EditorLog.h`.
* **F22** `EditorMain.cpp:1425` ignores the `AddVectoredExceptionHandler` result,
  and the crash handler writes `std::ofstream` (1413) **while handling
  `STATUS_HEAP_CORRUPTION`** — allocating inside a corrupted heap can fault or
  deadlock. Keep it, but make the write as allocation-free as possible (fixed
  buffer + `WriteFile`).
* **F23** `BuildReHumanGpuMeshes` (4571-4582) indexes `mesh.vertices[idx]` from
  the character's own indices without a bound check. Engine-generated data makes
  it safe today; a defensive `idx < mesh.vertices.size()` costs nothing.
* **F24** `LoadSceneFromPath` leaves partially populated `meshCache` /
  `textureCache` entries behind when an entity fails to load (5602-5654).
  Harmless (caches are keyed), but it should either validate everything up front
  or roll back. Related: `terrain.heights` / `splatmap` sizes are *already*
  guaranteed consistent by the serializer (SceneSerializer.cpp:211-217, 265-266)
  and non-finite floats are rejected on both sides — the editor's 5533-5539
  resolution/size guard is the load-bearing check (proved by
  `TestSerializerAcceptsUnboundedResolution`).

---

## Shutdown-order review

`WinMain` exit path (EditorMain.cpp:1705-1723): `WaitForGpu()` ? `g_editor.Shutdown()`
? `g_app.Shutdown()` ? `DestroyWindow` ? `UnregisterClassW` ? `LogClose`. This
is the correct order: the GPU is drained before the editor unmaps its
persistent upload heaps and releases PSOs/resources; ImGui's DX12 backend is
shut down before the device/queue go away. `EditorApp::Impl::Shutdown`
umaps every persistent mapping (`heightUpload`, `cloudNoiseUpload`,
`paintUpload`, `terrainPaintUpload`, the four per-frame CB rings, the sand
particle buffers) and resets all PSOs — with the F11 exceptions. The `fatal()`
lambda replicates the same order, and is exactly where F1 breaks it. Global
destruction order (`g_ui`, `g_editor`, `g_app` — reverse of construction) is
benign because `Shutdown()` already released everything meaningful.

## Per-frame allocation review

* `Draw()` / `Render3D()` reuse their scratch containers (`overlayLines`,
  `overlayVisibleNodes`, `visibleBuildingsScratch`, `sandParticleDrawVertices`,
  `sandDustDrawParticles`) — good.
* Remaining per-frame allocations: the `LoadTexture` cache-key string
  (12040), the `std::sort` of the reused dust-pointer vector (13173), and the
  two `std::getenv` calls (F14).
* Terrain/grass/tree rebuilds are budgeted per frame (8 terrain / 2 grass /
  4 tree cells, 7892-7894) and amortized by snap grids.
* Worst offenders are outside the steady state: the sand-LOD patch (129x129
  with 5 height samples per vertex) whenever the camera crosses an 8 m snap
  (7755-7858), and the ~10 MB water rebuild per Water-tab drag frame (F5/F15).

## Security review

Untrusted inputs are limited to (a) `.AGSC`/`.AGPAK` files chosen through the
common dialog, (b) model files (OBJ/glTF/FBX/STL) via `LoadObjFile` /
`ModelImporter`, (c) image files via bundled stb_image, (d) environment
variables (`AG3D_SHADER_DIR`, `AG3D_SCREENSHOT`, `AG3D_SCREENSHOT_FRAME`,
`AG3D_QUIT_AFTER`, `AG3D_DEMO_CITY`, `AG3D_NO_POST`, `AG3D_NO_WATER_COPY`,
`AG3D_RAYTEST`).

* **AGSC/AGPAK** — the serializer is properly hardened: magic + version,
  2 GB file cap, per-section count caps (`kMaxEntities` 100000,
  `kMaxBuildings` 200000, ...), 1 MB string cap, finite-float enforcement on
  write *and* read (SceneSerializer.cpp:52-57, 103-108). The editor adds terrain
  resolution/size bounds (EditorApp.cpp:5533-5539) and rejects AGPAK references
  that are absolute or carry a directory component (5543-5548). Only gap found:
  `fs::path("..").filename() == ".."`, so a bare `".."` passes the name check —
  harmless because `LoadAssetPackage` then fails to open a directory (there is
  no test that would catch a regression, so one is included in the test file).
* **Models/textures** — no crash-level parsing bugs found in the editor paths;
  the residual issues are availability (F8, F9).
* **Environment** — dev-harness only; `AG3D_SCREENSHOT` writes an arbitrary path
  (acceptable for a debug hook, should be compiled out of release).
* **WheelSlicer** — no injection surface (the vehicle name is a plain string),
  but the dead code (F4) must go before anyone re-enables it.

## Coverage / exhaustion

Read line-by-line: `EditorApp.cpp` 1-2081, 2332-2521, 3246-4427, 4236-4775,
4772-4971, 5024-6023, 6006-6024, 6767-6826, 7745-8314, 8345-8544, 8527-8761,
8904-9173, 9357-9578, 9549-9878, 10813-11270, 11045-11251, 11201-11270,
11806-11944, 11945-12564, 12565-13184, 13185-13839; `EditorMain.cpp` in full;
`ReHumanPanel.cpp`/`.h` in full; `WheelSlicer.cpp`/`.h` in full;
`EditorWorkspace.h` reviewed via the dump listing (same content class as the
Tools headers). Reviewed by targeted grep rather than full read:
`CreatePipelines` (2552-3256 — PSO/blob plumbing, no ownership surface),
`ProcessPaintTexture` tail (2522-2552), the city-generation block
(6175-7745), `CreateMaterialContainerVisuals`/`SpawnTestScoopBucket`
(8762-8904), the inspector/water/city UI tabs (10200-10810),
`HandleViewport` remainder (11270-11439), the content browser (11442-11627).
Dumps: all three file indexes were extracted and the editor sections cross-read
against disk (identical content); the dumps' remaining volume (imgui,
imstb_*, stb, docs, tests) is out of the editor's edit scope and was not
re-read line-by-line in this round — the earlier audit documents
(`docs/AUDIT_v22.md`, `docs/REVIEW_v22_a10.md`, `REVIEW_v22_b06.md`,
`REVIEW_v22_c28.md`, all present in the dumps) corroborate F4, F12 and the
dead-code items.

Rounds run: (1) full editor pass — ownership/lifetime/per-frame/shutdown;
(2) security pass (this document's security section);
(3) targeted re-verification of every claim against source lines, tests
compiled and executed, WheelSlicer opt-in block compile-checked. No further
findings surfaced in round 3.

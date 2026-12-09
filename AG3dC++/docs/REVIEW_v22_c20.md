# AG3D v22 — EDITOR round 2 (c20) audit

**Scope:** `src/Editor/**` (EditorApp.cpp 12 978 lines, EditorMain.cpp 1 511 lines,
Tools/*, EditorWorkspace.h) + the editor-facing surface of the scene/asset
serializers + a round-2 security pass on the editor attack surface.
**Companion test suite:** `AG3dC++/v22r_c20_tests.cpp` (builds clean with
`g++ -std=c++20 -O2 -Wall -Wextra`, 178 checks, 3 failures — all three are
marked `KNOWN DEFECT` and are the regression guards for C20-01 / C20-09).
**Dumps:** `Release/dumps/dump1..3.txt` were indexed in full (`===== FILE:`
sections, 174 files) and used for cross-checking. The dump copy of
`src/Editor/EditorApp.cpp` is **older than disk** (16 lines: the timestamp
readback-unmap block in `Shutdown()` is missing from dump2), so every finding
below was verified against the working tree, not the dumps.

## 0. Write-target note

This round requested the report at `docs/REVIEW_v22_c20.md` and the tests at
`v22r_c20_tests.cpp`; both were created as asked. `docs/AUDIT_v22.md` was **not**
touched (it is being appended to by concurrent sessions). No source file was
modified.

## 1. Findings summary

| # | Severity | Location | One-line |
|---|---|---|---|
| C20-01 | HIGH | EditorApp.cpp:4247-4395 (CreateTexture) | Failed texture creations stay in `textureCache`; a retry returns a `Texture2D*` with `resource == nullptr` |
| C20-02 | HIGH | EditorApp.cpp:2152-2163, 4376-4381; EditorMain.cpp:126,401,1568 | SRV descriptors are handed out by a non-freeing circular cursor over a 1 024-entry shader-visible heap: after 1 024 allocations new SRVs overwrite live ones |
| C20-03 | HIGH | EditorApp.cpp:2343-2345 + 2417-2488 | Terrain-paint texture creation is gated inside the *water* paint path: without water the terrain paint is never uploaded and `RunSandSimulation` errors every frame |
| C20-04 | MED-HIGH | EditorApp.cpp:1172, 1873 | `Shutdown()` releases the persistently mapped line buffer without `Unmap()` |
| C20-05 | MED (security) | EditorApp.cpp:5572-5581 + 5428-5457 | A crafted `.agsc` can reference any local file; `SaveSceneToPath` then packages it byte-for-byte into the `.AGPAK` |
| C20-06 | MED | EditorMain.cpp:694-729, 834-905 | Screenshot capture reuses a stale placed footprint after a window resize |
| C20-07 | MED | EditorApp.cpp:5426-5522 | No cap on packaged-asset count / total package budget (2 GiB per asset, unbounded count) |
| C20-08 | MED | EditorApp.cpp:4586-4593 | `BuildReHumanGpuMeshes` indexes `mesh.indices`/`mesh.vertices` with no bounds validation |
| C20-09 | MED | EditorApp.cpp:5142, 5739 vs 12039-12045 | `terrain = Terrain{}` resets the revision but not `heightRevisionValid`/`heightTerrainRevision` |
| C20-10 | LOW | EditorApp.cpp:127-130 | `smoothstep(e0 == e1, x)` → `0/0` = NaN |
| C20-11 | LOW | EditorApp.cpp:505-542 | `WriteBmp` reads `rgb` for `width*height*3` bytes with no size contract |
| C20-12 | LOW | EditorApp.cpp:5544-5550, 5822, 5941 | Scene load does not re-range-check `cityDistrictType` / lot `districtType` (only the UI clamps, 10597) |
| C20-13 | LOW | EditorApp.cpp:101, 1650, 1755/1761 | Hardcoded absolute dev paths (asset root, shader dir fallback, diag file) |
| C20-14 | LOW | EditorApp.cpp:3432 | `textureCache["__white"]` (map `operator[]`) inserts a null entry on the error path |
| C20-15 | INFO | EditorApp.cpp:2069-2079, 1904-1905 | `Resize()` ignores bool results; `Shutdown()` leaves dangling non-owning texture aliases |
| C20-16 | INFO | EditorApp.cpp:757-762, 493, 623 | Comments promise averaged normals (code assigns +Y); `WriteFileIfMissing`/`LoadObjFile` are not `static` |

## 2. Findings (detail)

### C20-01 — HIGH — `CreateTexture()` poisons the texture cache with broken entries
`src/Editor/EditorApp.cpp:4283`, `:4308`, `:4363` → read with `:4249-4251`.
On every failure path the half-built `Texture2D` (`resource == nullptr`,
`error` set) is inserted into `textureCache` **before** returning `nullptr`:

```cpp
texture->error = "texture creation failed";
textureCache.emplace(key, std::move(texture));   // resource is null
return nullptr;
```

The next `CreateTexture(key)` / `LoadTexture(path, max)` short-circuits on the
key and hands back `found->second.get()` — a non-null pointer to a texture with
no GPU resource. Callers only test the pointer (`CreateWhiteTexture`,
`:3428`; `LoadTexture`, `:4716`; `Render3D`'s albedo lookup, `:12051`), so a
failed upload becomes a null-SRV bind (driver-undefined behaviour / black
textures) or a null `ComPtr` dereference.
**Fix:** do not insert on failure — `textureCache.emplace` only on the success
path (or store `shared_ptr<Texture2D>` and have every consumer check
`->resource`). Regression: `v22r_c20_tests.cpp` C20-T03.

### C20-02 — HIGH — descriptor heap is a circular cursor with no free list
`src/Editor/EditorApp.cpp:2152-2163` (`AllocateSrv`), `:4376-4381`
(`CreateTexture` re-implements the same arithmetic inline):

```cpp
const UINT index = (*gpu.srvCursor) % gpu.srvCapacity;
(*gpu.srvCursor) = (*gpu.srvCursor + 1) % gpu.srvCapacity;
```

The pool is a **shader-visible** heap of `kSrvHeapSize = 1024` descriptors
(`src/Editor/Main/EditorMain.cpp:126`, `:401`, `:1568`) and nothing is ever
returned. Permanent consumers include the depth SRV, shadow SRV, cloud-noise
3D texture, the two simulation state pairs, scene colour, four bloom levels,
LDR target, both cloud targets, white 1×1, foliage atlas, grass mask,
procedural terrain albedo, three bark maps, `grass.bmp` **and one descriptor
per `LoadTexture(key)` — i.e. one per unique albedo path**. After the 1 025-th
allocation the cursor wraps and new SRVs overwrite descriptors that are still
bound: textures silently alias each other (no error, no validation layer
complaint). A note at `:4171-4175` acknowledges the pool is a
"shared round-robin pool" and only guards "allocate once per target" for the
post chain — which does not stop texture aliasing.
Compounding detail: descriptor slot 0 is the **depth SRV** (`CreateDepthBuffer`
runs before `CreateShadowResources` in `Initialize`), and `Render3D` uses
`gpu.srvHeap->GetGPUDescriptorHandleForHeapStart()` as its "white" fallback
(`:12191-12193`) — so a missing texture is replaced by the *depth buffer*, not
by a neutral white 1×1.
**Fix:** real suballocator with a free list, plus a dedicated always-white
descriptor reserved at init; assert (fail loudly) when the pool is exhausted
instead of wrapping. Regression: C20-T02.

### C20-03 — HIGH — terrain paint is gated behind water existing
`src/Editor/EditorApp.cpp:2343-2345` (`UpdatePaintTexture`) early-returns
`false` when `!water.exists`; the *terrain* paint texture creation block lives
**inside** that function at `:2417-2488`, and the terrain paint upload at
`:2509-2525`. With no water in the scene the terrain paint texture is never
created while `terrain.paint` is fully painted: `terrainPaintSrvGpu` stays
null, and `RunSandSimulation` (`:3932-3939`) bails with
`error = "sand simulation resources are unavailable"` **every frame** (console
spam + permanently dead sand simulation). Terrain splat painting is therefore
silently non-functional in any waterless scene.
**Fix:** move the terrain-paint creation/upload into
`UpdateTerrainPaintTexture()` (which exists and is called separately at
`:12063`) so the two paint systems are independent.

### C20-04 — MED-HIGH — line buffer is released while still mapped
`src/Editor/EditorApp.cpp:1171-1174` (`lineBuffer` is persistently mapped by
`CreateLineBuffer`, `:3366-3383`) and `:1873` (`lineBuffer.Reset()` in
`Shutdown()`). Every other persistently mapped upload resource is unmapped
first (`:1912-1919`, `:2005-2020`, `:2033-2040`, `:2043-2054`), and the code
even documents the class of bug at `:2055-2057` ("destroying a mapped resource
is the same destroyed-while-mapped UB class as the old whiteTexture
double-free") — but `lineMapped` is never unmapped.
**Fix:** `if (lineBuffer && lineMapped) { lineBuffer->Unmap(0,nullptr); lineMapped = nullptr; }`
before the `Reset()`, and reset `lineCapacity`/`lineView`.

### C20-05 — MED (security) — arbitrary local file exfiltration through a crafted scene
`src/Editor/EditorApp.cpp:5572-5581` (`resolveAsset`):
```cpp
if (assetPath.empty() || fs::exists(fs::path(assetPath)))
    return true;
```
Any reference that already exists on disk is accepted verbatim — including
absolute paths outside the project (`C:\Users\me\id_rsa`). `SaveSceneToPath`
(`:5428-5457`) then opens every referenced asset and copies its bytes into
`assets`, which `SaveAssetPackage` writes into the `.AGPAK` next to the scene.
So: open a hostile `.agsc` → Save As → arbitrary local file disclosure. The
`.AGPAK` *archive name* is validated (`:5553-5559`, no absolute/traversal), the
*asset paths inside it* are not.
**Fix:** reject absolute paths and `..` for `sourcePath`/`albedoPath`; confine
resolved assets to the project asset root; on save, refuse to package anything
outside the asset root. Regression: C20-T05.

### C20-06 — MED — screenshot capture uses a stale placed footprint after resize
`src/Editor/Main/EditorMain.cpp:694-729`: `screenshotFootprint`,
`screenshotBytes` and `screenshotReadback` are derived **only** when the
readback buffer is first created (`if (!screenshotReadback)`); the `else`
branch just re-arms `screenshotPending`. `backDesc` is re-read every frame
(`:695-696`) but only used on the first creation. After a window resize the
copy at `:740-748` uses the cached (smaller) footprint on the current (larger)
back buffer — `CopyTextureRegion` with a footprint that no longer covers the
source (D3D12 debug-layer error, device-removed in release) and a readback heap
that can be over-run.
(The earlier "RowPitch mismatch" finding is **fixed**: `SaveScreenshot`
(`:834-905`) reads with `rowPitch` and writes with `bmpRowPitch` row by row.)
**Fix:** recompute the footprint (and reallocate the readback buffer) whenever
the back-buffer `GetDesc()` differs from the cached one. Regression: C20-T08.

### C20-07 — MED — asset packaging has no count or total budget
`src/Editor/EditorApp.cpp:5426-5522`: every entity contributes a raw-file entry
(source + albedo) **plus** a `meshbin:` entry **plus** up to two `rawtexture:`
entries, all held in RAM (the mesh path additionally duplicates the whole
vertex/index buffer in `meshBuffers`). Only a 2 GiB *per-asset* cap exists; no
cap on asset count and none on total package size. A scene with many entities
referencing large files is an OOM/DoS by design.
**Fix:** total-package budget (e.g. 512 MiB), asset-count cap, and stream the
package instead of holding every `entry.data` at once.

### C20-08 — MED — ReHuman submesh extraction is unvalidated
`src/Editor/EditorApp.cpp:4586-4593`:
```cpp
for (std::uint32_t i = 0; i < submesh.indexCount; ++i) {
    const std::uint32_t idx = mesh.indices[submesh.indexStart + i];
    subVerts.push_back(mesh.vertices[idx]);
```
Neither `submesh.indexStart + i < mesh.indices.size()` nor
`idx < mesh.vertices.size()` is checked. A corrupt/inconsistent `.rehuman`
asset (or a future change to the mesh contract) turns into an out-of-bounds
read on two vectors. Also note `subVerts.reserve(submesh.indexCount / 3 * 3)`
is a no-op-looking expression.
**Fix:** validate the range once per submesh and fail the build path cleanly.

### C20-09 — MED — height texture revision survives a scene reset
`src/Editor/EditorApp.cpp:12039-12045` only re-uploads the height texture when
`!heightRevisionValid || heightTerrainRevision != terrain.revision`.
`NewScene()` (`:5142`) and `LoadSceneFromPath()` (`:5739`) do
`terrain = Terrain{}`, which resets `terrain.revision` to 0, but
`heightRevisionValid`/`heightTerrainRevision` keep their old values — so a
fresh/reloaded scene that lands on revision 0 (or on the same revision as the
cached one) skips the upload and the water shader keeps sampling the *previous*
landscape's heights.
**Fix:** reset `heightRevisionValid = false; heightTerrainRevision = 0;`
wherever `terrain` is replaced wholesale. Regression: C20-T09.

### C20-10 — LOW — `smoothstep` divides by a zero delta
`src/Editor/EditorApp.cpp:127-130`. The file already contains a guarded twin
(`SmoothStep`, `:613-618`); the unguarded inline copy is used by the
time-of-day controller, where a degenerate edge pair yields NaN sun/fog
colours. Regression: C20-T01.

### C20-11 — LOW — `WriteBmp` has no source-size contract
`src/Editor/EditorApp.cpp:505-542` indexes `rgb` for `width*height*3` bytes
(`:531`) with no check against `rgb.size()`; `rowSize`/`fileSize` are `int`
arithmetic (overflow for very large images). Regression: C20-T04.

### C20-12 — LOW — scene load does not range-check district/style enums
`src/Editor/EditorApp.cpp:5822` (`cityDistrictType = static_cast<int>(document.cityDistrictType)`)
and `:5941` (`lot.district = static_cast<CityDistrictType>(saved.districtType)`)
trust 32-bit values from the file; the UI clamps only the interactive value
(`:10597`). Roads are clamped at `:5842-5844`/`:5952-5954`, buildings at
`:5982` — the two district fields are the inconsistent ones.
Also `:5544-5550`: the `resolution > 0 && (...)` shape skips the width/depth
bounds check when `resolution == 0`.

### C20-13 — LOW — hardcoded absolute development paths
`kAssetRoot` (`:101`), the `ShaderDirectory()` source-tree fallback
(`:1650`, `"F:/AG3D/AG3dC++/src/Shaders/"`) and the `editor_diag.txt`
diagnostics (`:1755`, `:1761`). The editor cannot start on another machine or
in CI without those exact paths.

### C20-14 — LOW — `operator[]` on the texture cache error path
`src/Editor/EditorApp.cpp:3432` evaluates `textureCache["__white"]` on a key
that is not present, inserting a null `unique_ptr` into the map (guarded by the
`&&`, so no UB, but the map is polluted and subsequent lookups see a null).

### C20-15 — INFO
`Resize()` (`:2069-2079`) ignores the bool results of
`CreateDepthBuffer`/`CreatePostProcessResources`/`CreateWaterSceneColorTexture`.
`Shutdown()` nulls only two of the seven non-owning texture aliases
(`:1904-1905`), leaving `treeBark*`, `grassTexture`,
`proceduralTerrainTexture` dangling after `textureCache.clear()` (`:1868`).

### C20-16 — INFO
`LoadObjFile` (`:757-762`) claims "any zero normal gets the averaged face
normal" but assigns `(0,1,0)` to every zero-length normal. `WriteFileIfMissing`
(`:493`) and `LoadObjFile` (`:623`) are non-static free functions inside
`ag3d::editor` (external linkage / ODR surface).

## 3. Round-2 security summary (editor surface)

| Class | Finding |
|---|---|
| Arbitrary local file read / exfiltration | C20-05 |
| Resource exhaustion (OOM/DoS) | C20-07, and the unbounded `reserve` at `:5823` (`cityBoundary.reserve` from a file-driven count) |
| Out-of-bounds read | C20-08, C20-11 |
| GPU-side memory unsafety | C20-02 (descriptor aliasing), C20-04 (destroyed-while-mapped), C20-06 (readback over-run) |
| Unvalidated enums from file | C20-12 |
| Trust boundary recap: `.agsc` → `SceneDocument` (`SceneSerializer.cpp`) → `LoadSceneFromPath`. The serializer itself is now well guarded for the sections I re-checked: heightmap/splatmap counts are tied to `resolution*resolution` (`SceneSerializer.cpp:411-429`), `cityBoundary` is capped at 4096 (`:543`), entity/road/lot/building/spline counts go through `ValidCount` (`:472,500,515,578,589,618,635`) and the 2 GiB file cap is still generous but integer-safe (`:16,156`). Carried forward from the original audit and **still open**: `kMaxFileBytes = 2 GiB` allows a 2 GiB `std::vector` allocation from a hostile file, there is no per-section *total* element budget, and `ProjectSerializer.cpp` still validates every collection with the `count > size / N` heuristic in 32-bit arithmetic (`:109,140,178,189,218,252,284,314,343,372`) — a 4 GiB `.agproj` yields `count = 153 092 097` for a 28-byte element. Regression: C20-T06/T07. |

## 4. Verified-correct (do not regress)

- `SampleTerrainHeight` (`:8356-8387`) validates `heights.size() == res*res`
  and clamps both axes — the OOB path a mismatched heightmap would take is
  closed.
- `SceneSerializer` heightmap/splatmap/water-paint/cityBoundary count checks
  (see above) are present on disk.
- `EditorMain.cpp` `SaveScreenshot` row-pitch conversion (`:834-905`) is
  correct (source `rowPitch`, destination `bmpRowPitch`, top-down flip) and the
  readback heap is sized from `GetCopyableFootprints` total bytes.
- `CreateTexture`'s upload loop re-checks `rowPitch >= rowBytes` and
  `mipEnd <= uploadSize` before every `memcpy` (`:4350-4372`) — the footprint
  overrun class is defended there.
- The `whiteTexture` double-free reported in the original audit is fixed:
  it is a non-owning alias (`:1185-1187`), `Shutdown()` clears `textureCache`
  before releasing anything that could observe it (`:1865-1868`).
- `AllocateSrv` depth-SRV "allocate once" guard (`:3311`),
  `CreatePostProcessResources` target reuse (`:4175-4181`), and the
  `heightTerrainRevision` upload-skip logic are all correct in isolation;
  their problem is the shared mutable cursor underneath them.

## 5. Test plan (`v22r_c20_tests.cpp`, 178 checks)

| Test | Guards |
|---|---|
| C20-T01 | C20-10 smoothstep degenerate edge |
| C20-T02 | C20-02 ring allocator wrap + free-list alternative |
| C20-T03 | C20-01 texture-cache poisoning (KNOWN DEFECT) |
| C20-T04 | C20-11 WriteBmp size contract |
| C20-T05 | C20-05 asset-path confinement |
| C20-T06 | ProjectSerializer count heuristic (64-bit + element cap) |
| C20-T07 | SceneSerializer heightmap/resolution coupling |
| C20-T08 | C20-06 screenshot footprint/resize invariant |
| C20-T09 | C20-09 height revision invalidation (KNOWN DEFECT) |
| C20-T10 | ObjectCB / root-signature size contract |

```
g++ -std=c++20 -O2 -Wall -Wextra v22r_c20_tests.cpp -o v22r_c20_tests
v22r_c20_tests
KNOWN DEFECT (fix required): C20-T03 a failed creation must not leave a cache entry
KNOWN DEFECT (fix required): C20-T03 a retry must return the cached null-resource texture
KNOWN DEFECT (fix required): C20-T09 a reloaded scene must invalidate the cached height revision

v22r_c20: 178 checks, 3 failures
```

## 6. Recommended fix order

1. C20-01 (one-line: stop caching failures) + C20-03 (hoist the terrain-paint
   block out of the water path) — both are small and unblock visibly broken
   behaviour.
2. C20-02 descriptor suballocator + reserved white descriptor — the only
   finding that can corrupt the frame without any error signal.
3. C20-04 line-buffer unmap, C20-09 height revision reset.
4. C20-05 asset-path confinement, C20-06 screenshot footprint refresh,
   C20-07 packaging budget.
5. C20-08 bounds checks, C20-10..C20-14 hygiene.

## 7. Coverage (what was and was not read)

- `src/Editor/EditorApp.cpp` read line-by-line for L1–6014 (46%: includes,
  data model, OBJ loader, asset library, all init/shutdown/resource creation,
  CreateTexture/LoadTexture/CreateMesh, NewScene, GenerateTerrain,
  SaveSceneToPath, LoadSceneToPath) plus L8356–8415 (SampleTerrainHeight,
  WaterSurfaceExposedAt) and L11956–12260 (Render3D: revision tracking,
  per-frame constant setup, fallback handles, shadow pass). The remaining
  ranges (L6015–8355 terrain/foliage/city/building GPU rebuild, L8416–11955
  UI panels and input handling, L12261–12978 rest of Render3D + the public
  API) were covered by a complete function index and targeted greps only —
  they are **not** line-audited in this round.
- `src/Editor/Main/EditorMain.cpp`: targeted reads/greps (SRV heap size,
  screenshot capture/present path, WndProc message set). Not line-audited.
- `src/Editor/Tools/{WheelSlicer,ReHumanPanel}.cpp/.h`, `EditorWorkspace.h`:
  not read in this round.
- Dumps: complete `===== FILE:` indexes for dump1 (64 files), dump2 (80),
  dump3 (141); the Editor and serializer sections were verified against disk
  (EditorApp.cpp in dump2 is 16 lines *older* than disk). The vendored
  imgui/stb_image sections (~60k lines across the three dumps) were treated as
  third-party code and not audited line-by-line.

**End of report.**

---

# ROUND 3 (c20) — viewport input & city-boundary interaction

Read line-by-line: `EditorApp.cpp:11057-11315` (`HandleViewport`),
`:13647-13685` (boundary overlay builder), plus the `ClearCityGrid` body and
every `cityBoundaryDraggedNode` reference (`Select-String` map at
`:1235, 6180, 10575, 10660, 10677, 11171-11248, 13670-13680`).

### C20-17 — HIGH — `cityBoundaryDraggedNode` is not invalidated when the boundary is cleared → OOB write (and an OOB read twin)
`src/Editor/EditorApp.cpp:11171-11184`:
```cpp
if (cityBoundaryDraggedNode >= 0) {
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        cityBoundaryDraggedNode = -1;
    } else if (hovered) {
        ...
        auto& node = cityBoundary[static_cast<std::size_t>(cityBoundaryDraggedNode)];
        node = {hit.x, hit.z};          // OOB WRITE
```
`ClearCityGrid` clears `cityBoundary` (and it is reached from `NewScene`,
`GenerateTerrain`, `GenerateCityGrid`, `LoadSceneFromPath:5738` and the UI
clear button) but never resets `cityBoundaryDraggedNode`; only the UI handlers
(`:10575, 10660, 10677, 6180`) do. Repro: press and hold the left mouse button
on a boundary node → trigger New Scene / regenerate terrain / load a scene
(without releasing the button) → the next hovered frame writes through a
`cityBoundary[idx]` reference into a zero-capacity vector.
Twin OOB **read** at `:13670-13677`: the overlay builder pushes
`cityBoundaryDraggedNode` into `visibleNodes` and then does `cityBoundary[i]`
with no `i < cityBoundary.size()` check.
**Fix:** `if (cityBoundaryDraggedNode >= static_cast<int>(cityBoundary.size())) cityBoundaryDraggedNode = -1;` at both sites (or reset it inside `ClearCityGrid`, which is the single choke point), plus index checks before use.

### Verified-pass in this range
- The overlay block is guarded by `if (!cityBoundary.empty())` (`:13647`), so
  `cityBoundary.size() - 1` at `:13651/13668` cannot underflow and
  `visibleNodes.back()` is always valid.
- Both authoring paths respect the 512-node cap (`roadDraft` at `:11163`,
  `cityBoundary` at `:11221`) and surface a status message instead of failing
  silently.
- `projectBoundaryNode` (`:11136-11154`) rejects `w <= 1e-4` and
  `ndcZ` outside `[0,1]`, so no NaN/Inf screen coordinates are emitted.
- Camera input clamps pitch (`:11175`) and the per-frame step
  (`std::clamp(deltaSeconds, 0, 0.1)`, `:11079`).
- `ActivateContentEntry` (`:11638+`) only navigates directories, spawns models
  and assigns albedo paths; it never launches a shell/external handler, so a
  double-clicked asset cannot execute anything.

## Final tally (rounds 1-3)

17 findings: 0 critical, 5 high (C20-01, C20-02, C20-03, C20-04, C20-17),
6 medium (C20-05…C20-09 + C20-04 counted above), 6 low/info. Tests:
`v22r_c20_tests.cpp`, 178 checks, 3 `KNOWN DEFECT` regression guards.
Remaining unaudited editor surface (documented as a gap in §7): the terrain /
foliage / city / building GPU-rebuild block (`EditorApp.cpp:6015-8355`), the
UI panel bodies (`:8416-11955` minus the input handler), the tail of
`Render3D` (`:12261-12978`), `EditorMain.cpp` below the targeted reads, and
`src/Editor/Tools/*` + `EditorWorkspace.h`.

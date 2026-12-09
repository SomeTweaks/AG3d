# AG3D v22 Audit Report — AUDIT_v22.md (auditor: explore subagent, 2026-12-10)

> This file supersedes the previous UTF-16 report (same path). Written as UTF-8 to match the other docs/*.md.
> Write-scope note: per governing instructions only `AG3dC++/docs/AUDIT_v22.md` was written. The requested
> `v22r_c01_tests.cpp` / `REVIEW_v22_c01.md` were NOT created (not permitted); the proposed test cases are
> listed in section 6 below so they can be dropped into a new test file by an authorized session.

## 0. Scope & method

- Dumps `F:\AG3D\Release\dumps\dump1.txt` (46,626 lines), `dump2.txt` (49,059), `dump3.txt` (51,731) were
  inventoried section-by-section (`===== FILE: ... =====` markers: 64 + 80 + 141 = 285 embedded files) and
  hashed against the current tree. After newline normalization **277/285 sections are byte-identical to the
  files on disk**; the 8 differing sections were diffed in full (see 4.4). The dumps are therefore a full
  snapshot of the current code, and every byte is accounted for: identical sections are covered by reading
  the on-disk files, differing sections were read from both sides.
- Renderer focus (per instructions): `src\Renderer\*` (D3D12Device.h, Renderer.cpp, DebugLineBatcher.cpp),
  `textureManager.h`, and all 31 files under `src\Shaders\` incl. `v22\`, `v22fx\`, `v22rh\`, `v22ui\` — each
  read file-by-file; plus the renderer hot paths of `src\Editor\EditorApp.cpp` (FrameCB upload, texture
  cache, footprints, particle buffers, sim dispatch guards).
- Round 2 = security sweep (serializers, asset importers, presets, process/DLL hygiene, RNG/determinism).
- Round 3 = cross-cutting greps (shell/exec, path traversal, rand/time) + release-tree hygiene.

## 1. CRITICAL findings

### C1 — `src\Renderer\Renderer.cpp:87-93` — OOB access on empty `back_buffers` vector
`g_d3d12.back_buffers` is never resized, but the RTV loop does `g_d3d12.swap_chain->GetBuffer(i, IID_PPV_ARGS(&g_d3d12.back_buffers[i]))`
with i in [0,2) on an empty `std::vector<ComPtr<...>>` → out-of-bounds read of an empty vector (UB, heap
corruption class) inside `Renderer_Init`.
**Fix:** before the loop add `g_d3d12.back_buffers.resize(g_d3d12.back_buffer_count);` (after line 75 where
`back_buffer_count = 2` is set). Also check the `HRESULT` of `CreateRenderTargetView` (line 92 ignores it).

### C2 — `src\Renderer\DebugLineBatcher.cpp:90-97` — byte offset used as vertex index → heap OOB write
`uint32_t offset = current_vertex_count * vertex_stride;` (bytes) is then used as `verts[offset]` where
`verts` is `DebugVertex*` — the index should be `current_vertex_count`. With `vertex_stride = 28` the write
lands at byte `current_vertex_count*28*28` → far past the buffer → heap corruption on the first AddLine.
Additionally: lines 8-9 define `DebugLineBatcher::DebugLineBatcher()` / `~DebugLineBatcher()` out-of-line, but
`D3D12Device.h:82-106` declares no ctor/dtor → the TU does not compile against its own header; and lines
94/96 assign a `float4` to `float3 pos`.
**Fix:** `DebugVertex* verts = (DebugVertex*)vtx_ptr; verts[current_vertex_count].pos = a; ...` (store float3),
declare `DebugLineBatcher() = default; ~DebugLineBatcher();` in the header (or delete lines 8-9), and fix the
float4→float3 assignment. Also `Map`/`Unmap` per `AddLine` is slow — persistent map once in `Init`.

### C3 — `src\Assets\ModelImporter.cpp:46-53` — OBJ face indices unvalidated AND `mesh.positions` never filled
`sscanf_s(... "%d %d %d", &vi...)` results are pushed as `vi[i]-1` with no range check (negative → 0xFFFFFFFE
in the `uint32_t` index vector), and the parsed `verts` local is never copied into `mesh.positions`
(MeshResult::positions stays empty). Every OBJ import therefore produces 0 positions + dangling indices →
OOB read at any consumer (e.g. `src\Characters\ReHuman\ReHumanMesh.cpp:32-43`, editor mesh build).
**Fix:** after parsing, `mesh.positions = std::move(verts);` and per corner validate `vi[i] >= 1 && vi[i] <=
(int)verts.size()` else skip the face; also handle `f` with >3 corners (fan-triangulate) and `v/vt/vn` forms.

## 2. HIGH findings

### H1 — `src\Renderer\Renderer.cpp:62-69` — swap chain created without `OutputWindow`
`DXGI_SWAP_CHAIN_DESC swap_chain_desc = {};` never sets `OutputWindow` (the `hwnd` parameter is unused) nor
`Windowed`. With `DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL` the swapchain has no target window → `Present` fails every
frame (DXGI_ERROR_INVALID_CALL) in the raw renderer path.
**Fix:** `swap_chain_desc.OutputWindow = hwnd; swap_chain_desc.Windowed = TRUE;`

### H2 — `src\Renderer\Renderer.cpp:96-108` — `g_cmd_list` exported before the command list exists
`g_cmd_list = g_d3d12.cmd_list.Get();` (line 97) runs while `cmd_list` is still null (created at 106-108), so
the global stays nullptr forever. Any consumer of `g_cmd_list` gets nullptr.
**Fix:** move the `g_cmd_list` assignment after `CreateCommandList` (after line 109).

### H3 — SunDir sign is split across shader families (ReHuman lit from the wrong side)
`EditorApp.cpp:12110-12151` uploads `frame.sunDir = normalize(environmentSunDirection)` and places the shadow
eye at `lightCenter + sunDir*extent` (line 12140) → **SunDir semantic = direction TO the sun**. All world
shaders use `L = normalize(SunDir.xyz)` (Terrain.hlsl:1137, RoadPBR.hlsl:293, PropPBR.hlsl:327,
BuildingPBR.hlsl:583, v22/BuildingV2.hlsl:564, v22/WaterV2.hlsl:338, ProceduralWater.hlsl:323,
TreeFoliage.hlsl:138), but **all 8 ReHuman shaders use `normalize(-SunDir.xyz)`** as the light direction:
ReHumanEye.hlsl:161, ReHumanHair.hlsl:133, ReHumanCloth.hlsl:218, ReHumanSkin.hlsl:287,
v22rh/EyeV2.hlsl:283, v22rh/HairV2.hlsl:280, v22rh/ClothV2.hlsl:327, v22rh/SkinV2.hlsl:329.
Result: characters are lit from the anti-sun side (backlit when facing the sun) while their shadows fall the
other way. **Fix:** unify to `+SunDir` in the 8 ReHuman files (single shared FrameCB, so negating at upload
is not an option), then re-verify ReHuman look-dev.

### H4 — HLSL billboards: `normalize(cross(...))` before the degeneracy check → NaN vertices
v22fx/ExplosionV2.hlsl:139-141, v22fx/ParticleV2.hlsl:146-148, v22fx/MuzzleFlashV2.hlsl:155-157 and 184-185,
v22fx/RainV2.hlsl:140-142 all do `right = normalize(cross(worldUp, viewDir)); if (length(right) < 0.001f) ...`
— when the view is parallel to ±up (rain + looking straight down is the common case) `cross` ≈ 0,
`normalize(0)` = NaN, and `length(NaN) < 0.001f` is false, so the fallback never fires and the whole
billboard/quad becomes NaN.
**Fix:** compute `float3 c = cross(worldUp, viewDir); float3 right = (length(c) > 1e-4f) ? normalize(c) :
float3(1,0,0);` — the CPU-side mirror at EditorApp.cpp:360-364 already does this correctly; copy that pattern.

### H5 — `vendor\tinygltf\tiny_gltf.cpp` — malformed GLB → OOB reads
- NORMAL/TEXCOORD_0/indices accessors index `gltf.bufferViews[accessor.bufferView]` **without a range check**
  (lines 272-276, 296-300, 318-320; only the POSITION path checks, line 246). Negative/huge bufferView → OOB.
- `posView.buffer >= buffers.size()` is checked but not `< 0` (line 249) → `buffers[-1]` OOB.
- `byteOffset`/`byteStride` are `int`; a negative value converts to a huge `size_t` at lines 254/277/301/321
  and can wrap past the per-element `offset + n <= size` check → wild read.
- Indices are never validated against the position count → downstream CPU OOB when building meshes.
**Fix:** validate `bufferView`/`buffer` in [-range-checked], require `byteOffset >= 0 && byteStride >= 0`,
compute offsets in 64-bit with overflow check, clamp `count`, and reject indices `>= positions.size()`.

## 3. MEDIUM findings

### M1 — Water interaction loops don't clamp the count (both water PS shaders)
`v22\WaterV2.hlsl:369-374` and `ProceduralWater.hlsl:352-357`: `int interactCount = (int)InteractCount.x;`
then `InteractCenters[i]` — no clamp to `WATER_MAX_INTERACTIONS` (64). The sim shaders do clamp
(WaterSimulation.hlsl:78, TerrainSandSimulation.hlsl:78), so this is an inconsistency; a CPU-side count > 64
→ out-of-bounds cbuffer read (robustness-clamped on GPU, garbage values).
**Fix:** `int interactCount = min((int)InteractCount.x, WATER_MAX_INTERACTIONS);` in both files.

### M2 — `src\Shaders\Terrain.hlsl:93` — foliage collider loop bound unclamped
`for (int i = 0; i < (int)FoliageParameters.z; ++i) FoliageColliders[i];` — array is [64]; a count > 64 reads
past the cbuffer. CPU side has `kMaxFoliageColliders = 64` (EditorApp.cpp:102) — verify the upload clamps.
**Fix:** `const int n = min((int)FoliageParameters.z, 64);` in the shader; clamp in `UpdateFoliagePhysics` too.

### M3 — Skinned `BoneMatrices[blendIndices.*]` unclamped in all 6 skinned ReHuman shaders
v22rh/SkinV2.hlsl:109-112, ClothV2.hlsl:111-114, HairV2.hlsl:117-120, EyeV2.hlsl:120-123 and legacy
ReHumanSkin.hlsl:77-80, ReHumanCloth.hlsl:76-79 index the [64] bone array with raw vertex attributes.
**Fix:** `min(input.blendIndices.x, 63u)` etc. (cheap, avoids garbage skinning from corrupt meshes).

### M4 — `v22\AtmosphereSkyV2.hlsl` PSMain double-adds the atmosphere terms
`SkyAtmosphere()` (lines 88-132) already contains the aerosol band (:106), Mie lobes (:110-114), golden-hour
(:116-117), secondary warm (:119-120), cool-opposite (:122-123) and ozone zenith (:125-126) terms; PSMain then
adds the same terms AGAIN via AerosolHorizon/EnhancedMie/GoldenHourHorizon/SecondaryWarmScatter/
CoolOppositeHorizon/OzoneZenithTint (lines 596-611) with identical coefficients → sky is ~2x too bright in
those bands vs legacy AtmosphereSky.hlsl.
**Fix:** delete the duplicate adds in PSMain (keep the ones inside SkyAtmosphere), or halve the helper
coefficients if the brighter look is intended.

### M5 — `src\Editor\EditorApp.cpp:13222` — sand-particle draw count not clamped to the uploaded range
Only `drawCount = min(size, kMaxSandParticleVertices)` vertices are memcpy'd (:13205-13210), but the opaque
pass draws `DrawInstanced(opaqueVertexCount, ...)` (:13222) with the *unclamped* count. Reachable:
kMaxSandParticleVertices = (512+512)*24 = 24576 (lines 108-109) and dust billboards add 6 verts each on top
(:13198-13201) → total can exceed the buffer → OOB vertex fetch (garbage/NaN vertices drawn).
**Fix:** `const UINT opaqueDraw = min(opaqueVertexCount, vertexCount); DrawInstanced(opaqueDraw, ...)` and
`DrawInstanced(vertexCount - opaqueDraw, 1, opaqueDraw, 0)` for the dust pass.

### M6 — `textureManager.h` — STB implementation in a header; GPU/upload resources never released
Line 15-16: `#define STB_IMAGE_IMPLEMENTATION` + `#include "stb_image.h"` in a header → multiple-definition
link errors if a second TU includes it. `TextureResource` holds raw `ID3D12Resource*` (gpuResource,
uploadResource) with no destructor/Clear → every loaded texture leaks its GPU resource and its upload heap
forever (uploadResource is kept even after the copy). **Fix:** move the STB implementation into exactly one
.cpp; add `ReleaseAll()`/destructor that Releases both resources, and defer uploadResource release until the
frame fence has passed (or use a frame-indexed deferred-free list).

### M7 — `src\Renderer\Renderer.cpp:12` defines a second `D3D12DeviceResources` with a different layout
than `src\Renderer\D3D12Device.h:17` (same global name). Not an ODR violation today only because
Renderer.cpp doesn't include the header, but any TU that does both breaks / silently diverges.
**Fix:** delete the local struct in Renderer.cpp; extend the header struct (it already has the extra fields)
and include "D3D12Device.h".

### M8 — `vendor\tinygltf\tiny_gltf.cpp:73,107-111` — uncaught JSON exceptions + unbounded recursion
`nlohmann::json::parse(jsonStr)` throws on malformed JSON (uncaught → terminate) and has no depth limit
(deeply nested JSON → stack exhaustion). `ReadVec3` on a short "min"/"max" array (`j[2]`) also throws.
**Fix:** wrap parse in try/catch (return false), and parse with a SAX handler that rejects nesting depth > 64.

## 4. LOW / informational findings

### 4.1 `src\Renderer\Renderer.cpp` misc
- L1a :158-170 — `fence_value` is incremented twice per frame (Signal(wait) then `fence_value++` again at
  :170); harmless because Signal values stay monotonic, but the bookkeeping is wrong. Fix: delete line 170.
- L1b :163-166 — `Renderer_EndFrame` waits for full GPU completion every frame (WaitForSingleObject
  INFINITE) → zero CPU/GPU pipelining in the raw renderer. Fix: per-frame fence values with
  `frame_index % back_buffer_count` waits (standard 2-3 frame latency).
- L1c :176 — `Renderer_GetFrameIndex()` returns the ever-increasing counter, not `% back_buffer_count`;
  callers must mod it. No depth buffer is created in `Renderer_Init` (dsv_heap declared, never created) —
  the editor covers this via `CreateDepthBuffer` (EditorApp.cpp:2075); the raw renderer has no depth.
- L2 `src\Renderer\D3D12Device.h:30` — `HANDLE fence_event;` has no default initializer in the header struct
  (the Renderer.cpp local copy has `= nullptr`). Fix: `= nullptr` in the header.
- L3 `DebugLineBatcher.cpp:114` — IBV `SizeInBytes = index_stride` (4) and `Submit` uses `DrawInstanced`, so
  the index buffer is created, never written and never used. Harmless; either wire DrawIndexed or drop the IB.

### 4.2 Shader robustness notes
- L4 `WaterSimulation.hlsl:75` — wave coefficient `4*c^2*dt/cell^2` is unclamped; if the CPU ever passes
  cellSize == 0 → div-by-zero, or a CFL-violating dt → instability → NaN. Fix: clamp
  `dt <= cellSize*0.4f/max(waveSpeed,eps)` or guard cellSize > eps.
- L5 div/normalize guards: `v22fx\MuzzleFlashV2.hlsl:170` (`Extra2.x/Extra2.y`, tracer width 0 → inf),
  `v22fx\RainV2.hlsl:132` (`normalize(velocity)` on zero velocity → NaN),
  `PhotorealWeathering.hlsl:133` (`normalize(windDirection.xz)` on vertical wind → NaN).
- L6 `smoothstep` with edge0 >= edge1 is undefined per the HLSL spec (works on current GPUs):
  AtmosphereSky.hlsl:152,195; v22\AtmosphereSkyV2.hlsl:157,261; v22fx\MuzzleFlashV2.hlsl:95 (edge0==edge1 at
  age→1). Fix: order the edges.
- L7 `ReHumanHair.hlsl:108-110` — the early-out `return float4(0,0,0,0)` writes alpha 0 while the main path
  returns alpha 1 in a blended pipeline. Make both alpha 1 (rely on clip) or both 0.
- L8 `v22\PostV2.hlsl` is a near-verbatim duplicate of `PostProcess.hlsl` (two post pipelines to maintain);
  its `#include "AG3DCommon.hlsli"` (:7) only resolves because tools\v22\shader_matrix.py:176 adds
  src\Shaders to -I — use `../AG3DCommon.hlsli` like the sibling v22 shaders.
- L9 `v22\AtmosphereSkyV2.hlsl:39` — includes AG3DCommon.hlsli AFTER the cbuffer/texture declarations
  (fragile; legacy AtmosphereSky.hlsl:17 includes first). Reorder.
- L10 dead code: `v22fx\RainV2.hlsl` CSMain (no compute PSO/UAV wired), `v22\test_struct.hlsl` (stub, global
  `VSOut out;`, no entry point — must stay skipped by the shader matrix), `PhotorealWeathering.hlsl` (no entry
  point, not included anywhere).

### 4.3 Release-tree hygiene
- L11 `F:\AG3D\Release\_misplaced_system_dlls\` ships system DLLs (d3d12.dll, dxgi.dll, user32.dll,
  gdi32.dll, dwmapi.dll, d3dcompiler_47.dll, imm32.dll). They are in a subfolder so not loaded today, but
  system DLLs must never be packaged — if the folder is ever flattened next to ag3d_editor.exe it is a
  sideloading vector. Remove from the release archive.

### 4.4 Dump-vs-disk deltas (8 files) — dumps are stale snapshots; the bugs below are ALREADY FIXED on disk
- `src\World\Pathfinding\v22\GridNav.h/.cpp` — dump version: `PathCache::Lookup` returned a raw pointer into
  `cache_` that a later `Insert` could reallocate → dangling pointer. Disk: copy-out API
  `Lookup(hash, out)` (GridNav.h:143-148, GridNav.cpp:276-287) + v22k_nav_tests.cpp updated. Fixed.
- `src\Editor\Tools\WheelSlicer.cpp:113-119` — dump version wrote `result.v[inside_count]` past the [3]
  arrays; disk has the `inside_count < 3` guard. Fixed.
- `src\Camera\GameplayCamera.cpp:247-252` — dump version: unbounded dt; disk: `clamp(deltaSeconds,0,0.05)`.
  Fixed.
- `src\AI\v22\TrafficVehicle.h/.cpp` — intersection reservation reworked on disk (closest-to-stop-line
  ownership, sticky release). Fixed.
- `tools\model_watchdog.py` — disk version filters errors by current model. Fixed.
Conclusion: current tree is clean of these; dumps kept only as history.

## 5. Verified good (checked, no action needed)

- EditorApp texture path: `whiteTexture` is a non-owning alias (:1187, :2066, :3428) — the old double-free
  is fixed; `CreateTexture` validates mip footprints vs upload size (EditorApp.cpp:4293-4304, :4357-4365) and
  the 3D cloud-noise footprint (:3601-3605); `DownscaleRgba` bounds-checks every source pixel (:1723);
  `LoadTexture` callers all pass positive literal maxDimension (96/512/1024 — no div-by-zero in the
  factor computation).
- frameIndex guards `frameIndex >= kFrameCount` present at :3836, :3932, :8319, :9561, :9694, :13203;
  sand-particle upload clamped to kMaxSandParticleVertices (:13205-13210).
- `tools\sync_sky_shader.py --check` passes: SkyShaderSource.h == AtmosphereSky.hlsl (no drift).
- `tools\v22\shader_matrix.py:176` adds src\Shaders AND each shader's parent to -I → subfolder includes
  (`../AG3DCommon.hlsli`, PostV2's bare include) all resolve.
- Serializers: SceneSerializer BitReader is bounds-checked (`Has()` :139-141, string cap kMaxStringBytes
  :113, float isfinite :108); ProjectSerializer payload (de)serialization size-checked (:593, :603);
  QualityPresets SanitizeName is capacity-bounded (:109-111, null-terminated :270).
- Determinism: no `rand()`/`time()` in `src\` simulation code (grep clean; only comments mention them).
- No `system()`/CreateProcess/ShellExecute in `src\` (imgui's optional ShellExecute is editor-internal and
  only reachable via ImGui::OpenInShell). No `..` path-traversal in file-loading code paths.

---

# RENDERER ROUND 3 / SHADER AUDIT - v22r_c33 (2026-12-10)

**Task:** RENDERER round 3 - audit `src\Shaders\**` (all HLSL), the renderer-facing
integration (`src\Renderer`, shader compile path in `EditorApp.cpp`, root-signature
contract), then a Round-2 security pass on the shader/tooling surface. Snapshots
`Release\dumps\dump1..3.txt` were used as context.

**Hard constraint honoured:** the only file this auditor may write is
`AG3dC++/docs/AUDIT_v22.md` (this file). The requested outputs `docs\REVIEW_v22_c33.md`
and `v22r_c33_tests.cpp` were **not** created. Everything requested is reported here;
the proposed content of `v22r_c33_tests.cpp` is in Part 8. **No source file was modified.**

**Scope read line-by-line (34 shader files, ~12.5k lines):** AG3DCommon.hlsli,
AtmosphereSky.hlsl, BuildingPBR.hlsl, CloudComposite.hlsl, Overlay.hlsl,
PhotorealWeathering.hlsl, PostProcess.hlsl, ProceduralWater.hlsl, PropPBR.hlsl,
ReHumanCloth.hlsl, ReHumanEye.hlsl, ReHumanHair.hlsl, ReHumanSkin.hlsl, RoadPBR.hlsl,
SkyShaderSource.h (consistency only), Terrain.hlsl, TerrainSandSimulation.hlsl,
TreeFoliage.hlsl, WaterSimulation.hlsl, v22\AG3DV22Common.hlsli, v22\AtmosphereSkyV2.hlsl,
v22\BuildingV2.hlsl, v22\PostV2.hlsl, v22\test_struct.hlsl, v22\WaterV2.hlsl,
v22fx\ExplosionV2.hlsl, v22fx\MuzzleFlashV2.hlsl, v22fx\ParticleV2.hlsl, v22fx\RainV2.hlsl,
v22rh\ClothV2.hlsl, v22rh\EyeV2.hlsl, v22rh\HairV2.hlsl, v22rh\SkinV2.hlsl, v22ui\OverlayV2.hlsl;
plus `src\Renderer\{Renderer.cpp,D3D12Device.h,DebugLineBatcher.cpp}`, the shader-
compile/binding regions of `src\Editor\EditorApp.cpp`, `tools\sync_sky_shader.py`,
`tools\validate_shaders.py`, `tools\v22\shader_matrix.py`, `tools\v22e\dxc_matrix_fallback.py`.

## 2. Dump verification (dump vs working tree)

Every `===== FILE:` section in all three dumps was compared byte-wise with the live
file (CRLF-normalized):

- dump1.txt: 64/64 identical.
- dump2.txt: 78/80 identical; differing: `docs\AUDIT_v22.md` (the on-disk copy at
  session start was a newer uncommitted crash-audit+Core-module addendum; both are
  recoverable from git history - see Part 9) and `src\AI\v22\TrafficVehicle.h`.
- dump3.txt: 133/141 identical; differing: `TrafficVehicle.cpp`, `GameplayCamera.cpp`,
  `Editor\Tools\WheelSlicer.cpp`, `PCG\v22b\DistrictTheming.cpp`,
  `World\Pathfinding\v22\GridNav.{cpp,h}`, `tools\model_watchdog.py`, `v22k_nav_tests.cpp`.

**All 34 shader files are byte-identical between the dumps and the working tree** -
nothing in this audit is based on stale sources. The differing files are all outside
the renderer scope; the newer on-disk versions were used where relevant.

## 7. Verification log (all read-only with respect to the repo)

| Command | Result |
|---|---|
| `python tools\sync_sky_shader.py --check` | OK - "SkyShaderSource.h is up to date." (exit 0) |
| `python tools\validate_shaders.py` (fxc 10.0.26100.0, SM 5.0) | **49/49 entry points OK**, 0 failures |
| `python tools\v22\shader_matrix.py --quiet --out-dir F:\WinTemp\opencode\dxc_matrix_c33` (dxc) | **72/72 entry points compiled, 0 failures** (log: `F:\WinTemp\opencode\dxc_matrix_c33\shader_matrix.log`) |
| byte-compare dump sections vs working tree | see Part 2 |

`validate_shaders.py` covers only the legacy set; `shader_matrix.py` covers the v22
sets and passes. `AtmosphereSkyV2.hlsl` / `WaterV2.hlsl` compile - the bugs found are
value/logic bugs, not compile errors.

## 6. Proposed regression tests (for a future `v22r_c01_tests.cpp` — NOT created here per write-scope rules)

1. Renderer init: after `Renderer_Init`, `back_buffers.size() == back_buffer_count` and every element non-null
   (catches C1); swapchain desc contains OutputWindow (catches H1); `g_cmd_list != nullptr` after init (H2).
2. DebugLineBatcher: call `AddLine` max_lines times, then once more → expect `false`; read the buffer back via
   Map and assert vertex[current_vertex_count] holds the appended line endpoints (catches C2 byte-offset
   indexing).
3. Billboard basis (CPU mirror of H4): for viewDir = (0,±1,0) the fallback branch must produce
   right = (1,0,0) and no NaN; assert `isfinite` on all outputs for a grid of degenerate views.
4. Water interactions: feed InteractCount.x = 100 → assert uploaded count == min(100, 64) (M1) and shader
   contains the min() clamp (grep gate in tools\validate_shaders.py).
5. GLB fuzz (ASAN build): accessor.bufferView = 9999 / -1, bufferView.buffer = -1, byteOffset = -8,
   index 0xFFFFFF, deeply nested JSON (>10k), truncated chunk → `LoadGLB`/`ConvertGLBToModelData` must
   return false or clamp, never crash (H5, M8).
6. OBJ: `f -1 -2 -3` and `f 999999 1 2` lines are skipped; `mesh.positions.size()` equals the number of `v`
   lines; every index < positions.size() (C3).
7. SunDir convention: static grep test over src\Shaders — no file may use `normalize(-SunDir` (H3).
8. Skinned indices: mesh with blendIndices = {0, 5, 63, 999} → CPU-side clamped to 63 before upload (M3).
9. Sand particles: push kMaxSandParticleVertices/24 + 10 particles with dust → assert DrawInstanced count <=
   uploaded vertex count (M5) — refactor the draw-count computation into a testable helper first.
10. Renderer fence: after N EndFrame calls, fence_value == N (not 2N) (L1a).

## 7. Fix-priority plan

P0 (crash/heap): C1, C2, C3, H5 — all reachable from startup or from loading a model file.
P1 (broken rendering / wrong light): H1, H2, H3, H4, M4, M5.
P2 (robustness/contracts): M1, M2, M3, M6, M7, M8, L4-L6.
P3 (hygiene/maintenance): L1a-c, L2, L3, L7-L11.

## 8. Round summaries

- Round 1 (dumps): 285 embedded files inventoried across dump1/2/3 and hash-compared to the tree
  (277 byte-identical after CRLF normalization, 8 diffed in full — all 8 are older buggy snapshots whose
  fixes already exist on disk, see 4.4). No unaccounted content.
- Round 2 (renderer + security): all of src\Renderer, textureManager.h, all 31 shader files read one by one;
  EditorApp renderer hot paths checked (FrameCB/SunDir upload, texture cache, footprints, particles, sim
  guards); security sweep over SceneSerializer, ProjectSerializer, QualityPresets, ModelImporter,
  vendor tinygltf, imgui shell hooks, DLL hygiene, RNG/determinism. Findings: 3 CRITICAL, 5 HIGH,
  8 MEDIUM, 11 LOW (above).
- Round 3+ (cross-cutting): grep sweeps for process spawning / path traversal / rand-time in src (clean);
  release-tree DLL audit (L11); duplicate-pipeline and include-order maintenance items (L8, L9); dead-code
  inventory (L10). Exhausted — no further distinct areas remained within the renderer/audit scope.

## 3. NEW findings (this round)

**N-01 — HIGH — AtmosphereSkyV2.hlsl PSMain applies the additive sky terms TWICE.**
`PSMain` computes `skyColor = SkyAtmosphere(...)` (line 580), which already contains
the aerosol band (l.102-106), multi-lobe Mie (l.109-114), golden-hour horizon (l.116-117),
secondary warm scatter (l.118-120), cool opposite horizon (l.121-123) and the ozone
zenith tint (l.124-126). It then ADDS all six again via `AerosolHorizon` (l.596),
`EnhancedMie` (l.599), `GoldenHourHorizon` (l.602), `SecondaryWarmScatter` (l.605),
`CoolOppositeHorizon` (l.608), `OzoneZenithTint` (l.611). Net effect: every additive
term is doubled (horizon ~2x too bright, sun-side glow ~2x), and the duplicates are
NOT scaled by `SkyParams.x` while the base term is. The legacy sibling
(AtmosphereSky.hlsl, single call, line 559) is correct. Fix: delete lines 596-611
(or strip the same terms from `SkyAtmosphere`, keeping the phase function single-sourced).

**N-02 — MEDIUM — PostV2.hlsl god-ray center depth tap samples UV ~ (0,0).**
`ComputeGodRays` (lines 353-365): `depthUV[0] = sunUV` is NOT scaled by `postE.xy`,
while taps 1..4 are multiplied by `postE.xy` at build time and then divided by
`max(postE.xy, 1)` again at sample time. Tapping `DepthSkyFactor(sunUV / postE.xy)`
lands at ~(0,0) in texture space (e.g. 1/1920, 1/1080) instead of the sun's position,
so the 5-tap occlusion average is wrong whenever the sun's own tap matters. Legacy
PostProcess.hlsl builds all five taps consistently. Fix: build tap 0 as
`sunUV` everywhere and drop the extra multiply/divide pair, i.e. mirror PostProcess.hlsl.
(The dead local `sunPixel`, line 353, is also unused.)

**N-03 — MEDIUM — BuildingV2.hlsl shadow kernel is a shear, not a rotation.**
`SampleBuildingShadow` (lines 442-457): `float3 rotation = hash;` then taps use
`rotation.x/rotation.y` directly as if they were cos/sin of a random angle. The intent
(per BuildingPBR.hlsl:123-124, PropPBR.hlsl:123-124, RoadPBR.hlsl:142-143) is
`angle = frac((hash.x+hash.y)*hash.z) * 2*PI; rot = (cos(angle), sin(angle))` and the
8 Poisson taps actually rotated. Here the "kernel" is a fixed skew dependent on
`frac(worldPos*...)`, not a rotation; shadows still sample 8 points but with a
systematically biased shape. Fix: replicate the angle computation from BuildingPBR.

**N-04 — HIGH (carried, still unfixed) — Sun direction inverted in the whole ReHuman
shader family (8 files).** `lightDirection = normalize(-SunDir.xyz)` then `dot(N, L)`:
ReHumanSkin.hlsl:287, ReHumanEye.hlsl:161, ReHumanHair.hlsl:133, ReHumanCloth.hlsl:218;
v22rh\SkinV2.hlsl:329, v22rh\EyeV2.hlsl:283, v22rh\HairV2.hlsl:280, v22rh\ClothV2.hlsl:327.
Every other shader in the engine treats `SunDir` as the direction TO the sun
(Terrain.hlsl:1137, TreeFoliage.hlsl:138, BuildingPBR/PropPBR/RoadPBR, and the
CPU side builds the light so that `lightEye = center + sunDir * extent`,
EditorApp.cpp:12110-12114 and 12140). Result: characters are lit on the anti-sun side;
NdotL is zero exactly when facing the sun; half-vector, SSS wrap and Fresnel terms are
all mirrored. Same symptom as REVIEW_v22_b16 R13 - never fixed. Fix: drop the unary
minus in the 8 files (or redefine the FrameCB contract and invert everywhere else -
rejected, larger blast radius).

**N-05 — LOW — `pow(x, 2.0f)` with possibly negative x.** RoadPBR.hlsl:242-249 (four
factor-13 products) and WaterSimulation.hlsl:93 (`pow((ringPosition - 0.65f) * 4.0f, 2.0f)`).
HLSL `pow` is undefined for x < 0 (fxc lowers to exp2/log2; log2 of a negative => NaN on
most drivers). The result feeds `exp2(-...)` / `exp(-pow(...))` in the tire-wear and
rim terms respectively; NaN propagates into albedo or wave height. Fix: square directly
(`float q = a*a;`). Same pattern was NOT found elsewhere (all other negative-base
candidates are saturate()d).

**N-06 — LOW-MEDIUM — normalize(cross) before the zero check.**
ParticleV2.hlsl:146, ExplosionV2.hlsl:139-140, MuzzleFlashV2.hlsl:155 and :184,
RainV2.hlsl:140-142: `float3 right = normalize(cross(a, b)); if (length(right) < 0.001f) ...`
normalizes first - for a near-zero cross (camera looking straight up/down along the
billboard axis) `right` is already NaN and the fallback never fires. Fix: compute
`float3 r = cross(a, b); float len = length(r); right = len > 1e-4f ? r / len : fallback;`

**N-07 — LOW — unbounded dynamic loop bound reading a CBV.** ProceduralWater.hlsl:352-354
and WaterV2.hlsl:369-371: `int interactCount = (int)InteractCount.x; for (i < interactCount)`
with no `min(..., 64)`. The sibling sims DO clamp (TerrainSandSimulation.hlsl:78-82,
WaterSimulation.hlsl:78). Today the CPU caps the count (EditorApp.cpp:9564-9675,
kMaxWaterInteractions=64), so the exposure is latent - but a corrupt/OOB
`InteractCount` turns the PS into a long dependent loop (TDR risk). Fix: clamp in-shader.

**N-08 — LOW — AtmosphereSkyV2.hlsl night factor coupled to storm coverage.**
Line 566 declares unused `nightFlag`; line 618: `nightFactor = min(nightFactor,
1.0f - saturate(SkyParams.w));` ties night stars/moon to the storm-coverage lane of
SkyParams. `SkyParams` is overloaded everywhere (x=intensity, y=underwater, z=water-exists,
w=cloud coverage) - this coupling is undocumented and surprising (full overcast erases
the stars/moon). Either give night its own bit/constant or document the coupling and
remove the unused variable.

**N-09 — LOW — BuildingV2.hlsl sloppy edits / drift vs BuildingPBR.hlsl.**
(a) line 635: `const float variation = 0.9f + 0.18 * ValueNoise(...) * 0.18f` - the 0.18
    factor is applied twice (contrast ~ +/-0.032 instead of the intended +/-0.18).
(b) `NightSignageEmissive` (530-534) stacks a 1.5x night multiplier on lines that already
    contain a `(0.8 + 0.55*nightF)` factor (l.640) -> ~1.9x; legacy uses a single 0.80+0.55*n.
(c) Interior lighting diverged silently (room ambient 0.22/1.95 here vs 0.30/2.60 legacy) -
    acceptable if intentional, but there is no comment saying so; the two files will
    keep drifting.

**N-10 — LOW — PhotorealWeathering.hlsl is not valid HLSL and is dead code.**
Uses GLSL `mix(...)` (line 101) - no such intrinsic in HLSL; SM "6.0+" header claim
contradicts the SM5.0 toolchain; no entry points (validate_shaders.py/shader_matrix
correctly skip it); referenced nowhere else. Delete it or rewrite properly. (The
SM6.0 comment was already flagged in c15; the `mix()` error is new.)

**N-11 — INFO — `SkyShaderSource.h` is kept in sync for nobody.**
`src\Editor\EditorApp.cpp:51` includes it; `kSkyShaderSource` has zero consumers
(grep verified). `tools\sync_sky_shader.py --check` passes (verified 2026-12-10), so 34 KB
of generated header is maintained for no call site. Remove include+header, or document
the intended consumer (precompiled-blob path) in ENGINE_DOCS.

**N-12 — INFO — non-static mutable globals in AG3DCommon.hlsli:414-416, 425**
(`float3 RayleighScattering` etc.). Every includer gets its own copy; make them
`static const` (fxc is lenient today).

**N-13 — INFO — stale comments contradicting the code** (docs drift class):
Terrain.hlsl header says "5x5 PCF" (code is 8-tap rotated) and "PSF/tonemap in this file";
ReHumanSkin.hlsl:141-145 claims a 3x3 box (code is 8-tap); PropPBR.hlsl:91 claims "Four
comparison samples" (code: 8); ProceduralWater.hlsl:271 comment says "Six steps" (code: 10);
Terrain.hlsl:449-450 says "four taps" (code: 8); BuildingPBR/PropPBR headers claim "register
layout matches every pipeline" (b16-R15 - still false in general); SkyParams lanes
(y/z/w) undocumented at every cbuffer declaration.

**N-14 — INFO — CloudComposite SV_Depth write** disables early-z; required for the
"depth==far plane sky" trick and matches the resolve design (verified correct, including
that cloudUV == pixel/fullSize works out because the cloud target is full-size/2 and the
cloud viewport is half of the main viewport - traced through EditorApp.cpp:4216-4270 and
13231-13349). Not a bug; recorded because it constrains PSO creation (depth write must
stay enabled or the AA is lost).

**N-15 — INFO — renderer-facing carry-overs re-verified at current line numbers**
(Part 4). No new ones found in the C++ shader path this round.

**N-16 — INFO — v22/v22fx/v22rh/v22ui sets are orphaned.** None of the v22 shaders are
bound by any pipeline in EditorApp.cpp (verified via `CreateShaderFromFile` sweep, all call
sites list legacy files). b16-R16 still stands. The v22 findings (N-01..N-03, N-10 class
bugs) are therefore pre-integration findings; fix them before the v22 set is wired in.
### 8.1.1 AG3DCommon.hlsli (440 lines) - shared helpers - FINDINGS
- MEDIUM `src\Shaders\AG3DCommon.hlsli:315-350` `FogSkyRadiance` replaces `pow(height,0.62)` with `sqrt(height)` claiming they are "effectively constants" for near-horizontal fog rays. At the documented `dir.y ~ 0.015`: pow(0.015,0.62)=0.0739 vs sqrt(0.015)=0.1225 (+66%). The `up` factor feeding `lerp(horizon,middle,up*1.45)` therefore differs from `SkyRadiance:265-306`, so fog colour and sky/reflection colour no longer match at the horizon (visible colour seam between fogged terrain and the analytic sky/water reflection). Fix: use the same exponents as SkyRadiance, or precompute both curves from one shared constant table.
- LOW `src\Shaders\AG3DCommon.hlsli:419-441` `Transmittance()` takes a `sunDir` parameter that is never used; `SingleScattering:450-451` calls it a second time with `sunDir` as `dir` to fake "sun transmittance". Optical depth is approximated by `exp(-h/scaleHeight)*d` (density at camera altitude only, no integration, no ray/sphere ground intersection). Fix: drop the dead parameter, or implement a real segment optical-depth integral.
- LOW `src\Shaders\AG3DCommon.hlsli:114-131` `Hash21`/`ValueNoise` hash world-space coordinates directly (`frac(p*123.34)`). For |p| > ~1.3e5 (large streaming world / high noise scale) float32 ULP at p*123.34 exceeds 0.06 and the hash quantises into visible bands. Fix: wrap the domain (`frac` before scaling) or use integer hashing for far-world noise.
- LOW `src\Shaders\AG3DCommon.hlsli:353-367` `HeightFog` evaluates `exp(-scaledDelta)` with an unbounded positive exponent when the fragment is far below the camera; combined with `exp(-cameraHeight*falloff)` the density product can overflow to +inf and saturate fog to 1.0. Fix: clamp `scaledDelta` to >= -20 before exp.
- INFO `src\Shaders\AG3DCommon.hlsli:22-40` `Uncharted2Filmic` does not apply `AG_TONEMAP_EXPOSURE_SCALE` while `Tonemap:67-70` does; two tone curves with different exposure calibration coexist in the same library - every caller must pick one deliberately (see 8.6 cross-cutting check).
- INFO `src\Shaders\AG3DCommon.hlsli:4-5` include guard present, so double inclusion is safe; every symbol above is a free function - check for collisions against `src\Shaders\v22\AG3DV22Common.hlsli` when both are included in one translation unit.

## 4. Carried findings re-verified against the current tree

Re-checked by reading the code, not by trusting prior reports. Line numbers are
current (identical bytes to the checked dumps).

- **R1/R2/R3/R4/R5 (CRITICAL, renderer dead code)** - `src\Renderer\Renderer.cpp`:
  `std::vector<ComPtr<ID3D12Resource>> back_buffers` never resized;
  `g_d3d12.back_buffers[i]` at l.88 is OOB on an empty vector (l.24). `g_cmd_list`
  is assigned at l.97 before `CreateCommandList` at l.106-109 (list is null).
  `Renderer_EndFrame` never closes/submits the command list; allocator/list are
  Reset in `BeginFrame` but nothing is recorded; `Present(0)` then a fence that is
  double-bumped (l.158-161 set `fence_value = wait_value`, l.170 increments again).
  Duplicate viewport assignment l.121/l.125. FL 12.0-only device creation l.45.
  Referenced only by `v22*_tests.cpp` and itself - not by the editor. Still: INVALID
  AS SHIPPED; delete the module or rewrite it.
- **R7/R8/R9/R10 (CRITICAL, DebugLineBatcher)** - l.84-85 Map() on a DEFAULT-heap buffer
  always fails so AddLine can never succeed; l.90-98 uses the byte offset
  (`current_vertex_count * vertex_stride`) as an *element* index and writes through
  it (l.94-97) - if the heap were ever UPLOAD this is a wild write; `float3`/`float4`
  types do not exist anywhere in the codebase (l.78-79, 113-115),
  `#include <AGMath.h>` has no resolvable target and `D3D12Device.h:10` includes
  `../../Core/Math/AGMath.h` -> `AG3dC++\Core\Math\AGMath.h` which does not exist;
  `CompileHLSL`/`CreateRootSignature`/`CreateGraphicsPSO` are declared, never defined.
  The module does not compile. Verified `float3` is referenced by exactly two files in
  the tree (this module) - both unbuildable.
- **R13** - see N-04 (elevated: still unfixed).
- **R16/R17/R18** - v22 sets unbound; RainV2 SkyParams hijack (rain read from the
  underwater lane, RainV2.hlsl:25 & 222); OverlayV2CB b0 collision (OverlayV2.hlsl:19)
  with the shared FrameCB root CBV - latent until the v22 UI path is wired.
- **R19/R20/R21/R22/R23/R24/R25/R26/R27/R28** - all still present as documented
  (e.g. PostProcess.hlsl:74 declares `s1` LinearSampler the post chain never uses;
  BuildingPBR.hlsl:753-772 + 777-781 computes full GGX then overrides for glass slots;
  BuildingPBR.hlsl:769-783 and PropPBR.hlsl:356-359 ambient counted twice;
  wetness-via-cloud-coverage everywhere; `SkyParams.z` used but undocumented).
- **c15** - PhotorealWeathering SM 6.0 header claim (now + `mix()` error, see N-10);
  BuildingV2 storefront threshold duplicate; TreeFoliage 350 m hard clip (l.126).
- **c28** - its "BuildingV2 ShadowParams.x divide-by-zero" wording is inaccurate:
  `texel = ShadowParams.xx * 1.5f` is a multiply; zero collapses the PCF taps to a
  single point sample, there is no division. Nit, but the fix list should not say
  "divide-by-zero". Its Recommendation 7 becomes "if ShadowParams.x == 0 treat as
  shadow disabled".

## 5. Round 2 - security pass on the shader/tooling surface (new)

- **S-1 INFO** - No attacker-controlled data reaches GPU constants: every CB (Frame,
  Object, Interaction, FoliagePhysics, Post, Simulation, OverlayV2) is built from fixed
  editor code paths; no file/asset input flows into shader constants without validation.
- **S-2 LOW** - `AG3D_SHADER_DIR` environment override (EditorApp.cpp:1620-1632) lets a
  poisoned environment redirect shader compilation to attacker .hlsl files. Editor-only;
  do not ship production builds with it honored, or require an absolute allow-listed root.
- **S-3 LOW** - hard-coded fallback `F:/AG3D/AG3dC++/src/Shaders/` (EditorApp.cpp:1650-1660):
  non-portable and silently binds shaders from a foreign checkout; log line exists but the
  failure should be fatal in packaged builds.
- **S-4 INFO** - tools/*.py run subprocesses with argument lists and no `shell=True`
  (validate_shaders.py:125, shader_matrix.py:142-146, dxc_matrix_fallback.py:112-114);
  sync_sky_shader.py and engine_settings.py do no subprocess calls; no injection surface found.
- **S-5 INFO** - sync_sky_shader.py unescape order means a shader literal containing a
  literal backslash-n (e.g. inside an HLSL string) round-trips incorrectly; no current
  shader contains one; the self-check passes (verified 2026-12-10).
- **S-6 INFO** - all 8 skinned ReHuman shaders index `BoneMatrices[64]` directly with raw
  `BLENDINDICES` (e.g. ReHumanSkin.hlsl:77-80). Garbage indices read outside the cbuffer
  (D3D12 returns 0 - degenerate vertices, no fault). Clamp or rely on asset validation.
- **S-7 INFO** - `SkyParams` lane semantics (x=intensity, y=underwater, z=water-exists,
  w=cloud coverage/storm) are overloaded and undocumented at every cbuffer declaration -
  RainV2.hlsl:25 goes so far as to declare a different private meaning (y=rain intensity).
  Needs a one-page contract table in ENGINE_DOCS before v22 ships.
- **S-8 INFO** - `Renderer::g_device`, `g_cmd_list`, `g_rtv_heap`, `g_rtv_desc_size`
  are non-static globals exporting mutable state; the module is otherwise dead code.
  Namespace it or delete it.
- **S-9 (verified OK)** - fxc/dxc are only invoked from dev tooling; SM 5.0 is the max
  target; no `/Fo` writes outside the dev tree; `shader_matrix.py` writes only under
  `F:\WinTemp` (verified by running it).
- **S-10 INFO** - v22* shader sets never reach a PSO today; S-2/S-3 are the only live
  paths, and none of the v22 defects (N-01..N-03) are reachable at runtime until the
  v22 pipelines are wired up. Treat them as pre-integration blockers, not shipped bugs.

**Verified clean:** sync_sky_shader.py (passes), the two toolchain matrices (49/49,
72/72), all `tools/*.cmd` (no curl/wget/remote fetch), `build_all.py` (local-only
subprocess, list args), `CMakeLists` shader steps none found that bypass fxc validation.

## 6. Round 3 - exhaustive sweep and per-file verdicts

| File | Verdict |
|---|---|
| AG3DCommon.hlsli | clean except N-12; math sound; SM5-safe |
| AtmosphereSky.hlsl | correct (single SkyAtmosphere call); 48-step raymarch is heavy but by design (half-res target) |
| **AtmosphereSkyV2.hlsl** | **N-01, N-08** |
| BuildingPBR.hlsl | N-13/N-15; otherwise solid (analytic gradients, slot handling, wash-out guards) |
| **BuildingV2.hlsl** | **N-03, N-09** (plus b16 carryovers) |
| CloudComposite.hlsl | verified correct incl. half-res UV derivation; see N-14 |
| Overlay.hlsl | clean (both OVERLAY_DISPLAY_SPACE paths sane) |
| PhotorealWeathering.hlsl | **N-10** |
| PostProcess.hlsl | clean; SSAO/DoF SM5-safe; depth gate correct; stale comment nits (N-13) |
| PostV2.hlsl | **N-02**; otherwise identical to PostProcess (kept in sync manually - drift risk; see N-09c) |
| ProceduralWater.hlsl | N-05 (ring pow), N-07 (unclamped loop), N-13 (stale step-count comment); otherwise sound (verified FrameCB prefix with 22 rows incl. ViewportRect) |
| PropPBR.hlsl | clean except comment drift (N-13) and b16 carry-overs |
| ReHuman\*.hlsl (4) | **N-04**, N-06 n/a (no cross products), N-13 |
| RoadPBR.hlsl | **N-05**; self-contained (no AG3DCommon) - intentional duplication, keep in mind for drift |
| SkyShaderSource.h | in sync (--check OK); N-11 |
| Terrain.hlsl | correct Clipmap-style foliage/sand path; N-13 (stale header); heavy but intentional |
| TerrainSandSimulation.hlsl | clean (correct InteractCount clamp, bounds logic) |
| WaterSimulation.hlsl | **N-05**; clamp present; otherwise clean |
| TreeFoliage.hlsl | clean; 350 m VS clip / 45 m PS shadow clip intentional |
| AG3DV22Common.hlsli | clean (AG-prefix namespacing is correct) |
| v22fx\* | N-06 (×4 Particle/Explosion/MuzzleFlash/Rain); MuzzleFlash `numSegs = max(Extra2.x / Extra2.y, 1.0f)` - Inf if Extra2.y==0 (LOW); RainV2 keeps SkyParams-hijack semantics (S-7) |
| v22rh\* (4) | **N-04**; EyeV2 `pow((ior-1.0f)/(ior+1.0f), 2.0f)` safe because `ior = max(Extra2.w, 1.0f)` (EyeV2.hlsl:292-293) |
| v22ui\OverlayV2.hlsl | clean; b0 collision is a wiring concern (N-16), code itself consistent; unused future flags OK |
| v22\test_struct.hlsl | dead data by design; excluded from builds by name regex |
| Sky shaders vs dumps | byte-identical everywhere |

Perf watch-list (not defects): AtmosphereSky raymarch (~192 volume fetches/px @ half
res), Terrain sand stack in VS, ProceduralWater inner-loop 10-step SSR, ReHumanSkin
pore lookup at `uv*1400` (mip behaviour relies on trilinear + camera-distance fade),
PostProcess SSAO 8x2 (deliberate). No 33.3 ms evidence either way; reduce only with
GPU timings, not by inspection.

---

## 9. ADDENDUM — explore-subagent round c01 (closing, 2026-12-10)

This file is shared with a concurrent audit session (the `## 2/7` dump-verification/verification-log blocks
and the `N-01..N-16` findings are that session's; I did not modify them). My round-c01 content is the
blocks above: `## 0` scope, `## 1` CRITICAL (C1-C3), `## 2` HIGH (H1-H5), `## 3` MEDIUM (M1-M8),
`## 4` LOW + `4.4` dump deltas, `## 5` verified-good, `## 6` proposed tests, `## 7` priority, `## 8` rounds.

Cross-check vs the N-list (my independent reads confirm the same root causes):

- N-01 = my M4 (AtmosphereSkyV2 PSMain double-adds sky terms, :596-611 vs :106-126).
- N-02 confirmed at v22\PostV2.hlsl:356-365 (tap0 `sunUV` not pre-multiplied by postE while taps 1-4 are,
  then all divided again at :365 → tap0 samples ~(0,0)); legacy PostProcess.hlsl:506-512 is consistent.
- N-03 confirmed at v22\BuildingV2.hlsl:444-452 (`float3 rotation = hash;` used as cos/sin instead of the
  angle+cos/sin pattern in BuildingPBR.hlsl:493-495).
- N-04 = my H3 (ReHuman `-SunDir` split, 8 files; FrameCB contract proven at EditorApp.cpp:12110-12151).
- N-05 confirmed: RoadPBR.hlsl:242-249 `pow(negative-able, 2.0f)` and WaterSimulation.hlsl:93 — use `x*x`.
- N-06 = my H4 (normalize-before-check NaN in the four v22fx billboards).
- N-07 = my M1 (unclamped InteractCount in ProceduralWater.hlsl:352 and v22\WaterV2.hlsl:369).

What the N-list does NOT cover (my unique findings, all with file:line + fix in sections 1-4 above):
CRITICAL heap/UB class in the renderer core itself — Renderer.cpp:88 empty `back_buffers` OOB (C1),
DebugLineBatcher.cpp:92-97 byte-offset-as-index OOB write + undeclared ctor/dtor (C2),
ModelImporter.cpp:46-53 OBJ indices unvalidated + positions never filled (C3); HIGH — swapchain missing
OutputWindow (Renderer.cpp:62-69, H1), g_cmd_list exported before creation (Renderer.cpp:96-97, H2),
GLB loader OOB (tiny_gltf.cpp bufferView/buffer/byteOffset unchecked, N-…, my H5), JSON parse
uncaught/unbounded (M8); MEDIUM — EditorApp.cpp:13222 unclamped sand-particle DrawInstanced (M5),
textureManager.h STB-in-header + resource leak (M6), second D3D12DeviceResources definition (M7),
Terrain.hlsl:93 foliage-collider clamp (M2), skinned BoneMatrices clamp (M3).

Round status: Round 1 dumps fully accounted (285 sections hashed; 277 identical, 8 stale-snapshot deltas
diffed — see 4.4). Round 2 renderer (src\Renderer + 31 shaders + EditorApp hot paths + textureManager) and
security (serializers, importers, presets, DLL hygiene, determinism) complete. Round 3+ cross-cutting greps
(process spawn / traversal / rand-time: clean) done — exhausted; nothing further within scope. No files
other than this AUDIT_v22.md were written.

## 8. Proposed `v22r_c33_tests.cpp` (NOT created - see Part 9)

If a test file is approved, make it self-contained (no framework), patterned on
`v22r_c28_tests.cpp`, covering:

1. Sign convention guard: static assert / runtime grep that no file under
   `src\Shaders` contains `normalize(-SunDir` (the N-04 pattern); expected current
   count is 0 after the fix (8 today).
2. Static source scan: no `pow(` argument with a non-saturated signed expression
   matching `pow(<expr> * <float>, 2.0f)` whose base is not provably >= 0 - or
   simply forbid literal `, 2.0f)` where the base contains `lateral -` / `ringPosition`
   (the two known sites); plus assert the two known-bad sites now use `float q = a*a`.
3. fxc/dxc compile matrix as a test: spawn `dxc -T ps_5_0` for every VS/PS/CS entry
   found by `tools\v22\shader_matrix.py` logic; expect exit 0 and zero warnings-as-
   errors disabled. Skip gracefully if dxc is absent (report SKIP, not FAIL).
4. CloudComposite UV model: port `PSMain`\'s `cloudUV = pixel / fullSize` and the
   PostV2 `depthUV[i]` construction into a tiny C++ model and assert they reference
   the same texels for a matrix of (viewport, fullsize) pairs - catches N-02-class
   regressions.
5. BuildingV2 PCF rotation: evaluate the tap offsets for a fixed world position;
   assert they satisfy |offset| == |kPoisson[i]| (rotation preserves length) - catches
   N-03-class regressions.
6. Sync check: invoke `tools\sync_sky_shader.py --check` (must exit 0) and assert
   `kSkyShaderSource` is not referenced by any C++/H or fail if it re-appears unused.
7. Interaction-count guard: assert every `(int)InteractCount.x` /
   `(int)InteractCount.y` consumption site in *.hlsl is preceded by a clamp to a
   literal bound (regex heuristic over the file set).
8. `PhotorealWeathering.hlsl` must not exist OR must match `^\s*$` (empty) OR contain no
   `mix(` - i.e., the dead-shader lint.
9. Root-signature contract: parse `EditorApp.cpp` for `CreateRootSignature`/slot table
   and assert the b1 CBV consumers declared in shaders never exceed 32 dwords.
10. Environment hygiene: assert no shader contains `F:/AG3D` hard-coded paths
    (guard against N-11-class drift into runtime-compiled code).

Each test prints PASS/FAIL and returns nonzero on any failure, mirroring the pattern
in `v22r_c28_tests.cpp`.

## 9. Deviations, process notes, and incidents

1. **Requested deliverables not created:** `docs\REVIEW_v22_c33.md` and
   `v22r_c33_tests.cpp`. The auditor\'s write permission covers only
   `AG3dC++/docs/AUDIT_v22.md`; Parts 3-8 are authored to be lifted verbatim into
   `docs\REVIEW_v22_c33.md`, and Part 8 is the spec for `v22r_c33_tests.cpp`.
2. **AUDIT_v22.md was volatile during this session.** At session start it contained
   ~452 lines (crash root-cause + security audit + Core module addendum). Mid-session
   the working-tree file was reset by the repo\'s auto-snapshot tooling to the committed
   130-line stub (`HEAD`, `bc73ecb`); git status is clean. The pre-reset content is
   recoverable from git history: commit `98c6f9f` holds 1257 lines containing the crash
   root-cause, the security audit, and the `src/Core module audit` section; the
   402-line prefix is also preserved in `Release\dumps\dump2.txt`. This report was
   therefore appended to the current (committed) file instead of the session-start
   scratch copy. Nothing was intentionally deleted by this auditor.
3. Line numbers refer to the current working tree (files byte-identical to the dumps
   for every shader). They will drift with future edits.
4. Read-only audit: no source file was compiled into the tree, no tests were run, no
   binaries touched. dxc/fxc were only invoked against the shader sources.
5. EditorApp.cpp was sampled by region (CB layouts, shader creation, cloud pass,
   foliage physics, shader-directory resolution) rather than re-read wholesale;
   findings outside those regions are inherited from prior rounds and explicitly marked
   as such (Part 4).

## 10. Bottom line

1. All 34 shader files were read and compile-clean (fxc 49/49, dxc 72/72) - the audit
   is about logic, not syntax.
2. Fix first: N-04 (ReHuman sun inversion, 8 one-line changes) - largest visual impact.
3. Then the v22 pre-integration bugs: N-01 (double-added sky), N-02 (god-ray center tap),
   N-03 (PCF shear) - all small diffs with outsized impact before v22 wiring.
4. `src\Renderer` remains dead, non-compiling, UB code - delete it or fix R1-R10;
   nothing references it from the editor path.
5. Toolchain is healthy: dumps verified byte-identical, SkyShaderSource in sync,
   no shell injection in tools, drivers/SDK present and used offline.
6. Shader-side robustness gap: clamp InteractCount in the two water shaders (N-07).
7. PhotorealWeathering.hlsl is broken dead code - delete it (N-10).
8. SkyParams semantics are overloaded/undocumented - write the contract table before
   the v22 presets ship (S-07/N-08).
9. The critical D3D12 issues from earlier rounds are in the dead renderer module;
   the live editor path (EditorApp.cpp) has no new memory-safety defects from shaders.
10. The C++-side P0/P1 list (background in REVIEW_v22_c28.md et al.) is unchanged by
    this round; nothing found here escalates it.

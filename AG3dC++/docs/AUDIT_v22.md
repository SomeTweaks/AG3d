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

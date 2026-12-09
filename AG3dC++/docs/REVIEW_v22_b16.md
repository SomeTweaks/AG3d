# REVIEW_v22_b16.md - Renderer + Shader round-2 deep re-review

Scope: `src\Shaders` (all 31 HLSL files, including `v22/`, `v22fx/`, `v22ui/`, `v22rh/`)
and `src\Renderer` (3 files), plus the D3D12 pipeline state that consumes them
(`src\Editor\EditorApp.cpp`, root signature + PSOs + per-frame bindings).
Round 2 (this pass) is a re-review: it does not repeat `docs\AUDIT_v22.md`
(crash root cause, determinism, PCG/AI/audio), it goes deeper on depth order,
blend state, descriptor-slot conflicts, per-pixel cost, SM 5.0 conformance and
dead constant-buffer fields.

## 0. Source-of-truth note (read this first)

The real source tree is `F:\AG3D\AG3dC++\` - note the `AG3D` prefix. It is easy
to misread as `F:\AG3dC++`, which is a different, almost-empty directory that
does not contain the engine. Everything below is quoted against the **live
sources**, with the dump line kept as a cross-reference so the review stays
checkable from the snapshots too:

* live: `src\Renderer\Renderer.cpp:88`, `src\Shaders\BuildingPBR.hlsl:22`, ...
* dump: `dump3.txt:45648`, `dump1.txt:37471`, ...

Snapshots used for the review:
* `F:\AG3D\Release\dumps\dump1.txt` (46 626 lines)
* `F:\AG3D\Release\dumps\dump2.txt` (49 059 lines)
* `F:\AG3D\Release\dumps\dump3.txt` (51 731 lines)

**Line-number convention:** every finding names the live file and line first and
the dump line in parentheses. The `===== FILE:` header inside each dump is the
anchor for translating a dump line back into a file-relative line.
Verified in this pass: `src\Shaders\SkyShaderSource.h` (dump1.txt:39798-40460)
is byte-identical to `src\Shaders\AtmosphereSky.hlsl` (dump3.txt:45740-46391),
so the `tools\sync_sky_shader.py` generator is currently in sync and only one of
the two needs to be reviewed.

## 1. Findings index

| # | Severity | File | One-line |
| --- | --- | --- | --- |
| R1 | critical | src\Renderer\Renderer.cpp | `back_buffers` never resized -> OOB write in `Renderer_Init` |
| R2 | critical | src\Renderer\Renderer.cpp | swap-chain desc unusable (`SampleDesc.Count=0`, `Windowed=FALSE`, no `HWND`) |
| R3 | critical | src\Renderer\Renderer.cpp | `g_cmd_list` exported before the command list exists |
| R4 | critical | src\Renderer\Renderer.cpp | no RTV bind, no barriers, no `ExecuteCommandLists`, allocator reset without GPU wait |
| R5 | critical | src\Renderer\Renderer.cpp | `fence_value` incremented twice per frame; unconditional full GPU stall |
| R6 | high | src\Renderer\Renderer.cpp | shutdown leaks/closes wrong handle set, leaves dangling globals |
| R7 | critical | src\Renderer\DebugLineBatcher.cpp | `AddLine` byte-offset used as element index -> VRAM/heap overrun |
| R8 | critical | src\Renderer\DebugLineBatcher.cpp | does not compile (`float4` -> `float3`), include-path mismatch |
| R9 | high | src\Renderer\DebugLineBatcher.cpp | `Map()` on a DEFAULT-heap buffer always fails |
| R10 | critical | src\Renderer\DebugLineBatcher.cpp | `Submit` builds a 0-byte VBV and an invalid IBV |
| R11 | high | src\Renderer\* | whole directory is orphaned dead code, never compiled |
| R12 | high | src\Shaders\v22\AtmosphereSkyV2 / AtmosphereSky | 48x(1+3) volume fetches per half-res pixel; stale header counts |
| R13 | high | src\Shaders\ReHumanSkin.hlsl, ReHumanCloth.hlsl | `-SunDir` negates the light direction used by every other shader |
| R14 | medium | src\Shaders\ReHumanSkin.hlsl, ReHumanCloth.hlsl | no height fog, no underwater branch -> silhouette pop |
| R15 | high | prop/building shader headers | "register layout matches every pipeline" is false; only the root-param index is the contract |
| R16 | high | src\Shaders\v22*\, v22fx\, v22rh\, v22ui\ | 13 V2 shader sets are not compiled or bound by the editor |
| R17 | high | src\Shaders\v22fx\RainV2.hlsl | redefines `SkyParams` semantics -> reading rain out of the underwater flag |
| R18 | high | src\Shaders\v22ui\OverlayV2.hlsl | `cbuffer OverlayV2CB : register(b0)` collides with `FrameCB` |
| R19 | medium | PostProcess.hlsl / PostV2.hlsl | unused `SamplerState LinearSampler : register(s1)` shadows the comparison sampler |
| R20 | medium | src\Shaders\BuildingPBR.hlsl | glass slots pay for the full GGX/shadow stack and discard it |
| R21 | medium | BuildingPBR.hlsl, PropPBR.hlsl | ambient is added twice (135% in shadow) |
| R22 | medium | 6 shaders | `smoothstep(e0, e1, x)` with `e0 >= e1` is undefined in HLSL |
| R23 | medium | 12 shaders | `SkyParams.z` (water-exists) is consumed but undocumented everywhere |
| R24 | medium | 8 files | dead cbuffer fields, dead textures, dead helper functions, unused PSOs |
| R25 | medium | AG3DCommon.hlsli + EditorApp.cpp | wetness is proxied by cloud coverage; `WeatherSystem.wetness` never uploaded |
| R26 | medium | EditorApp.cpp:45586 | grid overlay blended **before** the terrain it should float above |
| R27 | medium | EditorApp.cpp:35945 | `psoParticle` is built from the terrain pixel shader |
| R28 | low | Renderer.cpp / DebugLineBatcher | unused includes, duplicate members, misc hygiene |
| R29 | low | CloudComposite.hlsl | writes `SV_Depth = 1.0` for every out-of-viewport fragment |
| R30 | low | AtmosphereSky.hlsl | `groundY` hardcoded to 0 |
| R31 | low | AG3DCommon.hlsli | 4 parallel sky models; `frac(sin())` hashes lose precision above ~1e5 px |

## 2. Root signature - the real slot contract

`EditorApp.cpp` builds exactly **one** root signature for every pipeline
(dump2.txt:35712-35848) and the shaders' `register(tN)` numbers are only
slot names inside it. The binding that matters is the **root parameter index**:

| HLSL slot | Root param | Kind | Bound to (per pass) |
| --- | --- | --- | --- |
| `b0` Frame | 0 | CBV | `frameCBAddress[frameIndex]` (208 B, 13 x float4) |
| `b1` Object/Post/Simulation | 2 | 32-bit constants, **32 dwords** | `SetGraphicsRoot32BitConstants(2, 32, ...)` |
| `b2` Interaction/Bones | 5 | CBV | `waterInteractionAddress`, `sandInteractionAddress` |
| `b3` FoliagePhysics | 9 | CBV, **vertex visibility** | `foliagePhysicsAddress[frameIndex]` |
| `t0` | 1 | descriptor table | grass / albedo / cloud noise / scene colour / cloud colour / scene depth |
| `t1` | 3 | descriptor table | shadow map / water-sim state / bloom / cloud depth / label atlas |
| `t2` | 4 | descriptor table | height map / bark albedo / micro-normal / weaver / LDR / scene depth |
| `t3` | 6 | descriptor table, **pixel visibility** | cloud noise / paint map / detail mask / **depth texture** |
| `t4` | 7 | descriptor table | terrain paint / bark roughness / water scene colour |
| `t5` | 8 | descriptor table | sand-sim state / bark height / **water scene depth** |
| `t6` | 10 | descriptor table, **pixel visibility** | water-sim state (terrain only) |
| `s0` | static 0 | linear, wrap | `AG3DCommon` `LinearSampler` |
| `s1` | static 1 | **comparison LESS_EQUAL, clamp, white border** | `ShadowSampler` |
| `s2` | static 2 | linear, **clamp** | post-chain `ClampSampler` |

`FrameCB` (`src\Editor\EditorApp.cpp:132-146`, dump2.txt:33198-33212) is 22 `float4`
rows = 352 bytes (three `float4x4` = 12 rows, plus ten `float4` = 10 rows) and is
uploaded with `sizeof(FrameCB)`. The three matrices occupy rows 0-11, so row 12 is
`CameraPos` and row 21 is `viewportRect`; `SkyParams` is row 19. Shaders that declare 21 rows (the legacy layout: no `viewportRect` - RoadPBR, TreeFoliage, ReHumanEye, ReHumanHair) and shaders that declare all 22 (water, cloud composite, post) are both safe, because a cbuffer may be a prefix of the buffer. A 23rd row would be a contract break.

Consequences of this table (the reason R15/R17/R18 matter):

* `t3` means **cloud noise** in BuildingPBR/PropPBR/BuildingV2/Terrain,
  **paint map** in ProceduralWater/WaterV2, **detail mask / sclera / flow noise /
  bark normal** in the ReHuman and foliage shaders, and **scene depth** in
  PostProcess/PostV2. Nothing in HLSL prevents a mismatch: only the
  `SetGraphicsRootDescriptorTable(6, ...)` call in each pass does.
* `t5` means **sand-sim state** for the terrain and **scene depth** for water.
  Same table, different meaning, guarded only by C++.
* `b1` is root **constants** (32 dwords). A `cbuffer` at `b1` must therefore be
  <= 128 bytes, which holds for `ObjectCB` (128 B), `Post` (128 B) and
  `Simulation` (48/64 B). Nothing enforces it: adding a 33rd field to `Post`
  silently starts reading the next shader's constants.

## 3. Frame order (depth-order baseline)

`EditorApp.cpp:45300` onwards:

1. shadow pass (depth-only, `psoShadow`, D32, RTV count 0)
2. scene target bound, colour + depth cleared
3. **sky** (`psoSky`, `DepthEnable=FALSE`, no depth write) - writes z=1.0 that is
   never tested, so the "far-plane depth sorting" comment is accurate but the
   depth value is inert
4. **grid overlay** (`psoLine`, alpha blend, no depth write) - **before terrain**, see R26
5. terrain / grass / trees / sand LOD / roads (opaque, depth write on)
6. ReHuman submeshes (opaque) then props (opaque)
7. buildings (`psoBuilding`, opaque) then **storefront glass**
   (`psoBuildingGlass`, alpha blend, depth test on, no depth write)
8. scene colour -> viewport-limited copy, depth -> read-only SRV
9. **water** (`psoWater`, alpha blend, depth test on, no depth write, reads
   scene colour + scene depth)
10. sand particles (`psoParticle`, alpha blend)
11. cloud raymarch into 2 half-res targets, then cloud resolve
    (`psoCloudComposite`, alpha blend, `SV_Depth` + `LESS_EQUAL`)
12. post: bright -> downsample x3 -> upsample x3 -> composite -> FXAA -> backbuffer
13. editor overlay (`psoLineDisplay`, display-space, backbuffer)

Opaque/transparent ordering is respected with one exception (R26). The water and
cloud passes correctly re-read the depth buffer after it became read-only
(dump2.txt:46140-46184, 46320-46411), and the cloud resolve guards each of its
5 tent taps with its own depth compare (CloudComposite.hlsl:46530-46559), which
is the right fix for the "cloud inside the building" artefact.


## 4. Findings in detail

### R1 (critical) `Renderer_Init` indexes an empty vector

`F:\AG3D\AG3dC++\src\Renderer\Renderer.cpp` - dump3.txt:45647-45653

```cpp
for (uint32_t i = 0; i < g_d3d12.back_buffer_count; ++i) {
    hr = g_d3d12.swap_chain->GetBuffer(i, IID_PPV_ARGS(&g_d3d12.back_buffers[i]));
```

`back_buffers` is a `std::vector<ComPtr<ID3D12Resource>>` that is never resized
(dump3.txt:45678). `back_buffers[i]` on an empty vector is undefined behaviour
and `IID_PPV_ARGS(&vec[i])` takes the address of a ComPtr whose storage is not
there, so the swapchain writes a raw interface pointer through a dangling
pointer. In practice: either immediate UB in a debug build or a silently lost
resource that `Renderer_Shutdown` cannot release.

Fix: `g_d3d12.back_buffers.resize(g_d3d12.back_buffer_count);` before the loop
(and assign a local `ComPtr` first, then move).

### R2 (critical) the swap-chain descriptor can never succeed

dump3.txt:45622-45630

```cpp
DXGI_SWAP_CHAIN_DESC swap_chain_desc = {};     // everything zero
swap_chain_desc.BufferCount = 2;
swap_chain_desc.BufferDesc.Width = width;
...
swap_chain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
swap_chain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
hr = factory->CreateSwapChain(g_d3d12.command_queue.Get(), &swap_chain_desc,
                              &g_d3d12.swap_chain);
```

Zero-init leaves `SampleDesc.Count = 0` (must be >= 1), `SampleDesc.Quality = 0`
(ok), `Windowed = FALSE` (fullscreen exclusive on a windowed engine),
`OutputWindow = nullptr` (`CreateSwapChainForHwnd` needs a real HWND and the
function's own `hwnd` parameter is never used), `BufferDesc.RefreshRate` and
`Scaling`/`AlphaMode` unset. `CreateSwapChain` returns `E_INVALIDARG` before any
of the code after it runs.

Fix: fill `OutputWindow = hwnd`, `Windowed = TRUE`, `SampleDesc = {1, 0}`, set
`BufferDesc.Format`/`RefreshRate`/`Scaling`, and prefer
`IDXGIFactory4::CreateSwapChainForHwnd` + `IDXGISwapChain3` (the member is
`IDXGISwapChain`, so the editor cannot query `GetCurrentBackBufferIndex()` from
it either - see R5).

### R3 (critical) `g_cmd_list` is exported before it exists

dump3.txt:45655-45659 (export) runs before dump3.txt:45662-45669
(command allocator + command list).

```cpp
g_device = g_d3d12.device.Get();
g_cmd_list = g_d3d12.cmd_list.Get();   // nullptr: cmd_list is created later
```

`g_cmd_list` stays nullptr for the lifetime of the process; every editor
consumer that goes through the global instead of `Renderer_GetCmdList()` gets
null.

Fix: move the global export block after `CreateCommandList`.

### R4 (critical) the frame is never recorded, executed or transitioned

dump3.txt:45702-45732

`Renderer_BeginFrame()` only does `cmd_allocator->Reset()` and
`cmd_list->Reset(allocator, nullptr)`. `Renderer_EndFrame()` goes straight to
`Present()`:

* nothing ever calls `OMSetRenderTargets`, so the back buffer is never bound
  and no clear happens;
* no `D3D12_RESOURCE_BARRIER_TYPE_TRANSITION` from `PRESENT` to
  `RENDER_TARGET` (and none back after the draw);
* `cmd_list->Close()` and `queue->ExecuteCommandLists()` are missing entirely,
  so `Present()` presents whatever a previous frame submitted;
* `cmd_allocator->Reset()` is issued without waiting for the GPU to finish the
  recording that used it (the only fence wait is *after* Present). With
  `kFrameCount = 2`-style allocation this is a TDR/`DEVICE_REMOVED` generator
  rather than a theoretical bug.

Fix: in `BeginFrame` - wait for `frameIndex+1`, reset the allocator, reset the
list, bind the RTV for the current back buffer, transition the back buffer to
`RENDER_TARGET`, `RSSetViewports/ScissorRects`; in `EndFrame` - transition back
to `PRESENT`, `Close()`, `ExecuteCommandLists`, `Present`, signal the fence.

### R5 (critical) `fence_value` is advanced twice per frame

dump3.txt:45718-45730

```cpp
uint64_t wait_value = g_d3d12.fence_value + 1;
g_d3d12.command_queue->Signal(g_d3d12.fence.Get(), wait_value);
g_d3d12.fence_value = wait_value;
...
g_d3d12.frame_index++;
g_d3d12.fence_value++;          // <-- second increment
```

The CPU value runs one ahead of the GPU's. On the next frame the
`GetCompletedValue() < wait_value` test compares against a value the GPU has not
been asked to reach, so either the wait blocks forever or the frame proceeds
against an unretired allocator.

Secondary: `Renderer_EndFrame` waits for the GPU on **every** frame with
`sync_interval = 0` (immediate present). That removes all pipelining; on the
target budget of 33.3 ms it costs a full extra frame of latency per frame and
must not be in a shipping loop.

Fix: delete the second increment, and move the wait into `BeginFrame` guarded by
`frameIndex` so the renderer can run N frames in flight.

### R6 (high) shutdown leaves dangling globals and an unreset swap chain

dump3.txt:45690-45700 - `g_device`, `g_cmd_list`, `g_rtv_heap`,
`g_command_queue`, `g_rtv_desc_size` are never nulled; `fence_event` is closed
but `fence` is reset before the queue drains; `swap_chain` is released while it
may still be fullscreen. `g_d3d12.dsv_heap` is `Reset()` although it was never
created (no DSV exists anywhere in `Renderer_Init`, despite the swap chain
claiming to be a renderer).

Fix: drain + null the globals, `SetFullscreenState(FALSE, nullptr)` before
releasing the swap chain, drop the dead `dsv_heap.Reset()`.

### R7 (critical) `DebugLineBatcher::AddLine` writes out of bounds

dump3.txt:45510-45535

```cpp
uint32_t offset = current_vertex_count * vertex_stride;   // BYTES
...
DebugVertex* verts = (DebugVertex*)vtx_ptr;
verts[offset].pos      = float4(a.x, a.y, a.z, 1.0f);
verts[offset].color    = color;
verts[offset + 1].pos  = float4(b.x, b.y, b.z, 1.0f);
verts[offset + 1].color= color;
```

`vertex_stride` is `sizeof(DebugVertex)` (28), so `offset` is a byte offset used
as an **element** index: the first line writes elements 0/1 (correct by
accident), the second writes elements 56/57, the third 112/113, ... For
`max_lines = N` the buffer holds `2*N` elements, so the second line already
writes 784 bytes past a 168-byte buffer and every subsequent line is worse. This
is a linear overrun of a committed resource, i.e. exactly the class of bug that
triggers `0xC0000374` / `DEVICE_REMOVED`.

Fix:

```cpp
DebugVertex* dst = verts + current_vertex_count;
dst[0].pos   = a;      // float3 members, not float4
dst[0].color = color;
dst[1].pos   = b;
dst[1].color = color;
current_vertex_count += 2;
```

### R8 (critical) `DebugLineBatcher.cpp` does not compile

* dump3.txt:45527 / 45529 assign `float4(...)` to `DebugVertex::pos`, which is a
  `float3` (declared at dump3.txt:45402).
* `D3D12Device.h:45402-45403` uses `float3`/`float4` but only includes
  `../../Core/Math/AGMath.h`; `DebugLineBatcher.cpp:45435` then includes
  `<AGMath.h>` with angle brackets, which will not resolve on any MSVC include
  path used by this project.
* `D3D12Device.h:45410` and `:45419` both create index-buffer members
  (`index_buffer` and `index_buffer_raw`) for the same buffer.

Consequence: any attempt to add `src\Renderer` to `CMakeLists.txt` fails the
build on day one, which is why R11's dead status hides R1-R10.

### R9 (high) `AddLine` maps a DEFAULT-heap buffer

dump3.txt:45452-45455 creates `vertex_buffer` with
`CD3D12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT)`, then dump3.txt:45517 calls
`vertex_buffer->Map(...)`. `ID3D12Resource::Map` is only valid on `UPLOAD` or
`READBACK` heaps, so it returns `E_INVALIDARG`/`E_FAIL` and `AddLine` returns
false for every line even after R7 is fixed - the debug line layer silently
never draws.

Fix: create the vertex buffer in `D3D12_HEAP_TYPE_UPLOAD` (persistently mapped,
written from the CPU, as a line batcher should be).

### R10 (critical) `Submit` builds a zero-byte VBV and an invalid IBV

dump3.txt:45542-45553

```cpp
UINT stride = vertex_stride;
UINT offset = 0;
cmd->IASetVertexBuffers(0, 1, &D3D12_VERTEX_BUFFER_VIEW{
    vertex_buffer->GetGPUVirtualAddress(), stride, offset});   // SizeInBytes = 0
cmd->IASetIndexBuffer(&D3D12_INDEX_BUFFER_VIEW{
    index_buffer_raw->GetGPUVirtualAddress(), index_stride, 0}); // SizeInBytes=4, Format=UNKNOWN
cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
cmd->DrawInstanced(current_vertex_count, 1, 0, 0);            // ignores the IBV
```

`D3D12_VERTEX_BUFFER_VIEW` is `{BufferLocation, SizeInBytes, StrideInBytes}`, so
the third field receives `0` and nothing is rendered.
`D3D12_INDEX_BUFFER_VIEW` is `{BufferLocation, SizeInBytes, Format}`, so the
index buffer is declared as 4 bytes of `DXGI_FORMAT_UNKNOWN` - an invalid
combination that the debug layer rejects and that can remove the device. The
`DrawInstanced` call ignores the index buffer anyway, making the IBV pure
liability.

Fix: build proper views (`{addr, vb_size, stride}` / `{addr, ib_size, DXGI_FORMAT_R32_UINT}`)
and either drop the index buffer and keep `DrawInstanced`, or fill the index
buffer with `0,1,2,3,...` and use `DrawIndexedInstanced(current_vertex_count,...)`.

### R11 (high) `src\Renderer` is orphaned dead code

Repo-wide, nothing references `Renderer_Init`, `Renderer_Shutdown`,
`Renderer_BeginFrame`, `Renderer_EndFrame`, `Renderer_GetCmdList`,
`CompileHLSL`, `CompileComputeShader`, `CreateRootSignature`, `CreateGraphicsPSO`
or `DebugLineBatcher`. The only related symbol is a stale forward declaration
(`EditorMain.cpp`, dump3.txt:34729 `struct DebugLineBatcher;`) whose comment
claims the renderer lives in "Renderer.cpp .global scope". The real renderer is
built inline inside `EditorApp::Impl` (dump2.txt:34011-36360, 45200-46900), which
maintains its own device/queue/fence/swapchain/RTV/DSV/root signature/PSOs.

Because nothing compiles it, R1-R10 are invisible: the one file in the tree that
a new engineer would read to learn "how does this engine talk to D3D12" is 100%
unverified and wrong in 10 places.

Fix (choose one):
* **Preferred:** delete `src\Renderer\*` and fix `EditorMain.cpp`'s forward
  declaration, leaving `EditorApp.cpp` as the single D3D12 owner; or
* add a `Renderer` CMake target that compiles these three files (which forces
  R8 to be fixed) and then wire the editor onto it, so there is exactly one
  device owner.

Either way, do not leave a second, divergent D3D12 bootstrap in the tree.

## 5. Shader findings

### R12 (high) cloud raymarch per-pixel cost

`AtmosphereSky.hlsl` - dump3.txt:46055-46092

```hlsl
const int stepCount = 48;
...
const int lightStepCount = 3;
const float lightStepSize = cloudThickness / (float(lightStepCount) * max(sunDir.y, 0.25f));
```

Every cloud pixel that has any density pays `stepCount * (1 + lightStepCount)` =
up to **192 `Texture3D` fetches**, each with `frac()`-wrapped coordinates, plus
the `[unroll]` inner loop and two `exp()` per sample. The half-resolution
buffer does not change the fetch count per pixel - only the pixel count.

At 1920x1080 half res (0.52 Mpx) x 192 fetches = ~100 M fetches per frame, i.e.
~3 G/s at 30 FPS. A 3D volume fetch on RDNA 3.5 / Series S class hardware is
roughly 4-8x a 2D fetch, so this single pass is on the order of the entire
33.3 ms frame budget by itself whenever the camera sees cloud.

Stale documentation in the same file: dump3.txt:45745 says "56-step view march"
and :45746 says "Six sunward extinction samples". Both are wrong (48 / 3), which
is how the cost estimate in `docs\SHADERS_v22FX.md` and the bench harness got out
of date.

Fix (in cost order):
1. early-out the whole march when the first few samples report
   `baseShape` below threshold for a contiguous run (a cheap "is there anything
   to light" test);
2. make `stepCount` / `lightStepCount` quality-tier constants driven from a
   cbuffer row (24/2 low, 32/3 medium, 48/3 cinematic) instead of literals;
3. march the light ray from the *top* of the layer downward and stop at the
   first opaque sample (clouds are self-shadowing from above);
4. correct the header comment and add the real fetch count to
   `tools\v22\shader_matrix.py` output so the bench can flag regressions.

### R13 (high) ReHuman shaders negate `SunDir`

`ReHumanSkin.hlsl` dump1.txt:39735 and `ReHumanCloth.hlsl` dump1.txt:39393:

```hlsl
const float3 lightDirection = normalize(-SunDir.xyz);
```

Every other shader treats `SunDir` as the direction **to** the light
(`BuildingPBR.hlsl:38012`, `PropPBR.hlsl:39124`, `TreeFoliage.hlsl`,
`RoadPBR.hlsl`, `AtmosphereSky.hlsl:46373`, `ReHumanEye.hlsl`, `ReHumanHair.hlsl`).
The negation flips the lit hemisphere and the whole half-vector frame: a
character standing in front of a sunlit wall is shaded as if illuminated from
behind, and the sheen/aniso/specular lobes point the wrong way.

Fix: use `normalize(SunDir.xyz)` in both files. (If a particular character asset
was authored against the flipped convention, fix the asset, not the shader - the
engine has one sun.)

### R14 (medium) ReHuman shaders have no fog and no underwater branch

`ReHumanSkin.hlsl` dump1.txt:39686-39794 and `ReHumanCloth.hlsl`
dump1.txt:39348-39445 return `float4(color, 1.0f)` with no `HeightFog`,
no `FogSkyRadiance`, and no `SkyParams.y > 0.5` underwater term. PropPBR
(dump1.txt:39054-39066, 39060-39066), BuildingPBR (dump1.txt:37981-37992,
38182-38188) and TreeFoliage all have both.

Visible result: a character at 200 m cuts a hard silhouette against the horizon
fog, and when the camera goes underwater the character stays lit while the whole
world turns teal.

Fix: hoist `ApplyPropFog`-equivalent code (fog + underwater) from `AG3DCommon.hlsli`
and call it from all four ReHuman shaders. Keep the skin albedo clamp
(dump1.txt:39712) - that part is intentional.

### R15 (high) shader headers assert a shared register layout that does not exist

`BuildingPBR.hlsl` dump1.txt:37451-37452:

> "Register layout matches every other editor pipeline: b0 Frame, b1 Object as
> 32-bit root constants, t0 albedo, t1 shadow map, t3 cloud noise, s0/s1."

`PropPBR.hlsl` dump1.txt:38817-38819:

> "The register layout has to match the terrain shader exactly: the editor uses
>  one root signature for every pipeline, and the object data is passed as root
>  32-bit constants at b1."

Both statements are false for the shader set that actually exists:

* `t0` = Albedo (13 files) / CloudNoiseTexture (4) / SceneColor (2) /
  CloudColor (1) / SceneDepth (1)
* `t1` = ShadowMap (17) / WaterSimulationState, PreviousState (3) /
  BloomTexture (2) / CloudDepth (1) / LabelAtlas (1)
* `t2` has 8 distinct meanings (HeightMap, WeaveNormal, MicroNormal, CardAlpha,
  BarkAlbedo, IrisTexture, LdrColor, SceneDepth, TerrainHeightMap)
* `t3` = CloudNoiseTexture (4) / PaintMap (2) / **DepthTexture (2)** /
  DetailMask, ScleraTexture, FlowNoise, BarkNormal (4)
* `t5` = SandSimulationState (1) / **SceneDepthTexture (1)**
* `b1` = Object / Post / Simulation / CB_PerWeather
* `b2` = Interaction (water, water-sim, sand-sim) / Bones (ReHuman)

The only thing that keeps this from exploding is the root parameter index in
`EditorApp.cpp` (see section 2). A new pipeline that copies the HLSL register
numbers from a neighbour will silently bind the wrong texture, and no compiler,
no dxc run and no PSO creation will catch it.

Fix: (a) rewrite both header comments to say "the contract is the root parameter
index in `EditorApp.cpp`, not the HLSL register"; (b) add the table from
section 2 as a comment block in `AG3DV22Common.hlsli`; (c) add a CI script that
parses each shader's `register(...)` set and diffs it against a per-pass
allow-list.

### R16 (high) `v22/v22fx/v22rh/v22ui` are orphaned shader forks

`EditorApp.cpp:35623-35710` compiles exactly 13 HLSL files: Terrain, PropPBR,
BuildingPBR, TreeFoliage, RoadPBR, ProceduralWater, WaterSimulation,
TerrainSandSimulation, AtmosphereSky, CloudComposite, Overlay, PostProcess and
the four ReHumanSkin/Eye/Hair/Cloth. None of the following is ever compiled or
bound:

`v22\AtmosphereSkyV2.hlsl`, `v22\WaterV2.hlsl`, `v22\BuildingV2.hlsl`,
`v22\PostV2.hlsl`, `v22fx\ExplosionV2.hlsl`, `v22fx\ParticleV2.hlsl`,
`v22fx\MuzzleFlashV2.hlsl`, `v22fx\RainV2.hlsl`, `v22rh\SkinV2.hlsl`,
`v22rh\HairV2.hlsl`, `v22rh\EyeV2.hlsl`, `v22rh\ClothV2.hlsl`,
`v22ui\OverlayV2.hlsl`.

Each is a fork of a live shader, so every behavioural fix in round 1
(ACES single-pass, HBAO-lite, CAS clamp, Beer-Lambert water, interior mapping)
now has to be applied twice, and the two copies have already diverged in
convention (see R17/R18). `docs\AUDIT_v22.md:4352,4427` states the v22rh files
"are not HLSL" and "do not wire v22rh yet" - that statement is **stale**: the
current `SkinV2.hlsl`/`EyeV2.hlsl` in dump1.txt:42231-43016 are ordinary HLSL
with cbuffers and entry points, so the audit's own recommendation ("do not wire
it") no longer matches the code.

Fix: pick one owner per feature. Recommended: make the `v22*` set the live set
(it is the newer convention), delete the legacy `AtmosphereSky.hlsl` /
`ProceduralWater.hlsl` / `ReHumanSkin.hlsl` / `ReHumanCloth.hlsl` /
`ReHumanHair.hlsl` / `ReHumanEye.hlsl` / `BuildingPBR.hlsl` / `PostProcess.hlsl`
pair-wise duplicates, and regenerate `SkyShaderSource.h` from the survivor.
Until then, add a generator or a CMake gate that fails when a V2 file drifts
from its live counterpart.

### R17 (high) `RainV2.hlsl` redefines `SkyParams`

`v22fx\RainV2.hlsl` dump2.txt:48015:

```hlsl
float4 SkyParams;   // x=sky intensity, y=rain intensity (0..1), z=wind.x, w=wind.z
```

`EditorApp.cpp:45214` fills the same four channels as:

```cpp
frame.skyParams = {1.0f, underwater ? 1.0f : 0.0f,
                   water.exists ? 1.0f : 0.0f, environmentCloudCoverage};
```

and every live shader reads `.x` = sky intensity, `.y` = underwater,
`.z` = water-exists, `.w` = cloud coverage. Wiring `RainV2` today therefore
reads "rain intensity" from the **underwater flag** (0 or 1) and "wind" from the
**water-exists flag**: the rain field would either be permanently on or
permanently off, with a wind vector drawn from a boolean. Because nothing
compiles this file today, the bug is latent and will ship the moment someone
wires it.

Fix: use the global `SkyParams` layout, and put rain intensity in a separate
channel that nothing else owns - e.g. `Object::Extra2.w` (currently unused by
every material except cloth) or a new row of the `Post`/`Simulation` block.

### R18 (high) `OverlayV2.hlsl` puts its own cbuffer at `b0`

`v22ui\OverlayV2.hlsl` dump3.txt:51557: `cbuffer OverlayV2CB : register(b0);`

Root parameter 0 is the `FrameCB` CBV (EditorApp.cpp:45297). When OverlayV2 is
wired, its shader will reinterpret the 352-byte `FrameCB` (matrices, sun, fog)
as `OverlayV2CB` (viewport, brush, pulse parameters): every gizmo transform
becomes garbage. OverlayV2 is also the only file in the tree that declares
`t0 = SceneDepth` and `t1 = LabelAtlas`, so it needs its own bind list anyway.

Fix: move `OverlayV2CB` to `b1` (32 root constants are available and the block
fits), or add a dedicated CBV root parameter for it. Do not reuse `b0`.

### R19 (medium) unused `s1` sampler declaration in the post chain

`PostProcess.hlsl` dump3.txt:46885 and `PostV2.hlsl` dump2.txt:47086 both declare
`SamplerState LinearSampler : register(s1);`. The root signature's static
`samplers[1]` is the **comparison** sampler
(`D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT`, `LESS_EQUAL`, border
`OPAQUE_WHITE`; EditorApp.cpp:35794-35806).

I verified this is currently harmless: `PostProcess.hlsl` uses `ClampSampler`
(s2) in all 55 sample sites and `LinearSampler` (s1) in zero, so the compiler
drops the declaration and no slot is taken. `PostV2.hlsl` likewise. It is
nevertheless a live trap - copying that line into a shader that actually calls
`Sample()` on it binds the comparison sampler to a non-comparison `Sample`,
which the D3D12 debug layer flags as corruptive and which returns the white
border colour outside [0,1].

Fix: delete the unused declaration from both files (or move it to `s0`).



## 6. Medium and low findings

### R20 (medium) BuildingPBR pays the full BRDF for glass it discards

`BuildingPBR.hlsl` dump1.txt:38018-38019 evaluates `SampleBuildingShadow`
(8 comparison taps) plus `BuildingCloudShadow` (1 volume fetch), dump1.txt:38022
`HemisphereAmbient`, and dump1.txt:38181-38201 the whole GGX/Smith/diffFresnel
stack for **every** slot, including slots 1 and 5 whose result is overwritten at
dump1.txt:38206-38209 (`colour = glassFinal;`). Glass covers a large share of a
city's screen area and is exactly the material where the discard is 100%
predictable.

Fix: after the slot switch, early-out for slots 1/5 and compose the glass path
(fresnel + interior + fog) directly; the shadow/ambient/GGX block is dead work
there.

### R21 (medium) ambient is counted twice

`BuildingPBR.hlsl`:

* dump1.txt:38198-38200: `albedo * (SunColor.rgb*NdotL*shadow + ambient*aoMul) * diffFresnel / PI`
  - the full ambient is applied even where `shadow == 1` (direct sun) *and*
  where `shadow == 0`;
* dump1.txt:38212: `colour += albedo*ambient*aoMul*(1.0f-shadow)*0.35f;`
  - ambient is added a second time in shadow.

`PropPBR.hlsl` dump1.txt:39153 and :39156 is the identical pattern. Shadowed
areas receive 1.35x ambient and fully sunlit areas 1.0x, which is not
physically wrong enough to notice but breaks any attempt to relight the scene
consistently.

Fix: fold the fill light into the ambient term once, e.g.
`ambient * (1.0f + 0.35f*(1.0f-shadow))`.

### R22 (medium) reversed `smoothstep` edges are undefined in HLSL

Six call sites pass `edge0 >= edge1`:

| file | dump line | code |
| --- | --- | --- |
| BuildingPBR.hlsl | 37737 | `smoothstep(0.015f, 0.055f, bf.x)` reversed at 37739 `smoothstep(1.0f, 0.945f, bf.x)` |
| BuildingPBR.hlsl | 37809 | `smoothstep(0.94f, 0.52f, cellUV.y)` |
| BuildingPBR.hlsl | 37864 | `smoothstep(0.0f, 0.028f, ...)` (edge0 == edge1 == 0 case) |
| BrushedMetal (BuildingPBR) | 37961 | `smoothstep(0.02f, 0.0f, ...)` |
| PostProcess.hlsl | 47396 | `smoothstep(angularRadiusPixels*0.8f, ...*1.2f, d)` (fine) |
| OverlayV2.hlsl | 51610 | `smoothstep(start, end, dist)` with runtime start/end |

The MS HLSL documentation states that if `edge0 >= edge1` the result is
undefined. FXC and DXC both currently compile `saturate((x-e0)/(e1-e0))` which
happens to behave as a reversed ramp, but no backend is required to, and the
SPIR-V/`-spirv` path in `tools\v22e\dxc_matrix_fallback.py` does not preserve
it.

Fix: replace every reversed pair with `1.0f - smoothstep(e1, e0, x)`. Add a grep
gate to `tools\validate_shaders.py`.

### R23 (medium) `SkyParams.z` is consumed but documented nowhere

`AtmosphereSky.hlsl` dump3.txt:46303 gates the far-ocean reflection on
`SkyParams.z > 0.5f`, and `EditorApp.cpp:45214` fills it with
`water.exists ? 1.0f : 0.0f`. Every shader-side comment for that row says only
"x=intensity, y=underwater" (dump1.txt:37470, 38259, 38837, 39194, 39469, 41030,
41752) and `FrameCB`'s own comment says only "x=intensity"
(dump2.txt:33209). Only `v22rh\SkinV2.hlsl` (dump1.txt:42643),
`v22rh\EyeV2.hlsl` (dump1.txt:42293) and `Terrain.hlsl` (dump3.txt:48309)
document all four channels - proof that the correct convention was already
written down and then not propagated.

Fix: one canonical comment block (x=intensity, y=underwater, z=water-exists,
w=cloud-coverage) pasted into every `Frame` cbuffer.

### R24 (medium) dead cbuffer fields, dead textures, dead functions, dead PSOs

Declared but never read (each one costs a descriptor-table slot or a
misleading contract):

* `BuildingPBR.hlsl:37479` - `float4 Extra2; // building seed / night factor
  (unused by default)` - `.y` *is* read at dump1.txt:38036 (`litBias`), so the
  comment is wrong and `.x/.z/.w` are dead.
* `BuildingPBR.hlsl:474` (`SkyParams.x` intensity) - never read.
* `ProceduralWater.hlsl:38260-38261` - declares `LightViewProj` and
  `ShadowParams` in `Frame`, never uses them.
* `ReHumanCloth.hlsl:39217` - `Texture2D DetailMask : register(t3)` declared and
  never sampled; `EditorApp.cpp:45880-45881` binds a white texture to root 4
  (t2 = WeaveNormal, also unused by the editor) and root 6 (t3 = DetailMask) for
  every character submesh, i.e. two wasted descriptor-table binds per submesh.
* `AtmosphereSky.hlsl:45886-45911` - `SunDisk()` is dead (the disc is composited
  in `PostProcess.hlsl`), carrying ~40 lines and five `pow()` chains.
* `ReHumanSkin.hlsl:39643-39684` - `SubsurfaceApprox`, `SkinSpecular`,
  `FresnelSchlick`, `D_GGX`, `HemisphereAmbient` are all uncalled. Note
  `HemisphereAmbient` also **name-collides** with `AG3DCommon.hlsli:37052`; the
  file only avoids the error because it does not include the common header.
* `PostProcess.hlsl:46885` / `PostV2.hlsl:47086` - unused `LinearSampler`.
* `EditorApp.cpp:34039-34042` - `psoReHumanSkinSkinned`, `psoReHumanEyeSkinned`,
  `psoReHumanHairSkinned`, `psoReHumanClothSkinned` are created and never
  selected (dump1/2 EditorApp.cpp:45831-45876 always picks the unskinned PSO and
  the comment at :45790 says the vertex layout has no BLENDINDICES). Because
  root parameter 5 (`b2` Bones) is then never bound in the main pass, selecting a
  skinned PSO would trip the D3D12 debug layer's "unbound root parameter" error
  and sample uninitialised memory.
* `src\Renderer\Renderer.cpp:45567` - `#include <optional>` unused;
  `D3D12Device.h:45410/45419` - two index-buffer members for one buffer.

Fix: delete them, and extend `tools\validate_shaders.py` with two checks:
"every declared `Texture2D/Texture3D`/`SamplerState` is sampled" and "every
declared cbuffer field is read" (a simple identifier-count scan is enough to
catch regressions).

### R25 (medium) wetness is proxied by cloud coverage

`AG3DCommon.hlsli:37020-37030` documents that `WeatherSystem.wetness` is not
wired into `FrameCB`, so the shaders use
`saturate(smoothstep(0.40f, 0.95f, cloudCoverage))` (`WeatherWetness01`) as the
wetness signal. `EditorApp.cpp:46949` confirms it. Consequences:

* a material only gets wet once the sky is ~40% overcast, and dries instantly
  when the preset flips back, instead of accumulating/draining with the rain;
* `SkyParams.w` is `environmentCloudCoverage`, so the "rain ripples/foam"
  features in `ProceduralWater.hlsl:38564-38576` are driven by cloud, not rain.

Fix: add a wetness row to `FrameCB`. `FogParams.x` (water level) is already
claimed by the water shader, so use a new `float4` - the cbuffer has room and
the upload is `sizeof(FrameCB)`.

### R26 (medium) the grid overlay is blended before the terrain

`EditorApp.cpp:45586-45594` draws `psoLine` (alpha blend, no depth write) as
pass **4**, before terrain/roads/props/buildings/water. Every later opaque pass
writes colour with `DepthFunc = LESS_EQUAL` and depth write on, and the grid
wrote no depth, so the grid is overwritten everywhere opaque geometry exists
and only survives in the empty sky.

Fix: move the grid after the opaque pass (like the editor overlay at
`EditorApp.cpp:46821`) and give it a depth-tested PSO variant, or keep it where
it is and accept that it is a *terrain-masked* grid (in which case comment it).

### R27 (medium) `psoParticle` is the terrain pixel shader

`EditorApp.cpp:35945-35948` builds the "sand particle pipeline" from
`terrainVS`/`terrainPS`. `Terrain.hlsl:728 PSMain` evaluates sand voronoi
clumps + stochastic relief + the 6-texture terrain stack + 8-tap shadow + cloud
march, and `Terrain.hlsl:1057` even does `clip(-1.0f)`. Dust quads and sand
octahedra therefore pay the landscape cost, which is precisely what
`PropPBR.hlsl`'s header (dump1.txt:38798-38815) says must never happen again.

Fix: build the particle PSO from PropPBR, or a dedicated additive billboard
shader.

### R28-R31 (low)

* **R28** `Renderer.cpp` hygiene: unused `<optional>`; `D3D12Device.h` has two
  index-buffer members; `RootSignatureDesc`/`PSODesc` (D3D12Device.h:45370-45385)
  describe a root signature that the real one does not have
  (`use_primitive_id`, `num_descriptor_ranges`, `blend_independent_blend` are
  all unused by `CreateRootSignature`/`CreateGraphicsPSO`, which are not defined
  anywhere in the dumps).
* **R29** `CloudComposite.hlsl:46501` writes `output.depth = 1.0f` for every
  out-of-viewport fragment. Only correct because the depth buffer is cleared to
  1.0 and the PSO uses `LESS_EQUAL`; if the clear value or the comparison ever
  changes, the viewport border starts occluding cloud.
* **R30** `AtmosphereSky.hlsl:46276` hardcodes `groundY = 0.0f` and
  dump3.txt:46367 passes `0.0f` again. The cloud shell is anchored to absolute
  y = 0, so on high-altitude terrain the shell intersection and the height ramp
  drift.
* **R31** `AG3DCommon.hlsli` now carries four sky models (`SkyRadiance` :37161,
  `FogSkyRadiance` :37261, `SingleScattering`/`MultipleScattering` :37390-37424
  and `SkyAtmosphere` in AtmosphereSky.hlsl :45819) with different constants, so
  the horizon seams that motivated `FogSkyRadiance` in the first place are now
  reproduced against a *third* model. Also `Hash21`/`HashGrain`/`Hash31` use
  `frac(sin(dot(...)))`, which loses all precision once the pixel coordinate
  exceeds ~1e5 (4K panels, wide multi-monitor) - quantise the input.

## 7. Per-pixel cost summary (worst offenders first)

| shader | dumps | per-pixel cost | verdict |
| --- | --- | --- | --- |
| AtmosphereSky PSCloud | dump3:46094-46230 | up to 192 `Texture3D` fetches + 2 `exp` each | budget risk (R12) |
| Terrain PSMain | dump3:48571 | sand voronoi/relief + 6 texture fetches + 8-tap comparison shadow + cloud march + FBM detail | acceptable but only for terrain (R27) |
| PostProcess PSComposite | dump3:47462 | SSAO (dump3:47210) 8x2 depth taps + 4 normal taps + 3 CA taps + 9 CAS taps + bloom + sun/moon disc + god rays + DoF | heavy, documented, full-res only |
| BuildingPBR PSMain | dump1:37994 | 8-tap shadow + volume cloud + 4-octave micro-normal + brick/tile/metal detail + interior parallax | acceptable for solids, wasted for glass (R20) |
| ProceduralWater PSMain | dump1:38552 | 10-step depth-traced reflection + 3-step cloud shadow + Beer-Lambert + FBM x5 | acceptable (fades with `fresnel`) |
| PropPBR PSMain | dump1:39067 | 4-tap triplanar albedo + 3 `ValueNoiseD` + shadow + 2-step cloud | good, this is the model to copy |
| ReHumanSkin PSMain | dump1:39686 | 5 FBM/ValueNoise + 3 texture fetches + shadow | acceptable once R13/R14 are fixed |
| ReHumanCloth PSMain | dump1:39348 | 4 x 4-octave FBM + weave + shadow | borderline for a full-body character |
| v22fx Explosion/Particle/MuzzleFlash/Rain | dump2-3 | alpha-blended billboards, no depth | cheap - but see R16/R17 |

## 8. SM 5.0 conformance

No `WaveActiveOp`, `RayQuery`, `GetAttributeAtVertex`, `SampleCmp` misuse,
non-constant loop bound with texture indexing, or SM 6.0 intrinsic was found.
Everything compiles under `ps_5_0`/`vs_5_0` (all `CreateShaderFromFile` targets
are `*_5_0`), and `[unroll]`/`[loop]` are used correctly. The two things that
are *almost* violations:

* `Terrain.hlsl` (dump3:48503) loops `for (int i = 0; i < (int)FoliageParameters.z; ++i)`
  with `FoliageColliders[i]`. Dynamic indexing into a **cbuffer** is legal in SM
  5.0, but the loop bound comes straight from GPU-writable memory: if
  `foliagePhysics.colliderCount` is ever left unclamped on the CPU
  (`EditorApp.cpp:41374-41408` clamps with `count >= kMaxFoliageColliders`, which
  is correct today), a larger value becomes a very long or unbounded loop and a
  GPU hang. Add `min(FoliageParameters.z, 64.0f)` in the shader as a belt-and-
  braces clamp.
* Reversed `smoothstep` (R22) is not a feature-level violation but is undefined
  per the HLSL spec and is the only portability landmine left in the set.

## 9. Round 2 security pass

Checked for the classes that matter in a D3D12/shader pipeline:

* **No host-side buffer arithmetic from shader output.** All vertex/index
  uploads come from CPU-generated meshes with `Reserve`/`resize` before the
  loop (checked in `LPPE.cpp`, `ModelHierarchy.cpp`, `EditorApp.cpp` mesh paths).
* **All `Map`/`Unmap` pairs are balanced** and every mapped write is bounded by
  the size passed to `CreateUploadResource` (EditorApp.cpp:36383-36399,
  36390-36397, 34230-34236, 41998-42010).
* **Every `frameIndex` / `submesh` / `entity` index is bounds-checked** with
  `frameIndex < kFrameCount` (EditorApp.cpp:36891, 36987, 41174, 41516,
  42416, 42549). No unchecked `operator[]` on `frameCBMapped`, `frameCBAddress`,
  `foliagePhysicsMapped`, `waterInteractionMapped`.
* **No path reads from the network, from a user-supplied file name, or from an
  archive without validation.** `LoadTexture` goes through `stbi_load`;
  `ProjectSerializer` section ranges are validated (round 1).
* **New in this round (low, but real):** `Terrain.hlsl`'s cbuffer-driven loop
  bound (section 8) and `DebugLineBatcher`'s byte/element confusion (R7) are the
  only two memory-safety defects found. There is *no* unsafe `reinterpret_cast`
  of CBV data, no raw `memcpy` of a texture row, and no `char*` string handling
  in the shader-adjacent code.
* **Not a security issue but flagged:** `EditorApp.cpp` still shows the
  `MessageBoxA(hwnd, ...)` failure paths (dump2.txt:36118, 36155, 36201) in
  library code. They block a headless/CI run from reporting a clean failure.

## 10. Prioritised fix plan

Round A (correctness, must-fix before the next verify):
1. R13 `-SunDir` in ReHumanSkin/ReHumanCloth (one-line, huge visual impact).
2. R26 grid overlay ordering.
3. R22 reversed `smoothstep` (mechanical).
4. R20 BuildingPBR glass early-out.
5. R12 cloud step counts through a quality knob + header correction.

Round B (maintainability):
6. R11 decide `src\Renderer`'s fate (delete or compile).
7. R16 make one shader set canonical and delete the fork.
8. R17/R18 fix `SkyParams` and `b0` before the V2 set is wired.
9. R15 rewrite the two misleading header comments and add the root-param table.
10. R24 delete dead fields/functions/PSOs; extend `validate_shaders.py`.

Round C (quality):
11. R25 upload `wetness` into `FrameCB`.
12. R21 fold the double ambient.
13. R27 particle PSO from PropPBR.
14. R23/R31 canonical `SkyParams` comment + one sky model.

## 11. Regression tests

Added in `F:\AG3D\AG3dC++\v22r_b16_tests.cpp`: **111 checks in nine groups**, one
file, no engine headers, builds with any C++20 compiler.

```
cl /std:c++20 /EHsc /W4 v22r_b16_tests.cpp
v22r_b16_tests.exe
```

| # | group | what it locks down |
| --- | --- | --- |
| 1 | `TestDebugLineBatcher` | stride/element arithmetic, VBV and IBV field order (R7, R10) |
| 2 | `TestFrameCb` | 22-row / 352-byte layout, row indices, the 128-byte `b1` cap, the `SkyParams` channel contract (R23, R25) |
| 3 | `TestRootParameterMap` | the register to root-parameter table is injective (R15) |
| 4 | `TestPipelineStates` | every PSO depth / blend / render-target state (R4, R12, R20, R29) |
| 5 | `TestFrameOrder` | opaque/transparent ordering and the grid position (R26) |
| 6 | `TestShaderTextConventions` | light direction, reversed `smoothstep`, `SkyParams` semantics, twin-pair compilation, the `s1` sampler, the wetness proxy (R13, R16, R17, R19, R22, R23, R25) |
| 7 | `TestCloudBudget` | cloud raymarch fetch budget and its linear scaling (R12) |
| 8 | `TestShaderModelSafety` | cbuffer-driven loop-bound clamp, no SM 6.0 / DXR / wave intrinsics |
| 9 | `TestNoDeadBindings` | declared-but-uncalled helpers, declared-but-unsampled textures, the `b2` CBV (R24) |

**Source discovery.** The tests read `src\Shaders\*`, `src\Renderer\*` and
`src\Editor\EditorApp.cpp` from `F:\AG3D\AG3dC++\` (override with
`AG3D_SHADER_ROOT`), and fall back to the three dumps (`AG3D_DUMP_DIR`) when the
tree is absent. The text-level checks degrade to SKIP instead of FAIL when no
source can be found, so the binary is runnable in a bare tree and becomes a hard
gate once the sources are present.

**Expected state today: RED.** The suite reports `111 check(s) run, 11 failure(s)`
and every failure maps 1:1 to an unfixed finding:

```
FAIL: R7   byte offset used as an element index        DebugLineBatcher.cpp:92
FAIL: R7   second line writes past a two-line buffer   DebugLineBatcher.cpp:92
FAIL: R26  grid blended before the terrain             EditorApp.cpp:12521
FAIL: R26  grid belongs after the opaque block
FAIL: R13  normalize(-SunDir.xyz)                      ReHumanSkin.hlsl:287, ReHumanCloth.hlsl:218
FAIL: R22  reversed smoothstep edges
FAIL: R17  SkyParams.y is not the underwater flag      v22fx\RainV2.hlsl:25
FAIL: R19  plain sampler registered at s1              PostProcess.hlsl:74, v22\PostV2.hlsl:43
FAIL: R24  declared-but-uncalled helper x3             SunDisk / SubsurfaceApprox / SkinSpecular / FresnelSchlick / D_GGX
```

Round A of section 10 should turn the first four green; the rest follow with
Rounds B and C. Nothing in this suite needs a GPU - it is a contract and static
gate, so it can run in CI next to `ctest`.

---
---

## 12. Live-source line-number cross-reference

Verified against `F:\AG3D\AG3dC++\` during this pass (each row: finding ->
live file:line -> dump line). Add these when fixing, so the diff lands where the
review points.

| # | live file:line | dump |
| --- | --- | --- |
| R1 | `src\Renderer\Renderer.cpp:88` (GetBuffer into an empty vector) | dump3.txt:45648 |
| R1 | `src\Renderer\Renderer.cpp:92` (CreateRenderTargetView on the same slot) | dump3.txt:45652 |
| R2 | `src\Renderer\Renderer.cpp:41` (`HWND hwnd` accepted and never used) | dump3.txt:45601 |
| R2 | `src\Renderer\Renderer.cpp:68` (SwapEffect set; SampleDesc/Windowed/OutputWindow not) | dump3.txt:45628-45630 |
| R3 | `src\Renderer\Renderer.cpp:96-97` (globals exported) | dump3.txt:45656-45657 |
| R3 | (command allocator/list created after them) | dump3.txt:45662-45669 |
| R4 | `src\Renderer\Renderer.cpp:154` (Present with no Close/Execute) | dump3.txt:45714 |
| R5 | `src\Renderer\Renderer.cpp:164` (wait only after Present) | dump3.txt:45724-45726 |
| R5 | `src\Renderer\Renderer.cpp:170` (second `fence_value++`) | dump3.txt:45730 |
| R7 | `src\Renderer\DebugLineBatcher.cpp:92` (byte offset as element index) | dump3.txt:45525 |
| R7 | `src\Renderer\DebugLineBatcher.cpp:94` (`verts[offset].pos = float4(...)`) | dump3.txt:45527 |
| R8 | `src\Renderer\D3D12Device.h:78` (`float3 pos` with no definition) | dump3.txt:45402 |
| R8 | `src\Renderer\D3D12Device.h:95` (second index-buffer member) | dump3.txt:45419 |
| R9 | `src\Renderer\DebugLineBatcher.cpp:20,35` (DEFAULT heap) | dump3.txt:45453,45469 |
| R9 | `src\Renderer\DebugLineBatcher.cpp:84` (`Map` on the default heap) | dump3.txt:45517 |
| R10 | `src\Renderer\DebugLineBatcher.cpp:111` (VBV `SizeInBytes = 0`) | dump3.txt:45544 |
| R10 | `src\Renderer\DebugLineBatcher.cpp:114` (IBV size 4, Format UNKNOWN) | dump3.txt:45547 |
| R10 | `src\Renderer\DebugLineBatcher.cpp:120` (`DrawInstanced`, IBV ignored) | dump3.txt:45553 |
| R12 | `src\Shaders\AtmosphereSky.hlsl:5` ("56-step" comment, actual 48) | dump3.txt:45745 |
| R12 | `src\Shaders\AtmosphereSky.hlsl:315` (`stepCount = 48`) | dump3.txt:46055 |
| R12 | `src\Shaders\AtmosphereSky.hlsl:350` (`lightStepCount = 3`) | dump3.txt:46090 |
| R23 | `src\Shaders\AtmosphereSky.hlsl:563` (`SkyParams.z > 0.5f` gate) | dump3.txt:46303 |
| R24 | `src\Shaders\AtmosphereSky.hlsl:146` (dead `SunDisk`) | dump3.txt:45886 |
| R30 | `src\Shaders\AtmosphereSky.hlsl:536` (`groundY = 0.0f`) | dump3.txt:46276 |
| R15 | `src\Shaders\BuildingPBR.hlsl:22` (register-layout comment) | dump1.txt:37451 |
| R15 | `src\Shaders\PropPBR.hlsl:20` (register-layout comment) | dump1.txt:38817 |
| R21 | `src\Shaders\BuildingPBR.hlsl:783` (second ambient term) | dump1.txt:38212 |
| R20 | `src\Shaders\BuildingPBR.hlsl:779` (`colour = glassFinal`) | dump1.txt:38208 |
| R22 | `src\Shaders\BuildingPBR.hlsl:508,380` (reversed smoothstep) | dump1.txt:37737,37809 |
| R24 | `src\Shaders\BuildingPBR.hlsl:50` (`Extra2` "(unused by default)", `.y` is read) | dump1.txt:37479 |
| R21 | `src\Shaders\PropPBR.hlsl:359` (second ambient term) | dump1.txt:39156 |
| R18 | `src\Shaders\v22ui\OverlayV2.hlsl:18` (`cbuffer OverlayV2CB : register(b0)`) | dump3.txt:51557 |
| R17 | `src\Shaders\v22fx\RainV2.hlsl:25` (`SkyParams` rain/wind layout) | dump2.txt:48015 |
| R19 | `src\Shaders\PostProcess.hlsl:74` (unused `LinearSampler : register(s1)`) | dump3.txt:46885 |
| R19 | `src\Shaders\v22\PostV2.hlsl:43` (same declaration) | dump2.txt:47086 |
| R24 | `src\Shaders\ReHumanCloth.hlsl:42` (`DetailMask` declared, never sampled) | dump1.txt:39217 |
| R24 | `src\Shaders\ReHumanSkin.hlsl:195` (dead `SubsurfaceApprox`) | dump1.txt:39643 |
| R13 | `src\Shaders\ReHumanSkin.hlsl:287` (`normalize(-SunDir.xyz)`) | dump1.txt:39735 |
| R13 | `src\Shaders\ReHumanCloth.hlsl:218` (`normalize(-SunDir.xyz)`) | dump1.txt:39393 |
| R25 | `src\Shaders\AG3DCommon.hlsli:81` (`WeatherWetness01`) | dump1.txt:37027 |
| R24 | `src\Shaders\AG3DCommon.hlsli:106` (`HemisphereAmbient`, name-shadowing risk) | dump1.txt:37052 |
| R16 | `src\Shaders\ProceduralWater.hlsl:53` (`SceneDepthTexture : register(t5)`) | dump1.txt:38286 |
| R24 | `src\Shaders\ProceduralWater.hlsl:18` (`LightViewProj` never used) | dump1.txt:38257 |
| R29 | `src\Shaders\CloudComposite.hlsl:109` (`output.depth = 1.0f`) | dump3.txt:46501 |
| R15 | `src\Shaders\CloudComposite.hlsl:67` (`SceneDepth : register(t2)`) | dump3.txt:46359 |
| SM5 | `src\Shaders\Terrain.hlsl:38` (`cbuffer FoliagePhysics : register(b3)`) | dump3.txt:48483 |
| SM5 | `src\Shaders\Terrain.hlsl:93` (loop bound straight from the cbuffer) | dump3.txt:48519 |
| R26 | `src\Editor\EditorApp.cpp:12502` (sky pass) | dump2.txt:45568 |
| R26 | `src\Editor\EditorApp.cpp:12521` (`psoLine`, grid, before terrain) | dump2.txt:45587 |
| R20 | `src\Editor\EditorApp.cpp:13008` (`psoBuildingGlass`) | dump2.txt:46074 |
| R4 | `src\Editor\EditorApp.cpp:13118` (scene-colour copy / depth read-only) | dump2.txt:46184 |
| R27 | `src\Editor\EditorApp.cpp:13126` (`psoWater`) | dump2.txt:46192 |
| R29 | `src\Editor\EditorApp.cpp:13342` (`psoCloudComposite`) | dump2.txt:46408 |
| R15 | `src\Editor\EditorApp.cpp:13549` (`t3` = depth for the composite) | dump2.txt:46615 |
| R15 | `src\Editor\EditorApp.cpp:2646,2655,2669,2713` (ranges / parameters / 32 dwords / static samplers) | dump2.txt:35712,35721,35735,35779 |
| R23 | `src\Editor\EditorApp.cpp:132-146` (`FrameCB`; `SkyParams` is row 19) | dump2.txt:33198-33212 |
| R25 | `src\Editor\EditorApp.cpp:12148` (`frame.skyParams = {...}`) | dump2.txt:45214 |
| SM5 | `src\Editor\EditorApp.cpp:8332` (collider count clamped on the CPU) | dump2.txt:41398 |
| R16 | `src\Editor\EditorApp.cpp:2557` (first `CreateShaderFromFile`; no `*V2.hlsl` call exists anywhere in the file) | dump2.txt:35623 |
| R27 | `src\Editor\EditorApp.cpp:2879` (`createPso(terrainVS, terrainPS, ...)` for particles) | dump2.txt:35945 |
| R24 | `src\Editor\EditorApp.cpp:950,973` (particle + skinned ReHuman PSOs) | dump2.txt:34038,34039 |
| R24 | `src\Editor\EditorApp.cpp:12814` (`t2` bound to white for every character) | dump2.txt:45880 |
| R24 | `src\Editor\EditorApp.cpp:3899,4001` (`b2` CBV bound only for water/sand) | dump2.txt:36965,37067 |

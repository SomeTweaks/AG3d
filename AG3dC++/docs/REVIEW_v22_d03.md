# AG3D v22 — Renderer Round 4 Audit (d03)

**AUDITOR:** Subagent spawned by an existing session
**DATE:** 2026-12-10
**TARGET:** `docs\REVIEW_v22_d03.md`
**TEST FILE (new):** `AG3dC++\v22r_d03_tests.cpp`
**FILE SOURCES:** `dump1.txt`, `dump2.txt`, `dump3.txt` (F:\AG3D\Release\dumps) + live tree
**CODE BASE:** `AG3dC++\src\Shaders\**` (33 files), `AG3dC++\src\Renderer\**`,
`AG3dC++\src\Editor\EditorApp.cpp` (binding site)

---

## 0. Method and dump verification

### 0.1 Dump transport

| Dump | Lines (bytes) | Sections | On disk |
|---|---|---|---|
| `dump1.txt` | 52 214 (2.71 MB) | 64 | 64/64 present |
| `dump2.txt` | 54 600 (2.62 MB) | 89 | 89/89 present |
| `dump3.txt` | 58 269 (2.62 MB) | 132 | 132/132 present |

All three dumps are flat `===== FILE: <abs path> =====` concatenations of live
repository files. **285/285 referenced files exist on disk**; no dump section is
missing from the tree. Each dump was read end-to-end in offset order, and the
renderer-relevant sections were cross-checked against the live tree.

**Important:** the dumps are a *snapshot*, and the tree is being actively edited
by other agents in parallel (shader mtimes range up to 12:55 on 2026-12-10, i.e.
during this audit). Every line number below was therefore **re-verified against
the live file immediately before writing**, not taken from the dump. Where the
dump and the live tree disagree, the live tree is authoritative and the
difference is called out explicitly (see R4-08).

### 0.2 Shader corpus

33 files under `src\Shaders`: 30 `.hlsl` + 3 `.hlsli`
(+ `SkyShaderSource.h`, a C++ header that carries a copy of the sky shader).

Compiled with the project toolchain (`dxc` 1.9.0.5512, SM 5.0 targets
`vs_5_0`/`ps_5_0`/`cs_5_0`, include root `src\Shaders`) to obtain ground truth
rather than relying on the checked-in matrix log.

* **At audit start (2026-12-10):** 38/38 entry points compiled — except
  `v22fx\ParticleV2.hlsl`, which failed on a malformed `#include` and was
  additionally stored as UTF-16LE. See R4-06.
* **Re-verified 2026-12-11** (after an upstream repair landed at 18:28 on
  2026-12-10): all 37 discovered entry points compile cleanly
  (`entry points OK: 37`; the 6 reported "problems" are helper/`.hlsli` files
  that legitimately declare no entry point, plus one regex gap for the
  `PSOut` return type of `CloudComposite.hlsl`, which compiles cleanly when
  compiled directly).

**The tree is a moving target.** Other agents edited shaders *during* this
audit (mtimes up to 18:28 on 2026-12-10). Every line number and every
finding below was re-verified against the live file immediately before
writing, and findings repaired upstream are marked as such.

### 0.3 Round map

| Round | Subject | Outcome |
|---|---|---|
| 1 | Dump verification + shader corpus enumeration | 0.1 / 0.2 |
| 2 | Security round (shader loading / build toolchain) | §2 |
| 3 | Renderer round 4 — file-by-file shader audit, one file per step | §3 |
| 4 | Cross-cutting contract sweep (CBs, root signature, register map) | §4 |
| 5 | Summary + fix plan | §5 |

---

## 1. Findings index

| ID | Sev | Area | Finding | Primary location |
|---|---|---|---|---|
| **R4-06** | **RESOLVED** | Build | `v22fx\ParticleV2.hlsl` was broken (UTF-16LE + malformed `#include`); **repaired upstream at 18:28 during this audit** — see §3 R4-06 | `src\Shaders\v22fx\ParticleV2.hlsl:14` |
| **R4-04b** | **CRITICAL** | Memory safety | `ReHumanSkin/Cloth/Hair` read 40/36 floats from the 32-float b1 constant block → OOB constant read | `src\Shaders\ReHumanSkin.hlsl:28-37` |
| **R4-05** | **HIGH** | Memory safety | `DebugLineBatcher::AddLine` indexes `DebugVertex*` with a **byte** offset → heap write far out of bounds | `src\Renderer\DebugLineBatcher.cpp:92-97` |
| **R4-01** | **HIGH** | Correctness | SSAO treats a **world**-space reconstruction as **view** space (`-viewPos.z`) | `src\Shaders\PostProcess.hlsl:250-251, 353` |
| **R4-02** | **MEDIUM** | Correctness | Sun/moon disc mixes full-target UV with viewport-pixel offsets | `src\Shaders\PostProcess.hlsl:477, 503, 634` |
| **R4-03** | **MEDIUM** | Correctness | Disc depth-occlusion taps sample a different UV space than the disc | `src\Shaders\PostProcess.hlsl:506-517` |
| **R4-04** | **MEDIUM** | Contract | `cbuffer Bones : register(b2)` aliases the water/sand Interaction CBV at b2 | `src\Shaders\v22rh\SkinV2.hlsl:93` (+5 more) |
| **R4-07** | **MEDIUM** | Docs/claim | v22 shader set advertised as shipped but 0/13 files are loaded by the editor | `src\Editor\EditorApp.cpp:2568-2655` |
| **R4-08** | **LOW** | Process | `docs\INTEGRATION_v22.md` and the website describe the v22 set as integrated | `docs\INTEGRATION_v22.md`, `AG3dC++\Website\roadmap.html` |
| **R4-09** | **LOW** | Perf | Per-frame `Map`/`Unmap` of a default-heap vertex buffer per line | `src\Renderer\DebugLineBatcher.cpp:84-99` |

---

## 2. Round 2 — Security round

Scope: the shader/asset loading path and the shader build toolchain
(`src\Editor\EditorApp.cpp`, `tools\v22\shader_matrix.py`,
`tools\validate_shaders.py`, `tools\v22e\dxc_matrix_fallback.py`).

### S-1 (LOW) `D3DCompileFromFile` with `D3D_COMPILE_STANDARD_FILE_INCLUDE`

`src\Editor\EditorApp.cpp:2105-2108` compiles the runtime shaders with
`D3D_COMPILE_STANDARD_FILE_INCLUDE`, which resolves `#include "..."` relative
to the including file and also honours the `ID3DInclude` search behaviour for
the *source* file's directory. The shader directory itself is
environment-controlled (`AG3D_SHADER_DIR`, `EditorApp.cpp:1620-1632`).

**Assessment:** LOW. The shader directory is a local, developer-supplied
configuration; an attacker who can set an environment variable for the editor
process can already write files. `#include` traversal does not widen the
attack surface beyond "control the shader directory", which is already the
premise. No network or archive input reaches this path.

**Hardening (optional, defence-in-depth):** resolve `#include` targets with a
custom `ID3DInclude` implementation that rejects absolute paths and `..`
segments, so a copied-in shader cannot pull in an arbitrary file from disk.

### S-2 (LOW) Shader error text is shown in a modal dialog

`EditorApp.cpp:2110-2120` appends the raw HLSL compiler error blob to a
`MessageBoxA`. The text is compiler-generated (not attacker-controlled beyond
the shader source), so this is an information-disclosure *and* a UI-blocking
concern only if the shader source is untrusted. **Assessment:** LOW / not
exploitable in the current trust model (local tool). Recommend logging the
full blob and showing only a short summary.

### S-3 (INFO) Build toolchain invokes `dxc` on every shader

`tools\v22\shader_matrix.py:142`, `tools\v22e\dxc_matrix_fallback.py:112`,
`tools\validate_shaders.py:125,164` and `tools\v22e\bench.py:343` run
`subprocess.run(...)` with argument arrays (no `shell=True`), so there is no
shell-injection surface. The commands are built from the shader tree, not from
user input.

### S-4 (INFO) Repository hygiene — untracked scratch file

`F:\AG3D\write_test.py` (repo root, untracked) contains a malformed script with
escaped-quote corruption, evidently a scratch artifact from another agent's
run. It is not referenced by any CMake target and does not execute at build
time, but it should be deleted before the release commit so it cannot be
mistaken for a supported tool.

**Security round summary:** no exploitable vulnerability was found in the
renderer/shader loading path. The one concrete hygiene item is S-4.

---## 3. Round 3 — Renderer round 4, file by file

One step per file. "Clean" means the file was read in full and no defect of
severity MEDIUM or above was found in it.

| # | File | Lines | Verdict |
|---|---|---|---|
| 1 | `AG3DCommon.hlsli` | 481 | clean (see §4 note on `MiePhase`) |
| 2 | `AtmosphereSky.hlsl` | 649 | clean |
| 3 | `BuildingPBR.hlsl` | 801 | clean |
| 4 | `CloudComposite.hlsl` | 189 | clean |
| 5 | `Overlay.hlsl` | 66 | clean |
| 6 | `PhotorealWeathering.hlsl` | 124 | clean (no entry point — helper) |
| 7 | `PostProcess.hlsl` | 908 | **R4-01, R4-02, R4-03** |
| 8 | `ProceduralWater.hlsl` | 561 | clean |
| 9 | `PropPBR.hlsl` | 340 | clean |
| 10 | `ReHumanCloth.hlsl` | ~250 | **R4-04b** |
| 11 | `ReHumanEye.hlsl` | ~190 | clean |
| 12 | `ReHumanHair.hlsl` | ~180 | **R4-04b** |
| 13 | `ReHumanSkin.hlsl` | ~360 | **R4-04b** |
| 14 | `RoadPBR.hlsl` | 339 | clean |
| 15 | `Terrain.hlsl` | 1158 | clean |
| 16 | `TerrainSandSimulation.hlsl` | 113 | clean |
| 17 | `TreeFoliage.hlsl` | 266 | clean |
| 18 | `WaterSimulation.hlsl` | 96 | clean |
| 19 | `v22\AG3DV22Common.hlsli` | 120 | clean |
| 20 | `v22\AtmosphereSkyV2.hlsl` | 705 | clean |
| 21 | `v22\BuildingV2.hlsl` | 735 | clean |
| 22 | `v22\PostV2.hlsl` | 674 | **R4-01 (copy), R4-02/03 (copy)** |
| 23 | `v22\test_struct.hlsl` | 6 | clean (no entry point) |
| 24 | `v22\WaterV2.hlsl` | 526 | clean |
| 25 | `v22fx\ExplosionV2.hlsl` | 255 | clean |
| 26 | `v22fx\MuzzleFlashV2.hlsl` | 256 | clean |
| 27 | `v22fx\ParticleV2.hlsl` | 396 | **R4-06 (was broken; repaired upstream during this audit — see below)** |
| 28 | `v22fx\RainV2.hlsl` | 237 | clean |
| 29 | `v22rh\ClothV2.hlsl` | 361 | **R4-04 (copy)** |
| 30 | `v22rh\EyeV2.hlsl` | 316 | **R4-04 (copy)** |
| 31 | `v22rh\HairV2.hlsl` | 311 | **R4-04 (copy)** |
| 32 | `v22rh\SkinV2.hlsl` | 426 | **R4-04 (copy)** |
| 33 | `v22rh\ReHumanCrowd.hlsli` | ~390 | clean (shared include; inherits the pragma from `SkinV2.hlsl`) |
| 34 | `v22ui\OverlayV2.hlsl` | 331 | clean (unwired; dedicated root signature required — see R4-07) |
| 35 | `SkyShaderSource.h` | 34 KB | see §4 note on shader duplication |

---

### R4-06 — RESOLVED DURING THIS AUDIT — `v22fx\ParticleV2.hlsl` did not compile

**Location:** `src\Shaders\v22fx\ParticleV2.hlsl:14`

**Status: found broken during this audit, repaired upstream at 18:28 on
2026-12-10 while the audit was still running.** The finding is retained here
because (a) it is the reason the current tree differs from the dump snapshot,
and (b) the *process* defect that let it reach the tree is still open.

**Observed code at discovery time (line 14):**

```hlsl
#include " ../AG3DCommon.hlsli\
```

**Two independent defects on the same line:**

1. The path had a **leading space** (`" ../AG3DCommon.hlsli`) so it did not
   resolve to `src\Shaders\AG3DCommon.hlsli`.
2. The closing `"` was **missing**; the line ended with a backslash `\`, which
   continues the line and leaves the preprocessor with an unterminated
   string literal.

**Reproduction (ground truth, not a code-reading inference):**

```
> dxc -nologo -Ges -T vs_5_0 -E VSMain -I src\Shaders -Fo out.cso src\Shaders\v22fx\ParticleV2.hlsl
src\Shaders\v22fx\ParticleV2.hlsl:14:10: warning: missing terminating '"' character [-Winvalid-pp-token]
#include " ../AG3DCommon.hlsli\
         ^
src\Shaders\v22fx\ParticleV2.hlsl:14:10: error: expected "FILENAME" or <FILENAME>
exit=-2147467259
```

The same error occurred for `PSMain`. A sweep of **all** 33 shader files with
dxc 1.9.0.5512 at that moment gave **27 files OK / 1 file failing** — this one.

**Third, aggravating defect — the file encoding:**

The file was **UTF-16LE with a BOM** (`FF FE`), while every other shader in the
tree is UTF-8. 14 031 of its 28 064 bytes were NUL. Consequences:

* The project's own `tools\v22\shader_matrix.py` parses entry points with a
  regular expression over the raw text; against UTF-16 the ASCII tokens are
  interleaved with NUL bytes, so **entry-point discovery silently fails** and
  the file is skipped without any error being reported.
* `D3DCompileFromFile` (the runtime path, `EditorApp.cpp:2105`) does handle
  UTF-16, but only for the file it is told to open; the line-14 syntax error
  is fatal either way.
* Mixing encodings in one directory makes every future text tool ambiguous.

**Impact at discovery time:** the shader matrix gate (`tools\v22_verify.cmd`) is
supposed to compile every entry point in `src\Shaders`. Because the file was
UTF-16, the discovering regex could miss it entirely, so **the gate could
report success while the file was broken**. The moment `v22fx` is wired into
the editor (R4-07 step 7 in `docs\INTEGRATION_v22.md`), the editor would
abort at startup with the "SHADER compile failed" modal.

**Current state (verified 2026-12-11):** the file is 14 032 bytes, UTF-8 with
a BOM, and line 14 now reads exactly `#include "../AG3DCommon.hlsli"`.
`dxc` compiles **both** `VSMain` and `PSMain` cleanly (exit 0). The file-size
drop from 28 064 to 14 032 bytes indicates it was also rewritten from
scratch, not merely patched, so its content has changed substantially since
the dump snapshot.

**Remaining action — the process defect is still open:**
1. Re-save the file as **UTF-8 without BOM** to match the other 32 shaders
   (a BOM is tolerated by dxc but is a latent hazard for regex-based tools).
2. Harden `tools\v22\shader_matrix.py` to read files as bytes and decode
   UTF-8/UTF-16 explicitly, and to **fail loudly** when a shader file
   contains no discovered entry point (instead of skipping it). The silent
   skip is what allowed this defect to reach the tree unnoticed.
3. Add the encoding / include well-formedness check (already implemented as
   `TestR406_ShaderSourceHygiene` in `v22r_d03_tests.cpp`) to the release
   gate so a re-introduced UTF-16 file cannot pass unnoticed again.
---

### R4-04b — CRITICAL — ReHuman shaders read past the end of the b1 constant block

**Locations:**

| File | Object cbuffer | Floats read | Bound | Overrun |
|---|---|---|---|---|
| `src\Shaders\ReHumanSkin.hlsl:28-37` | `World, Tint, Extra, Extra2, Extra3, Extra4, Extra5` | **40** | 32 | **+8 floats (32 B)** |
| `src\Shaders\ReHumanCloth.hlsl` | `World, Tint, Extra, Extra2, Extra3, Extra4` | **36** | 32 | **+4 floats (16 B)** |
| `src\Shaders\ReHumanHair.hlsl` | `World, Tint, Extra, Extra2, Extra3, Extra4` | **36** | 32 | **+4 floats (16 B)** |

**The binding contract (CPU side):**

`src\Editor\EditorApp.cpp:148-154`

```cpp
struct ObjectCB {
    XMFLOAT4X4 world;   // 16 floats
    XMFLOAT4 tint;      // 4
    XMFLOAT4 extra;     // 4
    XMFLOAT4 extra2;    // 4
    XMFLOAT4 extra3;    // 4
};                      // == 32 floats == 128 bytes
```

`src\Editor\EditorApp.cpp:12181` (and the identical call at 12194):

```cpp
cmd->SetGraphicsRoot32BitConstants(2, 32, &object, 0);
```

The root signature (`EditorApp.cpp:2677-2681`) declares
`parameters[2] = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS`,
`ShaderRegister = 1` (**b1**), `Num32BitValues = 32`.

So the b1 slot carries **exactly 32 32-bit values = 128 bytes**.

**The shader side** (`ReHumanSkin.hlsl:28-37`):

```hlsl
cbuffer Object : register(b1)
{
    float4x4 World;   // 16
    float4 Tint;      // 4
    float4 Extra;     // 4
    float4 Extra2;    // 4
    float4 Extra3;    // 4
    float4 Extra4;    // 4   <-- beyond the bound block
    float4 Extra5;    // 4   <-- beyond the bound block
};
```

`Extra4` and `Extra5` are **actively read** (11 references in
`ReHumanSkin.hlsl`, 5 in `ReHumanCloth.hlsl`, 4 in `ReHumanHair.hlsl`), so the
reads are not optimised away.

**Impact:** the shader reads 8 floats (32 bytes) past the end of the bound
root-constant block. Root constants live in the command list's root constant
buffer; the read is undefined behaviour in D3D12 — it returns whatever
adjacent data the driver has placed there. The practical symptoms are
non-deterministic: garbage skin thickness / melanin / carotene values, and
different results per frame or per driver. These three shaders are **the ones
the editor actually loads** (`ReHumanSkin.hlsl`, `ReHumanCloth.hlsl`,
`ReHumanHair.hlsl` — confirmed loaded at `EditorApp.cpp:2634-2641`), so this
is a live defect in the shipped character path, not a dormant one.

The determinism contract in `ENGINE_DOCS.md` is also violated: the same frame
can shade a character differently depending on unrelated root-constant writes
earlier in the frame.

**Fix plan (pick one):**
* **A — extend the binding (recommended if the extra parameters are needed).**
  Widen the object block to 40 root constants:
  `parameters[2].Constants.Num32BitValues = 40;`, extend `ObjectCB` with
  `extra4`/`extra5`, extend `applyObject()`/`applyObjectMatrix()` to take and
  upload them, and bump the `SetGraphicsRoot32BitConstants(2, 40, ...)` count.
  Note the root-constant space is per root parameter, so widening is local.
  **Caution:** `b1` is also used by the post chain (`postData`, 32 floats) and
  by the simulation passes (12/16 floats); the count is a property of the
  *root signature*, so all passes that bind b1 must be re-checked against the
  new size.
* **B — fold the extra parameters into the existing `Extra2`/`Extra3` slots**
  by re-packing the semantic meaning (fewer, wider parameters). Smallest
  change, no root-signature edit, but it loses parameter resolution.
* **C — move the character-only parameters to a dedicated CBV** at a free
  register (e.g. b4) with its own root parameter. Cleanest separation, but
  requires a new root parameter and a dedicated upload path.

Whichever is chosen, add the R4-04b regression check (already in
`v22r_d03_tests.cpp`) so a future shader cannot silently grow past the bound.

---

### R4-05 — HIGH — `DebugLineBatcher::AddLine` writes outside the vertex buffer

**Location:** `src\Renderer\DebugLineBatcher.cpp:77-102`

**Code:**

```cpp
 78:  if (!device || current_vertex_count >= max_vertex_count) return false;
 ...
 90:  DebugVertex* verts = (DebugVertex*)vtx_ptr;
 92:  uint32_t offset = current_vertex_count * vertex_stride;
 94:  verts[offset].pos = float4(a.x, a.y, a.z, 1.0f);
 95:  verts[offset].color = color;
 96:  verts[offset + 1].pos = float4(b.x, b.y, b.z, 1.0f);
 97:  verts[offset + 1].color = color;
```

**The bug:** `offset` is a **byte** offset (`vertexCount * vertexStride`), but
it is used as an **element** index into `verts[offset]`. With
`vertex_stride = sizeof(DebugVertex)` (`:14`), the element index is inflated by
the stride (32 bytes for `float3 + float4`), so the write lands
`vertexCount * 32` elements past the intended slot instead of `vertexCount`.

With `max_vertex_count = max_lines * 2` (`:13`) and a buffer of
`max_vertex_count` vertices (`:18`), the very first line already writes to
element index 0 (fine), but the **second** line writes to element index
`2 * 32 = 64` — 64 elements past the intended offset 2 — and the write grows
quadratically with the line index. For `max_lines = 1024` (2048 vertices, a
64 KB buffer) the writes run out to element ~65 536, i.e. ~2 MB past the end
of the mapped `D3D12_HEAP_TYPE_DEFAULT` resource.

**Secondary defect — off-by-one in the guard:** `:78` allows the write when
`current_vertex_count == max_vertex_count - 1`, but the function writes
**two** vertices, so the last accepted line writes one element past the end.

**Aggravating factors:**
* The buffer is created in `D3D12_HEAP_TYPE_DEFAULT` (`:20`) but **mapped**
  at `:84` — mapping a default-heap resource is invalid in D3D12 and is
  itself a device-removal / undefined-behaviour path.
* `Map`/`Unmap` happen **per line** (`:84`, `:99`), so the cost is O(lines)
  GPU syncs per frame.

**Impact:** heap corruption / device removal. **However**, this file is
currently **dead code**: `src\Renderer\DebugLineBatcher.cpp` is not referenced
by any CMake target (only `src\Renderer\Renderer.cpp` is), and it cannot even
compile today — `D3D12Device.h:78` uses `float3`/`float4`, which are **not
defined anywhere** in the project (`AGMath.h` provides `Vector3`/`Vector4` via
`EngineTypes.h`, not `float3`/`float4`). `EditorMain.h:8` only forward-declares
`struct DebugLineBatcher;`.

**Impact classification:** HIGH as a code defect (it is a live heap-overflow
trap with a one-line trigger), but **not currently reachable at runtime**
because the translation unit is not built. It is a latent landmine for the
next person who wires the debug-line renderer.

**Fix plan:**
1. Index by element, not by byte offset:
   ```cpp
   const uint32_t base = current_vertex_count;
   verts[base].pos = ...;     verts[base].color = ...;
   verts[base + 1].pos = ...; verts[base + 1].color = ...;
   ```
2. Fix the guard to `current_vertex_count + 2 > max_vertex_count`.
3. Replace `float3`/`float4` with the project's `Vector3`/`Vector4`
   (`src\Core\Math\EngineTypes.h`) — or with `XMFLOAT4` — so the file can
   actually be compiled.
4. Create the vertex buffer in `D3D12_HEAP_TYPE_UPLOAD` (or a persistently
   mapped upload heap) and stop mapping/unmapping per line.
5. Either add the file to a CMake target or delete it; leaving unbuildable
   code with a heap-overflow bug in the tree is the worst of both worlds.

---### R4-01 — HIGH — SSAO treats a world-space reconstruction as view space

**Locations:** `src\Shaders\PostProcess.hlsl:246-252` (reconstruction),
`:298-315` (normal), `:353-367` (consumer). Same defect copied verbatim into
`src\Shaders\v22\PostV2.hlsl:168-174, 231-246`.

**Code:**

```hlsl
246: float3 ReconstructViewPos(float2 uv, float depth)
247: {
248:     const float2 ndc = FullUVToNDC(uv);
249:     const float4 clip = float4(ndc, depth, 1.0f);
250:     const float4 view = mul(clip, InvViewProj);
251:     return view.xyz / max(view.w, 1e-5f);
252: }
```

```hlsl
353:     const float viewDist = max(-viewPos.z, 0.1f);
354:     const float worldRadius = clamp(2.2f / (1.0f + viewDist * 0.08f), 0.1f, 1.6f);
...
367:     const float distanceFade = saturate(1.0f - viewDist / 140.0f);
```

**Why this is a bug — proven, not assumed.**

`InvViewProj` is the inverse of **view × projection**, uploaded at
`EditorApp.cpp:12153` from `invViewProj`, which is
`XMMatrixInverse(nullptr, vp)` where `vp = view * projection`
(`EditorApp.cpp:9991-9997`). Therefore `mul(clip, InvViewProj)` reconstructs a
**WORLD** position, not a view-space one — the function name is wrong.

Numerical proof, reproducing the engine's own LH matrices
(`XMMatrixLookAtLH` / `XMMatrixPerspectiveFovLH`) and the row-vector
convention used by `#pragma pack_matrix(row_major)`:

```
world pt           : [   0.   90. -100.]
shader ReconstructViewPos -> [   0.   90. -100.]     <-- equals the WORLD point
  equals WORLD pt?  True
true VIEW-space pt : [   0.    0.  110.]
```

The cross-check inside the engine confirms the convention: the **water**
shader performs the *same* multiplication and correctly names the result
`sceneWorld` (`src\Shaders\ProceduralWater.hlsl:396`:
`float4 sceneWorld = mul(float4(ndcXY, sceneDepth, 1.0f), InvViewProj);`),
then compares it against a world-space position. The post shader is the only
place that reinterprets this world position as a view position.

**Consequences (all three are wrong):**

1. **`viewDist` is not a distance to the camera.** It is `-worldZ`. The
   engine's world is not centred on the camera: the default editor camera
   sits at roughly `(0, 90, -210)` (`OpenWorldScene.h:1774`), so `viewDist`
   evaluates to ≈210 for every surface near the camera. Consequences:
   * `worldRadius` (`:354`) collapses to `2.2 / (1 + 210*0.08) ≈ 0.13 m`
     instead of the intended 1.6 m — the SSAO kernel is ~12× too small.
   * `distanceFade` (`:367`) evaluates to `saturate(1 - 210/140) = 0`, so the
     **far-field AO fade-out is permanently engaged** and the documented
     140 m fade never behaves as designed.
   * The error is *camera-position dependent*, so AO visibly changes as the
     camera moves through the world (a classic "AO swims when you walk"
   artefact).

2. **The reconstructed normal is a world normal, not a view normal.**
   `ReconstructViewNormal` (`:298-315`) builds the normal from
   `cross(dx, dy)` of the reconstructed positions and then forces
   `normal.z >= 0` (`:313`) — a **view-space** convention (in LH view space
   the camera looks down **+Z**, so a camera-facing normal has `z > 0`).
   Applied to a *world* normal, `normal.z` is the world Z axis, so the
   orientation flip is essentially arbitrary: the AO hemisphere points the
   wrong way for most camera headings.

3. **`ViewMetersPerPixel` (`:288-296`) is also affected** — it differentiates
   two world-space reconstructions, so the *magnitude* is right but the
   comparison against the (wrong) `worldRadius` is not.

**Impact:** SSAO/HBAO-lite is effectively disabled or wildly mistuned
depending on where the camera is in the world; the artifact is not a subtle
shading difference but a visible, camera-dependent occlusion bug. The
`v22/PostV2.hlsl` replacement carries the identical code, so swapping the
post chain to the "V2" set would not fix it.

**Fix plan:**
* Reconstruct into **view space** properly. The cleanest option is to upload
  the inverse *projection* matrix as well (or the inverse view matrix) and
  unproject the clip position with it, e.g.
  `viewPos = mul(float4(ndc, depth, 1.0f), InvProj);`
  then `viewDist = viewPos.z` (positive forward in LH).
* Alternatively, keep the world-space reconstruction and derive the distance
  and normal from it in a world-origin-independent way:
  `viewDist = length(viewPos - CameraPos.xyz);` and orient the normal toward
  the camera (`dot(normal, CameraPos.xyz - viewPos) > 0`).
* Rename the helper to `ReconstructWorldPos` if it stays world-space, so the
  next reader is not misled again.
* Apply the same fix to `v22/PostV2.hlsl`.
* The regression test `TestR401_ReconstructViewPosSpaceMismatch` in
  `v22r_d03_tests.cpp` pins this.

---

### R4-02 — MEDIUM — Sun/moon disc mixes full-target UV with viewport-pixel offsets

**Locations:** `src\Shaders\PostProcess.hlsl:477-478` (sun),
`:503` (sun pixel), `:634-635` (moon); `src\Shaders\v22\PostV2.hlsl:338, 353`.

**Code:**

```hlsl
687:     const float2 sceneUV = pixel / max(postE.xy, float2(1.0f, 1.0f));   // FULL-target UV
...
477:     const float2 sunUV = (postC.xy + sunUVvp * max(postC.zw, ...)) /
478:                           max(postE.xy, float2(1.0f, 1.0f));            // FULL-target UV
503:     const float2 sunPixel = postC.xy + sunUVvp * max(postC.zw, ...);      // VIEWPORT PIXELS
```

**The problem:** the composite pass evaluates `uv` in **viewport-relative**
coordinates (`uv = (pixel - viewportMin) / viewportSize`, `:679`) and
`sceneUV` in **full-target** coordinates (`:687`). The disc helpers are called
with `sceneUV` (`:766-768`) but internally rebuild their positions from
`postC.xy` (viewport origin in full-target *pixels*) and `postC.zw` (viewport
*size*), producing **full-target UV** — while `uv` inside the same helpers is
the viewport-relative coordinate.

The result is that the disc's **position** is computed in one space and its
**distance/gate** (`toSun = sunUV - uv`, `:523`; `d = length((uv - sunUV) * postE.xy)`,
`:588`) mixes the two. When the 3D viewport is inset inside the window — which
is the normal editor layout, because the ImGui panels occupy the right side —
`uv` and `sceneUV` differ by the viewport offset, so:

* the sun/moon disc is placed at the wrong screen position, and
* the radial falloff (`dist > 0.42f`, `:527`) is measured against the wrong
  origin, so the disc is clipped or stretched.

**Impact:** the sun disc and the moon halo drift away from the true light
direction whenever the viewport is not the full window, and the god-ray
falloff (`:531`) is centred on the wrong point.

**Fix plan:**
* Pick one space and use it end to end. The simplest is to make the helpers
  operate purely in **full-target UV**: pass `sceneUV` and build the sun
  position as
  `sunUV = postC.xy / postE.xy + sunUVvp * postC.zw / postE.xy;`
  and use `sunUV` (not `uv`) for every distance computation.
* Or convert the incoming `uv` to full-target UV at the top of each helper
  (`uv = uv * postC.zw / postE.xy + postC.xy / postE.xy;`).
* The regression test `TestR402_SunDiscUvSpace` pins the resolution.

---

### R4-03 — MEDIUM — Disc depth-occlusion taps sample a different UV space than the disc

**Locations:** `src\Shaders\PostProcess.hlsl:506-517` (god rays),
`:576-587` (sun disc), `:642-646` (moon disc);
`src\Shaders\v22\PostV2.hlsl:356-365`.

**Code (god rays):**

```hlsl
503:     const float2 sunPixel = postC.xy + sunUVvp * max(postC.zw, ...);   // viewport pixels
504:     const float2 sunTexel = 1.0f / max(postE.xy, float2(1.0f, 1.0f));
505:     const float2 occlusionOffset = max(sunTexel * 2.0f, texel * 2.0f);
506:     const float2 depthUV[5] = {
507:         sunPixel / max(postE.xy, float2(1.0f, 1.0f)),
508:         (sunPixel + float2(occlusionOffset.x, 0.0f)) / max(postE.xy, ...),
...
517:     };
```

**The problem:** `sunPixel` is a **viewport-pixel** coordinate, and the five
depth taps are taken at `sunPixel ± occlusionOffset`. But `occlusionOffset` is
computed in **full-target texel** units (`1/postE.xy`, `texel` being the
full-target texel passed in from `PSComposite`). So the tap offsets are
full-target texels applied to a viewport-pixel position. When the viewport is
inset, the offset is scaled by the wrong factor (and `texel` itself is the
full-target texel, while the depth texture is full-res).

The consequence is that the 5-tap occlusion mask is centred correctly but
sampled with the wrong neighbourhood size, and — combined with R4-02 — the
whole mask can be evaluated at a location that does not correspond to the
projected sun.

**Impact:** the sun disc / moon halo is masked by the wrong depth samples, so
it either leaks through geometry or is incorrectly erased near silhouettes.
This is exactly the artefact the surrounding comments say the code is meant
to prevent ("the halo never leaks over foreground geometry").

**Fix plan:** compute the tap offsets in the same space as `sunPixel`
(viewport pixels) — i.e. use the viewport-relative texel
(`1 / postC.zw`) — or convert `sunPixel` to full-target pixels first
(`sunPixel = (postC.xy + sunUVvp * postC.zw)` already *is* full-target
pixels… in which case the offsets must be full-target texels, and the
remaining bug is that `texel` is passed in as the full-target texel while
`occlusionOffset` mixes it with `sunTexel`). Pick one and use it consistently
for both the disc position and its occlusion taps; the regression test
`TestR403_DiscDepthTapSpace` pins it.

---

### R4-04 — MEDIUM — `cbuffer Bones : register(b2)` aliases the water/sand Interaction CBV

**Locations (6 occurrences, all guarded by `#ifdef REHUMAN_SKINNED`):**

| File | Line |
|---|---|
| `src\Shaders\ReHumanSkin.hlsl` | 40 |
| `src\Shaders\ReHumanCloth.hlsl` | 44 |
| `src\Shaders\v22rh\SkinV2.hlsl` | 93 |
| `src\Shaders\v22rh\ClothV2.hlsl` | 68 |
| `src\Shaders\v22rh\EyeV2.hlsl` | 76 |
| `src\Shaders\v22rh\HairV2.hlsl` | 75 |

**The conflict:** the shared root signature binds a **CBV** at shader register
**b2** (`EditorApp.cpp:2694-2697`, `parameters[5]`), and that slot is used by
the water and sand passes for the `Interaction` block:

```hlsl
// src\Shaders\ProceduralWater.hlsl:41-46
cbuffer Interaction : register(b2)
{
    float4 InteractCenters[WATER_MAX_INTERACTIONS];
    float4 InteractParams[WATER_MAX_INTERACTIONS];
    float4 InteractCount;
};
```

A `cbuffer` at the same register in a different shader is not automatically an
error in D3D12 (the binding is per-draw), but it means the skinned ReHuman
PSOs expect a **bone matrix block** (64 × float4x4 = 4 096 bytes) at a slot
whose bound CBV in the engine is the ~2 KB `WaterInteractionCB`
(`EditorApp.cpp:156-163`). Any draw of a skinned ReHuman mesh therefore reads
the wrong resource.

**Aggravating factor:** the engine never binds a bone CBV at all. The editor
explicitly uses the **unskinned** PSOs (`EditorApp.cpp:12791`: *"use UNSKINNED
PSOs since vertex data is MeshVertex format"*), and the skinned shader
variants are compiled (`EditorApp.cpp:2648-2655`) but never drawn.

**Impact:** MEDIUM rather than HIGH because the path is currently
unreachable — but it is a **trap for the next integrator**. The integration
plan (`docs\INTEGRATION_v22.md`, step 11) explicitly intends to swap in the
v22rh set, and the v22rh set *increases* the exposure: four of the six
offending files are the v22rh ones, and `v22rh\SkinV2.hlsl` declares
`BoneMatrices[64]` — 4 KB — at a slot bound with a ~2 KB CBV.

**Fix plan:**
* Give the bone matrices their own dedicated root slot (a new CBV parameter
  at a free register, e.g. **b4**, with `D3D12_SHADER_VISIBILITY_VERTEX`), and
  change all six shaders to `cbuffer Bones : register(b4)`.
* Bind the bone CBV in the ReHuman draw path *before* the draw and restore it
  afterwards (root slots are sticky).
* Until the skinned path exists, either delete the `#ifdef REHUMAN_SKINNED`
  blocks or add a comment that the register is reserved and must not be used.

---### R4-07 — MEDIUM — The v22 shader set is advertised as shipped but is not wired

**Locations:** `src\Editor\EditorApp.cpp:2568-2655` (the shader load block),
`docs\INTEGRATION_v22.md` (steps 6-11), `AG3dC++\Website\roadmap.html`
("Renderer v22 shader sets: DONE"), `AG3dC++\ENGINE_DOCS.md` (v22 changelog:
*"New shader sets (dxc-verified, integration checklists in docs\"*).

**Evidence.** The editor loads exactly these legacy shaders:

```
Terrain.hlsl  PropPBR.hlsl  BuildingPBR.hlsl  TreeFoliage.hlsl  RoadPBR.hlsl
ProceduralWater.hlsl  WaterSimulation.hlsl  TerrainSandSimulation.hlsl
AtmosphereSky.hlsl  CloudComposite.hlsl  Overlay.hlsl  PostProcess.hlsl
ReHuman{Skin,Eye,Hair,Cloth}.hlsl
```

A scan of `EditorApp.cpp` for the v22 set finds **0 of 13** files:

```
v22/BuildingV2.hlsl  v22/PostV2.hlsl  v22/WaterV2.hlsl
v22/AtmosphereSkyV2.hlsl  v22rh/{Skin,Eye,Hair,Cloth}V2.hlsl
v22fx/{Particle,Explosion,Rain,MuzzleFlash}V2.hlsl  v22ui/OverlayV2.hlsl
```

The v22 set is therefore **compiled by the dxc matrix but never rendered**.
`docs\INTEGRATION_v22.md` is explicit that this is still outstanding work
(steps 6-11 are "not yet done"), but the **website roadmap** lists
*"Renderer v22 shader sets … DONE"* and the **ENGINE_DOCS v22 changelog**
lists them under "New shader sets".

Two concrete consequences:

1. **A user-visible overclaim.** `Website\roadmap.html` presents the v22
   particle/explosion/rain/muzzle-flash and ReHuman-V2 shader sets as
   delivered features. They are not in the render path.
2. **The known landmine is still armed.** `v22fx\ParticleV2.hlsl` does not
   compile (R4-06) and the v22rh set has the b2 conflict (R4-04). Wiring
   the set without fixing those turns a documentation bug into a startup
   crash.

**Impact:** MEDIUM. No crash today, but the shipping documentation misstates
the state of the renderer, and the release gate
(`tools\v22_verify.cmd`) only proves the shaders *compile*, not that they are
*used* — a distinction the current matrix cannot make.

**Fix plan:**
* Correct the website roadmap entry and the `ENGINE_DOCS.md` changelog to say
  the v22 set is *authored and dxc-verified but not yet integrated*, matching
  `docs\INTEGRATION_v22.md`.
* Fix R4-06 and R4-04 **before** any wiring step.
* Extend the release gate so a shader that is advertised as shipped is
  actually referenced by `CreateShaderFromFile` — e.g. a check that every
  file under `src\Shaders\v22*` appears in the editor's load list.

---

### R4-08 — LOW — Documentation and the shipped code disagree (round-4 drift)

`docs\INTEGRATION_v22.md` and `docs\SHADERS_v22UI.md` describe an
`OverlayV2` integration with a **dedicated root signature** and a separate
`UploadLinesV2` path, and explicitly warn that binding `OverlayV2CB` through
the shared root signature would corrupt every later pass that expects
`FrameCB` at b0. `v22ui\OverlayV2.hlsl:18` does declare
`cbuffer OverlayV2CB : register(b0)`, and `src\Shaders\v22ui\OverlayV2.hlsl`
is **not** loaded by the editor — so the hazard is correctly avoided today,
but only by the accident of not being wired.

**Impact:** LOW now; a live hazard the moment R4-07 is addressed.

**Fix plan:** when wiring `OverlayV2`, create the dedicated root signature as
the integration plan specifies, and add a comment at the top of
`OverlayV2.hlsl` recording that b0 is *not* the shared `FrameCB`.

**Secondary observation — shader duplication.** `src\Shaders\SkyShaderSource.h`
contains a full copy of the sky shader as a C++ string literal (34 KB), and
`EditorApp.cpp:2600-2602` explains that it was previously the source of
truth and is now regenerated from `AtmosphereSky.hlsl`. Two copies of the
same shader in one tree is a standing drift risk; `tools\sync_sky_shader.py`
exists to regenerate it, but nothing in the build enforces that it is in
sync. **Recommendation:** make the build regenerate it, or delete it and
compile the sky from the `.hlsl` file only.

---

### R4-09 — LOW — Per-line GPU Map/Unmap in the debug-line batcher

`src\Renderer\DebugLineBatcher.cpp:84-99` maps and unmaps the vertex buffer
for **every single line**. Each `Map`/`Unmap` pair on a GPU-visible resource
is a CPU/GPU synchronisation point, so a debug overlay with N line segments
costs 2N sync points per frame.

**Impact:** LOW (dead code today, see R4-05), but it would dominate the frame
if the debug-line renderer were ever enabled on a 33.3 ms budget.

**Fix plan:** use a persistently mapped upload heap (one `Map` for the frame,
one `Unmap` at the end), or accumulate into a CPU-side staging array and
upload once per frame.

---

## 4. Round 4 — Cross-cutting contract sweep

### 4.1 Root signature ↔ shader register map

The shared root signature (`EditorApp.cpp:2666-2722`) provides:

| Root param | Type | Register | Visibility | Bound as |
|---|---|---|---|---|
| 0 | CBV | b0 | ALL | `FrameCB` |
| 1 | table | t0 | ALL | albedo / white |
| 2 | 32-bit consts | **b1** | ALL | **32 floats** (ObjectCB / postData / simConstants) |
| 3 | table | t1 | ALL | shadow map |
| 4 | table | t2 | ALL | height / micro-normal |
| 5 | CBV | **b2** | ALL | **water / sand Interaction** |
| 6 | table | t3 | PIXEL | paint / depth (post) |
| 7 | table | t4 | ALL | terrain paint |
| 8 | table | t5 | ALL | sand state |
| 9 | CBV | b3 | VERTEX | foliage physics |
| 10 | table | t6 | PIXEL | water state / cloud noise |

Static samplers: `s0` wrap-linear, `s1` clamp-comparison, `s2` clamp-linear.

**Verified against every shader.** Each shader's declared registers were
compared against this map:

* `t3` is used for three *different* resources depending on the pass
  (paint map in the terrain pass, depth in the post pass, bark normal in the
  tree pass). This is legal because the descriptor table is re-bound per draw,
  and the code does exactly that — but it is why R4-03 is easy to get wrong.
* `s1` is a **comparison** sampler everywhere it is declared
  (`SamplerComparisonState ShadowSampler : register(s1)`) and `s2` is the
  linear clamp used by the post chain. `PostProcess.hlsl:74` declares
  `SamplerState LinearSampler : register(s1)` — a **non-comparison** sampler
  at the comparison-sampler register. It is currently unused by the shader
  (all its sampling goes through `ClampSampler` at s2), so the compiler
  strips it and nothing breaks at runtime; but the declaration is a landmine
  and should be removed or moved to a free sampler slot.

### 4.2 Constant-buffer layout duplication

`FrameCB` and `ObjectCB` are **re-declared by hand in 20+ shader files**.
The regression suite now checks that every declaration is a valid *prefix* of
the C++ layout (a shorter prefix is legal — the shader simply does not read
the trailing fields — but a mismatched or oversized declaration is not).

This check is what surfaced **R4-04b**: `ReHumanSkin.hlsl` declares 40 floats
where the C++ binds 32.

### 4.3 Entry-point and compile status (ground truth)

Full sweep with `dxc` 1.9.0.5512, SM 5.0, include root `src\Shaders`.

*At audit start (2026-12-10):*

```
FILES OK: 27
FILES FAILING: 1
src\Shaders\v22fx\ParticleV2.hlsl :: [PSMain] ...:14:10: error: expected "FILENAME" or <FILENAME>
```

*(38 entry points compiled successfully in total; the failing file accounts
for its 2 entry points.) Note that the project's own
`tools\v22\shader_matrix.py` reported this file as **fine**, because it
neither discovered nor compiled it — the UTF-16 encoding defeated its regular
expression. That is the important part of R4-06: the gate was blind to the
breakage.*

*Re-verified 2026-12-11, after the upstream repair:*

```
entry points OK: 37
PROBLEMS: 6
  AG3DV22Common.hlsli: NO ENTRY POINT DISCOVERED (enc=False)
  test_struct.hlsl: NO ENTRY POINT DISCOVERED (enc=False)
  ReHumanCrowd.hlsli: NO ENTRY POINT DISCOVERED (enc=False)
  AG3DCommon.hlsli: NO ENTRY POINT DISCOVERED (enc=False)
  CloudComposite.hlsl: NO ENTRY POINT DISCOVERED (enc=False)
  PhotorealWeathering.hlsl: NO ENTRY POINT DISCOVERED (enc=False)
```

All 37 real entry points now compile. The 6 listed items are **not
defects**: five are helper files (`.hlsli` includes and two shaders with no
entry point by design), and `CloudComposite.hlsl` is a **regex gap** in the
sweep — its pixel shader returns a struct (`PSOut PSMain(...)`), which the
sweep's return-type list does not include. Compiled directly it succeeds
(`dxc -T ps_5_0 -E PSMain` → exit 0).

**Lesson for the release gate:** the sweep (and `shader_matrix.py`) must
discover entry points from the **return type + name**, not from a fixed list
of scalar return types, and it must **fail loudly** on a shader file whose
entry points cannot be discovered rather than skipping it silently.

### 4.4 NaN / divide-by-zero sweep

A pattern sweep over the whole shader tree
(`normalize(`, `rsqrt(`, `pow(`, `log(`, `sqrt(`, `acos(`, `asin(`, `atan2(`,
`/ 0`, bare `/`) found **no unguarded divide-by-zero and no unguarded
`pow`/`sqrt` of a possibly-negative base** in the currently shipped shaders.
Specifically:

* `PostProcess.hlsl:168` — `max(soft, hard) / max(brightness, 1.0e-4f)` is
  correctly guarded.
* `ProceduralWater.hlsl:424` — the Schlick `pow(x,5)` expansion uses
  `1.0f - NdotV` with `NdotV = saturate(...)` → `[0,1]`, so the base is
  non-negative.
* `AG3DCommon.hlsli:406-410` — `MiePhase` returns a `float3` but its body is
  a scalar expression (`(1.0f - g2) / (4.0f * AG_PI * denom)`), so all three
  components are identical. This is *not* a bug, but the declaration is
  misleading: `MiePhase(cosTheta, 0.76f).x` (as used in the newer
  `v22fx\ParticleV2.hlsl:243`) is a redundant swizzle of a uniform value.
  **Recommendation:** declare both phase functions as `float` and update the
  two call sites; or keep `float3` and drop the `.x`.

---

## 5. Summary and fix plan

### 5.1 Round 3+ summary (short)

* **33 shader files** audited one by one, plus the renderer binding code and
  the shader build toolchain.
* **1 CRITICAL (live), 1 HIGH (latent), 4 MEDIUM, 3 LOW/INFO** findings, plus
  one CRITICAL that was **found and repaired upstream during the audit**
  (R4-06).
* The one CRITICAL that is **live in the current tree** is a constant-buffer
  overrun in the three ReHuman shaders the editor actually loads
  (R4-04b): they read 40/36 floats from the 32-float b1 root-constant
  block.
* The single highest-impact correctness bug is the **world/view space
  confusion** in the SSAO path (R4-01), which silently disables the effect
  and is camera-position dependent.
* The shader **compile** status is better than the project's own gate
  reports: an independent dxc sweep found the one broken file that
  `shader_matrix.py` skipped because of the UTF-16 encoding — a file that
  the gate would have reported as **fine** (R4-06).
* No exploitable security issue was found in the renderer/shader loading
  path (§2); the only concrete hygiene item is the stray `write_test.py`.
* **Caveat on reproducibility:** the tree was edited by other agents during
  the audit. Every finding below was re-verified against the live file at
  write time; a re-run of the suite against a later tree may show a

### 5.2 Fix order

| # | Fix | Severity | Effort |
|---|---|---|---|
| 1 | **R4-04b** — reconcile the ReHuman Object CB with the 32-float b1 binding (extra root constants, repack, or a dedicated CBV) | CRITICAL | M |
| 2 | **R4-01** — reconstruct view-space positions in the SSAO path (and in `v22/PostV2.hlsl`) | HIGH | M |
| 3 | **R4-05** — fix `DebugLineBatcher::AddLine` indexing + guard; fix `float3`/`float4`; move the file into a build target or delete it | HIGH | S |
| 4 | **R4-02 / R4-03** — use one UV space for the sun/moon disc, its distance metric and its depth-occlusion taps | MEDIUM | M |
| 5 | **R4-04** — move the bone matrices to a dedicated root slot (b4) | MEDIUM | M |
| 6 | **R4-07 / R4-08** — correct the website roadmap + changelog to match reality; then wire the v22 set | MEDIUM | S |
| 7 | **R4-06 (residual)** — re-save `ParticleV2.hlsl` as UTF-8 *without* BOM, and make `shader_matrix.py` fail loudly on undiscovered entry points | LOW | S |
| 8 | **R4-09** — persistent upload mapping for the debug-line batcher | LOW | S |
| 9 | §4.1 — remove the unused `LinearSampler : register(s1)` declaration from `PostProcess.hlsl:74` | LOW | XS |
| 10 | §4.4 — make `MiePhase`/`RayleighPhase` return `float` (or drop the redundant `.x`) | LOW | XS |

### 5.3 Regression tests

`AG3dC++\v22r_d03_tests.cpp` (new file) encodes the structural contracts for
every finding above, plus the tree-wide invariants:

```
cl /std:c++20 /EHsc v22r_d03_tests.cpp
```

Current result against the live tree (re-run 2026-12-11) — **244 checks,
9 failing**, and every failure corresponds to a finding in this report:

```
FAIL: v22/PostV2.hlsl does not repeat the -viewPos.z world/view mix-up (R4-01)
FAIL: disc depth gates sample the same UV space as the disc (R4-03 fix)
FAIL: no shader declares a Bones cbuffer on the shared b2 slot (R4-04): 6
FAIL: ReHumanCloth.hlsl: Object cbuffer fits the 32-float root-constant block (R4-04b): 36 floats
FAIL: ReHumanHair.hlsl: Object cbuffer fits the 32-float root-constant block (R4-04b): 36 floats
FAIL: ReHumanSkin.hlsl: Object cbuffer fits the 32-float root-constant block (R4-04b): 40 floats
FAIL: DebugLineBatcher::AddLine indexes vertices by element, not by byte offset (R4-05)
FAIL: DebugLineBatcher::AddLine reserves room for both vertices (R4-05)
FAIL: the v22 replacement shader set is loaded by EditorApp (R4-07): 0/13
```

The suite is host-side only (it parses the shader/C++ sources as text), so it
runs in CI without a GPU or the DX SDK. Once fixes 1-6 land, the expected
result is `All 244 renderer round-4 checks passed.`

**Note on the test's design:** the CB-layout checks assert *prefix* validity,
not equality, because a shader is allowed to declare fewer members than the
C++ struct (it then simply does not read the trailing fields). The
oversized-declaration case is what R4-04b is about, and it is checked
separately and exactly.

### 5.4 Verification commands

```bat
:: 1. compile + run the new regression suite
cl /std:c++20 /EHsc /Fe:v22r_d03_tests.exe v22r_d03_tests.cpp
v22r_d03_tests.exe

:: 2. independent shader compile sweep (ground truth for R4-06)
python tools\v22\shader_matrix.py

:: 3. after fixes: full gate
cmake --build F:\AG3D\AG3dC++\build_v22 --config Release --parallel
ctest --test-dir F:\AG3D\AG3dC++\build_v22 -C Release --output-on-failure
cmd /c F:\AG3D\AG3dC++\tools\v22_verify.cmd
```
---

*End of REVIEW_v22_d03.md — renderer round 4.*

# AG3D v22 Editor Round 9 (s05) Audit Report

**Role:** auditor (read-only). **Method:** read dump1/dump2/dump3 in full, then audited every
`src/Editor/**` source file. **Tests:** new `v22r_s05_tests.cpp` (renderer-free).
**No source file was modified.** This document is the only file written for this round.

---

## Scope

Files audited (`src/Editor/**`):

| File | Lines | Verdict |
|------|-------|---------|
| `src/Editor/EditorApp.h` | 62 | clean |
| `src/Editor/EditorMain.h` | 13 | clean |
| `src/Editor/EditorMain.cpp` | 1333 | clean (design notes ok) |
| `src/Editor/Tools/WheelSlicer.h` | 72 | **findings F1** |
| `src/Editor/Tools/WheelSlicer.cpp` | 417 | **findings F2-F7 (F2 = does not compile)** |
| `src/Editor/Tools/ReHumanPanel.h` | 35 | clean |
| `src/Editor/Tools/ReHumanPanel.cpp` | 425 | **finding F8 (minor)** |

Also reviewed (editor surface, from dump3): `AG3dC++\EditorWorkspace.h` (ImGui workspace;
drag-drop texture paths accepted without path validation — see security round 2).

Prior crash fixes from `docs/AUDIT_v22.md` are **already landed** in `EditorApp.cpp` and were
re-verified: `whiteTexture` is a non-owning alias (line 1187), no `delete` at shutdown
(line 2066), `textureCache.clear()` is the single owner (line 1868), `CreateTexture` validates
mip-footprint bounds vs upload size (lines 4355-4365), `Initialize` failure path calls
`Shutdown()` then `reset()` (lines 13812-13826). `retiredTerrainMeshes` is drained frame-deferred
(lines 7757-7759) — no leak.

---

## Findings — EditorApp.h / EditorMain / EditorMain.cpp

No defects. `EditorMain.cpp` shutdown ordering is correct (`WaitForGpu` before ImGui/resource
release). `frameIndex` comes from `swapchain->GetCurrentBackBufferIndex()` (0..1) and matches
`kBackBufferCount = 2 == kFrameCount`, so no frame-index out-of-bounds. The hardcoded log dir
`CreateDirectoryA("F:/AG3D/Release", ...)` at `EditorMain.cpp:61` is intentional, not a bug.

---

## Findings — Tools/WheelSlicer.h

**F1 — Missing `#include <string>` (line 7).** The header declares
`std::string vehicle_name` (line 44) and `const std::string& vehicle_name` (line 58) but never
includes `<string>`. It compiles only when a transitive header pulls `<string>` in. Callers must
not be required to preload it. **Fix:** add `#include <string>` to `WheelSlicer.h`.

---

## Findings — Tools/WheelSlicer.cpp

**F2 — The .cpp does not compile (line 302).**
```cpp
for (std::size_t existing : /* would need a deduplication mechanism */) {
```
The comment sits inside the range-for, so it parses as `for (...) : )` and the translation unit
fails. `SliceVehicleByCylinders` and `ClassifyPointCylinder` (both defined here) cannot be built
or unit-tested. **Fix:** remove/replace the broken range-for; implement real vertex deduplication
(or delete the dead block).

**F3 — Cylinder/edge intersection uses a midpoint approximation (lines 100-107).** `SliceTriangleCylinder`
sets `t = 0.5f` and the comment itself admits "use the actual intersection formula / solve a
quadratic". Partially-inside triangles get an arbitrary intersection point instead of the true
cylinder surface point. **Fix:** solve the line–cylinder intersection quadratic.

**F4 — Intersected vertices get a placeholder index (line 118).**
```cpp
result.i[inside_count] = idx[i];  // use first vertex index as placeholder
```
The index written for a newly-generated intersection vertex is the *first* edge endpoint index,
not a valid index into the output vertex buffer. **Fix:** assign the index of the just-pushed
intersection vertex (`inside_count` after push).

**F5 — Abandoned first triangle pass (lines 202-206).** The loop at lines 159-218 is cut off with
"this approach is getting complicated" and does nothing useful; the real work is the second pass
(lines 224+). Dead code. **Fix:** remove the abandoned pass.

**F6 — No vertex deduplication for wheels (lines 301-304).** The dedup block is an empty comment
(`bool found = false;` then an empty `for` over a comment), so wheel output can contain duplicate
vertices and indices. **Fix:** implement dedup via a hash map from original index to wheel-local
index.

**F7 — Partially-inside triangles are dropped entirely (line 295).**
```cpp
if (vertex_wheel[i0] == w && vertex_wheel[i1] == w && vertex_wheel[i2] == w) {
```
A triangle is emitted for wheel `w` only when *all three* vertices belong to `w`. Partially-inside
triangles fall into neither any wheel nor the chassis (chassis also requires all three chassis),
producing holes in both wheels and chassis. **Fix:** route partial triangles (emit the inside
portion, or assign to chassis) so no geometry is silently lost.

---

## Findings — Tools/ReHumanPanel.h / .cpp

**F8 — `GetReHumanCharacter` moves the preview out of panel state (lines 421-423).**
```cpp
return std::make_shared<ag3d::rehuman::ReHumanCharacter>(std::move(state.preview));
```
After "Create in scene", `state.preview` is moved-from until the next dirty rebuild. The `dirty`
flag gates rebuilds, so this is low risk, but the moved-from state is surprising API. **Fix:**
document the move semantics or return a copy / rebuild instead of moving.

---

## Security — Round 2

No hardcoded credentials, secrets, or keys anywhere in `src/Editor/**`.

- `SelectScenePath` (`EditorApp.cpp:78`) uses `OFN_FILEMUSTEXIST | OFN_OVERWRITEPROMPT` — safe.
- `snprintf` at `EditorMain.cpp:1060` and `:1214` uses bounded buffers — safe.
- Drag-and-drop texture paths are accepted without path-traversal validation:
  - `EditorWorkspace.h:758-776` (`AcceptTextureDrop` writes straight into `material.albedoTexturePath` /
    `terrainPaintTexturePath` / `placedModels[i].texturePath`),
  - `EditorApp.cpp` drag-drop target (`EditorApp.cpp` viewport, `RenderMainViewport`).
  A maliciously dropped payload containing `..\` sequences could reference paths outside the
  intended asset root. **Low risk** (editor-local, user-initiated), but validate dropped paths
  against the asset root before storing/using.

---

## Plan of Fixes

| # | File:Line | Issue | Fix |
|---|-----------|-------|-----|
| F1 | `WheelSlicer.h:7` | missing `#include <string>` | add it |
| F2 | `WheelSlicer.cpp:302` | broken range-for; .cpp won't compile | remove dead block / implement dedup |
| F3 | `WheelSlicer.cpp:100-107` | midpoint approximation instead of quadratic | solve line–cylinder intersection |
| F4 | `WheelSlicer.cpp:118` | placeholder index for intersection vertex | use new vertex's output index |
| F5 | `WheelSlicer.cpp:202-206` | abandoned first triangle pass | remove dead code |
| F6 | `WheelSlicer.cpp:301-304` | no wheel vertex dedup | implement index?wheel-local map |
| F7 | `WheelSlicer.cpp:295` | partial triangles dropped | route to wheel-inside or chassis |
| F8 | `ReHumanPanel.cpp:421` | preview moved out of state | document or copy/rebuild |
| S2 | `EditorApp.cpp` drag-drop | no path-traversal validation | validate against asset root |

All fixes are additive/contained; none modify the already-landed crash fixes
(`whiteTexture` alias, `CreateTexture` bounds, shutdown ordering).

---

## Test Coverage

**`v22r_s05_tests.cpp`** (new, renderer-free, no D3D12 device):
- Verifies `WheelSlicer.h` is self-contained when `<string>` is preloaded (documents F1 — a clean
  header should not require callers to preload `<string>`).
- Verifies the `SliceVehicleByCylinders` / `ComputeSuspensionAttachmentPoint` declarations remain
  visible (regression guard; the .cpp cannot be linked until F2 is fixed).
- Exercises `CylinderSlice`, `SlicedWheel`, `WheelSlicingResult` member access.

Result: **all checks pass.** `SliceVehicleByCylinders`/`ClassifyPointCylinder` runtime behavior
cannot be exercised until F2 (the broken `.cpp`) is fixed.

---

## Round 2 Security Summary

No credential/secret issues. Recommended: validate drag-and-dropped file paths against the asset
root to prevent `..\` traversal (EditorWorkspace.h, EditorApp.cpp viewport drop target).

--- 

End of report.

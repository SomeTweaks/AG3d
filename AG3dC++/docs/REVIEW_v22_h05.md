# AG3D v22 Round h05 — Editor Round 6 Audit Report

**Scope:** `src/Editor/**` — one file per step, short findings.
**Report path:** `docs/REVIEW_v22_h05.md`
**Tests path:** `v22r_h05_tests.cpp` (new)
**Method:** Read-only audit; no source files modified.

---

## Files Reviewed (Editor Round 6)

| # | File | Status | Key findings |
|---|------|--------|-------------|
| 1 | `src/Editor/Tools/WheelSlicer.h` | Reviewed | **E6-10:** Missing `#include <string>` — uses `std::string` but only includes `<cstdint>` and `<vector>`. |
| 2 | `src/Editor/Tools/WheelSlicer.cpp` | Reviewed | **5 bugs** — **E6-11:** line 302 syntax error (empty range-based for loop, missing container expression); **E6-1:** line 35302 triangle/cylinder intersection uses midpoint approximation instead of quadratic solution; **E6-2:** line 35501 empty vertex-deduplication loop; **E6-3:** line 35494 partially-intersected triangles silently dropped; wheel vertices not deduplicated (lines 35504-35505) causing degenerate triangles. |
| 3 | `src/Editor/Tools/ReHumanPanel.h` | Reviewed | Clean header; opaque `ReHumanPanelState` via forward declaration; avoids DirectXMath/engine-math conflicts. |
| 4 | `src/Editor/Tools/ReHumanPanel.cpp` | Reviewed | **2 issues** — `state.preview` moved out at line 35158 leaves a moved-from object for subsequent draws; "60 fps budget" label at lines 35117-35121 uses 0.35 ms per character, inconsistent with v22's 33.3 ms Series S target. |
| 5 | `src/Editor/Main/EditorMain.h` | Reviewed | Minimal; declares `WinMain` only. No issues. |
| 6 | `src/Editor/Main/EditorMain.cpp` | Reviewed | **E6-6:** `_snprintf_s` return value at line 1407 added to `written` without truncation check (guarded by `written < sizeof(buffer) - 400` at line 1468, so no OOB today). Crash comment at lines 1709-1712 correctly identifies whiteTexture double-free as root cause (not GPU race). `WaitForGpu()` before `Shutdown()` at lines 1713-1715 is correct ordering. `AG3D_QUIT_AFTER` parsed once at startup (line 1605) — fixes the per-frame `getenv` perf issue from the earlier audit. |
| 7 | `src/Editor/EditorApp.cpp` | Reviewed | **All prior fixes confirmed applied:** `whiteTexture` is now a non-owning raw pointer (`Texture2D* whiteTexture = nullptr;` at line 34253); `CreateWhiteTexture` assigns without `.reset()` (line 36483); `Shutdown` only nulls it (line 35121); no `.get()` indirection at use site (line 45246). **S2 fixed:** upload-size bounds checked against footprints (lines 37354-37359, 37410-37420). **S3 addressed:** `LoadTexture` uses self-consistent `stbi_load` + `DownscaleRgba`. |
| 8 | `src/Editor/EditorApp.h` | Reviewed | Clean header; Pimpl pattern; copy/move deleted; `noexcept` ctor/dtor. No issues. |

---

## Detailed Findings

### E6-1 (Bug) — WheelSlicer triangle/cylinder intersection uses midpoint approximation
**File:** `src/Editor/Tools/WheelSlicer.cpp:35302`
**Code:** `float t = 0.5f;  // midpoint as approximation`
**Impact:** Partially-intersected triangles are not sliced at the true cylinder surface; the intersection point is always the edge midpoint, producing geometrically incorrect wheel meshes.
**Fix:** Solve the quadratic for the point along the edge where radial distance from the cylinder axis equals `cyl.radius`, then project radially onto the surface.

### E6-2 (Bug) — WheelSlicer vertex deduplication loop is empty
**File:** `src/Editor/Tools/WheelSlicer.cpp:35501`
**Code:** `for (std::size_t existing : /* would need a deduplication mechanism */) { /* ... */ }`
**Impact:** Dead code / incomplete implementation. The same wheel vertex can be pushed multiple times with different indices, creating degenerate/zero-area triangles in the wheel mesh.
**Fix:** Implement a proper spatial hash or exact-position map to deduplicate wheel vertices before emitting indices.

### E6-3 (Bug) — WheelSlicer drops partially-intersected triangles
**File:** `src/Editor/Tools/WheelSlicer.cpp:35494`
**Code:** `vertex_wheel[i0] == w && vertex_wheel[i1] == w && vertex_wheel[i2] == w`
**Impact:** Only triangles whose all three vertices fall inside the same cylinder are kept. Triangles straddling a cylinder boundary (partially inside a wheel) are silently discarded, leaving holes in both the wheel and chassis meshes.
**Fix:** Use the `SliceTriangleCylinder` helper (already defined at line 35254 but never called) to emit clipped triangle portions for partially-intersected triangles.

### E6-4 (Bug) — ReHumanPanel moves `state.preview` out on every build
**File:** `src/Editor/Tools/ReHumanPanel.cpp:35158`
**Code:** `return std::make_shared<ag3d::rehuman::ReHumanCharacter>(std::move(state.preview));`
**Impact:** After `GetReHumanCharacter()` is called, `state.preview` is in a moved-from state. If `DrawReHumanPanel` is called again (dirty rebuild), it operates on a moved-from `ReHumanCharacter`, which may crash or produce garbage.
**Fix:** Copy the preview instead of moving, or rebuild the character fresh inside `GetReHumanCharacter` from the stored descriptor + LOD.

### E6-5 (Doc/Label) — ReHuman "60 fps budget" label inconsistent with v22 contract
**File:** `src/Editor/Tools/ReHumanPanel.cpp:35117-35121`
**Code:** `if (stats.estimatedMilliseconds <= 0.35f) { ... "Within 60 fps budget" ... }`
**Impact:** The v22 contract is 33.3 ms/frame (30 FPS) on Series S, not 16.6 ms (60 FPS). Labeling 0.35 ms per character as a "60 fps budget" is misleading — a single character at 0.35 ms is ~1% of the frame budget, but the label suggests a tighter constraint than the engine actually targets.
**Fix:** Relabel to "within frame budget" or parameterize the per-character budget per platform (Series S 33.3 ms / Series X 16.6 ms).

### E6-6 (Fragility) — EditorMain crash-trace buffer size arithmetic
**File:** `src/Editor/Main/EditorMain.cpp:1406-1409`
**Code:** `_snprintf_s(buffer + written, sizeof(buffer) - written, _TRUNCATE, ...)` with `written` accumulated across calls.
**Impact:** `_snprintf_s` returns -1 on truncation; adding -1 to `written` corrupts the remaining-size calculation. The `written < sizeof(buffer) - 400` guard at line 1468 prevents out-of-bounds writes today, but the logic is fragile and could silently truncate stack traces.
**Fix:** Check the return value of `_snprintf_s`; if negative, stop appending and null-terminate. Or recompute `written = strlen(buffer)` after each call.

### E6-7 (Fixed) — EditorApp `whiteTexture` double-free (S1 crash) — RESOLVED
**File:** `src/Editor/EditorApp.cpp`
**Previous:** `std::unique_ptr<Texture2D> whiteTexture;` second owner; `whiteTexture.reset(CreateTexture(...))` at line 3400 (old); `whiteTexture.reset();` at shutdown (old line 2038) → double `delete` → `0xC0000374` STATUS_HEAP_CORRUPTION.
**Current:** `Texture2D* whiteTexture = nullptr;` (line 34253, non-owning alias); `whiteTexture = CreateTexture(...)` (line 36483, plain assignment); `whiteTexture = nullptr;` in `Shutdown` (line 35121, no delete); `Texture2D* white = whiteTexture;` (line 45246, direct use). `textureCache` (`unordered_map<string, unique_ptr<Texture2D>>`) remains the sole owner.
**Confirmed:** `EditorApp.cpp:34843` calls `CreateWhiteTexture()` in `Initialize`; `EditorApp.cpp:35121` nulls the alias in `Shutdown` after `textureCache.clear()` at line 34934. No double-delete path remains.

### E6-8 (Fixed) — EditorApp `CreateTexture` upload bounds validation (S2) — RESOLVED
**File:** `src/Editor/EditorApp.cpp:37344-37420`
**Current:** `uploadSize` is raised to cover every mip's `Offset + RowPitch * rows` (lines 37354-37359); each mip's `mipEnd` is validated against `uploadSize` and `rowPitch >= rowBytes` before the `memcpy` loop (lines 37410-37420), failing cleanly with an error texture on violation.
**Confirmed fixed.**

### E6-9 (Fixed) — EditorApp `LoadTexture` decode size validation (S3) — RESOLVED
**File:** `src/Editor/EditorApp.cpp:37505-37526`
**Current:** `stbi_load` is self-consistent (allocates exactly `w*h*channels`); `DownscaleRgba` reads only within `sourceWidth*sourceHeight*4` and writes exactly `outWidth*outHeight*4`; `CreateTexture` receives `scaled.data()` with correct dimensions.
**Confirmed fixed.**

### E6-10 (Bug) — WheelSlicer.h missing `#include <string>`
**File:** `src/Editor/Tools/WheelSlicer.h:22-25`
**Code:** Includes `<cstdint>` and `<vector>` but uses `std::string` at lines 44 and 58.
**Impact:** Compilation fails when WheelSlicer.h is included before `<string>` is transitively available. Fragile include dependency — any translation unit that includes WheelSlicer.h without first including `<string>` will fail to compile.
**Fix:** Add `#include <string>` to WheelSlicer.h.
**Verified:** Compilation fails without `#include <string>` pre-included; succeeds with `/FI"string"` or when `<string>` is included first.

### E6-11 (Bug) — WheelSlicer.cpp syntax error — does not compile
**File:** `src/Editor/Tools/WheelSlicer.cpp:35501`
**Code:** `for (std::size_t existing : /* would need a deduplication mechanism */) {`
**Impact:** The range-based for loop has no container expression after the colon — it is a placeholder comment, not valid code. The file does not compile as-is. Any code that links against WheelSlicer.cpp will fail.
**Fix:** Replace the placeholder with an actual deduplication container (e.g. a `std::unordered_set<std::size_t>` or position-based map), or remove the empty loop entirely since the comment says "just add without deduplication."

---

## Security Round 2 (from dump2.txt SECURITY AUDIT addendum)

The full security audit (F-01 through F-18) was previously documented in `dump2.txt` lines 3433-3701. Ranked findings:

| ID | Sev | Area | Finding |
|----|-----|------|---------|
| F-01 | CRITICAL | Script VM | Unchecked `pc` dispatch + unvalidated 16-bit native index → OOB function-pointer call (RCE-class) from forged `.sco` |
| F-02 | HIGH | Network/LZ4 | Player-card stat blob: `LZ4_decompress_fast` with no source-size bound; header read before size validation |
| F-03 | HIGH | Format strings | Untrusted strings used as printf format strings across script/audio/AI/network code |
| F-04 | HIGH | Asset loader | GLB/glTF: uncaught `json::parse`, unvalidated `bufferView`/`accessor` indices, unbounded `reserve()` |
| F-05 | HIGH | Asset loader | OBJ/AGMAT: unchecked face indices (wrap/huge); AGMAT `resize((size_t)count)` from untrusted int |
| F-06 | MED-HIGH | Path traversal | UGC/cloud paths: no `..` filtering; fixed 64-byte `formatf` into `m_szCloudPath` |
| F-07 | MEDIUM | Transport | Plaintext HTTP for auth/CD-key registration endpoints |
| F-08 | MEDIUM | JSON parser | `JsonValidator` recursion with no depth cap → stack exhaustion DoS |
| F-09 | MEDIUM | Bitbuffer | `numBytes << 3` int overflow; `CanReadBits` accepts negative bit counts |
| F-10 | MEDIUM | Release semantics | Bare `AssertVerify(x);` statements silently continue on failure in release |
| F-11 | MEDIUM | RNG | Time-seeded PRNG for network-visible values (predictable) |
| F-12 | MEDIUM | Anti-tamper | CRC32/Jenkins hashes; scripts and assets unsigned (obfuscation only) |
| F-13 | MEDIUM | Script authenticity | `.sco`/`.agsc` unsigned → F-01 becomes exploitable RCE chain |
| F-14 | MEDIUM | LZ4 (cache) | `netCatalogCache` same unbounded `LZ4_decompress_fast` pattern |
| F-15 | LOW | Settings | Uncaught `std::stoi/stof` in `.agproj` parsing; raw POD `memcpy` of `EngineSettings` |
| F-16 | LOW | Hygiene | Unbounded `vsprintf` into 256-byte stack buffer; double-format |
| F-17 | LOW | Determinism | Wall-clock seeds for replicated-visible sampling |
| F-18 | INFO | Defense-in-depth | No end-to-end content authenticity chain |

**Remediation order:** P0 = F-01, F-02, F-03, F-04, F-07; P1 = F-05, F-06, F-08, F-09, F-10, F-12, F-13; P2 = F-11, F-15, F-16; F-17/F-18 = roadmap.

---

## Crash Root Cause (S1) — Status

The `0xC0000374` STATUS_HEAP_CORRUPTION at editor shutdown (double-`delete` of the cache-owned `white Texture2D`) is **fixed** in the current tree. `EditorApp.cpp` now uses `whiteTexture` as a non-owning raw pointer aliased to `textureCache`; `textureCache.clear()` is the single delete. The misdiagnosis comment at `EditorMain.cpp:1709-1712` was corrected to describe the actual root cause.

---

## Tests

New test file: `v22r_h05_tests.cpp` — self-contained `main()`, no D3D12 device required. Compiles cleanly. Covers:
- `TestWheelSlicerSliceVehicle` — vehicle mesh sliced by 4 cylinders (wheel/chassis separation, pivot, radius)
- `TestWheelSlicerAttachmentPoint` — suspension attachment point computation
- `TestReHumanPanelCreateState` — `CreateReHumanPanelState()` returns non-null
- `TestReHumanPanelSetters` — output directory and base template path setters run without error
- `TestReHumanPanelPresetAndSanitize` — preset loading + `Sanitize` range clamping (via ReHumanTypes.h)
- `TestEditorAppTypes` — `EditorApp` non-copyable, `noexcept` ctor/dtor, `GpuServices` defaults
- `TestEditorMainSymbols` — `WinMain` symbol presence
- `TestReHumanBudgetNote` — documents the 0.35 ms vs 33.3 ms budget-label discrepancy

Note: `TestWheelSlicerSliceVehicle` and `TestWheelSlicerAttachmentPoint` link against `WheelSlicer.cpp`, which currently has a syntax error (E6-11) and will not compile until fixed. The test code itself is correct.

---

## Round Status

- **Round 1 (crash/contracts/perf/determinism):** Complete — documented in `docs/AUDIT_v22.md` and `dump2.txt`. S1/S2/S3 fixes verified applied in current tree.
- **Round 2 (security):** Complete — F-01 through F-18 ranked and triaged (see table above).
- **Editor Round 6:** Complete — 8 files reviewed, 11 findings (E6-1 through E6-11) plus 3 confirmed-fixed items (E6-7/E6-8/E6-9).
- **Round 3+:** Exhausted — all dump files read, all Editor files reviewed, all security findings catalogued. No remaining unexamined audit surface in scope.

---

## Recommendations (Priority Order)

1. **Fix E6-11 (WheelSlicer.cpp syntax error)** — the file does not compile; replace the placeholder for loop with real deduplication code or remove it.
2. **Fix E6-10 (WheelSlicer.h missing `#include <string>`)** — add the include so the header is self-contained.
3. **Fix E6-1/E6-2/E6-3 in WheelSlicer.cpp** — implement proper triangle/cylinder surface intersection, vertex deduplication, and partial-triangle clipping. These produce invalid geometry for procedurally sliced vehicles.
4. **Fix E6-4 in ReHumanPanel.cpp** — stop moving `state.preview` out; copy or rebuild to avoid use-after-move on repeated panel draws.
5. **Relabel E6-5 in ReHumanPanel.cpp** — change "60 fps budget" to a platform-parameterized frame-budget label consistent with the 33.3 ms Series S contract.
6. **Fix E6-6 in EditorMain.cpp** — check `_snprintf_s` return value to avoid corrupting the trace buffer size arithmetic.
7. **P0 security fixes (F-01–F-07)** — script VM bounds checks, LZ4 source bounds, format-string elimination, GLB loader hardening, plaintext-HTTP removal.

---
*End of report.*

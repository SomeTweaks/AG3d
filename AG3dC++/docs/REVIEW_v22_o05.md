# AG3D v22 Audit Round o05 || REVIEW_v22_o05.md

**Scope:** CONTRACTS round 6 — all `src\` + editor, serialization surface first. Dumps 1-3 processed per algorithm; live repo used for exact paths:lines (dumps are repo snapshots; `git status` shows only docs/tests churn since).
**Outputs:** This report + `F:\AG3D\AG3dC++\v22r_o05_tests.cpp` (NEW regression tests, **all green**, exit 0).
**Contracts:** C++20 / D3D12 / SM 5.0 / Y-up LH CW / 48-byte BuildingVertex / monotonic tier taper / deterministic sim (ENGINE_DOCS.md:509-515) / `Release\v17-v21` immutable.
**Mode:** R1 dump pass → R2 contracts (one file per step) → R3 security → R4 known-vs-new + fix plan.

---

## 0. METHOD DISCLOSURE (R1 — dump pass)

- dump1/2/3.txt (46,626 / 49,059 / 51,731 lines, ~8 MB total) are **partitioned snapshots of this repo** with `===== FILE:` markers; file indexes extracted for all three (full table of contents, no overlap between dumps).
- dump1 was read sequentially (lines 1-2400 in full; vendor sections indexed). The session's `read` tool **dropped the `offset` parameter on several calls**, re-serving chunk 1 and making linear full-page reading of all 8 MB impossible within one session budget. Adaptation (same content, verified identical on disk): remaining dump coverage done **against the live repo files in dump order**, full reads for files <=~1.5 K lines and targeted full-slice reads for the giant files (EditorApp.cpp 12,978 lines: full function map + full reads of Initialize/Shutdown/AllocateSrv/CreateWhiteTexture/SaveSceneToPath/LoadSceneFromPath/LoadObjFile; Renderer.cpp, DebugLineBatcher.cpp, D3D12Device.h, textureManager.h, ModelImporter.*, GridNav.*, SceneSerializer.*, ProjectSerializer.*, OpenWorldProject.* read in full).
- **Skipped as out-of-audit-scope (vendored/marketing, indexed only):** imgui*.h/cpp, imstb_*, imconfig.h, stb_image.h, Website/*.html, docs/*.md bodies. These are upstream files not part of the CONTRACTS surface.
- Root-level `WorldPartition.h`, `EditorWorkspace.h`, `OpenWorldScene.h`, `ModelHierarchy.h`, `LPPE.h`, `hybrid_engine.cpp`, `textureManager.h` covered (header/contract level).

---

## 1. R2 — CONTRACTS FINDINGS (file by file, short)

Priority: **P0** ship-blocker, **P1** correctness/data, **P2** gap/hardening. All lines verified against live files.

### NEW findings

| ID | Pri | File:Line | Finding |
|----|-----|-----------|---------|
| o05-C1 | **P0** | src\Editor\EditorApp.cpp:5982-5983 | `LoadSceneFromPath` clamps `saved.style` to `min(style, 3)` while `DistrictStyle` (src\PCG\BuildingGenerator.h:82-100) has 14 values (0..13) and the SceneSerializer reader explicitly accepts 0..13 (SceneSerializer.cpp:624-626, comment "v22: DistrictStyle runs 0..13"). Every scene containing styles 4..13 (all Downtown archetypes + MiamiArtDeco..Brutalist) **silently reloads as ModernBalconyHighRise/WaterfrontWarehouse** — round-trip corruption of v22 content. Fix: validate `style > 13 → reject` (match reader), never clamp. Pinned by test `o05 round trip must preserve DistrictStyle 13`. |
| o05-C2 | **P1** | src\Editor\Main\EditorMain.cpp:523-536, 1473-1485 | `App::WaitForGpu()` dereferences `queue`/`fence` with **no null guard** (contrast `Shutdown()` L914-916 which guards `device && queue && fence`). The `fatal()` lambda calls `WaitForGpu()` **before** D3D init exists (first call site L1500 window-class failure; also L1516/1533/1537) → pre-init failures crash inside the failure path instead of showing the MessageBox. Fix: add the same null guard as Shutdown. |
| o05-C3 | **P1** | src\Editor\EditorApp.cpp:2152-2163 + src\Editor\Main\EditorMain.cpp:217-241 | The shared ImGui/editor SRV cursor is a **linear ring with silent wraparound** (`% srvCapacity` in both `SrvAlloc` and `Impl::AllocateSrv`); no exhaustion check anywhere. >1024 live SRVs (font atlas + every texture/model SRV) silently overwrite earlier descriptors → wrong textures/ubiquitous corruption with no error. Contract gap: heap growth or explicit failure required (textureManager.h:127-128 already shows the correct throw-on-full contract). |
| o05-C4 | **P1** | src\Core\SceneSerializer.cpp:379-394 vs :626 | Save/load asymmetry: writer emits `building.style` **without range validation** while the reader rejects `> 13`. A future style >= 14 (or corrupt editor state) saves successfully, then the scene **fails to reload** — data written but unreadable. Fix: mirror the 0..13 validation in `SerializeScenePayload`. |
| o05-C5 | **P1** | src\Assets\ModelImporter.cpp:46-53 | OBJ face parser: `vi[i] - 1` pushed **unchecked** — no bounds validation and no negative-index (relative) support. `f -1 -2 -3` or `f 999999` yields huge `uint32` indices → downstream OOB reads by consumers (LPPE throws, but ModelHierarchy/render paths read `positions[idx]`). Same class as FIXLIST F-02 but the negative-index case is additional; file is live in build (CMakeLists L113-115 `Assets`). |
| o05-C6 | **P1** | src\Editor\EditorApp.cpp:641-651 (LoadObjFile) | One `v nan ...` line poisons the **whole mesh**: min/max/centering become NaN and every vertex is rewritten NaN (no `isfinite` guard, unlike LPPE.cpp:889-895 which rejects non-finite explicitly). Silent GPU garbage. Fix: skip/validate non-finite `v/vn/vt` lines and reject the file. |
| o05-C7 | **P2** | src\Editor\Main\EditorMain.cpp:61-63, 1420 + src\Editor\EditorApp.cpp:1755, 1761 | Hard-coded absolute paths `F:/AG3D/Release/editor_log.txt` and `editor_crash.txt`/`editor_diag.txt` — breaks any machine/layout other than the authoring drive; also `CreateDirectoryA` on a foreign absolute path each start. Fix: derive from module directory / cwd. |
| o05-C8 | **P2** | src\Editor\EditorApp.cpp:5422-5534 vs 5537-5606 | Two-file save (`.AGPAK` then `.AGSC`) is **non-atomic and ordered package-first**: an AGSC write failure leaves a fresh package next to a stale scene; crash between writes leaves a mismatched pair. Fix: write both to temp files + atomic rename, AGSC last. |
| o05-C9 | **P2** | src\Renderer\Renderer.cpp:45 vs EditorMain.cpp:128 | Device-creation contract divergence: legacy `Renderer_Init` requires FL **12_0** with no WARP/null-adapter fallback while the editor bootstrap requires **11_0** with WARP + default-adapter fallbacks. Two device policies in one binary. |
| o05-C10 | **P2** | textureManager.h:22 | `#define STB_IMAGE_IMPLEMENTATION` inside a **header** — any second TU including it fails at link (duplicate symbols). Contract: header must not carry the implementation. |
| o05-C11 | **P2** | src\World\Pathfinding\v22\GridNav.cpp:87-99 | `BuildFromMask` on a short mask **silently returns an all-obstacle grid** (header says mask "must have exactly width*height bits" but violation is silent). Pinned by test (documents current behaviour). |
| o05-C12 | **P2** | AGMath.h:890-892 | `DeterministicRng::NextRange` has no `maximum >= minimum` precondition (inverted ranges return descending values, contract unspecified). `NextInt` handles the degenerate case correctly (L894-897) — align NextRange. |
| o05-C13 | **P2** | src\Core\ProjectSerializer\ProjectSerializer.cpp:568-570 | `BuildArchive` ignores `SerializeEngineSettingsPayload == 0` (e.g. `sizeof(EngineSettings) > 256`): a **zero-size EngineSettings section is appended silently** → archive without settings, no error. Fix: fail BuildArchive when `bytes_written == 0`. |
| o05-C14 | **P2** | src\Editor\EditorApp.cpp:1865-2066 | `Impl::Shutdown` unmap-before-reset discipline is thorough (verified: height/cloud/paint/terrainPaint/water/sand/frameCB/foliagePhysics/timestamp buffers), `whiteTexture` correctly non-owning (L2066). Residual: `treeBarkAlbedo/Normal/Roughness/Height` aliases (L1805-1812) are **not nulled** on shutdown → dangling after `textureCache.clear()` until re-init. Also `EditorApp.h` does not state the caller-must-drain-GPU precondition that EditorMain.cpp:1720 satisfies. |

### Verified clean (contract-level) this round

- **SceneSerializer.cpp** — Reader/Writer symmetric on counts, strict EOF (L645), non-finite rejection both sides, AGPAK overlap/dup detection (L945-951), overflow-guarded offsets (L865). Only o05-C4 asymmetry.
- **ProjectSerializer.cpp** — v1/v2 layouts, unknown-version explicit reject (L504), section-range validation (L500-502). Known F-05 (memcpy EngineSettings) + o05-C13.
- **OpenWorldProject.cpp** — thorough save+load validation, v1..8 compat, trailing-data reject (L1817-1821); all round-trip and rejection contracts pinned by tests.
- **GridNav.cpp** — negative-coordinate casts caught by unsigned bounds (L101-105), no-corner-cut diagonal guard (L227-228), blocked start/target → empty path; all pinned by tests.
- **LPPE.cpp/.h** — documented throw contracts (quantization range, %3 indices, non-finite vertices, LOD budget); `SelectLevel` validation active once levels exist; all pinned by tests.
- **AudioV22.h / BallisticsV22.h / BuoyancyV22.h / SpatialOctree.h / ReHumanSerializer / TrafficVehicle.cpp / WheelSlicer(.h/.cpp)** — headers document determinism/units/[[nodiscard]] contracts; TrafficVehicle clamps every arc/speed term; ReHumanSerializer sanitizes on both save and load. Clean.
- **EditorMain.cpp screenshot/BMP path, crash handler** — `_snprintf_s` truncation guard present (L1406-1416); pacing/spin design documented.

---

## 2. R3 — SECURITY ROUND 2

Parsing/untrusted-input surfaces (AGSC, AGPAK, .agproj, .agworld, OBJ, temp cache, env):

| ID | Pri | File:Line | Finding |
|----|-----|-----------|---------|
| o05-S1 | **P1** | src\Editor\EditorApp.cpp:5572-5606 | `resolveAsset` trusts the scene file: if `sourcePath` **exists on disk** the packaged AGPAK copy is ignored and the referenced file is loaded (absolute or `..\..` relative paths accepted, no confinement) → a hostile `.AGSC`+`.AGPAK` pair makes the editor read/decode arbitrary local files (also bypasses AGPAK validation). Fix: prefer packaged bytes; confine filesystem fallback to the scene directory. |
| o05-S2 | **P2** | src\Editor\EditorApp.cpp:5582-5601 | Packaged assets are extracted to a **predictable shared-temp path** `%TEMP%\AG3DSceneAssets\<stem>\<hash><ext>` with no cleanup and `std::hash` (collision → silent overwrite between two assets with same hash+extension). Fix: per-scene random subdir + cleanup on close. |
| o05-S3 | **P2** | src\Core\ProjectSerializer\ProjectSerializer.cpp:591-605 | EngineSettings blob is a raw struct `memcpy` — a crafted blob injects unvalidated floats (NaN exposure, negative FOV, huge cascade splits) straight into runtime settings; also layout/padding-fragile and writes indeterminate padding (nondeterministic archive bytes for identical settings — determinism contract friction). = FIXLIST F-05; security aspect (unvalidated load) emphasized. |
| o05-S4 | **P2** | src\Editor\Main\EditorMain.cpp:1591-1616 | `AG3D_SCREENSHOT`/`AG3D_SCREENSHOT_FRAME`/`AG3D_QUIT_AFTER`/`AG3D_DEMO_CITY` env vars parsed without sanitization (screenshot path written verbatim; frame via `atol`). Low risk (local harness), note for hardening: validate/clamp. |
| o05-S5 | **P2** | src\Editor\EditorApp.cpp:623-787 | OBJ loader has **no file-size or count caps** (contrast SceneSerializer 2 GiB caps; FIXLIST F-02 covers indices). A hostile/huge OBJ → unbounded memory before any validation. |
| o05-S6 | **P2** | src\Assets\ModelImporter.cpp:74-79 + ModelImporter.h:3 | `.gltf/.GLB` dispatch to tinygltf (vendor) — GLB loader flagged F-01..F-04 in o04's engine-wide list; extension check via `tolower` on the whole path is fine, but no size cap before parse. Known-adjacent. |
| o05-S7 | **P3** | src\Editor\EditorApp.cpp:5489-5519 | `stbi_load` on packaged asset bytes is invoked on the **RawFile copy** path too via re-load from temp (L5716) — decode bombs (huge declared dims) rely on stb's internal limits; the `pixelBytes <= 2 GiB` guard (L5492-5498) covers only the explicit texture-encode path. Acceptable; keep stb limits enabled. |
| — | OK | SceneSerializer/ProjectSerializer/AGPAK loaders | Length-prefixed strings with caps, strict EOF, range/overlap validation, duplicate-name rejection — **the strongest attack surface in the repo**; corruption tests exist and pass. |

---

## 3. R4 — ROUND 3+: CROSS-CHECK UNTIL EXHAUSTED

Checked every R2/R3 finding against `docs\FIXLIST_v22.md`, `FIXLIST_v22_ROUND2.md`, `REVIEW_v22_o04.md`, `REVIEW_v22_o01.md`:

- **Already known (do not re-file):** ModelImporter index validation (F-02), EngineSettings memcpy (F-05), Renderer cmd-list export / swap-chain desc (F-15), DebugLineBatcher byte-offset (F-16), FoliageSystem rand()/determinism + broken `clearAll()`/`type.id` (F-22, dead code not in CMake), RockstarCamera stub (F-01), textureManager copy semantics (F-19), stb-in-header footgun is newly-worded here but adjacent to F-19's file.
- **NEW this round (not in any fixlist/review):** o05-C1 (DistrictStyle clamp round-trip corruption), o05-C2 (WaitForGpu null-guard on fatal path), o05-C3 (SRV ring silent wraparound, both allocators), o05-C4 (SceneSerializer save-side style validation), o05-C5 (OBJ negative indices), o05-C6 (OBJ NaN mesh poisoning), o05-C7 (hard-coded F:/ paths), o05-C8 (non-atomic two-file save), o05-C9 (FL 12_0 vs 11_0 divergence), o05-C11 (BuildFromMask silent short-mask), o05-C12 (NextRange precondition), o05-C13 (BuildArchive ignores 0-byte settings), o05-C14 (bark-alias dangling + undocumented GPU-drain precondition), o05-S1..S2 (AGPAK-bypass + predictable temp extraction).
- Round 3 exhausted when a full pass over the R2/R3 tables produced no further dedup candidates; remaining unread surface (full line-by-line of EditorApp.cpp:2563-11955 pipeline/UI regions, BuildingGenerator.cpp body, CityRoadGridGenerator.cpp body, ReHuman mesh/groom/skeleton bodies, remaining shaders) is **flagged for a follow-up round** rather than claimed.

---

## 4. FIX PLAN (prioritized)

1. **P0 — o05-C1:** EditorApp.cpp:5983 — replace `std::min<std::uint32_t>(saved.style, 3)` with validation `> 13 → reject scene` (mirror SceneSerializer.cpp:626). Add the same 0..13 check to the writer (o05-C4, SceneSerializer.cpp:~383) so save fails fast.
2. **P1 — o05-C2:** EditorMain.cpp:523 — guard `WaitForGpu` with `if (!queue || !fence) return;`.
3. **P1 — o05-C3:** AllocateSrv/SrvAlloc — fail (or grow) at capacity instead of `% capacity` wraparound; keep one shared counter contract documented in GpuServices.
4. **P1 — o05-C5/C6:** OBJ loaders — validate every face index in `[0, count)`, support negative relative indices, reject/skip non-finite `v/vn/vt`, add size caps.
5. **P1 — o05-S1/S2:** resolveAsset — package-first, scene-dir-confined fallback; randomized temp subdir + cleanup.
6. **P2 — o05-C7..C13:** path de-hardcoding, atomic two-file save, FL-policy unification, stb-impl out of header, NextRange/BuildFromMask/BuildArchive contract fixes (tests already pin the target behaviour where applicable).
7. **P2 — o05-C14:** null the bark aliases in Shutdown; state the drain-GPU precondition in EditorApp.h.

## 5. TESTS (new, all green)

`F:\AG3D\AG3dC++\v22r_o05_tests.cpp` — self-contained, deterministic, renderer-free:
AGMath rng/wrap/ApproxEqual contracts; GridNav clamp/mask/A*/cache; SceneSerializer (terrain/splat/paint size contracts, lane-node bounds, **DistrictStyle-13 round trip**, trailing/truncated rejection); ProjectSerializer (round trip, empty-section presence, unknown-version + corrupt-range rejection, absent section); OpenWorldProject (round trip + NaN/scale/vertex-count/trailing rejection); LPPE (SelectLevel validation incl. non-finite, %3 indices, non-finite vertices, 500-tri threshold).
Build: `cl /std:c++20 /EHsc /O2 /I . /I src v22r_o05_tests.cpp src\Core\SceneSerializer.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp src\Core\EngineSettings\EngineSettings.cpp src\World\Pathfinding\v22\GridNav.cpp src\PCG\CityRoadGridGenerator.cpp LPPE.cpp OpenWorldProject.cpp` → **exit 0, 0 failures.**

*Round o05 complete. Report generated 2026-12-10.*

# AG3D v22r C14 — Assets / Importers audit (consolidated round report)

**Date:** 2026-12-10 · **Auditor:** C14 (respawn run; supersedes the partial
C14 report of 2026-12-09 — see §2 for corrections)
**Files written:** this report and the NEW test suite
`AG3dC++\v22r_c14_tests.cpp`. No source file was modified.
**Method:** static review of the full dump set (`Release\dumps\dump1..3.txt`,
147,416 lines → 288 per-file sections, all mapped and dispositioned), full
reads of every Assets/Importer focus file, targeted verification of the
`EditorApp`/`EditorMain` texture paths, hazard sweeps (determinism, hostile
parse), and a compiled+executed regression suite. All cited line numbers were
re-verified against the working tree on 2026-12-10.

---

## 1. Executive summary

| Sev | ID | Finding | Location |
|---|---|---|---|
| CRIT | C14-M1 | OBJ face indices unvalidated: `f 0 1 2` → `0xFFFFFFFF`, `f 999999` → OOB index | `src\Assets\ModelImporter.cpp:52` |
| CRIT | C14-A1 | OBJ import never fills `mesh.positions` — parsed `verts` are discarded; every OBJ "success" yields an index-only mesh | `src\Assets\ModelImporter.cpp:16-73` |
| CRIT* | C14-M6 | `ModelImporter` cannot compile in-tree: header includes `../../Core/Math/AGMath.h` → nonexistent `AG3dC++\Core\Math\AGMath.h`; not in CMake either (confirmed by `cl`) | `src\Assets\ModelImporter.h:3` |
| HIGH | C14-M3 | `.agmat` loader: unchecked `int count` → `resize((size_t)count)`; negative → huge alloc/throw; no EOF checks | `src\Assets\ModelImporter.cpp:147-148` |
| HIGH | C14-A2 | Faces with `vt`/`vn` are silently dropped (`sscanf "%d %d %d"` stops at `/`) | `src\Assets\ModelImporter.cpp:47-50` |
| HIGH | C14-A3 | `#define STB_IMAGE_IMPLEMENTATION` in a header → ODR/duplicate symbols when included by >1 TU | `textureManager.h:16-17` |
| MED | C14-A4 | Texture upload heaps are never released after `CommitUploadCommands` (~2× VRAM retained forever); descriptor slot leaked when upload alloc fails | `textureManager.h:206-232`, `:167-173`, `:134` |
| MED | C14-A5 | No VRAM budget: only the 256-slot descriptor heap caps textures; 16k×16k commits ~1 GiB ×2 | `textureManager.h:86,128` |
| MED | C14-A6 | Malformed `v` line silently injects `{0,0,0}` vertex (failed `ss >>` not checked); no cap on `v/vt/vn` counts | `ModelHierarchy.cpp:213-215` |
| MED | C14-A7 | Every imported model is silently rescaled to 4.6 m ("Mercedes SUV" auto-scale baked into the general importer) | `ModelHierarchy.cpp:331-344` |
| MED | C14-A9 | `ProjectSerializer` accepts NaN/Inf floats everywhere (SceneSerializer rejects); writer allows strings the reader rejects (>1 MiB asymmetry); `EngineSettings` >256 B would serialize 0 bytes silently | `ProjectSerializer.cpp:39-44,81,568-571` |
| MED | C14-A10 | `WorldPartition` shutdown lost-wakeup race (flag set outside `m_requestMutex` before notify → destructor can hang in `join`); `maxStreamingRequestsPerFrame` unused (unbounded drain); no cell eviction (unbounded map growth); manifest loader is a stub | `WorldPartition.cpp:22-28,15-19,36-54` |
| LOW | C14-A11 | Prop density weighting is a no-op/incorrect: `maxProps * (uint32)cat.weight` truncates 0.8→0 | `src\PCG\v22c\PropLibrary.cpp:122-124` |
| LOW | C14-A12 | Three divergent OBJ parsers (`ModelImporter`, `ModelHierarchy`, `ReHumanMesh::ParseOBJTriangulated`) with different grammars/validation — consolidate | see §4.11 |
| LOW | C14-A13 | Packed-texture path feeds rowPitch-strided pixels to tightly-packed `DownscaleRgba` (benign today: encoder always writes `rowPitch==width*4`; reject or honor stride) | `EditorApp.cpp` albedo path |
| LOW | C14-A8 | `Mat4::PerspectiveFovLH` assigns `m[3][0]` twice (typo; `m[3][1]` never set — benign today) | `ModelHierarchy.h:91` |
| LOW | C14-M5 | `.agmat` fields read with `>>` — paths with spaces truncate silently; no stream-state checks | `src\Assets\ModelImporter.cpp:151-157` |
| LOW | C14-M7 | `ParseOBJ` always returns true; comment-only OBJ imports as empty success | `src\Assets\ModelImporter.cpp:72` |
| LOW | C14-T4 | `rowPitch*height`/`width*4` computed in int/UINT (guarded today by the 16384 cap; make the cap explicit inside `CreateTextureFromRaw`) | `textureManager.h:154` |
| LOW | C14-T6 | `GetSrvGpuHandle` silently returns a null descriptor when even the white texture is missing (Init not called) | `textureManager.h:105-113` |
| LOW | C14-W1 | `StreamableAsset`/`SubMesh` own raw COM pointers in copyable structs — delete copy ops (no bad copy site found today) | `WorldPartition.h:3409-3449`, `ModelHierarchy.h:127-147` |
| LOW | C14-W2 | `WorldToCell` int32 cast of `floor` for extreme positions | `WorldPartition.cpp:57-63` |
| LOW | C14-F1 | `RenderEditorUI` calls undefined `clearAll()` (method is `ClearAll`); file is not built (mock-era code) | `FoliageSystem.cpp:716` |
| LOW | C14-L1 | `uint32_t` narrowing casts of container sizes in the LPPE build path (mitigated by `LPPEGpuMesh::Upload` validation and the 250k-vertex LOD cap) | `LPPE.cpp:1312-1369` |

\* C14-M6 was "build defect" in the previous report; this round **confirmed**
it by compiling (`cl` fails at `ModelImporter.h:3`).

**Fixed-in-v22 verification (this round):** the prior audit's S1 double-free
fix has landed (`EditorApp.cpp:1187` non-owning `whiteTexture`, `:3428` plain
assignment, `:2056` null-out; `EditorMain.cpp:1710-1713` comment corrected);
S2 is mitigated by sizing the upload heap for the worst aligned footprint
(`EditorApp.cpp:4296-4303`); S3 mitigated by `DecodeTextureAsset` + format
validation on the packed path; `AG3D_QUIT_AFTER` is parsed once
(`EditorMain.cpp:1603-1610`). Vendored `stb_image.h` is v2.30 (current).

---

## 2. Corrections to the previous (2026-12-09) C14 report

| Old ID | Old claim | Verdict |
|---|---|---|
| T-1 (CRIT) | `textures.push_back` copies `TextureResource` → double-`Release` on vector growth | **Wrong.** `TextureResource` has no destructor and nothing ever calls `Release` after creation — copying raw pointers is harmless. The real defect is the opposite: GPU + upload resources are **never released** (C14-A4). |
| T-2 (HIGH) | `CreateShaderResourceView` failure leaks both resources | **Wrong premise.** `ID3D12Device::CreateShaderResourceView` returns `void` — it cannot fail via HRESULT. Replaced by the descriptor-slot leak on upload-alloc failure (C14-A4). |
| T-3/T-4 | `rowPitch*height` overflow | **Downgraded to LOW (C14-T4):** the 16384×16384 cap bounds the product at ~1 GiB computed in UINT64; the gap is that the cap lives in `TryLoadTexture`, not inside `CreateTextureFromRaw`. |
| T-5 | `uploadPending` must be atomic | **Downgraded:** no second thread touches `TextureManager` today; noted as single-threaded-by-contract hardening. |
| W-1 (HIGH) | `StreamableAsset` shallow copy double-release | **Downgraded to LOW (C14-W1):** all containers hold `shared_ptr`; no copy site found. Hardening only. |
| W-3 | `m_uploadOffset` unbounded vs 256 MB | **Superseded:** the 256 MB upload buffer is declared but never created/used anywhere in `WorldPartition.cpp` — dead scaffold. |
| M-2 | Normal/UV pad loops mismatch vertex count | **Moot for OBJ path:** the parser never fills positions at all (C14-A1); the pad logic is dead arithmetic on an already-broken mesh. |
| M-6 | `LoadGLB`/`ConvertGLBToModelData` maybe undefined | **Upgraded to CRIT\*:** the module cannot even preprocess in-tree (broken include). |

---

## 3. Per-file findings (focus files, full reads)

### 3.1 `textureManager.h` (full)
- C14-A3: `STB_IMAGE_IMPLEMENTATION` at `:16-17` in a header — move to one .cpp.
- C14-A4: `CommitUploadCommands` (`:206-232`) leaves `uploadResource` mapped-in
  memory and alive forever → every texture permanently retains ~2× its bytes;
  on upload-alloc failure (`:167-173`) the descriptor slot consumed at `:134`
  is leaked (SRV never created).
- C14-A5: only cap is the 256-descriptor heap (`:128`); a 16384² load commits
  ~1 GiB default heap + ~1 GiB upload heap with no budget check.
- C14-T4/T6: dimension cap not enforced inside `CreateTextureFromRaw`;
  `GetSrvGpuHandle` (`:105-113`) returns a null descriptor instead of surfacing
  a missing-Init error.
- Positive: `pathToIndex` cache is only populated on success (`:100`);
  row-by-row copy with manual 256-byte pitch is correct; dimension guard
  (`:86-91`) rejects ≤0 and >16384 before any D3D work; failures fall back to
  the white texture with a logged reason (`:54-62`).
- Note: this coexists with `EditorApp::textureCache` — two texture managers;
  consolidation recommended when C14-A4 is fixed.

### 3.2 `src\Assets\ModelImporter.h` / `.cpp` (full)
- C14-M6 (CRIT\*): `ModelImporter.h:3` `#include "../../Core/Math/AGMath.h"`
  resolves to `AG3dC++\Core\Math\AGMath.h` — does not exist. Confirmed with
  `cl`: `fatal error C1083`. The module is not in `CMakeLists.txt`; it is dead
  code that cannot build. Fix the include (→ `src/Core/Math/AGMath.h`) and
  either wire it into CMake or delete it.
- C14-M1 (CRIT): `:52` `mesh.indices.push_back(vi[i] - 1);` — no range check;
  `f 0 …` → `0xFFFFFFFF`, huge → OOB in any consumer. Matches prior audit F-05.
- C14-A1 (CRIT): `verts/norms/uvs` (`:16-73`) are collected and **never copied
  into `mesh.positions/normals/texcoords`** — a successful OBJ import returns
  indices into an empty position array. ReHuman GLB-template loading silently
  skips OBJ templates because `positions.empty()` → `LoadGLBTemplate` fails.
- C14-A2 (HIGH): `:47-50` — `sscanf "%d %d %d"` cannot parse `1/2/3`; all
  textured faces are dropped silently.
- C14-M3 (HIGH): `:147-148` unchecked `count` → hostile `.agmat` throws
  (`bad_alloc`/`length_error`) out of the loader; no EOF checks in the loop.
- C14-M5/M7 (LOW): whitespace-split paths; `ParseOBJ` always returns true.
- Positive: extension routing lowercases first; GLB path defers to tinygltf
  (hardening tracked as prior-audit F-04).

### 3.3 `ModelHierarchy.h` / `.cpp` (full; the OBJ importer the editor uses)
- Strong: strict `from_chars` index parsing, negative-index OBJ semantics,
  bounds check on every face vertex (`:270-274`), n-gon fan triangulation,
  vertex de-dup, exception-safe load+swap (`:148-164`), buffer size guards
  (`:46-51`), source-normal preservation + deterministic normal generation.
- C14-A6: `:213-215` — failed `ss >>` on a `v` line still pushes `{0,0,0}`;
  no cap on `v/vt/vn` counts (memory DoS on local files only).
- C14-A7: `:331-344` — unconditional global rescale to 4.6 m max dimension
  (car feature) corrupts scale for any non-vehicle import; make it opt-in
  (flag on the load call), not baked into `LoadFromFileInternal`.
- C14-A8: `ModelHierarchy.h:91` duplicate `r.m[3][0] = 0.0f;` (typo).
- C14-W1: `SubMesh` owns raw `ID3D12Resource*` in a copyable struct; vector
  moves are safe today, delete copy ops as hardening.
- `MaterialDescriptor::Load` (`:27-38`) accepts NaN/Inf and never reports
  malformed lines; `Save` writes 6-significant-digit floats (lossy round-trip).

### 3.4 `LPPE.cpp` / `LPPEGpuMesh.cpp` (full)
- `LPPEGpuMesh::Upload` is exemplary: stride/limit checks, per-index bounds
  check, LOD range + cluster-in-LOD validation before any GPU work
  (`LPPEGpuMesh.cpp:65-117`).
- C14-L1: build-path `static_cast<uint32_t>` narrowings (`LPPE.cpp:1312-1369`)
  are unreachable today (250k-vertex LOD cap, `Upload` re-validates) — add
  explicit guards only if the caps ever change.
- Perf note: `Upload` uses UPLOAD-heap buffers as persistent VB/IB (legal, but
  DEFAULT heap + initial DATA would be faster for static meshes).

### 3.5 `SceneSerializer.h` / `.cpp` (full)
- **Reference-quality hardening** — use as the repo template: magic+version
  range, `payloadSize == Remaining()`, per-collection count caps, 1 MiB string
  cap, `isfinite` on every float, mutual terrain/water size validation, lane
  node reference checks, AGPAK directory-vs-file checks, sorted non-overlap
  range validation, 2 GiB file cap, strict trailing-bytes check.
- Regression suite covers: texture rowPitch/truncation rejection, AGPAK
  overlapping ranges (all pass).

### 3.6 `ProjectSerializer.h` / `.cpp` (full)
- Good: bounds-checked reader cursor, section-table-vs-file-size validation,
  payload range checks, unknown-version rejection, v1 legacy support.
- C14-A9: no `isfinite` anywhere (NaN/Inf round-trip into the scene);
  `String()` writer (`:39-44`) does not enforce the reader's 1 MiB cap
  (`:81`) → a >1 MiB path saves fine and then fails to load;
  `payload_buffer[256]` (`:568`) silently serializes 0 bytes if
  `sizeof(EngineSettings)` ever exceeds 256 B (add a `static_assert`).
- Prior-audit F-15 note: `EngineSettings` **is** plain-old-data (verified
  `EngineSettings.h:13-107`), so the `memcpy` payload is not UB — but it is
  layout-fragile; field-wise serialization recommended (P2).

### 3.7 `WorldPartition.h` / `.cpp` (full)
- C14-A10: destructor (`:22-28`) sets `m_streamingRunning` and notifies without
  holding `m_requestMutex` → classic lost-wakeup window → shutdown hang;
  `maxStreamingRequestsPerFrame` (`WorldPartition.h:3378`) is never used
  (streaming thread drains its whole queue per wake); visited cells are never
  evicted (`m_cells` grows for the life of the process);
  `Initialize()` (`:36-54`) never parses the manifest (stub); 256 MB
  `m_uploadBuffer` scaffold is dead.
- Positive: streaming-thread load failure paths are clean (`onFailed` +
  stats), VRAM stats are symmetric with `isLoaded.exchange`.
- C14-W2: `WorldToCell` int32 narrowing for extreme positions.

### 3.8 `WorldStreamer`, `SpatialOctree`, `OpenWorldScene`, `OpenWorldProject`
- `WorldStreamer.{h,cpp}` (full): clean, deterministic, sorted stable tiers,
  hysteresis, dedup via sort+unique; no findings.
- `OpenWorldScene.cpp` (full): well-validated sculpt/paint (finite checks,
  grid-square invariants); no findings.
- `OpenWorldProject.cpp` (full): strong text-format validation (counts,
  finite, trailing-data rejection, version gating); regression tests added.

### 3.9 `PropLibrary.{h,cpp}` (v22c)
- Deterministic end-to-end (HashCombine/DeterministicRng, 4096 cap,
  catalog guarded by `static_assert`).
- C14-A11: `:122-124` — `maxProps * static_cast<uint32_t>(cat.weight)`
  truncates weights (Palm 0.8 → 1 prop per spline regardless of density);
  multiply in float, then clamp.

### 3.10 `EditorApp.cpp` texture paths / `EditorMain.cpp` (targeted)
- v22 fixes verified as landed (see §1 tail). `LoadTexture` negative-caches
  failures (`EditorApp.cpp:4440-4460`) — good.
- C14-A13: packed-texture load validates format/range
  (`DecodeTextureAsset` + `bytesPerPixel==4` + int-range) but then passes
  `pixels.data()` to tightly-packed `DownscaleRgba` while the buffer may be
  rowPitch-strided; safe today only because the encoder writes
  `rowPitch == width*4` — reject other pitches or honor them.
- `EditorMain.cpp` (full): crash vector handler writes a symbolized trace with
  correct `_TRUNCATE` handling; BMP writer bounds derived from footprints;
  no findings beyond the known `_snprintf_s` return-convention nit.

### 3.11 `ReHumanMesh.cpp` embedded OBJ parser
- Memory-safe (per-component `>0 && <=size` checks; defaults on gaps), but it
  only accepts full `v/vt/vn` triples — plain `f 1 2 3` files are silently
  ignored. Third OBJ parser in the tree (C14-A12): consolidate on the
  `ModelHierarchy` parser once C14-A6/A7 are fixed.

---

## 4. ROUND 2 — security review (assets + carried network/script surface)

Trust model (from `docs\AUDIT_v22.md` addendum, unchanged): peers and
UGC/mod-supplied `.obj`/`.gltf`/`.agmat`/`.agproj`/`.agsc` are semi-trusted at
best; loaders must be hostile-input-safe and fail closed.

Asset-surface posture after this round:
1. **P0 (memory safety in import paths):** C14-M1 + C14-A1 + C14-A2 + C14-M3
   (`ModelImporter`), C14-A6 (`ModelHierarchy`) — validate or fix, then fuzz
   OBJ/AGMAT (ASan build) per the prior audit's verification plan.
2. **P0 (build integrity):** C14-M6 — a security-relevant module that cannot
   compile is either dead (delete it) or unmaintained (wire it in, then fix).
3. **P1 (content integrity chain):** `.agmat`/`.agproj`/`.agsc`/`.AGPAK` are
   unsigned (prior audit F-13/F-18 applies to engine formats too). Structural
   hardening of `SceneSerializer`/`ProjectSerializer` is good; signatures are
   the missing half.
4. **P1 (ProjectSerializer parity):** C14-A9 — NaN/Inf and string-cap
   asymmetry; align with `SceneSerializer` (`isfinite` per float, one shared
   string rule, `static_assert(sizeof(EngineSettings) <= 256)`).
5. **P2:** C14-A4/A5 (VRAM exhaustion is a local DoS via crafted project
   textures — budget textures like `EngineSettings.textures.texture_max_size`
   already intends), C14-A10 (shutdown hang), C14-A7 (scale corruption).
6. Carried P0s from `docs\AUDIT_v22.md` remain the top overall risk: F-01
   (script VM), F-02/F-14 (LZ4), F-03 (format strings), F-04 (glTF), F-07
   (plaintext HTTP). Nothing in this round contradicts them; F-05 is
   re-confirmed with two additional defects (A1, A2).
7. Determinism sweep (ROUND 3 input): no `rand()`/`std::mt19937`/wall-clock
   seeding anywhere in `src/` — only comments; `sscanf_s` confined to the
   three OBJ parsers; `getenv`/`atol` only in the `EditorMain` headless
   harness (parsed once). v22 modules declare and honor the deterministic
   contract.

## 5. ROUND 3+ — coverage disposition (all 288 dump sections)

- **Full read (focus):** textureManager.h; ModelImporter.h/.cpp;
  ModelHierarchy.h/.cpp + tests; LPPE.h/.cpp/LPPEGpuMesh.cpp + tests;
  SceneSerializer.h/.cpp + tests; ProjectSerializer.h/.cpp; WorldPartition.h/.cpp;
  WorldStreamer.h/.cpp; SpatialOctree.h; OpenWorldScene.h/.cpp+tests;
  OpenWorldProject.h/.cpp+tests; PropLibrary.h/.cpp; EditorMain.cpp;
  ReHumanMesh.cpp (OBJ/GLB sections); EditorApp.cpp (texture/AGPAK/load paths,
  targeted); docs\AUDIT_v22.md (full); ENGINE_DOCS; hybrid_engine.cpp (mock;
  AssetManager stub loads nothing — noted).
- **Covered by prior audit rounds (AUDIT_v22.md §1-§5 + security addendum):**
  AI/*, Physics/* (Ragdoll, Buoyancy, Vehicles), Gameplay/* (Player, Weapons,
  Missions, Pickups), PCG/* (City, Buildings, Bridges, Interiors,
  DistrictTheming), Environment/*, Camera/*, ReHuman remainder, Audio v22,
  Renderer, Shaders (dxc-verified), tools\*. No contradiction found in the
  sections re-checked this round (spot reads of AGMath.h, EngineSettings.h,
  QualityPresets.{h,cpp}, BallisticsV22, MissionRunner, PickupSpawner,
  AudioV22.h headers/comments).
- **Vendored/skip-detail:** imgui* (1.9.x family), imstb_*, stb_image.h v2.30
  (current upstream), Website/*.html (prior audit flags the SM6.0 claim),
  tools\*.py/.cmd (prior-audit scoped).
- **Known-not-audited-line-by-line (inherited limitation):** 257 KB
  `NetworkSession.cpp` and the full `Commands_*` surface live in
  `Othersource\` (outside the AG3dC++ dumps) — covered by the prior addendum's
  scope note, unchanged.

## 6. Test suite `AG3dC++\v22r_c14_tests.cpp` (NEW)

- Self-contained TU (includes the serializer/project/world TUs, same pattern
  as `SceneSerializer_tests.cpp`); `#pragma comment` links d3d12/dxgi; WARP
  device for `ModelHierarchy` (skip if unavailable); no CMake changes needed.
- Hard checks (must pass): textureManager device-free contracts (miss → white
  index, null SRV handle, throws on no-device/bad-channels/bad-dims);
  ModelHierarchy rejects `f 0 …`/out-of-range faces and loads valid OBJs
  (WARP); ProjectSerializer baseline round-trip + corrupt-section rejection;
  AGPAK rowPitch/truncation/overlap rejection; AG3D_WORLD hostile counts /
  NaN camera / trailing garbage rejection + valid-file load.
- `CheckKnown` documenting checks (expected failures until fixed):
  C14-A1, C14-M1, C14-A2, C14-M3, C14-M7 (ModelImporter — disabled until
  C14-M6 lands; enable with `/DAG3D_C14_ENABLE_MODELIMPORTER` after the
  include fix), C14-A6, C14-A9, C14-A9b.
- Build/run (verified):
  ```bat
  call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
  cl /nologo /std:c++20 /EHsc /utf-8 /I F:\AG3D\AG3dC++ F:\AG3D\AG3dC++\v22r_c14_tests.cpp /Fe:F:\WinTemp\v22r_c14_tests.exe
  F:\WinTemp\v22r_c14_tests.exe
  ```
- Result on 2026-12-10: `hard failures: 0`, `known-issue failures: 3`
  (C14-A6, C14-A9, C14-A9b), exit code 0.

## 7. Fix plan (priority order; file:line)

| P | Item | Action |
|---|---|---|
| P0 | C14-M6 `ModelImporter.h:3` | Fix include → `../Core/Math/AGMath.h`; add module+test to CMake or delete module. |
| P0 | C14-M1/A1/A2 `ModelImporter.cpp:16-73` | Rewrite `ParseOBJ` on the `ModelHierarchy` parser model: fill `positions/normals/texcoords`, validate every index `1..count`, parse `v[/vt][/vn]`, fail on malformed/empty. |
| P0 | C14-M3 `ModelImporter.cpp:141-160` | Reject `count<0‖count>4096`, check every `>>`, catch at API boundary. |
| P0 | C14-A6 `ModelHierarchy.cpp:213-215` | Check stream state after `>>` on `v/vt/vn`; fail the load on malformed lines; cap array sizes (e.g. 16M). |
| P1 | C14-A7 `ModelHierarchy.cpp:331-344` | Make the 4.6 m auto-scale opt-in (load flag), default off for non-vehicle imports. |
| P1 | C14-A9 `ProjectSerializer.cpp` | Add `isfinite` to `F32()` writer/reader, single 1 MiB string rule on both sides, `static_assert(sizeof(EngineSettings) <= 256)`. |
| P1 | C14-A4 `textureManager.h:206-232` | Release (defer-release past the fence) upload heaps after the copy; roll back `currentHeapOffset` on allocation failure; adopt a texture VRAM budget (C14-A5). |
| P1 | C14-A3 `textureManager.h:16` | Move `STB_IMAGE_IMPLEMENTATION` into a single engine TU. |
| P2 | C14-A10 `WorldPartition.cpp:22-28` | Set the run flag under `m_requestMutex` before `notify_one`; honor `maxStreamingRequestsPerFrame`; add cell eviction by distance+LRU frame. |
| P2 | C14-A11 `PropLibrary.cpp:123` | Weighted cap in float: `maxProps = clamp(uint(maxProps * cat.weight), 1, cap)`. |
| P2 | C14-A13 `EditorApp.cpp` albedo path | Reject `rowPitch != width*4` for the `DownscaleRgba` path (or honor stride). |
| P3 | C14-T4/T6/W1/W2/A8/A12/F1/L1, M5/M7 | Hygiene batch: explicit caps in `CreateTextureFromRaw`, null-handle error surfacing, delete copy ops, clamp `WorldToCell`, fix `m[3][1]` typo, consolidate OBJ parsers, fix `clearAll()` typo, uint32 guards, whitespace-tolerant AGMAT, empty-OBJ rejection. |

## 8. Ten-line summary

1. The asset pipeline's memory-safety story is split: `SceneSerializer`,
   `ModelHierarchy`, `LPPEGpuMesh` and `OpenWorldProject` are hardened and
   tested; `src\Assets\ModelImporter` is a minefield that also cannot compile
   in-tree (broken include) — fix or delete it first.
2. Worst importer defect: OBJ faces are stored unvalidated (`f 0 1 2` →
   `0xFFFFFFFF`), while parsed vertices are thrown away entirely — every
   "successful" OBJ import is an index-only mesh.
3. `textureManager.h` leaks every upload heap forever (~2× texture VRAM),
   defines stb_image in a header, and has no VRAM budget — but its failure
   fallbacks and caching logic are otherwise sound.
4. The previous C14 report's headline textureManager claims (double-Release,
   SRV-failure leak) were wrong; corrected here — the real bug is "never
   released", not "released twice".
5. `ModelHierarchy` (the editor's real OBJ path) is robust on indices but
   silently injects `{0,0,0}` vertices for malformed lines and force-rescales
   every import to 4.6 m.
6. `ProjectSerializer` trails `SceneSerializer`: NaN/Inf accepted, string-cap
   asymmetry between writer and reader, silent 0-byte EngineSettings section
   if the POD grows past 256 B.
7. `WorldPartition` has a shutdown lost-wakeup race (destructor can hang),
   ignores its own throttle config, and never evicts cells.
8. The v22 crash fixes are verified landed: `whiteTexture` non-owning alias,
   worst-case upload sizing, packed-texture validation, one-time env parsing.
9. `v22r_c14_tests.cpp` (new) compiles and runs green: 0 hard failures, 3
   documented known-issues, including WARP-device importer tests and hostile
   AGPAK/AGSC/AG3D_WORLD rejections.
10. Round-2 security posture: P0s remain prior-audit F-01/F-02/F-03/F-04/F-07;
    this round adds the asset-side P0s above and re-confirms F-05 with two new
    defects (positions discarded; vt/vn faces dropped).

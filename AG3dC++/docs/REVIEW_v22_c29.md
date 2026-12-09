# REVIEW_v22_c29 — ASSETS Round 2 security audit (cycle c29)

Date: 2026-12-09/10 · Agent: explore (AG3D audit) · Inputs: `Release\dumps\dump1.txt`,
`dump2.txt`, `dump3.txt` + repo verification (`F:\AG3D\AG3dC++`).
Deliverables of this cycle: this report and the new test suite
`AG3dC++\v22r_c29_tests.cpp` (no other file was created or modified).

---

## 0. Scope and method

Focus (per task): **ASSETS round 2** — `src\Assets`, `textureManager.h`, package
codecs — one file per step, hunting: unvalidated sizes, OOB, path/collection
traversal, escaping exceptions.

Files audited file-by-file (full reads):

| Step | File | Source of bytes |
|---|---|---|
| 1 | `src\Assets\ModelImporter.{cpp,h}` | dump2:26022–26257 |
| 2 | `textureManager.h` | dump3:53334–53567 |
| 3 | `src\Core\SceneSerializer.h` | dump2:32801–32992 |
| 4 | `src\Core\SceneSerializer.cpp` (AGSC/AGPAK/AGMESH/AGTEX codecs) | dump3:33753–34720 |
| 5 | `src\Core\ProjectSerializer\ProjectSerializer.{cpp,h}` (AGPROJ) | dump3:32925–33752 |
| 6 | `ModelHierarchy.{cpp,h}` (OBJ loader) | dump2:1279–1765, dump3:1334–1497 |
| 6b | `vendor\tinygltf\tiny_gltf.{cpp,h}` (GLB import — **not in dumps**, read from repo) | repo |

Dump coverage note: the `read` tool dropped its `offset` parameter intermittently
in this session, so literal full sweeps of all ~147k dump lines were not possible.
What was done: dump1 lines 1–5289 read verbatim; the complete `===== FILE:`
manifest of all three dumps extracted (dump1: 60 files, dump2: 84, dump3: 87 —
every file in the dumps is inventoried); all ASSETS-scope files read 100 %.
The remaining unread bulk is dominated by vendored ImGui (`imgui*.cpp/h`,
`imstb_*`), shaders, and `EditorApp.cpp` — enumerated in the manifest for the
next cycle to target precisely.

---

## 1. Findings (round 1 — file by file)

Severity: CRIT > HIGH > MED > LOW. "file:line" = repo file, 1-based.

### F1. CRIT — `vendor\tinygltf\tiny_gltf.cpp`: unchecked vector indexing on hostile GLB
- **275–276** (`NORMAL`), **299–300** (`TEXCOORD_0`), **319–320** (`indices`):
  `gltf.bufferViews[accessor.bufferView]` and `gltf.buffers[view.buffer]` are
  indexed **without any bounds check** (the POSITION path checks at 243/246/249,
  every other attribute path does not).
- **249/276/300/320**: only `buffer >= buffers.size()` is tested; a **negative**
  `buffer` (JSON `-1`) passes and indexes `buffers[-1]` — OOB below the array,
  UB on an empty vector too.
- Attacker model: any `.glb` double-clicked/imported in the editor. Hostile
  `bufferView: 999999999` → OOB `std::vector::operator[]` → crash or memory
  disclosure into vertex data.
- **Fix**: in `ConvertGLBToModelData`, resolve each attribute/index accessor
  through one helper: `bool ResolveAccessor(gltf, idx, const GltfBuffer** out)`
  that validates `0 <= bufferView < bufferViews.size()`,
  `0 <= view.buffer < buffers.size()` (note **negative** too), and
  `byteOffset+byteLength <= buffer.data.size()`; use it for POSITION, NORMAL,
  TEXCOORD_0 and indices. Reject the primitive on failure (`continue`).

### F2. HIGH — `tiny_gltf.cpp`: uncaught JSON exceptions escape the import API
- **73** `nlohmann::json::parse(jsonStr)` throws `parse_error` on truncated /
  non-UTF8 JSON; **79/89–106/121…** `.value(...)`, **18–27/108/111/174–176**
  `get<float>()` / `j[0]` throw `type_error` when a hostile file uses wrong
  JSON types (e.g. `"buffers": {}` instead of array, `"count": "many"`).
- Nothing in `LoadGLB` → `ImportModel` → editor import catches; the exception
  escapes a `bool`-returning API (confirmed by test `TestModelImporterObjHostile`
  for the related `.agmat` path; GLB path is the same class).
- **Fix**: wrap the body of `LoadGLB` (and `ConvertGLBToModelData`) in
  `try { … } catch (const nlohmann::json::exception&) { return false; }` —
  nlohmann exceptions derive from `std::exception`, so one catch suffices.
  Return `false`, never let it escape.

### F3. HIGH — `tiny_gltf.cpp`: index values never validated against vertex count
- **317–343**: indices are read from the BIN chunk (u16/u32) and pushed as-is.
  Nothing checks `idx < result.positions.size()`. A hostile `5125` accessor
  yields indices up to 2³²−1; every consumer that does `positions[idx]`
  (LPPE `Simplify`, `CreateGPUBuffers` uploads are fine, but any GPU-less
  consumer or future per-vertex access) OOB-reads.
- **Fix**: after reading, reject the primitive if any index
  `>= result.positions.size()` (or clamp+log). Same invariant the OBJ loader in
  `ModelHierarchy.cpp:269–273` already enforces — mirror it.

### F4. MED — `src\Assets\ModelImporter.cpp`: OBJ face indices unvalidated (out-of-range → huge uint32)
- **52–54** (`ParseOBJ`): `mesh.indices.push_back(vi[i] - 1)` — negative OBJ
  indices (legal per spec, e.g. `f -1 -2 -3`) wrap into huge `uint32_t`
  (confirmed live: test emits `f -1 -2 -3` → index `0xFFFFFFFE`), and positive
  indices beyond `verts.size()` (`f 1 2 999999`) are accepted verbatim. No
  validation against `verts` anywhere.
- Contrast: `ModelHierarchy.cpp` (F-file 6) does this correctly — negative
  remap at **266–268**, range check at **269–273**.
- **Fix**: in `ParseOBJ`, after `sscanf_s`, remap negatives
  (`if (vi[i] < 0) vi[i] = int(verts.size()) + vi[i] + 1;`) then reject the
  whole face unless `1 <= vi[i] <= (int)verts.size()`; push `vi[i]-1`.

### F5. MED — `src\Assets\ModelImporter.cpp`: parsed `vn`/`vt` data silently discarded; normals/texcoords mis-sized
- **19–20**: `norms`/`uvs` are filled but **never used**; **56–62 / 66–70** pad
  `mesh.normals` to `indices.size()/3*3` (per-triangle count) while indices
  address **vertices** — the layout contract is inconsistent, and every imported
  OBJ gets default up-normals and zero UVs even when the file has them.
- **Fix**: either wire `norms`/`uvs` into per-vertex expansion like
  `ModelHierarchy.cpp:276–295`, or delete the dead vectors and document that
  this importer is position-only. Do not resize by triangle count.

### F6. MED — `src\Assets\ModelImporter.cpp`: `.agmat` loader — unvalidated element count → exception/OOM escape
- **147–149** (`LoadAGMAT`): `int count; f >> count; … resize((size_t)count)`.
  No negativity check, no bound, no stream-state check. A hostile sidecar with
  `2147483647` → `bad_alloc`/`length_error` thrown **through the bool API**
  (confirmed live in the test); a negative value → giant `size_t` resize.
  Also: save writes line-oriented text (`SaveAGMAT`, 126–139) but load reads
  whitespace-delimited (`>>`) — paths with spaces desync the parse.
- **Fix**: `if (!(f >> count) || count < 0 || count > 100000) return false;`
  before resize; per-item parse checked against `f` state; consider reading
  lines with `std::getline` to match the writer.

### F7. MED — `textureManager.h`: public `CreateTextureFromRaw` trusts the caller's pixel-buffer size
- **122–127, 182–184**: validates `width/height>0 && channels==4` but never
  receives or checks the source byte count; `memcpy(pMapped + y*rowPitch,
  rawPixels + y*width*4, width*4)` reads `width*height*4` bytes. Today's two
  call sites pass matching buffers (stbi result; 4-byte white pixel), but any
  future caller mismatch = heap OOB read. Also `rowPitch` (`UINT`, line 154)
  overflows for absurd `width` since only `TryLoadTexture` (79–91) caps 16384.
- **Fix**: add a `size_t srcBytes` parameter and assert
  `srcBytes >= (size_t)width*height*channels`; move the 16384 cap (and a
  `width*4` overflow guard) into `CreateTextureFromRaw` itself.
- Also noted (LOW): no thread-safety (`pathToIndex`/`textures` unprotected —
  WorldPartition streams on a worker thread); stbi load happens **before** the
  dimension check (85), so a crafted 16k² image allocates ~1 GB before rejection
  — prefer `stbi_info` first or `STBI_MAX_DIMENSIONS=16384`.

### F8. MED — `ModelHierarchy.h` + `ModelHierarchy.cpp`: raw owning D3D12 pointers, rule-of-five violation → latent double-release/UAF
- `ModelHierarchy.h:126–146`: `SubMesh` owns `ID3D12Resource*` (135–136) with
  **no destructor, no deleted copy/move**; `ModelHierarchy` similarly never
  releases on destruction (leak if `Release()` is forgotten).
- `ModelHierarchy.cpp:409–410` (`AutoSliceCar`):
  `SubMesh root = std::move(subMeshes[0]); Release();` — the implicit move
  **copies** the raw pointer, so `Release()` destroys the buffers `root` still
  points at; `root.vbView/ibView` are dangling from then on (currently saved by
  the fact that `SubMesh` has no destructor and `root`'s GPU members are never
  re-read, but any edit that touches them = UAF; the same class of bug already
  caused the v22 `0xC0000374` heap corruption fixed for `whiteTexture`).
- **Fix**: `SubMesh` gets `~SubMesh(){ if(vertexBuffer) vertexBuffer->Release();
  … }` + deleted copy, defaulted move that **nulls** the source pointers;
  `ModelHierarchy` gets the same and a destructor calling `Release()`; then
  `AutoSliceCar`'s move is safe by construction.

### F9. LOW — `ProjectSerializer.cpp`: unchecked u32 offset arithmetic on the write path
- **404–411** (`AppendSection`): `offset = payload.size()`; `resize(offset+size)`
  with both `uint32_t` — above 4 GiB payload this wraps and `std::copy` writes
  past the (shrunken) buffer. Editor-side only, but a genuine overflow.
- **Fix**: use `size_t` for offset/size in `AppendSection`/`BinaryWriter`, or
  bail with an error when `payload.size() + size > UINT32_MAX`.

### F10. LOW — `ProjectSerializer.cpp`: count bounds use too-weak divisors → reserve amplification on hostile archives
- Deserializers cap `count > size / K` with K = *nominal* minimum; for
  string-bearing records the true wire minimum is much larger:
  ModelRefs K=12 (real 44), Interiors K=12 (real 44), MapIcons K=12 (real 36),
  Buildings K=12 (real 60), Vehicles K=12 (real 32), AudioBindings K=8 (real 25),
  interiors' prop overrides K=8 (real 16). A 4 GiB section therefore drives
  `reserve(count)` to allocate ~3–7× the section size (up to ~28 GB transient)
  before any field is read. TerrainChunks (/28) and Splines (/20) are exact;
  Missions (/8) is exact.
- **Fix**: raise each divisor to the true minimum (e.g. Models `size/44`),
  or bound `count` by `size / sizeof(T)` **and** validate lazily (reserve after
  the first record parses). Keep `r.ok` behaviour unchanged.

### F11. LOW — `ProjectSerializer.cpp`: `EngineSettings` blob has no validation and can leak padding
- **591–606**: `SerializeEngineSettingsPayload` memcpy's the whole struct —
  uninitialized padding bytes go into the archive (minor info leak);
  `DeserializeEngineSettingsPayload` memcpy's attacker bytes over the struct
  with **zero field validation** (NaN fov, negative substeps, absurd anisotropy
  all pass). Verified: `sizeof(EngineSettings)==204` fits `BuildArchive`'s
  256-byte buffer (**569–570** is *not* buggy — suspected silent-drop cleared).
- **Fix**: add a `SanitizeEngineSettings(EngineSettings&)` (clamp fov, fps,
  substeps, anisotropy, …) called after load; `EngineSettings s{};` before
  memcpy on save to zero padding.

### F12. LOW — `SceneSerializer.cpp`: AGPAK builds the full directory in memory before the 2 GiB cap check
- **851–874**: `directorySize` accumulates `24+name.size()` per entry (≤100k ×
  1 MiB names ≈ 100 GB) and `indexedDirectory` is materialized **before** the
  `dataOffset > kMaxFileBytes` check at **870–874**. A caller passing huge
  names gets the allocation first, the rejection second.
- **Fix**: check `dataOffset + entry.name.size() > kMaxFileBytes` inside the
  first loop (before building `indexedDirectory`).

### F13. LOW — `tiny_gltf.cpp`: resource-safety gaps
- **33–37**: no file-size cap — a multi-GB "GLB" is read fully into RAM
  (editor import = memory-DoS). **76–83**: every `buffers[]` entry copies the
  whole BIN chunk (`buffer.data = binData`) — N buffers ⇒ N× memory. **256**:
  `int vecSize = (type=="VEC3") ? 3 : 3;` — dead ternary; non-VEC3 accessors
  are silently read as 3 floats. **42/56–57/262–264/284–286/308–309/330/338**:
  `reinterpret_cast` float/u16/u32 loads at arbitrary JSON-chosen offsets —
  unaligned + strict-aliasing UB (works on x64, is UB and faults on ARM).
- **Fix**: cap file at 256 MiB before `resize`; share the BIN chunk (span/
  string_view) instead of copying per buffer; reject non-"VEC3" POSITION
  accessors; read floats via `std::memcpy`.

### Verified-OK during this round (no action)
- `SceneSerializer.cpp` AGPAK loader: magic+version+directory-size+per-entry
  offset/size EOF checks (**898–950**), duplicate-name set (**919–931**),
  **payload-range overlap sort-check (944–950)** — solid; `Reader::Has`
  invariant safe (140–142); short-circuit-ordered overflow checks in
  `EncodeMeshAsset` (706–707) and lane-point budget (367/607) are correct.
- AGSC loader: version window, payloadSize==Remaining, trailing-data rejection,
  count caps, non-finite F32 rejection — all hold under the test battery.
- `ModelHierarchy.cpp` OBJ parsing: `from_chars` strictness (251–259), negative
  remap + range rejection (266–274), u32 vertex cap (282–284), GPU-upload
  overflow guards (45–48) — good hardening to copy into F4's fix.

---

## 2. Round 2 — security re-pass (adversarial view of the same codecs)

Re-derived attack surface per codec, "what would I feed it":

1. **AGPAK (`LoadAssetPackage`)** — hostile directory entry with
   `offset==bytes.size(), size==0` → legal (empty entry), no OOB; overlapping
   ranges → rejected (sort+pairwise check); duplicate names → rejected;
   `directorySize` beyond header → rejected. **Result: no exploitable gap.**
2. **AGMESH/AGTEX decoders** — every size field is cross-checked against
   `Reader::Remaining()` before any `resize`; resize values are ≤ payload size
   ⇒ allocation bounded by the 2 GiB file cap. Remaining softness: AGTEX
   `pixelFormat` (**809**) is accepted unvalidated — consumers switch on it;
   recommend whitelisting known formats at decode. **Result: 1 LOW.**
3. **AGSC (`DeserializeScenePayload`)** — hostile `resolution` with mismatched
   heightmap count → rejected (412–417); `fromNode >= nodes.size()` → rejected
   (604–605); single-bit-flip fuzz (test) never yields an inconsistent document.
   **Result: no gap found in round 2.**
4. **AGPROJ (`LoadArchive`)** — section ranges validated twice (500–502 and
   `FindSectionPayload` 518); unknown version/section rejected; v1 path bounded
   by u32max. Round-2 additions: the F10 divisor weakness and F11 blob
   validation are the only reachable issues.
5. **Importers** — OBJ via `ModelHierarchy` = hardened; OBJ via
   `src\Assets\ParseOBJ` = F4/F5; GLB = F1/F2/F3/F13 (worst file in the round).
6. **textureManager.h** — F7 boundary + round-2 notes: descriptor-heap full
   check (128) correctly throws before SRV creation; `GetSrvGpuHandle`
   (105–113) safely falls back to white for OOB indices; leak on OOM between
   SRV creation and `textures.push_back` (COM refs dropped without Release) —
   LOW, fix by using `Microsoft::WRL::ComPtr` locals inside
   `CreateTextureFromRaw`.

## 3. Round 3+ — exhausted; short summary

Third pass over the codecs found only positives already listed:
**F12** (AGPAK allocation-before-cap, round-3 catch), **F9** (u32 wrap in
`AppendSection`, round-3 catch), and the textureManager OOM-leak note (round-3
catch). After these, no further unvalidated sizes, OOB paths, traversal gaps,
or escaping exceptions were found in the audited set — the remaining round-3
effort went into proving the negatives above (AGPAK/AGSC/AGMESH/AGTEX loaders
survive the full corruption battery in `v22r_c29_tests.cpp`).

---

## 4. Tests — `AG3dC++\v22r_c29_tests.cpp` (new, this cycle only)

Self-contained suite (own `main`); covers AGPAK round-trip + 8 corruption
classes, AGMESH/AGTEX round-trip + 6 rejections each + encode-side checks, AGSC
corruption battery (truncation, version, payload size, bit-flip consistency,
trailing data), AGPROJ v2/v1 + 5 corruption classes, and hostile OBJ/.agmat
import. KnownIssue assertions document F4/F5/F6 desired behaviour without
failing CI until fixed.

Build & run (MSVC x64, from `F:\AG3D\AG3dC++`):

```cmd
cl /nologo /std:c++20 /EHsc /I . /I src /I src\Core\Math /I vendor\tinygltf /I vendor\nlohmann ^
   v22r_c29_tests.cpp src\Core\SceneSerializer.cpp src\Assets\ModelImporter.cpp ^
   vendor\tinygltf\tiny_gltf.cpp /Fe:F:\WinTemp\v22r_c29_tests.exe
F:\WinTemp\v22r_c29_tests.exe
```

Current result: **hard failures = 0, known issues = 3** (ParseOBJ negative
index → out-of-range uint32; ParseOBJ OOB index accepted; LoadAGMAT unvalidated
count escapes via exception). Exit code 0.

Fix-order recommendation (highest value first): **F1+F2+F3** (one PR — GLB
resolver helper + catch-all), **F4** (mirror ModelHierarchy's OBJ checks),
**F6** (agmat count guard), **F8** (rule-of-five for SubMesh/ModelHierarchy),
then F5, F7, F9–F13.

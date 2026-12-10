# AG3D v22 — REVIEW e01 (security round 4): loaders, serializers, persistence

**Auditor:** AG3D audit subagent (fresh-eyes, read-only; no source file modified)
**Date:** 2026-12-10
**Scope:** `AG3dC++\src\Assets`, `src\Core\{SceneSerializer,ProjectSerializer,EngineSettings,Math}`,
`src\World\Map`, `vendor\tinygltf`, `src\Editor\EditorApp.cpp` (texture/upload paths),
`LPPE.cpp`, repo-root legacy files (`FoliageSystem.cpp`, `hybrid_engine.cpp`, `build_all.py`).
**Input dumps:** `Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt` (read in full) plus
line-level verification against the live tree (line numbers in this report are **live**).
**Companion test suite:** `AG3dC++\v22r_e01_tests.cpp` (new file, self-contained, `cl /std:c++20`).

> Round-4 focus = *untrusted input reaching memory*. The engine's binary/text loaders are
> the only places where a mod/UGC author, a shared project file or a corrupted drive can
> hand the engine bytes. `SceneSerializer.cpp` is the reference pattern in this codebase and
> is now used as the yardstick for every other loader.

---

## 1. Results at a glance

| ID | Sev | Finding | Location (live) | Status |
|----|-----|---------|-----------------|--------|
| E01-S11 | **CRITICAL** | `.map` writes a `std::string` **object** (heap pointer leak) and reads raw bytes back **into** the string → corrupted control block / crash on destruction | `src\World\Map\InteractiveWorldMap.cpp:69-76, 88-96` | OPEN |
| E01-S1b | **HIGH** | OBJ importer never fills `mesh.positions`: every imported OBJ has indices and **zero** vertices | `src\Assets\ModelImporter.cpp:15-72` (`:17`, `:28`, never assigned) | OPEN |
| E01-S1 | **HIGH** | OBJ face index stored as `vi[i]-1` with no `1 <= vi <= vertexCount` check (0 → `0xFFFFFFFF`, negatives, huge) | `src\Assets\ModelImporter.cpp:46-53` (`:52`) | OPEN |
| E01-S8 | **HIGH** | `nlohmann::json::parse` not wrapped in `try/catch` → unhandled `std::parse_error` from the asset path | `vendor\tinygltf\tiny_gltf.cpp:73` | OPEN |
| E01-S9 | **HIGH** | NORMAL/TEXCOORD/index paths index `gltf.bufferViews[...]` unchecked (only POSITION is checked); `ReadBuffer()` copies without bounds | `vendor\tinygltf\tiny_gltf.cpp:275, 299, 319` and `:13-15` | OPEN |
| E01-S4 | MED-HIGH | `.agmat` `resize((size_t)count)` from an untrusted int → `bad_alloc`/`length_error` escapes the loader | `src\Assets\ModelImporter.cpp:146-148` | OPEN |
| E01-S12 | MED-HIGH | `.map LoadMap`: unbounded `count`/`labelLen`, no stream-state checks, returns **true** on a truncated file | `src\World\Map\InteractiveWorldMap.cpp:80-97` | OPEN |
| E01-S10 | MEDIUM | `reserve(accessor.count)` unbounded (4-element-per-byte style DoS) | `vendor\tinygltf\tiny_gltf.cpp:258, 280, 304, 323` | OPEN |
| E01-S6 | MEDIUM | Settings `.ini`: `std::stoi/std::stof` uncaught; `val.front()` on an empty value (UB) | `src\Core\EngineSettings\EngineSettings.h:246,255,257,261,285,286,299,303` and `:264` | OPEN |
| E01-S7 | MEDIUM | `.agproj` EngineSettings section = raw POD `memcpy`: uninitialised padding bytes are written to disk (non-reproducible files + info disclosure) | `src\Core\ProjectSerializer\ProjectSerializer.cpp:590-594, 602-604` | OPEN |
| E01-S5 | MEDIUM | `.agmat` Save↔Load round-trip is broken: the save never writes the count the load reads first → silent data loss | `src\Assets\ModelImporter.cpp:125-137` vs `:140-159` | OPEN |
| E01-S2 | MEDIUM | OBJ `f v/vt v/vt v/vt` grammar silently dropped; ragged index triples possible | `src\Assets\ModelImporter.cpp:45-62` | OPEN |
| E01-S3 | MEDIUM | OBJ with no valid face still "imports" (empty mesh pushed into `ModelData`) | `src\Assets\ModelImporter.cpp:71, 96-115` | OPEN |
| E01-L1 | LOW-MED | `LPPE.cpp` `BuildLargeMeshLOD` throws `std::runtime_error` that the only caller does not catch | `LPPE.cpp:288-292` (caller `:539`) | OPEN |
| E01-L2 | LOW | `DownscaleRgba` trusts caller `w/h` vs the real pixel-buffer size (packed-asset OOB read) | `src\Editor\EditorApp.cpp:1700-1740` (`:1705`), call sites `:4467`, `:5700` | OPEN |
| E01-L3 | LOW | `.agproj` payload offset is cast to `uint32_t` (>4 GiB project → silently wrong offsets) | `src\Core\ProjectSerializer\ProjectSerializer.cpp:388-406` | OPEN |
| E01-L4 | LOW | Legacy root-level `FoliageSystem.cpp` / `hybrid_engine.cpp` are outside CMake and violate the determinism contract (`random<double>()`, undeclared `randomDouble()`, `random` include) | `FoliageSystem.cpp:4, 33-35, 68-69, 96, 103-106` | OPEN (delete) |

**Fixed since `docs\AUDIT_v22.md` (re-verified, no action):**
`whiteTexture` double ownership (`src\Editor\EditorApp.cpp:1187` is now a raw alias),
mip-footprint bounds vs `uploadSize` (`src\Editor\EditorApp.cpp:4357-4362`),
`frameIndex < kFrameCount` guard before the `FrameCB` memcpy (`src\Editor\EditorApp.cpp:12235`).

---

## 2. Findings in detail

### E01-S11 / E01-S12 (CRITICAL / MED-HIGH) — `.map` persistence serialises a `std::string` object
`src\World\Map\InteractiveWorldMap.cpp`

```cpp
// SaveMap (:66-76)
f.write(reinterpret_cast<const char*>(&icon.id), sizeof(icon.id));   // :73  <-- OBJECT, not text
// LoadMap (:80-97)
f.read (reinterpret_cast<const char*>(&m_icons[i].id), sizeof(m_icons[i].id));  // :92  <-- raw bytes INTO the string
```

* `sizeof(std::string)` bytes are the **MSVC control block** (SSO buffer or heap pointer + size +
  capacity). Writing it to disk leaks a process heap address into a user-shareable file, and
  reading those bytes back *overwrites* a live `std::string`'s internals with file-controlled
  data. The subsequent `~basic_string` calls `operator delete` on an attacker-chosen pointer →
  arbitrary free / heap corruption, and simply reading `.id` (`.size()`/`.c_str()`) dereferences it.
* The `label` field **is** written length-prefixed (`:69-71`), which makes the asymmetry a plain
  oversight rather than a design decision.
* `LoadMap` additionally: `f.read(&count, 4)` then `m_icons.resize(count)` with **no cap and no
  stream-state check** (`:83-85`); `labelLen` likewise unbounded (`:87-90`); every `f.read` result
  is ignored and the function ends with `return true` (`:96`), so a truncated file "loads"
  successfully with default-filled icons. `SaveMap` also returns `true` without checking the stream.
* Reproduced by `v22r_e01_tests.cpp` §8 (save-format contract, no crash executed on purpose).

**Fix (both sides, keep the format):**
```cpp
// save
const std::uint32_t idLen = static_cast<std::uint32_t>(icon.id.size());
f.write(reinterpret_cast<const char*>(&idLen), sizeof(idLen));
f.write(icon.id.data(), idLen);
// load: read u32 len, cap at kMaxLabelBytes (e.g. 64 KiB), len <= remaining file size,
//        then m_icons[i].id.assign(len, '\0'); f.read(&m_icons[i].id[0], len);
```
plus: reject `count` beyond `kMaxIcons` (e.g. 100000) and `count * sizeof(MapIcon)` beyond the
remaining file size, check `f.good()` after every read, and return `false` on any failure.

---

### E01-S1b (HIGH) — OBJ import produces meshes with indices and **no vertices**
`src\Assets\ModelImporter.cpp:15-72`

`ParseOBJ` accumulates `v` lines into a **local** `std::vector<Vector3> verts` (`:17`, `:28`) and
never copies them into `mesh.positions`. The function then synthesises normals/texcoords sized
from `mesh.indices` (`:65-69`) and returns `true`. Consequence: a valid 3-vertex OBJ yields
`indices = {0,1,2}` and `positions = {}`; every consumer that builds a vertex buffer with
`positions[indices[k]]` reads out of bounds (or silently builds nothing). This is strictly worse
than the documented `AUDIT_v22.md` F-05 (which assumed a `vertexCount` exists).

**Fix:** after the parse loop,
`mesh.positions.assign(verts.begin(), verts.end());` and reject the file when
`mesh.indices.size() % 3 != 0`, any index `>= mesh.positions.size()`, or positions is empty.

### E01-S1 (HIGH) — unvalidated OBJ face indices
`src\Assets\ModelImporter.cpp:46-53`. `sscanf_s` gives `int vi[3]`; `vi[i] - 1` is pushed into a
`std::vector<uint32_t>` with no check. `vi = 0` → `0xFFFFFFFF`, `vi < 0` → `0xFFFFFFFE`,
`vi > vertexCount` passes through. Negative OBJ indices (a legal relative-reference form) are
also silently turned into huge unsigned values.
**Fix:** `if (vi[i] < 1 || vi[i] > static_cast<int>(verts.size())) return false;` (use the
file's vertex count, not the global mesh state).

### E01-S8 (HIGH) — GLB JSON parse throws out of the loader
`vendor\tinygltf\tiny_gltf.cpp:73` — `nlohmann::json j = nlohmann::json::parse(jsonStr);`
A malformed JSON chunk (trivially crafted in any mod/UGC pipeline) raises `std::parse_error`
through `LoadGLB` → `ImportModel` → the editor's asset path → `terminate`.
**Fix:** wrap the whole parse block in `try { ... } catch (const std::exception&) { return false; }`
and apply the same at `ImportModel`'s entry so no loader can propagate an exception.

### E01-S9 (HIGH) — unchecked `bufferViews[]` indices in the GLB converter
`vendor\tinygltf\tiny_gltf.cpp`
The POSITION path validates both the accessor index and the buffer-view index (`:245-249`).
The NORMAL (`:275`), TEXCOORD (`:299`) and index (`:319`) paths do **not**:
`gltf.bufferViews[normAccessor.bufferView]` with `GltfAccessor::bufferView` defaulting to `-1`
(`tiny_gltf.h:21,55-62`) is `std::vector::operator[](-1)` → heap OOB read.
`ReadBuffer` (`:13-15`) also copies `data + offset` for `size` bytes with no check against the
containing buffer, and the GLB header is read through `reinterpret_cast<const uint32_t*>` (`:42`),
a formally unaligned read.
**Fix:** factor the POSITION-style checks into `ResolveAccessor(gltf, index, outAccessor, outView,
outBuffer)` and use it for all four attributes; validate `byteOffset + byteLength <= buffer.size()`
and `byteOffset + stride*(count-1) + elementSize <= buffer.data.size()`; read the header with
`std::memcpy`; bound `ReadBuffer`.

### E01-S10 (MEDIUM) — unbounded `reserve(accessor.count)`
`vendor\tinygltf\tiny_gltf.cpp:258, 280, 304, 323` — `count` comes straight from JSON.
`count = 0x7FFFFFFF` requests a multi-GB allocation → `bad_alloc`/`length_error` (uncaught,
see E01-S8) or OOM DoS.
**Fix:** cap `count` (e.g. 2,000,000) and additionally require
`count <= (view.byteLength - byteOffset) / (componentSize * components)` before reserving.

### E01-S4 / E01-S4b (MED-HIGH) — `.agmat` count and stream state
`src\Assets\ModelImporter.cpp:146-148` — `int count; f >> count;
outCtx.subMaterials.resize(static_cast<std::size_t>(count));` — a negative or huge count converts
to a huge `size_t` → `std::length_error`/`bad_alloc` out of the loader. The per-material loop
(`:149-158`) ignores every extraction result, so a truncated file returns `true` with
default-filled materials.
**Fix:** `if (!(f >> count) || count < 0 || count > 1024) return false;` and check `f.good()`
after each field.

### E01-S12 (MED-HIGH) — `.map LoadMap` bounds (see E01-S11 above for the object-serialisation half)

### E01-S6 (MEDIUM) — settings `.ini` parser
`src\Core\EngineSettings\EngineSettings.h` — 9 `std::stoi` / 20+ `std::stof` call sites
(`:246, 255, 257, 261, 285, 286, 299, 303` are the integer ones) throw `std::invalid_argument` /
`std::out_of_range` on any non-numeric or out-of-range value; nothing catches them, so a
hand-edited or downloaded `default_settings.ini` kills the editor at startup.
`:264` — `if (val.front() == '[' && val.back() == ']')` reads `front()`/`back()` of a
**possibly empty** string (a line such as `shadows.cascade_split:`), which is UB.
**Fix:** a local `ParseFloat(key, val, out)` / `ParseInt(key, val, out)` pair using
`strtof/strtol` + end-pointer validation + explicit range clamps that return `false` (and skip
the line) instead of throwing; guard the array branch with `val.size() >= 2`.

### E01-S7 (MEDIUM) — `.agproj` POD `memcpy` writes uninitialised padding
`src\Core\ProjectSerializer\ProjectSerializer.cpp:590-594` (`SerializeEngineSettingsPayload`) and
`:602-604` (`DeserializeEngineSettingsPayload`) do `std::memcpy(out_buffer, &settings,
sizeof(EngineSettings))`. `EngineSettings` (`EngineSettings.h:11-...`) has default member
initialisers for every field but **not** for its padding bytes, so those bytes are copied out of
the object into the file: two semantically identical settings serialise to different bytes
(reproduced by `v22r_e01_tests.cpp` §3 — it fires on MSVC 14.51 Release), and uninitialised
stack/heap bytes end up on disk (info disclosure; also a determinism-contract break for the
"same seed and inputs → same bytes" guarantee).
**Fix:** zero-initialise before use (`EngineSettings s{};` — i.e. make `DefaultEngineSettings()`
return a value-initialised object) *and* move to field-by-field serialization with an explicit
version/checksum so the archive stops depending on struct layout.

### E01-S5 (MEDIUM) — `.agmat` save/load asymmetry (data loss)
`src\Assets\ModelImporter.cpp:125-137` (`SaveAGMAT`) writes `AGMAT\x01\n` and then, per material,
name / albedo path / roughness+metallic / tint / uv scale — **it never writes the material
count** that `LoadAGMAT` (`:140-159`) reads as its first token. On reload, `f >> count` fails on
the first material name, `count` becomes 0, the function returns `true` with an **empty** material
list, and the caller cannot tell the difference from a legitimately empty file.
**Fix:** write `count` right after the header (matching the loader) and validate on load.

### E01-S2 / E01-S3 (MEDIUM) — OBJ grammar and the empty-mesh success path
`src\Assets\ModelImporter.cpp:45-62, 71, 96-115`. `sscanf_s("%d %d %d")` only accepts the
position-only form, so `f 1/1 2/2 3/3` (the most common exported form) is silently dropped; a
partial match can leave a ragged index triple. `ParseOBJ` always returns `true` (`:71`) and the
OBJ branch of `ImportModel` returns `true` even with zero faces.
**Fix:** tokenise faces and accept `v`, `v/vt`, `v//vn`, `v/vt/vn`; require a non-empty,
multiple-of-3 index buffer; reject zero faces.

### E01-L1 (LOW-MED) — `LPPE.cpp` exception escapes the public API
`LPPE.cpp:288-292` catches `std::length_error` from the three simplification attempts and then
throws `std::runtime_error("LPPE could not produce a reduced LOD ...")`. The caller at `:539`
(`BuildFromSubMeshes`, large-mesh path) has **no** `try/catch`, unlike the small-mesh LOD loop.
Any >100k-triangle mesh that cannot be reduced terminates the process instead of failing the
load. (Currently only the test binaries call `LPPEBuilder` — verified: no `src\` caller — so this
is a trap for the first integration, not a live crash.)
**Fix:** catch `const std::exception&` around `BuildLargeMeshLOD` and fall back to the unsimplified
mesh, or return an empty `LPPEMesh` + error flag.

### E01-L2 (LOW) — `DownscaleRgba` trusts its size arguments
`src\Editor\EditorApp.cpp:1700-1740`. `out.assign(source, source + w*h*4)` (`:1705`) reads `w*h*4`
bytes from the caller buffer with no check that the buffer is that large; the call sites
(`:4467` from `stbi_load`, `:5700` from the cached-texture path) do not verify
`pixels.size() == width*height*4`. `stbi_load` is self-consistent today, so this is not the
`0xC0000374` crash, but a packed/asset-provided pixel buffer would be read out of bounds.
**Fix:** pass the source byte length and `Require(sourceBytes >= w*h*4, ...)` (or fail cleanly).

### E01-L3 (LOW) — `.agproj` payload offset truncation
`src\Core\ProjectSerializer\ProjectSerializer.cpp:388-406` cast `archive.payload.size()` to
`uint32_t` for both the section offset and `AppendSection`'s arithmetic. A >4 GiB payload
silently produces overlapping/wrong section ranges (the loader validates ranges, so it fails
loudly — but the saved file is corrupt).
**Fix:** reject payloads `> UINT32_MAX` on save with a clear error.

### E01-L4 (LOW) — dead legacy files that violate the determinism contract
`FoliageSystem.cpp:4, 33-35, 68-69` uses `random<double>()` (from `<random>`, unseeded) and an **undeclared**
`randomDouble()` (the file cannot compile as written), `WorldToCell({x, z})` passes a brace list
to a `Vec3` parameter, and `RenderEditorUI` calls `clearAll()` (`:96`) while the API declares
`ClearAll()` (`FoliageSystem.h:10`). `hybrid_engine.cpp` is a self-contained prototype with its
own mock ImGui, and `build_all.py:3445,3447` compiles it with `-std:c++17` / `/std:c++17` against
the C++20 contract. Neither file is referenced by `CMakeLists.txt`.
**Fix:** delete both from the source tree (or move to `legacy\`) so the "no `rand()`, C++20"
contract cannot be re-violated by copy-paste.

---

## 3. Verified good (no new finding — do not re-audit)

| Area | Evidence |
|------|----------|
| `SceneSerializer.cpp` (AGSC/AGPAK/mesh/texture) | 2 GiB file cap, magic/version/payload-size guards, finite-float rejection, per-section count caps (`kMaxEntities`… `kMaxTrafficLanePoints`), strict `Remaining() != 0`, stride/pitch consistency. Systematic truncation of every prefix is rejected (pinned by tests §1/§2). |
| `ProjectSerializer::LoadArchive` | section count vs file size, section id range, `offset/size` vs payload, unknown version rejected, legacy v1 accepted. |
| `OpenWorldProject.cpp` `IsValid` + loader | terrain cell/vertex consistency, `isfinite` on every vector, enumerated camera/model/water ranges with explicit caps, trailing-data rejection. |
| `SelectScenePath` (`EditorApp.cpp:78-98`) | 32 KiB dialog buffer + `nMaxFile` + `OFN_NOCHANGEDIR`; no path built from the dialog string. |
| Editor texture cache / shutdown | `whiteTexture` is a non-owning alias (`:1187`); mip footprint validated vs `uploadSize` (`:4357-4362`); `frameIndex` guarded (`:12235`). |
| No `system()/popen/WinExec/CreateProcess`, no `strcpy/sprintf/vsprintf/alloca`, no `LoadLibrary` of project data anywhere in `src\` (only ImGui/Win32 backend DLL loading) | dumps-wide grep; matches `AUDIT_v22.md` negative findings. |
| Determinism inside simulation modules | no `rand()/srand/time()` in `src\` outside the dead root files (E01-L4); PCG/traffic/audio use seeded xorshift. |

---

## 4. Companion regression suite

New file: `F:\AG3D\AG3dC++\v22r_e01_tests.cpp` (self-contained, own `main()`, `Require()`-abort
style, matches `v22h_weapons_tests.cpp` / `v22r_c10_tests.cpp` conventions).

```bat
cmd /c "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" ^
    && cd /d F:\AG3D\AG3dC++ && cl /nologo /std:c++20 /EHsc /W4 ^
       /I src /I src/Core/Math /I . /I vendor/tinygltf /I vendor/nlohmann ^
       v22r_e01_tests.cpp ^
       src\Core\SceneSerializer.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp ^
       src\Core\EngineSettings\EngineSettings.cpp ^
       src\Assets\ModelImporter.cpp vendor\tinygltf\tiny_gltf.cpp ^
       src\World\Map\InteractiveWorldMap.cpp /Fe:F:\WinTemp\v22r_e01_tests.exe
F:\WinTemp\v22r_e01_tests.exe             :: document mode  -> exit 0
F:\WinTemp\v22r_e01_tests.exe --strict    :: release gate   -> non-zero on any open finding
```

Current measured result (MSVC 14.51, Release-equivalent):

```
checks=4026  open findings=13
RESULT: HARD REGRESSIONS PASSED (13 open findings documented; re-run with --strict to enforce)
```

The 4026 hard checks cover: AGSC truncation of *every* prefix, wrong magic/version/payload-size,
count-cap poisoning (entity counts `0xFFFFFFFF`/`1000001`/`100001`), NaN field rejection,
AGPAK truncation + duplicate-name + stride lies, mesh/texture blob truncation, `.agproj`
version/count/section/size corruption + full round-trip, settings `.ini` malformed values,
OBJ index/grammar/empty-mesh cases, `.agmat` count/truncation/round-trip, GLB malformed JSON,
`.gltf` routing, and the `.map` on-disk format contract.
The 13 open findings are the E01-S* items above; `--strict` turns each into a hard abort
(verified: strict mode stops at the first finding).

**Wiring (optional, low risk):** add a CMake target next to the existing test block so the
suite runs under `ctest` — the `OpenWorldProject`-level suites already do the same
(`CMakeLists.txt:544`). Do **not** add the editor to this target; it links D3D12.

---

## 5. Recommended fix order (each step independently verifiable)

1. **E01-S11/S12** (`InteractiveWorldMap`) — CRITICAL, ~20 lines, no API change; add tests §8 to strict.
2. **E01-S1b/S1/S2/S3** (`ModelImporter::ParseOBJ`) — HIGH, one function; the OBJ path is used by
   `ModelHierarchy`/`ModelImporter` tests, so re-run `model_hierarchy_tests` + `v22r_e01_tests`.
3. **E01-S8/S9/S10** (`tiny_gltf.cpp`) — HIGH, one `try/catch` + one shared accessor resolver;
   keep `vendor\` changes minimal and re-run `open_world_scene_tests`.
4. **E01-S4/S5** (`.agmat`) — MED-HIGH, add the count to the writer and bounds to the reader.
5. **E01-S6** (`EngineSettings.h`) — MEDIUM, replace `stoi/stof` with checked parsers.
6. **E01-S7** (`ProjectSerializer`) — MEDIUM, value-initialise `EngineSettings` first (one line),
   then move to field-by-field encoding.
7. **E01-L1/L2/L3/L4** — LOW, independent.

**Acceptance:** `v22r_e01_tests --strict` exits 0, `ctest` stays green except the documented
`ragdoll_tests` case, and `tools\v22_verify.cmd` still shows no `ERROR` / clean shutdown.
No golden hash in the suite depends on the strings above, so no golden regeneration is needed.
---

## 6. Residual risk / not covered by this round

* `docs\AUDIT_v22.md`'s security addendum (F-01…F-18) audits files that are **not present in this
  repository slice** (`game\network\*`, `game\script\*`, `Othersource\...`): the script VM dispatch,
  the player-card LZ4 path, `datBitBuffer`, the RSON reader and the cloud/UGC path traversals.
  They are not reproducible here, so nothing in this report re-litigates them — but **F-05
  (OBJ/AGMAT) and F-15 (`stoi/stof`, POD `memcpy`) are the AG3D-side twins of E01-S1/E01-S4/E01-S6/E01-S7,
  all confirmed open against the live tree.**
* GPU/upload paths in `EditorApp.cpp` beyond `DownscaleRgba` were spot-verified (footprint guard,
  `frameIndex` guard, texture-cache ownership) rather than exhaustively audited.
* No GPU capture, frame-time measurement or shader validation was performed (out of round scope).
* `v22r_e06_tests.cpp` currently exists as a 3-line stub — if it is the intended home for editor
  round-5 regressions, either implement it or point `CMakeLists.txt` at `v22r_e01_tests.cpp`.

**Files written by this review (and nothing else):** `AG3dC++\v22r_e01_tests.cpp` (new),
`AG3dC++\docs\REVIEW_v22_e01.md` (this file).

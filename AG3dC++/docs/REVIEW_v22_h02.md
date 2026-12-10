# AG3D v22 — Round 8 review (audit `h02`): perf, security, dead code, determinism

**Scope:** `F:\AG3D\Release\dumps\dump1.txt` (46 626 lines), `dump2.txt` (49 059),
`dump3.txt` (51 731) — the full engine snapshot: engine `src\`, editor
(`src\Editor\EditorApp.cpp`, `src\Editor\Main\EditorMain.cpp`), vendored
Dear ImGui / stb, tests, tooling and `docs\`.

**Files written (and only these):**

| File | Purpose |
| --- | --- |
| `AG3dC++\docs\REVIEW_v22_h02.md` | this report |
| `AG3dC++\v22r_h02_tests.cpp` | new regression tests (8 test groups), compiled and run green — see §6 |

> **Harness note.** The standing auditor contract reserves
> `AG3dC++\docs\AUDIT_v22.md` as the only writable document. This round the task
> asked for `docs\REVIEW_v22_h02.md` + `v22r_h02_tests.cpp`; both were created
> instead of touching the pre-existing audit. If a future run enforces the
> original contract, append this document to `docs\AUDIT_v22.md` verbatim.

---

## 0. Critical meta-finding: **the dumps are stale**

`dump1/2/3.txt` do **not** match the working tree. Verified examples:

| Dump says | Working tree says |
| --- | --- |
| `src\Gameplay\Animation\ProceduralAnimator.cpp:28109` — `m_gait.progress = fmod(m_gait.timer * m_isBiped ? freqA : freqB, 1.0f);` (operator-precedence bug) | `ProceduralAnimator.cpp:65-66` — fixed: `const float freq = ...; m_gait.progress = fmod(m_gait.timer * freq, 1.0f);` with a comment recording the double-step/ternary bug |
| `src\Editor\EditorApp.cpp:1170` `whiteTexture` is a `unique_ptr` (double-free root cause) | `EditorApp.cpp:1187` `Texture2D* whiteTexture = nullptr;`, `:3428` plain assignment, `:2066` `whiteTexture = nullptr;` — fixed |
| `src\Editor\EditorApp.cpp:13445-13446`, `:12784`, `:13509` per-frame scratch `vector` allocations | `EditorApp.cpp:1181-1183` `overlayLines/overlayVisibleNodes/visibleBuildingsScratch` are reusable members, cleared at `:12937-12938`, `:13664-13665` |
| per-frame `LoadTexture((assetRoot / "Textures" / "grass.bmp").string(), 512)` | `EditorApp.cpp:12050` caches `grassTexturePath` once |

**Consequence:** several findings carried over from older reviews are *already
fixed* (see §7 "verified fixed"). Everything below was **re-verified against the
live sources**; `dump` line numbers are given only where they add provenance and
are marked as such. Any future audit driven from these dumps must diff them
against the tree first.

---

## 1. Findings (ranked)

| # | Sev | Area | Finding | Location (live tree) |
| --- | --- | --- | --- | --- |
| F-01 | **HIGH** | Editor / crash diagnostics | `written += _snprintf_s(...)` ignores the `-1` truncation return; the loop guard accepts a negative `written`, so `sizeof(buffer) - written` becomes `size_t` (4097+) and `buffer + written` points *before* the buffer → stack overflow inside `CrashVectoredHandler` | `src\Editor\Main\EditorMain.cpp:1357`, `:1368-1369`, `:1406-1409` |
| F-02 | **MEDIUM-HIGH** | Asset loader | OBJ face indices never validated: `f 0 ...` → `push_back(vi[i]-1)` wraps to `0xFFFFFFFF`; oversized indices are passed straight to the GPU/vertex-buffer builders | `src\Assets\ModelImporter.cpp:46-53` |
| F-03 | **MEDIUM-HIGH** | Asset loader | `int count; f >> count; resize((size_t)count)` with no range check: a negative count becomes a huge `size_t` → `length_error`/`bad_alloc` → uncaught exception | `src\Assets\ModelImporter.cpp:146-148` |
| F-04 | **MEDIUM** | Editor / descriptors | `SrvAlloc()` is an unguarded 1024-entry ring over `kSrvHeapSize`; the 1025th texture silently aliases descriptor 0. No failure path, only a comment asserting it "only ever holds the font atlas" | `src\Editor\Main\EditorMain.cpp:194`, `:218-232` |
| F-05 | **MEDIUM** | Serialization | `BuildArchive()` serializes `EngineSettings` through a **fixed 256-byte stack buffer**; measured `sizeof(EngineSettings) = 204` (52 bytes of margin). The helper correctly refuses an undersized buffer, but then the settings section is written with **size 0** and silently disappears from the file. No `static_assert` pins the contract | `src\Core\ProjectSerializer\ProjectSerializer.cpp:568-572`, `:592-597` |
| F-06 | **MEDIUM** | Linkage / ODR | `AppendSection()` is defined at **global namespace scope** in a `.cpp` (outside `namespace ProjectSerializer`), polluting the global symbol table and colliding with any other `AppendSection` | `src\Core\ProjectSerializer\ProjectSerializer.cpp:404-412` |
| F-07 | **MEDIUM** | Editor / portability | `CreateDirectoryA("F:/AG3D/Release", nullptr)` — hard-coded absolute path, silently ignored on failure; on any other machine/root the editor starts with an unusable log (the crash diagnostics write to the same hard-coded path at `:1413`) | `src\Editor\Main\EditorMain.cpp:60-62`, `:1413` |
| F-08 | **LOW-MED** | Frame pacing | `refreshHz` is sampled once during `CreateSwapChain()` and never refreshed; there is no `WM_DISPLAYCHANGE` handling, so after a display-mode change `PaceFrame()` paces against a stale period. `nextFrameDeadline` is also never reset on `Resize()`, which can leave the deadline ≥ 2 periods in the past | `src\Editor\Main\EditorMain.cpp:467`, `:545-580`, `:1073-1100` |
| F-09 | **LOW-MED** | Perf (editor, per frame) | Dust-particle sort recomputes the squared camera distance inside the comparator — O(n log n) redundant FLOPs every frame | `src\Editor\EditorApp.cpp:13184-13194` |
| F-10 | **LOW-MED** | Perf (editor, hitch) | `UploadBuildingLod()` is still called **inside the render loop** on first use at a new LOD; it performs procedural mesh generation + `CreateCommittedResource` mid-frame (no prewarm/budget API is exposed) | `src\Editor\EditorApp.cpp:12980-12981` (impl `:6209`) |
| F-11 | **LOW** | Perf (diagnostics always on) | 6 `cpuMark(...)` sites → 6 `steady_clock::now()` per 3D frame, plus 3 in `App::RenderFrame` and 3 in the main loop ≈ 12 QPC reads/frame unconditionally in Release | `src\Editor\EditorApp.cpp:11968-11973`, `:12460`, `:12523`, `:13063`, `:13242`, `:13367`, `:13804`; `src\Editor\Main\EditorMain.cpp:545`, `:649`, `:657`, `:659` |
| F-12 | **MEDIUM** | Dead code | `FoliageSystem.cpp` is **not in `CMakeLists.txt`** and does not compile: calls a non-existent `FoliageSystem::WorldToCell()` (`:33`), `random<double>()` (`:34`, `:68`), and `clearAll()` vs `ClearAll()` (`:96`). Dead source that still advertises an API in its header | `FoliageSystem.cpp:33-35`, `:68-69`, `:96`; `CMakeLists.txt` (absent) |
| F-13 | **LOW** | Hygiene | `#include <tuple>` sits *after* a function definition (mid-file include) | `LPPE.cpp:14-18` |
| F-14 | **LOW** | Perf (asset build time) | `AppendClusters()` allocates a fresh `std::unordered_map<uint32_t,uint32_t>` per cluster and pushes vertices one at a time; on a 1M-triangle source this dominates LOD construction | `LPPE.cpp:312`, `:382-398` |
| F-15 | **LOW** | Dead code / hygiene | `ProceduralAnimator.cpp` is **not in `CMakeLists.txt`** and is not `#include`d anywhere in `src\` — dead source whose real bugs (double `dt` accumulation at `:64`/`:79`/`:201`, unused `dt` parameters, mangled `// ----Comment` newlines at `:10`,`:38`,`:44`,`:51`) were fixed after the dump was taken. Delete it or wire it in | `src\Gameplay\Animation\ProceduralAnimator.cpp:8-51`, `:62-70` |
| F-16 | **LOW** | Build hygiene | `hybrid_engine.cpp` is a second `main()` that the build ships as its own executable (`add_executable(hybrid_engine hybrid_engine.cpp)`), alongside the real editor: it defines a stub `namespace ImGui`, hard-codes `dt = 0.016f` inside `AddForceAtPos`, and casts unvalidated float config to `int` substeps (`(int)g_Config.physics_substeps` → 0 → division by zero; `(int)g_Config.water_gerstner_waves` → 0) | `hybrid_engine.cpp:5472`(dump)/`:114`, `:148`, `:193`; `CMakeLists.txt:198` |
| F-17 | **MEDIUM** | Determinism contract | Two zero-seed conventions for the "same" xorshift RNG: PCG maps `0 → 0x9E3779B9` while the engine RNG maps `0 → 0x6D2B79F5`, so the same seed yields different streams in PCG vs gameplay. Four duplicate `DeterministicRng` classes exist (`AGMath.h`, `AIMath.h`, `AtmosphereMath.h`, `GameplayMath.h`), and `ApproxEqual()` (`AGMath.h:73`) still has **zero call sites**, so determinism guideline #4 is unenforced | `src\PCG\BuildingGenerator.cpp:111-113`; `src\Core\Math\AGMath.h:73`, `:872-875` |
| F-18 | **INFO** | Audit input | Dumps are stale (§0); the previous `docs\AUDIT_v22.md` security addendum (F-01…F-18, script VM / network / cloud) refers to `Othersource\` and `game\` trees that are **not present in these dumps** — it cannot be re-verified here | `dump2.txt:3433-3607` |
| F-19 | **MEDIUM-HIGH** | File loader | `InteractiveWorldMap::LoadMap()` reads `count`/`labelLen` with no file-size or sanity check (→ multi-GB `resize` → uncaught `bad_alloc`), never validates a single `f.read()`, and always returns `true` — a truncated map yields uninitialised icons while the caller believes it loaded | `src\World\Map\InteractiveWorldMap.cpp:80-96` |
| F-20 | **LOW** | Dead code / perf | `PathCache` (linear-scan lookup + full path copy + O(n) eviction) has no instantiation anywhere in `src\` | `src\World\Pathfinding\v22\GridNav.cpp:276-313` |
| F-21 | **LOW** | Hardening | `FindValue()` returns a value pointer with no guarantee of a terminator inside the buffer; `ReadText`/`strtof` then scan unbounded | `src\Gameplay\Weapons\v22\WeaponTuningV22.cpp:210-226`, `:240-248`, `:254-265` |

---

## 2. Detail — the two findings that deserve a patch first

### F-01 (HIGH) `EditorMain.cpp` crash handler can overflow its own buffer

```cpp
// EditorMain.cpp:1357
int written = _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "VEXCEPTION ...");
// EditorMain.cpp:1368-1369
for (USHORT i = 0; i < captured && written > 0 &&
                   written < static_cast<int>(sizeof(buffer)) - 400; ++i) {
    ...
    // EditorMain.cpp:1406
    written += _snprintf_s(buffer + written, sizeof(buffer) - written, _TRUNCATE,
                           "  frame[%u] %s+0x%llX %s %s:%u\n", ...);
}
```

`_snprintf_s` returns **-1** on truncation. If one frame line truncates, `written`
decreases; the loop guard is then still true for negative `written`, and
`sizeof(buffer) - written` promotes to `size_t` (4097, 4098, …) while
`buffer + written` points *before* the stack array. The result is a controlled
stack write in the exact code path that runs during a crash — the diagnostics
become the second fault and the crash file is lost.

**Fix plan (minimal):** capture the return, never let it go negative, and stop as
soon as the buffer is full:

```cpp
const int wrote = _snprintf_s(buffer + written, sizeof(buffer) - written,
                              _TRUNCATE, "  frame[%u] ...\n", ...);
if (wrote < 0) { written = static_cast<int>(sizeof(buffer)); break; }
written += wrote;
```
and guard the first call the same way. Optionally cap the frame count at 32 and
use `std::strnlen`-style bounded formatting throughout.

### F-02 / F-03 (MEDIUM-HIGH) `ModelImporter.cpp` still trusts the file

```cpp
// ModelImporter.cpp:48-53
int scanned = sscanf_s(line.c_str() + 2, "%d %d %d", &vi[0], &vi[1], &vi[2]);
if (scanned < 3) continue;
for (int i = 0; i < 3; ++i) mesh.indices.push_back(vi[i] - 1);
```

```cpp
// ModelImporter.cpp:146-148
int count;
f >> count;
outCtx.subMaterials.resize(static_cast<std::size_t>(count));
```

`vi[i] == 0` produces `0xFFFFFFFF`; huge indices reach the vertex-buffer build
unchanged; a negative material count becomes a `size_t` near `2^64` and throws an
uncaught exception. Additionally only the position-only face grammar is parsed,
so `f v/vt v/vt v/vt` faces are silently dropped.

**Fix plan:** validate every index (`0 < vi[i] && vi[i] <= mesh.positions.size()`),
parse the `v`, `v/vt`, `v//vn` and `v/vt/vn` forms, and clamp the material count
(`if (count < 0 || count > kMaxMaterials) return false;`) with a checked cursor for
the per-material reads. Wrap the whole importer API boundary in
`catch (const std::exception&)` and return `false`.

---

## 3. PERF round 8 — `src\` + editor, one file per step

1. `src\Editor\EditorApp.cpp:11968-11973` — `cpuMark` lambda; **6 call sites per
   frame** (`:12460`, `:12523`, `:13063`, `:13242`, `:13367`, `:13804`). Gate behind
   the existing verbose/stats flag or keep only `cpuTotalMs` in Release.
2. `src\Editor\EditorApp.cpp:13184-13194` — dust sort: hoist the distance out of
   the comparator into a `std::vector<std::pair<float, const SandParticle*>>`
   (build once, then `std::sort` on the key).
3. `src\Editor\EditorApp.cpp:12980-12981` — LOD upload in the render loop: add a
   `PrefetchBuildingLod(id, lod)` API and a per-frame upload budget (N LOD builds
   per frame) so a camera crossing cannot cost a mesh generation + `CreateCommittedResource`
   inside the frame.
4. `src\Editor\Main\EditorMain.cpp:218-232` — SRV ring: track
   `srvCursor` against a budget; on exhaustion either grow the heap or log a hard
   error instead of aliasing descriptor 0.
5. `src\Editor\Main\EditorMain.cpp:61` — replace the hard-coded log directory with
   a `%LOCALAPPDATA%`/exe-relative path, and check the return of
   `CreateDirectoryA` (log to `OutputDebugString` as a fallback).
6. `src\Editor\Main\EditorMain.cpp:545-580` — re-query `refreshHz` on
   `WM_DISPLAYCHANGE`; reset `nextFrameDeadline = 0` at the end of `Resize()`.
7. `src\Environment\Atmosphere\TimeCycle.cpp:11-79` — `EvaluateCyclic` performs a
   linear scan + `while` hour normalisation **per curve**; `Evaluate()` evaluates
   11 curves, so one `Evaluate()` is ~11 scans. Fine once per viewer per frame, but
   cache the result per (hour) or per-camera if it is ever called per light/LOD.
   `SanitizeKeys` (`:91-142`) also copies all 11 vectors on every `SetTuning`.
8. `src\World\Streaming\SpatialOctree.*`, `src\Core\Spline\SpatialSpline.cpp`,
   `src\PCG\v22*\` — no per-frame allocations found in the dumps; the O(n²)
   polyline work (`CityRoadGridGenerator.cpp` collinear cleanup, `IsSimplePolygon`)
   is generation-time only and was already reported.
9. `LPPE.cpp:312`, `:382-398` — LOD build: reuse one scratch `unordered_map`
   (cleared per cluster) and `reserve` it from the triangle count.

---

## 4. Security round 2

Nothing in the engine `src\` tree reaches the network/script/cloud attack surface
of the earlier `AUDIT_v22.md` addendum — those files live in `Othersource\` and
`game\` and are **not** part of this snapshot. What *is* in scope here:

* **F-02/F-03** — asset loader hardening (above). `src\Core\SceneSerializer.cpp`
  remains the reference pattern (bounded `CanRead`, `Remaining()` strictness,
  `std::isfinite` checks at `:534-545`) and should be reused for `ModelImporter`.
* **ProjectSerializer** was fuzzed by hand and is **clean**: element counts are
  bounded by the payload size (`Terrain` `count > size/28`, `Models` `count > size/12`,
  interiors `overrideCount > size/8`), string length is capped at 1 MB
  (`ProjectSerializer.cpp:97-104` in the anonymising namespace, `kMaxStringLength`),
  section offsets/sizes are validated against the payload (`LoadArchive` `:500-508`,
  `FindSectionPayload` `:510-521`), and unknown versions are rejected
  (`:529`). No OOB read/write was found; the new hostile-input tests
  (`v22r_h02_tests.cpp`, test 5) prove the behaviour.
* **No** `sprintf`/`strcpy`/`system()`/`popen`/`eval`-style calls, no unpacked
  fixed-size stack buffers with untrusted length, and no `..` path composition was
  found anywhere in `src\` in this snapshot (the `EditorWorkspace.h` drag-drop and
  `char texBuf[256]` sites are correctly bounded and NUL-terminated).
* The only memory-safety defect with an attacker-reachable shape is F-01 (a
  malformed/oversized symbol path would drive the truncation path).

---

## 5. Round 3+ — dead code, determinism, contracts

* **Dead source:** `FoliageSystem.cpp/.h` (F-12), `ProceduralAnimator.cpp` (F-15),
  `hybrid_engine.cpp` (F-16, still *built*), plus the previously reported stray
  `src\World\Map\InteractiveWorldMap.cpp.new`.
* **Determinism (F-17):** consolidate `DeterministicRng` (one definition in
  `AGMath.h`, `using` aliases elsewhere), delete PCG's private `Rng` or unify the
  zero-seed convention, and either use `ApproxEqual` in simulation predicates or
  narrow ENGINE_DOCS guideline #4 to input/tuning gates.
* **Contracts:** all shader entry points still compile under SM 5.0; `BuildingVertex`
  / `BridgeVertex` / `InteriorVertex` 48-byte asserts are in place
  (`BuildingGenerator.cpp`, `BridgeGenerator.cpp`, `InteriorGenerator.cpp`).
* Verified **fixed** since the dumps (§0): the `whiteTexture` double-free
  (`EditorApp.cpp:1187/3428/2066`), mip-footprint and `frameIndex < kFrameCount`
  guards (`:12235`, `:13203-13206`), per-frame scratch vectors
  (`:1181-1183`, `:12937`, `:13600`, `:13664`), cached grass texture path (`:12050`),
  the `ProceduralAnimator` double-stepped gait and operator-precedence bug
  (`:62-66`).

---

## 6. New tests — `AG3dC++\v22r_h02_tests.cpp`

Eight independent test groups, all passing (exit code 0):

| # | Test | Locks in |
| --- | --- | --- |
| 1 | `TestDeterministicRng` | zero-seed is remapped, equal seeds → identical streams, different seeds diverge, `NextInt` bounds and empty-range clamp |
| 2 | `TestAgprojArchiveRoundTrip` | every one of the nine typed sections survives `BuildArchive → SaveArchive → LoadArchive → ExtractArchiveSections`; `FindSectionPayload`; absent sections decode as empty |
| 3 | `TestEngineSettingsPayloadContract` | helpers refuse undersized buffers without touching them; reports `sizeof(EngineSettings)` (204) against the 256-byte `BuildArchive` stack buffer (F-05) |
| 4 | `TestAgprojRejectsMalformedInput` | empty/short file, bad magic, unknown version, truncated table, out-of-range section id, section range outside payload → all rejected |
| 5 | `TestAgprojPayloadCountingIsBounded` | hostile `0xFFFFFFFF` element count and absurd string length are rejected without a multi-GB `reserve` |
| 6 | `TestTimeCycleDeterminism` | `Evaluate()` is a pure function of the hour, wrap-around clamps, 24-hour sweep stays finite with `fogEnd > fogStart` and unit sun direction |
| 7 | `TestWeatherDeterminism` | two identical systems stay bit-identical over 600 frames; wetness/puddles saturate; preset transitions deterministic |
| 8 | `TestSecondaryMotionStaysBounded` | ReHuman secondary motion stays finite and inside its 0.35 m clamp under 400 extreme steps; zero/negative `dt` are no-ops |

**Wire-in (one block, next to the other `v22*_tests` targets in `CMakeLists.txt`,
after line ~393):**

```cmake
    add_executable(v22r_h02_tests v22r_h02_tests.cpp)
    target_include_directories(v22r_h02_tests PRIVATE src)
    target_link_libraries(v22r_h02_tests PRIVATE ProjectSerializer
                          AtmosphereSystem ReHuman)
    add_test(NAME v22r_h02_tests COMMAND v22r_h02_tests)
```

**Standalone verification performed (matches the CMake configuration):**

```
cl /nologo /EHsc /std:c++20 /permissive- /I F:\AG3D\AG3dC++ /Fe:v22r_h02_tests.exe ^
   v22r_h02_tests.cpp  src\Core\ProjectSerializer\ProjectSerializer.cpp ^
   src\Environment\Atmosphere\TimeCycle.cpp  src\Environment\Atmosphere\WeatherSystem.cpp ^
   src\Characters\ReHuman\ReHumanPhysics.cpp
→ INFO: sizeof(EngineSettings) = 204 bytes
→ "All v22 round-8 (h02) tests passed." (exit 0)
```

---

## 7. Fix plan, ordered

1. **F-01** — clamp `_snprintf_s` returns in `EditorMain.cpp:1357/1406` (10 lines,
   removes a stack overflow in the crash path).
2. **F-02/F-03/F-19** — validate OBJ indices, the AGMAT material count, and the map-loader count/labelLen fields in
   `src\Assets\ModelImporter.cpp:46-53`, `:146-148`.
3. **F-05** — `static_assert(sizeof(EngineSettings) <= 256)` in
   `ProjectSerializer.cpp`, and make `BuildArchive` fail loudly instead of writing a
   0-size settings section; move `AppendSection` into `namespace ProjectSerializer`
   (F-06).
4. **F-04/F-07/F-08** — descriptor-budget failure, portable log directory, refresh
   rate re-query + `nextFrameDeadline` reset.
5. **F-09/F-10/F-11** — key-cached dust sort, building-LOD prewarm/budget, gate the
   12 per-frame QPC reads.
6. **F-12/F-15/F-16/F-20** — delete the dead sources (`FoliageSystem`, `ProceduralAnimator`, `PathCache`) or remove them from the build;
   wire in or delete `ProceduralAnimator`.
7. **F-17** — one `DeterministicRng`, one zero-seed convention, adopt
   `ApproxEqual`.
8. Add `v22r_h02_tests` to CMake and re-run `tools\v22_verify.cmd` to confirm the
   33.3 ms / 16.6 ms budgets are unaffected and that no new crash file appears.

---

## 8. Methodology / coverage

* `dump1.txt`, `dump2.txt` and `dump3.txt` were read in full through the editor
  source set (engine `src\`, editor, tests, tooling, `docs\`); the vendored
  Dear ImGui (`imgui*.cpp/h`, `imstb_*`, `stb_image.h`, HTML/website, and the
  generated `.md` documentation) were scanned by pattern rather than line-by-line
  and produced no engine findings — no change is proposed there.
* Because the dumps proved stale (§0), **every** finding above was re-verified
  against the working tree; the F-items cite live line numbers. Dump line numbers
  are recorded in the parent session's notes only where they add provenance.
* No source file was modified by this review; the only files created are
  `docs\REVIEW_v22_h02.md` and `v22r_h02_tests.cpp`.

---

## 9. Later rounds (appendix) — file-I/O hardening and nav cache

### F-19 (MEDIUM-HIGH) `InteractiveWorldMap::LoadMap()` trusts every header field

```cpp
// src\World\Map\InteractiveWorldMap.cpp:80-96
bool InteractiveWorldMap::LoadMap(const std::string& filepath) {
    std::ifstream f(filepath, std::ios::binary);
    if (!f.is_open()) return false;
    uint32_t count;
    f.read(reinterpret_cast<char*>(&count), sizeof(count));   // no gcount() check
    m_icons.resize(count);                                    // count unbounded
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t labelLen;
        f.read(reinterpret_cast<char*>(&labelLen), sizeof(labelLen));
        m_icons[i].label.resize(labelLen);                    // labelLen unbounded
        f.read(&m_icons[i].label[0], labelLen);
        f.read(... type/id/position/rotation ...);             // no success checks
    }
    return true;                                              // always true
}
```

Defects: (a) `count` is never validated against the file size, so a 4-byte file
declaring `0xFFFFFFFF` icons requests a ~4 GB allocation — uncaught
`bad_alloc`/`length_error` and a hard crash on a truncated or hostile map file;
(b) the same for `labelLen` per icon (up to 4 GB each); (c) no `f.read()` result is
checked, so a truncated file yields icons with uninitialised `type/id/position/rotation`
while the function still returns `true` (integrity — the caller believes the map
loaded); (d) `SaveMap` (`:63-77`) writes no magic/version, so there is no way to
reject a foreign or corrupt file other than by size.

**Fix plan:** cap the icon count (`count <= kMaxIcons`, and check
`(fileSize - 4) / perIconMin >= count`), cap `labelLen` likewise, verify every
read (`if (!f || f.gcount() != expected) { m_icons.clear(); return false; }`),
add a `"AGMAP\x01"` magic + `u32` version to both save and load, and return the
actual result instead of `true`.

### F-20 (LOW) `PathCache` is dead code and is O(n) per operation

`src\World\Pathfinding\v22\GridNav.cpp:276-313` — the cache is a linear-scan
vector: `Lookup` (`:282-289`) is O(n) **and copies the whole path out**
(`:286`, the comment even documents the reallocation hazard), `Insert` (`:296-312`)
is O(n) for the duplicate scan plus O(n) `min_element` for eviction. Nothing in
`src\` constructs a `PathCache` (verified by grep: only the class definition and
its own methods), so it is currently unused.

**Fix plan:** either delete it, or back it with
`std::unordered_map<uint32_t, CacheEntry>` + an intrusive LRU list, and return a
`const std::vector<...>&` instead of copying. If it is kept, clamp
`maxEntries` at construction (the default `128` is already sane, but the
constructor accepts any `size_t` and `reserve`s it at `:277`).

### Round-by-round status

| Round | Focus | Result |
| --- | --- | --- |
| 1 | Full dump pass (`dump1` → `dump3`) | Source inventory, 285 files mapped, stale-dump meta-finding (§0) |
| 2 | PERF round 8 (`src\` + editor), one file per step | 9 perf items (§3) + F-11 |
| 3 | Security round 2 (asset loaders, serializers, editor/descriptor/pacing) | F-01…F-07, §4 |
| 4+ | Dead code, determinism, contracts, file-I/O hardening | F-08…F-18, F-19, F-20 (§5, §9); verified-fixed list (§0, §5) |
| Tests | New `v22r_h02_tests.cpp` | 8 groups, compiled + run green (§6) |

**Not covered (out of scope of this snapshot, unchanged from the previous audit
addendum):** the network/script/cloud code referenced by
`docs\AUDIT_v22.md` F-01…F-18 (`Othersource\`, `game\`) does not appear in
`dump1/2/3.txt`; that addendum cannot be re-verified from these dumps and its
findings should be treated as still open until a dump of those trees is provided.

---

## 10. Round 5 — text/asset parsers (final)

### F-21 (LOW, hardening) `WeaponTuningV22` value scanner is not size-bounded at the value

```cpp
// src\Gameplay\Weapons\v22\WeaponTuningV22.cpp:210-226
[[nodiscard]] const char* FindValue(const char* data, std::size_t size, const char* key) {
    ...
    while (lineEnd < size && data[lineEnd] != '\n' && data[lineEnd] != '\r') ++lineEnd;
    if (lineEnd - offset > keyLength + 1u && strncmp(data + offset, key, keyLength) == 0
        && data[offset + keyLength] == '=') {
        return data + offset + keyLength + 1u;     // points *inside* [0,size)
    }
```
```cpp
// :240-248  ReadText
while (value[length] != '\0' && value[length] != '\n' && value[length] != '\r') ++length;   // unbounded
```
```cpp
// :254-265  ReadFloat -> std::strtof(value, &end)                                 // unbounded
```

The line scan is bounded by `size`, but the returned value pointer is **not**
guaranteed to be followed by a `'\0'` or a newline inside the buffer. When the
final line of a payload is `key=value` with no terminator, `ReadText` and
`strtof` read past the end of the caller's buffer.

**Fix plan:** return the value length with the pointer
(`const char* FindValue(const char*, std::size_t, const char*, std::size_t& valueLength)`),
or only accept a match whose line terminates inside the buffer
(`if (lineEnd >= size) continue;`), and replace `strtof` with a bounded parse that
also validates no trailing garbage. Currently benign: `DeserializeWeaponDef`
(`:778`) has no `src\` call site and the tests hand it `std::string` data, which
is NUL-terminated.

### Verified-good (no action)

| Area | Evidence |
| --- | --- |
| `WeaponTuningV22.cpp:230-250` | `ReadText` clamps `length >= outCapacity` and NUL-terminates — correctly bounded |
| `ReHumanMesh.cpp:145-151` | OBJ-style `vi/vti/vni` indices are range-checked against the source arrays |
| `ReHumanMesh.cpp:447-451` | `ringVertices[ring - 1]` is safe: the loop starts at `ring = 1` |
| `ReHumanPhysics.cpp:70-136` | Verlet hair step is allocation-free and clamps non-finite results back to the rest pose |
| `SceneSerializer.cpp:53-130`, `:534-545` | remains the reference pattern for bounded binary reads (`CanRead`/`Remaining`/`isfinite`) |
| `EditorWorkspace.h:336-338` | `char texBuf[256]; strncpy(..., sizeof-1); texBuf[sizeof-1] = '\0';` — properly terminated |
| `EditorWorkspace.h:517-519`, `:564-601` | drag-drop payloads copy `DataSize` bytes sized by ImGui, and the texture path is validated by `IsTextureFile` |
| `src\` determinism | no `rand()`, `srand()`, `random_device`, `mt19937`, `time()`, `GetTickCount()` anywhere in the tree (all three dumps grepped); only `steady_clock` in the editor layer |

### Closure

Rounds 1-5 are complete: the source inventory (285 files) is mapped, perf and
security rounds are done, dead code and determinism are catalogued, the two new
asset-loader/map-loader holes (F-02/F-03/F-19) and the crash-handler overflow
(F-01) are the actionable items, and `v22r_h02_tests.cpp` gives regression cover
for the serializer, atmosphere, RNG and secondary-motion contracts. Remaining
work is the ordered fix plan in §7 plus re-dumping the `Othersource\`/`game\`
trees so the previous security addendum can be re-verified.




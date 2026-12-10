# AG3D v22 Audit Review — MILESTONE m04: src\Core (Round 1) + Security (Round 2) + Summary (Round 3+)

**Scope:** Read-only audit of `F:\AG3D\AG3dC++\src\Core` — all 14 files (AGMath.h, EngineTypes.h, EngineSettings.h/.cpp, QualityPresets.h/.cpp, RockstarCamera.h/.cpp, SpatialSpline.h/.cpp, SceneSerializer.h/.cpp, ProjectSerializer.h/.cpp), one file per step. Plus m01 follow-up verification and cross-area checks. No source files modified; this report and `v22r_m04_tests.cpp` are the only outputs.

**Source data:** `Release/dumps/dump1.txt`, `dump2.txt`, `dump3.txt` (full file index; engine + security-relevant sections read; vendored Dear ImGui/stb blocks excluded by scope). Live tree verified to match the dump snapshot (identical file set under `src\Core`).

**Prior reviews:** `docs\REVIEW_v22_m01.md` (crash root-cause S1, security F-01..F-18, determinism V1..V5).

---

## 1. ROUND 1 — CORE FINDINGS (ranked)

| ID | Sev | Finding | Location | Fix plan |
|----|-----|---------|----------|----------|
| **M04-1** | **HIGH** | **SpatialSpline is discontinuous and violates its own contract.** `PointOnSegment` seg 0 uses `p0=p1=P0, p2=P2, p3=P3` → the first segment ends at **P2**, while segment 1 starts at **P1** (`p1=p[seg]`): the curve jumps backwards at every interior knot. Last-segment branch (`p2=p[last]`, `p1=p[last-2]`) mirrors the bug. Additionally `SegmentCount()` returns `2*(n-1)` while `Evaluate`/`Tangent` use `(n-1)` subintervals, and `GetSegment` returns the same point pair for `i=0` and `i=1`. Header promises "the spline will pass through all intermediate points". | `src/Core/Spline/SpatialSpline.cpp:161-201, 203-237, 21-66, 125-143`; `SpatialSpline.h:29-31,48-49` | One segment model everywhere: segment count `n-1`, seg i = Catmull-Rom over `P[i-1..i+2]` with clamped ends (`p0 = P[max(i-1,0)]`, `p3 = P[min(i+2,n-1)]`); delete the special-case branches; make `SegmentCount()` return `n-1`; `GetSegment(i)` returns `Evaluate(i/(n-1))`/`Evaluate((i+1)/(n-1))`. Regression: `v22r_m04_tests.cpp` SS-1b/SS-5 flip to hard Checks. |
| **M04-2** | **HIGH** | **Raw `memcpy` of the whole `EngineSettings` struct into .agproj (m01 F-15b, still open).** Struct has padding (bool/int/float mix) → (a) archive bytes non-deterministic run-to-run (violates the determinism contract), (b) no versioning/validation: any ≥sizeof blob is memcpy'd in — garbage bools/NaN floats silently accepted, (c) any layout change silently corrupts saved projects. | `src/Core/ProjectSerializer/ProjectSerializer.cpp:591-606`; struct: `src/Core/EngineSettings/EngineSettings.h:12-106` | Serialize field-by-field (reuse `QualityPresets` AppendFloat/Parse style); validate bools ∈{0,1}, floats finite on load; add a payload version + `sizeof` guard. Test: `PS-1` KnownIssue. |
| **M04-3** | **HIGH** | **`LoadEngineSettings` crashes on malformed input (m01 F-15, still open).** 31 uncaught `std::stoi`/`std::stof` sites — an empty or non-numeric value (e.g. `rendering.fov:`) throws `std::invalid_argument` → `std::terminate`. Also `val.front()` on an empty value is UB (L264), and the cascade-split parser writes a wrong index for 1-3-element arrays (`[0.1,0.2,0.3]` lands in slot 2) and throws on `[]`. No value validation at all (negative fov, `target_fps=0`, `fixed_time_step=0` accepted). | `src/Core/EngineSettings/EngineSettings.h:246-306` (31 sites), `:262-273` | Port `QualityPresets.cpp`'s strict parsers (`ParseIntValue`/`ParseFloatValue`/`ParseBoolValue`, L165-208): any garbage → reject line or fail load, never throw; clamp into physical bounds. Tests: F-15/ENG-2 KnownIssues. |
| **M04-4** | **MED** | **`RockstarCamera` is a non-linking stub.** `RockstarCamera.cpp` is 3 lines; all 7 declared methods (`Initialize`, `Update`, `SetTarget`, `UpdateOrbit`, `HandleCollision`, `UpdateDynamicFOV`, `CalculateOrbitPosition`) have no definition → LNK2019 on first use. Members `m_position/m_target/m_rotation/m_last_valid_position` are POD without initializers and `RockstarCamera() = default` → indeterminate values if ever used (UB). Also `#define M_PI` macro pollutes every includer. | `src/Core/RockstarCamera/RockstarCamera.cpp:1-3`; `RockstarCamera.h:30,38-42,76-89` | Either implement the declared API (deterministic, tested) or delete the component. Replace `#define M_PI` with `kPi` from AGMath.h; give POD members default initializers. |
| **M04-5** | **MED** | **Untrusted `count` → `reserve()` with no absolute caps; payload up to 4 GiB.** All 9 `Deserialize*` guards are ratio-only (`count > size/28u` etc.); a crafted 500 MB section yields `reserve(62.5M × ~88 B)` → `std::bad_alloc` crash. `LoadArchive` has no `kMaxFileBytes` cap (only `uint32_t` range check), unlike `SceneSerializer` (2 GiB + `kMaxEntities`-style absolute caps). | `src/Core/ProjectSerializer/ProjectSerializer.cpp:109,140,178,218,252,284,314,343,372` (reserve), `:448-494` | Add absolute per-section caps (e.g. 1M entries); cap file at 2 GiB; wrap section decode in try/catch or grow incrementally. |
| **M04-6** | **MED** | **Silent EngineSettings truncation trap.** `BuildArchive` serializes settings into a 256-byte stack buffer; `sizeof(EngineSettings)` is 204 today. When settings grow past 256, `SerializeEngineSettingsPayload` returns 0 and `BuildArchive` writes an **empty EngineSettings section with no error** — silent project-data loss (same class as m01 §6). | `src/Core/ProjectSerializer/ProjectSerializer.cpp:568-570, 591-596` | `static_assert(sizeof(EngineSettings) <= 256)` + runtime check: `bytes_written == 0 → return {} or assert`; make the buffer `sizeof(EngineSettings)`. Tripwire test added. |
| **M04-7** | **MED** | **`SplineEvent` stores no time and `AddEvent` "sorts" with `return false`.** `Events()` cannot be "sorted by time" (header promise) — event times are discarded entirely. | `src/Core/Spline/SpatialSpline.cpp:145-155`; `SpatialSpline.h:13-23,57-58` | Add `float time` to `SplineEvent`, store it, sort by `(time, insertion order)`. |
| **M04-8** | **LOW** | **`QueryRadius` semantics are broken.** No input point parameter; it samples the spline and keeps samples within `radius` of the raw control-point *midpoint* (not a tube query); can return a count larger than `out_points.size()` while writing only the first ones (undocumented truncation). | `src/Core/Spline/SpatialSpline.cpp:96-123`; `SpatialSpline.h:43-46` | Redesign API: `QueryRadius(point, radius, out)` returning world points within the tube; document truncation or return required size. |
| **M04-9** | **LOW** | **Mixed handedness trap in AGMath.** `MatrixLookAt` builds a right-handed view basis (row 2 = `-forward`, view z of points in front is negative) while `MatrixPerspectiveFov` is D3D left-handed (+Z forward, depth [0,1]). Their composition maps every visible point behind the near plane (`w<0`). Zero callers today (`EditorApp` uses `XMMatrixLookAtLH`/`XMMatrixPerspectiveFovLH`), but the pair is a public API foot-gun violating the LH contract. | `src/Core/Math/AGMath.h:430-449` vs `:451-466` | Make `MatrixLookAt` LH (`right = Cross(up, forward)`, row 2 = `+forward`); add a composition regression test. |
| **M04-10** | **LOW** | No near/far sanity in `MatrixPerspectiveFov`/`MatrixOrthographic`: `near ≤ 0` or `far ≤ near` → inf/NaN into downstream math. | `src/Core/Math/AGMath.h:452-479` | Clamp/guard like `verticalFov`/`aspect` already are. |
| **M04-11** | **LOW** | `ParseQualityPreset` commits already-parsed fields to `out` even when it returns false (parse-into-`out`, clamp, then `return ok`), inconsistent with `TryGetQualityPreset` semantics. | `src/Core/EngineSettings/v22/QualityPresets.cpp:341,411` | Parse into a temp; commit only on success. |
| **M04-12** | **LOW** | `SaveEngineSettings` writes floats at default 6-digit precision → round-trip is not bit-exact (`OpenWorldProject.cpp:1579` does this correctly with `max_digits10`). | `src/Core/EngineSettings/EngineSettings.h:151-231` | Use `max_digits10` or the shortest-round-trip formatter from QualityPresets. |
| **M04-13** | **LOW** | Zero value validation in `LoadEngineSettings` (fov<0, aspect 0, `fixed_time_step=0` → downstream div-by-zero, negative counts). Loader returns true for anything readable. | `src/Core/EngineSettings/EngineSettings.h:233-315` | Clamp every field into physical bounds after parse. |
| **M04-14** | **LOW** | **AGSC has no integrity checksum** — a single flipped bit inside a float payload loads silently with altered data (only trailing-size and structural checks exist). | `src/Core/SceneSerializer.cpp:669-697` | Add a CRC32/xxHash of the payload at v5; reject mismatch. |
| **M04-15** | **LOW** | Entity float ranges unvalidated on load: negative `audioRadius`, `containerFill > containerCapacity`, zero `scale`, non-normalized `tint` all accepted. | `src/Core/SceneSerializer.cpp:485-497` | Add range checks next to the existing `containerType` check. |
| **M04-16** | **LOW** | `ProjectSerializer` writers don't validate float finiteness (`BinaryWriter::F32` is a raw copy) — NaN/inf propagate into archives, unlike `SceneSerializer`'s `Writer::F32` (L51-57) which flags non-finite. | `src/Core/ProjectSerializer/ProjectSerializer.cpp:34` | Mirror the `valid` flag. |
| M04-17 | INFO | Preset `static_assert` table skips SeriesS (`kPresets[3]`) — the pow2/min checks have a hole (value is fine: 1024). | `src/Core/EngineSettings/v22/QualityPresets.cpp:45-48` | Add the index-3 asserts. |
| M04-18 | INFO | `DeterministicRng::NextInt` modulo bias; `NextFloat01` has 24-bit resolution (documented); xorshift32 must never be seeded 0 (handled). | `src/Core/Math/AGMath.h:872-907` | Optional: Lemire rejection. |
| M04-19 | INFO | Duplicate section IDs are accepted by `LoadArchive`; `FindSectionPayload` silently returns the first match. | `src/Core/ProjectSerializer/ProjectSerializer.cpp:481-491, 512-525` | Reject duplicates on load. |

**Per-file status (14 files):**

| File | Status |
|------|--------|
| `Math/EngineTypes.h` | Clean (trivial PODs; note: `Vector3` etc. live in the **global** namespace, not `ag3d`). |
| `Math/AGMath.h` | Good quality; M04-9, M04-10, M04-18. |
| `EngineSettings/EngineSettings.h` | **M04-3, M04-12, M04-13** (loader hardening). `.cpp` is an intentionally empty TU. |
| `EngineSettings/v22/QualityPresets.h/.cpp` | Best-in-repo parse hardening; M04-11, M04-17 only. |
| `RockstarCamera/RockstarCamera.h/.cpp` | **M04-4** (stub, does not link). |
| `Spline/SpatialSpline.h/.cpp` | **M04-1, M04-7, M04-8, SS-6** (constructor discards a single point → `m_points` empty). |
| `SceneSerializer.h/.cpp` | Well-hardened (bounds-checked Reader, absolute caps, magic/version/payload-size/trailing checks, AGPAK overlap detection); M04-14, M04-15 only. |
| `ProjectSerializer/ProjectSerializer.h/.cpp` | m01 TODO fixed (all 10 sections written + round-trip verified); **M04-2, M04-5, M04-6**, M04-16, M04-19. |

---

## 2. m01 FOLLOW-UP STATUS (CORE subset)

| m01 item | Status |
|----------|--------|
| F-15 `std::stoi/stof` uncaught in `.agproj`/settings parsing | **OPEN** → M04-3 (EngineSettings.h); ProjectSerializer itself now uses only binary readers (fixed). |
| F-15 raw POD `memcpy` of EngineSettings | **OPEN** → M04-2. |
| §6 `ProjectSerializer.cpp:86-95` TODO — nine sections not written, `.agproj` silently loses scene content | **FIXED** — `BuildArchive` writes all 10 count-prefixed sections; round-trip verified by `v22r_m04_tests.cpp`. |
| V3 four duplicate `DeterministicRng` classes | **OPEN** — `AGMath.h:872`, `AI/AIMath.h:142`, `Gameplay/Weapons/GameplayMath.h:181`, `Environment/Atmosphere/AtmosphereMath.h:236`. |
| V4 `ApproxEqual` zero call sites | **OPEN** — definition only at `AGMath.h:73`. |
| §8 missing CMake libs (SettingsV22 etc.) | **FIXED for CORE** — `ProjectSerializer` (CMakeLists.txt:231), `SpatialSpline` (:244), `QualityPresets` (:279) all have library targets. New: `v22r_m04_tests` target not yet added (see Round 3). |

---

## 3. ROUND 2 — SECURITY (CORE attack surface)

Trust model: `.agproj`/`.agsc`/`.agpak`/settings INI are user-editable or semi-trusted; Release build has asserts compiled out.

| Priority | Item | Evidence |
|----------|------|----------|
| **P0** | Replace raw `memcpy` EngineSettings payload with validated field-wise codec (unvalidated garbage → NaN/garbage config into the renderer; nondeterministic padding bytes). | `ProjectSerializer.cpp:594,604` (M04-2) |
| **P0** | Contain the 31 uncaught `stoi/stof` in settings load (remote/user-editable file → `std::terminate`). | `EngineSettings.h:246-306` (M04-3) |
| **P1** | Absolute count caps + 2 GiB file cap + allocation guard in ProjectSerializer (crafted archive → `bad_alloc` abort). | `ProjectSerializer.cpp:109-372,448-494` (M04-5) |
| **P1** | Silent-empty EngineSettings section when `sizeof(EngineSettings) > 256` (data loss without error). | `ProjectSerializer.cpp:568-570` (M04-6) |
| **P2** | AGSC integrity checksum (silent bit-flip acceptance). | `SceneSerializer.cpp:669-697` (M04-14) |
| **P2** | Entity field range validation; duplicate-section rejection; float finiteness in agproj writers. | `SceneSerializer.cpp:485-497`; `ProjectSerializer.cpp:34,490` (M04-15/16/19) |

**Sound patterns to keep (verified by tests):** `SceneSerializer`'s bounds-checked `Reader::Has()` on every read, absolute `kMax*` caps, magic+version+payload-size+trailing-data gates, `Writer::F32` finiteness flag, AGPAK name-uniqueness + sorted-range overlap detection; `QualityPresets`' strict parsers, physical clamps, sanitized names, shortest-round-trip floats. These two files are the templates the rest of Core should copy.

---

## 4. ROUND 3+ — UNTIL EXHAUSTED (Short)

1. **CMake:** add `v22r_m04_tests` target (sources: `v22r_m04_tests.cpp` + `SceneSerializer.cpp` + `ProjectSerializer.cpp` + `QualityPresets.cpp` + `SpatialSpline.cpp`; include roots `AG3dC++`, `AG3dC++\src`) and wire into ctest.
2. **SpatialSpline rewrite** (M04-1): single segment model; add event times; keep `Evaluate(0)/Evaluate(1)` endpoint guarantees.
3. **Unify RNG** (m01 V3): make `AIMath/GameplayMath/AtmosphereMath` alias `ag3d::DeterministicRng`; adopt `ApproxEqual` for computed float predicates (m01 V4).
4. **RockstarCamera:** implement or delete (M04-4); no other Core file declares symbols it does not define.
5. **Settings INI:** one hardened parse path for EngineSettings + QualityPresets (shared helpers), physical-bound clamps everywhere (M04-3/13).
6. **Archive hygiene:** AGSC checksum (v5), agproj float finiteness + duplicate-section rejection, `uint64` section offsets when >2 GiB packages become possible.
7. **Cross-area note:** dumps fully indexed; no additional Core-scope defects found outside the table above; vendored Dear ImGui/stb code excluded by scope (upstream-maintained).

---

## 5. TEST SUITE (deliverable 2)

`F:\AG3D\AG3dC++\v22r_m04_tests.cpp` (new file, ~1150 lines, standalone `main()`, repo `Check()` conventions):

- **Result: all `Check()` assertions pass, exit 0; 10 audit defects documented as machine-checked `KNOWN-ISSUE` lines** (they flip to hard Checks automatically once fixed).
- Coverage: AGMath scalars/vectors/quaternion/matrices/intersections/RNG-hash (incl. the RH-view/LH-projection semantics and non-normalized ray-AABB world-unit distance); QualityPresets (bounds, ordering, CI lookup, bit-exact serialize→parse round-trip, malformed values, clamps, name sanitizing); EngineSettings (save/load round-trip, precision, malformed-value behavior); SpatialSpline (endpoints, knots, continuity, events, degenerate inputs); SceneSerializer (full-scene binary round-trip incl. buildings/traffic/lots, magic/version/size/truncation rejection, single-bit corruption, mesh/texture codecs, AGPAK round-trip + duplicate-name + crafted overlapping ranges); ProjectSerializer (10-section round-trip, v1 legacy, unknown version, bad magic, out-of-range section offsets, duplicate sections, settings-payload traps incl. `sizeof(EngineSettings) <= 256` tripwire).
- Build & run (same recipe as `tools\v22\compile_v22_tests.cmd`, VS 2022/2026 vcvars64):
  `cl /nologo /std:c++20 /EHsc /W3 /O2 /I F:\AG3D\AG3dC++ /I F:\AG3D\AG3dC++\src v22r_m04_tests.cpp src\Core\SceneSerializer.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp src\Core\EngineSettings\v22\QualityPresets.cpp src\Core\Spline\SpatialSpline.cpp`

---

**Report written to:** `F:\AG3D\AG3dC++\docs\REVIEW_v22_m04.md`
**Tests written to:** `F:\AG3D\AG3dC++\v22r_m04_tests.cpp`
**Auditor:** AG3D audit agent m04 (read-only)
**Date:** 2026-12-10
**Source dumps:** `Release/dumps/dump1.txt, dump2.txt, dump3.txt` (full index + engine/security sections; CORE audited from the identical live tree)

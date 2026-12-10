# AG3D v22 e04 Review Report

**Scope:** CORE round 3 - `AG3dC++\src\Core` (all 14 files), plus full dump
re-read (`Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt` - 46,626 /
49,059 / 51,731 lines, 257 embedded files inventoried and diff-verified
against disk) and a security pass over the Core load surfaces.
**Test artifact:** `AG3dC++\v22r_e04_tests.cpp` (new, standalone; 135 checks,
9 documented contract deviations).
**Report file:** `Release\docs\REVIEW_v22_e04.md` (this file only).

## Dump coverage note

The three dumps are an older snapshot of the tree: 227 of 257 embedded files
match disk modulo trailing-newline artifacts; ~30 files drift heavily
(`src\Editor\EditorApp.cpp` ~27k diff lines, `src\PCG\CityRoadGridGenerator.cpp`
~3.9k, `src\Core\SceneSerializer.cpp` ~1.9k, `src\Core\Math\AGMath.h` ~1.8k).
All findings below cite the **current on-disk files** (authoritative).

## Findings (CORE round 3)

### S1 (HIGH) - SpatialSpline: both curve endpoints skip control points
- File: `src\Core\Spline\SpatialSpline.cpp:168-173` (first segment) and
  `:174-180`, `:206-210`, `:211-217` (last segment), both in
  `PointOnSegment` and `TangentOnSegment`.
- The Catmull-Rom basis used here interpolates `P(0)=P1`, `P(1)=P2`.
  - First segment clamp sets `(P0,P1,P2,P3) = (p0, p[0], p[2], p[3])` - it
    drops `p[1]`, so segment 0 interpolates `p[0] -> p[2]`. The correct
    clamped window is `(p[0], p[0], p[1], p[2])`.
  - Last segment clamp sets `(p[n-3], p[n-2], p[n-1], p[n-1])` - it assigns
    the clamp to `P3`, but `P(1)=P2`, so the final segment interpolates
    `p[n-2] -> p[n-1-1]` and the curve **never reaches the last control
    point** (`Evaluate(1)` returns `p[n-2]`). The correct window is
    `(p[n-3], p[n-2], p[n-1], p[n-1])` with `P2 = p[n-1]`, i.e. clamp must
    extend `P2`, not `P3`.
- Verified by `v22r_e04_tests` (`Evaluate(1)` and `ClosestTime` checks fail).
- Fix plan: in both branches set the missing neighbour by *extending the
  inner window*: first segment `(p[0], p[0], p[1], p[2])`; last segment
  `(p[n-3], p[n-2], p[n-1], p[n-1])`. Add regression checks that
  `Evaluate(0)==p[0]`, `Evaluate(k/(n-1))~=p[k]`, `Evaluate(1)==p[n-1]`.

### S2 (MEDIUM) - SpatialSpline::AddEvent discards the event time
- File: `src\Core\Spline\SpatialSpline.cpp:145-155`; header contract at
  `src\Core\Spline\SpatialSpline.h:54-58`.
- `AddEvent(t, type)` validates `t in [0,1]` and then stores only `{type}`;
  `SplineEvent` has no time field. `Events()` is documented "all events
  sorted by time" but the sort comparator is `return false; // placeholder`,
  so no ordering ever happens and the validated time is lost.
- Fix plan: add `float time` to `SplineEvent` (or a parallel array), store
  `t`, sort by `(time, insertion order)`; keep the API stable.

### S3 (MEDIUM) - SpatialSpline::QueryRadius does not match its contract
- File: `src\Core\Spline\SpatialSpline.cpp:96-123`; header at
  `src\Core\Spline\SpatialSpline.h:43-46`.
- Documented as a "tube search" around the spline, but the function takes no
  query point: it samples the spline and tests each sample against its own
  segment midpoint. Output is meaningless for callers. Additionally it
  increments `count` even when `count >= out_points.size()` and returns that
  inflated count (verified: returns 15 into a 2-element span).
- Fix plan: either change the signature to
  `QueryRadius(const Vector3& point, float radius, ...)` and test world
  points against the tube, or delete the function. Clamp the return value to
  `out_points.size()` and report "written" vs "matched" counts.

### S4 (MEDIUM) - SpatialSpline segment bookkeeping is inconsistent
- File: `src\Core\Spline\SpatialSpline.cpp:15` (constructor),
  `:125-143` (`GetSegment`); header doc at
  `src\Core\Spline\SpatialSpline.h:48-52`.
- Constructor sets `m_segments = 2 * (n-1)` while `Evaluate`/`Tangent` map
  `t` across `(n-1)` segments. `GetSegment(i)` maps `pidx = i / 2`, so
  indices 0/1 both return point pair 0 (duplicates) and only the first half
  of the documented range is covered; indices in `[n-1, 2(n-1))` return
  zero vectors (verified in tests).
- Fix plan: set `m_segments = (n == 2 ? 1 : n - 1)` to match `Evaluate`,
  and use `pidx = i` in `GetSegment`. Document the segment count in the
  header comment.

### A1 (HIGH) - AGMath: MatrixLookAt / MatrixPerspectiveFov handedness mismatch
- File: `src\Core\Math\AGMath.h:430-449` vs `:451-466`.
- `MatrixLookAt` builds a right-handed view matrix (row 2 = `-forward`,
  `m[2][3] = +Dot(forward, eye)`), i.e. camera looks down **-Z in view
  space**. `MatrixPerspectiveFov` is documented "+Z forward in view space,
  depth [0,1]" (D3D LH style). Combined, points in front of the camera get
  negative view-Z, negative clip-W, and a depth outside [0,1] (both test
  directions fail in `v22r_e04_tests`).
- Mitigating factor: no in-repo consumer combines these two today (the
  renderer/editor build their own matrices), but the math library ships the
  trap.
- Fix plan: pick one contract. Either make `MatrixLookAt` LH (+Z forward,
  row 2 = `+forward`, `m[2][3] = -Dot(forward, eye)`), matching the
  documented engine convention (Y-up, left-handed), or flip
  `MatrixPerspectiveFov` to RH (depth [-1,1] style). Add the
  view*proj depth round-trip test from `v22r_e04_tests.cpp` as a permanent
  regression test.

### A2 (MEDIUM) - AGMath: projection matrices lack near/far sanity guards
- File: `src\Core\Math\AGMath.h:452-466` (perspective), `:468-479` (ortho).
- `MatrixPerspectiveFov(near==far)` (or near>=far) divides by zero and
  silently produces inf (MSVC C4723 fires on the exact lines during the
  test build); a NaN verticalFovRadians propagates unguarded.
- Fix plan: `if (!(nearPlane > 0.0f) || !(farPlane > nearPlane))` return
  `MatrixIdentity()` (or clamp), mirroring the existing fov/aspect clamps.

### A3 (LOW) - AGMath::MoveTowards moves away from target on negative delta
- File: `src\Core\Math\AGMath.h:43-48`.
- With `maxDelta < 0`, `std::abs(target-current) <= maxDelta` is false and
  `copysign(maxDelta, ...)` pushes *away* from the target.
- Fix plan: `maxDelta = std::abs(maxDelta)` or early-return `current`.

### E1 (HIGH, security/robustness) - LoadEngineSettings throws on malformed input
- File: `src\Core\EngineSettings\EngineSettings.h:246-310`.
- Every numeric branch calls `std::stoi`/`std::stof` on file text with no
  try/catch. `rendering.fov:abc` -> `std::invalid_argument`;
  `shadows.cascade_count:99999999999999999999` -> `std::out_of_range`;
  an empty value after the colon throws as well. A corrupt or hand-edited
  `settings.ini` aborts the process at load (verified via test harness
  catch). Also `EngineSettings.h:264` `val.front()` on an empty value is UB
  for the line `shadows.cascade_split:`.
- Fix plan: wrap each numeric parse in a helper
  `ParseIntOr(bool& ok, ...)` / `ParseFloatOr(...)`; on any malformed value
  return false (and keep defaults for the whole file), or use
  `std::from_chars` (locale-free, non-throwing). Guard `val.empty()`
  before `front()`.

### E2 (MEDIUM) - EngineSettings persistence round-trip is lossy and locale-dependent
- File: `src\Core\EngineSettings\EngineSettings.h:151-231` (save),
  `:233-315` (load).
- Save writes floats with `operator<<` default precision (6 significant
  digits): values such as `aspect_ratio` do not round-trip bit-exactly,
  violating the engine determinism contract for persisted state. Stream
  formatting also depends on the global C++ locale (decimal separator), so
  files are not portable. Write errors after open (disk full) still return
  true.
- Fix plan: reuse the `AppendFloat` shortest-round-trip formatter from
  `src\Core\EngineSettings\v22\QualityPresets.cpp:139-153` ( snprintf +
  strtof verification) and write with the classic locale; check
  `f.good()` before returning true.

### E3 (LOW) - EngineSettings: no post-load validation
- File: `src\Core\EngineSettings\EngineSettings.h:233-315`.
- `target_fps = 0`, `physics.max_substeps = 0`, absurd `max_anisotropy`
  etc. are accepted verbatim and flow into systems.
- Fix plan: clamp after load (reuse the QualityPresets bounds philosophy).

### Q1 (LOW) - ParseQualityPreset mutates `out` even when it returns false
- File: `src\Core\EngineSettings\v22\QualityPresets.cpp:340-412`.
- On a malformed key the function returns false but `out` already received
  every successfully-parsed field (and was clamped). Header documents
  "Recognized keys overwrite only the matching fields" but does not promise
  untouched-on-failure; conservative callers expect it.
- Fix plan: parse into a local, commit to `out` only when `ok` is true.

### PS1 (MEDIUM, ABI/security) - EngineSettings archive section is a raw memcpy blob
- File: `src\Core\ProjectSerializer\ProjectSerializer.cpp:591-606`.
- `SerializeEngineSettingsPayload` = `memcpy(sizeof(EngineSettings))` with
  no internal version tag; `DeserializeEngineSettingsPayload` memcpy's file
  bytes straight into the struct. Consequences: adding/reordering any
  EngineSettings field silently corrupts every existing .agproj; bool
  fields can be loaded with values other than 0/1 (UB when read); struct
  padding bytes are written uninitialized. This sits inside an otherwise
  carefully field-serialised format.
- Fix plan: field-wise serialization of EngineSettings (the format already
  has the machinery), with a `settings_payload_version` u32 prefix; reject
  mismatched versions instead of guessing.

### PS2 (LOW) - BuildArchive silently writes a 0-size EngineSettings section
- File: `src\Core\ProjectSerializer\ProjectSerializer.cpp:568-570, 591-596`.
- `SerializeEngineSettingsPayload` returns 0 when the struct outgrows the
  256-byte stack buffer; `BuildArchive` appends the empty result without an
  error path.
- Fix plan: static_assert(sizeof(EngineSettings) <= 256) or heap buffer +
  explicit failure.

### PS3 (LOW) - LoadArchive has no whole-file size cap
- File: `src\Core\ProjectSerializer\ProjectSerializer.cpp:445-499`.
- Unlike SceneSerializer (2 GiB cap), a ~3.9 GiB .agproj is fully loaded
  into RAM; payload offsets are uint32 so a >4 GiB file would silently
  truncate in AppendVector (`:393`) on save.
- Fix plan: reject `fileSize > kMaxFileBytes` (align with SceneSerializer)
  and guard `payload.size() <= uint32 max` in AppendVector/AppendSection.

### SS1 (MEDIUM-HIGH, security/DoS) - SceneSerializer: allocation amplification on declared counts
- File: `src\Core\SceneSerializer.cpp:500-513` (roads),
  `:515-533` (city lots), `:617-644` (building impacts).
- Per-item limits (`kMaxPoints=1e6`, `kMaxRoads=100k`, `kMaxCityLots=250k`,
  `kMaxBuildingImpacts=1e6`) are checked individually and the target
  vector is `resize`d **before** any element is read. A hostile ~1 MB AGSC
  declaring 100k roads x 1e6 points demands terabytes of allocation before
  the reader fails mid-stream (bad_alloc/OOM). The traffic-lane path does
  this correctly with a running `totalLanePoints` bound
  (`:592-608`); roads/lots/impacts do not.
- Fix plan: accumulate a running total per category and reject when
  `total * sizeof(element) > reader.Remaining()` (exactly the lane-spline
  pattern); alternatively stream-read into `reserve`d vectors without
  pre-resize.

### SS2 (LOW) - SceneSerializer: save/load validation asymmetry
- File: save `src\Core\SceneSerializer.cpp:380-394` vs load `:617-644`.
- `SerializeScenePayload` accepts `building.style > 13` and negative
  `floors` (written as u32), which `DeserializeScenePayload` rejects - a
  document can be saved and then never load again.
- Fix plan: apply the same `style <= 13`, `floors in [0,256]` checks on
  save (and return false from SaveScene).

### RC1 (LOW) - RockstarCamera: declared members defined nowhere
- Files: `src\Core\RockstarCamera\RockstarCamera.h:38-74` declares
  `Initialize`, `Update`, `UpdateOrbit`, `HandleCollision`,
  `UpdateDynamicFOV`, `CalculateOrbitPosition`;
  `src\Core\RockstarCamera\RockstarCamera.cpp` is an include-only stub.
- Nothing in the tree calls them (module is dead), but the first caller
  gets LNK2019. Also `#define M_PI` in a public header
  (`RockstarCamera.h:30`) pollutes every includer.
- Fix plan: implement or delete the class; replace the macro with a
  constant.

## Test results (v22r_e04_tests.cpp)

Build: `cl /std:c++20 /EHsc /O2 /I src` + SceneSerializer.cpp +
ProjectSerializer.cpp + QualityPresets.cpp + SpatialSpline.cpp.
Result: **135 checks, 9 failures** - every failure is an intentional
documentation of a finding above:
A1 (2 checks), A2 (1), S1 endpoint (Evaluate(1) + ClosestTime, 2),
S4 (2), S3 (1), E1 (1).
All other Core contracts pass: deterministic RNG, ray/AABB/sphere/plane,
capsule overlap, AGSC save/load round-trip with entities/roads/lots/lane
splines/buildings, corrupt-magic/version/truncation/trailing-garbage/
absurd-count rejection, NaN rejection on save, mesh/texture encode-decode
incl. stride and row-pitch validation, AGPAK round-trip + duplicate-name +
overlap rejection, agproj v2 round-trip (all 9 typed sections +
EngineSettings), legacy v1 load, unknown-version and bad-section-range
rejection, QualityPresets table bounds + bit-exact round-trip + malformed
rejection + unknown-key tolerance + NaN clamping.

## ROUND 2 - Security pass (Core load surfaces + consumers)

Untrusted inputs reaching Core code: `.AGSC` scenes, `.AGPAK` packages,
`.agproj` archives, `settings.ini`, preset INI text. Serialization itself is
strongly hardened (bounds-checked Reader, magic+version+exact-size headers,
strict trailing-byte checks, AGPAK overlap detection, agproj section-range
validation, per-section count guards in ProjectSerializer). Gaps, in priority
order:

### SEC-1 (MEDIUM) - resolveAsset accepts arbitrary absolute/UNC paths from the scene
- Files: `src\Editor\EditorApp.cpp:5572-5603` (resolveAsset), applied to
  untrusted scene strings at `:5613-5614`.
- The first branch `if (assetPath.empty() || fs::exists(assetPath)) return
  true;` passes any **existing** path verbatim - including absolute
  (`C:\...`), UNC (`\\server\share\...`) and `..\`-escaping relative paths.
  A crafted AGSC therefore directs the editor's model/texture loaders at
  arbitrary files (arbitrary-file-read surface, widened by whatever
  ModelImporter accepts). AGPAK references are correctly constrained to bare
  filenames (`:5554-5559`) - entity paths get no equivalent check.
- Fix plan: require entity asset paths to be relative and free of
  `..`/drive/UNC components (mirror the AGPAK-reference check), and resolve
  them only against the scene directory or the package cache.

### SEC-2 (LOW) - Cache file extension is taken from scene data
- File: `src\Editor\EditorApp.cpp:5589-5591`.
- The extracted-asset cache name is `hash + path(assetPath).extension()`.
  The name itself is hash-bound (no traversal), but the extension is
  attacker-chosen text (e.g. `.exe`-adjacent confusion, overly long tails).
  Content comes from the AGPAK, so this is a low-risk hygiene issue.
- Fix plan: whitelist extensions (`fbx/obj/png/...`) or derive the extension
  from the detected format, not the string.

### SEC-3 (INFO) - Corroboration with prior rounds
- `v22r_b20_tests.cpp:1219-1315` already documents the same EngineSettings
  defects found here (BUG-D1 lossy round trip = E2; BUG-D2b/D3 throwing
  loader = E1), confirming E1/E2 are known-open regressions, not fixed.

Security verdict: no memory-unsafety found in Core parsing (all reads
bounds-checked); the realistic risks are DoS-by-allocation (SS1) and
path-based file access (SEC-1).

## ROUND 3 - Cross-cutting consistency sweep

- Link-level check: all functions declared in Core headers are defined.
  Exception already reported as RC1 (RockstarCamera members undefined).
- Include hygiene: `SpatialSpline.cpp:75` uses `std::numeric_limits` but
  includes only `<algorithm>/<cmath>`; it compiles only because
  `SpatialSpline.h` transitively includes `<limits>` via AGMath.h. Fragile -
  add `<limits>`.
- Duplicate agproj sections: `LoadArchive` accepts two sections with the
  same id; `FindSectionPayload` returns the first and the rest are silently
  ignored (`ProjectSerializer.cpp:512-525`). Not exploitable, but
  undocumented - either reject duplicates on load or document
  first-wins semantics.
- `QualityPreset` "safe to memcmp" claim (`QualityPresets.h:96-97`) ignores
  trailing struct padding; copy operations may copy padding indeterminately.
  Field-wise compare is safer than the documented memcmp.
- `EngineSettings.h:4` includes `<fstream>` in a header (compile-time cost
  for every includer); the save/load pair could move to a .cpp.
- SceneSerializer constant `16777216` (`SceneSerializer.cpp:406`) is an
  undocumented stand-in for `4096 * 4096`; name it.

## ROUND 4 - Exhaustion confirmation

`src\Core` fully covered: 14/14 files read end-to-end (EngineTypes.h,
AGMath.h, RockstarCamera.{h,cpp}, SpatialSpline.{h,cpp},
EngineSettings.{h,cpp}, QualityPresets.{h,cpp}, SceneSerializer.{h,cpp},
ProjectSerializer.{h,cpp}); every declaration cross-checked against its
definition; all load paths traced to their single production consumer
(EditorApp.cpp); no further Core-scope defects found beyond the findings
above. Dumps 1-3 fully inventoried (257 files) and drift-verified against
disk. Round 4 closes the audit: exhausted.

## Summary

20 findings: 3 HIGH (S1 spline endpoints, A1 view/proj handedness,
E1 throwing settings loader), 8 MEDIUM/MEDIUM-HIGH (S2, S3, S4, A2, E2,
PS1, SS1, SEC-1), 8 LOW (A3, E3, Q1, PS2, PS3, SS2, RC1, SEC-2),
1 INFO (SEC-3). Highest-priority fixes:
(1) SpatialSpline clamped-window correction (S1, S4), (2) count-bound
allocation limits in SceneSerializer (SS1), (3) path validation for scene
asset references (SEC-1), (4) exception-safe settings loader (E1), (5)
LookAt/projection contract decision (A1). Test harness
`v22r_e04_tests.cpp` (135 checks / 9 documented deviations) should be
folded into the CMake test target so the A1/S1/E1 regressions fail CI
until fixed.

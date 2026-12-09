# AG3D v22 review — slice B20: CORE + SERIALIZATION

**Auditor:** AG3D audit agent (subagent B20, respawn of the lost B20 pass)
**Date:** 2026-12-09
**Scope (read-only, exact files):**

| File | Bytes | Lines |
|---|---|---|
| `F:\AG3D\AG3dC++\src\Core\Math\AGMath.h` | 30 477 | 909 |
| `F:\AG3D\AG3dC++\src\Core\Math\EngineTypes.h` | 260 | 19 |
| `F:\AG3D\AG3dC++\src\Core\SceneSerializer.h` | 6 148 | 189 |
| `F:\AG3D\AG3dC++\src\Core\SceneSerializer.cpp` | 26 836 | 965 |
| `F:\AG3D\AG3dC++\src\Core\ProjectSerializer\ProjectSerializer.h` | 7 262 | 217 |
| `F:\AG3D\AG3dC++\src\Core\ProjectSerializer\ProjectSerializer.cpp` | 21 431 | 606 |
| `F:\AG3D\AG3dC++\src\Core\EngineSettings\EngineSettings.h` | 12 597 | 315 |
| `F:\AG3D\AG3dC++\src\Core\EngineSettings\EngineSettings.cpp` | 563 | 13 |
| `F:\AG3D\AG3dC++\src\Core\Spline\SpatialSpline.h` | 2 043 | 70 |
| `F:\AG3D\AG3dC++\src\Core\Spline\SpatialSpline.cpp` | 8 259 | 233 |

Cross-referenced: `F:\AG3D\Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`
(165 083 lines of concatenated tree dump; the target files' dump sections were
compared line-by-line against the working tree and match).

**This report is the only file written by the auditor.** No source file, header,
test file or `CMakeLists.txt` was modified. The regression suite lives in the new
file `F:\AG3D\AG3dC++\v22r_b20_tests.cpp`.

---

## 0. How the findings were produced

`v22r_b20_tests.cpp` is a standalone `main()` covering five areas:

```
A  AGMath            contracts, determinism, degenerate inputs
B  SceneSerializer   .AGSC scene, .AGPAK package, AGMESH / AGTEX payloads
C  ProjectSerializer .agproj v2 archive, legacy v1, section table, settings blob
D  EngineSettings    text persistence + the .agproj binary payload
E  SpatialSpline     Catmull-Rom evaluation, events, queries
F  Fuzzing           truncated / malformed / bit-flipped inputs
```

Build + run (no CMake edit required — the lead wires the target later):

```bat
g++ -std=c++20 -O2 -I F:\AG3D\AG3dC++ ^
    F:\AG3D\AG3dC++\v22r_b20_tests.cpp ^
    F:\AG3D\AG3dC++\src\Core\SceneSerializer.cpp ^
    F:\AG3D\AG3dC++\src\Core\ProjectSerializer\ProjectSerializer.cpp ^
    F:\AG3D\AG3dC++\src\Core\EngineSettings\EngineSettings.cpp ^
    F:\AG3D\AG3dC++\src\Core\Spline\SpatialSpline.cpp ^
    -o F:\WinTemp\v22r_b20_tests.exe
F:\WinTemp\v22r_b20_tests.exe
```

Latest run: **7 975 checks, 17 failures** (g++ 16.2.0, `-O0 -g`, and reproduced
at `-O2`). The 17 failures are exactly the bugs listed below; every other
contract assertion passes. A `-D_GLIBCXX_ASSERTIONS -D_GLIBCXX_DEBUG` build was
also run to harden the fuzzers.

The final check in `main()` is intentionally the `EngineSettings` empty-array
case: it **aborts the process** on the buggy path, so it must run after the
summary is printed.

### Pinned goldens (from this run — regeneration required only if the code is fixed on purpose)

| Golden | Value |
|---|---|
| `Hash32(0)` | `0x00000000` |
| `Hash32(1)` | `0x688990c0` |
| `HashCombine(1, 2)` | `0xa7bd535e` |
| `HashToFloat01(0xCAFEBABE)` | `0.792949` |
| 64-draw RNG stream hash (seed 1337) | `0x49c31ab8` |
| reference `.agproj` archive size | 819 bytes |
| reference `.agproj` FNV-1a | **not stable — see C1** |

---

## 1. Findings by severity

| ID | Sev | File:line | Finding |
|---|---|---|---|
| A-1 | **HIGH** | `AGMath.h:430-449` | `MatrixLookAt` builds a right-handed view matrix; the target ends up at a negative view depth |
| A-2 | **HIGH** | `AGMath.h:462-463` | `MatrixPerspectiveFov` divides by `(far-near)` with no guard: `near == far` yields NaN/inf |
| C-1 | **HIGH** | `ProjectSerializer.cpp:591-605` | the EngineSettings section is a raw `memcpy` of a padded struct ? `.agproj` bytes are not a pure function of the settings |
| D-1 | **HIGH** | `EngineSettings.h:151-231` | text save/load is not bit-exact (6 significant digits) — `1/60` and `16/9` are corrupted on round-trip |
| D-2 | **HIGH** | `EngineSettings.h:264` | `val.front()` / `val.back()` on an empty string ? `std::string` assert / UB |
| D-3 | **HIGH** | `EngineSettings.h:246-310` | `std::stoi` / `std::stof` on a malformed value throws out of the loader |
| S-1 | **HIGH** | `SpatialSpline.cpp:174-180, 211-217` | `Evaluate(1.0f)` returns control point `n-2`, never `n-1` |
| S-2 | **HIGH** | `SpatialSpline.cpp:39, 59` | NaN `t` passes `std::clamp` into `static_cast<std::size_t>(...)` — undefined behaviour |
| S-3 | MEDIUM | `SpatialSpline.cpp:96-123` | `QueryRadius` ignores `max_t`, returns the match count instead of the write count, and never implements a tube search |
| S-4 | MEDIUM | `SpatialSpline.cpp:125-143` | `GetSegment` returns the same pair for `i` and `i+1` (`frac` is computed and unused); out-of-range indices are undetectable |
| S-5 | MEDIUM | `SpatialSpline.cpp:149-153` | `AddEvent` calls `std::sort` with an always-false comparator (UB) and drops `t`; the header contract "sorted by time" is false |
| S-6 | MEDIUM | `SpatialSpline.cpp:68-94` | `ClosestTime` leaves `t` untouched when no sample wins (NaN query point ? caller's value); dead `best_t` local |
| A-3 | MEDIUM | `AGMath.h:211, 378-387` | AGMath rotations/quaternions are right-handed while the engine contract is left-handed |
| A-4 | MEDIUM | `AGMath.h:29-31, 174-176` | `Lerp` saturates `t`, so it silently clamps instead of interpolating/extrapolating |
| B-1 | MEDIUM | `SceneSerializer.cpp:222 vs 550-552` | `LoadScene` accepts a `cityBoundaryClosed` boundary with < 3 points that `SaveScene` rejects |
| B-2 | MEDIUM | `SceneSerializer.cpp:26, 156` | `SaveScene` has no total-size cap while `LoadScene` enforces 2 GiB — a legal save can be permanently unloadable |
| C-2 | LOW | `ProjectSerializer.h:132, 408, 422, 507` | `AgprojArchive::section_count` is a redundant second source of truth |
| C-3 | LOW | `ProjectSerializer.cpp:568-570` | a 0-byte EngineSettings payload is silently appended instead of failing; the 256-byte stack buffer is a hidden constraint |
| C-4 | LOW | `ProjectSerializer.cpp:518` | `payload.data() + 0` on an empty payload is `nullptr + 0` |
| C-5 | LOW | `ProjectSerializer.cpp:140, 178, 218, 252, 314, 343, 372` | count guards (`size / 12`) are far looser than the real 44-byte element minimum ? bounded but wasteful `reserve()` |
| A-5 | LOW | `AGMath.h:295-321` | antipodal `Slerp` divides by `sin(pi) ˜ -8.7e-7`; `Normalized()` rescues the result today |
| A-6 | LOW | `AGMath.h:641-643` | `IntersectRayAabb` returns `-Normalize(direction)` as the normal when the origin is inside the box |
| D-4 | LOW | `EngineSettings.h:229-230` | `SaveEngineSettings` returns `true` even when the stream failed mid-write |
| D-5 | LOW | `EngineSettings.h:233-315` | `LoadEngineSettings` returns `true` for a file with zero recognised keys |

---

## 2. AGMath.h

### A-1 `MatrixLookAt` is right-handed (test: `TestAGMathQuaternionContracts`)

`AGMath.h:430-449`:

```cpp
const Vector3 forward = Normalize(target - eye, {0.0f, 0.0f, 1.0f});
const Vector3 right = Normalize(Cross(forward, up), {1.0f, 0.0f, 0.0f});   // :432
const Vector3 correctedUp = Cross(right, forward);
...
result.m[2][0] = -forward.x;                                            // :442-444  <-- negated row
```

For `eye = (0,0,-5)`, `target = (0,0,0)`, `up = (0,1,0)`:

* `forward = (0,0,1)`, `right = Cross((0,0,1),(0,1,0)) = (-1,0,0)` — the X axis is mirrored.
* `m[2][*] = -forward` puts the world origin at **view z = -5**, i.e. behind the camera that is staring at it.

Test output: `note: MatrixLookAt view z = -5 (expected +5 for an LH view)`.

For the engine's left-handed contract the code must be
`right = Normalize(Cross(up, forward))` and `m[2][*] = +forward`.

**Blast radius is currently zero** — `grep` over `src/` shows every runtime camera
uses `XMMatrixLookAtLH` (`src\Editor\EditorApp.cpp:9973`, `:12130`); `MatrixLookAt`
has no call site. This is a latent landmine for any simulation module that
follows the ENGINE_DOCS rule "use only the provided math primitives from AGMath.h".

### A-2 `MatrixPerspectiveFov` divides by zero (`TestAGMathProjectionDegenerateInputs`)

`AGMath.h:452-466`. `tanHalf` (`:458`) and `safeAspect` (`:459`) are guarded, but
`farPlane / (farPlane - nearPlane)` (`:462`) and
`-(farPlane * nearPlane) / (farPlane - nearPlane)` (`:463`) are not.
`MatrixPerspectiveFov(pi/2, 1, 50, 50)` produces NaN/inf entries, which then flow
into every `TransformPoint` and every frustum derived from it.
Fix: clamp `farPlane - nearPlane` to a minimum (or reject `near >= far`).

Note the guard *is* applied in `MatrixOrthographic` (`:476-477`), which makes the
omission in `MatrixPerspectiveFov` an inconsistency rather than a design choice.

### A-3 Rotation handedness mismatch (documented, test asserts the real behaviour)

`AGMath.h:211` states the quaternion is *"right-handed, column-vector
convention"*; `MatrixRotationY` (`:378-387`) and `Quat::FromAxisAngle` agree with
each other (a +90 deg turn about +Y maps +X to **-Z**). `ENGINE_DOCS.md` and
`docs\PCG_v22C.md` declare the engine **left-handed, Y-up**, and the whole asset
contract (CW front faces, `XMMatrix*LH`) is left-handed. The test pins the actual
right-handed result so a future "fix" is a deliberate, visible change.

### A-4 `Lerp` saturates `t` (`TestAGMathScalarContracts`)

`AGMath.h:29-31` and `:174-176` clamp `t` with `Saturate`, so
`Lerp(a, b, 2.0f) == b` and `Lerp(a, b, -1.0f) == a`. Any caller expecting the
`std::lerp` semantics silently gets clamped values. `Slerp` (`:313-314`) also
routes through it, so it double-clamps. Either rename to `LerpClamped` or stop
saturating in the `Vector3` overload.

### A-5 / A-6 (low, both pinned, no action required for v22)

Antipodal `Slerp` (`:295-321`) survives only because `Normalized()` rescues the
~1e7 weights; `IntersectRayAabb` (`:641-643`) returns the negated ray direction
as the normal when the origin is inside the box instead of the exit face.

---

## 3. SceneSerializer.cpp — the strongest file in the slice

Everything below is a **clean bill of health for the reader paths**: `Reader::Has`
(`:139-141`) bounds every read, `ValidCount` (`:203-205`) caps every count,
`Reader::F32` rejects non-finite (`:103-109`), `LoadScene` demands
`payloadSize == header.Remaining()` (`:683`) and `DeserializeScenePayload`
rejects trailing bytes (`:643-644`). 8 500+ truncated and bit-flipped inputs
(section F) were rejected or produced fully finite documents — no crash, no
leak of non-finite values.

### B-1 Save/load asymmetry on `cityBoundaryClosed` (`TestSceneSerializerRejections`)

`SerializeScenePayload:222` refuses `cityBoundaryClosed && cityBoundary.size() < 3`,
but `DeserializeScenePayload:550-552` only checks `flag <= 1`. The test
hand-builds an AGSC v2 payload with a closed 2-point boundary, loads it
(`note: closed 2-point boundary loads = yes, points = 2`) and then shows the very
same document cannot be re-saved. Any tool that fixes up such a file in a
round-trip will fail confusingly. Fix: mirror the writer's check in the reader.

### B-2 `SaveScene` has no total size cap

`kMaxFileBytes` (`:16`) is only applied on the read side (`ReadFile`, `:156`).
`kMaxStrings = 100 000` (`:26`) with `kMaxStringBytes = 1 MB` (`:27`) allows a
`SceneDocument` whose payload far exceeds 2 GiB; `SaveScene` writes it happily and
`LoadScene` then rejects it forever. The count caps bound the element counts but
never the byte total. Fix: accumulate a running byte count in
`SerializeScenePayload` and fail at `kMaxFileBytes`.

`ProjectSerializer::AppendSection` (`ProjectSerializer.cpp:405-406`) has the same
shape at u32 resolution (`offset + size` wraps at 4 GiB) — currently unreachable
only because B-2 blocks it.

### B-4 (low) AGPAK gap acceptance

`LoadAssetPackage:943-949` detects **overlapping** entry ranges but never
requires that `[24 + directorySize, bytes.size())` is exactly covered, so a file
with holes between entries loads successfully. The test confirms the overlap check
works (`note: overlapping AGPAK ranges accepted = no`).

---

## 4. ProjectSerializer.cpp

### C-1 Padding bytes are serialised into `.agproj` (`TestProjectSerializerSettingsPayload`)

`SerializeEngineSettingsPayload` (`:591-596`) and
`DeserializeEngineSettingsPayload` (`:601-605`) `memcpy` the whole
`EngineSettings` struct, padding included. The struct is
`sizeof == 204` (verified by the `is_trivially_copyable` static check in the test)
and contains ~20+ bytes of padding that no member initializer writes.

The test makes the divergence deterministic with placement-new onto pre-dirtied
storage:

```cpp
std::memset(storageA, 0x00, sizeof(storageA));
std::memset(storageB, 0xFF, sizeof(storageB));
const EngineSettings& a = *new (storageA) EngineSettings;   // members only
const EngineSettings& b = *new (storageB) EngineSettings;   // members only, padding 0xFF
```

Run output: `note: struct padding bytes differ between two equal settings = yes`,
and the full-archive FNV-1a **changed on every run of the test binary**
(`0x6b6ab334`, `0x879f6cc3`, `0xb5a44357` for the identical 819-byte archive).

Consequences:

1. `.agproj` is not a pure function of the project data ? no golden hash, no
   reproducible save, no cheap "is this project unchanged" check.
2. The format embeds the compiler's struct layout and packing ? not portable
   across compilers, standard-library versions or a future `#pragma pack`.
3. Reading indeterminate padding is undefined behaviour.

Fix: serialise field-by-field with explicit types (the `SceneSerializer`
`Writer`/`Reader` pair is the in-repo reference), or at minimum
`std::memset` the struct, `static_assert` a pinned layout, and write the struct
through a zeroed buffer. `docs\WEAPONS_v22.md` already uses the
`%.9g`-style approach for exactly this reason.

### C-2 `section_count` is a second source of truth

`ProjectSerializer.h:132` declares it; `BuildArchive` sets it twice (`:566`,
`:584`), `AppendSection` increments it (`:408`), `SaveArchive` ignores it and
writes `sections.size()` (`:422`), and `LoadArchive` recomputes it (`:507`). A
hand-built archive with `section_count = 7` and one section saves a header
claiming 1. Recommend deleting the field and deriving it everywhere.

### C-3 Silent empty EngineSettings section

`BuildArchive:568-570`:

```cpp
uint8_t payload_buffer[256] = { 0 };
const uint32_t bytes_written =
    SerializeEngineSettingsPayload(engine_settings, payload_buffer, sizeof(payload_buffer));
AppendSection(archive, AgprojSection::EngineSettings, payload_buffer, bytes_written);
```

If `sizeof(EngineSettings)` ever exceeds 256 the serializer returns 0 and every
save silently produces an archive whose settings section is empty — the load path
then reads a 0-byte blob and leaves `EngineSettings` at its defaults with no
error. Fix: `static_assert(sizeof(EngineSettings) <= 256)` and hard-fail when
`bytes_written == 0`.

### C-4 / C-5 (low)

`FindSectionPayload:518` computes `payload.data() + 0` for a zero-size section on
an empty payload (`nullptr + 0`). The per-section count guards
(`count > size / 12u` at `:140, 178, 218, 252, 314, 343, 372`) are looser than the
real per-element minimum (44 bytes for a model ref, 21 for an audio binding), so
a corrupt 1 MB section can `reserve()` ~87 k structs (~8 MB) before failing.
Bounded, but worth tightening to the true minima.

### What ProjectSerializer gets right

* **Unknown versions are rejected, never guessed** — `:503-505` (`version != 1 && version != 2` ? false). Verified for 0, 3, 100 and 0xFFFFFFFF.
* **Section ranges are validated twice** — on load (`:500-502`) and again in `FindSectionPayload` (`:517`).
* **`section >= AgprojSection::Count`** is rejected (`:489`), `count` is checked against the remaining file size (`:479`), and the legacy v1 layout (header + raw blob, no section table) still loads.
* **Count-prefixed sections** mean an older reader can skip a section it does not understand.
* Every section is `big-endian-agnostic native u32` — documented, consistent, and the same as the original stub.

---

## 5. EngineSettings.h

### D-1 Text persistence is not bit-exact (`TestEngineSettingsTextRoundTrip`)

`SaveEngineSettings` (`:151-231`) writes floats with the default stream precision
(6 significant digits). Measured round-trip deltas:

| Field | Saved | Loaded |
|---|---|---|
| `rendering.aspect_ratio` | 1.777777791 | 1.777780056 |
| `physics.fixed_time_step` | 0.01666666754 | 0.0166666992 |
| `physics.max_delta_time` | 0.03333333507 | 0.03333330154 |

`physics.fixed_time_step` is the engine's fixed simulation step, so a settings
round-trip silently changes the timestep by ~2e-8 relative — enough to break
`memcmp`-based determinism tests and tick-exact replay comparisons downstream.
Fix: `f << std::setprecision(std::numeric_limits<float>::max_digits10())` before
the float writes (the same convention `ProjectSerializer`'s sibling docs use).

### D-2 `val.front()` on an empty string aborts the process (`TestEngineSettingsEmptyCascadeSplit`, runs last)

`EngineSettings.h:264`:

```cpp
if (val.front() == '[' && val.back() == ']') {
```

`shadows.cascade_split:` written with no value (an easy hand-edit of a
user-editable settings file) makes `val` empty. libstdc++ aborts
(`Assertion '!empty()' failed` in `basic_string::front()`); MSVC is UB.
Related: `shadows.cascade_split:[]` then calls `std::stof("")`
(`:272`) and throws.

Fix: `if (val.size() >= 2 && val.front() == '[' && val.back() == ']')`, and
reject empty array elements.

### D-3 `std::stoi` / `std::stof` throw out of the loader (`TestEngineSettingsMalformedInput`)

~60 call sites (`:246-310`). `rendering.fov:not_a_number` throws
`std::invalid_argument` and
`rendering.target_fps:99999999999999999999` throws `std::out_of_range`; both
unwind out of the settings-load path and terminate the process. The engine treats
settings files as user-editable, so this is a trivially reachable crash.
Fix: wrap the whole parse loop in
`try { ... } catch (const std::exception&) { /* keep defaults, report */ }`
and validate per-key ranges.

### D-4 / D-5 (low)

`SaveEngineSettings:229-230` does `f.close(); return true;` — only the open
failure is detected, a mid-write failure is reported as success.
`LoadEngineSettings` returns `true` even when nothing was recognised, so callers
cannot distinguish "loaded" from "file present but irrelevant".

---

## 6. SpatialSpline.cpp

### S-1 `Evaluate(1.0)` never reaches the last control point (`TestSplineEvaluation`)

`SpatialSpline.cpp:174-180` (and the twin at `:211-217`):

```cpp
} else if (seg >= p.size() - 2) {
    std::size_t last = p.size() - 1;
    p3 = p[last];
    p2 = p.size() > 1 ? p[last - 1] : p[0];     // p[n-2]
    p1 = p.size() > 2 ? p[last - 2] : p[0];     // p[n-3]   <-- off by one
    p0 = p.size() > 3 ? p[last - 3] : p[0];
}
```

The interior branch covers `seg ? [1, n-3]` and builds `p1 = p[seg]`,
`p2 = p[seg+1]`. The last branch covers `seg = n-2`, which must build the
segment `p[n-2] ? p[n-1]`, i.e. `p1 = p[last-1]`, `p2 = p[last]`,
`p0 = p[last-2]`, `p3 = p[last]`. As written it builds
`p[n-3] ? p[n-2]`, so `PointOnSegment(n-2, 1) == p[n-2]`.

`Evaluate` clamps `seg_index` to `m_points.size() - 2` (`:40-42`), so
`Evaluate(1.0f)` always lands on that mis-indexed branch. Measured with
`(0,0,0), (10,0,0), (10,0,10), (0,0,10)`:

```
note: Evaluate(0) = (0,0,0), Evaluate(1) = (10,0,10)
```

`Evaluate(0)` correctly returns `p[0]`, but `Evaluate(1)` returns `p[n-2]`
instead of `p[n-1]` — for a 3-point spline it returns the **middle** point. Every
spline-driven camera, road and mission path is silently truncated by one control
point, and `Tangent(1.0)` has the same defect.

Fix: `p1 = p[last - 1]; p2 = p[last]; p0 = p[last - 2]; p3 = p[last];`
(guarded for `n == 2`, `n == 3`), or special-case `t >= 1` to return
`m_points.back()`.

### S-2 NaN `t` reaches an out-of-range `size_t` cast (`TestSplineEvaluation`)

`std::clamp(NaN, 0.0f, 1.0f)` returns NaN on both MSVC and libstdc++, so
`static_cast<std::size_t>(t / segment_length)` (`:39`, and `:59` for
`Tangent`) is executed before any bounds check. The test observes NaN output for
both `Evaluate` and `Tangent`. Fix: `if (!std::isfinite(t)) t = 0.0f;` (or
return the first point).

### S-3 `QueryRadius` (`TestSplineQueries`)

* `max_t` (`:98`) is never read — the test shows an early-range query returning
  the same sample count as the full spline.
* The return value (`:118`) counts **matches**, not samples written, so
  `QueryRadius(r, tiny_buffer)` can return a value larger than the buffer:
  `note: QueryRadius(full) = 1` and `overflow > tiny.size()`.
* The "tube" search only compares each sampled point against the segment
  **midpoint** (`:113-114`), so a point near a corner of a long segment is never
  found even though it is well within the radius. The documented behaviour is not
  implemented.

### S-4 `GetSegment` (`TestSplineQueries`)

`frac` (`:129`) is computed and never used, so `GetSegment(0)` and
`GetSegment(1)` both return `(p[0], p[1])`. Because `m_segments = 2 * (n - 1)`
(`:15`), only `n - 1` of the `2n - 2` valid indices return data; indices
`>= m_segments / 2` write nothing at all, so an out-of-range index is
undetectable by the caller. `[[nodiscard]]` on a `void` function
(`SpatialSpline.h:52`) is also a warning-level mistake.

### S-5 `AddEvent` (`TestSplineEvents`)

`SpatialSpline.cpp:149-153` calls `std::sort` with a comparator that
`return false` unconditionally — a violation of the strict-weak-ordering
requirement, i.e. undefined behaviour, exercised by any event count above the
insertion-sort fast path (the test adds 400 events and survives).
`t` is accepted and dropped (`SplineEvent` has no time field,
`SpatialSpline.h:13-23`), and `SpatialSpline.h:57` advertises
"Get all events sorted by time", which is false.

`docs\GAMEPLAY_v22.md` §7.2 already documents this and `MissionRunner` works
around it with its own `MissionEventDef` schedule; the report confirms the
workaround is still required and should stay.

### S-6 `ClosestTime` (`TestSplineQueries`)

`t` is only assigned inside the sample loop (`:87`); `best_t` (`:74`) is a dead
local (compiler-confirmed unused-parameter warning). With a NaN query point every
comparison is false, `t` is never written and the caller's value is returned
after clamping. Fix: initialise `t = 0.0f` and assign unconditionally.

---

## 7. Fuzzing (round 2 — truncated / malformed inputs)

`v22r_b20_tests.cpp` section F, deterministic xorshift PRNG (seed `0x12345678`,
reset per case so runs are reproducible):

| Target | Cases | Coverage |
|---|---|---|
| `.AGSC` | every truncation prefix + 1 500 single-byte flips + 1 000 mutate-then-truncate | `LoadScene` must reject **or** produce a document in which every float, every lane-node index and every spline index is validated (`SceneIsFinite`) |
| `.agproj` | every truncation prefix + 1 500 single-byte flips + 1 500 random-payload-behind-a-valid-header | `LoadArchive` must keep `section_count == sections.size()` and in-range section offsets; `ExtractArchiveSections` must not crash; string length must stay under the format cap |
| `.AGPAK` | every truncation prefix + 1 500 single-byte flips | `LoadAssetPackage` must not crash |
| `AGMESH` / `AGTEX` | every truncation prefix + 1 500 single-byte flips | `Decode*Asset` must not crash |

Result: **no crash, no assertion, no non-finite leak**. Every mutated input that
accepted was either rejected by the strict trailing-byte / magic / version checks
or decoded to a fully finite, self-consistent document.

Also verified by hand-built payloads (not fuzz, exact):

* AGSC versions 1 and 4 load, versions 0 and 5 are rejected, a payload with
  trailing bytes is rejected, a payload/header size mismatch is rejected.
* `.agproj` versions 1 (legacy), 2 and 0 (empty) load; versions 0/3/100/0xFFFFFFFF
  are rejected; a section with `section >= Count` is rejected; a truncated
  section table is rejected; a section range beyond the payload is rejected.
* `AGMESH` / `AGTEX` reject an unknown version, an invalid index stride, a short
  row pitch, a mismatched pixel buffer and an empty payload.

---

## 8. Prioritised remediation plan

### P0 — crash / undefined behaviour (ship blockers)

1. **S-2** `SpatialSpline.cpp:39, 59` — reject non-finite `t` before the cast.
2. **D-2** `EngineSettings.h:264` — guard `val.size() >= 2` before `front()`/`back()`.
3. **D-3** `EngineSettings.h:246-310` — wrap the parse loop in `try/catch`.
4. **A-2** `AGMath.h:462-463` — guard `farPlane - nearPlane`.
5. **S-5** `SpatialSpline.cpp:149-153` — delete the bogus `std::sort` (or give
   `SplineEvent` a real `float t` and compare it).

### P1 — correctness

6. **S-1** `SpatialSpline.cpp:174-180, 211-217` — fix the off-by-one in the last
   segment; this changes the value of `Evaluate(1)` and therefore any golden hash
   built on it. `docs\GAMEPLAY_v22.md` pins `0x44161338` — regenerate it in the
   same commit.
7. **C-1** `ProjectSerializer.cpp:591-605` — stop `memcpy`-ing struct padding.
8. **D-1** `EngineSettings.h:151-231` — `setprecision(max_digits10)`.
9. **A-1** `AGMath.h:430-449` — left-handed `MatrixLookAt`.
10. **B-1** `SceneSerializer.cpp:550-552` — mirror the writer's closed-boundary check.
11. **B-2** `SceneSerializer.cpp` — cap the payload byte total on save.
12. **S-3 / S-4** `SpatialSpline.cpp:96-143` — honour `max_t`, return the written
    count, fix `GetSegment`'s unused `frac`, detect out-of-range indices.

### P2 — hygiene

13. **A-3 / A-4** — document (or fix) AGMath's right-handed convention and the
    saturating `Lerp`.
14. **C-2 / C-3 / C-4 / C-5** — remove the redundant `section_count`, hard-fail on
    a 0-byte settings section, tighten the element-count guards.
15. **D-4 / D-5 / A-5 / A-6 / B-4 / S-6** — mid-write failure reporting, a
    meaningful `LoadEngineSettings` return, antipodal `Slerp`, the inside-box ray
    normal, AGPAK gap detection, `ClosestTime` initialisation.

### Verification after each fix

Re-run `v22r_b20_tests.cpp` and expect the check count to stay at 7 975 with the
failure count dropping by the number of fixed findings. Add these to the v22
release gate (`tools\v22_verify.cmd`): it currently covers the shader matrix, the
headless editor and ctest, but **nothing in the gate exercises the serializers**.
The minimal addition is a standalone `cl`/`g++` compile of `v22r_b20_tests.cpp`
plus the ctest target once the lead wires it.

---

## 9. Summary

The audited slice is split cleanly in two.

`SceneSerializer.cpp` is production quality: bounded readers, strict trailing-byte
enforcement, non-finite rejection on both save and load, a documented 2 GiB cap,
and it survived thousands of truncated and mutated inputs without a single crash.
Its only real defects are the closed-boundary save/load asymmetry (B-1) and the
missing save-side byte cap (B-2), both of which produce *rejectable files* rather
than memory unsafety.

`EngineSettings.h`, `ProjectSerializer.cpp` and `SpatialSpline.cpp` each contain
findings that are actively harmful: two settings-file crashes, a settings
round-trip that corrupts the fixed timestep, a `.agproj` format whose bytes are
not a function of the project data, a spline that never reaches its last control
point, and an undefined `size_t` cast fed by NaN. `AGMath.h` carries two unguarded
degenerate cases (near/far projection, right-handed view matrix) and a
convention mismatch with the engine contract, but neither has a call site today,
so they cost nothing until someone follows the documented "use AGMath" rule.

The highest-value single fix in the slice is **S-1**: it is a one-line index
correction, it silently shortens every spline-driven path in the engine, and it is
already documented as "fixed" in `docs\GAMEPLAY_v22.md` §7.1 for a *different*
symptom (a 2-point out-of-bounds read that the current code no longer performs).

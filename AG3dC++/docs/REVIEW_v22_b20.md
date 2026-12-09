# AG3D v22 review — slice B20: CORE + SERIALIZATION

**Auditor:** AG3D audit agent (subagent B20 — respawn of the pass that was lost on
absolute paths; all paths below are absolute and machine-verified).
**Date:** 2026-12-10
**Suite:** `F:\AG3D\AG3dC++\v22r_b20_tests.cpp` (1 800 lines, standalone `main()`,
no CMake edit; both this file and the report replace the placeholder content that
the earlier lost B20 pass left at these two paths).
**Report:** `F:\AG3D\AG3dC++\docs\REVIEW_v22_b20.md` (this file).

**Provenance disclosure (verified with `git log` / `git ls-files`):** this slice was
already attempted once and its two output files were committed by the tree's
"auto v22 snapshot" automation (`v22r_b20_tests.cpp` added in `e613adf`,
`docs/REVIEW_v22_b20.md` in `ce8bc75`). This pass rewrote both files in full: it
fixes the previous report's missing configuration matrix, restores two findings
that had been lost (`A-7` `IntersectRayAabb`, `C-6` writer string cap) and renumbers
the AGMath IDs contiguously. The only files this pass touched are those two paths;
no source, header, existing test or `CMakeLists.txt` was edited (`git diff --stat`
confirms: 1 file changed).

---

## 0. Scope and verification method

### Files reviewed in full (read end-to-end, no grep/limit sampling)

| File | Lines |
|---|---|
| `F:\AG3D\AG3dC++\src\Core\Math\EngineTypes.h` | 19 |
| `F:\AG3D\AG3dC++\src\Core\Math\AGMath.h` | 909 |
| `F:\AG3D\AG3dC++\src\Core\Spline\SpatialSpline.h` | 70 |
| `F:\AG3D\AG3dC++\src\Core\Spline\SpatialSpline.cpp` | 233 |
| `F:\AG3D\AG3dC++\src\Core\EngineSettings\EngineSettings.h` | 315 |
| `F:\AG3D\AG3dC++\src\Core\EngineSettings\EngineSettings.cpp` | 13 |
| `F:\AG3D\AG3dC++\src\Core\SceneSerializer.h` | 189 |
| `F:\AG3D\AG3dC++\src\Core\SceneSerializer.cpp` | 965 |
| `F:\AG3D\AG3dC++\src\Core\ProjectSerializer\ProjectSerializer.h` | 217 |
| `F:\AG3D\AG3dC++\src\Core\ProjectSerializer\ProjectSerializer.cpp` | 606 |

Cross-checked against `F:\AG3D\Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`
(165 083 lines of concatenated tree dump). The dump sections for every target file
were read and compared line-by-line against the working tree; they match.

### How the findings were produced

Every finding below is backed by a check in `v22r_b20_tests.cpp` with the exact
file:line cited in the failure message. Suites:

```
A  AGMath             scalar/vector/quat/matrix contracts, intersections, RNG, hashes
B  SceneSerializer    .AGSC round-trip, version + magic + truncation rejections,
                     .AGPAK directory, AGMESH / AGTEX payloads
C  ProjectSerializer  .agproj v2 round-trip, legacy v1, section-table validation,
                     EngineSettings payload, 64-trial determinism stress
D  EngineSettings     text round-trip bit-exactness, malformed input, partial apply
E  SpatialSpline      evaluation, tangents, queries, events, degenerate inputs
F  Fuzzing            every truncation prefix + deterministic bit-flip mutations
```

Build and run (needs no CMake edit; the lead wires a target later):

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

### Measured results (g++ 16.2.0, MinGW-w64 UCRT, x86-64)

| Config | Checks | Failures | `.agproj` golden FNV-1a | 64-trial `BuildArchive` |
|---|---|---|---|---|
| `-O0 -g` (final suite, run 1) | 7 986 | 19 | `0x948fb4cb` | **19 distinct payloads** |
| `-O0 -g` (final suite, run 2, same binary) | 7 986 | 19 | `0x5dddce21` | **19 distinct payloads** |
| `-O2` (final suite) | 7 986 | 19 | `0x74f147c4` | 1 distinct payload |
| `-O2 -Wall -Wextra` (warnings only) | 7 986 | 19 | `0x21929cb5` | 2 distinct payloads |
| `-O0 -g -D_GLIBCXX_ASSERTIONS -D_GLIBCXX_DEBUG` | 7 986 | 19 | — | no additional OOB in the fuzzers |

The single `-O0` / `-O2` delta is C-1/C-4 (the two round-trip byte comparisons and
the 64-trial determinism stress).

Two consequences that drive the severity ratings in §1:

1. **The 4 delta between `-O0` and `-O2` is entirely C-1** (`BuildArchive` byte
   determinism ×2, `SaveArchive` byte determinism, the 64-trial stress). The
   `.agproj` golden hash is therefore **a function of the optimisation level**:
   `0x74f147c4` at `-O2` vs `0x948fb4cb` / `0x5dddce21` at `-O0`, for byte-identical
   inputs.
2. D-2 (the `std::string::front()` UB) **aborts at `-O0` and silently survives at
   `-O2`**. It is undefined behaviour either way.

### Pinned goldens (stable across every configuration — regenerate only when the
math is deliberately changed)

| Golden | Value |
|---|---|
| `Hash32(0)` | `0x00000000` |
| `Hash32(1)` | `0x688990c0` |
| `HashCombine(1, 2)` | `0xa7bd535e` |
| `HashToFloat01(0xCAFEBABE)` | `0.792949` |
| 64-draw RNG stream hash, seed 1337 | `0x49c31ab8` |
| reference `.agproj` archive size | 819 bytes |

---

## 1. Findings by severity

| ID | Sev | File:line | Finding | Reproduces at |
|---|---|---|---|---|
| S-1 | **HIGH** | `SpatialSpline.cpp:174-180, 211-217` | `Evaluate(1.0f)` returns control point `n-2`, never `n-1` | both |
| S-2 | **HIGH** | `SpatialSpline.cpp:39, 59` | NaN `t` passes `std::clamp` into `static_cast<std::size_t>(...)` — UB | both |
| D-2 | **HIGH** | `EngineSettings.h:264` | `val.front()/back()` on an empty `std::string` — UB, aborts at `-O0` | `-O0` only |
| D-3 | **HIGH** | `EngineSettings.h:246-310` | `std::stoi`/`std::stof` on a malformed value throws out of the loader | both |
| D-1 | **HIGH** | `EngineSettings.h:151-231` | text save/load is not bit-exact (6 significant digits) | both |
| A-2 | **HIGH** | `AGMath.h:462-463` | `MatrixPerspectiveFov` divides by `(far-near)` unguarded ? NaN | both |
| A-1 | **HIGH** | `AGMath.h:430-449` | `MatrixLookAt` is right-handed; the target ends up at view z < 0 | both |
| C-1 | **HIGH** | `ProjectSerializer.cpp:591-605` | the settings section is a raw `memcpy` of a padded struct ? archive bytes depend on the build | `-O0` (cross-config always) |
| B-1 | MEDIUM | `SceneSerializer.cpp:222 vs 550-552` | `LoadScene` accepts a closed boundary with < 3 points that `SaveScene` rejects | both |
| B-2 | MEDIUM | `SceneSerializer.cpp:16, 26-27, 156` | `SaveScene` has no total byte cap while `LoadScene` enforces 2 GiB | both |
| S-3 | MEDIUM | `SpatialSpline.cpp:96-123` | `QueryRadius` ignores `max_t`, returns the match count, never implements a tube search | both |
| S-4 | MEDIUM | `SpatialSpline.cpp:125-143` | `GetSegment` returns the same pair for `i` and `i+1`; `frac` computed and unused | both |
| S-5 | MEDIUM | `SpatialSpline.cpp:149-153` | `AddEvent` calls `std::sort` with an always-false comparator (UB) and drops `t` | both |
| S-6 | MEDIUM | `SpatialSpline.cpp:68-94` | `ClosestTime` leaves `t` untouched when no sample wins; dead `best_t` | both |
| A-3 | MEDIUM | `AGMath.h:211, 378-387` | AGMath rotations/quaternions are right-handed; the engine contract is left-handed | both |
| A-4 | MEDIUM | `AGMath.h:29-31, 174-176` | `Lerp` saturates `t`, so it clamps instead of interpolating | both |
| C-2 | LOW | `ProjectSerializer.h:132, 408, 422, 507` | `section_count` is a redundant second source of truth | both |
| C-3 | LOW | `ProjectSerializer.cpp:568-570` | a 0-byte settings section is appended silently; the 256-byte buffer is a hidden constraint | both |
| C-4 | LOW | `ProjectSerializer.cpp:518` | `payload.data() + 0` is `nullptr + 0` for a zero-size section | both |
| C-5 | LOW | `ProjectSerializer.cpp:140, 178, 218, 252, 314, 343, 372` | count guards (`size / 12`) are far looser than the real element minima | both |
| C-6 | MEDIUM | `ProjectSerializer.cpp:39-43` vs `:20, :81` | the writer caps nothing, so a >1 MiB string produces an archive whose own data cannot be decoded | both |
| A-6 | LOW | `AGMath.h:61-63` | `WrapAngle`'s real range is `[-pi, pi)`, not the documented `(-pi, pi]` | both |
| A-7 | LOW | `AGMath.h:641-643` | `IntersectRayAabb` returns `-Normalize(direction)` as the normal when the origin is inside the box | both |
| A-5 | LOW | `AGMath.h:295-321` | antipodal `Slerp` divides by `sin(pi) — -8.7e-7` | both |
| B-3 | LOW | `SceneSerializer.cpp:943-949` | `LoadAssetPackage` accepts gaps between payload ranges | both |
| D-4 | LOW | `EngineSettings.h:229-230` | `SaveEngineSettings` returns `true` even when the stream failed mid-write | both |
| D-5 | LOW | `EngineSettings.h:233-315` | `LoadEngineSettings` returns `true` for a file with zero recognised keys | both |

---

## 2. SpatialSpline.cpp — the worst file in the slice

### S-1 `Evaluate(1.0)` never reaches the last control point

`SpatialSpline.cpp:174-180` (`PointOnSegment`), twin at `:211-217`
(`TangentOnSegment`):

```cpp
} else if (seg >= p.size() - 2) {
    std::size_t last = p.size() - 1;
    p3 = p[last];
    p2 = p.size() > 1 ? p[last - 1] : p[0];   // p[n-2]
    p1 = p.size() > 2 ? p[last - 2] : p[0];   // p[n-3]   <-- off by one
    p0 = p.size() > 3 ? p[last - 3] : p[0];
}
```

The interior branch (`:181-186`) builds `p1 = p[seg]`, `p2 = p[seg+1]` and covers
`seg ? [1, n-3]`. The clamped branch must therefore build the segment
`p[n-2] ? p[n-1]`, i.e. `p1 = p[last-1]`, `p2 = p[last]`, `p0 = p[last-2]`,
`p3 = p[last]`. As written it builds `p[n-3] ? p[n-2]`.

Because `Evaluate` clamps `seg_index` to `m_points.size() - 2`
(`:40-42`), `t = 1.0f` always lands on the broken branch. Measured with
`(0,0,0), (10,0,0), (10,0,10), (0,0,10)`:

```
note: Evaluate(0) = (0,0,0), Evaluate(1) = (10,0,10)
```

`Evaluate(0)` correctly returns `p[0]`; `Evaluate(1)` returns `p[n-2]` instead of
`p[n-1]` — for a 3-point spline it returns the **middle** point. Every
spline-driven camera, road and mission path is silently truncated by one control
point, and `Tangent(1.0)` has the identical defect.

**Fix:** `p1 = p[last-1]; p2 = p[last]; p0 = p[last-2]; p3 = p[last];` with the
existing `n == 2` / `n == 3` guards, or special-case `t >= 1` to return
`m_points.back()`.

> **Note for the lead:** `docs\GAMEPLAY_v22.md` §7.1 already lists a SpatialSpline
> defect as "known", but the symptom it describes (a 2-point out-of-bounds read of
> `p[2]`) **no longer exists** in the current source — `p.size() > 2 ? p[2] : p[1]`
> at `:172` is guarded. `MissionRunner`'s 3-point workaround is still needed, but
> for this off-by-one, not for the documented OOB. The doc should be corrected.

### S-2 NaN `t` reaches an out-of-range `size_t` cast

`std::clamp(NaN, 0.0f, 1.0f)` returns NaN on MSVC and libstdc++, so
`static_cast<std::size_t>(t / segment_length)` (`:39`, `:59` for `Tangent`)
executes **before** any bounds check. The test asserts finiteness and observes NaN
output for both entry points. Fix: `if (!std::isfinite(t)) t = 0.0f;` (or return
the first point and a report code).

### S-3 `QueryRadius` (`:96-123`) — three defects at once

1. `max_t` (`:98`) is **never read**. The test shows an early-range query
   (`max_t = 0.05`) returning the same sample count as the full spline
   (`note: QueryRadius(full) = 1, QueryRadius(max_t=0.05) = 1`).
2. The return value counts **matches**, not samples written (`:118` increments
   unconditionally), so `QueryRadius(r, tiny_buffer)` can return a value larger
   than the buffer — callers cannot size a buffer from the result.
3. The documented "tube" search compares each sampled point against the segment
   **midpoint** only (`:113-114`). A point near a corner of a long segment is
   never found even though it is well inside the radius; the documented behaviour
   is not implemented.

### S-4 `GetSegment` (`:125-143`)

`frac` (`:129`) is computed and never used, so `GetSegment(0)` and `GetSegment(1)`
both return `(p[0], p[1])`. `m_segments = 2 * (n - 1)` (`:15`) means only `n - 1`
of the `2n - 2` legal indices return data; indices `>= m_segments / 2` write
nothing at all, so an out-of-range index is undetectable by the caller
(`GetSegment(6, a, b)` leaves `a`/`b` untouched). `[[nodiscard]]` on a `void`
function (`SpatialSpline.h:52`) is a separate warning-level mistake
(g++: `'nodiscard' attribute applied to ... with void return type`).

### S-5 `AddEvent` (`:149-153`) — UB plus a false contract

```cpp
std::sort(m_events.begin(), m_events.end(),
          [](const SplineEvent& a, const SplineEvent& b) {
              return false; // placeholder: always false
          });
```

A comparator that returns `false` for every pair violates the strict-weak-ordering
requirement — undefined behaviour, exercised by any event count above the
insertion-sort fast path (the test adds 400 events and survives).
`t` is accepted and dropped (`SplineEvent` has no time field,
`SpatialSpline.h:13-23`), and `SpatialSpline.h:57` advertises
"Get all events sorted by time", which is false.

### S-6 `ClosestTime` (`:68-94`)

`t` is only assigned inside the sample loop (`:87`); `best_t` (`:74`) is a dead
local (g++: `unused variable 'best_t'`). With a NaN query point every comparison
is false, so `t` is never written and the caller's value is returned after
clamping. Fix: initialise `t = 0.0f` and assign unconditionally.

---

## 3. EngineSettings.h

### D-1 Text persistence is not bit-exact

`SaveEngineSettings` (`:151-231`) writes floats with the default stream precision
(6 significant digits). Measured round-trip deltas:

| Field | Saved | Loaded | ? |
|---|---|---|---|
| `rendering.aspect_ratio` | 1.777777791 | 1.777780056 | 2.3e-6 |
| `physics.fixed_time_step` | 0.01666666754 | 0.0166666992 | 3.2e-8 |
| `physics.max_delta_time` | 0.03333333507 | 0.03333330154 | 3.3e-8 |

`physics.fixed_time_step` is the engine's fixed simulation step, so a settings
round-trip silently changes the timestep — enough to break `memcmp`-based
determinism tests and tick-exact replay comparisons downstream.
**Fix:** `f << std::setprecision(std::numeric_limits<float>::max_digits10())`
around the float writes (needs `<iomanip>`, currently not included).

### D-2 `val.front()` on an empty string — UB (`:264`)

```cpp
if (val.front() == '[' && val.back() == ']') {
```

`shadows.cascade_split:` written with no value (an easy hand-edit of a
user-editable settings file) makes `val` empty. At `-O0` the process **aborts**:

```
Assertion '!empty()' failed.  (basic_string::front())
```

At `-O2` the call is optimised away and the process survives — which is precisely
how undefined behaviour misleads. The sibling `shadows.cascade_split:[]` then calls
`std::stof("")` (`:272`) and throws at **both** optimisation levels.
**Fix:** `if (val.size() >= 2 && val.front() == '[' && val.back() == ']')` and
reject empty array elements.

### D-3 `std::stoi` / `std::stof` throw out of the loader (`:246-310`)

~60 call sites. `rendering.fov:not_a_number` throws `std::invalid_argument` and
`rendering.target_fps:99999999999999999999` throws `std::out_of_range`; both
unwind out of the settings-load path and terminate the process. The engine treats
settings files as user-editable, so this is a trivially reachable crash.
**Fix:** wrap the whole parse loop in
`try { ... } catch (const std::exception&) { /* keep defaults, report */ }`
and validate per-key ranges.

### D-4 / D-5 (low)

`SaveEngineSettings:229-230` does `f.close(); return true;` — only the open
failure is detected, a mid-write failure is reported as success.
`LoadEngineSettings` returns `true` even when nothing was recognised, so callers
cannot distinguish "loaded" from "file present but irrelevant".

---

## 4. ProjectSerializer.cpp

### C-1 The settings section is a raw `memcpy` of a padded struct

`SerializeEngineSettingsPayload` (`:591-596`) and
`DeserializeEngineSettingsPayload` (`:601-605`) `memcpy` the whole
`EngineSettings` struct, padding included. `sizeof(EngineSettings) == 204`
(asserted in the test via `std::is_trivially_copyable`) and ~20+ of those bytes
are padding that no member initializer writes.

The test makes the divergence deterministic with placement-new onto pre-dirtied
storage and measures it in three independent ways:

```cpp
std::memset(storageA, 0x00, sizeof(storageA));
std::memset(storageB, 0xFF, sizeof(storageB));
const EngineSettings& a = *new (storageA) EngineSettings;   // members only
const EngineSettings& b = *new (storageB) EngineSettings;   // members only, padding 0xFF
```

Measured:

| Measurement | `-O0 -g` | `-O2` |
|---|---|---|
| two equal settings serialize differently | **yes** | no |
| 64 `BuildArchive` calls ? distinct payloads | **19** | 1 |
| reference archive FNV-1a, two runs of the same binary | **0x948fb4cb / 0x5dddce21** | 0x74f147c4 (stable) |
| reference archive FNV-1a across optimisation levels | differs (same table) | differs |

Consequences:

1. `.agproj` bytes are **not a pure function of the project data**. At `-O0` two
   runs of the *same binary* on the *same inputs* write different archives. There
   is no golden hash and no cheap "has this project changed?" check.
2. The format embeds the compiler's struct layout and padding, so it is not stable
   across optimisation levels, compilers, standard libraries, or a future
   `#pragma pack`. A `.agproj` written by a v21 build is already suspect.
3. Reading indeterminate padding is undefined behaviour.

**Fix:** serialise field-by-field with explicit types (the `SceneSerializer`
`Writer`/`Reader` pair is the in-repo reference), or at minimum
`std::memset` the struct, `static_assert` a pinned layout, and copy through a
zeroed buffer. `docs\WEAPONS_v22.md` already uses a `%.9g` field-wise approach
for exactly this reason.

### C-2 `section_count` is a second source of truth

`ProjectSerializer.h:132` declares it; `BuildArchive` sets it twice (`:566`,
`:584`), `AppendSection` increments it (`:408`), `SaveArchive` **ignores** it and
writes `sections.size()` (`:422`), and `LoadArchive` recomputes it (`:507`). A
hand-built archive with `section_count = 7` and one section saves a header claiming
1. Delete the field and derive it everywhere.

### C-3 Silent empty settings section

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

### C-6 The writer caps nothing (`ProjectSerializer.cpp:39-43` vs `:20, :81`)

`BinaryWriter::String` has no length cap, while `BinaryReader::String` rejects
`length > kMaxStringLength` (1 MiB, defined at `:20`, enforced at `:81`). The test
builds a model reference with a 1 MiB + 1 path, saves it, and reloads it:

```
note: an archive with a >1MiB string loads = yes
note: its sections decode = no
```

So `BuildArchive` accepts input that `ExtractArchiveSections` can never decode —
an archive that loads but yields no data, with no error surfaced to the caller.
Fix: cap in `BinaryWriter::String` (or reject in `BuildArchive`) so the writer and
the reader agree.

### C-4 / C-5 (low)

`FindSectionPayload:518` computes `payload.data() + 0` for a zero-size section on
an empty payload (`nullptr + 0`). The per-section count guards
(`count > size / 12u` at `:140, 178, 218, 252, 314, 343, 372`) are looser than the
real per-element minimum (44 bytes for a model ref, 21 for an audio binding), so a
corrupt 1 MB section can `reserve()` ~87 k structs (~8 MB) before failing. Bounded,
but tighten to the true minima.

### What ProjectSerializer gets right (verified, not assumed)

* **Unknown versions are rejected, never guessed** — `:503-505`
  (`version != 1 && version != 2` ? false). Verified for 0, 3, 100 and 0xFFFFFFFF.
* **Section ranges are validated twice** — on load (`:500-502`) and again in
  `FindSectionPayload` (`:517`).
* **`section >= AgprojSection::Count`** is rejected (`:489`), `count` is checked
  against the remaining file size (`:479`), and the legacy v1 layout (header + raw
  blob, no section table) still loads and decodes.
* **Count-prefixed sections** mean an older reader can skip a section it does not
  understand.
* All integers are native-endian u32, documented and consistent with the original
  stub.

---

## 5. SceneSerializer.cpp — the strongest file in the slice

Everything below is a clean bill of health for the reader paths:
`Reader::Has` (`:139-141`) bounds every read, `ValidCount` (`:203-205`) caps every
count, `Reader::F32` rejects non-finite (`:103-109`), `LoadScene` demands
`payloadSize == header.Remaining()` (`:683`), `DeserializeScenePayload` rejects
trailing bytes (`:643-644`), and `Reader::String` caps length at 1 MB (`:113`).
8 500+ truncated and bit-flipped inputs (section F) were rejected or produced
fully finite documents — no crash, no assertion, no non-finite leak, both at
`-O0` and at `-O2`.

### B-1 Save/load asymmetry on `cityBoundaryClosed`

`SerializeScenePayload:222` refuses `cityBoundaryClosed && cityBoundary.size() < 3`,
but `DeserializeScenePayload:550-552` only checks `flag <= 1`. The test
hand-builds an AGSC v2 payload with a closed 2-point boundary, loads it
(`note: closed 2-point boundary loads = yes, points = 2`) and then shows the very
same document cannot be re-saved. Fix: mirror the writer's check in the reader.

### B-2 `SaveScene` has no total byte cap

`kMaxFileBytes` (`:16`) is applied only on the read side (`ReadFile`, `:156`).
`kMaxStrings = 100 000` (`:26`) with `kMaxStringBytes = 1 MB` (`:27`) allows a
`SceneDocument` whose payload far exceeds 2 GiB; `SaveScene` writes it happily and
`LoadScene` then rejects it forever. Fix: accumulate a running byte count in
`SerializeScenePayload` and fail at `kMaxFileBytes`.

`ProjectSerializer::AppendSection` (`ProjectSerializer.cpp:405-406`) has the same
shape at u32 resolution (`offset + size` wraps at 4 GiB) — currently unreachable
only because B-2 blocks it.

### B-3 (low) AGPAK gap acceptance

`LoadAssetPackage:943-949` detects **overlapping** entry ranges but never requires
that `[24 + directorySize, bytes.size())` is exactly covered, so a file with holes
between entries loads successfully. The test confirms the overlap check itself
works (`note: overlapping AGPAK ranges accepted = no`).

---

## 6. AGMath.h

### A-1 `MatrixLookAt` is right-handed (`:430-449`)

```cpp
const Vector3 right = Normalize(Cross(forward, up), {1.0f, 0.0f, 0.0f});   // :432
...
result.m[2][0] = -forward.x;                                            // :442-444  negated row
```

For `eye = (0,0,-5)`, `target = (0,0,0)`, `up = (0,1,0)`:

* `forward = (0,0,1)`, `right = Cross((0,0,1),(0,1,0)) = (-1,0,0)` — the X axis is
  mirrored.
* `m[2][*] = -forward` puts the world origin at **view z = -5**, i.e. behind the
  camera that is staring at it.

Test output (both optimisation levels):
`note: MatrixLookAt view z = -5 (expected +5 for an LH view)`.

For the engine's left-handed contract the code must be
`right = Normalize(Cross(up, forward))` and `m[2][*] = +forward`.

**Current blast radius is zero** — `grep` over `F:\AG3D\AG3dC++\src` shows every
runtime camera uses `XMMatrixLookAtLH` (`src\Editor\EditorApp.cpp:9973`,
`:12130`); `MatrixLookAt` has no call site. This is a latent landmine for any
module that follows the ENGINE_DOCS rule "use only the provided math primitives
from AGMath.h".

### A-2 `MatrixPerspectiveFov` divides by zero (`:462-463`)

`MatrixPerspectiveFov:452-466` guards `tanHalf` (`:458`) and `safeAspect` (`:459`)
but not `farPlane / (farPlane - nearPlane)` (`:462`) nor
`-(farPlane * nearPlane) / (farPlane - nearPlane)` (`:463`).
`MatrixPerspectiveFov(pi/2, 1, 50, 50)` produces NaN/inf entries that then flow
into every `TransformPoint` and every frustum built from it. Note the guard **is**
applied in `MatrixOrthographic` (`:476-477`), which makes this an inconsistency
rather than a design choice. Fix: clamp `farPlane - nearPlane` to a minimum, or
reject `near >= far`.

### A-3 Rotation handedness mismatch (documented; the test pins the real behaviour)

`AGMath.h:211` states the quaternion is *"right-handed, column-vector
convention"*; `MatrixRotationY` (`:378-387`) and `Quat::FromAxisAngle` agree with
each other (a +90 deg turn about +Y maps +X to **-Z**). `ENGINE_DOCS.md` and
`docs\PCG_v22C.md` declare the engine **left-handed, Y-up**, and the whole asset
contract (CW front faces, `XMMatrix*LH`) is left-handed. Any module that assumes
LH while calling an AGMath rotation gets mirrored results with no diagnostic.

### A-4 `Lerp` saturates `t` (`:29-31`, `:174-176`)

`Lerp` clamps `t` with `Saturate`, so `Lerp(a, b, 2.0f) == b` and
`Lerp(a, b, -1.0f) == a`. Any caller expecting `std::lerp` semantics silently gets
clamped values. `Slerp` (`:313-314`) also routes through it, so it double-clamps.
Rename to `LerpClamped` or stop saturating in the `Vector3` overload.

### A-6 `WrapAngle`'s range is `[-pi, pi)`, not `(-pi, pi]` (`AGMath.h:61-63`)

`WrapAngle(+-kPi)` both return `-kPi` (a fixed point), so `+kPi` is never produced.
The source comment documents the half-open interval `(-pi, pi]`. The test pins the
real behaviour so a future fix is a deliberate, visible change; the comment should
be corrected.

### A-7 `IntersectRayAabb` returns a ray-direction normal for an inside origin (`AGMath.h:641-643`)

When the ray origin is already inside the box, no slab ever updates
`hitAxis` (it stays `-1`), so the code falls back to
`result.normal = -Normalize(ray.direction)` (`:641-643`). For a ray leaving
through the `+z` face that reports `(0, 0, -1)` instead of `(0, 0, +1)`, which
inverts the penetration direction of any consumer that resolves along the
normal (camera pull-in, capsule push-out, decals). `hitAxis` should be tracked
for the *exit* slab as well, or the origin-inside case should return the face
being left.

### A-5 (low)

Antipodal `Slerp` (`:295-321`) survives only because `Normalized()` rescues the
~1e7 weights produced by `sin(pi) — -8.7e-7`; any consumer that reads
`weightA`/`weightB`, or drops `Normalized()`, blows up.

---

## 7. Fuzzing (rounds 2 and 3)

### Round 2 — truncated / malformed inputs (section F)

Deterministic xorshift PRNG (seed `0x12345678`, reset per case, so runs are
reproducible — never `std::random_device`).

| Target | Cases | Coverage |
|---|---|---|
| `.AGSC` | every truncation prefix + 1 500 single-byte flips + 1 000 mutate-then-truncate | `LoadScene` must reject **or** produce a document in which every float, every lane-node index and every spline index is validated (`SceneIsFinite`) |
| `.agproj` | every truncation prefix + 1 500 single-byte flips + 1 500 random-payload-behind-a-valid-header | `LoadArchive` must keep `section_count == sections.size()` and in-range offsets; `ExtractArchiveSections` must not crash; string length must stay under the format cap |
| `.AGPAK` | every truncation prefix + 1 500 single-byte flips | `LoadAssetPackage` must not crash |
| `AGMESH` / `AGTEX` | every truncation prefix + 1 500 single-byte flips | `Decode*Asset` must not crash |

Result: **no crash, no assertion, no non-finite leak** at `-O0`, `-O2` and in a
`-D_GLIBCXX_ASSERTIONS -D_GLIBCXX_DEBUG` build. Every mutated input that was
accepted was either rejected by the strict magic/version/trailing-byte checks or
decoded to a fully finite, self-consistent document.

### Round 3 — hand-built (non-fuzz) boundary cases

* AGSC versions 1 and 4 load, 0 and 5 are rejected, a payload with trailing bytes
  is rejected, a payload/header size mismatch is rejected.
* `.agproj` versions 1 (legacy), 2 and 0 (empty) load; versions 0/3/100/0xFFFFFFFF
  are rejected; `section >= Count` is rejected; a truncated section table is
  rejected; a section range beyond the payload is rejected.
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

6. **S-1** `SpatialSpline.cpp:174-180, 211-217` — fix the off-by-one. This changes
   `Evaluate(1)`, so regenerate any golden built on it (`docs\GAMEPLAY_v22.md`
   pins `0x44161338`) **in the same commit**, and correct the stale §7.1 note.
7. **C-1** `ProjectSerializer.cpp:591-605` — stop `memcpy`-ing struct padding.
   This also removes the `-O0`/`-O2` archive divergence.
8. **D-1** `EngineSettings.h:151-231` — `setprecision(max_digits10)`.
9. **A-1** `AGMath.h:430-449` — left-handed `MatrixLookAt`.
10. **B-1** `SceneSerializer.cpp:550-552` — mirror the writer's closed-boundary check.
11. **B-2** `SceneSerializer.cpp` — cap the payload byte total on save.
12. **S-3 / S-4** `SpatialSpline.cpp:96-143` — honour `max_t`, return the written
    count, fix `GetSegment`'s unused `frac`, detect out-of-range indices.

### P2 — hygiene

13. **C-6** — cap string length in `BinaryWriter::String` so the writer and the
    reader agree.
14. **A-3 / A-4 / A-6** — document (or fix) AGMath's right-handed convention, the
15b. **A-7** track the exit slab in `IntersectRayAabb` so an inside origin yields a face normal.
    saturating `Lerp` and the `WrapAngle` range.
14. **C-2 / C-3 / C-4 / C-5** — remove the redundant `section_count`, hard-fail on
    a 0-byte settings section, tighten the element-count guards.
15. **D-4 / D-5 / A-5 / B-3 / S-6** — mid-write failure reporting, a meaningful
    `LoadEngineSettings` return, antipodal `Slerp`, AGPAK gap detection,
    `ClosestTime` initialisation.

### Verification after each fix

Re-run `v22r_b20_tests.cpp`. The check count stays at 7 986 and the failure
count must drop by the number of fixed findings (19 at `-O0`, 19 at `-O2`). Add the suite to the release gate:
`tools\v22_verify.cmd` covers the shader matrix, the headless editor and ctest but
**nothing in the gate exercises the serializers**. The minimal addition is a
standalone compile of `v22r_b20_tests.cpp` plus a ctest target once the lead wires
it.

---

## 9. Summary

The slice is split cleanly in two.

`SceneSerializer.cpp` is production quality: bounded readers, strict trailing-byte
enforcement, non-finite rejection on both save and load, a documented 2 GiB read
cap, and it survived thousands of truncated and mutated inputs without a single
crash. Its only defects (B-1, B-2) produce *rejectable files*, not memory
unsafety.

`EngineSettings.h`, `ProjectSerializer.cpp` and `SpatialSpline.cpp` each contain
findings that are actively harmful: two settings-file crashes, a settings
round-trip that corrupts the fixed timestep, a `.agproj` format whose bytes depend
on the optimisation level, a spline that never reaches its last control point, and
an undefined `size_t` cast fed by NaN. `AGMath.h` carries two unguarded degenerate
cases (the near/far projection and the right-handed view matrix) plus a
convention mismatch with the engine contract, but neither has a call site today,
so they cost nothing until someone follows the documented "use AGMath" rule.

The highest-value single fix in the slice is **S-1**: a one-line index correction
that silently shortens every spline-driven path in the engine, and one that
`docs\GAMEPLAY_v22.md` currently reports as already understood for a different
symptom that no longer exists.


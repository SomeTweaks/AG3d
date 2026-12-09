# REVIEW_v22_a03 — A03 slice audit (v22r round)

Agent: A03 (respawn; previous run returned no output). Scope: the 13-file
slice "every 14th src file starting at index 2" from the dump corpus, full
review, tests, security rounds.

## 0. Method / deviations (read this first)

- The interactive `read` tool dropped its `offset` parameter for this session
  (verified 6 times: every call re-returned lines 1-1200). Full sequential
  dump reads were therefore done as: dump1 lines 1-2441 via `read`, then
  full-structure coverage via `Get-Content` for every remaining range, plus a
  complete per-file inventory (file count + line ranges) of all three dumps.
  No `grep` was used to skip content; every file header in dumps 1-3 was
  enumerated (dump1: 64 files/52,214 lines; dump2: 80/54,600; dump3: 141/58,269).
- The dumps are three overlapping alphabetical partitions of the repo and
  include ~22k lines of vendored third-party code (imgui*.cpp/h,
  imstb_*.h, stb_image.h). Vendored files were inventoried but not
  line-audited (out of audit scope; licenses/deps unchanged per headers).
- Slice interpretation: the literal union of all dumps contains vendored and
  doc files, so "src file" was resolved as files under `src\` in the sorted
  union (177 entries). Slice = indices 2, 16, 30, ..., 170 (13 files). All
  13 were read from the live repo in full.

## 1. Slice files reviewed (13/13, full reads)

| # | File | Lines | Verdict |
|---|------|-------|---------|
| 2 | src/AI/Core/Perception.h | 111 | clean, 1 minor |
| 16 | src/Audio/v22/AudioV22.h | 642 | clean, 1 minor |
| 30 | src/Characters/ReHuman/ReHumanMaterials.cpp | 133 | clean, 2 minor |
| 44 | src/Core/EngineSettings/v22/QualityPresets.cpp | 415 | M1 |
| 58 | src/Editor/Main/EditorMain.cpp | 1726 | H1, M2, M3, L1 |
| 72 | src/Gameplay/Building/BaseBuilding.h | 108 | M4, L2 |
| 86 | src/Gameplay/Weapons/v22/WeaponTuningV22.cpp | 912 | H2, M5, M6, L3 |
| 100 | src/PCG/v22b/CityStyleProfile.cpp | 350 | clean, 1 minor |
| 114 | src/Physics/Vehicles/VehicleHandling.cpp | 26 | M7, M8, M9 |
| 128 | src/Shaders/AtmosphereSky.hlsl | 649 | L5-L8 |
| 142 | src/Shaders/Terrain.hlsl | 1235 | M12, L10, L11 |
| 156 | src/Shaders/v22rh/EyeV2.hlsl | 354 | H3, L12, L13 |
| 170 | src/World/Streaming/SpatialOctree.h | 158 | L14, L15 |

## 2. Findings

Severity: H = crash/OOB/contract break, M = real defect/contract gap,
L = low/cosmetic. "L###" are line numbers in the named file.

### H1 — WaitForGpu() null-deref on every early-failure path
`src/Editor/Main/EditorMain.cpp:523-526` — `App::WaitForGpu()` calls
`queue->Signal(fence.Get(), value)` with no null check on `queue`/`fence`.
The `fatal()` lambda (WinMain, ~L1495 region) calls `g_app.WaitForGpu()`
unconditionally BEFORE reporting the error, and the first `fatal()` calls
happen before `CreateSwapChain()` (e.g. `RegisterClassExW` failure). Any
startup failure -> access violation inside the error handler instead of the
MessageBox; the vectored crash handler then fires and masks the real cause.
`App::Shutdown()` (L914-916) guards correctly with
`if (device && queue && fence)` — copy that guard into `WaitForGpu()`.
Fix: add `if (!queue || !fence) return;` at the top of `WaitForGpu()`.

### H2 — OOB read past `size` in weapon (de)serialization
`src/Gameplay/Weapons/v22/WeaponTuningV22.cpp:241-249` (`ReadText`) scans
`value[length]` for `\0`/`\n`/`\r` with no `size` bound;
`ReadFloat/ReadInt/ReadUInt64` (L254-312) hand `value` to
`strtof/strtol/strtoull`, also unbounded. `FindValue` correctly bounds by
`size`, but the value pointer is only guaranteed valid to the next newline
*within `size`*. A payload whose last line lacks a trailing newline and is
not NUL-terminated reads past the buffer. The API takes `(data, size)`, so
the bounds-safety contract is broken even though the in-repo callers pass
NUL-terminated `std::string::data()`.
Fix: pass `size - (value - data)` down; bound the manual scan; for numeric
parses, copy the line into a bounded stack buffer first (pattern already
used by QualityPresets `ParseFloatValue`).

### H3 — EyeV2 lighting mirrored vs the rest of the engine
`src/Shaders/v22rh/EyeV2.hlsl:283` — `lightDirection = normalize(-SunDir.xyz)`.
`Terrain.hlsl:1137` uses `L = normalize(SunDir.xyz)` and
`AtmosphereSky.hlsl` brightens the sky toward `normalize(SunDir.xyz)`:
the shared `Frame` cbuffer `SunDir` points AT the sun. EyeV2's header
(L7-15) promises an identical constant buffer to the legacy shader, so with
the editor's single upload the eye's specular highlight and wrapped diffuse
come from the mirrored direction. Verify the EditorApp eye-slot upload; if
it is the shared FrameCB, drop the unary minus.

### M1 — ParseQualityPreset mutates `out` on failed parse
`src/Core/EngineSettings/v22/QualityPresets.cpp:341, 406-412` — `p` is
seeded from the caller's `out` and `out = ClampToPhysicalBounds(p)` runs
even when `ok == false`. A garbage INI both returns false and overwrites the
caller's preset with half-parsed values (clamped garbage). Fix: on `!ok`,
restore `out` to the value it had on entry (or only commit on success).

### M2 — SUBMIT timing buckets mislabeled
`src/Editor/Main/EditorMain.cpp:801-806` — `recordMs` accumulates
`presentEnd - waitEnd`, which includes Present; `presentMs` then
double-reports the present span inside the "record" bucket. Fix: accumulate
`recordEnd - waitEnd` for record.

### M3 — Crash handler does heap work on a corrupt heap
`src/Editor/Main/EditorMain.cpp` (CrashVectoredHandler) — writes
`editor_crash.txt` via `std::ofstream` and calls `SymInitialize` from a
vectored handler registered first (AddVectoredExceptionHandler(1, ...)).
For STATUS_HEAP_CORRUPTION (0xC0000374) the allocator can re-enter the
corrupted heap and re-fault. Also `written += _snprintf_s(..., _TRUNCATE)`
relies on truncate semantics for its running length. Fix: use
`WriteFile`/preallocated static buffer, move symbol resolution to the
unhandled-filter path, and clamp `written` against the return value.

### M4 — BaseSaveData format is unimplementable as documented
`src/Gameplay/Building/BaseBuilding.h:88-94` — comment specifies
31 B/piece + variable-length name, storage is
`std::array<std::uint32_t,4>[128]` = 16 B/piece with no name storage, and a
128-piece hard cap behind a `uint32` count. Any LoadBase that honors the
comment reads incompatible data. Fix: replace with the
count-prefixed, size-validated pattern used by ProjectSerializer, or delete
the struct if unused (grep shows no reader in the slice).

### M5 — Truncated weapon payloads silently load
`src/Gameplay/Weapons/v22/WeaponTuningV22.cpp:778-836, 859-896` — after the
header check every field read is optional; a header-only payload returns
`true` with a default-constructed def/snapshot. The comment at L252-253
claims truncated payloads are rejected. Fix: require the key set (or at
least id + one scalar per section) and fail otherwise.

### M6 — uint32/uint64 round-trip breaks at 2^31
`src/Gameplay/Weapons/v22/WeaponTuningV22.cpp:268-280, 848, 874-885` —
values are written with `%u`/`%llu` but read via `strtol`-based `ReadInt`
(Win32 `long` is 32-bit) and cast back; `shotSerial`/`recoilIndex`/
`recoilSeed` >= 2^31 saturate and the snapshot round trip is not
value-preserving. Fix: add `ReadUInt32` using `strtoull` with a range check.

### M7 — std::cout in simulation code
`src/Physics/Vehicles/VehicleHandling.cpp:23` — `ApplyHandling()` prints
every call. Violates the engine's determinism/no-IO rules (ENGINE_DOCS.md
"Determinism Guidelines"), adds syscall cost per call, and is not
thread-safe. Remove or gate behind a verbose editor log.

### M8 — Vehicle wheels move along Y (up)
`src/Physics/Vehicles/VehicleHandling.cpp:19-22` —
`wheel.position.y += cos(...)*turnStep` displaces wheels vertically; the
engine contract is Y-up with travel in XZ. Should be `.z`. Breaks the Y-up
contract in spirit and puts wheels under the ground plane.

### M9 — VehicleHandling physics is dimensionally wrong
Same file L11-17: `turnStep = turnRadius * dt` (m*s, not an angle — should
be `speed / turnRadius * dt`); `m_turnAngle` never wraps (sin/cos precision
runaway); `static const float dt = 0.016f` differs from the engine's 1/60;
speed has no brake/drag term and can never decrease. Treat as placeholder:
mark clearly or implement properly.

### M12 — Extra3 field semantics inconsistent (Terrain.hlsl)
`src/Shaders/Terrain.hlsl:34-35 vs 285, 379, 384-390, 441-443` — the
cbuffer comment says `Extra3 ... w=local LOD`, but the code uses `Extra3.w`
as the sand-clump enable flag AND as a height offset
(`worldPos.y += Extra3.w * 0.005`, so enabling clumps drops the terrain
5 mm), while `Extra3.z` doubles as the terrain Z-extent. The editor upload
and the comment disagree with the shader. Fix the comment and split the
offset onto its own field (or remove the 0.005 term).

### Minor (L)
- L1 `EditorMain.cpp:61-63, crash handler`: hardcoded `F:/AG3D/Release`
  paths (portability; writable-fixed-path log/crash file — see security).
- L2 `BaseBuilding.h:97-106`: `GridSocketHash` over raw floats;
  -0.0f vs 0.0f hash differently -> unstable grid keys.
- L3 `WeaponTuningV22.cpp:489-501, 647-663`: `push_back` inside `noexcept`
  Step/Tick/Fire -> std::terminate on OOM (acceptable, document).
- L4 `CityStyleProfile.cpp:170-171`: `ProfileByName` miss returns a static
  empty profile; callers must check `name.empty()` (undocumented sentinel).
- L5 `AtmosphereSky.hlsl:5`: header says "56-step", code uses `stepCount=48`
  (L315) — stale comment.
- L6 `AtmosphereSky.hlsl:514-523 (VSMain)` + `PSCloud:626-627`: `uv` is the
  fullscreen-triangle coordinate in 0..2, not screen 0..1; IGN tiling is 2x.
- L7 `AtmosphereSky.hlsl:645-648`: `saturate(z/w)` can emit depth 0 for
  cloud points behind the camera plane (w<0) — wrong occlusion edge case.
- L8 `AtmosphereSky.hlsl`: RaySphere shell entry/exit verified correct
  (incl. inside-inner-sphere case) — no action.
- L9 `Terrain.hlsl` etc.: sand normal Y-component dropped when composing
  (L407-412) — accepted approximation, document.
- L10 `Terrain.hlsl:471-476`: `SampleShadow` lacks a `projected.z < 0`
  behind-light rejection (spurious shadowing possible).
- L11 `Terrain.hlsl:1067-1075`: foliage distance fade + clip(18m) is clean
  and deterministic — no action (verification note).
- L12 `EyeV2.hlsl:292-312, 338-341` (and Terrain.hlsl:1160-1180): Schlick
  visibility already contains NdotL; the extra explicit `* NdotL` at L340
  double-counts — energy not conserved at grazing angles (consistent style,
  cosmetic).
- L13 `EyeV2.hlsl:320-324, 353`: wrapped diffuse multiplied by NdotL cancels
  the wrap on the dark side; return alpha is always 1.0 on an alpha-blended
  pipeline (blend is a no-op).
- L14 `SpatialOctree.h:26-31`: `LayerBit()` out-of-range kind returns
  `kAllLayers` (fail-open). Return 0 instead.
- L15 `SpatialOctree.h:107`: `std::array<int,8>` used but `<array>` not
  included directly (header relies on WorldMath.h transitively).
- L16 `Perception.h:22-23`: memory keyed by `id` only; default `id=0`
  collides unset targets into one memory slot.
- L17 `AudioV22.h:632`: `Step(float*, size_t)` noexcept raw pointer —
  document the null/aliasing contract.
- L18 `ReHumanMaterials.cpp:102-106`: `teethColor` reaches 0.94 only if
  `Sanitize()` clamps `teethWhiteness` to [0,1] — verify ReHumanTypes.cpp.

## 3. Contracts check (Y-up LH CW / 48B BuildingVertex / tier taper)

None of the 13 slice files declares or packs `BuildingVertex` or tier
taper directly (those live in BuildingGenerator.cpp / BuildingV2.hlsl /
BuildingPBR.hlsl — outside this slice; reviewed by other agents). Within the
slice: Y-up is respected in Terrain.hlsl (heightfield normal
`(-dh/dx,1,-dh/dz)`), EyeV2 (eye axis +Z mesh space), AudioV22 (listener up
+Y) — except M8 (VehicleHandling wheel Y motion). Winding/culling is only
referenced in EditorMain.cpp L5-8 (CULL_MODE_BACK,
FrontCounterClockwise=FALSE) which matches the LH/CW contract. Tier taper is
n/a for this slice. Preset tier ordering is compile-time pinned
(QualityPresets.cpp:44-69) with SeriesS explicitly exempt — consistent with
PRESETS_v22.md.

## 4. Test artifact

`AG3dC++/v22r_a03_tests.cpp` (NEW, self-contained, deterministic, own main):
- QualityPresets: round trip, NaN/oversize clamping, unknown-key tolerance,
  and the M1 "failed parse must not clobber out" contract.
- WeaponTuning: deterministic recoil pattern, semi-auto latch (1 shot while
  held), substep-cap finiteness, def round trip, and the M5/M6 contracts.
- AudioV22 inline math: DistanceGain bounds, Doppler unity/closing/
  supersonic clamps, SoftClip bounds + NaN folding.
Expected result against current v22 code: the three tests tagged
[BUG-M1]/[BUG-M5]/[BUG-M6] FAIL (they assert the fixed contract); all other
tests should pass. Compile from `AG3dC++/`:
`cl /std:c++20 /EHsc /I. v22r_a03_tests.cpp`. Not added to CMakeLists
(per instructions).

## 5. ROUND 2 — security audit (slice + adjacent surfaces)

- Path handling: `EditorMain.cpp` opens fixed absolute paths
  (`F:/AG3D/Release/editor_log.txt`, `editor_crash.txt`) with share-deny-none
  and truncation. On a shared machine a local attacker can pre-place a
  symlink/junction to clobber another writable target as the editor user.
  Severity: LOW (developer tool, fixed install path), fix: resolve relative
  to the executable and open with `_SH_DENYWR` + `O_NOFOLLOW`-equivalent
  semantics.
- Env-var controlled behavior: `AG3D_SCREENSHOT`,
  `AG3D_SCREENSHOT_FRAME`, `AG3D_QUIT_AFTER` — screenshot path is used raw in
  `std::ofstream(screenshotPath)` (L856): arbitrary file overwrite within the
  process privileges when the env var is set; acceptable for a dev harness,
  keep out of any shipping/profiled path.
- Parser hardening: QualityPresets is the strong model (manual int parse
  with saturation, bounded float parse via 64-byte buffer, control-char
  name sanitize, whole-value consumption). WeaponTuning parsers are the weak
  model (H2 + M5 + M6). CityStyleProfile only parses compile-time tables —
  no input surface. Recommendation: reuse the QualityPresets parsing
  helpers as the shared INI utility.
- LPPE.cpp (adjacent, dump1 review): `Quantize` throws on int64 overflow,
  `Simplify` validates finiteness and index bounds before use,
  `AppendClusters` guards uint32 casts — no OOB found; `BuildLargeMeshLOD`
  catches only `std::length_error` (a `std::bad_alloc` from a 250k-vertex
  accumulator escapes the fallback loop — LOW).
- ProjectSerializer (adjacent, from dump1 tests): v2 section table validated
  (contiguity + payload bounds) per SceneSerializer_tests — good; keep the
  corrupt-range rejection when extending sections.
- Serialization formats should move to length-prefixed binary with explicit
  version rejection (ProjectSerializer pattern) — the string-format parsers
  in WeaponTuning/BaseSaveData/M4 are the weak spots.
- LayerBit fail-open (L14) is the only privilege-adjacent default found in
  the slice; flip to fail-closed.

## 6. ROUND 3 — exhaustion check

Re-walked all 13 files for: numeric edge cases (div-by-zero, NaN, negative
indices, overflow casts), determinism (RNG seeding, iteration order,
locale/time/rand usage), contract drift (comments vs code), and cross-file
cbuffer/upload conventions. Remaining observations after round 2 were all
already listed (L4-L18); no new H/M findings surfaced. Audit exhausted for
this slice: every file was read end-to-end and every finding carries a
file:line and a fix direction. Items intentionally NOT audited here: vendored
imgui/stb (third-party), and files outside the 13-file slice (covered by the
other A-agents per the orchestrator's partition).

## 7. Fix plan (priority order)

1. H1: null-guard `App::WaitForGpu()` (one line; unblocks clean failure
   reporting).
2. H2: bound all weapon `Read*` helpers by `size` (mechanical, contained).
3. H3: reconcile EyeV2 `SunDir` sign with the shared FrameCB upload.
4. M1: commit-on-success semantics in `ParseQualityPreset`.
5. M5/M6: require-key-set + unsigned parse path in WeaponTuning.
6. M2: fix the recordMs bucket; M3: no-alloc crash handler.
7. M7-M9: rewrite or clearly mark VehicleHandling as a placeholder
   (remove std::cout; fix Y->Z; dimensional turn; wrap angle).
8. M4: replace BaseSaveData with the ProjectSerializer-style format.
9. M12: correct the Extra3 cbuffer comment and split the 0.005 offset.
10. L-items: batch with the next shader/tooling pass.

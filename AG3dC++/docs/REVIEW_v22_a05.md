# AG3D v22 Audit — Review Round 1 (Slice: files[4], files[18], …)

**Scope:** read-only review of the v22 slice (every 14th source file starting at index 4) plus the
root-level test files in that slice. Contracts audited: Y-up, left-handed, CW winding, 48-byte
`BuildingVertex`, monotonic tier taper, C++20 / D3D12 / SM 5.0, fixed-step determinism, no
`rand()`/`time()` in simulation, all RNG via `DeterministicRng` with explicit seeding.

**Slice (177 src files + 30 root test files = 207 total, sorted by path):**
1. `CityRoadGridGenerator_tests.cpp`   (idx 4)
2. `v22_feature_tests.cpp`             (idx 18)
3. `src/AI/Core/Perception.h`          (idx 32)
4. `src/Audio/v22/AudioV22.h`          (idx 46)
5. `src/Characters/ReHuman/ReHumanMaterials.cpp` (idx 60)
6. `src/Core/EngineSettings/v22/QualityPresets.cpp` (idx 74)
7. `src/Editor/Main/EditorMain.cpp`    (idx 88)
8. `src/Gameplay/Building/BaseBuilding.h` (idx 102)
9. `src/Gameplay/Weapons/v22/WeaponTuningV22.cpp` (idx 116)
10. `src/PCG/v22b/CityStyleProfile.cpp` (idx 130)
11. `src/Physics/Vehicles/VehicleHandling.cpp` (idx 144)
12. `src/Renderer/Renderer.cpp`        (idx 158)
13. `src/Shaders/RoadPBR.hlsl`         (idx 172)
14. `src/Shaders/v22fx/RainV2.hlsl`    (idx 186)
15. `src/World/Pathfinding/v22/GridNav.h` (idx 200)

**Verification:** standalone unit suite `v22r_a05_tests.cpp` compiles clean with
`cl /std:c++20 /EHsc /W4 /permissive- /I src` (MSVC 19.44, x64) and runs green
(`v22r_a05_tests: ALL TESTS PASSED`, exit 0). It links the dependency-light
`AudioV22.cpp` + `QualityPresets.cpp` and include-checks the remaining headers.

---

## 1. CityRoadGridGenerator_tests.cpp (root test file)

No source bugs — this is a test file. It is comprehensive and covers the documented
contracts well: road widths (avenue 14–21 m, street 4.5 m), triangulation
(`boundaryTriangles == size-2`), determinism across identical `Generate` calls,
invalid-boundary rejection (bow-tie, crossing polygon), NaN `blockSpacing` rejection,
`GradeTerrain` flattening, `RebuildNetworkMetadata` intersection logic, waterfront
promenade/curb height, street props (bounds, intersection separation, finiteness,
determinism), lot building hints, and road markings.

Observations (test-quality, not defects):
- **Line 142-144:** the repeat-seed determinism check compares only
  `roads[i].start.x` and `roads[i].end.z` (not `start.z`/`end.x`, not full equality) — weak but passes.
- **Line 158:** `variedSettings.seed += 1u` with `lineJitter = 0.0f` may not alter road
  geometry if the grid is purely block-spacing driven; the test passes only because
  something else is seed-dependent. Consider making the seed-sensitivity assertion
  conditional on jitter being enabled.
- **Lines 76-83:** exact `==` float equality on spline endpoints — consistent with the
  generator (endpoints copied from nodes) but fragile to refactor.

---

## 2. v22_feature_tests.cpp (root test)

No bugs. Golden-value pinning suite for `DeterministicRng`, `ApproxEqual`, `Hash32`,
`HashCombine`, `HashToFloat01`, `BuildingVertex` (48-byte static_assert), AGSC/AGPAK
v4/v1, and AGPROJ v2. Well written, independent reference-model goldens.

Minor:
- **Lines 190-221:** each `if (value != expected) { ++g_failures; }` block is followed by a
  redundant `Check(true, "…")` no-op assertion. The failure counting is correct, but the
  `Check(true, …)` adds noise.

---

## 3. src/AI/Core/Perception.h

Clean header. `PerceptionTuning` all public (ImGui-bindable). `CanSee`/`CanHear` are
`const noexcept`; `Update` mutates short-term memory and is correctly non-const.
`FindMemory` const/non-const overloads correct. `PerceptionFrame.primaryThreat{}` is
default-constructed when no threat — callers must gate on `hasThresh` (they do in tests).
No issues found.

---

## 4. src/Audio/v22/AudioV22.h

Clean, deterministic-by-construction audio core (44.1 kHz, 512-sample block, no static
mutable state, only `AGMath.h`). Inline helpers are well guarded:
- `SafeFrequency` (line 69): NaN ? 0, clamped to [0, 20000].
- `MixExponential` (line 78): geometric sweep, clamps inputs to =1 before `log`.
- `SoftClip` (line 86): NaN ? 0, input clamped to ±16, output clamped to ±1.
- `DistanceGain` (line 394): inverse distance with smooth floor past `maxDistance`.
- `DopplerPitchScale` (line 413): denominator clamped away from 0, scale clamped to
  `[1/limit, limit]`, non-finite ? 1.0.
- `EngineFiringFrequency`/`EngineRpmFromThrottle`/`EngineRpmNormalised` (lines 454-472):
  safe divisions, smoothstep shaping.

`ProceduralAudioEngine` uses PIMPL, `Step(...)` is `noexcept`, voice pool capped at 32,
handles return -1 when full (graceful degradation). No issues found.

---

## 5. src/Characters/ReHuman/ReHumanMaterials.cpp

Clean. Copies + `Sanitize()`s the descriptor (no caller mutation, line 8). `tipColor`
clamped to 1.0 (lines 35-39). Per-fabric `roughness`/`sheen` table (lines 47-96).
Feature bitmask built from sanitized descriptor fields (lines 108-129). `std::min` on
`hairColor * 1.5f + 0.02f` is safe post-`Sanitize`. No issues found.

---

## 6. src/Core/EngineSettings/v22/QualityPresets.cpp

Clean, deterministic. `constexpr` preset table (lines 33-39) with ordering
`static_assert`s (lines 44-69). `AppendFloat` shortest round-trip via `snprintf`/`strtof`
bit-compare (lines 139-153). Strict INI parsers; unknown keys ignored (forward
compatible); `ParseQualityPreset` returns `foundAny && ok` (malformed recognized value
fails the whole parse — matches doc).

Minor gap: the `static_assert`s (lines 45-69) bounds-check shadow resolution for indices
0, 1, 2, 4 but **not index 3 (SeriesS)** — SeriesS shadow resolution (1024) is only
runtime-clamped by `ClampToPhysicalBounds` (line 272). Not a defect (runtime guard
exists), but the compile-time ladder is incomplete for SeriesS.

---

## 7. src/Editor/Main/EditorMain.cpp

Clean Win32/D3D12 editor bootstrap. Device creation tries hardware adapters ? WARP ?
default adapter with `D3D_FEATURE_LEVEL_11_0` (more robust than `Renderer.cpp`). Flip
discard swap chain, frame pacing against refresh (no vsync stall), crash vectored handler
writes `editor_log.txt` + `editor_crash.txt` with stack frames.

Notably, this file **already reflects the audit S1 fix**: `WaitForGpu()` before
`g_editor.Shutdown()`/`g_app.Shutdown()` (lines 1713-1715), and the comment at lines
1709-1712 correctly identifies the root cause as the `whiteTexture` double-free (not a
GPU race). `AG3D_QUIT_AFTER`/`AG3D_SCREENSHOT` are parsed **once at startup** (lines
1604-1609, 1584-1594), addressing the audit S4 perf note. Log is fully buffered with
periodic flush (lines 69, 1699-1702). No issues found.

---

## 8. src/Gameplay/Building/BaseBuilding.h

**FINDING (serialization contract mismatch):** `BaseSaveData` (lines 87-94) documents a
packed binary record of "31 bytes (padded to 32)" per piece including a variable-length
name, but `pieceData[128]` stores only `std::array<std::uint32_t, 4>` (16 bytes) per
piece and a fixed `pieceCount`. The declared layout cannot hold `position` (12 B) +
`dimensions` (12 B) + `type` (1 B) + `gridSize` (4 B) + `nameLength` (2 B) + variable
`name`. The comment and the struct disagree; the actual save/load logic (in the `.cpp`)
must be checked against this. Recommend aligning the struct with the documented format
or updating the comment, and adding a version/magic guard.

---

## 9. src/Gameplay/Weapons/v22/WeaponTuningV22.cpp

Clean deterministic fixed-timestep `WeaponSim` (bounded substeps `kMaxSubstepsPerTick=8`,
tick-exact fire/reload, semi-auto latch, deterministic seeded recoil pattern, strict
line-based serialization with header magic `AG3D.WEAPON.DEF.1`/`AG3D.WEAPON.STATE.1`).

Minor:
- **Line 622:** `if (m_reserveAmmo < 0)` is dead code — `reserveAmmo` is initialized from
  `startingReserveAmmo` (=0) and only decremented by `transferred = reserveAmmo`, so it
  can never be negative. Remove or replace with an assert.
- **Lines 503-505:** when the substep cap is reached, excess accumulator is dropped
  (`m_accumulator = 0`) rather than carried — documented as the death-spiral guard;
  acceptable but loses a fraction of a tick.

---

## 10. src/PCG/v22b/CityStyleProfile.cpp

Clean deterministic theming. Profile table (`kProfiles`, lines 79-121), case-insensitive
lookup, `BlendProfiles` with saturation (line 180), `ApplyProfileToDistrict` renormalizes
archetype weights with a deterministic `DeterministicRng` seeded from
`HashCombine(seed, district)` + profile id (lines 236-238), per-seed density jitter
(lines 288-298). `ValidateProfiles` (lines 303-348) checks finiteness, floor heights >
0, `maxFloors >= minFloors >= 1`, blend/variation in [0,1], densities in [0,1] — NaN-safe
via `Saturate(x) != x`. No issues found.

---

## 11. src/Physics/Vehicles/VehicleHandling.cpp — DEFECTS FOUND

This is a stub with real contract/robustness violations:
- **Line 11:** `static const float dt = 0.016f;` hard-coded instead of `1.0f/60.0f`
  (~4% period error). Matches audit determinism violation **V5**. Replace with the shared
  fixed step.
- **Lines 20-21:** wheel movement added to `position.y` (world **up**) instead of `z`
  (forward). Violates the **Y-up** contract; vehicles would drive vertically.
- **Line 17:** `m_turnAngle` grows unboundedly (no wrap); `sin`/`cos` tolerate it but the
  angle drifts.
- No friction/deceleration; `m_currentSpeed` can go negative indefinitely (no clamping
  to = 0, no drag).
- **Line 23:** `std::cout` inside simulation code (side effect, not deterministic-critical
  but inappropriate).
- **Line 12:** stale comment "Assume `m_currentSpeed` member exists."

---

## 12. src/Renderer/Renderer.cpp — DEFECTS FOUND

- **Line 97 (DEFECT):** `g_cmd_list = g_d3d12.cmd_list.Get();` is executed **before**
  `cmd_list` is created (line 106), so the global `g_cmd_list` is null/stale.
  `Renderer_GetCmdList()` (line 174) correctly reads the live member, but any code using
  the cached global `g_cmd_list` gets null.
- **Line 170 (minor):** `g_d3d12.fence_value++` double-increments after the assignment at
  line 160 (`fence_value = wait_value`), producing skipped fence values (harmless but
  odd).
- **Line 45:** `D3D12CreateDevice(…, D3D_FEATURE_LEVEL_12_0, …)` requires FL 12_0 with no
  11_0/WARP fallback — less robust than `EditorMain.cpp`'s device creation.
- **Lines 121-125:** viewport assigned twice (duplicate).
- **Perf:** `Renderer_EndFrame` (line 150) blocks on the GPU every frame
  (`WaitForSingleObject(…, INFINITE)`), serializing CPU/GPU and killing parallelism.

---

## 13. src/Shaders/RoadPBR.hlsl

Correct PBR road shader matching the shared `Frame`/`Object` CB layout, Y-up LH CW,
`FrontCounterClockwise=FALSE`. Wetness/puddle/asphalt variation implemented
procedurally. Minor: **line 127** `texel = ShadowParams.xx` uses `.x` twice (ignores
`.y`) — acceptable only if shadow texels are square; use `ShadowParams.xy` for
anisotropic maps.

---

## 14. src/Shaders/v22fx/RainV2.hlsl

Clean texture-free rain shader (camera-facing streaks, optional compute splash stub).
Minor:
- **Line 213:** `RayGroundIntersect` returns fixed `(0, groundY, 0)` when `dir.y ˜ 0`
  (origin-independent) — rain velocity is downward so this is dormant.
- **CSMain** (line 218): declared `SV_POSITION`/`SV_TARGET0` outputs but writes nothing —
  an unused placeholder; the doc notes the splash buffer is "in practice" external.

---

## 15. src/World/Pathfinding/v22/GridNav.h — DEFECT FOUND

Clean deterministic A* with octile heuristic, `DeterministicRng` tie-breaking, FNV-1a
hash, LRU path cache.

- **DEFECT (lines 147-152):** `PathCache::Lookup` returns
  `const std::vector<…>*` pointing **into the internal `cache_` vector**, but
  `PathCache::Insert` (line 151) `push_back`s and can reallocate `cache_`, dangling any
  previously returned pointer ? use-after-free hazard. `docs/NAV_v22.md:407` even notes
  "pointer equality possible via Lookup", which makes this likely to be relied upon.
  Fix: return by const reference + copy, or stable storage (`std::deque`/`std::list`/
  indices), and document pointer stability.
- **Line 94:** typo `kOctiteAxis` ? should be `kOctileAxis`.
- **Line 93:** `kOctileDiagonal = 1.412f` (comment cites v2 ˜ 1.4142) — deliberate
  353/250 rational approximation, acceptable.

---

## Summary

| File | Status | Key findings |
|------|--------|--------------|
| CityRoadGridGenerator_tests.cpp | Test, OK | weak determinism compare (L142-144) |
| v22_feature_tests.cpp | Test, OK | redundant `Check(true)` (L190-221) |
| src/AI/Core/Perception.h | OK | none |
| src/Audio/v22/AudioV22.h | OK | none |
| ReHumanMaterials.cpp | OK | none |
| QualityPresets.cpp | OK | SeriesS shadow not static-asserted (L45-69 gap) |
| EditorMain.cpp | OK | already reflects S1/S4 fixes |
| BaseBuilding.h | ISSUE | BaseSaveData layout vs comment mismatch (L87-94) |
| WeaponTuningV22.cpp | OK | dead code `reserveAmmo < 0` (L622) |
| CityStyleProfile.cpp | OK | none |
| **VehicleHandling.cpp** | **DEFECTS** | hard-coded dt (L11), Y-up violation (L20-21), no friction |
| **Renderer.cpp** | **DEFECTS** | stale `g_cmd_list` (L97), fence double-inc (L170), FL12_0 only (L45), GPU block (L150) |
| RoadPBR.hlsl | OK | minor `ShadowParams.xx` (L127) |
| RainV2.hlsl | OK | minor stub CSMain, RayGroundIntersect (L213) |
| **GridNav.h** | **DEFECT** | `Lookup` pointer dangles on `Insert` realloc (L147-152) |

**Recommendation priority:** (1) GridNav Lookup pointer stability, (2) Renderer.cpp
`g_cmd_list` stale global + blocking EndFrame, (3) VehicleHandling.cpp Y-up/dt stub
defects, (4) BaseBuilding.h serialization layout mismatch.

---

**Step 7 complete — review written.** Round 2 (security audit) appends to this same document next.

---

# Round 2 — Security Audit (appended to REVIEW_v22_a05.md)

**Scope:** security review of the same 15-file slice: memory safety, input validation,
integer/buffer overflows, use-after-free/double-free, deserialization safety, predictable
RNG, and contrast with the repo-wide security audit (dump2 findings F-01…F-18, which
cover the `game\network`/`Othersource` surface and are **out of slice**).

## Method

Read each slice file for: unchecked reads/writes, overflow-prone arithmetic, missing
bounds checks, unsafe C library calls, deserialization of untrusted data, and RNG
predictability. Where a slice module mirrors a pattern flagged repo-wide (e.g. `std::stoi`
without try/catch ? F-15), note whether the slice repeats it.

---

## Slice security findings

### 1. CityRoadGridGenerator_tests.cpp — test file, no attack surface
Pure test; no security relevance.

### 2. v22_feature_tests.cpp — test file, no attack surface
Pure test; reads/writes only temp files it owns. No security relevance.

### 3. src/AI/Core/Perception.h — OK
No untrusted input parsing; all members are plain data. `CanSee`/`CanHear` take `Vector3`
by const ref and perform only finite math. No security issues.

### 4. src/Audio/v22/AudioV22.h — GOOD PRACTICE
Defensive by design:
- `SafeFrequency` (L69) maps non-finite ? 0 and clamps to [0, 20000] Hz — prevents NaN
  from entering phase increments.
- `SoftClip` (L86) maps non-finite ? 0 and clamps output to ±1 — output can never blow
  up the mixer.
- `DistanceGain`/`DopplerPitchScale` guard denominators and clamp ranges.
- All DSP advances exactly one sample per call; no dynamic allocation in the tick loop
  (PIMPL + fixed voice pool of 32). No heap-spray or DoS via voice allocation.
No security issues; this is the pattern other modules should copy.

### 5. ReHumanMaterials.cpp — OK
Sanitizes a copy of the descriptor (L8) so the caller's object is never mutated and
out-of-range controls are clamped before they reach material values. No untrusted file
parsing here. No security issues.

### 6. QualityPresets.cpp — GOOD PRACTICE (contrast repo-wide F-15)
Repo-wide finding F-15: `EngineSettings.cpp` uses `std::stoi`/`std::stof` with no
try/catch ? a malformed `.agproj` throws and terminates. **QualityPresets does not
repeat this.** Its parsers (`ParseIntValue` L177, `ParseFloatValue` L199,
`ParseBoolValue` L165) are strict, return `bool`, never throw, saturate magnitudes, and
`ParseQualityPreset` fails closed (`foundAny && ok`) on any malformed recognized value.
Unknown keys are ignored (forward compatible). This is a model for the settings loader.

### 7. EditorMain.cpp — OK
No untrusted input parsing beyond `std::getenv` (parsed once, at startup) and the crash
handler. `Log`/`LogError` use variadic `vfprintf` but all call sites pass literal format
strings (no format-string-as-data). No security issues.

### 8. BaseBuilding.h — ISSUE (deserialization safety)
`BaseSaveData` (L87-94) documents a packed format with a variable-length name, but the
struct holds only 16 bytes/piece and no length-prefixed name. If `SaveBase`/`LoadBase`
(the `.cpp`) trust the documented layout while reading untrusted `.base` files, a
mismatched `pieceCount` or name length could cause out-of-bounds reads or heap
corruption. **Fix:** add a magic/version header, cap `pieceCount`, length-prefixed name
with a max, and validate every read against remaining file size — mirroring
`SceneSerializer.cpp` (cited as the reference pattern in F-15's "verified not findings").

### 9. WeaponTuningV22.cpp — OK
Fixed-timestep simulation; all parsing is strict line-based (`FindValue`/`ReadInt`/
`ReadFloat` return `bool`, never throw). Serialization magic headers are checked
(`StartsWith`, L779/859) so foreign payloads are rejected. No overflow-prone arithmetic
in the tick loop (bounded substeps, fixed pool). No security issues.

### 10. CityStyleProfile.cpp — OK
Pure data transforms; all floats clamped via `Saturate`/`ClampFloorHeight`; `ValidateProfiles`
rejects non-finite/out-of-range tables before use. No untrusted input. No security issues.

### 11. VehicleHandling.cpp — LOW (robustness, not exploitable)
Hard-coded `dt = 0.016f` (L11) and Y-up-violating movement (L20-21) are correctness
defects, not memory-safety issues. `std::cout` (L23) is a side effect but not a security
boundary. No untrusted input. Mark as robustness hardening only.

### 12. Renderer.cpp — MEMORY-SAFETY CONCERNS
- **L97:** stale null `g_cmd_list` (captured before `cmd_list` exists). Any caller using
  the global instead of `Renderer_GetCmdList()` dereferences null ? crash. Fix: remove
  the stale global or assign it after line 106.
- **L150:** `Renderer_EndFrame` blocks on GPU every frame — availability/DoS under load,
  not memory corruption.
No heap overflow or double-free in this file. Low severity.

### 13. RoadPBR.hlsl / 14. RainV2.hlsl — OK
Shaders; no untrusted data paths, no buffers sized from input. Minor shadow-texel
anisotropy note (L127) is visual, not security.

### 15. GridNav.h — MEMORY-SAFETY DEFECT (use-after-free hazard)
- **L147-152:** `PathCache::Lookup` returns a raw pointer into the internal `cache_`
  vector; `Insert` (L151) `push_back`s and may reallocate, dangling every previously
  returned pointer. `docs/NAV_v22.md:407` advertises "pointer equality possible via
  Lookup", encouraging callers to retain these pointers across `Insert` calls ? classic
  use-after-free. **Fix:** return `const std::vector<…>&` plus a copy-on-write, or use
  stable storage (`std::deque`, `std::list`, or index handles), and document pointer
  stability. This is the most serious defect in the slice.

---

## Cross-cutting security observations

- **Determinism vs. predictability:** The slice correctly uses `DeterministicRng`
  (xorshift32, explicit seed) everywhere (AudioV22, QualityPresets, GridNav tie-break,
  CityStyleProfile jitter). This guarantees reproducibility but is **not** a CSPRNG —
  none of these modules use it for security decisions (no session IDs, nonces, or
  authentication), so predictability is acceptable here. Contrast repo-wide F-11
  (time-seeded `rand()` for network-visible values), which the slice correctly avoids.
- **Deserialization pattern:** `SceneSerializer`/`ProjectSerializer` (out of slice but
  referenced) are the reference pattern (bounded reads, `isfinite`, strict remaining
  bytes). `BaseBuilding.h` (slice) does **not** yet follow it — see finding #8.
- **No format-string-as-data:** the slice avoids passing untrusted strings as format
  arguments (contrast repo-wide F-03).
- **No uncaught `std::stoi`/`std::stof`:** the slice avoids the F-15 pattern (contrast
  `EngineSettings.cpp`).

## Priority (security)

1. **GridNav.h** `Lookup`/`Insert` pointer invalidation — use-after-free hazard.
2. **BaseBuilding.h** unchecked deserialization layout — potential OOB on untrusted files.
3. **Renderer.cpp** stale `g_cmd_list` global — null-deref crash.

---

**Round 2 complete — security audit appended.** Round 3 (fresh-eyes re-review) appends next.

---

# Round 3 — Fresh-Eyes Re-Review (appended to REVIEW_v22_a05.md)

**Method:** re-read each slice file independently, treating the Round 1 findings as
claims to verify (not as given). Confirm or retract each finding, check for false
positives, look for anything Round 1 missed, and finalize severity/priority.

---

## Re-verification of Round 1 findings

| # | Finding | File:Line | Round 3 verdict |
|---|---------|-----------|-----------------|
| S-1 | `PathCache::Lookup` returns pointer into `cache_`; `Insert` may reallocate | GridNav.h L147-151 | **CONFIRMED.** `cache_` is `std::vector<CacheEntry>`; `Insert` `push_back`s (declared noexcept L151) and can reallocate. Any retained `Lookup` pointer dangles. `docs/NAV_v22.md:407` ("pointer equality possible via Lookup") encourages retention. Real use-after-free hazard. |
| S-2 | `BaseSaveData` doc (31 B/piece + var name) vs struct (4×u32 = 16 B/piece, no name field) | BaseBuilding.h L87-94 | **CONFIRMED.** Comment and struct disagree; untrusted `.base` load could OOB-read. |
| S-3 | `g_cmd_list` assigned before `cmd_list` exists | Renderer.cpp L97 vs L106 | **CONFIRMED.** Global is null/stale; `Renderer_GetCmdList()` (L174) is the safe accessor. |
| S-4 | `fence_value` double-increment | Renderer.cpp L160 vs L170 | **CONFIRMED** but benign (skipped fence values, no corruption). Downgraded to note. |
| S-5 | FL 12_0 required, no WARP/11_0 fallback | Renderer.cpp L45 | **CONFIRMED.** Less robust than EditorMain.cpp; on FL-11_0-only hardware the renderer fails to init while the editor would succeed. |
| S-6 | Duplicate viewport assignment | Renderer.cpp L121-125 | **CONFIRMED** harmless duplicate. |
| S-7 | `Renderer_EndFrame` blocks on GPU every frame | Renderer.cpp L150 | **CONFIRMED** perf/availability issue, not memory corruption. |
| V-1 | hard-coded `dt = 0.016f` (˜4% period error) | VehicleHandling.cpp L11 | **CONFIRMED.** Violates shared fixed-step contract; matches audit determinism V5. |
| V-2 | movement applied to world Y (up) instead of Z (forward) | VehicleHandling.cpp L20-21 | **CONFIRMED.** Violates Y-up contract. |
| V-3 | unbounded `m_turnAngle`; no friction/deceleration; speed can go negative | VehicleHandling.cpp L13-22 | **CONFIRMED** robustness defects. |
| Q-1 | `QualityPreset` has no `operator==` | (test infra only) | **CONFIRMED** — caused the initial test compile failure; fixed in `v22r_a05_tests.cpp` by field comparison. Not a source defect. |
| Q-2 | SeriesS shadow resolution not covered by ordering `static_assert`s | QualityPresets.cpp L45-69 | **CONFIRMED.** Runtime clamp (L272) covers it; compile-time ladder incomplete for index 3. |

## New observation from fresh eyes

**Perception.h — potential pointer stability issue (verify):** `FindMemory` returns
`Memory*` into `std::vector<Memory> m_memory` (L103-104, L107). If a caller retains the
pointer and `Update` subsequently pushes a new stimulus (causing `m_memory` growth /
reallocation), the retained pointer dangles. The header alone doesn't show the call
pattern; **verify** that `FindMemory` results are never retained across an `Update`
that may grow `m_memory`. If they are, copy-by-value or index-based lookup is safer.
Marked **verify, not a confirmed defect.**

## Re-check of files marked OK

- **Perception.h:** finite math only, const correctness correct. OK.
- **AudioV22.h:** `SafeFrequency`/`SoftClip` NaN-fortified; fixed voice pool; no tick-loop allocation. OK — model pattern.
- **ReHumanMaterials.cpp:** sanitizes copy, clamps tipColor. OK.
- **WeaponTuningV22.cpp:** strict `bool`-returning parsers, magic-header rejection, bounded substeps, fixed pool. OK.
- **CityStyleProfile.cpp:** all floats `Saturate`-clamped; `ValidateProfiles` rejects bad tables before use. OK.
- **RoadPBR.hlsl / RainV2.hlsl:** shaders, no input-sized buffers. OK (minor anisotropy note L127; dormant RayGroundIntersect branch L213).
- **EditorMain.cpp:** literal format strings only; env parsed once at startup; clean shutdown with `WaitForGpu`. OK.

## Final severity/priority

**P1 (fix before release):**
1. GridNav.h `Lookup`/`Insert` pointer invalidation ? use-after-free (S-1).
2. BaseBuilding.h deserialization layout mismatch on untrusted `.base` files (S-2).
3. Renderer.cpp stale `g_cmd_list` global null-deref (S-3).

**P2 (hardening):**
4. VehicleHandling.cpp Y-up violation + hard-coded `dt` + no friction (V-1/V-2/V-3) — correctness, not exploitable.
5. Renderer.cpp FL-12_0-only device creation (S-5) — portability/availability.
6. QualityPresets.cpp SeriesS not in compile-time ordering ladder (Q-2) — minor.

**Verify (not a confirmed defect):**
7. Perception.h `FindMemory` pointer retention across `m_memory` growth.

## Cross-check against repo-wide audit (dump2)

The slice correctly **avoids** the repo-wide defects it could have repeated:
- F-15 (`std::stoi`/`std::stof` without try/catch ? termination): QualityPresets uses strict `bool`-returning parsers. ?
- F-03 (format-string-as-data): EditorMain passes only literal formats. ?
- F-11 (time-seeded `rand()` for network-visible values): slice uses seeded `DeterministicRng`, no `rand()`/`time()`. ?

The two confirmed memory-safety defects (GridNav, BaseBuilding) are in-scope and should be
treated with the same urgency as repo-wide P0/P1 findings.

---

**Round 3 complete — all Round 1 findings confirmed (S-4/S-6 downgraded to notes), one
new verify item added (Perception.h FindMemory pointer stability), final priority
established. Audit of slice complete.**

**Deliverables:**
- `F:\AG3D\AG3dC++\v22r_a05_tests.cpp` — new unit test file (own file; compiles & runs green).
- `F:\AG3D\AG3dC++\docs\REVIEW_v22_a05.md` — full review + Round 2 security audit + Round 3 re-review (this file).
- No existing file modified; `CMakeLists.txt` untouched.

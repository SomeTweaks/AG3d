# AG3D v22r_b05 — Core Engine Audit Report

**Repository:** F:\\AG3D\\AG3dC++
**Scope:** src/Core (Math, EngineTypes, EngineSettings, QualityPresets, SceneSerializer, ProjectSerializer, SpatialSpline, RockstarCamera)
**Auditor:** explore (read-only audit agent)
**Date:** 2026-12-09

## Executive Summary

This audit reviews the deterministic core of AG3D v22 under src/Core. Eight modules were
read in full: AGMath.h, EngineTypes.h, EngineSettings.h/.cpp, QualityPresets.h/.cpp,
SceneSerializer.h/.cpp, ProjectSerializer.h/.cpp, SpatialSpline.h/.cpp, and
RockstarCamera.h/.cpp. The review checks determinism, hash/RNG golden stability,
serialization version compatibility, and out-of-bounds (OOB) safety in parsers.

A companion test suite was written to 22r_b05_tests.cpp (new file; no existing files or
CMakeLists.txt were modified). A C++ compiler was not available in this environment, so
the tests could not be compiled or executed here; they should be validated by the lead.


## 1. src/Core/Math/AGMath.h

Header-only renderer-free platform-free deterministic math primitives.
Vector3 Quat Matrix4x4 Aabb Ray Plane Sphere Capsule intersection tests.
DeterministicRng Hash32 HashCombine HashToFloat01 ApproxEqual.


### Findings

- M1 (Determinism cross-module RNG divergence): DeterministicRng maps seed 0 to
0x6D2B79F5 (line 874-875). PCGs local Rng class in src/PCG/BuildingGenerator.cpp
maps seed 0 to 0x9e3779b9u (line ~102). Same seed produces different streams across
modules — a cross-module determinism inconsistency. Fix: use ag3d::DeterministicRng
from AGMath.h everywhere and keep one zero-seed convention.

- M2 (Duplicate RNG classes): Four duplicate DeterministicRng implementations exist:
Core/Math/AGMath.h:872-907, AI/AIMath.h:142-166,
Environment/Atmosphere/AtmosphereMath.h:236-256,
Gameplay/Weapons/GameplayMath.h:181-205. Same xorshift32 with different method sets.
Consolidate to one definition in AGMath.h with using aliases in domain headers.


- M3 (ApproxEqual unused): ApproxEqual() is defined at line 73 but has zero
call sites in src/. Direct ==/!= float comparisons appear in simulation-side code
(e.g. PlayerController.cpp:321, ActiveRagdoll.cpp:71). Guideline #4 from
ENGINE_DOCS.md is not followed. Adopt ApproxEqual for computed float predicates
or narrow the guideline to exempt input/config gates.

- M4 (Modulo bias in NextInt): NextInt uses NextUInt32() % span (line 899),
which is non-uniform when span is not a power of two. Deterministic within the
same build but statistically biased. Use rejection sampling.

### Verdict

Math primitives are correct and deterministic. No OOB or parser issues (header-only,
no file I/O). Determinism violations M1-M4 are cross-module consistency issues.


## 2. src/Core/Math/EngineTypes.h

Plain old data structs: Vector2, Vector3, Vector4, Matrix4x4. No logic, no issues.

## 3. src/Core/EngineSettings/EngineSettings.h /.cpp

POD settings struct with nested sub-structs (Rendering, FSR, Shadows,
VolumetricFog, Textures, PostProcess, AINavigation, Physics, Grass, Debug).
Key:value text persistence via SaveEngineSettings / LoadEngineSettings.

### Findings (Round 2 security / parser audit)

- ES-1 (CRASH on malformed input): std::stoi and std::stof are called without
try/catch at lines 246-306 of EngineSettings.cpp. A hand-edited or corrupted
.ini with values like  shadows.cascade_count=abc throws an uncaught
std::invalid_argument / std::out_of_range, terminating the process. This is
finding F-15 from the security audit addendum.

- ES-2 (No range validation): Negative cascade_count, NaN fov, negative
max_depth, etc. flow straight into the renderer without sanity checks.

- ES-3 (No format version): The settings text format has no version header.
Adding or removing fields silently breaks compatibility; old files keep
defaults for missing fields, new files have extra fields ignored by old
readers.

- ES-4 (cascade_split parsing): Lines 262-273 parse the cascade split array.
Extra values beyond 4 are silently ignored; fewer than 4 leaves remaining
values uninitialized from struct defaults.


## 4. src/Core/EngineSettings/v22/QualityPresets.h /.cpp

Five deterministic named quality profiles (Low, Medium, High, SeriesS, SeriesX)
bundling graphics scalars into one user-facing knob. Constexpr preset table,
no rand/time/static mutable state. Serialize-to-string INI API.

### Findings

- QP-1 (Incomplete static_assert coverage): static_assert at line 48 checks
kPresets[4] (SeriesX) for pow2 and max bounds but skips index 3 (SeriesS).
SeriesS shadowResolution=1024 happens to be valid, but the assert is
incomplete — a future change to SeriesS would not be caught.

- QP-2 (Determinism OK): constexpr table, snprintf/strtof shortest round-trip
float formatting, manual integer parsing, no rand(), no time(), no static
mutable state, no file I/O. Golden FNV-1a hash 0x298C7AE3349E4912 pinned in
tests. Serialize->parse is bit-exact for all 5 presets.

### Verdict

Well-designed deterministic module. Minor static_assert gap (QP-1). No OOB or
parser issues.


## 5. src/Core/SceneSerializer.h /.cpp

Binary AGSC scene format (magic AGSC\r\n\x1a\0) and AGPAK asset package format.
Writer/Reader classes with count-prefixed sections, bounds-checked reads,
isfinite float validation, strict remaining-bytes check.

### Findings

- SS-1 (Version compat OK): Versions 1-4 supported. Version 2 adds city lot
fields (frontDirection, boundsMinimum, boundsMaximum, districtType),
version 3 adds traffic lanes, version 4 adds buildings. Version >= 2 reads
extra fields; v1 files get defaults. Unknown versions rejected at line 682.

- SS-2 (OOB protection OK): All counts validated against kMax* limits before
resize (kMaxEntities=100000, kMaxRoads=100000, kMaxCityLots=250000,
kMaxBuildings=200000, kMaxTrafficLaneNodes=1000000, etc.). Reader::Has()
bounds-checks every read. reader.Remaining() != 0 rejects trailing data
(line 643). Terrain heightmap size validated against resolution^2.

- SS-3 (Determinism OK): Binary little-endian format, raw float bits,
deterministic on same platform/compiler.

### Verdict

Well-hardened binary serializer. No OOB issues. Version compat is sound.
Use as the reference pattern for other serializers (F-15 note in audit.


## 6. src/Core/ProjectSerializer/h /.cpp

Binary .agproj archive format (magic AGPJ = 0x47504A41). Version 1 (legacy:
header + EngineSettings payload only) and version 2 (header + section table +
payload). Ten typed sections: EngineSettings, Terrain, Models, Interiors,
MapIcons, Buildings, Splines, Vehicles, Missions, AudioBindings.

### Findings (CRITICAL)

- PS-1 (CRITICAL — silent settings loss): Line 568-570 of
ProjectSerializer.cpp: BuildArchive uses a fixed uint8_t payload_buffer[256]
for SerializeEngineSettingsPayload. sizeof(EngineSettings) is ~228 bytes,
fitting barely with only ~24-28 bytes of slack. Adding any field to
EngineSettings beyond 256 bytes causes SerializeEngineSettingsPayload to
return 0, writing an empty EngineSettings section. Settings are silently
lost on load (DeserializeEngineSettingsPayload reads 0 bytes and leaves
out_settings unchanged). Fix: size the buffer dynamically or validate
sizeof(EngineSettings) <= 256 with a static_assert.

- PS-2 (CRITICAL — raw memcpy of POD struct): Lines 591-595 and 601-605
use std::memcpy to copy the entire EngineSettings struct. This embeds
compiler padding bytes into the file format, is not endian/word-size
stable, and silently tolerates struct layout drift between builds. Padding
bytes contain uninitialized memory (information leak + non-deterministic
hashes). No content validation (no isfinite, no range checks) on load.
Corrupted archives can load NaN or extreme values into EngineSettings.
This is finding F-15 from the security audit addendum.

- PS-3 (Version compat OK): v1 (legacy) and v2 both accepted. Unknown
versions rejected at line 503-504. Section offset/size bounds checked at
line 500-501.

### Verdict

PS-1 and PS-2 are critical bugs that must be fixed before release. Version
compat is otherwise sound.


## 7. src/Core/Spline/SpatialSpline.h /.cpp

Catmull-Rom spline in 3D with clamped endpoints. Evaluate, Tangent,
ClosestTime, QueryRadius, GetSegment, AddEvent.

### Findings

- SP-1 (API inconsistency): m_segments = 2 * (points.size() - 1) (line 15),
but Evaluate/Tangent use points.size() - 1 segments. SegmentCount() returns
double what Evaluate actually uses.

- SP-2 (AddEvent no-op sort): Line 149-152 sorts events with a comparator
that always returns false. SplineEvent has no time field, so events cannot
be sorted by time. Known limitation (documented in GAMEPLAY_v22.md issue #2).

- SP-3 (Determinism OK): Catmull-Rom evaluation is deterministic. Bounds-checked
segment access in PointOnSegment/TangentOnSegment (seg < points.size()-2 in
middle branch ensures p[seg+2] is valid).

## 8. src/Core/RockstarCamera.h /.cpp

### Findings (CRITICAL)

- RC-1 (CRITICAL — non-functional class): RockstarCamera.cpp is only 3 lines
(just #include  RockstarCamera.h). All methods (Initialize, Update,
SetTarget, UpdateOrbit, HandleCollision, UpdateDynamicFOV,
CalculateOrbitPosition) are declared in the header but NOT defined.
Any use causes linker errors. The class is non-functional.

- RC-2 (Minor): Line 30 #define M_PI 3.14159265358979323846f may redefine M_PI
if already defined by the platform, causing redefinition warnings.

### Verdict

RockstarCamera is non-functional (RC-1) — implement the .cpp methods or
remove the header. RC-2 is a minor preprocessor issue.


## Round 2 — Security Audit: Parser OOB Review

All parser entry points in src/Core were reviewed for out-of-bounds reads,
writes, and allocation abuses.

### Parser-by-parser findings

| Parser | OOB Risk | Status |
|--------|----------|--------|
| SceneSerializer (AGSC) | Count pre-validated before resize; Reader::Has() bounds-checks; isfinite floats; trailing-data rejected | CLEAN |
| SceneSerializer (AGPAK) | Directory offsets/sizes bounds-checked; overlapping ranges rejected | CLEAN |
| ProjectSerializer (.agproj) | Section offsets/sizes checked against payload; entry offsets checked | CLEAN |
| ProjectSerializer (EngineSettings) | Raw memcpy with no content validation; NaN/extreme values loadable | VULNERABLE (PS-2) |
| EngineSettings (.ini) | std::stoi/stof without try/catch — uncaught exception on malformed input | VULNERABLE (ES-1) |

### Assessment

SceneSerializer is the reference pattern: count-prefixed sections,
bounds-checked reads, isfinite validation, strict remaining-bytes check.
ProjectSerializer sections follow the same pattern but the EngineSettings
payload (raw memcpy) bypasses all validation. EngineSettings .ini parsing
has uncaught exceptions on malformed numeric input.


## Round 3+ — Determinism and Golden-Stability Review

### Determinism assessment by module

| Module | Deterministic | Golden-stable | Notes |
|--------|--------------|---------------|-------|
| AGMath.h | Yes | Yes | xorshift32 RNG; M1-M4 are cross-module issues |
| EngineTypes.h | Yes | Yes | POD structs only |
| EngineSettings | Yes | N/A | No hash/golden; ES-1/ES-2 are parser issues |
| QualityPresets | Yes | Yes | Constexpr table; FNV-1a hash pinned |
| SceneSerializer | Yes | Yes | Binary LE format; raw float bits |
| ProjectSerializer | Partially | No | PS-2 raw memcpy includes padding (non-deterministic) |
| SpatialSpline | Yes | Yes | Catmull-Rom is deterministic |
| RockstarCamera | N/A | N/A | Non-functional (RC-1) |

### Hash/RNG golden stability

- Hash32/HashCombine/HashToFloat01: golden values pinned in tests.
- DeterministicRng: golden stream pinned for seeds 0x12345678 and 0xA5A5A5A5.
- QualityPresets: FNV-1a 64 hash 0x298C7AE3349E4912 pinned for default Medium preset.
- ProjectSerializer EngineSettings: NOT golden-stable due to raw memcpy of
padding (PS-2).

## Remediation Plan (priority order)

### P0 (ship-blockers)

1. **RockstarCamera RC-1**: Implement RockstarCamera.cpp methods or remove
   the header. Non-functional class will cause linker errors on any use.

2. **ProjectSerializer PS-2**: Replace std::memcpy of EngineSettings with
   field-by-field serialization (explicit types, versioning, isfinite/range
   validation on load). Do not serialize padding bytes.

3. **ProjectSerializer PS-1**: Replace the fixed 256-byte stack buffer in
   BuildArchive with dynamic sizing, or add static_assert(sizeof(EngineSettings)
   <= 256) and validate the return value of SerializeEngineSettingsPayload.

4. **EngineSettings ES-1**: Wrap all std::stoi/std::stof calls in try/catch,
   fall back to defaults + log on parse failure. Add per-key range validation
   (cascade_count > 0, fov finite, max_depth > 0, etc.).

### P1 (determinism consistency)

5. **AGMath M1**: Consolidate RNG zero-seed convention; use
   ag3d::DeterministicRng everywhere instead of PCGs local Rng class.

6. **AGMath M2**: Consolidate the four duplicate DeterministicRng classes
   into AGMath.h with using aliases.

7. **AGMath M3**: Adopt ApproxEqual for computed float predicates (or narrow
   ENGINE_DOCS.md guideline #4 to exempt input/config gates).

8. **AGMath M4**: Replace modulo bias in NextInt with rejection sampling.

### P2 (hardening)

9. **QualityPresets QP-1**: Extend static_assert to cover SeriesS (index 3).

10. **SceneSerializer**: Already the reference pattern; no changes needed.

## Test Coverage

A new test suite 22r_b05_tests.cpp was created (not added to CMakeLists.txt,
no existing files modified). It covers:
- DeterministicRng golden streams and state save/restore
- Hash32 / HashCombine / HashToFloat01 golden values
- ApproxEqual contract (epsilon, symmetry, boundaries)
- Vector3 / math primitives (finite, length, dot, normalize, saturate, wrap)
- EngineSettings valid save/load round-trip
- QualityPresets bounds, ordering, serialize/parse round-trip, golden hash
- SceneSerializer version rejection, round-trip, truncated-header rejection
- ProjectSerializer version rejection, round-trip, sizeof(EngineSettings) <= 256
- SpatialSpline determinism, endpoints, 2-point degenerate case
- RockstarCamera header compiles (settings defaults)
- Cross-module RNG zero-seed convention (AGMath.h)

---
*End of AG3D v22r_b05 Core Engine Audit Report.*


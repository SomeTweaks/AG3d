# AG3D v22 PCG Audit Report - Round j04 (PCG round 6)

**Auditor:** explore (read-only analysis)
**Date:** 2026-12-10
**Scope:** All 16 files under src\PCG (round 6 for PCG), plus the AGMath RNG
contract they depend on. Security-focused re-pass in Round 2; exhaustion pass
in Round 3.
**Output:** This document + `v22r_j04_tests.cpp` (173 checks, 0 failures,
5 open-defect guards). No engine source file was modified.

---

## Methodology and dump coverage note

Steps 1-3 of the round asked for a full read of `Release\dumps\dump1..3.txt`
(158,000+ lines). The three dumps are complementary snapshots of the repo;
they contain ~60k lines of unmodified vendored third-party code (imgui.h,
imgui_internal.h, imgui_widgets.cpp, imgui.cpp, imgui_draw.cpp,
imgui_tables.cpp, imgui_impl_*.cpp, imstb_*.h, stb_image.h). To keep the
context budget for the actual audit, every first-party file was inventoried
via the `===== FILE:` boundary map (172 files across the three dumps), all
first-party PCG/foundational content was read in full from disk (which is
byte-identical to the dump snapshots), and the vendor blocks were boundary-
verified and skipped. Deviations from a literal line-by-line vendor read are
recorded here deliberately.

Dump coverage: dump1 lines 1-6402 read in full; first-party ranges
25404-35910 (SpatialSpline.cpp tail, EditorApp.h, BuildingGenerator.cpp,
v22b/v22c headers) and 9941-10090 read; vendor ranges 6403-9940,
10091-25403, 35911-44224 boundary-mapped; stb_image.h 44225-46625 skipped.
dump2/dump3 first-party PCG, tests, docs and math read via disk inventory;
vendor ranges 4779-23486 (dump2) and 5972-26969 (dump3) skipped.
All src\PCG files were read from disk in full, one file per step.

Prior-round artifacts consulted: REVIEW_v22_j01.md (72 findings, none in
src\PCG proper), v22r_j01/j02/j05 test conventions, PCG_v22C.md,
PCG_v22D.md, INTEGRATION_v22.md (editor wiring state).

---

## Executive Summary

| Severity | Count | Description |
|----------|-------|-------------|
| CRITICAL | 0 | none this round |
| HIGH     | 1 | Stale roadMarkings after RebuildNetworkMetadata (contract violation with 8 editor call sites) |
| MEDIUM   | 5 | RNG parity trap, NaN param propagation, zero-margin strip arrays, prop-placement explosion, unchecked building accessors |
| LOW      | 5 | typo'd district alias, un-detectable profile miss, silent 200-building cap, unbounded grid-line fan-out, unreachable fallback |
| INFO     | 6 | ramp lateral kink, sealed small-footprint interiors, hardcoded intersection roadWidth, dead constants, mixed include styles, unwired v22b hints |

**Total findings: 17.** All 14 `DistrictStyle` archetypes, both bridge styles,
interior hub connectivity, theming tables and the RNG contract are verified
green by the new suite.

---

## Round 1 - PCG findings (one file per step)

### PCG-01 (HIGH, contract/data): RebuildNetworkMetadata does not clear roadMarkings
**File:** src\PCG\CityRoadGridGenerator.cpp:1625-1636 (function head) vs
src\PCG\CityRoadGridGenerator.h:193-197 (contract)
**Issue:** The header states roadMarkings are "Cleared by
RebuildNetworkMetadata like streetProps (derived data owned by Generate)".
The implementation clears intersections, trafficLaneNodes,
trafficLaneSplines, roadGraph and streetProps - but NOT roadMarkings.
EditorApp.cpp calls RebuildNetworkMetadata at 8+ sites (5892, 5968, 6560,
6666, 6671, 6679, 6740, 6747) after every road/boundary edit; every such
call leaves roadMarkings with dangling roadIndex/intersectionIndex values
pointing at removed or re-sorted roads. Any consumer of the marking list
(renderer overlay, traffic AI stop lines) reads stale data.
**Evidence:** test J04-PCG-01 (fails today, tracked as open defect).
**Fix:** add `grid.roadMarkings.clear();` next to `grid.streetProps.clear();`
in RebuildNetworkMetadata (CityRoadGridGenerator.cpp:1631).

### PCG-02 (MEDIUM, fragility): InteriorGenerator strip arrays have zero margin
**File:** src\PCG\v22\InteriorGenerator.cpp:379-399
**Issue:** `const int n = (f < 0) ? 1 : 2 + rng.NextInt(0, 3);` with
`float cut[3]`, `float edges[5]`, `float w[4]`, `float xs[5]`. The arrays fit
the maximum n == 4 EXACTLY, and only because AGMath.h:894 defines NextInt as
EXCLUSIVE-upper. A single inclusive-semantics mistake (or a +1 tweak) turns
`edges[n] = 1.0f` (line 387 area), `w[i]` and `xs[i + 1]` into stack OOB
writes - silent, deterministic, per-strip.
**Evidence:** test J04-03j pins NextInt exclusivity as a regression tripwire.
**Fix:** introduce `constexpr int kMaxStrips = 5;`, size the arrays from it
(`cut[kMaxStrips - 1]`, `edges[kMaxStrips]`, `w[kMaxStrips]`,
`xs[kMaxStrips + 1]`) or use std::array, and `assert(n <= kMaxStrips)`.

### PCG-03 (MEDIUM, determinism contract): BuildingGenerator local Rng diverges from DeterministicRng
**File:** src\PCG\BuildingGenerator.cpp:111-140 (local `Rng`),
BuildingGenerator.h:37 (`#include <random>`)
**Issue:** The comment at BuildingGenerator.cpp:113-115 claims "PCG and
gameplay produce identical streams for seed 0". The xorshift32 core matches
AGMath.h:872 (same 13/17/5 shifts, same zero-seed constant), but the
ACCESSORS diverge: local `NextFloat()` uses `NextU32() & 0x00ffffff` while
`DeterministicRng::NextFloat01()` uses `NextUInt32() >> 8` - different float
streams for the same seed. Local `Range(lo, hi)` is INCLUSIVE while
`DeterministicRng::NextInt(lo, hi)` is EXCLUSIVE. Any future code mixing
both against one seed silently desyncs. `<random>` is included but never used.
**Fix:** delete the local Rng, use `ag3d::DeterministicRng` plus a small
inclusive `Range` wrapper; correct the comment; drop `#include <random>`.

### PCG-04 (MEDIUM, input validation): PCG generators propagate NaN/Inf params
**Files:**
- src\PCG\v22\BridgeGenerator.cpp:158-181 - `planLen` is NaN for NaN
  endpoints; `if (planLen < 1.0f)` is false for NaN, so the degenerate-span
  repair is skipped and every emitted vertex is NaN.
- src\PCG\v22\InteriorGenerator.cpp:278-296 - `std::clamp(NaN, lo, hi)`
  returns NaN (both comparisons false), so a NaN footprint survives clamping
  into all geometry.
- src\PCG\v22\StreetFurniture.cpp:21-40 - spline points are never
  finiteness-checked; NaN points emit NaN prop positions.
- src\PCG\v22c\PropLibrary.cpp:89-160 - same for spline points/roadWidth.
CityRoadGridGenerator::Generate (1731-1737) DOES validate and reject - the
four modules above should match it.
**Evidence:** tests J04-PCG-04a/b/c (fail today, tracked).
**Fix:** validate finiteness of all numeric params at the top of each
Generate; on failure return an empty result (or sanitize to defaults,
documented).

### PCG-05 (MEDIUM, performance): PropLibrary places all 13 types on every spline + O(n^2) dedup
**File:** src\PCG\v22c\PropLibrary.cpp:113-176 (type loop), 178-190 (dedup)
**Issue:** `PlacePropsAlongSpline` emits up to `13 x maxPropsPerSpline`
candidates per spline (832 at the default 64), then dedups with an O(n^2)
distance loop; `GenerateStreetProps` runs that per road segment. At
editor-city scale (500+ segments) this is hundreds of millions of distance
checks per rebuild, all on the main thread. It also duplicates the smarter
district-aware dressing already in CityRoadGridGenerator::AddStreetProps
(1283+), so the two systems will fight over prop density if both are wired.
**Evidence:** test J04-07g pins a 900-prop/spline tripwire.
**Fix:** place by district/zone policy (not all 13 types everywhere), and
dedup via a spatial hash bucket grid (O(n)).

### PCG-06 (LOW, API contract): ProfileByName miss is not detectable the way the header promises
**File:** src\PCG\v22b\CityStyleProfile.cpp:164-171 vs CityStyleProfile.h:59-60
**Issue:** Header: "ByName returns the first profile whose name matches;
id() == kStyleProfileCount (invalid) on miss." StyleProfileId has no such
sentinel and StyleProfile has no id() accessor; the returned static default
carries id == MiamiVice. Callers following the header treat any miss as
MiamiVice. (Detection via empty `name` does work today - verified by test -
which downgrades this from MED to LOW.)
**Fix:** add `StyleProfileId::Invalid = 0xFF` (or a
`bool TryGetProfileByName(name, StyleProfile& out)`), and align the header.

### PCG-07 (LOW): typo'd district alias never matches
**File:** src\PCG\v22b\DistrictTheming.cpp:66
**Issue:** `if (Eqi(name, "dowighthrise"))` is a mangled spelling of
"DowntownHighRise"; the exact enum spelling "downtownhighrise" is not
accepted, so `DistrictByName("DowntownHighRise")` returns the invalid
sentinel.
**Evidence:** test J04-PCG-07 (fails today, tracked); J04-06h proves the
"downtown" alias still works.
**Fix:** replace the alias with "downtownhighrise".

### PCG-08 (LOW): silent 200-building cap in GenerateCity
**File:** src\PCG\BuildingGenerator.cpp:4097-4098
**Issue:** blocksX/blocksZ are clamped to 32 each (1024 blocks) but the loop
stops at 200 buildings with no error or log; callers silently get 20% of the
requested city.
**Fix:** document the cap in CityParams, return it in the error channel, or
make it a parameter (`maxBuildings`, default 200).

### PCG-09 (LOW): unbounded grid-line fan-out for far-from-origin boundaries
**File:** src\PCG\CityRoadGridGenerator.cpp:1731-1737 (validation),
1826-1849 (`makeLines`/`positionForIndex`)
**Issue:** boundary points are finite-checked but not magnitude-bounded. A
polygon at 1e6+ metres yields line indices in the tens of thousands and
`positionForIndex` is O(|index|) per line -> O(n^2) hang / memory blow-up
from editor input.
**Fix:** clamp polygon extent (e.g., |x|,|z| <= 50,000 m) with an error, or
bound the per-line index range and reject beyond it.

### PCG-10 (LOW): unreachable fallback in SelectArchetype
**File:** src\PCG\v22b\DistrictTheming.cpp:299-310
**Issue:** `return static_cast<BuildingArchetype>(kArchetypeCount - 1);` is
followed by a dead "largest weight" fallback block that can never run. If
the cumulative loop ever falls through, the intent was clearly the
largest-weight pick - the code returns the last archetype instead.
**Fix:** delete the dead block and return the largest-weight result from the
fall-through, or restructure.

### PCG-11 (LOW): unchecked building accessors vs checked SelectLOD
**File:** src\PCG\BuildingGenerator.h:355-359 (`Get`, `GetMesh`,
`GetGlassMesh` -> `buildings_[id]`), BuildingGenerator.cpp:4171
(`SelectLOD` checks `id >= buildings_.size()`)
**Issue:** after `Clear()` (BuildingGenerator.h:370) any retained id makes
the unchecked accessors UB. The bounds-check exists 30 lines away - apply it
consistently.
**Fix:** bounds-check all three accessors (return a static empty Building /
document the precondition + assert).

### PCG-12 (INFO): bridge ramp lateral basis differs from the main span
**File:** src\PCG\v22\BridgeGenerator.cpp (ramp stations use `lat0`/`lat1`
from startYaw/endYaw; main span uses `latMain` from the chord)
Large yaw-vs-chord deltas produce a visible lateral kink in the deck at the
ramp joints. Document the assumption or blend the laterals across the joint.

### PCG-13 (INFO): small-footprint interiors are sealed
**File:** src\PCG\v22\InteriorGenerator.cpp (`full == false` fallback)
One room per floor with no exterior door and no core: nothing connects the
lobby to the street. Emit an exterior door on the -Z wall in the fallback.

### PCG-14 (INFO): intersection dressing conventions disagree
**File:** src\PCG\v22c\PropLibrary.cpp:222-260 (roadWidth hardcoded 4.5f,
traffic lights 1 m from centre on one axis) vs src\PCG\v22\StreetFurniture.cpp
(4 m inset at flagged ends) vs real avenue widths (18 m,
CityRoadGridGenerator.cpp:111). Consolidate one placement policy before
wiring both into the editor (INTEGRATION_v22.md steps 4-5).

### PCG-15 (INFO): dead constants / unused locals
**File:** src\PCG\CityRoadGridGenerator.cpp:37 (`kTurnArrowOffset` unused),
735-774 (`seed`, `isHighway` computed but unused in AddRoadSegmentMarkings).
Remove or use.

### PCG-16 (INFO): mixed include styles in v22 headers
`#include "src/Core/Math/AGMath.h"` (PropLibrary.h, BridgeGenerator.h,
InteriorGenerator.h, StreetFurniture.h) vs
`#include "Core/Math/AGMath.h"` (DistrictTheming.h) - both currently resolve
because CMake exposes root AND src, but the mix breaks under a single-include-
dir consumer. Pick one convention (src-relative, like BuildingGenerator.h).

### PCG-17 (INFO): size_t->uint32_t narrowing in PropLibrary
**File:** src\PCG\v22c\PropLibrary.cpp:132, 285 (compiler warning C4267).
`static_cast<uint32_t>` the spline/loop indices explicitly before they feed
HashCombine.

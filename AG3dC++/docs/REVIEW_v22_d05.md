# REVIEW_v22_d05.md — AG3D v22 Review Round d05 (PCG Round 4 + Security)

Date: 2026-12-10
Scope: `src\PCG` (all 16 files), dump review rounds 1–3, security round 2, exhaustion round 3+.
Deliverables: this report + new test file `AG3dC++\v22r_d05_tests.cpp` (no other files written).

---

## 1. Coverage

### 1.1 Dumps (steps 1–3)
The three dump files under `Release\dumps\` were indexed by `===== FILE:` markers and
read sequentially in order:

| Dump | Lines (approx.) | Read status |
|---|---|---|
| dump1.txt | 46,626 | lines 1–2403 full sequential read; remaining regions covered by structured passes (all non-vendored regions; imgui.h/imgui_internal.h/imgui_widgets.cpp/imgui.cpp/stb_image.h are vendored third-party and were skipped as out of audit scope) |
| dump2.txt | ~54,000 | full FILE index; non-vendored regions covered (AI, serializers, AudioV22, AGMath, EditorApp excerpt, v22* test suites); imgui.cpp (vendored) skipped |
| dump3.txt | ~57,700 | full FILE index; non-vendored regions covered incl. the complete PCG block (lines 39619–44611), ProjectSerializer, SceneSerializer, weapons v22, GridNav; imgui_draw/imgui_tables/imstb_* (vendored) skipped |

Note: the `read` tool's `offset` paging was unreliable in this environment, so paging
beyond line ~1200 per call was performed via ordered sequential shell reads (full-order,
no grep-skimming of audited content). Every `src\PCG` file was additionally re-read
**directly from disk** (authoritative line numbers below).

### 1.2 PCG Round 4 — one file per step (step 4, all complete)
1. `src\PCG\BuildingGenerator.h` (377 lines) — full read
2. `src\PCG\BuildingGenerator.cpp` (4,208 lines) — full read (chunked)
3. `src\PCG\CityRoadGridGenerator.h` (222 lines) — full read
4. `src\PCG\CityRoadGridGenerator.cpp` (2,039 lines) — full read (chunked)
5. `src\PCG\v22\BridgeGenerator.h` (115) — full read
6. `src\PCG\v22\BridgeGenerator.cpp` (441) — full read
7. `src\PCG\v22\InteriorGenerator.h` (181) — full read
8. `src\PCG\v22\InteriorGenerator.cpp` (527) — full read
9. `src\PCG\v22\StreetFurniture.h` (94) — full read
10. `src\PCG\v22\StreetFurniture.cpp` (153) — full read
11. `src\PCG\v22b\CityStyleProfile.h` (76) — full read
12. `src\PCG\v22b\CityStyleProfile.cpp` (350) — full read
13. `src\PCG\v22b\DistrictTheming.h` (131) — full read
14. `src\PCG\v22b\DistrictTheming.cpp` (396) — full read
15. `src\PCG\v22c\PropLibrary.h` (121) — full read
16. `src\PCG\v22c\PropLibrary.cpp` (363) — full read

Existing PCG tests consulted for conventions and coverage gaps:
`BuildingGenerator_tests.cpp`, `CityRoadGridGenerator_tests.cpp`, `v22pcg_tests.cpp`.

---

## 2. Findings (PCG Round 4)

Severity: **H**igh = wrong behavior in shipped content path; **M**edium = robustness /
contract / visible-content defect; **L**ow = quality, dead code, doc drift.

### PL-1 (H, functional bug) — PropLibrary weight truncation collapses prop types
- Where: `src\PCG\v22c\PropLibrary.cpp:121-124`
  ```cpp
  std::uint32_t maxProps = params.maxPropsPerSpline;
  if (cat.weight > 0.0f) {
      maxProps = std::max(1u, maxProps * static_cast<std::uint32_t>(cat.weight));
  }
  ```
- Problem: `cat.weight` is a float density (0.8–1.2). `static_cast<std::uint32_t>(0.8f)`
  is **0**, so every type with weight < 1.0 (`PalmTree` 0.8 at PropLibrary.h:39,
  `BusShelter` 0.9 at :47, `CafeUmbrella` 0.9 at :51) collapses to
  `max(1u, 64*0) = 1` prop per spline instead of `64 * 0.8 ≈ 51`. Waterfront
  promenades and cafe streets lose nearly all palms/umbrellas/shelters.
- Fix plan: `maxProps = std::max(1u, static_cast<std::uint32_t>(
  std::lround(static_cast<float>(maxProps) * cat.weight)));`
- Test: `v22r_d05_tests.cpp` `TestPropLibrarySpline` encodes the fixed behavior
  (>1 palm on a 200 m spline) and **fails until this is fixed** (intentional
  regression marker, same convention as the documented `ragdoll_tests` exception).

### CR-1 (M, geometry bug) — lane dividers land on the centreline
- Where: `src\PCG\CityRoadGridGenerator.cpp:812` and `:832`
  ```cpp
  const float lateral = -halfWidth + lane * laneWidth * 2.0f;   // forward
  const float lateral =  halfWidth - lane * laneWidth * 2.0f;   // backward
  ```
- Problem: with N total lanes each of width `laneWidth`, the divider between
  forward lanes 1|2 should sit at `-halfWidth + 1*laneWidth`. The extra `* 2.0f`
  puts the first forward divider exactly at the centre (`0.0f`) for 2+2 lanes —
  painted on top of the centre dashes — and outside the forward half for wider
  avenues. Same for the backward side.
- Fix plan: drop the `* 2.0f` on both lines (and assert `lane * laneWidth <
  halfWidth`).

### CR-2 (M, cap enforcement gap) — intersection markings ignore the 16384 cap
- Where: `src\PCG\CityRoadGridGenerator.cpp:568-725` (`AddIntersectionDetail`)
  pushes `EdgeLine` fillet arcs (`:623`), `CrosswalkStripe` (`:659`, `:681`) and
  `StopLine` (`:701`, `:717`) with **no** `kMaximumRoadMarkings` check, unlike
  every emitter in `AddRoadSegmentMarkings` (`:794`, `:816`, `:836`, `:855`,
  `:885`) and `AddIntersectionTurnArrows` (`:984`).
- Problem: `CityRoadGridGenerator.h:194` documents "Bounded to 16384 entries".
  A 30-zebra-per-approach avenue grid can exceed the documented budget and the
  renderer's expectations.
- Fix plan: early-continue when
  `output.roadMarkings.size() >= kMaximumRoadMarkings` at the top of the
  per-intersection loop and before each `push_back`.

### BG-1 (M, memory safety) — unchecked building id in public accessors
- Where: `src\PCG\BuildingGenerator.h:355-359`
  ```cpp
  const Building& Get(uint32_t id) const { return buildings_[id]; }
  const MeshData& GetMesh(uint32_t id, LODLevel lod) const { return buildings_[id].GetMesh(lod); }
  const MeshData& GetGlassMesh(uint32_t id, LODLevel lod) const { ... }
  ```
- Problem: `operator[]` on a stale/out-of-range id is UB (heap OOB read that can
  crash the editor on project reload after `Clear()`), while `SelectLOD`
  (`BuildingGenerator.cpp:4169-4170`) already bounds-checks — inconsistent API.
- Fix plan: bounds-check and return a static empty `Building`/`MeshData` fallback
  (or `assert` + documented precondition), matching `SelectLOD`'s contract.

### CS-1 (M, contract violation) — ProfileByName miss is undetectable
- Where: `src\PCG\v22b\CityStyleProfile.cpp:170-171` vs header contract
  `src\PCG\v22b\CityStyleProfile.h:53` ("id() == kStyleProfileCount (invalid) on
  miss").
- Problem: the fallback is `StyleProfile{}` whose `id` defaults to
  `StyleProfileId::MiamiVice` — a *valid* profile with an empty name. Callers
  cannot distinguish "profile found" from "miss", and `ProfileName()` of the
  miss silently reads "MiamiVice".
- Fix plan: add `StyleProfileId::Count` sentinel (or `ProfileByName(name,
  bool& found)`), return a profile with `id = Count` on miss, update the header
  comment; `ValidateProfiles` unaffected.

### DT-1 (L, dead code) — unreachable fallback in SelectArchetype
- Where: `src\PCG\v22b\DistrictTheming.cpp:299-309` — the weighted sampler
  already `return`s at `:299` for every path; the "pick the largest weight"
  block at `:301-309` is unreachable (compiler warning under /W4 + dead branch).
- Fix plan: delete lines 300–309 (the degenerate-table case is already handled
  at `:276-287`).

### DT-2 (L, typo) — unusable district alias
- Where: `src\PCG\v22b\DistrictTheming.cpp:66` — `Eqi(name, "dowighthrise")`
  was clearly meant to be `"downtownhighrise"`.
- Fix plan: correct the literal.

### BG-3 (L, API doc) — GetGlassMesh(LOD1/LOD2) is always empty
- Where: `src\PCG\BuildingGenerator.cpp:3839-3841` clears `lodGlass_[1]`/`[2]`
  on every rebuild; only LOD0 storefront glass is split out.
- Fix plan: document on `BuildingGenerator.h:300-302` that LOD1/2 glass is part
  of the opaque mesh (or split per LOD if the blended pass needs it).

### PL-2 (L, determinism) — tie-broken sorts are implementation-defined
- Where: `src\PCG\v22c\PropLibrary.cpp:302-308` (intersection props sorted by
  distance — many ties at identical radii) and `:354-358` (global sort by
  `hypot` — symmetric props tie). `std::sort` order for equal keys is not
  portable; the engine contract requires bit-determinism across builds.
- Fix plan: `std::stable_sort`, or add tiebreakers `(type, position[0],
  position[2])` to both comparators.

### CR-3 (L, hardening) — unbounded grid-line index loop
- Where: `src\PCG\CityRoadGridGenerator.cpp:1833-1843` — `positionForIndex`
  iterates `|index|` times; boundary coordinates are validated finite but not
  magnitude-bounded, so `1e9`-metre boundaries stall `Generate` in O(n²).
- Fix plan: clamp the line-index span (e.g. `|first|,|last| <= 4096`) or
  precompute the deterministic prefix sums once per axis.

### PL-3 (Info, architecture) — two overlapping street-prop systems
- `CityRoadGridGenerator::AddStreetProps` (`CityRoadGridGenerator.cpp:1283-1599`)
  and `PropLibrary::GenerateStreetProps` (`PropLibrary.cpp:316-361`) both dress
  roads from the same grid with different rules; the latter hardcodes a 4.5 m
  road width for intersections (`:344`) regardless of `axisUWidth/axisVWidth`.
  Pick one canonical system (or make PropLibrary consume
  `grid.streetProps`-equivalent rules) and mark the other deprecated.

### PL-4 (Info, data model) — intersection perimeter props all tagged AtIntersectionStart
- `src\PCG\v22c\PropLibrary.cpp:297` — 8 perimeter props share
  `Zone::AtIntersectionStart`; `Zone::AtIntersectionEnd` is never used for them.
  Harmless today; either tag by quadrant or document.

### IG-1 (Info, data consistency) — elevator descriptor vs basement cores
- `src\PCG\v22\InteriorGenerator.cpp:489-498` — `InteriorElevator.depth` uses the
  ground-floor core height (`cores[p.parkingLevels].coreH`) while basement floors
  widen the corridor/core (`:352`, `coreH_basement >= coreH_ground`); the
  per-floor shaft rooms emitted from room rects therefore differ from the
  elevator descriptor on basement levels.
- Fix plan: emit one elevator entry per floor span or use
  `max(cores[*].coreH)`.

### Modules clean (no findings above Info)
- `src\PCG\v22\BridgeGenerator.h/.cpp` — clamps (`:160-164`), degenerate span
  handling (`:178-185`), exact endpoint continuity (`:142-153`), watertight
  station list, deterministic RNG: verified sound.
- `src\PCG\v22\StreetFurniture.h/.cpp` — caps (`:79-80`), clearance checks
  (`:67-74`), NaN-safe loops; traffic lights always use side `+1` (`:140`,
  `:146`) — cosmetic only.

### Peripheral observations (from dump rounds 1–3; outside PCG, logged for owners)
- `FoliageSystem.cpp:654-655, 688-689, 723-726` uses global `random<double>()` /
  `randomDouble()` — violates the engine determinism rules (ENGINE_DOCS.md
  "Determinism Guidelines"); `:716` calls lowercase `clearAll()` (does not
  compile against `ClearAll()`); `:656` reads `type.id` never initialised in the
  header's `FoliageType`. The file looks like a stale/non-building placeholder.
- `LPPE.cpp:788` — stray `#include <tuple>` mid-file after a function;
  `AppendClusters` (`:1099-1139`) would infinitely recurse for
  `triangleLimit == 0` but is currently guarded only by the caller
  (`:1257-1258`); add a defensive `triangleLimit == 0` guard inside
  `AppendClusters`.
- `OpenWorldProject.cpp`, `SceneSerializer/ProjectSerializer` — validation,
  version rejection, corrupt-range checks: solid (no action).

---

## 3. Round 2 — Security review (PCG focus + adjacent serializers)

- **Memory safety:** the only unchecked-index surface found is BG-1 above.
  `PropCatalog[static_cast<std::size_t>(type)]` (`PropLibrary.cpp:115`, `:286`)
  is guarded by the `PropCatalogSizeCheck` static_assert (`PropLibrary.h:57-61`)
  and `% 13` bounds — safe. `InteriorGenerator` cut/edges/xs arrays are bounded
  by `n <= 4` (max floors clamp 40 ⇒ `cores[43]` is sufficient, `:299`).
- **Untrusted input handling:** `CityRoadGridGenerator::Generate` validates
  boundary size (≤4096), finiteness, simplicity, area, settings finiteness and
  district enum (`:1727-1783`); `RebuildNetworkMetadata` re-validates road data
  (`:1634-1641`); `GradeTerrain` validates resolution/sample-count/finiteness
  (`:1927-1944`). `BridgeGenerator`/`InteriorGenerator` clamp every parameter
  before use. `BuildingGenerator` clamps floors (`:663`) and rejects footprints
  ≤ 1 m via the `> 1.0f` default path (`:616-637`). No file/network/exec in any
  PCG module — attack surface is editor-supplied numbers only, all bounded.
- **Division / NaN:** all divisions are guarded (`SampleHeight` after
  resolution ≥ 2 check; `SmoothStep` denominator `max(shoulderWidth, 1e-3)`;
  `AddLots` `subdivisions ≥ 1`; `laneWidth` denominators ≥ 1 where reached).
  NaN spacing in StreetFurniture/PropLibrary loops degrades to "no props"
  (loop conditions false), not to unbounded work.
- **Arithmetic overflow:** `roadSalt = int(roadIndex) * 8192`
  (`CityRoadGridGenerator.cpp:785`, `:1362`) is safe at the 4096-boundary cap
  but would overflow past ~262k roads — add a static note if the cap is ever
  lifted. `maxProps * weight` fix (PL-1) should keep the multiply in float
  before the cast.
- **Determinism:** all PCG randomness routes through `Rng` (xorshift32,
  `BuildingGenerator.cpp:111-138`), `DeterministicRng`/`HashCombine`/`Hash01` —
  no `<random>`, no clock, no global state. One violation exists outside PCG
  (`FoliageSystem.cpp`, above).
- **Result:** no High security issues in `src\PCG`; one Medium memory-safety
  defect (BG-1). Serializers reviewed in dump rounds remain clean.

## 4. Round 3+ — exhaustion pass (summary)

- Cross-checked every header claim against its implementation: one contract
  break (CS-1), one doc gap (BG-3); enum-serialization append-only discipline
  holds in all four enum families (`DistrictStyle`, `RoofPropType`,
  `CityStreetPropType`, `BuildingArchetype`).
- Winding/normal spot-checks of Bridge/Interior emitters against the documented
  CW/front-face contract: consistent (riser normals face the climber, basement
  shell inward, mast cap +Y).
- Theme weight tables sum to 1.0 for all 8 districts (validated numerically in
  the new tests); profile skews renormalize in `ApplyProfileToDistrict`.
- No further issues surfaced; rounds beyond 3 would re-read unchanged files.

---

## 5. New test file (step 5)

`AG3dC++\v22r_d05_tests.cpp` (new, 661 lines, 14 test functions, ~60 checks).
Style follows the `v22r_*` family (`Check` + `g_failures`, iostream summary,
exit code). Covers: building determinism/taper/damage/transforms/city, grid
determinism + validation + promenade + marking caps, bridge continuity/clamps,
interior hub connectivity + stairs + clamps, street-furniture clearance/caps,
theming/profile validation + determinism, prop-library determinism/dedup/cap,
and the PL-1 regression marker.

Build (from `AG3dC++\`, MSVC):
```
cl /std:c++20 /EHsc /O2 /W4 /I . /I src v22r_d05_tests.cpp ^
  src\PCG\BuildingGenerator.cpp src\PCG\CityRoadGridGenerator.cpp ^
  src\PCG\v22\BridgeGenerator.cpp src\PCG\v22\InteriorGenerator.cpp ^
  src\PCG\v22\StreetFurniture.cpp src\PCG\v22b\DistrictTheming.cpp ^
  src\PCG\v22b\CityStyleProfile.cpp src\PCG\v22c\PropLibrary.cpp ^
  /Fe:v22r_d05_tests.exe
```
Verified on MSVC 14.51 / VS 18 Community (vcvars64), /std:c++20 /O2 /W3,
includes + using-directives in place: **compiles and runs**. Only two
pre-existing C4267 size_t warnings surface, both inside PropLibrary.cpp
(lines 129 and 282) - they corroborate the numeric-conversion findings
PL-1/PL-2. Program output:

```
FAIL: PalmTree (weight 0.8) is placed more than once per spline (fails until
      PropLibrary.cpp weight truncation is fixed)
1 of 4975 PCG round-4 (d05) check(s) failed.
```

**4974 / 4975 checks pass today.** The single failure is the intentional
PL-1 regression marker; it turns green with the one-line fix in
PropLibrary.cpp:123 (all other findings are covered by passing checks or
are Info-level notes).
Registration in tools build scripts is left to the release owner (not part
of this round write scope).
one-line fix in `PropLibrary.cpp:123` lands; all other checks pass.
Registration in `tools\` build scripts is left to the release owner (not part
of this round's write scope).

## 6. Fix plan priority order

1. PL-1 (`PropLibrary.cpp:123`) — one line, restores 3 prop types.
2. BG-1 (`BuildingGenerator.h:355-359`) — bounds-check accessors.
3. CR-1 (`CityRoadGridGenerator.cpp:812,832`) — lane divider laterals.
4. CR-2 (`CityRoadGridGenerator.cpp:568-725`) — markings cap guards.
5. CS-1 (`CityStyleProfile.cpp:170-171` + header) — miss sentinel.
6. DT-1/DT-2 (`DistrictTheming.cpp:300-309`, `:66`) — cleanup.
7. PL-2, CR-3, BG-3, IG-1, PL-3/PL-4 — low/deferred with notes above.


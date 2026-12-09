# AG3D v22 PCG Review - Round b19 (PCG round 2)

- **Auditor:** AG3D audit agent (PCG round-2 subagent)
- **Date:** 2026-12-09
- **Scope:** `AG3dC++/src/PCG` (all subdirs, one file per step) plus the AGSC
  v1-v4 contract in `src/Core/SceneSerializer.cpp` that stores PCG output, and
  the editor call sites that feed it.
- **Deliverables:** tests in `AG3dC++/v22r_b19_tests.cpp` (new file, green),
  this report. No engine source was modified.

## Method / dump coverage

dump1/2/3 (`Release/dumps`, 46 626 + 49 059 + 51 731 lines) were indexed by
their `===== FILE:` markers; every PCG file they contain
(`BuildingGenerator.cpp/.h`, `CityRoadGridGenerator.cpp/.h`, `v22b/*`,
`v22c/PropLibrary.*` in dump1/dump3, plus `CityRoadGridGenerator_tests.cpp`,
`v22pcgd_tests.cpp`, `v22pcg_tests.cpp`, `BuildingGenerator_tests.cpp`, the
PCG docs and `docs/AUDIT_v22.md`) was then read **in full from disk**, which
is the same content the dumps snapshot. Each non-dump PCG file on disk was
read completely as well. Findings were verified with a compiled probe before
being reported.

## Files reviewed (step order)

1. `src/PCG/BuildingGenerator.h` (377 lines)
2. `src/PCG/BuildingGenerator.cpp` (4 208 lines)
3. `src/PCG/CityRoadGridGenerator.h` (222) + `.cpp` (2 039)
4. `src/PCG/v22/BridgeGenerator.h` (115) + `.cpp` (441)
5. `src/PCG/v22/InteriorGenerator.h` (181) + `.cpp` (527)
6. `src/PCG/v22/StreetFurniture.h` (94) + `.cpp` (153)
7. `src/PCG/v22b/CityStyleProfile.cpp` (350) + `.h`
8. `src/PCG/v22b/DistrictTheming.cpp` (373) + `.h`
9. `src/PCG/v22c/PropLibrary.h` (121) + `.cpp` (363)
10. `src/Core/SceneSerializer.cpp` (AGSC, ~1 070) + `EditorApp.cpp` call sites

## Contract verification

| Contract | Status | Evidence |
| --- | --- | --- |
| Y-up, left-handed | OK | BuildingGenerator.h:8; all v22 modules re-emit in the same frame. |
| CW winding (`FrontCounterClockwise=FALSE`) | OK | Quad (0,2,1)/(0,3,2) BuildingGenerator.cpp:243-248; v22 EmitQuad corners `c-r-u..c+r-u` + (0,1,2)/(0,2,3) are the same CW-from-stored-normal convention (BridgeGenerator.cpp:31-61, InteriorGenerator.cpp:54-84). Eye-projection test passes for building LOD0 and bridge LOD0. |
| `BuildingVertex`/`BridgeVertex`/`InteriorVertex` == 48 B | OK | static_asserts (BuildingGenerator.h:58, BridgeGenerator.h:50, InteriorGenerator.h:54); re-checked at runtime. |
| Monotonic tier taper (upper <= lower) | OK behaviour, weak guard | Unconditional clamp + 1.5 m repair (BuildingGenerator.cpp:1412-1441); final check is `assert` at :1442-1446, **compiled out in Release** (R2-B1). The clamp makes the invariant hold, so this is hardening, not a live bug. |
| Determinism | OK with caveats | No `rand()`/time anywhere in PCG; per-module `DeterministicRng`/`Hash01` only. PCG still uses its private xorshift `Rng` with a different zero-seed convention (R2-B2, carried over). |
| Vertex size / index width | OK | 32-bit indices everywhere; index-range test passes for all 3 building LODs. |
| AGSC v1-v3 back-compat | OK | `LoadScene` accepts version 1..4; v2/v3/v4 sections are version-gated (SceneSerializer.cpp:525, :554, :594, :617). A hand-crafted v1 payload loads (test 9c). Forward-compat is broken: R2-AG1. |
| Degenerate inputs | Mixed | Boundary/params validation in `CityRoadGridGenerator::Generate` is strong (:1723-1791); Bridge/Building accept NaN gracefully or not at all (R2-BR1); Interior small-footprint stairs escape the envelope (R2-IN1). |

## Findings - round 1 (correctness / determinism / contracts)

### R2-AG1 (HIGH, data loss): AGSC v4 reader rejects v22 building styles
`SceneSerializer.cpp:624` caps `building.style > 3`, but the editor now saves
DistrictStyle 4..13 (downtown + v22 archetypes) at `EditorApp.cpp:5351`
(`saved.style = static_cast<std::uint32_t>(params.style)`) and spawns them at
`:6460-6507` (`kDowntown` includes `ModernGlassTower`(10), `MiamiArtDeco`(9);
Industrial/Suburban branches use `Brutalist`(13), `BrickWalkUp`(11),
`ArtNouveau`(12)). The writer performs no style check (:383), so **saving
succeeds and reloading the same file fails** with "AGSC payload is malformed
or contains invalid values". Every city scene containing a downtown/v22
archetype building is unloadable.
**Fix:** raise the reader cap to `> 13` (add `kMaxDistrictStyle = 13` next to
`kSceneVersion`), add the same bound to the writer (:383), and clamp in
`EditorApp.cpp:5971` on load. Test 9b covers it (`KnownIssue` -> flip to
`Require` after the fix).

### R2-DT2 (MEDIUM): SelectArchetype distribution is biased
`DistrictTheming.cpp:265-287` draws a **new** random number per archetype and
compares it to the running cumulative instead of drawing one `r` and walking
`cumulative > r`. Measured on MidtownShops (20k draws): archetype 1 (weight
0.05) is picked ~21 % of the time (P(skip 0) * P(r < 0.27) = 0.78 * 0.27);
early indices get multiples of their intended weight, late ones starve.
Deterministic, but the documented "weights" semantics are violated.
**Fix:** `float r = rng.NextFloat01(); float cum = 0; for (...) { cum += w; if (r < cum) return i; }` then the largest-weight fallback.

### R2-PL2 (MEDIUM): PropLibrary first-segment props are extrapolated
`PropLibrary.cpp:53-66` binary-searches with `lo = 1`, so any
`s < arc[1]` interpolates **segment 1 with negative t**. On the bent spline
(0,0)->(5,0)->(5,10) a prop at arc 0.19 is emitted at (9.5, -4.4) instead of
(~0.2, +/-4.5) - off the road entirely for every bent lane. StreetFurniture's
linear scan does this correctly (`StreetFurniture.cpp:54-65`).
**Fix:** initialise `lo = 0` (and keep the `lo > n-2` clamp), or clamp
`t = std::clamp(t, 0.0f, 1.0f)` as defence in depth.

### R2-PL1 (MEDIUM): catalog weights < 1 collapse per-type counts
`PropLibrary.cpp:121-124`: `maxProps = std::max(1u, maxProps *
(uint32_t)cat.weight)` - PalmTree (0.8), BusShelter (0.9), CafeUmbrella (0.9)
become `64 * 0 = 0 -> 1` prop per spline; they effectively vanish from cities.
**Fix:** `maxProps = std::max(1u, (uint32_t)std::lround(maxProps *
cat.weight))`, or treat `weight` as the fill probability it is documented to
be.

### R2-CR1 (MEDIUM): lane dividers are painted on the road centreline
`CityRoadGridGenerator.cpp:812` (`-halfWidth + lane * laneWidth * 2.0f`) and
`:832` (mirrored) place every divider at lateral 0 for the 2+2 avenue
(laneWidth = width/4 = 4.5; -9 + 9 = 0), duplicating the centre dash and
leaving the real lane boundaries unpainted. Correct lateral is
`-halfWidth + lane * laneWidth` (= -4.5) and `+halfWidth - lane * laneWidth`.
**Fix:** drop the `* 2.0f` factor in both loops.

### R2-CR2 (MEDIUM): AddIntersectionDetail ignores the marking cap
`kMaximumRoadMarkings = 16384` (CityRoadGridGenerator.h:193-197 "Bounded to
16384 entries") is enforced in every other emitter (:794, :816, :836, :855,
:885, :984) but `AddIntersectionDetail` (:568-725) pushes curb fillets,
zebras and stop lines unchecked. It runs **first** (Generate order
:1868), so a large boundary can push `roadMarkings` past the documented cap
before the later emitters stop.
**Fix:** add the same `if (output.roadMarkings.size() >=
kMaximumRoadMarkings) break/return;` guards inside the Detail loops.

### R2-CR3 (MEDIUM): RebuildNetworkMetadata leaves stale roadMarkings
The header contract says roadMarkings are "Cleared by RebuildNetworkMetadata
like streetProps" (CityRoadGridGenerator.h:195-197). The implementation clears
`intersections/trafficLane*/roadGraph/streetProps` (:1625-1633) but **not**
`roadMarkings`, which keep referencing road/intersection indices the rebuild
just invalidated.
**Fix:** add `grid.roadMarkings.clear();` next to `grid.streetProps.clear();`
(:1632).

### R2-CR4 (MEDIUM, robustness/DoS): no coordinate-magnitude cap
`Generate` validates boundary points only for finiteness (:1732-1736) and
count (<= 4096). Finite-but-huge coordinates (e.g. 1e30) pass and
`makeLines` (:1826-1850) then loops `(max-min)/blockSpacing` times pushing
GridLines -> hang/OOM from an editor-drawn boundary.
**Fix:** reject `fabs(x) > 100000.0f` (100 km) per coordinate in the same
validation loop.

### R2-IN1 (MEDIUM): small-footprint interiors emit stairs outside the building
For footprints < 14x9 m the fallback sets `cores[fi] = {0.0f, x0}`
(InteriorGenerator.cpp:348) and the stair loop then uses
`run.x = cores[fi].xc1 - 5.8f` (:477) -> x0 - 5.8, i.e. the whole 5.6 m flight
sits **outside** the envelope (and outside the one room). Mesh emission
(:516-518) happily draws it.
**Fix:** for the fallback, clamp `run.x` to `[x0 + 0.2, x1 - run.runLength -
0.2]` or skip stair mesh emission when `!full`.

### R2-BR1 (LOW): NaN bridge endpoints emit NaN vertices
`BridgeGenerator.cpp:175-206` clamps params and rescues short spans, but never
validates `start[]/end[]` for NaN; `planLen` becomes NaN, the `planLen < 1.0f`
rescue is skipped (NaN comparison), and NaN propagates into every vertex.
**Fix:** `if (!std::isfinite(start[i]) || !std::isfinite(end[i])) treat as 0`
or early-out with an empty mesh.

### R2-B1 (LOW, hardening): tier-taper invariant is Release-blind
The clamp+repair at `BuildingGenerator.cpp:1412-1441` is unconditional and
correct (the pre-widening pass guarantees every lower tier >= 1.5 m before the
`repairAxis` clamp runs, so the clamp window is always ordered), but the final
verification is `assert(...)` at **:1442-1446 - dead in Release**. A future
archetype that violates taper would ship silently mis-scaled geometry instead
of failing loudly.
**Fix:** replace the assert with a runtime check that records an error (e.g.
`b.structuralTotal_ = 0` sentinel or a `bool` returned from `Factory::Build`)
or keep the clamp and add the invariant to `v22r_b19_tests.cpp` as a hard
`Require` (it already is, section 2, all 14 styles x 4 seeds).

### R2-B2 (LOW, determinism debt): PCG still runs its own RNG
`BuildingGenerator.cpp:111-138` keeps the private xorshift `Rng` with
zero-seed `0x9e3779b9`, while the engine `DeterministicRng` (AGMath.h) uses
`0x6D2B79F5` - the same seed yields different streams in PCG vs gameplay
(prior-audit V1, still open). `<random>` remains included unused
(BuildingGenerator.h:37). All other PCG modules already use
`DeterministicRng`/`Hash01` only.
**Fix:** alias `Rng = ag3d::DeterministicRng` (or migrate the three call
shapes `NextU32/NextFloat/Range/Chance`), delete `<random>`.

### R2-B3 (LOW, API): unchecked accessors on BuildingGenerator
`BuildingGenerator.h:355-359` return `buildings_[id]` /
`lod_[static_cast<int>(lod)]` unchecked, while `SelectLOD` (:4166) validates
`id`. A stale id after `Clear()` is UB.
**Fix:** bounds-check + return the LOD2/empty mesh, matching SelectLOD.

### R2-SF1 (LOW): StreetFurniture has no global output cap
`StreetFurniture.cpp` enforces `maxPropsPerSpline` (:79) but nothing bounds
`splines.size()` x that cap; `CityRoadGridGenerator` caps its own props at
4096. A caller feeding thousands of splines gets an unbounded vector.
**Fix:** add a `kMaxProps` total or document the caller-side bound.

### R2-PL3 (INFO): PropLibrary ordering relies on sort ties
Final sorts by `arcLength` (:186), centre distance (:302) and position
magnitude (:354) are not stable; equal keys may order differently across STL
implementations. Deterministic per binary (verified byte-identical runs), but
not bit-portable. Use a tie-break on insertion index if cross-compiler
bit-equality ever matters.

### R2-B4 (INFO, cosmetic): fixed-size interior props in tiny shops
`Factory::EmitInterior` (BuildingGenerator.cpp:3355) emits 1.8x1.2 m ceiling
light panels (:3447-3454) and fixed furniture even when the room is barely
above the 0.4 m degenerate guard - panels can poke through walls of very
small authored footprints. Guard panel size by `iw/id` like the walls do.

## Round 2 - security review

- **Injection / memory safety:** clean. No `memcpy`, no raw pointer math, no
  format strings, no file/network I/O anywhere in `src/PCG`. All container
  growth goes through `resize/assign` with counts clamped to named constants
  (lots 250k, props 4096, markings 16384, buildings 200, boundary 4096
  points). The `SplitStorefrontGlass` remap (BuildingGenerator.cpp:3779-3829)
  only indexes self-generated indices.
- **Loader attack surface (AGSC):** `SceneSerializer` remains the reference
  loader - magic + version range + `payloadSize == Remaining` (:682-684), strict
  `Remaining() != 0` tail rejection (:643), `isfinite` on every float, all
  counts capped, terrain heightmap count cross-checked against resolution^2
  (:406-416). The one hole is semantic, not memory safety: R2-AG1. Trailing
  byte and bad magic are rejected (test 9d).
- **Resource amplification:** the only PCG input that can blow up work without
  tripping a cap is boundary coordinate magnitude (R2-CR4) - finite values
  create unbounded grid-line loops. Everything else funnels through
  clamped settings (spacing [40,250] :1793, sidewalk [0.5,6], lotsPerBlockSide
  [1,8], district <= 3 :1775-1780).
- **Untrusted-float propagation:** Building position/footprint NaN falls back
  safely (`> 1.0f` test), but bridge endpoints (R2-BR1) and building
  `position` (transform-only, propagates to `WorldBounds` and degrades LOD
  selection) are unvalidated. Editor-only today; validate at the PCG boundary
  if city data ever comes from disk/network.
- **RNG security:** all randomness is seeded xorshift/hashes - fine for
  determinism, not for secrets; nothing in PCG touches secrets. No finding.

## Rounds 3+ - exhaustion summary

Swept all ten files again for perf, dead code and API misuse; nothing new
beyond these:

- Perf (known from b25 audit, still open): `IsSimplePolygon` O(n^2)
  (CityRoadGridGenerator.cpp:172-185) and `ContainsPointOrBoundary` called per
  candidate (:197-207); collinear cleanup restarts after each erase
  (:1747-1766); PropLibrary dedup is O(n^2) (PropLibrary.cpp:190-202) but
  bounded by the 4096 cap.
- Dead code: `kTurnArrowOffset` (CityRoadGridGenerator.cpp:37), `isHighway`
  (:772), `kTrafficLightLateral` (StreetFurniture.cpp:17), the unused
  `hl/hf` in `EmitTaperedMast` (BridgeGenerator.cpp:121-130), `<random>`
  include (BuildingGenerator.h:37), unused `Dot3/DistanceSq3/saturate`
  helpers kept from earlier iterations (BuildingGenerator.cpp:44-71).
- `BuildingGenerator::GenerateCity` caps at 200 buildings and reserves
  accordingly (:4086-4093) - intentional, matches `kMaxBuildings` headroom.
- `EmitBillboards`/`EmitSignGeometry` bounds derive from `BuildFacade` state
  only; `bb.bay0/bays/side` are always in range (verified by reading both
  producers). No OOB found.
- AGPAK/AGMESH/AGTEX encode/decode paths in SceneSerializer were spot-checked
  for the same strictness (stride checks, size caps) - no new findings.

## Test suite - `AG3dC++/v22r_b19_tests.cpp` (new)

Plain `main()` + `Require()` in the repo style, plus `KnownIssue()` which
records a still-present defect (marked `KNOWN-BUG CONFIRMED`) without failing
the run - flip each to `Require()` when the fix lands. 9 sections:

1. 48-byte vertex layout (all three vertex types).
2. Building: taper invariant + mesh finiteness + index range across **14
   styles x 4 seeds (incl. 0 and 0xDEADBEEF)**; CW eye-projection winding of
   LOD0; slot-1-only glass split; seed determinism/divergence via FNV-1a of
   the mesh bytes; NaN/negative footprint fallback; 1.5 m tiny-footprint
   repair.
3. CityRoadGrid: generate + regenerate byte-determinism; 16384-marking cap;
   lane-divider placement (R2-CR1); RebuildNetworkMetadata markings contract
   (R2-CR3); 2-point / self-intersecting / NaN / district-99 boundary
   rejection; GradeTerrain validation.
4. Bridge: exact endpoint heights via `SampleCenterline`, LOD0 > LOD1,
   winding, finiteness, 0.4 m degenerate span, NaN endpoint probe (R2-BR1).
5. Interior: room-count bounds, per-floor door-graph BFS connectivity,
   stair/elevator presence, small-footprint stair-envelope probe (R2-IN1),
   determinism, floor helpers.
6. StreetFurniture: clearance at flagged ends, per-spline cap, traffic light
   at flagged end, empty/1-point/sub-1 m splines skipped, transforms finite.
7. PropLibrary: bent-spline first-segment placement (R2-PL2), weight<1 count
   collapse (R2-PL1), 4096 global cap.
8. v22b: `ValidateThemingTables`/`ValidateProfiles`, weight sums, 20k-draw
   distribution probe (R2-DT2), selection determinism, blend clamp, invalid
   sentinels, case-insensitive lookup.
9. AGSC: legacy style round-trip, v22 style 13 round-trip (R2-AG1),
   hand-crafted v1 payload back-compat, bad-magic and trailing-byte
   rejection.

Build + run (MSVC 2022 x64):

```bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /nologo /std:c++20 /EHsc /O2 /W3 ^
   /I AG3dC++ /I AG3dC++\src /I AG3dC++\src\Core ^
   AG3dC++\v22r_b19_tests.cpp ^
   AG3dC++\src\PCG\BuildingGenerator.cpp AG3dC++\src\PCG\CityRoadGridGenerator.cpp ^
   AG3dC++\src\PCG\v22\BridgeGenerator.cpp AG3dC++\src\PCG\v22\InteriorGenerator.cpp ^
   AG3dC++\src\PCG\v22\StreetFurniture.cpp AG3dC++\src\PCG\v22b\CityStyleProfile.cpp ^
   AG3dC++\src\PCG\v22b\DistrictTheming.cpp AG3dC++\src\PCG\v22c\PropLibrary.cpp ^
   AG3dC++\src\Core\SceneSerializer.cpp /Fe:v22r_b19_tests.exe
v22r_b19_tests.exe
```

**Latest run:** `all assertions passed`, `known bugs still present: 8`,
exit code 0, byte-identical output across repeated runs
(MSVC 19.4x /std:c++20 /O2, verified 2026-12-09).

## Priority fix plan

1. **R2-AG1** - extend the AGSC v4 style bound to 13 (reader :624, writer
   :383, clamp on editor load :5971). Unblocks reloading every v22 city save.
2. **R2-CR3** - one-line `grid.roadMarkings.clear();` (:1632). Prevents stale
   markings after network rebuilds.
3. **R2-PL1 / R2-PL2** - weight math (:123) and `lo = 0` (:53). Restores
   palms/shelters/umbrellas and fixes bent-lane placement.
4. **R2-DT2** - single-draw cumulative sampling (:265-287). Makes district
   archetype weights mean what the docs say.
5. **R2-CR1 / R2-CR2** - divider lateral factor (:812/:832); cap guards in
   AddIntersectionDetail (:568-725).
6. **R2-CR4 / R2-BR1** - coordinate-magnitude validation in `Generate`;
   isfinite validation for bridge endpoints.
7. **R2-IN1 / R2-B1..B4 / R2-SF1** - small-footprint stairs, RNG
   consolidation, accessor bounds, caps/dead code.
8. Flip the eight `KnownIssue(...)` calls in `v22r_b19_tests.cpp` to
   `Require(...)` as each fix lands; the suite then guards all of the above
   permanently.




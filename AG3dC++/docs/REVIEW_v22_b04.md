# AG3D v22 PCG Review - Round b04 (PCG round 3)

**Scope:** `AG3dC++/src/PCG/**` (all files, one per step), read-only against the
working tree at 2026-12-10. Focus: determinism, Y-up / LH / CW winding, 48-byte
`BuildingVertex`, monotonic tier taper, edge cases (empty boundary, degenerate
lots), serialization compatibility, then a security round and an exhaustion
re-review.

**Deliverables:** this report + `AG3dC++/v22r_b04_tests.cpp` (new file). No
existing source file, header, doc or `CMakeLists.txt` was modified.

---

## Method / dump coverage

All three dumps were read end-to-end (`Release/dumps/dump1.txt` 46 626 lines,
`dump2.txt` 49 059, `dump3.txt` 51 731). The PCG-relevant extracts were
re-read from the live tree, because the tree moved during this round:

* `dump3.txt:39619-44612` - `src/PCG/BuildingGenerator.{h,cpp}`,
  `CityRoadGridGenerator.{h,cpp}`, `v22/*`, `v22b/*`, `v22c/*`
* `dump3.txt:4084-4520` - `docs/PCG_v22C.md`, `docs/PCG_v22D.md`
* `dump3.txt:4695-4817` - `docs/PROPS_v22.md`
* `dump1.txt:31093-35911` - `BuildingGenerator.cpp`, `v22b/CityStyleProfile.cpp`,
  `v22b/DistrictTheming.h`, `v22c/PropLibrary.h`
* `dump2.txt:315-755` - `CityRoadGridGenerator_tests.cpp`;
  `dump2.txt:54201+` - `v22pcgd_tests.cpp`

**Tree moved mid-round.** `git log` shows four concurrent commits landed during
the audit (`8fd6c8d` SelectArchetype single-draw fix, `58a9e8f` AGSC v4 style
bound >= 13, plus two snapshot commits). Every finding below was **re-verified
against the current tree**, and findings that a concurrent commit already fixed
are marked **FIXED-IN-TREE** rather than reported as new. The v22c
`PropLibrary.cpp` also changed under me (the `weight` truncation fix at
`PropLibrary.cpp:123-127` landed mid-round): the R2-PL1 finding from the b19
round is therefore **FIXED-IN-TREE**, and the b19 regression probe for it is
now stale (see "Regression-guard drift").

---

## Files reviewed (step order)

| # | File | Lines | Read |
|---|------|-------|------|
| 1 | `src/Core/Math/AGMath.h` | 909 | full (RNG/hash contract) |
| 2 | `src/PCG/BuildingGenerator.h` | 377 | full |
| 3 | `src/PCG/BuildingGenerator.cpp` | 4205 | full |
| 4 | `src/PCG/CityRoadGridGenerator.h` | 222 | full |
| 5 | `src/PCG/CityRoadGridGenerator.cpp` | 2036 | full |
| 6 | `src/PCG/v22/InteriorGenerator.h` | 181 | full |
| 7 | `src/PCG/v22/InteriorGenerator.cpp` | 527 | full |
| 8 | `src/PCG/v22/BridgeGenerator.h` | 115 | full |
| 9 | `src/PCG/v22/BridgeGenerator.cpp` | 441 | full |
| 10 | `src/PCG/v22/StreetFurniture.h` | 94 | full |
| 11 | `src/PCG/v22/StreetFurniture.cpp` | 153 | full |
| 12 | `src/PCG/v22b/DistrictTheming.h` | 131 | full |
| 13 | `src/PCG/v22b/DistrictTheming.cpp` | 373 | full |
| 14 | `src/PCG/v22b/CityStyleProfile.h` | 76 | full |
| 15 | `src/PCG/v22b/CityStyleProfile.cpp` | 350 | full |
| 16 | `src/PCG/v22c/PropLibrary.h` | 121 | full |
| 17 | `src/PCG/v22c/PropLibrary.cpp` | 363 | full |
| 18 | `docs/PCG_v22C.md`, `docs/PCG_v22D.md`, `docs/PROPS_v22.md` | - | full |
| 19 | `src/Editor/EditorApp.cpp` (PCG consumers) | - | targeted |
| 20 | `src/Core/SceneSerializer.cpp` / `.h` | - | full (AGSC compat) |

**Not reviewed (out of PCG scope this round):** `src/Editor/**` beyond the PCG
call sites, `src/World/**`, `src/Renderer/**`, `src/Gameplay/**`.

---

## Contract verification

| Contract | Status | Evidence |
|----------|--------|----------|
| Y-up (Y = 0 street level) | OK | `BuildingGenerator.h:8`; all PCG emitters write `pos[1]` as height; `CityPoint` carries only XZ. |
| Left-handed | OK | yaw convention `forward = (sin yaw, 0, cos yaw)` is applied consistently (`BuildingGenerator.cpp:4001-4017`, `StreetFurniture.cpp:51-53`, `PropLibrary.cpp:159-165`). |
| CW winding (`FrontCounterClockwise = FALSE`) | OK | Measured on the live tree: **0 / 7907** BuildingGenerator triangles, **0 / 924** InteriorGenerator triangles, **0 / 2256** BridgeGenerator triangles are non-CW-front (eye-projection method from `BuildingGenerator_tests.cpp`). |
| 48-byte `BuildingVertex` | OK | `BuildingGenerator.h:52-58` `static_assert`; `InteriorVertex` (`InteriorGenerator.h:48-54`) and `BridgeVertex` (`BridgeGenerator.h:44-50`) are also 48 B and byte-compatible. |
| Monotonic tier taper | OK behaviour, weak guard | `BuildingGenerator.cpp:1412-1447` unconditionally clamps every upper footprint into its lower tier and repairs degenerate widths to >= 1.5 m. **Verified across all 14 styles** (test 1). The final check is `assert` (`:1442-1446`), compiled out in Release - hardening, not a live bug. |
| Determinism | OK with caveats | No `rand()` / `time()` / `<random>` use anywhere in `src/PCG`. All randomness is `ag3d::DeterministicRng` / `HashCombine` / `Hash32` / a local `Hash01`. Two contract deviations remain (B04-PL2, B04-PL3) and PCG still carries a private RNG in `BuildingGenerator.cpp:110-138` (carried over from R2-B2). |
| AGSC v1-v4 back-compat | OK | `LoadScene` accepts 1..4 (`SceneSerializer.cpp:684`); version-gated sections (`:527/:542/:577/:617`). **R2-AG1 is FIXED-IN-TREE** (`58a9e8f`): a v22 scene with `style = 13` now saves and reloads (test 8 asserts this live). |
| Degenerate inputs | Mixed | `CityRoadGridGenerator::Generate` rejects empty / 2-point / self-intersecting / NaN / out-of-range-district boundaries with an error string (verified). `BridgeGenerator` still accepts NaN endpoints (R2-BR1) and `InteriorGenerator` accepts a NaN footprint (B04-IN1, new). |

---

## New findings - round 3 (b04)

### B04-CR1 (HIGH, visible geometry): every intersection-detail road marking is emitted at the grid origin instead of at its intersection

`CityRoadGridGenerator.cpp:568-725` (`AddIntersectionDetail`). The function
builds its curb-fillet arcs, zebra crossings and stop bars from **offsets
relative to the intersection** but then converts them with `ToWorld(...)`, which
expects **absolute local-grid coordinates**:

```cpp
// :582   the intersection position in local grid space
const CityPoint local{uLine.position, vLine.position};
// :593   corners are OFFSETS from the intersection ...
const CityPoint corners[4] = {
    { uHalf + uSidewalk,  vHalf + vSidewalk}, ...
};
// :612   ... and are converted as if they were absolute positions
const CityPoint p0 = {cornerLocal.x - std::sin(a0) * curbRadius,
                      cornerLocal.z - std::cos(a0) * curbRadius};
const CityPoint w0 = ToWorld(p0, origin, axisU, axisV);
```

The same offset/absolute mix-up repeats in the zebra block (`:649-654`:
`p0 = {uStart, vOffset}`) and the stop-line block (`:693-710`).

**Measured** (city at world 1000..1400, angle 0.7 rad, 25 intersections):

| marking family | count | within 20 m of the grid origin | spread |
|----------------|-------|-------------------------------|--------|
| `CrosswalkStripe` | 1844 | **1844 (100 %)** | 36 x 34 m |
| `StopLine` | 100 | **100 (100 %)** | 19 x 19 m |
| curb-fillet `EdgeLine` (len 0.785) | 600 | **600 (100 %)** | 31 x 31 m |

while the intersections themselves span **387 x 382 m** and the road-edge lines
(which *are* built from absolute world road coordinates, `AddRoadSegmentMarkings`
`:732-902`) span the full 398 m. So every city draws all of its crosswalks,
stop bars and kerb-fillets **stacked on one point at the city centre** instead
of at its 25 junctions. The `center` variable at `:586` is computed and then
never used - it is the missing piece.

**Why the existing tests miss it:** `CityRoadGridGenerator_tests.cpp:381-431`
only checks that the marking *counts* are > 0 and that every value is finite. It
never checks that a marking is near the intersection it belongs to.

**Impact:** the entire v22 intersection-marking feature is invisible in the
world (all of it is in one pile) or, once a renderer is wired to
`CityRoadMarking`, it draws thousands of overlapping decals at the origin.
This is the highest-impact PCG defect found in any round so far: it is a
rendering-visible break, not a data-integrity nit.

**Fix:** add the intersection offset before converting to world space, e.g.

```cpp
// :612  - use the intersection-relative point, then add `local`
const CityPoint p0 = {local.x + cornerLocal.x - std::sin(a0) * curbRadius,
                       local.z + cornerLocal.z - std::cos(a0) * curbRadius};
```

and the same for the zebra (`p0 = {local.x + uStart, local.z + vOffset}`) and
stop-line (`p0 = {local.x - uHalf - uSidewalk - 0.5f, local.z + vOffset}`)
blocks. Alternatively convert `corners[]` to absolute local coordinates up front
and derive `radial` from `cornerLocal - local` consistently.

---

### B04-CR2 (HIGH, resource bound): `AddIntersectionDetail` ignores the 16384 roadMarkings cap

`CityRoadGridGenerator.h:193-197` documents "Bounded to 16384 entries". Every
*other* emitter honours it (`:794`, `:816`, `:836`, `:855`, `:885`, `:984`),
but `AddIntersectionDetail` pushes **unchecked** at `:623` (fillet),
`:659` (zebra), `:681` / `:701` (stop lines) and `:717`. It also runs
**first** in `Generate` (`:1868`), so the later emitters see an already-full
vector and stop early - the cap is not merely exceeded, the *useful* road-edge
lines / dashes / turn arrows get squeezed out instead.

**Measured** (4000 x 4000 m city, `blockSpacing = 40`, `lotsPerBlockSide = 1`):
**945 000 markings** against a documented cap of 16 384 - a **57x** overrun,
of which 665 000 are crosswalks, 240 000 fillet arcs and 40 000 stop lines.
At ~32 B per `CityRoadMarking` that is ~30 MB of marking data plus the
per-intersection work to build it, from a single user-drawn boundary.

**Fix:** add `if (output.roadMarkings.size() >= kMaximumRoadMarkings) break;`
(or `return;`) to each of the five push sites in `AddIntersectionDetail`, and
consider moving the call after the segment markings so the higher-value
road-surface markings are not starved.

---

### B04-CR3 (HIGH, data loss in the editor): `RebuildNetworkMetadata` wipes `streetProps` and nothing ever regenerates them

`CityRoadGridGenerator.cpp:1632` clears `grid.streetProps` with the comment
"they are derived data owned by Generate()". That contract is honoured
nowhere: the editor calls `RebuildNetworkMetadata` on **seven** code paths
(`EditorApp.cpp:5892` scene load, `:5968` legacy-scene load, `:6560` grid
regeneration with authored roads, `:6666`/`:6671`/`:6679` manual road commit,
`:6740`/`:6747` manual intersection) and **never** calls `Generate()` again
afterwards. `AddStreetProps` is a file-static function of
`CityRoadGridGenerator.cpp` and is not reachable from the editor at all.

The editor renders the dressing straight from `cityRoadGrid.streetProps`
(`EditorApp.cpp:7694`), so after **any** manual road edit - or after loading
a saved scene that contains authored roads - the entire city loses every
lamppost, traffic light, bench, bin, hydrant, palm, parked car, sign, bollard,
bus shelter, planter, umbrella and mailbox.

**Measured:** 596 street props after `Generate`, **0** after one
`RebuildNetworkMetadata` call.

**Impact:** silent, total loss of the v21/v22 street-dressing feature on the
two most common editor operations (save + reload, and "add a road").

**Fix (pick one):**
1. Make the rebuild path re-derive the dressing. Because `AddStreetProps` is
   file-static, expose a public
   `static bool CityRoadGridGenerator::RebuildStreetProps(CityRoadGrid&, const CityRoadGridSettings&, CityDistrictType)`
   and call it after every `RebuildNetworkMetadata`, or
2. Do not clear `streetProps` in `RebuildNetworkMetadata` and instead refresh
   the `roadIndex` / `intersectionIndex` back-references that the rebuild
   invalidated.

Option 1 is the smaller change and keeps the "derived data" invariant honest.

---

### B04-CR4 (MEDIUM, correctness): the v22 lot building-placement hint does not fit the lot on a rotated grid

`CityRoadGridGenerator.cpp:534-543` derives the per-lot building hint from the
**world-space axis-aligned** lot bounds:

```cpp
lot.buildingCenter = {(minX + maxX) * 0.5f, (minZ + maxZ) * 0.5f};
const float footprintX = std::max(6.0f, maxX - minX - inset * 2.0f);
const float footprintZ = std::max(6.0f, maxZ - minZ - inset * 2.0f);
lot.buildingYaw = std::atan2(lot.frontDirection.x, lot.frontDirection.z);
```

but the building is then consumed in the **building's local frame** (rotated by
`buildingYaw`). On an axis-aligned grid (`angleRadians = 0`) the world AABB
equals the lot rectangle and everything is consistent. On a **rotated** grid
the world AABB is the rotated rectangle's bounding box, which is strictly
larger, so the advertised footprint no longer matches the lot.

**Measured:** at `angleRadians = 0.35` the worst building footprint exceeds
its lot by **10.14 m**, and **65 / 204** lots have at least one building
corner outside the lot polygon (0 / 224 at angle 0). The editor does not
currently consume `lot.buildingFootprintX/Z` (it recomputes its own oriented
extents at `EditorApp.cpp:6400-6425`), so this is latent today - but the
header (`CityRoadGridGenerator.h:64-72`) and `docs/PCG_v22D.md` both present
the hint as the placement contract, and `docs/PCG_v22D.md` step 3 tells
integrators to derive their placement from it.

**Fix:** compute the footprint in the lot's own oriented frame (project the
lot boundary onto the `buildingYaw` axes, exactly as the editor already does
at `EditorApp.cpp:6400-6413`) and set `buildingCenter` to the transformed
centroid, not the world AABB centre.

---

### B04-PL1 (MEDIUM, contract): `maxPropsPerSpline` is applied per type, not per spline

`PropLibrary.cpp:123-127` computes the per-type budget as
`maxPropsPerSpline * weight`, and the loop over the 13 catalog types
(`:113`) each gets its own full budget. The resulting total is up to
**13 x** the documented per-spline limit
(`PropLibrary.h:79` "`maxPropsPerSpline`", `docs/PROPS_v22.md` "Prop count is
bounded by maxPropsPerSpline").

**Measured:** `maxPropsPerSpline = 32` on a 200 m straight spline emits
**289** props; `maxPropsPerSpline = 128` emits **289** as well (the geometry
saturates first). A caller that sizes a buffer from
`PropPlacementParams::maxPropsPerSpline` under-allocates by an order of
magnitude.

**Fix:** keep a single per-spline counter shared by all 13 types (the `count`
variable is already per-type at `:137`; hoist it out of the type loop) and
stop the whole placement when the shared budget is exhausted.

---

### B04-PL2 (MEDIUM, geometry): first-segment props are extrapolated backwards off the polyline

`PropLibrary.cpp:51-66` (`PointAtArcLength`) starts the binary search at
`lo = 1`, so the segment `[0, 1]` is never selected. Any prop whose arc
length is below `arc[1]` is interpolated on segment 1 with `t < 0` and lands
**behind the start of the spline**, off the road.

**Measured** (bent spline `(0,0) -> (5,0) -> (5,10)`, 10 props with
`arcLength < 5`): **8 / 10** have `z < 0`, worst **-4.92 m**; e.g. a prop at
`arc = 0.190` is placed at `(9.50, -4.57)` instead of `(0.19, 0)`. On a
curved 3-point spline the same defect put **194 / 197** props more than 1 m
off the polyline (worst 37.5 m).

This is the same defect class the b19 round reported as R2-PL2, but the b19
probe only checked `position[0] > 5.0f` (an X-axis test on a spline whose
first segment runs along X, where the defect moves the prop along **Z**).
The b19 probe therefore does not detect the actual displacement. The defect
itself is unfixed in the current tree.

**Fix:** start the search at `lo = 0` and clamp `t` to `[0, 1]`; or search for
the segment with `std::upper_bound` over `arc`.

---

### B04-PL3 (MEDIUM, contract): `SideForType` ignores the spline index, so the documented side alternation never happens

`PropLibrary.cpp:79-84` derives the side from `(seed, typeIdx)` only:

```cpp
static int SideForType(std::uint32_t seed, std::size_t typeIdx) {
    std::uint32_t h = ag3d::HashCombine(seed, static_cast<std::uint32_t>(typeIdx));
    int side = ((h & 0x7FFF) < 0x4000) ? 1 : -1;
    return side;
}
```

`docs/PROPS_v22.md` states "Emit props every footprint metres, **alternating
sides per spline**", and its own checklist claims "Side alternation - per-spline
deterministic side assignment (even/odd spline index)". The implementation
gives every spline the **same** side for a given type, so the alternation
described in the documentation does not exist.

**Measured:** across three spline indices every lamppost lands on the same
side (+ or -), identically.

**Fix:** fold `splineIndex` into the hash, e.g.
`SideForType(params.seed, splineIndex * 13u + t)`.

---

### B04-PL4 (MEDIUM, contract): `maxLateralOffset` is not a hard cap

`PropLibrary.cpp:143-144`:

```cpp
float lateralMag = std::max(cat.clearance,
                            std::min(latClearance, params.maxLateralOffset));
```

`std::max(cat.clearance, ...)` overrides the user's cap whenever a catalog
clearance is larger, so `maxLateralOffset` can be exceeded. The field is
documented as "max absolute lateral offset from centreline (m)"
(`PropLibrary.h:71`).

**Measured:** `maxLateralOffset = 1.0` yields a maximum actual lateral offset
of **2.50 m** (driven by the `BusShelter` clearance of 2.5 m).

**Fix:** clamp the result to `params.maxLateralOffset` as well, or document
that `maxLateralOffset` is advisory and rename it.

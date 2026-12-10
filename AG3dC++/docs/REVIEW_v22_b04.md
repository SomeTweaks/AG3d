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

**The contract is broken in both directions.** The header
(`CityRoadGridGenerator.h:193-197`) says `roadMarkings` are "Cleared by
RebuildNetworkMetadata **like streetProps**". The implementation clears
`streetProps` (`:1632`) but **not** `roadMarkings` - so the two derived
collections are now inconsistent with each other: `streetProps` is destroyed
(losing the dressing, B04-CR3) while `roadMarkings` survives with
`roadIndex` / `intersectionIndex` values that point into the *pre-rebuild*
road and intersection arrays (R2-CR3 - stale indices). **Measured** on the
editor's own load path (`EditorApp.cpp:5888-5892` replaces `cityRoadGrid.roads`
with the saved set and then rebuilds): after one road disappears from the
saved set, **201 of the 1646 index-carrying markings hold a `roadIndex` that
is now out of range**, so any consumer that dereferences
`marking.roadIndex` into `grid.roads` reads out of bounds. Both halves must
be fixed together: clear both and regenerate both, or clear neither and
repair the indices.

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

---

### B04-DT1 (MEDIUM, API): `ApplyProfileToDistrict` ignores its `district` argument and dilutes the profile skew

`CityStyleProfile.cpp:230-251`. The function signature takes a `district`
argument (`:233`) and uses it only to salt the RNG (`:236`). The returned
theme starts as a wholesale copy of the base theme (`:240`
`DistrictTheme out = baseTheme;`) and `out.district` is **never** assigned, so
the result still carries the *base* theme's district.

**Measured:** `ApplyProfileToDistrict(base=MidtownShops, profile=NightCity,
seed=5, district=Beachfront)` returns `out.district == MidtownShops (1)`, not
`Beachfront (5)`. Any caller that themes per district and then reads
`theme.district` gets the wrong label back.

Second, same function: the archetype skew is multiplied by
`profile.variationStrength` (`:246`):

```cpp
float w = baseTheme.archetypeWeights[s] +
          profile.archetypeSkew[s] * profile.variationStrength;
```

`variationStrength` is documented as "0..1 **seed perturbation**"
(`CityStyleProfile.h:49`), i.e. how much per-seed jitter to apply to the
densities. Using it to scale the profile's **defining signature** means a
profile whose whole point is its archetype mix barely applies it: NightCity
declares a `+0.25` skew toward `ModernBalconyHighRise` but, with
`variationStrength = 0.20`, only `+0.05` reaches the weights before
renormalisation - **20 % of the intended signature**.

**Fix:** set `out.district = district;` after the copy, and apply the
archetype skew at full strength, using `variationStrength` only for the
density jitter it is documented for.

---

### B04-DT2 (MEDIUM, API): `ProfileByName` cannot express a miss

`CityStyleProfile.cpp:164-172` returns a function-local `static const
StyleProfile invalid = {};` on a name miss. That default object has
`id == StyleProfileId::MiamiVice (0)` and an **empty** `name`.

The header documents the opposite contract
(`CityStyleProfile.h:52-54`): "ByName returns the first profile whose name
matches; **id() == kStyleProfileCount (invalid) on miss**." But
`StyleProfileId` has no invalid enumerator, and `kStyleProfileCount` (3) does
not fit the enum, so the documented sentinel is unreachable. `ProfileByName`
also has no `name` accessor other than the member itself, and a caller
checking `profile.id == kStyleProfileCount` gets a compile error / false.

Note the sibling API in the same module does it correctly:
`DistrictByName` returns `static_cast<DistrictType>(kDistrictCount)`
(`DistrictTheming.cpp:79`), a value the enum type can hold.

**Measured:** `ProfileByName("no-such-profile")` -> `id = 0` (MiamiVice),
`name = ""`.

**Impact:** a typo in a profile name silently selects **MiamiVice**, whose
own id is indistinguishable from a legitimate MiamiVice request. Only the
empty `name` distinguishes them, and nothing checks it.

**Fix:** either add an `Invalid` enumerator to `StyleProfileId` (and return
it), or return `std::optional<StyleProfile>`, or give `ProfileByName` a
`bool`-returning sibling (`TryProfileByName`).

---

### B04-IN1 (MEDIUM, robustness): `InteriorGenerator` accepts a NaN footprint and emits NaN geometry

`InteriorGenerator.cpp:279-296` clamps every parameter but never checks
finiteness. `std::clamp(NaN, 8.0f, 200.0f)` returns **NaN** (the comparisons
are false), so the clamp does not sanitise anything.

**Measured:** `footprintWidth = NaN` -> 5 rooms with non-finite bounds and a
non-finite mesh. `CityRoadGridGenerator::Generate` rejects a NaN boundary
point outright (`:1731-1736`), so the two PCG entry points behave
inconsistently.

**Fix:** reject or sanitise non-finite parameters the same way
`CityRoadGridGenerator::Generate` does (return an empty layout or clamp NaN
to the default before the range clamp).

---

### B04-BR1 (MEDIUM, geometry): the bridge approach ramps do not join the main span

Two independent discontinuities at the ramp/span joints in
`BridgeGenerator.cpp:235-268`:

**(a) Lateral frame flip.** The main span's lateral axis is
`latMain = LateralOf(chord)` (`:207`), while the ramps use
`lat0 = LateralOf(fwd0)` / `lat1 = LateralOf(fwd1)` derived from the
*authored yaws* (`:209`, `:211`). `fwd0`/`fwd1` are the road headings at the
endpoints and are **independent** of the chord direction - nothing checks
that they agree. With the shipped defaults (`start = {0,6,0}`,
`end = {60,7,0}`, `startYaw = endYaw = 0`) the chord runs along **+X**
(yaw 1.5708 rad) while the ramp heading is **+Z** (yaw 0): the lateral
vectors are **90 degrees apart**.

**Measured:** `dot(lat0, latMain) == 0.0` -> a 90 degree mismatch, and
**2024** LOD0 vertices end up off the chord line. `LateralOf` is
`Normalize({fwd.z, 0, -fwd.x})` (`:133-135`), so the two frames are not even
mirrored - they are unrelated.

**(b) Vertical step.** The ramp station heights use
`fy = y0 * (1 + s / rampStartLength)` (`:239`), sampled at
`s = -L + L*j/nR0` for `j in [0, nR0)` (`:236-238`). The last ramp station
therefore sits at `s = -L/nR0`, i.e. **one segment short of** `s = 0`, while
the main span's first station is at `s = 0` with height `y0`. The join is a
discontinuity.

**Measured (defaults):** last ramp station `fy = 5.667` vs the main span's
first station `fy = 6.000` -> a **0.333 m** vertical step, plus the 90 degree
lateral flip. The same step appears at the end joint (0.350 m).

**Note:** the header claims the deck is "watertight" and that "Approach ramps
descend linearly to grade 0" (`BridgeGenerator.h:6-10`); `docs/PCG_v22C.md`
repeats "the deck is watertight across the ramp/span joints". Neither holds.

**Fix:** derive the ramp lateral frame from the chord (or from the authored
yaw, but then *also* use that yaw for the main span so the two agree), sample
the ramp so its last station lands exactly on `s = 0` / `s = length`, and
assert that `startYaw` / `endYaw` are consistent with the chord - or default
them from the chord when the caller leaves them at zero.

---

### B04-BR2 (LOW, API): `BridgeResult::params` echoes the clamped deck but the mesh still uses the caller's endpoint heights

`BridgeGenerator.cpp:166-173` clamps the endpoints into `res.s0` / `res.s1`
(`res.s0[1] = std::max(res.s0[1], 0.0f)`), but `res.params = p` (`:167`)
stores the **unclamped** `p`, and `DeckY` / `SampleCenterline` read
`startHeight` / `endHeight` (`:144`, `:148`) which are set from the clamped
values (`:186-190`) - so the public query API and the public `params` field
disagree whenever the caller passed a negative endpoint height.

**Impact:** low (negative bridge endpoints are nonsense input anyway), but the
two public representations of the same deck must not diverge. This is fixed
by the same validation pass as R2-BR1.

---

### B04-SF1 (LOW, contract): `StreetFurniture` (v22) has no global output cap

`StreetFurniture.cpp:21-151` bounds each spline with
`maxPropsPerSpline` (`:79`) but never bounds the total across splines, so a
caller passing many splines gets an unbounded vector. The v22c
`PropLibrary` does bound the total (4096, `PropLibrary.cpp:349-351`), and the
v21/v22 `CityRoadGridGenerator` bounds `streetProps` at 4096
(`CityRoadGridGenerator.cpp:40`, `:1300`). The v22 module is the odd one out.
Carried over from R2-SF1; still open.

---

### B04-RG1 (LOW, regression-guard drift): the b19 probes for R2-PL2 / R2-PL1 no longer match the defects

`v22r_b19_tests.cpp:543-560` (R2-PL2) asserts
`pr.position[0] > 5.0f + spacingJitter + 0.1f` on the bent spline
`{(0,0), (5,0), (5,10)}`. The actual defect displaces the prop along **Z**
(segment 0 runs along X), so the X-coordinate stays at `5.0f` (the lateral
offset is added in X) and the predicate is false. The probe only happens to
fire because the *lateral* offset happens to exceed 5.0 in X on that
particular road width - it measures the wrong axis.

`v22r_b19_tests.cpp:562-574` (R2-PL1) asserts `palms <= 1`, but the defect
was fixed in-tree during this round (`PropLibrary.cpp:123-127` now uses
`std::ceil`), so the probe no longer describes a live defect.

**Fix:** replace the R2-PL2 probe with the B04-PL2 form used in
`v22r_b04_tests.cpp` (assert `position[2] < 0` for props with
`arcLength < arc[1]`), and delete or convert the R2-PL1 probe now that the
defect is fixed.

---

### B04-AG1 (MEDIUM-HIGH, serialization): AGSC cannot store a Promenade traffic-lane spline, and the editor silently downgrades Promenade roads to Ramp on reload

Two independent halves of the same incompatibility, both introduced by the v22
`CityRoadType::Promenade = 5` enum member
(`CityRoadGridGenerator.h:21-22`):

**(a) The AGSC writer rejects `roadType > 4` for traffic-lane splines.**
`SceneSerializer.cpp:364` (write) and `:605` (read) both validate
`spline.roadType > 4` and fail. `TrafficLaneSpline::roadType` is a
`CityRoadType` (`CityRoadGridGenerator.h:84`), whose v22 range is now 0..5, so
a valid Promenade lane spline makes the **whole scene fail to save**.

**Measured:** `SaveScene` with one `trafficLaneSpline` carrying
`roadType = 5` returns `false` with
"Scene data exceeds format limits or has inconsistent terrain data." - the
error string does not even hint at the road type.

**(b) The editor clamps the road type to 0..4 on load.**
`EditorApp.cpp:5843` and `:5954` do
`std::clamp(static_cast<int>(std::lround(first.roadType)), 0, 4)`, so a
Promenade road (5) is reloaded as **Ramp (4)**. The save path
(`EditorApp.cpp:5333` / `:5338`) writes `road.type` verbatim, so the type is
faithfully stored in the file and then destroyed by the reader.

**Measured:** `GenerateCityGrid` produces **4** Promenade roads for a
DowntownHighRise city; after the editor's save/load clamp they come back as
Ramp - a one-way ramp with 1 forward / 0 backward lanes instead of a
pedestrian esplanade.

Note (a) is currently latent for the *generated* grid, because
`AddTrafficLanes` gives promenade roads `forwardLanes = 0` and
`backwardLanes = 0` (`CityRoadGridGenerator.cpp:1901-1905`), so no lane
spline is created for them; but any hand-authored or future Promenade lane
spline breaks the save outright.

**Fix:** widen the AGSC bound to `<= 5` on both the write (`:364`) and the
read (`:605`) path - the format already carries the value as a `uint32` and
the road-point path already stores 5 fine (`SceneRoadPoint::roadType` is a
float, verified to round-trip 5 unchanged) - and widen the editor's clamp to
0..5 at `EditorApp.cpp:5843` and `:5954`. If the format version must change,
bump `kSceneVersion` (`SceneSerializer.cpp:15`) and gate the new bound.

---

### B04-AG2 (MEDIUM, serialization): the v22 per-lot building-placement hint is not persisted at all

`CityLot` gained five v22 fields (`CityRoadGridGenerator.h:64-72`):
`buildingStyleHint`, `buildingCenter`, `buildingYaw`, `buildingFootprintX`,
`buildingFootprintZ`. `docs/PCG_v22D.md` presents them as the placement
contract ("the editor may adopt it instead of re-deriving placement").

The AGSC `SceneCityLot` (`SceneSerializer.h:77-84`) has **none** of them, the
writer (`:321-333`) and the reader (`:517-533`) do not carry them, and the
editor's save (`:5341-5354`) and load (`:5928-5944`) loops skip them.

**Impact:** the hint is regenerated on every load from the *current* grid
settings rather than restored from the file, so a scene saved with one set of
grid settings and reopened with another silently changes every building
placement - and `buildingStyleHint` (the only field that names the intended
`DistrictStyle`) is lost entirely. Combined with B04-CR4 (the hint is already
wrong on a rotated grid), the whole per-lot placement contract is
non-functional across a save/reload cycle.

**Fix:** either extend `SceneCityLot` with the five fields (and bump the
AGSC version), or delete the fields from `CityLot` and stop advertising them
in `docs/PCG_v22D.md` - an unused, non-persisted field that silently changes
behaviour on reload is worse than no field at all.

---

## Fixed in-tree during this round (verified, no action needed)

| ID | Status | Evidence |
|----|--------|----------|
| R2-DT2 - `SelectArchetype` distribution bias | **FIXED** | `DistrictTheming.cpp:265-299` now draws a single uniform and walks the cumulative sum. Measured over 200 000 draws: every archetype's observed frequency matches its weight to within 0.1 pp (was 21 % observed for a 5 % weight). |
| R2-AG1 - AGSC v4 reader rejects v22 `DistrictStyle` 4..13 | **FIXED** | `58a9e8f`. Test 8 saves and reloads a `style = 13` scene successfully. |
| R2-PL1 - catalog `weight < 1` collapses a type to a single prop | **FIXED** | `PropLibrary.cpp:123-127` now scales with `std::ceil`. Measured: PalmTree 36, BusShelter 43, CafeUmbrella 40 on a 400 m spline. |

## Carried over from b19 and still open

R2-CR1 (lane dividers on the centreline - re-verified live), R2-CR3
(`RebuildNetworkMetadata` leaves stale `roadMarkings` - note this is the
*opposite* of B04-CR3: the header says roadMarkings should be cleared like
streetProps; the code clears streetProps but not roadMarkings, so roadMarkings
survive with stale indices), R2-CR4 (no coordinate-magnitude cap),
R2-BR1 (NaN bridge endpoints), R2-IN1 (small-footprint stairs outside the
envelope), R2-B1 (Release-blind tier-taper assert), R2-B2 (PCG's private RNG),
R2-B3 (unchecked `BuildingGenerator` accessors), R2-SF1 (no global cap in
StreetFurniture).

---

## Security review (round 2)

**Trust model.** The PCG modules take no untrusted file or network input
directly. The reachable hostile inputs are the **city boundary polygon** and
the **road authoring data**, both drawn/edited in the editor and persisted to
AGSC. The relevant threat is a malformed or hostile `.AGSC` / boundary that
makes the generator allocate unbounded memory, spin forever, or write out of
bounds.

**Checked and found safe:**

* `CityRoadGridGenerator::Generate` validates finiteness of every boundary
  point (`:1731-1736`), the point count (<= 4096, `:1727-1739`), the polygon
  area (>= 100 m^2, `:1770`), self-intersection (`:1771`, `IsSimplePolygon`),
  the district enum (`:1780`) and every setting (`:1775-1780`). Degenerate
  inputs are rejected with a non-empty error string - verified live for
  2-point, NaN and district-99 boundaries.
* `GradeTerrain` validates the resolution (>= 2), the heightfield size and
  every height (`:1927-1936`), and the road data (`:1937-1944`); it writes
  only inside the heightfield (`heights[z * resolution + x]`, `:2014-2015`).
* `RebuildNetworkMetadata` re-validates every road before use (`:1634-1641`)
  and returns `false` on bad data; the editor handles that (`EditorApp.cpp`
  `:6562`, `:6667`, `:6741`).
* `SceneSerializer` is a separate module and was reviewed in the b19 round;
  it bounds every count and validates floats on load.
* No `rand()`, `time()`, `std::random_device`, file I/O, network I/O, pointer
  arithmetic or raw allocation appears anywhere in `src/PCG/**`.

**Security-relevant issues in PCG (ranked):**

1. **B04-CR2 (HIGH, memory exhaustion)** - a single user-drawn 4 km boundary
   produces 945 000 road markings (~30 MB) against a documented 16 384 bound.
   The generator trusts the boundary's *extent* even though it validates its
   finiteness and count. This is the PCG-side half of R2-CR4 (no
   coordinate-magnitude cap): combined, a boundary with a 1e30 coordinate or
   simply a very large city is a **local DoS** in the editor and a **scene-file
   bloat** vector if the boundary is authored by an untrusted party. The
   documented bounds in the header are the contract the renderer will size
   buffers against, so exceeding them is a correctness bug with a
   denial-of-service flavour.
2. **R2-CR4 (MEDIUM, DoS)** - still open: `Generate` accepts finite-but-huge
   coordinates and `makeLines` (`:1826-1850`) then iterates
   `(max - min) / blockSpacing` times.
3. **B04-IN1 (MEDIUM, NaN propagation)** - a NaN footprint reaches the mesh
   as NaN vertices. NaN in a vertex buffer is not a memory-safety issue on
   D3D12 (it is a float payload), but it silently corrupts the rendered
   geometry and can defeat any later finiteness filter.
4. **R2-BR1 (LOW)** - NaN bridge endpoints emit NaN vertices.
5. **B04-CR3 (HIGH, integrity)** - the street-dressing wipe is a data-loss
   issue in the editor's save/reload path rather than a memory-safety one.

No memory-safety defect (out-of-bounds read/write, use-after-free, integer
overflow on a hostile length, unchecked allocation) was found in `src/PCG/**`
in this round.

---

## Exhaustion summary (rounds 3+)

* Round 1 (b19) found 16 defects; round 2 (b04) adds **14** new ones
  (B04-CR1..CR4, PL1..PL4, DT1, DT2, IN1, BR1, BR2, AG1, AG2 - with SF1 and
  RG1 carried over).
* Three b19 findings were **fixed in-tree** during this round and are now
  verified green (R2-DT2, R2-AG1, R2-PL1).
* Two b19 regression probes no longer describe live defects and need
  updating (B04-RG1).
* Every module under `src/PCG/**` has now been read end-to-end in at least one
  round. The remaining open items are all **localised, small, and have a
  named fix**; none of them require a redesign.
* The three highest-impact items (B04-CR1 misplaced markings, B04-CR3 wiped
  street dressing, B04-AG1 Promenade downgrade) are all in the *integration*
  of correct-looking parts rather than in the parts themselves - they only
  reproduce when the generator is driven with a non-degenerate boundary or a
  round-tripped scene, which the existing regression suites never do.

---

## Test suite - `AG3dC++/v22r_b04_tests.cpp` (new file)

Plain `main()` + `Require()`, standalone (MSVC 2022, x64):

```
cd F:\AG3D
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /nologo /std:c++20 /EHsc /O2 /W3 /I AG3dC++ /I AG3dC++\src ^
   AG3dC++\v22r_b04_tests.cpp ^
   AG3dC++\src\PCG\BuildingGenerator.cpp ^
   AG3dC++\src\PCG\CityRoadGridGenerator.cpp ^
   AG3dC++\src\PCG\v22\BridgeGenerator.cpp ^
   AG3dC++\src\PCG\v22\InteriorGenerator.cpp ^
   AG3dC++\src\PCG\v22\StreetFurniture.cpp ^
   AG3dC++\src\PCG\v22b\CityStyleProfile.cpp ^
   AG3dC++\src\PCG\v22b\DistrictTheming.cpp ^
   AG3dC++\src\PCG\v22c\PropLibrary.cpp ^
   AG3dC++\src\Core\SceneSerializer.cpp /Fe:v22r_b04_tests.exe
v22r_b04_tests.exe
```

**Result on the current tree: `known bugs still present: 18`,
`v22r_b04_tests: all assertions passed`** (exit code 0; the KnownIssue probes
report without failing the run).

Coverage:

1. **BuildingGenerator** - 48-byte vertex `static_assert` for
   `BuildingVertex` / `InteriorVertex` / `BridgeVertex`; seed determinism via
   an FNV-1a mesh hash; CW-front winding on all three LODs; finiteness;
   **monotonic tier taper across all 14 styles** (upper footprint subset of
   the lower, non-degenerate).
2. **CityRoadGridGenerator** - generation, determinism of the marking array
   (FNV-1a), the 16384 marking cap and the 4096 prop cap; **B04-CR1** (all
   crosswalks / stop lines / fillet arcs must not sit at the grid origin -
   probed with a city offset to 1000..1400 and a 0.7 rad rotation so a
   "stuck at the origin" defect cannot hide); **B04-CR2** (cap on a 4 km
   city); **B04-CR3** (street props survive a rebuild); R2-CR1 (lane
   dividers off the centreline); degenerate-boundary rejection (2-point, NaN,
   district 99); `GradeTerrain` validation.
3. **BridgeGenerator** - endpoint height reproduction, LOD0 > LOD1 density,
   CW-front winding, finiteness; **B04-BR1** (ramp heading vs chord yaw;
   ramp-to-span vertical step); R2-BR1 (NaN endpoint probe).
4. **InteriorGenerator** - room count, stairs/elevator presence, CW-front
   winding, per-floor door-graph BFS connectivity, seed determinism, floor 0
   at y = 0; R2-IN1 (small-footprint stairs inside the envelope).
5. **StreetFurniture (v22)** - props generated, finiteness, per-spline
   `maxPropsPerSpline`, traffic light at the flagged end, no props inside the
   intersection clearance zone.
6. **PropLibrary (v22c)** - **B04-PL1** (per-spline cap), **B04-PL2**
   (no backwards extrapolation - Z-axis form), **B04-PL3** (per-spline side
   alternation, side-agnostic), **B04-PL4** (`maxLateralOffset` honoured),
   global 4096 cap.
7. **v22b theming** - table and profile validation, weight sum, archetype
   distribution vs the table (R2-DT2 regression), **B04-DT1** (district echo
   and skew strength), **B04-DT2** (profile-name miss sentinel), selection
   determinism, case-insensitive lookup, `DistrictByName` invalid sentinel.
8. **AGSC** - a v22-style building (`style = 13`) saves and reloads (R2-AG1
   regression).
9. **AGSC / editor road-type compat** - **B04-AG1**: a traffic-lane spline
   carrying the v22 `Promenade` type (5) must still be saveable (the AGSC
   bound is `roadType > 4`), and the editor's 0..4 road-type clamp must not
   downgrade Promenade to Ramp.

---

## Priority fix plan

1. **B04-CR1** - add the intersection offset before `ToWorld` in
   `AddIntersectionDetail` (`:612-617`, `:649-654`, `:693-710`). One-line
   changes in three places; the largest visible win in the PCG tree.
2. **B04-CR3** - expose a public street-dressing rebuild and call it after
   every `RebuildNetworkMetadata`, or stop clearing `streetProps` and repair
   their indices instead. Restores the entire v21/v22 street-dressing
   feature after save/reload and manual road edits.
3. **B04-CR2** - add the `kMaximumRoadMarkings` guard to the five push sites
   in `AddIntersectionDetail` (`:623`, `:659`, `:681`, `:701`, `:717`) and
   move the call after `AddRoadSegmentMarkings`.
4. **B04-PL1 / B04-PL2 / B04-PL3 / B04-PL4** - one shared per-spline
   counter; `lo = 0` + clamped `t` in `PointAtArcLength`; fold `splineIndex`
   into `SideForType`; clamp the lateral offset to `maxLateralOffset`.
5. **B04-DT1 / B04-DT2** - set `out.district = district` and apply the
   archetype skew at full strength; give `ProfileByName` a reachable miss
   sentinel (or a `TryProfileByName`).
6. **B04-AG1 / B04-AG2** - widen the AGSC traffic-lane-spline road-type
   bound to 5 (`SceneSerializer.cpp:364` and `:605`) and the editor's
   road-type clamp to 0..5 (`EditorApp.cpp:5843`, `:5954`) so a Promenade
   road survives a save/reload cycle; and either persist the five v22 lot
   building-hint fields in AGSC or remove them from `CityLot` and from
   `docs/PCG_v22D.md`.
7. **B04-BR1 / B04-BR2 / B04-IN1** - derive the bridge's ramp frame from the
   chord (or validate the authored yaws against it), land the last ramp
   station exactly on the span joint, validate `BridgeParams` for finiteness,
   and sanitise non-finite `InteriorParams`.
8. **B04-CR4** - compute the lot building hint in the lot's oriented frame.
9. **B04-RG1** - refresh the stale b19 probes (R2-PL2's axis, R2-PL1's
   now-fixed defect).
10. **R2-CR4 / R2-CR1 / R2-CR3 / R2-B2 / R2-B1 / R2-B3 / R2-SF1** - carried
    over from b19; unchanged priority.



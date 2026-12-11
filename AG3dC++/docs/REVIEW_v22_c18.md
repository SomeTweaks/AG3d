# AG3D v22 Ã¢â‚¬â€ Round-2 audit (C18) review

**Reviewer:** explore subagent (audit C18, respawn)
**Date:** 2026-12-11
**Scope:** full read of `Release\dumps\dump1.txt` (46 626 lines), `dump2.txt` (49 059) and
`dump3.txt` (51 731); deep focus on `src\PCG\**` (round 2), a security pass over the
serialization/validation surface, and a follow-up pass over the remaining modules.

**Deliverables produced by this review (and nothing else was modified):**

| File | Purpose |
|---|---|
| `AG3dC++\v22r_c18_tests.cpp` | new self-contained regression suite (own `main()`), 18 048 checks |
| `AG3dC++\docs\REVIEW_v22_c18.md` | this report |

No engine source file was edited. Nothing was written into `Release\v17`Ã¢â‚¬Â¦`v22`.

---

## 0. How to run the new suite

```bat
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cd /d F:\AG3D\AG3dC++
cl /nologo /std:c++20 /EHsc /O2 /W3 /I . /I src v22r_c18_tests.cpp ^
   src\PCG\BuildingGenerator.cpp src\PCG\CityRoadGridGenerator.cpp ^
   src\PCG\v22\InteriorGenerator.cpp src\PCG\v22\BridgeGenerator.cpp ^
   src\PCG\v22\StreetFurniture.cpp src\PCG\v22c\PropLibrary.cpp ^
   src\PCG\v22b\DistrictTheming.cpp src\PCG\v22b\CityStyleProfile.cpp ^
   /Fe:F:\WinTemp\v22r_c18_tests.exe
F:\WinTemp\v22r_c18_tests.exe
```

Both `.` **and** `src` are required on the include path: `BuildingGenerator.h`
is included as `"src/PCG/BuildingGenerator.h"` while `BuildingGenerator.cpp`
includes `"PCG/BuildingGenerator.h"`, and every `v22*` header mixes both styles
(`"src/Core/Math/AGMath.h"` + `"PCG/v22b/DistrictTheming.h"`).

**Result on this tree:** `18048 checks, 1 failure(s)` Ã¢â‚¬â€ the single failure is the
confirmed contract bug **C18-01** below. The suite is therefore a *regression gate*
that is red until C18-01 is fixed, after which it must go fully green.

---

## 1. Findings summary

| ID | Sev | Location | Finding |
|---|---|---|---|
| C18-01 | **High** | `src\PCG\v22b\CityStyleProfile.cpp:70` | `ProfileByName()` miss does not return the documented invalid sentinel Ã¢â‚¬â€ silent fallback to `MiamiVice` |
| C18-02 | **High** | `src\PCG\BuildingGenerator.cpp:1442` | tier-taper invariant is guarded by `assert()` only Ã¢â€ â€™ no-op in Release |
| C18-03 | Medium | `src\PCG\v22\InteriorGenerator.cpp:380,386,390,399` | fixed-size C arrays sized to the *inclusive* interpretation of `NextInt` while the call site uses the *exclusive* one |
| C18-04 | Medium | `src\PCG\CityRoadGridGenerator.cpp:623,659,701` | `AddIntersectionDetail()` pushes road markings with no `kMaximumRoadMarkings` guard |
| C18-05 | Medium | `src\Core\EngineSettings\EngineSettings.h:246,264` | settings INI parsing uses unguarded `std::stoi/std::stof` and `val.front()` |
| C18-06 | Medium | `src\Core\ProjectSerializer\ProjectSerializer.cpp:109,140,189,222` | per-section element count guards are ~4x too loose Ã¢â€ â€™ `reserve()` amplification on hostile files |
| C18-07 | Low | `src\PCG\v22c\PropLibrary.cpp:265,297` | traffic-light / perimeter props mislabelled `Zone::AtIntersectionStart` |
| C18-08 | Low | `src\PCG\v22c\PropLibrary.cpp:105,140` | dead `maxLat`; `lateralMag` can exceed `maxLateralOffset` |
| C18-09 | Low | `src\PCG\v22c\PropLibrary.cpp:38,189,349` | negative arc-length sample collapses to the spline start; O(nÃ‚Â²) dedup; intermediate prop vector unbounded |
| C18-10 | Low | `src\PCG\v22\BridgeGenerator.cpp:196 vs 142` | `DeckY` formula duplicated in the lambda and the member function |
| C18-11 | Low | `src\PCG\v22\BridgeGenerator.cpp:320,326` | left/right railing quads have swapped U/V mapping |
| C18-12 | Low | `src\PCG\v22\StreetFurniture.cpp:79` | `maxPropsPerSpline` is not clamped/validated |
| C18-13 | Low | `src\PCG\BuildingGenerator.cpp:2492` | `curtainTower` loggia branch is dead for `DowntownLimestoneBlock` |
| C18-14 | Info | `src\PCG\v22b\DistrictTheming.cpp:155` | `DistrictType::Residential/Beachfront/Marina/Historic` unreachable from `Generate()` |
| C18-15 | Info | `src\PCG\CityRoadGridGenerator.cpp:172,216,1826` | O(nÃ‚Â²) polygon checks + unbounded grid-line count for huge boundaries |
| C18-16 | Info | `AG3dC++\FoliageSystem.cpp:34,96` | legacy root-level stub calls undeclared helpers and non-deterministic `random()` |

**Also observed, already known / not re-raised:** the `ragdoll_tests` instability
(out of scope for v22, documented in `docs\TESTS_v22.md`), and the `EditorApp.cpp`
teardown that still relies on `WaitForGpu()` alone (`docs\AUDIT_v22.md:74`,
`EditorMain.cpp:1707`).

---

## 2. Findings in detail

### C18-01 Ã¢â‚¬â€ `ProfileByName()` miss is indistinguishable from a hit (High)

`src\PCG\v22b\CityStyleProfile.cpp:64-72`

```cpp
const StyleProfile& ProfileByName(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kStyleProfileCount; ++i) { ... }
    static const StyleProfile invalid = {};
    return invalid;                 // <-- id defaults to StyleProfileId::MiamiVice
}
```

`CityStyleProfile.h:52-53` documents the contract
*Ã¢â‚¬Å“`id() == kStyleProfileCount` (invalid) on missÃ¢â‚¬Â*, and `StyleProfile::id` has a
default member initialiser of `StyleProfileId::MiamiVice` (`CityStyleProfile.h:25`).
So a typo'd profile name in an editor panel / config silently yields the
**MiamiVice** parameter bundle (palette, floors, densities) instead of an error.
Because the return type is a reference to a function-local static, callers cannot
detect the miss by lifetime.

*Verified by the new suite:* `Check(missing.id == kStyleProfileCount, ...)` fails today.

**Fix plan (API-compatible, pick one):**
1. Add an explicit enumerator `StyleProfileId::Invalid = 3` (append-only, keeps
   `kStyleProfileCount == 4`, serialized ids 0..2 unaffected) and set
   `invalid.id = StyleProfileId::Invalid`; or
2. Return a `const StyleProfile*` (nullptr on miss) Ã¢â‚¬â€ breaking, do it together
   with the editor call sites; or
3. Keep the reference return but make the sentinel's `name` empty *and* add
   `bool ProfileExists(std::string_view)`.
   Option 1 is recommended; add the `id == Invalid` check to the new suite.

### C18-02 Ã¢â‚¬â€ tier-taper invariant is `assert()`-only (High)

`src\PCG\BuildingGenerator.cpp:1442`

```cpp
assert(upper.x0 >= lower.x0 - 1.0e-4f && ... && upper.x1 > upper.x0);
```

The clamp + `repairAxis` logic above it (lines ~1429-1439) is the only thing that
guarantees the documented *Ã¢â‚¬Å“every upper footprint is a subset of the tier belowÃ¢â‚¬Â*
silhouette invariant. In Release (`NDEBUG`) the `assert` compiles out, so a future
archetype that violates the clamp silently emits inverted / zero-area walls
(`EmitFacadeDetailed` then computes `bayWidth = sideLength / bays` from a negative
length Ã¢â€ â€™ garbage UVs and back-facing quads) and the meshes are still uploaded.

**Fix plan:** replace the `assert` with a runtime `if (...) { /* repair */ }`
that clamps the upper tier to the lower tier and returns/continues; keep the
assert for debug. `BuildingGenerator_tests.cpp:133-138` already pins the
invariant, so the repair must not weaken it.

### C18-03 Ã¢â‚¬â€ fixed-size arrays in the strip partition (Medium)

`src\PCG\v22\InteriorGenerator.cpp:379-399`

```cpp
const int n = (f < 0) ? 1 : 2 + rng.NextInt(0, 3);   // n Ã¢Ë†Ë† {2,3,4}
float cut[3];   for (i < n-1) cut[i] = ...            // n=5 would write cut[3]
float edges[5]; ... edges[n] = 1.0f;                  // n=5 would write edges[5]
float w[4];     for (i < n) w[i] = ...                // n=5 would write w[4]
float xs[5];    for (i < n) xs[i+1] = ...; xs[n] = x1;// n=5 would write xs[5]
```

`DeterministicRng::NextInt(min, max)` is **maximum-exclusive**
(`src\Core\Math\AGMath.h:894`), so today `n Ã¢â€°Â¤ 4` and the arrays are exactly big
enough. This is a latent stack buffer overflow that appears the moment anybody
changes `NextInt` to inclusive semantics, changes the multiplier, or raises the
strip count. It also cannot be caught by a test, because the test would have to
reproduce the same off-by-one.

**Fix plan:** use `std::array<float, 5>` / `std::array<float, 6>` with
`static_assert(kMaxStrips + 1 <= size)`, derive `n` through a named constant
(`kInteriorMaxStripsPerSide`), and clamp `n` defensively
(`n = std::clamp(n, 1, kInteriorMaxStripsPerSide)`). Add the arrays' bounds to
the new suite once the constants exist.

### C18-04 Ã¢â‚¬â€ `AddIntersectionDetail()` can exceed the documented marking cap (Medium)

`src\PCG\CityRoadGridGenerator.cpp`

`CityRoadGrid::roadMarkings` is documented as *Ã¢â‚¬Å“Bounded to 16384 entriesÃ¢â‚¬Â*
(`CityRoadGridGenerator.h:194-197`). `AddRoadSegmentMarkings` (:794, :814, Ã¢â‚¬Â¦)
and `AddIntersectionTurnArrows` (:984) honour the cap with
`if (grid.roadMarkings.size() >= kMaximumRoadMarkings) break;`.
`AddIntersectionDetail()` (:623 fillets, :659 zebras, :701 stop lines) does
**not** Ã¢â‚¬â€ it only `reserve(2048)` (:575) and then pushes 4 corners Ãƒâ€” 6 segments
+ 4 approaches Ãƒâ€” `numZebras` + 4 stop lines per intersection, where
`numZebras = max(4, max(uWidth,vWidth)/0.6)` Ã¢â‚¬â€ i.e. an avenue (18 m) emits ~30
zebras per crossing.

A boundary with many grid crossings inside the 4 096-point limit therefore
produces an unbounded `roadMarkings` vector; the renderer uploads it as one
buffer and the visibility-culling budget assumption silently breaks.

**Fix plan:** add the same `size() >= kMaximumRoadMarkings` early-out to all
three loops in `AddIntersectionDetail` (or hoist the check into a small
`pushMarking()` helper used by every marking emitter). The new suite already
asserts `roadMarkings.size() <= 16384` and must stay green.

### C18-05 Ã¢â‚¬â€ settings INI parsing is exception-unsafe (Medium, security)

`src\Core\EngineSettings\EngineSettings.h:246` (`LoadEngineSettings`) calls
`std::stoi(val)` / `std::stof(val)` for ~50 keys with no `try/catch`. A hand-edited
`default_settings.ini` containing e.g. `rendering.fov:abc` throws
`std::invalid_argument` out of a function whose return type is `bool` Ã¢â€ â€™
uncaught exception Ã¢â€ â€™ `std::terminate` at startup. `:264` additionally does

```cpp
if (val.front() == '[' && val.back() == ']')   // val may be empty
```

on the value of `shadows.cascade_split`; an empty value is UB-adjacent (relying
on `basic_string::front()` of an empty string) and the `while` loop can then
`std::stof("")` Ã¢â€ â€™ throw.

**Fix plan:** (a) wrap the whole body in `try { ... } catch (const
std::exception&) { return false; }` (or add a `ParseFloat/ParseInt` helper that
returns a fallback), (b) guard `if (val.size() >= 2 && val.front() == '[' &&
val.back() == ']')`, (c) validate the parsed values against known ranges
(`fov` 30..110, `cascade_split` strictly increasing in (0,1], `antialiasing_samples`
Ã¢Ë†Ë† {1,2,4}, `texture_max_size` power-of-two) so a corrupt INI cannot poison the
renderer. Same treatment for `python engine_settings.py` if it is still used.

### C18-06 Ã¢â‚¬â€ `.agproj` section count guards are too loose (Medium, security)

`src\Core\ProjectSerializer\ProjectSerializer.cpp`

Each `Deserialize*` does `out.reserve(count)` **after** only a coarse guard:

| Function | Guard | True minimum encoded bytes per element |
|---|---|---|
| `DeserializeTerrainChunks` :109 | `count > size / 28u` | 28 (exact) |
| `DeserializeModelRefs` :140 | `count > size / 12u` | 4+4+12+12+12 = 44 |
| `DeserializeInteriors` :189 | `count > size / 12u` | 4+4+12+12+4+4 = 40 (+ overrides) |
| `DeserializeMapIcons` :130 | `count > size / 12u` | 4+4+12+4+4 = 28 |
| `DeserializeBuildings` :176 | `count > size / 12u` | 4+4+12+12+12+4 = 48 |
| `DeserializeVehicles` :238 | `count > size / 12u` | 4+4+12+4 = 24 |
| `DeserializeMissions` :267 | `count > size / 8u` | 8 (exact) |
| `DeserializeAudioBindings` :296 | `count > size / 8u` | 4+4+12+1 = 21 |

`BinaryReader` itself is safe (`Take()` bounds-checks every read, `String()` is
capped by `kMaxStringLength = 1 MiB`, :20), so this is **not** an overflow Ã¢â‚¬â€ it
is a *pre-read* allocation amplification: a 100 MiB `Models` section can make
the reader `reserve()` ~8.3 M `AgprojModelRef` (each with two `std::string`s) Ã¢â€°Ë†
800 MB before the first failed read aborts the loop. On a 32-bit tool or a
memory-limited CI box that is an effective DoS on a crafted project file.

**Fix plan:** change every guard to the real per-element minimum
(`count > size / kMinBytesPerElement`, with `kMinBytesPerElement` per section as
in the table) or, simpler and allocation-free, drop the `reserve()` entirely and
let the vector grow (the loop still fails fast on the first bad read). Also
consider a hard per-section element cap (e.g. 1 M) as defence in depth.

**Verified correct in the same file (no action):** `LoadArchive` validates the
section-table extent against the file size (:479), rejects unknown versions
(:528), validates `section < AgprojSection::Count` (:513) and every
`offset/size` against the payload size (:501); `FindSectionPayload` re-validates
the range (:517); `AppendSection`/`AppendVector` write a contiguous section
table. The round-trip / legacy-v1 / corruption tests in
`SceneSerializer_tests.cpp` cover these paths.

### C18-07 Ã¢â‚¬Â¦ C18-13 Ã¢â‚¬â€ PCG round-2 detailed notes (Low)

**C18-07 `src\PCG\v22c\PropLibrary.cpp:265,297`** Ã¢â‚¬â€ in
`PlacePropsAtIntersection` the traffic light placed at `s = -1.0f` (the
*end* of the axis) is tagged `Zone::AtIntersectionStart`, and all eight
perimeter props are also `AtIntersectionStart`. Consumers that group props by
zone (e.g. renderer batching or editor gizmos) will mis-bucket them.
Fix: tag the `-1.0f` light `Zone::AtIntersectionEnd` and the perimeter ring
`Zone::AlongSpline` (or add a dedicated `Perimeter` enumerator, append-only).

**C18-08 `src\PCG\v22c\PropLibrary.cpp:105,140`** Ã¢â‚¬â€ `maxLat` is computed and
never used; `lateralMag = std::max(cat.clearance, std::min(latClearance,
params.maxLateralOffset))` lets the catalog clearance win over
`maxLateralOffset`. All current catalog clearances (Ã¢â€°Â¤ 2.5 m) are below the
default `maxLateralOffset` (5 m), so there is no live misbehaviour, but the
parameter is meaningless for any future prop with a larger clearance.
Fix: `lateralMag = std::clamp(std::max(cat.clearance, 0.0f), 0.0f,
std::min(params.maxLateralOffset, latClearance))` and delete `maxLat`.

**C18-09 `src\PCG\v22c\PropLibrary.cpp:38,189,349`** Ã¢â‚¬â€ (a) `PointAtArcLength`
is called with `s + jitterS`; for `count % 2 == 1` the jitter is negative, so the
first slot of every type can sample a negative arc length and collapse onto
`points.front()` with `yaw = 0` (:38-41) Ã¢â‚¬â€ a visible prop cluster at the spline
start. (b) the dedup pass is O(nÃ‚Â²) over the per-spline result (:189). (c)
`GenerateStreetProps` caps at 4096 only **after** building every spline's
`PlacePropsAlongSpline` result (:350); with 13 catalog types Ãƒâ€”
`maxPropsPerSpline` per road, the intermediate vector is unbounded (a 2 000-road
city with the default 64 budget peaks at ~1.6 M entries Ã¢â€°Ë† hundreds of MB).
Fix: clamp `jitterS` to the remaining span (`s + jitterS < 0 ? 0 : Ã¢â‚¬Â¦`), use a
spatial hash or bucket-by-arc dedup, and stop feeding new splines once the
global budget is reached.

**C18-10 `src\PCG\v22\BridgeGenerator.cpp:196` vs `:142`** Ã¢â‚¬â€ `deckY(t)` inside
`Generate()` re-implements `BridgeResult::DeckY(t)`. Two copies of
`lerp(y0,y1,t) + camber*4t(1-t)` is exactly the kind of drift that breaks the
documented *Ã¢â‚¬Å“y(0) == start height and y(1) == end height EXACTLYÃ¢â‚¬Â* contract.
Fix: build the stations through the member function (or a single shared
`DeckHeight(t)` free function) and add the endpoint-exactness check to the
suite (already present).

**C18-11 `src\PCG\v22\BridgeGenerator.cpp:320,326`** Ã¢â‚¬â€ the left-edge railing is
emitted with `right = (0, rh, 0)`, `up = fwd` and the right-edge with
`right = fwd`, `up = (0, rh, 0)`, both with `uScale = segLen`, `vScale = rh`.
Because `EmitQuad` maps U to `right`, one railing's U runs vertically and the
other's horizontally Ã¢â€ â€™ asymmetric texture orientation on the two kerbs.
Fix: normalise both edges to `right = fwd`, `up = (0, rh, 0)` (swap the
normal/UV derivation instead of the axes).

**C18-12 `src\PCG\v22\StreetFurniture.cpp:79`** Ã¢â‚¬â€ `maxPropsPerSpline` is used
raw; the struct default is 96 but nothing validates a caller-supplied
`1e9`. Fix: clamp it (`std::clamp(p.maxPropsPerSpline, 1u, 4096u)`) next to the
other parameter clamps at :24-28.

**C18-13 `src\PCG\BuildingGenerator.cpp:2492`** Ã¢â‚¬â€ the `curtainTower` fast path
requires `t.surface == SurfaceStyle::GlassCurtain`; `DowntownLimestoneBlock`
emits `SurfaceStyle::Concrete` with `CellType::ExteriorWall`, so its loggia
branch is unreachable and the style silently loses the balcony treatment that
`UsesDeepLoggias()` advertises. Either give the limestone tiers
`GlassCurtain`-style punctured openings or remove it from
`UsesDeepLoggias()`; a unit test that asserts *every* `UsesDeepLoggias()` style
emits `MaterialSlot::LoggiaGlass` would pin the intent.

### C18-14 Ã¢â‚¬Â¦ C18-16 Ã¢â‚¬â€ informational

**C18-14 `src\PCG\v22b\DistrictTheming.cpp:155`** Ã¢â‚¬â€ `kThemes` has entries for
`Residential`, `Beachfront`, `Marina` and `Historic`, and `DistrictByName`
resolves their names, but `CityRoadGridGenerator::Generate` rejects any district
id `> 3` (`CityRoadGridGenerator.cpp:1780`) and `CityDistrictType` only has four
values. Those four themes are therefore dead for the city pipeline (reachable
only by calling the API directly). Either wire them through the editor's district
combo (append-only enum change in `CityDistrictType`) or document them as
API-only. Note the v22b Ã¢â€ â€™ `DistrictStyle` mapping is guarded by `kStyleMap[4]`
(:545) and is safe because of that same `> 3` check.

**C18-15 `src\PCG\CityRoadGridGenerator.cpp:172,216,1826`** Ã¢â‚¬â€ `IsSimplePolygon`
is O(nÃ‚Â²) over 4 096 points (Ã¢â€°Ë†8 M segment pairs) and `TriangulatePolygon` is
O(nÃ‚Â²) ear clipping; `makeLines` derives its line count from the boundary extent
divided by `blockSpacing` (clamped to [40,250]) with no upper bound, so
`AddIntersections` is O(uLines Ãƒâ€” vLines Ãƒâ€” boundaryPoints). All of these are
bounded in practice by the 4 096-point boundary and the editor's grid settings,
but a pathological boundary makes `Generate()` take seconds on the UI thread.
Recommendation: keep the current numeric limits and add a soft warning above
N lines/intersections, or move `Generate()` off the UI thread (it is pure and
deterministic, so it can run on a worker and be swapped in atomically).

**C18-16 `AG3dC++\FoliageSystem.cpp:34,96` (+ `.h`)** Ã¢â‚¬â€ root-level legacy stub:
calls `WorldPartition::WorldToCell(...)` as if it were a static member of
`FoliageSystem`, `random<double>()`, `randomDouble()`, `randomUniform()` and
`clearAll()` Ã¢â‚¬â€ none of which are declared anywhere in the file or its header.
It cannot compile as written and uses non-deterministic `random()`, contradicting
`ENGINE_DOCS.md` Ã‚Â§Determinism. It is not part of any CMake target, so it is dead
code that will break the build the day someone globs the root directory.
Recommendation: delete the pair (`FoliageSystem.cpp/.h`) or mark the files
`#if 0` with a TODO; the live implementation is
`src\World\Foliage\ProceduralFoliageSystem.*`.

---

## 3. Security round (round 2)

### 3.1 Verified hardened (no action)

* `src\Core\SceneSerializer.cpp` Ã¢â‚¬â€ the strongest file in the tree. Every read is
  bounds-checked (`Reader::Has`, :139), 2 GiB file cap (:156), explicit version
  gate 1..4 (:667), every array count has a limit and the sum of lane-spline
  points is capped (:943), `DecodeMeshAsset`/`DecodeTextureAsset` validate
  strides, byte counts and exact remaining sizes (:723, :792),
  `LoadAssetPackage` rejects unknown types, duplicate names, out-of-range
  offsets **and overlapping payload ranges** (:943, :989). `SaveScene` mirrors
  the same limits.
* `OpenWorldProject.cpp` Ã¢â‚¬â€ `IsValid` (:12) rejects non-finite camera values,
  out-of-range pitch, non-positive move speed/sensitivity; `Save` adds per-entry
  validation for models (:38), foliage (:75), water sources (:95) and terrain
  vertices (:120) with explicit caps; `Load` accepts only versions 1..8 and
  rejects trailing garbage (:349). Round-trip is covered by
  `OpenWorldProject_tests.cpp`.
* `WaterSimulation.cpp` Ã¢â‚¬â€ `AddSource`/`RestoreSources` validate finiteness and
  positivity and cap the source count at 4 096 (:39); `Update` rejects a
  non-finite timestep, clamps `dt` to 50 ms, caps particles at `MaxParticles`
  (512) and rejects a non-finite ground sampler (:73, :96). Scenario
  `throw std::invalid_argument` is intentional and tested.
* `src\Core\ProjectSerializer\ProjectSerializer.cpp` Ã¢â‚¬â€ archive-level framing
  (see C18-06 for the one gap).
* `LPPE.cpp` Ã¢â‚¬â€ `Simplify` validates non-finite vertex data and throws
  `out_of_range` on quantization overflow (:102); `BuildFromSubMeshes` validates
  every source index (:513-517) and build settings (:487-493);
  `AppendClusters` bounds triangle counts; `SelectLevel` rejects invalid camera
  values (:433).

### 3.2 `LPPE` large-mesh LOD: level 0 is empty (Medium, needs a renderer check)

`src\PCG\LPPE.cpp:539-570`

```cpp
if (totalTriangles >= 100000) {
    mesh->levels.push_back({});            // level 0 = default-constructed, EMPTY
    LPPELevel coarseLevel{}; ... AppendClusters(*mesh, geometry, /*lodLevel*/ 1, ...);
    mesh->levels.push_back(coarseLevel);   // level 1 = the only real geometry
    return mesh;
}
```

`LPPEMesh::SelectLevel` starts at `selectedLevel = 0` and only climbs when a
coarser level meets the pixel-error budget Ã¢â‚¬â€ so a Ã¢â€°Â¥100 k-triangle mesh selects
**level 0, which contains no clusters at all**. The small-mesh path puts the
full-detail geometry at level 0, so the two paths are inconsistent and the
large-mesh path would render nothing at close range.

*Action for the owning agent:* confirm against the consumer
(`WorldPartition::RenderVisibleCells` / the editor's LPPE draw, which uses
`lppeActiveLevel` from `SelectLevel`). If confirmed, the fix is one line:
`AppendClusters(*mesh, geometry, /*lodLevel*/ 0, ...)` (and drop the dummy
`levels.push_back({})`), or gate `SelectLevel` to never return an empty level.
This is flagged **Medium / unverified** because the render-side consumer is
outside the reviewed dumps.

### 3.3 Determinism hazards found in the review

* `FoliageSystem.cpp` (C18-16) Ã¢â‚¬â€ `random()` in simulation-adjacent code.
* No other `rand()`/`time()`/`std::chrono` use was found in the reviewed
  simulation modules; every generator reviewed uses `DeterministicRng` /
  `HashCombine` / `Hash01` with an explicit seed, and the new suite re-runs every
  generator to prove bit-identical output.
* `docs\AUDIT_v22.md:118` already records the four duplicate
  `DeterministicRng` implementations (`AGMath.h:872-907`, `AI\AIMath.h:142-166`,
  `AtmosphereMath.h:236-256`, `GameplayMath.h:181-205`). Consolidation remains the
  single highest-value determinism hardening item: only `AGMath.h` exposes
  `NextInt`/`NextRange`, which is why C18-03 is latent rather than live today.

---

## 4. What the new suite covers (`v22r_c18_tests.cpp`)

| Section | Assertions |
|---|---|
| `TestBuildingGenerator` | 14 styles Ãƒâ€” 3 seeds: index-bounds, **front-facing winding** (geometric normal vs stored normal for the `(0,2,1)` order the emitter writes), monotonic tier taper, glass Ã¢Å â€  opaque, bit-identical regeneration, debris budget Ã¢â€°Â¤ 512, indestructibility of styles Ã¢â€°Â¥ 4, `Integrity()` decrease, debris finiteness, `LocalToWorld`/`WorldToLocal` round-trip |
| `TestCityRoadGridGenerator` | generated grid is non-empty; `roadMarkings Ã¢â€°Â¤ 16384`; `streetProps Ã¢â€°Â¤ 4096`; lots Ã¢â€°Â¤ 250 000; per-lot footprint Ã¢â€°Â¥ 6 m and `buildingStyleHint < 14`; lane splines reference existing nodes; identical geometry for the same seed; 2-point and non-finite boundaries rejected; `GradeTerrain` rejects non-finite heights and grades a consistent buffer |
| `TestInteriorGenerator` | `floorCount`, room extents inside the footprint, stair count == adjacent floor pairs, one elevator, **door-graph connectivity per floor** (BFS over the room/door graph), mesh index-bounds and finiteness, determinism |
| `TestBridgeGenerator` | non-empty LOD meshes, index-bounds, bounded vertex count, **deck endpoint heights exact at t=0 and t=1**, `camber Ã¢â€°Â¥ 0.35`, bit-identical regeneration, degenerate span repaired to 1 m, parameter clamping (`deckWidth Ã¢â€°Â¤ 30`, `deckThickness Ã¢â€°Â¥ 0.4`, `pylons Ã¢â€°Â¤ 8`) and finiteness under wild input |
| `TestStreetFurniture` | props on valid splines only, finite transforms, scale within the deterministic jitter band, per-spline budget honoured, determinism, degenerate (1-point / <1 m) splines skipped |
| `TestPropLibrary` | non-empty output, finite positions, valid catalog ids, per-spline budget, **dedup actually separates props**, determinism, single-point spline skipped, `GenerateStreetProps Ã¢â€°Â¤ 4096` |
| `TestDistrictTheming` | `ValidateThemingTables` / `ValidateProfiles`, weights sum to 1 for all 8 districts, out-of-range district clamps, case-insensitive `DistrictByName`, invalid sentinel for an unknown name, deterministic `SelectArchetype`, profile lookup/clamping, blend determinism, `ApplyProfileToDistrict` determinism and renormalization, **plus the failing `ProfileByName` sentinel check (C18-01)** |

All checks are pure logic Ã¢â‚¬â€ no D3D12 device, no file I/O beyond temp-free
in-memory data, so the suite can run in any CI step that has a C++20 compiler.

---

## 5. Recommended execution order for the lead

1. **C18-01** (one-line + suite goes green) Ã¢â‚¬â€ highest value / lowest risk.
2. **C18-02** (replace the `assert` with a runtime repair) Ã¢â‚¬â€ protects the
   BuildRelease silhouette invariant.
3. **C18-04 + C18-06** (two `size() >=` guards, tighten the reserve guards) Ã¢â‚¬â€
   cheap hardening of two public file formats.
4. **C18-05** (settings INI try/catch + range validation) Ã¢â‚¬â€ removes a startup
   crash path.
5. **C18-03** (std::array + `static_assert` in `InteriorGenerator`) Ã¢â‚¬â€ removes a
   latent stack overflow.
6. C18-07 Ã¢â‚¬Â¦ C18-13 (one-line/small-logic fixes, all covered by the new suite
   except where noted).
7. Decide Ã‚Â§3.2 (LPPE large-mesh LOD-0) with the render-tech owner; if confirmed,
   fix before the next shader/PCG integration step.
8. Add `v22r_c18_tests` to `CMakeLists.txt` (`BUILD_TESTING`) once it is green,
   so the C18 findings cannot regress; the compile line in Ã‚Â§0 doubles as the
   `target_sources` list.

## 6. Review coverage statement

Read in full: `dump1.txt`, `dump2.txt`, `dump3.txt` (via the `read` tool, no
grep/limit for the dump bodies). Focused file-by-file review: `src\PCG\**`
(`BuildingGenerator`, `CityRoadGridGenerator`, `v22\{Interior,Bridge,StreetFurniture\}`,
`v22b\{CityStyleProfile,DistrictTheming\}`, `v22c\PropLibrary`), the serialization
and security surface (`ProjectSerializer`, `SceneSerializer`, `EngineSettings`,
`OpenWorldProject`, `WaterSimulation`, `LPPE`), plus the tests and docs that
pin those contracts. Remaining files (imgui, ReHuman mesh/animation internals,
shaders, `EditorApp.cpp`, `AudioV22`, `GameplayV22`, `GridNav`) were scanned for
contract violations only, per the round allocation in the tasking; the shader
round and the editor round are covered by `docs\INTEGRATION_v22.md` and
`docs\SHADERS_v22*.md` and were not re-audited here.

*End of REVIEW_v22_c18.md.*

# PCG v22 — Agent C modules: Interior, Bridge, Street Furniture

New deterministic procedural modules (agent C, v22 wave). **No existing file was
modified** — everything lives in `AG3dC++/src/PCG/v22/` plus one standalone test
and this doc.

```
AG3dC++/
├── src/PCG/v22/InteriorGenerator.h/.cpp    building interiors (pure data + optional quad mesh)
├── src/PCG/v22/BridgeGenerator.h/.cpp      overpass / bridge meshes (LOD0 + LOD1)
├── src/PCG/v22/StreetFurniture.h/.cpp      street props along lane splines (instances only)
├── v22pcg_tests.cpp                        standalone assert-style regression test
└── docs/PCG_v22C.md                        this file
```

## Shared conventions

* **Y-up, left-handed, CLOCKWISE front-face winding** — output meshes are ready
  for the D3D12 default rasteriser state (`FrontCounterClockwise = FALSE`,
  `CullMode = BACK`). Every triangle's stored normal equals
  `cross(upVec, rightVec)` of its emission frame and points toward the viewer.
* **48-byte vertices** — `InteriorVertex` / `BridgeVertex` have exactly the
  `BuildingVertex` layout (`pos[3], normal[3], uv[2], color[4]`;
  `static_assert(sizeof == 48)`). `color.a` carries the engine material-slot ID
  (`0` concrete, `2` interior, `4` metal/trim) so materials can be shared.
* **UVs in meters** (u across, v up/along) for fixed-texel tiling.
* **Determinism** — only `ag3d::DeterministicRng`, `HashCombine`, `Hash32`,
  `HashToFloat01` from `src/Core/Math/AGMath.h`. No `<random>`, no system time,
  no renderer/platform includes (AGMath.h is the only engine include).
* **yaw convention** — radians around +Y, forward = `(sin yaw, 0, cos yaw)`
  (matches `CityRoadGridGenerator` dressing data).
* Namespaces: everything is `ag3d::pcg::v22` with module-prefixed types
  (`InteriorRoom`, `BridgeParams`, `StreetProp`, …) — no ODR overlap with the
  legacy `BuildingGenerator` / `CityRoadGridGenerator` types.

## 1. InteriorGenerator

Generates complete interior floor plans from `(footprint, floors, seed)`.

Per floor layout (footprints ≥ 14×9 m; smaller footprints fall back to one
room per floor):

```
[ core: stairwell | elevator shaft ][ corridor band ][ BSP strips ... ]
```

* The corridor runs along X through the middle; the core block sits at its
  west end; the area on both sides is partitioned into strips perpendicular to
  the corridor, so **every strip touches the corridor** — the per-floor door
  graph is a hub and always connected. Optional closet sub-splits (seeded 35 %)
  chain through their parent room.
* Floor typing: basements → `Parking` (+ ramp-width corridor, perimeter shell
  with a vehicle entry gap), ground floor → `Lobby` (with exterior entrance
  door on the -Z facade) + `Shop`s, upper floors → `Office` or `Apartment`
  (`InteriorKind::Office / Residential / MixedUse`).
* Doors record `roomA/roomB` (room graph), centre `(x,y,z)`, width/height,
  `yaw` (faces away from roomA's interior) and wall `axis`
  (0 = wall along X, 1 = wall along Z). Exterior doors have
  `roomB == kInteriorNoRoom` and `exterior == true`.
* One stair flight per adjacent floor pair (`InteriorStairRun`, steps ascend
  ±X, direction alternates per floor) and one elevator shaft spanning all
  floors (`InteriorElevator`).
* Optional mesh (`emitMesh`): finish slabs, per-room walls inset by 6 cm
  (adjacent rooms never share a coplanar face → no z-fighting) with door
  openings + lintels, basement perimeter shells, stair treads/risers.
  Walls emit their interior face only; the building exterior comes from
  `BuildingGenerator`.

```cpp
InteriorParams p;                 // footprintWidth/Depth, floors, parkingLevels,
p.seed = 777;                     // seed, kind, floorHeight, groundFloorHeight,
p.parkingLevels = 1;              // basementHeight, corridorWidth, emitMesh
InteriorLayout l = InteriorGenerator::Generate(p);
// l.rooms / l.doors / l.stairs / l.elevators / l.mesh (+ floorBaseY helpers)
```

Room-count bounds (verified by tests): `7..19` rooms per structured floor,
`5` per parking floor. `InteriorGenerator::FloorBaseY/FloorHeight` mirror the
engine convention (floor 0 at y=0 with the tall ground height; basements
negative).

## 2. BridgeGenerator

Grade-separated overpass/bridge between two road endpoints, world-space.

* Deck centreline height: `y(t) = lerp(y0, y1, t) + camber·4t(1−t)` —
  **endpoint heights are reproduced exactly** (t=0/1) and the midspan is lifted
  to `clearance` when the endpoints sit too low (`camber` ≥
  `max(0.35, clearance − ½(y0+y1))`, small seeded jitter above the minimum).
* One station list per LOD: `[ start-ramp | main span | end-ramp ]` sharing
  vertices through the index buffer → watertight deck (top 2 strips, bottom,
  side skirts). Approach ramps descend linearly to grade 0 at `maxGrade`
  (length capped at 80 m; skipped below 0.55 m endpoint height).
* Parapet railings (outer/inner faces + top cap) on both edges; LOD0 adds
  proud posting quads every ~4 m of arc.
* Substructure: `BeamGirder` → column pairs + cap beams every ~30 m
  (`pylons` param overrides); `CableStayed` → tapered masts at t=0.3/0.7
  (single central mast under 40 m), pier boxes and 16 fan cables.
* `LOD1` = half deck segments, no railing posts (≈4.5× cheaper).

```cpp
BridgeParams p;                   // start[3], end[3], startYaw/endYaw, deckWidth,
p.style = BridgeStyle::CableStayed;  // clearance, deckThickness, seed, style,
BridgeResult r = BridgeGenerator::Generate(p);  // pylons, railings, ramps, maxGrade
r.lod[0] / r.lod[1];              // meshes
r.SampleCenterline(t, out);       // exact main-span centreline point
```

Measured budget: 80 m beam overpass ≈ 1.7k tris (LOD0) / 0.8k (LOD1);
300 m cable-stayed span ≈ 2.9k / 1.3k.

## 3. StreetFurniture

Deterministic prop instances along lane splines (no meshes — transform data
for the renderer's prop instancing).

* Lampposts every `lamppostSpacing` m alternating road sides; benches every
  `benchSpacing` m on one side per spline (spline-index parity) with a trash
  bin 2.4 m past each bench; hydrants every `hydrantSpacing` m on the opposite
  side; traffic lights only at spline ends flagged
  `startAtIntersection/endAtIntersection`, offset 4 m inside the span, facing
  oncoming traffic.
* Clearance rules: props sit at `roadWidth/2 + sidewalkOffset` laterally;
  non-traffic-light props skip the `intersectionClearance` zones at flagged
  ends; props near interior polyline kinks are skipped by a
  `lateral + 1 m` visibility margin (keeps the distance-to-spline guarantee
  true at corners).
* Per-prop `arcLength` + `splineIndex` make spacing/clearance checks and AI
  consumption trivial.

```cpp
LaneSpline s;                     // points (x,y,z), roadWidth, intersection flags
s.points = {{0,0,0}, {120,0,0}};
s.endAtIntersection = true;
auto props = StreetFurnitureGenerator::Generate({s}, params);
```

## Tests — `v22pcg_tests.cpp`

Plain `main()` + `Require()` in the `BuildingGenerator_tests.cpp` style.
Standalone build & run (MSVC 2022, x64):

```bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /nologo /std:c++20 /EHsc /O2 /W3 ^
   /I AG3dC++ /I AG3dC++\src ^
   AG3dC++\v22pcg_tests.cpp ^
   AG3dC++\src\PCG\v22\InteriorGenerator.cpp ^
   AG3dC++\src\PCG\v22\BridgeGenerator.cpp ^
   AG3dC++\src\PCG\v22\StreetFurniture.cpp ^
   /Fe:v22pcg_tests.exe
v22pcg_tests.exe            ->  "v22pcg_tests: all assertions passed"
```

Covered: determinism (same seed twice → identical FNV-1a hash of the full
output incl. mesh floats) and seed divergence for all three modules; interior
room-count bounds; per-floor AABB non-overlap; footprint containment; door
graph BFS connectivity per floor; stair/elevator counts; bridge endpoint
height continuity + clearance + ramp-to-grade + LOD budgets; prop spacing
(whole-multiple tolerance), clearance band, intersection exclusion, traffic
light placement; CW front-face winding of every triangle (eye-projection
method from `BuildingGenerator_tests.cpp`); finite transforms everywhere;
48-byte vertex layout; degenerate inputs (zero-length splines, degenerate
span, empty input). Sweeps: 3 interior kinds × floors {1,4} × parking {0,1},
plus a 12-floor/2-basement stress and a 300 m cable-stayed stress.

Latest run: **all assertions passed** (MSVC 19.4x /std:c++20 /O2).

## Integration checklist (lead wiring)

1. **CMake**: add the three `.cpp` files to the PCG/test targets; include dirs
   `AG3dC++/` and `AG3dC++/src/` (headers use `src/Core/Math/AGMath.h`
   root-relative, cpps use `PCG/v22/...` like `BuildingGenerator.cpp`).
   Optionally add `v22pcg_tests.cpp` as a new test executable — it is
   standalone (no engine links).
2. **No existing file was touched**: `BuildingGenerator.*`,
   `CityRoadGridGenerator.*`, `src/World`, `CMakeLists.txt` are unmodified.
3. **Building ↔ Interior**: `InteriorParams.footprintWidth/Depth` should match
   the building's ground `Tier` extents; interior coords are building-local
   (origin = footprint centre at street level), floor 0 base y = 0, ground
   floor height 4.2 m default — matches `kGroundFloorHeight` conventions.
   Meshes slot directly next to `GetMesh()` buffers (same 48-byte vertex).
4. **Roads ↔ Bridge**: feed two `CityRoadSegment` endpoints (world XZ + height
   offsets) as `start/end`, road heading as `startYaw/endYaw`, segment width +
   shoulders as `deckWidth`. Deck top equals the endpoint heights exactly, so
   approach roads connect without seams.
5. **Roads ↔ StreetFurniture**: feed `RoadGraph`/`TrafficLaneSpline` polylines
   as `LaneSpline.points` (world XZ, y = road surface), set the intersection
   flags from the graph's node adjacency, take `roadWidth` from the segment.
   `StreetProp` instances are intent-compatible with `CityStreetProp`
   (position + yaw + type) but are a separate type on purpose.
6. **Materials**: `color.a` slots follow the engine IDs (0 concrete, 2 interior,
   4 metal/trim). Interior wall tints vary per room type; bridge railing
   hardware and cables use slot 4.
7. **Determinism**: identical `(params, seed)` produce bit-identical output on
   the same binary (verified); regenerated layouts are safe to cache per
   building/bridge/spline.

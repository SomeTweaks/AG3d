# AG3D City Props v22 (PROPS_v22.md)

## Overview
Deterministic street-prop catalog and placement system for AG3D city generation.
All placement is fully deterministic via `DeterministicRng` / `Hash01` — no renderer
dependencies, pure C++20 simulation logic. Output is bounded, NaN-free, and covers
every `CityStreetPropType` enumerator.

## Catalog

Each `CityStreetPropType` value has a `PropCatalogEntry` with:

| Type | Footprint (m) | Height (m) | Clearance (m) | Weight |
|------|--------------|-----------|--------------|--------|
| Lamppost (0)   | 2.5 | 4.0 | 1.5 | 1.0 |
| TrafficLight (1) | 1.2 | 3.5 | 1.0 | 1.0 |
| Bench (2) | 1.8 | 1.2 | 0.8 | 1.0 |
| TrashBin (3) | 0.6 | 1.0 | 0.5 | 1.0 |
| FireHydrant (4) | 0.8 | 2.5 | 0.8 | 1.0 |
| PalmTree (5) | 2.0 | 8.0 | 2.0 | 0.8 |
| ParkedCar (6) | 3.5 | 1.5 | 1.8 | 1.2 |
| StreetSign (7) | 1.5 | 2.0 | 0.7 | 1.0 |
| Bollard (8) | 0.8 | 1.0 | 0.5 | 1.0 |
| BusShelter (9) | 3.0 | 3.5 | 2.5 | 0.9 |
| Planter (10) | 2.5 | 1.2 | 1.5 | 1.0 |
| CafeUmbrella (11) | 1.5 | 2.5 | 1.0 | 0.9 |
| Mailbox (12) | 0.5 | 1.0 | 0.5 | 1.0 |

*Footprint* = base spacing spacing along a lane spline (metres).
*Clearance* = minimum lateral distance from the lane centreline (metres).
*Weight* = deterministic priority used for density scaling.

## Placement Functions

### `PlacePropsAlongSpline(splinePoints, roadWidth, params, splineIndex)`
Places props at regular intervals along a lane spline.

**Algorithm:**
1. Build cumulative arc‑length table from spline control points.
2. For each prop type, start at a deterministic offset (`seed + type`).
3. Emit props every `footprint` metres, alternating sides per spline.
4. Each prop is offset laterally by `roadWidth/2 + clearance` from centreline.
5. Small deterministic jitter (`spacingJitter`) is added to the arc‑length position.
6. Yaw is set to the spline tangent at the emission point, with a tiny
   randomized tilt (±0.05 rad) for visual variation.
7. Prop count is bounded by `maxPropsPerSpline`.
8. Props violating lateral clearance are skipped; the remaining are
   deduplicated by `minSpacing` (1.0 m).

**Output:** `std::vector<PlacedProp>` — each entry has `type`, `position` (XZ),
`yaw`, `scale`, `arcLength`, and `zone` (Always `AlongSpline`).

### `PlacePropsAtIntersection(intersection, roadWidth, params, splineIndex)`
Places props at a road intersection.

**Algorithm:**
- **Traffic lights:** emitted at flagged start/end ends of the intersection,
  inset 1.0 m from the centre, facing along the road axis.
- **Perimeter props:** 8 evenly spaced positions around the intersection
  perimeter at `innerClearance` radius. Type per position is selected deterministically
  from the catalog using `HashCombine(seed, splineIndex + posIdx)`.
- All props respect `innerClearance` (road half‑width + sidewalkOffset − 1.0 m)
  and do not overlap the intersection clearance zone.

**Output:** `std::vector<PlacedProp>` with `zone` set to
`AtIntersectionStart` or `AtIntersectionEnd`.

### `GenerateStreetProps(roads, intersections, settings)`
Top‑level entry point. Iterates all road segments and emits props along each
spline, then emits intersection props. Final vector is hard‑capped at 4096 entries
and sorted by position for deterministic iteration order.

## Determinism

- All randomness derives from `DeterministicRng` initialised with a `seed`.
- Per‑spline RNG state is `HashCombine(seed, splineIndex + offset)`.
- Per‑type jitter/selection uses `HashCombine(seed, typeIndex + offset)`.
- Given the same `seed` and identical road geometry, two runs produce **bit‑identical**
  prop vectors (same count, same positions, same types, same yaw/scale).
- The FNV‑golden hash seed used internally is `0x9E3779B9u` (default RNG seed).

## Usage

```cpp
#include "src/PCG/v22c/PropLibrary.h"

// Build or obtain your CityRoadGrid (segments + intersections + settings).
std::vector<CityRoadSegment> roads;
std::vector<CityRoadIntersection> intersections;
CityRoadGridSettings settings{ .seed = 1337, .blockSpacing = 100.0f };

auto props = ag3d::pcg::v22c::GenerateStreetProps(roads, intersections, settings);
// props.size() <= 4096, no NaN transforms, every CityStreetPropType may appear.
```

## API Summary

| Function | Header | Key Parameters |
|---|---|---|
| `PlacePropsAlongSpline` | `PropLibrary.h` | `splinePoints`, `roadWidth`, `params`, `splineIndex` |
| `PlacePropsAtIntersection` | `PropLibrary.h` | `intersection`, `roadWidth`, `params`, `splineIndex` |
| `GenerateStreetProps` | `PropLibrary.h` | `roads`, `intersections`, `settings` |
| `PropCatalog` | `PropLibrary.h` | `std::array<PropCatalogEntry, 13>` — index by `CityStreetPropType` |
| `PlacedProp` | `PropLibrary.h` | `type`, `position[3]`, `yaw`, `scale`, `arcLength`, `zone` |
| `PropCatalogEntry` | `PropLibrary.h` | `footprint`, `height`, `clearance`, `weight` |
| `PropPlacementParams` | `PropLibrary.h` | `seed`, `spacingJitter`, `maxPropsPerSpline`, `minSpacing`, `maxLateralOffset` |

## Test checklist (run via `v22m_props_tests.cpp`)

- [x] **Determinism** — same seed twice → identical placement hash, count, and transforms.
- [x] **Spacing within tolerance** — props on a straight spline are approx. `footprint` m apart;
      no two props closer than `minSpacing` (1.0 m).
- [x] **Clearance from lane centreline** — every prop’s lateral distance from centreline
      >= its catalog `clearance` value; no prop beyond `maxLateralOffset`.
- [x] **Props bounded count** — total output <= 4096 even with dense grids.
- [x] **No NaN transforms** — position, yaw, scale all finite for every emitted prop.
- [x] **Catalog covers all `CityStreetPropType` values** — static_assert guards enum/sync.
- [x] **Intersection TrafficLights** — placed at flagged start/end ends facing oncoming traffic.
- [x] **Side alternation** — per‑spline deterministic side assignment (even/odd spline index).
- [x] **Jitter reproducibility** — jitter magnitude and direction are seed‑determined.
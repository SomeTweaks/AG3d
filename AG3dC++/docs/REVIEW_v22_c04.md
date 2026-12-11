# PCG Round 4 (c04) Audit Report

## Contracts under test
- Y-up, left-handed, clockwise front-face winding
- 48-byte BuildingVertex / BridgeVertex / InteriorVertex
- Monotonic tier taper (each upper tier inside the tier below)
- Bit-determinism (same seed => identical output)
- Degenerate inputs must not produce NaN/Inf geometry or crash

## Known Issues (flip to Require() once fixed)
### C04-01: AddIntersectionDetail emits markings at grid origin instead of at intersections
- **File**: src/PCG/CityRoadGridGenerator.cpp function AddIntersectionDetail, lines ~582-625, ~639-721
- **Problem**: Corner local positions are absolute grid coordinates (lines 593-598), then converted to world space via ToWorld(cornerLocal, ...) without adding the intersection's local offset (local = {uLine.position, vLine.position}). All markings end up at the world origin.
- **Fix**: Compute corners relative to the intersection: ToWorld({cornerLocal.x + local.x, cornerLocal.z + local.z}, origin, axisU, axisV) or equivalently add local in local space before converting.

### C04-02: Lane dividers land on the road centreline instead of between lanes
- **Problem**: Lateral computation lateral = -halfWidth + lane * laneWidth * 2.0f places the first divider (lane=1) at lateral = -halfWidth + laneWidth*2 = -road.width/4 + road.width/2 = road.width/4 from center, which coincides with the centreline when there are 2 forward lanes. The formula places dividers at the centreline rather than between lanes.
- **Fix**: Offset dividers between lanes: lateral = -halfWidth + (lane - 0.5f) * laneWidth * 2.0f so the first divider is at -halfWidth + 0.5*laneWidth*2 = -road.width/4 + road.width/4 = 0 offset from edge, i.e., between centre and edge.

### C04-03: Traffic lights and turn arrows use the WRONG axis width, embedded in carriageway
- **Problem**: centerOffset for each approach uses ap.centerOffset = Scale(axisUDirection, -(uHalf + uSidewalk + 1.5f)) (or V variant), which offsets position longitudinally along the travel direction. Turn arrows should be positioned at the stop line laterally (perpendicular to direction), not displaced forward/backward along the road, causing them to be embedded in the carriageway.
- **Fix**: Change centerOffset to be lateral (along the right vector) using Scale(ap.right, uHalf + uSidewalk + 1.5f) instead of longitudinal offset along axisUDirection. The laneOffset shift already handles per-lane lateral positioning.

### C04-04: PropLibrary: props with s < arc[1] extrapolated off the polyline
- **Problem**: Binary search starts with lo=1, hi=n-1. If s < arc[1], the condition arc[mid] <= s is always false, hi decreases to 1, loop exits with lo=1. Then t = (s - arc[1]) / segLen becomes negative, placing the prop via extrapolation backwards past the start of the first segment.
- **Fix**: Clamp t to [0.0f, 1.0f] after computation, or add an early return: if (s <= arc[1]) { outPos = points.front(); ... }.

### C04-05: PropLibrary: maxLateralOffset not honoured
- **Problem**: float lateralMag = max(cat.clearance, min(latClearance, params.maxLateralOffset)). The max with cat.clearance forces lateralMag >= cat.clearance, which overrides params.maxLateralOffset when the user-specified maximum is smaller than the catalog's minimum clearance. The user's maxLateralOffset setting is effectively ignored.
- **Fix**: Remove the max with cat.clearance: float lateralMag = min(latClearance, params.maxLateralOffset); and enforce cat.clearance as a post-hoc clamp or separate min-check if needed.

### C04-06: PropLibrary: SideForType ignores the spline index
- **Problem**: static int SideForType(uint32_t seed, size_t typeIdx) only hashes seed and typeIdx. Called at line 147 as SideForType(params.seed, t) without splineIndex, so the same side is always chosen for the same prop type regardless of which spline it is on.
- **Fix**: Include spline index in the hash: static int SideForType(uint32_t seed, size_t typeIdx, size_t splineIndex) { uint32_t h = HashCombine(HashCombine(seed, typeIdx), splineIndex); ... }.

### C04-07: ApplyProfileToDistrict discards base theme's densities, overwrites with profile'
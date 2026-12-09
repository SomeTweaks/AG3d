// AG3D v22 Audio Audit Report

## File Reviewed: F:\AG3D\AG3dC++\v22c_audio_tests.cpp

### Overview
This is the audio V22 deterministic test suite, covering the procedural audio core (AudioV22.h/.cpp). Tests verify deterministic golden output, filter stability, envelope monotonicity, occlusion effects, harmonic stack stability, gunshot component determinism, block-size invariants, and NaN/inf prevention after many blocks.

### Findings: Correctness & Logic
- TestOscillatorDeterministic: Two oscillators with identical tuning are compared sample-by-sample. The test correctly checks that NextSample() produces bit-identical output across instantiations. This is appropriate for a deterministic audio engine.
- TestAdsrAttackMonotonic: Verifies that during the attack stage, the envelope level is non-decreasing (within epsilon). Also checks that the stage transitions to Decay or Sustain after attack completes. The epsilon of 1.0e-5f is reasonable for float comparisons.
- TestBiquadFilterStability: Tests low-pass and high-pass/filter frequency extremes (10Hz and 20kHz) to ensure output remains finite. This is good coverage for filter stability edge cases.
- TestOcclusionReducesRms: Compares RMS energy with occlusion=0 (open) vs occlusion=1 (fully occluded). The check rmsOccluded <= rmsOpen + 1.0e-3f correctly expects occlusion to reduce or maintain energy. However, the epsilon should perhaps be tighter since we expect occlusion to strictly reduce energy.
- TestHarmonicStackStability: Basic finiteness check on harmonic stack output. Limited scope but appropriate as a smoke test.
- TestGunshotComponentDeterminism: Verifies that individual gunshot components (bandpass filter, lowpass filter, oscillator, envelope) produce finite samples. Note: the test uses bandFilter.Process(0.0f) with argument 0.0f - should verify this is the correct input semantics.
- TestBlockSizeInvariants: Tests Step() with 256, 512, and 1024 block sizes. Correctly expects finite output even when voices are inactive (output should be silence/zero). This is important for API robustness.
- TestNoNaNInfManyBlocks: Runs 100 blocks and checks for NaN/inf. Also verifies that activeVoices remains 0 and framesRendered counter works. Good stress test for long-running engine usage.

### Findings: Edge Cases & OOB
- All container accesses use bounds-checked iteration (i < size()).
- No obvious out-of-bounds access patterns.
- kBlockSamples used but not defined in this file - must be defined elsewhere (likely in AudioV22.h or a shared header). Need to verify this constant exists.
- The bandFilter.Process(0.0f) call in TestGunshotComponentDeterminism uses 0.0f as input - should verify this is the correct input semantics (possibly the test is just checking stability, not actual gunshot rendering).

### Findings: Determinism
- Multiple deterministic tests (oscillator golden output, ADSR monotonic, block size invariants).
- Uses fixed seeds (0xDEAD10DEu, 0xCAFEBABEu) for reproducibility.
- FNV-1a hash helper included but not apparently used in this file - may be used in other test files or removed.

### Findings: Contracts & Compliance
- Y-up LH CW: Not applicable (audio code).
- 48-byte BuildingVertex: Not applicable.
- Tier taper: Not applicable.
- The audio code is self-contained and doesn't conflict with the engine's graphics/contracts requirements.

### Potential Issues
1. kBlockSamples undefined in this file: Must verify this constant is properly defined in a header included by this test. If missing, the tests would fail to compile.
2. bandFilter.Process(0.0f) semantics: The test comment says 'we'll just test the filter' but passes 0.0f as input. Should verify this is the correct input or if the test should use a proper input signal.
3. Occlusion test epsilon: The + 1.0e-3f margin in rmsOccluded <= rmsOpen + 1.0e-3f seems loose. If occlusion truly reduces energy, this should pass, but the loose epsilon might mask a bug where occlusion actually increases energy.

### Summary
The audio test suite provides good coverage for the V22 audio core's determinism, stability, and edge cases. The tests are well-structured and follow the engine's testing conventions (Check/Near pattern, g_failures counter, main() returning failure count).
\# AG3D v22 Audit Report - OpenWorldProject.cpp

## File Reviewed: F:\AG3D\AG3dC++\OpenWorldProject.cpp

### Overview
This file provides project serialization (Save/Load) for the OpenWorld project format. It validates project data, writes/reads a structured text format with version-aware parsing, and ensures data integrity across file rounds.

### Findings: Correctness & Logic
- **IsValid function**: Validates project data including camera parameters (pitch clamped to [-1.5, 1.5] radians, moveSpeed > 0, lookSensitivity > 0), terrain grid cells (1-1024), and terrain cell size (> 0). The validation logic is correct and comprehensive.
- **SaveOpenWorldProject**: Validates project data before writing, checks various bounds (placedModels > 100000, foliageInstances > 10000, waterSources > 4096, terrainVertices > 1025*1025). Writes project file in a structured text format with version header 'AG3D_WORLD 8'. The version-dependent writing strategy ensures backward compatibility.
- **LoadOpenWorldProject**: Reads project file with version-aware parsing. Validates magic number 'AG3D_WORLD' and version (1-8). Calls IsValid() after loading. Checks for trailing data after EOF using ile >> std::ws and ile.eof(). The version-dependent field parsing is well-done, with clear guards (ersion >= 2, >= 3, etc.) for new features.
- **Data validation**: All float values checked with std::isfinite(), all range checks are appropriate and prevent invalid data from being stored or loaded.

### Findings: Edge Cases & OOB
- File I/O operations check for success after opening/closing (if (!file), if (!file.flush() etc.).
- Vector sizes checked against maximums before iteration, preventing out-of-bounds access during deserialization.
- Version guards (ersion >= 2, >= 3, ..., >= 8) ensure backward compatibility - older file formats still load correctly without requiring all new fields.
- Trailing data check after ile >> std::ws and ile.eof() prevents reading past end of file or picking up garbage data.
- All float values verified with std::isfinite() before use in both save and load paths.

### Findings: Determinism
- Not directly relevant (file I/O serialization), but the versioned format ensures reproducible load/save across engine versions.
- The fixed format version (8) and clear upgrade path (v1 through v8) supports long-term data stability.

### Findings: Contracts & Compliance
- **Y-up LH CW**: Camera pitch clamping (-1.5 to 1.5 radians ≈ -86° to +86°) respects the left-handed coordinate system's elevation limits and prevents camera flipping.
- **48-byte BuildingVertex**: Not applicable.
- **Tier taper**: Not applicable.

### Potential Issues
1. **Version dependency complexity**: The extensive version guards (>=1, >=3, >=4, >=5, >=6, >=7, >=8) make the code complex and harder to maintain. There's a risk of missing a version case if new fields are added without updating all guards consistently.
2. **std::numeric_limits<float>::max_digits10 used for output precision**: This is good for round-trip fidelity, but should be verified that the load side can parse this many digits correctly without lossage.
3. **Water source size validation**: The check order !std::isfinite(source.size.x) || source.size.x <= 0.0f correctly handles NaN (isfinite returns false) and negative/zero sizes, but the short-circuit evaluation means NaN triggers isfinite check first.
4. **Terrain vertex count with hasTerrain=false**: The check correctly forces terrainVertexCount to be 0 when hasTerrain is false, but the reverse check (hasTerrain true but vertex count mismatched) is also properly validated.

### Summary
The OpenWorldProject.cpp provides solid project serialization/deserialization with good validation, version-aware parsing, and proper error handling. The code is well-structured and follows the engine's conventions. The versioned format (v1-v8) provides backward compatibility while supporting incremental feature addition.
# AG3D v22 Audit Report - v22m_props_tests.cpp\n\n## File Reviewed: F:\AG3D\AG3dC++\v22m_props_tests.cpp\n\n### Overview\nThis file provides the V22 prop library test suite, covering deterministic street prop placement, spacing, clearance from lane centrelines, count bounds, catalog coverage, and intersection light placement.\n\n### Findings: Correctness & Logic\n- TestDeterminism: Verifies that running GenerateStreetProps twice with the same seed and same roads/intersections produces the same number of props and identical prop data (position, yaw, type, scale). The PropsEqual helper compares position (x,z), yaw, scale, and type. This is a good determinism test consistent with the engine determinism guidelines.\n- TestSpacingTolerance: Places props along a straight spline and checks that no two props are closer than 1.0m (using squared distance comparison with epsilon). Also checks for NaN positions. The spacing check distSq < 1.0f * 1.0f - 1e-4f applies the epsilon to squared distance rather than actual distance, which is slightly loose but functional - props at exactly 1.0m distance pass the check.\n- TestClearance: Places props along a spline with maxLateralOffset = 5.0f and checks that props respect catalog clearance values and do not exceed maxLateralOffset. Accesses PropCatalog[static_cast<std::size_t>(p.type)] - this requires the catalog to be properly initialized and sized for all 13 prop types.\n- TestBoundedCount: Generates a dense city grid (8x8 streets crossing in both directions = 128 segments) and verifies prop count does not exceed 4096. This is a good stress test for the bounds.\n- TestCatalogCoverage: Simply accesses PropCatalog[i] for i=0..12 (13 prop types), relying on a static_assert in the header to guarantee the catalog size matches the enum. This is effectively a compile-time check also verified at runtime.\n- TestIntersectionLights: Creates a single intersection and checks that GenerateStreetProps places TrafficLight props near the intersection centre (within 5.0f of x=50.0f). Expects at least 2 traffic lights.\n\n### Findings: Edge Cases & OOB\n- PropCatalog[static_cast<std::size_t>(p.type)] out-of-bounds risk: In TestClearance and TestIntersectionLights, the code accesses PropCatalog at index p.type. If CityStreetPropType enum has 13 values (0-12), and PropCatalog has exactly 13 entries, this is safe. But if there is a mismatch, this is an OOB read. The TestCatalogCoverage only checks that we can access all 13 indices, but does not validate the catalog was properly initialized.\n- TestSpacingTolerance spacing check: The check distSq < 1.0f * 1.0f - 1e-4f means props closer than sqrt(1.0 - 0.0001) approx 0.99995m are flagged as too close. The intent seems to be no closer than 1.0m, but the epsilon is applied to the squared distance, not the actual distance. This is slightly loose but probably acceptable.\n- TestIntersectionLights light count: Expects lightCount >= 2 but the test only places one intersection with one segment. The placement logic might place lights at both ends of the segment or at the intersection itself. The 5.0f tolerance might or might not capture enough lights depending on the placement algorithm.\n- Catalog access without initialization check: const auto& entry = ag3d::pcg::v22c::PropCatalog[i] in TestCatalogCoverage accesses the catalog without checking if it is properly initialized. If the catalog is empty/default-constructed, this could reference invalid data.\n\n### Findings: Determinism\n- Multiple deterministic tests (same seed -> same props).\n- Uses fixed seeds (42, 123, 456, 777, 888).\n- The determinism relies on the PCG system being seed-driven, which is consistent with the engine determinism guidelines.\n\n### Findings: Contracts & Compliance\n- Y-up LH CW: Not directly applicable (PCG placement code).\n- 48-byte BuildingVertex: Not applicable.\n- Tier taper: Not applicable.\n\n### Summary\nThe prop library tests provide good coverage for determinism, spacing, clearance, count bounds, and catalog coverage. The tests are well-structured and follow the engine testing conventions. Some edge case risks exist around PropCatalog access bounds and the spacing check epsilon, but these are likely within acceptable tolerances for a v22 feature.### Findings: WheelSlicer.cpp\n\n## File Reviewed: F:\AG3D\AG3dC++\src\Editor\Tools\WheelSlicer.cpp\n\n### Overview\nThis file provides vehicle mesh slicing by cylindrical wheel volumes, essential for the vehicle pipeline. It classifies mesh vertices against 4 cylinders (wheels) and partitions the mesh into wheel and chassis components.\n\n### Findings: Correctness & Logic\n- ClassifyPointCylinder: Classifies a point as inside (1), on surface (0), or outside (-1) a cylinder slice. The function translates the point into cylinder local space, finds the closest point on the cylinder axis, and checks radial distance. The classification uses std::abs(radial_len - r) < 1.0e-4f for on-surface detection - this epsilon is reasonable for floating-point comparison.\n- SliceTriangleCylinder: Slices a triangle against a cylinder. Logic: all 3 inside = keep whole triangle, 0 inside = return empty, 1 or 2 inside = compute edge intersections. The intersection computation uses t = 0.5f (midpoint) as an approximation, with a comment acknowledging that a proper quadratic solver would be better. This is a known accuracy limitation.\n- SliceVehicleByCylinders: Main function slicing a vehicle mesh by 4 cylinders (wheels). Two-pass approach: first pass classifies each vertex against all 4 cylinders (first matching wheel wins), second pass collects vertices per wheel, computes pivot (average position) and radius (max distance from pivot), and collects same-wheel triangles. Chassis triangles are those where no vertex is inside any cylinder. Suspension attachment points are computed as the centre of the lowest vertices of each wheel.\n\n### Findings: Edge Cases & OOB\n- Index validation: if (i0 >= vertex_count || i1 >= vertex_count || i2 >= vertex_count) checks are present in multiple places, preventing OOB access to mesh_vertices and mesh_indices.\n- std::numeric_limits<uint32_t>::max() used as sentinel for the chassis index map, checked before use - good pattern.\n- vertex_wheel vector initialized to -1 (chassis), comparisons with >= 0 and < 0 are consistent throughout.\n- No division by zero: pivot computation has check if (wheel_vert_indices.empty()) continue; before dividing.\n- The t = 0.5f midpoint intersection approximation is the most significant known limitation. The comment explicitly says Better: use the actual intersection formula. This could lead to incorrect wheel/chassis boundaries, especially for triangles at grazing angles or far from the cylinder axis.\n- The first-pass vertex classification logic (lines 173-200) is confusing and potentially buggy with nested if/break statements that dont properly classify all vertices for all cylinders. The simplified second pass (lines 222-230) that follows seems more robust, but the transition is confusing.\n- Chassis vertex deduplication using 1.0e-4f distance threshold may not scale well for all vehicle sizes - too small for large vehicles, too large for small ones.\n- Wheel radius computation: two-pass approach (first running max during pivot accumulation, then recomputed from scratch) may give slightly different results due to pivot changing between passes.\n- Assumption of Y-up in suspension attachment point: p.y < min_y assumes Y-up, consistent with engine convention but could be incorrect for meshes using different coordinate conventions.\n\n### Findings: Determinism\n- Not directly relevant (editor tooling code). Classification functions are pure functions of input positions and cylinder parameters.\n- Uses no randomness or time-based functions.\n\n### Findings: Contracts & Compliance\n- Y-up LH CW: Code assumes Y-up (axis_norm = {0.0f, 1.0f, 0.0f} default up, finding lowest y for suspension points). Consistent with engine Y-up convention.\n- 48-byte BuildingVertex: Not applicable.\n- Tier taper: Not applicable.\n\n### Summary\nThe WheelSlicer.cpp provides vehicle mesh slicing by cylindrical wheel volumes, essential for the vehicle pipeline. The core classification logic is sound, but several approximations and potential bugs exist: the t = 0.5f midpoint intersection approximation is the most significant known limitation, the first-pass vertex classification logic is confusing and potentially buggy, chassis vertex deduplication using a fixed distance threshold may not scale well, and the code would benefit from implementing the proper quadratic intersection formula and simplifying the vertex assignment logic.### Findings: CameraEffects.h\n### Overview\nThis header file provides the camera shake and collision pull-in system definitions. It defines tuning structs, collision interfaces, camera transform state, and the main CameraEffects class for applying shake and collision resolution.\n\n### Findings: Correctness & Logic\n- CameraShakeTuning: Tuning parameters for camera shake. traumaDecayPerSecond = 0.9f (90% decay per second), frequency = 12.0f (Hz), position/rotation amplitudes, and noiseSeed = 0x51ED270Bu for deterministic noise. The fixed seed supports deterministic shake generation.\n- CameraCollisionTuning: Collision probe tuning. probePadding = 0.35f, minimumDistance = 0.6f, pullInRate = 22.0f, recoverRate = 4.0f, enabled = true. These values seem reasonable for a camera pull-in system.\n- CameraEffectsTuning: Combined tuning struct combining shake and collision parameters.\n- CameraRayHit: Result structure with hit flag, distance, point, and normal. The normal defaults to (0,0,1) for horizontal surfaces when no hit is registered.\n- ICameraCollisionProvider: Pure virtual interface for collision dependency inversion. Raycast(origin, direction, maxDistance) -> CameraRayHit. This is a clean design that isolates platform-specific collision logic.\n- AabbCollisionProvider: Concrete implementation using std::vector<CameraAabb> and std::vector<CameraSphere>. Has AddBox, AddBoxMinMax, AddSphere methods and Raycast override. The vector members can be modified via the Add* methods.\n- CameraTransform: POD-like struct with position (default {0,0,-5}), forward {0,0,1}, right {1,0,0}, up {0,1,0}, pivot, Euler angles (yaw/pitch/roll), fovDegrees {60}, nearClip {0.1}, farClip {1000}. Defaults are reasonable for a gameplay camera.\n- CameraEffects class: m_trauma decays at traumaDecayPerSecond per second, m_seed fixed for deterministic noise, m_noise (PerlinNoise) for shake generation, m_elapsed for timing, m_collisionDistance for collision tracking, m_hasCollisionSample to ensure single collision sample per frame.\n- EvaluateShake: Private method generating shake offsets given time and channel offsets. Details in .cpp file.\n### Findings: Edge Cases & OOB\n- No explicit OOB risks in the header: all data structures have sensible defaults and no unbounded containers without size checks.\n- PerlinNoise determinism: m_noise member determinism depends on the PerlinNoise implementation. If it uses random numbers or time-based functions, shake wont be deterministic. The seed member suggests intent for determinism, but the .cpp implementation needs verification.\n- Trauma decay model: traumaDecayPerSecond = 0.9f is a per-second decay rate. The per-frame decay model in .cpp needs to handle the math correctly - using pow(0.9f, deltaSeconds) or similar. If using linear decay (1.0f - 0.9f * deltaSeconds), this could become negative for deltaSeconds > 1/0.9 approx 1.11s.\n- m_hasCollisionSample flag: ensures collision is sampled once per frame, but semantics of per frame vs per Apply call need to be clear. Multiple Apply calls per frame might not re-sample collision.\n- Default CameraTransform farClip = 1000.0f might be too small for some scenes, but is a reasonable default.\n- minimumDistance = 0.6f in collision tuning prevents camera from getting closer than 0.6 units, which could be too restrictive for some configurations.\n- CameraRayHit normal defaults to {0,0,1} assuming horizontal surface. If the actual hit surface has a different orientation, the normal would need to be updated by the .cpp implementation.\n### Findings: Determinism\n- Fixed seed (0x51ED270Bu) supports deterministic noise generation, depending on PerlinNoise implementation.\n- Trauma decay is time-based; determinism depends on fixed time steps and correct per-frame decay computation.\n- Collision system is interface-based; determinism depends on the implementing provider.\n- No randomness or time-dependent functions in the header itself.\n### Findings: Contracts & Compliance\n- Y-up LH CW: Consistent with engine Y-up convention. CameraTransform up={0,1,0}, shake amplitudes for pitch/yaw/roll, collision AABBs/spheres in Y-up space.\n- 48-byte BuildingVertex: Not applicable.\n- Tier taper: Not applicable.\n### Summary\nCameraEffects.h provides well-designed data structures and an interface-based collision system for camera shake and pull-in. The header has no obvious bugs or OOB risks. Key determinism dependencies exist in the .cpp implementation: PerlinNoise behavior, trauma decay model, and collision resolution logic. The interface-based design (ICameraCollisionProvider) is a clean pattern that isolates platform-specific code.\n### Findings: InteractiveWorldMap.cpp

### Overview
This file provides interactive world map functionality for managing map icons. It includes add/remove/find/get operations, interior preset generation, and binary save/load of icon data.

### Findings: Correctness and Logic
- AddIcon: Checks if an icon with the same id already exists before adding. If duplicate id found, returns early without adding. Then pushes the new icon to the end of m_icons. Prevents duplicate icons based on id.
- RemoveIcon: Uses erase-remove idiom with lambda comparing icon ids. Erases all icons with the matching id (not just the first one). The singular function name suggests removing one, but implementation removes all matching.
- GetIcons: Returns const reference to m_icons. Safe since it is const.
- FindIcon: Returns pointer to icon with matching id, or nullptr if not found. Classic search pattern.
- ApplyPreset: Generates an InteriorZone from a preset type. Switch statement with 6 preset types (Shop, Warehouse, Garage, Office, Safehouse, default). Each preset has dimensions {width, height=0.0f, depth}. The default case returns {10.0f, 0.0f, 10.0f}.
- SaveMap: Binary writes icon count (uint32_t), then for each icon: label length (uint32_t), label bytes, type (uint32_t), id (uint32_t), position (Vector3), rotation (float). Uses std::ofstream in binary mode.
- LoadMap: Binary reads back the same format. Resizes m_icons to count, then reads each field. The label is read by first reading the length, resizing the string, then reading the characters.
### Findings: Edge Cases and OOB
- AddIcon duplicate check: existing.id == icon.id comparison. If icons are meant to have unique ids, this prevents duplicates. But two icons with same id but different other fields would be treated as duplicate.
- RemoveIcon erases ALL matching ids: The erase-remove idiom removes all icons with the matching id, not just the first one. If the intent was to remove only the first matching icon, this is a bug.
- Binary Save/Load format: No version number included. If the MapIcon struct layout changes, old files wont load correctly or will load with garbage data. Legacy compatibility risk.
- No corruption validation in LoadMap: Binary read assumes the file format is correct. If the file is truncated or has extra data, reads could fail or read garbage. No magic number or format header validation.
- Label as variable-length field: Label length read from file with no maximum length check. A maliciously large label length could cause excessive memory allocation.
- The y=0.0f in preset dimensions: All interior preset dimensions have y=0.0f. If the map system uses y for elevation/height, this should be verified against design intent.
### Findings: Determinism
- Icon operations are deterministic given the same state.
- The binary Save/Load format is deterministic - same data produces same file.
- The icon ordering in m_icons depends on insertion order (push_back), so round-trip save/load preserves order.
### Findings: Contracts and Compliance
- Y-up LH CW: Consistent with engine conventions. Position Vector3 has x, y, z components. Preset dimensions have y=0.0f, suggesting 2D placement in xz plane. Consistent with a world map overlaying the ground plane.
- 48-byte BuildingVertex: Not applicable.
- Tier taper: Not applicable.
### Summary
InteractiveWorldMap.cpp provides icon management and binary save/load for the interactive world map. The core operations (add, remove, find, get) are straightforward and correct. The binary Save/Load format is functional but lacks versioning and error handling. The ApplyPreset dimensions have y=0.0f for all presets, which should be verified against design intent. The RemoveIcon removing all matching ids could be intentional or a bug.
### Findings: Weapon.h

### Overview
This header file provides the weapon gameplay state definitions and interface. It defines weapon states, recoil patterns, spread cones, weapon tuning, input state, shot data, and the Weapon class for weapon firing logic.

### Findings: Correctness and Logic
- WeaponState enum: Uses underlying type std::uint8_t with three states: Ready, Reloading, Empty. Clean enum design with implicit int values 0, 1, 2.
- RecoilPoint: Simple struct with pitch/yaw degrees in float. Default {0.0f, 0.0f}.
- RecoilPattern: Has vector of RecoveryPoint, recoveryDegreesPerSecond (18.0f default), pitchScale and yawScale (1.0f default). Sample method takes shotIndex and returns RecoilPoint. Pattern repeats after last point (circular sampling).
- SpreadCone: Comprehensive spread parameters: hipDegrees {1.2f}, aimDegrees {0.2f}, movementPenaltyDegrees {2.0f}, movementSpeedForMaxPenalty {8.0f}, crouchScale {0.65f}, perShotDegrees {0.12f}, maxDegrees {6.0f}, recoveryDegreesPerSecond {8.0f}. Covers hip firing, aiming, movement penalties, crouch adjustment, per-shot accumulation, maximum spread cap, and recovery rate.
- WeaponTuning: All plain data fields for editor/ImGui exposure. RoundsPerMinute {600.0f}, damage {24.0f}, muzzleVelocity {850.0f}, gravityScale {1.0f}, dragCoefficient {0.0f}, maxRange {500.0f}, magazineCapacity {30}, startingReserveAmmo {210}, pelletsPerShot {1}, automatic {true}, autoReloadOnEmpty {true}, reloadSeconds {2.0f}, emptyReloadSeconds {2.5f}, projectileRadius {0.01f}, projectileMass {0.01f}, spread {SpreadCone}, recoil {RecoilPattern}. All fields have sensible defaults.
- WeaponInput: triggerHeld/triggerPressed/reloadPressed/aimBlend/movementSpeed/crouched. Input state for weapon updating.
- WeaponShot: origin, direction {0,0,1}, spreadDegrees, damage, muzzleVelocity, range, gravityScale {1.0f}, dragCoefficient {0.0f}, projectileRadius {0.01f}, projectileMass {0.01f}, randomSeed {0}. The randomSeed allows reproducible spread computation.
- WeaponTickResult: state {Ready}, shotsFired {0}, roundsInMagazine {0}, reserveAmmo {0}, reloadStarted {false}, reloadCompleted {false}, spreadDegrees {0.0f}, viewRecoil {RecoilPoint{}}, shots {WeaponShot vector}. All fields have defaults.
- Weapon class final: Cannot be inherited from. State variables initialized to sensible defaults.
### Findings: Edge Cases and OOB
- WeaponState enum bounds: 3 values (0,1,2). Using static_cast or implicit conversion to int is safe within [0,2].
- recoilIndex increment: m_recoilIndex is std::size_t, incremented each shot. Could wrap around size_t max in theory, but practically wont happen.
- Spread accumulation: m_currentSpread accumulates perShotDegrees per shot and recovers at recoveryDegreesPerSecond. No explicit cap check beyond maxDegrees {6.0f} in SpreadCone, but weapon logic should clamp spread to maxDegrees.
- RecoilPattern::Sample with empty points: If RecoilPattern.points is empty, the Sample method (defined in .cpp) would likely have a divide-by-zero or empty vector access issue. The header declares the method but does not document the empty-case behavior.
- Semi-automatic fire logic: The presence of both automatic tuning field and m_semiAutoLatch suggests complex fire mode logic. The interplay between automatic fire and semi-automatic needs verification in .cpp.
- m_fireCooldown and RPM: The fire cooldown is derived from roundsPerMinute {600.0f} = 10 rounds per second. The relationship between m_fireCooldown decrement and RPM tuning needs verification.
- Spread recovery and deltaSeconds: The m_currentSpread recovery at recoveryDegreesPerSecond depends on .cpp implementation. Incorrect decay formula could affect determinism.
- ProjectileRadius and mass {0.01f, 0.01f}: Very small values (1cm radius, 10g mass). Should be verified against projectile simulation code.
- No virtual destructor: Since Weapon is final, this is fine. But removing final without adding virtual destructor would be a bug.
### Findings: Determinism
- Weapon system uses randomSeed per shot for reproducible spread.
- Recoil patterns are deterministic given the shot index.
- Spread recovery is time-based; determinism depends on fixed time steps.
### Findings: Contracts and Compliance
- Y-up LH CW: Consistent with engine LH coordinate system. Pitch/yaw degrees for recoil/spread, Vector3 direction {0,0,1} for forward. LH coordinate convention.
- 48-byte BuildingVertex: Not applicable.
- Tier taper: Not applicable.
### Summary
Weapon.h provides well-designed weapon gameplay state definitions and interface. The data structures are comprehensive with sensible defaults and cover all aspects of weapon behavior (spread, recoil, fire rate, magazine, etc.). The final class specifier and plain-data tuning support the engine deterministic, editor-friendly design. Key implementation details in .cpp need verification: RecoilPattern::Sample empty-case, fire mode logic, fire rate matching RPM, spread recovery model, and projectile parameters.
### Findings: ReHumanGroom.h

### Overview
This header file provides the grooming system data structures for ReHuman hair and facial hair. It defines hair guides, groomed parts, and the main Groom structure with generation and validation methods.

### Findings: Correctness and Logic
- ReHumanHairGuide: Struct with std::vector<Vector3> points, std::vector<float> widths, color {0.08f, 0.06f, 0.045f, 1.0f}, rootNormal {0,1,0}, facial flag. Default color is brownish, rootNormal defaults to upward (Y-up). The facial flag distinguishes hair guides from eyebrow/eyelash guides.
- ReHumanGroomPart: Has name, material (ReHumanMaterialSlot::Hair default), vertices (ReHumanVertex vector), indices (uint32_t vector). Part-based grooming structure.
- ReHumanGroom: Main grooming structure with guides (vector<ReHumanHairGuide>), parts (vector<ReHumanGroomPart>), and counters (guideCount, cardCount, strandCountEstimate, all uint32_t default 0). Clear(): noexcept clears all vectors. Generate(): takes ReHumanDescriptor, ReHumanSkeleton, and LodLevel (default Hero). AppendToMesh(): appends groomed cards to a ReHumanMesh. Validate(): checks groom structure integrity and returns optional error string.

### Findings: Edge Cases and OOB
- Validate with nullptr error: If error is nullptr, validation errors are silently discarded. This could mask issues if callers do not pass a valid error string pointer.
- The Generate method: Takes ReHumanDescriptor and ReHumanSkeleton by non-const reference. No dimension checks visible in the header; actual validation in .cpp implementation.
- Default counts are 0: guideCount, cardCount, strandCountEstimate all default to 0. If Generate is never called, the groom is empty.
- The rootNormal {0,1,0}: Assumes Y-up direction, consistent with engine Y-up convention.

### Findings: Determinism
- Not directly relevant (grooming is artist-driven), but the Generate method takes explicit inputs (descriptor, skeleton, lod) that determine the output.
- The guide/part counts are output values determined by the descriptor parameters.
- No randomness or time-based functions in the header.

### Findings: Contracts and Compliance
- Y-up LH CW: Consistent with engine Y-up convention. rootNormal {0,1,0} is Y-up. The ReHuman system follows the engine coordinate system.
- 48-byte BuildingVertex: Not applicable.
- Tier taper: Not applicable.

### Summary
ReHumanGroom.h provides the grooming system data structures for ReHuman hair and facial hair. The design separates guide strands from card-based parts, with LOD-aware counting. The header has no obvious bugs or OOB risks. Key implementation dependencies exist in the .cpp file: the Generate pipeline, Validate logic, and the Clear method implementation.

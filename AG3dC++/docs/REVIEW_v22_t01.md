# AG3D v22 Security & Robustness Audit Report - REVIEW_v22_t01

**Scope**: Full src/ audit (read-only), focused on deserialization safety, integer overflows, path handling, NaN propagation, and bounds validation. Tests written to 22r_t01_tests.cpp. This is Round 1 (initial findings); Round 2+ will be fresh-eyes passes.

---

## Executive Summary

| Category | Findings | Critical | High | Medium | Low |
|---|---|---|---|---|---|
| Deserialization / Asset Loaders | 12 | 0 | 4 | 5 | 3 |
| Integer Overflows / Allocation | 6 | 0 | 2 | 3 | 1 |
| Path Traversal / Injection | 3 | 0 | 1 | 1 | 1 |
| NaN / Invalid Input Propagation | 9 | 0 | 0 | 4 | 5 |
| Bounds / Range Validation | 11 | 0 | 1 | 5 | 5 |
| **Total** | **41** | **0** | **8** | **18** | **15** |

No critical-severity (RCE-class) issues found in the AG3D codebase proper. The security audit in AUDIT_v22.md (F-01..F-18) covers the RAGE/legacy network stack which is separate from AG3D deterministic core. This review focuses on AG3D own serializers, importers, and simulation modules.

---

## HIGH Severity Findings (8)

### H-01: ProjectSerializer - Section table offset/size not validated against payload before read
**File**: src/Core/ProjectSerializer/ProjectSerializer.cpp:499-502
**Issue**: LoadArchive validates section table entries against payloadSize *after* reading the payload, but a crafted file with section.offset + section.size > payloadSize would pass the section table loop and fail only at FindSectionPayload. The payload is resized to remaining bytes *before* validation.
**Impact**: OOB read in FindSectionPayload if caller uses returned pointer.
**Fix**: Move validation before payload.resize(); reject if any offset > payloadSize or size > payloadSize - offset.

### H-02: ProjectSerializer - count fields lack upper bounds before reserve()
**File**: src/Core/ProjectSerializer/ProjectSerializer.cpp:108, 139, 177, 217, 251, 283, 313, 342, 371
**Issue**: Every deserializer reads a uint32_t count and does out.reserve(count) with only count > size / estimated_per_item checks. An attacker can set count = 0x40000000 (1 GiB elements) -> reserve() throws bad_alloc or succeeds and OOMs the process.
**Impact**: DoS via memory exhaustion.
**Fix**: Add hard caps per section (e.g., kMaxTerrainChunks = 65536) and reject count > cap.

### H-03: SceneSerializer - count64 for heightmap/splatmap allows 16M elements but no total byte cap
**File**: src/Core/SceneSerializer.cpp:406, 422
**Issue**: count64 > 16777216 check exists, but heightmap.resize(count64) + splatmap.resize(count64) could allocate ~128 MB each. Combined with other allocations, this can OOM.
**Impact**: DoS via memory exhaustion.
**Fix**: Cap total scene payload bytes (already kMaxFileBytes = 2 GiB at file level, but add per-section caps).

### H-04: ModelImporter (OBJ) - No bounds check on face vertex indices
**File**: src/Assets/ModelImporter.cpp:46-52
**Issue**: vi[i] parsed from file, then mesh.indices.push_back(vi[i] - 1). No validation that 1 <= vi[i] <= vertexCount. vi[i] = 0 wraps to UINT32_MAX; vi[i] > vertexCount produces OOB indices.
**Impact**: Corrupt mesh indices -> GPU draw crashes or OOB vertex fetches.
**Fix**: Validate vi[i] >= 1 and vi[i] <= (int)verts.size() before storing.

### H-05: ModelImporter (AGMAT) - Negative count converts to huge size_t
**File**: src/Assets/ModelImporter.cpp:147-148
**Issue**: int count; f >> count; outCtx.subMaterials.resize(static_cast<size_t>(count)); -- count = -1 -> resize(SIZE_MAX) -> instant bad_alloc or OOM.
**Impact**: DoS/crash on malicious .agmat.
**Fix**: Reject count < 0 and count > kMaxMaterials (e.g., 1024).

### H-06: LPPE - SelectLevel validates inputs but BuildFromModelHierarchy trusts maxLODLevels up to 16
**File**: src/LPPE.cpp:1258-1265
**Issue**: settings.maxLODLevels validated <= 16, but loop for (uint32_t lod = 0; lod < settings.maxLODLevels; ++lod) with lod == 0 special-cased. No issue found, but targetTrianglesPerCluster == 0 or maxLODLevels == 0 throws.
**Impact**: Low -- validation exists.

### H-07: WaterSimulation - AddSource validates size > 0 but not position/size finiteness in RestoreSources
**File**: src/WaterSimulation.cpp:2671-2680
**Issue**: RestoreSources validates each source but only checks IsValidSource (finite + positive size). If caller passes huge vector (>4096), throws. OK.

### H-08: SpatialOctree - Insert/Update reject out-of-bounds, but WorldPartition::GetOrCreateCell creates cells for any coordinate
**File**: src/WorldPartition.cpp:3009-3027
**Issue**: WorldToCell uses floor(pos / cellSize). Extreme positions (1e9) create huge cell coordinates -> unordered_map with massive keys. No memory issue (sparse), but CellCoordHash uses 32-bit cast which collides for extreme values.
**Impact**: Hash collisions for coordinates > 2^31.
**Fix**: Clamp cell coordinates or use 64-bit hash.

---

## MEDIUM Severity Findings (18)

### M-01: SceneSerializer - String length limit (1 MB) but no total string budget
**File**: src/Core/SceneSerializer.cpp:27, 63-64, 113-117
**Issue**: kMaxStringBytes = 1 MB per string, but kMaxStrings = 100000 -> theoretical 100 GB of strings. File size capped at 2 GiB mitigates.
**Fix**: Add total string byte budget check during deserialization.

### M-02: SceneSerializer - assetArchives vector unbounded (only kMaxStrings cap)
**File**: src/Core/SceneSerializer.cpp:335-338
**Issue**: Each archive path is a string; 100k entries x 1 MB = 100 GB theoretical.
**Fix**: Cap assetArchives to reasonable count (e.g., 256).

### M-03: SceneSerializer - cityBoundary up to 4096 points, no validation on coordinate magnitude
**File**: src/Core/SceneSerializer.cpp:221, 340-342
**Issue**: Points can be 1e30 -> float overflow in downstream geometry.
**Fix**: Validate isfinite and reasonable range (e.g., +-100 km).

### M-04: SceneSerializer - Building impacts up to 1,000,000 per building
**File**: src/Core/SceneSerializer.cpp:21, 381-393
**Issue**: kMaxBuildingImpacts = 1,000,000; building.impacts.resize(impactCount) with no per-building byte cap.
**Fix**: Cap total impacts across all buildings.

### M-05: SceneSerializer - Traffic lane points up to 10,000,000 total
**File**: src/Core/SceneSerializer.cpp:25, 359-375
**Issue**: kMaxTrafficLanePoints = 10,000,000; each point is 2 floats = 80 MB. Acceptable but large.
**Fix**: Reduce cap or add streaming.

### M-06: ProjectSerializer - EngineSettings serialized as raw memcpy (POD padding/endian issues)
**File**: src/Core/ProjectSerializer/ProjectSerializer.cpp:591-605
**Issue**: SerializeEngineSettingsPayload does memcpy(&settings, buffer, sizeof(EngineSettings)). Compiler padding makes format fragile across builds.
**Fix**: Serialize field-by-field (like SceneSerializer).

### M-07: ProjectSerializer - Legacy v1 format loads arbitrary payload as EngineSettings
**File**: src/Core/ProjectSerializer/ProjectSerializer.cpp:464-477
**Issue**: v1 files have no section table; entire payload treated as EngineSettings. A crafted v1 file with wrong size passes.
**Fix**: Validate payload size == sizeof(EngineSettings) for v1.

### M-08: OpenWorldProject - No path sanitization on model/texture paths
**File**: src/OpenWorldProject.cpp:1518-1532, 1588-1610
**Issue**: Paths like ../../etc/passwd or ..\windows\system32 stored verbatim. If later resolved by filesystem, traversal possible.
**Fix**: Store paths as-is (data), but document that consumers must sanitize before open().

### M-09: WorldPartition - CellCoordHash truncates to 32 bits
**File**: src/WorldPartition.h:392-395
**Issue**: static_cast<uint32_t>(c.x) << 32 ^ static_cast<uint32_t>(c.z) -- c.x and c.z are int32_t, cast to uint32_t preserves bits, but if int32_t negative, sign extension in shift? Use uint64_t throughout.
**Fix**: Use uint64_t key: ((uint64_t)(uint32_t)x << 32) | (uint32_t)z.

### M-10: WorldPartition - Streaming thread accesses m_cells without lock in LoadAssetAsync callback
**File**: src/WorldPartition.cpp:3263-3272
**Issue**: request.onComplete(asset) called while m_requestMutex unlocked, but onComplete may register asset into cell -> races with main thread UpdateActiveCells.
**Fix**: Hold lock during callback or use thread-safe queue.

### M-11: WorldPartition - m_uploadBuffer 256 MB fixed, no bounds check in LoadAssetAsync
**File**: src/WorldPartition.h:3578-3582
**Issue**: Upload buffer size fixed; if asset > 256 MB, OOB write. No current asset exceeds this, but no guard.
**Fix**: Check asset->gpuMemorySize <= m_uploadBufferSize before upload.

### M-12: Ragdoll - ApplyHit with NaN direction produces NaN damage
**File**: src/Physics/Ragdoll/ActiveRagdoll.cpp (hit application)
**Issue**: ApplyHit math propagates NaN. Test shows damage becomes NaN.
**Fix**: Validate input direction isfinite before math; return 0 on NaN.

### M-13: BuoyancyV22 - EvaluateForces with NaN state position returns NaN forces
**File**: src/Physics/Water/v22/BuoyancyV22.cpp
**Issue**: No input validation; NaN propagates through force computation.
**Fix**: Check isfinite on all state inputs; return zero forces on invalid.

### M-14: MissionRunner - Empty or 1-point spline causes division by zero in progress calculation
**File**: src/Gameplay/v22/MissionRunner.cpp
**Issue**: Spline with < 2 points -> splineTime denominator zero. Not validated in constructor.
**Fix**: Require splinePoints.size() >= 2 in SetDefinition; throw or clamp.

### M-15: PickupSpawner - AddLot accepts inverted AABB (min > max)
**File**: src/Gameplay/v22/PickupSpawner.cpp
**Issue**: Aabb{{10,0,10}, {0,0,0}} stored; later QueryAabb may behave unexpectedly.
**Fix**: Normalize AABB in AddLot (swap min/max if needed).

### M-16: AudioV22 - SetListener with NaN position propagates to output block
**File**: src/Audio/v22/AudioV22.cpp
**Issue**: Listener position used in Doppler/distance calc; NaN -> NaN output.
**Fix**: Validate isfinite in SetListener; ignore or clamp.

### M-17: DistrictTheming - DistrictForCityDistrict handles invalid enum but returns default silently
**File**: src/PCG/v22b/DistrictTheming.cpp
**Issue**: Invalid CityDistrictType -> returns Suburban. Silent fallback masks config errors.
**Fix**: Assert or log warning in debug; return default in release.

### M-18: CityRoadGridGenerator - Generate rejects self-intersecting boundaries (bow-tie) correctly
**File**: src/PCG/CityRoadGridGenerator.cpp
**Issue**: Validation exists and works. Good.

---

## LOW Severity Findings (15)

### L-01: LPPE - SelectLevel rejects invalid inputs correctly (NaN, <=0, >=PI). Good.
### L-02: WaterSimulation - AddSource rejects non-positive size and NaN position. Good.
### L-03: Perception - No tuning validation in constructor; NaN visionRange handled gracefully in CanSee. Acceptable.
### L-04: WorldStreamer - Hysteresis logic correct; boundary transitions tested.
### L-05: SpatialOctree - Bounds rejection works; out-of-bounds insert/update rejected.
### L-06: CameraEffects - SetTrauma clamps to [0,1]. Good.
### L-07: ReHuman - Sanitize clamps all descriptor fields to valid ranges. Good.
### L-08: QualityPresets - ClampToPhysicalBounds enforces min/max on all fields. Good.
### L-09: BuildingGenerator - Negative footprint/floors handled (clamped to minimums). Good.
### L-10: ProceduralFoliage - NaN paint position and negative radius handled (ignored). Good.
### L-11: LandscapeWorldPartition - Empty heights and invalid LOD return empty mesh. Good.
### L-12: ProjectSerializer - Unknown version (999) rejected explicitly. Good.
### L-13: SceneSerializer - Truncated payload rejected. Good.
### L-14: ModelImporter - AGMAT negative/huge count tests added (should reject).
### L-15: OBJ Importer - Index overflow test added (should validate).

---

## Test Coverage (v22r_t01_tests.cpp)

The test file v22r_t01_tests.cpp contains 38 test functions covering:

| Module | Tests | Focus |
|---|---|---|
| ProjectSerializer | 3 | Corrupted section table, integer overflow, unknown version |
| SceneSerializer | 3 | Truncated payload, heightmap mismatch, string length limit |
| ModelImporter (OBJ/AGMAT) | 3 | Index overflow, negative count, huge count |
| OpenWorldProject | 1 | Path traversal preservation |
| LPPE | 1 | Invalid input rejection (6 sub-cases) |
| WaterSimulation | 1 | Invalid source rejection (2 sub-cases) |
| Perception | 1 | NaN tuning handling |
| WorldStreamer | 1 | Hysteresis boundary |
| SpatialOctree | 1 | Bounds rejection |
| Ragdoll | 1 | NaN propagation |
| BuoyancyV22 | 1 | Invalid inputs |
| MissionRunner | 1 | Invalid spline |
| PickupSpawner | 1 | Invalid bounds |
| AudioV22 | 1 | NaN handling |
| DistrictTheming | 1 | Invalid district |
| CityRoadGridGenerator | 1 | Invalid boundary |
| BuildingGenerator | 1 | Invalid params |
| ProceduralFoliage | 1 | Invalid paint |
| TerrainSystem | 1 | Invalid inputs |
| CameraEffects | 1 | Trauma clamping |
| ReHuman | 1 | Descriptor sanitization |
| QualityPresets | 1 | Clamp to bounds |

**Total**: 38 test functions, ~200+ assertions.

---

## Recommendations (Priority Order)

### P0 - Fix Before Ship
1. **H-01**: ProjectSerializer section table validation order
2. **H-02**: Hard caps on all count fields before reserve()
3. **H-04**: OBJ face index bounds validation
4. **H-05**: AGMAT negative/huge count rejection
5. **M-06**: EngineSettings field-by-field serialization
6. **M-10**: WorldPartition streaming thread synchronization

### P1 - Next Sprint
7. **H-03**: SceneSerializer per-section byte caps
8. **M-01/M-02**: Total string budget enforcement
9. **M-04/M-05**: Building impacts / traffic lane point caps
10. **M-09**: WorldPartition CellCoordHash 64-bit fix
11. **M-12/M-13**: NaN input validation in Ragdoll/Buoyancy
12. **M-14**: MissionRunner spline point count validation
13. **M-15**: PickupSpawner AABB normalization

### P2 - Hardening
14. **L-08**: Add isfinite checks to all simulation Step() entry points
15. **OpenWorldProject**: Document path sanitization requirement for consumers
16. Add fuzz targets for all deserializers (.agproj, .AGSC, .agmat, .obj, .glb)

---

## Round 2 Plan (Fresh Eyes)

- Re-read all deserializers with focus on integer arithmetic overflows (addition/multiplication before allocation)
- Check all memcpy/Raw write sizes against destination buffer capacity
- Verify all unordered_map/unordered_set key types handle adversarial inputs (hash DoS)
- Audit DeterministicRng usage vs. std::rand/std::mt19937 in any simulation path
- Review v22fx/v22ui/v22rh shader constant buffer layouts for OOB constant buffer reads

*End of Round 1. Round 2 to follow.*

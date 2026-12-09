# AG3D v22 Security Audit -- Slice A02 (Round 2)

**Auditor:** Nemotron 3 Ultra (subagent explore)
**Date:** 2026-12-09
**Scope:** Same 16 files as Round 1, analyzed for security vulnerabilities.

---

## Security Findings by File

### 1. Atmosphere_tests.cpp -- Test File
**Risk: LOW** -- Test files are not shipped in production. No security impact.

### 2. OpenWorldScene_tests.cpp -- Test File
**Risk: LOW** -- Test files are not shipped in production.

### 3. imgui.cpp -- Third-Party Library
**Risk: MEDIUM** -- Vendored Dear ImGui v1.93.0 WIP.
- Supply chain risk: If AG3D pins an old/compromised version, vulnerabilities in ImGui could affect the editor.
- Mitigation: Regularly update to latest stable ImGui; verify checksums; don't modify core imgui.cpp.

### 4. src/AI/Population/RoadNetwork.h
**Risk: LOW-MEDIUM**
- OOB Read via raw pointers: FindNode/FindLane/FindIntersection return raw pointers. If caller dereferences without null-check -> crash/UB. No debug assertions in header.
- Unvalidated IDs: AddLane/AddIntersection accept arbitrary uint32_t IDs. Malicious/corrupted save data could create lanes referencing non-existent nodes -> later dereference in FollowLane/EvaluateLane.
- Integer overflow in UpdateTrafficLights: timer += deltaSeconds -- if deltaSeconds is huge (malicious input), timer wraps. Use std::min(timer + deltaSeconds, FLT_MAX) or fixed-step only.
- No bounds on LaneFollowingTuning gains: Extreme steeringGain/throttleGain could produce NaN/INF in FollowLane -> propagate to vehicle physics.

### 5. src/Characters/ReHuman/ReHumanAnimator.cpp
**Risk: LOW-MEDIUM**
- No bounds check on parentIndex in BuildWorld: m_skeleton->Parent(bone) assumed valid. Corrupted skeleton data -> OOB read/write on world.positions/rotations.
- BoneIndex called repeatedly without caching: Not a security issue, but DoS potential if skeleton has pathological bone count (not applicable -- fixed 60 bones).
- Quat::Normalized() on zero quaternion: RotationBetween handles parallel/anti-parallel cases, but if fallback is also zero -> divide by zero. Normalize in AGMath.h uses fallback {0,1,0} -- safe.
- Determinism: No RNG -- good for anti-cheat (replay verification).

### 6. src/Characters/ReHuman/ReHumanSerializer.cpp
**Risk: MEDIUM-HIGH**
- Path traversal in SaveDescriptor/LoadDescriptor: path parameter passed directly to ofstream/ifstream. No validation against directory traversal (../../etc/passwd). If descriptor name comes from user input -> arbitrary file write/read.
- OBJ export path manipulation: ExportObj uses StripExtension + user path. base.find_last_of("/\\") -- if path contains null bytes or Unicode tricks, could escape directory.
- Uncontrolled format string in SerializeDescriptor: ostringstream with precision(7) -- safe, but name field written raw. If name contains newlines, breaks parser (line-based format).
- Parser ignores errors: ParseFloat/ParseVec3 return bool ignored -> malformed files silently load defaults. Could be used to bypass validation (e.g., ageYears=NaN becomes 0).
- No size limits on descriptor text: DeserializeDescriptor reads entire file into istringstream. Huge file (GB) -> OOM DoS.
- MTL path uses basename only: If OBJ written to /tmp/ but MTL referenced relatively, load fails -- not security but reliability.

### 7. src/Core/RockstarCamera/RockstarCamera.cpp/.h -- Incomplete
**Risk: LOW** -- Not functional. Linker errors prevent exploitation.

### 8. src/Environment/Atmosphere/AtmosphereMath.h
**Risk: LOW**
- DeterministicRng seed handling: Zero seed remapped to fixed constant -- good.
- PerlinNoise permutation table: Fixed 512 entries, no dynamic allocation -- safe.
- std::fmod in WrapHours/WrapDegrees: Slow but not vulnerable.
- No buffer overflows -- all inline math.

### 9. src/Gameplay/Weapons/Projectile.cpp
**Risk: MEDIUM**
- ApplyHoming division by zero: maxTurnRadians computed from homingTurnRateDegreesPerSecond. If tuning has homingTurnRateDegreesPerSecond = INF or NaN -> maxTurnRadians = NaN -> RotateTowards may produce NaN velocity. Tuning should be validated on load.
- exp(-drag * deltaSeconds) overflow: If drag * deltaSeconds > ~709, exp returns INF. drag from tuning -- validate drag >= 0 && drag < 100.
- m_traveledDistance accumulation: Unbounded float accumulation over long flight -> precision loss, eventually maxRange check fails. Use double for accumulation or reset periodically.
- context.wind NaN propagation: If wind contains NaN, m_velocity becomes NaN -> all subsequent math NaN. Validate context inputs.
- Fuse/impact order race: Detonate then Deactivate in same frame overwrites m_impactNormal. Not exploitable but logic bug.

### 10. src/PCG/CityRoadGridGenerator.cpp
**Risk: MEDIUM-HIGH**
- Hash01 integer overflow: value is int, seed is uint32_t. static_cast<uint32_t>(value) ^ seed -- if value negative, cast to large uint -> different hash. But value comes from loop indices (positive) -- OK.
- ClipLine/ClipPolygonToRect OOB: Uses std::vector with reserve/push_back -- bounds checked.
- AddStreetProps grid.lots[0].district without bounds check: Line 1307 accesses grid.lots[0] -- if lots empty (should not happen per Generate check), OOB read. Generate checks output.lots.empty() at line 1913 -- OK.
- GradeTerrain massive stack arrays: targetAccumulation, weightAccumulation, maximumWeight allocated as std::vector<float> on heap -- safe. But sampleCount = resolution * resolution -- if resolution large (e.g., 10000), sampleCount = 100M -> 400MB per vector x 3 = 1.2GB allocation. resolution validated >= 2 but no upper bound! DoS via memory exhaustion.
- GradeTerrain std::clamp with resolution-1: If resolution = UINT32_MAX, overflow. But resolution is uint32_t parameter -- validate resolution <= 2048 or similar.
- road.width * 0.5f + 1.0f + sqrt(...) -- no overflow risk (float).
- MakeLines position accumulation: position += direction * blockSpacing * variation -- unbounded loop if first to last huge. first/last derived from bounds / blockSpacing -- blockSpacing clamped to [40, 250] -- bounds OK.

### 11. src/Physics/PropDestruction/PropDestruction.cpp
**Risk: LOW**
- Const-correctness violation (compile error) -- not runtime security.
- m_crackProgress unbounded accumulation: Clamped by Saturate -- safe.
- Configs defined in .cpp -- ODR violation if header included in multiple TUs, but not security.

### 12. src/Physics/Water/WaterQuads.cpp/.h -- Stub
**Risk: NONE** -- Not functional.

### 13. src/Shaders/ProceduralWater.hlsl
**Risk: LOW** -- GPU shader, runs in sandboxed driver.
- Texture sampling OOB: All SampleLevel use saturate(uv) -- clamped.
- Ray-march loop: Fixed 10 iterations -- no infinite loop.
- SceneDepthTexture access: Uses ViewportRect for viewport-relative coords -- correct.
- Division by zero guards: max(..., 1e-5f) used -- safe.

### 14. src/Shaders/v22/BuildingV2.hlsl
**Risk: LOW** -- GPU shader.
- input.col.a as slot index: clamp(round(input.col.a), 0, 6) -- valid range.
- fwidth/derivative instructions: Safe on all SM 5.0+ hardware.
- Texture coords: saturate used -- no OOB.
- ShadowParams.x as texel size: If zero -> divide by zero in texel = ShadowParams.xx * 1.5f. ShadowParams from CPU -- validate > 0.

### 15. src/World/Foliage/ProceduralFoliageSystem.h
**Risk: MEDIUM**
- std::function heap allocation: HeightSampler/GrassWeightSampler type-erased. If called per-frame with capturing lambdas -> allocation churn. Not exploitable but DoS potential via heap fragmentation.
- m_paintedTiles key: uint64_t -- if morton code, collision possible but unlikely. No validation on key.
- Paint/Erase no bounds on radius/density: Huge radius -> many tiles updated -> DoS. Validate radius < maxRadius.
- Revision() counter: uint64_t -- wraps after 2^64 calls. Not practical.

### 16. src/World/Terrain/TerrainSystem.h
**Risk: MEDIUM-HIGH**
- CreateGrid widthMeters/depthMeters no upper bound: TerrainChunk allocates heightmap of size width * height (sample counts). Constructor takes gridResolution (default 256). But CreateGrid doesn't use gridResolution! TerrainChunk::width/height uninitialized in header -- implementation likely allocates based on widthMeters/cellSize. If widthMeters=1e9, cellSize=1 -> 1e9 samples -> 4GB allocation. DoS via memory exhaustion.
- std::map<string, TerrainChunk> no eviction: Unbounded memory growth. Malicious script calling CreateGrid repeatedly -> OOM.
- FlattenRoad roadSpline vector: No size limit. Huge spline -> CPU DoS in flattening loop.
- SampleHeight world->chunk lookup: std::map log(N) -- safe.
- BuildCoastline free function: Takes shorelineSpline vector -- no size limit.
- brushType as int: No validation -- could index invalid brush logic in implementation.

---

## Critical Security Issues Summary

| Severity | File | Issue | Exploitability |
|----------|------|-------|----------------|
| HIGH | CityRoadGridGenerator.cpp | GradeTerrain resolution unbounded -> OOM DoS | Remote (if map data user-controlled) |
| HIGH | TerrainSystem.h | CreateGrid widthMeters/depthMeters unbounded -> OOM DoS | Remote (editor/scripting) |
| HIGH | ReHumanSerializer.cpp | Path traversal in SaveDescriptor/LoadDescriptor/ExportObj | Local/Remote (user descriptor name) |
| HIGH | ReHumanSerializer.cpp | Unlimited descriptor file size -> OOM DoS | Remote (malicious .rehuman file) |
| MEDIUM | RoadNetwork.h | Unvalidated lane/node IDs -> UAF/OOB on corrupted saves | Local (save game tampering) |
| MEDIUM | Projectile.cpp | Tuning validation missing (NaN/INF propagation) | Remote (malicious weapon data) |
| MEDIUM | ProceduralFoliageSystem.h | Paint/Erase unbounded radius -> CPU DoS | Remote (scripting) |
| MEDIUM | RoadNetwork.h | UpdateTrafficLights timer overflow with huge deltaSeconds | Remote (time manipulation) |

---

## Recommended Fixes

1. Add upper bounds to all size/count parameters:
   - CityRoadGridGenerator::GradeTerrain: resolution <= 2048
   - TerrainSystem::CreateGrid: widthMeters/depthMeters <= 10000 (or based on gridResolution)
   - ProceduralFoliageSystem::Paint/Erase: radius <= 500
   - RoadNetwork: Validate IDs exist before adding lanes/intersections

2. Path sanitization in ReHumanSerializer:
   - Resolve path to canonical form, ensure within allowed directory
   - Reject paths containing .. or absolute paths outside sandbox

3. Input validation on all tuning structs:
   - ProjectileTuning: drag >= 0 && drag < 100, homingTurnRateDegreesPerSecond < 3600, etc.
   - LaneFollowingTuning: Clamp gains to reasonable ranges

4. File size limits in DeserializeDescriptor:
   - Reject files > 10MB before parsing

5. Const-correctness fix in PropDestruction:
   - Mark m_crackProgress mutable or make CheckBreak non-const

6. Use double for distance accumulation in Projectile:
   - m_traveledDistance as double to avoid precision loss on long flights

7. Add debug assertions on pointer returns:
   - RoadNetwork::FindNode/Lane/Intersection -- assert in debug builds

---

*End of Round 2 Security Audit. Proceeding to Round 3 (Fresh Eyes Re-Review).*

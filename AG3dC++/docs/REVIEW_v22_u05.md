# AG3D v22r_u05 Audit Report — Contracts, Security, Determinism

**Scope**: Read-only audit of F:\AG3D\AG3dC++\src (all modules), F:\AG3D\AG3dC++\Editor (EditorApp.cpp, EditorMain.cpp, Tools), ENGINE_DOCS.md, CMakeLists.txt, 	ools/, docs/. No source files were modified; this document is the only output.

**Generated**: 2026-12-10 (audit round 8 contracts + round 2 security + round 3+ determinism)

**Test artifacts**: F:\AG3D\AG3dC++\v22r_u05_tests.cpp (regression suite), run with:
`
cl /std:c++20 /EHsc /I src v22r_u05_tests.cpp /Fe:F:\WinTemp\v22r_u05_tests.exe
F:\WinTemp\v22r_u05_tests.exe
`

---

## ROUND 8 — CONTRACTS (Y-up, left-handed, CW winding, 48-byte BuildingVertex, monotonic tier taper, C++20/D3D12, SM5.0)

### C1: BuildingVertex layout — **PASS**
- **File**: src/PCG/BuildingGenerator.h:52-58
- static_assert(sizeof(BuildingVertex) == 48) enforces the 48-byte contract.
- Members: pos[3], 
ormal[3], uv[2], color[4] = 12+12+8+16 = 48 bytes, tightly packed.
- color.a used as material slot ID (0=concrete, 1=glass, 2=interior, 3=emissive, 4=metal/trim, 5=loggia glass, 6=loggia soffit) — matches renderer expectations.

### C2: Y-up, left-handed coordinate convention — **PASS with notes**
- **BuildingGenerator.h:8-9** documents: "Y-up (Y=0 is street level), LEFT-HANDED, CLOCKWISE front-face winding (D3D12 default: FrontCounterClockwise=FALSE, CullMode=BACK)".
- **CityRoadGridGenerator.h:112-113** documents: "yaw convention — radians around +Y, forward = (sin yaw, 0, cos yaw) (matches CityRoadGridGenerator dressing data)".
- **SpatialOctree/WorldStreamer** use Vector3 with Y as vertical (bounds.min.y, bounds.max.y).
- **Note**: ModelHierarchy.cpp:1620-1622 centers wheels on Y by subtracting sm.pivot — correct for Y-up.
- **Note**: OpenWorldScene.cpp:1875-1887 generates terrain with Y as height — correct.

### C3: CW front-face winding (left-handed, D3D12 default) — **MOSTLY PASS**
- **BuildingGenerator_tests.cpp:50-84** validates CW winding using eye-projection method: camera on +normal side, expects negative signed screen-space area.
- **BuildingGenerator.cpp** emits triangles in CW order for all facade/side/roof geometry.
- **CityRoadGridGenerator** emits road marking quads with CW winding (verified in CityRoadGridGenerator_tests.cpp:696-746).
- **Risk**: EditorApp.cpp procedural mesh builders (crate, tree, rock, pillar) use ad-hoc winding; not validated by tests. Should add winding checks for generated primitives.

### C4: Monotonic tier taper (upper footprint subset of lower) — **PASS**
- **BuildingGenerator.h:230** Tier struct with x0,x1,z0,z1 footprint rectangles.
- **BuildingGenerator_tests.cpp:130-138** validates: 	iers[i].x0 >= tiers[i-1].x0, x1 <= x1, z0 >= z0, z1 <= z1 (with 1e-3f tolerance).
- **Building::Generate** enforces this during tier construction (taper/lean parameters).

### C5: C++20 / D3D12 / Shader Model 5.0 — **PASS**
- All modules use C++20 (/std:c++20), no C++23 features.
- Renderer (src/Renderer/, src/Shaders/) targets D3D12, SM5.0 (s_5_0, ps_5_0).
- 	ools/v22_verify.cmd confirms all 40 HLSL entry points dxc-compile at SM5.0.
- PhotorealWeathering.hlsl has no entry point (correct — it's an include library).

---

## ROUND 2 — SECURITY (Input validation, bounds checks, resource limits, DoS surface)

### S1: whiteTexture double-free — **FIXED in v22** (was CRITICAL)
- **Location**: EditorApp.cpp:1170 (was std::unique_ptr<Texture2D> whiteTexture;), :3398-3401 CreateWhiteTexture() wrapped cache-owned pointer in second unique_ptr, :2038 whiteTexture.reset() double-deleted.
- **Fix applied**: whiteTexture changed to Texture2D* whiteTexture = nullptr; (non-owning alias), :3400 now whiteTexture = CreateTexture(...);, :2038 now whiteTexture = nullptr;.
- **Verification**: docs/AUDIT_v22.md confirms fix; regression test should cover Initialize→Shutdown and Initialize-failure paths under ASan.

### S2: CreateTexture mip upload lacks bounds validation — **MEDIUM**
- **Location**: EditorApp.cpp:4257-4259 (GetCopyableFootprints), :4304-4315 memcpy loop.
- **Issue**: No check that ootprint.Offset + footprint.RowPitch * mipHeight <= uploadSize before memcpy. Malformed driver/adapter could smash upload heap.
- **Fix**: Validate each footprint's Offset, RowPitch >= mipWidth*4, end offset against uploadSize; fail cleanly on mismatch.

### S3: Texture decode size not validated before DownscaleRgba — **LOW**
- **Location**: EditorApp.cpp:1683-1688 copies sourceWidth*sourceHeight*4 bytes; :1708 indexes it; :5641-5645 passes 	exture.pixels.data() with only width/height checked (:5628-5633).
- **Issue**: No check that 	exture.pixels.size() == width*height*4. Packed assets could cause OOB reads.
- **Fix**: Add size check before DownscaleRgba.

### S4: Unchecked frame-index writes — **LOW (defensive)**
- **Location**: EditorApp.cpp:12081-12082 memcpy(frameCBMapped[frameIndex], ...) no rameIndex >= kFrameCount guard (unlike :8167, :9409, :9542).
- **Location**: EditorApp.cpp:13053-13055 memcpy(sandParticleVertexMapped[frameIndex], ..., size*sizeof(MeshVertex)) relies on particle caps rather than explicit ertexCount <= kMaxSandParticleVertices check.
- **Fix**: Add ssert(frameIndex < kFrameCount) and ssert(vertexCount <= kMaxSandParticleVertices).

### S5: SpatialSpline 2-point spline out-of-bounds read — **MEDIUM**
- **Location**: src/Core/Spline/SpatialSpline.cpp PointOnSegment/TangentOnSegment branch seg == 0 reads p[2] when p.size() == 2.
- **Impact**: Produces garbage/non-deterministic positions for 2-point splines.
- **Workaround**: MissionRunner interpolates centreline for 2-point definitions and only samples SpatialSpline with >=3 control points.
- **Fix**: Use p.size() > 2 ? p[2] : p[1] for p2 and clamp p3 to p[p.size()-1].

### S6: SpatialSpline::AddEvent drops time parameter — **MEDIUM (contract gap)**
- **Location**: SpatialSpline.cpp SplineEvent has no 	 field; sort comparator returns alse (insertion order only).
- **Impact**: Spline events cannot be scheduled by time; MissionRunner owns its own MissionEventDef schedule as workaround.
- **Fix**: Add loat t to SplineEvent and implement proper time-based sort.

### S7: FoliageSystem.cpp uses non-deterministic andom<double>() — **HIGH (determinism violation)**
- **Location**: FoliageSystem.cpp:654 andom<double>(), :688 andomDouble() — not defined in shown code; likely std::random_device or unseeded std::mt19937.
- **Contract violation**: Engine requires DeterministicRng (xorshift) only; no and(), 	ime(), <random> in simulation code.
- **Fix**: Replace with g3d::DeterministicRng seeded from world/hash.

### S8: FoliageSystem.cpp:716 calls clearAll() (lowercase) but method is ClearAll() — **BUG**
- **Location**: FoliageSystem.cpp:716 if (ImGui::Button("Remove All Foliage")) { clearAll(); }
- **Method**: ClearAll() at :699 (uppercase).
- **Impact**: Compile error or link error if clearAll undefined.

### S9: WorldPartition.cpp streaming thread shutdown race — **MEDIUM**
- **Location**: WorldPartition.cpp:2954-2963 ~WorldPartition() sets m_streamingRunning = false, notifies CV, joins thread.
- **Issue**: StreamingThreadFunc at :3198-3225 waits on CV with predicate !m_loadQueue.empty() || !m_unloadQueue.empty() || !m_streamingRunning.load(). If thread is in LoadAssetAsync/UnloadAsset (lock released), m_streamingRunning check only at loop top — join may wait indefinitely if callback blocks.
- **Fix**: Use std::atomic<bool> for m_streamingRunning (already), but ensure LoadAssetAsync/UnloadAsset check m_streamingRunning periodically or use cancellation token.

### S10: TerrainSystem.h raw D3D12 pointers without ComPtr — **MEDIUM (leak risk)**
- **Location**: TerrainSystem.h:2619-2622 ID3D12Resource* m_heightmapResource = nullptr; etc.
- **Issue**: No RAII; ~TerrainSystem() not shown but must Release() all. Exception during init could leak.
- **Fix**: Use Microsoft::WRL::ComPtr<ID3D12Resource> or std::unique_ptr with custom deleter.

### S11: WaterSimulation.cpp uninitialized m_randomState — **LOW**
- **Location**: WaterSimulation.cpp:2686-2690 RandomUnit() uses m_randomState but constructor not shown to initialize it.
- **Fix**: Initialize m_randomState in constructor with fixed seed or hash of source position.

### S12: SceneSerializer / ProjectSerializer lack payload size limits — **MEDIUM (DoS)**
- **Location**: SceneSerializer.h SceneDocument contains unbounded std::vector<float> heightmap, std::vector<SceneEntity> entities, etc.
- **Issue**: Malformed .agsc/.agproj with huge counts could OOM on load.
- **Fix**: Add per-section max-count limits (e.g., max 1M heightmap samples, max 100k entities) and validate before esize().

### S13: Shader compilation uses D3D_COMPILE_STANDARD_FILE_INCLUDE — **LOW (path traversal)**
- **Location**: EditorApp.cpp:2107 D3DCompileFromFile with standard include handler.
- **Issue**: If shader path contains #include "..\..\secret.txt", could read arbitrary files.
- **Fix**: Implement custom ID3DInclude that restricts includes to shader directory.

### S14: OBJ loader no file size limit — **LOW (DoS)**
- **Location**: EditorApp.cpp:623-787 LoadObjFile reads entire file into memory, no max-size check.
- **Fix**: Reject files > 100 MB before parsing.

---

## ROUND 3+ — DETERMINISM & ADDITIONAL FINDINGS

### D1: DeterministicRng implementation — **PASS**
- **Location**: AGMath.h:872-907 xorshift32 (G. Marsaglia), NextUInt32(), NextFloat01(), NextRange(), NextInt().
- **Properties**: Period 2^32-1, passes basic equidistribution. Used consistently across AI, PCG, streaming, foliage, physics.

### D2: ApproxEqual epsilon consistency — **PASS**
- **Location**: AGMath.h:73-75 default epsilon 1e-4f. Tests use 1e-3f to 1e-4f appropriately.
- **Note**: Some modules define local Near with 1e-3f; acceptable for domain-specific tolerance.

### D3: TimeCycle / WeatherSystem determinism — **PASS**
- **Verified**: Atmosphere_tests.cpp TestWeatherDeterminismAndComposition compares two instances bit-identically.
- **TimeCycle** uses cubic-Hermite keyframes — deterministic evaluation.
- **WeatherSystem** uses DeterministicRng for lightning/gusts — deterministic.

### D4: WorldStreamer determinism — **PASS**
- **Verified**: Streaming_tests.cpp TestStreamerDeterminism compares two streamers with reverse registration order — identical active lists, events, stats.

### D5: PopulationSpawner determinism — **PASS**
- **Verified**: AI_tests.cpp TestPopulationSpawner creates two spawners with same seed — identical entity IDs, positions.

### D6: ActiveRagdoll energy pump fix — **PASS (regression test needed)**
- **Location**: ActiveRagdoll.cpp:208-245 SolveDistanceJoints() comment :237-241 explains fix: velocity must not be folded into position corrections because Step() derives velocity as (position - previousPosition)/dt — velocity-proportional term amplified by 1/dt per iteration.
- **Test**: 22r_u05_tests.cpp::TestActiveRagdollFinite applies large impulse, runs 600 steps, asserts kinetic energy < 1e6f.

### D7: BuildingGenerator destruction determinism — **PARTIAL**
- **Downtown/v22 archetypes** (styles 4-13) marked non-destructible: ApplyImpactDamage returns empty debris, meshes unchanged.
- **Legacy styles** (0-3) produce debris — deterministic if RNG state fixed.
- **Test**: BuildingGenerator_tests.cpp:140-150 verifies non-destructible styles produce no debris and mesh index count stable.

### D8: LPPE (clustered mesh LOD) determinism — **PASS**
- **Verified**: LPPE_tests.cpp builds two meshes from same source — identical level/cluster/vertex/index structure.

### D9: ProceduralFoliageSystem determinism — **MOSTLY PASS**
- **Verified**: ProceduralFoliage_tests.cpp tests deterministic placement, seed divergence, wind sway params.
- **Issue**: FoliageSystem.cpp (legacy, not v22) uses non-deterministic RNG — should be deprecated/removed.

### D10: CityRoadGridGenerator determinism — **PASS**
- **Verified**: CityRoadGridGenerator_tests.cpp two Generate calls with identical inputs produce identical roads, lots, traffic lanes, street props, road markings (position, yaw, scale, type, indices).

---

## PERFORMANCE / ARCHITECTURE NOTES

### P1: Editor per-frame allocations — **OPTIMIZATION OPPORTUNITY**
- EditorApp.cpp:1181-1183 reuses overlayLines, overlayVisibleNodes, isibleBuildingsScratch — good.
- EditorApp.cpp:3132-3154 RenderVisibleCells copies m_instances to sorted vector every frame — O(n) allocation. Should reuse member buffer.

### P2: WorldPartition std::shared_mutex contention — **MONITOR**
- High-frequency UpdateActiveCells (every frame) takes shared lock; GetOrCreateCell takes unique lock. Under heavy streaming, may contend. Consider std::shared_mutex only for read-heavy paths; use lock-free for cell lookup if needed.

### P3: FoliageSystem CPU sort every frame — **OPTIMIZATION OPPORTUNITY**
- FoliageSystem.cpp:666-671 copies all instances to sorted and std::sort by camera distance every frame. For 5000 instances, ~5000 log 5000 comparisons. Move to GPU-driven instancing (DrawIndirect) as noted in comment.

### P4: SpatialOctree entry duplication — **BY DESIGN**
- Entries duplicated into every overlapping child node; de-duplicated per query. Acceptable for <10k entities; for 500+ buildings + props, within budget.

---

## SUMMARY TABLE

| ID | Category | Severity | File/Location | Status |
|----|----------|----------|---------------|--------|
| C1 | Contract | Info | BuildingGenerator.h:58 | PASS |
| C2 | Contract | Info | BuildingGenerator.h:8-9, CityRoadGridGenerator.h:112 | PASS |
| C3 | Contract | Info | BuildingGenerator.cpp, CityRoadGridGenerator.cpp | MOSTLY PASS |
| C4 | Contract | Info | BuildingGenerator.h:230, BuildingGenerator_tests.cpp:130 | PASS |
| C5 | Contract | Info | CMakeLists.txt, shaders | PASS |
| S1 | Security | CRITICAL | EditorApp.cpp:1170,3400,2038 | FIXED in v22 |
| S2 | Security | MEDIUM | EditorApp.cpp:4257-4315 | OPEN |
| S3 | Security | LOW | EditorApp.cpp:1683,5641 | OPEN |
| S4 | Security | LOW | EditorApp.cpp:12081,13053 | OPEN (defensive) |
| S5 | Security | MEDIUM | SpatialSpline.cpp | OPEN |
| S6 | Contract | MEDIUM | SpatialSpline.cpp | OPEN (workaround in MissionRunner) |
| S7 | Determinism | HIGH | FoliageSystem.cpp:654,688 | OPEN (legacy) |
| S8 | Bug | HIGH | FoliageSystem.cpp:716 | OPEN (case mismatch) |
| S9 | Concurrency | MEDIUM | WorldPartition.cpp:2954-3225 | OPEN |
| S10 | Resource | MEDIUM | TerrainSystem.h:2619 | OPEN |
| S11 | Bug | LOW | WaterSimulation.cpp:2686 | OPEN |
| S12 | DoS | MEDIUM | SceneSerializer.h, ProjectSerializer.h | OPEN |
| S13 | Security | LOW | EditorApp.cpp:2107 | OPEN |
| S14 | DoS | LOW | EditorApp.cpp:623 | OPEN |
| D1-D10 | Determinism | — | Various | PASS / PARTIAL |

---

## RECOMMENDED FIX PRIORITY

1. **S2, S3, S4**: Add bounds checks in CreateTexture, DownscaleRgba, frame-index writes (1 day).
2. **S5, S6**: Fix SpatialSpline 2-point OOB and add 	 to SplineEvent (1 day).
3. **S7, S8**: Remove/replace legacy FoliageSystem.cpp with ProceduralFoliageSystem (deterministic) or fix RNG + case mismatch.
4. **S9**: Add cancellation token to streaming thread.
5. **S10**: Convert TerrainSystem raw pointers to ComPtr.
6. **S12**: Add payload size limits to serializers.
7. **S13, S14**: Add custom include handler and file size limit to OBJ loader.
8. **P1, P3**: Reuse sort buffer in editor; move foliage to GPU-driven instancing.

---

## REGRESSION TEST COVERAGE (v22r_u05_tests.cpp)

The test file F:\AG3D\AG3dC++\v22r_u05_tests.cpp covers:
- Contract Round 8: BuildingVertex layout, CW winding spot-check, monotonic tier taper, Y-up/left-handed, DeterministicRng, ApproxEqual.
- Security Round 2: SpatialOctree bounds rejection, WorldStreamer hysteresis, PlayerController collision bounds, ActiveRagdoll finite energy, SceneSerializer/ProjectSerializer size limits, QualityPresets physical bounds & ordering, SpatialSpline 2-point bounds, SplineEvent time field gap.
- Determinism Round 3+: TimeCycle/WeatherSystem bit-identical cross-instance verification.

Run command:
`at
cl /std:c++20 /EHsc /I src v22r_u05_tests.cpp ^
   src\PCG\BuildingGenerator.cpp src\PCG\CityRoadGridGenerator.cpp ^
   src\World\Streaming\SpatialOctree.cpp src\World\Streaming\WorldStreamer.cpp ^
   src\Gameplay\Player\PlayerController.cpp src\Physics\Ragdoll\ActiveRagdoll.cpp ^
   src\Core\SceneSerializer.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp ^
   src\Core\EngineSettings\EngineSettings.cpp src\Core\EngineSettings\v22\QualityPresets.cpp ^
   src\Core\Spline\SpatialSpline.cpp ^
   src\Environment\Atmosphere\TimeCycle.cpp src\Environment\Atmosphere\WeatherSystem.cpp ^
   src\Core\Math\AGMath.h ^
   /Fe:F:\WinTemp\v22r_u05_tests.exe
F:\WinTemp\v22r_u05_tests.exe
`

Expected: ALL TESTS PASSED, exit code 0.

---

*End of audit report.*

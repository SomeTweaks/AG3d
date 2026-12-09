# REVIEW_v22_b12 — Performance audit (B12, round 1) — WORKING NOTES
Status: in progress. Reading dumps (dump1 -> dump2 -> dump3), one file per step.
Findings below are raw notes; final structured report appended at end (rounds 2 security, 3+ exhaust).

## Round 1 — PERFORMANCE notes (from dumps, dump-line refs until verified)

### FoliageSystem.cpp (AG3dC++ root; may be dead code — verify CMake)
- RenderInstanced(): full copy of m_instances + O(n log n) sort EVERY frame; sort lambda computes .length() (sqrt) twice per comparison. Per-frame heap alloc + sqrt storm. [dump1 ~L666-671]
- Initialize(): pushes 25 duplicate FoliageType entries (one per x,z cell); 25*200=5000 instances. [dump1 ~L639-660]
- PlaceFoliage(): m_instances.erase(begin()) O(n) when >5000. [dump1 ~L694-696]
- RenderEditorUI(): calls clearAll() but method is ClearAll() — likely compile error => file not in build. randomUniform/randomDouble/random<> mix.
### LPPE.cpp
- Offline build path (import/LOD build), not per-frame: ok. Simplify() throws length_error for retry loop; fine offline. AppendClusters recursive split via std::function (heap allocs) — offline only.
### OpenWorldProject.cpp
- Text serializer; offline. Load validates counts/finite — OK.
### ModelHierarchy_tests.cpp
- Generates 1M-tri OBJ text at runtime in test — slow test only.
### LPPEMesh::SelectLevel
- Linear over levels (<=16) — fine.

### WorldPartition.h (dump1 ~L691-930)
- Config: 500m cells, loadRadius 2 (5x5), maxStreamingRequestsPerFrame 4, 256MB ring upload buffer, background streaming thread + shared_mutex cells map. Need .cpp (dump2) for per-frame Update cost.
- TerrainSystem.cpp (root stub): 49 TerrainLODs (7x7) rendered EVERY frame with zero distance culling/frustum test (Render() loops all m_lodLevels). [TerrainSystem.cpp:27-31 init, :141-147 Render]
### EditorApp.cpp anchor map (from docs/INTEGRATION_v22.md, measured 2026-12-09)
- Render3D ~11935; UploadLines ~4758; CreatePipelines ~2550; CreateShaderFromFile ~2070 (fxc D3DCompileFromFile runtime!); ShaderDirectory ~1604; GenerateBuildings switch ~6449-6503; CommitRoadDraft ~6590; DrawMenuBar ~9978; sand particle buffers ~8716; AddAudioEntity ~8692; overlay push ~13579-13745; EditorApp::Draw ~13822; whiteTexture fix; shadow res hard-coded 4096 ~2155; FrameCB/ObjectCB ~132-154; kFrameCount double buffering; meshLayout 48B; lineLayout 28B; skinned 80B.
- NOTE: runtime compiles shaders with fxc D3DCompileFromFile at editor startup (not per frame) - ok.
- Draw order shadow->sky->grid->terrain->trees->grass/props->roads->props->buildings->glass->water->sand particles->clouds->post->overlay. 33.3ms budget.
### src/Core/Spline/SpatialSpline.cpp (file lines = dump1 25403+)
- ClosestTime(): O(n*9) linear scan; each sample builds full Catmull-Rom PointOnSegment (~40 flops). Called per mission entity per frame (MissionRunner). -> precompute segment AABBs / hierarchical prune. [SpatialSpline.cpp:69-95]
- AddEvent(): std::sort comparator 'return false' (no-op), SplineEvent has NO time field -> events unordered and unattachable to t. Data-model bug. [SpatialSpline.cpp:146-156]
- QueryRadius(): distance-to-MIDPOINT test, not point-to-segment -> wrong inclusion. O(n*5). [SpatialSpline.cpp:105-123]
- GetSegment(): handles only i < m_segments/2 while m_segments=2*(n-1); upper half returns zero vectors. [SpatialSpline.cpp:16,126-144]
- Evaluate()/Tangent(): param not arc-length; uniform by point index. Minor.
### Vendored pass result
- imgui.h/internal/widgets/tables/draw/core = Dear ImGui v1.93.0 WIP (upstream); imgui_impl_dx12/win32 = stock upstream backends; stb_image/imstb_* = stock with upstream '[DEAR IMGUI] slightly modified' banners. NO AG3D local modifications found in any vendored file. WIP snapshot pin is a maintenance note only.
### EditorMain.cpp (file lines = dump1 25704+)
- GetDeviceRemovedReason() called TWICE per frame (after Render3D and after Execute) -> kernel roundtrip x2 every frame. [EditorMain.cpp:679-687,780-787]
- SUBMIT stats: recordMs += (presentEnd-waitEnd) double-counts present (should be recordEnd-waitEnd). [EditorMain.cpp:802-807]
- WorldEditorUI (~300 lines, :1005-1300) is DEAD CODE: g_ui never drawn (WinMain uses g_editor.Draw only).
- Log: buffered 64KB, flush/60 frames - fixed old per-frame flush storm. Present(0,0)+PaceFrame(0.5ms spin) by design.
### TimeCycle.cpp (dump1 27431+)
- Evaluate(): 14 curves x O(keys) linear segment scan per frame; keys are small (~6-12) -> negligible; could binary-search if keyframes grow. [TimeCycle.cpp:32-46,276-300]
### WeatherSystem.cpp (dump1 27750+)
- Update(): cheap; 2x Perlin Noise1/frame. OK.
### ProceduralAnimator.cpp (dump1 28044+)
- Advance(): gait timer advanced TWICE per call (Advance() line 64 AND AdvanceBiped:78/AdvanceQuadruped:200) -> 2x gait speed.
- Advance() line 65: fmod(m_gait.timer * m_isBiped ? ... : ...) precedence bug -> (timer*bool) then ternary; always uses biped freq branch when timer!=0.
- Quadruped quats non-normalized (x=sin*amt, w=cos*amt); 'tail hack' negates Head quat w. [ProceduralAnimator.cpp:224-249,253]
### BaseBuilding.h (dump1 28356+) - header only; impl in dump3.
### PlayerController.cpp (dump1 28467+)
- PlayerCollisionWorld: Raycast/OverlapCapsule are LINEAR over all solids+planes, no broadphase; OverlapCapsule calls SegmentAabbDistanceSquared = 8 alternating-projection iterations per solid. Step() issues up to ~7 OverlapCapsule calls + 2 Raycasts per frame -> O(7*8*n) per player per frame. Add BVH/sweep-prune if levels have hundreds of colliders. [PlayerController.cpp:10-20,72-135,256-297]
- SegmentAabbDistanceSquared converged check absent (fixed 8 iters) - fine but wasteful.
### Projectile.cpp (dump1 28962+) - clean, deterministic. Weapon.cpp - bounded catch-up (16 shots/tick). OK.
### WeaponTuningV22.cpp (dump1 29749+)
- WeaponSim::Step() allocates std::vector<WeaponSimShot> frameShots EVERY call; m_result.shots capacity discarded per frame -> per-frame heap churn when firing; reuse member scratch. [WeaponTuningV22.cpp:490,508]
### PickupSpawner.cpp (dump1 30663+)
- IsFarEnough(): O(pickups) per attempt; Build() = O(lots*attempts*pickups) worst case (1024 attempts/lot, 8192 max pickups). [PickupSpawner.cpp:150-162,197-212]
- TryCollect/CollectWithin: O(pickups) per collector per frame; CollectWithin allocates candidates vector per call. Needs spatial hash at 8192 pickups x N collectors. [PickupSpawner.cpp:303-385]
### src/PCG/BuildingGenerator.cpp (file lines = dump1 31092+)
- BuildingGenerator::ApplyImpactDamage(): loops ALL buildings; ApplyImpactInternal scans EVERY structural cell of every tier (4 sides + ring, 4 cell arrays) with LocalToWorld per cell -> O(city cells) per impact; allocates a debris vector per building per impact. [BuildingGenerator.cpp:4187-4204,3853-3994]
- On damage: RebuildMeshes() re-emits ALL 3 LODs from scratch for each damaged building (LOD0 full facade detail: per-bay quads, reveals, mullions, signs) -> multi-ms CPU spike per hit; up to 200 buildings per impact. [BuildingGenerator.cpp:3835-3843,3990-3993]
- Building::Integrity(): O(all cells) per call -> if called per-frame per building (HUD) = O(2M cells)/frame. Verify call site in EditorApp. [BuildingGenerator.cpp:4054-4076]
- SelectLOD per building per frame: WorldBounds cheap. OK. [BuildingGenerator.cpp:4167-4185]
- Generation itself (Factory::Build/Emit) deterministic, offline - OK.
### src/Shaders pass 1 (dump1)
- BuildingPBR.hlsl: 8-tap PCF + 1 cloud fetch + analytic interior mapping (no loops) per facade pixel. OK. [37429-38232]
- ProceduralWater.hlsl PSMain: HEAVIEST pass - VS 8 sim taps; PS 2x ProceduralBumpD(5-oct analytic FBM), up to 64-interaction [loop], 10-step SSR (depth fetch + 2 mat-mul/step), 2x Fbm2 caustics + 2x Fbm2 foam, 1-3x SkyRadiance, Beer-Lambert. Series S: watch water pass ms; SSR step count and caustics/foam FBM are first candidates. [ProceduralWater.hlsl:268-318,459-496]
- PropPBR.hlsl: 8-tap shadow + 2-step cloud march + triplanar 3 albedo+3 ValueNoiseD. Comment says 'four-tap' but kernel is 8 (stale comment). [PropPBR.hlsl:659-703]
- ReHumanSkin.hlsl: 8-tap shadow + 4-oct FBM x4 + pores; character-coverage only. OK. [39175-39797]
- SkyShaderSource.h: GENERATED duplicate of AtmosphereSky.hlsl (drift risk; sync via tools/sync_sky_shader.py). Cloud raymarch 48 steps @ half-res + 3-step light march - acceptable. [39798-40460]
- TerrainSandSimulation.hlsl / WaterSimulation.hlsl: 256x256 sim windows, <=64 interactions, ~9 taps/px. OK. [40461-40994]
- TreeFoliage.hlsl: bark parallax triplanar (6 taps) + 8-tap shadow + Fbm2. clip(350m) distance gate. OK. [40590-40880]
- AG3DCommon.hlsli: already optimized (analytic-gradient noise, expanded pow, FogSkyRadiance sqrt variant). ProceduralBump (3x FBM finite-diff) still exists - verify no live user. [AG3DCommon.hlsli:669-676]
### src/Physics/Ragdoll/ActiveRagdoll.cpp (dump1 36058+)
- Step(): 12 solver iterations x (12 joints distance + 12 cone + 13 ground + 13 displacement clamp) + 3x NaN sweeps. Per ragdoll per frame ~2k ops - OK. Damping is dt-scaled approx (1-(1-d)*60*dt) - frame-rate dependent.
- Instability (docs: ragdoll_tests fails): correction cap 0.1m/iteration x 12 + displacement cap 0.08m/iteration allows up to ~0.96m/frame position teleport -> velocity = (pos-prev)/dt spike of ~57 m/s at 60fps. Caps are per-iteration, not per-frame. [ActiveRagdoll.cpp:231-234,343-360]
- ApplyHit: BFS propagation with per-hit vector<bool> alloc - negligible (hit events rare). [ActiveRagdoll.cpp:414-435]
### src/Shaders pass 2 (dump1 cont.)
- AtmosphereSkyV2.hlsl: 48-step raymarch + 3-step light march @ half-res buffer + composite; 5+ pow lobe terms in SkyAtmosphere per sky pixel - acceptable at half-res for clouds, but PSMain (sky) is FULL-RES with ~15 pow()/sky calls. Watch sky pass ms on Series S. [AtmosphereSkyV2.hlsl:376-533, 558-647]
- WaterV2.hlsl: near-clone of ProceduralWater; SSR 6 steps vs 10. NOTE: refraction/SSR screenUV uses input.sv.xy / Misc.yz (full-target assumption) - same viewport-rect drift class that ProceduralWater fixed only for the depth path (lines 386-404); WaterV2 never fixed it. Both shaders share this if viewport != full RT. [WaterV2.hlsl:1047,1168-1172; ProceduralWater.hlsl:326,498-502]
- EyeV2/SkinV2: character-coverage, no loops, 8-tap shadow. OK. [42231-43016]
### src/World/Foliage/ProceduralTreeGenerator.cpp (dump1 43016+)
- Deterministic offline mesh gen per tree (species LOD). OK.
### src/World/Streaming/WorldStreamer.cpp (dump1 43859+)
- Update(): per frame (a) QueryRadius + O(n) scan of ALL registered entities for AlwaysLoaded (b) sort+unique scratch (c) ApplyTier does O(activeList) erase per transition (d) SortActiveLists re-sorts ALL 3 tier lists EVERY frame. With 10k+ entities: O(n) scan + 3x O(n log n) sort per frame. Fix: maintain AlwaysLoaded list, incremental tier lists, sort-on-dirty. [WorldStreamer.cpp:1091-1128, 1001-1018, 1064-1068]
### SpatialOctree.h - vector-of-nodes octree, query-sorted results; fine. [43699-43859]
### stb_image.h (dump1 44225-end): vendored, no AG3D markers.
### AUDIT_v22.md prior-findings map (docs/AUDIT_v22.md in dump2; lines measured 2026-12-09)
PERF hotspots claimed there (to re-verify in EditorApp.cpp read):
P1 EditorApp.cpp:11844-11882 per-entity world/invWorld/AABB rebuild every frame incl. statics (dirty-flag needed)
P2 EditorApp.cpp:11897 + :12686-12688 LoadTexture('grass.bmp') per frame (path+string allocs); cache handle
P3 EditorApp.cpp:13445,12784,13509 per-frame scratch vector allocs (overlayLines/visibleBuildings/visibleNodes) - v22 changelog says hoisted, VERIFY
P4 EditorApp.cpp:13008-13055 ~15k MeshVertex push_backs + ~735KB memcpy/frame particles; std::sort 512 dust w/ distance in comparator (O(n log n) recomputes)
P5 EditorApp.cpp:12822-12828 UploadBuildingLod mid-render on LOD change -> CreateCommittedResource mid-frame
P6 EditorApp.cpp:7614-7638 camera grid-cross rebuild 129x129 sand patch, 5 SampleTerrainHeight/vertex (~83k) in one frame
P7 EditorApp.cpp:11582-11605 ReHuman Update() per char per frame, result discarded
P8 EditorMain getenv/frame - FIXED in v22 (quitAfterLimit cached at startup, verified in EditorMain.cpp:1603-1610)
P9 CityRoadGridGenerator.cpp:1200-1217 erase+restart collinear cleanup O(n^2); :155-168 IsSimplePolygon O(n^2); :180-190 ContainsPointOrBoundary per candidate O(n^2). 4096-pt boundary ~16M edge tests
P10 EditorApp.cpp:8190-8199 foliage collider loop 'continue' instead of 'break' after kMaxFoliageColliders
SECURITY addendum in AUDIT_v22.md targets OTHERSOURCES (rage script VM/network) - NOT this repo's src; but F-04/F-05 (GLB/OBJ loaders), F-15 (EngineSettings stoi + raw memcpy in ProjectSerializer) DO apply here.
NOTE: changelog claims several P-items fixed (scratch hoisted, albedo handles cached, quit-after cached). Must verify which remain in current EditorApp.cpp.
### src/AI/* (dump2 23551+)
- Perception: FindMemory O(members) per target per NPC per frame - fine at crowd scale; memory vector remove_if compact. OK.
- TaskFSM: trivial state machine. OK.
- RoadNetwork.cpp: CRITICAL per-vehicle-per-frame cost chain: FollowLane -> ProjectOntoLane -> (a) LaneLength() re-samples max(32, segs*16) EvaluateLane EVERY call (no cache) [RoadNetwork.cpp:751-768] (b) coarse pass max(48, (n-1)*24) EvaluateLane [784-798] (c) 12-iteration ternary search x2 EvaluateLane [803-814]; EACH EvaluateLane does FindLane = O(lanes) LINEAR SCAN [720-721,653-660]. With L lanes, V vehicles: V*(len+coarse+24)*L flops/frame. 100 veh x ~450 samples x 500 lanes = 22M+ ops/frame -> blows 33.3ms. Fix: hash/vector-index lanes by id, cache LaneLength + arc LUT per lane, incremental projection window around previous t, cache LightForLane lane->intersection map [695-718].
- PopulationSpawner: IsValidSpawnPosition O(entities)/attempt, capped by maxSpawnsPerUpdate - OK at 64/32.
- TrafficVehicle.h: v22 traffic network prebuilds cumulative/tangent/curvature tables per lane (good); fixed-timestep + ascending-id deterministic. Verify TrafficVehicle.cpp projection uses tables (dump3).
### src/Editor/EditorApp.cpp READ RESULTS (13.8k lines; file lines = dump2-33065)
VERIFIED-FIXED (changelog claims hold):
- P3: overlayLines/overlayVisibleNodes/visibleBuildingsScratch are Impl members (EditorApp.cpp:1182-1184 area) - per-frame scratch allocs GONE.
- P2: grassTexturePath cached once (Impl member, :1162-1163); per-entity albedo cached via entity.albedoTexturePath (entity.albedoTexture set only on path change) - per-frame LoadTexture GONE.
- P8: env parsed once (EditorMain). Height texture + terrain paint + water paint uploads revision/dirty-gated (1MB/frame copy GONE). Water refraction copy is viewport-boxed (~scissor), not 8MB full-copy.
CONFIRMED STILL PRESENT:
- P7: EditorApp::Impl::Draw() steps ReHuman animator + hair Verlet + 2 springs for EVERY ReHuman entity EVERY frame and DISCARDS the pose ((void)pose; comment admits 'just tick the simulation'). [EditorApp.cpp:44724-44747 area]
- P5(nuanced): UploadBuildingLod(i,lod) called INSIDE Render3D when a building first draws at a new LOD -> procedural re-emit of full LOD mesh + CreateCommittedResource + upload memcpy MID-FRAME; one-time per (building,LOD) but unbounded count on first approach; no per-frame budget. [EditorApp.cpp:46030-46036]
- P4: per-frame particle vertex stream rebuild (AppendParticleOctahedron per particle + dust billboards into sandParticleDrawVertices) + ~memcpy into mapped VB; std::sort of dust pointers with DISTANCE RECOMPUTED IN COMPARATOR (O(n log n) sqrt-free but 2 subs/comp). Capped by kMaxSandParticleVertices. [EditorApp.cpp:46150-46223]
- P10: foliage collider fill loop uses 'continue' (not 'break') after kMaxFoliageColliders - wasted scans, no overflow. [EditorApp.cpp:41532-41541]
- RebuildCityRoadMeshes: appendPolygon clips EVERY road quad against EVERY cityRoadGrid.boundaryTriangle (AABB early-out + full Sutherland-Hodgman per overlap) - O(pieces x triangles) gen-time hitch on big boundaries; roadIntersectionCuts O(roads x intersections). [EditorApp.cpp:41860-42080]
- UpdateWaterInteractions: WaterSurfaceExposedAt() called per entity per frame; each call scans ALL entities (AABB early-out) -> O(entities^2) worst case; plus per-entity OBB fallback. [EditorApp.cpp:41755-41820, 41255-41300]
- Shadow map hard-coded 4096 (CreateShadowResources, no setting). [EditorApp.cpp:41556]
- CreateObjLoader dedup keys are strings (snprintf+unordered_map<string>) in LoadObjFile - import-time only. [EditorApp.cpp:33720-33810]
- Render3D buildingFrameParams recomputed per visible building per draw pass x2 (opaque+glass) - O(tiers) each, minor. [EditorApp.cpp:45935-45990, 46090]

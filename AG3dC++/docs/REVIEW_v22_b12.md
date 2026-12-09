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

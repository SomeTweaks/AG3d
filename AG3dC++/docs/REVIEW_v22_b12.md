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

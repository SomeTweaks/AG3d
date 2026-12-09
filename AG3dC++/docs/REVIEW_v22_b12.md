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

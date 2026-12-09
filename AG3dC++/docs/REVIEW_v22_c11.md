test content
---
## 2. Detailed Findings
### 2.1 FoliageSystem (FoliageSystem.cpp:636-681)
**Location:** F:\\AG3D\\AG3dC++\\src\\World\\Foliage\\ProceduralFoliageSystem.cpp
**Issue:** RenderInstanced() sorts all foliage instances every frame using std::sort with a distance comparator that computes (a.position - cameraPos).length() for each pair.
**Performance impact:** For 5,000 instances, the sort is ~5,000 × log2(5,000) ˜ 60,000 distance computations per frame. Each distance computation involves 3 subtractions, 2 multiplications, 1 addition, and 1 sqrt. This runs every frame in the render loop.
**Mitigation:** Cache sorted indices; only re-sort when camera position changes significantly; Use GPU-driven instancing to avoid CPU-side sorting entirely; Limit foliage instance count based on distance culling before sorting; In PlaceFoliage, use m_instances.pop_back() or maintain a circular buffer instead of erasing from beginning.
test value
## 3. Priority Actions
### P1 (Critical - Fix before release)
1. Fix FoliageSystem sort - Cache sorted indices, use GPU-driven instancing, or add dirty flag for camera movement
2. Hoid scratch vectors in EditorApp - Move all per-frame eserve()/clear() patterns to Impl members
3. Convert whiteTexture to non-owning alias - Already identified in existing AUDIT_v22.md S1 fix
4. Hoid PlaceFoliage erase - Use circular buffer or pop_back() instead of erase(begin())
### P2 (High - Fix before next verification)
5. Hoid per-frame texture allocations - Cache Texture2D* handles, avoid LoadTexture every frame
6. Move Building LOD uploads off render path - Pre-warm LODs, budget uploads per frame
7. Amortize sand LOD patch rebuilds - Track camera grid crossings, rebuild every N frames
8. Gate ReHuman updates behind active flag - Only update visible/near characters
### P3 (Medium - Fix for future releases)
9. Replace O(n^2) PCG algorithms - Sweep-line for collinear removal, spatial index for containment checks
10. Precompute particle sort keys - Precompute distance once per particle, sort indices
11. Add per-frame allocation budget guard - Assert rameAllocs < kMaxPerFrameAllocs
12. Validate LPPE build times - Add runtime budget check for mesh simplification
### P4 (Low - Documentation and cleanup)
13. Update website SM5.0 claim - Fix index.html advertising SM6.0+
14. Consolidate DeterministicRng - Merge duplicate definitions across codebase
15. Add regression tests - Initialize/Shutdown + forced-failure under ASan
## 4. Test Results (v22r_c11_tests.cpp)
| Test | Purpose | Expected |
table row 1
## 5. Security Round 2 (Supplementary)
- **F-01 (CRITICAL):** Script VM unchecked dispatch + OOB opcode read RCE from forged .sco scripts
- **F-02 (HIGH):** Network LZ4 decompress with no source bound heap OOB read
- **F-03 (HIGH):** Format-string-as-data across script/audio/network unbounded copy
- **F-04 (HIGH):** GLB/glTF loader accepts malformed assets OOB read/crash
- **F-05 (HIGH):** OBJ/AGMAT importer memory-safety defects OOB indices
- **F-06 (MEDIUM-HIGH):** Path traversal in cloud/UGC paths .. escape buffer overflow
- **F-07 (MEDIUM):** Plaintext HTTP for auth/registration CD key interception
- **F-08 (MEDIUM):** JSON validator recursion unbounded stack exhaustion
## 6. Summary of Metrics
| Metric | Value | Target |
| Frame budget | 33.3 ms @ 30 FPS (Series S) | Meet or exceed |
| Foliage instances | ~5,000 | Limit with culling |
| Per-frame allocations | < 100 (scratch vectors) | Hoist to Impl members |
| Mid-frame GPU uploads | 0 (pre-warmed) | Pre-warm all resources |
| PCG O(n^2) ops | Generation-time only | Verify no per-frame hitches |
| ReHuman per-frame update | Only visible characters | Gate behind active flag |

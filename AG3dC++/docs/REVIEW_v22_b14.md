# REVIEW_v22_b14 - Assets/Importers Security Audit (Round 1)  
  
**Scope:** src/Assets/ModelImporter.cpp, src/Assets/ModelImporter.h, textureManager.h (root), src/Core/SceneSerializer.cpp package encode/decode functions.  
**Auditor:** AG3D audit agent (read-only; this document is the only file written).  
**Date:** 2026-12-09  
  
---  
  
## Executive Summary  
  
| Area | Files | Critical | High | Medium | Low |  
|------|-------|----------|------|--------|-----|  
| OBJ Import | ModelImporter.cpp ParseOBJ | 1 | 2 | 1 | 2 |  
| GLB/glTF Import | ModelImporter.cpp LoadGLB / tiny_gltf | 1 | 2 | 2 | 1 |  
| AGMAT Sidecar | ModelImporter.cpp LoadAGMAT | 0 | 1 | 1 | 1 |  
| Texture Manager | textureManager.h | 1 | 1 | 2 | 1 |  
| Package Encode/Decode | SceneSerializer.cpp | 0 | 1 | 2 | 2 |  
  
**Total findings:** 19 (3 Critical, 7 High, 8 Medium, 7 Low)  
  
---  
  
## 1. OBJ Import - src/Assets/ModelImporter.cpp ParseOBJ  
  
### 1.1 CRITICAL: Unvalidated Face Indices - Integer Wraparound / OOB  
**Location:** ModelImporter.cpp:52 (also ModelHierarchy.cpp:1544)  
 
\\\cpp  
mesh.indices.push_back(vi[i] - 1);  # vi[i] from strtol parsing  
\\\  
**Issue:** vi[i] can be 0 (OBJ uses 1-based indexing; 0 is valid in OBJ for \" no "index\), negative (relative indexing), or larger than vertexCount.  
- vi[i] == 0 - (wraps to max uint32_t) - OOB draw  
`cpp  
mesh.indices.push_back(vi[i] - 1);  # vi[i] from strtol parsing  
` 
**Issue:** vi[i] can be 0 (OBJ uses 1-based indexing; 0 is valid in OBJ for \" no "index\), negative (relative indexing), or larger than vertexCount.  
- vi[i] == 0 -> 0xFFFFFFFF (wraps to max uint32_t) -> GPU OOB draw  
- vi[i] < 0 -> relative indexing not handled -> negative index -> wrap  
- vi[i] > vertexCount -> OOB vertex access  
 
**Exploit:** Malicious OBJ with f 0 0 0 or f 999999999 1 2 -> heap OOB read in consumer (vertex buffer build).  
**Fix:** Validate 1 <= vi[i] && vi[i] <= vertexCount before storing.  
 

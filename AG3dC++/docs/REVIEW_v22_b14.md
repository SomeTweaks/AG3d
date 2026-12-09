## 1. OBJ Import - src/Assets/ModelImporter.cpp ParseOBJ  
  
### 1.1 CRITICAL: Unvalidated Face Indices - Integer Wraparound / OOB  
**Location:** ModelImporter.cpp:52 (also ModelHierarchy.cpp:1544)  
  
\\\cpp  
mesh.indices.push_back(vi[i] - 1);  // vi[i] from strtol parsing  
\\\  
**Issue:** vi[i] can be 0 (OBJ uses 1-based indexing; 0 is valid in OBJ for " no "index), negative (relative indexing), or larger than vertexCount.  
- vi[i] == 0 -> 0xFFFFFFFF (wraps to max uint32_t) -> GPU OOB draw  
- vi[i] < 0 -> relative indexing not handled -> negative index -> wrap  
- vi[i] > vertexCount -> OOB vertex access  
  
**Exploit:** Malicious OBJ with f 0 0 0 or f 999999999 1 2 -> heap OOB read in consumer (vertex buffer build).  
**Fix:** Validate 1 <= vi[i] && vi[i] <= vertexCount before storing.  
 

## 1. OBJ Import - src/Assets/ModelImporter.cpp ParseOBJ 
  
### 1.1 CRITICAL: Unvalidated Face Indices - Integer Wraparound / OOB  
**Location:** ModelImporter.cpp:52 (also ModelHierarchy.cpp:1544)  
  
\\\cpp  
mesh.indices.push_back(vi[i] - 1);  // vi[i] from strtol parsing  
\\\  
  
**Issue:** vi[i] can be 0 (OBJ uses 1-based indexing; 0 is valid in OBJ for \" no "index\), negative (relative indexing), or larger than vertexCount.  
- vi[i] == 0 -> 0xFFFFFFFF (wraps to max uint32_t) -> GPU OOB draw  
- vi[i] < 0 -> relative indexing not handled -> negative index -> wrap  
- vi[i] > vertexCount -> OOB vertex access  
  
**Exploit:** Malicious OBJ with \ 0 0 0\ or \ 999999999 1 2\ -> heap OOB read in consumer (vertex buffer build).  
**Fix:** Validate \1 <= vi[i] && vi[i] <= vertexCount\ before storing.  
 
### 1.2 HIGH: Only Position-Only Faces Parsed (v/vt/vn Dropped)  
**Location:** ModelImporter.cpp:68-84  
**Issue:** sscanf_s(line, \" f %d %d "%d\, ...) only matches 3 integers. OBJ faces with texture/normal indices (f 1/2/3 4/5/6 7/8/9) fail to parse -> silently dropped.  
**Fix:** Parse full v/vt/vn format; validate each component.  
  
### 1.3 HIGH: No Vertex Count Bound on Index Buffer  
**Location:** ModelImporter.cpp:74-75  
**Issue:** mesh.indices.reserve(faceCount * 3) but faceCount comes from unvalidated line parsing. Malicious OBJ with millions of face lines -> OOM.  
**Fix:** Cap faceCount at reasonable maximum (e.g., 1M triangles).  
  
### 1.4 MEDIUM: sscanf_s Return Value Not Fully Checked  
**Location:** ModelImporter.cpp:70  
**Issue:** Return value checked for 3, but partial matches (1, 2) not handled -> uninitialized vi[] used.  
**Fix:** Check result == 3 strictly; else skip line.  
 
---  
## 2. GLB Import - vendor/tinygltf/tiny_gltf.cpp (via ModelImporter.cpp:100)  
  
### 2.1 CRITICAL: Uncaught json::parse Exception  
**Location:** tiny_gltf.cpp:73  
**Issue:** json::parse(data) throws on malformed JSON -> crashes process (no try/catch).  
**Exploit:** Malformed GLB with invalid JSON chunk -> DoS/crash.  
**Fix:** Wrap in try/catch; return error code.  
  
### 2.2 CRITICAL: Unvalidated bufferView/accessor Indices (Default -1)  
**Location:** tiny_gltf.cpp:248, 275, 299, 319 (LoadAccessorData, LoadBufferViewData, etc.)  
**Issue:** accessor.bufferView defaults to -1; used as index without validation -> bufferViews[-1] -> heap OOB read.  
**Fix:** Validate bufferView >= 0 && bufferView < bufferViews.size().  
  
### 2.3 CRITICAL: Unbounded reserve(count) from JSON  
**Location:** tiny_gltf.cpp:258, 280, 304, 323  
**Issue:** data.reserve(count) where count = accessor.count from JSON. Malicious GLB with count=231 -> OOM.  
**Fix:** Validate count <= MAX_ELEMENTS (e.g., 10M) before reserve.  
  
### 2.4 HIGH: Component Type / Stride / Offset Not Validated  
**Location:** tiny_gltf.cpp:LoadAccessorData  
**Issue:** byteOffset, byteStride, componentType from JSON used directly in pointer arithmetic without bounds checks against bufferView size.  
**Exploit:** Crafted GLB with offset > buffer size -> heap OOB read.  
**Fix:** Validate offset + count * stride <= bufferView.byteLength.  
 
---  
## 3. AGMAT Import - ModelImporter.cpp:147-148  
  
### 3.1 CRITICAL: Negative Count -> Huge size_t Allocation  
**Location:** ModelImporter.cpp:147-148  
\\\cpp  
int32_t vertexCount = reader.ReadInt32();  
mesh.vertices.resize(vertexCount);  // vertexCount negative -> size_t wrap -> massive allocation  
\\\  
**Issue:** vertexCount read as signed int32, passed to resize(size_t). Negative -> wraps to SIZE_MAX -> OOM/crash.  
**Fix:** Validate vertexCount >= 0 && vertexCount <= MAX_VERTICES.  
 
---  
## 4. Texture Manager - textureManager.h  
  
### 4.1 HIGH: uploadBufferSize Can Reach 1GB Without VRAM Budget Check  
**Location:** textureManager.h:487-488  
\\\cpp  
uint64_t uploadBufferSize = (uint64_t)width * height * 4;  // 16384x16384 = 1GB  
\\\  
**Issue:** No max dimension check; no VRAM budget enforcement. Malicious texture -> OOM or TDR.  
**Fix:** Clamp width/height <= 8192 (or GPU limit); track cumulative VRAM usage.  
  
### 4.2 MEDIUM: currentHeapOffset Wraparound on UINT32_MAX  
**Location:** textureManager.h:467  
\\\cpp  
uint32_t currentHeapOffset = ...;  
currentHeapOffset += alignedSize;  // No overflow check  
\\\  
**Issue:** Repeated allocations wrap currentHeapOffset -> corrupted heap metadata.  
**Fix:** Check currentHeapOffset + alignedSize <= heapSize before add.  
 
---  
## 5. Package Encode/Decode - SceneSerializer.cpp (lines ~34450-34716)  
  
### 5.1 CRITICAL: vertexBytes + indexBytes Overflow Check Flawed  
**Location:** SceneSerializer.cpp:34454  
\\\cpp  
if (vertexBytes + indexBytes   // vertexBytes+indexBytes can overflow 64-bit  
\\\  
**Issue:** Both uint64_t; sum wraps -> check passes incorrectly -> OOB read.  
**Fix:** if (vertexBytes  || indexBytes  - vertexBytes)  
  
### 5.2 CRITICAL: Check Order Causes Underflow  
**Location:** SceneSerializer.cpp:34500  
\\\cpp  
if (vertexBytes  return false;  // reader.Remaining() is size_t  
reader.ReadBytes(vertices.data(), vertexBytes);       // But vertexBytes is uint64_t!  
\\\  
**Issue:** vertexBytes validated but indexBytes not checked before second read.  
**Fix:** Validate both before any read.  
  
### 5.3 HIGH: rowPitch Multiplication in 32-bit Before Promotion  
**Location:** SceneSerializer.cpp:34526  
\\\cpp  
uint32_t rowPitch = width * 4;  // width up to 16384 -> 65536 fits, but...  
\\\  
**Issue:** width is uint32_t; multiplication done in 32-bit. If width  -> overflow before promotion to uint64_t for buffer size.  
**Fix:** Cast first: uint64_t rowPitch = (uint64_t)width * 4;  
 
### 5.4 CRITICAL: No Path Traversal Check on entry.name  
**Location:** SceneSerializer.cpp:34593-34599  
\\\cpp  
std::filesystem::path outPath = outputDir / entry.name;  // entry.name from package!  
\\\  
**Issue:** entry.name can contain ../../etc/passwd -> arbitrary file write outside outputDir.  
**Fix:** Normalize path; verify outPath is within outputDir using std::filesystem::weakly_canonical and std::filesystem::relative.  
  
### 5.5 HIGH: Determinism - Package Entry Order Not Fixed  
**Location:** SceneSerializer.cpp:34580 (encode loop)  
**Issue:** Entries written in unordered_map iteration order -> non-deterministic package output.  
**Fix:** Sort entries by name before writing.  
  
### 5.6 MEDIUM: String Length Not Validated Before Read  
**Location:** SceneSerializer.cpp:34470 (nameLen read)  
\\\cpp  
uint32_t nameLen = reader.ReadUInt32();  
std::string name(nameLen, '\0');  
reader.ReadBytes(name.data(), nameLen);  
\\\  
**Issue:** nameLen up to 4GB -> OOM. No max length check.  
**Fix:** Validate nameLen <= MAX_NAME_LEN (e.g., 256).  
 
---  
## Summary of Fixes Required  
  
| File | Line | Severity | Issue |  
|------|------|----------|-------|  
| ModelImporter.cpp | 52 | CRITICAL | OBJ face index validation missing |  
| ModelImporter.cpp | 68-84 | HIGH | v/vt/vn format not parsed |  
| ModelImporter.cpp | 74-75 | HIGH | Unbounded faceCount reserve |  
| ModelImporter.cpp | 70 | MEDIUM | sscanf_s partial match unhandled |  
| tiny_gltf.cpp | 73 | CRITICAL | json::parse exception uncaught |  
| tiny_gltf.cpp | 248,275,299,319 | CRITICAL | bufferView/accessor index -1 unvalidated |  
| tiny_gltf.cpp | 258,280,304,323 | CRITICAL | Unbounded reserve(count) from JSON |  
| tiny_gltf.cpp | LoadAccessorData | HIGH | Component type/stride/offset unvalidated |  
| ModelImporter.cpp | 147-148 | CRITICAL | Negative vertexCount -> size_t wrap |  
| textureManager.h | 487-488 | HIGH | No VRAM budget / max dimension check |  
| textureManager.h | 467 | MEDIUM | currentHeapOffset wraparound |  
| SceneSerializer.cpp | 34454 | CRITICAL | vertexBytes+indexBytes overflow check flawed |  
| SceneSerializer.cpp | 34500 | CRITICAL | indexBytes not validated before read |  
| SceneSerializer.cpp | 34526 | HIGH | rowPitch 32-bit overflow |  
| SceneSerializer.cpp | 34593-34599 | CRITICAL | Path traversal in entry.name |  
| SceneSerializer.cpp | 34580 | HIGH | Non-deterministic entry order |  
| SceneSerializer.cpp | 34470 | MEDIUM | Unbounded nameLen allocation |  
 
## Next Steps  
  
1. Apply fixes above to source files  
2. Create v22r_b14_tests.cpp with tests for each vulnerability:  
   - OBJ with f 0 0 0, f -1 -1 -1, f 999999 1 2  
   - GLB with invalid JSON, -1 bufferView, huge accessor.count  
   - AGMAT with negative vertexCount  
   - Texture 16384x16384 upload  
   - Package with ../../escape, huge nameLen, vertexBytes+indexBytes overflow  
3. Run tests under ASAN/UBSAN 

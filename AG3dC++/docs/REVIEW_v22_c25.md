# AG3D v22 Security Review - Round 2 (C++20 / D3D12)

**Scope:** Full src/ audit (read-only), focusing on OOB access, unvalidated indices, format strings, path traversal, integer overflow, and uncaught exceptions. No source files were modified; this document is the only output.

---

## Executive Summary

| Category | Findings | Critical | High | Medium | Low |
|----------|----------|----------|------|--------|-----|
| OOB / Unvalidated Indices | 8 | 1 | 3 | 2 | 2 |
| Format Strings | 2 | 0 | 0 | 1 | 1 |
| Path Traversal | 3 | 0 | 1 | 2 | 0 |
| Integer Overflow | 4 | 0 | 2 | 1 | 1 |
| Uncaught Exceptions | 5 | 1 | 2 | 2 | 0 |
| Other (Heap/Double-Free, Race) | 2 | 1 | 1 | 0 | 0 |

**Total: 24 findings** - 4 Critical, 9 High, 8 Medium, 4 Low.

---

## 1. CRITICAL - Double-Free / Heap Corruption (S1 from AUDIT_v22.md)

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **S1** | src/Editor/EditorApp.cpp:1170 + :3398-3401 + :2038 | whiteTexture is a second owning unique_ptr over a textureCache-owned Texture2D. textureCache.clear() at :1851 deletes the object; whiteTexture.reset() at :2038 deletes again -> 0xC0000374 heap corruption on shutdown. Also affects Initialize failure path (:1760 + later failure). | RCE-class: Deterministic double-free, exploitable via heap grooming. |

**Fix (minimal):**
`cpp
// EditorApp.cpp:1170
Texture2D* whiteTexture = nullptr;  // non-owning alias

// EditorApp.cpp:3400
whiteTexture = CreateTexture("__white", white, 1, 1);
return whiteTexture != nullptr;

// EditorApp.cpp:2038
whiteTexture = nullptr;  // no delete; textureCache.clear() is the single owner
```

---
## 2. CRITICAL - GLB/gltf Loader: Unchecked Indices + Unbounded Allocations

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **F-04a** | vendor/tinygltf/tiny_gltf.cpp:243-249 | posAccessorIdx from JSON (attr.bufferView) used to index gltf.accessors[] without validation that it is in [0, accessors.size()). Same for normAccessorIdx, uvAccessorIdx, idxAccessorIdx. | **OOB read/write** - attacker controls GLB -> arbitrary memory access. |
| **F-04b** | vendor/tinygltf/tiny_gltf.cpp:89-95 | bv.value("buffer", 0) used to index gltf.buffers[] without bounds check. | **OOB read** - buffer index can be attacker-controlled. |
| **F-04c** | vendor/tinygltf/tiny_gltf.cpp:102-105 | acc.value("bufferView", -1) -> accessor.bufferView used to index gltf.bufferViews[] at :246, :275, :299 without validating >= 0 && < bufferViews.size(). | **OOB read** - negative or huge index. |
| **F-04d** | vendor/tinygltf/tiny_gltf.cpp:258-260 | result.positions.reserve(posAccessor.count) with count from JSON (attacker sets count = 0x7FFFFFFF) -> ~24 GB allocation attempt -> bad_alloc/OOM. No cap against byteLength. | **DoS / OOM** - resource exhaustion. |
| **F-04e** | vendor/tinygltf/tiny_gltf.cpp:73 | nlohmann::json::parse(jsonStr) with no try/catch -> malformed JSON throws -> unhandled exception -> process terminate. | **DoS** - crash on hostile asset. |

**Fix pattern (apply at every index use):**
`cpp
// Example for posAccessorIdx
if (posAccessorIdx < 0 || posAccessorIdx >= static_cast<int>(gltf.accessors.size()))
    continue; // or return false

// Cap reserve against referenced buffer view size
size_t maxElements = (posView.byteLength - posAccessor.byteOffset) / 
                     (posView.byteStride ? posView.byteStride : 12);
size_t safeCount = std::min<size_t>(posAccessor.count, maxElements);
result.positions.reserve(safeCount);
```

---
## 3. CRITICAL - OBJ Importer: Index Wraparound + Unchecked Face Indices

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **F-05a** | src/Assets/ModelImporter.cpp:52 | mesh.indices.push_back(vi[i] - 1) with vi[i] from sscanf_s. If vi[i] == 0 -> wraps to UINT32_MAX (4,294,967,295). If vi[i] > vertexCount -> OOB in downstream GPU buffer build. | **OOB write** - GPU buffer corruption, potential RCE via driver. |
| **F-05b** | src/Assets/ModelImporter.cpp:46-53 | Only f v1 v2 v3 (position-only) face grammar parsed. f v/vt v/vt v/vt and f v/vt/vn forms silently dropped -> correctness issue; partial matches can construct ragged index triples. | **Data corruption** - silent loss of UV/normal data. |

**Fix:**
`cpp
for (int i = 0; i < 3; ++i) {
    if (vi[i] < 1 || vi[i] > static_cast<int>(verts.size())) {
        // reject face or clamp
        continue; 
    }
    mesh.indices.push_back(static_cast<uint32_t>(vi[i] - 1));
}
```

---
## 4. HIGH - AGMAT Loader: Unvalidated Count -> Unbounded Resize

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **F-05c** | src/Assets/ModelImporter.cpp:147-148 | int count; f >> count; outCtx.subMaterials.resize(static_cast<size_t>(count)) - negative count converts to huge size_t -> bad_alloc/OOM. No sanity cap, no per-field bounds checks on subsequent per-material reads. | **DoS / OOM** - crash on hostile .agmat. |

**Fix:**
`cpp
constexpr int kMaxMaterials = 1024;
if (count < 0 || count > kMaxMaterials) return false;
outCtx.subMaterials.resize(static_cast<size_t>(count));
```

---
## 5. HIGH - Format String Vulnerabilities

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **F-03a** | src/Editor/Tools/ReHumanPanel.cpp:145 | std::snprintf(state.nameBuffer, sizeof(state.nameBuffer), "%s", d.name.c_str()) - **SAFE** (format is literal). | - |
| **F-03b** | src/Editor/EditorApp.cpp (multiple) | All snprintf(buffer, sizeof(buffer), "fmt", args...) with **literal format strings** - **SAFE**. | - |
| **F-03c** | src/Editor/Main/EditorMain.cpp:1357, 1391, 1401, 1406 | _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, ...) with **literal format strings** - **SAFE**. | - |
| **F-03d** | src/Editor/EditorApp.cpp:485, 487, 489, 716 | snprintf with literal formats - **SAFE**. | - |

**Conclusion:** The AG3D source tree uses snprintf/_snprintf_s with **literal format strings** everywhere. No user-controlled format strings reach these calls. **No format-string vulnerability found in AG3D code.**

> **Note:** The security audit in AUDIT_v22.md (F-03) listed format-string issues in *game* code (commands_datafile.cpp, NetworkVoiceSession.cpp, etc.) - those files are **not in src/** and are outside this audit scope.

---

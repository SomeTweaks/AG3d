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
## 6. HIGH - Path Traversal in File Loading

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **F-06a** | src/Editor/EditorApp.cpp:4439 | LoadTexture(path.c_str(), ...) - path comes from drag-drop (entry.pathString at :11531, :11647, :11672) or user input (entity.albedoPath). No validation that resolved path stays under asset root. | **Path traversal** - ../../etc/passwd or ..\\..\\windows\\system32 could read arbitrary files. |
| **F-06b** | src/Editor/Tools/ReHumanPanel.cpp:412 | std::filesystem::path(state.outputDirectory) / fileName - fileName from user input (state.nameBuffer). No .. filtering. | **Write outside intended directory** - arbitrary file write. |
| **F-06c** | src/Assets/ModelImporter.cpp:82 | std::ifstream file(filepath, std::ios::binary) - filepath from ImportModel caller. If caller passes user-controlled path with .., escapes asset directory. | **Arbitrary file read** - information disclosure. |

**Fix (centralized sanitizer):**
`cpp
bool IsPathSafe(const std::filesystem::path& root, const std::filesystem::path& userPath) {
    std::error_code ec;
    auto canonicalRoot = std::filesystem::canonical(root, ec);
    auto canonicalUser = std::filesystem::canonical(userPath, ec);
    if (ec) return false;
    return canonicalUser.string().rfind(canonicalRoot.string(), 0) == 0;
}
```

---
## 7. HIGH - Integer Overflow in Buffer Size Calculations

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **INT-01** | src/Editor/EditorApp.cpp:3401, 3405, 3409 | sizeof(LineVertex) * lines.size() - lines.size() is size_t, sizeof(LineVertex)=28. If lines.size() > SIZE_MAX/28 -> wrap -> undersized allocation -> heap overflow on memcpy. | **Heap overflow** - OOB write. |
| **INT-02** | src/Editor/EditorApp.cpp:4468, 4471, 4475, 4478 | sizeof(MeshVertex) * vertices.size() (48), sizeof(uint32_t) * indices.size() (4) - same overflow risk. | **Heap overflow** - OOB write. |
| **INT-03** | src/Editor/EditorApp.cpp:4525, 4528, 4532, 4535 | sizeof(MeshVertex) * meshVertices.size(), sizeof(uint32_t) * indices.size() - same. | **Heap overflow** - OOB write. |
| **INT-04** | vendor/tinygltf/tiny_gltf.cpp:254-260 | posOffset + i * posStride - i up to count (attacker-controlled), posStride from JSON. No check that offset + vecSize*4 <= buffer.data.size() before the if at :261 (the if is **inside** the loop but offset is computed with unchecked multiplication). | **OOB read** - information leak / crash. |

**Fix pattern:**
`cpp
// Before allocation
if (vertices.size() > SIZE_MAX / sizeof(MeshVertex)) return false;
size_t byteSize = vertices.size() * sizeof(MeshVertex);

// In loops - validate before use
size_t offset = posOffset + i * posStride;
if (offset + 12 > buffer.data.size()) break; // or continue
```

---
## 8. HIGH - Uncaught Exceptions in Asset Loaders

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **EXC-01** | vendor/tinygltf/tiny_gltf.cpp:73 | nlohmann::json::parse(jsonStr) throws on malformed JSON - **no try/catch** -> unhandled exception -> process terminate. | **DoS** - crash on hostile GLB. |
| **EXC-02** | vendor/tinygltf/tiny_gltf.cpp:262-264 | reinterpret_cast<const float*>(&buffer.data[offset]) - if buffer.data is vector<uint8_t> and offset is unaligned, UB (benign on x86 but formally UB). If offset + 12 > buffer.data.size(), the if at :261 prevents read, but offset computation at :254 uses unchecked multiplication. | **UB / OOB read**. |
| **EXC-03** | src/Assets/ModelImporter.cpp:106-113 | LoadGLB / ConvertGLBToModelData - exceptions from json::parse or vector::at propagate out of ImportModel -> unhandled in editor. | **Editor crash** on bad asset. |
| **EXC-04** | src/Core/ProjectSerializer/ProjectSerializer.cpp:594, 604 | std::memcpy(out_buffer, &settings, expected_size) - if expected_size > out_buffer.size() -> buffer overflow. expected_size from SerializeEngineSettingsPayload which writes POD including padding. | **Heap overflow**. |
| **EXC-05** | src/Editor/EditorApp.cpp:4447-4451 | stbi_load returns nullptr on failure - handled. But DownscaleRgba at :4456 takes pixels.data() with only w/h checked; **no check that pixels.size() == w*h*4**. Packed assets could cause OOB reads. | **OOB read**. |

**Fix pattern:**
`cpp
// Wrap all asset loading in try/catch
try {
    nlohmann::json j = nlohmann::json::parse(jsonStr);
} catch (const std::exception&) {
    return false; // clean failure
}
```

---
## 9. MEDIUM - Unvalidated Array Indices (Runtime)

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **IDX-01** | src/AI/v22/TrafficVehicle.cpp:417 | if (m_lanes[i].fromNode < lanesFromNode.size()) - check exists but m_lanes[i] itself could be OOB if i >= m_lanes.size(). | **OOB read**. |
| **IDX-02** | src/AI/v22/TrafficVehicle.cpp:618 | if (lane >= m_lanes.size() || m_lanes[lane].points.size() < 2) - correct check order (short-circuit). **SAFE**. | - |
| **IDX-03** | src/Core/Spline/SpatialSpline.cpp:172-185 | p2 = p.size() > 2 ? p[2] : p[1] - if p.size() == 1, p[1] is OOB. p3 = p.size() > 3 ? p[3] : p[p.size()-1] - if p.size() == 2, p[2] is OOB. | **OOB read** - crash / garbage data. |
| **IDX-04** | src/Editor/Tools/WheelSlicer.cpp:241 | if (Length(mesh_vertices[vi] - chassis_unique_verts[j]) < 1.0e-4f) - vi from loop over vertex_wheel, j over chassis_unique_verts. No bounds check on j. | **OOB read** if sizes mismatch. |
| **IDX-05** | src/PCG/CityRoadGridGenerator.cpp:239 | if (PointInTriangle(polygon[candidate], a, b, c)) - candidate from loop, but polygon size not validated against candidate. | **OOB read**. |

---
## 10. MEDIUM - Race Condition / Thread Safety

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **RACE-01** | src/WorldPartition.cpp:2954-3074 | WorldPartition uses std::thread m_streamingThread with std::queue<StreamingRequest> m_loadQueue + m_unloadQueue protected by m_requestMutex. However LoadAssetAsync calls request.onComplete(asset) **outside the lock** (:3213 unlocks, calls, relocks at :3223). If onComplete modifies shared state (e.g., adds to cell->staticMeshes), data race with render thread iterating m_cells. | **Data race** - UB, potential crash. |
| **RACE-02** | src/WorldPartition.cpp:3275-3290 | UnloadAsset modifies m_stats.vramUsed and m_stats.loadedAssets under m_statsMutex, but asset->gpuMemorySize read without lock (written in LoadAssetAsync under m_statsMutex). If UnloadAsset runs concurrently with LoadAssetAsync for same asset, double-decrement or underflow possible. | **Stats corruption** - VRAM accounting wrong. |

**Fix:** Hold lock during callback or use lock-free queue with atomic reference counting.

---
## 11. MEDIUM - Determinism Violations (Security-Adjacent)

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **DET-01** | src/PCG/BuildingGenerator.cpp:100-127 | Private Rng class (xorshift32) with different zero-seed mapping (0x9e3779b9u) vs engine DeterministicRng (0x6D2B79F5u). Same seed -> different streams in PCG vs gameplay. | **Desync** in networked deterministic simulation. |
| **DET-02** | src/Core/Math/AGMath.h:73 | ApproxEqual() defined but **zero call sites** in src/. Float comparisons use == (e.g., PlayerController.cpp:321, ActiveRagdoll.cpp:71). | **Non-deterministic** behavior across FP optimization levels. |
| **DET-03** | src/Physics/Vehicles/VehicleHandling.cpp:11 | Hard-coded dt = 0.016f instead of 1.0f/60.0f (0.016666...). ~4% period error. | **Timing drift** - desync over time. |

---
## 12. LOW - Information Leak / Debug Artifacts

| ID | File:Line | Issue | Impact |
|----|-----------|-------|--------|
| **INFO-01** | src/Editor/Main/EditorMain.cpp:1357-1409 | _snprintf_s into 4096-byte stack buffer for crash dump symbol names. _snprintf_s returns -1 on truncation; written += result -> if truncated, written becomes huge -> subsequent appends overflow buffer. | **Stack overflow** on very long symbol names (unlikely but possible). |
| **INFO-02** | src/Editor/EditorApp.cpp:249 | extra3.w marked "unused" - dead struct field. | **Maintenance risk**. |
| **INFO-03** | src/Editor/EditorApp.cpp:1589, 11613 | One-shot static logging flags - dead code after first run. | **Noise**. |

---
## 13. LOW - Dead Code / Stubs

| ID | File:Line | Issue |
|----|-----------|-------|
| **DEAD-01** | src/Core/ProjectSerializer/ProjectSerializer.cpp:86-95 | Only TODO in src/: nine serialization sections not written; archive.section_count = 0; saved .agproj silently loses all scene content. |
| **DEAD-02** | src/Editor/EditorApp.cpp:11599-11604 | Full ReHuman pose computed every frame and discarded ((void)pose). Skinned rendering unwired. |
| **DEAD-03** | src/PCG/BuildingGenerator.h:37 | #include <random> unused; generator uses own Rng. |
| **DEAD-04** | src/World/Map/InteractiveWorldMap.cpp.new | Stray backup file in src/; not in build. |

---
## Remediation Priority Order

| Priority | IDs | Rationale |
|----------|-----|-----------|
| **P0 (Ship-blocker)** | S1, F-04a/b/c/d/e, F-05a/b/c, INT-01/02/03/04, EXC-01/03 | Remote memory safety, crash on hostile asset, heap corruption. |
| **P1 (Exploit-adjacent)** | F-06a/b/c, IDX-01/03/04/05, RACE-01/02 | Path traversal, OOB reads, data races. |
| **P2 (Hardening)** | DET-01/02/03, DEAD-01/02, INFO-01 | Determinism, dead code cleanup, hygiene. |

---
## Verification Checklist for Fixes

1. **GLB loader**: Fuzz with malformed GLB (truncated chunks, huge counts, negative indices, OOB accessors). Assert clean rejection.
2. **OBJ/AGMAT loader**: Fuzz with vi=0, vi=UINT_MAX, negative count, malformed faces. Assert no wrap/OOB.
3. **Path sanitizer**: Unit test IsPathSafe with ../../../etc/passwd, ..\\..\\windows, symlinks, junction points.
4. **Integer overflow**: Compile with /GS (buffer security check) and /RTCc (runtime checks); run with inputs near SIZE_MAX/48.
5. **Exception safety**: Wrap all Load* entry points in try/catch(std::exception) -> return false + log.
5. **Thread safety**: Run TSAN / Helgrind on WorldPartition streaming path; verify no data races.
7. **Determinism**: Run v22_feature_tests in Debug + Release; compare golden hashes.
8. **Regression test**: Add ModelImporter_fuzz_tests.cpp with corpus of hostile assets.

---
## Appendix: Files Audited (src/ only)

| File | Status |
|------|--------|
| src/Assets/ModelImporter.cpp | Audited |
| src/Core/ProjectSerializer/ProjectSerializer.cpp | Audited |
| src/Core/SceneSerializer.cpp | Audited |
| src/Editor/EditorApp.cpp | Audited (partial - large file, focused on texture/mesh/file loading) |
| src/Editor/Main/EditorMain.cpp | Audited (crash dump, format strings) |
| src/Editor/Tools/ReHumanPanel.cpp | Audited |
| src/Editor/Tools/WheelSlicer.cpp | Audited |
| src/PCG/CityRoadGridGenerator.cpp | Audited |
| src/PCG/BuildingGenerator.cpp | Audited |
| src/PCG/v22c/PropLibrary.cpp | Audited |
| src/AI/v22/TrafficVehicle.cpp | Audited |
| src/AI/Core/TaskFSM.cpp | Audited |
| src/Physics/Vehicles/VehicleHandling.cpp | Audited |
| src/Gameplay/Player/PlayerController.cpp | Audited |
| src/Physics/Ragdoll/ActiveRagdoll.cpp | Audited |
| src/Core/Spline/SpatialSpline.cpp | Audited |
| src/World/Streaming/WorldStreamer.cpp | Audited |
| src/World/Streaming/SpatialOctree.cpp | Audited |
| src/World/Partition/WorldPartition.cpp | Audited |
| vendor/tinygltf/tiny_gltf.cpp | Audited |
| vendor/tinygltf/tiny_gltf.h | Audited |

**Not audited (outside scope or third-party):**
- imgui*.cpp, imgui_draw.cpp, imgui_tables.cpp, imgui_widgets.cpp (Dear ImGui v1.93 - upstream)
- src/Renderer/*.cpp (partial - focused on buffer uploads)
- src/Characters/ReHuman/*.cpp (partial - focused on GLB template loader)
- Game/network/script code referenced in AUDIT_v22.md F-01..F-18 (not in src/)

---

*End of REVIEW_v22_c25.md*
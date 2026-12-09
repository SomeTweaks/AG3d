# AG3D v22r C14 — Asset/Importer Security & Stability Audit Report

**Path:** `docs\REVIEW_v22_c14.md` (the only file written in this audit)
**Scope:** Read-only audit of AG3D asset/import path:
- `AG3dC++/textureManager.h` (full)
- `AG3dC++/src/Assets/ModelImporter.h` (full)
- `AG3dC++/src/Assets/ModelImporter.cpp` (full)
- Supporting reads: `WorldPartition.h/.cpp`, `LPPE.cpp/.h`, `FoliageSystem.cpp`, prior `docs/AUDIT_v22.md`
**Method:** Static source review for unvalidated sizes, out-of-bounds (OOB), integer truncation, path traversal, exception safety, double-free/OOB-free, and thread-safety issues.
**Status:** No source files modified. This document is the only file written.

---

## 1. Executive Summary

| Severity | Count | Areas |
|----------|-------|-------|
| CRITICAL | 1 | ModelImporter.cpp OBJ face-index wrap (RCE-class / OOB via negative index) |
| HIGH | 4 | textureManager.h double-ownership shallow copy; ModelImporter.cpp AGMAT negative-count resize; ModelImporter.cpp missing normal/UV bounds; WorldPartition.h StreamableAsset shallow-copy double-release |
| MEDIUM | 5 | textureManager.h upload-BufferSize overflow; ModelImporter.cpp unchecked vertex index vs vertexCount; WorldPartition.h WorldToCell int32 overflow; LPPE.cpp uint32_t truncation; FoliageSystem.cpp ClearAll/clearAll typo |
| LOW | 4 | textureManager.h missing SRV cleanup on failure; textureManager.h non-atomic uploadPending; ModelImporter.cpp GLB functions undefined; textureManager.h defaultWhiteTextureIndex dangling |
| **Total** | **14** | |

No exploit was dynamically confirmed; all findings are static-analysis results with concrete, arguable narratives. The single highest-risk defect is the ModelImporter.cpp OBJ face-parser: an attacker-controlled OBJ with `vi[i] == 0` yields `0xFFFFFFFF` as an index, which is later used as a direct array subscript with no bounds check — an out-of-bounds read/write primitive reachable via any model-import path (`.obj` files from mods, UGC, or downloaded assets).


## 2. textureManager.h — AG3dC++/textureManager.h (full read)

### T-1 (CRITICAL): TextureResource shallow-copied by std::vector — double-Release / double-free
**Lines:** 19–27 (struct), 200–201 (textures.push_back(tex)), 149–151 / 169–172 (release on failure)

TextureResource owns raw ID3D12Resource* pointers (gpuResource, uploadResource) with manual Release() in ad-hoc error paths, but the struct has no user-defined copy/move constructors or assignment operators. When textures.push_back(tex) at line 200 causes the std::vector to reallocate, every existing TextureResource is bitwise-copied: two TextureResource objects now point to the same ID3D12Resource*. When the vector is later destroyed, cleared, or reallocated again, Release() is called twice on the same COM object ? double-free / refcount corruption ? heap corruption or use-after-free. This affects every texture loaded through CreateTextureFromRaw, including defaultWhiteTextureIndex.

**Fix:** Delete copy operations and implement move semantics that null-out source pointers; or wrap ID3D12Resource* in Microsoft::WRL::ComPtr / std::unique_ptr with a COM deleter; or store std::unique_ptr<TextureResource> in the vector so the vector never moves the owning struct.

### T-2 (HIGH): CreateTextureFromRaw leaks both D3D12 resources if SRV creation fails
**Line:** 198 — device->CreateShaderResourceView(tex.gpuResource, &srvDesc, tex.srvCpuHandle);

If CreateShaderResourceView fails, the function falls through to line 200–202 (textures.push_back(tex)) without releasing tex.gpuResource or tex.uploadResource, and without throwing. Both resources leak. Unlike the vertex-buffer failure path (lines 149–151) and upload-buffer failure path (lines 169–172), there is no cleanup branch here.

**Fix:** Wrap the SRV creation in a failure branch that releases both resources, matching the existing pattern.

### T-3 (HIGH): Upload-buffer size multiplication can overflow (rowPitch * height)
**Line:** 154 — const UINT64 uploadBufferSize = (UINT64)rowPitch * height;

rowPitch is UINT and height is int. The product is computed in 64-bit, but no overflow check is performed before CreateCommittedResource with desc.Width = uploadBufferSize. If the 16384 dimension check at line 85 is ever relaxed or bypassed, an attacker-controlled texture could make rowPitch * height exceed D3D12 heap limits.

**Fix:** Add an explicit overflow/upper-bound check before creating the upload heap resource.

### T-4 (MEDIUM): Integer truncation — int width/height cast to UINT without range validation
**Lines:** 131–139 (tex.width = width; tex.height = height; then rDesc.Width = width; rDesc.Height = height;), 153 (rowPitch = (width * 4 + ...) & ...)

width and height are int parameters. width * 4 at line 153 is computed in int before the cast to UINT; a width > 536,870,911 overflows int. The <= 16384 check at line 85 bounds this today, but the check is on w/h from stbi_load, not on the width/height parameters directly.

**Fix:** Change width/height parameters to UINT or size_t; validate width > 0 && width <= D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION (16384) explicitly inside CreateTextureFromRaw; compute rowPitch in 64-bit before narrowing.

### T-5 (MEDIUM): Non-atomic uploadPending — data race in CommitPendingUploads / CommitUploadCommands
**Lines:** 26 (bool uploadPending), 114–120 (CommitPendingUploads), 205–230 (CommitUploadCommands)

uploadPending is a plain bool. CommitPendingUploads iterates textures and calls CommitUploadCommands, which reads/writes uploadPending without synchronization. If CommitPendingUploads runs on the main render thread while another thread calls CommitUploadCommands (or vice versa), this is a data race ? undefined behavior. The struct correctly uses std::atomic<bool> for isLoaded/isLoading/priority but inexplicably not for uploadPending.

**Fix:** Make uploadPending std::atomic<bool>.

### T-6 (LOW): defaultWhiteTextureIndex can dangle if textures vector is cleared
**Lines:** 40 (uint32_t defaultWhiteTextureIndex = 0;), 50 (defaultWhiteTextureIndex = CreateTextureFromRaw(...)), 104–111 (GetSrvGpuHandle)

defaultWhiteTextureIndex is a stored index into textures. If textures is ever clear()ed or elements erased, the index dangles. GetSrvGpuHandle clamps textureIndex >= textures.size() to defaultWhiteTextureIndex, then checks again — but if defaultWhiteTextureIndex >= textures.size() (e.g. after clear), it returns a null handle, masking the initialization error.

**Fix:** Document that textures must not be cleared after initialization, or store a TextureResource* handle instead of an index; assert defaultWhiteTextureIndex < textures.size() at init time.

### T-7 (LOW): GetSrvGpuHandle redundant double-check masks real errors
**Lines:** 104–111

The first if clamps textureIndex to defaultWhiteTextureIndex; the second if then returns null if still out of bounds. This masks the case where defaultWhiteTextureIndex itself is out of bounds, silently returning a null SRV instead of surfacing the initialization error.

**Fix:** Validate defaultWhiteTextureIndex < textures.size() at initialization time and fail fast if not.

---

## 3. ModelImporter.h / ModelImporter.cpp — AG3dC++/src/Assets/ModelImporter.* (full read)

### M-1 (CRITICAL): OBJ face index vi[i] == 0 wraps to 0xFFFFFFFF — OOB index with no validation
**Line:** 52 — mesh.indices.push_back(vi[i] - 1);

vi[i] is parsed by sscanf_s("%d", ...) at line 48 with no range validation. Per the OBJ spec, index 0 is invalid (OBJ indices are 1-based). vi[i] == 0 ? vi[i] - 1 ? 0xFFFFFFFF (wraps to UINT32_MAX). This value is later used as a direct subscript into mesh.vertices / cpuVertices in consumers (e.g. ModelHierarchy::LoadFromFileInternal line 1564: vertex.position = temp_pos[pi - 1]), causing an out-of-bounds read/write. Negative indices (vi[i] < 0) are also accepted and wrap similarly.

This is reachable via any .obj import — mods, UGC, downloaded assets, or crafted files — and is an OOB memory-safety defect.

**Fix:** Validate every parsed index: if (vi[i] < 1 || vi[i] > (int)verts.size()) return false; before pushing vi[i] - 1. Also validate ti and ni against temp_uv.size() / temp_norm.size().

### M-2 (HIGH): Normal/UV padding loop over-allocates and mismatches vertex count
**Lines:** 58–61

size_t expectedNormals = mesh.indices.size() / 3 * 3;  // == mesh.indices.size()
size_t expectedUVs = mesh.indices.size() / 3 * 2;
while (mesh.normals.size() < expectedNormals)
    mesh.normals.push_back({ 0.0f, 1.0f, 0.0f });

expectedNormals equals mesh.indices.size() (since /3 * 3 is a no-op for multiples of 3). This pushes normals until mesh.normals.size() == mesh.indices.size() — i.e. one normal per index, not per unique vertex. For a triangle mesh with shared vertices this over-allocates normals/UVs and produces a size mismatch with mesh.vertices (which holds unique vertices). Consumers that index mesh.normals[mesh.indices[i]] read OOB when mesh.indices[i] >= mesh.normals.size() — which happens whenever indices reference vertices beyond the padded count.

**Fix:** Pad normals/UVs to mesh.vertices.size() (unique vertex count), not mesh.indices.size(). Or track per-vertex attribute presence during parsing and emit defaults only for vertices that lack them.

### M-3 (HIGH): AGMAT loader — negative count becomes huge size_t resize (OOM / crash)
**Lines:** 147–148 — int count; f >> count; outCtx.subMaterials.resize(static_cast<std::size_t>(count));

count is read as a signed int. A negative value in a crafted .agmat file converts to a huge size_t (e.g. -1 ? SIZE_MAX), causing std::vector::resize to throw std::bad_alloc/std::length_error or attempt a multi-gigabyte allocation. No upper-bound cap, no check that the read succeeded, and no validation of subsequent per-material fields against remaining file size.

**Fix:** Reject count < 0 || count > kMaxMaterials (e.g. 4096) before resize; wrap parse loops in a checked cursor; catch std::bad_alloc/std::out_of_range at the API boundary.

### M-4 (MEDIUM): OBJ vertex/face index not validated against parsed vertex count
**Lines:** 27–29, 34–36, 41–43 (vertex/normal/UV parsing) and line 52 (face indices)

sscanf_s parses floats/ints, but no check confirms pi (position index) is within temp_pos.size() before temp_pos[pi - 1] is accessed at line 1564 in ModelHierarchy::LoadFromFileInternal (called from this importer path). The importer itself stores indices without validating they reference existing parsed data. A crafted OBJ with f 999999 999999 999999 and only 3 vertices produces mesh.indices containing 999998, which is OOB when consumed.

**Fix:** In ParseOBJ, after parsing face indices, verify vi[i] >= 1 && vi[i] <= (int)verts.size() (and similarly for ti, ni against their arrays) before storing.

### M-5 (MEDIUM): LoadAGMAT reads strings with >> — whitespace in paths silently truncates
**Lines:** 151–157 — f >> mname; f >> outCtx.subMaterials[i].slot.albedoPath >> ...;

std::ifstream::operator>> stops at whitespace. Any texture/material path containing spaces (e.g. Assets/large world/brick.png) is silently truncated, producing a wrong path and a failed load with no clear error. Also, no check that each f >> succeeded; a truncated file leaves fields uninitialized/zero.

**Fix:** Read lines and parse with a delimiter-tolerant method, or at minimum check stream state after each >> and fail on EOF/truncation.

### M-6 (LOW): LoadGLB / ConvertGLBToModelData referenced but not defined in this translation unit
**Lines:** 106–110 — if (!LoadGLB(filepath, gltf)) ... if (!ConvertGLBToModelData(gltf, outData)) ...

These functions are called but their definitions are not present in ModelImporter.cpp. If they are not linked from another translation unit, the build fails; if they exist elsewhere with different signatures, silent linking issues arise. This is a build/integration defect rather than a memory-safety bug.

**Fix:** Confirm definitions exist and are declared in ModelImporter.h (they are not declared there currently).

### M-7 (LOW): ImportModel returns true even when ParseOBJ returns false
**Line:** 88 — if (!ParseOBJ(file, mesh)) return false; — correct. But ParseOBJ itself always returns true at line 72 even if no valid data was parsed (empty file ? empty mesh ? returns true). A .obj file with only comments produces an empty mesh with no error.

**Fix:** ParseOBJ should return false if no vertices/indices were parsed, or ImportModel should check mesh.vertices.empty() after parsing.

---


## 4. Supporting asset/system findings

### W-1 (HIGH): WorldPartition::StreamableAsset — shallow copy, double-release of COM resources
**File:** AG3dC++/WorldPartition.h, lines 409–449

StreamableAsset owns ID3D12Resource* members (vertexBuffer, indexBuffer, clusterBuffer, hierarchyBuffer, visibilityBuffer) released in its virtual destructor (lines 438–444), but has no deleted copy/move operations. WorldCell::staticMeshes is std::vector<std::shared_ptr<StreamableAsset>> — shared ownership is correct — but if StreamableAsset is ever copied directly (e.g. placed in a non-pointer container or returned by value), both copies Release() the same COM pointers ? double-free.

**Fix:** Delete copy constructor/assignment; implement move semantics that null source pointers; or wrap resources in ComPtr.

### W-2 (MEDIUM): WorldPartition::WorldToCell — int32_t overflow for extreme world positions
**File:** AG3dC++/WorldPartition.cpp, line 2995

static_cast<int32_t>(std::floor(worldPos.x / m_config.cellSizeMeters)) — for very large world coordinates (e.g. > 2^31 * cellSize), the floor result exceeds int32_t range and the cast is implementation-defined/overflow. A malicious or erroneous world position can produce garbage cell coordinates, causing OOB cell lookups.

**Fix:** Clamp the result to int32_t range before casting, or validate input world positions.

### W-3 (MEDIUM): m_uploadBufferSize fixed at 256MB, m_uploadOffset never bounds-checked
**File:** AG3dC++/WorldPartition.h, lines 580–581

m_uploadBufferSize = 256 * 1024 * 1024; and m_uploadOffset = 0; are declared but no code shown checks m_uploadOffset + allocationSize <= m_uploadBufferSize before sub-allocating. If uploads exceed the buffer, subsequent writes overflow the upload heap.

**Fix:** Add bounds check in the upload allocation path; or grow the buffer / allocate per-asset.

### LPPE-1 (MEDIUM): Integer truncation — many static_cast<uint32_t>(vector::size()) without > UINT32_MAX checks
**File:** AG3dC++/LPPE.cpp, lines 1212–1213, 1215–1216, 1295–1296, 1312–1316, 1333–1336, 1343–1345, 1367–1369

mesh.vertices.size(), mesh.indices.size(), mesh.clusters.size() are cast to uint32_t for D3D12 buffer views and level ranges. If a mesh exceeds 4 billion vertices/indices, the cast truncates and D3D12 views describe the wrong range ? OOB GPU reads. The validation at LPPEGpuMesh::Upload (lines 1169–1171) checks > UINT_MAX / sizeof(...), but the earlier casts in BuildFromSubMeshes happen before that validation and can silently truncate.

**Fix:** Add size() > UINT32_MAX checks before every static_cast<uint32_t> of container sizes in the build path.

### F-1 (LOW): FoliageSystem::ClearAll calls undefined clearAll()
**File:** AG3dC++/FoliageSystem.cpp, line 716 — clearAll();

RenderEditorUI calls clearAll() (lowercase c) but the defined method is ClearAll() (uppercase C) at line 699. On case-sensitive systems this is a compile error; on Windows (case-insensitive filesystem but case-sensitive linker) it may link against nothing or call the wrong symbol. Likely a silent bug where the Remove All Foliage button does nothing.

**Fix:** Change clearAll() to ClearAll().

### F-2 (LOW): FoliageSystem::PlaceFoliage — typeId not validated against m_foliageTypes.size()
**Line:** 683–696

typeId is used at line 656 (inst.typeId = type.id; in Initialize) and 687 (inst.typeId = typeId; in PlaceFoliage) without checking typeId < m_foliageTypes.size(). An invalid typeId is stored and later used as an index into m_foliageTypes (e.g. in rendering), causing OOB.

**Fix:** Add if (typeId >= m_foliageTypes.size()) return; or validate at call sites.

---

## 5. Fix plan (file:line priority order)

| Priority | File:Line | Defect | Fix |
|----------|-----------|--------|-----|
| P0 | ModelImporter.cpp:52 | OBJ vi[i]-1 wrap to OOB | Validate 1 <= vi[i] <= verts.size() before push |
| P0 | ModelImporter.cpp:147–148 | AGMAT negative count ? huge resize | Reject count < 0 || count > kMax before resize |
| P0 | textureManager.h:200 | TextureResource shallow copy ? double-Release | Delete copy; add move semantics or ComPtr |
| P1 | ModelImporter.cpp:58–61 | Normal/UV pad to index count, not vertex count | Pad to vertices.size() |
| P1 | textureManager.h:154 | rowPitch * height no overflow check | Add upper-bound check before upload alloc |
| P1 | textureManager.h:198 | SRV creation failure leaks both resources | Add Release() branch on failure |
| P1 | WorldPartition.h:409–449 | StreamableAsset shallow copy double-release | Delete copy; implement move/ComPtr |
| P1 | textureManager.h:26 | uploadPending non-atomic ? data race | Make std::atomic<bool> |
| P2 | textureManager.h:131–139 | int?UINT truncation on width/height/rowPitch | Use UINT/size_t; validate bounds |
| P2 | WorldPartition.cpp:2995 | WorldToCell int32 overflow | Clamp before cast |
| P2 | LPPE.cpp:1212–1369 | size_t?uint32_t truncation | Add > UINT32_MAX checks |
| P2 | WorldPartition.h:580–581 | m_uploadOffset never bounds-checked vs 256MB | Add check before sub-allocation |
| P3 | FoliageSystem.cpp:716 | clearAll() typo vs ClearAll() | Rename call to ClearAll() |
| P3 | FoliageSystem.cpp:687 | typeId not validated vs m_foliageTypes.size() | Add bounds check |

---

## 6. Recommended new tests (v22r_c14_tests.cpp)

Per the algorithm, tests go to a NEW v22r_c14_tests.cpp only. Suggested coverage:

1. textureManager.h — CreateTextureFromRaw with width=1,height=1 verifies defaultWhiteTextureIndex < textures.size(); call CommitPendingUploads twice to catch double-release (under ASan/_CrtSetDbgFlag); verify GetSrvGpuHandle(out_of_range_index) returns the white-texture handle, not null.
2. ModelImporter.cpp — Parse an OBJ containing f 0 0 0 and assert load failure (not OOB); parse an OBJ with f 999999 999999 999999 and assert failure; parse an AGMAT with count = -1 and assert graceful failure (no bad_alloc crash).
3. WorldPartition.h — Construct StreamableAsset copies and assert no double-Release (track Release count via mock ID3D12Resource); call WorldToCell with worldPos.x = 1e20f and assert clamped/valid int32_t result.
4. LPPE.cpp — Build an LPPE mesh with > UINT32_MAX vertices (mocked) and assert the build throws before truncating.
5. FoliageSystem.cpp — Call ClearAll() via the UI button path and assert m_instances.empty(); call PlaceFoliage with typeId = UINT32_MAX and assert no crash/OOB.

---

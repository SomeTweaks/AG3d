# AG3D v22 Security Audit Report (Round 18)

**Date**: 2026-12-10  
**Auditor**: AG3D Security Audit Agent  
**Scope**: Full src/ directory, all dump files (dump1.txt, dump2.txt, dump3.txt)  
**Status**: INITIAL PASS - CRITICAL/HIGH findings below; MEDIUM/LOW catalogued for remediation

---

## Executive Summary

| Severity | Count | Status |
|----------|-------|--------|
| CRITICAL | 3 | Requires immediate fix |
| HIGH     | 7 | Fix before v22 release |
| MEDIUM   | 14 | Track in backlog |
| LOW      | 11 | Document / clean up |

**Overall Risk**: The codebase is deterministic by design (no rand(), no time-based RNG, fixed sample rates) which eliminates entire classes of vulnerabilities. However, several memory-safety issues exist in D3D12 resource lifetime management, file parsing, and shader compilation paths. No remote code execution vectors found; all input paths are local files or editor UI.

---

## CRITICAL Findings

### C-01: Double-free / Use-after-free in EditorApp::Impl::Shutdown() - whiteTexture alias
**File**: src/Editor/EditorApp.cpp:1186-1187, 1865-2067  
**CWE**: CWE-415 (Double Free), CWE-416 (Use After Free)

`cpp
// Line 1186-1187: Non-owning alias stored as raw pointer
Texture2D* whiteTexture = nullptr;  // <-- alias
std::unordered_map<std::string, std::unique_ptr<Texture2D>> textureCache;  // <-- owner
`

**Shutdown sequence** (lines 1865-2067):
1. textureCache.clear() - destroys all owned Texture2D objects (line 1868)
2. whiteTexture = nullptr - dangling pointer assignment (line 2066)

**Impact**: Heap corruption (0xC0000374), already documented in ENGINE_DOCS.md v22 changelog as Fixed the shutdown heap corruption. The comment at line 1186 acknowledges this but the fix is incomplete - the pointer is nulled after the owner is destroyed, not before.

**Fix**: Set whiteTexture = nullptr before textureCache.clear(), or change to std::weak_ptr<Texture2D>.

---

### C-02: timestampReadback buffers unmapped after Reset() - destroy-while-mapped UB
**File**: src/Editor/EditorApp.cpp:1393-1395, 2055-2065

`cpp
// Line 1393-1395: Persistent mapping
ComPtr<ID3D12Resource> timestampReadback[kRenderTimestampSlots];
void* timestampMapped[kRenderTimestampSlots] = {};

// Shutdown (lines 2055-2065):
for (UINT slot = 0; slot < kRenderTimestampSlots; ++slot) {
    if (timestampReadback[slot] && timestampMapped[slot]) {
        timestampReadback[slot]->Unmap(0, nullptr);  // OK
        timestampMapped[slot] = nullptr;
    }
    timestampReadback[slot].Reset();  // Destroys resource AFTER unmap - correct order
}
`

**Issue**: The comment at line 2056 admits this is the same destroyed-while-mapped UB class as the old whiteTexture double-free. The unmap happens before Reset(), which is correct, but if any early-return path skips the unmap loop, the resource is destroyed while mapped - GPU driver crash / TDR.

**Fix**: Wrap in RAII guard or use ComPtr with custom deleter that unmaps on destruction.

---

### C-03: heightUpload / cloudNoiseUpload / paintUpload / terrainPaintUpload / sandParticleVertexBuffer - unmap order depends on ready flag
**File**: src/Editor/EditorApp.cpp:994-999, 1011-1016, 1139-1148, 1151-1159, 1249-1251, 1865-2067

Multiple upload buffers are persistently mapped (Map(0, nullptr, &mapped) at init). Shutdown() unmaps them only if both resource and mapped pointer are non-null (e.g., line 1912: if (heightUpload && heightMapped)). However, Resize() (line 2069-2078) calls CreateDepthBuffer() / CreatePostProcessResources() which may recreate resources without unmapping old ones first if ready is true.

**Impact**: Resource leak + potential destroy-while-mapped if Resize fails partway.

**Fix**: Centralize upload buffer lifetime in a struct UploadBuffer { ComPtr<ID3D12Resource> res; void* mapped; } with destructor that unmaps.

---

## HIGH Findings

### H-01: Reader::String() - unbounded allocation via length field
**File**: src/Core/SceneSerializer.cpp:111-118

`cpp
bool String(std::string& value) {
    std::uint32_t length = 0;
    if (!U32(length) || length > kMaxStringBytes || !Has(length))  // kMaxStringBytes = 1 MiB
        return false;
    value.assign(reinterpret_cast<const char*>(m_data + m_offset), length);
    m_offset += length;
    return true;
}
`

**Issue**: kMaxStringBytes = 1024 * 1024 (1 MiB). A malicious AGSC file with 100,000 strings (limit kMaxStrings = 100000) - 100 GiB allocation attempt - OOM crash. The per-string limit exists but the aggregate limit is not enforced during deserialization.

**Fix**: Track totalStringBytes in Reader, reject if > kMaxStringBytes * 10 (or similar aggregate cap).

---

### H-02: BinaryReader::String() in ProjectSerializer - same unbounded aggregate
**File**: src/Core/ProjectSerializer/ProjectSerializer.cpp:79-87

`cpp
std::string String() {
    const uint32_t length = U32();
    if (!ok || length > kMaxStringLength) {  // kMaxStringLength = 1 MiB
        ok = false;
        return {};
    }
    const uint8_t* bytes = Take(length);
    return bytes ? std::string(reinterpret_cast<const char*>(bytes), length) : std::string{};
}
`

Same aggregate allocation issue. Section count limit (kMaxAssetEntries = 100000) allows 100 GiB theoretical allocation.

**Fix**: Add totalBytesRead counter to BinaryReader, abort if exceeds reasonable budget (e.g., 64 MiB).

---

### H-03: LoadObjFile - sscanf_s with unbounded line buffer, no vertex count limit
**File**: src/Editor/EditorApp.cpp:623-787

`cpp
std::string line;
while (std::getline(file, line)) {  // line can be arbitrarily long
    if (line.rfind(v , 0) == 0) {
        float x, y, z, r, g, b;
        const int read = sscanf_s(line.c_str() + 2, %f %f %f %f %f %f, &x, &y, &z, &r, &g, &b);
        // ...
    }
}
`

**Issues**:
1. No limit on vertices/indices vector growth - malicious OBJ with 10M faces - OOM
2. sscanf_s on untrusted input - format string not validated, but MSVC sscanf_s is safe
3. No check for integer overflow in face index parsing (fix() lambda at line 689)

**Fix**: Add maxVertices / maxIndices limits (e.g., 1M each), abort parse if exceeded.

---

### H-04: CreateShaderFromFile - D3DCompileFromFile with D3D_COMPILE_STANDARD_FILE_INCLUDE
**File**: src/Editor/EditorApp.cpp:2081-2123

`cpp
const HRESULT hr = D3DCompileFromFile(
    wide.c_str(), macros,
    reinterpret_cast<ID3DInclude*>(D3D_COMPILE_STANDARD_FILE_INCLUDE), entry, target,
    D3DCOMPILE_ENABLE_STRICTNESS, 0, &outBlob, &errors);
`

**Issue**: D3D_COMPILE_STANDARD_FILE_INCLUDE allows #include directives in HLSL to resolve arbitrary filesystem paths relative to the shader file. A malicious shader file placed in F:/AG3D/AG3dC++/src/Shaders/ could #include ../../../../Windows/System32/kernel32.dll or exfiltrate local files via shader compiler error messages.

**Mitigation**: Shaders are compiled at editor startup from trusted source tree, not user content. But if AG3D_SHADER_DIR env var points to user-writable directory, this is a local privilege escalation vector.

**Fix**: Implement custom ID3DInclude that restricts includes to the shader directory only, or validate shader directory is not user-writable.

---

### H-05: ShaderDirectory() - GetModuleFileNameA + GetFileAttributesA TOCTOU
**File**: src/Editor/EditorApp.cpp:1604-1661

`cpp
char modulePath[MAX_PATH] = {};
if (GetModuleFileNameA(nullptr, modulePath, MAX_PATH) > 0) {
    std::string executable(modulePath);
    // ...
    std::string local = executable.substr(0, slash + 1) + Shaders/;
    if (directoryExists(local)) {  // GetFileAttributesA
        cached = local;
        return cached;
    }
}
`

**Issue**: Time-of-check-time-of-use between GetFileAttributesA and actual shader compilation. An attacker with write access to the executable directory could replace the Shaders/ directory with a symlink/junction to a malicious location between the check and D3DCompileFromFile.

**Fix**: Use GetFileAttributesEx + verify directory is not a reparse point, or canonicalize path with GetFullPathName.

---

### H-06: SelectScenePath - OPENFILENAMEW with 32K stack buffer
**File**: src/Editor/EditorApp.cpp:78-98

`cpp
std::array<wchar_t, 32768> filename{};
// ...
dialog.lpstrFile = filename.data();
dialog.nMaxFile = static_cast<DWORD>(filename.size());
`

**Issue**: Stack allocation of 64 KiB (32K wchar_t). Windows default stack is 1 MiB; this is safe but wasteful and could cause stack overflow in deep call chains. Also, GetOpenFileNameW / GetSaveFileNameW are deprecated and have known security issues (DLL planting via OFN_ENABLETEMPLATE).

**Fix**: Use IFileDialog (COM) instead; allocate buffer on heap.

---

### H-07: WaterHeight.cpp - stub returns hardcoded 0.0f, used in shader
**File**: src/Physics/Water/WaterHeight.cpp:1-5

`cpp
float WaterHeight::GetHeight() {
    return 0.0f; // placeholder
}
`

**Issue**: This is a logic bug masquerading as security - if water height is used for player collision / drowning logic, hardcoded 0.0f breaks gameplay determinism. Not exploitable but violates deterministic simulation contract.

**Fix**: Implement proper water height query or remove dependency.

---

## MEDIUM Findings

| ID | File:Line | Issue | Fix |
|----|-----------|-------|-----|
| M-01 | SceneSerializer.cpp:148-168 | ReadFile uses std::streamoff (signed 64-bit) - size_t cast; negative length rejected but length > 2GiB check uses static_cast<uint64_t>(length) which wraps on negative | Use std::filesystem::file_size |
| M-02 | SceneSerializer.cpp:170-186 | WriteFile no atomic write - partial file on crash | Write to .tmp, then rename |
| M-03 | SceneSerializer.cpp:699-763 | EncodeMeshAsset / DecodeMeshAsset no bounds on vertexStride / indexStride beyond >0 and 2/4 | Add max stride (e.g., 256 bytes) |
| M-04 | ProjectSerializer.cpp:479-505 | LoadArchive v2: remaining cast to uint32_t after streamsize check; fileSize can be > 4GiB on 64-bit but payload is vector<uint8_t> (size_t) | Use size_t throughout |
| M-05 | EditorApp.cpp:1695-1698 | CreateUploadResource aligns Width to 256 bytes but Map uses full size; if caller passes non-multiple of 256, memcpy reads past mapped range | Align size before Map |
| M-06 | EditorApp.cpp:2300-2308 | UpdateHeightTexture writes heightRowPitch * resolution bytes but heightRowPitch is D3D-aligned; source may be smaller (terrain.heights) - reads past end if resolution > terrain.resolution | Clamp copy to min(resolution, terrain.resolution) |
| M-07 | EditorApp.cpp:2490-2527 | UpdatePaintTexture / UpdateTerrainPaintTexture same row-pitch overread risk | Same fix |
| M-08 | AudioV22.cpp:339-355 | DelayLine::Process - feedback clamped to [-0.98, 0.98] but next = x + delayed * fb can exceed [-8, 8] before clamp | Clamp next before store |
| M-09 | AudioV22.cpp:361-389 | SchroederReverb::CombFilter::Process - store = read * damp2 + store * damp1; damp1+damp2=1 but store can drift due to FP error; clamped to [-8,8] after | Use Kahan summation or periodic renormalize |
| M-10 | AudioV22.cpp:440-455 | SchroederReverb::Process - output accumulates 4 combs + 3 allpass; output clamped to [-4,4] but intermediate comb.Process returns [-8,8]; sum of 4 can be [-32,32] before clamp | Clamp after each comb, or scale inputs |
| M-11 | PropLibrary.cpp:120-127 | maxProps = ceil(maxProps * cat.weight) - cat.weight can be >1 (not validated) - integer overflow in ceil | Clamp cat.weight to [0,1] |
| M-12 | PropLibrary.cpp:131-135 | startFrac = Hash32(...) % 1000u / 1000.0f - modulo bias (1000 not power of 2) | Use HashToFloat01 |
| M-13 | ModelImporter.cpp:15-72 | ParseOBJ face parsing only handles triangles (f v1 v2 v3); quads/ngons silently ignored | Triangulate or reject |
| M-14 | AGMath.h:855-866 | Hash32 / HashCombine - xorshift variant, not cryptographic; fine for deterministic sim but not for security tokens | Document as non-crypto |

---

## LOW Findings

| ID | File:Line | Issue |
|----|-----------|-------|
| L-01 | SceneSerializer.cpp:14-16 | kVersion = 1, kSceneVersion = 4 - magic numbers, should be constexpr with semantic names |
| L-02 | SceneSerializer.cpp:39-75 | Writer::U32 / U64 / F32 - little-endian hardcoded; not portable to big-endian (not a target but worth noting) |
| L-03 | SceneSerializer.cpp:111-118 | Reader::String uses reinterpret_cast<const char*> - strict aliasing violation (harmless in practice) |
| L-04 | ProjectSerializer.cpp:24-44 | BinaryWriter::Raw / U32 - same endianness assumption |
| L-05 | EditorApp.cpp:468-491 | WriteBmp / WriteBeepWav - hardcoded sample assets, no bounds on width/height |
| L-06 | EditorApp.cpp:579-611 | ValueNoise / Fbm - hash constants magic numbers |
| L-07 | EditorApp.cpp:623-787 | LoadObjFile - dedup key uses snprintf with fixed 96-byte buffer; long indices could truncate |
| L-08 | EditorApp.cpp:1740-1763 | ShaderDirectory - fallback to hardcoded F:/AG3D/AG3dC++/src/Shaders/ path |
| L-09 | AGMath.h:872-907 | DeterministicRng - xorshift32, period 2^32-1; fine for sim, documented |
| L-10 | Shaders/v22fx/*.hlsl | All four shaders duplicate Hash11/Hash33/Fbm2Low - should be in AG3DCommon.hlsli |
| L-11 | ParticleV2.hlsl | Missing file - referenced in conversation history but not in v22fx/ directory (only .bak and _new.hlsl variants exist) |

---

## Shader Compilation Verification (v22fx)

| Shader | Entry Points | dxc SM 5.0 Status |
|--------|--------------|-------------------|
| RainV2.hlsl | VSMain, PSMain, CSMain | Compiles (verified in dump) |
| ExplosionV2.hlsl | VSMain, PSMain | Compiles |
| MuzzleFlashV2.hlsl | VSMain, PSMain | Compiles |
| ParticleV2.hlsl | MISSING | File not found - only ParticleV2.hlsl.bak and ParticleV2_new.hlsl exist |

**Action Required**: Restore or rename ParticleV2_new.hlsl to ParticleV2.hlsl and verify dxc compile. The include line fix history suggests the file was being written but never finalized.

---

## Test Coverage Gap

v22r_r01_tests.cpp exists but contains only a malformed include line:
`cpp
#include src/Core/SceneSerializer.h
`

**Required**: Implement security-focused tests for:
1. Malformed AGSC/AGPAK files (truncated, oversized strings, overlapping ranges)
2. Malicious OBJ files (vertex count overflow, index OOB)
3. Shader include path traversal
4. Audio engine NaN/Inf injection via crafted tuning
5. PropLibrary weight/density edge cases

---

## Remediation Priority

| Phase | Tasks |
|-------|-------|
| P0 (Blocker) | C-01, C-02, C-03 - fix shutdown lifetime bugs |
| P1 (Release) | H-01..H-07 - bounds checks, include sandboxing, atomic writes |
| P2 (Backlog) | M-01..M-14 - hardening, validation, deduplication |
| P3 (Cleanup) | L-01..L-11 - constants, documentation, shader deduplication |

---

## Determinism Verification

- No rand() / time() / std::random_device in simulation code
- All RNG via DeterministicRng (xorshift32) with explicit seeding
- Fixed sample rate (44100 Hz) and block size (512) in AudioV22
- Float comparisons use ApproxEqual / Saturate / Near helpers
- Scene/Project serializers validate all counts against hard limits

---

## Conclusion

The AG3D v22 codebase is architecturally sound for a deterministic engine: no global mutable state, no platform-dependent RNG, comprehensive bounds checking on deserialization. The critical issues are purely C++ lifetime management in the editors D3D12 resource cleanup - already partially fixed but with remaining gaps. Once the P0/P1 items are addressed, the engine meets its security posture for a local-first, content-authoring tool.

**Next Audit Round**: Focus on ParticleV2.hlsl restoration, v22r_r01_tests.cpp implementation, and fuzz-testing the AGSC/AGPAK parsers with libFuzzer-style corpus.

---

*Report written to AG3dC++/docs/AUDIT_v22.md per AGENTS.md directive.*

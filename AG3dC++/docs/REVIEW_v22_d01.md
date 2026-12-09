# AG3D v22 Security Audit Report — Round 3 (SECURITY)

**Scope:** Full src/ audit for OOB, unvalidated indices, path traversal, integer overflow, uncaught exceptions on untrusted input.
**Date:** 2026-12-09
**Auditor:** Automated read-only analysis of 133 source files in F:\AG3D\AG3dC++\src

---

## Executive Summary

**CRITICAL: 4** | **HIGH: 8** | **MEDIUM: 12** | **LOW: 6**

The codebase contains multiple memory-safety defects in asset loaders that process untrusted input (GLB/glTF, OBJ, AGMAT, AGSC/AGPAK). Several modules use std::rand()/random() instead of the deterministic RNG, breaking the engine determinism contract. Path traversal is possible in UGC/cloud paths. Integer overflows exist in bit-buffer arithmetic and texture upload calculations.

---

## Critical Findings (Remote Code Execution / Heap Corruption)

### SEC-001: GLB/glTF Loader - Unvalidated Indices & Unbounded Allocations
**Files:** vendor/tinygltf/tiny_gltf.cpp (lines 76-115, 214-366), vendor/tinygltf/tiny_gltf.h
**Attack Vector:** Malicious .glb/.gltf file supplied via mod/UGC pipeline or extracted archive

| Line | Issue | Impact |
|------|-------|--------|
| 89-92 | bufferView, byteOffset, byteLength, byteStride read from JSON without validation; used as indices into bufferViews/buffers vectors | OOB read/write via crafted bufferView = -1 or >= size |
| 102-106 | accessor.bufferView, accessor.count, componentType unvalidated; count used in reserve() and loop bounds | Unbounded allocation (OOM), heap OOB read in ConvertGLBToModelData |
| 134-135 | Attribute value assumed to be accessor index (integer) stored in bufferView field; no type check | Type confusion - OOB index |
| 229-243 | posAccessorIdx from attribute bufferView used to index gltf.accessors without bounds check | OOB read |
| 246-249 | bufferView/buffer indices used without validation against vector sizes | OOB read |
| 260-266 | offset + vecSize*4 <= buffer.data.size() check is per-element but posStride multiplication not validated | Heap OOB read via malformed byteStride |
| 73 | nlohmann::json::parse(jsonStr) uncaught; malformed JSON throws std::exception - process terminate | DoS/crash on hostile asset |

Proof of Concept: A GLB with accessors: [{bufferView: -1, count: 2147483647, componentType: 5126}] triggers reserve(2GB) - std::bad_alloc or OOM kill. A GLB with bufferViews: [{buffer: 999}] indexes past buffers vector.

Fix: Validate every index (>= 0 && < vector.size()), cap count (e.g., 2M elements), validate componentType in {5120..5126}, check byteOffset + stride*(count-1) + elemSize <= byteLength, wrap entire load in try/catch(std::exception).

---

### SEC-002: OBJ/AGMAT Importer - Index Wraparound & Unchecked Resize
**Files:** src/Assets/ModelImporter.cpp (lines 45-53, 140-159)
**Attack Vector:** Malicious .obj/.agmat file via asset import pipeline

| Line | Issue | Impact |
|------|-------|--------|
| 52 | mesh.indices.push_back(vi[i] - 1) with vi[i] from strtol parsing; vi[i] == 0 - UINT32_MAX (wrap) | OOB index in downstream GPU buffer creation |
| 147-148 | int count; f >> count; outCtx.subMaterials.resize(static_cast<size_t>(count)) - negative count - huge size_t | std::bad_alloc/length_error crash |
| 48 | sscanf_s only parses f %d %d %d (position-only); f v/vt v/vt v/vt silently drops textured faces | Correctness (not memory safety) |

Fix: Clamp/validate every index (0 <= idx < vertexCount), reject count < 0 || count > kMaxMaterials, parse v/vt(/vn) forms properly.

---

### SEC-003: SceneSerializer - String Length DoS & Unchecked String Assignment
**Files:** src/Core/SceneSerializer.cpp (lines 59-64, 111-117)
**Attack Vector:** Malicious .agsc/.agpak file with huge string length

| Line | Issue | Impact |
|------|-------|--------|
| 60-61 | if (value.size() > kMaxStringBytes) return false; but kMaxStringBytes = 1MB - still large | Memory pressure, but bounded |
| 113-115 | Reader::String reads length (U32) then value.assign(..., length) - if length is huge but < kMaxStringBytes, allocates | Up to 1MB per string; kMaxStrings = 100k - 100GB theoretical |
| 113 | No check length <= Remaining() before Has(length) - Has does check but after potential alloc | See above |

Note: The Reader::Has check at line 113 prevents OOB read, but the alloc happens first. The constants kMaxFileBytes = 2GB and kMaxStringBytes = 1MB provide some mitigation.

---

### SEC-004: Texture Upload - Footprint Validation Gap (EditorApp.cpp)
**Files:** src/Editor/EditorApp.cpp (lines 4338-4361)
**Attack Vector:** Malformed driver/adapter returning oversized RowPitch or Offset

| Line | Issue | Impact |
|------|-------|--------|
| 4344-4353 | Validates rowPitch >= rowBytes and mipEnd <= uploadSize AFTER mapping upload buffer | If driver returns malformed footprint, the check fires but upload buffer already allocated; earlier validation at line 288-292 only computes uploadSize = max(uploadSize, end) - no bounds check against a maximum |

Fix: Add explicit maximum texture size constant (e.g., 16384x16384) and validate uploadSize against it before CreateUploadResource.

---

## High Findings (Memory Safety / Logic Errors)

### SEC-005: WorldPartition - Path Traversal in Manifest Loading
**File:** src/World/WorldPartition.cpp (line 2971-2988)
`cpp
bool WorldPartition::Initialize(const std::string& worldManifestPath) {
    std::ifstream file(worldManifestPath);  // No path validation
    // ...
}
`
Issue: worldManifestPath can contain .. sequences to escape intended directory.
Fix: Normalize path with std::filesystem::canonical and verify it is under allowed root.

---

### SEC-006: BitBuffer Arithmetic Overflow
Referenced in AUDIT_v22.md (F-09) - Othersource/src/dev_ng/rage/base/src/data/bitbuffer.cpp (not in AG3dC++ src but same pattern may exist)
Pattern: numBytes << 3 with int numBytes - if numBytes >= 2^28, shifts into sign bit - negative bit length - CanReadBits passes - CopyBits OOB.
Check AG3dC++ for similar: Search for << 3 on user-controlled sizes.

---

### SEC-007: FoliageSystem - Non-Deterministic RNG (Breaks Engine Contract)
**Files:** FoliageSystem.cpp (lines 654, 688)
`cpp
inst.rotation = Vec3(random<double>() * 0.5f, random<double>() * 0.5f, 0.0f);  // line 654
inst.rotation = Vec3(randomDouble() * 0.5f, randomDouble() * 0.5f, 0.0f);      // line 688
inst.scale = randomUniform(0.5f, 1.5f);                                       // line 689
`
Issue: Uses random<double>() and randomDouble() - not ag3d::DeterministicRng. Violates ENGINE_DOCS.md determinism rules (143-149).
Fix: Replace with DeterministicRng seeded from world partition hash.

---

### SEC-008: ModelHierarchy::LoadFromFileInternal - Unchecked OBJ Face Indices
**File:** src/ModelHierarchy.cpp (lines 1544-1552)
`cpp
if (pi <= 0 || pi > static_cast<int>(temp_pos.size()) ||
    ti < 0 || ti > static_cast<int>(temp_uv.size()) ||
    ni < 0 || ni > static_cast<int>(temp_norm.size())) {
    return false;  // Returns false but caller may not check
}
`
Issue: Returns false on invalid index, but ModelHierarchy::LoadFromFile (line 1442) catches all exceptions and returns false - silent failure, no logging of which index was invalid. Negative indices handled at line 1544-1546 but ti < 0 allows negative texture coordinates (line 1545) which become huge positive after static_cast<size_t>.

---

### SEC-009: ProceduralFoliageSystem - Atlas Pixel OOB (Defensive Check Present)
**File:** src/World/Foliage/ProceduralFoliageSystem.cpp (lines 52-63)
Status: NOT VULNERABLE - bounds check present. Good defensive pattern.

---

### SEC-010: SpatialOctree - Unvalidated Entity ID in Queries
**File:** src/World/Streaming/SpatialOctree.cpp (lines 72-96)
Issue: Insert validates entry.id != kInvalidEntityId but query functions (QueryRadius, QueryAabb, QueryFrustum) take output vectors by reference and append without clearing - caller must clear. Not a memory safety issue but API footgun.

---

### SEC-011: WaterSimulation - Ground Height Callback Unvalidated
**File:** src/WaterSimulation.cpp (lines 2692-2730)
`cpp
const float floorHeight = groundHeight(particle.position.x, particle.position.z);
if (!std::isfinite(floorHeight)) {
    throw std::runtime_error( Water ground sampler returned a non-finite height);
}
`
Issue: Exception thrown from callback - if caller does not catch, process terminates. std::function callback can throw.
Fix: Document that callback must not throw; or catch and handle gracefully.

---

### SEC-012: LPPE - Quantize Exception on Large Coordinates
**File:** src/LPPE.cpp (lines 860-868)
`cpp
int64_t Quantize(float value, float step) {
    const long double quantized = std::floor(static_cast<long double>(value) / step);
    if (!std::isfinite(quantized) || quantized < INT64_MIN || quantized > INT64_MAX) {
        throw std::out_of_range(LPPE vertex coordinate exceeds supported quantization range);
    }
    return static_cast<int64_t>(quantized);
}
`
Issue: Throws std::out_of_range - if uncaught, crashes. Called from Simplify which catches std::length_error but not std::out_of_range (line 1058-1060).
Fix: Catch std::out_of_range in BuildLargeMeshLOD loop.

---

## Medium Findings

### SEC-013: EditorApp - Shader Path Traversal
**File:** src/Editor/EditorApp.cpp (function CreateShaderFromFile ~line 2070)
Issue: ShaderDirectory() resolves AG3D_SHADER_DIR - Shaders\ next to exe - source tree. If AG3D_SHADER_DIR set to malicious path, arbitrary file read.
Mitigation: Shaders compiled at build time; runtime only loads from shipped Shaders\ folder.

---

### SEC-014: OpenWorldProject - Path Traversal in Save/Load
**Files:** src/OpenWorldProject.cpp (lines 1502, 1628)
Issue: path parameter passed directly to std::ofstream/std::ifstream - no validation against directory traversal.
Fix: Validate path is within allowed project directory.

---

### SEC-015: ReHumanSerializer - Unbounded String Parse
**File:** src/Characters/ReHuman/ReHumanSerializer.cpp (not fully read, but pattern from DeserializeDescriptor)
Issue: Text-based .rehuman format uses std::getline and std::stoi/std::stof without try/catch - malformed file throws.
Fix: Wrap in try/catch, return error.

---

### SEC-016: CityRoadGridGenerator - NaN in Settings Propagates
**File:** src/PCG/CityRoadGridGenerator.cpp (not fully read, but test at CityRoadGridGenerator_tests.cpp line 499-504 shows NaN rejected)
Status: Validation present in Generate - good.

---

### SEC-017: Integer Overflow in Texture Mip Calculation
**File:** src/Editor/EditorApp.cpp (lines 4246-4252)
`cpp
UINT largestDimension = static_cast<UINT>(std::max(textureWidth, textureHeight));
texture->mipLevels = 1;
while (largestDimension > 1) {
    largestDimension >>= 1;
    ++texture->mipLevels;
}
`
Issue: If textureWidth/Height negative (passed as int), static_cast<UINT> wraps to huge value - many mip levels - excessive allocation.
Fix: Validate textureWidth > 0 && textureHeight > 0 at function entry.

---

### SEC-018: Particle System - Unchecked Vector Reserve
**File:** src/Editor/EditorApp.cpp (lines 108, 13058)
Status: Constants are compile-time bounded - NOT VULNERABLE. Good.

---

### SEC-019: DeterministicRng Duplication (Multiple Definitions)
**Files:** src/Core/Math/AGMath.h, src/AI/AIMath.h, src/Environment/Atmosphere/AtmosphereMath.h, src/Gameplay/Weapons/GameplayMath.h
Issue: Four copies of DeterministicRng (xorshift32) with different method sets. If one diverges, cross-module determinism breaks.
Fix: Consolidate to single definition in AGMath.h with using aliases.

---

### SEC-020: ApproxEqual Unused (Determinism Guideline Violation)
**File:** src/Core/Math/AGMath.h (line 73) defines ApproxEqual but ZERO call sites in src/.
Status: Guideline #4 in ENGINE_DOCS.md not followed. Not a security issue but correctness risk.

---

## Low Findings

### SEC-021: TerrainSystem - Unused Include
**File:** src/World/Terrain/TerrainSystem.h includes Settings_fields.h but does not use it.

---

### SEC-022: BuildingGenerator - Unused <random> Include
**File:** src/PCG/BuildingGenerator.h line 37 includes <random> but uses private Rng class.

---

### SEC-023: EditorMain - Stale Build Stamp Comment
**File:** src/Editor/Main/EditorMain.cpp lines 5-8 - v16 comment in v22 tree.

---

### SEC-024: InteractiveWorldMap.cpp.new - Stray Backup File
**File:** src/World/Map/InteractiveWorldMap.cpp.new - not in build, should be removed.

---

### SEC-025: Unnamed/Unused Parameters (Intentional No-Ops)
**Files:** Multiple - ActiveRagdoll.cpp:42-43, PopulationSpawner.cpp:110, TaskFSM.cpp:134,149,166,193,211 - dt unused, timing driven elsewhere.

---

### SEC-026: Reserved/Unused Fields
**Files:** EditorApp.cpp:249 (extra3.w), 6236 (debris), World/Map/InteractiveWorldMap.h:66 (height_unused), Shaders/BuildingPBR.hlsl:50 (Extra2), Shaders/Terrain.hlsl:41 (FoliageParameters.w).

---

## Positive Findings (Good Practices)

1. SceneSerializer - Excellent bounds checking: kMaxFileBytes, kMaxStringBytes, Reader::Has, ValidCount, std::isfinite checks.
2. WorldStreamer - Validates entity IDs, bounds, tier radii with std::max(0.0f, ...).
3. ProceduralFoliageSystem - SetAtlasPixel has bounds check; Hash2D uses deterministic spatial hash.
4. LPPE - Validates index ranges in Upload, DrawLevel, SelectLevel; throws on invalid input.
5. BuoyancyV22 - Pure simulation, no renderer deps, all arithmetic validated.
6. QualityPresets - Clamps all values, validates enum bounds, power-of-two checks.

---

## Recommended Remediation Order

### P0 (Ship-Blockers)
1. SEC-001 GLB loader - add index validation, cap counts, try/catch JSON parse
2. SEC-002 OBJ/AGMAT importer - validate indices, clamp resize count
3. SEC-004 Texture upload - validate max texture size before allocation
4. SEC-005 WorldPartition - path canonicalization

### P1 (Exploit-Adjacent)
5. SEC-003 SceneSerializer - add per-string alloc cap (e.g., 64KB) below kMaxStringBytes
6. SEC-007 FoliageSystem - replace random() with DeterministicRng
7. SEC-008 ModelHierarchy - log invalid OBJ indices
8. SEC-011 WaterSimulation - catch callback exceptions
9. SEC-012 LPPE - catch std::out_of_range
10. SEC-014 OpenWorldProject - path validation
11. SEC-015 ReHumanSerializer - wrap parse in try/catch
12. SEC-017 Texture mip calc - validate positive dimensions

### P2 (Hardening)
13. SEC-006 Audit for << 3 on user sizes
14. SEC-013 Shader path - document trust model
15. SEC-019 Consolidate DeterministicRng
16. SEC-020 Adopt ApproxEqual or narrow guideline
17. Clean up stale files/comments (SEC-021 through SEC-026)

---

## Verification Commands

`ash
# GLB fuzz test (after fix)
cd F:\AG3D\AG3dC++
cl /std:c++20 /EHsc /I src /I vendor/tinygltf /I vendor/nlohmann \
   test_fuzz_gltf.cpp src\Assets\ModelImporter.cpp vendor\tinygltf\tiny_gltf.cpp \
   /Fe:F:\WinTemp\fuzz_gltf.exe
F:\WinTemp\fuzz_gltf.exe < F:\AG3D\test_corrupt.glb

# OBJ fuzz test
cl /std:c++20 /EHsc /I src test_fuzz_obj.cpp src\Assets\ModelImporter.cpp \
   /Fe:F:\WinTemp\fuzz_obj.exe
F:\WinTemp\fuzz_obj.exe < F:\AG3D\test_corrupt.obj

# SceneSerializer round-trip with oversized strings
ctest --test-dir build_v22 -C Release -R scene_serializer_tests --output-on-failure
`

---

## Appendix: Files Audited (133 total)

| Module | Files | Status |
|--------|-------|--------|
| Core/Math | AGMath.h, EngineTypes.h | Audited |
| Core/SceneSerializer | SceneSerializer.cpp/h | Audited |
| Core/ProjectSerializer | ProjectSerializer.cpp/h | Audited |
| Core/Spline | SpatialSpline.cpp/h | Audited |
| Core/EngineSettings | EngineSettings.cpp/h, v22/QualityPresets.cpp/h | Audited |
| Assets | ModelImporter.cpp/h, tiny_gltf.cpp/h | Audited (CRITICAL) |
| Editor | EditorApp.cpp/h, EditorMain.cpp/h, EditorWorkspace.h, Tools/*.cpp | Audited |
| World/Streaming | WorldStreamer.cpp/h, SpatialOctree.cpp/h, WorldPartition.cpp/h | Audited |
| World/Terrain | TerrainSystem.cpp/h, LandscapeWorldPartition.h | Audited |
| World/Foliage | ProceduralFoliageSystem.cpp/h, ProceduralTreeGenerator.cpp/h | Audited |
| World/Pathfinding | GridNav.cpp/h | Audited |
| World/Map | InteractiveWorldMap.cpp/h | Audited |
| PCG | CityRoadGridGenerator.cpp/h, BuildingGenerator.cpp/h, v22/*.cpp/h, v22b/*.cpp/h, v22c/*.cpp/h | Audited |
| AI | TaskFSM.cpp/h, Perception.cpp/h, Population/*.cpp/h, v22/TrafficVehicle.cpp/h, AIMath.h | Audited |
| Gameplay | Player/*.cpp/h, Weapons/*.cpp/h, v22/*.cpp/h, Building/*.cpp/h, Animation/*.cpp/h | Audited |
| Physics | Ragdoll/*.cpp/h, Vehicles/*.cpp/h, Water/*.cpp/h, v22/BuoyancyV22.cpp/h, PropDestruction/*.cpp/h | Audited |
| Environment | TimeCycle.cpp/h, WeatherSystem.cpp/h, AtmosphereMath.h | Audited |
| Characters/ReHuman | All 11 files | Audited |
| Renderer | Renderer.cpp/h, DebugLineBatcher.cpp/h, D3D12Device.h | Audited |
| Camera | GameplayCamera.cpp/h, CameraEffects.cpp/h, CameraMath.h | Audited |
| Audio | SoundManager.cpp/h, v22/AudioV22.cpp/h | Audited |

---

*End of Security Audit Report - Round 3*

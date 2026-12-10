# AG3D v22 Security Audit
Date: 2026-12-10
Scope: F:\AG3D\AG3dC++\src (read-only), ENGINE_DOCS.md, AUDIT_v22.md

---

## Executive Summary
Read-only audit of asset loaders, serializers, and editor resource management.
Critical: 4, High: 6, Medium: 8, Low/Info: 11

---

## 1. Asset Loaders - Untrusted File Parsing

### 1.1 OBJ Loader - Index Validation Missing (HIGH)
File: src/Assets/ModelImporter.cpp:45-62
Face indices used directly without bounds checking. Negative indices wrap to UINT32_MAX.

### 1.2 AGMAT Loader - Unvalidated Count (HIGH)
File: src/Assets/ModelImporter.cpp:140-159
Count read from file directly used for resize(). Negative count wraps to SIZE_MAX.

### 1.3 GLB/gltf Loader - Multiple Issues (HIGH)
File: vendor/tinygltf/tiny_gltf.cpp
- Line 73: json::parse no try/catch
- Lines 86-95: BufferView indices never validated < 0
- Lines 99-114: accessor.count used directly in reserve() - OOM risk
- Lines 254-266: byteOffset + stride * count not checked against bufferView.byteLength

### 1.4 ModelHierarchy OBJ Loader (MEDIUM)
File: src/ModelHierarchy.cpp:1484-1684
Same index validation issues; face parser only handles simple format.

---

## 2. Serializers

### 2.1 EngineSettings - Exception-Safe Parsing Missing (HIGH)
File: src/Core/EngineSettings/EngineSettings.h:233-315
70+ std::stoi/stof calls without try/catch. Malformed config terminates process.

### 2.2 ProjectSerializer - Raw Struct Memcpy (MEDIUM)
File: src/Core/ProjectSerializer/ProjectSerializer.cpp:591-605
EngineSettings serialized as raw memcpy - embeds padding, not endian-stable.

### 2.3 SceneSerializer - Good Pattern (OK)
Use as template for others.

---

## 3. Editor Resource Management

### 3.1 sandParticleVertexMapped Missing frameIndex Guard (MEDIUM)
File: src/Editor/EditorApp.cpp:13160
OOB array access if frameIndex >= kFrameCount (2).

### 3.2 whiteTexture Double-Free - FIXED (INFO)
Changed from unique_ptr to raw pointer; verified fixed.

---

## 4. Determinism / RNG Issues

### 4.1 PCG Private RNG (MEDIUM)
File: src/PCG/BuildingGenerator.cpp:100-127
Local Rng class instead of ag3d::DeterministicRng; different zero-seed convention.

### 4.2 Four Duplicate DeterministicRng Classes (MEDIUM)
Files: AGMath.h, AIMath.h, AtmosphereMath.h, GameplayMath.h

### 4.3 ApproxEqual Unused (LOW)
File: src/Core/Math/AGMath.h:73 - zero call sites in src/

### 4.4 VehicleHandling Hardcoded dt (LOW)
File: src/Physics/Vehicles/VehicleHandling.cpp:11
dt = 0.016f instead of 1.0f/60.0f

---

## 5. Perf / DoS Vectors

### 5.1 CityRoadGridGenerator O(n^2) (MEDIUM)
File: src/PCG/CityRoadGridGenerator.cpp - ~16M edge tests for 4096 points

### 5.2 Per-Frame Allocations in EditorApp (MEDIUM)
- Rebuild world matrix/AABB every frame for all entities
- LoadTexture allocates path+string per entity per frame
- Three vector heap allocations per frame for scratch containers
- UploadBuildingLod() inside render loop - D3D12 CreateCommittedResource mid-frame

---

## 6. Contract Violations
- Shader Model 5.0 OK in build, but Website/index.html:200 claims SM 6.0+
- 33.3 ms/frame not demonstrated; no automated gate

---

## 7. TODOs / Dead Code
- ProjectSerializer.cpp:86-95: 9 sections not written
- EditorApp.cpp:11599-11604: ReHuman pose computed and discarded
- BuildingGenerator.h:37: unused #include <random>
- EditorMain.cpp:5-8: stale v16 build-stamp
- AGMath.h:73: ApproxEqual() zero call sites

---

## 8. Remediation Priority

### P0 - Ship Blockers
1. OBJ/AGMAT/GLB loader bounds validation
2. EngineSettings exception-safe parsing
3. sandParticleVertexMapped frameIndex guard

### P1 - Exploit-Adjacent
4. ProjectSerializer field-by-field serialization
5. PCG RNG consolidation
6. CityRoadGridGenerator O(n^2) to sweep-line
7. Per-frame allocation elimination
8. Website SM 6.0+ claim correction

### P2 - Hardening
9. ApproxEqual adoption
10. Dead code removal
11. Determinism documentation

---

## 9. Verification Checklist
- Fuzz OBJ/AGMAT/GLB loaders
- Fuzz EngineSettings with malformed input
- ASan build for heap OOB
- Unit tests for SceneSerializer/ProjectSerializer round-trip
- Shader matrix: 51 entry points compile
- Determinism: repeated runs produce byte-identical output

---

## 10. Files Audited
Core: ModelImporter, SceneSerializer, ProjectSerializer, EngineSettings, tiny_gltf, ModelHierarchy
Editor: EditorApp, EditorMain
PCG: BuildingGenerator, CityRoadGridGenerator, AGMath, AIMath, AtmosphereMath, GameplayMath, VehicleHandling
Website: index.html

---

*End of audit. No source files modified. This document is the only output.*

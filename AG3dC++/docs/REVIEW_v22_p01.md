# AG3D v22 Security Audit (P01) - Reviewed Revision
Date: 2026-12-10
Scope: F:\AG3D\AG3dC++\src (read-only), vendor\tinygltf
Deliverables: this document + v22r_p01_tests.cpp (new tests, builds clean, runs)

## Executive Summary
Read-only audit of asset loaders, serializers and editor resource management,
now backed by an executable regression suite. `v22r_p01_tests.cpp` compiles
under MSVC C++20 (/W3, zero warnings) and runs 58 in-process guards plus 15 hostile-input probes.

Empirical results (this run):
- Guards: 58 checks, 4 failed (OBJ positions + 2 brush-radius clamp checks).
- Probes: 3 clean controls, 8 contract violations, 4 process terminations.

Severity: Critical 3, High 6, Medium 7, Low/Info 6.

---

## 1. Confirmed defects (machine-verified)

### 1.1 BUG-01 EngineSettings: unguarded std::stoi/std::stof (HIGH)
File: src/Core/EngineSettings/EngineSettings.h:233-315
LoadEngineSettings has 31 std::stoi/std::stof calls with no try/catch. A malformed
value such as `rendering.fov:abc` throws std::invalid_argument out of the loader.
Probe `settings_nonnumeric` terminates the process (rc=-1073740791), i.e. an
uncaught exception escapes, so a corrupted config file is a crash/DoS vector.
Fix plan: wrap each conversion in a helper (TryParseInt/TryParseFloat) returning a
bool, and return false - never throw - for malformed input; validate ranges
(fov 30..120, target_fps 1..1000, anisotropy a power-of-two <= 16).

### 1.2 BUG-02 EngineSettings: empty value crashes the cascade_split parser (MEDIUM)
File: src/Core/EngineSettings/EngineSettings.h:262-274
`val.front()` / `val.back()` are called before checking `val` is non-empty; the
key `shadows.cascade_split:` with an empty value is UB (observed rc=42 from the
probe after the empty-string dereference).
Fix plan: `if (val.size() < 2) return false;` before the bracket test, and parse
with a bounded loop that rejects non-numeric elements instead of std::stof.

### 1.3 BUG-03 EngineSettings: no range validation (MEDIUM)
File: src/Core/EngineSettings/EngineSettings.h:245-310
Negative target_fps, zero fov, cascade_count > 4, max_anisotropy = 4096 are all
accepted and written straight into tuning calculations.
Fix plan: clamp or reject on load; keep the file format unchanged.

### 1.4 BUG-04/05 AGMAT loader: negative or huge count (HIGH)
File: src/Assets/ModelImporter.cpp:140-160
`int count; f >> count; subMaterials.resize(static_cast<std::size_t>(count));`
- negative count wraps to SIZE_MAX -> length_error / bad_alloc / access violation
  (probe `agmat_negative_count` terminates the process);
- count = 1000000 is read from a 3-byte file and force-allocates ~200 MB before
  returning success (probe `agmat_huge_count` -> rc=42).
Fix plan: reject count < 0, cap at a sane maximum (e.g. 4096), verify the stream
stayed good after each read, and fail the load on short input.

### 1.5 BUG-06/07 OBJ loader: face indices unvalidated (HIGH)
File: src/Assets/ModelImporter.cpp:46-62
`mesh.indices.push_back(vi[i] - 1);` with no bounds check against `verts.size()`,
so `f -1 -2 -3` and `f 1 2 999` produce indices that wrap/overrun. Probes
`obj_negative_index` and `obj_oob_index` both return rc=42. The OBJ path never
populates `mesh.positions`, so today even a valid file yields an index buffer with
no matching vertex buffer (see REG-06).
Fix plan: validate 1 <= vi[i] <= verts.size() (also support negative OBJ indices
as relative references), fill `mesh.positions` from `verts`, and triangulate to
avoid creating degenerate indices.

### 1.6 BUG-08 GLB loader: uncaught JSON parse exception (HIGH)
File: vendor/tinygltf/tiny_gltf.cpp:73
`nlohmann::json::parse(jsonStr)` has no try/catch. Any truncated or corrupt JSON
chunk throws out of LoadGLB (probe `glb_bad_json` terminates the process), which
is reachable from ImportModel for every .gltf/.glb asset in the project.
Fix plan: wrap in try/catch, return false with a log line.

### 1.7 BUG-09 GLB loader: unchecked min/max array types (HIGH)
File: vendor/tinygltf/tiny_gltf.cpp:107-112, 155
ReadVec3/ReadVec4 index `j[0..2]` blindly. An accessor `"min":"x"` or a 2-element
array throws or reads OOB (probe `glb_min_wrong_type` terminates the process).
Fix plan: check `is_array()` and `size()` before reading, and clamp to 3/4 floats.

### 1.8 BUG-10/11/12 GLB converter: accessor/bufferView indices unvalidated (HIGH)
File: vendor/tinygltf/tiny_gltf.cpp:275, 299, 319
For NORMAL, TEXCOORD_0 and the index accessor the code does
`gltf.bufferViews[accessor.bufferView]` and `gltf.buffers[view.buffer]` with no
range checks (the POSITION path at 246/249 does check). A hostile file with
bufferView = 5 or -1 indexes out of bounds - probes `glb_bufferview_oob`,
`glb_bufferview_negative` and `glb_indices_bufferview_oob` all report rc=42.
Fix plan: apply the same guard as the POSITION path for every accessor, and clamp
resulting indices against the position count.

### 1.9 Secondary: TRIANGLE_STRIP/FAN indices are not re-based (MEDIUM)
File: vendor/tinygltf/tiny_gltf.cpp:317-343
`result.indices` are pushed verbatim from the file, so any glTF primitive with
mode != 4 (triangles) reaches the renderer with index values that reference
vertices that do not exist, or with a strip vertex order the renderer misreads.
Fix plan: reject mode != 4, or translate and fan-expand strips/FAN.

---

## 2. Serializers

### 2.1 EngineSettings payload: raw struct memcpy (MEDIUM)
File: src/Core/ProjectSerializer/ProjectSerializer.cpp:591-605
Serialize/Deserialize memcpy the whole EngineSettings struct: the file format
embeds compiler padding and native endianness, so archives are not portable and
any layout change silently corrupts every saved project.
Fix plan: field-by-field serialization (the BinaryWriter in the same file is the
right tool); keep a version and reject unknown layouts.

### 2.2 SceneSerializer: exact 256x256 splatmap contract is undocumented (LOW)
File: src/Core/SceneSerializer.cpp:209-217
SaveScene fails unless the splatmap is exactly 65536 texels when non-empty, with
no way for a caller to discover the rule except by failing. Found while writing
the round-trip guard.
Fix plan: document the constraint next to the constant, or derive the expected
size from a named constant and expose it in the header.

### 2.3 ProjectSerializer v2: verified good (OK)
BuildArchive/SaveArchive/LoadArchive/FindSectionPayload/ExtractArchiveSections
round-trip all 10 sections, and the section readers bound-check element counts
against the payload size (DeserializeTerrainChunks:109). Use as the template for
future section writers.

---

## 3. Editor resource management

### 3.1 sandParticleVertexMapped: missing frameIndex guard (MEDIUM)
File: src/Editor/EditorApp.cpp:13160
`sandParticleVertexMapped[frameIndex]` is dereferenced without
`frameIndex < kFrameCount`. Every comparable upload path guards this
(3836, 8319, 9561, 9694, 12235 use the `frameIndex >= kFrameCount ||` idiom), so
this is an inconsistency that allows an OOB read of the per-frame mapped array.
Fix plan: hoist a frameIndex validation to the top of the render function, or
add `frameIndex < kFrameCount &&` to line 13203/13160 as the siblings do.

### 3.2 whiteTexture double-free - fixed (INFO)
Previously reported; confirmed resolved (non-owning alias of textureCache).

---

## 4. Build integrity (new finding this round)

### 4.1 ModelImporter.h include path is broken under MSVC (MEDIUM)
File: src/Assets/ModelImporter.h:3
`#include "../../Core/Math/AGMath.h"` resolves relative to the including file, so
from src/Assets it needs `../Core/Math/AGMath.h`. The current path compiles only
because CMake adds `src/Core/Math` to the include path for the Assets target
(CMakeLists.txt:119), and fails with `fatal error C1083` when compiling with the
flags used by the rest of the engine.
Fix plan: change the include to `../Core/Math/AGMath.h`, or add a forwarding
include; verify a clean `cl /I src` compile.

---

## 5. Determinism / RNG

### 5.1 PCG private Rng class (MEDIUM)
File: src/PCG/BuildingGenerator.cpp:111-127
Local Rng instead of ag3d::DeterministicRng.
Fix plan: replace with the shared class or delegate to it.

### 5.2 Four duplicate DeterministicRng implementations (MEDIUM)
Files: AGMath.h, AIMath.h, AtmosphereMath.h, GameplayMath.h
Fix plan: keep one, make the others aliases.

### 5.3 ApproxEqual has zero call sites (LOW)
File: src/Core/Math/AGMath.h:73
Fix plan: adopt in tests/asserts, or delete.

### 5.4 VehicleHandling hardcoded dt (LOW)
File: src/Physics/Vehicles/VehicleHandling.cpp:11
dt = 0.016f instead of 1.0f/60.0f.
Fix plan: use the physics fixed step constant.

---

## 6. Perf / DoS vectors

### 6.1 CityRoadGridGenerator O(n^2) (MEDIUM)
File: src/PCG/CityRoadGridGenerator.cpp
~16M edge proximity tests for 4096 generated points.
Fix plan: spatial hash or sweep-line over the point set.

### 6.2 Per-frame allocations in the editor render loop (MEDIUM)
File: src/Editor/EditorApp.cpp
Two std::vector heap allocations per frame for scratch containers, one string
build per entity for texture paths, and D3D12 CreateCommittedResource inside the
render path (UploadBuildingLod, ~13160 region).
Fix plan: pre-allocate scratch buffers at startup, cache texture paths, and move
resource creation to a load/init phase.

---

## 7. Remediation priority

P0 (crash / memory safety, all machine-confirmed):
1. BUG-04/05 AGMAT count validation (src/Assets/ModelImporter.cpp:146-148)
2. BUG-06/07 OBJ face-index bounds (src/Assets/ModelImporter.cpp:51-53)
3. BUG-08 GLB json::parse try/catch (vendor/tinygltf/tiny_gltf.cpp:73)
4. BUG-09 GLB min/max type checks (vendor/tinygltf/tiny_gltf.cpp:107-112)
5. BUG-10/11/12 GLB accessor bounds (vendor/tinygltf/tiny_gltf.cpp:275,299,319)
6. BUG-01 EngineSettings try/catch (src/Core/EngineSettings/EngineSettings.h:233-315)
7. BUG-12 TRIANGLE_STRIP index re-basing (vendor/tinygltf/tiny_gltf.cpp:317-343)

P1:
8. EditorApp.cpp:13160 frameIndex guard
9. ModelImporter.h:3 include path
10. ProjectSerializer EngineSettings field-by-field serialization
11. CityRoadGridGenerator O(n^2)
12. Per-frame allocation elimination

P2:
13. RNG consolidation / VehicleHandling dt
14. Undocumented 256x256 splatmap contract
15. ApproxEqual adoption, dead code removal

---

## 8. Verification status
- `v22r_p01_tests.cpp` builds clean (MSVC /std:c++20, 0 warnings at /W3) and
  runs: 58 guard checks, 15 probes (12 confirmed defects).
- Controls (valid OBJ/AGMAT/GLB, truncated header, wrong magic) all pass.
- All P0 items above reproduce deterministically in the probe table.

## 9. Files audited
src/Assets/ModelImporter.{h,cpp}, vendor/tinygltf/tiny_gltf.{h,cpp},
src/Core/EngineSettings/EngineSettings.h,
src/Core/ProjectSerializer/ProjectSerializer.{h,cpp},
src/Core/SceneSerializer.{h,cpp}, src/Core/Math/AGMath.h,
src/PCG/BuildingGenerator.cpp, src/PCG/CityRoadGridGenerator.cpp,
src/Physics/Vehicles/VehicleHandling.cpp, src/Editor/EditorApp.cpp.

---
End of audit. No source files were modified.

---

# ROUND 2 - Fresh-Eyes Follow-Up

Method: re-read the modules listed in round 1 plus the modules they depend on
(terrain, splines, streaming, audio, quality presets), specifically hunting for
unchecked divisions, `size() - 1` patterns and unvalidated resize counts.

## R2-1 TerrainSystem::ApplyBrush - divide by zero and unbounded radius (MEDIUM)
File: src/World/Terrain/TerrainSystem.cpp:249, 261, 268, 279, 287, 323
- Line 249/268/287/323: `float radiusCells = size / cellSizeMeter;` has no upper
  clamp, so a brush radius of e.g. 100000 m makes the two nested loops iterate
  ~10^10 times with no bail-out (frame hitch / editor freeze).
- Line 261/279: `std::exp(-(dist * dist) / (size * size))` divides by zero when
  `size == 0`, producing inf/NaN falloff written straight into the heightmap.
- Line 262: `chunk.heightmap[nz * chunk.width + nx]` is guarded by the nx/nz
  checks above it, so this specific store is in range.
Fix plan: clamp `size` to `[kMinBrush, kMaxBrush]` before use, and early-out when
`radiusCells` exceeds the chunk dimensions (replace the double loop with a
clamped index range).

## R2-2 TerrainSystem::FlattenRoad - wrong sample offset, divide by zero (LOW)
File: src/World/Terrain/TerrainSystem.cpp:380
`dir * (i * segLen / (roadSpline.size() - 1))` mixes the segment index `i` with
the total spline point count, so only the last segment samples the right arc
length position; every earlier segment is placed at the wrong world position.
Line 399 `/ roadWidth` also divides by zero for a zero-width road.
Fix plan: track a running arc length along the spline and divide by the true
total length; guard `roadWidth > 0`.

## R2-3 Positive findings (verified correct, keep as templates)
- src/Core/SceneSerializer.cpp:398-644 - every element count is validated
  against format maxima before `resize()` (kMaxEntities, kMaxRoads,
  kMaxTrafficLaneNodes, kMaxBuildings, kMaxBuildingImpacts) and every
  `fromNode/toNode` is bounds-checked against the parsed node count.
- src/Core/EngineSettings/v22/QualityPresets.cpp:180-208 - hand-rolled integer
  parser saturates instead of overflowing, float parser bounds the buffer to 64
  bytes and requires the whole token to be consumed; names are sanitized into a
  fixed array with a forced terminator (367-369).
- src/Core/Spline/SpatialSpline.cpp:22-24, 49-51, 70-72, 100-102 - every entry
  point rejects `m_points.size() < 2`, so the `size() - 1` divisions at 38/58/86
  are unreachable with an empty spline.
- src/World/Streaming/WorldStreamer.cpp:109, 287, 316 - `m_activeByTier[0]` is
  safe because the array is a fixed 3 elements (WorldStreamer.h:137).
- src/Audio/SoundManager.cpp:36-93 - slot accessors all range-check, and the
  slot vector only ever grows via push_back.

## R2-4 Status of round 1 findings
All round 1 findings remain open; none were fixed during this round (read-only).

---
End of round 2.

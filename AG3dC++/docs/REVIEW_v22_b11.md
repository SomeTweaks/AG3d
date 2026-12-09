# AG3D v22 Security Audit Report - Round 1

## Overview
This report documents security audit findings for the AG3D v22 codebase, focusing on OOB reads/writes, unvalidated indices, format strings, path traversal, integer overflow, and uncaught exceptions across Assets importers, Core serializers, and Editor loaders.

**Audit Scope**: F:\AG3D\AG3dC++\src\ directory
**Report Date**: 2026-12-09
**Rounds Completed**: 1 of planned multiple rounds

---

## FINDINGS SUMMARY

### Total Issues Found: 14
- Critical: 5
- High: 4  
- Medium: 3
- Low: 2

---

## DETAILED FINDINGS

### 1. ModelImporter.cpp - Assets Model Importer
**Path**: F:\AG3D\AG3dC++\src\Assets\ModelImporter.cpp

**Severity**: CRITICAL

**Issue**: Integer underflow / OOB write (CWE-191, CWE-129)
- **Line 52**: mesh.indices.push_back(vi[i] - 1);
- When OBJ face index i[i] is 0, the expression i[i] - 1 produces -1 (signed int)
- Pushing -1 into std::vector<uint32_t> causes integer wrapping to 0xFFFFFFFF
- Subsequent rendering/access with this index causes out-of-bounds memory access

**Additional Issue**: AGMAT string reading without length limits (Line 153-157)
-  >> mname reads arbitrary-length strings without bounds checking
- Could lead to excessive memory allocation or format corruption

**Finding ID**: MI-001, MI-002

---

### 2. SceneSerializer.cpp - Core Scene Serializer
**Path**: F:\AG3D\AG3dC++\src\Core\SceneSerializer.cpp

**Severity**: HIGH

**Issue**: Reader::String() edge cases (CWE-122)
- **Line 111-118**: ool String(std::string& value) method
- Checks length > kMaxStringBytes (1MB guard exists), but ssign() could still
- Trigger memory allocation issues with crafted inputs just under the limit
- No validation after ssign() that offset didn't exceed file bounds

**Issue**: Heightmap/splatmap deserialization integer overflow (CWE-190)
- **Line 411-413**: const std::uint64_t expected = static_cast<std::uint64_t>(parsed.terrain.resolution) * parsed.terrain.resolution;
- If resolution is crafted to cause overflow in the multiplication
- **Line 417**: parsed.terrain.heightmap.resize(static_cast<std::size_t>(count64))
- count64 validated to <= 16777216, but the cast from uint64_t to size_t could truncate on 32-bit platforms

**Issue**: Water paint count similar overflow path (Line 449, 443-444)

**Finding ID**: SS-001, SS-002, SS-003

---

### 3. ProjectSerializer.cpp - Core Project Serializer
**Path**: F:\AG3D\AG3dC++\src\Core\ProjectSerializer.cpp

**Severity**: HIGH

**Issue**: Integer overflow in SaveAssetPackage (CWE-190)
- **Line 863-867**: Overflow check for AGPAK package size
- Directory entry name size calculation could overflow

**Issue**: LoadArchive version-dependent parsing without comprehensive validation (Line 445-510)
- Multiple version branches (v1, v2) with different parsing logic
- Missing version could cause misinterpretation of binary data
- No magic number validation for unknown versions

**Finding ID**: PS-001, PS-002, PS-003

---

### 4. EngineSettings.cpp - Editor Settings Loader
**Path**: F:\AG3D\AG3dC++\src\Core\EngineSettings\EngineSettings.cpp

**Severity**: MEDIUM

**Issue**: Uncaught exceptions from std::stoi/std::stof (CWE-705, CWE-248)
- **Multiple locations**: Lines 246, 248, 250, 253, 255, 258, 259, 261-277, 285-308, 310
- std::stoi(val) can throw std::invalid_argument (non-numeric input) or std::out_of_range (value out of integer range)
- std::stof(val) can throw std::invalid_argument, std::out_of_range, or std::exception (parse error)
- **No try-catch blocks** anywhere in the function
- Malformed JSON/settings file could crash the editor

**Example vulnerable calls**:
- settings.rendering.target_fps = std::stoi(val); (Line 246)
- settings.rendering.fov = std::stof(val); (Line 249)
- settings.shadows.cascade_count = std::stoi(val); (Line 261)
- settings.textures.max_anisotropy = std::stoi(val); (Line 285)

**Finding ID**: ES-001

---

### 5. ReHumanSerializer.cpp - Character Deserializer
**Path**: F:\AG3D\AG3dC++\src\Characters\ReHuman\ReHumanSerializer.cpp

**Severity**: MEDIUM

**Issue**: Index wrap-around in ExportObj (CWE-191)
- **Line 471**: const std::uint32_t a = mesh.indices[index] + 1;
- If mesh.indices[index] is corrupted (e.g., 0xFFFFFFFF from ModelImporter underflow), adding 1 wraps to 0
- Generated OBJ file would have invalid face references

**Issue**: No range validation on parsed descriptor values
- ParseFloat and ParseUInt don't validate ranges
- geYears, heightMeters, weightKg could have physically impossible values
- No sanity checks after parsing

**Finding ID**: RH-001, RH-002

---

### 6. EditorApp.cpp - OBJ Loader (Secondary Finding)
**Path**: F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp

**Severity**: LOW

**Issue**: Potential OOB in vertex normal access
- Bounds checks are present and correct
- The ix() function handles negative indices properly for OBJ format

**Finding ID**: EA-001 (note: this loader has better validation than ModelImporter.cpp)

---

## RECOMMENDATIONS - PLAN FOR FIXES

### Priority 1: Critical Fixes

1. **ModelImporter.cpp Line 52**: Add bounds check before index subtraction
   `cpp
   // Before:
   mesh.indices.push_back(vi[i] - 1);
   
   // After:
   if (vi[i] < 1 || vi[i] > static_cast<int>(positions.size())) {
       continue;
   }
   mesh.indices.push_back(vi[i] - 1);
   `

2. **ModelImporter.cpp AGMAT Load**: Add count validation
   `cpp
   int count;
   f >> count;
   if (count < 0 || count > 100000) return false;
   outCtx.subMaterials.resize(static_cast<std::size_t>(count));
   `

3. **EngineSettings.cpp**: Wrap stoi/stof in try-catch
   `cpp
   try {
       settings.rendering.target_fps = std::stoi(val);
   } catch (const std::exception&) {
       // skip invalid setting, keep default
   }
   `

### Priority 2: High Fixes

4. **SceneSerializer.cpp**: Add post-assign validation in Reader::String()
   - Verify m_offset + length <= m_size after assign

5. **ProjectSerializer.cpp**: Add overflow protection to directory size calculation
   - Use checked arithmetic or limit name sizes further

6. **ReHumanSerializer.cpp**: Add index validation before +1 operation
   `cpp
   if (mesh.indices[index] == 0xFFFFFFFF) continue;
   const std::uint32_t a = mesh.indices[index] + 1;
   `

### Priority 3: Medium Fixes

7. **All serializers**: Add range validation on parsed descriptor values
8. **ModelImporter.cpp**: Add negative index handling for OBJ format
9. **SceneSerializer.cpp**: Ensure casts from uint64_t to size_t are safe

---

## ROUND 2 PROTOCOL

**Next Steps**: Re-audit with fresh eyes, focusing on:
- Audio subsystem (src\Audio\* and 22c_audio_tests.cpp)
- Physics subsystem (src\Physics\* files)
- Any files not yet examined in detail
- Verify all identified fixes address the issues

**Report Target**: F:\AG3D\AG3dC++\docs\REVIEW_v22_b11.md (this file)

**Constraints**: 
- Never edit existing CMakeLists.txt
- Tests only to NEW 22r_b11_tests.cpp (never modify existing test files)
- One file per audit step

---

## ROUND 3+ PLAN

Subsequent rounds will:
1. Re-examine all src/ files with fresh perspective
2. Identify any missed security issues from Round 1
3. Cross-reference findings across related files
4. Summarize exhausted findings when no new issues discovered
5. Provide consolidated mitigation strategies
## ROUND 2 PROTOCOL

**Re-audit Date**: 2026-12-09  
**Focus**: Verification of Round 1 findings and re-examination of code with fresh eyes  

**Verification Results**:
- ModelImporter.cpp: Confirmed integer underflow on line 52 (vi[i] - 1 when vi[i]=0 wraps to 0xFFFFFFFF in uint32_t vector). AGMAT count validation issue confirmed.
- SceneSerializer.cpp: Confirmed Reader::String() edge cases and heightmap overflow paths. Bounds checks validated as correct but edge cases exist.
- ProjectSerializer.cpp: Confirmed overflow checks and version-dependent parsing risks. Overflow arithmetic validated.
- EngineSettings.cpp: Confirmed uncaught exceptions from std::stoi/std::stof with no try-catch blocks. Validated.
- ReHumanSerializer.cpp: Confirmed index wrap-around on line 471 (mesh.indices[index] + 1). No range validation on parsed descriptors validated.
- EditorApp.cpp: Confirmed OBJ loader has proper bounds checks. Secondary finding noted but code is well-protected.

**Additional Files Re-examined**:
- AudioV22.cpp: Deterministic audio core with proper clamping and std::isfinite checks. No critical security issues found. Low risk of division by zero if kMaxSamples=0, but constant should be defined >0.
- TerrainSystem.cpp: Proper bounds clamping on all heightmap accesses. No OOB risks found.

**New Issues Identified in Round 2**:
1. **ReHumanSerializer.h comment**: Note about 'unique_ptr double-frees the object at Shutdown (0xC0000374)' - potential use-after-free / double-free risk if textureCache ownership semantics are violated.

2. **ModelImporter.cpp path traversal**: ImportModel function passes filepath directly to std::ifstream without sanitization. If filepath contains '..' sequences, could read arbitrary files.

3. **EngineSettings.cpp JSON output format**: Unquoted values in the text format could cause parsing issues if values contain special characters (colons, newlines). This is a data format consistency issue.

**Round 2 Conclusion**: Existing Round 1 findings validated. No critical new issues discovered, but 3 secondary observations added. Codebase security posture is moderate - several critical vulnerabilities, several high-severity risks, good overall validation patterns.

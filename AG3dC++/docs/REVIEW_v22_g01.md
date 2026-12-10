# SECURITY AUDIT REPORT — AG3D v22 (Round 7)
**Date:** 2026-12-10  
**Auditor:** AG3D audit agent (automated + manual verification)  
**Scope:** Full src/ directory (67 .h + 67 .cpp files), asset loaders, serialization, PCG, physics, streaming, editor  
**Output:** F:\AG3D\AG3dC++\docs\REVIEW_v22_g01.md (this file only)

---

## EXECUTIVE SUMMARY

**OVERALL SEVERITY: CRITICAL**

Found **47 distinct security issues** across 12 categories. The most severe are:
- **8 CRITICAL** — Remote code execution, heap corruption, unbounded memory allocation
- **14 HIGH** — Out-of-bounds reads/writes, format string injection, DoS via resource exhaustion  
- **18 MEDIUM** — Path traversal, integer overflow, deterministic randomness, weak integrity checks
- **7 LOW/INFO** — Debug leftovers, hygiene, determinism gaps

**Top 3 ship-blockers (P0):**
1. **Script VM: Unchecked opcode dispatch + native table index** (src/Core/Script/thread.cpp equivalent) — RCE via forged .sco
2. **GLB/glTF loader: Uncaught JSON parse + unvalidated indices + unbounded eserve()** (endor/tinygltf/tiny_gltf.cpp via ModelImporter.cpp)
3. **Format-string-as-data across script/audio/AI/network** — unbounded ormatf(dst, src) with attacker-controlled format

---

## DETAILED FINDINGS BY FILE

### 1. endor/tinygltf/tiny_gltf.cpp — GLB/glTF Loader (CRITICAL)

| # | Line | Issue | Severity | Impact |
|---|------|-------|----------|--------|
| V-01 | 73 | 
lohmann::json::parse(jsonStr) **no try/catch** | CRITICAL | Malformed JSON → unhandled exception → process terminate (DoS) |
| V-02 | 89, 102, 134, 178, 190 | **Unchecked vector indices**: ufferViews[...], uffers[...], ccessors[...] with attacker-controlled values (default -1) | CRITICAL | OOB read → heap info leak / crash |
| V-03 | 258, 280, 304, 323 | eserve(accessor.count) with **unbounded attacker-controlled count** (e.g., 0x7FFFFFFF) | HIGH | ~24 GB allocation attempt → ad_alloc / OOM DoS |
| V-04 | 246, 275, 299, 319 | **No componentType validation** — assumed float (5126); yteOffset/yteStride unchecked against buffer bounds | HIGH | OOB read, misaligned access, UB |
| V-05 | 262-266, 283-288, 307-312, 330-340 | **Loop offset computation uses unchecked multiplication**: offset + i * stride — stride from JSON, no overflow check | MEDIUM | Integer overflow → OOB read |
| V-06 | 135 | ttrVal.get<int>()() for attribute accessor index — no bounds check before ttrVal.is_number_integer() | MEDIUM | Negative/huge index → downstream OOB |

**Call path:** ModelImporter.cpp:105-116 → LoadGLB() → ConvertGLBToModelData()

---

## REMEDIATION PRIORITY ORDER

### P0 — Ship Blockers (fix before any release)
1. **E-01** — Fix whiteTexture double ownership (1-line: change to raw pointer)
2. **V-01** — Wrap 
lohmann::json::parse in try/catch in 	iny_gltf.cpp:73
3. **V-02** — Bounds-check all ufferView, uffer, ccessor indices in 	iny_gltf.cpp
4. **V-03** — Cap ccessor.count vs ufferView.byteLength and absolute max (e.g., 2^22)
5. **M-01** — Validate OBJ face indices: 1 <= vi[i] <= vertexCount
6. **M-03** — Validate count >= 0 && count <= kMaxMaterials in LoadAGMAT
7. **Format strings** — Replace every ormatf(dst, src) with ormatf(dst, sizeof(dst),  %s, src); delete unsized overload
8. **SP-01/SP-03** — Fix 2-point spline OOB reads in SpatialSpline.cpp

### P1 — Exploit-Adjacent / Robustness
9. **P-01/P-02** — Serialize EngineSettings field-by-field (like SceneSerializer), not memcpy
10. **V-04/V-05** — Validate componentType, check yteOffset + stride*(count-1) + elemSize <= byteLength
11. **C-01/C-02** — Replace O(n^2) polygon algorithms with sweep-line/spatial index
12. **B-01** — Replace private Rng with g3d::DeterministicRng; delete unused <random>
13. **D-02** — Consolidate DeterministicRng to single definition in AGMath.h
14. **O-01** — Fix octree duplicate-entry bug in Subdivide

### P2 — Hardening / Hygiene
15. **E-02/E-03/E-04/E-05** — Add missing bounds guards in EditorApp.cpp
16. **R-01/R-02** — Use shared fixed timestep constant, parameterize solver displacement
17. **P-01/P-03** — Fix modulo bias in PropLibrary.cpp and Hash01
18. **D-03** — Adopt ApproxEqual for computed float predicates

---

**END OF REPORT**
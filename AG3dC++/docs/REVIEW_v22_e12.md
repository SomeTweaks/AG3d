# AG3D v22 - PERF Round 5 Audit Report (E12)

**Scope:** `F:\AG3D\AG3dC++\src\` (all modules) + editor (`src\Editor\`), audited via the
three concatenated source dumps (`F:\AG3D\Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`,
~149 000 lines / 7.9 MB, file inventory indexed first) plus on-disk sources for exact line numbers.
**Auditor:** Step 5 Preview (1B cap subagent, spawned by lead)
**Date:** 2026-12-10
**Deliverables:** `docs\REVIEW_v22_e12.md` (this file) + `v22r_e12_tests.cpp` (new)
**Rules honoured:** read-only audit, no source edits; every finding carries `path:line` and a fix plan.

Round order (per lead instructions): ROUND 1 = PERF (this is "round 5" of the perf track),
ROUND 2 = security, ROUND 3+ = correctness/memory/contract until exhausted.

> Severity: **C** = crash/UB/data loss, **M** = logic/measurement bug, **m** = hygiene/constant.
> Perf findings are rated by expected frame-time or allocation impact.

---

## ROUND 1 - PERFORMANCE (src\ + editor)

### src\Editor\EditorApp.cpp (12 978 lines) - frame path
- P1 (minor, per-frame alloc): line 12051 `Texture2D* grass = LoadTexture(grassTexturePath, 512);` is re-resolved **every frame**, and `LoadTexture` (4450-4455) builds a fresh `std::string` key (`path + "#" + std::to_string(maxDimension)`) -> 2 heap allocations + hash per call. Fix: cache the resolved `Texture2D*` in a member (`grassTexture`) like the `Entity::albedoTexture` pattern already used at 12841-12844, and add a `LoadTextureCached(const char*)` overload that does not rebuild the key.
- P2 (minor, per-frame copy + string compares): lines 11734-11757 - every entity is string-compared (`entity.kind == "ReHuman"`, also 12370 / 12765) and `const auto pose = entity.rehumanCharacter->Update(deltaSeconds, ...)` **returns ReHumanPose by value** which is immediately discarded (`(void)pose`, 11755). With N ReHuman entities this is a full bone-pose copy per entity per frame for nothing. Fix: (a) replace `std::string kind` with an `enum class EntityKind : uint8_t` (no SSO compare per entity per pass); (b) add `void ReHumanCharacter::TickSimulation(float dt)` (or return `const ReHumanPose&`) so the editor can advance hair/cloth physics without copying the pose.
- P3 (minor, syscall-ish per frame): line 13075 `!std::getenv("AG3D_NO_WATER_COPY")` inside `Render3D`; `getenv` is a CRT lock/search on the environment block every frame. Fix: hoist into a `static const bool` / one-time init in `Initialize`.
- P4 (bounded, informational): line 13184 `std::sort` of dust particles (<= kMaxSandSprayParticles = 512) every frame plus per-particle `AppendParticleOctahedron` (8 faces x normalize each) at 13166-13174. Peak cost ~4k cross/normalize per frame; acceptable at 512 cap but note it scales with `kMaxSandSprayParticles`. No fix required unless the cap is raised.
- P5 (contract/perf note): line 12943 calls `buildingGenerator.BuildingCount()` in the loop condition each iteration and `buildingGenerator.Get(i)` (12946) + `building.Params()` (12986/13029) per visible building per frame; verify `Get` is O(1) index access (BuildingGenerator.cpp) and not a map lookup - see src\PCG\BuildingGenerator.cpp entry below.

### src\Editor\EditorApp.cpp - UpdateTerrainPartition() (7756-8317, per frame)
- P6 (MAJOR hitch, camera-movement triggered full rebuild): lines 7764-7769 - the near-field "sand LOD" patch is rebuilt whenever the camera crosses an **8 m snap grid** (`std::round(cameraPosition.x / 8.0f) * 8.0f`). Each rebuild (7787-7868) samples `SampleTerrainHeight` **5x per vertex** (positions + 4 neighbours for normals) over a 32 m x 32 m patch at `targetSpacing = 0.25` -> 129 x 129 = 16 641 vertices = **82 205 height samples**, builds 12 288 x 6 indices, allocates a brand-new vertex (786 KB) + index (294 KB) buffer through `CreateMesh` and retires the old one 2 frames later. Result: a multi-ms CPU spike plus GPU memory churn every 8 m of travel (i.e. several times per second while walking). Fix: (a) derive normals from the height grid analytically (one sample per vertex, neighbours reused from the previous row -> 1 sample/vertex, 83% less); (b) raise the snap grid (8 m -> 32/64 m) and/or make the patch follow the camera with hysteresis; (c) reuse a persistent upload buffer / ring of vertex buffers instead of `CreateCommittedResource` per rebuild, or build the sand patch on a worker thread.
- P7 (MAJOR, worst-case CPU + 25 MB upload per rebuild): lines 8053-8128 - grass patch rebuild per cell when the 12 m grass disc moves; `automaticClumpCount` is capped at 98 304 clumps (8121) and each clump vertex generation calls the `sampleGrassWeight` callback (8061-8108) which itself calls `SampleTerrainHeight` plus a bilinear read of `terrain.paint` (up to 3 channels x 4 taps). Worst case is ~300k height samples + ~300k paint taps per rebuilt cell per frame. Fix: cap `automaticClumpCount` by measured budget (e.g. 8-16 k), precompute the grass weight into a low-res weight texture on paint change instead of sampling per clump, and amortise rebuilds across frames (already partly done via `grassBuildsRemaining = 2`).
- P8 (bounded budget, informational): 7903-7905 `terrainBuildsRemaining = 8 / grassBuildsRemaining = 2 / treeBuildsRemaining = 4` per frame is the right amortisation pattern; keep. Note that `retiredTerrainMeshes` (7757-7760) is a `std::deque` scanned from the front every frame - fine.
- P9 (per-frame re-derivation): 7901-7899 recomputes the frustum planes from `viewProj` every frame with a `std::array` + `sqrt` normalisation (7876-7888) - cheap, but it is the second frustum extraction per frame (the camera frustum `cameraFrustum` is built elsewhere). Fix: build once per frame and share.


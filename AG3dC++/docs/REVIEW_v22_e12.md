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


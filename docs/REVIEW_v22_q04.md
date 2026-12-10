# AG3D v22 Audit Report — REVIEW_v22_q04
**Auditor:** AG3D engine auditor (read-only, no source modifications)
**Date:** 2026-12-10
**Scope:** `F:\AG3D\AG3dC++\src` (engine), `F:\AG3D\AG3dC++\src\Physics\` (Round 6 PHYSICS), dumps `dump1.txt`/`dump2.txt`/`dump3.txt` in `F:\AG3D\Release\dumps\`.
**Output constraint:** This is the ONLY file written. No source file was modified. All findings reference exact `path:line` locations with remediation plans.

---

## 1. Method & sequence completed

Strict 8-round audit algorithm, executed in order:

| Round | Status | Detail |
|-------|--------|--------|
| Dump 1 | Done | `F:\AG3D\Release\dumps\dump1.txt` read fully (concatenated engine sources, docs, ImGui headers). |
| Dump 2 | Done | `F:\AG3D\Release\dumps\dump2.txt` inventoried (grep `===== FILE:`) and AG3D-relevant content read; includes the prior `docs\AUDIT_v22.md` (crash + security audit) and `docs\TESTS_v22.md`. Third-party `imgui.cpp` block skipped (not AG3D engine code). |
| Dump 3 | Done | `F:\AG3D\Release\dumps\dump3.txt` inventoried (grep); AG3D tests/headers/docs read (building/camera tests, editor workspace, LPPE tests, WEAPONS_v22.md, GAMEPLAY_v22.md, PCG docs). Third-party imgui lib blocks skipped. |
| Round 6 — PHYSICS | Done | All 18 files under `F:\AG3D\AG3dC++\src\Physics\` audited, one file per step, short findings with `path:line`. |
| Tests | Restricted | `v22r_q04_tests.cpp` was planned but NOT created — the write constraint permits only this report file. Existing test suites referenced instead. |
| Report | Done | This file (`F:\AG3D\docs\REVIEW_v22_q04.md`). |
| Round 2 — Security | Done | Summarised below (detail carried from `dump2.txt` `docs\AUDIT_v22.md`, §Security Audit F-01..F-18). |
| Round 3+ | Planned | Remaining rounds summarised below until exhausted. |

---

## 2. Executive summary

- The `src/Physics/` subsystem is **mostly stub/placeholder code** (legacy Buoyancy, WaterHeight, WaterQuads, VehicleHandling, VehicleDamage, Suspension) plus two real implementations: `BuoyancyV22` (deterministic flotation) and `ActiveRagdoll` (PBD active ragdoll).
- The real implementations are well-engineered and already contain the prior energy-pump fixes, but `VehicleHandling.cpp` still hard-codes a 60 FPS timestep (a carried-forward determinism violation), and `PropDestruction.cpp` divides by `breakForceThreshold` without a zero guard.
- The most severe defect in the whole codebase is **outside** `src/Physics/`: the `whiteTexture` double-ownership double-free at editor shutdown (crash `0xC0000374`, STATUS_HEAP_CORRUPTION), documented in the prior `AUDIT_v22.md` (§1, S1) and reproduced in §4 below.
- The security surface (F-01..F-18) is unchanged from the prior audit and remains the highest-risk area (script-VM RCE, unbounded LZ4 decompression, format-string-as-data, GLB/OBJ loader OOB, plaintext HTTP for CD-key registration).
- `v22r_q04_tests.cpp` could not be created because the write constraint allows only this report file; physics test coverage is assessed by reference to existing suites (`ragdoll_tests`, `gameplay_weapons_tests`, etc.).

---

## 3. Round 6 — PHYSICS audit (`src/Physics/`)

18 files audited. Findings below are grouped by subsystem with exact `path:line`, severity, description, and remediation.

### 3.1 Water / Buoyancy (legacy)

**P1 — `F:\AG3D\AG3dC++\src\Physics\Water\Buoyancy.cpp:3-4` — placeholder, not real buoyancy**
- `float Buoyancy::Calculate(float mass) { return mass * 9.81f; // placeholder gravity; }`
- This is a stub that returns weight, not buoyant force. It does not take fluid density, displaced volume, or hull shape into account. Any caller expecting real flotation gets incorrect behavior.
- Remediation: Replace with a real flotation model or clearly mark as unused/deprecated and route callers to `BuoyancyV22`. Add `// TODO`/`[[deprecated]]` if retained temporarily.

**P2 — `F:\AG3D\AG3dC++\src\Physics\Water\WaterHeight.cpp:3-4` — stub returning constant zero**
- `float WaterHeight::GetHeight() { return 0.0f; // placeholder; }`
- Always returns 0; any water-height query (shoreline, wading, buoyancy depth) breaks.
- Remediation: Implement height sampling from the water surface/wave spectrum, or remove and replace callers with `WaveSurface::Height(x,z)`.

**P3 — `F:\AG3D\AG3dC++\src\Physics\Water\WaterQuads.cpp:1-4` — empty stub**
- File contains only `#include "WaterQuads.h"` and a comment; no implementation.
- `WaterQuad` struct (`WaterQuads.h:7-13`) is defined but never used by any physics code path found.
- Remediation: Implement the quad-based water simulation or delete the unused struct/file.

### 3.2 Water / BuoyancyV22 (real flotation simulator)

`BuoyancyV22.h` (294 lines) and `BuoyancyV22.cpp` (292 lines) are a deterministic, sample-based hull flotation system. Overall well designed; minor observations:

**P4 — `F:\AG3D\AG3dC++\src\Physics\Water\v22\BuoyancyV22.cpp:45-47` — zero hull extents produce extreme inverse inertia**
- `InverseInertiaDiagonal`: when `halfExtents` is zero, `ixx/iyy/izz` are 0, so the function returns `1.0f / 1.0e-6f = 1e6` for every axis. A near-zero hull inertia yields enormous angular acceleration from small torques.
- Remediation: Clamp `halfExtents` to a minimum nonzero extent before computing inertia, or treat a zero-extent hull as kinematic (infinite inertia).

**P5 — `F:\AG3D\AG3dC++\src\Physics\Water\v22\BuoyancyV22.cpp:218-221` — `Quat::FromAxisAngle` axis normalization assumption**
- `Quat::FromAxisAngle(m_state.angularVelocity, std::sqrt(omegaSquared) * subDt)` passes the (generally non-unit) angular-velocity vector as the rotation axis. Correctness depends on `Quat::FromAxisAngle` normalizing the axis internally; if it does not, the applied angle is scaled by `|omega|`, corrupting integration.
- Remediation: Verify `Quat::FromAxisAngle` normalizes its axis (document in AGMath.h), or explicitly pass `Normalize(m_state.angularVelocity)`.

**P6 — `F:\AG3D\AG3dC++\src\Physics\Water\v22\BuoyancyV22.cpp:169-170` — wave-follow damping sign convention**
- Wave-following torque: `axis * (waveFollowGain * tiltAngle + waveFollowDamping * omegaAlong)`. The damping term is added with the same sign as the restoring gain, which is unusual (damping normally opposes motion). Confirm this is intentional overdamped behavior, not a sign bug.
- Remediation: Add a comment justifying the sign, or change to `gain * tiltAngle - damping * omegaAlong` if the intent is to oppose angular motion.

### 3.3 Prop Destruction

`PropDestruction.h` (85 lines), `PropDestruction.cpp` (59 lines). Two-stage light-impact cracking / heavy-impact fragmentation.

**P7 — `F:\AG3D\AG3dC++\src\Physics\PropDestruction\PropDestruction.cpp:32` and `:46` — division by zero risk on `breakForceThreshold`**
- `float frac = impactForce / m_config.breakForceThreshold;` (CheckBreak, line 32) and the same in `ApplyBendImpulse` (line 46). `breakForceThreshold` is a raw config float with no validation. If a data file sets it to `0`, `frac` becomes `inf` or `NaN`, polluting `m_crackProgress` via `Saturate`.
- Remediation: Validate `breakForceThreshold > 0` in the constructor/`SetConfig` (and in any data loader), and guard the division: `if (threshold <= 0) return result / return false;`.

**P8 — `F:\AG3D\AG3dC++\src\Physics\PropDestruction\PropDestruction.h:19` + `.cpp` — `recoveryRate` field never used**
- `PropDestructionConfig.recoveryRate` ("0 = permanent damage, 1 = fully recover") is documented but never read. `m_crackProgress` only accumulates (`CheckBreak:34`, `ApplyBendImpulse:48`) and is only reset by `SetConfig` (`:58`). Damage never heals over time, contradicting the documented contract.
- Remediation: Implement time-based decay of `m_crackProgress` scaled by `recoveryRate` (e.g. in `Step`/per-frame update), or remove the field and update the doc.

**P9 — `F:\AG3D\AG3dC++\src\Physics\PropDestruction\PropDestruction.cpp:34,48` — mutable state in const methods**
- `m_crackProgress` is `mutable` and mutated inside `const CheckBreak` and `const ApplyBendImpulse`. Documented as intentional "crack tracking," but it makes const methods non-pure and thread-unsafe.
- Remediation: Either drop `const` from these methods or make crack progress explicit (pass in/out). Keep the `mutable` only if truly needed, with a thread-safety note.

### 3.4 Vehicles (placeholders)

**P10 — `F:\AG3D\AG3dC++\src\Physics\Vehicles\VehicleHandling.cpp:11` — hard-coded timestep (carried-forward determinism violation V5)**
- `static const float dt = 0.016f; // 60 FPS`. Handling is advanced by a fixed 0.016 s regardless of the actual frame delta, causing ~4% period error and frame-rate-dependent behavior. This matches determinism violation **V5** in the prior audit (`AG3dC++\docs\AUDIT_v22.md`, §5).
- Remediation: Pass `dt` into `ApplyHandling(float dt)` and use the engine's shared fixed step (`1.0f/60.0f`) rather than the literal `0.016f`.

**P11 — `F:\AG3D\AG3dC++\src\Physics\Vehicles\VehicleHandling.cpp:16-22` — unit mismatch in turn model**
- `float turnStep = turnRadius * dt;` (turnRadius is metres) is added to `m_turnAngle` (documented as radians, `VehicleHandling.h:16`). Wheel positions are then advanced by `sin(m_turnAngle) * turnStep`, mixing metres and radians. The model is not physically meaningful.
- Remediation: Replace with a proper kinematic bicycle/ackermann model using consistent units, or clearly mark as a placeholder pending implementation.

**P12 — `F:\AG3D\AG3dC++\src\Physics\Vehicles\VehicleDamage.cpp` and `Suspension.cpp` — stubs with no physics**
- `VehicleDamage::ApplyDamage` (`VehicleDamage.cpp:7-12`) only prints damage values. `Suspension::ApplySuspension` (`Suspension.cpp:7-12`) only prints wheel radius/width. No spring/damper or damage logic exists.
- Remediation: Implement spring/damper suspension and per-part damage application, or remove from the physics build.

### 3.5 Ragdoll (real PBD active ragdoll)

`ActiveRagdoll.h` (211 lines), `ActiveRagdoll.cpp` (587 lines). Position-based active ragdoll with distance/cone/ground constraints, hit propagation, two-bone IK, and sleep state.

**P13 — `F:\AG3D\AG3dC++\src\Physics\Ragdoll\ActiveRagdoll.cpp:311` — frame-rate-dependent damping**
- `const float dampingFactor = std::max(0.0f, 1.0f - (1.0f - m_tuning.linearDamping) * 60.0f * dt);` multiplies by the literal `60.0f`, so damping per frame scales with `dt` relative to a 60 Hz assumption. Behavior changes with timestep.
- Remediation: Express `linearDamping` as a per-second coefficient and apply `pow(1.0f - damping, dt)` or `1.0f - damping * dt` without the `60.0f` constant.

**P14 — `F:\AG3D\AG3dC++\src\Physics\Ragdoll\ActiveRagdoll.cpp:235-243` — division by zero when both joint bones have zero mass**
- `totalMass = parent.inverseMass + child.inverseMass;` then `parent.position += correction * (parent.inverseMass / totalMass);`. If both bones have `mass == 0` (inverseMass == 0), `totalMass == 0` → division by zero → NaN positions. Default bones all have mass > 0, but data-driven skeletons could zero out both ends of a joint.
- Remediation: Guard `if (totalMass <= kEpsilon) continue;` (skip static-static joints) before dividing.

**P15 — Informational: prior energy-pump fixes ARE present (no new defect)**
- The solver deliberately avoids folding velocity into position corrections (`SolveDistanceJoints`, `:237-241`), aligns `previousPosition.y` after ground push (`:280`), caps per-frame solver displacement (`:350-358`, `kMaxSolverDisplacement = 0.08f`), and re-derives velocity after the solver (`:373`). These match the remediation recorded in `docs\AUDIT_v22.md`/`docs\TESTS_v22.md`. `ragdoll_tests` still reports 4 known failing checks (gravity/COM, joint distance, animation blending) — accepted exception, tracked in `tools\v22_verify.cmd`.

### 3.6 Physics round-up

| Subsystem | Files | Status |
|-----------|-------|--------|
| Water legacy (Buoyancy/Height/Quads) | 6 | Stub/placeholder (P1-P3) |
| Water v22 BuoyancyV22 | 2 | Real implementation; minor observations (P4-P6) |
| Prop Destruction | 2 | Real; division-by-zero + unused recoveryRate (P7-P9) |
| Vehicles (Handling/Damage/Suspension) | 6 | Placeholders; hard-coded dt + unit mismatch (P10-P12) |
| Ragdoll (ActiveRagdoll) | 2 | Real; frame-rate damping + zero-mass guard (P13-P14); prior fixes verified (P15) |

---

## 4. Cross-cutting findings (carried from prior `AUDIT_v22.md`, `dump2.txt` lines 3298-3701)

Reproduced for completeness because they outrank physics findings in severity.

### 4.1 Crash root cause — S1 (definitive): `whiteTexture` double ownership → double-free

`F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp`:
- `:1170` — `std::unique_ptr<Texture2D> whiteTexture;` is a SECOND owning pointer.
- `:1172` — `textureCache` (`unordered_map<string, unique_ptr<Texture2D>>`) owns every `CreateTexture` result.
- `:3398-3401` — `CreateWhiteTexture()` wraps the cache-owned raw pointer in `whiteTexture.reset(...)`, creating a second owner.
- `:1851` — `Shutdown()` calls `textureCache.clear()` (first delete of the Texture2D).
- `:2038` — `whiteTexture.reset();` deletes the same object again → `RtlFreeHeap` → `0xC0000374` STATUS_HEAP_CORRUPTION.

Remediation (from audit §1): make `whiteTexture` a non-owning raw pointer alias of the cache (`EditorApp.cpp:1170`, `:3400`, `:12037`, `:2038`), so `textureCache.clear()` is the single delete. Add an Initialize/Shutdown + forced-failure regression test under ASan.

### 4.2 Security audit — F-01 .. F-18 (summary)

Detail in `dump2.txt` `docs\AUDIT_v22.md`, lines 3433-3701 (security addendum). Release-build assumptions verified: `Assert`/`TrapGE`/`RAGE_ASSERT` compile to nothing; `AssertVerify` → `(x)` (no trap); `gnetAssertf`/`gnetVerify` log-and-continue; `DEV_ONLY(...)` is empty; `scrProgram::operator[]` bounds check is `DEV_ONLY` → absent in release.

| ID | Sev | Area | Finding |
|----|-----|------|---------|
| F-01 | CRITICAL | Script VM | Unchecked `pc` dispatch + unchecked 16-bit native index → OOB function-pointer call from forged `.sco` (RCE-class). `thread.cpp:1002,1011,1155`; `program.h:69-75,158`. |
| F-02 | HIGH | Network/LZ4 | Player-card blob: header read before size check; `LZ4_decompress_fast` with no source bound → heap OOB read. `PlayerCardDataParserHelper.cpp:71-107,405`. |
| F-03 | HIGH | Format strings | Untrusted strings passed as `format` to unsized `formatf`/`vsprintf` across script/audio/AI/network. Many sites (`commands_datafile.cpp`, `NetworkVoiceSession.cpp:75`, `VehicleDebugInfo.cpp:414...`, `CloudManager.cpp:1329` 64-byte buffer). |
| F-04 | HIGH | Asset loader (GLB) | Uncaught `json::parse`, unvalidated `bufferView`/`accessor`/index (OOB via `-1`), unbounded `reserve(count)`. `tiny_gltf.cpp:73,248-326`. |
| F-05 | HIGH | Asset loader (OBJ/AGMAT) | Unchecked face indices (0 → 0xFFFFFFFF wrap); `resize((size_t)count)` from untrusted int. `ModelImporter.cpp:52,147-148`. |
| F-06 | MED-HIGH | Path traversal / fixed buffer | `..` never filtered; `formatf` into 64-byte `m_szCloudPath`; server-controlled paths. `UserContentManager.cpp`, `CloudManager.cpp:1329` (`CloudManager.h:325-326`). |
| F-07 | MEDIUM | Transport security | Plaintext HTTP for auth/registration/telemetry incl. CD-key registration. `HttpUpload.cpp:1013,1015,2503,2506`; `savegame_queued_operations.cpp:5400`. |
| F-08 | MEDIUM | JSON parser | `RsonReader::ValidateJson` recursion, no depth cap → stack exhaustion. `rson.cpp:2105-2500`. |
| F-09 | MEDIUM | Bitbuffer | `numBytes << 3` int overflow; `CanReadBits` accepts negative counts. `bitbuffer.cpp`. |
| F-10 | MEDIUM | Release semantics | Bare `AssertVerify(x);` as guard silently continues in release. `NetworkTextChat.cpp:390`. |
| F-11 | MEDIUM | RNG | Time-seeded PRNG for network-visible values. `NetworkTelemetry.cpp`, `NetworkObjectMgr.cpp:286`. |
| F-12 | MEDIUM | Anti-tamper | CRC32/Jenkins hashes; unsigned scripts/assets; hardcoded HMAC salts. `ragesechashutility.h:14-24`, `livep2pkeys.cpp`. |
| F-13 | MEDIUM | Script authenticity | `.sco`/`.agsc` unsigned → with F-01, running untrusted script = RCE. |
| F-14 | MEDIUM | LZ4 (cache) | Same unbounded `LZ4_decompress_fast` in `netCatalogCache`. `Catalog.cpp:2297-2300,2554`. |
| F-15 | LOW | Settings | Uncaught `std::stoi/stof`; raw POD `memcpy` of `EngineSettings`. `EngineSettings.cpp:246-291`; `ProjectSerializer.cpp:589-610`. |
| F-16 | LOW | Hygiene | Unbounded `vsprintf` into 256-byte buffer; double-format. `VehicleDebugInfo.cpp:414,438,463`. |
| F-17 | LOW | Determinism | Wall-clock seeds; hash-order dependence. |
| F-18 | INFO | Authenticity chain | No end-to-end signatures; encryption is obfuscation. |

Remediation order (P0 ship-blockers): F-01, F-02, F-04, F-03, F-07 → then F-05/F-06/F-08/F-09/F-10/F-12/F-13.

### 4.3 Determinism violations — V1 .. V5 (from `docs\AUDIT_v22.md` §5)

- **V1** `src/PCG/BuildingGenerator.cpp:100-127` — private `Rng` (xorshift32) instead of `ag3d::DeterministicRng`; seed 0 maps to `0x9e3779b9u` vs engine `0x6D2B79F5u` (`Core/Math/AGMath.h:874-875`).
- **V2** `src/PCG/CityRoadGridGenerator.cpp:67-75` — stateless `Hash01` is a second randomness mechanism.
- **V3** Four duplicate `DeterministicRng` classes (`Core/Math/AGMath.h:872-907`, `AI/AIMath.h:142-166`, `Environment/Atmosphere/AtmosphereMath.h:236-256`, `Gameplay/Weapons/GameplayMath.h:181-205`).
- **V4** `Core/Math/AGMath.h:73` — `ApproxEqual` defined, zero call sites.
- **V5** `src/Physics/Vehicles/VehicleHandling.cpp:11` — hard-coded `dt = 0.016f` (see P10 above; still present).

### 4.4 Contract violations (`docs\AUDIT_v22.md` §2)

- Shader-model contract: code builds SM 5.0 but `Website/index.html:200` advertises "Shader Model 6.0+" (contradiction).
- 33.3 ms/frame Series S budget not demonstrated; `ReHumanLod.h:31` hard-codes 16.667 ms.
- `BuildingGenerator.cpp:1164-1168` monotonic-tier invariant is an `assert` (disabled in Release).

### 4.5 Perf hotspots (`docs\AUDIT_v22.md` §4)

Per-frame allocations in `EditorApp.cpp`: world-matrix/AABB rebuild per entity (:11844-11882), per-frame `LoadTexture` path concat (:11897, :12686-12688), three scratch heap allocations per frame (:13445-13446, :12784-12785, :13509-13510), ~15k `MeshVertex` push_backs + 735 KB `memcpy` per frame (:13008-13055), mid-frame `UploadBuildingLod()` + `CreateCommittedResource` (:12822-12828), ~83k `SampleTerrainHeight` + new GPU buffers in one frame (:7614-7638), ReHuman pose computed and discarded every frame (:11582-11605). No automated 33.3 ms gate exists.

### 4.6 TODOs / dead code / stubs (`docs\AUDIT_v22.md` §3)

- `src/Core/ProjectSerializer/ProjectSerializer.cpp:86-95` — nine serialization sections not written; `archive.section_count = 0` (:79); `.agproj` silently loses scene content.
- `src/Editor/EditorApp.cpp:11599-11604` — full ReHuman pose computed and discarded every frame.
- `src/Editor/Main/EditorMain.cpp:5-8` — stale v16 build stamp.
- `src/World/Map/InteractiveWorldMap.cpp.new` — stray backup file in `src/`, not part of build.
- `src/Physics/Ragdoll/ActiveRagdoll.cpp:42-43` and AI files — unnamed/unused parameters (`dt` unused in TaskFSM).

---

## 5. Dump inventory

`F:\AG3D\Release\dumps\` contains `dump1.txt` (2.7 MB), `dump2.txt` (2.6 MB), `dump3.txt` (2.6 MB), plus `write_final.py`.

- **dump1** — concatenated engine sources + docs: AI tests, ENGINE_DOCS.md, FoliageSystem, LPPE, ModelHierarchy tests, OpenWorldProject, Player tests, Ragdoll tests, SceneSerializer tests, TerrainSystem, WaterSimulation, Website/features.html, WorldPartition, docs (BUOYANCY, INTEGRATION, REHUMAN, SHADERS_v22UI), hybrid_engine.cpp, imgui.h.
- **dump2** — AG3D tests/sources/docs (Atmosphere_tests, CityRoadGridGenerator_tests, GameplayWeapons_tests, LPPE.h/.md/.cpp, MIGRATION_PLAN.md, ModelHierarchy.cpp, OpenWorldScene.h/cpp+tests, ProceduralFoliage_tests, Streaming_tests, Website/roadmap.html, WorldPartition.cpp), then the prior `docs\AUDIT_v22.md` (crash + security), `docs\SHADERS_v22FX.md`, `docs\TESTS_v22.md`, `docs\V22D.md`, `docs\V22_PLAN.md`, `docs\WEBSITE_v22.md`, `engine_settings.py`, then third-party `imgui.cpp`, then more AG3D source (settings_fields.h, AI, Assets, Audio, Camera, Characters/ReHuman, Core, Editor/EditorApp.cpp, Shaders, tools, v22_* tests).
- **dump3** — AG3D tests/headers/docs (BuildingGenerator_tests, Camera_tests, EditorWorkspace.h, LPPE_tests, ModelHierarchy.h, OpenWorldProject.h/cpp+tests, ReHuman_tests, TerrainPartition_tests, TerrainSystem.h, WaterSimulation.cpp, Website, ag_world_editor.cpp, build_all.py, docs AUDIO/GAMEPLAY/NAV/PCG/PRESETS/PROPS/SHADERS_v22RH/V22E/WEAPONS, imconfig.h), then third-party imgui libs (imgui_draw, impl_dx12, impl_win32, tables, imstb*), then AG3D source including **all `src/Physics/` files** (Ragdoll/ActiveRagdoll, Vehicles/Suspension/VehicleDamage/VehicleHandling, Water/Buoyancy/WaterHeight/WaterQuads/v22/BuoyancyV22).

All Physics files were audited from the on-disk sources in `F:\AG3D\AG3dC++\src\Physics\` (identical content to the dump3 copies).

---

## 6. Tests (`v22r_q04_tests.cpp`)

The audit plan called for creating and running a new tests file `v22r_q04_tests.cpp`. This was **not created** because the write constraint permits only this report file (`docs\REVIEW_v22_q04.md`); no source or test file may be written.

Existing physics-relevant test coverage (reference only):
- `F:\AG3D\AG3dC++\GameplayWeapons_tests.cpp` (dump2:755) — weapon fire rate, magazine, reload, projectiles (bullet/grenade/homing missile), explosion damage falloff & line-of-sight.
- `F:\AG3D\AG3dC++\Atmosphere_tests.cpp` (dump2:2) — TimeCycle, WeatherSystem, determinism.
- `F:\AG3D\AG3dC++\Streaming_tests.cpp` (dump2:2184) — SpatialOctree, WorldStreamer tiers/hysteresis/determinism.
- `F:\AG3D\AG3dC++\ProceduralFoliage_tests.cpp` (dump2:1883) — foliage system, tree generator LOD.
- `F:\AG3D\AG3dC++\BuildingGenerator_tests.cpp` (dump3:2) — building mesh winding, monotonic tier taper, indestructibility of downtown/v22 archetypes under impact (`ApplyImpactDamage`).
- `F:\AG3D\AG3dC++\Camera_tests.cpp` (dump3:157) — GameplayCamera, CameraEffects (trauma/shake determinism).
- `F:\AG3D\AG3dC++\LPPE_tests.cpp` (dump3:1141) — LPPE clustering/LOD.
- `F:\AG3D\AG3dC++\TerrainSystem.h` (dump3:2581), `WaterSimulation.cpp` (dump3:2635).

**Recommended `v22r_q04_tests.cpp` content (to be added when the write constraint is lifted):**
1. BuoyancyV22: float a hull on a flat surface, assert settled depth ≈ mass/(rho*area) and that total energy decays with damping.
2. BuoyancyV22: wave-following aligns hull pitch/roll toward surface normal; `GetMetrics().finite == true` over N seconds.
3. PropDestruction: impact below threshold → `!broke` and crack progress small; at/above threshold → `broke == true`; assert no NaN when `breakForceThreshold` is driven to edge values (guard against P7).
4. ActiveRagdoll: drop skeleton onto ground, assert COM falls and kinetic energy → 0 (sleep), no NaN over 500 steps; assert joints stay near rest length.
5. VehicleHandling: assert that using a non-0.016 dt produces consistent results (exposes P10/P11 hard-coded timestep).

---

## 7. ROUND 2 — Security audit (summary)

Carried forward from `docs\AUDIT_v22.md` (§Security Audit, dump2.txt lines 3433-3701). Release-build assumptions verified: `Assert`/`TrapGE`/`RAGE_ASSERT` compile to nothing; `AssertVerify` → `(x)` (no trap); `gnetAssertf`/`gnetVerify` log-and-continue; `DEV_ONLY(...)` is empty; `scrProgram::operator[]` bounds check is `DEV_ONLY` → absent in release.

**Top security findings:** F-01 (script VM RCE, critical), F-02 (LZ4 player-card OOB, high), F-03 (format-string-as-data, high), F-04 (GLB loader OOB, high), F-05 (OBJ/AGMAT loader, high), F-06 (path traversal), F-07 (plaintext HTTP incl. CD-key), F-08 (unbounded JSON recursion), F-10 (bare AssertVerify guards).

**Immediate remediation:** bounds-check `pc` and native index in the script VM; switch `LZ4_decompress_fast` → `_safe` with source bound; replace every unsized `formatf(dst, src)` with sized `formatf(dst, sizeof dst, "%s", src)`; harden GLB/OBJ/AGMAT loaders (try/catch, index & count validation); enforce HTTPS and drop plaintext CD-key endpoints.

---

## 8. ROUND 3+ — remaining audits (planned until exhausted)

Rounds not yet executed in detail: deeper source rounds on `src/Editor` (EditorApp.cpp crash surface), `src/Core` (serializers, math), `src/PCG` (building/road generators), `src/Gameplay`, `src/Environment`, `src/Renderer` (D3D12), `src/World`, `docs/`, `tools/`, `Website/`. Each will be reported with exact `path:line` findings to this same report file (or subsequent `REVIEW_v22_q*` files if the constraint allows only one file — then appended here).

Per the constraint, no further files are written; additional round findings are appended to this report.

---

## 9. Consolidated remediation plan (priority order)

1. **P0 Crash:** Fix `whiteTexture` double ownership → single owner = `textureCache` (`EditorApp.cpp:1170,3400,12037,2038`). Add ASan Initialize/Shutdown regression test.
2. **P0 Security:** F-01 script VM bounds (pc + native index); F-02 LZ4 safe decompress; F-04 GLB loader hardening; F-03 sized format calls; F-07 HTTPS everywhere.
3. **P1 Physics:** `PropDestruction.cpp:32,46` division-by-zero guard; `recoveryRate` decay (`PropDestruction.h:19`); `VehicleHandling.cpp:11` remove hard-coded `dt`; `VehicleHandling.cpp:16-22` fix unit mismatch; `ActiveRagdoll.cpp:311` frame-rate damping; `ActiveRagdoll.cpp:235` zero-mass guard.
4. **P1 Physics stubs:** Implement or deprecate `Buoyancy.cpp`, `WaterHeight.cpp`, `WaterQuads.cpp`, `VehicleDamage.cpp`, `Suspension.cpp`.
5. **P2 BuoyancyV22:** verify `Quat::FromAxisAngle` axis normalization (`:218`); confirm wave-follow damping sign (`:169`); clamp hull extents (`:45`).
6. **P2 Determinism:** consolidate `DeterministicRng` (V3), align PCG RNG to engine RNG (V1), use `ApproxEqual` (V4).
7. **P2 Contracts:** fix `Website/index.html:200` SM 6.0+ claim → SM 5.0; make monotonic-tier check runtime (`BuildingGenerator.cpp:1164`).
8. **P2 Perf:** address EditorApp per-frame allocations (§4.5); add 33.3 ms gate.
9. **P3 Security rest:** F-05..F-18 per remediation order in §7.
10. **Tests:** create `v22r_q04_tests.cpp` (content in §6) when the write constraint permits; run the full ctest suite.

---

*End of report. No source file was modified; this document is the only file written.*

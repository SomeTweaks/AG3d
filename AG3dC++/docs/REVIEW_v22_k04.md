# AG3D v22 — Review `k04` — Physics Round 5 + Security Round 2

Source tree: `F:\AG3D\AG3dC++`
Report: `docs\REVIEW_v22_k04.md`
New tests: `v22r_k04_tests.cpp`
Audited dumps: `Release\dumps\dump{1,2,3}.txt` (read fully, no sampling).

## Scope & method
- Round 5 (this session): `src\Physics\` — all 13 files, one finding block per file (Ragdoll, Water x4, Vehicles x4, PropDestruction).
- Round 2: security survey of the Physics sources plus editor/PCG/LPPE surfaces visible in the dumps.
- Round 3+: short summary of remaining modules (AI, Atmosphere, Gameplay, Camera, CityRoads/PCG, BuildingGenerator, LPPE, Editor, Serialization, Shaders).
- Existing reference tests: `Ragdoll_tests.cpp` (known to still fail — ragdoll instability out of scope per ENGINE_DOCS v22 changelog), `v22i_buoyancy_tests.cpp` (covers `BuoyancyV22` thoroughly).
- Conventions: Y-up, left-handed, CW winding, C++20, deterministic simulation (no `rand()`, fixed step or substepped, `ApproxEqual`-style compares).

---

## Round 5 — Physics (`src\Physics\`)

One short finding block per file.

### 1. `src\Physics\Ragdoll\ActiveRagdoll.h` (211 L) — CLEAN
- Well-documented, deterministic, renderer-free; depends only on `Core/Math/AGMath.h`.
- `Bone(int)` const + mutable overloads both documented to return a `static` fallback on out-of-bounds (behaviour implemented in .cpp — see below).
- No mutable statics in the header itself.

### 2. `src\Physics\Ragdoll\ActiveRagdoll.cpp` (587 L) — HIGH
- `Bone(int)` const & non-const both return a **shared `static RagdollBone fallback`** on index out of bounds (L148–162). Silent OOB swallowing; the static is shared across calls and threads ? not thread-safe, and a caller can mutate the fallback via the non-const overload, corrupting the "const" view.
- `SolveDistanceJoints()` (L208–244): `totalMass = parent.inverseMass + child.inverseMass`. If both connected bones are static (`inverseMass == 0`), `totalMass == 0` ? `correction * (0/0)` = NaN injected into positions. The NAN guard at L299–309 / L335–340 / L362–367 resets on detection, but the divide-by-zero is a latent crash/NaN path (e.g. a ragdoll fully constrained to static world bones).
- `Step()` damping factor (L311): `1 - (1 - linearDamping) * 60.0f * dt` **hard-codes a 60 FPS assumption**. With any `dt != 1/60` the per-second damping is wrong (under-damped at higher fps, over-damped at lower) — breaks determinism under variable step.
- `ApplyHit()` (L390–451): knockback (L436–440) added directly to Pelvis/Chest velocity **without `inverseMass` scaling**, inconsistent with the impulse path (L409) which scales by `inverseMass`. Damage uses undocumented `* 0.1f` constant (L407).
- `zoneDamageMultipliers[std::min(zone, HitZone::Limbs)]` (L404) clamps safely into the 3-entry array — OK.
- The v22 energy-pump fix (velocity never folded into position corrections) is present and documented (L237–241) — good. ENGINE_DOCS v22 changelog correctly notes remaining ground/cone/distance instability keeps `ragdoll_tests` failing (out of scope).

### 3. `src\Physics\Water\Buoyancy.h` (8 L) — STUB
- Placeholder `Calculate(float mass)` returns `mass * 9.81f` ("placeholder gravity"). Not real buoyancy; not deterministic-correct flotation.
- Includes `WaterQuads.h` but never uses it.

### 4. `src\Physics\Water\Buoyancy.cpp` (5 L) — STUB
- `return mass * 9.81f; // placeholder gravity`. Weight only, no displaced volume, no water interaction.

### 5. `src\Physics\Water\WaterHeight.h/cpp` (10 + 5 L) — STUB
- `GetHeight()` returns `0.0f` placeholder. No wave/terrain height sampling.

### 6. `src\Physics\Water\WaterQuads.h/cpp` (14 + 4 L) — STUB
- Plain `WaterQuad` data struct with Hungarian `m_f*` members (`m_fDampening` — misspelled "Damping"). `.cpp` is empty (comment only). No behaviour.

### 7. `src\Physics\Water\v22\BuoyancyV22.h` (294 L) — GOOD (design)
- Deterministic, renderer-free, sample-based hull flotation; depends only on `AGMath.h`; no heap allocations in `Step()`.
- `WaveSurface::Evaluate` (L81–133): Gerstner waves, analytic normal, surface velocity; skips degenerate waves (wavelength/amplitude <= eps); deep-water dispersion `sqrt(g/k)*0.9f` for `speed <= 0`. Well guarded.
- `InverseInertiaDiagonal` (L33–48): guards against zero inertia (`safe = 1e-6`). Good.
- `ExtractPitch`/`ExtractRoll` (L50–60): `asin`-based — gimbal-lock at ±90° but acceptable for attitude metrics.
- `BuoyancyTuning` all public — ImGui-friendly.
- **Bug (wave-following damping sign)** `EvaluateForces` L169–170: `tFollow = axis * (waveFollowGain * tiltAngle + waveFollowDamping * omegaAlong)`. The comment claims "gain and damping terms add" as a restoring torque, but **damping must oppose motion** (subtract `omegaAlong`). Adding it injects energy when the hull rotates toward alignment ? anti-damping / instability. Sign error.
- `EvaluateForces` drag (L119–121) and global linear/angular damping (L178–185) are correctly signed (oppose velocity).

### 8. `src\Physics\Water\v22\BuoyancyV22.cpp` (292 L) — GOOD (impl)
- Mirrors header findings; wave-following damping sign bug present (L169–170).
- `Step()` sub-stepping (L226–243): `subSteps` clamped to `[1, maxSubsteps]`, but when `dt` is large and `subSteps` is capped by `maxSubsteps`, `subDt = dt/subSteps` can exceed `maxSubstepDt` (e.g. dt=1.0 s, maxSubsteps=4 ? subDt=0.25 s >> 1/60). Comment says "bounded sub-steps of fixed size" but `subDt` is not clamped to `maxSubstepDt` in the capped case. Large dt ? large sub-step ? potential instability.
- `UpdateMetrics` kinetic energy `omega^2 / invI` = `omega^2 * I` — correct. Finiteness check does not verify quaternion normalization.

### 9. `src\Physics\Vehicles\VehicleHandling.h/cpp` (30 + 26 L) — PLACEHOLDER
- Mixes tuning (`maxSpeed`, `acceleration`) with state (`m_currentSpeed`, `m_turnAngle`) in one struct; inconsistent `m_` naming.
- `ApplyHandling()` uses **`static const float dt = 0.016f`** hard-coded 60 FPS (cpp L11) — no delta-time parameter; non-deterministic under variable frame rate; unconditionally accelerates every call (no throttle/brake/friction) ? vehicle always accelerates to `maxSpeed`.
- `turnStep = turnRadius * dt` (cpp L16): `turnRadius` (metres) misused as an angular rate; units wrong.
- Wheel position update (cpp L20–21) is physically meaningless (spirals wheels via sin/cos of turn angle).
- `std::cout` in simulation code (cpp L23) — platform/IO dependency, breaks the determinism guidelines (ENGINE_DOCS L510–515), information leakage, perf.

### 10. `src\Physics\Vehicles\VehicleDamage.h/cpp` (15 + 14 L) — PLACEHOLDER
- `std::vector<float> hullDamage/wheelDamage`; `ApplyDamage()` only prints values via `std::cout`. No actual damage application, no thresholds, no health state.

### 11. `src\Physics\Vehicles\Suspension.h/cpp` (22 + 14 L) — PLACEHOLDER
- `Wheel{radius,width,load}`; `Suspension{springRate,damperRate}`. `ApplySuspension()` only prints radius/width via `std::cout`. No spring/damper physics, no load transfer, no contact.

### 12. `src\Physics\PropDestruction\PropDestruction.h` (85 L) — GOOD design
- Two-stage destruction documented; `PropDestructionConfig`/`PropDestructionResult` well shaped; `fragmentOnBreak` flag present.
- `CheckBreak()` is `const` but mutates **`mutable float m_crackProgress`** (documented, L65–66). Not thread-safe; const callers observe/cause state change.
- `recoveryRate` config field (L19) is **never read anywhere** — damage never recovers despite the field existing (documented gap).

### 13. `src\Physics\PropDestruction\PropDestruction.cpp` (59 L)
- `CheckBreak` (L13–40): `impactForce >= breakForceThreshold` ? `broke=true`; sub-threshold accumulates `m_crackProgress = Saturate(m_crackProgress + frac * 0.1f)` (L34). `recoveryRate` unused (permanent damage only).
- `ApplyBendImpulse` (L42–53): same mutable crack accumulation; `recoveryRate` unused.
- `fragmentOnBreak` is read nowhere — `CheckBreak` returns `broke=true` but spawns no RigidBodies/debris (caller's responsibility, not enforced here).
- Default configs defined L4–6.

---

## Round 2 — Security

Surveyed the Physics sources plus editor/PCG/LPPE surfaces from the dumps.

- **S1 — Thread-unsafe mutable state in const methods.** `PropDestruction::CheckBreak` (`const`) mutates `m_crackProgress` (`PropDestruction.cpp` L34); `ActiveRagdoll::Bone(int)` returns a shared `static` fallback (`ActiveRagdoll.cpp` L148–162). Data races / silent corruption under concurrent access (editor inspector + simulation thread). Severity: medium.
- **S2 — Silent out-of-bounds with shared static fallback.** `ActiveRagdoll::Bone(int)` (L148–162) returns a static fallback instead of asserting/throwing on invalid index. Callers may read/write unintended shared state; masks programming errors. Severity: low-medium.
- **S3 — Arbitrary file/path access via editor drag-drop & content browser.** `EditorWorkspace::AcceptTextureDrop`/`RenderMainViewport`/`RenderContentBrowser` (`EditorWorkspace.h`) accept dropped model/texture paths and iterate `fs::directory_iterator` with no project-root sandboxing. A dropped payload can read/load arbitrary files (`material.Load(selectedAssetPath)` L883, `requestModelLoad` L1037). Severity: medium (editor-only, local).
- **S4 — Platform IO inside simulation.** `std::cout` in `VehicleHandling::ApplyHandling` (`VehicleHandling.cpp` L23), `VehicleDamage::ApplyDamage` (L9–11), `Suspension::ApplySuspension` (L10) — non-deterministic output, potential info leakage, violates the engine's determinism guidelines. Severity: low.
- **S5 — Non-standard / unpredictable RNG.** `FoliageSystem` (`FoliageSystem.cpp`) calls `random<double>()`, `randomDouble()`, `randomUniform` and `<cstdlib>` `random()` — none are standard C++; behavior/seed unspecified ? non-deterministic placement, unpredictable asset distribution. Severity: low.
- **S6 — Unreleased COM resources.** `FoliageType.vertexBuffer/indexBuffer` are owning `ID3D12Resource*` (`FoliageSystem.h` L758–759) but `ClearAll`/`~FoliageSystem` never `Release()` them ? GPU memory leak. Severity: low.
- **S7 — Latent divide-by-zero / NaN injection.** `ActiveRagdoll::SolveDistanceJoints()` (`ActiveRagdoll.cpp` L235) divides by `totalMass` which is 0 for two static bones. `LPPE::Quantize` (`LPPE.cpp` L860–868) throws on out-of-range coordinates (DoS vector via malformed mesh). Severity: low-medium.

No cryptographic secrets, hard-coded credentials, or network-facing surfaces found in scope.

---

## Round 3+ — Remaining modules (short summary)

From the dumps (tests/docs/sources scanned):

- **AI** (`AI_tests.cpp`): TaskFSM, Perception, RoadNetwork, PopulationSpawner deterministic and well tested; uses `DeterministicRng` (xorshift) — conforms to determinism guidelines. No new findings.
- **Atmosphere** (`Atmosphere_tests.cpp`): TimeCycle/WeatherSystem deterministic; preset blending, transitions, lightning — fully tested, passing.
- **Gameplay/Weapons** (`GameplayWeapons_tests.cpp`): weapon fire-rate/magazine/reload, projectiles (bullet/grenade/missile), explosion damage falloff & LOS — deterministic, passing.
- **Camera** (`Camera_tests.cpp`): third-person/vehicle/cinematic/free-cam, spring damping, collision pull-in, shake trauma, raycast — deterministic, passing.
- **City roads / PCG** (`CityRoadGridGenerator_tests.cpp`, `BuildingGenerator_tests.cpp`): street grid, lots, props, road markings, intersection metadata, monotonic tier tapering, front-face winding (D3D12 BACK cull) validated per triangle — passing.
- **LPPE** (`LPPE.cpp/.h/.md`, `LPPEGpuMesh.cpp`, `LPPE_tests.cpp`): clustered mesh LOD, vertex quantization with range checks, cluster budget (`maxUniqueVertices=250000`), GPU upload validation of index/level ranges — robust; throws on budget exceeded (DoS guard, S7). `PhotorealWeathering.hlsl` has no entry point (noted in ENGINE_DOCS).
- **Editor** (`EditorWorkspace.h`): ImGui workspace, theming, drag-drop, content browser — see security S3. `PostQuitMessage(0)` on Exit (platform call, editor-only).
- **Serialization** (`SceneSerializer_tests.cpp`, ENGINE_DOCS v22): archive format v2 with section table, v1 loadable, corrupt-section validation — round-trip/legacy/corruption tests added.
- **Shaders** (`src/Shaders`, `v22fx/v22rh/v22ui`): all 40 entry points dxc-verified SM 5.0.
- **Ragdoll** (`Ragdoll_tests.cpp`): still fails (ground/cone/distance instability) — documented out of scope for v22 (ENGINE_DOCS v22 changelog). See Round 5 findings.

---

## Conclusion

Physics v22 is split between a strong, deterministic `BuoyancyV22` (one sign bug in wave-following damping; sub-step `dt` not clamped when capped) and placeholder/stub modules (Water v1 Buoyancy/Height/Quads; all three Vehicle modules). Ragdoll has the v22 energy-pump fix but still has OOB/static-fallback, static–static mass divide-by-zero, and 60 FPS-hard-coded damping issues. PropDestruction is well designed but `recoveryRate`/`fragmentOnBreak` are unimplemented and `CheckBreak` mutates state in a `const` method.

Security surface is modest (editor drag-drop sandboxing, thread safety, IO in simulation); no secrets or network surfaces in scope.

New test file: `v22r_k04_tests.cpp` covers the untested/placeholder Physics modules (PropDestruction, Vehicle stubs, Water stubs, Ragdoll guard cases) since `Ragdoll_tests.cpp` and `v22i_buoyancy_tests.cpp` already cover their primary domains.

# REVIEW_v22_d10.md — D10 re-audit (v22r)

Date: 2026-12-10. Auditor: explore (D10 respawn). Method: sequential dump read
(`Release\dumps\dump{1,2,3}.txt`, 46.6k/49.0k/51.7k lines) with per-file line
slicing (the `read` tool's `offset` param was dropped by the harness, so ranged
reads were done via PowerShell `Select-Object -Skip`). Line numbers below are
**dump lines** (stable for this audit); symbol names are given so fixes survive
drift. Vendored upstream code (`imgui*`, `imstb_*`, `stb_image.h`, tinygltf
includes) was identified and excluded from engine line-audit.

Deliverables from this audit:
- Tests: `F:\AG3D\AG3dC++\v22r_d10_tests.cpp` (new; build line in header).
- This report: `F:\AG3D\AG3dC++\docs\REVIEW_v22_d10.md` (new).

---

## Round 3 focus — src\Gameplay (all files, incl. v22)

Coverage: `Animation/ProceduralAnimator.{h,cpp}`, `Building/BaseBuilding.{h,cpp}`,
`Player/PlayerController.{h,cpp}`, `Weapons/{GameplayMath.h,Projectile.*,Weapon.*,
Explosion.*}`, `Weapons/v22/{BallisticsV22.*,WeaponTuningV22.*}`,
`v22/{MissionRunner.*,PickupSpawner.*}` — 13/13 files read in full.

### G1 — HIGH — BaseBuilding save/load is corrupt AND writes out of bounds
File: `src\Gameplay\Building\BaseBuilding.cpp` — `SaveBase()` / `LoadBase()`
(dump1:36940-37050 region); layout in `BaseBuilding.h::BaseSaveData` (dump1:28443-28451).
- `pieceData` is `std::array<std::uint32_t, 4>[128]` — **4 words per piece**.
  `SaveBase` writes `packed[4] = nameLen` and `memcpy(&packed[5], name, 30)` —
  indices 4 and 5 are **past the end** of each 4-word row. For i=127 this
  writes past `pieceData` into `pieceCount` and past the stack object
  (`BaseSaveData data;` is a local) → stack corruption. `LoadBase` mirrors the
  OOB read into `piece.displayName`.
- Word mix-up: save packs `type|gridSize|dims<<16..` into `packed[0]` and
  **position floats into packed[1..3]**; load reads *dimensions* from
  `packed[1..3]` (the position words) and zeroes the position ("placeholder"
  comment). Dimensions never round-trip; positions are always {0,0,0} on load.
- `(std::uint32_t)(piece.dimensions.x) << 16` — float→uint32 conversion of a
  float is not a bit cast; garbage/UB for any non-integral value.
Fix plan: widen the record to fixed `uint32_t[8]` (type+grid, dims as
bit-cast floats via `memcpy`, pos as bit-cast floats, nameLen) or move to the
ProjectSerializer-style length-prefixed writer; add round-trip + corrupt-file
tests; keep v1 files rejected by version (already rejected: `version != 1`).
A regression test is intentionally NOT linked in `v22r_d10_tests.cpp` until the
OOB is fixed (the current TU must not be compiled into the suite).

### G2 — HIGH — ProceduralAnimator does not compile and, when fixed, does not animate
Files: `src\Gameplay\Animation\ProceduralAnimator.h` (dump3:36582-36792) and
`...ProceduralAnimator.cpp` (dump1:28045-28355).
1. Header compile breaks: struct is declared `BipedParameters`/`QuadrupedParameters`
   but members/params use `BipedParams`/`QuadrupedParams` (undefined types);
   `struct WASDBinding {` is **never closed** — the "inline implementations"
   section that follows becomes members of the unterminated struct and the
   out-of-class constructor definitions are invalid there.
2. `Advance()` (dump1:28109):
   `m_gait.progress = fmod(m_gait.timer * m_isBiped ? m_bipedParams.gaitFrequency : m_quadParams.gaitFrequency, 1.0f);`
   parses as `fmod((timer*isBiped) ? A : B, 1.0f)` — ternary selects the
   *frequency*, so progress is the constant `fmod(freq,1)` (0.2 / 0.0) and
   never advances with time. Intended:
   `fmod(m_gait.timer * (m_isBiped ? m_bipedParams.gaitFrequency : m_quadParams.gaitFrequency), 1.0f);`
3. `m_gait.timer += dt` runs in `Advance()` **and** again in
   `AdvanceBiped`/`AdvanceQuadruped` → double time rate (also affects breathing).
4. `AdvanceQuadruped` head-bob writes `Head.position` after reusing
   `Head.rotation.w *= -1` as a "tail hack" — placeholder, fine to document.
Fix plan: fix header type names + close `WASDBinding`; fix precedence; remove
the duplicate increment (keep it in `Advance()` only, make
AdvanceBiped/AdvanceQuadruped take `progress`); then enable the disabled
ProceduralAnimator tests.

### G3 — MEDIUM — PlayerController::SnapToGround uses a magic snap depth
File: `src\Gameplay\Player\PlayerController.cpp`, `SnapToGround()` (dump1:28703-28721):
ray `maxDistance = distance / 0.25f` with `0.25f` hard-coded (should be
`m_tuning.groundProbeDistance`, 0.28). Net effect: max ray length ≈ 2.56 m
below the raised start (≈2.2 m below the feet) — the controller can snap the
player down onto geometry ~2 m below through gaps. Step-up itself is otherwise
correct (headroom check via `CanStand`, ground re-probe after move).
Fix: use `groundProbeDistance` in the divisor and assert `hit.point.y` within
one `stepHeight` of the feet before snapping.

### G4 — MEDIUM — ModelImporter::ParseOBJ accepts unvalidated face indices
File: `src\Assets\ModelImporter.cpp`, `ParseOBJ()` (dump2:26030-26090).
`mesh.indices.push_back(vi[i] - 1);` — `f 0 1 2` or negative OBJ indices
(`-1` relative indexing is legal in OBJ) wrap in `std::vector<uint32_t>` →
later `vertices[index]` is an OOB read. No `verts.size()` bound check on this
path (the newer `ModelHierarchy.cpp` OBJ loader does validate; this legacy path
is still reachable via `ImportModel()`).
Fix: reject `vi[i] <= 0` unless negative-relative handling is added, and clamp
`vi[i]-1 < verts.size()` before push_back (fail the import).

### B1 — HIGH (NEW, live tree only) — BallisticsV22 entry-point bisection is
broken; penetration budget is charged twice per region
File: `src\Gameplay\Weapons\v22\BallisticsV22.cpp`, `BallisticSim::Integrate()`
marched-sweep block ("Marched sweep: probe the segment every maxSubstepMeters").
The **dump snapshot** (dump3:38050-38090) used a single bisection with the
invariant low = clear / high = hit, and `entryPoint = high` (a hit point) —
correct. The **live file has since been rewritten** by a parallel agent into a
march + double bisection, and the rewrite is wrong:
1. The first bisection mutates `low` (last-clear march point) into a
   near-boundary **clear** point.
2. The `if (found)` block then re-runs a *second* bisection seeded with
   `hi2 = low` — a clear point — as the "hit" bracket. `hi2` can never move
   (no mid in [lo2, hi2] hits), so `entryPoint = hi2 = low` lands **outside**
   the region.
3. `projectile.insideMaterial = true` is set, but the next tick's start-of-tick
   probe at that outside entry point returns false → the region re-arms →
   the *same* region is entered and charged again: penetration budget is
   double-spent and the round embeds at the second entry instead of punching
   through.
Current test status: 1258 checks / 4 failures — all four are B1 (the contract
test pins correct behaviour and fails until it is fixed).
Repro: `v22r_d10_tests.cpp::TestBallisticsPenetrationBudget` (6 mm budget vs
two 4 mm Flesh slabs) — expects 1 Penetration + 1 Impact + 2.0 mm remaining;
live tree yields 1 Penetration + 1 Impact on the FIRST slab and 0 mm remaining.
Fix plan: delete the second re-run bisection and use the first bisection's
`hi` as the entry point; additionally, after a penetration, place the round a
confirmed-inside epsilon along velocity (or derive `insideMaterial` from
`probe(entry + dir * eps)`), so a boundary-converged entry can never re-arm
the region next tick. Keep `TestBallisticsPenetrationBudget` as the pinned
contract test.

### G5 — LOW — GameplayMath duplicates determinism primitives
`GameplayMath.h` re-implements `DeterministicRng`, `SampleCone`, constants
(dump3:37440-37675); `WeaponTuningV22.cpp` re-implements the same cone sampler
again (`SampleDirectionInCone`, dump1:30128-30151). The v22 duplication is
deliberate (module isolation) and documented, but the *legacy* Weapon/Projectile
RNG vs v22 RNG differ; keep the split documented in WEAPONS_v22.md so a future
unification regenerates golden hashes in the same commit.

### G6 — LOW / INFO (verified-good)
- `BallisticsV22.cpp` (dump snapshot) — single-bisection entry capture,
  bounded pool recycling with explicit `ExpireReason::Stopped`, quantized
  rolling hash: clean. **The live file regressed after the snapshot — see B1.**
- `WeaponSim` — whole-tick fire/reload, cumulative-pattern recoil with
  `MoveTowards` recovery, snapshot round-trip: clean (dump1:30170-30483).
- `MissionRunner` — 2-point-spline fallback correctly avoids the
  `SpatialSpline::PointOnSegment` p[p.size()] OOB (documented in its header,
  dump1:25565-25590 confirms the 2-point path reads `p[2]` on a 2-point
  vector); delivery event completes; bounded schedule.
- `PickupSpawner` — attempt-bounded placement, exact integer-tick respawn,
  stable placement hash: clean.
- `Explosion` / `Projectile` — saturating falloff, guarded divisions, grenade
  bounce/resolution sound; `Projectile::Update` ground fraction denominator
  guarded.
- `PlayerController::Step` overall: coyote/buffer/stamina/step-up logic correct;
  only G3 found.

---

## Round 2 focus — security (parsers, serializers, file I/O)

### S1 — HIGH — BaseBuilding OOB (same as G1; security view: stack corruption
from a crafted/imported base file — `SaveBase` corrupts the stack via
`packed[4..5]` of the local `BaseSaveData`; `LoadBase` OOB-reads attacker
bytes into `displayName`).

### S2 — HIGH — ModelImporter (`src\Assets\ModelImporter.cpp`)
- `ParseOBJ`: unbounded face indices (G4) → OOB read from a malformed .obj.
- `LoadAGMAT` (dump2:26140-26158): `int count; f >> count;` — no stream-state
  check, no cap; a negative/huge count drives
  `subMaterials.resize(static_cast<std::size_t>(count))` →
  `std::length_error`/wrap/alloc-fail crash. Any error in mid-stream leaves
  partially-parsed state without detection.
Fix: validate `count >= 0 && count <= kMaxSubMaterials (e.g. 4096)`, check
`f.good()` after every extraction, fail closed.

### S3 — MEDIUM — EngineSettings INI parse throws on malformed values
File: `src\Core\EngineSettings\EngineSettings.cpp` (dump3:32644-32654): keys are
applied with `std::stoi` / `std::stof`, which throw `std::invalid_argument` /
`std::out_of_range` on garbage ("rendering.fov=abc"). One bad line in a
settings file crashes the editor at startup. Fix: use the strict
no-throw parsers already written in `QualityPresets.cpp`
(`ParseIntValue`/`ParseFloatValue` saturate and never throw) or wrap in
try/catch + reject the line.

### S4 — LOW — WeaponTuningV22 text deserializer numeric handling
`ReadInt`/`ReadFloat` (dump1:30004-30062) use `strtol/strtof` without
`errno`/range checks; `startingReserveAmmo` is taken verbatim, and
`CompleteReload` treats `m_reserveAmmo < 0` as *infinite reserve* — a crafted
weapon-def payload with `startingReserveAmmo=-1` grants unlimited ammo.
`magazineCapacity` is clamped at use sites. Fix: sanitize in
`DeserializeWeaponDef` (clamp reserve to [0, 1<<20], clamp negatives of
recoil/spread fields) or treat negatives as parse failure.

### S5 — LOW — ProjectSerializer robustness notes
`src\Core\ProjectSerializer\ProjectSerializer.cpp`:
- `BuildArchive` writes EngineSettings through `uint8_t payload_buffer[256]`;
  `SerializeEngineSettingsPayload` returns 0 when `sizeof(EngineSettings) > 256`
  and the section is silently written **empty** (no error). Currently
  `sizeof(EngineSettings) <= 256` (the round-trip test passes: default
  `rendering.fov = 75.0f` at dump3:32418 vs test's 88.0f), but nothing pins it.
  Fix: `static_assert(sizeof(EngineSettings) <= 256)` or fail `BuildArchive`.
- EngineSettings payload is a raw `memcpy` of the struct — padding/ABI-dependent
  by design ("matching the original stub"); document or move to field-wise
  serialization before any cross-version save.
- Reader (`BinaryReader::Take`, section-table validation, offset/size range
  checks) is correct; string length capped at 1 MiB. Good.

### S6 — LOW — Scene path strings are not sanitized
`SceneSerializer.cpp` stores `entity.sourcePath` / `albedoPath` /
`assetArchives` verbatim; they are later opened by the editor. Within the
local-trust editor model this is acceptable, but imports from untrusted
.agproj/.AGSC can reference absolute/UNC paths. Fix (follow-up): resolve
against the project root and reject `..`/drive-absolute entries at load.

### S7 — INFO — env-driven outputs in the editor harness
`EditorMain.cpp` honours `AG3D_SCREENSHOT=<path>` (dump1:27289) — writes an
arbitrary caller-chosen path. Fine for the CI harness; document that it must
not be enabled in shipped builds.

### S8 — GOOD (verified clean)
- `SceneSerializer.cpp`: `Has()`-guarded reader, payload-size-equals-file
  remainder, per-collection count caps, AGPAK directory/overlap validation,
  trailing-byte rejection.
- `OpenWorldProject.cpp` loader: capped counts, finite/range validation,
  exact terrain-vertex count, trailing-data rejection.
- `QualityPresets.cpp`: strict no-throw parsers, saturation + physical-bounds
  clamp, unknown keys ignored, name sanitized against `=`/control chars.

---

## Rounds 1 & 4+ — general sweep summary (exhausted)

Read in full or in engine-only slices from the dumps: root tests
(AI/Player/Ragdoll/SceneSerializer/ModelHierarchy/WaterSimulation),
`ENGINE_DOCS.md`, `INTEGRATION_v22.md`, `SHADERS_v22UI.md`, `REHUMAN.md`,
`BUOYANCY_v22.md`, `FoliageSystem.{h,cpp}`, `LPPE.cpp` (Simplify/AppendClusters/
LOD selection), `OpenWorldProject.cpp`, `TerrainSystem.cpp` (root stub),
`WaterSimulation.h`, `WorldPartition.h`, `hybrid_engine.cpp`, `SpatialSpline.cpp`,
`EditorApp.h`, `EditorMain.cpp`, `TimeCycle.cpp`, `WeatherSystem.cpp`,
all `src\Gameplay\**`, `ActiveRagdoll.cpp`, `BallisticsV22.*`,
`WeaponTuningV22.*`, `PickupSpawner.*`, `MissionRunner.*`, `ModelImporter.*`,
`SceneSerializer.cpp`, `ProjectSerializer.*`, `QualityPresets.cpp`,
`settings_fields.h`, plus targeted checks in AI (`AIMath.h` header seen),
Audio stubs, EditorMain.h. Shaders were not line-audited this pass (matrix
72/72 reported by `tools\v22\shader_matrix.py`; INTEGRATION §1.5 still
authoritative).

Findings (beyond G/S above):
- F1 LOW — `FoliageSystem.cpp` (repo root): calls undeclared `random<double>()`,
  `randomDouble()`, 2-arg `randomDouble(0,1)` vs 1-arg helper; `RenderEditorUI`
  calls `clearAll()` (wrong case); `#include <random>` unused; per-frame
  `std::sort` copy in `RenderInstanced`. Dead/broken duplicate of
  `src\World\Foliage\ProceduralFoliageSystem` — recommend deletion.
- F2 INFO — `SpatialSpline`: `m_segments = 2*(n-1)` unused by Evaluate;
  `QueryRadius` compares sample-to-midpoint (always ≈ half-segment — semantics
  questionable); `AddEvent` sort is a no-op placeholder and drops `t`
  (MissionRunner already works around it — see G6).
- F3 INFO — v22 ragdoll fix verified in code (`SolveDistanceJoints` no longer
  folds velocity into position corrections; 0.1 correction cap; ground contact
  re-aligns `previousPosition`) — residual cone/ground instability remains
  documented out-of-scope in `ENGINE_DOCS.md` Changelog (v22) bullet 1.
- F4 INFO — `hybrid_engine.cpp` mock: `AddWheel(steer)` param unused;
  `RigidBody::AddForceAtPos` hard-codes 0.016 s; simulation-only demo, no action.
- F5 LOW — `EditorMain.cpp` `Log()` writes to a fixed absolute path
  `F:/AG3D/Release/editor_log.txt` — fine for this machine, but breaks
  portability/parallel runs; note only.
- F6 INFO — `INTEGRATION_v22.md` T2 (OverlayV2 b0 != FrameCB dedicated root
  signature) and §1.4 (shader subfolders not shipped by CMake copy steps)
  remain open prerequisites for steps 6-11; CMake was not re-read this pass
  (parallel-edit warning T8 stands).

## Priority fix order (proposed)
1. G1/S1 BaseBuilding OOB + round-trip (stack corruption).
2. G2 ProceduralAnimator header + gait math (module unusable today).
3. S2 ModelImporter OBJ indices + AGMAT count; G4.
4. S3 EngineSettings `stoi/stof` throw → adopt QualityPresets parsers.
5. G3 SnapToGround magic constant.
6. S4 reserve-ammo negative = infinite; S5 static_assert on EngineSettings size.

## Verification for this audit
- `v22r_d10_tests.cpp` (new) — 10 test groups over BallisticsV22, WeaponSim,
  MissionRunner, PickupSpawner, QualityPresets; deterministic, own `main`,
  exit code 0 expected. Build line is in the file header comment. It
  intentionally does NOT link `BaseBuilding.cpp` or `ProceduralAnimator.cpp`
  (see header note) until G1/G2 are fixed.
- Suggested one-liner after fixes: add the two repaired TUs to the build and
  extend `v22r_d10_tests.cpp` with the BaseBuilding round-trip and
  ProceduralAnimator progress-advance checks (placeholders are marked in the
  file header).


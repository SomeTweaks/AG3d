# REVIEW_v22_q05 — Audit round q05 (contracts round 7, then security, then exhaust)

- **Auditor:** AG3D audit subagent (q05), run 2026-12-10.
- **Input:** full read of `F:\AG3D\Release\dumps\dump1.txt` (46,626+ lines), `dump2.txt`, `dump3.txt` (engine-authored content read in full; vendored imgui/imstb/stb_image sections read and boundary-checked), followed by live-tree verification of every finding below (dump snapshots can drift; each finding states whether it is live-verified).
- **Writes:** this report + `AG3dC++\v22r_q05_tests.cpp` (new file). **No source file was modified.**
- **Round 7 focus:** contracts across `AG3dC++\` roots and `src\` + editor, one file per step, short findings. Round 2: security. Round 3+: determinism/perf/hygiene until exhausted.

---

## Round 7 — CONTRACTS findings (live-verified unless marked *snapshot*)

### S-Q05-1 (HIGH) — SpatialSpline first segment spans [p0, p2]; C0 seam jump
- **Where:** `F:\AG3D\AG3dC++\src\Core\Spline\SpatialSpline.cpp`, `PointOnSegment()` and `TangentOnSegment()`, `seg == 0` branches (live ~lines 168–171 and 210–213).
- **Contract:** `SpatialSpline.h` — "The spline will pass through all intermediate points (Catmull-Rom with clamped endpoints)".
- **Bug:** the first-segment branch sets `p0 = p[0]; p1 = p[0]; p2 = p[2];` — segment 0 interpolates **p0 → p2**, skipping `p[1]` as an endpoint. The last-segment branch was already fixed (it now pins `p2 = p[last]`, `p1 = p[last-1]`, with an explanatory comment), so for N≥3 the curve runs p0→(towards p2) and then jumps back to `p[1]` at `t = 1/(n-1)` (the fixed last/middle branches take over there). Measured by the new suite: `Evaluate(seam-ε)` is ≈2.0 for control points 0,1,2,3 while `Evaluate(seam)` is 1.0 → discontinuity, and `p[1]` is only reached at the seam instead of inside segment 0.
- **Fix:** in both `seg == 0` branches set `p2 = p.size() > 2 ? p[1] : p[1]` → i.e. `p2 = p[1]; p3 = p.size() > 2 ? p[2] : p[1];` (segment 0 must interpolate `[p[0], p[1]]` with `p0` clamped to `p[0]`, mirroring the middle-branch convention `p1 = p[seg], p2 = p[seg+1]`). `v22r_q05_tests.cpp` S-Q05-1 turns green when fixed.

### S-Q05-2 (MEDIUM) — SegmentCount()/GetSegment() disagree with Evaluate()
- **Where:** same file; `m_segments = 2 * (m_points.size() - 1)` (constructor, live ~line 20) and `GetSegment()` (live ~lines 123–141).
- **Bug:** Evaluate/Tangent/ClosestTime walk `(n-1)` segments, but `SegmentCount()` reports `2*(n-1)`; `GetSegment(i)` only accepts `i < m_segments/2` (so the upper half of the documented range returns zero vectors) and maps `pidx = i / 2`, which disagrees with Evaluate's `seg_index = i` mapping (`GetSegment(1)` returns pair (p0,p1) while Evaluate seg 1 interpolates [p1,p2]).
- **Fix:** `m_segments = m_points.size() >= 2 ? m_points.size() - 1 : 0;` and make `GetSegment` use `i < m_segments` with `pidx = i` (out_a = PointOnSegment(i,0), out_b = PointOnSegment(i,1)).

### S-Q05-3 (MEDIUM) — QueryRadius is not a tube search (no query point; over-counts)
- **Where:** same file, `QueryRadius` (live ~lines 96–122) + declaration `SpatialSpline.h`.
- **Bug:** signature `QueryRadius(float radius, span<Vector3> out_points, float max_t)` has **no query position**; it samples spline points, tests each sample against its own segment midpoint, writes only while `count < out_points.size()` but still `++count` (return value can exceed capacity — suite proves it), and ignores `max_t`. The header calls it a "tube search"; that is unimplementable with this signature.
- **Fix:** change signature to `QueryRadius(const Vector3& point, float radius, span<Vector3> out_points) const`; keep samples whose distance to `point` ≤ radius; never increment past capacity; drop `max_t` or honour it by clamping sampled `t`.

### G-Q05-4 (LOW, dead+broken TU) — ProceduralAnimator.cpp cannot parse; double gait clock
- **Where:** `F:\AG3D\AG3dC++\src\Gameplay\Animation\ProceduralAnimator.cpp` — 8 member definitions have their signature glued to the end of a `// ----` comment line (constructor live line 9, `Advance` ~line 50, `AdvanceQuadruped` live line 199, plus `AdvanceBiped`, `SetBipedParams`, `SetQuadParams`, `SamplePositions`, `SampleRotations`); bodies follow as orphans → the TU cannot compile.
- It is **not referenced by `AG3dC++\CMakeLists.txt`** (verified: zero matches), so the engine builds; `MIGRATION_PLAN.md` "New systems compiled: … ProceduralAnimator …" is stale for this tree.
- Latent even if compiled: `m_gait.timer += dt` appears in `Advance()` (live ~line 63) **and** in `AdvanceBiped` (live line 79) **and** `AdvanceQuadruped` (live line 201) → gait time advances 2×dt per step, breaking the documented fixed-step contract. (The earlier `fmod(timer * cond ? a : b)` precedence bug is already fixed in the live tree at line 66 — do not re-report.)
- **Fix:** either delete the module or restore the 8 signature lines (move them out of the comment), remove the duplicate `m_gait.timer += dt` from the two sub-branches, add it to CMake when revived.

### G-Q05-5 (LOW) — Mat4::PerspectiveFovLH duplicate dead store
- **Where:** `F:\AG3D\AG3dC++\ModelHierarchy.h` live line 90: `r.m[3][0] = 0.0f; r.m[3][0] = 0.0f; r.m[3][2] = -zn * d;` — `m[3][0]` written twice, `m[3][1]` never (only zero-initialisation saves the contract). The new suite pins `m[3][0]==0 && m[3][1]==0` so the typo cannot regress into a real bug.
- **Fix:** second statement → `r.m[3][1] = 0.0f;`.

### G-Q05-6 (LOW) — SUBMIT timing double-counts Present
- **Where:** `F:\AG3D\AG3dC++\src\Editor\Main\EditorMain.cpp` live lines 803–806: `recordMs += (presentEnd - waitEnd)` includes the Present call, while `presentMs += (presentEnd - recordEnd)` counts the same interval again → the 60-frame `SUBMIT record=` figure is inflated by the present time every log tick.
- **Fix:** `recordMs += (recordEnd - waitEnd)`.

### G-Q05-7 (INFO) — WorldPartition render/manifest stubs behind real signatures
- **Where:** `F:\AG3D\AG3dC++\WorldPartition.cpp` live lines 212–215: `RenderVisibleCells()` `(void)`-casts every argument and draws nothing; `Initialize()` (live 2971–2989) ignores the manifest contents and always returns true. Header (`WorldPartition.h`) advertises both as functional. Prototype status is fair, but the stub signs should be documented in the header or the signatures trimmed.

### Fixed-in-tree — previously reported, now verified FIXED (do not re-file)
| Prior finding | Live evidence |
|---|---|
| `whiteTexture` double-free (0xC0000374) | `EditorApp.cpp` `whiteTexture` is now a non-owning `Texture2D*` alias (dump2:34251–34253 comment + `CreateWhiteTexture` plain assignment dump2:34481–34483; `Shutdown` ends with `whiteTexture = nullptr;` dump2:35121) |
| ProjectSerializer empty archive | `BuildArchive` writes all ten typed sections; round-trip/legacy/corruption covered by `SceneSerializer_tests.cpp` (dump1:2188–2505) |
| Spline `AddEvent` placeholder sort (`return false` = UB) | live file stores `{type, t}` and sorts with a real comparator; `SplineEvent` gained `float t` |
| Spline last-segment off-by-one (`Evaluate(1)` short of last point) | last branch now `p2 = p[last]; p1 = p[last-1];` with comment |
| ProceduralAnimator `fmod(timer * cond ? a : b)` precedence | live line 66 is `fmod(m_gait.timer * freq, 1.0f)` |
| Mip-footprint upload overflow | `CreateTexture` validates `rowPitch >= rowBytes && mipEnd <= uploadSize` per mip (dump2:37404–37420) |
| Unchecked `frameIndex` | `RunWaterSimulation`/`RunSandSimulation` guard `frameIndex >= kFrameCount` (dump2:36891, 36987) |

### Round 7 per-file short pass (src\ + editor, one line each)
- `src/Core/Spline/SpatialSpline.{h,cpp}` — S-Q05-1/2/3 above.
- `src/Gameplay/Animation/ProceduralAnimator.cpp` — G-Q05-4 (non-parsing, not in build).
- `src/AI/AIMath.h`, `Core/Perception.*`, `Core/TaskFSM.*`, `Population/PopulationSpawner.*` — clean: clamped tuning, `std::max(0,dt)`, deterministic rng, no wall clock.
- `src/AI/Population/RoadNetwork.{h,cpp}` — clean except fail-open `LightForLane` (see SEC-Q05-2); `FollowLane` clamps steering/speeds.
- `src/AI/v22/TrafficVehicle.{h,cpp}` — clean: fixed step with substep cap, reservation table, explicit iteration order (ascending ids), per-vehicle seeded hash.
- `src/Audio/v22/AudioV22.{h,cpp}` — clean: biquad/delay/comb coefficients clamped, NaN guards reset state, no allocation in the render path.
- `src/Assets/ModelImporter.{h,cpp}` — OBJ index + AGMAT `resize(count)` unchecked (SEC-Q05-1).
- `src/Camera/*`, `src/Environment/Atmosphere/*` — clean; springs sub-stepped at ≤1/120 s, weather saturation enforced.
- `src/Gameplay/Player/PlayerController.cpp` — 8-iteration closest-point approximation documented; no contract breach.
- `src/Gameplay/Weapons/{Projectile,Weapon}.cpp`, `src/Gameplay/Weapons/v22/{BallisticsV22.h,WeaponTuningV22.cpp}` — clean; catch-up shot cap 16; text parser needs NUL-terminated payloads (SEC-Q05-6).
- `src/Gameplay/v22/PickupSpawner.{h,cpp}` — clean; placement hash quantized (1/1024 lattice), respawn ticks clamped.
- `src/PCG/BuildingGenerator.{h,cpp}` — CW winding consistent (`Quad` emits (0,2,1)/(0,3,2)); tier-taper clamp unconditional, invariant only `assert` (Release-disabled — prior finding stands); 200-building city cap.
- `src/PCG/v22b/{DistrictTheming.h,CityStyleProfile.cpp}`, `src/PCG/v22c/PropLibrary.h` — table validation present; `static_assert` guards catalog/enum sync.
- `src/Physics/PropDestruction/*` — `mutable m_crackProgress` documented; fine.
- `src/Physics/Ragdoll/ActiveRagdoll.cpp` — correction caps (0.1 per joint, 0.08 per-frame displacement) keep the PBD energy fix intact.
- `src/Physics/Water/v22/BuoyancyV22.h` — surface evaluation pure, substep-bounded; clean.
- `src/World/Streaming/*`, `src/World/Foliage/ProceduralTreeGenerator.cpp` — deterministic per seed; octree queries sort by id.
- `src/Shaders/*` — SM 5.0 entry points consistent; `WaterV2` returns opacity in alpha (its own blend contract) vs `ProceduralWater` opaque — intentional per file headers; `EyeV2/SkinV2` CB layouts mirror legacy (drop-in claim holds).
- `src/Editor/EditorApp.cpp` — fixes above confirmed; `ShaderDirectory()` honours env override then exe-relative then hardcoded source tree (documented).
- `src/Editor/Main/EditorMain.cpp` — G-Q05-6; crash artefacts to fixed absolute path (SEC-Q05-3).
- Root `OpenWorldProject.cpp` — loader bounds-checks counts, vertex count vs `(grid+1)²`, rejects unknown versions and trailing data; clean.
- Root `FoliageSystem.cpp` / `TerrainSystem.cpp` / `WaterSimulation.{h,cpp}` / `hybrid_engine.cpp` — legacy stubs; `FoliageSystem.cpp` uses `random<double>`/`randomDouble` symbols that do not resolve (cannot compile; also `<random>` include violates the determinism guideline) — dead root code, prune or quarantine.
- `EditorWorkspace.h` — line ~1040: `fname.find(".mat") != npos` matches substrings (e.g. `format.txt`) → tighten to extension compare.

---

## Tests — `AG3dC++\v22r_q05_tests.cpp` (new file)

Self-contained suite (own `main`, repo `Expect` convention), device-free. Build & run:

```cmd
vcvars64.bat
cd /d F:\AG3D\AG3dC++
cl /nologo /std:c++20 /EHsc /I src v22r_q05_tests.cpp ^
   src\Core\Spline\SpatialSpline.cpp src\AI\Population\RoadNetwork.cpp LPPE.cpp
v22r_q05_tests.exe
```

Current output (audit state — the 5 RED rows are the live violations):

```
FAIL [S-Q05-1] first segment ends on p[1] (live: runs to p[2], jump at seam)
FAIL [S-Q05-1] no C0 discontinuity at the first segment seam
FAIL [S-Q05-2] SegmentCount() == control point count - 1 (live: 2x over-report)
FAIL [S-Q05-2] GetSegment(last) returns the real last segment (live: zeros)
FAIL [S-Q05-3] QueryRadius never reports more hits than out_points capacity
RESULT: CONTRACT VIOLATIONS PRESENT (see docs/REVIEW_v22_q05.md)
```

Green guards included (must stay green): quantization lattice (Q1–Q4), spline endpoints/events/ClosestTime (S-G1–G3), traffic-light phase + 1000-wrap validity (TL-G1–G3), `Mat4::PerspectiveFovLH` field contract (M-G1/G2), LPPE thresholds/`SelectLevel` validation/LOD monotonicity (L-G1–G4). Suite exits non-zero while S-Q05-1/2/3 are unfixed — that is intentional (the failing suite *is* the audit signal); flip the three RED `Expect`s to `true` conditions after the engine fix lands.

---

## Round 2 — SECURITY (fresh pass over the round-7 surface)

### SEC-Q05-1 (HIGH, re-verified live — prior F-05 unchanged)
- `F:\AG3D\AG3dC++\src\Assets\ModelImporter.cpp` — `ParseOBJ`: `mesh.indices.push_back(vi[i] - 1);` (dump2:26074) with `vi` straight from `sscanf_s` and **no** `1 <= vi <= count` check: `vi == 0` wraps to `0xFFFFFFFF`, huge values reach consumers OOB. `LoadAGMAT`: `outCtx.subMaterials.resize(static_cast<std::size_t>(count))` (dump2:26170) with untrusted `int` (negative → huge size_t → OOM/bad_alloc).
- **Fix:** validate each index before push; clamp `count` (e.g. ≤ 4096) and `return false` on parse shortfalls.

### SEC-Q05-2 (MEDIUM) — traffic light fails open
- `src/AI/Population/RoadNetwork.cpp` `LightForLane` (dump2:25256–25278): unknown lane/intersection → `TrafficLightState::Green`. For a controller that advises "drive through", fail-closed (`Red`) is the safe default for malformed ids.
- **Fix:** return `Red` (or a distinct `Unknown` state the follower treats as stop) on miss.

### SEC-Q05-3 (LOW) — fixed absolute artifact paths
- `src/Editor/Main/EditorMain.cpp` — log/crash/diag writes to `F:/AG3D/Release/…` (live `LogOpen`, `CrashVectoredHandler`, `editor_diag.txt`). Predictable location; a local process can pre-plant a symlink/junction. Acceptable for a dev editor; document or derive from the exe directory.

### SEC-Q05-4 (LOW, NEW) — WeaponTuningV22 text parser reads past `size`
- `src/Gameplay/Weapons/v22/WeaponTuningV22.cpp` — `FindValue` scans lines within `[data, data+size)` (dump2:29960–29976), but the returned value pointer is handed to `strtof/strtol/strtoull` (dump2:30004–30062) which scan until a non-numeric byte; a payload whose last line is a bare number with **no trailing newline/NUL** makes the scanner run past the buffer. All current callers pass NUL-terminated `std::string::c_str()` or file-slurped strings, so this is latent — pin it: require the caller to pass a NUL-terminated buffer, or bound each numeric read by the line end found in `FindValue`.
- Suggested tracking id: F-19.

### Verified not-findings this round
- `OpenWorldProject.cpp` loader: counts, vertex counts vs `(grid+1)²`, version and trailing-data rejection all present (dump1:1469–1825) — reference pattern.
- `AudioV22` render path: no unbounded writes; all ring indices modulo sized buffers.
- `LPPE` upload: index/LOD-range validation before any D3D12 call (dump2:1164–1196).
- Prior network/script F-01…F-18 (`AUDIT_v22.md` addendum) remain tracked for the game-side tree; out of q05 scope, not re-verified.

---

## Round 3+ — determinism / perf / hygiene (exhausted)

- **D-1** ProceduralAnimator double `m_gait.timer += dt` (G-Q05-4) — would violate the fixed-step determinism contract the moment the module is revived; fix before wiring it into CMake.
- **D-2** Root `FoliageSystem.cpp` uses `<random>` and unresolvable `random<double>`/`randomDouble` — dead, non-deterministic-by-intent code in the tree; delete or quarantine (guideline: "Never call rand()… in simulation code").
- **P-1** `RoadNetwork::LaneLength`/`ProjectOntoLane` re-evaluate Catmull-Rom per sample with no cached arc table (O(samples×segments) per query per frame); `TrafficVehicle` already caches cumulative lengths — reuse that approach or cache per lane.
- **P-2** `SpatialSpline::ClosestTime` linear 9-samples/segment scan — fine for mission splines, note for long roads.
- **H-1** Root stubs (`TerrainSystem.cpp`, `FoliageSystem.*`, `WaterSimulation.*`, `hybrid_engine.cpp`, mock-ImGui glue) duplicate names of `src\` modules — prune to avoid accidental double-include/link hazards.
- **H-2** `MIGRATION_PLAN.md` build-status block is stale for `AG3dC++` (ProceduralAnimator "compiled", 11/12 suites); `docs/TESTS_v22.md` is authoritative — update or mark the old block as root-build-only.
- **Exhaustion statement:** all three dumps read; every actionable finding in this report was re-verified against the live tree; a fourth round surfaced only items already captured above — stop condition reached.

---

## Priority actions for the lead

1. S-Q05-1 spline first-segment fix (2-line change; `v22r_q05_tests.cpp` goes green except intentional guards).
2. S-Q05-2/3 `SegmentCount`/`GetSegment`/`QueryRadius` signature repair (header + cpp, few lines).
3. SEC-Q05-1 OBJ/AGMAT input validation (still-open HIGH from the prior security addendum).
4. G-Q05-4 decide: delete or resurrect ProceduralAnimator (fix signatures + double clock first).
5. G-Q05-5/G-Q05-6 trivial one-liners; fold into the next editor commit.

*End of REVIEW_v22_q05.md.*

# REVIEW_v22_a06.md — AG3D audit slice A06 (a-series round 6)

Auditor: a06 subagent. Date: 2026-12-09. Scope: 17-file slice (files[5], [19], ... step 14)
of the sorted 233-file source list, plus context priming from dumps/dump1-3.txt.

Slice (sorted order, 0-based):
| # | File | Verdict |
|---|------|---------|
| 5 | `AG3dC++/CityRoadGridGenerator_tests.cpp` | OK (minor notes) |
| 19 | `AG3dC++/ModelHierarchy_tests.cpp` | OK (minor notes) |
| 33 | `src/AI/Core/TaskFSM.h` | OK |
| 47 | `src/Camera/CameraEffects.h` | OK |
| 61 | `src/Characters/ReHuman/ReHumanMesh.h` | OK |
| 75 | `src/Core/Math/AGMath.h` | FINDINGS (convention mix) |
| 89 | `src/Editor/Tools/ReHumanPanel.cpp` | FINDING (moved-from preview) |
| 103 | `src/Gameplay/Player/PlayerController.h` | OK |
| 117 | `src/Gameplay/Weapons/Weapon.cpp` | OK (doc note) |
| 131 | `src/PCG/v22b/DistrictTheming.cpp` | **CRITICAL+BUG** |
| 145 | `src/Physics/Vehicles/Suspension.cpp` | STUB |
| 159 | `src/Shaders/Overlay.hlsl` | OK |
| 173 | `src/Shaders/TreeFoliage.hlsl` | NOTES |
| 187 | `src/Shaders/v22rh/SkinV2.hlsl` | **BUG** (sun sign) |
| 201 | `src/World/Streaming/WorldStreamer.cpp` | OK |
| 215 | `AG3dC++/v22h_weapons_tests.cpp` | OK (excellent) |
| 229 | `AG3dC++/v22r_b15_tests.cpp` | **CRITICAL — does not compile** |

---

## A06-01 CRITICAL — v22r_b15_tests.cpp is corrupted and cannot build
File: `F:\AG3D\AG3dC++\v22r_b15_tests.cpp` (293 lines).
Evidence (cl 19.x, /std:c++20 /EHsc):
```
v22r_b15_tests.cpp(18): error C2001: newline in constant
v22r_b15_tests.cpp(18): error C2105: '++' needs l-value
v22r_b15_tests.cpp(22): error C2143: syntax error: missing ';' before '}'
v22r_b15_tests.cpp(24): error C2601: 'Near': local function definitions are illegal
```
Root causes, exact lines:
- L18/L21: string literals mangled to unterminated tokens:
  `std::cerr << " FAIL: \ << message << \\\n\;` — the closing `"` of every
  literal in the file was replaced by `\`, and `\n` became `\\\n\`.
- L22-23: `Check()` never closed before the next declaration.
- L33-43: `Check`, `Near` and `TestShaderMatrixScript` are defined TWICE
  (copy-paste duplication of the prologue into the first test body).
- Every `content.find("...")` call (L50-L293) has the same `\`-for-`"` mangling.
- L293 ends mid-function (`if (hasPrivateRng) {` with no close).
Impact: if wired into CMake/ctest, this target breaks the test build. The file
looks like it was damaged by an escape-serialization pass (quote -> backslash).
Fix plan: regenerate the file from its (recoverable) intent — it is a docs/
tooling existence checker; restore `"` closing quotes, deduplicate the
prologue, close all functions. Do not hand-edit 293 mangled lines; rewrite.
Status: NOT FIXED (report-only; audit does not edit existing files).

## A06-02 HIGH — DistrictTheming::SelectArchetype does not implement the weight table
File: `F:\AG3D\AG3dC++\src\PCG\v22b\DistrictTheming.cpp`, lines 265-287.
The loop draws a FRESH `rng.NextFloat01()` per archetype and compares it to
`cumulative` (running sum of weights). That is a sequential cascade against a
cumulative threshold, not weighted sampling.
Proven empirically (v22r_a06_tests.cpp, 20000 draws, Downtown, seed 0xBEEF5EED):
archetype 1 table weight = 0.05, observed frequency = 0.2078 (matches the
hand-derived (1-0.22)*0.27 = 0.2106). Downtown therefore over-spawns
"SteppedCivicCenter" (0.05 intended) ~4x and under-spawns late archetypes.
Determinism is preserved (same seed -> same draws), so goldens don't catch it.
Fix plan: draw ONE uniform `u` before the loop, walk `cumulative += w; if
(u < cumulative) return i;`, fallback to the largest weight. Update the
`v22pcgd_tests` golden hashes in the same commit if they cover archetypes.
Status: pinned by new test `TestDistrictTheming` (expects failure until fixed).

## A06-03 HIGH — Sun-direction sign contradiction between shaders
Files: `src/Shaders/v22rh/SkinV2.hlsl:329` vs `src/Shaders/TreeFoliage.hlsl:138`.
- SkinV2: `lightDirection = normalize(-SunDir.xyz)` (light travels along SunDir).
- TreeFoliage: `L = normalize(SunDir.xyz)` (SunDir points at the sun).
Both consume the same `FrameCB.SunDir` through the shared root signature, so
one of the two lights from the opposite hemisphere: wrapped diffuse, GGX
half-vector and SSS backlight are 180 deg flipped on either skin/props or
foliage. Fix plan: pick the canonical convention (grep `SunDir` in
EditorApp.cpp upload + Terrain.hlsl/PropPBR.hlsl), align both, verify with the
AG3D_SCREENSHOT before/after pair.

## A06-04 MEDIUM — AGMath mixes right- and left-handed conventions
File: `src/Core/Math/AGMath.h`.
- L211 comment: quaternion is "right-handed, column-vector".
- L430-449 `MatrixLookAt` builds an OpenGL/RH view matrix (row2 = -forward,
  right = cross(forward, up) = -X for forward +Z).
- L452-466 `MatrixPerspectiveFov` is D3D LH (+Z forward, depth [0,1], w row).
If a caller pairs this LookAt with this Projection, the camera looks down the
opposite axis and depth is inverted. Sim-only usage is consistent today; the
risk is the next consumer. Fix plan: state the convention per function in the
header, add a LH `MatrixLookAtLH` (right = cross(up, forward), row2 = +forward)
or delete the RH variant once nothing uses it.

## A06-05 MEDIUM — ReHumanPanel::GetReHumanCharacter moves out state.preview
File: `src/Editor/Tools/ReHumanPanel.cpp:421-423`.
`std::make_shared<ReHumanCharacter>(std::move(state.preview))` leaves the panel
preview hollow. The next `DrawReHumanPanel` reports the moved-from stats
(vectors empty) and "Create in scene" stays usable with an empty character; a
second call moves an already-moved-from object. Fix plan: copy instead of move,
or set `state.dirty = true` after the move so the panel rebuilds.

## A06-06 LOW — DistrictByName typo alias
File: `src/PCG/v22b/DistrictTheming.cpp:66`: `"dowighthrise"` maps to
DowntownHighRise while the natural spelling `"downtownhighrise"` falls through
to the invalid sentinel. Fix: correct the alias, keep the typo as an extra.

## A06-07 LOW — Shadow uv-bound checks miss the near plane
Files: `TreeFoliage.hlsl:84`, `SkinV2.hlsl:194` (and per header comment the
same kernel lives in Terrain/PropPBR). `projected.z > 1.0f` is rejected but
`projected.z < 0.0f` is not; a point in front of the light's near plane still
samples, and `SampleCmp` returns 0 (fully shadowed). In practice the ortho
frustum covers the scene, so this is a robustness note. Fix: add
`if (projected.z < 0.0f) return 1.0f;`.

## A06-08 LOW — Foliage shadow draw-distance mismatch
`TreeFoliage.hlsl:126` clips the main pass at 350 m; `TreeFoliage.hlsl:285`
clips the shadow pass at 45 m. Leaves 45-350 m render but cast no leaf shadow
(trunk shadow remains) — visible shadow popping. If intentional (budget),
document it at both clip sites.

## A06-09 INFO — stubs / hygiene
- `src/Physics/Vehicles/Suspension.cpp:7-12`: placeholder that prints wheel
  stats to stdout via `<iostream>` inside a physics call; never wire into a
  per-frame path.
- `src/Gameplay/Weapons/Weapon.cpp:105`: `m_reserveAmmo < 0` silently means
  "infinite reserve" — undocumented sentinel; document or replace with a bool.
- `AGMath.h:899` `NextInt` uses `% span` (modulo bias) — fine for gameplay,
  note for any statistical use.
- `CityRoadGridGenerator_tests.cpp:206` exact float `==` on an untouched
  heightfield cell is intentional but brittle if GradeTerrain ever smooths.
- `v22h_weapons_tests.cpp:1002` is tautological (`Find(x) == Find(x)`).

## Contracts (Y-up LH CW, 48-byte BuildingVertex, tier taper)
- No 48-byte BuildingVertex in this slice (ReHumanVertex is 96 B skinned — a
  different, documented vertex type; the 48 B contract targets BuildingVertex).
- TreeFoliage/SkinV2/Overlay all use `#pragma pack_matrix(row_major)` +
  row-vector `mul(v, M)` consistently with the root-signature CB layout.
- Tier taper is exercised by BuildingGenerator_tests.cpp (not in this slice).
- Determinism: WorldStreamer sorts its scratch before consuming (L264-267) so
  unordered_map iteration never leaks into output. TaskFSM/Weapon/Ballistics
  are state-machine deterministic; district tables are function-local statics
  (thread-safe init, deterministic content).

## New regression tests
`F:\AG3D\AG3dC++\v22r_a06_tests.cpp` (NEW file, 400 lines, cl /std:c++20 /EHsc
clean): 6 groups — DeterministicRng, AGMath angle/vector/quat (Y-up LH),
ray/sphere/plane intersections, Aabb+capsule, TaskFSM behaviors + lockstep
determinism, DistrictTheming tables + selectors + archetype distribution
tripwire. Build:
`cl /nologo /std:c++20 /EHsc /I src v22r_a06_tests.cpp src\AI\Core\TaskFSM.cpp
src\PCG\v22b\DistrictTheming.cpp /Fe:F:\WinTemp\v22r_a06_tests.exe`
Expected today: groups 1-5 PASS; group 6 FAILS at the distribution check with
`archetype 1: table weight 0.0500, observed frequency 0.2078` — that failure is
the pinned A06-02 bug and must go green when SelectArchetype is fixed.

---

# ROUND 2 — security audit (same 17 files)

Focus: input validation, OOB, integer safety, injection, DoS, unsafe
deserialization, resource lifetimes. No new files modified.

## S-01 ReHumanPanel.cpp — path handling (PASS with note)
`SanitizeFileName` (L109-123) strips everything outside `[A-Za-z0-9_-]`,
which removes `\ / : ..` — the `.rehuman` save path
`(outputDirectory / fileName)` (L409-412) cannot be traversed via the user
name field. `create_directories` uses `std::error_code` (no throw).
Note: `d.name` itself (L393-395, ImGui InputText) is stored unsanitized and
reaches scene labels — rendered via `"%s"` so no format-string risk; sanitize
at ingestion if it is ever written to disk elsewhere.

## S-02 Weapon.cpp — arithmetic (PASS)
`ClampAmmo` floors at 0 but does not cap at int max; `magazineCapacity` is
tuning-controlled (not user input). The fire loop is bounded by
`kMaxCatchUpShotsPerUpdate = 16` (L11, L214-226) — no unbounded spin. Reload
transfer uses `std::min(needed, reserve)` (L108) — no underflow. `Sample()`
guards empty pattern (L20-24). Hardening note: reject negative
`magazineCapacity` in tuning validation rather than relying on `ClampAmmo`.

## S-03 DistrictTheming.cpp — table access (PASS)
`ThemeForDistrict` clamps out-of-range indices to MidtownShops (L259-262) —
the invalid sentinel from `DistrictByName` (L79) cannot index OOB.
`ValidateThemingTables` appends bounded strings; no file/network I/O in the
module. The A06-02 sampling bug is a correctness bug, not a security issue.

## S-04 AGMath.h — division and degeneracy (PASS with hardening notes)
- `IntersectRayAabb` L614: `1.0f / direction` is epsilon-guarded (L607).
- `Normalize`/`Slerp`/`Plane::Normalize` all guard zero-length (L164, L243, L693).
- Hardening: `IntersectRaySphere` (L652-678) with an enormous radius can return
  `hit=true, distance=inf` (discriminant -> inf -> t -> inf); callers that then
  compute `ray.At(inf)` get non-finite points. Recommend rejecting
  `!std::isfinite(t)` before setting `hit`.
- `MatrixPerspectiveFov` (L452) divides by `farPlane - nearPlane` unguarded:
  near == far produces inf/NaN. Guard or assert.
- `DeterministicRng::NextInt` modulo bias (L899) — statistical, not security.

## S-05 WorldStreamer.cpp — lifetime and growth (PASS)
Erase patterns use the remove-erase idiom (L64-65, L163-165) — no iterator
invalidation. `m_events` is cleared at the top of every `Update` (L230) so the
history cannot grow unbounded; `m_scratch` is cleared per update (L246).
Octree queries are bounded by registered entity count. The public API takes no
raw counts from untrusted input. Map lookups in the frustum loop (L296-304)
are `find`-guarded.

## S-06 Shaders (Overlay / TreeFoliage / SkinV2) — robustness (PASS with notes)
- All divisions are guarded: `max(w, 1e-4)` (TreeFoliage L80, SkinV2 L192),
  `max(weights sum, 1e-4)` (TreeFoliage L159), `max(denom, 1e-5/1e-7)`
  (TreeFoliage L237, SkinV2 L374, L389), `pow(max(color,0), 2.2)`
  (TreeFoliage L121). SkinV2 `SkinV2_Transmittance` clamps the mean free path
  via `max(scatterRadius, 0.05f)` (L178) and depth is derived from a saturated
  NdotV (L339-341), so `exp(-depth/mfp)` cannot blow up.
- Missing near-plane rejection (`projected.z < 0`) — A06-07.
- No dynamic indexing hazards: `BoneMatrices[input.blendIndices.x]` (SkinV2
  L109-112) trusts CPU-side weights/indices; the ReHuman generator owns them.
  If imported GLTF/OBJ data ever feeds BLENDINDICES directly, clamp indices to
  < 64 before upload (defense in depth, add to the importer checklist).

## S-07 Test/tooling files (PASS)
`v22h_weapons_tests.cpp` performs no file I/O beyond temp-free pure tables;
`CityRoadGridGenerator_tests.cpp` / `ModelHierarchy_tests.cpp` write only under
`temp_directory_path()` with fixed names (no symlink handling — acceptable for
tests; note parallel-run collisions). `v22r_b15_tests.cpp` is non-compiling
(A06-01); if regenerated, its script reads are text-only `find` checks — no
eval/exec, safe by construction.

## S-08 TaskFSM.h / CameraEffects.h / PlayerController.h / ReHumanMesh.h (PASS)
Plain data + interfaces; no parsing, no allocation from untrusted sizes, no
raw pointers escaping except `PlayerCollisionWorld*` (non-owning, documented).
`ReHumanMesh::LoadOBJTemplate(const std::string& filepath, ...)` is the one
file-reading surface in the slice — the parser itself lives in ReHumanMesh.cpp
(out of slice); flag for the next slice: OBJ index parsing must clamp
`v/vt/vn` indices and cap element counts (classic OBJ parser OOB).

## Round-2 sun-direction resolution (upgrades A06-03)
Cross-shader grep (41 hits): every scene shader (Terrain, BuildingPBR/V2,
ProceduralWater/WaterV2, PropPBR, RoadPBR, TreeFoliage, AtmosphereSky/V2,
PostProcess/V2) uses `normalize(+SunDir.xyz)`. Exactly 8 files use
`normalize(-SunDir.xyz)` — ReHumanSkin, ReHumanCloth, ReHumanHair, ReHumanEye
and v22rh SkinV2/ClothV2/HairV2/EyeV2. Conclusion: the ReHuman character
family is the outlier on both shader generations; characters receive light
from the opposite hemisphere. Fix scope: flip the sign in those 8 files (or,
if SunDir semantics ever change, flip the other 30+). Verify via the
AG3D_SCREENSHOT before/after pair; character goldens unaffected (no CPU sim).

---

# ROUND 3 — fresh-eyes re-review (same slice, second pass)

Method: re-read TaskFSM.cpp end-to-end (linked by the new tests but not in the
original slice pass), re-derive the trickiest call sites (CapsuleOverlapsAabb
segment-parameter math, Weapon catch-up loop, FSM event lifetime), and
re-check every `noexcept` claim against what the function can call.

## R3-01 TaskFSM.cpp — `TaskFSMContext::threatVisible` is dead API
File: `src/AI/Core/TaskFSM.h:65` declares `threatVisible`;
`src/AI/Core/TaskFSM.cpp` never reads it (verified L1-329). Combat selection
(L117-125) uses only `hasThreat` + distance, so a threat that is heard but not
visible, or a stale `hasThreat` from another module, engages combat. Either
wire the field into `SelectBehavior` (visible OR close-heard) or remove it —
today it misleads integrators. LOW-MED, cleanup.

## R3-02 TaskFSM.cpp — one-shot events are dropped when they arrive out of phase
`Update()` clears the three one-shot latches unconditionally each tick
(L325, `ClearOneShotEvents`). `UpdatePatrol` consumes `m_waypointReachedEvent`
only while in `MoveToWaypoint` (L155-158); a `WaypointReached` event that
arrives while PAUSED (or during Combat/Flee) is silently discarded. Same for
`ReloadFinished` outside Combat-Reload (L167-172) and `SafePointReached`
outside Flee-Sprint (L200-205). Deterministic, but an integrator that sends
`ReloadFinished` one tick early loses it with no feedback. Fix: make the
latches sticky until consumed by their owning updater (clear per-substate, not
globally), or document the drop-on-wrong-substate contract in the header.
LOW-MED.

## R3-03 CameraEffects.h — `noexcept` over virtual calls
`ResolveCollision` (L138-141) is `noexcept` and invokes
`ICameraCollisionProvider::Raycast` — a virtual with a user-supplied override
(L50-58). Any throwing override terminates the process. Same class of issue:
`CameraTransform ApplyShake(...) const noexcept` is fine (pure), but
`ResolveCollision` should drop `noexcept` (or document that provider overrides
must not throw). LOW.

## R3-04 Weapon.cpp — catch-up loop re-verified correct
Re-derived: `m_fireCooldown` is clamped to 0 at the end of every tick in which
no shot fired (L244-246), so cooldown cannot go deeply negative while idle;
within one large-dt tick the while-loop fires at most `delta/shotInterval + 1`
shots, hard-bounded by `kMaxCatchUpShotsPerUpdate` (L11). Not a bug — recorded
here so a future refactor of the clamp does not silently enable the
"hold trigger 10 s -> dump 16 rounds" behavior.

## R3-05 AGMath.h — CapsuleOverlapsAabb re-verified correct
`IntersectRayAabb(ray, expanded, 1.0f, false)` with `ray.direction = b - a`
(L815-816): inside the slab test, `tMax` starts at 1.0 and t is the segment
parameter, so overlap is exactly `tMin in [0,1]` against the radius-expanded
box; the `normalizedDirection=false` flag only rescales the *reported*
distance (L644-648), not the decision. Correct. The origin-inside fallback
`expanded.Contains(capsule.a)` (L817) covers the fully-inside case the slab
test reports at t=0. Confirmed by v22r_a06_tests group 4.

## R3-06 TaskFSM transition semantics re-verified
`Update` adds delta to both timers first (L297-298), transitions reset the
entered state's timers to 0 (L95-102), and the returned output reflects the
NEW substate with substateSeconds == 0 on the entry tick (matches
v22r_a06_tests group 5 and AI_tests.cpp timing expectations). The
`TransitionTo` early-out (L91-93) prevents transition-count inflation on
self-transitions. Correct.

## Round-3 summary
No new CRITICAL/HIGH findings. One dead-field cleanup (R3-01), one
event-lifecycle contract gap (R3-02), one noexcept hazard (R3-03); three
re-derivations confirming correctness (R3-04/05/06). The open items from
round 1 stand: A06-01 (corrupt v22r_b15_tests.cpp, CRITICAL), A06-02
(SelectArchetype distribution, HIGH, pinned by failing tripwire), A06-03
(ReHuman sun sign, HIGH, scope narrowed to 8 shader files), A06-04/05/06-09.

## Files touched by this audit
- NEW `F:\AG3D\AG3dC++\v22r_a06_tests.cpp` (regression tests; compiles clean;
  groups 1-5 pass, group 6 fails on the pinned A06-02 bug by design).
- NEW `F:\AG3D\AG3dC++\docs\REVIEW_v22_a06.md` (this document).
- No existing source files were modified.

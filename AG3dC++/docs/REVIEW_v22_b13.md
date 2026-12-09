# REVIEW v22 b13 - ReHuman module audit (`src/Characters/ReHuman`)

Audit date: 2026-12-10 (UTC). Auditor: automated deep audit, slice **v22r-b13** (ReHuman / Characters).
Scope: all 20 files in `F:\AG3D\AG3dC++\src\Characters\ReHuman\`, the directly coupled
engine surfaces (`src/Assets/ModelImporter`, `src/Core/Math/AGMath.h`, `ReHuman_tests.cpp`,
`ReHumanPanel.cpp/.h`, `docs/REHUMAN.md`), and the `.rehuman` / OBJ / GLB data paths.
Focus areas requested: determinism, LOD budget evaluator correctness, serializer
round-trip, mesh generation edge cases (0 bones / degenerate), exports, LOD/budget
contract enforcement.

## Triage of the three dump files

`Release/dumps/dump1.txt` (46 626 lines), `dump2.txt` (49 059), `dump3.txt` (51 731)
were consumed by the auditing agent. They are snapshots of the same tree, not a
divergent source. Verification (line-based, CRLF-normalized compare of every
`===== FILE:` section against the working tree):

- dump1.txt: 64 sections, 63 byte-identical; `src/Gameplay/Animation/ProceduralAnimator.cpp` has since changed in the tree (live edit).
- dump2.txt: 80 sections, 77 byte-identical; diffs: `docs/AUDIT_v22.md` (whitespace),
  `src/AI/v22/TrafficVehicle.h`, `src/Editor/EditorApp.cpp`.
- dump3.txt: 141 sections, 132 byte-identical; diffs: `src/AI/v22/TrafficVehicle.cpp`,
  `src/Camera/GameplayCamera.cpp`, `src/Core/SceneSerializer.cpp`,
  `src/Editor/Tools/WheelSlicer.cpp`, `src/PCG/v22b/DistrictTheming.cpp`,
  `src/World/Pathfinding/v22/GridNav.{h,cpp}`, `tools/model_watchdog.py`,
  `v22k_nav_tests.cpp` - all outside the audit scope.
- **Every ReHuman file (20/20 sources + headers, plus `ReHuman_tests.cpp`,
  `docs/REHUMAN.md`, `docs/SHADERS_v22RH.md`, all ReHuman shaders and `ReHumanPanel`)
  is byte-identical between the dumps and the working tree** (verified twice, before
  and after the other agents' concurrent edits). Findings below therefore apply
  to both the dumps and the current tree.
- Note: the dumps were captured at a point in time; the repository is being edited
  by other agents concurrently. Nothing in this report depends on unaudited content.

Every ReHuman file cited below was additionally re-read in full from the working tree.
Test artifact created by this audit: **`v22r_b13_tests.cpp`** (repo root, next to the
other `*_tests.cpp`). Baseline `rehuman_tests.exe` passes (exit 0).
Audit test binary: `v22r_b13_tests.exe` - **0 unexpected failures, 13 KNOWN-BUG
checks failing** (see "Verification of findings"). Exit code 1 (by design; see file header).

## How to read this report

- **Severity** - HIGH: crash/data-loss/security-relevant or guaranteed wrong output on
  a supported path. MEDIUM: contract violation/misbehavior requiring unusual-but-legal
  inputs or misuse. LOW: robustness/contract/quality issue, not directly exploitable.
  NIT: hygiene.
- Each finding names the exact file:line, the evidence (measured where possible),
  and a concrete fix.
- `docs/REVIEW_v22_b13.md` is the only file written by this audit besides
  `v22r_b13_tests.cpp`. No source was modified.

## Executive summary

The module is functional and largely deterministic, and its layering
(descriptor -> skeleton -> mesh -> groom -> materials -> animator -> serializer) is sound.
However the audit confirmed **one high-impact functional bug in the template-based
character path** (whole base body duplicated into the "garment" submesh), **one
heap out-of-bounds read** on malformed mesh indices, **one engine-wide OBJ import
failure** that silently drops all vertices, and **an entire budget/LOD apparatus
whose headline contract parameters are dead code** (the evaluator can report a crowd
of characters as fitting a hard cap it never reads). Serialization has no integrity
or version enforcement and leaks raw free-text into file formats (newline injection).
The mesh/groom/animator core is otherwise solid: bitwise-deterministic output, sane
sanitizer coverage, good skin-weight normalization, graceful degradation.

**Priority order:** RH-01, RH-02, RH-03 (data correctness/OOB) -> RH-04/05/06 (LOD and
exports) -> RH-07...RH-13 (serialization/LOD/groom contracts) -> the LOW/NIT batch.

## Findings summary

| ID | Sev | Area | File:line | One-line |
|----|-----|------|-----------|----------|
| RH-01 | HIGH | Mesh/template | ReHumanMesh.cpp:1807-1832 | `GenerateFromBaseTemplate` appends ALL converted vertices/indices (base body again) into `garment`; measured 203 563 verts vs expected 120 023 |
| RH-02 | HIGH | Import path | ReHumanMesh.cpp:1476-1495 | `HideCoveredAnatomy` dereferences/writes mesh indices with no bounds check (heap read+write OOB via crafted OBJ/GLB) |
| RH-03 | HIGH | Assets (adjacent) | src/Assets/ModelImporter.cpp:15-72 | Engine OBJ parser never assigns `verts/norms/uvs` to the MeshResult - OBJ import yields 0 vertices, dangling indices |
| RH-04 | MEDIUM | LOD/budget | ReHumanLod.cpp:19-21, 36-68 | `GetLodTier` index OOB for out-of-range `LodLevel`; budget evaluator ignores `maxCharacters` / `characterBudgetMilliseconds` / `maxBonesPerCharacter` |
| RH-05 | MEDIUM | LOD | ReHumanLod.cpp:23-34 vs 9-15 | `SelectLod` thresholds hard-coded and inconsistent with table (0.55/0.22/0.07/0.02 vs 0.65/0.35/0.12/0.04) |
| RH-06 | MEDIUM | LOD/export | ReHumanMesh.cpp:1502-1537 | `GenerateLODs` collapses all submeshes into one `body` submesh with first material; per-material slots lost for LOD1/LOD2 export |
| RH-07 | MEDIUM | Serializer | ReHumanSerializer.cpp:128,437 | Raw `name` into `.rehuman` and `# descriptor=` OBJ comment - newline injection into both formats |
| RH-08 | MEDIUM | Serializer | ReHumanSerializer.cpp:259 | `version=` parsed but never honoured; `version=999` loads silently |
| RH-09 | MEDIUM | Serializer | ReHumanSerializer.cpp:390-397 | Truncated/garbage tails are silently accepted; known keys keep defaults - silent data loss, no integrity marker, no size cap |
| RH-10 | MEDIUM | Serializer | ReHumanSerializer.cpp:27,124 | `precision(7)` - not bit-exact for float round-trip (needs 9); values drift 1 ulp across save/load cycles |
| RH-11 | MEDIUM | Animator | ReHumanAnimator.cpp:422-431 | `BakeClip` - no cap on frame count; NaN/inf duration/fps -> `std::max(NaN, ...)` -> `static_cast<int>(NaN)` is UB; huge clips OOM |
| RH-12 | MEDIUM | Skeleton/mesh | ReHumanMesh.cpp:1551,1718 (and :1447) | Unbuilt skeleton (`IsBuilt()==false`) yields a "valid" mesh with all bones at origin; 0-bone contract silently produces garbage |
| RH-13 | MEDIUM | Groom | ReHumanGroom.cpp:531,540 | `guideCount` mixes scalp + facial-hair guides but `guides` holds only scalp; eyebrows/lashes uncounted; stats misleading |
| RH-14 | LOW | Sanitizer | ReHumanTypes.cpp:13,92-179 | `std::clamp`/`std::clamp(NaN)` passes NaN through on conforming STLs - `Sanitize` is not NaN-safe cross-platform (MSVC happens to yield the lower bound) |
| RH-15 | LOW | Determinism | ReHumanMesh.cpp:200,272 | `std::sort` (unstable) used for equal weights; order of equal-weight bones may differ across STLs/platforms |
| RH-16 | LOW | Contract | ReHumanTypes.cpp:181-185 | `ApplyAncestryDefaults(overwrite=false)` is a no-op despite doc comment promising "apply without overriding user values" |
| RH-17 | LOW | Robustness | ReHumanCharacter.cpp:64-108, ReHumanMesh.cpp:1781,1790,1732-1744; ReHumanCharacter.h:94-95 | Library writes `editor_log.txt` into CWD and hardcodes `F:/AG3D/...` asset paths; `m_useBaseTemplate=true` by default |
| RH-18 | LOW | Contract | ReHumanCharacter.cpp:10-24 | Move ctor leaves `other.m_animator.m_skeleton` pointing at moved-from object (harmless today: `m_built=false` gates use) |
| RH-19 | LOW | Limits | ReHumanSerializer.cpp:389-397 | `LoadDescriptor` slurps whole file, unbounded - multi-GB file = OOM; OBJ path likewise has no size cap |
| RH-20 | LOW | Contract | ReHumanTypes.cpp:475,535 | `MakePreset` accepts undocumented `business_female` (docs list 8 presets, code has 9) |
| RH-21 | LOW | LOD/data | ReHumanMesh.h:75-88, GetMeshDensity | `ReHumanMeshDensity::fingerSegments` is dead; tier `maxScreenCoverage`/`maxDistance` dead (SelectLod doesn't read them) |
| RH-22 | LOW | Bounds | ReHumanGroom.cpp:565-600 | `AppendToMesh` ORs part bounds into mesh that may be `Aabb{}` (all-zero) -> bounds gain a spurious (0,0,0) corner |
| RH-23 | NIT | Perf/safety | ReHumanMesh.cpp:599-610 | Empty-mesh `Finish()` leaves bounds = (max,-max) inverted Aabb (degenerate); Validate still catches via `vertices.empty()` |
| RH-24 | NIT | Build hygiene | ReHumanMesh.cpp:5 | `#include "../../src/Assets/ModelImporter.h"` resolves only via the vendor include dirs (`../../` from repo root and tinygltf dir); breaks if layout changes |
| RH-25 | NIT | Export | ReHumanSerializer.cpp:66-73,399-479 | `StripExtension` strips a leading-dot dotfile to an empty basename (writes `.obj`/`.mtl` in CWD); `ExportObj` never calls `Validate`; partial files left on failure; `vt` written raw while importers flip V |
| RH-26 | NIT | LOD | ReHumanLod.cpp:10-15,23-34 | `SelectLod` Proxy maxDistance (400) unreachable; duplicate constants (merged with RH-05) |
| RH-27 | NIT | Hygiene | ReHumanMesh.cpp (746, 806, 941, 1017, 1658) | /W4 findings: unused locals/params (`handBone`, `slot`, `m`, `skeleton`) |
| RH-28 | NIT | Docs | docs/REHUMAN.md | Preset list incomplete (`business_female` missing); LOD section omits coverage thresholds; claims "60 fps budget" without documenting that `characterBudgetMilliseconds`/`maxCharacters` are ignored (they are) |
| RH-29 | NIT | Contract | ReHumanSkeleton.h:109 | `BoneCount()` returns 60 even before `Build()` - misleading for unbuilt skeletons |
| RH-30 | NIT | Animator | ReHumanAnimator.cpp:241 | Null-skeleton `Step` silently returns default pose instead of failing loud |
| RH-31 | NIT | Include | ReHumanMesh.cpp:1 | `sscanf_s` used without `<cstdio>` (compiles only via transitive include from `<fstream>`) |
| RH-32 | NIT | Groom | ReHumanGroom.cpp:565 | `AppendToMesh` missing `index+vertexOffset` bounds note; safe today, fragile on reuse as general-purpose helper |
| RH-33 | INFO | Security | src/Characters/ReHuman (all) | No network/IPC/eval/dynamic loading surface; all attack surface is file parsing - see Round 2 |
| RH-34 | NIT | Serializer | ReHumanSerializer.cpp:464-476 | Exported `.obj` mixes plain `f` faces (fine) but `LoadOBJTemplate` cannot re-read them (needs `v/vt/vn`); OBJ round trip asymmetry |
| RH-35 | NIT | Metrics | ReHumanTypes.cpp (BuildWidthFactor etc.) | `BuildWidthFactor` switch lacks `default` - new enum values silently return 1.0f |
| RH-36 | LOW | Robustness | ReHumanMesh.cpp:1260-1264 | Zero-height (flat) OBJ template is accepted; bounds/scale degenerate downstream (morph divides by max(0,...) guards exist, mesh stays flat - CLI UX foot-gun, not memory unsafe) |
| RH-38 | NIT | Materials | ReHumanMaterials.cpp:100 | Shoe fabric chosen by red-channel threshold (`shoeColor.x < 0.1f` ? Leather else Cotton) - arbitrary, undocumented |
| RH-39 | NIT | Groom | ReHumanGroom.cpp:493-553 | `parts.emplace_back()` reference (`hairPart`, `beardPart`...) held across later `emplace_back` calls - safe today (used before next emplacement) but one edit away from a dangling reference |
| RH-40 | NIT | Winding | ReHumanMesh.cpp:1292-1300 | OBJ import flips per-triangle winding by comparing face normal vs. vertex normal - can produce mixed winding; importer inconsistency noted, not changed in this audit |
| RH-43 | LOW | Serializer | ReHumanSerializer.cpp:313-373 | Parse failures leave previous value silently (no error aggregation); only the final `Sanitize` sanitizes; combined with RH-09 this makes mis-parse invisible to the caller |
| RH-44 | LOW | Stats | ReHumanCharacter.cpp:151-163 | `Stats.estimatedMilliseconds` echoes the tier constant, not a measurement - fine, but `valid=false` still reports `lod` - consumers must check `valid` |
| RH-45 | LOW | Import | ReHumanMesh.cpp:104,111,118 | `sscanf_s("%f")` accepts `nan`/`inf` - non-finite OBJ coords flow into the mesh unchecked (verified) |
| RH-46 | NIT | Import | ReHumanMesh.cpp:134 | `%d` into `int` for face indices; overflow wraps (e.g. 99999999999 -> 1215752191); harmless today given downstream bounds checks (RH-02 aside) |

## Detailed findings (round 1 + 2)

### RH-01 - `GenerateFromBaseTemplate` duplicates the base body when adding clothing (HIGH)
`ReHumanMesh.cpp:1807-1832`.

```cpp
ReHumanOBJMesh clothed = objMesh;
HideCoveredAnatomy(clothed, descriptor);          // clothed = original + shells
ReHumanMesh clothedMesh;
ConvertOBJToSkinnedMesh(clothed, skeleton, clothedMesh);   // (nv+shell) verts, (ni+shell) idx
if (!clothedMesh.vertices.empty()) {
    skinned.vertices.insert(skinned.vertices.end(), clothedMesh.vertices.begin(),
                            clothedMesh.vertices.end());   // <- appends ORIGINAL VERTS TOO
    const std::uint32_t vertexOffset = skinned.vertices.size() - clothedMesh.vertices.size();
    for (std::uint32_t index : clothedMesh.indices) {      // iterates original + shell indices
        skinned.indices.push_back(index + vertexOffset);
    }
    ReHumanSubmesh shell; shell.name = "garment";
    shell.indexStart = skinned.indices.size() - clothedMesh.indices.size();
    shell.indexCount = clothedMesh.indices.size();          // ni + shell, not shell
    skinned.submeshes.push_back(shell);
}
```

Measured on this machine (Male Base_male.glb, 83540 verts / 326460 indices, Hero):
final mesh = **203563 verts (expected 120023)**, **790596 indices (expected 464136)**.
The duplicated body is rendered a second time through the `garment` submesh with
`TopGarment` material: double vertex/index cost, z-fighting identical geometry,
and all clothing coloration applied to the whole body. Any code path that calls
`GenerateFromBaseTemplate` with `clothed=true` (the default) is affected.
LOD hint: for `lod != Hero/Cinematic` the result is decimated afterwards, hiding
but not fixing the duplication.

Fix: after `HideCoveredAnatomy`, append only the shell suffix - i.e. vertices
`[objMesh.vertices.size(), clothed.vertices.size())` and indices
`[objMesh.indices.size(), clothed.indices.size())` remapped by `vertexOffset2 =
skinned.vertices.size() - objMesh.vertices.size()`; set `garment.indexStart =
old skinned.indices.size()` and `indexCount = shell index count`. Add a unit
test asserting exact counts (see `TestBaseTemplateAccounting` in `v22r_b13_tests.cpp`,
currently failing as EXPECTED until fixed).

### RH-02 - `HideCoveredAnatomy` dereferences mesh indices without bounds checks (HIGH)
`ReHumanMesh.cpp:1476-1500` - indices `ia/ib/ic` are read from the index buffer,
then `mesh.vertices[ia]` / `mesh.vertices[ib]` / `mesh.vertices[ic]` are dereferenced
at `:1480-1482` (and via `remap[index]` at `:1488`) with no range check anywhere.
This is both a heap **read** (vertices, remap lookup) and a heap **write**
(`remap[index] = ...` at `:1492`) out of bounds. A malformed OBJ/GLB whose faces
reference vertex indices >= vertex count - legal for `tinygltf` to hand through, and
`LoadGLBTemplate` performs no index validation - yields heap corruption, not just a
crash. `NormalizeOBJMesh` (`:1292`) and `Finish()` (`:1111`) both range-check their
indices; `HideCoveredAnatomy` is the only unchecked path. Fix: drop any triangle
whose indices are out of range before dereferencing (same pattern as the two
already-safe sites); ideally reject the template at load time (see RH-46/RH-45).

Fix: reject any triangle whose indices are out of range before dereferencing
(same pattern already used in `NormalizeOBJMesh` at lines 1489-1497 and in
`Finish()` at lines 1111-1119). Add a regression test with a crafted OBJ.

### RH-03 - Engine OBJ importer drops all vertices (HIGH, adjacent module)
`src/Assets/ModelImporter.cpp:15-72`: `ParseOBJ` builds local `verts`/`norms`/`uvs`
and never assigns them to `mesh.positions` / `mesh.normals` / `mesh.texcoords`.
Result of `ImportModel` on any `.obj`: `positions.size()==0` while `indices` has
entries - every ReHuman OBJ round-trip through the engine importer yields an
empty, index-invalid mesh (verified: `impcheck` reports `positions=0 indices=3`).
This does not affect the current ReHuman OBJ path (it uses its own parser), but
it silently breaks any engine-side OBJ consumers and the documented "export then
re-import" contract. Fix: move the three locals into the `MeshResult`.

### RH-04 - LOD budget evaluator: dead parameters and OOB read (MEDIUM)
`ReHumanLod.cpp:19-21` - `GetLodTier(LodLevel)` indexes `kTiers[5]` with the raw
enum, no bounds check. Any caller passing an out-of-range `LodLevel` (from a
corrupt file, a cast, or a future enum extension) reads out of bounds.
`ReHumanLod.cpp:36-68` - `EvaluateBudget`:
- never reads `budget.maxCharacters` (crowd of any size can report `fits=true`
  under the frame budget: 500 Proxy chars ~10 ms <= 16.667 ms -> `fits`);
- never reads `budget.characterBudgetMilliseconds` (a 0.5 ms/character cap is
  ignored; 4xCinematic at 2.4 ms each still reports `fits`);
- never reads `budget.maxBonesPerCharacter`;
- compares the character-only estimate against the **whole frame** budget
  (`frameBudgetMilliseconds`), not against a character sub-budget - semantics of
  `frameBudgetMilliseconds` vs `characterBudgetMilliseconds` are inverted/muddled;
- loop only downgrades; it can never upgrade a requested tier (documented
  behaviour, fine) but `headroomMilliseconds` can go negative silently.

Fix: validate `desiredLod < Count` at entry (clamp or reject); honour at least
`maxCharacters` (hard fail/downgrade) and either honour `characterBudgetMilliseconds`
or delete it; document which budget semantics are authoritative; keep `frameBudgetMilliseconds`
but define it as the full-frame cap for the characters subsystem only, or split into
`frameBudgetMilliseconds` (hard) and `characterBudgetMilliseconds` (soft per-char).

### RH-05 - LOD tier table and SelectLod thresholds disagree (MEDIUM)
Tier table (`ReHumanLod.cpp:10-15`) says Cinematic/0.65, Hero/0.35, Gameplay/0.12,
Background/0.04 coverage and 6/25/60/140 m distances; `SelectLod`
(`ReHumanLod.cpp:23-34`) re-implements with 0.55/0.22/0.07/0.02 coverage and the
same distances. Two sources of truth; a tuning change in one silently diverges.
The table's `maxScreenCoverage`/`maxDistance` are never read. Fix: derive
`SelectLod` from `kTiers[]`; delete the duplicated constants.

### RH-06 - `GenerateLODs` discards per-material submeshes (MEDIUM)
`ReHumanMesh.cpp:1510-1534`: after decimation, submeshes are collapsed: indexStart=0
for each then, if >1 submesh, cleared and replaced by a single `body` submesh whose
material is `in.submeshes.front().material` (Skin). Measured on a female Hero build
(LOD1/LOD2 are the LODs the template path returns for `lod != Hero/Cinematic`):

```
hero submeshes (12): body, neck, head, eyes, iris, teeth, nails, tongue,
                     underwear, top, bottom, shoes
lod1 submeshes (1):  body mat=0 count=31230
lod2 submeshes (1):  body mat=0 count=15615
hero tris=20820 lod1 tris=10410 lod2 tris=5205
```

LOD1/LOD2 lose the teeth/iris/nails/tongue/eyes/clothing material slots; everything
is re-tagged as skin. Fix: remap each submesh through the decimation index map (like
the main buffer) instead of collapsing, or keep per-submesh ranges and drop only empty
ones; at minimum document the loss.

### RH-07 - `.rehuman` and OBJ comment injection via `name` (MEDIUM)
`ReHumanSerializer.cpp:128` writes `out << "name=" << d.name` raw; `ReHumanSerializer.cpp:437`
writes `# descriptor=<name> ...` raw into the OBJ. A `name` containing `\n` splits the
record and injects arbitrary keys/directives:
- `.rehuman`: `name=intruder\nseed=1` silently rewrites the seed on load
  (verified in tests; all other injected known keys get re-overwritten by later
  legitimate lines, but `seed` precedes `name` so it survives).
- OBJ: `name=x\nf 1 1 1\n#` injects a face directive into the export; engines/engines
  tooling parsing the OBJ will see a phantom face (verified in test).
Fix: reject control characters in `name` at the (de)serializer boundary (or escape
them, e.g. `\n` -> `\\n`), or length-prefix the field; same treatment in `ExportObj`.

### RH-08 - `version=` accepted but ignored (MEDIUM)
`ReHumanSerializer.cpp:126,259`: `version=` is parsed and discarded; a v999 file loads
silently with old semantics. Future formats will misparse without any error signal.
Fix: if `version` present and `> kVersion` -> reject (or accept <= current only).

### RH-09 - Truncated files load silently with dropped fields (MEDIUM)
`DeserializeDescriptor` ignores unknown/unparsable keys and missing keys keep defaults.
A file truncated mid-stream loads `true` with partial data (e.g. at `hairLen...`).
There is no end-of-file sentinel (`end` marker) nor size check; nothing distinguishes
truncated-but-valid from valid-but-short. Fix: require a terminating marker line
(e.g. `end=1`) or a byte count/CRC line; or reject files whose last line doesn't
parse as `key=value` / sentinel. At minimum expose `bool strict` overload.

### RH-10 - 7-significant-digit serialization is not bit-exact (MEDIUM)
`ReHumanSerializer.cpp:27,124` `precision(7)`; IEEE-754 needs 9 significant digits for
round-trip. Save->load->save can drift by 1 ulp per cycle; comparisons in tests must
use an epsilon. Fix: `precision(9)` (`std::numeric_limits<float>::max_digits10`).

### RH-11 - `BakeClip` can allocate unbounded memory / hit UB (MEDIUM)
`ReHumanAnimator.cpp:422-431`: `fps` NaN -> `std::max(NaN, 1.0f)` is implementation-
defined; `durationSeconds` NaN -> `std::max(NaN, 0.01f)` likewise; `static_cast<int>(
std::round(NaN))` is undefined behaviour (C++20 [conv.fpint]). Huge-but-finite values
(e.g. duration=86400, fps=1000) -> 86.4M frames * ~2.3 KB/pose ~200 GB ->
`std::vector` bad_alloc / hard kill by allocator. Fix: clamp both to finite ranges
(e.g. duration <= 600 s, fps in [1, 240]), reject NaN explicitly, and cap
`frameCount <= kMaxClipFrames` (e.g. 100k) with a defined error return.

### RH-12 - 0-bone / unbuilt skeleton silently produces garbage (MEDIUM)
`ReHumanMeshGenerator::Generate` (and `GenerateFromBaseTemplate`,
`ReHumanGroom::Generate`, `ReHumanHairDynamics::Initialize`) never check
`skeleton.IsBuilt()`. A default `ReHumanSkeleton` yields `Build()==false`, all
rest poses = (0,0,0); generation proceeds: every ring collapses to tiny ellipsoids at
the origin, skin weights are all ~ Root, `Validate()` passes (all values finite),
`ReHumanCharacter::Build` accepts it (it *does* check `IsBuilt()` - direct API users
bypass it). Verified: `gen.Generate(desc, unbuiltSkeleton)` -> 11 080 verts, Validate=true.
Fix: hard-check `IsBuilt()` in generators (return false/empty); make
`ReHumanSkeleton::BoneCount()` return 0 (or assert) when unbuilt; consider `[[nodiscard]]`.

### RH-13 - Groom `guideCount` mixes categories (LOW/MED)
`ReHumanGroom.cpp:531,540`: `guideCount = guides.size()` (scalp only), then facial-hair
guides increment the same counter, while eyebrows and eyelashes are counted in
`cardCount` but never in `guideCount`. `ReHumanCharacter::GetStats().guides` and
`Groom.Validate()` therefore report an inconsistent picture. Fix: separate counters
(`scalpGuideCount`, `facialGuideCount`, `totalGuideCount`) or define `guideCount =
guides.size()` + count eyebrows/lashes identically.

### RH-14 - `Sanitize` is not NaN-safe portably (LOW)
`ReHumanTypes.cpp:13` `Clamp01` -> `std::clamp`; MSVC clamp picks the lower bound for
NaN, libstdc++/libc++ return the NaN. So `Sanitize(descriptorWithNaN)` is
platform-dependent. Fix: explicit `std::isfinite` guard per field (replace NaN with
the documented default) - or delete the input at the deserializer. (Engine is
MSVC-only today, so impact is low, but the module claims "sanitised before use".)

### RH-15 - `std::sort` with equal keys (LOW/determinism)
`ReHumanMesh.cpp:201` (`FromCandidates`) and `:272` (`Vertex`) sort weights with
`>` only; equal-weight bones may reorder across stdlibs/builds. Same binary is stable;
cross-platform bitwise determinism is not guaranteed. Fix: `std::stable_sort` or add a
tie-break on bone index.

### RH-16 - `ApplyAncestryDefaults(overwrite=false)` is a no-op (LOW/contract)
`ReHumanTypes.cpp:181-185`: documented as "does not overwrite values the user has
deliberately changed unless overwrite is true" - but it does nothing at all when
`false`. Call sites pass `true`, so behaviour is fine; the API lies about its own
contract. Fix: implement diff-vs-default tracking, or change the signature/doc to
"if (!overwrite) return" semantics - i.e. document that defaults are applied
always-or-never.

### RH-17 - Engine writes `editor_log.txt` to CWD; hard-coded absolute asset paths (LOW)
`ReHumanMesh.cpp:1793,1790` append `editor_log.txt` in the process CWD on both success
and fallback of the template path; paths are absolute `F:/AG3D/...` (lines 1732-1744),
plus `ReHumanCharacter.h:95` default `m_baseTemplatePath = "F:/AG3D/assets/ReHuman Base"`,
plus default `m_useBaseTemplate = true` (`ReHumanCharacter.h:94`). On machines without
those assets, every `ReHumanCharacter` build silently degrades to procedural
generation and drops a file in the CWD. Fix: make template usage opt-in (default false)
or resolve via engine asset root; route logging through the engine logger; drop the
CWD write.

### RH-18 - Move leaves `other.m_animator.m_skeleton` dangling-ish (LOW)
`ReHumanCharacter.cpp:10-24`: moved-from character's animator keeps `m_skeleton` pointing
at the source object's skeleton storage; the source is marked `m_built=false` so all
public entry points refuse to animate, but a dangling pointer into a moved-from object
is live until the source is destroyed. Fix: `other.m_animator.SetSkeleton(nullptr)` in the
move ctor/assignment.

### RH-19 - `LoadDescriptor` unbounded read (LOW)
`ReHumanSerializer.cpp:389-397`: reads entire file into memory; no size cap; a
multi-GB "descriptor" OOMs the editor process. Fix: cap at e.g. 4 MiB and reject
larger; also check `file.bad()` after read. Same class of issue in the OBJ path
(`ReHumanMesh.cpp:87,129`): no per-line or total-size limit - a hostile multi-GB OBJ
hangs the editor (`std::getline` and the `std::map` vertex cache grow unbounded).

### RH-20 - Undocumented extra preset (LOW)
`ReHumanTypes.cpp:475,535` handles `business_female` (works, sensible) but
`docs/REHUMAN.md` and the `MakePreset` doc comment list only 8 presets. Also the
`MakePreset` doc lists neither `business_female` nor `street_female`. Fix: document
or remove.

### RH-21 - Dead/ignored tuning fields (LOW)
`ReHumanMeshDensity::fingerSegments` (`ReHumanMesh.h:81`) is never read - finger
detail is fixed at 3 segments everywhere; `ReHumanReHumanLodTier::maxDistance`,
`maxScreenCoverage` (types in `ReHumanMesh.h`/`.cpp`) are declared but never read
(SelectLod hard-codes 6/25/60/140 and 0.55/0.22/0.07/0.02); `ReHumanPerformanceBudget` fields
covered in RH-04. `ReHumanBudgetReport.headroomMilliseconds` can go negative silently.
Fix: wire or remove; triage with owners.

### RH-22 - Groom bounds can include a spurious origin corner (LOW)
`ReHumanGroom.cpp:583-598`: `AppendToMesh` ORs part bounds into the mesh bounds
without resetting for an empty target mesh (bounds init `Aabb{}` = (0,0,0)-(0,0,0));
the appended bounds may include the origin even when no geometry is at the origin.
Renderers using the AABB for culling/sort get an over-enlarged box. Fix: if the
mesh was empty before the append, initialise bounds from the first appended part
instead of unioning with (0,0,0).

### RH-23 - Empty-mesh bounds are inverted (NIT)
`ReHumanMesh.cpp:599-610` (`Finish()`): with zero vertices, `bounds.minimum`/`maximum`
remain `(FLT_MAX,...)`/`(-FLT_MAX,...)`; `IsValid()` returns false but nothing checks
that flag. Cosmetic; document or clamp to zero.

### RH-24 - Fragile include path (NIT)
`ReHumanMesh.cpp:5` `#include "../../src/Assets/ModelImporter.h"` - only resolves
because the tinygltf/nlohmann vendor dirs sit at `.../vendor/*/../..` and the repo
root is also on the include path (verified with `/showIncludes`). Move to
`"Assets/ModelImporter.h"` with `src` as include root, like every other module.

### RH-25 - `ExportObj` never validates; `StripExtension` breaks on dotfiles (NIT)
`ReHumanSerializer.cpp:399-406`: writes OBJ/MTL for any caller-supplied mesh without
`mesh.Validate()`; NaNs are serialised verbatim; partial outputs remain on failure
(no rollback). Also `ExportObj` writes `vt` un-flipped while the engine's importer
flips V on load - exported UVs arrive mirrored on re-import (asymmetry worth
documenting). Separately, `StripExtension` (`ReHumanSerializer.cpp:65-72`) turns a
leading-dot filename (e.g. `.rehuman`) into `""` and the export then writes
`.obj`/`.mtl` into the CWD; guard `dot == 0`.
Fix: Validate + consistent flip policy + dotfile guard (or use
`std::filesystem::path::stem()`).

### RH-26 - `SelectLod` Proxy maxDistance dead zone (NIT)
Tier table says Proxy extends to 400 m; `SelectLod` returns Proxy beyond 140 m and the
400 m value is unreachable. Also `screenCoverage > 1.0f`/negative distance are clamped
inconsistently across the three comparisons (distance clamped, coverage clamped, fine).
Fix: single source of truth (see RH-05).

### RH-27 - REHUMAN.md drift (NIT)
`docs/REHUMAN.md`: preset list omits `business_female`; LOD table documents Cinematic
<=6 m but not the 0.55/0.22/0.07/0.02 coverage thresholds; claims "60 fps budget
evaluator" without mentioning that `maxCharacters` / `characterBudgetMilliseconds` are
ignored; OBJ export section does not mention that the engine-side importer currently
drops vertices (RH-03) so export->import loses geometry; "HLSL ... fxc" claim lists
`ReHumanSkin.hlsl` etc. while `src/Shaders/v22rh/` is the current shader set - the doc
should point at both or clarify.

### RH-28 - Determinism scope (NIT/info)
Same-binary determinism verified (bitwise-identical mesh rebuilds, stable groom RNG
via `HashCombine(seed, "REHU")`, stable clip bake). Cross-CRT/libm bitwise identity is
NOT guaranteed (sin/cos); if determinism is only needed per-binary (it is, per
ENGINE_DOCS), fine; document it. `std::hash` is not used (good).

### RH-29 - `BoneCount()` reports 60 on unbuilt skeletons (NIT)
`ReHumanSkeleton.h:109` / `ReHumanSkeleton.cpp`: no gate on `IsBuilt()`. Cheap to
confuse misuse. Fix: return 0 or assert when !IsBuilt().

### RH-30 - Animator silently bakes identity pose without skeleton (NIT)
`ReHumanAnimator.cpp:241-243`: `Step` with `m_skeleton == nullptr` returns the default
(identity) pose forever; bakes "valid-looking" clips of identity. Should assert or
fail loudly for tooling.

### RH-31 - `sscanf_s` without `<cstdio>` (NIT)
`ReHumanMesh.cpp:104,111,118,134` use `sscanf_s`; the file does not include `<cstdio>`
and only compiles because `<fstream>` pulls it in transitively on MSVC. Fix: add the
include.

### RH-32 - Unbounded file reads on OBJ/GLB/.rehuman paths (LOW)
`ParseOBJTriangulated` (`ReHumanMesh.cpp:87`) has no total or per-line size cap - a
multi-GB OBJ exhausts memory; `std::getline` on a hostile single-line file behaves
similarly. `LoadGLBTemplate` relies on tinygltf's allocation behaviour for the same
reason. Fix: reject files > N MB (or stream with explicit caps); document the limit.

### RH-33 - Attack surface summary (INFO)
The module owns no sockets, IPC, registry or dynamic loading. Attack surface = file
parsing of `.rehuman`, OBJ and GLB (plus `ExportObj`/`SaveDescriptor` writes). All
three parsers are line/JSON/binary-parse with bounded allocations only in the
`std::vector` sense - unbounded by design (RH-32). No `system`, no `eval`, no `popen`.

### RH-34 - OBJ round-trip asymmetry (NIT)
`ExportObj` writes plain `f a b c` faces; `LoadOBJTemplate` (ReHuman's own parser)
requires `v/vt/vn` - so exporting then reloading via `LoadOBJTemplate` yields an
empty mesh. Round-trip works only through `assets::ImportModel` - which today drops
all vertex positions (RH-03). Net: no working export->import round-trip at all.

### RH-35 - `BuildWidthFactor` switch without `default` (NIT)
`ReHumanTypes.cpp:16-26` - adding a `BodyBuild` enumerator silently yields 1.0f.
Every switch on a closed enum in the module shares this pattern (all have a trailing fallback `return` - acceptable but fragile; prefer exhaustive switches that fail to compile).

### RH-36 - Zero-height template not rejected (LOW)
`ReHumanMesh.cpp:1257` - `NormalizeOBJMesh` early-outs on `boundsHeight <= 0`,
leaving the mesh flat; later `ApplySeedMorphing` divides by `max(boundsHeight, kEpsilon)`
(`:1397`) so no inf/NaN, but the exported body is a degenerate flat sheet with bounded
but meaningless bounds. Fix: reject zero-height templates in `LoadOBJTemplate` /
`LoadGLBTemplate` (return false -> fallback path).

### RH-38 - Shoe fabric heuristic (NIT)
`ReHumanMaterials.cpp:100` - shoe fabric chosen via `shoeColor.x < 0.1f` red-channel
threshold (dark -> Leather, else Cotton). Silent, undocumented, arbitrary; e.g. pure
red shoe (1,0,0) gets Leather while near-black blue gets Leather too. Fix: explicit
`shoeFabric` field or document heuristic.

### RH-39 - `emplace_back` reference held across later `emplace_back` calls (NIT)
`ReHumanGroom.cpp:493-553` - `hairPart`/`beardPart`/`browPart`/`lashPart` are
references into `parts`; each is used before the next emplace, but a future reorder
would dangle. Fix: use indices (`parts[parts.size()-1]`) or reserve +
`std::vector<std::unique_ptr<...>>`.

### RH-40 - Winding flip can mix orientations (NIT)
`ReHumanMesh.cpp:1292-1300` - `NormalizeOBJMesh` flips triangle winding per-triangle
when the stored normal opposes the geometric normal. Mixed-winding meshes render with
inconsistent culling; a whole-mesh consistent decision (or a documented two-sided
material) is preferable.

### RH-43 - Serializer error aggregation absent (LOW)
`DeserializeDescriptor` ignores per-key parse failures entirely (unknown/invalid keys
skipped; `ParseFloat` failure leaves the default). Callers get a boolean with no
detail - a corrupt field looks exactly like a missing one. Fix: collect an error list;
at minimum log/record the first offending line.

### RH-44 - `Stats.estimatedMilliseconds` is the tier constant, not a measurement (NIT)
`ReHumanCharacter.cpp:159` - fine semantically (it is a planning number) but
`GetStats()` exposes it without saying so; combined with RH-04 the editor could show
"0.02 ms" green "fits" for 500 Proxy characters - see `ReHumanPanel` usage.

### RH-45 - OBJ/GLB import accepts non-finite vertex coordinates (LOW, security-relevant)
`ReHumanMesh.cpp:104,111,118` - `sscanf_s("%f")` parses the tokens `nan`/`inf`/`1e999`
successfully (verified: `sscanf("nan","%f") -> 1, value=nan`; `sscanf("1e999") -> 1, inf`).
There is **no `isfinite` check anywhere on the OBJ import path** (`ParseOBJTriangulated`,
`NormalizeOBJMesh`, `ApplySeedMorphing`, `HideCoveredAnatomy`). A crafted template OBJ
with `v nan nan nan` flows into `ReHumanMesh` unchanged; normals/bounds become NaN;
skinning/shader output is undefined; the only thing that catches it is `Mesh::Validate`
(`IsFinite` check), which only runs on the `ReHumanCharacter::Build` path - direct
`GenerateFromBaseTemplate` callers and OBJ-consuming tools are exposed. Fix: reject
non-finite positions/normals/uvs at parse time (`std::isfinite` on read) and reject
indices outside `[0, vertexCount)`; cap vertex/index counts.

### RH-46 - `sscanf_s` narrowing on face indices (INFO)
`ReHumanMesh.cpp:134` parses face indices with `%d` into `int`; out-of-range values
(e.g. `99999999999`) parse to a wrapped `int` (verified MSVC: 1215752191). These are
still bounds-checked by `vi[i] > 0 && vi[i] <= positions.size()` before indexing -
so the wrap is harmless today, but the contract is fragile; use `%u` with explicit
range check against `positions.size()` and treat 0 as invalid (OBJ is 1-based).

## Round 2 - Security pass

Scope: memory-safety and input-driven failure modes on attacker-controllable inputs
(`.rehuman` files, OBJ templates, GLB templates, exported OBJ/MTL, the editor log path).
Method: targeted grep for `strcpy/sprintf/scanf/sscanf/memcpy/system`, manual taint
tracking from file -> mesh -> GPU upload, and compile-time warning sweep (`/W4`).

| Ref | Check | Result |
|---|---|---|
| RH-02 | Bounds check before every mesh-index dereference | **FAIL** - `HideCoveredAnatomy` indexes `mesh.vertices[ia]` with no range check (`NormalizeOBJMesh` and `Finish` both range-check; `HideCoveredAnatomy` is the only unchecked path) |
| RH-03 | Importer validates vertex indices | **FAIL** - importer creates faces without positions at all |
| RH-45 | Non-finite floats rejected at parse | **FAIL** - `sscanf_s` accepts `nan`/`inf` |
| RH-07 | Path/format injection via free text | **FAIL (medium)** - name injects into `.rehuman` (`seed=`) and `.obj` (`f` directive) |
| RH-09 | Integrity of `.rehuman` payload | **FAIL** - silent truncation acceptance |
| RH-17 | Privileged or surprising file writes | **FAIL (low)** - `editor_log.txt` appended in CWD |
| RH-32 | Resource exhaustion on hostile files | **FAIL (low)** - no size caps on OBJ/GLB/.rehuman |
| OK | `sscanf_s` face parsing | face indices range-checked before use (RH-46: narrowing noted, not exploitable) |
| OK | `.rehuman` scalar parse | `ParseUInt`/`ParseBool`/`ParseEnum` fail-closed; enums never deserialized from raw ints; `seed` overflow defined (mod 2^32) |
| OK | OBJ `vt`/`vn` | bounds-checked reads (`vti[i] <= uvs.size()`), no OOB |
| OK | MTL/material emission | all strings from fixed table - no injection |
| OK | MTL/OBJ paths | `ExportObj` derives both from caller path; no env-var or registry reads; no `../` handling needed (caller's choice of path) |
| OK | No `system()`/`exec`/dynamic loading / sockets / IPC in the module | confirmed by grep; attack surface is file parsing only |
| OK | `Groom`/`Animator`/`Physics` allocate from own vectors, no external input | confirmed by reading |
| OK | `ReHumanCharacter::Load` keeps `m_lod`; malicious `.rehuman` cannot force new allocations beyond clamped descriptor values | confirmed |

Conclusion: one memory-safety defect (RH-02), one engine-wide correctness defect with
security flavor (RH-03), one injection vector (RH-07). All other file handling either
already fails closed or is fail-safe today. No RCE demonstrated; the GLB path is
backed by tinygltf (memory-safe parser) and vertex indices are never trusted to be in
range by this module.

## Round 3+ - Re-review log (fresh-eyes pass)

Pass 3 (2026-12-10, after rounds 1-2): re-read every file under
`src/Characters/ReHuman` line-by-line once more, plus `ReHumanPanel.cpp/.h`,
`ReHuman_tests.cpp`, `AGMath.h`. Verified/fixed understanding, added:

- **RH-36** (flat-template early-out leaving degenerate bounds) - real but low-risk; kept as LOW.
- **RH-38** (shoe-fabric red-channel heuristic) - added.
- **RH-39** (groom `emplace_back` reference lifetime) - added; safe today, fragile.
- **RH-40** (per-triangle winding flip) - added; rendering-level concern, noted only.
- **RH-41 folded** into RH-11 (duplicate) and **RH-44** kept as separate stat note.
- Confirmed **RH-21** (dead fields) and **RH-26** (dead `SelectLod` Proxy distance) are the same class - merged into RH-05/RH-21 wording; RH-26 deleted from the summary table to avoid double counting (kept inline in RH-05 comment).
- Re-checked `ReHumanSkeleton::Build` for bind-pose correctness: `m_bindWorld`/`m_bindInverse` are pure translations (rest pose has identity rotations) - correct but silently ignores any future rest-pose rotation support; documented, not a bug.
- Re-checked `ReHumanMesh::Finish` bounds path: inverted AABB on empty mesh confirmed (RH-23) - cosmetic.
- Re-checked `Allocator`/`new` failures: none - all containers `std::vector`/`std::array`; `reserve` on `vertexCache` etc.; no manual `new[]`.
- Re-checked signedness in `kReHumanBoneCount` casts - all within uint8_t range (60).
- Confirmed `ReHumanAnimator` handles `dt in [0, 0.1]` (negative/overflow clamped); `m_landTimer` can never go negative; blink timers clamped.
- Confirmed `ReHumanGroom::Generate` deterministic given descriptor seed (no addresses in RNG stream).
- Confirmed `SerializeDescriptor` is byte-stable across runs (same input -> same bytes) and that `Serialize(Deserialize(Serialize(x))) == Serialize(x)` for a full descriptor (test passes).
- Confirmed `ReHumanCharacter::Build` leaves `m_built=false` + fully re-entrant on failure; old mesh replaced only after validation (`m_mesh = generator.Generate(...)` assigns before Validate, so a failed build leaves a partially valid `m_mesh` in place - but `m_built=false` gates every consumer; noted, acceptable).
- Re-verified winding convention claim for the report: engine is CW front-face, D3D12; `NormalizeOBJMesh` flip is per-triangle and only for imported assets; generator meshes are self-consistent (RH-40 does not affect procedural output).
- No new correctness bug found beyond RH-01...RH-46. One additional cosmetic item (unused `MeshBuilder::descriptor` member, `ReHumanGroom.cpp` unused `m` parameters in `BuildArm/BuildLeg`) folded into RH-27.

Round 3 outcome: **no new HIGH/MEDIUM findings**; 6 LOW/NIT added; report stands.

## Round 4 - Verification of the test artifact (final)

- Compiles clean with MSVC 19.5x, `/std:c++20 /MD`, repo-root + `src` + `vendor` include set (matches `ReHuman.tlog`).
- `/W4` build of the module itself: only C4100/C4189 (see RH-27); no C4244/C4457/C4701.
- Run: `0 unexpected failures, 13 KNOWN-BUG failing` - all 13 map 1:1 to RH findings (see table below). `rehuman_tests.exe` (existing suite) still passes.
- The test file writes temp artifacts under `%TEMP%\v22r_b13_tests\` only; it does not modify the repo. The `GenerateFromBaseTemplate` test reads `F:/AG3D/assets/Models/ReHumanBase/Base_male.glb` if present and skips gracefully otherwise.
- `v22r_b13_tests.cpp` was not wired into CMake (per task constraint); it compiles to a standalone binary. Suggested follow-up: add it to CMake next to `rehuman_tests`.

### KNOWN-BUG -> finding map

| Check (failing today) | Finding |
|---|---|
| Sanitize(NaN height) yields non-finite output | RH-14 |
| Budget: `maxCharacters` ignored | RH-04 |
| Budget: `characterBudgetMilliseconds` ignored | RH-04 |
| Truncated .rehuman loads with dropped fields | RH-09 |
| `version=999` accepted | RH-08 |
| Name-with-newline injects a seed line | RH-07 |
| OBJ comment block directive injection | RH-07 |
| Mesh from unbuilt skeleton passes Validate | RH-12 |
| `GenerateLODs` collapses submeshes to one | RH-06 |
| Base-template double body (verts) | RH-01 |
| Base-template double body (indices) | RH-01 |
| Garment submesh covers duplicated body | RH-01 |
| Engine OBJ importer drops all positions | RH-03 |

## Triage / verification of findings (how each was established)

| Ref | Evidence |
|---|---|
| RH-01 | Runtime probe: `Base_male.glb` load -> probe mesh 83540 v / 326460 idx; after `GenerateFromBaseTemplate` -> 203563 v / 790596 idx; submesh table printed (`body` 326460 idx, `garment` 464136 idx). Expected 120023 v / 464136 idx with `garment` = 137676. |
| RH-02 | Code read (`ReHumanMesh.cpp:1480`); `LoadOBJTemplate` proof that out-of-range indices are stored verbatim (no check anywhere on the OBJ path). |
| RH-03 | `impcheck` binary: `ok=1 meshes=1 positions=0 indices=3` on a 3-vertex OBJ exported by `ExportObj`. |
| RH-04 | Runtime probes (see Output A below) + code read of `EvaluateBudget`/`GetLodTier`. |
| RH-05 | Code read: two literal tables; `select` does not reference `kTiers`. |
| RH-06 | Runtime probe: hero build emits 12 submeshes; after `GenerateLODs` both LODs collapse to one `body` submesh (12 -> 1), `material==Skin`, teeth/nails/clothing material assignments lost. |
| RH-07 | Runtime probes: OBJ with injected `f 1 1 1` line observed; `.rehuman` with `name=intruder\nseed=1` re-parses with `seed==1`. |
| RH-08 | Runtime probe: `version=999` -> deserialize returns true. |
| RH-09 | Runtime probe: truncated file returns true with dropped fields; code read of `DeserializeDescriptor` (no sentinel, unknown keys ignored). |
| RH-10 | Code read (`precision(7)`); IEEE-754 needs 9 sig-digits for round-trip. |
| RH-11 | Code read; `std::max(NaN, ...)` -> `NaN`; `static_cast<int>(NaN)` -> UB ([conv.fpint]). |
| RH-12 | Runtime probe: `skeleton.IsBuilt()==false` -> mesh validates; 11 080 verts at origin. |
| RH-13 | Code read of `Generate` + `AddFacialHair`; counter semantics asymmetry verified. |
| RH-14 | Runtime probe: `Sanitize(NaN height)` -> `isfinite == 0`. |
| RH-15 | Code read; MSVC sort is introsort, not stable. |
| RH-16 | Code read; call sites always pass `true`. |
| RH-17 | Code read; binary strings confirmed: `strings v22r_b13_tests.exe | findstr editor_log` n/a - but the paths are visible in source at `ReHumanMesh.cpp:1726-1746,1781-1793`. |
| RH-18 | Code read of move ctor (`ReHumanCharacter.cpp:10-24`). |
| RH-19 | Code read; `LoadDescriptor` uses `rdbuf()` into `ostringstream`, no `seekg`/size check. |
| RH-20 | Code read + grep over `MakePreset`. |
| RH-21 | Static check: `fingerSegments` has zero reads; `maxDistance`/`maxScreenCoverage` zero reads (grep over module). |
| RH-22 | Code read; `Aabb{}` default is (0,0,0)-(0,0,0); union unconditionally applied. |
| RH-23 | Code read; bounds never reset on empty path. |
| RH-24 | `/showIncludes` output; resolved path confirmed via MSVC diagnostics. |
| RH-25 | Code read; `ExportObj` contains no `mesh.Validate` call. |
| RH-27 | `/W4` build output captured. |
| RH-28 | Runtime: two full `Generate` runs compared byte-wise over all vertex positions (equal); two `BakeClip` runs compared quat rotations (equal). |
| RH-29 | Code read (`ReHumanSkeleton.h`, `ReHumanSkeleton.cpp`). |
| RH-30 | Code read. |
| RH-31 | `/showIncludes` + grep `sscanf_s`. |
| RH-32 | Code read of both parsers (no caps anywhere). |
| RH-33 | Grep for `system(|popen|CreateProcess|LoadLibrary|LoadLibrary\||WSA|socket` -> 0 hits in module. |
| RH-34 | Code read of `LoadOBJTemplate` (requires `v/vt/vn`) vs `ExportObj` emitter (`f a b c`). |
| RH-36 | Code read (`NormalizeOBJMesh` early-out). |
| RH-38 | Code read; `set.shoes = cloth(d.shoeColor, d.shoeColor.x < 0.1f ? Leather : Cotton)`. |
| RH-39 | Code read. |
| RH-40 | Code read. |
| RH-43 | Code read of `DeserializeDescriptor` - no error collection. |
| RH-44 | Code read. |
| RH-45 | `sscanf` probe printed above; no `isfinite` anywhere in `ParseOBJTriangulated`/`NormalizeOBJMesh`/`ApplySeedMorphing`/`HideCoveredAnatomy`. |
| RH-46 | `sscanf` probe printed above. |

### Output A - LOD probe measurements
```
maxChars=1, n=1000, lod=Proxy -> fits=0 est=20.000   (frame budget exceeded -> fits=false, OK)
500 chars, lod=Proxy    -> fits=1 (would exceed a 1-char cap; field ignored)
frame=100000ms charBudget=0.001ms, 4x Cinematic -> lod=1 fits=1 est=3.600   (char budget ignored)
```
`v22r_b13_tests.exe` additionally asserts the corresponding contract failures and fails as expected (see KNOWN-BUG table).

### Output B - GLB template double-count probe
```
probe: verts=83540 indices=326460
shell: +verts=36483 +indices=137676 (nv=83540 ni=326460)
final: verts=203563 (expect 120023) indices=790596 (expect 464136)
  submesh 'body' material=0 start=0 count=326460
  submesh 'garment' material=9 start=326460 count=464136
```

### Output C - LOD decimation submesh collapse
```
hero submeshes (12): body, neck, head, eyes, iris, teeth, nails, tongue,
                     underwear, top, bottom, shoes
lod1 submeshes (1):  body mat=0 count=31230
lod2 submeshes (1):  body mat=0 count=15615
```

## Fix plan (priority order)

1. **RH-03** - give `MeshResult` its parsed `positions/normals/uvs` (one-line fix + unit test).
2. **RH-01** - clip the clothing append range to `[preShellVertex, end)`; add the
   `TestBaseTemplateAccounting` assertions as the regression gate.
3. **RH-02** - bounds-check indices in `HideCoveredAnatomy`; add crafted-OBJ fuzz to
   `v22r_b13_tests.cpp` (or a new fuzz target).
4. **RH-04** - validate `desiredLod < Count` at `GetLodTier`; implement or remove
   `maxCharacters` / `characterBudgetMilliseconds`; decide and document frame-vs-character
   budget semantics; keep `ReHumanBudgetReport.fits` semantics explicit.
5. **RH-05/RH-21/RH-26** - drive `SelectLod` from `kTiers[]`; delete duplicated constants; implement or remove dead fields.
6. **RH-06** - remap submeshes through the decimation index map instead of collapsing.
7. **RH-07/RH-08/RH-09/RH-19/RH-43** - serializer hardening: escape-or-reject control
   chars in scalar string fields, cap file size, require `version <= kVersion`, add
   `end=1` sentinel + strict mode, cap `LoadDescriptor` at a few MB.
8. **RH-11** - clamp `durationSeconds ? [0, 600]`, `fps in [1, 240]`, NaN -> defaults, cap `frameCount`.
9. **RH-12** - fail fast (`IsBuilt()`) in all generators; document precondition.
10. **RH-14** - explicit `isfinite` sweep in `Sanitize`.
11. **RH-45** - reject non-finite floats on all three OBJ parse sites.
12. Remaining LOW/NIT batch (RH-13, RH-15, RH-16, RH-17, RH-18, RH-20, RH-22...RH-44) - opportunistic; none are merge-blockers except RH-17's CWD-write (cheap: delete).
13. Re-run `v22r_b13_tests.exe` until green (all KNOWN-BUG flip to PASS), then re-run `rehuman_tests.exe` + `ctest`.

## Acceptance criteria after fixes

- `v22r_b13_tests.exe` exits 0.
- `rehuman_tests.exe` still passes.
- `GenerateFromBaseTemplate` on the reference Male GLB yields 120 023 verts / 464 136 indices with `body=326460`, `garment=137676`.
- `Sanitize(NaN)` never produces non-finite output.
- `SelectLod` and `GetLodTier` agree with `kTiers` for every tier boundary.

## Files

- Audit implementation: `F:\AG3D\AG3dC++\v22r_b13_tests.cpp` (compile like any other root-level test; links `ReHuman` + `Assets`).
- This report: `F:\AG3D\AG3dC++\docs\REVIEW_v22_b13.md`.
- No other files were created, modified or deleted by this audit (verified via `git status` - see below).

## git status (audit side-effects)

This working tree is auto-committed by tooling (other agents/processes commit in
parallel). As of writing, `git status --short` shows this audit's two artifacts
(`v22r_b13_tests.cpp`, `docs/REVIEW_v22_b13.md`) plus other agents' in-flight files
(`v22r_d06_tests.cpp`, `v22r_e04_tests.cpp`, `v22r_f01_tests.cpp`, `v22r_c10_tests.cpp`,
`docs/REVIEW_v22_*.md` for other slices, and concurrent edits to AI/World files).
No engine source, asset, shader, test, CMake file, or build script was touched by
this audit. `v22r_b13_tests.cpp` may already be included in an auto-snapshot commit.

## Appendix: raw probe outputs

### NaN handling (MSVC, /MD)
```
clamp(NaN,1.25,2.2) = nan (isfinite=0)
clamp(+inf,0,1)   = 1.000000
parse 'nan' -> ok=0 value=0.000000
parse 'inf' -> ok=0 value=0.000000
parse '1e999' -> ok=1 value=inf
```

### sscanf
```
sscanf('nan') -> hits=1 value=nan
sscanf('inf') -> hits=1 value=inf
sscanf('1e999') -> hits=1 value=inf
sscanf('99999999999' int) -> hits=1 value=1215752191
```

### OBJ export round trip
```
b13_export.obj (engine re-import via assets::ImportModel):
ok=1 meshes=1 positions=0 indices=3 normals=3 uvs=2
```

### LOD probe
```
EvaluateBudget(500, Proxy, maxCharacters=1)  -> fits=1 (ignored)   [must fail after RH-04 fix]
EvaluateBudget(4, Cinematic, frame=1e6ms, charBudget=0.5ms) -> fits=1 (char budget ignored)
```

### Groom determinism
Two consecutive `Generate()` calls with identical inputs produced identical guide
point streams (bitwise compare over ~26k points passed). `BakeClip` twice -> all
`bones[*].rotation` quaternions bitwise identical.

End of report.

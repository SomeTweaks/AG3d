# AG3D v22 review — round q02 (src\ + editor)

**Method:** full read of `Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`
(8 985 / 5 325 / 6 555 lines), then a live pass over `AG3dC++\src\` and
`AG3dC++\src\Editor\` (one file per step, findings only, no code changed).
Line numbers are from the working tree at the time of this review.

**Deliverables of this round:**
- tests → `AG3dC++\v22r_q02_tests.cpp` (new file, self-contained `main()`)
- report → this file

---

## 0. Verified-already-fixed (do not re-open)

| Finding | Evidence (current tree) |
|---|---|
| v21 shutdown heap corruption (`0xC0000374`, whiteTexture double-free) | `src\Editor\EditorApp.cpp:1187` (`Texture2D* whiteTexture = nullptr;`), `:3428` plain assignment, `:2066` `whiteTexture = nullptr;` at shutdown — `textureCache` is the single owner. The AUDIT_v22.md S1 fix is present. |
| AG3D_QUIT_AFTER parsed every frame | `src\Editor\Main\EditorMain.cpp:1609-1616` — parsed once into `quitAfterLimit` before the loop. |
| Per-frame scratch-vector allocations (overlay / buildings / nodes) | `EditorApp.cpp:1181-1183` members `overlayLines`, `overlayVisibleNodes`, `visibleBuildingsScratch` reused with `clear()` (`:12937-12938`, `:13664-13665`). |
| Unchecked `frameIndex` writes / sand-particle vertex overflow | guards at `:12235`, `:13203-13206` (`clamp(..., kMaxSandParticleVertices)`), `:8319`, `:9561`, `:9694`. |
| Stale v16 build stamp in EditorMain | `EditorMain.cpp:5-8` now carries a v22 stamp. |
| ragdoll energy pump (documented v22 changelog fix) | `src\Physics\Ragdoll\ActiveRagdoll.cpp:376` comment + clamp path; `docs\TESTS_v22.md:4109-4121`. |

---

## 1. Round 17 — PERF (src\ + editor)

### P1 — `src\Editor\EditorApp.cpp:11996-12034` (every entity, every frame)
`Render3D` rebuilds, for **every** entity: `MakeWorldMatrix`, `XMMatrixInverse`
(determinant check) and a conservative world AABB from 8 transformed corners —
and sets `entity.worldBoundsValid = false;` at the top of the loop, which defeats
the flag as a cross-frame cache. Static entities (props, trees, LOD meshes) pay
the full cost every frame although their transform never changes.
**Fix:** keep `worldBoundsValid`; set it to `false` only when
position/rotation/scale/parent changes, and skip the inverse + 8-corner pass
while it is `true`. This is AUDIT_v22.md §4.1 and it is still open.

### P2 — `src\Editor\EditorApp.cpp:12049-12051` (per frame)
`Texture2D* grass = LoadTexture(grassTexturePath, 512);` is called from
`Render3D` every frame. `LoadTexture` (`:4450-4451`) builds a fresh key string
(`path + "#" + std::to_string(maxDimension)`) and does an `unordered_map`
lookup each time, plus the `assetRoot / "Textures" / "grass.bmp"` fallback path
allocation on the first frame.
**Fix:** resolve the default path once at init and cache `Texture2D* grassTexture`
next to it.

### P3 — `src\Editor\EditorApp.cpp:8342-8344` (per frame)
The foliage-collider collection loop keeps scanning the whole entity list after
`count >= kMaxFoliageColliders` because the guard is a `continue`, not a `break`.
**Fix:** `break` (AUDIT_v22.md §4.10, still open).

### P4 — `src\AI\v22\TrafficVehicle.cpp:1084-1098` (per vehicle per tick)
`std::pow(state.speed / max(...), 4.0f)`, `std::pow(desiredGap / gap, 2.0f)` and
three `std::sqrt` calls in the car-following update. `pow(x,4)`/`pow(x,2)` are
an order of magnitude more expensive than `x*x*x*x` / `d*d` and are a measurable
fraction of a traffic tick.
**Fix:** replace integral `pow` with multiplications; keep `sqrt` (determinism).

### P5 — `src\World\Pathfinding\v22\GridNav.cpp:154-210` (per query)
`AStarSearch` allocates `gScore`, `parent`, `closed` (3 × `cellCount`) plus a
`priority_queue` per call — with the documented default 256×256 grid that is
~3 × 65 536 entries + heap churn per `FindPath`. The LRU `PathCache` softens
repeats, but a cache miss still pays the full allocation.
**Fix:** keep per-`Grid` scratch buffers (cleared, not reallocated) as members.

### P6 — checked and clean (no action)
`WorldStreamer::Update` (`src\World\Streaming\WorldStreamer.cpp:199-264`) uses
member scratch + `std::sort` on ids; `WeatherSystem::Update` is allocation-free;
`PlayerController` and `ActiveRagdoll` allocate only at setup;
`CityRoadGridGenerator` cost is generation-time only;
`PopulationSpawner` (`src\AI\Population\PopulationSpawner.cpp`) allocates only
on spawn (`:209`).

---

2. Round 2 — security

### P7 — `src\Editor\EditorApp.cpp:11733-11757` (per frame, per ReHuman entity)
The full ReHuman animation pose (bone transforms, breathing, blink, jaw, hair
sway, cloth flutter) is computed every frame and then discarded — `(void)pose`
at `:11755`; the eval only exists to tick the hair/cloth physics. On top of
that, 11 `rehumanAnimInput` fields are rewritten per entity per frame
(`:11737-11748`) although they are constant idle inputs.
**Fix:** cache the idle input once; gate `Update()` behind a "preview visible"
flag and/or skip the pose when nothing consumes it (skinned rendering is still
unwired — see docs\REHUMAN.md). Same finding as AUDIT_v22.md §4.7, still open.
## 2. Round 2 — security
### S1 — `AG3dC++\hybrid_engine.cpp` (legacy root file, out of any target)
Hard-coded `0.016f` in `RigidBody::AddForceAtPos` (`:5472`), `worldPos`
ignored (no torque), and `VehicleSystem::UpdatePhysics` (`:5515`) hard-codes
`float terrainY = 0.0f;` under a comment that claims "RAYCAST SUSPENSION".
It also defines a mock `ImGui` namespace (`:5376-5383`) and `using namespace
std;`. This is a demo/mock file, but it is the first thing a reviewer or a
`build_all.py` user compiles, and `AutoLODGenerator::GenerateLOD` (`:5438-5442`)
returns a copy with `lodLevel++` while never reducing triangles — a capability
claim the code does not have.
**Fix:** remove from the release tree or move behind an explicit demo target;
never copy any of it into a simulation module.

### S2 — `AG3dC++\FoliageSystem.cpp` / `.h` (legacy root files, broken)
Non-deterministic by design (`random<double>()`, `randomDouble`, `randomUniform`
at `:654`, `:688`, `:725`) — a direct `ENGINE_DOCS.md:143-149` violation if
revived — and it does not compile as written:
- `:653` `WorldPartition::WorldToCell(FoliageSystem::WorldToCell({x, z}))` —
  `FoliageSystem::WorldToCell` does not exist in the class and the argument is
  a `CellCoord`, not a `Vec3`;
- `:656` `inst.typeId = type.id;` — `FoliageType` (`FoliageSystem.h:753-762`)
  has no `id` member, and no `type.id` is ever assigned;
- `:716` `clearAll()` vs the declared `ClearAll()` (`FoliageSystem.h:30`);
- `std::string` members without `#include <string>`.
**Fix:** delete or move to `archive/` outside any CMake target. The live
replacement is `src\World\Foliage\ProceduralFoliageSystem` (deterministic, tested).

### S3 — asset-loader attack surface (UGC / mod reachable)
Per `docs\AUDIT_v22.md` security addendum F-04/F-05 (still open):
`src\Assets\ModelImporter.cpp:52` pushes `vi[i] - 1` with no
`0 < idx <= vertexCount` check (0 wraps to `0xFFFFFFFF`), and `LoadAGMAT`
(`:140-148`) does `resize((size_t)count)` from an unvalidated `int` from the
file. `vendor\tinygltf\tiny_gltf.cpp:73,248-326` has an uncaught
`json::parse`, unvalidated `bufferView`/`buffer` indices (default `-1`) and
`reserve(accessor.count)` straight from JSON.
`src\Core\SceneSerializer.cpp` is the in-tree reference for the correct pattern
(size caps + `isfinite` + strict remaining-bytes). Keep F-04/F-05 on the P0
list of the inherited security audit; `EditorApp`'s own texture path
(`CreateTexture`/`LoadTexture`) is bounds-safe (`:4299-4304`, `:4313-4319`).

### S7 — `src\Gameplay\Building\BaseBuilding.cpp` — stack buffer overflow (NEW, reproducible)

`BaseSaveData::pieceData` is `std::array<std::uint32_t, 4> pieceData[128]`
(`BaseBuilding.h:93`) — 16 bytes per piece — but `SaveBase` writes five words
plus a 30-byte name field into it (`BaseBuilding.cpp:106-129`):

```cpp
packed[0] = ...;  packed[1..3] = position;  packed[4] = nameLen;   // 5 words
std::memcpy(&packed[5], piece.displayName.c_str(), nameCopyLen);   // 30 bytes
std::memset(&packed[5] + nameCopyLen, 0, 30 - nameCopyLen);
```

`&packed[5]` is already past the end of the 4-word array; the name field pushes
the write ~140 bytes into the stack struct. Every `SaveBase` on a base that has
at least one piece overflows it. Reproduced with a standalone probe
(`cl /std:c++20`, no D3D12): the process dies with
`STATUS_STACK_BUFFER_OVERRUN` (`0xC0000409`).

Compounding defects in the same file:
- `SaveBase` sets `data.pieceCount = m_pieces.size()` (`:95`) **before** clamping
  the packed array to 128 (`:98-99`), so a >128-piece base writes a count the
  array cannot hold;
- `LoadBase` iterates `for (i = 0; i < data.pieceCount; ++i)` (`:157`) with
  `pieceCount` read straight from the file — no bound check → stack over-read
  on a corrupt/hostile `.agbase`;
- `LoadBase` never checks the stream state, so a 4-byte truncated file is
  accepted as a valid empty base (silent data loss);
- `LoadBase` restores `piece.position = {0,0,0}` (`:180`, acknowledged in the
  comment) — a save/load round trip moves every piece to the origin;
- `packed[0]` packs floats by integer shift (`dimensions.x << 16`), so
  dimensions lose all fractional precision.

**Fix:** size the slot for the real format (or use a `uint8_t[32]`-per-piece
byte array), clamp `pieceCount` to the array on save, validate
`pieceCount <= 128` and `file.gcount() == sizeof(BaseSaveData)` on load, and
store position/dimensions with `memcpy` of the floats instead of packing.
### S4 — inherited netcode/script findings (docs\AUDIT_v22.md addendum F-01…F-18)
The P0 list stands unchanged and is **not** linked into `ag3d_editor`: script-VM
unchecked `pc`/native index (RCE-class), `LZ4_decompress_fast` without a source
bound, unsized `formatf(dst, src)` family, plaintext HTTP for CD-key
registration, unsigned `.sco`. Nothing in this round contradicts the triage
order F-01 → F-02 → F-03 → F-04 → F-07.

### S5 — `AG3dC++\engine_settings.py:4748` (`load`)
`k, v = line.strip().split("=", 1)` on a hand-edited INI: a line of only `=`
yields an empty key (harmless), values containing `=` are truncated at the
first one. `set_from_string` already returns a failure string for unknown keys,
so this is cosmetic.

### S6 — published shader-model contract
`AG3dC++\Website\index.html:200` still advertises "DirectX 12 (SM 6.0+)" while
every runtime path compiles `vs_5_0`/`ps_5_0` and the engine contract is SM 5.0
(`features.html`, `tech.html`, `roadmap.html` all say SM5.0 correctly).
**Fix:** correct index.html to SM 5.0.

---

## 3. Round 3+ — correctness, determinism, contracts

### C1 — `src\Core\Spline\SpatialSpline.h:13-23, 55` (pinned by the new test)
`SplineEvent` has no time field: `AddEvent(float t, Type)` drops `t` and
`Events()` returns insertion order while the header documents "Get all events
sorted by time" (`:57-58`). Open since `docs\GAMEPLAY_v22.md` §7.2.
**Fix:** add `float t` to `SplineEvent`, `stable_sort` on insert (authored order
is preserved for equal `t`), then delete `MissionRunner`'s private schedule.

### C2 — `src\World\Pathfinding\v22\GridNav.cpp` / `docs\NAV_v22.md`
The doc claims "All math uses `DeterministicRng` from `AGMath.h` (xorshift64)",
but AUDIT_v22.md §5 V3 records **four** different DeterministicRng
implementations (`Core/Math/AGMath.h:872-907` xorshift32, `AI/AIMath.h:142-166`,
`Environment/Atmosphere/AtmosphereMath.h:236-256`,
`Gameplay/Weapons/GameplayMath.h:181-205`) with different method sets. The
doc's claim is unverifiable as written.
**Fix:** consolidate to one definition in `AGMath.h` + `using` aliases, or fix
the doc.

### C3 — `src\PCG\BuildingGenerator.cpp:100-127`
A private xorshift `Rng` maps seed `0` → `0x9e3779b9` (`:102`) while the engine
RNG maps `0` → `0x6D2B79F5` (`AGMath.h:874-875`), so the same seed produces
different streams in PCG vs gameplay (AUDIT_v22.md V1, still open).
**Fix:** use `ag3d::DeterministicRng`; delete the local class and the unused
`<random>` include at `BuildingGenerator.h:37`.

### C4 — `src\Physics\Vehicles\VehicleHandling.cpp:11`
Hard-coded `dt = 0.016f` ("60 FPS") instead of `1.0f/60.0f` — a ~4 % period
error (AUDIT_v22.md V5, still open). **Fix:** use the shared fixed step.

### C5 — contradictory test baselines in `docs\`
`docs\TESTS_v22.md:4068` says "25/25 passed (100 %)" while
`docs\V22_PLAN.md` §5 and `docs\V22E.md:5481-5485` record 17/18 with
`ragdoll_tests` failing, `docs\INTEGRATION_v22.md` Step 12 expects 0 after the
fix, and `ENGINE_DOCS.md` calls ragdoll an accepted exception. Two baseline
records disagree inside the same folder.
**Fix:** one canonical ctest table in `docs\TESTS_v22.md`; reference it from the
other docs.

### C6 — shader subfolder shipping trap (docs\INTEGRATION_v22.md §1.4/T1)
The CMake copy steps ship only the top-level `src\Shaders\*.hlsl`;
`v22\`, `v22fx\`, `v22ui\`, `v22rh\` are not copied next to `ag3d_editor.exe`,
and `ShaderDirectory()` prefers the folder next to the exe. Any runtime
`CreateShaderFromFile("v22fx/ParticleV2.hlsl", ...)` therefore shows the fatal
"SHADER FILE MISSING" modal in a shipped build while working in a dev tree.
Still open — INTEGRATION Step 2 must land before any subfolder shader is wired.

### C7 — `src\Characters\ReHuman\ReHumanLod.h:31`
Hard-codes a 16.667 ms budget and labels results "60 fps" while the release
contract is 33.3 ms / 30 FPS on Series S (AUDIT_v22.md §2). Over-restrictive,
not a breach. **Fix:** parameterize per platform tier.

### C9 - compiler-verified dead code that corroborates S7 / GAMEPLAY_v22.md 7

A `/W4 /permissive-` build of the round's link line flags, in tree code:

| Site | Warning | Meaning |
|---|---|---|
| `src\Gameplay\Building\BaseBuilding.cpp:174-176` | C4189 x3 | `posX/posY/posZ` are unpacked and never used - the load path really does drop the position (S7) |
| `src\Core\Spline\SpatialSpline.cpp:74`, `:129` | C4189 | `best_t` / `frac` unused locals |
| `src\Core\Spline\SpatialSpline.cpp:98`, `:150` | C4100 | `max_t` unreferenced; `GetSegment` ignores `a`/`b` out-parameters |
| `src\Assets\ModelImporter.cpp:146` | (see S3) | `count` may stay indeterminate if `f >> count` fails |

These are exactly the "unused locals / unreferenced parameters" items
`docs\GAMEPLAY_v22.md` 7.3 asks the owning agents to clean up; they are still
present. Fix them together with the S7 / 7 work, not as a separate pass.
### C8 — API overstatement in dead code
`hybrid_engine.cpp:5438-5442` ("AutoLOD") and `:5453-5459` ("AssetManager")
return stub data with names that imply full features (see S1).

---

## 4. Tests added this round

`AG3dC++\v22r_q02_tests.cpp` — new, self-contained `main()`, deterministic,
renderer-free, no D3D12 device, no Win32, no `rand()`/`time()`.

Build + run (F:\AG3D\AG3dC++, MSVC vcvars64):

```bat
cl /nologo /std:c++20 /EHsc /W3 /I src v22r_q02_tests.cpp ^
   src\Core\Spline\SpatialSpline.cpp ModelHierarchy.cpp WaterSimulation.cpp LPPE.cpp ^
   /Fe:F:\WinTemp\v22r_q02\v22r_q02_tests.exe
F:\WinTemp\v22r_q02\v22r_q02_tests.exe
```

Coverage (111 checks):

| Group | Pins |
|---|---|
| `TestPerspectiveProjectionMatrix` | `Mat4::PerspectiveFovLH` diagonal/row invariants (guards the D1 dead-store site) |
| `TestMatrixHelpers` | `LookAtLH`, `RotationY`, `Translation`, matrix product |
| `TestSplineTwoPoints` | two-point spline endpoints + linear midpoint + determinism + finite |
| `TestSplineManyPointsAndEvents` | multi-point endpoint exactness, no NaN; **DEFECT** pin for C1 |
| `TestWaterSimulationContract` | emit gate, gravity, dt clamp, bit-determinism, 4096-source cap, AddSource validation |
| `TestLppeSelectLevelValidation` | near/far LOD monotonicity + 4 invalid-input rejections + build-settings validation + empty hierarchy |


| `TestBaseBuildingSaveLoad` | `BaseSaveData::pieceData[i]` capacity vs the pack format (**DEFECT** — stack overflow, see S7); truncated-file acceptance (**DEFECT**); 128-piece array capacity |

Result (both `/Od` and `/O2`): `v22r_q02: 114 checks, 0 FAIL, 3 DEFECT`, exit 0.
The three DEFECTs are:

1. `SplineEvent` drops `t` (C1) — flips to a plain pass once C1 is fixed;
2. `BaseSaveData::pieceData[i]` is 16 bytes but the packer writes 5 words +
   a 30-byte name (S7) — flips once the format is sized correctly;
3. `LoadBase` accepts a truncated file as a valid empty base (S7).

Link line used:

```bat
cl /nologo /std:c++20 /EHsc /W3 /I src v22r_q02_tests.cpp ^
   src\Core\Spline\SpatialSpline.cpp ModelHierarchy.cpp WaterSimulation.cpp LPPE.cpp ^
   src\Gameplay\Building\BaseBuilding.cpp /Fe:F:\WinTemp\v22r_q02\v22r_q02_tests.exe
```

---

## 5. Fix plan (ordered)

1. **P1, P2, P3** — editor per-frame waste; trivial edits; directly protects the
   33.3 ms Series S budget.
2. **C1** — `SplineEvent` time field + sort; unblocks removing the
   `MissionRunner` workaround (and flips the new test's DEFECT to a pass).
3. **S2** — delete/archive `FoliageSystem.*` and `hybrid_engine.cpp`; removes a
   determinism violation and non-compiling code from the tree.
4. **C3, C4** — RNG unification and the fixed 1/60 timestep.
5. **S6, C6** — website SM5.0 correction and the shader-subfolder copy
   (INTEGRATION Step 2) before any subfolder shader is wired.
6. **S3** — OBJ/AGMAT/glTF loader hardening (UGC attack surface, P0 of the
   inherited security audit).
7. **S7** — `BaseBuilding` save/load stack overflow: highest-severity new
   finding of this round (crash reachable from the editor's building tools);
   the pack-format fix also removes the load-side over-read and the silent
   position loss.
8. **P7 / C7 / R9** — ReHuman pose discard, per-platform LOD budget, stale
   root `.obj` detritus.

No source file was modified by this review; the only files written are
AG3dC++\v22r_q02_tests.cpp and this report.
---

## 6. Round 4 — coverage of the remaining `src\` tree (swept)

Files read this round and found clean (no new finding):

| File | Result |
|---|---|
| `src\World\Terrain\TerrainSystem.cpp` | allocations only at cell build (`:11`, `:31`, `:95`); sqrt only in distance helpers — fine |
| `src\World\Foliage\ProceduralFoliageSystem.cpp` | trig per blade/card is generation-time only (patch build), not per-frame |
| `src\World\Map\InteractiveWorldMap.cpp` | icon list push_back only (`:10`); the stray `.cpp.new` backup is gone from the tree |
| `src\Audio\SoundManager.cpp` | acknowledged miniaudio stub (`:24` `m_engineInitialized = true`). Minor: `LoadSound` `:36-38` grows `m_slots` with `resize(capacity + 16)`, which value-initialises 16 default slots and makes the returned index space sparse |
| `src\Gameplay\Animation\ProceduralAnimator.cpp` | pure data-driven pose tables; no per-frame allocation |
| `src\Physics\Water\Buoyancy.cpp`, `src\Core\RockstarCamera\RockstarCamera.cpp` | no dynamic allocation / no transcendentals in the step path |
| `src\World\Streaming\WorldStreamer.cpp` | member scratch + id sort; deterministic across registration order (pinned by `Streaming_tests.cpp:TestStreamerDeterminism`) |
| `src\Environment\Atmosphere\WeatherSystem.cpp` | allocation-free `Update` |
| `src\Gameplay\Building\BaseBuilding.cpp` | see **S7** (stack overflow) |
| `src\Assets\ModelImporter.cpp` | **S3** confirmed by direct read: `:52` unvalidated face index; `:146-148` `f >> count` can fail leaving `count` indeterminate and a negative count converts to a huge `size_t` in `resize` |
| `src\Editor\EditorApp.cpp` `:5430-5485` (asset packaging) | bounds-safe (resize-then-memcpy of equal sizes) |

Determinism re-verified on the current tree: no `rand()`, `srand()`,
`std::random_device`, `std::mt19937`, `time()` or `GetTickCount()` anywhere in
`src\**\*.cpp` (AUDIT_v22.md §5 "no rand in src" still holds).

# AG3D v22 review - round r02 (round 18 PERF / round 2 security / round 3+)

**Method.** Read of `Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`
(46 626 / 49 059 / 51 731 lines) - the engine sections were read line by line
(dump1 head: tests, `LPPE.cpp`, `OpenWorldProject.cpp`, serializers, `docs\*`,
`WorldPartition.h`, shader headers; then the `src\` + `src\Editor\` regions of
all three dumps), followed by targeted re-reads of the live tree for every
finding below. Line numbers are from the working tree as of this round and were
verified by reading the file, not by grep output alone.

**Deliverables of this round**
- tests -> `AG3dC++\v22r_r02_tests.cpp` (new file, self-contained `main()`)
- report -> this file
- no source file was modified

**Reproduced result** (`cl /std:c++20 /EHsc /W3`, `/O2` and `/Od`):

```
v22r_r02: 33 checks, 0 FAIL, 10 DEFECT
```

---

## 0. Verified-already-fixed / verified-clean (do not re-open)

| Item | Evidence (current tree) |
|---|---|
| `whiteTexture` double-free at shutdown (v21 `0xC0000374`) | `EditorApp.cpp:1187` declaration, `:3428` plain assignment, `:2066` nulling - `textureCache` is the single owner |
| `sandParticleVertexMapped` upload overflow | `EditorApp.cpp:13203-13206` clamps to `kMaxSandParticleVertices`; the emitter caps at `:8973`, `:9099`, `:9120`; the `opaqueVertexCount > vertexCount` draw is guarded at `:13224` |
| `UploadLines` capacity | `EditorApp.cpp:4769-4771` rejects `lines.size() > lineCapacity` |
| `Reader`/`BinaryReader` deserializers | `SceneSerializer.cpp:120-146` (`Has()`), `ProjectSerializer.cpp:52-60` (`Take`), plus the v2 range validation at `:479-502` - all bounds-checked |
| `QualityPresets` name/bounds handling | `QualityPresets.cpp:109-121` (`SanitizeName`), `:270`, `:411` - no overflow, NaN-safe clamps |
| Editor AGPAK mesh/texture unpacking | `EditorApp.cpp:5628-5648`, `:5684-5700` - stride/size/pixel-format validated before `memcpy` |
| simulation-level `rand()`/`time()` | none in `src\` (only editor-side `steady_clock`/QPC timing) |
| `frameIndex` writes in the per-frame CB paths | guarded at `:8319`, `:9561`, `:9694`, `:12235`, `:13203` (see S5 for the one unguarded read) |

---

## 1. Round 18 - PERF (`src\` + editor)

### P1 - `src\Editor\EditorApp.cpp:11996-12034` (every entity, every frame)
`MakeWorldMatrix` is built for **every** entity (`:11997`) *before* the mesh
check at `:11999`, then `XMMatrixInverse` (`:12002`) and an 8-corner world AABB
(`:12010-12030`) run for every entity that has a mesh. `worldBoundsValid` is
cleared at `:11998` on entry, so it can never act as a cross-frame cache.
Static props/trees/LOD meshes (the common case in `AG3D_DEMO_CITY`) pay the full
cost every frame although their transform never changes.
**Fix:** move the `!entity.mesh || indexCount == 0` test above the matrix build;
only clear `worldBoundsValid` when position/rotation/scale/parent actually
changes; skip the inverse + 8-corner pass while it is `true`. Inherited from
round 17 (P1) and AUDIT_v22.md 4.1 - still open.

### P2 - `src\Editor\EditorApp.cpp:12049-12051` (per frame)
`LoadTexture(grassTexturePath, 512)` is called from `Render3D` every frame.
`LoadTexture` (`:4450-4471`) rebuilds the cache key
(`path + "#" + std::to_string(maxDimension)`) and hashes the string each call.
**Fix:** resolve once in `EnsureAssetLibrary` and cache `Texture2D*`. Inherited
from round 17 (P2) - still open.

### P3 - `src\Editor\EditorApp.cpp:8342-8351` (per frame)
The foliage-collider collection loop keeps scanning the whole entity list after
the 64-slot cap is reached, because the guard is a `continue`, not a `break`.
The collection also runs unconditionally: `UpdateFoliagePhysics(frameIndex)` at
`:11990` executes every frame even when no entity has a mesh and no foliage is
present.
**Fix:** `break` at `:8344`; early-out of `UpdateFoliagePhysics` when
`foliagePhysicsMapped[frameIndex] == nullptr` or the scene has no foliage
colliders. Inherited from round 17 (P3) - still open.

### P4 - `src\AI\v22\TrafficVehicle.cpp:1084-1098` (per vehicle per tick)
`std::pow(state.speed / max(...), 4.0f)`, `std::pow(desiredGap / gap, 2.0f)` and
three `sqrt` calls inside the car-following update. Integral `pow` is an order
of magnitude more expensive than the equivalent multiplications.
**Fix:** `x*x*x*x` and `d*d`. Inherited from round 17 (P4) - still open.

### P5 - `src\World\Pathfinding\v22\GridNav.cpp:154-210` (per query)
`AStarSearch` allocates `gScore`, `parent`, `closed` (3 x `cellCount`) plus a
`priority_queue` per call; with the documented default 256x256 grid that is
~3 x 65 536 entries plus heap churn per `FindPath` on a cache miss.
**Fix:** keep the scratch buffers as members and clear them instead of
reallocating. Inherited from round 17 (P5) - still open.

### P6 - `src\Editor\EditorApp.cpp:11734-11757` (per frame, per ReHuman entity)
The full ReHuman animation pose is computed every frame and then thrown away
(`(void)pose` at `:11755`) - the call exists only to tick hair/cloth physics.
Eleven `rehumanAnimInput` fields are also rewritten per entity per frame
(`:11737-11748`) although they are constant idle inputs.
**Fix:** cache the idle input, gate `Update()` behind a "preview visible" flag.
Inherited from round 17 (P7) / AUDIT_v22.md 4.7 - still open.

### P7 - `src\Editor\EditorApp.cpp:5461-5473` + `:5641-5648` (per load)
The AGPAK writer copies every model's vertex/index arrays into byte vectors and
`memcpy`s them; the reader then copies the byte vector into a typed vector and
`memcpy`s again into `GpuMesh` - two full copies of every model's geometry on
each save/load.
**Fix:** encode/decode directly between `MeshVertex`/`uint32_t` and the entry
`data` (or share one buffer). Load-time only, LOW.

### P8 - `src\Editor\EditorApp.cpp:660-726` (per model load)
The OBJ importer builds a `std::istringstream`, a `std::vector<std::string>` of
tokens and an `unordered_map<std::string, uint32_t>` whose key is `snprintf`-ed
(`:715-716`) - one string allocation + hash per face corner. For the 1M-triangle
OBJ that `ModelHierarchy_tests.cpp` generates this dominates load time.
**Fix:** parse in place with a manual splitter and a packed 64-bit
`vi/ti/ni` key. Load-time only, LOW-MED.

### P9 - `src\World\Map\InteractiveWorldMap.cpp:6-17` (per operation)
`AddIcon` is an O(n) linear duplicate scan, `RemoveIcon`/`FindIcon` are O(n) and
`SaveMap` is O(n^2) bytes. Fine for the current icon counts; becomes the cost
centre when a city generator starts publishing icons per building.
**Fix:** an `unordered_map<string, size_t>` index if icon counts grow.

### P10 - `src\Editor\EditorApp.cpp:12039-12045` (per frame after a failure) - NEW
The terrain height texture is re-uploaded whenever `terrain.revision` changes.
If `UpdateHeightTexture()` fails, `heightRevisionValid` stays `false`, so the
full height texture is rebuilt and re-uploaded **every frame** with no back-off.
**Fix:** record the attempted revision (or a retry counter) so a transient
failure costs one upload, not one per frame.

---

## 2. Round 2 - security

### S1 - `src\Assets\ModelImporter.cpp:46-62` - unchecked OBJ face indices (HIGH, open)
`mesh.indices.push_back(vi[i] - 1)` has no `0 < idx <= vertexCount` validation:
an index of `0` wraps to `0xFFFFFFFF`, any index past the vertex array is stored
as-is, and the locally parsed `verts` are never used to build vertex positions,
so every consumer that indexes by these indices reads out of bounds. Two more
defects in the same branch: `sscanf("%d %d %d")` silently drops the 4th corner of
a quad face (wrong geometry, no error) and cannot parse the `f v/vt/vn` form at
all (whole face dropped - silent data loss on any Blender-exported OBJ).
Reachable from `ReHumanMesh.cpp:31-32` (`ImportModel`) and from every test that
round-trips an exported OBJ.
**Fix:** reject the file (or clamp) when `vi[i] <= 0 || vi[i] > verts.size()`;
tokenise the corner with `strtol` like `EditorApp.cpp:674-696` does; support
polygons by fan-triangulating. Reproduced by the new suite (see S-T1).

### S2 - `src\Assets\ModelImporter.cpp:140-160` - `.agmat` count/stream validation (MED, open)
`LoadAGMAT` reads `int count` with `f >> count` and immediately does
`resize((size_t)count)`: a negative count becomes a ~18 EB allocation request
(`std::length_error`/`bad_alloc` escaping a `bool` loader), a failed read leaves
`count` indeterminate, and none of the per-field reads is checked - a truncated
`.agmat` loads as a "valid" context of default materials. `SaveAGMAT` (`:125-138`)
writes names/paths newline-delimited with no quoting, so a path containing a
space or newline silently corrupts the sidecar.
**Fix:** validate the count against the remaining file size, check `f.good()`
after every read, and quote/escape the string fields. Reproduced (S-T2).

### S3 - `src\World\Map\InteractiveWorldMap.cpp:63-109` - map loader trust (HIGH, open)
`LoadMap` reads `count` straight from the file and does `m_icons.resize(count)`
(`:89`) with no bound - a 12-byte hostile file throws
`std::length_error`/`bad_alloc` out of a `bool`-returning loader. `labelLen`
(`:92-93`) has **no** sanity cap (only `idLen` is capped at `:98`), the
per-iteration `labelLen` is uninitialised when the read fails, most reads are
never checked, and `:109` returns `true` for a truncated file. `SaveMap:81`
returns `true` without checking the stream. The `std::string id` raw-object
serialization from earlier rounds is fixed (`:75-77` length-prefixed), but the
bounds work was never finished.
Reachability: `InteractiveWorldMap` is linked into the legacy `hybrid_engine`
target and `v22r_f04_tests` (`CMakeLists.txt:186-190`, `:213`, `:397`) - **not**
into `ag3d_editor`, so this is a library/tool-chain exposure rather than a
shipped-editor one. Reproduced (S-T3, S-T4).

### S4 - `src\Gameplay\Building\BaseBuilding.cpp:95-200` - stack overrun + untruncated load (HIGH, open)
`BaseSaveData::pieceData` is `array<uint32_t,4>[128]` (16 bytes/piece) while the
packer writes five words plus a 30-byte name into the same slot
(`:106-129`): `&packed[5]` is already past the end of the array and the name
field pushes the write ~140 bytes into the stack struct - every `SaveBase` on a
base with at least one piece overflows it (round q02 reproduced
`STATUS_STACK_BUFFER_OVERRUN`, `0xC0000409`). In the same file: `pieceCount` is
assigned before the array is clamped to 128 (`:95` vs `:98-99`), `LoadBase`
iterates a file-supplied `pieceCount` with no bound check (`:157`), a truncated
file is accepted (`:157`), and a round trip moves every piece to the origin
(`:180`). Reproduced (S-T5, S-T6).

### S5 - `src\Editor\EditorApp.cpp:100` vs `src\Editor\Main\EditorMain.cpp:125` - NEW
`kFrameCount = 2` (EditorApp.cpp:100) and `kBackBufferCount = 2`
(EditorMain.cpp:125) are two independent constants in two different translation
units with nothing tying them together, and `EditorApp.cpp:13160` indexes
`sandParticleVertexMapped[frameIndex]` **before** the `frameIndex < kFrameCount`
guard at `:13203`. Today the values agree, so the access is in range; the day
someone changes one of them the other becomes an out-of-bounds pointer read with
no diagnostic.
**Fix:** move `kFrameCount`/`kBackBufferCount` into one shared header (or add a
`static_assert` in a TU that sees both) and hoist the bounds check above
`:13160`.

### S6 - inherited P0 list (docs\AUDIT_v22.md addendum F-01..F-18)
Unchanged and **not** reachable from `ag3d_editor` (nothing in the editor links
the script VM / LZ4 / CD-key code): script-VM unchecked `pc`/native index,
`LZ4_decompress_fast` without a source bound, unsized `formatf`, plaintext HTTP
CD-key registration, unsigned `.sco`. Triage order F-01 -> F-02 -> F-03 ->
F-04 -> F-07 stands. `ModelImporter` F-04/F-05 are re-stated above with current
line numbers (S1/S2) because they are still unfixed.

---

## 3. Round 3+ - correctness, determinism, contracts

### C1 - `src\Physics\Vehicles\VehicleHandling.cpp:9-24` (stub SHARED library)
`static const float dt = 0.016f` (`:11`) is a hard-coded ~4 % period error
against the engine fixed step (`1.0f/60.0f`), `turnRadius` is added to an angle
(`:16`, unit confusion) and `m_turnAngle` is never wrapped, and the function
writes to `std::cout` (`:23`) from inside a **SHARED library**
(`CMakeLists.txt:32-36`) - a library must never write to the process stdout.
**Fix:** take `dt` as a parameter, wrap the angle, drop the `cout`, or delete
the stub. Inherited (round q02 C4) - still open.

### C2 - placeholder modules compiled into SHARED libraries (NEW)
`Suspension.cpp` (14 lines), `Buoyancy.cpp` (5 lines), `WaterHeight.cpp`,
`WaterQuads.cpp`, `VehicleDamage.cpp` are stubs that print or return a
placeholder, and nothing links `PhysicsVehicles`/`PhysicsWater`
(`CMakeLists.txt:32-50`; the editor links neither). They ship a capability the
code does not have and add four DLLs to the build.
**Fix:** delete, or move behind an explicit demo target like `hybrid_engine.cpp`
should be. Same class as round q02 S1.

### C3 - `src\Core\ProjectSerializer\ProjectSerializer.cpp:393-411` (NEW, LOW)
`AppendSection`/`AppendTypedSection` compute the section offset as a `uint32_t`
cast of `archive.payload.size()` and `payload.resize(offset + size)` with no
overflow check, while `LoadArchive` is bounded by the file size - a >4 GiB
archive would silently wrap. `SaveArchive` also never checks `f.good()` before
returning `true` (`:438`), so a full disk reports success.
**Fix:** reject when `payload.size() + size > UINT32_MAX`; check the stream
before returning.

### C4 - `docs\REVIEW_v22_r01.md` is 0 bytes (NEW, process)
The r01 review document exists but is empty, so this round has no r01 baseline
to inherit from; the numbering of the r-series should be kept contiguous.
**Fix:** either write r01 or start the next round from r02 explicitly.

### C5 - `src\Gameplay\Weapons\v22\WeaponTuningV22.cpp:230-312` (NEW, latent)
The `(data, size)` readers ignore `size` as soon as `FindValue` has located the
key: `ReadText` (`:240-248`) scans `value[length]` for a `\0`/`\n` with no
`data + size` bound, and `ReadFloat`/`ReadInt` (`:260`, `:274`) hand the pointer
to `strtof`/`strtol`, which also read until a terminator. The API is therefore
only safe when the caller passes a NUL-terminated buffer - every current caller
does (`v22h_weapons_tests.cpp:1198`, `v22r_c23_tests.cpp:278`, `v22r_d10_tests.cpp:269`
all pass `std::string`), so this is latent rather than live, but the signature
promises a sized buffer it does not honour. Reviewed, not reproduced (a reproducer
would have to read out of bounds by construction).
**Fix:** clamp every scan to `data + size` (or assert a terminator in the two
`Deserialize*` entry points).

### C6 - `src\Gameplay\Weapons\v22\WeaponTuningV22.cpp:778-781` (NEW, reproducible)
`DeserializeWeaponDef` accepts any buffer that merely starts with the magic
header and returns a default-filled `WeaponArchetypeDef` - a truncated or
partially-written `.weapon` file is indistinguishable from a valid one. The
current suite even pins that behaviour (`v22h_weapons_tests.cpp:1220`: "header
only: defaults"). Reproduced by `TestWeaponDefHeaderOnly`.
**Fix:** require the mandatory keys (at least `id` and `name`) and return false
when they are missing, or add an explicit "defaults applied" out-flag so callers
can warn.

---

## 4. Tests added this round

`AG3dC++\v22r_r02_tests.cpp` - new, self-contained `main()`, deterministic,
renderer-free (no D3D12, no Win32), no `rand()`/`time()`.

Build + run (`F:\AG3D\AG3dC++`, MSVC vcvars64):

```bat
cl /nologo /std:c++20 /EHsc /W3 /O2 /I src /I src\Core\Math ^
   /I vendor\tinygltf /I vendor\nlohmann ^
   v22r_r02_tests.cpp ^
   src\Assets\ModelImporter.cpp ^
   src\World\Map\InteractiveWorldMap.cpp ^
   src\Core\ProjectSerializer\ProjectSerializer.cpp ^
   src\Gameplay\Building\BaseBuilding.cpp ^
   src\Gameplay\Weapons\v22\WeaponTuningV22.cpp ^
   vendor\tinygltf\tiny_gltf.cpp ^
   /Fe:F:\WinTemp\v22r_r02_tests.exe
F:\WinTemp\v22r_r02_tests.exe
```

Coverage (33 checks, 10 DEFECT, 0 FAIL):

| Test | Pins |
|---|---|
| `TestObjFaceIndexValidation` | S1: out-of-range face indices accepted (**DEFECT**) |
| `TestObjQuadAndSlashFaces` | S1: quad faces mis-triangulated, `v/vt/vn` faces dropped (**DEFECT**) |
| `TestAgmatCountValidation` | S2: hostile/truncated `.agmat` (**DEFECT**) |
| `TestWorldMapUnboundedCount` | S3: unbounded `count` throws (**DEFECT**); unbounded `labelLen` (**DEFECT**) |
| `TestWorldMapTruncated` | S3: truncated map returns `true` (**DEFECT**) |
| `TestWorldMapRoundTrip` | PASS: length-prefixed `id` round-trip, duplicate-id rejection, 5 preset types |
| `TestProjectSerializerArchive` | PASS: v2 section table, corrupt range rejected, unknown version rejected, legacy v1 loadable |
| `TestBaseBuildingTruncated` | S4: truncated `.agbase` loads (**DEFECT**) |
| `TestBaseBuildingPieceSlotCapacity` | S4: 4-word slot vs the pack format (**DEFECT**) |
| `TestWeaponDefHeaderOnly` | C6: header-only weapon def accepted as valid (**DEFECT**) + def round-trip |

The ten DEFECTs are S1 x2 (index validation, quad/slash faces), S2 x2, S3 x3,
S4 x2, C6 x1 - each flips to a plain pass once its fix lands.
`Result: 33 checks, 0 FAIL, 10 DEFECT`, exit code 0.

---

## 5. Priority order for the next round

1. **S4** (`BaseBuilding.cpp` pack format + `pieceCount` bounds) - reproducible
   stack overrun, ~20 lines.
2. **S1** (`ModelImporter.cpp` OBJ face validation + polygon/slash forms) -
   silently wrong geometry for every Blender-exported model.
3. **S3** (`InteractiveWorldMap.cpp` `count`/`labelLen` caps + stream checks) -
   16-byte hostile file, reuse the `SceneSerializer` bounds pattern.
4. **S2** (`.agmat` count + stream state).
5. **S5** (shared `kFrameCount`/`kBackBufferCount` + hoisted guard at `:13160`).
6. **P1/P10** (`EditorApp.cpp` world-bounds cache, height-texture failure
   back-off) - the two remaining per-frame CPU costs.
7. **P2/P3/P4/P5/P6** - inherited round-17 perf items, cheapest first (P3 is a
   one-word `continue` -> `break`).

---

## 6. Rounds performed this session (short summary)

| Round | Scope | Outcome |
|---|---|---|
| dump pass | `dump1.txt` (46 626), `dump2.txt` (49 059), `dump3.txt` (51 731) | engine sections read; stock Dear ImGui (`imgui*.{h,cpp}`, `imstb_*`, `imgui_internal.h`) treated as third-party and only skimmed for engine-side edits |
| 18 (PERF) | `src\` + `src\Editor\`, one file per step | 10 findings: P1-P6 inherited-and-still-open, P7-P10 new (double mesh copy on AGPAK load, OBJ tokeniser cost, icon O(n) lookups, height-texture retry storm) |
| 2 (security) | asset loaders, serializers, frame-index coupling | S1-S4 reproduced (OBJ face indices, `.agmat`, `.map`, `.agbase`), S5 new (uncoupled `kFrameCount`/`kBackBufferCount`), S6 inherited P0 list restated |
| 3+ (correctness) | physics stubs, loader contracts, process | C1-C6, of which C2/C3/C5/C6 new; C4 flags the empty `REVIEW_v22_r01.md` |

Nothing was fixed in code: the two deliverables are `v22r_r02_tests.cpp`
(33 checks / 10 DEFECT / 0 FAIL, exit 0) and this report.



# AG3D v22 Security Audit — Round 12 (fresh-eyes pass)

**Scope**: `F:\AG3D\AG3dC++\src` (all modules), `F:\AG3D\AG3dC++\ENGINE_DOCS.md`, `CMakeLists.txt`, `tools\`, `docs\`.  
**Build assumption**: RELEASE (`__ASSERT = 0`, `__FINAL`/`DISABLE_TRAPS` configs).  
**Trust model**: Network peer = untrusted. `.sco`/.agsc` scripts, glTF/OBJ assets, `.agproj` files = semi-trusted (ship with game; mod/UGC pipelines can supply). Local files trusted for install integrity only.  
**Output**: This document only (`F:\AG3D\AG3dC++\docs\REVIEW_v22_l01.md`).

---

## Ranked Findings (release build)

| # | Sev | Area | Finding | Where |
|---|-----|------|---------|-------|
| R-01 | CRITICAL | Script VM | Native dispatch + PC unchecked: OOB opcode read + arbitrary native fn-pointer call from forged `.sco` | `thread.cpp:1002,1011,1097,1155,1324,1333,1435,1599`; `program.h:69-75,158` |
| R-02 | HIGH | Network / LZ4 | Player-card stat blob: no size validation before decompress; `LZ4_decompress_fast` with no source bound; parse loop reads unvalidated | `PlayerCardDataParserHelper.cpp:71-107,405,410-433` |
| R-03 | HIGH | Format strings | Format-string-as-data across script/audio/AI/network code (untrusted strings reach `formatf(dst, src)` with no size and no `"%s"`) | `commands_datafile.cpp:1189,1310,1390,1499`; `NetworkVoiceSession.cpp:75`; `scriptaudioentity.cpp:6489,6498,6664,6673`; `ambientaudioentity.cpp:4621,4643`; `MovieClipText.cpp:230`; `VehicleDebugInfo.cpp:170,414,416,438,440,463,465`; `commands_network.cpp:357-360` |
| R-04 | HIGH | Asset loader | GLB/glTF: uncaught `json::parse`, unchecked `bufferViews[...]` indices, unbounded `reserve(count)`, unvalidated componentType/offsets | `tiny_gltf.cpp:73,248-326` |
| R-05 | HIGH | Asset loader | OBJ importer: unchecked face indices (negative/huge wrap); AGMAT loader `resize((size_t)count)` from untrusted int | `ModelImporter.cpp:52,147-148` |
| R-06 | MEDIUM-HIGH | Path traversal / fixed buffer | UGC/cloud paths: `..` never filtered; `formatf` into 64-byte `m_szCloudPath`; server-controlled `m_szLocalPath` used to build local paths | `UserContentManager.cpp:2705-2734,3888,3567,2899-2903`; `CloudManager.cpp:1308,1329` (`CloudManager.h:325-326`); `SocialClubFeed.cpp:746` |
| R-07 | MEDIUM | Transport security | Plaintext HTTP for auth/registration/telemetry endpoints | `HttpUpload.cpp:1013,1015,2503,2506`; `savegame_queued_operations.cpp:5400` |
| R-08 | MEDIUM | JSON parser | `RsonReader::ValidateJson` recursion has no depth cap → stack exhaustion on hostile UGC/cloud JSON | `rson.cpp:2105-2500`; called from `commands_datafile.cpp:1253,1290,1445,1479` |
| R-09 | MEDIUM | Bitbuffer | `numBytes << 3` int overflow; `CanReadBits` accepts negative bit counts | `bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759`; `bitbuffer.h:445-450` |
| R-10 | MEDIUM | Release-semantics | Bare `AssertVerify(x);` as a guard — silently continues on failure in release (e.g. chat message parse) | `NetworkTextChat.cpp:390` (+ class audit) |
| R-11 | MEDIUM | RNG | Time-seeded PRNG / `rand()` for network-visible values (predictable) | `NetworkTelemetry.cpp:2448,6024,6109,6130`; `NetworkObjectMgr.cpp:286`; `NetworkPlayerMgr.cpp:671` |
| R-12 | MEDIUM | Anti-tamper | CRC32/Jenkins-style hashes for DLL/asset allow-lists and verification; hardcoded HMAC salts — all forgeable/extractable | `ragesechashutility.h:14-24`; `dllnamecheckplugin.cpp:221`; `NetworkAssetVerifier.cpp` (all CRC checks); `livep2pkeys.cpp` (all `sm_P2pKeySalt*`) |
| R-13 | MEDIUM | Script authenticity | `.sco`/.agsc` are unsigned; combined with R-01, running untrusted script = RCE. Signing/verification missing | script load path (`script.cpp`/`program.cpp`), `NetworkAssetVerifier.cpp` |
| R-14 | MEDIUM | LZ4 (cache) | `netCatalogCache` uses same `LZ4_decompress_fast` without source bound; `psoSize` from cache (encrypted with embedded AES key → not a trust boundary) | `Catalog.cpp:2297-2300,2554` |
| R-15 | LOW | Settings | `std::stoi/stof` uncaught in `.agproj` parsing → unhandled exception/crash on malformed file; raw POD `memcpy` of `EngineSettings` (padding/UB) | `EngineSettings.cpp:246-291`; `ProjectSerializer.cpp:589-610` |
| R-16 | LOW | Hygiene | Debug-only vsprintf into 256-byte stack buffer + double-format (`VehicleDebugInfo.cpp`), `commands_network.cpp` unbounded `vsprintf` (currently constant formats only) | `VehicleDebugInfo.cpp:414,438,463`; `commands_network.cpp:357-373` |
| R-17 | LOW | Determinism | Wall-clock seeds for replicated-visible sampling; `atMap` hash-order dependence; quantized floats otherwise deterministic | `NetworkTelemetry.cpp` (above), `NetworkPlayerMgr.cpp:671` |
| R-18 | INFO | Defense-in-depth gaps | `.sco` encryption is obfuscation (key in binary, `aes.h`); chat/feed XML from cloud accepted without signature; CSPRNG not used for nonces | `aes.h`, `SocialClubFeed.cpp` (cloud XML), `livep2pkeys.cpp` |

---

## AG3D-Specific Findings (from `src/` audit)

### A-01: EngineSettings deserialization throws on malformed INI
**File**: `F:\AG3D\AG3dC++\src\Core\EngineSettings\EngineSettings.h` lines 246-291 (`LoadEngineSettings`)  
**Issue**: `std::stoi`/`std::stof` called without try/catch. A corrupted or hand-edited `.ini` throws `std::invalid_argument`/`std::out_of_range` unwinding out of config-load → process terminate. No range validation: negative/zero `cascade_count`, `fps`, `shadows.max_distance`, NaN `dof_fstop` flow straight into renderer.  
**Fix**: Wrap entire parse in try/catch → fall back to defaults + log; validate ranges per key (min/max tables).

### A-02: ProjectSerializer raw POD memcpy of EngineSettings
**File**: `F:\AG3D\AG3dC++\src\Core\ProjectSerializer\ProjectSerializer.cpp` lines 589-610  
**Issue**: `SerializeEngineSettingsPayload` / `DeserializeEngineSettingsPayload` are `std::memcpy` of the `EngineSettings` POD struct. This embeds compiler padding into the file format, is not endian/word-size stable, and silently tolerates struct layout drift between builds (stale `.agproj` is "valid" but garbage). Bounds of section data are checked (good), semantic sanity is not.  
**Fix**: Serialize field-by-field with explicit types/versioning (like `SceneSerializer.cpp` does: capped sizes, `isfinite`, strict `Remaining()`).

### A-03: SceneSerializer hard-coded caps but no per-field semantic validation
**File**: `F:\AG3D\AG3dC++\src\Core\SceneSerializer.cpp` lines 14-27  
**Issue**: `kMaxEntities=100000`, `kMaxBuildings=200000`, `kMaxBuildingImpacts=1000000` — large caps are good DoS mitigation, but deserialization trusts float values (positions, scales, rotations) without `isfinite` checks on every field. Line 52-53 `F32` returns `std::isfinite(value)`, but earlier reads (line 196-254) only check `terrain.resolution` consistency, not that `terrain.width/depth/heightScale` are finite.  
**Fix**: Apply `isfinite` to every float read (already done for most via `F32` wrapper — verify all paths use it).

### A-04: WorldPartition streaming thread shutdown race
**File**: `F:\AG3D\AG3dC++\src\WorldPartition.cpp` lines 2957-2968  
**Issue**: Destructor sets `m_streamingRunning = false`, notifies CV, joins thread. But `QueueStreamingRequest` checks `m_streamingRunning.load()` after taking the lock (line 3111), so a request enqueued between flag store and CV notify could be processed after thread exit. Also `LoadAssetAsync` captures `request` by reference (line 3233) but `request` is moved from queue — valid, but the lambda captures `request.loadAsset` by reference which is a `std::function`; if the loader throws, `onFailed` callback uses moved-from `request` fields.  
**Fix**: Use a mutex-protected shutdown flag checked before enqueue; capture `loadAsset` by value.

### A-05: FoliageSystem uses `rand()` / non-deterministic RNG
**File**: `F:\AG3D\AG3dC++\FoliageSystem.cpp` lines 654, 688, 725  
**Issue**: `random<double>()`, `randomDouble()`, `randomUniform()` — undefined functions (likely macros to `rand()`/`std::rand`). This violates the engine deterministic contract (`ENGINE_DOCS.md:143-149`: "Never call rand() or time-based functions in simulation code"). Also used in editor UI path, but could leak into simulation if foliage placement is synced.  
**Fix**: Replace with `ag3d::DeterministicRng` from `Core/Math/AGMath.h`.

### A-06: LPPE voxel quantization throws on extreme coordinates
**File**: `F:\AG3D\AG3dC++\LPPE.cpp` lines 860-868 (`Quantize`)  
**Issue**: Uses `long double` division and `std::floor`, then casts to `int64_t`. If `value/step` exceeds `int64_t` range, throws `std::out_of_range`. This is correct defensive behavior, but the exception escapes `Simplify` → `BuildLargeMeshLOD` → `LPPEBuilder::BuildFromModelHierarchy` without being documented in the API. Callers must catch.  
**Fix**: Document exception in `LPPE.h`; consider returning `std::expected`/error code instead of throwing for a C++20 engine.

### A-07: ActiveRagdoll energy pump (known, documented)
**File**: `F:\AG3D\AG3dC++\src\Physics\Ragdoll\ActiveRagdoll.cpp` (audit S1 in `AUDIT_v22.md`)  
**Issue**: Solver folded bone velocity into positional corrections; `Step()` derives velocity from position change (amplified by 1/dt per iteration). Explosion moves from frame 2 to ~frame 25; remaining ground/cone/distance instability still fails `ragdoll_tests`.  
**Status**: Partially fixed in v22; remaining instability is physics redesign, out of scope.

### A-08: DeterministicRng duplicated in four headers
**Files**: 
- `Core/Math/AGMath.h:872-907`
- `AI/AIMath.h:142-166`
- `Environment/Atmosphere/AtmosphereMath.h:236-256`
- `Gameplay/Weapons/GameplayMath.h:181-205`  
**Issue**: All implement xorshift32 but with different method sets (`NextRange`/`NextInt` only in AGMath; `NextSignedFloat` only in AI/Gameplay). "The provided DeterministicRng" is ambiguous; future divergence breaks cross-module determinism. PCG's `BuildingGenerator.cpp:100-127` uses its own `Rng` class with different zero-seed mapping (`0x9e3779b9u` vs AGMath's `0x6D2B79F5u`).  
**Fix**: Consolidate to one definition in `AGMath.h` with union of helpers and `using` aliases in domain headers.

### A-09: ApproxEqual defined but unused
**File**: `F:\AG3D\AG3dC++\src\Core\Math\AGMath.h:73`  
**Issue**: `ApproxEqual()` defined per `ENGINE_DOCS.md:148` guideline #4, but zero call sites in `src/`. Direct float comparisons in simulation-side code include `PlayerController.cpp:321` (`input.moveForward != 0.0f`) and `ActiveRagdoll.cpp:71` (`m_tuning.gravity == 0.0f`). These are input/tuning gates rather than computed-result comparisons, but guideline #4 is not being followed.  
**Fix**: Adopt `ApproxEqual` for computed float predicates or narrow guideline to exempt input/config gates.

### A-10: VehicleHandling hard-coded dt
**File**: `F:\AG3D\AG3dC++\src\Physics\Vehicles\VehicleHandling.cpp:11`  
**Issue**: Uses `dt = 0.016f` ("60 FPS") instead of `1.0f/60.0f` (0.016666...), a ~4% period error if used as simulation step.  
**Fix**: Replace with shared fixed step (`ENGINE_DOCS.md:149`).

### A-11: Shader model contract violation in website
**File**: `F:\AG3D\AG3dC++\Website\index.html:200`  
**Issue**: Advertises "Shader Model 6.0+" but all compiles use `vs_5_0`/`ps_5_0` (`EditorApp.cpp:2540-2601`, `tools/validate_shaders.py:27-79`, `tools/v21_verify.cmd:67-89`). Contradicts 5.0 contract and actual `fxc` targets.  
**Fix**: Update website text to SM5.0.

### A-12: ReHuman budget hard-coded to 16.667 ms (60 FPS)
**File**: `F:\AG3D\AG3dC++\src\Characters\ReHuman\ReHumanLod.h:31`  
**Issue**: Hard-codes `16.667 ms` budget and `ReHumanPanel.cpp:382,385` labels results "60 fps budget" — inconsistent with the 33.3 ms Series S target (over-restrictive, not a breach of the budget itself).  
**Fix**: Parameterize ReHuman budget per platform.

### A-13: Editor per-frame allocations / hitches
**File**: `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp` (audit §4 in `AUDIT_v22.md`)  
**Issues**:
1. Line 11844-11882: Every frame, for every entity, rebuilds `world` matrix, `inverseWorld`, conservative AABB from 8 transformed corners — even for static entities.
2. Line 11897: `LoadTexture((assetRoot / "Textures" / "grass.bmp").string(), 512)` allocates `fs::path` + `std::string` + key string every frame.
3. Lines 13445-13446, 12784-12785, 13509-13510: Three heap allocations per frame for scratch containers (`std::vector` reserve).
4. Line 13008-13055: Up to ~15k `MeshVertex` push_backs + ~735 KB `memcpy`/frame for particles; `std::sort` of up to 512 dust particles recomputes squared distance in comparator.
5. Line 12822-12828: `UploadBuildingLod()` called inside render loop on LOD change — procedural mesh generation + D3D12 `CreateCommittedResource` mid-frame.
6. Line 7614-7638: Camera-grid crossing rebuilds ~129x129 sand LOD patch with 5 `SampleTerrainHeight` calls/vertex (~83k samples) + new GPU buffers in one frame.
7. Line 11582-11605: ReHuman `Update()` for every character every frame with result discarded.
8. Line 1684-1689 (`EditorMain.cpp`): `std::getenv("AG3D_QUIT_AFTER")` and `std::atol` every frame.
**Fix**: Dirty-flag static entities; cache texture handles; hoist scratch vectors to reusable members; pre-warm LODs; amortize sand LOD across frames; gate ReHuman update; cache env var at startup.

### A-14: CityRoadGridGenerator O(n^2) generation-time hitches
**File**: `F:\AG3D\AG3dC++\src\PCG\CityRoadGridGenerator.cpp:1200-1217, 155-168, 180-190`  
**Issue**: Restart-after-erase collinear cleanup, `IsSimplePolygon()` edge-pair intersection, `ContainsPointOrBoundary()` called per candidate. For 4096-point boundaries this is ~16M edge tests.  
**Fix**: Use sweep-line / spatial index.

### A-15: Foliage collider loop continues after limit
**File**: `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:8190-8199`  
**Issue**: Loop continues scanning all entities after `count >= kMaxFoliageColliders` (line 8191 uses `continue`); should `break`. Minor.

### A-16: Unchecked frame-index / particle-count writes (defensive)
**File**: `F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp:12081-12082, 13053-13055`  
**Issue**: `memcpy(frameCBMapped[frameIndex], ...)` no `frameIndex >= kFrameCount` guard (other sites at 8167, 9409, 9542 have it). Sand particle vertex `memcpy` relies on particle caps rather than explicit `vertexCount <= kMaxSandParticleVertices` check against buffer created at 8591-8592.  
**Fix**: Add same guards for safety.

### A-17: vsprintf truncation handling
**File**: `F:\AG3D\AG3dC++\src\Editor\Main\EditorMain.cpp:1406-1409`  
**Issue**: `_snprintf_s(..., _TRUNCATE)` returns `-1` on truncation and the result is added to `written`; with 4096-byte buffer and `written < sizeof(buffer)-400` guard no OOB occurs today, but use non-truncating return convention or recompute `written` explicitly.

---

## Verified NOT Findings (checked, release semantics included)

| Area | Why it is safe |
|------|----------------|
| `netArrayManager::GetArrayHandler` | `handlerType` bounds-checked in release (`netarraymgr.cpp:677-679,858,939,1520`; condition evaluated, not just asserted). |
| `CScriptedGameEvent` `m_SizeOfData` | Guard `0 < x && x <= 432` (`MAX_SCRIPTED_EVENT_DATA_SIZE = 54*sizeof(scrValue)`, `EventNetwork.h:33`) evaluated in release (`NetworkEventTypes.cpp:10095,10107,10170,10194`); `SIZEOF_DATA` is compile-time constant. Not remotely triggerable as written. |
| `commands_netshopping.cpp:516-518` | `formatf(dst, sizeof(dst), ...)` is size-bounded. |
| `RsonWriter` depth cap | 32 enforced in release (`rson.cpp:132,162,201` — `else m_Error = true` branch runs). Only reader (`JsonValidator`) lacks cap (R-08). |
| `SceneSerializer.cpp` | Good reference pattern: size caps, `std::isfinite` checks, `Remaining()` strictness. Use as template for `ProjectSerializer` (A-02). |
| `LoadArchive` (`ProjectSerializer.cpp:445-510`) | Bounds-checked (count vs file size, section table vs payload, `entry.offset/size` vs payload). Payload size capped by actual file size. Not the hole; A-02 is about content, not bounds. |
| `NetworkTextChat` chat message | `SerUns(...,32)` sizes are fixed; no remote overflow found in copy paths using `SerStr`/`SerArray` with fixed bounds. |

---

## Triage / Remediation Order

**P0 (ship-blockers, remote memory safety):**
1. R-01 — script VM bounds (pc + native index). Small, mechanical, highest payoff.
2. R-02 — LZ4/zlib input bounds in player-card path (+ R-14 same pattern).
3. R-04 — GLB/glTF parse hardening (try/catch + index/size validation).
4. R-03 — mechanical replacement of every unsized `formatf(dst, src)` with sized `formatf(dst, sizeof dst, "%s", src)`; delete unsized overload.
5. R-07 — HTTPS everywhere; drop plaintext endpoints.

**P1 (exploit-adjacent / robustness):**
6. R-08 — add depth cap to `JsonValidator`.
7. R-06 — path sanitizer for UGC/cloud paths + size-bounded copies.
8. R-05 — OBJ/AGMAT bounds checks.
9. R-10 — eliminate bare `AssertVerify` statements (grep `\bAssertVerify\(` not followed by `if`).
10. R-12/R-13 — start signing work (even a single ed25519 detached signature for `.sco` closes worst case).

**P2 (hardening/hygiene):** R-09 (int64 bit math + fuzz `datBitBuffer`), R-11 (CSPRNG), R-15, R-16.

**P3 (AG3D-specific):**
- A-01/A-02 — Settings serialization (wrap parse, field-by-field serialize).
- A-04 — WorldPartition shutdown race.
- A-05 — FoliageSystem `rand()` → `DeterministicRng`.
- A-08 — Consolidate `DeterministicRng` (4 duplicates + PCG's `Rng`).
- A-09 — Adopt `ApproxEqual` or narrow guideline.
- A-10 — VehicleHandling dt = 1/60.
- A-11 — Website SM6.0+ → SM5.0.
- A-12 — Parameterize ReHuman budget.
- A-13 — Editor per-frame allocations (top 8 hotspots).
- A-14 — CityRoadGridGenerator O(n^2) → sweep-line.
- A-16 — Frame-index / particle-count guards.

---

## Suggested Verification for Fixes

- Unit: fuzz `datBitBuffer` (LLVM libFuzzer target, harness = `ReadBits/CopyBits/SkipBits` with random `numBits`), fuzz `JsonValidator` with deep nesting, fuzz GLB loader with truncated/mutated accessors, fuzz `CScriptedGameEvent::Handle` with random `m_SizeOfData`.
- Integration: send a `MsgPlayerCardSync` with (a) `inbufferSize < 3`, (b) `uncompressedBufferSize = 0xFFFF` with short input, (c) valid header + trailing garbage; assert clean rejection each time.
- Script VM: load a `.sco` whose first instruction is `OP_NATIVE` with `imm = 0xFFFF`; assert the thread faults with `THREAD_SCRIPT_ERROR` instead of calling through an OOB pointer.
- ASan/UBSan build of the asset import path; fuzz OBJ/AGMAT.

---

## Scope and Limitations

- The 257 KB `NetworkSession.cpp` and the full `Commands_*` surface were not line-audited; sampling found the issues above, not proof of absence.
- Release-build semantics assumed throughout (RELEASE/`__FINAL`). Debug behavior differs by design (asserts fire).
- Several network flows depend on server behavior outside this repo (Social Club services); where the server is the trust root, findings are marked accordingly.
- `.dll`/plugin loading and the Windows-service side (gamesforwindowslive-derived components) were not disassembled — source-level audit only.
- Findings may shift by a line or two against the exact shipping binaries; all cited paths/lines were read from the current working tree on 2026-12-10.
- No dynamic testing was performed; every finding is a static-analysis result with a concrete, arguable exploit narrative except where labeled "latent"/"hardening".

---

## 10-Line Summary

1. The worst defect is in the script VM: the bytecode interpreter never bounds-checks `pc`, and `OP_NATIVE` indexes the native-function table with an unvalidated 16-bit immediate — a forged `.sco` yields an out-of-bounds function-pointer call (RCE-class), invisible in release builds because every guard is `DEV_ONLY`/`Assert` (thread.cpp:1002,1011,1155).
2. The network parser for player-card stat blobs decompresses attacker data with `LZ4_decompress_fast` and no source-size bound, after reading the header before checking it — remote heap OOB (PlayerCardDataParserHelper.cpp:71-107,405).
3. Untrusted strings (UGC names, gamer tags, script strings, owner names) are used as printf format strings throughout script/audio/AI/network code — classic format-string writes (R-03).
4. The GLB loader is one bad JSON away from a crash or OOB: uncaught parse exceptions, unvalidated bufferView/accessor indices, and unbounded `reserve()` on attacker-controlled counts (R-04).
5. The OBJ/AGMAT importer wraps/wraps-too indices and resizes vectors from unvalidated file integers (R-05).
6. UGC/cloud file paths are concatenated without `..` filtering and into fixed 64-byte buffers (R-06); several production endpoints still speak plain HTTP, including the CD-key registration endpoint (R-07).
7. The JSON validator used on UGC data has no recursion limit — stack-exhaustion DoS (R-08).
8. Integrity checks are CRC32 and Jenkins-style hashes; scripts and assets are unsigned — anti-tamper detects corruption, never tampering (R-12, R-13, R-18).
9. Release builds strip every assert: verified that `AssertVerify`/`gnetAssertf`/`TrapGE` are logged-or-ignored in release, so all "this can't happen" assumptions in netcode and the VM are void; bare `AssertVerify` statements must be eradicated (R-10).
10. Fix order: R-01, R-02, R-03, R-04, R-07 (P0) → R-05/R-06/R-08/R-09/R-10/R-12/R-13 (P1); add fuzzers for the VM, bit buffer, JSON and asset loaders to keep them from regressing.

---

## AG3D-Specific Addendum

The AG3D engine core (`src/`) is largely memory-safe by construction (modern C++20, RAII, `std::vector`, `std::unique_ptr`, `std::optional`). The critical findings above are in the network/script/asset-loader layers (outside `src/` but part of the shipped product). Within `src/`, the main risks are:

- **Deserialization brittleness** (A-01, A-02): malformed INI/.agproj crashes the process; raw POD `memcpy` is not forward-compatible.
- **Determinism contract gaps** (A-08, A-09): four `DeterministicRng` copies + PCG's private `Rng`; `ApproxEqual` unused.
- **Editor performance cliffs** (A-13): per-frame allocations, mid-frame GPU resource creation, O(n^2) PCG — risk of missing the 33.3 ms budget on Series S.
- **Shutdown race** (A-04): streaming thread flag checked after lock acquisition.

These are correctness/performance issues, not remote exploits, but they affect the engine ability to meet its documented contracts (determinism, 33.3 ms budget, v1/v2 archive compatibility).

---

*End of report.*

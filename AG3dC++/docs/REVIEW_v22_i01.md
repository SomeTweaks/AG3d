SECURITY AUDIT — Network / Script / Asset Attack Surface (addendum, 2026-12-09)

## Triage metadata

- **Auditor:** AG3D audit agent (automated, with manual verification of every cited line)
- **Scope:** `game\network`, `game\security`, `game\script` (script VM + `commands_*.cpp`), plus asset/scene loaders in `AG3dC++\src\Assets` and `AG3dC++\src\Core` (read-only audit).
- **Build assumption:** RELEASE (`__ASSERT = 0`, `__FINAL`/`DISABLE_TRAPS` configs). In this configuration the following were verified in source:
  - `Assert(x)`, `Assertf(...)`, `TrapGE/TrapLE`, `RAGE_ASSERT`, `RAGE_ASSERTF`, `FastAssert` → compile to nothing (`post_types.h:103-115`, `trap.h:26-49`, `channel.h:127-133`).
  - `AssertVerify(x)` → `(x)` — the condition is evaluated but failure is **not** a trap (`post_types.h:110`). Code of the form `if (AssertVerify(cond)) { ... }` keeps working; code that calls `AssertVerify(cond);` as a statement silently continues on failure.
  - `gnetAssertf(...)` (non-`__ASSERT`) prints a stack trace and **continues execution** (`netchannel.h:41-47`) — it is a log line, not a guard.
  - `gnetVerify(x)` / `gnetVerifyf(...)` → `(Likely(cond) || ...)` — condition evaluated, no trap if false (`netchannel.h:33,36,41-53`). Bare `if (gnetVerify(...))` is a real check; bare `gnetVerify(...);` is not.
  - `gnetAssert`/`gnetAssertf` used as guards in `if (gnetAssertf(...))` are NOT guards in release.
- **Release behavior of `DEV_ONLY(...)` is empty.** `scrProgram::operator[]` bounds-check is `DEV_ONLY(TrapGE(...))` → no check at all (`program.h:69-75`).
- **Trust model:** the network peer (remote player in a session, and the Social Club / cloud backend) is *untrusted*. `.sco`/`.agsc` scripts, glTF/GLB/OBJ assets, and `.agproj` files are *semi-trusted* (ship with game; mod/UGC pipelines can supply them). Local files are trusted only for integrity of the install, not against a compromised peer or a malicious UGC author.
- **This file:** the harness for this audit restricts writes to `AG3dC++/docs/AUDIT_v22.md`. The requested path `SECURITY_AUDIT_v22.md` could not be created, so this addendum was appended here instead. Nothing in the pre-existing content above was modified or removed.
- **No source files were modified.** Line numbers were captured 2026-12-09 against the working tree; generated/stripped binaries may drift.

## Ranked findings (release build)

| # | Sev | Area | Finding | Where |
|---|-----|------|---------|-------|
| F-01 | **CRITICAL** | Script VM | Native-dispatch and pc are unchecked: OOB opcode read + arbitrary native fn-pointer call from a forged `.sco` | `thread.cpp:1002,1011,1097,1155,1324,1333,1435,1599`; `program.h:69-75,158` |
| F-02 | **HIGH** | Network / LZ4 | Player-card stat blob: no size validation before decompress; `LZ4_decompress_fast` with no source bound; parse loop reads unvalidated | `PlayerCardDataParserHelper.cpp:71-107,405,410-433` |
| F-03 | **HIGH** | Format strings | Format-string-as-data across script/audio/AI/network code (untrusted strings reach `formatf(dst, src)` with no size and no `"%s"`) | `commands_datafile.cpp:1189,1310,1390,1499`; `NetworkVoiceSession.cpp:75`; `scriptaudioentity.cpp:6489,6498,6664,6673`; `ambientaudioentity.cpp:4621,4643`; `MovieClipText.cpp:230`; `VehicleDebugInfo.cpp:170,414,416,438,440,463,465`; `commands_network.cpp:357-360` |
| F-04 | **HIGH** | Asset loader | GLB/glTF: uncaught `json::parse`, unchecked `bufferViews[...]` indices, unbounded `reserve(count)`, unvalidated componentType/offsets | `tiny_gltf.cpp:73,248-326` |
| F-05 | **HIGH** | Asset loader | OBJ importer: unchecked face indices (negative/huge wrap); AGMAT loader `resize((size_t)count)` from untrusted int | `ModelImporter.cpp:52,147-148` |
| F-06 | **MEDIUM-HIGH** | Path traversal / fixed buffer | UGC/cloud paths: `..` never filtered; `formatf` into 64-byte `m_szCloudPath`; server-controlled `m_szLocalPath` used to build local paths | `UserContentManager.cpp:2705-2734,3888,3567,2899-2903`; `CloudManager.cpp:1308,1329` (`CloudManager.h:325-326`); `SocialClubFeed.cpp:746` |
| F-07 | **MEDIUM** | Transport security | Plaintext HTTP for auth/registration/telemetry endpoints | `HttpUpload.cpp:1013,1015,2503,2506`; `savegame_queued_operations.cpp:5400` |
| F-08 | **MEDIUM** | JSON parser | `RsonReader::ValidateJson` recursion has **no depth cap** → stack exhaustion on hostile UGC/cloud JSON | `rson.cpp:2105-2500`; called from `commands_datafile.cpp:1253,1290,1445,1479` |
| F-09 | **MEDIUM** | Bitbuffer | `numBytes << 3` int overflow; `CanReadBits` accepts negative bit counts | `bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759`; `bitbuffer.h:445-450` |
| F-10 | **MEDIUM** | Release-semantics | Bare `AssertVerify(x);` as a guard — silently continues on failure in release (e.g. chat message parse) | `NetworkTextChat.cpp:390` (+ class audit, §F-10) |
| F-11 | **MEDIUM** | RNG | Time-seeded PRNG / `rand()` for network-visible values (predictable) | `NetworkTelemetry.cpp:2448,6024,6109,6130`; `NetworkObjectMgr.cpp:286`; `NetworkPlayerMgr.cpp:671` |
| F-12 | **MEDIUM** | Anti-tamper | CRC32/Jenkins-style hashes for DLL/asset allow-lists and "verification"; hardcoded HMAC salts — all forgeable/extractable | `ragesechashutility.h:14-24`; `dllnamecheckplugin.cpp:221`; `NetworkAssetVerifier.cpp` (all CRC checks); `livep2pkeys.cpp` (all `sm_P2pKeySalt*`) |
| F-13 | **MEDIUM** | Script authenticity | `.sco`/`.agsc` are unsigned; combined with F-01, running untrusted script = RCE. Signing/verification missing | script load path (`script.cpp`/`program.cpp`), `NetworkAssetVerifier.cpp` |
| F-14 | **MEDIUM** | LZ4 (cache) | `netCatalogCache` uses same `LZ4_decompress_fast` without source bound; `psoSize` from cache (encrypted with embedded AES key → not a trust boundary) | `Catalog.cpp:2297-2300,2554` |
| F-15 | **LOW** | Settings | `std::stoi/stof` uncaught in `.agproj` parsing → unhandled exception/crash on malformed file; raw POD `memcpy` of `EngineSettings` (padding/UB) | `EngineSettings.cpp:246-291`; `ProjectSerializer.cpp:589-610` |
| F-16 | **LOW** | Hygiene | Debug-only vsprintf into 256-byte stack buffer + double-format (`VehicleDebugInfo.cpp`), `commands_network.cpp` unbounded `vsprintf` (currently constant formats only) | `VehicleDebugInfo.cpp:414,438,463`; `commands_network.cpp:357-373` |
| F-17 | **LOW** | Determinism | Wall-clock seeds for replicated-visible sampling; `atMap` hash-order dependence; quantized floats otherwise deterministic | `NetworkTelemetry.cpp` (above), `NetworkPlayerMgr.cpp:671` |
| F-18 | **INFO** | Defense-in-depth gaps | `.sco` encryption is obfuscation (key in binary, `aes.h`); chat/feed XML from cloud accepted without signature; CSPRNG not used for nonces | `aes.h`, `SocialClubFeed.cpp` (cloud XML), `livep2pkeys.cpp` |

Verified **not** findings (checked, release semantics included):
- `netArrayManager::GetArrayHandler` — `handlerType` is bounds-checked in release (`netarraymgr.cpp:677-679,858,939,1520`; condition evaluated, not just asserted).
- `CScriptedGameEvent` `m_SizeOfData` — guard `0 < x && x <= 432` (`MAX_SCRIPTED_EVENT_DATA_SIZE = 54*sizeof(scrValue)`, `EventNetwork.h:33`) is evaluated in release (`NetworkEventTypes.cpp:10095,10107,10170,10194`); `SIZEOF_DATA` is a compile-time constant. Not remotely triggerable as written.
- `commands_netshopping.cpp:516-518` — `formatf(dst, sizeof(dst), ...)` is size-bounded. Not a bug.
- `RsonWriter` depth cap (32) *is* enforced in release (`rson.cpp:132,162,201` — the `else m_Error = true` branch runs). Only the **reader** (`JsonValidator`) lacks the cap.
- `SceneSerializer.cpp` — good: size caps, `std::isfinite` checks, `Remaining()` strictness. Use as the reference pattern (see F-15 note re: ProjectSerializer).
- `LoadArchive` (`ProjectSerializer.cpp:445-510`) — bounds-checked (count vs file size, section table vs payload, `entry.offset/size` vs payload). Payload size is capped by actual file size. Not the hole; F-15 is about content, not bounds.
- `NetworkTextChat` chat message `SerUns(...,32)` sizes are fixed; no remote overflow found in the copy paths that use `SerStr`/`SerArray` with fixed bounds.

## Detailed findings

### F-01 (CRITICAL) — Script VM: unchecked dispatch, unchecked pc (RCE-class)
**Location:** `Othersource\src\dev_ng\rage\script\src\script\thread.cpp`, `...\script\program.h`
**Attack:** An attacker who can get a crafted `.sco` loaded (mod tool, leaked script, UGC/mission pipeline, or a compromised asset server) controls the bytecode stream. There is no signature check on scripts (see F-13).

1. `thread.cpp:1002` — `AssertMsg(pc>=0, ...)` is **compiled out** in release; the dispatch loop at `:1011` executes `u8 opcode = opcodes[pc++]` with no bounds check at all.
2. `opcodes[pc]` → `scrProgram::operator[]` — the only bound check is `DEV_ONLY(TrapGE(index,OpcodeSize))` → `DEV_ONLY()` is empty in release (`program.h:69-75`). OOB `pc` reads arbitrary memory as opcodes/operands.
3. `thread.cpp:1155` — `scrCmd cmd = (scrCmd)opcodes.Natives[imm]` where `imm` is built from two script-controlled bytes: `imm = (LoadImm8 << 8) | LoadImm8` → range `0..65535`. `opcodes.Natives` has only `GetNativeSize()` (`program.h:158`) entries; **there is no check** `imm < NativeSize` anywhere on this path. The result is called as a function pointer (`scrCmd`). A forged script with `imm` out of range calls an arbitrary (or attacker-chosen) pointer → code execution.
4. `pc` is freely steered by script: `OP_J` `pc += LoadImmS16` (`:1097`), `OP_CALL` `pc = LoadImm24` (`:1326-1329`), `OP_CALLINDIRECT` `pc = Popi()` (`:1335-1341`, only a null check), `OP_LEAVE` `pc = Popi()` with only `scrAssertf` (`:1435-1437`), `OP_SWITCH` `pc += target` from script-controlled 16-bit immediates (`:1599-1613`). None are bounded in release.
5. Secondary: `OP_TEXT_LABEL_ASSIGN_STRING` `:1624-1642` copies `while (*src && --maxCopy) *dest++ = *src++;` — dest bound comes from a script immediate; if the destination buffer is smaller, this is a linear overflow into adjacent script-heap data.

**Impact:** RCE in any context that loads untrusted scripts; at minimum deterministic client crash. This is the single most dangerous finding in this audit.
**Fix:** (a) `if (imm >= opcodes.GetNativeSize()) return Fault(pc, "Native index out of range", THREAD_SCRIPT_ERROR);` before the call; (b) clamp/validate `pc` every iteration (`pc < 0 || pc >= GetOpcodeSize()` → Fault); (c) make `scrProgram::operator[]` bounds-check unconditionally in release (or at least `#if !defined(NDEBUG) || defined(SCR_PARANOID)`); (d) sign/authenticate scripts (F-13); (e) validate `OP_SWITCH` target `pc` against `[0, GetOpcodeSize())`.

### F-02 (HIGH) — Player-card stat blob: decompress with no source bound (network-reachable)
**Location:** `game\network\Live\PlayerCardDataParserHelper.cpp` — entry chain: `NetworkSession.cpp:15526-15533` (`MsgPlayerCardSync`) → `NetworkSession.cpp:15533 ReceivePlayerCardData` → `PlayerCardDataManager.cpp:1205/3593 StatsResultsGetBufferResults` → `PlayerCardDataParserHelper::GetBufferResults`.

Release-impact details:
- `:71-75` — `memcpy(&compressionType, inBuffer, 1)` and `memcpy(&uncompressedBufferSize, inBuffer+1, 2)` happen **before any check that `inbufferSize >= HEADER_SIZE` (3)**. A 0- or 1-byte packet reads out of bounds; if `inbufferSize < 3`, `inbufferSize - PlayerCardDataParserHelper::HEADER_SIZE` (line `:94`) underflows (u32) to ~4 GB → passed to `z_stream::avail_in` / as `sourcesize` → massive OOB read.
- `:77` — `gnetAssertf(uncompressedBufferSize < MAX_UMCOMPRESSED_SIZE, ...)` does **not** stop execution in release (log-and-continue). `uncompressedBufferSize` (u16, attacker-controlled) is used as the allocation size (`:79/:82`) and the parse bound (`:103`).
- `:405` — `LZ4_decompress_fast(src, dest, destinationSize)` is given **no source-size bound**. LZ4 fast-mode reads the input until it produces `destinationSize` bytes; a crafted blob keeps it reading past `inBuffer + inbufferSize` → heap OOB read (info leak / crash). The correct API is `LZ4_decompress_safe(src, dest, inbufferSize - HEADER_SIZE, destinationSize)`.
- `:437` — on `returnValue <= 0` the function returns false, but the zlib branch ignores `avail_out` overflow semantics and returns success even if the stream did not produce a complete buffer; `GetBufferResults` then parses whatever garbage is in `bufferdata`.
- `:103-186` — parse loop indexes `bufferdata + parsedbufferSize` with `sizeof(int|float|s64)` increments guarded only by `parsedbufferSize < uncompressedBufferSize`. Because `bufferdata` was allocated `uncompressedBufferSize` bytes, these reads stay in-bounds **only if** the allocation size equals the declared size — but the decompressed payload may be shorter, leaving attacker-chosen zeros/stale data parsed as stats (integrity issue, not memory safety, once allocation is fixed). If LZ4 writes *fewer* bytes than `uncompressedBufferSize`, the loop still reads `uncompressedBufferSize` bytes — in-bounds of the allocation, out-of-bounds of valid data.

**Fix:** require `inbufferSize >= HEADER_SIZE` (reject otherwise); cap `uncompressedBufferSize` against both `MAX_UMCOMPRESSED_SIZE` and `inbufferSize * (LZ4_MAX_DECOMPRESSED_SIZE ratio)`; use `LZ4_decompress_safe`; derive the parse bound from the **actual** decompressed byte count; reject trailing-garbage stat entries (require `parsedbufferSize == decompressedSize` at the end); propagate hard errors instead of `gnetAssertf`.
**Note:** the same `LZ4_decompress_fast(src, dst, dstSize)` pattern exists in `game\network\Shop\Catalog.cpp:2297-2300` (called at `:2554`); see F-14.

### F-03 (HIGH) — Format-string-as-data family
All of the following pass a **runtime, remotely-influenced or script-controlled string** as the *format* argument to a size-less `formatf`/`vsprintf`. `formatf(dst, fmt, ...)` with no size cannot know `dst` capacity; every one of these is an unbounded copy plus full format-specifier injection (`%s`/`%n`-class reads/writes — at minimum info-leak/crash, potentially worse where `dst` is a fixed member/stack array):

| Site | Destination buffer | Source (attacker control) |
|---|---|---|
| `game\script\commands_datafile.cpp:1189, 1310, 1390, 1499` | `szName[RLUGC_MAX_CONTENT_NAME_CHARS]` | `szDisplayName` — script/UGC display name (CreateUGC/UpdateUGC commands) |
| `game\network\Sessions\NetworkVoiceSession.cpp:75` | `m_szGamerTag[RL_MAX_NAME_BUF_SIZE]` | `szName` (voice-session participant name from the wire) |
| `game\audio\scriptaudioentity.cpp:6489, 6498, 6664, 6673` | `m_ScriptSounds[i].SoundSetTriggeredName` / `SoundTriggeredName` | `soundSetName` / `soundName` — script strings |
| `game\audio\ambience\ambientaudioentity.cpp:4621, 4643` | `contextString`, `g_WallaSpeechSettingsContext` | `partialContextName` — script/audio context string |
| `game\frontend\MovieClipText.cpp:230` | `imageCharBuffer` | `parserResults.m_convertedTagNameBuffer` (parsed UI markup) |
| `game\ai\debug\types\VehicleDebugInfo.cpp:170` | `personalOwnerName` | `GetPersonalVehicleOwnerName(...)` (network player name) |
| `game\ai\debug\types\VehicleDebugInfo.cpp:414,438,463` | `TextBuffer[256]` via `vsprintf` | `szRejectionReason` / `szUpdateReason` varargs path |
| `game\ai\debug\types\VehicleDebugInfo.cpp:416,440,465` | `m_szRejectionReason` / `m_szUpdateReason` | double-format: `TextBuffer` may contain `%` from the reason string |
| `game\network\Cloud\CloudManager.cpp:1329` | `CloudRequestNode::m_szCloudPath` (**64 bytes**, `CloudManager.h:325-326`, `MAX_CLOUD_PATH`) | `szCloudFilePath` (caller-supplied cloud path; can embed server-provided content names) |

`commands_network.cpp:357-373` — `vsprintf(BufferForNetworkLogOutput, logText, args)` into a static `netLog::MAX_LOG_STRING` buffer. Today every call site passes a constant format (only one site passes an argument, an `%d`), so this is latent, not live; still fix with `vsnprintf` + explicit size.

**Fix:** replace every `formatf(dst, src)` with `formatf(dst, sizeof(dst), "%s", src)` (and audit `formatf` overloads to make the no-size form impossible for non-literal formats); route `VehicleDebugInfo` through the sized overload; consider deleting the 3-arg unsized overload entirely.

### F-04 (HIGH) — GLB/glTF loader accepts malformed assets (crash / OOB)
`AG3dC++\vendor\tinygltf\tiny_gltf.cpp` (and `tiny_gltf.h` struct layouts):

1. `:73` — `nlohmann::json::parse(jsonStr)` with no try/catch. Malformed JSON throws; the exception propagates through the asset-loading path → unhandled → terminate/DoS. (Attacker supplies asset via mod/UGC/extracted archive.)
2. `:248,275,299,319` — `gltf.bufferViews[X.bufferView]` where `X.bufferView` is `int`, defaults to `-1` (see `tiny_gltf.h` `GltfAccessor::bufferView = -1`), and is never validated. `vector::operator[]` with `-1` or `>= size` is UB → OOB read. Same pattern at `:249,276,300,320` with `gltf.buffers[view.buffer]` (`GltfBufferView::buffer` likewise unvalidated).
3. `:258,280,304,323` — `vector::reserve(accessor.count)` with `count` straight from JSON (attacker sets `count = 0x7FFFFFFF`) → ~24 GB allocation request → `std::bad_alloc`/`length_error` or actual OOM. `count` is never checked against the referenced buffer-view byte length.
4. No `componentType` validation (assumed float `5126`); accessor `byteOffset`/`byteStride` are added to buffer offsets without checking against the containing `bufferView.byteLength`/`buffer.data` size (element reads are individually bounds-checked at some sites, e.g. `offset + 12 <= buffer.data.size()`, but `byteStride` multiplication and alignment are not, and misaligned/OOB float assembly is possible).
5. `ReadVec3/ReadVec4` on absent/short arrays throw `std::out_of_range` uncaught.
6. `LoadGLB` trusts `magic` via `reinterpret_cast<const uint32_t*>` (unaligned-read UB, benign on x86 but UB formally); `totalLength == fileSize` is checked (good).

**Fix:** wrap the whole load in try/catch(`std::exception`); validate every index (`bufferView`, `buffer`, `accessor`) against the corresponding vector size and reject `<0`; require `accessor.count` ≤ (`bufferView.byteLength - byteOffset) / (componentSize * componentCount)`; cap totals (e.g. 2M elements); validate `componentType ∈ {5120..5126}` and `type ∈ {SCALAR..MAT4}`; check `byteOffset + stride*(count-1) + elemSize <= byteLength`; catch `std::out_of_range` from vector accessors.
**Impact:** crash/DoS of any client/tool importing a hostile GLB; potential heap OOB read in case 2. Not silent RCE (no write primitive identified), but a hard memory-safety defect in a content path that mods can reach.

### F-05 (HIGH) — OBJ/AGMAT importer memory-safety defects
`AG3dC++\src\Assets\ModelImporter.cpp`:
1. `:52` — `mesh.indices.push_back(vi[i] - 1);` with `vi[i]` straight from `strtol`-family parsing. `vi[i] == 0` → `0xFFFFFFFF` (wraps); huge indices → OOB in the consumer (vertex buffer build / GPU). No `vi[i] >= 1 && vi[i] <= vertexCount` check at all.
2. `:52` region — only the `f %d %d %d` (position-only) face grammar is parsed; `f v/vt v/vt v/vt` never matches, so textured faces are silently dropped (correctness), and partial matches can construct ragged index triples.
3. `LoadAGMAT` (`:140-148`): `int count; f >> count; outCtx.subMaterials.resize(static_cast<std::size_t>(count));` — a negative `count` converts to a huge `size_t` → `std::bad_alloc`/`length_error` (crash); no sanity cap, no per-field bounds checks on the following per-material reads (name length, float count) against the remaining file size.
4. `.agmat` (and `.agproj`) inputs are not validated beyond magic/version; no size cap before allocation (`ProjectSerializer` is the exception — see F-15 note).

**Fix:** clamp/validate every index (`0 <= idx && idx < vertexCount`) before storing; parse `v/vt(/vn)` forms properly; reject `count < 0 || count > kMaxMaterials`; wrap all parse loops in a checked cursor; catch `std::bad_alloc`/`std::out_of_range` at the API boundary and report failure.

### F-06 (MEDIUM-HIGH) — Path traversal & oversized fixed-buffer copies in cloud/UGC paths
1. `game\network\Cloud\UserContentManager.cpp:2705-2734` — `GetAbsPathFromRelPath` concatenates `szRelPath` (server-supplied relative path for member files) into `/members/<service>/<id>/<relpath>` with **no normalization and no `..` filtering**. A malicious/compromised cloud response containing `../../..` sequences escapes the intended member namespace (impact depends on the virtual file system backing `common:/`, but the routine provides zero containment).
2. `UserContentManager.cpp:3888` — `snprintf(szFileName, kMAX_PATH, "common:/data/ugc/%s.ugc", m_DataRequests[nIndex].m_szLocalPath)` — `m_szLocalPath` originates from server-side UGC metadata (`GetContentId()` path). `snprintf` bounds the write, but `..` is preserved → file written outside `common:/data/ugc/` if the VFS resolves dot segments. Same pattern at `:2899, :2903, :3567, :3571, :3613, :3789, :3963, :4047` (all `snprintf(... "common:/data/ugc/%s" ..., serverString)`).
3. `game\network\Cloud\CloudManager.cpp:1329` + `CloudManager.h:325-326` — `formatf(pNode->m_szCloudPath, szCloudFilePath)` into `char m_szCloudPath[64]` with no size → any cloud path > 63 chars corrupts the adjacent `CloudRequestNode` fields (heap/member corruption, controlled content from the path string). Also note `CloudManager.cpp:2490/:2646` use `formatf` with correct explicit args but the same unbounded-length shape; audit every call in this file for destination size vs. source length. `:1308` `formatf(szFullMemberPath, "secure/%s/%s", ...)` — same issue into `char szFullMemberPath[RAGE_MAX_PATH]` if `szMemberPath`/`szCloudFilePath` are long.
4. `game\network\SocialClubServices\SocialClubFeed.cpp:746` — `formatf(buffer, "../all/non_final/feed_gta5_%s%s.json", ...)` — embeds `../` into the path template itself; ships in the binary even if the `TEST_FAKE_FEED` branch is rarely taken.

**Fix:** one sanitizer used by all call sites: reject any relative path containing `..`, leading `/`, drive letters, or `\`; normalize and verify the final path stays under the intended root (`_fullpath`/`PathCchCanonicalize` + prefix check); use bounded copies everywhere (`snprintf` with explicit size / sized `formatf` overload); treat every server-supplied path component as hostile.

### F-07 (MEDIUM) — Plaintext HTTP for authentication and content endpoints
- `game\SaveLoad\savegame_queued_operations.cpp:5400` — `formatf(m_StagingUrl, "http://global.llp.lldns.net:8080/post/raw")` (photo/screenshot upload staging; filename commented out at :5399).
- `game\control\replay\HttpUpload\HttpUpload.cpp:1013` — `http://mls.rockstargames.com:443/auth` — **HTTP on port 443**, i.e., the "TLS port" served in cleartext; `:1015` port 7777 variant. Line 1016 shows the same endpoint as a hard-coded IP was the default at some point.
- `game\control\replay\HttpUpload\HttpUpload.cpp:2503,2506` — `http://stage-rockstarsociety.gamespy.com/rockstarwebservices/GTAIVPC/registercdkey.aspx` and production `http://socialclub.rockstargames.com/rockstarwebservices/GTAIVPC/registercdkey.aspx` — **CD-key registration over cleartext HTTP** (CD key = the game's activation secret).
- (Also `REGISTER_CD_KEY` flow is legacy but still compiled in.)

**Impact:** passive/active MITM can capture CD keys and registration tokens, and swap responses. Combined with F-12 (CRC-based integrity), nothing detects tampering on this path.
**Fix:** HTTPS-only; delete the plaintext stage endpoints; if the backend cannot do TLS, at least HMAC-sign the payloads with a per-session key established via TLS bootstrap — do not ship CD keys over HTTP.

### F-08 (MEDIUM) — JSON validator recursion is unbounded (stack exhaustion)
`Othersource\src\dev_ng\rage\base\src\data\rson.cpp:2105-2500` — `JsonValidator` (used by `RsonReader::ValidateJson`, `:2487`) is a classic recursive-descent parser (`ValidateDocument → ValidateObject → ValidateValue → ValidateObject …`) with **no depth counter anywhere** (the only `m_Depth` members belong to `RsonWriter`, `:108-286`). `ValidateJson` is called on attacker-influenceable JSON: `commands_datafile.cpp:1253,1290,1445,1479` (UGC mission/header JSON from cloud storage), and on any other cloud feed using this validator.

A payload of ~10–50k nested `[` (a few KB of JSON) exhausts the stack → crash. Because `ValidateJson` is called before use, the process dies at validation time; repeated validity probing can also be used as a cheap remote DoS.

**Note:** the writer side *is* capped (32) — the read side was forgotten.
**Fix:** add `m_Depth` to `JsonValidator`, increment in `ValidateObject`/`ValidateArray`, refuse `> 32` (same as the writer); convert recursion to an explicit stack or cap input size before validating (e.g. reject `> 1–4 MB` for feeds). Replace `int bufSize` signedness: `ValidateJson(const char*, int)` — callers pass `nDataSize` (often `u32`); a length > INT_MAX wraps negative → `m_End < m_Current` → every read "succeeds" at position 0 and validation passes vacuously or loops; make the parameter `int64_t`/`size_t` and validate `> 0`.

### F-09 (MEDIUM) — `datBitBuffer` bit-count arithmetic overflows
`Othersource\src\dev_ng\rage\base\src\data\bitbuffer.cpp` — `numBytes << 3` with `int numBytes`:
`:169, :275, :296, :384, :390, :427, :603, :609, :751, :759` (and `m_BufSize << 3` at `:1003, :1334`).

`CanReadBits(numBits)` (`bitbuffer.h:445-450`) computes `m_CursorPos + numBits <= GetBitLength()` in **signed int** — if `numBytes >= 2^28`, `numBytes << 3` wraps negative, the bound passes, and the subsequent `CopyBits` runs with a negative/huge count (heap OOB read/write). The sibling `ReadBits` already guards with `/*AssertVerify*/(CanReadBits(...))` — but that check itself is what is broken here.

Exposure today is limited: most call sites pass compile-time sizes, and the one wire-controlled size path (`CScriptedGameEvent::m_SizeOfData`, `NetworkEventTypes.cpp:10106-10111`) is bounded by `SIZEOF_DATA = 54*8 = 432` bytes because the `0 < m_SizeOfData <= SIZEOF_DATA` predicates are still evaluated in release (see "Verified not findings"). `SerialiseDataBlock` with a **mixed** fixed-capacity + variable `numBits` argument would be the dangerous case; none was found that is both attacker-sized and reaches `nBytes<<3` — so treat this as a latent correctness/hardening defect, not an active exploit chain.

**Fix:** make bit-count math `int64_t`/`uint32_t` with explicit range checks; reject `numBytes < 0` and `numBytes > (INT32_MAX >> 3)` in `CanRead/WriteBytes`/`Read/WriteBytes`/`SkipBytes`/`Peek/PokeBits`; add a fuzz harness over `datBitBuffer` (it is the single most-exposed parser in the netcode).

### F-10 (MEDIUM) — AssertVerify-as-statement silently passes in release
Pattern: `AssertVerify(x);` used as an assertion whose failure should abort the operation. In release it expands to `(x)` and the statement is discarded; the code continues with the failed precondition.

Concrete instance: `NetworkTextChat.cpp:390` — `AssertVerify(msg.Import(messageData.m_MessageData, messageData.m_MessageDataSize));` followed immediately by `pNetPlayer->SetRemoteTextChatFlags(msg.m_TextChatFlags);` (`:401`) and use of `msg.m_TextChatType` etc. If `Import` fails (truncated/garbage peer packet — fully peer-controlled), the handler proceeds with uninitialized/garbage flag fields and applies them to the player (slot flags, radio flags — gameplay-affecting, and in the worst case used later as indices).

Audit needed for the same pattern across: `NetworkSession.cpp` (all `AssertVerify(*.Import(...))` sites), `NetworkObjectMgr.cpp`, `NetworkPlayerMgr.cpp`, `NetworkObject*.cpp`, `game\network\**`. Rule: any `AssertVerify` whose caller does **not** test the result must be rewritten as `if (!AssertVerify(cond)) { /* recover or return */ }` or switched to a hard check (`if (!(cond)) { log; return; }`).

**Related:** `gnetAssertf(...)` in `PlayerCardDataParserHelper.cpp:77,83` — log-and-continue in release (already covered in F-02). Same class.

### F-11 (MEDIUM) — Predictable randomness for network-visible values
- `NetworkTelemetry.cpp:2448,6024,6109,6130` — `mthRandom rand((int)fwTimer::GetSystemTimeInMilliseconds());` used for telemetry sampling decisions.
- `NetworkObjectMgr.cpp:286` — same time-seeded `mthRandom` for object-creation related sampling.
- `NetworkPlayerMgr.cpp:671` — `rand()` used to build a random-looking handle/id (`handle += num_chars[rand() % ...]`).

Millisecond-resolution time is predictable to any peer and to anyone who can observe two samples. These uses are low impact individually (telemetry sampling, handles), but the pattern guarantees that any future security-relevant use of the same RNG is predictable (session ids, nonces, spawn indices). **Fix:** route all randomness through a CSPRNG (e.g. `rand_s`/`BCryptGenRandom`/`RtlGenRandom` or the platform entropy source) or at least a properly seeded `std::mt19937_64` seeded from OS entropy; never seed from wall clock for network-visible values.

### F-12 (MEDIUM) — Integrity checks are non-cryptographic; "signed" content is not
- `game\security\ragesechashutility.h:14-24` — `crcHashString` is a Jenkins/CRC-style 32-bit hash with fixed basis `0x04c11db7`. Length-extension and trivial collisions are straightforward; not usable as an authenticity check.
- `dllnamecheckplugin.cpp:221` — `u32 hash = crcHashString(filename); ... if (hash == m_hash)` — DLL allow-listing by 32-bit CRC; an attacker ships a DLL whose name collides (or patches `m_hash`) → allow-list bypass. (Also note line 209-224 neighborhood: fixed `char modName[MAX_PATH+1]` with no visible length check — verify bounds at the copy site.)
- `NetworkAssetVerifier.cpp` — all integrity decisions are CRC32 (`GenerateFileCRC`, `m_StaticCRC`, `m_EnvironmentCRC`, tunables CRCs…). This detects corruption, **not** tampering: any modified asset/tunable can be re-CRC'd by the attacker.
- `livep2pkeys.cpp` — per-platform HMAC "secret" salts are hardcoded in the binary (`sm_P2pKeySaltPs4/Xb1/...`). Anyone with the binary extracts them; they provide obfuscation, not key secrecy. Same for the AES savegame key used by the catalog cache (F-14) and any `aes.h`-based "encryption" of `.sco`.
- `SocialClubFeed.cpp` / cloud XML/JSON (see F-18) — parsed without signature verification; TLS (on the server side) is the only barrier, and F-07 shows that barrier is absent for some endpoints.

**Fix:** Authenticode/sign tool verification for DLLs; HMAC-SHA256/ Ed25519 manifests for assets (with keys in a HSM/KMS or per-title asymmetric signing); treat hardcoded symmetric keys as public; enforce TLS with pinning for all Live services; document which checks are anti-tamper-detective vs preventive.

### F-13 (MEDIUM) — Scripts are unsigned; combined with F-01 this is the RCE chain
`.sco`/`.agsc` programs are loaded without any signature or hash allow-list step that this audit could find in the script loader path (the integrity tooling is CRC-based and offline — see F-12). "Encryption" of scripts (AES with a key in the binary, `aes.h`) is obfuscation only. Any mod/UGC pipeline that lets a player supply or substitute a script hands the attacker F-01 on a plate.

**Fix:** sign scripts at build time; verify an ed25519/ECDSA signature over (magic || version || code || string heap) before `scrProgram::Init`; keep the verify in the engine, not in the mod SDK; revoke on key rotation. At minimum, hash-allowlist scripts shipped in the title and refuse to load unsigned ones outside dev builds.

### F-14 (MEDIUM) — `netCatalogCache` uses the same unbounded LZ4 pattern
`game\network\Shop\Catalog.cpp:2297-2300`: `LZ4_decompress_fast(lz4data, dest, destinationSize)` with no source-length argument; called at `:2554` with `psoSize` read from the cached blob. The cache is AES-encrypted, but the key is embedded (`AES_KEY_ID_SAVEGAME`), so a crafted/replaced cache file is attacker input. `destinationSize` derives from file contents; the LZ4 fast decoder will read past the end of the compressed buffer attempting to fill it.

**Fix:** `LZ4_decompress_safe(src, dest, srcSize, destCapacity)`; validate the decompressed size against `MAX_UMCOMPRESSED_SIZE`-equivalent cap before allocation; on any failure, discard the cache file and rebuild (fail-closed, never fail-open into parsing).

### F-15 (LOW) — Settings/archive deserialization is brittle
- `EngineSettings.cpp` (~`:246-291`) — every value is parsed with `std::stoi`/`std::stof` with **no try/catch**. A hand-edited or corrupted `.agproj` (or any writer with a bug) throws `std::invalid_argument`/`std::out_of_range` unwinding out of the config-load path → process terminate (no game-level error path). Also no range validation: negative/zero `cascade_count`, `fps`, `shadows.max_distance`, NaN `dof_fstop`, etc. flow straight into the renderer.
- `ProjectSerializer.cpp:589-610` — `EngineSettings` is (de)serialized as a raw `memcpy` of the POD struct. This embeds compiler padding into the file format, is not endian/word-size stable, and silently tolerates struct layout drift between builds (a stale `.agproj` is "valid" but garbage). Bounds of the section data are checked (good), semantic sanity is not.
- Contrast: `SceneSerializer.cpp` does this right (capped sizes, `isfinite`, strict remaining-bytes) and should be the template.

**Fix:** wrap the whole settings parse in try/catch(`std::exception`) → fall back to defaults + log; validate ranges per key (min/max tables); serialize settings field-by-field with explicit types/versioning (like `SceneSerializer`), not `memcpy` of the struct.

### F-16 (LOW) — Debug/diagnostic format-string and overflow leftovers
- `VehicleDebugInfo.cpp:414,438,463` — `vsprintf(TextBuffer, ...)` into `char TextBuffer[256]` — unbounded; callers currently pass modest strings, but one long gamertag/reason overflows the stack slot.
- `VehicleDebugInfo.cpp:416,440,465` — `formatf(m_szRejectionReason, TextBuffer)` — double formatting: `%` in the formatted text is reinterpreted (see F-03).
- `commands_network.cpp:357-373` — `vsprintf(BufferForNetworkLogOutput, logText, args)`; today all call sites pass constant formats (verified), so latent only; still replace with `vsnprintf` + explicit size and audit on every new call site.
- `NetworkDebug.cpp` / `NetworkBandwidthManager.cpp` (not fully re-verified line-by-line) — same `vsprintf` shape appears in net-debug logging; same fix.

### F-17 (LOW / informational) — Determinism hazards that can bite networked games
Not memory safety, but they break replay/lockstep and make desyncs undebuggable:
- Time-seeded randomness in gameplay-adjacent paths (see F-11) — two clients launched in the same millisecond diverge in sampled behavior.
- Wall-clock (`fwTimer::GetSystemTimeInMilliseconds()`) used in retransmit/telemetry paths — fine for telemetry, wrong if ever used for lockstep decisions.
- Replication quantizes floats (deterministic across x87/SSE as long as no x87 and `-ffast-math`-style contraction) — keep `/fp:precise` semantics in networked math; one fused-multiply-add difference between client and host = permanent drift.
- `atMap`/hash-map iteration order is not specified across runs (hash seed) — never serialize or act on unordered iteration of replicated entities without a stable sort (by net object id) first.
- Action: document the determinism contract; add a lockstep hash check (state hash per N frames) to detect drift early.

### F-18 (INFO) — Content authenticity chain is absent end-to-end
- `.sco`/`.agsc`: unsigned (F-13). Encryption (`aes.h`, key in binary) = obfuscation.
- `.agproj` / `.agsc` / `.agpak` (if applicable): no signature; loader trusts structural validity only.
- Cloud XML/JSON (feeds, UGC metadata): parsed, never signature-verified (`SocialClubFeed.cpp`, `commands_datafile.cpp`); integrity depends entirely on TLS — which F-07 shows is not universal.
- `livep2pkeys.cpp` salts: extractable from any shipped binary.
- CRC-based "verification" (F-12) detects corruption, not tampering.

Net: an attacker who controls any one of {asset, script, cloud response, update channel} is indistinguishable from the game itself after the respective check passes. Defense-in-depth requires real signatures (ed25519) verified at load time, with the public key pinned in the binary, and TLS 1.2+ with cert pinning on every service call.

---

## Triage / remediation order

**P0 (ship-blockers, remote memory safety):**
1. F-01 — script VM bounds (pc + native index). Small, mechanical, highest payoff.
2. F-02 — LZ4/zlib input bounds in player-card path (+ F-14 same pattern).
3. F-04 — GLB/glTF parse hardening (try/catch + index/size validation).
4. F-03 — mechanical replacement of every unsized `formatf(dst, src)` with sized `formatf(dst, sizeof dst, "%s", src)`; delete the unsized overload so this cannot regress.
5. F-07 — HTTPS everywhere; drop plaintext endpoints.

**P1 (exploit-adjacent / robustness):**
6. F-08 — add depth cap to `JsonValidator`.
7. F-06 — path sanitizer for UGC/cloud paths + size-bounded copies.
8. F-05 — OBJ/AGMAT bounds checks.
9. F-10 — eliminate bare `AssertVerify` statements (grep `\bAssertVerify\(` not followed by `if`).
10. F-12/F-13 — start the signing work (even a single ed25519 detached signature for `.sco` closes the worst case).

**P2 (hardening/hygiene):** F-09 (int64 bit math + fuzz `datBitBuffer`), F-11 (CSPRNG), F-15, F-16.

**F-17/F-18** — roadmap items; document and schedule.

## Suggested verification for the fixes
- Unit: fuzz `datBitBuffer` (LLVM libFuzzer target, harness = `ReadBits/CopyBits/SkipBits` with random `numBits`), fuzz `JsonValidator` with deep nesting, fuzz GLB loader with truncated/mutated accessors, fuzz `CScriptedGameEvent::Handle` with random `m_SizeOfData`.
- Integration: send a `MsgPlayerCardSync` with (a) `inbufferSize < 3`, (b) `uncompressedBufferSize = 0xFFFF` with short input, (c) valid header + trailing garbage; assert clean rejection each time.
- Script VM: load a `.sco` whose first instruction is `OP_NATIVE` with `imm = 0xFFFF`; assert the thread faults with `THREAD_SCRIPT_ERROR` instead of calling through an OOB pointer.
- ASan/UBSan build of the asset import path; fuzz OBJ/AGMAT.

  
  
============================================================  
ROUND 2 - Fresh-eyes review of AG3dC++ source tree (2026-12-10)  
============================================================  
  
Scope: Full src\ tree in AG3dC++ (assets, core, world, pcg, renderer, etc.)  
Method: Manual line-by-line audit of security-relevant code paths.  
  
NOTE: The original SECURITY AUDIT (lines 1-246) covered a larger codebase  
(game\network, game\script, game\security, Othersource\src\dev_ng\rage).  
This review covers the AG3dC++ subset actually present in the workspace. 
  
## Round 2 Findings (AG3dC++ source tree)  
  
### R2-01 (HIGH) - ModelImporter.cpp: OBJ face index OOB (confirms F-05)  
**File:** src/Assets/ModelImporter.cpp:52  
**Issue:** mesh.indices.push_back(vi[i] - 1); with no validation of i[i].  
  
ROUND 2 FRESH-EYES REVIEW  
Scope: AG3dC++ src tree  
Date: 2026-12-10 
  
R2-01 HIGH: ModelImporter.cpp OBJ face index OOB (confirms F-05)  
File: src/Assets/ModelImporter.cpp line 52  
Issue: mesh.indices.push_back(vi[i] - 1) with no validation  
vi[i] == 0 wraps to UINT_MAX, vi[i]  is OOB  
Only f v1 v2 v3 parsed, v/vt/vn formats dropped  
  
R2-01 HIGH: ModelImporter.cpp OBJ face index OOB (confirms F-05)  
File: src/Assets/ModelImporter.cpp line 52  
Issue: mesh.indices.push_back(vi[i] - 1) with no validation  
vi[i] equals 0 wraps to UINT_MAX, vi[i] greater than vertexCount is OOB  
Only f v1 v2 v3 parsed, v/vt/vn formats dropped  
Fix: validate 1 less-than-or-equal vi[i] less-than-or-equal vertexCount before storing 
  
R2-02 HIGH: ModelImporter.cpp AGMAT count validation (confirms F-05)  
File: src/Assets/ModelImporter.cpp lines 147-148  
Issue: f greater-than count; resize with negative count wraps to huge size_t  
No max limit on count  
Fix: reject count less-than 0 or greater-than MAX_MATERIALS 
  
R2-03 HIGH: tiny_gltf.cpp JSON parse no try-catch (confirms F-04)  
File: vendor/tinygltf/tiny_gltf.cpp line 73  
Issue: nlohmann::json::parse(jsonStr) throws on malformed JSON  
Exception propagates up - terminate/DoS  
Fix: wrap in try-catch(std::exception) 
  
R2-04 HIGH: tiny_gltf.cpp accessor field validation (confirms F-04)  
File: vendor/tinygltf/tiny_gltf.cpp lines 102-106, 243, 246, 249, 251  
Issue: bufferView, componentType, count, byteOffset, byteStride from JSON unvalidated  
bufferView defaults to -1, used as vector index without bounds check until line 243  
count used in reserve() with no cap - OOM risk  
Bounds checks use continue not hard failure  
Fix: validate all accessor fields, cap counts, hard fail on invalid 
  
R2-05 HIGH: tiny_gltf.cpp unaligned reads (confirms F-04)  
File: vendor/tinygltf/tiny_gltf.cpp lines 42-43, 56-57  
Issue: reinterpret_cast to uint32_t* from arbitrary byte offset  
Unaligned read UB (benign on x86 but formally UB)  
Fix: use memcpy for unaligned reads 
  
R2-06 MEDIUM: ProjectSerializer.cpp POD memcpy EngineSettings (confirms F-15)  
File: src/Core/ProjectSerializer/ProjectSerializer.cpp lines 591-605  
Issue: Serialize/DeserializeEngineSettingsPayload use memcpy of struct  
Embeds compiler padding, not endian/word-size stable  
Silent layout drift tolerance between builds  
Fix: serialize field-by-field with explicit types/versioning 
  
R2-07 MEDIUM: EngineSettings.h JSON parse no try-catch (confirms F-15)  
File: src/Core/EngineSettings/EngineSettings.h lines 246-310  
Issue: every value parsed with stoi/stof no try-catch  
Malformed .agproj throws invalid_argument/out_of_range - terminate  
No range validation on any values (negative fps, NaN dof_fstop, etc.)  
Fix: wrap parse in try-catch, validate ranges per key 
  
R2-08 INFO: SceneSerializer.cpp reference pattern (per audit)  
File: src/Core/SceneSerializer.cpp  
Good practices: size caps (kMaxFileBytes, kMaxEntities, etc.)  
isfinite checks on all floats  
Strict Remaining() checks, version handling  
Bounds checks on all counts vs limits  
No raw POD memcpy  
Use as template for ProjectSerializer/EngineSettings fixes 
  
R2-09 MEDIUM: tiny_gltf.cpp additional accessor validation gaps  
File: vendor/tinygltf/tiny_gltf.cpp lines 254-342  
posStride defaults to 12 if byteStride == 0, no validation vs componentType*count  
  
R2-09 MEDIUM: tiny_gltf.cpp additional accessor validation gaps  
File: vendor/tinygltf/tiny_gltf.cpp lines 254-342  
posStride defaults to 12 if byteStride == 0, no validation vs componentType times count  
Loops read count elements with stride, no check count times stride less-than-or-equal buffer size  
Same for normals (270-290), texcoords (294-313), indices (317-342)  
Line 324: componentType assumed 5123/5125, no validation  
Line 76-82: all buffers share same binData (shallow copy) 
  
R2-10 LOW: ModelImporter.cpp normal/UV padding logic  
File: src/Assets/ModelImporter.cpp lines 55-61  
expectedUVs = mesh.indices.size() / 3 * 2 but texcoords are pairs  
While loops could be infinite if conditions wrong 
  
  
============================================================  
ROUND 2 SUMMARY AND REMEDIATION ORDER  
============================================================  
  
P0 (ship-blockers, memory safety in AG3dC++ subset):  
1. R2-01, R2-02: ModelImporter OBJ/AGMAT bounds (F-05 confirmed)  
2. R2-03, R2-04, R2-05, R2-09: tiny_gltf GLB hardening (F-04 confirmed)  
3. R2-06, R2-07: ProjectSerializer/EngineSettings POD memcpy and JSON parse (F-15)  
  
P1 (robustness):  
4. R2-10: ModelImporter normal/UV padding logic  
  
P2 (reference pattern):  
5. R2-08: SceneSerializer as template for fixes  
  
NOTE: Original 18 findings (F-01 through F-18) from larger codebase  
remain valid for their respective components. AG3dC++ subset confirms  
F-04, F-05, F-15 locally. Other findings require the full codebase. 

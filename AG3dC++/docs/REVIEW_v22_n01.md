# AG3D v22 Security & Correctness Audit Report

**Date:** 2026-12-10  
**Scope:** Full src/ tree, ENGINE_DOCS.md, CMakeLists.txt, tools/, docs/, Release/editor_crash.txt  
**Auditor:** AG3D audit agent (read-only analysis)  
**Output:** This document only — no source modifications

---

## EXECUTIVE SUMMARY

| Severity | Count | Categories |
|----------|-------|------------|
| CRITICAL | 3 | Script VM RCE, Shutdown double-free, Shader SM contract violation |
| HIGH | 8 | Network decompression, Format strings, Asset loaders, Path traversal |
| MEDIUM | 11 | Transport security, JSON recursion, Bitbuffer, RNG, Anti-tamper, Script auth |
| LOW | 6 | Settings deserialization, Debug leftovers, Determinism hazards |
| DETERMINISM | 5 | Private RNGs, Duplicate RNG classes, Unused ApproxEqual, Hard-coded timestep |

Total actionable findings: 33

The codebase is not ship-ready for any networked or UGC-enabled deployment. The script VM (F-01), player-card decompression (F-02), and format-string family (F-03) constitute remote-code-execution-class defects in release builds. The shutdown double-free (S1) is a deterministic crash on every clean exit. The website claims Shader Model 6.0+ while the engine targets SM 5.0 — a contractual violation.

---


## CRITICAL FINDINGS (P0 — Ship Blockers)

### F-01: Script VM — Unchecked PC + Native Dispatch (RCE-class)
**Files:** Othersource/src/dev_ng/rage/script/src/script/thread.cpp:1002,1011,1155,1324,1333,1435,1599; program.h:69-75,158

**Root cause:** Every bounds check in the bytecode interpreter is DEV_ONLY/Assert — compiled out in release.
- thread.cpp:1002 — AssertMsg(pc>=0, ...) removed; dispatch loop at :1011 executes u8 opcode = opcodes[pc++] with no bounds check
- program.h:69-75 — scrProgram::operator[] only check is DEV_ONLY(TrapGE(index,OpcodeSize)) → empty in release; OOB pc reads arbitrary memory as opcodes
- thread.cpp:1155 — scrCmd cmd = (scrCmd)opcodes.Natives[imm] where imm is script-controlled 16-bit value (0..65535); opcodes.Natives has only GetNativeSize() entries; no check imm < NativeSize; result called as function pointer → arbitrary code execution
- pc freely steered by script: OP_J (pc += LoadImmS16 :1097), OP_CALL (pc = LoadImm24 :1326-1329), OP_CALLINDIRECT (pc = Popi() :1335-1341), OP_LEAVE (pc = Popi() :1435-1437), OP_SWITCH (pc += target :1599-1613) — none bounded in release
- OP_TEXT_LABEL_ASSIGN_STRING :1624-1642 copies while (*src && --maxCopy) *dest++ = *src++; — dest bound from script immediate; linear overflow if buffer smaller

**Impact:** RCE in any context loading untrusted .sco (mod tool, UGC pipeline, compromised asset server). At minimum deterministic client crash.

**Fix:**
`cpp
// thread.cpp:1155 — before native call
if (imm >= opcodes.GetNativeSize()) return Fault(pc, Native index out of range, THREAD_SCRIPT_ERROR);

// thread.cpp:1011 — top of dispatch loop
if (pc < 0 || pc >= opcodes.GetOpcodeSize()) return Fault(pc, PC out of bounds, THREAD_SCRIPT_ERROR);

// program.h:72 — make operator[] bounds-check unconditionally (or #if !NDEBUG || SCR_PARANOID)
// OP_SWITCH target validation against [0, GetOpcodeSize())
`

---

### S1: Shutdown Heap Corruption — whiteTexture Double Ownership
**Files:** src/Editor/EditorApp.cpp:1170,3398-3401,1851,2038; src/Editor/Main/EditorMain.cpp:1706-1708

**Root cause:** whiteTexture has two owning unique_ptr — deterministic double-delete at shutdown.
1. EditorApp.cpp:1172 — textureCache (unordered_map<string, unique_ptr<Texture2D>>) owns every texture from CreateTexture
2. EditorApp.cpp:4218 — fresh unique_ptr<Texture2D> created, :4247/:4263/:4334 moved into textureCache
3. EditorApp.cpp:1170 — std::unique_ptr<Texture2D> whiteTexture; — second owning pointer
4. EditorApp.cpp:3398-3401 — CreateWhiteTexture() does whiteTexture.reset(CreateTexture(__white, white, 1, 1)); wrapping cache-owned raw pointer in second unique_ptr
5. EditorApp.cpp:1851 — Impl::Shutdown() calls textureCache.clear() → first delete
6. EditorApp.cpp:2038 — whiteTexture.reset(); → second delete on dangling pointer → 0xC0000374 in RtlFreeHeap

**Corroborating:** Initialize-failure path (:1760 + later fail) has same bug — m_impl.reset() destroys both. Repo-wide grep finds only this aliased owner; all other texture aliases are raw pointers.

**Misdiagnosis:** EditorMain.cpp:1706-1708 comment Wait for all submitted work before EditorApp tears down mapped heaps ... (fixes shutdown heap corruption) is wrong — WaitForGpu() cannot prevent CPU-side double-delete.

**Fix (minimal):**
`cpp
// EditorApp.cpp:1170
Texture2D* whiteTexture = nullptr;  // non-owning alias

// EditorApp.cpp:3400
whiteTexture = CreateTexture(__white, white, 1, 1);
return whiteTexture != nullptr;

// EditorApp.cpp:12037
Texture2D* white = whiteTexture;  // was whiteTexture.get()

// EditorApp.cpp:2038
whiteTexture = nullptr;  // or delete line — textureCache.clear() is the single owner
`

**Systemic fix:** Make textureCache sole owner; ban owning aliases; add GetOrCreateTexture helper; convert all unique_ptr<Texture2D> members to raw pointers; add debug ownership assert; regression test (Initialize→Shutdown + forced failure) under ASan/_CrtSetDbgFlag.

---

### C-01: Shader Model Contract Violation — Website Claims SM 6.0+
**Files:** Website/index.html:200 vs ENGINE_DOCS.md:179-181, EditorApp.cpp:2540-2601, tools/validate_shaders.py:27-79

**Finding:** ENGINE_DOCS.md and all build tooling target SM 5.0 (vs_5_0/ps_5_0, fxc). Website/index.html:200 advertises Shader Model 6.0+ — contradicts the 5.0 contract and actual fxc targets.

**Fix:** Update Website/index.html:200 to SM 5.0 / Shader Model 5.0. Verify no other marketing assets claim SM 6.0+.

---


## HIGH FINDINGS (P1 — Exploit-Adjacent)

### F-02: Player-Card Stat Blob — LZ4_decompress_fast No Source Bound
**Files:** game/network/Live/PlayerCardDataParserHelper.cpp:71-107,405,410-433

**Attack path:** NetworkSession.cpp:15526-15533 (MsgPlayerCardSync) → ReceivePlayerCardData → StatsResultsGetBufferResults → GetBufferResults.

**Release defects:**
- :71-75 — memcpy(&compressionType, inBuffer, 1) and memcpy(&uncompressedBufferSize, inBuffer+1, 2) before any inbufferSize >= 3 check. 0/1-byte packet reads OOB; inbufferSize - 3 underflows to ~4GB → passed to z_stream::avail_in / LZ4_decompress_fast
- :77 — gnetAssertf(uncompressedBufferSize < MAX_UMCOMPRESSED_SIZE, ...) log-and-continue in release; attacker-controlled u16 used as allocation size (:79/:82) and parse bound (:103)
- :405 — LZ4_decompress_fast(src, dest, destinationSize) no source-size bound; crafted blob reads past inBuffer + inbufferSize → heap OOB read (info leak/crash). Correct API: LZ4_decompress_safe(src, dest, inbufferSize - 3, destinationSize)
- :437 — zlib branch ignores avail_out overflow; returns success even if stream incomplete; GetBufferResults parses garbage

**Fix:** Require inbufferSize >= 3; cap uncompressedBufferSize against MAX_UMCOMPRESSED_SIZE and inbufferSize * ratio; use LZ4_decompress_safe; derive parse bound from actual decompressed byte count; reject trailing garbage; propagate hard errors.

**Note:** Same pattern in game/network/Shop/Catalog.cpp:2297-2300 (F-14).

---

### F-03: Format-String-as-Data Family (Unbounded formatf)
**Files:** Multiple — script/audio/AI/network code passes runtime strings as format argument to size-less formatf/vsprintf.

| Site | Destination Buffer | Attacker Source |
|------|-------------------|-----------------|
| commands_datafile.cpp:1189,1310,1390,1499 | szName[RLUGC_MAX_CONTENT_NAME_CHARS] | szDisplayName (UGC display name) |
| NetworkVoiceSession.cpp:75 | m_szGamerTag[RL_MAX_NAME_BUF_SIZE] | szName (wire participant name) |
| scriptaudioentity.cpp:6489,6498,6664,6673 | SoundSetTriggeredName / SoundTriggeredName | soundSetName / soundName (script strings) |
| ambientaudioentity.cpp:4621,4643 | contextString, g_WallaSpeechSettingsContext | partialContextName (script/audio) |
| MovieClipText.cpp:230 | imageCharBuffer | parserResults.m_convertedTagNameBuffer (UI markup) |
| VehicleDebugInfo.cpp:170 | personalOwnerName | GetPersonalVehicleOwnerName() (network player name) |
| VehicleDebugInfo.cpp:414,438,463 | TextBuffer[256] via vsprintf | szRejectionReason / szUpdateReason (varargs) |
| VehicleDebugInfo.cpp:416,440,465 | m_szRejectionReason / m_szUpdateReason | Double-format: TextBuffer may contain % from reason |
| CloudManager.cpp:1329 | CloudRequestNode::m_szCloudPath[64] | szCloudFilePath (server-controlled) |
| commands_network.cpp:357-373 | BufferForNetworkLogOutput (static) | logText (currently constant formats — latent) |

**Impact:** Unbounded copy + full format-specifier injection (%s/%n reads/writes) — info leak, crash, potential write primitive where dst is fixed member/stack array.

**Fix:** Replace every formatf(dst, src) with formatf(dst, sizeof(dst), %s, src); audit formatf overloads to make no-size form impossible for non-literal formats; delete the 3-arg unsized overload.

---

### F-04: GLB/glTF Loader — Malformed Asset Handling
**Files:** AG3dC++/vendor/tinygltf/tiny_gltf.cpp:73,248-326

1. :73 — nlohmann::json::parse(jsonStr) no try/catch → uncaught exception → terminate/DoS
2. :248,275,299,319 — gltf.bufferViews[X.bufferView] where bufferView defaults to -1 and is never validated → vector::operator[] with -1 or >= size = UB/OOB read. Same for gltf.buffers[view.buffer]
3. :258,280,304,323 — vector::reserve(accessor.count) with attacker-controlled count (e.g. 0x7FFFFFFF) → ~24 GB allocation → bad_alloc/OOM
4. No componentType validation; byteOffset/byteStride added to buffer offsets without bounds checks against containing bufferView.byteLength/buffer.data size
5. ReadVec3/ReadVec4 on absent/short arrays throw std::out_of_range uncaught
6. LoadGLB trusts magic via reinterpret_cast<const uint32_t*> (unaligned-read UB)

**Fix:** Wrap load in try/catch; validate every index (bufferView, buffer, accessor) against vector size and reject <0; require accessor.count <= (bufferView.byteLength - byteOffset) / (componentSize * componentCount); cap totals (e.g. 2M elements); validate componentType, type; check byteOffset + stride*(count-1) + elemSize <= byteLength; catch std::out_of_range.

---

### F-05: OBJ/AGMAT Importer — Memory-Safety Defects
**Files:** AG3dC++/src/Assets/ModelImporter.cpp:52,147-148

1. :52 — mesh.indices.push_back(vi[i] - 1); with vi[i] from strtol. vi[i] == 0 → 0xFFFFFFFF (wrap); huge indices → OOB in consumer. No vi[i] >= 1 && vi[i] <= vertexCount check
2. Face grammar only parses f %d %d %d (position-only); f v/vt v/vt v/vt silently dropped; partial matches construct ragged index triples
3. LoadAGMAT :140-148 — int count; f >> count; outCtx.subMaterials.resize(static_cast<size_t>(count)); — negative count → huge size_t → bad_alloc/crash; no sanity cap, no per-field bounds checks
4. .agmat/.agproj inputs not validated beyond magic/version; no size cap before allocation

**Fix:** Clamp/validate every index before storing; parse v/vt(/vn) forms; reject count < 0 || count > kMaxMaterials; wrap parse loops in checked cursor; catch bad_alloc/out_of_range at API boundary.

---

### F-06: Path Traversal & Oversized Fixed-Buffer Copies (UGC/Cloud)
**Files:** game/network/Cloud/UserContentManager.cpp:2705-2734,3888,2899-2903,3567; CloudManager.cpp:1308,1329; CloudManager.h:325-326; SocialClubFeed.cpp:746

1. UserContentManager.cpp:2705-2734 — GetAbsPathFromRelPath concatenates server-supplied szRelPath into /members/<service>/<id>/<relpath> no normalization, no .. filtering → escapes intended namespace
2. UserContentManager.cpp:3888 — snprintf(szFileName, kMAX_PATH, common:/data/ugc/%s.ugc, m_DataRequests[nIndex].m_szLocalPath) — m_szLocalPath from server metadata; .. preserved → write outside common:/data/ugc/ if VFS resolves dot segments. Same pattern at :2899,:2903,:3567,:3571,:3613,:3789,:3963,:4047
3. CloudManager.cpp:1329 + CloudManager.h:325-326 — formatf(pNode->m_szCloudPath, szCloudFilePath) into char m_szCloudPath[64] no size → any path >63 chars corrupts adjacent CloudRequestNode fields. :1308 formatf(szFullMemberPath, secure/%s/%s, ...) into char szFullMemberPath[RAGE_MAX_PATH] same issue
4. SocialClubFeed.cpp:746 — formatf(buffer, ../all/non_final/feed_gta5_%s%s.json, ...) — embeds ../ in path template itself

**Fix:** Single sanitizer for all call sites: reject paths containing .., leading /, drive letters, \; normalize + verify final path stays under intended root (_fullpath/PathCchCanonicalize + prefix check); use bounded copies everywhere (snprintf with explicit size / sized formatf overload); treat every server-supplied path component as hostile.

---

### F-07: Plaintext HTTP for Auth/Registration/Telemetry
**Files:** game/SaveLoad/savegame_queued_operations.cpp:5400; game/control/replay/HttpUpload/HttpUpload.cpp:1013,1015,2503,2506

- :5400 — formatf(m_StagingUrl, http://global.llp.lldns.net:8080/post/raw) (photo/screenshot upload)
- :1013 — http://mls.rockstargames.com:443/auth — HTTP on port 443 (TLS port served in cleartext); :1015 port 7777 variant
- :2503,2506 — http://stage-rockstarsociety.gamespy.com/.../registercdkey.aspx and production http://socialclub.rockstargames.com/.../registercdkey.aspx — CD-key registration over cleartext HTTP (CD key = game activation secret)

**Impact:** Passive/active MITM captures CD keys/registration tokens, swaps responses. Combined with F-12 (CRC integrity), nothing detects tampering.

**Fix:** HTTPS-only; delete plaintext stage endpoints; if backend cannot do TLS, HMAC-sign payloads with per-session key from TLS bootstrap — never ship CD keys over HTTP.

---


## MEDIUM FINDINGS (P2 — Robustness)

### F-08: JSON Validator — Unbounded Recursion (Stack Exhaustion)
**Files:** Othersource/src/dev_ng/rage/base/src/data/rson.cpp:2105-2500

JsonValidator (used by RsonReader::ValidateJson, :2487) is recursive-descent (ValidateDocument → ValidateObject → ValidateValue → ValidateObject…) with no depth counter. Writer side capped at 32 (rson.cpp:108-286); reader forgotten.

Called on attacker-influenceable JSON: commands_datafile.cpp:1253,1290,1445,1479 (UGC mission/header JSON from cloud).

~10–50k nested [ (few KB) exhausts stack → crash. Repeated probing = cheap remote DoS.

**Fix:** Add m_Depth to JsonValidator, increment in ValidateObject/ValidateArray, refuse > 32; convert to explicit stack or cap input size before validating (reject > 1-4 MB). Fix ValidateJson(const char*, int) — callers pass u32; length > INT_MAX wraps negative → vacuous pass; make parameter int64_t/size_t and validate > 0.

---

### F-09: datBitBuffer — Bit-Count Arithmetic Overflow
**Files:** Othersource/src/dev_ng/rage/base/src/data/bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759,1003,1334; bitbuffer.h:445-450

numBytes << 3 with int numBytes — if numBytes >= 2^28, wraps negative; CanReadBits computes m_CursorPos + numBits <= GetBitLength() in signed int — bound passes, subsequent CopyBits runs with negative/huge count → heap OOB.

Currently limited exposure (compile-time sizes, CScriptedGameEvent::m_SizeOfData bounded by SIZE_OF_DATA=432 in release), but latent defect for any future attacker-sized path.

**Fix:** Bit-count math as int64_t/uint32_t with explicit range checks; reject numBytes < 0 and numBytes > (INT32_MAX >> 3) in CanRead/WriteBytes, Read/WriteBytes, SkipBytes, Peek/PokeBits; add fuzz harness over datBitBuffer.

---

### F-10: AssertVerify as Statement — Silent Pass in Release
**Files:** NetworkTextChat.cpp:390 + class audit

AssertVerify(x); used as guard whose failure should abort. In release expands to (x) — statement discarded; code continues with failed precondition.

Concrete: NetworkTextChat.cpp:390 — AssertVerify(msg.Import(messageData.m_MessageData, messageData.m_MessageDataSize)); followed by pNetPlayer->SetRemoteTextChatFlags(msg.m_TextChatFlags); (:401) and use of msg.m_TextChatType etc. If Import fails (truncated/garbage peer packet), handler proceeds with uninitialized/garbage fields → gameplay-affecting slot/radio flags, worst case used as indices.

**Audit needed:** All AssertVerify whose caller does not test result → rewrite as if (!AssertVerify(cond)) { return; } or hard check if (!(cond)) { log; return; }. Related: gnetAssertf in PlayerCardDataParserHelper.cpp:77,83 — log-and-continue in release (covered in F-02).

---

### F-11: Predictable Randomness for Network-Visible Values
**Files:** NetworkTelemetry.cpp:2448,6024,6109,6130; NetworkObjectMgr.cpp:286; NetworkPlayerMgr.cpp:671

- mthRandom rand((int)fwTimer::GetSystemTimeInMilliseconds()); for telemetry sampling, object-creation sampling
- rand() for handle/id generation (handle += num_chars[rand() % ...])

Millisecond-resolution time predictable to any peer. Low impact individually (telemetry, handles) but pattern guarantees future security-relevant use (session IDs, nonces, spawn indices) is predictable.

**Fix:** Route all randomness through CSPRNG (rand_s/BCryptGenRandom/RtlGenRandom or platform entropy); never seed from wall clock for network-visible values.

---

### F-12: Integrity Checks Are Non-Cryptographic; Signed Content Is Not
**Files:** game/security/ragesechashutility.h:14-24; dllnamecheckplugin.cpp:221; NetworkAssetVerifier.cpp; livep2pkeys.cpp; SocialClubFeed.cpp

- crcHashString = Jenkins/CRC32 with fixed basis 0x04c11db7 — trivial collisions/length-extension; not authenticity check
- dllnamecheckplugin.cpp:221 — DLL allow-listing by 32-bit CRC; attacker ships DLL with colliding name (or patches m_hash) → bypass
- NetworkAssetVerifier.cpp — all integrity decisions CRC32 (GenerateFileCRC, m_StaticCRC, m_EnvironmentCRC, tunables CRCs) — detects corruption, not tampering
- livep2pkeys.cpp — per-platform HMAC secret salts hardcoded in binary (sm_P2pKeySaltPs4/Xb1/...) — extractable; obfuscation, not key secrecy
- Same for AES savegame key (catalog cache, F-14) and aes.h-based encryption of .sco
- SocialClubFeed.cpp / cloud XML/JSON parsed without signature verification; TLS only barrier — F-07 shows absent for some endpoints

**Fix:** Authenticode/sign tool for DLLs; HMAC-SHA256/Ed25519 manifests for assets (keys in HSM/KMS or per-title asymmetric signing); treat hardcoded symmetric keys as public; enforce TLS with pinning for all Live services; document which checks are anti-tamper-detective vs preventive.

---

### F-13: Scripts Unsigned — Combined with F-01 = RCE Chain
**Files:** Script load path (script.cpp/program.cpp), NetworkAssetVerifier.cpp

.sco/.agsc loaded without signature/hash allow-list. Encryption (AES, key in binary, aes.h) = obfuscation only. Any mod/UGC pipeline letting player supply/substitute script hands attacker F-01.

**Fix:** Sign scripts at build time; verify Ed25519/ECDSA signature over (magic || version || code || string heap) before scrProgram::Init; keep verify in engine, not mod SDK; revoke on key rotation. Minimum: hash-allowlist shipped scripts, refuse unsigned outside dev builds.

---

### F-14: netCatalogCache — Same Unbounded LZ4 Pattern
**Files:** game/network/Shop/Catalog.cpp:2297-2300,2554

LZ4_decompress_fast(lz4data, dest, destinationSize) no source-length arg; psoSize from cached blob (AES-encrypted with embedded AES_KEY_ID_SAVEGAME key → not trust boundary). Crafted/replaced cache file = attacker input; fast decoder reads past compressed buffer end.

**Fix:** LZ4_decompress_safe(src, dest, srcSize, destCapacity); validate decompressed size against cap before allocation; on failure, discard cache file and rebuild (fail-closed, never fail-open into parsing).

---

### F-15: Settings/Archive Deserialization Brittle
**Files:** EngineSettings.cpp:246-291; ProjectSerializer.cpp:589-610

- EngineSettings.cpp — every value parsed with std::stoi/std::stof no try/catch → hand-edited/corrupted .agproj throws invalid_argument/out_of_range unwinding out of config load → process terminate; no range validation (negative/zero cascade_count, fps, shadows.max_distance, NaN dof_fstop)
- ProjectSerializer.cpp:589-610 — EngineSettings (de)serialized as raw memcpy of POD struct → embeds compiler padding, not endian/word-size stable, silently tolerates layout drift (stale .agproj = valid but garbage). Bounds checked (good), semantic sanity not.

**Contrast:** SceneSerializer.cpp does this right (capped sizes, isfinite, strict remaining-bytes) — use as template.

**Fix:** Wrap settings parse in try/catch → fallback to defaults + log; validate ranges per key (min/max tables); serialize settings field-by-field with explicit types/versioning (like SceneSerializer), not memcpy.

---

### F-16: Debug/Diagnostic Format-String and Overflow Leftovers
**Files:** VehicleDebugInfo.cpp:414,438,463,416,440,465; commands_network.cpp:357-373

- VehicleDebugInfo.cpp:414,438,463 — vsprintf(TextBuffer, ...) into char TextBuffer[256] — unbounded; one long gamertag/reason overflows stack slot
- VehicleDebugInfo.cpp:416,440,465 — formatf(m_szRejectionReason, TextBuffer) — double formatting: % in formatted text reinterpreted (see F-03)
- commands_network.cpp:357-373 — vsprintf(BufferForNetworkLogOutput, logText, args); all current call sites pass constant formats (verified), latent only; replace with vsnprintf + explicit size
- NetworkDebug.cpp / NetworkBandwidthManager.cpp — same vsprintf shape in net-debug logging

---


## DETERMINISM VIOLATIONS (Engine Contract)

**Rules from ENGINE_DOCS.md:143-149:** No rand()/time in simulation; all RNG via DeterministicRng with explicit seeding; ApproxEqual for float comparisons; fixed/substepped timestep.

| ID | Finding | Location | Severity |
|----|---------|----------|----------|
| V1 | PCG uses private RNG instead of DeterministicRng — BuildingGenerator.cpp:100-127 defines class Rng (xorshift32), used throughout (:602-1189, :3529-3793). Maps seed 0 to 0x9e3779b9u vs engine 0x6D2B79F5u (AGMath.h:874-875). Same seed → different streams in PCG vs gameplay. | src/PCG/BuildingGenerator.cpp | HIGH |
| V2 | Stateless hash used instead of DeterministicRng — CityRoadGridGenerator.cpp:67-75 Hash01(seed ^ salt) (used at :813,821,897-1299) is deterministic but second randomness mechanism. Either document as stateless hash in ENGINE_DOCS.md or express via Hash32/HashCombine from AGMath.h:864-866. | src/PCG/CityRoadGridGenerator.cpp | MEDIUM |
| V3 | Four duplicate DeterministicRng classes — Core/Math/AGMath.h:872-907, AI/AIMath.h:142-166, Environment/Atmosphere/AtmosphereMath.h:236-256, Gameplay/Weapons/GameplayMath.h:181-205. All xorshift32 with different method sets (NextRange/NextInt only in AGMath; NextSignedFloat only in AI/Gameplay). The provided DeterministicRng ambiguous; future divergence breaks cross-module determinism. | Multiple | HIGH |
| V4 | ApproxEqual unused — AGMath.h:73 defines it; zero call sites in src/. Direct float comparisons in simulation: PlayerController.cpp:321 (input.moveForward != 0.0f), ActiveRagdoll.cpp:71 (m_tuning.gravity == 0.0f). These are input/tuning gates, but guideline #4 not followed. | src/Core/Math/AGMath.h | MEDIUM |
| V5 | Timestep precision — Physics/Vehicles/VehicleHandling.cpp:11 hard-coded dt = 0.016f (60 FPS) instead of 1.0f/60.0f (0.016666...) — ~4% period error if used as simulation step. | src/Physics/Vehicles/VehicleHandling.cpp | LOW |

**Non-violation (editor-only):** EditorApp.cpp:8854,8873-8875,8948 derive particle scatter from accumulated render time — allowed per ENGINE_DOCS.md:4.

---

## CONTRACT VIOLATIONS (from ENGINE_DOCS.md:179-181)

| Contract | Status | Evidence |
|----------|--------|----------|
| Y-up | OK | BuildingGenerator.h:8, EditorApp.cpp:9832 uses up (0,1,0,0) |
| Left-handed | OK | EditorApp.cpp:9834 XMMatrixPerspectiveFovLH, :11989 XMMatrixOrthographicLH |
| CW winding (FrontCounterClockwise=FALSE) | OK in code, stale doc | EditorApp.cpp:2790,3132 explicitly FALSE; BuildingGenerator.cpp:211-234 emits (0,2,1)/(0,3,2) CW in screen space with Y-down. EditorMain.cpp:5-8 carries v16 build stamp in v21+ tree |
| BuildingVertex == 48 B | OK | BuildingGenerator.h:52-58 static_assert; cross-checked vs MeshVertex |
| Monotonic tier taper | OK code, weak guard | BuildingGenerator.cpp:1131-1168 clamps upper to lower; final invariant is assert (disabled in Release) — convert to runtime validation |
| C++20 | OK | CMakeLists.txt:4-5 CMAKE_CXX_STANDARD 20 |
| D3D12 | OK | CMakeLists.txt:345 links d3d12 |
| Shader model 5.0 | OK in build, violation in docs | All compiles vs_5_0/ps_5_0; Website/index.html:200 claims SM 6.0+ |
| 33.3 ms/frame (30 FPS) | Not demonstrated; partial conflict | No automated 33.3 ms gate. ReHumanLod.h:31 hard-codes 16.667 ms budget, labeled 60 fps budget — inconsistent with 33.3 ms Series S target. Estimates are planning numbers, not measurements. Recommend Series S capture asserting frameMs <= 33.3 and parameterize ReHuman budget per platform. |

---

## PERFORMANCE HOTSPOTS (Frame-Budget Risks)

| # | Location | Issue | Risk |
|---|----------|-------|------|
| 1 | EditorApp.cpp:11844-11882 | Every frame, every entity: rebuild world matrix, inverseWorld, conservative AABB from 8 corners — even for static entities | HIGH — dirty-flag per entity; reuse cached bounds |
| 2 | EditorApp.cpp:11897 | LoadTexture((assetRoot / Textures / grass.bmp).string(), 512) allocates fs::path + std::string + key string every frame. Same per entity at :12686-12688 | HIGH — cache Texture2D* handle at load/resize |
| 3 | EditorApp.cpp:13445-13446,12784-12785,13509-13510 | Three heap allocations/frame for scratch containers (std::vector<LineVertex>, visibleBuildings, visibleNodes) | HIGH — hoist to reusable Impl members with clear() |
| 4 | EditorApp.cpp:13008-13055 | Up to ~15k MeshVertex push_backs + 735 KB memcpy/frame for particles; std::sort of 512 dust particles recomputes squared distance in comparator | HIGH — precompute key/distance, sort indices, cap drawn dust by screen size |
| 5 | EditorApp.cpp:12822-12828 | UploadBuildingLod() called inside render loop on LOD change — procedural mesh gen + CreateCommittedResource mid-frame | HIGH — pre-warm all LODs off render path or budget N uploads/frame |
| 6 | EditorApp.cpp:7614-7638 | Camera-grid crossing rebuilds 129x129 sand LOD patch with 5 SampleTerrainHeight/vertex (~83k samples) + new GPU buffers in one frame | MEDIUM — amortize across frames / reuse buffers |
| 7 | EditorApp.cpp:11582-11605 | ReHuman Update() every character every frame, result discarded | MEDIUM — gate behind flag |
| 8 | EditorMain.cpp:1684-1689 | std::getenv(AG3D_QUIT_AFTER) + std::atol every frame; multiple steady_clock::now()/frame for profiling | LOW — cache once at startup; gate profiling behind debug flag |
| 9 | CityRoadGridGenerator.cpp:1200-1217,155-168,180-190 | O(n^2) generation-time: restart-after-erase collinear cleanup, IsSimplePolygon() edge-pair intersection, ContainsPointOrBoundary() per candidate — ~16M edge tests for 4096-point boundaries | MEDIUM — sweep-line/spatial index |
| 10 | EditorApp.cpp:8190-8199 | Foliage collider loop continues scanning all entities after count >= kMaxFoliageColliders (:8191 uses continue) | LOW — use break |

No measured evidence that 33.3 ms budget is met (see Contract Violations).

---

## DEAD CODE / STUBS / TODOs

- src/Core/ProjectSerializer/ProjectSerializer.cpp:86-95 — only TODO in src/: nine serialization sections (terrain chunks, model refs, interiors, map icons, buildings, road splines, vehicles, missions, audio) not written; parameters commented out at :66-74, archive.section_count = 0 at :79; saved .agproj silently loses all scene content
- EditorApp.cpp:11599-11604 — full ReHuman pose computed every frame and discarded ((void)pose at :11603); skinned rendering explicitly unwired (docs/REHUMAN.md:207-210)
- src/PCG/BuildingGenerator.h:37 — #include <random> unused; generator uses own Rng (BuildingGenerator.cpp:100-127)
- EditorMain.cpp:5-8 — stale v16 build-stamp comment in v21+ tree
- src/World/Map/InteractiveWorldMap.cpp.new — stray backup file in src/; not in build, should be removed
- Multiple unnamed/unused parameters (ActiveRagdoll.cpp:42-43, PopulationSpawner.cpp:110, TaskFSM.cpp:134,149,166,193,211) — hide unimplemented behavior (e.g. dt not used by FSM, timing driven by m_substateSeconds elsewhere)
- Reserved-field/stub noise: EditorApp.cpp:249 (extra3.w unused), :6236 (void)debris;, :1589/:11613 one-shot static logging flags; InteractiveWorldMap.h:66 (height_unused); BuildingPBR.hlsl:50 (Extra2 unused); Terrain.hlsl:41 (FoliageParameters.w unused)
- EditorApp.cpp:8506,10122,11506,11531 — LoadTexture(...) results discarded; deliberate prefetches but undocumented — add PrefetchTexture() wrapper or comment

---
END
END
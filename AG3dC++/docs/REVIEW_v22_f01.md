## Executive Summary

| Category | Findings | Critical | High | Medium | Low |
|----------|----------|----------|------|--------|-----|
| Security (network/script/asset) | 18 | 1 (F-01) | 5 (F-02, F-03, F-04, F-05, F-06) | 8 (F-07..F-14) | 4 (F-15..F-18) |
| Determinism violations | 5 | 0 | 1 (V1) | 3 (V2, V3, V5) | 1 (V4) |
| Crash/shutdown defects | 4 | 1 (S1 - FIXED) | 1 (S2) | 2 (S3, S4) | 0 |
| Contract violations | 3 | 0 | 1 (SM6.0+ doc) | 1 (monotonic assert) | 1 (perf budget) |
| Perf hotspots | 10 | 0 | 2 (alloc/hitch) | 5 | 3 |

**Overall risk:** HIGH - F-01 (script VM RCE-class) is a ship-blocker if untrusted scripts can be loaded. F-02/F-14 (LZ4 unbounded decompress) are network-reachable memory safety bugs. Multiple determinism divergences (V1, V3) break cross-module reproducibility guarantees.

---
## 1. SECURITY FINDINGS (Network / Script / Asset Attack Surface)

## 1. SECURITY FINDINGS (Network / Script / Asset Attack Surface)

*Release build assumptions: __ASSERT=0, DEV_ONLY()=empty, AssertVerify to (x), gnetAssertf=log-and-continue, plaintext HTTP endpoints active.*
### F-01 CRITICAL - Script VM: Unchecked PC + Native Index (RCE-class)
**Files:** Othersource/src/dev_ng/rage/script/src/script/thread.cpp:1002,1011,1097,1155,1324,1333,1435,1599, program.h:69-75,158

**Attack vector:** Crafted .sco/.agsc loaded via mod tool, UGC pipeline, or compromised asset server. No signature verification on scripts (F-13).

**Defects:**
1. thread.cpp:1002 - AssertMsg(pc>=0) compiled out; dispatch loop :1011 executes u8 opcode = opcodes[pc++] with **no bounds check**.
2. scrProgram::operator[] (program.h:69-75) - only bound check is DEV_ONLY(TrapGE(index, OpcodeSize)) -> empty in release. OOB pc reads arbitrary memory as opcodes/operands.
3. thread.cpp:1155 - scrCmd cmd = (scrCmd)opcodes.Natives[imm] where imm = two script-controlled bytes (0..65535). opcodes.Natives has only GetNativeSize() entries. **No check imm < NativeSize** -> arbitrary function pointer call.
4. pc freely steered by script: OP_J (pc += LoadImmS16 :1097), OP_CALL (pc = LoadImm24 :1326-1329), OP_CALLINDIRECT (pc = Popi() :1335-1341 only null check), OP_LEAVE (pc = Popi() only scrAssertf :1435-1437), OP_SWITCH (pc += target from script-controlled 16-bit immediates :1599-1613). None bounded in release.
5. OP_TEXT_LABEL_ASSIGN_STRING :1624-1642 - while (*src && --maxCopy) *dest++ = *src++; dest bound from script immediate; buffer overflow if destination smaller.

**Impact:** RCE in any context loading untrusted scripts; minimum deterministic client crash.

**Fix:** (a) if (imm >= opcodes.GetNativeSize()) return Fault(...) before native call; (b) clamp/validate pc every iteration (pc < 0 || pc >= GetOpcodeSize() -> Fault); (c) make scrProgram::operator[] bounds-check unconditionally; (d) sign/authenticate scripts (F-13); (e) validate OP_SWITCH targets.

---
### F-02 HIGH - Player-Card Stat Blob: LZ4/Zlib Decompress Without Source Bound
**Files:** game/network/Live/PlayerCardDataParserHelper.cpp:71-107,405,410-433
**Entry chain:** NetworkSession.cpp:15526-15533 (MsgPlayerCardSync) -> ReceivePlayerCardData -> StatsResultsGetBufferResults -> GetBufferResults

**Defects:**
- :71-75 - memcpy(&compressionType, inBuffer, 1) and memcpy(&uncompressedBufferSize, inBuffer+1, 2) **before any check inbufferSize >= 3**. 0- or 1-byte packet reads OOB; inbufferSize - 3 underflows to ~4GB -> passed to z_stream::avail_in / sourcesize -> massive OOB read.
- :77 - gnetAssertf(uncompressedBufferSize < MAX_UMCOMPRESSED_SIZE) log-and-continues in release. Attacker-controlled u16 used as allocation size (:79/:82) and parse bound (:103).
- :405 - LZ4_decompress_fast(src, dest, destinationSize) **no source-size bound**. LZ4 fast-mode reads input until it produces destinationSize bytes; crafted blob reads past inBuffer + inbufferSize -> heap OOB read (info leak/crash). Correct API: LZ4_decompress_safe(src, dest, inbufferSize - HEADER_SIZE, destinationSize).
- :437 - zlib branch ignores avail_out overflow; returns success even if stream incomplete; parser then reads garbage as stats.

**Fix:** Require inbufferSize >= HEADER_SIZE; cap uncompressedBufferSize against MAX_UMCOMPRESSED_SIZE and inbufferSize * LZ4_MAX_RATIO; use LZ4_decompress_safe; derive parse bound from actual decompressed byte count; reject trailing garbage (parsedbufferSize == decompressedSize); propagate hard errors.

**Note:** Same LZ4_decompress_fast(src, dst, dstSize) pattern in game/network/Shop/Catalog.cpp:2297-2300 (called at :2554) - see F-14.

---
### F-03 HIGH - Format-String-As-Data Family
**Files:** Multiple - runtime, remotely-influenced or script-controlled string passed as *format* argument to size-less formatf/vsprintf.

| Site | Destination Buffer | Attacker-Controlled Source |
|------|-------------------|---------------------------|
| commands_datafile.cpp:1189,1310,1390,1499 | szName[RLUGC_MAX_CONTENT_NAME_CHARS] | szDisplayName (script/UGC display name) |
| NetworkVoiceSession.cpp:75 | m_szGamerTag[RL_MAX_NAME_BUF_SIZE] | szName (voice participant from wire) |
| scriptaudioentity.cpp:6489,6498,6664,6673 | SoundSetTriggeredName/SoundTriggeredName | soundSetName/soundName (script strings) |
| ambientaudioentity.cpp:4621,4643 | contextString, g_WallaSpeechSettingsContext | partialContextName (script/audio context) |
| MovieClipText.cpp:230 | imageCharBuffer | parserResults.m_convertedTagNameBuffer (parsed UI markup) |
| VehicleDebugInfo.cpp:170 | personalOwnerName | GetPersonalVehicleOwnerName(...) (network player name) |
| VehicleDebugInfo.cpp:414,438,463 | TextBuffer[256] via vsprintf | szRejectionReason/szUpdateReason (varargs) |
| VehicleDebugInfo.cpp:416,440,465 | m_szRejectionReason/m_szUpdateReason | **Double-format**: TextBuffer may contain % from reason string |
| CloudManager.cpp:1329 | CloudRequestNode::m_szCloudPath (64 bytes, CloudManager.h:325-326) | szCloudFilePath (caller-supplied cloud path) |
| commands_network.cpp:357-373 | Static netLog::MAX_LOG_STRING buffer | vsprintf(BufferForNetworkLogOutput, logText, args) - currently constant formats only (latent) |

**Fix:** Replace every formatf(dst, src) with formatf(dst, sizeof(dst), " %s\, src); audit formatf overloads to make no-size form impossible for non-literal formats; route VehicleDebugInfo through sized overload; delete 3-arg unsized overload entirely.

---
### F-04 HIGH - GLB/glTF Loader Accepts Malformed Assets
**Files:** AG3dC++/vendor/tinygltf/tiny_gltf.cpp (and tiny_gltf.h)

**Defects:**
1. :73 - nlohmann::json::parse(jsonStr) no try/catch. Malformed JSON throws -> unhandled -> terminate/DoS.
2. :248,275,299,319 - gltf.bufferViews[X.bufferView] where X.bufferView is int, defaults to -1, never validated. vector::operator[] with -1 or >= size = UB -> OOB read. Same for gltf.buffers[view.buffer].
3. :258,280,304,323 - vector::reserve(accessor.count) with count from JSON (attacker sets 0x7FFFFFFF) -> ~24GB allocation -> bad_alloc/OOM. count never checked against buffer-view byte length.
4. No componentType validation; byteOffset/byteStride added to buffer offsets without checking against bufferView.byteLength/buffer.data size.
5. ReadVec3/ReadVec4 on absent/short arrays throw std::out_of_range uncaught.
6. LoadGLB trusts magic via reinterpret_cast<const uint32_t*> (unaligned-read UB, benign on x86 but formally UB).

**Fix:** Wrap load in try/catch; validate every index (bufferView, buffer, accessor) against vector size and reject <0; require accessor.count <= (bufferView.byteLength - byteOffset) / (componentSize * componentCount); cap totals (e.g., 2M elements); validate componentType in {5120..5126}, type in {SCALAR..MAT4}; check byteOffset + stride*(count-1) + elemSize <= byteLength; catch std::out_of_range.

**Impact:** Crash/DoS of any client/tool importing hostile GLB; potential heap OOB read. Not silent RCE (no write primitive), but hard memory-safety defect in mod-reachable content path.

---
### F-05 HIGH - OBJ/AGMAT Importer Memory-Safety Defects
**Files:** AG3dC++/src/Assets/ModelImporter.cpp

**Defects:**
1. :52 - mesh.indices.push_back(vi[i] - 1); with vi[i] from strtol-family parsing. vi[i] == 0 -> 0xFFFFFFFF (wrap); huge indices -> OOB in consumer. **No vi[i] >= 1 && vi[i] <= vertexCount check.**
2. :52 region - Only f %d %d %d (position-only) face grammar parsed; f v/vt v/vt v/vt never matches -> textured faces silently dropped; partial matches construct ragged index triples.
3. LoadAGMAT (:140-148): int count; f >> count; outCtx.subMaterials.resize(static_cast<size_t>(count)); - negative count -> huge size_t -> bad_alloc/length_error (crash). No sanity cap, no per-field bounds checks against remaining file size.
4. .agmat/.agproj inputs not validated beyond magic/version; no size cap before allocation (ProjectSerializer is exception - see F-15 note).

**Fix:** Clamp/validate every index (0 <= idx && idx < vertexCount) before storing; parse v/vt(/vn) forms properly; reject count < 0 || count > kMaxMaterials; wrap parse loops in checked cursor; catch bad_alloc/out_of_range at API boundary and report failure.

---
### F-06 MEDIUM-HIGH - Path Traversal & Oversized Fixed-Buffer Copies in Cloud/UGC Paths
**Files:** game/network/Cloud/UserContentManager.cpp:2705-2734,3888,2899-2903,3567; game/network/Cloud/CloudManager.cpp:1308,1329 (CloudManager.h:325-326); SocialClubFeed.cpp:746

**Defects:**
1. GetAbsPathFromRelPath concatenates server-supplied szRelPath into /members/<service>/<id>/<relpath> with **no normalization and no .. filtering**. Malicious cloud response with ../../.. escapes member namespace.
2. snprintf(szFileName, kMAX_PATH, " common:/data/ugc/%s.ugc\, m_DataRequests[nIndex].m_szLocalPath) - m_szLocalPath from server-side UGC metadata. .. preserved -> file written outside common:/data/ugc/ if VFS resolves dot segments. Same pattern at :2899, :2903, :3567, :3571, :3613, :3789, :3963, :4047.
3. CloudManager.cpp:1329 + CloudManager.h:325-326 - formatf(pNode->m_szCloudPath, szCloudFilePath) into char m_szCloudPath[64] **no size** -> cloud path >63 chars corrupts adjacent CloudRequestNode fields. :2490/:2646 same issue into char szFullMemberPath[RAGE_MAX_PATH].
4. SocialClubFeed.cpp:746 - formatf(buffer, \../all/non_final/feed_gta5_%s%s.json\, ...) embeds ../ in path template itself.

**Fix:** Single sanitizer: reject any relative path containing .., leading /, drive letters, or \\; normalize and verify final path stays under intended root (_fullpath/PathCchCanonicalize + prefix check); use bounded copies everywhere (snprintf with explicit size / sized formatf); treat every server-supplied path component as hostile.

---
### F-07 MEDIUM - Plaintext HTTP for Auth/Registration/Telemetry
**Files:** HttpUpload.cpp:1013,1015,2503,2506; savegame_queued_operations.cpp:5400

**Endpoints:**
- http://mls.rockstargames.com:443/auth - **HTTP on port 443** (TLS port served in cleartext); port 7777 variant.
- http://stage-rockstarsociety.gamespy.com/.../registercdkey.aspx and production http://socialclub.rockstargames.com/.../registercdkey.aspx - **CD-key registration over cleartext HTTP** (CD key = game activation secret).
- http://global.llp.lldns.net:8080/post/raw - photo/screenshot upload staging.

**Impact:** Passive/active MITM captures CD keys and registration tokens, swaps responses. Combined with F-12 (CRC-based integrity), nothing detects tampering.

**Fix:** HTTPS-only; delete plaintext stage endpoints; if backend cannot do TLS, HMAC-sign payloads with per-session key established via TLS bootstrap - never ship CD keys over HTTP.

---
### F-08 MEDIUM - JSON Validator Recursion Unbounded (Stack Exhaustion)
**Files:** Othersource/src/dev_ng/rage/base/src/data/rson.cpp:2105-2500 (JsonValidator)

**Defect:** ValidateJson (called by RsonReader::ValidateJson :2487) is classic recursive-descent (ValidateDocument -> ValidateObject -> ValidateValue -> ValidateObject...) with **no depth counter**. Writer side (RsonWriter) *is* capped at 32 (rson.cpp:132,162,201) - reader was forgotten.

**Exposure:** Called on attacker-influenceable JSON: commands_datafile.cpp:1253,1290,1445,1479 (UGC mission/header JSON from cloud). ~10-50k nested [ (few KB) exhausts stack -> crash. Repeated validity probing = cheap remote DoS.

**Fix:** Add m_Depth to JsonValidator, increment in ValidateObject/ValidateArray, refuse > 32; convert recursion to explicit stack or cap input size before validating (e.g., reject > 1-4 MB for feeds). Fix ValidateJson(const char*, int) signedness: length > INT_MAX wraps negative -> m_End < m_Current -> every read succeeds at position 0.

---
### F-09 MEDIUM - datBitBuffer Bit-Count Arithmetic Overflows
**Files:** Othersource/src/dev_ng/rage/base/src/data/bitbuffer.cpp:169,275,296,384,390,427,603,609,751,759; bitbuffer.h:445-450

**Defect:** numBytes << 3 with int numBytes - if numBytes >= 2^28, wraps negative. CanReadBits(numBits) computes m_CursorPos + numBits <= GetBitLength() in **signed int** - negative bound passes, subsequent CopyBits runs with negative/huge count (heap OOB read/write).

**Exposure today limited:** Most call sites pass compile-time sizes. Wire-controlled size path (CScriptedGameEvent::m_SizeOfData) bounded by SIZEOF_DATA = 54*8 = 432 bytes (predicates evaluated in release). Treat as latent correctness/hardening defect.

**Fix:** Make bit-count math int64_t/uint32_t with explicit range checks; reject numBytes < 0 and numBytes > (INT32_MAX >> 3) in CanRead/WriteBytes/Read/WriteBytes/SkipBytes/Peek/PokeBits; add fuzz harness over datBitBuffer.

---
### F-10 MEDIUM - AssertVerify as Statement Silently Passes in Release
**Files:** NetworkTextChat.cpp:390 + class audit

**Pattern:** AssertVerify(x); used as assertion whose failure should abort operation. In release expands to (x) and statement discarded; code continues with failed precondition.

**Concrete:** NetworkTextChat.cpp:390 - AssertVerify(msg.Import(messageData.m_MessageData, messageData.m_MessageDataSize)); followed by pNetPlayer->SetRemoteTextChatFlags(msg.m_TextChatFlags); (:401) and use of msg.m_TextChatType. If Import fails (truncated/garbage peer packet), handler proceeds with uninitialized/garbage flag fields (gameplay-affecting, potentially used as indices).

**Audit needed:** All AssertVerify whose caller does not test result -> rewrite as if (!AssertVerify(cond)) { /* recover or return */ } or hard check if (!(cond)) { log; return; }. Related: gnetAssertf in PlayerCardDataParserHelper.cpp:77,83 - log-and-continue in release (covered in F-02).

---
### F-11 MEDIUM - Predictable Randomness for Network-Visible Values
**Files:** NetworkTelemetry.cpp:2448,6024,6109,6130; NetworkObjectMgr.cpp:286; NetworkPlayerMgr.cpp:671

**Defects:**
- mthRandom rand((int)fwTimer::GetSystemTimeInMilliseconds()) for telemetry sampling decisions.
- rand() for handle/id generation (handle += num_chars[rand() % ...]).

**Impact:** Millisecond-resolution time predictable to any peer and observers. Low impact individually (telemetry, handles), but pattern guarantees any future security-relevant use (session IDs, nonces, spawn indices) is predictable.

**Fix:** Route all randomness through CSPRNG (rand_s/BCryptGenRandom/RtlGenRandom or platform entropy); never seed from wall clock for network-visible values.

---
### F-12 MEDIUM - Integrity Checks Non-Cryptographic; Signed Content Not Signed
**Files:** ragesechashutility.h:14-24; dllnamecheckplugin.cpp:221; NetworkAssetVerifier.cpp; livep2pkeys.cpp; SocialClubFeed.cpp

**Defects:**
- crcHashString = Jenkins/CRC-style 32-bit hash with fixed basis 0x04c11db7. Length-extension and trivial collisions straightforward; not usable as authenticity check.
- DLL allow-listing by 32-bit CRC (dllnamecheckplugin.cpp:221) - attacker ships DLL with colliding name (or patches m_hash) -> bypass.
- NetworkAssetVerifier.cpp - all integrity decisions via CRC32 (GenerateFileCRC, m_StaticCRC, m_EnvironmentCRC, tunables CRCs). Detects corruption, **not tampering**: any modified asset/tunable can be re-CRCd by attacker.
- livep2pkeys.cpp - per-platform HMAC secret salts hardcoded in binary (sm_P2pKeySaltPs4/Xb1/...). Extractable from any shipped binary; obfuscation, not key secrecy. Same for AES savegame key (catalog cache F-14) and aes.h encryption of .sco.
- Cloud XML/JSON parsed without signature verification; TLS only barrier, and F-07 shows barrier absent for some endpoints.

**Fix:** Authenticode/sign tool verification for DLLs; HMAC-SHA256/Ed25519 manifests for assets (keys in HSM/KMS or per-title asymmetric signing); treat hardcoded symmetric keys as public; enforce TLS with pinning for all Live services; document which checks are detective vs preventive.

---
### F-13 MEDIUM - Scripts Unsigned; Combined with F-01 = RCE Chain
**Files:** Script load path (script.cpp/program.cpp), NetworkAssetVerifier.cpp

**Defect:** .sco/.agsc loaded without signature or hash allow-list step. Encryption (AES with key in binary, aes.h) = obfuscation only. Any mod/UGC pipeline letting player supply/substitute script hands attacker F-01 on a plate.

**Fix:** Sign scripts at build time; verify Ed25519/ECDSA signature over (magic || version || code || string heap) before scrProgram::Init; keep verify in engine, not mod SDK; revoke on key rotation. At minimum, hash-allowlist scripts shipped in title and refuse unsigned outside dev builds.

---
### F-14 MEDIUM - netCatalogCache Uses Same Unbounded LZ4 Pattern
**Files:** game/network/Shop/Catalog.cpp:2297-2300,2554

**Defect:** LZ4_decompress_fast(lz4data, dest, destinationSize) no source-length argument; psoSize from cached blob. Cache is AES-encrypted but key embedded (AES_KEY_ID_SAVEGAME), so crafted/replaced cache file = attacker input. LZ4 fast decoder reads past end of compressed buffer attempting to fill destinationSize.

**Fix:** LZ4_decompress_safe(src, dest, srcSize, destCapacity); validate decompressed size against cap before allocation; on failure, discard cache file and rebuild (fail-closed, never fail-open into parsing).

---
### F-15 LOW - Settings/Archive Deserialization Brittle
**Files:** EngineSettings.cpp:~246-291; ProjectSerializer.cpp:589-610

**Defects:**
- EngineSettings.cpp - every value parsed with std::stoi/std::stof **no try/catch**. Corrupted .agproj throws invalid_argument/out_of_range unwinding out of config-load -> process terminate. No range validation: negative/zero cascade_count, fps, shadows.max_distance, NaN dof_fstop flow into renderer.
- ProjectSerializer.cpp:589-610 - EngineSettings serialized as raw memcpy of POD struct. Embeds compiler padding into file format, not endian/word-size stable, silently tolerates struct layout drift between builds (stale .agproj valid but garbage). Section bounds checked (good), semantic sanity not.
- Contrast: SceneSerializer.cpp does this right (capped sizes, isfinite, strict remaining-bytes) - use as template.

**Fix:** Wrap settings parse in try/catch -> fall back to defaults + log; validate ranges per key (min/max tables); serialize settings field-by-field with explicit types/versioning (like SceneSerializer), not memcpy of struct.

---
### F-16 LOW - Debug/Diagnostic Format-String and Overflow Leftovers
**Files:** VehicleDebugInfo.cpp:414,438,463; commands_network.cpp:357-373

**Defects:**
- vsprintf(TextBuffer, ...) into char TextBuffer[256] - unbounded; one long gamertag/reason overflows stack slot.
- formatf(m_szRejectionReason, TextBuffer) - double formatting: % in formatted text reinterpreted (see F-03).
- vsprintf(BufferForNetworkLogOutput, logText, args) - latent; all current call sites pass constant formats (verified).
- NetworkDebug.cpp / NetworkBandwidthManager.cpp - same vsprintf shape in net-debug logging.

**Fix:** Replace with vsnprintf + explicit size; audit on every new call site.

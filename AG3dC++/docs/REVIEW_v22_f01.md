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

---
### F-17 LOW/INFO - Determinism Hazards Biting Networked Games
**Not memory safety, but break replay/lockstep:**
- Time-seeded randomness in gameplay-adjacent paths (F-11) - two clients launched same millisecond diverge.
- Wall-clock (fwTimer::GetSystemTimeInMilliseconds()) used in retransmit/telemetry - fine for telemetry, wrong if ever used for lockstep decisions.
- Replication quantizes floats - deterministic across x87/SSE if no x87 and -ffast-math-style contraction; one FMA difference = permanent drift.
- atMap/hash-map iteration order not specified across runs (hash seed) - never serialize or act on unordered iteration of replicated entities without stable sort (by net object id) first.

**Action:** Document determinism contract; add lockstep hash check (state hash per N frames) to detect drift early.

---
### F-18 INFO - Content Authenticity Chain Absent End-to-End
- .sco/.agsc: unsigned (F-13). Encryption (aes.h, key in binary) = obfuscation.
- .agproj/.agsc/.agpak: no signature; loader trusts structural validity only.
- Cloud XML/JSON: parsed, never signature-verified (SocialClubFeed.cpp, commands_datafile.cpp); integrity depends entirely on TLS - which F-07 shows is not universal.
- livep2pkeys.cpp salts: extractable from any shipped binary.
- CRC-based verification (F-12) detects corruption, not tampering.

**Net:** Attacker controlling any one of {asset, script, cloud response, update channel} is indistinguishable from game after respective check passes. Defense-in-depth requires real signatures (Ed25519) verified at load time with public key pinned in binary, and TLS 1.2+ with cert pinning on every service call.

---
## 2. DETERMINISM VIOLATIONS (Simulation Contract)

**Rules:** ENGINE_DOCS.md:143-149 (no rand()/time in simulation, all RNG via DeterministicRng with explicit seeding, ApproxEqual for float comparisons, fixed/substepped timestep).

### V1 HIGH - PCG Uses Private RNG Instead of DeterministicRng
**Files:** BuildingGenerator.cpp:100-127 (class Rng xorshift32) used throughout (:602-1189, :3529-3793). Maps seed 0 to 0x9E3779B9u (:102), whereas engine RNG maps 0 to 0x6D2B79F5u (AGMath.h:874-875). Same seed -> different streams in PCG vs gameplay.

**Fix:** Use ag3d::DeterministicRng from Core/Math/AGMath.h (or alias in PCG); keep one zero-seed convention; delete local Rng class and unused <random> include (BuildingGenerator.h:37).

### V2 MEDIUM - Stateless Hash Used Instead of DeterministicRng
**Files:** CityRoadGridGenerator.cpp:67-75 Hash01(seed ^ salt) (used at :813,821,897-1299) - deterministic and documented, but second randomness mechanism.

**Fix:** Accept and document as stateless deterministic hash in ENGINE_DOCS.md, or express through Hash32/HashCombine from AGMath.h:864-866.

### V3 MEDIUM - Four Duplicate DeterministicRng Classes
**Files:** Core/Math/AGMath.h:872-907, AI/AIMath.h:142-166, Environment/Atmosphere/AtmosphereMath.h:236-256, Gameplay/Weapons/GameplayMath.h:181-205. All implement same xorshift32 but different method sets (NextRange/NextInt only in AGMath; NextSignedFloat only in AI/Gameplay). The provided DeterministicRng is ambiguous; future divergence breaks cross-module determinism.

**Fix:** Consolidate to one definition in AGMath.h with union of helpers and using aliases in domain headers.

---
### V4 LOW - ApproxEqual Unused in Simulation
**Files:** AGMath.h:73 defines it; **zero call sites** in src/. Direct float comparisons in simulation: PlayerController.cpp:321 (input.moveForward != 0.0f), ActiveRagdoll.cpp:71 (m_tuning.gravity == 0.0f). These are input/tuning gates rather than computed-result comparisons, but guideline #4 not followed.

**Fix:** Adopt ApproxEqual for computed float predicates or narrow guideline to explicitly exempt input/config gates.

---
### V5 LOW - Timestep Precision
**Files:** Physics/Vehicles/VehicleHandling.cpp:11 uses hard-coded dt = 0.016f (" 60 FPS\) instead of 1.0f/60.0f (0.016666...), ~4% period error if used as simulation step.

**Fix:** Replace with shared fixed step (ENGINE_DOCS.md:149).

---
## 3. CRASH / SHUTDOWN DEFECTS

### S1 DEFECTIVE (FIXED) - whiteTexture Double Ownership -> Double-Free at Shutdown
**Files:** EditorApp.cpp:1170,1187,3400,12037,2038,1851

**Root cause:** textureCache (unordered_map<string, unique_ptr<Texture2D>>) owns every texture. CreateWhiteTexture() did whiteTexture.reset(CreateTexture(...)) wrapping cache-owned raw pointer in second unique_ptr. Shutdown(): textureCache.clear() (first delete) -> whiteTexture.reset() (second delete) -> 0xC0000374 heap corruption.

**Status:** **FIXED in current source** - whiteTexture changed to Texture2D* whiteTexture = nullptr; (non-owning alias, line 1187); CreateWhiteTexture() assigns raw pointer (line 3400); Shutdown() does whiteTexture = nullptr; (line 2066). Initialize-failure path also fixed.

**Corroboration:** Repo-wide grep for .reset(<expression>) found only :3400 - whiteTexture was the only aliased owner. Other texture aliases (foliageAtlas, grassBladeMaskAtlas, treeBark*, grassTexture/proceduralTerrainTexture) are plain raw pointers.

**Regression test needed:** Initialize -> Shutdown, and forced Initialize-failure path under ASan/_CrtSetDbgFlag.

---
### S2 MEDIUM - CreateTexture Mip Upload Trusts GetCopyableFootprints Without Bounds Validation
**Files:** EditorApp.cpp:4257-4259 (obtains footprints/rows/rowSizes/uploadSize); :4304-4315 writes uploadBytes + footprint.Offset + y*RowPitch for every mip **no check that Offset + RowPitch*mipHeight <= uploadSize**.

**Risk:** D3D12 normally guarantees this, but malformed driver/adapter or future layout change would smash upload heap and corrupt adjacent allocator metadata.

**Fix:** Validate each footprint (Offset, RowPitch >= mipWidth*4, end offset) against uploadSize before memcpy loop; fail cleanly.

---
### S3 LOW - Texture Decode Size Not Validated Before DownscaleRgba
**Files:** EditorApp.cpp:1683-1688 copies sourceWidth*sourceHeight*4 bytes from caller buffer; :1708 indexes it; :5641-5645 passes texture.pixels.data() with only width/height checked (:5628-5633) but **no check texture.pixels.size() == width*height*4**. LoadTexture (:4400, :4409) uses stbi_load (self-consistent), so not observed crash; packed assets could cause OOB reads.

**Fix:** Add size check before DownscaleRgba.

---
### S4 LOW - Unchecked Frame-Index / Particle-Count Writes
**Files:**
- EditorApp.cpp:12081-12082 - memcpy(frameCBMapped[frameIndex], &frame, sizeof(frame)); no frameIndex >= kFrameCount guard (unlike :8167, :9409, :9542). Today frameIndex from swapchain->GetCurrentBackBufferIndex() with kBackBufferCount = 2 matching kFrameCount = 2, so cannot fire - but add guard.
- EditorApp.cpp:13053-13055 - memcpy(sandParticleVertexMapped[frameIndex], ..., size*sizeof(MeshVertex)) relies on particle caps at :8821, :8853, :8947, :8968 rather than explicit vertexCount <= kMaxSandParticleVertices check against buffer created at :8591-8592. Arithmetic shows capacity sufficient (512*24 + 512*24 = 24576; dust billboards replace rather than add octahedra), but add assertion/clamp.
- EditorMain.cpp:1406-1409 - _snprintf_s(..., _TRUNCATE) returns -1 on truncation and result added to written; with 4096-byte buffer and written < sizeof(buffer)-400 guard no OOB today, but use non-truncating return convention or recompute written explicitly.
| 33.3 ms/frame (30 FPS) Series S | Not demonstrated; partial conflict | No automated 33.3 ms gate. Only CPU logs: EditorMain.cpp:1659-1673 (ui/submit/frame) and EditorApp.cpp:11560-11578 (RENDER breakdown). Website/index.html:146 says vague 30-60 FPS (RDNA 2 / 3.5). ReHumanLod.h:31 hard-codes 16.667 ms budget and ReHumanPanel.cpp:382,385 labels 60 fps budget - inconsistent with 33.3 ms Series S target (over-restrictive, not breach). ReHumanLod.cpp:36-66 estimates are planning numbers, not measurements (docs/REHUMAN.md:134-136,211-213). Recommend Series S / RDNA 3.5 capture asserting frameMs <= 33.3 and parameterize ReHuman budget per platform. |

---
## 5. PERF HOTSPOTS (Frame-Budget Risks)

Per-frame allocations / repeated work in 3D path:

1. EditorApp.cpp:11844-11882 - Every frame, for **every** entity, rebuilds world matrix, inverseWorld, and conservative AABB from 8 transformed corners, even for static entities. **Fix:** Dirty-flag per entity; reuse cached bounds.
2. EditorApp.cpp:11897 - LoadTexture((assetRoot / " Textures\ / \grass.bmp\).string(), 512) allocates fs::path + std::string + key string (LoadTexture key concat at :4393) every frame. Same pattern per entity at :12686-12688. **Fix:** Cache Texture2D* handle at load/resize time.
3. EditorApp.cpp:13445-13446 (std::vector<LineVertex> lines; reserve(512)), :12784-12785 (visibleBuildings.reserve(...)), :13509-13510 (visibleNodes.reserve(...)) - three heap allocations per frame for scratch containers. **Fix:** Hoist to reusable Impl members with clear().
4. EditorApp.cpp:13008-13055 - Up to ~15k MeshVertex push_backs + ~735 KB memcpy/frame for particles; plus std::sort of up to 512 dust particles at :13031-13041 recomputing squared distance in comparator (O(n log n) calls). **Fix:** Precompute key/distance once, sort indices, cap drawn dust by screen size.
5. EditorApp.cpp:12822-12828 - UploadBuildingLod() called **inside render loop** on LOD change; performs procedural mesh generation and D3D12 CreateCommittedResource (CreateMesh, :4415-4454) mid-frame. **Fix:** Pre-warm all LODs off render path or budget N uploads/frame.
6. EditorApp.cpp:7614-7638 - Camera-grid crossing rebuilds ~129x129 sand LOD patch with 5 SampleTerrainHeight calls/vertex (~83k samples) and new GPU buffers in one frame. **Fix:** Amortize across frames / reuse buffers.
7. EditorApp.cpp:11582-11605 - ReHuman Update() for every character every frame with result discarded (also section 3). **Fix:** Gate behind render flag or skip when not visible.
8. EditorMain.cpp:1684-1689 - std::getenv(\AG3D_QUIT_AFTER\) and std::atol every frame; cache once at startup. EditorMain.cpp:1646-1656 and EditorApp.cpp:11816-11820 issue multiple steady_clock::now() calls/frame for profiling; gate behind debug flag for release.
9. O(n^2) generation-time hitches: CityRoadGridGenerator.cpp:1200-1217 (restart-after-erase collinear cleanup), :155-168 IsSimplePolygon() edge-pair intersection, :180-190 ContainsPointOrBoundary() per candidate. For 4096-point boundaries ~16M edge tests. **Fix:** Sweep-line/spatial index.
10. EditorApp.cpp:8190-8199 - Foliage collider loop continues scanning all entities after count >= kMaxFoliageColliders (:8191 uses continue); use break. Minor.

**No measured evidence that 33.3 ms budget is met;** see Contract Violations table.

---
## 6. TODOS / DEAD CODE / STUBS

- ProjectSerializer.cpp:86-95 - Only TODO in src/: nine serialization sections (terrain chunks, model refs, interiors, map icons, buildings, road splines, vehicles, missions, audio) not written. Parameters commented out at :66-74 and archive.section_count = 0 at :79; saved .agproj silently loses all scene content.
- EditorApp.cpp:11599-11604 - Full ReHuman pose computed every frame and discarded ((void)pose at :11603); skinned rendering explicitly unwired (docs/REHUMAN.md:207-210). Either render it or gate update behind flag.
- BuildingGenerator.h:37 - #include <random> unused; generator uses own Rng (BuildingGenerator.cpp:100-127).
- EditorMain.cpp:5-8 - Stale v16 build-stamp comment in v21+ tree.
- World/Map/InteractiveWorldMap.cpp.new - Stray backup file in src/; not part of build, remove from source tree.
- ActiveRagdoll.cpp:42-43, PopulationSpawner.cpp:110, TaskFSM.cpp:134,149,166,193,211 - Unnamed/unused parameters; intentional no-ops but hide unimplemented behavior (e.g., dt not used by FSM, timing driven by m_substateSeconds elsewhere).
- EditorApp.cpp:249 (extra3.w " unused\), :6236 (void)debris;, :1589/:11613 one-shot static logging flags; InteractiveWorldMap.h:66 (height_unused); BuildingPBR.hlsl:50 (Extra2 unused by default); Terrain.hlsl:41 (FoliageParameters.w unused). Minor reserved-field/stub noise.
- EditorApp.cpp:8506, :10122, :11506, :11531 - LoadTexture(...) results discarded; deliberate texture prefetches but undocumented and indistinguishable from dead calls. Add PrefetchTexture() wrapper or comment.
- AGMath.h:73 - ApproxEqual() defined but **zero call sites** in src/ (see V4).

---
## 7. PRIORITY ACTIONS (Remediation Order)

### P0 (Ship-Blockers - Remote Memory Safety)
1. **F-01** - Script VM bounds (PC + native index). Small, mechanical, highest payoff.
2. **F-02** - LZ4/zlib input bounds in player-card path (+ F-14 same pattern).
3. **F-04** - GLB/glTF parse hardening (try/catch + index/size validation).
4. **F-03** - Mechanical replacement of every unsized formatf(dst, src) with sized formatf(dst, sizeof dst, " %s\, src); delete unsized overload so this cannot regress.
5. **F-07** - HTTPS everywhere; drop plaintext endpoints.

### P1 (Exploit-Adjacent / Robustness)
6. **F-08** - Add depth cap to JsonValidator.
7. **F-06** - Path sanitizer for UGC/cloud paths + size-bounded copies.
8. **F-05** - OBJ/AGMAT bounds checks.
9. **F-10** - Eliminate bare AssertVerify statements (grep \\bAssertVerify\\( not followed by if).
10. **F-12/F-13** - Start signing work (even single Ed25519 detached signature for .sco closes worst case).

### P2 (Hardening / Hygiene)
11. **F-09** - int64 bit math + fuzz datBitBuffer.
12. **F-11** - CSPRNG for network-visible values.
13. **F-15** - Settings serialization field-by-field with validation.
14. **F-16** - vsnprintf + explicit sizes in debug logging.

### P3 (Determinism / Contracts)
15. **V1** - Consolidate DeterministicRng and PCG Rng; fix zero-seed convention.
16. **V3** - Single DeterministicRng definition in AGMath.h with aliases.
17. **V5** - Replace hard-coded 0.016f with 1.0f/60.0f in VehicleHandling.cpp.
18. **Contract** - Fix Website index.html SM6.0+ to SM5.0; remove stale v16 build stamp EditorMain.cpp:5-8; convert monotonic taper assert to runtime validation.

### P4 (Perf)
19. Address top per-frame allocations/hitches (section 5) before re-measuring 33.3 ms target.
20. Add automated 33.3 ms frame budget gate (Series S / RDNA 3.5 capture) and parameterize ReHuman budget per platform.

---
## 8. SUGGESTED VERIFICATION FOR FIXES

- **Unit:** Fuzz datBitBuffer (LLVM libFuzzer target, harness = ReadBits/CopyBits/SkipBits with random numBits); fuzz JsonValidator with deep nesting; fuzz GLB loader with truncated/mutated accessors; fuzz CScriptedGameEvent::Handle with random m_SizeOfData.
- **Integration:** Send MsgPlayerCardSync with (a) inbufferSize < 3, (b) uncompressedBufferSize = 0xFFFF with short input, (c) valid header + trailing garbage; assert clean rejection each time.
- **Regression:** Initialize -> Shutdown + forced Initialize-failure path under ASan/_CrtSetDbgFlag for S1 double-free fix.
- **Determinism:** Cross-module seed parity test - same seed to AGMath::DeterministicRng, AI::DeterministicRng, Atmosphere::DeterministicRng, Gameplay::DeterministicRng, BuildingGenerator::Rng (after consolidation) produce identical streams.
- **Performance:** Series S / RDNA 3.5 capture with frameMs <= 33.3 assertion; ReHuman budget parameterized per platform.

---
## Appendix: Files Audited (src/)

**Headers (67):** Editor/Tools/WheelSlicer.h, Editor/Tools/ReHumanPanel.h, World/Terrain/TerrainSystem.h, World/Terrain/LandscapeWorldPartition.h, Audio/SoundManager.h, Assets/ModelImporter.h, Editor/EditorApp.h, Camera/GameplayCamera.h, Camera/CameraMath.h, Camera/CameraEffects.h, Editor/Main/EditorMain.h, Audio/v22/AudioV22.h, World/Streaming/WorldStreamer.h, World/Streaming/WorldMath.h, World/Streaming/SpatialOctree.h, Core/Spline/SpatialSpline.h, Core/SceneSerializer.h, Core/ProjectSerializer/ProjectSerializer.h, Renderer/D3D12Device.h, Core/RockstarCamera/RockstarCamera.h, Core/Math/EngineTypes.h, Core/Math/AGMath.h, Core/EngineSettings/EngineSettings.h, Environment/Atmosphere/WeatherSystem.h, Environment/Atmosphere/TimeCycle.h, Environment/Atmosphere/AtmosphereMath.h, PCG/CityRoadGridGenerator.h, PCG/BuildingGenerator.h, World/Foliage/ProceduralTreeGenerator.h, World/Foliage/ProceduralFoliageSystem.h, Characters/ReHuman/ReHumanTypes.h, Characters/ReHuman/ReHumanSkeleton.h, Characters/ReHuman/ReHumanSerializer.h, Characters/ReHuman/ReHumanPhysics.h, Characters/ReHuman/ReHumanMesh.h, Characters/ReHuman/ReHumanMaterials.h, Characters/ReHuman/ReHumanLod.h, Characters/ReHuman/ReHumanGroom.h, Characters/ReHuman/ReHumanCharacter.h, Characters/ReHuman/ReHumanAnimator.h, Core/EngineSettings/v22/QualityPresets.h, Physics/Water/WaterQuads.h, Physics/Water/WaterHeight.h, World/Map/InteractiveWorldMap.h, PCG/v22/StreetFurniture.h, PCG/v22/InteriorGenerator.h, PCG/v22/BridgeGenerator.h, Physics/Ragdoll/ActiveRagdoll.h, Physics/Water/Buoyancy.h, Shaders/SkyShaderSource.h, AI/v22/TrafficVehicle.h, PCG/v22c/PropLibrary.h, Physics/PropDestruction/PropDestruction.h, Physics/Vehicles/Suspension.h, Physics/Vehicles/VehicleDamage.h, Gameplay/Weapons/Weapon.h, Physics/Vehicles/VehicleHandling.h, World/Pathfinding/v22/GridNav.h, Physics/Water/v22/BuoyancyV22.h, Gameplay/Weapons/GameplayMath.h, Gameplay/Weapons/Explosion.h, AI/AIMath.h, Gameplay/Building/BaseBuilding.h, Gameplay/v22/PickupSpawner.h, Gameplay/v22/MissionRunner.h, PCG/v22b/DistrictTheming.h, PCG/v22b/CityStyleProfile.h, Gameplay/Weapons/v22/BallisticsV22.h, Gameplay/Weapons/v22/WeaponTuningV22.h, AI/Core/Perception.h, AI/Core/TaskFSM.h, Gameplay/Player/PlayerController.h, AI/Population/PopulationSpawner.h, AI/Population/RoadNetwork.h, Gameplay/Animation/ProceduralAnimator.h

**Sources (67):** Renderer/Renderer.cpp, Renderer/DebugLineBatcher.cpp, Camera/GameplayCamera.cpp, Camera/CameraEffects.cpp, World/Terrain/TerrainSystem.cpp, PCG/v22c/PropLibrary.cpp, Physics/Water/WaterQuads.cpp, Physics/Water/WaterHeight.cpp, AI/v22/TrafficVehicle.cpp, Assets/ModelImporter.cpp, Audio/SoundManager.cpp, PCG/CityRoadGridGenerator.cpp, PCG/BuildingGenerator.cpp, Gameplay/Weapons/Weapon.cpp, Core/Spline/SpatialSpline.cpp, Core/SceneSerializer.cpp, Gameplay/Building/BaseBuilding.cpp, World/Streaming/WorldStreamer.cpp, PCG/v22b/DistrictTheming.cpp, World/Streaming/SpatialOctree.cpp, PCG/v22b/CityStyleProfile.cpp, Editor/Tools/WheelSlicer.cpp, Editor/Tools/ReHumanPanel.cpp, Physics/Ragdoll/ActiveRagdoll.cpp, AI/Population/RoadNetwork.cpp, AI/Population/PopulationSpawner.cpp, Physics/Water/v22/BuoyancyV22.cpp, Physics/Water/Buoyancy.cpp, Audio/v22/AudioV22.cpp, PCG/v22/StreetFurniture.cpp, PCG/v22/InteriorGenerator.cpp, PCG/v22/BridgeGenerator.cpp, Gameplay/Weapons/v22/WeaponTuningV22.cpp, Gameplay/Weapons/v22/BallisticsV22.cpp, Gameplay/Weapons/Projectile.cpp, Gameplay/Weapons/Explosion.cpp, Core/RockstarCamera/RockstarCamera.cpp, AI/Core/TaskFSM.cpp, AI/Core/Perception.cpp, Gameplay/Animation/ProceduralAnimator.cpp, Editor/EditorApp.cpp, Physics/PropDestruction/PropDestruction.cpp, World/Foliage/ProceduralTreeGenerator.cpp, World/Foliage/ProceduralFoliageSystem.cpp, Editor/Main/EditorMain.cpp, Physics/Vehicles/VehicleHandling.cpp, Physics/Vehicles/VehicleDamage.cpp, Physics/Vehicles/Suspension.cpp, Gameplay/v22/PickupSpawner.cpp, Gameplay/v22/MissionRunner.cpp, World/Map/InteractiveWorldMap.cpp, World/Pathfinding/v22/GridNav.cpp, Core/ProjectSerializer/ProjectSerializer.cpp, Core/EngineSettings/EngineSettings.cpp, Gameplay/Player/PlayerController.cpp, Environment/Atmosphere/WeatherSystem.cpp, Environment/Atmosphere/TimeCycle.cpp, Characters/ReHuman/ReHumanTypes.cpp, Characters/ReHuman/ReHumanSkeleton.cpp, Characters/ReHuman/ReHumanSerializer.cpp, Characters/ReHuman/ReHumanPhysics.cpp, Characters/ReHuman/ReHumanMesh.cpp, Characters/ReHuman/ReHumanMaterials.cpp, Characters/ReHuman/ReHumanLod.cpp, Characters/ReHuman/ReHumanGroom.cpp, Characters/ReHuman/ReHumanCharacter.cpp, Characters/ReHuman/ReHumanAnimator.cpp, Core/EngineSettings/v22/QualityPresets.cpp

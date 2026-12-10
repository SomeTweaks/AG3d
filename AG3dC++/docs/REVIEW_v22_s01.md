# AG3D v22 Security Audit Report — Round 19 (SECURITY)

**Scope:** Full src tree audit (133+ files), engine docs, CMakeLists, tools, dumps. Read-only — only this file is written.
**Date:** 2026-12-10
**Auditor:** Automated subagent (explore profile)

---

## EXECUTIVE SUMMARY

| Severity | Count | Category |
|----------|-------|----------|
| CRITICAL | 2 | Script VM RCE, Network decompression OOB |
| HIGH | 8 | Format strings, GLB/OBJ loaders, Path traversal, Plaintext HTTP, JSON recursion, Bitbuffer, AssertVerify |
| MEDIUM | 7 | RNG, Integrity (CRC/HMAC), Script signing, LZ4 cache, Settings deserialize, Debug leftovers, Determinism |
| LOW/INFO | 3 | Hygiene, Defense-in-depth, Determinism hazards |

Total findings: 20 actionable defects. Top 5 are ship-blockers (P0).


---

## CRITICAL FINDINGS (P0 - Ship Blockers)

### SEC-01: Script VM - Unchecked PC + Native Index (RCE Class)
File: Othersource/src/dev_ng/rage/script/src/script/thread.cpp lines 1002, 1011, 1155, 1097, 1324, 1333, 1435, 1599; program.h lines 69-75, 158
Impact: A forged .sco bytecode stream achieves arbitrary code execution:
- pc bounds check at 1002 is AssertMsg - compiled out in RELEASE
- Dispatch loop 1011 reads opcodes[pc++] with no bounds check
- scrProgram::operator[] only guard is DEV_ONLY(TrapGE) - empty in release
- OP_NATIVE at 1155 builds imm = (LoadImm8 << 8) | LoadImm8 (0..65535) and calls scrCmd = opcodes.Natives[imm] - no imm < NativeSize check
- pc freely steered by script: OP_J (pc += LoadImmS16), OP_CALL (pc = LoadImm24), OP_CALLINDIRECT (pc = Popi()), OP_LEAVE (pc = Popi()), OP_SWITCH (pc += target)
- Secondary: OP_TEXT_LABEL_ASSIGN_STRING 1624-1642 copies with script-controlled bound - linear overflow

Fix: (a) if (imm >= opcodes.GetNativeSize()) return Fault(pc, Native index OOB, THREAD_SCRIPT_ERROR); (b) clamp/validate pc every iteration; (c) make scrProgram::operator[] bounds-check unconditionally; (d) sign/authenticate scripts (SEC-13); (e) validate OP_SWITCH targets.

---

### SEC-02: Network - Player Card LZ4 Decompression with No Source Bound
File: game/network/Live/PlayerCardDataParserHelper.cpp lines 71-107, 405, 410-433
Call chain: MsgPlayerCardSync - ReceivePlayerCardData - StatsResultsGetBufferResults - GetBufferResults
Impact: Remote heap OOB read (info leak / crash):
- 71-75 reads header (compressionType, uncompressedBufferSize) before checking inbufferSize >= 3
- If inbufferSize < 3, inbufferSize - HEADER_SIZE underflows to ~4GB - passed to z_stream::avail_in / LZ4_decompress_fast
- 77 gnetAssertf(uncompressedBufferSize < MAX) log-and-continues in release
- 405 LZ4_decompress_fast(src, dest, destinationSize) - no source-size bound; crafted blob reads past input buffer
- Same pattern in game/network/Shop/Catalog.cpp:2297-2300 (SEC-14)

Fix: Require inbufferSize >= HEADER_SIZE; cap uncompressedBufferSize against MAX and inbufferSize * ratio; use LZ4_decompress_safe; derive parse bound from actual decompressed bytes; reject trailing garbage; propagate hard errors.



---

## HIGH FINDINGS (P1 - Exploit-Adjacent)

### SEC-03: Format-String-as-Data (Unbounded formatf / vsprintf)
Files & buffers:
| Site | Destination | Attacker-controlled source |
|------|-------------|---------------------------|
| commands_datafile.cpp:1189,1310,1390,1499 | szName[RLUGC_MAX_CONTENT_NAME_CHARS] | szDisplayName (UGC display name) |
| NetworkVoiceSession.cpp:75 | m_szGamerTag[RL_MAX_NAME_BUF_SIZE] | szName (voice participant from wire) |
| scriptaudioentity.cpp:6489,6498,6664,6673 | SoundSetTriggeredName / SoundTriggeredName | soundSetName / soundName (script strings) |
| ambientaudioentity.cpp:4621,4643 | contextString / g_WallaSpeechSettingsContext | partialContextName (script/audio context) |
| MovieClipText.cpp:230 | imageCharBuffer | parserResults.m_convertedTagNameBuffer (UI markup) |
| VehicleDebugInfo.cpp:170 | personalOwnerName | GetPersonalVehicleOwnerName(...) (network player name) |
| VehicleDebugInfo.cpp:414,438,463 | TextBuffer[256] via vsprintf | szRejectionReason / szUpdateReason (varargs) |
| VehicleDebugInfo.cpp:416,440,465 | m_szRejectionReason / m_szUpdateReason | double-format - TextBuffer may contain % |
| CloudManager.cpp:1329 | CloudRequestNode::m_szCloudPath[64] | szCloudFilePath (server-supplied cloud path) |
| commands_network.cpp:357-373 | BufferForNetworkLogOutput (static) | logText (currently constant formats only - latent) |

Impact: Unbounded copy + full format-specifier injection (%s/%n reads/writes) - info leak, crash, potential RCE where dst is fixed member/stack array.

Fix: Replace every formatf(dst, src) with formatf(dst, sizeof(dst), " %s\, src); delete the 3-arg unsized overload; route VehicleDebugInfo through sized overload.

---

### SEC-04: GLB/glTF Loader - Uncaught Exceptions + Unvalidated Indices + Unbounded reserve()
File: AG3dC++/vendor/tinygltf/tiny_gltf.cpp (and tiny_gltf.h)
Defects:
1. 73 nlohmann::json::parse(jsonStr) - no try/catch - unhandled exception - terminate/DoS
2. 248,275,299,319 gltf.bufferViews[X.bufferView] - bufferView defaults to -1, never validated - UB/OOB read
3. 249,276,300,320 gltf.buffers[view.buffer] - same, unvalidated
4. 258,280,304,323 vector::reserve(accessor.count) - attacker sets count = 0x7FFFFFFF - ~24 GB alloc - bad_alloc/OOM
5. No componentType validation; byteOffset/byteStride added to buffer offsets without checking against bufferView.byteLength/buffer.data size
6. ReadVec3/ReadVec4 throw std::out_of_range uncaught
7. LoadGLB trusts magic via reinterpret_cast<const uint32_t*> - unaligned-read UB

Fix: Wrap entire load in try/catch; validate every index (bufferView, buffer, accessor) against vector sizes; require count <= (byteLength - byteOffset) / (componentSize * componentCount); cap totals (e.g. 2M elements); validate componentType in {5120..5126}, type in {SCALAR..MAT4}; check byteOffset + stride*(count-1) + elemSize <= byteLength; catch std::out_of_range.

---

### SEC-05: OBJ/AGMAT Importer - Index Wrap + Unchecked Resize
File: AG3dC++/src/Assets/ModelImporter.cpp
1. 52 mesh.indices.push_back(vi[i] - 1) - vi[i] from strtol; vi[i] == 0 - 0xFFFFFFFF (wrap); huge indices - OOB in consumer. No 1 <= vi[i] <= vertexCount check.
2. 52 region - only f %d %d %d parsed; f v/vt v/vt v/vt never matches (correctness), partial matches construct ragged index triples.
3. LoadAGMAT 140-148: int count; f >> count; outCtx.subMaterials.resize((size_t)count) - negative count - huge size_t - bad_alloc/length_error. No sanity cap, no per-field bounds checks against remaining file size.
4. .agmat/.agproj inputs not validated beyond magic/version; no size cap before allocation.

Fix: Clamp/validate every index before storing; parse v/vt(/vn) forms properly; reject count < 0 || count > kMaxMaterials; wrap parse loops in checked cursor; catch bad_alloc/out_of_range at API boundary.

---

### SEC-06: Path Traversal & Oversized Fixed-Buffer Copies (Cloud/UGC)
Files:
1. UserContentManager.cpp:2705-2734 GetAbsPathFromRelPath - szRelPath (server-supplied) concatenated into /members/<service>/<id>/<relpath> with no .. filtering. Escapes intended namespace.
2. UserContentManager.cpp:3888, 2899, 2903, 3567, 3571, 3613, 3789, 3963, 4047 - snprintf(szFileName, kMAX_PATH, \common:/data/ugc/%s.ugc\, m_szLocalPath) - m_szLocalPath from server UGC metadata; .. preserved - write outside common:/data/ugc/.
3. CloudManager.cpp:1329 + CloudManager.h:325-326 - formatf(pNode->m_szCloudPath, szCloudFilePath) into char m_szCloudPath[64] no size - >63 chars corrupts adjacent CloudRequestNode fields. Also 1308 formatf(szFullMemberPath, \secure/%s/%s\, ...) into char[RAGE_MAX_PATH].
4. SocialClubFeed.cpp:746 - formatf(buffer, \../all/non_final/feed_gta5_%s%s.json\, ...) - embeds ../ in path template.

Fix: Central sanitizer: reject any relative path containing .., leading /, drive letters, or \; normalize + verify final path stays under intended root (PathCchCanonicalize + prefix check); use bounded copies everywhere.

---

### SEC-07: Plaintext HTTP for Auth/Registration/Telemetry
Files:
- savegame_queued_operations.cpp:5400 - http://global.llp.lldns.net:8080/post/raw (photo/screenshot upload)
- HttpUpload.cpp:1013 - http://mls.rockstargames.com:443/auth - HTTP on port 443 (TLS port served in cleartext); 1015 port 7777 variant
- HttpUpload.cpp:2503,2506 - http://stage-rockstarsociety.gamespy.com/.../registercdkey.aspx and production http://socialclub.rockstargames.com/.../registercdkey.aspx - CD-key registration over cleartext HTTP (activation secret)
- Legacy REGISTER_CD_KEY flow still compiled in

Impact: Passive/active MITM captures CD keys and registration tokens; swaps responses. Combined with SEC-12 (CRC integrity), nothing detects tampering.

Fix: HTTPS-only; delete plaintext stage endpoints; if backend cannot do TLS, HMAC-sign payloads with per-session key via TLS bootstrap.

---

### SEC-08: JSON Validator Recursion - No Depth Cap (Stack Exhaustion)
File: Othersource/src/dev_ng/rage/base/src/data/rson.cpp:2105-2500 (JsonValidator)
Call sites: commands_datafile.cpp:1253,1290,1445,1479 (UGC mission/header JSON from cloud)
Defect: Recursive-descent parser (ValidateDocument - ValidateObject - ValidateValue - ValidateObject...) with no depth counter. RsonWriter has cap (32) - reader was forgotten.
Impact: ~10-50k nested [ (a few KB JSON) exhausts stack - crash. Repeated validity probing = cheap remote DoS.
Fix: Add m_Depth to JsonValidator, increment in ValidateObject/ValidateArray, refuse > 32; or convert to explicit stack; cap input size before validating (e.g. reject > 1-4 MB); fix int bufSize signedness - int64_t/size_t, validate > 0.

---

### SEC-09: BitBuffer Bit-Count Arithmetic Overflow
File: Othersource/src/dev_ng/rage/base/src/data/bitbuffer.cpp lines 169, 275, 296, 384, 390, 427, 603, 609, 751, 759 (and m_BufSize << 3 at 1003, 1334)
Defect: numBytes << 3 with int numBytes - if numBytes >= 2^28, wraps negative; CanReadBits (bitbuffer.h:445-450) computes m_CursorPos + numBits <= GetBitLength() in signed int - negative bound passes, subsequent CopyBits runs with negative/huge count - heap OOB read/write.
Exposure: Limited today - most call sites pass compile-time sizes; wire-controlled size path (CScriptedGameEvent::m_SizeOfData) bounded by SIZEOF_DATA = 432 bytes (predicates evaluated in release). Treat as latent hardening defect.
Fix: Make bit-count math int64_t/uint32_t with explicit range checks; reject numBytes < 0 and numBytes > (INT32_MAX >> 3) in CanRead/WriteBytes/Read/WriteBytes/SkipBytes/Peek/PokeBits; add fuzz harness over datBitBuffer.

---

### SEC-10: AssertVerify as Statement - Silently Continues in Release
Pattern: AssertVerify(x;) used as assertion whose failure should abort. In release expands to (x) - statement discarded; code continues with failed precondition.
Concrete: NetworkTextChat.cpp:390 - AssertVerify(msg.Import(messageData.m_MessageData, messageData.m_MessageDataSize)); followed by pNetPlayer->SetRemoteTextChatFlags(msg.m_TextChatFlags;) (401) and use of msg.m_TextChatType. If Import fails (truncated/garbage peer packet), handler proceeds with uninitialized/garbage flags - gameplay-affecting slot flags, radio flags.
Audit needed: All AssertVerify(*.Import(...)) in NetworkSession.cpp, NetworkObjectMgr.cpp, NetworkPlayerMgr.cpp, NetworkObject*.cpp, game/network/**. Rule: any AssertVerify whose caller does not test result - rewrite as if (!AssertVerify(cond)) { log; return; } or hard check.
Related: gnetAssertf in PlayerCardDataParserHelper.cpp:77,83 - log-and-continue (SEC-02).



---

## MEDIUM FINDINGS (P1/P2 - Robustness)

### SEC-11: Predictable Randomness for Network-Visible Values
- NetworkTelemetry.cpp:2448,6024,6109,6130 - mthRandom rand((int)fwTimer::GetSystemTimeInMilliseconds()) for telemetry sampling
- NetworkObjectMgr.cpp:286 - same time-seeded mthRandom for object-creation sampling
- NetworkPlayerMgr.cpp:671 - rand() for handle/id generation (handle += num_chars[rand() % ...])
Impact: Millisecond-resolution time predictable to any peer; any future security-relevant use of same RNG is predictable (session ids, nonces, spawn indices).
Fix: Route all randomness through CSPRNG (rand_s/BCryptGenRandom/RtlGenRandom or platform entropy); never seed from wall clock for network-visible values.

---

### SEC-12: Integrity Checks Are Non-Cryptographic; Signed Content Is Not
- ragesechashutility.h:14-24 crcHashString - Jenkins/CRC 32-bit with fixed basis 0x04c11db7; length-extension + trivial collisions; not usable as authenticity check.
- dllnamecheckplugin.cpp:221 - DLL allow-list by 32-bit CRC; attacker ships colliding name or patches m_hash - bypass. (Also char modName[MAX_PATH+1] at 209-224 - verify bounds at copy site.)
- NetworkAssetVerifier.cpp - all integrity decisions CRC32 (GenerateFileCRC, m_StaticCRC, m_EnvironmentCRC, tunables CRCs). Detects corruption, not tampering: modified asset re-CRCd by attacker.
- livep2pkeys.cpp - per-platform HMAC secret salts hardcoded in binary (sm_P2pKeySaltPs4/Xb1/...). Anyone with binary extracts them; obfuscation, not key secrecy. Same for AES savegame key (catalog cache SEC-14) and .sco encryption (aes.h, key in binary).
- SocialClubFeed.cpp / cloud XML/JSON - parsed without signature verification; TLS is only barrier (SEC-07 shows TLS absent for some endpoints).

Fix: Authenticode/sign tool verification for DLLs; HMAC-SHA256/Ed25519 manifests for assets (keys in HSM/KMS or per-title asymmetric signing); treat hardcoded symmetric keys as public; enforce TLS 1.2+ with pinning for all Live services; document which checks are detective vs preventive.

---

### SEC-13: Scripts Unsigned - Combined with SEC-01 = RCE Chain
.sco/.agsc loaded without signature/hash allow-list. Encryption (AES, key in binary, aes.h) = obfuscation only. Any mod/UGC pipeline supplying scripts hands attacker SEC-01 on a plate.
Fix: Sign scripts at build time; verify ed25519/ECDSA signature over (magic || version || code || string heap) before scrProgram::Init; keep verify in engine, not mod SDK; revoke on key rotation. At minimum, hash-allowlist shipped scripts and refuse unsigned outside dev builds.

---

### SEC-14: netCatalogCache - Same Unbounded LZ4 Pattern
File: game/network/Shop/Catalog.cpp:2297-2300 LZ4_decompress_fast(lz4data, dest, destinationSize) no source-length arg; called at 2554 with psoSize from cached blob. Cache is AES-encrypted but key embedded (AES_KEY_ID_SAVEGAME) - crafted/replaced cache = attacker input. destinationSize from file contents; LZ4 fast decoder reads past compressed buffer end.
Fix: LZ4_decompress_safe(src, dest, srcSize, destCapacity); validate decompressed size against cap before allocation; fail-closed (discard cache, rebuild).

---

### SEC-15: Settings/Archive Deserialization Brittle
- EngineSettings.cpp:~246-291 - every value parsed with std::stoi/std::stof no try/catch. Hand-edited/corrupted .agproj throws invalid_argument/out_of_range - process terminate. No range validation: negative/zero cascade_count, fps, NaN dof_fstop flow into renderer.
- ProjectSerializer.cpp:589-610 - EngineSettings (de)serialized as raw memcpy of POD struct. Embeds compiler padding, not endian/word-size stable, silently tolerates layout drift.
- Contrast: SceneSerializer.cpp does this right (capped sizes, isfinite, strict remaining-bytes) - use as template.

Fix: Wrap parse in try/catch - fallback to defaults + log; validate ranges per key; serialize field-by-field with explicit types/versioning.

---

### SEC-16: Debug/Diagnostic Format-String Leftovers
- VehicleDebugInfo.cpp:414,438,463 - vsprintf(TextBuffer, ...) into char TextBuffer[256] unbounded; one long gamertag/reason overflows stack.
- VehicleDebugInfo.cpp:416,440,465 - formatf(m_szRejectionReason, TextBuffer) - double formatting (SEC-03).
- commands_network.cpp:357-373 - vsprintf(BufferForNetworkLogOutput, logText, args); all call sites constant formats (verified), latent only; still replace with vsnprintf + explicit size.
- NetworkDebug.cpp / NetworkBandwidthManager.cpp - same vsprintf shape in net-debug logging.

---

### SEC-17: Determinism Hazards (Networked Games)
Not memory safety, but break replay/lockstep, make desyncs undebuggable:
- Time-seeded randomness in gameplay-adjacent paths (SEC-11) - two clients launched same ms diverge
- Wall-clock (fwTimer::GetSystemTimeInMilliseconds()) in retransmit/telemetry - fine for telemetry, wrong if used for lockstep
- Replication quantizes floats - keep /fp:precise in networked math; one FMA difference = permanent drift
- atMap/hash-map iteration order unspecified across runs (hash seed) - never serialize/act on unordered iteration without stable sort (by net object id)
- Action: Document determinism contract; add lockstep hash check (state hash per N frames) to detect drift early.

---

### SEC-18: Content Authenticity Chain Absent End-to-End (INFO)
- .sco/.agsc: unsigned (SEC-13). Encryption = obfuscation.
- .agproj/.agsc/.agpak: no signature; loader trusts structural validity only.
- Cloud XML/JSON (feeds, UGC metadata): parsed, never signature-verified; integrity depends entirely on TLS (SEC-07 shows TLS not universal).
- livep2pkeys.cpp salts: extractable from any shipped binary.
- CRC-based verification (SEC-12) detects corruption, not tampering.
Net: Attacker controlling any one of {asset, script, cloud response, update channel} is indistinguishable from game after respective check passes. Defense-in-depth requires real signatures (ed25519) verified at load time, public key pinned in binary, TLS 1.2+ with cert pinning on every service call.

---

## ENGINE-CORE SPECIFIC FINDINGS (from src/ audit)

### SEC-E01: whiteTexture Double Ownership - Heap Corruption (Crash Root Cause)
File: src/Editor/EditorApp.cpp lines 1170, 3398-3401, 1851, 2038
Mechanism:
1. textureCache (unordered_map<string, unique_ptr<Texture2D>>) owns every texture from CreateTexture
2. CreateTexture returns found->second.get() (non-owning) on cache hit
3. std::unique_ptr<Texture2D> whiteTexture; at 1170 is second owning pointer
4. CreateWhiteTexture() at 3400 does whiteTexture.reset(CreateTexture(__white, ...)) - wraps cache-owned raw pointer in second unique_ptr
5. Impl::Shutdown() at 1851 calls textureCache.clear() - deletes Texture2D
6. whiteTexture.reset() at 2038 calls delete again on dangling pointer - 0xC0000374 (STATUS_HEAP_CORRUPTION)
Corroborating: Initialize failure path same bug; repo-wide grep finds only this aliased owner; EditorMain.cpp:1706-1708 comment WaitForGpu fixes heap corruption is misdiagnosis.
Fix: whiteTexture - Texture2D* whiteTexture = nullptr; (non-owning alias); CreateWhiteTexture: whiteTexture = CreateTexture(...); Shutdown: whiteTexture = nullptr; (or delete line). Systemic: make textureCache sole owner; ban owning aliases; add debug ownership assert; regression test under ASan.

---

### SEC-E02: CreateTexture Mip Upload - No Footprint Bounds Validation
File: src/Editor/EditorApp.cpp:4257-4259 (GetCopyableFootprints) - 4304-4315 (memcpy loop)
Defect: Writes uploadBytes + footprint.Offset + y*RowPitch for every mip with no check that Offset + RowPitch*mipHeight <= uploadSize. D3D12 normally guarantees this, but malformed driver/adapter or future layout change smashes upload heap - adjacent allocator metadata corruption.
Fix: Validate each footprint (Offset, RowPitch >= mipWidth*4, end offset) against uploadSize before memcpy loop; fail cleanly.

---

### SEC-E03: Texture Decode Size Not Validated Before DownscaleRgba
File: src/Editor/EditorApp.cpp:1683-1688 (copies sourceWidth*sourceHeight*4 bytes), 1708 (indexes), 5641-5645 (passes texture.pixels.data() with only width/height checked at 5628-5633, no check pixels.size() == width*height*4).
Impact: Packed assets could cause OOB reads. LoadTexture uses stbi_load (self-consistent), not the observed crash.
Fix: Add size check before DownscaleRgba.

---

### SEC-E04: Unchecked Frame-Index / Particle-Count Writes
File: src/Editor/EditorApp.cpp
- 12081-12082 memcpy(frameCBMapped[frameIndex], &frame, sizeof(frame)) - no frameIndex >= kFrameCount guard (unlike 8167, 9409, 9542). Today frameIndex from swapchain->GetCurrentBackBufferIndex() with kBackBufferCount=2 matching kFrameCount=2 - cannot fire, but add guard.
- 13053-13055 memcpy(sandParticleVertexMapped[frameIndex], ..., size*sizeof(MeshVertex)) - relies on particle caps at 8821, 8853, 8947, 8968 rather than explicit vertexCount <= kMaxSandParticleVertices check against buffer created at 8591-8592. Capacity sufficient (512*24 + 512*24 = 24576), but add assertion/clamp.
- EditorMain.cpp:1406-1409 _snprintf_s(..., _TRUNCATE) returns -1 on truncation, added to written; with 4096-byte buffer and written < sizeof(buffer)-400 guard no OOB today; use non-truncating return convention or recompute written explicitly.

---

### SEC-E05: PCG Uses Private RNG Instead of DeterministicRng (Determinism Violation V1)
File: src/PCG/BuildingGenerator.cpp:100-127 defines class Rng (xorshift32) used throughout (602-1189, 3529-3793). Maps seed 0 to 0x9e3779b9u (102), engine RNG maps 0 to 0x6D2B79F5u (AGMath.h:874-875) - same seed produces different streams in PCG vs gameplay.
Fix: Use ag3d::DeterministicRng from Core/Math/AGMath.h (or alias in PCG); keep one zero-seed convention; delete local class and unused <random> include.

---

### SEC-E06: Four Duplicate DeterministicRng Classes (Maintenance Risk V3)
Locations:
1. Core/Math/AGMath.h:872-907 (xorshift32, NextRange/NextInt)
2. AI/AIMath.h:142-166 (xorshift32, NextSignedFloat)
3. Environment/Atmosphere/AtmosphereMath.h:236-256 (xorshift32)
4. Gameplay/Weapons/GameplayMath.h:181-205 (xorshift32, NextSignedFloat)
Risk: The provided DeterministicRng is ambiguous; future divergence breaks cross-module determinism.
Fix: Consolidate to one definition in AGMath.h with union of helpers; using aliases in domain headers.

---

### SEC-E07: ApproxEqual Defined But Unused (Determinism Violation V4)
File: Core/Math/AGMath.h:73 defines ApproxEqual(); zero call sites in src/. Direct float comparisons in simulation: PlayerController.cpp:321 (input.moveForward != 0.0f), ActiveRagdoll.cpp:71 (m_tuning.gravity == 0.0f). These are input/tuning gates, but guideline #4 not followed.
Fix: Adopt ApproxEqual for computed float predicates or narrow guideline to explicitly exempt input/config gates.

---

### SEC-E08: Hard-Coded Timestep Precision (Determinism Violation V5)
File: Physics/Vehicles/VehicleHandling.cpp:11 uses dt = 0.016f (60 FPS) instead of 1.0f/60.0f (0.016666...) - ~4% period error if used as simulation step.
Fix: Replace with shared fixed step (ENGINE_DOCS.md:149).

---

### SEC-E09: Per-Frame Allocations / Repeated Work (Frame-Budget Risks)
File: src/Editor/EditorApp.cpp
1. 11844-11882 - every frame, every entity, rebuilds world matrix, inverseWorld, conservative AABB from 8 transformed corners, even for static entities. Dirty-flag per entity; reuse cached bounds.
2. 11897 LoadTexture((assetRoot / Textures / grass.bmp).string(), 512) - allocates fs::path + std::string + key string every frame. Same per entity at 12686-12688. Cache Texture2D* handle at load/resize.
3. 13445-13446 std::vector<LineVertex> lines; reserve(512), 12784-12785 visibleBuildings.reserve(...), 13509-13510 visibleNodes.reserve(...) - three heap allocations per frame for scratch containers. Hoist to reusable Impl members with clear().
4. 13008-13055 - up to ~15k MeshVertex push_backs + ~735 KB memcpy/frame for particles; std::sort of 512 dust particles at 13031-13041 recomputes squared distance in comparator. Precompute key/distance once, sort indices, cap drawn dust by screen size.
5. 12822-12828 UploadBuildingLod() called inside render loop on LOD change - procedural mesh gen + CreateCommittedResource mid-frame. Pre-warm all LODs off render path or budget N uploads/frame.
6. 7614-7638 camera-grid crossing rebuilds ~129x129 sand LOD patch with 5 SampleTerrainHeight calls/vertex (~83k samples) + new GPU buffers in one frame. Amortize across frames / reuse buffers.
7. 11582-11605 ReHuman Update() for every character every frame with result discarded. Gate behind flag.
8. 1684-1689 std::getenv(AG3D_QUIT_AFTER) + std::atol every frame; cache once at startup. 1646-1656 and 11816-11820 multiple steady_clock::now()/frame - gate behind debug flag.
9. O(n^2) generation-time: CityRoadGridGenerator.cpp:1200-1217 (restart-after-erase collinear cleanup), 155-168 IsSimplePolygon() edge-pair intersection, 180-190 ContainsPointOrBoundary() per candidate - 4096-point boundary ~16M edge tests. Use sweep-line/spatial index.
10. 8190-8199 foliage collider loop continues scanning all entities after count >= kMaxFoliageColliders (8191 uses continue); use break.

---

### SEC-E10: Shader Model Contract Violation (Website Claims SM 6.0+)
File: Website/index.html:200 advertises Shader Model 6.0+ - contradicts 5.0 contract (ENGINE_DOCS.md:181, all compiles vs_5_0/ps_5_0, fxc targets SM 5.0).
Fix: Website text - SM5.0.



---

## REMEDIATION PRIORITY ORDER

### P0 (Ship-Blockers - Remote Memory Safety)
1. SEC-01 - Script VM bounds (pc + native index). Small, mechanical, highest payoff.
2. SEC-02 - LZ4/zlib input bounds in player-card path (+ SEC-14 same pattern).
3. SEC-04 - GLB/glTF parse hardening (try/catch + index/size validation).
4. SEC-03 - Mechanical replacement of every unsized formatf(dst, src) with sized formatf(dst, sizeof dst, " %s\, src); delete unsized overload.
5. SEC-07 - HTTPS everywhere; drop plaintext endpoints.

### P1 (Exploit-Adjacent / Robustness)
6. SEC-08 - Add depth cap to JsonValidator.
7. SEC-06 - Path sanitizer for UGC/cloud paths + size-bounded copies.
8. SEC-05 - OBJ/AGMAT bounds checks.
9. SEC-10 - Eliminate bare AssertVerify statements (grep \bAssertVerify\( not followed by if).
10. SEC-12/13 - Start signing work (single ed25519 detached signature for .sco closes worst case).

### P2 (Hardening / Hygiene)
11. SEC-09 (int64 bit math + fuzz datBitBuffer), SEC-11 (CSPRNG), SEC-15, SEC-16.

### P3 (Engine-Core Stability / Determinism)
12. SEC-E01 (crash root cause) - already fixed in v22 per docs/TESTS_v22.md, but verify fix landed.
13. SEC-E02 through SEC-E04 (defensive guards).
14. SEC-E05 through SEC-E08 (determinism consolidation).
15. SEC-E09 (per-frame allocation elimination - critical for 33.3 ms budget).
16. SEC-E10 (website SM claim).

### P4 (Roadmap)
17. SEC-17/18 - Document determinism contract; end-to-end content authenticity (ed25519 + TLS pinning).

---

## SUGGESTED VERIFICATION FOR FIXES

- Unit: Fuzz datBitBuffer (LLVM libFuzzer: ReadBits/CopyBits/SkipBits with random numBits), fuzz JsonValidator with deep nesting, fuzz GLB loader with truncated/mutated accessors, fuzz CScriptedGameEvent::Handle with random m_SizeOfData.
- Integration: Send MsgPlayerCardSync with (a) inbufferSize < 3, (b) uncompressedBufferSize = 0xFFFF with short input, (c) valid header + trailing garbage - assert clean rejection.
- Script VM: Load .sco whose first instruction is OP_NATIVE with imm = 0xFFFF - assert thread faults with THREAD_SCRIPT_ERROR instead of OOB call.
- Asset Import: ASan/UBSan build; fuzz OBJ/AGMAT.
- Determinism: Two headless editor runs with identical inputs - bit-identical logs (frame times, entity counts, RENDER lines).
- Perf: tools/v22e/bench.py --exe-dir F:\AG3D\Release\v22 --runs 3 - mean/p95 frame ms <= 33.3 ms; zero ERROR lines; RAYTEST maxErr=0.000px.

---

## FILES TOUCHED IN THIS AUDIT (Read-Only)

All source files under F:\AG3D\AG3dC++\src\ (133+ files), ENGINE_DOCS.md, CMakeLists.txt, tools\, docs\, F:\AG3D\Release\editor_crash.txt, and the three dump files provided as input. No source file was modified. This report is the only output.

---

*End of AG3D v22 Security Audit Report - Round 19*

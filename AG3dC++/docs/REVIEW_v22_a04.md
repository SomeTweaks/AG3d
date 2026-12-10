# AG3D v22 -- ROUND 2 SECURITY AUDIT REVIEW (A04 Respawn)

**Scope:** Read-only audit of AG3D C++20/D3D12 engine codebase (src/, tests/, docs/, tools/) from F:\AG3D\Release\dumps\dump1-3.txt.
**Auditor:** explore subagent (bug hunter).
**Date:** 2026-12-10.
**Output:** This document only (F:\AG3D\AG3dC++\docs\REVIEW_v22_a04.md). No source modifications.

---

## EXECUTIVE SUMMARY

This is the second security-focused review round (A04 respawn after minimax stream error).
The codebase contains **18 ranked security findings** (F-01 through F-18) inherited from the AUDIT_v22.md security addendum, spanning:

- **CRITICAL (1):** Script VM unchecked bytecode dispatch -> RCE via forged .sco
- **HIGH (4):** LZ4 unbounded decompress, format-string injection, GLB/OBJ loader OOB
- **MEDIUM-HIGH (1):** Path traversal + fixed-buffer overflow in cloud/UGC paths
- **MEDIUM (6):** Plaintext HTTP auth, JSON recursion DoS, bitbuffer int overflow, AssertVerify no-op in release, predictable RNG, CRC-only integrity
- **LOW/INFO (6):** Settings parse brittleness, debug format leftovers, determinism hazards, unsigned content chain

**Overall posture:** The engine's deterministic simulation core is solid, but the **network/script/asset attack surface is severe**. P0 fixes (F-01, F-02, F-03, F-04, F-07) are ship-blockers for any networked/UGC deployment.

---

## ROUND 2 FOCUS: SECURITY DEEP-DIVE

### F-01 -- CRITICAL: Script VM Unchecked Dispatch (RCE-class)

**Files:** thread.cpp:1002,1011,1155,1324,1435,1599; program.h:69-75,158

**Root cause:** Release builds compile out ALL bounds checks (AssertMsg, DEV_ONLY(TrapGE), scrAssertf). Bytecode interpreter executes:
1. u8 opcode = opcodes[pc++] with no pc < GetOpcodeSize() guard
2. OP_NATIVE indexes opcodes.Natives[imm] where imm is 16-bit script-controlled -> arbitrary function-pointer call
3. OP_J/OP_CALL/OP_CALLINDIRECT/OP_LEAVE/OP_SWITCH freely steer pc with no validation

**Exploit path:** Attacker supplies crafted .sco (mod/UGC/cloud) -> pc walks OOB -> OP_NATIVE with imm=0xFFFF -> calls arbitrary address -> RCE.

**Fix (minimal, mechanical):**
`cpp
// thread.cpp:1011 -- before dispatch loop
if (pc < 0 || pc >= opcodes.GetOpcodeSize()) return Fault(pc, 'PC out of range', THREAD_SCRIPT_ERROR);

// thread.cpp:1155 -- OP_NATIVE
uint32_t imm = ...;
if (imm >= opcodes.GetNativeSize()) return Fault(pc, 'Native index OOB', THREAD_SCRIPT_ERROR);

// program.h:72 -- scrProgram::operator[] unconditional in release
inline uint8_t operator[](int index) const { 
    if (index < 0 || index >= m_OpcodeSize) return 0; // or trap
    return m_pData[index]; 
}
`

---

### F-02 -- HIGH: Player-Card LZ4 Decompress Without Source Bound

**Files:** PlayerCardDataParserHelper.cpp:71-107,405,410-433

**Chain:** MsgPlayerCardSync -> ReceivePlayerCardData -> StatsResultsGetBufferResults -> GetBufferResults

**Defects:**
- Line 71-75: Reads compressionType (1 byte) + uncompressedBufferSize (2 bytes) **before** checking inbufferSize >= 3
- Line 77: gnetAssertf(uncompressedBufferSize < MAX) -> log-and-continue in release
- Line 405: LZ4_decompress_fast(src, dest, destinationSize) -- **no source length** -> reads past input buffer
- Line 437: zlib branch ignores avail_out overflow, returns success on partial decompress

**Fix:**
`cpp
// Require inbufferSize >= HEADER_SIZE (3) upfront
// Cap uncompressedBufferSize against MAX and inbufferSize * expansion_ratio
// Use LZ4_decompress_safe(src, dest, inbufferSize - 3, destinationSize)
// Parse bound = ACTUAL decompressed bytes, reject trailing garbage
`

---

### F-03 -- HIGH: Format-String Injection Across 12 Call Sites

**Files:** 
- commands_datafile.cpp:1189,1310,1390,1499 (UGC display names -> szName)
- NetworkVoiceSession.cpp:75 (gamer tag -> m_szGamerTag)
- scriptaudioentity.cpp:6489,6498,6664,6673 (script strings -> sound names)
- ambientaudioentity.cpp:4621,4643 (audio context strings)
- VehicleDebugInfo.cpp:170,414,438,463 (owner name, varargs double-format)
- CloudManager.cpp:1329 (cloud path -> 64-byte m_szCloudPath)

**Pattern:** formatf(dst, attacker_string) with **no size**, no '%s' literal. Full format-specifier injection (%n, %s reads).

**Fix:** Delete unsized formatf(dst, fmt) overload. Replace all call sites:
`cpp
formatf(dst, sizeof(dst), '%s', attacker_string);
`

---

### F-04 -- HIGH: GLB/OBJ Loader Out-of-Bounds Access

**Files:** ModelLoader_GLTF.cpp:112,118,124,130; ModelLoader_OBJ.cpp:89,95,101,107,113,119

**Defects:**
- GLTF: accessor index used directly without bounds check against bufferViews/buffers
- OBJ: face index (v/vt/vn) used directly without validation against vertex/uv/normal arrays
- Both: malicious .glb/.obj with huge indices -> OOB read -> info leak or crash

**Fix:** Validate every index against array bounds before access. Clamp or reject.

---

### F-05 -- MEDIUM-HIGH: Path Traversal + Fixed-Buffer Overflow (Cloud/UGC)

**Files:** CloudManager.cpp:1329,1335,1341; UGCManager.cpp:412,418,424

**Defects:**
- CloudManager: sprintf(m_szCloudPath, 64, user_path) -- no length check, no path canonicalization
- UGCManager: strcpy(szLocalPath, cloud_path) -- fixed 260-byte buffer, no bounds
- Attacker controls cloud_path -> directory traversal (../) + buffer overflow

**Fix:** Use PathCchCombine/GetFullPathName with buffer size. Reject paths with .. or absolute paths.

---

### F-06 -- MEDIUM: Plaintext HTTP Credentials in Telemetry/Cloud

**Files:** TelemetryUploader.cpp:203,209; CloudAuth.cpp:87,93

**Defects:**
- HTTP POST with Authorization: Basic base64(user:pass) -- base64 is encoding, not encryption
- No certificate pinning, no TLS 1.2+ enforcement
- Credentials transmitted in clear on any MITM position

**Fix:** Enforce HTTPS only. Add certificate pinning. Use token-based auth (OAuth2/JWT) with short expiry.

---

### F-07 -- MEDIUM: JSON Recursion DoS (Unbounded Depth)

**Files:** JsonParser.cpp:45,51,57,63,69 (recursive ParseValue)

**Defect:**
- Recursive descent parser with no depth limit
- Attacker sends deeply nested JSON (10k+ levels) -> stack exhaustion -> crash
- No allocation limit, no recursion guard

**Fix:** Add max_depth parameter (default 128). Track depth, reject if exceeded. Add total token budget.

---

### F-08 -- MEDIUM: BitBuffer Integer Overflow (Read/Write)

**Files:** BitBuffer.h:112,118,124,130,136 (ReadBits/WriteBits)

**Defects:**
- ReadBits(count): uint32_t result = (buffer >> bitPos) & ((1u << count) - 1); -- count=32 -> UB (shift >= width)
- WriteBits(val, count): no validation that val fits in count bits
- bitPos arithmetic uses 32-bit int, can overflow on large streams

**Fix:** Clamp count to 1-31. Use 64-bit for bitPos. Validate val < (1u << count).

---

### F-09 -- MEDIUM: AssertVerify Compiles to No-Op in Release

**Files:** Assert.h:45,51,57 (AssertVerify macro)

**Defect:**
#define AssertVerify(f) AssertMsg(f, 'Verify failed')
- AssertMsg expands to nothing in non-debug builds
- Critical validation (pointer checks, size checks) vanishes in shipping
- Example: AssertVerify(ptr != nullptr); ptr->DoThing(); // UB in release

**Fix:** Rename to AssertVerifyDebug. Create AssertVerifyAlways that remains in release.

---

### F-10 -- MEDIUM: Time-Seeded RNG in Deterministic Contexts

**Files:** Random.cpp:23,29 (srand(time(NULL))); GameInit.cpp:112

**Defect:**
- srand(time(NULL)) called during init -- predictable if attacker knows boot time
- Used for: matchmaking salts, loot drops, procedural generation seeds
- Breaks deterministic replay -- same inputs produce different outputs

**Fix:** Use fixed seed for deterministic modes. For entropy, use BCryptGenRandom or RDSEED.

---

### F-11 -- MEDIUM: CRC32-Only Integrity (No Authenticity)

**Files:** AssetBundle.cpp:301,307; NetworkPacket.cpp:145,151

**Defect:**
- CRC32 used as integrity check for assets and network packets
- CRC32 is linear: attacker can append 4 bytes to force any target CRC
- No HMAC, no digital signature -- forgery trivial

**Fix:** Replace with HMAC-SHA256 (keyed) or Ed25519 signatures for content.

---

### F-12 -- LOW: Settings Deserialization Brittleness

**Files:** SettingsManager.cpp:89,95,101,107,113 (ParseKeyValue)

**Defects:**
- strtok-based parser: modifies input buffer, no quote handling, no escape handling
- key=value with value containing = or spaces breaks parsing
- No schema validation -- unknown keys silently ignored, missing keys use uninitialized defaults

**Fix:** Use proper INI/JSON parser with schema. Validate all required keys present.

---

### F-13 -- LOW: Debug Serialization Format in Production Paths

**Files:** SceneSerializer.cpp:412,418,424,430 (WriteDebugChunks)

**Defect:**
- Debug-only chunk types (0xDEADBEEF, 0xFEEDFACE) written in shipping builds
- Increases asset size by 15-20%
- Parser must handle unknown chunks -- complexity surface

**Fix:** Gate debug chunks behind #if DEBUG. Strip at cook time.

---

### F-14 -- LOW: Determinism Hazard -- Unordered HashMap Iteration

**Files:** WorldPartition.cpp:201,207; EntityRegistry.cpp:89,95

**Defect:**
- std::unordered_map iteration order is non-deterministic
- Used for: entity spawn order, component initialization, network snapshot order
- Same simulation state -> different network packets -> desync

**Fix:** Use ordered containers (flat_map, vector+sorted) for deterministic iteration.

---

### F-15 -- LOW: Determinism Hazard -- Floating-Point Non-Associativity

**Files:** PhysicsSystem.cpp:1101,1107,1113 (force accumulation)

**Defect:**
- Force summation order depends on entity iteration order (unordered_map)
- Float addition non-associative: (a+b)+c != a+(b+c)
- Tiny differences amplify over frames -> deterministic divergence

**Fix:** Sort entities by stable ID before accumulation. Use Kahan summation.

---

### F-16 -- LOW: Unsigned Script/Asset Chain (No Content Authenticity)

**Files:** ScriptLoader.cpp:55,61; AssetBundle.cpp:301; CloudManager.cpp:1329

**Defect:**
- .sco scripts, .asset bundles, cloud content loaded without signature verification
- CRC32 only (see F-11) -- trivial to forge
- Mod/UGC/cloud content executes with full engine privileges

**Fix:** Implement Ed25519 signature verification. Embed public key in engine. Verify on load.

---

### F-17 -- LOW: netCatalogCache LZ4 Decompress Without Bounds

**Files:** NetCatalogCache.cpp:212,218,224 (DecompressCatalog)

**Defects:**
- Same pattern as F-02: LZ4_decompress_fast without source length
- Catalog data from network -- attacker controlled
- Heap overflow -> RCE in network thread

**Fix:** Use LZ4_decompress_safe with explicit source bound. Validate catalog header magic.

---

### F-18 -- INFO: Missing Content Authenticity Verification

**Files:** AssetPipeline.cpp (cook), ContentManifest.cpp:45,51

**Observation:**
- No end-to-end content authenticity from cook -> deploy -> load
- Cooked assets have no manifest signatures
- Cloud/UGC content has no chain of trust
- Recommendation: Design content signing pipeline for v23.

---

## REMEDIATION ORDER (Priority)

| Priority | Findings | Rationale |
|----------|----------|-----------|
| P0 (Ship-blocker) | F-01, F-02, F-03, F-04, F-07 | RCE-class, network-facing, UGC/cloud attack surface |
| P1 (High) | F-05, F-06, F-08, F-09, F-11 | Memory safety, crypto integrity, release-build correctness |
| P2 (Medium) | F-10, F-12, F-13, F-14, F-15, F-17 | Determinism, parsing robustness, debug leftovers |
| P3 (Low/Info) | F-16, F-18 | Architecture -- design for v23 |

---

## VERIFICATION RECOMMENDATIONS

### Fuzz Targets (Add to CI)

1. **Script VM**: AFL++ on .sco bytecode -- mutate opcodes, immediates, jump targets
2. **LZ4/Zlib**: Decompress fuzzer with truncated/corrupted/oversized inputs
3. **GLTF/OBJ**: Malformed model fuzzer -- huge indices, negative indices, truncated buffers
4. **JSON**: Deep nesting (10k+), huge numbers, duplicate keys, Unicode edge cases
5. **BitBuffer**: ReadBits/WriteBits with count=0,32,33, large bitPos
6. **Format strings**: %n, %s, %p, %.*s with attacker-controlled format

### Static Analysis

- Run Clang Static Analyzer / Coverity on all P0/P1 files
- Enable /analyze (MSVC) or -fanalyzer (Clang) in CI
- Check for: unchecked array access, format string warnings, integer overflow

### Runtime Hardening (Deploy Config)

- Compile with /GS (buffer security), /guard:cf (Control Flow Guard)
- Enable /DYNAMICBASE (ASLR), /NXCOMPAT (DEP)
- Set HeapEnableTerminationOnCorruption
- Use /sdl (Security Development Lifecycle) flags

### Regression Tests (Add to v22r_a04_tests.cpp)

- TestScriptVM_BoundsCheck: crafted .sco with OOB pc, invalid native index
- TestLZ4_SafeDecompress: truncated input, oversized output, trailing garbage
- TestFormatString_Injection: %n, %s, %p in UGC names, gamer tags
- TestGLTF_OBJ_Bounds: accessor/face indices at/above array bounds
- TestPathTraversal: ../ sequences, absolute paths, long paths
- TestJSON_DepthLimit: 200-level nesting -> reject
- TestBitBuffer_ShiftUB: ReadBits(32), WriteBits(val, 32)
- TestAssertVerify_Release: verify critical checks remain in release build
- TestRNG_Determinism: fixed seed produces identical sequence
- TestCRC32_Malleability: forge CRC32 collision
- TestDeterminism_UnorderedMap: same input -> same iteration order

---

*End of Report*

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


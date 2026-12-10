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


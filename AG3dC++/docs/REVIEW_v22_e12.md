# AG3D v22 - PERF Round 5 Audit Report (E12)

**Scope:** `F:\AG3D\AG3dC++\src\` (all modules) + editor (`src\Editor\`), audited via the
three concatenated source dumps (`F:\AG3D\Release\dumps\dump1.txt`, `dump2.txt`, `dump3.txt`,
~149 000 lines / 7.9 MB, file inventory indexed first) plus on-disk sources for exact line numbers.
**Auditor:** Step 5 Preview (1B cap subagent, spawned by lead)
**Date:** 2026-12-10
**Deliverables:** `docs\REVIEW_v22_e12.md` (this file) + `v22r_e12_tests.cpp` (new)
**Rules honoured:** read-only audit, no source edits; every finding carries `path:line` and a fix plan.

Round order (per lead instructions): ROUND 1 = PERF (this is "round 5" of the perf track),
ROUND 2 = security, ROUND 3+ = correctness/memory/contract until exhausted.

> Severity: **C** = crash/UB/data loss, **M** = logic/measurement bug, **m** = hygiene/constant.
> Perf findings are rated by expected frame-time or allocation impact.

---

## ROUND 1 - PERFORMANCE (src\ + editor)


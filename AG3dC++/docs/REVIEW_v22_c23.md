# AG3D v22 Round-2 Gameplay + Security Audit Report

## Scope

Audit agent: Nemotron gameplay auditor. Read-only review of F:\AG3D\AG3dC++\src\Gameplay (all 21 source files, incl. v22), plus the security-audit addendum already captured in docs/AUDIT_v22.md. No source was modified. This report is the only documentation written, besides the new regression test v22r_c23_tests.cpp (repo root).

Files audited under src/Gameplay:
- Weapons/Weapon.h, Weapons/Weapon.cpp
- Weapons/Explosion.h, Weapons/Explosion.cpp
- Weapons/Projectile.h, Weapons/Projectile.cpp
- Weapons/GameplayMath.h
- Weapons/v22/WeaponTuningV22.h, Weapons/v22/WeaponTuningV22.cpp
- Weapons/v22/BallisticsV22.h, Weapons/v22/BallisticsV22.cpp
- v22/MissionRunner.h, v22/MissionRunner.cpp
- v22/PickupSpawner.h, v22/PickupSpawner.cpp
- Player/PlayerController.h, Player/PlayerController.cpp
- Animation/ProceduralAnimator.h, Animation/ProceduralAnimator.cpp
- Building/BaseBuilding.h

New regression test: F:\AG3D\AG3dC++\v22r_c23_tests.cpp (9 test groups, ~509 lines), covering Weapon/Explosion/Projectile, v22 WeaponSim determinism + snapshot round-trip, v22 Ballistics bounded pool + maxSpeed clamp, v22 MissionRunner determinism/event order/timeout/2-point spline, v22 PickupSpawner determinism/respawn/magnet/cap, PlayerController locomotion/headroom, ProceduralAnimator determinism.

## Round-2 Gameplay findings

All v22 gameplay modules (MissionRunner, PickupSpawner, WeaponTuningV22, BallisticsV22) were written to the shared v22 contract: C++20, no platform/D3D12/rand()/time()/static mutable state, fixed-timestep with bounded substeps, plain-public-data tuning, DeterministicRng only. They are deterministic and bit-identical across runs. Legacy GameplayWeapons (Weapon/Explosion/Projectile/GameplayMath) also use DeterministicRng and fixed timestep and pass their existing tests.

Defects found:
| File | Line | Severity | Finding |
|---|---|---|---|
| src/Gameplay/Weapons/Weapon.cpp | 105 | Low | Dead branch `if (m_reserveAmmo < 0)` inside CompleteReload. m_roundsInMagazine is always set via std::min(needed, reserve), so reserve can never be negative here; the `m_roundsInMagazine = capacity` (infinite-reserve) path is unreachable. Remove the dead branch. |
| src/Gameplay/Animation/ProceduralAnimator.cpp | 63 | High | `m_gait.timer += dt;` executed twice per Advance call (once at line 63, again inside AdvanceBiped/AdvanceQuadruped at line 77), doubling effective dt and corrupting gait frequency / progress. Remove the duplicate. |
| src/Gameplay/Animation/ProceduralAnimator.cpp | 64 | High | Operator-precedence bug: `fmod(m_gait.timer * m_isBiped ? freqA : freqB, 1.0f)` parses as `fmod((timer * isBiped ? freqA : freqB), 1)` ? the ternary binds looser than `*`, so for a quadruped (`isBiped == false`) the multiplier becomes 0.0f, making progress always 0 and freezing quadruped animation. Parenthesize: `fmod(timer * (isBiped ? freqA : freqB), 1.0f)`. |
| src/Gameplay/v22/PickupSpawner.cpp | 278 | Low | Hard-coded substep cap `steps < 8` instead of reading a tuning field (unlike MissionRunner/Ballistics which expose maxSubstepsPerFrame). Add `maxSubstepsPerFrame` to PickupSpawnerTuning and use it. |
| src/Gameplay/Building/BaseBuilding.h | 93 | Medium | Hard cap of 128 pieces (`pieceData[128]`) in the binary save format, and SaveBase/LoadBase perform file I/O, coupling the gameplay module to the platform. Consider removing the fixed cap or making it dynamic, and isolating file I/O behind an abstraction. |

No memory-safety, heap-corruption, or use-after-free defects were found in the audited Gameplay sources. All containers are bounds-checked, all pools are attempt-bounded, and all float math is guarded with kEpsilon / std::isfinite.



## Round-2 Security findings

The security audit addendum (captured in docs/AUDIT_v22.md, addendum dated 2026-12-09) reviewed game\network, game\security, game\script, plus asset/scene loaders in AG3dC++\src\Assets and src\Core, under a RELEASE build assumption where Assert/Trap/AssertVerify/gnetAssertf compile to no-ops or log-and-continue. Top findings:

| ID | Severity | Area | Finding | Location |
|---|---|---|---|---|
| F-01 | CRITICAL | Script VM | Bytecode interpreter never bounds-checks pc; OP_NATIVE indexes the native-function table with an unvalidated 16-bit immediate (0..65535) with no check against NativeSize, then calls it as a function pointer. Forged .sco yields out-of-bounds native call = RCE class. Every guard (AssertMsg, operator[] bounds) is DEV_ONLY and compiled out. | thread.cpp:1002,1011,1155; program.h:69-75,158 |
| F-02 | HIGH | Network / LZ4 | Player-card stat blob decompresses attacker data with LZ4_decompress_fast and no source-size bound, after reading the header before checking inbufferSize >= 3. Remote heap OOB read. Same pattern in Catalog.cpp. | PlayerCardDataParserHelper.cpp:71-107,405; Catalog.cpp:2297-2300 |
| F-03 | HIGH | Format strings | Untrusted strings (UGC names, gamer tags, script strings, owner names) passed as the format argument to size-less formatf/vsprintf across script/audio/AI/network code. | commands_datafile.cpp:1189,1310,1390,1499; NetworkVoiceSession.cpp:75; scriptaudioentity.cpp:6489; ambientaudioentity.cpp:4621; VehicleDebugInfo.cpp:170,414,463; CloudManager.cpp:1329 |
| F-04 | HIGH | Asset loader | GLB/glTF: uncaught json::parse, unvalidated bufferView/buffer/accessor indices, unbounded reserve(count) from attacker-controlled JSON, no componentType validation. | tiny_gltf.cpp:73,248-326 |
| F-05 | HIGH | Asset loader | OBJ: unchecked face indices (negative/huge wrap to 0xFFFFFFFF); AGMAT resize((size_t)count) from untrusted int (negative -> huge size_t). | ModelImporter.cpp:52,147-148 |
| F-06 | MED-HIGH | Path traversal / fixed buffer | UGC/cloud paths concatenated with no `..` filtering; formatf into 64-byte m_szCloudPath with no size bound. | UserContentManager.cpp:2705-2734,3888; CloudManager.cpp:1329 |
| F-07 | MEDIUM | Transport security | Plaintext HTTP for auth/registration/telemetry, including CD-key registration over cleartext HTTP. | savegame_queued_operations.cpp:5400; HttpUpload.cpp:1013,2503,2506 |
| F-08 | MEDIUM | JSON parser | RsonReader::ValidateJson recursion has no depth cap -> stack exhaustion on hostile UGC/cloud JSON. | rson.cpp:2105-2500 |
| F-09 | MEDIUM | Bitbuffer | numBytes << 3 int overflow; CanReadBits accepts negative bit counts. | bitbuffer.cpp:169,275,296 |
| F-10 | MEDIUM | Release semantics | Bare AssertVerify(x); as a guard silently continues on failure in release. | NetworkTextChat.cpp:390 |
| F-11 | MEDIUM | RNG | Time-seeded PRNG / rand() for network-visible values (predictable). | NetworkTelemetry.cpp:2448; NetworkObjectMgr.cpp:286; NetworkPlayerMgr.cpp:671 |
| F-12 | MEDIUM | Anti-tamper | CRC32/Jenkins hashes for DLL/asset allow-lists; hardcoded HMAC salts; all forgeable. Scripts/assets unsigned. | ragesechashutility.h:14-24; dllnamecheckplugin.cpp:221; NetworkAssetVerifier.cpp |

Remediation order (P0 ship-blockers): F-01, F-02, F-04, F-03 (replace every unsized formatf(dst, src) with sized formatf(dst, sizeof dst, "%s", src) and delete the unsized overload), F-07 (HTTPS everywhere). P1: F-05, F-06, F-08, F-09, F-10, F-12. Add fuzz targets for the script VM, bit buffer, JSON validator, and GLB/OBJ loaders.



## Round-3+ summary (exhaustion)

All three dump files (dump1, dump2, dump3) were read in full. Every src/Gameplay file (21 files, including v22) was reviewed. The security-audit addendum in docs/AUDIT_v22.md was incorporated. No additional un-audited gameplay source remains. The tree is fully covered for this review cycle.

## Conclusion

- Crash root cause (S1, whiteTexture double-ownership) is in src/Editor/EditorApp.cpp, NOT in Gameplay. Gameplay has no heap-corruption or memory-safety defects.
- v22 gameplay modules (MissionRunner, PickupSpawner, WeaponTuningV22, BallisticsV22) are well-engineered: deterministic, fixed-timestep, bounded pools, DeterministicRng-only, plain-public-data tuning. They satisfy the shared v22 contract.
- Legacy GameplayWeapons (Weapon/Explosion/Projectile/GameplayMath) are deterministic and correct modulo one dead branch.
- Defects concentrated in ProceduralAnimator (timer double-increment + precedence bug ? High), one Low dead branch in Weapon.cpp, one Low tuning gap in PickupSpawner.cpp, one Medium fixed-cap/platform I/O coupling in BaseBuilding.h.
- Security surface is dominated by the network/script/asset-loader findings (F-01 CRITICAL RCE via script VM; F-02/F-04/F-05 HIGH memory-safety in loaders).

## Recommended fix plan (priority order)

P0 (security, ship-blockers): F-01 script VM bounds checks (pc + native index), F-02 LZ4 source-size bounds, F-04 GLB loader hardening, F-03 sized formatf replacement, F-07 HTTPS-only endpoints.
P1 (gameplay correctness): ProceduralAnimator.cpp lines 63-64 (remove duplicate timer += dt; parenthesize the ternary multiplier), Weapon.cpp:105 remove dead branch, PickupSpawner.cpp:278 add maxSubstepsPerFrame tuning field, BaseBuilding.h:93 revisit fixed 128-piece cap and isolate file I/O.
P2 (hardening): F-05/F-06/F-08/F-09/F-10; add fuzz targets for VM/bit-buffer/JSON/asset loaders; consolidate the four duplicate DeterministicRng classes (V3); fix website SM6.0+ claim to SM5.0 (V4); correct the stale shutdown comment in EditorMain.cpp:1706.

## Verification

Build and run the new regression suite (from F:\AG3D\AG3dC++):
  cl /std:c++20 /EHsc /I src v22r_c23_tests.cpp ^
    src\Gameplay\Weapons\Weapon.cpp ^
    src\Gameplay\Weapons\Explosion.cpp ^
    src\Gameplay\Weapons\Projectile.cpp ^
    src\Gameplay\Weapons\v22\WeaponTuningV22.cpp ^
    src\Gameplay\Weapons\v22\BallisticsV22.cpp ^
    src\Gameplay\v22\MissionRunner.cpp ^
    src\Gameplay\v22\PickupSpawner.cpp ^
    src\Gameplay\Player\PlayerController.cpp ^
    /Fe:F:\WinTemp\v22r_c23_tests.exe
  F:\WinTemp\v22r_c23_tests.exe
Expected: all 9 test groups pass, exit code 0. Also run the existing GameplayWeapons_tests.cpp suite to confirm no regression.

-- End of REVIEW_v22_c23.md --


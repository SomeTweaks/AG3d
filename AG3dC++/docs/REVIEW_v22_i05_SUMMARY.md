# AG3D v22 Round 5 — Security Round 2 & Final Summary

## ROUND 2: Security (from AUDIT_v22.md SECURITY AUDIT addendum)

The security audit in dump2.txt (lines 3433-3700) covered `game/network`, `game/security`, `game/script`, plus asset/scene loaders. Key findings:

### Critical (P0 - Ship Blockers)
1. **F-01**: Script VM unchecked `pc` + `OP_NATIVE` native index → RCE via forged `.sco` (thread.cpp:1002,1011,1155)
2. **F-02**: Player-card LZ4 decompress with no source bound → heap OOB (PlayerCardDataParserHelper.cpp:71-107,405)
3. **F-03**: Format-string-as-data across script/audio/AI/network (commands_datafile.cpp, NetworkVoiceSession.cpp, scriptaudioentity.cpp, etc.)
4. **F-04**: GLB/glTF loader uncaught JSON parse, unvalidated bufferView/accessor indices, unbounded reserve()
5. **F-07**: Plaintext HTTP for auth/registration/CD-key endpoints (HttpUpload.cpp, savegame_queued_operations.cpp)

### High (P1)
6. **F-05**: OBJ/AGMAT importer unchecked face indices, AGMAT `resize(count)` from untrusted int
7. **F-06**: Path traversal in UGC/cloud paths (`..` not filtered), 64-byte fixed buffer overflow (CloudManager.cpp)
8. **F-08**: JSON validator recursion unbounded → stack exhaustion DoS (rson.cpp)
9. **F-09**: Bitbuffer `numBytes << 3` int overflow, `CanReadBits` accepts negative
10. **F-10**: Bare `AssertVerify` statements silently continue in release (NetworkTextChat.cpp)
11. **F-12/F-13**: CRC32/Jenkins integrity checks forgeable, scripts unsigned

### Medium (P2)
12. **F-11**: Time-seeded PRNG for network-visible values
13. **F-14**: netCatalogCache same LZ4 unbounded pattern
14. **F-15**: Settings deserialization `std::stoi/stof` uncaught, raw POD memcpy
15. **F-16**: Debug vsprintf leftovers
16. **F-17/F-18**: Determinism hazards, content authenticity chain absent

---

## ROUND 3+: Exhaustive Summary (Short)

### Files Audited This Round (14 Gameplay files)
| Module | Files | Status |
|--------|-------|--------|
| Weapons (core) | Weapon.h/.cpp, Projectile.h/.cpp, Explosion.h/.cpp, GameplayMath.h | ✅ Clean |
| Weapons (v22) | WeaponTuningV22.h/.cpp, BallisticsV22.h/.cpp | ✅ Clean |
| Mission/Pickup (v22) | MissionRunner.h/.cpp, PickupSpawner.h/.cpp | ⚠️ Workarounds for SpatialSpline bugs |
| Player | PlayerController.h/.cpp | ✅ Clean |
| Animation | ProceduralAnimator.h/.cpp | ❌ Duplicate ctor, double timer advance, wrong gait logic |
| Building | BaseBuilding.cpp | ❌ Save/Load format broken, UB pointer arithmetic |

### Determinism Violations (per AUDIT_v22.md §5)
- **V3 Confirmed**: 4th `DeterministicRng` in `GameplayMath.h:181-205`
- **V4 Confirmed**: `ApproxEqual` unused; direct float compares in PlayerController

### Test File Created
- `F:\AG3D\AG3dC++\v22r_i05_tests.cpp` — regression tests for all 14 files

### Report Written
- `F:\AG3D\AG3dC++\docs\REVIEW_v22_i05.md` — full findings with P0/P1/P2 priorities

### Remaining Work (for next rounds)
1. Fix BaseBuilding save/load (P0)
2. Fix ProceduralAnimator duplicate ctor + gait logic (P1)
3. Consolidate DeterministicRng (P2)
4. Address SpatialSpline bugs in Core (P3)
5. Security P0 items from separate audit (script VM, LZ4, format strings, GLB, HTTP)

---
End of Round 5 audit.

# REVIEW_v22_e10 - Gameplay audit (round 4), E10 respawn

Scope: all of src\Gameplay (21 files, incl. v22), read one file per step.
Dumps dump1..3.txt (Release\dumps) inventoried; live tree matches the dump
file lists. Note: the read tool in this harness ignores its offset parameter
(every call restarts at line 1), so dump paging was done by file inventory +
reading the identical live sources; dump1 lines 1-1200 were read directly
before the offset bug was confirmed.

Test file: AG3dC++\v22r_e10_tests.cpp (NEW). Covers Weapon fire/reload,
grenade bounce+fuse, explosion falloff/LOS, BallisticSim pool recycle,
WeaponSim determinism+snapshot, PickupSpawner determinism/respawn,
MissionRunner 2-point fallback. Not yet added to CMake/ctest.

## Critical

- C1. BaseBuilding save/load corrupts and overflows - src\Gameplay\Building\BaseBuilding.cpp
  - L106-110: packed[0] packs truncated float dimensions via overlapping
    shifts (dims.x<<16, y<<20, z<<24) - data loss/garbage by design.
  - L121/L125: packed[4] = ... and memcpy(&packed[5], ..., 30) - but
    BaseSaveData::pieceData is std::array<std::uint32_t,4> (BaseBuilding.h
    L93): indices 4 and 5 are OUT OF BOUNDS; the 30-byte memcpy clobbers the
    next pieceData entries and, for i=127, runs past the whole struct (stack
    corruption).
  - L157: LoadBase iterates i < data.pieceCount where pieceCount comes FROM
    THE FILE, unchecked against the 128-entry array -> OOB read.
  - L149: version is checked after a file.read that may have short-read ->
    uninitialized-memory branch.
  - L168-180: load reads dimensions from packed[1..3] - the same words Save
    used for position - then overwrites position with {0,0,0} (comment admits
    "simplified format"): round-trip is broken even without the OOBs.
  - Fix plan: redefine the piece record (type:1 + gridSize:1 + pad:2,
    pos:3f, dims:3f, nameLen:u32 + fixed 32-byte name buffer per piece),
    validate pieceCount <= 128 and exact byte count before touching data,
    reject short reads, remove reinterpret casts in favor of memcpy of floats.

- C2. BallisticSim::Spawn() on a default-constructed sim is UB -
  src\Gameplay\Weapons\v22\BallisticsV22.cpp
  - BallisticSim() = default (header L202) leaves m_projectiles empty;
    Spawn() L104 indexes m_projectiles[slot] and L128 does
    % m_projectiles.size() -> OOB write + integer division by zero.
    Kill/Projectile/IsActive/ActiveProjectileCount are guarded; only Spawn is
    not.
  - Fix plan: early-return 0xFFFFFFFFu in Spawn() when m_projectiles.empty()
    (and guard the modulo); or allocate a 1-slot pool in the default ctor.

- C3. ProceduralAnimator is uncompilable dead code -
  src\Gameplay\Animation\ProceduralAnimator.h / .cpp
  - Every declaration/definition line is glued onto a // banner comment:
    header L37/48/63/86/106 (struct/class keywords commented out), L171
    (inline ctor commented; WASDBinding left unclosed), L209 closes a
    namespace that was never opened. cpp L10/38/44/51/77/199/295/304 same
    pattern. AdvanceBiped/AdvanceQuadruped are defined in the cpp but
    declared nowhere; BipedParams/QuadrupedParams (singular) are used but
    only BipedParameters/QuadrupedParameters (commented out) exist.
  - Fix plan: put each declaration on its own line after the banner
    (mechanical un-comment), close WASDBinding, fix the type names, decide
    whether the module enters the build or is deleted. It is currently
    excluded from the build (v22 builds pass), so this is latent breakage.

## High

- H1. Text deserializers read past the buffer end (security) -
  src\Gameplay\Weapons\v22\WeaponTuningV22.cpp
  - API is (const char* data, std::size_t size) but FindValue returns a
    pointer into the middle of data and ReadText L241-243 scans until
    NUL/newline/CR - if the payload ends without a newline/NUL the scan runs
    past the buffer; strtof/strtol/strtoull (L260/274/306) have the same
    problem (they read until a non-numeric char, unbounded).
  - Round-trips inside the engine are safe (std::string is NUL-terminated),
    but any caller passing a memory-mapped or network buffer is exposed.
  - Fix plan: make ReadText size-aware (pass size - (value-data)), copy the
    value into a local NUL-terminated buffer before strtof/strtol, or use
    std::from_chars.

## Medium (gameplay behavior)

- M1. Jump stamina cost unenforceable - PlayerController.cpp L434-442:
  if (stamina >= cost || grounded) lets a grounded player jump at 0 stamina
  every tick while the cost is still subtracted (clamped to 0). Exhaustion
  only gates coyote/air jumps. Fix: decide the contract; if ground jumps are
  meant to be free, do not subtract the cost either.
- M2. Weapon negative-reserve "infinite ammo" sentinel - Weapon.cpp L105-106
  and WeaponTuningV22.cpp L622-623: reserve < 0 silently grants a full
  magazine forever; Reset() (Weapon.cpp L33) copies startingReserveAmmo
  unsanitized, so a tuning typo -1 becomes infinite ammo. Fix: document the
  sentinel and clamp in Reset, or drop it.
- M3. Projectile ground tunneling - Projectile.cpp L129: only the step END
  point is tested against the flat ground plane; at 850 m/s and dt=1/60
  (14 m/step) a bullet can skip a shallow depression, and a projectile
  spawned below ground gets fraction=0. Also grenades discard the residual
  step travel on bounce (L158-168). Fix: segment-vs-heightfield/plane sweep
  or substep the collision test.
- M4. Hardcoded crouch rates - PlayerController.cpp L348-350 (8.0f) and
  L353-355 (6.5f): not in PlayerTuning; magic 0.25f divisor in SnapToGround
  L244. Fix: promote to PlayerTuning fields.
- M5. Explosion edge discontinuity - Explosion.cpp L43: damage is floored at
  minDamage inside the radius and hard-cuts to 0 outside -> guaranteed
  minimum damage up to the blast edge, then a cliff. Fix: fade the floor to
  0 across the last N% of the radius.
- M6. MissionRunner unbounded history - MissionRunner.cpp L261: unlike
  BallisticSim (maxEvents cap), m_history grows forever on long-running
  missions. Also m_firedThroughT (L58/L259) is written but never read.
- M7. BallisticsV22 comment/code mismatch - BallisticsV22.cpp L214-226 vs
  header L190-192: region is re-sampled at start-of-tick every tick ("only
  tested on entry, never re-tested" is not what the code does); behavior is
  acceptable but the contract text is wrong. Post-penetration stop at
  L317-319 marks inactive without any event (host cannot see the death).
  PopEvent (L429-431) is O(n) per pop.

## Low

- L1. BaseBuilding grid hash % 1024 (cpp L63/L77) collides and the map is
  rebuilt O(n) per placement; PieceAtGrid/RemovePiece do linear scans anyway
  - the hash is dead weight. PropagateStability L240 does pointer-difference
  identity (UB if piece is not from pieces) - unused.
- L2. PickupSpawner road placement accumulates s += spacing in float
  (cpp L235) - deterministic but drifts for very long roads; use an integer
  index * spacing.
- L3. WeaponSim max 1 shot/tick (WeaponTuningV22.cpp L564) caps effective RPM
  at 60/fixedDt (3600 RPM at 1/60) - fine today, worth a comment.
- L4. WeaponTuningV22 deserialization trusts id/archetype ints (L785-787,
  L866-868) - WeaponTable::Get clamps via ArchetypeIndex, but the stored
  def.id can be out of range.

## Tests
AG3dC++\v22r_e10_tests.cpp (new): 7 test functions, renderer-free, same
Check() convention as *_tests.cpp. Follow-up: add to CMakeLists/ctest and
compile with the existing test toolchain.

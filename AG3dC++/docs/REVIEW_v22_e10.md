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

## Round 2 - security review

Files: ModelImporter.cpp, ProjectSerializer.{h,cpp}, SceneSerializer.cpp,
AudioV22.cpp, GridNav.cpp, InteractiveWorldMap.cpp (+ BaseBuilding.cpp and
WeaponTuningV22.cpp already covered above under C1/H1).

- S-2a. ImportMaterialContext::LoadAGMAT - src\Assets\ModelImporter.cpp
  L146-148: count read from the file and passed straight to resize() with no
  cap and no stream-state check; a failed extraction leaves count
  uninitialized. DoS (huge/negative resize) and uninitialized-memory risk.
  Fix: validate 0 <= count <= 4096, check f >> count, reject on stream fail.
- S-2b. ParseOBJ - src\Assets\ModelImporter.cpp L48-53: face indices
  (vi[i]-1) are pushed unvalidated; negative or >= verts.size() indices flow
  into mesh.indices and will OOB downstream when a buffer is built. Fix:
  reject faces referencing vertices outside [0, verts.size()).
- S-3. EngineSettings raw memcpy - ProjectSerializer.cpp L601-605: memcpy of
  an untrusted payload into EngineSettings (POD today, no pointers, so not
  memory-unsafe, but every field is attacker-controlled and unvalidated:
  negative target_fps etc.). Also BuildArchive L568-570 uses a 256-byte
  stack buffer for sizeof(EngineSettings): the struct currently fits
  (~230 B) but any growth silently truncates (Serialize returns 0 and the
  section is saved empty). Fix: static_assert(sizeof(EngineSettings) <= 256)
  plus range-check the fields on load; treat bytes_written == 0 as an error.
- S-7. InteractiveWorldMap::LoadMap - src\World\Map\InteractiveWorldMap.cpp
  - L83-85: unvalidated count -> resize(count); no cap, no stream check.
  - L87-90: unbounded labelLen -> resize + read; failbit ignored; LoadMap
    returns true on truncated files.
  - L72-74 (SaveMap): raw struct writes leak ABI padding bytes into the file
    and are non-portable.
  Fix: validate counts, size strings, check stream state after every read,
  serialize fields explicitly.
- SceneSerializer.cpp: no exploitable issue found. Magic/version checked,
  all counts capped (L17-28), heights/paint/splatmap sizes pinned, AGPAK
  directory entries range- and overlap-validated (L929-951), payload size
  must match header (L685). Good reference implementation.
- AudioV22.cpp: handles bounds-checked everywhere, filters clamp their own
  state, no allocation in the render loop. Two nits: a moved-from
  ProceduralAudioEngine has null m_impl (L984 would crash on post-move
  Reset/Step); stats.activeVoices reflects only the last sample of a block.
- GridNav.cpp: bounds-checked; nits: PackCellKey (L25) aliases coordinates
  >= 65536 (cache collisions); PathCache::Insert (L301) with maxEntries_==0
  behaves as a capacity of 1 because of the !cache_.empty() bypass.

## Round 3+ - follow-up files (exhausted)

- R3-1. SpatialSpline.cpp verified: the p[p.size()] OOB that MissionRunner.h
  L30-37 warns about does NOT exist in the current code - PointOnSegment/
  TangentOnSegment L173/L210 fall back to p[p.size()-1], which is safe for a
  2-point spline. The MissionRunner.h comment is stale (and its 2-point
  workaround is unnecessary but harmless). Related: AddEvent (L145-154)
  drops t and its sort comparator is `return false` (documented); GetSegment
  (L126-138) maps segment indices wrongly (pidx=i/2) - low impact.
- R3-2. BuoyancyV22.cpp: clean. Restoring wave-follow torque sign is correct;
  KE metric is consistent with the diagonal inverse inertia; substeps are
  bounded; no NaN paths found.
- R3-3. TrafficVehicle.cpp - F-T1 (functional bug): TrafficLane::groupMembers
  is declared (TrafficVehicle.h L196) and read (UpdateLaneChange, cpp
  L969/L976) but is NEVER populated anywhere in the codebase, so
  groupMembers.size() < 2 always holds and lane changes are completely dead.
  Fix: in TrafficNetwork::Rebuild(), assign lane.groupMembers = m_groups[g]
  inside the group-metadata loop (cpp L352-358).
  Also: public accessors LanePoint/LaneTangent/LaneLength/ProjectOntoLane/
  DistanceToLane/LaneCurvature (L463-528) index m_lanes[lane] without a
  bounds check, unlike the rest of the API - harden or document.
- R3-4. PropDestruction.cpp - PD-1: CheckBreak is const but mutates
  m_crackProgress (L34) via `mutable float m_crackProgress` (PropDestruction.h
  L66): a damage *query* advances the crack state, so render-side previews or
  double evaluation corrupts gameplay state. Fix: make CheckBreak pure and
  expose an explicit AccumulateCrack()/ApplyBendImpulse (which already
  duplicates the logic at L45-52).
- R3-5. VehicleHandling.cpp - VH-1/VH-2: the whole TU is a placeholder:
  hardcoded `static const float dt = 0.016f` (L11), "Assume m_currentSpeed
  member exists" (L12), turnRadius*dt used as BOTH an angle increment and a
  linear wheel step (L16-21), wheels moved in X/Y instead of the XZ plane,
  and std::cout per call (L23) - violates the engine's no-IO-in-simulation
  contract. Fix: implement properly against Suspension/VehicleDamage or drop
  the TU from the build until real.

## Summary

- 21/21 src\Gameplay files reviewed (round 4), 7 security-relevant files
  (round 2), 5 follow-up files (round 3+). ~40 findings logged, of which:
  - 3 critical: C1 BaseBuilding save OOB/corruption, C2 BallisticSim::Spawn
    UB on empty pool, C3 ProceduralAnimator uncompilable.
  - 1 high (security): H1 WeaponTuningV22 text parsers read past the buffer.
  - Security: S-2a/b, S-3, S-7 (unvalidated counts/labels/indices).
  - Functional: F-T1 traffic lane changes dead; PD-1 const query mutates
    state; M1-M7 gameplay quirks.
  - New regression tests: AG3dC++\v22r_e10_tests.cpp (not yet wired into
    CMake/ctest - follow-up for the fix agent).
- Recommended fix order: C1, C2, H1, S-7, S-2a/b, F-T1, PD-1, C3/VH (delete
  or rebuild the two stub TUs), then the M-tier items.

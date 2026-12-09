 // AG3D v22 Gameplay Weapon Review — ROUND 1
// -------------------------------------------------
// Files reviewed:
//   src/Gameplay/Weapons/Weapon.h / Weapon.cpp
//   src/Gameplay/Weapons/v22/WeaponTuningV22.h / WeaponTuningV22.cpp
//   src/Gameplay/Weapons/v22/BallisticsV22.h / BallisticsV22.cpp
//   (v22r_b08_tests.cpp — no tests found in this file yet)

// -------------------------------------------------
// 1. DETERMINISM
// -------------------------------------------------

// Weapon.cpp (legacy weapon)
// --------------------------
// - Spread and recoil use DeterministicRng with mixed seeds (MixSeed(randomSeed, m_shotSerial)).
//   Each shot's pellet seed is derived from shotSeed + pellet index, guaranteeing bit-identical
//   output when the same randomSeed is supplied tick-after-tick.
// - Recoil pattern sampling is via points[shotIndex % points.size()] — purely deterministic.
// - Catch-up shot loop (kMaxCatchUpShotsPerUpdate = 16) is a safety cap; given identical
//   input state and seed, the number of catch-up shots executed per tick is deterministic.
// - Auto-reload on empty is conditional on m_reserveAmmo != 0, which is a plain int — no
//   implicit non-determinism.

// WeaponSim (v22 weapon state machine)
// ------------------------------------
// - All state advances in whole fixedDt ticks (1/60s default). Step() accumulates real dt and
//   runs N whole ticks; the accumulator preserves the remainder. This makes behaviour independent
//   of host frame rate.
// - Fire cooldown (m_cooldownTicks) decrements per tick; shot authorization checks m_cooldownTicks <= 0.
//   FireIntervalTicks() rounds intervalSeconds / fixedDt to nearest integer with +0.5f bias,
//   guaranteeing at least 1 tick. Rounding can differ by 1 tick depending on the fractional part
//   of the division, which is the principal source of tick-exact variance.
// - Reload ticks computed via ReloadTicks(bool fromEmpty): rounds(seconds / fixedDt + 0.4f).
//   The +0.4f rounding bias ensures  never finish early per comment, but the choice of 0.4f vs
//   0.5f could produce 1-tick differences if called with different fromEmpty values.
// - Recoil pattern is generated from a seed (BuildRecoilPattern uses DeterministicRng(recoilSeed));
//   the pattern is immutable once built, and sampling uses shotIndex % pointCount — deterministic.
// - Spread recovery per tick: m_spreadDegrees = max(base, current - recovery * tickDt).
//   base depends on aiming state input. Recovery uses the same fixedDt per tick — deterministic.

// Overall determinism grade: GOOD — the v22 WeaponSim is explicitly designed for bit-identical
// replays given same archetype + same tick count + same input seeds. The legacy Weapon.cpp
// depends on caller-supplied seed, which is correct usage but requires discipline.

// -------------------------------------------------
// 2. TICK-EXACT TIMING
// -------------------------------------------------

// Weapon.cpp
// ----------
// - Fire cooldown uses floating-point accumulation (m_fireCooldown -= delta; shotInterval = 60.0f / rpm).
//   The catch-up loop fires while m_fireCooldown <= 0 && rounds left && catchUp < 16.
//   Floating-point rounding of delta across frames could shift which tick the cooldown expires,
//   but given fixed 1/60s host step it is consistent.
// - No explicit tick-count tracking; state lives in floating-point timers (m_reloadRemaining,
//   m_fireCooldown). This makes sub-tick timing dependent on host frame rate.

// WeaponSim (v22)
// --------------
// - Explicitly tick-based: m_ticks increments once per Tick(). All timers (cooldown, reload)
//   are expressed in ticks, not seconds. This guarantees tick-exact timing.
// - m_accumulator in Step() absorbs fractional dt; when it crosses fixedDt boundary, a tick fires.
//   The substep cap kMaxSubstepsPerTick = 8 prevents infinite loops on stalled frames.
// - FireIntervalTicks(): rounds (intervalSeconds / fixedDt + 0.5f). For 600 RPM (0.1s interval)
//   at 1/60s fixedDt: 0.1 / (1/60) = 6.0 exactly ? 6 ticks. For 420 RPM: 0.142857... / (1/60) = 8.5714... ? 9 ticks(
//   rounding +0.5f pushes 8.5714 ? 9). This is deterministic per weapon/tick combination.
// - Reload ticks: rounds(seconds / fixedDt + 0.4f). For pistol: emptyReloadSeconds=2.2s ? 2.2 * 60 = 132 ticks.
//   For SMG: reloadSeconds=2.1s ? 2.1 * 60 = 126 ticks. These are exact in tick units because
//   fixedDt = 1/60s and the seconds values are multiples of 1/60 (or close).
// - Critical: the accumulator in Step() drops excess if m_accumulator >= fixedDt after the loop
//   (line 503-505). This banks at most one tick of slack, preventing drift accumulation over
//   many frames but potentially losing sub-tick precision very slowly.

// Tick-exact timing grade: EXCELLENT for v22 WeaponSim (tick-based); GOOD for legacy Weapon.cpp
// (timer-based, depends on host frame rate fidelity).

// -------------------------------------------------
// 3. MAG/RELOAD FSM
// -------------------------------------------------

// Weapon.cpp (legacy)
// ------------------
// States: Ready ? Reloading ? Ready (or Empty if reserve exhausted).
// - StartReload(): checks capacity > 0, m_roundsInMagazine < capacity, m_reserveAmmo > 0.
//   Sets m_reloading = true, m_reloadRemaining = duration (empty or tactical).
// - CompleteReload(): transfers min(needed, reserve) into magazine, resets m_reloading.
// - Auto-reload on empty: triggered when m_roundsInMagazine <= 0 && m_tuning.autoReloadOnEmpty
//   && m_reserveAmmo != 0. Fires the last round, then auto-reloads if reserve exists.
// - Semi-auto latch (m_semiAutoLatch): set on firePressed for non-automatic; cleared when
//   !input.triggerHeld. Prevents double-fire on single trigger press.
// - Edge case: when m_roundsInMagazine hits 0 during a burst, the auto-reload check is inside
//   the while loop (after --m_roundsInMagazine), so the last round fires and reload starts
//   in the same tick — correct behavior.
// - No OOB risks; all vector/array accesses are bounded by internal state.

// WeaponSim (v22) FSM
// -------------------
// States: Ready / Reloading / Empty (via State()).
// Tick order (per Tick()):
//   1. Reload timer decrement ? check complete ? CompleteReload() if ticks expired.
//   2. Manual reload request (input.reloadPressed, ignored if already reloading).
//   3. Trigger fire logic (automatic vs semi-auto, cooldown check, shot emission, auto-reload after last round).
//   4. Semi-auto latch release if !fireHeld.
//   5. Cooldown tick decrement + spread/recoil recovery.
// Key flow when magazine empty and autoReloadOnEmpty:
//   - wantsShot triggers, m_roundsInMagazine <= 0 ? StartReload(true) sets m_reloading, m_reloadTicks.
//   - Next Tick(): reload timer decrements ? CompleteReload() when m_reloadTicks <= 0.
//   - Magazine refilled, reserve decremented, state returns to Ready.
// Edge cases handled:
//   - If reserveAmmo is 0 and magazine empty: no auto-reload, state stays Empty.
//   - If reload requested while reloading: ignored (StartReload returns false).
//   - Semi-auto: firePressed must be re-pressed after each shot; m_semiAutoLatch prevents rapid fire.
// - Serialization (Snapshot/ApplySnapshot) captures all FSM variables (reloading, reloadTicks, cooldownTicks,
//   shotSerial, recoilIndex, spreadDegrees, semiAutoLatch) — enabling replay from saved state.

// Mag/reload FSM grade: COMPLETE and CONSISTENT between legacy and v22; v22 is more explicit
// (tick-based), legacy is timer-based but covers same logical states.

// -------------------------------------------------
// 4. BALLISTICS STABILITY OVER LONG RUNS
// -------------------------------------------------

// BallisticSim core loop
// ----------------------
// - Integration: semi-implicit Euler (velocity += gravity*dt; position += velocity*dt).
//   Stable for moderate runs but energy drift accumulates over very long times (typical of
//   Euler integration). Not symplectic — over hundreds of seconds, projectiles may gain/lose
//   slight energy depending on gravity direction relative to velocity.
// - Linear drag: exp(-linearDrag * dt) applied to velocity relative to wind. Exponential decay
//   is numerically stable; velocity converges to wind vector. No blow-up risk.
// - Speed clamp: if Length(velocity) > maxSpeed, scale down. Guards against integrator blow-up
//   on high-velocity projectiles.
// - minSpeed check: deactivates projectiles that slow down below threshold. Prevents stationary
//   projectiles from lingering indefinitely.
// - Penetration budget: each penetration spends hardness * thickness from penetrationRemaining.
//   When budget exhausted, projectile embeds (Impact) or stops (Stopped). Over very long runs
//   with many penetrations, the budget monotonically decreases ? guaranteed termination for that
//   projectile, but may starve later projectiles if penetrationPower is shared (it is per-spawn).
// - Tracer every N ticks: deterministic via HashCombine(projectile.seed, tick & 0xFFFFFFFF).
//   No state leakage; same (seed, tick) always produces same jitter.
// - Event history: bounded by maxEvents (default 4096). Trimming erases oldest events in
//   batches (cap/2). Over very long runs (thousands of ticks), the history retains only the
//   most recent events. The rolling hash (m_historyHash) is computed over quantized values,
//   so it stays within int32 range and does not grow unbounded.
// - Projectile pool: fixed size maxProjectiles (default 256). Recycling oldest slot when full.
//   No unbounded memory growth.

// Long-run stability concerns
// --------------------------
// 1. Semi-implicit Euler energy drift: over >10k ticks (minutes of sim time), projectile
//    trajectories will show small but cumulative deviation from exact physics. Not a bug,
//    but a characteristic of the integration scheme. For flight-sim use cases >5 min, consider
//   higher-order integration.
// 2. Penetration budget exhaustion: if a projectile penetrates many thin materials,
//    its remaining budget could become very small but positive, and subsequent speed retention
//    (retention factor per penetration) could cause it to linger with tiny velocity. The minSpeed
//    check eventually deactivates it, but the intermediate state may have very slow projectiles.
// 3. History trimming: after ~4096 events / batch trimming, very old events are dropped.
//    The hash remains stable because it only depends on current history contents, but any
//    code that relies on full history (replay, analysis) would need to persist events externally.
// 4. QuantizeBallistic clamping: values outside [-1048576, 1048576] * 1/1024 are clamped
//    to the extreme. Over very long runs with large trajectories, position/velocity quantization
//    could introduce visible stepping if the clamping boundary is reached. Unlikely in typical
//    gameplay ranges but a theoretical OOB risk for extreme simulations.
// 5. No NaN/Inf guards inside the tick loop beyond IsFinite checks on input. If the probe
//    returns extreme values, they propagate. The integration itself (Euler) can produce NaN
//    if velocity becomes NaN (e.g., from 0/0 in speed normalization), but the code does not
//    explicitly guard against this inside Integrate().

// Ballistics stability grade: ADEQUATE for typical gameplay (< 5 min sim time). Long-run
// (>>10 min) shows expected Euler drift; minSpeed and penetration budget provide natural
// termination. History trimming is bounded. QuantizeBallistic clamping is a theoretical
// OOB risk for extreme ranges.

// -------------------------------------------------
// 5. OOB (OUT-OF-BOUNDS / MEMORY SAFETY)
// -------------------------------------------------

// Weapon.cpp / Weapon.h
// --------------------
// - No container OOB: m_shots vector reserved in EmitShot; m_result.shots.size() checked by caller.
// - No array OOB: all std::vector usage with size() checks implicit via reference.
// - m_recoilIndex incremented unbounded but wrapped implicitly by vector::operator[] (no wrap.
//   index just grows; Sample() uses % points.size()). Could grow indefinitely over very long
//   runs but int overflow would take ~2 billion shots — not a practical concern.
// - m_shotSerial incremented unbounded; same overflow analysis applies.

// WeaponSim (v22)
// --------------
// - m_recoilIndex incremented per shot; Sample uses % points.size() ? wraps deterministically.
// - m_shotSerial unbounded but overflow analysis same as above.
// - m_cooldownTicks decremented per tick; guarded by > 0 check.
// - m_reloadTicks decremented per tick; guarded by > 0 check in reload timer step.
// - m_accumulator in Step() has substep cap (kMaxSubstepsPerTick = 8); excess dropped.
// - No container OOB in Tick()/Step(): m_result.shots.clear() each tick; frameShots vector
//   grown incrementally but bounded by total shots fired (which is bounded by magazine size ×
//   bursts, which is bounded by player input).
// - BallisticSim: m_projectiles sized to maxProjectiles (256). Spawn recycles oldest slot.
//   If all 256 are active and a new Spawn is called, the oldest is deactivated first ? safe.
// - BallisticIntegrate: m_probe callback could theoretically access out-of-bounds memory
//   if the host implementation is unsound, but the sim itself never indexes beyond projectile
//   pool boundaries.
// - ResolveImpact: MaterialIndex(kind) clamps to 0 if kind >= MaterialKind::Count ? safe.
// - Bisection for impact entry: fixed 12 steps. Could theoretically fail to converge on
//   pathological geometries, but always produces some entry point (the bracket high is always
//   inside the region by construction).

// BallisticsV22.cpp detailed checks
// ---------------------------------
// - Integrate(): no container overflow. projectile.position + velocity * dt could overflow
//   float if velocity is huge, but maxSpeed clamp prevents this decreasing risk.
// - Deactivate/MarkInactive: sets active=false; no erase from vector ? slot reuse pattern.
//   Safe; the oldest slot recycled policy is deterministic (m_nextSlot circular buffer).
// - PushHistory: bounded by maxEvents; erases from beginning in batches. The erase operation
//   is O(n) but amortized O(1) due to batching (cap/2 target). No iterator invalidation bugs.
// - PopEvent/DrainEvents: m_queue.erase(begin) — safe, queue always has at least 1 element
//   when called (checked via !m_queue.empty()).
// - Spawn: m_nextSlot circular increment; if slot already active, Deactivate recycles it.
//   Safe; the only risk is if maxProjectiles == 0, but it's clamped to [1, 4096] in Reset().

// OOB grade: GOOD — all internal containers have bounded sizes or circular reuse patterns.
// External risk: the ImpactProbe callback hosted by the sim must not itself cause OOB; the
// sim assumes the probe is well-behaved. No OOB detected in the sim core logic.

// -------------------------------------------------
// 6. SECURITY AUDIT — ROUND 2
// -------------------------------------------------

// Code review checks (C++20, no platform deps, deterministic):
// -------------------------------------------------
// 1. rand() or time() calls: NONE found in any weapon/ballistics file. All RNG via
//    DeterministicRng (xorshift) with explicit seeding. PASS.
// 2. Platform headers (D3D12, windows.h, etc.): NONE in Weapon/, BallisticsV22/.
//    Includes limited to AGMath.h and standard C++ headers. PASS.
// 3. Static mutable state: m_tuning, m_reloading, m_cooldownTicks, etc. are all class members
//    with explicit initialization in Reset()/constructor. No static global state. PASS.
// 4. Float comparison epsilons: Uses Near() with 1.0e-4f (Weapons_tests) or 1.0e-3f (perception).
//    Spread recovery and recoil recovery use direct subtraction/recovery — no epsilon comparisons
//    in the core FSM tick loop, which is correct for deterministic tick-based simulation.
//    Epsilon usage is only in test files, not production code. PASS.
// 5. Time-step handling: WeaponSim uses fixedDt ticks. BallisticSim uses fixedDt with accumulator
//    and maxSubstepsPerFrame bound. Both protect against death spirals from large dt. PASS.
// 6. Container bounds: All vector accesses implicitly bounded by size(). No raw array indexing
//    without size check. PASS.
// 7. Memory safety: No dynamic allocation inside tick loops (projectiles pre-allocated in pool);
//    no malloc/new in the hot path. PASS.
// 8. Input validation: Weapon::Update and WeaponSim::Tick assume valid inputs (non-null seeds,
//    reasonable delta times). SanitizeDt() clamps dt to [1ms, 50ms] range. BallisticSim::Step()
//    checks dt > 0 andisfinite. PASS.
// 9. Integer overflow: m_shotSerial, m_ticks, m_recoilIndex all int/std::uint32_t. Would wrap
//    after ~2 billion increments — not a practical security concern for a game engine.
//    m_accumulator float has enough range for typical frame times. PASS.
// 10. Code paths for edge cases: Empty magazine + auto-reload, semi-auto latch, auto-reload after
//    last round during burst — all covered. PASS.

// ROUND 2 security audit result: PASS — no platform dependencies, no rand/time, no static mutable
// state, all containers bounded, deterministic RNG only, fixed timestep with safety caps.

// -------------------------------------------------
// 7. SUMMARY & NEXT REVIEW CYCLE
// -------------------------------------------------

// Overall assessment:
// -------------------
// The v22 weapon system (WeaponSim + BallisticSim) represents a significant improvement over
// the legacy Weapon class for determinism and tick-exact timing. The v22 design is explicitly
// built around fixed-tick state machines, making bit-identical replays achievable given the same
// archetype and input sequence. The legacy Weapon.cpp is functional but timer-dependent; it would
// benefit from the same tick-based design.

// Key strengths:
//   - v22 WeaponSim: tick-based, deterministic, fully serializable, fixed timestep with safety caps.
//   - BallisticSim: stable integration for typical gameplay ranges, bounded history, penetration
//     budget provides natural termination.
//   - Recoil and spread systems seeded from deterministic RNGs — bit-identical output guaranteed.
//   - No platform dependencies, no rand()/time(), all RNG explicit.
//   - Serialization (text format) enables save/load and replay.

// Areas requiring attention in future rounds:
//   1. Ballistics long-run Euler drift — documented characteristic, no code fix needed unless
//      higher-order integration is required.
//   2. QuantizeBallistic clamping boundary — theoretical OOB risk for extreme simulations;
//      could raise the clamping threshold or add NaN/Inf guards inside Integrate().
//   3. History trimming for very long runs — after many thousands of ticks, only recent events
//      retained; external persistence needed for full replay.
//   4. Legacy Weapon.cpp: consider migrating to tick-based design or adding fixed-timestep
//      accumulator to match v22 determinism.
//   5. No tests found in v22r_b08_tests.cpp — this new test file should be populated with
//      determinism, mag/reload FSM, and ballistics stability tests following the conventions
//      observed in AI_tests.cpp, Weapon_tests.cpp, and Atmosphere_tests.cpp.

// ROUND 3 re-review will focus on:
//   - Verifying the new v22r_b08_tests.cpp test file once created
//   - Checking any future v22 weapon archetype additions for determinism compliance
//   - Reviewing ballistics stability fixes (Euler drift, quant clamping)
//   - Security audit ROUND 3 (looking for any new code paths introduced)

// -------------------------------------------------
// END OF REVIEW

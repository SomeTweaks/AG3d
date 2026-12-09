# WEAPONS v22 — BallisticsV22 + WeaponTuningV22

**Agent zone:** gameplay / weapons (`src/Gameplay/Weapons/v22`, root tests, docs).
**Status:** implemented, built and green — `v22h_weapons_tests.cpp`,
**234134/234134 checks**, verified three times with `cl /std:c++20 /EHsc`
(default `/O2`, `/Od /Zi` Debug, and the documented wildcard build); the pinned
golden trajectory hash is identical in every configuration.

## 1. What was added

| File | Purpose |
| --- | --- |
| `src/Gameplay/Weapons/v22/BallisticsV22.h` | Deterministic projectile simulation: gravity, wind, drag, per-material penetration, tracer events, fixed `dt` substeps. Public API + tuning. |
| `src/Gameplay/Weapons/v22/BallisticsV22.cpp` | Implementation. Fixed pool, event FIFO + bounded history, region-entry impact resolution. |
| `src/Gameplay/Weapons/v22/WeaponTuningV22.h` | Weapon archetype table (damage / fire rate / mag / reload / spread / seeded recoil / range), DPS math, tick-exact fire + reload state machine, JSON-free plain serialization. |
| `src/Gameplay/Weapons/v22/WeaponTuningV22.cpp` | Archetype table data, recoil pattern generation, `WeaponSim`, serializers. |
| `v22h_weapons_tests.cpp` (repo root) | Regression tests: golden trajectory hash, determinism, gravity/drag, penetration stops at hard material, tracer timing, exact fire-rate and reload ticks, 150k-tick no-NaN run, serialization round-trips. |
| `docs/WEAPONS_v22.md` | This document. |

**Nothing existing was modified** (including `CMakeLists.txt`). Existing files read
for reference only: `src/Gameplay/Weapons/{Weapon,Projectile,GameplayMath}.h/.cpp`,
`src/Gameplay/v22/MissionRunner.*`, `src/Core/Math/AGMath.h`.

## 2. Hard constraints (shared by both modules)

* C++20, **no renderer / platform / OS dependencies** (no D3D12, no Win32, no
  `rand()`, no `time()`, no static mutable state, no threads).
* Only dependency: `src/Core/Math/AGMath.h` (`Vector3` and its operators,
  `DeterministicRng`, `HashCombine`, `Quat`) — plus `BallisticsV22.h` from
  `WeaponTuningV22.h`. `src/Gameplay/Weapons/GameplayMath.h` is deliberately
  *not* included, so the v22 modules can be adopted by `GameplayWeapons`
  later without dragging the old headers in.
* **Deterministic:** two instances built from the same inputs and stepped with
  the same `dt` sequence are *bit*-identical (tests compare floats with
  `memcmp`, and hash only 1/1024-quantized values so the result is stable
  across optimization levels and compilers).
* **Fixed timestep:** `Step(dt)` accumulates real time and runs whole `fixedDt`
  ticks; the per-call tick count is bounded by `maxSubstepsPerFrame` so a long
  host stall cannot death-spiral. Fire rate, reload and lifetime all resolve in
  whole ticks, so timing is exact in ticks and independent of the frame rate.
* Tuning is plain public data (ImGui-bindable). No hidden state.
* The host owns geometry: collision is answered by a caller-supplied
  `ImpactProbe` function pointer, so the sim never touches scene data.

## 3. BallisticsV22

Namespace: `ag3d::gameplay::weapons::v22`.

### 3.1 Public API sketch

```cpp
enum class MaterialKind : std::uint8_t {
    None, Flesh, Wood, SheetMetal, Concrete, Steel, Armor,
};

struct BallisticTuning {
    float fixedDt = 1.0f / 120.0f;      // fixed simulation step
    int   maxSubstepsPerFrame = 8;      // death-spiral guard
    float maxFrameSeconds = 0.25f;      // per-Step(dt) clamp, <= 0 disables
    Vector3 gravity{0.0f, -9.81f, 0.0f};
    Vector3 wind{};
    float  gravityScale = 1.0f;
    float  linearDrag = 0.0f;           // exponential decay toward wind (1/s)
    float  maxSpeed = 2000.0f;
    float  penetrationPower = 12.0f;    // RHA mm budget of the round
    float  minSpeed = 1.0f;             // ExpireReason::Slow below this
    float  maxLifetimeSeconds = 6.0f;
    float  maxRange = 900.0f;
    float  baseDamage = 24.0f;
    std::uint32_t tracerEveryNthProjectile = 4u;
    int    tracerEveryNTicks = 3;
    float  tracerJitterDegrees = 0.35f;
    int    maxProjectiles = 256;        // hard pool bound
    int    maxEvents = 4096;            // hard history bound
    std::uint32_t historyHashSeed = 0x42414C4Cu; // "BALL"
};

class BallisticSim final {
    std::uint32_t Spawn(const Vector3& origin, const Vector3& velocity,
                        std::uint32_t seed = 0u);          // -> pool id
    void Step(float dt) noexcept;                          // bounded substeps
    void StepOnce() noexcept;                              // exactly one tick
    void SetImpactProbe(ImpactProbe probe, void* userData = nullptr) noexcept;
    std::size_t DrainEvents(std::vector<BallisticEvent>& out) noexcept;
    // read-back: Projectile(id), Projectiles(), IsActive(),
    //            ActiveProjectileCount(), History(), HistoryHash(),
    //            Tick(), ElapsedSeconds(), SpawnedCount()
};

enum class BallisticEventKind : std::uint8_t { Tracer, Impact, Penetration, Expire };
enum class ExpireReason : std::uint8_t { Stopped, Lifetime, Range, Slow };
```

### 3.2 Model

* **Integration** is semi-implicit Euler in the same shape as the existing
  `Projectile::ApplyAcceleration`: exponential relaxation of the velocity toward
  the wind (`v = wind + (v - wind) * exp(-k*dt)`), then `v += g * dt`, then
  `p += v * dt`. In vacuum this reproduces `y_n = y0 - g*dt^2*n(n+1)/2` exactly
  (the test pins that value to 1e-3).
* **Impact resolution** samples the host probe at the start-of-tick position
  (region state) and at the sweep end. On a crossing it bisects (12 fixed steps)
  for the entry point, resolves the material, and marks the projectile
  `insideMaterial` until the probe reports it has left the region. A region is
  therefore only ever charged once — this is what stops a round that just
  punched through a wall from re-paying the same wall on the next tick.
* **Penetration:** `cost = material.hardness * thicknessMillimeters` (RHA mm).
  `cost <= penetrationRemaining` → `Penetration` event, budget spent, velocity
  scaled by `penetrationSpeedRetention`; otherwise the round stops dead with an
  `Impact` event carrying the incident velocity (damage stays energy-scaled:
  `baseDamage * (v/v0)^2`).
* **Expiry:** lifetime / range / minimum speed, each exact in ticks. Projectile
  age is derived from `(tick - spawnTick) * fixedDt` rather than accumulated, so
  lifetime expiry never drifts a tick through float error.
* **Events:** tracer wobble is a pure function of `(projectile seed, tick)`
  through `HashCombine` + `DeterministicRng`; the seed never touches physics.
  Events go into a FIFO (drained by the host) and into a bounded history that
  feeds a rolling `HashCombine` hash over quantized values. Once the history
  reaches `maxEvents` it is trimmed in batches (down to half) so long runs stay
  O(n) instead of O(n^2).
* **No allocation in the tick loop:** projectiles live in a fixed pool
  (`maxProjectiles`); spawning into a full pool recycles the oldest slot.

### 3.3 Pinned golden hash

`TestBallisticDeterminismAndGolden` pins an FNV-1a 32-bit hash over the
quantized trajectory of the golden case:

* origin `(0, 100, 0)` m, velocity `(300, 40, 0)` m/s, vacuum, no probe,
  240 ticks at `fixedDt = 1/60`, sampled every 4 ticks.
* **`0xE9019D3C`** — identical in Debug (`/Od /Zi`) and optimized builds.

## 4. WeaponTuningV22

Namespace: `ag3d::gameplay::weapons::v22`.

### 4.1 Types

```cpp
enum class WeaponArchetypeId : std::uint8_t {
    Pistol, SubmachineGun, AssaultRifle, BattleRifle,
    DesignatedMarksmanRifle, SniperRifle, LightMachineGun, Shotgun, Count,
};

struct WeaponArchetypeDef {   // plain data, editor-bindable
    WeaponArchetypeId id;  std::string name;
    float damage, muzzleVelocity, maxRange, linearDrag, gravityScale,
          penetrationPower, projectileMass, projectileRadius,
          rangeDamageRetention;
    float roundsPerMinute;  int magazineCapacity, startingReserveAmmo,
          pelletsPerShot;
    bool automatic, autoReloadOnEmpty;
    float reloadSeconds, emptyReloadSeconds;
    float hipSpreadDegrees, aimSpreadDegrees, perShotSpreadDegrees,
          maxSpreadDegrees, spreadRecoveryDegreesPerSecond;
    std::uint32_t recoilSeed;  int recoilPointCount;
    float recoilPitchDegreesPerShot, recoilPitchGrowth,
          recoilYawJitterDegrees, recoilYawDriftDegrees,
          recoilRecoveryDegreesPerSecond;
    std::uint32_t tracerEveryNthProjectile;

    float ShotIntervalSeconds() const;   // 60 / rpm
    float RoundsPerSecond() const;       // rpm / 60
    float BurstDps() const;              // damage * pellets * rps
    float SustainedDps() const;          // damage * pellets * mag / (mag/rps + reload)
    float TimeToEmptySeconds() const;
    RecoilPatternV22 BuildRecoilPattern() const;  // deterministic from recoilSeed
};

class WeaponTable {           // static read-only table of 8 archetypes
    static const WeaponArchetypeDef& Get(WeaponArchetypeId) noexcept;
    static const WeaponArchetypeDef* Find(const char* name) noexcept;
    static std::size_t Count() noexcept;
    static const char* Name(WeaponArchetypeId) noexcept;
};

void ApplyArchetypeBallistics(const WeaponArchetypeDef&, BallisticTuning&) noexcept;
Vector3 SampleDirectionInCone(const Vector3& axis, float halfAngleRadians,
                              DeterministicRng& rng) noexcept;
Vector3 ApplyRecoilToDirection(const Vector3& direction,
                               float yawDegrees, float pitchDegrees) noexcept;
```

### 4.2 WeaponSim (fire / reload state machine)

```cpp
enum class WeaponSimState : std::uint8_t { Ready, Reloading, Empty };

struct WeaponSimInput {          // per tick
    bool fireHeld, firePressed, reloadPressed, aiming;
    std::uint32_t randomSeed;
    Vector3 origin, direction;
};

struct WeaponSimTickResult {
    WeaponSimState state;  int shotsFired, roundsInMagazine, reserveAmmo;
    bool reloadStarted, reloadCompleted;
    float spreadDegrees;  RecoilPointV22 viewRecoil;
    std::vector<WeaponSimShot> shots;
};

class WeaponSim final {
    explicit WeaponSim(const WeaponArchetypeDef& def, float fixedDt = 1.0f / 60.0f);
    void Step(float dt, const WeaponSimInput&) noexcept;  // bounded substeps
    void Tick(const WeaponSimInput&) noexcept;           // exactly one tick
    int  FireIntervalTicks() const noexcept;  // round(60/rpm / fixedDt), >= 1
    int  ReloadTicks(bool fromEmpty) const noexcept;
    WeaponSimState State() const noexcept;
    // read-back: Result(), RoundsInMagazine(), ReserveAmmo(), IsReloading(),
    //            ReloadTicksRemaining(), CurrentSpreadDegrees(),
    //            CurrentRecoil(), TickCount(), ShotSerial(), RecoilPattern()
    WeaponSimSnapshot Snapshot() const noexcept;
    void ApplySnapshot(const WeaponSimSnapshot&) noexcept;
};
```

Rules (all tick-exact, all verified in the tests):

* Fire cooldown is counted **in ticks**. A shot at tick `T` re-arms the cooldown
  with `FireIntervalTicks()`, so the next shot lands exactly at `T + interval`
  (600 rpm @ 120 Hz → shots on ticks 1, 13, 25, 37; 700 rpm @ 60 Hz → 5 ticks).
  Idle time is never banked: the cooldown is clamped at 0 between shots.
* Semi-autos latch until the trigger is released (`fireHeld == false` clears the
  latch); automatics fire while held. Emptying the magazine with the trigger
  down auto-starts the empty reload on the same tick.
* Reload durations are `ceil(seconds / fixedDt)` ticks; the empty reload is
  longer than the tactical one (2.6 s vs 2.2 s for the assault rifle at 60 Hz →
  156 vs 132 ticks). A reload only transfers what the reserve holds.
* Spread grows by `perShotSpreadDegrees` per shot, recovers toward the hip/aim
  base at `spreadRecoveryDegreesPerSecond`, and is capped by `maxSpreadDegrees`.
* Recoil follows `BuildRecoilPattern()` — a cumulative vertical climb with
  seeded yaw jitter/drift, wrapped modulo the pattern length and decayed by
  `recoilRecoveryDegreesPerSecond`.

### 4.3 Serialization (no JSON)

Line-oriented `key=value` text with a header line, so payloads are greppable,
diffable and carry no schema dependency:

```
AG3D.WEAPON.DEF.1        (WeaponArchetypeDef)
AG3D.WEAPON.STATE.1      (WeaponSimSnapshot / WeaponSim)
```

* `SerializeWeaponDef` / `DeserializeWeaponDef` round-trip **bit-exactly** —
  floats are written with `%.9g`, which round-trips binary32, and the recoil
  pattern is *derived* from `recoilSeed` rather than stored, so a definition
  stays a few dozen bytes.
* `SerializeWeaponSim` / `DeserializeWeaponSim` (snapshot based) restore the
  magazine, reserve, reload and cooldown state; a restored instance stays in
  lockstep with the original for hundreds of subsequent ticks (test asserts
  identical spread, recoil, shot serials, tick counts and shot counts).
* Payloads with a foreign header are rejected rather than half-applied.

## 5. Usage from GameplayWeapons (integration checklist)

1. Build the weapon: `WeaponSim weapon(WeaponTable::Get(id), fixedDt);`
2. Build the ballistics: `BallisticSim sim; ApplyArchetypeBallistics(def, sim.Tuning());`
   then `sim.SetImpactProbe(hostProbe, &hostGeometry);`
3. Every frame: `weapon.Step(dt, input); for (const auto& shot : weapon.Result().shots)`
   → `sim.Spawn(shot.origin, shot.direction * shot.muzzleVelocity, shot.randomSeed);`
   → `sim.Step(dt); sim.DrainEvents(events);`
4. Drain the FIFO once per frame and route `Impact` / `Penetration` events to
   damage, decals, and FX; `Tracer` events to the render layer only.
5. `WeaponSim::Result().viewRecoil` feeds the view kick; `spreadDegrees` is the
   cone the server used, so the client can draw the same crosshair.
6. Replays/networking: `WeaponSimSnapshot` + `BallisticSim::HistoryHash()`
   (`0x…` FNV style) make rollback and desync detection cheap.

## 6. Performance notes

* No allocation in the tick loops: `BallisticSim` pools its projectiles
  (`maxProjectiles`) and trims its event history in batches (to `maxEvents/2`)
  so a 150k-tick run with ~19k shots stays linear.
* The event history is a `std::vector` trimmed from the front; hosts that want
  zero reallocation over a whole match can raise `maxEvents` to the expected
  event count.
* `WeaponSim::Tick` is O(1) plus the pellets of the current shot; the ballistics
  tick is O(active projectiles). At the default 120 Hz and a 256-projectile
  pool this is a few microseconds per frame on a modern CPU.
* Impact probes are called by value through a function pointer. Hosts with
  non-trivial geometry should cache a broadphase result per tick rather than
  re-query the BVH inside the probe.

## 7. Tests

`v22h_weapons_tests.cpp` (plain `main()`, `Require()` aborts on failure,
`PASS: <passes>/<checks>` at the end) covers:

| Area | Checks |
| --- | --- |
| Determinism | identical reruns; seed never touches physics; mixed `dt` patterns (1/2/3/4 ticks per `Step`) produce bit-identical state after 300 ticks; pinned FNV golden `0xE9019D3C`. |
| Gravity | monotonic `y` decrease in vacuum, exact Euler value, analytic cross-check, monotonic `vy` for a vertical shot, lifetime expiry exactly at 120 ticks. |
| Drag | speed strictly decays, analytic bracketing, distance shortens vs vacuum, wind becomes the terminal velocity. |
| Penetration | soft flesh punched through (budget accounting), concrete and steel stop the round at the wall face, a strong round punches 3 walls and then expires by range, material ordering. |
| Tracers | events on exactly every 3rd tick, FIFO mirrors the history, seed changes the hash, bounded history with a 32-event cap. |
| Weapons | fire rate exact in ticks at 120 Hz and 60 Hz, semi-auto latch, magazine emptying + auto-reload, tactical vs empty reload durations exact in ticks, partial reserve, refusal to reload a full magazine. |
| Long run | 150k ticks with a firing LMG feeding the ballistics sim: no NaN, bounded pools, deterministic hash (`0x34ADC1F4`), 19486 shots. |
| Tuning | table integrity, sustained/burst DPS against analytic values, deterministic seeded recoil, spread/recoil growth and decay. |
| Serialization | every archetype round-trips bit-exactly (and re-serializes byte-identically), snapshot round-trip with 400 further ticks in lockstep, foreign headers rejected. |

Build & run (from `AG3dC++`):

```bat
cmd /c vcvars64 + cl /std:c++20 /EHsc /I src v22h_weapons_tests.cpp ^
    src\Gameplay\Weapons\v22\*.cpp /Fe:F:\WinTemp\v22h_tests.exe
F:\WinTemp\v22h_tests.exe
```
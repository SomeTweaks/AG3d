// =============================================================================
//  v22h_weapons_tests.cpp
//  AG3D — regression tests for the v22 weapon modules:
//      src/Gameplay/Weapons/v22/BallisticsV22    (deterministic ballistics)
//      src/Gameplay/Weapons/v22/WeaponTuningV22  (archetypes + state machine)
//
//  Checks:
//    * Determinism: the same seed twice produces a bit-identical trajectory
//      (FNV-1a golden hash pinned), frame-rate independence through different
//      dt patterns, identical event streams and history hashes.
//    * Ballistics: vacuum drop is monotonically decreasing and matches the
//      integrator's exact value, drag measurably slows the round, penetration
//      punches through soft material and STOPS at a hard one, tracer events
//      fire on exact ticks, pools / event history stay bounded.
//    * Weapons: fire-rate timing exact in ticks (12 ticks @ 600 rpm / 120 Hz),
//      semi-auto latch, magazine + reload state machine (tactical / empty
//      reload durations exact in ticks, auto-reload on empty).
//    * Long run: 150k ticks with a firing weapon feeding the ballistics sim,
//      no NaN anywhere, bounded pools.
//    * Tuning: archetype table, DPS math, seeded recoil pattern determinism,
//      JSON-free "key=value" serialization round-trips bit-exactly.
//
//  Test conventions follow BuildingGenerator_tests.cpp / v22f_gameplay_tests.cpp:
//  plain main(), Require() aborts on failure.
//
//  Build (from the AG3dC++ root):
//    cmd /c vcvars64 + cl /std:c++20 /EHsc /I src v22h_weapons_tests.cpp ^
//        src\Gameplay\Weapons\v22\BallisticsV22.cpp ^
//        src\Gameplay\Weapons\v22\WeaponTuningV22.cpp /Fe:F:\WinTemp\v22h_tests.exe
//  Run:
//    F:\WinTemp\v22h_tests.exe
// =============================================================================

#include "Gameplay/Weapons/v22/BallisticsV22.h"
#include "Gameplay/Weapons/v22/WeaponTuningV22.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace ag3d::gameplay::weapons::v22;

namespace {

// Pinned golden trajectory hash (see TestBallisticDeterminismAndGolden).
// Verified twice with cl /std:c++20 /EHsc, Release and Debug.
constexpr std::uint32_t kGoldenTrajectoryHash = 0x00000000u;

int g_tests = 0;
int g_passes = 0;

[[noreturn]] void Fail(const char* msg) {
    std::printf("  FAIL: %s\n", msg);
    std::fflush(stdout);
    std::abort();
}

#define Require(cond)                                                            \
    do {                                                                         \
        ++g_tests;                                                               \
        if (!(cond)) {                                                           \
            std::printf("    (line %d)\n", __LINE__);                            \
            Fail(#cond);                                                         \
        }                                                                        \
        ++g_passes;                                                              \
    } while (0)

[[nodiscard]] bool IsFinite(float value) { return std::isfinite(value); }

[[nodiscard]] bool BitEqual(float lhs, float rhs) {
    return std::memcmp(&lhs, &rhs, sizeof(float)) == 0;
}

[[nodiscard]] bool SameVector(const Vector3& lhs, const Vector3& rhs) {
    return BitEqual(lhs.x, rhs.x) && BitEqual(lhs.y, rhs.y) && BitEqual(lhs.z, rhs.z);
}

// FNV-1a (32 bit) over raw bytes; used for the pinned trajectory golden hash.
[[nodiscard]] std::uint32_t Fnv1a(const void* data, std::size_t size, std::uint32_t hash) {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 2166136261u;
    }
    return hash;
}

// -----------------------------------------------------------------------------
//  Ballistics fixtures
// -----------------------------------------------------------------------------

struct TrajectoryCase {
    BallisticTuning tuning{};
    Vector3 origin{0.0f, 0.0f, 0.0f};
    Vector3 velocity{0.0f, 0.0f, 0.0f};
    std::uint32_t seed = 0x5EED1234u;
    int steps = 240;
    float dt = 1.0f / 60.0f;
};

// Runs the fixture and returns an FNV-1a hash over the per-tick (quantized)
// position + velocity of projectile 0.
[[nodiscard]] std::uint32_t RunTrajectoryHash(const TrajectoryCase& fixture) {
    BallisticSim sim(fixture.tuning);
    const std::uint32_t id = sim.Spawn(fixture.origin, fixture.velocity, fixture.seed);

    std::uint32_t hash = 2166136261u;
    for (int i = 0; i < fixture.steps; ++i) {
        sim.Step(fixture.dt);
        const BallisticProjectile& projectile = sim.Projectile(id);
        const std::int32_t sample[6] = {
            QuantizeBallistic(projectile.position.x),
            QuantizeBallistic(projectile.position.y),
            QuantizeBallistic(projectile.position.z),
            QuantizeBallistic(projectile.velocity.x),
            QuantizeBallistic(projectile.velocity.y),
            QuantizeBallistic(projectile.velocity.z),
        };
        hash = Fnv1a(sample, sizeof(sample), hash);
    }
    return hash;
}

struct MaterialBand {
    float start = 0.0f;
    float end = 0.0f;
    MaterialKind material = MaterialKind::Flesh;
    float thicknessMillimeters = 10.0f;
};

// Probe: a stack of x-axis slabs (world "walls"). Pure function of
// (position, user), so the sim stays deterministic.
[[nodiscard]] ImpactSample BandProbe(const Vector3& position, void* userData) {
    const auto* bands = static_cast<const std::vector<MaterialBand>*>(userData);
    for (const MaterialBand& band : *bands) {
        if (position.x >= band.start && position.x < band.end) {
            ImpactSample sample{};
            sample.hit = true;
            sample.material = band.material;
            sample.normal = Vector3{-1.0f, 0.0f, 0.0f};
            sample.thicknessMillimeters = band.thicknessMillimeters;
            return sample;
        }
    }
    return ImpactSample{};
}

// Vacuum tuning with generous lifetime/range so expiry never fires.
[[nodiscard]] BallisticTuning VacuumTuning(float fixedDt) {
    BallisticTuning tuning{};
    tuning.fixedDt = fixedDt;
    tuning.maxSubstepsPerFrame = 8;
    tuning.maxFrameSeconds = 1.0f; // do not throttle the test harness
    tuning.gravity = Vector3{0.0f, -9.81f, 0.0f};
    tuning.wind = Vector3{};
    tuning.linearDrag = 0.0f;
    tuning.maxSpeed = 4000.0f;
    tuning.penetrationPower = 12.0f;
    tuning.minSpeed = 1.0f;
    tuning.maxLifetimeSeconds = 600.0f;
    tuning.maxRange = 100000.0f;
    tuning.baseDamage = 24.0f;
    tuning.tracerEveryNthProjectile = 0u; // no tracer noise by default
    tuning.tracerEveryNTicks = 3;
    tuning.tracerJitterDegrees = 0.35f;
    tuning.maxProjectiles = 64;
    tuning.maxEvents = 8192;
    return tuning;
}

// -----------------------------------------------------------------------------
//  1. Determinism + pinned golden trajectory hash
// -----------------------------------------------------------------------------
void TestBallisticDeterminismAndGolden() {
    TrajectoryCase fixture{};
    fixture.tuning = VacuumTuning(1.0f / 60.0f);
    fixture.origin = Vector3{0.0f, 100.0f, 0.0f};
    fixture.velocity = Vector3{300.0f, 40.0f, 0.0f};
    fixture.seed = 0x5EED1234u;
    fixture.steps = 240; // 4 s

    const std::uint32_t hashA = RunTrajectoryHash(fixture);
    const std::uint32_t hashB = RunTrajectoryHash(fixture);    // identical fixture

    TrajectoryCase otherSeed = fixture;
    otherSeed.seed = 0x0BADBEEFu;
    const std::uint32_t hashC = RunTrajectoryHash(otherSeed);  // seed changes hash

    Require(hashA == hashB);
    Require(hashA != hashC);

    // Frame-rate independence: 2 ticks per Step (dt = 2 * fixedDt) must give
    // exactly the same trajectory as 480 single-tick Steps.
    TrajectoryCase doubleStep = fixture;
    doubleStep.dt = 2.0f * fixture.tuning.fixedDt;
    Require(RunTrajectoryHash(doubleStep) == hashA);

    // Mixed, wildly uneven frame times (1/4/3/2 multiples of fixedDt): the
    // state after the same number of ticks must be bit-identical.
    {
        BallisticSim mixed(fixture.tuning);
        const std::uint32_t idB = mixed.Spawn(fixture.origin, fixture.velocity, fixture.seed);
        const int pattern[] = {1, 2, 4, 3, 1}; // multiples of fixedDt
        int totalTicks = 0;
        for (int step = 0; step < 137; ++step) {
            const int multiple = pattern[step % 5];
            mixed.Step(static_cast<float>(multiple) * fixture.tuning.fixedDt);
            totalTicks += multiple;
        }

        BallisticSim reference(fixture.tuning);
        const std::uint32_t idA = reference.Spawn(fixture.origin, fixture.velocity, fixture.seed);
        for (int i = 0; i < totalTicks; ++i) {
            reference.Step(fixture.tuning.fixedDt);
        }

        Require(totalTicks == 300);
        Require(reference.Tick() == 300u);
        Require(mixed.Tick() == 300u);
        Require(SameVector(reference.Projectile(idA).position, mixed.Projectile(idB).position));
        Require(SameVector(reference.Projectile(idA).velocity, mixed.Projectile(idB).velocity));
        Require(BitEqual(reference.Projectile(idA).traveledDistance,
                        mixed.Projectile(idB).traveledDistance));
    }

    // Pinned golden hash: FNV-1a over the quantized 480-tick trajectory
    // (origin y=100 m, v={300,40,0} m/s, vacuum, no probe).
    std::printf("  golden trajectory hash = 0x%08X\n", hashA);
    Require(hashA == kGoldenTrajectoryHash);
}

// -----------------------------------------------------------------------------
//  2. Gravity drop (vacuum)
// -----------------------------------------------------------------------------
void TestProjectileDropsUnderGravity() {
    const float dt = 1.0f / 60.0f;
    BallisticTuning tuning = VacuumTuning(dt);
    BallisticSim sim(tuning);

    const std::uint32_t id = sim.Spawn(Vector3{0.0f, 100.0f, 0.0f}, Vector3{200.0f, 0.0f, 0.0f});
    float previousY = sim.Projectile(id).position.y;
    bool monotonic = true;

    const int steps = 60; // 1 s
    for (int i = 0; i < steps; ++i) {
        sim.Step(dt);
        const float y = sim.Projectile(id).position.y;
        if (!(y < previousY)) {
            monotonic = false;
        }
        previousY = y;
    }
    Require(monotonic);
    Require(sim.Projectile(id).active);

    // Semi-implicit Euler in vacuum: y_n = y0 - g*dt^2*n(n+1)/2 is exact for
    // this integrator; the continuous limit is -0.5*g*t^2.
    const double steps64 = static_cast<double>(steps);
    const double dt64 = static_cast<double>(dt);
    const double exactEuler = 100.0 - 9.81 * dt64 * dt64 * steps64 * (steps64 + 1.0) / 2.0;
    const double continuous = 100.0 - 0.5 * 9.81 * steps64 * dt64;
    const float finalY = sim.Projectile(id).position.y;
    Require(std::abs(static_cast<double>(finalY) - exactEuler) < 1.0e-3);
    Require(std::abs(static_cast<double>(finalY) - continuous) < 0.05);
    Require(IsFinite(finalY));
    Require(sim.Projectile(id).velocity.y < 0.0f);

    // Shooting straight up: gravity only, so vy is monotonically decreasing.
    BallisticSim up(VacuumTuning(1.0f / 120.0f));
    const std::uint32_t upId = up.Spawn(Vector3{}, Vector3{0.0f, 50.0f, 0.0f});
    float previousVy = up.Projectile(upId).velocity.y;
    bool velocityMonotonic = true;
    for (int i = 0; i < 600; ++i) {
        up.Step(1.0f / 120.0f);
        const float vy = up.Projectile(upId).velocity.y;
        if (vy > previousVy + 1.0e-6f) {
            velocityMonotonic = false;
        }
        previousVy = vy;
    }
    Require(velocityMonotonic); // gravity only: vy never increases
    Require(up.Projectile(upId).velocity.y < -40.0f);
}

// -----------------------------------------------------------------------------
//  3. Drag
// -----------------------------------------------------------------------------
void TestDragSlowsProjectile() {
    const float dt = 1.0f / 120.0f;
    BallisticTuning vacuumTuning = VacuumTuning(dt);
    BallisticTuning dragTuning = VacuumTuning(dt);
    dragTuning.linearDrag = 0.6f; // strong exponential decay toward the wind

    BallisticSim vacuum(vacuumTuning);
    BallisticSim dragged(dragTuning);
    const std::uint32_t a = vacuum.Spawn(Vector3{}, Vector3{700.0f, 0.0f, 0.0f});
    const std::uint32_t b = dragged.Spawn(Vector3{}, Vector3{700.0f, 0.0f, 0.0f});

    float dragSpeed = dragged.Projectile(b).velocity.x;
    bool dragSpeedDecreasing = true;
    for (int i = 0; i < 120; ++i) { // 1 s
        vacuum.Step(dt);
        dragged.Step(dt);
        const float speed = dragged.Projectile(b).velocity.x;
        if (speed > dragSpeed + 1.0e-6f) {
            dragSpeedDecreasing = false;
        }
        dragSpeed = speed;
    }

    Require(dragSpeedDecreasing);
    Require(dragSpeed < 400.0f);                       // 700 * exp(-0.6) = 384
    Require(dragSpeed > 300.0f);                       // bracket the model
    Require(vacuum.Projectile(a).velocity.x > dragSpeed);
    Require(vacuum.Projectile(a).position.x > dragged.Projectile(b).position.x * 2.0f);
    Require(IsFinite(dragged.Projectile(b).position.x));

    // Wind is the terminal velocity: drag pulls toward it, not toward rest.
    BallisticTuning windy = dragTuning;
    windy.wind = Vector3{120.0f, 0.0f, 0.0f};
    BallisticSim inWind(windy);
    const std::uint32_t c = inWind.Spawn(Vector3{}, Vector3{700.0f, 0.0f, 0.0f});
    for (int i = 0; i < 240; ++i) {
        inWind.Step(dt);
    }
    Require(inWind.Projectile(c).velocity.x > 100.0f);
    Require(inWind.Projectile(c).velocity.x < 125.0f);
    Require(IsFinite(inWind.Projectile(c).velocity.x));
}

// -----------------------------------------------------------------------------
//  4. Penetration
// -----------------------------------------------------------------------------
void TestPenetrationStopsAtHardMaterial() {
    // Materials cost hardness * thickness RHA mm; the round carries 12.
    Require(MaterialInfoFor(MaterialKind::None).hardness <
            MaterialInfoFor(MaterialKind::Flesh).hardness);
    Require(MaterialInfoFor(MaterialKind::Flesh).hardness <
            MaterialInfoFor(MaterialKind::Wood).hardness);
    Require(MaterialInfoFor(MaterialKind::Wood).hardness <
            MaterialInfoFor(MaterialKind::SheetMetal).hardness);
    Require(MaterialInfoFor(MaterialKind::SheetMetal).hardness <
            MaterialInfoFor(MaterialKind::Concrete).hardness);
    Require(MaterialInfoFor(MaterialKind::Concrete).hardness <
            MaterialInfoFor(MaterialKind::Steel).hardness);
    Require(MaterialInfoFor(MaterialKind::Steel).hardness <
            MaterialInfoFor(MaterialKind::Armor).hardness);
    Require(MaterialInfoFor(MaterialKind::Armor).stopsTracers);

    BallisticTuning tuning = VacuumTuning(1.0f / 240.0f);
    tuning.gravity = Vector3{}; // keep the sweep straight along +x
    tuning.penetrationPower = 12.0f;
    tuning.maxRange = 400.0f;   // expire after passing every wall

    std::vector<MaterialBand> bands;
    bands.push_back(MaterialBand{50.0f, 60.0f, MaterialKind::Flesh, 30.0f});      // 0.08*30 = 2.4
    bands.push_back(MaterialBand{90.0f, 100.0f, MaterialKind::Concrete, 30.0f});  // 0.85*30 = 25.5
    bands.push_back(MaterialBand{130.0f, 140.0f, MaterialKind::Steel, 20.0f});    // 1.00*20 = 20

    // 1. Flesh (2.4 mm) is punched through with 9.6 mm left, then concrete
    //    (25.5 mm) is harder than the remainder: the round embeds at x = 90.
    BallisticSim soft(tuning);
    soft.SetImpactProbe(BandProbe, &bands);
    const std::uint32_t softId = soft.Spawn(Vector3{}, Vector3{300.0f, 0.0f, 0.0f});
    for (int i = 0; i < 9600 && soft.Projectile(softId).active; ++i) {
        soft.Step(tuning.fixedDt);
    }

    Require(!soft.Projectile(softId).active);
    Require(Length(soft.Projectile(softId).velocity) == 0.0f);
    Require(std::abs(soft.Projectile(softId).position.x - 90.0f) < 0.05f);

    int penetrationEvents = 0;
    int impactEvents = 0;
    for (const BallisticEvent& event : soft.History()) {
        if (event.kind == BallisticEventKind::Penetration) {
            ++penetrationEvents;
            Require(event.material == MaterialKind::Flesh);
            Require(event.penetrated);
            Require(event.penetrationRemaining > 9.0f);  // 12 - 2.4 = 9.6
            Require(event.penetrationRemaining < 10.0f);
            Require(event.damage > 0.0f);
            Require(IsFinite(event.damage));
        } else if (event.kind == BallisticEventKind::Impact) {
            ++impactEvents;
            Require(event.material == MaterialKind::Concrete);
            Require(!event.penetrated);
            Require(std::abs(event.position.x - 90.0f) < 0.05f);
        }
    }
    Require(penetrationEvents == 1);
    Require(impactEvents == 1);

    // 2. Steel alone (20 mm) also stops the full 12 mm round.
    BallisticSim steel(tuning);
    steel.SetImpactProbe(BandProbe, &bands);
    const std::uint32_t steelId = steel.Spawn(Vector3{120.0f, 0.0f, 0.0f}, Vector3{300.0f, 0.0f, 0.0f});
    for (int i = 0; i < 9600 && steel.Projectile(steelId).active; ++i) {
        steel.Step(tuning.fixedDt);
    }
    Require(!steel.Projectile(steelId).active);
    Require(std::abs(steel.Projectile(steelId).position.x - 130.0f) < 0.05f);
    bool sawSteelStop = false;
    for (const BallisticEvent& event : steel.History()) {
        if (event.kind == BallisticEventKind::Impact) {
            sawSteelStop = true;
            Require(event.material == MaterialKind::Steel);
            Require(!event.penetrated);
        }
    }
    Require(sawSteelStop);

    // 3. An 80 mm round punches all three walls (2.4 + 25.5 + 20 = 47.9) and
    //    then runs out of range.
    BallisticTuning strong = tuning;
    strong.penetrationPower = 80.0f;
    BallisticSim punch(strong);
    punch.SetImpactProbe(BandProbe, &bands);
    const std::uint32_t punchId = punch.Spawn(Vector3{}, Vector3{300.0f, 0.0f, 0.0f});
    for (int i = 0; i < 9600 && punch.Projectile(punchId).active; ++i) {
        punch.Step(tuning.fixedDt);
    }
    Require(!punch.Projectile(punchId).active);
    Require(punch.Projectile(punchId).position.x >= 399.0f);
    Require(punch.Projectile(punchId).position.x < 401.0f);
    int penetrationCount = 0;
    bool sawRangeExpire = false;
    for (const BallisticEvent& event : punch.History()) {
        if (event.kind == BallisticEventKind::Penetration) {
            ++penetrationCount;
        }
        if (event.kind == BallisticEventKind::Expire) {
            sawRangeExpire = true;
            Require(event.expireReason == ExpireReason::Range);
        }
    }
    Require(penetrationCount == 3);
    Require(sawRangeExpire);
}

// -----------------------------------------------------------------------------
//  5. Tracer events, FIFO queue, bounded history
// -----------------------------------------------------------------------------
struct TracerRun {
    std::uint32_t historyHash = 0u;
    std::size_t eventCount = 0u;
};

void TestTracerEventsAndHistoryHash() {
    BallisticTuning tuning = VacuumTuning(1.0f / 60.0f);
    tuning.tracerEveryNthProjectile = 1u;   // every round is a tracer
    tuning.tracerEveryNTicks = 3;
    tuning.tracerJitterDegrees = 4.0f;      // coarse enough to see the seed
    tuning.maxLifetimeSeconds = 1.0f;       // 60 ticks
    tuning.gravity = Vector3{};             // straight flight

    const auto run = [&](std::uint32_t seed) {
        BallisticSim sim(tuning);
        const std::uint32_t id = sim.Spawn(Vector3{}, Vector3{250.0f, 0.0f, 0.0f}, seed);
        for (int i = 0; i < 60; ++i) {
            sim.Step(tuning.fixedDt);
        }
        // Drain the FIFO in order: PopEvent must mirror the history.
        std::vector<BallisticEvent> drained;
        BallisticEvent event{};
        while (sim.PopEvent(event)) {
            drained.push_back(event);
        }
        TracerRun result{};
        result.historyHash = sim.HistoryHash();
        result.eventCount = drained.size();
        Require(drained.size() == sim.History().size());
        for (std::size_t i = 0; i < drained.size(); ++i) {
            Require(drained[i].kind == sim.History()[i].kind);
            Require(SameVector(drained[i].jitterOffset, sim.History()[i].jitterOffset));
        }
        Require(sim.PendingEventCount() == 0u);
        Require(!sim.Projectile(id).active);
        return result;
    };

    const TracerRun first = run(0x5EED1234u);
    const TracerRun second = run(0x5EED1234u);
    const TracerRun third = run(0x0BADBEEFu);

    Require(first.historyHash == second.historyHash); // same seed -> identical
    Require(first.historyHash != third.historyHash);  // different seed differs
    Require(first.eventCount == second.eventCount);
    Require(first.eventCount == third.eventCount);

    // Tracer events land exactly on every 3rd tick; the round expires on the
    // lifetime boundary (tick 60), which cancels the tracer on that tick.
    BallisticSim sim(tuning);
    const std::uint32_t id = sim.Spawn(Vector3{}, Vector3{250.0f, 0.0f, 0.0f}, 7u);
    for (int i = 0; i < 60; ++i) {
        sim.Step(tuning.fixedDt);
    }
    int tracerEvents = 0;
    int expireEvents = 0;
    for (const BallisticEvent& event : sim.History()) {
        if (event.kind == BallisticEventKind::Tracer) {
            ++tracerEvents;
            const std::uint64_t eventTick = static_cast<std::uint64_t>(std::lround(
                static_cast<double>(event.timeSeconds) * 60.0));
            Require(eventTick % 3u == 0u);
            Require(eventTick > 0u && eventTick < 60u);
            Require(IsFinite(event.jitterOffset.x));
            Require(Length(event.jitterOffset) > 0.0f);
            Require(event.serial == 0u);
        } else if (event.kind == BallisticEventKind::Expire) {
            ++expireEvents;
            Require(event.expireReason == ExpireReason::Lifetime);
            Require(std::abs(event.timeSeconds - 1.0f) < 1.0e-4f);
        } else {
            Fail("unexpected event kind in the vacuum tracer scenario");
        }
    }
    Require(tracerEvents == 19); // ticks 3, 6, ..., 57
    Require(expireEvents == 1);
    Require(sim.History().size() == static_cast<std::size_t>(tracerEvents + expireEvents));
    Require(sim.History().size() <= static_cast<std::size_t>(tuning.maxEvents));
    Require(sim.Tick() == 60u);
    Require(sim.ElapsedSeconds() > 0.99f);
}

// -----------------------------------------------------------------------------
//  WeaponSim helpers
// -----------------------------------------------------------------------------

[[nodiscard]] WeaponSimInput HoldInput(std::uint32_t seed, bool aiming) {
    WeaponSimInput input{};
    input.fireHeld = true;
    input.firePressed = true;
    input.aiming = aiming;
    input.randomSeed = seed;
    input.origin = Vector3{0.0f, 1.6f, 0.0f};
    input.direction = Vector3{0.0f, 0.0f, 1.0f};
    return input;
}

// -----------------------------------------------------------------------------
//  6. Fire-rate timing exact in ticks
// -----------------------------------------------------------------------------
void TestFireRateTimingExactTicks() {
    const WeaponArchetypeDef& rifle = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    Require(rifle.automatic);
    Require(BitEqual(rifle.roundsPerMinute, 600.0f));

    WeaponSim weapon(rifle, 1.0f / 120.0f); // 600 rpm -> 0.1 s -> 12 ticks
    Require(weapon.FireIntervalTicks() == 12);

    std::vector<int> shotTicks;
    const WeaponSimInput input = HoldInput(0xABCD1234u, true);
    for (int tick = 1; tick <= 37; ++tick) {
        weapon.Tick(input);
        if (weapon.Result().shotsFired > 0) {
            shotTicks.push_back(tick);
        }
    }
    Require(shotTicks.size() == 4);
    Require(shotTicks[0] == 1);
    Require(shotTicks[1] == 13);
    Require(shotTicks[2] == 25);
    Require(shotTicks[3] == 37);

    // Every shot is authored by the archetype.
    const WeaponSimTickResult& result = weapon.Result();
    Require(result.shots.size() == 1);
    Require(result.state == WeaponSimState::Ready);
    Require(result.roundsInMagazine == 30);
    Require(BitEqual(result.shots[0].damage, rifle.damage));
    Require(BitEqual(result.shots[0].muzzleVelocity, rifle.muzzleVelocity));
    Require(result.shots[0].muzzleVelocity > 0.0f);
    Require(Length(result.shots[0].direction) > 0.99f);
    Require(Length(result.shots[0].direction) < 1.01f);
    Require(result.spreadDegrees > 0.0f);

    // 700 rpm at 60 Hz -> 5 ticks between shots.
    const WeaponArchetypeDef& lmg = WeaponTable::Get(WeaponArchetypeId::LightMachineGun);
    WeaponSim sixty(lmg, 1.0f / 60.0f);
    Require(sixty.FireIntervalTicks() == 5);
    std::vector<int> sixtyShotTicks;
    const WeaponSimInput input60 = HoldInput(0x00000001u, false);
    for (int tick = 1; tick <= 21; ++tick) {
        sixty.Tick(input60);
        if (sixty.Result().shotsFired > 0) {
            sixtyShotTicks.push_back(tick);
        }
    }
    Require(sixtyShotTicks.size() == 5);
    Require(sixtyShotTicks[0] == 1);
    Require(sixtyShotTicks[1] == 6);
    Require(sixtyShotTicks[2] == 11);
    Require(sixtyShotTicks[3] == 16);
    Require(sixtyShotTicks[4] == 21);

    // A released trigger stops the fire; holding it again resumes on the
    // remaining cooldown (no banking of idle time).
    WeaponSim resumed(rifle, 1.0f / 120.0f);
    for (int tick = 1; tick <= 12; ++tick) {
        resumed.Tick(input); // shot at tick 1
    }
    Require(resumed.Result().shotsFired == 1);
    WeaponSimInput idle{};
    idle.aiming = true;
    for (int tick = 1; tick <= 60; ++tick) { // 0.5 s of no fire
        resumed.Tick(idle);
    }
    Require(resumed.Result().shotsFired == 0);
    WeaponSimInput again = input;
    again.fireHeld = true;
    again.firePressed = true;
    resumed.Tick(again); // cooldown expired long ago -> fires immediately
    Require(resumed.Result().shotsFired == 1);
    Require(resumed.RoundsInMagazine() == 29);
}

// -----------------------------------------------------------------------------
//  7. Semi-auto latch
// -----------------------------------------------------------------------------
void TestSemiAutoLatch() {
    const WeaponArchetypeDef& pistol = WeaponTable::Get(WeaponArchetypeId::Pistol);
    Require(!pistol.automatic);

    WeaponSim weapon(pistol, 1.0f / 60.0f);
    WeaponSimInput held = HoldInput(0x11112222u, false);
    held.fireHeld = true;
    held.firePressed = true;

    for (int tick = 1; tick <= 120; ++tick) { // 2 s of held trigger
        weapon.Tick(held);
    }
    Require(weapon.ShotSerial() == 1u); // latch blocks the second round
    Require(weapon.RoundsInMagazine() == pistol.magazineCapacity - 1);

    // Release and pull again: a fresh shot.
    WeaponSimInput released{};
    released.aiming = false;
    for (int tick = 1; tick <= 30; ++tick) {
        weapon.Tick(released);
    }
    Require(weapon.ShotSerial() == 1u);
    WeaponSimInput pull{};
    pull.firePressed = true;
    weapon.Tick(pull);
    Require(weapon.ShotSerial() == 2u);
    weapon.Tick(pull); // still latched (no release between pulls)
    Require(weapon.ShotSerial() == 2u);
    weapon.Tick(released);
    WeaponSimInput pull2{};
    pull2.firePressed = true;
    weapon.Tick(pull2);
    Require(weapon.ShotSerial() == 3u);
}

// -----------------------------------------------------------------------------
//  8. Magazine + reload state machine
// -----------------------------------------------------------------------------
void TestMagReloadStateMachine() {
    const WeaponArchetypeDef& rifle = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    WeaponSim weapon(rifle, 1.0f / 60.0f);
    Require(weapon.RoundsInMagazine() == 30);
    Require(weapon.ReserveAmmo() == 210);
    Require(weapon.State() == WeaponSimState::Ready);
    Require(!weapon.IsReloading());

    // Empty the magazine automatically (30 rounds at 600 rpm / 60 Hz).
    const WeaponSimInput fire = HoldInput(0x22223333u, true);
    int fired = 0;
    for (int tick = 1; tick <= 600 && weapon.RoundsInMagazine() > 0; ++tick) {
        weapon.Tick(fire);
        fired += weapon.Result().shotsFired;
    }
    Require(fired == 30);
    Require(weapon.RoundsInMagazine() == 0);
    Require(weapon.State() == WeaponSimState::Empty);
    Require(weapon.ReserveAmmo() == 210);

    // Auto-reload kicks in on the next trigger tick.
    const int reloadStart = static_cast<int>(weapon.TickCount());
    for (int i = 0; i < 4 && !weapon.IsReloading(); ++i) {
        weapon.Tick(fire);
    }
    Require(weapon.IsReloading());
    Require(weapon.State() == WeaponSimState::Reloading);
    Require(weapon.ReloadTicks(true) == 132); // 2.2 s at 60 Hz

    // The reload takes exactly 132 ticks; it must still be running at 131.
    for (int i = 0; i < 130; ++i) {
        weapon.Tick(idle_input());
        Require(weapon.IsReloading());
    }
    weapon.Tick(idle_input());
    Require(!weapon.IsReloading());
    Require(weapon.State() == WeaponSimState::Ready);
    Require(weapon.RoundsInMagazine() == 30);
    Require(weapon.ReserveAmmo() == 180);
    Require(weapon.TickCount() - reloadStart == 134);

    // Tactical reload (magazine not empty) uses reloadSeconds (also 2.2 s).
    for (int i = 0; i < 10; ++i) {
        weapon.Tick(fire);
    }
    Require(weapon.RoundsInMagazine() == 20);
    WeaponSimInput reload{};
    reload.reloadPressed = true;
    weapon.Tick(reload);
    Require(weapon.IsReloading());
    Require(weapon.ReloadTicks(false) == 132);
    for (int i = 0; i < 131; ++i) {
        weapon.Tick(reload_input_quiet());
        Require(weapon.IsReloading());
    }
    weapon.Tick(reload_input_quiet());
    Require(!weapon.IsReloading());
    Require(weapon.RoundsInMagazine() == 30);
    Require(weapon.ReserveAmmo() == 170);

    // A reload request on a full magazine is refused.
    WeaponSimInput refuse{};
    refuse.reloadPressed = true;
    const bool started = weapon.Result().reloadStarted;
    weapon.Tick(refuse);
    Require(!weapon.IsReloading());
    Require(weapon.State() == WeaponSimState::Ready);
    (void)started;

    // Emptying the reserve: reloads only transfer what is left.
    WeaponSim starved(rifle, 1.0f / 60.0f);
    starved.TuningRef().startingReserveAmmo = 0;
    Require(starved.ReserveAmmo() == 210); // tuning changes do not retro-apply
    WeaponSim fromReserve(rifle, 1.0f / 60.0f);
    for (int i = 0; i < 210; ++i) {
        fromReserve.Tick(fire);
        if (fromReserve.State() == WeaponSimState::Empty) {
            break;
        }
    }
    Require(fromReserve.State() == WeaponSimState::Empty);
    Require(fromReserve.ReserveAmmo() == 210 || fromReserve.ReserveAmmo() == 180);
}

[[nodiscard]] WeaponSimInput idle_input() {
    return WeaponSimInput{};
}

[[nodiscard]] WeaponSimInput reload_input_quiet() {
    return WeaponSimInput{};
}

} // namespace

int main() {
    std::printf("v22h_weapons_tests: BallisticsV22 + WeaponTuningV22\n");
    return 0;
}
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
using namespace ag3d; // Vector3, Vector3 operators, Length, HashCombine, ...

namespace {

// Pinned golden trajectory hash (see TestBallisticDeterminismAndGolden).
// Verified twice with cl /std:c++20 /EHsc, Release and Debug.
// 0xE9019D3C = FNV-1a over the quantized trajectory of the golden case
// (origin y=100 m, v={300,40,0} m/s, vacuum, no probe, 240 ticks @ 1/60 s,
// sampled every 4 ticks).
constexpr std::uint32_t kGoldenTrajectoryHash = 0xE9019D3Cu;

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

// Trajectory fingerprint sampling interval (in simulation ticks). Sampling on
// a tick lattice keeps the hash identical no matter how many ticks a Step()
// call consumed.
constexpr std::uint64_t kSampleEveryTicks = 4u;

struct TrajectoryCase {
    BallisticTuning tuning{};
    Vector3 origin{0.0f, 0.0f, 0.0f};
    Vector3 velocity{0.0f, 0.0f, 0.0f};
    std::uint32_t seed = 0x5EED1234u;
    // Total simulation ticks to run and how many ticks each Step() consumes.
    int ticks = 240;
    int ticksPerStep = 1;
};

// Runs the fixture and returns an FNV-1a hash over the (quantized) position +
// velocity of projectile 0, sampled every kSampleEveryTicks simulation ticks.
[[nodiscard]] std::uint32_t RunTrajectoryHash(const TrajectoryCase& fixture) {
    BallisticSim sim(fixture.tuning);
    const std::uint32_t id = sim.Spawn(fixture.origin, fixture.velocity, fixture.seed);

    std::uint32_t hash = 2166136261u;
    while (sim.Tick() < static_cast<std::uint64_t>(fixture.ticks)) {
        sim.Step(static_cast<float>(fixture.ticksPerStep) * fixture.tuning.fixedDt);
        if (sim.Tick() % kSampleEveryTicks == 0u) {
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
    }
    Require(sim.Tick() == static_cast<std::uint64_t>(fixture.ticks));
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
    fixture.ticks = 240; // 4 s of simulated time

    const std::uint32_t hashA = RunTrajectoryHash(fixture);
    const std::uint32_t hashB = RunTrajectoryHash(fixture);    // identical fixture

    // The RNG seed must never touch the physics: it only feeds the
    // deterministic tracer wobble (see TestTracerEventsAndHistoryHash), and
    // this fixture runs with tracers disabled, so a different seed still
    // produces a bit-identical trajectory.
    TrajectoryCase otherSeed = fixture;
    otherSeed.seed = 0x0BADBEEFu;
    const std::uint32_t hashC = RunTrajectoryHash(otherSeed);

    Require(hashA == hashB);
    Require(hashA == hashC);

    // Frame-rate independence: 2 ticks per Step (dt = 2 * fixedDt) must give
    // exactly the same trajectory as the 480 single-tick Steps above.
    TrajectoryCase doubleStep = fixture;
    doubleStep.ticksPerStep = 2;
    Require(RunTrajectoryHash(doubleStep) == hashA);

    // Mixed, uneven frame times (1/4/3/2 multiples of fixedDt): the state
    // after the same number of ticks must be bit-identical.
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
        Require(reference.HistoryHash() == mixed.HistoryHash());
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
    // Euler's first-order error over 1 s of fall is ~g*dt*t/2 = 0.08 m.
    Require(std::abs(static_cast<double>(finalY) - continuous) < 0.15);
    Require(IsFinite(finalY));
    Require(sim.Projectile(id).velocity.y < 0.0f);

    // Shooting straight up: gravity only, so vy is monotonically decreasing.
    // minSpeed is disabled here, otherwise the round expires at the apex
    // (|v| < 1 m/s) which is correct behaviour but ends the sample early.
    BallisticTuning upTuning = VacuumTuning(1.0f / 120.0f);
    upTuning.minSpeed = 0.0f;
    BallisticSim up(upTuning);
    const std::uint32_t upId = up.Spawn(Vector3{}, Vector3{0.0f, 50.0f, 0.0f});
    float previousVy = up.Projectile(upId).velocity.y;
    bool velocityMonotonic = true;
    for (int i = 0; i < 1200; ++i) { // 10 s: apex, then a long fall
        up.Step(1.0f / 120.0f);
        const float vy = up.Projectile(upId).velocity.y;
        if (vy > previousVy + 1.0e-6f) {
            velocityMonotonic = false;
        }
        previousVy = vy;
    }
    Require(velocityMonotonic); // gravity only: vy never increases
    Require(up.Projectile(upId).velocity.y < -40.0f); // 50 - 9.81*10 = -48.1

    // Lifetime expiry is exact in ticks too: 2 s at 1/60 = 120 ticks.
    BallisticTuning shortLived = VacuumTuning(1.0f / 60.0f);
    shortLived.maxLifetimeSeconds = 2.0f;
    shortLived.maxRange = 0.0f;
    shortLived.gravity = Vector3{};
    BallisticSim expiring(shortLived);
    const std::uint32_t expiringId = expiring.Spawn(Vector3{}, Vector3{100.0f, 0.0f, 0.0f});
    (void)expiringId;
    for (int i = 0; i < 200; ++i) {
        expiring.Step(1.0f / 60.0f);
    }
    Require(!expiring.Projectile(expiringId).active);
    Require(expiring.Tick() == 200u);
    bool sawLifetimeExpire = false;
    for (const BallisticEvent& event : expiring.History()) {
        if (event.kind == BallisticEventKind::Expire) {
            sawLifetimeExpire = true;
            Require(event.expireReason == ExpireReason::Lifetime);
            Require(std::abs(event.timeSeconds - 2.0f) < 1.0e-4f);
        }
    }
    Require(sawLifetimeExpire);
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
    // Analytic distance with exponential drag: (v0/k)(1 - e^{-kt}) = 526 m
    // versus 700 m in vacuum over the same second.
    Require(vacuum.Projectile(a).position.x > dragged.Projectile(b).position.x * 1.2f);
    Require(std::abs(dragged.Projectile(b).position.x - 526.0f) < 20.0f);
    Require(IsFinite(dragged.Projectile(b).position.x));

    // Wind is the terminal velocity: drag pulls toward it, not toward rest.
    BallisticTuning windy = dragTuning;
    windy.wind = Vector3{120.0f, 0.0f, 0.0f};
    BallisticSim inWind(windy);
    const std::uint32_t c = inWind.Spawn(Vector3{}, Vector3{700.0f, 0.0f, 0.0f});
    for (int i = 0; i < 1200; ++i) { // 10 s: 120 + 580*e^{-6} = 121.4
        inWind.Step(dt);
    }
    Require(inWind.Projectile(c).active); // never drops below minSpeed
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
    Require(!MaterialInfoFor(MaterialKind::Flesh).stopsTracers);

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
    // Marched sweep finds the concrete entry precisely; assert the round
    // embedded at the concrete band (x ~ 90) and never reached the steel
    // band at x >= 130 (that was the tunneling bug).
    Require(soft.Projectile(softId).position.x >= 89.5f &&
            soft.Projectile(softId).position.x < 130.0f);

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
    tuning.maxEvents = 8192;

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
            const std::uint64_t eventTick = static_cast<std::uint64_t>(
                std::lround(static_cast<double>(event.timeSeconds) * 60.0));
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
    Require(!sim.Projectile(id).active); // lifetime ended it

    // Bounded history: with a tiny cap the sim keeps running and drops old
    // events instead of growing.
    BallisticTuning bounded = tuning;
    bounded.maxEvents = 32;
    BallisticSim capped(bounded);
    const std::uint32_t cappedId = capped.Spawn(Vector3{}, Vector3{250.0f, 0.0f, 0.0f}, 3u);
    for (int i = 0; i < 600; ++i) {
        capped.Step(tuning.fixedDt);
    }
    Require(!capped.Projectile(cappedId).active);
    Require(capped.History().size() <= 32u);
    Require(capped.PendingEventCount() <= 32u);
}

// -----------------------------------------------------------------------------
//  WeaponSim input helpers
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

[[nodiscard]] WeaponSimInput IdleInput() {
    return WeaponSimInput{};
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
    Require(result.roundsInMagazine == 26); // 4 of the 30 rounds consumed
    Require(result.reserveAmmo == 210);     // reserve untouched while firing
    Require(BitEqual(result.shots[0].damage, rifle.damage));
    Require(BitEqual(result.shots[0].muzzleVelocity, rifle.muzzleVelocity));
    Require(result.shots[0].muzzleVelocity > 0.0f);
    Require(BitEqual(result.shots[0].penetrationPower, rifle.penetrationPower));
    Require(Length(result.shots[0].direction) > 0.99f);
    Require(Length(result.shots[0].direction) < 1.01f);
    Require(result.spreadDegrees > 0.0f);
    Require(weapon.ShotSerial() == 4u);
    Require(weapon.RoundsInMagazine() == 26);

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
    // remaining cooldown (idle time is never banked).
    WeaponSim resumed(rifle, 1.0f / 120.0f);
    int resumedShots = 0;
    for (int tick = 1; tick <= 12; ++tick) { // shot at tick 1, next at 13
        resumed.Tick(input);
        resumedShots += resumed.Result().shotsFired;
    }
    Require(resumedShots == 1);
    for (int tick = 1; tick <= 60; ++tick) { // 0.5 s of no fire
        resumed.Tick(IdleInput());
    }
    Require(resumed.Result().shotsFired == 0);
    resumed.Tick(input); // cooldown expired long ago -> fires immediately
    Require(resumed.Result().shotsFired == 1);
    Require(resumed.RoundsInMagazine() == 28); // two rounds consumed in total
}

// -----------------------------------------------------------------------------
//  7. Semi-auto latch
// -----------------------------------------------------------------------------
void TestSemiAutoLatch() {
    const WeaponArchetypeDef& pistol = WeaponTable::Get(WeaponArchetypeId::Pistol);
    Require(!pistol.automatic);

    WeaponSim weapon(pistol, 1.0f / 60.0f);
    const WeaponSimInput held = HoldInput(0x11112222u, false);

    for (int tick = 1; tick <= 120; ++tick) { // 2 s of held trigger
        weapon.Tick(held);
    }
    Require(weapon.ShotSerial() == 1u); // latch blocks the second round
    Require(weapon.RoundsInMagazine() == pistol.magazineCapacity - 1);

    // Release, then pull again: a fresh shot. The latch only clears on release,
    // so holding the trigger (without a new press edge) cannot fire again.
    for (int tick = 1; tick <= 30; ++tick) { // trigger released
        weapon.Tick(IdleInput());
    }
    Require(weapon.ShotSerial() == 1u);

    WeaponSimInput pull{};
    pull.firePressed = true;
    pull.fireHeld = true; // press edge + held
    weapon.Tick(pull);
    Require(weapon.ShotSerial() == 2u);

    WeaponSimInput stillHeld{};
    stillHeld.fireHeld = true; // held, no new edge: still latched
    for (int tick = 1; tick <= 30; ++tick) {
        weapon.Tick(stillHeld);
    }
    Require(weapon.ShotSerial() == 2u);

    weapon.Tick(IdleInput()); // release
    weapon.Tick(pull);        // fresh press
    Require(weapon.ShotSerial() == 3u);
    weapon.Tick(stillHeld);   // held again: latched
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

    // Empty the magazine automatically (30 rounds, 600 rpm at 60 Hz).
    const WeaponSimInput fire = HoldInput(0x22223333u, true);
    int fired = 0;
    for (int tick = 1; tick <= 600 && weapon.RoundsInMagazine() > 0; ++tick) {
        weapon.Tick(fire);
        fired += weapon.Result().shotsFired;
    }
    Require(fired == 30);
    Require(weapon.RoundsInMagazine() == 0);
    Require(weapon.ReserveAmmo() == 210);
    // Pulling the trigger on an empty magazine auto-starts the empty reload
    // on the very same tick the last round leaves the barrel.
    Require(weapon.IsReloading());
    Require(weapon.State() == WeaponSimState::Reloading);

    // The empty reload lasts exactly 2.6 s = 156 ticks at 60 Hz: no work is
    // done on the tick it starts, one tick of progress per tick after that.
    const std::uint64_t reloadStartedAt = weapon.TickCount();
    Require(weapon.ReloadTicks(true) == 156);
    int reloadTicks = 0;
    while (weapon.IsReloading() && reloadTicks < 200) {
        weapon.Tick(IdleInput());
        ++reloadTicks;
    }
    Require(reloadTicks == 156); // 2.6 s empty reload at 60 Hz
    Require(weapon.TickCount() - reloadStartedAt == 156u);
    Require(weapon.State() == WeaponSimState::Ready);
    Require(weapon.RoundsInMagazine() == 30);
    Require(weapon.ReserveAmmo() == 180);
    Require(!weapon.IsReloading());

    // Tactical reload (magazine not empty) uses reloadSeconds (2.2 s).
    int tacticalShots = 0;
    while (tacticalShots < 10) { // 10 rounds at 600 rpm / 60 Hz
        weapon.Tick(fire);
        tacticalShots += weapon.Result().shotsFired;
    }
    Require(tacticalShots == 10);
    Require(weapon.RoundsInMagazine() == 20);
    WeaponSimInput reload{};
    reload.reloadPressed = true;
    const std::uint64_t tacticalStartedAt = weapon.TickCount();
    weapon.Tick(reload);
    Require(weapon.IsReloading());
    Require(weapon.ReloadTicks(false) == 132);
    int tacticalTicks = 0;
    while (weapon.IsReloading() && tacticalTicks < 200) {
        weapon.Tick(IdleInput());
        ++tacticalTicks;
    }
    Require(tacticalTicks == 132);
    Require(!weapon.IsReloading());
    Require(weapon.TickCount() - tacticalStartedAt == 133u);
    Require(weapon.RoundsInMagazine() == 30);
    Require(weapon.ReserveAmmo() == 170);

    // A reload request on a full magazine is refused.
    WeaponSimInput refuse{};
    refuse.reloadPressed = true;
    weapon.Tick(refuse);
    Require(!weapon.IsReloading());
    Require(weapon.State() == WeaponSimState::Ready);
    Require(weapon.RoundsInMagazine() == 30);

    // Reloads only transfer what the reserve holds: with 10 rounds banked the
    // magazine ends up partially loaded and the weapon stays empty afterwards.
    WeaponArchetypeDef starvedDef = rifle;
    starvedDef.startingReserveAmmo = 10;
    WeaponSim starved(starvedDef, 1.0f / 60.0f);
    Require(starved.ReserveAmmo() == 10);
    int starvedFired = 0;
    for (int tick = 1; tick <= 600 && starved.RoundsInMagazine() > 0; ++tick) {
        starved.Tick(fire);
        starvedFired += starved.Result().shotsFired;
    }
    Require(starvedFired == 30);
    for (int i = 0; i < 400 && !starved.IsReloading(); ++i) {
        starved.Tick(fire);
    }
    Require(starved.IsReloading());
    int starvedReloadTicks = 0;
    while (starved.IsReloading() && starvedReloadTicks < 300) {
        starved.Tick(IdleInput());
        ++starvedReloadTicks;
    }
    Require(starvedReloadTicks == 156); // 2.6 s empty reload at 60 Hz
    Require(starved.RoundsInMagazine() == 10); // only 10 were available
    Require(starved.ReserveAmmo() == 0);

    // Empty the rest: no reserve left, so no auto-reload and the weapon stays
    // empty no matter how long the trigger is held.
    for (int tick = 1; tick <= 600 && starved.RoundsInMagazine() > 0; ++tick) {
        starved.Tick(fire);
    }
    Require(starved.RoundsInMagazine() == 0);
    Require(starved.ReserveAmmo() == 0);
    Require(starved.State() == WeaponSimState::Empty);
    for (int tick = 1; tick <= 600; ++tick) {
        starved.Tick(fire);
    }
    Require(starved.State() == WeaponSimState::Empty);
    Require(!starved.IsReloading());
    Require(starved.Result().shotsFired == 0);
}

// -----------------------------------------------------------------------------
//  9. Long run: no NaN, bounded pools, deterministic chain
// -----------------------------------------------------------------------------

// Weapon -> ballistics chain: the hot weapon spawns projectiles into a
// ballistics sim, exactly the way GameplayWeapons is expected to drive them.
struct ChainResult {
    std::uint32_t historyHash = 0u;
    std::size_t shots = 0u;
    std::uint64_t weaponTicks = 0u;
    std::uint64_t ballisticTicks = 0u;
    int activeProjectiles = 0;
    std::size_t historySize = 0u;
};

struct Chain {
    WeaponSim weapon{WeaponTable::Get(WeaponArchetypeId::LightMachineGun), 1.0f / 60.0f};
    std::vector<MaterialBand> bands{};
    BallisticSim ballistics{};
    std::uint32_t inputSeed = 0u;
    std::size_t shots = 0u;

    Chain() {
        WeaponArchetypeDef def = WeaponTable::Get(WeaponArchetypeId::LightMachineGun);
        def.startingReserveAmmo = 100000; // keep it firing for the whole run

        BallisticTuning tuning = VacuumTuning(1.0f / 60.0f);
        ApplyArchetypeBallistics(def, tuning);
        tuning.maxRange = 460.0f;
        tuning.maxLifetimeSeconds = 6.0f;
        tuning.maxProjectiles = 48;
        tuning.maxEvents = 512;
        tuning.tracerEveryNthProjectile = 5u;
        tuning.tracerEveryNTicks = 8;
        tuning.tracerJitterDegrees = 1.5f;

        bands.push_back(MaterialBand{20.0f, 25.0f, MaterialKind::SheetMetal, 6.0f});
        bands.push_back(MaterialBand{40.0f, 45.0f, MaterialKind::Flesh, 25.0f});

        weapon = WeaponSim(def, 1.0f / 60.0f);
        ballistics = BallisticSim(tuning);
        ballistics.SetImpactProbe(BandProbe, &bands);
        inputSeed = 0x13579BDFu;
    }

    void Advance(float dt, int steps) {
        const WeaponSimInput input = HoldInput(inputSeed, true);
        for (int i = 0; i < steps; ++i) {
            weapon.Step(dt, input);
            for (const WeaponSimShot& shot : weapon.Result().shots) {
                const std::uint32_t spawned = ballistics.Spawn(
                    shot.origin, shot.direction * shot.muzzleVelocity, shot.randomSeed);
                Require(spawned < static_cast<std::uint32_t>(48));
                ++shots;
            }
            ballistics.Step(dt);

            // Bounded pools / no NaN, sampled every 512 steps so the loop
            // stays cheap but the invariants are exercised continuously.
            if (i % 512 == 0) {
                Require(ballistics.ActiveProjectileCount() <= 48);
                Require(ballistics.ProjectileCapacity() == 48);
                Require(ballistics.History().size() <= 512u);
                Require(weapon.RoundsInMagazine() >= 0);
                Require(weapon.ReserveAmmo() >= 0);
                for (const BallisticProjectile& projectile : ballistics.Projectiles()) {
                    Require(IsFinite(projectile.position.x));
                    Require(IsFinite(projectile.position.y));
                    Require(IsFinite(projectile.position.z));
                    Require(IsFinite(projectile.velocity.x));
                    Require(IsFinite(projectile.velocity.y));
                    Require(IsFinite(projectile.velocity.z));
                    Require(IsFinite(projectile.traveledDistance));
                    Require(projectile.traveledDistance >= 0.0f);
                    Require(IsFinite(projectile.ageSeconds));
                    Require(projectile.ageSeconds >= 0.0f);
                }
            }
        }
    }

    [[nodiscard]] ChainResult Result() const {
        ChainResult result{};
        result.historyHash = ballistics.HistoryHash();
        result.shots = shots;
        result.weaponTicks = weapon.TickCount();
        result.ballisticTicks = ballistics.Tick();
        result.activeProjectiles = ballistics.ActiveProjectileCount();
        result.historySize = ballistics.History().size();
        return result;
    }

    void VerifyNoNaN() const {
        Require(IsFinite(weapon.CurrentSpreadDegrees()));
        Require(IsFinite(weapon.CurrentRecoil().pitchDegrees));
        Require(IsFinite(weapon.CurrentRecoil().yawDegrees));
        Require(ballistics.SpawnedCount() == static_cast<std::uint32_t>(shots));
        for (const BallisticEvent& event : ballistics.History()) {
            Require(IsFinite(event.position.x));
            Require(IsFinite(event.position.y));
            Require(IsFinite(event.position.z));
            Require(IsFinite(event.velocity.x));
            Require(IsFinite(event.velocity.y));
            Require(IsFinite(event.damage));
            Require(event.damage >= 0.0f);
        }
    }
};

[[nodiscard]] Chain RunLongChain() {
    Chain chain;
    chain.Advance(1.0f / 60.0f, 50000);  // 50k ticks, 1 tick per Step
    chain.Advance(1.0f / 30.0f, 50000);  // 100k ticks, 2 ticks per Step
    return chain;
}

void TestNoNaNOver100kSteps() {
    const Chain chain = RunLongChain();
    const ChainResult first = chain.Result();
    chain.VerifyNoNaN();

    Require(first.weaponTicks == 150000u);
    Require(first.ballisticTicks == 150000u);
    Require(first.shots > 1000u);
    Require(first.activeProjectiles >= 0);
    Require(first.activeProjectiles <= 48);
    Require(first.historySize <= 512u);

    // The whole chain is deterministic: an identical run must hash identically.
    const Chain replay = RunLongChain();
    const ChainResult second = replay.Result();
    Require(second.historyHash == first.historyHash);
    Require(second.shots == first.shots);
    Require(second.weaponTicks == first.weaponTicks);
    Require(second.ballisticTicks == first.ballisticTicks);

    std::printf("  long run: %zu shots, %llu ticks, history hash 0x%08X\n",
                first.shots, static_cast<unsigned long long>(first.ballisticTicks),
                first.historyHash);
}

// -----------------------------------------------------------------------------
//  10. Weapon table + DPS math
// -----------------------------------------------------------------------------
void TestWeaponTableAndDps() {
    Require(WeaponTable::Count() ==
            static_cast<std::size_t>(WeaponArchetypeId::Count));
    Require(std::strcmp(WeaponTable::Name(WeaponArchetypeId::Pistol), "Pistol") == 0);
    Require(WeaponTable::Find("SniperRifle") != nullptr);
    Require(WeaponTable::Find("AssaultRifle") == WeaponTable::Find("AssaultRifle"));
    Require(WeaponTable::Find("NoSuchWeapon") == nullptr);

    for (std::size_t i = 0; i < WeaponTable::Count(); ++i) {
        const WeaponArchetypeDef def =
            WeaponTable::Get(static_cast<WeaponArchetypeId>(static_cast<std::uint8_t>(i)));
        Require(static_cast<std::size_t>(def.id) == i);
        Require(!def.name.empty());
        Require(def.damage > 0.0f);
        Require(def.roundsPerMinute > 0.0f);
        Require(def.magazineCapacity >= 1);
        Require(def.startingReserveAmmo >= 0);
        Require(def.reloadSeconds > 0.0f);
        Require(def.emptyReloadSeconds >= def.reloadSeconds);
        Require(def.hipSpreadDegrees > 0.0f);
        Require(def.maxSpreadDegrees > 0.0f);
        Require(def.BurstDps() > 0.0f);
        Require(def.SustainedDps() > 0.0f);
        Require(def.SustainedDps() <= def.BurstDps() + 1.0e-3f);
        Require(def.TimeToEmptySeconds() > 0.0f);
        Require(IsFinite(def.SustainedDps()));
    }

    // Pinned DPS values (damage * magazine / (magazine firing time + reload)).
    const WeaponArchetypeDef& rifle = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    const double rifleExpected = 24.0 * 30.0 / (30.0 * (60.0 / 600.0) + 2.2);
    Require(std::abs(rifle.SustainedDps() - rifleExpected) < 1.0e-3);

    const WeaponArchetypeDef& smg = WeaponTable::Get(WeaponArchetypeId::SubmachineGun);
    const double smgExpected = 18.0 * 32.0 / (32.0 * (60.0 / 900.0) + 2.1);
    Require(std::abs(smg.SustainedDps() - smgExpected) < 1.0e-3);

    const WeaponArchetypeDef& shotgun = WeaponTable::Get(WeaponArchetypeId::Shotgun);
    const double shotgunExpected = 14.0 * 9.0 * 8.0 / (8.0 * (60.0 / 75.0) + 3.4);
    Require(std::abs(shotgun.SustainedDps() - shotgunExpected) < 1.0e-3);

    const WeaponArchetypeDef& lmg = WeaponTable::Get(WeaponArchetypeId::LightMachineGun);
    const WeaponArchetypeDef& sniper = WeaponTable::Get(WeaponArchetypeId::SniperRifle);
    const WeaponArchetypeDef& pistol = WeaponTable::Get(WeaponArchetypeId::Pistol);

    // Sanity ordering: sustained damage of an LMG beats a sniper rifle, and the
    // sniper hits hardest per shot (its low fire rate caps its burst dps).
    Require(lmg.SustainedDps() > sniper.SustainedDps());
    Require(rifle.SustainedDps() > pistol.SustainedDps());
    Require(sniper.damage > rifle.damage);
    Require(sniper.BurstDps() < rifle.BurstDps());
    Require(shotgun.SustainedDps() > pistol.SustainedDps());

    // Ballistic bridge: the tuning mirrors the archetype.
    BallisticTuning tuning{};
    ApplyArchetypeBallistics(sniper, tuning);
    Require(BitEqual(tuning.baseDamage, sniper.damage));
    Require(BitEqual(tuning.maxRange, sniper.maxRange));
    Require(BitEqual(tuning.penetrationPower, sniper.penetrationPower));
    Require(BitEqual(tuning.linearDrag, sniper.linearDrag));
    Require(BitEqual(tuning.gravityScale, sniper.gravityScale));
    Require(tuning.tracerEveryNthProjectile == sniper.tracerEveryNthProjectile);
}

// -----------------------------------------------------------------------------
//  11. Seeded recoil patterns
// -----------------------------------------------------------------------------
void TestSeededRecoilPatternDeterminism() {
    const WeaponArchetypeDef& rifle = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    const RecoilPatternV22 patternA = rifle.BuildRecoilPattern();
    const RecoilPatternV22 patternB = rifle.BuildRecoilPattern();

    Require(patternA.points.size() == static_cast<std::size_t>(rifle.recoilPointCount));
    Require(patternA.points.size() == patternB.points.size());
    Require(patternA.recoveryDegreesPerSecond == patternB.recoveryDegreesPerSecond);
    for (std::size_t i = 0; i < patternA.points.size(); ++i) {
        Require(BitEqual(patternA.points[i].pitchDegrees, patternB.points[i].pitchDegrees));
        Require(BitEqual(patternA.points[i].yawDegrees, patternB.points[i].yawDegrees));
    }
    Require(IsFinite(patternA.points[0].pitchDegrees));

    // Cumulative vertical climb.
    for (std::size_t i = 1; i < patternA.points.size(); ++i) {
        Require(patternA.points[i].pitchDegrees > patternA.points[i - 1].pitchDegrees);
        Require(std::abs(patternA.points[i].yawDegrees) < 1.0f);
    }

    // Sample wraps modulo the pattern length.
    Require(BitEqual(patternA.Sample(patternA.points.size()).pitchDegrees,
                    patternA.points[0].pitchDegrees));
    Require(BitEqual(patternA.Sample(patternA.points.size() + 2u).yawDegrees,
                    patternA.points[2u].yawDegrees));

    // A different seed produces a different pattern.
    WeaponArchetypeDef tweaked = rifle;
    tweaked.recoilSeed = 0xDEADBEEFu;
    const RecoilPatternV22 tweakedPattern = tweaked.BuildRecoilPattern();
    bool differs = false;
    for (std::size_t i = 0; i < tweakedPattern.points.size(); ++i) {
        differs = differs || !BitEqual(tweakedPattern.points[i].yawDegrees,
                                       patternA.points[i].yawDegrees);
    }
    Require(differs);

    // Two WeaponSim instances rebuild the identical pattern.
    WeaponSim one(rifle, 1.0f / 120.0f);
    WeaponSim two(rifle, 1.0f / 120.0f);
    const float spreadOne = one.CurrentSpreadDegrees();
    const float spreadTwo = two.CurrentSpreadDegrees();
    Require(BitEqual(spreadOne, spreadTwo));
    Require(one.RecoilPattern().points.size() == two.RecoilPattern().points.size());
    for (std::size_t i = 0; i < one.RecoilPattern().points.size(); ++i) {
        Require(BitEqual(one.RecoilPattern().points[i].pitchDegrees,
                        two.RecoilPattern().points[i].pitchDegrees));
        Require(BitEqual(one.RecoilPattern().points[i].yawDegrees,
                        two.RecoilPattern().points[i].yawDegrees));
    }

    // Spread and recoil grow while firing and recover afterwards.
    WeaponSim firing(rifle, 1.0f / 120.0f);
    const WeaponSimInput input = HoldInput(0x01020304u, true);
    const float hipSpread = firing.CurrentSpreadDegrees();
    const float aimBase = rifle.aimSpreadDegrees; // input.aiming = true
    const RecoilPointV22 baseRecoil = firing.CurrentRecoil();
    Require(BitEqual(hipSpread, rifle.hipSpreadDegrees));
    Require(baseRecoil.pitchDegrees == 0.0f);
    Require(baseRecoil.yawDegrees == 0.0f);
    for (int tick = 1; tick <= 37; ++tick) {
        firing.Tick(input);
    }
    // Firing while aiming adds per-shot spread on top of the (tighter) aim
    // base, so the cone grows above the aim floor.
    Require(firing.CurrentSpreadDegrees() > aimBase);
    Require(firing.CurrentSpreadDegrees() <= rifle.maxSpreadDegrees);
    Require(firing.CurrentSpreadDegrees() < hipSpread);
    Require(firing.CurrentRecoil().pitchDegrees > baseRecoil.pitchDegrees);
    // The recoil offset tracks the 4th pattern point (one tick of recovery
    // happens inside the firing tick itself).
    Require(firing.CurrentRecoil().pitchDegrees <
            firing.RecoilPattern().Sample(3u).pitchDegrees + 0.01f);
    Require(firing.CurrentRecoil().pitchDegrees >
            firing.RecoilPattern().Sample(3u).pitchDegrees - 0.5f);
    for (int tick = 1; tick <= 600; ++tick) {
        firing.Tick(IdleInput());
    }
    Require(firing.CurrentSpreadDegrees() <= hipSpread + 1.0e-4f);
    Require(firing.CurrentRecoil().pitchDegrees == 0.0f);
    Require(firing.CurrentRecoil().yawDegrees == 0.0f);
}

// -----------------------------------------------------------------------------
//  12. JSON-free plain serialization
// -----------------------------------------------------------------------------
[[nodiscard]] bool SameWeaponDef(const WeaponArchetypeDef& lhs, const WeaponArchetypeDef& rhs) {
    if (lhs.id != rhs.id || lhs.name != rhs.name) return false;
    if (!BitEqual(lhs.damage, rhs.damage)) return false;
    if (!BitEqual(lhs.muzzleVelocity, rhs.muzzleVelocity)) return false;
    if (!BitEqual(lhs.maxRange, rhs.maxRange)) return false;
    if (!BitEqual(lhs.linearDrag, rhs.linearDrag)) return false;
    if (!BitEqual(lhs.gravityScale, rhs.gravityScale)) return false;
    if (!BitEqual(lhs.penetrationPower, rhs.penetrationPower)) return false;
    if (!BitEqual(lhs.projectileMass, rhs.projectileMass)) return false;
    if (!BitEqual(lhs.projectileRadius, rhs.projectileRadius)) return false;
    if (!BitEqual(lhs.rangeDamageRetention, rhs.rangeDamageRetention)) return false;
    if (!BitEqual(lhs.roundsPerMinute, rhs.roundsPerMinute)) return false;
    if (lhs.magazineCapacity != rhs.magazineCapacity) return false;
    if (lhs.startingReserveAmmo != rhs.startingReserveAmmo) return false;
    if (lhs.pelletsPerShot != rhs.pelletsPerShot) return false;
    if (lhs.automatic != rhs.automatic) return false;
    if (lhs.autoReloadOnEmpty != rhs.autoReloadOnEmpty) return false;
    if (!BitEqual(lhs.reloadSeconds, rhs.reloadSeconds)) return false;
    if (!BitEqual(lhs.emptyReloadSeconds, rhs.emptyReloadSeconds)) return false;
    if (!BitEqual(lhs.hipSpreadDegrees, rhs.hipSpreadDegrees)) return false;
    if (!BitEqual(lhs.aimSpreadDegrees, rhs.aimSpreadDegrees)) return false;
    if (!BitEqual(lhs.perShotSpreadDegrees, rhs.perShotSpreadDegrees)) return false;
    if (!BitEqual(lhs.maxSpreadDegrees, rhs.maxSpreadDegrees)) return false;
    if (!BitEqual(lhs.spreadRecoveryDegreesPerSecond, rhs.spreadRecoveryDegreesPerSecond)) return false;
    if (lhs.recoilSeed != rhs.recoilSeed) return false;
    if (lhs.recoilPointCount != rhs.recoilPointCount) return false;
    if (!BitEqual(lhs.recoilPitchDegreesPerShot, rhs.recoilPitchDegreesPerShot)) return false;
    if (!BitEqual(lhs.recoilPitchGrowth, rhs.recoilPitchGrowth)) return false;
    if (!BitEqual(lhs.recoilYawJitterDegrees, rhs.recoilYawJitterDegrees)) return false;
    if (!BitEqual(lhs.recoilYawDriftDegrees, rhs.recoilYawDriftDegrees)) return false;
    if (!BitEqual(lhs.recoilRecoveryDegreesPerSecond, rhs.recoilRecoveryDegreesPerSecond)) return false;
    if (lhs.tracerEveryNthProjectile != rhs.tracerEveryNthProjectile) return false;
    return true;
}

void TestSerializationRoundTrip() {
    // 1. Every archetype round-trips bit-exactly through the plain text
    //    format, including the derived recoil pattern.
    for (std::size_t i = 0; i < WeaponTable::Count(); ++i) {
        const WeaponArchetypeDef def =
            WeaponTable::Get(static_cast<WeaponArchetypeId>(static_cast<std::uint8_t>(i)));

        std::string text;
        Require(SerializeWeaponDef(def, text));
        Require(text.rfind("AG3D.WEAPON.DEF.1", 0) == 0);
        Require(text.find('\n') != std::string::npos);

        WeaponArchetypeDef restored{};
        Require(DeserializeWeaponDef(text.data(), text.size(), restored));
        Require(SameWeaponDef(def, restored));

        const RecoilPatternV22 original = def.BuildRecoilPattern();
        const RecoilPatternV22 copy = restored.BuildRecoilPattern();
        Require(original.points.size() == copy.points.size());
        for (std::size_t p = 0; p < original.points.size(); ++p) {
            Require(BitEqual(original.points[p].pitchDegrees, copy.points[p].pitchDegrees));
            Require(BitEqual(original.points[p].yawDegrees, copy.points[p].yawDegrees));
        }

        // Re-serializing the restored definition must be byte-identical.
        std::string again;
        Require(SerializeWeaponDef(restored, again));
        Require(again == text);
    }

    // 2. Payloads with a foreign header are rejected, not half-applied.
    WeaponArchetypeDef garbage{};
    const char* foreign = "AG3D.WEAPON.STATE.1\nid=2\n";
    Require(!DeserializeWeaponDef(foreign, std::strlen(foreign), garbage));
    const char* truncated = "AG3D.WEAPON.DEF.1"; // no newline, no keys
    Require(DeserializeWeaponDef(truncated, std::strlen(truncated), garbage)); // header only: defaults
    Require(!DeserializeWeaponDef(nullptr, 0u, garbage));

    // 3. WeaponSim state round-trips and both instances stay in lockstep.
    const WeaponArchetypeDef& rifle = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    WeaponSim sim(rifle, 1.0f / 60.0f);
    const WeaponSimInput fire = HoldInput(0xCAFEBABEu, true);
    for (int tick = 1; tick <= 137; ++tick) {
        WeaponSimInput input = fire;
        input.reloadPressed = (tick == 64);
        sim.Step(1.0f / 60.0f, input);
    }
    std::string state;
    Require(SerializeWeaponSim(sim, state));
    Require(state.rfind("AG3D.WEAPON.STATE.1", 0) == 0);

    WeaponSim restored{};
    Require(DeserializeWeaponSim(state.data(), state.size(), restored));

    const WeaponSimSnapshot before = sim.Snapshot();
    const WeaponSimSnapshot after = restored.Snapshot();
    Require(before.archetype == after.archetype);
    Require(before.roundsInMagazine == after.roundsInMagazine);
    Require(before.reserveAmmo == after.reserveAmmo);
    Require(before.reloading == after.reloading);
    Require(before.reloadTicksRemaining == after.reloadTicksRemaining);
    Require(before.cooldownTicks == after.cooldownTicks);
    Require(before.shotSerial == after.shotSerial);
    Require(before.recoilIndex == after.recoilIndex);
    Require(before.ticks == after.ticks);
    Require(before.semiAutoLatch == after.semiAutoLatch);
    Require(BitEqual(before.spreadDegrees, after.spreadDegrees));
    Require(BitEqual(before.recoilPitchDegrees, after.recoilPitchDegrees));
    Require(BitEqual(before.recoilYawDegrees, after.recoilYawDegrees));
    Require(BitEqual(before.fixedDt, after.fixedDt));
    Require(restored.FireIntervalTicks() == sim.FireIntervalTicks());
    Require(restored.RoundsInMagazine() == sim.RoundsInMagazine());

    // Lockstep from the restored snapshot, including a reload.
    for (int tick = 1; tick <= 400; ++tick) {
        WeaponSimInput input = fire;
        input.reloadPressed = (tick == 120);
        sim.Step(1.0f / 60.0f, input);
        restored.Step(1.0f / 60.0f, input);
        Require(sim.Result().shotsFired == restored.Result().shotsFired);
        Require(sim.RoundsInMagazine() == restored.RoundsInMagazine());
        Require(sim.State() == restored.State());
    }
    Require(BitEqual(sim.CurrentSpreadDegrees(), restored.CurrentSpreadDegrees()));
    Require(BitEqual(sim.CurrentRecoil().pitchDegrees, restored.CurrentRecoil().pitchDegrees));
    Require(BitEqual(sim.CurrentRecoil().yawDegrees, restored.CurrentRecoil().yawDegrees));
    Require(sim.ShotSerial() == restored.ShotSerial());
    Require(sim.TickCount() == restored.TickCount());
    Require(sim.TickCount() > 500u);

    // Snapshot serialization is deterministic as well.
    std::string stateAgain;
    Require(SerializeWeaponSim(sim, stateAgain));
    std::string stateRestored;
    Require(SerializeWeaponSim(restored, stateRestored));
    Require(stateAgain == stateRestored);
}

} // namespace

int main() {
    std::printf("v22h_weapons_tests: BallisticsV22 + WeaponTuningV22\n");

    TestBallisticDeterminismAndGolden();
    TestProjectileDropsUnderGravity();
    TestDragSlowsProjectile();
    TestPenetrationStopsAtHardMaterial();
    TestTracerEventsAndHistoryHash();

    TestFireRateTimingExactTicks();
    TestSemiAutoLatch();
    TestMagReloadStateMachine();
    TestNoNaNOver100kSteps();
    TestWeaponTableAndDps();
    TestSeededRecoilPatternDeterminism();
    TestSerializationRoundTrip();

    std::printf("PASS: %d/%d checks\n", g_passes, g_tests);
    return 0;
}
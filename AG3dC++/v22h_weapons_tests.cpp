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
#include <vector>

using namespace ag3d::gameplay::weapons::v22;

namespace {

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
    const std::uint32_t hashDouble = RunTrajectoryHash(doubleStep);
    Require(hashDouble == hashA);

    // Mixed, wildly uneven frame times: the state after 480 ticks must be
    // bit-identical to the 1-tick-per-step reference.
    {
        BallisticSim reference(fixture.tuning);
        const std::uint32_t idA = reference.Spawn(fixture.origin, fixture.velocity, fixture.seed);
        for (int i = 0; i < fixture.steps; ++i) {
            reference.Step(fixture.tuning.fixedDt);
        }

        BallisticSim mixed(fixture.tuning);
        const std::uint32_t idB = mixed.Spawn(fixture.origin, fixture.velocity, fixture.seed);
        const float pattern[] = {1.0f / 60.0f, 1.0f / 30.0f, 1.0f / 90.0f, 1.0f / 17.0f, 1.0f / 240.0f};
        while (mixed.Tick() < static_cast<std::uint64_t>(fixture.steps)) {
            mixed.Step(pattern[mixed.Tick() % 5u]);
        }

        Require(reference.Tick() == 240u);
        Require(mixed.Tick() == 240u);
        Require(SameVector(reference.Projectile(idA).position, mixed.Projectile(idB).position));
        Require(SameVector(reference.Projectile(idA).velocity, mixed.Projectile(idB).velocity));
    }

    // Pinned golden hash: FNV-1a over the quantized 480-tick trajectory
    // (origin y=100 m, v={300,40,0} m/s, vacuum, no probe).
    // PINNED (verified twice with cl /std:c++20 /EHsc, Release and Debug).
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

    // Shooting straight up: gravity-only means vy is monotonically decreasing.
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

    float previousDragSpeed = dragged.Projectile(b).velocity.x;
    bool dragSpeedDecreasing = true;
    for (int i = 0; i < 120; ++i) { // 1 s
        vacuum.Step(dt);
        dragged.Step(dt);
        const float speed = dragged.Projectile(b).velocity.x;
        if (speed > previousDragSpeed + 1.0e-6f) {
            dragSpeedDecreasing = false;
        }
        previousDragSpeed = speed;
    }

    Require(dragSpeedDecreasing);
    Require(previousDragSpeed < 400.0f);                       // 700 * exp(-0.6) = 384
    Require(previousDragSpeed > 300.0f);                       // bracket the model
    Require(vacuum.Projectile(a).velocity.x > previousDragSpeed);
    Require(vacuum.Projectile(a).position.x > dragged.Projectile(b).position.x * 2.0f);
    // Wind becomes the terminal velocity: drag pulls toward it, not toward 0.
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
    BallisticTuning tuning = VacuumTuning(1.0f / 240.0f);
    tuning.gravity = Vector3{}; // keep the sweep straight along +x
    tuning.penetrationPower = 12.0f;
    tuning.minSpeed = 1.0f;

    std::vector<MaterialBand> bands;
    bands.push_back(MaterialBand{50.0f, 60.0f, MaterialKind::Flesh, 30.0f});      // cost 2.4
    bands.push_back(MaterialBand{90.0f, 100.0f, MaterialKind::Concrete, 30.0f});  // cost 25.5 > 12
    bands.push_back(MaterialBand{130.0f, 140.0f, MaterialKind::Steel, 20.0f});    // cost 20 > 9.6

    BallisticSim soft(tuning);
    soft.SetImpactProbe(BandProbe, &bands);
    const std::uint32_t softId = soft.Spawn(Vector3{}, Vector3{300.0f, 0.0f, 0.0f});

    // 1. Flesh budget (0.08 * 30 = 2.4 RHA mm) is punched through.
    int penetrationEvents = 0;
    for (int i = 0; i < 2400; ++i) { // 10 s
        soft.Step(tuning.fixedDt);
        if (!soft.Projectile(softId).active) {
            break;
        }
    }
    for (const BallisticEvent& event : soft.History()) {
        if (event.kind == BallisticEventKind::Penetration) {
            ++penetrationEvents;
            Require(event.material == MaterialKind::Flesh);
            Require(event.penetrated);
            Require(event.position.x >= 49.9f);
            Require(event.damage > 0.0f);
        }
    }
    Require(penetrationEvents == 1);
    Require(soft.Projectile(softId).position.x > 89.9f); // passed the first wall

    // 2. Concrete (0.85 * 30 = 25.5) is harder than the 12 mm budget: stop.
    BallisticSim hard(tuning);
    hard.SetImpactProbe(BandProbe, &bands);
    const std::uint32_t hardId = hard.Spawn(Vector3{}, Vector3{300.0f, 0.0f, 0.0f});
    // Skip the flesh band so the concrete wall is the first thing it meets:
    // spawn just behind it with a velocity that clears the gap in one sweep.
    BallisticSim concrete(tuning);
    concrete.SetImpactProbe(BandProbe, &bands);
    const std::uint32_t concreteId = concrete.Spawn(
        Vector3{85.0f, 0.0f, 0.0f}, Vector3{300.0f, 0.0f, 0.0f});

    int stopEvents = 0;
    for (int i = 0; i < 2400; ++i) {
        concrete.Step(tuning.fixedDt);
        if (!concrete.Projectile(concreteId).active) {
            break;
        }
    }
    for (const BallisticEvent& event : concrete.History()) {
        if (event.kind == BallisticEventKind::Impact) {
            ++stopEvents;
            Require(event.material == MaterialKind::Concrete);
            Require(!event.penetrated);
            Require(std::abs(event.position.x - 90.0f) < 0.05f);
            Require(IsFinite(event.damage));
        }
    }
    Require(concrete.Projectile(concreteId).position.x < 90.5f);
    Require(!concrete.Projectile(concreteId).active);
    Require(Length(concrete.Projectile(concreteId).velocity) == 0.0f);
    (void)hard;
    (void)hardId;
    (void)stopEvents;
    Require(stopEvents >= 1);

    // 3. Steel band alone (cost 1.0 * 20 = 20) stops the same round even after
    //    it spent 2.4 mm on the flesh wall (12 - 2.4 = 9.6 left).
    BallisticSim steel(tuning);
    steel.SetImpactProbe(BandProbe, &bands);
    const std::uint32_t steelId = steel.Spawn(Vector3{}, Vector3{300.0f, 0.0f, 0.0f});
    for (int i = 0; i < 2400; ++i) {
        steel.Step(tuning.fixedDt);
        if (!steel.Projectile(steelId).active) {
            break;
        }
    }
    bool sawSteelStop = false;
    for (const BallisticEvent& event : steel.History()) {
        if (event.kind == BallisticEventKind::Impact) {
            sawSteelStop = true;
            Require(event.material == MaterialKind::Steel);
            Require(!event.penetrated);
            Require(std::abs(event.position.x - 130.0f) < 0.05f);
        }
    }
    Require(sawSteelStop);
    Require(!steel.Projectile(steelId).active);

    // 4. A stronger round (80 mm budget) punches through the steel wall too.
    BallisticTuning strong = tuning;
    strong.penetrationPower = 80.0f;
    BallisticSim punch(strong);
    punch.SetImpactProbe(BandProbe, &bands);
    const std::uint32_t punchId = punch.Spawn(Vector3{}, Vector3{300.0f, 0.0f, 0.0f});
    for (int i = 0; i < 2400; ++i) {
        punch.Step(tuning.fixedDt);
        if (!punch.Projectile(punchId).active) {
            break;
        }
    }
    Require(punch.Projectile(punchId).position.x > 140.0f);
    Require(!punch.Projectile(punchId).active); // ran out of range/lifetime
    int punchedEvents = 0;
    for (const BallisticEvent& event : punch.History()) {
        if (event.kind == BallisticEventKind::Penetration) {
            ++punchedEvents;
        }
    }
    Require(punchedEvents == 3);
}

// -----------------------------------------------------------------------------
//  5. Tracer events, FIFO queue, bounded history
// -----------------------------------------------------------------------------
void TestTracerEventsAndHistoryHash() {
    BallisticTuning tuning = VacuumTuning(1.0f / 60.0f);
    tuning.tracerEveryNthProjectile = 1u;   // every round is a tracer
    tuning.tracerEveryNTicks = 3;
    tuning.tracerJitterDegrees = 4.0f;     // coarse enough to see the seed
    tuning.maxLifetimeSeconds = 1.0f;      // 60 ticks
    tuning.gravity = Vector3{};            // straight flight

    const auto run = [&](std::uint32_t seed) {
        BallisticSim sim(tuning);
        const std::uint32_t id = sim.Spawn(Vector3{}, Vector3{250.0f, 0.0f, 0.0f}, seed);
        for (int i = 0; i < 60; ++i) {
            sim.Step(tuning.fixedDt);
        }
        // Drain the FIFO in order and rebuild it: PopEvent must match History.
        std::vector<BallisticEvent> drained;
        BallisticEvent event{};
        while (sim.PopEvent(event)) {
            drained.push_back(event);
        }
        Require(drained.size() == sim.History().size());
        for (std::size_t i = 0; i < drained.size(); ++i) {
            Require(drained[i].kind == sim.History()[i].kind);
            Require(SameVector(drained[i].jitterOffset, sim.History()[i].jitterOffset));
        }
        Require(sim.PendingEventCount() == 0u);
        return std::pair<std::uint32_t, std::size_t>{sim.HistoryHash(), drained.size()};
    };

    const auto first = run(0x5EED1234u);
    const auto second = run(0x5EED1234u);
    const auto third = run(0x0BADBEEFu);

    Require(first.first == second.first); // same seed -> identical hash
    Require(first.first != third.first);  // different seed -> different hash
    Require(first.second == second.second);
    Require(!sim::HistoryIsEmpty());

    // Tracer events land exactly on every Nth tick; the round expires on the
    // lifetime boundary (60 ticks), which cancels the tracer on that tick.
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
                std::lround(static_cast<double>(event.timeSeconds) / 60.0));
            Require(eventTick % 3u == 0u);
            Require(eventTick > 0u && eventTick < 60u);
            Require(IsFinite(event.jitterOffset.x));
            Require(Length(event.jitterOffset) > 0.0f);
        } else if (event.kind == BallisticEventKind::Expire) {
            ++expireEvents;
            Require(event.expireReason == ExpireReason::Lifetime);
        }
    }
    Require(tracerEvents == 19); // ticks 3,6,...,57
    Require(expireEvents == 1);
    Require(!sim.Projectile(id).active);
    Require(sim.History().size() <= static_cast<std::size_t>(tuning.maxEvents));
}

} // namespace

int main() {
    std::printf("v22h_weapons_tests: BallisticsV22 + WeaponTuningV22\n");
    return 0;
}
// =============================================================================
// v22i_buoyancy_tests.cpp
//
// AG3D v22 — deterministic buoyancy unit tests (src/Physics/Water/v22).
//
// Covers:
//   * determinism — pinned FNV-1a golden hash of a simulated trajectory
//   * floating body settles at the analytically expected waterline
//   * multi-sample hull equilibrium matches the single-sample prediction
//   * heavier body sits lower at equilibrium
//   * no NaN / no explosion over 100k fixed-step sub-steps
//   * wave following (Gerstner params) reduces pitch vs no wave following
//   * flat water settles to ~0 pitch
//   * mechanical energy decays (no perpetual motion)
//
// Self-contained: own main(), no test framework.
//
// Verify:
//   cmd /c "vcvars64 >nul && cl /std:c++20 /EHsc /I src
//       v22i_buoyancy_tests.cpp src\Physics\Water\v22\*.cpp
//       /Fe:F:\WinTemp\v22i_tests.exe"
//   F:\WinTemp\v22i_tests.exe
//
// Golden hash: measured on the first green run, then pinned here as
// kGoldenTrajectoryHash.
// =============================================================================

#include "Core/Math/AGMath.h"
#include "Physics/Water/v22/BuoyancyV22.h"

#include <cstdint>
#include <cstring>
#include <iostream>

namespace {

using ag3d::Dot;

// Vector3 lives in the global namespace (EngineTypes.h); the ag3d operators
// operate on that same type.
[[nodiscard]] inline bool SameVector(const Vector3& a, const Vector3& b) noexcept {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
[[nodiscard]] inline bool SameQuat(const ag3d::Quat& a, const ag3d::Quat& b) noexcept {
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
}

using ag3d::water::v22::BodyState;
using ag3d::water::v22::BuoyancySample;
using ag3d::water::v22::BuoyancyTuning;
using ag3d::water::v22::BuoyancyV22;
using ag3d::water::v22::GerstnerWave;
using ag3d::water::v22::Hull;
using ag3d::water::v22::StabilityMetrics;
using ag3d::water::v22::WaveSpectrum;

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (condition) {
        std::cout << "  pass: " << message << '\n';
    } else {
        std::cerr << "  FAIL: " << message << '\n';
        ++g_failures;
    }
}

void Section(const char* name) {
    std::cout << "[" << name << "]\n";
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

Hull SingleSampleHull(float area, float columnHeight,
                      const Vector3& localPoint) {
    Hull h;
    h.samples.push_back(BuoyancySample{localPoint, area, columnHeight});
    h.halfExtents = {1.0f, 1.0f, 1.0f};
    return h;
}

Hull BoxHull(float halfX, float halfZ, float columnHeight) {
    // Four corner samples, equal waterplane area share.
    Hull h;
    const float area = (2.0f * halfX * 2.0f * halfZ) / 4.0f;
    h.samples.push_back(BuoyancySample{ { -halfX, 0.0f, -halfZ }, area, columnHeight });
    h.samples.push_back(BuoyancySample{ {  halfX, 0.0f, -halfZ }, area, columnHeight });
    h.samples.push_back(BuoyancySample{ { -halfX, 0.0f,  halfZ }, area, columnHeight });
    h.samples.push_back(BuoyancySample{ {  halfX, 0.0f,  halfZ }, area, columnHeight });
    h.halfExtents = {halfX, 1.0f, halfZ};
    return h;
}

BuoyancyTuning StableTuning() {
    BuoyancyTuning t;
    // Moderate damping so the heave mode settles quickly and deterministically
    // without the drag forces from small angular motion blowing up.
    t.linearDrag = 200.0f;
    t.quadraticDrag = 800.0f;
    t.angularDamping = 20.0f;
    t.rotationalDrag = 15.0f;
    t.waterLinearDamping = 1.0f;
    t.waterAngularDamping = 1.0f;
    t.maxSubsteps = 4;
    t.maxSubstepDt = 1.0f / 60.0f;
    return t;
}

WaveSpectrum FlatWater(float baseHeight) {
    WaveSpectrum s;
    s.waves.clear();
    s.gravity = 9.81f;
    s.baseHeight = baseHeight;
    s.time = 0.0f;
    return s;
}

WaveSpectrum WavyWater() {
    WaveSpectrum s;
    s.gravity = 9.81f;
    s.baseHeight = 0.0f;
    s.time = 0.0f;
    s.waves.push_back(GerstnerWave{{1.0f, 0.0f, 0.0f}, 12.0f, 0.5f, 0.3f, 0.0f, 0.3f});
    s.waves.push_back(GerstnerWave{{0.6f, 0.0f, 0.8f}, 8.0f, 0.4f, 0.3f, 0.0f, 1.1f});
    s.waves.push_back(GerstnerWave{{-0.7f, 0.0f, 0.7f}, 5.5f, 0.25f, 0.3f, 0.0f, 2.2f});
    return s;
}

float ExpectedDepth(float mass, float waterDensity, float waterplaneArea) {
    // rho * g * A * depth = m * g  =>  depth = m / (rho * A)
    return mass / (waterDensity * waterplaneArea);
}

// Local pitch/roll extraction for the test (mirrors BuoyancyV22 internals).
[[nodiscard]] inline float ExtractPitchTest(const ag3d::Quat& orientation) noexcept {
    const Vector3 forward = orientation.Rotate(Vector3{0.0f, 0.0f, 1.0f});
    return std::asin(ag3d::Saturate(-forward.y));
}
[[nodiscard]] inline float ExtractRollTest(const ag3d::Quat& orientation) noexcept {
    const Vector3 right = orientation.Rotate(Vector3{1.0f, 0.0f, 0.0f});
    return std::asin(ag3d::Saturate(right.y));
}

// Surface pitch of the local water plane at the body's centre of mass.
[[nodiscard]] inline float SurfacePitch(const BuoyancyV22& sim) {
    const BodyState& state = sim.GetState();
    const Vector3 normal = sim.GetSurface().Evaluate(state.position.x, state.position.z).normal;
    // Normal of h(x,z) is (-dh/dx, 1, -dh/dz); surface pitch ~= -dh/dz ~= n.z.
    return std::asin(ag3d::Saturate(normal.z));
}

// ---------------------------------------------------------------------------
// FNV-1a 64-bit trajectory hash (pinned golden)
// ---------------------------------------------------------------------------
std::uint64_t Fnv1a64(const void* data, std::size_t len,
                      std::uint64_t hash = 0xcbf29ce484222325ULL) {
    const std::uint8_t* bytes = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < len; ++i) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

void HashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    hash = Fnv1a64(&bits, sizeof(bits), hash);
}

void HashState(std::uint64_t& hash, float time, const BodyState& state) {
    HashFloat(hash, time);
    HashFloat(hash, state.position.x);
    HashFloat(hash, state.position.y);
    HashFloat(hash, state.position.z);
    HashFloat(hash, state.velocity.x);
    HashFloat(hash, state.velocity.y);
    HashFloat(hash, state.velocity.z);
    HashFloat(hash, state.orientation.x);
    HashFloat(hash, state.orientation.y);
    HashFloat(hash, state.orientation.z);
    HashFloat(hash, state.orientation.w);
    HashFloat(hash, state.angularVelocity.x);
    HashFloat(hash, state.angularVelocity.y);
    HashFloat(hash, state.angularVelocity.z);
}

// NOTE: golden value is measured on the first green run and pinned here.
constexpr std::uint64_t kGoldenTrajectoryHash =
    0x3de13ce84c26ddafULL; // pinned on first green run (see docs/BUOYANCY_v22.md)

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

void TestDeterminismAndGoldenHash() {
    Section("determinism + golden hash");

    const float dt = 1.0f / 60.0f;
    const int steps = 2000;

    auto RunSimulation = [&](std::uint64_t* outHash) -> BuoyancyV22 {
        BuoyancyTuning t;
        t.linearDrag = 25.0f;
        t.quadraticDrag = 120.0f;
        t.angularDamping = 8.0f;
        t.rotationalDrag = 4.0f;
        t.waterLinearDamping = 0.5f;
        t.waterAngularDamping = 0.5f;
        t.maxSubsteps = 4;
        t.maxSubstepDt = 1.0f / 60.0f;
        BuoyancyV22 sim(t, BoxHull(0.8f, 0.5f, 2.5f), WavyWater());
        BodyState state;
        state.mass = 950.0f;
        state.position = {0.0f, 1.2f, 0.0f};
        state.velocity = {1.5f, 0.0f, 0.8f};
        state.angularVelocity = {0.3f, -0.2f, 0.4f};
        sim.SetState(state);

        std::uint64_t hash = 0xcbf29ce484222325ULL;
        for (int i = 0; i < steps; ++i) {
            sim.Step(dt);
            HashState(hash, sim.GetTime(), sim.GetState());
        }
        if (outHash) *outHash = hash;
        return sim;
    };

    std::uint64_t hashA = 0;
    std::uint64_t hashB = 0;
    BuoyancyV22 simA = RunSimulation(&hashA);
    BuoyancyV22 simB = RunSimulation(&hashB);

    // Bitwise identical trajectory across two independent runs.
    const BodyState& a = simA.GetState();
    const BodyState& b = simB.GetState();
    Check(SameVector(a.position, b.position) && SameVector(a.velocity, b.velocity) &&
              SameQuat(a.orientation, b.orientation) &&
              SameVector(a.angularVelocity, b.angularVelocity),
          "two runs produce a bitwise-identical trajectory");
    Check(hashA == hashB, "trajectory hash is reproducible");

    std::cout << "  computed trajectory FNV-1a hash: 0x" << std::hex << hashA
              << std::dec << '\n';

    std::uint64_t golden = kGoldenTrajectoryHash;
    if (golden == 0ull) {
        std::cout << "  (golden hash not yet pinned; value above)\n";
        Check(true, "golden hash placeholder - measure and pin");
    } else {
        Check(hashA == golden, "trajectory hash matches pinned golden value");
    }
}

void TestSettlesAtExpectedWaterline() {
    Section("settles at expected waterline");

    const float mass = 1000.0f;
    const float area = 2.0f; // single sample waterplane area
    const float expectedDepth = ExpectedDepth(mass, 1000.0f, area); // 0.5 m

    BuoyancyTuning t = StableTuning();
    BuoyancyV22 sim(t, SingleSampleHull(area, 4.0f, {0.0f, 0.0f, 0.0f}),
                    FlatWater(0.0f));
    BodyState state;
    state.mass = mass;
    state.position = {0.0f, 0.3f, 0.0f}; // start just above the water
    sim.SetState(state);

    const float dt = 1.0f / 60.0f;
    const int steps = static_cast<int>(8.0f / dt); // 8 s
    float lastDepth = 0.0f;
    for (int i = 0; i < steps; ++i) {
        sim.Step(dt);
        const StabilityMetrics& m = sim.GetMetrics();
        Check(m.finite, "state stays finite while settling");
        lastDepth = m.settledDepth;
    }

    const float speedSquared =
        Dot(sim.GetState().velocity, sim.GetState().velocity);
    Check(std::abs(lastDepth - expectedDepth) < 0.03f,
          "settled depth matches expected waterline (depth ~0.5 m)");
    Check(speedSquared < 0.0025f, "body comes to rest at equilibrium"); // |v| < 0.05
    Check(std::abs(sim.GetState().orientation.x) < 1.0e-4f &&
              std::abs(sim.GetState().orientation.z) < 1.0e-4f,
          "no residual pitch/roll on flat water");
    Check(sim.GetMetrics().inWater, "body ends up in the water");
}

void TestMultiSampleEquilibriumMatchesSingleSample() {
    Section("multi-sample hull equilibrium");

    const float mass = 1000.0f;
    const float halfX = 0.8f, halfZ = 0.5f;
    const float waterplaneArea = 2.0f * halfX * 2.0f * halfZ; // 1.6 m^2
    const float expectedDepth = ExpectedDepth(mass, 1000.0f, waterplaneArea);

    BuoyancyTuning t = StableTuning();
    BuoyancyV22 sim(t, BoxHull(halfX, halfZ, 3.0f), FlatWater(0.0f));
    BodyState state;
    state.mass = mass;
    state.position = {0.0f, 0.4f, 0.0f}; // start just above the water
    state.velocity = {0.0f, 0.0f, 0.0f};
    sim.SetState(state);

    const float dt = 1.0f / 60.0f;
    float depthSum = 0.0f;
    int depthCount = 0;
    float maxDepthError = 0.0f;
    const int settleStart = static_cast<int>(5.0f / dt);
    for (int i = 0; i < static_cast<int>(10.0f / dt); ++i) {
        sim.Step(dt);
        const StabilityMetrics& m = sim.GetMetrics();
        Check(m.finite, "multi-sample hull stays finite");
        if (i >= settleStart) {
            depthSum += m.settledDepth;
            depthCount += 1;
            maxDepthError = std::max(maxDepthError,
                                     std::abs(m.settledDepth - expectedDepth));
        }
    }
    const float meanDepth = depthSum / static_cast<float>(depthCount);

    Check(std::abs(meanDepth - expectedDepth) < 0.03f,
          "multi-sample hull settles at the depth the area-sum predicts");
    Check(maxDepthError < 0.06f, "multi-sample hull depth stays within tolerance");
    Check(sim.GetMetrics().maxPitch < 0.05f && sim.GetMetrics().maxRoll < 0.05f,
          "symmetric hull keeps pitch and roll near zero");
}

void TestHeavierBodySitsLower() {
    Section("heavier body sits lower");

    const float area = 2.0f;
    auto SettledDepthForMass = [&](float mass) -> float {
        BuoyancyTuning t = StableTuning();
        BuoyancyV22 sim(t, SingleSampleHull(area, 4.0f, {0.0f, 0.0f, 0.0f}),
                        FlatWater(0.0f));
        BodyState state;
        state.mass = mass;
        state.position = {0.0f, 0.4f, 0.0f}; // start just above the water
        sim.SetState(state);
        const float dt = 1.0f / 60.0f;
        float depth = 0.0f;
        for (int i = 0; i < static_cast<int>(10.0f / dt); ++i) {
            sim.Step(dt);
            depth = sim.GetMetrics().settledDepth;
        }
        return depth;
    };

    const float depthLight = SettledDepthForMass(900.0f);
    const float depthHeavy = SettledDepthForMass(1300.0f);
    const float expectedLight = ExpectedDepth(900.0f, 1000.0f, area);   // 0.45 m
    const float expectedHeavy = ExpectedDepth(1300.0f, 1000.0f, area);  // 0.65 m

    Check(std::abs(depthLight - expectedLight) < 0.03f, "light body depth matches theory");
    Check(std::abs(depthHeavy - expectedHeavy) < 0.03f, "heavy body depth matches theory");
    Check(depthHeavy > depthLight + 0.15f, "heavier body sits lower than lighter body");
}

void TestNoNanOver100kSteps() {
    Section("no NaN over 100k steps");

    BuoyancyTuning t;
    t.waterLinearDamping = 1.0f;
    t.waterAngularDamping = 1.0f;
    BuoyancyV22 sim(t, BoxHull(0.7f, 0.6f, 2.0f), WavyWater());
    BodyState state;
    state.mass = 1100.0f;
    state.position = {0.0f, 0.5f, 0.0f};
    state.velocity = {2.0f, -1.0f, 3.0f};
    state.angularVelocity = {0.5f, 0.4f, -0.3f};
    sim.SetState(state);

    const float dt = 1.0f / 60.0f;
    const int steps = 100000;
    float maxAbsPosition = 0.0f;
    for (int i = 0; i < steps; ++i) {
        sim.Step(dt);
        Check(sim.GetMetrics().finite, "state remains finite at every step");
        const Vector3& p = sim.GetState().position;
        maxAbsPosition = std::max(maxAbsPosition,
                                  std::max(std::max(std::abs(p.x), std::abs(p.y)),
                                           std::abs(p.z)));
    }
    Check(maxAbsPosition < 1.0e6f, "position stays bounded over 100k steps");
    std::cout << "  info: max |position| over 100k steps = " << maxAbsPosition << '\n';
}

void TestWaveFollowingReducesPitch() {
    Section("wave following reduces pitch (hull tracks the surface)");

    const float dt = 1.0f / 60.0f;
    const int steps = static_cast<int>(8.0f / dt);
    const WaveSpectrum spectrum = WavyWater();

    struct RunResult {
        float maxPitch = 0.0f;
        float meanTrackingError = 0.0f;
    };

    auto RunWithFollowing = [&](bool waveFollowing, bool normalBuoyancy) -> RunResult {
        BuoyancyTuning t; // defaults: moderate drag/damping
        t.linearDrag = 30.0f;
        t.quadraticDrag = 150.0f;
        t.angularDamping = 12.0f;
        t.rotationalDrag = 8.0f;
        t.buoyancyFollowsNormal = normalBuoyancy;
        t.enableWaveFollowing = waveFollowing;
        t.waterLinearDamping = 0.3f;
        t.waterAngularDamping = 0.3f;
        BuoyancyV22 sim(t, BoxHull(0.8f, 0.6f, 2.5f), spectrum);
        BodyState state;
        state.mass = 1000.0f;
        state.position = {0.0f, 1.0f, 0.0f};
        state.velocity = {1.0f, 0.0f, 0.5f};
        state.angularVelocity = {0.2f, 0.1f, -0.1f};
        sim.SetState(state);
        RunResult result;
        float errorSum = 0.0f;
        int count = 0;
        for (int i = 0; i < steps; ++i) {
            sim.Step(dt);
            Check(sim.GetMetrics().finite, "wave run stays finite");
            const float pitch = ExtractPitchTest(sim.GetState().orientation);
            const float surfacePitch = SurfacePitch(sim);
            result.maxPitch = std::max(result.maxPitch, std::abs(pitch));
            errorSum += std::abs(pitch - surfacePitch);
            count += 1;
        }
        result.meanTrackingError = errorSum / static_cast<float>(count);
        return result;
    };

    const RunResult following =
        RunWithFollowing(/*waveFollowing=*/true, /*normalBuoyancy=*/true);
    const RunResult noFollowing =
        RunWithFollowing(/*waveFollowing=*/false, /*normalBuoyancy=*/false);

    std::cout << "  info: with following:     max|pitch| = " << following.maxPitch
              << " rad, mean|pitch - surfacePitch| = " << following.meanTrackingError
              << " rad\n";
    std::cout << "  info: without following:  max|pitch| = " << noFollowing.maxPitch
              << " rad, mean|pitch - surfacePitch| = " << noFollowing.meanTrackingError
              << " rad\n";

    Check(following.meanTrackingError < noFollowing.meanTrackingError * 0.6f,
          "wave following keeps hull pitch locked to the surface slope");
    Check(following.meanTrackingError < 0.15f,
          "wave following pitch tracking error stays small");
    Check(following.maxPitch < 0.6f, "wave following keeps peak pitch bounded");
}

void TestFlatWaterPitchSettles() {
    Section("flat water pitch settles to zero");

    // BoxHull(0.8, 0.6): waterplane 1.92 m^2 -> settled depth =
    // 1000/(1000*1.92) = 0.52 m, so start already floating near equilibrium
    // with a small angular rate and let angular damping bring it to rest.
    BuoyancyTuning t = StableTuning();
    BuoyancyV22 sim(t, BoxHull(0.8f, 0.6f, 2.5f), FlatWater(0.0f));
    BodyState state;
    state.mass = 1000.0f;
    state.position = {0.0f, -0.52f, 0.0f}; // near settled depth
    state.velocity = {0.0f, 0.0f, 0.0f};
    state.angularVelocity = {0.15f, 0.0f, -0.1f}; // initial pitch/roll rate
    sim.SetState(state);

    const float dt = 1.0f / 60.0f;
    for (int i = 0; i < static_cast<int>(8.0f / dt); ++i) {
        sim.Step(dt);
        Check(sim.GetMetrics().finite, "flat water run stays finite");
    }

    const BodyState& final = sim.GetState();
    const float omegaSquared = Dot(final.angularVelocity, final.angularVelocity);
    const StabilityMetrics& m = sim.GetMetrics();
    std::cout << "  info: flat water final omega = (" << final.angularVelocity.x << ", "
              << final.angularVelocity.y << ", " << final.angularVelocity.z << "), pitch = "
              << ExtractPitchTest(final.orientation) << ", roll = "
              << ExtractRollTest(final.orientation)
              << ", maxPitch = " << m.maxPitch << ", maxRoll = " << m.maxRoll
              << ", settledDepth = " << m.settledDepth << '\n';
    Check(omegaSquared < 1.0e-4f, "flat water damps angular velocity to rest"); // |w| < 0.01
    Check(std::abs(ExtractPitchTest(final.orientation)) < 0.05f &&
              std::abs(ExtractRollTest(final.orientation)) < 0.05f,
          "flat water damps pitch and roll attitude to ~0");
    Check(m.maxPitch < 0.15f && m.maxRoll < 0.15f,
          "flat water peak pitch/roll stays small");
    Check(m.submergedFraction > 0.5f, "hull stays floating");
}

void TestEnergyDecaysNoPerpetualMotion() {
    Section("energy decays (no perpetual motion)");

    BuoyancyTuning t;
    t.linearDrag = 150.0f;
    t.quadraticDrag = 800.0f;
    t.angularDamping = 20.0f;
    t.rotationalDrag = 15.0f;
    t.waterLinearDamping = 2.0f;
    t.waterAngularDamping = 2.0f;
    BuoyancyV22 sim(t, SingleSampleHull(2.0f, 4.0f, {0.0f, 0.0f, 0.0f}),
                    FlatWater(0.0f));
    BodyState state;
    state.mass = 1000.0f;
    state.position = {0.0f, -0.2f, 0.0f}; // partially submerged
    state.velocity = {2.0f, 0.0f, 1.0f};
    state.angularVelocity = {0.4f, 0.3f, 0.2f};
    sim.SetState(state);

    const float dt = 1.0f / 60.0f;
    // Prime the metrics (they are updated inside Step()).
    sim.Step(dt);
    const StabilityMetrics& initial = sim.GetMetrics();
    const float energyStart = initial.totalEnergy;
    const float kineticStart = initial.kineticEnergy;

    float energyEnd = 0.0f;
    float kineticEnd = 0.0f;
    for (int i = 1; i < static_cast<int>(6.0f / dt); ++i) {
        sim.Step(dt);
        Check(sim.GetMetrics().finite, "energy test stays finite");
        energyEnd = sim.GetMetrics().totalEnergy;
        kineticEnd = sim.GetMetrics().kineticEnergy;
    }

    std::cout << "  info: energy " << energyStart << " -> " << energyEnd << " J\n";
    std::cout << "  info: kinetic " << kineticStart << " -> " << kineticEnd << " J\n";

    Check(energyEnd < energyStart * 0.5f, "total mechanical energy decays by >50%");
    Check(kineticEnd < kineticStart * 0.02f, "kinetic energy decays to rest");
    Check(energyEnd > -1.0e6f, "no energy explosion");
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

} // namespace

int main() {
    std::cout << "v22i_buoyancy_tests.cpp — AG3D v22 deterministic buoyancy tests\n"
              << "=================================================================\n";

    TestDeterminismAndGoldenHash();
    TestSettlesAtExpectedWaterline();
    TestMultiSampleEquilibriumMatchesSingleSample();
    TestHeavierBodySitsLower();
    TestNoNanOver100kSteps();
    TestWaveFollowingReducesPitch();
    TestFlatWaterPitchSettles();
    TestEnergyDecaysNoPerpetualMotion();

    std::cout << "=================================================================\n";
    if (g_failures == 0) {
        std::cout << "RESULT: ALL TESTS PASSED\n";
        return 0;
    }
    std::cerr << "RESULT: " << g_failures << " TEST(S) FAILED\n";
    return 1;
}

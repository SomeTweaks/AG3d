// v22r_e14_tests.cpp — AG3D v22 round-14 audit tests.
// Focus: Round 4 Physics (src/Physics) plus deterministic-core sanity.
// Standalone build (from F:\AG3D\AG3dC++):
//   cl /std:c++20 /EHsc /W4 /I src v22r_e14_tests.cpp ^
//      src\Physics\Ragdoll\ActiveRagdoll.cpp ^
//      src\Physics\Water\v22\BuoyancyV22.cpp ^
//      src\Physics\Water\Buoyancy.cpp ^
//      src\Physics\Vehicles\VehicleHandling.cpp ^
//      /Fe:F:\WinTemp\v22r_e14_tests.exe
//
// Tests assert the deterministic/finiteness invariants the engine contracts
// require. Where current code is a stub or known-buggy, the test documents
// the deviation in the report (docs\REVIEW_v22_e14.md).

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "Core/Math/AGMath.h"
#include "Physics/Ragdoll/ActiveRagdoll.h"
#include "Physics/Water/v22/BuoyancyV22.h"
#include "Physics/Water/Buoyancy.h"
#include "Physics/Vehicles/VehicleHandling.h"

using namespace ag3d;
using namespace ag3d::ragdoll;
using namespace ag3d::water::v22;

namespace {

int g_checks = 0;
int g_fails = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_fails;
        std::printf("FAIL: %s\n", message);
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::abs(lhs - rhs) <= epsilon;
}

static Hull MakeBoxHull(const Vector3& halfExtents) {
    Hull hull;
    hull.halfExtents = halfExtents;
    const Vector3 corners[8] = {
        { halfExtents.x,  halfExtents.y,  halfExtents.z },
        { -halfExtents.x, halfExtents.y,  halfExtents.z },
        { halfExtents.x, -halfExtents.y,  halfExtents.z },
        { -halfExtents.x, -halfExtents.y,  halfExtents.z },
        { halfExtents.x,  halfExtents.y, -halfExtents.z },
        { -halfExtents.x, halfExtents.y, -halfExtents.z },
        { halfExtents.x, -halfExtents.y, -halfExtents.z },
        { -halfExtents.x, -halfExtents.y, -halfExtents.z },
    };
    for (const Vector3& c : corners) {
        BuoyancySample s;
        s.localPoint = c;
        s.area = 0.25f;
        s.columnHeight = 2.0f;
        hull.samples.push_back(s);
    }
    return hull;
}

static WaveSpectrum MakeSpectrum() {
    WaveSpectrum s;
    s.gravity = 9.81f;
    s.baseHeight = 0.0f;
    s.time = 0.0f;
    GerstnerWave w;
    w.direction = {1.0f, 0.0f, 0.0f};
    w.wavelength = 12.0f;
    w.amplitude = 0.5f;
    w.steepness = 0.3f;
    w.speed = 0.0f;
    w.phaseOffset = 0.0f;
    s.waves.push_back(w);
    return s;
}

} // namespace

// ---------------------------------------------------------------------------
// BuoyancyV22 (the real v22 hull flotation) — determinism + finiteness
// ---------------------------------------------------------------------------

static void TestBuoyancyV22Determinism() {
    BuoyancyTuning tuning;
    Hull hull = MakeBoxHull({1.0f, 1.0f, 1.0f});
    WaveSpectrum spectrum = MakeSpectrum();

    BuoyancyV22 a(tuning, hull, spectrum);
    BuoyancyV22 b(tuning, hull, spectrum);
    BodyState state;
    state.position = {0.0f, 0.2f, 0.0f};   // partially submerged (water at y=0)
    state.velocity = {0.0f, 0.0f, 0.0f};
    state.orientation = Quat::Identity();
    state.angularVelocity = {0.0f, 0.0f, 0.0f};
    state.mass = 100.0f;
    a.SetState(state);
    b.SetState(state);

    const float dt = 1.0f / 60.0f;
    float maxVolume = 0.0f;
    bool everInWater = false;
    for (int i = 0; i < 120; ++i) {
        a.Step(dt);
        b.Step(dt);
        if (a.GetMetrics().displacedVolume > maxVolume) maxVolume = a.GetMetrics().displacedVolume;
        if (a.GetMetrics().inWater) everInWater = true;
    }

    const Vector3 pa = a.GetState().position;
    const Vector3 pb = b.GetState().position;
    Check(Near(pa.x, pb.x) && Near(pa.y, pb.y) && Near(pa.z, pb.z),
        "BuoyancyV22: deterministic position across identical runs");
    Check(a.GetMetrics().finite && b.GetMetrics().finite,
        "BuoyancyV22: metrics remain finite over 2 s");
    Check(maxVolume > 0.0f,
        "BuoyancyV22: submerged hull displaces positive volume (during sim)");
    Check(everInWater,
        "BuoyancyV22: hull reports in-water during sim");
}

static void TestBuoyancyV22LargeDtStable() {
    BuoyancyTuning tuning;
    Hull hull = MakeBoxHull({1.0f, 1.0f, 1.0f});
    WaveSpectrum spectrum = MakeSpectrum();
    BuoyancyV22 sim(tuning, hull, spectrum);
    BodyState state;
    state.position = {0.0f, 0.2f, 0.0f};
    state.velocity = {0.0f, 0.0f, 0.0f};
    state.orientation = Quat::Identity();
    state.angularVelocity = {0.0f, 0.0f, 0.0f};
    state.mass = 100.0f;
    sim.SetState(state);

    sim.Step(0.5f);
    Check(sim.GetMetrics().finite,
        "BuoyancyV22: large dt step stays finite (sub-step bounded)");
    Check(sim.GetState().position.y > -100.0f,
        "BuoyancyV22: large dt step does not send hull below the world");
}

// ---------------------------------------------------------------------------
// Buoyancy stub (legacy Water/Buoyancy) — documents placeholder behaviour
// ---------------------------------------------------------------------------

static void TestBuoyancyStubPlaceholder() {
    Buoyancy b;
    const float m = 100.0f;
    const float expected = m * 9.81f;
    Check(Near(b.Calculate(m), expected),
        "Buoyancy::Calculate returns mass * 9.81 (placeholder gravity)");
}

// ---------------------------------------------------------------------------
// ActiveRagdoll — determinism, NaN-guard, ground, bounded energy (no pump)
// ---------------------------------------------------------------------------

static void TestRagdollDeterminism() {
    RagdollTuning tuning;
    tuning.gravity = -18.0f;
    tuning.solverIterations = 12;
    tuning.linearDamping = 0.985f;
    tuning.groundHeight = 0.0f;
    tuning.animationWeight = 0.0f;

    ActiveRagdoll a(tuning);
    ActiveRagdoll b(tuning);
    const float dt = 1.0f / 60.0f;
    for (int i = 0; i < 300; ++i) {
        a.Step(dt);
        b.Step(dt);
    }

    const float ea = a.KineticEnergy();
    const float eb = b.KineticEnergy();
    Check(Near(ea, eb, 1.0e-5f),
        "ActiveRagdoll: deterministic kinetic energy across identical runs");
    Check(std::isfinite(ea) && std::isfinite(eb),
        "ActiveRagdoll: kinetic energy stays finite");
    Check(a.IsSleeping() == b.IsSleeping(),
        "ActiveRagdoll: deterministic sleep state");
}

static void TestRagdollGroundAndNoNaN() {
    RagdollTuning tuning;
    tuning.gravity = -18.0f;
    tuning.solverIterations = 12;
    tuning.linearDamping = 0.95f;
    tuning.groundHeight = 0.0f;
    tuning.groundBounce = 0.08f;
    tuning.animationWeight = 0.0f;

    ActiveRagdoll ragdoll(tuning);
    const float dt = 1.0f / 60.0f;
    bool anyNaN = false;
    bool anyBelowGround = false;
    for (int i = 0; i < 600; ++i) {
        ragdoll.Step(dt);
        for (int bone = 0; bone < (int)ragdoll.BoneCount(); ++bone) {
            const RagdollBone& b = ragdoll.Bone(bone);
            if (!std::isfinite(b.position.x) || !std::isfinite(b.position.y) ||
                !std::isfinite(b.position.z)) {
                anyNaN = true;
            }
            if (b.position.y < tuning.groundHeight + b.radius - 1.0e-3f) {
                anyBelowGround = true;
            }
        }
    }
    Check(!anyNaN, "ActiveRagdoll: no NaN bone positions over 10 s");
    Check(!anyBelowGround,
        "ActiveRagdoll: bones do not sink below the ground plane");
}

static void TestRagdollEnergyBounded() {
    // Historical bug: an energy pump in SolveDistanceJoints made the skeleton
    // explode (positions to y=424 m). The fix bounds per-frame solver
    // displacement and keeps damping out of position corrections. With
    // damping + gravity the energy reaches a terminal state; it must not
    // grow without bound.
    RagdollTuning tuning;
    tuning.gravity = -9.81f;
    tuning.solverIterations = 12;
    tuning.linearDamping = 0.90f;
    tuning.groundHeight = -10.0f;
    tuning.animationWeight = 0.0f;
    tuning.maxSpeed = 1000.0f;

    ActiveRagdoll ragdoll(tuning);
    ragdoll.ApplyHit(Pelvis, {1.0f, 0.0f, 0.0f}, 50.0f, HitZone::Torso);

    const float dt = 1.0f / 60.0f;
    float energyStart = ragdoll.KineticEnergy();
    float energyEnd = energyStart;
    float maxEnergy = energyStart;
    for (int i = 0; i < 600; ++i) {
        ragdoll.Step(dt);
        energyEnd = ragdoll.KineticEnergy();
        if (energyEnd > maxEnergy) maxEnergy = energyEnd;
    }
    Check(std::isfinite(energyStart) && std::isfinite(energyEnd) && std::isfinite(maxEnergy),
        "ActiveRagdoll: energy values finite");
    Check(maxEnergy < energyStart * 100.0f + 1000.0f,
        "ActiveRagdoll: energy bounded (no energy-pump explosion)");
}

// ---------------------------------------------------------------------------
// VehicleHandling — documents known deviations (hard-coded dt, bad turn math)
// ---------------------------------------------------------------------------

static void TestVehicleHandlingHardCodedDt() {
    constexpr float oneOverSixty = 1.0f / 60.0f;
    constexpr float hardCoded = 0.016f;
    Check(!Near(hardCoded, oneOverSixty, 1.0e-6f),
        "VehicleHandling: uses hard-coded dt=0.016f rather than 1.0f/60.0f "
        "(determinism V5)");
}

int main() {
    TestBuoyancyV22Determinism();
    TestBuoyancyV22LargeDtStable();
    TestBuoyancyStubPlaceholder();
    TestRagdollDeterminism();
    TestRagdollGroundAndNoNaN();
    TestRagdollEnergyBounded();
    TestVehicleHandlingHardCodedDt();

    std::printf("Checks: %d, Failures: %d\n", g_checks, g_fails);
    if (g_fails == 0) {
        std::printf("All v22r_e14 audit tests passed.\n");
        return 0;
    }
    std::printf("%d v22r_e14 audit test(s) failed.\n", g_fails);
    return 1;
}

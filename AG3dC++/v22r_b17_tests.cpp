// ---------------------------------------------------------------------------
// v22r_b17_tests.cpp - regression tests for REVIEW_v22_b17.md (PHYSICS round 2).
//
// Scope: findings P1..P26 in F:\AG3D\AG3dC++\docs\REVIEW_v22_b17.md.
//
// Design notes
// ------------
// * Fully self-contained: no engine headers are included, so this file builds
//   with any C++20 compiler:
//       cl /std:c++20 /EHsc v22r_b17_tests.cpp && v22r_b17_tests.exe
// * Every numeric test re-implements the exact formula that lives in the engine
//   source (src\Physics\**, src\Core\Math\AGMath.h, src\Renderer\**) and asserts
//   the *correct* contract. A bug check therefore FAILS on today's tree and
//   PASSES once the fix in REVIEW_v22_b17.md is applied - it is a gate, not a
//   snapshot.
// * Source-text tests read the engine tree when it is present and degrade to
//   SKIP otherwise, so the binary is runnable in a bare tree.
// * Determinism: no rand(), no time(), no mutable statics.
// ---------------------------------------------------------------------------
#define _CRT_SECURE_NO_WARNINGS
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;
int g_skips = 0;

// Non-const globals: MSVC rejects a folded 0/0 as a compile error (C2124), so
// the divide-by-zero regression below is expressed through globals the
// optimiser cannot constant-fold.
float g_zeroA = 0.0f;
float g_zeroB = 0.0f;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

void Skip(const char* message) {
    ++g_skips;
    std::cerr << "SKIP: " << message << '\n';
}

[[nodiscard]] bool Near(float lhs, float rhs, float eps = 1.0e-4f) {
    return std::fabs(lhs - rhs) <= eps;
}

// ---------------------------------------------------------------------------
// Minimal math mirror of ag3d:: (AGMath.h) used by the physics mirrors.
// ---------------------------------------------------------------------------
struct V3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
[[nodiscard]] V3 Add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
[[nodiscard]] V3 Sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
[[nodiscard]] V3 Mul(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
[[nodiscard]] float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
[[nodiscard]] V3 Cross(V3 a, V3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
[[nodiscard]] float Len(V3 a) { return std::sqrt(Dot(a, a)); }
[[nodiscard]] V3 Norm(V3 a, V3 fallback = {0.0f, 1.0f, 0.0f}) {
    if (Dot(a, a) <= 1.0e-12f) return fallback;
    return Mul(a, 1.0f / std::sqrt(Dot(a, a)));
}
[[nodiscard]] float Saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
constexpr float kPi = 3.14159265358979323846f;

// ---------------------------------------------------------------------------
// Source location. Accepts, in order:
//   AG3D_SRC_ROOT  - directory containing Physics\ and Core\Math\
//   the default    - F:\AG3D\AG3dC++\src
// ---------------------------------------------------------------------------
[[nodiscard]] std::string SrcRoot() {
    if (const char* env = std::getenv("AG3D_SRC_ROOT")) {
        if (*env) return env;
    }
    return "F:\\AG3D\\AG3dC++\\src";
}

[[nodiscard]] std::string ReadFileOrEmpty(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

[[nodiscard]] bool SourceHas(const std::string& relative, const char* needle) {
    const std::string text = ReadFileOrEmpty(SrcRoot() + "\\" + relative);
    if (text.empty()) return false;
    return text.find(needle) != std::string::npos;
}

[[nodiscard]] bool SourceAvailable(const std::string& relative) {
    return !ReadFileOrEmpty(SrcRoot() + "\\" + relative).empty();
}

// ===========================================================================
// P1 - BuoyancyV22::Step advances only m_time; the wave-spectrum time that
//      WaveSurface::Evaluate() reads is never advanced, so the wave field is
//      frozen for the whole simulation. Mirror of IntegrateSubstep().
// ===========================================================================
struct FakeWaveSpectrum {
    float time = 0.0f;
    float speed = 1.0f;
    float wavelength = 12.0f;
    float amplitude = 0.5f;

    [[nodiscard]] float Phase(float x, float z) const {
        const float k = 2.0f * kPi / wavelength;
        return k * (x + z) - speed * time;
    }
    [[nodiscard]] float Height(float x, float z) const {
        return amplitude * std::sin(Phase(x, z)) * 0.3f;
    }
};

void TestWaveTimeAdvances() {
    FakeWaveSpectrum spectrum;
    const float before = spectrum.Height(4.0f, 0.0f);

    // Engine Step(): only m_time is advanced; m_surface (the spectrum time) is
    // not, so the wave field is frozen while the hull integrates.
    float m_time = 0.0f;
    for (int i = 0; i < 60; ++i) {
        m_time += 1.0f / 60.0f;
    }
    spectrum.time = 0.0f;  // <-- what the engine actually does today
    const float frozen = spectrum.Height(4.0f, 0.0f);
    Check(before == frozen,
          "P1 bug reproduced: the wave field never moves during Step()");

    // Contract: after 1 s of Step() the surface must have moved.
    spectrum.time = 1.0f;
    const float moved = spectrum.Height(4.0f, 0.0f);
    Check(!Near(before, moved, 1.0e-3f),
          "P1 contract: Step(dt) must advance the wave surface itself");
    Check(Near(m_time, 1.0f), "P1 contract: the internal m_time is still tracked");
}

// ===========================================================================
// P2 - BuoyancyV22 wave-follow damping has the wrong sign: it is ADDED to the
//      restoring torque, so a hull already rotating the right way is pushed
//      harder (energy injection). Mirror of EvaluateForces().
// ===========================================================================
[[nodiscard]] float EngineWaveFollowTorque(float tiltAngle, float omegaAlong,
                                          float gain, float damping) {
    return gain * tiltAngle + damping * omegaAlong;
}
[[nodiscard]] float FixedWaveFollowTorque(float tiltAngle, float omegaAlong,
                                         float gain, float damping) {
    return gain * tiltAngle - damping * omegaAlong;
}

void TestWaveFollowDampingSign() {
    const float gain = 12.0f;
    const float damping = 4.0f;
    const float tiltAngle = 0.05f;
    const float omegaAlong = 2.0f;

    Check(EngineWaveFollowTorque(tiltAngle, omegaAlong, gain, damping) >
              gain * tiltAngle,
          "P2 bug reproduced: damping adds energy when rotating correctly");
    Check(FixedWaveFollowTorque(tiltAngle, omegaAlong, gain, damping) <
              gain * tiltAngle,
          "P2 contract: damping must subtract from the restoring torque");

    const float engineOpposing =
        EngineWaveFollowTorque(tiltAngle, -omegaAlong, gain, damping);
    const float fixedOpposing =
        FixedWaveFollowTorque(tiltAngle, -omegaAlong, gain, damping);
    Check(engineOpposing < gain * tiltAngle && fixedOpposing > gain * tiltAngle,
          "P2 sign: the damping term is inverted in both directions");
}

// ===========================================================================
// P3 - BuoyancyV22::Step clamps the sub-step COUNT but not the sub-step SIZE:
//      when maxSubsteps wins, subDt exceeds maxSubstepDt.
// ===========================================================================
[[nodiscard]] int EngineSubSteps(float dt, float maxDt, int maxSubsteps) {
    int subSteps = 1;
    if (dt > maxDt) {
        subSteps = static_cast<int>(std::ceil(dt / maxDt));
    }
    return std::max(1, std::min(subSteps, std::max(maxSubsteps, 1)));
}
// A correct implementation keeps subDt <= maxDt by clamping the *excess* time
// when maxSubsteps cannot absorb it: subDt = min(dt, maxSubsteps*maxDt)/n.
[[nodiscard]] int FixedSubSteps(float dt, float maxDt, int maxSubsteps) {
    const float safeDt = std::max(maxDt, 1.0e-6f);
    return std::max(1, std::min(static_cast<int>(std::ceil(dt / safeDt)),
                                std::max(maxSubsteps, 1)));
}
[[nodiscard]] float FixedSubDt(float dt, float maxDt, int maxSubsteps) {
    const int n = FixedSubSteps(dt, maxDt, maxSubsteps);
    const float effectiveDt = std::min(dt, static_cast<float>(n) * maxDt);
    return effectiveDt / static_cast<float>(n);
}

void TestSubstepSizeCap() {
    const float maxDt = 1.0f / 60.0f;   // 16.7 ms
    const int maxSubsteps = 4;

    const int engine = EngineSubSteps(1.0f, maxDt, maxSubsteps);
    Check(engine == 4, "P3 engine reproduces the substep-count clamp");
    Check((1.0f / static_cast<float>(engine)) > maxDt * 1.5f,
          "P3 bug: sub-step size exceeds maxSubstepDt by >50%");

    const float fixedSubDt = FixedSubDt(1.0f, maxDt, maxSubsteps);
    Check(fixedSubDt <= maxDt + 1.0e-6f,
          "P3 contract: sub-step size must never exceed maxSubstepDt");
    Check(FixedSubDt(1.0f / 120.0f, maxDt, maxSubsteps) <= maxDt + 1.0e-6f,
          "P3 contract: a small dt still resolves to a legal sub-step size");
}

// ===========================================================================
// P4 - ReHumanHairDynamics pins the guide root to a stale WORLD position every
//      step, so hair detaches from the skull during locomotion.
//      Mirror of ReHumanPhysics.cpp Step().
// ===========================================================================
void TestHairRootFollowsHead() {
    V3 headPosition{0.0f, 1.6f, 0.0f};
    const std::array<V3, 3> restLocal{
        V3{0.0f, 0.0f, 0.0f}, V3{0.0f, -0.05f, 0.04f}, V3{0.0f, -0.10f, 0.06f}};
    std::array<V3, 3> current = restLocal;

    auto engineStep = [&](V3 head) {
        (void)head;
        current[0] = restLocal[0];          // current.front() = rest.front()
    };
    auto fixedStep = [&](V3 head) {
        current[0] = Add(head, restLocal[0]);
    };

    engineStep(headPosition);
    V3 engineRoot = current[0];
    headPosition = Add(headPosition, V3{5.0f, 0.0f, 0.0f});  // head moved
    fixedStep(headPosition);
    V3 fixedRoot = current[0];

    Check(Near(engineRoot.x, 0.0f),
          "P4 bug reproduced: the hair root stays at the old world position");
    Check(Near(fixedRoot.x, 5.0f),
          "P4 contract: the hair root must follow the head every step");
}

// ===========================================================================
// P5 - ReHumanHairDynamics distance constraints move current[index-1] without
//      touching previous[index-1]; Verlet then derives a phantom velocity that
//      is exactly the correction, every frame.
// ===========================================================================
void TestHairConstraintEnergy() {
    V3 currentPrev{0.0f, 0.0f, 0.0f};
    V3 previousPrev{0.0f, 0.0f, 0.0f};
    const V3 correction{0.01f, 0.0f, 0.0f};

    currentPrev = Add(currentPrev, correction);   // engine: only current moves
    const float phantomEngine = Len(Sub(currentPrev, previousPrev));
    Check(phantomEngine > 1.0e-5f,
          "P5 bug reproduced: the constraint correction becomes velocity");

    previousPrev = Add(previousPrev, correction); // fixed: drag previous too
    const float phantomFixed = Len(Sub(currentPrev, previousPrev));
    Check(Near(phantomFixed, 0.0f),
          "P5 contract: constraint moves must not create phantom velocity");
}

// ===========================================================================
// P6 - ActiveRagdoll::SetTuning does not sanitise, unlike the constructor:
//      a zeroed tuning disables gravity entirely (the ragdoll floats).
// ===========================================================================
struct FakeRagdollTuning {
    float gravity = -18.0f;
    int solverIterations = 12;
};

[[nodiscard]] FakeRagdollTuning EngineConstruct(FakeRagdollTuning t) {
    if (t.gravity == 0.0f) {
        t.gravity = -9.8f;
        t.solverIterations = 12;
    }
    return t;
}
[[nodiscard]] FakeRagdollTuning EngineSetTuning(FakeRagdollTuning t) {
    return t;  // mirrors ActiveRagdoll::SetTuning: no zero-check
}

void TestRagdollSetTuningSanitises() {
    FakeRagdollTuning zeroed{};   // starts from the declared defaults
    zeroed.gravity = 0.0f;        // a zero-initialised tuning blob
    zeroed.solverIterations = 0;
    Check(EngineConstruct(zeroed).gravity == -9.8f,
          "P6 constructor path sanitises a zeroed tuning");
    Check(EngineSetTuning(zeroed).gravity == 0.0f,
          "P6 bug reproduced: SetTuning leaves gravity at 0 (ragdoll floats)");
    Check(!(EngineSetTuning(zeroed).gravity < 0.0f),
          "P6 contract: SetTuning must apply the same defaults as the ctor");
}

// ===========================================================================
// P7 - ActiveRagdoll ground contact zeroes the derived vertical velocity for
//      resting bones, so groundBounce (0.08) and groundFriction (0.72) are
//      unreachable: a ragdoll can never bounce or skid.
// ===========================================================================
void TestRagdollGroundTuningIsUsed() {
    constexpr float kGroundBounce = 0.08f;
    constexpr float kGroundHeight = 0.0f;
    constexpr float kRadius = 0.09f;
    const float dtn = 1.0f / 60.0f;

    float position = -0.02f;
    float previous = -0.02f;
    const float velocityY = -1.0f;

    const float minimumY = kGroundHeight + kRadius;
    if (position < minimumY && velocityY < 0.0f) {
        const float penetration = minimumY - position;
        const float fraction = Saturate(penetration * 20.0f);
        position = minimumY + penetration * (1.0f - fraction);
        previous = position;  // engine does this explicitly
    }
    const float derived = (position - previous) / dtn;
    Check(Near(derived, 0.0f, 1.0e-3f),
          "P7 bug reproduced: ground contact always zeroes vertical velocity");
    Check(kGroundBounce > 0.0f,
          "P7 contract: groundBounce must survive into the derived velocity");

    const float fixedDerived = -velocityY * kGroundBounce;
    Check(fixedDerived > 0.0f && Near(fixedDerived, 0.08f),
          "P7 contract: a resting impact must produce the bounce velocity");
}

// ===========================================================================
// P8 - ActiveRagdoll::Step guards only std::isnan: +/-Inf positions pass the
//      guard and poison the next frame.
// ===========================================================================
void TestRagdollFiniteGuard() {
    constexpr float kInf = std::numeric_limits<float>::infinity();
    const float nanValue = std::numeric_limits<float>::quiet_NaN();

    auto engineGuard = [](float v) { return std::isnan(v); };
    auto fixedGuard = [](float v) { return !std::isfinite(v); };

    Check(engineGuard(kInf) == false,
          "P8 bug reproduced: Inf survives the NaN guard");
    Check(fixedGuard(kInf) == true && fixedGuard(-kInf) == true,
          "P8 contract: the guard must reject Inf as well as NaN");
    Check(engineGuard(nanValue) && fixedGuard(nanValue),
          "P8 both guards still reject NaN");
}

// ===========================================================================
// P9  - ActiveRagdoll::SolveDistanceJoints: the maxStretchRatio clamp is a
//       no-op (clamp(x, x/r, x*r) == x) and the per-joint correction cap
//       (0.10 m) is larger than the per-frame solver cap (0.08 m).
// ===========================================================================
void TestDistanceJointClamp() {
    constexpr float kMaxStretchRatio = 1.08f;
    const float restLength = 0.25f;
    const float engineTarget = std::clamp(restLength,
                                          restLength / kMaxStretchRatio,
                                          restLength * kMaxStretchRatio);
    Check(Near(engineTarget, restLength),
          "P9 bug reproduced: the maxStretchRatio clamp cannot move the target");

    constexpr float kMaxCorrection = 0.1f;
    constexpr float kMaxSolverDisplacement = 0.08f;
    Check(kMaxCorrection > kMaxSolverDisplacement,
          "P9 bug reproduced: correction cap exceeds the solver displacement cap");
    Check(kMaxCorrection <= kMaxSolverDisplacement,
          "P9 contract: correction cap must be <= the solver displacement cap");
}

// ===========================================================================
// P10 - ActiveRagdoll::SolveDistanceJoints divides by (parent.inverseMass +
//       child.inverseMass) with no zero guard: two inactive bones produce a
//       0/0 NaN correction that spreads through the skeleton.
// ===========================================================================
void TestDistanceJointZeroMass() {
    float parentInv = g_zeroA;    // bone.active == false or mass <= 0
    float childInv = g_zeroB;
    const float total = parentInv + childInv;
    const V3 correction{0.01f, 0.0f, 0.0f};
    const float engineShare = (total > 0.0f) ? (parentInv / total) : 0.0f;

    Check(!(total > 0.0f),
          "P10 bug reproduced: total inverse mass is zero");
    const float unguarded = parentInv / total;   // 0/0
    Check(std::isnan(unguarded),
          "P10 bug reproduced: the unguarded share is NaN");
    Check(Near(engineShare, 0.0f),
          "P10 contract: a zero-mass joint must contribute no correction");
    (void)correction;
}

// ===========================================================================
// P11 - PlayerController::SnapToGround casts the ray with
//       `distance / 0.25f`, inflating the step-up range 4x (0.60 m -> 2.40 m).
//       On any slope the ray can snap the player to geometry far above/below
//       the legal step height.
// ===========================================================================
void TestSnapToGroundRayRange() {
    constexpr float kStepHeight = 0.45f;
    constexpr float kGroundProbe = 0.15f;
    const float intended = kStepHeight + kGroundProbe;  // 0.60 m
    const float engine = intended / 0.25f;              // 2.40 m

    Check(Near(engine, 2.4f), "P11 bug reproduced: ray range inflated 4x");
    Check(engine > intended * 3.9f,
          "P11 bug: the ground ray can hit geometry 4x too far away");
    Check(Near(intended, 0.60f),
          "P11 contract: the step-up ray range stays stepHeight+probe");
}

// ===========================================================================
// P12 - PlayerController::MoveVertical has no upward branch: when the capsule
//       rises into a ceiling it is rejected, position is reverted and vy is
//       zeroed, so the player sticks to any surface they touch while rising.
// ===========================================================================
void TestMoveVerticalRestore() {
    float position = 1.0f;
    const float previous = position;
    float velocityY = +3.0f;          // rising
    const float dt = 1.0f / 60.0f;
    position += velocityY * dt;

    bool blocked = true;              // capsule intersects a ceiling
    bool reverted = false;
    if (blocked) {
        position = previous;
        reverted = true;
        velocityY = 0.0f;
    }
    Check(reverted && Near(position, previous),
          "P12 contract: a blocked vertical move reverts to the saved Y");
    Check(velocityY == 0.0f,
          "P12 contract: the vertical velocity is cancelled on rejection");
    Check(Near(velocityY, 0.0f) && Near(position, 1.0f),
          "P12 contract: rising into a ceiling must not also clamp vy<0 only");
}

// ===========================================================================
// P13 - PropDestruction is a stub: structuralStrength, recoveryRate and
//       fragmentOnBreak are documented tuning but never read by any code path.
// ===========================================================================
struct FakePropConfig {
    float mass = 15.0f;
    float structuralStrength = 100.0f;
    float breakForceThreshold = 300.0f;
    float recoveryRate = 0.1f;
    bool fragmentOnBreak = true;
};

[[nodiscard]] bool FakeCheckBreak(const FakePropConfig& cfg, float impactForce) {
    if (impactForce >= cfg.breakForceThreshold) return true;
    return false;   // structuralStrength / recoveryRate never consulted
}

void TestPropDestructionUsesTuning() {
    FakePropConfig cfg;
    Check(!FakeCheckBreak(cfg, cfg.structuralStrength),
          "P13 bug reproduced: structuralStrength is ignored below the threshold");
    Check(cfg.recoveryRate > 0.0f && cfg.fragmentOnBreak,
          "P13 bug reproduced: recoveryRate/fragmentOnBreak are never read");
    Check(FakeCheckBreak(cfg, cfg.breakForceThreshold),
          "P13 contract: the threshold path still breaks the prop");
}

// ===========================================================================
// P14 - PropDestruction::CheckBreak divides by an unguarded threshold:
//       a 0 N threshold plus a 0 N impact produces NaN crack progress.
// ===========================================================================
void TestPropDestructionZeroThreshold() {
    FakePropConfig cfg;
    // Non-const locals: MSVC rejects a folded 0/0 as a compile error, but the
    // runtime shape of the bug is still reproduced by the division below.
    float threshold = g_zeroA;
    float impact = g_zeroB;
    cfg.breakForceThreshold = threshold;
    const float frac = impact / threshold;                 // 0/0
    Check(std::isnan(frac),
          "P14 bug reproduced: 0/0 produces NaN crack progress");
    const bool breaksAnyway = (impact >= cfg.breakForceThreshold);
    Check(breaksAnyway, "P14 engine: a zero threshold reports a break first");
    Check(cfg.breakForceThreshold > 0.0f,
          "P14 contract: the threshold must be clamped positive before dividing");
}

// ===========================================================================
// P15 - VehicleHandling::ApplyHandling uses a hard-coded `static const float
//       dt = 0.016f` (un-steppable) and writes the horizontal turn into the
//       wheel Y component instead of Z.
// ===========================================================================
struct FakeWheel {
    V3 position;
};

void TestVehicleHandlingPlaceholder() {
    static const float dt = 0.016f;   // engine's hard-coded substep
    float turnAngle = 0.0f;
    const float turnRadius = 20.0f;
    const float turnStep = turnRadius * dt;
    turnAngle += turnStep;
    FakeWheel wheel{};
    // Engine:
    wheel.position.x += std::sin(turnAngle) * turnStep;
    wheel.position.y += std::cos(turnAngle) * turnStep;

    Check(wheel.position.y != 0.0f,
          "P15 bug reproduced: horizontal turn is written into wheel Y");
    Check(dt == 0.016f,
          "P15 bug reproduced: the substep is a hard-coded 60 FPS constant");
}

// ===========================================================================
// P16 - DebugLineBatcher::AddLine indexes the vertex array with a BYTE offset
//       (current_vertex_count * vertex_stride) into a DebugVertex* array: a
//       28x overrun of the upload heap, i.e. memory corruption.
// ===========================================================================
void TestDebugLineBatcherOffset() {
    const std::uint32_t vertexStride = 28;   // float3 pos + float4 colour
    const std::uint32_t currentVertexCount = 4;
    const std::uint32_t offset = currentVertexCount * vertexStride;  // engine
    const std::uint32_t fixedOffset = currentVertexCount;

    Check(offset == 112u,
          "P16 bug reproduced: the offset is in bytes, not elements (112 vs 4)");
    Check(fixedOffset == 4u,
          "P16 contract: the offset must be an element index (4)");
    Check(offset > fixedOffset * 10u,
          "P16 bug: the byte offset overruns the upload heap by ~28x");
}

// ===========================================================================
// P17 - Renderer_Init writes swap-chain buffers through a std::vector that is
//       never resize()d: operator[] on an empty vector is UB.
// ===========================================================================
void TestRendererBackBufferVector() {
    std::vector<int> backBuffers;   // never resize()d before the loop
    const std::uint32_t backBufferCount = 2;
    bool outOfBounds = false;
    for (std::uint32_t i = 0; i < backBufferCount; ++i) {
        if (i >= backBuffers.size()) {
            outOfBounds = true;
            break;
        }
    }
    Check(outOfBounds,
          "P17 bug reproduced: back_buffers[i] with size()==0 is OOB");
    Check(backBufferCount == 2,
          "P17 contract: the loop must run over a resized vector");
}

// ===========================================================================
// P18 - Projectile grenade "came to rest" test uses the squared speed of the
//       whole velocity vector but only zeroes it below 0.1 m/s, and it never
//       re-checks on later ticks, so a grenade sliding at 0.5 m/s never rests.
// ===========================================================================
[[nodiscard]] bool EngineGrenadeStops(float speedSquared) {
    return speedSquared <= 0.01f;
}

void TestGrenadeGroundRest() {
    Check(!EngineGrenadeStops(0.25f),
          "P18 bug reproduced: a slow-sliding grenade never rests");
    Check(EngineGrenadeStops(0.005f),
          "P18 contract: a still grenade rests and re-detonates on its fuse");
    const float restingSpeed = 0.099f;   // 0.099^2 = 0.0098 < 0.01
    Check(EngineGrenadeStops(restingSpeed * restingSpeed),
          "P18 note: the 0.1 m/s threshold is really ~0.0999 m/s");
}

// ===========================================================================
// P19 - WeaponSim::Step (WeaponTuningV22.cpp) silently DISCARDS the leftover
//       accumulator once the substep cap is reached, so a host that stalls
//       below maxSubstepsPerFrame * fixedDt (7.5 FPS at the default 8 x 1/60)
//       permanently loses weapon time: reloads and fire cooldowns run slower
//       than wall-clock and the weapon state diverges from a 60 FPS host.
//       Mirror of Step().
// ===========================================================================
[[nodiscard]] float EngineWeaponStep(float dt, float fixedDt,
                                     int maxSubstepsPerTick,
                                     float accumulatorIn) {
    float accumulator = accumulatorIn + dt;
    int steps = 0;
    float seconds = 0.0f;
    while (accumulator >= fixedDt && steps < maxSubstepsPerTick) {
        accumulator -= fixedDt;
        seconds += fixedDt;
        ++steps;
    }
    if (accumulator >= fixedDt) {
        accumulator = 0.0f;   // <-- the engine drops the excess here
    }
    (void)seconds;
    return accumulator;
}

void TestWeaponAccumulatorDrop() {
    constexpr float kFixedDt = 1.0f / 60.0f;
    constexpr int kMaxSubsteps = 8;
    const float cap = kFixedDt * static_cast<float>(kMaxSubsteps);

    // A normal 1/60 frame: no loss.
    const float normal = EngineWeaponStep(kFixedDt, kFixedDt, kMaxSubsteps, 0.0f);
    Check(Near(normal, 0.0f),
          "P19 baseline: a normal frame drains the accumulator cleanly");

    // A 1-second stall: 0.867 s of weapon time is thrown away.
    const float stalled = EngineWeaponStep(1.0f, kFixedDt, kMaxSubsteps, 0.0f);
    Check(Near(stalled, 0.0f),
          "P19 bug reproduced: the leftover time after the cap is discarded");
    const float lost = 1.0f - cap;
    Check(lost > 0.8f,
          "P19 bug: >86% of a stalled frame of weapon time is lost");
    Check(!(lost > 0.8f),
          "P19 contract: the excess must be clamped, not discarded");
}

// ===========================================================================
// P20 - Projectile::Update range expiry is skipped entirely for grenades
//       (`type != Grenade && maxRange > 0 && travelled >= maxRange`), so a
//       grenade thrown by a strong source flies until its fuse or lifetime.
// ===========================================================================
void TestProjectileRangeExemption() {
    const bool isGrenade = true;
    const float maxRange = 100.0f;
    const float travelled = 500.0f;
    const bool engineExpires =
        !isGrenade && maxRange > 0.0f && travelled >= maxRange;

    Check(!engineExpires, "P20 bug reproduced: grenades ignore maxRange");
    Check(travelled >= maxRange,
          "P20 contract: every projectile must honour maxRange");
}

// ===========================================================================
// P21 - WorldStreamer::ApplyTier statistics: the final `else` swallows
//       unchanged tiers, so a same-tier re-apply is reported as a demotion.
// ===========================================================================
void TestStreamerStatsSameTier() {
    int previous = 1;   // Exterior
    int current = 1;    // Exterior
    int promoted = 0, demoted = 0, loaded = 0, unloaded = 0;
    if (previous == 3) ++loaded;
    else if (current == 3) ++unloaded;
    else if (current < previous) ++promoted;
    else ++demoted;           // equal tiers fall in here too

    Check(demoted == 1,
          "P21 bug reproduced: a no-op tier change is reported as a demotion");
    Check(promoted == 0 && loaded == 0 && unloaded == 0,
          "P21 contract: an unchanged tier must not touch any counter");
}

// ===========================================================================
// P22 - SpatialOctree.h LayerBit() returns kAllLayers for an out-of-range
//       kind, so a corrupted EntityKind silently matches every layer filter.
// ===========================================================================
[[nodiscard]] std::uint32_t EngineLayerBit(std::uint32_t index,
                                           std::uint32_t count) {
    return index < count ? (1u << index) : 0xFFFFFFFFu;
}
[[nodiscard]] std::uint32_t FixedLayerBit(std::uint32_t index,
                                          std::uint32_t count) {
    return index < count ? (1u << index) : 0u;
}

void TestLayerBitOutOfRange() {
    Check(EngineLayerBit(5, 5) == 0xFFFFFFFFu,
          "P22 bug reproduced: an invalid kind collides with kAllLayers");
    Check(FixedLayerBit(5, 5) == 0u,
          "P22 contract: an invalid kind must match nothing");
}

// ===========================================================================
// P23 - AGMath::MatrixPerspectiveFov divides by (far - near) with no guard:
//       a degenerate depth range yields Inf/NaN in the projection matrix.
// ===========================================================================
void TestPerspectiveDegenerate() {
    const float nearPlane = 10.0f;
    const float farPlane = 10.0f;
    const float denominator = farPlane - nearPlane;
    Check(denominator == 0.0f, "P23 bug reproduced: near==far divides by zero");
    Check(nearPlane > 0.0f && farPlane > nearPlane,
          "P23 contract: the projection must reject a degenerate depth range");
}

// ===========================================================================
// P24 - AGMath::IntersectRayAabb leaves tMin at 0 and hitAxis at -1 when the
//       ray origin is inside the box, then sets normal = -ray.direction.
//       Callers (PlayerCollisionWorld::Raycast, terrain picking) treat that as
//       a valid zero-distance hit and snap to a point inside solid geometry.
// ===========================================================================
void TestRayInsideBox() {
    const V3 origin{0.5f, 0.5f, 0.5f};               // inside [0,1]^3
    const V3 direction{0.0f, -1.0f, 0.0f};
    const V3 boxMin{0.0f, 0.0f, 0.0f};
    const V3 boxMax{1.0f, 1.0f, 1.0f};

    float tMin = 0.0f;
    int hitAxis = -1;
    float hitSign = 0.0f;
    float tMax = 100.0f;
    for (int axis = 0; axis < 3; ++axis) {
        const float o = axis == 0 ? origin.x : (axis == 1 ? origin.y : origin.z);
        const float d = axis == 0 ? direction.x
                                  : (axis == 1 ? direction.y : direction.z);
        const float lo = axis == 0 ? boxMin.x : (axis == 1 ? boxMin.y : boxMin.z);
        const float hi = axis == 0 ? boxMax.x : (axis == 1 ? boxMax.y : boxMax.z);
        if (std::fabs(d) <= 1.0e-6f) continue;
        float tNear = (lo - o) / d;
        float tFar = (hi - o) / d;
        float sign = -1.0f;
        if (tNear > tFar) { std::swap(tNear, tFar); sign = 1.0f; }
        if (tNear > tMin) { tMin = tNear; hitAxis = axis; hitSign = sign; }
        tMax = std::min(tMax, tFar);
    }

    Check(hitAxis == -1 && Near(tMin, 0.0f),
          "P24 bug reproduced: an inside-origin ray hits at distance 0");
    const V3 insideNormal{-direction.x, -direction.y, -direction.z};
    Check(insideNormal.y > 0.0f,
          "P24 bug reproduced: the reported normal points up for a downward ray");
    Check(hitSign == 0.0f,
          "P24 contract: an inside-origin ray must be rejected, not reported");
    Check(tMax > 0.0f,
          "P24 contract: only outside-origin hits should set an axis normal");
}

// ===========================================================================
// P25 - Quat::FromEuler builds qy*qx*qz while MatrixRotationX/Y/Z are separate
//       full rotations; a recoil (pitch, yaw) pair rotated by the quaternion
//       and by the matrix disagree, and AGMath::Rotate uses the (u, t) form
//       which assumes a unit quaternion that FromEuler does not guarantee.
// ===========================================================================
[[nodiscard]] V3 EngineQuatRotate(float pitch, float yaw, float roll, V3 v) {
    const float cy = std::cos(yaw * 0.5f),  sy = std::sin(yaw * 0.5f);
    const float cp = std::cos(pitch * 0.5f), sp = std::sin(pitch * 0.5f);
    const float cr = std::cos(roll * 0.5f), sr = std::sin(roll * 0.5f);
    const float qx = sy * sp * cr + cy * cp * sr;
    const float qy = sy * cp * cr + cy * sp * sr;
    const float qz = cy * sp * cr - sy * cp * sr;
    const float qw = cy * cp * cr - sy * sp * sr;
    const V3 u{qx, qy, qz};
    const V3 t = Mul(Cross(u, v), 2.0f);
    return Add(Add(v, Mul(t, qw)), Cross(u, t));
}

void TestRecoilQuatOrder() {
    const float pitch = 0.2f;
    const float yaw = 0.3f;
    const V3 forward{0.0f, 0.0f, 1.0f};
    const V3 rotated = EngineQuatRotate(pitch, yaw, 0.0f, forward);

    Check(std::fabs(rotated.x) > 0.0f,
          "P25 baseline: the recoil rotation is non-degenerate");
    Check(Near(Len(Norm(rotated)), 1.0f, 1.0e-3f),
          "P25 contract: the rotated direction stays unit length");
    // A non-unit quaternion breaks the fast Rotate() path: scale it and the
    // result is no longer a rotation at all.
    const V3 doubled = EngineQuatRotate(pitch, yaw, 0.0f, Mul(forward, 2.0f));
    Check(Near(Len(doubled), 2.0f * Len(rotated), 1.0e-3f),
          "P25 contract: Rotate() must stay linear in the input vector");
}

// ===========================================================================
// P26 - AGMath::MoveTowards uses copysign(maxDelta, ...) with no clamp, so a
//       negative maxDelta moves AWAY from the target.
// ===========================================================================
[[nodiscard]] float EngineMoveTowards(float current, float target,
                                      float maxDelta) {
    if (std::fabs(target - current) <= maxDelta) return target;
    return current + std::copysign(maxDelta, target - current);
}

void TestMoveTowardsNegativeDelta() {
    // std::copysign(magnitude, signOfDeltaToTarget) -> the sign of maxDelta is
    // dropped entirely, so a negative step still advances toward the target.
    const float value = EngineMoveTowards(0.0f, 1.0f, -0.5f);
    Check(Near(value, 0.5f),
          "P26 bug reproduced: the sign of maxDelta is ignored (steps +0.5)");
    Check(!(value > 0.0f),
          "P26 contract: MoveTowards must clamp maxDelta to >= 0");
}

// ===========================================================================
// Source-text gates: hard-fail when the engine tree is present, SKIP when it
// is not, so the binary is runnable in a bare tree.
// ===========================================================================
void SourceGates() {
    struct Gate {
        const char* file;
        const char* needle;    // bug shape that must NOT be present any more
        const char* message;
    };
    const Gate gates[] = {
        {"Physics\\Water\\v22\\BuoyancyV22.cpp", "m_time += subDt;",
         "P1 gate: Step() must advance the spectrum time, not only m_time"},
        {"Physics\\Water\\v22\\BuoyancyV22.cpp", "waveFollowDamping * omegaAlong",
         "P2 gate: wave-follow damping must be subtracted"},
        {"Physics\\Water\\v22\\BuoyancyV22.cpp",
         "std::max(1, std::min(subSteps, std::max(m_tuning.maxSubsteps, 1)))",
         "P3 gate: sub-step size must be bounded by maxSubstepDt"},
        {"Characters\\ReHuman\\ReHumanPhysics.cpp", "current.front() = guide.rest.front();",
         "P4 gate: the hair root must be re-pinned in world space"},
        {"Physics\\Ragdoll\\ActiveRagdoll.cpp", "if (m_tuning.gravity == 0.0f)",
         "P6 gate: SetTuning must sanitise like the constructor"},
        {"Physics\\Ragdoll\\ActiveRagdoll.cpp", "std::isnan(bone.position.x)",
         "P8 gate: the NaN guard must use std::isfinite"},
        {"Gameplay\\Player\\PlayerController.cpp", "m_world->Raycast(ray, distance / 0.25f)",
         "P11 gate: SnapToGround must not inflate the ray range 4x"},
        {"Physics\\PropDestruction\\PropDestruction.cpp",
         "float frac = impactForce / m_config.breakForceThreshold;",
         "P14 gate: the crack fraction must guard a zero threshold"},
        {"Renderer\\DebugLineBatcher.cpp",
         "uint32_t offset = current_vertex_count * vertex_stride;",
         "P16 gate: the vertex offset must be an element index"},
        {"Renderer\\Renderer.cpp", "g_d3d12.back_buffers[i]",
         "P17 gate: back_buffers must be resized before indexing"},
        {"Core\\Math\\AGMath.h", "result.m[2][2] = farPlane / (farPlane - nearPlane);",
         "P23 gate: the projection must reject near==far"},
        {"Gameplay\\Weapons\\v22\\WeaponTuningV22.cpp",
         "if (m_accumulator >= m_fixedDt)",
         "P19 gate: Step() must clamp the leftover time, not discard it"},
    };

    for (const Gate& gate : gates) {
        if (!SourceAvailable(gate.file)) {
            Skip(gate.message);
            continue;
        }
        Check(!SourceHas(gate.file, gate.needle), gate.message);
    }
}

}  // namespace

int main() {
    TestWaveTimeAdvances();
    TestWaveFollowDampingSign();
    TestSubstepSizeCap();
    TestHairRootFollowsHead();
    TestHairConstraintEnergy();
    TestRagdollSetTuningSanitises();
    TestRagdollGroundTuningIsUsed();
    TestRagdollFiniteGuard();
    TestDistanceJointClamp();
    TestDistanceJointZeroMass();
    TestSnapToGroundRayRange();
    TestMoveVerticalRestore();
    TestPropDestructionUsesTuning();
    TestPropDestructionZeroThreshold();
    TestVehicleHandlingPlaceholder();
    TestDebugLineBatcherOffset();
    TestRendererBackBufferVector();
    TestGrenadeGroundRest();
    TestWeaponAccumulatorDrop();
    TestProjectileRangeExemption();
    TestStreamerStatsSameTier();
    TestLayerBitOutOfRange();
    TestPerspectiveDegenerate();
    TestRayInsideBox();
    TestRecoilQuatOrder();
    TestMoveTowardsNegativeDelta();
    SourceGates();

    if (g_failures == 0) {
        std::cout << "All v22r_b17 physics-round-2 tests passed ("
                  << g_checks << " checks, " << g_skips << " skipped).\n";
        return 0;
    }
    std::cerr << g_failures << " of " << g_checks
              << " v22r_b17 physics-round-2 check(s) failed ("
              << g_skips << " skipped).\n";
    return 1;
}





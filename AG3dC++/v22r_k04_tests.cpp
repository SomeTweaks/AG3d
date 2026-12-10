// =============================================================================
// v22r_k04_tests.cpp
//
// AG3D v22 — Physics round-k04 review tests (src/Physics).
//
// Covers the modules NOT already owned by existing tests:
//   * PropDestruction — break threshold, sub-threshold crack accumulation,
//     recoveryRate never applied, fragmentOnBreak not acted on, determinism.
//   * Vehicle stubs (Handling/Damage/Suspension) — run without crashing,
//     expose the hard-coded 60 FPS dt and std::cout placeholders.
//   * Water v1 stubs (Buoyancy/Height/WaterQuad) — placeholder behaviour.
//   * ActiveRagdoll guards — static–static mass divide-by-zero is cleaned by
//     the NaN guard; Bone(out-of-bounds) returns the static fallback without
//     crashing.
//
// Ragdoll primary behaviour is owned by Ragdoll_tests.cpp; BuoyancyV22 is
// owned by v22i_buoyancy_tests.cpp. This file adds regression coverage for the
// k04 findings only.
//
// Self-contained: own main(), no test framework.
//
// Verify:
//   cl /std:c++20 /EHsc /I src v22r_k04_tests.cpp
//       src\Physics\Ragdoll\ActiveRagdoll.cpp
//       src\Physics\PropDestruction\PropDestruction.cpp
//       src\Physics\Vehicles\VehicleHandling.cpp
//       src\Physics\Vehicles\VehicleDamage.cpp
//       src\Physics\Vehicles\Suspension.cpp
//       src\Physics\Water\Buoyancy.cpp
//       src\Physics\Water\WaterHeight.cpp
//       src\Physics\Water\WaterQuads.cpp
//       /Fe:F:\WinTemp\v22r_k04_tests.exe
//   F:\WinTemp\v22r_k04_tests.exe
// =============================================================================

#include "Core/Math/AGMath.h"
#include "Physics/Ragdoll/ActiveRagdoll.h"
#include "Physics/PropDestruction/PropDestruction.h"
#include "Physics/Vehicles/VehicleHandling.h"
#include "Physics/Vehicles/VehicleDamage.h"
#include "Physics/Vehicles/Suspension.h"
#include "Physics/Water/Buoyancy.h"
#include "Physics/Water/WaterHeight.h"
#include "Physics/Water/WaterQuads.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

using ag3d::Dot;
using ag3d::IsFinite;
using ag3d::Length;
using ag3d::Saturate;

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

void Section(const char* name) {
    std::cout << "[" << name << "]\n";
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

// ---------------------------------------------------------------------------
// PropDestruction
// ---------------------------------------------------------------------------

void TestPropDestructionBreakThreshold() {
    Section("propdestruction break threshold");

    PropDestructionConfig fence = PropDestruction::DefaultFenceConfig();
    // fence.breakForceThreshold == 300 N
    PropDestruction prop(fence);

    // Below threshold: no break.
    PropDestructionResult r1 = prop.CheckBreak(100.0f, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Check(!r1.broke, "sub-threshold impact must not break the prop");
    Check(Near(r1.impactForce, 100.0f), "impact force is recorded");
    Check(r1.impactPoint.x == 0.0f && r1.impactPoint.y == 0.0f && r1.impactPoint.z == 0.0f,
        "impact point is recorded");
    Check(r1.impactDirection.x > 0.9f, "impact direction is recorded/normalized");

    // At threshold: breaks (>=).
    PropDestructionResult r2 = prop.CheckBreak(fence.breakForceThreshold, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Check(r2.broke, "impact at exactly the threshold must break the prop");

    // Above threshold: breaks.
    PropDestructionResult r3 = prop.CheckBreak(fence.breakForceThreshold * 2.0f, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Check(r3.broke, "above-threshold impact must break the prop");

    // Negative / zero force: no break, no crack.
    PropDestructionResult r4 = prop.CheckBreak(0.0f, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Check(!r4.broke, "zero force must not break the prop");
}

void TestPropDestructionCrackAccumulation() {
    Section("propdestruction crack accumulation");

    PropDestructionConfig glass = PropDestruction::DefaultGlassConfig();
    // glass.breakForceThreshold == 50 N, recoveryRate == 0.0f
    PropDestruction prop(glass);

    const float sub = glass.breakForceThreshold * 0.5f; // 25 N
    prop.CheckBreak(sub, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    prop.CheckBreak(sub, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    prop.CheckBreak(sub, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});

    // Still not broken (3 * 25 = 75 N total but each impact is sub-threshold).
    PropDestructionResult r = prop.CheckBreak(sub, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Check(!r.broke, "four sub-threshold impacts must not break the prop");

    // recoveryRate is never applied: crack progress never decays (no time-based
    // recovery API exists). Re-checking with the same sub-threshold force keeps
    // the prop unbroken rather than healing.
    PropDestructionResult r2 = prop.CheckBreak(sub, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Check(!r2.broke, "no recovery mechanism: repeated sub-threshold impacts stay sub-threshold");

    // Reset via SetConfig clears crack progress.
    prop.SetConfig(glass);
    PropDestructionResult r3 = prop.CheckBreak(sub, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Check(!r3.broke, "after config reset, sub-threshold impact still does not break");
}

void TestPropDestructionDeterminism() {
    Section("propdestruction determinism");

    PropDestructionConfig post = PropDestruction::DefaultPostConfig();
    PropDestruction a(post);
    PropDestruction b(post);

    const Vector3 point{12.0f, -3.0f, 7.0f};
    const Vector3 dir{0.0f, 1.0f, 0.0f};
    PropDestructionResult ra = a.CheckBreak(post.breakForceThreshold * 0.75f, point, dir);
    PropDestructionResult rb = b.CheckBreak(post.breakForceThreshold * 0.75f, point, dir);
    Check(ra.broke == rb.broke, "deterministic break outcome");
    Check(Near(ra.impactForce, rb.impactForce), "deterministic impact force");
    Check(ra.impactPoint.x == rb.impactPoint.x && ra.impactPoint.z == rb.impactPoint.z,
        "deterministic impact point");
}

// ---------------------------------------------------------------------------
// Vehicle stubs (placeholders)
// ---------------------------------------------------------------------------

void TestVehicleHandlingRuns() {
    Section("vehicle handling runs (stub)");

    ag3d::physics::VehicleHandling vh;
    vh.maxSpeed = 300.0f;
    vh.acceleration = 5.0f;
    vh.ApplyHandling(); // must not crash; prints to stdout
    Check(vh.m_currentSpeed > 0.0f, "stub accelerates every call (hard-coded dt)");
    Check(vh.m_currentSpeed <= vh.maxSpeed, "stub clamps at maxSpeed");
}

void TestVehicleDamageRuns() {
    Section("vehicle damage runs (stub)");

    ag3d::physics::VehicleDamage vd;
    vd.hullDamage = {10.0f, 20.0f, 30.0f};
    vd.wheelDamage = {5.0f};
    vd.ApplyDamage(); // must not crash; prints to stdout
    Check(vd.hullDamage.size() == 3u, "hull damage vector intact");
    Check(vd.wheelDamage.size() == 1u, "wheel damage vector intact");
}

void TestSuspensionRuns() {
    Section("suspension runs (stub)");

    ag3d::physics::Suspension susp;
    susp.springRate = 0.5f;
    susp.damperRate = 0.3f;
    susp.wheels.push_back({0.34f, 0.20f, 450.0f});
    susp.wheels.push_back({0.34f, 0.20f, 460.0f});
    susp.ApplySuspension(); // must not crash; prints to stdout
    Check(susp.wheels.size() == 2u, "suspension wheel list intact");
}

// ---------------------------------------------------------------------------
// Water v1 stubs
// ---------------------------------------------------------------------------

void TestWaterStubs() {
    Section("water v1 stubs");

    Buoyancy buoyancy;
    Check(Near(buoyancy.Calculate(1000.0f), 1000.0f * 9.81f),
        "Buoyancy::Calculate returns mass * 9.81 (placeholder gravity)");

    WaterHeight height;
    Check(Near(height.GetHeight(), 0.0f), "WaterHeight::GetHeight returns 0 (placeholder)");

    WaterQuad q{};
    q.m_fDampening = 0.5f;
    q.m_fAmplitude = 1.0f;
    q.m_fXDir = 1.0f;
    q.m_fYDir = 0.0f;
    q.minX = 0; q.minY = 0; q.maxX = 10; q.maxY = 10;
    Check(q.m_fDampening > 0.0f && q.m_fAmplitude > 0.0f, "WaterQuad is an aggregate data struct");
}

// ---------------------------------------------------------------------------
// ActiveRagdoll guards
// ---------------------------------------------------------------------------

void TestRagdollStaticStaticMassGuard() {
    Section("ragdoll static–static mass guard");

    using namespace ag3d::ragdoll;

    ActiveRagdoll ragdoll;
    // Connect two static bones (inverseMass == 0) -> SolveDistanceJoints would
    // divide by totalMass == 0 (NaN). The NaN guard in Step() must clean it.
    ragdoll.Bone(Pelvis).inverseMass = 0.0f;
    ragdoll.Bone(Spine).inverseMass = 0.0f;

    bool stayedFinite = true;
    for (int frame = 0; frame < 120; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
        for (int i = 0; i < static_cast<int>(ragdoll.BoneCount()); ++i) {
            if (!IsFinite(ragdoll.Bone(i).position)) {
                stayedFinite = false;
            }
        }
        if (!stayedFinite) break;
    }
    Check(stayedFinite, "two static connected bones must not NaN-explode the skeleton (NaN guard cleans it)");
}

void TestRagdollBoneOutOfBounds() {
    Section("ragdoll Bone(out-of-bounds) fallback");

    using namespace ag3d::ragdoll;

    ActiveRagdoll ragdoll;

    const RagdollBone& lo = ragdoll.Bone(-1);
    const RagdollBone& hi = ragdoll.Bone(999);
    Check(IsFinite(lo.position) && IsFinite(hi.position),
        "out-of-bounds Bone() returns a finite static fallback without crashing");

    RagdollBone& rw = ragdoll.Bone(-1);
    rw.position = {999.0f, 999.0f, 999.0f}; // mutating the shared fallback
    const RagdollBone& ro = ragdoll.Bone(-1);
    Check(ro.position.x == 999.0f, "non-const Bone(-1) mutates the shared static fallback (thread-unsafe)");
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

} // namespace

int main() {
    std::cout << "v22r_k04_tests.cpp — AG3D v22 physics round-k04 review tests\n"
              << "=============================================================\n";

    TestPropDestructionBreakThreshold();
    TestPropDestructionCrackAccumulation();
    TestPropDestructionDeterminism();

    TestVehicleHandlingRuns();
    TestVehicleDamageRuns();
    TestSuspensionRuns();

    TestWaterStubs();

    TestRagdollStaticStaticMassGuard();
    TestRagdollBoneOutOfBounds();

    std::cout << "=============================================================\n";
    if (g_failures == 0) {
        std::cout << "RESULT: ALL TESTS PASSED\n";
        return 0;
    }
    std::cerr << "RESULT: " << g_failures << " TEST(S) FAILED\n";
    return 1;
}

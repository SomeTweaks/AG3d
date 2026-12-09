// =============================================================================
//  v22r_a06_tests.cpp  —  AG3D audit slice A06 regression tests (NEW FILE).
//
//  Covers the a06 audit slice:
//    * src/Core/Math/AGMath.h        (deterministic math primitives + RNG)
//    * src/AI/Core/TaskFSM.{h,cpp}   (hierarchical NPC task FSM)
//    * src/PCG/v22b/DistrictTheming  (district theme tables + selectors)
//
//  Conventions: Y-up, left-handed, metres/seconds/radians. Plain main(),
//  Require() aborts on failure (same style as BuildingGenerator_tests.cpp).
//  NOTE: no braced-init lists with commas may appear inside Require(...) —
//  the preprocessor splits them into extra macro arguments. All such values
//  are hoisted into named locals first.
//
//  Build (from the AG3dC++ root, after vcvars64):
//    cl /nologo /std:c++20 /EHsc /I src v22r_a06_tests.cpp ^
//       src\AI\Core\TaskFSM.cpp src\PCG\v22b\DistrictTheming.cpp ^
//       /Fe:F:\WinTemp\v22r_a06_tests.exe
// =============================================================================

#include "Core/Math/AGMath.h"
#include "AI/Core/TaskFSM.h"
#include "PCG/v22b/DistrictTheming.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace ag3d;
using namespace ag3d::ai;
using namespace ag3d::pcg::v22b;

namespace {

int g_tests = 0;

[[noreturn]] void Fail(const char* message, int line) {
    std::printf("  FAIL (line %d): %s\n", line, message);
    std::fflush(stdout);
    std::abort();
}

#define Require(condition)                                                     \
    do {                                                                       \
        ++g_tests;                                                             \
        if (!(condition)) {                                                    \
            Fail(#condition, __LINE__);                                        \
        }                                                                      \
    } while (0)

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

// ---------------------------------------------------------------------------
//  1. DeterministicRng
// ---------------------------------------------------------------------------
void TestDeterministicRng() {
    DeterministicRng a(1234u);
    DeterministicRng b(1234u);
    for (int i = 0; i < 256; ++i) {
        Require(a.NextUInt32() == b.NextUInt32());
    }
    // Zero seed is remapped away from the degenerate xorshift fixed point.
    DeterministicRng zero(0u);
    DeterministicRng remapped(0x6D2B79F5u);
    Require(zero.NextUInt32() == remapped.NextUInt32());

    for (int i = 0; i < 512; ++i) {
        const float value = a.NextFloat01();
        Require(value >= 0.0f && value < 1.0f);
        Require(std::isfinite(value));
    }
    Require(a.NextInt(5, 5) == 5);            // degenerate span
    Require(a.NextInt(7, 3) == 7);            // inverted range clamps low
    for (int i = 0; i < 256; ++i) {
        const int value = a.NextInt(-3, 4);
        Require(value >= -3 && value < 4);
    }
    // NextRange honours its bounds and stays deterministic for equal states.
    DeterministicRng c(99u);
    DeterministicRng d(99u);
    for (int i = 0; i < 64; ++i) {
        const float x = c.NextRange(-2.0f, 5.0f);
        const float y = d.NextRange(-2.0f, 5.0f);
        Require(x == y);
        Require(x >= -2.0f && x <= 5.0f);
    }
    // Hash helpers are pure functions of their inputs.
    Require(Hash32(0xCAFEBABEu) == Hash32(0xCAFEBABEu));
    Require(HashCombine(7u, 11u) == HashCombine(7u, 11u));
    Require(HashToFloat01(0u) == 0.0f);
}

// ---------------------------------------------------------------------------
//  2. AGMath vector / angle / quaternion contracts
// ---------------------------------------------------------------------------
void TestMathAngleAndVector() {
    const Vector3 zeroVector{};
    const Vector3 upVector = Normalize(zeroVector);
    const Vector3 up{0.0f, 1.0f, 0.0f};
    Require(Near(upVector.y, 1.0f));          // Y-up neutral fallback
    Require(Near(upVector.x, 0.0f));
    Require(Near(upVector.z, 0.0f));
    Require(SafeNormalize(zeroVector) == zeroVector);   // explicit zero fallback

    // WrapAngle maps to [-pi, pi): the boundary +pi wraps to -pi by design.
    Require(Near(WrapAngle(kPi), -kPi, 1.0e-5f));
    Require(Near(WrapAngle(-kPi), -kPi, 1.0e-5f));
    Require(Near(WrapAngle(0.25f), 0.25f, 1.0e-5f));
    Require(Near(WrapAngle(kPi + 0.25f), -(kPi - 0.25f), 1.0e-5f));
    Require(WrapAngle(kTwoPi * 3.0f + 0.25f) > 0.0f);
    Require(Near(Wrap(5.5f, 2.0f), 1.5f, 1.0e-5f));
    Require(Near(Wrap(-0.25f, 2.0f), 1.75f, 1.0e-5f));
    Require(Wrap(1.0f, 0.0f) == 0.0f);        // degenerate period

    // Slerp endpoints.
    const Quat qYawHalf = Quat::FromAxisAngle(up, kHalfPi);
    const Quat identity = Quat::Identity();
    const Quat mid = Slerp(identity, qYawHalf, 0.0f);
    Require(Near(mid.x, identity.x, 1.0e-5f));
    Require(Near(mid.w, identity.w, 1.0e-5f));
    const Quat end = Slerp(identity, qYawHalf, 1.0f);
    Require(Near(end.y, qYawHalf.y, 1.0e-4f));
    Require(Near(end.w, qYawHalf.w, 1.0e-4f));

    // Rotating +Z by +90 degrees yaw must land on +X (left-handed Y-up).
    const Vector3 forward{0.0f, 0.0f, 1.0f};
    const Vector3 rotated = qYawHalf.Rotate(forward);
    Require(Near(rotated.x, 1.0f, 1.0e-4f));
    Require(Near(rotated.z, 0.0f, 1.0e-4f));

    // Quaternion multiplication: q * q^-1 = identity.
    const Quat conjugate = qYawHalf.Conjugate();
    const Quat round = qYawHalf * conjugate;
    Require(Near(round.w, 1.0f, 1.0e-5f));
    const Vector3 roundAxis{round.x, round.y, round.z};
    Require(Near(Length(roundAxis), 0.0f, 1.0e-5f));

    // ToMatrix rotates the same way as Rotate().
    const Vector3 viaMatrix = TransformDirection(qYawHalf.ToMatrix(), forward);
    Require(Near(viaMatrix.x, 1.0f, 1.0e-4f));

    // MoveTowards never overshoots.
    Require(Near(MoveTowards(0.0f, 10.0f, 3.0f), 3.0f));
    Require(Near(MoveTowards(0.0f, 10.0f, 50.0f), 10.0f));
    Require(Near(MoveTowards(5.0f, 5.0f, 1.0f), 5.0f));
}

// ---------------------------------------------------------------------------
//  3. Intersections
// ---------------------------------------------------------------------------
void TestRayIntersections() {
    const Vector3 boxMin{-1.0f, -1.0f, 2.0f};
    const Vector3 boxMax{1.0f, 1.0f, 4.0f};
    const Aabb box{boxMin, boxMax};
    const Vector3 up{0.0f, 1.0f, 0.0f};

    const Vector3 origin{};
    const Vector3 dirZ{0.0f, 0.0f, 1.0f};
    const Vector3 dirX{1.0f, 0.0f, 0.0f};
    const Ray zRay{origin, dirZ};

    const RayHit hit = IntersectRayAabb(zRay, box);
    Require(hit.hit);
    Require(Near(hit.distance, 2.0f));
    Require(Near(hit.normal.z, -1.0f));       // entry face normal faces the origin

    const RayHit miss = IntersectRayAabb(Ray{origin, dirX}, box);
    Require(!miss.hit);

    // Ray starting inside: tMin stays 0, distance 0, hit reported.
    const Vector3 midPoint{0.0f, 0.0f, 3.0f};
    const RayHit inside = IntersectRayAabb(Ray{midPoint, dirZ}, box);
    Require(inside.hit);
    Require(inside.distance == 0.0f);

    // Parallel ray outside the slab misses; inside the slab hits.
    const Vector3 offSlab{5.0f, 0.0f, 0.0f};
    const RayHit parallelMiss = IntersectRayAabb(Ray{offSlab, dirZ}, box);
    Require(!parallelMiss.hit);
    const Vector3 beforeSlab{0.0f, 0.0f, -10.0f};
    const RayHit parallelHit = IntersectRayAabb(Ray{beforeSlab, dirZ}, box);
    Require(parallelHit.hit);

    // Non-normalized direction: distance must come back in world units.
    const Vector3 doubleZ{0.0f, 0.0f, 2.0f};
    const RayHit scaled = IntersectRayAabb(Ray{origin, doubleZ}, box, 100.0f, false);
    Require(scaled.hit);
    Require(Near(scaled.distance, 2.0f, 1.0e-4f));
    Require(Near(scaled.point.z, 2.0f, 1.0e-4f));

    // maxDistance bounds the result.
    const RayHit shortRay = IntersectRayAabb(zRay, box, 1.0f);
    Require(!shortRay.hit);

    // Sphere: entry, miss.
    const Vector3 sphereCenter{5.0f, 0.0f, 0.0f};
    const RayHit sphereHit = IntersectRaySphere(Ray{origin, dirX}, sphereCenter, 1.0f);
    Require(sphereHit.hit);
    Require(Near(sphereHit.distance, 4.0f));
    const Vector3 sphereHigh{5.0f, 100.0f, 0.0f};
    const RayHit sphereMiss = IntersectRaySphere(Ray{origin, dirX}, sphereHigh, 1.0f);
    Require(!sphereMiss.hit);

    // Plane from point + normal, then a ray hit.
    const Vector3 groundPoint{};
    const Plane ground = Plane::FromPointNormal(groundPoint, up);
    const Vector3 aboveGround{3.0f, 2.0f, -4.0f};
    Require(Near(ground.SignedDistance(aboveGround), 2.0f));
    const Vector3 highUp{0.0f, 5.0f, 0.0f};
    const Vector3 down{0.0f, -1.0f, 0.0f};
    const RayHit planeHit = IntersectRayPlane(Ray{highUp, down}, ground);
    Require(planeHit.hit);
    Require(Near(planeHit.distance, 5.0f));
    const Vector3 east{1.0f, 0.0f, 0.0f};
    const RayHit planeParallel = IntersectRayPlane(Ray{highUp, east}, ground);
    Require(!planeParallel.hit);

    // Segment helpers.
    const Vector3 segA{};
    const Vector3 segB{0.0f, 0.0f, 1.0f};
    const Vector3 midProbe{0.0f, 0.0f, 0.5f};
    const Vector3 closestMid = ClosestPointOnSegment(midProbe, segA, segB);
    Require(closestMid == midProbe);
    const Vector3 behindProbe{0.0f, 0.0f, -7.0f};
    const Vector3 clampedFront = ClosestPointOnSegment(behindProbe, segA, segB);
    Require(clampedFront == segA);
    const Vector3 p1a{};
    const Vector3 q1a{1.0f, 0.0f, 0.0f};
    const Vector3 p2a{0.0f, 3.0f, 0.0f};
    const Vector3 q2a{1.0f, 3.0f, 0.0f};
    Require(Near(SegmentSegmentDistanceSquared(p1a, q1a, p2a, q2a), 9.0f));
    const Vector3 p2b{0.0f, 2.0f, 0.0f};
    Require(Near(SegmentSegmentDistanceSquared(segA, segA, p2b, p2b), 4.0f));
}

// ---------------------------------------------------------------------------
//  4. Aabb + capsule
// ---------------------------------------------------------------------------
void TestAabbAndCapsule() {
    const Vector3 boxMin{-2.0f, -1.0f, -3.0f};
    const Vector3 boxMax{2.0f, 1.0f, 3.0f};
    const Aabb box{boxMin, boxMax};
    const Vector3 centerPoint{};
    const Vector3 outsideX{5.0f, 0.0f, 0.0f};
    const Vector3 outsideBox{2.5f, 0.0f, 0.0f};
    const Vector3 flippedMax{-1.0f, -1.0f, -1.0f};
    const Vector3 flippedMin{1.0f, 1.0f, 1.0f};

    Require(box.IsValid());
    Require(box.Contains(centerPoint));
    Require(!box.Contains(outsideBox));
    Require(Near(box.DistanceTo(outsideX), 3.0f));
    Require(Near(box.DistanceTo(centerPoint), 0.0f));

    const Aabb inverted{flippedMin, flippedMax};
    const Aabb normalized = NormalizeAabb(inverted);
    Require(normalized.IsValid());
    const Vector3 normalizedSize = normalized.Size();
    Require(Near(normalizedSize.x, 2.001f, 1.0e-3f));

    // Capsule vs box: clear miss, then a push-out normal for overlap.
    const Vector3 farA{-50.0f, 0.0f, 0.0f};
    const Vector3 farB{-40.0f, 0.0f, 0.0f};
    const Capsule farCapsule{farA, farB, 0.5f};
    Require(!CapsuleOverlapsAabb(farCapsule, box));

    Vector3 normal{};
    const Vector3 straddleA{1.9f, 0.0f, 0.0f};
    const Vector3 straddleB{2.1f, 0.0f, 0.0f};
    const Capsule touching{straddleA, straddleB, 0.5f};
    Require(CapsuleOverlapsAabb(touching, box, &normal));
    Require(Near(normal.x, 1.0f, 1.0e-3f));   // pushed out toward +X

    const Vector3 insideA{};
    const Vector3 insideB{0.0f, 0.5f, 0.0f};
    const Capsule within{insideA, insideB, 0.2f};
    Vector3 insideNormal{0.0f, -1.0f, 0.0f};
    Require(CapsuleOverlapsAabb(within, box, &insideNormal));
    Require(std::isfinite(insideNormal.x));
    Require(std::isfinite(insideNormal.y));
    Require(std::isfinite(insideNormal.z));
    Require(Near(Length(insideNormal), 1.0f, 1.0e-3f));
}

// ---------------------------------------------------------------------------
//  5. TaskFSM (links src/AI/Core/TaskFSM.cpp)
// ---------------------------------------------------------------------------
void TestTaskFsmBasics() {
    TaskFSMTuning tuning;
    tuning.idleWaitSeconds = 1.0f;
    tuning.idleLookSeconds = 1.0f;
    tuning.patrolPauseSeconds = 0.5f;
    tuning.combatAimSeconds = 0.2f;
    tuning.combatBurstSeconds = 0.2f;
    tuning.fleeSprintSeconds = 10.0f;
    tuning.fleeHideSeconds = 10.0f;

    TaskFSM fsm(tuning);
    Require(fsm.Behavior() == NpcBehavior::Idle);
    Require(fsm.Substate() == NpcSubstate::Wait);
    Require(fsm.TransitionCount() == 0);

    TaskFSMContext context;
    context.patrolRouteAvailable = true;
    context.ammunition = 3;

    TaskFSMOutput output = fsm.Update(1.1f, context);
    Require(output.behavior == NpcBehavior::Patrol);
    Require(output.substate == NpcSubstate::MoveToWaypoint);
    Require(output.wantsMove);

    fsm.SendEvent(TaskEvent::WaypointReached);
    output = fsm.Update(0.1f, context);
    Require(output.substate == NpcSubstate::Pause);
    Require(output.wantsWait);
    output = fsm.Update(0.6f, context);
    Require(output.substate == NpcSubstate::MoveToWaypoint);

    context.hasThreat = true;
    context.threatDistance = 10.0f;
    output = fsm.Update(0.1f, context);
    Require(output.behavior == NpcBehavior::Combat);
    Require(output.substate == NpcSubstate::Aim);
    Require(output.wantsAim);
    output = fsm.Update(0.21f, context);
    Require(output.substate == NpcSubstate::Fire);
    Require(output.wantsFire);

    context.ammunition = 0;
    output = fsm.Update(0.1f, context);
    Require(output.substate == NpcSubstate::Reload);
    Require(output.wantsReload);

    context.healthFraction = 0.1f;
    output = fsm.Update(0.1f, context);
    Require(output.behavior == NpcBehavior::Flee);
    Require(output.wantsSprint);

    fsm.SendEvent(TaskEvent::SafePointReached);
    output = fsm.Update(0.1f, context);
    Require(output.substate == NpcSubstate::Hide);

    context.healthFraction = 1.0f;
    context.inVehicle = true;
    output = fsm.Update(0.1f, context);
    Require(output.behavior == NpcBehavior::Drive);
    Require(output.substate == NpcSubstate::FollowLane);

    context.trafficSignalStop = true;
    output = fsm.Update(0.1f, context);
    Require(output.substate == NpcSubstate::StopAtSignal);

    context.trafficSignalStop = false;
    context.routeBlocked = true;
    output = fsm.Update(0.1f, context);
    Require(output.substate == NpcSubstate::Yield);
    context.routeBlocked = false;
    output = fsm.Update(0.1f, context);
    Require(output.substate == NpcSubstate::FollowLane);

    context.destinationReached = true;
    output = fsm.Update(0.1f, context);
    Require(output.substate == NpcSubstate::Parked);

    // Reset returns to the documented initial state.
    fsm.Reset();
    Require(fsm.Behavior() == NpcBehavior::Idle);
    Require(fsm.Substate() == NpcSubstate::Wait);

    // Determinism: two identical FSMs ticked identically stay in lockstep.
    TaskFSM first(tuning);
    TaskFSM second(tuning);
    TaskFSMContext shared;
    shared.patrolRouteAvailable = true;
    shared.ammunition = 2;
    for (int frame = 0; frame < 120; ++frame) {
        const TaskFSMOutput a = first.Update(1.0f / 60.0f, shared);
        const TaskFSMOutput b = second.Update(1.0f / 60.0f, shared);
        Require(a.behavior == b.behavior);
        Require(a.substate == b.substate);
        Require(a.substateSeconds == b.substateSeconds);
        Require(a.wantsMove == b.wantsMove);
        if (frame == 30) {
            shared.hasThreat = true;
            shared.threatDistance = 5.0f;
        }
    }
}

// ---------------------------------------------------------------------------
//  6. DistrictTheming (links src/PCG/v22b/DistrictTheming.cpp)
// ---------------------------------------------------------------------------
void TestDistrictTheming() {
    std::string error;
    Require(ValidateThemingTables(error));

    // Out-of-range district ids are clamped instead of reading out of bounds.
    const DistrictType invalid = static_cast<DistrictType>(kDistrictCount);
    const DistrictType farInvalid = static_cast<DistrictType>(250u);
    const DistrictTheme& clamped = ThemeForDistrict(invalid);
    const DistrictTheme& midtown = ThemeForDistrict(DistrictType::MidtownShops);
    Require(clamped.district == midtown.district);
    Require(&ThemeForDistrict(farInvalid) == &clamped);

    // Name mapping: known aliases resolve, unknown names return the sentinel.
    Require(DistrictByName("Downtown") == DistrictType::DowntownHighRise);
    Require(DistrictByName("MIDTOWN") == DistrictType::MidtownShops);
    Require(DistrictByName("beach") == DistrictType::Beachfront);
    Require(DistrictByName("not-a-district") == static_cast<DistrictType>(kDistrictCount));

    // Floor ranges are sane for every district.
    for (std::size_t i = 0; i < kDistrictCount; ++i) {
        const DistrictType district = static_cast<DistrictType>(i);
        const DistrictTheme& theme = ThemeForDistrict(district);
        Require(theme.minFloors >= 1);
        Require(theme.maxFloors >= theme.minFloors);
        Require(DistrictHeightMaxMeters(district) >= DistrictHeightMinMeters(district));
        Require(DistrictHeightMinMeters(district) > 0.0f);
    }

    // SelectArchetype: determinism first.
    const DistrictTheme& downtown = ThemeForDistrict(DistrictType::DowntownHighRise);
    DeterministicRng a(0xC0FFEEu);
    DeterministicRng b(0xC0FFEEu);
    for (int i = 0; i < 128; ++i) {
        Require(SelectArchetype(downtown, a) == SelectArchetype(downtown, b));
    }

    // Contract: the empirical archetype distribution must match the weight
    // table. This is the regression tripwire for the a06 audit finding that
    // SelectArchetype compares a fresh random draw against the *running sum*
    // of weights each iteration, which does NOT implement the weighted table
    // (e.g. Downtown archetype 1 has table weight 0.05 but is selected with
    // probability ~0.21). EXPECTED TO FAIL until SelectArchetype draws one
    // uniform sample and walks the cumulative distribution.
    {
        DeterministicRng rng(0xBEEF5EEDu);
        constexpr int kSamples = 20000;
        std::vector<int> histogram(kArchetypeCount, 0);
        for (int i = 0; i < kSamples; ++i) {
            const std::size_t index = static_cast<std::size_t>(SelectArchetype(downtown, rng));
            Require(index < kArchetypeCount);
            ++histogram[index];
        }
        for (std::size_t w = 0; w < kArchetypeCount; ++w) {
            const float expected = downtown.archetypeWeights[w];
            if (expected <= 0.0f) {
                continue;  // zero-weight archetypes may legitimately never fire
            }
            const float observed =
                static_cast<float>(histogram[w]) / static_cast<float>(kSamples);
            const float tolerance = std::max(0.02f, expected * 0.25f);
            if (std::abs(observed - expected) > tolerance) {
                std::printf(
                    "  archetype %zu: table weight %.4f, observed frequency %.4f"
                    " (SelectArchetype does not implement the weight table)\n",
                    w, expected, observed);
                std::fflush(stdout);
            }
            Require(std::abs(observed - expected) <= tolerance);
        }
    }

    // SelectPalette honours the alternate chance and stays deterministic.
    const DistrictTheme& beach = ThemeForDistrict(DistrictType::Beachfront);
    DeterministicRng p1(77u);
    DeterministicRng p2(77u);
    for (int i = 0; i < 64; ++i) {
        Require(&SelectPalette(beach, p1) == &SelectPalette(beach, p2));
    }
}

int g_total = 0;

void Run(void (*test)(), const char* name) {
    ++g_total;
    std::printf("[%2d] %s\n", g_total, name);
    std::fflush(stdout);
    test();
}

} // namespace

int main() {
    Run(TestDeterministicRng, "DeterministicRng determinism and bounds");
    Run(TestMathAngleAndVector, "AGMath angles, vectors, quaternions (Y-up LH)");
    Run(TestRayIntersections, "AGMath ray/sphere/plane intersections");
    Run(TestAabbAndCapsule, "AGMath Aabb + capsule overlap");
    Run(TestTaskFsmBasics, "TaskFSM behaviours and determinism");
    Run(TestDistrictTheming, "DistrictTheming tables, selectors, distribution");
    std::printf("ALL %d TEST GROUPS PASSED (%d checks)\n", g_total, g_tests);
    return 0;
}

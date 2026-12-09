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
        Require(Near(x, y, 0.0f));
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
    // Y-up is the neutral fallback everywhere.
    const Vector3 zero{};
    Require(Near(Normalize(zero).y, 1.0f));   // fallback = +Y
    Require(SafeNormalize(zero) == zero);     // explicit zero fallback

    Require(Near(WrapAngle(kPi), 0.0f, 1.0e-5f));
    Require(Near(WrapAngle(-kPi), 0.0f, 1.0e-5f));
    Require(WrapAngle(kTwoPi * 3.0f + 0.25f) > 0.0f);
    Require(Near(Wrap(5.5f, 2.0f), 1.5f, 1.0e-5f));
    Require(Near(Wrap(-0.25f, 2.0f), 1.75f, 1.0e-5f));
    Require(Wrap(1.0f, 0.0f) == 0.0f);        // degenerate period

    // Slerp endpoints and identity.
    const Quat qYawHalf = Quat::FromAxisAngle(Vector3{0.0f, 1.0f, 0.0f}, kHalfPi);
    const Quat identity = Quat::Identity();
    const Quat mid = Slerp(identity, qYawHalf, 0.0f);
    Require(Near(mid.x, identity.x, 1.0e-5f) && Near(mid.w, identity.w, 1.0e-5f));
    const Quat end = Slerp(identity, qYawHalf, 1.0f);
    Require(Near(end.y, qYawHalf.y, 1.0e-4f) && Near(end.w, qYawHalf.w, 1.0e-4f));
    // Rotating +Z by 90 degrees yaw must land on +X (left-handed Y-up).
    const Vector3 rotated = qYawHalf.Rotate(Vector3{0.0f, 0.0f, 1.0f});
    Require(Near(rotated.x, 1.0f, 1.0e-4f));
    Require(Near(rotated.z, 0.0f, 1.0e-4f));
    // Quaternion multiplication: q * q^-1 = identity.
    const Quat round = qYawHalf * qYawHalf.Conjugate();
    Require(Near(round.w, 1.0f, 1.0e-5f));
    Require(Near(Length(Vector3{round.x, round.y, round.z}), 0.0f, 1.0e-5f));
    // ToMatrix rotates the same way as Rotate().
    const Vector3 viaMatrix = TransformDirection(qYawHalf.ToMatrix(), Vector3{0.0f, 0.0f, 1.0f});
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
    const Aabb box{Vector3{-1.0f, -1.0f, 2.0f}, Vector3{1.0f, 1.0f, 4.0f}};

    const RayHit hit = IntersectRayAabb(Ray{Vector3{}, Vector3{0.0f, 0.0f, 1.0f}}, box);
    Require(hit.hit);
    Require(Near(hit.distance, 2.0f));
    Require(Near(hit.normal.z, -1.0f));       // entry face normal faces the origin

    const RayHit miss = IntersectRayAabb(Ray{Vector3{}, Vector3{1.0f, 0.0f, 0.0f}}, box);
    Require(!miss.hit);

    // Ray starting inside: tMin stays 0, distance 0, hit reported.
    const RayHit inside = IntersectRayAabb(
        Ray{Vector3{0.0f, 0.0f, 3.0f}, Vector3{0.0f, 0.0f, 1.0f}}, box);
    Require(inside.hit);
    Require(inside.distance == 0.0f);

    // Parallel ray outside the slab misses; inside the slab hits.
    const RayHit parallelMiss =
        IntersectRayAabb(Ray{Vector3{5.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, 1.0f}}, box);
    Require(!parallelMiss.hit);
    const RayHit parallelHit =
        IntersectRayAabb(Ray{Vector3{0.0f, 0.0f, -10.0f}, Vector3{0.0f, 0.0f, 1.0f}}, box);
    Require(parallelHit.hit);

    // Non-normalized direction: distance must come back in world units.
    const Ray unnormalized{Vector3{}, Vector3{0.0f, 0.0f, 2.0f}};
    const RayHit scaled = IntersectRayAabb(unnormalized, box, 100.0f, false);
    Require(scaled.hit);
    Require(Near(scaled.distance, 2.0f, 1.0e-4f));
    Require(Near(scaled.point.z, 2.0f, 1.0e-4f));

    // maxDistance bounds the result.
    const RayHit shortRay =
        IntersectRayAabb(Ray{Vector3{}, Vector3{0.0f, 0.0f, 1.0f}}, box, 1.0f);
    Require(!shortRay.hit);

    // Sphere: entry, miss, and inside-origin cases.
    const RayHit sphereHit = IntersectRaySphere(
        Ray{Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f}},
        Vector3{5.0f, 0.0f, 0.0f}, 1.0f);
    Require(sphereHit.hit && Near(sphereHit.distance, 4.0f));
    const RayHit sphereMiss = IntersectRaySphere(
        Ray{Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f}},
        Vector3{5.0f, 100.0f, 0.0f}, 1.0f);
    Require(!sphereMiss.hit);

    // Plane from point + normal, then a ray hit.
    const Plane ground = Plane::FromPointNormal(Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.0f, 1.0f, 0.0f});
    Require(Near(ground.SignedDistance(Vector3{3.0f, 2.0f, -4.0f}), 2.0f));
    const RayHit planeHit = IntersectRayPlane(
        Ray{Vector3{0.0f, 5.0f, 0.0f}, Vector3{0.0f, -1.0f, 0.0f}}, ground);
    Require(planeHit.hit && Near(planeHit.distance, 5.0f));
    const RayHit planeParallel = IntersectRayPlane(
        Ray{Vector3{0.0f, 5.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f}}, ground);
    Require(!planeParallel.hit);

    // Segment helpers.
    Require(ClosestPointOnSegment(Vector3{0.0f, 0.0f, 0.5f},
                                  Vector3{0.0f, 0.0f, 0.0f},
                                  Vector3{0.0f, 0.0f, 1.0f}) == Vector3{0.0f, 0.0f, 0.5f});
    Require(ClosestPointOnSegment(Vector3{0.0f, 0.0f, -7.0f},
                                  Vector3{0.0f, 0.0f, 0.0f},
                                  Vector3{0.0f, 0.0f, 1.0f}) == Vector3{0.0f, 0.0f, 0.0f});
    Require(Near(SegmentSegmentDistanceSquared(
        Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f},
        Vector3{0.0f, 3.0f, 0.0f}, Vector3{1.0f, 3.0f, 0.0f}), 9.0f));
    Require(Near(SegmentSegmentDistanceSquared(
        Vector3{}, Vector3{}, Vector3{0.0f, 2.0f, 0.0f}, Vector3{0.0f, 2.0f, 0.0f}), 4.0f));
}

// ---------------------------------------------------------------------------
//  4. Aabb + capsule
// ---------------------------------------------------------------------------
void TestAabbAndCapsule() {
    const Aabb box{Vector3{-2.0f, -1.0f, -3.0f}, Vector3{2.0f, 1.0f, 3.0f}};
    Require(box.IsValid());
    Require(box.Contains(Vector3{}));
    Require(!box.Contains(Vector3{2.5f, 0.0f, 0.0f}));
    Require(Near(box.DistanceTo(Vector3{5.0f, 0.0f, 0.0f}), 3.0f));
    Require(Near(box.DistanceTo(Vector3{0.0f, 0.0f, 0.0f}), 0.0f));

    const Aabb normalized = NormalizeAabb(Aabb{Vector3{1.0f, 1.0f, 1.0f}, Vector3{-1.0f, -1.0f, -1.0f}});
    Require(normalized.IsValid());
    Require(Near(normalized.Size().x, 2.0f + 0.001f, 1.0e-3f));

    // Capsule vs box: clear miss, clear hit, and a push-out normal for a
    // capsule resting inside the box.
    const Capsule farCapsule{Vector3{-50.0f, 0.0f, 0.0f}, Vector3{-40.0f, 0.0f, 0.0f}, 0.5f};
    Require(!CapsuleOverlapsAabb(farCapsule, box));

    Vector3 normal{};
    const Capsule touching{Vector3{1.9f, 0.0f, 0.0f}, Vector3{2.1f, 0.0f, 0.0f}, 0.5f};
    Require(CapsuleOverlapsAabb(touching, box, &normal));
    Require(Near(normal.x, 1.0f, 1.0e-3f));   // pushed out toward +X

    const Capsule inside{Vector3{}, Vector3{0.0f, 0.5f, 0.0f}, 0.2f};
    Vector3 insideNormal{0.0f, -1.0f, 0.0f};
    Require(CapsuleOverlapsAabb(inside, box, &insideNormal));
    Require(std::isfinite(insideNormal.x) && std::isfinite(insideNormal.y) && std::isfinite(insideNormal.z));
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
        Require(Near(a.substateSeconds, b.substateSeconds, 0.0f));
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
            const float observed = static_cast<float>(histogram[w]) / static_cast<float>(kSamples);
            const float tolerance = std::max(0.02f, expected * 0.25f);
            if (!(std::abs(observed - expected) <= tolerance)) {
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

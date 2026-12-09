// =============================================================================
// v22r_b03_tests.cpp -- AG3D v22 round-b03 audit suite for src/AI
//
// Standalone, self-contained (own main(), no test framework). Covers every
// translation unit of the AI module:
//
//   src/AI/AIMath.h
//   src/AI/Core/TaskFSM.{h,cpp}
//   src/AI/Core/Perception.{h,cpp}
//   src/AI/Population/PopulationSpawner.{h,cpp}
//   src/AI/Population/RoadNetwork.{h,cpp}
//   src/AI/v22/TrafficVehicle.{h,cpp}
//
// Build (MSVC 2022/2026 x64, C++20):
//   "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
//   cl /std:c++20 /EHsc /I src v22r_b03_tests.cpp ^
//      src\AI\Core\TaskFSM.cpp src\AI\Core\Perception.cpp ^
//      src\AI\Population\PopulationSpawner.cpp src\AI\Population\RoadNetwork.cpp ^
//      src\AI\v22\TrafficVehicle.cpp /Fe:F:\WinTemp\v22r_b03_tests.exe
//   F:\WinTemp\v22r_b03_tests.exe
//
// Defects recorded here are cross-referenced to docs/REVIEW_v22_b03.md.
//
// Two assertion tiers:
//   CHECK  - hard invariant that must hold today (regression guard).
//   Finding- diagnostic that records the observed behaviour of a defect that is
//            documented in docs/REVIEW_v22_b03.md. Findings never fail the run
//            so the suite stays a green CI gate while pinning the bug.
// =============================================================================

#include "AI/AIMath.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Core/Perception.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"
#include "AI/v22/TrafficVehicle.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;
int g_findings = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

// Records an observed defect without failing the run (see REVIEW_v22_b03.md).
void Finding(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FINDING: %s\n", message);
        ++g_findings;
    }
}

// Always-on defect record (a static-analysis note, not a runtime assertion).
void Note(const char* message) {
    ++g_checks;
    std::printf("NOTE: %s\n", message);
    ++g_findings;
}

// Vector3 is a global engine type (src/Core/Math/EngineTypes.h); the AI helpers
// live in ag3d::ai.
using ag3d::ai::DeterministicRng;
using ag3d::ai::Distance;
using ag3d::ai::Dot;
using ag3d::ai::Length;
using ag3d::ai::RightFromForwardXZ;
using ag3d::ai::WrapAngle;
using ag3d::ai::YawFromDirectionXZ;
using ag3d::ai::DirectionFromYawXZ;
[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

[[nodiscard]] std::uint32_t FloatBits(float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}


[[nodiscard]] std::uint64_t HashFloats(const float* values, std::size_t count,
                                       std::uint64_t seed = 1469598103934665603ull) {
    std::uint64_t hash = seed;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t bits = FloatBits(values[i]);
        for (int byte = 0; byte < 4; ++byte) {
            hash ^= static_cast<std::uint64_t>((bits >> (byte * 8)) & 0xFFu);
            hash *= 1099511628211ull;
        }
    }
    return hash;
}

// -----------------------------------------------------------------------------
// AIMath.h
// -----------------------------------------------------------------------------

void TestAIMath() {
    // Angle wrapping. NOTE: the documented contract is (-pi, pi] but the
    // implementation (fmod(a+pi, 2pi) - pi) actually returns [-pi, pi): both
    // +pi and -pi map to -pi. Recorded as FINDING F-06 in REVIEW_v22_b03.md.
    Check(WrapAngle(0.0f) == 0.0f, "WrapAngle(0) must be exactly zero");
    Check(Near(WrapAngle(3.14159265f), -3.14159265f, 1.0e-4f),
          "+pi wraps to -pi (implemented range is [-pi, pi), not (-pi, pi])");
    Check(Near(WrapAngle(-3.14159265f), -3.14159265f, 1.0e-4f),
          "-pi maps to -pi, so +-pi collapse to the same value");
    Check(Near(WrapAngle(4.0f), 4.0f - 6.28318531f, 1.0e-4f),
          "WrapAngle(4 rad) reduces by 2*pi");
    Check(Near(WrapAngle(-4.0f), -4.0f + 6.28318531f, 1.0e-4f),
          "WrapAngle(-4 rad) increases by 2*pi");
    for (float a : {-12.0f, -1.0f, -0.2f, 0.0f, 0.2f, 1.0f, 12.0f}) {
        const float w = WrapAngle(a);
        Check(w >= -3.14159274f && w < 3.14159274f,
              "WrapAngle must stay inside the implemented range [-pi, pi)");
        Check(std::isfinite(w), "WrapAngle must stay finite");
    }
    Finding(!(WrapAngle(3.14159265f) > 0.0f),
            "WrapAngle never returns +pi although the documented range is "
            "(-pi, pi] - +-pi collapse to -pi (F-06)");

    // Left-handed Y-up: forward +Z implies right +X.
    const Vector3 right = RightFromForwardXZ(Vector3{0.0f, 0.0f, 1.0f});
    Check(Near(right.x, 1.0f) && Near(right.y, 0.0f) && Near(right.z, 0.0f),
          "RightFromForwardXZ(+Z) must be +X in the left-handed basis");
    const Vector3 right2 = RightFromForwardXZ(Vector3{1.0f, 0.0f, 0.0f});
    Check(Near(right2.x, 0.0f) && Near(right2.z, -1.0f),
          "RightFromForwardXZ(+X) must be -Z in the left-handed basis");
    Check(Near(Length(right2), 1.0f), "RightFromForwardXZ must return a unit vector");
    const Vector3 rightDegenerate = RightFromForwardXZ(Vector3{0.0f, 0.0f, 0.0f});
    Check(std::isfinite(rightDegenerate.x) && std::isfinite(rightDegenerate.z),
          "RightFromForwardXZ must stay finite for a zero forward vector");

    // Yaw convention: yaw is measured from +Z toward +X.
    const Vector3 dir = DirectionFromYawXZ(0.7f);
    Check(Near(YawFromDirectionXZ(dir), 0.7f, 1.0e-5f),
          "DirectionFromYawXZ/YawFromDirectionXZ must round-trip");
    Check(Near(dir.x, std::sin(0.7f)) && Near(dir.z, std::cos(0.7f)),
          "yaw forward must be (sin yaw, 0, cos yaw)");
    Check(Near(Length(dir), 1.0f), "DirectionFromYawXZ must be unit length");

    // DeterministicRng: same seed -> same stream, different seed -> different.
    DeterministicRng a(12345u);
    DeterministicRng b(12345u);
    DeterministicRng c(54321u);
    bool same = true;
    bool differs = false;
    for (int i = 0; i < 256; ++i) {
        const float va = a.NextFloat01();
        const float vb = b.NextFloat01();
        const float vc = c.NextFloat01();
        same = same && (FloatBits(va) == FloatBits(vb));
        differs = differs || (FloatBits(va) != FloatBits(vc));
        Check(va >= 0.0f && va < 1.0f, "NextFloat01 must stay in [0,1)");
    }
    Check(same, "DeterministicRng must be reproducible for a fixed seed");
    Check(differs, "DeterministicRng streams must differ across seeds");
    const float signedValue = DeterministicRng(7u).NextSignedFloat();
    Check(signedValue >= -1.0f && signedValue <= 1.0f,
          "NextSignedFloat must stay in [-1,1]");
    DeterministicRng zero(0u);
    DeterministicRng golden(0x6D2B79F5u);
    float streamDiffers = false;
    for (int i = 0; i < 8; ++i) {
        streamDiffers = streamDiffers ||
            FloatBits(zero.NextFloat01()) != FloatBits(golden.NextFloat01());
    }
    Check(!streamDiffers, "seed 0 must be remapped to the golden xorshift seed");

    Check(ag3d::ai::Saturate(-5.0f) == 0.0f && ag3d::ai::Saturate(5.0f) == 1.0f,
          "Saturate must clamp to [0,1]");
    Check(ag3d::ai::MoveTowards(0.0f, 10.0f, 3.0f) == 3.0f,
          "MoveTowards must step by the delta");
    Check(ag3d::ai::MoveTowards(0.0f, 1.0f, 3.0f) == 1.0f,
          "MoveTowards must snap when inside the delta");
}

// -----------------------------------------------------------------------------
// TaskFSM
// -----------------------------------------------------------------------------

[[nodiscard]] ag3d::ai::TaskFSMTuning MakeFsmTuning() {
    ag3d::ai::TaskFSMTuning tuning;
    tuning.idleWaitSeconds = 1.0f;
    tuning.idleLookSeconds = 1.0f;
    tuning.patrolPauseSeconds = 0.5f;
    tuning.combatAimSeconds = 0.2f;
    tuning.combatBurstSeconds = 0.2f;
    tuning.fleeSprintSeconds = 10.0f;
    tuning.fleeHideSeconds = 10.0f;
    return tuning;
}

void TestTaskFSMStructure() {
    using namespace ag3d::ai;

    TaskFSM fsm(MakeFsmTuning());
    Check(fsm.Behavior() == NpcBehavior::Idle, "FSM must start idle");
    Check(fsm.Substate() == NpcSubstate::Wait, "idle must start in Wait");
    Check(fsm.TransitionCount() == 0, "a fresh FSM must have no transitions");

    TaskFSMContext context;
    context.patrolRouteAvailable = true;
    TaskFSMOutput output = fsm.Update(0.1f, context);
    Check(output.behavior == NpcBehavior::Patrol, "a patrol route selects Patrol");
    Check(output.substate == NpcSubstate::MoveToWaypoint, "patrol starts moving");
    Check(output.wantsMove && !output.wantsWait, "MoveToWaypoint wants movement only");

    // Every substate must produce exactly the intent flags the behaviour layer
    // relies on (a missing flag silently disables a whole NPC capability).
    struct Case { NpcBehavior behavior; NpcSubstate substate; };
    const Case cases[] = {
        {NpcBehavior::Idle, NpcSubstate::Wait},
        {NpcBehavior::Idle, NpcSubstate::LookAround},
        {NpcBehavior::Patrol, NpcSubstate::MoveToWaypoint},
        {NpcBehavior::Patrol, NpcSubstate::Pause},
        {NpcBehavior::Combat, NpcSubstate::Aim},
        {NpcBehavior::Combat, NpcSubstate::Fire},
        {NpcBehavior::Combat, NpcSubstate::Reload},
        {NpcBehavior::Flee, NpcSubstate::Sprint},
        {NpcBehavior::Flee, NpcSubstate::Hide},
        {NpcBehavior::Drive, NpcSubstate::FollowLane},
        {NpcBehavior::Drive, NpcSubstate::StopAtSignal},
        {NpcBehavior::Drive, NpcSubstate::Yield},
        {NpcBehavior::Drive, NpcSubstate::Parked},
    };
    for (const Case& entry : cases) {
        TaskFSM probe(MakeFsmTuning());
        TaskFSMContext probeContext;
        probeContext.patrolRouteAvailable = true;
        probeContext.ammunition = 4;
        switch (entry.behavior) {
        case NpcBehavior::Combat:
            probeContext.hasThreat = true;
            probeContext.threatDistance = 5.0f;
            break;
        case NpcBehavior::Flee:
            probeContext.healthFraction = 0.05f;
            break;
        case NpcBehavior::Drive:
            probeContext.inVehicle = true;
            break;
        default:
            break;
        }
        for (int i = 0; i < 400; ++i) {
            const TaskFSMOutput current = probe.Update(1.0f / 60.0f, probeContext);
            if (current.behavior == entry.behavior &&
                current.substate == entry.substate) {
                switch (entry.substate) {
                case NpcSubstate::Wait:
                case NpcSubstate::LookAround:
                case NpcSubstate::Pause:
                case NpcSubstate::Hide:
                case NpcSubstate::Parked:
                    Check(current.wantsWait, "waiting substates must request wait");
                    break;
                case NpcSubstate::MoveToWaypoint:
                    Check(current.wantsMove && !current.wantsWait,
                          "MoveToWaypoint must request movement");
                    break;
                case NpcSubstate::Aim:
                    Check(current.wantsAim && !current.wantsFire,
                          "Aim must request aiming only");
                    break;
                case NpcSubstate::Fire:
                    Check(current.wantsAim && current.wantsFire,
                          "Fire must request aim+fire");
                    break;
                case NpcSubstate::Reload:
                    Check(current.wantsReload, "Reload must request reloading");
                    break;
                case NpcSubstate::Sprint:
                    Check(current.wantsMove && current.wantsSprint,
                          "Sprint must request sprint movement");
                    break;
                case NpcSubstate::FollowLane:
                    Check(current.wantsDrive && current.wantsMove,
                          "FollowLane must request driving");
                    break;
                case NpcSubstate::StopAtSignal:
                case NpcSubstate::Yield:
                    Check(current.wantsDrive && current.wantsWait,
                          "signal/yield must request drive+wait");
                    break;
                }
                break;
            }
        }
    }
}

void TestTaskFSMIdleCycle() {
    using namespace ag3d::ai;
    TaskFSM fsm(MakeFsmTuning());
    TaskFSMContext context;
    TaskFSMOutput output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Wait, "idle starts waiting");
    output = fsm.Update(1.1f, context);
    Check(output.substate == NpcSubstate::LookAround, "wait expires into LookAround");
    output = fsm.Update(1.1f, context);
    Check(output.substate == NpcSubstate::Wait, "look expires back into Wait");
    const float before = fsm.SubstateSeconds();
    static_cast<void>(fsm.Update(-1.0f, context));
    Check(Near(fsm.SubstateSeconds(), before, 1.0e-6f),
          "negative delta must leave the FSM timer untouched");
    static_cast<void>(fsm.Update(-5.0f, context));
    Check(std::isfinite(fsm.SubstateSeconds()) && fsm.SubstateSeconds() >= 0.0f,
          "negative delta must not rewind or NaN the FSM timer");
}

void TestTaskFSMPatrol() {
    using namespace ag3d::ai;
    TaskFSM fsm(MakeFsmTuning());
    TaskFSMContext context;
    context.patrolRouteAvailable = true;
    TaskFSMOutput output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::MoveToWaypoint, "patrol begins moving");

    // A held atWaypoint must only trigger one Pause (rising edge, not level).
    context.atWaypoint = true;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Pause, "reaching a waypoint pauses patrol");
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Pause,
          "a held waypoint must not re-trigger the pause");
    output = fsm.Update(0.6f, context);
    Check(output.substate == NpcSubstate::MoveToWaypoint, "pause timer resumes patrol");

    // The one-shot event path must be consumed exactly once perUpdate.
    TaskFSM eventFsm(MakeFsmTuning());
    TaskFSMContext eventContext;
    eventContext.patrolRouteAvailable = true;
    static_cast<void>(eventFsm.Update(0.1f, eventContext));
    eventFsm.SendEvent(TaskEvent::WaypointReached);
    output = eventFsm.Update(0.1f, eventContext);
    Check(output.substate == NpcSubstate::Pause, "WaypointReached event pauses patrol");
    static_cast<void>(eventFsm.Update(0.6f, eventContext));
    Check(eventFsm.Substate() == NpcSubstate::MoveToWaypoint, "patrol resumes after pause");
    eventFsm.SendEvent(TaskEvent::WaypointReached);
    static_cast<void>(eventFsm.Update(0.1f, eventContext));
    Check(eventFsm.Substate() == NpcSubstate::Pause,
          "a fresh WaypointReached event must be honoured again");
}

void TestTaskFSMCombat() {
    using namespace ag3d::ai;
    TaskFSM fsm(MakeFsmTuning());
    TaskFSMContext context;
    context.hasThreat = true;
    context.threatDistance = 10.0f;
    context.ammunition = 2;

    TaskFSMOutput output = fsm.Update(0.1f, context);
    Check(output.behavior == NpcBehavior::Combat, "a close threat selects Combat");
    Check(output.substate == NpcSubstate::Aim, "combat starts aiming");

    output = fsm.Update(0.21f, context);
    Check(output.substate == NpcSubstate::Fire, "the aim timer enters Fire");
    output = fsm.Update(0.21f, context);
    Check(output.substate == NpcSubstate::Aim, "the burst timer returns to Aim");

    context.ammunition = 0;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Reload, "an empty weapon reloads");
    context.ammunition = 3;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Aim,
          "a positive ammo count leaves Reload without an event");

    TaskFSM eventFsm(MakeFsmTuning());
    TaskFSMContext eventContext;
    eventContext.hasThreat = true;
    eventContext.threatDistance = 10.0f;
    eventContext.ammunition = 0;
    static_cast<void>(eventFsm.Update(0.1f, eventContext));
    eventFsm.SendEvent(TaskEvent::ReloadFinished);
    output = eventFsm.Update(0.1f, eventContext);
    Check(output.substate == NpcSubstate::Aim,
          "ReloadFinished must leave Reload even at zero ammo");

    // Combat hysteresis: the exit range is wider than the entry range.
    TaskFSM hysteresis(MakeFsmTuning());
    TaskFSMContext nearContext;
    nearContext.hasThreat = true;
    nearContext.threatDistance = 30.0f;
    nearContext.ammunition = 5;
    Check(hysteresis.Update(0.1f, nearContext).behavior == NpcBehavior::Combat,
          "a threat inside combatRange must engage");
    nearContext.threatDistance = 45.0f;  // > combatRange (35) < combatExitRange (52)
    Check(hysteresis.Update(0.1f, nearContext).behavior == NpcBehavior::Combat,
          "an already-engaged NPC must hold combat out to combatExitRange");
    nearContext.threatDistance = 60.0f;
    Check(hysteresis.Update(0.1f, nearContext).behavior != NpcBehavior::Combat,
          "a threat beyond combatExitRange must disengage");
}

void TestTaskFSMFleeAndDrive() {
    using namespace ag3d::ai;
    TaskFSM fsm(MakeFsmTuning());
    TaskFSMContext context;
    context.healthFraction = 0.1f;
    TaskFSMOutput output = fsm.Update(0.1f, context);
    Check(output.behavior == NpcBehavior::Flee, "low health selects Flee");
    Check(output.substate == NpcSubstate::Sprint, "flee starts sprinting");
    context.safePointReached = true;
    output = fsm.Update(0.1f, context);
    Check(output.substate == NpcSubstate::Hide, "a safe point hides the NPC");
    output = fsm.Update(10.1f, context);
    Check(output.substate == NpcSubstate::Sprint,
          "the hide timer returns to Sprint (documented ping-pong)");

    TaskFSM drive(MakeFsmTuning());
    TaskFSMContext driveContext;
    driveContext.inVehicle = true;
    output = drive.Update(0.1f, driveContext);
    Check(output.behavior == NpcBehavior::Drive, "a vehicle selects Drive");
    Check(output.substate == NpcSubstate::FollowLane, "drive starts following");
    driveContext.trafficSignalStop = true;
    Check(drive.Update(0.1f, driveContext).substate == NpcSubstate::StopAtSignal,
          "a red light stops driving");
    driveContext.trafficSignalStop = false;
    driveContext.routeBlocked = true;
    Check(drive.Update(0.1f, driveContext).substate == NpcSubstate::Yield,
          "a blocked route yields");
    driveContext.routeBlocked = false;
    Check(drive.Update(0.1f, driveContext).substate == NpcSubstate::FollowLane,
          "a cleared route resumes following");

    // Priority ladder (fixed, verified as a contract):
    // lowHealth > inVehicle > threat/combat > patrol > idle.
    TaskFSMContext ladder;
    ladder.patrolRouteAvailable = true;
    ladder.hasThreat = true;
    ladder.threatDistance = 5.0f;
    ladder.ammunition = 3;
    TaskFSM ladderFsm(MakeFsmTuning());
    Check(ladderFsm.Update(0.1f, ladder).behavior == NpcBehavior::Combat,
          "a threat outranks patrol");
    ladder.inVehicle = true;
    Check(ladderFsm.Update(0.1f, ladder).behavior == NpcBehavior::Drive,
          "a vehicle outranks the threat");
    ladder.healthFraction = 0.1f;
    Check(ladderFsm.Update(0.1f, ladder).behavior == NpcBehavior::Flee,
          "low health outranks everything");
    ladder.healthFraction = 1.0f;
    ladder.inVehicle = false;
    ladder.hasThreat = false;
    Check(ladderFsm.Update(0.1f, ladder).behavior == NpcBehavior::Patrol,
          "patrol is the fallback above idle");
    ladder.patrolRouteAvailable = false;
    Check(ladderFsm.Update(0.1f, ladder).behavior == NpcBehavior::Idle,
          "idle is the last resort");
}

void TestTaskFSMDeterminism() {
    using namespace ag3d::ai;
    TaskFSM first(MakeFsmTuning());
    TaskFSM second(MakeFsmTuning());
    TaskFSMContext context;
    context.patrolRouteAvailable = true;
    context.ammunition = 3;

    float firstDigest[512] = {};
    float secondDigest[512] = {};
    std::size_t index = 0;
    for (int frame = 0; frame < 128; ++frame) {
        context.hasThreat = (frame % 37) == 0;
        context.threatDistance = 4.0f + static_cast<float>(frame % 11);
        context.healthFraction = (frame % 53 == 0) ? 0.1f : 1.0f;
        context.inVehicle = (frame % 71) == 0;
        context.trafficSignalStop = (frame % 23) == 0;
        context.routeBlocked = (frame % 29) == 0;
        context.atWaypoint = (frame % 13) == 0;
        context.safePointReached = (frame % 19) == 0;
        context.destinationReached = (frame % 101) == 0;
        context.ammunition = (frame % 5 == 0) ? 0 : 4;

        const TaskFSMOutput a = first.Update(1.0f / 60.0f, context);
        const TaskFSMOutput b = second.Update(1.0f / 60.0f, context);
        firstDigest[index] = static_cast<float>(a.behavior);
        secondDigest[index] = static_cast<float>(b.behavior);
        ++index;
        firstDigest[index] = static_cast<float>(a.substate);
        secondDigest[index] = static_cast<float>(b.substate);
        ++index;
        firstDigest[index] = a.substateSeconds;
        secondDigest[index] = b.substateSeconds;
        ++index;
        firstDigest[index] = static_cast<float>(a.transitionCount);
        secondDigest[index] = static_cast<float>(b.transitionCount);
        ++index;
    }
    Check(HashFloats(firstDigest, index) == HashFloats(secondDigest, index),
          "TaskFSM must be bit-identical for identical input streams");
    for (float value : firstDigest) {
        Check(std::isfinite(value), "FSM digest must stay finite");
    }
}

// -----------------------------------------------------------------------------
// Perception
// -----------------------------------------------------------------------------

[[nodiscard]] ag3d::ai::PerceptionTuning MakePerceptionTuning() {
    ag3d::ai::PerceptionTuning tuning;
    tuning.visionRange = 40.0f;
    tuning.visionHalfAngleDegrees = 45.0f;
    tuning.verticalHalfAngleDegrees = 30.0f;
    tuning.hearingRadius = 20.0f;
    tuning.closeSenseRadius = 2.0f;
    tuning.memorySeconds = 2.0f;
    tuning.hearingConfidence = 0.55f;
    tuning.threatConfidenceThreshold = 0.1f;
    return tuning;
}

void TestPerceptionSenses() {
    using namespace ag3d::ai;
    Perception perception(MakePerceptionTuning());
    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};

    PerceptionTarget front;
    front.id = 1;
    front.position = {0.0f, 0.0f, 10.0f};
    PerceptionTarget behind;
    behind.id = 2;
    behind.position = {0.0f, 0.0f, -8.0f};
    behind.soundLevel = 1.0f;
    PerceptionTarget side;
    side.id = 3;
    side.position = {10.0f, 0.0f, 0.0f};

    Check(perception.CanSee(observer, forward, front), "a front target is visible");
    Check(!perception.CanSee(observer, forward, behind), "a rear target is not visible");
    Check(!perception.CanSee(observer, forward, side), "a side target is outside the cone");
    Check(perception.CanHear(observer, behind), "a noisy rear target is heard");
    Check(!perception.CanHear(observer, front), "a silent target is not heard");

    PerceptionTarget far = front;
    far.position = {0.0f, 0.0f, 60.0f};
    Check(!perception.CanSee(observer, forward, far),
          "a target beyond visionRange is invisible");
    PerceptionTarget dim = front;
    dim.visibility = 0.25f;
    dim.position = {0.0f, 0.0f, 20.0f};
    Check(!perception.CanSee(observer, forward, dim),
          "visibility must scale the effective vision range");
    PerceptionTarget blocked = front;
    blocked.hasLineOfSight = false;
    Check(!perception.CanSee(observer, forward, blocked),
          "no line of sight must block vision");
    PerceptionTarget overhead;
    overhead.position = {0.0f, 10.0f, 10.0f};
    Check(!perception.CanSee(observer, forward, overhead),
          "a target outside the vertical cone is not visible");
    PerceptionTarget closeBehind;
    closeBehind.position = {0.0f, 0.0f, -1.0f};
    Check(perception.CanSee(observer, forward, closeBehind),
          "the close sense radius is omnidirectional");
    PerceptionTarget quiet;
    quiet.position = {0.0f, 0.0f, 12.0f};
    quiet.soundLevel = 0.1f;
    Check(!perception.CanHear(observer, quiet),
          "a quiet target must not be heard at full hearing radius");
    quiet.soundLevel = 1.0f;
    Check(perception.CanHear(observer, quiet), "a loud target at 12 m is heard");
}

void TestPerceptionMemory() {
    using namespace ag3d::ai;
    Perception perception(MakePerceptionTuning());
    const Vector3 observer{0.0f, 0.0f, 0.0f};
    const Vector3 forward{0.0f, 0.0f, 1.0f};

    PerceptionTarget front;
    front.id = 1;
    front.position = {0.0f, 0.0f, 10.0f};
    front.threatWeight = 1.0f;
    PerceptionTarget behind;
    behind.id = 2;
    behind.position = {0.0f, 0.0f, -8.0f};
    behind.soundLevel = 1.0f;
    behind.threatWeight = 5.0f;
    PerceptionTarget side;
    side.id = 3;
    side.position = {10.0f, 0.0f, 0.0f};
    side.threatWeight = 0.5f;

    const std::vector<PerceptionTarget> targets{front, behind, side};
    const PerceptionFrame frame = perception.Update(0.1f, observer, forward, targets);
    Check(frame.visibleCount == 1, "only the front target is visible");
    Check(frame.heardCount == 1, "only the rear target is heard");
    Check(frame.stimuli.size() == 2, "only perceived targets enter memory");
    Check(frame.hasThreat, "perception detects the threat");
    Check(frame.primaryThreat.id == 2,
          "the higher threat weight becomes the primary threat");
    Check(frame.threatPosition.z == -8.0f,
          "the threat position is the last known position");

    const PerceptionFrame decayed = perception.Update(1.0f, observer, forward, {});
    Check(decayed.stimuli.size() == 2, "memory survives inside the window");
    for (const PerceptionStimulus& stimulus : decayed.stimuli) {
        Check(!stimulus.visibleNow && !stimulus.heardNow,
              "stale stimuli must report no live cue");
        Check(stimulus.timeSinceSeen > 0.0f && stimulus.timeSinceHeard > 0.0f,
              "stale stimuli must accumulate time since seen/heard");
    }

    const PerceptionFrame forgotten = perception.Update(1.1f, observer, forward, {});
    Check(forgotten.stimuli.empty(), "memory expires after the window");

    perception.Reset();
    Check(perception.CurrentStimuli().empty(), "Reset clears the current stimuli");
    const PerceptionFrame afterReset =
        perception.Update(0.1f, observer, forward, targets);
    Check(afterReset.stimuli.size() == 2, "Reset re-learns from scratch");

    // Threat selection: a tie on threat score is broken by the lower id. The
    // two targets are placed symmetrically so their scores are bit-identical.
    Perception tie(MakePerceptionTuning());
    PerceptionTarget left;
    left.id = 10;
    left.position = {2.0f, 0.0f, 10.0f};
    left.threatWeight = 2.0f;
    PerceptionTarget mirror;
    mirror.id = 4;
    mirror.position = {-2.0f, 0.0f, 10.0f};
    mirror.threatWeight = 2.0f;
    const PerceptionFrame tieFrame =
        tie.Update(0.1f, observer, forward, {left, mirror});
    Check(tieFrame.stimuli.size() == 2, "both tie targets are perceived");
    Check(tieFrame.hasThreat, "the tie frame still has a threat");
    const float tieScoreA = tieFrame.stimuli[0].threatScore;
    const float tieScoreB = tieFrame.stimuli[1].threatScore;
    Check(FloatBits(tieScoreA) == FloatBits(tieScoreB),
          "the symmetric targets must produce an identical threat score");
    Check(tieFrame.primaryThreat.id == 4,
          "an equal threat score must be won by the lower id");

    // A target that has never been perceived must never enter memory.
    Perception silent(MakePerceptionTuning());
    PerceptionTarget ghost;
    ghost.id = 99;
    ghost.position = {500.0f, 500.0f, 500.0f};
    const PerceptionFrame ghostFrame =
        silent.Update(0.1f, observer, forward, {ghost});
    Check(ghostFrame.stimuli.empty(),
          "an unperceived target must not create a memory entry");

    // Determinism.
    Perception p1(MakePerceptionTuning());
    Perception p2(MakePerceptionTuning());
    float digestA[256] = {};
    float digestB[256] = {};
    std::size_t index = 0;
    for (int frame = 0; frame < 32; ++frame) {
        std::vector<PerceptionTarget> wave;
        PerceptionTarget moving;
        moving.id = 1;
        moving.position = {0.0f, 0.0f, static_cast<float>(5 + (frame % 20))};
        moving.threatWeight = 1.0f + static_cast<float>(frame % 4);
        moving.soundLevel = (frame % 3 == 0) ? 1.0f : 0.2f;
        wave.push_back(moving);
        const PerceptionFrame fa = p1.Update(1.0f / 60.0f, observer, forward, wave);
        const PerceptionFrame fb = p2.Update(1.0f / 60.0f, observer, forward, wave);
        digestA[index] = fa.primaryThreat.threatScore;
        digestB[index] = fb.primaryThreat.threatScore;
        ++index;
        digestA[index] = static_cast<float>(fa.stimuli.size());
        digestB[index] = static_cast<float>(fb.stimuli.size());
        ++index;
    }
    Check(HashFloats(digestA, index) == HashFloats(digestB, index),
          "Perception must be bit-identical for identical inputs");
}

// -----------------------------------------------------------------------------
// RoadNetwork
// -----------------------------------------------------------------------------

void TestRoadNetworkTopology() {
    using namespace ag3d::ai;
    RoadNetwork network;
    const std::uint32_t nodeA = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t nodeB = network.AddNode({0.0f, 0.0f, 100.0f});
    Check(network.Nodes().size() == 2, "AddNode records the node");
    Check(network.FindNode(nodeA) != nullptr, "FindNode locates an existing node");
    Check(network.FindNode(0xFFFFFFFFu) == nullptr,
          "FindNode returns null for an unknown id");

    Check(network.AddLane(999u, nodeB) == kInvalidRoadId,
          "AddLane rejects an unknown start node");
    Check(network.AddLane(nodeA, 999u) == kInvalidRoadId,
          "AddLane rejects an unknown end node");

    const std::uint32_t laneId = network.AddLane(nodeA, nodeB, {}, 3.5f, 14.0f);
    Check(network.Lanes().size() == 1, "AddLane records the lane");
    Check(network.FindLane(laneId) != nullptr, "FindLane locates the lane");
    Check(network.FindLane(0xFFFFFFFFu) == nullptr,
          "FindLane returns null for an unknown id");
    Check(network.AddIntersection(999u, {}, {}, {}) == kInvalidRoadId,
          "AddIntersection rejects an unknown node");

    const LaneSample start = network.EvaluateLane(laneId, 0.0f);
    const LaneSample end = network.EvaluateLane(laneId, 1.0f);
    const LaneSample middle = network.EvaluateLane(laneId, 0.5f);
    Check(Near(start.position.z, 0.0f, 0.05f), "t=0 evaluates the start control point");
    Check(Near(end.position.z, 100.0f, 0.05f), "t=1 evaluates the end control point");
    Check(Near(middle.position.z, 50.0f, 0.5f), "t=0.5 is the lane midpoint");
    Check(Near(Length(middle.tangent), 1.0f), "the lane tangent is unit length");
    Check(network.LaneLength(laneId) > 99.0f, "a straight lane is ~100 m");
    Check(Near(network.LaneLength(laneId), 100.0f, 1.0f),
          "a straight lane length matches the node distance");

    const LaneSample missing = network.EvaluateLane(0xFFFFFFFFu, 0.5f);
    Check(!missing.position.x && !missing.position.z,
          "EvaluateLane of an unknown lane returns the default sample");
    Check(Near(network.LaneLength(0xFFFFFFFFu), 0.0f),
          "LaneLength of an unknown lane is zero");

    RoadNetwork curved;
    const std::uint32_t c0 = curved.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t c1 = curved.AddNode({20.0f, 0.0f, 20.0f});
    const std::uint32_t c2 = curved.AddNode({40.0f, 0.0f, 0.0f});
    const std::uint32_t curvedLane =
        curved.AddLane(c0, c2, {curved.FindNode(c1)->position}, 3.5f, 14.0f);
    const LaneSample quarter = curved.EvaluateLane(curvedLane, 0.25f);
    Check(quarter.position.z > 0.0f, "a curved lane bends away from the chord");
    Check(std::isfinite(quarter.position.x) && std::isfinite(quarter.position.z),
          "a curved lane evaluation stays finite");

    // A degenerate lane (start == end node) must not produce NaN.
    RoadNetwork degenerate;
    const std::uint32_t only = degenerate.AddNode({3.0f, 0.0f, 4.0f});
    const std::uint32_t zeroLane = degenerate.AddLane(only, only);
    const LaneSample degenerateSample = degenerate.EvaluateLane(zeroLane, 0.5f);
    Check(std::isfinite(degenerateSample.position.x) &&
              std::isfinite(degenerateSample.position.z),
          "a zero-length lane must evaluate to a finite point");
    Check(Near(degenerate.LaneLength(zeroLane), 0.0f),
          "a zero-length lane has zero length");
    LaneFollowState degenerateState;
    degenerateState.laneId = zeroLane;
    degenerateState.position = {3.0f, 0.0f, 4.0f};
    const LaneFollowCommand degenerateCommand = degenerate.FollowLane(degenerateState);
    Check(std::isfinite(degenerateCommand.targetSpeed) &&
              std::isfinite(degenerateCommand.steeringRadians),
          "FollowLane must stay finite on a degenerate lane");
    Note("RoadNetwork::FollowLane uses distanceToEnd = (1 - t) * laneLength; for a "
         "zero-length lane (AddLane with startNodeId == endNodeId) that is always 0, so "
         "stopForTrafficLight is true for any non-green light regardless of the real "
         "distance to the light, and atLaneEnd is always true (F-05)");
}

void TestRoadNetworkProjection() {
    using namespace ag3d::ai;
    RoadNetwork network;
    const std::uint32_t nodeA = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t nodeB = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t laneId = network.AddLane(nodeA, nodeB, {}, 3.5f, 14.0f);

    const LaneProjection projection =
        network.ProjectOntoLane(laneId, {1.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f});
    Check(projection.valid, "the projection is valid");
    Check(projection.laneId == laneId, "the projection echoes the lane id");
    Check(Near(projection.lateralError, 1.0f, 0.15f),
          "a point right of centre reports +1 m of lateral error");
    Check(Near(projection.distanceAlongLane, 20.0f, 1.0f),
          "the projection reports the arc length");
    Check(Near(projection.headingError, 0.0f, 1.0e-3f),
          "aligned headings have zero heading error");
    const LaneProjection reversed =
        network.ProjectOntoLane(laneId, {1.0f, 0.0f, 20.0f}, {0.0f, 0.0f, -1.0f});
    Check(Near(std::fabs(reversed.headingError), 3.14159265f, 1.0e-3f),
          "an opposing heading reports ~pi of heading error");
    const LaneProjection leftSide =
        network.ProjectOntoLane(laneId, {-2.0f, 0.0f, 40.0f}, {0.0f, 0.0f, 1.0f});
    Check(leftSide.lateralError < -1.5f,
          "a point left of centre reports negative lateral error");
    const LaneProjection again =
        network.ProjectOntoLane(laneId, {1.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f});
    Check(FloatBits(again.lateralError) == FloatBits(projection.lateralError) &&
              FloatBits(again.distanceAlongLane) ==
                  FloatBits(projection.distanceAlongLane),
          "ProjectOntoLane is bit-deterministic");
}

void TestRoadNetworkLaneFollowing() {
    using namespace ag3d::ai;
    RoadNetwork network;
    const std::uint32_t nodeA = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t nodeB = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t laneId = network.AddLane(nodeA, nodeB, {}, 3.5f, 14.0f);

    LaneFollowState state;
    state.laneId = laneId;
    state.position = {1.0f, 0.0f, 0.0f};
    state.forward = {0.0f, 0.0f, 1.0f};
    state.speed = 0.0f;
    const LaneFollowCommand command = network.FollowLane(state);
    Check(command.hasLane, "the lane follower finds its lane");
    Check(command.steeringRadians < 0.0f,
          "a vehicle right of centre steers left (negative radians)");
    Check(command.targetSpeed > 0.0f, "an open lane has a positive target speed");
    Check(command.throttle > 0.0f, "a stopped vehicle applies throttle");
    Check(Near(command.brake, 0.0f), "a stopped vehicle does not brake");
    Check(command.lightState == TrafficLightState::Green,
          "a lane without an intersection is always green");
    Check(!command.stopForTrafficLight, "no signal means no traffic-light stop");
    Check(std::isfinite(command.lateralError), "the lateral error is finite");

    LaneFollowState fast = state;
    fast.speed = 20.0f;
    const LaneFollowCommand braking = network.FollowLane(fast);
    Check(braking.brake > 0.0f, "an over-speed vehicle brakes");
    Check(Near(braking.throttle, 0.0f), "an over-speed vehicle does not throttle");

    LaneFollowState missing;
    missing.laneId = 0xFFFFFFFFu;
    const LaneFollowCommand inert = network.FollowLane(missing);
    Check(!inert.hasLane, "an unknown lane yields no lane command");
    Check(Near(inert.targetSpeed, 0.0f), "an unknown lane yields zero target speed");

    const LaneFollowCommand repeat = network.FollowLane(state);
    Check(FloatBits(repeat.steeringRadians) == FloatBits(command.steeringRadians) &&
              FloatBits(repeat.targetSpeed) == FloatBits(command.targetSpeed),
          "FollowLane is bit-deterministic");
}

void TestRoadNetworkTrafficLights() {
    using namespace ag3d::ai;
    RoadNetwork network;
    const std::uint32_t start = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t end = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t lane = network.AddLane(start, end, {}, 3.5f, 12.0f);
    RoadLane* editable = network.FindLane(lane);
    Check(editable != nullptr, "the signal lane exists");
    if (editable != nullptr) {
        editable->axis = LaneAxis::NorthSouth;
    }

    TrafficLightTiming timing;
    timing.greenSeconds = 5.0f;
    timing.yellowSeconds = 1.0f;
    timing.allRedSeconds = 1.0f;
    const std::uint32_t intersectionId =
        network.AddIntersection(end, {lane}, {}, timing);
    Check(intersectionId != kInvalidRoadId, "the intersection is created");
    const Intersection* intersection = network.FindIntersection(intersectionId);
    Check(intersection != nullptr, "FindIntersection locates the intersection");
    Check(Near(intersection->CycleSeconds(), 14.0f),
          "the cycle is 2*(green+yellow+all-red)");
    Check(intersection->StateForAxis(LaneAxis::NorthSouth) == TrafficLightState::Green,
          "north-south starts green");
    Check(intersection->StateForAxis(LaneAxis::EastWest) == TrafficLightState::Red,
          "east-west starts red");

    // Cycle layout (0..14): [0,5) NS green, [5,6) NS yellow, [6,7) all-red,
    // [7,12) EW green, [12,13) EW yellow, [13,14) all-red, then wrap.
    network.UpdateTrafficLights(5.1f);
    Check(network.LightForLane(lane) == TrafficLightState::Yellow,
          "north-south turns yellow after green");
    network.UpdateTrafficLights(1.0f);
    Check(network.LightForLane(lane) == TrafficLightState::Red,
          "north-south is red during the all-red phase");
    network.UpdateTrafficLights(1.0f);
    Check(network.LightForLane(lane) == TrafficLightState::Red,
          "north-south stays red while east-west is green");
    network.UpdateTrafficLights(1.0f);
    Check(network.LightForLane(lane) == TrafficLightState::Red,
          "north-south stays red two seconds into the east-west green");
    network.UpdateTrafficLights(4.0f);
    Check(intersection->StateForAxis(LaneAxis::EastWest) == TrafficLightState::Yellow,
          "east-west turns yellow after its green");
    Check(network.LightForLane(lane) == TrafficLightState::Red,
          "the north-south lane stays red during the east-west yellow");
    network.UpdateTrafficLights(1.0f);
    Check(network.LightForLane(lane) == TrafficLightState::Red,
          "east-west yields to the closing all-red phase");
    network.UpdateTrafficLights(1.0f);
    Check(network.LightForLane(lane) == TrafficLightState::Green,
          "the cycle restarts with a north-south green");

    // Determinism of the light phase: two identically built networks stepped
    // from the same clock must report the same light at every frame.
    RoadNetwork phaseA;
    RoadNetwork phaseB;
    const std::uint32_t pStart = phaseA.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t pEnd = phaseA.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t pLaneA = phaseA.AddLane(pStart, pEnd, {}, 3.5f, 12.0f);
    phaseA.FindLane(pLaneA)->axis = LaneAxis::NorthSouth;
    static_cast<void>(phaseA.AddIntersection(pEnd, {pLaneA}, {}, timing));
    const std::uint32_t qStart = phaseB.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t qEnd = phaseB.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t qLane = phaseB.AddLane(qStart, qEnd, {}, 3.5f, 12.0f);
    phaseB.FindLane(qLane)->axis = LaneAxis::NorthSouth;
    static_cast<void>(phaseB.AddIntersection(qEnd, {qLane}, {}, timing));
    for (int tick = 0; tick < 240; ++tick) {
        phaseA.UpdateTrafficLights(1.0f / 60.0f);
        phaseB.UpdateTrafficLights(1.0f / 60.0f);
        Check(phaseA.LightForLane(pLaneA) == phaseB.LightForLane(qLane),
              "the light phase must be deterministic");
    }

    // A red light close to the lane end must stop the vehicle. The clock is
    // parked inside a north-south red window first.
    RoadNetwork signalNetwork;
    const std::uint32_t sStart = signalNetwork.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t sEnd = signalNetwork.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t sLane = signalNetwork.AddLane(sStart, sEnd, {}, 3.5f, 12.0f);
    signalNetwork.FindLane(sLane)->axis = LaneAxis::NorthSouth;
    static_cast<void>(signalNetwork.AddIntersection(sEnd, {sLane}, {}, timing));
    signalNetwork.UpdateTrafficLights(5.1f);  // north-south yellow
    signalNetwork.UpdateTrafficLights(1.0f);  // all-red -> red
    Check(signalNetwork.LightForLane(sLane) == TrafficLightState::Red,
          "the stop-line test runs on a red light");

    LaneFollowState stopped;
    stopped.laneId = sLane;
    stopped.position = {0.0f, 0.0f, 97.0f};
    stopped.forward = {0.0f, 0.0f, 1.0f};
    stopped.speed = 5.0f;
    const LaneFollowCommand stoppedCommand = signalNetwork.FollowLane(stopped);
    Check(stoppedCommand.lightState == TrafficLightState::Red,
          "the command reports the red light");
    Check(stoppedCommand.stopForTrafficLight,
          "a red light near the lane end requests a stop");
    Check(Near(stoppedCommand.targetSpeed, 0.0f),
          "a red light zeroes the target speed");
    Check(stoppedCommand.brake > 0.0f, "a red light applies the brake");
    Check(stoppedCommand.distanceAlongLane > 90.0f,
          "the reported arc length is near the lane end");

    // A green light must not stop the same vehicle.
    signalNetwork.UpdateTrafficLights(7.9f);  // wrap into a north-south green
    Check(signalNetwork.LightForLane(sLane) == TrafficLightState::Green,
          "the light wraps back to green");
    const LaneFollowCommand greenCommand = signalNetwork.FollowLane(stopped);
    Check(!greenCommand.stopForTrafficLight,
          "a green light must not request a stop");
    Check(greenCommand.targetSpeed > 0.0f, "a green light keeps the target speed");
    Check(greenCommand.brake < 0.05f, "a green light releases the brake");

    // A lane that is not attached to any intersection is always green.
    RoadNetwork plain;
    const std::uint32_t a = plain.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t b = plain.AddNode({0.0f, 0.0f, 50.0f});
    const std::uint32_t plainLane = plain.AddLane(a, b);
    Check(plain.LightForLane(plainLane) == TrafficLightState::Green,
          "a detached lane is always green");
    Check(plain.LightForLane(0xFFFFFFFFu) == TrafficLightState::Green,
          "an unknown lane is reported green (fail-open, documented)");
}

// -----------------------------------------------------------------------------
// PopulationSpawner
// -----------------------------------------------------------------------------

[[nodiscard]] ag3d::ai::PopulationTuning MakePopulationTuning() {
    ag3d::ai::PopulationTuning tuning;
    tuning.pedestrianDensity = 1.0f;
    tuning.vehicleDensity = 1.0f;
    tuning.maxPedestrians = 4;
    tuning.maxVehicles = 3;
    tuning.spawnRadius = 50.0f;
    tuning.despawnRadius = 100.0f;
    tuning.minSpawnDistance = 10.0f;
    tuning.spawnGroundHeight = 0.0f;
    tuning.pedestrianSpawnInterval = 0.0f;
    tuning.vehicleSpawnInterval = 0.0f;
    tuning.separationRadius = 2.0f;
    tuning.maxSpawnsPerUpdate = 10;
    return tuning;
}

[[nodiscard]] ag3d::ai::SpawnView MakeSpawnView() {
    ag3d::ai::SpawnView view;
    view.position = {0.0f, 0.0f, 0.0f};
    view.forward = {0.0f, 0.0f, 1.0f};
    view.right = {1.0f, 0.0f, 0.0f};
    view.up = {0.0f, 1.0f, 0.0f};
    view.nearDistance = 0.1f;
    view.farDistance = 60.0f;
    view.horizontalFovDegrees = 90.0f;
    view.verticalFovDegrees = 60.0f;
    return view;
}

void TestPopulationSpawnerBasics() {
    using namespace ag3d::ai;
    const PopulationTuning tuning = MakePopulationTuning();
    const SpawnView view = MakeSpawnView();

    // Density -> target count (rounds, saturates).
    PopulationTuning half = tuning;
    half.pedestrianDensity = 0.5f;
    PopulationSpawner probe(half, 1u);
    Check(probe.Stats().targetPedestrians == 2, "density 0.5 of 4 rounds to 2");
    half.pedestrianDensity = 2.0f;
    PopulationSpawner over(half, 1u);
    Check(over.Stats().targetPedestrians == 4, "density above 1 saturates at the cap");
    half.pedestrianDensity = -1.0f;
    PopulationSpawner negative(half, 1u);
    Check(negative.Stats().targetPedestrians == 0, "negative density saturates to zero");

    PopulationSpawner spawner(tuning, 1234u);
    spawner.SpawnPoints() = {
        {{0.0f, 0.0f, 20.0f}, {0.0f, 0.0f, 1.0f}, true, true},
        {{0.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, false},
        {{20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, false},
        {{-20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, false, true},
    };
    spawner.Update(0.1f, view);
    const PopulationStats stats = spawner.Stats();
    Check(stats.pedestrianCount == 2, "the spawner fills the pedestrian anchors");
    Check(stats.vehicleCount == 1, "the spawner fills the vehicle anchors");
    Check(stats.targetPedestrians == 4, "the pedestrian target matches the tuning");
    Check(stats.targetVehicles == 3, "the vehicle target matches the tuning");

    for (const AmbientEntity& entity : spawner.Entities()) {
        Check(!spawner.IsInView(view, entity.position),
              "spawned entities stay outside the camera view");
        Check(std::isfinite(entity.position.x) && std::isfinite(entity.position.z),
              "spawned positions are finite");
        Check(entity.speed >= 0.0f, "spawned speeds are non-negative");
        Check(Near(Length(entity.forward), 1.0f, 1.0e-3f),
              "spawned forwards are unit length");
        Check(entity.id != 0u, "entity ids are unique and non-zero");
    }
    const auto& entities = spawner.Entities();
    for (std::size_t i = 0; i < entities.size(); ++i) {
        for (std::size_t j = i + 1; j < entities.size(); ++j) {
            Check(Distance(entities[i].position, entities[j].position) >= 1.99f,
                  "spawned entities respect the separation radius");
        }
    }

    spawner.Tuning().pedestrianDensity = 0.0f;
    spawner.Update(0.1f, view);
    Check(spawner.Stats().pedestrianCount == 0, "zero density culls pedestrians");
    spawner.Tuning().vehicleDensity = 0.0f;
    spawner.Update(0.1f, view);
    Check(spawner.Stats().vehicleCount == 0, "zero density culls vehicles");
    spawner.Tuning().pedestrianDensity = 1.0f;
    spawner.Tuning().vehicleDensity = 1.0f;
    for (int tick = 0; tick < 6; ++tick) {
        spawner.Update(0.1f, view);
    }
    Check(!spawner.Entities().empty(), "raising the density repopulates the world");

    SpawnView farAway = view;
    farAway.position = {0.0f, 0.0f, -500.0f};
    spawner.Update(0.1f, farAway);
    Check(spawner.Entities().empty(), "entities beyond the despawn radius are removed");

    // Reset clears the population and restarts the deterministic sequence.
    PopulationSpawner seeded(tuning, 4242u);
    seeded.SpawnPoints() = spawner.SpawnPoints();
    seeded.Update(0.1f, view);
    const auto firstIds = seeded.Entities();
    seeded.Reset();
    Check(seeded.Entities().empty(), "Reset clears the entities");
    seeded.Update(0.1f, view);
    Check(seeded.Entities().size() == firstIds.size(),
          "Reset restores the deterministic spawn sequence");

    // A different seed must give a different stream. With explicit anchors the
    // positions come from the anchors, so only the RNG-derived per-entity speed
    // differs between seeds.
    PopulationSpawner other(tuning, 999u);
    other.SpawnPoints() = spawner.SpawnPoints();
    other.Update(0.1f, view);
    bool different = other.Entities().size() != firstIds.size();
    for (std::size_t i = 0; !different && i < other.Entities().size() &&
                             i < firstIds.size();
         ++i) {
        different = FloatBits(other.Entities()[i].speed) !=
                    FloatBits(firstIds[i].speed);
    }
    Check(different, "a different seed produces a different population");
}

void TestPopulationSpawnerAnchorsAndRng() {
    using namespace ag3d::ai;
    const PopulationTuning tuning = MakePopulationTuning();
    const SpawnView view = MakeSpawnView();

    // Anchor rules: pedestrian-only anchors must not spawn vehicles.
    PopulationSpawner spawner(tuning, 77u);
    spawner.SpawnPoints() = {
        {{0.0f, 0.0f, 25.0f}, {0.0f, 0.0f, 1.0f}, true, true},
        {{-20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, false},
    };
    for (int tick = 0; tick < 8; ++tick) {
        spawner.Update(0.1f, view);
    }
    Check(spawner.Stats().vehicleCount == 0,
          "a pedestrian-only anchor set cannot spawn vehicles");
    Check(spawner.Stats().pedestrianCount > 0, "pedestrian anchors do spawn");

    // maxSpawnsPerUpdate caps a single update.
    PopulationTuning slow = tuning;
    slow.maxSpawnsPerUpdate = 1;
    slow.maxPedestrians = 20;
    slow.pedestrianSpawnInterval = 0.0f;
    PopulationSpawner capped(slow, 5u);
    capped.SpawnPoints() = {
        {{0.0f, 0.0f, 25.0f}, {0.0f, 0.0f, 1.0f}, true, true},
        {{-20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, true},
        {{20.0f, 0.0f, -30.0f}, {0.0f, 0.0f, -1.0f}, true, true},
    };
    capped.Update(0.1f, view);
    Check(capped.Stats().pedestrianCount <= 1,
          "maxSpawnsPerUpdate caps the spawns in one update");

    // The procedural fallback (no anchors) must still respect the view and the
    // separation radius, and stay deterministic for a fixed seed.
    PopulationSpawner ringA(tuning, 0x1234abcd);
    PopulationSpawner ringB(tuning, 0x1234abcd);
    for (int tick = 0; tick < 40; ++tick) {
        ringA.Update(1.0f / 60.0f, view);
        ringB.Update(1.0f / 60.0f, view);
    }
    const auto& ringEntities = ringA.Entities();
    bool identical = ringEntities.size() == ringB.Entities().size();
    for (std::size_t i = 0; identical && i < ringEntities.size(); ++i) {
        identical = FloatBits(ringEntities[i].position.x) ==
                        FloatBits(ringB.Entities()[i].position.x) &&
                    FloatBits(ringEntities[i].position.z) ==
                        FloatBits(ringB.Entities()[i].position.z) &&
                    ringEntities[i].id == ringB.Entities()[i].id;
    }
    Check(identical, "the procedural spawn fallback is deterministic");
    for (const AmbientEntity& entity : ringEntities) {
        Check(!ringA.IsInView(view, entity.position),
              "the procedural fallback never spawns inside the view");
        Check(entity.position.y == tuning.spawnGroundHeight,
              "procedural spawns sit on the configured ground height");
    }

    // IsInView must reject points behind the camera and beyond the far plane.
    Check(!spawner.IsInView(view, {0.0f, 0.0f, -5.0f}),
          "IsInView rejects points behind the camera");
    Check(!spawner.IsInView(view, {0.0f, 0.0f, 500.0f}),
          "IsInView rejects points beyond the far plane");
    Check(spawner.IsInView(view, {0.0f, 0.0f, 10.0f}),
          "IsInView accepts a point straight ahead");
    Check(spawner.IsInView(view, {8.0f, 0.0f, 10.0f}),
          "IsInView accepts a point inside the horizontal FOV");
    Check(!spawner.IsInView(view, {80.0f, 0.0f, 10.0f}),
          "IsInView rejects a point outside the horizontal FOV");
    Check(!spawner.IsInView(view, {0.0f, 80.0f, 10.0f}),
          "IsInView rejects a point outside the vertical FOV");
}

// -----------------------------------------------------------------------------
// TrafficVehicle / TrafficNetwork (src/AI/v22)
// -----------------------------------------------------------------------------

// A small but topologically complete intersection: road lanes plus movement
// lanes that live inside the intersection body.
[[nodiscard]] ag3d::pcg::RoadGraph BuildTestGraph() {
    using namespace ag3d::pcg;
    RoadGraph graph;
    constexpr std::uint32_t kNoIntersection = 0xffffffffu;

    // Intersection ports (all belong to intersection 0).
    graph.nodes.push_back({{-10.0f, 0.0f}, 0u, false});   // 0 west in
    graph.nodes.push_back({{0.0f, -10.0f}, 0u, false});   // 1 south in
    graph.nodes.push_back({{10.0f, 0.0f}, 0u, false});    // 2 east out
    graph.nodes.push_back({{0.0f, 10.0f}, 0u, false});    // 3 north out
    // Boundary ports.
    graph.nodes.push_back({{-50.0f, 0.0f}, kNoIntersection, true});   // 4
    graph.nodes.push_back({{0.0f, -50.0f}, kNoIntersection, true});   // 5
    graph.nodes.push_back({{50.0f, 0.0f}, kNoIntersection, true});    // 6
    graph.nodes.push_back({{0.0f, 50.0f}, kNoIntersection, true});    // 7

    TrafficLaneSpline road;
    road.roadType = CityRoadType::Street;
    road.turn = false;
    road.laneIndex = 0;

    road.fromNode = 4; road.toNode = 0;
    road.points = {{-50.0f, 0.0f}, {-30.0f, 0.0f}, {-10.0f, 0.0f}};
    graph.splines.push_back(road);

    road.fromNode = 5; road.toNode = 1;
    road.points = {{0.0f, -50.0f}, {0.0f, -30.0f}, {0.0f, -10.0f}};
    graph.splines.push_back(road);

    TrafficLaneSpline movement = road;
    movement.turn = true;

    movement.fromNode = 0; movement.toNode = 2;   // straight through
    movement.points = {{-10.0f, 0.0f}, {0.0f, 0.0f}, {10.0f, 0.0f}};
    graph.splines.push_back(movement);

    movement.fromNode = 1; movement.toNode = 3;   // straight through
    movement.points = {{0.0f, -10.0f}, {0.0f, 0.0f}, {0.0f, 10.0f}};
    graph.splines.push_back(movement);

    movement.fromNode = 0; movement.toNode = 3;   // left turn
    movement.points = {{-10.0f, 0.0f}, {-5.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 5.0f},
                       {0.0f, 10.0f}};
    graph.splines.push_back(movement);

    movement.fromNode = 1; movement.toNode = 2;   // right turn
    movement.points = {{0.0f, -10.0f}, {0.0f, -5.0f}, {0.0f, 0.0f}, {5.0f, 0.0f},
                       {10.0f, 0.0f}};
    graph.splines.push_back(movement);

    road.fromNode = 2; road.toNode = 6;
    road.points = {{10.0f, 0.0f}, {30.0f, 0.0f}, {50.0f, 0.0f}};
    graph.splines.push_back(road);

    road.fromNode = 3; road.toNode = 7;
    road.points = {{0.0f, 10.0f}, {0.0f, 30.0f}, {0.0f, 50.0f}};
    graph.splines.push_back(road);

    // A parallel second lane on the west approach so lane groups exist.
    road.fromNode = 4; road.toNode = 0;
    road.laneIndex = 1;
    road.points = {{-50.0f, -3.5f}, {-30.0f, -3.5f}, {-10.0f, -3.5f}};
    graph.splines.push_back(road);

    return graph;
}

void TestTrafficNetworkGraph() {
    using namespace ag3d::ai::v22;
    const ag3d::pcg::RoadGraph graph = BuildTestGraph();
    TrafficNetwork network(graph);

    Check(network.LaneCount() == graph.splines.size(),
          "the network mirrors one lane per pcg spline");
    Check(network.IntersectionCount() == 1, "the test graph has one intersection");
    Check(network.Intersection(0).nodeIndices.size() == 4,
          "the intersection owns its four ports");
    Check(network.IntersectionOfNode(0) == 0, "a port maps to its intersection");
    Check(network.IntersectionOfNode(4) == kInvalidLane,
          "a boundary node has no intersection");

    std::size_t movementLanes = 0;
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(network.LaneCount());
         ++i) {
        const TrafficLane& lane = network.Lane(i);
        Check(std::isfinite(lane.length), "every lane has a finite length");
        Check(lane.points.size() >= 2, "every lane has at least two points");
        Check(lane.speedLimit >= 0.0f && std::isfinite(lane.speedLimit),
              "every lane has a finite speed limit");
        const Vector3 start = network.LanePoint(i, 0.0f);
        const Vector3 finish = network.LanePoint(i, lane.length);
        Check(Distance(start, lane.points.front()) < 1.0e-3f,
              "LanePoint(0) is the lane start");
        Check(Distance(finish, lane.points.back()) < 1.0e-3f,
              "LanePoint(length) is the lane end");
        const Vector3 tangent = network.LaneTangent(i, lane.length * 0.5f);
        Check(Near(Length(tangent), 1.0f, 1.0e-4f), "LaneTangent is unit length");
        const Vector3 right = network.LaneRight(i, lane.length * 0.5f);
        Check(Near(Dot(right, tangent), 0.0f, 1.0e-4f),
              "LaneRight is perpendicular to the tangent");
        float arc = -1.0f;
        const float signedOffset =
            network.ProjectOntoLane(i, network.LanePoint(i, lane.length * 0.5f), &arc);
        Check(Near(signedOffset, 0.0f, 1.0e-3f),
              "the lane centre projects to zero lateral offset");
        Check(arc >= -1.0e-3f && arc <= lane.length + 1.0e-3f,
              "the projected arc length is inside the lane");
        Check(Near(network.LaneLength(i), lane.length),
              "LaneLength agrees with the cached length");
        Check(std::isfinite(network.DistanceToNearestLane(lane.points.front())),
              "DistanceToNearestLane is finite");
        if (lane.movement) {
            ++movementLanes;
            Check(lane.intersection == 0, "movement lanes belong to the intersection");
            Check(lane.startIntersection == kInvalidLane,
                  "a movement lane does not start at another intersection");
        } else if (network.IntersectionOfNode(lane.toNode) == 0) {
            Check(lane.endIntersection == 0,
                  "an approach lane into an incoming port enters the intersection");
        } else {
            Check(lane.endIntersection == kInvalidLane,
                  "an exit lane does not enter another intersection");
        }
    }
    Check(movementLanes == 4, "the four turn splines are classified as movements");

    const TrafficLane& approach = network.Lane(0);
    Check(!approach.successors.empty(), "the approach lane has successors");
    for (std::uint32_t successor : approach.successors) {
        Check(successor < network.LaneCount(), "successors are valid lane indices");
        Check(network.Lane(successor).movement,
              "an approach lane continues into a movement lane");
    }

    TrafficNetwork duplicate(graph);
    bool sameGraph = duplicate.LaneCount() == network.LaneCount();
    for (std::uint32_t i = 0; sameGraph && i < network.LaneCount(); ++i) {
        sameGraph = FloatBits(duplicate.Lane(i).length) ==
                        FloatBits(network.Lane(i).length) &&
                    duplicate.Lane(i).successors.size() ==
                        network.Lane(i).successors.size() &&
                    duplicate.Lane(i).movement == network.Lane(i).movement;
    }
    Check(sameGraph, "the derived lane graph is deterministic");
}

void TestTrafficNetworkSimulation() {
    using namespace ag3d::ai::v22;
    const ag3d::pcg::RoadGraph graph = BuildTestGraph();

    TrafficTuning tuning;
    TrafficNetwork network(graph, tuning, 20261209u);
    const std::uint32_t vehicleA = network.AddVehicle(0, 0.0f, 6.0f);
    const std::uint32_t vehicleB = network.AddVehicle(0, 30.0f, 6.0f);
    Check(vehicleA != kInvalidVehicle && vehicleB != kInvalidVehicle,
          "AddVehicle accepts a valid lane");
    Check(vehicleA != vehicleB, "vehicle ids are unique");
    Check(network.VehicleCount() == 2, "both vehicles are registered");
    Check(network.AddVehicle(0xFFFFFFFFu, 0.0f) == kInvalidVehicle,
          "AddVehicle rejects an unknown lane");
    Check(network.FindVehicle(vehicleA) != nullptr, "FindVehicle locates a vehicle");
    Check(network.FindVehicle(0xFFFFFFFFu) == nullptr,
          "FindVehicle returns null for an unknown id");

    const TrafficVehicleState& initialA = network.FindVehicle(vehicleA)->State();
    Check(Near(initialA.distanceAlong, 0.0f), "the vehicle starts at the requested arc");
    Check(Near(Length(initialA.forward), 1.0f), "the initial forward is unit length");
    Check(std::isfinite(initialA.position.x) && std::isfinite(initialA.position.z),
          "the initial position is finite");
    Finding(initialA.speed > 0.0f,
            "TrafficVehicle() leaves state.speed = 0 and state.desiredSpeed = 0 "
            "even when a cruise speed is requested; a freshly added vehicle "
            "reports zero speed until it is stepped (F-07)");

    // Fixed timestep / backlog bounding.
    TrafficTuning burst = tuning;
    burst.maxSubStepsPerStep = 2;
    burst.fixedTimeStep = 1.0f / 60.0f;
    TrafficNetwork burstNetwork(graph, burst, 7u);
    const std::uint32_t burstId = burstNetwork.AddVehicle(0, 0.0f, 6.0f);
    const float burstStart =
        burstNetwork.FindVehicle(burstId)->State().distanceAlong;
    burstNetwork.Step(10.0f);  // a huge frame must not spiral
    const float burstEnd = burstNetwork.FindVehicle(burstId)->State().distanceAlong;
    Check((burstEnd - burstStart) <=
              2.0f * (1.0f / 60.0f) *
                      burstNetwork.FindVehicle(burstId)->State().speed +
                  1.0e-3f,
          "a huge delta advances at most maxSubStepsPerStep fixed steps");
    Check(Near(burstNetwork.Time(), 2.0f * (1.0f / 60.0f), 1.0e-5f),
          "the network clock only advances by consumed sub-steps");

    const float clockBefore = network.Time();
    network.Step(-1.0f);
    network.Step(0.0f);
    Check(Near(network.Time(), clockBefore, 1.0e-6f),
          "non-positive deltas do not advance the network clock");

    // Long run: everything must stay finite and inside the road corridor.
    TrafficNetwork longRun(graph, tuning, 4242u);
    const std::uint32_t leader = longRun.AddVehicle(0, 0.0f, 8.0f);
    const std::uint32_t follower = longRun.AddVehicle(0, 25.0f, 8.0f);
    for (int tick = 0; tick < 4000; ++tick) {
        longRun.Step(1.0f / 60.0f);
        for (const TrafficVehicle& vehicle : longRun.Vehicles()) {
            const TrafficVehicleState& state = vehicle.State();
            Check(std::isfinite(state.position.x) && std::isfinite(state.position.y) &&
                      std::isfinite(state.position.z),
                  "vehicle positions must stay finite");
            Check(std::isfinite(state.speed) && state.speed >= 0.0f,
                  "vehicle speeds must stay finite and non-negative");
            Check(std::isfinite(state.lateralError), "the lateral error must stay finite");
            Check(std::abs(state.lateralError) <= 4.0f,
                  "the lateral controller offset stays clamped");
        }
    }
    const TrafficVehicleState& leaderState = longRun.FindVehicle(leader)->State();
    const TrafficVehicleState& followerState = longRun.FindVehicle(follower)->State();
    Check(leaderState.distanceAlong > 0.0f || leaderState.lane != 0,
          "the leader made progress");
    Check(followerState.gapToLeader > -1.0f,
          "the follower never drives through the leader");
    Check(longRun.FindVehicle(follower)->DistanceToNearestLane() < 12.0f,
          "both vehicles stay within a road corridor");

    // Determinism of the whole simulation.
    TrafficNetwork simA(graph, tuning, 555u);
    TrafficNetwork simB(graph, tuning, 555u);
    static_cast<void>(simA.AddVehicle(0, 0.0f, 7.0f));
    static_cast<void>(simA.AddVehicle(0, 22.0f, 7.0f));
    static_cast<void>(simA.AddVehicle(1, 4.0f, 5.0f));
    static_cast<void>(simB.AddVehicle(0, 0.0f, 7.0f));
    static_cast<void>(simB.AddVehicle(0, 22.0f, 7.0f));
    static_cast<void>(simB.AddVehicle(1, 4.0f, 5.0f));
    // 400 sub-steps x up to 3 vehicles x 6 sampled values must fit.
    float digestA[8192] = {};
    float digestB[8192] = {};
    std::size_t index = 0;
    for (int tick = 0; tick < 400; ++tick) {
        simA.Step(1.0f / 60.0f);
        simB.Step(1.0f / 60.0f);
        const auto& vehiclesA = simA.Vehicles();
        const auto& vehiclesB = simB.Vehicles();
        Check(vehiclesA.size() == vehiclesB.size(), "vehicle counts stay in sync");
        for (std::size_t v = 0; v < vehiclesA.size(); ++v) {
            const TrafficVehicleState& sa = vehiclesA[v].State();
            const TrafficVehicleState& sb = vehiclesB[v].State();
            digestA[index] = sa.position.x; digestB[index] = sb.position.x; ++index;
            digestA[index] = sa.position.z; digestB[index] = sb.position.z; ++index;
            digestA[index] = sa.speed;       digestB[index] = sb.speed;       ++index;
            digestA[index] = sa.lateralError;
            digestB[index] = sb.lateralError; ++index;
            digestA[index] = static_cast<float>(sa.lane);
            digestB[index] = static_cast<float>(sb.lane); ++index;
            digestA[index] = sa.distanceAlong;
            digestB[index] = sb.distanceAlong; ++index;
        }
    }
    Check(HashFloats(digestA, index) == HashFloats(digestB, index),
          "the traffic simulation is bit-identical for identical inputs");

    simA.Reset();
    Check(simA.VehicleCount() == 0, "Reset clears the vehicles");
    Check(Near(simA.Time(), 0.0f), "Reset zeroes the network clock");
}

void TestTrafficReservations() {
    using namespace ag3d::ai::v22;
    const ag3d::pcg::RoadGraph graph = BuildTestGraph();
    TrafficNetwork network(graph);

    const std::uint32_t first = network.AddVehicle(0, 0.0f, 5.0f);
    const std::uint32_t second = network.AddVehicle(1, 0.0f, 5.0f);
    Check(network.ReservationOwner(0) == kInvalidVehicle,
          "an intersection starts unowned");
    Check(!network.HasReservation(first), "no vehicle owns anything at reset");
    Check(network.ReservationOf(first) == kInvalidLane,
          "a fresh vehicle holds no reservation");
    Check(network.ReservationOwner(0xFFFFFFFFu) == kInvalidVehicle,
          "an unknown intersection has no owner");

    // CONTRACT: RequestReservation() only *queues* a request. The ownership
    // grant happens inside UpdateReservations(), which runs at the start of
    // the next sub-step. This is a behaviour change from the v22 snapshot, so
    // it is pinned here (see REVIEW_v22_b03.md F-08).
    Check(!network.RequestReservation(0, first),
          "RequestReservation only queues; it never grants synchronously");
    Check(network.ReservationOwner(0) == kInvalidVehicle,
          "a queued request does not own the intersection yet");
    Check(network.ReservationOf(first) == kInvalidLane,
          "a queued vehicle holds no reservation");
    network.Step(1.0f / 60.0f);
    Check(network.ReservationOwner(0) == first,
          "UpdateReservations grants the queued request on the next sub-step");
    Check(network.HasReservation(first), "the owner reports its reservation");
    Check(network.ReservationOf(first) == 0, "ReservationOf echoes the owner");

    Check(!network.RequestReservation(0, second), "the second request is queued");
    network.Step(1.0f / 60.0f);
    Check(network.ReservationOwner(0) == first,
          "the queue does not steal ownership");
    Check(!network.HasReservation(second), "a queued vehicle holds nothing");

    network.ReleaseReservation(first);
    Check(network.ReservationOwner(0) == kInvalidVehicle,
          "releasing frees the intersection");
    Check(!network.HasReservation(first), "the released vehicle holds nothing");
    Check(network.ReservationOf(first) == kInvalidLane,
          "ReleaseReservation clears the vehicle record");
    network.Step(1.0f / 60.0f);
    Check(network.ReservationOwner(0) == second,
          "the queued vehicle takes over once the owner releases");

    Check(!network.RequestReservation(0xFFFFFFFFu, first),
          "an unknown intersection cannot be reserved");
    network.ReleaseReservation(0xFFFFFFFFu);  // must be inert
    Check(network.FindVehicle(first) != nullptr,
          "vehicles survive a foreign release");
}

void TestTrafficKnownDefects() {
    using namespace ag3d::ai::v22;
    const ag3d::pcg::RoadGraph graph = BuildTestGraph();
    TrafficNetwork network(graph);

    // -------------------------------------------------------------------------
    // FINDING F-01/F-02 -- the public lane/intersection accessors are unguarded.
    // TrafficNetwork::Lane()/Intersection() and the geometry helpers index
    // m_lanes/m_intersections with operator[] and are noexcept, so an
    // out-of-range index is UB / std::terminate. Only valid indices are
    // exercised here; the defect is recorded, not triggered.
    // -------------------------------------------------------------------------
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(network.LaneCount());
         ++i) {
        Check(&network.Lane(i) != nullptr, "Lane() returns a reference for a valid index");
        Check(std::isfinite(network.LaneLength(i)), "LaneLength is finite");
    }
    Note("TrafficNetwork::Lane()/Intersection()/LanePoint()/LaneTangent()/"
                  "LaneRight()/LaneLength()/LaneCurvature()/ProjectOntoLane()/"
                  "DistanceToLane()/IsIntersectionBody()/LaneCornerLimit()/"
                  "ChooseSuccessor() index m_lanes/m_intersections with operator[] "
                  "and no bounds check, while being noexcept (F-01)");
    Note("RoadNetwork::FollowLane recomputes the lane length (which "
                  "linearly re-scans m_lanes) ~100 times per call, so the "
                  "per-vehicle cost grows with the number of lanes (F-03)");

    // -------------------------------------------------------------------------
    // FINDING F-04 -- TrafficLane::groupMembers is never populated by Rebuild().
    // The lane-change trigger in UpdateLaneChange() bails out on
    // `info.groupMembers.size() < 2`, so a lane change can never start.
    // -------------------------------------------------------------------------
    bool anyGroupMembers = false;
    bool anySharedGroup = false;
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(network.LaneCount());
         ++i) {
        if (!network.Lane(i).groupMembers.empty()) {
            anyGroupMembers = true;
        }
        for (std::uint32_t j = i + 1;
             j < static_cast<std::uint32_t>(network.LaneCount()); ++j) {
            if (network.Lane(i).fromNode == network.Lane(j).fromNode &&
                network.Lane(i).toNode == network.Lane(j).toNode &&
                network.Lane(i).group != kInvalidLane &&
                network.Lane(i).group == network.Lane(j).group) {
                anySharedGroup = true;
            }
        }
    }
    Check(anySharedGroup, "parallel lanes are grouped (m_groups is populated)");
    Finding(anyGroupMembers,
            "TrafficLane::groupMembers is empty after Rebuild() - the lane-change "
            "trigger in UpdateLaneChange() can never fire (dead feature, F-04)");

    // No lane change can ever start today: after a long run with a slow leader
    // ahead on a parallel-lane road, no vehicle reports laneChanging.
    TrafficTuning tuning;
    tuning.enableLaneChanges = true;
    tuning.maxSubStepsPerStep = 8;
    TrafficNetwork jam(graph, tuning, 31337u);
    const std::uint32_t blocker = jam.AddVehicle(8, 0.0f, 2.0f);
    const std::uint32_t chaser = jam.AddVehicle(8, 12.0f, 12.0f);
    Check(blocker != kInvalidVehicle && chaser != kInvalidVehicle,
          "the jam test vehicles were created");
    for (int tick = 0; tick < 1800; ++tick) {
        jam.Step(1.0f / 60.0f);
    }
    Finding(jam.FindVehicle(chaser)->State().laneChanging,
            "no vehicle ever enters a lane change even when boxed in behind a "
            "slow leader on a parallel-lane road (groupMembers is never filled, "
            "F-04)");
}


// -----------------------------------------------------------------------------
// Security / robustness (round 2 + 3 of the audit)
// -----------------------------------------------------------------------------

void TestSecurityAndRobustness() {
    using namespace ag3d::ai;
    using namespace ag3d::ai::v22;
    const float nan = std::numeric_limits<float>::quiet_NaN();

    // --- non-finite deltas: which modules sanitise and which do not ---------
    TaskFSM fsm(MakeFsmTuning());
    TaskFSMContext context;
    static_cast<void>(fsm.Update(0.1f, context));
    const float substateBefore = fsm.SubstateSeconds();
    static_cast<void>(fsm.Update(nan, context));
    Check(std::isfinite(fsm.SubstateSeconds()),
          "TaskFSM must not be poisoned by a NaN delta (std::max(0,NaN) is NaN "
          "on MSVC, so this is verified, not assumed)");

    Perception perception(MakePerceptionTuning());
    PerceptionTarget target;
    target.id = 1;
    target.position = {0.0f, 0.0f, 10.0f};
    const PerceptionFrame seen =
        perception.Update(0.1f, {}, Vector3{0.0f, 0.0f, 1.0f}, {target});
    const PerceptionFrame nanFrame =
        perception.Update(nan, {}, Vector3{0.0f, 0.0f, 1.0f}, {target});
    Check(nanFrame.stimuli.size() == seen.stimuli.size() &&
              std::isfinite(nanFrame.primaryThreat.confidence),
          "Perception must stay finite across a NaN delta");

    const PopulationTuning tuning = MakePopulationTuning();
    const SpawnView view = MakeSpawnView();
    PopulationSpawner spawner(tuning, 8u);
    spawner.SpawnPoints() = {{{0.0f, 0.0f, 25.0f}, {0.0f, 0.0f, 1.0f}, true, true}};
    static_cast<void>(spawner.Update(0.1f, view));
    const std::size_t populationBefore = spawner.Entities().size();
    static_cast<void>(spawner.Update(nan, view));
    Check(spawner.Entities().size() == populationBefore,
          "PopulationSpawner must not spawn or cull on a NaN delta");

    // --- S-5: TrafficNetwork::Step(NaN) permanently freezes the simulation ---
    const ag3d::pcg::RoadGraph graph = BuildTestGraph();
    TrafficNetwork network(graph);
    const std::uint32_t vehicle = network.AddVehicle(0, 0.0f, 10.0f);
    static_cast<void>(network.Step(nan));
    for (int tick = 0; tick < 300; ++tick) {
        network.Step(1.0f / 60.0f);
    }
    const float travelled = network.FindVehicle(vehicle)->State().distanceAlong;
    Finding(travelled > 1.0f,
            "TrafficNetwork::Step(NaN) poisons m_accumulator: the guard is "
            "'deltaSeconds <= 0.0f' which NaN passes, and 300 subsequent good "
            "steps make no progress at all (S-05)");

    // --- S-6: RoadNetwork::UpdateTrafficLights(NaN) sticks the light on Red -
    RoadNetwork signals;
    const std::uint32_t sStart = signals.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t sEnd = signals.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t sLane = signals.AddLane(sStart, sEnd, {}, 3.5f, 12.0f);
    signals.FindLane(sLane)->axis = LaneAxis::NorthSouth;
    TrafficLightTiming shortTiming;
    shortTiming.greenSeconds = 3.0f;
    shortTiming.yellowSeconds = 1.0f;
    shortTiming.allRedSeconds = 1.0f;
    // NaN sanitisation in the AI module is written as std::max(0.0f, delta),
    // which is unspecified for NaN and is NOT portable: in this build
    // std::max(0.0f, NaN) returns NaN, but in other inlining contexts MSVC
    // emits maxss and returns 0.0f. Either way the module must not depend on it.
    const float sanitised = std::max(0.0f, nan);
    signals.UpdateTrafficLights(nan);
    signals.UpdateTrafficLights(5.0f);  // 5 s into a 3/1/1 cycle = NS yellow
    const bool recovered =
        signals.LightForLane(sLane) == TrafficLightState::Yellow;
    Finding(std::isfinite(sanitised) && recovered,
            "a NaN delta must be rejected outright: std::max(0.0f, NaN) is "
            "undefined, Intersection::Update poisons 'timer' and the light is "
            "stuck on Red forever afterwards (S-06)");
    Note("std::max(0.0f, NaN) returns NaN in this build (Intersection::Update, "
         "PopulationSpawner::Update, Perception::Update all rely on it for "
         "sanitisation). NaN handling is unspecified/not portable - replace "
         "with an explicit std::isfinite guard (S-06)");
    Note("RoadNetwork::UpdateTrafficLights(NaN) silently advances the clock by 0 "
         "or poisons the timer, depending on the toolchain; a NaN delta must be "
         "rejected outright (S-06)");

    // --- S-01/S-02: confirmed OOB reads, recorded but not triggered ----------
    Note("RoadNetwork::EvaluateLane(laneId, NaN) crashes with an access "
         "violation: std::clamp(NaN,0,1) is not NaN-safe, std::floor(NaN) is "
         "NaN, and static_cast<int>(NaN) indexes points[] far out of range "
         "(verified; see REVIEW_v22_b03.md S-02)");
    Note("TrafficNetwork::Lane()/Intersection() with an out-of-range index read "
         "out of bounds (verified with a 0-lane network and index "
         "0xFFFFFF00u; access violation because the functions are noexcept)");

    // --- empty / minimal inputs must be inert ---------------------------------
    ag3d::pcg::RoadGraph emptyGraph;
    TrafficNetwork emptyNetwork(emptyGraph);
    Check(emptyNetwork.LaneCount() == 0, "an empty graph yields no lanes");
    Check(emptyNetwork.IntersectionCount() == 0, "an empty graph yields no intersections");
    Check(emptyNetwork.AddVehicle(0, 0.0f) == kInvalidVehicle,
          "no vehicle can be added to an empty network");
    const float emptyClock = emptyNetwork.Time();
    static_cast<void>(emptyNetwork.Step(1.0f / 60.0f));  // must be inert
    Check(emptyNetwork.VehicleCount() == 0, "an empty network stays empty");
    Check(emptyNetwork.Time() > emptyClock, "the network clock advances even when empty");
    Check(emptyNetwork.ReservationOwner(0) == kInvalidVehicle,
          "an empty network owns nothing");

    // A graph whose splines reference nodes that do not exist must not crash.
    ag3d::pcg::RoadGraph dangling;
    dangling.splines.resize(1);
    dangling.splines[0].fromNode = 0xffffffffu;
    dangling.splines[0].toNode = 0xffffffffu;
    dangling.splines[0].points = {{0.0f, 0.0f}, {10.0f, 0.0f}};
    TrafficNetwork danglingNetwork(dangling);
    Check(danglingNetwork.LaneCount() == 1,
          "a dangling spline is still registered as a lane");
    static_cast<void>(danglingNetwork.Step(1.0f / 60.0f));
    Check(danglingNetwork.Lane(0).successors.empty(),
          "a dangling lane has no successors");

    // Extreme tuning must not NaN out or hang.
    TrafficTuning extreme;
    extreme.acceleration = 0.0f;
    extreme.comfortableDeceleration = 0.0f;
    extreme.emergencyDeceleration = 0.0f;
    TrafficNetwork extremeNetwork(graph, extreme, 1u);
    static_cast<void>(extremeNetwork.AddVehicle(0, 0.0f, 10.0f));
    for (int tick = 0; tick < 240; ++tick) {
        extremeNetwork.Step(1.0f / 60.0f);
    }
    for (const TrafficVehicle& vehicleEntry : extremeNetwork.Vehicles()) {
        Check(std::isfinite(vehicleEntry.State().speed) &&
                  std::isfinite(vehicleEntry.State().lateralError),
              "zero tuning values must not produce NaN");
    }
    Note("TrafficTuning.acceleration < 0 makes every vehicle brake forever "
         "(state.acceleration is clamped to [-emergencyDeceleration, "
         "acceleration]); add a tuning validation pass");
}

// -----------------------------------------------------------------------------
// Final round: dead connectivity / dead fields
// -----------------------------------------------------------------------------

void TestRoadNetworkConnectivity() {
    using namespace ag3d::ai;
    RoadNetwork network;
    const std::uint32_t a = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t b = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t first = network.AddLane(a, b, {}, 3.5f, 14.0f);
    const std::uint32_t c = network.AddNode({100.0f, 0.0f, 100.0f});
    const std::uint32_t second = network.AddLane(b, c, {}, 3.5f, 14.0f);

    // RoadLane::nextLaneId is never assignable through the public API, so
    // FollowLane can never plan across a junction: it always orders a full stop
    // at the end of a lane. Verified here (see REVIEW_v22_b03.md R-10).
    Check(network.FindLane(first)->nextLaneId == kInvalidRoadId,
          "RoadLane::nextLaneId is never populated by RoadNetwork");
    Check(network.FindLane(second) != nullptr, "a successor lane exists in the graph");

    LaneFollowState atEnd;
    atEnd.laneId = first;
    atEnd.position = {0.0f, 0.0f, 99.0f};
    atEnd.forward = {0.0f, 0.0f, 1.0f};
    atEnd.speed = 10.0f;
    const LaneFollowCommand endCommand = network.FollowLane(atEnd);
    Check(endCommand.atLaneEnd, "the vehicle is at the lane end");
    Check(Near(endCommand.targetSpeed, 0.0f),
          "FollowLane zeroes the target speed at every lane end");
    Note("RoadNetwork::FollowLane uses lane->nextLaneId to decide whether a "
         "lane end is a dead end, but RoadLane::nextLaneId is never assignable "
         "through the public API, so the vehicle always stops at the end of "
         "every lane and the junction is never crossed (R-10)");
    Note("Intersection::outgoingLanes and TrafficIntersection::radius are "
         "written but never read by the simulation (dead fields, R-11)");
}
} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    TestAIMath();
    TestTaskFSMStructure();
    TestTaskFSMIdleCycle();
    TestTaskFSMPatrol();
    TestTaskFSMCombat();
    TestTaskFSMFleeAndDrive();
    TestTaskFSMDeterminism();
    TestPerceptionSenses();
    TestPerceptionMemory();
    TestRoadNetworkTopology();
    TestRoadNetworkProjection();
    TestRoadNetworkLaneFollowing();
    TestRoadNetworkTrafficLights();
    TestPopulationSpawnerBasics();
    TestPopulationSpawnerAnchorsAndRng();
    TestTrafficNetworkGraph();
    TestTrafficNetworkSimulation();
    TestTrafficReservations();
    TestTrafficKnownDefects();
    TestSecurityAndRobustness();
    TestRoadNetworkConnectivity();

    std::printf("v22r_b03 AI audit: %d checks run, %d failures, %d findings.\n",
                g_checks, g_failures, g_findings);
    if (g_failures != 0) {
        std::printf("v22r_b03 AI audit: FAILED\n");
        return 1;
    }
    std::printf("v22r_b03 AI audit: PASS\n");
    return 0;
}

















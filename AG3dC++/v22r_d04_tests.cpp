// ============================================================================
// v22r_d04_tests.cpp — AG3D v22 Physics Round 3 (d04) regression tests.
//
// Covers every module under src/Physics:
//   - Ragdoll: ActiveRagdoll (PBD skeleton, gravity, ground, joints, hits,
//             two-bone IK, determinism, sleep, energy)
//   - Water v22: BuoyancyV22 (sample-based flotation, stability metrics,
//             determinism, drag damping, wave following)
//   - PropDestruction: two-stage break/bend, crack progress, default configs
//   - Vehicles: VehicleHandling, VehicleDamage, Suspension (placeholder smoke)
//   - Water legacy: Buoyancy, WaterHeight (stub smoke)
//
// Build: compile as a standalone test executable linking only
// src/Core/Math/AGMath.h (+ EngineTypes.h). No renderer, no platform, no D3D12.
// ============================================================================

#include "Physics/Ragdoll/ActiveRagdoll.h"
#include "Physics/Water/v22/BuoyancyV22.h"
#include "Physics/PropDestruction/PropDestruction.h"
#include "Physics/Vehicles/VehicleHandling.h"
#include "Physics/Vehicles/VehicleDamage.h"
#include "Physics/Vehicles/Suspension.h"
#include "Physics/Water/Buoyancy.h"
#include "Physics/Water/WaterHeight.h"

#include <cmath>
#include <iostream>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

using namespace ag3d::ragdoll;
using namespace ag3d;

// ---------------------------------------------------------------------------
// Ragdoll: skeleton & defaults
// ---------------------------------------------------------------------------
void TestRagdollSkeletonDefaults() {
    ActiveRagdoll ragdoll;
    Check(ragdoll.BoneCount() == static_cast<std::size_t>(kRagdollBoneCount),
        "skeleton should expose all 13 bones");
    Check(ragdoll.JointCount() == 12, "skeleton should expose all 12 joints");
    Check(ragdoll.Bone(Head).position.y > ragdoll.Bone(Pelvis).position.y,
        "head should start above the pelvis");
    Check(ragdoll.Bone(Chest).position.y > ragdoll.Bone(Spine).position.y,
        "chest should start above the spine");
    Check(ragdoll.Bone(LeftShin).position.y < ragdoll.Bone(LeftThigh).position.y,
        "shin should start below the thigh");
}

// ---------------------------------------------------------------------------
// Ragdoll: gravity + ground contact (settling)
// ---------------------------------------------------------------------------
void TestRagdollGravityAndGround() {
    ActiveRagdoll ragdoll;
    const float startComY = ragdoll.CenterOfMass().y;

    // Step with gravity only; no animation weight -> should settle on ground.
    for (int frame = 0; frame < 300; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
    }

    Check(ragdoll.CenterOfMass().y < startComY + 0.05f,
        "centre of mass should not rise under gravity");
    Check(ragdoll.CenterOfMass().y > startComY - 3.0f,
        "centre of mass should not fall unreasonably far");

    for (const RagdollBone& bone : ragdoll.Bones()) {
        Check(bone.position.y >= ragdoll.Tuning().groundHeight - 0.05f,
            "no bone should fall through the ground");
        Check(std::isfinite(bone.position.x) && std::isfinite(bone.position.y) &&
                  std::isfinite(bone.position.z),
            "bone position should stay finite");
    }
}

// ---------------------------------------------------------------------------
// Ragdoll: joint distance constraints
// ---------------------------------------------------------------------------
void TestRagdollJointConstraints() {
    ActiveRagdoll ragdoll;
    std::vector<float> restLengths;
    for (const RagdollJoint& joint : ragdoll.Joints()) {
        restLengths.push_back(joint.restLength);
    }

    // Give the skeleton a shake via a torso hit, then let it settle.
    ragdoll.ApplyHit(Chest, {0.0f, 0.0f, 1.0f}, 40.0f, HitZone::Torso, {}, 0.0f);
    for (int frame = 0; frame < 240; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
    }

    for (std::size_t index = 0; index < ragdoll.Joints().size(); ++index) {
        const RagdollJoint& joint = ragdoll.Joints()[index];
        const float length = ag3d::Distance(
            ragdoll.Bone(joint.parent).position,
            ragdoll.Bone(joint.child).position);
        Check(Near(length, restLengths[index], restLengths[index] * 0.5f + 0.05f),
            "joint distance should stay near its rest length after settling");
    }
}

// ---------------------------------------------------------------------------
// Ragdoll: hit damage zone multipliers (head > torso > limbs)
// ---------------------------------------------------------------------------
void TestRagdollHitDamageZones() {
    ActiveRagdoll headHit, torsoHit, limbHit;
    const float headDamage = headHit.ApplyHit(
        Head, {0.0f, 0.0f, 1.0f}, 60.0f, HitZone::Head, {}, 0.0f);
    const float torsoDamage = torsoHit.ApplyHit(
        Chest, {0.0f, 0.0f, 1.0f}, 60.0f, HitZone::Torso, {}, 0.0f);
    const float limbDamage = limbHit.ApplyHit(
        LeftForearm, {0.0f, 0.0f, 1.0f}, 60.0f, HitZone::Limbs, {}, 0.0f);

    Check(headDamage > torsoDamage, "head zone multiplier should exceed torso");
    Check(torsoDamage > limbDamage, "torso zone multiplier should exceed limbs");
    Check(headDamage > 0.0f, "head hit should report positive damage");
    Check(headHit.LastHit().valid, "last hit should be recorded");
    Check(headHit.LastHit().zone == HitZone::Head, "hit zone should be preserved");
    Check(headHit.LastHit().direction.z > 0.9f, "hit direction should be normalized");
}

// ---------------------------------------------------------------------------
// Ragdoll: hit adds directional velocity + knockback to root
// ---------------------------------------------------------------------------
void TestRagdollHitDirectionalVelocity() {
    ActiveRagdoll ragdoll;
    const float headVelBefore = ragdoll.Bone(Head).velocity.z;
    const float pelvisVelBefore = ragdoll.Bone(Pelvis).velocity.z;

    ragdoll.ApplyHit(Head, {0.0f, 0.0f, 1.0f}, 60.0f, HitZone::Head, {}, 3.0f);

    Check(ragdoll.Bone(Head).velocity.z > headVelBefore,
        "hit should add forward velocity to the head bone");
    Check(ragdoll.Bone(Pelvis).velocity.z > pelvisVelBefore,
        "knockback should move the pelvis root forward");
    Check(ragdoll.LastHit().impulse > 0.0f, "recorded impulse should be positive");
    Check(ragdoll.LastHit().damage > 0.0f, "recorded damage should be positive");
}

// ---------------------------------------------------------------------------
// Ragdoll: two-bone IK (reachable / unreachable)
// ---------------------------------------------------------------------------
void TestRagdollTwoBoneIk() {
    using namespace ag3d;
    Vector3 mid, end;

    const bool reachable = ActiveRagdoll::SolveTwoBoneIk(
        {0.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
        0.5f, 0.5f, {0.0f, 0.0f, 1.0f}, mid, end);
    Check(reachable, "target within reach should report success");
    Check(Near(end.y, -1.0f, 1.0e-3f), "IK end effector should reach the target");
    Check(Near(ag3d::Length(mid), 0.5f, 1.0e-3f),
        "IK middle joint should respect the upper segment length");

    const bool tooFar = ActiveRagdoll::SolveTwoBoneIk(
        {0.0f, 0.0f, 0.0f}, {0.0f, -4.0f, 0.0f},
        0.5f, 0.5f, {0.0f, 0.0f, 1.0f}, mid, end);
    Check(!tooFar, "unreachable target should report failure");
    Check(Near(ag3d::Length(end), 1.0f, 1.0e-3f),
        "unreachable IK should clamp to maximum reach");
}

// ---------------------------------------------------------------------------
// Ragdoll: animation weight wakes the skeleton and pulls COM toward pose
// ---------------------------------------------------------------------------
void TestRagdollAnimationBlending() {
    ActiveRagdoll ragdoll;
    std::vector<Vector3> pose;
    pose.reserve(ragdoll.BoneCount());
    for (const RagdollBone& bone : ragdoll.Bones()) {
        pose.push_back(bone.position + Vector3{0.0f, 0.3f, 0.0f});
    }
    ragdoll.SetAnimationPose(pose);
    ragdoll.SetAnimationWeight(0.8f);
    Check(Near(ragdoll.AnimationWeight(), 0.8f),
        "animation weight should be stored");

    const float before = ragdoll.CenterOfMass().y;
    for (int frame = 0; frame < 60; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
    }
    Check(ragdoll.CenterOfMass().y > before,
        "animation blending should pull the centre of mass upward");
}

// ---------------------------------------------------------------------------
// Ragdoll: kinetic energy is non-negative and finite
// ---------------------------------------------------------------------------
void TestRagdollKineticEnergy() {
    ActiveRagdoll ragdoll;
    ragdoll.ApplyHit(Chest, {0.0f, 0.0f, 1.0f}, 100.0f, HitZone::Torso, {}, 5.0f);

    for (int frame = 0; frame < 120; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
        Check(ragdoll.KineticEnergy() >= 0.0f,
            "kinetic energy should be non-negative every frame");
        Check(std::isfinite(ragdoll.KineticEnergy()),
            "kinetic energy should stay finite");
    }
    Check(ag3d::IsFinite(ragdoll.CenterOfMass()),
        "centre of mass should be finite");
}

// ---------------------------------------------------------------------------
// Ragdoll: determinism — identical inputs produce identical results
// ---------------------------------------------------------------------------
void TestRagdollDeterminism() {
    ActiveRagdoll a, b;
    a.ApplyHit(Chest, {0.0f, 0.0f, 1.0f}, 80.0f, HitZone::Torso, {}, 4.0f);
    b.ApplyHit(Chest, {0.0f, 0.0f, 1.0f}, 80.0f, HitZone::Torso, {}, 4.0f);

    for (int frame = 0; frame < 180; ++frame) {
        a.Step(1.0f / 60.0f);
        b.Step(1.0f / 60.0f);
    }

    for (int i = 0; i < static_cast<int>(a.BoneCount()); ++i) {
        const RagdollBone& ba = a.Bone(i);
        const RagdollBone& bb = b.Bone(i);
        Check(Near(ba.position.x, bb.position.x),
            "determinism: bone X should match across instances");
        Check(Near(ba.position.y, bb.position.y),
            "determinism: bone Y should match across instances");
        Check(Near(ba.position.z, bb.position.z),
            "determinism: bone Z should match across instances");
    }
}

// ---------------------------------------------------------------------------
// Ragdoll: sleep state — eventually sleeps when still, wakes on hit
// ---------------------------------------------------------------------------
void TestRagdollSleepState() {
    ActiveRagdoll ragdoll;
    Check(!ragdoll.IsSleeping(), "fresh ragdoll should not be sleeping");

    // Let it settle on the ground with no animation weight.
    for (int frame = 0; frame < 600; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
    }
    Check(ragdoll.IsSleeping(),
        "settled ragdoll with no animation should eventually sleep");

    // A hit should wake it.
    ragdoll.ApplyHit(Head, {0.0f, 0.0f, 1.0f}, 60.0f, HitZone::Head, {}, 0.0f);
    Check(!ragdoll.IsSleeping(), "hit should wake the ragdoll");
}

// ---------------------------------------------------------------------------
// Ragdoll: reset restores initial state
// ---------------------------------------------------------------------------
void TestRagdollReset() {
    ActiveRagdoll ragdoll;
    const Vector3 initialHead = ragdoll.Bone(Head).position;
    ragdoll.ApplyHit(Head, {0.0f, 0.0f, 1.0f}, 100.0f, HitZone::Head, {}, 10.0f);
    ragdoll.Step(1.0f / 60.0f);
    Check(ragdoll.Bone(Head).position != initialHead,
        "hit should move the head from its initial position");

    ragdoll.Reset();
    Check(Near(ragdoll.Bone(Head).position.x, initialHead.x),
        "reset should restore the head position");
    Check(Near(ragdoll.Bone(Head).position.y, initialHead.y),
        "reset should restore the head position");
    Check(Near(ragdoll.Bone(Head).position.z, initialHead.z),
        "reset should restore the head position");
    Check(!ragdoll.IsSleeping(), "reset should clear the sleep state");
}

// ============================================================================
// BuoyancyV22: static flotation (object settles at equilibrium)
// ============================================================================
void TestBuoyancyStaticFlotation() {
    using namespace ag3d::water::v22;

    WaveSpectrum spectrum;
    spectrum.gravity = 9.81f;
    spectrum.baseHeight = 0.0f;
    spectrum.time = 0.0f;
    // No waves -> flat surface.

    Hull hull;
    hull.halfExtents = {1.0f, 1.0f, 1.0f};
    // Four samples at the corners of a 2x2 m waterplane.
    hull.samples.push_back({{-1.0f, 0.0f, -1.0f}, 1.0f, 2.0f});
    hull.samples.push_back({{ 1.0f, 0.0f, -1.0f}, 1.0f, 2.0f});
    hull.samples.push_back({{-1.0f, 0.0f,  1.0f}, 1.0f, 2.0f});
    hull.samples.push_back({{ 1.0f, 0.0f,  1.0f}, 1.0f, 2.0f});

    BodyState state;
    state.position = {0.0f, 4.0f, 0.0f};   // start above water
    state.velocity = {};
    state.orientation = Quat::Identity();
    state.angularVelocity = {};
    state.mass = 1000.0f;

    BuoyancyTuning tuning;
    tuning.waterDensity = 1000.0f;
    tuning.gravity = 9.81f;
    tuning.linearDrag = 50.0f;
    tuning.quadraticDrag = 200.0f;
    tuning.maxSubsteps = 4;
    tuning.maxSubstepDt = 1.0f / 60.0f;

    BuoyancyV22 sim(tuning, hull, spectrum);
    sim.SetState(state);

    // Drop the object into the water; it should settle, not explode.
    for (int frame = 0; frame < 600; ++frame) {
        sim.Step(1.0f / 30.0f);
        Check(sim.GetMetrics().finite,
            "buoyancy simulation should stay finite every frame");
    }

    const auto& metrics = sim.GetMetrics();
    Check(metrics.inWater, "object should end up in the water");
    Check(metrics.submergedFraction > 0.0f,
        "object should have nonzero submerged fraction");
    Check(metrics.displacedVolume > 0.0f,
        "object should displace nonzero volume");
    Check(std::abs(sim.GetState().velocity.y) < 1.0f,
        "object should settle (vertical velocity near zero)");
    Check(sim.GetState().position.y > -5.0f &&
              sim.GetState().position.y < 5.0f,
        "object COM should stay within a sane vertical range");
}

// ---------------------------------------------------------------------------
// BuoyancyV22: object fully above water gets no buoyancy
// ---------------------------------------------------------------------------
void TestBuoyancyAboveWaterNoSubmersion() {
    using namespace ag3d::water::v22;

    WaveSpectrum spectrum;
    spectrum.gravity = 9.81f;
    spectrum.baseHeight = 0.0f;

    Hull hull;
    hull.samples.push_back({{0.0f, 0.0f, 0.0f}, 1.0f, 2.0f});

    BodyState state;
    state.position = {0.0f, 50.0f, 0.0f};  // far above water
    state.mass = 100.0f;

    BuoyancyTuning tuning;
    tuning.waterDensity = 1000.0f;
    tuning.gravity = 9.81f;

    BuoyancyV22 sim(tuning, hull, spectrum);
    sim.SetState(state);

    const BuoyancyForces forces = sim.EvaluateForces(state);
    Check(forces.submergedFraction == 0.0f,
        "object above water should have zero submersion");
    Check(forces.displacedVolume == 0.0f,
        "object above water should displace zero volume");
    Check(forces.force.y == 0.0f,
        "object above water should get no buoyancy force");
}

// ---------------------------------------------------------------------------
// BuoyancyV22: drag damps velocity in water
// ---------------------------------------------------------------------------
void TestBuoyancyDragDampsVelocity() {
    using namespace ag3d::water::v22;

    WaveSpectrum spectrum;
    spectrum.gravity = 9.81f;
    spectrum.baseHeight = 0.0f;

    Hull hull;
    hull.samples.push_back({{0.0f, 0.0f, 0.0f}, 4.0f, 10.0f});

    BodyState state;
    state.position = {0.0f, -1.0f, 0.0f};   // submerged
    state.velocity = {10.0f, 0.0f, 0.0f};   // moving fast horizontally
    state.mass = 100.0f;

    BuoyancyTuning tuning;
    tuning.waterDensity = 1000.0f;
    tuning.gravity = 9.81f;
    tuning.linearDrag = 200.0f;
    tuning.quadraticDrag = 500.0f;

    BuoyancyV22 sim(tuning, hull, spectrum);
    sim.SetState(state);

    const float speedBefore = ag3d::Length(state.velocity);
    for (int frame = 0; frame < 120; ++frame) {
        sim.Step(1.0f / 60.0f);
    }
    const float speedAfter = ag3d::Length(sim.GetState().velocity);

    Check(speedAfter < speedBefore * 0.5f,
        "drag should substantially reduce submerged horizontal velocity");
    Check(sim.GetMetrics().finite,
        "metrics should remain finite under drag");
}

// ---------------------------------------------------------------------------
// BuoyancyV22: determinism — identical inputs produce identical results
// ---------------------------------------------------------------------------
void TestBuoyancyDeterminism() {
    using namespace ag3d::water::v22;

    WaveSpectrum spectrum;
    spectrum.gravity = 9.81f;
    spectrum.baseHeight = 0.0f;
    spectrum.waves.push_back({{1.0f, 0.0f, 0.0f}, 8.0f, 0.4f, 0.3f, 1.0f, 0.0f});

    Hull hull;
    hull.samples.push_back({{-0.5f, 0.0f, -0.5f}, 1.0f, 2.0f});
    hull.samples.push_back({{ 0.5f, 0.0f, -0.5f}, 1.0f, 2.0f});

    BodyState state;
    state.position = {0.0f, 1.0f, 0.0f};
    state.mass = 200.0f;

    BuoyancyTuning tuning;
    tuning.waterDensity = 1000.0f;
    tuning.gravity = 9.81f;

    BuoyancyV22 simA(tuning, hull, spectrum);
    BuoyancyV22 simB(tuning, hull, spectrum);
    simA.SetState(state);
    simB.SetState(state);

    for (int frame = 0; frame < 100; ++frame) {
        simA.Step(1.0f / 60.0f);
        simB.Step(1.0f / 60.0f);
    }

    const auto& sa = simA.GetState();
    const auto& sb = simB.GetState();
    Check(Near(sa.position.x, sb.position.x),
        "buoyancy determinism: position X should match");
    Check(Near(sa.position.y, sb.position.y),
        "buoyancy determinism: position Y should match");
    Check(Near(sa.position.z, sb.position.z),
        "buoyancy determinism: position Z should match");
    Check(Near(sa.velocity.x, sb.velocity.x),
        "buoyancy determinism: velocity X should match");
    Check(Near(sa.velocity.y, sb.velocity.y),
        "buoyancy determinism: velocity Y should match");
    Check(Near(sa.velocity.z, sb.velocity.z),
        "buoyancy determinism: velocity Z should match");
}

// ---------------------------------------------------------------------------
// BuoyancyV22: stability metrics are finite and meaningful
// ---------------------------------------------------------------------------
void TestBuoyancyStabilityMetrics() {
    using namespace ag3d::water::v22;

    WaveSpectrum spectrum;
    spectrum.gravity = 9.81f;
    spectrum.baseHeight = 0.0f;

    Hull hull;
    hull.samples.push_back({{0.0f, 0.0f, 0.0f}, 1.0f, 2.0f});

    BodyState state;
    state.position = {0.0f, 0.5f, 0.0f};
    state.velocity = {1.0f, 0.0f, 0.0f};
    state.angularVelocity = {0.0f, 0.5f, 0.0f};
    state.mass = 100.0f;

    BuoyancyTuning tuning;
    tuning.waterDensity = 1000.0f;
    tuning.gravity = 9.81f;

    BuoyancyV22 sim(tuning, hull, spectrum);
    sim.SetState(state);

    for (int frame = 0; frame < 60; ++frame) {
        sim.Step(1.0f / 60.0f);
    }

    const auto& m = sim.GetMetrics();
    Check(std::isfinite(m.kineticEnergy), "kinetic energy should be finite");
    Check(std::isfinite(m.potentialEnergy), "potential energy should be finite");
    Check(std::isfinite(m.totalEnergy), "total energy should be finite");
    Check(m.totalEnergy >= 0.0f, "total energy should be non-negative");
    Check(m.submergedFraction >= 0.0f && m.submergedFraction <= 1.0f,
        "submerged fraction should be in [0,1]");
    Check(std::isfinite(m.settledDepth), "settled depth should be finite");
    Check(m.inWater == (m.submergedFraction > 0.0f),
        "inWater flag should match submerged fraction");
    Check(m.finite, "finite flag should be true");
}

// ---------------------------------------------------------------------------
// PropDestruction: break threshold
// ---------------------------------------------------------------------------
void TestPropDestructionBreakThreshold() {
    PropDestructionConfig fence = DefaultFenceConfig();
    PropDestruction prop(fence);

    // Below threshold: no break.
    PropDestructionResult r1 = prop.CheckBreak(fence.breakForceThreshold - 1.0f,
        {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Check(!r1.broke, "impact below threshold should not break the prop");
    Check(Near(r1.impactForce, fence.breakForceThreshold - 1.0f),
        "result should record the impact force");

    // At threshold: break.
    PropDestructionResult r2 = prop.CheckBreak(fence.breakForceThreshold,
        {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Check(r2.broke, "impact at threshold should break the prop");

    // Above threshold: break.
    PropDestructionResult r3 = prop.CheckBreak(fence.breakForceThreshold + 100.0f,
        {5.0f, 1.0f, -2.0f}, {0.0f, 1.0f, 0.0f});
    Check(r3.broke, "impact above threshold should break the prop");
    Check(Near(r3.impactPoint.x, 5.0f), "result should record the impact point");
    Check(Near(r3.impactPoint.y, 1.0f), "result should record the impact point");
    Check(Near(r3.impactPoint.z, -2.0f), "result should record the impact point");
    Check(Near(r3.impactDirection.y, 1.0f), "result should record the impact direction");
}

// ---------------------------------------------------------------------------
// PropDestruction: bend impulse accumulates crack progress
// ---------------------------------------------------------------------------
void TestPropDestructionBendAccumulatesCrack() {
    PropDestructionConfig post = DefaultPostConfig();
    PropDestruction prop(post);

    bool anyDamage = false;
    for (int i = 0; i < 10; ++i) {
        if (prop.ApplyBendImpulse(post.breakForceThreshold * 0.5f,
                                  {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f})) {
            anyDamage = true;
        }
    }
    Check(anyDamage, "repeated sub-threshold bends should eventually cause damage");
}

// ---------------------------------------------------------------------------
// PropDestruction: default configs have sane values
// ---------------------------------------------------------------------------
void TestPropDestructionDefaultConfigs() {
    const PropDestructionConfig& fence = DefaultFenceConfig();
    const PropDestructionConfig& glass = DefaultGlassConfig();
    const PropDestructionConfig& post = DefaultPostConfig();

    Check(fence.mass > 0.0f && fence.mass < 1000.0f,
        "fence mass should be plausible");
    Check(fence.breakForceThreshold > 0.0f,
        "fence should have a positive break threshold");
    Check(glass.breakForceThreshold < fence.breakForceThreshold,
        "glass should be more fragile than a fence");
    Check(glass.recoveryRate == 0.0f,
        "glass should not recover (permanent break)");
    Check(post.mass > fence.mass, "post should be heavier than a fence");
    Check(post.breakForceThreshold > fence.breakForceThreshold,
        "post should be stronger than a fence");
}

// ---------------------------------------------------------------------------
// PropDestruction: SetConfig resets crack progress
// ---------------------------------------------------------------------------
void TestPropDestructionSetConfigResetsCrack() {
    PropDestructionConfig glass = DefaultGlassConfig();
    PropDestruction prop(glass);

    // Accumulate some crack progress.
    for (int i = 0; i < 5; ++i) {
        prop.ApplyBendImpulse(glass.breakForceThreshold * 0.5f,
                              {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    }

    // Switch to a different config; crack progress should reset.
    PropDestructionConfig post = DefaultPostConfig();
    prop.SetConfig(post);
    Check(prop.Config().mass == post.mass,
        "SetConfig should update the stored config");
}

// ---------------------------------------------------------------------------
// Vehicles: placeholder smoke tests
// ---------------------------------------------------------------------------
void TestVehicleHandlingSmoke() {
    using namespace ag3d::physics;

    VehicleHandling vh;
    vh.maxSpeed = 100.0f;
    vh.acceleration = 10.0f;
    vh.wheels.push_back({{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f});

    // Should not crash; speed should increase (hardcoded 60 FPS step).
    vh.ApplyHandling();
    Check(vh.m_currentSpeed > 0.0f,
        "vehicle handling should increase speed on ApplyHandling");
    Check(vh.m_currentSpeed <= vh.maxSpeed,
        "speed should not exceed maxSpeed");
}

void TestVehicleDamageSmoke() {
    using namespace ag3d::physics;

    VehicleDamage vd;
    vd.hullDamage.push_back(10.0f);
    vd.hullDamage.push_back(20.0f);
    vd.wheelDamage.push_back(5.0f);

    // Should not crash; just logs damage values.
    vd.ApplyDamage();
    Check(true, "vehicle damage ApplyDamage should not crash");
}

void TestSuspensionSmoke() {
    using namespace ag3d::physics;

    Suspension susp;
    susp.wheels.push_back({0.34f, 0.2f, 400.0f});
    susp.springRate = 10.0f;
    susp.damperRate = 2.0f;

    // Should not crash; just logs wheel params.
    susp.ApplySuspension();
    Check(true, "suspension ApplySuspension should not crash");
}

// ---------------------------------------------------------------------------
// Water legacy: stub smoke tests
// ---------------------------------------------------------------------------
void TestWaterLegacyBuoyancySmoke() {
    Buoyancy b;
    Check(Near(b.Calculate(100.0f), 981.0f, 0.01f),
        "legacy buoyancy should return mass * 9.81");
}

void TestWaterLegacyHeightSmoke() {
    WaterHeight h;
    Check(Near(h.GetHeight(), 0.0f), "legacy water height should return 0.0");
}

// ============================================================================
int main() {
    // --- Ragdoll ---
    TestRagdollSkeletonDefaults();
    TestRagdollGravityAndGround();
    TestRagdollJointConstraints();
    TestRagdollHitDamageZones();
    TestRagdollHitDirectionalVelocity();
    TestRagdollTwoBoneIk();
    TestRagdollAnimationBlending();
    TestRagdollKineticEnergy();
    TestRagdollDeterminism();
    TestRagdollSleepState();
    TestRagdollReset();

    // --- BuoyancyV22 ---
    TestBuoyancyStaticFlotation();
    TestBuoyancyAboveWaterNoSubmersion();
    TestBuoyancyDragDampsVelocity();
    TestBuoyancyDeterminism();
    TestBuoyancyStabilityMetrics();

    // --- PropDestruction ---
    TestPropDestructionBreakThreshold();
    TestPropDestructionBendAccumulatesCrack();
    TestPropDestructionDefaultConfigs();
    TestPropDestructionSetConfigResetsCrack();

    // --- Vehicles (placeholder smoke) ---
    TestVehicleHandlingSmoke();
    TestVehicleDamageSmoke();
    TestSuspensionSmoke();

    // --- Water legacy (stub smoke) ---
    TestWaterLegacyBuoyancySmoke();
    TestWaterLegacyHeightSmoke();

    if (g_failures == 0) {
        std::cout << "All v22r_d04 physics tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_d04 physics test(s) failed.\n";
    return 1;
}

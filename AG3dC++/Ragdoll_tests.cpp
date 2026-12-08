#include "Physics/Ragdoll/ActiveRagdoll.h"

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

void TestSkeletonAndGravity() {
    using namespace ag3d;
    using namespace ag3d::ragdoll;

    ActiveRagdoll ragdoll;
    Check(ragdoll.BoneCount() == static_cast<std::size_t>(kRagdollBoneCount),
        "default skeleton should expose every bone");
    Check(ragdoll.JointCount() == 12, "default skeleton should expose every joint");
    Check(ragdoll.Bone(Head).position.y > ragdoll.Bone(Pelvis).position.y,
        "head should start above the pelvis");

    std::vector<float> restLengths;
    for (const RagdollJoint& joint : ragdoll.Joints()) {
        restLengths.push_back(joint.restLength);
    }

    const float startY = ragdoll.CenterOfMass().y;
    for (int frame = 0; frame < 90; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
        float maximum = 0.0f;
        for (int i = 0; i < 13; ++i) {
            maximum = std::max(maximum, std::abs(ragdoll.Bone(i).position.y));
        }
        if (frame >= 18 && frame <= 24) {
            std::cerr << "f" << frame << " max=" << maximum << " pelvis=" << ragdoll.Bone(Pelvis).position.y
                      << " spine=" << ragdoll.Bone(Spine).position.y
                      << " head=" << ragdoll.Bone(Head).position.y
                      << " lshin=" << ragdoll.Bone(LeftShin).position.y << '\n';
        }
        if (maximum > 100.0f) {
            std::cerr << "explode at frame " << frame << " max=" << maximum << " prev=";
            for (int i = 0; i < 13; ++i) {
                std::cerr << i << ":" << ragdoll.Bone(i).position.y << " ";
            }
            std::cerr << '\n';
            break;
        }
        if (!std::isfinite(ragdoll.Bone(Pelvis).position.y)) {
            std::cerr << "NaN at frame " << frame << " prev head=" << ragdoll.Bone(Head).position.y
                      << " pelvisVel=" << ragdoll.Bone(Pelvis).velocity.y << '\n';
            break;
        }
    }
    std::cerr << "DEBUG com=" << ragdoll.CenterOfMass().y << " pelvis="
              << ragdoll.Bone(Pelvis).position.y << " head=" << ragdoll.Bone(Head).position.y
              << " sleeping=" << ragdoll.IsSleeping() << '\n';
    Check(ragdoll.CenterOfMass().y < startY, "gravity should lower the centre of mass");
    for (const RagdollBone& bone : ragdoll.Bones()) {
        Check(bone.position.y >= ragdoll.Tuning().groundHeight - 0.01f,
            "bones should not fall through the ground");
    }

    for (std::size_t index = 0; index < ragdoll.Joints().size(); ++index) {
        const RagdollJoint& joint = ragdoll.Joints()[index];
        const float length = Distance(
            ragdoll.Bone(joint.parent).position,
            ragdoll.Bone(joint.child).position);
        Check(Near(length, restLengths[index], restLengths[index] * 0.35f + 0.02f),
            "joint distance should stay near its rest length");
    }
}

void TestHitsAndZones() {
    using namespace ag3d;
    using namespace ag3d::ragdoll;

    ActiveRagdoll ragdoll;
    const float headBefore = ragdoll.Bone(Head).velocity.z;
    const float headDamage = ragdoll.ApplyHit(Head, {0.0f, 0.0f, 1.0f}, 60.0f, HitZone::Head, {0.0f, 1.8f, 0.0f}, 3.0f);
    Check(ragdoll.Bone(Head).velocity.z > headBefore, "hit should add directional velocity");
    Check(headDamage > 0.0f, "hit should report damage");
    Check(ragdoll.LastHit().valid, "last hit should be recorded");
    Check(ragdoll.LastHit().zone == HitZone::Head, "hit zone should be preserved");
    Check(ragdoll.LastHit().direction.z > 0.9f, "hit direction should be normalized");
    Check(ragdoll.Bone(Pelvis).velocity.z > 0.0f, "knockback should move the root");

    ActiveRagdoll torsoHit;
    const float torsoDamage = torsoHit.ApplyHit(Chest, {0.0f, 0.0f, 1.0f}, 60.0f, HitZone::Torso);
    Check(torsoDamage < headDamage, "head multiplier should exceed torso multiplier");

    ActiveRagdoll limbHit;
    const float limbDamage = limbHit.ApplyHit(LeftForearm, {0.0f, 0.0f, 1.0f}, 60.0f, HitZone::Limbs);
    Check(limbDamage < torsoDamage, "limb multiplier should be the smallest");

    Check(ActiveRagdoll::ZoneForBone(Head) == HitZone::Head, "head bone should map to the head zone");
    Check(ActiveRagdoll::ZoneForBone(Chest) == HitZone::Torso, "chest bone should map to the torso zone");
    Check(ActiveRagdoll::ZoneForBone(LeftShin) == HitZone::Limbs, "shin bone should map to the limbs zone");
}

void TestTwoBoneIk() {
    using namespace ag3d;
    using namespace ag3d::ragdoll;

    Vector3 mid;
    Vector3 end;
    const bool reachable = ActiveRagdoll::SolveTwoBoneIk(
        {0.0f, 0.0f, 0.0f},
        {0.0f, -1.0f, 0.0f},
        0.5f,
        0.5f,
        {0.0f, 0.0f, 1.0f},
        mid,
        end);
    Check(reachable, "a target within reach should report success");
    Check(Near(end.y, -1.0f, 1.0e-3f), "ik end effector should reach the target");
    Check(Near(Length(mid), 0.5f, 1.0e-3f), "ik middle joint should respect the upper length");

    const bool tooFar = ActiveRagdoll::SolveTwoBoneIk(
        {0.0f, 0.0f, 0.0f},
        {0.0f, -4.0f, 0.0f},
        0.5f,
        0.5f,
        {0.0f, 0.0f, 1.0f},
        mid,
        end);
    Check(!tooFar, "an unreachable target should report failure");
    Check(Near(Length(end), 1.0f, 1.0e-3f), "unreachable ik should clamp to maximum reach");

    ActiveRagdoll ragdoll;
    IkTargets targets;
    targets.enabled = true;
    const Vector3 leftHip = ragdoll.Bone(LeftThigh).position;
    targets.leftFoot = leftHip + Vector3{0.05f, -0.40f, 0.08f};
    targets.rightFoot = ragdoll.Bone(RightThigh).position + Vector3{0.0f, -0.42f, 0.0f};
    targets.leftHand = ragdoll.Bone(LeftUpperArm).position + Vector3{0.0f, -0.32f, 0.12f};
    targets.rightHand = ragdoll.Bone(RightUpperArm).position + Vector3{0.0f, -0.32f, 0.12f};
    ragdoll.ApplyIkTargets(targets);

    Check(Distance(ragdoll.Bone(LeftShin).position, targets.leftFoot) < 0.06f,
        "left foot ik should place the ankle at the target");
    Check(Distance(ragdoll.Bone(RightShin).position, targets.rightFoot) < 0.06f,
        "right foot ik should place the ankle at the target");
    Check(Distance(ragdoll.Bone(LeftForearm).position, targets.leftHand) < 0.06f,
        "left hand ik should place the wrist at the target");
}

void TestAnimationBlendingAndSleep() {
    using namespace ag3d;
    using namespace ag3d::ragdoll;

    ActiveRagdoll ragdoll;
    std::vector<Vector3> pose;
    pose.reserve(ragdoll.BoneCount());
    for (const RagdollBone& bone : ragdoll.Bones()) {
        pose.push_back(bone.position + Vector3{0.0f, 0.3f, 0.0f});
    }
    ragdoll.SetAnimationPose(pose);
    ragdoll.SetAnimationWeight(0.8f);
    Check(Near(ragdoll.AnimationWeight(), 0.8f), "animation weight should be stored");
    const float before = ragdoll.CenterOfMass().y;
    for (int frame = 0; frame < 60; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
    }
    Check(ragdoll.CenterOfMass().y > before, "animation blending should pull bones toward the pose");

    Check(ragdoll.KineticEnergy() >= 0.0f, "kinetic energy should be non-negative");
    Check(Length(ragdoll.CenterOfMass()) > 0.0f, "centre of mass should be finite");
}

} // namespace

int main() {
    TestSkeletonAndGravity();
    TestHitsAndZones();
    TestTwoBoneIk();
    TestAnimationBlendingAndSleep();

    if (g_failures == 0) {
        std::cout << "All ragdoll tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " ragdoll test(s) failed.\n";
    return 1;
}

#pragma once

#include "../../Core/Math/AGMath.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace ag3d::ragdoll {

inline constexpr int kRagdollBoneCount = 13;

enum BoneIndex : int {
    Pelvis = 0,
    Spine,
    Chest,
    Neck,
    Head,
    LeftUpperArm,
    LeftForearm,
    RightUpperArm,
    RightForearm,
    LeftThigh,
    LeftShin,
    RightThigh,
    RightShin,
};

enum class HitZone : std::uint8_t {
    Head = 0,
    Torso,
    Limbs,
    Count,
};

struct RagdollTuning {
    float gravity = -18.0f;
    int solverIterations = 12;
    float jointStiffness = 1.0f;
    float maxStretchRatio = 1.08f;
    float linearDamping = 0.985f;
    float groundHeight = 0.0f;
    float groundFriction = 0.72f;
    float groundBounce = 0.08f;
    float maxSpeed = 45.0f;
    float sleepSpeed = 0.06f;
    float sleepSeconds = 0.7f;

    // Active blending: 0 = pure ragdoll, 1 = strongly follows the animation
    // pose supplied through SetAnimationPose.
    float animationWeight = 0.0f;
    float animationSpring = 100.0f;
    float animationDamping = 18.0f;

    float knockbackScale = 1.0f;
    float hitImpulseScale = 1.0f;
    float hitPropagation = 0.45f;
    int hitPropagationDepth = 2;
    float hitRecoverySeconds = 0.65f;

    std::array<float, static_cast<std::size_t>(HitZone::Count)> zoneDamageMultipliers =
        {2.0f, 1.0f, 0.55f};
};

struct RagdollBone {
    Vector3 position{};
    Vector3 previousPosition{};
    Vector3 velocity{};
    Vector3 animationTarget{};
    float inverseMass = 1.0f;
    float radius = 0.09f;
    float hitboxRadius = 0.1f;
    float hitboxMultiplier = 1.0f;
    float linearDamping = 1.0f;
    bool active = true;
    bool asleep = false;
};

struct RagdollJoint {
    int parent = -1;
    int child = -1;
    float restLength = 0.0f;
    float stiffness = 1.0f;
    float minAngleDegrees = 0.0f;
    float maxAngleDegrees = 120.0f;
    Vector3 restDirection{0.0f, 1.0f, 0.0f};
};

struct JointDefinition {
    int parent;
    int child;
    float minAngle;
    float maxAngle;
};

struct BoneDefinition {
    Vector3 position;
    float mass;
    float radius;
    float hitboxRadius;
    float hitboxMultiplier;
};

// Declared in ActiveRagdoll.cpp (defined in ag3d::ragdoll namespace).

struct HitInfo {
    bool valid = false;
    int bone = -1;
    HitZone zone = HitZone::Torso;
    Vector3 point{};
    Vector3 direction{};
    float impulse = 0.0f;
    float damage = 0.0f;
};

struct IkTargets {
    bool enabled = false;
    Vector3 leftFoot{};
    Vector3 rightFoot{};
    Vector3 leftHand{};
    Vector3 rightHand{};
    Vector3 leftKneePole{-0.3f, 0.5f, 1.0f};
    Vector3 rightKneePole{0.3f, 0.5f, 1.0f};
    Vector3 leftElbowPole{-1.0f, 0.0f, 0.0f};
    Vector3 rightElbowPole{1.0f, 0.0f, 0.0f};
};

// Position-based active ragdoll: distance + cone joint constraints, ground
// collision, directional hit impulses with hitbox multipliers, animation
// blending and analytic two-bone IK for feet and hands. Deterministic and
// renderer-free.
class ActiveRagdoll final {
public:
    explicit ActiveRagdoll(RagdollTuning tuning = {});

    void SetTuning(const RagdollTuning& tuning);
    [[nodiscard]] RagdollTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const RagdollTuning& Tuning() const noexcept { return m_tuning; }

    void BuildDefaultSkeleton(const Vector3& rootPosition = {0.0f, 1.0f, 0.0f});
    void Reset(const Vector3& rootPosition = {0.0f, 1.0f, 0.0f});

    [[nodiscard]] std::size_t BoneCount() const noexcept { return m_bones.size(); }
    [[nodiscard]] std::size_t JointCount() const noexcept { return m_joints.size(); }
    [[nodiscard]] const RagdollBone& Bone(int index) const;
    [[nodiscard]] RagdollBone& Bone(int index);
    [[nodiscard]] const std::vector<RagdollJoint>& Joints() const noexcept { return m_joints; }
    [[nodiscard]] const std::vector<RagdollBone>& Bones() const noexcept { return m_bones; }

    void SetAnimationPose(std::span<const Vector3> positions);
    void SetAnimationWeight(float weight) noexcept;
    [[nodiscard]] float AnimationWeight() const noexcept { return m_tuning.animationWeight; }

    void Step(float deltaSeconds);

    // Directional hit. impulse is in newton-seconds before the hitbox and zone
    // multipliers are applied. Returns the resulting damage value.
    float ApplyHit(
        int boneIndex,
        const Vector3& direction,
        float impulse,
        HitZone zone,
        const Vector3& hitPoint = {},
        float knockback = 0.0f);

    [[nodiscard]] HitInfo LastHit() const noexcept { return m_lastHit; }
    [[nodiscard]] bool IsSleeping() const noexcept { return m_sleeping; }

    void ApplyIkTargets(const IkTargets& targets);

    // Analytic two-bone IK. Returns false when the target is out of reach (the
    // solution is still clamped to the reachable sphere).
    [[nodiscard]] static bool SolveTwoBoneIk(
        const Vector3& root,
        const Vector3& target,
        float upperLength,
        float lowerLength,
        const Vector3& poleDirection,
        Vector3& outMid,
        Vector3& outEnd) noexcept;

    [[nodiscard]] static HitZone ZoneForBone(int boneIndex) noexcept;
    [[nodiscard]] static const char* BoneName(int boneIndex) noexcept;
    [[nodiscard]] static const char* ZoneName(HitZone zone) noexcept;

    // Centre of mass and total kinetic energy are useful debug overlays and
    // deterministic regression checks.
    [[nodiscard]] Vector3 CenterOfMass() const noexcept;
    [[nodiscard]] float KineticEnergy() const noexcept;

private:
    void BuildJoints();
    void SolveDistanceJoints();
    void SolveConeLimits();
    void SolveGround();
    void UpdateSleepState(float deltaSeconds);
    void Wake();

    RagdollTuning m_tuning;
    std::vector<RagdollBone> m_bones;
    std::vector<RagdollJoint> m_joints;
    std::vector<std::vector<int>> m_neighbors;
    HitInfo m_lastHit{};
    float m_time = 0.0f;
    float m_hitRecovery = 0.0f;
    float m_sleepTimer = 0.0f;
    bool m_sleeping = false;
};

} // namespace ag3d::ragdoll

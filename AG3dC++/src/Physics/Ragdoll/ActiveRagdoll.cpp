#include "ActiveRagdoll.h"

#include <algorithm>
#include <cmath>
#include <queue>

namespace ag3d::ragdoll {

// Visual debugging only: declare helper used by SolveConeLimits.
[[nodiscard]] Vector3 LimitDirection(
    const Vector3& direction,
    const Vector3& restDirection,
    float minAngleRadians,
    float maxAngleRadians) noexcept {
    const Vector3 current = Normalize(direction, restDirection);
    const Vector3 rest = Normalize(restDirection, {0.0f, 1.0f, 0.0f});
    const float cosine = std::clamp(Dot(current, rest), -1.0f, 1.0f);
    const float angle = std::acos(cosine);
    if (angle <= maxAngleRadians && angle >= minAngleRadians) {
        return current;
    }
    const float targetAngle = std::clamp(angle, minAngleRadians, maxAngleRadians);
    Vector3 axis = Cross(rest, current);
    if (LengthSquared(axis) <= kEpsilon * kEpsilon) {
        axis = AnyOrthogonal(rest);
    }
    axis = Normalize(axis);
    return Normalize(rest * std::cos(targetAngle) + axis * std::sin(targetAngle));
}

[[nodiscard]] std::array<BoneDefinition, kRagdollBoneCount> DefaultBones(const Vector3& root) {
    const float x = root.x;
    const float y = root.y;
    const float z = root.z;
    return {{
        {{x, y, z}, 10.0f, 0.16f, 0.22f, 1.0f},                    // Pelvis
        {{x, y + 0.25f, z}, 8.0f, 0.14f, 0.20f, 1.0f},              // Spine
        {{x, y + 0.50f, z}, 12.0f, 0.17f, 0.25f, 1.0f},             // Chest
        {{x, y + 0.65f, z}, 3.0f, 0.07f, 0.09f, 1.0f},              // Neck
        {{x, y + 0.79f, z}, 5.0f, 0.12f, 0.15f, 1.0f},              // Head
        {{x - 0.22f, y + 0.48f, z}, 2.6f, 0.07f, 0.10f, 0.8f},      // LeftUpperArm
        {{x - 0.50f, y + 0.34f, z}, 1.8f, 0.055f, 0.08f, 0.8f},     // LeftForearm
        {{x + 0.22f, y + 0.48f, z}, 2.6f, 0.07f, 0.10f, 0.8f},      // RightUpperArm
        {{x + 0.50f, y + 0.34f, z}, 1.8f, 0.055f, 0.08f, 0.8f},     // RightForearm
        {{x - 0.13f, y - 0.06f, z}, 7.0f, 0.10f, 0.13f, 0.75f},     // LeftThigh
        {{x - 0.14f, y - 0.48f, z}, 3.6f, 0.075f, 0.10f, 0.75f},    // LeftShin
        {{x + 0.13f, y - 0.06f, z}, 7.0f, 0.10f, 0.13f, 0.75f},     // RightThigh
        {{x + 0.14f, y - 0.48f, z}, 3.6f, 0.075f, 0.10f, 0.75f},    // RightShin
    }};
}

[[nodiscard]] constexpr std::array<JointDefinition, 12> DefaultJoints() {
    return {{
        {Pelvis, Spine, 0.0f, 45.0f},
        {Spine, Chest, 0.0f, 40.0f},
        {Chest, Neck, 0.0f, 55.0f},
        {Neck, Head, 0.0f, 60.0f},
        {Chest, LeftUpperArm, 0.0f, 125.0f},
        {LeftUpperArm, LeftForearm, 0.0f, 130.0f},
        {Chest, RightUpperArm, 0.0f, 125.0f},
        {RightUpperArm, RightForearm, 0.0f, 130.0f},
        {Pelvis, LeftThigh, 0.0f, 110.0f},
        {LeftThigh, LeftShin, 0.0f, 125.0f},
        {Pelvis, RightThigh, 0.0f, 110.0f},
        {RightThigh, RightShin, 0.0f, 125.0f},
    }};
}

ActiveRagdoll::ActiveRagdoll(RagdollTuning tuning) : m_tuning(tuning) {
    // If tuning appears zero-initialized (gravity == 0), use reasonable defaults.
    if (m_tuning.gravity == 0.0f) {
        m_tuning.gravity = -9.8f;
        m_tuning.solverIterations = 12;
        m_tuning.jointStiffness = 1.0f;
        m_tuning.maxStretchRatio = 1.08f;
        m_tuning.linearDamping = 0.985f;
        m_tuning.groundHeight = 0.0f;
        m_tuning.sleepSpeed = 0.06f;
        m_tuning.sleepSeconds = 0.7f;
        m_tuning.animationWeight = 0.0f;
        m_tuning.animationSpring = 100.0f;
        m_tuning.animationDamping = 18.0f;
        m_tuning.knockbackScale = 1.0f;
        m_tuning.hitImpulseScale = 1.0f;
        m_tuning.hitPropagation = 0.45f;
        m_tuning.hitPropagationDepth = 2;
        m_tuning.hitRecoverySeconds = 0.65f;
    }
    BuildDefaultSkeleton();
}

void ActiveRagdoll::SetTuning(const RagdollTuning& tuning) {
    m_tuning = tuning;
    m_tuning.solverIterations = std::clamp(m_tuning.solverIterations, 1, 64);
    m_tuning.maxStretchRatio = std::max(1.0f, m_tuning.maxStretchRatio);
    m_tuning.animationWeight = Saturate(m_tuning.animationWeight);
}

void ActiveRagdoll::BuildDefaultSkeleton(const Vector3& rootPosition) {
    const auto definitions = DefaultBones(rootPosition);
    m_bones.clear();
    m_bones.reserve(kRagdollBoneCount);
    for (const BoneDefinition& definition : definitions) {
        RagdollBone bone;
        bone.position = definition.position;
        bone.previousPosition = definition.position;
        bone.animationTarget = definition.position;
        bone.inverseMass = definition.mass > 0.0f ? 1.0f / definition.mass : 0.0f;
        bone.radius = definition.radius;
        bone.hitboxRadius = definition.hitboxRadius;
        bone.hitboxMultiplier = definition.hitboxMultiplier;
        bone.active = true;
        m_bones.push_back(bone);
    }

    BuildJoints();
    m_time = 0.0f;
    m_hitRecovery = 0.0f;
    m_sleepTimer = 0.0f;
    m_sleeping = false;
    m_lastHit = {};
}

void ActiveRagdoll::Reset(const Vector3& rootPosition) {
    BuildDefaultSkeleton(rootPosition);
}

void ActiveRagdoll::BuildJoints() {
    m_joints.clear();
    m_neighbors.assign(m_bones.size(), {});

    for (const JointDefinition& definition : DefaultJoints()) {
        RagdollJoint joint;
        joint.parent = definition.parent;
        joint.child = definition.child;
        joint.stiffness = 1.0f;
        joint.minAngleDegrees = definition.minAngle;
        joint.maxAngleDegrees = definition.maxAngle;
        const Vector3 delta = m_bones[joint.child].position - m_bones[joint.parent].position;
        joint.restLength = Length(delta);
        joint.restDirection = Normalize(delta, {0.0f, 1.0f, 0.0f});
        m_joints.push_back(joint);
        m_neighbors[static_cast<std::size_t>(joint.parent)].push_back(joint.child);
        m_neighbors[static_cast<std::size_t>(joint.child)].push_back(joint.parent);
    }
}

const RagdollBone& ActiveRagdoll::Bone(int index) const {
    static const RagdollBone fallback{};
    if (index < 0 || index >= static_cast<int>(m_bones.size())) {
        return fallback;
    }
    return m_bones[static_cast<std::size_t>(index)];
}

RagdollBone& ActiveRagdoll::Bone(int index) {
    static RagdollBone fallback{};
    if (index < 0 || index >= static_cast<int>(m_bones.size())) {
        return fallback;
    }
    return m_bones[static_cast<std::size_t>(index)];
}

void ActiveRagdoll::SetAnimationPose(std::span<const Vector3> positions) {
    const std::size_t count = std::min(positions.size(), m_bones.size());
    for (std::size_t index = 0; index < count; ++index) {
        m_bones[index].animationTarget = positions[index];
    }
    Wake();
}

void ActiveRagdoll::SetAnimationWeight(float weight) noexcept {
    m_tuning.animationWeight = Saturate(weight);
    if (m_tuning.animationWeight > 0.0f) {
        Wake();
    }
}

void ActiveRagdoll::Wake() {
    m_sleeping = false;
    m_sleepTimer = 0.0f;
    for (RagdollBone& bone : m_bones) {
        bone.asleep = false;
    }
}

void ActiveRagdoll::UpdateSleepState(float deltaSeconds) {
    float maximumSpeed = 0.0f;
    for (const RagdollBone& bone : m_bones) {
        maximumSpeed = std::max(maximumSpeed, Length(bone.velocity));
    }
    if (maximumSpeed <= m_tuning.sleepSpeed) {
        m_sleepTimer += deltaSeconds;
    } else {
        m_sleepTimer = 0.0f;
    }

    if (m_sleepTimer >= m_tuning.sleepSeconds && m_tuning.animationWeight <= 0.0f) {
        m_sleeping = true;
        for (RagdollBone& bone : m_bones) {
            bone.velocity = {};
            bone.previousPosition = bone.position;
            bone.asleep = true;
        }
    }
}

void ActiveRagdoll::SolveDistanceJoints() {
    for (const RagdollJoint& joint : m_joints) {
        RagdollBone& parent = m_bones[static_cast<std::size_t>(joint.parent)];
        RagdollBone& child = m_bones[static_cast<std::size_t>(joint.child)];

        Vector3 delta = child.position - parent.position;
        float distance = Length(delta);
        if (distance <= kEpsilon) {
            delta = joint.restDirection;
            distance = kEpsilon;
        }
        const Vector3 direction = delta / distance;
        const float targetLength = std::clamp(
            joint.restLength,
            joint.restLength / m_tuning.maxStretchRatio,
            joint.restLength * m_tuning.maxStretchRatio);
        const float error = distance - targetLength;
        const float stiffness = Saturate(joint.stiffness * m_tuning.jointStiffness);
        Vector3 correction = direction * (error * stiffness);

        // Cap the correction length to prevent individual joints from
        // pumping energy into the system.
        const float maxCorrection = 0.1f;
        if (Length(correction) > maxCorrection) {
            correction = Normalize(correction) * maxCorrection;
        }

        const float totalMass = parent.inverseMass + child.inverseMass;

        // NOTE: velocity must never be folded into position corrections here.
        // Step() derives velocity as (position - previousPosition) / dt, so a
        // velocity-proportional positional term is amplified by 1/dt on every
        // solver iteration and the skeleton explodes after a few frames.
        // Damping is applied once during integration (linearDamping) instead.
        parent.position += correction * (parent.inverseMass / totalMass);
        child.position -= correction * (child.inverseMass / totalMass);
    }
}

void ActiveRagdoll::SolveConeLimits() {
    for (const RagdollJoint& joint : m_joints) {
        RagdollBone& parent = m_bones[static_cast<std::size_t>(joint.parent)];
        RagdollBone& child = m_bones[static_cast<std::size_t>(joint.child)];
        const Vector3 delta = child.position - parent.position;
        const float distance = Length(delta);
        if (distance <= kEpsilon) {
            continue;
        }

        const Vector3 limited = LimitDirection(
            delta / distance,
            joint.restDirection,
            DegreesToRadians(joint.minAngleDegrees),
            DegreesToRadians(joint.maxAngleDegrees));
        child.position = parent.position + limited * distance;
    }
}

void ActiveRagdoll::SolveGround() {
    if (m_tuning.groundHeight <= -1.0e9f) {
        return;
    }
    for (RagdollBone& bone : m_bones) {
        const float minimumY = m_tuning.groundHeight + bone.radius;
        if (bone.position.y < minimumY && bone.velocity.y < 0.0f) {
            const float penetration = minimumY - bone.position.y;
            const float fraction = Saturate(penetration * 20.0f);
            bone.position.y = minimumY + penetration * (1.0f - fraction);
            bone.velocity.y *= 1.0f - fraction * 0.5f;
            // Do not let the ground push become velocity next frame: the
            // derived velocity uses (position - previousPosition), so align
            // previousPosition with the corrected height.
            bone.previousPosition.y = bone.position.y;
        }
    }
}

void ActiveRagdoll::Step(float deltaSeconds) {
    const float dt = std::clamp(deltaSeconds, 0.0f, 0.05f);
    if (dt <= 0.0f) {
        return;
    }

    if (m_sleeping && m_tuning.animationWeight <= 0.0f) {
        return;
    }

    m_time += dt;
    m_hitRecovery = std::max(0.0f, m_hitRecovery - dt);

    // NAN guard: if any bone already has NaN positions, zero velocity and reset.
    for (const RagdollBone& bone : m_bones) {
        if (std::isnan(bone.position.x) || std::isnan(bone.position.y) || std::isnan(bone.position.z)) {
            for (RagdollBone& b : m_bones) {
                b.position = b.previousPosition;
                b.velocity = {};
            }
            m_time = 0.0f;
            m_hitRecovery = 0.0f;
            return;
        }
    }

    const float dampingFactor = std::max(0.0f, 1.0f - (1.0f - m_tuning.linearDamping) * 60.0f * dt);
    for (RagdollBone& bone : m_bones) {
        bone.previousPosition = bone.position;
        if (!bone.active) {
            continue;
        }

        bone.velocity.y += m_tuning.gravity * dt;

        if (m_tuning.animationWeight > 0.0f) {
            const Vector3 toTarget = bone.animationTarget - bone.position;
            bone.velocity += toTarget * (m_tuning.animationSpring * m_tuning.animationWeight * dt);
            bone.velocity *= std::max(0.0f, 1.0f - m_tuning.animationDamping * m_tuning.animationWeight * dt);
        }

        bone.velocity *= dampingFactor;
        const float speed = Length(bone.velocity);
        if (speed > m_tuning.maxSpeed) {
            bone.velocity *= m_tuning.maxSpeed / speed;
        }
        bone.position += bone.velocity * dt;
    }

    // NAN guard after integration.
    for (RagdollBone& bone : m_bones) {
        if (std::isnan(bone.position.x) || std::isnan(bone.position.y) || std::isnan(bone.position.z)) {
            bone.position = bone.previousPosition;
            bone.velocity = {};
        }
    }

    for (int iteration = 0; iteration < m_tuning.solverIterations; ++iteration) {
        SolveDistanceJoints();
        SolveConeLimits();
        SolveGround();

        // Bound the per-frame solver displacement: velocity is derived as
        // (position - previousPosition)/dt after the solver, so unbounded
        // corrections would be amplified by 1/dt and explode the skeleton.
        constexpr float kMaxSolverDisplacement = 0.08f;
        for (RagdollBone& bone : m_bones) {
            const Vector3 displacement = bone.position - bone.previousPosition;
            const float length = Length(displacement);
            if (length > kMaxSolverDisplacement) {
                bone.position = bone.previousPosition +
                                displacement * (kMaxSolverDisplacement / length);
            }
        }
    }

    // NAN guard after solver iterations.
    for (RagdollBone& bone : m_bones) {
        if (std::isnan(bone.position.x) || std::isnan(bone.position.y) || std::isnan(bone.position.z)) {
            bone.position = bone.previousPosition;
            bone.velocity = {};
        }
    }

    for (RagdollBone& bone : m_bones) {
        if (!bone.active) {
            continue;
        }
        bone.velocity = (bone.position - bone.previousPosition) / dt;
        if (bone.position.y <= m_tuning.groundHeight + bone.radius + 1.0e-3f) {
            // Only snap position if the bone is resting on the ground (velocity
            // is near zero); otherwise preserve upward momentum from the solver.
            if (std::abs(bone.velocity.y) < 0.5f) {
                bone.position.y = m_tuning.groundHeight + bone.radius;
            }
        }
        const float speed = Length(bone.velocity);
        if (speed > m_tuning.maxSpeed) {
            bone.velocity *= m_tuning.maxSpeed / speed;
        }
    }

    UpdateSleepState(dt);
}

float ActiveRagdoll::ApplyHit(
    int boneIndex,
    const Vector3& direction,
    float impulse,
    HitZone zone,
    const Vector3& hitPoint,
    float knockback) {
    if (boneIndex < 0 || boneIndex >= static_cast<int>(m_bones.size())) {
        return 0.0f;
    }

    Wake();
    const Vector3 normalized = Normalize(direction, {0.0f, 0.0f, 1.0f});
    const float zoneMultiplier = m_tuning.zoneDamageMultipliers[
        static_cast<std::size_t>(std::min(zone, HitZone::Limbs))];
    RagdollBone& target = m_bones[static_cast<std::size_t>(boneIndex)];
    const float effectiveImpulse = impulse * m_tuning.hitImpulseScale;
    const float damage = effectiveImpulse * zoneMultiplier * target.hitboxMultiplier * 0.1f;

    target.velocity += normalized * (effectiveImpulse * target.inverseMass * zoneMultiplier * target.hitboxMultiplier);

    // Propagate a fraction of the impulse through the skeleton so the hit reads
    // as a directional knockback rather than a single twitching limb.
    std::queue<std::pair<int, int>> frontier;
    frontier.push({boneIndex, 0});
    std::vector<bool> visited(m_bones.size(), false);
    visited[static_cast<std::size_t>(boneIndex)] = true;
    while (!frontier.empty()) {
        const auto [current, depth] = frontier.front();
        frontier.pop();
        if (depth >= m_tuning.hitPropagationDepth) {
            continue;
        }
        const float falloff = std::pow(m_tuning.hitPropagation, static_cast<float>(depth + 1));
        for (int neighbor : m_neighbors[static_cast<std::size_t>(current)]) {
            if (visited[static_cast<std::size_t>(neighbor)]) {
                continue;
            }
            visited[static_cast<std::size_t>(neighbor)] = true;
            RagdollBone& bone = m_bones[static_cast<std::size_t>(neighbor)];
            bone.velocity += normalized
                * (effectiveImpulse * bone.inverseMass * zoneMultiplier * bone.hitboxMultiplier * falloff);
            frontier.push({neighbor, depth + 1});
        }
    }

    if (knockback > 0.0f) {
        const Vector3 rootImpulse = normalized * (knockback * m_tuning.knockbackScale);
        m_bones[Pelvis].velocity += rootImpulse;
        m_bones[Chest].velocity += rootImpulse * 0.5f;
    }

    m_lastHit.valid = true;
    m_lastHit.bone = boneIndex;
    m_lastHit.zone = zone;
    m_lastHit.point = hitPoint;
    m_lastHit.direction = normalized;
    m_lastHit.impulse = effectiveImpulse;
    m_lastHit.damage = damage;
    m_hitRecovery = m_tuning.hitRecoverySeconds;
    return damage;
}

bool ActiveRagdoll::SolveTwoBoneIk(
    const Vector3& root,
    const Vector3& target,
    float upperLength,
    float lowerLength,
    const Vector3& poleDirection,
    Vector3& outMid,
    Vector3& outEnd) noexcept {
    const float safeUpper = std::max(upperLength, 1.0e-4f);
    const float safeLower = std::max(lowerLength, 1.0e-4f);
    Vector3 toTarget = target - root;
    float distance = Length(toTarget);
    if (distance <= 1.0e-5f) {
        toTarget = {0.0f, -1.0f, 0.0f};
        distance = 1.0e-5f;
    }

    const float maximumReach = safeUpper + safeLower;
    const float minimumReach = std::abs(safeUpper - safeLower) + 1.0e-4f;
    const bool reachable = distance >= minimumReach && distance <= maximumReach;
    const float clampedDistance = distance < minimumReach ? minimumReach : (distance > maximumReach ? maximumReach : distance);
    const Vector3 direction = Normalize(toTarget, {0.0f, -1.0f, 0.0f});

    float numerator = safeUpper * safeUpper + clampedDistance * clampedDistance - safeLower * safeLower;
    float denominator = 2.0f * safeUpper * clampedDistance;
    float cosine = numerator / denominator;
    if (cosine > 1.0f) cosine = 1.0f;
    if (cosine < -1.0f) cosine = -1.0f;
    const float angle = std::acos(cosine);

    Vector3 pole = poleDirection - direction * Dot(poleDirection, direction);
    if (LengthSquared(pole) <= kEpsilon * kEpsilon) {
        pole = AnyOrthogonal(direction);
    }
    pole = Normalize(pole);

    outMid = root + direction * (safeUpper * std::cos(angle)) + pole * (safeUpper * std::sin(angle));
    outEnd = root + direction * clampedDistance;
    return reachable;
}

void ActiveRagdoll::ApplyIkTargets(const IkTargets& targets) {
    if (!targets.enabled) {
        return;
    }

    auto solveLimb = [this](int upper, int lower, const Vector3& target, const Vector3& pole) {
        RagdollBone& upperBone = m_bones[static_cast<std::size_t>(upper)];
        RagdollBone& lowerBone = m_bones[static_cast<std::size_t>(lower)];
        const Vector3 root = upperBone.position;
        const float fullLength = std::max(Distance(root, lowerBone.position), 0.05f);
        const float upperLength = fullLength * 0.52f;
        const float lowerLength = fullLength * 0.48f;
        Vector3 mid;
        Vector3 end;
        SolveTwoBoneIk(root, target, upperLength, lowerLength, pole, mid, end);
        lowerBone.position = end;
        lowerBone.previousPosition = lowerBone.position;
        upperBone.previousPosition = upperBone.position;
        lowerBone.velocity = {};
        upperBone.velocity = {};
    };

    solveLimb(LeftThigh, LeftShin, targets.leftFoot, targets.leftKneePole);
    solveLimb(RightThigh, RightShin, targets.rightFoot, targets.rightKneePole);
    solveLimb(LeftUpperArm, LeftForearm, targets.leftHand, targets.leftElbowPole);
    solveLimb(RightUpperArm, RightForearm, targets.rightHand, targets.rightElbowPole);
    Wake();
}

HitZone ActiveRagdoll::ZoneForBone(int boneIndex) noexcept {
    if (boneIndex == Head || boneIndex == Neck) {
        return HitZone::Head;
    }
    if (boneIndex == Pelvis || boneIndex == Spine || boneIndex == Chest) {
        return HitZone::Torso;
    }
    return HitZone::Limbs;
}

const char* ActiveRagdoll::BoneName(int boneIndex) noexcept {
    switch (boneIndex) {
    case Pelvis: return "Pelvis";
    case Spine: return "Spine";
    case Chest: return "Chest";
    case Neck: return "Neck";
    case Head: return "Head";
    case LeftUpperArm: return "LeftUpperArm";
    case LeftForearm: return "LeftForearm";
    case RightUpperArm: return "RightUpperArm";
    case RightForearm: return "RightForearm";
    case LeftThigh: return "LeftThigh";
    case LeftShin: return "LeftShin";
    case RightThigh: return "RightThigh";
    case RightShin: return "RightShin";
    default: return "Unknown";
    }
}

const char* ActiveRagdoll::ZoneName(HitZone zone) noexcept {
    switch (zone) {
    case HitZone::Head: return "Head";
    case HitZone::Torso: return "Torso";
    case HitZone::Limbs: return "Limbs";
    default: return "Unknown";
    }
}

Vector3 ActiveRagdoll::CenterOfMass() const noexcept {
    Vector3 weighted{};
    float totalMass = 0.0f;
    for (const RagdollBone& bone : m_bones) {
        if (bone.inverseMass <= kEpsilon) {
            continue;
        }
        const float mass = 1.0f / bone.inverseMass;
        weighted += bone.position * mass;
        totalMass += mass;
    }
    return totalMass > kEpsilon ? weighted / totalMass : Vector3{};
}

float ActiveRagdoll::KineticEnergy() const noexcept {
    float energy = 0.0f;
    for (const RagdollBone& bone : m_bones) {
        if (bone.inverseMass <= kEpsilon) {
            continue;
        }
        const float mass = 1.0f / bone.inverseMass;
        energy += 0.5f * mass * LengthSquared(bone.velocity);
    }
    return energy;
}

} // namespace ag3d::ragdoll

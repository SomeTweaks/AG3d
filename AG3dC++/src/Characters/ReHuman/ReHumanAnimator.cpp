#include "ReHumanAnimator.h"

#include <algorithm>
#include <cmath>

namespace ag3d::rehuman {
namespace {

[[nodiscard]] Quat RotationBetween(const Vector3& from, const Vector3& to) noexcept {
    const Vector3 a = Normalize(from, {0.0f, 1.0f, 0.0f});
    const Vector3 b = Normalize(to, {0.0f, 1.0f, 0.0f});
    const float cosine = std::clamp(Dot(a, b), -1.0f, 1.0f);
    if (cosine > 0.9999f) {
        return Quat::Identity();
    }
    if (cosine < -0.9999f) {
        return Quat::FromAxisAngle(AnyOrthogonal(a), kPi);
    }
    const Vector3 axis = Normalize(Cross(a, b), {1.0f, 0.0f, 0.0f});
    return Quat::FromAxisAngle(axis, std::acos(cosine));
}

[[nodiscard]] float LegPhase(float phase, bool left) noexcept {
    return Wrap(phase + (left ? 0.0f : 0.5f), 1.0f);
}

} // namespace

void ReHumanAnimator::Reset() noexcept {
    m_pose = {};
    m_state = ReHumanAnimState::Idle;
    m_phase = 0.0f;
    m_breathingPhase = 0.0f;
    m_speed = 0.0f;
    m_landTimer = 0.0f;
    m_blinkTimer = 2.8f;
    m_blinkDuration = 0.0f;
    m_hairSway = 0.0f;
    m_clothFlutter = 0.0f;
    m_previousGrounded = true;
    m_forcedState.reset();

    // Per-character deterministic variation: every crowd member seeded from the
    // character descriptor idles, breathes and blinks slightly differently.
    m_pushRecovery = 0.0f;
    m_idleOffset = m_rng.NextRange(-kPi, kPi);
    m_idleSway = m_rng.NextRange(0.85f, 1.15f);
    m_breathingRate = m_rng.NextRange(0.85f, 1.15f);
    m_breathingPhase = m_rng.NextRange(0.0f, kTwoPi);
    m_blinkTimer = m_rng.NextRange(2.0f, 3.5f);
}

const char* ReHumanAnimator::StateName(ReHumanAnimState state) noexcept {
    switch (state) {
    case ReHumanAnimState::Idle: return "Idle";
    case ReHumanAnimState::Walk: return "Walk";
    case ReHumanAnimState::Jog: return "Jog";
    case ReHumanAnimState::Sprint: return "Sprint";
    case ReHumanAnimState::CrouchIdle: return "CrouchIdle";
    case ReHumanAnimState::CrouchWalk: return "CrouchWalk";
    case ReHumanAnimState::Jump: return "Jump";
    case ReHumanAnimState::Fall: return "Fall";
    case ReHumanAnimState::Land: return "Land";
    case ReHumanAnimState::StrafeLeft: return "StrafeLeft";
    case ReHumanAnimState::StrafeRight: return "StrafeRight";
    case ReHumanAnimState::TurnLeft: return "TurnLeft";
    case ReHumanAnimState::TurnRight: return "TurnRight";
    case ReHumanAnimState::Dead: return "Dead";
    case ReHumanAnimState::Fear: return "Fear";
    case ReHumanAnimState::Joy: return "Joy";
    case ReHumanAnimState::Count: break;
    }
    return "Idle";
}

ReHumanAnimState ReHumanAnimator::SelectState(const ReHumanAnimInput& input) const noexcept {
    if (!input.grounded) {
        return input.verticalSpeed > 0.4f ? ReHumanAnimState::Jump : ReHumanAnimState::Fall;
    }
    if (m_landTimer > 0.0f) {
        return ReHumanAnimState::Land;
    }
    // Strong reactions override locomotion: the character freezes into the
    // reaction pose while the intensity is high.
    if (input.fear > 0.5f && input.fear >= input.joy) {
        return ReHumanAnimState::Fear;
    }
    if (input.joy > 0.5f) {
        return ReHumanAnimState::Joy;
    }
    const float speed = m_speed;
    if (input.crouch) {
        return speed > 0.15f ? ReHumanAnimState::CrouchWalk : ReHumanAnimState::CrouchIdle;
    }
    if (std::abs(input.right) > std::max(0.2f, std::abs(input.forward) * 1.15f)
        && speed > 0.1f) {
        return input.right > 0.0f ? ReHumanAnimState::StrafeRight
                                  : ReHumanAnimState::StrafeLeft;
    }
    if (speed < 0.15f && std::abs(input.turnRate) > 0.9f) {
        return input.turnRate > 0.0f ? ReHumanAnimState::TurnRight
                                     : ReHumanAnimState::TurnLeft;
    }
    if (speed > 0.1f && (input.sprint || speed > 7.2f)) {
        return ReHumanAnimState::Sprint;
    }
    if (speed > 4.8f) {
        return ReHumanAnimState::Jog;
    }
    if (speed > 0.1f) {
        return ReHumanAnimState::Walk;
    }
    return ReHumanAnimState::Idle;
}

void ReHumanAnimator::BuildWorld(const ReHumanPose& pose, WorldPose& world) const {
    if (m_skeleton == nullptr) {
        return;
    }
    for (std::size_t index = 0; index < kReHumanBoneCount; ++index) {
        const ReHumanBone bone = static_cast<ReHumanBone>(index);
        const ReHumanBone parent = m_skeleton->Parent(bone);
        const ReHumanBonePose& bonePose = pose.bones[index];
        if (bone == ReHumanBone::Root) {
            world.positions[index] = bonePose.translation;
            world.rotations[index] = bonePose.rotation.Normalized();
            continue;
        }
        const std::size_t parentIndex = BoneIndex(parent);
        const Vector3 local = m_skeleton->RestLocalTranslation(bone) + bonePose.translation;
        world.positions[index] = world.positions[parentIndex]
            + world.rotations[parentIndex].Rotate(local);
        world.rotations[index] = (world.rotations[parentIndex] * bonePose.rotation).Normalized();
    }
}

void ReHumanAnimator::SolveLegIK(ReHumanPose& pose, WorldPose& world, bool left,
                                 const Vector3& target, const Vector3& pole) const {
    if (m_skeleton == nullptr) {
        return;
    }
    const ReHumanBone upper = left ? ReHumanBone::LeftUpperLeg : ReHumanBone::RightUpperLeg;
    const ReHumanBone lower = left ? ReHumanBone::LeftLowerLeg : ReHumanBone::RightLowerLeg;
    const ReHumanBone foot = left ? ReHumanBone::LeftFoot : ReHumanBone::RightFoot;
    const ReHumanBone toe = left ? ReHumanBone::LeftToe : ReHumanBone::RightToe;

    const std::size_t upperIndex = BoneIndex(upper);
    const std::size_t lowerIndex = BoneIndex(lower);
    const std::size_t footIndex = BoneIndex(foot);
    const std::size_t toeIndex = BoneIndex(toe);
    const std::size_t parentIndex = BoneIndex(m_skeleton->Parent(upper));

    const Vector3 root = world.positions[upperIndex];
    const float l1 = m_skeleton->RestLength(upper);
    const float l2 = m_skeleton->RestLength(lower);
    Vector3 toTarget = target - root;
    float distance = Length(toTarget);
    const float minimum = std::abs(l1 - l2) + 0.01f;
    const float maximum = std::max(l1 + l2 - 0.01f, minimum + 0.01f);
    distance = std::clamp(distance, minimum, maximum);
    const Vector3 direction = Normalize(toTarget, {0.0f, -1.0f, 0.0f});
    const float along = (l1 * l1 - l2 * l2 + distance * distance) / (2.0f * distance);
    const float height = std::sqrt(std::max(0.0f, l1 * l1 - along * along));
    const Vector3 poleDirection = Normalize(ProjectOnPlane(pole - root, direction), {0.0f, 0.0f, 1.0f});
    const Vector3 knee = root + direction * along + poleDirection * height;

    const Quat parentRotation = world.rotations[parentIndex];
    const Vector3 desiredUpper = Normalize(knee - root, direction);
    const Quat upperLocal = RotationBetween(
        m_skeleton->RestDirection(upper),
        parentRotation.Conjugate().Rotate(desiredUpper));
    pose.bones[upperIndex].rotation = upperLocal;
    world.rotations[upperIndex] = (parentRotation * upperLocal).Normalized();
    world.positions[upperIndex] = root;

    const Vector3 lowerHead = root
        + world.rotations[upperIndex].Rotate(m_skeleton->RestLocalTranslation(lower));
    world.positions[lowerIndex] = lowerHead;
    const Vector3 desiredLower = Normalize(target - lowerHead, direction);
    const Quat lowerLocal = RotationBetween(
        m_skeleton->RestDirection(lower),
        world.rotations[upperIndex].Conjugate().Rotate(desiredLower));
    pose.bones[lowerIndex].rotation = lowerLocal;
    world.rotations[lowerIndex] = (world.rotations[upperIndex] * lowerLocal).Normalized();

    const Vector3 footHead = lowerHead
        + world.rotations[lowerIndex].Rotate(m_skeleton->RestLocalTranslation(foot));
    world.positions[footIndex] = footHead;

    // Keep the foot roughly level while preserving the ankle position.
    const Vector3 desiredFoot = Normalize({0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f});
    const Quat footLocal = RotationBetween(
        m_skeleton->RestDirection(foot),
        world.rotations[lowerIndex].Conjugate().Rotate(desiredFoot));
    pose.bones[footIndex].rotation = footLocal;
    world.rotations[footIndex] = (world.rotations[lowerIndex] * footLocal).Normalized();
    world.positions[toeIndex] = footHead
        + world.rotations[footIndex].Rotate(m_skeleton->RestLocalTranslation(toe));
}

void ReHumanAnimator::ApplyArmPose(ReHumanPose& pose, bool left, float swing,
                                   float elbow, bool aiming) const {
    const float side = left ? -1.0f : 1.0f;
    const ReHumanBone upper = left ? ReHumanBone::LeftUpperArm : ReHumanBone::RightUpperArm;
    const ReHumanBone lower = left ? ReHumanBone::LeftLowerArm : ReHumanBone::RightLowerArm;
    const ReHumanBone hand = left ? ReHumanBone::LeftHand : ReHumanBone::RightHand;

    if (aiming) {
        pose.bones[BoneIndex(upper)].rotation =
            Quat::FromEuler(1.15f, side * 0.12f, side * 0.10f);
        pose.bones[BoneIndex(lower)].rotation =
            Quat::FromEuler(1.45f, 0.0f, side * 0.05f);
        pose.bones[BoneIndex(hand)].rotation =
            Quat::FromEuler(0.0f, 0.0f, side * 0.18f);
        return;
    }
    pose.bones[BoneIndex(upper)].rotation =
        Quat::FromEuler(swing, 0.0f, side * 0.06f);
    pose.bones[BoneIndex(lower)].rotation =
        Quat::FromEuler(elbow, 0.0f, 0.0f);
    pose.bones[BoneIndex(hand)].rotation =
        Quat::FromEuler(0.0f, 0.0f, side * 0.05f);
}

void ReHumanAnimator::ApplyFingerPose(ReHumanPose& pose, bool left, float curl) const {
    const ReHumanBone fingers[5][3] = {
        {left ? ReHumanBone::LeftThumb01 : ReHumanBone::RightThumb01,
         left ? ReHumanBone::LeftThumb02 : ReHumanBone::RightThumb02,
         left ? ReHumanBone::LeftThumb03 : ReHumanBone::RightThumb03},
        {left ? ReHumanBone::LeftIndex01 : ReHumanBone::RightIndex01,
         left ? ReHumanBone::LeftIndex02 : ReHumanBone::RightIndex02,
         left ? ReHumanBone::LeftIndex03 : ReHumanBone::RightIndex03},
        {left ? ReHumanBone::LeftMiddle01 : ReHumanBone::RightMiddle01,
         left ? ReHumanBone::LeftMiddle02 : ReHumanBone::RightMiddle02,
         left ? ReHumanBone::LeftMiddle03 : ReHumanBone::RightMiddle03},
        {left ? ReHumanBone::LeftRing01 : ReHumanBone::RightRing01,
         left ? ReHumanBone::LeftRing02 : ReHumanBone::RightRing02,
         left ? ReHumanBone::LeftRing03 : ReHumanBone::RightRing03},
        {left ? ReHumanBone::LeftPinky01 : ReHumanBone::RightPinky01,
         left ? ReHumanBone::LeftPinky02 : ReHumanBone::RightPinky02,
         left ? ReHumanBone::LeftPinky03 : ReHumanBone::RightPinky03},
    };
    for (int finger = 0; finger < 5; ++finger) {
        for (int segment = 0; segment < 3; ++segment) {
            const float fingerScale = finger == 0 ? 0.65f : 1.0f;
            const float angle = curl * fingerScale * (0.55f + static_cast<float>(segment) * 0.28f);
            pose.bones[BoneIndex(fingers[finger][segment])].rotation =
                Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, angle);
        }
    }
}

ReHumanPose ReHumanAnimator::Step(float deltaSeconds, const ReHumanAnimInput& input) {
    return StepInternal(deltaSeconds, input, std::nullopt);
}

ReHumanPose ReHumanAnimator::StepInternal(float deltaSeconds,
                                          const ReHumanAnimInput& input,
                                          std::optional<ReHumanAnimState> forcedState) {
    if (m_skeleton == nullptr) {
        return m_pose;
    }
    const float dt = std::clamp(deltaSeconds, 0.0f, 0.1f);
    const float inputMagnitude = std::sqrt(input.forward * input.forward
                                           + input.right * input.right);
    m_speed = input.speed > 0.01f
        ? input.speed
        : inputMagnitude * (input.sprint ? 8.4f : 4.6f);
    if (m_speed < 0.05f) {
        m_speed = 0.0f;
    }

    if (!m_previousGrounded && input.grounded) {
        m_landTimer = 0.14f;
    }
    m_previousGrounded = input.grounded;
    if (m_landTimer > 0.0f) {
        m_landTimer = std::max(0.0f, m_landTimer - dt);
    }

    m_state = forcedState.has_value()
        ? *forcedState
        : (m_forcedState.has_value() ? *m_forcedState : SelectState(input));

    float frequency = 0.24f;
    switch (m_state) {
    case ReHumanAnimState::Walk: frequency = 1.55f; break;
    case ReHumanAnimState::Jog: frequency = 2.20f; break;
    case ReHumanAnimState::Sprint: frequency = 3.00f; break;
    case ReHumanAnimState::CrouchWalk: frequency = 1.10f; break;
    case ReHumanAnimState::StrafeLeft:
    case ReHumanAnimState::StrafeRight: frequency = 1.70f; break;
    case ReHumanAnimState::TurnLeft:
    case ReHumanAnimState::TurnRight: frequency = 1.45f; break;
    case ReHumanAnimState::Fear:
    case ReHumanAnimState::Joy: frequency = 1.45f; break;
    case ReHumanAnimState::Land: frequency = 2.60f; break;
    default: break;
    }
    m_phase = Wrap(m_phase + dt * frequency, 1.0f);
    m_breathingPhase = Wrap(m_breathingPhase + dt * (0.16f + m_speed * 0.018f)
                                   * m_breathingRate, 1.0f);

    float blink = 0.0f;
    if (m_blinkDuration > 0.0f) {
        const float t = 1.0f - std::clamp(m_blinkDuration / 0.12f, 0.0f, 1.0f);
        blink = std::sin(t * kPi);
        m_blinkDuration = std::max(0.0f, m_blinkDuration - dt);
    } else {
        m_blinkTimer -= dt;
        if (m_blinkTimer <= 0.0f) {
            m_blinkDuration = 0.12f;
            m_blinkTimer = m_rng.NextRange(2.0f, 3.5f)
                         + 0.5f * std::sin(m_phase * kTwoPi * 3.0f);
        }
    }

    m_pose = {};
    m_pose.blink = blink;
    m_pose.breathing = 0.5f + 0.5f * std::sin(m_breathingPhase * kTwoPi);
    m_pose.jawOpen = Saturate(input.speech);

    const float speedFactor = Saturate(m_speed / 8.4f);
    const float crouchFactor = input.crouch ? 1.0f : 0.0f;
    const float h = m_skeleton->RestHead(ReHumanBone::Head).y
                  + m_skeleton->RestLength(ReHumanBone::Head);
    const float phaseSin = std::sin(m_phase * kTwoPi);
    const float phaseCos = std::cos(m_phase * kTwoPi);
    const bool moving = m_state == ReHumanAnimState::Walk
                     || m_state == ReHumanAnimState::Jog
                     || m_state == ReHumanAnimState::Sprint
                     || m_state == ReHumanAnimState::CrouchWalk
                     || m_state == ReHumanAnimState::StrafeLeft
                     || m_state == ReHumanAnimState::StrafeRight;

    const float fear = Saturate(input.fear);
    const float joy = Saturate(input.joy);

    // Push: decaying stagger from physical contact with other characters/props.
    const float pushInput = Saturate(input.push);
    m_pushRecovery = std::max(m_pushRecovery - dt * 4.0f, pushInput);
    const float recoil = m_pushRecovery;
    float lookNudge = 0.0f;
    float armGuard = 0.0f;
    if (recoil > 0.0f) {
        const Vector3 d = Normalize(input.pushDirection, {0.0f, 0.0f, 1.0f});
        armGuard = recoil * 0.30f;
        lookNudge = recoil * d.x * 0.15f;
        auto& hips = m_pose.bones[BoneIndex(ReHumanBone::Hips)];
        hips.translation.z -= recoil * 0.010f * d.z;
        hips.rotation = hips.rotation
            * Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, recoil * 0.15f * d.z)
            * Quat::FromAxisAngle({0.0f, 0.0f, 1.0f}, -recoil * 0.10f * d.x);
    }

    // Hips: crouch drop, gait bob, weight shift, reaction crouch, idle sway.
    float hipsDrop = crouchFactor * h * 0.22f + fear * h * 0.08f;
    if (m_state == ReHumanAnimState::Land) {
        hipsDrop += h * 0.10f * Saturate(m_landTimer / 0.14f);
    }
    const float bob = moving ? std::sin(m_phase * kTwoPi * 2.0f) * 0.018f * speedFactor : 0.0f;
    const float sway = moving ? phaseSin * 0.014f * speedFactor
        : std::sin(m_phase * kTwoPi * 0.7f + m_idleOffset) * 0.006f * m_idleSway;
    m_pose.bones[BoneIndex(ReHumanBone::Hips)].translation =
        {sway, -hipsDrop + bob + joy * 0.02f, 0.0f};
    m_pose.bones[BoneIndex(ReHumanBone::Hips)].rotation =
        Quat::FromEuler(0.0f,
                        phaseSin * 0.07f * speedFactor + input.turnRate * 0.12f,
                        phaseSin * 0.035f * speedFactor
                            + (!moving ? std::sin(m_phase * kTwoPi * 0.5f + m_idleOffset)
                                       * 0.010f * m_idleSway : 0.0f));

    // Spine and chest.
    const float lean = speedFactor * 0.20f + (input.sprint ? 0.10f : 0.0f)
                     + crouchFactor * 0.28f + (input.aiming ? 0.04f : 0.0f)
                     + (m_state == ReHumanAnimState::Land ? 0.14f : 0.0f)
                     + fear * 0.25f - joy * 0.10f;
    const float twist = -phaseSin * 0.12f * speedFactor;
    m_pose.bones[BoneIndex(ReHumanBone::Spine01)].rotation =
        Quat::FromEuler(lean * 0.35f, twist * 0.30f, 0.0f);
    m_pose.bones[BoneIndex(ReHumanBone::Spine02)].rotation =
        Quat::FromEuler(lean * 0.35f, twist * 0.40f, 0.0f);
    const float breathingPitch = std::sin(m_breathingPhase * kTwoPi) * 0.010f;
    m_pose.bones[BoneIndex(ReHumanBone::Spine03)].rotation =
        Quat::FromEuler(lean * 0.30f + breathingPitch, twist * 0.30f, 0.0f);
    m_pose.bones[BoneIndex(ReHumanBone::Spine03)].scale = 1.0f + m_pose.breathing * 0.008f;

    // Head, eyes, lids and jaw. Base aim comes from lookYaw/lookPitch plus
    // reaction bias; the analytic look-at target (if any) overrides it below.
    float effectiveLookYaw = std::clamp(input.lookYaw, -1.2f, 1.2f) + lookNudge;
    float effectiveLookPitch = std::clamp(input.lookPitch, -0.8f, 0.8f)
                             + fear * 0.20f - joy * 0.25f;
    effectiveLookYaw = std::clamp(effectiveLookYaw, -1.2f, 1.2f);
    effectiveLookPitch = std::clamp(effectiveLookPitch, -0.8f, 0.8f);
    m_pose.bones[BoneIndex(ReHumanBone::Neck)].rotation =
        Quat::FromEuler(effectiveLookPitch * 0.35f, effectiveLookYaw * 0.35f, 0.0f);
    m_pose.bones[BoneIndex(ReHumanBone::Head)].rotation =
        Quat::FromEuler(effectiveLookPitch * 0.55f - lean * 0.35f, effectiveLookYaw * 0.55f, 0.0f);
    m_pose.bones[BoneIndex(ReHumanBone::Jaw)].rotation =
        Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, m_pose.jawOpen * 0.35f);
    const Quat baseEyeRotation = Quat::FromEuler(effectiveLookPitch * 0.40f,
                                                 effectiveLookYaw * 0.40f, 0.0f);
    m_pose.bones[BoneIndex(ReHumanBone::LeftEye)].rotation = baseEyeRotation;
    m_pose.bones[BoneIndex(ReHumanBone::RightEye)].rotation = baseEyeRotation;
    m_pose.bones[BoneIndex(ReHumanBone::LeftUpperLid)].rotation =
        Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, blink * 0.80f);
    m_pose.bones[BoneIndex(ReHumanBone::RightUpperLid)].rotation =
        Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, blink * 0.80f);
    m_pose.bones[BoneIndex(ReHumanBone::LeftLowerLid)].rotation =
        Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -blink * 0.25f);
    m_pose.bones[BoneIndex(ReHumanBone::RightLowerLid)].rotation =
        Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, -blink * 0.25f);

    // Arms and hands: swing reduced under fear, wider under joy, elbows in
    // when guarded (fear or push).
    const float armSwing = std::sin(m_phase * kTwoPi) * (0.22f + speedFactor * 0.55f)
                         * (1.0f - fear * 0.50f + joy * 0.50f);
    const float elbow = 0.18f + speedFactor * 0.55f
                      + (input.sprint ? 0.30f : 0.0f) + crouchFactor * 0.20f
                      + fear * 0.35f + armGuard;
    ApplyArmPose(m_pose, true, armSwing, elbow, input.aiming);
    ApplyArmPose(m_pose, false, -armSwing, elbow, input.aiming);
    const float fingerCurl = input.aiming ? 0.22f
        : 0.12f + speedFactor * 0.28f + fear * 0.25f;
    ApplyFingerPose(m_pose, true, fingerCurl);
    ApplyFingerPose(m_pose, false, fingerCurl);
    if (fear > 0.0f) {  // guard hands up in front of the chest
        m_pose.bones[BoneIndex(ReHumanBone::LeftHand)].rotation =
            Quat::FromEuler(-fear * 0.30f, 0.0f, -0.05f);
        m_pose.bones[BoneIndex(ReHumanBone::RightHand)].rotation =
            Quat::FromEuler(-fear * 0.30f, 0.0f, 0.05f);
    }

    // World transform of the base pose (head aim is refined below).
    WorldPose world;
    BuildWorld(m_pose, world);

    // --- Look-at: aim head/eyes at a world-space target (player, character) ---
    const ReHumanBone headBone = ReHumanBone::Head;
    const std::size_t headIndex = BoneIndex(headBone);
    float finalLookYaw = effectiveLookYaw;
    float finalLookPitch = effectiveLookPitch;
    if (input.lookTarget.has_value()) {
        const Vector3 headPos = world.positions[headIndex];
        const Vector3 toTarget = Normalize(*input.lookTarget - headPos,
                                           {0.0f, 0.0f, 1.0f});
        // Direction expressed in the head's local frame.
        const Vector3 localDir =
            world.rotations[headIndex].Conjugate().Rotate(toTarget);
        // Rest head direction is +Y; FromEuler(pitch, yaw, 0) yields
        // (sin(pitch)·sin(yaw), cos(pitch), sin(pitch)·cos(yaw)).
        const float aimPitch = std::acos(std::clamp(localDir.y, -1.0f, 1.0f));
        const float aimYaw = std::atan2(localDir.x, localDir.z);
        finalLookYaw = aimYaw;
        finalLookPitch = aimPitch;
    }
    finalLookYaw = std::clamp(finalLookYaw, -1.2f, 1.2f);
    finalLookPitch = std::clamp(finalLookPitch, -0.8f, 0.8f);
    m_pose.bones[BoneIndex(ReHumanBone::Neck)].rotation =
        Quat::FromEuler(finalLookPitch * 0.35f, finalLookYaw * 0.35f, 0.0f);
    m_pose.bones[headIndex].rotation =
        Quat::FromEuler(finalLookPitch * 0.55f - lean * 0.35f, finalLookYaw * 0.55f, 0.0f);
    const Quat eyeRotation = Quat::FromEuler(finalLookPitch * 0.40f,
                                             finalLookYaw * 0.40f, 0.0f);
    m_pose.bones[BoneIndex(ReHumanBone::LeftEye)].rotation = eyeRotation;
    m_pose.bones[BoneIndex(ReHumanBone::RightEye)].rotation = eyeRotation;

    // Legs: analytic two-bone IK toward foot targets. When a world-space ground
    // target is provided for a foot (gameplay raycast on uneven terrain) the IK
    // plants that foot on it; otherwise the procedural gait target is used.
    const float stride = moving ? std::clamp(m_speed * 0.16f, 0.18f, 0.85f) : 0.0f;
    const float stepHeight = 0.08f + speedFactor * 0.10f;
    for (int sideIndex = 0; sideIndex < 2; ++sideIndex) {
        const bool left = sideIndex == 0;
        const ReHumanBone foot = left ? ReHumanBone::LeftFoot : ReHumanBone::RightFoot;
        const ReHumanBone knee = left ? ReHumanBone::LeftLowerLeg : ReHumanBone::RightLowerLeg;
        const Vector3 restFoot = m_skeleton->RestHead(foot);
        const Vector3 restKnee = m_skeleton->RestHead(knee);
        const std::optional<Vector3>& groundTarget =
            left ? input.footTargetLeft : input.footTargetRight;
        const float legPhase = LegPhase(m_phase, left);
        const float legSin = std::sin(legPhase * kTwoPi);
        const float legCos = std::cos(legPhase * kTwoPi);
        Vector3 target = restFoot;
        if (groundTarget.has_value()) {
            target = *groundTarget;
        } else {
            if (moving) {
                target.z += stride * legCos;
                target.y += std::max(0.0f, legSin) * stepHeight;
                target.x += input.right * 0.045f;
            }
            if (m_state == ReHumanAnimState::Jump) {
                target.y += h * 0.12f;
                target.z -= h * 0.04f;
            } else if (m_state == ReHumanAnimState::Fall) {
                target.y += h * 0.06f;
                target.z += h * 0.02f;
            } else if (m_state == ReHumanAnimState::TurnLeft
                       || m_state == ReHumanAnimState::TurnRight) {
                target.z += (left ? 1.0f : -1.0f) * h * 0.01f;
            }
            if (input.crouch) {
                target.x += (left ? -1.0f : 1.0f) * h * 0.018f;
            }
        }
        if (groundTarget.has_value() && moving) {
            // Swing foot in an arc above the ground target before planting.
            target.y += std::max(0.0f, legSin) * stepHeight;
        }
        const Vector3 pole{restKnee.x, restKnee.y, restKnee.z + h * 0.30f};
        SolveLegIK(m_pose, world, left, target, pole);
    }

    // Secondary motion values consumed by hair/cloth simulation.
    const float hairTarget = -input.forward * speedFactor * 0.15f + input.wind.x * 0.05f;
    const float clothTarget = std::sin(m_phase * kTwoPi * 2.0f) * speedFactor * 0.4f
                            + input.wind.z * 0.03f;
    m_hairSway = Lerp(m_hairSway, hairTarget, Saturate(dt * 6.0f));
    m_clothFlutter = Lerp(m_clothFlutter, clothTarget, Saturate(dt * 5.0f));
    m_pose.hairSway = m_hairSway;
    m_pose.clothFlutter = m_clothFlutter;

    (void)phaseCos;
    return m_pose;
}

ReHumanAnimClip ReHumanAnimator::BakeClip(ReHumanAnimState state,
                                          float durationSeconds,
                                          float fps) {
    ReHumanAnimClip clip;
    clip.name = StateName(state);
    clip.duration = std::max(durationSeconds, 0.01f);
    clip.fps = std::max(fps, 1.0f);
    const int frameCount = std::max(1, static_cast<int>(
        std::round(clip.duration * clip.fps)));

    ReHumanAnimator animator(m_skeleton);
    animator.Reset();
    animator.m_forcedState = state;

    ReHumanAnimInput input;
    input.grounded = state != ReHumanAnimState::Jump && state != ReHumanAnimState::Fall;
    input.verticalSpeed = state == ReHumanAnimState::Jump ? 2.0f
                        : state == ReHumanAnimState::Fall ? -3.0f : 0.0f;
    input.crouch = state == ReHumanAnimState::CrouchIdle
                || state == ReHumanAnimState::CrouchWalk;
    input.sprint = state == ReHumanAnimState::Sprint;
    input.fear = state == ReHumanAnimState::Fear ? 1.0f : 0.0f;
    input.joy = state == ReHumanAnimState::Joy ? 1.0f : 0.0f;
    switch (state) {
    case ReHumanAnimState::Walk:
        input.forward = 1.0f;
        input.speed = 4.0f;
        break;
    case ReHumanAnimState::Jog:
        input.forward = 1.0f;
        input.speed = 6.2f;
        break;
    case ReHumanAnimState::Sprint:
        input.forward = 1.0f;
        input.speed = 8.4f;
        break;
    case ReHumanAnimState::CrouchWalk:
        input.forward = 1.0f;
        input.speed = 2.0f;
        break;
    case ReHumanAnimState::StrafeLeft:
        input.right = -1.0f;
        input.speed = 3.0f;
        break;
    case ReHumanAnimState::StrafeRight:
        input.right = 1.0f;
        input.speed = 3.0f;
        break;
    case ReHumanAnimState::TurnLeft:
        input.turnRate = -2.0f;
        break;
    case ReHumanAnimState::TurnRight:
        input.turnRate = 2.0f;
        break;
    default:
        break;
    }

    clip.frames.reserve(static_cast<std::size_t>(frameCount));
    for (int frame = 0; frame < frameCount; ++frame) {
        clip.frames.push_back(animator.Step(1.0f / clip.fps, input));
    }
    return clip;
}

} // namespace ag3d::rehuman

#include "GameplayCamera.h"

#include <algorithm>
#include <cmath>

namespace ag3d::camera {

namespace {

[[nodiscard]] Vector3 FlatForward(const Vector3& forward) noexcept {
    return Normalize({forward.x, 0.0f, forward.z}, {0.0f, 0.0f, 1.0f});
}

[[nodiscard]] float ClampPitchDegrees(float degrees, float minimum, float maximum) noexcept {
    return std::clamp(degrees, std::min(minimum, maximum), std::max(minimum, maximum));
}

} // namespace

GameplayCamera::GameplayCamera(GameplayCameraTuning tuning)
    : m_tuning(tuning) {}

void GameplayCamera::Reset() {
    m_transform = {};
    m_positionSpring = {};
    m_pivotSpring = {};
    m_fovSpring = {};
    m_freePosition = {};
    m_freeYaw = 0.0f;
    m_freePitch = 0.0f;
    m_orbitAngle = 0.0f;
    m_elapsed = 0.0f;
    m_initialized = false;
    m_modeChanged = false;
    m_effects.Reset();
}

void GameplayCamera::SetMode(CameraMode mode) noexcept {
    if (m_mode == mode) {
        return;
    }
    m_mode = mode;
    m_modeChanged = true;
}

void GameplayCamera::Initialize(const CameraInput& input) {
    m_initialized = true;
    m_elapsed = 0.0f;
    m_effects.ResetCollision();

    if (m_mode == CameraMode::FreeCam) {
        const Vector3 forward = FlatForward(input.focusForward);
        m_freeYaw = YawFromDirectionXZ(forward);
        m_freePitch = 0.0f;
        m_freePosition = input.focusPosition
            - forward * 6.0f
            + Vector3{0.0f, 2.0f, 0.0f};

        m_positionSpring.value = m_freePosition;
        m_positionSpring.velocity = {};
        m_pivotSpring.value = m_freePosition
            + DirectionFromYawPitch(m_freeYaw, m_freePitch) * 10.0f;
        m_pivotSpring.velocity = {};
        m_fovSpring.value = m_tuning.freeFovDegrees;
        m_fovSpring.velocity = 0.0f;
        return;
    }

    const Target target = ComputeTarget(input);
    m_positionSpring.value = target.position;
    m_positionSpring.velocity = {};
    m_pivotSpring.value = target.pivot;
    m_pivotSpring.velocity = {};
    m_fovSpring.value = target.fovDegrees;
    m_fovSpring.velocity = 0.0f;
}

void GameplayCamera::HandleModeChange(const CameraInput& input) {
    m_effects.ResetCollision();

    if (m_mode == CameraMode::FreeCam) {
        const Vector3 forward = Normalize(m_transform.forward, {0.0f, 0.0f, 1.0f});
        m_freeYaw = YawFromDirectionXZ(forward);
        m_freePitch = PitchFromDirection(forward);
        m_freePosition = m_transform.position;

        m_positionSpring.value = m_freePosition;
        m_positionSpring.velocity = {};
        m_pivotSpring.value = m_transform.pivot;
        m_pivotSpring.velocity = {};
        return;
    }

    if (m_mode == CameraMode::CinematicOrbit) {
        const Vector3 pivot = input.focusPosition
            + Vector3{0.0f, m_tuning.orbitLookAtHeight, 0.0f};
        const Vector3 offset = m_transform.position - pivot;
        m_orbitAngle = std::atan2(offset.x, offset.z);
    }
}

GameplayCamera::Target GameplayCamera::ComputeTarget(const CameraInput& input) const noexcept {
    Target target;
    const Vector3 flatForward = FlatForward(input.focusForward);
    const float focusYaw = YawFromDirectionXZ(flatForward);

    switch (m_mode) {
    case CameraMode::VehicleChase: {
        const float speedRatio = Saturate(
            std::max(0.0f, input.speed)
            / std::max(0.01f, m_tuning.vehicleSpeedForMaxDistance));
        const float distance = Lerp(
            std::max(0.0f, m_tuning.vehicleBaseDistance),
            std::max(0.0f, m_tuning.vehicleMaxDistance),
            speedRatio);
        const float fov = Lerp(
            std::max(0.0f, m_tuning.vehicleBaseFovDegrees),
            std::max(0.0f, m_tuning.vehicleMaxFovDegrees),
            speedRatio);

        const float yaw = focusYaw + input.lookYaw;
        const float pitchDegrees = ClampPitchDegrees(
            -m_tuning.vehicleBasePitchDegrees + RadiansToDegrees(input.lookPitch),
            m_tuning.vehicleMinPitchDegrees,
            m_tuning.vehicleMaxPitchDegrees);
        const float pitch = DegreesToRadians(pitchDegrees);

        target.pivot = input.focusPosition
            + flatForward * m_tuning.vehicleLookAhead
            + Vector3{0.0f, m_tuning.vehicleLookAtHeight, 0.0f}
            + input.focusVelocity * m_tuning.vehicleVelocityLead;
        target.position = target.pivot
            - DirectionFromYawPitch(yaw, pitch) * distance;
        target.fovDegrees = fov;
        break;
    }

    case CameraMode::CinematicOrbit: {
        target.pivot = input.focusPosition
            + Vector3{0.0f, m_tuning.orbitLookAtHeight, 0.0f};
        const float bob = std::sin(m_elapsed * m_tuning.orbitBobSpeed)
            * m_tuning.orbitBobAmplitude;
        target.position = target.pivot
            + DirectionFromYawXZ(m_orbitAngle) * m_tuning.orbitRadius
            + Vector3{0.0f, m_tuning.orbitHeight + bob, 0.0f};
        target.fovDegrees = m_tuning.orbitFovDegrees;
        break;
    }

    case CameraMode::FreeCam: {
        const Vector3 forward = DirectionFromYawPitch(m_freeYaw, m_freePitch);
        target.pivot = m_freePosition + forward * 10.0f;
        target.position = m_freePosition;
        target.fovDegrees = m_tuning.freeFovDegrees;
        break;
    }

    case CameraMode::ThirdPersonCharacter:
    default: {
        const float yaw = focusYaw + input.lookYaw;
        const float pitchDegrees = ClampPitchDegrees(
            -m_tuning.characterPitchDegrees + RadiansToDegrees(input.lookPitch),
            m_tuning.characterMinPitchDegrees,
            m_tuning.characterMaxPitchDegrees);
        const float pitch = DegreesToRadians(pitchDegrees);

        target.pivot = input.focusPosition
            + Vector3{0.0f, m_tuning.characterLookAtHeight, 0.0f}
            + input.focusVelocity * m_tuning.characterVelocityLead;
        target.position = target.pivot
            - DirectionFromYawPitch(yaw, pitch) * m_tuning.characterDistance
            + RightFromYawXZ(yaw) * m_tuning.characterShoulderOffset;
        target.fovDegrees = m_tuning.characterFovDegrees;
        break;
    }
    }

    return target;
}

CameraTransform GameplayCamera::BuildLookAtTransform(
    const Vector3& position,
    const Vector3& pivot,
    float fovDegrees) const noexcept {
    CameraTransform transform;
    transform.position = position;
    transform.pivot = pivot;

    const Vector3 forward = Normalize(pivot - position, {0.0f, 0.0f, 1.0f});
    transform.forward = forward;
    transform.right = Normalize(Cross({0.0f, 1.0f, 0.0f}, forward), {1.0f, 0.0f, 0.0f});
    transform.up = Normalize(Cross(forward, transform.right), {0.0f, 1.0f, 0.0f});
    transform.yaw = YawFromDirectionXZ(forward);
    transform.pitch = PitchFromDirection(forward);
    transform.roll = 0.0f;
    transform.fovDegrees = fovDegrees;
    transform.nearClip = m_tuning.nearClip;
    transform.farClip = m_tuning.farClip;
    return transform;
}

CameraTransform GameplayCamera::BuildFreeCamTransform() const noexcept {
    CameraTransform transform;
    transform.position = m_freePosition;
    transform.forward = DirectionFromYawPitch(m_freeYaw, m_freePitch);
    transform.right = Normalize(
        Cross({0.0f, 1.0f, 0.0f}, transform.forward),
        RightFromYawXZ(m_freeYaw));
    transform.up = Normalize(
        Cross(transform.forward, transform.right),
        {0.0f, 1.0f, 0.0f});
    transform.pivot = m_freePosition + transform.forward * 10.0f;
    transform.yaw = m_freeYaw;
    transform.pitch = m_freePitch;
    transform.roll = 0.0f;
    transform.fovDegrees = m_tuning.freeFovDegrees;
    transform.nearClip = m_tuning.nearClip;
    transform.farClip = m_tuning.farClip;
    return transform;
}

void GameplayCamera::UpdateFreeCam(float deltaSeconds, const CameraInput& input) noexcept {
    m_freeYaw = WrapAngle(input.lookYaw);
    m_freePitch = std::clamp(
        input.lookPitch,
        DegreesToRadians(std::min(m_tuning.freeMinPitchDegrees, m_tuning.freeMaxPitchDegrees)),
        DegreesToRadians(std::max(m_tuning.freeMinPitchDegrees, m_tuning.freeMaxPitchDegrees)));

    const float moveRight = std::clamp(input.moveRight, -1.0f, 1.0f);
    const float moveUp = std::clamp(input.moveUp, -1.0f, 1.0f);
    const float moveForward = std::clamp(input.moveForward, -1.0f, 1.0f);

    Vector3 move = RightFromYawXZ(m_freeYaw) * moveRight
        + Vector3{0.0f, 1.0f, 0.0f} * moveUp
        + DirectionFromYawPitch(m_freeYaw, m_freePitch) * moveForward;
    move.y = std::clamp(move.y, -1.0f, 1.0f);

    const float speedMultiplier = input.boost
        ? std::max(1.0f, m_tuning.freeBoostMultiplier)
        : 1.0f;
    const float speed = std::max(0.0f, m_tuning.freeMoveSpeed) * speedMultiplier;

    if (LengthSquared(move) > kEpsilon * kEpsilon) {
        m_freePosition += Normalize(move, {0.0f, 0.0f, 1.0f}) * (speed * deltaSeconds);
    }
}

CameraTransform GameplayCamera::Update(float deltaSeconds, const CameraInput& input) {
    // Clamp dt like every other simulator: an unbounded delta makes the spring
    // sub-stepper spin at 120 Hz for minutes (editor hang).
    const float delta = std::clamp(deltaSeconds, 0.0f, 0.05f);
    const bool wasInitialized = m_initialized;

    if (!m_initialized) {
        Initialize(input);
    }

    if (m_modeChanged && wasInitialized) {
        HandleModeChange(input);
    }
    m_modeChanged = false;

    m_elapsed += delta;

    CameraTransform clean;

    if (m_mode == CameraMode::FreeCam) {
        UpdateFreeCam(delta, input);
        clean = BuildFreeCamTransform();

        m_positionSpring.value = clean.position;
        m_positionSpring.velocity = {};
        m_pivotSpring.value = clean.pivot;
        m_pivotSpring.velocity = {};
        m_fovSpring.value = clean.fovDegrees;
        m_fovSpring.velocity = 0.0f;
    } else {
        if (m_mode == CameraMode::CinematicOrbit) {
            m_orbitAngle = WrapAngle(
                m_orbitAngle + DegreesToRadians(m_tuning.orbitSpeedDegrees) * delta);
        }

        const Target target = ComputeTarget(input);
        static_cast<void>(SpringStep(
            m_positionSpring,
            target.position,
            m_tuning.positionStiffness,
            m_tuning.positionDamping,
            delta));
        static_cast<void>(SpringStep(
            m_pivotSpring,
            target.pivot,
            m_tuning.positionStiffness,
            m_tuning.positionDamping,
            delta));
        static_cast<void>(SpringStep(
            m_fovSpring,
            target.fovDegrees,
            m_tuning.fovStiffness,
            m_tuning.fovDamping,
            delta));

        clean = BuildLookAtTransform(
            m_positionSpring.value,
            m_pivotSpring.value,
            m_fovSpring.value);
    }

    CameraTransform result = (m_mode == CameraMode::FreeCam)
        ? m_effects.Apply(delta, clean, nullptr)
        : m_effects.Apply(delta, clean, m_collisionProvider);

    m_transform = result;
    return result;
}

} // namespace ag3d::camera

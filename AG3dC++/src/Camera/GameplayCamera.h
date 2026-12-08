#pragma once

#include "CameraEffects.h"
#include "CameraMath.h"

#include <cstdint>

namespace ag3d::camera {

enum class CameraMode : std::uint8_t {
    ThirdPersonCharacter,
    VehicleChase,
    CinematicOrbit,
    FreeCam,
};

// Deterministic camera input. Angles are radians; move axes are clamped to
// [-1, 1]. For character/vehicle modes yaw/pitch are offsets from the focus
// heading, while FreeCam treats them as absolute view angles.
struct CameraInput {
    Vector3 focusPosition{};
    Vector3 focusVelocity{};
    Vector3 focusForward{0.0f, 0.0f, 1.0f};
    float lookYaw = 0.0f;
    float lookPitch = 0.0f;
    float moveRight = 0.0f;
    float moveUp = 0.0f;
    float moveForward = 0.0f;
    float speed = 0.0f;
    bool boost = false;
};

// Plain tuning data, safe to bind directly to ImGui sliders. Distances are in
// metres, angles in degrees, rates in seconds.
struct GameplayCameraTuning {
    float positionStiffness = 90.0f;
    float positionDamping = 19.0f;
    float fovStiffness = 60.0f;
    float fovDamping = 15.5f;
    float nearClip = 0.1f;
    float farClip = 1000.0f;

    float characterDistance = 4.5f;
    float characterLookAtHeight = 1.45f;
    float characterShoulderOffset = 0.45f;
    float characterPitchDegrees = 12.0f;
    float characterMinPitchDegrees = -70.0f;
    float characterMaxPitchDegrees = 45.0f;
    float characterFovDegrees = 60.0f;
    float characterVelocityLead = 0.15f;

    float vehicleBaseDistance = 6.0f;
    float vehicleMaxDistance = 10.0f;
    float vehicleLookAtHeight = 1.15f;
    float vehicleLookAhead = 3.0f;
    float vehicleBasePitchDegrees = 9.0f;
    float vehicleMinPitchDegrees = -70.0f;
    float vehicleMaxPitchDegrees = 45.0f;
    float vehicleBaseFovDegrees = 62.0f;
    float vehicleMaxFovDegrees = 80.0f;
    float vehicleSpeedForMaxDistance = 45.0f;
    float vehicleVelocityLead = 0.05f;

    float orbitRadius = 12.0f;
    float orbitHeight = 5.0f;
    float orbitSpeedDegrees = 12.0f;
    float orbitFovDegrees = 55.0f;
    float orbitLookAtHeight = 1.2f;
    float orbitBobAmplitude = 0.6f;
    float orbitBobSpeed = 0.6f;

    float freeMoveSpeed = 8.0f;
    float freeBoostMultiplier = 3.0f;
    float freeMinPitchDegrees = -85.0f;
    float freeMaxPitchDegrees = 85.0f;
    float freeFovDegrees = 65.0f;
};

// Third-person, vehicle chase, cinematic orbit and free camera behaviours with
// spring-damper interpolation. The class only produces a CameraTransform; it
// never touches a renderer, window or platform API.
class GameplayCamera final {
public:
    explicit GameplayCamera(GameplayCameraTuning tuning = {});

    void Reset();
    void SetMode(CameraMode mode) noexcept;
    [[nodiscard]] CameraMode Mode() const noexcept { return m_mode; }

    [[nodiscard]] CameraTransform Update(float deltaSeconds, const CameraInput& input);

    [[nodiscard]] const CameraTransform& Transform() const noexcept { return m_transform; }
    [[nodiscard]] bool Initialized() const noexcept { return m_initialized; }

    [[nodiscard]] GameplayCameraTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const GameplayCameraTuning& Tuning() const noexcept { return m_tuning; }

    [[nodiscard]] CameraEffects& Effects() noexcept { return m_effects; }
    [[nodiscard]] const CameraEffects& Effects() const noexcept { return m_effects; }

    void SetCollisionProvider(const ICameraCollisionProvider* provider) noexcept {
        m_collisionProvider = provider;
    }
    [[nodiscard]] const ICameraCollisionProvider* CollisionProvider() const noexcept {
        return m_collisionProvider;
    }

private:
    struct Target {
        Vector3 position{};
        Vector3 pivot{};
        float fovDegrees = 60.0f;
    };

    void Initialize(const CameraInput& input);
    void HandleModeChange(const CameraInput& input);
    [[nodiscard]] Target ComputeTarget(const CameraInput& input) const noexcept;
    [[nodiscard]] CameraTransform BuildLookAtTransform(
        const Vector3& position,
        const Vector3& pivot,
        float fovDegrees) const noexcept;
    [[nodiscard]] CameraTransform BuildFreeCamTransform() const noexcept;
    void UpdateFreeCam(float deltaSeconds, const CameraInput& input) noexcept;

    GameplayCameraTuning m_tuning;
    CameraEffects m_effects;
    const ICameraCollisionProvider* m_collisionProvider = nullptr;

    CameraMode m_mode = CameraMode::ThirdPersonCharacter;
    CameraTransform m_transform{};

    Vector3Spring m_positionSpring;
    Vector3Spring m_pivotSpring;
    ScalarSpring m_fovSpring;

    Vector3 m_freePosition{};
    float m_freeYaw = 0.0f;
    float m_freePitch = 0.0f;

    float m_orbitAngle = 0.0f;
    float m_elapsed = 0.0f;
    bool m_initialized = false;
    bool m_modeChanged = false;
};

} // namespace ag3d::camera

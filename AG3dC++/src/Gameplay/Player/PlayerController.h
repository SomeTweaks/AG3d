#pragma once

#include "../../Core/Math/AGMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::player {

// Minimal deterministic collision world used by the controller and tests.
// The real engine feeds the same queries from the physics broadphase; keeping
// this interface value-based makes locomotion fully server-authoritative.
struct PlaneCollider {
    Plane plane{};
    Aabb bounds{{-1000.0f, -1000.0f, -1000.0f}, {1000.0f, 1000.0f, 1000.0f}};
};

class PlayerCollisionWorld final {
public:
    void Clear();
    void AddSolid(const Aabb& bounds);
    void AddPlane(const PlaneCollider& collider);
    [[nodiscard]] std::size_t SolidCount() const noexcept { return m_solids.size(); }

    [[nodiscard]] RayHit Raycast(const Ray& ray, float maxDistance) const;
    [[nodiscard]] bool OverlapCapsule(const Capsule& capsule, Vector3* outNormal = nullptr) const;

private:
    std::vector<Aabb> m_solids;
    std::vector<PlaneCollider> m_planes;
};

struct PlayerInput {
    float moveForward = 0.0f; // -1..1
    float moveRight = 0.0f;   // -1..1
    float yawRadians = 0.0f;  // desired facing
    bool jumpPressed = false;
    bool sprintHeld = false;
    bool crouchHeld = false;
};

enum class PlayerMoveState : std::uint8_t {
    Idle = 0,
    Walking,
    Sprinting,
    Crouched,
    Sliding,
    Airborne,
};

// Every field is a plain public tuning value so the editor can bind sliders
// directly. Units are metres, seconds and radians.
struct PlayerTuning {
    float walkSpeed = 4.6f;
    float sprintSpeed = 8.4f;
    float crouchSpeed = 2.1f;
    float acceleration = 55.0f;
    float airAcceleration = 16.0f;
    float groundFriction = 48.0f;
    float gravity = -25.0f;
    float jumpSpeed = 7.4f;
    float terminalVelocity = 65.0f;

    float standHeight = 1.82f;
    float crouchHeight = 1.02f;
    float radius = 0.34f;
    float groundProbeDistance = 0.28f;
    float stepHeight = 0.36f;
    float maxSlopeDegrees = 48.0f;
    float slideFriction = 2.4f;
    float slideGravityScale = 1.25f;
    float slideMinimumSpeed = 1.2f;

    float coyoteSeconds = 0.12f;
    float jumpBufferSeconds = 0.12f;
    float turnSpeed = 14.0f;

    float staminaMax = 100.0f;
    float sprintDrainPerSecond = 20.0f;
    float staminaRegenPerSecond = 16.0f;
    float jumpStaminaCost = 8.0f;
    float exhaustionRecoverThreshold = 25.0f;

    float eyeHeightScale = 0.92f;
    float collisionSkin = 0.015f;
    float maxStepSeconds = 0.05f;
};

struct PlayerState {
    Vector3 position{}; // feet position
    Vector3 velocity{};
    Vector3 groundNormal{0.0f, 1.0f, 0.0f};
    Vector3 moveDirection{};
    float yawRadians = 0.0f;
    float height = 1.82f;
    float eyeHeight = 1.67f;
    float groundDistance = 0.0f;
    float speed = 0.0f;
    float stamina = 100.0f;
    float coyoteTimer = 0.0f;
    float jumpBufferTimer = 0.0f;
    bool grounded = false;
    bool crouching = false;
    bool sprinting = false;
    bool sliding = false;
    bool exhausted = false;
    PlayerMoveState moveState = PlayerMoveState::Idle;
};

// Fixed-step first-person/third-person locomotion controller: acceleration,
// sprint stamina, buffered/coyote jumps, crouch with headroom checks, step-up,
// capsule collision sliding and slope sliding. No renderer or input API calls.
class PlayerController final {
public:
    explicit PlayerController(PlayerTuning tuning = {}, PlayerCollisionWorld* world = nullptr);

    void SetWorld(PlayerCollisionWorld* world) noexcept { m_world = world; }
    [[nodiscard]] PlayerCollisionWorld* World() const noexcept { return m_world; }

    void SetTuning(const PlayerTuning& tuning) noexcept;
    [[nodiscard]] PlayerTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const PlayerTuning& Tuning() const noexcept { return m_tuning; }

    void Reset(const Vector3& feetPosition, float yawRadians = 0.0f);

    [[nodiscard]] PlayerState Step(const PlayerInput& input, float deltaSeconds);
    [[nodiscard]] const PlayerState& State() const noexcept { return m_state; }

    // Height of the standing capsule after crouch interpolation.
    [[nodiscard]] Capsule MakeCapsule(const Vector3& feetPosition, float height) const noexcept;

    // Slide acceleration for an arbitrary ground normal. Exposed so AI and
    // tests can validate the slope math without building a collision world.
    [[nodiscard]] Vector3 ComputeSlideAcceleration(const Vector3& groundNormal) const noexcept;

    [[nodiscard]] static const char* StateName(PlayerMoveState state) noexcept;

private:
    void UpdateGroundProbe();
    bool CanStand() const;
    void MoveHorizontal(const Vector3& displacement);
    void MoveVertical(float deltaSeconds);
    void SnapToGround();
    [[nodiscard]] bool CapsuleBlocked(const Vector3& feetPosition, float height) const;

    PlayerTuning m_tuning;
    PlayerCollisionWorld* m_world = nullptr;
    PlayerState m_state{};
    bool m_jumpBuffered = false;
};

} // namespace ag3d::player

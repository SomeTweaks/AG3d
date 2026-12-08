#pragma once

#include "GameplayMath.h"

#include <cstdint>

namespace ag3d::gameplay {

enum class ProjectileType : std::uint8_t {
    Bullet,
    Grenade,
    HomingMissile,
};

// All fields are plain data so tuning can be exposed by an editor without coupling
// gameplay code to ImGui or a renderer.
struct ProjectileTuning {
    ProjectileType type = ProjectileType::Bullet;
    float mass = 0.01f;
    float radius = 0.01f;
    float gravityScale = 1.0f;
    float linearDrag = 0.0f;
    float maxLifetimeSeconds = 5.0f;
    float maxRange = 500.0f;
    float damage = 20.0f;
    float explosionRadius = 0.0f;

    // Grenade behaviour.
    float fuseSeconds = 3.0f;
    bool detonateOnGroundImpact = false;
    float restitution = 0.35f;
    float groundFriction = 0.65f;

    // Homing missile guidance.
    float homingDelaySeconds = 0.0f;
    float homingTurnRateDegreesPerSecond = 180.0f;
    float homingAcceleration = 80.0f;
    float homingMaxSpeed = 900.0f;
    float homingLeadSeconds = 0.2f;
};

struct ProjectileUpdateContext {
    Vector3 gravity{0.0f, -9.81f, 0.0f};
    Vector3 wind{};
    bool hasHomingTarget = false;
    Vector3 homingTarget{};
    Vector3 homingTargetVelocity{};
    bool collideWithGround = true;
    float groundHeight = 0.0f;
};

struct ProjectileUpdate {
    Vector3 previousPosition{};
    Vector3 position{};
    Vector3 velocity{};
    float traveledDistance = 0.0f;
    float ageSeconds = 0.0f;
    float fuseRemaining = 0.0f;
    bool active = false;
    bool detonated = false;
    bool impacted = false;
    bool hitGround = false;
    Vector3 impactNormal{0.0f, 1.0f, 0.0f};
};

class Projectile final {
public:
    Projectile() = default;
    Projectile(const ProjectileTuning& tuning, const Vector3& origin, const Vector3& initialVelocity);

    void Reset(const ProjectileTuning& tuning, const Vector3& origin, const Vector3& initialVelocity);

    // Advances one deterministic fixed step. Gravity and drag are integrated with
    // semi-implicit Euler; homing uses a rate-limited turn plus bounded acceleration.
    [[nodiscard]] ProjectileUpdate Update(float deltaSeconds, const ProjectileUpdateContext& context);

    [[nodiscard]] ProjectileTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const ProjectileTuning& Tuning() const noexcept { return m_tuning; }

    [[nodiscard]] ProjectileType Type() const noexcept { return m_tuning.type; }
    [[nodiscard]] bool IsActive() const noexcept { return m_active; }
    [[nodiscard]] bool HasDetonated() const noexcept { return m_detonated; }
    [[nodiscard]] bool HasImpacted() const noexcept { return m_impacted; }
    [[nodiscard]] float Damage() const noexcept { return m_tuning.damage; }
    [[nodiscard]] float ExplosionRadius() const noexcept { return m_tuning.explosionRadius; }
    [[nodiscard]] const Vector3& Position() const noexcept { return m_position; }
    [[nodiscard]] const Vector3& PreviousPosition() const noexcept { return m_previousPosition; }
    [[nodiscard]] const Vector3& Velocity() const noexcept { return m_velocity; }
    [[nodiscard]] float AgeSeconds() const noexcept { return m_ageSeconds; }
    [[nodiscard]] float TraveledDistance() const noexcept { return m_traveledDistance; }
    [[nodiscard]] float FuseRemainingSeconds() const noexcept { return m_fuseRemaining; }
    [[nodiscard]] Vector3 ImpactNormal() const noexcept { return m_impactNormal; }

private:
    void ApplyHoming(float deltaSeconds, const ProjectileUpdateContext& context) noexcept;
    void ApplyAcceleration(float deltaSeconds, const ProjectileUpdateContext& context) noexcept;
    void Detonate(bool impacted, const Vector3& impactNormal) noexcept;
    void Deactivate(bool impacted, const Vector3& impactNormal) noexcept;
    [[nodiscard]] ProjectileUpdate MakeUpdate() const noexcept;

    ProjectileTuning m_tuning;
    Vector3 m_position{};
    Vector3 m_previousPosition{};
    Vector3 m_velocity{};
    Vector3 m_impactNormal{0.0f, 1.0f, 0.0f};
    float m_ageSeconds = 0.0f;
    float m_fuseRemaining = 0.0f;
    float m_traveledDistance = 0.0f;
    bool m_active = false;
    bool m_detonated = false;
    bool m_impacted = false;
    bool m_hitGround = false;
};

} // namespace ag3d::gameplay

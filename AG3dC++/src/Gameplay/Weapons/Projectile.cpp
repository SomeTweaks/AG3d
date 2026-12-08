#include "Projectile.h"

#include <algorithm>
#include <cmath>

namespace ag3d::gameplay {

Projectile::Projectile(
    const ProjectileTuning& tuning,
    const Vector3& origin,
    const Vector3& initialVelocity) {
    Reset(tuning, origin, initialVelocity);
}

void Projectile::Reset(
    const ProjectileTuning& tuning,
    const Vector3& origin,
    const Vector3& initialVelocity) {
    m_tuning = tuning;
    m_position = origin;
    m_previousPosition = origin;
    m_velocity = initialVelocity;
    m_impactNormal = {0.0f, 1.0f, 0.0f};
    m_ageSeconds = 0.0f;
    m_fuseRemaining = std::max(0.0f, m_tuning.fuseSeconds);
    m_traveledDistance = 0.0f;
    m_active = true;
    m_detonated = false;
    m_impacted = false;
    m_hitGround = false;
}

void Projectile::ApplyHoming(
    float deltaSeconds,
    const ProjectileUpdateContext& context) noexcept {
    if (m_tuning.type != ProjectileType::HomingMissile
        || !context.hasHomingTarget
        || m_ageSeconds < std::max(0.0f, m_tuning.homingDelaySeconds)) {
        return;
    }

    const Vector3 predictedTarget = context.homingTarget
        + context.homingTargetVelocity * std::max(0.0f, m_tuning.homingLeadSeconds);
    const Vector3 toTarget = predictedTarget - m_position;
    if (LengthSquared(toTarget) <= kEpsilon * kEpsilon) {
        return;
    }

    const float speed = Length(m_velocity);
    const Vector3 currentDirection = Normalize(m_velocity, Normalize(toTarget));
    const Vector3 desiredDirection = Normalize(toTarget, currentDirection);
    const float maxTurnRadians = DegreesToRadians(
        std::max(0.0f, m_tuning.homingTurnRateDegreesPerSecond)) * deltaSeconds;
    const Vector3 newDirection = RotateTowards(currentDirection, desiredDirection, maxTurnRadians);

    const float maxSpeed = m_tuning.homingMaxSpeed > 0.0f
        ? m_tuning.homingMaxSpeed
        : std::max(speed, kEpsilon);
    const float newSpeed = std::min(
        maxSpeed,
        speed + std::max(0.0f, m_tuning.homingAcceleration) * deltaSeconds);

    m_velocity = newDirection * newSpeed;
}

void Projectile::ApplyAcceleration(
    float deltaSeconds,
    const ProjectileUpdateContext& context) noexcept {
    const float drag = std::max(0.0f, m_tuning.linearDrag);
    if (drag > 0.0f) {
        const float decay = std::exp(-drag * deltaSeconds);
        m_velocity = context.wind + (m_velocity - context.wind) * decay;
    }

    m_velocity += context.gravity * m_tuning.gravityScale * deltaSeconds;
}

void Projectile::Detonate(bool impacted, const Vector3& impactNormal) noexcept {
    m_active = false;
    m_detonated = true;
    m_impacted = impacted;
    if (impacted) {
        m_impactNormal = Normalize(impactNormal, Vector3{0.0f, 1.0f, 0.0f});
    }
}

void Projectile::Deactivate(bool impacted, const Vector3& impactNormal) noexcept {
    m_active = false;
    m_detonated = false;
    m_impacted = impacted;
    if (impacted) {
        m_impactNormal = Normalize(impactNormal, Vector3{0.0f, 1.0f, 0.0f});
    }
}

ProjectileUpdate Projectile::MakeUpdate() const noexcept {
    ProjectileUpdate update;
    update.previousPosition = m_previousPosition;
    update.position = m_position;
    update.velocity = m_velocity;
    update.traveledDistance = m_traveledDistance;
    update.ageSeconds = m_ageSeconds;
    update.fuseRemaining = m_fuseRemaining;
    update.active = m_active;
    update.detonated = m_detonated;
    update.impacted = m_impacted;
    update.hitGround = m_hitGround;
    update.impactNormal = m_impactNormal;
    return update;
}

ProjectileUpdate Projectile::Update(
    float deltaSeconds,
    const ProjectileUpdateContext& context) {
    if (!m_active) {
        return MakeUpdate();
    }

    const float delta = std::max(0.0f, deltaSeconds);
    m_previousPosition = m_position;

    ApplyHoming(delta, context);
    ApplyAcceleration(delta, context);

    const Vector3 start = m_position;
    Vector3 end = start + m_velocity * delta;
    bool resolvedGroundCollision = false;

    if (context.collideWithGround && end.y <= context.groundHeight) {
        const Vector3 groundNormal{0.0f, 1.0f, 0.0f};
        const float denominator = start.y - end.y;
        const float fraction = denominator > kEpsilon
            ? std::clamp((start.y - context.groundHeight) / denominator, 0.0f, 1.0f)
            : 0.0f;
        const Vector3 impactPoint = start + (end - start) * fraction;

        m_position = impactPoint;
        m_traveledDistance += Length(impactPoint - start);
        m_impactNormal = groundNormal;
        m_hitGround = true;
        resolvedGroundCollision = true;

        switch (m_tuning.type) {
        case ProjectileType::Bullet:
            Deactivate(true, groundNormal);
            break;

        case ProjectileType::HomingMissile:
            Detonate(true, groundNormal);
            break;

        case ProjectileType::Grenade:
            if (m_tuning.detonateOnGroundImpact) {
                Detonate(true, groundNormal);
                break;
            }

            {
                const float normalVelocity = Dot(m_velocity, groundNormal);
                const Vector3 tangentialVelocity = m_velocity - groundNormal * normalVelocity;
                const float rebound = -normalVelocity * std::max(0.0f, m_tuning.restitution);
                const float friction = std::clamp(1.0f - m_tuning.groundFriction, 0.0f, 1.0f);
                m_velocity = tangentialVelocity * friction + groundNormal * rebound;

                if (LengthSquared(m_velocity) <= 0.01f) {
                    m_velocity = {};
                }
            }
            break;
        }
    } else {
        m_position = end;
        m_traveledDistance += Length(end - start);
    }

    if (m_active) {
        m_ageSeconds += delta;

        if (m_tuning.type == ProjectileType::Grenade) {
            m_fuseRemaining = std::max(0.0f, m_fuseRemaining - delta);
            if (m_fuseRemaining <= 0.0f) {
                Detonate(resolvedGroundCollision, Vector3{0.0f, 1.0f, 0.0f});
            }
        }

        if (m_active
            && m_tuning.maxLifetimeSeconds > 0.0f
            && m_ageSeconds >= m_tuning.maxLifetimeSeconds) {
            if (m_tuning.type == ProjectileType::Grenade
                || m_tuning.type == ProjectileType::HomingMissile) {
                Detonate(false, Vector3{0.0f, 1.0f, 0.0f});
            } else {
                Deactivate(false, Vector3{0.0f, 1.0f, 0.0f});
            }
        }

        if (m_active
            && m_tuning.type != ProjectileType::Grenade
            && m_tuning.maxRange > 0.0f
            && m_traveledDistance >= m_tuning.maxRange) {
            if (m_tuning.type == ProjectileType::HomingMissile) {
                Detonate(false, Vector3{0.0f, 1.0f, 0.0f});
            } else {
                Deactivate(false, Vector3{0.0f, 1.0f, 0.0f});
            }
        }
    }

    return MakeUpdate();
}

} // namespace ag3d::gameplay

#include "Explosion.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ag3d::gameplay {

namespace {

[[nodiscard]] float SafeFalloffExponent(float value) noexcept {
    return std::max(0.0f, value);
}

[[nodiscard]] float SafeMass(float mass) noexcept {
    return std::max(mass, kEpsilon);
}

} // namespace

Explosion::Explosion(ExplosionTuning tuning)
    : m_tuning(std::move(tuning)) {}

float Explosion::DamageAtDistance(float distance) const noexcept {
    const float radius = std::max(0.0f, m_tuning.blastRadius);
    if (radius <= 0.0f || distance >= radius) {
        return 0.0f;
    }

    const float maximum = std::max(0.0f, m_tuning.maxDamage);
    const float minimum = std::clamp(m_tuning.minDamage, 0.0f, maximum);
    const float inner = std::clamp(m_tuning.innerRadius, 0.0f, radius);

    if (distance <= inner) {
        return maximum;
    }

    const float normalized = (distance - inner) / std::max(radius - inner, kEpsilon);
    const float falloff = std::pow(
        std::clamp(1.0f - normalized, 0.0f, 1.0f),
        SafeFalloffExponent(m_tuning.damageFalloffExponent));

    return std::max(minimum, maximum * falloff);
}

Vector3 Explosion::ImpulseAt(
    const Vector3& center,
    const Vector3& targetPosition) const noexcept {
    const float radius = std::max(0.0f, m_tuning.blastRadius);
    if (radius <= 0.0f || m_tuning.impulseMagnitude <= 0.0f) {
        return {};
    }

    const Vector3 offset = targetPosition - center;
    const float distance = Length(offset);
    if (distance >= radius) {
        return {};
    }

    const float inner = std::clamp(m_tuning.innerRadius, 0.0f, radius);
    const float normalized = distance <= inner
        ? 0.0f
        : (distance - inner) / std::max(radius - inner, kEpsilon);
    const float falloff = std::pow(
        std::clamp(1.0f - normalized, 0.0f, 1.0f),
        SafeFalloffExponent(m_tuning.impulseFalloffExponent));

    Vector3 direction = Normalize(offset, Vector3{0.0f, 1.0f, 0.0f});
    direction = Normalize(
        direction + Vector3{0.0f, std::max(0.0f, m_tuning.upwardBias), 0.0f},
        direction);

    return direction * (m_tuning.impulseMagnitude * falloff);
}

ExplosionHit Explosion::Evaluate(
    std::size_t targetIndex,
    const Vector3& center,
    const ExplosionTarget& target) const noexcept {
    ExplosionHit hit;
    hit.targetIndex = targetIndex;
    hit.distance = Length(target.position - center);

    if (hit.distance >= std::max(0.0f, m_tuning.blastRadius)) {
        return hit;
    }

    hit.damage = DamageAtDistance(hit.distance);
    hit.impulse = ImpulseAt(center, target.position);

    if (!target.hasLineOfSight) {
        hit.damage *= std::max(0.0f, m_tuning.lineOfSightDamageMultiplier);
        hit.impulse *= std::max(0.0f, m_tuning.lineOfSightImpulseMultiplier);
    }

    hit.impulseDirection = Normalize(hit.impulse, Vector3{0.0f, 1.0f, 0.0f});
    hit.deltaVelocity = Length(hit.impulse) / SafeMass(target.mass);
    hit.destroyed = target.health - hit.damage <= 0.0f;

    return hit;
}

ExplosionResult Explosion::Compute(
    const Vector3& center,
    const std::vector<ExplosionTarget>& targets) const {
    ExplosionResult result;
    result.hits.reserve(targets.size());

    for (std::size_t index = 0; index < targets.size(); ++index) {
        const ExplosionHit hit = Evaluate(index, center, targets[index]);
        if (hit.distance >= std::max(0.0f, m_tuning.blastRadius)) {
            continue;
        }

        result.totalDamage += hit.damage;
        result.totalImpulseMagnitude += Length(hit.impulse);
        result.hits.push_back(hit);
    }

    return result;
}

ExplosionResult Explosion::Apply(
    const Vector3& center,
    std::vector<ExplosionTarget>& targets) const {
    ExplosionResult result;
    result.hits.reserve(targets.size());

    for (std::size_t index = 0; index < targets.size(); ++index) {
        ExplosionTarget& target = targets[index];
        ExplosionHit hit = Evaluate(index, center, target);

        if (hit.distance >= std::max(0.0f, m_tuning.blastRadius)) {
            continue;
        }

        target.velocity += hit.impulse / SafeMass(target.mass);
        target.health -= hit.damage;
        hit.destroyed = target.health <= 0.0f;

        result.totalDamage += hit.damage;
        result.totalImpulseMagnitude += Length(hit.impulse);
        result.hits.push_back(hit);
    }

    return result;
}

} // namespace ag3d::gameplay

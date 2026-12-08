#pragma once

#include "GameplayMath.h"

#include <cstddef>
#include <vector>

namespace ag3d::gameplay {

// Plain tuning data, safe to expose directly through an editor/ImGui layer.
struct ExplosionTuning {
    float blastRadius = 6.0f;
    float innerRadius = 0.5f;
    float maxDamage = 120.0f;
    float minDamage = 10.0f;
    float damageFalloffExponent = 2.0f;
    float impulseMagnitude = 900.0f;
    float impulseFalloffExponent = 2.0f;
    float upwardBias = 0.35f;
    float lineOfSightDamageMultiplier = 0.25f;
    float lineOfSightImpulseMultiplier = 0.5f;
};

struct ExplosionTarget {
    Vector3 position{};
    Vector3 velocity{};
    float mass = 1.0f;
    float health = 100.0f;
    bool hasLineOfSight = true;
};

struct ExplosionHit {
    std::size_t targetIndex = 0;
    float distance = 0.0f;
    float damage = 0.0f;
    Vector3 impulse{};
    Vector3 impulseDirection{0.0f, 1.0f, 0.0f};
    float deltaVelocity = 0.0f;
    bool destroyed = false;
};

struct ExplosionResult {
    std::vector<ExplosionHit> hits;
    float totalDamage = 0.0f;
    float totalImpulseMagnitude = 0.0f;
};

class Explosion final {
public:
    explicit Explosion(ExplosionTuning tuning = {});

    [[nodiscard]] ExplosionTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const ExplosionTuning& Tuning() const noexcept { return m_tuning; }

    [[nodiscard]] float DamageAtDistance(float distance) const noexcept;
    [[nodiscard]] Vector3 ImpulseAt(
        const Vector3& center,
        const Vector3& targetPosition) const noexcept;

    // Pure query: returns radial damage and impulses without touching target state.
    [[nodiscard]] ExplosionResult Compute(
        const Vector3& center,
        const std::vector<ExplosionTarget>& targets) const;

    // Applies damage and shockwave velocity changes to the supplied targets.
    [[nodiscard]] ExplosionResult Apply(
        const Vector3& center,
        std::vector<ExplosionTarget>& targets) const;

private:
    [[nodiscard]] ExplosionHit Evaluate(
        std::size_t targetIndex,
        const Vector3& center,
        const ExplosionTarget& target) const noexcept;

    ExplosionTuning m_tuning;
};

} // namespace ag3d::gameplay

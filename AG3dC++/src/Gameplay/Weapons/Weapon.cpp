#include "Weapon.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ag3d::gameplay {

namespace {

constexpr int kMaxCatchUpShotsPerUpdate = 16;

[[nodiscard]] int ClampAmmo(int value) noexcept {
    return std::max(0, value);
}

} // namespace

RecoilPoint RecoilPattern::Sample(std::size_t shotIndex) const noexcept {
    if (points.empty()) {
        return {};
    }
    return points[shotIndex % points.size()];
}

Weapon::Weapon(WeaponTuning tuning)
    : m_tuning(std::move(tuning)) {
    Reset();
}

void Weapon::Reset() {
    m_roundsInMagazine = ClampAmmo(m_tuning.magazineCapacity);
    m_reserveAmmo = m_tuning.startingReserveAmmo;
    m_reloading = false;
    m_semiAutoLatch = false;
    m_reloadRemaining = 0.0f;
    m_fireCooldown = 0.0f;
    m_currentSpread = m_tuning.spread.hipDegrees;
    m_recoilOffset = {};
    m_recoilIndex = 0;
    m_shotSerial = 0;
}

WeaponState Weapon::State() const noexcept {
    if (m_reloading) {
        return WeaponState::Reloading;
    }
    if (m_roundsInMagazine <= 0) {
        return WeaponState::Empty;
    }
    return WeaponState::Ready;
}

float Weapon::BaseSpreadDegrees(const WeaponInput& input) const noexcept {
    const float hip = std::max(0.0f, m_tuning.spread.hipDegrees);
    const float aim = std::max(0.0f, m_tuning.spread.aimDegrees);
    float spread = hip + (aim - hip) * Saturate(input.aimBlend);

    const float maxPenaltySpeed = std::max(m_tuning.spread.movementSpeedForMaxPenalty, kEpsilon);
    const float movementBlend = Saturate(std::max(0.0f, input.movementSpeed) / maxPenaltySpeed);
    spread += std::max(0.0f, m_tuning.spread.movementPenaltyDegrees) * movementBlend;

    if (input.crouched) {
        spread *= Saturate(m_tuning.spread.crouchScale);
    }

    return std::min(spread, std::max(0.0f, m_tuning.spread.maxDegrees));
}

void Weapon::RecoverRecoil(float deltaSeconds) noexcept {
    const float recovery = std::max(0.0f, m_tuning.recoil.recoveryDegreesPerSecond) * deltaSeconds;
    m_recoilOffset.pitchDegrees = MoveTowards(m_recoilOffset.pitchDegrees, 0.0f, recovery);
    m_recoilOffset.yawDegrees = MoveTowards(m_recoilOffset.yawDegrees, 0.0f, recovery);
}

void Weapon::RecoverSpread(float deltaSeconds, float baseSpread) noexcept {
    const float recovery = std::max(0.0f, m_tuning.spread.recoveryDegreesPerSecond) * deltaSeconds;
    m_currentSpread = std::max(baseSpread, m_currentSpread - recovery);
    m_currentSpread = std::min(m_currentSpread, std::max(0.0f, m_tuning.spread.maxDegrees));
}

bool Weapon::StartReload() noexcept {
    if (m_reloading) {
        return false;
    }

    const int capacity = ClampAmmo(m_tuning.magazineCapacity);
    if (capacity <= 0 || m_roundsInMagazine >= capacity || m_reserveAmmo == 0) {
        return false;
    }

    m_reloading = true;
    const float duration = m_roundsInMagazine == 0
        ? m_tuning.emptyReloadSeconds
        : m_tuning.reloadSeconds;
    m_reloadRemaining = std::max(0.0f, duration);
    return true;
}

void Weapon::CompleteReload() noexcept {
    const int capacity = ClampAmmo(m_tuning.magazineCapacity);
    const int needed = std::max(0, capacity - m_roundsInMagazine);

    if (needed > 0) {
        if (m_reserveAmmo < 0) {
            m_roundsInMagazine = capacity;
        } else {
            const int transferred = std::min(needed, m_reserveAmmo);
            m_roundsInMagazine += transferred;
            m_reserveAmmo -= transferred;
        }
    }

    m_reloading = false;
    m_reloadRemaining = 0.0f;
}

void Weapon::EmitShot(
    WeaponTickResult& result,
    const Vector3& muzzlePosition,
    const Vector3& aimDirection,
    std::uint32_t randomSeed) {
    const float maxSpread = std::max(0.0f, m_tuning.spread.maxDegrees);
    const float spread = std::min(std::max(0.0f, m_currentSpread), maxSpread);
    const float halfAngle = DegreesToRadians(spread);
    const int pellets = std::max(1, m_tuning.pelletsPerShot);

    const Vector3 recoiledAim = ApplyViewRecoil(
        aimDirection,
        m_recoilOffset.yawDegrees,
        m_recoilOffset.pitchDegrees);

    const std::uint32_t shotSeed = MixSeed(randomSeed, m_shotSerial);
    result.shots.reserve(result.shots.size() + static_cast<std::size_t>(pellets));

    for (int pellet = 0; pellet < pellets; ++pellet) {
        const std::uint32_t pelletSeed = MixSeed(shotSeed, static_cast<std::uint32_t>(pellet));
        DeterministicRng rng(pelletSeed);

        WeaponShot shot;
        shot.origin = muzzlePosition;
        shot.direction = SampleCone(recoiledAim, halfAngle, rng);
        shot.spreadDegrees = spread;
        shot.damage = m_tuning.damage;
        shot.muzzleVelocity = m_tuning.muzzleVelocity;
        shot.range = m_tuning.maxRange;
        shot.gravityScale = m_tuning.gravityScale;
        shot.dragCoefficient = m_tuning.dragCoefficient;
        shot.projectileRadius = m_tuning.projectileRadius;
        shot.projectileMass = m_tuning.projectileMass;
        shot.randomSeed = pelletSeed;
        result.shots.push_back(shot);
    }

    ++m_shotSerial;

    const RecoilPoint recoil = m_tuning.recoil.Sample(m_recoilIndex++);
    m_recoilOffset.pitchDegrees += recoil.pitchDegrees * m_tuning.recoil.pitchScale;
    m_recoilOffset.yawDegrees += recoil.yawDegrees * m_tuning.recoil.yawScale;

    m_currentSpread = std::min(maxSpread, m_currentSpread + std::max(0.0f, m_tuning.spread.perShotDegrees));
    result.spreadDegrees = spread;
    result.viewRecoil = m_recoilOffset;
}

WeaponTickResult Weapon::Update(
    float deltaSeconds,
    const WeaponInput& input,
    const Vector3& muzzlePosition,
    const Vector3& aimDirection,
    std::uint32_t randomSeed) {
    WeaponTickResult result;
    const float delta = std::max(0.0f, deltaSeconds);

    m_fireCooldown -= delta;
    RecoverRecoil(delta);
    RecoverSpread(delta, BaseSpreadDegrees(input));

    if (m_reloading) {
        m_reloadRemaining -= delta;
        if (m_reloadRemaining <= 0.0f) {
            CompleteReload();
            result.reloadCompleted = true;
        }
    }

    if (input.reloadPressed && !m_reloading) {
        result.reloadStarted = StartReload();
    }

    if (!m_reloading) {
        const bool triggerWantsShot = input.triggerPressed
            || (m_tuning.automatic && input.triggerHeld);

        if (triggerWantsShot) {
            if (m_roundsInMagazine <= 0) {
                if (m_tuning.autoReloadOnEmpty && m_reserveAmmo != 0) {
                    result.reloadStarted = StartReload() || result.reloadStarted;
                }
            } else {
                bool fireAuthorized = true;
                if (!m_tuning.automatic) {
                    fireAuthorized = input.triggerPressed && !m_semiAutoLatch;
                    if (fireAuthorized) {
                        m_semiAutoLatch = true;
                    }
                }

                if (fireAuthorized) {
                    const float roundsPerMinute = std::max(1.0f, m_tuning.roundsPerMinute);
                    const float shotInterval = 60.0f / roundsPerMinute;
                    int catchUpShots = 0;

                    while (m_roundsInMagazine > 0
                        && m_fireCooldown <= 0.0f
                        && catchUpShots < kMaxCatchUpShotsPerUpdate) {
                        EmitShot(result, muzzlePosition, aimDirection, randomSeed);
                        --m_roundsInMagazine;
                        ++result.shotsFired;
                        ++catchUpShots;
                        m_fireCooldown += shotInterval;

                        if (!m_tuning.automatic) {
                            break;
                        }
                    }

                    if (m_roundsInMagazine <= 0
                        && m_tuning.autoReloadOnEmpty
                        && m_reserveAmmo != 0) {
                        result.reloadStarted = StartReload() || result.reloadStarted;
                    }
                }
            }
        }
    }

    if (!input.triggerHeld) {
        m_semiAutoLatch = false;
    }

    // Never bank cooldown while idle, but keep any remaining catch-up debt after
    // a burst that hit the per-tick safety cap.
    if (result.shotsFired == 0) {
        m_fireCooldown = std::max(0.0f, m_fireCooldown);
    }

    result.state = State();
    result.roundsInMagazine = m_roundsInMagazine;
    result.reserveAmmo = m_reserveAmmo;
    if (result.shots.empty()) {
        result.spreadDegrees = m_currentSpread;
        result.viewRecoil = m_recoilOffset;
    }

    return result;
}

} // namespace ag3d::gameplay

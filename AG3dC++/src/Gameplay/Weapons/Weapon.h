#pragma once

#include "GameplayMath.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ag3d::gameplay {

enum class WeaponState : std::uint8_t {
    Ready,
    Reloading,
    Empty,
};

struct RecoilPoint {
    float pitchDegrees = 0.0f;
    float yawDegrees = 0.0f;
};

struct RecoilPattern {
    // Sequential recoil offsets. The pattern repeats after the last point.
    std::vector<RecoilPoint> points;
    float recoveryDegreesPerSecond = 18.0f;
    float pitchScale = 1.0f;
    float yawScale = 1.0f;

    [[nodiscard]] RecoilPoint Sample(std::size_t shotIndex) const noexcept;
};

struct SpreadCone {
    float hipDegrees = 1.2f;
    float aimDegrees = 0.2f;
    float movementPenaltyDegrees = 2.0f;
    float movementSpeedForMaxPenalty = 8.0f;
    float crouchScale = 0.65f;
    float perShotDegrees = 0.12f;
    float maxDegrees = 6.0f;
    float recoveryDegreesPerSecond = 8.0f;
};

// All fields are plain data so an editor layer can expose them directly to ImGui.
struct WeaponTuning {
    float roundsPerMinute = 600.0f;
    float damage = 24.0f;
    float muzzleVelocity = 850.0f;
    float gravityScale = 1.0f;
    float dragCoefficient = 0.0f;
    float maxRange = 500.0f;
    int magazineCapacity = 30;
    int startingReserveAmmo = 210;
    int pelletsPerShot = 1;
    bool automatic = true;
    bool autoReloadOnEmpty = true;
    float reloadSeconds = 2.0f;
    float emptyReloadSeconds = 2.5f;
    float projectileRadius = 0.01f;
    float projectileMass = 0.01f;
    SpreadCone spread;
    RecoilPattern recoil;
};

struct WeaponInput {
    bool triggerHeld = false;
    bool triggerPressed = false;
    bool reloadPressed = false;
    float aimBlend = 0.0f;
    float movementSpeed = 0.0f;
    bool crouched = false;
};

struct WeaponShot {
    Vector3 origin{};
    Vector3 direction{0.0f, 0.0f, 1.0f};
    float spreadDegrees = 0.0f;
    float damage = 0.0f;
    float muzzleVelocity = 0.0f;
    float range = 0.0f;
    float gravityScale = 1.0f;
    float dragCoefficient = 0.0f;
    float projectileRadius = 0.01f;
    float projectileMass = 0.01f;
    std::uint32_t randomSeed = 0;
};

struct WeaponTickResult {
    WeaponState state = WeaponState::Ready;
    int shotsFired = 0;
    int roundsInMagazine = 0;
    int reserveAmmo = 0;
    bool reloadStarted = false;
    bool reloadCompleted = false;
    float spreadDegrees = 0.0f;
    RecoilPoint viewRecoil{};
    std::vector<WeaponShot> shots;
};

class Weapon final {
public:
    explicit Weapon(WeaponTuning tuning = {});

    // Restores the magazine, reserve ammunition, timers, spread and recoil.
    void Reset();

    // Advances all state machines and returns every shot that became due during this tick.
    // The caller supplies a seed so server and client can reproduce spread exactly.
    [[nodiscard]] WeaponTickResult Update(
        float deltaSeconds,
        const WeaponInput& input,
        const Vector3& muzzlePosition,
        const Vector3& aimDirection,
        std::uint32_t randomSeed);

    [[nodiscard]] WeaponTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const WeaponTuning& Tuning() const noexcept { return m_tuning; }

    [[nodiscard]] WeaponState State() const noexcept;
    [[nodiscard]] int RoundsInMagazine() const noexcept { return m_roundsInMagazine; }
    [[nodiscard]] int ReserveAmmo() const noexcept { return m_reserveAmmo; }
    [[nodiscard]] bool IsReloading() const noexcept { return m_reloading; }
    [[nodiscard]] float ReloadRemainingSeconds() const noexcept { return m_reloadRemaining; }
    [[nodiscard]] float CurrentSpreadDegrees() const noexcept { return m_currentSpread; }
    [[nodiscard]] RecoilPoint CurrentRecoil() const noexcept { return m_recoilOffset; }

private:
    [[nodiscard]] float BaseSpreadDegrees(const WeaponInput& input) const noexcept;
    void RecoverRecoil(float deltaSeconds) noexcept;
    void RecoverSpread(float deltaSeconds, float baseSpread) noexcept;
    bool StartReload() noexcept;
    void CompleteReload() noexcept;
    void EmitShot(
        WeaponTickResult& result,
        const Vector3& muzzlePosition,
        const Vector3& aimDirection,
        std::uint32_t randomSeed);

    WeaponTuning m_tuning;
    int m_roundsInMagazine = 0;
    int m_reserveAmmo = 0;
    bool m_reloading = false;
    bool m_semiAutoLatch = false;
    float m_reloadRemaining = 0.0f;
    float m_fireCooldown = 0.0f;
    float m_currentSpread = 0.0f;
    RecoilPoint m_recoilOffset{};
    std::size_t m_recoilIndex = 0;
    std::uint32_t m_shotSerial = 0;
};

} // namespace ag3d::gameplay

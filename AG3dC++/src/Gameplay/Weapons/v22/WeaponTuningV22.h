// =============================================================================
//  Gameplay/Weapons/v22/WeaponTuningV22.h
//  AG3D — weapon archetype table + deterministic weapon state machine (v22).
//
//  Complements BallisticsV22.h: ballistics owns the projectile simulation,
//  this file owns the *weapon* table (damage / fire rate / magazine / reload /
//  spread / seeded recoil pattern / range), the DPS math used by the UI and
//  the balance tools, and a tick-accurate fire + reload state machine that
//  consumes BallisticSim projectiles.
//
//  The table is data (WeaponArchetypeDef, all public fields) so an editor can
//  bind directly; the state machine (WeaponSim) is pure gameplay with no
//  renderer, scene or platform dependency. GameplayWeapons can wrap it by
//  mapping WeaponSimTickResult into WeaponShot and feeding
//  ApplyArchetypeBallistics() into a BallisticSim.
//
//  Hard constraints (same contract as src/Audio/v22, src/PCG/v22 and
//  src/Gameplay/v22):
//    * C++20, no platform headers, no D3D12, no rand(), no time(), no static
//      mutable state. Two sims built from the same archetype and stepped with
//      the same tick count are bit-identical (see v22h_weapons_tests.cpp).
//    * Dependencies: Core/Math/AGMath.h and Gameplay/Weapons/v22/BallisticsV22.h
//      only.
//    * Fixed timestep: Step(dt) accumulates real time and runs N ticks of
//      exactly fixedDt, bounded by maxSubstepsPerFrame. Fire rate, reload and
//      spread/recoil recovery all resolve in whole ticks, so timing is exact
//      in ticks and independent of the host frame rate.
//    * Recoil patterns are generated from a seed (DeterministicRng) instead of
//      being hand-authored, so an archetype serializes to a few numbers.
//    * Serialization is a plain "key=value" text format: no JSON, no external
//      schema, no dependency on a serializer library.
// =============================================================================

#pragma once

#include "BallisticsV22.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ag3d::gameplay::weapons::v22 {

// -----------------------------------------------------------------------------
//  Archetypes. The table order is stable and is part of the save format.
// -----------------------------------------------------------------------------
enum class WeaponArchetypeId : std::uint8_t {
    Pistol = 0,
    SubmachineGun = 1,
    AssaultRifle = 2,
    BattleRifle = 3,
    DesignatedMarksmanRifle = 4,
    SniperRifle = 5,
    LightMachineGun = 6,
    Shotgun = 7,
    Count = 8,
};

// -----------------------------------------------------------------------------
//  Seeded recoil pattern.
// -----------------------------------------------------------------------------
struct RecoilPointV22 {
    float pitchDegrees = 0.0f;
    float yawDegrees = 0.0f;
};

struct RecoilPatternV22 {
    // Sequential recoil offsets, cumulative by construction. The pattern
    // repeats after the last point.
    std::vector<RecoilPointV22> points;
    float recoveryDegreesPerSecond = 18.0f;

    [[nodiscard]] RecoilPointV22 Sample(std::size_t shotIndex) const noexcept {
        if (points.empty()) {
            return {};
        }
        return points[shotIndex % points.size()];
    }
};

// -----------------------------------------------------------------------------
//  Weapon archetype definition (plain data).
// -----------------------------------------------------------------------------
struct WeaponArchetypeDef {
    WeaponArchetypeId id = WeaponArchetypeId::Pistol;
    // Owned by the definition (the static table stores literals, deserialized
    // definitions own their own copy) so a payload never dangles.
    std::string name = "Pistol";

    // Ballistics.
    float damage = 20.0f;
    float muzzleVelocity = 380.0f;
    float maxRange = 220.0f;
    float linearDrag = 0.0f;
    float gravityScale = 1.0f;
    float penetrationPower = 4.0f;   // RHA mm, matches BallisticTuning
    float projectileMass = 0.008f;
    float projectileRadius = 0.009f;
    // Damage falloff is modelled by the ballistic sim (energy retention); the
    // archetype only supplies the muzzle values.
    float rangeDamageRetention = 0.55f;

    // Fire control.
    float roundsPerMinute = 420.0f;
    int magazineCapacity = 12;
    int startingReserveAmmo = 96;
    int pelletsPerShot = 1;
    bool automatic = false;
    bool autoReloadOnEmpty = true;
    float reloadSeconds = 1.8f;         // tactical reload (magazine not empty)
    float emptyReloadSeconds = 2.2f;    // empty reload

    // Spread (degrees, half-angle cone).
    float hipSpreadDegrees = 1.6f;
    float aimSpreadDegrees = 0.35f;
    float perShotSpreadDegrees = 0.35f;
    float maxSpreadDegrees = 5.0f;
    float spreadRecoveryDegreesPerSecond = 6.0f;

    // Seeded recoil generation. BuildRecoilPattern() is a pure function of
    // these five numbers plus recoilSeed.
    std::uint32_t recoilSeed = 0x5245434Fu; // "RECO"
    int recoilPointCount = 8;
    float recoilPitchDegreesPerShot = 0.55f;
    float recoilPitchGrowth = 1.08f;
    float recoilYawJitterDegrees = 0.22f;
    float recoilYawDriftDegrees = 0.10f;
    float recoilRecoveryDegreesPerSecond = 18.0f;

    // FX / debugging.
    std::uint32_t tracerEveryNthProjectile = 5u;

    [[nodiscard]] float ShotIntervalSeconds() const noexcept {
        const float rpm = std::max(1.0f, roundsPerMinute);
        return 60.0f / rpm;
    }
    [[nodiscard]] float RoundsPerSecond() const noexcept {
        return std::max(1.0f, roundsPerMinute) / 60.0f;
    }
    // Damage per second while the trigger is held and the magazine lasts,
    // i.e. one full magazine cycle (magazine firing time + reload).
    [[nodiscard]] float SustainedDps() const noexcept;
    // Damage per second ignoring reloads (burst dps).
    [[nodiscard]] float BurstDps() const noexcept {
        const float pellets = static_cast<float>(std::max(1, pelletsPerShot));
        return damage * pellets * RoundsPerSecond();
    }
    [[nodiscard]] float TimeToEmptySeconds() const noexcept {
        return ShotIntervalSeconds() * static_cast<float>(std::max(1, magazineCapacity));
    }
    // Deterministic, seed driven recoil curve.
    [[nodiscard]] RecoilPatternV22 BuildRecoilPattern() const;
};

// -----------------------------------------------------------------------------
//  Archetype table (static data, read-only).
// -----------------------------------------------------------------------------
class WeaponTable {
public:
    [[nodiscard]] static const WeaponArchetypeDef& Get(WeaponArchetypeId id) noexcept;
    [[nodiscard]] static const WeaponArchetypeDef* Find(const char* name) noexcept;
    [[nodiscard]] static std::size_t Count() noexcept {
        return static_cast<std::size_t>(WeaponArchetypeId::Count);
    }
    [[nodiscard]] static const char* Name(WeaponArchetypeId id) noexcept {
        return Get(id).name.c_str();
    }
};

// Applies an archetype's ballistic parameters to a BallisticTuning so a host
// can tune one sim for a weapon without duplicating the numbers.
void ApplyArchetypeBallistics(const WeaponArchetypeDef& def, BallisticTuning& tuning) noexcept;

// Deterministic cone sampling (same construction as
// ag3d::gameplay::SampleCone, kept local so this module never includes
// GameplayMath.h).
[[nodiscard]] Vector3 SampleDirectionInCone(
    const Vector3& axis,
    float halfAngleRadians,
    DeterministicRng& rng) noexcept;

// Applies the accumulated view recoil (yaw/pitch degrees) to an aim
// direction. Euler order is pitch-then-yaw, matching the editor convention.
[[nodiscard]] Vector3 ApplyRecoilToDirection(
    const Vector3& direction,
    float yawDegrees,
    float pitchDegrees) noexcept;

// -----------------------------------------------------------------------------
//  Weapon state machine.
// -----------------------------------------------------------------------------
enum class WeaponSimState : std::uint8_t {
    Ready = 0,
    Reloading = 1,
    Empty = 2,
};

struct WeaponSimInput {
    bool fireHeld = false;
    bool firePressed = false;
    bool reloadPressed = false;
    bool aiming = false;
    // Seed mixed into every shot's RNG so server/client reproduce spread.
    std::uint32_t randomSeed = 0u;
    // Muzzle world position and aim direction for this tick.
    Vector3 origin{};
    Vector3 direction{0.0f, 0.0f, 1.0f};
};

// One shot as produced by the state machine; the host turns this into a
// BallisticSim::Spawn()+projectile or into a hitscan ray.
struct WeaponSimShot {
    Vector3 origin{};
    Vector3 direction{0.0f, 0.0f, 1.0f};
    float spreadDegrees = 0.0f;
    float damage = 0.0f;
    float muzzleVelocity = 0.0f;
    float range = 0.0f;
    float dragCoefficient = 0.0f;
    float gravityScale = 1.0f;
    float penetrationPower = 0.0f;
    std::uint32_t randomSeed = 0u;
    // Index of the shot inside the archetype's recoil pattern.
    std::uint32_t recoilIndex = 0u;
};

struct WeaponSimTickResult {
    WeaponSimState state = WeaponSimState::Ready;
    int shotsFired = 0;
    int roundsInMagazine = 0;
    int reserveAmmo = 0;
    bool reloadStarted = false;
    bool reloadCompleted = false;
    float spreadDegrees = 0.0f;
    RecoilPointV22 viewRecoil{};
    std::vector<WeaponSimShot> shots;
};

// Full state snapshot: used by the editor, by save games and by the plain
// text (de)serializer.
struct WeaponSimSnapshot {
    WeaponArchetypeId archetype = WeaponArchetypeId::Pistol;
    int roundsInMagazine = 0;
    int reserveAmmo = 0;
    bool reloading = false;
    int reloadTicksRemaining = 0;
    int cooldownTicks = 0;
    std::uint32_t shotSerial = 0;
    std::uint32_t recoilIndex = 0;
    float spreadDegrees = 0.0f;
    float recoilPitchDegrees = 0.0f;
    float recoilYawDegrees = 0.0f;
    std::uint64_t ticks = 0;
    bool semiAutoLatch = false;
    float fixedDt = 1.0f / 60.0f;
};

class WeaponSim final {
public:
    WeaponSim() = default;
    explicit WeaponSim(const WeaponArchetypeDef& def, float fixedDt = 1.0f / 60.0f);

    void Reset() noexcept;
    void SetArchetype(const WeaponArchetypeDef& def) noexcept;
    void SetFixedDt(float dt) noexcept;

    [[nodiscard]] const WeaponArchetypeDef& Archetype() const noexcept { return m_def; }
    [[nodiscard]] const RecoilPatternV22& RecoilPattern() const noexcept { return m_pattern; }
    [[nodiscard]] float FixedDt() const noexcept { return m_fixedDt; }

    // Advances the weapon. `dt` is real frame time; the sim converts it to
    // whole fixedDt ticks, bounded by maxSubstepsPerFrame.
    void Step(float dt, const WeaponSimInput& input) noexcept;
    // Runs exactly one fixed tick. Step() is the public entry point.
    void Tick(const WeaponSimInput& input) noexcept;

    [[nodiscard]] const WeaponSimTickResult& Result() const noexcept { return m_result; }
    // Current state machine state (Reloading / Empty / Ready).
    [[nodiscard]] WeaponSimState State() const noexcept;
    [[nodiscard]] int RoundsInMagazine() const noexcept { return m_roundsInMagazine; }
    [[nodiscard]] int ReserveAmmo() const noexcept { return m_reserveAmmo; }
    [[nodiscard]] bool IsReloading() const noexcept { return m_reloading; }
    [[nodiscard]] int ReloadTicksRemaining() const noexcept { return m_reloadTicks; }
    [[nodiscard]] int FireIntervalTicks() const noexcept;
    [[nodiscard]] int ReloadTicks(bool fromEmpty) const noexcept;
    [[nodiscard]] std::uint64_t TickCount() const noexcept { return m_ticks; }
    // Monotonic shot counter (each trigger pull consumes one serial).
    [[nodiscard]] std::uint32_t ShotSerial() const noexcept { return m_shotSerial; }
    [[nodiscard]] float CurrentSpreadDegrees() const noexcept { return m_spreadDegrees; }
    [[nodiscard]] RecoilPointV22 CurrentRecoil() const noexcept;

    // Snapshot / plain text serialization (no JSON).
    [[nodiscard]] WeaponSimSnapshot Snapshot() const noexcept;
    void ApplySnapshot(const WeaponSimSnapshot& snapshot) noexcept;

private:
    bool StartReload(bool fromEmpty) noexcept;
    void CompleteReload() noexcept;
    void Fire() noexcept;
    void Recover(float tickDt) noexcept;

    WeaponArchetypeDef m_def{};
    RecoilPatternV22 m_pattern{};
    WeaponSimInput m_input{};
    int m_roundsInMagazine = 0;
    int m_reserveAmmo = 0;
    bool m_reloading = false;
    int m_reloadTicks = 0;
    int m_reloadTotalTicks = 0;
    int m_cooldownTicks = 0;
    std::uint32_t m_shotSerial = 0u;
    std::uint32_t m_recoilIndex = 0u;
    float m_spreadDegrees = 0.0f;
    float m_recoilPitchDegrees = 0.0f;
    float m_recoilYawDegrees = 0.0f;
    std::uint64_t m_ticks = 0u;
    bool m_semiAutoLatch = false;
    float m_fixedDt = 1.0f / 60.0f;
    float m_accumulator = 0.0f;
    WeaponSimTickResult m_result{};
};

// -----------------------------------------------------------------------------
//  Plain text (de)serialization. Line oriented, "key=value", no JSON.
//  Header line: "AG3D.WEAPON.DEF.1" / "AG3D.WEAPON.STATE.1".
// -----------------------------------------------------------------------------
[[nodiscard]] bool SerializeWeaponDef(const WeaponArchetypeDef& def, std::string& out);
[[nodiscard]] bool DeserializeWeaponDef(const char* data, std::size_t size, WeaponArchetypeDef& out);

[[nodiscard]] bool SerializeWeaponSim(const WeaponSim& sim, std::string& out);
[[nodiscard]] bool DeserializeWeaponSim(const char* data, std::size_t size, WeaponSim& out);

[[nodiscard]] bool SerializeWeaponSnapshot(const WeaponSimSnapshot& snapshot, std::string& out);
[[nodiscard]] bool DeserializeWeaponSnapshot(const char* data, std::size_t size, WeaponSimSnapshot& out);

} // namespace ag3d::gameplay::weapons::v22
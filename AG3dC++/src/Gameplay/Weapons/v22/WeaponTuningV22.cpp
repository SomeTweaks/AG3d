// =============================================================================
//  Gameplay/Weapons/v22/WeaponTuningV22.cpp
//  See WeaponTuningV22.h for the module contract. Renderer-free, deterministic,
//  fixed-timestep. No platform headers, no rand(), no time(), no statics.
// =============================================================================

#include "WeaponTuningV22.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ag3d::gameplay::weapons::v22 {

namespace {

// Upper bound on ticks consumed per Step(); protects the host from a death
// spiral after a long stall without introducing nondeterminism.
constexpr int kMaxSubstepsPerTick = 8;

constexpr char kWeaponDefHeader[] = "AG3D.WEAPON.DEF.1";
constexpr char kWeaponStateHeader[] = "AG3D.WEAPON.STATE.1";

[[nodiscard]] float SanitizeDt(float value) noexcept {
    if (!std::isfinite(value) || value <= 0.0f) {
        return 1.0f / 60.0f;
    }
    return std::clamp(value, 1.0f / 1000.0f, 1.0f / 20.0f);
}

// Static archetype table. Built once, never mutated at runtime.
const WeaponArchetypeDef kArchetypes[] = {
    // Pistol
    WeaponArchetypeDef{
        WeaponArchetypeId::Pistol, "Pistol",
        /*damage*/ 26.0f, /*muzzleVelocity*/ 380.0f, /*maxRange*/ 220.0f,
        /*linearDrag*/ 0.0f, /*gravityScale*/ 1.0f, /*penetrationPower*/ 4.0f,
        /*projectileMass*/ 0.008f, /*projectileRadius*/ 0.009f,
        /*rangeDamageRetention*/ 0.55f,
        /*roundsPerMinute*/ 420.0f, /*magazineCapacity*/ 12, /*startingReserveAmmo*/ 96,
        /*pelletsPerShot*/ 1, /*automatic*/ false, /*autoReloadOnEmpty*/ true,
        /*reloadSeconds*/ 1.8f, /*emptyReloadSeconds*/ 2.2f,
        /*hipSpread*/ 1.6f, /*aimSpread*/ 0.35f, /*perShotSpread*/ 0.35f,
        /*maxSpread*/ 5.0f, /*spreadRecovery*/ 6.0f,
        /*recoilSeed*/ 0x5245434Fu, /*recoilPointCount*/ 6,
        /*recoilPitchPerShot*/ 0.75f, /*recoilPitchGrowth*/ 1.05f,
        /*recoilYawJitter*/ 0.20f, /*recoilYawDrift*/ 0.10f,
        /*recoilRecoveryDegPerSec*/ 26.0f,
        /*tracerEveryNthProjectile*/ 5u,
    },
    // Submachine gun
    WeaponArchetypeDef{
        WeaponArchetypeId::SubmachineGun, "SubmachineGun",
        18.0f, 400.0f, 180.0f,
        0.0f, 1.0f, 3.0f,
        0.006f, 0.009f, 0.50f,
        900.0f, 32, 192,
        1, true, true,
        2.1f, 2.5f,
        2.6f, 0.75f, 0.45f,
        7.0f, 8.0f,
        0x52454331u, 8,
        0.40f, 1.07f, 0.26f, 0.14f,
        22.0f,
        6u,
    },
    // Assault rifle
    WeaponArchetypeDef{
        WeaponArchetypeId::AssaultRifle, "AssaultRifle",
        24.0f, 880.0f, 420.0f,
        0.0f, 1.0f, 10.0f,
        0.011f, 0.008f, 0.60f,
        600.0f, 30, 210,
        1, true, true,
        2.2f, 2.6f,
        1.4f, 0.30f, 0.22f,
        6.0f, 9.0f,
        0x52454341u, 10,
        0.52f, 1.06f, 0.22f, 0.12f,
        18.0f,
        5u,
    },
    // Battle rifle
    WeaponArchetypeDef{
        WeaponArchetypeId::BattleRifle, "BattleRifle",
        34.0f, 940.0f, 520.0f,
        0.0f, 1.0f, 16.0f,
        0.013f, 0.008f, 0.65f,
        450.0f, 20, 160,
        1, true, true,
        2.4f, 2.9f,
        1.2f, 0.25f, 0.20f,
        5.5f, 8.5f,
        0x52454342u, 9,
        0.62f, 1.07f, 0.20f, 0.10f,
        16.0f,
        4u,
    },
    // Designated marksman rifle
    WeaponArchetypeDef{
        WeaponArchetypeId::DesignatedMarksmanRifle, "DesignatedMarksmanRifle",
        46.0f, 980.0f, 700.0f,
        0.05f, 1.0f, 20.0f,
        0.014f, 0.008f, 0.70f,
        330.0f, 15, 120,
        1, false, true,
        2.6f, 3.1f,
        0.8f, 0.15f, 0.16f,
        4.0f, 7.0f,
        0x52454344u, 8,
        0.80f, 1.09f, 0.14f, 0.06f,
        15.0f,
        3u,
    },
    // Sniper rifle
    WeaponArchetypeDef{
        WeaponArchetypeId::SniperRifle, "SniperRifle",
        115.0f, 1100.0f, 1200.0f,
        0.02f, 1.0f, 40.0f,
        0.018f, 0.009f, 0.75f,
        55.0f, 5, 40,
        1, false, true,
        3.2f, 3.7f,
        2.4f, 0.05f, 0.30f,
        6.0f, 5.0f,
        0x5245534Eu, 5,
        1.60f, 1.12f, 0.10f, 0.04f,
        12.0f,
        1u,
    },
    // Light machine gun
    WeaponArchetypeDef{
        WeaponArchetypeId::LightMachineGun, "LightMachineGun",
        27.0f, 900.0f, 460.0f,
        0.0f, 1.0f, 14.0f,
        0.013f, 0.008f, 0.62f,
        700.0f, 100, 300,
        1, true, true,
        4.2f, 4.6f,
        1.8f, 0.35f, 0.28f,
        7.5f, 6.5f,
        0x5245434Cu, 12,
        0.45f, 1.05f, 0.30f, 0.18f,
        14.0f,
        7u,
    },
    // Shotgun
    WeaponArchetypeDef{
        WeaponArchetypeId::Shotgun, "Shotgun",
        14.0f, 320.0f, 90.0f,
        0.0f, 1.0f, 2.0f,
        0.012f, 0.012f, 0.45f,
        75.0f, 8, 64,
        9, false, true,
        3.4f, 3.8f,
        4.5f, 1.8f, 0.6f,
        9.0f, 10.0f,
        0x52455348u, 6,
        1.10f, 1.04f, 0.35f, 0.20f,
        24.0f,
        2u,
    },
};

constexpr std::size_t kArchetypeCount = sizeof(kArchetypes) / sizeof(kArchetypes[0]);

[[nodiscard]] std::size_t ArchetypeIndex(WeaponArchetypeId id) noexcept {
    const auto value = static_cast<std::size_t>(id);
    return (value < kArchetypeCount) ? value : 0u;
}

void AppendKey(std::string& out, const char* key, const char* value) {
    out += key;
    out += '=';
    out += value;
    out += '\n';
}

void AppendKey(std::string& out, const char* key, float value) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(value));
    AppendKey(out, key, buffer);
}

void AppendKey(std::string& out, const char* key, int value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%d", value);
    AppendKey(out, key, buffer);
}

void AppendKey(std::string& out, const char* key, std::uint32_t value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%u", value);
    AppendKey(out, key, buffer);
}

void AppendKey(std::string& out, const char* key, std::uint64_t value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%llu", static_cast<unsigned long long>(value));
    AppendKey(out, key, buffer);
}

void AppendKey(std::string& out, const char* key, bool value) {
    AppendKey(out, key, value ? 1 : 0);
}

// Minimal line scanner: finds "key=value" and returns the value or nullptr.
[[nodiscard]] const char* FindValue(const char* data, std::size_t size, const char* key) noexcept {
    const std::size_t keyLength = std::strlen(key);
    std::size_t offset = 0u;
    while (offset < size) {
        std::size_t lineEnd = offset;
        while (lineEnd < size && data[lineEnd] != '\n' && data[lineEnd] != '\r') {
            ++lineEnd;
        }
        if (lineEnd - offset > keyLength + 1u
            && std::strncmp(data + offset, key, keyLength) == 0
            && data[offset + keyLength] == '=') {
            return data + offset + keyLength + 1u;
        }
        offset = (lineEnd < size) ? lineEnd + 1u : size;
    }
    return nullptr;
}

// Copies the value of `key` into `out` (line scoped, NUL terminated). Returns
// false when the key is absent.
bool ReadText(
    const char* data,
    std::size_t size,
    const char* key,
    char* out,
    std::size_t outCapacity) noexcept {
    const char* value = FindValue(data, size, key);
    if (value == nullptr || outCapacity == 0u) {
        return false;
    }
    std::size_t length = 0u;
    while (value[length] != '\0' && value[length] != '\n' && value[length] != '\r') {
        ++length;
    }
    if (length >= outCapacity) {
        length = outCapacity - 1u;
    }
    std::memcpy(out, value, length);
    out[length] = '\0';
    return true;
}

// Parses the value of `key` into `out`. Returns false when the key is absent
// or the value is not a number (so callers can reject truncated payloads).
bool ReadFloat(const char* data, std::size_t size, const char* key, float& out) noexcept {
    const char* value = FindValue(data, size, key);
    if (value == nullptr) {
        return false;
    }
    char* end = nullptr;
    const float parsed = std::strtof(value, &end);
    if (end == value) {
        return false;
    }
    out = parsed;
    return true;
}

bool ReadInt(const char* data, std::size_t size, const char* key, int& out) noexcept {
    const char* value = FindValue(data, size, key);
    if (value == nullptr) {
        return false;
    }
    char* end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    if (end == value) {
        return false;
    }
    out = static_cast<int>(parsed);
    return true;
}

bool ReadBool(const char* data, std::size_t size, const char* key, bool& out) noexcept {
    int parsed = 0;
    if (!ReadInt(data, size, key, parsed)) {
        return false;
    }
    out = (parsed != 0);
    return true;
}

[[nodiscard]] bool ReadText(const char* data, std::size_t size, const char* key, const char*& out) noexcept {
    const char* value = FindValue(data, size, key);
    if (value == nullptr) {
        return false;
    }
    out = value;
    return true;
}

bool ReadUInt64(const char* data, std::size_t size, const char* key, std::uint64_t& out) noexcept {
    const char* value = FindValue(data, size, key);
    if (value == nullptr) {
        return false;
    }
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(value, &end, 10);
    if (end == value) {
        return false;
    }
    out = static_cast<std::uint64_t>(parsed);
    return true;
}

[[nodiscard]] bool StartsWith(const char* data, std::size_t size, const char* prefix) noexcept {
    const std::size_t length = std::strlen(prefix);
    return size >= length && std::strncmp(data, prefix, length) == 0;
}

} // namespace

float WeaponArchetypeDef::SustainedDps() const noexcept {
    const int magazine = std::max(1, magazineCapacity);
    const float fireTime = ShotIntervalSeconds() * static_cast<float>(magazine);
    const float reload = std::max(0.0f, reloadSeconds);
    const float cycle = fireTime + reload;
    const float pellets = static_cast<float>(std::max(1, pelletsPerShot));
    return (damage * pellets * static_cast<float>(magazine)) / cycle;
}

RecoilPatternV22 WeaponArchetypeDef::BuildRecoilPattern() const {
    RecoilPatternV22 pattern{};
    pattern.recoveryDegreesPerSecond = std::max(0.0f, recoilRecoveryDegreesPerSecond);

    const int pointCount = std::max(1, recoilPointCount);
    DeterministicRng rng(recoilSeed);

    float pitch = 0.0f;
    for (int i = 0; i < pointCount; ++i) {
        // Cumulative climb, damped by an authorable growth factor so long
        // bursts feel increasingly vertical but never explode numerically.
        const float growth = std::pow(std::max(1.0e-3f, recoilPitchGrowth), static_cast<float>(i));
        pitch += recoilPitchDegreesPerShot * growth;

        RecoilPointV22 point{};
        point.pitchDegrees = pitch;
        const float drift = recoilYawDriftDegrees * ((i % 2 == 0) ? 1.0f : -1.0f);
        point.yawDegrees = rng.NextRange(-recoilYawJitterDegrees, recoilYawJitterDegrees) + drift;
        pattern.points.push_back(point);
    }
    return pattern;
}

const WeaponArchetypeDef& WeaponTable::Get(WeaponArchetypeId id) noexcept {
    return kArchetypes[ArchetypeIndex(id)];
}

const WeaponArchetypeDef* WeaponTable::Find(const char* name) noexcept {
    if (name == nullptr) {
        return nullptr;
    }
    for (const WeaponArchetypeDef& def : kArchetypes) {
        if (def.name == name) {
            return &def;
        }
    }
    return nullptr;
}

void ApplyArchetypeBallistics(const WeaponArchetypeDef& def, BallisticTuning& tuning) noexcept {
    tuning.gravityScale = def.gravityScale;
    tuning.linearDrag = std::max(0.0f, def.linearDrag);
    tuning.maxRange = std::max(0.0f, def.maxRange);
    tuning.penetrationPower = std::max(0.0f, def.penetrationPower);
    tuning.baseDamage = std::max(0.0f, def.damage);
    tuning.tracerEveryNthProjectile = std::max(1u, def.tracerEveryNthProjectile);
}

Vector3 SampleDirectionInCone(
    const Vector3& axis,
    float halfAngleRadians,
    DeterministicRng& rng) noexcept {
    const Vector3 forward = Normalize(axis);
    if (halfAngleRadians <= 0.0f) {
        return forward;
    }

    const float clamped = std::clamp(halfAngleRadians, 0.0f, kPi);
    const float cosineLimit = std::cos(clamped);
    const float radial = rng.NextFloat01();
    const float cosineTheta = 1.0f - radial * (1.0f - cosineLimit);
    const float sineTheta = std::sqrt(std::max(0.0f, 1.0f - cosineTheta * cosineTheta));
    const float azimuth = rng.NextFloat01() * kTwoPi;

    const Vector3 right = AnyOrthogonal(forward);
    const Vector3 up = Cross(forward, right);
    return Normalize(
        forward * cosineTheta
            + right * (std::cos(azimuth) * sineTheta)
            + up * (std::sin(azimuth) * sineTheta),
        forward);
}

Vector3 ApplyRecoilToDirection(
    const Vector3& direction,
    float yawDegrees,
    float pitchDegrees) noexcept {
    const Vector3 forward = Normalize(direction);
    if (std::abs(yawDegrees) <= kEpsilon && std::abs(pitchDegrees) <= kEpsilon) {
        return forward;
    }
    const Quat rotation = Quat::FromEuler(
        DegreesToRadians(pitchDegrees), DegreesToRadians(yawDegrees), 0.0f);
    return Normalize(rotation.Rotate(forward), forward);
}

// -----------------------------------------------------------------------------
//  WeaponSim
// -----------------------------------------------------------------------------

WeaponSim::WeaponSim(const WeaponArchetypeDef& def, float fixedDt) {
    SetArchetype(def);
    SetFixedDt(fixedDt);
}

WeaponSimState WeaponSim::State() const noexcept {
    if (m_reloading) {
        return WeaponSimState::Reloading;
    }
    if (m_roundsInMagazine <= 0) {
        return WeaponSimState::Empty;
    }
    return WeaponSimState::Ready;
}

void WeaponSim::SetArchetype(const WeaponArchetypeDef& def) noexcept {
    m_def = def;
    m_pattern = m_def.BuildRecoilPattern();
    Reset();
}

void WeaponSim::SetFixedDt(float dt) noexcept {
    m_fixedDt = SanitizeDt(dt);
    m_accumulator = 0.0f;
}

void WeaponSim::Reset() noexcept {
    m_roundsInMagazine = std::max(0, m_def.magazineCapacity);
    m_reserveAmmo = m_def.startingReserveAmmo;
    m_reloading = false;
    m_reloadTicks = 0;
    m_reloadTotalTicks = 0;
    m_cooldownTicks = 0;
    m_shotSerial = 0u;
    m_recoilIndex = 0u;
    m_spreadDegrees = std::max(0.0f, m_def.hipSpreadDegrees);
    m_recoilPitchDegrees = 0.0f;
    m_recoilYawDegrees = 0.0f;
    m_ticks = 0u;
    m_semiAutoLatch = false;
    m_accumulator = 0.0f;
    m_result = WeaponSimTickResult{};
    m_result.state = WeaponSimState::Ready;
    m_result.roundsInMagazine = m_roundsInMagazine;
    m_result.reserveAmmo = m_reserveAmmo;
}

int WeaponSim::FireIntervalTicks() const noexcept {
    const float intervalSeconds = m_def.ShotIntervalSeconds();
    const float ticksF = intervalSeconds / m_fixedDt;
    const int ticks = static_cast<int>(ticksF + 0.5f);
    return std::max(1, ticks);
}

int WeaponSim::ReloadTicks(bool fromEmpty) const noexcept {
    const float seconds = fromEmpty ? m_def.emptyReloadSeconds : m_def.reloadSeconds;
    const float ticksF = std::max(0.0f, seconds) / m_fixedDt;
    return static_cast<int>(ticksF + 0.4f); // round up: never finish early
}

void WeaponSim::Step(float dt, const WeaponSimInput& input) noexcept {
    if (!std::isfinite(dt) || dt <= 0.0f) {
        return;
    }

    // Per-frame aggregates: Step() merges every fixed tick it ran.
    int shotsFired = 0;
    bool reloadStarted = false;
    bool reloadCompleted = false;
    std::vector<WeaponSimShot> frameShots;

    m_accumulator += dt;
    int steps = 0;
    while (m_accumulator >= m_fixedDt && steps < kMaxSubstepsPerTick) {
        m_accumulator -= m_fixedDt;
        Tick(input);
        ++steps;

        shotsFired += m_result.shotsFired;
        reloadStarted = reloadStarted || m_result.reloadStarted;
        reloadCompleted = reloadCompleted || m_result.reloadCompleted;
        frameShots.insert(frameShots.end(), m_result.shots.begin(), m_result.shots.end());
    }
    if (m_accumulator >= m_fixedDt) {
        m_accumulator = 0.0f; // substep cap reached: drop the excess
    }

    m_result.shots = std::move(frameShots);
    m_result.shotsFired = shotsFired;
    m_result.reloadStarted = reloadStarted;
    m_result.reloadCompleted = reloadCompleted;
    m_result.state = State();
    m_result.roundsInMagazine = m_roundsInMagazine;
    m_result.reserveAmmo = m_reserveAmmo;
    m_result.spreadDegrees = m_spreadDegrees;
    m_result.viewRecoil = CurrentRecoil();
}

void WeaponSim::Tick(const WeaponSimInput& input) noexcept {
    ++m_ticks;
    m_input = input;

    // Per-tick result (Step() aggregates these).
    m_result.shots.clear();
    m_result.shotsFired = 0;
    m_result.reloadStarted = false;
    m_result.reloadCompleted = false;

    // 1. Reload timer.
    if (m_reloading) {
        --m_reloadTicks;
        if (m_reloadTicks <= 0) {
            CompleteReload();
            m_result.reloadCompleted = true;
        }
    }

    // 2. Manual reload request (ignored while already reloading).
    if (input.reloadPressed && !m_reloading) {
        const bool fromEmpty = (m_roundsInMagazine == 0);
        if (StartReload(fromEmpty)) {
            m_result.reloadStarted = true;
        }
    }

    // 3. Trigger.
    if (!m_reloading) {
        const bool wantsShot = input.firePressed || (m_def.automatic && input.fireHeld);
        if (wantsShot) {
            if (m_roundsInMagazine <= 0) {
                if (m_def.autoReloadOnEmpty && m_reserveAmmo != 0) {
                    if (StartReload(true)) {
                        m_result.reloadStarted = true;
                    }
                }
            } else {
                bool authorized = true;
                if (!m_def.automatic) {
                    authorized = input.firePressed && !m_semiAutoLatch;
                    if (authorized) {
                        m_semiAutoLatch = true;
                    }
                }

                if (authorized && m_cooldownTicks <= 0) {
                    Fire();
                    --m_roundsInMagazine; // consume the round that was fired
                    m_cooldownTicks += FireIntervalTicks();
                    ++m_result.shotsFired;

                    if (m_roundsInMagazine <= 0 && m_def.autoReloadOnEmpty && m_reserveAmmo != 0) {
                        if (StartReload(true)) {
                            m_result.reloadStarted = true;
                        }
                    }
                }
            }
        }
    }

    // 4. Semi-auto latch release.
    if (!input.fireHeld) {
        m_semiAutoLatch = false;
    }

    // 5. Fire cooldown, spread and recoil recovery (whole ticks).
    if (m_cooldownTicks > 0) {
        --m_cooldownTicks;
    }
    Recover(m_fixedDt);

    m_result.state = State();
    m_result.roundsInMagazine = m_roundsInMagazine;
    m_result.reserveAmmo = m_reserveAmmo;
}

bool WeaponSim::StartReload(bool fromEmpty) noexcept {
    if (m_reloading) {
        return false;
    }
    const int capacity = std::max(0, m_def.magazineCapacity);
    if (capacity <= 0) {
        return false;
    }
    if (m_roundsInMagazine >= capacity) {
        return false;
    }
    if (m_reserveAmmo == 0) {
        return false;
    }

    m_reloading = true;
    const int ticks = ReloadTicks(fromEmpty);
    m_reloadTicks = ticks;
    m_reloadTotalTicks = ticks;
    return true;
}

void WeaponSim::CompleteReload() noexcept {
    const int capacity = std::max(0, m_def.magazineCapacity);
    const int needed = std::max(0, capacity - m_roundsInMagazine);
    if (needed > 0) {
        if (m_reserveAmmo < 0) {
            m_roundsInMagazine = capacity; // infinite reserve
        } else {
            const int transferred = std::min(needed, m_reserveAmmo);
            m_roundsInMagazine += transferred;
            m_reserveAmmo -= transferred;
        }
    }
    m_reloading = false;
    m_reloadTicks = 0;
    m_reloadTotalTicks = 0;
}

void WeaponSim::Fire() noexcept {
    const WeaponSimInput& input = m_input;
    const float maxSpread = std::max(0.0f, m_def.maxSpreadDegrees);
    const float spread = std::clamp(m_spreadDegrees, 0.0f, maxSpread);
    const float halfAngle = DegreesToRadians(spread);
    const Vector3 recoiledAim = ApplyRecoilToDirection(
        input.direction, m_recoilYawDegrees, m_recoilPitchDegrees);

    const std::uint32_t shotSeed = HashCombine(
        HashCombine(input.randomSeed, m_shotSerial), 0x53484F54u); // "SHOT"
    const int pellets = std::max(1, m_def.pelletsPerShot);

    for (int pellet = 0; pellet < pellets; ++pellet) {
        const std::uint32_t pelletSeed = HashCombine(shotSeed, static_cast<std::uint32_t>(pellet));
        DeterministicRng pelletRng(pelletSeed);

        WeaponSimShot shot{};
        shot.origin = input.origin;
        shot.direction = SampleDirectionInCone(recoiledAim, halfAngle, pelletRng);
        shot.spreadDegrees = spread;
        shot.damage = m_def.damage;
        shot.muzzleVelocity = m_def.muzzleVelocity;
        shot.range = m_def.maxRange;
        shot.dragCoefficient = m_def.linearDrag;
        shot.gravityScale = m_def.gravityScale;
        shot.penetrationPower = m_def.penetrationPower;
        shot.randomSeed = pelletSeed;
        shot.recoilIndex = m_recoilIndex;
        m_result.shots.push_back(shot);
    }

    ++m_shotSerial;

    // Recoil: the pattern is cumulative, so the view offset is the pattern
    // point, not a running sum (which would diverge after a wrap).
    const RecoilPointV22 recoil = m_pattern.Sample(m_recoilIndex);
    ++m_recoilIndex;
    m_recoilPitchDegrees = recoil.pitchDegrees;
    m_recoilYawDegrees = recoil.yawDegrees;
    m_result.viewRecoil = recoil;

    m_spreadDegrees = std::min(maxSpread,
        m_spreadDegrees + std::max(0.0f, m_def.perShotSpreadDegrees));
    m_result.spreadDegrees = spread;
}

void WeaponSim::Recover(float tickDt) noexcept {
    const float recovery = std::max(0.0f, m_def.spreadRecoveryDegreesPerSecond) * tickDt;
    const float base = m_input.aiming
        ? std::max(0.0f, m_def.aimSpreadDegrees)
        : std::max(0.0f, m_def.hipSpreadDegrees);
    m_spreadDegrees = std::max(base, m_spreadDegrees - recovery);
    m_spreadDegrees = std::min(m_spreadDegrees, std::max(0.0f, m_def.maxSpreadDegrees));

    const float recoilRecovery =
        std::max(0.0f, m_pattern.recoveryDegreesPerSecond) * tickDt;
    m_recoilPitchDegrees = MoveTowards(m_recoilPitchDegrees, 0.0f, recoilRecovery);
    m_recoilYawDegrees = MoveTowards(m_recoilYawDegrees, 0.0f, recoilRecovery);
}

RecoilPointV22 WeaponSim::CurrentRecoil() const noexcept {
    return RecoilPointV22{m_recoilPitchDegrees, m_recoilYawDegrees};
}

WeaponSimSnapshot WeaponSim::Snapshot() const noexcept {
    WeaponSimSnapshot snapshot{};
    snapshot.archetype = m_def.id;
    snapshot.roundsInMagazine = m_roundsInMagazine;
    snapshot.reserveAmmo = m_reserveAmmo;
    snapshot.reloading = m_reloading;
    snapshot.reloadTicksRemaining = m_reloadTicks;
    snapshot.cooldownTicks = m_cooldownTicks;
    snapshot.shotSerial = m_shotSerial;
    snapshot.recoilIndex = m_recoilIndex;
    snapshot.spreadDegrees = m_spreadDegrees;
    snapshot.recoilPitchDegrees = m_recoilPitchDegrees;
    snapshot.recoilYawDegrees = m_recoilYawDegrees;
    snapshot.ticks = m_ticks;
    snapshot.semiAutoLatch = m_semiAutoLatch;
    snapshot.fixedDt = m_fixedDt;
    return snapshot;
}

void WeaponSim::ApplySnapshot(const WeaponSimSnapshot& snapshot) noexcept {
    m_roundsInMagazine = snapshot.roundsInMagazine;
    m_reserveAmmo = snapshot.reserveAmmo;
    m_reloading = snapshot.reloading;
    m_reloadTicks = snapshot.reloadTicksRemaining;
    m_reloadTotalTicks = snapshot.reloadTicksRemaining;
    m_cooldownTicks = snapshot.cooldownTicks;
    m_shotSerial = snapshot.shotSerial;
    m_recoilIndex = snapshot.recoilIndex;
    m_spreadDegrees = snapshot.spreadDegrees;
    m_recoilPitchDegrees = snapshot.recoilPitchDegrees;
    m_recoilYawDegrees = snapshot.recoilYawDegrees;
    m_ticks = snapshot.ticks;
    m_semiAutoLatch = snapshot.semiAutoLatch;
    m_fixedDt = SanitizeDt(snapshot.fixedDt);
}

// -----------------------------------------------------------------------------
//  Plain text (de)serialization.
// -----------------------------------------------------------------------------

bool SerializeWeaponDef(const WeaponArchetypeDef& def, std::string& out) {
    out.clear();
    out += kWeaponDefHeader;
    out += '\n';
    AppendKey(out, "id", static_cast<int>(def.id));
    AppendKey(out, "name", def.name.c_str());
    AppendKey(out, "damage", def.damage);
    AppendKey(out, "muzzleVelocity", def.muzzleVelocity);
    AppendKey(out, "maxRange", def.maxRange);
    AppendKey(out, "linearDrag", def.linearDrag);
    AppendKey(out, "gravityScale", def.gravityScale);
    AppendKey(out, "penetrationPower", def.penetrationPower);
    AppendKey(out, "projectileMass", def.projectileMass);
    AppendKey(out, "projectileRadius", def.projectileRadius);
    AppendKey(out, "rangeDamageRetention", def.rangeDamageRetention);
    AppendKey(out, "roundsPerMinute", def.roundsPerMinute);
    AppendKey(out, "magazineCapacity", def.magazineCapacity);
    AppendKey(out, "startingReserveAmmo", def.startingReserveAmmo);
    AppendKey(out, "pelletsPerShot", def.pelletsPerShot);
    AppendKey(out, "automatic", def.automatic);
    AppendKey(out, "autoReloadOnEmpty", def.autoReloadOnEmpty);
    AppendKey(out, "reloadSeconds", def.reloadSeconds);
    AppendKey(out, "emptyReloadSeconds", def.emptyReloadSeconds);
    AppendKey(out, "hipSpreadDegrees", def.hipSpreadDegrees);
    AppendKey(out, "aimSpreadDegrees", def.aimSpreadDegrees);
    AppendKey(out, "perShotSpreadDegrees", def.perShotSpreadDegrees);
    AppendKey(out, "maxSpreadDegrees", def.maxSpreadDegrees);
    AppendKey(out, "spreadRecoveryDegreesPerSecond", def.spreadRecoveryDegreesPerSecond);
    AppendKey(out, "recoilSeed", def.recoilSeed);
    AppendKey(out, "recoilPointCount", def.recoilPointCount);
    AppendKey(out, "recoilPitchDegreesPerShot", def.recoilPitchDegreesPerShot);
    AppendKey(out, "recoilPitchGrowth", def.recoilPitchGrowth);
    AppendKey(out, "recoilYawJitterDegrees", def.recoilYawJitterDegrees);
    AppendKey(out, "recoilYawDriftDegrees", def.recoilYawDriftDegrees);
    AppendKey(out, "recoilRecoveryDegreesPerSecond", def.recoilRecoveryDegreesPerSecond);
    AppendKey(out, "tracerEveryNthProjectile", def.tracerEveryNthProjectile);
    return true;
}

bool DeserializeWeaponDef(const char* data, std::size_t size, WeaponArchetypeDef& out) {
    if (data == nullptr || !StartsWith(data, size, kWeaponDefHeader)) {
        return false;
    }

    WeaponArchetypeDef def{};
    int id = 0;
    if (ReadInt(data, size, "id", id)) {
        def.id = static_cast<WeaponArchetypeId>(id);
    }
    char name[64] = {};
    if (ReadText(data, size, "name", name, sizeof(name))) {
        def.name = name;
    }
    ReadFloat(data, size, "damage", def.damage);
    ReadFloat(data, size, "muzzleVelocity", def.muzzleVelocity);
    ReadFloat(data, size, "maxRange", def.maxRange);
    ReadFloat(data, size, "linearDrag", def.linearDrag);
    ReadFloat(data, size, "gravityScale", def.gravityScale);
    ReadFloat(data, size, "penetrationPower", def.penetrationPower);
    ReadFloat(data, size, "projectileMass", def.projectileMass);
    ReadFloat(data, size, "projectileRadius", def.projectileRadius);
    ReadFloat(data, size, "rangeDamageRetention", def.rangeDamageRetention);
    ReadFloat(data, size, "roundsPerMinute", def.roundsPerMinute);
    ReadInt(data, size, "magazineCapacity", def.magazineCapacity);
    ReadInt(data, size, "startingReserveAmmo", def.startingReserveAmmo);
    ReadInt(data, size, "pelletsPerShot", def.pelletsPerShot);
    ReadBool(data, size, "automatic", def.automatic);
    ReadBool(data, size, "autoReloadOnEmpty", def.autoReloadOnEmpty);
    ReadFloat(data, size, "reloadSeconds", def.reloadSeconds);
    ReadFloat(data, size, "emptyReloadSeconds", def.emptyReloadSeconds);
    ReadFloat(data, size, "hipSpreadDegrees", def.hipSpreadDegrees);
    ReadFloat(data, size, "aimSpreadDegrees", def.aimSpreadDegrees);
    ReadFloat(data, size, "perShotSpreadDegrees", def.perShotSpreadDegrees);
    ReadFloat(data, size, "maxSpreadDegrees", def.maxSpreadDegrees);
    ReadFloat(data, size, "spreadRecoveryDegreesPerSecond", def.spreadRecoveryDegreesPerSecond);
    {
        // Seeds are unsigned; read as int and reinterpret.
        int seed = 0;
        if (ReadInt(data, size, "recoilSeed", seed)) {
            def.recoilSeed = static_cast<std::uint32_t>(seed);
        }
    }
    ReadInt(data, size, "recoilPointCount", def.recoilPointCount);
    ReadFloat(data, size, "recoilPitchDegreesPerShot", def.recoilPitchDegreesPerShot);
    ReadFloat(data, size, "recoilPitchGrowth", def.recoilPitchGrowth);
    ReadFloat(data, size, "recoilYawJitterDegrees", def.recoilYawJitterDegrees);
    ReadFloat(data, size, "recoilYawDriftDegrees", def.recoilYawDriftDegrees);
    ReadFloat(data, size, "recoilRecoveryDegreesPerSecond", def.recoilRecoveryDegreesPerSecond);
    {
        int tracer = 0;
        if (ReadInt(data, size, "tracerEveryNthProjectile", tracer)) {
            def.tracerEveryNthProjectile = static_cast<std::uint32_t>(tracer);
        }
    }

    out = def;
    return true;
}

bool SerializeWeaponSnapshot(const WeaponSimSnapshot& snapshot, std::string& out) {
    out.clear();
    out += kWeaponStateHeader;
    out += '\n';
    AppendKey(out, "archetype", static_cast<int>(snapshot.archetype));
    AppendKey(out, "roundsInMagazine", snapshot.roundsInMagazine);
    AppendKey(out, "reserveAmmo", snapshot.reserveAmmo);
    AppendKey(out, "reloading", snapshot.reloading);
    AppendKey(out, "reloadTicksRemaining", snapshot.reloadTicksRemaining);
    AppendKey(out, "cooldownTicks", snapshot.cooldownTicks);
    AppendKey(out, "shotSerial", snapshot.shotSerial);
    AppendKey(out, "recoilIndex", snapshot.recoilIndex);
    AppendKey(out, "spreadDegrees", snapshot.spreadDegrees);
    AppendKey(out, "recoilPitchDegrees", snapshot.recoilPitchDegrees);
    AppendKey(out, "recoilYawDegrees", snapshot.recoilYawDegrees);
    AppendKey(out, "ticks", snapshot.ticks);
    AppendKey(out, "semiAutoLatch", snapshot.semiAutoLatch);
    AppendKey(out, "fixedDt", snapshot.fixedDt);
    return true;
}

bool DeserializeWeaponSnapshot(const char* data, std::size_t size, WeaponSimSnapshot& out) {
    if (data == nullptr || !StartsWith(data, size, kWeaponStateHeader)) {
        return false;
    }

    WeaponSimSnapshot snapshot{};
    int archetype = 0;
    if (ReadInt(data, size, "archetype", archetype)) {
        snapshot.archetype = static_cast<WeaponArchetypeId>(archetype);
    }
    ReadInt(data, size, "roundsInMagazine", snapshot.roundsInMagazine);
    ReadInt(data, size, "reserveAmmo", snapshot.reserveAmmo);
    ReadBool(data, size, "reloading", snapshot.reloading);
    ReadInt(data, size, "reloadTicksRemaining", snapshot.reloadTicksRemaining);
    ReadInt(data, size, "cooldownTicks", snapshot.cooldownTicks);
    {
        int serial = 0;
        if (ReadInt(data, size, "shotSerial", serial)) {
            snapshot.shotSerial = static_cast<std::uint32_t>(serial);
        }
    }
    {
        int index = 0;
        if (ReadInt(data, size, "recoilIndex", index)) {
            snapshot.recoilIndex = static_cast<std::uint32_t>(index);
        }
    }
    ReadFloat(data, size, "spreadDegrees", snapshot.spreadDegrees);
    ReadFloat(data, size, "recoilPitchDegrees", snapshot.recoilPitchDegrees);
    ReadFloat(data, size, "recoilYawDegrees", snapshot.recoilYawDegrees);
    ReadUInt64(data, size, "ticks", snapshot.ticks);
    if (!ReadFloat(data, size, "fixedDt", snapshot.fixedDt)) {
        snapshot.fixedDt = 1.0f / 60.0f;
    }

    out = snapshot;
    return true;
}

bool SerializeWeaponSim(const WeaponSim& sim, std::string& out) {
    return SerializeWeaponSnapshot(sim.Snapshot(), out);
}

bool DeserializeWeaponSim(const char* data, std::size_t size, WeaponSim& out) {
    WeaponSimSnapshot snapshot{};
    if (!DeserializeWeaponSnapshot(data, size, snapshot)) {
        return false;
    }
    out.SetArchetype(WeaponTable::Get(snapshot.archetype));
    out.ApplySnapshot(snapshot);
    return true;
}

} // namespace ag3d::gameplay::weapons::v22
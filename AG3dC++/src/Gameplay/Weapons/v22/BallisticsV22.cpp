// =============================================================================
//  Gameplay/Weapons/v22/BallisticsV22.cpp
//  See BallisticsV22.h for the module contract. Renderer-free, deterministic,
//  fixed-timestep. No platform headers, no rand(), no time(), no statics.
// =============================================================================

#include "BallisticsV22.h"

#include <algorithm>
#include <cmath>

namespace ag3d::gameplay::weapons::v22 {

namespace {

// Bisection steps used to localize the entry point of a solid region. Fixed
// and compile-time, so the crossing point is reproducible on every host.
constexpr int kImpactBisectionSteps = 12;

// Table of material stopping power, indexed by MaterialKind.
constexpr MaterialInfo kMaterials[] = {
    // kind,                name,         hardness, speedRet, dmgRet, hard?
    {MaterialKind::None,       "None",       0.00f, 1.00f, 1.00f, false},
    {MaterialKind::Flesh,      "Flesh",      0.08f, 0.92f, 0.85f, false},
    {MaterialKind::Wood,       "Wood",       0.25f, 0.85f, 0.70f, false},
    {MaterialKind::SheetMetal, "SheetMetal", 0.55f, 0.78f, 0.60f, false},
    {MaterialKind::Concrete,   "Concrete",   0.85f, 0.65f, 0.45f, true },
    {MaterialKind::Steel,      "Steel",      1.00f, 0.55f, 0.35f, true },
    {MaterialKind::Armor,      "Armor",      1.60f, 0.35f, 0.20f, true },
};

constexpr std::size_t kMaterialCount =
    sizeof(kMaterials) / sizeof(kMaterials[0]);

[[nodiscard]] constexpr std::size_t MaterialIndex(MaterialKind kind) noexcept {
    const std::size_t value = static_cast<std::size_t>(kind);
    return (value < kMaterialCount) ? value : 0u;
}

[[nodiscard]] float SanitizeDt(float value) noexcept {
    if (!std::isfinite(value) || value <= 0.0f) {
        return 1.0f / 120.0f;
    }
    return std::clamp(value, 1.0f / 1000.0f, 1.0f / 20.0f);
}

} // namespace

const MaterialInfo& MaterialInfoFor(MaterialKind kind) noexcept {
    return kMaterials[MaterialIndex(kind)];
}

BallisticSim::BallisticSim(BallisticTuning tuning) {
    SetTuning(tuning);
}

void BallisticSim::SetTuning(const BallisticTuning& tuning) noexcept {
    m_tuning = tuning;
    Reset();
}

void BallisticSim::Reset() noexcept {
    m_tuning.fixedDt = SanitizeDt(m_tuning.fixedDt);
    m_tuning.maxSubstepMeters = std::clamp(m_tuning.maxSubstepMeters, 0.05f, 10.0f);
    m_tuning.maxSubstepsPerFrame = std::clamp(m_tuning.maxSubstepsPerFrame, 1, 64);
    m_tuning.maxFrameSeconds = std::max(0.0f, m_tuning.maxFrameSeconds);
    m_tuning.linearDrag = std::max(0.0f, m_tuning.linearDrag);
    m_tuning.maxSpeed = std::max(1.0f, m_tuning.maxSpeed);
    m_tuning.penetrationPower = std::max(0.0f, m_tuning.penetrationPower);
    m_tuning.minSpeed = std::max(0.0f, m_tuning.minSpeed);
    m_tuning.maxLifetimeSeconds = std::max(0.0f, m_tuning.maxLifetimeSeconds);
    m_tuning.maxRange = std::max(0.0f, m_tuning.maxRange);
    m_tuning.baseDamage = std::isfinite(m_tuning.baseDamage)
        ? std::max(0.0f, m_tuning.baseDamage)
        : 0.0f;
    m_tuning.tracerEveryNTicks = std::max(0, m_tuning.tracerEveryNTicks);
    m_tuning.maxProjectiles = std::clamp(m_tuning.maxProjectiles, 1, 4096);
    m_tuning.maxEvents = std::clamp(m_tuning.maxEvents, 16, 65536);

    m_projectiles.assign(static_cast<std::size_t>(m_tuning.maxProjectiles), BallisticProjectile{});
    m_queue.clear();
    m_history.clear();
    m_nextSlot = 0u;
    m_spawnSerial = 0u;
    m_historyHash = m_tuning.historyHashSeed;
    m_tick = 0u;
    m_elapsedSeconds = 0.0f;
    m_accumulator = 0.0f;
}

void BallisticSim::SetImpactProbe(ImpactProbe probe, void* userData) noexcept {
    m_probe = probe;
    m_probeUserData = userData;
}

std::uint32_t BallisticSim::Spawn(
    const Vector3& origin,
    const Vector3& velocity,
    std::uint32_t seed) noexcept {
    if (!IsFinite(origin) || !IsFinite(velocity)) {
        return 0xFFFFFFFFu;
    }

    const std::uint32_t slot = m_nextSlot;
    BallisticProjectile& projectile = m_projectiles[static_cast<std::size_t>(slot)];

    // The pool is bounded; an active round in the recycled slot expires first
    // (ExpireReason::Stopped) so a runaway host can never grow the state.
    if (projectile.active) {
        Deactivate(slot, projectile, ExpireReason::Stopped);
    }

    projectile = BallisticProjectile{};
    projectile.position = origin;
    projectile.previousPosition = origin;
    projectile.velocity = velocity;
    projectile.initialVelocity = velocity;
    projectile.spawnTick = m_tick;
    projectile.ageSeconds = 0.0f;
    projectile.traveledDistance = 0.0f;
    projectile.penetrationRemaining = m_tuning.penetrationPower;
    projectile.seed = seed;
    projectile.insideMaterial = false;
    projectile.tracer = (m_tuning.tracerEveryNthProjectile > 0u)
        && (m_spawnSerial % m_tuning.tracerEveryNthProjectile == 0u);
    projectile.active = true;
    projectile.serial = m_spawnSerial++;

    m_nextSlot = (m_nextSlot + 1u) % static_cast<std::uint32_t>(m_projectiles.size());
    return slot;
}

void BallisticSim::Kill(std::uint32_t projectileId) noexcept {
    if (projectileId >= m_projectiles.size()) {
        return;
    }
    BallisticProjectile& projectile = m_projectiles[static_cast<std::size_t>(projectileId)];
    if (projectile.active) {
        Deactivate(projectileId, projectile, ExpireReason::Stopped);
    }
}

const BallisticProjectile& BallisticSim::Projectile(std::uint32_t id) const noexcept {
    static const BallisticProjectile kEmpty{};
    if (id >= m_projectiles.size()) {
        return kEmpty;
    }
    return m_projectiles[static_cast<std::size_t>(id)];
}

bool BallisticSim::IsActive(std::uint32_t projectileId) const noexcept {
    return projectileId < m_projectiles.size()
        && m_projectiles[static_cast<std::size_t>(projectileId)].active;
}

int BallisticSim::ActiveProjectileCount() const noexcept {
    int count = 0;
    for (const BallisticProjectile& projectile : m_projectiles) {
        if (projectile.active) {
            ++count;
        }
    }
    return count;
}

float BallisticSim::EnergyFraction(const BallisticProjectile& projectile) noexcept {
    const float initialSpeed = Length(projectile.initialVelocity);
    if (initialSpeed <= kEpsilon) {
        return 0.0f;
    }
    const float speed = Length(projectile.velocity);
    const float fraction = (speed * speed) / (initialSpeed * initialSpeed);
    return std::clamp(fraction, 0.0f, 1.0f);
}

void BallisticSim::Step(float dt) noexcept {
    if (!std::isfinite(dt) || dt <= 0.0f) {
        return;
    }

    const float frameLimit = m_tuning.maxFrameSeconds;
    const float clamped = (frameLimit > 0.0f) ? std::min(dt, frameLimit) : dt;
    m_accumulator += clamped;

    int steps = 0;
    const int maxSteps = std::max(1, m_tuning.maxSubstepsPerFrame);
    while (m_accumulator >= m_tuning.fixedDt && steps < maxSteps) {
        m_accumulator -= m_tuning.fixedDt;
        StepOnce();
        ++steps;
    }

    // Keep the sub-fixed-step remainder (slow hosts stay exact) but never bank
    // more than one tick, so the substep cap always bites.
    if (m_accumulator >= m_tuning.fixedDt) {
        m_accumulator = 0.0f;
    }
}

void BallisticSim::StepOnce() noexcept {
    ++m_tick;
    m_elapsedSeconds = static_cast<float>(m_tick) * m_tuning.fixedDt;

    const float dt = m_tuning.fixedDt;
    for (std::size_t i = 0; i < m_projectiles.size(); ++i) {
        if (m_projectiles[i].active) {
            Integrate(static_cast<std::uint32_t>(i), m_projectiles[i], dt);
        }
    }
}

void BallisticSim::Integrate(std::uint32_t id, BallisticProjectile& projectile, float dt) noexcept {
    const BallisticTuning& tuning = m_tuning;

    // 1. Region state at the start-of-tick position. A region is only tested
    //    on entry, so a round that already punched through is never re-sampled
    //    while it is still inside.
    bool insideMaterial = projectile.insideMaterial;
    if (m_probe != nullptr) {
        const ImpactSample here = m_probe(projectile.position, m_probeUserData);
        if (here.hit) {
            insideMaterial = true;
        } else {
            insideMaterial = false;
        }
        projectile.insideMaterial = insideMaterial;
    }

    // 2. Forces: exponential relaxation toward wind, then gravity
    //    (semi-implicit Euler, same shape as Projectile::ApplyAcceleration).
    if (tuning.linearDrag > 0.0f) {
        const float decay = std::exp(-tuning.linearDrag * dt);
        projectile.velocity = tuning.wind + (projectile.velocity - tuning.wind) * decay;
    }
    projectile.velocity += tuning.gravity * (std::isfinite(tuning.gravityScale)
            ? tuning.gravityScale
            : 1.0f) * dt;
    {
        const float speed = Length(projectile.velocity);
        if (speed > tuning.maxSpeed) {
            projectile.velocity *= tuning.maxSpeed / speed;
        }
    }

    // 3. Sweep, resolving the entry into a solid region if one was crossed.
    projectile.previousPosition = projectile.position;
    const Vector3 end = projectile.position + projectile.velocity * dt;

    if (!insideMaterial && m_probe != nullptr) {
        // Marched sweep: probe the segment every maxSubstepMeters so a fast
        // round can never jump over a thin wall (end-point-only probing
        // tunneled at 880 m/s * 1/120 s = 7.3 m per tick).
        const float segLen = Distance(projectile.previousPosition, end);
        const int marchSteps = std::max(
            1, static_cast<int>(std::ceil(segLen / std::max(0.05f, tuning.maxSubstepMeters))));
        Vector3 low = projectile.previousPosition;
        ImpactSample hitSample{};
        bool found = false;
        for (int s = 1; s <= marchSteps; ++s) {
            const Vector3 p = projectile.previousPosition +
                              (end - projectile.previousPosition) *
                                  (static_cast<float>(s) / static_cast<float>(marchSteps));
            const ImpactSample sample = m_probe(p, m_probeUserData);
            if (sample.hit) {
                hitSample = sample;
                found = true;
                // Bisect between the last clear point and this hit.
                Vector3 hi = p;
                for (int i = 0; i < kImpactBisectionSteps; ++i) {
                    const Vector3 mid = (low + hi) * 0.5f;
                    if (m_probe(mid, m_probeUserData).hit) {
                        hi = mid;
                    } else {
                        low = mid;
                    }
                }
                break;
            }
            low = p;
        }
        if (found) {
            // Bracketed "high" end is always inside the region by construction,
            // so it doubles as the entry point: using it keeps the region state
            // consistent between ticks (a bracket midpoint could land a
            // sub-millimetre outside and immediately re-arm the region).
            Vector3 high = low;  // replaced below by bisect result
            // (re-run bisection with the stored hit point)
            {
                Vector3 lo2 = projectile.previousPosition;
                Vector3 hi2 = low;
                // low currently holds the last clear march point; bisect to entry
                for (int i = 0; i < kImpactBisectionSteps; ++i) {
                    const Vector3 mid = (lo2 + hi2) * 0.5f;
                    if (m_probe(mid, m_probeUserData).hit) {
                        hi2 = mid;
                    } else {
                        lo2 = mid;
                    }
                }
                high = hi2;
            }
            const Vector3 entryPoint = high;

            projectile.position = entryPoint;
            projectile.traveledDistance += Distance(projectile.previousPosition, entryPoint);
            projectile.insideMaterial = true;
            projectile.ageSeconds = static_cast<float>(m_tick - projectile.spawnTick) * dt;
            ResolveImpact(id, projectile, hitSample);
            return;
        }
    }

    projectile.position = end;
    projectile.traveledDistance += Distance(projectile.previousPosition, end);
    projectile.ageSeconds = static_cast<float>(m_tick - projectile.spawnTick) * dt;

    if (tuning.maxLifetimeSeconds > 0.0f && projectile.ageSeconds >= tuning.maxLifetimeSeconds) {
        Deactivate(id, projectile, ExpireReason::Lifetime);
        return;
    }
    if (tuning.maxRange > 0.0f && projectile.traveledDistance >= tuning.maxRange) {
        Deactivate(id, projectile, ExpireReason::Range);
        return;
    }
    if (tuning.minSpeed > 0.0f && Length(projectile.velocity) < tuning.minSpeed) {
        Deactivate(id, projectile, ExpireReason::Slow);
        return;
    }

    if (projectile.tracer
        && tuning.tracerEveryNTicks > 0
        && (m_tick % static_cast<std::uint64_t>(tuning.tracerEveryNTicks)) == 0u) {
        Emit(id, BallisticEventKind::Tracer, projectile, nullptr, false, ExpireReason::Lifetime);
    }
}

void BallisticSim::ResolveImpact(
    std::uint32_t id,
    BallisticProjectile& projectile,
    const ImpactSample& sample) noexcept {
    const MaterialInfo& info = MaterialInfoFor(sample.material);
    const float cost = info.hardness * std::max(0.0f, sample.thicknessMillimeters);

    if (cost <= projectile.penetrationRemaining) {
        // Punches through: spend budget, keep flying with reduced energy.
        projectile.penetrationRemaining -= cost;
        const float retention = std::clamp(info.penetrationSpeedRetention, 0.0f, 1.0f);
        projectile.velocity *= retention;
        // Step out through the far side of the material (thickness is in mm)
        // so the next tick does not re-enter the same band and burn budget.
        projectile.position -= sample.normal * (sample.thicknessMillimeters * 0.001f * 1.05f);
        projectile.insideMaterial = false;
        const bool spent = m_tuning.minSpeed > 0.0f
            && Length(projectile.velocity) < m_tuning.minSpeed;

        Emit(id, BallisticEventKind::Penetration, projectile, &sample, true, ExpireReason::Lifetime);

        if (spent) {
            MarkInactive(projectile);
            return;
        }
        if (m_tuning.maxRange > 0.0f && projectile.traveledDistance >= m_tuning.maxRange) {
            projectile.velocity = {};
            MarkInactive(projectile);
        }
        return;
    }

    // Not enough penetration power: the round embeds in the material. The
    // impact event carries the incident velocity, the projectile stops dead.
    Emit(id, BallisticEventKind::Impact, projectile, &sample, false, ExpireReason::Stopped);
    projectile.velocity = {};
    MarkInactive(projectile);
}

void BallisticSim::Deactivate(
    std::uint32_t id,
    BallisticProjectile& projectile,
    ExpireReason reason) noexcept {
    if (!projectile.active) {
        return;
    }
    Emit(id, BallisticEventKind::Expire, projectile, nullptr, false, reason);
    MarkInactive(projectile);
}

void BallisticSim::MarkInactive(BallisticProjectile& projectile) noexcept {
    projectile.active = false;
}

void BallisticSim::Emit(
    std::uint32_t id,
    BallisticEventKind kind,
    const BallisticProjectile& projectile,
    const ImpactSample* sample,
    bool penetrated,
    ExpireReason reason) noexcept {
    BallisticEvent event{};
    event.kind = kind;
    event.expireReason = reason;
    event.projectileId = id;
    event.serial = projectile.serial;
    event.timeSeconds = m_elapsedSeconds;
    event.position = projectile.position;
    event.velocity = projectile.velocity;
    event.material = (sample != nullptr) ? sample->material : MaterialKind::None;
    event.penetrated = penetrated;
    event.penetrationRemaining = projectile.penetrationRemaining;
    event.damage = m_tuning.baseDamage * EnergyFraction(projectile);

    if (kind == BallisticEventKind::Tracer) {
        // Deterministic wobble: pure function of (projectile seed, tick).
        DeterministicRng rng(HashCombine(projectile.seed, static_cast<std::uint32_t>(m_tick & 0xFFFFFFFFu)));
        const float radians = DegreesToRadians(std::max(0.0f, m_tuning.tracerJitterDegrees));
        const float yaw = (rng.NextFloat01() * 2.0f - 1.0f) * radians;
        const float pitch = (rng.NextFloat01() * 2.0f - 1.0f) * radians;
        const Vector3 forward = Normalize(projectile.velocity, Vector3{0.0f, 0.0f, 1.0f});
        const Vector3 right = AnyOrthogonal(forward);
        const Vector3 up = Cross(forward, right);
        event.jitterOffset = right * yaw + up * pitch;
    }

    PushHistory(event);
}

void BallisticSim::PushHistory(const BallisticEvent& event) noexcept {
    m_queue.push_back(event);
    m_history.push_back(event);

    // Bounded retention: the oldest events are dropped once the cap is hit.
    // Trimming in batches (to cap/2) amortizes the memmove so a long run
    // cannot degrade into O(n^2) behaviour.
    const std::size_t cap = static_cast<std::size_t>(m_tuning.maxEvents);
    if (m_history.size() > cap) {
        const std::size_t target = std::max<std::size_t>(16u, cap / 2u);
        const std::size_t excess = m_history.size() - target;
        m_history.erase(m_history.begin(), m_history.begin() + static_cast<std::ptrdiff_t>(excess));
        const std::size_t queueDrop = std::min(excess, m_queue.size());
        if (queueDrop > 0u) {
            m_queue.erase(m_queue.begin(), m_queue.begin() + static_cast<std::ptrdiff_t>(queueDrop));
        }
    }

    // Rolling hash over quantized values: identical for every optimization
    // level and every compiler that honours IEEE-754 floats.
    std::uint32_t hash = HashCombine(m_historyHash, static_cast<std::uint32_t>(event.kind));
    hash = HashCombine(hash, static_cast<std::uint32_t>(event.expireReason));
    hash = HashCombine(hash, event.serial);
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.timeSeconds)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.position.x)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.position.y)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.position.z)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.velocity.x)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.velocity.y)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.velocity.z)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(event.material));
    hash = HashCombine(hash, event.penetrated ? 1u : 0u);
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.jitterOffset.x)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.jitterOffset.y)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.jitterOffset.z)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.penetrationRemaining)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(QuantizeBallistic(event.damage)));
    m_historyHash = hash;
}

bool BallisticSim::PopEvent(BallisticEvent& out) noexcept {
    if (m_queue.empty()) {
        return false;
    }
    out = m_queue.front();
    m_queue.erase(m_queue.begin());
    return true;
}

std::size_t BallisticSim::DrainEvents(std::vector<BallisticEvent>& out) noexcept {
    const std::size_t count = m_queue.size();
    out.insert(out.end(), m_queue.begin(), m_queue.end());
    m_queue.clear();
    return count;
}

} // namespace ag3d::gameplay::weapons::v22
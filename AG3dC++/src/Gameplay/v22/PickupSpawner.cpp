// =============================================================================
//  Gameplay/v22/PickupSpawner.cpp
//  See PickupSpawner.h for the module contract. Renderer-free, deterministic,
//  integer-tick timers, bounded allocation. No platform headers, no rand(),
//  no time(), no statics.
// =============================================================================

#include "PickupSpawner.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ag3d::gameplay::v22 {

namespace {

constexpr std::uint32_t kIdSalt = 0x9E3779B9u;

[[nodiscard]] Vector3 SafeVector(const Vector3& value) noexcept {
    Vector3 result = value;
    if (!std::isfinite(result.x)) result.x = 0.0f;
    if (!std::isfinite(result.y)) result.y = 0.0f;
    if (!std::isfinite(result.z)) result.z = 0.0f;
    return result;
}

// Horizontal (XZ) squared distance: pickups are compared on the ground plane
// so a lot on a roof does not collide with one below it.
[[nodiscard]] float HorizontalDistanceSquared(const Vector3& lhs, const Vector3& rhs) noexcept {
    const float dx = lhs.x - rhs.x;
    const float dz = lhs.z - rhs.z;
    return dx * dx + dz * dz;
}

// Local copy of the quantization lattice used by the placement hash. File
// local so this module stays independent of MissionRunner.h.
[[nodiscard]] std::int32_t Quantize1024(float value) noexcept {
    if (!std::isfinite(value)) {
        return 0;
    }
    const float scaled = std::clamp(value, -1048576.0f, 1048576.0f) * 1024.0f;
    return static_cast<std::int32_t>(std::lround(scaled));
}

} // namespace

PickupSpawner::PickupSpawner(const PickupSpawnerTuning& tuning) : m_tuning(tuning) {
    Reset();
}

void PickupSpawner::SetTuning(const PickupSpawnerTuning& tuning) noexcept {
    m_tuning = tuning;
    Reset();
}

void PickupSpawner::ClearWorld() noexcept {
    m_lots.clear();
    m_roads.clear();
    Reset();
}

void PickupSpawner::AddLot(const PickupLot& lot) noexcept {
    m_lots.push_back(lot);
    m_hashDirty = true;
}

void PickupSpawner::AddLot(const Aabb& bounds) noexcept {
    PickupLot lot{};
    lot.bounds = bounds;
    m_lots.push_back(lot);
    m_hashDirty = true;
}

void PickupSpawner::AddRoad(const PickupRoad& road) noexcept {
    m_roads.push_back(road);
    m_hashDirty = true;
}

void PickupSpawner::Reset() noexcept {
    // --- sanitize tuning -----------------------------------------------------
    m_tuning.fixedDt = std::isfinite(m_tuning.fixedDt) ? std::clamp(m_tuning.fixedDt, 1.0f / 600.0f, 1.0f)
                                                     : 1.0f / 60.0f;
    m_tuning.maxPickups = std::clamp(m_tuning.maxPickups, 1u, 8192u);
    m_tuning.minSeparation = std::max(0.0f, m_tuning.minSeparation);
    m_tuning.lotInset = std::max(0.0f, m_tuning.lotInset);
    m_tuning.maxPerLot = std::max(0, m_tuning.maxPerLot);
    m_tuning.roadSpacing = std::max(1.0f, m_tuning.roadSpacing);
    m_tuning.roadSideOffset = std::max(0.0f, m_tuning.roadSideOffset);
    m_tuning.minRoadLength = std::max(0.0f, m_tuning.minRoadLength);
    m_tuning.maxPlacementAttemptsPerLot = std::clamp(m_tuning.maxPlacementAttemptsPerLot, 1, 1024);
    m_tuning.maxPlacementsPerRoad = std::clamp(m_tuning.maxPlacementsPerRoad, 0, 1024);
    for (PickupKindTuning& kind : m_tuning.kinds) {
        kind.weight = std::max(0.0f, kind.weight);
        kind.respawnSeconds = std::max(0.0f, kind.respawnSeconds);
        kind.magnetRadius = std::max(0.0f, kind.magnetRadius);
        kind.amount = std::max(0.0f, kind.amount);
        kind.pickupRadius = std::max(0.0f, kind.pickupRadius);
    }

    // --- reset runtime -------------------------------------------------------
    m_rng = DeterministicRng{m_tuning.seed};
    m_pickups.clear();
    m_tick = 0;
    m_elapsedSeconds = 0.0f;
    m_accumulator = 0.0f;
    m_collectedTotal = 0;
    m_collectedPerKind = {};
    m_placementHash = 0;
    m_hashDirty = true;

    Build();
}

void PickupSpawner::Build() noexcept {
    m_rng = DeterministicRng{m_tuning.seed};
    m_pickups.clear();
    PlaceFromLots();
    PlaceFromRoads();
    RecomputeHash();
}

// -----------------------------------------------------------------------------
//  Placement
// -----------------------------------------------------------------------------

PickupKind PickupSpawner::RollKind() noexcept {
    // Weighted roll with a fixed accumulation order; a zero total weight
    // falls back to Health so a fully zeroed tuning still places something.
    float total = 0.0f;
    for (const PickupKindTuning& kind : m_tuning.kinds) {
        total += kind.weight;
    }
    if (!(total > 0.0f) || !std::isfinite(total)) {
        return PickupKind::Health;
    }

    const float roll = m_rng.NextFloat01() * total;
    float cumulative = 0.0f;
    for (int i = 0; i < kPickupKindCount; ++i) {
        cumulative += m_tuning.kinds[static_cast<std::size_t>(i)].weight;
        if (roll <= cumulative) {
            return static_cast<PickupKind>(i);
        }
    }
    return static_cast<PickupKind>(kPickupKindCount - 1);
}

bool PickupSpawner::IsFarEnough(const Vector3& position) const noexcept {
    const float separation = m_tuning.minSeparation;
    if (separation <= 0.0f) {
        return true;
    }
    const float minimum = separation * separation;
    for (const Pickup& existing : m_pickups) {
        if (HorizontalDistanceSquared(existing.position, position) < minimum) {
            return false;
        }
    }
    return true;
}

void PickupSpawner::Emit(const Vector3& position, PickupKind kind, std::uint32_t source) noexcept {
    if (m_pickups.size() >= m_tuning.maxPickups) {
        return;
    }
    Pickup pickup{};
    pickup.position = SafeVector(position);
    pickup.kind = kind;
    pickup.source = source;
    pickup.available = true;
    // Stable id: a pure function of (seed, kind, placement index, position).
    pickup.id = HashCombine(HashCombine(m_tuning.seed, static_cast<std::uint32_t>(m_pickups.size())),
                            static_cast<std::uint32_t>(kind));
    pickup.id = HashCombine(pickup.id, kIdSalt);
    pickup.id = HashCombine(pickup.id, static_cast<std::uint32_t>(Quantize1024(position.x)));
    pickup.id = HashCombine(pickup.id, static_cast<std::uint32_t>(Quantize1024(position.z)));
    m_pickups.push_back(pickup);
}

void PickupSpawner::PlaceFromLots() noexcept {
    const std::size_t lotCount = m_lots.size();
    for (std::size_t lotIndex = 0; lotIndex < lotCount; ++lotIndex) {
        const Aabb bounds = NormalizeAabb(m_lots[lotIndex].bounds);
        const float surfaceY = std::isfinite(bounds.maximum.y) ? bounds.maximum.y : 0.0f;

        const float inset = m_tuning.lotInset;
        const float minX = bounds.minimum.x + inset;
        const float maxX = bounds.maximum.x - inset;
        const float minZ = bounds.minimum.z + inset;
        const float maxZ = bounds.maximum.z - inset;

        int placed = 0;
        int attempts = 0;
        const int attemptLimit = m_tuning.maxPlacementAttemptsPerLot;
        while (placed < m_tuning.maxPerLot && attempts < attemptLimit) {
            ++attempts;
            if (m_pickups.size() >= m_tuning.maxPickups) {
                return;
            }
            const PickupKind kind = RollKind();
            // Center the roll when the lot is smaller than the inset margin.
            const float x = (maxX > minX) ? m_rng.NextRange(minX, maxX) : (minX + maxX) * 0.5f;
            const float z = (maxZ > minZ) ? m_rng.NextRange(minZ, maxZ) : (minZ + maxZ) * 0.5f;
            const Vector3 candidate{x, surfaceY, z};
            if (!IsFarEnough(candidate)) {
                continue;
            }
            Emit(candidate, kind, 0u);
            ++placed;
        }
    }
}

void PickupSpawner::PlaceFromRoads() noexcept {
    const std::size_t roadCount = m_roads.size();
    for (std::size_t roadIndex = 0; roadIndex < roadCount; ++roadIndex) {
        const PickupRoad& road = m_roads[roadIndex];
        const Vector3 a = SafeVector(road.a);
        const Vector3 b = SafeVector(road.b);
        const float width = std::isfinite(road.width) ? std::max(road.width, 0.0f) : 0.0f;

        const Vector3 delta{b.x - a.x, 0.0f, b.z - a.z};
        const float length = Length(delta);
        if (length < m_tuning.minRoadLength) {
            continue;
        }
        const Vector3 tangentXZ{delta.x / length, 0.0f, delta.z / length};
        const Vector3 lateral = HorizontalPerpendicular(tangentXZ);
        const float offset = width * 0.5f + m_tuning.roadSideOffset;

        const float spacing = m_tuning.roadSpacing;
        const int limit = m_tuning.maxPlacementsPerRoad;
        int placed = 0;
        for (float s = spacing; s <= length && placed < limit; s += spacing) {
            if (m_pickups.size() >= m_tuning.maxPickups) {
                return;
            }
            const PickupKind kind = RollKind();
            const Vector3 center = a + tangentXZ * s;
            const float side = (placed % 2 == 0) ? 1.0f : -1.0f;
            const Vector3 candidate = center + lateral * (offset * side);
            const Vector3 snapped{candidate.x, a.y, candidate.z};
            if (!IsFarEnough(snapped)) {
                continue;
            }
            Emit(snapped, kind, static_cast<std::uint32_t>(roadIndex + 1));
            ++placed;
        }
    }
}

void PickupSpawner::RecomputeHash() noexcept {
    std::uint32_t hash = Hash32(m_tuning.seed ^ 0x5049434Bu); // "PICK"
    hash = HashCombine(hash, static_cast<std::uint32_t>(m_pickups.size()));
    for (const Pickup& pickup : m_pickups) {
        hash = HashCombine(hash, static_cast<std::uint32_t>(pickup.kind));
        hash = HashCombine(hash, static_cast<std::uint32_t>(Quantize1024(pickup.position.x)));
        hash = HashCombine(hash, static_cast<std::uint32_t>(Quantize1024(pickup.position.z)));
        hash = HashCombine(hash, pickup.id);
    }
    m_placementHash = hash;
    m_hashDirty = false;
}

// -----------------------------------------------------------------------------
//  Simulation
// -----------------------------------------------------------------------------

void PickupSpawner::Step(float dt) noexcept {
    if (!std::isfinite(dt) || dt <= 0.0f) {
        return;
    }
    const float clamped = std::min(dt, 0.25f);
    m_accumulator += clamped;

    int steps = 0;
    while (m_accumulator >= m_tuning.fixedDt && steps < 8) {
        m_accumulator -= m_tuning.fixedDt;
        ++m_tick;
        m_elapsedSeconds = static_cast<float>(m_tick) * m_tuning.fixedDt;

        for (Pickup& pickup : m_pickups) {
            if (pickup.available) {
                continue;
            }
            if (pickup.respawnTicksRemaining > 0u) {
                --pickup.respawnTicksRemaining;
                if (pickup.respawnTicksRemaining == 0u) {
                    pickup.available = true;
                }
            }
        }
        ++steps;
    }

    if (m_hashDirty) {
        RecomputeHash();
    }
}

bool PickupSpawner::TryCollect(const Vector3& collector, PickupCollection& out) noexcept {
    const Vector3 origin = SafeVector(collector);
    for (Pickup& pickup : m_pickups) {
        if (!pickup.available) {
            continue;
        }
        const PickupKindTuning& tuning = m_tuning.kinds[static_cast<std::size_t>(pickup.kind)];
        const float magnet = std::max(0.0f, tuning.magnetRadius);
        const float distance = Distance(origin, pickup.position);
        if (distance > magnet) {
            continue;
        }
        out.id = pickup.id;
        out.kind = pickup.kind;
        out.amount = tuning.amount;
        out.position = pickup.position;
        out.distance = distance;

        pickup.available = false;
        pickup.respawnTicksRemaining = RespawnTicks(pickup.kind);
        pickup.respawnTicksTotal = pickup.respawnTicksRemaining;
        ++pickup.timesCollected;
        ++m_collectedTotal;
        ++m_collectedPerKind[static_cast<std::size_t>(pickup.kind)];
        return true;
    }
    return false;
}

std::size_t PickupSpawner::CollectWithin(const Vector3& collector,
                                         float maxDistance,
                                         std::vector<PickupCollection>& out) noexcept {
    const Vector3 origin = SafeVector(collector);
    const float limit = std::isfinite(maxDistance) ? std::max(maxDistance, 0.0f) : 0.0f;

    struct Candidate {
        std::size_t index = 0;
        float distance = 0.0f;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(m_pickups.size());

    for (std::size_t i = 0; i < m_pickups.size(); ++i) {
        Pickup& pickup = m_pickups[i];
        if (!pickup.available) {
            continue;
        }
        const PickupKindTuning& tuning = m_tuning.kinds[static_cast<std::size_t>(pickup.kind)];
        const float magnet = std::max(0.0f, tuning.magnetRadius);
        const float distance = Distance(origin, pickup.position);
        if (distance > std::min(limit, magnet)) {
            continue;
        }
        candidates.push_back({i, distance});
    }

    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& lhs, const Candidate& rhs) {
                         return lhs.distance < rhs.distance;
                     });

    std::size_t collected = 0;
    for (const Candidate& candidate : candidates) {
        Pickup& pickup = m_pickups[candidate.index];
        const PickupKindTuning& tuning = m_tuning.kinds[static_cast<std::size_t>(pickup.kind)];
        PickupCollection result{};
        result.id = pickup.id;
        result.kind = pickup.kind;
        result.amount = tuning.amount;
        result.position = pickup.position;
        result.distance = candidate.distance;
        out.push_back(result);

        pickup.available = false;
        pickup.respawnTicksRemaining = RespawnTicks(pickup.kind);
        pickup.respawnTicksTotal = pickup.respawnTicksRemaining;
        ++pickup.timesCollected;
        ++m_collectedTotal;
        ++m_collectedPerKind[static_cast<std::size_t>(pickup.kind)];
        ++collected;
    }
    return collected;
}

PickupStats PickupSpawner::Stats() const noexcept {
    PickupStats stats{};
    stats.totalPickups = m_pickups.size();
    stats.tick = m_tick;
    stats.elapsedSeconds = m_elapsedSeconds;
    stats.collectedTotal = m_collectedTotal;
    for (std::size_t i = 0; i < m_pickups.size(); ++i) {
        const Pickup& pickup = m_pickups[i];
        const std::size_t index = static_cast<std::size_t>(pickup.kind);
        if (index < kPickupKindCount) {
            ++stats.totalPerKind[index];
            if (pickup.available) {
                ++stats.availablePerKind[index];
            }
        }
    }
    stats.availablePickups = 0;
    for (std::size_t kind = 0; kind < static_cast<std::size_t>(kPickupKindCount); ++kind) {
        stats.collectedPerKind[kind] = m_collectedPerKind[kind];
        stats.availablePickups += stats.availablePerKind[kind];
    }
    return stats;
}

std::uint32_t PickupSpawner::RespawnTicks(PickupKind kind) const noexcept {
    const std::size_t index = static_cast<std::size_t>(kind);
    const PickupKindTuning* tuning = (index < kPickupKindCount) ? &m_tuning.kinds[index] : nullptr;
    const float seconds = (tuning != nullptr) ? tuning->respawnSeconds : 0.0f;
    const float raw = seconds / m_tuning.fixedDt;
    if (!std::isfinite(raw) || raw < 1.0f) {
        return 1u;
    }
    const double ticks = std::floor(static_cast<double>(raw) + 0.5);
    const double clamped = std::clamp(ticks, 1.0, 4294967295.0);
    return static_cast<std::uint32_t>(clamped);
}

std::uint32_t PickupSpawner::PlacementHash() const noexcept {
    return m_placementHash;
}

} // namespace ag3d::gameplay::v22
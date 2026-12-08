#include "PopulationSpawner.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ag3d::ai {

namespace {

[[nodiscard]] float SafeNonNegative(float value) noexcept {
    return std::max(0.0f, value);
}

[[nodiscard]] float PickSpeed(
    float minimum,
    float maximum,
    DeterministicRng& rng) noexcept {
    const float low = std::max(0.0f, minimum);
    const float high = std::max(low, maximum);
    return low + (high - low) * rng.NextFloat01();
}

} // namespace

PopulationSpawner::PopulationSpawner(PopulationTuning tuning, std::uint32_t seed)
    : m_tuning(tuning),
      m_seed(seed == 0u ? 0x9E3779B9u : seed),
      m_rng(m_seed) {
    Reset();
}

void PopulationSpawner::Reset() {
    m_entities.clear();
    m_nextEntityId = 1;
    m_nextSpawnPointIndex = 0;
    m_pedestrianSpawnTimer = 0.0f;
    m_vehicleSpawnTimer = 0.0f;
    m_rng = DeterministicRng(m_seed);
}

void PopulationSpawner::SetSeed(std::uint32_t seed) noexcept {
    m_seed = seed == 0u ? 0x9E3779B9u : seed;
    m_rng = DeterministicRng(m_seed);
}

bool PopulationSpawner::IsInView(const SpawnView& view, const Vector3& point) const noexcept {
    const float horizontalFov = std::clamp(view.horizontalFovDegrees, 0.0f, 179.0f);
    const float verticalFov = std::clamp(view.verticalFovDegrees, 0.0f, 179.0f);
    if (horizontalFov <= 0.0f || verticalFov <= 0.0f) {
        return false;
    }

    const Vector3 forward = Normalize(view.forward, {0.0f, 0.0f, 1.0f});
    const Vector3 right = Normalize(view.right, RightFromForwardXZ(forward));
    Vector3 up = Normalize(view.up, Cross(forward, right));

    const Vector3 offset = point - view.position;
    const float depth = Dot(offset, forward);
    const float nearDistance = std::max(0.0f, view.nearDistance);
    const float farDistance = view.farDistance > 0.0f
        ? view.farDistance
        : std::numeric_limits<float>::max();
    if (depth < nearDistance || depth > farDistance) {
        return false;
    }

    const float horizontalHalfAngle = DegreesToRadians(horizontalFov * 0.5f);
    const float verticalHalfAngle = DegreesToRadians(verticalFov * 0.5f);
    const float halfWidth = std::tan(horizontalHalfAngle) * depth;
    const float halfHeight = std::tan(verticalHalfAngle) * depth;
    const float x = Dot(offset, right);
    const float y = Dot(offset, up);
    return std::abs(x) <= halfWidth + kEpsilon
        && std::abs(y) <= halfHeight + kEpsilon;
}

int PopulationSpawner::TargetCount(int maximum, float density) const noexcept {
    const int safeMaximum = std::max(0, maximum);
    return static_cast<int>(std::lround(
        static_cast<float>(safeMaximum) * Saturate(density)));
}

int PopulationSpawner::CountType(AmbientEntityType type) const noexcept {
    int count = 0;
    for (const AmbientEntity& entity : m_entities) {
        if (entity.type == type) {
            ++count;
        }
    }
    return count;
}

PopulationStats PopulationSpawner::Stats() const noexcept {
    PopulationStats stats;
    stats.pedestrianCount = CountType(AmbientEntityType::Pedestrian);
    stats.vehicleCount = CountType(AmbientEntityType::Vehicle);
    stats.targetPedestrians = TargetCount(
        m_tuning.maxPedestrians,
        m_tuning.pedestrianDensity);
    stats.targetVehicles = TargetCount(
        m_tuning.maxVehicles,
        m_tuning.vehicleDensity);
    return stats;
}

bool PopulationSpawner::IsValidSpawnPosition(
    const SpawnView& view,
    const Vector3& position,
    AmbientEntityType /*type*/) const noexcept {
    const float minimumDistance = SafeNonNegative(m_tuning.minSpawnDistance);
    const float maximumDistance = std::max(
        minimumDistance,
        SafeNonNegative(m_tuning.spawnRadius));
    const float distance = Distance(view.position, position);
    if (distance < minimumDistance || distance > maximumDistance) {
        return false;
    }

    if (IsInView(view, position)) {
        return false;
    }

    const float separation = SafeNonNegative(m_tuning.separationRadius);
    const float separationSquared = separation * separation;
    for (const AmbientEntity& entity : m_entities) {
        if (DistanceSquared(entity.position, position) < separationSquared) {
            return false;
        }
    }

    return true;
}

bool PopulationSpawner::FindSpawnCandidate(
    AmbientEntityType type,
    const SpawnView& view,
    Vector3& outPosition,
    Vector3& outForward) {
    if (!m_spawnPoints.empty()) {
        const std::size_t count = m_spawnPoints.size();
        const std::size_t start = m_nextSpawnPointIndex % count;
        for (std::size_t attempt = 0; attempt < count; ++attempt) {
            const std::size_t index = (start + attempt) % count;
            const PopulationSpawnPoint& point = m_spawnPoints[index];
            const bool allowed = type == AmbientEntityType::Pedestrian
                ? point.allowPedestrians
                : point.allowVehicles;
            if (!allowed || !IsValidSpawnPosition(view, point.position, type)) {
                continue;
            }

            outPosition = point.position;
            outForward = Normalize(point.forward, {0.0f, 0.0f, 1.0f});
            m_nextSpawnPointIndex = (index + 1) % count;
            return true;
        }
        return false;
    }

    const float minimumDistance = SafeNonNegative(m_tuning.minSpawnDistance);
    const float maximumDistance = std::max(
        minimumDistance + 0.001f,
        SafeNonNegative(m_tuning.spawnRadius));

    for (int attempt = 0; attempt < 16; ++attempt) {
        const float angle = m_rng.NextFloat01() * kTwoPi;
        const float radius = minimumDistance
            + (maximumDistance - minimumDistance) * m_rng.NextFloat01();
        Vector3 candidate = view.position + DirectionFromYawXZ(angle) * radius;
        candidate.y = m_tuning.spawnGroundHeight;

        Vector3 forward = type == AmbientEntityType::Vehicle
            ? DirectionFromYawXZ(angle + kPi * 0.5f)
            : DirectionFromYawXZ(angle + m_rng.NextSignedFloat() * kPi);

        if (IsValidSpawnPosition(view, candidate, type)) {
            outPosition = candidate;
            outForward = Normalize(forward, {0.0f, 0.0f, 1.0f});
            return true;
        }
    }

    return false;
}

bool PopulationSpawner::TrySpawn(AmbientEntityType type, const SpawnView& view) {
    Vector3 position;
    Vector3 forward;
    if (!FindSpawnCandidate(type, view, position, forward)) {
        return false;
    }

    AmbientEntity entity;
    entity.id = m_nextEntityId++;
    entity.type = type;
    entity.position = position;
    entity.forward = forward;
    entity.speed = type == AmbientEntityType::Pedestrian
        ? PickSpeed(
            m_tuning.pedestrianSpeedMin,
            m_tuning.pedestrianSpeedMax,
            m_rng)
        : PickSpeed(
            m_tuning.vehicleSpeedMin,
            m_tuning.vehicleSpeedMax,
            m_rng);
    entity.age = 0.0f;
    m_entities.push_back(entity);
    return true;
}

void PopulationSpawner::RemoveExcess(
    AmbientEntityType type,
    int targetCount,
    const SpawnView& view) {
    int count = CountType(type);
    while (count > targetCount) {
        int bestIndex = -1;
        float bestDistanceSquared = -1.0f;
        bool bestOutsideView = false;

        for (std::size_t index = 0; index < m_entities.size(); ++index) {
            const AmbientEntity& entity = m_entities[index];
            if (entity.type != type) {
                continue;
            }

            const bool outsideView = !IsInView(view, entity.position);
            const float distanceSquared = DistanceSquared(view.position, entity.position);
            const bool better = bestIndex < 0
                || (outsideView && !bestOutsideView)
                || (outsideView == bestOutsideView
                    && distanceSquared > bestDistanceSquared);
            if (better) {
                bestIndex = static_cast<int>(index);
                bestDistanceSquared = distanceSquared;
                bestOutsideView = outsideView;
            }
        }

        if (bestIndex < 0) {
            break;
        }

        m_entities.erase(m_entities.begin() + bestIndex);
        --count;
    }
}

void PopulationSpawner::Update(float deltaSeconds, const SpawnView& view) {
    const float delta = std::max(0.0f, deltaSeconds);

    for (AmbientEntity& entity : m_entities) {
        entity.age += delta;
        entity.position += entity.forward * (entity.speed * delta);
    }

    const float despawnRadius = SafeNonNegative(m_tuning.despawnRadius);
    const float despawnRadiusSquared = despawnRadius * despawnRadius;
    const float cullRadius = std::max(
        SafeNonNegative(m_tuning.minSpawnDistance),
        SafeNonNegative(m_tuning.spawnRadius));
    const float cullRadiusSquared = cullRadius * cullRadius;
    m_entities.erase(
        std::remove_if(
            m_entities.begin(),
            m_entities.end(),
            [this, &view, despawnRadiusSquared, cullRadiusSquared](const AmbientEntity& entity) {
                const float distanceSquared = DistanceSquared(view.position, entity.position);
                return distanceSquared > despawnRadiusSquared
                    || (distanceSquared > cullRadiusSquared
                        && !IsInView(view, entity.position));
            }),
        m_entities.end());

    const int targetPedestrians = TargetCount(
        m_tuning.maxPedestrians,
        m_tuning.pedestrianDensity);
    const int targetVehicles = TargetCount(
        m_tuning.maxVehicles,
        m_tuning.vehicleDensity);

    RemoveExcess(AmbientEntityType::Pedestrian, targetPedestrians, view);
    RemoveExcess(AmbientEntityType::Vehicle, targetVehicles, view);

    m_pedestrianSpawnTimer = std::max(0.0f, m_pedestrianSpawnTimer - delta);
    m_vehicleSpawnTimer = std::max(0.0f, m_vehicleSpawnTimer - delta);

    const int maxSpawns = std::max(0, m_tuning.maxSpawnsPerUpdate);
    const float pedestrianInterval = SafeNonNegative(m_tuning.pedestrianSpawnInterval);
    const float vehicleInterval = SafeNonNegative(m_tuning.vehicleSpawnInterval);
    const float retryDelay = std::max(0.01f, m_tuning.failedSpawnRetrySeconds);

    int spawned = 0;
    while (spawned < maxSpawns
        && CountType(AmbientEntityType::Pedestrian) < targetPedestrians
        && m_pedestrianSpawnTimer <= 0.0f) {
        if (!TrySpawn(AmbientEntityType::Pedestrian, view)) {
            m_pedestrianSpawnTimer = retryDelay;
            break;
        }
        ++spawned;
        m_pedestrianSpawnTimer += pedestrianInterval;
    }

    while (spawned < maxSpawns
        && CountType(AmbientEntityType::Vehicle) < targetVehicles
        && m_vehicleSpawnTimer <= 0.0f) {
        if (!TrySpawn(AmbientEntityType::Vehicle, view)) {
            m_vehicleSpawnTimer = retryDelay;
            break;
        }
        ++spawned;
        m_vehicleSpawnTimer += vehicleInterval;
    }
}

} // namespace ag3d::ai

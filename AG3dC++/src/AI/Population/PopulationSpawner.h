#pragma once

#include "../AIMath.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ag3d::ai {

enum class AmbientEntityType : std::uint8_t {
    Pedestrian,
    Vehicle,
};

// Plain tuning data. The density fields are intended to be exposed as ImGui
// sliders; the spawner itself has no UI or renderer dependency.
struct PopulationTuning {
    float pedestrianDensity = 0.5f;
    float vehicleDensity = 0.35f;
    int maxPedestrians = 64;
    int maxVehicles = 32;
    float spawnRadius = 80.0f;
    float despawnRadius = 150.0f;
    float minSpawnDistance = 20.0f;
    float spawnGroundHeight = 0.0f;
    float pedestrianSpawnInterval = 0.5f;
    float vehicleSpawnInterval = 1.0f;
    float pedestrianSpeedMin = 1.0f;
    float pedestrianSpeedMax = 1.8f;
    float vehicleSpeedMin = 6.0f;
    float vehicleSpeedMax = 15.0f;
    float separationRadius = 2.0f;
    float failedSpawnRetrySeconds = 0.5f;
    int maxSpawnsPerUpdate = 4;
};

struct SpawnView {
    Vector3 position{};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    Vector3 right{1.0f, 0.0f, 0.0f};
    Vector3 up{0.0f, 1.0f, 0.0f};
    float nearDistance = 0.1f;
    float farDistance = 120.0f;
    float horizontalFovDegrees = 90.0f;
    float verticalFovDegrees = 60.0f;
};

struct PopulationSpawnPoint {
    Vector3 position{};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    bool allowPedestrians = true;
    bool allowVehicles = true;
};

struct AmbientEntity {
    std::uint32_t id = 0;
    AmbientEntityType type = AmbientEntityType::Pedestrian;
    Vector3 position{};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    float speed = 0.0f;
    float age = 0.0f;
};

struct PopulationStats {
    int pedestrianCount = 0;
    int vehicleCount = 0;
    int targetPedestrians = 0;
    int targetVehicles = 0;
};

class PopulationSpawner final {
public:
    explicit PopulationSpawner(
        PopulationTuning tuning = {},
        std::uint32_t seed = 0x9E3779B9u);

    // Clears active entities and resets timers/RNG. Spawn points are retained.
    void Reset();
    void SetSeed(std::uint32_t seed) noexcept;

    [[nodiscard]] PopulationTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const PopulationTuning& Tuning() const noexcept { return m_tuning; }

    [[nodiscard]] std::vector<PopulationSpawnPoint>& SpawnPoints() noexcept { return m_spawnPoints; }
    [[nodiscard]] const std::vector<PopulationSpawnPoint>& SpawnPoints() const noexcept { return m_spawnPoints; }
    [[nodiscard]] const std::vector<AmbientEntity>& Entities() const noexcept { return m_entities; }

    [[nodiscard]] bool IsInView(const SpawnView& view, const Vector3& point) const noexcept;
    [[nodiscard]] PopulationStats Stats() const noexcept;

    // Fixed-step ambient population update: move, cull, adjust density and spawn
    // replacements outside the camera view.
    void Update(float deltaSeconds, const SpawnView& view);

private:
    [[nodiscard]] int TargetCount(int maximum, float density) const noexcept;
    [[nodiscard]] int CountType(AmbientEntityType type) const noexcept;
    [[nodiscard]] bool IsValidSpawnPosition(
        const SpawnView& view,
        const Vector3& position,
        AmbientEntityType type) const noexcept;
    [[nodiscard]] bool FindSpawnCandidate(
        AmbientEntityType type,
        const SpawnView& view,
        Vector3& outPosition,
        Vector3& outForward);
    [[nodiscard]] bool TrySpawn(AmbientEntityType type, const SpawnView& view);
    void RemoveExcess(AmbientEntityType type, int targetCount, const SpawnView& view);

    PopulationTuning m_tuning;
    std::uint32_t m_seed = 0x9E3779B9u;
    DeterministicRng m_rng;
    std::vector<PopulationSpawnPoint> m_spawnPoints;
    std::vector<AmbientEntity> m_entities;
    std::uint32_t m_nextEntityId = 1;
    std::size_t m_nextSpawnPointIndex = 0;
    float m_pedestrianSpawnTimer = 0.0f;
    float m_vehicleSpawnTimer = 0.0f;
};

} // namespace ag3d::ai

#pragma once

#include "SpatialOctree.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ag3d::world {

enum class StreamTier : std::uint8_t {
    Unloaded = 0,
    Interior, // Tier 0: enterable first-floor props, doors and furniture.
    Exterior, // Tier 1: high-detail shells, balconies and nearby props.
    Proxy,    // Tier 2: lightweight HLOD shell for distant buildings.
};

inline constexpr std::size_t kStreamTierCount = 4;

enum class StreamClass : std::uint8_t {
    Interior = 0, // Only exists inside the close interior radius.
    Exterior,     // Full detail near, HLOD proxy far away.
    ProxyOnly,    // Distant backdrop geometry, HLOD only.
    AlwaysLoaded, // Never unloaded (global landmarks, skybox anchors).
};

struct StreamEntity {
    EntityId id = kInvalidEntityId;
    StreamClass streamClass = StreamClass::Exterior;
    EntityKind kind = EntityKind::Building;
    std::uint32_t assetId = 0;
    Aabb bounds{};
    std::uint32_t layerMask = kAllLayers;

    [[nodiscard]] Vector3 Position() const noexcept { return bounds.Center(); }
};

// Radius fields map directly to ImGui sliders. Hysteresis prevents entities
// from thrashing at a tier boundary.
struct StreamTuning {
    float interiorRadius = 60.0f;
    float exteriorRadius = 250.0f;
    float proxyRadius = 4000.0f;
    float hysteresis = 12.0f;
    Aabb worldBounds = DefaultWorldBounds();
};

struct StreamEvent {
    EntityId id = kInvalidEntityId;
    StreamTier previous = StreamTier::Unloaded;
    StreamTier current = StreamTier::Unloaded;
};

// Counters intended for an ImGui streaming/debug panel.
struct StreamingStats {
    std::size_t registered = 0;
    std::size_t interiorCount = 0;
    std::size_t exteriorCount = 0;
    std::size_t proxyCount = 0;
    std::size_t activeCount = 0;
    std::size_t visibleCount = 0;
    std::size_t loadedThisUpdate = 0;
    std::size_t unloadedThisUpdate = 0;
    std::size_t promotedThisUpdate = 0;
    std::size_t demotedThisUpdate = 0;
    std::uint64_t updateCount = 0;
    float lastUpdateSeconds = 0.0f;
};

// Deterministic multi-tier world streamer. The octree supplies spatial
// relevance; tier assignment is pure math and produces stable, sorted results
// suitable for server-side streaming decisions.
class WorldStreamer final {
public:
    explicit WorldStreamer(StreamTuning tuning = {});

    void Reset();

    bool Register(StreamEntity entity);
    bool Unregister(EntityId id);
    bool UpdateEntityBounds(EntityId id, const Aabb& bounds);
    [[nodiscard]] bool Contains(EntityId id) const;
    [[nodiscard]] std::size_t RegisteredCount() const noexcept;

    [[nodiscard]] StreamTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const StreamTuning& Tuning() const noexcept { return m_tuning; }
    void SetTuning(const StreamTuning& tuning);

    // Viewer-centred update. frustum is optional and only fills the visibility
    // counter; it never changes tier assignment.
    void Update(
        const Vector3& viewerPosition,
        const Frustum* frustum = nullptr,
        float deltaSeconds = 0.0f);

    [[nodiscard]] StreamTier TierOf(EntityId id) const;
    [[nodiscard]] bool IsActive(EntityId id) const;
    [[nodiscard]] const std::vector<EntityId>& ActiveEntities(StreamTier tier) const;

    [[nodiscard]] const std::vector<StreamEvent>& Events() const noexcept {
        return m_events;
    }

    [[nodiscard]] StreamingStats Stats() const;
    [[nodiscard]] const SpatialOctree& Octree() const noexcept { return m_octree; }

    void QueryRadius(
        const Vector3& center,
        float radius,
        std::vector<EntityId>& out,
        std::uint32_t layerMask = kAllLayers) const;

    void QueryFrustum(
        const Frustum& frustum,
        std::vector<EntityId>& out,
        std::uint32_t layerMask = kAllLayers) const;

    [[nodiscard]] static const char* TierName(StreamTier tier) noexcept;
    [[nodiscard]] static const char* ClassName(StreamClass streamClass) noexcept;

private:
    [[nodiscard]] StreamTier DesiredTier(
        const StreamEntity& entity,
        StreamTier current,
        float distance) const noexcept;

    void ApplyTier(EntityId id, StreamTier previous, StreamTier current);
    void RebuildIndex();
    void SortActiveLists();

    StreamTuning m_tuning;
    SpatialOctree m_octree;
    std::unordered_map<EntityId, StreamEntity> m_entities;
    std::unordered_map<EntityId, StreamTier> m_activeTiers;

    std::array<std::vector<EntityId>, 3> m_activeByTier;

    std::vector<StreamEvent> m_events;
    std::vector<EntityId> m_empty;
    std::vector<EntityId> m_scratch;

    StreamingStats m_stats;
    std::uint64_t m_updateCount = 0;
    float m_lastUpdateSeconds = 0.0f;
    bool m_indexDirty = true;
};

} // namespace ag3d::world

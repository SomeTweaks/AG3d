#include "WorldStreamer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ag3d::world {

namespace {

[[nodiscard]] std::size_t TierIndex(StreamTier tier) noexcept {
    switch (tier) {
    case StreamTier::Interior: return 0;
    case StreamTier::Exterior: return 1;
    case StreamTier::Proxy: return 2;
    case StreamTier::Unloaded: return 3;
    }
    return 3;
}

} // namespace

WorldStreamer::WorldStreamer(StreamTuning tuning)
    : m_tuning(std::move(tuning)),
      m_octree(OctreeTuning{m_tuning.worldBounds}) {
    Reset();
}

void WorldStreamer::Reset() {
    m_entities.clear();
    m_activeTiers.clear();
    for (std::vector<EntityId>& list : m_activeByTier) {
        list.clear();
    }
    m_events.clear();
    m_scratch.clear();
    m_octree.Clear();
    m_stats = {};
    m_updateCount = 0;
    m_lastUpdateSeconds = 0.0f;
    m_indexDirty = true;
}

bool WorldStreamer::Register(StreamEntity entity) {
    if (entity.id == kInvalidEntityId
        || m_entities.find(entity.id) != m_entities.end()) {
        return false;
    }

    entity.bounds = NormalizeBounds(entity.bounds);
    m_entities.emplace(entity.id, entity);
    m_indexDirty = true;
    return true;
}

bool WorldStreamer::Unregister(EntityId id) {
    const auto found = m_entities.find(id);
    if (found == m_entities.end()) {
        return false;
    }

    const auto active = m_activeTiers.find(id);
    if (active != m_activeTiers.end() && active->second != StreamTier::Unloaded) {
        std::vector<EntityId>& list = m_activeByTier[TierIndex(active->second)];
        list.erase(std::remove(list.begin(), list.end(), id), list.end());
        m_activeTiers.erase(active);
    }

    m_entities.erase(found);
    m_indexDirty = true;
    return true;
}

bool WorldStreamer::UpdateEntityBounds(EntityId id, const Aabb& bounds) {
    const auto found = m_entities.find(id);
    if (found == m_entities.end()) {
        return false;
    }

    found->second.bounds = NormalizeBounds(bounds);
    m_indexDirty = true;
    return true;
}

bool WorldStreamer::Contains(EntityId id) const {
    return m_entities.find(id) != m_entities.end();
}

std::size_t WorldStreamer::RegisteredCount() const noexcept {
    return m_entities.size();
}

void WorldStreamer::SetTuning(const StreamTuning& tuning) {
    m_tuning = tuning;
    m_indexDirty = true;
}

StreamTier WorldStreamer::TierOf(EntityId id) const {
    const auto found = m_activeTiers.find(id);
    return found == m_activeTiers.end() ? StreamTier::Unloaded : found->second;
}

bool WorldStreamer::IsActive(EntityId id) const {
    return TierOf(id) != StreamTier::Unloaded;
}

const std::vector<EntityId>& WorldStreamer::ActiveEntities(StreamTier tier) const {
    switch (tier) {
    case StreamTier::Interior: return m_activeByTier[0];
    case StreamTier::Exterior: return m_activeByTier[1];
    case StreamTier::Proxy: return m_activeByTier[2];
    case StreamTier::Unloaded: break;
    }
    return m_empty;
}

StreamTier WorldStreamer::DesiredTier(
    const StreamEntity& entity,
    StreamTier current,
    float distance) const noexcept {
    const float interiorRadius = std::max(0.0f, m_tuning.interiorRadius);
    const float exteriorRadius = std::max(0.0f, m_tuning.exteriorRadius);
    const float proxyRadius = std::max(0.0f, m_tuning.proxyRadius);
    const float hysteresis = std::max(0.0f, m_tuning.hysteresis);

    const auto within = [distance, hysteresis](float radius, bool active) {
        return distance <= radius + (active ? hysteresis : 0.0f);
    };

    switch (entity.streamClass) {
    case StreamClass::Interior:
        return within(interiorRadius, current == StreamTier::Interior)
            ? StreamTier::Interior
            : StreamTier::Unloaded;

    case StreamClass::Exterior:
        if (within(exteriorRadius, current == StreamTier::Exterior)) {
            return StreamTier::Exterior;
        }
        if (within(proxyRadius, current == StreamTier::Proxy)) {
            return StreamTier::Proxy;
        }
        return StreamTier::Unloaded;

    case StreamClass::ProxyOnly:
        return within(proxyRadius, current == StreamTier::Proxy)
            ? StreamTier::Proxy
            : StreamTier::Unloaded;

    case StreamClass::AlwaysLoaded:
        return StreamTier::Exterior;
    }

    return StreamTier::Unloaded;
}

void WorldStreamer::ApplyTier(
    EntityId id,
    StreamTier previous,
    StreamTier current) {
    const std::size_t previousIndex = TierIndex(previous);
    if (previousIndex < m_activeByTier.size()) {
        std::vector<EntityId>& list = m_activeByTier[previousIndex];
        list.erase(std::remove(list.begin(), list.end(), id), list.end());
    }

    const std::size_t currentIndex = TierIndex(current);
    if (currentIndex < m_activeByTier.size()) {
        m_activeByTier[currentIndex].push_back(id);
        m_activeTiers[id] = current;
    } else {
        m_activeTiers.erase(id);
    }

    m_events.push_back({id, previous, current});

    if (previous == StreamTier::Unloaded) {
        ++m_stats.loadedThisUpdate;
    } else if (current == StreamTier::Unloaded) {
        ++m_stats.unloadedThisUpdate;
    } else if (static_cast<std::uint8_t>(current)
        < static_cast<std::uint8_t>(previous)) {
        ++m_stats.promotedThisUpdate;
    } else {
        ++m_stats.demotedThisUpdate;
    }
}

void WorldStreamer::RebuildIndex() {
    Aabb bounds = NormalizeBounds(m_tuning.worldBounds);
    for (const auto& [id, entity] : m_entities) {
        (void)id;
        bounds = Aabb::Union(bounds, NormalizeBounds(entity.bounds));
    }

    m_octree.SetBounds(bounds);

    std::vector<SpatialEntry> entries;
    entries.reserve(m_entities.size());
    for (const auto& [id, entity] : m_entities) {
        entries.push_back({
            id,
            entity.kind,
            entity.bounds,
            entity.layerMask,
        });
    }

    std::sort(
        entries.begin(),
        entries.end(),
        [](const SpatialEntry& lhs, const SpatialEntry& rhs) {
            return lhs.id < rhs.id;
        });

    m_octree.Rebuild(entries);
    m_indexDirty = false;
}

void WorldStreamer::SortActiveLists() {
    for (std::vector<EntityId>& list : m_activeByTier) {
        std::sort(list.begin(), list.end());
    }
}

void WorldStreamer::Update(
    const Vector3& viewerPosition,
    const Frustum* frustum,
    float deltaSeconds) {
    m_events.clear();
    m_stats.loadedThisUpdate = 0;
    m_stats.unloadedThisUpdate = 0;
    m_stats.promotedThisUpdate = 0;
    m_stats.demotedThisUpdate = 0;

    if (m_indexDirty) {
        RebuildIndex();
    }

    const float maxRadius = std::max({
        std::max(0.0f, m_tuning.interiorRadius),
        std::max(0.0f, m_tuning.exteriorRadius),
        std::max(0.0f, m_tuning.proxyRadius),
    });

    m_scratch.clear();
    m_octree.QueryRadius(
        viewerPosition,
        maxRadius,
        m_scratch,
        kAllLayers,
        false);

    for (const auto& [id, entity] : m_entities) {
        if (entity.streamClass == StreamClass::AlwaysLoaded) {
            m_scratch.push_back(id);
        }
    }

    for (const std::vector<EntityId>& list : m_activeByTier) {
        m_scratch.insert(m_scratch.end(), list.begin(), list.end());
    }

    std::sort(m_scratch.begin(), m_scratch.end());
    m_scratch.erase(
        std::unique(m_scratch.begin(), m_scratch.end()),
        m_scratch.end());

    for (const EntityId id : m_scratch) {
        const auto found = m_entities.find(id);
        if (found == m_entities.end()) {
            continue;
        }

        const StreamEntity& entity = found->second;
        const StreamTier previous = TierOf(id);
        const float distance = entity.bounds.DistanceTo(viewerPosition);
        const StreamTier desired = DesiredTier(entity, previous, distance);
        if (desired != previous) {
            ApplyTier(id, previous, desired);
        }
    }

    SortActiveLists();

    m_stats.registered = m_entities.size();
    m_stats.interiorCount = m_activeByTier[0].size();
    m_stats.exteriorCount = m_activeByTier[1].size();
    m_stats.proxyCount = m_activeByTier[2].size();
    m_stats.activeCount = m_stats.interiorCount
        + m_stats.exteriorCount
        + m_stats.proxyCount;

    m_stats.visibleCount = 0;
    if (frustum != nullptr) {
        for (const std::vector<EntityId>& list : m_activeByTier) {
            for (const EntityId id : list) {
                const auto found = m_entities.find(id);
                if (found != m_entities.end()
                    && frustum->Intersects(found->second.bounds)) {
                    ++m_stats.visibleCount;
                }
            }
        }
    }

    ++m_updateCount;
    m_stats.updateCount = m_updateCount;
    m_stats.lastUpdateSeconds = std::max(0.0f, deltaSeconds);
    m_lastUpdateSeconds = m_stats.lastUpdateSeconds;
}

StreamingStats WorldStreamer::Stats() const {
    StreamingStats stats = m_stats;
    stats.registered = m_entities.size();
    stats.interiorCount = m_activeByTier[0].size();
    stats.exteriorCount = m_activeByTier[1].size();
    stats.proxyCount = m_activeByTier[2].size();
    stats.activeCount = stats.interiorCount
        + stats.exteriorCount
        + stats.proxyCount;
    stats.updateCount = m_updateCount;
    stats.lastUpdateSeconds = m_lastUpdateSeconds;
    return stats;
}

void WorldStreamer::QueryRadius(
    const Vector3& center,
    float radius,
    std::vector<EntityId>& out,
    std::uint32_t layerMask) const {
    m_octree.QueryRadius(center, radius, out, layerMask, true);
}

void WorldStreamer::QueryFrustum(
    const Frustum& frustum,
    std::vector<EntityId>& out,
    std::uint32_t layerMask) const {
    m_octree.QueryFrustum(frustum, out, layerMask, true);
}

const char* WorldStreamer::TierName(StreamTier tier) noexcept {
    switch (tier) {
    case StreamTier::Unloaded: return "Unloaded";
    case StreamTier::Interior: return "Interior";
    case StreamTier::Exterior: return "Exterior";
    case StreamTier::Proxy: return "Proxy";
    }
    return "Unloaded";
}

const char* WorldStreamer::ClassName(StreamClass streamClass) noexcept {
    switch (streamClass) {
    case StreamClass::Interior: return "Interior";
    case StreamClass::Exterior: return "Exterior";
    case StreamClass::ProxyOnly: return "ProxyOnly";
    case StreamClass::AlwaysLoaded: return "AlwaysLoaded";
    }
    return "Exterior";
}

} // namespace ag3d::world

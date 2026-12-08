#include "SpatialOctree.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace ag3d::world {

namespace {

[[nodiscard]] float NodeExtent(const Aabb& bounds) noexcept {
    return std::max({
        bounds.maximum.x - bounds.minimum.x,
        bounds.maximum.y - bounds.minimum.y,
        bounds.maximum.z - bounds.minimum.z,
    });
}

[[nodiscard]] Aabb ChildBounds(const Aabb& parent, int octant) noexcept {
    const Vector3 center = parent.Center();

    Aabb child;
    child.minimum = {
        (octant & 1) != 0 ? center.x : parent.minimum.x,
        (octant & 2) != 0 ? center.y : parent.minimum.y,
        (octant & 4) != 0 ? center.z : parent.minimum.z,
    };
    child.maximum = {
        (octant & 1) != 0 ? parent.maximum.x : center.x,
        (octant & 2) != 0 ? parent.maximum.y : center.y,
        (octant & 4) != 0 ? parent.maximum.z : center.z,
    };
    return child;
}

} // namespace

SpatialOctree::SpatialOctree(OctreeTuning tuning) {
    SetTuning(tuning);
}

void SpatialOctree::SetTuning(const OctreeTuning& tuning) {
    m_tuning = tuning;
    m_tuning.bounds = NormalizeBounds(tuning.bounds);
    m_tuning.maxDepth = std::max(1, tuning.maxDepth);
    m_tuning.maxEntriesPerNode = std::max<std::size_t>(1, tuning.maxEntriesPerNode);
    m_tuning.minNodeExtent = std::max(0.01f, tuning.minNodeExtent);
    Clear();
}

void SpatialOctree::SetBounds(const Aabb& bounds) {
    m_tuning.bounds = NormalizeBounds(bounds);
    Clear();
}

void SpatialOctree::Clear() {
    m_nodes.clear();
    m_entries.clear();
    m_indexById.clear();
    m_root = -1;
    m_count = 0;
}

void SpatialOctree::Rebuild(std::span<const SpatialEntry> entries) {
    Clear();
    for (const SpatialEntry& entry : entries) {
        Insert(entry);
    }
}

bool SpatialOctree::Insert(const SpatialEntry& entry) {
    if (entry.id == kInvalidEntityId) {
        return false;
    }

    SpatialEntry normalized = entry;
    normalized.bounds = NormalizeBounds(entry.bounds);
    if (!m_tuning.bounds.Contains(normalized.bounds)) {
        return false;
    }

    if (Contains(entry.id)) {
        Remove(entry.id);
    }

    if (m_root < 0) {
        m_root = CreateNode(m_tuning.bounds, 0);
    }

    const std::uint32_t index = static_cast<std::uint32_t>(m_entries.size());
    m_entries.push_back({normalized, true});
    m_indexById.emplace(entry.id, index);
    InsertIndex(m_root, index);
    ++m_count;
    return true;
}

bool SpatialOctree::Remove(EntityId id) {
    const auto found = m_indexById.find(id);
    if (found == m_indexById.end()) {
        return false;
    }

    const std::uint32_t index = found->second;
    if (index < m_entries.size() && m_entries[index].alive) {
        EraseIndex(m_root, index);
        m_entries[index].alive = false;
        --m_count;
    }
    m_indexById.erase(found);
    return true;
}

bool SpatialOctree::Update(EntityId id, const Aabb& bounds) {
    const auto found = m_indexById.find(id);
    if (found == m_indexById.end()) {
        return false;
    }

    const Aabb normalized = NormalizeBounds(bounds);
    if (!m_tuning.bounds.Contains(normalized)) {
        return false;
    }

    SpatialEntry updated = m_entries[found->second].entry;
    updated.bounds = normalized;
    Remove(id);
    return Insert(updated);
}

bool SpatialOctree::Contains(EntityId id) const {
    return m_indexById.find(id) != m_indexById.end();
}

int SpatialOctree::CreateNode(const Aabb& bounds, int depth) {
    Node node;
    node.bounds = bounds;
    node.depth = depth;
    m_nodes.push_back(std::move(node));
    return static_cast<int>(m_nodes.size()) - 1;
}

void SpatialOctree::Subdivide(int nodeIndex) {
    const Aabb bounds = m_nodes[nodeIndex].bounds;
    const int childDepth = m_nodes[nodeIndex].depth + 1;

    std::array<int, 8> children{};
    for (int octant = 0; octant < 8; ++octant) {
        children[static_cast<std::size_t>(octant)] = CreateNode(
            ChildBounds(bounds, octant),
            childDepth);
    }

    std::vector<std::uint32_t> existing = std::move(m_nodes[nodeIndex].items);
    m_nodes[nodeIndex].items.clear();
    m_nodes[nodeIndex].leaf = false;
    m_nodes[nodeIndex].children = children;

    for (const std::uint32_t index : existing) {
        bool placed = false;
        for (const int child : children) {
            if (m_nodes[child].bounds.Overlaps(m_entries[index].entry.bounds)) {
                InsertIndex(child, index);
                placed = true;
            }
        }
        if (!placed) {
            m_nodes[nodeIndex].items.push_back(index);
        }
    }
}

void SpatialOctree::InsertIndex(int nodeIndex, std::uint32_t entryIndex) {
    if (nodeIndex < 0 || entryIndex >= m_entries.size()) {
        return;
    }

    const Aabb& entryBounds = m_entries[entryIndex].entry.bounds;
    if (!m_nodes[nodeIndex].bounds.Overlaps(entryBounds)) {
        return;
    }

    const bool leaf = m_nodes[nodeIndex].leaf;
    const int depth = m_nodes[nodeIndex].depth;
    const std::size_t itemCount = m_nodes[nodeIndex].items.size();
    const float extent = NodeExtent(m_nodes[nodeIndex].bounds);

    if (leaf) {
        if (itemCount < m_tuning.maxEntriesPerNode
            || depth >= m_tuning.maxDepth
            || extent <= m_tuning.minNodeExtent) {
            m_nodes[nodeIndex].items.push_back(entryIndex);
            return;
        }
        Subdivide(nodeIndex);
    }

    const std::array<int, 8> children = m_nodes[nodeIndex].children;
    bool placed = false;
    for (const int child : children) {
        if (child < 0) {
            continue;
        }
        if (m_nodes[child].bounds.Overlaps(entryBounds)) {
            InsertIndex(child, entryIndex);
            placed = true;
        }
    }

    if (!placed) {
        m_nodes[nodeIndex].items.push_back(entryIndex);
    }
}

void SpatialOctree::EraseIndex(int nodeIndex, std::uint32_t entryIndex) {
    if (nodeIndex < 0) {
        return;
    }

    std::vector<std::uint32_t>& items = m_nodes[nodeIndex].items;
    items.erase(
        std::remove(items.begin(), items.end(), entryIndex),
        items.end());

    if (!m_nodes[nodeIndex].leaf) {
        const std::array<int, 8> children = m_nodes[nodeIndex].children;
        for (const int child : children) {
            EraseIndex(child, entryIndex);
        }
    }
}

bool SpatialOctree::EntryMatches(
    std::uint32_t entryIndex,
    std::uint32_t layerMask) const noexcept {
    if (entryIndex >= m_entries.size()) {
        return false;
    }
    const StoredEntry& stored = m_entries[entryIndex];
    return stored.alive && (stored.entry.layerMask & layerMask) != 0u;
}

void SpatialOctree::QueryRadiusNode(
    int nodeIndex,
    const Vector3& center,
    float radiusSquared,
    std::uint32_t layerMask,
    std::vector<EntityId>& collected) const {
    if (nodeIndex < 0) {
        return;
    }

    const Node& node = m_nodes[nodeIndex];
    if (node.bounds.DistanceSquaredTo(center) > radiusSquared) {
        return;
    }

    for (const std::uint32_t index : node.items) {
        if (!EntryMatches(index, layerMask)) {
            continue;
        }
        if (m_entries[index].entry.bounds.DistanceSquaredTo(center) <= radiusSquared) {
            collected.push_back(m_entries[index].entry.id);
        }
    }

    if (!node.leaf) {
        for (const int child : node.children) {
            QueryRadiusNode(child, center, radiusSquared, layerMask, collected);
        }
    }
}

void SpatialOctree::QueryAabbNode(
    int nodeIndex,
    const Aabb& bounds,
    std::uint32_t layerMask,
    std::vector<EntityId>& collected) const {
    if (nodeIndex < 0) {
        return;
    }

    const Node& node = m_nodes[nodeIndex];
    if (!node.bounds.Overlaps(bounds)) {
        return;
    }

    for (const std::uint32_t index : node.items) {
        if (!EntryMatches(index, layerMask)) {
            continue;
        }
        if (m_entries[index].entry.bounds.Overlaps(bounds)) {
            collected.push_back(m_entries[index].entry.id);
        }
    }

    if (!node.leaf) {
        for (const int child : node.children) {
            QueryAabbNode(child, bounds, layerMask, collected);
        }
    }
}

void SpatialOctree::QueryFrustumNode(
    int nodeIndex,
    const Frustum& frustum,
    std::uint32_t layerMask,
    std::vector<EntityId>& collected) const {
    if (nodeIndex < 0) {
        return;
    }

    const Node& node = m_nodes[nodeIndex];
    if (!frustum.Intersects(node.bounds)) {
        return;
    }

    for (const std::uint32_t index : node.items) {
        if (!EntryMatches(index, layerMask)) {
            continue;
        }
        if (frustum.Intersects(m_entries[index].entry.bounds)) {
            collected.push_back(m_entries[index].entry.id);
        }
    }

    if (!node.leaf) {
        for (const int child : node.children) {
            QueryFrustumNode(child, frustum, layerMask, collected);
        }
    }
}

void SpatialOctree::Finalize(
    std::vector<EntityId>& collected,
    std::vector<EntityId>& out,
    bool clearOutput) {
    std::sort(collected.begin(), collected.end());
    collected.erase(std::unique(collected.begin(), collected.end()), collected.end());

    if (clearOutput) {
        out.clear();
    }
    out.insert(out.end(), collected.begin(), collected.end());
}

std::size_t SpatialOctree::QueryRadius(
    const Vector3& center,
    float radius,
    std::vector<EntityId>& out,
    std::uint32_t layerMask,
    bool clearOutput) const {
    const float clampedRadius = std::max(0.0f, radius);
    const float radiusSquared = clampedRadius * clampedRadius;

    std::vector<EntityId> collected;
    if (m_root >= 0) {
        QueryRadiusNode(m_root, center, radiusSquared, layerMask, collected);
    }

    Finalize(collected, out, clearOutput);
    return collected.size();
}

std::size_t SpatialOctree::QueryAabb(
    const Aabb& bounds,
    std::vector<EntityId>& out,
    std::uint32_t layerMask,
    bool clearOutput) const {
    const Aabb query = NormalizeBounds(bounds);

    std::vector<EntityId> collected;
    if (m_root >= 0) {
        QueryAabbNode(m_root, query, layerMask, collected);
    }

    Finalize(collected, out, clearOutput);
    return collected.size();
}

std::size_t SpatialOctree::QueryFrustum(
    const Frustum& frustum,
    std::vector<EntityId>& out,
    std::uint32_t layerMask,
    bool clearOutput) const {
    std::vector<EntityId> collected;
    if (m_root >= 0) {
        QueryFrustumNode(m_root, frustum, layerMask, collected);
    }

    Finalize(collected, out, clearOutput);
    return collected.size();
}

void SpatialOctree::CollectStats(int nodeIndex, OctreeStats& stats) const {
    if (nodeIndex < 0) {
        return;
    }

    const Node& node = m_nodes[nodeIndex];
    ++stats.nodeCount;
    stats.itemCount += node.items.size();
    stats.maxDepth = std::max(stats.maxDepth, node.depth);
    if (node.leaf) {
        ++stats.leafCount;
        return;
    }

    for (const int child : node.children) {
        CollectStats(child, stats);
    }
}

OctreeStats SpatialOctree::Stats() const {
    OctreeStats stats;
    stats.entryCount = m_count;
    if (m_root >= 0) {
        CollectStats(m_root, stats);
    }
    return stats;
}

} // namespace ag3d::world

#pragma once

#include "WorldMath.h"

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace ag3d::world {

using EntityId = std::uint32_t;

inline constexpr EntityId kInvalidEntityId = 0xFFFFFFFFu;
inline constexpr std::uint32_t kAllLayers = 0xFFFFFFFFu;

enum class EntityKind : std::uint8_t {
    Building = 0,
    Prop,
    Door,
    InteriorProp,
    Dynamic,
    Count,
};

[[nodiscard]] inline constexpr std::uint32_t LayerBit(EntityKind kind) noexcept {
    const std::uint32_t index = static_cast<std::uint32_t>(kind);
    return index < static_cast<std::uint32_t>(EntityKind::Count)
        ? (1u << index)
        : kAllLayers;
}

struct SpatialEntry {
    EntityId id = kInvalidEntityId;
    EntityKind kind = EntityKind::Building;
    Aabb bounds{};
    std::uint32_t layerMask = kAllLayers;
};

struct OctreeTuning {
    Aabb bounds = DefaultWorldBounds();
    int maxDepth = 7;
    std::size_t maxEntriesPerNode = 8;
    float minNodeExtent = 2.0f;
};

struct OctreeStats {
    std::size_t nodeCount = 0;
    std::size_t leafCount = 0;
    std::size_t itemCount = 0;
    std::size_t entryCount = 0;
    int maxDepth = 0;
};

// Static/dynamic 3D spatial index. Entries are duplicated into every child node
// they overlap, then de-duplicated per query. All query results are sorted by
// entity id, which keeps spatial relevance filtering deterministic.
class SpatialOctree final {
public:
    explicit SpatialOctree(OctreeTuning tuning = {});

    void SetTuning(const OctreeTuning& tuning);
    [[nodiscard]] const OctreeTuning& Tuning() const noexcept { return m_tuning; }

    // Clears every entry and re-roots the tree at the new bounds.
    void SetBounds(const Aabb& bounds);
    [[nodiscard]] const Aabb& Bounds() const noexcept { return m_tuning.bounds; }

    void Clear();
    void Rebuild(std::span<const SpatialEntry> entries);

    bool Insert(const SpatialEntry& entry);
    bool Remove(EntityId id);
    bool Update(EntityId id, const Aabb& bounds);
    [[nodiscard]] bool Contains(EntityId id) const;

    [[nodiscard]] std::size_t Size() const noexcept { return m_count; }
    [[nodiscard]] OctreeStats Stats() const;

    // Query results are appended to out (unless clearOutput is true). The
    // number of unique entities appended is returned.
    std::size_t QueryRadius(
        const Vector3& center,
        float radius,
        std::vector<EntityId>& out,
        std::uint32_t layerMask = kAllLayers,
        bool clearOutput = true) const;

    std::size_t QueryAabb(
        const Aabb& bounds,
        std::vector<EntityId>& out,
        std::uint32_t layerMask = kAllLayers,
        bool clearOutput = true) const;

    std::size_t QueryFrustum(
        const Frustum& frustum,
        std::vector<EntityId>& out,
        std::uint32_t layerMask = kAllLayers,
        bool clearOutput = true) const;

private:
    struct Node {
        Aabb bounds{};
        int depth = 0;
        bool leaf = true;
        std::vector<std::uint32_t> items;
        std::array<int, 8> children{-1, -1, -1, -1, -1, -1, -1, -1};
    };

    struct StoredEntry {
        SpatialEntry entry{};
        bool alive = false;
    };

    [[nodiscard]] int CreateNode(const Aabb& bounds, int depth);
    void Subdivide(int nodeIndex);
    void InsertIndex(int nodeIndex, std::uint32_t entryIndex);
    void EraseIndex(int nodeIndex, std::uint32_t entryIndex);

    void QueryRadiusNode(
        int nodeIndex,
        const Vector3& center,
        float radiusSquared,
        std::uint32_t layerMask,
        std::vector<EntityId>& collected) const;

    void QueryAabbNode(
        int nodeIndex,
        const Aabb& bounds,
        std::uint32_t layerMask,
        std::vector<EntityId>& collected) const;

    void QueryFrustumNode(
        int nodeIndex,
        const Frustum& frustum,
        std::uint32_t layerMask,
        std::vector<EntityId>& collected) const;

    void CollectStats(int nodeIndex, OctreeStats& stats) const;

    [[nodiscard]] bool EntryMatches(
        std::uint32_t entryIndex,
        std::uint32_t layerMask) const noexcept;

    static void Finalize(
        std::vector<EntityId>& collected,
        std::vector<EntityId>& out,
        bool clearOutput);

    OctreeTuning m_tuning;
    std::vector<Node> m_nodes;
    std::vector<StoredEntry> m_entries;
    std::unordered_map<EntityId, std::uint32_t> m_indexById;
    int m_root = -1;
    std::size_t m_count = 0;
};

} // namespace ag3d::world

// =============================================================================
//  Gameplay/v22/PickupSpawner.h
//  AG3D — deterministic pickup placement (health / ammo / armor) over lots and
//  roads, with respawn timers and a magnet radius (gameplay, v22).
//
//  Hard constraints (same contract as src/Audio/v22, src/PCG/v22):
//    * C++20, no platform headers, no D3D12, no rand(), no time(), no static
//      mutable state. Two spawners with identical input and identical Step()
//      sequences are bit-identical, and the layout never depends on the host.
//    * The only dependency is Core/Math/AGMath.h (Vector3, Aabb,
//      DeterministicRng, HashCombine, ...).
//    * Everything is plain public data (tuning structs) so an editor / ImGui
//      layer can bind directly.
//    * Fixed timestep: Step(dt) converts real time into whole fixedDt ticks and
//      every timer is expressed in *integer ticks*, so "respawn after exactly
//      N ticks" is exact and frame-rate independent.
//    * Hard bounded: the number of live pickups never exceeds
//      tuning.maxPickups and placement loops are attempt-bounded, so a
//      pathological lot/road set can never blow up memory or time.
// =============================================================================

#pragma once

#include "../../Core/Math/AGMath.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ag3d::gameplay::v22 {

// -----------------------------------------------------------------------------
//  Pickup kinds. Keep in sync with the `kinds` array below (kPickupKindCount).
// -----------------------------------------------------------------------------
enum class PickupKind : std::uint8_t {
    Health = 0,
    Ammo = 1,
    Armor = 2,
};

inline constexpr int kPickupKindCount = 3;

// -----------------------------------------------------------------------------
//  Tuning. Public fields only; safe to expose through the editor.
// -----------------------------------------------------------------------------
struct PickupKindTuning {
    // Relative weight used by the deterministic kind roll.
    float weight = 1.0f;
    // Seconds before a collected pickup becomes available again.
    float respawnSeconds = 20.0f;
    // Collection radius for this kind (the "magnet").
    float magnetRadius = 2.0f;
    // Gameplay payload handed back to the collector.
    float amount = 25.0f;
    // Visual/physics radius (informational, used by the editor gizmos).
    float pickupRadius = 0.4f;
};

// A buildable lot: any axis-aligned footprint. The pickup sits on the lot's
// top surface (bounds.maximum.y) unless the bounds are degenerate.
struct PickupLot {
    Aabb bounds{};
};

// A road run used for curb-side pickups. `a` -> `b` is the centreline
// direction and `width` is the full asphalt width.
struct PickupRoad {
    Vector3 a{};
    Vector3 b{};
    float width = 8.0f;
};

// Sensible per-kind defaults (health is common, armor is rare and slow to
// come back). Kept as a function so each array slot can default differently.
[[nodiscard]] inline std::array<PickupKindTuning, kPickupKindCount>
DefaultPickupKindTuning() noexcept {
    std::array<PickupKindTuning, kPickupKindCount> kinds{};
    kinds[0] = PickupKindTuning{1.0f, 20.0f, 2.2f, 25.0f, 0.40f}; // Health
    kinds[1] = PickupKindTuning{1.0f, 15.0f, 2.0f, 30.0f, 0.35f}; // Ammo
    kinds[2] = PickupKindTuning{0.6f, 35.0f, 2.4f, 50.0f, 0.45f}; // Armor
    return kinds;
}

struct PickupSpawnerTuning {
    // Fixed simulation timestep (seconds). Timers are integer multiples of it.
    float fixedDt = 1.0f / 60.0f;
    // Hard cap on the number of live pickups.
    std::uint32_t maxPickups = 256u;
    // Minimum world distance between two pickups (XZ plane).
    float minSeparation = 3.0f;
    // Keep pickups this far inside the lot AABB edges.
    float lotInset = 2.0f;
    // Maximum pickups placed on a single lot.
    int maxPerLot = 3;
    // Distance between curb-side pickups along a road.
    float roadSpacing = 40.0f;
    // Extra lateral clearance beyond half the road width.
    float roadSideOffset = 1.2f;
    // Roads shorter than this are skipped entirely.
    float minRoadLength = 8.0f;
    // Bound on placement candidates examined per lot (never allocates beyond
    // maxPickups regardless of how degenerate the input is).
    int maxPlacementAttemptsPerLot = 16;
    // Bound on curb placements per road.
    int maxPlacementsPerRoad = 64;
    // Seed for the placement RNG (DeterministicRng, xorshift).
    std::uint32_t seed = 0x5EED1234u;

    std::array<PickupKindTuning, kPickupKindCount> kinds = DefaultPickupKindTuning();
};

// -----------------------------------------------------------------------------
//  Runtime data
// -----------------------------------------------------------------------------
struct Pickup {
    Vector3 position{};
    PickupKind kind = PickupKind::Health;
    // Stable id derived from (seed, placement index); safe to use as a net id.
    std::uint32_t id = 0;
    // Source tag for debugging / editor filters: 0 = lot, >0 = road index+1.
    std::uint32_t source = 0;
    bool available = true;
    std::uint32_t respawnTicksRemaining = 0;
    std::uint32_t respawnTicksTotal = 0;
    std::uint32_t timesCollected = 0;
};

struct PickupCollection {
    std::uint32_t id = 0;
    PickupKind kind = PickupKind::Health;
    float amount = 0.0f;
    Vector3 position{};
    float distance = 0.0f;
};

struct PickupStats {
    std::size_t totalPickups = 0;
    std::size_t availablePickups = 0;
    std::size_t collectedTotal = 0;
    std::uint64_t tick = 0;
    float elapsedSeconds = 0.0f;
    std::array<std::uint32_t, kPickupKindCount> totalPerKind{};
    std::array<std::uint32_t, kPickupKindCount> availablePerKind{};
    std::array<std::uint32_t, kPickupKindCount> collectedPerKind{};
};

// -----------------------------------------------------------------------------
//  PickupSpawner
// -----------------------------------------------------------------------------
class PickupSpawner final {
public:
    PickupSpawner() = default;
    explicit PickupSpawner(const PickupSpawnerTuning& tuning);

    // World input. Lots/roads are stored in insertion order; the placement
    // walk is over that exact order, which is what makes it deterministic.
    void ClearWorld() noexcept;
    void AddLot(const PickupLot& lot) noexcept;
    void AddLot(const Aabb& bounds) noexcept;
    void AddRoad(const PickupRoad& road) noexcept;
    [[nodiscard]] const std::vector<PickupLot>& Lots() const noexcept { return m_lots; }
    [[nodiscard]] const std::vector<PickupRoad>& Roads() const noexcept { return m_roads; }

    void SetTuning(const PickupSpawnerTuning& tuning) noexcept;
    [[nodiscard]] PickupSpawnerTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const PickupSpawnerTuning& Tuning() const noexcept { return m_tuning; }

    // Re-runs placement from scratch with the current tuning seed and world,
    // resets all timers, and clears the stats. Deterministic.
    void Reset() noexcept;
    // Places pickups without touching an existing layout (same result as
    // Reset() when the world is non-empty).
    void Build() noexcept;

    // Fixed-timestep advance. `dt` is real frame time.
    void Step(float dt) noexcept;

    // Collection. Returns the first available pickup of any kind whose
    // magnet radius reaches `collector`. False when nothing is in range.
    [[nodiscard]] bool TryCollect(const Vector3& collector,
                                  PickupCollection& out) noexcept;

    // Collects every available pickup within `maxDistance` (each still gated
    // by its own magnet radius), nearest first. Returns the count collected.
    [[nodiscard]] std::size_t CollectWithin(const Vector3& collector,
                                            float maxDistance,
                                            std::vector<PickupCollection>& out) noexcept;

    // Read-back.
    [[nodiscard]] const std::vector<Pickup>& Pickups() const noexcept { return m_pickups; }
    [[nodiscard]] PickupStats Stats() const noexcept;
    [[nodiscard]] std::size_t PickupCount() const noexcept { return m_pickups.size(); }
    [[nodiscard]] std::uint64_t Tick() const noexcept { return m_tick; }
    [[nodiscard]] float ElapsedSeconds() const noexcept { return m_elapsedSeconds; }
    [[nodiscard]] float FixedDt() const noexcept { return m_tuning.fixedDt; }

    // Per-kind respawn length in fixed ticks (what "exact respawn timing"
    // means in this module). Always >= 1.
    [[nodiscard]] std::uint32_t RespawnTicks(PickupKind kind) const noexcept;

    // Rolling hash over the placed layout + kind roll. Pinned in the tests.
    [[nodiscard]] std::uint32_t PlacementHash() const noexcept;

    // True when the spawner holds any input that placement needs.
    [[nodiscard]] bool HasWorld() const noexcept { return !m_lots.empty() || !m_roads.empty(); }

private:
    [[nodiscard]] PickupKind RollKind() noexcept;
    [[nodiscard]] bool IsFarEnough(const Vector3& position) const noexcept;
    void Emit(const Vector3& position, PickupKind kind, std::uint32_t source) noexcept;
    void PlaceFromLots() noexcept;
    void PlaceFromRoads() noexcept;
    void RecomputeHash() noexcept;

    PickupSpawnerTuning m_tuning{};
    std::vector<PickupLot> m_lots{};
    std::vector<PickupRoad> m_roads{};
    std::vector<Pickup> m_pickups{};
    DeterministicRng m_rng{};
    std::uint64_t m_tick = 0;
    float m_elapsedSeconds = 0.0f;
    float m_accumulator = 0.0f;
    std::uint32_t m_placementHash = 0;
    std::size_t m_collectedTotal = 0;
    std::array<std::uint32_t, kPickupKindCount> m_collectedPerKind{};
    bool m_hashDirty = true;
};

// -----------------------------------------------------------------------------
//  Free helpers
// -----------------------------------------------------------------------------

// Perpendicular of a horizontal direction (used for curb offsets):
// for d = (dx, 0, dz) this returns (dz, 0, -dx) with |p| == |d|.
[[nodiscard]] inline Vector3 HorizontalPerpendicular(const Vector3& direction) noexcept {
    return Vector3{direction.z, 0.0f, -direction.x};
}

} // namespace ag3d::gameplay::v22
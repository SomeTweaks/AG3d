// v22k_nav_tests.cpp - deterministic grid navigation tests (A* + smoothing + cache).
#include "World/Pathfinding/v22/GridNav.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using namespace ag3d::world::nav;

int g_failures = 0;

void Check(bool ok, const char* message) {
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

std::uint32_t Fnv1a32(const void* data, std::size_t bytes) noexcept {
    std::uint32_t hash = 2166136261u;
    const auto* b = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        hash ^= b[i];
        hash *= 16777619u;
    }
    return hash;
}

// 64x64 grid, 1 m cells, straight walkable corridor at z=32.
Grid MakeCorridorGrid() {
    GridConfig cfg;
    cfg.width = 64;
    cfg.height = 64;
    cfg.cellSize = 1.0f;
    std::vector<std::uint8_t> mask((64 * 64 + 7) / 8, 0);
    for (int x = 0; x < 64; ++x) {
        const std::size_t idx = static_cast<std::size_t>(32 * 64 + x);
        mask[idx / 8] |= static_cast<std::uint8_t>(1u << (7 - (idx % 8)));
    }
    Grid grid(cfg);
    grid.BuildFromMask(mask);
    return grid;
}

std::uint32_t HashPath(const std::vector<Vector2>& path) {
    return Fnv1a32(path.data(), path.size() * sizeof(Vector2));
}

}  // namespace

int main() {
    std::printf("=== v22k nav tests ===\n");
    Grid grid = MakeCorridorGrid();

    // Grid state hash is stable for the same mask.
    Check(grid.FNVHash() == MakeCorridorGrid().FNVHash(), "FNVHash deterministic");

    ag3d::DeterministicRng rng(0x9E3779B9u);

    // Path along the corridor. Cell (x, 32) has world center
    // (-32 + x + 0.5, 0 + 32.5) with the 64x64 grid origin at (-32, -32).
    const Vector3 startW{-30.5f, 0.0f, 0.5f};   // cell (1, 32)
    const Vector3 goalW{30.5f, 0.0f, 0.5f};     // cell (62, 32)
    auto path = FindPath(grid, startW, goalW, rng);
    Check(!path.empty(), "corridor path found");
    Check(path.size() == 2, "straight corridor smooths to 2 points");
    if (!path.empty()) {
        Check(path.front().x == startW.x && path.front().y == startW.z, "path starts at start cell center");
        Check(path.back().x == goalW.x && path.back().y == goalW.z, "path ends at goal cell center");
    }
    const std::uint32_t golden = HashPath(path);
    std::printf("  path golden hash: %08x\n", golden);

    // Determinism: same seed -> identical path hash.
    ag3d::DeterministicRng rng2(0x9E3779B9u);
    Check(HashPath(FindPath(grid, startW, goalW, rng2)) == golden,
          "same seed -> identical path");

    // Every smoothed point must be on a walkable cell.
    for (const Vector2& p : path) {
        const auto [cx, cz] = grid.WorldToGrid(p.x, p.y);
        Check(grid.IsWalkable(static_cast<std::uint32_t>(cx), static_cast<std::uint32_t>(cz)),
              "path point on walkable cell");
    }

    // Blocked goal -> empty path (world (10, -22) is cell (42, 10), an obstacle).
    ag3d::DeterministicRng rng3(1u);
    Check(FindPath(grid, startW, Vector3{10.0f, 0.0f, -21.5f}, rng3).empty(),
          "blocked goal -> empty path");

    // A* optimal length on open corridor equals Manhattan distance in cells.
    const auto [sx, sz] = grid.WorldToGrid(startW.x, startW.z);
    const auto [gx, gz] = grid.WorldToGrid(goalW.x, goalW.z);
    ag3d::DeterministicRng rng4(7u);
    const auto raw = AStarSearch(grid, {sx, sz}, {gx, gz}, rng4);
    Check(!raw.empty(), "A* raw path found");
    Check(static_cast<int>(raw.size()) - 1 == std::abs(gx - sx),
          "A* path length optimal on straight corridor");

    // No corner cutting: diagonal blocked by obstacles.
    {
        GridConfig cfg;
        cfg.width = 8;
        cfg.height = 8;
        cfg.cellSize = 1.0f;
        std::vector<std::uint8_t> mask((64 + 7) / 8, 0);
        auto setWalk = [&](int x, int z) {
            const std::size_t idx = static_cast<std::size_t>(z * 8 + x);
            mask[idx / 8] |= static_cast<std::uint8_t>(1u << (7 - (idx % 8)));
        };
        // Only (0,0), (1,1) walkable diagonally adjacent; (1,0) and (0,1) blocked.
        setWalk(0, 0);
        setWalk(1, 1);
        Grid g2(cfg);
        g2.BuildFromMask(mask);
        ag3d::DeterministicRng rng5(3u);
        Check(AStarSearch(g2, {0, 0}, {1, 1}, rng5).empty(), "no corner cutting");
    }

    // PathCache hit returns identical path.
    {
        PathCache cache(4);
        ag3d::DeterministicRng rng6(9u);
        const auto raw2 = AStarSearch(grid, {sx, sz}, {gx, gz}, rng6);
        const std::uint32_t h = Fnv1a32(raw2.data(), raw2.size() * sizeof(raw2[0]));
        std::vector<std::pair<std::int32_t, std::int32_t>> hitPath;
        Check(!cache.Lookup(h, hitPath), "cache miss first");
        cache.Insert(h, raw2);
        Check(cache.Lookup(h, hitPath) && hitPath == raw2, "cache hit identical");
        Check(cache.HasHit(), "HasHit after hit");
    }

    if (g_failures == 0) {
        std::printf("=== v22k: ALL TESTS PASSED (golden %08x) ===\n", golden);
        return 0;
    }
    std::fprintf(stderr, "=== v22k: %d FAILURES ===\n", g_failures);
    return 1;
}

#include "src/World/Terrain/TerrainSystem.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <vector>

static void Require(bool condition) {
    if (!condition)
        std::abort();
}

int main() {
    using ag3d::world::terrain::LandscapeWorldPartition;

    LandscapeWorldPartition partition;
    const auto& cells = partition.Cells();
    Require(cells.size() == 40u * 47u);
    Require(cells.front().minimum.x == -2500.0f);
    Require(cells.back().maximum.x == 2500.0f);
    Require(cells.front().minimum.z == -3000.0f);
    Require(cells.back().maximum.z == 3000.0f);
    Require(cells.front().maximum.x - cells.front().minimum.x == 68.0f);
    Require(cells[1].maximum.x - cells[1].minimum.x == 128.0f);
    Require(cells[39].maximum.x - cells[39].minimum.x == 68.0f);
    Require(cells.front().maximum.z - cells.front().minimum.z == 120.0f);
    Require(cells[23u * 40u].maximum.z - cells[23u * 40u].minimum.z == 128.0f);
    Require(cells.back().maximum.z - cells.back().minimum.z == 120.0f);

    Require(LandscapeWorldPartition::LodForDistance(0.0f) == 0);
    Require(LandscapeWorldPartition::LodForDistance(200.0f) == 1);
    Require(LandscapeWorldPartition::LodForDistance(400.0f) == 2);
    Require(LandscapeWorldPartition::LodForDistance(800.0f) == 3);
    Require(LandscapeWorldPartition::LodForDistance(1600.0f) == 4);

    std::array<ag3d::world::terrain::LandscapePlane, 6> frustum;
    for (auto& plane : frustum) {
        plane.normal = {1.0f, 0.0f, 0.0f};
        plane.distance = 10000.0f;
    }
    partition.Update({0.0f, 0.0f, 0.0f}, frustum, 10000.0f);
    Require(cells[23u * 40u + 20u].loaded);
    Require(cells[23u * 40u + 20u].visible);
    frustum[0].distance = -10000.0f;
    partition.Update({0.0f, 0.0f, 0.0f}, frustum, 10000.0f);
    Require(cells[23u * 40u + 20u].loaded);
    Require(!cells[23u * 40u + 20u].visible);
    frustum[0].distance = 10000.0f;

    std::vector<float> heights(
        static_cast<std::size_t>(LandscapeWorldPartition::SamplesPerCell) *
            LandscapeWorldPartition::SamplesPerCell,
        0.0f);
    const auto mesh = LandscapeWorldPartition::BuildCellLodMesh(
        cells.front(), 0, heights);
    Require(mesh.vertices.size() > heights.size());
    Require(!mesh.indices.empty());
    for (const std::uint32_t index : mesh.indices)
        Require(index < mesh.vertices.size());

    const auto farMesh = LandscapeWorldPartition::BuildCellLodMesh(
        cells.front(), 4, heights);
    Require(farMesh.vertices.size() < heights.size());
    Require(farMesh.vertices.size() < mesh.vertices.size());
    Require(!farMesh.indices.empty());
    for (const std::uint32_t index : farMesh.indices)
        Require(index < farMesh.vertices.size());

    const auto invalid = LandscapeWorldPartition::BuildCellLodMesh(
        cells.front(), 0, {});
    Require(invalid.vertices.empty());
    Require(invalid.indices.empty());
    return 0;
}

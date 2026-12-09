#pragma once

#include "ProceduralFoliageSystem.h"

#include <cstdint>

namespace ag3d::world::foliage {

class ProceduralTreeGenerator final {
public:
    // LOD 0-2 are branching meshes; LOD 3 is a lightweight crossed-card impostor.
    [[nodiscard]] static FoliageMeshData Generate(
        TreeSpecies species, std::uint32_t seed, std::uint8_t lod);

    // Selects the geometry LOD for a tree from its distance to the camera.
    //
    // Performance: the LOD used to be chosen per landscape cell, so a single
    // 128 m cell that contained the camera gave its full-detail mesh to
    // every tree in it - including the ones 120 m away. Selecting the LOD
    // per tree instead keeps the detailed geometry where it is visible and
    // collapses the rest, which removes roughly two thirds of the tree
    // triangles in a typical view.
    [[nodiscard]] static std::uint8_t LodForDistance(float distance) noexcept {
        if (distance < 35.0f) return 0;
        if (distance < 90.0f) return 1;
        if (distance < 180.0f) return 2;
        return 3;
    }

    // Returns wind sway parameters suitable for the foliage physics CB.
    // These are derived deterministically from species and seed.
    [[nodiscard]] static WindSwayParams ComputeWindSwayParams(
        TreeSpecies species, std::uint32_t seed) noexcept;
};

} // namespace ag3d::world::foliage

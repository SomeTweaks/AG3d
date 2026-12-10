#pragma once

#include "ReHumanMesh.h"
#include "ReHumanSkeleton.h"
#include "ReHumanTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ag3d::rehuman {

// A simulated guide strand. Cards are generated from these guides, so hair
// physics and rendering always agree on the silhouette.
struct ReHumanHairGuide {
    std::vector<Vector3> points;
    std::vector<float> widths;
    Vector4 color{0.08f, 0.06f, 0.045f, 1.0f};
    Vector3 rootNormal{0.0f, 1.0f, 0.0f};
    bool facial = false;
    float clumpId = 0.0f;  // For strand clumping
};

struct ReHumanGroomPart {
    std::string name;
    ReHumanMaterialSlot material = ReHumanMaterialSlot::Hair;
    std::vector<ReHumanVertex> vertices;
    std::vector<std::uint32_t> indices;
};

// Groom-based hair: guide strands, card ribbons, eyebrows, eyelashes and
// facial hair. Card counts scale with LOD so a full crowd can still hit 60fps.
struct ReHumanGroom {
    std::vector<ReHumanHairGuide> guides;
    std::vector<ReHumanGroomPart> parts;

    std::uint32_t guideCount = 0;
    std::uint32_t cardCount = 0;
    std::uint32_t strandCountEstimate = 0;

    void Clear() noexcept;
    void Generate(const ReHumanDescriptor& descriptor,
                  const ReHumanSkeleton& skeleton,
                  LodLevel lod = LodLevel::Hero);
    void AppendToMesh(ReHumanMesh& mesh, const ReHumanSkeleton& skeleton) const;
    [[nodiscard]] bool Validate(std::string* error = nullptr) const;
};

} // namespace ag3d::rehuman

#pragma once

#include "ReHumanSkeleton.h"
#include "ReHumanTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ag3d::rehuman {

enum class ReHumanMaterialSlot : std::uint8_t {
    Skin = 0,
    EyeSclera,
    EyeIris,
    Teeth,
    Tongue,
    Nails,
    Hair,
    Eyebrows,
    Eyelashes,
    TopGarment,
    BottomGarment,
    Shoes,
    Underwear,
    Accessory,
    Count,
};

// Extended vertex format for loaded OBJ meshes
struct ReHumanOBJVertex {
    Vector3 position{};
    Vector3 normal{0.0f, 1.0f, 0.0f};
    Vector2 uv{};
};

// OBJ mesh data container
struct ReHumanOBJMesh {
    std::vector<ReHumanOBJVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::string> materialGroups;
    float boundsYMin = 0.0f;  // Y position of feet after normalization
    float boundsHeight = 0.0f; // Total height after normalization
};

struct ReHumanVertex {
    Vector3 position{};
    Vector3 normal{0.0f, 1.0f, 0.0f};
    Vector2 uv{};
    Vector4 tangent{1.0f, 0.0f, 0.0f, 1.0f};
    Vector4 color{1.0f, 1.0f, 1.0f, 1.0f};
    std::uint32_t boneIndices[4] = {0u, 0u, 0u, 0u};
    float boneWeights[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

struct ReHumanSubmesh {
    std::string name;
    ReHumanMaterialSlot material = ReHumanMaterialSlot::Skin;
    std::uint32_t indexStart = 0;
    std::uint32_t indexCount = 0;
};

struct ReHumanMesh {
    std::vector<ReHumanVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<ReHumanSubmesh> submeshes;
    Aabb bounds{};

    void Clear() noexcept;
    [[nodiscard]] std::size_t TriangleCount() const noexcept { return indices.size() / 3; }
    [[nodiscard]] bool Validate(std::string* error = nullptr) const;
    [[nodiscard]] bool HasMaterial(ReHumanMaterialSlot slot) const noexcept;
};

struct ReHumanMeshDensity {
    int radialSegments = 24;
    int torsoRings = 12;
    int limbRings = 8;
    int headSegments = 32;
    int headRings = 20;
    int fingerSegments = 3;
    bool fingers = true;
    bool faceDetails = true;
    bool teeth = true;
    bool nails = true;
    bool anatomy = true;
    bool clothing = true;
};

[[nodiscard]] ReHumanMeshDensity GetMeshDensity(LodLevel level) noexcept;

// ---------------------------------------------------------------------------
// Base Template OBJ Loading
// ---------------------------------------------------------------------------

// Parse a triangulated OBJ file with v, vt, vn, and f (v/vt/vn) indices
[[nodiscard]] bool LoadOBJTemplate(const std::string& filepath, ReHumanOBJMesh& outMesh);

// Normalize OBJ mesh so feet are at Y=0 and height matches descriptor
void NormalizeOBJMesh(ReHumanOBJMesh& mesh, float targetHeight = 1.78f);

// Convert OBJ mesh to skinned ReHumanMesh with bone weights
void ConvertOBJToSkinnedMesh(const ReHumanOBJMesh& objMesh,
                             const ReHumanSkeleton& skeleton,
                             ReHumanMesh& outSkinned);

// Generate LOD 1 and LOD 2 using meshoptimizer
void GenerateLODs(const ReHumanMesh& source, ReHumanMesh& outLod1, ReHumanMesh& outLod2);

// Apply seed-based vertex morphing for height, shoulders, waist, muscle bulk, jawline
void ApplySeedMorphing(ReHumanOBJMesh& mesh,
                       const ReHumanDescriptor& descriptor,
                       uint32_t seed);

// Hide covered anatomy for fitted clothing shells
void HideCoveredAnatomy(ReHumanOBJMesh& mesh,
                        const ReHumanDescriptor& descriptor);

// Deterministic procedural body/clothing mesh. The generated topology is not
// intended to replace a sculpted hero asset, but it is a complete, skinned,
// engine-ready humanoid with every material slot the ReHuman shaders expect.
class ReHumanMeshGenerator final {
public:
    [[nodiscard]] ReHumanMesh Generate(const ReHumanDescriptor& descriptor,
                                       const ReHumanSkeleton& skeleton,
                                       LodLevel lod = LodLevel::Hero) const;

    // New: Generate from base template OBJ file
    [[nodiscard]] ReHumanMesh GenerateFromBaseTemplate(const ReHumanDescriptor& descriptor,
                                                       const ReHumanSkeleton& skeleton,
                                                       Sex sex,
                                                       LodLevel lod = LodLevel::Hero) const;

    // Same as above but with an explicit directory containing
    // base_male.obj / base_female.obj. Falls back to procedural generation.
    [[nodiscard]] ReHumanMesh GenerateFromBaseTemplate(const ReHumanDescriptor& descriptor,
                                                       const ReHumanSkeleton& skeleton,
                                                       Sex sex,
                                                       const std::string& templateDirectory,
                                                       LodLevel lod = LodLevel::Hero) const;
};

} // namespace ag3d::rehuman

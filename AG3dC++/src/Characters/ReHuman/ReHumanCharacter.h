#pragma once

#include "ReHumanAnimator.h"
#include "ReHumanGroom.h"
#include "ReHumanLod.h"
#include "ReHumanMaterials.h"
#include "ReHumanMesh.h"
#include "ReHumanPhysics.h"
#include "ReHumanSkeleton.h"
#include "ReHumanTypes.h"

#include <cstdint>
#include <string>
#include <utility>

namespace ag3d::rehuman {

// Aggregated, serialisable character. This is the object the editor, game code
// and tests use: it owns the descriptor, rig, mesh, groom, materials, animator
// and secondary motion, and keeps them consistent after a rebuild.
class ReHumanCharacter final {
public:
    ReHumanCharacter() = default;
    ~ReHumanCharacter() = default;

    ReHumanCharacter(const ReHumanCharacter&) = delete;
    ReHumanCharacter& operator=(const ReHumanCharacter&) = delete;
    ReHumanCharacter(ReHumanCharacter&& other) noexcept;
    ReHumanCharacter& operator=(ReHumanCharacter&& other) noexcept;

    [[nodiscard]] bool Build(const ReHumanDescriptor& descriptor,
                             LodLevel lod = LodLevel::Hero);
    [[nodiscard]] bool BuildPreset(const std::string& preset,
                                   std::uint32_t seed,
                                   LodLevel lod = LodLevel::Hero);
    void Clear() noexcept;

    // When enabled, the character mesh is built from the sculpted OBJ base
    // templates in assets/Models/ReHumanBase/ instead of the procedural
    // generator. Falls back to procedural generation if the template is
    // missing or fails to load.
    void SetUseBaseTemplate(bool enabled) noexcept { m_useBaseTemplate = enabled; }
    [[nodiscard]] bool UsesBaseTemplate() const noexcept { return m_useBaseTemplate; }

    // Overrides the directory searched for base_male.obj / base_female.obj.
    void SetBaseTemplatePath(std::string path) { m_baseTemplatePath = std::move(path); }
    [[nodiscard]] const std::string& BaseTemplatePath() const noexcept { return m_baseTemplatePath; }

    [[nodiscard]] bool IsBuilt() const noexcept { return m_built; }

    [[nodiscard]] const ReHumanDescriptor& Descriptor() const noexcept { return m_descriptor; }
    [[nodiscard]] const ReHumanSkeleton& Skeleton() const noexcept { return m_skeleton; }
    [[nodiscard]] const ReHumanMesh& Mesh() const noexcept { return m_mesh; }
    [[nodiscard]] const ReHumanGroom& Groom() const noexcept { return m_groom; }
    [[nodiscard]] const ReHumanMaterialSet& Materials() const noexcept { return m_materials; }
    [[nodiscard]] ReHumanAnimator& Animator() noexcept { return m_animator; }
    [[nodiscard]] const ReHumanAnimator& Animator() const noexcept { return m_animator; }
    [[nodiscard]] ReHumanHairDynamics& HairDynamics() noexcept { return m_hair; }
    [[nodiscard]] LodLevel Lod() const noexcept { return m_lod; }

    [[nodiscard]] ReHumanPose Update(float deltaSeconds, const ReHumanAnimInput& input);

    [[nodiscard]] bool Save(const std::string& path) const;
    [[nodiscard]] bool Load(const std::string& path);
    [[nodiscard]] bool ExportObj(const std::string& path) const;

    struct Stats {
        std::size_t vertices = 0;
        std::size_t triangles = 0;
        std::size_t bones = 0;
        std::size_t guides = 0;
        std::size_t cards = 0;
        std::size_t submeshes = 0;
        float estimatedMilliseconds = 0.0f;
        LodLevel lod = LodLevel::Hero;
        bool valid = false;
    };
    [[nodiscard]] Stats GetStats() const;

private:
    void RebindAnimator() noexcept;

    ReHumanDescriptor m_descriptor;
    ReHumanSkeleton m_skeleton;
    ReHumanMesh m_mesh;
    ReHumanGroom m_groom;
    ReHumanMaterialSet m_materials;
    ReHumanAnimator m_animator;
    ReHumanHairDynamics m_hair;
    ReHumanSecondaryMotion m_chestMotion;
    ReHumanSecondaryMotion m_hipMotion;
    LodLevel m_lod = LodLevel::Hero;
    bool m_built = false;
    bool m_useBaseTemplate = true;
    std::string m_baseTemplatePath = "F:/AG3D/assets/ReHuman Base";
};

} // namespace ag3d::rehuman

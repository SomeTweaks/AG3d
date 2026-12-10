#include "ReHumanCharacter.h"

#include "ReHumanSerializer.h"

#include <algorithm>
#include <utility>

namespace ag3d::rehuman {

ReHumanCharacter::ReHumanCharacter(ReHumanCharacter&& other) noexcept
    : m_descriptor(std::move(other.m_descriptor)),
      m_skeleton(std::move(other.m_skeleton)),
      m_mesh(std::move(other.m_mesh)),
      m_groom(std::move(other.m_groom)),
      m_materials(std::move(other.m_materials)),
      m_animator(std::move(other.m_animator)),
      m_hair(std::move(other.m_hair)),
      m_chestMotion(other.m_chestMotion),
      m_hipMotion(other.m_hipMotion),
      m_lod(other.m_lod),
      m_built(other.m_built) {
    RebindAnimator();
    other.m_built = false;
}

ReHumanCharacter& ReHumanCharacter::operator=(ReHumanCharacter&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    m_descriptor = std::move(other.m_descriptor);
    m_skeleton = std::move(other.m_skeleton);
    m_mesh = std::move(other.m_mesh);
    m_groom = std::move(other.m_groom);
    m_materials = std::move(other.m_materials);
    m_animator = std::move(other.m_animator);
    m_hair = std::move(other.m_hair);
    m_chestMotion = other.m_chestMotion;
    m_hipMotion = other.m_hipMotion;
    m_lod = other.m_lod;
    m_built = other.m_built;
    other.m_built = false;
    RebindAnimator();
    return *this;
}

void ReHumanCharacter::RebindAnimator() noexcept {
    m_animator.SetSkeleton(m_built ? &m_skeleton : nullptr);
}

void ReHumanCharacter::Clear() noexcept {
    m_descriptor = {};
    m_skeleton.Clear();
    m_mesh.Clear();
    m_groom.Clear();
    m_materials = {};
    m_animator = ReHumanAnimator();
    m_hair.Clear();
    m_chestMotion = ReHumanSecondaryMotion();
    m_hipMotion = ReHumanSecondaryMotion();
    m_lod = LodLevel::Hero;
    m_built = false;
}

bool ReHumanCharacter::Build(const ReHumanDescriptor& descriptor, LodLevel lod) {
    m_descriptor = descriptor;
    Sanitize(m_descriptor);
    m_lod = lod;

    m_skeleton.Build(m_descriptor);
    if (!m_skeleton.IsBuilt()) {
        m_built = false;
        return false;
    }

    ReHumanMeshGenerator generator;
    if (m_useBaseTemplate) {
        m_mesh = generator.GenerateFromBaseTemplate(m_descriptor, m_skeleton,
                                                    m_descriptor.sex,
                                                    m_baseTemplatePath, lod);
        if (!m_mesh.Validate()) {
            // The template path may be wrong for the current working directory;
            // fall back to the procedural mesh so the character still builds.
            m_mesh = generator.Generate(m_descriptor, m_skeleton, lod);
        }
    } else {
        m_mesh = generator.Generate(m_descriptor, m_skeleton, lod);
    }
    if (!m_mesh.Validate()) {
        m_built = false;
        return false;
    }

    m_groom.Generate(m_descriptor, m_skeleton, lod);
    if (!m_groom.Validate()) {
        m_built = false;
        return false;
    }
    m_groom.AppendToMesh(m_mesh, m_skeleton);

    m_materials = BuildMaterials(m_descriptor);
    m_animator = ReHumanAnimator(&m_skeleton);
    m_animator.SetSeed(m_descriptor.seed);
    m_animator.Reset();
    m_hair.Initialize(m_groom, m_skeleton);
    m_chestMotion.Reset({0.0f, 0.0f, 0.0f});
    m_hipMotion.Reset({0.0f, 0.0f, 0.0f});
    m_built = true;
    return true;
}

bool ReHumanCharacter::BuildPreset(const std::string& preset,
                                   std::uint32_t seed,
                                   LodLevel lod) {
    return Build(MakePreset(preset, seed), lod);
}

ReHumanPose ReHumanCharacter::Update(float deltaSeconds,
                                     const ReHumanAnimInput& input) {
    if (!m_built) {
        return {};
    }
    const ReHumanPose pose = m_animator.Step(deltaSeconds, input);
    const Vector3 headVelocity{
        input.turnRate * 0.20f,
        input.verticalSpeed,
        input.speed,
    };
    if (GetLodTier(m_lod).simulateHair) {
        m_hair.Step(deltaSeconds, headVelocity, input.wind);
    }
    m_chestMotion.Step(deltaSeconds, headVelocity * 0.4f, input.wind, 22.0f, 7.0f);
    m_hipMotion.Step(deltaSeconds, headVelocity * 0.25f, input.wind, 16.0f, 6.0f);
    return pose;
}

bool ReHumanCharacter::Save(const std::string& path) const {
    return m_built && SaveDescriptor(path, m_descriptor);
}

bool ReHumanCharacter::Load(const std::string& path) {
    ReHumanDescriptor descriptor;
    if (!LoadDescriptor(path, descriptor)) {
        return false;
    }
    return Build(descriptor, m_lod);
}

bool ReHumanCharacter::ExportObj(const std::string& path) const {
    return m_built && rehuman::ExportObj(path, m_mesh, m_skeleton, m_descriptor);
}

ReHumanCharacter::Stats ReHumanCharacter::GetStats() const {
    Stats stats;
    stats.vertices = m_mesh.vertices.size();
    stats.triangles = m_mesh.TriangleCount();
    stats.bones = m_skeleton.BoneCount();
    stats.guides = m_groom.guideCount;
    stats.cards = m_groom.cardCount;
    stats.submeshes = m_mesh.submeshes.size();
    stats.estimatedMilliseconds = GetLodTier(m_lod).estimatedMilliseconds;
    stats.lod = m_lod;
    stats.valid = m_built;
    return stats;
}

} // namespace ag3d::rehuman

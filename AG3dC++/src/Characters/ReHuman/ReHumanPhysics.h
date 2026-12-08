#pragma once

#include "ReHumanGroom.h"
#include "ReHumanSkeleton.h"
#include "ReHumanTypes.h"

#include <vector>

namespace ag3d::rehuman {

// Simple deterministic spring used for chest/hip weight, hair sway and cloth
// flutter. It is intentionally tiny so it can run for every character.
class ReHumanSecondaryMotion final {
public:
    void Reset(const Vector3& restOffset = {}) noexcept;
    void Step(float deltaSeconds,
              const Vector3& anchorVelocity,
              const Vector3& wind,
              float stiffness = 18.0f,
              float damping = 6.0f) noexcept;
    [[nodiscard]] Vector3 Offset() const noexcept { return m_offset; }
    [[nodiscard]] Vector3 Velocity() const noexcept { return m_velocity; }

private:
    Vector3 m_offset{};
    Vector3 m_velocity{};
    Vector3 m_rest{};
};

// Verlet guide-strand dynamics with sphere collision and distance constraints.
// Runs on the groom's guide strands (not every card), which keeps it affordable
// at gameplay LOD while still giving believable hair motion.
class ReHumanHairDynamics final {
public:
    struct SphereCollider {
        Vector3 center{};
        float radius = 0.1f;
    };

    void Initialize(const ReHumanGroom& groom, const ReHumanSkeleton& skeleton);
    void Step(float deltaSeconds,
              const Vector3& headVelocity,
              const Vector3& wind,
              const std::vector<SphereCollider>& colliders = {});
    void Clear() noexcept;

    [[nodiscard]] bool IsInitialized() const noexcept { return !m_guides.empty(); }
    [[nodiscard]] std::size_t GuideCount() const noexcept { return m_guides.size(); }
    [[nodiscard]] const std::vector<std::vector<Vector3>>& Points() const noexcept {
        return m_points;
    }

private:
    struct GuideState {
        std::vector<Vector3> rest;
        std::vector<float> restLengths;
    };
    std::vector<GuideState> m_guides;
    std::vector<std::vector<Vector3>> m_points;
    std::vector<std::vector<Vector3>> m_previous;
};

} // namespace ag3d::rehuman

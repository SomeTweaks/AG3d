#include "ReHumanPhysics.h"

#include <algorithm>
#include <cmath>

namespace ag3d::rehuman {

void ReHumanSecondaryMotion::Reset(const Vector3& restOffset) noexcept {
    m_rest = restOffset;
    m_offset = restOffset;
    m_velocity = {};
}

void ReHumanSecondaryMotion::Step(float deltaSeconds,
                                  const Vector3& anchorVelocity,
                                  const Vector3& wind,
                                  float stiffness,
                                  float damping) noexcept {
    const float dt = std::clamp(deltaSeconds, 0.0f, 0.05f);
    if (dt <= 0.0f) {
        return;
    }
    const Vector3 acceleration =
        (m_rest - m_offset) * std::max(stiffness, 0.0f)
        - m_velocity * std::max(damping, 0.0f)
        - anchorVelocity * 0.6f
        + wind * 0.8f;
    m_velocity += acceleration * dt;
    m_offset += m_velocity * dt;
    const float limit = 0.35f;
    m_offset.x = std::clamp(m_offset.x, -limit, limit);
    m_offset.y = std::clamp(m_offset.y, -limit, limit);
    m_offset.z = std::clamp(m_offset.z, -limit, limit);
    if (!IsFinite(m_offset)) {
        Reset(m_rest);
    }
}

void ReHumanHairDynamics::Clear() noexcept {
    m_guides.clear();
    m_points.clear();
    m_previous.clear();
}

void ReHumanHairDynamics::Initialize(const ReHumanGroom& groom,
                                     const ReHumanSkeleton& skeleton) {
    (void)skeleton;
    Clear();
    m_guides.reserve(groom.guides.size());
    m_points.reserve(groom.guides.size());
    m_previous.reserve(groom.guides.size());
    for (const ReHumanHairGuide& guide : groom.guides) {
        if (guide.points.size() < 2) {
            continue;
        }
        GuideState state;
        state.rest = guide.points;
        state.restLengths.reserve(guide.points.size());
        state.restLengths.push_back(0.0f);
        for (std::size_t index = 1; index < guide.points.size(); ++index) {
            state.restLengths.push_back(std::max(
                Distance(guide.points[index - 1], guide.points[index]), 0.001f));
        }
        m_guides.push_back(std::move(state));
        m_points.push_back(guide.points);
        m_previous.push_back(guide.points);
    }
}

void ReHumanHairDynamics::Step(float deltaSeconds,
                               const Vector3& headVelocity,
                               const Vector3& wind,
                               const std::vector<SphereCollider>& colliders) {
    const float dt = std::clamp(deltaSeconds, 0.0f, 0.033f);
    if (dt <= 0.0f || m_guides.empty()) {
        return;
    }
    const Vector3 gravity{0.0f, -9.81f, 0.0f};
    const Vector3 acceleration = gravity * 0.35f + wind * 0.65f - headVelocity * 0.25f;
    const float damping = 0.92f;
    const float stiffness = 7.5f;

    for (std::size_t guideIndex = 0; guideIndex < m_guides.size(); ++guideIndex) {
        const GuideState& guide = m_guides[guideIndex];
        std::vector<Vector3>& current = m_points[guideIndex];
        std::vector<Vector3>& previous = m_previous[guideIndex];
        if (current.size() < 2) {
            continue;
        }
        current.front() = guide.rest.front();
        previous.front() = guide.rest.front();

        for (std::size_t index = 1; index < current.size(); ++index) {
            const Vector3 velocity = (current[index] - previous[index]) * damping;
            Vector3 next = current[index] + velocity + acceleration * (dt * dt);
            next += (guide.rest[index] - current[index]) * (stiffness * dt * dt);
            if (!IsFinite(next)) {
                next = guide.rest[index];
            }
            previous[index] = current[index];
            current[index] = next;
        }

        // Sphere collision.
        for (std::size_t index = 1; index < current.size(); ++index) {
            for (const SphereCollider& collider : colliders) {
                const Vector3 offset = current[index] - collider.center;
                const float distance = Length(offset);
                if (distance < collider.radius && distance > kEpsilon) {
                    current[index] = collider.center
                        + offset * (collider.radius / distance);
                }
            }
        }

        // Distance constraints, two iterations.
        for (int iteration = 0; iteration < 2; ++iteration) {
            for (std::size_t index = 1; index < current.size(); ++index) {
                const Vector3 delta = current[index] - current[index - 1];
                const float length = Length(delta);
                if (length <= kEpsilon) {
                    continue;
                }
                const float restLength = guide.restLengths[index];
                const float difference = (length - restLength) / length;
                if (index == 1) {
                    current[index] -= delta * difference;
                } else {
                    current[index - 1] += delta * (difference * 0.5f);
                    current[index] -= delta * (difference * 0.5f);
                }
            }
            current.front() = guide.rest.front();
        }
    }
}

} // namespace ag3d::rehuman

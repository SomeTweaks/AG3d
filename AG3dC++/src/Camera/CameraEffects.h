#pragma once

#include "CameraMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::camera {

// ---------------------------------------------------------------------------
// Plain tuning data exposed to editor/ImGui panels. No UI code lives here.
// ---------------------------------------------------------------------------

struct CameraShakeTuning {
    float traumaDecayPerSecond = 0.9f;
    float frequency = 12.0f;
    float positionAmplitude = 0.22f;
    float yawAmplitudeDegrees = 1.6f;
    float pitchAmplitudeDegrees = 1.1f;
    float rollAmplitudeDegrees = 2.2f;
    float explosionTrauma = 0.65f;
    float impactTrauma = 0.28f;
    std::uint32_t noiseSeed = 0x51ED270Bu;
};

struct CameraCollisionTuning {
    float probePadding = 0.35f;
    float minimumDistance = 0.6f;
    float pullInRate = 22.0f;
    float recoverRate = 4.0f;
    bool enabled = true;
};

struct CameraEffectsTuning {
    CameraShakeTuning shake;
    CameraCollisionTuning collision;
};

// Result of a camera collision raycast. Distances are world units from the
// ray origin (normally the look-at pivot).
struct CameraRayHit {
    bool hit = false;
    float distance = 0.0f;
    Vector3 point{};
    Vector3 normal{0.0f, 0.0f, 1.0f};
};

// Geometry source used by the collision pull-in. Implementations are supplied
// by the host (physics/renderer) so camera logic stays dependency free.
class ICameraCollisionProvider {
public:
    virtual ~ICameraCollisionProvider() = default;

    [[nodiscard]] virtual CameraRayHit Raycast(
        const Vector3& origin,
        const Vector3& direction,
        float maxDistance) const = 0;
};

struct CameraAabb {
    Vector3 minimum{};
    Vector3 maximum{};
};

struct CameraSphere {
    Vector3 center{};
    float radius = 0.0f;
};

// Dependency-free collision provider with axis-aligned boxes and spheres. This
// doubles as the default provider for tests and simple scenes without physics.
class AabbCollisionProvider final : public ICameraCollisionProvider {
public:
    void Clear() noexcept;

    void AddBox(const Vector3& center, const Vector3& halfExtents);
    void AddBoxMinMax(const Vector3& minimum, const Vector3& maximum);
    void AddSphere(const Vector3& center, float radius);

    [[nodiscard]] const std::vector<CameraAabb>& Boxes() const noexcept { return m_boxes; }
    [[nodiscard]] const std::vector<CameraSphere>& Spheres() const noexcept { return m_spheres; }

    [[nodiscard]] CameraRayHit Raycast(
        const Vector3& origin,
        const Vector3& direction,
        float maxDistance) const override;

private:
    std::vector<CameraAabb> m_boxes;
    std::vector<CameraSphere> m_spheres;
};

// Camera transform shared by the gameplay camera and effects. Kept intentionally
// POD-like so it can be copied into renderer snapshots without allocations.
struct CameraTransform {
    Vector3 position{0.0f, 0.0f, -5.0f};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    Vector3 right{1.0f, 0.0f, 0.0f};
    Vector3 up{0.0f, 1.0f, 0.0f};
    Vector3 pivot{};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
    float fovDegrees = 60.0f;
    float nearClip = 0.1f;
    float farClip = 1000.0f;
};

// Wall pull-in and trauma-based shake. Collision is resolved before shake so the
// camera never rests inside geometry while idle.
class CameraEffects final {
public:
    explicit CameraEffects(CameraEffectsTuning tuning = {});

    void Reset();
    void SetSeed(std::uint32_t seed) noexcept;

    [[nodiscard]] CameraEffectsTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const CameraEffectsTuning& Tuning() const noexcept { return m_tuning; }

    [[nodiscard]] float Trauma() const noexcept { return m_trauma; }
    void SetTrauma(float trauma) noexcept;
    void AddTrauma(float amount) noexcept;
    void AddExplosion(float scale = 1.0f) noexcept;
    void AddImpact(float scale = 1.0f) noexcept;

    // Applies collision pull-in then shake to a clean base transform and returns
    // the adjusted transform. Passing the same base each frame never accumulates
    // shake offsets.
    [[nodiscard]] CameraTransform Apply(
        float deltaSeconds,
        const CameraTransform& base,
        const ICameraCollisionProvider* provider);

    [[nodiscard]] CameraTransform ApplyShake(
        const CameraTransform& base) const noexcept;

    [[nodiscard]] CameraTransform ResolveCollision(
        float deltaSeconds,
        const CameraTransform& base,
        const ICameraCollisionProvider* provider) noexcept;

    void ResetCollision() noexcept;

private:
    [[nodiscard]] float EvaluateShake(
        float timeOffset,
        float channelOffset) const noexcept;

    CameraEffectsTuning m_tuning;
    std::uint32_t m_seed = 0x51ED270Bu;
    PerlinNoise m_noise;
    float m_trauma = 0.0f;
    float m_elapsed = 0.0f;
    float m_collisionDistance = 0.0f;
    bool m_hasCollisionSample = false;
};

} // namespace ag3d::camera

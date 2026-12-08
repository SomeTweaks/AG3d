#include "CameraEffects.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ag3d::camera {

namespace {

[[nodiscard]] float SafeNonNegative(float value) noexcept {
    return std::max(0.0f, value);
}

[[nodiscard]] bool NearlyZero(float value) noexcept {
    return std::abs(value) <= kEpsilon;
}

} // namespace

void AabbCollisionProvider::Clear() noexcept {
    m_boxes.clear();
    m_spheres.clear();
}

void AabbCollisionProvider::AddBox(const Vector3& center, const Vector3& halfExtents) {
    const Vector3 extents{
        std::abs(halfExtents.x),
        std::abs(halfExtents.y),
        std::abs(halfExtents.z),
    };
    m_boxes.push_back({center - extents, center + extents});
}

void AabbCollisionProvider::AddBoxMinMax(const Vector3& minimum, const Vector3& maximum) {
    CameraAabb box;
    box.minimum = {
        std::min(minimum.x, maximum.x),
        std::min(minimum.y, maximum.y),
        std::min(minimum.z, maximum.z),
    };
    box.maximum = {
        std::max(minimum.x, maximum.x),
        std::max(minimum.y, maximum.y),
        std::max(minimum.z, maximum.z),
    };
    m_boxes.push_back(box);
}

void AabbCollisionProvider::AddSphere(const Vector3& center, float radius) {
    m_spheres.push_back({center, std::max(0.0f, radius)});
}

CameraRayHit AabbCollisionProvider::Raycast(
    const Vector3& origin,
    const Vector3& direction,
    float maxDistance) const {
    CameraRayHit best;
    if (maxDistance <= 0.0f) {
        return best;
    }

    const Vector3 dir = Normalize(direction, {0.0f, 0.0f, 1.0f});
    best.distance = maxDistance;

    for (const CameraAabb& box : m_boxes) {
        float nearDistance = 0.0f;
        float farDistance = maxDistance;
        Vector3 normal = -dir;
        bool intersects = true;

        const float originAxis[3] = {origin.x, origin.y, origin.z};
        const float directionAxis[3] = {dir.x, dir.y, dir.z};
        const float minimumAxis[3] = {box.minimum.x, box.minimum.y, box.minimum.z};
        const float maximumAxis[3] = {box.maximum.x, box.maximum.y, box.maximum.z};

        for (int axis = 0; axis < 3 && intersects; ++axis) {
            if (NearlyZero(directionAxis[axis])) {
                if (originAxis[axis] < minimumAxis[axis]
                    || originAxis[axis] > maximumAxis[axis]) {
                    intersects = false;
                }
                continue;
            }

            float t1 = (minimumAxis[axis] - originAxis[axis]) / directionAxis[axis];
            float t2 = (maximumAxis[axis] - originAxis[axis]) / directionAxis[axis];
            float axisSign = -1.0f;
            if (t1 > t2) {
                std::swap(t1, t2);
                axisSign = 1.0f;
            }

            if (t1 > nearDistance) {
                nearDistance = t1;
                normal = {0.0f, 0.0f, 0.0f};
                if (axis == 0) {
                    normal.x = axisSign;
                } else if (axis == 1) {
                    normal.y = axisSign;
                } else {
                    normal.z = axisSign;
                }
            }
            farDistance = std::min(farDistance, t2);

            if (nearDistance > farDistance) {
                intersects = false;
            }
        }

        if (!intersects || nearDistance > maxDistance || nearDistance >= best.distance) {
            continue;
        }

        best.hit = true;
        best.distance = std::max(0.0f, nearDistance);
        best.point = origin + dir * best.distance;
        best.normal = NearlyZero(nearDistance)
            ? Normalize(-dir, {0.0f, 0.0f, 1.0f})
            : Normalize(normal, {0.0f, 0.0f, 1.0f});
    }

    for (const CameraSphere& sphere : m_spheres) {
        const Vector3 toOrigin = origin - sphere.center;
        const float b = 2.0f * Dot(toOrigin, dir);
        const float c = Dot(toOrigin, toOrigin) - sphere.radius * sphere.radius;
        const float discriminant = b * b - 4.0f * c;
        if (discriminant < 0.0f) {
            continue;
        }

        const float root = std::sqrt(discriminant);
        float distance = (-b - root) * 0.5f;
        if (distance < 0.0f) {
            distance = (-b + root) * 0.5f;
        }
        if (distance < 0.0f || distance > maxDistance || distance >= best.distance) {
            continue;
        }

        best.hit = true;
        best.distance = distance;
        best.point = origin + dir * distance;
        best.normal = Normalize(best.point - sphere.center, -dir);
    }

    return best;
}

CameraEffects::CameraEffects(CameraEffectsTuning tuning)
    : m_tuning(tuning),
      m_seed(tuning.shake.noiseSeed),
      m_noise(m_seed) {}

void CameraEffects::Reset() {
    m_trauma = 0.0f;
    m_elapsed = 0.0f;
    m_noise = PerlinNoise(m_seed);
    ResetCollision();
}

void CameraEffects::SetSeed(std::uint32_t seed) noexcept {
    m_seed = seed == 0u ? 0x51ED270Bu : seed;
    m_noise = PerlinNoise(m_seed);
}

void CameraEffects::SetTrauma(float trauma) noexcept {
    m_trauma = Saturate(trauma);
}

void CameraEffects::AddTrauma(float amount) noexcept {
    SetTrauma(m_trauma + amount);
}

void CameraEffects::AddExplosion(float scale) noexcept {
    AddTrauma(SafeNonNegative(m_tuning.shake.explosionTrauma) * std::max(0.0f, scale));
}

void CameraEffects::AddImpact(float scale) noexcept {
    AddTrauma(SafeNonNegative(m_tuning.shake.impactTrauma) * std::max(0.0f, scale));
}

void CameraEffects::ResetCollision() noexcept {
    m_collisionDistance = 0.0f;
    m_hasCollisionSample = false;
}

float CameraEffects::EvaluateShake(float timeOffset, float channelOffset) const noexcept {
    return m_noise.Noise(timeOffset, channelOffset, channelOffset * 0.37f + 1.0f);
}

CameraTransform CameraEffects::ResolveCollision(
    float deltaSeconds,
    const CameraTransform& base,
    const ICameraCollisionProvider* provider) noexcept {
    CameraTransform result = base;
    const CameraCollisionTuning& collision = m_tuning.collision;
    if (!collision.enabled) {
        ResetCollision();
        return result;
    }

    const Vector3 toCamera = base.position - base.pivot;
    const float distance = Length(toCamera);
    if (distance <= kEpsilon) {
        return result;
    }

    const Vector3 direction = toCamera / distance;
    const float padding = SafeNonNegative(collision.probePadding);
    const float minimumDistance = std::min(
        SafeNonNegative(collision.minimumDistance),
        distance);

    float desiredDistance = distance;
    bool blocked = false;

    if (provider != nullptr) {
        const CameraRayHit hit = provider->Raycast(
            base.pivot,
            direction,
            distance + padding);
        if (hit.hit && hit.distance < distance) {
            blocked = true;
            desiredDistance = std::clamp(
                hit.distance - padding,
                0.0f,
                distance);
            desiredDistance = std::max(desiredDistance, minimumDistance);
        }
    }

    const float delta = std::max(0.0f, deltaSeconds);

    if (!blocked) {
        if (!m_hasCollisionSample) {
            return result;
        }

        const float rate = SafeNonNegative(collision.recoverRate);
        const float alpha = 1.0f - std::exp(-rate * delta);
        m_collisionDistance += (distance - m_collisionDistance) * alpha;

        if (distance - m_collisionDistance <= 0.01f) {
            ResetCollision();
            return result;
        }
    } else {
        if (!m_hasCollisionSample) {
            m_collisionDistance = distance;
            m_hasCollisionSample = true;
        }

        const float rate = desiredDistance < m_collisionDistance
            ? SafeNonNegative(collision.pullInRate)
            : SafeNonNegative(collision.recoverRate);
        const float alpha = 1.0f - std::exp(-rate * delta);
        m_collisionDistance += (desiredDistance - m_collisionDistance) * alpha;
        m_collisionDistance = std::clamp(
            m_collisionDistance,
            minimumDistance,
            distance);
    }

    result.position = base.pivot + direction * m_collisionDistance;
    return result;
}

CameraTransform CameraEffects::ApplyShake(const CameraTransform& base) const noexcept {
    const float traumaSquared = m_trauma * m_trauma;
    if (traumaSquared <= 1.0e-6f) {
        return base;
    }

    const CameraShakeTuning& shake = m_tuning.shake;
    const float frequency = std::max(0.0f, shake.frequency);
    const float time = m_elapsed * frequency;

    const float noiseX = EvaluateShake(time, 0.0f);
    const float noiseY = EvaluateShake(time, 17.31f);
    const float noiseZ = EvaluateShake(time, 43.77f);

    CameraTransform result = base;

    const float positionAmplitude = SafeNonNegative(shake.positionAmplitude) * traumaSquared;
    result.position += base.right * (noiseX * positionAmplitude)
        + base.up * (noiseY * positionAmplitude * 0.6f)
        + base.forward * (noiseZ * positionAmplitude * 0.35f);

    const float yawAngle = DegreesToRadians(
        SafeNonNegative(shake.yawAmplitudeDegrees) * traumaSquared) * noiseX;
    const float pitchAngle = DegreesToRadians(
        SafeNonNegative(shake.pitchAmplitudeDegrees) * traumaSquared) * noiseY;
    const float rollAngle = DegreesToRadians(
        SafeNonNegative(shake.rollAmplitudeDegrees) * traumaSquared) * noiseZ;

    const Vector3 worldUp{0.0f, 1.0f, 0.0f};
    result.forward = RotateAroundAxis(base.forward, worldUp, yawAngle);
    result.right = Normalize(Cross(worldUp, result.forward), base.right);
    result.up = Normalize(Cross(result.forward, result.right), base.up);

    result.forward = RotateAroundAxis(result.forward, result.right, pitchAngle);
    result.right = Normalize(Cross(worldUp, result.forward), result.right);
    result.up = Normalize(Cross(result.forward, result.right), base.up);

    result.up = RotateAroundAxis(result.up, result.forward, rollAngle);
    result.right = Normalize(Cross(result.up, result.forward), base.right);
    result.forward = Normalize(result.forward, base.forward);

    result.yaw = YawFromDirectionXZ(result.forward);
    result.pitch = PitchFromDirection(result.forward);
    result.roll = base.roll + rollAngle;
    return result;
}

CameraTransform CameraEffects::Apply(
    float deltaSeconds,
    const CameraTransform& base,
    const ICameraCollisionProvider* provider) {
    const float delta = std::max(0.0f, deltaSeconds);
    m_elapsed += delta;

    const float decay = SafeNonNegative(m_tuning.shake.traumaDecayPerSecond);
    m_trauma = std::max(0.0f, m_trauma - decay * delta);

    const CameraTransform resolved = ResolveCollision(delta, base, provider);
    return ApplyShake(resolved);
}

} // namespace ag3d::camera

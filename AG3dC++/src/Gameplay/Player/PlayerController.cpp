#include "PlayerController.h"

#include <algorithm>
#include <cmath>

namespace ag3d::player {
namespace {

[[nodiscard]] float SegmentAabbDistanceSquared(
    const Vector3& a,
    const Vector3& b,
    const Aabb& bounds) noexcept {
    Vector3 pointOnSegment = (a + b) * 0.5f;
    for (int iteration = 0; iteration < 8; ++iteration) {
        const Vector3 pointOnBox = bounds.ClosestPoint(pointOnSegment);
        pointOnSegment = ClosestPointOnSegment(pointOnBox, a, b);
    }
    return DistanceSquared(pointOnSegment, bounds.ClosestPoint(pointOnSegment));
}

[[nodiscard]] float SlopeAngleDegrees(const Vector3& normal) noexcept {
    return RadiansToDegrees(std::acos(std::clamp(normal.y, -1.0f, 1.0f)));
}

} // namespace

void PlayerCollisionWorld::Clear() {
    m_solids.clear();
    m_planes.clear();
}

void PlayerCollisionWorld::AddSolid(const Aabb& bounds) {
    m_solids.push_back(NormalizeAabb(bounds));
}

void PlayerCollisionWorld::AddPlane(const PlaneCollider& collider) {
    PlaneCollider copy = collider;
    copy.plane.Normalize();
    m_planes.push_back(copy);
}

RayHit PlayerCollisionWorld::Raycast(const Ray& ray, float maxDistance) const {
    RayHit nearest;
    const Vector3 direction = Normalize(ray.direction, {0.0f, -1.0f, 0.0f});
    const Ray normalizedRay{ray.origin, direction};

    for (const Aabb& solid : m_solids) {
        RayHit hit = IntersectRayAabb(normalizedRay, solid, maxDistance, true);
        if (hit.hit && hit.distance < nearest.distance) {
            nearest = hit;
        }
    }

    for (const PlaneCollider& collider : m_planes) {
        RayHit hit = IntersectRayPlane(normalizedRay, collider.plane);
        if (!hit.hit || hit.distance > maxDistance) {
            continue;
        }
        if (!collider.bounds.Contains(hit.point)) {
            continue;
        }
        if (hit.distance < nearest.distance) {
            hit.normal = collider.plane.normal;
            nearest = hit;
        }
    }

    return nearest;
}

bool PlayerCollisionWorld::OverlapCapsule(const Capsule& capsule, Vector3* outNormal) const {
    bool overlap = false;
    Vector3 bestNormal{0.0f, 1.0f, 0.0f};
    float bestDepth = 0.0f;

    for (const Aabb& solid : m_solids) {
        const float distanceSquared = SegmentAabbDistanceSquared(capsule.a, capsule.b, solid);
        const float radiusSquared = capsule.radius * capsule.radius;
        if (distanceSquared >= radiusSquared) {
            continue;
        }

        const Vector3 closestOnSegment = ClosestPointOnSegment(solid.Center(), capsule.a, capsule.b);
        const Vector3 closestOnBox = solid.ClosestPoint(closestOnSegment);
        Vector3 normal = closestOnSegment - closestOnBox;
        if (LengthSquared(normal) <= kEpsilon * kEpsilon) {
            const Vector3 local = closestOnSegment - solid.Center();
            const Vector3 extents = solid.Extents();
            const float distances[3] = {
                extents.x - std::abs(local.x),
                extents.y - std::abs(local.y),
                extents.z - std::abs(local.z),
            };
            int axis = 0;
            if (distances[1] < distances[axis]) axis = 1;
            if (distances[2] < distances[axis]) axis = 2;
            normal = {0.0f, 0.0f, 0.0f};
            if (axis == 0) normal.x = local.x >= 0.0f ? 1.0f : -1.0f;
            if (axis == 1) normal.y = local.y >= 0.0f ? 1.0f : -1.0f;
            if (axis == 2) normal.z = local.z >= 0.0f ? 1.0f : -1.0f;
        }
        normal = Normalize(normal, {0.0f, 1.0f, 0.0f});
        const float depth = capsule.radius - std::sqrt(std::max(0.0f, distanceSquared));
        if (!overlap || depth > bestDepth) {
            overlap = true;
            bestDepth = depth;
            bestNormal = normal;
        }
    }

    for (const PlaneCollider& collider : m_planes) {
        const float distanceA = collider.plane.SignedDistance(capsule.a);
        const float distanceB = collider.plane.SignedDistance(capsule.b);
        const float minimumDistance = std::min(distanceA, distanceB);
        if (minimumDistance >= capsule.radius) {
            continue;
        }
        const Vector3 sample = distanceA <= distanceB ? capsule.a : capsule.b;
        if (!collider.bounds.Contains(collider.plane.Project(sample))) {
            continue;
        }
        const float depth = capsule.radius - minimumDistance;
        if (!overlap || depth > bestDepth) {
            overlap = true;
            bestDepth = depth;
            bestNormal = collider.plane.normal;
        }
    }

    if (overlap && outNormal != nullptr) {
        *outNormal = bestNormal;
    }
    return overlap;
}

PlayerController::PlayerController(PlayerTuning tuning, PlayerCollisionWorld* world)
    : m_tuning(tuning), m_world(world) {
    Reset({0.0f, 0.0f, 0.0f}, 0.0f);
}

void PlayerController::SetTuning(const PlayerTuning& tuning) noexcept {
    m_tuning = tuning;
    m_tuning.radius = std::max(m_tuning.radius, 0.05f);
    m_tuning.standHeight = std::max(m_tuning.standHeight, m_tuning.radius * 2.0f + 0.05f);
    m_tuning.crouchHeight = std::clamp(
        m_tuning.crouchHeight,
        m_tuning.radius * 2.0f + 0.05f,
        m_tuning.standHeight);
    m_state.height = std::clamp(m_state.height, m_tuning.crouchHeight, m_tuning.standHeight);
    m_state.stamina = std::clamp(m_state.stamina, 0.0f, m_tuning.staminaMax);
}

void PlayerController::Reset(const Vector3& feetPosition, float yawRadians) {
    m_state = {};
    m_state.position = feetPosition;
    m_state.yawRadians = yawRadians;
    m_state.height = m_tuning.standHeight;
    m_state.eyeHeight = m_tuning.standHeight * m_tuning.eyeHeightScale;
    m_state.stamina = m_tuning.staminaMax;
    m_state.groundNormal = {0.0f, 1.0f, 0.0f};
    m_jumpBuffered = false;
}

Capsule PlayerController::MakeCapsule(const Vector3& feetPosition, float height) const noexcept {
    const float safeHeight = std::max(height, m_tuning.radius * 2.0f + 0.001f);
    const float sphereRadius = m_tuning.radius;
    return Capsule{
        feetPosition + Vector3{0.0f, sphereRadius, 0.0f},
        feetPosition + Vector3{0.0f, safeHeight - sphereRadius, 0.0f},
        sphereRadius,
    };
}

Vector3 PlayerController::ComputeSlideAcceleration(const Vector3& groundNormal) const noexcept {
    const Vector3 normal = Normalize(groundNormal, {0.0f, 1.0f, 0.0f});
    if (SlopeAngleDegrees(normal) <= m_tuning.maxSlopeDegrees) {
        return {0.0f, 0.0f, 0.0f};
    }
    const Vector3 gravity{0.0f, m_tuning.gravity, 0.0f};
    return ProjectOnPlane(gravity, normal) * m_tuning.slideGravityScale;
}

bool PlayerController::CapsuleBlocked(const Vector3& feetPosition, float height) const {
    if (m_world == nullptr) {
        return false;
    }
    Capsule capsule = MakeCapsule(feetPosition, height);
    capsule.radius = std::max(0.01f, capsule.radius - m_tuning.collisionSkin);
    return m_world->OverlapCapsule(capsule, nullptr);
}

bool PlayerController::CanStand() const {
    if (m_world == nullptr) {
        return true;
    }
    return !CapsuleBlocked(m_state.position, m_tuning.standHeight);
}

void PlayerController::UpdateGroundProbe() {
    if (m_world == nullptr) {
        m_state.grounded = false;
        m_state.groundDistance = 0.0f;
        return;
    }

    const float probe = m_tuning.groundProbeDistance;
    const float originOffset = probe + 0.08f;
    const Ray ray{
        m_state.position + Vector3{0.0f, originOffset, 0.0f},
        {0.0f, -1.0f, 0.0f},
    };
    const RayHit hit = m_world->Raycast(ray, originOffset + probe + 1.0f);
    if (hit.hit) {
        // Convert the vertical ray distance to perpendicular distance so steep
        // slopes are probed with the same tolerance as flat ground.
        const float perpendicular = hit.distance * std::max(0.15f, std::abs(hit.normal.y));
        m_state.groundDistance = std::max(0.0f, perpendicular - originOffset);
        m_state.groundNormal = hit.normal;
        const bool closeEnough = m_state.groundDistance <= probe;
        const bool notRising = m_state.velocity.y <= 0.35f;
        if (closeEnough && notRising) {
            m_state.grounded = true;
            m_state.position.y = hit.point.y;
            if (m_state.velocity.y < 0.0f) {
                m_state.velocity.y = 0.0f;
            }
        }
    } else {
        m_state.grounded = false;
        m_state.groundDistance = probe + 1.0f;
        m_state.groundNormal = {0.0f, 1.0f, 0.0f};
    }
}

void PlayerController::SnapToGround() {
    if (m_world == nullptr) {
        return;
    }
    const float distance = m_tuning.stepHeight + m_tuning.groundProbeDistance;
    const Ray ray{
        m_state.position + Vector3{0.0f, m_tuning.stepHeight, 0.0f},
        {0.0f, -1.0f, 0.0f},
    };
    const RayHit hit = m_world->Raycast(ray, distance / 0.25f);
    if (hit.hit && hit.point.y >= m_state.position.y - distance) {
        m_state.position.y = hit.point.y;
        m_state.groundNormal = hit.normal;
        m_state.grounded = true;
        if (m_state.velocity.y < 0.0f) {
            m_state.velocity.y = 0.0f;
        }
    }
}

void PlayerController::MoveHorizontal(const Vector3& displacement) {
    if (LengthSquared(displacement) <= kEpsilon * kEpsilon) {
        return;
    }

    const Vector3 start = m_state.position;
    const Vector3 full = start + displacement;
    if (!CapsuleBlocked(full, m_state.height)) {
        m_state.position = full;
        return;
    }

    bool moved = false;
    Vector3 candidate = start;
    candidate.x += displacement.x;
    if (!CapsuleBlocked(candidate, m_state.height)) {
        m_state.position.x = candidate.x;
        moved = true;
    } else {
        m_state.velocity.x = 0.0f;
    }

    candidate = m_state.position;
    candidate.z += displacement.z;
    if (!CapsuleBlocked(candidate, m_state.height)) {
        m_state.position.z = candidate.z;
        moved = true;
    } else {
        m_state.velocity.z = 0.0f;
    }

    if (moved) {
        return;
    }

    // Step-up attempt: raise, move horizontally, then snap back down.
    const Vector3 raised = start + Vector3{0.0f, m_tuning.stepHeight, 0.0f} + displacement;
    if (!CapsuleBlocked(raised, m_state.height)) {
        m_state.position = raised;
        SnapToGround();
    }
}

void PlayerController::MoveVertical(float deltaSeconds) {
    if (std::abs(m_state.velocity.y) <= kEpsilon) {
        return;
    }
    const float previousY = m_state.position.y;
    m_state.position.y += m_state.velocity.y * deltaSeconds;

    if (CapsuleBlocked(m_state.position, m_state.height)) {
        m_state.position.y = previousY;
        if (m_state.velocity.y < 0.0f) {
            m_state.grounded = true;
        }
        m_state.velocity.y = 0.0f;
    }
}

PlayerState PlayerController::Step(const PlayerInput& input, float deltaSeconds) {
    const float dt = std::clamp(deltaSeconds, 0.0f, m_tuning.maxStepSeconds);
    if (dt <= 0.0f) {
        return m_state;
    }

    m_state.velocity.y = std::max(m_state.velocity.y, -m_tuning.terminalVelocity);
    if (std::abs(input.yawRadians) > kEpsilon || input.moveForward != 0.0f || input.moveRight != 0.0f) {
        const float targetYaw = WrapAngle(input.yawRadians);
        const float deltaYaw = WrapAngle(targetYaw - m_state.yawRadians);
        const float maxTurn = m_tuning.turnSpeed * dt;
        m_state.yawRadians = WrapAngle(m_state.yawRadians + std::clamp(deltaYaw, -maxTurn, maxTurn));
    }

    if (input.jumpPressed) {
        m_jumpBuffered = true;
        m_state.jumpBufferTimer = m_tuning.jumpBufferSeconds;
    } else {
        m_state.jumpBufferTimer = std::max(0.0f, m_state.jumpBufferTimer - dt);
        if (m_state.jumpBufferTimer <= 0.0f) {
            m_jumpBuffered = false;
        }
    }

    UpdateGroundProbe();
    if (m_state.grounded) {
        m_state.coyoteTimer = m_tuning.coyoteSeconds;
    } else {
        m_state.coyoteTimer = std::max(0.0f, m_state.coyoteTimer - dt);
    }

    // Crouch/stand with a headroom check before growing the capsule.
    if (input.crouchHeld) {
        m_state.crouching = true;
        m_state.height = std::max(
            m_tuning.crouchHeight,
            m_state.height - 8.0f * dt);
    } else if (m_state.height < m_tuning.standHeight - 1.0e-4f) {
        if (CanStand()) {
            m_state.height = std::min(
                m_tuning.standHeight,
                m_state.height + 6.5f * dt);
            m_state.crouching = m_state.height < m_tuning.standHeight - 1.0e-4f;
        } else {
            m_state.crouching = true;
        }
    } else {
        m_state.crouching = false;
    }

    const Vector3 forward{std::sin(m_state.yawRadians), 0.0f, std::cos(m_state.yawRadians)};
    const Vector3 right{std::cos(m_state.yawRadians), 0.0f, -std::sin(m_state.yawRadians)};
    Vector3 wish = forward * input.moveForward + right * input.moveRight;
    if (LengthSquared(wish) > 1.0f) {
        wish = Normalize(wish);
    }
    m_state.moveDirection = wish;

    if (m_state.exhausted && m_state.stamina >= m_tuning.exhaustionRecoverThreshold) {
        m_state.exhausted = false;
    }

    m_state.sprinting = input.sprintHeld
        && !m_state.crouching
        && !m_state.exhausted
        && input.moveForward > 0.05f
        && m_state.stamina > 0.0f;

    if (m_state.sprinting) {
        m_state.stamina = std::max(0.0f, m_state.stamina - m_tuning.sprintDrainPerSecond * dt);
        if (m_state.stamina <= 0.0f) {
            m_state.exhausted = true;
            m_state.sprinting = false;
        }
    } else {
        m_state.stamina = std::min(
            m_tuning.staminaMax,
            m_state.stamina + m_tuning.staminaRegenPerSecond * dt);
    }

    float targetSpeed = m_state.crouching
        ? m_tuning.crouchSpeed
        : (m_state.sprinting ? m_tuning.sprintSpeed : m_tuning.walkSpeed);

    const float slopeDegrees = SlopeAngleDegrees(m_state.groundNormal);
    const bool steepSlope = m_state.grounded && slopeDegrees > m_tuning.maxSlopeDegrees;
    if (steepSlope) {
        m_state.sliding = true;
    } else if (m_state.grounded && LengthSquared(wish) <= kEpsilon * kEpsilon) {
        m_state.sliding = false;
    }

    const float acceleration = m_state.grounded ? m_tuning.acceleration : m_tuning.airAcceleration;
    const Vector3 targetVelocity = wish * targetSpeed;
    Vector3 horizontal{m_state.velocity.x, 0.0f, m_state.velocity.z};

    if (LengthSquared(wish) > kEpsilon * kEpsilon) {
        horizontal = Lerp(
            horizontal,
            targetVelocity,
            Saturate(acceleration * dt / std::max(targetSpeed, 0.1f)));
    } else if (m_state.grounded) {
        const float speed = Length(horizontal);
        const float newSpeed = std::max(0.0f, speed - m_tuning.groundFriction * dt);
        horizontal = speed > kEpsilon ? horizontal * (newSpeed / speed) : Vector3{};
    }

    if (steepSlope) {
        const Vector3 slide = ComputeSlideAcceleration(m_state.groundNormal);
        horizontal += Vector3{slide.x, 0.0f, slide.z} * dt;
        const float friction = std::max(0.0f, 1.0f - m_tuning.slideFriction * dt);
        horizontal = horizontal * friction;
        if (Length(horizontal) < m_tuning.slideMinimumSpeed) {
            m_state.sliding = false;
        }
    }

    m_state.velocity.x = horizontal.x;
    m_state.velocity.z = horizontal.z;

    if (m_jumpBuffered && (m_state.grounded || m_state.coyoteTimer > 0.0f) && !m_state.crouching) {
        if (m_state.stamina >= m_tuning.jumpStaminaCost || m_state.grounded) {
            m_state.velocity.y = m_tuning.jumpSpeed;
            m_state.stamina = std::max(0.0f, m_state.stamina - m_tuning.jumpStaminaCost);
            m_state.grounded = false;
            m_state.coyoteTimer = 0.0f;
            m_state.jumpBufferTimer = 0.0f;
            m_jumpBuffered = false;
        }
    }

    if (!m_state.grounded) {
        m_state.velocity.y += m_tuning.gravity * dt;
        m_state.velocity.y = std::max(m_state.velocity.y, -m_tuning.terminalVelocity);
    } else if (m_state.velocity.y < 0.0f) {
        m_state.velocity.y = 0.0f;
    }

    MoveHorizontal(Vector3{m_state.velocity.x, 0.0f, m_state.velocity.z} * dt);
    MoveVertical(dt);

    UpdateGroundProbe();
    if (!m_state.grounded) {
        m_state.sliding = false;
    }

    m_state.speed = Length(Vector3{m_state.velocity.x, 0.0f, m_state.velocity.z});
    m_state.eyeHeight = m_state.height * m_tuning.eyeHeightScale;

    if (!m_state.grounded) {
        m_state.moveState = PlayerMoveState::Airborne;
    } else if (m_state.sliding) {
        m_state.moveState = PlayerMoveState::Sliding;
    } else if (m_state.crouching) {
        m_state.moveState = PlayerMoveState::Crouched;
    } else if (m_state.sprinting && m_state.speed > 0.1f) {
        m_state.moveState = PlayerMoveState::Sprinting;
    } else if (m_state.speed > 0.1f) {
        m_state.moveState = PlayerMoveState::Walking;
    } else {
        m_state.moveState = PlayerMoveState::Idle;
    }

    return m_state;
}

const char* PlayerController::StateName(PlayerMoveState state) noexcept {
    switch (state) {
    case PlayerMoveState::Idle: return "Idle";
    case PlayerMoveState::Walking: return "Walking";
    case PlayerMoveState::Sprinting: return "Sprinting";
    case PlayerMoveState::Crouched: return "Crouched";
    case PlayerMoveState::Sliding: return "Sliding";
    case PlayerMoveState::Airborne: return "Airborne";
    }
    return "Unknown";
}

} // namespace ag3d::player

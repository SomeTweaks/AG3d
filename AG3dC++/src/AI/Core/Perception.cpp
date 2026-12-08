#include "Perception.h"

#include <algorithm>
#include <cmath>

namespace ag3d::ai {

namespace {

[[nodiscard]] float SafePositive(float value) noexcept {
    return std::max(value, kEpsilon);
}

} // namespace

Perception::Perception(PerceptionTuning tuning)
    : m_tuning(tuning) {}

void Perception::Reset() {
    m_memory.clear();
    m_current.clear();
}

Perception::Memory* Perception::FindMemory(std::uint64_t id) noexcept {
    for (Memory& memory : m_memory) {
        if (memory.id == id) {
            return &memory;
        }
    }
    return nullptr;
}

const Perception::Memory* Perception::FindMemory(std::uint64_t id) const noexcept {
    for (const Memory& memory : m_memory) {
        if (memory.id == id) {
            return &memory;
        }
    }
    return nullptr;
}

bool Perception::CanSee(
    const Vector3& observerPosition,
    const Vector3& forward,
    const PerceptionTarget& target) const noexcept {
    const float visibility = Saturate(target.visibility);
    if (!target.hasLineOfSight || visibility <= 0.0f) {
        return false;
    }

    const Vector3 offset = target.position - observerPosition;
    const float distanceSquared = LengthSquared(offset);

    const float closeRadius = std::max(0.0f, m_tuning.closeSenseRadius);
    if (distanceSquared <= closeRadius * closeRadius) {
        return true;
    }

    const float visualRange = std::max(0.0f, m_tuning.visionRange) * visibility;
    if (distanceSquared > visualRange * visualRange) {
        return false;
    }

    const Vector3 flatForward = Normalize(
        Vector3{forward.x, 0.0f, forward.z},
        Vector3{0.0f, 0.0f, 1.0f});
    const float horizontalDistance = std::sqrt(offset.x * offset.x + offset.z * offset.z);

    if (horizontalDistance > kEpsilon) {
        const Vector3 flatToTarget = Normalize(
            Vector3{offset.x, 0.0f, offset.z},
            flatForward);
        const float halfAngle = DegreesToRadians(
            std::clamp(m_tuning.visionHalfAngleDegrees, 0.0f, 180.0f));
        if (Dot(flatForward, flatToTarget) < std::cos(halfAngle)) {
            return false;
        }
    }

    const float verticalAngle = std::atan2(
        std::abs(offset.y),
        std::max(horizontalDistance, kEpsilon));
    const float verticalHalfAngle = DegreesToRadians(
        std::clamp(m_tuning.verticalHalfAngleDegrees, 0.0f, 90.0f));

    return verticalAngle <= verticalHalfAngle;
}

bool Perception::CanHear(
    const Vector3& observerPosition,
    const PerceptionTarget& target) const noexcept {
    const float soundLevel = Saturate(target.soundLevel);
    if (soundLevel <= 0.0f) {
        return false;
    }

    const float hearingRadius = std::max(0.0f, m_tuning.hearingRadius) * soundLevel;
    return DistanceSquared(observerPosition, target.position)
        <= hearingRadius * hearingRadius;
}

PerceptionFrame Perception::Update(
    float deltaSeconds,
    const Vector3& observerPosition,
    const Vector3& forward,
    const std::vector<PerceptionTarget>& targets) {
    const float delta = std::max(0.0f, deltaSeconds);
    const float memorySeconds = SafePositive(m_tuning.memorySeconds);

    for (Memory& memory : m_memory) {
        memory.touched = false;
    }

    for (const PerceptionTarget& target : targets) {
        Memory* memory = FindMemory(target.id);
        if (memory == nullptr) {
            m_memory.push_back({});
            memory = &m_memory.back();
            memory->id = target.id;
            memory->lastKnownPosition = target.position;
            memory->lastSeenPosition = target.position;
            memory->lastHeardPosition = target.position;
        }

        const bool visible = CanSee(observerPosition, forward, target);
        const bool heard = CanHear(observerPosition, target);
        const float distance = Distance(observerPosition, target.position);

        if (visible) {
            memory->lastSeenPosition = target.position;
            memory->lastKnownPosition = target.position;
            memory->timeSinceSeen = 0.0f;
            memory->confidence = 1.0f;
        } else {
            memory->timeSinceSeen += delta;
            memory->confidence = std::max(0.0f, memory->confidence - delta / memorySeconds);
        }

        if (heard) {
            memory->lastHeardPosition = target.position;
            memory->lastKnownPosition = target.position;
            memory->timeSinceHeard = 0.0f;
            memory->confidence = std::max(
                memory->confidence,
                Saturate(m_tuning.hearingConfidence) * Saturate(target.soundLevel));
        } else {
            memory->timeSinceHeard += delta;
        }

        memory->velocity = target.velocity;
        memory->threatWeight = target.threatWeight;
        memory->distance = distance;
        memory->visibleNow = visible;
        memory->heardNow = heard;
        memory->touched = true;
    }

    for (Memory& memory : m_memory) {
        if (memory.touched) {
            continue;
        }

        memory.visibleNow = false;
        memory.heardNow = false;
        memory.timeSinceSeen += delta;
        memory.timeSinceHeard += delta;
        memory.confidence = std::max(0.0f, memory.confidence - delta / memorySeconds);
        memory.distance = Distance(observerPosition, memory.lastKnownPosition);
    }

    m_memory.erase(
        std::remove_if(
            m_memory.begin(),
            m_memory.end(),
            [](const Memory& memory) { return memory.confidence <= 0.001f; }),
        m_memory.end());

    PerceptionFrame frame;
    frame.stimuli.reserve(m_memory.size());

    const float threatThreshold = std::max(0.0f, m_tuning.threatConfidenceThreshold);
    const float senseRange = std::max({
        std::max(0.0f, m_tuning.visionRange),
        std::max(0.0f, m_tuning.hearingRadius),
        std::max(0.0f, m_tuning.closeSenseRadius),
        1.0f,
    });

    float bestThreatScore = -1.0f;
    std::uint64_t bestThreatId = 0;

    for (Memory& memory : m_memory) {
        PerceptionStimulus stimulus;
        stimulus.id = memory.id;
        stimulus.lastKnownPosition = memory.lastKnownPosition;
        stimulus.lastSeenPosition = memory.lastSeenPosition;
        stimulus.lastHeardPosition = memory.lastHeardPosition;
        stimulus.velocity = memory.velocity;
        stimulus.distance = memory.distance;
        stimulus.confidence = memory.confidence;
        stimulus.timeSinceSeen = memory.timeSinceSeen;
        stimulus.timeSinceHeard = memory.timeSinceHeard;
        stimulus.visibleNow = memory.visibleNow;
        stimulus.heardNow = memory.heardNow;
        stimulus.isThreat = memory.threatWeight > 0.0f
            && memory.confidence >= threatThreshold;

        const float distanceFactor = 1.0f - Saturate(memory.distance / senseRange);
        const float cueWeight = memory.visibleNow
            ? 1.0f
            : (memory.heardNow ? 0.65f : 0.35f);
        memory.threatScore = std::max(0.0f, memory.threatWeight)
            * memory.confidence
            * cueWeight
            * (0.5f + 0.5f * distanceFactor);
        stimulus.threatScore = memory.threatScore;

        if (memory.visibleNow) {
            ++frame.visibleCount;
        }
        if (memory.heardNow) {
            ++frame.heardCount;
        }

        if (stimulus.isThreat
            && (!frame.hasThreat
                || stimulus.threatScore > bestThreatScore
                || (stimulus.threatScore == bestThreatScore && stimulus.id < bestThreatId))) {
            frame.hasThreat = true;
            frame.primaryThreat = stimulus;
            frame.threatPosition = stimulus.lastKnownPosition;
            bestThreatScore = stimulus.threatScore;
            bestThreatId = stimulus.id;
        }

        frame.stimuli.push_back(stimulus);
    }

    m_current = frame.stimuli;
    return frame;
}

} // namespace ag3d::ai

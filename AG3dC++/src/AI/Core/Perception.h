#pragma once

#include "../AIMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::ai {

// Plain tuning data for an editor/ImGui inspector.
struct PerceptionTuning {
    float visionRange = 45.0f;
    float visionHalfAngleDegrees = 55.0f;
    float verticalHalfAngleDegrees = 35.0f;
    float hearingRadius = 25.0f;
    float closeSenseRadius = 3.0f;
    float memorySeconds = 6.0f;
    float hearingConfidence = 0.55f;
    float threatConfidenceThreshold = 0.12f;
};

struct PerceptionTarget {
    std::uint64_t id = 0;
    Vector3 position{};
    Vector3 velocity{};
    float visibility = 1.0f;
    float soundLevel = 0.0f;
    float threatWeight = 1.0f;
    bool hasLineOfSight = true;
};

struct PerceptionStimulus {
    std::uint64_t id = 0;
    Vector3 lastKnownPosition{};
    Vector3 lastSeenPosition{};
    Vector3 lastHeardPosition{};
    Vector3 velocity{};
    float distance = 0.0f;
    float confidence = 0.0f;
    float threatScore = 0.0f;
    float timeSinceSeen = 0.0f;
    float timeSinceHeard = 0.0f;
    bool visibleNow = false;
    bool heardNow = false;
    bool isThreat = false;
};

struct PerceptionFrame {
    std::vector<PerceptionStimulus> stimuli;
    int visibleCount = 0;
    int heardCount = 0;
    bool hasThreat = false;
    PerceptionStimulus primaryThreat{};
    Vector3 threatPosition{};
};

class Perception final {
public:
    explicit Perception(PerceptionTuning tuning = {});

    void Reset();

    [[nodiscard]] bool CanSee(
        const Vector3& observerPosition,
        const Vector3& forward,
        const PerceptionTarget& target) const noexcept;

    [[nodiscard]] bool CanHear(
        const Vector3& observerPosition,
        const PerceptionTarget& target) const noexcept;

    // Vision, hearing, close-range sensing and short-term threat memory in one
    // deterministic fixed step.
    [[nodiscard]] PerceptionFrame Update(
        float deltaSeconds,
        const Vector3& observerPosition,
        const Vector3& forward,
        const std::vector<PerceptionTarget>& targets);

    [[nodiscard]] PerceptionTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const PerceptionTuning& Tuning() const noexcept { return m_tuning; }

    [[nodiscard]] const std::vector<PerceptionStimulus>& CurrentStimuli() const noexcept { return m_current; }

private:
    struct Memory {
        std::uint64_t id = 0;
        Vector3 lastKnownPosition{};
        Vector3 lastSeenPosition{};
        Vector3 lastHeardPosition{};
        Vector3 velocity{};
        float confidence = 0.0f;
        float threatScore = 0.0f;
        float timeSinceSeen = 0.0f;
        float timeSinceHeard = 0.0f;
        float distance = 0.0f;
        float threatWeight = 1.0f;
        bool visibleNow = false;
        bool heardNow = false;
        bool touched = false;
    };

    [[nodiscard]] Memory* FindMemory(std::uint64_t id) noexcept;
    [[nodiscard]] const Memory* FindMemory(std::uint64_t id) const noexcept;

    PerceptionTuning m_tuning;
    std::vector<Memory> m_memory;
    std::vector<PerceptionStimulus> m_current;
};

} // namespace ag3d::ai

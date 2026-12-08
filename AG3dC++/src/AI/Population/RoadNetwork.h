#pragma once

#include "../AIMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::ai {

inline constexpr std::uint32_t kInvalidRoadId = 0xFFFFFFFFu;

struct RoadNode {
    std::uint32_t id = kInvalidRoadId;
    Vector3 position{};
};

enum class LaneAxis : std::uint8_t {
    NorthSouth,
    EastWest,
};

enum class TrafficLightState : std::uint8_t {
    Red,
    Yellow,
    Green,
};

struct TrafficLightTiming {
    float greenSeconds = 12.0f;
    float yellowSeconds = 3.0f;
    float allRedSeconds = 1.0f;
};

struct Intersection {
    std::uint32_t id = kInvalidRoadId;
    std::uint32_t nodeId = kInvalidRoadId;
    std::vector<std::uint32_t> incomingLanes;
    std::vector<std::uint32_t> outgoingLanes;
    TrafficLightTiming timing;
    float timer = 0.0f;

    [[nodiscard]] float CycleSeconds() const noexcept;
    [[nodiscard]] TrafficLightState StateForAxis(LaneAxis axis) const noexcept;
    void Update(float deltaSeconds) noexcept;
};

struct RoadLane {
    std::uint32_t id = kInvalidRoadId;
    std::uint32_t startNodeId = kInvalidRoadId;
    std::uint32_t endNodeId = kInvalidRoadId;
    std::vector<Vector3> controlPoints;
    float halfWidth = 3.5f;
    float speedLimit = 14.0f;
    std::uint32_t endIntersectionId = kInvalidRoadId;
    std::uint32_t nextLaneId = kInvalidRoadId;
    LaneAxis axis = LaneAxis::NorthSouth;
};

struct LaneSample {
    Vector3 position{};
    Vector3 tangent{0.0f, 0.0f, 1.0f};
};

struct LaneProjection {
    std::uint32_t laneId = kInvalidRoadId;
    float t = 0.0f;
    float distanceAlongLane = 0.0f;
    float laneLength = 0.0f;
    float lateralError = 0.0f;
    float headingError = 0.0f;
    Vector3 position{};
    Vector3 tangent{0.0f, 0.0f, 1.0f};
    bool valid = false;
};

// Plain tuning data for lane following controllers.
struct LaneFollowingTuning {
    float lookAheadDistance = 8.0f;
    float maxSteeringRadians = 0.6f;
    float steeringGain = 1.4f;
    float throttleGain = 0.8f;
    float brakeGain = 1.2f;
    float stopLineDistance = 6.0f;
    float endOfLaneStopDistance = 2.0f;
    float corneringSpeedLoss = 0.3f;
};

struct LaneFollowState {
    std::uint32_t laneId = kInvalidRoadId;
    Vector3 position{};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    float speed = 0.0f;
};

struct LaneFollowCommand {
    bool hasLane = false;
    std::uint32_t laneId = kInvalidRoadId;
    float laneT = 0.0f;
    float distanceAlongLane = 0.0f;
    float laneLength = 0.0f;
    float lateralError = 0.0f;
    float headingError = 0.0f;
    float steeringRadians = 0.0f;
    float targetSpeed = 0.0f;
    float throttle = 0.0f;
    float brake = 0.0f;
    Vector3 targetPoint{};
    Vector3 targetTangent{0.0f, 0.0f, 1.0f};
    bool atLaneEnd = false;
    bool stopForTrafficLight = false;
    TrafficLightState lightState = TrafficLightState::Green;
};

// Node/control-point road graph with Catmull-Rom lane splines, signalised
// intersections and a deterministic pure-pursuit lane follower.
class RoadNetwork final {
public:
    [[nodiscard]] std::uint32_t AddNode(const Vector3& position);
    [[nodiscard]] std::uint32_t AddLane(
        std::uint32_t startNodeId,
        std::uint32_t endNodeId,
        std::vector<Vector3> intermediatePoints = {},
        float halfWidth = 3.5f,
        float speedLimit = 14.0f);
    [[nodiscard]] std::uint32_t AddIntersection(
        std::uint32_t nodeId,
        std::vector<std::uint32_t> incomingLanes,
        std::vector<std::uint32_t> outgoingLanes,
        TrafficLightTiming timing = {});

    [[nodiscard]] RoadNode* FindNode(std::uint32_t id) noexcept;
    [[nodiscard]] const RoadNode* FindNode(std::uint32_t id) const noexcept;
    [[nodiscard]] RoadLane* FindLane(std::uint32_t id) noexcept;
    [[nodiscard]] const RoadLane* FindLane(std::uint32_t id) const noexcept;
    [[nodiscard]] Intersection* FindIntersection(std::uint32_t id) noexcept;
    [[nodiscard]] const Intersection* FindIntersection(std::uint32_t id) const noexcept;

    [[nodiscard]] const std::vector<RoadNode>& Nodes() const noexcept { return m_nodes; }
    [[nodiscard]] const std::vector<RoadLane>& Lanes() const noexcept { return m_lanes; }
    [[nodiscard]] const std::vector<Intersection>& Intersections() const noexcept { return m_intersections; }

    void UpdateTrafficLights(float deltaSeconds) noexcept;
    [[nodiscard]] TrafficLightState LightForLane(std::uint32_t laneId) const noexcept;

    [[nodiscard]] LaneSample EvaluateLane(std::uint32_t laneId, float t) const noexcept;
    [[nodiscard]] float LaneLength(std::uint32_t laneId) const noexcept;
    [[nodiscard]] LaneProjection ProjectOntoLane(
        std::uint32_t laneId,
        const Vector3& position,
        const Vector3& forward = {0.0f, 0.0f, 1.0f}) const noexcept;

    [[nodiscard]] LaneFollowCommand FollowLane(
        const LaneFollowState& state,
        LaneFollowingTuning tuning = {}) const noexcept;

private:
    std::vector<RoadNode> m_nodes;
    std::vector<RoadLane> m_lanes;
    std::vector<Intersection> m_intersections;
    std::uint32_t m_nextNodeId = 1;
    std::uint32_t m_nextLaneId = 1;
    std::uint32_t m_nextIntersectionId = 1;
};

} // namespace ag3d::ai

#include "RoadNetwork.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace ag3d::ai {

namespace {

[[nodiscard]] float SafeSeconds(float value) noexcept {
    return std::max(0.0f, value);
}

[[nodiscard]] Vector3 CatmullRom(
    const Vector3& p0,
    const Vector3& p1,
    const Vector3& p2,
    const Vector3& p3,
    float t) noexcept {
    const float t2 = t * t;
    const float t3 = t2 * t;
    return (p1 * 2.0f
        + (p2 - p0) * t
        + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * t2
        + (p1 * 3.0f - p0 - p2 * 3.0f + p3) * t3)
        * 0.5f;
}

[[nodiscard]] Vector3 CatmullRomDerivative(
    const Vector3& p0,
    const Vector3& p1,
    const Vector3& p2,
    const Vector3& p3,
    float t) noexcept {
    const float t2 = t * t;
    return ((p2 - p0)
        + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * (2.0f * t)
        + (p1 * 3.0f - p0 - p2 * 3.0f + p3) * (3.0f * t2))
        * 0.5f;
}

[[nodiscard]] const Vector3* FindNodePosition(
    const std::vector<RoadNode>& nodes,
    std::uint32_t id) noexcept {
    for (const RoadNode& node : nodes) {
        if (node.id == id) {
            return &node.position;
        }
    }
    return nullptr;
}

} // namespace

float Intersection::CycleSeconds() const noexcept {
    return 2.0f * (SafeSeconds(timing.greenSeconds)
        + SafeSeconds(timing.yellowSeconds)
        + SafeSeconds(timing.allRedSeconds));
}

TrafficLightState Intersection::StateForAxis(LaneAxis axis) const noexcept {
    const float total = CycleSeconds();
    if (total <= kEpsilon) {
        return TrafficLightState::Green;
    }

    const float green = SafeSeconds(timing.greenSeconds);
    const float yellow = SafeSeconds(timing.yellowSeconds);
    const float allRed = SafeSeconds(timing.allRedSeconds);

    const float nsGreenEnd = green;
    const float nsYellowEnd = nsGreenEnd + yellow;
    const float allRedOneEnd = nsYellowEnd + allRed;
    const float ewGreenEnd = allRedOneEnd + green;
    const float ewYellowEnd = ewGreenEnd + yellow;

    float phase = std::fmod(std::max(0.0f, timer), total);
    if (phase < 0.0f) {
        phase += total;
    }

    const bool nsGreen = phase < nsGreenEnd;
    const bool nsYellow = phase >= nsGreenEnd && phase < nsYellowEnd;
    const bool ewGreen = phase >= allRedOneEnd && phase < ewGreenEnd;
    const bool ewYellow = phase >= ewGreenEnd && phase < ewYellowEnd;

    if (axis == LaneAxis::NorthSouth) {
        if (nsGreen) {
            return TrafficLightState::Green;
        }
        if (nsYellow) {
            return TrafficLightState::Yellow;
        }
        return TrafficLightState::Red;
    }

    if (ewGreen) {
        return TrafficLightState::Green;
    }
    if (ewYellow) {
        return TrafficLightState::Yellow;
    }
    return TrafficLightState::Red;
}

void Intersection::Update(float deltaSeconds) noexcept {
    const float total = CycleSeconds();
    timer += std::max(0.0f, deltaSeconds);
    if (total <= kEpsilon) {
        timer = 0.0f;
    } else {
        timer = std::fmod(timer, total);
        if (timer < 0.0f) {
            timer += total;
        }
    }
}

std::uint32_t RoadNetwork::AddNode(const Vector3& position) {
    const std::uint32_t id = m_nextNodeId++;
    m_nodes.push_back({id, position});
    return id;
}

std::uint32_t RoadNetwork::AddLane(
    std::uint32_t startNodeId,
    std::uint32_t endNodeId,
    std::vector<Vector3> intermediatePoints,
    float halfWidth,
    float speedLimit) {
    const Vector3* start = FindNodePosition(m_nodes, startNodeId);
    const Vector3* end = FindNodePosition(m_nodes, endNodeId);
    if (start == nullptr || end == nullptr) {
        return kInvalidRoadId;
    }

    const std::uint32_t id = m_nextLaneId++;
    RoadLane lane;
    lane.id = id;
    lane.startNodeId = startNodeId;
    lane.endNodeId = endNodeId;
    lane.halfWidth = std::max(0.0f, halfWidth);
    lane.speedLimit = std::max(0.0f, speedLimit);
    lane.controlPoints.reserve(intermediatePoints.size() + 2);
    lane.controlPoints.push_back(*start);
    for (const Vector3& point : intermediatePoints) {
        lane.controlPoints.push_back(point);
    }
    lane.controlPoints.push_back(*end);

    m_lanes.push_back(std::move(lane));
    return id;
}

std::uint32_t RoadNetwork::AddIntersection(
    std::uint32_t nodeId,
    std::vector<std::uint32_t> incomingLanes,
    std::vector<std::uint32_t> outgoingLanes,
    TrafficLightTiming timing) {
    if (FindNode(nodeId) == nullptr) {
        return kInvalidRoadId;
    }

    const std::uint32_t id = m_nextIntersectionId++;
    Intersection intersection;
    intersection.id = id;
    intersection.nodeId = nodeId;
    intersection.incomingLanes = std::move(incomingLanes);
    intersection.outgoingLanes = std::move(outgoingLanes);
    intersection.timing = timing;
    m_intersections.push_back(std::move(intersection));

    for (RoadLane& lane : m_lanes) {
        if (std::find(
                m_intersections.back().incomingLanes.begin(),
                m_intersections.back().incomingLanes.end(),
                lane.id) != m_intersections.back().incomingLanes.end()) {
            lane.endIntersectionId = id;
        }
    }

    return id;
}

RoadNode* RoadNetwork::FindNode(std::uint32_t id) noexcept {
    for (RoadNode& node : m_nodes) {
        if (node.id == id) {
            return &node;
        }
    }
    return nullptr;
}

const RoadNode* RoadNetwork::FindNode(std::uint32_t id) const noexcept {
    for (const RoadNode& node : m_nodes) {
        if (node.id == id) {
            return &node;
        }
    }
    return nullptr;
}

RoadLane* RoadNetwork::FindLane(std::uint32_t id) noexcept {
    for (RoadLane& lane : m_lanes) {
        if (lane.id == id) {
            return &lane;
        }
    }
    return nullptr;
}

const RoadLane* RoadNetwork::FindLane(std::uint32_t id) const noexcept {
    for (const RoadLane& lane : m_lanes) {
        if (lane.id == id) {
            return &lane;
        }
    }
    return nullptr;
}

Intersection* RoadNetwork::FindIntersection(std::uint32_t id) noexcept {
    for (Intersection& intersection : m_intersections) {
        if (intersection.id == id) {
            return &intersection;
        }
    }
    return nullptr;
}

const Intersection* RoadNetwork::FindIntersection(std::uint32_t id) const noexcept {
    for (const Intersection& intersection : m_intersections) {
        if (intersection.id == id) {
            return &intersection;
        }
    }
    return nullptr;
}

void RoadNetwork::UpdateTrafficLights(float deltaSeconds) noexcept {
    for (Intersection& intersection : m_intersections) {
        intersection.Update(deltaSeconds);
    }
}

TrafficLightState RoadNetwork::LightForLane(std::uint32_t laneId) const noexcept {
    const RoadLane* lane = FindLane(laneId);
    if (lane == nullptr) {
        return TrafficLightState::Green;
    }

    if (lane->endIntersectionId != kInvalidRoadId) {
        const Intersection* intersection = FindIntersection(lane->endIntersectionId);
        if (intersection != nullptr) {
            return intersection->StateForAxis(lane->axis);
        }
    }

    for (const Intersection& intersection : m_intersections) {
        if (std::find(
                intersection.incomingLanes.begin(),
                intersection.incomingLanes.end(),
                laneId) != intersection.incomingLanes.end()) {
            return intersection.StateForAxis(lane->axis);
        }
    }

    return TrafficLightState::Green;
}

LaneSample RoadNetwork::EvaluateLane(std::uint32_t laneId, float t) const noexcept {
    const RoadLane* lane = FindLane(laneId);
    if (lane == nullptr || lane->controlPoints.empty()) {
        return {};
    }

    const std::vector<Vector3>& points = lane->controlPoints;
    if (points.size() == 1) {
        return {points.front(), {0.0f, 0.0f, 1.0f}};
    }

    const int segmentCount = static_cast<int>(points.size()) - 1;
    const float scaled = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(segmentCount);
    const int index = std::min(static_cast<int>(std::floor(scaled)), segmentCount - 1);
    const float localT = scaled - static_cast<float>(index);

    const Vector3& p1 = points[static_cast<std::size_t>(index)];
    const Vector3& p2 = points[static_cast<std::size_t>(index + 1)];
    const Vector3 p0 = index > 0
        ? points[static_cast<std::size_t>(index - 1)]
        : p1 - (p2 - p1);
    const Vector3 p3 = index + 2 < static_cast<int>(points.size())
        ? points[static_cast<std::size_t>(index + 2)]
        : p2 + (p2 - p1);

    const Vector3 position = CatmullRom(p0, p1, p2, p3, localT);
    const Vector3 derivative = CatmullRomDerivative(p0, p1, p2, p3, localT);
    const Vector3 tangent = Normalize(derivative, Normalize(p2 - p1, {0.0f, 0.0f, 1.0f}));
    return {position, tangent};
}

float RoadNetwork::LaneLength(std::uint32_t laneId) const noexcept {
    const RoadLane* lane = FindLane(laneId);
    if (lane == nullptr || lane->controlPoints.size() < 2) {
        return 0.0f;
    }

    const int segments = static_cast<int>(lane->controlPoints.size()) - 1;
    const int sampleCount = std::max(32, segments * 16);
    float length = 0.0f;
    Vector3 previous = EvaluateLane(laneId, 0.0f).position;
    for (int sample = 1; sample <= sampleCount; ++sample) {
        const float t = static_cast<float>(sample) / static_cast<float>(sampleCount);
        const Vector3 current = EvaluateLane(laneId, t).position;
        length += Distance(previous, current);
        previous = current;
    }
    return length;
}

LaneProjection RoadNetwork::ProjectOntoLane(
    std::uint32_t laneId,
    const Vector3& position,
    const Vector3& forward) const noexcept {
    LaneProjection projection;
    const RoadLane* lane = FindLane(laneId);
    if (lane == nullptr || lane->controlPoints.empty()) {
        return projection;
    }

    projection.laneId = laneId;
    const float laneLength = LaneLength(laneId);
    projection.laneLength = laneLength;

    const int coarseSamples = std::max(
        48,
        (static_cast<int>(lane->controlPoints.size()) - 1) * 24);
    float bestT = 0.0f;
    float bestDistanceSquared = std::numeric_limits<float>::max();

    for (int sample = 0; sample <= coarseSamples; ++sample) {
        const float t = static_cast<float>(sample) / static_cast<float>(coarseSamples);
        const Vector3 point = EvaluateLane(laneId, t).position;
        const float distanceSquared = LengthSquared(point - position);
        if (distanceSquared < bestDistanceSquared) {
            bestDistanceSquared = distanceSquared;
            bestT = t;
        }
    }

    const float step = 1.0f / static_cast<float>(coarseSamples);
    float low = std::max(0.0f, bestT - step);
    float high = std::min(1.0f, bestT + step);
    for (int iteration = 0; iteration < 12; ++iteration) {
        const float third = (high - low) / 3.0f;
        const float left = low + third;
        const float right = high - third;
        const float leftDistance = LengthSquared(EvaluateLane(laneId, left).position - position);
        const float rightDistance = LengthSquared(EvaluateLane(laneId, right).position - position);
        if (leftDistance < rightDistance) {
            high = right;
        } else {
            low = left;
        }
    }

    projection.t = std::clamp((low + high) * 0.5f, 0.0f, 1.0f);
    const LaneSample sample = EvaluateLane(laneId, projection.t);
    projection.position = sample.position;
    projection.tangent = sample.tangent;
    projection.distanceAlongLane = projection.t * laneLength;
    projection.lateralError = Dot(
        position - sample.position,
        RightFromForwardXZ(sample.tangent));
    projection.headingError = WrapAngle(
        YawFromDirectionXZ(forward) - YawFromDirectionXZ(sample.tangent));
    projection.valid = true;
    return projection;
}

LaneFollowCommand RoadNetwork::FollowLane(
    const LaneFollowState& state,
    LaneFollowingTuning tuning) const noexcept {
    LaneFollowCommand command;
    const RoadLane* lane = FindLane(state.laneId);
    if (lane == nullptr) {
        return command;
    }

    const LaneProjection projection = ProjectOntoLane(
        state.laneId,
        state.position,
        state.forward);
    if (!projection.valid) {
        return command;
    }

    command.hasLane = true;
    command.laneId = state.laneId;
    command.laneT = projection.t;
    command.distanceAlongLane = projection.distanceAlongLane;
    command.laneLength = projection.laneLength;
    command.lateralError = projection.lateralError;
    command.headingError = projection.headingError;

    const float laneLength = std::max(projection.laneLength, kEpsilon);
    const float lookAhead = std::max(0.0f, tuning.lookAheadDistance);
    const float targetT = std::clamp(
        projection.t + lookAhead / laneLength,
        0.0f,
        1.0f);
    const LaneSample target = EvaluateLane(state.laneId, targetT);
    command.targetPoint = target.position;
    command.targetTangent = target.tangent;

    const float targetYaw = YawFromDirectionXZ(target.position - state.position);
    const float currentYaw = YawFromDirectionXZ(state.forward);
    const float yawError = WrapAngle(targetYaw - currentYaw);
    const float maxSteering = std::max(0.0f, tuning.maxSteeringRadians);
    const float steeringGain = std::max(0.0f, tuning.steeringGain);
    command.steeringRadians = std::clamp(
        yawError * steeringGain,
        -maxSteering,
        maxSteering);

    const float distanceToEnd = std::max(
        0.0f,
        (1.0f - projection.t) * projection.laneLength);
    command.atLaneEnd = distanceToEnd <= std::max(0.0f, tuning.endOfLaneStopDistance);

    command.lightState = LightForLane(state.laneId);
    command.stopForTrafficLight = command.lightState != TrafficLightState::Green
        && distanceToEnd <= std::max(0.0f, tuning.stopLineDistance);

    float targetSpeed = std::max(0.0f, lane->speedLimit);
    if (command.stopForTrafficLight) {
        targetSpeed = 0.0f;
    } else if (command.atLaneEnd && lane->nextLaneId == kInvalidRoadId) {
        targetSpeed = 0.0f;
    }

    if (maxSteering > kEpsilon) {
        const float steeringRatio = Saturate(std::abs(command.steeringRadians) / maxSteering);
        targetSpeed *= 1.0f - Saturate(tuning.corneringSpeedLoss) * steeringRatio;
    }

    command.targetSpeed = targetSpeed;
    const float speedError = targetSpeed - std::max(0.0f, state.speed);
    command.throttle = Saturate(speedError * std::max(0.0f, tuning.throttleGain));
    command.brake = Saturate(-speedError * std::max(0.0f, tuning.brakeGain));
    return command;
}

} // namespace ag3d::ai

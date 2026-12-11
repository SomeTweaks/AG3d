// =============================================================================
// TrafficVehicle.cpp
//
// AG3D v22 — deterministic lane-following traffic vehicles.
// =============================================================================

#include "TrafficVehicle.h"

#include <algorithm>
#include <cmath>

namespace ag3d::ai::v22 {

namespace {

[[nodiscard]] float SmoothStep01(float t) noexcept {
    t = Saturate(t);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] float Absf(float v) noexcept { return v < 0.0f ? -v : v; }

template <typename T>
[[nodiscard]] constexpr T ClampValue(T value, T low, T high) noexcept {
    return value < low ? low : (value > high ? high : value);
}

// Direction of the lane normal pointing to the right of the travel direction.
// Matches the engine convention (Cross(up, tangent)) and the convention used
// by the pcg city generator.
[[nodiscard]] Vector3 RightNormal(const Vector3& tangent) noexcept {
    return Vector3{tangent.z, 0.0f, -tangent.x};
}

// Samples a polyline at the given arc length.
[[nodiscard]] Vector3 SamplePolyline(const std::vector<Vector3>& points,
                                     const std::vector<float>& cumulative,
                                     float arc) noexcept {
    if (points.empty()) {
        return Vector3{};
    }
    if (points.size() == 1) {
        return points.front();
    }
    const float d = ClampValue(arc, 0.0f, cumulative.back());
    const auto it = std::upper_bound(cumulative.begin(), cumulative.end(), d);
    std::size_t segment = 0;
    if (it != cumulative.begin()) {
        segment = static_cast<std::size_t>(it - cumulative.begin()) - 1;
    }
    segment = std::min(segment, points.size() - 2);
    const float span = cumulative[segment + 1] - cumulative[segment];
    const float t = span > kTrafficEpsilon ? (d - cumulative[segment]) / span : 0.0f;
    return Lerp(points[segment], points[segment + 1], t);
}

} // namespace

// ---------------------------------------------------------------------------
// TrafficVehicle
// ---------------------------------------------------------------------------

TrafficVehicle::TrafficVehicle(std::uint32_t id,
                               TrafficNetwork* network,
                               std::uint32_t lane,
                               float distanceAlong,
                               float cruiseSpeed,
                               std::uint32_t seed)
    : m_id(id),
      m_network(network),
      m_seed(seed),
      m_rng(seed == 0u ? 0x9E3779B9u : seed) {
    m_state.lane = lane;
    m_state.laneNumber = 0;

    // Deterministic per-vehicle personality.
    const float personality = m_rng.NextFloat01();
    const float camberRoll = m_rng.NextFloat01();
    const float camberScale =
        (network != nullptr ? network->Tuning().camberAcceleration : 0.15f);
    m_camber = (camberRoll < 0.5f ? -1.0f : 1.0f) * camberScale *
               (0.30f + 0.70f * personality);

    // Turn preference: mostly straight ahead, sometimes right, rarely left.
    const float turnRoll = m_rng.NextFloat01();
    if (turnRoll < 0.70f) {
        m_turnPreference = {static_cast<std::uint8_t>(TrafficTurnKind::Straight),
                             static_cast<std::uint8_t>(TrafficTurnKind::Right),
                             static_cast<std::uint8_t>(TrafficTurnKind::Left)};
    } else if (turnRoll < 0.85f) {
        m_turnPreference = {static_cast<std::uint8_t>(TrafficTurnKind::Right),
                             static_cast<std::uint8_t>(TrafficTurnKind::Straight),
                             static_cast<std::uint8_t>(TrafficTurnKind::Left)};
    } else {
        m_turnPreference = {static_cast<std::uint8_t>(TrafficTurnKind::Left),
                             static_cast<std::uint8_t>(TrafficTurnKind::Straight),
                             static_cast<std::uint8_t>(TrafficTurnKind::Right)};
    }

    if (m_network == nullptr || lane >= m_network->m_lanes.size()) {
        m_cruiseSpeed = std::max(0.0f, cruiseSpeed);
        return;
    }

    const TrafficLane& info = m_network->m_lanes[lane];
    m_state.laneNumber = info.laneNumber;
    m_laneNumber = info.laneNumber;
    m_state.distanceAlong = ClampValue(distanceAlong, 0.0f, info.length);
    if (cruiseSpeed < 0.0f) {
        cruiseSpeed =
            m_network->Tuning().defaultSpeedLimit * (0.70f + 0.30f * m_rng.NextFloat01());
    }
    m_cruiseSpeed = std::max(0.0f, cruiseSpeed);
    m_state.position = m_network->LanePoint(lane, m_state.distanceAlong);
    m_state.yaw = YawFromDirectionXZ(m_network->LaneTangent(lane, m_state.distanceAlong));
    m_state.forward = DirectionFromYawXZ(m_state.yaw);
}

void TrafficVehicle::Step(float deltaSeconds) {
    if (m_network == nullptr || deltaSeconds <= 0.0f) {
        return;
    }
    m_network->UpdateVehicle(*this, deltaSeconds);
}

float TrafficVehicle::DistanceToNearestLane() const noexcept {
    if (m_network == nullptr) {
        return std::numeric_limits<float>::infinity();
    }
    return m_network->DistanceToNearestLane(m_state.position);
}

// ---------------------------------------------------------------------------
// TrafficNetwork construction
// ---------------------------------------------------------------------------

TrafficNetwork::TrafficNetwork(const ag3d::pcg::RoadGraph& graph,
                               TrafficTuning tuning,
                               std::uint32_t seed)
    : m_graph(&graph), m_tuning(tuning), m_seed(seed == 0u ? 0x9E3779B9u : seed) {
    Rebuild();
}

void TrafficNetwork::Rebuild() {
    m_lanes.clear();
    m_intersections.clear();
    m_groups.clear();
    m_nodeIntersection.assign(m_graph->nodes.size(), kInvalidLane);
    m_nodeIncoming.assign(m_graph->nodes.size(), kInvalidLane);
    m_nodeOutgoing.assign(m_graph->nodes.size(), kInvalidLane);

    // --- local intersection ids --------------------------------------------
    std::vector<std::uint32_t> sourceIndices;
    sourceIndices.reserve(m_graph->nodes.size());
    for (const ag3d::pcg::TrafficLaneNode& node : m_graph->nodes) {
        if (node.intersectionIndex != 0xffffffffu) {
            sourceIndices.push_back(node.intersectionIndex);
        }
    }
    std::sort(sourceIndices.begin(), sourceIndices.end());
    sourceIndices.erase(std::unique(sourceIndices.begin(), sourceIndices.end()),
                        sourceIndices.end());
    m_intersections.resize(sourceIndices.size());
    for (std::size_t i = 0; i < sourceIndices.size(); ++i) {
        m_intersections[i].index = static_cast<std::uint32_t>(i);
        m_intersections[i].sourceIndex = sourceIndices[i];
    }
    for (std::size_t i = 0; i < m_graph->nodes.size(); ++i) {
        const std::uint32_t source = m_graph->nodes[i].intersectionIndex;
        if (source == 0xffffffffu) {
            continue;
        }
        const auto it = std::lower_bound(sourceIndices.begin(), sourceIndices.end(), source);
        if (it == sourceIndices.end() || *it != source) {
            continue;
        }
        const std::uint32_t local = static_cast<std::uint32_t>(it - sourceIndices.begin());
        m_nodeIntersection[i] = local;
        m_intersections[local].nodeIndices.push_back(static_cast<std::uint32_t>(i));
    }
    for (TrafficIntersection& intersection : m_intersections) {
        if (intersection.nodeIndices.empty()) {
            continue;
        }
        Vector3 sum{};
        for (std::uint32_t nodeIndex : intersection.nodeIndices) {
            const ag3d::pcg::CityPoint& p = m_graph->nodes[nodeIndex].position;
            sum = sum + Vector3{p.x, 0.0f, p.z};
        }
        intersection.center = sum / static_cast<float>(intersection.nodeIndices.size());
        float radius = 0.0f;
        for (std::uint32_t nodeIndex : intersection.nodeIndices) {
            const ag3d::pcg::CityPoint& p = m_graph->nodes[nodeIndex].position;
            const Vector3 delta = Vector3{p.x, 0.0f, p.z} - intersection.center;
            radius = std::max(radius, Length(delta));
        }
        intersection.radius = radius;
    }

    // --- lane records --------------------------------------------------------
    const std::size_t laneCount = m_graph->splines.size();
    m_lanes.resize(laneCount);
    std::vector<std::vector<Vector3>> basePoints(laneCount);
    for (std::size_t i = 0; i < laneCount; ++i) {
        const ag3d::pcg::TrafficLaneSpline& spline = m_graph->splines[i];
        TrafficLane& lane = m_lanes[i];
        lane.splineIndex = static_cast<std::uint32_t>(i);
        lane.fromNode = spline.fromNode;
        lane.toNode = spline.toNode;
        lane.laneNumber = spline.laneIndex;
        lane.turn = spline.turn;
        lane.roadType = spline.roadType;
        basePoints[i].reserve(spline.points.size());
        for (const ag3d::pcg::CityPoint& p : spline.points) {
            basePoints[i].push_back(Vector3{p.x, 0.0f, p.z});
        }
    }

    // --- parallel lane groups -------------------------------------------------
    // The pcg generator emits the shared centre line for every lane of a road
    // segment, therefore lanes are grouped by their node pair: a group is the
    // set of parallel lanes of one road segment.
    struct GroupKey {
        std::uint32_t fromNode = 0;
        std::uint32_t toNode = 0;
        std::uint32_t laneNumber = 0;
        std::uint32_t splineIndex = 0;
    };
    std::vector<GroupKey> keys(laneCount);
    for (std::size_t i = 0; i < laneCount; ++i) {
        keys[i] = {m_lanes[i].fromNode, m_lanes[i].toNode, m_lanes[i].laneNumber,
                   static_cast<std::uint32_t>(i)};
    }
    std::stable_sort(keys.begin(), keys.end(), [](const GroupKey& a, const GroupKey& b) {
        if (a.fromNode != b.fromNode) {
            return a.fromNode < b.fromNode;
        }
        if (a.toNode != b.toNode) {
            return a.toNode < b.toNode;
        }
        if (a.laneNumber != b.laneNumber) {
            return a.laneNumber < b.laneNumber;
        }
        return a.splineIndex < b.splineIndex;
    });
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (i == 0 || keys[i].fromNode != keys[i - 1].fromNode ||
            keys[i].toNode != keys[i - 1].toNode) {
            m_groups.emplace_back();
        }
        const std::uint32_t group = static_cast<std::uint32_t>(m_groups.size() - 1);
        m_lanes[keys[i].splineIndex].group = group;
        m_groups[group].push_back(keys[i].splineIndex);
    }

    // --- parallel lane geometry -------------------------------------------------
    // The pcg generator emits the identical polyline for every lane of a road
    // segment, therefore lanes are grouped by their node pair: a group is the
    // set of parallel lanes of one road segment. They are spread around that
    // shared centre line here so that vehicles of neighbouring lanes really
    // occupy different corridors and so that a lane change is a visible
    // manoeuvre. The spread fades out over `laneMergeDistance` at both ends of
    // the lane, so that every lane still starts and ends exactly at its port
    // node and the lanes merge into the junction.
    for (std::size_t g = 0; g < m_groups.size(); ++g) {
        const std::uint32_t count = static_cast<std::uint32_t>(m_groups[g].size());
        for (std::uint32_t k = 0; k < count; ++k) {
            const std::uint32_t laneIndex = m_groups[g][k];
            TrafficLane& lane = m_lanes[laneIndex];
            lane.group = static_cast<std::uint32_t>(g);
            lane.groupIndex = k;
            lane.groupSize = count;
            lane.groupMembers = m_groups[g];
            if (count < 2) {
                continue;
            }
            const std::vector<Vector3> base = basePoints[laneIndex];
            if (base.size() < 2) {
                continue;
            }
            std::vector<float> baseCumulative(base.size(), 0.0f);
            for (std::size_t p = 1; p < base.size(); ++p) {
                baseCumulative[p] = baseCumulative[p - 1] + Length(base[p] - base[p - 1]);
            }
            const float baseLength = baseCumulative.back();
            if (baseLength <= kTrafficEpsilon) {
                continue;
            }
            const Vector3 travel =
                Normalize(base.back() - base.front(), Vector3{0.0f, 0.0f, 1.0f});
            const Vector3 right = RightNormal(travel);
            // Lane 0 is the right most lane of the group (right hand traffic),
            // the following lanes are placed further to the left.
            const float offset =
                ((static_cast<float>(count) - 1.0f) * 0.5f - static_cast<float>(k)) *
                m_tuning.laneSpacing;
            if (Absf(offset) <= kTrafficEpsilon) {
                continue;
            }
            // Resample the centre line so that the offset can fade in over the
            // merge distance even when the source spline has only two points.
            const float step = std::max(1.0f, m_tuning.laneMergeDistance * 0.5f);
            const std::size_t samples =
                std::max(base.size(),
                         static_cast<std::size_t>(std::ceil(baseLength / step)) + 1);
            std::vector<Vector3> moved;
            moved.reserve(samples);
            for (std::size_t s = 0; s < samples; ++s) {
                const float arc = baseLength * static_cast<float>(s) /
                                  static_cast<float>(samples - 1);
                const Vector3 centre = SamplePolyline(base, baseCumulative, arc);
                const float edge = std::min(arc, baseLength - arc);
                const float fade =
                    SmoothStep01(edge / std::max(0.01f, m_tuning.laneMergeDistance));
                moved.push_back(centre + right * (offset * fade));
            }
            basePoints[laneIndex] = std::move(moved);
        }
    }

    // --- geometry --------------------------------------------------------------
    for (std::size_t i = 0; i < laneCount; ++i) {
        TrafficLane& lane = m_lanes[i];
        lane.points = basePoints[i];
        if (lane.points.size() < 2) {
            lane.length = 0.0f;
            lane.cumulative.assign(lane.points.size(), 0.0f);
            lane.tangents.assign(lane.points.size(), Vector3{0.0f, 0.0f, 1.0f});
            lane.curvatures.assign(lane.points.size(), 0.0f);
            continue;
        }

        lane.cumulative.assign(lane.points.size(), 0.0f);
        for (std::size_t p = 1; p < lane.points.size(); ++p) {
            lane.cumulative[p] =
                lane.cumulative[p - 1] + Length(lane.points[p] - lane.points[p - 1]);
        }
        lane.length = lane.cumulative.back();

        const std::size_t segmentCount = lane.points.size() - 1;
        std::vector<Vector3> segmentTangents(segmentCount, Vector3{0.0f, 0.0f, 1.0f});
        std::vector<float> segmentLengths(segmentCount, 0.0f);
        for (std::size_t s = 0; s < segmentCount; ++s) {
            segmentLengths[s] = Length(lane.points[s + 1] - lane.points[s]);
            segmentTangents[s] =
                Normalize(lane.points[s + 1] - lane.points[s], Vector3{0.0f, 0.0f, 1.0f});
        }
        lane.tangents.assign(lane.points.size(), Vector3{0.0f, 0.0f, 1.0f});
        for (std::size_t p = 0; p < lane.points.size(); ++p) {
            Vector3 tangent{};
            if (p == 0) {
                tangent = segmentTangents[0];
            } else if (p + 1 == lane.points.size()) {
                tangent = segmentTangents[segmentCount - 1];
            } else {
                tangent = Normalize(segmentTangents[p - 1] + segmentTangents[p],
                                    segmentTangents[p]);
            }
            lane.tangents[p] = tangent;
        }
        lane.curvatures.assign(lane.points.size(), 0.0f);
        for (std::size_t s = 0; s + 1 < segmentCount; ++s) {
            const float yawA = YawFromDirectionXZ(segmentTangents[s]);
            const float yawB = YawFromDirectionXZ(segmentTangents[s + 1]);
            const float span = 0.5f * (segmentLengths[s] + segmentLengths[s + 1]);
            lane.curvatures[s] = span > kTrafficEpsilon ? WrapAngle(yawB - yawA) / span : 0.0f;
        }
        lane.curvatures[segmentCount] = lane.curvatures[segmentCount - 1];
        float maxCurvature = 0.0f;
        for (float value : lane.curvatures) {
            maxCurvature = std::max(maxCurvature, Absf(value));
        }
        lane.maxCurvature = maxCurvature;

        const int typeIndex = static_cast<int>(lane.roadType);
        const std::size_t limitIndex = static_cast<std::size_t>(ClampValue(
            typeIndex, 0, static_cast<int>(m_tuning.roadTypeSpeedLimits.size()) - 1));
        lane.typeSpeedLimit = m_tuning.roadTypeSpeedLimits[limitIndex];
    }

    // --- movement classification ------------------------------------------------
    // A movement lane connects an incoming port with an outgoing port of the
    // same intersection; a road lane connects the outgoing port of one
    // intersection with the incoming port of the next one.
    for (TrafficLane& lane : m_lanes) {
        if (lane.fromNode >= m_nodeIntersection.size() ||
            lane.toNode >= m_nodeIntersection.size()) {
            continue;
        }
        const std::uint32_t from = m_nodeIntersection[lane.fromNode];
        const std::uint32_t to = m_nodeIntersection[lane.toNode];
        if (from != kInvalidLane && from == to) {
            lane.movement = true;
            lane.intersection = from;
        }
    }
    for (const TrafficLane& lane : m_lanes) {
        if (!lane.movement) {
            continue;
        }
        if (lane.fromNode < m_nodeIncoming.size()) {
            m_nodeIncoming[lane.fromNode] = lane.intersection;
        }
        if (lane.toNode < m_nodeOutgoing.size()) {
            m_nodeOutgoing[lane.toNode] = lane.intersection;
        }
    }
    for (TrafficLane& lane : m_lanes) {
        if (lane.movement) {
            continue;
        }
        if (lane.fromNode < m_nodeOutgoing.size()) {
            lane.startIntersection = m_nodeOutgoing[lane.fromNode];
        }
        if (lane.toNode < m_nodeIncoming.size()) {
            lane.endIntersection = m_nodeIncoming[lane.toNode];
        }
    }

    // --- turn kind ---------------------------------------------------------------
    for (TrafficLane& lane : m_lanes) {
        if (!lane.movement || lane.tangents.size() < 2) {
            continue;
        }
        const Vector3 entry = lane.tangents.front();
        const Vector3 exit = lane.tangents.back();
        const float dot = Dot(entry, exit);
        if (dot > 0.95f) {
            lane.turnKind = TrafficTurnKind::Straight;
        } else if (dot < -0.90f) {
            lane.turnKind = TrafficTurnKind::UTurn;
        } else {
            lane.turnKind = Cross(entry, exit).y > 0.0f ? TrafficTurnKind::Right
                                                        : TrafficTurnKind::Left;
        }
    }

    // --- successors ----------------------------------------------------------------
    std::vector<std::vector<std::uint32_t>> lanesFromNode(m_graph->nodes.size());
    for (std::size_t i = 0; i < m_lanes.size(); ++i) {
        if (m_lanes[i].fromNode < lanesFromNode.size()) {
            lanesFromNode[m_lanes[i].fromNode].push_back(static_cast<std::uint32_t>(i));
        }
    }
    for (TrafficLane& lane : m_lanes) {
        lane.successors.clear();
        if (lane.toNode >= lanesFromNode.size()) {
            continue;
        }
        for (std::uint32_t candidate : lanesFromNode[lane.toNode]) {
            if (candidate == lane.splineIndex) {
                continue;
            }
            lane.successors.push_back(candidate);
        }
    }

    // --- speed limits ----------------------------------------------------------------
    for (std::size_t i = 0; i < m_lanes.size(); ++i) {
        TrafficLane& lane = m_lanes[i];
        lane.speedLimit = lane.typeSpeedLimit;
        const float corner = LaneCornerLimit(static_cast<std::uint32_t>(i));
        lane.speedLimit = std::min(lane.speedLimit, corner);
    }

    m_intersectionOwner.assign(m_intersections.size(), kInvalidVehicle);
    m_intersectionQueue.assign(m_intersections.size(), {});
}

float TrafficNetwork::LaneCornerLimit(std::uint32_t lane) const noexcept {
    const TrafficLane& info = m_lanes[lane];
    if (info.maxCurvature <= kTrafficEpsilon) {
        return std::numeric_limits<float>::infinity();
    }
    const float lateral = std::max(0.05f, m_tuning.corneringLateralAcceleration);
    return std::sqrt(lateral / info.maxCurvature);
}

// ---------------------------------------------------------------------------
// TrafficNetwork geometry
// ---------------------------------------------------------------------------

Vector3 TrafficNetwork::LanePoint(std::uint32_t lane, float distance) const noexcept {
    const TrafficLane& info = m_lanes[lane];
    if (info.points.empty()) {
        return Vector3{};
    }
    if (info.points.size() == 1 || info.length <= kTrafficEpsilon) {
        return info.points.front();
    }
    const float d = ClampValue(distance, 0.0f, info.length);
    const auto it = std::upper_bound(info.cumulative.begin(), info.cumulative.end(), d);
    std::size_t segment = 0;
    if (it != info.cumulative.begin()) {
        segment = static_cast<std::size_t>(it - info.cumulative.begin()) - 1;
    }
    segment = std::min(segment, info.points.size() - 2);
    const float span = info.cumulative[segment + 1] - info.cumulative[segment];
    const float t = span > kTrafficEpsilon ? (d - info.cumulative[segment]) / span : 0.0f;
    return Lerp(info.points[segment], info.points[segment + 1], t);
}

Vector3 TrafficNetwork::LaneTangent(std::uint32_t lane, float distance) const noexcept {
    const TrafficLane& info = m_lanes[lane];
    if (info.tangents.empty()) {
        return Vector3{0.0f, 0.0f, 1.0f};
    }
    if (info.tangents.size() == 1) {
        return info.tangents.front();
    }
    const float d = ClampValue(distance, 0.0f, info.length);
    const auto it = std::upper_bound(info.cumulative.begin(), info.cumulative.end(), d);
    std::size_t segment = 0;
    if (it != info.cumulative.begin()) {
        segment = static_cast<std::size_t>(it - info.cumulative.begin()) - 1;
    }
    segment = std::min(segment, info.tangents.size() - 2);
    const float span = info.cumulative[segment + 1] - info.cumulative[segment];
    const float t = span > kTrafficEpsilon ? (d - info.cumulative[segment]) / span : 0.0f;
    return Normalize(Lerp(info.tangents[segment], info.tangents[segment + 1], t),
                      info.tangents[segment]);
}

Vector3 TrafficNetwork::LaneRight(std::uint32_t lane, float distance) const noexcept {
    return RightNormal(LaneTangent(lane, distance));
}

float TrafficNetwork::LaneLength(std::uint32_t lane) const noexcept {
    return m_lanes[lane].length;
}

float TrafficNetwork::LaneCurvature(std::uint32_t lane, float distance) const noexcept {
    const TrafficLane& info = m_lanes[lane];
    if (info.curvatures.size() < 2 || info.length <= kTrafficEpsilon) {
        return 0.0f;
    }
    const float d = ClampValue(distance, 0.0f, info.length);
    const auto it = std::upper_bound(info.cumulative.begin(), info.cumulative.end(), d);
    std::size_t segment = 0;
    if (it != info.cumulative.begin()) {
        segment = static_cast<std::size_t>(it - info.cumulative.begin()) - 1;
    }
    segment = std::min(segment, info.curvatures.size() - 2);
    const float span = info.cumulative[segment + 1] - info.cumulative[segment];
    const float t = span > kTrafficEpsilon ? (d - info.cumulative[segment]) / span : 0.0f;
    return info.curvatures[segment] +
           (info.curvatures[segment + 1] - info.curvatures[segment]) * t;
}

float TrafficNetwork::LaneSeparation(std::uint32_t fromLane,
                                     std::uint32_t toLane,
                                     float fraction) const noexcept {
    if (fromLane >= m_lanes.size() || toLane >= m_lanes.size()) {
        return 0.0f;
    }
    const TrafficLane& from = m_lanes[fromLane];
    const TrafficLane& to = m_lanes[toLane];
    if (from.length <= kTrafficEpsilon) {
        return 0.0f;
    }
    const Vector3 fromPoint = LanePoint(fromLane, fraction * from.length);
    const Vector3 toPoint = LanePoint(toLane, fraction * to.length);
    const Vector3 right = RightNormal(LaneTangent(fromLane, fraction * from.length));
    return Dot(toPoint - fromPoint, right);
}

float TrafficNetwork::ProjectOntoLane(std::uint32_t lane,
                                      const Vector3& point,
                                      float* outDistance) const noexcept {
    const TrafficLane& info = m_lanes[lane];
    if (info.points.size() < 2) {
        if (outDistance != nullptr) {
            *outDistance = 0.0f;
        }
        return 0.0f;
    }
    float bestDistanceSq = std::numeric_limits<float>::infinity();
    float bestArc = 0.0f;
    float bestSigned = 0.0f;
    for (std::size_t s = 0; s + 1 < info.points.size(); ++s) {
        const Vector3 a = info.points[s];
        const Vector3 b = info.points[s + 1];
        const Vector3 ab = b - a;
        const float lengthSq = LengthSquared(ab);
        float t = 0.0f;
        if (lengthSq > kTrafficEpsilon) {
            t = ClampValue(Dot(point - a, ab) / lengthSq, 0.0f, 1.0f);
        }
        const Vector3 closest = a + ab * t;
        const Vector3 delta = point - closest;
        const float distanceSq = LengthSquared(delta);
        if (distanceSq < bestDistanceSq) {
            bestDistanceSq = distanceSq;
            bestArc = info.cumulative[s] + t * std::sqrt(lengthSq);
            bestSigned = Dot(delta, RightNormal(Normalize(ab, Vector3{0.0f, 0.0f, 1.0f})));
        }
    }
    if (outDistance != nullptr) {
        *outDistance = bestArc;
    }
    return bestSigned;
}

float TrafficNetwork::DistanceToLane(std::uint32_t lane, const Vector3& point) const noexcept {
    const TrafficLane& info = m_lanes[lane];
    if (info.points.empty()) {
        return std::numeric_limits<float>::infinity();
    }
    if (info.points.size() == 1) {
        return Distance(info.points.front(), point);
    }
    float best = std::numeric_limits<float>::infinity();
    for (std::size_t s = 0; s + 1 < info.points.size(); ++s) {
        const Vector3 a = info.points[s];
        const Vector3 b = info.points[s + 1];
        const Vector3 ab = b - a;
        const float lengthSq = LengthSquared(ab);
        float t = 0.0f;
        if (lengthSq > kTrafficEpsilon) {
            t = ClampValue(Dot(point - a, ab) / lengthSq, 0.0f, 1.0f);
        }
        best = std::min(best, Length(point - (a + ab * t)));
    }
    return best;
}

float TrafficNetwork::DistanceToNearestLane(const Vector3& point) const noexcept {
    float best = std::numeric_limits<float>::infinity();
    for (std::size_t i = 0; i < m_lanes.size(); ++i) {
        best = std::min(best, DistanceToLane(static_cast<std::uint32_t>(i), point));
    }
    return best;
}

std::uint32_t TrafficNetwork::IntersectionOfNode(std::uint32_t nodeIndex) const noexcept {
    if (nodeIndex >= m_nodeIntersection.size()) {
        return kInvalidLane;
    }
    return m_nodeIntersection[nodeIndex];
}

bool TrafficNetwork::IsIntersectionBody(std::uint32_t lane) const noexcept {
    return m_lanes[lane].movement;
}

std::uint32_t TrafficNetwork::SuccessorOf(std::uint32_t lane,
                                          const TrafficVehicle& vehicle) const noexcept {
    return ChooseSuccessor(vehicle, lane);
}

// ---------------------------------------------------------------------------
// TrafficNetwork simulation
// ---------------------------------------------------------------------------

std::uint32_t TrafficNetwork::AddVehicle(std::uint32_t lane,
                                         float distanceAlong,
                                         float cruiseSpeed,
                                         std::uint32_t seed) {
    if (lane >= m_lanes.size() || m_lanes[lane].points.size() < 2) {
        return kInvalidVehicle;
    }
    const std::uint32_t id = m_nextVehicleId++;
    const std::uint32_t vehicleSeed =
        (seed == 0xFFFFFFFFu) ? (m_seed ^ (id * 0x9E3779B9u)) : seed;
    TrafficVehicle vehicle(id, this, lane, distanceAlong, cruiseSpeed, vehicleSeed);
    m_vehicles.push_back(vehicle);
    return id;
}

void TrafficNetwork::Reset() {
    m_vehicles.clear();
    m_nextVehicleId = 1;
    m_accumulator = 0.0f;
    m_time = 0.0f;
    for (std::size_t i = 0; i < m_intersectionOwner.size(); ++i) {
        m_intersectionOwner[i] = kInvalidVehicle;
        m_intersectionQueue[i].clear();
    }
}

void TrafficNetwork::Step(float deltaSeconds) {
    if (deltaSeconds <= 0.0f) {
        return;
    }
    const float fixed = std::max(1.0f / 1000.0f, m_tuning.fixedTimeStep);
    m_accumulator += deltaSeconds;
    int steps = 0;
    const int maxSteps = std::max(1, m_tuning.maxSubStepsPerStep);
    while (m_accumulator >= fixed && steps < maxSteps) {
        m_accumulator -= fixed;
        SubStep(fixed);
        ++steps;
    }
    if (steps >= maxSteps) {
        m_accumulator = 0.0f;  // drop the backlog, never spiral
    }
}

void TrafficNetwork::SubStep(float deltaSeconds) {
    m_time += deltaSeconds;
    UpdateReservations();
    for (TrafficVehicle& vehicle : m_vehicles) {
        vehicle.m_previousPosition = vehicle.m_state.position;
        UpdateVehicle(vehicle, deltaSeconds);
    }
    ResolveContacts();
}

// Safety net: two vehicles must never overlap. When a contact is detected the
// vehicle that entered the other's space is pushed back to its previous
// position and stopped, which keeps the traffic collision free even in the
// rare case where two routes converge on the very same geometry.
void TrafficNetwork::ResolveContacts() {
    const float minimumDistance = m_tuning.vehicleLength;
    for (std::size_t i = 0; i < m_vehicles.size(); ++i) {
        for (std::size_t j = i + 1; j < m_vehicles.size(); ++j) {
            TrafficVehicle& a = m_vehicles[i];
            TrafficVehicle& b = m_vehicles[j];
            const Vector3 delta = a.m_state.position - b.m_state.position;
            if (Length(delta) >= minimumDistance) {
                continue;
            }
            // Two vehicles that drive on different lanes only share the road
            // surface near a merge point, they never collide head on. Only
            // vehicles that follow the very same lane are separated here.
            if (a.m_state.lane != b.m_state.lane) {
                continue;
            }
            // The vehicle that moved the most into the contact is pushed back.
            const float aMoved = Length(a.m_state.position - a.m_previousPosition);
            const float bMoved = Length(b.m_state.position - b.m_previousPosition);
            TrafficVehicle& pushed = (aMoved >= bMoved) ? a : b;
            pushed.m_state.position = pushed.m_previousPosition;
            pushed.m_state.speed = 0.0f;
        }
    }
}

// Grants a free intersection to the waiting vehicle that is closest to the
// stop line. Ownership is sticky: the owner keeps the intersection while it
// drives through the junction body and releases it when it leaves.
void TrafficNetwork::UpdateReservations() {
    for (std::size_t i = 0; i < m_intersections.size(); ++i) {
        if (m_intersectionOwner[i] != kInvalidVehicle) {
            TrafficVehicle* owner = FindVehicle(m_intersectionOwner[i]);
            if (owner == nullptr || owner->m_heldIntersection != i) {
                m_intersectionOwner[i] = kInvalidVehicle;
            } else if (owner->m_reservationHoldTime > m_tuning.intersectionHoldTimeout &&
                       !(owner->m_state.lane < m_lanes.size() &&
                         m_lanes[owner->m_state.lane].movement &&
                         m_lanes[owner->m_state.lane].intersection == i)) {
                // The owner is stuck behind queued traffic in front of the
                // junction and would block the whole crossing: hand the
                // intersection back so that the next vehicle can pass.
                ReleaseReservation(owner->m_id);
            }
        }
        if (m_intersectionOwner[i] != kInvalidVehicle) {
            continue;
        }
        // Pick the waiting vehicle that is closest to the stop line. Only a
        // vehicle that actually waits at the stop line may take the junction,
        // so that a distant request never blocks the crossing traffic.
        auto& queue = m_intersectionQueue[i];
        std::uint32_t best = kInvalidVehicle;
        float bestDistance = std::numeric_limits<float>::infinity();
        for (std::size_t q = 0; q < queue.size(); ++q) {
            TrafficVehicle* candidate = FindVehicle(queue[q]);
            if (candidate == nullptr || candidate->m_requestedIntersection != i) {
                continue;
            }
            const float distance = DistanceToStopLine(*candidate, static_cast<std::uint32_t>(i));
            if (distance > m_tuning.intersectionStopOffset + 3.0f) {
                continue;
            }
            if (distance < bestDistance) {
                bestDistance = distance;
                best = queue[q];
            }
        }
        queue.erase(std::remove_if(queue.begin(), queue.end(),
                                   [this, i](std::uint32_t id) {
                                       const TrafficVehicle* vehicle = FindVehicle(id);
                                       return vehicle == nullptr ||
                                              vehicle->m_requestedIntersection != i;
                                   }),
                    queue.end());
        if (best == kInvalidVehicle) {
            continue;
        }
        queue.erase(std::find(queue.begin(), queue.end(), best));
        m_intersectionOwner[i] = best;
        TrafficVehicle* vehicle = FindVehicle(best);
        if (vehicle != nullptr) {
            vehicle->m_heldIntersection = static_cast<std::uint32_t>(i);
            vehicle->m_requestedIntersection = kInvalidLane;
            vehicle->m_state.hasReservation = true;
            vehicle->m_reservationHoldTime = 0.0f;
        }
    }
}

float TrafficNetwork::DistanceToStopLine(const TrafficVehicle& vehicle,
                                         std::uint32_t intersection) const noexcept {
    const TrafficVehicleState& state = vehicle.m_state;
    if (state.lane >= m_lanes.size()) {
        return std::numeric_limits<float>::infinity();
    }
    const TrafficLane& lane = m_lanes[state.lane];
    if (lane.movement) {
        return -1.0f;  // the vehicle is already inside the junction body
    }
    if (lane.endIntersection != intersection) {
        return std::numeric_limits<float>::infinity();
    }
    const float remaining = lane.length - state.distanceAlong;
    return remaining - m_tuning.intersectionStopOffset;
}

bool TrafficNetwork::RequestReservation(std::uint32_t intersectionIndex,
                                        std::uint32_t vehicleId) {
    if (intersectionIndex >= m_intersectionOwner.size()) {
        return false;
    }
    if (m_intersectionOwner[intersectionIndex] == vehicleId) {
        return true;
    }
    TrafficVehicle* vehicle = FindVehicle(vehicleId);
    if (vehicle == nullptr) {
        return false;
    }
    vehicle->m_requestedIntersection = intersectionIndex;
    auto& queue = m_intersectionQueue[intersectionIndex];
    if (std::find(queue.begin(), queue.end(), vehicleId) == queue.end()) {
        queue.push_back(vehicleId);
    }
    vehicle->m_state.hasReservation = false;
    return false;
}

bool TrafficNetwork::HasReservation(std::uint32_t vehicleId) const noexcept {
    const TrafficVehicle* vehicle = FindVehicle(vehicleId);
    if (vehicle == nullptr || vehicle->m_heldIntersection == kInvalidLane) {
        return false;
    }
    const std::uint32_t intersection = vehicle->m_heldIntersection;
    if (intersection >= m_intersectionOwner.size()) {
        return false;
    }
    return m_intersectionOwner[intersection] == vehicleId;
}

std::uint32_t TrafficNetwork::ReservationOf(std::uint32_t vehicleId) const noexcept {
    const TrafficVehicle* vehicle = FindVehicle(vehicleId);
    if (vehicle == nullptr) {
        return kInvalidLane;
    }
    const std::uint32_t intersection = vehicle->m_heldIntersection;
    if (intersection == kInvalidLane || intersection >= m_intersectionOwner.size()) {
        return kInvalidLane;
    }
    return m_intersectionOwner[intersection] == vehicleId ? intersection : kInvalidLane;
}

std::uint32_t TrafficNetwork::ReservationOwner(std::uint32_t intersectionIndex) const noexcept {
    if (intersectionIndex >= m_intersectionOwner.size()) {
        return kInvalidVehicle;
    }
    return m_intersectionOwner[intersectionIndex];
}

void TrafficNetwork::ReleaseReservation(std::uint32_t vehicleId) noexcept {
    TrafficVehicle* vehicle = FindVehicle(vehicleId);
    if (vehicle == nullptr) {
        return;
    }
    if (vehicle->m_heldIntersection != kInvalidLane &&
        vehicle->m_heldIntersection < m_intersectionOwner.size() &&
        m_intersectionOwner[vehicle->m_heldIntersection] == vehicleId) {
        m_intersectionOwner[vehicle->m_heldIntersection] = kInvalidVehicle;
    }
    vehicle->m_heldIntersection = kInvalidLane;
    if (vehicle->m_requestedIntersection != kInvalidLane &&
        vehicle->m_requestedIntersection < m_intersectionQueue.size()) {
        auto& queue = m_intersectionQueue[vehicle->m_requestedIntersection];
        queue.erase(std::remove(queue.begin(), queue.end(), vehicleId), queue.end());
    }
    vehicle->m_requestedIntersection = kInvalidLane;
    vehicle->m_reservationHoldTime = 0.0f;
    vehicle->m_state.hasReservation = false;
}

TrafficNetwork::LeaderInfo TrafficNetwork::FindLeader(const TrafficVehicle& vehicle) const noexcept {
    LeaderInfo best;
    const TrafficVehicleState& state = vehicle.m_state;
    if (state.lane >= m_lanes.size()) {
        return best;
    }

    // Build the short route ahead of the vehicle so that a leader which has
    // already entered the next junction is still detected.
    std::uint32_t route[5] = {state.lane, kInvalidLane, kInvalidLane, kInvalidLane,
                               kInvalidLane};
    float routeStart[5] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    for (int hop = 0; hop < 4; ++hop) {
        const std::uint32_t next = ChooseSuccessor(vehicle, route[hop]);
        if (next == kInvalidLane) {
            break;
        }
        route[hop + 1] = next;
        routeStart[hop + 1] = routeStart[hop] + m_lanes[route[hop]].length;
    }

    for (const TrafficVehicle& other : m_vehicles) {
        if (other.m_id == vehicle.m_id) {
            continue;
        }
        for (int hop = 0; hop < 5; ++hop) {
            if (route[hop] == kInvalidLane || route[hop] != other.m_state.lane) {
                continue;
            }
            const float gap = routeStart[hop] + other.m_state.distanceAlong - state.distanceAlong;
            if (gap <= 0.0f || gap > m_tuning.carFollowingLookAhead) {
                break;
            }
            if (!best.valid || gap < best.gap) {
                best.valid = true;
                best.sameLane = (hop == 0);
                best.gap = gap;
                best.speed = other.m_state.speed;
                best.id = other.m_id;
            }
            break;
        }
    }
    return best;
}

bool TrafficNetwork::IsLaneClear(std::uint32_t lane,
                                 float aroundDistance,
                                 float clearance) const noexcept {
    for (const TrafficVehicle& other : m_vehicles) {
        if (other.m_state.lane != lane) {
            continue;
        }
        if (Absf(other.m_state.distanceAlong - aroundDistance) <= clearance) {
            return false;
        }
    }
    return true;
}

std::uint32_t TrafficNetwork::ChooseSuccessor(const TrafficVehicle& vehicle,
                                              std::uint32_t lane) const noexcept {
    const TrafficLane& info = m_lanes[lane];
    if (info.successors.empty()) {
        return kInvalidLane;
    }
    std::uint32_t best = kInvalidLane;
    long long bestScore = std::numeric_limits<long long>::max();
    for (std::uint32_t candidate : info.successors) {
        const TrafficLane& option = m_lanes[candidate];
        long long score = 0;
        if (option.movement) {
            // Prefer the turn the vehicle wants to make.
            int rank = 3;
            for (int k = 0; k < 3; ++k) {
                if (option.turnKind ==
                    static_cast<TrafficTurnKind>(vehicle.m_turnPreference[k])) {
                    rank = k;
                    break;
                }
            }
            score = static_cast<long long>(rank) * 1000 + candidate;
        } else {
            // Prefer the road lane that keeps the lane numbering.
            const long long difference =
                std::abs(static_cast<long long>(option.laneNumber) -
                         static_cast<long long>(vehicle.m_laneNumber));
            score = difference * 1000 + candidate;
        }
        if (score < bestScore) {
            bestScore = score;
            best = candidate;
        }
    }
    return best;
}

// Point of the tracked reference path of a vehicle. During a lane change the
// reference path blends from the centre line of the current lane to the centre
// line of the target lane.
Vector3 TrafficNetwork::ReferencePoint(const TrafficVehicle& vehicle,
                                       float distance) const noexcept {
    const TrafficVehicleState& state = vehicle.m_state;
    if (state.lane >= m_lanes.size()) {
        return Vector3{};
    }
    const TrafficLane& info = m_lanes[state.lane];
    const Vector3 point = LanePoint(state.lane, distance);
    if (!state.laneChanging || state.targetLane >= m_lanes.size()) {
        return point;
    }
    const TrafficLane& target = m_lanes[state.targetLane];
    if (info.length <= kTrafficEpsilon) {
        return point;
    }
    const float fraction = ClampValue(distance / info.length, 0.0f, 1.0f);
    const Vector3 targetPoint = LanePoint(state.targetLane, fraction * target.length);
    const Vector3 right = RightNormal(LaneTangent(state.lane, distance));
    const float separation = Dot(targetPoint - point, right);
    const float blend = SmoothStep01(state.laneChangeProgress);
    return point + right * (separation * blend);
}

// Starts, continues and finishes lane change manoeuvres.
void TrafficNetwork::UpdateLaneChange(TrafficVehicle& vehicle, const LeaderInfo& leader) {
    TrafficVehicleState& state = vehicle.m_state;
    if (!m_tuning.enableLaneChanges) {
        return;
    }
    if (state.laneChanging) {
        if (state.targetLane >= m_lanes.size()) {
            state.laneChanging = false;
            state.targetLane = kInvalidLane;
            state.laneChangeProgress = 0.0f;
            return;
        }
        state.laneChangeProgress = std::min(
            1.0f, state.laneChangeProgress +
                      1.0f / std::max(0.05f, vehicle.m_changeDuration));
        if (state.laneChangeProgress >= 1.0f) {
            const TrafficLane& source = m_lanes[state.lane];
            const TrafficLane& target = m_lanes[state.targetLane];
            const float fraction = source.length > kTrafficEpsilon
                                       ? ClampValue(state.distanceAlong / source.length, 0.0f, 1.0f)
                                       : 0.0f;
            state.lane = state.targetLane;
            state.distanceAlong = fraction * target.length;
            state.laneNumber = target.laneNumber;
            state.laneChanging = false;
            state.targetLane = kInvalidLane;
            state.laneChangeProgress = 0.0f;
            vehicle.m_laneNumber = target.laneNumber;
            // Re-anchor the lateral controller on the new centre line.
            float arc = 0.0f;
            const float signedOffset = ProjectOntoLane(state.lane, state.position, &arc);
            state.distanceAlong = ClampValue(arc, 0.0f, target.length);
            vehicle.m_lateralError = signedOffset;
            vehicle.m_lateralRate = 0.0f;
        }
        return;
    }

    // A lane change is only worthwhile when a slow leader blocks the vehicle.
    if (!leader.valid) {
        return;
    }
    if (leader.gap > m_tuning.laneChangeTriggerGap) {
        return;
    }
    if (state.speed < m_tuning.laneChangeMinSpeed) {
        return;
    }
    if (leader.speed > state.desiredSpeed * m_tuning.laneChangeLeaderSpeedRatio) {
        return;
    }
    const TrafficLane& info = m_lanes[state.lane];
    if (info.groupMembers.size() < 2) {
        return;
    }
    const float distanceToEnd = info.length - state.distanceAlong;
    const float fraction = info.length > kTrafficEpsilon
                               ? ClampValue(state.distanceAlong / info.length, 0.0f, 1.0f)
                               : 0.0f;
    for (std::uint32_t candidate : info.groupMembers) {
        if (candidate == state.lane) {
            continue;
        }
        if (!IsLaneClear(candidate, state.distanceAlong,
                         m_tuning.laneChangeTargetClearDistance)) {
            continue;
        }
        const float separation = Absf(LaneSeparation(state.lane, candidate, fraction));
        if (separation < m_tuning.laneChangeMinSeparation) {
            continue;  // the lanes are not really separated, nothing to gain
        }
        const float duration = ClampValue(separation / 2.5f, m_tuning.laneChangeMinDuration,
                                          m_tuning.laneChangeMaxDuration);
        if (distanceToEnd < duration * std::max(1.0f, state.speed) + 5.0f) {
            continue;  // not enough room before the junction
        }
        vehicle.m_changeDuration = duration;
        state.laneChanging = true;
        state.targetLane = candidate;
        state.laneChangeProgress = 0.0f;
        state.mode = TrafficVehicleMode::LaneChange;
        break;
    }
}

void TrafficNetwork::UpdateVehicle(TrafficVehicle& vehicle, float deltaSeconds) {
    TrafficVehicleState& state = vehicle.m_state;
    if (state.lane >= m_lanes.size()) {
        return;
    }

    const LeaderInfo leader = FindLeader(vehicle);
    state.gapToLeader = leader.gap;

    // The lane change may switch the lane, so it runs before the geometry of
    // this step is evaluated.
    UpdateLaneChange(vehicle, leader);
    if (state.lane >= m_lanes.size()) {
        return;
    }

    const TrafficLane& info = m_lanes[state.lane];
    if (info.points.size() < 2 || info.length <= kTrafficEpsilon) {
        state.speed = 0.0f;
        return;
    }

    // --- speed target ----------------------------------------------------------
    float speedLimit = std::min(vehicle.m_cruiseSpeed, info.speedLimit);
    const float distanceToEnd = info.length - state.distanceAlong;
    const std::uint32_t nextLane = ChooseSuccessor(vehicle, state.lane);
    if (nextLane != kInvalidLane) {
        const float nextLimit = m_lanes[nextLane].speedLimit;
        const float allowed =
            std::sqrt(nextLimit * nextLimit +
                      2.0f * m_tuning.comfortableDeceleration * std::max(0.0f, distanceToEnd));
        speedLimit = std::min(speedLimit, allowed);
    }
    speedLimit = std::max(0.0f, speedLimit);

    // --- intersection reservation ------------------------------------------------
    bool mustYield = false;
    // Distance from the vehicle to the stop line of the junction ahead.
    float stopDistance = 0.0f;
    if (info.endIntersection != kInvalidLane) {
        const std::uint32_t wanted = info.endIntersection;
        state.intersection = wanted;
        stopDistance = std::max(0.0f, distanceToEnd - m_tuning.intersectionStopOffset);
        if (distanceToEnd <= m_tuning.intersectionApproachDistance) {
            if (vehicle.m_requestedIntersection != wanted &&
                vehicle.m_requestedIntersection != kInvalidLane) {
                // The route changed: drop the stale request.
                vehicle.m_requestedIntersection = kInvalidLane;
            }
            if (vehicle.m_requestedIntersection == kInvalidLane &&
                vehicle.m_heldIntersection == kInvalidLane) {
                (void)RequestReservation(wanted, vehicle.m_id);
            }
        }
        if (vehicle.m_heldIntersection == wanted) {
            state.hasReservation = true;
            vehicle.m_reservationHoldTime += deltaSeconds;
        } else {
            mustYield = true;
        }
    } else if (info.movement) {
        state.intersection = info.intersection;
        state.hasReservation = HasReservation(vehicle.m_id);
        if (state.hasReservation) {
            vehicle.m_reservationHoldTime += deltaSeconds;
        }
    } else {
        state.intersection = kInvalidLane;
        state.hasReservation = false;
        if (vehicle.m_requestedIntersection != kInvalidLane) {
            // The junction was passed without the reservation (the vehicle
            // changed its route): drop the stale request.
            vehicle.m_requestedIntersection = kInvalidLane;
        }
    }

    // --- longitudinal acceleration (IDM-like) -------------------------------------
    float acceleration = 0.0f;
    const float freeTerm = 1.0f - std::pow(state.speed / std::max(0.5f, speedLimit), 4.0f);
    if (leader.valid && leader.gap < m_tuning.carFollowingLookAhead) {
        const float gap = std::max(0.05f, leader.gap - m_tuning.vehicleLength);
        const float desiredGap =
            m_tuning.minimumGap + m_tuning.timeHeadway * state.speed +
            state.speed * (state.speed - leader.speed) /
                (2.0f * std::sqrt(m_tuning.acceleration * m_tuning.comfortableDeceleration));
        const float interaction = std::pow(desiredGap / gap, 2.0f);
        acceleration = m_tuning.acceleration * (freeTerm - interaction);
    } else {
        acceleration = m_tuning.acceleration * freeTerm;
    }
    if (mustYield) {
        // Brake so that the vehicle comes to a stand on the stop line.
        const float stopSpeed =
            0.85f * std::sqrt(2.0f * m_tuning.emergencyDeceleration * stopDistance);
        if (stopSpeed < state.speed) {
            acceleration = std::min(acceleration, (stopSpeed - state.speed) / deltaSeconds);
        }
    }
    acceleration = ClampValue(acceleration, -m_tuning.emergencyDeceleration, m_tuning.acceleration);
    state.acceleration = acceleration;
    state.speed = std::max(0.0f, state.speed + acceleration * deltaSeconds);
    state.speed = std::min(state.speed, info.speedLimit);
    state.desiredSpeed = speedLimit;

    if (leader.valid && leader.gap < m_tuning.hardMinimumGap + m_tuning.vehicleLength) {
        state.mode = TrafficVehicleMode::FollowGap;
    } else if (mustYield) {
        state.mode = TrafficVehicleMode::YieldIntersection;
    } else if (state.laneChanging) {
        state.mode = TrafficVehicleMode::LaneChange;
    } else if (state.speed < 0.05f) {
        state.mode = TrafficVehicleMode::Stopped;
    } else {
        state.mode = TrafficVehicleMode::Cruise;
    }

    // --- longitudinal advance --------------------------------------------------------
    float advance = state.speed * deltaSeconds;
    if (leader.valid) {
        const float maxAdvance = leader.gap - m_tuning.vehicleLength - m_tuning.hardMinimumGap;
        if (maxAdvance < advance) {
            advance = std::max(0.0f, maxAdvance);
            state.speed = std::min(state.speed, advance / std::max(deltaSeconds, 1.0e-4f));
        }
    }
    if (mustYield) {
        // The vehicle may advance at most up to its stop line; the distance
        // shrinks as the vehicle approaches and becomes zero on the line.
        if (stopDistance < advance) {
            advance = std::max(0.0f, stopDistance);
            state.speed = std::min(state.speed, advance / std::max(deltaSeconds, 1.0e-4f));
        }
    }
    state.distanceAlong += advance;

    // --- lane transition ---------------------------------------------------------------
    if (state.distanceAlong >= info.length) {
        if (nextLane == kInvalidLane) {
            // Dead end (a road that leaves the map): stop short of the end so
            // that the vehicle keeps its own lane corridor and does not block
            // the neighbouring lanes.
            state.distanceAlong =
                std::max(0.0f, info.length - m_tuning.laneMergeDistance);
            state.speed = 0.0f;
        } else {
            const bool wasMovement = info.movement;
            state.lane = nextLane;
            state.distanceAlong -= info.length;
            const TrafficLane& next = m_lanes[nextLane];
            state.laneNumber = next.laneNumber;
            if (!next.movement) {
                vehicle.m_laneNumber = next.laneNumber;
            }
            state.speed = std::min(state.speed, next.speedLimit);
            state.laneChanging = false;
            state.targetLane = kInvalidLane;
            state.laneChangeProgress = 0.0f;
            vehicle.m_lateralRate = 0.0f;
            if (wasMovement) {
                // The junction body is left behind: keep the reservation until
                // the vehicle has physically cleared the junction.
                vehicle.m_releaseIntersection = info.intersection;
                vehicle.m_releaseCenter = m_intersections[info.intersection].center;
                vehicle.m_releaseRadius = m_intersections[info.intersection].radius;
            }
        }
    }

    // --- lateral controller ----------------------------------------------------------------
    const Vector3 tangent = LaneTangent(state.lane, state.distanceAlong);
    const float curvature = LaneCurvature(state.lane, state.distanceAlong);
    const Vector3 right = RightNormal(tangent);
    const float lateralAcceleration =
        -m_tuning.lateralStiffness * vehicle.m_lateralError -
        m_tuning.lateralDamping * vehicle.m_lateralRate + vehicle.m_camber -
        m_tuning.centrifugalResidual * state.speed * state.speed * curvature;
    vehicle.m_lateralRate +=
        ClampValue(lateralAcceleration, -m_tuning.maxLateralAcceleration,
                   m_tuning.maxLateralAcceleration) * deltaSeconds;
    vehicle.m_lateralError += vehicle.m_lateralRate * deltaSeconds;
    vehicle.m_lateralError = ClampValue(vehicle.m_lateralError, -4.0f, 4.0f);

    state.position = ReferencePoint(vehicle, state.distanceAlong) + right * vehicle.m_lateralError;
    state.lateralError = vehicle.m_lateralError;
    state.yaw = YawFromDirectionXZ(tangent);
    state.forward = DirectionFromYawXZ(state.yaw);

    // --- intersection release ------------------------------------------------------
    // The reservation is held until the vehicle has physically cleared the
    // junction, so that crossing traffic cannot be hit by the vehicle that
    // just left the junction body.
    if (vehicle.m_releaseIntersection != kInvalidLane) {
        const float distance = Length(state.position - vehicle.m_releaseCenter);
        if (distance > vehicle.m_releaseRadius + m_tuning.intersectionClearDistance) {
            ReleaseReservation(vehicle.m_id);
            vehicle.m_releaseIntersection = kInvalidLane;
        }
    }
}

TrafficVehicle* TrafficNetwork::FindVehicle(std::uint32_t id) noexcept {
    for (TrafficVehicle& vehicle : m_vehicles) {
        if (vehicle.m_id == id) {
            return &vehicle;
        }
    }
    return nullptr;
}

const TrafficVehicle* TrafficNetwork::FindVehicle(std::uint32_t id) const noexcept {
    for (const TrafficVehicle& vehicle : m_vehicles) {
        if (vehicle.m_id == id) {
            return &vehicle;
        }
    }
    return nullptr;
}

} // namespace ag3d::ai::v22

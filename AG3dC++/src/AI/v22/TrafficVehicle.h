// =============================================================================
// TrafficVehicle.h
//
// AG3D v22 — deterministic lane-following traffic vehicles.
//
// The agent consumes the lane graph produced by the PCG city generator
// (ag3d::pcg::RoadGraph / TrafficLaneSpline / TrafficLaneNode). It is a
// pure simulation module: no renderer, editor, physics or audio dependency.
//
// Model
// -----
//   * Lane constrained kinematics ("rails"): the longitudinal coordinate is
//     integrated along a lane spline, the heading is produced by a pure
//     pursuit look-ahead towards the tracked path. The lateral deviation from
//     the tracked path is therefore structurally bounded (see LateralError).
//   * Longitudinal control: IDM-ish car following (time headway + safe
//     braking distance) against the nearest leader on the same lane route.
//   * Intersections: a per-intersection FIFO reservation table. Only one
//     vehicle may occupy an intersection at a time; the others queue at the
//     stop line.
//   * Lane change: a lane change is requested when a slow leader blocks the
//     vehicle; the vehicle blends laterally towards a parallel lane of the
//     same segment (same from/to node pair).
//   * Determinism: no wall-clock time, no floating point accumulation order
//     that depends on hashing, fixed timestep with a bounded substep count,
//     per-vehicle seed derived from the network seed and the vehicle id.
//
// Units: metres, seconds, radians. World space is XZ (Y up).
// =============================================================================

#pragma once

#include "../../PCG/CityRoadGridGenerator.h"
#include "../AIMath.h"

#include <array>
#include <cstdint>
#include <limits>
#include <vector>

namespace ag3d::ai::v22 {

using LaneGraph = ag3d::pcg::RoadGraph;
using LaneSpline = ag3d::pcg::TrafficLaneSpline;
using LaneNode = ag3d::pcg::TrafficLaneNode;
using RoadType = ag3d::pcg::CityRoadType;

inline constexpr std::uint32_t kInvalidLane = 0xFFFFFFFFu;
inline constexpr std::uint32_t kInvalidVehicle = 0xFFFFFFFFu;
inline constexpr float kTrafficEpsilon = 1.0e-6f;

// Deterministic value hash in [0,1). Used for per-vehicle parameter
// derivation so that a vehicle always behaves identically for a given
// (network seed, vehicle id) pair.
[[nodiscard]] inline float Hash01(std::uint32_t value,
                                  std::uint32_t seed) noexcept {
    std::uint32_t h = seed ^ 0x9E3779B9u;
    h ^= value + 0x9E3779B9uu + (h << 6u) + (h >> 2u);
    h ^= h >> 15u;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12u;
    h *= 0x297A2D39u;
    h ^= h >> 15u;
    return static_cast<float>(h >> 8u) * (1.0f / 16777216.0f);
}

// Plain tuning data. All fields are public so an editor/ImGui front-end can
// expose them directly.
struct TrafficTuning {
    // --- integration -------------------------------------------------------
    float fixedTimeStep = 1.0f / 60.0f;
    int maxSubStepsPerStep = 8;

    // --- vehicle geometry --------------------------------------------------
    float vehicleLength = 4.5f;
    float vehicleWidth = 1.9f;
    float laneWidth = 3.5f;

    // --- longitudinal ------------------------------------------------------
    float defaultSpeedLimit = 12.0f;
    // Indexed by ag3d::pcg::CityRoadType:
    // Avenue, Street, Alley, Highway, Ramp, Promenade.
    std::array<float, 6> roadTypeSpeedLimits{
        16.0f, 12.0f, 7.0f, 25.0f, 10.0f, 0.0f};
    float acceleration = 3.0f;
    float comfortableDeceleration = 6.0f;
    float emergencyDeceleration = 10.0f;

    // --- car following -----------------------------------------------------
    float minimumGap = 6.0f;           // bumper to bumper
    float timeHeadway = 1.5f;          // seconds
    float carFollowingLookAhead = 80.0f;

    // --- lateral -----------------------------------------------------------
    float lookAheadDistance = 10.0f;
    float steeringGain = 1.2f;
    float maxSteeringRadians = 0.55f;
    float corneringSpeedLoss = 0.45f;

    // --- intersections -----------------------------------------------------
    float intersectionApproachDistance = 24.0f;
    float intersectionStopOffset = 2.5f;
    float intersectionClearDistance = 5.0f;

    // --- lane change -------------------------------------------------------
    bool enableLaneChanges = true;
    float laneChangeCooldown = 4.0f;
    float laneChangeDuration = 1.6f;
    float laneChangeTriggerGap = 25.0f;
    float laneChangeTriggerSpeedRatio = 0.7f;
    float laneChangeTargetClearDistance = 25.0f;
};

enum class TrafficVehicleMode : std::uint8_t {
    Cruise = 0,
    FollowGap = 1,
    YieldIntersection = 2,
    ChangeLane = 3,
    Stopped = 4,
};

struct TrafficVehicleState {
    Vector3 position{};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    float speed = 0.0f;
    float desiredSpeed = 0.0f;
    float distanceAlong = 0.0f;   // metres from the start of the current lane
    float progress = 0.0f;        // 0..1 along the current lane
    float lateralError = 0.0f;    // deviation from the tracked reference path
    float acceleration = 0.0f;
    std::uint32_t splineIndex = kInvalidLane;
    std::uint32_t laneIndex = 0;
    std::uint32_t reservedIntersection = kInvalidLane;
    bool laneChanging = false;
    TrafficVehicleMode mode = TrafficVehicleMode::Cruise;
};

// A single lane sample: world position plus the unit tangent and the
// right-hand normal (PCG convention: right = (tangent.z, -tangent.x)).
struct TrafficLaneSample {
    Vector3 position{};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    Vector3 right{1.0f, 0.0f, 0.0f};
    float length = 0.0f;
    bool valid = false;
};

class TrafficNetwork;

class TrafficVehicle final {
public:
    TrafficVehicle() = default;
    TrafficVehicle(std::uint32_t id,
                   TrafficNetwork* network,
                   std::uint32_t splineIndex,
                   float distanceAlong,
                   float desiredSpeed,
                   std::uint32_t seed);

    // Advances the vehicle by one (sub)step. The network drives the vehicles
    // in ascending id order so that the result never depends on allocation
    // order or on floating point summation of unordered containers.
    void Step(float deltaSeconds);

    [[nodiscard]] std::uint32_t Id() const noexcept { return m_id; }
    [[nodiscard]] TrafficNetwork* Network() const noexcept { return m_network; }
    [[nodiscard]] std::uint32_t Seed() const noexcept { return m_seed; }
    [[nodiscard]] const TrafficVehicleState& State() const noexcept { return m_state; }
    [[nodiscard]] TrafficVehicleState& MutableState() noexcept { return m_state; }

    // Perpendicular deviation from the tracked reference path. For a vehicle
    // that is not changing lanes this is the distance to the lane centre
    // line; while changing lanes it is the distance to the blended lane
    // change trajectory (which is a legal path as well).
    [[nodiscard]] float LateralError() const noexcept;

    // Distance to the closest lane polyline of the whole graph. Used to
    // verify that a vehicle never leaves the road corridor.
    [[nodiscard]] float DistanceToNearestLane() const noexcept;

    // Lane the vehicle is heading for (the target lane while changing).
    [[nodiscard]] std::uint32_t AssignedSpline() const noexcept;

private:
    std::uint32_t m_id = kInvalidVehicle;
    TrafficNetwork* m_network = nullptr;
    std::uint32_t m_seed = 0;
    std::uint32_t m_targetSpline = kInvalidLane;
    float m_laneBlend = 0.0f;
    float m_laneCooldown = 0.0f;
    TrafficVehicleState m_state{};
};

// Owns the lane graph snapshot, the vehicles and the intersection
// reservation table. The graph must outlive the network.
class TrafficNetwork final {
public:
    explicit TrafficNetwork(const LaneGraph& graph,
                             TrafficTuning tuning = {},
                             std::uint32_t seed = 0x9E3779B9u);

    [[nodiscard]] TrafficTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const TrafficTuning& Tuning() const noexcept { return m_tuning; }

    // Adds a vehicle on the given lane. `desiredSpeed` < 0 derives a
    // deterministic per-vehicle cruise speed from the network seed.
    [[nodiscard]] std::uint32_t AddVehicle(std::uint32_t splineIndex,
                                           float distanceAlong,
                                           float desiredSpeed = -1.0f);

    // Fixed timestep update. `deltaSeconds` is accumulated and consumed in
    // `fixedTimeStep` slices, at most `maxSubStepsPerStep` of them; any
    // remaining backlog is dropped so the simulation can never spiral.
    void Step(float deltaSeconds);
    void Reset();

    [[nodiscard]] const std::vector<TrafficVehicle>& Vehicles() const noexcept {
        return m_vehicles;
    }
    [[nodiscard]] TrafficVehicle* FindVehicle(std::uint32_t id) noexcept;
    [[nodiscard]] const TrafficVehicle* FindVehicle(std::uint32_t id) const noexcept;

    // --- lane queries ------------------------------------------------------
    [[nodiscard]] bool LaneValid(std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] float LaneLength(std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] TrafficLaneSample SampleLane(std::uint32_t splineIndex,
                                               float distance) const noexcept;
    [[nodiscard]] std::uint32_t NextSpline(std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] const std::vector<std::uint32_t>& ParallelLanes(
        std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] float SpeedLimit(std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] std::uint32_t LaneIndexOf(std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] std::uint32_t SplineStartNode(std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] std::uint32_t SplineEndNode(std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] std::uint32_t IntersectionOfNode(std::uint32_t nodeIndex) const noexcept;
    [[nodiscard]] bool IsMovementSpline(std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] float DistanceToLane(std::uint32_t splineIndex,
                                       const Vector3& point) const noexcept;
    [[nodiscard]] float DistanceToNearestLane(const Vector3& point) const noexcept;

    // --- reservations ------------------------------------------------------
    // Queues the vehicle for the intersection. Returns true when the vehicle
    // owns the intersection right after the call.
    [[nodiscard]] bool RequestReservation(std::uint32_t intersectionIndex,
                                          std::uint32_t vehicleId);
    [[nodiscard]] bool HasReservation(std::uint32_t vehicleId) const noexcept;
    [[nodiscard]] std::uint32_t ReservationOf(std::uint32_t vehicleId) const noexcept;
    [[nodiscard]] std::uint32_t ReservationOwner(
        std::uint32_t intersectionIndex) const noexcept;
    void ReleaseReservation(std::uint32_t vehicleId) noexcept;

    // --- car following -----------------------------------------------------
    struct LeaderInfo {
        bool valid = false;
        float gap = std::numeric_limits<float>::infinity();  // centre to centre
        float speed = 0.0f;
        std::uint32_t id = kInvalidVehicle;
    };
    [[nodiscard]] LeaderInfo FindLeader(const TrafficVehicle& vehicle) const noexcept;

    // Distance from `from` to `to` measured along the lane chain. Negative
    // when `to` is behind `from`.
    [[nodiscard]] float RouteDistance(const TrafficVehicle& from,
                                      const TrafficVehicle& to) const noexcept;

private:
    struct LaneCache {
        std::vector<float> cumulative;  // arc length at each control point
        float length = 0.0f;
        bool valid = false;
    };

    void Rebuild();
    void SubStep(float deltaSeconds);
    void UpdateReservations();
    [[nodiscard]] float DistanceToPolyline(std::uint32_t splineIndex,
                                           const Vector3& point) const noexcept;

    const LaneGraph* m_graph = nullptr;
    TrafficTuning m_tuning{};
    std::uint32_t m_seed = 0x9E3779B9u;
    DeterministicRng m_rng{0x9E3779B9u};

    std::vector<LaneCache> m_lanes;
    std::vector<std::vector<std::uint32_t>> m_outgoing;   // node -> splines
    std::vector<std::vector<std::uint32_t>> m_parallel;   // spline -> parallels
    std::vector<std::uint32_t> m_nextSpline;
    std::vector<std::uint32_t> m_nodeIntersection;
    std::vector<std::uint8_t> m_splineTurn;               // 0 none,1 straight,2 left,3 right

    std::vector<std::uint32_t> m_intersectionOwner;
    std::vector<std::vector<std::uint32_t>> m_intersectionQueue;

    std::vector<TrafficVehicle> m_vehicles;
    std::uint32_t m_nextVehicleId = 1;
    float m_accumulator = 0.0f;
};

} // namespace ag3d::ai::v22

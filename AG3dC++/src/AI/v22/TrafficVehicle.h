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
//   * Lane constrained motion. The longitudinal coordinate is integrated along
//     a lane spline; the lateral offset is a first order controller state
//     (spring + damper) that rejects a small deterministic per-vehicle
//     disturbance. The reported lateral error is therefore a real, non
//     trivial quantity that the test-suite bounds.
//   * Speed control: per-road-type speed limits, curvature based cornering
//     limit and an IDM-like car following rule (time headway + safe braking
//     distance) against the nearest leader on the same route.
//   * Intersections: a per-intersection FIFO reservation table. Only the
//     owner of an intersection may cross its stop line, therefore two
//     vehicles can never occupy the same intersection body.
//   * Lane change: when a slow leader blocks a vehicle, the vehicle may
//     switch to a free parallel lane of the same lane group while it blends
//     laterally over `laneChangeDuration` seconds.
//   * Determinism: no wall-clock time, fixed timestep with a bounded substep
//     count, per-vehicle seed derived from the network seed and the vehicle
//     id, and every iteration order is explicit (vectors, ascending ids).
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

// Plain tuning data. All fields are public so an editor front-end can bind
// them directly without any translation layer.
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
    float curveLateralAcceleration = 3.5f;  // used for the cornering limit

    // --- car following -----------------------------------------------------
    float minimumGap = 6.0f;    // bumper to bumper
    float timeHeadway = 1.5f;   // seconds
    float carFollowingLookAhead = 90.0f;

    // --- lateral controller ------------------------------------------------
    float lateralStiffness = 4.0f;       // spring term [1/s^2]
    float lateralDamping = 2.6f;         // damper term [1/s]
    float lateralDisturbance = 0.45f;    // max disturbance [m/s^2]
    float maxLateralAcceleration = 4.0f; // clamp [m/s^2]

    // --- intersections -----------------------------------------------------
    float intersectionApproachDistance = 26.0f;
    float intersectionStopOffset = 3.0f;
    float intersectionClearDistance = 6.0f;

    // --- lane change -------------------------------------------------------
    bool enableLaneChanges = true;
    float laneChangeCooldown = 6.0f;
    float laneChangeDuration = 2.0f;
    float laneChangeTriggerGap = 26.0f;
    float laneChangeTriggerSpeedRatio = 0.6f;
    float laneChangeTargetClearDistance = 30.0f;
};

enum class TrafficVehicleMode : std::uint8_t {
    Cruise = 0,
    FollowGap = 1,
    YieldIntersection = 2,
    LaneChange = 3,
    Stopped = 4,
};

struct TrafficVehicleState {
    Vector3 position{};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    float speed = 0.0f;
    float desiredSpeed = 0.0f;
    float distanceAlong = 0.0f;  // arc length along the current lane
    float laneOffset = 0.0f;     // signed offset from the lane centre line
    float lateralError = 0.0f;   // deviation from the tracked reference path
    float lateralVelocity = 0.0f;
    float leaderGap = std::numeric_limits<float>::infinity();
    std::uint32_t lane = kInvalidLane;      // index into TrafficNetwork lanes
    std::uint32_t spline = kInvalidLane;    // pcg traffic lane spline index
    std::uint32_t laneNumber = 0;           // lane index inside the group
    std::uint32_t heldIntersection = kInvalidLane;
    std::uint32_t requestedIntersection = kInvalidLane;
    bool laneChanging = false;
    bool deadEnd = false;
    TrafficVehicleMode mode = TrafficVehicleMode::Cruise;
};

// A lane of the traffic network: the pcg spline plus the derived arc length
// table and the topological links used for routing.
struct TrafficLane {
    std::uint32_t splineIndex = kInvalidLane;
    std::uint32_t fromNode = kInvalidLane;
    std::uint32_t toNode = kInvalidLane;
    std::uint32_t laneNumber = 0;
    std::uint32_t group = kInvalidLane;          // parallel lane group id
    std::uint32_t intersection = kInvalidLane;    // intersection crossed by the lane
    std::uint32_t endIntersection = kInvalidLane; // intersection located at toNode
    bool turn = false;
    // 0 straight, 1 right, 2 left, 3 u-turn (derived from the spline shape).
    std::uint8_t turnKind = 0;
    ag3d::pcg::CityRoadType roadType = ag3d::pcg::CityRoadType::Street;
    float speedLimit = 12.0f;
    float length = 0.0f;
    std::vector<Vector3> points;
    std::vector<float> cumulative;
    std::vector<std::uint32_t> successors;
    std::vector<std::uint32_t> groupMembers;
};

// An intersection of the traffic network, derived from the pcg lane nodes.
struct TrafficIntersection {
    std::uint32_t index = kInvalidLane;
    Vector3 center{};
    float radius = 0.0f;
    std::vector<std::uint32_t> nodeIndices;
};

class TrafficNetwork;

class TrafficVehicle final {
public:
    TrafficVehicle() = default;
    TrafficVehicle(std::uint32_t id,
                   TrafficNetwork* network,
                   std::uint32_t lane,
                   float distanceAlong,
                   float cruiseSpeed,
                   std::uint32_t seed);

    // Advances the vehicle by one fixed step. The network drives the vehicles
    // in ascending id order so that the result never depends on allocation
    // order or on unordered container iteration.
    void Step(float deltaSeconds);

    [[nodiscard]] std::uint32_t Id() const noexcept { return m_id; }
    [[nodiscard]] TrafficNetwork* Network() const noexcept { return m_network; }
    [[nodiscard]] std::uint32_t Seed() const noexcept { return m_seed; }
    [[nodiscard]] const TrafficVehicleState& State() const noexcept { return m_state; }
    [[nodiscard]] TrafficVehicleState& MutableState() noexcept { return m_state; }

    // Deviation from the tracked reference path. While a lane change is
    // running the reference path is the lane change trajectory, otherwise it
    // is the centre line of the current lane.
    [[nodiscard]] float LateralError() const noexcept { return m_state.lateralError; }

    // Distance from the vehicle to the closest lane centre line of the whole
    // network (used to verify that a vehicle stays inside the road).
    [[nodiscard]] float DistanceToNearestLane() const noexcept;

    // Lane the vehicle is heading for (the target lane during a change).
    [[nodiscard]] std::uint32_t AssignedLane() const noexcept {
        return m_state.laneChanging ? m_changeTargetLane : m_state.lane;
    }

    [[nodiscard]] float CruiseSpeed() const noexcept { return m_cruiseSpeed; }

private:
    friend class TrafficNetwork;

    std::uint32_t m_id = kInvalidVehicle;
    TrafficNetwork* m_network = nullptr;
    std::uint32_t m_seed = 0;
    float m_cruiseSpeed = 0.0f;
    float m_disturbance = 0.0f;       // signed lateral disturbance [m/s^2]
    float m_changeDelta = 0.0f;       // signed lateral offset of the target lane
    float m_changeProgress = 0.0f;    // 0..1
    float m_changeCooldown = 0.0f;
    std::uint32_t m_changeTargetLane = kInvalidLane;
    DeterministicRng m_rng{0x9E3779B9u};
    TrafficVehicleState m_state{};
};

// Owns the lane graph snapshot, the vehicles and the intersection
// reservation table. The referenced graph must outlive the network.
class TrafficNetwork final {
public:
    explicit TrafficNetwork(const ag3d::pcg::RoadGraph& graph,
                             TrafficTuning tuning = {},
                             std::uint32_t seed = 0x9E3779B9u);

    [[nodiscard]] TrafficTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const TrafficTuning& Tuning() const noexcept { return m_tuning; }
    [[nodiscard]] std::uint32_t Seed() const noexcept { return m_seed; }

    // Adds a vehicle on the given lane. `cruiseSpeed` < 0 derives a
    // deterministic per-vehicle cruise speed from the network seed.
    [[nodiscard]] std::uint32_t AddVehicle(std::uint32_t lane,
                                           float distanceAlong,
                                           float cruiseSpeed = -1.0f,
                                           std::uint32_t seed = 0xFFFFFFFFu);

    // Fixed timestep update. `deltaSeconds` is accumulated and consumed in
    // `fixedTimeStep` slices, at most `maxSubStepsPerStep` of them; a
    // remaining backlog is dropped so the simulation can never spiral.
    void Step(float deltaSeconds);
    void Reset();

    [[nodiscard]] const std::vector<TrafficVehicle>& Vehicles() const noexcept {
        return m_vehicles;
    }
    [[nodiscard]] std::size_t VehicleCount() const noexcept { return m_vehicles.size(); }
    [[nodiscard]] TrafficVehicle* FindVehicle(std::uint32_t id) noexcept;
    [[nodiscard]] const TrafficVehicle* FindVehicle(std::uint32_t id) const noexcept;

    // --- graph queries -----------------------------------------------------
    [[nodiscard]] std::size_t LaneCount() const noexcept { return m_lanes.size(); }
    [[nodiscard]] const TrafficLane& Lane(std::uint32_t lane) const {
        return m_lanes[lane];
    }
    [[nodiscard]] std::uint32_t LaneIndexOfSpline(std::uint32_t splineIndex) const noexcept;
    [[nodiscard]] Vector3 LanePoint(std::uint32_t lane, float distance) const noexcept;
    [[nodiscard]] Vector3 LaneTangent(std::uint32_t lane, float distance) const noexcept;
    [[nodiscard]] Vector3 LaneRight(std::uint32_t lane, float distance) const noexcept;
    [[nodiscard]] float LaneLength(std::uint32_t lane) const noexcept;
    // Projects a point onto a lane. Returns the signed lateral offset and
    // writes the arc length of the projection into `outDistance`.
    [[nodiscard]] float ProjectOntoLane(std::uint32_t lane,
                                        const Vector3& point,
                                        float* outDistance = nullptr) const noexcept;
    [[nodiscard]] float DistanceToLane(std::uint32_t lane,
                                       const Vector3& point) const noexcept;
    [[nodiscard]] float DistanceToNearestLane(const Vector3& point) const noexcept;
    [[nodiscard]] std::size_t IntersectionCount() const noexcept {
        return m_intersections.size();
    }
    [[nodiscard]] const TrafficIntersection& Intersection(std::uint32_t index) const {
        return m_intersections[index];
    }
    [[nodiscard]] std::uint32_t IntersectionOfNode(std::uint32_t nodeIndex) const noexcept;
    // True when the given lane is a turn (intersection body) lane.
    [[nodiscard]] bool IsIntersectionBody(std::uint32_t lane) const noexcept;

    // --- reservations ------------------------------------------------------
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
        bool sameLane = false;
        float gap = std::numeric_limits<float>::infinity();  // centre to centre
        float speed = 0.0f;
        float distanceAlong = 0.0f;
        std::uint32_t id = kInvalidVehicle;
    };
    [[nodiscard]] LeaderInfo FindLeader(const TrafficVehicle& vehicle) const noexcept;

private:
    friend class TrafficVehicle;

    void Rebuild();
    void SubStep(float deltaSeconds);
    void UpdateVehicle(TrafficVehicle& vehicle, float deltaSeconds);
    void UpdateReservations();
    [[nodiscard]] std::uint32_t ChooseSuccessor(const TrafficVehicle& vehicle,
                                                std::uint32_t lane) const noexcept;
    [[nodiscard]] float CurveSpeedLimit(const TrafficVehicle& vehicle,
                                        std::uint32_t lane) const noexcept;
    [[nodiscard]] float RouteDistanceAhead(const TrafficVehicle& from,
                                            const TrafficVehicle& to) const noexcept;
    [[nodiscard]] bool IsLaneClear(std::uint32_t lane,
                                   float aroundDistance,
                                   float clearance) const noexcept;

    const ag3d::pcg::RoadGraph* m_graph = nullptr;
    TrafficTuning m_tuning{};
    std::uint32_t m_seed = 0x9E3779B9u;

    std::vector<TrafficLane> m_lanes;
    std::vector<TrafficIntersection> m_intersections;
    std::vector<std::vector<std::uint32_t>> m_groups;

    std::vector<std::uint32_t> m_intersectionOwner;
    std::vector<std::vector<std::uint32_t>> m_intersectionQueue;

    std::vector<TrafficVehicle> m_vehicles;
    std::uint32_t m_nextVehicleId = 1;
    float m_accumulator = 0.0f;
};

} // namespace ag3d::ai::v22

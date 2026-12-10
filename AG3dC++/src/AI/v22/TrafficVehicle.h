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
//   * Lane constrained motion. The vehicle state is (lane, arc length along
//     the lane, lateral error, lateral error rate, yaw, speed). A lateral
//     controller (spring + damper) tracks the centre line of the lane the
//     vehicle occupies. The reported lateral error is the genuine cross track
//     error of that controller: it is perturbed by the centrifugal load of a
//     corner and by a per-vehicle road camber bias, so it is a real, non
//     trivial quantity instead of a by-product of the state representation.
//   * Speed control: per-road-type speed limits, a curvature based cornering
//     limit, an IDM-like car following rule (time headway + safe braking
//     distance) against the nearest leader on the same route and a stop line
//     in front of an intersection the vehicle does not own yet.
//   * Intersections: a per-intersection reservation table. Only the owner of
//     an intersection may enter it, therefore two vehicles can never occupy
//     the same intersection body at the same time.
//   * Lane change: when a slow leader blocks a vehicle, the vehicle may
//     switch to a free parallel lane of the same lane group while it blends
//     laterally over a configurable distance.
//   * Determinism: no wall-clock time, fixed timestep with a bounded substep
//     count, a per-vehicle seed derived from the network seed and the
//     vehicle id, and every iteration order is explicit (vectors, ascending
//     vehicle ids).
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
    h ^= value + 0x9E3779B9u + (h << 6u) + (h >> 2u);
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
    float laneWidth = 3.0f;
    // Distance between two parallel lanes of the same road segment.
    float laneSpacing = 3.0f;
    // Length over which parallel lanes fan out from / merge into their
    // shared junction port.
    float laneMergeDistance = 10.0f;

    // --- longitudinal ------------------------------------------------------
    float defaultSpeedLimit = 12.0f;
    // Indexed by ag3d::pcg::CityRoadType:
    // Avenue, Street, Alley, Highway, Ramp, Promenade.
    std::array<float, 6> roadTypeSpeedLimits{
        16.0f, 12.0f, 7.0f, 25.0f, 10.0f, 4.0f};
    float acceleration = 3.0f;
    float comfortableDeceleration = 6.0f;
    float emergencyDeceleration = 10.0f;
    float corneringLateralAcceleration = 3.0f;  // used for the corner limit

    // --- car following -----------------------------------------------------
    float minimumGap = 6.0f;    // bumper to bumper
    float timeHeadway = 1.5f;   // seconds
    float carFollowingLookAhead = 120.0f;
    float hardMinimumGap = 2.0f;  // never get closer than this

    // --- lateral controller ------------------------------------------------
    float lateralStiffness = 6.0f;     // spring term [1/s^2]
    float lateralDamping = 4.0f;       // damper term [1/s]
    float maxLateralAcceleration = 6.0f;
    float centrifugalResidual = 0.02f; // uncompensated share of v^2 * kappa
    float camberAcceleration = 0.15f;  // per-vehicle road camber [m/s^2]

    // --- intersections -----------------------------------------------------
    float intersectionApproachDistance = 26.0f;
    // Distance of the stop line in front of the junction. It has to be at
    // least `laneMergeDistance`, because the parallel lanes of an approach only
    // occupy their own corridor outside of the merge zone.
    float intersectionStopOffset = 12.0f;
    float intersectionClearDistance = 8.0f;
    // A vehicle that holds an intersection but is stuck behind queued traffic
    // hands the junction back after this many seconds.
    float intersectionHoldTimeout = 12.0f;

    // --- lane change -------------------------------------------------------
    bool enableLaneChanges = true;
    float laneChangeMinSpeed = 3.0f;      // do not change below this speed
    float laneChangeTriggerGap = 25.0f;   // leader closer than this
    float laneChangeLeaderSpeedRatio = 0.7f;
    float laneChangeMinDuration = 1.2f;   // [s]
    float laneChangeMaxDuration = 6.0f;   // [s]
    float laneChangeTargetClearDistance = 35.0f;
    float laneChangeMinSeparation = 1.0f;  // [m] lateral distance to be useful
};

enum class TrafficVehicleMode : std::uint8_t {
    Cruise = 0,
    FollowGap = 1,
    YieldIntersection = 2,
    LaneChange = 3,
    Stopped = 4,
};

enum class TrafficTurnKind : std::uint8_t {
    Straight = 0,
    Right = 1,
    Left = 2,
    UTurn = 3,
};

struct TrafficVehicleState {
    Vector3 position{};
    Vector3 forward{0.0f, 0.0f, 1.0f};
    float yaw = 0.0f;
    float speed = 0.0f;
    float desiredSpeed = 0.0f;
    float distanceAlong = 0.0f;   // arc length along the current lane
    float lateralError = 0.0f;    // signed cross track error vs the reference
    float gapToLeader = std::numeric_limits<float>::infinity();
    float acceleration = 0.0f;
    std::uint32_t lane = kInvalidLane;          // index into the network lanes
    std::uint32_t laneNumber = 0;               // lane index inside the group
    std::uint32_t targetLane = kInvalidLane;     // lane change target
    float laneChangeProgress = 0.0f;             // 0..1
    bool laneChanging = false;
    bool hasReservation = false;
    std::uint32_t intersection = kInvalidLane;   // intersection in front / inside
    TrafficVehicleMode mode = TrafficVehicleMode::Cruise;
};

// An intersection of the traffic network, derived from the pcg lane nodes.
struct TrafficIntersection {
    std::uint32_t index = kInvalidLane;       // local intersection id
    std::uint32_t sourceIndex = kInvalidLane; // index in the pcg grid
    Vector3 center{};
    float radius = 0.0f;
    std::vector<std::uint32_t> nodeIndices;
};

// A lane of the traffic network: the pcg spline plus the derived arc length
// table and the topological links used for routing.
struct TrafficLane {
    std::uint32_t splineIndex = kInvalidLane;
    std::uint32_t fromNode = kInvalidLane;
    std::uint32_t toNode = kInvalidLane;
    std::uint32_t laneNumber = 0;   // lane index inside the parallel group
    std::uint32_t group = kInvalidLane;  // parallel lane group id
    std::uint32_t groupIndex = 0;    // position inside the group
    std::uint32_t groupSize = 1;
    std::uint32_t intersection = kInvalidLane;      // intersection crossed by the lane
    std::uint32_t startIntersection = kInvalidLane; // intersection the lane leaves
    std::uint32_t endIntersection = kInvalidLane;   // intersection the lane enters
    bool movement = false;  // lane lives inside an intersection body
    bool turn = false;      // pcg "turn" flag (curved movement spline)
    TrafficTurnKind turnKind = TrafficTurnKind::Straight;
    ag3d::pcg::CityRoadType roadType = ag3d::pcg::CityRoadType::Street;
    float typeSpeedLimit = 12.0f;
    float speedLimit = 12.0f;   // type limit combined with the corner limit
    float maxCurvature = 0.0f;
    float length = 0.0f;
    std::vector<Vector3> points;
    std::vector<float> cumulative;
    std::vector<Vector3> tangents;
    std::vector<float> curvatures;
    std::vector<std::uint32_t> successors;
    std::vector<std::uint32_t> groupMembers;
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

    // Advances the vehicle by one fixed step using its network context. The
    // network normally drives the vehicles itself (see TrafficNetwork::Step)
    // in ascending id order so that the result never depends on allocation
    // order or on unordered container iteration.
    void Step(float deltaSeconds);

    [[nodiscard]] std::uint32_t Id() const noexcept { return m_id; }
    [[nodiscard]] TrafficNetwork* Network() const noexcept { return m_network; }
    [[nodiscard]] std::uint32_t Seed() const noexcept { return m_seed; }
    [[nodiscard]] const TrafficVehicleState& State() const noexcept { return m_state; }
    [[nodiscard]] TrafficVehicleState& MutableState() noexcept { return m_state; }

    // Signed cross track error of the lateral controller (metres, positive
    // when the vehicle sits to the right of the tracked reference path).
    [[nodiscard]] float LateralError() const noexcept { return m_state.lateralError; }

    // Distance from the vehicle to the closest lane centre line of the whole
    // network (used to verify that a vehicle stays inside the road).
    [[nodiscard]] float DistanceToNearestLane() const noexcept;

    // Lane the vehicle is heading for (the target lane during a change).
    [[nodiscard]] std::uint32_t AssignedLane() const noexcept {
        return m_state.laneChanging ? m_state.targetLane : m_state.lane;
    }

    [[nodiscard]] float CruiseSpeed() const noexcept { return m_cruiseSpeed; }

private:
    friend class TrafficNetwork;

    std::uint32_t m_id = kInvalidVehicle;
    TrafficNetwork* m_network = nullptr;
    std::uint32_t m_seed = 0;
    float m_cruiseSpeed = 0.0f;
    float m_camber = 0.0f;          // signed lateral bias [m/s^2]
    float m_lateralError = 0.0f;     // signed cross track error [m]
    float m_lateralRate = 0.0f;      // d(cross track error)/dt
    float m_changeDuration = 1.0f;
    float m_reservationHoldTime = 0.0f;  // seconds the junction is held
    Vector3 m_releaseCenter{};           // centre of the junction being left
    float m_releaseRadius = 0.0f;        // radius of the junction being left
    Vector3 m_previousPosition{};        // position before the last step
    std::uint32_t m_heldIntersection = kInvalidLane;     // owned junction
    std::uint32_t m_requestedIntersection = kInvalidLane; // queued junction
    std::uint32_t m_releaseIntersection = kInvalidLane;   // junction being left
    std::uint32_t m_laneNumber = 0;  // lane number continuity across junctions
    std::array<std::uint8_t, 3> m_turnPreference{
        static_cast<std::uint8_t>(TrafficTurnKind::Straight),
        static_cast<std::uint8_t>(TrafficTurnKind::Right),
        static_cast<std::uint8_t>(TrafficTurnKind::Left)};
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
    [[nodiscard]] float Time() const noexcept { return m_time; }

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
    [[nodiscard]] Vector3 LanePoint(std::uint32_t lane, float distance) const noexcept;
    [[nodiscard]] Vector3 LaneTangent(std::uint32_t lane, float distance) const noexcept;
    [[nodiscard]] Vector3 LaneRight(std::uint32_t lane, float distance) const noexcept;
    [[nodiscard]] float LaneLength(std::uint32_t lane) const noexcept;
    // Signed curvature of the lane at the given arc length (positive when
    // the lane turns to the right).
    [[nodiscard]] float LaneCurvature(std::uint32_t lane, float distance) const noexcept;
    // Lateral distance between two parallel lanes at a given arc fraction,
    // measured along the right normal of the reference lane.
    [[nodiscard]] float LaneSeparation(std::uint32_t fromLane,
                                        std::uint32_t toLane,
                                        float fraction) const noexcept;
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
    // Local intersection id of a pcg node (kInvalidLane for boundary nodes).
    [[nodiscard]] std::uint32_t IntersectionOfNode(std::uint32_t nodeIndex) const noexcept;
    // True when the given lane lives inside an intersection body.
    [[nodiscard]] bool IsIntersectionBody(std::uint32_t lane) const noexcept;
    // Successor lane for a vehicle that reached the end of `lane`.
    [[nodiscard]] std::uint32_t SuccessorOf(std::uint32_t lane,
                                            const TrafficVehicle& vehicle) const noexcept;

    // --- reservations ------------------------------------------------------
    // Asks for the right to enter an intersection. Returns true when the
    // vehicle owns the intersection and may cross the stop line.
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
        std::uint32_t id = kInvalidVehicle;
    };
    [[nodiscard]] LeaderInfo FindLeader(const TrafficVehicle& vehicle) const noexcept;

private:
    friend class TrafficVehicle;

    void Rebuild();
    void SubStep(float deltaSeconds);
    void UpdateVehicle(TrafficVehicle& vehicle, float deltaSeconds);
    void UpdateReservations();
    void ResolveContacts();
    void UpdateLaneChange(TrafficVehicle& vehicle, const LeaderInfo& leader);
    [[nodiscard]] std::uint32_t ChooseSuccessor(const TrafficVehicle& vehicle,
                                                std::uint32_t lane) const noexcept;
    [[nodiscard]] float LaneCornerLimit(std::uint32_t lane) const noexcept;
    [[nodiscard]] bool IsLaneClear(std::uint32_t lane,
                                   float aroundDistance,
                                   float clearance) const noexcept;
    // Point of the tracked reference path of a vehicle (handles the lane
    // change blend between two parallel lanes).
    [[nodiscard]] Vector3 ReferencePoint(const TrafficVehicle& vehicle,
                                         float distance) const noexcept;
    // Distance from the vehicle to the stop line of the intersection it is
    // approaching (negative when the vehicle is already inside the junction).
    [[nodiscard]] float DistanceToStopLine(const TrafficVehicle& vehicle,
                                           std::uint32_t intersection) const noexcept;

    const ag3d::pcg::RoadGraph* m_graph = nullptr;
    TrafficTuning m_tuning{};
    std::uint32_t m_seed = 0x9E3779B9u;
    float m_time = 0.0f;

    std::vector<TrafficLane> m_lanes;
    std::vector<TrafficIntersection> m_intersections;
    std::vector<std::vector<std::uint32_t>> m_groups;

    // Node classification (local intersection ids).
    std::vector<std::uint32_t> m_nodeIntersection; // owning intersection
    std::vector<std::uint32_t> m_nodeIncoming;     // node is an incoming port
    std::vector<std::uint32_t> m_nodeOutgoing;     // node is an outgoing port

    std::vector<std::uint32_t> m_intersectionOwner;
    std::vector<std::vector<std::uint32_t>> m_intersectionQueue;

    std::vector<TrafficVehicle> m_vehicles;
    std::uint32_t m_nextVehicleId = 1;
    float m_accumulator = 0.0f;
};

} // namespace ag3d::ai::v22

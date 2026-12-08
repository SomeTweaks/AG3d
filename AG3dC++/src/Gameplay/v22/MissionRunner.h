// =============================================================================
//  Gameplay/v22/MissionRunner.h
//  AG3D — deterministic spline-mission runner (gameplay, v22).
//
//  Drives a catmull-rom spline mission with a fixed timestep and an event
//  queue: the runner follows a SpatialSpline at a constant speed, fires the
//  events attached to spline nodes (spawn / explosion / camera flythrough /
//  delivery point) into a FIFO the gameplay layer drains once per frame, and
//  reports a completion state.
//
//  Hard constraints (same contract as src/Audio/v22 and src/PCG/v22):
//    * C++20, no platform headers, no D3D12, no rand(), no time(), no static
//      mutable state. Two runners built from the same definition and stepped
//      with the same dt sequence are bit-identical.
//    * The only dependencies are Core/Math/AGMath.h and Core/Spline
//      (read-only usage of SpatialSpline).
//    * Everything is plain public data (tuning structs) so an editor / ImGui
//      layer can bind directly.
//    * Fixed timestep: Step(dt) accumulates real time and runs N ticks of
//      exactly fixedDt, so behaviour never depends on the host frame rate.
//
//  NOTE on SpatialSpline: SpatialSpline::AddEvent(t, type) drops the `t`
//  (SplineEvent has no time field and the sort is a placeholder that keeps
//  insertion order). Because that file is read-only for this agent, the
//  mission runner owns its own event schedule (MissionEventDef, sorted by
//  normalized time) and only uses SpatialSpline for Evaluate()/Tangent().
//  The event *types* intentionally mirror spline::SplineEvent::Type so the
//  two can be bridged trivially (see FromSplineEventType).
//
//  NOTE on 2-point splines: SpatialSpline::PointOnSegment reads p[p.size()]
//  when the spline holds exactly two control points (the `p3 = p.size() > 3
//  ? p[3] : p[2]` branch), which is out of bounds and produced garbage
//  (non-deterministic) positions in testing. Since SpatialSpline.cpp is
//  read-only, MissionRunner samples the spline itself for >= 3 points and
//  falls back to a straight-line interpolation of the centreline for exactly
//  2 points (see EvaluateAt/TangentAt/SplineLength). Definitions with 3+
//  control points use SpatialSpline directly.
// =============================================================================

#pragma once

#include "../../Core/Math/AGMath.h"
#include "../../Core/Spline/SpatialSpline.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ag3d::gameplay::v22 {

// -----------------------------------------------------------------------------
//  Event kinds. Mirrors ag3d::spline::SplineEvent::Type 1:1.
// -----------------------------------------------------------------------------
enum class MissionEventType : std::uint8_t {
    SpawnNPC = 0,
    TriggerPoliceChase = 1,
    Explosion = 2,
    CameraFlythrough = 3,
    DeliveryPoint = 4,
};

[[nodiscard]] inline MissionEventType FromSplineEventType(spline::SplineEvent::Type type) noexcept {
    switch (type) {
    case spline::SplineEvent::Type::SpawnNPC:           return MissionEventType::SpawnNPC;
    case spline::SplineEvent::Type::TriggerPoliceChase: return MissionEventType::TriggerPoliceChase;
    case spline::SplineEvent::Type::Explosion:          return MissionEventType::Explosion;
    case spline::SplineEvent::Type::CameraFlythrough:   return MissionEventType::CameraFlythrough;
    case spline::SplineEvent::Type::DeliveryPoint:      return MissionEventType::DeliveryPoint;
    }
    return MissionEventType::SpawnNPC;
}

// -----------------------------------------------------------------------------
//  Tuning. Public fields only; safe to expose through the editor.
// -----------------------------------------------------------------------------
struct MissionTuning {
    // Fixed simulation timestep. Every tick the runner advances is exactly
    // this long, so 30/60/144 Hz hosts produce the same mission timeline.
    float fixedDt = 1.0f / 60.0f;
    // Travel speed along the spline (metres / second, world units).
    float speed = 8.0f;
    // Upper bound on ticks consumed per Step() call: protects the host from a
    // death spiral after a long stall without introducing nondeterminism.
    int maxSubstepsPerFrame = 8;
    // Clamp for the extern dt handed to Step(): anything above is dropped, but
    // the accumulated remainder is preserved (see kMaxFrameSeconds).
    float maxFrameSeconds = 0.25f;
    // A camera flythrough holds the runner at its node for this many seconds
    // (0 = the flythrough is instant, the runner keeps moving).
    float defaultCameraSeconds = 0.0f;
    // Mission fails (MissionStatus::Failed) after this many seconds if it has
    // not completed. <= 0 disables the timeout.
    float timeoutSeconds = 0.0f;
    // Whether reaching the end of the spline completes the mission when no
    // DeliveryPoint event was placed.
    bool completeAtSplineEnd = true;
    // Whether the runner may finish while a camera flythrough is still locked.
    bool finishDuringCameraLock = false;
    // Seed for the rolling history hash (keeps the hash stable across
    // differently-seeded hosts; it does not feed any simulation value).
    std::uint32_t historyHashSeed = 0x4D495353u; // "MISS"
};

// One event definition, scheduled at a normalized time along the spline.
struct MissionEventDef {
    // Normalized position along the spline, clamped to [0,1] by the runner.
    float t = 0.0f;
    // Stable numeric id echoed back in MissionEventFired. Ids are never
    // hashed as addresses, only as values, so they are layout independent.
    std::uint32_t id = 0;
    MissionEventType type = MissionEventType::SpawnNPC;
    // Explosion blast radius / spawn search radius (metres).
    float radius = 5.0f;
    // Number of NPCs / payload items to spawn.
    std::uint32_t count = 1;
    // Camera flythrough duration at the node (0 uses tuning.defaultCameraSeconds).
    float cameraSeconds = 0.0f;
};

// The whole mission: a spline plus a schedule of events.
struct MissionDefinition {
    std::string name;
    std::vector<Vector3> splinePoints;
    std::vector<MissionEventDef> events;
};

// -----------------------------------------------------------------------------
//  Runtime state read-back.
// -----------------------------------------------------------------------------
enum class MissionStatus : std::uint8_t {
    Running = 0,
    Completed = 1,
    Failed = 2,
};

struct MissionState {
    // Normalized time along the spline in [0,1].
    float splineTime = 0.0f;
    // World position / travel direction of the mission actor.
    Vector3 position{};
    Vector3 tangent{0.0f, 0.0f, 1.0f};
    float speed = 0.0f;
    // Simulation bookkeeping.
    float elapsedSeconds = 0.0f;
    std::uint64_t tick = 0;
    float accumulatorSeconds = 0.0f;
    // 0..1 fraction of the spline *distance* travelled (arc-length aware).
    float distanceFraction = 0.0f;
    float distanceTravelled = 0.0f;
    // Remaining camera lock (seconds); > 0 freezes the spline advance.
    float cameraLockSeconds = 0.0f;
    std::uint32_t activeCameraLockEventId = 0;
    // Number of events fired so far (== history size).
    std::uint32_t eventsFired = 0;
    // Events still waiting in the outgoing FIFO.
    std::uint32_t pendingEvents = 0;
};

// What the gameplay layer receives when an event node is crossed.
struct MissionEventFired {
    std::uint32_t id = 0;
    MissionEventType type = MissionEventType::SpawnNPC;
    // Mission tick index (1-based) on which the event fired.
    std::uint64_t tick = 0;
    // Seconds since the mission started.
    float missionTime = 0.0f;
    // Normalized spline time of the node itself (the *event's* t, not the
    // runner's current t, so late substeps stay exact).
    float splineTime = 0.0f;
    // Resolved world position of the node and the travel direction there.
    Vector3 position{};
    Vector3 tangent{};
    float radius = 0.0f;
    std::uint32_t count = 0;
    float cameraSeconds = 0.0f;
};

// -----------------------------------------------------------------------------
//  MissionRunner
// -----------------------------------------------------------------------------
class MissionRunner final {
public:
    MissionRunner() = default;
    explicit MissionRunner(const MissionDefinition& definition, MissionTuning tuning = {});

    // Re-seeds everything from the definition + tuning. Deterministic: the
    // resulting state is a pure function of (definition, tuning).
    void Reset() noexcept;
    void SetDefinition(const MissionDefinition& definition) noexcept;
    void SetTuning(const MissionTuning& tuning) noexcept;

    [[nodiscard]] const MissionDefinition& Definition() const noexcept { return m_definition; }
    [[nodiscard]] MissionTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const MissionTuning& Tuning() const noexcept { return m_tuning; }
    [[nodiscard]] const MissionState& State() const noexcept { return m_state; }
    [[nodiscard]] MissionStatus Status() const noexcept { return m_status; }
    [[nodiscard]] bool IsFinished() const noexcept { return m_status != MissionStatus::Running; }

    // Spline side accessors (renderer-free geometry helpers).
    [[nodiscard]] const spline::SpatialSpline& Spline() const noexcept { return m_spline; }
    [[nodiscard]] Vector3 Position() const noexcept { return m_state.position; }
    [[nodiscard]] Vector3 Tangent() const noexcept { return m_state.tangent; }
    [[nodiscard]] float Speed() const noexcept { return m_state.speed; }
    [[nodiscard]] float SplineTime() const noexcept { return m_state.splineTime; }
    [[nodiscard]] float ElapsedSeconds() const noexcept { return m_state.elapsedSeconds; }
    [[nodiscard]] std::uint64_t Tick() const noexcept { return m_state.tick; }

    // Advances the mission. `dt` is real frame time; the runner converts it to
    // whole fixedDt ticks. Non-finite or negative dt is ignored.
    void Step(float dt) noexcept;

    // Event queue (FIFO, consumed by the host).
    [[nodiscard]] bool PopEvent(MissionEventFired& out) noexcept;
    // Appends every queued event to `out` and clears the queue. Returns the
    // number of events appended (== number of fixed ticks run for typical dt).
    [[nodiscard]] std::size_t DrainEvents(std::vector<MissionEventFired>& out) noexcept;
    [[nodiscard]] std::size_t PendingEventCount() const noexcept { return m_queue.size(); }

    // Full fire history, in order, for tests / replays.
    [[nodiscard]] const std::vector<MissionEventFired>& History() const noexcept { return m_history; }

    // Rolling hash over the fire history (quantized values only, so it is
    // stable across compiler optimization levels). Pinned in the tests.
    [[nodiscard]] std::uint32_t HistoryHash() const noexcept;

    // Convenience queries used by the editor / HUD.
    [[nodiscard]] std::size_t EventCount() const noexcept { return m_definition.events.size(); }
    [[nodiscard]] float SplineLength() const noexcept;
    [[nodiscard]] std::size_t FiredCount(MissionEventType type) const noexcept;

private:
    struct ScheduledEvent {
        MissionEventDef def;
        bool fired = false;
    };

    void BuildSchedule() noexcept;
    // Runs exactly one fixedDt tick (private; Step() is the public entry).
    void StepOnce() noexcept;
    // Spline queries with a defensive fallback: SpatialSpline::Evaluate() is
    // only trustworthy for >= 3 control points (its 2-point path reads
    // p[p.size()], i.e. out of bounds, in PointOnSegment). For 2 points we
    // therefore interpolate the straight centreline ourselves, which keeps the
    // runner finite and deterministic for every definition.
    [[nodiscard]] Vector3 EvaluateAt(float t) const noexcept;
    [[nodiscard]] Vector3 TangentAt(float t) const noexcept;
    void FireEvent(ScheduledEvent& event) noexcept;
    void AdvanceAlongSpline(float dt) noexcept;
    void UpdateDerived() noexcept;
    void CompleteMission() noexcept;
    void FailMission() noexcept;

    MissionDefinition m_definition{};
    MissionTuning m_tuning{};
    MissionState m_state{};
    spline::SpatialSpline m_spline{std::vector<Vector3>{}};
    std::vector<ScheduledEvent> m_schedule{};
    std::vector<MissionEventFired> m_queue{};
    std::vector<MissionEventFired> m_history{};
    std::uint32_t m_historyHash = 0u;
    MissionStatus m_status = MissionStatus::Running;
    // t of the last fired event; -1 so that events at t == 0 fire on tick 1.
    float m_firedThroughT = -1.0f;
    float m_accumulator = 0.0f;
    float m_splineLength = 0.0f;
    bool m_lengthDirty = true;
};

// -----------------------------------------------------------------------------
//  Free helpers
// -----------------------------------------------------------------------------

// Quantizes a float to a deterministic 32-bit lattice. Used by the history
// hash and by anything that must compare identically across optimization
// levels: the value is rounded, never truncated, at 1/1024 world-unit
// resolution.
[[nodiscard]] inline std::int32_t Quantize1024(float value) noexcept {
    if (!std::isfinite(value)) {
        return 0;
    }
    const float scaled = std::clamp(value, -1048576.0f, 1048576.0f) * 1024.0f;
    return static_cast<std::int32_t>(std::lround(scaled));
}

} // namespace ag3d::gameplay::v22
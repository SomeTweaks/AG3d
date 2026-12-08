#pragma once

#include <cstdint>

namespace ag3d::ai {

enum class NpcBehavior : std::uint8_t {
    Idle,
    Patrol,
    Combat,
    Flee,
    Drive,
};

enum class NpcSubstate : std::uint8_t {
    Wait,
    LookAround,
    MoveToWaypoint,
    Pause,
    Aim,
    Fire,
    Reload,
    Sprint,
    Hide,
    FollowLane,
    StopAtSignal,
    Yield,
    Parked,
};

enum class TaskEvent : std::uint8_t {
    ThreatDetected,
    ThreatLost,
    HealthLow,
    HealthRestored,
    WaypointReached,
    ReloadFinished,
    SafePointReached,
    RouteBlocked,
    RouteCleared,
    SignalRed,
    SignalGreen,
    VehicleEntered,
    VehicleExited,
};

// Plain data, suitable for an editor/ImGui inspector.
struct TaskFSMTuning {
    float idleWaitSeconds = 3.0f;
    float idleLookSeconds = 4.0f;
    float patrolPauseSeconds = 1.5f;
    float combatAimSeconds = 0.4f;
    float combatBurstSeconds = 0.6f;
    float fleeSprintSeconds = 6.0f;
    float fleeHideSeconds = 8.0f;
    float combatRange = 35.0f;
    float combatExitRange = 52.0f;
    float fleeHealthThreshold = 0.25f;
};

struct TaskFSMContext {
    float healthFraction = 1.0f;
    bool hasThreat = false;
    float threatDistance = 1000.0f;
    bool threatVisible = false;
    bool patrolRouteAvailable = false;
    bool inVehicle = false;
    bool driveRequested = false;
    bool routeBlocked = false;
    bool trafficSignalStop = false;
    bool atWaypoint = false;
    bool safePointReached = false;
    bool destinationReached = false;
    int ammunition = 0;
};

struct TaskFSMOutput {
    NpcBehavior behavior = NpcBehavior::Idle;
    NpcSubstate substate = NpcSubstate::Wait;
    float behaviorSeconds = 0.0f;
    float substateSeconds = 0.0f;
    int transitionCount = 0;
    bool wantsMove = false;
    bool wantsAim = false;
    bool wantsFire = false;
    bool wantsReload = false;
    bool wantsSprint = false;
    bool wantsDrive = false;
    bool wantsWait = false;
};

// Hierarchical FSM: the parent state is the NPC behavior and the child state is the
// current task. Parent selection uses perception/context priority; child transitions
// implement each behavior's short-horizon task sequence.
class TaskFSM final {
public:
    explicit TaskFSM(TaskFSMTuning tuning = {});

    void Reset(NpcBehavior initialBehavior = NpcBehavior::Idle);
    void SendEvent(TaskEvent event);

    [[nodiscard]] TaskFSMOutput Update(float deltaSeconds, const TaskFSMContext& context);

    [[nodiscard]] TaskFSMTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const TaskFSMTuning& Tuning() const noexcept { return m_tuning; }

    [[nodiscard]] NpcBehavior Behavior() const noexcept { return m_behavior; }
    [[nodiscard]] NpcSubstate Substate() const noexcept { return m_substate; }
    [[nodiscard]] float BehaviorSeconds() const noexcept { return m_behaviorSeconds; }
    [[nodiscard]] float SubstateSeconds() const noexcept { return m_substateSeconds; }
    [[nodiscard]] int TransitionCount() const noexcept { return m_transitionCount; }

private:
    static NpcSubstate EntrySubstate(NpcBehavior behavior) noexcept;

    void TransitionTo(NpcBehavior behavior, NpcSubstate substate) noexcept;
    [[nodiscard]] NpcBehavior SelectBehavior(const TaskFSMContext& context) const noexcept;
    void UpdateIdle(float deltaSeconds) noexcept;
    void UpdatePatrol(float deltaSeconds, const TaskFSMContext& context) noexcept;
    void UpdateCombat(float deltaSeconds, const TaskFSMContext& context) noexcept;
    void UpdateFlee(float deltaSeconds, const TaskFSMContext& context) noexcept;
    void UpdateDrive(float deltaSeconds, const TaskFSMContext& context) noexcept;
    [[nodiscard]] TaskFSMOutput MakeOutput() const noexcept;
    void ClearOneShotEvents() noexcept;

    TaskFSMTuning m_tuning;
    NpcBehavior m_behavior = NpcBehavior::Idle;
    NpcSubstate m_substate = NpcSubstate::Wait;
    float m_behaviorSeconds = 0.0f;
    float m_substateSeconds = 0.0f;
    int m_transitionCount = 0;

    bool m_threatOverride = false;
    bool m_healthLowOverride = false;
    bool m_vehicleOverride = false;
    bool m_routeBlockedOverride = false;
    bool m_signalStopOverride = false;
    bool m_waypointReachedEvent = false;
    bool m_reloadFinishedEvent = false;
    bool m_safePointReachedEvent = false;
    bool m_wasAtWaypoint = false;
};

} // namespace ag3d::ai

#include "TaskFSM.h"

#include <algorithm>

namespace ag3d::ai {

TaskFSM::TaskFSM(TaskFSMTuning tuning)
    : m_tuning(tuning) {
    Reset();
}

void TaskFSM::Reset(NpcBehavior initialBehavior) {
    m_behavior = initialBehavior;
    m_substate = EntrySubstate(initialBehavior);
    m_behaviorSeconds = 0.0f;
    m_substateSeconds = 0.0f;
    m_transitionCount = 0;

    m_threatOverride = false;
    m_healthLowOverride = false;
    m_vehicleOverride = false;
    m_routeBlockedOverride = false;
    m_signalStopOverride = false;
    m_waypointReachedEvent = false;
    m_reloadFinishedEvent = false;
    m_safePointReachedEvent = false;
    m_wasAtWaypoint = false;
}

void TaskFSM::SendEvent(TaskEvent event) {
    switch (event) {
    case TaskEvent::ThreatDetected:
        m_threatOverride = true;
        break;
    case TaskEvent::ThreatLost:
        m_threatOverride = false;
        break;
    case TaskEvent::HealthLow:
        m_healthLowOverride = true;
        break;
    case TaskEvent::HealthRestored:
        m_healthLowOverride = false;
        break;
    case TaskEvent::WaypointReached:
        m_waypointReachedEvent = true;
        break;
    case TaskEvent::ReloadFinished:
        m_reloadFinishedEvent = true;
        break;
    case TaskEvent::SafePointReached:
        m_safePointReachedEvent = true;
        break;
    case TaskEvent::RouteBlocked:
        m_routeBlockedOverride = true;
        break;
    case TaskEvent::RouteCleared:
        m_routeBlockedOverride = false;
        break;
    case TaskEvent::SignalRed:
        m_signalStopOverride = true;
        break;
    case TaskEvent::SignalGreen:
        m_signalStopOverride = false;
        break;
    case TaskEvent::VehicleEntered:
        m_vehicleOverride = true;
        break;
    case TaskEvent::VehicleExited:
        m_vehicleOverride = false;
        break;
    }
}

NpcSubstate TaskFSM::EntrySubstate(NpcBehavior behavior) noexcept {
    switch (behavior) {
    case NpcBehavior::Idle:
        return NpcSubstate::Wait;
    case NpcBehavior::Patrol:
        return NpcSubstate::MoveToWaypoint;
    case NpcBehavior::Combat:
        return NpcSubstate::Aim;
    case NpcBehavior::Flee:
        return NpcSubstate::Sprint;
    case NpcBehavior::Drive:
        return NpcSubstate::FollowLane;
    }
    return NpcSubstate::Wait;
}

void TaskFSM::TransitionTo(NpcBehavior behavior, NpcSubstate substate) noexcept {
    if (behavior == m_behavior && substate == m_substate) {
        return;
    }

    if (behavior != m_behavior) {
        m_behavior = behavior;
        m_behaviorSeconds = 0.0f;
    }

    m_substate = substate;
    m_substateSeconds = 0.0f;
    ++m_transitionCount;
}

NpcBehavior TaskFSM::SelectBehavior(const TaskFSMContext& context) const noexcept {
    const bool lowHealth = m_healthLowOverride
        || context.healthFraction <= m_tuning.fleeHealthThreshold;
    if (lowHealth) {
        return NpcBehavior::Flee;
    }

    const bool inVehicle = m_vehicleOverride || context.inVehicle || context.driveRequested;
    if (inVehicle) {
        return NpcBehavior::Drive;
    }

    const bool hasThreat = m_threatOverride || context.hasThreat;
    if (hasThreat) {
        const float engageRange = m_behavior == NpcBehavior::Combat
            ? m_tuning.combatExitRange
            : m_tuning.combatRange;
        if (context.threatDistance <= engageRange) {
            return NpcBehavior::Combat;
        }
    }

    if (context.patrolRouteAvailable) {
        return NpcBehavior::Patrol;
    }

    return NpcBehavior::Idle;
}

void TaskFSM::UpdateIdle(float /*deltaSeconds*/) noexcept {
    if (m_substate != NpcSubstate::Wait && m_substate != NpcSubstate::LookAround) {
        TransitionTo(NpcBehavior::Idle, NpcSubstate::Wait);
        return;
    }

    if (m_substate == NpcSubstate::Wait
        && m_substateSeconds >= std::max(0.0f, m_tuning.idleWaitSeconds)) {
        TransitionTo(NpcBehavior::Idle, NpcSubstate::LookAround);
    } else if (m_substate == NpcSubstate::LookAround
        && m_substateSeconds >= std::max(0.0f, m_tuning.idleLookSeconds)) {
        TransitionTo(NpcBehavior::Idle, NpcSubstate::Wait);
    }
}

void TaskFSM::UpdatePatrol(float /*deltaSeconds*/, const TaskFSMContext& context) noexcept {
    if (m_substate != NpcSubstate::MoveToWaypoint && m_substate != NpcSubstate::Pause) {
        TransitionTo(NpcBehavior::Patrol, NpcSubstate::MoveToWaypoint);
        return;
    }

    const bool waypointReached = m_waypointReachedEvent
        || (context.atWaypoint && !m_wasAtWaypoint);

    if (m_substate == NpcSubstate::MoveToWaypoint && waypointReached) {
        TransitionTo(NpcBehavior::Patrol, NpcSubstate::Pause);
    } else if (m_substate == NpcSubstate::Pause
        && m_substateSeconds >= std::max(0.0f, m_tuning.patrolPauseSeconds)) {
        TransitionTo(NpcBehavior::Patrol, NpcSubstate::MoveToWaypoint);
    }
}

void TaskFSM::UpdateCombat(float /*deltaSeconds*/, const TaskFSMContext& context) noexcept {
    if (m_substate == NpcSubstate::Reload) {
        if (m_reloadFinishedEvent || context.ammunition > 0) {
            TransitionTo(NpcBehavior::Combat, NpcSubstate::Aim);
        }
        return;
    }

    if (context.ammunition <= 0) {
        TransitionTo(NpcBehavior::Combat, NpcSubstate::Reload);
        return;
    }

    if (m_substate != NpcSubstate::Aim && m_substate != NpcSubstate::Fire) {
        TransitionTo(NpcBehavior::Combat, NpcSubstate::Aim);
        return;
    }

    if (m_substate == NpcSubstate::Aim
        && m_substateSeconds >= std::max(0.0f, m_tuning.combatAimSeconds)) {
        TransitionTo(NpcBehavior::Combat, NpcSubstate::Fire);
    } else if (m_substate == NpcSubstate::Fire
        && m_substateSeconds >= std::max(0.0f, m_tuning.combatBurstSeconds)) {
        TransitionTo(NpcBehavior::Combat, NpcSubstate::Aim);
    }
}

void TaskFSM::UpdateFlee(float /*deltaSeconds*/, const TaskFSMContext& context) noexcept {
    if (m_substate != NpcSubstate::Sprint && m_substate != NpcSubstate::Hide) {
        TransitionTo(NpcBehavior::Flee, NpcSubstate::Sprint);
        return;
    }

    if (m_substate == NpcSubstate::Sprint) {
        const bool reachedSafety = m_safePointReachedEvent
            || context.safePointReached
            || m_substateSeconds >= std::max(0.0f, m_tuning.fleeSprintSeconds);
        if (reachedSafety) {
            TransitionTo(NpcBehavior::Flee, NpcSubstate::Hide);
        }
    } else if (m_substateSeconds >= std::max(0.0f, m_tuning.fleeHideSeconds)) {
        TransitionTo(NpcBehavior::Flee, NpcSubstate::Sprint);
    }
}

void TaskFSM::UpdateDrive(float /*deltaSeconds*/, const TaskFSMContext& context) noexcept {
    if (context.destinationReached) {
        TransitionTo(NpcBehavior::Drive, NpcSubstate::Parked);
        return;
    }

    const bool blocked = m_routeBlockedOverride || context.routeBlocked;
    if (blocked) {
        TransitionTo(NpcBehavior::Drive, NpcSubstate::Yield);
        return;
    }

    const bool stopForSignal = m_signalStopOverride || context.trafficSignalStop;
    if (stopForSignal) {
        TransitionTo(NpcBehavior::Drive, NpcSubstate::StopAtSignal);
        return;
    }

    if (m_substate != NpcSubstate::FollowLane) {
        TransitionTo(NpcBehavior::Drive, NpcSubstate::FollowLane);
    }
}

TaskFSMOutput TaskFSM::MakeOutput() const noexcept {
    TaskFSMOutput output;
    output.behavior = m_behavior;
    output.substate = m_substate;
    output.behaviorSeconds = m_behaviorSeconds;
    output.substateSeconds = m_substateSeconds;
    output.transitionCount = m_transitionCount;

    switch (m_substate) {
    case NpcSubstate::Wait:
    case NpcSubstate::LookAround:
    case NpcSubstate::Pause:
    case NpcSubstate::Hide:
    case NpcSubstate::Parked:
        output.wantsWait = true;
        break;

    case NpcSubstate::MoveToWaypoint:
        output.wantsMove = true;
        break;

    case NpcSubstate::Aim:
        output.wantsAim = true;
        break;

    case NpcSubstate::Fire:
        output.wantsAim = true;
        output.wantsFire = true;
        break;

    case NpcSubstate::Reload:
        output.wantsReload = true;
        output.wantsWait = true;
        break;

    case NpcSubstate::Sprint:
        output.wantsMove = true;
        output.wantsSprint = true;
        break;

    case NpcSubstate::FollowLane:
        output.wantsDrive = true;
        output.wantsMove = true;
        break;

    case NpcSubstate::StopAtSignal:
    case NpcSubstate::Yield:
        output.wantsDrive = true;
        output.wantsWait = true;
        break;
    }

    return output;
}

void TaskFSM::ClearOneShotEvents() noexcept {
    m_waypointReachedEvent = false;
    m_reloadFinishedEvent = false;
    m_safePointReachedEvent = false;
}

TaskFSMOutput TaskFSM::Update(float deltaSeconds, const TaskFSMContext& context) {
    const float delta = std::max(0.0f, deltaSeconds);
    m_behaviorSeconds += delta;
    m_substateSeconds += delta;

    const NpcBehavior selected = SelectBehavior(context);
    if (selected != m_behavior) {
        TransitionTo(selected, EntrySubstate(selected));
    }

    switch (m_behavior) {
    case NpcBehavior::Idle:
        UpdateIdle(delta);
        break;
    case NpcBehavior::Patrol:
        UpdatePatrol(delta, context);
        break;
    case NpcBehavior::Combat:
        UpdateCombat(delta, context);
        break;
    case NpcBehavior::Flee:
        UpdateFlee(delta, context);
        break;
    case NpcBehavior::Drive:
        UpdateDrive(delta, context);
        break;
    }

    const TaskFSMOutput output = MakeOutput();
    m_wasAtWaypoint = context.atWaypoint;
    ClearOneShotEvents();
    return output;
}

} // namespace ag3d::ai

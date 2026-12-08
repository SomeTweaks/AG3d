// =============================================================================
//  Gameplay/v22/MissionRunner.cpp
//  See MissionRunner.h for the module contract. Renderer-free, deterministic,
//  fixed-timestep. No platform headers, no rand(), no time(), no statics.
// =============================================================================

#include "MissionRunner.h"

#include <algorithm>
#include <cmath>

namespace ag3d::gameplay::v22 {

namespace {

// Arc-length sampling density used to estimate the spline length. Fixed and
// compile-time, so the derived parameterisation is reproducible.
constexpr int kLengthSamples = 256;

// Catmull-Rom needs three control points to be well defined (clamped
// endpoints). With fewer the runner interpolates the centreline itself.
constexpr std::size_t kMinPointsForCatmullRom = 3;

// Guard so a degenerate/empty spline can never produce a division by zero.
constexpr float kMinSplineLength = 1.0f;

[[nodiscard]] float SanitizeDt(float value) noexcept {
    if (!std::isfinite(value)) {
        return 1.0f / 60.0f;
    }
    return std::clamp(value, 1.0f / 600.0f, 1.0f);
}

} // namespace

MissionRunner::MissionRunner(const MissionDefinition& definition, MissionTuning tuning)
    : m_definition(definition), m_tuning(tuning) {
    Reset();
}

void MissionRunner::Reset() noexcept {
    m_tuning.fixedDt = SanitizeDt(m_tuning.fixedDt);
    m_tuning.speed = std::max(0.0f, m_tuning.speed);
    m_tuning.maxSubstepsPerFrame = std::clamp(m_tuning.maxSubstepsPerFrame, 1, 64);
    // maxFrameSeconds <= 0 disables the per-frame clamp entirely (Step then
    // drains the whole accumulator, bounded by maxSubstepsPerFrame).
    m_tuning.timeoutSeconds = std::max(0.0f, m_tuning.timeoutSeconds);
    m_tuning.defaultCameraSeconds = std::max(0.0f, m_tuning.defaultCameraSeconds);

    // (Re)build the spline from the definition's control points.
    std::vector<Vector3> points = m_definition.splinePoints;
    m_spline = spline::SpatialSpline(std::span<const Vector3>(points.data(), points.size()));

    m_lengthDirty = true;
    m_splineLength = 0.0f;
    m_accumulator = 0.0f;
    m_firedThroughT = -1.0f;
    m_status = MissionStatus::Running;
    m_queue.clear();
    m_history.clear();
    m_historyHash = m_tuning.historyHashSeed;
    m_state = MissionState{};
    m_state.tangent = Vector3{0.0f, 0.0f, 1.0f};
    m_state.speed = m_tuning.speed;

    BuildSchedule();
    UpdateDerived();
}

void MissionRunner::SetDefinition(const MissionDefinition& definition) noexcept {
    m_definition = definition;
    Reset();
}

void MissionRunner::SetTuning(const MissionTuning& tuning) noexcept {
    m_tuning = tuning;
    Reset();
}

void MissionRunner::BuildSchedule() noexcept {
    m_schedule.clear();
    m_schedule.reserve(m_definition.events.size());

    for (const MissionEventDef& def : m_definition.events) {
        if (!std::isfinite(def.t)) {
            continue;
        }
        ScheduledEvent scheduled{};
        scheduled.def = def;
        scheduled.def.t = std::clamp(def.t, 0.0f, 1.0f);
        scheduled.def.count = def.count; // count is unsigned; 0 stays 0 (payload-less event)
        m_schedule.push_back(scheduled);
    }

    // Stable sort by time: events sharing a node keep their authored order.
    std::stable_sort(m_schedule.begin(), m_schedule.end(),
                     [](const ScheduledEvent& lhs, const ScheduledEvent& rhs) {
                         return lhs.def.t < rhs.def.t;
                     });
}

void MissionRunner::Step(float dt) noexcept {
    if (m_status != MissionStatus::Running) {
        // A finished mission is inert: Queued events remain drainable so the
        // host can still flush them on the frame the mission ended.
        return;
    }
    if (!std::isfinite(dt) || dt <= 0.0f) {
        return;
    }

    const float frameLimit = m_tuning.maxFrameSeconds;
    const float clamped = (frameLimit > 0.0f) ? std::min(dt, frameLimit) : dt;
    m_accumulator += clamped;

    int steps = 0;
    const int maxSteps = std::max(1, m_tuning.maxSubstepsPerFrame);
    while (m_accumulator >= m_tuning.fixedDt && steps < maxSteps) {
        m_accumulator -= m_tuning.fixedDt;
        StepOnce();
        ++steps;
        if (m_status != MissionStatus::Running) {
            break;
        }
    }

    if (m_status != MissionStatus::Running) {
        m_accumulator = 0.0f;
    }
}

void MissionRunner::StepOnce() noexcept {
    ++m_state.tick;
    m_state.elapsedSeconds = static_cast<float>(m_state.tick) * m_tuning.fixedDt;

    if (m_tuning.timeoutSeconds > 0.0f && m_state.elapsedSeconds > m_tuning.timeoutSeconds) {
        FailMission();
        return;
    }

    // Camera lock: the mission actor holds its pose at the node.
    if (m_state.cameraLockSeconds > 0.0f) {
        m_state.cameraLockSeconds -= m_tuning.fixedDt;
        if (m_state.cameraLockSeconds < 0.0f) {
            m_state.cameraLockSeconds = 0.0f;
        }
    }

    if (m_state.cameraLockSeconds <= 0.0f) {
        m_state.activeCameraLockEventId = 0;
        AdvanceAlongSpline(m_tuning.fixedDt);
    }

    // Fire every event node crossed by this tick, in schedule order.
    const float reached = m_state.splineTime;
    for (ScheduledEvent& scheduled : m_schedule) {
        if (scheduled.fired) {
            continue;
        }
        if (scheduled.def.t > reached) {
            break; // schedule is sorted: nothing else can have been crossed
        }
        FireEvent(scheduled);
        if (m_status != MissionStatus::Running) {
            break;
        }
    }

    UpdateDerived();

    if (m_state.splineTime >= 1.0f && m_tuning.completeAtSplineEnd) {
        const bool locked = m_state.cameraLockSeconds > 0.0f;
        if (!locked || m_tuning.finishDuringCameraLock) {
            CompleteMission();
        }
    }

    m_state.eventsFired = static_cast<std::uint32_t>(m_history.size());
    m_state.pendingEvents = static_cast<std::uint32_t>(m_queue.size());
}

void MissionRunner::AdvanceAlongSpline(float dt) noexcept {
    if (m_lengthDirty) {
        m_splineLength = SplineLength();
        m_lengthDirty = false;
    }
    m_state.distanceTravelled += m_tuning.speed * dt;

    const float length = std::max(m_splineLength, kMinSplineLength);
    const float fraction = std::clamp(m_state.distanceTravelled / length, 0.0f, 1.0f);
    m_state.splineTime = fraction;
    m_state.distanceFraction = fraction;
}

Vector3 MissionRunner::EvaluateAt(float t) const noexcept {
    const std::size_t count = m_definition.splinePoints.size();
    if (count >= kMinPointsForCatmullRom) {
        const Vector3 point = m_spline.Evaluate(t);
        if (IsFinite(point)) {
            return point;
        }
    } else if (count == 2) {
        return Lerp(m_definition.splinePoints[0], m_definition.splinePoints[1], t);
    } else if (count == 1) {
        return m_definition.splinePoints[0];
    }
    return Vector3{};
}

Vector3 MissionRunner::TangentAt(float t) const noexcept {
    (void)t;
    const std::size_t count = m_definition.splinePoints.size();
    if (count >= kMinPointsForCatmullRom) {
        const Vector3 direction = m_spline.Tangent(t);
        if (IsFinite(direction) && LengthSquared(direction) > kEpsilon * kEpsilon) {
            return direction;
        }
    } else if (count == 2) {
        return m_definition.splinePoints[1] - m_definition.splinePoints[0];
    }
    return Vector3{0.0f, 0.0f, 1.0f};
}

void MissionRunner::UpdateDerived() noexcept {
    const float t = std::clamp(m_state.splineTime, 0.0f, 1.0f);
    m_state.position = EvaluateAt(t);
    m_state.tangent = Normalize(TangentAt(t), Vector3{0.0f, 0.0f, 1.0f});
    m_state.speed = (m_state.cameraLockSeconds > 0.0f) ? 0.0f : m_tuning.speed;
    m_state.accumulatorSeconds = m_accumulator;
}

void MissionRunner::FireEvent(ScheduledEvent& scheduled) noexcept {
    const MissionEventDef& def = scheduled.def;

    MissionEventFired fired{};
    fired.id = def.id;
    fired.type = def.type;
    fired.tick = m_state.tick;
    fired.missionTime = m_state.elapsedSeconds;
    fired.splineTime = def.t;
    fired.position = EvaluateAt(def.t);
    fired.tangent = Normalize(TangentAt(def.t), Vector3{0.0f, 0.0f, 1.0f});
    fired.radius = std::max(0.0f, def.radius);
    fired.count = def.count;
    // A zero camera duration falls back to the tuning default; an explicit
    // value is honoured as authored.
    fired.cameraSeconds = (def.cameraSeconds > 0.0f)
        ? def.cameraSeconds
        : ((def.type == MissionEventType::CameraFlythrough) ? m_tuning.defaultCameraSeconds : 0.0f);

    if (def.type == MissionEventType::CameraFlythrough && fired.cameraSeconds > 0.0f) {
        m_state.cameraLockSeconds = std::max(m_state.cameraLockSeconds, fired.cameraSeconds);
        if (m_state.activeCameraLockEventId == 0u) {
            m_state.activeCameraLockEventId = def.id;
        }
    }

    scheduled.fired = true;
    m_firedThroughT = def.t;
    m_queue.push_back(fired);
    m_history.push_back(fired);

    // Rolling hash: quantized values only, so the result is identical for
    // every optimization level and every compiler that honours IEEE floats.
    std::uint32_t hash = HashCombine(m_historyHash, def.id);
    hash = HashCombine(hash, static_cast<std::uint32_t>(def.type));
    hash = HashCombine(hash, static_cast<std::uint32_t>(fired.tick & 0xFFFFFFFFu));
    hash = HashCombine(hash, static_cast<std::uint32_t>(Quantize1024(fired.missionTime)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(Quantize1024(fired.splineTime)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(Quantize1024(fired.position.x)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(Quantize1024(fired.position.y)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(Quantize1024(fired.position.z)));
    hash = HashCombine(hash, static_cast<std::uint32_t>(Quantize1024(fired.radius)));
    hash = HashCombine(hash, fired.count);
    hash = HashCombine(hash, static_cast<std::uint32_t>(Quantize1024(fired.cameraSeconds)));
    m_historyHash = hash;

    if (def.type == MissionEventType::DeliveryPoint) {
        CompleteMission();
    }
}

void MissionRunner::CompleteMission() noexcept {
    if (m_status == MissionStatus::Running) {
        m_status = MissionStatus::Completed;
    }
}

void MissionRunner::FailMission() noexcept {
    if (m_status == MissionStatus::Running) {
        m_status = MissionStatus::Failed;
        m_state.speed = 0.0f;
    }
}

bool MissionRunner::PopEvent(MissionEventFired& out) noexcept {
    if (m_queue.empty()) {
        return false;
    }
    out = m_queue.front();
    m_queue.erase(m_queue.begin());
    m_state.pendingEvents = static_cast<std::uint32_t>(m_queue.size());
    return true;
}

std::size_t MissionRunner::DrainEvents(std::vector<MissionEventFired>& out) noexcept {
    const std::size_t count = m_queue.size();
    out.insert(out.end(), m_queue.begin(), m_queue.end());
    m_queue.clear();
    m_state.pendingEvents = 0;
    return count;
}

std::uint32_t MissionRunner::HistoryHash() const noexcept {
    return m_historyHash;
}

float MissionRunner::SplineLength() const noexcept {
    if (!m_lengthDirty) {
        return m_splineLength;
    }
    const std::vector<Vector3>& points = m_definition.splinePoints;
    if (points.size() < 2) {
        return 0.0f;
    }
    if (points.size() < kMinPointsForCatmullRom) {
        // Straight centreline (see EvaluateAt: the 2-point spline path in
        // SpatialSpline is not safe to sample).
        const float length = Distance(points.front(), points.back());
        return (std::isfinite(length) && length > 0.0f) ? length : 0.0f;
    }

    float length = 0.0f;
    Vector3 previous = EvaluateAt(0.0f);
    for (int i = 1; i <= kLengthSamples; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kLengthSamples);
        const Vector3 current = EvaluateAt(t);
        const float step = Distance(previous, current);
        if (std::isfinite(step)) {
            length += step;
            previous = current;
        }
    }
    return (std::isfinite(length) && length > 0.0f) ? length : 0.0f;
}

std::size_t MissionRunner::FiredCount(MissionEventType type) const noexcept {
    std::size_t count = 0;
    for (const MissionEventFired& fired : m_history) {
        if (fired.type == type) {
            ++count;
        }
    }
    return count;
}

} // namespace ag3d::gameplay::v22
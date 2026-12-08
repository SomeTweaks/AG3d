#pragma once

#include "ReHumanSkeleton.h"
#include "ReHumanTypes.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ag3d::rehuman {

enum class ReHumanAnimState : std::uint8_t {
    Idle = 0,
    Walk,
    Jog,
    Sprint,
    CrouchIdle,
    CrouchWalk,
    Jump,
    Fall,
    Land,
    StrafeLeft,
    StrafeRight,
    TurnLeft,
    TurnRight,
    Dead,
    Count,
};

struct ReHumanAnimInput {
    float forward = 0.0f;      // -1..1
    float right = 0.0f;        // -1..1
    bool sprint = false;
    bool crouch = false;
    bool jump = false;
    bool grounded = true;
    bool aiming = false;
    float lookYaw = 0.0f;      // radians
    float lookPitch = 0.0f;    // radians
    float speed = 0.0f;        // metres/second
    float verticalSpeed = 0.0f;
    float turnRate = 0.0f;     // radians/second
    float speech = 0.0f;       // 0..1 jaw opening
    Vector3 wind{};
};

struct ReHumanBonePose {
    Quat rotation = Quat::Identity();
    Vector3 translation{};
    float scale = 1.0f;
};

struct ReHumanPose {
    std::array<ReHumanBonePose, kReHumanBoneCount> bones{};
    Vector3 rootMotion{};
    float blink = 0.0f;
    float breathing = 0.0f;
    float jawOpen = 0.0f;
    float hairSway = 0.0f;
    float clothFlutter = 0.0f;
};

struct ReHumanAnimClip {
    std::string name;
    float duration = 1.0f;
    float fps = 60.0f;
    std::vector<ReHumanPose> frames;
};

// Procedural locomotion + facial animation. Produces a complete local-space
// pose every frame: walk/jog/sprint, crouch, strafe, turn-in-place, jump/fall/
// land, look-at, blinking, breathing, jaw speech and articulated fingers.
// Feet are solved with analytic two-bone IK so the gait plants on the ground.
class ReHumanAnimator final {
public:
    ReHumanAnimator() = default;
    explicit ReHumanAnimator(const ReHumanSkeleton* skeleton) : m_skeleton(skeleton) {}

    void SetSkeleton(const ReHumanSkeleton* skeleton) noexcept { m_skeleton = skeleton; }
    [[nodiscard]] const ReHumanSkeleton* Skeleton() const noexcept { return m_skeleton; }

    void Reset() noexcept;

    [[nodiscard]] ReHumanPose Step(float deltaSeconds, const ReHumanAnimInput& input);
    [[nodiscard]] const ReHumanPose& Pose() const noexcept { return m_pose; }
    [[nodiscard]] ReHumanAnimState State() const noexcept { return m_state; }
    [[nodiscard]] float Phase() const noexcept { return m_phase; }
    [[nodiscard]] static const char* StateName(ReHumanAnimState state) noexcept;

    // Bake a deterministic cycle for export or engine animation assets.
    [[nodiscard]] ReHumanAnimClip BakeClip(ReHumanAnimState state,
                                           float durationSeconds = 1.0f,
                                           float fps = 60.0f);

private:
    struct WorldPose {
        std::array<Vector3, kReHumanBoneCount> positions{};
        std::array<Quat, kReHumanBoneCount> rotations{};
    };

    [[nodiscard]] ReHumanPose StepInternal(float deltaSeconds,
                                           const ReHumanAnimInput& input,
                                           std::optional<ReHumanAnimState> forcedState);
    [[nodiscard]] ReHumanAnimState SelectState(const ReHumanAnimInput& input) const noexcept;
    void BuildWorld(const ReHumanPose& pose, WorldPose& world) const;
    void SolveLegIK(ReHumanPose& pose, WorldPose& world, bool left,
                    const Vector3& target, const Vector3& pole) const;
    void ApplyArmPose(ReHumanPose& pose, bool left, float swing, float elbow,
                      bool aiming) const;
    void ApplyFingerPose(ReHumanPose& pose, bool left, float curl) const;

    const ReHumanSkeleton* m_skeleton = nullptr;
    ReHumanPose m_pose{};
    ReHumanAnimState m_state = ReHumanAnimState::Idle;
    float m_phase = 0.0f;
    float m_breathingPhase = 0.0f;
    float m_speed = 0.0f;
    float m_landTimer = 0.0f;
    float m_blinkTimer = 2.8f;
    float m_blinkDuration = 0.0f;
    float m_hairSway = 0.0f;
    float m_clothFlutter = 0.0f;
    bool m_previousGrounded = true;
    std::optional<ReHumanAnimState> m_forcedState;
};

} // namespace ag3d::rehuman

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
    Fear,     // guarded crouch reaction, driven by ReHumanAnimInput::fear
    Joy,      // open, bouncy reaction, driven by ReHumanAnimInput::joy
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
    // World-space look-at point (player, another character, ...). When set it
    // overrides lookYaw/lookPitch and the head/eyes aim at it analytically.
    std::optional<Vector3> lookTarget;
    float speed = 0.0f;        // metres/second
    float verticalSpeed = 0.0f;
    float turnRate = 0.0f;     // radians/second
    float speech = 0.0f;       // 0..1 jaw opening
    Vector3 wind{};
    // Physical crowd interaction (pushes from other characters or props).
    float push = 0.0f;         // 0..1 push intensity this frame
    Vector3 pushDirection{};   // character-local direction the character is driven
    float fear = 0.0f;         // 0..1 fear reaction intensity
    float joy = 0.0f;          // 0..1 joy reaction intensity
    // Uneven ground: world-space foot placement targets (gameplay raycasts).
    // When set for a foot, the analytic two-bone IK plants that foot on target.
    std::optional<Vector3> footTargetLeft;
    std::optional<Vector3> footTargetRight;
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
// All randomness is per-character DeterministicRng seeded from the character
// descriptor, so a crowd driven with identical inputs is bit-identical.
class ReHumanAnimator final {
public:
    ReHumanAnimator() = default;
    explicit ReHumanAnimator(const ReHumanSkeleton* skeleton) : m_skeleton(skeleton) {}

    void SetSkeleton(const ReHumanSkeleton* skeleton) noexcept { m_skeleton = skeleton; }
    // Seed the per-character RNG. Two animators with the same seed and the same
    // input/dt stream produce bit-identical poses (crowd determinism).
    void SetSeed(std::uint32_t seed) noexcept { m_rng.SetState(seed); }
    [[nodiscard]] std::uint32_t Seed() const noexcept { return m_rng.State(); }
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

    ag3d::DeterministicRng m_rng;
    float m_pushRecovery = 0.0f;
    float m_idleOffset = 0.0f;
    float m_idleSway = 1.0f;
    float m_breathingRate = 1.0f;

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

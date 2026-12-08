#pragma once

#include "../../Core/Math/AGMath.h"

#include <string>
#include <vector>
#include <array>
#include <variant>

// ---------------------------------------------------------------------
// Bone hierarchy definitions for a 13-bone skeleton (same as ragdoll).
// Used by the ProceduralAnimator to synthesize pose offsets.
// ---------------------------------------------------------------------
enum class BoneIndex : std::size_t {
    Pelvis = 0,
    Spine,
    Chest,
    Neck,
    Head,
    LeftUpperArm,
    LeftForearm,
    RightUpperArm,
    RightForearm,
    LeftThigh,
    LeftShin,
    RightThigh,
    RightShin,
    Count
};

// Helper to get bone count.
inline std::size_t BoneCount() { return static_cast<std::size_t>(BoneIndex::Count); }

// ---------------------------------------------------------------------
// Per-bone animation offsets produced by the procedural generator.
// These are incremental offsets applied on top of the rest pose.
// ---------------------------------------------------------------------struct BoneOffsets {
    // Position offset (meters) in local/orbit space.
    Vector3 position;     // e.g. pelvis translation, leg extension
    // Rotation offset (quaternion) — incremental spin/lean.
    Quaternion rotation;  // e.g. spine twist, hip yaw
    // Scale factor (rarely used, but included for completeness).
    float scale;          // e.g. tail puff during sprint
};

// ---------------------------------------------------------------------
// Gait state for a single limb (leg or arm).
// ---------------------------------------------------------------------struct LimbGait {
    // Cycle progress [0, 1] across the gait period.
    float progress;                // 0 at start of step, 1 at end
    // Whether this limb is currently in contact with the ground.
    bool isGrounded;               // true when foot is planted
    // Target position/rotation for the limb tip (foot or hand).
    Vector3 targetPosition;        // world or local depending on usage
    float targetRotation;          // e.g. ankle roll, wrist twist
    // Contact timing fractions.
    float stanceDuration;   // fraction of gait cycle foot is on ground
    float swingDuration;    // fraction of gait cycle foot is off ground
};

// ---------------------------------------------------------------------
// Biped (Human) gait parameters — exposed as Inspector sliders.
// ---------------------------------------------------------------------struct BipedParameters {
    // How far the legs reach forward/back per step.
    float strideLength;     // meters (typical: 0.6..1.2)
    // How high the feet clear the ground.
    float stepHeight;       // meters (typical: 0.1..0.3)
    // How fast the gait cycles.
    float gaitFrequency;    // Hz (typical: 0.8..2.5 for walk/jog)
    // Vertical bounce amplitude.
    float bodyBobAmplitude; // meters (typical: 0.05..0.15)
    // Left-to-right hip swing.
    float hipSway;          // radians (typical: -0.2..0.2)
    // Arm swing amplitude.
    float armSwing;         // radians (typical: -0.3..0.3)
    // Spine lean forward/back.
    float spineLean;        // radians (typical: -0.3..0.3)
    // Breathing amplitude (chest expansion).
    float breathingAmplitude; // 0..1 proportion
    // Breathing frequency (cycles per second).
    float breathingFrequency; // Hz
};

// ---------------------------------------------------------------------
// Quadruped (Dog/Wolf) gait parameters.
// ---------------------------------------------------------------------struct QuadrupedParameters {
    // Stride length relative to body size.
    float strideLength;     // body lengths (typical: 1.5..3.0)
    // Step height relative to body size.
    float stepHeight;       // body fractions (typical: 0.1..0.3)
    // Gait frequency (cycles per second).
    float gaitFrequency;    // Hz (typical: 1.0..4.0 for trot)
    // Spine wave amplitude (how much the spine flexes).
    float spineWaveAmplitude; // radians (typical: 0.2..0.6)
    // Spine wave frequency (may differ from gait frequency).
    float spineWaveFrequency; // Hz
    // Tail/head bob amplitude.
    float bobAmplitude;     // radians (typical: 0.1..0.4)
    // Hip sway (left-right).
    float hipSway;          // radians (typical: -0.2..0.2)
};

// ---------------------------------------------------------------------
// Main ProceduralAnimator class.
// Synthesizes real-time skeletal/gait cycles without external mocap files.
// ---------------------------------------------------------------------class ProceduralAnimator final {
public:
    // Create a biped (human) animator.
    explicit ProceduralAnimator(bool isBiped = true);

    // Set parameters for the current gait type.
    void SetBipedParams(const BipedParams& params);
    void SetQuadParams(const QuadrupedParams& params);

    // Advance the gait simulation by dt seconds.
    // Returns the bone pose offsets for all bones.
    std::array<BoneOffsets, BoneCount()> Advance(float dt);

    // Reset the gait cycle (e.g., when transitioning walk->sprint).
    void Reset();

    // --- Bake/Save Animation Clip option ---
    // Sample the current offsets into a pose clip at the current frame.
    // Returns a pose snapshot (positions/rotations) for each bone.
    std::vector<Vector3> SamplePositions() const;
    std::vector<Quaternion> SampleRotations() const;

    // --- Accessors for binding ---
    [[nodiscard]] const BipedParameters& BipedParams() const { return m_bipedParams; }
    [[nodiscard]] const QuadrupedParameters& QuadParams() const { return m_quadParams; }

private:
    bool m_isBiped;
    BipedParams m_bipedParams;
    QuadrupedParams m_quadParams;

    // Internal gait state.
    struct GaitState {
        float progress;             // [0,1] across cycle
        float timer;                // accumulated time
        bool isInitialized;
    };
    GaitState m_gait;

    // Compute a sinusoidal wave for spine/leg animation.
    float SinWave(float freq, float t) const;

    // Clamp a value to [0,1].
    float Saturate(float v) const { return ag3d::Saturate(v); }
};

// ---------------------------------------------------------------------
// 1-Click WASD Binding struct.
// Wire this into PlayerController so attaching it to any entity automatically
// blends idle -> walk -> sprint from WASD input velocity and ground slope.
// ---------------------------------------------------------------------struct WASDBinding {
    // Reference to the procedural animator driving this entity.
    ProceduralAnimator* animator = nullptr;

    // The input velocity vector from WASD (might be already normalized or raw).
    Vector2 inputVelocity; // x=right/left, y=forward/backward

    // Ground slope angle (radians) facing the movement direction.
    float groundSlope; // >= 0, 0 = flat

    // Whether the entity is currently sprinting.
    bool isSprinting = false;

// ---------------------------------------------------------------------
// Inline implementations (kept in header for simplicity).
// ---------------------------------------------------------------------inline ProceduralAnimator::ProceduralAnimator(bool isBiped)
    : m_isBiped(isBiped) {
    if (m_isBiped) {
        // Default biped parameters: relaxed walk.
        m_bipedParams.strideLength = 0.8f;
        m_bipedParams.stepHeight = 0.15f;
        m_bipedParams.gaitFrequency = 1.2f;
        m_bipedParams.bodyBobAmplitude = 0.08f;
        m_bipedParams.hipSway = 0.0f;
        m_bipedParams.armSwing = 0.25f;
        m_bipedParams.spineLean = 0.0f;
        m_bipedParams.breathingAmplitude = 0.0f;
        m_bipedParams.breathingFrequency = 0.15f;
    } else {
        // Default quadruped parameters: trot.
        m_quadParams.strideLength = 2.5f;
        m_quadParams.stepHeight = 0.25f;
        m_quadParams.gaitFrequency = 2.0f;
        m_quadParams.spineWaveAmplitude = 0.4f;
        m_quadParams.spineWaveFrequency = 2.0f;
        m_quadParams.bobAmplitude = 0.2f;
        m_quadParams.hipSway = 0.0f;
    }
    m_gait.progress = 0.0f;
    m_gait.timer = 0.0f;
    m_gait.isInitialized = false;
}

inline void ProceduralAnimator::Reset() {
    m_gait.progress = 0.0f;
    m_gait.timer = 0.0f;
    m_gait.isInitialized = false;
}

inline float ProceduralAnimator::SinWave(float freq, float t) const {
    return std::sin(2.0f * ag3d::kPi * freq * t);
}

} // namespace ag3d::gameplay::animation
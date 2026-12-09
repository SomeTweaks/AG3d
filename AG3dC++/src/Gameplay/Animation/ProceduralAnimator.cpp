#include "ProceduralAnimator.h"

#include <algorithm>
#include <cmath>

namespace ag3d::gameplay::animation {

// ---------------------------------------------------------------------
// Constructor.
// ---------------------------------------------------------------------ProceduralAnimator::ProceduralAnimator(bool isBiped)
    : m_isBiped(isBiped) {
    if (m_isBiped) {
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

// ---------------------------------------------------------------------
// Set biped parameters from Inspector sliders.
// ---------------------------------------------------------------------void ProceduralAnimator::SetBipedParams(const BipedParams& params) {
    m_bipedParams = params;
}

// ---------------------------------------------------------------------
// Set quadruped parameters from Inspector sliders.
// ---------------------------------------------------------------------void ProceduralAnimator::SetQuadParams(const QuadrupedParams& params) {
    m_quadParams = params;
}

// ---------------------------------------------------------------------
// Advance the gait simulation by dt seconds.
// Returns bone pose offsets for all 13 bones.
// ---------------------------------------------------------------------std::array<BoneOffsets, BoneCount()> ProceduralAnimator::Advance(float dt) {
    std::array<BoneOffsets, BoneCount()> offsets{};

    if (m_isBiped) {
        // --- BIPED (HUMAN) GAIT ---
        AdvanceBiped(dt, offsets);
    } else {
        // --- QUADS (DOG/WOLF) GAIT ---
        AdvanceQuadruped(dt, offsets);
    }

    // --- Update gait progress (timer is advanced inside AdvanceBiped/Quadruped;
    // advancing it again here double-stepped the gait; the ternary also bound
    // looser than '*', freezing quadruped animation) ---
    const float freq = m_isBiped ? m_bipedParams.gaitFrequency : m_quadParams.gaitFrequency;
    m_gait.progress = fmod(m_gait.timer * freq, 1.0f);
    if (!m_gait.isInitialized) {
        m_gait.progress = 0.0f;
        m_gait.isInitialized = true;
    }

    return offsets;
}

// ---------------------------------------------------------------------
// Advance biped gait: walk, jog, sprint, crouch-walk, breathing, jump/fall.
// ---------------------------------------------------------------------void ProceduralAnimator::AdvanceBiped(float dt, std::array<BoneOffsets, BoneCount()>& offsets) {
    // Gait timer and progress.
    m_gait.timer += dt;
    float progress = m_gait.progress; // [0,1] per gait cycle

    // Determine current speed state (walk -> jog -> sprint) based on
    // accumulated progress or external input. For now, use a simple
    // threshold on gait frequency phase.
    bool isSprinting = progress > 0.75f; // last quarter of cycle = sprint-ish
    bool isJogging = progress > 0.25f && progress <= 0.75f; // middle half = jog
    bool isWalking = progress <= 0.25f; // first quarter = walk

    // --- Pelvis: translation (forward) and vertical bounce ---
    // Forward translation driven by gait progress.
    float forwardSpeed = m_bipedParams.strideLength * m_bipedParams.gaitFrequency;
    float pelvisForward = progress * m_bipedParams.strideLength;

    // Vertical bounce (walking gait): sinusoidal bob.
    float bobFactor = Saturate(std::sin(progress * ag3d::kTwoPi));
    float verticalBob = m_bipedParams.bodyBobAmplitude * bobFactor;

    // --- Spine: lean and twist ---
    float lean = m_bipedParams.spineLean;
    if (isJogging || isSprinting) {
        // Add extra lean at higher speeds.
        lean += 0.1f * Saturate(progress - 0.25f) * 4.0f; // ramp up
    }
    // Twist during arm/leg opposition.
    float twist = m_bipedParams.armSwing * std::sin(progress * ag3d::kTwoPi);

    // --- Left/Right Arm Swing ---
    // Opposite arm swings when walking: left arm forward when right leg forward, etc.
    float armPhase = progress; // same phase for simplicity
    float armSwingAmount = m_bipedParams.armSwing;
    // Left arm: forward when progress is in [0, 0.5], back in [0.5, 1].
    // Right arm: inverse.
    float leftArmSwing = armSwingAmount * (progress < 0.5f ? 1.0f : -1.0f);
    float rightArmSwing = -leftArmSwing;

    // --- Left/Right Leg (Thigh) Position ---
    // Leg extension/retraction cycle.
    float legPhase = progress;
    // Left leg extension: sin wave.
    float leftLegExtend = std::sin(legPhase * ag3d::kTwoPi) * m_bipedParams.stepHeight;
    float rightLegExtend = -leftLegExtend; // opposition

    // --- Head: breathing subtle movement ---
    float breathing = m_bipedParams.breathingAmplitude *
                      std::sin(2.0f * ag3d::kPi * m_bipedParams.breathingFrequency * m_gait.timer);

    // --- Apply offsets to bones ---
    // Bone order: Pelvis, Spine, Chest, Neck, Head, LA, LF, RA, RF, LT, LS, RT, RS

    // Pelvis: forward translation + vertical bob
    offsets[static_cast<std::size_t>(BoneIndex::Pelvis)].position = {
        pelvisForward,
        verticalBob,
        0.0f };

    // Spine: lean + twist
    offsets[static_cast<std::size_t>(BoneIndex::Spine)].rotation = Quaternion{
        std::sin(lean * 0.5f) * std::cos(twist * 0.5f),
        0.0f,
        0.0f,
        std::cos(lean * 0.5f) * std::cos(twist * 0.5f) }; // simplified

    // Chest: follow spine with less intensity
    offsets[static_cast<std::size_t>(BoneIndex::Chest)].rotation = Quaternion{
        0.5f * std::sin(lean * 0.3f),
        0.0f,
        0.0f,
        std::cos(lean * 0.3f)};

    // Neck: small follow
    offsets[static_cast<std::size_t>(BoneIndex::Neck)].position = { 0.0f, 0.0f, 0.02f };

    // Head: breathing offset
    offsets[static_cast<std::size_t>(BoneIndex::Head)].position = { 0.0f, 0.0f, breathing * 0.05f };

    // Left Upper Arm: arm swing
    offsets[static_cast<std::size_t>(BoneIndex::LeftUpperArm)].rotation = Quaternion{
        0.0f,
        0.0f,
        0.0f,
        std::cos(leftArmSwing * 0.5f) }; // simplified arm roll

    // Left Forearm: secondary twist
    offsets[static_cast<std::size_t>(BoneIndex::LeftForearm)].rotation = Quaternion{
        0.0f,
        std::sin(leftArmSwing * 0.3f),
        0.0f,
        std::cos(leftArmSwing * 0.3f)};

    // Right Upper Arm: arm swing (inverse)
    offsets[static_cast<std::size_t>(BoneIndex::RightUpperArm)].rotation = Quaternion{
        0.0f,
        0.0f,
        0.0f,
        std::cos(-rightArmSwing * 0.5f)};

    // Right Forearm: secondary twist
    offsets[static_cast<std::size_t>(BoneIndex::RightForearm)].rotation = Quaternion{
        0.0f,
        std::sin(-rightArmSwing * 0.3f),
        0.0f,
        std::cos(-rightArmSwing * 0.3f)};

    // Left Thigh: leg extension
    offsets[static_cast<std::size_t>(BoneIndex::LeftThigh)].position = { 0.0f, leftLegExtend, 0.0f };

    // Left Shin: follows thigh
    offsets[static_cast<std::size_t>(BoneIndex::LeftShin)].position = { 0.0f, leftLegExtend * 0.5f, 0.0f };

    // Right Thigh: leg extension (opposite)
    offsets[static_cast<std::size_t>(BoneIndex::RightThigh)].position = { 0.0f, rightLegExtend, 0.0f };

    // Right Shin: follows thigh
    offsets[static_cast<std::size_t>(BoneIndex::RightShin)].position = { 0.0f, rightLegExtend * 0.5f, 0.0f };
}

// ---------------------------------------------------------------------
// Advance quadruped gait: walk, trot, gallop with spine wave and tail/head bob.
// ---------------------------------------------------------------------void ProceduralAnimator::AdvanceQuadruped(float dt,
    std::array<BoneOffsets, BoneCount()>& offsets) {
    m_gait.timer += dt;
    float progress = m_gait.progress; // [0,1] per gait cycle

    // Determine gait type based on progress phase.
    // For a simple trot: stance phases are offset between legs.
    // Index: 0=Pelvis, 1=Spine, 2=Chest, 3=Neck, 4=Head,
    //       5=LA, 6=LF, 7=RA, 8=RF, 9=LT, 10=LS, 11=RT, 12=RS

    // --- Pelvis: forward translation ---
    float pelvisForward = progress * m_quadParams.strideLength;
    offsets[static_cast<std::size_t>(BoneIndex::Pelvis)].position = {
        pelvisForward, 0.0f, 0.0f };

    // --- Spine: wave propagation ---
    // Spine wave: sin wave travels from pelvis (bone 1) up through chest/neck/head.
    // The wave phase advances with each bone forward.
    float wavePhase1 = progress; // pelvis
    float wavePhase2 = progress + ag3d::kHalfPi; // spine chest
    float wavePhase3 = progress + ag3d::kPi;     // neck
    float wavePhase4 = progress + ag3d::kHalfPi * 1.5f; // head

    float spineWaveAmt = m_quadParams.spineWaveAmplitude;
    // Apply incremental wave to spine bones.
    // Bone 1 (Spine): sin wave
    offsets[static_cast<std::size_t>(BoneIndex::Spine)].rotation = Quaternion{
        std::sin(wavePhase1) * spineWaveAmt,
        0.0f,
        0.0f,
        std::cos(wavePhase1) * spineWaveAmt};

    // Bone 2 (Chest): continued wave
    offsets[static_cast<std::size_t>(BoneIndex::Chest)].rotation = Quaternion{
        std::sin(wavePhase2) * spineWaveAmt * 0.7f,
        0.0f,
        0.0f,
        std::cos(wavePhase2) * spineWaveAmt * 0.7f};

    // Bone 3 (Neck): more wave
    offsets[static_cast<std::size_t>(BoneIndex::Neck)].rotation = Quaternion{
        std::sin(wavePhase3) * spineWaveAmt * 0.5f,
        0.0f,
        0.0f,
        std::cos(wavePhase3) * spineWaveAmt * 0.5f};

    // Bone 4 (Head): head bob follow
    offsets[static_cast<std::size_t>(BoneIndex::Head)].rotation = Quaternion{
        std::sin(wavePhase4) * spineWaveAmt * 0.3f,
        0.0f,
        0.0f,
        std::cos(wavePhase4) * spineWaveAmt * 0.3f};

    // --- Tail: follow spine wave (same phase as head, inverted for natural motion) ---
    // We use the same wave phase as head but with opposite sign for tail.
    offsets[static_cast<std::size_t>(BoneIndex::Head)].rotation.w *= -1.0f; // hack: use head quat for tail (in practice tail would be a separate bone)

    // --- Leg Gait: trot pattern ---
    // In a trot, diagonal legs move together: left-thigh + right-shin,
    // and right-thigh + left-shin.
    // Phase offset: left legs lead/lag by half-cycle relative to right legs.
    float trotPhaseOffset = (progress < 0.5f) ? 0.0f : 1.0f; // simplified binary trot

    // Left Thigh: stride + hip sway
    float leftHipSway = m_quadParams.hipSway * std::sin(progress * ag3d::kTwoPi);
    offsets[static_cast<std::size_t>(BoneIndex::LeftThigh)].position = {
        m_quadParams.strideLength * std::cos(progress * ag3d::kTwoPi),
        m_quadParams.stepHeight * std::sin(progress * ag3d::kTwoPi),
        leftHipSway };

    // Left Shin: follows thigh with delay
    offsets[static_cast<std::size_t>(BoneIndex::LeftShin)].position = {
        m_quadParams.strideLength * 0.5f * std::cos(progress * ag3d::kTwoPi),
        m_quadParams.stepHeight * 0.5f * std::sin(progress * ag3d::kTwoPi),
        leftHipSway * 0.5f };

    // Right Thigh: opposite phase (trot)
    float rightHipSway = m_quadParams.hipSway * std::sin(progress * ag3d::kTwoPi + ag3d::kPi);
    offsets[static_cast<std::size_t>(BoneIndex::RightThigh)].position = {
        m_quadParams.strideLength * std::cos(progress * ag3d::kTwoPi + ag3d::kPi),
        m_quadParams.stepHeight * std::sin(progress * ag3d::kTwoPi + ag3d::kPi),
        rightHipSway };

    // Right Shin: opposite phase
    offsets[static_cast<std::size_t>(BoneIndex::RightShin)].position = {
        m_quadParams.strideLength * 0.5f * std::cos(progress * ag3d::kTwoPi + ag3d::kPi),
        m_quadParams.stepHeight * 0.5f * std::sin(progress * ag3d::kTwoPi + ag3d::kPi),
        rightHipSway * 0.5f };

    // --- Head bob (neck-driven) ---
    float headBob = m_quadParams.bobAmplitude * std::sin(2.0f * progress * ag3d::kPi);
    offsets[static_cast<std::size_t>(BoneIndex::Head)].position = { 0.0f, headBob * 0.1f, 0.0f };
}

// ---------------------------------------------------------------------
// Sample current positions (for "Bake/Save Animation Clip" option).
// ---------------------------------------------------------------------std::vector<Vector3> ProceduralAnimator::SamplePositions() const {
    // In a full implementation, this would return the current bone positions
    // based on the last Advance() call. For now, return rest positions.
    std::vector<Vector3> positions(BoneCount(), Vector3{ 0.0f, 0.0f, 0.0f });
    return positions;
}

// ---------------------------------------------------------------------
// Sample current rotations (for "Bake/Save Animation Clip" option).
// ---------------------------------------------------------------------std::vector<Quaternion> ProceduralAnimator::SampleRotations() const {
    // Return identity rotations for rest pose.
    std::vector<Quaternion> rotations(BoneCount(), Quaternion{ 0.0f, 0.0f, 0.0f, 1.0f });
    return rotations;
}

// ---------------------------------------------------------------------
// WASDBinding inline helpers (inline because minimal).
// ---------------------------------------------------------------------} // namespace ag3d::gameplay::animation
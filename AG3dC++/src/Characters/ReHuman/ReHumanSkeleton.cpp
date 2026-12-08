#include "ReHumanSkeleton.h"

#include <algorithm>
#include <cmath>

namespace ag3d::rehuman {
namespace {

[[nodiscard]] Vector3 SafeDir(const Vector3& direction, const Vector3& fallback) noexcept {
    return Normalize(direction, fallback);
}

struct FingerSpec {
    const char* name;
    float totalLength;
    float spread;
};

} // namespace

void ReHumanSkeleton::SetBone(ReHumanBone bone, ReHumanBone parent,
                              const Vector3& head, const Vector3& tail) noexcept {
    ReHumanBoneDef& definition = m_bones[BoneIndex(bone)];
    definition.name = "";
    definition.parent = parent;
    definition.restHead = head;
    definition.restTail = tail;
    definition.length = Distance(head, tail);
    if (definition.length <= kEpsilon) {
        definition.length = 0.001f;
    }
}

void ReHumanSkeleton::Clear() noexcept {
    m_bones = {};
    m_restLocal = {};
    m_bindWorld = {};
    m_bindInverse = {};
    m_built = false;
}

void ReHumanSkeleton::Build(const ReHumanDescriptor& descriptor) {
    ReHumanDescriptor d = descriptor;
    Sanitize(d);
    const ReHumanMetrics m = ComputeMetrics(d);

    const float h = d.heightMeters;
    const float torsoScale = d.torsoLengthScale;
    const float armScale = d.armLengthScale;
    const float legScale = d.legLengthScale;
    const float neckScale = d.neckLengthScale;

    // --- Torso ---------------------------------------------------------
    const float hipY = h * 0.53f;
    const Vector3 hipsHead{0.0f, hipY, 0.0f};
    const Vector3 spine01{0.0f, hipY + h * 0.035f * torsoScale, 0.0f};
    const Vector3 spine02{0.0f, hipY + h * 0.095f * torsoScale, h * 0.005f};
    const Vector3 spine03{0.0f, hipY + h * 0.155f * torsoScale, h * 0.008f};
    const Vector3 neck{0.0f, hipY + h * 0.275f * torsoScale, h * 0.004f};
    const Vector3 headBase{0.0f, neck.y + h * 0.050f * neckScale, 0.0f};
    const float headHeight = m.headHeight;
    const Vector3 headTop{0.0f, headBase.y + headHeight * 1.05f, 0.0f};
    const Vector3 headCenter{0.0f, headBase.y + headHeight * 0.52f,
                             m.headDepth * 0.05f};

    SetBone(ReHumanBone::Root, ReHumanBone::Root, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.1f});
    SetBone(ReHumanBone::Hips, ReHumanBone::Root, hipsHead, spine01);
    SetBone(ReHumanBone::Spine01, ReHumanBone::Hips, spine01, spine02);
    SetBone(ReHumanBone::Spine02, ReHumanBone::Spine01, spine02, spine03);
    SetBone(ReHumanBone::Spine03, ReHumanBone::Spine02, spine03, neck);
    SetBone(ReHumanBone::Neck, ReHumanBone::Spine03, neck, headBase);
    SetBone(ReHumanBone::Head, ReHumanBone::Neck, headBase, headTop);

    const Vector3 jawHead = headCenter + Vector3{0.0f, -headHeight * 0.20f,
                                                 m.headDepth * 0.18f};
    const Vector3 jawTail = headCenter + Vector3{0.0f, -headHeight * 0.34f,
                                                 m.headDepth * 0.38f};
    SetBone(ReHumanBone::Jaw, ReHumanBone::Head, jawHead, jawTail);

    // --- Eyes and lids -------------------------------------------------
    const float eyeX = m.eyeSeparation * 0.5f;
    const float eyeY = headCenter.y + headHeight * 0.055f;
    const float eyeZ = headCenter.z + m.headDepth * 0.34f + d.eyeDepth * 0.004f;
    const float eyeRadius = m.eyeRadius;
    const Vector3 leftEye{-eyeX, eyeY, eyeZ};
    const Vector3 rightEye{eyeX, eyeY, eyeZ};
    SetBone(ReHumanBone::LeftEye, ReHumanBone::Head, leftEye,
            leftEye + Vector3{0.0f, 0.0f, eyeRadius * 1.4f});
    SetBone(ReHumanBone::RightEye, ReHumanBone::Head, rightEye,
            rightEye + Vector3{0.0f, 0.0f, eyeRadius * 1.4f});
    SetBone(ReHumanBone::LeftUpperLid, ReHumanBone::Head,
            leftEye + Vector3{0.0f, eyeRadius * 0.55f, 0.0f},
            leftEye + Vector3{0.0f, eyeRadius * 0.20f, eyeRadius * 1.3f});
    SetBone(ReHumanBone::LeftLowerLid, ReHumanBone::Head,
            leftEye + Vector3{0.0f, -eyeRadius * 0.55f, 0.0f},
            leftEye + Vector3{0.0f, -eyeRadius * 0.20f, eyeRadius * 1.3f});
    SetBone(ReHumanBone::RightUpperLid, ReHumanBone::Head,
            rightEye + Vector3{0.0f, eyeRadius * 0.55f, 0.0f},
            rightEye + Vector3{0.0f, eyeRadius * 0.20f, eyeRadius * 1.3f});
    SetBone(ReHumanBone::RightLowerLid, ReHumanBone::Head,
            rightEye + Vector3{0.0f, -eyeRadius * 0.55f, 0.0f},
            rightEye + Vector3{0.0f, -eyeRadius * 0.20f, eyeRadius * 1.3f});

    // --- Shoulders and arms (A-pose) -----------------------------------
    const float shoulderY = neck.y - h * 0.015f;
    const float shoulderHalf = m.shoulderWidth * 0.5f;
    const float upperArmLen = h * 0.165f * armScale;
    const float lowerArmLen = h * 0.145f * armScale;
    const float palmLen = h * 0.055f * d.handScale;

    for (int sideIndex = 0; sideIndex < 2; ++sideIndex) {
        const float side = sideIndex == 0 ? -1.0f : 1.0f;
        const bool left = sideIndex == 0;
        const Vector3 shoulder{side * shoulderHalf, shoulderY, h * 0.005f};
        const Vector3 clavicleHead = spine03 + Vector3{0.0f, h * 0.010f, 0.0f};
        const Vector3 upperArmDir = SafeDir({side * 0.88f, -0.62f, 0.02f}, {side, 0.0f, 0.0f});
        const Vector3 lowerArmDir = SafeDir({side * 0.36f, -0.93f, 0.06f}, {0.0f, -1.0f, 0.0f});
        const Vector3 handDir = SafeDir({side * 0.16f, -0.985f, 0.06f}, {0.0f, -1.0f, 0.0f});

        const Vector3 elbow = shoulder + upperArmDir * upperArmLen;
        const Vector3 wrist = elbow + lowerArmDir * lowerArmLen;
        const Vector3 knuckles = wrist + handDir * palmLen;

        const ReHumanBone clavicle = left ? ReHumanBone::LeftClavicle : ReHumanBone::RightClavicle;
        const ReHumanBone upperArm = left ? ReHumanBone::LeftUpperArm : ReHumanBone::RightUpperArm;
        const ReHumanBone lowerArm = left ? ReHumanBone::LeftLowerArm : ReHumanBone::RightLowerArm;
        const ReHumanBone hand = left ? ReHumanBone::LeftHand : ReHumanBone::RightHand;

        SetBone(clavicle, ReHumanBone::Spine03, clavicleHead, shoulder);
        SetBone(upperArm, clavicle, shoulder, elbow);
        SetBone(lowerArm, upperArm, elbow, wrist);
        SetBone(hand, lowerArm, wrist, knuckles);

        // Fingers. `lateral` runs across the palm; offsets are ordered from
        // pinky to index so both hands use the same table.
        Vector3 lateral = SafeDir(Cross(handDir, {0.0f, 0.0f, 1.0f}), {1.0f, 0.0f, 0.0f});
        if (Dot(lateral, Vector3{side, 0.0f, 0.0f}) < 0.0f) {
            lateral = -lateral;
        }
        const float spacing = m.handLength * 0.115f;
        const float fingerBase = m.handLength * 0.46f;

        const FingerSpec fingers[4] = {
            {"Index", 0.93f, -1.5f},
            {"Middle", 1.00f, -0.5f},
            {"Ring", 0.94f, 0.5f},
            {"Pinky", 0.80f, 1.5f},
        };
        const ReHumanBone fingerBones[4][3] = {
            {left ? ReHumanBone::LeftIndex01 : ReHumanBone::RightIndex01,
             left ? ReHumanBone::LeftIndex02 : ReHumanBone::RightIndex02,
             left ? ReHumanBone::LeftIndex03 : ReHumanBone::RightIndex03},
            {left ? ReHumanBone::LeftMiddle01 : ReHumanBone::RightMiddle01,
             left ? ReHumanBone::LeftMiddle02 : ReHumanBone::RightMiddle02,
             left ? ReHumanBone::LeftMiddle03 : ReHumanBone::RightMiddle03},
            {left ? ReHumanBone::LeftRing01 : ReHumanBone::RightRing01,
             left ? ReHumanBone::LeftRing02 : ReHumanBone::RightRing02,
             left ? ReHumanBone::LeftRing03 : ReHumanBone::RightRing03},
            {left ? ReHumanBone::LeftPinky01 : ReHumanBone::RightPinky01,
             left ? ReHumanBone::LeftPinky02 : ReHumanBone::RightPinky02,
             left ? ReHumanBone::LeftPinky03 : ReHumanBone::RightPinky03},
        };
        const float phalanxFractions[3] = {0.45f, 0.32f, 0.23f};

        for (int finger = 0; finger < 4; ++finger) {
            const Vector3 base = knuckles
                + lateral * (fingers[finger].spread * spacing)
                + handDir * (h * 0.006f);
            const Vector3 fingerDir = SafeDir(handDir + lateral * (fingers[finger].spread * 0.035f),
                                              handDir);
            const float total = fingerBase * fingers[finger].totalLength;
            Vector3 head = base;
            for (int segment = 0; segment < 3; ++segment) {
                const Vector3 tail = head + fingerDir * (total * phalanxFractions[segment]);
                SetBone(fingerBones[finger][segment],
                        segment == 0 ? hand : fingerBones[finger][segment - 1],
                        head, tail);
                head = tail;
            }
        }

        // Thumb: sits on the body-facing side of the palm and points forward.
        const Vector3 thumbBase = knuckles
            + lateral * (-2.25f * spacing)
            + handDir * (h * 0.010f);
        const Vector3 thumbDir = SafeDir(handDir * 0.42f + lateral * (-0.80f)
                                             + Vector3{0.0f, 0.0f, 0.55f},
                                         handDir);
        const ReHumanBone thumbBones[3] = {
            left ? ReHumanBone::LeftThumb01 : ReHumanBone::RightThumb01,
            left ? ReHumanBone::LeftThumb02 : ReHumanBone::RightThumb02,
            left ? ReHumanBone::LeftThumb03 : ReHumanBone::RightThumb03,
        };
        const float thumbFractions[3] = {0.50f, 0.30f, 0.20f};
        const float thumbTotal = fingerBase * 0.74f;
        Vector3 thumbHead = thumbBase;
        for (int segment = 0; segment < 3; ++segment) {
            const Vector3 tail = thumbHead + thumbDir * (thumbTotal * thumbFractions[segment]);
            SetBone(thumbBones[segment],
                    segment == 0 ? hand : thumbBones[segment - 1],
                    thumbHead, tail);
            thumbHead = tail;
        }
    }

    // --- Legs ----------------------------------------------------------
    const float ankleY = h * 0.039f;
    const float kneeY = ankleY + h * 0.246f * legScale;
    const float hipJointY = kneeY + h * 0.245f * legScale;
    const float hipJointX = m.hipWidth * 0.28f;
    const float kneeX = m.hipWidth * 0.27f;
    const float ankleX = m.hipWidth * 0.25f;

    for (int sideIndex = 0; sideIndex < 2; ++sideIndex) {
        const float side = sideIndex == 0 ? -1.0f : 1.0f;
        const bool left = sideIndex == 0;
        const Vector3 hipJoint{side * hipJointX, hipJointY, 0.0f};
        const Vector3 knee{side * kneeX, kneeY, h * 0.010f};
        const Vector3 ankle{side * ankleX, ankleY, 0.0f};
        const Vector3 ball{side * ankleX, ankleY - h * 0.005f, m.footLength * 0.42f};
        const Vector3 toe{side * ankleX, ankleY - h * 0.009f, m.footLength * 0.80f};

        const ReHumanBone upperLeg = left ? ReHumanBone::LeftUpperLeg : ReHumanBone::RightUpperLeg;
        const ReHumanBone lowerLeg = left ? ReHumanBone::LeftLowerLeg : ReHumanBone::RightLowerLeg;
        const ReHumanBone foot = left ? ReHumanBone::LeftFoot : ReHumanBone::RightFoot;
        const ReHumanBone toeBone = left ? ReHumanBone::LeftToe : ReHumanBone::RightToe;

        SetBone(upperLeg, ReHumanBone::Hips, hipJoint, knee);
        SetBone(lowerLeg, upperLeg, knee, ankle);
        SetBone(foot, lowerLeg, ankle, ball);
        SetBone(toeBone, foot, ball, toe);
    }

    // --- Names, local bind data and inverse bind matrices ---------------
    struct NameEntry {
        ReHumanBone bone;
        const char* name;
    };
    const NameEntry names[] = {
        {ReHumanBone::Root, "root"}, {ReHumanBone::Hips, "hips"},
        {ReHumanBone::Spine01, "spine_01"}, {ReHumanBone::Spine02, "spine_02"},
        {ReHumanBone::Spine03, "spine_03"}, {ReHumanBone::Neck, "neck"},
        {ReHumanBone::Head, "head"}, {ReHumanBone::Jaw, "jaw"},
        {ReHumanBone::LeftEye, "eye_left"}, {ReHumanBone::RightEye, "eye_right"},
        {ReHumanBone::LeftUpperLid, "lid_upper_left"}, {ReHumanBone::LeftLowerLid, "lid_lower_left"},
        {ReHumanBone::RightUpperLid, "lid_upper_right"}, {ReHumanBone::RightLowerLid, "lid_lower_right"},
        {ReHumanBone::LeftClavicle, "clavicle_left"}, {ReHumanBone::LeftUpperArm, "upperarm_left"},
        {ReHumanBone::LeftLowerArm, "lowerarm_left"}, {ReHumanBone::LeftHand, "hand_left"},
        {ReHumanBone::LeftThumb01, "thumb_01_left"}, {ReHumanBone::LeftThumb02, "thumb_02_left"},
        {ReHumanBone::LeftThumb03, "thumb_03_left"}, {ReHumanBone::LeftIndex01, "index_01_left"},
        {ReHumanBone::LeftIndex02, "index_02_left"}, {ReHumanBone::LeftIndex03, "index_03_left"},
        {ReHumanBone::LeftMiddle01, "middle_01_left"}, {ReHumanBone::LeftMiddle02, "middle_02_left"},
        {ReHumanBone::LeftMiddle03, "middle_03_left"}, {ReHumanBone::LeftRing01, "ring_01_left"},
        {ReHumanBone::LeftRing02, "ring_02_left"}, {ReHumanBone::LeftRing03, "ring_03_left"},
        {ReHumanBone::LeftPinky01, "pinky_01_left"}, {ReHumanBone::LeftPinky02, "pinky_02_left"},
        {ReHumanBone::LeftPinky03, "pinky_03_left"},
        {ReHumanBone::RightClavicle, "clavicle_right"}, {ReHumanBone::RightUpperArm, "upperarm_right"},
        {ReHumanBone::RightLowerArm, "lowerarm_right"}, {ReHumanBone::RightHand, "hand_right"},
        {ReHumanBone::RightThumb01, "thumb_01_right"}, {ReHumanBone::RightThumb02, "thumb_02_right"},
        {ReHumanBone::RightThumb03, "thumb_03_right"}, {ReHumanBone::RightIndex01, "index_01_right"},
        {ReHumanBone::RightIndex02, "index_02_right"}, {ReHumanBone::RightIndex03, "index_03_right"},
        {ReHumanBone::RightMiddle01, "middle_01_right"}, {ReHumanBone::RightMiddle02, "middle_02_right"},
        {ReHumanBone::RightMiddle03, "middle_03_right"}, {ReHumanBone::RightRing01, "ring_01_right"},
        {ReHumanBone::RightRing02, "ring_02_right"}, {ReHumanBone::RightRing03, "ring_03_right"},
        {ReHumanBone::RightPinky01, "pinky_01_right"}, {ReHumanBone::RightPinky02, "pinky_02_right"},
        {ReHumanBone::RightPinky03, "pinky_03_right"},
        {ReHumanBone::LeftUpperLeg, "upperleg_left"}, {ReHumanBone::LeftLowerLeg, "lowerleg_left"},
        {ReHumanBone::LeftFoot, "foot_left"}, {ReHumanBone::LeftToe, "toe_left"},
        {ReHumanBone::RightUpperLeg, "upperleg_right"}, {ReHumanBone::RightLowerLeg, "lowerleg_right"},
        {ReHumanBone::RightFoot, "foot_right"}, {ReHumanBone::RightToe, "toe_right"},
    };
    for (const NameEntry& entry : names) {
        m_bones[BoneIndex(entry.bone)].name = entry.name;
    }

    for (std::size_t index = 0; index < kReHumanBoneCount; ++index) {
        const ReHumanBone bone = static_cast<ReHumanBone>(index);
        const ReHumanBone parent = m_bones[index].parent;
        const Vector3 parentHead = (bone == ReHumanBone::Root)
            ? Vector3{0.0f, 0.0f, 0.0f}
            : m_bones[BoneIndex(parent)].restHead;
        m_restLocal[index] = m_bones[index].restHead - parentHead;
        m_bindWorld[index] = MatrixTranslation(m_bones[index].restHead);
        m_bindInverse[index] = MatrixTranslation(-m_bones[index].restHead);
    }

    m_built = true;
}

Vector3 ReHumanSkeleton::RestDirection(ReHumanBone bone) const noexcept {
    const ReHumanBoneDef& definition = m_bones[BoneIndex(bone)];
    return Normalize(definition.restTail - definition.restHead, {0.0f, 1.0f, 0.0f});
}

float ReHumanSkeleton::DistanceSquaredToBone(const Vector3& point, ReHumanBone bone) const noexcept {
    const ReHumanBoneDef& definition = m_bones[BoneIndex(bone)];
    return DistanceSquaredToSegment(point, definition.restHead, definition.restTail);
}

} // namespace ag3d::rehuman

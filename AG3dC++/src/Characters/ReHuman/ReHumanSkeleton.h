#pragma once

#include "ReHumanTypes.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace ag3d::rehuman {

// Full humanoid rig used by ReHuman. The extra finger, toe, eye, lid and jaw
// bones are what make facial/lip-sync, eye tracking, blinking and articulated
// hands possible without a separate face rig.
enum class ReHumanBone : std::uint8_t {
    Root = 0,
    Hips,
    Spine01,
    Spine02,
    Spine03,
    Neck,
    Head,
    Jaw,

    LeftEye,
    RightEye,
    LeftUpperLid,
    LeftLowerLid,
    RightUpperLid,
    RightLowerLid,

    LeftClavicle,
    LeftUpperArm,
    LeftLowerArm,
    LeftHand,
    LeftThumb01,
    LeftThumb02,
    LeftThumb03,
    LeftIndex01,
    LeftIndex02,
    LeftIndex03,
    LeftMiddle01,
    LeftMiddle02,
    LeftMiddle03,
    LeftRing01,
    LeftRing02,
    LeftRing03,
    LeftPinky01,
    LeftPinky02,
    LeftPinky03,

    RightClavicle,
    RightUpperArm,
    RightLowerArm,
    RightHand,
    RightThumb01,
    RightThumb02,
    RightThumb03,
    RightIndex01,
    RightIndex02,
    RightIndex03,
    RightMiddle01,
    RightMiddle02,
    RightMiddle03,
    RightRing01,
    RightRing02,
    RightRing03,
    RightPinky01,
    RightPinky02,
    RightPinky03,

    LeftUpperLeg,
    LeftLowerLeg,
    LeftFoot,
    LeftToe,
    RightUpperLeg,
    RightLowerLeg,
    RightFoot,
    RightToe,

    Count,
};

inline constexpr std::size_t kReHumanBoneCount =
    static_cast<std::size_t>(ReHumanBone::Count);

[[nodiscard]] inline constexpr std::size_t BoneIndex(ReHumanBone bone) noexcept {
    return static_cast<std::size_t>(bone);
}

struct ReHumanBoneDef {
    const char* name = "";
    ReHumanBone parent = ReHumanBone::Root;
    Vector3 restHead{};
    Vector3 restTail{};
    float length = 0.0f;
};

// Rest-pose skeleton. Bone rotations are identity in the rest pose, which makes
// procedural animation and two-bone IK straightforward: a local rotation is
// simply the rotation applied to the bone's rest direction.
class ReHumanSkeleton final {
public:
    ReHumanSkeleton() = default;

    void Build(const ReHumanDescriptor& descriptor);
    void Clear() noexcept;

    [[nodiscard]] bool IsBuilt() const noexcept { return m_built; }
    [[nodiscard]] std::size_t BoneCount() const noexcept { return kReHumanBoneCount; }

    [[nodiscard]] const ReHumanBoneDef& Bone(ReHumanBone bone) const noexcept {
        return m_bones[BoneIndex(bone)];
    }
    [[nodiscard]] const char* Name(ReHumanBone bone) const noexcept {
        return m_bones[BoneIndex(bone)].name;
    }
    [[nodiscard]] ReHumanBone Parent(ReHumanBone bone) const noexcept {
        return m_bones[BoneIndex(bone)].parent;
    }
    [[nodiscard]] Vector3 RestHead(ReHumanBone bone) const noexcept {
        return m_bones[BoneIndex(bone)].restHead;
    }
    [[nodiscard]] Vector3 RestTail(ReHumanBone bone) const noexcept {
        return m_bones[BoneIndex(bone)].restTail;
    }
    [[nodiscard]] float RestLength(ReHumanBone bone) const noexcept {
        return m_bones[BoneIndex(bone)].length;
    }
    [[nodiscard]] Vector3 RestDirection(ReHumanBone bone) const noexcept;
    [[nodiscard]] Vector3 RestLocalTranslation(ReHumanBone bone) const noexcept {
        return m_restLocal[BoneIndex(bone)];
    }
    [[nodiscard]] const Matrix4x4& BindWorld(ReHumanBone bone) const noexcept {
        return m_bindWorld[BoneIndex(bone)];
    }
    [[nodiscard]] const Matrix4x4& BindInverse(ReHumanBone bone) const noexcept {
        return m_bindInverse[BoneIndex(bone)];
    }

    // Segment distance used by skin-weight generation and hair collision.
    [[nodiscard]] float DistanceSquaredToBone(const Vector3& point, ReHumanBone bone) const noexcept;

    [[nodiscard]] const std::array<ReHumanBoneDef, kReHumanBoneCount>& Bones() const noexcept {
        return m_bones;
    }

private:
    void SetBone(ReHumanBone bone, ReHumanBone parent,
                 const Vector3& head, const Vector3& tail) noexcept;

    std::array<ReHumanBoneDef, kReHumanBoneCount> m_bones{};
    std::array<Vector3, kReHumanBoneCount> m_restLocal{};
    std::array<Matrix4x4, kReHumanBoneCount> m_bindWorld{};
    std::array<Matrix4x4, kReHumanBoneCount> m_bindInverse{};
    bool m_built = false;
};

} // namespace ag3d::rehuman

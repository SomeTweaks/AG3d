#include "ReHumanGroom.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace ag3d::rehuman {
namespace {

// Hash function for clump ID generation (C++ version)
float Hash21(const Vector2& p) noexcept
{
    Vector2 v = {std::fmod(p.x * 123.34f, 1.0f), std::fmod(p.y * 456.21f, 1.0f)};
    if (v.x < 0.0f) v.x += 1.0f;
    if (v.y < 0.0f) v.y += 1.0f;
    v.x += v.x * (v.x + 45.32f) + v.y * (v.y + 45.32f);
    v.y += v.x * (v.x + 45.32f) + v.y * (v.y + 45.32f);
    float result = v.x * v.y;
    result = std::fmod(result, 1.0f);
    if (result < 0.0f) result += 1.0f;
    return result;
}

struct HeadFrame {
    Vector3 center{};
    Vector3 radii{};
};

[[nodiscard]] HeadFrame MakeHeadFrame(const ReHumanSkeleton& skeleton,
                                      const ReHumanMetrics& m) {
    const Vector3 base = skeleton.RestHead(ReHumanBone::Head);
    const Vector3 top = skeleton.RestTail(ReHumanBone::Head);
    HeadFrame frame;
    frame.center = {0.0f, (base.y + top.y) * 0.5f, m.headDepth * 0.05f};
    frame.radii = {m.headWidth * 0.5f, m.headHeight * 0.5f, m.headDepth * 0.5f};
    return frame;
}

[[nodiscard]] Vector3 EllipsoidPoint(const HeadFrame& frame,
                                     float theta, float phi) noexcept {
    const float sinTheta = std::sin(theta);
    return frame.center + Vector3{
        frame.radii.x * sinTheta * std::cos(phi),
        frame.radii.y * std::cos(theta),
        frame.radii.z * sinTheta * std::sin(phi),
    };
}

[[nodiscard]] Vector3 EllipsoidNormal(const HeadFrame& frame, const Vector3& point) noexcept {
    const Vector3 local = point - frame.center;
    return Normalize({
        local.x / (frame.radii.x * frame.radii.x),
        local.y / (frame.radii.y * frame.radii.y),
        local.z / (frame.radii.z * frame.radii.z),
    }, {0.0f, 1.0f, 0.0f});
}

[[nodiscard]] Vector3 PushOutsideHead(const HeadFrame& frame, const Vector3& point,
                                      float margin = 1.02f) noexcept {
    const Vector3 local = point - frame.center;
    const float x = local.x / std::max(frame.radii.x, kEpsilon);
    const float y = local.y / std::max(frame.radii.y, kEpsilon);
    const float z = local.z / std::max(frame.radii.z, kEpsilon);
    const float distance = std::sqrt(x * x + y * y + z * z);
    if (distance >= margin || distance <= kEpsilon) {
        return point;
    }
    const float scale = margin / distance;
    return frame.center + local * scale;
}

[[nodiscard]] Vector4 HairColor(const ReHumanDescriptor& d, float variation) noexcept {
    const float grey = Saturate(d.hairGrey + variation);
    return {
        Lerp(d.hairColor.x, 0.74f, grey),
        Lerp(d.hairColor.y, 0.72f, grey),
        Lerp(d.hairColor.z, 0.70f, grey),
        1.0f,
    };
}

[[nodiscard]] ReHumanVertex MakeCardVertex(const Vector3& position,
                                           const Vector3& normal,
                                           const Vector3& tangent,
                                           const Vector2& uv,
                                           const Vector4& color,
                                           ReHumanBone bone) {
    ReHumanVertex vertex;
    vertex.position = position;
    vertex.normal = normal;
    vertex.uv = uv;
    vertex.tangent = {tangent.x, tangent.y, tangent.z, 1.0f};
    vertex.color = color;
    vertex.boneIndices[0] = static_cast<std::uint32_t>(BoneIndex(bone));
    vertex.boneWeights[0] = 1.0f;
    return vertex;
}

struct CardOptions {
    int segments = 8;
    int cardsPerGuide = 2;
    float widthScale = 1.0f;
    float lengthScale = 1.0f;
    float gravity = 0.18f;
    float wave = 0.0f;
    float curl = 0.0f;
    float frizz = 0.1f;
    float cardSeparation = 0.7f;
};

[[nodiscard]] float StyleLength(const ReHumanDescriptor& d) noexcept {
    switch (d.hairStyle) {
    case HairStyle::Bald: return 0.0f;
    case HairStyle::BuzzCut: return 0.012f;
    case HairStyle::ShortCrop: return 0.055f;
    case HairStyle::Fade: return 0.045f;
    case HairStyle::Pompadour: return 0.095f;
    case HairStyle::SidePart: return 0.075f;
    case HairStyle::LongStraight: return 0.34f;
    case HairStyle::LongWavy: return 0.32f;
    case HairStyle::Curly: return 0.16f;
    case HairStyle::Braids: return 0.42f;
    case HairStyle::Bun: return 0.26f;
    case HairStyle::Ponytail: return 0.30f;
    }
    return 0.06f;
}

[[nodiscard]] int StyleGuideCount(const ReHumanDescriptor& d, LodLevel lod) noexcept {
    if (d.hairStyle == HairStyle::Bald || d.hairDensity <= 0.0f) {
        return 0;
    }
    int base = 0;
    switch (lod) {
    case LodLevel::Cinematic: base = 900; break;
    case LodLevel::Hero: base = 520; break;
    case LodLevel::Gameplay: base = 240; break;
    case LodLevel::Background: base = 90; break;
    case LodLevel::Proxy: base = 0; break;
    }
    const float styleScale = d.hairStyle == HairStyle::BuzzCut ? 0.7f
                          : d.hairStyle == HairStyle::Braids ? 0.55f
                          : 1.0f;
    return static_cast<int>(static_cast<float>(base) * (0.35f + d.hairDensity * 0.65f) * styleScale);
}

[[nodiscard]] CardOptions OptionsForStyle(const ReHumanDescriptor& d, LodLevel lod) noexcept {
    CardOptions options;
    switch (lod) {
    case LodLevel::Cinematic: options.segments = 14; options.cardsPerGuide = 3; break;
    case LodLevel::Hero: options.segments = 11; options.cardsPerGuide = 2; break;
    case LodLevel::Gameplay: options.segments = 7; options.cardsPerGuide = 1; break;
    case LodLevel::Background: options.segments = 5; options.cardsPerGuide = 1; break;
    case LodLevel::Proxy: options.segments = 3; options.cardsPerGuide = 1; break;
    }
    options.frizz = d.hairFrizz;
    options.lengthScale = 1.0f;
    switch (d.hairStyle) {
    case HairStyle::LongWavy:
        options.wave = 1.0f;
        options.gravity = 0.35f;
        break;
    case HairStyle::Curly:
        options.curl = 1.0f;
        options.gravity = 0.30f;
        options.frizz = std::max(options.frizz, 0.35f);
        break;
    case HairStyle::Braids:
        options.widthScale = 2.4f;
        options.gravity = 0.4f;
        options.cardsPerGuide = std::max(1, options.cardsPerGuide / 2);
        break;
    case HairStyle::Pompadour:
        options.gravity = -0.15f;
        break;
    case HairStyle::Bun:
    case HairStyle::Ponytail:
        options.gravity = 0.12f;
        break;
    default:
        break;
    }
    return options;
}

[[nodiscard]] Vector3 StyleTarget(const ReHumanDescriptor& d,
                                  const Vector3& normal,
                                  const Vector3& local) noexcept {
    const float side = local.x >= 0.0f ? 1.0f : -1.0f;
    switch (d.hairStyle) {
    case HairStyle::Bald:
    case HairStyle::BuzzCut:
    case HairStyle::ShortCrop:
        return {0.0f, -1.0f, 0.05f};
    case HairStyle::Fade:
        return {0.0f, -1.0f, 0.0f};
    case HairStyle::Pompadour:
        return {0.0f, 0.55f, 0.65f};
    case HairStyle::SidePart:
        return {side * 0.55f, -0.55f, 0.25f};
    case HairStyle::LongStraight:
        return {0.0f, -1.0f, 0.03f};
    case HairStyle::LongWavy:
        return {0.0f, -1.0f, 0.04f};
    case HairStyle::Curly:
        return {0.0f, -1.0f, 0.0f};
    case HairStyle::Braids:
        return {0.0f, -1.0f, -0.08f};
    case HairStyle::Bun:
        return {0.0f, 0.10f, -0.85f};
    case HairStyle::Ponytail:
        return {0.0f, -0.25f, -0.92f};
    }
    (void)normal;
    return {0.0f, -1.0f, 0.0f};
}

void BuildGuide(const ReHumanDescriptor& d,
                const HeadFrame& head,
                const Vector3& root,
                const Vector3& normal,
                const CardOptions& options,
                DeterministicRng& rng,
                ReHumanHairGuide& guide) {
    const float length = std::max(StyleLength(d), d.hairLength) * options.lengthScale
                       * rng.NextRange(0.82f, 1.16f);
    const int segments = std::max(3, options.segments);
    const float stepLength = length / static_cast<float>(segments - 1);
    const Vector3 target = Normalize(StyleTarget(d, normal, root - head.center),
                                     {0.0f, -1.0f, 0.0f});
    const Vector3 side = Normalize(Cross(normal, {0.0f, 1.0f, 0.0f}), {1.0f, 0.0f, 0.0f});
    const float wavePhase = rng.NextRange(0.0f, kTwoPi);
    Vector3 direction = Normalize(normal * 0.6f + target * 0.4f, target);
    Vector3 point = root;
    guide.points.reserve(static_cast<std::size_t>(segments));
    guide.widths.reserve(static_cast<std::size_t>(segments));
    guide.rootNormal = normal;
    guide.color = HairColor(d, rng.NextRange(-0.03f, 0.03f));

    // Assign clump ID based on root position for strand clumping
    const float clumpScale = d.hairClumpScale * 50.0f;
    const Vector2 clumpUV = {root.x * clumpScale, root.z * clumpScale};
    guide.clumpId = Hash21(clumpUV);

    const float rootWidth = (d.hairStyle == HairStyle::Braids ? 0.026f : 0.011f)
                          * options.widthScale * rng.NextRange(0.8f, 1.2f);
    for (int segment = 0; segment < segments; ++segment) {
        const float t = static_cast<float>(segment) / static_cast<float>(segments - 1);
        guide.points.push_back(point);
        guide.widths.push_back(Lerp(rootWidth, rootWidth * 0.12f, t));
        if (segment + 1 >= segments) {
            break;
        }
        const Vector3 desired = Normalize(Lerp(normal, target, Saturate(t * 1.6f)),
                                          target);
        const Vector3 noise{
            rng.NextRange(-1.0f, 1.0f),
            rng.NextRange(-1.0f, 1.0f),
            rng.NextRange(-1.0f, 1.0f),
        };
        direction = Normalize(direction * 0.55f
                              + desired * 0.45f
                              + noise * (options.frizz * 0.45f)
                              + Vector3{0.0f, -1.0f, 0.0f} * options.gravity, desired);
        point += direction * stepLength;

        if (options.wave > 0.0f) {
            point += side * std::sin(t * kPi * 4.5f + wavePhase) * length * 0.045f;
        }
        if (options.curl > 0.0f) {
            const float angle = t * kPi * 9.0f + wavePhase;
            point += side * std::sin(angle) * length * 0.10f;
            point += normal * std::cos(angle) * length * 0.06f;
        }
        point = PushOutsideHead(head, point, 1.015f);
    }
}

void AddCards(const ReHumanDescriptor& d,
              const HeadFrame& head,
              const ReHumanHairGuide& guide,
              const CardOptions& options,
              ReHumanGroomPart& part,
              std::uint32_t& cardCount) {
    if (guide.points.size() < 2) {
        return;
    }
    const int cards = std::max(1, options.cardsPerGuide);
    for (int card = 0; card < cards; ++card) {
        const float cardOffset = (static_cast<float>(card) - (static_cast<float>(cards) - 1.0f) * 0.5f)
                               * options.cardSeparation;
        std::vector<std::uint32_t> left;
        std::vector<std::uint32_t> right;
        left.reserve(guide.points.size());
        right.reserve(guide.points.size());
        for (std::size_t index = 0; index < guide.points.size(); ++index) {
            const Vector3 previous = guide.points[index == 0 ? 0 : index - 1];
            const Vector3 next = guide.points[std::min(index + 1, guide.points.size() - 1)];
            const Vector3 tangent = Normalize(next - previous, {0.0f, -1.0f, 0.0f});
            const Vector3 normal = EllipsoidNormal(head, guide.points[index]);
            Vector3 side = Normalize(Cross(tangent, normal), {1.0f, 0.0f, 0.0f});
            const float width = guide.widths[index];
            const Vector3 center = guide.points[index] + side * (width * cardOffset);
            const Vector3 leftPoint = center - side * width;
            const Vector3 rightPoint = center + side * width;
            const float v = static_cast<float>(index)
                          / static_cast<float>(guide.points.size() - 1);
            left.push_back(static_cast<std::uint32_t>(part.vertices.size()));
            part.vertices.push_back(MakeCardVertex(leftPoint, normal, tangent,
                                                   {0.0f, v}, guide.color,
                                                   ReHumanBone::Head));
            right.push_back(static_cast<std::uint32_t>(part.vertices.size()));
            part.vertices.push_back(MakeCardVertex(rightPoint, normal, tangent,
                                                   {1.0f, v}, guide.color,
                                                   ReHumanBone::Head));
        }
        for (std::size_t index = 0; index + 1 < left.size(); ++index) {
            const std::uint32_t l0 = left[index];
            const std::uint32_t r0 = right[index];
            const std::uint32_t l1 = left[index + 1];
            const std::uint32_t r1 = right[index + 1];
            part.indices.push_back(l0);
            part.indices.push_back(r0);
            part.indices.push_back(l1);
            part.indices.push_back(r0);
            part.indices.push_back(r1);
            part.indices.push_back(l1);
        }
        ++cardCount;
    }
    (void)d;
}

void AddFacialHair(const ReHumanDescriptor& d,
                   const HeadFrame& head,
                   const ReHumanSkeleton& skeleton,
                   LodLevel lod,
                   DeterministicRng& rng,
                   ReHumanGroomPart& part,
                   std::uint32_t& guideCount,
                   std::uint32_t& cardCount) {
    if (d.facialHair == FacialHair::None || d.facialHairDensity <= 0.0f) {
        return;
    }
    int target = lod == LodLevel::Cinematic ? 150
               : lod == LodLevel::Hero ? 90
               : lod == LodLevel::Gameplay ? 40
               : lod == LodLevel::Background ? 12 : 0;
    target = static_cast<int>(static_cast<float>(target) * d.facialHairDensity);
    if (target <= 0) {
        return;
    }
    const int segments = lod == LodLevel::Cinematic ? 5 : lod == LodLevel::Hero ? 4 : 3;
    for (int index = 0; index < target; ++index) {
        const float u = (static_cast<float>(index) + 0.5f) / static_cast<float>(target);
        const float phi = kHalfPi + (u - 0.5f) * 2.2f + rng.NextRange(-0.2f, 0.2f);
        const float theta = kHalfPi * 0.78f + rng.NextRange(-0.15f, 0.22f);
        Vector3 root = EllipsoidPoint(head, theta, phi);
        if (root.z < head.center.z + head.radii.z * 0.15f) {
            continue;
        }
        root.y -= head.radii.y * 0.05f;
        const Vector3 normal = EllipsoidNormal(head, root);
        const Vector3 down{0.0f, -1.0f, 0.0f};
        ReHumanHairGuide guide;
        guide.rootNormal = normal;
        guide.color = HairColor(d, rng.NextRange(-0.02f, 0.02f));
        guide.facial = true;
        const float length = d.facialHair == FacialHair::Stubble ? 0.009f
                           : d.facialHair == FacialHair::Mustache ? 0.020f
                           : d.facialHair == FacialHair::Goatee ? 0.028f
                           : d.facialHair == FacialHair::Beard ? 0.045f : 0.060f;
        Vector3 point = root;
        Vector3 direction = Normalize(normal * 0.5f + down * 0.5f, down);
        for (int segment = 0; segment < segments; ++segment) {
            const float t = static_cast<float>(segment) / static_cast<float>(segments - 1);
            guide.points.push_back(point);
            guide.widths.push_back(Lerp(0.0045f, 0.0015f, t));
            point += direction * (length / static_cast<float>(segments - 1));
            direction = Normalize(direction + Vector3{0.0f, -0.35f, 0.0f}
                                  + Vector3{rng.NextRange(-0.1f, 0.1f), 0.0f,
                                            rng.NextRange(-0.1f, 0.1f)}, down);
            point = PushOutsideHead(head, point, 1.01f);
        }
        CardOptions options;
        options.cardsPerGuide = 1;
        options.cardSeparation = 0.0f;
        AddCards(d, head, guide, options, part, cardCount);
        ++guideCount;
    }
    (void)skeleton;
}

void AddEyebrows(const ReHumanDescriptor& d,
                 const HeadFrame& head,
                 const ReHumanMetrics& m,
                 LodLevel lod,
                 DeterministicRng& rng,
                 ReHumanGroomPart& part,
                 std::uint32_t& cardCount) {
    const int count = lod == LodLevel::Cinematic ? 80
                    : lod == LodLevel::Hero ? 52
                    : lod == LodLevel::Gameplay ? 24
                    : lod == LodLevel::Background ? 8 : 0;
    if (count <= 0 || d.eyebrowDensity <= 0.0f) {
        return;
    }
    const float eyeY = head.center.y + m.headHeight * 0.055f;
    const float eyeZ = head.center.z + m.headDepth * 0.34f;
    for (int sideIndex = 0; sideIndex < 2; ++sideIndex) {
        const float side = sideIndex == 0 ? -1.0f : 1.0f;
        for (int index = 0; index < count / 2; ++index) {
            const float t = (static_cast<float>(index) + 0.5f) / static_cast<float>(count / 2);
            const float x = side * (m.eyeSeparation * 0.5f + (t - 0.5f) * m.headWidth * 0.34f);
            const float browY = eyeY + m.headHeight * (0.075f - t * 0.012f);
            const float browZ = eyeZ + m.headDepth * 0.04f;
            const Vector3 root{x, browY, browZ};
            const Vector3 normal = EllipsoidNormal(head, root);
            ReHumanHairGuide guide;
            guide.rootNormal = normal;
            guide.color = HairColor(d, 0.02f);
            guide.facial = true;
            const float length = (0.012f + d.eyebrowThickness * 0.010f)
                               * rng.NextRange(0.75f, 1.2f);
            const Vector3 direction = Normalize(Vector3{side * 0.7f, 0.15f, 0.1f}, {1.0f, 0.0f, 0.0f});
            Vector3 point = root;
            for (int segment = 0; segment < 3; ++segment) {
                guide.points.push_back(point);
                guide.widths.push_back(Lerp(0.0042f, 0.0012f,
                                            static_cast<float>(segment) / 2.0f));
                point += direction * (length / 2.0f);
            }
            CardOptions options;
            options.cardsPerGuide = 1;
            options.cardSeparation = 0.0f;
            AddCards(d, head, guide, options, part, cardCount);
        }
    }
}

void AddEyelashes(const ReHumanDescriptor& d,
                  const HeadFrame& head,
                  const ReHumanMetrics& m,
                  LodLevel lod,
                  DeterministicRng& rng,
                  ReHumanGroomPart& part,
                  std::uint32_t& cardCount) {
    const int count = lod == LodLevel::Cinematic ? 44
                    : lod == LodLevel::Hero ? 28
                    : lod == LodLevel::Gameplay ? 12 : 0;
    if (count <= 0) {
        return;
    }
    const float eyeY = head.center.y + m.headHeight * 0.055f;
    const float eyeZ = head.center.z + m.headDepth * 0.34f;
    for (int sideIndex = 0; sideIndex < 2; ++sideIndex) {
        const float side = sideIndex == 0 ? -1.0f : 1.0f;
        for (int index = 0; index < count / 2; ++index) {
            const float t = (static_cast<float>(index) + 0.5f) / static_cast<float>(count / 2);
            const float angle = -kHalfPi + t * kPi;
            const Vector3 root{
                side * m.eyeSeparation * 0.5f + std::cos(angle) * m.eyeRadius * 0.9f,
                eyeY + std::sin(angle) * m.eyeRadius * 0.55f,
                eyeZ + m.eyeRadius * 0.8f,
            };
            ReHumanHairGuide guide;
            guide.rootNormal = {0.0f, 0.0f, 1.0f};
            guide.color = HairColor(d, 0.04f);
            guide.facial = true;
            const Vector3 direction = Normalize(Vector3{side * 0.35f, 0.55f, 0.75f},
                                                {0.0f, 1.0f, 0.0f});
            Vector3 point = root;
            for (int segment = 0; segment < 3; ++segment) {
                guide.points.push_back(point);
                guide.widths.push_back(Lerp(0.0018f, 0.0005f,
                                            static_cast<float>(segment) / 2.0f));
                point += direction * (m.eyeRadius * 0.55f);
            }
            CardOptions options;
            options.cardsPerGuide = 1;
            options.cardSeparation = 0.0f;
            AddCards(d, head, guide, options, part, cardCount);
        }
    }
    (void)rng;
}

} // namespace

void ReHumanGroom::Clear() noexcept {
    guides.clear();
    parts.clear();
    guideCount = 0;
    cardCount = 0;
    strandCountEstimate = 0;
}

void ReHumanGroom::Generate(const ReHumanDescriptor& descriptor,
                            const ReHumanSkeleton& skeleton,
                            LodLevel lod) {
    Clear();
    ReHumanDescriptor d = descriptor;
    Sanitize(d);
    const ReHumanMetrics m = ComputeMetrics(d);
    const HeadFrame head = MakeHeadFrame(skeleton, m);
    DeterministicRng rng(HashCombine(d.seed, 0x52454855u));
    const CardOptions options = OptionsForStyle(d, lod);
    const int targetGuides = StyleGuideCount(d, lod);

    if (targetGuides > 0) {
        ReHumanGroomPart& hairPart = parts.emplace_back();
        hairPart.name = "hair";
        hairPart.material = ReHumanMaterialSlot::Hair;
        const float maxTheta = d.hairStyle == HairStyle::BuzzCut || d.hairStyle == HairStyle::Fade
            ? kPi * 0.34f
            : d.hairStyle == HairStyle::LongStraight || d.hairStyle == HairStyle::LongWavy
                || d.hairStyle == HairStyle::Braids || d.hairStyle == HairStyle::Bun
                || d.hairStyle == HairStyle::Ponytail
                ? kPi * 0.47f
                : kPi * 0.39f;
        for (int index = 0; index < targetGuides * 3 && static_cast<int>(guides.size()) < targetGuides; ++index) {
            const float u = (static_cast<float>(index) + 0.5f)
                          / static_cast<float>(targetGuides * 3);
            const float theta = std::acos(1.0f - u * 0.90f) * (maxTheta / (kPi * 0.5f));
            const float phi = static_cast<float>(index) * 2.39996323f
                            + rng.NextRange(-0.3f, 0.3f);
            const Vector3 local{
                std::sin(theta) * std::cos(phi),
                std::cos(theta),
                std::sin(theta) * std::sin(phi),
            };
            // Keep hair off the face.
            if (local.z > 0.30f && local.y < 0.20f) {
                continue;
            }
            if (local.z > 0.10f && local.y > 0.35f
                && rng.NextFloat01() < d.hairlineRecession * 0.8f) {
                continue;
            }
            Vector3 root = EllipsoidPoint(head, theta, phi);
            root += Vector3{rng.NextRange(-1.0f, 1.0f), rng.NextRange(-1.0f, 1.0f),
                            rng.NextRange(-1.0f, 1.0f)} * (m.headWidth * 0.004f);
            const Vector3 normal = EllipsoidNormal(head, root);
            ReHumanHairGuide guide;
            BuildGuide(d, head, root, normal, options, rng, guide);
            guides.push_back(std::move(guide));
            AddCards(d, head, guides.back(), options, hairPart, cardCount);
        }
        guideCount = static_cast<std::uint32_t>(guides.size());
        strandCountEstimate = static_cast<std::uint32_t>(
            static_cast<float>(guideCount) * (12.0f + d.hairDensity * 45.0f));
    }

    if (d.facialHair != FacialHair::None && d.facialHairDensity > 0.0f) {
        ReHumanGroomPart& beardPart = parts.emplace_back();
        beardPart.name = "facial_hair";
        beardPart.material = ReHumanMaterialSlot::Hair;
        AddFacialHair(d, head, skeleton, lod, rng, beardPart, guideCount, cardCount);
    }

    if (d.eyebrowDensity > 0.0f) {
        ReHumanGroomPart& browPart = parts.emplace_back();
        browPart.name = "eyebrows";
        browPart.material = ReHumanMaterialSlot::Eyebrows;
        AddEyebrows(d, head, m, lod, rng, browPart, cardCount);
    }

    if (lod == LodLevel::Cinematic || lod == LodLevel::Hero || lod == LodLevel::Gameplay) {
        ReHumanGroomPart& lashPart = parts.emplace_back();
        lashPart.name = "eyelashes";
        lashPart.material = ReHumanMaterialSlot::Eyelashes;
        AddEyelashes(d, head, m, lod, rng, lashPart, cardCount);
    }

    // Drop empty parts.
    parts.erase(std::remove_if(parts.begin(), parts.end(),
                               [](const ReHumanGroomPart& part) {
                                   return part.vertices.empty() || part.indices.empty();
                               }),
                parts.end());
}

void ReHumanGroom::AppendToMesh(ReHumanMesh& mesh, const ReHumanSkeleton& skeleton) const {
    (void)skeleton;
    for (const ReHumanGroomPart& part : parts) {
        if (part.vertices.empty() || part.indices.empty()) {
            continue;
        }
        const std::uint32_t vertexOffset = static_cast<std::uint32_t>(mesh.vertices.size());
        const std::uint32_t indexStart = static_cast<std::uint32_t>(mesh.indices.size());
        mesh.vertices.insert(mesh.vertices.end(), part.vertices.begin(), part.vertices.end());
        for (std::uint32_t index : part.indices) {
            mesh.indices.push_back(vertexOffset + index);
        }
        ReHumanSubmesh submesh;
        submesh.name = part.name;
        submesh.material = part.material;
        submesh.indexStart = indexStart;
        submesh.indexCount = static_cast<std::uint32_t>(mesh.indices.size()) - indexStart;
        mesh.submeshes.push_back(std::move(submesh));
        mesh.bounds.minimum = Min(mesh.bounds.minimum,
                                  [&]() {
                                      Vector3 minimum = part.vertices.front().position;
                                      for (const ReHumanVertex& vertex : part.vertices) {
                                          minimum = Min(minimum, vertex.position);
                                      }
                                      return minimum;
                                  }());
        mesh.bounds.maximum = Max(mesh.bounds.maximum,
                                  [&]() {
                                      Vector3 maximum = part.vertices.front().position;
                                      for (const ReHumanVertex& vertex : part.vertices) {
                                          maximum = Max(maximum, vertex.position);
                                      }
                                      return maximum;
                                  }());
    }
}

bool ReHumanGroom::Validate(std::string* error) const {
    auto fail = [&](const std::string& message) {
        if (error != nullptr) {
            *error = message;
        }
        return false;
    };
    for (const ReHumanGroomPart& part : parts) {
        if (part.vertices.empty() != part.indices.empty()) {
            return fail("groom part has mismatched vertices/indices");
        }
        for (std::uint32_t index : part.indices) {
            if (index >= part.vertices.size()) {
                return fail("groom index out of range");
            }
        }
        for (const ReHumanVertex& vertex : part.vertices) {
            if (!IsFinite(vertex.position) || !IsFinite(vertex.normal)) {
                return fail("groom vertex is not finite");
            }
            float weightSum = 0.0f;
            for (int index = 0; index < 4; ++index) {
                weightSum += vertex.boneWeights[index];
            }
            if (std::abs(weightSum - 1.0f) > 0.01f) {
                return fail("groom skin weights do not sum to one");
            }
        }
    }
    for (const ReHumanHairGuide& guide : guides) {
        if (guide.points.size() != guide.widths.size()) {
            return fail("guide point/width mismatch");
        }
        for (const Vector3& point : guide.points) {
            if (!IsFinite(point)) {
                return fail("guide point is not finite");
            }
        }
    }
    return true;
}

} // namespace ag3d::rehuman

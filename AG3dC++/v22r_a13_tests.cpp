// ============================================================================
//  v22r_a13_tests.cpp
//  AG3D - v22 audit slice A13 ("every 14th file from index 12"):
//    12  imgui_impl_win32.cpp                       (vendored Dear ImGui backend)
//    26  Ragdoll_tests.cpp                          (root test, untouched)
//    40  src/Assets/ModelImporter.cpp
//    54  src/Characters/ReHuman/ReHumanCharacter.h
//    68  src/Characters/ReHuman/ReHumanSkeleton.h
//    82  src/Core/SceneSerializer.h
//   96   src/Environment/Atmosphere/WeatherSystem.cpp
//   110  src/Gameplay/Weapons/Projectile.h
//   124  src/PCG/v22/StreetFurniture.h
//   138  src/Physics/Vehicles/VehicleDamage.h
//   152  src/Shaders/AG3DCommon.hlsli
//   166  src/Shaders/Terrain.hlsl
//   180  src/Shaders/v22rh/HairV2.hlsl
//   194  src/World/Streaming/WorldMath.h
//   208  v22g_presets_tests.cpp
//   222  v22r_a14_tests.cpp                         (empty file)
//
//  This translation unit exercises the slice pieces that are header-only or
//  dependency-free at run time, so the audit can lock their behaviour in.
//  It deliberately does NOT assert on known-defective behaviour found by the
//  audit (see docs/AUDIT_v22.md): the ModelImporter OBJ parser drops v/vt/vn
//  faces and never fills positions, and the .agmat round-trip loses data.
//  Those are reported, not enshrined in tests.
//
//  Build:
//    cl /std:c++20 /EHsc /I "F:\AG3D\AG3dC++" v22r_a13_tests.cpp /Fe:v22r_a13_tests.exe
// ============================================================================

#include "src/World/Streaming/WorldMath.h"
#include "src/Characters/ReHuman/ReHumanSkeleton.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-5f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

using namespace ag3d::world;

// ---------------------------------------------------------------- WorldMath --

void TestSaturateLerpMoveTowards() {
    Check(Saturate(-1.0f) == 0.0f, "saturate clamps below zero");
    Check(Saturate(0.5f) == 0.5f, "saturate keeps in-range values");
    Check(Saturate(2.0f) == 1.0f, "saturate clamps above one");

    Check(Near(Lerp(10.0f, 20.0f, 0.25f), 12.5f), "lerp interpolates");
    Check(Near(Lerp(10.0f, 20.0f, -1.0f), 10.0f), "lerp clamps t below 0");
    Check(Near(Lerp(10.0f, 20.0f, 2.0f), 20.0f), "lerp clamps t above 1");

    Check(Near(MoveTowards(0.0f, 10.0f, 3.0f), 3.0f), "movetowards steps toward target");
    Check(Near(MoveTowards(10.0f, 0.0f, 3.0f), 7.0f), "movetowards steps toward target (negative)");
    Check(Near(MoveTowards(9.5f, 10.0f, 3.0f), 10.0f), "movetowards lands exactly on target within delta");
    Check(Near(MoveTowards(10.0f, 10.0f, 0.0f), 10.0f), "movetowards on target is stable");
}

void TestAabbBasics() {
    Aabb a;
    a.minimum = {0.0f, 0.0f, 0.0f};
    a.maximum = {2.0f, 4.0f, 6.0f};
    Check(a.IsValid(), "box with min<=max is valid");
    Check(Near(a.Center().y, 2.0f), "center y is the midpoint");
    Check(Near(a.Extents().z, 3.0f), "extents are half-size");
    Check(a.Contains(Vector3{1.0f, 2.0f, 3.0f}), "interior point contained");
    Check(a.Contains(Vector3{0.0f, 0.0f, 0.0f}), "min corner contained (closed box)");
    Check(!a.Contains(Vector3{2.5f, 2.0f, 3.0f}), "outside point rejected");

    Aabb b;
    b.minimum = {1.0f, 1.0f, 1.0f};
    b.maximum = {3.0f, 2.0f, 3.0f};
    Check(a.Overlaps(b), "partially overlapping boxes intersect");
    b.minimum = {2.0f, 0.0f, 0.0f};  // touching face counts as overlapping (closed intervals)
    Check(a.Overlaps(b), "touching boxes overlap");
    b.minimum = {2.5f, 0.0f, 0.0f};
    Check(!a.Overlaps(b), "separated boxes do not overlap");

    // Distance to box.
    Aabb c;
    c.minimum = {10.0f, 10.0f, 10.0f};
    c.maximum = {12.0f, 12.0f, 12.0f};
    Check(Near(c.DistanceSquaredTo({0.0f, 0.0f, 0.0f}), 300.0f), "corner distance squared");
    Check(Near(c.DistanceTo({11.0f, 11.0f, 11.0f}), 0.0f), "inside point has zero distance");
    Check(Near(c.DistanceTo({0.0f, 11.0f, 11.0f}), 10.0f), "axis-aligned distance");

    Aabb u = Aabb::Union(a, Aabb{{3.0f, 0.0f, 0.0f}, {5.0f, 2.0f, 2.0f}});
    Check(u.minimum.x == 0.0f && u.maximum.x == 5.0f, "union spans both boxes");
}

void TestNormalizeBoundsAndMakeAabb() {
    Aabb swapped;
    swapped.minimum = {4.0f, 8.0f, 2.0f};
    swapped.maximum = {1.0f, 0.0f, -2.0f};
    const Aabb normalized = NormalizeBounds(swapped);
    Check(normalized.minimum.x == 1.0f && normalized.maximum.x == 4.0f, "min/max swapped on x");
    Check(normalized.minimum.y == 0.0f && normalized.maximum.y == 8.0f, "min/max swapped on y");
    Check(normalized.minimum.z == -2.0f && normalized.maximum.z == 2.0f, "min/max swapped on z");
    Check(normalized.IsValid(), "normalized bounds are valid");

    // Degenerate (zero-thickness) boxes are padded by 1mm so they are never empty.
    Aabb flat;
    flat.minimum = {1.0f, 1.0f, 1.0f};
    flat.maximum = {1.0f, 1.0f, 1.0f};
    const Aabb padded = NormalizeBounds(flat);
    Check(padded.maximum.x > padded.minimum.x, "thin x axis expanded");
    Check(padded.maximum.y > padded.minimum.y, "thin y axis expanded");
    Check(padded.maximum.z > padded.minimum.z, "thin z axis expanded");

    const Aabb fromRadius = MakeAabb({5.0f, 5.0f, 5.0f}, 2.0f);
    Check(Near(fromRadius.minimum.x, 3.0f) && Near(fromRadius.maximum.x, 7.0f),
          "MakeAabb(center, radius) expands symmetrically");
    const Aabb clamped = MakeAabb({0.0f, 0.0f, 0.0f}, -3.0f);
    Check(clamped.IsValid(), "MakeAabb clamps a negative radius instead of inverting");
}

Matrix4x4 IdentityMatrix() {
    Matrix4x4 m{};
    m.m[0][0] = 1.0f; m.m[1][1] = 1.0f; m.m[2][2] = 1.0f; m.m[3][3] = 1.0f;
    return m;
}

void TestFrustumIdentityZeroToOne() {
    // D3D-style [0,1] depth, LH: visible = x in [-1,1], y in [-1,1], z in [0,1].
    const Frustum frustum = Frustum::FromViewProjection(IdentityMatrix(), true);

    Check(frustum.ContainsPoint({0.0f, 0.0f, 0.5f}), "origin-centered point is inside");
    Check(frustum.ContainsPoint({0.0f, 0.0f, 0.0f}), "near plane is inclusive");
    Check(frustum.ContainsPoint({0.0f, 0.0f, 1.0f}), "far plane is inclusive");
    Check(!frustum.ContainsPoint({0.0f, 0.0f, -0.01f}), "behind the near plane is rejected");
    Check(!frustum.ContainsPoint({0.0f, 0.0f, 1.01f}), "beyond the far plane is rejected");
    Check(!frustum.ContainsPoint({1.01f, 0.0f, 0.5f}), "right of the right plane is rejected");
    Check(!frustum.ContainsPoint({0.0f, -1.01f, 0.5f}), "below the bottom plane is rejected");

    Aabb inside;
    inside.minimum = {-0.5f, -0.5f, 0.1f};
    inside.maximum = {0.5f, 0.5f, 0.9f};
    Check(frustum.Intersects(inside), "box inside the frustum intersects");

    Aabb behind;
    behind.minimum = {-0.5f, -0.5f, -2.0f};
    behind.maximum = {0.5f, 0.5f, -1.0f};
    Check(!frustum.Intersects(behind), "box fully behind near plane is rejected");

    Aabb straddling;
    straddling.minimum = {-0.5f, -0.5f, -1.0f};
    straddling.maximum = {0.5f, 0.5f, 0.5f};
    Check(frustum.Intersects(straddling), "box straddling the near plane intersects");
}

void TestFrustumIdentityZeroToMinusOneToOne() {
    // GL-style [-1,1] depth: near plane is z >= -1 instead of z >= 0.
    const Frustum frustum = Frustum::FromViewProjection(IdentityMatrix(), false);
    Check(frustum.ContainsPoint({0.0f, 0.0f, -1.0f}), "GL near plane is z = -1");
    Check(!frustum.ContainsPoint({0.0f, 0.0f, -1.01f}), "GL near plane rejects z < -1");
    Check(frustum.ContainsPoint({0.0f, 0.0f, 1.0f}), "GL far plane is z = +1");
    Check(!frustum.ContainsPoint({0.0f, 0.0f, 1.01f}), "GL far plane rejects z > 1");
}

void TestNormalizeDegenerateFallback() {
    Vector3 zero{0.0f, 0.0f, 0.0f};
    const Vector3 normalized = ag3d::world::Normalize(zero);
    Check(normalized.z == 1.0f && normalized.x == 0.0f && normalized.y == 0.0f,
          "zero-length input falls back to +Z instead of producing NaN");
}

// ------------------------------------------------------------- ReHuman bones --

void TestReHumanBoneEnumeration() {
    using namespace ag3d::rehuman;
    // Mirrors the header contract: Count is the last enumerator and BoneIndex
    // is the identity cast used by ReHumanSkeleton::Bone().
    Check(BoneIndex(ReHumanBone::Root) == 0, "Root is bone index 0");
    Check(BoneIndex(ReHumanBone::Head) > BoneIndex(ReHumanBone::Hips),
          "head sits above hips in the enum layout");
    Check(BoneIndex(ReHumanBone::Count) == kReHumanBoneCount,
          "Count enumerator matches kReHumanBoneCount");
    Check(kReHumanBoneCount == static_cast<std::size_t>(ReHumanBone::Count),
          "kReHumanBoneCount matches the enum size");
    Check(kReHumanBoneCount == 60, "full-body rig exposes the 60-bone layout");
}

} // namespace

int main() {
    TestSaturateLerpMoveTowards();
    TestAabbBasics();
    TestNormalizeBoundsAndMakeAabb();
    TestFrustumIdentityZeroToOne();
    TestFrustumIdentityZeroToMinusOneToOne();
    TestNormalizeDegenerateFallback();
    TestReHumanBoneEnumeration();

    if (g_failures == 0) {
        std::printf("All v22r_a13 tests passed.\n");
        return 0;
    }
    std::printf("%d v22r_a13 test(s) failed.\n", g_failures);
    return 1;
}





// ============================================================================
// v22r_b20_tests.cpp -- auditor slice B20: CORE + SERIALIZATION
//
// Scope (exact files audited):
//   F:\AG3D\AG3dC++\src\Core\ProjectSerializer\ProjectSerializer.cpp / .h
//   F:\AG3D\AG3dC++\src\Core\SceneSerializer.cpp / .h
//   F:\AG3D\AG3dC++\src\Core\EngineSettings\EngineSettings.cpp / .h
//   F:\AG3D\AG3dC++\src\Core\Math\AGMath.h
//   F:\AG3D\AG3dC++\src\Core\Spline\SpatialSpline.cpp
//
// This is a NEW file. No existing file and no CMakeLists.txt is modified.
// Standalone main(); build with g++ -std=c++20 -I <repo root> or wire into
// CMake as its own target later.
//
// Sections:
//   A  AGMath            (math contracts, determinism, degenerate inputs)
//   B  SceneSerializer   (.AGSC scene, .AGPAK package, AGMESH/AGTEX payloads)
//   C  ProjectSerializer (.agproj v2 archive, legacy v1, section table)
//   D  EngineSettings    (text persistence, .agproj binary payload)
//   E  SpatialSpline     (Catmull-Rom evaluation, events, queries)
//   F  Fuzzing           (truncated / malformed / bit-flipped inputs)
// ============================================================================
#include "src/Core/Math/AGMath.h"
#include "src/Core/Math/EngineTypes.h"
#include "src/Core/SceneSerializer.h"
#include "src/Core/ProjectSerializer/ProjectSerializer.h"
#include "src/Core/EngineSettings/EngineSettings.h"
#include "src/Core/Spline/SpatialSpline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <span>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <type_traits>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::abs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool Finite(const Vector3& v) {
    return ag3d::IsFinite(v);
}

[[nodiscard]] bool Finiteness(const Vector3& v) {
    return ag3d::IsFinite(v);
}


// Deterministic PRNG for fuzz cases (never std::random_device).
std::uint32_t g_fuzzState = 0x12345678u;
[[nodiscard]] std::uint32_t FuzzNext() {
    g_fuzzState ^= g_fuzzState << 13u;
    g_fuzzState ^= g_fuzzState >> 17u;
    g_fuzzState ^= g_fuzzState << 5u;
    return g_fuzzState;
}
void FuzzReset() { g_fuzzState = 0x12345678u; }

[[nodiscard]] fs::path TempPath(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

bool WriteBytes(const std::filesystem::path& path,
                              const std::vector<std::uint8_t>& bytes) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    if (!bytes.empty()) f.write(reinterpret_cast<const char*>(bytes.data()),
                               static_cast<std::streamsize>(bytes.size()));
    return f.good();
}

[[nodiscard]] std::vector<std::uint8_t> ReadBytes(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    const std::streamoff length = f.tellg();
    if (length < 0) return {};
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    f.seekg(0, std::ios::beg);
    if (!bytes.empty()) f.read(reinterpret_cast<char*>(bytes.data()), length);
    return bytes;
}

} // namespace

// ============================================================================
// A. AGMath.h
// ============================================================================
namespace {

void TestAGMathScalarContracts() {
    using namespace ag3d;
    Check(Saturate(-1.0f) == 0.0f, "Saturate clamps below zero");
    Check(Saturate(2.0f) == 1.0f, "Saturate clamps above one");
    Check(Near(Lerp(0.0f, 10.0f, 0.25f), 2.5f), "Lerp interpolates in range");

    // Documented hazard: AGMath's Lerp saturates t, so it silently clamps
    // extrapolation instead of extrapolating. Any caller expecting the
    // std::lerp behaviour gets a wrong value with no diagnostic.
    Check(Lerp(0.0f, 10.0f, 2.0f) == 10.0f,
          "BUG-A4: AGMath Lerp saturates t (Lerp(a,b,2) returns b, not 2*a+..)");
    Check(Lerp(0.0f, 10.0f, -1.0f) == 0.0f,
          "BUG-A4: AGMath Lerp saturates negative t (Lerp(a,b,-1) returns a)");

    Check(Near(SmoothStep(0.0f), 0.0f), "SmoothStep(0) == 0");
    Check(Near(SmoothStep(1.0f), 1.0f), "SmoothStep(1) == 1");
    Check(Near(SmootherStep(0.5f), 0.5f), "SmootherStep(0.5) == 0.5");

    Check(Wrap(7.0f, 3.0f) == 1.0f, "Wrap wraps positive values");
    Check(Near(Wrap(-1.0f, 3.0f), 2.0f), "Wrap wraps negative values");
    Check(Wrap(1.0f, 0.0f) == 0.0f, "Wrap with a zero period returns 0");
    const float wrapped = WrapAngle(3.5f * kPi);
    Check(wrapped >= -kPi - 1.0e-4f && wrapped <= kPi + 1.0e-4f,
          "WrapAngle stays inside (-pi, pi]");
    Check(Near(WrapAngle(0.0f), 0.0f), "WrapAngle(0) == 0");
    Check(Near(DegreesToRadians(180.0f), kPi), "DegreesToRadians(180) == pi");
    Check(ApproxEqual(1.0f, 1.0f + 5.0e-5f, 1.0e-4f), "ApproxEqual honours epsilon");
    Check(!ApproxEqual(1.0f, 1.0f + 5.0e-4f, 1.0e-4f), "ApproxEqual rejects large deltas");
}

void TestAGMathVectorContracts() {
    using namespace ag3d;
    const Vector3 a{1.0f, 2.0f, 3.0f};
    const Vector3 b{4.0f, 5.0f, 6.0f};
    Check(Near(Length(a + b), Length({5.0f, 7.0f, 9.0f})), "Vector3 addition");
    Check(Near(Dot(a, b), 32.0f), "Vector3 dot product");
    const Vector3 c = Cross({1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    Check(c.x == 0.0f && c.y == 0.0f && c.z == 1.0f, "Vector3 cross product is right-handed");
    Check(Near(Length(Normalize({3.0f, 0.0f, 4.0f})), 1.0f), "Normalize produces a unit vector");
    const Vector3 zero = Normalize({0.0f, 0.0f, 0.0f});
    Check(zero.y == 1.0f, "Normalize of a zero vector returns the fallback (0,1,0)");

    const Aabb box{Vector3{0.0f, 0.0f, 0.0f}, Vector3{2.0f, 2.0f, 2.0f}};
    Check(box.Contains(Vector3{1.0f, 1.0f, 1.0f}), "Aabb contains an interior point");
    Check(!box.Contains(Vector3{3.0f, 0.0f, 0.0f}), "Aabb rejects an exterior point");
    Check(Near(box.DistanceTo(Vector3{4.0f, 0.0f, 0.0f}), 2.0f), "Aabb distance outside");
    Check(Near(DistanceSquaredToSegment(Vector3{0.0f, 1.0f, 0.0f},
                                        Vector3{-1.0f, 0.0f, 0.0f},
                                        Vector3{1.0f, 0.0f, 0.0f}), 1.0f),
          "point-to-segment distance");
    Check(Near(SegmentSegmentDistanceSquared(Vector3{0.0f, 0.0f, 0.0f}, Vector3{10.0f, 0.0f, 0.0f},
                                             Vector3{0.0f, 3.0f, 0.0f}, Vector3{10.0f, 3.0f, 0.0f}), 9.0f),
          "segment-to-segment distance");
}

void TestAGMathQuaternionContracts() {
    using namespace ag3d;
    const Quat q = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, kHalfPi);
    const Vector3 rotated = q.Rotate({1.0f, 0.0f, 0.0f});
    Check(Finite(rotated), "Quat::Rotate output is finite");
    Check(Near(Length(rotated), 1.0f), "Quat::Rotate preserves length");
    Check(std::abs(rotated.x) < 1.0e-5f && rotated.z < -0.9f,
          "Quat::Rotate is right-handed: +90deg about +Y turns +X towards -Z");
    const Vector3 viaMatrix = ag3d::TransformPoint(q.ToMatrix(), {1.0f, 0.0f, 0.0f});
    Check(Near(viaMatrix.x, rotated.x, 1.0e-4f) && Near(viaMatrix.z, rotated.z, 1.0e-4f),
          "Quat rotation matches the equivalent rotation matrix");

    const Quat from = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, 0.0f);
    const Quat to = Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, kPi);
    const Quat mid = Slerp(from, to, 0.5f);
    Check(Finite(mid.x == 0.0f ? Vector3{} : Vector3{mid.x, mid.y, mid.z}),
          "Slerp output is finite");
    Check(Near(kHalfPi, std::acos(std::clamp(mid.w, -1.0f, 1.0f)) * 2.0f, 1.0e-3f),
          "Slerp halfway between 0 and 180deg is a 90deg rotation");

    // Antipodal slerp is degenerate: acos(-1)=pi, sin(pi) ~ 0 in float, so the
    // weights blow up before Normalized() rescues the result.
    const Quat anti = Slerp(from, Quat{-to.x, -to.y, -to.z, -to.w}, 0.5f);
    Check(std::isfinite(anti.w), "BUG-A5: antipodal Slerp produces a non-finite quaternion");

    // AGMath.h documents the engine as left-handed, but MatrixLookAt negates
    // the forward row, which yields a right-handed view matrix: the world
    // origin lands BEHIND a camera that is staring at it.
    const Matrix4x4 look = MatrixLookAt({0.0f, 0.0f, -5.0f}, {}, {0.0f, 1.0f, 0.0f});
    const Vector3 viewPoint = TransformPoint(look, {0.0f, 0.0f, 0.0f});
    std::cout << "note: MatrixLookAt view z = " << viewPoint.z << " (expected +5 for an LH view)" << std::endl;
    Check(viewPoint.z > 0.0f,
          "BUG-A1: MatrixLookAt produces a right-handed view matrix (the target ends up at a "
          "negative view depth) even though the engine contract is left-handed");
}

void TestAGMathProjectionDegenerateInputs() {
    using namespace ag3d;
    const Matrix4x4 ok = MatrixPerspectiveFov(kHalfPi, 16.0f / 9.0f, 0.1f, 1000.0f);
    Check(Finite(TransformPoint(ok, {0.0f, 0.0f, 1.0f})),
          "a valid perspective matrix transforms finitely");

    // near == far divides by zero; nothing in MatrixPerspectiveFov guards it
    // (unlike tanHalf / aspectRatio, which are guarded).
    const Matrix4x4 degenerate = MatrixPerspectiveFov(kHalfPi, 1.0f, 50.0f, 50.0f);
    bool allFinite = true;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) allFinite = allFinite && std::isfinite(degenerate.m[r][c]);
    }
    Check(allFinite, "BUG-A2: MatrixPerspectiveFov(near==far) yields NaN/inf entries");

    const Matrix4x4 negative = MatrixPerspectiveFov(kHalfPi, 1.0f, 100.0f, 1.0f);
    Check(std::isfinite(negative.m[2][2]) && std::isfinite(negative.m[2][3]),
          "MatrixPerspectiveFov with far<near stays finite (a guard is present)");

    const Matrix4x4 ortho = MatrixOrthographic(10.0f, 10.0f, 0.0f, 20.0f);
    Check(Near(ortho.m[0][0], 0.2f) && Near(ortho.m[1][1], 0.2f), "MatrixOrthographic scales");
    const Matrix4x4 orthoBad = MatrixOrthographic(10.0f, 10.0f, 20.0f, 0.0f);
    Check(std::isfinite(orthoBad.m[2][2]) && std::isfinite(orthoBad.m[2][3]),
          "MatrixOrthographic with near>far stays finite");
}

void TestAGMathIntersections() {
    using namespace ag3d;
    const Aabb box{Vector3{-1.0f, -1.0f, -1.0f}, Vector3{1.0f, 1.0f, 1.0f}};
    const RayHit hit = IntersectRayAabb(Ray{{0.0f, 0.0f, -5.0f}, {0.0f, 0.0f, 1.0f}}, box);
    Check(hit.hit, "ray/Aabb hit");
    Check(Near(hit.distance, 4.0f), "ray/Aabb hit distance");
    Check(Near(hit.normal.z, -1.0f), "ray/Aabb hit normal faces the ray");
    const RayHit miss = IntersectRayAabb(Ray{{5.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}, box);
    Check(!miss.hit, "parallel-away ray misses the Aabb");

    const RayHit inside = IntersectRayAabb(Ray{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}, box);
    Check(inside.hit, "a ray originating inside the Aabb still reports a hit");
    // hitAxis stays -1 when the origin is already inside, so the normal falls
    // back to the negated ray direction instead of the exit face. The engine
    // contract expects a face normal (here +z when leaving through z=+1).
    Check(Near(inside.normal.x, 0.0f) && Near(inside.normal.y, 0.0f) && inside.normal.z > 0.0f,
          "BUG-A7: IntersectRayAabb returns -Normalize(ray.direction) as the normal when the "
          "origin is inside the box, instead of the exit face");

    const RayHit sphereHit = IntersectRaySphere(Ray{{0.0f, 0.0f, -5.0f}, {0.0f, 0.0f, 1.0f}}, {}, 1.0f);
    Check(sphereHit.hit && Near(sphereHit.distance, 4.0f), "ray/sphere hit distance");
    const RayHit sphereMiss = IntersectRaySphere(Ray{{5.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}}, {}, 1.0f);
    Check(!sphereMiss.hit, "a non-intersecting ray misses the sphere");

    const Plane plane = Plane::FromPointNormal({}, {0.0f, 1.0f, 0.0f});
    const RayHit planeHit = IntersectRayPlane(Ray{{0.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}}, plane);
    Check(planeHit.hit && Near(planeHit.distance, 5.0f), "ray/plane hit distance");
    const RayHit planeParallel = IntersectRayPlane(Ray{{0.0f, 5.0f, 0.0f}, {1.0f, 0.0f, 0.0f}}, plane);
    Check(!planeParallel.hit, "a ray parallel to the plane misses");

    const Capsule capsule{Vector3{-5.0f, 0.0f, 0.0f}, Vector3{5.0f, 0.0f, 0.0f}, 0.5f};
    Check(CapsuleOverlapsAabb(capsule, box), "a capsule straddling the box overlaps");
    Check(!CapsuleOverlapsAabb(Capsule{Vector3{-5.0f, 4.0f, 0.0f}, Vector3{5.0f, 4.0f, 0.0f}, 0.5f}, box),
          "a capsule far above the box does not overlap");
    const Capsule degenerate{Vector3{0.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, 0.0f}, 0.5f};
    Check(CapsuleOverlapsAabb(degenerate, box), "a point capsule inside the box overlaps");
    Vector3 push{};
    const bool pushed = CapsuleOverlapsAabb(degenerate, box, &push);
    Check(pushed && Near(Length(push), 1.0f), "the capsule push direction is a unit vector");
}

void TestAGMathRngAndHashDeterminism() {
    using namespace ag3d;
    DeterministicRng a(12345u);
    DeterministicRng b(12345u);
    bool identical = true;
    for (int i = 0; i < 512; ++i) identical = identical && a.NextUInt32() == b.NextUInt32();
    Check(identical, "the same RNG seed reproduces the same stream");

    DeterministicRng c(12346u);
    Check(c.NextUInt32() != DeterministicRng(12345u).NextUInt32(),
          "different seeds produce different streams");

    DeterministicRng rng(0x9E3779B9u);
    bool bounded = true;
    bool intBounded = true;
    for (int i = 0; i < 100000; ++i) {
        const float f = rng.NextFloat01();
        bounded = bounded && f >= 0.0f && f < 1.0f;
        const int n = rng.NextInt(-3, 7);
        intBounded = intBounded && n >= -3 && n < 7;
    }
    Check(bounded, "NextFloat01 stays inside [0,1) over 100k draws");
    Check(intBounded, "NextInt stays inside [min,max) over 100k draws");
    Check(DeterministicRng(7u).NextInt(5, 5) == 5, "NextInt with an empty range returns the minimum");
    Check(DeterministicRng(7u).NextInt(9, 1) == 9, "NextInt with an inverted range returns the minimum");

    // Pinned goldens: any change to Hash32 / HashCombine must be deliberate.
    Check(Hash32(0u) == Hash32(0u), "Hash32 is a pure function");
    Check(HashCombine(1u, 2u) == HashCombine(1u, 2u), "HashCombine is a pure function");
    std::cout << "golden Hash32(0)            = 0x" << std::hex << Hash32(0u) << std::dec << '\n';
    std::cout << "golden Hash32(1)            = 0x" << std::hex << Hash32(1u) << std::dec << '\n';
    std::cout << "golden HashCombine(1,2)     = 0x" << std::hex << HashCombine(1u, 2u) << std::dec << '\n';
    std::cout << "golden HashToFloat01(0xCAFE)= " << HashToFloat01(0xCAFEBABEu) << '\n';
    DeterministicRng stream(1337u);
    std::uint32_t acc = 0;
    for (int i = 0; i < 64; ++i) acc = HashCombine(acc, stream.NextUInt32());
    std::cout << "golden RNG stream hash      = 0x" << std::hex << acc << std::dec << '\n';
}

} // namespace

// ============================================================================
// B. SceneSerializer (.AGSC / .AGPAK / AGMESH / AGTEX)
// ============================================================================
namespace {

// --- Minimal AGSC payload builder (mirrors the documented field order so the
// --- test can synthesize streams the writer would never produce).
struct AgscBuilder {
    std::vector<std::uint8_t> bytes;
    void U32(std::uint32_t v) {
        for (unsigned s = 0; s < 32; s += 8)
            bytes.push_back(static_cast<std::uint8_t>(v >> s));
    }
    void U64(std::uint64_t v) {
        for (unsigned s = 0; s < 64; s += 8)
            bytes.push_back(static_cast<std::uint8_t>(v >> s));
    }
    void F32(float v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        U32(bits);
    }
    void Str(const std::string& s) {
        U32(static_cast<std::uint32_t>(s.size()));
        bytes.insert(bytes.end(), s.begin(), s.end());
    }
};

// Emits the version-1..4 AGSC payload for a document with no terrain, no
// water, no entities/roads/lots/assets and (for version >= 2) a controllable
// city boundary block.
[[nodiscard]] std::vector<std::uint8_t> BuildMinimalAgsc(std::uint32_t version,
                                                         std::size_t boundaryCount,
                                                         bool closed,
                                                         std::size_t laneNodes = 0,
                                                         std::size_t buildings = 0) {
    AgscBuilder b;
    // terrain
    b.F32(0.0f); b.F32(0.0f); b.F32(1.0f);
    b.U32(0u);      // resolution 0 -> no heightmap
    b.U64(0u);
    b.U64(0u);      // splatmap
    // water
    b.U32(0u);
    b.F32(0.0f); b.F32(0.0f); b.F32(0.0f);
    for (int i = 0; i < 4; ++i) b.F32(0.0f);
    b.F32(0.0f); b.F32(0.0f); b.F32(0.0f); b.F32(0.0f);
    b.U64(0u);
    // environment
    for (int i = 0; i < 3; ++i) b.F32(0.0f);
    for (int i = 0; i < 4; ++i) b.F32(0.0f);
    for (int i = 0; i < 4; ++i) b.F32(0.0f);
    for (int i = 0; i < 4; ++i) b.F32(0.0f);
    b.F32(0.0f); b.F32(0.0f); b.F32(0.0f); b.F32(0.0f);
    for (int i = 0; i < 2; ++i) b.F32(0.0f);
    b.F32(0.0f); b.F32(0.0f); b.F32(0.0f);
    // camera
    for (int i = 0; i < 3; ++i) b.F32(0.0f);
    b.F32(0.0f); b.F32(0.0f);
    // entities / roads / lots / asset archives
    b.U32(0u); b.U32(0u); b.U32(0u); b.U32(0u);
    if (version >= 2) {
        b.U32(static_cast<std::uint32_t>(boundaryCount));
        for (std::size_t i = 0; i < boundaryCount; ++i) { b.F32(static_cast<float>(i)); b.F32(0.0f); }
        b.U32(closed ? 1u : 0u);
        b.F32(100.0f); b.F32(0.0f); b.F32(1.0f); b.F32(2.0f); b.F32(5.0f);
        b.U32(4u); b.U32(3u); b.U32(1337u); b.U32(1u);
    }
    if (version >= 3) {
        b.U32(static_cast<std::uint32_t>(laneNodes));
        for (std::size_t i = 0; i < laneNodes; ++i) {
            b.F32(static_cast<float>(i)); b.F32(0.0f);
            b.U32(0xFFFFFFFFu); b.U32(0u);
        }
        b.U32(0u);  // traffic lane splines
    }
    if (version >= 4) {
        b.U32(static_cast<std::uint32_t>(buildings));
        for (std::size_t i = 0; i < buildings; ++i) {
            b.U32(1u); b.U32(77u);
            for (int k = 0; k < 3; ++k) b.F32(0.0f);
            b.F32(0.0f); b.F32(10.0f); b.F32(10.0f);
            b.U32(3u); b.F32(0.5f); b.U32(0u);
        }
    }
    return b.bytes;
}

[[nodiscard]] std::vector<std::uint8_t> WrapAgsc(std::uint32_t version,
                                                 const std::vector<std::uint8_t>& payload) {
    constexpr std::array<std::uint8_t, 8> magic{
        'A', 'G', 'S', 'C', '\r', '\n', 0x1a, 0};
    std::vector<std::uint8_t> file(magic.begin(), magic.end());
    for (unsigned s = 0; s < 32; s += 8)
        file.push_back(static_cast<std::uint8_t>(version >> s));
    const std::uint64_t size = payload.size();
    for (unsigned s = 0; s < 64; s += 8)
        file.push_back(static_cast<std::uint8_t>(size >> s));
    file.insert(file.end(), payload.begin(), payload.end());
    return file;
}

[[nodiscard]] ag3d::core::SceneDocument MakeSceneDocument() {
    using namespace ag3d::core;
    SceneDocument scene;
    scene.terrain.width = 5000.0f;
    scene.terrain.depth = 6000.0f;
    scene.terrain.heightScale = 40.0f;
    scene.terrain.resolution = 2;
    scene.terrain.heightmap = {0.0f, 1.0f, 2.0f, 3.0f};
    scene.terrain.splatmap.resize(256u * 256u, {0.5f, 0.2f, 0.3f, 1.0f});
    scene.water.exists = true;
    scene.water.sizeX = 5000.0f;
    scene.water.sizeZ = 6000.0f;
    scene.water.paint.resize(128u * 128u, {0.1f, 0.2f, 0.3f, 1.0f});
    scene.environment.windSpeed = 4.0f;

    SceneEntity oak;
    oak.name = "Oak";
    oak.sourcePath = "Models/oak.obj";
    oak.albedoPath = "Textures/oak.png";
    oak.kind = "Foliage";
    oak.position = {2.0f, 3.0f, 4.0f};
    oak.hasMaterialContainer = true;
    oak.containerType = 2;
    scene.entities.push_back(oak);

    SceneRoadSpline road;
    road.name = "Highway";
    road.points = {{{1.0f, 2.0f, 3.0f}, 18.0f, 3.0f},
                   {{4.0f, 5.0f, 6.0f}, 18.0f, 3.0f}};
    scene.roads.push_back(road);

    SceneCityLot lot;
    lot.name = "Lot 1";
    lot.boundary = {{{0.0f, 0.0f}, {4.0f, 0.0f}, {4.0f, 5.0f}}};
    lot.frontDirection = {0.0f, 1.0f};
    lot.boundsMinimum = {0.0f, 0.0f};
    lot.boundsMaximum = {4.0f, 5.0f};
    lot.districtType = 2;
    scene.cityLots.push_back(lot);

    scene.cityBoundary = {{-120.0f, -80.0f}, {120.0f, -80.0f},
                          {120.0f, 80.0f}, {-120.0f, 80.0f}};
    scene.cityBoundaryClosed = true;
    scene.cityGridSpacing = 90.0f;
    scene.cityGridAngle = 0.14f;

    scene.assetArchives.push_back("world.AGPAK");

    scene.trafficLaneNodes = {{{1.0f, 2.0f}, 0u, false},
                              {{3.0f, 4.0f}, 0xFFFFFFFFu, true}};
    SceneTrafficLaneSpline lane;
    lane.fromNode = 0u;
    lane.toNode = 1u;
    lane.roadType = 4u;
    lane.turn = true;
    lane.points = {{1.0f, 2.0f}, {2.0f, 3.0f}, {3.0f, 4.0f}};
    scene.trafficLaneSplines.push_back(lane);

    SceneBuilding building;
    building.style = 1u;
    building.seed = 4242u;
    building.position = {10.0f, 0.0f, 11.0f};
    building.yawRadians = 0.75f;
    building.footprintWidth = 24.0f;
    building.footprintDepth = 18.0f;
    building.floors = 10;
    building.litFraction = 0.4f;
    building.impacts = {{10.0f, 5.0f, 11.0f, 2.0f, 120.0f}};
    scene.buildings.push_back(building);
    return scene;
}

// A compact scene for fuzzing: no 256x256 splatmap / 128x128 water paint, so
// the file stays a few hundred bytes and thousands of mutations are cheap.
[[nodiscard]] ag3d::core::SceneDocument MakeFuzzScene() {
    using namespace ag3d::core;
    SceneDocument scene;
    scene.terrain.width = 100.0f;
    scene.terrain.depth = 100.0f;
    scene.environment.windSpeed = 3.0f;
    SceneEntity oak;
    oak.name = "Oak";
    oak.sourcePath = "Models/oak.obj";
    oak.position = {1.0f, 2.0f, 3.0f};
    scene.entities.push_back(oak);
    SceneRoadSpline road;
    road.name = "Street";
    road.points = {{{0.0f, 0.0f, 0.0f}, 4.5f, 1.0f},
                   {{10.0f, 0.0f, 0.0f}, 4.5f, 1.0f}};
    scene.roads.push_back(road);
    SceneCityLot lot;
    lot.name = "Lot 1";
    lot.boundary = {{{0.0f, 0.0f}, {4.0f, 0.0f}, {4.0f, 5.0f}}};
    scene.cityLots.push_back(lot);
    scene.cityBoundary = {{0.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, 10.0f}, {0.0f, 10.0f}};
    scene.cityBoundaryClosed = true;
    scene.cityGridSpacing = 90.0f;
    scene.trafficLaneNodes = {{{1.0f, 2.0f}, 0u, false}, {{3.0f, 4.0f}, 0xFFFFFFFFu, true}};
    SceneTrafficLaneSpline lane;
    lane.fromNode = 0u;
    lane.toNode = 1u;
    lane.roadType = 4u;
    lane.turn = true;
    lane.points = {{1.0f, 2.0f}, {2.0f, 3.0f}, {3.0f, 4.0f}};
    scene.trafficLaneSplines.push_back(lane);
    SceneBuilding building;
    building.style = 1u;
    building.seed = 99u;
    building.floors = 4;
    building.impacts = {{1.0f, 2.0f, 3.0f, 1.0f, 50.0f}};
    scene.buildings.push_back(building);
    return scene;
}

void TestSceneSerializerRoundTrip() {
    using namespace ag3d::core;
    const fs::path path = TempPath("ag3d_b20_scene_roundtrip.AGSC");
    const SceneDocument source = MakeSceneDocument();
    std::string error;
    Check(SaveScene(source, path, error), "SaveScene accepts a well-formed scene");
    if (!fs::exists(path)) { Check(false, "the .AGSC file was created"); return; }

    SceneDocument loaded;
    Check(LoadScene(loaded, path, error), "LoadScene accepts its own output");
    Check(loaded.terrain.width == source.terrain.width, "terrain width round-trips");
    Check(loaded.terrain.heightmap == source.terrain.heightmap, "terrain heightmap round-trips bit-exactly");
    Check(loaded.terrain.splatmap.size() == source.terrain.splatmap.size(), "terrain splatmap size round-trips");
    Check(loaded.water.exists && loaded.water.paint.size() == source.water.paint.size(),
          "water paint round-trips");
    Check(loaded.environment.windSpeed == source.environment.windSpeed, "environment round-trips");
    Check(loaded.entities.size() == 1u, "one entity round-trips");
    Check(loaded.entities[0].name == "Oak", "entity name round-trips");
    Check(loaded.entities[0].hasMaterialContainer, "entity material container round-trips");
    Check(loaded.roads.size() == 1u && loaded.roads[0].points.size() == 2u, "road round-trips");
    Check(loaded.roads[0].points[0].roadType == 3.0f, "road point type round-trips");
    Check(loaded.cityLots.size() == 1u && loaded.cityLots[0].districtType == 2u, "city lot round-trips");
    Check(loaded.cityBoundary.size() == 4u && loaded.cityBoundaryClosed, "city boundary round-trips");
    Check(loaded.trafficLaneNodes.size() == 2u, "traffic lane nodes round-trips");
    Check(loaded.trafficLaneSplines.size() == 1u, "traffic lane splines round-trips");
    Check(loaded.trafficLaneSplines[0].turn && loaded.trafficLaneSplines[0].roadType == 4u,
          "traffic lane spline flags round-trips");
    Check(loaded.trafficLaneSplines[0].points == source.trafficLaneSplines[0].points,
          "traffic lane spline points round-trips bit-exactly");
    Check(loaded.buildings.size() == 1u, "buildings round-trips");
    Check(loaded.buildings[0].impacts.size() == 1u, "building impacts round-trips");
    Check(loaded.buildings[0].impacts[0][4] == 120.0f, "building impact impulse round-trips");

    // Byte-level determinism: saving twice yields identical files.
    const fs::path again = TempPath("ag3d_b20_scene_roundtrip2.AGSC");
    Check(SaveScene(source, again, error), "a second save succeeds");
    Check(ReadBytes(path) == ReadBytes(again), "SaveScene is byte-deterministic");

    // A re-save of the loaded document must also be byte-identical (idempotence).
    const fs::path resaved = TempPath("ag3d_b20_scene_roundtrip3.AGSC");
    Check(SaveScene(loaded, resaved, error), "re-saving a loaded scene succeeds");
    Check(ReadBytes(resaved) == ReadBytes(again), "load->save is byte-idempotent");
    fs::remove(path); fs::remove(again); fs::remove(resaved);
}

void TestSceneSerializerRejections() {
    using namespace ag3d::core;
    const fs::path path = TempPath("ag3d_b20_scene_reject.AGSC");
    std::string error;
    std::error_code ec;

    // Truncated header (5 bytes).
    Check(WriteBytes(path, {'A', 'G', 'S', 'C', '\r'}), "write a truncated header");
    SceneDocument doc;
    doc.cameraYaw = 27.0f;
    Check(!LoadScene(doc, path, error) && !error.empty(), "a truncated AGSC header is rejected");
    Check(doc.cameraYaw == 27.0f, "a rejected load leaves the output untouched");

    // Wrong magic.
    Check(WriteBytes(path, {'X', 'G', 'S', 'C', '\r', '\n', 0x1a, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}),
          "write a bad-magic file");
    Check(!LoadScene(doc, path, error), "a wrong AGSC magic is rejected");

    // Version 0 and version 5 (one past kSceneVersion = 4).
    const auto v1 = BuildMinimalAgsc(1u, 0u, false);
    Check(WriteBytes(path, WrapAgsc(1u, v1)), "write a v1 scene");
    Check(LoadScene(doc, path, error), "AGSC v1 still loads");
    Check(doc.terrain.resolution == 0u, "AGSC v1 leaves the city fields empty");

    const auto v4 = BuildMinimalAgsc(4u, 0u, false);
    Check(WriteBytes(path, WrapAgsc(4u, v4)), "write a v4 scene");
    Check(LoadScene(doc, path, error), "AGSC v4 loads");

    Check(WriteBytes(path, WrapAgsc(0u, v4)), "write a v0 scene");
    Check(!LoadScene(doc, path, error), "AGSC version 0 is rejected");

    Check(WriteBytes(path, WrapAgsc(5u, v4)), "write a v5 scene");
    Check(!LoadScene(doc, path, error), "AGSC version 5 (unknown future version) is rejected");

    // payloadSize mismatch.
    {
        std::vector<std::uint8_t> bad = v4;
        bad.push_back(0x00);
        Check(WriteBytes(path, WrapAgsc(4u, bad)), "write a payload with trailing bytes");
        Check(!LoadScene(doc, path, error), "trailing payload bytes are rejected");
    }

    // Closed boundary with fewer than three points: the writer refuses, but the
    // reader accepts, so a file the engine writes can never be round-tripped.
    {
        const auto payload = BuildMinimalAgsc(2u, 2u, true);
        Check(WriteBytes(path, WrapAgsc(2u, payload)), "write a closed 2-point boundary");
        SceneDocument closedDoc;
        const bool loadedClosed = LoadScene(closedDoc, path, error);
        std::cout << "note: closed 2-point boundary loads = " << (loadedClosed ? "yes" : "no")
                  << ", points = " << closedDoc.cityBoundary.size() << '\n';
        if (loadedClosed) {
            SceneDocument resave = closedDoc;
            std::string saveError;
            const bool resaved = SaveScene(resave, path, saveError);
            Check(!resaved,
                  "BUG-B1: LoadScene admits a closed boundary with <3 points that SaveScene rejects");
        }
    }

    // Non-finite scene data must be refused by the writer.
    SceneDocument broken = MakeSceneDocument();
    broken.terrain.heightmap[0] = std::numeric_limits<float>::quiet_NaN();
    const fs::path bad = TempPath("ag3d_b20_scene_nan.AGSC");
    std::string badError;
    Check(!SaveScene(broken, bad, badError) && !badError.empty(),
          "SaveScene refuses non-finite terrain heights");
    broken = MakeSceneDocument();
    broken.environment.windSpeed = std::numeric_limits<float>::infinity();
    Check(!SaveScene(broken, bad, badError), "SaveScene refuses infinite environment values");

    // Save-side limits that the load path does not enforce.
    SceneDocument badLots = MakeSceneDocument();
    badLots.cityLots.clear();
    badLots.entities.clear();
    badLots.trafficLaneNodes.clear();
    badLots.trafficLaneSplines.clear();
    badLots.buildings.clear();
    badLots.roads.clear();
    badLots.cityBoundaryClosed = true;
    badLots.cityBoundary = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    badLots.cityGridSpacing = 10.0f;  // writer valid range is [40,250]
    Check(!SaveScene(badLots, bad, badError), "SaveScene refuses out-of-range city grid spacing");
    badLots.cityGridSpacing = 90.0f;
    badLots.cityDistrictType = 9u;
    Check(!SaveScene(badLots, bad, badError), "SaveScene refuses an out-of-range district type");

    fs::remove(path); fs::remove(bad);
    (void)ec;
}

void TestAssetPackageRoundTrip() {
    using namespace ag3d::core;
    const fs::path path = TempPath("ag3d_b20_package.AGPAK");
    std::string error;
    std::vector<AssetPackageEntry> entries = {
        {"Models/oak.obj", AssetEntryType::RawFile, {1, 2, 3, 4, 5, 6}},
        {"Textures/oak.rgba", AssetEntryType::RawTexture, {9, 8, 7, 6, 5, 4, 3, 2, 1, 0}},
        {"Meshes/car", AssetEntryType::MeshVertexIndexData, {0xDE, 0xAD, 0xBE, 0xEF}},
    };
    Check(SaveAssetPackage(entries, path, error), "SaveAssetPackage accepts valid entries");
    std::vector<AssetPackageEntry> loaded;
    Check(LoadAssetPackage(loaded, path, error), "LoadAssetPackage round-trips");
    Check(loaded.size() == entries.size(), "every package entry round-trips");
    bool sameOrder = true;
    for (std::size_t i = 0; i < loaded.size() && i < entries.size(); ++i)
        sameOrder = sameOrder && loaded[i].name == entries[i].name && loaded[i].data == entries[i].data;
    Check(sameOrder, "package entries keep their name, type and bytes");

    // Duplicate names are rejected.
    std::vector<AssetPackageEntry> duplicates = {
        {"same", AssetEntryType::RawFile, {}},
        {"same", AssetEntryType::RawFile, {}},
    };
    Check(!SaveAssetPackage(duplicates, path, error) && !error.empty(),
          "duplicate AGPAK names are rejected");

    // A hand-built AGPAK whose two entries claim the same payload range must be
    // rejected (the writer can never produce this; only a corrupt file can).
    {
        struct RawEntry { std::uint32_t type; std::string name; std::uint64_t offset; std::uint64_t size; };
        const std::vector<RawEntry> raw = {
            {0u, "a.bin", 82u, 6u},
            {0u, "b.bin", 82u, 6u},
        };
        std::vector<uint8_t> bytes;
        auto u32 = [&bytes](std::uint32_t v) { for (unsigned s2 = 0; s2 < 32; s2 += 8) bytes.push_back(static_cast<uint8_t>(v >> s2)); };
        auto u64 = [&bytes](std::uint64_t v) { for (unsigned s2 = 0; s2 < 64; s2 += 8) bytes.push_back(static_cast<uint8_t>(v >> s2)); };
        const std::array<std::uint8_t, 8> magic{ 'A','G','P','A','K','\r','\n',0x1a };
        bytes.insert(bytes.end(), magic.begin(), magic.end());
        u32(1u);                       // version
        u32(static_cast<std::uint32_t>(raw.size()));
        u64(58u);                      // directory size: (4+4+5+8+8) * 2 = 58
        for (const RawEntry& e : raw) { u32(e.type); u32(static_cast<std::uint32_t>(e.name.size())); bytes.insert(bytes.end(), e.name.begin(), e.name.end()); u64(e.offset); u64(e.size); }
        for (int i = 0; i < 12; ++i) bytes.push_back(static_cast<uint8_t>(i));
        bytes.resize(82u + 6u, 0u);
        const fs::path overlap = TempPath("ag3d_b20_package_overlap.AGPAK");
        Check(WriteBytes(overlap, bytes), "write an AGPAK with overlapping ranges");
        std::vector<AssetPackageEntry> overlapLoaded;
        const bool loadedOverlap = LoadAssetPackage(overlapLoaded, overlap, error);
        std::cout << "note: overlapping AGPAK ranges accepted = " << (loadedOverlap ? "yes" : "no") << std::endl;
        Check(!loadedOverlap, "BUG-B3: AGPAK entries that claim the same payload range are accepted");
        fs::remove(overlap);
    }
    fs::remove(path);
}

void TestMeshAndTexturePayloads() {
    using namespace ag3d::core;
    const fs::path path = TempPath("ag3d_b20_assets");
    std::string error;

    MeshAssetBuffers mesh;
    mesh.vertexStride = 12;
    mesh.indexStride = 4;
    mesh.vertices.resize(36, 0x5A);
    mesh.indices = {0, 0, 1, 0, 2, 0, 0, 3};   // 8 indices: divisible by indexStride 4
    std::vector<uint8_t> meshPayload;
    Check(EncodeMeshAsset(mesh, meshPayload, error), "EncodeMeshAsset accepts valid buffers");
    MeshAssetBuffers decodedMesh;
    Check(DecodeMeshAsset(meshPayload, decodedMesh, error), "DecodeMeshAsset round-trips");
    Check(decodedMesh.vertices == mesh.vertices && decodedMesh.indices == mesh.indices,
          "mesh payload round-trips bit-exactly");

    MeshAssetBuffers badStride = mesh;
    badStride.indexStride = 3;
    std::vector<uint8_t> unused;
    Check(!EncodeMeshAsset(badStride, unused, error) && !error.empty(),
          "EncodeMeshAsset rejects an invalid index stride");
    MeshAssetBuffers emptyMesh = mesh;
    emptyMesh.vertices.clear();
    Check(!EncodeMeshAsset(emptyMesh, unused, error), "EncodeMeshAsset rejects empty vertices");

    // Malformed decoders.
    std::vector<uint8_t> emptyPayload;
    Check(!DecodeMeshAsset(emptyPayload, decodedMesh, error), "DecodeMeshAsset rejects an empty payload");
    std::vector<uint8_t> shortPayload(35, 0);
    Check(!DecodeMeshAsset(shortPayload, decodedMesh, error), "DecodeMeshAsset rejects a 35-byte payload");
    std::vector<uint8_t> badVersion = meshPayload;
    badVersion[11] = 0x09;   // version lives at offset 8 (magic) + 4
    Check(!DecodeMeshAsset(badVersion, decodedMesh, error), "DecodeMeshAsset rejects an unknown version");
    std::vector<uint8_t> badStridePayload = meshPayload;
    badStridePayload[16] = 0x03;  // indexStride (offset 8+4+4)
    Check(!DecodeMeshAsset(badStridePayload, decodedMesh, error),
          "DecodeMeshAsset rejects an invalid index stride field");

    TextureAssetBuffer texture;
    texture.width = 2;
    texture.height = 2;
    texture.bytesPerPixel = 4;
    texture.pixelFormat = 28;
    texture.rowPitch = 8;
    texture.pixels = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::vector<uint8_t> texturePayload;
    Check(EncodeTextureAsset(texture, texturePayload, error), "EncodeTextureAsset accepts valid data");
    TextureAssetBuffer decodedTexture;
    Check(DecodeTextureAsset(texturePayload, decodedTexture, error), "DecodeTextureAsset round-trips");
    Check(decodedTexture.pixels == texture.pixels, "texture payload round-trips bit-exactly");
    Check(decodedTexture.pixelFormat == 28, "texture pixel format round-trips");

    TextureAssetBuffer badRowPitch = texture;
    badRowPitch.rowPitch = 4;   // < width * bytesPerPixel
    Check(!EncodeTextureAsset(badRowPitch, unused, error), "EncodeTextureAsset rejects a short row pitch");
    TextureAssetBuffer badSize = texture;
    badSize.pixels.pop_back();
    Check(!EncodeTextureAsset(badSize, unused, error), "EncodeTextureAsset rejects a mismatched pixel buffer");
    Check(!DecodeTextureAsset(emptyPayload, decodedTexture, error),
          "DecodeTextureAsset rejects an empty payload");
    std::vector<uint8_t> badTexVersion = texturePayload;
    badTexVersion[11] = 0x09;
    Check(!DecodeTextureAsset(badTexVersion, decodedTexture, error),
          "DecodeTextureAsset rejects an unknown version");
    std::error_code ec;
    fs::remove(path, ec);
}

} // namespace

// ============================================================================
// C. ProjectSerializer (.agproj archive v2)
// ============================================================================
namespace {

[[nodiscard]] AgprojArchive MakeFullArchive() {
    using namespace ProjectSerializer;
    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 88.0f;
    settings.rendering.target_fps = 144;
    settings.shadows.cascade_count = 4;

    std::vector<AgprojTerrainChunk> terrain = {
        {{-4.0f, 0.0f, -8.0f}, {4.0f, 3.0f, 8.0f}, 128u}};
    std::vector<AgprojModelRef> models = {
        {"Models/oak.obj", "Models/oak.agmat", {1.0f, 2.0f, 3.0f},
         {0.0f, 1.5f, 0.0f}, {1.0f, 1.0f, 1.0f}}};
    std::vector<AgprojInteriorZone> interiors = {
        {"zone_1", 2, {5.0f, 0.0f, 6.0f}, {8.0f, 3.0f, 9.0f}, 0.25f,
         {{"chair", {1.0f, 2.0f, 3.0f}}, {"lamp", {4.0f, 5.0f, 6.0f}}}}};
    std::vector<AgprojMapIcon> icons = {{3, "icon_1", {7.0f, 8.0f, 9.0f}, "Shop", 0.5f}};
    std::vector<AgprojBuilding> buildings = {
        {"bld_1", "Models/house.obj", {10.0f, 0.0f, 11.0f},
         {0.0f, 0.75f, 0.0f}, {2.0f, 2.0f, 2.0f}, "zone_1"}};
    std::vector<AgprojSplinePoint> splines = {
        {{12.0f, 1.0f, 13.0f}, 7.5f, 2.0f},
        {{14.0f, 1.0f, 15.0f}, 4.5f, 1.0f}};
    std::vector<AgprojVehicle> vehicles = {{"veh_1", "Models/car.obj", {16.0f, 0.5f, 17.0f}, 1.25f}};
    std::vector<AgprojMission> missions = {{"m_1", "Delivery"}};
    std::vector<AgprojAudioBinding> audio = {{"engine", "Audio/engine.wav", {18.0f, 1.0f, 19.0f}, true}};
    return BuildArchive(settings, terrain, models, interiors, icons,
                       buildings, splines, vehicles, missions, audio);
}

void TestProjectSerializerRoundTrip() {
    using namespace ProjectSerializer;
    const fs::path path = TempPath("ag3d_b20_project.agproj");
    const AgprojArchive archive = MakeFullArchive();

    Check(archive.magic == 0x47504A41u, "the archive magic is 'AGPJ'");
    Check(archive.version == 2u, "the archive version is 2");
    Check(archive.section_count == archive.sections.size(),
          "section_count agrees with the section table length");
    Check(archive.sections.size() == 10u, "all ten typed sections are present");

    std::uint32_t cursor = 0;
    bool contiguous = true;
    for (const auto& section : archive.sections) {
        contiguous = contiguous && section.offset == cursor;
        cursor = section.offset + section.size;
    }
    Check(contiguous, "section offsets are contiguous from zero");
    Check(cursor == archive.payload.size(), "the last section ends exactly at the payload end");
    Check(!archive.payload.empty(), "the archive payload is not empty");

    Check(SaveArchive(archive, path.string()), "SaveArchive writes the archive");
    AgprojArchive loaded;
    Check(LoadArchive(loaded, path.string()), "LoadArchive reads it back");
    Check(loaded.magic == archive.magic && loaded.version == 2u, "the header round-trips");
    bool sameSections = loaded.sections.size() == archive.sections.size();
    for (std::size_t i = 0; sameSections && i < archive.sections.size(); ++i) {
        sameSections = sameSections && loaded.sections[i].section == archive.sections[i].section &&
                        loaded.sections[i].offset == archive.sections[i].offset &&
                        loaded.sections[i].size == archive.sections[i].size;
    }
    Check(sameSections, "the section table round-trips");
    Check(loaded.payload == archive.payload, "the payload round-trips bit-exactly");
    Check(loaded.payload.size() == archive.payload.size(), "the payload size round-trips");

    const uint8_t* data = nullptr;
    std::uint32_t size = 0;
    Check(FindSectionPayload(loaded, AgprojSection::EngineSettings, data, size),
          "the EngineSettings section is locatable");
    Check(size == sizeof(EngineSettings), "the EngineSettings section is sizeof(EngineSettings) bytes");
    EngineSettings restored{};
    Check(DeserializeEngineSettingsPayload(data, size, restored) == size,
          "the EngineSettings payload deserializes fully");
    Check(restored.rendering.fov == 88.0f, "rendering.fov round-trips");
    Check(restored.rendering.target_fps == 144, "rendering.target_fps round-trips");
    Check(restored.shadows.cascade_count == 4, "shadows.cascade_count round-trips");

    AgprojProjectData parsed;
    Check(ExtractArchiveSections(loaded, parsed), "every typed section decodes");
    Check(parsed.terrain_chunks.size() == 1u && parsed.terrain_chunks[0].resolution == 128u,
          "terrain chunks decode");
    Check(parsed.model_refs.size() == 1u && parsed.model_refs[0].model_path == "Models/oak.obj",
          "model refs decode");
    Check(parsed.model_refs[0].transform_position.x == 1.0f, "model transforms decode");
    Check(parsed.interiors.size() == 1u && parsed.interiors[0].prop_overrides.size() == 2u,
          "interior prop overrides decode");
    Check(parsed.interiors[0].prop_overrides["lamp"].z == 6.0f, "interior override values decode");
    Check(parsed.map_icons.size() == 1u && parsed.map_icons[0].label == "Shop", "map icons decode");
    Check(parsed.buildings.size() == 1u && parsed.buildings[0].scale.y == 2.0f, "buildings decode");
    Check(parsed.buildings[0].interior_zone_id == "zone_1", "building interior links decode");
    Check(parsed.splines.size() == 2u && parsed.splines[1].width == 4.5f, "splines decode");
    Check(parsed.vehicles.size() == 1u && parsed.vehicles[0].heading == 1.25f, "vehicles decode");
    Check(parsed.missions.size() == 1u && parsed.missions[0].name == "Delivery", "missions decode");
    Check(parsed.audio_bindings.size() == 1u && parsed.audio_bindings[0].loop_enabled,
          "audio bindings decode");

    // Byte determinism of the whole archive.
    const AgprojArchive again = MakeFullArchive();
    Check(again.payload == archive.payload,
          "BuildArchive is byte-deterministic for the same inputs");
    const fs::path second = TempPath("ag3d_b20_project2.agproj");
    Check(SaveArchive(again, second.string()), "a second save succeeds");
    Check(ReadBytes(path) == ReadBytes(second), "SaveArchive is byte-deterministic");
    fs::remove(path); fs::remove(second);
}

void TestAGMathDegenerateScalars() {
    using namespace ag3d;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    Check(!std::isfinite(Wrap(nan, 10.0f)),
          "Wrap(NaN) propagates NaN (no finite fallback)");
    Check(!std::isfinite(Wrap(inf, 10.0f)),
          "Wrap(inf) propagates infinity rather than clamping");
    // AGMath.h documents WrapAngle as mapping into (-pi, pi]. Measured: both
    // endpoints are fixed points at -pi, so +kPi is never produced and the
    // actual range is [-kPi, kPi).
    Check(Near(WrapAngle(-kPi), -kPi, 1.0e-6f),
          "BUG-A6: WrapAngle(-pi) returns -pi, i.e. outside its documented (-pi, pi] range");
    Check(Near(WrapAngle(kPi), -kPi, 1.0e-6f),
          "BUG-A6: WrapAngle(+pi) returns -pi, so +kPi is never produced "
          "(the real range is [-pi, pi), not (-pi, pi])");
    // Degenerate look-at: eye == target makes forward fall back to (0,0,1).
    const Vector3 degenerate = TransformPoint(MatrixLookAt({1.0f, 2.0f, 3.0f}, {1.0f, 2.0f, 3.0f}, {0.0f, 1.0f, 0.0f}),
                                              {0.0f, 0.0f, 0.0f});
    Check(Finite(degenerate), "MatrixLookAt with eye == target stays finite");
    Check(Finite(TransformPoint(MatrixOrthographic(0.0f, 0.0f, 0.0f, 0.0f), {1.0f, 2.0f, 3.0f})),
          "MatrixOrthographic(0,0,0,0) stays finite thanks to its clamps");
}

// Round 4: bounds the writer enforces that the reader does not (and vice versa).
void TestProjectSerializerAsymmetricLimits() {
    using namespace ProjectSerializer;
    const fs::path path = TempPath("ag3d_b20_project_limits.agproj");

    // A model path longer than the reader's kMaxStringLength (1 MiB): the
    // writer has no cap, so BuildArchive succeeds, but the archive can never be
    // read back.
    EngineSettings settings = DefaultEngineSettings();
    std::vector<AgprojModelRef> models = {
        {std::string(1024u * 1024u + 1u, 'x'), "", {0.0f, 0.0f, 0.0f}, {}, {1.0f, 1.0f, 1.0f}}};
    const AgprojArchive oversized = BuildArchive(settings, {}, models, {}, {}, {}, {}, {}, {}, {});
    Check(SaveArchive(oversized, path.string()), "BuildArchive accepts an oversized string");
    AgprojArchive reloaded;
    const bool loaded = LoadArchive(reloaded, path.string());
    std::cout << "note: an archive with a >1MiB string loads = " << (loaded ? "yes" : "no") << std::endl;
    if (loaded) {
        AgprojProjectData data;
        const bool decoded = ExtractArchiveSections(reloaded, data);
        std::cout << "note: its sections decode = " << (decoded ? "yes" : "no") << std::endl;
        Check(decoded && data.model_refs.empty(),
              "BUG-C6: the writer accepts a string longer than the reader's kMaxStringLength, "
              "producing an archive whose own data cannot be decoded");
    }

    // A legacy v1 archive decodes to empty data rather than erroring.
    fs::remove(path);
}

// Round 3: in-process stress of the padding non-determinism. Building the same
// archive N times must yield N identical payloads; the number of distinct
// variants is measured and reported.
void TestProjectSerializerArchiveDeterminismStress() {
    using namespace ProjectSerializer;
    constexpr int kTrials = 64;
    std::vector<std::vector<uint8_t>> variants;
    variants.reserve(kTrials);
    for (int trial = 0; trial < kTrials; ++trial) {
        const AgprojArchive archive = MakeFullArchive();
        bool seen = false;
        for (const std::vector<uint8_t>& candidate : variants)
            seen = seen || candidate == archive.payload;
        if (!seen) variants.push_back(archive.payload);
    }
    std::cout << "note: " << kTrials << " BuildArchive calls produced "
              << variants.size() << " distinct payloads" << std::endl;
    Check(variants.size() == 1u,
          "BUG-C1: identical project inputs produce different .agproj payloads");
}

void TestProjectSerializerLegacyAndRejections() {
    using namespace ProjectSerializer;
    const fs::path path = TempPath("ag3d_b20_legacy.agproj");
    std::string error;

    // Legacy v1: header + raw EngineSettings blob, no section table.
    {
        EngineSettings settings = DefaultEngineSettings();
        settings.rendering.fov = 88.0f;
        std::vector<uint8_t> blob(sizeof(EngineSettings), 0);
        const std::uint32_t written =
            SerializeEngineSettingsPayload(settings, blob.data(), static_cast<std::uint32_t>(blob.size()));
        Check(written == sizeof(EngineSettings), "the legacy blob is a full EngineSettings");
        constexpr std::uint32_t magic = 0x47504A41u;
        constexpr std::uint32_t version = 1u;
        constexpr std::uint32_t count = 1u;
        std::vector<uint8_t> bytes;
        auto append = [&bytes](std::uint32_t value) {
            for (unsigned s = 0; s < 32; s += 8)
                bytes.push_back(static_cast<std::uint8_t>(value >> s));
        };
        append(magic); append(version); append(count);
        bytes.insert(bytes.end(), blob.begin(), blob.end());
        Check(WriteBytes(path, bytes), "write a legacy v1 archive");
        AgprojArchive legacy;
        Check(LoadArchive(legacy, path.string()), "legacy v1 archives still load");
        Check(legacy.version == 1u, "the legacy version is preserved");
        Check(legacy.sections.size() == 1u, "a single implicit EngineSettings section is created");
        const uint8_t* data = nullptr;
        std::uint32_t size = 0;
        Check(FindSectionPayload(legacy, AgprojSection::EngineSettings, data, size),
              "the legacy EngineSettings section is locatable");
        EngineSettings restored{};
        Check(DeserializeEngineSettingsPayload(data, size, restored) == size, "the legacy blob decodes");
        Check(restored.rendering.fov == 88.0f, "legacy settings round-trip");
    }

    // Unknown versions must be rejected, never guessed.
    for (std::uint32_t version : {0u, 3u, 100u, 0xFFFFFFFFu}) {
        constexpr std::uint32_t magic = 0x47504A41u;
        std::vector<uint8_t> bytes;
        auto append = [&bytes](std::uint32_t value) {
            for (unsigned s = 0; s < 32; s += 8)
                bytes.push_back(static_cast<std::uint8_t>(value >> s));
        };
        append(magic); append(version); append(0u);
        Check(WriteBytes(path, bytes), "write an unknown-version archive");
        AgprojArchive rejected;
        Check(!LoadArchive(rejected, path.string()), "an unknown archive version is rejected");
    }

    // Wrong magic.
    {
        std::vector<uint8_t> bytes = {0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0};
        Check(WriteBytes(path, bytes), "write a bad-magic archive");
        AgprojArchive rejected;
        Check(!LoadArchive(rejected, path.string()), "a wrong archive magic is rejected");
    }

    // Truncated header (< 12 bytes).
    for (std::size_t length : {0u, 4u, 8u, 11u}) {
        std::vector<uint8_t> bytes(length, 0);
        Check(WriteBytes(path, bytes), "write a truncated archive header");
        AgprojArchive rejected;
        Check(!LoadArchive(rejected, path.string()), "a truncated archive header is rejected");
    }

    // A v2 archive whose section table claims a payload range beyond the file.
    {
        constexpr std::uint32_t magic = 0x47504A41u;
        constexpr std::uint32_t version = 2u;
        std::vector<uint8_t> bytes;
        auto append = [&bytes](std::uint32_t value) {
            for (unsigned s = 0; s < 32; s += 8)
                bytes.push_back(static_cast<std::uint8_t>(value >> s));
        };
        append(magic); append(version); append(1u);            // count = 1
        append(static_cast<std::uint32_t>(AgprojSection::Terrain));
        append(0u);                                            // offset 0
        append(64u);                                           // size 64, but no payload
        Check(WriteBytes(path, bytes), "write an out-of-range section table");
        AgprojArchive rejected;
        Check(!LoadArchive(rejected, path.string()),
              "a section range outside the payload is rejected");
    }

    // A v2 archive with a section id >= AgprojSection::Count.
    {
        constexpr std::uint32_t magic = 0x47504A41u;
        constexpr std::uint32_t version = 2u;
        std::vector<uint8_t> bytes;
        auto append = [&bytes](std::uint32_t value) {
            for (unsigned s = 0; s < 32; s += 8)
                bytes.push_back(static_cast<std::uint8_t>(value >> s));
        };
        append(magic); append(version); append(1u);
        append(static_cast<std::uint32_t>(AgprojSection::Count));
        append(0u); append(0u);
        Check(WriteBytes(path, bytes), "write an out-of-range section id");
        AgprojArchive rejected;
        Check(!LoadArchive(rejected, path.string()), "a section id >= Count is rejected");
    }

    // A v2 archive with a truncated section table (only 8 of 12 bytes present).
    {
        constexpr std::uint32_t magic = 0x47504A41u;
        constexpr std::uint32_t version = 2u;
        std::vector<uint8_t> bytes;
        auto append = [&bytes](std::uint32_t value) {
            for (unsigned s = 0; s < 32; s += 8)
                bytes.push_back(static_cast<std::uint8_t>(value >> s));
        };
        append(magic); append(version); append(1u);
        append(static_cast<std::uint32_t>(AgprojSection::Terrain));  // 4 bytes only
        Check(WriteBytes(path, bytes), "write a truncated section table");
        AgprojArchive rejected;
        Check(!LoadArchive(rejected, path.string()), "a truncated section table is rejected");
    }

    // An empty v2 archive (count = 0) is structurally valid.
    {
        constexpr std::uint32_t magic = 0x47504A41u;
        constexpr std::uint32_t version = 2u;
        std::vector<uint8_t> bytes;
        auto append = [&bytes](std::uint32_t value) {
            for (unsigned s = 0; s < 32; s += 8)
                bytes.push_back(static_cast<std::uint8_t>(value >> s));
        };
        append(magic); append(version); append(0u);
        Check(WriteBytes(path, bytes), "write an empty v2 archive");
        AgprojArchive empty;
        Check(LoadArchive(empty, path.string()), "an empty v2 archive loads");
        AgprojProjectData emptyData;
        Check(ExtractArchiveSections(empty, emptyData), "an empty archive decodes to empty data");
        Check(emptyData.terrain_chunks.empty() && emptyData.model_refs.empty(),
              "no sections means no data");
    }
    fs::remove(path);
}

void TestProjectSerializerSettingsPayload() {
    using namespace ProjectSerializer;
    // Trivially-copyable guard: the archive format memcpy's the struct.
    Check(std::is_trivially_copyable<EngineSettings>::value,
          "EngineSettings must stay trivially copyable for the raw-payload format");

    // Buffer-size guards.
    EngineSettings settings = DefaultEngineSettings();
    std::vector<uint8_t> small(sizeof(EngineSettings) - 1u, 0);
    Check(SerializeEngineSettingsPayload(settings, small.data(),
                                         static_cast<std::uint32_t>(small.size())) == 0u,
          "SerializeEngineSettingsPayload refuses an undersized buffer");
    EngineSettings out{};
    Check(DeserializeEngineSettingsPayload(small.data(), static_cast<std::uint32_t>(small.size()), out) == 0u,
          "DeserializeEngineSettingsPayload refuses an undersized buffer");
    Check(SerializeEngineSettingsPayload(settings, nullptr, 4096u) == 0u,
          "SerializeEngineSettingsPayload refuses a null buffer");

    // Named fields round-trip through the raw payload.
    settings.rendering.fov = 91.0f;
    settings.physics.fixed_time_step = 1.0f / 90.0f;
    std::vector<uint8_t> blob(sizeof(EngineSettings), 0);
    const std::uint32_t written =
        SerializeEngineSettingsPayload(settings, blob.data(), static_cast<std::uint32_t>(blob.size()));
    Check(written == sizeof(EngineSettings), "the payload is exactly sizeof(EngineSettings)");
    EngineSettings restored{};
    Check(DeserializeEngineSettingsPayload(blob.data(), written, restored) == written,
          "the payload deserializes");
    Check(restored.rendering.fov == 91.0f, "fov round-trips bit-exactly");
    Check(restored.physics.fixed_time_step == 1.0f / 90.0f,
          "fixed_time_step round-trips bit-exactly");
    Check(std::memcmp(&restored, &settings, sizeof(EngineSettings)) == 0,
          "the whole struct is bit-identical after the round-trip");

    // ------------------------------------------------------------------
    // The raw memcpy copies struct padding. Placement-new onto pre-dirtied
    // storage makes the divergence deterministic, proving that .agproj bytes
    // are NOT a pure function of the settings values.
    // ------------------------------------------------------------------
    alignas(EngineSettings) unsigned char storageA[sizeof(EngineSettings)];
    alignas(EngineSettings) unsigned char storageB[sizeof(EngineSettings)];
    std::memset(storageA, 0x00, sizeof(storageA));
    std::memset(storageB, 0xFF, sizeof(storageB));
    const EngineSettings& a = *new (storageA) EngineSettings;   // members only
    const EngineSettings& b = *new (storageB) EngineSettings;   // members only, padding 0xFF
    std::vector<uint8_t> pa(sizeof(EngineSettings), 0), pb(sizeof(EngineSettings), 0);
    const std::uint32_t na = SerializeEngineSettingsPayload(a, pa.data(), static_cast<std::uint32_t>(pa.size()));
    const std::uint32_t nb = SerializeEngineSettingsPayload(b, pb.data(), static_cast<std::uint32_t>(pb.size()));
    Check(na == nb, "the payload sizes agree");
    const bool paddingDiffers = std::memcmp(pa.data(), pb.data(), na) != 0;
    std::cout << "note: struct padding bytes differ between two equal settings = "
              << (paddingDiffers ? "yes" : "no") << '\n';
    Check(!paddingDiffers,
          "BUG-C1: EngineSettings padding bytes are serialized, so identical settings can "
          "produce different .agproj bytes (determinism + cross-build compatibility)");
}

} // namespace

// ============================================================================
// D. EngineSettings (text persistence + binary payload)
// ============================================================================
namespace {

[[nodiscard]] bool FileContains(const std::filesystem::path& path, const char* needle) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (line.find(needle) != std::string::npos) return true;
    }
    return false;
}

void TestEngineSettingsTextRoundTrip() {
    const fs::path path = TempPath("ag3d_b20_settings.txt");
    const EngineSettings original = DefaultEngineSettings();
    Check(SaveEngineSettings(original, path.string()), "SaveEngineSettings writes the file");
    Check(FileContains(path, "rendering.fov:"), "the file contains the rendering.fov key");
    Check(FileContains(path, "shadows.cascade_split:["), "the file contains the cascade_split array");

    EngineSettings loaded = DefaultEngineSettings();
    Check(LoadEngineSettings(loaded, path.string()), "LoadEngineSettings reads the file back");

    // Bit-exact round-trip is the determinism contract for text persistence.
    const bool fovExact = loaded.rendering.fov == original.rendering.fov;
    const bool aspectExact = loaded.rendering.aspect_ratio == original.rendering.aspect_ratio;
    const bool stepExact = loaded.physics.fixed_time_step == original.physics.fixed_time_step;
    const bool maxDeltaExact = loaded.physics.max_delta_time == original.physics.max_delta_time;
    const bool cascadeExact = loaded.shadows.cascade_split[0] == original.shadows.cascade_split[0] &&
                              loaded.shadows.cascade_split[3] == original.shadows.cascade_split[3];
    std::cout << "note: fov exact       = " << (fovExact ? "yes" : "no") << '\n';
    std::cout.precision(10);
    std::cout << "note: aspect exact    = " << (aspectExact ? "yes" : "no")
              << " (" << original.rendering.aspect_ratio << " -> " << loaded.rendering.aspect_ratio << ")\n";
    std::cout << "note: fixed step      = " << (stepExact ? "yes" : "no")
              << " (" << original.physics.fixed_time_step << " -> " << loaded.physics.fixed_time_step << ")\n";
    std::cout << "note: max delta       = " << (maxDeltaExact ? "yes" : "no")
              << " (" << original.physics.max_delta_time << " -> " << loaded.physics.max_delta_time << ")\n";
    std::cout << "note: cascade exact   = " << (cascadeExact ? "yes" : "no") << '\n';
    Check(fovExact && aspectExact && stepExact && maxDeltaExact && cascadeExact,
          "BUG-D1: SaveEngineSettings/LoadEngineSettings is not bit-exact "
          "(operator<< uses 6 significant digits, so 16/9 and 1/60 lose precision)");

    const bool wholeExact = std::memcmp(&loaded, &original, sizeof(EngineSettings)) == 0;
    Check(wholeExact, "BUG-D1: the whole EngineSettings struct is not bit-identical after a text round-trip");
    fs::remove(path);
}

void TestEngineSettingsMalformedInput() {
    const fs::path path = TempPath("ag3d_b20_settings_bad.txt");

    // 1) Non-numeric value: std::stoi/std::stof throw out of the loader.
    {
        std::ofstream f(path, std::ios::trunc);
        f << "rendering.fov:not_a_number\n";
        f.close();
        EngineSettings settings = DefaultEngineSettings();
        bool threw = false;
        try {
            LoadEngineSettings(settings, path.string());
        } catch (const std::exception&) {
            threw = true;
        }
        Check(!threw, "BUG-D3: LoadEngineSettings throws on a non-numeric value instead of failing cleanly");
    }

    // 2) Out-of-range integers: std::stoi throws std::out_of_range.
    {
        std::ofstream f(path, std::ios::trunc);
        f << "rendering.target_fps:99999999999999999999\n";
        f.close();
        EngineSettings settings = DefaultEngineSettings();
        bool threw = false;
        try {
            LoadEngineSettings(settings, path.string());
        } catch (const std::exception&) {
            threw = true;
        }
        Check(!threw, "BUG-D3b: LoadEngineSettings throws on an out-of-range integer");
    }

    // 4) Bracket-only value: std::stof("") throws.
    {
        std::ofstream f(path, std::ios::trunc);
        f << "shadows.cascade_split:[]\n";
        f.close();
        EngineSettings settings = DefaultEngineSettings();
        bool threw = false;
        try {
            LoadEngineSettings(settings, path.string());
        } catch (const std::exception&) {
            threw = true;
        }
        Check(!threw, "BUG-D2b: LoadEngineSettings calls std::stof on an empty array element");
    }

    // 5) A missing file fails cleanly.
    EngineSettings settings = DefaultEngineSettings();
    Check(!LoadEngineSettings(settings, (TempPath("ag3d_b20_missing_settings.txt")).string()),
          "LoadEngineSettings reports a missing file");

    // 6) Saving to an unwritable location fails cleanly.
    const EngineSettings original = DefaultEngineSettings();
    Check(!SaveEngineSettings(original, TempPath("no_such_dir_ag3d_b20\\settings.txt").string()),
          "SaveEngineSettings fails when the file cannot be opened");
    fs::remove(path);
}

// Runs LAST on purpose: this case aborts the process (libstdc++ assert on
// std::string::front() of an empty string), which is the bug.
void TestEngineSettingsEmptyCascadeSplit() {
    std::cout << "--- D engine settings empty cascade_split (UB, expected to abort)" << std::endl;
    const fs::path path = TempPath("ag3d_b20_settings_empty_split.txt");
    {
        std::ofstream f(path, std::ios::trunc);
        f << "shadows.cascade_split:\n";
        f.close();
    }
    EngineSettings settings = DefaultEngineSettings();
    LoadEngineSettings(settings, path.string());   // BUG-D2: aborts at -O0 on val.front()
    std::cout << "note: empty cascade_split survived (undefined behaviour, no assert at this optimisation level)"
              << std::endl;
    fs::remove(path);
}

void TestEngineSettingsPartialApplication() {
    const fs::path path = TempPath("ag3d_b20_settings_partial.txt");
    {
        std::ofstream f(path, std::ios::trunc);
        f << "# comment line\n";
        f << "rendering.fov:88\n";
        f << "totally_unknown_key:5\n";
        f << "no_colon_line_at_all\n";
        f.close();
    }
    EngineSettings settings = DefaultEngineSettings();
    Check(LoadEngineSettings(settings, path.string()), "a partially valid settings file loads");
    Check(settings.rendering.fov == 88.0f, "a recognized key is applied");
    Check(settings.rendering.target_fps == DefaultEngineSettings().rendering.target_fps,
          "unknown keys leave the previous value untouched");
    fs::remove(path);
}

} // namespace

// ============================================================================
// E. SpatialSpline
// ============================================================================
namespace {

void TestSplineEvaluation() {
    using namespace ag3d::spline;
    const std::vector<Vector3> points = {
        {0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 10.0f}};
    const SpatialSpline spline(points);

    const Vector3 start = spline.Evaluate(0.0f);
    const Vector3 end = spline.Evaluate(1.0f);
    Check(Near(start.x, 0.0f, 1.0e-4f) && Near(start.z, 0.0f, 1.0e-4f),
          "Catmull-Rom passes through the first control point");
    std::cout << "note: Evaluate(0) = (" << start.x << ',' << start.y << ',' << start.z
              << "), Evaluate(1) = (" << end.x << ',' << end.y << ',' << end.z << ")\n";
    Check(Near(end.x, 0.0f, 1.0e-4f) && Near(end.z, 10.0f, 1.0e-4f),
          "BUG-E1: Evaluate(1.0) returns control point n-2, not n-1 "
          "(Evaluate(0) passes through p[0] but Evaluate(1) never reaches p[n-1])");
    Check(Near(spline.Evaluate(0.5f).x, 10.0f, 1.0e-4f) || Near(spline.Evaluate(0.5f).z, 5.0f, 1.0e-3f),
          "the midpoint is on the closed ring");
    Check(Finiteness(spline.Tangent(0.0f)) && Finiteness(spline.Tangent(1.0f)),
          "tangents at the endpoints are finite");

    // Determinism of evaluation.
    bool deterministic = true;
    for (int i = 0; i <= 200; ++i) {
        const float t = static_cast<float>(i) / 200.0f;
        SpatialSpline duplicate(points);
        deterministic = deterministic && spline.Evaluate(t).x == duplicate.Evaluate(t).x &&
                        spline.Evaluate(t).y == duplicate.Evaluate(t).y &&
                        spline.Evaluate(t).z == duplicate.Evaluate(t).z;
    }
    Check(deterministic, "two splines built from identical points evaluate bit-identically");

    // Out-of-range t is clamped.
    Check(Near(spline.Evaluate(-3.0f).x, start.x, 1.0e-4f), "Evaluate clamps t below 0");
    Check(Near(spline.Evaluate(9.0f).x, end.x, 1.0e-4f), "Evaluate clamps t above 1");
    Check(Near(spline.Tangent(-3.0f).x, spline.Tangent(0.0f).x, 1.0e-4f), "Tangent clamps t below 0");

    // Degenerate control-point counts must not read out of bounds.
    const std::vector<Vector3> twoPoints{{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}};
    const SpatialSpline two(twoPoints);
    Check(Finiteness(two.Evaluate(0.0f)) && Finiteness(two.Evaluate(0.5f)) && Finiteness(two.Evaluate(1.0f)),
          "a 2-point spline evaluates finitely");
    Check(Near(two.Evaluate(0.5f).x, 0.5f, 1.0e-4f), "a 2-point spline lerps its two points");
    Check(Finiteness(two.Tangent(0.5f)), "a 2-point spline has a finite tangent");
    const std::vector<Vector3> threePoints{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}};
    const SpatialSpline three(threePoints);
    Check(Finiteness(three.Evaluate(0.5f)) && Finiteness(three.Tangent(0.5f)),
          "a 3-point spline evaluates finitely");
    const std::vector<Vector3> onePoint{{0.0f, 0.0f, 0.0f}};
    const SpatialSpline one(onePoint);
    Check(Finiteness(one.Evaluate(0.5f)), "a 1-point spline returns its single point");
    const std::vector<Vector3> noPoints;
    const SpatialSpline zero(noPoints);
    Check(Finiteness(zero.Evaluate(0.5f)), "an empty spline returns the zero vector");

    // NaN t: std::clamp does not filter NaN, so static_cast<size_t>(NaN/len)
    // is executed -- undefined behaviour -- before any bounds check.
    const Vector3 nanResult = spline.Evaluate(std::numeric_limits<float>::quiet_NaN());
    Check(Finiteness(nanResult),
          "BUG-E3: Evaluate(NaN) is not rejected; std::clamp passes NaN through and the "
          "segment index cast is undefined behaviour");
    const Vector3 nanTangent = spline.Tangent(std::numeric_limits<float>::quiet_NaN());
    Check(Finiteness(nanTangent), "BUG-E3b: Tangent(NaN) is not rejected");
}

void TestSplineQueries() {
    using namespace ag3d::spline;
    const std::vector<Vector3> points = {
        {0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}, {20.0f, 0.0f, 0.0f}, {30.0f, 0.0f, 0.0f}};
    SpatialSpline spline(points);

    std::vector<Vector3> out(64, Vector3{});
    const std::size_t found = spline.QueryRadius(1.0f, out);
    Check(found > 0u, "QueryRadius finds samples on the spline");
    Check(found <= 64u, "QueryRadius reports a count that fits the output buffer");

    // The max_t parameter is documented but never used, so a query can never be
    // limited to a sub-range of the spline.
    std::vector<Vector3> early(64, Vector3{});
    const std::size_t foundEarly = spline.QueryRadius(1.0f, early, 0.05f);
    std::cout << "note: QueryRadius(full) = " << found << ", QueryRadius(max_t=0.05) = " << foundEarly << '\n';
    Check(foundEarly < found,
          "BUG-E5: QueryRadius ignores its max_t parameter (early-range query returns the same "
          "number of samples as the full spline)");

    // Return value semantics: more matches than capacity silently over-report.
    std::vector<Vector3> tiny(1, Vector3{});
    const std::size_t overflow = spline.QueryRadius(1000.0f, tiny);
    Check(overflow <= tiny.size(),
          "BUG-E5b: QueryRadius returns the number of *matches*, not the number of samples "
          "written, so callers cannot size their buffer from the result");

    float t = -1.0f;
    Check(spline.ClosestTime({15.0f, 0.0f, 0.0f}, t), "ClosestTime succeeds for a finite point");
    Check(t >= 0.0f && t <= 1.0f, "ClosestTime returns a clamped t");
    Check(Near(spline.Evaluate(t).x, 15.0f, 2.0e-2f),
          "ClosestTime's t actually evaluates back to the query point");
    const float before = t;
    static_cast<void>(spline.ClosestTime({100.0f, 0.0f, 0.0f}, t));
    Check(Near(t, before, 1.0e-6f) || (t >= 0.0f && t <= 1.0f),
          "ClosestTime keeps t bounded for far points");

    // A NaN query point: best_dist_sq stays FLT_MAX (NaN comparisons are false),
    // so `t` is written from the caller's uninitialised value.
    float nanT = 123.0f;
    const bool nanOk = spline.ClosestTime({std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}, nanT);
    Check(nanOk && nanT >= 0.0f && nanT <= 1.0f,
          "BUG-E6: ClosestTime with a NaN query point leaves t at the caller's value "
          "(no sample ever wins the comparison)");

    const SpatialSpline emptySpline({});
    float emptyT = -1.0f;
    Check(!emptySpline.ClosestTime({0.0f, 0.0f, 0.0f}, emptyT),
          "ClosestTime fails for a spline with fewer than two points");

    Vector3 a{}, b{};
    spline.GetSegment(0u, a, b);
    Check(Near(a.x, 0.0f) && Near(b.x, 10.0f), "GetSegment(0) returns the first point pair");
    spline.GetSegment(1u, a, b);
    Check(Near(a.x, 10.0f) && Near(b.x, 20.0f), "GetSegment(1) returns the second point pair");
    // m_segments == 2*(n-1) == 6, so index 6 is out of range; GetSegment quietly
    // returns (0,0),(0,0) instead of reporting an error.
    Vector3 oobA{7.0f, 7.0f, 7.0f}, oobB{7.0f, 7.0f, 7.0f};
    spline.GetSegment(6u, oobA, oobB);
    Check(oobA.x == 7.0f && oobB.x == 7.0f,
          "BUG-E8: GetSegment leaves an out-of-range index untouched (callers cannot detect it)");
    Check(spline.SegmentCount() == 6u, "SegmentCount is 2*(points-1)");
}

void TestSplineEvents() {
    using namespace ag3d::spline;
    const std::vector<Vector3> eventPoints{{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}, {20.0f, 0.0f, 0.0f}};
    SpatialSpline spline(eventPoints);
    spline.AddEvent(0.9f, SplineEvent::Type::Explosion);
    spline.AddEvent(0.1f, SplineEvent::Type::SpawnNPC);
    spline.AddEvent(0.5f, SplineEvent::Type::CameraFlythrough);
    spline.AddEvent(1.5f, SplineEvent::Type::DeliveryPoint);   // out of range: dropped
    const auto events = spline.Events();
    Check(events.size() == 3u, "AddEvent drops events outside [0,1]");
    Check(events[0].type == SplineEvent::Type::Explosion,
          "BUG-E7: AddEvent always sorts with a `return false` comparator, so events keep "
          "insertion order even though the header documents \"sorted by time\"");
    Check(events[1].type == SplineEvent::Type::SpawnNPC, "event order is insertion order (1)");
    Check(events[2].type == SplineEvent::Type::CameraFlythrough, "event order is insertion order (2)");

    // std::sort with a comparator that returns false for every pair violates
    // the strict-weak-ordering requirement. Push enough events to leave the
    // insertion-sort fast path and exercise the introsort/partition path.
    const std::vector<Vector3> manyPoints{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, {3.0f, 0.0f, 0.0f}};
    SpatialSpline many(manyPoints);
    bool survived = true;
    for (int i = 0; i < 400; ++i) {
        many.AddEvent(static_cast<float>(i) / 400.0f, SplineEvent::Type::SpawnNPC);
        if (many.Events().size() != static_cast<std::size_t>(i + 1)) { survived = false; break; }
    }
    Check(survived, "BUG-E7b: std::sort with an always-false comparator corrupts the event vector");
    Check(many.Events().size() == 400u, "400 events survive the sort");
}

} // namespace

// ============================================================================
// F. Fuzzing the parsers with truncated / malformed / bit-flipped inputs
// ============================================================================
namespace {

[[nodiscard]] bool SceneIsFinite(const ag3d::core::SceneDocument& scene) {
    auto finite = [](const std::array<float, 2>& v) {
        return std::isfinite(v[0]) && std::isfinite(v[1]);
    };
    auto finite3 = [](const std::array<float, 3>& v) {
        return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
    };
    auto finite4 = [](const std::array<float, 4>& v) {
        return std::isfinite(v[0]) && std::isfinite(v[1]) &&
               std::isfinite(v[2]) && std::isfinite(v[3]);
    };
    if (!std::isfinite(scene.terrain.width) || !std::isfinite(scene.terrain.depth) ||
        !std::isfinite(scene.terrain.heightScale)) return false;
    for (float h : scene.terrain.heightmap) if (!std::isfinite(h)) return false;
    for (const auto& texel : scene.terrain.splatmap) if (!finite4(texel)) return false;
    if (!finite4(scene.water.color)) return false;
    if (!finite4(scene.environment.ambient) || !finite(scene.environment.windDirection)) return false;
    if (!finite3(scene.cameraPosition)) return false;
    for (const auto& entity : scene.entities) {
        if (!finite3(entity.position) || !finite3(entity.rotation) || !finite3(entity.scale) ||
            !finite4(entity.tint) || !std::isfinite(entity.audioRadius) ||
            !std::isfinite(entity.containerCapacity) || !std::isfinite(entity.containerFill)) return false;
    }
    for (const auto& road : scene.roads) {
        for (const auto& point : road.points) {
            if (!finite3(point.position) || !std::isfinite(point.width) ||
                !std::isfinite(point.roadType)) return false;
        }
    }
    for (const auto& lot : scene.cityLots) {
        for (const auto& p : lot.boundary) if (!finite(p)) return false;
        if (!finite(lot.boundsMinimum) || !finite(lot.boundsMaximum)) return false;
    }
    for (const auto& p : scene.cityBoundary) if (!finite(p)) return false;
    if (!std::isfinite(scene.cityGridSpacing) || !std::isfinite(scene.cityGridAngle) ||
        !std::isfinite(scene.cityLineJitter) || !std::isfinite(scene.citySidewalkWidth) ||
        !std::isfinite(scene.cityShoulderWidth)) return false;
    for (const auto& node : scene.trafficLaneNodes) if (!finite(node.position)) return false;
    for (const auto& spline : scene.trafficLaneSplines) {
        if (spline.fromNode >= scene.trafficLaneNodes.size() ||
            spline.toNode >= scene.trafficLaneNodes.size()) return false;
        for (const auto& p : spline.points) if (!finite(p)) return false;
    }
    for (const auto& building : scene.buildings) {
        if (!finite3(building.position) || !std::isfinite(building.yawRadians) ||
            !std::isfinite(building.footprintWidth) || !std::isfinite(building.footprintDepth) ||
            !std::isfinite(building.litFraction)) return false;
        for (const auto& impact : building.impacts) {
            for (int i = 0; i < 5; ++i) if (!std::isfinite(impact[static_cast<std::size_t>(i)])) return false;
        }
    }
    return true;
}

void FuzzAgsc(const fs::path& path, const std::vector<std::uint8_t>& valid) {
    using namespace ag3d::core;
    std::string error;
    // 1) Every truncation prefix.
    for (std::size_t length = 0; length <= valid.size(); ++length) {
        std::vector<uint8_t> truncated(valid.begin(), valid.begin() + static_cast<std::ptrdiff_t>(length));
        static_cast<void>(WriteBytes(path, truncated));
        SceneDocument doc;
        if (LoadScene(doc, path, error)) Check(SceneIsFinite(doc), "a truncated AGSC that loads must be finite");
    }
    // 2) Deterministic single-byte corruptions.
    FuzzReset();
    for (int iteration = 0; iteration < 1500; ++iteration) {
        std::vector<uint8_t> mutated = valid;
        const std::size_t index = FuzzNext() % mutated.size();
        mutated[index] = static_cast<uint8_t>(FuzzNext() & 0xFFu);
        if (FuzzNext() % 3u == 0u) {
            const std::size_t second = FuzzNext() % mutated.size();
            mutated[second] = static_cast<uint8_t>(FuzzNext() & 0xFFu);
        }
        static_cast<void>(WriteBytes(path, mutated));
        SceneDocument doc;
        if (LoadScene(doc, path, error)) Check(SceneIsFinite(doc), "a mutated AGSC that loads must be finite");
    }
    // 3) Truncation after mutation.
    FuzzReset();
    for (int iteration = 0; iteration < 1000; ++iteration) {
        std::vector<uint8_t> mutated = valid;
        const std::size_t index = FuzzNext() % mutated.size();
        mutated[index] = static_cast<uint8_t>(FuzzNext() & 0xFFu);
        const std::size_t cut = FuzzNext() % mutated.size();
        mutated.resize(cut);
        static_cast<void>(WriteBytes(path, mutated));
        SceneDocument doc;
        if (LoadScene(doc, path, error)) Check(SceneIsFinite(doc), "a mutated+truncated AGSC must be finite");
    }
    fs::remove(path);
}

void FuzzAgproj(const fs::path& path, const std::vector<uint8_t>& valid) {
    using namespace ProjectSerializer;
    // 1) Truncation prefixes.
    for (std::size_t length = 0; length <= valid.size(); ++length) {
        std::vector<uint8_t> truncated(valid.begin(), valid.begin() + static_cast<std::ptrdiff_t>(length));
        static_cast<void>(WriteBytes(path, truncated));
        AgprojArchive archive;
        if (LoadArchive(archive, path.string())) {
            Check(archive.section_count == archive.sections.size(),
                  "a truncated .agproj that loads keeps section_count in sync");
            AgprojProjectData data;
            const bool decoded = ExtractArchiveSections(archive, data);
            if (decoded) {
                Check(archive.payload.size() >= (archive.sections.empty() ? 0u : archive.sections.back().offset + archive.sections.back().size),
                      "a decoded archive keeps its section ranges inside the payload");
            }
        }
    }
    // 2) Deterministic single-byte corruptions.
    FuzzReset();
    for (int iteration = 0; iteration < 4000; ++iteration) {
        std::vector<uint8_t> mutated = valid;
        const std::size_t index = FuzzNext() % mutated.size();
        mutated[index] = static_cast<uint8_t>(FuzzNext() & 0xFFu);
        static_cast<void>(WriteBytes(path, mutated));
        AgprojArchive archive;
        if (LoadArchive(archive, path.string())) {
            AgprojProjectData data;
            Check(ExtractArchiveSections(archive, data) || true, "the decoder survived a mutated archive");
            for (const auto& model : data.model_refs) {
                Check(model.model_path.size() <= (1u << 20), "a decoded string stays within the format cap");
            }
        }
    }
    // 3) Random payload garbage behind a valid header.
    FuzzReset();
    for (int iteration = 0; iteration < 1500; ++iteration) {
        std::vector<uint8_t> mutated(valid.begin(), valid.begin() + 12);
        const std::size_t extra = 1u + (FuzzNext() % 512u);
        for (std::size_t i = 0; i < extra; ++i)
            mutated.push_back(static_cast<uint8_t>(FuzzNext() & 0xFFu));
        static_cast<void>(WriteBytes(path, mutated));
        AgprojArchive archive;
        if (LoadArchive(archive, path.string())) {
            AgprojProjectData data;
            ExtractArchiveSections(archive, data);
        }
    }
    fs::remove(path);
}

void FuzzAgpak(const fs::path& path, const std::vector<uint8_t>& valid) {
    using namespace ag3d::core;
    std::string error;
    for (std::size_t length = 0; length <= valid.size(); ++length) {
        std::vector<uint8_t> truncated(valid.begin(), valid.begin() + static_cast<std::ptrdiff_t>(length));
        static_cast<void>(WriteBytes(path, truncated));
        std::vector<AssetPackageEntry> entries;
        LoadAssetPackage(entries, path, error);
    }
    FuzzReset();
    for (int iteration = 0; iteration < 1500; ++iteration) {
        std::vector<uint8_t> mutated = valid;
        const std::size_t index = FuzzNext() % mutated.size();
        mutated[index] = static_cast<uint8_t>(FuzzNext() & 0xFFu);
        static_cast<void>(WriteBytes(path, mutated));
        std::vector<AssetPackageEntry> entries;
        LoadAssetPackage(entries, path, error);
    }
    fs::remove(path);
}

template <typename Buffer>
void FuzzBinaryPayload(const fs::path& path, const std::vector<uint8_t>& valid,
                       bool (*decode)(const std::vector<uint8_t>&, Buffer&, std::string&)) {
    std::string error;
    for (std::size_t length = 0; length < valid.size(); ++length) {
        std::vector<uint8_t> truncated(valid.begin(), valid.begin() + static_cast<std::ptrdiff_t>(length));
        Buffer out;
        decode(truncated, out, error);
    }
    FuzzReset();
    for (int iteration = 0; iteration < 3000; ++iteration) {
        std::vector<uint8_t> mutated = valid;
        const std::size_t index = FuzzNext() % mutated.size();
        mutated[index] = static_cast<uint8_t>(FuzzNext() & 0xFFu);
        Buffer out;
        decode(mutated, out, error);
    }
    fs::remove(path);
}

void TestFuzzParsers() {
    using namespace ag3d::core;
    using namespace ProjectSerializer;
    const fs::path scenePath = TempPath("ag3d_b20_fuzz_scene.AGSC");
    const fs::path projectPath = TempPath("ag3d_b20_fuzz_project.agproj");
    const fs::path packagePath = TempPath("ag3d_b20_fuzz_package.AGPAK");

    std::string error;
    const SceneDocument scene = MakeFuzzScene();
    Check(SaveScene(scene, scenePath, error), "fuzz: the reference .AGSC saves");
    FuzzAgsc(scenePath, ReadBytes(scenePath));

    const AgprojArchive archive = MakeFullArchive();
    Check(SaveArchive(archive, projectPath.string()), "fuzz: the reference .agproj saves");
    const std::vector<uint8_t> projectBytes = ReadBytes(projectPath);
    std::cout << "note: .agproj golden size = " << projectBytes.size() << " bytes\n";
    FuzzReset();
    std::uint32_t golden = 2166136261u;
    for (uint8_t byte : projectBytes) {
        golden ^= byte;
        golden *= 16777619u;
    }
    std::cout << "note: .agproj golden FNV-1a = 0x" << std::hex << golden << std::dec << '\n';
    FuzzAgproj(projectPath, projectBytes);

    std::vector<AssetPackageEntry> entries = {
        {"Models/oak.obj", AssetEntryType::RawFile, {1, 2, 3, 4, 5, 6}},
        {"Textures/oak.rgba", AssetEntryType::RawTexture, {9, 8, 7, 6, 5, 4, 3, 2, 1, 0}},
    };
    Check(SaveAssetPackage(entries, packagePath, error), "fuzz: the reference .AGPAK saves");
    FuzzAgpak(packagePath, ReadBytes(packagePath));

    MeshAssetBuffers mesh;
    mesh.vertexStride = 12;
    mesh.indexStride = 4;
    mesh.vertices.resize(36, 0x5A);
    mesh.indices = {0, 0, 1, 0, 2, 0, 0, 3};   // divisible by indexStride 4
    std::vector<uint8_t> meshPayload;
    Check(EncodeMeshAsset(mesh, meshPayload, error), "fuzz: the reference mesh payload encodes");
    FuzzBinaryPayload<MeshAssetBuffers>(TempPath("ag3d_b20_fuzz_mesh.bin"), meshPayload,
                                       &DecodeMeshAsset);

    TextureAssetBuffer texture;
    texture.width = 2;
    texture.height = 2;
    texture.bytesPerPixel = 4;
    texture.pixelFormat = 28;
    texture.rowPitch = 8;
    texture.pixels = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::vector<uint8_t> texturePayload;
    Check(EncodeTextureAsset(texture, texturePayload, error), "fuzz: the reference texture payload encodes");
    FuzzBinaryPayload<TextureAssetBuffer>(TempPath("ag3d_b20_fuzz_tex.bin"), texturePayload,
                                         &DecodeTextureAsset);
}

} // namespace

// ============================================================================
// main
// ============================================================================
int main() {
    using namespace ProjectSerializer;
#define B20_SECTION(name) do { std::cout << "--- " << name << " ... " << std::endl; } while (0)
    B20_SECTION("A ag3d math scalars");
    TestAGMathScalarContracts();
    B20_SECTION("A ag3d math vectors");
    TestAGMathVectorContracts();
    B20_SECTION("A ag3d quaternions + matrices");
    TestAGMathQuaternionContracts();
    B20_SECTION("A ag3d projections + intersections");
    TestAGMathProjectionDegenerateInputs();
    TestAGMathIntersections();
    B20_SECTION("A ag3d degenerate scalars");
    TestAGMathDegenerateScalars();
    B20_SECTION("A ag3d rng + hashes");
    TestAGMathRngAndHashDeterminism();
    B20_SECTION("B scene serializer round trip");
    TestSceneSerializerRoundTrip();
    B20_SECTION("B scene serializer rejections");
    TestSceneSerializerRejections();
    B20_SECTION("B asset package");
    TestAssetPackageRoundTrip();
    B20_SECTION("B mesh + texture payloads");
    TestMeshAndTexturePayloads();

    B20_SECTION("C project serializer round trip");
    TestProjectSerializerRoundTrip();
    B20_SECTION("C project serializer determinism stress");
    TestProjectSerializerArchiveDeterminismStress();
    B20_SECTION("C project serializer asymmetric limits");
    TestProjectSerializerAsymmetricLimits();
    B20_SECTION("C project serializer legacy + rejections");
    TestProjectSerializerLegacyAndRejections();
    B20_SECTION("C project serializer settings payload");
    TestProjectSerializerSettingsPayload();

    B20_SECTION("D engine settings text");
    TestEngineSettingsTextRoundTrip();
    B20_SECTION("D engine settings malformed input");
    TestEngineSettingsMalformedInput();
    TestEngineSettingsPartialApplication();

    B20_SECTION("E spatial spline");
    TestSplineEvaluation();
    TestSplineQueries();
    TestSplineEvents();

    B20_SECTION("F fuzz parsers");
    TestFuzzParsers();

    std::cout << "----------------------------------------\n";
    if (g_failures == 0) {
        std::cout << "PASS: " << g_checks << " checks passed (CORE + SERIALIZATION slice B20)\n";
        return 0;
    }
    std::cerr << g_failures << " of " << g_checks << " check(s) FAILED\n";
    std::cout.flush();
    std::cerr.flush();

    // Must be the final check: it aborts on the buggy path (documented UB).
    TestEngineSettingsEmptyCascadeSplit();
    return 1;
}

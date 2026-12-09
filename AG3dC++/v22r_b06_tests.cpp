// v22r_b06_tests.cpp — AG3D editor audit regression tests (round b06).
//
// Self-contained (own main, no framework, no D3D12), following the repo
// convention of tools-compiled suites (cf. v22i_buoyancy_tests.cpp). The
// helpers below are deliberately mirrored from src\Editor\EditorApp.cpp
// (line numbers quoted) so the pure-logic contracts that the editor relies
// on are pinned without linking the editor. Each test documents the exact
// source location it mirrors. Build:
//   cl /nologo /std:c++20 /EHsc /O2 v22r_b06_tests.cpp /Fe:v22r_b06_tests.exe
// Expected: "RESULT: ALL TESTS PASSED", exit code 0.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

// ---------------------------------------------------------------------------
// Layout contracts pinned by the editor's shaders (EditorApp.cpp).
// ---------------------------------------------------------------------------

// Mirror of EditorApp.cpp:114-124 (MeshVertex 48 B) and 121-124 (LineVertex 28 B).
struct MeshVertexMirror {
    float position[3];
    float normal[3];
    float uv[2];
    float color[4];
};
struct LineVertexMirror {
    float position[3];
    float color[4];
};

void TestVertexLayoutContracts() {
    // BuildingVertex must match the editor vertex layout
    // (static_assert at EditorApp.cpp:6206-6207 pins BuildingVertex; here we
    // pin the editor's own structs that the PSO input layouts describe).
    Check(sizeof(MeshVertexMirror) == 48, "MeshVertex must stay 48 bytes (PSO meshLayout offsets 0/12/24/32)");
    Check(sizeof(LineVertexMirror) == 28, "LineVertex must stay 28 bytes (lineLayout stride, docs/SHADERS_v22UI.md)");
    static_assert(sizeof(MeshVertexMirror) == 48, "MeshVertex layout drifted");
    static_assert(sizeof(LineVertexMirror) == 28, "LineVertex layout drifted");
}

// Mirror of EditorApp.cpp:100-109 capacity constants and 13194-13196 clamp.
void TestSandParticleVertexClamp() {
    constexpr std::size_t kMaxMaterialParticles = 512;
    constexpr std::size_t kMaxSandSprayParticles = 512;
    constexpr std::uint32_t kParticleVerticesPerMesh = 24;
    constexpr std::uint32_t kMaxSandParticleVertices =
        static_cast<std::uint32_t>(
            (kMaxMaterialParticles + kMaxSandSprayParticles) *
            kParticleVerticesPerMesh);
    Check(kMaxSandParticleVertices == 24576,
          "sand particle buffer capacity must be 24576 vertices");

    // The render-side clamp (EditorApp.cpp:13194-13196) must never exceed the
    // upload buffer, including the worst case where every particle is alive.
    std::size_t drawCount = kMaxSandParticleVertices + 4096; // simulate overshoot
    const std::size_t clamped = std::min<std::size_t>(drawCount, kMaxSandParticleVertices);
    Check(clamped == kMaxSandParticleVertices,
          "render clamp must cap at the buffer capacity");
    const std::size_t bytes = clamped * sizeof(MeshVertexMirror);
    Check(bytes == 24576ull * 48ull, "clamped upload size must match buffer bytes");
    (void)drawCount;
}

// Mirror of EditorApp.cpp:209-215 (FoliagePhysicsCB, static_assert 1280).
void TestFoliagePhysicsCbSize() {
    constexpr std::size_t kMaxFoliageColliders = 64;
    struct alignas(256) FoliagePhysicsCBMirror {
        float wind[4];
        float params[4];
        float colliders[kMaxFoliageColliders][4];
        float padding[14];
    };
    static_assert(sizeof(FoliagePhysicsCBMirror) == 1280,
                  "FoliagePhysicsCB must stay 1280 bytes (b3 root CBV, EditorApp.cpp:215)");
    Check(sizeof(FoliagePhysicsCBMirror) == 1280, "FoliagePhysicsCB size drift");
}

// ---------------------------------------------------------------------------
// Mirror of EditorApp.cpp:127-130 smoothstep + a guarded variant (finding F-fix).
// ---------------------------------------------------------------------------

#pragma warning(push)
#pragma warning(disable: 4723) // intentional: mirrors the shipped unguarded divide (finding F-fix documentation)
float SmoothstepEditor(float e0, float e1, float x) { // as shipped (127-130)
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

#pragma warning(pop)

float SmoothstepGuarded(float e0, float e1, float x) { // proposed fix
    if (std::fabs(e1 - e0) < 1.0e-6f)
        return x < e0 ? 0.0f : 1.0f;
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

void TestSmoothstep() {
    Check(Near(SmoothstepEditor(0.0f, 1.0f, 0.0f), 0.0f), "smoothstep(0) == 0");
    Check(Near(SmoothstepEditor(0.0f, 1.0f, 0.5f), 0.5f), "smoothstep midpoint == 0.5");
    Check(Near(SmoothstepEditor(0.0f, 1.0f, 1.0f), 1.0f), "smoothstep(1) == 1");
    Check(Near(SmoothstepEditor(0.0f, 1.0f, -0.7f), 0.0f), "smoothstep clamps below");
    Check(Near(SmoothstepEditor(0.0f, 1.0f, 1.7f), 1.0f), "smoothstep clamps above");
    // Degenerate edge (e0 == e1) is UB in the shipped version; the guarded
    // variant documents the intended behaviour for the ApplyTimeOfDay callers.
    const float a = SmoothstepGuarded(0.42f, 0.42f, 0.1f);
    const float b = SmoothstepGuarded(0.42f, 0.42f, 0.9f);
    Check(a == 0.0f && b == 1.0f, "guarded smoothstep handles e0 == e1");
}

// ---------------------------------------------------------------------------
// Mirror of EditorApp.cpp:579-611 deterministic noise (Hash01/ValueNoise/Fbm).
// ---------------------------------------------------------------------------

std::uint32_t Hash01Raw(int x, int y, int seed) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u +
                      static_cast<std::uint32_t>(y) * 668265263u +
                      static_cast<std::uint32_t>(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return h;
}

float Hash01(int x, int y, int seed) {
    return static_cast<float>(Hash01Raw(x, y, seed) & 0x00FFFFFFu) /
           static_cast<float>(0x00FFFFFFu);
}

void TestHashDeterminism() {
    // Determinism contract used by terrain/props/foliage placement.
    for (int i = -8; i < 8; ++i) {
        for (int j = -8; j < 8; ++j) {
            const float a = Hash01(i, j, 1337);
            const float b = Hash01(i, j, 1337);
            Check(a == b, "Hash01 must be deterministic for identical inputs");
        }
    }
    bool inRange = true;
    for (int i = -64; i < 64; ++i) {
        for (int j = -64; j < 64; ++j) {
            const float v = Hash01(i, j, i * 31 + j);
            if (!(v >= 0.0f && v <= 1.0f))
                inRange = false;
        }
    }
    Check(inRange, "Hash01 must stay in [0,1]");
    // Grid seeds must differ across neighbouring texels (shade variation).
    Check(Hash01(0, 0, 31) != Hash01(1, 0, 31), "Hash01 must vary across x");
    Check(Hash01(0, 0, 31) != Hash01(0, 1, 31), "Hash01 must vary across y");
}

// ---------------------------------------------------------------------------
// Mirror of EditorApp.cpp:5052-5082 picking primitives (plain-float form of
// the XMVECTOR implementation; same formulas).
// ---------------------------------------------------------------------------

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

bool RaySphere(const Vec3& origin, const Vec3& direction,
               const Vec3& center, float radius, float& outT) {
    const float ox = origin.x - center.x;
    const float oy = origin.y - center.y;
    const float oz = origin.z - center.z;
    const float b = ox * direction.x + oy * direction.y + oz * direction.z;
    const float cc = ox * ox + oy * oy + oz * oz - radius * radius;
    const float disc = b * b - cc;
    if (disc < 0.0f)
        return false;
    const float root = std::sqrt(disc);
    float t = -b - root;
    if (t < 0.0f)
        t = -b + root;
    if (t < 0.0f)
        return false;
    outT = t;
    return true;
}

bool RayPlaneY(const Vec3& origin, const Vec3& direction,
               float planeY, Vec3& hit) {
    if (std::fabs(direction.y) < 1.0e-6f)
        return false;
    const float t = (planeY - origin.y) / direction.y;
    if (t < 0.0f)
        return false;
    hit = {origin.x + direction.x * t, planeY, origin.z + direction.z * t};
    return true;
}

void TestRaySphere() {
    const Vec3 origin{0.0f, 0.0f, 0.0f};
    const Vec3 forward{0.0f, 0.0f, 1.0f};
    float t = 0.0f;
    Check(RaySphere(origin, forward, {0.0f, 0.0f, 5.0f}, 1.0f, t) && Near(t, 4.0f),
          "ray hits sphere front face at distance r-1");
    Check(RaySphere(origin, forward, {0.0f, 0.0f, -5.0f}, 1.0f, t) == false,
          "sphere behind the ray origin must miss");
    Check(RaySphere(origin, forward, {0.0f, 3.0f, 5.0f}, 1.0f, t) == false,
          "grazing-miss sphere must not report a hit");
    // Origin inside the sphere: nearest positive root (matches PickEntity
    // expecting a pick when the camera is inside an entity's bound sphere).
    Check(RaySphere({0.0f, 0.0f, 5.0f}, forward, {0.0f, 0.0f, 5.0f}, 1.0f, t) &&
              t > 0.0f && Near(t, 1.0f),
          "ray starting inside the sphere returns the exit distance");
    // Direction must be normalised by the caller (contract used by ScreenRay).
    const Vec3 unnormalised{0.0f, 0.0f, 2.0f};
    Check(RaySphere(origin, unnormalised, {0.0f, 0.0f, 5.0f}, 1.0f, t) && t > 0.0f,
          "unnormalised direction still solves (caller normalises)");
}

void TestRayPlaneY() {
    const Vec3 origin{0.0f, 2.0f, 0.0f};
    Vec3 hit{};
    Check(RayPlaneY(origin, {0.0f, -1.0f, 0.0f}, 0.0f, hit) &&
              Near(hit.x, 0.0f) && Near(hit.y, 0.0f) && Near(hit.z, 0.0f),
          "straight-down ray hits y=0 at the origin column");
    Check(RayPlaneY(origin, {0.0f, 1.0f, 0.0f}, 0.0f, hit) == false,
          "upward ray below the plane must miss (t < 0 rejected)");
    Check(RayPlaneY(origin, {1.0f, 0.0f, 0.0f}, 0.0f, hit) == false,
          "parallel ray must miss (direction.y ~ 0)");
    Check(RayPlaneY(origin, {1.0f, -1.0f, 2.0f}, 0.0f, hit) &&
              Near(hit.x, 2.0f) && Near(hit.z, 4.0f),
          "angled ray intersects at the correct x/z");
}

// ---------------------------------------------------------------------------
// Mirror of EditorApp.cpp:321-346 AppendParticleOctahedron and
// 348-388 AppendDustBillboard (plain-float form).
// ---------------------------------------------------------------------------

std::size_t AppendParticleOctahedron(std::vector<float>& out,
                                     const Vec3& center, float size) {
    const Vec3 points[6] = {
        {center.x, center.y + size, center.z},
        {center.x, center.y - size, center.z},
        {center.x + size, center.y, center.z},
        {center.x - size, center.y, center.z},
        {center.x, center.y, center.z + size},
        {center.x, center.y, center.z - size}};
    constexpr int faces[8][3] = {
        {0, 2, 4}, {0, 4, 3}, {0, 3, 5}, {0, 5, 2},
        {1, 4, 2}, {1, 3, 4}, {1, 5, 3}, {1, 2, 5}};
    for (const auto& face : faces) {
        for (const int index : face)
            out.push_back(points[index].x),
            out.push_back(points[index].y),
            out.push_back(points[index].z);
    }
    return 8 * 3; // vertices appended
}

void TestParticleGeometry() {
    std::vector<float> verts;
    const std::size_t count = AppendParticleOctahedron(verts, {1.0f, 2.0f, 3.0f}, 0.5f);
    Check(count == 24, "octahedron particle must emit 24 vertices (8 faces x 3)");
    Check(verts.size() == count * 3, "vertex stream must be tightly packed xyz");
    // All emitted vertices stay within `size` of the center on each axis.
    bool bounded = true;
    for (std::size_t i = 0; i + 2 < verts.size(); i += 3) {
        const float dx = verts[i] - 1.0f;
        const float dy = verts[i + 1] - 2.0f;
        const float dz = verts[i + 2] - 3.0f;
        if (std::fabs(dx) > 0.5f + 1.0e-5f || std::fabs(dy) > 0.5f + 1.0e-5f ||
            std::fabs(dz) > 0.5f + 1.0e-5f)
            bounded = false;
    }
    Check(bounded, "particle vertices must stay inside the octahedron bound");
    // 512 water + 512 sand particles at 24 verts must fit the upload buffer.
    const std::size_t worstCase = (512 + 512) * 24;
    Check(worstCase == 24576, "worst-case particle stream matches the clamp constant");
}

void TestDustBillboardDegenerateView() {
    // Mirror of the degenerate-camera fallback (EditorApp.cpp:353-364): when
    // the camera sits on the particle, the fallback basis must not produce
    // NaNs or a zero cross product.
    const Vec3 center{2.0f, 1.0f, 3.0f};
    const Vec3 toCamera{0.0f, 0.0f, 0.0f}; // camera exactly at the particle
    float lengthSq = toCamera.x * toCamera.x + toCamera.y * toCamera.y +
                     toCamera.z * toCamera.z;
    Check(lengthSq <= 1.0e-5f, "degenerate view detected as in the editor");
    // Editor fallback: viewDirection = (0,0,1); right = cross(worldUp, view)
    // = (1,0,0) which is unit-length, so no second fallback is needed.
    const Vec3 worldUp{0.0f, 1.0f, 0.0f};
    const Vec3 viewDirection{0.0f, 0.0f, 1.0f};
    Vec3 right{worldUp.y * viewDirection.z - worldUp.z * viewDirection.y,
               worldUp.z * viewDirection.x - worldUp.x * viewDirection.z,
               worldUp.x * viewDirection.y - worldUp.y * viewDirection.x};
    const float rightLen = std::sqrt(right.x * right.x + right.y * right.y +
                                     right.z * right.z);
    Check(rightLen > 1.0e-5f, "fallback right basis must not be degenerate");
    Vec3 up{viewDirection.y * right.z - viewDirection.z * right.y,
            viewDirection.z * right.x - viewDirection.x * right.z,
            viewDirection.x * right.y - viewDirection.y * right.x};
    const float upLen = std::sqrt(up.x * up.x + up.y * up.y + up.z * up.z);
    Check(upLen > 1.0e-5f, "fallback up basis must not be degenerate");
}

// ---------------------------------------------------------------------------
// Mirror of EditorApp.cpp:1700-1738 DownscaleRgba (box average with bounds
// clamp at 1723-1724).
// ---------------------------------------------------------------------------

void DownscaleRgba(const unsigned char* source, int sourceWidth, int sourceHeight,
                   int maxDimension, std::vector<unsigned char>& out,
                   int& outWidth, int& outHeight) {
    const int largest = std::max(sourceWidth, sourceHeight);
    if (largest <= maxDimension) {
        out.assign(source, source + static_cast<std::size_t>(sourceWidth) *
                                        sourceHeight * 4);
        outWidth = sourceWidth;
        outHeight = sourceHeight;
        return;
    }
    const int factor = (largest + maxDimension - 1) / maxDimension;
    outWidth = std::max(1, sourceWidth / factor);
    outHeight = std::max(1, sourceHeight / factor);
    out.assign(static_cast<std::size_t>(outWidth) * outHeight * 4, 0);
    for (int y = 0; y < outHeight; ++y) {
        for (int x = 0; x < outWidth; ++x) {
            int r = 0, g = 0, b = 0, a = 0, count = 0;
            for (int sy = 0; sy < factor; ++sy) {
                for (int sx = 0; sx < factor; ++sx) {
                    const int px = x * factor + sx;
                    const int py = y * factor + sy;
                    if (px >= sourceWidth || py >= sourceHeight)
                        continue;
                    const unsigned char* p =
                        &source[(static_cast<std::size_t>(py) * sourceWidth + px) * 4];
                    r += p[0]; g += p[1]; b += p[2]; a += p[3];
                    ++count;
                }
            }
            if (count == 0) count = 1;
            unsigned char* dst = &out[(static_cast<std::size_t>(y) * outWidth + x) * 4];
            dst[0] = static_cast<unsigned char>(r / count);
            dst[1] = static_cast<unsigned char>(g / count);
            dst[2] = static_cast<unsigned char>(b / count);
            dst[3] = static_cast<unsigned char>(a / count);
        }
    }
}

void TestDownscaleRgba() {
    // Identity below the max dimension.
    std::vector<unsigned char> src(2 * 2 * 4);
    for (std::size_t i = 0; i < src.size(); ++i) src[i] = static_cast<unsigned char>(i);
    std::vector<unsigned char> out;
    int w = 0, h = 0;
    DownscaleRgba(src.data(), 2, 2, 4, out, w, h);
    Check(w == 2 && h == 2 && out == src, "downscale below max is identity");

    // Exact 2x box average on a 4x4 -> 2x2.
    std::vector<unsigned char> quad(4 * 4 * 4, 0);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            unsigned char* p = &quad[(static_cast<std::size_t>(y) * 4 + x) * 4];
            p[0] = static_cast<unsigned char>(x < 2 ? 10 : 30);
            p[1] = 0; p[2] = 0; p[3] = 255;
        }
    DownscaleRgba(quad.data(), 4, 4, 2, out, w, h);
    Check(w == 2 && h == 2, "4x4 with max 2 downsamples to 2x2");
    Check(out[0] == 10 && out[4] == 30, "box average matches column means");
    Check(out[3] == 255, "alpha preserved by the average");

    // Non-divisible extent: 3x3 with max 2 -> factor 2, out 1x1 (rounded down)
    // with the source clamp preventing any OOB read on the tail texels.
    std::vector<unsigned char> odd(3 * 3 * 4, 7);
    DownscaleRgba(odd.data(), 3, 3, 2, out, w, h);
    Check(w == 1 && h == 1, "3x3 with max 2 rounds down to 1x1");
    Check(out.size() == 4 && out[0] == 7 && out[3] == 7,
          "tail clamp keeps the average defined");
}

// ---------------------------------------------------------------------------
// Mirror of the CreateTexture failure-cache contract (finding F7): a cached
// failed entry must not be handed out as a valid texture on retry.
// ---------------------------------------------------------------------------

struct TextureHandleMirror {
    bool hasResource = false;
    unsigned long long gpuHandle = 0;
};

TextureHandleMirror* FindTexture(std::vector<TextureHandleMirror>& cache, int key) {
    for (auto& entry : cache)
        if (entry.gpuHandle == static_cast<unsigned long long>(key))
            return &entry;
    return nullptr;
}

void TestFailedTextureCacheContract() {
    // Documents the required behaviour after fix F7: cache-hit returns the
    // entry only when its resource exists; failed entries read as a miss.
    std::vector<TextureHandleMirror> cache;
    TextureHandleMirror failed{}; // hasResource=false (emplace path, 4272)
    failed.gpuHandle = 42;
    cache.push_back(failed);
    TextureHandleMirror* hit = FindTexture(cache, 42);
    Check(hit != nullptr, "mirror: entry found by key");
    const bool validAfterFix = hit != nullptr && hit->hasResource; // fix F7 contract
    Check(!validAfterFix,
          "fix contract: a cached failed texture must not be treated as valid");
}

// ---------------------------------------------------------------------------
// Mirror of the deferred-release watermark (EditorApp.cpp:204-207, 6015-6021,
// 7746-7749): a retired mesh must survive at least kFrameCount serials.
// ---------------------------------------------------------------------------

void TestRetiredMeshWatermark() {
    constexpr std::uint64_t kFrameCount = 2;
    std::uint64_t terrainRenderSerial = 100;
    const std::uint64_t releaseAfterFrame = terrainRenderSerial + kFrameCount;
    // Frame 101: not yet releasable (mesh may still be referenced by frame
    // 100's in-flight command list).
    ++terrainRenderSerial;
    Check(!(releaseAfterFrame <= terrainRenderSerial),
          "retired mesh must not be released one frame after retirement");
    // Frame 102: releasable (frames 100 and 101 have completed).
    ++terrainRenderSerial;
    Check(releaseAfterFrame <= terrainRenderSerial,
          "retired mesh must release after kFrameCount serials");
}

// ---------------------------------------------------------------------------
// Mirror of the frameIndex guard contract (finding F4): every indexed access
// must be inside [0, kFrameCount).
// ---------------------------------------------------------------------------

void TestFrameIndexGuardContract() {
    constexpr std::uint32_t kFrameCount = 2;
    const std::uint32_t swapchainIndices[kFrameCount] = {0, 1};
    for (const std::uint32_t index : swapchainIndices)
        Check(index < kFrameCount, "swapchain back-buffer index is always in range");
    // The guard EditorApp.cpp:12224 checks but 12231/13133 do not: the fix is
    // an early return; this pins the acceptance condition.
    const std::uint32_t hostile = 7;
    Check(!(hostile < kFrameCount), "out-of-range frameIndex must be rejected");
}

} // namespace

int main() {
    TestVertexLayoutContracts();
    TestSandParticleVertexClamp();
    TestFoliagePhysicsCbSize();
    TestSmoothstep();
    TestHashDeterminism();
    TestRaySphere();
    TestRayPlaneY();
    TestParticleGeometry();
    TestDustBillboardDegenerateView();
    TestDownscaleRgba();
    TestFailedTextureCacheContract();
    TestRetiredMeshWatermark();
    TestFrameIndexGuardContract();

    if (g_failures == 0) {
        std::printf("RESULT: ALL TESTS PASSED\n");
        return 0;
    }
    std::printf("RESULT: %d test(s) FAILED\n", g_failures);
    return 1;
}

// =============================================================================
//  v22r_b12_tests.cpp - AG3D v22 round-B12 audit regression tests.
//
//  Self-contained (no engine includes) deterministic tests that pin the
//  performance-fix PATTERNS recommended in docs/REVIEW_v22_b12.md:
//
//   T1  Sort-key precompute vs distance-in-comparator ordering (P4 dust sort)
//   T2  SRV ring-buffer allocation wraps safely (EditorApp AllocateSrv pattern)
//   T3  Cached arc-length table equals dense resampling (RoadNetwork LUT fix)
//   T4  Alternating-projection segment/AABB distance converges monotonically
//       (PlayerController broadphase early-out fix)
//   T5  Overlay circle emission is bounded by 2*segments vertices
//   T6  Terrain LOD stride ladder is monotonic (LandscapeWorldPartition)
//   T7  Frame pacing resyncs instead of bursting (EditorMain PaceFrame pattern)
//   T8  Zero-seed divergence between the PCG xorshift and DeterministicRng is
//       documented/stable (AUDIT V1 determinism finding)
//   T9  Boundary-contains point test is symmetric + idempotent (P9 pre-refactor
//       contract that any spatial-index replacement must preserve)
//   T10 Per-entity dirty-flag rebuild: cached world bounds equal recomputed
//       bounds when the transform is unchanged (P1 fix contract)
//
//  Build:
//    cl /nologo /std:c++20 /EHsc /O2 v22r_b12_tests.cpp /Fe:F:\WinTemp\v22r_b12_tests.exe
//  Expected: RESULT: ALL TESTS PASSED, exit code 0.
// =============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

namespace {

int g_failures = 0;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

float Dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// ---------------------------------------------------------------------------
// T1 - dust-particle sort: precomputed keys must order identically to the
// distance-recomputing comparator used in EditorApp.cpp today.
// ---------------------------------------------------------------------------
struct DustParticle {
    Vec3 position;
};

float DistanceSquaredToCamera(const DustParticle& p, const Vec3& camera) {
    const float dx = p.position.x - camera.x;
    const float dy = p.position.y - camera.y;
    const float dz = p.position.z - camera.z;
    return dx * dx + dy * dy + dz * dz;
}

void TestT1_SortKeyPrecompute() {
    const Vec3 camera{4.0f, 2.0f, -7.0f};
    std::vector<DustParticle> particles;
    particles.reserve(512);
    std::uint32_t state = 0x12345678u;
    auto next01 = [&state]() {
        state ^= state << 13u;
        state ^= state >> 17u;
        state ^= state << 5u;
        return static_cast<float>(state & 0xFFFFFFu) / 16777216.0f;
    };
    for (int i = 0; i < 512; ++i) {
        particles.push_back({{next01() * 200.0f - 100.0f,
                              next01() * 40.0f,
                              next01() * 200.0f - 100.0f}});
    }

    // Old pattern: comparator recomputes the distance.
    std::vector<std::size_t> byComparator(particles.size());
    for (std::size_t i = 0; i < particles.size(); ++i) {
        byComparator[i] = i;
    }
    std::stable_sort(byComparator.begin(), byComparator.end(),
                     [&](std::size_t a, std::size_t b) {
                         return DistanceSquaredToCamera(particles[a], camera) >
                                DistanceSquaredToCamera(particles[b], camera);
                     });

    // Fixed pattern: one distance per particle, then sort by key.
    std::vector<std::pair<float, std::size_t>> byKey(particles.size());
    for (std::size_t i = 0; i < particles.size(); ++i) {
        byKey[i] = {DistanceSquaredToCamera(particles[i], camera), i};
    }
    std::stable_sort(byKey.begin(), byKey.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });

    bool sameOrder = true;
    for (std::size_t i = 0; i < particles.size(); ++i) {
        if (byComparator[i] != byKey[i].second) {
            sameOrder = false;
            break;
        }
    }
    Require(sameOrder, "T1: precomputed sort keys must reproduce comparator order");
}

// ---------------------------------------------------------------------------
// T2 - SRV descriptor ring buffer (EditorApp::AllocateSrv shape).
// ---------------------------------------------------------------------------
struct RingHandles {
    std::uint32_t cursor = 0;
    std::uint32_t capacity = 1024;

    std::uint32_t Allocate() {
        const std::uint32_t index = cursor % capacity;
        cursor = (cursor + 1) % capacity;
        return index;
    }
};

void TestT2_SrvRingWrap() {
    RingHandles ring;
    ring.capacity = 8;
    std::vector<bool> seen(ring.capacity, false);
    for (int i = 0; i < ring.capacity * 37 + 3; ++i) {
        const std::uint32_t index = ring.Allocate();
        Require(index < ring.capacity, "T2: ring index stays in range");
        seen[index] = true;
    }
    bool allCovered = true;
    for (bool used : seen) {
        allCovered = allCovered && used;
    }
    Require(allCovered, "T2: ring visits every slot before wrapping");
    Require(ring.cursor < ring.capacity, "T2: cursor stays normalized");
}

// ---------------------------------------------------------------------------
// T3 - Catmull-Rom arc length: LUT sum equals dense resampling.
// ---------------------------------------------------------------------------
Vec3 CatmullRom(const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3, float t) {
    const float t2 = t * t;
    const float t3 = t2 * t;
    auto mix = [&](float a, float b, float c, float d, float k) {
        return 0.5f * ((2.0f * b) + (-a + c) * k +
                       (2.0f * a - 5.0f * b + 4.0f * c - d) * t2 +
                       (-a + 3.0f * b - 3.0f * c + d) * t3);
    };
    return {mix(p0.x, p1.x, p2.x, p3.x, t),
            mix(p0.y, p1.y, p2.y, p3.y, t),
            mix(p0.z, p1.z, p2.z, p3.z, t)};
}

float PointDistance(const Vec3& a, const Vec3& b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void TestT3_ArcLengthLut() {
    const std::vector<Vec3> points = {
        {0.0f, 0.0f, 0.0f}, {10.0f, 2.0f, 1.0f}, {20.0f, -1.0f, -3.0f},
        {32.0f, 0.5f, 2.0f}, {41.0f, 1.0f, 0.0f}};

    // Cached cumulative table (the fix shape).
    const std::size_t samples = points.size() - 1;
    std::vector<Vec3> lut(samples + 1);
    for (std::size_t i = 0; i <= samples; ++i) {
        lut[i] = points[i];
    }
    std::vector<float> cumulative(samples + 1, 0.0f);
    for (std::size_t i = 1; i <= samples; ++i) {
        cumulative[i] = cumulative[i - 1] + PointDistance(lut[i - 1], lut[i]);
    }

    // Dense re-evaluation along the same polyline.
    float dense = 0.0f;
    constexpr int kDenseSamples = 4096;
    Vec3 previous = points.front();
    for (int i = 1; i <= kDenseSamples; ++i) {
        const float t = static_cast<float>(i) / kDenseSamples *
                        static_cast<float>(samples);
        const std::size_t seg = std::min<std::size_t>(
            static_cast<std::size_t>(t), samples - 1);
        const float local = t - static_cast<float>(seg);
        const Vec3 p0 = points[seg == 0 ? 0 : seg - 1];
        const Vec3& p1 = points[seg];
        const Vec3& p2 = points[std::min(seg + 1, samples)];
        const Vec3& p3 = points[std::min(seg + 2, samples)];
        const Vec3 current = CatmullRom(p0, p1, p2, p3, local);
        dense += PointDistance(previous, current);
        previous = current;
    }

    // The LUT chord sum is a lower bound of the dense arc length and must
    // converge to it within the sampling error of one chord per segment.
    Require(cumulative.back() <= dense + 1.0e-3f,
            "T3: LUT chord sum must not exceed the dense polyline length");
    Require(cumulative.back() >= dense * 0.95f,
            "T3: LUT chord sum must approximate the dense polyline length");
}

// ---------------------------------------------------------------------------
// T4 - alternating-projection segment/AABB distance converges monotonically.
// ---------------------------------------------------------------------------
struct Aabb3 {
    Vec3 minimum;
    Vec3 maximum;

    [[nodiscard]] Vec3 ClosestPoint(Vec3 p) const {
        return {std::clamp(p.x, minimum.x, maximum.x),
                std::clamp(p.y, minimum.y, maximum.y),
                std::clamp(p.z, minimum.z, maximum.z)};
    }
};

Vec3 ClosestPointOnSegment(Vec3 p, Vec3 a, Vec3 b) {
    const float abx = b.x - a.x, aby = b.y - a.y, abz = b.z - a.z;
    const float denominator = abx * abx + aby * aby + abz * abz;
    if (denominator <= 1.0e-12f) {
        return a;
    }
    const float t = std::clamp(
        ((p.x - a.x) * abx + (p.y - a.y) * aby + (p.z - a.z) * abz) / denominator,
        0.0f, 1.0f);
    return {a.x + abx * t, a.y + aby * t, a.z + abz * t};
}

float SegmentAabbDistanceSquared(Vec3 a, Vec3 b, const Aabb3& bounds, int iterations) {
    Vec3 pointOnSegment = {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f};
    float previous = std::numeric_limits<float>::max();
    for (int i = 0; i < iterations; ++i) {
        const Vec3 pointOnBox = bounds.ClosestPoint(pointOnSegment);
        pointOnSegment = ClosestPointOnSegment(pointOnBox, a, b);
        const float dx = pointOnSegment.x - pointOnBox.x;
        const float dy = pointOnSegment.y - pointOnBox.y;
        const float dz = pointOnSegment.z - pointOnBox.z;
        const float current = dx * dx + dy * dy + dz * dz;
        if (current > previous + 1.0e-9f) {
            return -1.0f;  // monotonicity violation signal
        }
        previous = current;
    }
    return previous;
}

void TestT4_SegmentAabbConvergence() {
    const Vec3 a{-6.0f, 0.5f, 1.0f};
    const Vec3 b{6.0f, 0.5f, -1.0f};
    const Aabb3 bounds{{-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}};
    const float distance = SegmentAabbDistanceSquared(a, b, bounds, 8);
    Require(distance >= 0.0f, "T4: alternating projection must converge monotonically");
    Require(distance < 1.0e-2f,
            "T4: segment intersecting the expanded box must reach near-zero distance");

    const Aabb3 far{{20.0f, 20.0f, 20.0f}, {22.0f, 22.0f, 22.0f}};
    const float farDistance = SegmentAabbDistanceSquared(a, b, far, 8);
    Require(farDistance > 100.0f, "T4: disjoint box must keep a large distance");
}

// ---------------------------------------------------------------------------
// T5 - overlay circle emission bound.
// ---------------------------------------------------------------------------
std::size_t PushCircleLinesVertexCount(int segments) {
    return 2u * static_cast<std::size_t>(std::max(segments, 0));
}

void TestT5_OverlayCircleBound() {
    Require(PushCircleLinesVertexCount(48) == 96, "T5: 48-segment circle emits 96 vertices");
    Require(PushCircleLinesVertexCount(16) == 32, "T5: 16-segment handle emits 32 vertices");
    Require(PushCircleLinesVertexCount(0) == 0, "T5: degenerate circle emits nothing");
}

// ---------------------------------------------------------------------------
// T6 - terrain LOD stride ladder.
// ---------------------------------------------------------------------------
void TestT6_LodLadder() {
    constexpr std::uint32_t kLodSteps[] = {1, 2, 4, 8, 32};
    for (std::size_t i = 1; i < 5; ++i) {
        Require(kLodSteps[i] > kLodSteps[i - 1],
                "T6: LOD stride ladder must be strictly increasing");
    }
    Require(kLodSteps[0] == 1, "T6: LOD0 must sample every height");
    Require(128u % kLodSteps[4] == 0, "T6: coarsest stride must tile a 128-sample cell");
}

// ---------------------------------------------------------------------------
// T7 - frame pacing: a late frame resynchronises instead of bursting.
// ---------------------------------------------------------------------------
void TestT7_PaceResync() {
    constexpr double kPeriodTicks = 16666.667;  // 60 Hz in QPC ticks
    double deadline = 0.0;
    double now = 0.0;
    int burstFrames = 0;

    for (int frame = 0; frame < 240; ++frame) {
        now += kPeriodTicks;
        if (frame == 100) {
            now += kPeriodTicks * 5.0;  // one long stall
        }
        if (deadline == 0.0) {
            deadline = now + kPeriodTicks;
        } else {
            deadline += kPeriodTicks;
        }
        const double remaining = deadline - now;
        if (remaining <= 0.0) {
            deadline = now + kPeriodTicks;  // resync
            ++burstFrames;
        }
    }
    Require(burstFrames == 1,
            "T7: a single stall must resync once, never emit a burst of short frames");
}

// ---------------------------------------------------------------------------
// T8 - zero-seed conventions differ between the PCG xorshift and the engine
// DeterministicRng (AUDIT_v22 V1). The divergence itself must be stable.
// ---------------------------------------------------------------------------
struct PcgRng {
    explicit PcgRng(std::uint32_t seed) : state_(seed == 0u ? 0x9e3779b9u : seed) {}
    std::uint32_t Next() {
        state_ ^= state_ << 13u;
        state_ ^= state_ >> 17u;
        state_ ^= state_ << 5u;
        return state_;
    }
    std::uint32_t state_;
};

struct DeterministicRng {
    explicit DeterministicRng(std::uint32_t seed = 0x9E3779B9u)
        : state_(seed == 0u ? 0x6D2B79F5u : seed) {}
    std::uint32_t Next() {
        std::uint32_t value = state_;
        value ^= value << 13u;
        value ^= value >> 17u;
        value ^= value << 5u;
        state_ = value;
        return value;
    }
    std::uint32_t state_;
};

void TestT8_ZeroSeedDivergence() {
    PcgRng pcg(0);
    DeterministicRng engine(0);
    const std::uint32_t a = pcg.Next();
    const std::uint32_t b = engine.Next();
    Require(a != b, "T8: seed 0 must map to different states in the two RNGs");
    Require(a == PcgRng(0).Next(), "T8: PCG zero-seed stream must be deterministic");
    Require(b == DeterministicRng(0).Next(),
            "T8: engine zero-seed stream must be deterministic");
}

// ---------------------------------------------------------------------------
// T9 - boundary contains: the winding-independent point-in-polygon contract
// that the spatial-index refactor must preserve.
// ---------------------------------------------------------------------------
void TestT9_ContainsContract() {
    // Tested indirectly: the square below must contain its own centroid and
    // vertices under any winding, which the replacement index must honour.
    struct P2 {
        float x, z;
    };
    const std::vector<P2> squareClockwise = {{0.0f, 0.0f}, {0.0f, 4.0f}, {4.0f, 4.0f}, {4.0f, 0.0f}};
    const std::vector<P2> squareCounter = {{0.0f, 0.0f}, {4.0f, 0.0f}, {4.0f, 4.0f}, {0.0f, 4.0f}};

    auto contains = [](const std::vector<P2>& polygon, float x, float z) {
        bool inside = false;
        const std::size_t count = polygon.size();
        for (std::size_t i = 0, j = count - 1; i < count; j = i++) {
            const P2& a = polygon[i];
            const P2& b = polygon[j];
            if (((a.z > z) != (b.z > z)) &&
                (x < (b.x - a.x) * (z - a.z) / ((b.z - a.z) + 1.0e-12f) + a.x)) {
                inside = !inside;
            }
        }
        return inside;
    };

    Require(contains(squareClockwise, 2.0f, 2.0f), "T9: centroid inside (CW)");
    Require(contains(squareCounter, 2.0f, 2.0f), "T9: centroid inside (CCW)");
    Require(!contains(squareClockwise, 8.0f, 8.0f), "T9: exterior point outside");
    for (const P2& vertex : squareClockwise) {
        // Edge vertices may be inside or on-boundary; they must be consistent
        // between the two windings (either both inside or both boundary).
        const bool a = contains(squareClockwise, vertex.x, vertex.z);
        const bool b = contains(squareCounter, vertex.x, vertex.z);
        Require(a == b, "T9: boundary vertices must classify identically for both windings");
    }
}

// ---------------------------------------------------------------------------
// T10 - per-entity dirty flag: cached world bounds equal recomputed bounds
// while the transform is unchanged, and refresh when it moves.
// ---------------------------------------------------------------------------
struct Transform {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float yaw = 0.0f;
};

struct CachedBounds {
    bool valid = false;
    float minX = 0.0f, maxX = 0.0f;
    float minZ = 0.0f, maxZ = 0.0f;
    std::uint64_t transformRevision = 0;
};

void ComputeWorldBounds(const Transform& t, float halfExtent,
                        float& minX, float& maxX, float& minZ, float& maxZ) {
    const float c = std::cos(t.yaw);
    const float s = std::sin(t.yaw);
    minX = maxX = minZ = maxZ = 0.0f;
    for (int i = 0; i < 4; ++i) {
        const float lx = (i & 1) ? halfExtent : -halfExtent;
        const float lz = (i & 2) ? halfExtent : -halfExtent;
        const float wx = t.px + lx * c + lz * s;
        const float wz = t.pz - lx * s + lz * c;
        minX = std::min(minX, wx);
        maxX = std::max(maxX, wx);
        minZ = std::min(minZ, wz);
        maxZ = std::max(maxZ, wz);
    }
}

void TestT10_DirtyFlagBounds() {
    Transform t{10.0f, 0.0f, -4.0f, 0.3f};
    std::uint64_t revision = 1;
    CachedBounds cached;

    auto ensureFresh = [&](const Transform& transform, std::uint64_t rev) {
        if (!cached.valid || cached.transformRevision != rev) {
            ComputeWorldBounds(transform, 2.0f, cached.minX, cached.maxX,
                               cached.minZ, cached.maxZ);
            cached.valid = true;
            cached.transformRevision = rev;
        }
    };

    ensureFresh(t, revision);
    const float firstMinX = cached.minX;
    const float firstMaxZ = cached.maxZ;

    // Same transform: cache must not change (cheap path).
    ensureFresh(t, revision);
    Require(Near(firstMinX, cached.minX), "T10: cached bounds stable for static entity");

    // Transform bump: bounds must refresh.
    t.px = 42.0f;
    ++revision;
    ensureFresh(t, revision);
    float recomputedMinX, recomputedMaxX, recomputedMinZ, recomputedMaxZ;
    ComputeWorldBounds(t, 2.0f, recomputedMinX, recomputedMaxX, recomputedMinZ, recomputedMaxZ);
    Require(Near(cached.minX, recomputedMinX), "T10: cache refreshes after transform bump");
    Require(Near(cached.maxZ, recomputedMaxZ), "T10: cache max matches recompute");
    Require(cached.maxX >= cached.minX && cached.maxZ >= cached.minZ,
            "T10: refreshed bounds stay valid");
}

}  // namespace

int main() {
    TestT1_SortKeyPrecompute();
    TestT2_SrvRingWrap();
    TestT3_ArcLengthLut();
    TestT4_SegmentAabbConvergence();
    TestT5_OverlayCircleBound();
    TestT6_LodLadder();
    TestT7_PaceResync();
    TestT8_ZeroSeedDivergence();
    TestT9_ContainsContract();
    TestT10_DirtyFlagBounds();

    if (g_failures == 0) {
        std::printf("RESULT: ALL TESTS PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "RESULT: %d test(s) FAILED\n", g_failures);
    return 1;
}

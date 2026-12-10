// =============================================================================
// v22r_j02_tests.cpp
//
// AG3D v22 - audit round "j02" regression guards.
//
// Scope of the audit: src\ (AI, World, Environment, Camera, Gameplay,
// Pathfinding, Assets, Core serializers) + src\Editor\ (EditorApp.cpp,
// EditorMain.cpp), cross-checked against Release\dumps\dump1..3.txt.
//
// Each test is a standalone model of the engine logic that the audit flagged:
// the engine headers are deliberately not included so the file builds with a
// plain `g++ -std=c++20 -O2 -Wall -Wextra` (same convention as
// v22r_c20_tests.cpp / v22r_h02_tests.cpp).
//
//  * Checks that PASS  = controls and guards for the proposed fixes.
//  * Checks that FAIL  = guards for open defects; each is labelled
//                        "KNOWN DEFECT (J02-nn)" so the intent is unambiguous.
// =============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

// -----------------------------------------------------------------------------
// J02-01 - src\Assets\ModelImporter.cpp:46-53
// ParseOBJ pushes `vi[i] - 1` with no validation against verts.size(), so
// `f 1 2 5` on a two-vertex file yields {0, 1, 4}.
// -----------------------------------------------------------------------------
void TestObjFaceIndexBounds() {
    const std::size_t vertexCount = 2;   // "v 0 0 0", "v 1 0 0"
    const int face[3] = {1, 2, 5};       // "f 1 2 5"
    std::vector<std::uint32_t> indices;
    for (int i = 0; i < 3; ++i)
        indices.push_back(static_cast<std::uint32_t>(face[i] - 1));

    const std::size_t outOfRange = static_cast<std::size_t>(std::count_if(
        indices.begin(), indices.end(),
        [&](std::uint32_t idx) { return idx >= vertexCount; }));
    Check(outOfRange == 1u,
          "J02-01 model: the current parser emits 1 out-of-range index");

    Check(outOfRange == 0u,
          "KNOWN DEFECT (J02-01): ParseOBJ must reject out-of-range face indices");

    std::vector<std::uint32_t> guarded;
    for (int i = 0; i < 3; ++i) {
        const long long raw = face[i];
        if (raw < 1 || raw > static_cast<long long>(vertexCount))
            continue;                       // malformed face -> skip
        guarded.push_back(static_cast<std::uint32_t>(raw - 1));
    }
    Check(guarded.size() == 2 && guarded[0] == 0 && guarded[1] == 1,
          "J02-01 guard: a validated loader keeps the in-range corners only");
}

// -----------------------------------------------------------------------------
// J02-02 - src\Assets\ModelImporter.cpp:146-148
// `int count; f >> count; resize(static_cast<size_t>(count))` - a negative or
// absurd count becomes a huge size_t.
// -----------------------------------------------------------------------------
void TestAgmatCountIsUnchecked() {
    auto modelResize = [](int count) {
        return static_cast<std::size_t>(count);
    };
    Check(modelResize(-1) > (1ull << 40),
          "J02-02 model: a negative count becomes a huge size_t");
    Check(modelResize(4) == 4u,
          "J02-02 control: a positive count survives unchanged");
    Check(modelResize(-1) <= 4096u,
          "KNOWN DEFECT (J02-02): LoadAGMAT must range-check the entry count");
}// -----------------------------------------------------------------------------
// J02-03 - src\World\Foliage\ProceduralFoliageSystem.cpp:794-797
// mesh.vertices.reserve(expectedClumps * 144u + paintedInBounds * 144u) is
// driven by the *requested* clump count (up to 98 304) instead of the
// lattice-slot budget that bounds the generation loop.
// -----------------------------------------------------------------------------
void TestGrassReserveBudget() {
    const float patchArea = 128.0f * 128.0f;          // one landscape cell
    const float grassDiskArea = 3.14159265358979f * 18.0f * 18.0f;
    constexpr float retention = 0.71f;
    const std::uint32_t requested =
        static_cast<std::uint32_t>(std::min(3000.0f * patchArea /
                                                (grassDiskArea * retention),
                                            98304.0f));
    const std::size_t expectedClumps =
        static_cast<std::size_t>(std::ceil(static_cast<float>(requested) *
                                           std::min(grassDiskArea / patchArea, 1.0f) *
                                           0.8f));
    const std::size_t reserveVertices = expectedClumps * 144u;
    Check(reserveVertices * 48u > 32ull * 1024ull * 1024ull,
          "J02-03 model: one cell rebuild reserves ~34 MB of vertices");

    // No placement disc leaves `expectedAutomatic` at the full request.
    const std::size_t noDiscReserve = 98304ull * 144ull;
    Check(noDiscReserve * 48ull > 600ull * 1024ull * 1024ull,
          "J02-03 model: without a disc the reserve approaches 670 MB");

    const float latticePitch = std::sqrt(patchArea / static_cast<float>(requested));
    const double slotSpan = (2.0 * 18.0 + latticePitch) / latticePitch;
    const std::int64_t slots = static_cast<std::int64_t>(slotSpan * slotSpan);
    const std::int64_t budgeted = std::min<std::int64_t>(slots, 1ll << 20);
    Check(static_cast<std::size_t>(budgeted) * 144u <= noDiscReserve,
          "KNOWN DEFECT (J02-03): the reserve must be clamped by the lattice budget");
}

// -----------------------------------------------------------------------------
// J02-04 - src\AI\v22\TrafficVehicle.cpp:448-591, 104-109, 1107-1111
// Public lane accessors index m_lanes[lane] with no bounds check, and a
// vehicle that reaches the end of a successor-less lane parks forever.
// -----------------------------------------------------------------------------
struct LaneModel {
    std::vector<float> length;
    float LaneLength(std::uint32_t lane) const { return length[lane]; }   // as-is
    float LaneLengthSafe(std::uint32_t lane) const {
        return lane < length.size() ? length[lane] : 0.0f;
    }
};

void TestTrafficLaneAccessorBounds() {
    LaneModel model;
    model.length = {10.0f, 20.0f};
    volatile float sink = model.LaneLength(9u);     // out-of-bounds read
    (void)sink;
    Check(true, "J02-04 model: m_lanes[9] reads past a 2-entry vector");
    Check(Near(model.LaneLengthSafe(9u), 0.0f),
          "KNOWN DEFECT (J02-04): lane accessors must bounds-check the index");
}

void TestTrafficVehiclesAreNeverDespawned() {
    struct Vehicle { std::uint32_t lane; float distanceAlong; };
    std::vector<Vehicle> vehicles;
    for (std::uint32_t i = 0; i < 8; ++i)
        vehicles.push_back({0u, 100.0f});   // lane 0 has no successor

    for (Vehicle& v : vehicles)
        if (v.distanceAlong >= 100.0f)
            v.distanceAlong = 100.0f;       // parked, never removed

    Check(vehicles.size() == 8u,
          "J02-04 model: 8 dead vehicles stay in m_vehicles");
    Check(vehicles.empty(),
          "KNOWN DEFECT (J02-04): parked traffic vehicles must be retired");

    std::vector<Vehicle> alive;
    for (const Vehicle& v : vehicles)
        if (v.distanceAlong < 100.0f)
            alive.push_back(v);
    Check(alive.empty(), "J02-04 guard: an inactivity despawn empties the list");
}

// -----------------------------------------------------------------------------
// J02-05 - src\AI\v22\TrafficVehicle.cpp:789-833 + 658-701
// FindLeader is O(V) per vehicle (O(V^2) per substep) and UpdateReservations
// is O(I*Q*V) because FindVehicle() is a linear scan.
// -----------------------------------------------------------------------------
void TestTrafficLeaderScanScaling() {
    auto countComparisons = [](std::size_t vehicles) {
        std::size_t comparisons = 0;
        for (std::size_t self = 0; self < vehicles; ++self)
            for (std::size_t other = 0; other < vehicles; ++other)
                if (other != self)
                    ++comparisons;               // FindLeader inner loop
        return comparisons;
    };
    const std::size_t n = 120;
    Check(countComparisons(n) == n * (n - 1),
          "J02-05 model: the leader search is quadratic in the vehicle count");
    const std::size_t halved = countComparisons(n / 2);
    Check(halved * 4u <= countComparisons(n) &&
              halved * 4u + 240u >= countComparisons(n),
          "J02-05 note: the cost tracks the square of the population");
    Check(countComparisons(n) < n,
          "KNOWN DEFECT (J02-05): leader search must use a spatial neighbour query");
}// -----------------------------------------------------------------------------
// J02-06 - src\AI\v22\TrafficVehicle.cpp:1053-1057
// state.speed * (state.speed - leader.speed) /
//     (2 * sqrt(acceleration * comfortableDeceleration)) - zero tuning values
// make the divisor zero and the desired gap NaN/inf.
// -----------------------------------------------------------------------------
void TestIdmDesiredGapIsFinite() {
    auto desiredGap = [](float minimumGap, float timeHeadway, float speed,
                         float leaderSpeed, float acceleration,
                         float comfortableDeceleration) {
        const float divisor = 2.0f * std::sqrt(acceleration *
                                               comfortableDeceleration);
        return minimumGap + timeHeadway * speed +
               speed * (speed - leaderSpeed) / divisor;
    };
    const float unguarded = desiredGap(2.0f, 1.0f, 10.0f, 5.0f, 0.0f, 5.0f);
    Check(!std::isfinite(unguarded),
          "J02-06 model: a zero tuning value makes the term non-finite");
    Check(std::isfinite(unguarded),
          "KNOWN DEFECT (J02-06): IDM must clamp the sqrt product");

    auto desiredGapSafe = [](float minimumGap, float timeHeadway, float speed,
                             float leaderSpeed, float acceleration,
                             float comfortableDeceleration) {
        const float product = std::max(acceleration * comfortableDeceleration,
                                       1.0e-6f);
        const float divisor = 2.0f * std::sqrt(product);
        return minimumGap + timeHeadway * speed +
               speed * (speed - leaderSpeed) / divisor;
    };
    Check(std::isfinite(desiredGapSafe(2.0f, 1.0f, 10.0f, 5.0f, 0.0f, 5.0f)),
          "J02-06 guard: clamping the product keeps the term finite");
}

// -----------------------------------------------------------------------------
// J02-07 - src\Editor\EditorApp.cpp:13397-13408
// The post chain emits a depth transition whose StateBefore is hardcoded to
// D3D12_RESOURCE_STATE_DEPTH_WRITE, but the water scene-colour copy (13093)
// and the volumetric-cloud resolve (13331) have already promoted the tracked
// depthResourceState to DEPTH_READ | PIXEL_SHADER_RESOURCE.
// -----------------------------------------------------------------------------
enum class TrackedState { DepthWrite, DepthReadSrv };

void TestDepthBarrierTracksState() {
    auto promoteForRead = [](TrackedState& state) {
        state = TrackedState::DepthReadSrv;   // water copy / cloud resolve
    };
    TrackedState tracked = TrackedState::DepthWrite;
    promoteForRead(tracked);

    const TrackedState hardcoded = TrackedState::DepthWrite;   // post chain
    Check(tracked != hardcoded,
          "J02-07 model: the tracked and hardcoded states disagree");
    Check(tracked == hardcoded,
          "KNOWN DEFECT (J02-07): the post-chain barrier must use depthResourceState");

    auto barrierFrom = [](TrackedState& state, TrackedState after) {
        const TrackedState before = state;
        state = after;
        return before;
    };
    TrackedState fixed = TrackedState::DepthWrite;
    promoteForRead(fixed);
    const TrackedState before = barrierFrom(fixed, TrackedState::DepthReadSrv);
    Check(before == TrackedState::DepthReadSrv && fixed == TrackedState::DepthReadSrv,
          "J02-07 guard: a tracked barrier starts from the real state");
}

// -----------------------------------------------------------------------------
// J02-08 - src\Editor\EditorApp.cpp:2152-2162 and 4360-4369
// The SRV heap is a 1 024-entry ring with no free list: the 1 025th texture
// silently overwrites descriptor 0 in the shared shader-visible heap.
// -----------------------------------------------------------------------------
struct SrvRing {
    std::uint32_t cursor = 0;
    std::uint32_t capacity = 1024;
    std::uint32_t Allocate() {                    // EditorApp::AllocateSrv
        const std::uint32_t index = cursor % capacity;
        cursor = (cursor + 1) % capacity;
        return index;
    }
};

void TestSrvRingWraps() {
    SrvRing ring;
    for (std::uint32_t i = 0; i < 1024; ++i)
        (void)ring.Allocate();
    const std::uint32_t overflow = ring.Allocate();   // 1025th texture
    Check(overflow == 0,
          "J02-08 model: the 1025th SRV aliases descriptor 0");
    Check(overflow != 0u,
          "KNOWN DEFECT (J02-08): the SRV allocator must refuse to alias descriptors");

    struct SrvFreeList {                          // the proposed fix
        std::vector<std::uint32_t> free;
        std::uint32_t high = 0;
        bool Allocate(std::uint32_t& out, std::uint32_t capacity) {
            if (!free.empty()) { out = free.back(); free.pop_back(); return true; }
            if (high >= capacity) return false;
            out = high++;
            return true;
        }
    } list;
    std::uint32_t index = 0;
    bool ok = true;
    for (std::uint32_t i = 0; i < 1025; ++i)
        ok = ok && list.Allocate(index, 1024);
    Check(!ok, "J02-08 guard: a free-list allocator refuses the 1025th descriptor");
}

// -----------------------------------------------------------------------------
// J02-09 - src\Editor\EditorApp.cpp:5584-5601 (resolveAsset)
// Packaged assets are written to %TEMP%\AG3DSceneAssets\<stem>\<hash><ext>
// with std::ios::trunc: a predictable path in a directory shared with every
// other process on the machine.
// -----------------------------------------------------------------------------
void TestSceneAssetCachePathIsPredictable() {
    auto cacheName = [](const std::string& assetPath) {
        const std::size_t hash = std::hash<std::string>{}(assetPath);
        return std::to_wstring(hash);
    };
    Check(cacheName("assets/Models/crate.obj") == cacheName("assets/Models/crate.obj"),
          "J02-09 model: the cache name is a pure function of the asset path");
    Check(cacheName("assets/Models/crate.obj") != cacheName("assets/Models/crate.obj"),
          "KNOWN DEFECT (J02-09): the scene asset cache name must be per-run unique");

    auto cacheNameUnpredictable = [](const std::string& assetPath,
                                     std::uint32_t salt) {
        std::size_t hash = std::hash<std::string>{}(assetPath) ^
                           (static_cast<std::size_t>(salt) * 0x9E3779B9u);
        return std::to_wstring(hash);
    };
    Check(cacheNameUnpredictable("a", 1u) != cacheNameUnpredictable("a", 2u),
          "J02-09 guard: salting the name defeats pre-placement");
}
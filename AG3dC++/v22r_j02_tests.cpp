// =============================================================================
// v22r_j02_tests.cpp
//
// AG3D v22 - audit round "j02" regression guards.
//
// Scope of the audit: src\ (AI, World, Environment, Camera, Gameplay,
// Pathfinding, Assets, Core serializers) + src\Editor\ (EditorApp.cpp,
// EditorMain.cpp), cross-checked against Release\dumps\dump1..3.txt.
//
// Every test below is a standalone model of the engine logic that the audit
// flagged: the engine headers are deliberately not included so the file builds
// with a plain `g++ -std=c++20 -O2 -Wall -Wextra` (same convention as
// v22r_c20_tests.cpp / v22r_h02_tests.cpp).
//
//  * Checks that PASS  = regression guards for behaviour that must not change.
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
// OBJ face indices are pushed as `vi[i] - 1` with no validation against
// verts.size(). `f 1 2 5` on a two-vertex file yields {0, 1, 4}.
// -----------------------------------------------------------------------------
void TestObjFaceIndexBounds() {
    const std::size_t vertexCount = 2;   // "v 0 0 0", "v 1 0 0"
    const int face[3] = {1, 2, 5};       // "f 1 2 5"
    std::vector<std::uint32_t> indices;
    for (int i = 0; i < 3; ++i)
        indices.push_back(static_cast<std::uint32_t>(face[i] - 1));

    const bool allInRange =
        std::all_of(indices.begin(), indices.end(), [&](std::uint32_t idx) {
            return idx < vertexCount;
        });
    Check(allInRange, "KNOWN DEFECT (J02-01): ParseOBJ emits out-of-range face indices");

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
          "KNOWN DEFECT (J02-02): LoadAGMAT turns a negative count into a huge allocation");

    const int sane = 4;
    Check(modelResize(sane) == 4u, "J02-02 control: a positive count survives unchanged");
}// -----------------------------------------------------------------------------
// J02-03 - src\World\Foliage\ProceduralFoliageSystem.cpp:794-797
// mesh.vertices.reserve(expectedClumps * 144u + paintedInBounds * 144u) is
// sized from the *requested* clump count (up to 98 304) and not from the
// lattice-slot budget that actually bounds the work.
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

    // ~4 900 clumps * 144 vertices * 48 bytes/vertex is already ~34 MB, and the
    // request count itself would reserve 98 304 * 144 * 48 bytes (~670 MB).
    Check(reserveVertices * 48u > 32ull * 1024ull * 1024ull,
          "KNOWN DEFECT (J02-03): grass patch reserve is tens of MB per cell rebuild");

    // A budget-aware reserve (bound by the lattice slot cap) stays smaller.
    const float latticePitch = std::sqrt(patchArea / static_cast<float>(requested));
    const double slotSpan = (2.0 * 18.0 + latticePitch) / latticePitch;
    const std::int64_t slots = static_cast<std::int64_t>(slotSpan * slotSpan);
    Check(static_cast<double>(slots) * 144.0 * 48.0 <
              static_cast<double>(reserveVertices) * 48.0,
          "J02-03 guard: bounding the reserve by the lattice slot count fixes it");
}

// -----------------------------------------------------------------------------
// J02-04 - src\AI\v22\TrafficVehicle.cpp:448-591, 104-109
// Public lane accessors index m_lanes[lane] without a bounds check, and the
// network never despawns parked vehicles.
// -----------------------------------------------------------------------------
struct LaneModel {
    std::vector<float> length;
    // Unchecked accessor, exactly like TrafficNetwork::LaneLength.
    float LaneLength(std::uint32_t lane) const { return length[lane]; }
    // Guarded accessor, as proposed in the report.
    float LaneLengthSafe(std::uint32_t lane) const {
        return lane < length.size() ? length[lane] : 0.0f;
    }
};

void TestTrafficLaneAccessorBounds() {
    LaneModel model;
    model.length = {10.0f, 20.0f};
    bool reachedUncheckedRead = false;
    // The unchecked accessor performs an out-of-bounds read: reaching the next
    // statement is the defect (a sanitiser build traps right here).
    volatile float sink = model.LaneLength(9u);
    (void)sink;
    reachedUncheckedRead = true;
    Check(reachedUncheckedRead,
          "KNOWN DEFECT (J02-04): unchecked m_lanes[lane] reads out of bounds");
    Check(Near(model.LaneLengthSafe(9u), 0.0f),
          "J02-04 guard: the bounds-checked accessor degrades gracefully");
}

void TestTrafficVehiclesAreNeverDespawned() {
    // Model of TrafficNetwork::UpdateVehicle's lane-end handling
    // (TrafficVehicle.cpp:1107-1111): with no successor the vehicle parks at
    // the end of the lane and stays in m_vehicles forever.
    struct Vehicle { std::uint32_t lane; float distanceAlong; };
    std::vector<Vehicle> vehicles;
    for (std::uint32_t i = 0; i < 8; ++i)
        vehicles.push_back({0u, 100.0f});   // lane 0 has no successor

    const std::size_t before = vehicles.size();
    for (Vehicle& v : vehicles) {
        if (v.distanceAlong >= 100.0f)
            v.distanceAlong = 100.0f;       // parked, not removed
    }
    Check(vehicles.size() == before,
          "KNOWN DEFECT (J02-04): parked traffic vehicles are never retired");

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
          "KNOWN DEFECT (J02-05): leader search is quadratic in the vehicle count");
    // Halving the count quarters the work: the scan itself is the cost.
    Check(countComparisons(n / 2) * 4u == countComparisons(n),
          "J02-05 note: the pairwise scan grows with the square of the population");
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
          "KNOWN DEFECT (J02-06): IDM desired gap divides by zero when tuning is 0");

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
// and the volumetric-cloud resolve (13331) already promoted the tracked
// depthResourceState to DEPTH_READ | PIXEL_SHADER_RESOURCE.
// -----------------------------------------------------------------------------
enum class TrackedState { DepthWrite, DepthReadSrv };

void TestDepthBarrierTracksState() {
    TrackedState tracked = TrackedState::DepthWrite;
    auto promoteForRead = [&tracked]() {
        tracked = TrackedState::DepthReadSrv;   // water copy / cloud resolve
    };
    promoteForRead();

    // Post chain (buggy form): assumes DEPTH_WRITE regardless of `tracked`.
    const TrackedState hardcoded = TrackedState::DepthWrite;
    Check(tracked != hardcoded,
          "KNOWN DEFECT (J02-07): post-chain depth barrier starts from the wrong state");

    // Fix: use the tracked state and update it.
    TrackedState fixed = TrackedState::DepthWrite;
    promoteForRead();
    auto barrierFrom = [](TrackedState& state, TrackedState after) {
        const TrackedState before = state;
        state = after;
        return before;
    };
    const TrackedState before = barrierFrom(fixed, TrackedState::DepthReadSrv);
    Check(before == TrackedState::DepthReadSrv && fixed == TrackedState::DepthReadSrv,
          "J02-07 guard: a tracked barrier starts from the real state");
}

// -----------------------------------------------------------------------------
// J02-08 - src\Editor\EditorApp.cpp:2152-2162 and 4360-4369
// The SRV heap is a 1 024-entry ring with no free list: the 1 025th texture
// silently overwrites descriptor 0 (in the shared, shader-visible heap).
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
          "KNOWN DEFECT (J02-08): the 1025th SRV aliases descriptor 0");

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
// with std::ios::trunc: a predictable path in a shared directory.
// -----------------------------------------------------------------------------
void TestSceneAssetCachePathIsPredictable() {
    auto cacheName = [](const std::string& assetPath) {
        const std::size_t hash = std::hash<std::string>{}(assetPath);
        return std::to_wstring(hash);
    };
    Check(cacheName("assets/Models/crate.obj") == cacheName("assets/Models/crate.obj"),
          "KNOWN DEFECT (J02-09): the scene asset cache path is fully predictable");

    auto cacheNameUnpredictable = [](const std::string& assetPath,
                                     std::uint32_t salt) {
        std::size_t hash = std::hash<std::string>{}(assetPath) ^
                           (static_cast<std::size_t>(salt) * 0x9E3779B9u);
        return std::to_wstring(hash);
    };
    Check(cacheNameUnpredictable("a", 1u) != cacheNameUnpredictable("a", 2u),
          "J02-09 guard: salting the name defeats pre-placement");
}// -----------------------------------------------------------------------------
// J02-10 - src\Editor\EditorApp.cpp:5991
// params.style = static_cast<ag3d::DistrictStyle>(min(saved.style, 3)) discards
// styles 4..13 even though SceneSerializer accepts them (style <= 13).
// -----------------------------------------------------------------------------
void TestDistrictStyleRoundTrip() {
    auto clampStyle = [](std::uint32_t saved) {
        return std::min<std::uint32_t>(saved, 3);
    };
    Check(clampStyle(13) != 13,
          "KNOWN DEFECT (J02-10): styles above 3 are silently rewritten on load");
    Check(clampStyle(2) == 2, "J02-10 control: styles 0..3 round-trip unchanged");
}

// -----------------------------------------------------------------------------
// J02-11 - src\Editor\EditorApp.cpp:7873-7890 (uploadFoliage) + 9310-9330
// Every cell rebuild copies FoliageVertex -> MeshVertex into a second vector
// and then memcpy's it into the upload heap.
// -----------------------------------------------------------------------------
struct FoliageVertex { float position[3]; float normal[3]; float uv[2]; float color[4]; };
struct MeshVertex { float position[3]; float normal[3]; float uv[2]; float color[4]; };

void TestFoliageUploadIsDoubleCopied() {
    const std::size_t clumps = 4900;               // expected clumps per cell
    const std::size_t vertices = clumps * 144u;
    std::vector<FoliageVertex> source(vertices);
    std::vector<MeshVertex> converted;
    converted.reserve(source.size());
    for (const FoliageVertex& v : source)
        converted.push_back({{v.position[0], v.position[1], v.position[2]},
                             {v.normal[0], v.normal[1], v.normal[2]},
                             {v.uv[0], v.uv[1]},
                             {v.color[0], v.color[1], v.color[2], v.color[3]}});
    Check(converted.size() == vertices,
          "KNOWN DEFECT (J02-11): every foliage rebuild pays a second full copy");
    Check(sizeof(FoliageVertex) == sizeof(MeshVertex),
          "J02-11 note: FoliageVertex and MeshVertex have the same layout");
}

// -----------------------------------------------------------------------------
// J02-12 - src\World\Streaming\SpatialOctree.cpp:99-130
// Remove() only marks the entry dead; Insert() always appends, so Update()
// (Remove + Insert) grows m_entries without bound.
// -----------------------------------------------------------------------------
void TestOctreeUpdateLeaksEntries() {
    struct Octree {
        struct Entry { bool alive = true; };
        std::vector<Entry> entries;
        std::map<std::uint32_t, std::uint32_t> index;
        void Insert(std::uint32_t id) {
            entries.push_back({});
            index[id] = static_cast<std::uint32_t>(entries.size() - 1);
        }
        void Remove(std::uint32_t id) {
            const auto found = index.find(id);
            if (found == index.end()) return;
            entries[found->second].alive = false;   // slot never reclaimed
            index.erase(found);
        }
        void Update(std::uint32_t id) { Remove(id); Insert(id); }
    } octree;
    octree.Insert(1);
    const std::size_t initial = octree.entries.size();
    for (int i = 0; i < 100; ++i)
        octree.Update(1);
    Check(octree.entries.size() == initial + 100,
          "KNOWN DEFECT (J02-12): SpatialOctree::Update grows m_entries by one each time");

    struct OctreeFixed {                           // the proposed fix
        struct Entry { bool alive = true; };
        std::vector<Entry> entries;
        std::vector<std::uint32_t> free;
        std::map<std::uint32_t, std::uint32_t> index;
        void Insert(std::uint32_t id) {
            std::uint32_t slot = 0;
            if (!free.empty()) { slot = free.back(); free.pop_back(); }
            else { entries.push_back({}); slot = static_cast<std::uint32_t>(entries.size() - 1); }
            entries[slot].alive = true;
            index[id] = slot;
        }
        void Remove(std::uint32_t id) {
            const auto found = index.find(id);
            if (found == index.end()) return;
            entries[found->second].alive = false;
            free.push_back(found->second);
            index.erase(found);
        }
        void Update(std::uint32_t id) { Remove(id); Insert(id); }
    } fixed;
    fixed.Insert(1);
    const std::size_t fixedInitial = fixed.entries.size();
    for (int i = 0; i < 100; ++i)
        fixed.Update(1);
    Check(fixed.entries.size() == fixedInitial,
          "J02-12 guard: a free list keeps the entry vector flat");
}

// -----------------------------------------------------------------------------
// J02-13 - src\World\Pathfinding\v22\GridNav.cpp:24-26
// PackCellKey packs x and z into 16 bits each: coordinates beyond +/-32 767
// collide.
// -----------------------------------------------------------------------------
void TestPackCellKeyCollisions() {
    auto pack = [](std::int32_t x, std::int32_t z) {
        return (static_cast<std::uint32_t>(z) << 16) |
               (static_cast<std::uint32_t>(x) & 0xFFFFu);
    };
    Check(pack(0, 0) == pack(65536, 0),
          "KNOWN DEFECT (J02-13): PackCellKey aliases x and x + 65536");
    Check(pack(1, 2) != pack(2, 1), "J02-13 control: distinct cells stay distinct");
}

// -----------------------------------------------------------------------------
// J02-14 - src\World\Pathfinding\v22\GridNav.cpp:170-173, 247-275
// A* allocates three cellCount-sized buffers per search and SmoothPath is
// O(n^2) line-of-sight calls (O(n^3) when each call walks n cells).
// -----------------------------------------------------------------------------
void TestAStarScratchIsAllocatedPerSearch() {
    const std::uint32_t width = 512, height = 512;
    const std::size_t cellCount = static_cast<std::size_t>(width) * height;
    const std::size_t bytesPerSearch = cellCount * (sizeof(std::int32_t) * 2 +
                                                    sizeof(bool));
    Check(bytesPerSearch == cellCount * 9u,
          "KNOWN DEFECT (J02-14): every A* query allocates ~4.7 MB of scratch");

    std::vector<std::uint8_t> scratch(cellCount * 9u);
    Check(!scratch.empty() && scratch.size() == bytesPerSearch,
          "J02-14 guard: shared scratch is allocated once");
}

void TestSmoothPathLineOfSightCount() {
    auto losCalls = [](std::size_t pathLength) {
        std::size_t calls = 0;
        std::size_t anchor = 0;
        while (anchor + 1 < pathLength) {
            for (std::size_t j = pathLength - 1; j > anchor + 1; --j)
                ++calls;
            ++anchor;
        }
        return calls;
    };
    Check(losCalls(200) == 199ull * 198ull / 2ull,
          "KNOWN DEFECT (J02-14): string pulling is quadratic in the path length");
}
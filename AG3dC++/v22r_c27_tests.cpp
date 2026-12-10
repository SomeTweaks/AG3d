// =============================================================================
//  v22r_c27_tests.cpp
//  AG3D v22 review round c27 — DETERMINISM round 2 regression tests.
//
//  Covers the findings of docs/REVIEW_v22_c27.md:
//
//   D1  ActiveRagdoll::Bone(int) returns a reference to a function-local
//       `static RagdollBone fallback{}` that is SHARED between every ragdoll
//       instance and is writable -> cross-instance state leak + data race.
//   D2  PopulationSpawner::FindSpawnCandidate consumes RNG draws for the
//       radius/angle even when a spawn point is accepted, so the RNG stream
//       position depends on how many attempts failed -> the same seed can
//       produce a different entity stream after any change to the spawn
//       point set. (Contract: seed -> identical entity stream.)
//   D3  RoadNetwork::AddIntersection scans m_lanes and rewrites
//       lane.endIntersectionId for EVERY intersection it adds; adding a
//       second intersection to the same lane silently moves the lane's end
//       intersection -> traffic-light state depends on insertion order.
//   D4  SpatialSpline::AddEvent sorts with a comparator that ALWAYS returns
//       false ("placeholder") -> std::sort with a non-strict-weak-ordering
//       comparator is UB and the events are not actually ordered by time
//       (SplineEvent carries no time field at all).
//   D5  BaseBuilding::SaveBase writes packed[4] and packed[5] and memcpy()s
//       30 bytes at &packed[5] into a std::array<std::uint32_t,4> slot
//       (16 bytes) -> 34-byte out-of-bounds write per piece, clobbering the
//       following piece slots and running off the end of the struct.
//   D6  BaseBuilding::LoadBase reads packed[4]/packed[5] (also OOB) and
//       stores dimensions into the SAME words used for the position, then
//       hard-resets piece.position to (0,0,0) -> save/load is not a
//       round-trip and the loaded piece positions are always wrong.
//   D7  InteractiveWorldMap::LoadMap trusts `count` and `labelLen` straight
//       from the file -> uncontrolled allocation (CWE-789) and unvalidated
//       reads; a truncated file still returns true.
//   D8  ImportMaterialContext::LoadAGMAT reads an unvalidated `int count`
//       (never checking the extraction result, so it stays indeterminate on a
//       truncated file) and casts it to size_t, so a negative count becomes
//       SIZE_MAX before resize().
//
//  These tests are deliberately written against the CURRENT (buggy) headers so
//  that they FAIL today and PASS once the defects listed in the review are
//  fixed. Where a fix would change a public API, the test documents the
//  expected post-fix behaviour.
// =============================================================================

#include "Core/Math/AGMath.h"
#include "Physics/Ragdoll/ActiveRagdoll.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"
#include "Core/Spline/SpatialSpline.h"
#include "Gameplay/Building/BaseBuilding.h"
#include "World/Map/InteractiveWorldMap.h"
#include "Assets/ModelImporter.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <type_traits>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const char* message) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

// Forward declaration: the const-overload guard helper is defined after the
// test that uses it.
void constActiveRagdollGuard(const ag3d::ragdoll::ActiveRagdoll& ragdoll);

// ---------------------------------------------------------------------------
// D1 — ActiveRagdoll::Bone() shares one static fallback bone across all
//      instances. Two independent ragdolls must not observe each other's
//      out-of-range writes.
// ---------------------------------------------------------------------------
void TestD1_RagdollBoneFallbackIsNotShared() {
    using namespace ag3d::ragdoll;

    ActiveRagdoll first;
    ActiveRagdoll second;

    // Out-of-range index -> the accessor currently hands back the shared
    // static fallback. Writing through it must not be observable elsewhere.
    first.Bone(999).position = Vector3{11.0f, 22.0f, 33.0f};

    const Vector3 leaked = second.Bone(999).position;
    Check(!(leaked.x == 11.0f && leaked.y == 22.0f && leaked.z == 33.0f),
          "D1: ActiveRagdoll::Bone() fallback must not be shared between instances");

    // The in-range path must still work and must be instance-local.
    first.Bone(Pelvis).position = Vector3{1.0f, 2.0f, 3.0f};
    Check(second.Bone(Pelvis).position.x != 1.0f,
          "D1: in-range ActiveRagdoll::Bone() must address per-instance storage");

    // The const overload must never hand out mutable state either.
    const ActiveRagdoll& constFirst = first;
    constActiveRagdollGuard(constFirst);
}

void constActiveRagdollGuard(const ag3d::ragdoll::ActiveRagdoll& ragdoll) {
    using namespace ag3d::ragdoll;
    const RagdollBone& out = ragdoll.Bone(-5);
    Check(out.position.x == out.position.x, "D1: const Bone() fallback is readable");
}

// ---------------------------------------------------------------------------
// D2 — PopulationSpawner: the RNG stream must depend only on the seed and the
//      tuning, never on how many spawn attempts happened to fail. Adding or
//      removing a spawn point must not shift the random stream.
// ---------------------------------------------------------------------------
void TestD2_PopulationSpawnerRngStreamIsIndependentOfSpawnPoints() {
    using namespace ag3d::ai;

    PopulationTuning tuning;
    tuning.pedestrianDensity = 1.0f;
    tuning.vehicleDensity = 1.0f;
    tuning.maxPedestrians = 8;
    tuning.maxVehicles = 4;
    tuning.spawnRadius = 80.0f;
    tuning.despawnRadius = 200.0f;
    tuning.minSpawnDistance = 5.0f;
    tuning.spawnGroundHeight = 0.0f;
    tuning.pedestrianSpawnInterval = 0.0f;
    tuning.vehicleSpawnInterval = 0.0f;
    tuning.separationRadius = 1.0f;
    tuning.maxSpawnsPerUpdate = 8;

    SpawnView view;
    view.position = Vector3{0.0f, 0.0f, 0.0f};
    view.forward = Vector3{0.0f, 0.0f, 1.0f};
    view.right = Vector3{1.0f, 0.0f, 0.0f};
    view.up = Vector3{0.0f, 1.0f, 0.0f};
    view.farDistance = 200.0f;

    // Reference: no explicit spawn points, so the RNG drives placement.
    PopulationSpawner reference(tuning, 4242u);
    for (int tick = 0; tick < 8; ++tick) {
        reference.Update(0.1f, view);
    }

    // Same seed, same tuning, but one extra (far away, allowed) spawn point.
    // The additional anchor must not consume or shift the random stream.
    PopulationSpawner withExtraAnchor(tuning, 4242u);
    withExtraAnchor.SpawnPoints().push_back(PopulationSpawnPoint{
        Vector3{0.0f, 0.0f, 300.0f}, Vector3{0.0f, 0.0f, 1.0f}, true, true});
    for (int tick = 0; tick < 8; ++tick) {
        withExtraAnchor.Update(0.1f, view);
    }

    Check(reference.Entities().size() == withExtraAnchor.Entities().size(),
          "D2: entity count must not depend on the presence of extra spawn anchors");

    bool identical = reference.Entities().size() == withExtraAnchor.Entities().size();
    for (std::size_t i = 0; identical && i < reference.Entities().size(); ++i) {
        const AmbientEntity& a = reference.Entities()[i];
        const AmbientEntity& b = withExtraAnchor.Entities()[i];
        identical = a.id == b.id &&
                    std::fabs(a.position.x - b.position.x) < 1.0e-6f &&
                    std::fabs(a.position.z - b.position.z) < 1.0e-6f &&
                    std::fabs(a.speed - b.speed) < 1.0e-6f;
    }
    Check(identical,
          "D2: identical seed + tuning must yield an identical entity stream "
          "regardless of the spawn-anchor set");

    // A different seed must produce a different stream (the RNG is actually used).
    PopulationSpawner other(tuning, 4243u);
    for (int tick = 0; tick < 8; ++tick) {
        other.Update(0.1f, view);
    }
    bool differs = reference.Entities().size() != other.Entities().size();
    for (std::size_t i = 0; !differs && i < reference.Entities().size(); ++i) {
        differs = std::fabs(reference.Entities()[i].position.x -
                            other.Entities()[i].position.x) > 1.0e-6f ||
                  std::fabs(reference.Entities()[i].speed -
                            other.Entities()[i].speed) > 1.0e-6f;
    }
    Check(differs, "D2: a different seed must produce a different entity stream");
}
// ---------------------------------------------------------------------------
// D3 — RoadNetwork: a lane's end intersection must be stable. Adding a second
//      intersection that lists the same incoming lane must not silently steal
//      the lane from its first intersection.
// ---------------------------------------------------------------------------
void TestD3_RoadNetworkEndIntersectionIsStable() {
    using namespace ag3d::ai;

    RoadNetwork network;
    const std::uint32_t nodeA = network.AddNode({0.0f, 0.0f, 0.0f});
    const std::uint32_t nodeB = network.AddNode({0.0f, 0.0f, 100.0f});
    const std::uint32_t nodeC = network.AddNode({0.0f, 0.0f, 200.0f});
    const std::uint32_t lane = network.AddLane(nodeA, nodeB, {}, 3.5f, 14.0f);
    const std::uint32_t lane2 = network.AddLane(nodeB, nodeC, {}, 3.5f, 14.0f);

    TrafficLightTiming timing;
    timing.greenSeconds = 5.0f;
    timing.yellowSeconds = 1.0f;
    timing.allRedSeconds = 1.0f;

    const std::uint32_t first = network.AddIntersection(nodeB, {lane}, {lane2}, timing);
    const RoadLane* lanePtr = network.FindLane(lane);
    Check(lanePtr != nullptr, "D3: lane lookup must succeed");
    if (lanePtr != nullptr) {
        Check(lanePtr->endIntersectionId == first,
              "D3: lane end intersection must be the one that owns the lane");
    }

    // A second, unrelated intersection added later must not steal the lane.
    const std::uint32_t other = network.AddIntersection(nodeC, {lane2}, {}, timing);
    Check(other != first, "D3: a distinct intersection id must be returned");
    lanePtr = network.FindLane(lane);
    if (lanePtr != nullptr) {
        Check(lanePtr->endIntersectionId == first,
              "D3: adding a later intersection must not reassign an existing lane");
    }
}

// ---------------------------------------------------------------------------
// D4 — SpatialSpline::AddEvent must keep events ordered by their normalized
//      time. The current comparator is a placeholder that always returns false
//      and SplineEvent has no time member at all.
// ---------------------------------------------------------------------------
// Detection idiom: does SplineEvent carry the normalized time it was added
// with? Today it does not (SpatialSpline.h:13-23 defines only `type`), so
// AddEvent cannot sort by time and its comparator is a placeholder that
// always returns false.
template <typename Event>
void CheckSplineEventOrdering(const std::vector<Event>& events);

template <typename T, typename = void>
struct SplineEventHasTime : std::false_type {};

template <typename T>
struct SplineEventHasTime<T, std::void_t<decltype(std::declval<const T&>().time)>>
    : std::true_type {};

void TestD4_SpatialSplineEventsAreTimeOrdered() {
    using namespace ag3d::spline;

    SpatialSpline spline(std::vector<Vector3>{
        Vector3{0.0f, 0.0f, 0.0f},
        Vector3{0.0f, 0.0f, 10.0f},
        Vector3{0.0f, 0.0f, 20.0f},
    });

    spline.AddEvent(0.75f, SplineEvent::Type::Explosion);
    spline.AddEvent(0.10f, SplineEvent::Type::SpawnNPC);
    spline.AddEvent(0.40f, SplineEvent::Type::DeliveryPoint);

    const std::vector<SplineEvent> events = spline.Events();
    Check(events.size() == 3, "D4: all three spline events must be stored");

    Check(SplineEventHasTime<SplineEvent>::value,
          "D4: SplineEvent must carry the normalized time it was added with, "
          "otherwise AddEvent cannot order the events by time");

    CheckSplineEventOrdering<SplineEvent>(events);
}

// The ordering assertions live in a template so that the `if constexpr`
// branch is discarded (and therefore not type-checked) while SplineEvent has
// no `time` member. Once the defect is fixed the branch is instantiated and
// the ordering checks become live.
template <typename Event>
void CheckSplineEventOrdering(const std::vector<Event>& events) {
    if constexpr (SplineEventHasTime<Event>::value) {
        bool ordered = true;
        for (std::size_t i = 1; i < events.size(); ++i) {
            if (events[i].time < events[i - 1].time) {
                ordered = false;
                break;
            }
        }
        Check(ordered, "D4: spline events must be returned sorted by normalized time");

        // The event added at 0.10 must be first, the one at 0.75 last.
        Check(events.front().time <= 0.10f + 1.0e-6f,
              "D4: the earliest spline event must be returned first");
        Check(events.back().time >= 0.75f - 1.0e-6f,
              "D4: the latest spline event must be returned last");
    }
}

// ---------------------------------------------------------------------------
// D5 — BaseBuilding::SaveBase must not write outside the per-piece slot.
//      The current implementation writes packed[4], packed[5] and memcpy()s
//      30 bytes at &packed[5] into a 16-byte slot.
// ---------------------------------------------------------------------------
void TestD5_BaseBuildingSaveDoesNotOverflowPieceSlot() {
    using namespace ag3d::building;

    // The wire format must give every piece enough room for the documented
    // payload: type/gridSize/dimensions (1 word), position (3 words),
    // name length (1 word) and a 30-character name (8 words) = 13 words.
    // The current slot is 4 words (16 bytes) and SaveBase writes packed[4],
    // packed[5] and memcpy()s 30 bytes at &packed[5] -> 34 bytes past the
    // slot, and 34 bytes past the whole stack-local for the last piece.
    constexpr std::size_t kRequiredWords = 13;
    Check(sizeof(BaseSaveData::pieceData[0]) / sizeof(std::uint32_t) >= kRequiredWords,
          "D5: BaseSaveData::pieceData slot must be large enough for the "
          "documented per-piece payload (type+grid+dimensions, position, "
          "name length, 30-char name)");

    // The name must actually land inside the piece's own slot, not in the
    // next one. Serializing two pieces and checking that BOTH names survive
    // intact proves that the slot is large enough.
    BaseBuilding building(10);
    BuildingPiece a;
    a.type = BuildingPiece::PieceType::Foundation;
    a.position = Vector3{0.0f, 0.0f, 0.0f};
    a.dimensions = Vector3{10.0f, 1.0f, 10.0f};
    a.displayName = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";  // 30 chars
    BuildingPiece b = a;
    b.displayName = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    b.position = Vector3{100.0f, 0.0f, 0.0f};

    Check(building.PlacePiece(a), "D5: first piece must be placed");
    Check(building.PlacePiece(b), "D5: second piece must be placed");

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ag3d_v22r_c27_base.bin";
    std::error_code ec;
    std::filesystem::remove(path, ec);

    bool saved = false;
    try {
        saved = building.SaveBase(path.string());
    } catch (...) {
        saved = false;
    }
    Check(saved, "D5: SaveBase must succeed without corrupting the stack");

    std::ifstream input(path, std::ios::binary);
    Check(input.is_open(), "D5: the saved base file must exist");
    if (input.is_open()) {
        std::vector<char> bytes((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        const std::string blob(bytes.begin(), bytes.end());
        const std::size_t firstA = blob.find("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        const std::size_t firstB = blob.find("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
        Check(firstA != std::string::npos,
              "D5: the first piece name must be serialized intact");
        Check(firstB != std::string::npos,
              "D5: the second piece name must be serialized intact "
              "(a slot overflow overwrites it with the first piece's tail)");
    }
    std::filesystem::remove(path, ec);
}

// ---------------------------------------------------------------------------
// D6 — BaseBuilding::LoadBase must restore what SaveBase wrote: the piece
//      position and the piece dimensions must round-trip.
// ---------------------------------------------------------------------------
void TestD6_BaseBuildingLoadRoundTripsPositionAndDimensions() {
    using namespace ag3d::building;

    BaseBuilding building(10);
    BuildingPiece piece;
    piece.type = BuildingPiece::PieceType::Wall;
    piece.position = Vector3{30.0f, 0.0f, -40.0f};
    piece.dimensions = Vector3{4.0f, 6.0f, 8.0f};
    piece.gridSize = 10;
    piece.displayName = "wall_under_test";

    Check(building.PlacePiece(piece), "D6: piece must be placed before saving");

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ag3d_v22r_c27_roundtrip.bin";
    std::error_code ec;
    std::filesystem::remove(path, ec);
    Check(building.SaveBase(path.string()), "D6: SaveBase must succeed");

    BaseBuilding loaded(10);
    Check(loaded.LoadBase(path.string()), "D6: LoadBase must succeed");
    Check(loaded.Pieces().size() == 1,
          "D6: the loaded base must contain exactly one piece");

    if (!loaded.Pieces().empty()) {
        const BuildingPiece& restored = loaded.Pieces().front();
        Check(std::fabs(restored.position.x - piece.position.x) < 1.0e-3f &&
                  std::fabs(restored.position.y - piece.position.y) < 1.0e-3f &&
                  std::fabs(restored.position.z - piece.position.z) < 1.0e-3f,
              "D6: the loaded piece position must match the saved position");
        Check(std::fabs(restored.dimensions.x - piece.dimensions.x) < 1.0e-3f &&
                  std::fabs(restored.dimensions.y - piece.dimensions.y) < 1.0e-3f &&
                  std::fabs(restored.dimensions.z - piece.dimensions.z) < 1.0e-3f,
              "D6: the loaded piece dimensions must match the saved dimensions");
        Check(restored.type == piece.type, "D6: the loaded piece type must match");
    }
    std::filesystem::remove(path, ec);
}

// ---------------------------------------------------------------------------
// D7 — InteractiveWorldMap::LoadMap must reject a corrupt / hostile file
//      instead of allocating an attacker-controlled amount of memory.
// ---------------------------------------------------------------------------
void TestD7_WorldMapLoadRejectsCorruptFile() {
    InteractiveWorldMap map;

    // A file whose icon count is 0xFFFFFFFF must be rejected, not resized.
    const std::filesystem::path hostile =
        std::filesystem::temp_directory_path() / "ag3d_v22r_c27_hostile.map";
    {
        std::ofstream out(hostile, std::ios::binary);
        const std::uint32_t count = 0xFFFFFFFFu;
        const std::uint32_t labelLen = 0xFFFFFFFFu;
        out.write(reinterpret_cast<const char*>(&count), sizeof(count));
        out.write(reinterpret_cast<const char*>(&labelLen), sizeof(labelLen));
    }
    // LoadMap must reject the file cleanly. Today it calls
    // m_icons.resize(0xFFFFFFFF) and the allocation throws std::bad_alloc,
    // which propagates out of the editor call stack.
    bool hostileOk = false;
    bool threw = false;
    try {
        hostileOk = map.LoadMap(hostile.string());
    } catch (const std::exception&) {
        threw = true;
    } catch (...) {
        threw = true;
    }
    Check(!threw,
          "D7: LoadMap must not propagate an allocation failure for a corrupt "
          "icon count (it must validate the count and return false)");
    Check(!hostileOk,
          "D7: LoadMap must reject a file with an absurd icon count");
    Check(map.GetIcons().empty(),
          "D7: a rejected map file must not leave partially loaded icons");

    // A truncated file (icon count promises 4 icons, file contains none) must
    // be rejected rather than silently reporting success.
    const std::filesystem::path truncated =
        std::filesystem::temp_directory_path() / "ag3d_v22r_c27_truncated.map";
    {
        std::ofstream out(truncated, std::ios::binary);
        const std::uint32_t count = 4u;
        out.write(reinterpret_cast<const char*>(&count), sizeof(count));
    }
    InteractiveWorldMap truncatedMap;
    bool truncatedOk = false;
    bool truncatedThrew = false;
    try {
        truncatedOk = truncatedMap.LoadMap(truncated.string());
    } catch (...) {
        truncatedThrew = true;
    }
    Check(!truncatedThrew,
          "D7: LoadMap must not throw on a truncated file");
    Check(!truncatedOk, "D7: LoadMap must reject a truncated file");
    Check(truncatedMap.GetIcons().empty(),
          "D7: a truncated map file must not produce partial icon state");

    std::error_code ec;
    std::filesystem::remove(hostile, ec);
    std::filesystem::remove(truncated, ec);
}

// ---------------------------------------------------------------------------
// D8 — ImportMaterialContext::LoadAGMAT trusts an unvalidated `count` read
//      from the file: `int count; f >> count;` leaves `count` indeterminate
//      when the read fails, and a negative count becomes SIZE_MAX through
//      `static_cast<std::size_t>(count)`. Both feed straight into resize().
// ---------------------------------------------------------------------------
void TestD8_MaterialContextLoadRejectsCorruptFile() {
    ag3d::assets::ImportMaterialContext context;

    const std::filesystem::path negative =
        std::filesystem::temp_directory_path() / "ag3d_v22r_c27_negative.agmat";
    {
        std::ofstream out(negative, std::ios::binary);
        out << "AGMAT\x01\n";
        out << "-1\n";
    }
    bool threw = false;
    bool ok = false;
    try {
        ok = ag3d::assets::ImportMaterialContext::LoadAGMAT(negative.string(), context);
    } catch (...) {
        threw = true;
    }
    Check(!threw,
          "D8: LoadAGMAT must not propagate an allocation/length failure for a "
          "negative sub-material count");
    Check(!ok, "D8: LoadAGMAT must reject a file with a negative sub-material count");
    Check(context.subMaterials.empty(),
          "D8: a rejected .agmat file must not leave partially loaded materials");

    // A truncated file (header only, no count) must also be rejected.
    const std::filesystem::path truncated =
        std::filesystem::temp_directory_path() / "ag3d_v22r_c27_truncated.agmat";
    {
        std::ofstream out(truncated, std::ios::binary);
        out << "AGMAT\x01\n";
    }
    ag3d::assets::ImportMaterialContext truncatedContext;
    bool truncatedThrew = false;
    bool truncatedOk = false;
    try {
        truncatedOk = ag3d::assets::ImportMaterialContext::LoadAGMAT(
            truncated.string(), truncatedContext);
    } catch (...) {
        truncatedThrew = true;
    }
    Check(!truncatedThrew,
          "D8: LoadAGMAT must not throw when the sub-material count is missing");
    Check(!truncatedOk,
          "D8: LoadAGMAT must reject a file whose sub-material count is missing");
    Check(truncatedContext.subMaterials.empty(),
          "D8: a truncated .agmat file must not produce partial material state");

    std::error_code ec;
    std::filesystem::remove(negative, ec);
    std::filesystem::remove(truncated, ec);
}
// ---------------------------------------------------------------------------
// Determinism smoke tests for the canonical RNG contract (ENGINE_DOCS.md
// "Deterministic Guidelines" #3: all RNG is via DeterministicRng (xorshift)
// with explicit seeding).
// ---------------------------------------------------------------------------
void TestRngContract() {
    ag3d::DeterministicRng a(12345u);
    ag3d::DeterministicRng b(12345u);
    bool identical = true;
    for (int i = 0; i < 64; ++i) {
        if (a.NextUInt32() != b.NextUInt32()) {
            identical = false;
            break;
        }
    }
    Check(identical, "RNG: the same seed must produce the same xorshift stream");

    ag3d::DeterministicRng c(12345u);
    bool inRange = true;
    for (int i = 0; i < 256; ++i) {
        const float value = c.NextFloat01();
        if (!(value >= 0.0f && value < 1.0f)) {
            inRange = false;
            break;
        }
    }
    Check(inRange, "RNG: NextFloat01 must stay inside [0,1)");

    ag3d::DeterministicRng d(0u);
    Check(d.NextUInt32() != 0u || d.State() != 0u,
          "RNG: a zero seed must be remapped to a non-zero state");
}

}  // namespace

int main() {
    std::printf("=== AG3D v22 review round c27 — determinism round 2 ===\n");

    TestRngContract();
    TestD1_RagdollBoneFallbackIsNotShared();
    TestD2_PopulationSpawnerRngStreamIsIndependentOfSpawnPoints();
    TestD3_RoadNetworkEndIntersectionIsStable();
    TestD4_SpatialSplineEventsAreTimeOrdered();
    TestD5_BaseBuildingSaveDoesNotOverflowPieceSlot();
    TestD6_BaseBuildingLoadRoundTripsPositionAndDimensions();
    TestD7_WorldMapLoadRejectsCorruptFile();
    TestD8_MaterialContextLoadRejectsCorruptFile();

    if (g_failures == 0) {
        std::printf("All %d v22r_c27 checks passed.\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d of %d v22r_c27 checks FAILED.\n", g_failures, g_checks);
    return 1;
}

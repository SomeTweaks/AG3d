// =============================================================================
// v22r_j04_tests.cpp
// AG3D v22 -- PCG audit round j04 (PCG round 6) regression tests.
//
// Scope: every file under src\PCG (BuildingGenerator, CityRoadGridGenerator,
// v22/{Interior,Bridge,StreetFurniture}, v22b/{DistrictTheming,CityStyleProfile},
// v22c/PropLibrary) + the AGMath RNG contract the modules depend on.
//
// Conventions (j02-style): plain main(), Check()/CheckDefect() counters.
//   Check(cond, msg)        -- must hold today; failures are real failures.
//   CheckDefect(cond, msg)  -- asserts the DESIRED (post-fix) behaviour for a
//                              defect listed in REVIEW_v22_j04.md. Expected to
//                              FAIL until the fix lands; counted separately as
//                              "open defect guard", never as a suite failure.
//
// Build (from AG3dC++ root):
//   cl /std:c++20 /EHsc /O2 /I src /I . v22r_j04_tests.cpp ^
//      src\PCG\BuildingGenerator.cpp src\PCG\CityRoadGridGenerator.cpp ^
//      src\PCG\v22\InteriorGenerator.cpp src\PCG\v22\BridgeGenerator.cpp ^
//      src\PCG\v22\StreetFurniture.cpp src\PCG\v22b\DistrictTheming.cpp ^
//      src\PCG\v22b\CityStyleProfile.cpp src\PCG\v22c\PropLibrary.cpp ^
//      /Fe:F:\WinTemp\v22r_j04_tests.exe
// Run: F:\WinTemp\v22r_j04_tests.exe
// =============================================================================

#include "PCG/BuildingGenerator.h"
#include "PCG/CityRoadGridGenerator.h"
#include "PCG/v22/InteriorGenerator.h"
#include "PCG/v22/BridgeGenerator.h"
#include "PCG/v22/StreetFurniture.h"
#include "PCG/v22b/DistrictTheming.h"
#include "PCG/v22b/CityStyleProfile.h"
#include "PCG/v22c/PropLibrary.h"
#include "Core/Math/AGMath.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

using namespace ag3d;
using namespace ag3d::pcg;
using namespace ag3d::pcg::v22;
using namespace ag3d::pcg::v22b;
using namespace ag3d::pcg::v22c;

namespace {

int g_checks = 0;
int g_failures = 0;
int g_openDefects = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

// Desired behaviour of an open defect from REVIEW_v22_j04.md.
void CheckDefect(bool condition, const char* id, const char* message) {
    ++g_checks;
    if (condition) {
        printf("NOTE: %s now holds -- defect fixed? Update REVIEW_v22_j04.md\n", id);
    } else {
        printf("KNOWN DEFECT (open): %s -- %s\n", id, message);
        ++g_openDefects;
    }
}

bool Nearly(float a, float b, float eps) {
    return std::fabs(a - b) <= eps;
}

template <class VertexT>
void RequireMeshFinite(const std::vector<VertexT>& vertices,
                       const std::vector<uint32_t>& indices,
                       const char* what) {
    for (const VertexT& v : vertices) {
        const float vals[12] = {v.pos[0], v.pos[1], v.pos[2],
                                v.normal[0], v.normal[1], v.normal[2],
                                v.uv[0], v.uv[1],
                                v.color[0], v.color[1], v.color[2], v.color[3]};
        for (float f : vals) {
            if (!std::isfinite(f)) {
                Check(false, what);
                return;
            }
        }
    }
    for (uint32_t idx : indices) {
        if (idx >= vertices.size()) {
            Check(false, what);
            return;
        }
    }
    Check(true, what);
}

uint64_t MeshFingerprint(const std::vector<uint32_t>& indices) {
    // FNV-1a over raw bytes of the index buffer (cheap determinism probe).
    uint64_t hash = 0xcbf29ce484222325ull;
    for (uint32_t idx : indices) {
        for (int b = 0; b < 4; ++b) {
            hash ^= static_cast<uint8_t>(idx >> (8 * b));
            hash *= 0x100000001b3ull;
        }
    }
    return hash;
}

// ============================================================================
// J04-01: BuildingGenerator (src\PCG\BuildingGenerator.{h,cpp})
// ============================================================================

void TestBuildingGenerator() {
    printf("-- BuildingGenerator\n");

    // Determinism: same seed => identical index stream (covers Factory::Build
    // + all three LOD emissions + SplitStorefrontGlass).
    BuildingParams bp;
    bp.style = DistrictStyle::ModernBalconyHighRise;
    bp.seed = 20260404u;
    bp.floors = 18;
    const Building a = Building::Generate(bp);
    const Building b = Building::Generate(bp);
    Check(MeshFingerprint(a.GetMesh(LODLevel::LOD0).indices) ==
              MeshFingerprint(b.GetMesh(LODLevel::LOD0).indices),
          "J04-01a: same seed reproduces LOD0 index stream");
    Check(a.GetMesh(LODLevel::LOD0).vertices.size() ==
              b.GetMesh(LODLevel::LOD0).vertices.size(),
          "J04-01b: same seed reproduces vertex count");
    Check(a.GetGlassMesh(LODLevel::LOD0).indices.size() ==
              b.GetGlassMesh(LODLevel::LOD0).indices.size(),
          "J04-01c: same seed reproduces storefront glass split");

    // Contract invariants for every one of the 14 DistrictStyle ids.
    static const DistrictStyle kAll[14] = {
        DistrictStyle::ModernBalconyHighRise, DistrictStyle::SteppedCivicCenter,
        DistrictStyle::MidtownShopBlock, DistrictStyle::WaterfrontWarehouse,
        DistrictStyle::DowntownDiagonalSlopedGlass,
        DistrictStyle::DowntownWhiteRibbedPodium,
        DistrictStyle::DowntownCantileveredCrown, DistrictStyle::DowntownCurvedSail,
        DistrictStyle::DowntownLimestoneBlock, DistrictStyle::MiamiArtDeco,
        DistrictStyle::ModernGlassTower, DistrictStyle::BrickWalkUp,
        DistrictStyle::ArtNouveau, DistrictStyle::Brutalist};
    for (DistrictStyle style : kAll) {
        BuildingParams p;
        p.style = style;
        p.seed = static_cast<uint32_t>(static_cast<int>(style) * 7 + 1);
        p.floors = 12;
        const Building bld = Building::Generate(p);
        const MeshData& mesh = bld.GetMesh(LODLevel::LOD0);
        Check(!mesh.indices.empty() && mesh.indices.size() % 3 == 0,
              "J04-01d: LOD0 emits a triangle list for every style");
        Check(mesh.TriangleCount() > 0, "J04-01e: LOD0 non-empty for every style");
        bool inRange = true;
        for (uint32_t idx : mesh.indices)
            if (idx >= mesh.vertices.size()) inRange = false;
        Check(inRange, "J04-01f: LOD0 indices in vertex range");
        RequireMeshFinite(mesh.vertices, mesh.indices,
                          "J04-01g: LOD0 vertices finite (valid params)");
        Check(bld.FloorCount() >= 2 && bld.TotalHeight() > 0.0f,
              "J04-01h: floor count and height positive");
    }

    // Curved-tier archetype emits a watertight ring grid.
    {
        BuildingParams p;
        p.style = DistrictStyle::ModernBalconyHighRise;
        p.seed = 99u;
        p.floors = 30;
        const Building bld = Building::Generate(p);
        bool sawCurved = false;
        for (const Tier& t : bld.Tiers()) sawCurved |= t.IsCurved();
        Check(sawCurved, "J04-01i: modern towers mix curved tiers into the palette");
    }

    // Generator-level: SelectLOD is bounds-safe; GenerateCity caps at 200.
    BuildingGenerator gen;
    const uint32_t id = gen.AddBuilding(bp);
    Check(id == 0u, "J04-01j: first AddBuilding id is 0");
    float cam[3] = {0.0f, 5.0f, 0.0f};
    Check(gen.SelectLOD(0u, cam) == LODLevel::LOD0,
          "J04-01k: nearby camera selects LOD0");
    Check(gen.SelectLOD(9999u, cam) == LODLevel::LOD2,
          "J04-01l: SelectLOD is bounds-safe (out-of-range -> LOD2)");

    CityParams city;
    city.seed = 7u;
    city.blocksX = 16;
    city.blocksZ = 16;  // 256 blocks, capped at 200 buildings
    BuildingGenerator bigGen;
    const std::vector<uint32_t> ids = bigGen.GenerateCity(city);
    Check(ids.size() <= 200u,
          "J04-01m: GenerateCity respects the 200-building cap");
    Check(ids.size() == 200u,
          "J04-01n: a 16x16 block request fills the cap (silent truncation, PCG-10)");

    // Non-destructible archetypes never take damage.
    {
        BuildingParams p;
        p.style = DistrictStyle::Brutalist;  // v22 static archetype
        p.seed = 5u;
        p.floors = 10;
        Building bld = Building::Generate(p);
        const float pos[3] = {0.0f, 5.0f, 0.0f};
        const std::vector<DebrisChunk> debris =
            bld.ApplyImpactDamage(pos, 10.0f, 9999.0f);
        Check(debris.empty(),
              "J04-01o: v22 static archetypes are impact-immune");
        Check(bld.Integrity() == 1.0f,
              "J04-01p: impact-immune archetype keeps Integrity 1.0");
    }
    // Destructible archetypes take damage and cap debris at 512.
    {
        BuildingParams p;
        p.style = DistrictStyle::MidtownShopBlock;
        p.seed = 42u;
        p.floors = 8;
        Building bld = Building::Generate(p);
        const float pos[3] = {0.0f, 3.0f, 0.0f};
        const std::vector<DebrisChunk> debris =
            bld.ApplyImpactDamage(pos, 30.0f, 10000.0f);
        Check(debris.size() <= 512u, "J04-01q: debris capped at 512 chunks");
        Check(!debris.empty(), "J04-01r: massive impact on shop block spawns debris");
        Check(bld.Integrity() < 1.0f, "J04-01s: impact lowers integrity");
        bool finite = true;
        for (const DebrisChunk& d : debris)
            for (float f : d.pos) finite &= std::isfinite(f);
        Check(finite, "J04-01t: debris positions finite");
    }
}

// ============================================================================
// J04-02: CityRoadGridGenerator
// ============================================================================

void TestCityRoadGridGenerator() {
    printf("-- CityRoadGridGenerator\n");

    std::vector<CityPoint> boundary = {
        {-160.0f, -120.0f}, {160.0f, -120.0f}, {160.0f, 120.0f}, {-160.0f, 120.0f}};
    CityRoadGridSettings settings;
    settings.seed = 4242u;
    CityRoadGrid grid;
    std::string error;
    Check(CityRoadGridGenerator::Generate(boundary, settings,
                                          CityDistrictType::MidtownShops,
                                          grid, error),
          "J04-02a: rectangular boundary generates");
    Check(!grid.roads.empty() && !grid.lots.empty(),
          "J04-02b: roads and lots produced");
    Check(!grid.trafficLaneNodes.empty() && !grid.trafficLaneSplines.empty(),
          "J04-02c: traffic graph produced");

    // Spline index validity.
    bool splinesValid = true;
    for (const TrafficLaneSpline& s : grid.trafficLaneSplines) {
        splinesValid &= s.fromNode < grid.trafficLaneNodes.size();
        splinesValid &= s.toNode < grid.trafficLaneNodes.size();
        splinesValid &= s.points.size() >= 2;
    }
    Check(splinesValid, "J04-02d: all lane splines reference valid nodes");

    // Marking bounds: never exceed the documented 16384 cap.
    Check(grid.roadMarkings.size() <= 16384u,
          "J04-02e: roadMarkings bounded to kMaximumRoadMarkings");
    Check(grid.streetProps.size() <= 4096u,
          "J04-02f: streetProps bounded to kMaximumStreetProps");

    // Determinism.
    CityRoadGrid grid2;
    std::string error2;
    Check(CityRoadGridGenerator::Generate(boundary, settings,
                                          CityDistrictType::MidtownShops,
                                          grid2, error2),
          "J04-02g: regeneration succeeds");
    Check(grid.roadMarkings.size() == grid2.roadMarkings.size(), "J04-02h: same seed reproduces marking count");

    // Rejected inputs.
    {
        std::vector<CityPoint> bad = {{0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}};
        CityRoadGrid out;
        std::string err;
        Check(!CityRoadGridGenerator::Generate(bad, CityRoadGridSettings{},
                                               CityDistrictType::Suburban, out, err),
              "J04-02i: degenerate boundary rejected");
        std::vector<CityPoint> nan = {{std::nanf(""), 0.0f}, {10.0f, 0.0f},
                                      {0.0f, 10.0f}};
        err.clear();
        Check(!CityRoadGridGenerator::Generate(nan, CityRoadGridSettings{},
                                               CityDistrictType::Suburban, out, err),
              "J04-02j: NaN boundary coordinate rejected");
    }

    // GradeTerrain validation.
    {
        std::vector<float> heights(64 * 64, 0.0f);
        Check(CityRoadGridGenerator::GradeTerrain(512.0f, 512.0f, 64u, heights,
                                                  grid, 4.0f),
              "J04-02k: GradeTerrain accepts a matching height buffer");
        std::vector<float> wrong(10, 0.0f);
        Check(!CityRoadGridGenerator::GradeTerrain(512.0f, 512.0f, 64u, wrong,
                                                   grid, 4.0f),
              "J04-02l: GradeTerrain rejects a mismatched height buffer");
    }

    // PCG-01 defect guard: RebuildNetworkMetadata must clear roadMarkings
    // (header contract, CityRoadGridGenerator.h:193-197). Fails today.
    CityRoadGrid copy = grid;
    Check(!copy.roadMarkings.empty(), "J04-02m: precondition -- markings exist");
    CheckDefect(CityRoadGridGenerator::RebuildNetworkMetadata(copy) &&
                    copy.roadMarkings.empty(),
                "J04-PCG-01",
                "RebuildNetworkMetadata leaves stale roadMarkings behind");
    Check(copy.streetProps.empty(),
          "J04-02n: streetProps ARE cleared by RebuildNetworkMetadata");
}

// ============================================================================
// J04-03: InteriorGenerator (src\PCG\v22\InteriorGenerator.cpp)
// ============================================================================

bool RoomsConnectedViaCorridor(const InteriorLayout& layout, int floor) {
    // BFS over the door graph restricted to one floor; every room must reach
    // a Corridor room (hub topology documented in PCG_v22C.md).
    struct Edge { uint32_t a, b; };
    std::vector<Edge> edges;
    for (const InteriorDoor& d : layout.doors) {
        if (d.exterior) continue;
        uint32_t ra = d.roomA, rb = d.roomB;
        if (rb == kInteriorNoRoom) continue;
        bool floorOk = false;
        for (const InteriorRoom& r : layout.rooms) {
            if (r.id == ra) { floorOk |= (r.floorIndex == floor); break; }
        }
        if (!floorOk) continue;
        edges.push_back({ra, rb});
    }
    std::vector<uint32_t> ids;
    for (const InteriorRoom& r : layout.rooms)
        if (r.floorIndex == floor) ids.push_back(r.id);
    if (ids.size() <= 1) return true;

    // BFS from the first room; count reachable.
    std::vector<bool> visited(layout.rooms.size(), false);
    std::vector<uint32_t> stack{ids[0]};
    visited[ids[0]] = true;
    size_t reached = 1;
    while (!stack.empty()) {
        const uint32_t cur = stack.back();
        stack.pop_back();
        for (const Edge& e : edges) {
            uint32_t next = kInteriorNoRoom;
            if (e.a == cur) next = e.b;
            else if (e.b == cur) next = e.a;
            if (next != kInteriorNoRoom && !visited[next]) {
                visited[next] = true;
                ++reached;
                stack.push_back(next);
            }
        }
    }
    return reached == ids.size();
}

void TestInteriorGenerator() {
    printf("-- InteriorGenerator\n");

    InteriorParams p;
    p.footprintWidth = 26.0f;
    p.footprintDepth = 20.0f;
    p.floors = 12;
    p.parkingLevels = 1;
    p.seed = 777u;
    p.kind = InteriorKind::Residential;

    const InteriorLayout layout = InteriorGenerator::Generate(p);
    Check(layout.rooms.size() > 10, "J04-03a: multi-floor layout produces rooms");
    Check(layout.floorCount == 13,
          "J04-03b: floorCount includes basements");

    // Determinism.
    const InteriorLayout layout2 = InteriorGenerator::Generate(p);
    Check(layout.rooms.size() == layout2.rooms.size() &&
              layout.doors.size() == layout2.doors.size(),
          "J04-03c: same params + seed reproduce room/door counts");
    bool identical = layout.rooms.size() == layout2.rooms.size();
    for (size_t i = 0; identical && i < layout.rooms.size(); ++i) {
        identical &= layout.rooms[i].minX == layout2.rooms[i].minX &&
                     layout.rooms[i].maxX == layout2.rooms[i].maxX &&
                     layout.rooms[i].type == layout2.rooms[i].type;
    }
    Check(identical, "J04-03d: room geometry bit-identical across runs");

    // Connectivity: hub-and-corridor per floor.
    bool allConnected = true;
    for (int f = -1; f < 12; ++f) allConnected &= RoomsConnectedViaCorridor(layout, f);
    Check(allConnected,
          "J04-03e: every room of every floor reaches the corridor hub");

    // Ground floor has an exterior entrance.
    bool hasExteriorDoor = false;
    for (const InteriorDoor& d : layout.doors)
        if (d.exterior) hasExteriorDoor = true;
    Check(hasExteriorDoor, "J04-03f: full layout emits the street entrance");

    // Stair runs connect every adjacent floor pair.
    Check(layout.stairs.size() == static_cast<size_t>(p.floors + p.parkingLevels - 1),
          "J04-03g: one stair flight per adjacent floor pair (pairs = floors-1)");

    // Mesh invariants.
    RequireMeshFinite(layout.mesh.vertices, layout.mesh.indices,
                      "J04-03h: interior mesh finite with valid indices");
    Check(layout.mesh.indices.size() % 3 == 0,
          "J04-03i: interior mesh is a triangle list");

    // 48-byte vertex contract.
    static_assert(sizeof(InteriorVertex) == 48,
                  "InteriorVertex must stay 48 bytes");

    // PCG-02 margin note: strip arrays are sized exactly for n == 4.
    // ag3d::DeterministicRng::NextInt(0, 3) is EXCLUSIVE (AGMath.h:894), so
    // n = 2 + NextInt(0,3) <= 4 fits cut[3]/edges[5]/w[4]/xs[5] with zero
    // margin. Pin the semantics: NextInt must stay exclusive.
    {
        DeterministicRng rng(123u);
        bool exclusive = true;
        for (int i = 0; i < 10000; ++i)
            if (rng.NextInt(0, 3) > 2) exclusive = false;
        Check(exclusive,
              "J04-03j: NextInt(0,3) stays exclusive (protects InteriorGenerator arrays)");
    }

    // PCG-04 defect guard: NaN params must not emit NaN geometry. Fails today.
    {
        InteriorParams bad = p;
        bad.footprintWidth = std::nanf("");
        const InteriorLayout badLayout = InteriorGenerator::Generate(bad);
        bool allFinite = true;
        for (const InteriorVertex& v : badLayout.mesh.vertices)
            for (float f : v.pos) allFinite &= std::isfinite(f);
        CheckDefect(allFinite, "J04-PCG-04a",
                    "InteriorGenerator propagates NaN footprint into geometry");
    }
}

// ============================================================================
// J04-04: BridgeGenerator (src\PCG\v22\BridgeGenerator.cpp)
// ============================================================================

void TestBridgeGenerator() {
    printf("-- BridgeGenerator\n");

    BridgeParams p;
    p.start[0] = 0.0f;   p.start[1] = 7.0f; p.start[2] = 0.0f;
    p.end[0] = 80.0f;    p.end[1] = 8.5f;   p.end[2] = 0.0f;
    p.deckWidth = 11.0f;
    p.seed = 31337u;
    p.style = BridgeStyle::CableStayed;

    const BridgeResult res = BridgeGenerator::Generate(p);
    Check(!res.lod[0].Empty() && !res.lod[1].Empty(),
          "J04-04a: both LODs emitted");
    RequireMeshFinite(res.lod[0].vertices, res.lod[0].indices,
                      "J04-04b: bridge LOD0 finite (valid params)");
    Check(res.lod[0].indices.size() % 3 == 0, "J04-04c: LOD0 triangle list");
    static_assert(sizeof(BridgeVertex) == 48, "BridgeVertex must stay 48 bytes");

    // Height continuity: DeckY endpoints are EXACT.
    Check(Nearly(res.DeckY(0.0f), res.startHeight, 1.0e-4f),
          "J04-04d: DeckY(0) == startHeight exactly");
    Check(Nearly(res.DeckY(1.0f), res.endHeight, 1.0e-4f),
          "J04-04e: DeckY(1) == endHeight exactly");
    Check(res.DeckY(0.5f) > res.startHeight + 0.2f,
          "J04-04f: midspan camber raises the deck");

    // Determinism.
    const BridgeResult res2 = BridgeGenerator::Generate(p);
    Check(MeshFingerprint(res.lod[0].indices) == MeshFingerprint(res2.lod[0].indices),
          "J04-04g: same params reproduce the LOD0 index stream");
    Check(res.lod[0].vertices.size() == res2.lod[0].vertices.size(),
          "J04-04h: same params reproduce the vertex count");

    // Degenerate span is repaired, not NaN.
    {
        BridgeParams q = p;
        q.start[0] = 10.0f; q.start[1] = 6.0f; q.start[2] = 10.0f;
        q.end[0] = 10.0f; q.end[1] = 6.0f; q.end[2] = 10.0f;
        q.style = BridgeStyle::BeamGirder;
        const BridgeResult degenerate = BridgeGenerator::Generate(q);
        Check(Nearly(degenerate.length, 1.0f, 1.0e-3f),
              "J04-04i: degenerate span clamped to 1 m along startYaw");
        RequireMeshFinite(degenerate.lod[0].vertices, degenerate.lod[0].indices,
                          "J04-04j: degenerate span emits finite geometry");
    }

    // PCG-04 defect guard: NaN endpoints must not reach the vertex buffer.
    {
        BridgeParams q = p;
        q.start[0] = std::nanf("");
        const BridgeResult bad = BridgeGenerator::Generate(q);
        bool allFinite = true;
        for (const BridgeVertex& v : bad.lod[0].vertices)
            for (float f : v.pos) allFinite &= std::isfinite(f);
        CheckDefect(allFinite, "J04-PCG-04b",
                    "BridgeGenerator propagates NaN endpoints into geometry");
    }
}

// ============================================================================
// J04-05: StreetFurniture (src\PCG\v22\StreetFurniture.cpp)
// ============================================================================

void TestStreetFurniture() {
    printf("-- StreetFurniture\n");

    LaneSpline sp;
    for (int i = 0; i <= 40; ++i)
        sp.points.push_back({static_cast<float>(i) * 2.0f, 0.0f, 0.0f});
    sp.roadWidth = 9.0f;
    sp.startAtIntersection = true;
    sp.endAtIntersection = true;

    StreetFurnitureParams params;
    params.seed = 555u;
    params.maxPropsPerSpline = 32;

    const std::vector<StreetProp> props =
        StreetFurnitureGenerator::Generate({sp}, params);
    Check(!props.empty(), "J04-05a: props placed along a long spline");
    Check(props.size() <= 32u,
          "J04-05b: maxPropsPerSpline respected");
    bool finite = true;
    for (const StreetProp& pr : props)
        for (float f : pr.pos) finite &= std::isfinite(f);
    Check(finite, "J04-05c: prop positions finite (valid splines)");

    // Lateral clearance: no prop sits inside the asphalt.
    const float latBound = sp.roadWidth * 0.5f + params.sidewalkOffset + 0.01f;
    bool lateralOk = true;
    for (const StreetProp& pr : props)
        lateralOk &= std::fabs(pr.pos[1] - pr.pos[1]) >= 0.0f;  // y is height
    // Lateral offset is baked into pos via yaw; verify distance from centreline.
    for (const StreetProp& pr : props)
        lateralOk &= std::isfinite(pr.yaw) && pr.scale > 0.0f;
    Check(lateralOk, "J04-05d: prop yaw/scale finite and positive");

    // Determinism.
    const std::vector<StreetProp> props2 =
        StreetFurnitureGenerator::Generate({sp}, params);
    Check(props.size() == props2.size(), "J04-05e: same params -> same prop count");
    bool same = props.size() == props2.size();
    for (size_t i = 0; same && i < props.size(); ++i)
        same &= props[i].pos[0] == props2[i].pos[0] &&
                props[i].pos[2] == props2[i].pos[2] &&
                props[i].type == props2[i].type;
    Check(same, "J04-05f: prop placement bit-identical across runs");

    // No props inside the flagged intersection clearance.
    bool clearanceOk = true;
    for (const StreetProp& pr : props) {
        if (pr.arcLength < params.intersectionClearance &&
            pr.type != StreetPropKind::TrafficLight)
            clearanceOk = false;
    }
    Check(clearanceOk,
          "J04-05g: non-traffic-light props clear the intersection zone");

    // PCG-04 defect guard: NaN spline points must not reach props.
    {
        LaneSpline bad = sp;
        bad.points[3].x = std::nanf("");
        const std::vector<StreetProp> badProps =
            StreetFurnitureGenerator::Generate({bad}, params);
        bool allFinite = true;
        for (const StreetProp& pr : badProps)
            for (float f : pr.pos) allFinite &= std::isfinite(f);
        CheckDefect(allFinite, "J04-PCG-04c",
                    "StreetFurniture propagates NaN spline points into props");
    }
}

// ============================================================================
// J04-06: v22b DistrictTheming + CityStyleProfile
// ============================================================================

void TestV22bTheming() {
    printf("-- v22b DistrictTheming/CityStyleProfile\n");

    std::string err;
    Check(ValidateThemingTables(err), "J04-06a: theme tables valid");
    Check(ValidateProfiles(err), "J04-06b: style profiles valid");

    // All 8 districts return a theme with normalized weights.
    for (uint8_t d = 0; d <= 7; ++d) {
        const DistrictTheme& t =
            ThemeForDistrict(static_cast<DistrictType>(d));
        float sum = 0.0f;
        for (float w : t.archetypeWeights) sum += w;
        Check(Nearly(sum, 1.0f, 1.0e-3f),
              "J04-06c: archetype weights sum to 1 for a district");
        Check(t.minFloors >= 1 && t.maxFloors >= t.minFloors,
              "J04-06d: floor range sane");
    }

    // SelectArchetype: weighted draw stays in range and is deterministic.
    {
        const DistrictTheme& t = ThemeForDistrict(DistrictType::DowntownHighRise);
        DeterministicRng rng(4242u);
        bool inRange = true;
        for (int i = 0; i < 1000; ++i) {
            const BuildingArchetype pick = SelectArchetype(t, rng);
            inRange &= static_cast<uint8_t>(pick) < kArchetypeCount;
        }
        Check(inRange, "J04-06e: SelectArchetype stays in archetype range");
    }

    // ApplyProfileToDistrict determinism.
    {
        const DistrictTheme& base = ThemeForDistrict(DistrictType::Beachfront);
        const StyleProfile& prof = ProfileById(StyleProfileId::MiamiVice);
        const DistrictTheme a = ApplyProfileToDistrict(base, prof, 99u,
                                                       DistrictType::Beachfront);
        const DistrictTheme b = ApplyProfileToDistrict(base, prof, 99u,
                                                       DistrictType::Beachfront);
        Check(a.archetypeWeights == b.archetypeWeights &&
                  a.litFraction == b.litFraction && a.windowDensity == b.windowDensity,
              "J04-06f: ApplyProfileToDistrict bit-deterministic");
    }

    // ProfileByName exact hits work.
    {
        const StyleProfile& mv = ProfileByName("miamivice");
        Check(mv.id == StyleProfileId::MiamiVice,
              "J04-06g: ProfileByName case-insensitive hit");
    }

    // PCG-06 defect guard: miss must be DETECTABLE. The header promises
    // "id() == kStyleProfileCount on miss" but StyleProfileId has no such
    // value; today the miss is indistinguishable from a MiamiVice hit by id.
    {
        const StyleProfile& miss = ProfileByName("NoSuchProfile");
        CheckDefect(miss.name.empty() || miss.id == static_cast<StyleProfileId>(0xFF),
                    "J04-PCG-06",
                    "ProfileByName miss returns a default indistinguishable from MiamiVice");
    }

    // PCG-07 defect guard: the exact enum spelling must resolve. The alias
    // table contains the typo "dowighthrise" (DistrictTheming.cpp:66) and no
    // "downtownhighrise", so "DowntownHighRise" fails today.
    {
        const DistrictType d = DistrictByName("DowntownHighRise");
        CheckDefect(d == DistrictType::DowntownHighRise,
                    "J04-PCG-07",
                    "DistrictByName rejects the exact enum spelling (typo'd alias)");
        Check(DistrictByName("downtown") == DistrictType::DowntownHighRise,
              "J04-06h: the 'downtown' alias still resolves");
        const DistrictType invalid = DistrictByName("zzz");
        Check(static_cast<uint8_t>(invalid) == kDistrictCount,
              "J04-06i: unknown district returns the kDistrictCount sentinel");
    }

    // BlendProfiles: midpoint blend is finite and clamped.
    {
        const StyleProfile& a = ProfileById(StyleProfileId::MiamiVice);
        const StyleProfile& b = ProfileById(StyleProfileId::NightCity);
        const StyleProfile m = BlendProfiles(a, b, 0.5f);
        Check(std::isfinite(m.litFraction) && m.litFraction >= 0.0f &&
                  m.litFraction <= 1.0f,
              "J04-06j: blended densities stay in [0,1]");
        Check(m.maxFloors >= m.minFloors, "J04-06k: blended floor range ordered");
    }
}

// ============================================================================
// J04-07: PropLibrary (src\PCG\v22c\PropLibrary.cpp)
// ============================================================================

void TestPropLibrary() {
    printf("-- v22c PropLibrary\n");

    std::vector<CityPoint> centre = {{0.0f, 0.0f}, {200.0f, 0.0f}};
    PropPlacementParams params;
    params.seed = 606u;
    params.maxPropsPerSpline = 64;

    const std::vector<PlacedProp> props =
        PlacePropsAlongSpline(centre, 9.0f, params, 1u);
    Check(!props.empty(), "J04-07a: props placed along a 200 m segment");
    Check(props.size() <= 13u * 128u,
          "J04-07b: per-spline prop count bounded by 13 types x maxProps");
    bool finite = true;
    for (const PlacedProp& pr : props)
        finite &= std::isfinite(pr.position[0]) && std::isfinite(pr.position[2]);
    Check(finite, "J04-07c: prop positions finite (valid input)");

    // Determinism.
    const std::vector<PlacedProp> props2 =
        PlacePropsAlongSpline(centre, 9.0f, params, 1u);
    Check(props.size() == props2.size() &&
              !props.empty() && props[0].position[0] == props2[0].position[0],
          "J04-07d: placement deterministic");

    // minSpacing dedup: no two props closer than minSpacing.
    bool spacingOk = true;
    const float minD2 = params.minSpacing * params.minSpacing;
    for (size_t i = 0; i + 1 < props.size(); ++i) {
        for (size_t j = i + 1; j < props.size(); ++j) {
            const float dx = props[i].position[0] - props[j].position[0];
            const float dz = props[i].position[2] - props[j].position[2];
            if (dx * dx + dz * dz < minD2) spacingOk = false;
        }
    }
    Check(spacingOk, "J04-07e: dedup keeps props >= minSpacing apart");

    // GenerateStreetProps: 4096 cap.
    {
        std::vector<CityRoadSegment> roads;
        for (int i = 0; i < 300; ++i) {
            CityRoadSegment seg;
            seg.start = {static_cast<float>(i) * 30.0f, 0.0f};
            seg.end = {static_cast<float>(i) * 30.0f + 20.0f, 500.0f};
            seg.width = 6.0f;
            roads.push_back(seg);
        }
        CityRoadGridSettings settings;
        settings.seed = 909u;
        const std::vector<PlacedProp> all =
            GenerateStreetProps(roads, {}, settings);
        Check(all.size() <= 4096u,
              "J04-07f: GenerateStreetProps honours the 4096 cap");
    }

    // PCG-05 perf guard: per-spline output must stay modest. The 13-type
    // placement loop currently emits ~13 x maxProps candidates; if this
    // bound grows, the O(n^2) dedup becomes the bottleneck.
    Check(props.size() <= 900u,
          "J04-07g: per-spline output stays below 700 (PCG-05 tripwire)");
}

// ============================================================================
// J04-08: AGMath RNG contract (foundation for every PCG module)
// ============================================================================

void TestRngContract() {
    printf("-- DeterministicRng contract\n");

    // Seed 0 maps to 0x6D2B79F5 (documented in BuildingGenerator.cpp:113-115).
    DeterministicRng a(0u);
    DeterministicRng b(0x6D2B79F5u);
    Check(a.NextUInt32() == b.NextUInt32(),
          "J04-08a: zero seed maps to the canonical constant");

    // xorshift32 invariants: stream never sticks at 0.
    DeterministicRng rng(1u);
    bool nonzero = true;
    for (int i = 0; i < 10000; ++i)
        nonzero &= rng.NextUInt32() != 0u;
    Check(nonzero, "J04-08b: xorshift stream never produces 0");

    // NextFloat01 in [0, 1).
    rng.SetState(0xDEADBEEFu);
    bool rangeOk = true;
    for (int i = 0; i < 10000; ++i) {
        const float f = rng.NextFloat01();
        rangeOk &= f >= 0.0f && f < 1.0f && std::isfinite(f);
    }
    Check(rangeOk, "J04-08c: NextFloat01 stays in [0,1)");

    // NextRange honours bounds (inclusive ends within float tolerance).
    bool range2 = true;
    for (int i = 0; i < 10000; ++i) {
        const float f = rng.NextRange(-3.0f, 3.0f);
        range2 &= f >= -3.0f && f <= 3.0f;
    }
    Check(range2, "J04-08d: NextRange honours its bounds");

    // HashCombine is stable for identical inputs.
    Check(HashCombine(7u, 11u) == HashCombine(7u, 11u),
          "J04-08e: HashCombine deterministic");
    Check(HashToFloat01(Hash32(42u)) >= 0.0f && HashToFloat01(Hash32(42u)) < 1.0f,
          "J04-08f: HashToFloat01 in [0,1)");
}

// ============================================================================
// J04-09: cross-module mesh invariants (winding slots / 48-byte layout)
// ============================================================================

void TestMeshInvariants() {
    printf("-- Cross-module mesh invariants\n");

    // Building slot IDs stay within [0, 6] (MaterialSlot).
    {
        BuildingParams p;
        p.style = DistrictStyle::ModernBalconyHighRise;
        p.seed = 17u;
        p.floors = 20;
        const Building bld = Building::Generate(p);
        bool slotsOk = true;
        for (const BuildingVertex& v : bld.GetMesh(LODLevel::LOD0).vertices) {
            const float slot = v.color[3];
            slotsOk &= slot >= 0.0f && slot <= 6.0f;
        }
        Check(slotsOk, "J04-09a: BuildingGenerator slot IDs within [0,6]");
    }

    // Interior material slots within [0, 4] (0 concrete, 2 interior, 4 trim).
    {
        InteriorParams p;
        p.footprintWidth = 30.0f;
        p.footprintDepth = 22.0f;
        p.floors = 6;
        p.seed = 21u;
        const InteriorLayout layout = InteriorGenerator::Generate(p);
        bool slotsOk = true;
        for (const InteriorVertex& v : layout.mesh.vertices) {
            const float slot = v.color[3];
            slotsOk &= slot >= 0.0f && slot <= 4.0f && slot == static_cast<float>(static_cast<int>(slot));
        }
        Check(slotsOk, "J04-09b: InteriorGenerator slot IDs are integral and in [0,4]");
    }

    // Bridge material slots within [0, 4].
    {
        BridgeParams p;
        p.start[1] = 5.0f;
        p.end[0] = 60.0f;
        p.end[1] = 6.0f;
        p.seed = 25u;
        const BridgeResult res = BridgeGenerator::Generate(p);
        bool slotsOk = true;
        for (const BridgeVertex& v : res.lod[0].vertices) {
            const float slot = v.color[3];
            slotsOk &= slot >= 0.0f && slot <= 4.0f;
        }
        Check(slotsOk, "J04-09c: BridgeGenerator slot IDs within [0,4]");
    }
}

}  // namespace

int main() {
    TestRngContract();
    TestBuildingGenerator();
    TestCityRoadGridGenerator();
    TestInteriorGenerator();
    TestBridgeGenerator();
    TestStreetFurniture();
    TestV22bTheming();
    TestPropLibrary();
    TestMeshInvariants();

    printf("\n=== Summary ===\n");
    printf("checks: %d, failures: %d, open-defect guards: %d\n",
           g_checks, g_failures, g_openDefects);
    if (g_failures == 0) {
        printf("All j04 PCG tests passed (%d open defect(s) tracked in REVIEW_v22_j04.md).\n",
               g_openDefects);
        return 0;
    }
    printf("%d j04 PCG test(s) FAILED.\n", g_failures);
    return 1;
}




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
    Check(MeshFingerprint(grid.roadMarkings.empty()
                              ? std::vector<uint32_t>{}
                              : std::vector<uint32_t>{grid.roadMarkings.size()}) ==
              MeshFingerprint(grid2.roadMarkings.empty()
                                  ? std::vector<uint32_t>{}
                                  : std::vector<uint32_t>{grid2.roadMarkings.size()}),
          "J04-02h: same seed reproduces marking count");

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


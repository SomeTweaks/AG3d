// =============================================================================
//  v22r_c04_tests.cpp - PCG round-4 (c04) regression suite
//
//  Scope: src\PCG (all subdirs) - BuildingGenerator, CityRoadGridGenerator,
//  PCG\v22 (Interior/Bridge/StreetFurniture), PCG\v22b (DistrictTheming /
//  CityStyleProfile), PCG\v22c (PropLibrary).
//
//  Contracts under test (v22 release contract):
//    * Y-up, left-handed, clockwise front-face winding
//    * 48-byte BuildingVertex / BridgeVertex / InteriorVertex
//    * monotonic tier taper (each upper tier inside the tier below)
//    * bit-determinism (same seed => identical output)
//    * degenerate inputs must not produce NaN/Inf geometry or crash
//
//  Findings verified in this round (see docs\REVIEW_v22_c04.md):
//    C04-01  AddIntersectionDetail emits every intersection-detail marking
//            at the grid origin instead of at its intersection  (REGRESSION of
//            REVIEW_v22_b04.md B04-CR1 - still present)
//    C04-02  Lane dividers land on the road centreline           (REGRESSION of
//            REVIEW_v22_b19.md R2-CR1 - still present)
//    C04-03  Traffic lights and turn arrows use the WRONG axis width,
//            so they are embedded in the carriageway             (NEW)
//    C04-04  PropLibrary: props with s < arc[1] are extrapolated off
//            the polyline (first-segment binary search)         (REGRESSION of
//            REVIEW_v22_b19.md R2-PL2 - still present)
//    C04-05  PropLibrary: maxLateralOffset is not honoured       (NEW)
//    C04-06  PropLibrary: SideForType ignores the spline index   (NEW)
//    C04-07  ApplyProfileToDistrict discards the base theme's
//            densities and overwrites them with the profile's   (NEW)
//    C04-08  DistrictByName() cannot round-trip DistrictName()   (NEW)
//    C04-09  RebuildNetworkMetadata wipes streetProps and never
//            regenerates them                                   (REGRESSION of
//            REVIEW_v22_b04.md B04-CR3 - still present)
//
//  "KnownIssue" records a defect that is still present in the tree without
//  failing the run; flip the corresponding KnownIssue(...) to Require(...) once
//  the fix lands so the regression guard goes live.
//
//  Standalone build:
//    cl /nologo /std:c++20 /EHsc /O2 /W3 /I AG3dC++\src /I AG3dC++ ^
//      AG3dC++\v22r_c04_tests.cpp ^
//      AG3dC++\src\PCG\BuildingGenerator.cpp ^
//      AG3dC++\src\PCG\CityRoadGridGenerator.cpp ^
//      AG3dC++\src\PCG\v22\InteriorGenerator.cpp ^
//      AG3dC++\src\PCG\v22\BridgeGenerator.cpp ^
//      AG3dC++\src\PCG\v22\StreetFurniture.cpp ^
//      AG3dC++\src\PCG\v22b\DistrictTheming.cpp ^
//      AG3dC++\src\PCG\v22b\CityStyleProfile.cpp ^
//      AG3dC++\src\PCG\v22c\PropLibrary.cpp /Fe:v22r_c04_tests.exe
// =============================================================================
#include "PCG/BuildingGenerator.h"
#include "PCG/CityRoadGridGenerator.h"
#include "PCG/v22/BridgeGenerator.h"
#include "PCG/v22/InteriorGenerator.h"
#include "PCG/v22/StreetFurniture.h"
#include "PCG/v22b/CityStyleProfile.h"
#include "PCG/v22b/DistrictTheming.h"
#include "PCG/v22c/PropLibrary.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_known = 0;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

// Records a defect confirmed present in the current tree. Flip to Require()
// once the fix lands so the regression guard activates.
void KnownIssue(bool defectStillPresent, const char* message) {
    if (defectStillPresent) {
        std::cerr << "KNOWN-BUG CONFIRMED: " << message << '\n';
        ++g_known;
    }
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
using ag3d::pcg::CityDistrictType;
using ag3d::pcg::CityPoint;
using ag3d::pcg::CityRoadGrid;
using ag3d::pcg::CityRoadGridGenerator;
using ag3d::pcg::CityRoadGridSettings;
using ag3d::pcg::CityRoadMarkingType;
using ag3d::pcg::CityStreetPropType;

[[nodiscard]] bool AllFinite(const float* v, int n) {
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(v[i])) return false;
    }
    return true;
}

// Front-facing check shared with v22pcg_tests.cpp: the triangle must appear
// clockwise when viewed from the side its stored normal points to.
template <class Vertex>
bool FrontFacingCW(const Vertex& a, const Vertex& b, const Vertex& c) {
    const ag3d::Vector3 na{a.normal[0], a.normal[1], a.normal[2]};
    const ag3d::Vector3 nb{b.normal[0], b.normal[1], b.normal[2]};
    const ag3d::Vector3 nc{c.normal[0], c.normal[1], c.normal[2]};
    const ag3d::Vector3 sum = na + nb + nc;
    if (ag3d::LengthSquared(sum) < 0.25f) return true;
    const ag3d::Vector3 n = sum * (1.0f / std::sqrt(ag3d::LengthSquared(sum)));
    const ag3d::Vector3 pa{a.pos[0], a.pos[1], a.pos[2]};
    const ag3d::Vector3 pb{b.pos[0], b.pos[1], b.pos[2]};
    const ag3d::Vector3 pc{c.pos[0], c.pos[1], c.pos[2]};
    const ag3d::Vector3 centre = (pa + pb + pc) * (1.0f / 3.0f);
    const ag3d::Vector3 eye = centre + n * 100.0f;
    const ag3d::Vector3 forward = ag3d::Normalize(centre - eye, {0.0f, 0.0f, 1.0f});
    ag3d::Vector3 up{0.0f, 1.0f, 0.0f};
    if (std::fabs(ag3d::Dot(up, forward)) > 0.9f) up = ag3d::Vector3{1.0f, 0.0f, 0.0f};
    const ag3d::Vector3 right = ag3d::Normalize(ag3d::Cross(up, forward), {1.0f, 0.0f, 0.0f});
    const ag3d::Vector3 viewUp = ag3d::Cross(forward, right);
    auto ndc = [&](const ag3d::Vector3& p, float& x, float& y) {
        const ag3d::Vector3 rel = p - eye;
        const float z = ag3d::Dot(rel, forward);
        x = ag3d::Dot(rel, right) / z;
        y = ag3d::Dot(rel, viewUp) / z;
    };
    float ax, ay, bx, by, cx, cy;
    ndc(pa, ax, ay);
    ndc(pb, bx, by);
    ndc(pc, cx, cy);
    const float area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
    return area < -1.0e-7f;
}

template <class Mesh>
void ValidateMesh(const Mesh& mesh, int& badWinding, int& badFinite, int& badIndex) {
    Require(mesh.indices.size() % 3 == 0, "mesh index count is a multiple of 3");
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        for (int k = 0; k < 3; ++k) {
            if (mesh.indices[i + k] >= mesh.vertices.size()) ++badIndex;
        }
        if (mesh.indices[i] >= mesh.vertices.size() ||
            mesh.indices[i + 1] >= mesh.vertices.size() ||
            mesh.indices[i + 2] >= mesh.vertices.size()) {
            continue;
        }
        if (!FrontFacingCW(mesh.vertices[mesh.indices[i]],
                           mesh.vertices[mesh.indices[i + 1]],
                           mesh.vertices[mesh.indices[i + 2]])) {
            ++badWinding;
        }
    }
    for (const auto& v : mesh.vertices) {
        if (!AllFinite(v.pos, 3) || !AllFinite(v.normal, 3) || !AllFinite(v.uv, 2) ||
            !AllFinite(v.color, 4)) {
            ++badFinite;
        }
    }
}

// A square city centred on the world origin.
std::vector<CityPoint> SquareBoundary(float half) {
    return {{-half, -half}, {half, -half}, {half, half}, {-half, half}};
}

const ag3d::DistrictStyle kAllStyles[] = {
    ag3d::DistrictStyle::ModernBalconyHighRise,
    ag3d::DistrictStyle::SteppedCivicCenter,
    ag3d::DistrictStyle::MidtownShopBlock,
    ag3d::DistrictStyle::WaterfrontWarehouse,
    ag3d::DistrictStyle::DowntownDiagonalSlopedGlass,
    ag3d::DistrictStyle::DowntownWhiteRibbedPodium,
    ag3d::DistrictStyle::DowntownCantileveredCrown,
    ag3d::DistrictStyle::DowntownCurvedSail,
    ag3d::DistrictStyle::DowntownLimestoneBlock,
    ag3d::DistrictStyle::MiamiArtDeco,
    ag3d::DistrictStyle::ModernGlassTower,
    ag3d::DistrictStyle::BrickWalkUp,
    ag3d::DistrictStyle::ArtNouveau,
    ag3d::DistrictStyle::Brutalist};

// ---------------------------------------------------------------------------
// 1. Contract: 48-byte vertex layout
// ---------------------------------------------------------------------------
void TestVertexLayout() {
    Require(sizeof(ag3d::BuildingVertex) == 48,
            "BuildingVertex is exactly 48 bytes (Y-up/LH/CW contract)");
    Require(sizeof(ag3d::BridgeVertex) == 48,
            "BridgeVertex is exactly 48 bytes (Y-up/LH/CW contract)");
    Require(sizeof(ag3d::pcg::v22::InteriorVertex) == 48,
            "InteriorVertex is exactly 48 bytes (Y-up/LH/CW contract)");
    Require(sizeof(ag3d::BuildingVertex) == sizeof(ag3d::pcg::v22::InteriorVertex),
            "BuildingVertex and InteriorVertex have identical size");
}

// ---------------------------------------------------------------------------
// 2. Contract: Y-up, left-handed, clockwise winding for every style / LOD
// ---------------------------------------------------------------------------
void TestYUpLeftHandedClockwise() {
    int badWinding = 0;
    int badFinite = 0;
    int badIndex = 0;
    int checked = 0;
    for (ag3d::DistrictStyle style : kAllStyles) {
        for (unsigned seed = 1; seed <= 8; ++seed) {
            ag3d::BuildingParams params{};
            params.style = style;
            params.seed = seed;
            params.floors = 9;
            params.footprintWidth = 26.0f;
            params.footprintDepth = 20.0f;
            params.litFraction = 0.5f;
            const ag3d::Building building = ag3d::Building::Generate(params);
            for (int lod = 0; lod < 3; ++lod) {
                ValidateMesh(building.GetMesh(static_cast<ag3d::LODLevel>(lod)),
                             badWinding, badFinite, badIndex);
                ++checked;
            }
            // Y-up: every tier sits on or above the ground plane.
            for (const ag3d::Tier& tier : building.Tiers()) {
                Require(tier.baseY >= -1.0e-4f,
                        "every tier base is at or above y=0 (Y-up)");
            }
        }
    }
    Require(badWinding == 0, "all building triangles are clockwise front faces");
    Require(badFinite == 0, "all building vertices are finite");
    Require(badIndex == 0, "all building indices are in range");
    Require(checked == static_cast<int>(sizeof(kAllStyles) / sizeof(kAllStyles[0])) * 8 * 3,
            "all styles / seeds / LODs were checked");
}

// ---------------------------------------------------------------------------
// 3. Contract: monotonic tier taper
// ---------------------------------------------------------------------------
void TestMonotonicTierTaper() {
    for (ag3d::DistrictStyle style : kAllStyles) {
        for (unsigned seed = 1; seed <= 8; ++seed) {
            ag3d::BuildingParams params{};
            params.style = style;
            params.seed = seed;
            params.floors = 14;
            params.footprintWidth = 26.0f;
            params.footprintDepth = 20.0f;
            const ag3d::Building building = ag3d::Building::Generate(params);
            const std::vector<ag3d::Tier>& tiers = building.Tiers();
            for (std::size_t i = 1; i < tiers.size(); ++i) {
                Require(tiers[i].x0 >= tiers[i - 1].x0 - 1.0e-3f &&
                            tiers[i].x1 <= tiers[i - 1].x1 + 1.0e-3f &&
                            tiers[i].z0 >= tiers[i - 1].z0 - 1.0e-3f &&
                            tiers[i].z1 <= tiers[i - 1].z1 + 1.0e-3f,
                        "each upper tier is contained in the tier below");
                Require(tiers[i].x1 > tiers[i].x0 && tiers[i].z1 > tiers[i].z0,
                        "each tier footprint stays non-degenerate");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 4. Contract: bit-determinism
// ---------------------------------------------------------------------------
void TestDeterminism() {
    // BuildingGenerator.
    ag3d::BuildingParams params{};
    params.style = ag3d::DistrictStyle::DowntownCurvedSail;
    params.seed = 4242u;
    params.floors = 11;
    params.footprintWidth = 26.0f;
    params.footprintDepth = 20.0f;
    const ag3d::Building a = ag3d::Building::Generate(params);
    const ag3d::Building b = ag3d::Building::Generate(params);
    Require(a.Tiers().size() == b.Tiers().size(), "building tier count is deterministic");
    bool same = a.Tiers().size() == b.Tiers().size();
    for (std::size_t i = 0; same && i < a.Tiers().size(); ++i) {
        same = a.Tiers()[i].x0 == b.Tiers()[i].x0 &&
               a.Tiers()[i].x1 == b.Tiers()[i].x1 &&
               a.Tiers()[i].baseY == b.Tiers()[i].baseY;
    }
    Require(same, "building tier geometry is bit-deterministic for one seed");

    // CityRoadGridGenerator.
    CityRoadGridSettings settings;
    settings.blockSpacing = 80.0f;
    settings.lineJitter = 0.0f;
    const std::vector<CityPoint> boundary = SquareBoundary(200.0f);
    CityRoadGrid gridA;
    CityRoadGrid gridB;
    std::string errorA;
    std::string errorB;
    Require(CityRoadGridGenerator::Generate(boundary, settings, CityDistrictType::MidtownShops,
                                            gridA, errorA),
            "city grid generation succeeds");
    Require(CityRoadGridGenerator::Generate(boundary, settings, CityDistrictType::MidtownShops,
                                            gridB, errorB),
            "city grid generation succeeds (second run)");
    Require(gridA.roads.size() == gridB.roads.size() &&
                gridA.lots.size() == gridB.lots.size() &&
                gridA.streetProps.size() == gridB.streetProps.size() &&
                gridA.roadMarkings.size() == gridB.roadMarkings.size(),
            "city grid counts are deterministic");

    // PropLibrary.
    ag3d::pcg::v22c::PropPlacementParams propParams;
    propParams.seed = 99u;
    const std::vector<CityPoint> spline{{0.0f, 0.0f}, {200.0f, 0.0f}};
    const auto propsA = ag3d::pcg::v22c::PlacePropsAlongSpline(spline, 9.0f, propParams, 0u);
    const auto propsB = ag3d::pcg::v22c::PlacePropsAlongSpline(spline, 9.0f, propParams, 0u);
    Require(propsA.size() == propsB.size(), "prop count is deterministic");
    bool propsSame = propsA.size() == propsB.size();
    for (std::size_t i = 0; propsSame && i < propsA.size(); ++i) {
        propsSame = propsA[i].position[0] == propsB[i].position[0] &&
                    propsA[i].position[2] == propsB[i].position[2] &&
                    static_cast<int>(propsA[i].type) == static_cast<int>(propsB[i].type);
    }
    Require(propsSame, "prop placement is bit-deterministic");
}

// ---------------------------------------------------------------------------
// 5. Contract: degenerate inputs must not produce NaN geometry or crash
// ---------------------------------------------------------------------------
void TestDegenerateInputs() {
    // Zero / negative / tiny footprints.
    const ag3d::DistrictStyle styles[] = {ag3d::DistrictStyle::ModernBalconyHighRise,
                                          ag3d::DistrictStyle::DowntownCurvedSail,
                                          ag3d::DistrictStyle::Brutalist};
    for (ag3d::DistrictStyle style : styles) {
        ag3d::BuildingParams params{};
        params.style = style;
        params.seed = 3u;
        params.footprintWidth = 0.01f;
        params.footprintDepth = 0.01f;
        params.floors = 1;
        params.litFraction = 0.5f;
        const ag3d::Building building = ag3d::Building::Generate(params);
        int badWinding = 0;
        int badFinite = 0;
        int badIndex = 0;
        for (int lod = 0; lod < 3; ++lod) {
            ValidateMesh(building.GetMesh(static_cast<ag3d::LODLevel>(lod)), badWinding,
                         badFinite, badIndex);
        }
        Require(badFinite == 0, "degenerate footprint still yields finite vertices");
        Require(badIndex == 0, "degenerate footprint still yields in-range indices");
    }

    // Degenerate city boundaries must be rejected, not crash.
    CityRoadGridSettings settings;
    settings.blockSpacing = 80.0f;
    settings.lineJitter = 0.0f;
    CityRoadGrid grid;
    std::string error;
    struct Case {
        const char* name;
        std::vector<CityPoint> points;
    };
    const Case cases[] = {
        {"two points", {{0.0f, 0.0f}, {10.0f, 0.0f}}},
        {"collinear", {{0.0f, 0.0f}, {10.0f, 0.0f}, {20.0f, 0.0f}}},
        {"self-intersecting", {{0.0f, 0.0f}, {10.0f, 10.0f}, {10.0f, 0.0f}, {0.0f, 10.0f}}},
        {"duplicate points", {{0.0f, 0.0f}, {0.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, 10.0f}, {0.0f, 10.0f}}},
    };
    for (const Case& c : cases) {
        Require(!CityRoadGridGenerator::Generate(c.points, settings, CityDistrictType::MidtownShops,
                                                 grid, error),
                "degenerate boundary is rejected");
        Require(!error.empty(), "degenerate boundary reports a reason");
    }
}

// ---------------------------------------------------------------------------
// 6. C04-01 - AddIntersectionDetail emits intersection-detail markings at
//    the grid origin instead of at their own intersection.
//    (REGRESSION of REVIEW_v22_b04.md B04-CR1 - still present.)
// ---------------------------------------------------------------------------
void TestIntersectionDetailPlacement() {
    CityRoadGridSettings settings;
    settings.blockSpacing = 100.0f;
    settings.lineJitter = 0.0f;
    const std::vector<CityPoint> boundary = SquareBoundary(300.0f);
    CityRoadGrid grid;
    std::string error;
    Require(CityRoadGridGenerator::Generate(boundary, settings, CityDistrictType::MidtownShops,
                                            grid, error),
            "city grid generation succeeds (intersection detail)");

    // The detail emitters (curb fillets, zebras, stop lines) are the ones that
    // carry roadIndex == 0xffffffff. Their positions must lie at their own
    // intersection, i.e. spread over the whole city - not stacked at the origin.
    int fillets = 0;
    int zebras = 0;
    int stopLines = 0;
    float maxRadius = 0.0f;
    float worstDistance = 0.0f;
    for (const auto& marking : grid.roadMarkings) {
        if (marking.roadIndex != 0xffffffffu) continue;
        if (marking.type == CityRoadMarkingType::EdgeLine) ++fillets;
        else if (marking.type == CityRoadMarkingType::CrosswalkStripe) ++zebras;
        else if (marking.type == CityRoadMarkingType::StopLine) ++stopLines;
        else continue;
        maxRadius = std::max(maxRadius, std::hypot(marking.position.x, marking.position.z));
        float best = 1.0e30f;
        for (const auto& intersection : grid.intersections) {
            best = std::min(best, std::hypot(marking.position.x - intersection.position.x,
                                             marking.position.z - intersection.position.z));
        }
        worstDistance = std::max(worstDistance, best);
    }
    Require(fillets > 0 && zebras > 0 && stopLines > 0,
            "intersection detail markings were generated");
    // The city spans 600 m; every detail marking must sit near an intersection,
    // so the whole family must spread out across the city.
    KnownIssue(maxRadius < 100.0f,
               "C04-01: intersection-detail markings (fillets / zebras / stop lines) "
               "are all emitted at the grid origin instead of at their intersection "
               "(CityRoadGridGenerator.cpp:582-625, :639-721)");
    KnownIssue(worstDistance > 25.0f,
               "C04-01: the worst detail marking is >25 m from every intersection "
               "(CityRoadGridGenerator.cpp:582-625, :639-721)");
}

// ---------------------------------------------------------------------------
// 7. C04-02 - Lane dividers land on the road centreline instead of between
//    lanes. (REGRESSION of REVIEW_v22_b19.md R2-CR1 - still present.)
// ---------------------------------------------------------------------------
void TestLaneDividerPlacement() {
    CityRoadGridSettings settings;
    settings.blockSpacing = 100.0f;
    settings.lineJitter = 0.0f;
    const std::vector<CityPoint> boundary = SquareBoundary(300.0f);
    CityRoadGrid grid;
    std::string error;
    Require(CityRoadGridGenerator::Generate(boundary, settings, CityDistrictType::MidtownShops,
                                            grid, error),
            "city grid generation succeeds (lane dividers)");

    int dividerCount = 0;
    int onCentreline = 0;
    for (const auto& road : grid.roads) {
        if (road.forwardLanes <= 1 && road.backwardLanes <= 1) continue;
        const float dx = road.end.x - road.start.x;
        const float dz = road.end.z - road.start.z;
        const float length = std::sqrt(dx * dx + dz * dz);
        if (length <= 1.0e-3f) continue;
        const float ux = dx / length;
        const float uz = dz / length;
        for (const auto& marking : grid.roadMarkings) {
            if (marking.type != CityRoadMarkingType::LaneDivider) continue;
            if (marking.roadIndex >= grid.roads.size()) continue;
            const CityRoadGrid::roads_t& roads = grid.roads;
            const auto& owner = roads[marking.roadIndex];
            const float rx = marking.position.x - owner.start.x;
            const float rz = marking.position.z - owner.start.z;
            const float lateral = rx * uz - rz * ux;  // right-hand normal
            ++dividerCount;
            if (std::fabs(lateral) < 0.05f) ++onCentreline;
        }
    }
    Require(dividerCount > 0, "lane dividers were generated");
    KnownIssue(onCentreline == dividerCount,
               "C04-02: every lane divider is painted on the road centreline "
               "instead of between lanes (CityRoadGridGenerator.cpp:812, :832)");
}



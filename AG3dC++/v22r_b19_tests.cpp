// =============================================================================
//  v22r_b19_tests.cpp - PCG round-2 (b19) regression suite
//
//  Focus: determinism, tier-taper invariant (Release-disabled assert), CW
//  winding, 48-byte vertex layout, AGSC v1-v4 compat, degenerate inputs, and
//  the findings of REVIEW_v22_b19.md. Plain main() + Require(), standalone:
//
//  cl /nologo /std:c++20 /EHsc /O2 /W3 ^
//     /I AG3dC++ /I AG3dC++\src /I AG3dC++\src\Core ^
//     AG3dC++\v22r_b19_tests.cpp AG3dC++\src\PCG\BuildingGenerator.cpp ^
//     AG3dC++\src\PCG\CityRoadGridGenerator.cpp ^
//     AG3dC++\src\PCG\v22\BridgeGenerator.cpp ^
//     AG3dC++\src\PCG\v22\InteriorGenerator.cpp ^
//     AG3dC++\src\PCG\v22\StreetFurniture.cpp ^
//     AG3dC++\src\PCG\v22b\CityStyleProfile.cpp ^
//     AG3dC++\src\PCG\v22b\DistrictTheming.cpp ^
//     AG3dC++\src\PCG\v22c\PropLibrary.cpp ^
//     AG3dC++\src\Core\SceneSerializer.cpp /Fe:v22r_b19_tests.exe
//
//  "KnownIssue" records a defect that is still present in the tree (see
//  REVIEW_v22_b19.md) without failing the run; once the fix lands, flip the
//  corresponding KnownIssue(...) to Require(...) so the guard goes live.
// =============================================================================
#include "PCG/BuildingGenerator.h"
#include "PCG/CityRoadGridGenerator.h"
#include "PCG/v22/BridgeGenerator.h"
#include "PCG/v22/InteriorGenerator.h"
#include "PCG/v22/StreetFurniture.h"
#include "PCG/v22b/CityStyleProfile.h"
#include "PCG/v22b/DistrictTheming.h"
#include "PCG/v22c/PropLibrary.h"
#include "src/Core/SceneSerializer.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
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

bool Near(float a, float b, float eps = 1.0e-3f) {
    return std::fabs(a - b) <= eps;
}

std::uint64_t Fnv1a(const void* data, std::size_t size) {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint64_t hash = 1469598103934665603ull;
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

template <class Vertex>
std::uint64_t MeshHash(const std::vector<Vertex>& vertices,
                       const std::vector<std::uint32_t>& indices) {
    const std::uint64_t h =
        Fnv1a(vertices.data(), vertices.size() * sizeof(Vertex));
    return Fnv1a(&h, sizeof(h)) ^
           Fnv1a(indices.data(), indices.size() * sizeof(std::uint32_t));
}

bool AllFinite(const float* values, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i)
        if (!std::isfinite(values[i])) return false;
    return true;
}

float VecLength(const float v[3]) {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

// CW front-face check: build a tangent frame whose view direction is -normal
// (viewer on the stored-normal side) and require the projected signed area of
// (a,b,c) to be negative == clockwise on screen (FrontCounterClockwise=FALSE).
bool TriangleIsClockwiseFromViewer(const float a[3], const float b[3],
                                   const float c[3], const float n[3]) {
    float f[3] = {-n[0], -n[1], -n[2]};
    float upRef[3] = {0.0f, 1.0f, 0.0f};
    if (std::fabs(n[1]) > 0.9f) { upRef[0] = 1.0f; upRef[1] = 0.0f; }
    float right[3] = {upRef[1] * f[2] - upRef[2] * f[1],
                      upRef[2] * f[0] - upRef[0] * f[2],
                      upRef[0] * f[1] - upRef[1] * f[0]};
    float up[3] = {f[1] * right[2] - f[2] * right[1],
                   f[2] * right[0] - f[0] * right[2],
                   f[0] * right[1] - f[1] * right[0]};
    auto project = [&](const float p[3], float out[2]) {
        out[0] = p[0] * right[0] + p[1] * right[1] + p[2] * right[2];
        out[1] = p[0] * up[0] + p[1] * up[1] + p[2] * up[2];
    };
    float p0[2], p1[2], p2[2];
    project(a, p0);
    project(b, p1);
    project(c, p2);
    const float area = (p1[0] - p0[0]) * (p2[1] - p0[1]) -
                       (p2[0] - p0[0]) * (p1[1] - p0[1]);
    return area < 0.0f;
}

template <class Vertex>
void CheckMeshWinding(const std::vector<Vertex>& vertices,
                      const std::vector<std::uint32_t>& indices,
                      const char* label) {
    std::size_t checked = 0, bad = 0;
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const Vertex& a = vertices[indices[i]];
        const Vertex& b = vertices[indices[i + 1]];
        const Vertex& c = vertices[indices[i + 2]];
        const float n[3] = {a.normal[0], a.normal[1], a.normal[2]};
        if (VecLength(n) < 0.5f) continue;
        ++checked;
        if (!TriangleIsClockwiseFromViewer(a.pos, b.pos, c.pos, n)) ++bad;
    }
    Require(bad == 0, (std::string(label) + ": every triangle CW front face").c_str());
    Require(checked > 0, (std::string(label) + ": triangles were checked").c_str());
}

std::vector<ag3d::pcg::CityPoint> SquareBoundary(float half) {
    return {{-half, -half}, {half, -half}, {half, half}, {-half, half}};
}

}  // namespace

// ===========================================================================
int main() {
    using namespace ag3d;
    using namespace ag3d::pcg;
    std::cout << "v22r_b19_tests: PCG round-2 suite\n";

    // --------------------------------------------------------------------
    // 1. Vertex-size contracts
    // --------------------------------------------------------------------
    Require(sizeof(BuildingVertex) == 48, "BuildingVertex is 48 bytes");
    Require(sizeof(v22::BridgeVertex) == 48, "BridgeVertex is 48 bytes");
    Require(sizeof(v22::InteriorVertex) == 48, "InteriorVertex is 48 bytes");

    // --------------------------------------------------------------------
    // 2. Building: taper invariant, winding, determinism, degenerate inputs
    // --------------------------------------------------------------------
    {
        const DistrictStyle styles[14] = {
            DistrictStyle::ModernBalconyHighRise, DistrictStyle::SteppedCivicCenter,
            DistrictStyle::MidtownShopBlock,      DistrictStyle::WaterfrontWarehouse,
            DistrictStyle::DowntownDiagonalSlopedGlass,
            DistrictStyle::DowntownWhiteRibbedPodium,
            DistrictStyle::DowntownCantileveredCrown,
            DistrictStyle::DowntownCurvedSail,    DistrictStyle::DowntownLimestoneBlock,
            DistrictStyle::MiamiArtDeco,          DistrictStyle::ModernGlassTower,
            DistrictStyle::BrickWalkUp,           DistrictStyle::ArtNouveau,
            DistrictStyle::Brutalist};
        for (int s = 0; s < 14; ++s) {
            for (std::uint32_t seed : {0u, 1u, 7u, 0xDEADBEEFu}) {
                BuildingParams p;
                p.style = styles[s];
                p.seed = seed;
                Building b = Building::Generate(p);
                const std::vector<Tier>& tiers = b.Tiers();
                Require(!tiers.empty(), "building has tiers");
                for (std::size_t i = 1; i < tiers.size(); ++i) {
                    const Tier& lo = tiers[i - 1];
                    const Tier& up = tiers[i];
                    Require(up.x0 >= lo.x0 - 1.0e-3f && up.x1 <= lo.x1 + 1.0e-3f &&
                                up.z0 >= lo.z0 - 1.0e-3f && up.z1 <= lo.z1 + 1.0e-3f,
                            "tier taper: upper footprint subset of lower");
                    Require(up.x1 - up.x0 >= 1.49f && up.z1 - up.z0 >= 1.49f,
                            "tier taper: repaired width >= 1.5 m");
                }
                for (int lod = 0; lod < 3; ++lod) {
                    const MeshData& m = b.GetMesh(static_cast<LODLevel>(lod));
                    for (const BuildingVertex& v : m.vertices) {
                        Require(AllFinite(v.pos, 3) && AllFinite(v.normal, 3) &&
                                    AllFinite(v.uv, 2) && AllFinite(v.color, 4),
                                "building mesh floats finite");
                    }
                    for (std::uint32_t idx : m.indices)
                        Require(idx < m.vertices.size(), "building index in range");
                }
            }
        }
        {   // Winding + glass split on one representative building.
            BuildingParams p;
            p.style = DistrictStyle::ModernBalconyHighRise;
            p.seed = 42;
            Building b = Building::Generate(p);
            CheckMeshWinding(b.GetMesh(LODLevel::LOD0).vertices,
                             b.GetMesh(LODLevel::LOD0).indices, "building LOD0");
            const MeshData& glass = b.GetGlassMesh(LODLevel::LOD0);
            Require(!glass.indices.empty(), "glass mesh non-empty at LOD0");
            for (const BuildingVertex& v : glass.vertices)
                Require(v.color[3] > 0.5f && v.color[3] < 1.5f,
                        "glass mesh carries slot 1 only");
            Require(b.GetGlassMesh(LODLevel::LOD1).indices.empty() &&
                        b.GetGlassMesh(LODLevel::LOD2).indices.empty(),
                    "glass split only at LOD0");
        }
        {   // Determinism: same seed identical bytes, different seed diverges.
            BuildingParams p;
            p.style = DistrictStyle::DowntownCurvedSail;
            p.seed = 1234;
            const Building a = Building::Generate(p);
            const Building c = Building::Generate(p);
            Require(MeshHash(a.GetMesh(LODLevel::LOD0).vertices,
                             a.GetMesh(LODLevel::LOD0).indices) ==
                        MeshHash(c.GetMesh(LODLevel::LOD0).vertices,
                                 c.GetMesh(LODLevel::LOD0).indices),
                    "building LOD0 deterministic per seed");
            BuildingParams q = p;
            q.seed = 1235;
            const Building d = Building::Generate(q);
            Require(MeshHash(a.GetMesh(LODLevel::LOD0).vertices,
                             a.GetMesh(LODLevel::LOD0).indices) !=
                        MeshHash(d.GetMesh(LODLevel::LOD0).vertices,
                                 d.GetMesh(LODLevel::LOD0).indices),
                    "different seeds diverge");
        }
        {   // NaN / negative footprints fall back to style defaults.
            BuildingParams p;
            p.style = DistrictStyle::Brutalist;
            p.seed = 5;
            p.footprintWidth = std::nanf("");
            p.footprintDepth = -3.0f;
            p.floors = -100;
            Building b = Building::Generate(p);
            Require(!b.GetMesh(LODLevel::LOD0).vertices.empty(),
                    "NaN/negative footprint falls back to defaults");
            const float w = b.Tiers().front().x1 - b.Tiers().front().x0;
            Require(std::isfinite(w) && w > 1.0f, "fallback footprint finite");
        }
        {   // Tiny authored footprint: repair pass keeps every tier >= 1.5 m.
            BuildingParams p;
            p.style = DistrictStyle::MidtownShopBlock;
            p.seed = 9;
            p.footprintWidth = 1.5f;
            p.footprintDepth = 1.5f;
            p.floors = 4;
            Building b = Building::Generate(p);
            for (const Tier& t : b.Tiers())
                Require(t.x1 - t.x0 >= 1.49f && t.z1 - t.z0 >= 1.49f,
                        "tiny footprint repaired to >= 1.5 m");
        }
    }

    // --------------------------------------------------------------------
    // 3. CityRoadGridGenerator: determinism, caps, dividers, degenerates
    // --------------------------------------------------------------------
    {
        CityRoadGridSettings settings;
        settings.seed = 2026u;
        CityRoadGrid grid;
        std::string error;
        Require(CityRoadGridGenerator::Generate(SquareBoundary(300.0f), settings,
                                                CityDistrictType::MidtownShops,
                                                grid, error),
                "square city generates");
        Require(!grid.roads.empty() && !grid.lots.empty(), "roads and lots produced");
        Require(grid.roadMarkings.size() <= 16384u,
                "roadMarkings within documented 16384 cap");

        CityRoadGrid grid2;
        std::string error2;
        Require(CityRoadGridGenerator::Generate(SquareBoundary(300.0f), settings,
                                                CityDistrictType::MidtownShops,
                                                grid2, error2),
                "square city regenerates");
        Require(Fnv1a(grid2.roadMarkings.data(),
                      grid2.roadMarkings.size() * sizeof(CityRoadMarking)) ==
                    Fnv1a(grid.roadMarkings.data(),
                          grid.roadMarkings.size() * sizeof(CityRoadMarking)),
                "road markings deterministic");

        {   // Lane dividers belong BETWEEN lanes of one direction (R2-CR1).
            bool dividerFound = false;
            bool dividerOnCentreline = false;
            for (std::size_t ri = 0; ri < grid.roads.size(); ++ri) {
                const CityRoadSegment& road = grid.roads[ri];
                if (road.forwardLanes < 2) continue;
                const float dx = road.end.x - road.start.x;
                const float dz = road.end.z - road.start.z;
                const float len = std::sqrt(dx * dx + dz * dz);
                if (len < 1.0f) continue;
                const float fx = dx / len;
                const float fz = dz / len;
                for (const CityRoadMarking& mk : grid.roadMarkings) {
                    if (mk.type != CityRoadMarkingType::LaneDivider ||
                        mk.roadIndex != ri)
                        continue;
                    dividerFound = true;
                    const float lateral =
                        std::fabs((mk.position.x - road.start.x) * fz -
                                  (mk.position.z - road.start.z) * fx);
                    const float laneWidth = road.width /
                        float(road.forwardLanes + road.backwardLanes);
                    if (lateral < laneWidth * 0.5f) dividerOnCentreline = true;
                }
            }
            Require(dividerFound, "lane dividers exist on multi-lane roads");
            KnownIssue(dividerOnCentreline,
                       "R2-CR1: LaneDivider markings land on the road centreline "
                       "(CityRoadGridGenerator.cpp:812/:832 use laneWidth*2)");
        }
        {   // RebuildNetworkMetadata must clear roadMarkings (R2-CR3).
            CityRoadGrid g3 = grid;
            Require(CityRoadGridGenerator::RebuildNetworkMetadata(g3),
                    "RebuildNetworkMetadata succeeds");
            KnownIssue(!g3.roadMarkings.empty(),
                       "R2-CR3: RebuildNetworkMetadata leaves stale roadMarkings "
                       "(missing grid.roadMarkings.clear(); contract at "
                       "CityRoadGridGenerator.h:195-197)");
        }
        {   // Degenerate boundaries rejected with an error string.
            CityRoadGrid out;
            std::string err;
            Require(!CityRoadGridGenerator::Generate({{0, 0}, {10, 0}}, settings,
                                                     CityDistrictType::Suburban,
                                                     out, err) && !err.empty(),
                    "2-point boundary rejected");
            Require(!CityRoadGridGenerator::Generate(
                        {{0, 0}, {100, 0}, {100, 100}, {0, 100}, {100, 100}},
                        settings, CityDistrictType::Suburban, out, err) && !err.empty(),
                    "self-intersecting boundary rejected");
            std::vector<CityPoint> nanBoundary = SquareBoundary(200.0f);
            nanBoundary[1].x = std::nanf("");
            Require(!CityRoadGridGenerator::Generate(
                        nanBoundary, settings, CityDistrictType::Suburban, out,
                        err) && !err.empty(),
                    "NaN boundary point rejected");
            Require(!CityRoadGridGenerator::Generate(
                        SquareBoundary(200.0f), settings,
                        static_cast<CityDistrictType>(99), out, err) && !err.empty(),
                    "out-of-range district rejected");
        }
        {   // GradeTerrain validation.
            std::vector<float> heights(33u * 33u, 0.0f);
            Require(CityRoadGridGenerator::GradeTerrain(
                        100.0f, 100.0f, 33u, heights, grid, 5.0f),
                    "GradeTerrain accepts a valid square heightfield");
            Require(!CityRoadGridGenerator::GradeTerrain(
                        100.0f, 100.0f, 1u, heights, grid, 5.0f),
                    "GradeTerrain rejects resolution < 2");
            std::vector<float> wrong(5, 0.0f);
            Require(!CityRoadGridGenerator::GradeTerrain(
                        100.0f, 100.0f, 33u, wrong, grid, 5.0f),
                    "GradeTerrain rejects wrong heights size");
        }
    }

    // --------------------------------------------------------------------
    // 4. Bridge: endpoint continuity, LOD budgets, degenerate span, NaN
    // --------------------------------------------------------------------
    {
        v22::BridgeParams bp;
        bp.start[0] = 0.0f;  bp.start[1] = 6.0f;  bp.start[2] = 0.0f;
        bp.end[0] = 60.0f;   bp.end[1] = 7.5f;    bp.end[2] = 0.0f;
        bp.style = v22::BridgeStyle::CableStayed;
        bp.seed = 77u;
        v22::BridgeResult r = v22::BridgeGenerator::Generate(bp);
        float p0[3], p1[3];
        r.SampleCenterline(0.0f, p0);
        r.SampleCenterline(1.0f, p1);
        Require(Near(p0[1], 6.0f, 1.0e-4f) && Near(p1[1], 7.5f, 1.0e-4f),
                "bridge deck reproduces endpoint heights exactly");
        Require(r.lod[0].TriangleCount() > r.lod[1].TriangleCount(),
                "bridge LOD0 denser than LOD1");
        CheckMeshWinding(r.lod[0].vertices, r.lod[0].indices, "bridge LOD0");
        for (const v22::BridgeVertex& v : r.lod[0].vertices)
            Require(AllFinite(v.pos, 3) && AllFinite(v.normal, 3),
                    "bridge vertices finite");
        {   // Degenerate 0.4 m span still yields a closed deck.
            v22::BridgeParams tiny = bp;
            tiny.end[0] = 0.4f;
            tiny.end[2] = 0.0f;
            v22::BridgeResult rt = v22::BridgeGenerator::Generate(tiny);
            Require(rt.lod[0].TriangleCount() >= 4, "degenerate span still meshes");
        }
        {   // NaN endpoints poison the mesh (R2-BR1): unvalidated input.
            v22::BridgeParams nanParams = bp;
            nanParams.start[0] = std::nanf("");
            v22::BridgeResult rn = v22::BridgeGenerator::Generate(nanParams);
            bool nanVerts = false;
            for (const v22::BridgeVertex& v : rn.lod[0].vertices)
                if (!std::isfinite(v.pos[0])) nanVerts = true;
            KnownIssue(nanVerts,
                       "R2-BR1: NaN bridge endpoints emit NaN vertices "
                       "(BridgeGenerator.cpp:175-206 lacks isfinite validation)");
        }
    }

    // --------------------------------------------------------------------
    // 5. Interior: connectivity, small-footprint stair bug, determinism
    // --------------------------------------------------------------------
    {
        v22::InteriorParams ip;
        ip.footprintWidth = 26.0f;
        ip.footprintDepth = 18.0f;
        ip.floors = 4;
        ip.parkingLevels = 1;
        ip.seed = 999u;
        v22::InteriorLayout layout = v22::InteriorGenerator::Generate(ip);
        Require(layout.rooms.size() >= 7u * 5u, "structured floors produce rooms");
        Require(!layout.stairs.empty() && !layout.elevators.empty(),
                "stairs and elevator present");
        {   // Door-graph BFS connectivity per floor (corridor hub).
            std::vector<std::vector<std::uint32_t>> adj(layout.rooms.size());
            for (const v22::InteriorDoor& d : layout.doors) {
                if (d.roomB != 0xFFFFFFFFu) {
                    adj[d.roomA].push_back(d.roomB);
                    adj[d.roomB].push_back(d.roomA);
                }
            }
            for (int f = -ip.parkingLevels; f < ip.floors; ++f) {
                std::vector<char> seen(layout.rooms.size(), 0);
                std::vector<std::uint32_t> stack;
                for (std::size_t i = 0; i < layout.rooms.size(); ++i)
                    if (layout.rooms[i].floorIndex == f) {
                        stack.push_back(static_cast<std::uint32_t>(i));
                        break;
                    }
                Require(!stack.empty(), "floor has rooms");
                while (!stack.empty()) {
                    const std::uint32_t u = stack.back();
                    stack.pop_back();
                    if (seen[u]) continue;
                    seen[u] = 1;
                    for (std::uint32_t v : adj[u])
                        if (layout.rooms[v].floorIndex == f && !seen[v])
                            stack.push_back(v);
                }
                for (std::size_t i = 0; i < layout.rooms.size(); ++i)
                    if (layout.rooms[i].floorIndex == f)
                        Require(seen[i], "floor door graph fully connected");
            }
        }
        {   // Small-footprint fallback stairs must stay inside the envelope.
            v22::InteriorParams sp = ip;
            sp.footprintWidth = 10.0f;
            sp.footprintDepth = 8.0f;
            sp.parkingLevels = 0;
            sp.emitMesh = true;
            v22::InteriorLayout small = v22::InteriorGenerator::Generate(sp);
            const float x0 = -sp.footprintWidth * 0.5f;
            const float x1 = sp.footprintWidth * 0.5f;
            bool stairOutside = false;
            for (const v22::InteriorStairRun& run : small.stairs) {
                const float left = std::min(run.x, run.x + run.runLength);
                const float right = std::max(run.x, run.x + run.runLength);
                if (left < x0 - 1.0e-3f || right > x1 + 1.0e-3f) stairOutside = true;
            }
            Require(!small.stairs.empty(), "small footprint still has stairs");
            KnownIssue(stairOutside,
                       "R2-IN1: small-footprint interior emits stairs outside the "
                       "building envelope (InteriorGenerator.cpp:477 uses "
                       "cores[fi].xc1 - 5.8 with xc1 == x0)");
        }
        {   // Determinism.
            v22::InteriorLayout a = v22::InteriorGenerator::Generate(ip);
            v22::InteriorLayout c = v22::InteriorGenerator::Generate(ip);
            Require(a.rooms.size() == c.rooms.size() &&
                        Fnv1a(a.mesh.vertices.data(),
                              a.mesh.vertices.size() * sizeof(v22::InteriorVertex)) ==
                            Fnv1a(c.mesh.vertices.data(),
                                  c.mesh.vertices.size() * sizeof(v22::InteriorVertex)),
                    "interior deterministic per seed");
        }
        Require(v22::InteriorGenerator::FloorBaseY(ip, 0) == 0.0f,
                "floor 0 base is y=0");
        Require(Near(v22::InteriorGenerator::FloorBaseY(ip, -1), -ip.basementHeight),
                "basement floor below grade");
    }

    // --------------------------------------------------------------------
    // 6. StreetFurniture: caps, flagged ends, degenerate splines
    // --------------------------------------------------------------------
    {
        v22::StreetFurnitureParams fp;
        fp.seed = 31337u;
        std::vector<v22::LaneSpline> splines(2);
        splines[0].points = {{0, 0, 0}, {200, 0, 0}};
        splines[0].roadWidth = 9.0f;
        splines[0].startAtIntersection = true;
        splines[1].points = {{0, 0, 30}, {30, 0, 30}, {60, 0, 60}};
        splines[1].roadWidth = 7.0f;
        splines[1].endAtIntersection = true;
        auto props = v22::StreetFurnitureGenerator::Generate(splines, fp);
        Require(!props.empty(), "street props generated");
        std::size_t perSpline0 = 0;
        bool lightOnFlaggedSpline = false;
        for (const v22::StreetProp& pr : props) {
            Require(std::isfinite(pr.pos[0]) && std::isfinite(pr.pos[2]) &&
                        std::isfinite(pr.yaw),
                    "prop transforms finite");
            if (pr.splineIndex == 0) {
                ++perSpline0;
                // Traffic lights are allowed inside the intersection zone by
                // design; all other props must respect the clearance.
                if (pr.type != v22::StreetPropKind::TrafficLight)
                    Require(pr.arcLength >= fp.intersectionClearance - 1.0e-3f,
                            "no props inside start intersection clearance");
            }
            if (pr.type == v22::StreetPropKind::TrafficLight && pr.splineIndex == 1)
                lightOnFlaggedSpline = true;
        }
        Require(perSpline0 <= fp.maxPropsPerSpline, "maxPropsPerSpline respected");
        Require(lightOnFlaggedSpline, "traffic light emitted at flagged end");
        std::vector<v22::LaneSpline> degenerate = {
            {{}, 7.0f, false, false},
            {{{0, 0, 0}}, 7.0f, false, false},
            {{{0, 0, 0}, {0.1f, 0, 0}}, 7.0f, false, false}};
        Require(v22::StreetFurnitureGenerator::Generate(degenerate, fp).empty(),
                "empty / single-point / sub-1m splines skipped");
    }

    // --------------------------------------------------------------------
    // 7. PropLibrary: first-segment extrapolation bug, weight<1 collapse
    // --------------------------------------------------------------------
    {
        v22c::PropPlacementParams pp;
        pp.seed = 4242u;
        {   // Bent spline: props with s < arc[1] must lie on segment 0 (R2-PL2).
            std::vector<CityPoint> bent = {{0, 0}, {5, 0}, {5, 10}};
            auto props = v22c::PlacePropsAlongSpline(bent, 7.0f, pp, 0u);
            Require(!props.empty(), "bent spline places props");
            bool misplaced = false;
            for (const v22c::PlacedProp& pr : props) {
                if (pr.zone != v22c::PlacedProp::Zone::AlongSpline) continue;
                if (pr.arcLength >= 5.0f) continue;
                // Correct placement: x == arc (+ jitter) inside segment 0's
                // span. The bug extrapolates onto segment 1, landing x at
                // 5 +/- lateral (9.5 for the + side).
                if (pr.position[0] > 5.0f + pp.spacingJitter + 0.1f)
                    misplaced = true;
            }
            KnownIssue(misplaced,
                       "R2-PL2: PointAtArcLength binary search starts lo=1 so "
                       "props with s < arc[1] are extrapolated backwards along "
                       "segment 1 (PropLibrary.cpp:53-66)");
        }
        {   // Types with weight < 1 collapse to a single prop (R2-PL1).
            std::vector<CityPoint> straight = {{0, 0}, {400, 0}};
            auto placed = v22c::PlacePropsAlongSpline(straight, 7.0f, pp, 0u);
            std::size_t palms = 0, lamps = 0;
            for (const auto& pr : placed) {
                if (pr.type == CityStreetPropType::PalmTree) ++palms;
                if (pr.type == CityStreetPropType::Lamppost) ++lamps;
            }
            Require(lamps > 10, "weight-1.0 types place many props");
            KnownIssue(palms <= 1,
                       "R2-PL1: maxProps * uint32_t(weight) collapses types with "
                       "weight < 1 (PalmTree 0.8 -> 1 prop; PropLibrary.cpp:123)");
        }
        {   // Hard cap 4096 holds.
            std::vector<CityRoadSegment> roads;
            for (int i = 0; i < 800; ++i) {
                CityRoadSegment seg;
                seg.start = {float(i) * 12.0f, 0.0f};
                seg.end = {float(i) * 12.0f + 10.0f, 0.0f};
                seg.width = 6.0f;
                roads.push_back(seg);
            }
            CityRoadGridSettings gs;
            gs.seed = 5u;
            auto all = v22c::GenerateStreetProps(roads, {}, gs);
            Require(all.size() <= 4096u, "GenerateStreetProps respects 4096 cap");
        }
    }

    // --------------------------------------------------------------------
    // 8. v22b theming: tables valid, archetype selection bias (R2-DT2)
    // --------------------------------------------------------------------
    {
        std::string err;
        using namespace ag3d::pcg::v22b;
        Require(ValidateThemingTables(err), "theming tables validate");
        Require(ValidateProfiles(err), "style profiles validate");
        const auto& theme = ThemeForDistrict(DistrictType::MidtownShops);
        float sum = 0.0f;
        for (float w : theme.archetypeWeights) sum += w;
        Require(Near(sum, 1.0f, 1.0e-3f), "Midtown weights sum to 1");
        {   // Distribution sanity: every archetype within [0.3w, 3w].
            const std::uint32_t draws = 20000u;
            std::vector<std::uint32_t> hits(theme.archetypeWeights.size(), 0);
            for (std::uint32_t i = 0; i < draws; ++i) {
                DeterministicRng rng(HashCombine(12345u, i));
                const auto pick =
                    static_cast<std::size_t>(SelectArchetype(theme, rng));
                Require(pick < hits.size(), "archetype in range");
                if (pick < hits.size()) ++hits[pick];
            }
            bool biased = false;
            for (std::size_t i = 0; i < hits.size(); ++i) {
                const float expected = theme.archetypeWeights[i] * float(draws);
                if (expected < 1.0f) continue;
                const float got = float(hits[i]);
                if (got < expected * 0.3f || got > expected * 3.0f) biased = true;
            }
            KnownIssue(biased,
                       "R2-DT2: SelectArchetype draws per-archetype against the "
                       "running cumulative, biasing early indices far above "
                       "their weights (DistrictTheming.cpp:265-287)");
        }
        DeterministicRng r1(7u), r2(7u);
        for (int i = 0; i < 32; ++i)
            Require(SelectArchetype(theme, r1) == SelectArchetype(theme, r2),
                    "archetype selection deterministic");
        const auto& mv = ProfileById(StyleProfileId::MiamiVice);
        const auto& nc = ProfileById(StyleProfileId::NightCity);
        const auto blend = BlendProfiles(mv, nc, 2.0f);
        Require(blend.paletteBlendWeight <= 1.0f && blend.paletteBlendWeight >= 0.0f,
                "blend weight clamped to [0,1]");
        Require(static_cast<unsigned>(DistrictByName("no-such-district")) == kDistrictCount,
                "unknown district returns invalid sentinel");
        Require(ProfileByName("nightcity").id == StyleProfileId::NightCity,
                "profile lookup is case-insensitive");
    }

    // --------------------------------------------------------------------
    // 9. AGSC v1-v4 compat (R2-AG1)
    // --------------------------------------------------------------------
    {
        const std::filesystem::path path =
            std::filesystem::temp_directory_path() / "ag3d_v22r_b19.agsc";
        {   // 9a. Legacy style (<= 3) round-trips.
            core::SceneDocument doc;
            core::SceneBuilding b;
            b.style = 2;  // legacy MidtownShopBlock
            b.seed = 11u;
            b.floors = 5;
            b.footprintWidth = 20.0f;
            b.footprintDepth = 16.0f;
            b.litFraction = 0.5f;
            doc.buildings.push_back(b);
            std::string err;
            Require(core::SaveScene(doc, path, err), "save legacy scene");
            core::SceneDocument loaded;
            Require(core::LoadScene(loaded, path, err), "load legacy scene");
            Require(loaded.buildings.size() == 1u &&
                        loaded.buildings[0].style == 2u &&
                        loaded.buildings[0].floors == 5,
                    "legacy building round-trips");
        }
        {   // 9b. v22 archetype style (13) round-trip: currently broken (R2-AG1).
            core::SceneDocument doc;
            core::SceneBuilding b;
            b.style = 13;  // DistrictStyle::Brutalist (v22 appended)
            b.seed = 12u;
            b.floors = 6;
            b.footprintWidth = 30.0f;
            b.footprintDepth = 26.0f;
            b.litFraction = 0.5f;
            doc.buildings.push_back(b);
            std::string err;
            const bool saved = core::SaveScene(doc, path, err);
            Require(saved, "v22-style scene saves");
            core::SceneDocument loaded;
            const bool loadedOk = core::LoadScene(loaded, path, err);
            KnownIssue(!loadedOk,
                       "R2-AG1: AGSC v4 reader rejects building.style > 3 while "
                       "the editor now emits DistrictStyle 4..13 "
                       "(SceneSerializer.cpp:624 vs EditorApp.cpp:5351) so v22 "
                       "scenes fail to reload");
        }
        {   // 9c. Hand-crafted v1 payload (pre-city/lane/building) still loads.
            std::vector<std::uint8_t> payload;
            auto u32 = [&payload](std::uint32_t v) {
                for (int s = 0; s < 32; s += 8)
                    payload.push_back(std::uint8_t(v >> s));
            };
            auto u64 = [&payload](std::uint64_t v) {
                for (int s = 0; s < 64; s += 8)
                    payload.push_back(std::uint8_t(v >> s));
            };
            auto f32 = [&](float v) {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &v, 4);
                u32(bits);
            };
            // terrain: width, depth, heightScale, resolution 4, 16 heights, 0 splats
            f32(100.0f); f32(100.0f); f32(20.0f); u32(4u);
            u64(16u);
            for (int i = 0; i < 16; ++i) f32(0.0f);
            u64(0u);
            // water: exists 0, level, sizeX, sizeZ, color4, opacity,
            // waveHeight, waveSpeed, waveScale, paint 0
            u32(0u);
            f32(0.0f); f32(0.0f); f32(0.0f);
            f32(0.1f); f32(0.3f); f32(0.4f); f32(1.0f);
            f32(0.2f); f32(0.3f); f32(1.2f); f32(0.9f);
            u64(0u);
            // environment: sun3, sunColor4, ambient4, fogColor4,
            // exposure, fogDensity, fogHeightFalloff, fogAmount,
            // wind2, windSpeed, windGust, windTurbulence = 24 floats
            for (int i = 0; i < 24; ++i) f32(0.5f);
            // camera: position3 + yaw + pitch
            for (int i = 0; i < 5; ++i) f32(0.0f);
            // entities 0, roads 0, cityLots 0 (v1: name + boundary only),
            // assetArchives 0 -- v1 payload ends here.
            u32(0u); u32(0u); u32(0u); u32(0u);

            std::vector<std::uint8_t> file;
            auto fu32 = [&file](std::uint32_t v) {
                for (int s = 0; s < 32; s += 8)
                    file.push_back(std::uint8_t(v >> s));
            };
            auto fu64 = [&file](std::uint64_t v) {
                for (int s = 0; s < 64; s += 8)
                    file.push_back(std::uint8_t(v >> s));
            };
            const std::uint8_t magic[8] = {'A', 'G', 'S', 'C', '\r', '\n', 0x1a, 0};
            file.insert(file.end(), magic, magic + 8);
            fu32(1u);  // version 1
            fu64(payload.size());
            file.insert(file.end(), payload.begin(), payload.end());
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(file.data()),
                      std::streamsize(file.size()));
            out.close();
            core::SceneDocument loaded;
            std::string err;
            Require(core::LoadScene(loaded, path, err),
                    "hand-crafted AGSC v1 file loads (back-compat)");
            Require(Near(loaded.terrain.width, 100.0f) &&
                        loaded.cityGridSpacing == 100.0f,
                    "v1 defaults applied for v2+ fields");
        }
        {   // 9d. Corruption: bad magic / trailing byte must fail cleanly.
            core::SceneDocument doc;
            std::string err;
            Require(core::SaveScene(doc, path, err), "save for corruption tests");
            std::ifstream in(path, std::ios::binary);
            std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                            std::istreambuf_iterator<char>());
            in.close();
            bytes[0] = 'X';
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      std::streamsize(bytes.size()));
            out.close();
            core::SceneDocument bad;
            Require(!core::LoadScene(bad, path, err), "bad magic rejected");
            Require(core::SaveScene(doc, path, err), "re-save for trailing test");
            std::ifstream in2(path, std::ios::binary);
            std::vector<std::uint8_t> bytes2((std::istreambuf_iterator<char>(in2)),
                                             std::istreambuf_iterator<char>());
            in2.close();
            bytes2.push_back(0xAB);
            std::ofstream out2(path, std::ios::binary | std::ios::trunc);
            out2.write(reinterpret_cast<const char*>(bytes2.data()),
                       std::streamsize(bytes2.size()));
            out2.close();
            core::SceneDocument trailing;
            Require(!core::LoadScene(trailing, path, err),
                    "trailing byte rejected (strict Remaining)");
        }
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    // --------------------------------------------------------------------
    // Summary
    // --------------------------------------------------------------------
    std::cout << "known bugs still present: " << g_known << '\n';
    if (g_failures == 0) {
        std::cout << "v22r_b19_tests: all assertions passed\n";
        return 0;
    }
    std::cout << "v22r_b19_tests: " << g_failures << " FAILURES\n";
    return 1;
}




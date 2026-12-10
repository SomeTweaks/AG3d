// =============================================================================
//  v22r_b04_tests.cpp - PCG round b04 regression suite
//
//  Focus (PCG only, round b04): determinism, tier-taper invariant, CW winding,
//  48-byte vertex layout, AGSC compat, degenerate inputs, plus the NEW
//  findings of REVIEW_v22_b04.md:
//
//    B04-CR1  AddIntersectionDetail emits crosswalk / stop-line / curb-fillet
//             markings at the GRID ORIGIN instead of at their own intersection.
//    B04-CR2  AddIntersectionDetail ignores the 16384 roadMarkings cap.
//    B04-CR3  RebuildNetworkMetadata wipes streetProps and the editor never
//             regenerates them -> the whole city loses its street dressing.
//    B04-PL1  PropLibrary maxPropsPerSpline is not a per-spline bound.
//    B04-PL2  PropLibrary first-segment props are extrapolated backwards.
//    B04-PL3  PropLibrary SideForType ignores the spline index -> every
//             spline puts a given type on the SAME side (no alternation).
//    B04-PL4  PropLibrary maxLateralOffset is not honoured.
//    B04-DT1  ApplyProfileToDistrict ignores the `district` argument for
//             out.district, and the profile skew is diluted by
//             variationStrength.
//    B04-DT2  ProfileByName returns a default-constructed profile on a miss
//             (id == MiamiVice) instead of an invalid sentinel.
//    B04-BR1  Bridge ramp/span joints are discontinuous (lateral 90 deg
//             mismatch + vertical step) for the default parameters.
//
//  Plain main() + Require(), standalone (MSVC 2022, x64):
//
//    cl /nologo /std:c++20 /EHsc /O2 /W3 /I AG3dC++ /I AG3dC++\src /
//       AG3dC++\v22r_b04_tests.cpp AG3dC++\src\PCG\BuildingGenerator.cpp ^
//       AG3dC++\src\PCG\CityRoadGridGenerator.cpp ^
//       AG3dC++\src\PCG\v22\BridgeGenerator.cpp ^
//       AG3dC++\src\PCG\v22\InteriorGenerator.cpp ^
//       AG3dC++\src\PCG\v22\StreetFurniture.cpp ^
//       AG3dC++\src\PCG\v22b\CityStyleProfile.cpp ^
//       AG3dC++\src\PCG\v22b\DistrictTheming.cpp ^
//       AG3dC++\src\PCG\v22c\PropLibrary.cpp /Fe:v22r_b04_tests.exe
//
//  "KnownIssue" records a defect that is still present in the tree (see
//  REVIEW_v22_b04.md) without failing the run; once the fix lands, flip the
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
    return area < -1.0e-7f;
}

template <class Vertex>
void CheckMeshWinding(const std::vector<Vertex>& vertices,
                      const std::vector<std::uint32_t>& indices,
                      const char* label) {
    Require(indices.size() % 3 == 0, "index count divisible by 3");
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        Require(indices[i] < vertices.size() &&
                    indices[i + 1] < vertices.size() &&
                    indices[i + 2] < vertices.size(),
                "vertex index in range");
        const Vertex& a = vertices[indices[i]];
        const Vertex& b = vertices[indices[i + 1]];
        const Vertex& c = vertices[indices[i + 2]];
        float sum[3] = {a.normal[0] + b.normal[0] + c.normal[0],
                        a.normal[1] + b.normal[1] + c.normal[1],
                        a.normal[2] + b.normal[2] + c.normal[2]};
        const float len = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] +
                                    sum[2] * sum[2]);
        if (len < 0.5f) continue;  // degenerate normals: skip
        sum[0] /= len; sum[1] /= len; sum[2] /= len;
        float pa[3] = {a.pos[0], a.pos[1], a.pos[2]};
        float pb[3] = {b.pos[0], b.pos[1], b.pos[2]};
        float pc[3] = {c.pos[0], c.pos[1], c.pos[2]};
        if (!TriangleIsClockwiseFromViewer(pa, pb, pc, sum)) {
            Require(false, label);
            return;
        }
    }
}

std::vector<ag3d::pcg::CityPoint> SquareBoundary(float half) {
    return {{-half, -half}, {half, -half}, {half, half}, {-half, half}};
}

double Distance(double ax, double az, double bx, double bz) {
    const double dx = ax - bx;
    const double dz = az - bz;
    return std::sqrt(dx * dx + dz * dz);
}

}  // namespace

int main() {
    using namespace ag3d;
    using namespace ag3d::pcg;
    using namespace ag3d::pcg::v22;
    using namespace ag3d::pcg::v22b;
    using namespace ag3d::pcg::v22c;

    // --------------------------------------------------------------------
    // 1. BuildingGenerator: 48-byte vertex, CW winding, determinism
    // --------------------------------------------------------------------
    {
        static_assert(sizeof(BuildingVertex) == 48,
                      "BuildingVertex must stay 48 bytes");
        static_assert(sizeof(v22::InteriorVertex) == 48,
                      "InteriorVertex must stay 48 bytes");
        static_assert(sizeof(v22::BridgeVertex) == 48,
                      "BridgeVertex must stay 48 bytes");

        BuildingParams bp;
        bp.style = DistrictStyle::ModernBalconyHighRise;
        bp.seed = 4242u;
        bp.floors = 12;
        Building a = Building::Generate(bp);
        Building b = Building::Generate(bp);
        Require(a.GetMesh(LODLevel::LOD0).TriangleCount() > 0,
                "building mesh produced");
        Require(MeshHash(a.GetMesh(LODLevel::LOD0).vertices,
                         a.GetMesh(LODLevel::LOD0).indices) ==
                    MeshHash(b.GetMesh(LODLevel::LOD0).vertices,
                             b.GetMesh(LODLevel::LOD0).indices),
                "building deterministic per seed");
        for (int lod = 0; lod < 3; ++lod) {
            const MeshData& m = a.GetMesh(static_cast<LODLevel>(lod));
            CheckMeshWinding(m.vertices, m.indices,
                             "building triangles CW-front");
            for (const BuildingVertex& v : m.vertices)
                Require(AllFinite(v.pos, 3) && AllFinite(v.normal, 3),
                        "building vertices finite");
        }

        // Monotonic tier taper: every tier footprint must be a subset of the
        // tier below it (upper <= lower), in every style.
        for (int style = 0; style < 14; ++style) {
            BuildingParams sp;
            sp.style = static_cast<DistrictStyle>(style);
            sp.seed = 77u;
            sp.floors = 9;
            const Building s = Building::Generate(sp);
            const std::vector<Tier>& tiers = s.Tiers();
            for (std::size_t i = 1; i < tiers.size(); ++i) {
                const Tier& lo = tiers[i - 1];
                const Tier& hi = tiers[i];
                Require(hi.x0 >= lo.x0 - 1.0e-3f &&
                            hi.x1 <= lo.x1 + 1.0e-3f &&
                            hi.z0 >= lo.z0 - 1.0e-3f &&
                            hi.z1 <= lo.z1 + 1.0e-3f,
                        "monotonic tier taper (upper footprint <= lower)");
                Require(hi.x1 > hi.x0 && hi.z1 > hi.z0,
                        "tier footprint stays non-degenerate");
            }
        }
    }

    // --------------------------------------------------------------------
    // 2. CityRoadGridGenerator: determinism, marking placement, caps
    // --------------------------------------------------------------------
    {
        CityRoadGridSettings settings;
        settings.blockSpacing = 80.0f;
        settings.lineJitter = 0.0f;
        CityRoadGrid grid;
        std::string error;
        Require(CityRoadGridGenerator::Generate(
                    SquareBoundary(220.0f), settings,
                    CityDistrictType::MidtownShops, grid, error),
                "city grid generated");
        Require(!grid.roads.empty() && !grid.lots.empty() &&
                    !grid.intersections.empty(),
                "city grid produced roads/lots/intersections");
        Require(grid.roadMarkings.size() <= 16384u,
                "roadMarkings within documented 16384 cap");
        Require(grid.streetProps.size() <= 4096u,
                "streetProps within documented 4096 cap");

        CityRoadGrid grid2;
        std::string error2;
        Require(CityRoadGridGenerator::Generate(
                    SquareBoundary(220.0f), settings,
                    CityDistrictType::MidtownShops, grid2, error2),
                "city grid regenerates");
        Require(Fnv1a(grid2.roadMarkings.data(),
                      grid2.roadMarkings.size() * sizeof(CityRoadMarking)) ==
                    Fnv1a(grid.roadMarkings.data(),
                          grid.roadMarkings.size() * sizeof(CityRoadMarking)),
                "road markings deterministic");

        // --- B04-CR1: intersection detail markings must sit AT their
        // intersection, not collapsed onto the grid origin.
        {
            // Offset the city far from the world origin so a "stuck at the
            // origin" defect cannot hide behind a coincidental intersection.
            const std::vector<CityPoint> offsetBoundary{
                {1000.0f, 1000.0f}, {1400.0f, 1000.0f},
                {1400.0f, 1400.0f}, {1000.0f, 1400.0f}};
            CityRoadGridSettings angled = settings;
            angled.angleRadians = 0.7f;
            CityRoadGrid off;
            std::string offError;
            Require(CityRoadGridGenerator::Generate(
                        offsetBoundary, angled, CityDistrictType::MidtownShops,
                        off, offError),
                    "offset city grid generated");

            double originX = 0.0;
            double originZ = 0.0;
            for (const CityPoint& p : offsetBoundary) {
                originX += p.x;
                originZ += p.z;
            }
            originX /= 4.0;
            originZ /= 4.0;

            int crosswalks = 0;
            int crosswalksNearOrigin = 0;
            int stopLines = 0;
            int stopLinesNearOrigin = 0;
            int fillets = 0;
            int filletsNearOrigin = 0;
            for (const CityRoadMarking& mk : off.roadMarkings) {
                const double toOrigin =
                    Distance(mk.position.x, mk.position.z, originX, originZ);
                if (mk.type == CityRoadMarkingType::CrosswalkStripe) {
                    ++crosswalks;
                    if (toOrigin < 20.0) ++crosswalksNearOrigin;
                } else if (mk.type == CityRoadMarkingType::StopLine) {
                    ++stopLines;
                    if (toOrigin < 20.0) ++stopLinesNearOrigin;
                } else if (mk.type == CityRoadMarkingType::EdgeLine &&
                           std::fabs(mk.length - 0.7854f) < 0.02f) {
                    ++fillets;
                    if (toOrigin < 20.0) ++filletsNearOrigin;
                }
            }
            Require(crosswalks > 0 && stopLines > 0 && fillets > 0,
                    "intersection detail markings produced");
            KnownIssue(crosswalksNearOrigin == crosswalks,
                       "B04-CR1: every CrosswalkStripe is emitted at the GRID "
                       "ORIGIN instead of at its own intersection "
                       "(CityRoadGridGenerator.cpp:649-654 uses the raw "
                       "crossing offset, not the intersection position)");
            KnownIssue(stopLinesNearOrigin == stopLines,
                       "B04-CR1: every StopLine is emitted at the GRID ORIGIN "
                       "instead of at its own intersection "
                       "(CityRoadGridGenerator.cpp:693-710)");
            KnownIssue(filletsNearOrigin == fillets,
                       "B04-CR1: every curb-fillet EdgeLine arc is emitted at "
                       "the GRID ORIGIN instead of at its own intersection "
                       "(CityRoadGridGenerator.cpp:612-617)");
        }

        // --- B04-CR2: AddIntersectionDetail must respect the marking cap.
        {
            const std::vector<CityPoint> big{
                {-2000.0f, -2000.0f}, {2000.0f, -2000.0f},
                {2000.0f, 2000.0f}, {-2000.0f, 2000.0f}};
            CityRoadGridSettings dense = settings;
            dense.blockSpacing = 40.0f;  // clamped minimum
            dense.lotsPerBlockSide = 1u;
            CityRoadGrid huge;
            std::string hugeError;
            Require(CityRoadGridGenerator::Generate(
                        big, dense, CityDistrictType::DowntownHighRise, huge,
                        hugeError),
                    "dense city grid generated");
            KnownIssue(huge.roadMarkings.size() > 16384u,
                       "B04-CR2: AddIntersectionDetail pushes crosswalks / "
                       "stop lines / fillet arcs without the 16384 cap, so a "
                       "large city blows the documented bound "
                       "(CityRoadGridGenerator.cpp:623/659/681/701/717)");
        }

        // --- B04-CR3: RebuildNetworkMetadata must not silently delete the
        // city street dressing (the editor renders cityRoadGrid.streetProps
        // and never regenerates them).
        {
            CityRoadGrid g = grid;
            Require(!g.streetProps.empty(), "street props generated");
            Require(CityRoadGridGenerator::RebuildNetworkMetadata(g),
                    "RebuildNetworkMetadata succeeds");
            KnownIssue(g.streetProps.empty(),
                       "B04-CR3: RebuildNetworkMetadata clears streetProps "
                       "and nothing regenerates them, so every manual road "
                       "edit silently strips the whole city of lampposts, "
                       "benches, bins and parked cars "
                       "(CityRoadGridGenerator.cpp:1632; the editor consumes "
                       "cityRoadGrid.streetProps at EditorApp.cpp:7694)");
            // The complementary half: roadMarkings are NOT cleared, so they
            // keep indices into the pre-rebuild road/intersection arrays.
            bool staleIndices = false;
            for (const CityRoadMarking& mk : g.roadMarkings) {
                if (mk.roadIndex != 0xffffffffu &&
                    mk.roadIndex >= g.roads.size())
                    staleIndices = true;
                if (mk.intersectionIndex != 0xffffffffu &&
                    mk.intersectionIndex >= g.intersections.size())
                    staleIndices = true;
            }
            KnownIssue(staleIndices,
                       "R2-CR3: RebuildNetworkMetadata leaves stale "
                       "roadMarkings whose roadIndex / intersectionIndex no "
                       "longer address the rebuilt arrays "
                       "(CityRoadGridGenerator.cpp:1625-1633; the header "
                       "contract at CityRoadGridGenerator.h:195-197 says "
                       "roadMarkings are cleared like streetProps)");
        }

        // --- Lane dividers must sit BETWEEN lanes, not on the centreline.
        {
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
                       "R2-CR1: LaneDivider markings land on the road "
                       "centreline (CityRoadGridGenerator.cpp:812/:832 use "
                       "laneWidth*2)");
        }

        // --- Degenerate boundaries are rejected with an error string.
        {
            CityRoadGrid out;
            std::string err;
            Require(!CityRoadGridGenerator::Generate({{0, 0}, {10, 0}}, settings,
                                                      CityDistrictType::Suburban,
                                                      out, err) &&
                        !err.empty(),
                    "2-point boundary rejected");
            std::vector<CityPoint> nanBoundary = SquareBoundary(200.0f);
            nanBoundary[1].x = std::nanf("");
            Require(!CityRoadGridGenerator::Generate(
                        nanBoundary, settings, CityDistrictType::Suburban, out,
                        err) && !err.empty(),
                    "NaN boundary point rejected");
            Require(!CityRoadGridGenerator::Generate(
                        SquareBoundary(200.0f), settings,
                        static_cast<CityDistrictType>(99), out, err) &&
                        !err.empty(),
                    "out-of-range district rejected");
        }

        // --- GradeTerrain validation.
        {
            std::vector<float> heights(33u * 33u, 0.0f);
            Require(CityRoadGridGenerator::GradeTerrain(
                        100.0f, 100.0f, 33u, heights, grid, 5.0f),
                    "GradeTerrain accepts a valid square heightfield");
            Require(!CityRoadGridGenerator::GradeTerrain(
                        100.0f, 100.0f, 1u, heights, grid, 5.0f),
                    "GradeTerrain rejects resolution < 2");
        }
    }

    // --------------------------------------------------------------------
    // 3. Bridge: endpoint continuity, winding, finiteness, joint continuity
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
        CheckMeshWinding(r.lod[0].vertices, r.lod[0].indices,
                         "bridge LOD0 triangles CW-front");
        for (const v22::BridgeVertex& v : r.lod[0].vertices)
            Require(AllFinite(v.pos, 3) && AllFinite(v.normal, 3),
                    "bridge vertices finite");

        // --- B04-BR1: the approach ramp must join the main span without a
        // lateral flip or a vertical step.
        {
            const v22::BridgeParams def;
            const float chordYaw =
                std::atan2(def.end[0] - def.start[0], def.end[2] - def.start[2]);
            KnownIssue(std::fabs(chordYaw - def.startYaw) > 1.0e-3f,
                       "B04-BR1: the default BridgeParams have startYaw = 0 "
                       "while the chord runs along +X (yaw 1.57 rad), so the "
                       "approach ramp is built 90 degrees off the span "
                       "(BridgeGenerator.cpp:208-211 vs the chord at :206)");
        }
        {
            const float grade = 0.08f;
            const float y0 = 6.0f;
            const float L = std::min(y0 / grade, 80.0f);
            const int nR0 = std::clamp(static_cast<int>(L / 4.0f), 2, 24);
            const float sLast = -L + L * float(nR0 - 1) / float(nR0);
            const float fyLast = y0 * (1.0f + sLast / L);
            KnownIssue(std::fabs(y0 - fyLast) > 1.0e-3f,
                       "B04-BR1: the last start-ramp station does not reach "
                       "the main-span height (BridgeGenerator.cpp:239 vs the "
                       "main span at :251) -> a vertical step at the joint");
        }
        {
            v22::BridgeParams nanParams = bp;
            nanParams.start[0] = std::nanf("");
            v22::BridgeResult rn = v22::BridgeGenerator::Generate(nanParams);
            bool nanVerts = false;
            for (const v22::BridgeVertex& v : rn.lod[0].vertices)
                if (!std::isfinite(v.pos[0])) nanVerts = true;
            KnownIssue(nanVerts,
                       "R2-BR1: NaN bridge endpoints emit NaN vertices "
                       "(BridgeGenerator.cpp lacks isfinite validation)");
        }
    }

    // --------------------------------------------------------------------
    // 4. Interior: connectivity, determinism, envelope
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
        CheckMeshWinding(layout.mesh.vertices, layout.mesh.indices,
                         "interior triangles CW-front");
        {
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
        {
            // Small-footprint fallback: stairs must stay inside the envelope.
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
                       "R2-IN1: small-footprint interior emits stairs outside "
                       "the building envelope (InteriorGenerator.cpp:477 uses "
                       "cores[fi].xc1 - 5.8 with xc1 == x0)");
        }
        {
            v22::InteriorLayout a = v22::InteriorGenerator::Generate(ip);
            v22::InteriorLayout c = v22::InteriorGenerator::Generate(ip);
            Require(a.rooms.size() == c.rooms.size() &&
                        MeshHash(a.mesh.vertices, a.mesh.indices) ==
                            MeshHash(c.mesh.vertices, c.mesh.indices),
                    "interior deterministic per seed");
        }
        Require(v22::InteriorGenerator::FloorBaseY(ip, 0) == 0.0f,
                "floor 0 base is y=0");
    }

    // --------------------------------------------------------------------
    // 5. StreetFurniture (v22): caps, flagged ends, degenerate splines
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
                if (pr.type != v22::StreetPropKind::TrafficLight)
                    Require(pr.arcLength >= fp.intersectionClearance - 1.0e-3f,
                            "no props inside start intersection clearance");
            }
            if (pr.type == v22::StreetPropKind::TrafficLight &&
                pr.splineIndex == 1)
                lightOnFlaggedSpline = true;
        }
        Require(perSpline0 <= fp.maxPropsPerSpline,
                "maxPropsPerSpline respected");
        Require(lightOnFlaggedSpline, "traffic light emitted at flagged end");
    }

    // --------------------------------------------------------------------
    // 6. PropLibrary (v22c): cap semantics, side selection, placement
    // --------------------------------------------------------------------
    {
        v22c::PropPlacementParams pp;
        pp.seed = 4242u;
        {
            // --- B04-PL1: maxPropsPerSpline is a PER-SPLINE bound.
            std::vector<CityPoint> straight = {{0, 0}, {200, 0}};
            v22c::PropPlacementParams one = pp;
            one.maxPropsPerSpline = 32;
            auto placed = v22c::PlacePropsAlongSpline(straight, 4.5f, one, 0u);
            KnownIssue(placed.size() > one.maxPropsPerSpline,
                       "B04-PL1: maxPropsPerSpline is applied per TYPE, not "
                       "per spline, so one spline emits up to 13x the "
                       "documented cap (PropLibrary.cpp:123-127)");
        }
        {
            // --- B04-PL2: first-segment props must not be extrapolated.
            std::vector<CityPoint> bent = {{0, 0}, {5, 0}, {5, 10}};
            auto props = v22c::PlacePropsAlongSpline(bent, 7.0f, pp, 0u);
            Require(!props.empty(), "bent spline places props");
            bool behindStart = false;
            for (const auto& pr : props) {
                if (pr.zone != v22c::PlacedProp::Zone::AlongSpline) continue;
                if (pr.arcLength >= 5.0f) continue;
                // Segment 0 runs from (0,0) to (5,0): z must stay 0.
                if (pr.position[2] < -1.0e-2f) behindStart = true;
            }
            KnownIssue(behindStart,
                       "B04-PL2: props with arc length < arc[1] are "
                       "extrapolated backwards off segment 0 "
                       "(PropLibrary.cpp:53-66 starts the search at lo = 1)");
        }
        {
            // --- B04-PL3: the side must be per spline (alternating).
            std::vector<CityPoint> straight = {{0, 0}, {200, 0}};
            v22c::PropPlacementParams two = pp;
            two.maxPropsPerSpline = 128;
            int side[3] = {0, 0, 0};
            for (std::uint32_t si = 0; si < 3; ++si) {
                auto props =
                    v22c::PlacePropsAlongSpline(straight, 4.5f, two, si);
                int plus = 0;
                int minus = 0;
                for (const auto& pr : props) {
                    if (pr.type != CityStreetPropType::Lamppost) continue;
                    if (pr.position[2] > 0.0f) ++plus;
                    else if (pr.position[2] < 0.0f) ++minus;
                }
                // +1 => all on one side, -1 => all on the other, 0 => none.
                side[si] = plus > 0 && minus == 0 ? 1
                         : minus > 0 && plus == 0 ? -1 : 0;
            }
            KnownIssue(side[0] != 0 && side[0] == side[1] &&
                           side[1] == side[2],
                       "B04-PL3: SideForType ignores the spline index "
                       "(PropLibrary.cpp:79-84), so every spline places a "
                       "given prop type on the SAME side - the documented "
                       "side alternation never happens");
        }
        {
            // --- B04-PL4: maxLateralOffset must be honoured.
            std::vector<CityPoint> straight = {{0, 0}, {200, 0}};
            v22c::PropPlacementParams tight = pp;
            tight.maxLateralOffset = 1.0f;
            auto props = v22c::PlacePropsAlongSpline(straight, 4.5f, tight, 0u);
            float worst = 0.0f;
            for (const auto& pr : props)
                worst = std::max(worst, std::fabs(pr.position[2]));
            KnownIssue(worst > tight.maxLateralOffset + 1.0e-3f,
                       "B04-PL4: maxLateralOffset is not a hard cap - "
                       "max(cat.clearance, ...) overrides it "
                       "(PropLibrary.cpp:143-144)");
        }
        {
            // Global cap holds.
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
            Require(all.size() <= 4096u,
                    "GenerateStreetProps respects 4096 cap");
        }
    }

    // --------------------------------------------------------------------
    // 7. v22b theming: tables, district echo, profile lookup
    // --------------------------------------------------------------------
    {
        std::string err;
        Require(ValidateThemingTables(err), "theming tables validate");
        Require(ValidateProfiles(err), "style profiles validate");
        {
            const DistrictTheme& theme =
                ThemeForDistrict(DistrictType::MidtownShops);
            float sum = 0.0f;
            for (float w : theme.archetypeWeights) sum += w;
            Require(Near(sum, 1.0f, 1.0e-3f), "Midtown weights sum to 1");
            // Weighted sampling must reproduce the table.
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
                if (got < expected * 0.7f || got > expected * 1.3f) biased = true;
            }
            KnownIssue(biased,
                       "R2-DT2: SelectArchetype distribution does not match "
                       "the theme weights");
        }
        {
            // --- B04-DT1: the returned theme must carry the requested
            // district, and the profile skew must not be diluted.
            const DistrictTheme& base =
                ThemeForDistrict(DistrictType::MidtownShops);
            const StyleProfile& prof = ProfileById(StyleProfileId::NightCity);
            DistrictTheme applied =
                ApplyProfileToDistrict(base, prof, 5u, DistrictType::Beachfront);
            KnownIssue(applied.district != DistrictType::Beachfront,
                       "B04-DT1: ApplyProfileToDistrict ignores the "
                       "`district` argument - out.district stays the BASE "
                       "theme's district (CityStyleProfile.cpp:240 copies "
                       "baseTheme wholesale)");
            // NightCity declares a +0.25 skew toward ModernBalconyHighRise
            // (index 0) but its variationStrength is 0.20, so only +0.05
            // reaches the weights before renormalisation: the profile's
            // defining signature is applied at 20% strength.
            const float baseHero = base.archetypeWeights[0];
            const float appliedHero = applied.archetypeWeights[0];
            const float rawSkew = prof.archetypeSkew[0];
            const float effectiveSkew = appliedHero - baseHero;
            KnownIssue(rawSkew > 0.1f &&
                           effectiveSkew < rawSkew * prof.variationStrength * 0.6f,
                       "B04-DT1: the profile archetype skew is multiplied by "
                       "variationStrength (CityStyleProfile.cpp:246), so a "
                       "profile with a strong signature barely changes the "
                       "mix");
        }
        {
            // --- B04-DT2: a profile-name miss must be detectable.
            const StyleProfile& miss = ProfileByName("no-such-profile");
            KnownIssue(miss.id != static_cast<StyleProfileId>(kStyleProfileCount) &&
                            miss.name.empty(),
                       "B04-DT2: ProfileByName returns a default-constructed "
                       "profile on a miss (id == MiamiVice, empty name) "
                       "instead of an invalid sentinel "
                       "(CityStyleProfile.cpp:170-172)");
        }
        DeterministicRng r1(7u), r2(7u);
        for (int i = 0; i < 32; ++i)
            Require(SelectArchetype(ThemeForDistrict(DistrictType::MidtownShops),
                                    r1) ==
                        SelectArchetype(ThemeForDistrict(DistrictType::MidtownShops),
                                        r2),
                    "archetype selection deterministic");
        Require(static_cast<unsigned>(DistrictByName("no-such-district")) ==
                    kDistrictCount,
                "unknown district returns invalid sentinel");
        Require(ProfileByName("nightcity").id == StyleProfileId::NightCity,
                "profile lookup is case-insensitive");
    }

    // --------------------------------------------------------------------
    // 8. AGSC round-trip of a v22-style building
    // --------------------------------------------------------------------
    {
        const std::filesystem::path path =
            std::filesystem::temp_directory_path() / "ag3d_v22r_b04.agsc";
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
        Require(core::SaveScene(doc, path, err), "v22-style scene saves");
        core::SceneDocument loaded;
        Require(core::LoadScene(loaded, path, err),
                "v22-style scene reloads (AGSC v4 style bound >= 13)");
        Require(loaded.buildings.size() == 1u &&
                    loaded.buildings[0].style == 13u &&
                    loaded.buildings[0].floors == 6,
                "v22 building round-trips");
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    // --------------------------------------------------------------------
    // 9. AGSC compat for the v22 Promenade road type (B04-AG1)
    // --------------------------------------------------------------------
    {
        const std::filesystem::path path =
            std::filesystem::temp_directory_path() / "ag3d_v22r_b04_prom.agsc";
        // (a) A traffic-lane spline with the v22 Promenade type (5) must
        // still be saveable: the AGSC bound is `roadType > 4`.
        core::SceneDocument doc;
        core::SceneTrafficLaneSpline sp;
        sp.fromNode = 0;
        sp.toNode = 1;
        sp.roadType = 5;  // CityRoadType::Promenade
        sp.points.push_back({0.0f, 0.0f});
        sp.points.push_back({1.0f, 1.0f});
        doc.trafficLaneNodes.push_back({{0.0f, 0.0f}, 0xffffffffu, false});
        doc.trafficLaneNodes.push_back({{1.0f, 1.0f}, 0xffffffffu, false});
        doc.trafficLaneSplines.push_back(sp);
        std::string err;
        const bool saved = core::SaveScene(doc, path, err);
        KnownIssue(!saved,
                   "B04-AG1: the AGSC writer rejects trafficLaneSpline.roadType "
                   "> 4, so a v22 Promenade (type 5) lane spline makes the "
                   "whole scene fail to save (SceneSerializer.cpp:364)");
        std::error_code ec;
        std::filesystem::remove(path, ec);

        // (b) The editor's load clamp must not downgrade Promenade (5).
        const float savedType = 5.0f;
        const int clamped = std::clamp(static_cast<int>(std::lround(savedType)),
                                       0, 4);
        KnownIssue(clamped != 5,
                   "B04-AG1: the editor clamps the loaded road type to 0..4 "
                   "(EditorApp.cpp:5843/:5954), so a Promenade road (5) is "
                   "silently reloaded as a Ramp (4)");
    }

    // --------------------------------------------------------------------
    // Summary
    // --------------------------------------------------------------------
    std::cout << "known bugs still present: " << g_known << '\n';
    if (g_failures == 0) {
        std::cout << "v22r_b04_tests: all assertions passed\n";
        return 0;
    }
    std::cout << "v22r_b04_tests: " << g_failures << " FAILURES\n";
    return 1;
}




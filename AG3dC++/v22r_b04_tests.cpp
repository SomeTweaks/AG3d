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

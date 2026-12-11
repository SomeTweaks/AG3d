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
using ag3d::pcg::CityPoint;
using ag3d::pcg::CityRoadGrid;
using ag3d::pcg::CityRoadGridGenerator;
using ag3d::pcg::CityRoadGridSettings;
using ag3d::pcg::CityRoadMarking;
using ag3d::pcg::CityRoadMarkingType;
using ag3d::pcg::CityStreetProp;
using ag3d::pcg::CityStreetPropType;
using ag3d::pcg::CityDistrictType;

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
void ValidateMesh(const Mesh& mesh, const char* tag, int& badWinding, int& badFinite,
                  int& badIndex) {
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
    (void)tag;
}

// A square city centred on the world origin.
std::vector<CityPoint> SquareBoundary(float half) {
    return {{-half, -half}, {half, -half}, {half, half}, {-half, half}};
}

const ag3d::pcg::v22b::DistrictStyle kNoStyleUnused = ag3d::pcg::v22b::DistrictStyle::Concrete;

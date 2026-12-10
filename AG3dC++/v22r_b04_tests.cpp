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

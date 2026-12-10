// =============================================================================
// v22r_j02_tests.cpp
//
// AG3D v22 - audit round "j02" regression guards.
//
// Scope of the audit: src\ (AI, World, Environment, Camera, Gameplay,
// Pathfinding, Assets, Core serializers) + src\Editor\ (EditorApp.cpp,
// EditorMain.cpp), cross-checked against Release\dumps\dump1..3.txt.
//
// Each test is a standalone model of the engine logic that the audit flagged:
// the engine headers are deliberately not included so the file builds with a
// plain `g++ -std=c++20 -O2 -Wall -Wextra` (same convention as
// v22r_c20_tests.cpp / v22r_h02_tests.cpp).
//
//  * Checks that PASS  = controls and guards for the proposed fixes.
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
// ParseOBJ pushes `vi[i] - 1` with no validation against verts.size(), so
// `f 1 2 5` on a two-vertex file yields {0, 1, 4}.
// -----------------------------------------------------------------------------
void TestObjFaceIndexBounds() {
    const std::size_t vertexCount = 2;   // "v 0 0 0", "v 1 0 0"
    const int face[3] = {1, 2, 5};       // "f 1 2 5"
    std::vector<std::uint32_t> indices;
    for (int i = 0; i < 3; ++i)
        indices.push_back(static_cast<std::uint32_t>(face[i] - 1));

    const std::size_t outOfRange = static_cast<std::size_t>(std::count_if(
        indices.begin(), indices.end(),
        [&](std::uint32_t idx) { return idx >= vertexCount; }));
    Check(outOfRange == 1u,
          "J02-01 model: the current parser emits 1 out-of-range index");

    Check(outOfRange == 0u,
          "KNOWN DEFECT (J02-01): ParseOBJ must reject out-of-range face indices");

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
          "J02-02 model: a negative count becomes a huge size_t");
    Check(modelResize(4) == 4u,
          "J02-02 control: a positive count survives unchanged");
    Check(modelResize(-1) <= 4096u,
          "KNOWN DEFECT (J02-02): LoadAGMAT must range-check the entry count");
}
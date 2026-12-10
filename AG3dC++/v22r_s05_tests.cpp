// v22r_s05_tests.cpp — Editor round 9 (s05) regression tests.
//
// Scope: src/Editor/** (wheel slicing surface).
// Renderer-free (no D3D12 device): compiles against WheelSlicer.h only.
// NOTE: WheelSlicer.cpp does not compile as shipped (broken for-loop at
// src/Editor/Tools/WheelSlicer.cpp:302 and a missing #include <string> in
// WheelSlicer.h:7). Those are documented in REVIEW_v22_s05.md; this test
// covers the header-inline ClassifyPointCylinder and the header's
// self-containment when <string> is preloaded.
//
// Build (cl / g++):
//   g++ -std=c++17 -O2 -Wall -Wextra v22r_s05_tests.cpp -o v22r_s05_tests.exe

#include <string>  // preload so WheelSlicer.h (missing <string>) compiles standalone
#include "src/Editor/Tools/WheelSlicer.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    } else {
        std::printf("ok: %s\n", message);
    }
}

// Y-up cylinder helper (ClassifyPointCylinder clamps along-axis to [-h, +h]).
ag3d::editor::tools::CylinderSlice MakeCyl(Vector3 center, Vector3 axis,
                                           float radius, float height,
                                           uint32_t id) {
    ag3d::editor::tools::CylinderSlice c;
    c.center = center;
    c.axis = axis;
    c.radius = radius;
    c.height = height;
    c.id = id;
    return c;
}

void TestClassifyYUpCylinder() {
    // radius 1, half-height 1, centered at origin, Y-up.
    auto cyl = MakeCyl({0, 0, 0}, {0, 1, 0}, 1.0f, 1.0f, 0);

    Check(ag3d::editor::tools::ClassifyPointCylinder({0, 0, 0}, cyl) == 1,
          "cylinder center is inside");
    Check(ag3d::editor::tools::ClassifyPointCylinder({0.5f, 0, 0}, cyl) == 1,
          "inside radius is inside");
    Check(ag3d::editor::tools::ClassifyPointCylinder({0, 0.5f, 0}, cyl) == 1,
          "inside half-height is inside");
    Check(ag3d::editor::tools::ClassifyPointCylinder({2, 0, 0}, cyl) == -1,
          "outside radius is outside");
    Check(ag3d::editor::tools::ClassifyPointCylinder({0, 2, 0}, cyl) == -1,
          "above half-height is outside");
    Check(ag3d::editor::tools::ClassifyPointCylinder({0, -2, 0}, cyl) == -1,
          "below half-height is outside");
    Check(ag3d::editor::tools::ClassifyPointCylinder({1, 0, 0}, cyl) == 0,
          "on side surface is on-surface");
    Check(ag3d::editor::tools::ClassifyPointCylinder({1, 1, 0}, cyl) == 0,
          "on top-cap rim is on-surface");
    Check(ag3d::editor::tools::ClassifyPointCylinder({0, 0, 1}, cyl) == 0,
          "on side surface (Z) is on-surface");
}

void TestClassifyAxisVariants() {
    // Non-unit axis must be Normalized inside ClassifyPointCylinder.
    auto cylX = MakeCyl({0, 0, 0}, {2, 0, 0}, 1.0f, 1.0f, 1); // X-up, non-unit
    Check(ag3d::editor::tools::ClassifyPointCylinder({0, 0.5f, 0}, cylX) == 1,
          "non-unit X axis: point inside is inside");
    Check(ag3d::editor::tools::ClassifyPointCylinder({0, 2, 0}, cylX) == -1,
          "non-unit X axis: outside radius is outside");

    // Zero-radius cylinder: only the exact axis line classifies as surface.
    auto cylZero = MakeCyl({0, 0, 0}, {0, 1, 0}, 0.0f, 1.0f, 2);
    Check(ag3d::editor::tools::ClassifyPointCylinder({0, 0, 0}, cylZero) == 0,
          "zero-radius: axis point is on-surface");
    Check(ag3d::editor::tools::ClassifyPointCylinder({0.001f, 0, 0}, cylZero) == -1,
          "zero-radius: off-axis point is outside");
}

void TestHeaderSelfContained() {
    // If WheelSlicer.h were missing <string>, std::string below fails to name
    // a type. Preloading <string> in this test works around it; the source
    // header itself should include <string>.
    ag3d::editor::tools::CylinderSlice c;
    c.vehicle_name = "probe";
    Check(c.vehicle_name == "probe", "std::string member usable (header needs <string>)");
}

} // namespace

int main() {
    TestHeaderSelfContained();
    TestClassifyYUpCylinder();
    TestClassifyAxisVariants();

    if (g_failures == 0) {
        std::printf("All v22r_s05 tests passed.\n");
        return 0;
    }
    std::printf("%d v22r_s05 test(s) failed.\n", g_failures);
    return 1;
}

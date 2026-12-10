// v22r_s05_tests.cpp — Editor round 9 (s05) regression tests.
//
// Scope: src/Editor/** (wheel slicing surface).
// Renderer-free (no D3D12 device): compiles against WheelSlicer.h only.
//
// NOTE on source state:
//   * WheelSlicer.h:7  — missing #include <string> (uses std::string).
//   * WheelSlicer.cpp:302 — broken `for (std::size_t existing : /* comment */)`
//     so the .cpp does not compile; SliceVehicleByCylinders / ClassifyPointCylinder
//     cannot be called from this translation unit.
//   These are documented in REVIEW_v22_s05.md. This test verifies the header
//   is self-contained (with <string> preloaded) and that the declared API
//   surface exists. It deliberately does NOT link WheelSlicer.cpp.
//
// Build (cl / g++):
//   g++ -std=c++17 -O2 -Wall -Wextra v22r_s05_tests.cpp -o v22r_s05_tests.exe

#include <string>  // preload so WheelSlicer.h (missing <string>) compiles standalone
#include "src/Editor/Tools/WheelSlicer.h"

#include <cstdint>
#include <cstdio>
#include <type_traits>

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

// Compile-time reflection: confirm the header exposes the documented structs
// and members (vehicle_name lives on WheelSlicingResult, not CylinderSlice).
static_assert(std::is_aggregate_v<ag3d::editor::tools::CylinderSlice>,
              "CylinderSlice should be an aggregate");
static_assert(std::is_aggregate_v<ag3d::editor::tools::SlicedWheel>,
              "SlicedWheel should be an aggregate");
static_assert(std::is_aggregate_v<ag3d::editor::tools::WheelSlicingResult>,
              "WheelSlicingResult should be an aggregate");

void TestHeaderSelfContained() {
    // WheelSlicer.h uses std::string but does not #include <string>. This test
    // preloads <string>; a clean header should not require callers to do so.
    ag3d::editor::tools::CylinderSlice cyl{};
    cyl.center = {0.0f, 0.0f, 0.0f};
    cyl.axis = {0.0f, 1.0f, 0.0f};
    cyl.radius = 1.0f;
    cyl.height = 0.5f;
    cyl.id = 7u;
    Check(cyl.radius == 1.0f && cyl.id == 7u, "CylinderSlice members writable");

    ag3d::editor::tools::SlicedWheel wheel{};
    wheel.radius = 2.0f;
    Check(wheel.radius == 2.0f, "SlicedWheel.radius member writable");

    ag3d::editor::tools::WheelSlicingResult result{};
    result.vehicle_name = "probe";
    Check(result.vehicle_name == "probe",
          "WheelSlicingResult.vehicle_name member writable (needs <string>)");
    Check(result.wheels[0].vertices.empty(), "wheels[0] default-constructs");
}

void TestApiDeclarationsVisible() {
    // The header must declare SliceVehicleByCylinders and
    // ComputeSuspensionAttachmentPoint (address taken, not called — the .cpp
    // does not compile). If the declarations vanished, these lines fail to
    // compile, which is the regression guard.
    using SliceFn = ag3d::editor::tools::WheelSlicingResult (*)(
        const std::vector<Vector3>&,
        const std::vector<uint32_t>&,
        const std::array<ag3d::editor::tools::CylinderSlice, 4>&,
        const std::string&);
    using AttachFn = Vector3 (*)(
        const ag3d::editor::tools::CylinderSlice&, const Vector3&);

    SliceFn sliceFn = &ag3d::editor::tools::SliceVehicleByCylinders;
    AttachFn attachFn = &ag3d::editor::tools::ComputeSuspensionAttachmentPoint;
    (void)sliceFn;
    (void)attachFn;
    Check(true, "SliceVehicleByCylinders and ComputeSuspensionAttachmentPoint declarations visible");
}

} // namespace

int main() {
    TestHeaderSelfContained();
    TestApiDeclarationsVisible();

    if (g_failures == 0) {
        std::printf("All v22r_s05 tests passed.\n");
        return 0;
    }
    std::printf("%d v22r_s05 test(s) failed.\n", g_failures);
    return 1;
}

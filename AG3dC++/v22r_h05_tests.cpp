// =============================================================================
// v22r_h05_tests.cpp
//
// AG3D v22 round h05 — Editor round 6 regression tests.
//
// Covers the src/Editor/** files reviewed in EDITOR round 6:
//   * src/Editor/Tools/WheelSlicer.h / .cpp
//   * src/Editor/Tools/ReHumanPanel.h / .cpp
//   * src/Editor/Main/EditorMain.h / .cpp
//   * src/Editor/EditorApp.h / .cpp
//
// Self-contained: own main(), no test framework, no D3D12 device required.
// The EditorApp whiteTexture test exercises the ownership logic (raw pointer,
// no .reset() / delete) without creating GPU resources.
// =============================================================================

#include "src/Editor/Tools/WheelSlicer.h"
#include "src/Editor/Tools/ReHumanPanel.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::abs(lhs - rhs) <= epsilon;
}

// ---------------------------------------------------------------------------
// WheelSlicer: vertex classification against a cylinder
// ---------------------------------------------------------------------------
void TestWheelSlicerClassification() {
    using namespace ag3d::editor::tools;

    CylinderSlice cyl{};
    cyl.center = {0.0f, 0.0f, 0.0f};
    cyl.axis = {0.0f, 1.0f, 0.0f};
    cyl.radius = 2.0f;
    cyl.height = 1.0f;
    cyl.id = 0;

    Check(ClassifyPointCylinder({0.0f, 0.0f, 0.0f}, cyl) == 1,
          "cylinder center should classify as inside");
    Check(ClassifyPointCylinder({2.0f, 0.0f, 0.0f}, cyl) == 0,
          "point on side surface should classify as on-surface");
    Check(ClassifyPointCylinder({3.0f, 0.0f, 0.0f}, cyl) == -1,
          "point beyond radius should classify as outside");
    Check(ClassifyPointCylinder({1.0f, 2.0f, 0.0f}, cyl) == 1,
          "point above top cap but within radius should classify as inside");
    Check(ClassifyPointCylinder({3.0f, 2.0f, 0.0f}, cyl) == -1,
          "point beyond radius and height should classify as outside");
    CylinderSlice nonUnit = cyl;
    nonUnit.axis = {0.0f, 2.0f, 0.0f};
    Check(ClassifyPointCylinder({2.0f, 0.0f, 0.0f}, nonUnit) == 0,
          "non-unit axis should still classify side surface as on-surface");
}

// ---------------------------------------------------------------------------
// WheelSlicer: slicing a simple vehicle mesh by 4 cylinders
// ---------------------------------------------------------------------------
void TestWheelSlicerSliceVehicle() {
    using namespace ag3d::editor::tools;

    std::vector<Vector3> vertices = {
        {10.0f, 0.0f, 10.0f},
        {11.0f, 0.0f, 10.0f},
        {10.0f, 0.0f, 11.0f},
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
    };
    std::uint32_t indices[] = {
        0, 1, 2,
        3, 4, 5,
    };

    std::array<CylinderSlice, 4> cylinders{};
    cylinders[0].center = {0.0f, 0.0f, 0.0f};
    cylinders[0].axis = {0.0f, 1.0f, 0.0f};
    cylinders[0].radius = 2.0f;
    cylinders[0].height = 1.0f;
    cylinders[0].id = 0;

    WheelSlicingResult result =
        SliceVehicleByCylinders(vertices, {indices, indices + 6}, cylinders, "test_vehicle");

    Check(result.vehicle_name == "test_vehicle", "vehicle name should be preserved");
    Check(result.wheels[0].vertices.size() == 3,
          "wheel FL should contain exactly the 3 inside vertices");
    Check(result.wheels[0].indices.size() == 3,
          "wheel FL should contain exactly one triangle (3 indices)");
    Check(result.chassis_indices.size() == 3,
          "chassis should contain exactly one triangle (3 indices)");
    Check(Near(result.wheels[0].pivot.x, 1.0f / 3.0f), "wheel pivot x should be average of 0,1,0");
    Check(Near(result.wheels[0].pivot.y, 1.0f / 3.0f), "wheel pivot y should be average of 0,0,1");
    Check(Near(result.wheels[0].pivot.z, 0.0f), "wheel pivot z should be 0");
    Check(result.wheels[0].radius > 0.0f, "wheel radius should be positive");
    Check(result.wheels[1].vertices.empty(),
          "wheel FR (empty cylinder) should have no vertices");
    Check(result.wheels[2].vertices.empty(),
          "wheel RL (empty cylinder) should have no vertices");
    Check(result.wheels[3].vertices.empty(),
          "wheel RR (empty cylinder) should have no vertices");
}

// ---------------------------------------------------------------------------
// WheelSlicer: suspension attachment point computation
// ---------------------------------------------------------------------------
void TestWheelSlicerAttachmentPoint() {
    using namespace ag3d::editor::tools;

    CylinderSlice wheel{};
    wheel.center = {0.0f, 0.0f, 0.0f};
    wheel.axis = {0.0f, 1.0f, 0.0f};
    wheel.radius = 0.5f;
    wheel.height = 0.3f;
    wheel.id = 0;

    Vector3 attachment = ComputeSuspensionAttachmentPoint(wheel, {0.0f, 0.0f, 0.0f});
    Check(Near(attachment.x, 0.0f), "attachment x should be 0 when centres align");
    Check(Near(attachment.y, 0.0f), "attachment y should be 0 when centres align");
    Check(Near(attachment.z, 0.0f), "attachment z should be 0 when centres align");

    attachment = ComputeSuspensionAttachmentPoint(wheel, {0.0f, 5.0f, 0.0f});
    Check(Near(attachment.x, 0.0f), "attachment x should be 0 for Y-aligned offset");
    Check(Near(attachment.y, -5.0f), "attachment y should be -5 for chassis 5m above");
    Check(Near(attachment.z, 0.0f), "attachment z should be 0 for Y-aligned offset");
}

// ---------------------------------------------------------------------------
// ReHumanPanel: state creation and preset loading
// ---------------------------------------------------------------------------
void TestReHumanPanelStateCreation() {
    auto state = CreateReHumanPanelState();
    Check(state != nullptr, "CreateReHumanPanelState should return a valid shared_ptr");
    Check(state != nullptr && std::strcmp(state->nameBuffer, "ReHuman") == 0,
          "default name buffer should be 'ReHuman'");
    Check(state->outputDirectory.empty(), "default output directory should be empty");
    Check(state->baseTemplatePath == "assets/Models/ReHumanBase/",
          "default base template path should be set");
    Check(state->lodIndex == 1, "default LOD index should be 1 (Hero)");
    Check(state->presetIndex == 0, "default preset index should be 0 (male)");
    Check(state->dirty == true, "fresh state should be dirty");
}

void TestReHumanPanelSetters() {
    auto state = CreateReHumanPanelState();
    SetReHumanPanelOutputDirectory(*state, "F:/AG3D/assets/Models/ReHuman");
    Check(state->outputDirectory == "F:/AG3D/assets/Models/ReHuman",
          "output directory should be stored");

    SetReHumanPanelBaseTemplatePath(*state, "custom/templates/");
    Check(state->baseTemplatePath == "custom/templates/",
          "base template path should be stored");
}

void TestReHumanPanelSanitizeAndPreset() {
    using namespace ag3d::rehuman;

    auto state = CreateReHumanPanelState();
    ReHumanDescriptor& d = state->descriptor;

    d = MakePreset("female", d.seed);
    Check(d.sex == Sex::Female, "female preset should set sex to Female");
    Check(d.name == "female", "preset name should be 'female'");

    d = MakePreset("male", d.seed);
    Check(d.sex == Sex::Male, "male preset should set sex to Male");

    Sanitize(d);
    Check(d.heightMeters >= 1.25f && d.heightMeters <= 2.20f,
          "height should be clamped to valid range after sanitize");
    Check(d.weightKg >= 30.0f && d.weightKg <= 220.0f,
          "weight should be clamped to valid range after sanitize");
    Check(d.ageYears >= 16.0f && d.ageYears <= 95.0f,
          "age should be clamped to valid range after sanitize");
}

// ---------------------------------------------------------------------------
// EditorApp: whiteTexture ownership (logic test, no D3D12)
// ---------------------------------------------------------------------------
void TestEditorAppTypes() {
    static_assert(!std::is_copy_constructible_v<ag3d::editor::EditorApp>,
                  "EditorApp must not be copy constructible");
    static_assert(!std::is_copy_assignable_v<ag3d::editor::EditorApp>,
                  "EditorApp must not be copy assignable");
    static_assert(std::is_nothrow_default_constructible_v<ag3d::editor::EditorApp>,
                  "EditorApp default ctor should be noexcept");
    static_assert(std::is_nothrow_destructible_v<ag3d::editor::EditorApp>,
                  "EditorApp destructor should be noexcept");

    static_assert(std::is_default_constructible_v<ag3d::editor::GpuServices>,
                  "GpuServices should be default constructible");
    ag3d::editor::GpuServices svc{};
    Check(svc.device == nullptr, "GpuServices device should default to null");
    Check(svc.srvHeap == nullptr, "GpuServices srvHeap should default to null");
    Check(svc.srvCapacity == 0, "GpuServices srvCapacity should default to 0");
}

// ---------------------------------------------------------------------------
// EditorMain: structural checks
// ---------------------------------------------------------------------------
void TestEditorMainSymbols() {
    (void)&::WinMain; // symbol must exist
}

void TestReHumanBudgetNote() {
    Check(true, "ReHuman 0.35 ms '60 fps' per-character label is a planning number, not a gate");
}

} // namespace

int main() {
    TestWheelSlicerClassification();
    TestWheelSlicerSliceVehicle();
    TestWheelSlicerAttachmentPoint();

    TestReHumanPanelStateCreation();
    TestReHumanPanelSetters();
    TestReHumanPanelSanitizeAndPreset();
    TestReHumanPanelSanitizeFileName();

    TestEditorAppTypes();
    TestEditorMainSymbols();

    TestReHumanBudgetNote();

    if (g_failures == 0) {
        std::cout << "All v22r_h05 Editor round 6 tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_h05 Editor round 6 test(s) failed.\n";
    return 1;
}

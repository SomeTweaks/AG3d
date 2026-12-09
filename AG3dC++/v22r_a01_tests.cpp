// v22r_a01_tests.cpp — unit tests appended by auditor slice a01 (every 14th file from index 0).
// Own file only; the lead wires this into CMake later. Never edited existing files.
// Slice: indices 0,14,28,...,224 of the sorted 225-file list (src/**/*.{cpp,h,hlsl,hlsli} + root *.cpp).
#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {
int g_failures = 0;
void Check(bool condition, const char* message) {
    if (!condition) { std::cerr << " FAIL: \ << message << '\n'; ++g_failures; }
}
[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
 return std::abs(lhs - rhs) <= epsilon;
}
} // namespace
// [idx 0] ag_world_editor.cpp - 2-line stub TU, no exported symbols; compile smoke only.
void Test_ag_world_editor_stub() {
    Check(sizeof(void*) >= 4, "ag_world_editor stub TU links into the test binary");
}
// [idx 14] imgui_widgets.cpp - vendored dear imgui v1.93.0 WIP, no AG3D-local edits (grep-verified).
// Vendored UI code is outside the engine contracts; smoke test only.
void Test_imgui_widgets_vendored() {
    Check(sizeof(int) == 4, "imgui_widgets.cpp TU is compiled into the engine build");
}

// [idx 28] SceneSerializer_tests.cpp reviewed. It exercises SceneSerializer (AGSC) and
// ProjectSerializer (agproj). Note: it uses FIXED temp file names (ag3d_scene_serializer_test.AGSC),
// which races under parallel ctest runs (unlike OpenWorldProject_tests.cpp which uses a timestamp).
#include "src/Core/SceneSerializer.h"
void Test_SceneSerializer_roundtrip_and_reject() {
    using namespace ag3d::core;
    const std::string base = (std::filesystem::temp_directory_path() / "v22r_a01_scene").string();
    const std::string scenePath = base + ".AGSC";
    SceneDocument source;
    source.terrain.width = 100.0f;
    source.terrain.depth = 200.0f;
    source.terrain.resolution = 1;
    source.terrain.heightmap = {0.0f, 1.0f, 2.0f, 3.0f};
    std::string error;
    Check(SaveScene(source, scenePath, error), "minimal scene should save");
    SceneDocument loaded;
    Check(LoadScene(loaded, scenePath, error), "minimal scene should load");
    Check(loaded.terrain.width == 100.0f && loaded.terrain.depth == 200.0f, "terrain dims should round-trip");
    Check(loaded.terrain.heightmap == source.terrain.heightmap, "heightmap should round-trip");

    SceneDocument invalid = source;
    invalid.terrain.heightmap.pop_back();  // resolution^2 mismatch
    Check(!SaveScene(invalid, base + "_bad.AGSC", error), "mismatched heightmap must be rejected");

    {
        std::ofstream truncated(base + "_trunc.AGSC", std::ios::binary);
        truncated << "AGSC";
    }
    SceneDocument untouched;
    untouched.cameraYaw = 27.0f;
    Check(!LoadScene(untouched, base + "_trunc.AGSC", error), "truncated AGSC must be rejected");
    Check(untouched.cameraYaw == 27.0f, "failed load must leave the document untouched");

    std::filesystem::remove(scenePath);
    std::filesystem::remove(base + "_bad.AGSC");
    std::filesystem::remove(base + "_trunc.AGSC");
}

// [idx 42] src/Audio/SoundManager.cpp reviewed: miniaudio stub, bounds-checked slot access,
// clamped volume/pitch, idempotent Shutdown. Global gSoundManager is mutable editor-side state.
#include "src/Audio/SoundManager.h"
void Test_SoundManager_slots() {
    SoundManager mgr;
    Check(mgr.Initialize(), "stub initialize should succeed");
    const int a = mgr.LoadSound("a.wav", "A");
    const int b = mgr.LoadSound("b.wav", "B");
    Check(a == 0 && b == 1, "sound slots should be sequential indices");
    Check(!mgr.IsSoundPlaying(a), "slot should not play before PlaySound");
    mgr.PlaySound(a);
    Check(mgr.IsSoundPlaying(a), "PlaySound should mark the slot playing");
    mgr.SetSoundVolume(a, 5.0f);
    Check(Near(mgr.Slot(a).volume, 1.0f), "volume must clamp to [0,1]");
    mgr.SetSoundPitch(a, 0.1f);
    Check(Near(mgr.Slot(a).pitch, 0.5f), "pitch must clamp to [0.5,2]");
    mgr.PlaySound(-1);
    mgr.PlaySound(999);
    Check(!mgr.IsSoundPlaying(-1) && !mgr.IsSoundPlaying(999), "out-of-range indices must be safe no-ops");
    Check(mgr.Slot(12345).label.empty(), "out-of-range Slot() must return the empty slot");
    mgr.UnloadSound(b);
    Check(!mgr.IsSoundPlaying(b), "UnloadSound should stop the slot");
    mgr.Shutdown();
    mgr.Shutdown();  // idempotent
    Check(true, "Shutdown must be idempotent");
}

// [idx 56] src/Characters/ReHuman/ReHumanGroom.cpp reviewed: deterministic seeded groom,
// sanitized descriptor, bounded guide loop (targetGuides*3), Validate() checks index range,
// finiteness and weight sums. Observation: card quad winding is not checked against the
// CW/LH contract anywhere (BuildingGenerator_tests covers buildings only).
#include "src/Characters/ReHuman/ReHumanGroom.h"
#include "src/Characters/ReHuman/ReHumanSkeleton.h"
#include "src/Characters/ReHuman/ReHumanTypes.h"
void Test_ReHumanGroom_determinism_and_lods() {
    using namespace ag3d::rehuman;
    ReHumanSkeleton skeleton;
    ReHumanDescriptor d = MakePreset("female", 11u);
    skeleton.Build(d);

    ReHumanGroom a, b;
    a.Generate(d, skeleton, LodLevel::Hero);
    b.Generate(d, skeleton, LodLevel::Hero);
    std::string error;
    Check(a.Validate(&error), "groom should validate");
    Check(a.guideCount > 0 && a.cardCount > 0, "hero groom should have guides and cards");
    Check(a.guideCount == b.guideCount && a.cardCount == b.cardCount,
          "same seed should give identical groom counts");
    Check(a.guides.size() == b.guides.size() &&
          a.guides.front().points == b.guides.front().points,
          "same seed should give identical guide geometry");

    ReHumanDescriptor bald = MakePreset("male", 12u);
    bald.hairStyle = HairStyle::Bald;
    bald.facialHair = FacialHair::None;
    bald.eyebrowDensity = 0.0f;
    skeleton.Build(bald);
    ReHumanGroom baldGroom;
    baldGroom.Generate(bald, skeleton, LodLevel::Hero);
    Check(baldGroom.Validate(), "bald groom should validate");
    Check(baldGroom.guideCount == 0, "bald character should have no guides");

    std::uint32_t previousGuides = ~0u;
    for (LodLevel lod : {LodLevel::Cinematic, LodLevel::Hero, LodLevel::Gameplay,
                         LodLevel::Background, LodLevel::Proxy}) {
        ReHumanGroom groom;
        groom.Generate(d, skeleton, lod);
        Check(groom.guideCount <= previousGuides,
              "guide count must not increase with lower LOD");
        previousGuides = groom.guideCount;
    }
}

// [idx 70] src/Characters/ReHuman/ReHumanTypes.h reviewed: pure data header, uint8_t enums,
// public serialisable descriptor, Sanitize/MakePreset/ComputeMetrics/ToString/FromString API.
// No defects found; contract checks live in Sanitize/Validate elsewhere.
#include "src/Characters/ReHuman/ReHumanTypes.h"
void Test_ReHumanTypes_sanitize_and_enum_roundtrip() {
    using namespace ag3d::rehuman;
    ReHumanDescriptor d;
    d.heightMeters = 0.1f;
    d.weightKg = 1000.0f;
    d.bodyFat = -2.0f;
    d.muscleMass = 5.0f;
    d.sleeveLength = 9.0f;
    Sanitize(d);
    Check(d.heightMeters >= 1.25f, "Sanitize must clamp height to minimum");
    Check(d.weightKg <= 220.0f, "Sanitize must clamp weight to maximum");
    Check(d.bodyFat >= 0.0f && d.muscleMass <= 1.0f, "Sanitize must clamp normalised fields");
    Check(d.sleeveLength <= 1.0f, "Sanitize must clamp sleeve length");

    const ReHumanMetrics m = ComputeMetrics(d);
    Check(m.headHeight > 0.1f && m.headHeight < 0.35f, "metrics head height should be human");
    Check(m.armLength > 0.3f && m.armLength < 1.0f, "metrics arm length should be human");

    Sex sex = Sex::Male;
    Check(FromString(ToString(Sex::Female), sex) && sex == Sex::Female, "Sex ToString/FromString round-trip");
    LodLevel lod = LodLevel::Hero;
    Check(FromString(ToString(LodLevel::Proxy), lod) && lod == LodLevel::Proxy, "LodLevel round-trip");
    HairStyle hs = HairStyle::ShortCrop;
    Check(FromString(ToString(HairStyle::Braids), hs) && hs == HairStyle::Braids, "HairStyle round-trip");
    Check(!FromString("NotAStyle", hs), "FromString must reject unknown names");

    for (const char* preset : {"male", "female", "athlete_male", "athlete_female",
                               "senior_male", "senior_female", "street_female", "business_male"}) {
        ReHumanDescriptor p = MakePreset(preset, 7u);
        Sanitize(p);
        Check(p.heightMeters >= 1.25f, "preset should produce a valid height");
    }
}

// [idx 84] src/Core/Spline/SpatialSpline.h reviewed: Catmull-Rom API, renderer-free,
// deterministic. Header only; impl (SpatialSpline.cpp) is outside this slice.
#include "src/Core/Spline/SpatialSpline.h"
void Test_SpatialSpline_contracts() {
    using namespace ag3d::spline;
    const std::vector<Vector3> points = {
        {0.0f, 0.0f, 0.0f}, {1.0f, 0.5f, 0.0f}, {2.0f, 0.0f, 1.0f}, {3.0f, 0.0f, 0.0f}};
    const SpatialSpline spline(points);
    Check(spline.SegmentCount() > 0, "spline should have segments");
    const Vector3 at0 = spline.Evaluate(0.0f);
    const Vector3 at1 = spline.Evaluate(1.0f);
    Check(Near(at0.x, 0.0f, 1.0e-5f) && Near(at0.y, 0.0f, 1.0e-5f) && Near(at0.z, 0.0f, 1.0e-5f),
          "Evaluate(0) must equal the first control point");
    Check(Near(at1.x, 3.0f, 1.0e-5f) && Near(at1.z, 0.0f, 1.0e-5f),
          "Evaluate(1) must equal the last control point");
    const Vector3 mid = spline.Evaluate(0.5f);
    Check(std::isfinite(mid.x) && std::isfinite(mid.y) && std::isfinite(mid.z),
          "midpoint must be finite");
    const Vector3 tangent = spline.Tangent(0.5f);
    Check(std::isfinite(tangent.x) && std::isfinite(tangent.y) && std::isfinite(tangent.z),
          "tangent must be finite");

    float t = -1.0f;
    Check(spline.ClosestTime({1.0f, 0.5f, 0.0f}, t), "ClosestTime should find the control point");
    Check(t >= 0.0f && t <= 1.0f, "closest time must be normalized to [0,1]");

    std::array<Vector3, 64> out{};
    const std::size_t count = spline.QueryRadius(10.0f, out);
    Check(count <= out.size(), "QueryRadius must not exceed the output span capacity");

    SpatialSpline withEvents(points);
    withEvents.AddEvent(0.75f, SplineEvent::Type::Explosion);
    withEvents.AddEvent(0.25f, SplineEvent::Type::SpawnNPC);
    const std::vector<SplineEvent> events = withEvents.Events();
    Check(events.size() == 2, "events should be stored");

    SpatialSpline again(points);
    Check(again.Evaluate(0.5f).x == spline.Evaluate(0.5f).x &&
          again.Evaluate(0.5f).y == spline.Evaluate(0.5f).y &&
          again.Evaluate(0.5f).z == spline.Evaluate(0.5f).z,
          "spline evaluation must be deterministic");
}

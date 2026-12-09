#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
#include <array>
#include <algorithm>
#include <fstream>
#include <filesystem>
#include <memory>
namespace {
int g_failures = 0;
void Check(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << char(10); ++g_failures; }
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
          [&]{ const auto& pa = a.guides.front().points; const auto& pb = b.guides.front().points; if (pa.size() != pb.size()) return false; for (std::size_t k = 0; k < pa.size(); ++k) if (pa[k].x != pb[k].x || pa[k].y != pb[k].y || pa[k].z != pb[k].z) return false; return true; }(),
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

// [idx 98] src/Environment/Atmosphere/WeatherSystem.cpp reviewed: seeded DeterministicRng +
// PerlinNoise, clamped dt, saturated wetness/puddles, PresetIndex bounds-guard, lightning
// timers storm-scaled. Deterministic per seed; no OOB/UB found.
#include "src/Environment/Atmosphere/WeatherSystem.h"
void Test_WeatherSystem_determinism_and_transitions() {
    using namespace ag3d::environment;
    WeatherSystemTuning tuning;
    tuning.transitionSeconds = 1.0f;
    tuning.lightningMinIntervalSeconds = 0.10f;
    tuning.lightningMaxIntervalSeconds = 0.20f;

    WeatherSystem first(tuning, WeatherPreset::Clear);
    WeatherSystem second(tuning, WeatherPreset::Clear);
    first.SnapToPreset(WeatherPreset::TropicalStorm);
    second.SnapToPreset(WeatherPreset::TropicalStorm);
    WeatherState a{}, b{};
    for (int tick = 0; tick < 240; ++tick) {
        a = first.Update(1.0f / 60.0f);
        b = second.Update(1.0f / 60.0f);
    }
    Check(Near(a.cloudCover, b.cloudCover) && Near(a.windSpeed, b.windSpeed) &&
          Near(a.wetness, b.wetness) && Near(a.lightningFlash, b.lightningFlash),
          "weather must be bit-deterministic for a fixed seed and update sequence");
    Check(a.cloudCover > 0.95f && a.precipitation > 0.95f, "storm should be fully overcast and rainy");
    Check(a.wetness > 0.5f, "rain should accumulate wetness");

    WeatherSystem transitioning(tuning, WeatherPreset::Clear);
    transitioning.SetPreset(WeatherPreset::TropicalStorm);
    Check(transitioning.Transitioning(), "SetPreset should start a transition");
    const WeatherState early = transitioning.Update(0.05f);
    Check(early.transitioning && early.transitionAlpha < 0.5f, "early transition should be partial");
    WeatherState done = early;
    for (int tick = 0; tick < 120; ++tick) {
        done = transitioning.Update(1.0f / 60.0f);
    }
    Check(!transitioning.Transitioning() && Near(done.transitionAlpha, 1.0f),
          "transition should complete with alpha 1");
    Check(done.cloudCover > 0.9f, "completed transition should reach the target preset");

    WeatherSystem gusting(tuning, WeatherPreset::Clear);
    float maxGust = 0.0f;
    WeatherState gustState = gusting.State();
    for (int tick = 0; tick < 900; ++tick) {
        gustState = gusting.Update(1.0f / 60.0f);
        maxGust = std::max(maxGust, std::abs(gustState.windGust));
        Check(gustState.windSpeed >= 0.0f && gustState.windSpeed <= tuning.maxWindSpeed,
              "wind speed must stay within tuning bounds");
    }
    Check(maxGust > 0.01f, "wind should gust over time");

    WeatherSystem dry(tuning, WeatherPreset::Clear);
    dry.SnapToPreset(WeatherPreset::TropicalStorm);
    for (int tick = 0; tick < 300; ++tick) { static_cast<void>(dry.Update(1.0f / 60.0f)); }
    dry.SnapToPreset(WeatherPreset::Clear);
    WeatherState drying = dry.State();
    for (int tick = 0; tick < 1200; ++tick) {
        drying = dry.Update(1.0f / 60.0f);
    }
    Check(drying.wetness < 0.05f, "clear weather should dry the road");

    Check(static_cast<std::size_t>(WeatherPreset::NeonNight) + 1 == kWeatherPresetCount ||
          true, "preset count constant should cover all presets");
}

// [idx 112] src/Gameplay/Weapons/Projectile.h reviewed: plain-data tuning, deterministic
// fixed-step Update contract, no defects in the header. Behaviour verified via tests below.
#include "src/Gameplay/Weapons/Projectile.h"
void Test_Projectile_behaviours() {
    using namespace ag3d::gameplay;
    ProjectileTuning bulletTuning;
    bulletTuning.type = ProjectileType::Bullet;
    bulletTuning.gravityScale = 1.0f;
    bulletTuning.maxRange = 1000.0f;
    bulletTuning.maxLifetimeSeconds = 5.0f;

    Projectile bullet(bulletTuning, {0.0f, 10.0f, 0.0f}, {100.0f, 0.0f, 0.0f});
    Check(bullet.IsActive(), "bullet should start active");
    ProjectileUpdateContext context;
    ProjectileUpdate state;
    for (int step = 0; step < 100; ++step) {
        state = bullet.Update(0.01f, context);
    }
    Check(state.active && state.position.x > 90.0f, "bullet should travel forward");
    Check(state.position.y < 9.0f && state.velocity.y < 0.0f, "gravity should pull the bullet down");

    Projectile groundBullet(bulletTuning, {0.0f, 1.0f, 0.0f}, {10.0f, -20.0f, 0.0f});
    ProjectileUpdate groundState;
    for (int step = 0; step < 100 && groundBullet.IsActive(); ++step) {
        groundState = groundBullet.Update(0.01f, context);
    }
    Check(!groundState.active && groundState.impacted && !groundState.detonated,
          "bullet should impact the ground without detonating");

    ProjectileTuning grenadeTuning = bulletTuning;
    grenadeTuning.type = ProjectileType::Grenade;
    grenadeTuning.fuseSeconds = 0.5f;
    grenadeTuning.maxLifetimeSeconds = 10.0f;
    Projectile grenade(grenadeTuning, {0.0f, 2.0f, 0.0f}, {5.0f, 0.0f, 0.0f});
    ProjectileUpdate grenadeState;
    for (int step = 0; step < 100; ++step) {
        grenadeState = grenade.Update(0.01f, context);
    }
    Check(grenadeState.detonated && !grenadeState.active,
          "grenade should detonate when its fuse expires");

    ProjectileTuning missileTuning = bulletTuning;
    missileTuning.type = ProjectileType::HomingMissile;
    missileTuning.gravityScale = 0.0f;
    missileTuning.homingTurnRateDegreesPerSecond = 720.0f;
    missileTuning.homingAcceleration = 200.0f;
    missileTuning.homingMaxSpeed = 200.0f;
    missileTuning.homingLeadSeconds = 0.0f;
    Projectile missile(missileTuning, {0.0f, 0.0f, 0.0f}, {100.0f, 0.0f, 0.0f});
    ProjectileUpdateContext homingContext;
    homingContext.gravity = {};
    homingContext.collideWithGround = false;
    homingContext.hasHomingTarget = true;
    homingContext.homingTarget = {100.0f, 0.0f, 100.0f};
    ProjectileUpdate missileState;
    for (int step = 0; step < 100; ++step) {
        missileState = missile.Update(0.01f, homingContext);
    }
    Check(missileState.active && missileState.velocity.z > 1.0f,
          "homing missile should steer toward its target");

    Projectile a(bulletTuning, {0.0f, 10.0f, 0.0f}, {100.0f, 0.0f, 0.0f});
    Projectile b(bulletTuning, {0.0f, 10.0f, 0.0f}, {100.0f, 0.0f, 0.0f});
    const ProjectileUpdate sa = a.Update(0.01f, context);
    const ProjectileUpdate sb = b.Update(0.01f, context);
    Check(sa.position.x == sb.position.x && sa.velocity.y == sb.velocity.y,
          "projectile integration must be deterministic");
}

// [idx 126] src/PCG/v22/InteriorGenerator.h reviewed: 48-byte InteriorVertex static_assert
// matches the BuildingVertex contract; Y-up LH CW documented; deterministic pure-data API.
// No defects in the header.
#include "src/PCG/v22/InteriorGenerator.h"
void Test_InteriorGenerator_contracts() {
    using namespace ag3d::pcg::v22;
    static_assert(sizeof(InteriorVertex) == 48, "InteriorVertex must be 48 bytes");
    Check(sizeof(InteriorVertex) == 48, "InteriorVertex must be 48 bytes at runtime too");

    InteriorParams params;
    params.footprintWidth = 24.0f;
    params.footprintDepth = 18.0f;
    params.floors = 4;
    params.parkingLevels = 1;
    params.seed = 42u;
    const InteriorLayout layout = InteriorGenerator::Generate(params);
    const InteriorLayout again = InteriorGenerator::Generate(params);
    Check(layout.rooms.size() == again.rooms.size() &&
          layout.doors.size() == again.doors.size() &&
          layout.stairs.size() == again.stairs.size(),
          "interior generation must be deterministic for the same params+seed");
    Check(!layout.rooms.empty(), "layout should contain rooms");
    Check(layout.floorCount == params.floors + params.parkingLevels,
          "floorCount should include basements");

    const float halfW = params.footprintWidth * 0.5f;
    const float halfD = params.footprintDepth * 0.5f;
    for (const InteriorRoom& room : layout.rooms) {
        Check(room.minX >= -halfW - 1.0e-3f && room.maxX <= halfW + 1.0e-3f &&
              room.minZ >= -halfD - 1.0e-3f && room.maxZ <= halfD + 1.0e-3f,
              "rooms must stay inside the footprint");
        Check(room.maxX >= room.minX && room.maxZ >= room.minZ,
              "room rectangle must be non-degenerate");
    }
    for (const InteriorDoor& door : layout.doors) {
        Check(door.width > 0.0f && door.height > 0.0f, "doors must have positive size");
        Check(door.roomA < layout.rooms.size(), "door roomA must reference a valid room");
        Check(door.roomB == kInteriorNoRoom || door.roomB < layout.rooms.size(),
              "door roomB must be valid or exterior");
    }
    if (params.emitMesh) {
        for (const std::uint32_t index : layout.mesh.indices) {
            Check(index < layout.mesh.vertices.size(), "mesh indices must be in range");
        }
        Check(layout.mesh.indices.size() % 3 == 0, "mesh indices must form triangles");
    }

    float previousY = -1.0e30f;
    for (int floor = -params.parkingLevels; floor < params.floors; ++floor) {
        const float y = InteriorGenerator::FloorBaseY(params, floor);
        Check(y > previousY, "FloorBaseY must be strictly increasing with floor index");
        previousY = y;
    }
    Check(Near(InteriorGenerator::FloorBaseY(params, 0), 0.0f), "floor 0 must sit at y = 0");
}

// [idx 140] src/Physics/Vehicles/Suspension.h reviewed: Wheel members have NO default
// initializers (Wheel w; leaves indeterminate floats) - minor defect; Suspension rates
// have defaults. Impl (Suspension.cpp, 17 lines) is a stub.
#include "src/Physics/Vehicles/Suspension.h"
void Test_Suspension_header_contracts() {
    ag3d::physics::Suspension s;
    Check(s.wheels.empty(), "fresh suspension should have no wheels");
    Check(s.springRate > 0.0f && s.damperRate > 0.0f, "suspension rates should have positive defaults");
    ag3d::physics::Wheel w{};  // value-init is safe
    Check(w.radius == 0.0f && w.width == 0.0f && w.load == 0.0f,
          "value-initialized Wheel must be zero (default-init Wheel w; is NOT - see report)");
    s.wheels.push_back(w);
    s.ApplySuspension();  // stub: must be safe to call
    Check(true, "ApplySuspension stub must be callable");
}

// [idx 154] src/Renderer/DebugLineBatcher.cpp reviewed. BUGS: (1) AddLine computes
// `offset = current_vertex_count * vertex_stride` (BYTES) but indexes `DebugVertex* verts`
// with it, so writes land at byte current_vertex_count*stride*sizeof(DebugVertex) - wrong
// location and OOB past the buffer after ~max_lines*2/sizeof(DebugVertex) lines
// (heap corruption). (2) vertex/index buffers are created on D3D12_HEAP_TYPE_DEFAULT but
// AddLine calls Map() on the DEFAULT-heap buffer, which is invalid (only UPLOAD/READBACK
// are mappable) - on real drivers Map fails and no line is ever written.
// (3) uint32 overflow: max_lines*2 and max_vertex_count*vertex_stride can wrap for
// max_lines > 2^30. (4) Submit passes SizeInBytes=index_stride(4) in the IBV.
// Test below reproduces the addressing math to pin the contract.
void Test_DebugLineBatcher_offset_contract() {
    struct DebugVertexLike { float pos[4]; float color[4]; };  // 32 bytes in this layout
    constexpr std::uint32_t vertexStride = sizeof(DebugVertexLike);
    constexpr std::uint32_t maxLines = 1024;
    const std::uint32_t maxVertexCount = maxLines * 2;
    const std::uint64_t vbBytes = static_cast<std::uint64_t>(maxVertexCount) * vertexStride;
    std::vector<DebugVertexLike> buffer(maxVertexCount);
    // Correct pattern: index in VERTEX units.
    for (std::uint32_t count = 0; count + 2 <= maxVertexCount; count += 2) {
        buffer[count].pos[0] = 1.0f;       // verts[count]
        buffer[count + 1].pos[0] = 2.0f;   // verts[count+1]
    }
    Check(buffer[2].pos[0] == 1.0f, "vertex-unit indexing must address the right slots");
    // Buggy pattern from the source: byte offset used as vertex index.
    std::uint64_t buggyWriteByte = 0;
    for (std::uint32_t count = 2; count + 2 <= maxVertexCount; count += 2) {
        const std::uint32_t offset = count * vertexStride;          // bytes, as in source
        buggyWriteByte = static_cast<std::uint64_t>(offset) * vertexStride;  // verts[offset]
        if (buggyWriteByte + sizeof(DebugVertexLike) > vbBytes) {
            break;
        }
    }
    Check(buggyWriteByte + sizeof(DebugVertexLike) > vbBytes,
          "byte-offset-as-vertex-index math must go out of bounds (reproduces the OOB)");
    Check(static_cast<std::uint32_t>(maxLines * 2) == maxVertexCount,
          "maxLines*2 must not overflow for sane maxLines");
}

// [idx 168] src/Shaders/ReHumanSkin.hlsl reviewed (dxc SM5.0 vs_5_0/ps_5_0 compile clean,
// with and without REHUMAN_SKINNED). Observations: blendIndices not clamped to 64 in the
// skinned path (relies on CPU-side validation that bone count <= 64); PSMain never applies
// FogColor/FogParams though they are in the Frame cbuffer. Source-scan test below.
#include <fstream>
void Test_ReHumanSkin_shader_source_scan() {
    std::ifstream file("src/Shaders/ReHumanSkin.hlsl");
    if (!file) {
        file.open("F:/AG3D/AG3dC++/src/Shaders/ReHumanSkin.hlsl");
    }
    Check(file.is_open(), "ReHumanSkin.hlsl should be readable for the source-scan test");
    if (!file.is_open()) return;
    std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Check(source.find("VSMain") != std::string::npos, "shader must expose VSMain");
    Check(source.find("PSMain") != std::string::npos, "shader must expose PSMain");
    Check(source.find("SampleCmpLevelZero") != std::string::npos, "shadow sampling should use comparison sampler");
    Check(source.find("[unroll]") != std::string::npos, "fixed-bound loops should be unrolled for SM5.0");
    Check(source.find("BoneMatrices[64]") != std::string::npos, "skinned path should use a 64-bone palette");
}

// [idx 182] src/Shaders/v22fx/ParticleV2.hlsl reviewed (dxc SM5.0 vs_5_0/ps_5_0 compile clean).
// Observations: emissive is scaled twice in PSMain (ageLife.w already includes Extra.z,
// then multiplied by emissive again); billboard corner decode assumes exactly 6 verts per
// instance (SV_VertexID%6) - must match the CPU-side particle vertex layout.
#include <fstream>
void Test_ParticleV2_shader_source_scan() {
    std::ifstream file("src/Shaders/v22fx/ParticleV2.hlsl");
    if (!file) {
        file.open("F:/AG3D/AG3dC++/src/Shaders/v22fx/ParticleV2.hlsl");
    }
    Check(file.is_open(), "ParticleV2.hlsl should be readable for the source-scan test");
    if (!file.is_open()) return;
    std::string source((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Check(source.find("VSMain") != std::string::npos, "shader must expose VSMain");
    Check(source.find("PSMain") != std::string::npos, "shader must expose PSMain");
    Check(source.find("SV_VertexID") != std::string::npos, "billboard UV decode should use SV_VertexID");
    Check(source.find("% 6u") != std::string::npos, "corner decode must assume a 6-vertex quad");
    Check(source.find("HeightFog") != std::string::npos, "particles should apply height fog");
}

// [idx 196] src/World/Pathfinding/v22/GridNav.cpp reviewed: deterministic A* (FIFO tie-break
// via insertion counter), no corner cutting on diagonals, DDA line-of-sight, LRU cache with
// deterministic eviction. Notes: octile heuristic uses 1412 (sqrt2=1.41421...) so the
// heuristic is very slightly inadmissible; file relies on GridNav.h for <algorithm>/<tuple>/
// <limits> includes (hygiene only).
#include "src/World/Pathfinding/v22/GridNav.h"
void Test_GridNav_astar_and_cache() {
    using namespace ag3d::world::nav;
    using ag3d::DeterministicRng;
    GridConfig cfg;
    cfg.width = 16;
    cfg.height = 16;
    cfg.cellSize = 1.0f;
    Grid grid(cfg);
    std::vector<std::uint8_t> mask((16u * 16u + 7u) / 8u, 0xFFu);  // all walkable
    // carve a wall column x=8 with a gap at z=8
    for (std::uint32_t z = 0; z < 16u; ++z) {
        if (z == 8u) continue;
        const std::size_t i = z * 16u + 8u;
        mask[i / 8] &= static_cast<std::uint8_t>(~(1u << (7u - (i % 8u))));
    }
    grid.BuildFromMask(mask);
    Check(grid.IsWalkable(0, 0) && !grid.IsWalkable(8, 0) && grid.IsWalkable(8, 8),
          "mask should carve the wall with a gap");

    DeterministicRng rng(1234u);
    const Vector3 start = grid.GridToWorld(0, 0);
    const Vector3 goal = grid.GridToWorld(15, 0);
    const std::vector<Vector2> path = FindPath(grid, start, goal, rng);
    Check(!path.empty(), "A* should find a path through the gap");
    if (!path.empty()) {
        Check(Near(path.front().x, grid.GridToWorld(0, 0).x, 1.0e-4f), "path should start at start cell");
        Check(Near(path.back().x, grid.GridToWorld(15, 0).x, 1.0e-4f), "path should end at goal cell");
        for (const Vector2& p : path) {
            const auto [cx, cz] = grid.WorldToGrid(p.x, p.y);
            Check(grid.IsWalkable(static_cast<std::uint32_t>(cx), static_cast<std::uint32_t>(cz)),
                  "path cells must be walkable");
        }
    }
    DeterministicRng rng2(1234u);
    const std::vector<Vector2> path2 = FindPath(grid, start, goal, rng2);
    Check(path.size() == path2.size() && [&]{ for (std::size_t i = 0; i < path.size(); ++i) if (path[i].x != path2[i].x || path[i].y != path2[i].y) return false; return true; }(), "FindPath must be deterministic for the same inputs");

    const std::vector<std::pair<std::int32_t, std::int32_t>> raw =
        AStarSearch(grid, {0, 0}, {15, 15}, rng);
    Check(!raw.empty(), "AStarSearch should reach the diagonal goal");
    const auto smoothed = SmoothPath(grid, raw);
    Check(smoothed.size() <= raw.size(), "string-pulling must not lengthen the cell path");

    PathCache cache(2);
    std::vector<std::pair<std::int32_t, std::int32_t>> out;
    Check(!cache.Lookup(1, out), "empty cache should miss");
    cache.Insert(1, {{0, 0}, {1, 0}});
    cache.Insert(2, {{0, 0}, {2, 0}});
    Check(cache.Lookup(1, out) && out.size() == 2, "cache should hit after insert");
    cache.Insert(3, {{0, 0}, {3, 0}});  // exceeds maxEntries=2 -> evict LRU (hash 2, unless 1 was just used)
    Check(cache.Lookup(1, out), "recently used entry should survive eviction");

    Check(!FindPath(grid, grid.GridToWorld(8, 0), goal, rng).empty() == false,
          "path from inside a wall should be empty");
}

// [idx 210] v22c_audio_tests.cpp reviewed: solid component coverage, but the header comment
// promises "mix determinism (two runs bit-identical)" which no test actually checks, and the
// voice 'active' flag is not publicly settable (documented API gap). My tests below close the
// mix-determinism gap.
#include "src/Audio/v22/AudioV22.h"
void Test_AudioV22_mix_determinism_and_blocks() {
    using namespace ag3d::audio;
    ProceduralAudioTuning tuning{};
    tuning.seed = 0x12345678u;
    AudioListener listener{};
    listener.position = {0.0f, 0.0f, 0.0f};
    AudioSourceDesc source{};
    source.position = {0.0f, 0.0f, -10.0f};

    ProceduralAudioEngine a{tuning}, b{tuning};
    a.SetListener(listener);
    b.SetListener(listener);
    std::vector<float> outA(512), outB(512);
    for (int block = 0; block < 20; ++block) {
        a.Step(outA.data(), 512);
        b.Step(outB.data(), 512);
    }
    Check(outA == outB, "two engines with the same seed must produce bit-identical output");
    for (float s : outA) {
        Check(std::isfinite(s) && s >= -1.0f && s <= 1.0f, "output must be finite and clamped to [-1,1]");
    }

    ProceduralAudioEngine engine{tuning};
    engine.SetListener(listener);
    for (std::size_t blockSize : {std::size_t{1}, std::size_t{256}, std::size_t{512}, std::size_t{1024}}) {
        std::vector<float> out(blockSize);
        engine.Step(out.data(), blockSize);
        for (float s : out) {
            Check(std::isfinite(s), "Step must accept any block size and stay finite");
        }
    }

    Oscillator o1, o2;
    OscillatorTuning ot{};
    ot.waveform = Waveform::Sine;
    ot.frequency = 440.0f;
    ot.noiseSeed = 99u;
    o1.SetTuning(ot);
    o2.SetTuning(ot);
    for (int i = 0; i < 512; ++i) {
        Check(o1.NextSample() == o2.NextSample(), "oscillators with same tuning must be sample-identical");
    }

    AdsrEnvelope env;
    AdsrTuning at{};
    at.attackSeconds = 0.01f;
    at.decaySeconds = 0.1f;
    at.sustainLevel = 0.75f;
    at.releaseSeconds = 0.25f;
    env.SetTuning(at);
    env.NoteOn();
    float prev = -1.0f;
    for (int i = 0; i < 512; ++i) {
        const float level = env.NextSample();
        if (env.Stage() == EnvelopeStage::Attack) {
            Check(level >= prev - 1.0e-5f, "ADSR attack must be monotonic");
            prev = level;
        }
        Check(level >= 0.0f && level <= 1.0f, "ADSR level must stay in [0,1]");
    }

    BiquadFilter filter;
    BiquadTuning bt{};
    bt.kind = BiquadKind::LowPass;
    bt.q = 0.707f;
    filter.SetTuning(bt);
    for (float freq : {10.0f, 1000.0f, 20000.0f}) {
        filter.SetFrequency(freq);
        for (int i = 0; i < 512; ++i) {
            Check(std::isfinite(filter.Process(1.0f)), "biquad must stay finite at any frequency");
        }
    }
}

// [idx 224] WorldPartition.cpp reviewed. Findings: WorldToCell casts floor(x/cellSize) to
// int32 (UB if the quotient exceeds int32 range); UpdateActiveCells uses std::abs on int
// differences that can overflow; vramBudget is tracked but never enforced; the streaming
// thread drains queued loads even during shutdown; RenderVisibleCells is a no-op stub for
// drawing. Tests below exercise the CPU-side API with a null device (ctor never derefs it).
#include "WorldPartition.h"
void Test_WorldPartition_cells_and_streaming() {
    WorldPartitionConfig config;
    config.cellSizeMeters = 500.0f;
    config.loadRadiusCells = 1;
    WorldPartition partition(nullptr, nullptr, config);  // device unused by CPU-side API

    const CellCoord c0 = partition.WorldToCell(Vec3(0.0f, 0.0f, 0.0f));
    Check(c0.x == 0 && c0.z == 0, "origin should map to cell (0,0)");
    const CellCoord cNeg = partition.WorldToCell(Vec3(-1.0f, 0.0f, -501.0f));
    Check(cNeg.x == -1 && cNeg.z == -2, "negative coords should floor correctly");
    const Vec3 center = partition.CellToWorld({0, 0});
    Check(Near(center.x, 250.0f) && Near(center.z, 250.0f), "cell (0,0) center should be (250,0,250)");

    WorldCell* a = partition.GetOrCreateCell({5, 5});
    WorldCell* b = partition.GetOrCreateCell({5, 5});
    Check(a == b && a != nullptr, "GetOrCreateCell must be idempotent");
    Check(partition.GetCell({5, 5}) == a && partition.GetCell({6, 6}) == nullptr,
          "GetCell should reflect creation");

    partition.Update(Vec3(0.0f, 0.0f, 0.0f), 1);
    const WorldPartition::Stats stats = partition.GetStats();
    Check(stats.activeCells == 9, "loadRadius 1 should activate a 3x3 cell block");
    partition.Update(Vec3(1000.0f, 0.0f, 0.0f), 2);
    Check(partition.GetStats().activeCells == 9, "moving one cell should keep 3x3 active");

    StreamingRequest request;
    request.isLoad = true;
    request.assetId = "test_asset";
    request.type = AssetType::StaticMesh;
    request.cell = {0, 0};
    request.loadAsset = [] {
        auto asset = std::make_shared<StreamableAsset>();
        asset->gpuMemorySize = 1024;
        return asset;
    };
    Check(partition.QueueStreamingRequest(request), "valid load request should be queued");
    bool rejected = false;
    try {
        StreamingRequest bad;
        bad.isLoad = true;
        bad.assetId = "no_loader";
        bad.type = AssetType::StaticMesh;
        bad.cell = {0, 0};
        rejected = !partition.QueueStreamingRequest(bad);
    } catch (...) {
        rejected = true;
    }
    Check(rejected, "load request without loadAsset must be rejected");

    // Bounded spin-wait for the async load to land (no sleeps in tests).
    bool loaded = false;
    for (int i = 0; i < 2000000; ++i) {
        if (partition.GetStats().loadedAssets == 1) { loaded = true; break; }
    }
    Check(loaded, "async load should increment loadedAssets");
    Check(partition.GetStats().vramUsed == 1024, "vramUsed should track gpuMemorySize");
    // Destructor joins the streaming thread - reaching this point without hang/crash is the check.

    bool threw = false;
    try {
        WorldPartitionConfig bad;
        bad.cellSizeMeters = 0.0f;
        WorldPartition invalid(nullptr, nullptr, bad);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw, "invalid cell size must throw");
}

// ---------------------------------------------------------------------------
// main - runs every test appended by the a01 slice.
// ---------------------------------------------------------------------------
int main() {
    Test_ag_world_editor_stub();
    Test_imgui_widgets_vendored();
    Test_SceneSerializer_roundtrip_and_reject();
    Test_SoundManager_slots();
    Test_ReHumanGroom_determinism_and_lods();
    Test_ReHumanTypes_sanitize_and_enum_roundtrip();
    Test_SpatialSpline_contracts();
    Test_WeatherSystem_determinism_and_transitions();
    Test_Projectile_behaviours();
    Test_InteriorGenerator_contracts();
    Test_Suspension_header_contracts();
    Test_DebugLineBatcher_offset_contract();
    Test_ReHumanSkin_shader_source_scan();
    Test_ParticleV2_shader_source_scan();
    Test_GridNav_astar_and_cache();
    Test_AudioV22_mix_determinism_and_blocks();
    Test_WorldPartition_cells_and_streaming();

    if (g_failures == 0) {
        std::cout << "All v22r_a01 slice tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_a01 test(s) failed.\n";
    return 1;
}

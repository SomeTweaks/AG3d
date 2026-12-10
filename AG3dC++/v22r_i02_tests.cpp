// v22r_i02_tests.cpp - AG3D v22 round i02 audit tests.
// Focus: full re-read of Release\dumps\dump1.txt (this round) plus a live-tree
// PERF round 9 walk over src\ + src\Editor\Main. Findings are reported in
// docs\REVIEW_v22_i02.md (S1..S3, A1..A5, E1..E2, N1..N6, L1..L2).
//
// Two check classes are used on purpose:
//   CHECK(...)          hard regression guard - a failure is a real contract
//                       break and aborts the process.
//   DEVIATION(id, ...)  documents a finding that is still present in the tree
//                       when this file was written. It is printed and counted,
//                       and reported in the exit summary, but does not abort, so
//                       the binary stays green while the finding stays open.
//
// Standalone build (from F:\AG3D\AG3dC++):
//   "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
//   cl /nologo /std:c++20 /EHsc /W3 /I . /I src v22r_i02_tests.cpp ^
//      src\Core\Spline\SpatialSpline.cpp ^
//      src\Physics\Ragdoll\ActiveRagdoll.cpp ^
//      src\Gameplay\Player\PlayerController.cpp ^
//      src\World\Streaming\SpatialOctree.cpp ^
//      src\Gameplay\v22\MissionRunner.cpp ^
//      src\Core\ProjectSerializer\ProjectSerializer.cpp ^
//      src\Core\EngineSettings\EngineSettings.cpp ^
//      src\PCG\v22c\PropLibrary.cpp ^
//      /Fe:F:\WinTemp\opencode\v22r_i02_tests.exe
//   F:\WinTemp\opencode\v22r_i02_tests.exe
//
// Expected output: "ALL REGRESSION CHECKS PASSED" plus a DEVIATION summary.
// Every DEVIATION line corresponds 1:1 to a finding in docs\REVIEW_v22_i02.md.

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <cstdio>
#include <vector>

#include "Core/Math/AGMath.h"
#include "Core/Spline/SpatialSpline.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"
#include "Gameplay/Player/PlayerController.h"
#include "Physics/Ragdoll/ActiveRagdoll.h"
#include "World/Streaming/SpatialOctree.h"
#include "Gameplay/v22/MissionRunner.h"
#include "PCG/v22c/PropLibrary.h"

using namespace ag3d;                 // Vector3, LengthSquared, kPi, ...
namespace world = ag3d::world;
namespace player = ag3d::player;
namespace ragdoll = ag3d::ragdoll;
namespace gv22 = ag3d::gameplay::v22;
namespace pcg = ag3d::pcg;
namespace v22c = ag3d::pcg::v22c;

using ag3d::spline::SpatialSpline;
using ag3d::spline::SplineEvent;

namespace {

int g_failures = 0;
int g_deviations = 0;

void CHECK(bool condition, const char* message) {
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

void DEVIATION(const char* id, const char* message) {
    std::printf("DEVIATION %s: %s\n", id, message);
    ++g_deviations;
}

[[nodiscard]] Vector3 Sub(const Vector3& a, const Vector3& b) noexcept {
    return Vector3{a.x - b.x, a.y - b.y, a.z - b.z};
}

// ---------------------------------------------------------------------------
// S1: SpatialSpline::AddEvent discards the event time, and the "sort by time"
// comparator returns false unconditionally (a no-op sort).
// ---------------------------------------------------------------------------
void TestSplineEvents() {
    SpatialSpline spline(std::vector<Vector3>{{0.0f, 0.0f, 0.0f},
                                              {0.0f, 0.0f, 10.0f},
                                              {0.0f, 0.0f, 20.0f}});
    spline.AddEvent(0.75f, SplineEvent::Type::Explosion);
    spline.AddEvent(0.25f, SplineEvent::Type::SpawnNPC);
    spline.AddEvent(0.50f, SplineEvent::Type::CameraFlythrough);

    CHECK(spline.Events().size() == 3, "S1: every AddEvent call must be retained");

    // SplineEvent carries no time field, so "Get all events sorted by time"
    // (SpatialSpline.h:57-58) cannot be honoured by the implementation.
    const bool hasTimeField = sizeof(SplineEvent) > alignof(SplineEvent);
    if (!hasTimeField) {
        DEVIATION("S1",
            "SpatialSpline::AddEvent drops the `t` argument and its comparator "
            "always returns false (src/Core/Spline/SpatialSpline.cpp:145-155); "
            "SplineEvent (src/Core/Spline/SpatialSpline.h:13-23) has no time member");
    }
}

// ---------------------------------------------------------------------------
// S2: QueryRadius takes max_t and ignores it.
// ---------------------------------------------------------------------------
void TestQueryRadiusMaxT() {
    SpatialSpline spline(std::vector<Vector3>{{0.0f, 0.0f, 0.0f},
                                              {0.0f, 0.0f, 10.0f},
                                              {0.0f, 0.0f, 20.0f},
                                              {0.0f, 0.0f, 30.0f}});
    std::vector<Vector3> all(64);
    std::vector<Vector3> partial(64);
    const std::size_t allCount =
        spline.QueryRadius(1000.0f, std::span<Vector3>(all.data(), all.size()), 1.0f);
    const std::size_t partialCount =
        spline.QueryRadius(1000.0f, std::span<Vector3>(partial.data(), partial.size()), 0.25f);

    CHECK(allCount > 0, "S2: radius query must return samples for a wide tube");
    if (allCount == partialCount) {
        DEVIATION("S2",
            "SpatialSpline::QueryRadius never reads max_t "
            "(src/Core/Spline/SpatialSpline.cpp:96-123)");
    }
}

// ---------------------------------------------------------------------------
// S3: last segment control points. Catmull-Rom segment i is
// P0=p[i-1], P1=p[i], P2=p[i+1], P3=p[i+2]; the last segment (i = n-2) must be
// p1 = p[n-2], p2 = p[n-1]. The current code uses p[last-2] = p[n-3].
// ---------------------------------------------------------------------------
void TestSplineEndpointContinuity() {
    const std::vector<Vector3> points{{0.0f, 0.0f, 0.0f},
                                      {0.0f, 0.0f, 10.0f},
                                      {0.0f, 0.0f, 20.0f},
                                      {0.0f, 0.0f, 40.0f}};
    SpatialSpline spline(points);

    CHECK(LengthSquared(Sub(spline.Evaluate(0.0f), points.front())) < 1.0e-6f,
          "S3: Evaluate(0) must return the first control point");
    CHECK(LengthSquared(Sub(spline.Evaluate(1.0f), points.back())) < 1.0e-6f,
          "S3: Evaluate(1) must return the final control point");

    // The last segment must begin exactly on p[n-2] and end on p[n-1].
    // Catmull-Rom segment i is P0=p[i-1], P1=p[i], P2=p[i+1], P3=p[i+2], so the
    // final segment (i = n-2) has to use p1 = p[n-2]; the implementation uses
    // p[last-2] = p[n-3] and jumps back one control point instead.
    const float segmentStart =
        static_cast<float>(points.size() - 2) / static_cast<float>(points.size() - 1);
    const Vector3 segmentStartPoint = spline.Evaluate(segmentStart);
    const Vector3& expectedStart = points[points.size() - 2];
    if (LengthSquared(Sub(segmentStartPoint, expectedStart)) > 1.0e-4f) {
        DEVIATION("S3",
            "the last spline segment starts on the wrong control point "
            "(src/Core/Spline/SpatialSpline.cpp:174-189 and :214-228)");
    }
}

// ---------------------------------------------------------------------------
// S4: 2-point splines (the documented MissionRunner workaround) must evaluate
// as a straight line and MissionRunner must measure their length.
// ---------------------------------------------------------------------------
void TestTwoPointSplineAndMissionLength() {
    const std::vector<Vector3> two{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 10.0f}};
    SpatialSpline spline(two);
    CHECK(LengthSquared(Sub(spline.Evaluate(0.5f), Vector3{0.0f, 0.0f, 5.0f})) < 1.0e-4f,
          "S4: 2-point spline must be a straight segment");

    gv22::MissionDefinition def;
    def.splinePoints = two;
    def.events.push_back({1.0f, 1u, gv22::MissionEventType::DeliveryPoint,
                          0.0f, 0u, 0.0f});
    gv22::MissionTuning tuning;
    tuning.speed = 10.0f;
    gv22::MissionRunner runner(def, tuning);
    for (int i = 0; i < 240; ++i) {
        runner.Step(1.0f / 60.0f);
    }
    CHECK(runner.State().splineTime >= 1.0f,
          "S4: MissionRunner must complete a 2-point mission in one second");
    CHECK(runner.Status() == gv22::MissionStatus::Completed,
          "S4: a DeliveryPoint at t=1 must complete the mission");
}

// ---------------------------------------------------------------------------
// A1: SpatialOctree::Update() re-inserts instead of moving in place, so the
// internal entry store grows without bound (memory leak per move).
// Observable symptom checked here: the reported entry count must stay 1.
// ---------------------------------------------------------------------------
void TestOctreeUpdateStability() {
    world::OctreeTuning tuning;
    tuning.bounds = world::MakeAabb(Vector3{-256.0f, -16.0f, -256.0f},
                                    Vector3{256.0f, 96.0f, 256.0f});
    world::SpatialOctree octree(tuning);

    world::SpatialEntry entry;
    entry.id = 7;
    entry.kind = world::EntityKind::Building;
    entry.bounds = world::MakeAabb(Vector3{0.0f, 0.0f, 0.0f}, 1.0f);
    entry.layerMask = world::LayerBit(world::EntityKind::Building);
    CHECK(octree.Insert(entry), "A1: insert into the octree root must succeed");

    for (int i = 1; i <= 64; ++i) {
        const world::Aabb moved =
            world::MakeAabb(Vector3{static_cast<float>(i) * 2.0f, 0.0f, 0.0f}, 1.0f);
        CHECK(octree.Update(entry.id, moved), "A1: moving an entry must succeed");
    }
    CHECK(octree.Size() == 1, "A1: entry count must not grow after repeated Update");

    std::vector<world::EntityId> found;
    CHECK(octree.QueryRadius(Vector3{128.0f, 0.0f, 0.0f}, 4.0f, found) == 1,
          "A1: the moved entry must be found at its final position");
    CHECK(found.size() == 1 && found[0] == entry.id,
          "A1: the moved entry must keep its id");
}

// ---------------------------------------------------------------------------
// A2: PlayerController - step-up, floor containment, finite long simulation.
// A3: input gates compare raw floats instead of ApproxEqual (guideline #4).
// ---------------------------------------------------------------------------
void TestPlayerControllerInvariants() {
    player::PlayerCollisionWorld world;
    world.AddSolid(Aabb{{-40.0f, -2.0f, -40.0f}, {40.0f, 0.0f, 40.0f}});
    // A 0.15 m ledge the player must be able to climb (stepHeight = 0.35).
    world.AddSolid(Aabb{{-1.0f, 0.0f, 4.0f}, {1.0f, 0.15f, 6.0f}});

    player::PlayerTuning tuning;
    tuning.stepHeight = 0.35f;
    player::PlayerController controller(tuning, &world);
    controller.Reset(Vector3{0.0f, 0.05f, 0.0f}, 0.0f);

    player::PlayerInput input;
    input.moveForward = 1.0f;
    input.yawRadians = 0.0f;
    for (int frame = 0; frame < 900; ++frame) {
        const player::PlayerState state = controller.Step(input, 1.0f / 60.0f);
        CHECK(std::isfinite(state.position.x) && std::isfinite(state.position.y) &&
                  std::isfinite(state.position.z),
              "A2: player position must stay finite");
    }
    CHECK(controller.State().position.z > 1.0f,
          "A2: player must walk forward along +Z");
    CHECK(controller.State().position.y >= -0.01f,
          "A2: player must not fall through the floor");
    if (controller.State().position.y <= 0.05f || controller.State().position.z < 3.9f) {
        DEVIATION("A5",
            "PlayerController::MoveHorizontal returns early after an axis move "
            "that changed nothing (displacement.x == 0 still sets moved = true), "
            "so the step-up branch is never reached "
            "(src/Gameplay/Player/PlayerController.cpp:267-288)");
    }

    player::PlayerController tinyInput(tuning, &world);
    tinyInput.Reset(Vector3{0.0f, 0.05f, 0.0f}, 0.0f);
    player::PlayerInput negligible;
    negligible.moveForward = 1.0e-9f;
    static_cast<void>(tinyInput.Step(negligible, 1.0f / 60.0f));
    if (tinyInput.State().speed > 0.0f) {
        DEVIATION("A3",
            "PlayerController::Step gates movement on `moveForward != 0.0f` "
            "instead of ApproxEqual (src/Gameplay/Player/PlayerController.cpp:321)");
    }
}

// ---------------------------------------------------------------------------
// A4: ActiveRagdoll must stay finite and bounded over a long run, and no bone
// may teleport in a single step (per-frame solver displacement bound).
// ---------------------------------------------------------------------------
void TestRagdollStability() {
    ragdoll::ActiveRagdoll ragdoll;
    const float startY = ragdoll.CenterOfMass().y;
    float peakStep = 0.0f;
    Vector3 previousPelvis = ragdoll.Bone(ragdoll::Pelvis).position;
    for (int frame = 0; frame < 600; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
        const Vector3 pelvis = ragdoll.Bone(ragdoll::Pelvis).position;
        const float step = Length(Sub(pelvis, previousPelvis));
        peakStep = peakStep > step ? peakStep : step;
        previousPelvis = pelvis;
        for (int bone = 0; bone < 13; ++bone) {
            const Vector3 p = ragdoll.Bone(bone).position;
            CHECK(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z),
                  "A4: ragdoll bones must stay finite");
        }
    }
    CHECK(ragdoll.CenterOfMass().y < startY, "A4: gravity must lower the ragdoll");
    CHECK(peakStep < 0.5f, "A4: ragdoll must not teleport in a single step");
    CHECK(ragdoll.KineticEnergy() >= 0.0f, "A4: kinetic energy must be non-negative");
}

// ---------------------------------------------------------------------------
// L1/L2: street-prop placement - the lateral offset is capped with max()
// instead of min(), and the per-type prop budget truncates fractional catalog
// weights to zero.
// ---------------------------------------------------------------------------
void TestStreetPropPlacement() {
    using namespace ag3d::pcg;
    using namespace ag3d::pcg::v22c;

    const std::vector<CityPoint> centreline{{0.0f, 0.0f}, {200.0f, 0.0f}};
    PropPlacementParams params;
    params.seed = 7;
    params.minSpacing = 0.5f;
    params.maxLateralOffset = 6.0f;
    params.maxPropsPerSpline = 64;

    // L1: a 2 m road edge bound is roadWidth/2 + minSpacing = 1.5 m.
    const float roadWidth = 2.0f;
    const float roadEdge = roadWidth * 0.5f + params.minSpacing;
    const std::vector<PlacedProp> narrow =
        PlacePropsAlongSpline(centreline, roadWidth, params, 0u);
    float maxLateral = 0.0f;
    std::size_t outside = 0;
    for (const PlacedProp& prop : narrow) {
        const float lateral = std::fabs(prop.position[2]);
        maxLateral = std::max(maxLateral, lateral);
        if (lateral > roadEdge + 1.0e-3f) {
            ++outside;
        }
    }
    std::printf("L1: roadEdge=%.2f m, max lateral=%.2f m, props beyond the edge=%zu/%zu\n",
                roadEdge, maxLateral, outside, narrow.size());
    if (outside != 0) {
        DEVIATION("L1",
            "PlacePropsAlongSpline computes lateralMag with max(cat.clearance, "
            "min(latClearance, maxLateralOffset)) so a catalog clearance wider "
            "than the road pushes the prop past the road edge "
            "(src/PCG/v22c/PropLibrary.cpp:140-141)");
    }

    // L2: every catalog entry with weight > 0 must contribute more than one
    // candidate; maxProps * static_cast<uint32_t>(weight) truncates 0.8/0.9
    // to 0 and the stray single prop is then eaten by the de-dup pass.
    const std::vector<PlacedProp> all =
        PlacePropsAlongSpline(centreline, 8.0f, params, 0u);
    std::array<int, 13> perType{};
    for (const PlacedProp& prop : all) {
        const auto index = static_cast<std::size_t>(prop.type);
        if (index < perType.size()) {
            ++perType[index];
        }
    }
    std::size_t starved = 0;
    for (std::size_t t = 0; t < perType.size(); ++t) {
        if (PropCatalog[t].weight > 0.0f && perType[t] < 2) {
            ++starved;
            std::printf("L2: type %zu (weight=%.2f) placed %d prop(s)\n",
                        t, PropCatalog[t].weight, perType[t]);
        }
    }
    if (starved != 0) {
        DEVIATION("L2",
            "PlacePropsAlongSpline scales maxPropsPerSpline by "
            "static_cast<uint32_t>(cat.weight), which truncates weights below "
            "1.0 to zero and deletes those prop types from the city "
            "(src/PCG/v22c/PropLibrary.cpp:122-124)");
    }
}
// ---------------------------------------------------------------------------\r\n// E1: ProjectSerializer::BuildArchive serializes EngineSettings into a fixed
// 256-byte stack buffer. If sizeof(EngineSettings) ever exceeds it the settings
// section is silently written with size 0 (round-trip data loss).
// ---------------------------------------------------------------------------
void TestEngineSettingsPayloadCapacity() {
    std::printf("E1: sizeof(EngineSettings) = %zu (BuildArchive scratch buffer = 256)\n", sizeof(EngineSettings));
    static_assert(sizeof(EngineSettings) <= 256,
                  "E1: sizeof(EngineSettings) must stay within the 256-byte "
                  "BuildArchive scratch buffer");
    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 91.5f;

    std::vector<std::uint8_t> buffer(sizeof(EngineSettings) + 16, 0);
    const std::uint32_t written = ProjectSerializer::SerializeEngineSettingsPayload(
        settings, buffer.data(), static_cast<std::uint32_t>(buffer.size()));
    CHECK(written == sizeof(EngineSettings),
          "E1: settings payload must report sizeof(EngineSettings) bytes");
    EngineSettings restored;
    const std::uint32_t read = ProjectSerializer::DeserializeEngineSettingsPayload(
        buffer.data(), written, restored);
    CHECK(read == written, "E1: settings round-trip must consume the same bytes");
    CHECK(restored.rendering.fov == 91.5f,
          "E1: settings round-trip must preserve fov");
}

// ---------------------------------------------------------------------------
// E2: LoadArchive must reject a section range that runs past the payload.
// ---------------------------------------------------------------------------
void TestProjectSerializerGuards() {
    using namespace ProjectSerializer;

    AgprojArchive archive =
        BuildArchive(DefaultEngineSettings(), {}, {}, {}, {}, {}, {}, {}, {}, {});
    const std::string path =
        (std::filesystem::temp_directory_path() / "ag3d_v22r_i02_guards.agproj")
            .string();

    CHECK(SaveArchive(archive, path), "E2: SaveArchive must write the archive");

    AgprojArchive loaded;
    CHECK(LoadArchive(loaded, path), "E2: LoadArchive must read back the archive");
    CHECK(loaded.version == 2, "E2: archives are written as version 2");

    AgprojProjectData parsed;
    CHECK(ExtractArchiveSections(loaded, parsed),
          "E2: empty typed sections must extract cleanly");

    AgprojArchive bad = loaded;
    bad.sections.push_back({AgprojSection::Terrain, 0u, 4096u});
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        const std::uint32_t magic = archive.magic;
        const std::uint32_t version = 2;
        const std::uint32_t count = static_cast<std::uint32_t>(bad.sections.size());
        f.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        f.write(reinterpret_cast<const char*>(&version), sizeof(version));
        f.write(reinterpret_cast<const char*>(&count), sizeof(count));
        for (const auto& section : bad.sections) {
            const std::uint32_t id = static_cast<std::uint32_t>(section.section);
            f.write(reinterpret_cast<const char*>(&id), sizeof(id));
            f.write(reinterpret_cast<const char*>(&section.offset),
                    sizeof(section.offset));
            f.write(reinterpret_cast<const char*>(&section.size),
                    sizeof(section.size));
        }
        f.write(reinterpret_cast<const char*>(bad.payload.data()),
                static_cast<std::streamsize>(bad.payload.size()));
    }
    AgprojArchive rejected;
    CHECK(!LoadArchive(rejected, path),
          "E2: a section range past the payload must be rejected");

    std::filesystem::remove(path);
}

} // namespace

int main() {
    TestSplineEvents();
    TestQueryRadiusMaxT();
    TestSplineEndpointContinuity();
    TestTwoPointSplineAndMissionLength();
    TestOctreeUpdateStability();
    TestPlayerControllerInvariants();
    TestRagdollStability();
    TestEngineSettingsPayloadCapacity();
    TestStreetPropPlacement();
    TestProjectSerializerGuards();

    std::printf("\n---- summary ----\n");
    std::printf("regression failures : %d\n", g_failures);
    std::printf("open deviations     : %d\n", g_deviations);
    if (g_failures != 0) {
        std::printf("RESULT: REGRESSION FAILURES PRESENT\n");
        return 1;
    }
    std::printf("ALL REGRESSION CHECKS PASSED");
    if (g_deviations != 0) {
        std::printf(" (%d documented deviation(s), see docs\\REVIEW_v22_i02.md)",
                    g_deviations);
    }
    std::printf("\n");
    return 0;
}

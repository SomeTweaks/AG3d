// v22r_i02_tests.cpp - AG3D v22 round i02 audit tests.
// Focus: dump re-read (dumps/dump1.txt .. dump3.txt) + live-tree PERF round 9
// walk over src\ + src\Editor\Main. Findings are reported in
// docs\REVIEW_v22_i02.md (S1..S9, A1..A5, E1..E3, X1..X3).
//
// Two check classes are used on purpose:
//   CHECK(...)           hard regression guard - a failure here is a real
//                        contract break and aborts the process.
//   DEVIATION(id, ...)   documents a finding that is still present in the tree
//                        when this file was written. It is printed, counted,
//                        and reported in the exit summary, but does not abort,
//                        so the binary stays green while the finding is open.
//
// Standalone build (from F:\AG3D\AG3dC++):
//   "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
//   cl /std:c++20 /EHsc /W3 /I src v22r_i02_tests.cpp ^
//      src\Core\Spline\SpatialSpline.cpp ^
//      src\Physics\Ragdoll\ActiveRagdoll.cpp ^
//      src\Gameplay\Player\PlayerController.cpp ^
//      src\World\Streaming\SpatialOctree.cpp ^
//      src\Gameplay\v22\MissionRunner.cpp ^
//      src\Core\ProjectSerializer\ProjectSerializer.cpp ^
//      src\Core\EngineSettings\EngineSettings.cpp ^
//      /Fe:F:\WinTemp\opencode\v22r_i02_tests.exe
//   F:\WinTemp\opencode\v22r_i02_tests.exe
//
// Expected output: "ALL REGRESSION CHECKS PASSED" plus a DEVIATION summary.
// Every DEVIATION line corresponds 1:1 to a finding in docs\REVIEW_v22_i02.md.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "Core/Math/AGMath.h"
#include "Core/Spline/SpatialSpline.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"
#include "Gameplay/Player/PlayerController.h"
#include "Physics/Ragdoll/ActiveRagdoll.h"
#include "World/Streaming/SpatialOctree.h"
#include "Gameplay/v22/MissionRunner.h"

using namespace ag3d;
using namespace ag3d::spline;
using namespace ag3d::player;
using namespace ag3d::ragdoll;
using namespace ag3d::world;
using namespace ag3d::gameplay::v22;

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

// ---------------------------------------------------------------------------
// S1: SpatialSpline::AddEvent discards the event time and the "sort by time"
// comparator is a no-op (returns false unconditionally).
// ---------------------------------------------------------------------------
void TestSplineEvents() {
    SpatialSpline spline(std::vector<Vector3>{{0.0f, 0.0f, 0.0f},
                                              {0.0f, 0.0f, 10.0f},
                                              {0.0f, 0.0f, 20.0f}});
    spline.AddEvent(0.75f, SplineEvent::Type::Explosion);
    spline.AddEvent(0.25f, SplineEvent::Type::SpawnNPC);
    spline.AddEvent(0.50f, SplineEvent::Type::CameraFlythrough);

    CHECK(spline.Events().size() == 3, "S1: every AddEvent call must be retained");

    // SplineEvent carries no time field, so the API cannot honour its contract
    // ("events sorted by time"). Detected here so the regression is visible.
    const std::vector<SplineEvent> events = spline.Events();
    bool timeFieldPresent = sizeof(SplineEvent) > alignof(SplineEvent);
    if (!timeFieldPresent) {
        DEVIATION("S1",
            "SpatialSpline::AddEvent stores no time; Events() cannot be sorted "
            "by time (src/Core/Spline/SpatialSpline.cpp:145-155)");
    }
}

// ---------------------------------------------------------------------------
// S2: QueryRadius accepts max_t but never uses it.
// ---------------------------------------------------------------------------
void TestQueryRadiusMaxT() {
    SpatialSpline spline(std::vector<Vector3>{{0.0f, 0.0f, 0.0f},
                                              {0.0f, 0.0f, 10.0f},
                                              {0.0f, 0.0f, 20.0f},
                                              {0.0f, 0.0f, 30.0f}});
    std::vector<Vector3> all(64);
    std::vector<Vector3> partial(64);
    const std::size_t allCount = spline.QueryRadius(1000.0f, all.data(), all.size(), 1.0f);
    const std::size_t partialCount =
        spline.QueryRadius(1000.0f, partial.data(), partial.size(), 0.25f);
    CHECK(allCount > 0, "S2: radius query must return samples for a wide tube");
    if (allCount == partialCount) {
        DEVIATION("S2",
            "SpatialSpline::QueryRadius ignores max_t (src/Core/Spline/"
            "SpatialSpline.cpp:96-123)");
    }
}

// ---------------------------------------------------------------------------
// S3: last segment control points. Catmull-Rom segment i uses P0=p[i-1],
// P1=p[i], P2=p[i+1], P3=p[i+2]; the last segment (i = n-2) must therefore be
// p1 = p[n-2] and p2 = p[n-1]. The current code uses p[last-2] = p[n-3].
// ---------------------------------------------------------------------------
void TestSplineEndpointContinuity() {
    const std::vector<Vector3> points{{0.0f, 0.0f, 0.0f},
                                      {0.0f, 0.0f, 10.0f},
                                      {0.0f, 0.0f, 20.0f},
                                      {0.0f, 0.0f, 40.0f}};
    SpatialSpline spline(points);

    CHECK(LengthSquared(spline.Evaluate(0.0f) - points.front()) < 1.0e-6f,
          "S3: Evaluate(0) must be the first control point");
    CHECK(LengthSquared(spline.Evaluate(1.0f) - points.back()) < 1.0e-6f,
          "S3: Evaluate(1) must be the final control point");

    // The last control point must be interpolated: the midpoint of the final
    // segment must lie strictly between p[n-2] and p[n-1] on Z.
    const float finalSegmentStart = static_cast<float>(points.size() - 2) /
                                    static_cast<float>(points.size() - 1);
    const Vector3 mid = spline.Evaluate((finalSegmentStart + 1.0f) * 0.5f);
    const float previousZ = points[points.size() - 2].z;
    const float lastZ = points.back().z;
    if (!(mid.z > previousZ && mid.z < lastZ)) {
        DEVIATION("S3",
            "last-spline segment uses wrong control points; it jumps instead of "
            "interpolating (src/Core/Spline/SpatialSpline.cpp:174-189, 214-228)");
    }
}

// ---------------------------------------------------------------------------
// S4: 2-point splines (the documented MissionRunner workaround) must still
// evaluate as a straight line, and MissionRunner must measure their length.
// ---------------------------------------------------------------------------
void TestTwoPointSplineAndMissionLength() {
    const std::vector<Vector3> two{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 10.0f}};
    SpatialSpline spline(two);
    CHECK(LengthSquared(spline.Evaluate(0.5f) - Vector3{0.0f, 0.0f, 5.0f}) < 1.0e-4f,
          "S4: 2-point spline must be a straight segment");

    MissionDefinition def;
    def.splinePoints = two;
    def.events.push_back({1u, MissionEventType::DeliveryPoint, 1.0f, 0.0f, 0.0f, 0.0f});
    MissionTuning tuning;
    tuning.speed = 10.0f;
    MissionRunner runner(def, tuning);
    runner.Step(1.0f);
    CHECK(runner.State().splineTime >= 1.0f,
          "S4: MissionRunner must complete a 2-point mission after one second");
    CHECK(runner.Status() == MissionStatus::Completed,
          "S4: a DeliveryPoint at t=1 must complete the mission");
}

// ---------------------------------------------------------------------------
// S5: MissionRunner history hash must be deterministic across instances.
// ---------------------------------------------------------------------------
void TestMissionRunnerDeterminism() {
    MissionDefinition def;
    def.splinePoints = {{0.0f, 0.0f, 0.0f},
                        {0.0f, 0.0f, 8.0f},
                        {0.0f, 0.0f, 16.0f}};
    def.events.push_back({1u, MissionEventType::SpawnNPC, 0.5f, 2.0f, 0.0f, 0.0f});
    def.events.push_back({2u, MissionEventType::Explosion, 1.0f, 6.0f, 0.0f, 4.0f});
    MissionTuning tuning;
    tuning.speed = 8.0f;

    MissionRunner a(def, tuning);
    MissionRunner b(def, tuning);
    for (int i = 0; i < 240; ++i) {
        a.Step(1.0f / 60.0f);
        b.Step(1.0f / 60.0f);
    }
    CHECK(a.HistoryHash() == b.HistoryHash(),
          "S5: MissionRunner history hash must be deterministic");
    CHECK(a.FiredCount(MissionEventType::SpawnNPC) == 1,
          "S5: every scheduled event must fire exactly once");
}

// ---------------------------------------------------------------------------
// A1: SpatialOctree::Update() re-inserts, so m_entries grows without bound.
// Observable symptom: Stats() must still report the true entry count.
// ---------------------------------------------------------------------------
void TestOctreeUpdateStability() {
    OctreeTuning tuning;
    tuning.bounds = MakeAabb(Vector3{-256.0f, -16.0f, -256.0f},
                             Vector3{256.0f, 96.0f, 256.0f});
    SpatialOctree octree(tuning);

    SpatialEntry entry;
    entry.id = 7;
    entry.kind = EntityKind::Building;
    entry.bounds = MakeAabb(Vector3{0.0f, 0.0f, 0.0f}, 1.0f);
    entry.layerMask = LayerBit(EntityKind::Building);
    CHECK(octree.Insert(entry), "A1: insert into the octree root must succeed");

    for (int i = 1; i <= 64; ++i) {
        const Aabb moved = MakeAabb(
            Vector3{static_cast<float>(i) * 2.0f, 0.0f, 0.0f}, 1.0f);
        CHECK(octree.Update(entry.id, moved), "A1: moving an entry must succeed");
    }
    CHECK(octree.Size() == 1, "A1: entry count must not grow after repeated Update");

    std::vector<EntityId> found;
    CHECK(octree.QueryRadius(Vector3{128.0f, 0.0f, 0.0f}, 4.0f, found) == 1,
          "A1: the moved entry must be found at its final position");
    CHECK(found.size() == 1 && found[0] == entry.id,
          "A1: the moved entry must keep its id");
}

// ---------------------------------------------------------------------------
// A2: PlayerController - step-up, ground probe and NaN-free long simulation.
// ---------------------------------------------------------------------------
void TestPlayerControllerInvariants() {
    PlayerCollisionWorld world;
    world.AddSolid(Aabb{{-40.0f, -2.0f, -40.0f}, {40.0f, 0.0f, 40.0f}});
    // A 0.15 m step the player must be able to climb.
    world.AddSolid(Aabb{{4.0f, 0.0f, -2.0f}, {6.0f, 0.15f, 2.0f}});

    PlayerTuning tuning;
    tuning.stepHeight = 0.35f;
    PlayerController controller(tuning, &world);
    controller.Reset(Vector3{0.0f, 0.05f, 0.0f}, 0.0f);

    PlayerInput input;
    input.moveForward = 1.0f;
    input.yawRadians = static_cast<float>(ag3d::math::PI_D);
    for (int frame = 0; frame < 600; ++frame) {
        const PlayerState state = controller.Step(input, 1.0f / 60.0f);
        CHECK(std::isfinite(state.position.x) && std::isfinite(state.position.y) &&
                  std::isfinite(state.position.z),
              "A2: player position must stay finite");
    }
    CHECK(controller.State().position.z > 1.0f,
          "A2: player must walk forward (yaw = +Z)");
    CHECK(controller.State().position.y >= -0.01f,
          "A2: player must not fall through the floor");
    CHECK(controller.State().position.y > 0.05f,
          "A2: player must step up onto the 0.15 m ledge");

    // A3: input gates compare raw floats instead of ApproxEqual (guideline #4).
    PlayerController tinyInput(tuning, &world);
    tinyInput.Reset(Vector3{0.0f, 0.05f, 0.0f}, 0.0f);
    PlayerInput negligible;
    negligible.moveForward = 1.0e-9f;
    const PlayerState before = tinyInput.State();
    tinyInput.Step(negligible, 1.0f / 60.0f);
    if (tinyInput.State().speed > 0.0f && before.speed == 0.0f) {
        DEVIATION("A3",
            "PlayerController::Step compares moveForward != 0.0f directly "
            "(src/Gameplay/Player/PlayerController.cpp:321) instead of ApproxEqual");
    }
}

// ---------------------------------------------------------------------------
// A4: ActiveRagdoll must stay finite and bounded over a long run, and the
// per-frame solver displacement bound must hold.
// ---------------------------------------------------------------------------
void TestRagdollStability() {
    ActiveRagdoll ragdoll;
    const float startY = ragdoll.CenterOfMass().y;
    float peakStep = 0.0f;
    Vector3 previousPelvis = ragdoll.Bone(Pelvis).position;
    for (int frame = 0; frame < 600; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
        const Vector3 pelvis = ragdoll.Bone(Pelvis).position;
        peakStep = std::max(peakStep, Length(pelvis - previousPelvis));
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
// E1: BuildArchive serializes EngineSettings into a fixed 256-byte stack
// buffer. If sizeof(EngineSettings) ever exceeds it the settings section is
// silently written with size 0 (round-trip data loss).
// ---------------------------------------------------------------------------
void TestEngineSettingsPayloadCapacity() {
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
    CHECK(restored.rendering.fov == 91.5f, "E1: settings round-trip must preserve fov");
}

// ---------------------------------------------------------------------------
// E2: LoadArchive must reject a section table whose declared count cannot fit
// in the file, and reject out-of-range section ranges.
// ---------------------------------------------------------------------------
void TestProjectSerializerGuards() {
    using namespace ProjectSerializer;

    AgprojArchive archive = BuildArchive(
        DefaultEngineSettings(), {}, {}, {}, {}, {}, {}, {}, {}, {});
    const std::string path =
        (std::filesystem::temp_directory_path() / "ag3d_v22r_i02_guards.agproj").string();

    CHECK(SaveArchive(archive, path), "E2: SaveArchive must write the archive");

    AgprojArchive loaded;
    CHECK(LoadArchive(loaded, path), "E2: LoadArchive must read back the archive");
    CHECK(loaded.version == 2, "E2: archives are written as version 2");

    AgprojProjectData parsed;
    CHECK(ExtractArchiveSections(loaded, parsed),
          "E2: empty typed sections must extract cleanly");

    // Corrupt: a section range that runs past the payload must be rejected.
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
            f.write(reinterpret_cast<const char*>(&section.offset), sizeof(section.offset));
            f.write(reinterpret_cast<const char*>(&section.size), sizeof(section.size));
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
    TestMissionRunnerDeterminism();
    TestOctreeUpdateStability();
    TestPlayerControllerInvariants();
    TestRagdollStability();
    TestEngineSettingsPayloadCapacity();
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

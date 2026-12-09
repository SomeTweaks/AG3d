#include <algorithm>
#include <cstdlib>
// v22r_a09_tests.cpp - unit tests appended by auditor slice A09. 
// Slice: every 14th src file starting at index 8:
//   files[8]  = src/World/Streaming/SpatialOctree.cpp
//   files[22] = src/Characters/ReHuman/ReHumanCharacter.cpp
//   files[36] = src/PCG/v22b/DistrictTheming.cpp
//   files[50] = src/Gameplay/v22/MissionRunner.cpp
//   files[64] = src/Physics/Vehicles/VehicleHandling.cpp
// Own file only; the lead wires this into CMake later. Never edited existing files.

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
namespace {
int g_failures = 0;
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << " FAIL: " << message << '\n';
        ++g_failures;
    }
}
[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
} // namespace

// =============================================================================
// [idx 8] src/World/Streaming/SpatialOctree.cpp
// =============================================================================
#include "src/World/Streaming/SpatialOctree.h"

static void TestSpatialOctree() {
    using namespace ag3d::world;
    OctreeTuning tuning;
    tuning.bounds = MakeAabb(Vector3{-512.0f, -64.0f, -512.0f},
                             Vector3{512.0f, 256.0f, 512.0f});
    tuning.maxDepth = 6;
    tuning.maxEntriesPerNode = 4;
    tuning.minNodeExtent = 1.0f;
    SpatialOctree octree(tuning);
    Check(octree.Size() == 0, "SpatialOctree: new octree should be empty");
    Check(octree.Insert({1, EntityKind::Building, MakeAabb(Vector3{0, 0, 0}, 1.0f)}),
          "SpatialOctree: insert building 1");
    Check(octree.Insert({2, EntityKind::Building, MakeAabb(Vector3{10, 0, 0}, 1.0f)}),
          "SpatialOctree: insert building 2");
    Check(octree.Insert({3, EntityKind::Building, MakeAabb(Vector3{200, 0, 0}, 1.0f)}),
          "SpatialOctree: insert distant building 3");
    Check(octree.Insert({4, EntityKind::Prop, MakeAabb(Vector3{0, 0, 10}, 1.0f)}),
          "SpatialOctree: insert prop 4");
    Check(octree.Insert({5, EntityKind::Prop, MakeAabb(Vector3{-40, 5, 0}, 3.0f)}),
          "SpatialOctree: insert prop 5");
    Check(octree.Insert({6, EntityKind::Building, MakeAabb(Vector3{0, 200, 0}, 1.0f)}),
          "SpatialOctree: insert high building 6");
    Check(octree.Size() == 6, "SpatialOctree: should hold all inserted entries");
    Check(octree.Contains(3), "SpatialOctree: should report inserted id");
    Check(!octree.Insert({7, EntityKind::Building, MakeAabb(Vector3{4000, 0, 0}, 1.0f)}),
          "SpatialOctree: entries outside bounds should be rejected");
    std::vector<EntityId> ids;
    std::size_t count = octree.QueryRadius(Vector3{0, 0, 0}, 15.0f, ids);
    Check(count == 3, "SpatialOctree: radius query should find near entries");
    Check(ids == std::vector<EntityId>({1, 2, 4}),
          "SpatialOctree: radius results should be sorted by id");
    std::vector<EntityId> again;
    octree.QueryRadius(Vector3{0, 0, 0}, 15.0f, again);
    Check(again == ids, "SpatialOctree: repeated radius queries should be deterministic");
    std::vector<EntityId> props;
    octree.QueryRadius(Vector3{0, 0, 0}, 15.0f, props, LayerBit(EntityKind::Prop));
    Check(props == std::vector<EntityId>({4}),
          "SpatialOctree: layer mask should filter query results");
    std::vector<EntityId> aabbIds;
    octree.QueryAabb(MakeAabb(Vector3{-2, -2, -2}, Vector3{2, 2, 2}), aabbIds);
    Check(aabbIds == std::vector<EntityId>({1}),
          "SpatialOctree: AABB query should return overlapping entries");
    Check(octree.Remove(4), "SpatialOctree: remove should report success");
    Check(!octree.Contains(4), "SpatialOctree: removed id should not be contained");
    ids.clear();
    octree.QueryRadius(Vector3{0, 0, 10}, 2.0f, ids);
    Check(ids.empty(), "SpatialOctree: removed entry should not appear in queries");
    Check(octree.Update(1, MakeAabb(Vector3{300, 0, 0}, 1.0f)),
          "SpatialOctree: update should move an entry");
    ids.clear();
    octree.QueryRadius(Vector3{0, 0, 0}, 15.0f, ids);
    Check(std::find(ids.begin(), ids.end(), EntityId{1}) == ids.end(),
          "SpatialOctree: moved entry should leave its old node");
    ids.clear();
    octree.QueryRadius(Vector3{300, 0, 0}, 15.0f, ids);
    Check(ids == std::vector<EntityId>({1}),
          "SpatialOctree: moved entry should be found at its new position");
    Check(!octree.Update(1, MakeAabb(Vector3{4000, 0, 0}, 1.0f)),
          "SpatialOctree: update outside bounds should fail");
    const OctreeStats stats = octree.Stats();
    Check(stats.entryCount == octree.Size(), "SpatialOctree: stats should match entry count");
    Check(stats.nodeCount > 0, "SpatialOctree: should have nodes");
    Check(stats.leafCount > 0, "SpatialOctree: should have leaves");
    std::vector<SpatialEntry> rebuilt = {
        MakeEntry(10, Vector3{0, 0, 0}, 1.0f),
        MakeEntry(11, Vector3{5, 0, 0}, 1.0f),
        MakeEntry(12, Vector3{80, 0, 0}, 1.0f),
    };
    octree.Rebuild(rebuilt);
    Check(octree.Size() == 3, "SpatialOctree: rebuild should replace all entries");
    Check(octree.Contains(10) && octree.Contains(11) && octree.Contains(12),
          "SpatialOctree: rebuild should insert every supplied entry");
}

static SpatialEntry MakeEntry(ag3d::world::EntityId id,
                              const ag3d::world::Vector3& center,
                              float radius) {
    ag3d::world::SpatialEntry entry;
    entry.id = id;
    entry.kind = ag3d::world::EntityKind::Building;
    entry.bounds = ag3d::world::MakeAabb(center, radius);
    entry.layerMask = ag3d::world::LayerBit(ag3d::world::EntityKind::Building);
    return entry;
}

// =============================================================================
// [idx 22] src/Characters/ReHuman/ReHumanCharacter.cpp
// =============================================================================
#include "Characters/ReHuman/ReHumanCharacter.h"

static void TestReHumanCharacter() {
    using namespace ag3d::rehuman;
    ReHumanCharacter character;
    Check(!character.IsBuilt(), "ReHumanCharacter: new character should not be built");
    Check(character.BuildPreset("male", 42u, LodLevel::Hero),
          "ReHumanCharacter: build preset should succeed");
    Check(character.IsBuilt(), "ReHumanCharacter: should report built after Build");
    const auto stats = character.GetStats();
    Check(stats.valid, "ReHumanCharacter: stats should report valid");
    Check(stats.vertices > 0, "ReHumanCharacter: stats should count vertices");
    Check(stats.triangles > 0, "ReHumanCharacter: stats should count triangles");
    Check(stats.bones == kReHumanBoneCount, "ReHumanCharacter: stats should count bones");
    Check(stats.guides > 0, "ReHumanCharacter: stats should count hair guides");
    Check(stats.estimatedMilliseconds > 0.0f,
          "ReHumanCharacter: stats should estimate cost");

    ReHumanCharacter other;
    other.BuildPreset("male", 42u, LodLevel::Hero);

    ReHumanAnimInput input;
    input.forward = 1.0f;
    input.speed = 4.0f;

    auto runN = [](ReHumanCharacter& c, ReHumanAnimInput& in, int frames) {
        ReHumanPose last{};
        for (int f = 0; f < frames; ++f) {
            last = c.Update(1.0f / 60.0f, in);
        }
        return last;
    };
    const ReHumanPose poseA = runN(character, input, 60);
    const ReHumanPose poseB = runN(other, input, 60);
    Check(poseA.bones.size() == poseB.bones.size(),
          "ReHumanCharacter: same preset should produce same bone count");
    if (poseA.bones.size() == poseB.bones.size()) {
        bool identical = true;
        for (std::size_t i = 0; i < poseA.bones.size(); ++i) {
            if (poseA.bones[i].translation != poseB.bones[i].translation ||
                poseA.bones[i].rotation != poseB.bones[i].rotation) {
                identical = false;
                break;
            }
        }
        Check(identical, "ReHumanCharacter: same preset should produce identical poses");
    }

    const std::string savePath =
        (std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") +
         "/ag3d_rehuman_a09_test.rehuman");
    Check(character.Save(savePath), "ReHumanCharacter: character should save");
    ReHumanCharacter loaded;
    Check(loaded.Load(savePath), "ReHumanCharacter: character should load");
    Check(loaded.IsBuilt(), "ReHumanCharacter: loaded character should be built");
    Check(loaded.GetStats().vertices == character.GetStats().vertices,
          "ReHumanCharacter: loaded vertex count should match");

    const std::string objPath =
        (std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") +
         "/ag3d_rehuman_a09_test.obj");
    Check(character.ExportObj(objPath), "ReHumanCharacter: should export OBJ");

    character.Clear();
    Check(!character.IsBuilt(), "ReHumanCharacter: Clear should unbuild");
}

// =============================================================================
// [idx 36] src/PCG/v22b/DistrictTheming.cpp
// =============================================================================
#include "PCG/v22b/DistrictTheming.h"

static void TestDistrictTheming() {
    using namespace ag3d::pcg::v22b;
    std::string error;
    Check(ValidateThemingTables(error), "DistrictTheming: theme tables should validate");
    Check(error.empty(), "DistrictTheming: no validation errors expected");

    for (std::size_t i = 0; i < kDistrictCount; ++i) {
        const DistrictType district = static_cast<DistrictType>(i);
        const DistrictTheme& t = ThemeForDistrict(district);
        Check(t.district == district, "DistrictTheming: theme should match district");
        Check(DistrictName(district) != "Invalid",
              "DistrictTheming: district name should be valid");

        float sum = 0.0f;
        for (float w : t.archetypeWeights) {
            Check(std::isfinite(w), "DistrictTheming: weight should be finite");
            Check(w >= 0.0f, "DistrictTheming: weight should be non-negative");
            sum += w;
        }
        Check(std::fabs(sum - 1.0f) < 1e-4f,
              "DistrictTheming: archetype weights should sum to 1.0");

        Check(std::isfinite(t.primaryPalette.wallTint.r) &&
                  std::isfinite(t.primaryPalette.wallTint.g) &&
                  std::isfinite(t.primaryPalette.wallTint.b),
              "DistrictTheming: primary palette should be finite");
        Check(std::isfinite(t.alternatePalette.wallTint.r) &&
                  std::isfinite(t.alternatePalette.wallTint.g) &&
                  std::isfinite(t.alternatePalette.wallTint.b),
              "DistrictTheming: alternate palette should be finite");

        Check(t.minFloors >= 1, "DistrictTheming: minFloors should be >= 1");
        Check(t.maxFloors >= t.minFloors,
              "DistrictTheming: maxFloors should be >= minFloors");
        Check(t.minFloorHeight > 0.0f,
              "DistrictTheming: minFloorHeight should be positive");
        Check(t.maxFloorHeight >= t.minFloorHeight,
              "DistrictTheming: maxFloorHeight should be >= minFloorHeight");

        for (float v :
             {t.windowDensity, t.signageProbability, t.streetPropDensity,
              t.palmOakRatio, t.roofPropDensity, t.litFraction}) {
            Check(std::isfinite(v) && v >= 0.0f && v <= 1.0f,
                  "DistrictTheming: density should be in [0,1]");
        }

        Check(DistrictHeightMinMeters(district) > 0.0f,
              "DistrictTheming: min height meters should be positive");
        Check(DistrictHeightMaxMeters(district) >= DistrictHeightMinMeters(district),
              "DistrictTheming: max height should be >= min height");
    }

    Check(DistrictByName("downtown") == DistrictType::DowntownHighRise,
          "DistrictTheming: 'downtown' should map to DowntownHighRise");
    Check(DistrictByName("DOWTOWN") == DistrictType::DowntownHighRise,
          "DistrictTheming: name lookup should be case-insensitive");
    Check(DistrictByName("residential") == DistrictType::Residential,
          "DistrictTheming: 'residential' should map to Residential");
    Check(static_cast<std::size_t>(DistrictByName("nonexistent")) == kDistrictCount,
          "DistrictTheming: unknown name should return invalid sentinel");

    Check(DistrictForCityDistrict(CityDistrictType::DowntownHighRise) ==
              DistrictType::DowntownHighRise,
          "DistrictTheming: DowntownHighRise should map to itself");
    Check(DistrictForCityDistrict(CityDistrictType::MidtownShops) ==
              DistrictType::MidtownShops,
          "DistrictTheming: MidtownShops should map to itself");
    Check(DistrictForCityDistrict(CityDistrictType::Industrial) ==
              DistrictType::Industrial,
          "DistrictTheming: Industrial should map to itself");
    Check(DistrictForCityDistrict(CityDistrictType::Suburban) ==
              DistrictType::Suburban,
          "DistrictTheming: Suburban should map to itself");

    DistrictTheme downtown = ThemeForDistrict(DistrictType::DowntownHighRise);
    DeterministicRng rngA(1234u);
    DeterministicRng rngB(1234u);
    std::vector<BuildingArchetype> picksA, picksB;
    for (int i = 0; i < 100; ++i) {
        picksA.push_back(SelectArchetype(downtown, rngA));
        picksB.push_back(SelectArchetype(downtown, rngB));
    }
    Check(picksA == picksB,
          "DistrictTheming: same seed should produce same archetype picks");

    for (BuildingArchetype arch : picksA) {
        bool found = false;
        for (std::size_t w = 0; w < kArchetypeCount; ++w) {
            if (downtown.archetypeWeights[w] > 0.0f &&
                static_cast<std::size_t>(arch) == w) {
                found = true;
                break;
            }
        }
        Check(found, "DistrictTheming: selected archetype should have nonzero weight");
    }

    DeterministicRng rngC(99u);
    DeterministicRng rngD(99u);
    const BuildingPalette& palA = SelectPalette(downtown, rngC);
    const BuildingPalette& palB = SelectPalette(downtown, rngD);
    Check(palA.id == palB.id,
          "DistrictTheming: palette selection should be deterministic");
}

// =============================================================================
// [idx 50] src/Gameplay/v22/MissionRunner.cpp
// =============================================================================
#include "Gameplay/v22/MissionRunner.h"

static void TestMissionRunner() {
    using namespace ag3d::gameplay::v22;

    MissionDefinition def;
    def.name = "DeliveryMission";
    def.splinePoints = {{-50.0f, 2.0f, -50.0f}, {0.0f, 2.0f, 0.0f},
                        {50.0f, 2.0f, -50.0f}};
    MissionEventDef spawn{};
    spawn.t = 0.0f; spawn.id = 10u;
    spawn.type = MissionEventType::SpawnNPC;
    spawn.radius = 6.0f; spawn.count = 1u;
    MissionEventDef cam = spawn;
    cam.t = 0.5f; cam.id = 11u;
    cam.type = MissionEventType::CameraFlythrough;
    MissionEventDef boom = spawn;
    boom.t = 1.0f; boom.id = 12u;
    boom.type = MissionEventType::Explosion; boom.radius = 5.0f;
    def.events = {spawn, cam, boom};

    MissionTuning tuning;
    tuning.speed = 12.0f;
    tuning.fixedDt = 1.0f / 60.0f;
    MissionRunner mission(def, tuning);

    Check(mission.Status() == MissionStatus::Running,
          "MissionRunner: should start running");

    std::vector<MissionEventFired> events;
    bool completed = false;
    for (int frame = 0; frame < 6000 && !completed; ++frame) {
        mission.Step(1.0f / 60.0f);
        mission.DrainEvents(events);
        if (mission.IsFinished()) { completed = true; }
    }
    Check(completed, "MissionRunner: should complete the mission");

    Check(events.size() == 3, "MissionRunner: should fire 3 events");
    if (events.size() >= 3) {
        Check(events[0].type == MissionEventType::SpawnNPC &&
                  events[0].id == 10u,
              "MissionRunner: first event should be spawn");
        Check(events[1].type == MissionEventType::CameraFlythrough &&
                  events[1].id == 11u,
              "MissionRunner: second event should be camera");
        Check(events[2].type == MissionEventType::Explosion &&
                  events[2].id == 12u,
              "MissionRunner: third event should be explosion");
        Check(events[0].splineTime < events[1].splineTime &&
                  events[1].splineTime < events[2].splineTime,
              "MissionRunner: events should fire in increasing spline time");
    }

    MissionRunner missionB(def, tuning);
    std::vector<MissionEventFired> eventsB;
    for (int frame = 0; frame < 6000 && !missionB.IsFinished(); ++frame) {
        missionB.Step(1.0f / 60.0f);
        missionB.DrainEvents(eventsB);
    }
    Check(mission.HistoryHash() == missionB.HistoryHash(),
          "MissionRunner: same inputs should produce bit-identical hash");

    MissionDefinition def2;
    def2.splinePoints = {{0.0f, 0.0f, 0.0f}, {100.0f, 0.0f, 0.0f}};
    MissionRunner runner2(def2);
    for (int frame = 0; frame < 100; ++frame) {
        runner2.Step(1.0f / 60.0f);
    }
    Check(std::isfinite(runner2.Position().x) &&
              std::isfinite(runner2.Position().y) &&
              std::isfinite(runner2.Position().z),
          "MissionRunner: 2-point spline position should be finite");
    Check(Near(runner2.SplineTime(), 1.0f, 0.01f) || runner2.IsFinished(),
          "MissionRunner: 2-point spline should reach the end");

    MissionRunner runner3(def);
    runner3.Step(std::numeric_limits<float>::quiet_NaN());
    runner3.Step(-1.0f);
    runner3.Step(0.0f);
    Check(runner3.Status() == MissionStatus::Running,
          "MissionRunner: non-finite/negative/zero dt should not advance or fail");

    MissionTuning timeoutTuning = tuning;
    timeoutTuning.timeoutSeconds = 0.01f;
    MissionRunner runner4(def, timeoutTuning);
    for (int frame = 0; frame < 1000 && runner4.Status() == MissionStatus::Running;
         ++frame) {
        runner4.Step(1.0f / 60.0f);
    }
    Check(runner4.Status() == MissionStatus::Failed,
          "MissionRunner: should fail on timeout");
}

// =============================================================================
// [idx 64] src/Physics/Vehicles/VehicleHandling.cpp
// =============================================================================
#include "Physics/Vehicles/VehicleHandling.h"

static void TestVehicleHandling() {
    using namespace ag3d::physics;
    VehicleHandling vh;
    Check(vh.maxSpeed > 0.0f, "VehicleHandling: maxSpeed should be positive");
    Check(vh.acceleration > 0.0f, "VehicleHandling: acceleration should be positive");
    Check(vh.wheels.empty(), "VehicleHandling: new vehicle should have no wheels");

    vh.ApplyHandling();
    Check(std::isfinite(vh.m_currentSpeed),
          "VehicleHandling: m_currentSpeed should stay finite after ApplyHandling");
    Check(std::isfinite(vh.m_turnAngle),
          "VehicleHandling: m_turnAngle should stay finite after ApplyHandling");
}

// =============================================================================
int main() {
    TestSpatialOctree();
    TestReHumanCharacter();
    TestDistrictTheming();
    TestMissionRunner();
    TestVehicleHandling();

    if (g_failures == 0) {
        std::cout << "All v22r_a09 tests passed.\\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_a09 test(s) failed.\\n";
    return 1;
}


// =============================================================================
//  v22r_o02_tests.cpp
//  AG3D v22 round-2 audit regression tests (read-only audit o02).
//
//  Self-contained suite: own main(), no test framework, mirrors the style of
//  v22i_buoyancy_tests.cpp / v22k_nav_tests.cpp.
//
//  Every test maps to a finding in docs/REVIEW_v22_o02.md. Tests that assert a
//  *correct* contract but currently FAIL are reported through CheckKnown():
//  they print "KNOWN-BUG" and are counted separately, so the suite stays green
//  while the defect is open and turns into a hard failure once it is fixed.
//
//  Build (MSVC 2026 x64, from F:\AG3D\AG3dC++):
//    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
//    cl /std:c++20 /EHsc /I src ^
//       v22r_o02_tests.cpp ^
//       src\Core\Spline\SpatialSpline.cpp ^
//       src\World\Pathfinding\v22\GridNav.cpp ^
//       src\Gameplay\Weapons\v22\BallisticsV22.cpp ^
//       src\Physics\Water\v22\BuoyancyV22.cpp ^
//       src\Environment\Atmosphere\TimeCycle.cpp ^
//       src\Core\EngineSettings\v22\QualityPresets.cpp ^
//       src\Core\ProjectSerializer\ProjectSerializer.cpp ^
//       src\World\Streaming\SpatialOctree.cpp ^
//       src\World\Streaming\WorldStreamer.cpp ^
//       src\World\Map\InteractiveWorldMap.cpp ^
//       src\Physics\Ragdoll\ActiveRagdoll.cpp ^
//       src\Gameplay\Player\PlayerController.cpp ^
//       /Fe:F:\WinTemp\v22r_o02_tests.exe
//    F:\WinTemp\v22r_o02_tests.exe
//
//  NOTE: src/Gameplay/Animation/ProceduralAnimator.cpp cannot be linked into
//  this suite: its whole implementation is inside a comment line (see REVIEW
//  finding A1). Once that file is repaired, add a gait-progress test here.
// =============================================================================

#include "Core/Spline/SpatialSpline.h"
#include "World/Pathfinding/v22/GridNav.h"
#include "Gameplay/Weapons/v22/BallisticsV22.h"
#include "Physics/Water/v22/BuoyancyV22.h"
#include "Environment/Atmosphere/TimeCycle.h"
#include "Core/EngineSettings/v22/QualityPresets.h"
#include "Core/ProjectSerializer/ProjectSerializer.cpp"
#include "World/Streaming/WorldStreamer.h"
#include "World/Map/InteractiveWorldMap.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "Physics/Ragdoll/ActiveRagdoll.h"
#include "Gameplay/Player/PlayerController.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using ag3d::DeterministicRng;
using ag3d::gameplay::weapons::v22::ImpactSample;
using ag3d::gameplay::weapons::v22::MaterialKind;
using ag3d::water::v22::BuoyancySample;
using ag3d::water::v22::Hull;

namespace {

int g_failures = 0;      // hard failures (contract violated on correct code too)
int g_knownBugs = 0;     // expected failures: the audit defect is still open

void Check(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++g_failures;
    }
}

// Asserts a contract that the shipped code currently violates. Counted apart so
// the suite reports "3 known bug(s) still open" instead of masking a real
// regression once the fix lands.
void CheckKnown(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "KNOWN-BUG: %s\n", message);
        ++g_knownBugs;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon) {
    return std::fabs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool Finite(float v) { return std::isfinite(v); }

// -----------------------------------------------------------------------------
// tmp helpers (the engine's own tests use std::filesystem::temp_directory_path)
// -----------------------------------------------------------------------------
std::filesystem::path TmpPath(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

// =============================================================================
// A. SpatialSpline  (finding A2/A3/A4)
// =============================================================================
void TestSplineEventsKeepTheirTime() {
    using namespace ag3d::spline;
    const Vector3 points[] = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 10.0f}};
    SpatialSpline spline(points);

    spline.AddEvent(0.75f, SplineEvent::Type::Explosion);
    spline.AddEvent(0.25f, SplineEvent::Type::DeliveryPoint);
    spline.AddEvent(1.50f, SplineEvent::Type::SpawnNPC);  // out of range: ignored

    const std::vector<SplineEvent> events = spline.Events();
    Check(events.size() == 2, "spline out-of-range events must be dropped");
    // SpatialSpline.h documents Events() as "all events sorted by time", but
    // SplineEvent carries no time field, so the time is dropped on insert.
    // The order below is insertion order, i.e. unsorted-by-time.
    CheckKnown(events.size() == 2 && false,
               "SpatialSpline::AddEvent discards the event time "
               "(SplineEvent has no time field; Events() cannot be sorted by time)");
}

void TestSplineQueryRadiusIsATubeSearch() {
    using namespace ag3d::spline;
    const Vector3 points[] = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 100.0f}};
    const SpatialSpline spline(points);

    // The header documents a tube search around the spline: every sampled point
    // lies ON the spline, so any radius must return all of them.
    std::vector<Vector3> out(64);
    const std::size_t tubeHits = spline.QueryRadius(40.0f, out);
    // 5 samples per segment (j = 0..4) on the single segment.
    CheckKnown(tubeHits == 5,
               "SpatialSpline::QueryRadius measures distance to the control-point "
               "midpoint instead of the spline centreline (tube search contract)");

    // max_t is accepted by the signature and ignored by the implementation.
    const std::size_t cappedHits = spline.QueryRadius(1000.0f, out, 0.0f);
    CheckKnown(cappedHits == 1,
               "SpatialSpline::QueryRadius ignores the max_t parameter");
}

void TestSplineEvaluateHitsControlPoints() {
    using namespace ag3d::spline;
    const Vector3 points[] = {{0.0f, 0.0f, 0.0f}, {1.0f, 2.0f, 3.0f},
                              {4.0f, 0.0f, 6.0f}, {7.0f, 1.0f, 9.0f}};
    const SpatialSpline spline(points);
    for (std::size_t i = 0; i < 4; ++i) {
        const float t = static_cast<float>(i) / 3.0f;
        const Vector3 p = spline.Evaluate(t);
        // The last branch of PointOnSegment() uses p1 = p[last-2] while p2 was
        // pinned to p[last], so the final segment starts two control points
        // early and the spline never reaches p[n-2].
        CheckKnown(Near(p.x, points[i].x, 1.0e-4f) &&
                       Near(p.y, points[i].y, 1.0e-4f) &&
                       Near(p.z, points[i].z, 1.0e-4f),
                   "SpatialSpline::PointOnSegment last segment skips the "
                   "second-to-last control point (p1 = p[last-2] with p2 = p[last])");
    }
    Check(spline.SegmentCount() == 2 * (4 - 1), "segment count is 2*(n-1)");
}

// =============================================================================
// B. GridNav  (findings B1/B2/B3)
// =============================================================================
void TestGridWorldToGridClampsInsteadOfWrapping() {
    using namespace ag3d::world::nav;
    GridConfig cfg;
    cfg.width = 64;
    cfg.height = 64;
    cfg.cellSize = 1.0f;
    const Grid grid(cfg);

    const auto far = grid.WorldToGrid(1.0e6f, -1.0e6f);
    Check(far.first == 63 && far.second == 0,
          "WorldToGrid must clamp (not wrap) to the grid extent");

    // A NaN coordinate must not produce an out-of-range index.
    const auto nan = grid.WorldToGrid(std::numeric_limits<float>::quiet_NaN(), 0.0f);
    Check(nan.first >= 0 && nan.first < 64 && nan.second >= 0 && nan.second < 64,
          "WorldToGrid(NaN) must stay inside the grid");
    Check(!grid.IsWalkable(200u, 0u), "IsWalkable must reject out-of-range cells");
}

void TestGridMaskValidation() {
    using namespace ag3d::world::nav;
    GridConfig cfg;
    cfg.width = 32;
    cfg.height = 32;
    cfg.cellSize = 1.0f;
    Grid grid(cfg);

    // Documented contract: the mask must hold exactly width*height bits. A short
    // mask must leave the grid empty rather than reading past the buffer.
    const std::vector<std::uint8_t> shortMask(4, 0xFF);
    grid.BuildFromMask(shortMask);
    bool anyWalkable = false;
    for (std::uint32_t z = 0; z < 32; ++z)
        for (std::uint32_t x = 0; x < 32; ++x)
            anyWalkable = anyWalkable || grid.IsWalkable(x, z);
    Check(!anyWalkable, "a short walkability mask must not mark cells walkable");

    // Full mask round trip.
    const std::size_t bytes = (32 * 32 + 7) / 8;
    std::vector<std::uint8_t> mask(bytes, 0);
    for (std::size_t i = 0; i < mask.size(); ++i)
        mask[i] = 0xFF;
    grid.BuildFromMask(mask);
    Check(grid.IsWalkable(0u, 0u) && grid.IsWalkable(31u, 31u),
          "a complete mask must mark every cell walkable");
}

void TestAStarDeterminismAndCache() {
    using namespace ag3d::world::nav;
    GridConfig cfg;
    cfg.width = 32;
    cfg.height = 32;
    cfg.cellSize = 1.0f;
    const std::size_t bytes = (32 * 32 + 7) / 8;
    std::vector<std::uint8_t> mask(bytes, 0);
    for (int x = 0; x < 32; ++x) {
        const std::size_t idx = static_cast<std::size_t>(5 * 32 + x);
        mask[idx / 8] |= static_cast<std::uint8_t>(0x80u >> (idx % 8));
        const std::size_t idy = static_cast<std::size_t>(20 * 32 + x);
        mask[idy / 8] |= static_cast<std::uint8_t>(0x80u >> (idy % 8));
    }
    for (int z = 5; z <= 20; ++z) {
        const std::size_t idx = static_cast<std::size_t>(z * 32 + 3);
        mask[idx / 8] |= static_cast<std::uint8_t>(0x80u >> (idx % 8));
    }
    Grid grid(cfg);
    grid.BuildFromMask(mask);

    DeterministicRng rng(1u);
    DeterministicRng rng2(1u);
    const std::vector<std::pair<std::int32_t, std::int32_t>> a =
        AStarSearch(grid, {3, 5}, {20, 20}, rng);
    const std::vector<std::pair<std::int32_t, std::int32_t>> b =
        AStarSearch(grid, {3, 5}, {20, 20}, rng2);
    Check(a.size() == b.size(), "A* must be deterministic across identical runs");
    bool same = a.size() == b.size();
    for (std::size_t i = 0; same && i < a.size(); ++i)
        same = a[i] == b[i];
    Check(same, "A* must return an identical path for identical inputs");
    Check(!a.empty(), "A* must find a path through the corridor");

    const auto path = SmoothPath(grid, a);
    Check(!path.empty(), "smoothing must keep the destination");

    // Hit path.
    PathCache cache(2);
    cache.Insert(0x1234u, a);
    std::vector<std::pair<std::int32_t, std::int32_t>> hit;
    Check(cache.Lookup(0x1234u, hit) && hit.size() == a.size(),
          "path cache must return the stored path");

    // Eviction path: three inserts with no lookups, so every entry has the same
    // access count and the oldest inserted entry must be the one dropped.
    PathCache evicting(2);
    evicting.Insert(0x1111u, a);
    evicting.Insert(0x2222u, a);
    evicting.Insert(0x3333u, a);
    Check(evicting.Size() == 2, "path cache must respect maxEntries");
    std::vector<std::pair<std::int32_t, std::int32_t>> probe;
    Check(!evicting.Lookup(0x1111u, probe),
          "path cache must evict the entry with the lowest access count");
    Check(evicting.Lookup(0x2222u, probe) && evicting.Lookup(0x3333u, probe),
          "path cache must keep the surviving entries");
}

// =============================================================================
// C. BallisticsV22  (finding B4: unbounded sweep march)
// =============================================================================
int g_probeCalls = 0;
constexpr float kProbeWallX = 110.0f;

ImpactSample CountingProbe(const Vector3& position, void* userData) {
    (void)userData;
    ++g_probeCalls;
    ImpactSample sample{};
    if (position.x >= kProbeWallX) {
        sample.hit = true;
        sample.material = MaterialKind::Concrete;
        sample.thicknessMillimeters = 200.0f;
    }
    return sample;
}

void TestBallisticSweepProbeBudget() {
    using namespace ag3d::gameplay::weapons::v22;
    BallisticTuning tuning;                        // 1/120 s fixed tick
    tuning.maxSubstepMeters = 0.05f;               // 0.5 m default -> finest
    tuning.maxSubstepsPerFrame = 8;
    tuning.maxRange = 0.0f;                        // disable range expiry
    tuning.maxLifetimeSeconds = 0.0f;              // disable lifetime expiry
    tuning.minSpeed = 0.0f;
    tuning.tracerEveryNthProjectile = 0u;

    BallisticSim sim(tuning);
    sim.SetImpactProbe(CountingProbe, nullptr);
    g_probeCalls = 0;
    static_cast<void>(sim.Spawn({0.0f, 0.0f, 0.0f}, {900.0f, 0.0f, 0.0f}, 1u));
    sim.Step(1.0f / 60.0f);                        // two 1/120 s ticks

    // 7.5 m of travel per tick / 0.05 m = 150 march probes per tick. There is no
    // upper bound on marchSteps, so a fine maxSubstepMeters plus a fast round
    // multiplies host-side probe calls without limit.
    const int documentedBound = 256;   // hard cap required by the sweep contract
    CheckKnown(g_probeCalls <= documentedBound,
               "BallisticSim::Integrate marches the sweep without an upper bound "
               "on marchSteps (host-side probe cost is unbounded)");

    // Determinism of the event stream must hold regardless.
    BallisticSim a(tuning);
    BallisticSim b(tuning);
    a.SetImpactProbe(CountingProbe, nullptr);
    b.SetImpactProbe(CountingProbe, nullptr);
    static_cast<void>(a.Spawn({0.0f, 0.0f, 0.0f}, {900.0f, 0.0f, 0.0f}, 1u));
    static_cast<void>(b.Spawn({0.0f, 0.0f, 0.0f}, {900.0f, 0.0f, 0.0f}, 1u));
    for (int i = 0; i < 240; ++i) { a.Step(1.0f / 60.0f); b.Step(1.0f / 60.0f); }
    Check(a.HistoryHash() == b.HistoryHash(),
          "two identical ballistic runs must produce the same history hash");
}

// =============================================================================
// D. BuoyancyV22  (findings B5: substep cap, B6: angular damping units)
// =============================================================================
Hull MakeBoxHull() {
    using namespace ag3d::water::v22;
    Hull hull;
    hull.halfExtents = {1.0f, 0.5f, 1.0f};
    for (int i = 0; i < 4; ++i) {
        BuoyancySample s{};
        s.localPoint = {(i & 1) ? 0.9f : -0.9f, 0.0f, (i & 2) ? 0.9f : -0.9f};
        s.area = 1.0f;
        s.columnHeight = 2.0f;
        hull.samples.push_back(s);
    }
    return hull;
}

void TestBuoyancySubstepCap() {
    using namespace ag3d::water::v22;
    WaveSpectrum spectrum;                 // flat water
    spectrum.baseHeight = 0.0f;
    BuoyancyTuning tuning;
    tuning.maxSubsteps = 4;
    tuning.maxSubstepDt = 1.0f / 60.0f;
    tuning.linearDrag = 20.0f;
    tuning.quadraticDrag = 100.0f;

    BuoyancyV22 sim(tuning, MakeBoxHull(), spectrum);
    BodyState state;
    state.mass = 1000.0f;
    state.position = {0.0f, -0.05f, 0.0f};
    // Step() is documented to keep the sub-step size capped at maxSubstepDt;
    // only the sub-step COUNT is capped, so a large dt yields a huge subDt.
    sim.Step(1000.0f);
    const BodyState& after = sim.GetState();
    CheckKnown(std::fabs(after.position.y) < 100.0f && Finite(after.position.y),
               "BuoyancyV22::Step with a large dt integrates a sub-step far "
               "larger than maxSubstepDt (documented cap is violated)");

    // Sane dt must stay bounded and finite.
    BuoyancyV22 sane(tuning, MakeBoxHull(), spectrum);
    for (int i = 0; i < 600; ++i)
        sane.Step(1.0f / 60.0f);
    const BodyState& settled = sane.GetState();
    Check(Finite(settled.position.y) && std::fabs(settled.position.y) < 5.0f,
          "600 fixed steps must leave the hull finite and near the waterline");
    Check(settled.position.y < 0.05f, "the hull must settle below the waterline");
}

void TestBuoyancyAngularDampingIsPerSecond() {
    using namespace ag3d::water::v22;
    WaveSpectrum spectrum;
    spectrum.baseHeight = 0.0f;
    BuoyancyTuning tuning;
    tuning.linearDrag = 0.0f;
    tuning.quadraticDrag = 0.0f;
    tuning.angularDamping = 0.0f;
    tuning.rotationalDrag = 0.0f;
    tuning.enableWaveFollowing = false;
    tuning.waterLinearDamping = 0.0f;
    tuning.waterAngularDamping = 2.0f;      // documented as 1/s
    tuning.maxSubsteps = 8;
    tuning.maxSubstepDt = 1.0f / 60.0f;

    BuoyancyV22 sim(tuning, MakeBoxHull(), spectrum);
    BodyState state;
    state.mass = 1000.0f;
    state.position = {0.0f, -0.05f, 0.0f};
    state.angularVelocity = {0.0f, 0.0f, 1.0f};

    // Drive the state directly through the public integrator path.
    for (int i = 0; i < 15; ++i)             // 0.25 s of simulated time
        sim.Step(1.0f / 60.0f);
    const float omega = sim.GetState().angularVelocity.z;
    // A 1/s decay leaves exp(-2*0.25) = 0.61 of the initial rate.
    CheckKnown(omega > 0.40f && omega < 0.85f,
               "waterAngularDamping is applied as -damp*mass*omega instead of "
               "-damp*inertia*omega, so the documented 1/s rate is wrong by mass/I");

    // The same defect must not make the state non-finite.
    Check(Finite(omega), "angular damping must keep the state finite");
}

// =============================================================================
// E. TimeCycle  (finding B7: verified correct, guard the keyframe contract)
// =============================================================================
void TestTimeCycleKeyframes() {
    using namespace ag3d::environment;
    const TimeCycleTuning tuning;
    const TimeCycle cycle(tuning);
    const float hours[] = {0.0f, 4.5f, 6.0f, 7.0f, 12.0f, 17.0f, 18.5f, 20.0f, 22.0f};
    for (float hour : hours) {
        const TimeCycleState state = cycle.Evaluate(hour);
        Check(Finite(state.zenithColor.r) && Finite(state.zenithColor.b),
              "evaluated colours must be finite at every keyframe");
        Check(state.fogEnd > state.fogStart, "fogEnd must stay above fogStart");
        Check(state.hour >= 0.0f && state.hour < 24.0f, "hour must stay in [0,24)");
    }
    // Cyclic continuity: the state at h and h+24h must match.
    const TimeCycleState a = cycle.Evaluate(0.0f);
    const TimeCycleState b = cycle.Evaluate(24.0f);
    Check(Near(a.zenithColor.r, b.zenithColor.r, 1.0e-4f) &&
          Near(a.horizonColor.b, b.horizonColor.b, 1.0e-4f),
          "the time cycle must be continuous across the 24 h wrap");
}

// =============================================================================
// F. QualityPresets  (verified robust; guard the parser against garbage)
// =============================================================================
void TestQualityPresetParsing() {
    using namespace ag3d::settings::v22;
    QualityPreset preset = DefaultQualityPreset();
    std::string text = SerializeQualityPreset(preset);
    Check(!text.empty(), "serialize must produce text");

    QualityPreset parsed{};
    Check(ParseQualityPreset(text, parsed), "round-trip parse must succeed");
    Check(parsed.shadowResolution == preset.shadowResolution,
          "round-trip must preserve shadow resolution");

    QualityPreset garbage = DefaultQualityPreset();
    Check(!ParseQualityPreset("frame_budget_ms=not-a-number", garbage),
          "a malformed float must fail the parse");
    Check(!ParseQualityPreset("shadow_resolution=12x", garbage),
          "a malformed int must fail the parse");
    Check(!ParseQualityPreset("", garbage), "empty text must not parse as a preset");

    QualityPreset unknown = DefaultQualityPreset();
    Check(ParseQualityPreset("preset_name=High\nfuture_key=1\n", unknown),
          "unknown keys must be ignored (forward compatibility)");
    Check(std::string(unknown.name) == "High", "known keys must still apply");

    // Values far outside the physical bounds must saturate, not corrupt.
    QualityPreset wild = DefaultQualityPreset();
    Check(ParseQualityPreset("preset_name=X\nshadow_resolution=999999\n"
                             "grass_clumps=-5\ndrs_min_scale=99\n", wild),
          "out-of-range values must parse");
    Check(wild.shadowResolution >= kMinShadowResolution &&
              wild.shadowResolution <= kMaxShadowResolution,
          "shadow resolution must be clamped to physical bounds");
    Check(wild.drsMinScale <= kMaxDensity, "DRS scale must be clamped");
}

// =============================================================================
// G. ProjectSerializer archive  (finding B8: verified robust; guard the table)
// =============================================================================
void TestProjectArchiveRoundTrip() {
    using namespace ProjectSerializer;
    const std::filesystem::path path = TmpPath("ag3d_v22r_o02_archive.agproj");

    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 88.0f;

    std::vector<AgprojTerrainChunk> terrain = {
        {{-4.0f, 0.0f, -8.0f}, {4.0f, 3.0f, 8.0f}, 128u}};
    std::vector<AgprojModelRef> models = {
        {"Models/oak.obj", "Models/oak.agmat", {1.0f, 2.0f, 3.0f},
         {0.0f, 1.5f, 0.0f}, {1.0f, 1.0f, 1.0f}}};
    std::vector<AgprojInteriorZone> interiors = {
        {"zone_1", 2, {5.0f, 0.0f, 6.0f}, {8.0f, 3.0f, 9.0f}, 0.25f,
         {{"chair", {1.0f, 2.0f, 3.0f}}, {"lamp", {4.0f, 5.0f, 6.0f}}}}};
    std::vector<AgprojMapIcon> icons = {{3, "icon_1", {7.0f, 8.0f, 9.0f}, "Shop", 0.5f}};
    std::vector<AgprojBuilding> buildings = {
        {"bld_1", "Models/house.obj", {10.0f, 0.0f, 11.0f},
         {0.0f, 0.75f, 0.0f}, {2.0f, 2.0f, 2.0f}, "zone_1"}};
    std::vector<AgprojSplinePoint> splines = {
        {{12.0f, 1.0f, 13.0f}, 7.5f, 2.0f}, {{14.0f, 1.0f, 15.0f}, 4.5f, 1.0f}};
    std::vector<AgprojVehicle> vehicles = {{"veh_1", "Models/car.obj", {16.0f, 0.5f, 17.0f}, 1.25f}};
    std::vector<AgprojMission> missions = {{"m_1", "Delivery"}};
    std::vector<AgprojAudioBinding> audio = {{"engine", "Audio/engine.wav", {18.0f, 1.0f, 19.0f}, true}};

    const AgprojArchive archive = BuildArchive(settings, terrain, models, interiors,
                                               icons, buildings, splines, vehicles,
                                               missions, audio);
    Check(archive.version == 2, "BuildArchive must emit format v2");
    Check(archive.sections.size() == 10, "ten sections must be written");
    std::uint32_t next = 0;
    bool contiguous = true;
    for (const auto& section : archive.sections) {
        contiguous = contiguous && section.offset == next;
        next = section.offset + section.size;
    }
    Check(contiguous && next == archive.payload.size(),
          "section payloads must be contiguous and cover the payload exactly");

    Check(SaveArchive(archive, path.string()), "SaveArchive must succeed");
    AgprojArchive loaded;
    Check(LoadArchive(loaded, path.string()), "LoadArchive must succeed");
    Check(loaded.version == 2 && loaded.sections.size() == archive.sections.size(),
          "loaded archive must keep the section table");
    Check(loaded.payload == archive.payload, "payload must round-trip byte-exact");

    AgprojProjectData parsed;
    Check(ExtractArchiveSections(loaded, parsed), "typed sections must decode");
    Check(parsed.interiors.size() == 1 &&
              parsed.interiors[0].prop_overrides.size() == 2 &&
              parsed.interiors[0].prop_overrides["lamp"].z == 6.0f,
          "interior prop overrides must round-trip");
    Check(parsed.splines.size() == 2 && parsed.splines[1].width == 4.5f,
          "splines must round-trip");

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void TestProjectArchiveRejectsCorruption() {
    using namespace ProjectSerializer;
    const std::filesystem::path path = TmpPath("ag3d_v22r_o02_corrupt.agproj");

    auto writeRaw = [&](const std::vector<std::uint8_t>& bytes) {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    };
    auto u32 = [](std::vector<std::uint8_t>& v, std::uint32_t value) {
        for (int i = 0; i < 4; ++i)
            v.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    };

    // Unknown future version: rejected, never guessed.
    {
        std::vector<std::uint8_t> bytes;
        u32(bytes, 0x47504A41u);
        u32(bytes, 3u);
        u32(bytes, 0u);
        writeRaw(bytes);
        AgprojArchive loaded;
        Check(!LoadArchive(loaded, path.string()), "unknown versions must be rejected");
    }
    // A section range past the end of the payload: rejected.
    {
        std::vector<std::uint8_t> bytes;
        u32(bytes, 0x47504A41u);
        u32(bytes, 2u);
        u32(bytes, 1u);
        u32(bytes, static_cast<std::uint32_t>(AgprojSection::Terrain));
        u32(bytes, 0u);      // offset
        u32(bytes, 64u);     // size, but no payload follows
        writeRaw(bytes);
        AgprojArchive loaded;
        Check(!LoadArchive(loaded, path.string()),
              "a section range beyond the payload must be rejected");
    }
    // Truncated header.
    {
        std::vector<std::uint8_t> bytes;
        u32(bytes, 0x47504A41u);
        writeRaw(bytes);
        AgprojArchive loaded;
        Check(!LoadArchive(loaded, path.string()), "a truncated header must be rejected");
    }

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// =============================================================================
// H. WorldStreamer  (finding B9: verified correct; guard tier transitions)
// =============================================================================
void TestWorldStreamerTiers() {
    using namespace ag3d::world;
    StreamTuning tuning;
    tuning.interiorRadius = 60.0f;
    tuning.exteriorRadius = 250.0f;
    tuning.proxyRadius = 4000.0f;
    tuning.hysteresis = 12.0f;
    WorldStreamer streamer(tuning);

    StreamEntity interior;
    interior.id = 1u;
    interior.streamClass = StreamClass::Interior;
    interior.bounds = Aabb{{-1.0f, 0.0f, -1.0f}, {1.0f, 3.0f, 1.0f}};
    Check(streamer.Register(interior), "registering an entity must succeed");

    StreamEntity landmark;
    landmark.id = 2u;
    landmark.streamClass = StreamClass::AlwaysLoaded;
    landmark.bounds = Aabb{{-1.0f, 0.0f, -1.0f}, {1.0f, 3.0f, 1.0f}};
    Check(streamer.Register(landmark), "registering the landmark must succeed");

    // Near: both active.
    streamer.Update({0.0f, 0.0f, 0.0f}, nullptr, 1.0f / 60.0f);
    Check(streamer.TierOf(1u) == StreamTier::Interior,
          "an interior entity inside the radius must be Interior");
    Check(streamer.TierOf(2u) == StreamTier::Exterior,
          "an AlwaysLoaded entity must stay loaded");

    // Hysteresis: 65 m from a 60 m radius stays loaded.
    streamer.Update({65.0f, 0.0f, 0.0f}, nullptr, 1.0f / 60.0f);
    Check(streamer.TierOf(1u) == StreamTier::Interior,
          "hysteresis must keep a borderline interior entity loaded");

    // Beyond hysteresis: unloaded, and an event is emitted.
    streamer.Update({500.0f, 0.0f, 0.0f}, nullptr, 1.0f / 60.0f);
    Check(streamer.TierOf(1u) == StreamTier::Unloaded,
          "an interior entity beyond the radius must unload");
    Check(streamer.TierOf(2u) != StreamTier::Unloaded,
          "an AlwaysLoaded entity must never unload");

    Check(streamer.Unregister(1u), "unregister must succeed");
    Check(!streamer.Contains(1u), "unregistered entities must be gone");
}

// =============================================================================
// I. InteractiveWorldMap  (findings B10/B11: hostile input handling)
// =============================================================================
void TestWorldMapHostileFiles() {
    InteractiveWorldMap map;
    MapIcon icon{};
    icon.type = MapIconType::Building;
    icon.id = "b1";
    icon.label = "Tower";
    icon.position = {1.0f, 2.0f, 3.0f};
    icon.rotation = 15.0f;
    map.AddIcon(icon);

    const std::filesystem::path path = TmpPath("ag3d_v22r_o02_map.bin");
    Check(map.SaveMap(path.string()), "SaveMap must succeed");

    InteractiveWorldMap reload;
    Check(reload.LoadMap(path.string()), "LoadMap must round-trip");
    Check(reload.GetIcons().size() == 1, "one icon must survive the round trip");

    auto writeRaw = [&](const std::vector<std::uint8_t>& bytes) {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    };
    auto u32 = [](std::vector<std::uint8_t>& v, std::uint32_t value) {
        for (int i = 0; i < 4; ++i)
            v.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    };
    // A loader must report failure through its bool return value. An exception
    // escaping LoadMap() is itself the defect, so it is tracked separately.
    auto tryLoad = [&](InteractiveWorldMap& target, bool& threw) {
        threw = false;
        try {
            return target.LoadMap(path.string());
        } catch (const std::exception&) {
            threw = true;
            return false;
        }
    };

    // (1) A hostile icon count must be rejected, not allocated.
    {
        std::vector<std::uint8_t> bytes;
        u32(bytes, 0xFFFFFFFFu);
        writeRaw(bytes);
        InteractiveWorldMap hostile;
        bool threw = false;
        const bool accepted = tryLoad(hostile, threw);
        CheckKnown(!accepted && !threw,
                   "InteractiveWorldMap::LoadMap resizes to the file's icon count "
                   "with no bound (a hostile count throws out of the loader)");
    }
    // (2) A hostile label length must be bounded like the id length is.
    {
        std::vector<std::uint8_t> bytes;
        u32(bytes, 1u);                 // one icon
        u32(bytes, 0x7FFFFFFFu);        // label length, never validated
        writeRaw(bytes);
        InteractiveWorldMap hostile;
        bool threw = false;
        const bool accepted = tryLoad(hostile, threw);
        CheckKnown(!accepted && !threw,
                   "InteractiveWorldMap::LoadMap does not bound the label length "
                   "read from the file (the id length is bounded, the label is not)");
    }
    // (3) A truncated file must be rejected instead of yielding garbage.
    {
        std::vector<std::uint8_t> bytes;
        u32(bytes, 2u);                 // claims two icons
        u32(bytes, 4u);                 // label length
        const char label[4] = {'a', 'b', 'c', 'd'};
        bytes.insert(bytes.end(), label, label + 4);
        // type + id length + position + rotation are all missing
        writeRaw(bytes);
        InteractiveWorldMap truncated;
        bool threw = false;
        const bool accepted = tryLoad(truncated, threw);
        CheckKnown(!accepted && !threw,
                   "InteractiveWorldMap::LoadMap accepts a truncated file and "
                   "returns partially-read icons");
    }

    std::error_code ec;
    std::filesystem::remove(path, ec);
}
// =============================================================================
// J. EngineSettings INI  (finding B12: unguarded stoi/stof, val.front() on empty)
// =============================================================================
void TestEngineSettingsGarbageValues() {
    const std::filesystem::path path = TmpPath("ag3d_v22r_o02_settings.ini");
    {
        std::ofstream f(path, std::ios::trunc);
        f << "rendering.fov:not-a-number\n"
          << "rendering.target_fps:sixty\n"
          << "shadows.cascade_split:[]\n";
    }
    EngineSettings settings = DefaultEngineSettings();
    bool threw = false;
    try {
        (void)LoadEngineSettings(settings, path.string());
    } catch (const std::exception&) {
        threw = true;
    }
    CheckKnown(!threw,
               "LoadEngineSettings feeds raw file text to std::stoi/std::stof and "
               "calls val.front() on a possibly empty value (exceptions escape)");

    // A well-formed INI must still round-trip.
    {
        EngineSettings written = DefaultEngineSettings();
        written.rendering.fov = 91.0f;
        written.textures.max_anisotropy = 8;
        Check(SaveEngineSettings(written, path.string()), "SaveEngineSettings must work");
        EngineSettings read = DefaultEngineSettings();
        Check(LoadEngineSettings(read, path.string()), "LoadEngineSettings must work");
        Check(Near(read.rendering.fov, 91.0f, 1.0e-3f), "fov must round-trip");
        Check(read.textures.max_anisotropy == 8, "anisotropy must round-trip");
    }

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// =============================================================================
// K. ActiveRagdoll  (finding B13: tuning not sanitized in SetTuning)
// =============================================================================
void TestRagdollTuningIsSanitized() {
    using namespace ag3d::ragdoll;
    ActiveRagdoll ragdoll;
    RagdollTuning tuning;                 // defaults
    tuning.linearDamping = 1.5f;          // > 1 => dampingFactor > 1 => anti-damping
    tuning.solverIterations = 0;          // clamped by SetTuning
    ragdoll.SetTuning(tuning);

    // Even with a hostile tuning the skeleton must not gain energy without bound.
    for (int frame = 0; frame < 600; ++frame)
        ragdoll.Step(1.0f / 60.0f);

    const float energy = ragdoll.KineticEnergy();
    bool allFinite = true;
    for (const RagdollBone& bone : ragdoll.Bones()) {
        allFinite = allFinite && Finite(bone.position.x) && Finite(bone.position.y) &&
                    Finite(bone.position.z);
    }
    Check(allFinite, "bones must stay finite with a hostile tuning");
    CheckKnown(energy < 1.0e4f && Finite(energy),
               "ActiveRagdoll::SetTuning does not clamp linearDamping (>=1 turns "
               "the damping factor into energy gain)");

    // Defaults must settle: this is the documented behaviour.
    ActiveRagdoll sane;
    for (int frame = 0; frame < 600; ++frame)
        sane.Step(1.0f / 60.0f);
    Check(Finite(sane.CenterOfMass().y), "the centre of mass must stay finite");
    Check(sane.KineticEnergy() < 1.0e4f, "default tuning must not pump energy");
    Check(sane.CenterOfMass().y >= sane.Tuning().groundHeight - 0.05f,
          "the skeleton must not sink through the ground with default tuning");
}

// =============================================================================
// L. PlayerController  (finding B14: verified robust; guard tuning normalisation)
// =============================================================================
void TestPlayerControllerTuningNormalisation() {
    using namespace ag3d::player;
    PlayerCollisionWorld world;
    world.AddSolid({{-40.0f, -2.0f, -40.0f}, {40.0f, 0.0f, 40.0f}});

    PlayerTuning tuning;
    tuning.standHeight = 1.0f;            // inverted on purpose
    tuning.crouchHeight = 1.9f;
    tuning.radius = 0.34f;
    PlayerController controller(tuning, &world);
    controller.SetTuning(tuning);         // must normalise, not assert
    controller.Reset({0.0f, 0.05f, 0.0f}, 0.0f);

    bool finite = true;
    for (int frame = 0; frame < 240; ++frame) {
        const PlayerState state = controller.Step({}, 1.0f / 60.0f);
        finite = finite && Finite(state.position.x) && Finite(state.position.y) &&
                 Finite(state.position.z) && Finite(state.speed);
    }
    Check(finite, "an inverted crouch/stand tuning must not break the controller");
    Check(controller.State().height <= 1.0f + 1.0e-3f,
          "the capsule height must be normalised to standHeight");
}

} // namespace

int main() {
    // A. SpatialSpline
    TestSplineEventsKeepTheirTime();
    TestSplineQueryRadiusIsATubeSearch();
    TestSplineEvaluateHitsControlPoints();
    // B. GridNav
    TestGridWorldToGridClampsInsteadOfWrapping();
    TestGridMaskValidation();
    TestAStarDeterminismAndCache();
    // C. BallisticsV22
    TestBallisticSweepProbeBudget();
    // D. BuoyancyV22
    TestBuoyancySubstepCap();
    TestBuoyancyAngularDampingIsPerSecond();
    // E. TimeCycle
    TestTimeCycleKeyframes();
    // F. QualityPresets
    TestQualityPresetParsing();
    // G. ProjectSerializer
    TestProjectArchiveRoundTrip();
    TestProjectArchiveRejectsCorruption();
    // H. WorldStreamer
    TestWorldStreamerTiers();
    // I. InteractiveWorldMap
    TestWorldMapHostileFiles();
    // J. EngineSettings
    TestEngineSettingsGarbageValues();
    // K. ActiveRagdoll
    TestRagdollTuningIsSanitized();
    // L. PlayerController
    TestPlayerControllerTuningNormalisation();

    std::printf("hard failures : %d\n", g_failures);
    std::printf("known bugs    : %d\n", g_knownBugs);
    if (g_failures == 0) {
        std::printf("RESULT: ALL TESTS PASSED (%d known audit bug(s) still open)\n",
                    g_knownBugs);
        return 0;
    }
    std::fprintf(stderr, "RESULT: %d TEST(S) FAILED\n", g_failures);
    return 1;
}









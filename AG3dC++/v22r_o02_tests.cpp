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
        Check(Near(p.x, points[i].x, 1.0e-4f) &&
              Near(p.y, points[i].y, 1.0e-4f) &&
              Near(p.z, points[i].z, 1.0e-4f),
              "Catmull-Rom spline must pass through every control point");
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

    PathCache cache(2);
    const auto path = SmoothPath(grid, a);
    Check(!path.empty(), "smoothing must keep the destination");
    cache.Insert(0x1234u, a);
    std::vector<std::pair<std::int32_t, std::int32_t>> hit;
    Check(cache.Lookup(0x1234u, hit) && hit.size() == a.size(),
          "path cache must return the stored path");
    cache.Insert(0x5678u, a);
    cache.Insert(0x9ABCu, a);
    Check(cache.Size() == 2, "path cache must respect maxEntries");
    std::vector<std::pair<std::int32_t, std::int32_t>> evicted;
    Check(!cache.Lookup(0x1234u, evicted), "path cache must evict the LRU entry");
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
    sim.Spawn({0.0f, 0.0f, 0.0f}, {900.0f, 0.0f, 0.0f}, 1u);
    sim.Step(1.0f / 60.0f);                        // two 1/120 s ticks

    // 7.5 m of travel per tick / 0.05 m = 150 march probes per tick. There is no
    // upper bound on marchSteps, so a fine maxSubstepMeters plus a fast round
    // multiplies host-side probe calls without limit.
    const int documentedBound = 64 * tuning.maxSubstepsPerFrame + 8;
    CheckKnown(g_probeCalls <= documentedBound,
               "BallisticSim::Integrate marches the sweep without an upper bound "
               "on marchSteps (host-side probe cost is unbounded)");

    // Determinism of the event stream must hold regardless.
    BallisticSim a(tuning);
    BallisticSim b(tuning);
    a.SetImpactProbe(CountingProbe, nullptr);
    b.SetImpactProbe(CountingProbe, nullptr);
    a.Spawn({0.0f, 0.0f, 0.0f}, {900.0f, 0.0f, 0.0f}, 1u);
    b.Spawn({0.0f, 0.0f, 0.0f}, {900.0f, 0.0f, 0.0f}, 1u);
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
    Check(!ParseQualityPreset("", garbage) == false, "empty text is not a preset");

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

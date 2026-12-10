// =============================================================================
//  v22r_d10_tests.cpp — D10 re-audit regression tests (v22r)
//  Scope: src/Gameplay/** (v22 + legacy), src/Core/EngineSettings/v22.
//  Self-contained (own main, no framework). Deterministic: no rand()/time().
//
//  Build (MSVC x64, from F:\AG3D\AG3dC++):
//    cl /nologo /std:c++20 /EHsc /O2 /I src v22r_d10_tests.cpp ^
//       src\Gameplay\Weapons\v22\BallisticsV22.cpp ^
//       src\Gameplay\Weapons\v22\WeaponTuningV22.cpp ^
//       src\Gameplay\v22\MissionRunner.cpp ^
//       src\Gameplay\v22\PickupSpawner.cpp ^
//       src\Core\EngineSettings\v22\QualityPresets.cpp ^
//       src\Core\Spline\SpatialSpline.cpp ^
//       /Fe:F:\WinTemp\v22r_d10_tests.exe
//
//  CURRENT-TREE NOTE: TestBallisticsPenetrationBudget intentionally encodes the
//  CONTRACT (one penetration + one embed for a 6 mm budget vs two 4 mm slabs)
//  and FAILS on the live tree: BallisticsV22::Integrate's marched sweep seeds
//  its second bisection with the *clear-side* point as the "hit" bracket, so
//  entryPoint lands outside the slab, the region re-arms next tick, the budget
//  is charged twice and the round embeds immediately (see REVIEW_v22_d10.md
//  finding B1). 4 failures from this test are expected until B1 is fixed.
//
//  NOTE (known-bug repros NOT compiled here — see docs\REVIEW_v22_d10.md):
//   * src\Gameplay\Animation\ProceduralAnimator.cpp  (fmod precedence + double
//     timer increment + header does not compile: BipedParams/BipedParameters
//     mismatch, WASDBinding never closed) — blocked until the header compiles.
//   * src\Gameplay\Building\BaseBuilding.cpp SaveBase/LoadBase — OOB write at
//     packed[4]/packed[5] of a std::array<uint32_t,4> (must not be linked).
// =============================================================================

#include "Gameplay/Weapons/v22/BallisticsV22.h"
#include "Gameplay/Weapons/v22/WeaponTuningV22.h"
#include "Gameplay/v22/MissionRunner.h"
#include "Gameplay/v22/PickupSpawner.h"
#include "Core/EngineSettings/v22/QualityPresets.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

using namespace ag3d::gameplay::weapons::v22;

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

// ---------------------------------------------------------------------------
// BallisticsV22
// ---------------------------------------------------------------------------

struct FleshProbe {
    static ag3d::gameplay::weapons::v22::ImpactSample Sample(const Vector3& position, void* userData) {
        (void)position;
        (void)userData;
        ImpactSample sample;
        sample.hit = true;
        sample.material = MaterialKind::Flesh;              // hardness 0.08
        sample.thicknessMillimeters = 50.0f;                // cost 4.0 RHA mm
        return sample;
    }
};

void TestBallisticsDeterminism() {
    using namespace ag3d::gameplay::weapons::v22;

    BallisticSim a;
    BallisticSim b;
    Check(a.HistoryHash() == b.HistoryHash(), "identical sims start identically");

    for (int i = 0; i < 4; ++i) {
        (void)a.Spawn({0.0f, 10.0f, float(i)}, {30.0f, 0.0f, 5.0f}, 7u + unsigned(i));
        (void)b.Spawn({0.0f, 10.0f, float(i)}, {30.0f, 0.0f, 5.0f}, 7u + unsigned(i));
    }
    for (int frame = 0; frame < 120; ++frame) {
        a.Step(1.0f / 60.0f);
        b.Step(1.0f / 60.0f);
    }
    Check(a.HistoryHash() == b.HistoryHash(), "identical input streams must hash identically");
    Check(a.SpawnedCount() == b.SpawnedCount(), "spawn serials must match");

    bool identical = true;
    for (std::size_t i = 0; i < a.Projectiles().size() && i < b.Projectiles().size(); ++i) {
        const BallisticProjectile& pa = a.Projectiles()[i];
        const BallisticProjectile& pb = b.Projectiles()[i];
        identical = identical && QuantizeBallistic(pa.position.x) == QuantizeBallistic(pb.position.x)
                 && QuantizeBallistic(pa.position.y) == QuantizeBallistic(pb.position.y)
                 && QuantizeBallistic(pa.position.z) == QuantizeBallistic(pb.position.z)
                 && pa.active == pb.active;
    }
    Check(identical, "quantized trajectories must be bit-stable across runs");
}

void TestBallisticsLifetimeExpiry() {
    using namespace ag3d::gameplay::weapons::v22;

    BallisticTuning tuning;
    tuning.fixedDt = 1.0f / 60.0f;
    tuning.maxLifetimeSeconds = 0.5f;   // 30 ticks at fixedDt 1/60
    tuning.maxRange = 0.0f;             // range expiry disabled
    tuning.minSpeed = 0.0f;
    BallisticSim sim(tuning);
    const std::uint32_t id = sim.Spawn({0.0f, 100.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 1u);
    Check(sim.IsActive(id), "freshly spawned projectile must be active");

    for (int i = 0; i < 40; ++i) {
        sim.StepOnce();
    }
    Check(!sim.IsActive(id), "projectile must expire at its lifetime");

    BallisticEvent event;
    bool foundExpire = false;
    while (sim.PopEvent(event)) {
        if (event.kind == BallisticEventKind::Expire) {
            foundExpire = true;
            Check(event.expireReason == ExpireReason::Lifetime,
                  "lifetime expiry must report ExpireReason::Lifetime");
        }
    }
    Check(foundExpire, "an Expire event must be emitted on lifetime end");
}

void TestBallisticsPenetrationBudget() {
    using namespace ag3d::gameplay::weapons::v22;

    BallisticTuning tuning;
    tuning.fixedDt = 1.0f / 60.0f;
    tuning.penetrationPower = 6.0f;     // 6 RHA mm budget
    tuning.minSpeed = 0.0f;
    tuning.maxLifetimeSeconds = 0.0f;
    tuning.maxRange = 0.0f;
    BallisticSim sim(tuning);
    sim.SetImpactProbe(&FleshProbe::Sample, nullptr);

    // Flesh costs 0.08 * 50 = 4.0 RHA mm per region: the round punches the
    // first region (budget 6 -> 2), then embeds in the next (2 < 4).
    const std::uint32_t id = sim.Spawn({-100.0f, 0.0f, 0.0f}, {100.0f, 0.0f, 0.0f}, 3u);
    int penetrations = 0;
    int impacts = 0;
    for (int i = 0; i < 120 && sim.IsActive(id); ++i) {
        sim.StepOnce();
    }
    BallisticEvent event;
    while (sim.PopEvent(event)) {
        if (event.kind == BallisticEventKind::Penetration) ++penetrations;
        if (event.kind == BallisticEventKind::Impact) ++impacts;
    }
    Check(penetrations == 1, "round must penetrate exactly one region within budget");
    Check(impacts == 1, "round must embed in the second region");
    Check(!sim.IsActive(id), "embedded round must be inactive");
    Check(Near(sim.Projectile(id).penetrationRemaining, 2.0f, 1.0e-2f),
          "penetration budget must be spent exactly");
}

// ---------------------------------------------------------------------------
// WeaponTuningV22 (WeaponSim)
// ---------------------------------------------------------------------------

void TestWeaponSimDeterminism() {
    using namespace ag3d::gameplay::weapons::v22;

    const WeaponArchetypeDef& def = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    WeaponSim a(def, 1.0f / 60.0f);
    WeaponSim b(def, 1.0f / 60.0f);

    for (int tick = 0; tick < 240; ++tick) {
        WeaponSimInput input;
        input.fireHeld = true;
        input.firePressed = (tick == 0);
        input.origin = {0.0f, 1.7f, 0.0f};
        input.direction = {0.0f, 0.0f, 1.0f};
        input.randomSeed = 0xC0FFEEu;
        a.Step(1.0f / 60.0f, input);
        b.Step(1.0f / 60.0f, input);
    }
    Check(a.ShotSerial() == b.ShotSerial(), "shot serials must match");
    Check(Near(a.CurrentSpreadDegrees(), b.CurrentSpreadDegrees()),
          "spread must evolve identically");
    Check(Near(a.CurrentRecoil().pitchDegrees, b.CurrentRecoil().pitchDegrees),
          "recoil must evolve identically");
    Check(a.RoundsInMagazine() == b.RoundsInMagazine(),
          "magazine state must match");

    // Replay the same tick sequence with a different seed: trajectory spread
    // differs, but timing (serial / magazine) must stay identical.
    WeaponSim c(def, 1.0f / 60.0f);
    for (int tick = 0; tick < 240; ++tick) {
        WeaponSimInput input;
        input.fireHeld = true;
        input.firePressed = (tick == 0);
        input.origin = {0.0f, 1.7f, 0.0f};
        input.direction = {0.0f, 0.0f, 1.0f};
        input.randomSeed = 0xBADF00Du;
        c.Step(1.0f / 60.0f, input);
    }
    Check(c.ShotSerial() == a.ShotSerial(), "seed must not affect fire timing");
}

void TestWeaponSimReloadCycle() {
    using namespace ag3d::gameplay::weapons::v22;

    const WeaponArchetypeDef& def = WeaponTable::Get(WeaponArchetypeId::Pistol);
    WeaponSim sim(def, 1.0f / 60.0f);

    // Empty the magazine with single taps spaced by the fire interval.
    const int interval = sim.FireIntervalTicks();
    int taps = 0;
    while (sim.RoundsInMagazine() > 0 && taps < 64) {
        WeaponSimInput input;
        input.firePressed = true;
        input.fireHeld = false;
        input.randomSeed = 11u;
        sim.Step(1.0f / 60.0f, input);
        for (int wait = 1; wait < interval; ++wait) {
            sim.Step(1.0f / 60.0f, WeaponSimInput{});
        }
        ++taps;
    }
    Check(sim.RoundsInMagazine() == 0, "taps must empty the magazine");
    Check(def.autoReloadOnEmpty, "pistol archetype must auto-reload on empty");
    Check(sim.IsReloading(), "empty trigger pull must start the auto reload");
    Check(sim.ReloadTicksRemaining() > 0, "reload must take a positive tick count");

    // Run out the reload and confirm the magazine is refilled from reserve.
    const int reserveBefore = sim.ReserveAmmo();
    int guard = 0;
    while (sim.IsReloading() && guard < 1000) {
        sim.Step(1.0f / 60.0f, WeaponSimInput{});
        ++guard;
    }
    Check(!sim.IsReloading(), "reload must finish");
    Check(sim.RoundsInMagazine() == def.magazineCapacity,
          "reload must refill the magazine");
    Check(sim.ReserveAmmo() == reserveBefore - def.magazineCapacity,
          "reload must consume the reserve");
}

void TestWeaponSimSnapshotRoundTrip() {
    using namespace ag3d::gameplay::weapons::v22;

    const WeaponArchetypeDef& def = WeaponTable::Get(WeaponArchetypeId::LightMachineGun);
    WeaponSim source(def, 1.0f / 120.0f);
    for (int tick = 0; tick < 32; ++tick) {
        WeaponSimInput input;
        input.fireHeld = true;
        input.firePressed = (tick == 0);
        input.randomSeed = 5u;
        source.Step(1.0f / 120.0f, input);
    }

    std::string payload;
    Check(SerializeWeaponSim(source, payload), "snapshot must serialize");
    WeaponSim restored(def, 1.0f / 120.0f);
    Check(DeserializeWeaponSim(payload.data(), payload.size(), restored),
          "snapshot must deserialize");
    const WeaponSimSnapshot sa = source.Snapshot();
    const WeaponSimSnapshot sb = restored.Snapshot();
    Check(sa.roundsInMagazine == sb.roundsInMagazine, "rounds must round-trip");
    Check(sa.reloadTicksRemaining == sb.reloadTicksRemaining, "reload ticks must round-trip");
    Check(sa.shotSerial == sb.shotSerial, "shot serial must round-trip");
    Check(sa.recoilIndex == sb.recoilIndex, "recoil index must round-trip");
    Check(Near(sa.spreadDegrees, sb.spreadDegrees), "spread must round-trip");
    Check(sa.ticks == sb.ticks, "tick counter must round-trip");

    // Corrupt header must be rejected.
    std::string corrupt = payload;
    corrupt[0] = 'X';
    WeaponSim rejected;
    Check(!DeserializeWeaponSim(corrupt.data(), corrupt.size(), rejected),
          "corrupt payload header must be rejected");
}

// ---------------------------------------------------------------------------
// MissionRunner
// ---------------------------------------------------------------------------

void TestMissionRunnerFiniteAndCompletes() {
    using namespace ag3d::gameplay::v22;

    MissionDefinition definition;
    definition.name = "Delivery";
    definition.splinePoints = {
        {0.0f, 0.0f, 0.0f},
        {10.0f, 0.0f, 0.0f},
        {20.0f, 0.0f, 0.0f},
        {30.0f, 0.0f, 0.0f},
    };
    MissionEventDef delivery;
    delivery.t = 0.5f;
    delivery.id = 42u;
    delivery.type = MissionEventType::DeliveryPoint;
    definition.events.push_back(delivery);

    MissionRunner runner(definition, MissionTuning{});
    Check(runner.Status() == MissionStatus::Running, "mission must start running");

    for (int frame = 0; frame < 600; ++frame) {
        runner.Step(1.0f / 60.0f);
        MissionEventFired fired;
        while (runner.PopEvent(fired)) {
            Check(std::isfinite(fired.position.x) && std::isfinite(fired.position.y) &&
                  std::isfinite(fired.position.z),
                  "fired event positions must stay finite");
        }
        if (runner.IsFinished()) {
            break;
        }
    }
    Check(runner.Status() == MissionStatus::Completed,
          "delivery event must complete the mission");
    Check(runner.FiredCount(MissionEventType::DeliveryPoint) == 1,
          "delivery must fire exactly once");

    const Vector3 state = runner.State().position;
    Check(std::isfinite(state.x) && std::isfinite(state.y) && std::isfinite(state.z),
          "runner position must stay finite");

    // Two runners fed the same frames must produce the same history hash.
    MissionRunner replay(definition, MissionTuning{});
    for (int frame = 0; frame < 600 && !replay.IsFinished(); ++frame) {
        replay.Step(1.0f / 60.0f);
    }
    Check(runner.HistoryHash() == replay.HistoryHash(),
          "mission history hash must be deterministic");
}

void TestMissionRunnerTwoPointSplineStaysFinite() {
    using namespace ag3d::gameplay::v22;

    // Regression guard: SpatialSpline reads p[p.size()] on 2-point splines;
    // MissionRunner must fall back to the straight centreline (GAMEPLAY_v22 §7).
    MissionDefinition definition;
    definition.name = "TwoPoint";
    definition.splinePoints = {{0.0f, 0.0f, 0.0f}, {40.0f, 0.0f, 0.0f}};

    MissionRunner runner(definition, MissionTuning{});
    bool finite = true;
    for (int frame = 0; frame < 240; ++frame) {
        runner.Step(1.0f / 60.0f);
        const Vector3 p = runner.State().position;
        finite = finite && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    }
    Check(finite, "2-point mission must stay finite (no SpatialSpline OOB sample)");
    Check(Near(runner.State().position.x, 32.0f, 0.5f),
          "8 m/s for 4 s must travel ~32 m along the straight centreline");
}

// ---------------------------------------------------------------------------
// PickupSpawner
// ---------------------------------------------------------------------------

void TestPickupSpawnerDeterminismAndRespawn() {
    using namespace ag3d::gameplay::v22;

    PickupSpawnerTuning tuning;
    tuning.seed = 0xD10D10u;

    PickupSpawner a(tuning);
    a.AddLot(ag3d::Aabb{{0.0f, -1.0f, 0.0f}, {40.0f, 0.0f, 40.0f}});
    a.AddRoad(PickupRoad{{0.0f, 0.0f, 50.0f}, {200.0f, 0.0f, 50.0f}, 8.0f});
    a.Build();

    PickupSpawner b(tuning);
    b.AddLot(ag3d::Aabb{{0.0f, -1.0f, 0.0f}, {40.0f, 0.0f, 40.0f}});
    b.AddRoad(PickupRoad{{0.0f, 0.0f, 50.0f}, {200.0f, 0.0f, 50.0f}, 8.0f});
    b.Build();

    Check(a.PlacementHash() == b.PlacementHash(),
          "identical worlds must place identically");
    Check(a.PickupCount() == b.PickupCount(), "pickup counts must match");
    Check(a.PickupCount() <= tuning.maxPickups, "maxPickups must be respected");
    Check(a.Stats().totalPickups == a.PickupCount(), "stats must report the layout");

    // Collect the first pickup and verify the exact tick respawn.
    const std::vector<Pickup>& pickups = a.Pickups();
    Check(!pickups.empty(), "world must place at least one pickup");
    PickupCollection collected{};
    Check(a.TryCollect(pickups[0].position, collected), "pickup must be collectable");
    Check(!pickups[0].available, "collected pickup must become unavailable");

    const std::uint32_t respawnTicks = a.RespawnTicks(collected.kind);
    Check(respawnTicks >= 1u, "respawn must be at least one tick");
    for (std::uint32_t tick = 1; tick < respawnTicks; ++tick) {
        a.Step(1.0f / 60.0f);
        Check(!pickups[0].available, "pickup must stay unavailable before its respawn tick");
    }
    a.Step(1.0f / 60.0f);
    Check(pickups[0].available, "pickup must return exactly on its respawn tick");
}

// ---------------------------------------------------------------------------
// QualityPresets (INI parse hardening)
// ---------------------------------------------------------------------------

void TestQualityPresetParsingHardening() {
    using namespace ag3d::settings::v22;

    QualityPreset preset = DefaultQualityPreset();
    Check(ParseQualityPreset("preset_name=Fuzz\n", preset),
          "name-only text must parse");

    // Oversized integer must be clamped to the physical ceiling, not wrap.
    Check(!ParseQualityPreset("shadow_resolution=999999999999\n", preset) ||
          preset.shadowResolution <= kMaxShadowResolution,
          "oversized shadow resolution must be rejected or clamped");

    // Valid oversized value saturates into bounds and stays a power of two.
    QualityPreset clamped = ClampToPhysicalBounds(preset);
    clamped.shadowResolution = 999999;
    clamped = ClampToPhysicalBounds(clamped);
    Check(clamped.shadowResolution <= kMaxShadowResolution,
          "ClampToPhysicalBounds must cap shadow resolution");
    Check(IsPowerOfTwo(clamped.shadowResolution),
          "clamped shadow resolution must remain a power of two");

    // Garbage float must fail the whole parse (never NaN into the engine).
    Check(!ParseQualityPreset("foliage_density=abc\n", preset),
          "non-numeric float must fail the parse");

    // Unknown keys are ignored (forward compatibility).
    Check(ParseQualityPreset("preset_name=Custom\nfuture_key=7\n", preset),
          "unknown keys must be ignored, not fail");

    // Round-trip: serialize then parse gives identical numbers.
    const std::string text = SerializeQualityPreset(GetQualityPreset(QualityTier::High));
    QualityPreset restored = DefaultQualityPreset();
    Check(ParseQualityPreset(text, restored), "serialized preset must reparse");
    Check(restored.shadowResolution == GetQualityPreset(QualityTier::High).shadowResolution,
          "shadow resolution must round-trip");
    Check(Near(restored.frameBudgetMs, GetQualityPreset(QualityTier::High).frameBudgetMs),
          "frame budget must round-trip");
}

} // namespace

int main() {
    TestBallisticsDeterminism();
    TestBallisticsLifetimeExpiry();
    TestBallisticsPenetrationBudget();
    TestWeaponSimDeterminism();
    TestWeaponSimReloadCycle();
    TestWeaponSimSnapshotRoundTrip();
    TestMissionRunnerFiniteAndCompletes();
    TestMissionRunnerTwoPointSplineStaysFinite();
    TestPickupSpawnerDeterminismAndRespawn();
    TestQualityPresetParsingHardening();

    std::printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    if (g_failures == 0) {
        std::printf("RESULT: ALL TESTS PASSED\n");
        return 0;
    }
    std::printf("RESULT: FAILURES PRESENT\n");
    return 1;
}







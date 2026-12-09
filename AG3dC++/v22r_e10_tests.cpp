// =============================================================================
//  v22r_e10_tests.cpp — E10 respawn round 4 (Gameplay) regression tests.
//  Covers: Weapon, Projectile, Explosion, BallisticsV22 (pool guard),
//  WeaponTuningV22 (WeaponSim fixed-tick + snapshot), PickupSpawner,
//  MissionRunner (2-point spline fallback + event firing).
//  Renderer-free; matches *_tests.cpp conventions (Check + exit code).
//  NOTE: F-B1 (BallisticSim::Spawn on empty pool is UB) is intentionally NOT
//  invoked; the test pins the guarded accessors instead.
// =============================================================================
#include "src/Gameplay/Weapons/Weapon.h"
#include "src/Gameplay/Weapons/Projectile.h"
#include "src/Gameplay/Weapons/Explosion.h"
#include "src/Gameplay/Weapons/v22/BallisticsV22.h"
#include "src/Gameplay/Weapons/v22/WeaponTuningV22.h"
#include "src/Gameplay/v22/PickupSpawner.h"
#include "src/Gameplay/v22/MissionRunner.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float eps = 1.0e-3f) {
    return std::fabs(lhs - rhs) <= eps;
}

void TestWeaponFireAndReload() {
    using namespace ag3d::gameplay;
    WeaponTuning tuning;
    tuning.roundsPerMinute = 600.0f;   // 10 Hz
    tuning.magazineCapacity = 3;
    tuning.startingReserveAmmo = 5;
    tuning.automatic = false;
    tuning.autoReloadOnEmpty = true;
    tuning.reloadSeconds = 1.0f;

    Weapon weapon(tuning);
    Check(weapon.RoundsInMagazine() == 3, "weapon should start with a full magazine");

    // One trigger press fires exactly one shot (semi-auto).
    WeaponInput press;
    press.triggerPressed = true;
    WeaponTickResult r = weapon.Update(1.0f / 60.0f, press, {}, {0.0f, 0.0f, 1.0f}, 7u);
    Check(r.shotsFired == 1, "semi-auto press should fire one shot");
    Check(r.shots.size() == 1, "one shot should be emitted");
    Check(weapon.RoundsInMagazine() == 2, "magazine should decrement");

    // Held trigger without a new press must not fire again.
    WeaponInput hold;
    hold.triggerHeld = true;
    r = weapon.Update(0.5f, hold, {}, {0.0f, 0.0f, 1.0f}, 7u);
    Check(r.shotsFired == 0, "semi-auto latch should block held trigger");

    // Drain the magazine; auto-reload must start on the empty press.
    (void)weapon.Update(0.1f, press, {}, {0.0f, 0.0f, 1.0f}, 7u);
    r = weapon.Update(0.1f, press, {}, {0.0f, 0.0f, 1.0f}, 7u);
    Check(weapon.RoundsInMagazine() == 0, "magazine should be empty after two more shots");
    Check(r.reloadStarted, "empty press should auto-reload");
    Check(weapon.IsReloading(), "reload should be in progress");

    // After reload: min(needed=3, reserve) rounds move from reserve.
    r = weapon.Update(1.2f, WeaponInput{}, {}, {0.0f, 0.0f, 1.0f}, 7u);
    Check(r.reloadCompleted, "reload should complete");
    Check(weapon.RoundsInMagazine() == 3, "magazine should refill to capacity");
    Check(weapon.ReserveAmmo() == 2, "reserve should pay for the refill");
}

void TestProjectileGrenadeBounceAndFuse() {
    using namespace ag3d::gameplay;
    ProjectileTuning tuning;
    tuning.type = ProjectileType::Grenade;
    tuning.fuseSeconds = 0.5f;
    tuning.detonateOnGroundImpact = false;
    tuning.restitution = 0.5f;
    tuning.groundFriction = 0.5f;
    tuning.maxLifetimeSeconds = 10.0f;

    Projectile grenade(tuning, {0.0f, 1.0f, 0.0f}, {0.0f, -2.0f, 0.0f});
    ProjectileUpdateContext ctx;
    ctx.collideWithGround = true;
    ctx.groundHeight = 0.0f;

    ProjectileUpdate u = grenade.Update(1.0f / 60.0f, ctx);
    Check(u.hitGround, "grenade should hit the ground plane");
    Check(Near(grenade.Position().y, 0.0f, 0.05f), "grenade should rest at the impact point");
    Check(grenade.Velocity().y > 0.0f, "bounce should invert the vertical velocity");
    Check(!grenade.HasDetonated(), "grenade should not detonate on impact");

    // Run out the fuse: must detonate.
    bool detonated = false;
    for (int i = 0; i < 120 && !detonated; ++i) {
        detonated = grenade.Update(1.0f / 60.0f, ctx).detonated;
    }
    Check(detonated, "grenade fuse should detonate within its window");
    Check(!grenade.IsActive(), "detonated grenade should be inactive");
}

void TestExplosionFalloffAndApply() {
    using namespace ag3d::gameplay;
    ExplosionTuning tuning;
    tuning.blastRadius = 10.0f;
    tuning.innerRadius = 0.0f;
    tuning.maxDamage = 100.0f;
    tuning.minDamage = 0.0f;
    tuning.damageFalloffExponent = 1.0f;
    tuning.impulseMagnitude = 0.0f; // damage-only test

    Explosion explosion(tuning);
    Check(Near(explosion.DamageAtDistance(0.0f), 100.0f), "center should take max damage");
    Check(Near(explosion.DamageAtDistance(5.0f), 50.0f), "linear falloff at half radius");
    Check(Near(explosion.DamageAtDistance(10.0f), 0.0f), "edge should be out of range");

    std::vector<ExplosionTarget> targets;
    ExplosionTarget nearTarget;
    nearTarget.position = {3.0f, 0.0f, 0.0f};
    nearTarget.mass = 2.0f;
    nearTarget.health = 100.0f;
    nearTarget.hasLineOfSight = false; // 0.25x damage multiplier default
    targets.push_back(nearTarget);

    const ExplosionResult result = explosion.Apply({0.0f, 0.0f, 0.0f}, targets);
    Check(result.hits.size() == 1, "one target inside the blast");
    Check(Near(targets[0].health, 100.0f - 70.0f * 0.25f),
        "occluded target should take reduced damage");
}

void TestBallisticSimPoolRecycle() {
    using namespace ag3d::gameplay::weapons::v22;
    BallisticTuning tuning;
    tuning.maxProjectiles = 4;
    tuning.maxLifetimeSeconds = 0.0f;   // no lifetime expiry
    tuning.maxRange = 0.0f;             // no range expiry
    tuning.minSpeed = 0.0f;
    tuning.tracerEveryNthProjectile = 0u;

    BallisticSim sim(tuning);
    Check(sim.ProjectileCapacity() == 4, "pool should match tuning");

    for (int i = 0; i < 6; ++i) {
        const std::uint32_t id = sim.Spawn({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 0u);
        Check(id < 4u, "spawn id must stay inside the pool");
    }
    Check(sim.ActiveProjectileCount() == 4, "oldest slots must be recycled at capacity");
    sim.Step(1.0f / 120.0f);
    Check(sim.ActiveProjectileCount() == 4, "projectiles should stay active without expiry");

    // F-B1 regression (guarded part only): a default-constructed sim must not
    // report capacity and the guarded accessors must be safe.
    BallisticSim unconfigured;
    Check(unconfigured.ProjectileCapacity() == 0,
        "default-constructed sim has an empty pool (Spawn() on it is UB: F-B1)");
    Check(!unconfigured.IsActive(0u), "IsActive on empty pool must be false");
}

void TestWeaponSimTicksAndSnapshot() {
    using namespace ag3d::gameplay::weapons::v22;
    const WeaponArchetypeDef& pistol = WeaponTable::Get(WeaponArchetypeId::Pistol);
    WeaponSim sim(pistol, 1.0f / 60.0f);
    Check(sim.State() == WeaponSimState::Ready, "fresh sim should be ready");

    WeaponSimInput input;
    input.firePressed = true;
    input.direction = {0.0f, 0.0f, 1.0f};
    sim.Step(1.0f / 60.0f, input);
    Check(sim.Result().shotsFired == 1, "one tick should fire one pistol round");
    Check(sim.Result().shots.size() == 1, "shot list should match shotsFired");

    // Fixed-step determinism: two sims stepped identically agree bit-for-bit.
    WeaponSim mirror(pistol, 1.0f / 60.0f);
    mirror.Step(1.0f / 60.0f, input);
    if (sim.Result().shots.size() == 1 && mirror.Result().shots.size() == 1)
    Check(mirror.Result().shots[0].direction.x == sim.Result().shots[0].direction.x &&
          mirror.Result().shots[0].direction.y == sim.Result().shots[0].direction.y &&
          mirror.Result().shots[0].direction.z == sim.Result().shots[0].direction.z,
        "identical sims must produce identical spread directions");

    // Snapshot round-trip preserves the state machine.
    const WeaponSimSnapshot snapshot = sim.Snapshot();
    WeaponSim restored(pistol, 1.0f / 60.0f);
    restored.ApplySnapshot(snapshot);
    Check(restored.RoundsInMagazine() == sim.RoundsInMagazine(),
        "snapshot should restore the magazine");
    Check(restored.ShotSerial() == sim.ShotSerial(), "snapshot should restore the shot serial");
}

void TestPickupSpawnerDeterminismAndRespawn() {
    using namespace ag3d::gameplay::v22;
    PickupSpawnerTuning tuning;
    tuning.maxPickups = 16u;
    tuning.maxPerLot = 2;
    tuning.minSeparation = 1.0f;
    tuning.lotInset = 0.5f;

    PickupSpawner a(tuning);
    a.AddLot(Aabb{{0.0f, 0.0f, 0.0f}, {20.0f, 1.0f, 20.0f}});
    a.AddRoad(PickupRoad{{-5.0f, 0.0f, 30.0f}, {5.0f, 0.0f, 30.0f}, 8.0f});
    a.Reset();

    PickupSpawner b(tuning);
    b.AddLot(Aabb{{0.0f, 0.0f, 0.0f}, {20.0f, 1.0f, 20.0f}});
    b.AddRoad(PickupRoad{{-5.0f, 0.0f, 30.0f}, {5.0f, 0.0f, 30.0f}, 8.0f});
    b.Reset();

    Check(a.PickupCount() == b.PickupCount(), "identical worlds must place identical counts");
    Check(a.PlacementHash() == b.PlacementHash(), "placement hash must be deterministic");
    Check(a.PickupCount() > 0, "spawner should place pickups on lots and roads");

    // Collect a pickup, then verify it respawns after its tick window.
    PickupCollection out;
    bool collected = false;
    const std::vector<Pickup>& pickups = a.Pickups();
    for (const Pickup& pickup : pickups) {
        if (pickup.available && a.TryCollect(pickup.position, out)) {
            collected = true;
            break;
        }
    }
    Check(collected, "standing on a pickup should collect it");
    const std::size_t before = a.Stats().availablePickups;
    for (int i = 0; i < 60 * 40; ++i) {
        a.Step(1.0f / 60.0f);
    }
    Check(a.Stats().availablePickups > before || a.PickupCount() == 0,
        "collected pickups should respawn after their timer");
}

void TestMissionRunnerTwoPointFallback() {
    using namespace ag3d::gameplay::v22;
    MissionDefinition definition;
    definition.name = "StraightLine";
    definition.splinePoints = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 100.0f}};
    MissionEventDef event;
    event.t = 0.5f;
    event.id = 42u;
    event.type = MissionEventType::Explosion;
    definition.events.push_back(event);

    MissionTuning tuning;
    tuning.speed = 100.0f; // reach the end in ~1s of mission time

    MissionRunner runner(definition, tuning);
    // 2-point splines must NOT read out of bounds (upstream SpatialSpline bug
    // is worked around in EvaluateAt/TangentAt).
    for (int i = 0; i < 70; ++i) {
        runner.Step(1.0f / 60.0f);
        if (runner.IsFinished()) break;
    }
    Check(runner.Status() == MissionStatus::Completed,
        "mission should complete at spline end");
    Check(runner.FiredCount(MissionEventType::Explosion) == 1,
        "the midpoint event should fire exactly once");
    MissionEventFired fired;
    bool popped = false;
    while (runner.PopEvent(fired)) {
        if (fired.id == 42u) popped = true;
    }
    Check(popped, "event 42 should be drainable from the FIFO");
}

} // namespace

int main() {
    TestWeaponFireAndReload();
    TestProjectileGrenadeBounceAndFuse();
    TestExplosionFalloffAndApply();
    TestBallisticSimPoolRecycle();
    TestWeaponSimTicksAndSnapshot();
    TestPickupSpawnerDeterminismAndRespawn();
    TestMissionRunnerTwoPointFallback();

    if (g_failures == 0) {
        std::cout << "All v22r E10 gameplay tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " v22r E10 gameplay test(s) failed.\n";
    return 1;
}


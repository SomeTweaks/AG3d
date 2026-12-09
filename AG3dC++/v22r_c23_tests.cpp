// v22r_c23_tests.cpp
// AG3D v22 round-2 gameplay regression suite.
// Determinism + contract tests for the Gameplay modules audited in v22/c23.
//
// Build (from F:\AG3D\AG3dC++):
//   cl /std:c++20 /EHsc /I src v22r_c23_tests.cpp ^
//     src\Gameplay\Weapons\Weapon.cpp ^
//     src\Gameplay\Weapons\Explosion.cpp ^
//     src\Gameplay\Weapons\Projectile.cpp ^
//     src\Gameplay\Weapons\v22\WeaponTuningV22.cpp ^
//     src\Gameplay\Weapons\v22\BallisticsV22.cpp ^
//     src\Gameplay\v22\MissionRunner.cpp ^
//     src\Gameplay\v22\PickupSpawner.cpp ^
//     src\Gameplay\Player\PlayerController.cpp ^
//     /Fe:F:\WinTemp\v22r_c23_tests.exe
//   F:\WinTemp\v22r_c23_tests.exe
//
// NOTE: PlayerController.cpp pulls in AGMath collision helpers (RayHit,
// IntersectRayAabb/Plane, ClosestPointOnSegment, NormalizeAabb). If those
// live in separate translation units, add their .cpp files to the build line.

#include |QUOTE|Gameplay/Weapons/Weapon.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/Explosion.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/Projectile.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/GameplayMath.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/v22/WeaponTuningV22.h|QUOTE|
#include |QUOTE|Gameplay/Weapons/v22/BallisticsV22.h|QUOTE|
#include |QUOTE|Gameplay/v22/MissionRunner.h|QUOTE|
#include |QUOTE|Gameplay/v22/PickupSpawner.h|QUOTE|
#include |QUOTE|Gameplay/Player/PlayerController.h|QUOTE|

#include <cstdint>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace ag3d;

namespace {

int g_failures = 0;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::printf(|QUOTE|FAIL: %s
|QUOTE|, message);
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}
[[nodiscard]] bool NearVec(const Vector3& a, const Vector3& b, float eps = 1e-3f) {
    return Near(a.x, b.x, eps) && Near(a.y, b.y, eps) && Near(a.z, b.z, eps);
}

} // namespace
// test ampersand
int x = 1;
if (x == 1 && x == 1) { int y = 2; }

// boring chunk
int a = 1;
int b = 2;
int c = a + b;
int d = c * 2;
int e = d - 1;
int f = e / 3;
int g = f + 10;
int h = g % 4;
int i = h & 1;
int j = i | 2;
int k = j ^ 3;
int l = k << 1;
int m = l >> 1;
int n = m + n;
int o = n - m;
int p = o * n;
int q = p / o;
int r = q + p;
int s = r - q;
int t = s * r;
int u = t / s;

// piped chunk test
int x = 1;
int y = 2;
int z = x + y;
Require(z == 3, |QUOTE|piped works|QUOTE|);




// ---------------------------------------------------------------------------
// 1. Weapon: determinism, fire rate, magazine, auto-reload
// ---------------------------------------------------------------------------
static void TestWeaponDeterminismAndReload() {
    using namespace ag3d::gameplay;

    WeaponTuning tuning;
    tuning.roundsPerMinute = 600.0f;
    tuning.magazineCapacity = 30;
    tuning.startingReserveAmmo = 60;
    tuning.automatic = true;
    tuning.autoReloadOnEmpty = true;
    tuning.spread.perShotDegrees = 0.0f;
    tuning.spread.recoveryDegreesPerSecond = 0.0f;
    tuning.recoil.points = {{2.0f, 1.0f}};
    tuning.recoil.recoveryDegreesPerSecond = 0.0f;

    WeaponInput input{};
    input.triggerHeld = true;
    input.triggerPressed = true;

    Weapon a(tuning);
    Weapon b(tuning);
    WeaponTickResult ra = a.Update(1.0f / 60.0f, input, {0,0,0}, {0,0,1}, 42u);
    WeaponTickResult rb = b.Update(1.0f / 60.0f, input, {0,0,0}, {0,0,1}, 42u);
    Require(ra.shotsFired == 1 && rb.shotsFired == 1, |QUOTE|weapon fires once on first tick|QUOTE|);
    Require(ra.roundsInMagazine == 29, |QUOTE|magazine decrements|QUOTE|);
    if (ra.shots.size() == 1 && rb.shots.size() == 1) {
        Require(NearVec(ra.shots[0].direction, rb.shots[0].direction), |QUOTE|spread direction is deterministic for identical seed|QUOTE|);
        Require(ra.shots[0].randomSeed == rb.shots[0].randomSeed, |QUOTE|shot seed is deterministic|QUOTE|);
    }

    WeaponTickResult immediate = a.Update(1.0f / 60.0f, input, {0,0,0}, {0,0,1}, 43u);
    Require(immediate.shotsFired == 0, |QUOTE|600 RPM blocks a second shot within one tick|QUOTE|);
}



    Weapon rateTuning = tuning;
    rateTuning.magazineCapacity = 1000;
    rateTuning.startingReserveAmmo = 1000;
    Weapon rateWeapon(rateTuning);
    int shotsThisSecond = 0;
    for (int tick = 0; tick < 60; ++tick) {
        shotsThisSecond += rateWeapon.Update(1.0f / 60.0f, input, {}, {0,0,1}, static_cast<std::uint32_t>(tick)).shotsFired;
    }
    Require(shotsThisSecond >= 9 && shotsThisSecond <= 11, |QUOTE|600 RPM yields about ten rounds per second|QUOTE|);

    WeaponTuning reloadTuning = tuning;
    reloadTuning.magazineCapacity = 1;
    reloadTuning.startingReserveAmmo = 1;
    reloadTuning.reloadSeconds = 1.0f;
    reloadTuning.emptyReloadSeconds = 1.0f;
    Weapon reloadWeapon(reloadTuning);
    WeaponTickResult lastRound = reloadWeapon.Update(1.0f / 60.0f, input, {}, {0,0,1}, 1u);
    Require(lastRound.shotsFired == 1 && lastRound.reloadStarted, |QUOTE|last round starts auto-reload|QUOTE|);
    WeaponInput noInput{};
    WeaponTickResult reloaded = reloadWeapon.Update(1.1f, noInput, {}, {0,0,1}, 2u);
    Require(reloaded.reloadCompleted, |QUOTE|reload completes after its timer|QUOTE|);
    Require(reloaded.roundsInMagazine == 1, |QUOTE|reload transfers reserve|QUOTE|);
    Require(reloaded.reserveAmmo == 0, |QUOTE|reload consumes reserve|QUOTE|);
    WeaponTickResult finalRound = reloadWeapon.Update(1.0f / 60.0f, input, {}, {0,0,1}, 3u);
    Require(finalRound.shotsFired == 1, |QUOTE|reloaded weapon fires again|QUOTE|);
}

// ---------------------------------------------------------------------------
// 2. Explosion: radial falloff, impulse, line-of-sight multiplier
// ---------------------------------------------------------------------------
static void TestExplosionFalloffAndImpulse() {
    using namespace ag3d::gameplay;

    ExplosionTuning tuning;
    tuning.blastRadius = 10.0f;
    tuning.innerRadius = 1.0f;
    tuning.maxDamage = 100.0f;
    tuning.minDamage = 0.0f;
    tuning.damageFalloffExponent = 2.0f;
    tuning.impulseMagnitude = 1000.0f;

    Explosion explosion(tuning);
    Require(Near(explosion.DamageAtDistance(0.0f), 100.0f), |QUOTE|center deals max damage|QUOTE|);
    Require(Near(explosion.DamageAtDistance(10.0f), 0.0f), |QUOTE|edge deals no damage|QUOTE|);
    Require(explosion.DamageAtDistance(5.0f) > 0.0f, |QUOTE|mid radius deals damage|QUOTE|);
    Require(explosion.DamageAtDistance(12.0f) == 0.0f, |QUOTE|outside radius deals no damage|QUOTE|);

    ExplosionTarget center{{0,0,0}, {}, 1.0f, 100.0f, true};
    ExplosionTarget mid{{5,0,0}, {}, 1.0f, 100.0f, true};
    ExplosionTarget outside{{12,0,0}, {}, 1.0f, 100.0f, true};
    std::vector<ExplosionTarget> targets{center, mid, outside};
    ExplosionResult result = explosion.Apply({0,0,0}, targets);
    Require(result.hits.size() == 2, |QUOTE|only in-radius targets are hit|QUOTE|);
    Require(targets[0].health < targets[1].health, |QUOTE|closer target takes more damage|QUOTE|);
    Require(Near(targets[2].health, 100.0f), |QUOTE|outside target untouched|QUOTE|);
    Require(std::fabs(targets[0].velocity.y) > 0.0f, |QUOTE|center target gets upward impulse|QUOTE|);

    ExplosionTarget blocked{{0,0,0}, {}, 1.0f, 100.0f, false};
    std::vector<ExplosionTarget> blockedTargets{blocked};
    ExplosionResult blockedResult = explosion.Apply({0,0,0}, blockedTargets);
    Require(blockedResult.hits.size() == 1, |QUOTE|blocked target still produces a hit record|QUOTE|);
    Require(blockedTargets[0].health > 0.0f, |QUOTE|blocked target takes reduced damage|QUOTE|);
    Require(blockedResult.hits[0].damage < 100.0f, |QUOTE|LOS multiplier reduces damage|QUOTE|);
}



// ---------------------------------------------------------------------------
// 3. Projectile: bullet drop/ground, grenade detonate, homing steer
// ---------------------------------------------------------------------------
static void TestProjectiles() {
    using namespace ag3d::gameplay;

    ProjectileTuning bullet{};
    bullet.type = ProjectileType::Bullet;
    bullet.gravityScale = 1.0f;
    bullet.maxRange = 1000.0f;
    bullet.maxLifetimeSeconds = 5.0f;

    Projectile b(bullet, {0,10,0}, {100,0,0});
    ProjectileUpdateContext ctx{};
    ProjectileUpdate st{};
    for (int step = 0; step < 100; ++step) st = b.Update(0.01f, ctx);
    Require(st.active, |QUOTE|bullet stays in flight|QUOTE|);
    Require(st.position.x > 90.0f, |QUOTE|bullet travels forward|QUOTE|);
    Require(st.position.y < 9.0f, |QUOTE|bullet is affected by gravity|QUOTE|);

    ProjectileTuning grenade = bullet;
    grenade.type = ProjectileType::Grenade;
    grenade.fuseSeconds = 0.5f;
    grenade.detonateOnGroundImpact = true;
    Projectile g(grenade, {0,2,0}, {5,0,0});
    ProjectileUpdate gs{};
    for (int step = 0; step < 100; ++step) gs = g.Update(0.01f, ctx);
    Require(gs.detonated, |QUOTE|grenade detonates on fuse or impact|QUOTE|);
    Require(!gs.active, |QUOTE|detonated grenade is inactive|QUOTE|);

    ProjectileTuning missile = bullet;
    missile.type = ProjectileType::HomingMissile;
    missile.gravityScale = 0.0f;
    missile.homingTurnRateDegreesPerSecond = 720.0f;
    missile.homingAcceleration = 200.0f;
    missile.homingMaxSpeed = 200.0f;
    Projectile m(missile, {0,0,0}, {100,0,0});
    ProjectileUpdateContext hctx{};
    hctx.gravity = {};
    hctx.collideWithGround = false;
    hctx.hasHomingTarget = true;
    hctx.homingTarget = {100,0,100};
    ProjectileUpdate ms{};
    for (int step = 0; step < 100; ++step) ms = m.Update(0.01f, hctx);
    Require(ms.active, |QUOTE|homing missile stays active while guiding|QUOTE|);
    Require(ms.velocity.z > 1.0f, |QUOTE|homing missile steers toward target|QUOTE|);
}

// ---------------------------------------------------------------------------
// 4. v22 WeaponSim: fixed-timestep determinism + snapshot round-trip
// ---------------------------------------------------------------------------
static void TestV22WeaponSimDeterminism() {
    using namespace ag3d::gameplay::weapons::v22;

    WeaponArchetypeDef def = WeaponTable::Get(WeaponArchetypeId::AssaultRifle);
    WeaponSimInput input{};
    input.fireHeld = true;
    input.firePressed = true;
    input.randomSeed = 777u;
    input.origin = {0,0,0};
    input.direction = {0,0,1};

    WeaponSim simA(def, 1.0f / 60.0f);
    WeaponSim simB(def, 1.0f / 60.0f);
    for (int tick = 0; tick < 60; ++tick) {
        simA.Step(1.0f / 60.0f, input);
        simB.Step(1.0f / 60.0f, input);
    }
    WeaponSimSnapshot sa = simA.Snapshot();
    WeaponSimSnapshot sb = simB.Snapshot();
    Require(sa.roundsInMagazine == sb.roundsInMagazine, |QUOTE|WeaponSim deterministic: magazine|QUOTE|);
    Require(sa.reserveAmmo == sb.reserveAmmo, |QUOTE|WeaponSim deterministic: reserve|QUOTE|);
    Require(sa.shotSerial == sb.shotSerial, |QUOTE|WeaponSim deterministic: shot serial|QUOTE|);
    Require(sa.recoilIndex == sb.recoilIndex, |QUOTE|WeaponSim deterministic: recoil index|QUOTE|);
    Require(Near(sa.spreadDegrees, sb.spreadDegrees), |QUOTE|WeaponSim deterministic: spread|QUOTE|);

    std::string serialized;
    Require(SerializeWeaponSim(simA, serialized), |QUOTE|WeaponSim serializes|QUOTE|);
    WeaponSim simC;
    Require(DeserializeWeaponSim(serialized.c_str(), serialized.size(), simC), |QUOTE|WeaponSim deserializes|QUOTE|);
    WeaponSimSnapshot sc = simC.Snapshot();
    Require(sc.roundsInMagazine == sa.roundsInMagazine, |QUOTE|snapshot round-trip preserves magazine|QUOTE|);
    Require(sc.shotSerial == sa.shotSerial, |QUOTE|snapshot round-trip preserves shot serial|QUOTE|);
}



// ---------------------------------------------------------------------------
// 5. v22 BallisticsV22: determinism + bounded pool + maxSpeed clamp
// ---------------------------------------------------------------------------
static void TestV22BallisticsDeterminism() {
    using namespace ag3d::gameplay::weapons::v22;

    BallisticTuning tuning{};
    tuning.fixedDt = 1.0f / 120.0f;
    tuning.maxSubstepsPerFrame = 8;
    tuning.maxSpeed = 2000.0f;
    tuning.baseDamage = 24.0f;
    tuning.maxProjectiles = 64;
    tuning.maxEvents = 256;

    auto spawnAndStep = [&](BallisticSim& sim) {
        sim.Spawn({0,10,0}, {100,0,0}, 1u);
        for (int i = 0; i < 120; ++i) sim.Step(1.0f / 60.0f);
    };

    BallisticSim simA(tuning);
    BallisticSim simB(tuning);
    spawnAndStep(simA);
    spawnAndStep(simB);

    Require(simA.HistoryHash() == simB.HistoryHash(), |QUOTE|Ballistics deterministic: history hash|QUOTE|);
    Require(simA.ActiveProjectileCount() == simB.ActiveProjectileCount(), |QUOTE|Ballistics deterministic: active count|QUOTE|);
    Require(simA.SpawnedCount() == simB.SpawnedCount(), |QUOTE|Ballistics deterministic: spawn count|QUOTE|);

    BallisticSim simC(tuning);
    for (int i = 0; i < 500; ++i) simC.Spawn({0,0,0}, {10,0,0}, static_cast<std::uint32_t>(i));
    Require(simC.ProjectileCapacity() == 64, |QUOTE|pool capped at maxProjectiles|QUOTE|);
    Require(simC.ActiveProjectileCount() <= 64, |QUOTE|active projectiles never exceed capacity|QUOTE|);

    BallisticTuning fast = tuning;
    fast.maxSpeed = 50.0f;
    BallisticSim simD(fast);
    simD.Spawn({0,0,0}, {10000,0,0}, 1u);
    simD.StepOnce();
    Require(Length(simD.Projectile(0).velocity) <= 50.0f + 1e-4f, |QUOTE|velocity clamped to maxSpeed|QUOTE|);
}

// ---------------------------------------------------------------------------
// 6. v22 MissionRunner: determinism + event order + completion + timeout + 2pt spline
// ---------------------------------------------------------------------------
static void TestV22MissionRunnerDeterminism() {
    using namespace ag3d::gameplay::v22;

    MissionDefinition def{};
    def.name = |QUOTE|DeliveryMission|QUOTE|;
    def.splinePoints = {{-50,2,-50}, {0,2,0}, {50,2,-50}};
    MissionEventDef spawn{}; spawn.t = 0.0f; spawn.id = 10u; spawn.type = MissionEventType::SpawnNPC; spawn.radius = 6.0f; spawn.count = 1u;
    MissionEventDef cam = spawn; cam.t = 0.5f; cam.id = 11u; cam.type = MissionEventType::CameraFlythrough;
    MissionEventDef boom = spawn; boom.t = 1.0f; boom.id = 12u; boom.type = MissionEventType::Explosion; boom.radius = 5.0f;
    def.events = {spawn, cam, boom};

    MissionTuning tuning{}; tuning.speed = 12.0f;
    MissionRunner a(def, tuning);
    MissionRunner b(def, tuning);
    for (int i = 0; i < 600; ++i) { a.Step(1.0f / 60.0f); b.Step(1.0f / 60.0f); }

    std::vector<MissionEventFired> ha, hb;
    a.DrainEvents(ha); b.DrainEvents(hb);
    Require(ha.size() == hb.size(), |QUOTE|mission event count deterministic|QUOTE|);
    Require(ha.size() == 3, |QUOTE|three authored events fire|QUOTE|);
    if (ha.size() == 3) {
        Require(ha[0].type == MissionEventType::SpawnNPC && ha[0].id == 10u, |QUOTE|first event is spawn|QUOTE|);
        Require(ha[1].type == MissionEventType::CameraFlythrough && ha[1].id == 11u, |QUOTE|second event is camera|QUOTE|);
        Require(ha[2].type == MissionEventType::Explosion && ha[2].id == 12u, |QUOTE|third event is explosion|QUOTE|);
        Require(Near(ha[0].splineTime, 0.0f) && Near(ha[1].splineTime, 0.5f) && Near(ha[2].splineTime, 1.0f), |QUOTE|events fire at authored spline times|QUOTE|);
    }
    Require(a.HistoryHash() == b.HistoryHash(), |QUOTE|mission history hash deterministic|QUOTE|);
    Require(a.Status() == MissionStatus::Completed, |QUOTE|mission completes at spline end|QUOTE|);
    Require(Near(a.State().position.x, b.State().position.x), |QUOTE|mission position deterministic|QUOTE|);

    MissionTuning tuneT = tuning; tuneT.timeoutSeconds = 0.5f;
    MissionRunner c(def, tuneT);
    for (int i = 0; i < 200; ++i) c.Step(1.0f / 60.0f);
    Require(c.Status() == MissionStatus::Failed, |QUOTE|timeout fails the mission|QUOTE|);

    MissionDefinition two{}; two.splinePoints = {{0,0,0}, {10,0,0}};
    MissionRunner d(two, tuning);
    for (int i = 0; i < 100; ++i) d.Step(1.0f / 60.0f);
    Require(std::isfinite(d.State().position.x) && std::isfinite(d.State().position.z), |QUOTE|2-point spline stays finite|QUOTE|);
}



// ---------------------------------------------------------------------------
// 7. v22 PickupSpawner: determinism + exact respawn + magnet + cap
// ---------------------------------------------------------------------------
static void TestV22PickupSpawnerDeterminism() {
    using namespace ag3d::gameplay::v22;

    PickupSpawnerTuning tuning{};
    tuning.maxPickups = 64;
    tuning.minSeparation = 3.0f;
    tuning.lotInset = 2.0f;
    tuning.maxPerLot = 2;
    tuning.roadSpacing = 40.0f;
    tuning.seed = 0x5EED1234u;

    PickupSpawner spawner(tuning);
    spawner.AddLot(PickupLot{{-10,0,-10},{10,2,10}});
    spawner.AddRoad(PickupRoad{{-50,0,-50},{50,0,-50}, 8.0f});

    PickupSpawner spawnerB(tuning);
    spawnerB.AddLot(PickupLot{{-10,0,-10},{10,2,10}});
    spawnerB.AddRoad(PickupRoad{{-50,0,-50},{50,0,-50}, 8.0f});

    Require(spawner.PlacementHash() == spawnerB.PlacementHash(), |QUOTE|placement hash deterministic|QUOTE|);
    Require(spawner.PickupCount() == spawnerB.PickupCount(), |QUOTE|pickup count deterministic|QUOTE|);
    Require(spawner.PickupCount() > 0, |QUOTE|at least one pickup placed|QUOTE|);
    Require(spawner.PickupCount() <= tuning.maxPickups, |QUOTE|maxPickups cap respected|QUOTE|);

    for (const Pickup& p : spawner.Pickups()) {
        Require(std::isfinite(p.position.x) && std::isfinite(p.position.z), |QUOTE|pickup position finite|QUOTE|);
        Require(p.id != 0u, |QUOTE|pickup id non-zero|QUOTE|);
    }

    std::uint32_t healthTicks = spawner.RespawnTicks(PickupKind::Health);
    Require(healthTicks >= 1u, |QUOTE|respawn ticks >= 1|QUOTE|);
    Require(Near(static_cast<float>(healthTicks) * tuning.fixedDt, 20.0f, 0.02f), |QUOTE|health respawn ~20s|QUOTE|);

    Vector3 nearPos = spawner.Pickups().front().position;
    PickupCollection collected{};
    Require(!spawner.TryCollect(nearPos + Vector3{0,0,tuning.kinds[0].magnetRadius + 0.5f}, collected), |QUOTE|just outside magnet collects nothing|QUOTE|);
    Require(spawner.TryCollect(nearPos, collected), |QUOTE|just inside magnet collects|QUOTE|);
    Require(collected.amount > 0.0f, |QUOTE|collection returns payload|QUOTE|);

    PickupStats stats = spawner.Stats();
    Require(stats.totalPickups == spawner.PickupCount(), |QUOTE|stats total matches|QUOTE|);
    std::uint32_t collectedPerKindSum = 0;
    for (int k = 0; k < 3; ++k) collectedPerKindSum += stats.collectedPerKind[k];
    Require(collectedPerKindSum == stats.collectedTotal, |QUOTE|stats per-kind sum matches total|QUOTE|);
}

// ---------------------------------------------------------------------------
// 8. PlayerController: walk, jump, crouch headroom
// ---------------------------------------------------------------------------
static void TestPlayerControllerLocomotion() {
    using namespace ag3d::player;

    PlayerCollisionWorld world;
    world.AddSolid({{-60,-2,-60},{60,0,60}});
    PlayerController controller({}, &world);
    controller.Reset({0,0.05f,0}, 0.0f);
    for (int f = 0; f < 60; ++f) controller.Step({}, 1.0f / 60.0f);
    Require(controller.State().grounded, |QUOTE|player settles on ground|QUOTE|);
    Require(Near(controller.State().position.y, 0.0f, 0.02f), |QUOTE|feet rest on ground|QUOTE|);

    PlayerInput walk{}; walk.moveForward = 1.0f; walk.yawRadians = 0.0f;
    for (int f = 0; f < 120; ++f) controller.Step(walk, 1.0f / 60.0f);
    Require(controller.State().position.z > 3.0f, |QUOTE|walking moves forward|QUOTE|);
    Require(controller.State().speed > 4.0f, |QUOTE|walking reaches walk speed|QUOTE|);
    Require(controller.State().moveState == PlayerMoveState::Walking, |QUOTE|state reports walking|QUOTE|);

    controller.Reset({0,0.02f,0}, 0.0f);
    for (int f = 0; f < 30; ++f) controller.Step({}, 1.0f / 60.0f);
    PlayerInput jump{}; jump.jumpPressed = true;
    PlayerState launched = controller.Step(jump, 1.0f / 60.0f);
    Require(!launched.grounded && launched.velocity.y > 0.0f, |QUOTE|jump leaves ground with upward velocity|QUOTE|);
    float peak = launched.position.y;
    for (int f = 0; f < 120; ++f) peak = std::max(peak, controller.Step({}, 1.0f / 60.0f).position.y);
    Require(peak > 0.6f, |QUOTE|jump gains meaningful height|QUOTE|);
    Require(controller.State().grounded, |QUOTE|player lands after jump|QUOTE|);

    world.AddSolid({{-2,1.25,-2},{2,3,2}});
    controller.Reset({0,0.02f,0}, 0.0f);
    PlayerInput crouch{}; crouch.crouchHeld = true;
    for (int f = 0; f < 90; ++f) controller.Step(crouch, 1.0f / 60.0f);
    for (int f = 0; f < 90; ++f) controller.Step({}, 1.0f / 60.0f);
    Require(controller.State().crouching, |QUOTE|low ceiling keeps player crouched|QUOTE|);
    Require(controller.State().height < 1.10f, |QUOTE|player stays crouched under ceiling|QUOTE|);
}

// ---------------------------------------------------------------------------
// 9. ProceduralAnimator: determinism (flags latent timer/progress issues)
// ---------------------------------------------------------------------------
static void TestProceduralAnimatorDeterminism() {
    using namespace ag3d::gameplay::animation;

    ProceduralAnimator a(true);
    ProceduralAnimator b(true);
    for (int f = 0; f < 120; ++f) {
        auto oa = a.Advance(1.0f / 60.0f);
        auto ob = b.Advance(1.0f / 60.0f);
        Require(oa.size() == ob.size(), |QUOTE|animator produces fixed bone count|QUOTE|);
        if (oa.size() == ob.size()) {
            for (std::size_t i = 0; i < oa.size(); ++i) {
                Require(std::isfinite(oa[i].position.x) && std::isfinite(oa[i].position.y) && std::isfinite(oa[i].position.z), |QUOTE|animator position finite|QUOTE|);
                Require(std::isfinite(oa[i].rotation.w) && std::isfinite(oa[i].rotation.x) && std::isfinite(oa[i].rotation.y) && std::isfinite(oa[i].rotation.z), |QUOTE|animator rotation finite|QUOTE|);
                Require(NearVec(oa[i].position, ob[i].position), |QUOTE|animator position deterministic|QUOTE|);
                Require(Near(oa[i].rotation.w, ob[i].rotation.w), |QUOTE|animator rotation deterministic|QUOTE|);
            }
        }
    }
}

// ---------------------------------------------------------------------------
int main() {
    TestWeaponDeterminismAndReload();
    TestExplosionFalloffAndImpulse();
    TestProjectiles();
    TestV22WeaponSimDeterminism();
    TestV22BallisticsDeterminism();
    TestV22MissionRunnerDeterminism();
    TestV22PickupSpawnerDeterminism();
    TestPlayerControllerLocomotion();
    TestProceduralAnimatorDeterminism();

    if (g_failures == 0) {
        std::printf(|QUOTE|All v22 round-2 gameplay tests passed.
|QUOTE|);
        return 0;
    }
    std::printf(|QUOTE|%d v22 round-2 gameplay test(s) failed.
|QUOTE|, g_failures);
    return 1;
}


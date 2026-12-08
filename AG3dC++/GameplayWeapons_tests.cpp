#include "Gameplay/Weapons/Explosion.h"
#include "Gameplay/Weapons/Projectile.h"
#include "Gameplay/Weapons/Weapon.h"

#include <cmath>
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

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::abs(lhs - rhs) <= epsilon;
}

[[nodiscard]] ag3d::gameplay::WeaponTuning TestWeaponTuning() {
    ag3d::gameplay::WeaponTuning tuning;
    tuning.roundsPerMinute = 600.0f;
    tuning.magazineCapacity = 30;
    tuning.startingReserveAmmo = 60;
    tuning.automatic = true;
    tuning.spread.hipDegrees = 2.0f;
    tuning.spread.aimDegrees = 2.0f;
    tuning.spread.maxDegrees = 6.0f;
    tuning.spread.perShotDegrees = 0.0f;
    tuning.spread.recoveryDegreesPerSecond = 0.0f;
    tuning.recoil.points = {{2.0f, 1.0f}};
    tuning.recoil.recoveryDegreesPerSecond = 0.0f;
    return tuning;
}

void TestWeapon() {
    using namespace ag3d::gameplay;

    Weapon weapon(TestWeaponTuning());
    WeaponInput input;
    input.triggerHeld = true;
    input.triggerPressed = true;

    const WeaponTickResult first = weapon.Update(1.0f / 60.0f, input, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 12345u);
    Check(first.shotsFired == 1, "weapon should fire exactly once on the first tick");
    Check(first.roundsInMagazine == 29, "weapon magazine should decrement");
    Check(first.shots.size() == 1, "weapon should emit one projectile");
    Check(first.shots[0].direction.z > 0.0f, "weapon shot should travel forward");
    Check(Near(first.viewRecoil.pitchDegrees, 2.0f), "recoil pattern should accumulate pitch");
    Check(Near(first.viewRecoil.yawDegrees, 1.0f), "recoil pattern should accumulate yaw");

    const WeaponTickResult immediate = weapon.Update(1.0f / 60.0f, input, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, 12345u);
    Check(immediate.shotsFired == 0, "fire rate should prevent an immediate second shot");

    WeaponTuning rateTuning = TestWeaponTuning();
    rateTuning.magazineCapacity = 1000;
    rateTuning.startingReserveAmmo = 1000;
    Weapon rateWeapon(rateTuning);
    int shotsThisSecond = 0;
    for (int tick = 0; tick < 60; ++tick) {
        shotsThisSecond += rateWeapon.Update(
            1.0f / 60.0f, input, {}, {0.0f, 0.0f, 1.0f}, static_cast<std::uint32_t>(tick)).shotsFired;
    }
    Check(shotsThisSecond >= 9 && shotsThisSecond <= 11, "600 RPM should fire about ten rounds per second");

    Weapon deterministicA(TestWeaponTuning());
    Weapon deterministicB(TestWeaponTuning());
    const WeaponTickResult shotA = deterministicA.Update(1.0f / 60.0f, input, {}, {0.0f, 0.0f, 1.0f}, 9876u);
    const WeaponTickResult shotB = deterministicB.Update(1.0f / 60.0f, input, {}, {0.0f, 0.0f, 1.0f}, 9876u);
    Check(shotA.shots.size() == 1 && shotB.shots.size() == 1, "determinism test should emit shots");
    if (shotA.shots.size() == 1 && shotB.shots.size() == 1) {
        Check(Near(shotA.shots[0].direction.x, shotB.shots[0].direction.x), "spread X should be deterministic");
        Check(Near(shotA.shots[0].direction.y, shotB.shots[0].direction.y), "spread Y should be deterministic");
        Check(Near(shotA.shots[0].direction.z, shotB.shots[0].direction.z), "spread Z should be deterministic");
    }

    WeaponTuning reloadTuning = TestWeaponTuning();
    reloadTuning.magazineCapacity = 1;
    reloadTuning.startingReserveAmmo = 1;
    reloadTuning.reloadSeconds = 1.0f;
    reloadTuning.emptyReloadSeconds = 1.0f;
    Weapon reloadWeapon(reloadTuning);

    const WeaponTickResult lastRound = reloadWeapon.Update(
        1.0f / 60.0f, input, {}, {0.0f, 0.0f, 1.0f}, 1u);
    Check(lastRound.shotsFired == 1, "reload test should fire its last round");
    Check(lastRound.reloadStarted, "empty magazine should start an automatic reload");

    WeaponInput noInput;
    const WeaponTickResult reloaded = reloadWeapon.Update(
        1.1f, noInput, {}, {0.0f, 0.0f, 1.0f}, 2u);
    Check(reloaded.reloadCompleted, "reload should complete after its timer");
    Check(reloaded.roundsInMagazine == 1, "reload should transfer reserve ammunition");
    Check(reloaded.reserveAmmo == 0, "reload should consume reserve ammunition");

    const WeaponTickResult finalRound = reloadWeapon.Update(
        1.0f / 60.0f, input, {}, {0.0f, 0.0f, 1.0f}, 3u);
    Check(finalRound.shotsFired == 1, "reloaded weapon should fire again");
    Check(finalRound.state == WeaponState::Empty, "weapon should be empty when reserve is gone");
}

void TestProjectiles() {
    using namespace ag3d::gameplay;

    ProjectileTuning bulletTuning;
    bulletTuning.type = ProjectileType::Bullet;
    bulletTuning.gravityScale = 1.0f;
    bulletTuning.maxRange = 1000.0f;
    bulletTuning.maxLifetimeSeconds = 5.0f;

    Projectile bullet(bulletTuning, {0.0f, 10.0f, 0.0f}, {100.0f, 0.0f, 0.0f});
    ProjectileUpdateContext context;
    ProjectileUpdate bulletState;
    for (int step = 0; step < 100; ++step) {
        bulletState = bullet.Update(0.01f, context);
    }
    Check(bulletState.active, "bullet should remain active in flight");
    Check(bulletState.position.x > 90.0f, "bullet should travel forward");
    Check(bulletState.position.y < 9.0f, "bullet should be affected by gravity");
    Check(bulletState.velocity.y < 0.0f, "bullet vertical velocity should become negative");

    Projectile groundBullet(bulletTuning, {0.0f, 1.0f, 0.0f}, {10.0f, -20.0f, 0.0f});
    ProjectileUpdate groundState;
    for (int step = 0; step < 100 && groundBullet.IsActive(); ++step) {
        groundState = groundBullet.Update(0.01f, context);
    }
    Check(!groundState.active, "bullet should deactivate after hitting the ground");
    Check(groundState.impacted, "bullet ground contact should be reported as an impact");
    Check(!groundState.detonated, "bullet should not create an explosion on impact");

    ProjectileTuning grenadeTuning = bulletTuning;
    grenadeTuning.type = ProjectileType::Grenade;
    grenadeTuning.fuseSeconds = 0.5f;
    grenadeTuning.maxLifetimeSeconds = 10.0f;
    grenadeTuning.restitution = 0.4f;
    grenadeTuning.groundFriction = 0.1f;

    Projectile grenade(grenadeTuning, {0.0f, 2.0f, 0.0f}, {5.0f, 0.0f, 0.0f});
    ProjectileUpdate grenadeState;
    for (int step = 0; step < 100; ++step) {
        grenadeState = grenade.Update(0.01f, context);
    }
    Check(grenadeState.detonated, "grenade should detonate when its fuse expires");
    Check(!grenadeState.active, "detonated grenade should be inactive");

    ProjectileTuning missileTuning = bulletTuning;
    missileTuning.type = ProjectileType::HomingMissile;
    missileTuning.gravityScale = 0.0f;
    missileTuning.maxRange = 1000.0f;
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
    Check(missileState.active, "homing missile should remain active while guiding");
    Check(missileState.velocity.z > 1.0f, "homing missile should steer toward its target");
}

void TestExplosion() {
    using namespace ag3d::gameplay;

    ExplosionTuning tuning;
    tuning.blastRadius = 10.0f;
    tuning.innerRadius = 1.0f;
    tuning.maxDamage = 100.0f;
    tuning.minDamage = 0.0f;
    tuning.damageFalloffExponent = 2.0f;
    tuning.impulseMagnitude = 1000.0f;
    tuning.impulseFalloffExponent = 2.0f;
    tuning.upwardBias = 0.0f;

    Explosion explosion(tuning);
    Check(Near(explosion.DamageAtDistance(0.0f), 100.0f), "explosion center should deal maximum damage");
    Check(Near(explosion.DamageAtDistance(10.0f), 0.0f), "explosion edge should deal no damage");
    Check(explosion.DamageAtDistance(5.0f) > 0.0f, "explosion mid-radius should deal damage");

    std::vector<ExplosionTarget> targets;
    targets.push_back({{0.0f, 0.0f, 0.0f}, {}, 1.0f, 100.0f, true});
    targets.push_back({{5.0f, 0.0f, 0.0f}, {}, 2.0f, 100.0f, true});
    targets.push_back({{12.0f, 0.0f, 0.0f}, {}, 1.0f, 100.0f, true});

    const ExplosionResult result = explosion.Apply({0.0f, 0.0f, 0.0f}, targets);
    Check(result.hits.size() == 2, "explosion should only affect targets inside the blast radius");
    Check(result.totalDamage > 100.0f, "explosion should accumulate radial damage");
    Check(targets[0].health < targets[1].health, "closer targets should take more damage");
    Check(std::abs(targets[0].velocity.y) > 0.0f, "center target should receive an upward shockwave impulse");
    Check(Near(targets[2].health, 100.0f), "targets outside the blast radius should be untouched");

    ExplosionTarget blocked = {{0.0f, 0.0f, 0.0f}, {}, 1.0f, 100.0f, false};
    std::vector<ExplosionTarget> blockedTargets{blocked};
    const ExplosionResult blockedResult = explosion.Apply({0.0f, 0.0f, 0.0f}, blockedTargets);
    Check(blockedResult.hits.size() == 1, "line-of-sight test should produce a hit");
    Check(blockedTargets[0].health > 0.0f, "blocked target should take reduced damage");
    Check(blockedResult.hits[0].damage < 100.0f, "line-of-sight multiplier should reduce damage");
}

} // namespace

int main() {
    TestWeapon();
    TestProjectiles();
    TestExplosion();

    if (g_failures == 0) {
        std::cout << "All gameplay weapons tests passed.\n";
        return 0;
    }

    std::cerr << g_failures << " gameplay weapons test(s) failed.\n";
    return 1;
}

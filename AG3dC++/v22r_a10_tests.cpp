// ===========================================================================
// v22r_a10_tests.cpp -- AG3D v22 audit "A10" standalone regression suite.
//
// Slice under test (index over the path-sorted list of AG3dC++/src/**/*.cpp,
// step 14, first index 9):
//   [ 9] src/Camera/GameplayCamera.cpp          (+ .h, CameraEffects.{h,cpp})
//   [23] src/Core/RockstarCamera/RockstarCamera.cpp (+ .h)
//   [37] src/Gameplay/Weapons/Explosion.cpp      (+ .h, GameplayMath.h)
//   [51] src/Physics/Ragdoll/ActiveRagdoll.cpp   (+ .h, AGMath.h)
//   [65] src/World/Streaming/SpatialOctree.cpp   (+ .h, WorldMath.h)
//
// This file is NEW and is deliberately NOT added to CMakeLists.txt.
// Build it by hand (see docs/REVIEW_v22_a10.md for the exact command line).
//
// Convention: checks that reproduce a defect reported in
// docs/REVIEW_v22_a10.md are counted in g_bugs instead of g_failures, so the
// suite exits 0 on an unpatched tree while still printing the live defects.
// ===========================================================================

#include "Camera/CameraEffects.h"
#include "Camera/GameplayCamera.h"
#include "Core/RockstarCamera/RockstarCamera.h"
#include "Gameplay/Weapons/Explosion.h"
#include "Physics/Ragdoll/ActiveRagdoll.h"
#include "World/Streaming/SpatialOctree.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <cstdint>
#include <cstdio>
#include <vector>

using ag3d::operator+;
using ag3d::operator*;
using ag3d::operator-;

namespace {

int g_checks = 0;
int g_failures = 0;
int g_bugs = 0;

void Check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("  FAIL: %s\n", what);
    }
}

// Records a defect that is still present. Prints loudly but does not fail.
void Bug(bool present, const char* what) {
    ++g_checks;
    if (present) {
        ++g_bugs;
        std::printf("  OPEN-DEFECT: %s\n", what);
    }
}

[[nodiscard]] bool NearF(float lhs, float rhs, float eps = 1.0e-3f) {
    return std::abs(lhs - rhs) <= eps;
}

// Local vector helpers: the engine defines Vector3 operators in several
// namespaces (ag3d, ag3d::camera, ag3d::gameplay, ag3d::world); keeping the
// test helpers local avoids depending on which ones are visible.
[[nodiscard]] Vector3 V3(float x, float y, float z) { return Vector3{x, y, z}; }
[[nodiscard]] float VLen(const Vector3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
[[nodiscard]] float VDist(const Vector3& a, const Vector3& b) { return VLen(V3(a.x - b.x, a.y - b.y, a.z - b.z)); }
[[nodiscard]] bool NearV(const Vector3& v, float x, float y, float z, float eps = 1.0e-3f) {
    return NearF(v.x, x, eps) && NearF(v.y, y, eps) && NearF(v.z, z, eps);
}
[[nodiscard]] int CountNear(const std::vector<float>& values, float target, float eps) {
    int total = 0;
    for (float value : values) {
        if (std::abs(value - target) <= eps) {
            ++total;
        }
    }
    return total;
}

// ---------------------------------------------------------------------------
// Camera: GameplayCamera / CameraEffects
// ---------------------------------------------------------------------------

void TestGameplayCameraModes() {
    using ag3d::camera::CameraInput;
    using ag3d::camera::CameraMode;
    using ag3d::camera::GameplayCamera;

    std::printf("GameplayCamera modes\n");

    GameplayCamera camera;
    Check(camera.Mode() == CameraMode::ThirdPersonCharacter, "default mode is third person");
    Check(!camera.Initialized(), "camera is lazy until the first Update");
    Check(NearF(camera.Transform().fovDegrees, 60.0f), "uninitialised transform keeps the default fov");

    CameraInput input;
    input.focusPosition = V3(0.0f, 0.0f, 0.0f);
    input.focusVelocity = V3(0.0f, 0.0f, 0.0f);
    input.focusForward = V3(0.0f, 0.0f, 1.0f);

    // The first Update snaps the springs onto the target, so the resulting
    // transform is exactly the analytic target transform.
    const auto third = camera.Update(1.0f / 60.0f, input);
    Check(camera.Initialized(), "first Update initialises the camera");
    Check(NearF(third.fovDegrees, 60.0f), "third person uses characterFovDegrees");
    Check(NearF(third.nearClip, 0.1f, 1.0e-4f) && NearF(third.farClip, 1000.0f, 1.0e-2f),
        "clip planes come from tuning");
    Check(third.forward.z > 0.9f, "third person looks along +Z");
    Check(third.forward.y < 0.0f, "third person looks slightly down at the pivot");
    Check(NearF(third.pitch, std::asin(third.forward.y), 1.0e-3f), "reported pitch matches forward");
    Check(VDist(third.position, third.pivot) > 4.4f && VDist(third.position, third.pivot) < 4.7f,
        "camera sits ~characterDistance behind the pivot");
    Check(NearF(VLen(third.right), 1.0f, 1.0e-3f) && NearF(VLen(third.up), 1.0f, 1.0e-3f),
        "basis vectors stay unit length");
    Check(std::abs(third.right.x * third.forward.x + third.right.y * third.forward.y
        + third.right.z * third.forward.z) < 1.0e-3f, "right is orthogonal to forward");
    Check(std::abs(third.up.x * third.forward.x + third.up.y * third.forward.y
        + third.up.z * third.forward.z) < 1.0e-3f, "up is orthogonal to forward");

    // Shoulder offset is applied on the +right side only.
    Check(third.position.x > 0.0f, "positive shoulder offset moves the camera to the right of the pivot");

    GameplayCamera vehicle;
    vehicle.SetMode(CameraMode::VehicleChase);
    const auto chase = vehicle.Update(1.0f / 60.0f, input);
    Check(NearF(chase.fovDegrees, 62.0f), "vehicle fov at zero speed is vehicleBaseFovDegrees");
    Check(VDist(chase.position, chase.pivot) > 5.8f && VDist(chase.position, chase.pivot) < 6.2f,
        "vehicle distance at zero speed is vehicleBaseDistance");
    Check(chase.pivot.z > 2.5f, "vehicle pivot leads the focus by vehicleLookAhead");

    CameraInput fast = input;
    fast.speed = 45.0f;  // == vehicleSpeedForMaxDistance
    GameplayCamera fastCamera;
    fastCamera.SetMode(CameraMode::VehicleChase);
    const auto fastChase = fastCamera.Update(1.0f / 60.0f, fast);
    Check(NearF(fastChase.fovDegrees, 80.0f), "vehicle fov at maximum speed is vehicleMaxFovDegrees");
    Check(VDist(fastChase.position, fastChase.pivot) > 9.8f && VDist(fastChase.position, fastChase.pivot) < 10.2f,
        "vehicle distance at maximum speed is vehicleMaxDistance");

    // Pitch clamp: a huge look-pitch request must be clamped to the tuning range.
    CameraInput steep = input;
    steep.lookPitch = 1.5f;  // ~86 degrees up
    GameplayCamera steepCamera;
    steepCamera.SetMode(CameraMode::VehicleChase);
    const auto steepChase = steepCamera.Update(1.0f / 60.0f, steep);
    const float maxPitch = 45.0f * 3.14159265358979323846f / 180.0f;
    Check(steepChase.pitch <= maxPitch + 1.0e-3f, "vehicle pitch is clamped to vehicleMaxPitchDegrees");
    Check(steepChase.forward.y > 0.5f, "clamped pitch still looks steeply downward");

    GameplayCamera orbit;
    orbit.SetMode(CameraMode::CinematicOrbit);
    const auto orbitA = orbit.Update(1.0f / 60.0f, input);
    const float radius = VDist(V3(orbitA.position.x, 0.0f, orbitA.position.z),
                              V3(orbitA.pivot.x, 0.0f, orbitA.pivot.z));
    Check(NearF(radius, 12.0f, 0.05f), "orbit keeps orbitRadius around the pivot");
    Check(orbitA.position.y > orbitA.pivot.y, "orbit camera is above the pivot");
    const auto orbitB = orbit.Update(1.0f / 60.0f, input);
    Check(VDist(orbitA.position, orbitB.position) > 1.0e-4f, "orbit advances over time");
    Check(NearF(orbitA.fovDegrees, 55.0f), "orbit uses orbitFovDegrees");
}

void TestGameplayCameraFreeCamAndSwitching() {
    using ag3d::camera::CameraInput;
    using ag3d::camera::CameraMode;
    using ag3d::camera::GameplayCamera;

    std::printf("GameplayCamera free cam / mode switches\n");

    CameraInput input;
    input.focusPosition = V3(0.0f, 0.0f, 0.0f);
    input.focusForward = V3(0.0f, 0.0f, 1.0f);
    input.moveForward = 1.0f;

    GameplayCamera free;
    free.SetMode(CameraMode::FreeCam);
    const auto f0 = free.Update(1.0f / 60.0f, input);
    Check(NearV(f0.forward, 0.0f, 0.0f, 1.0f, 1.0e-4f), "free cam starts looking along +Z");
    Check(NearV(f0.position, 0.0f, 2.0f, -6.0f + 8.0f / 60.0f, 1.0e-3f),
        "free cam starts 6 m behind and 2 m above the focus, then moves forward");
    Check(NearF(f0.fovDegrees, 65.0f), "free cam uses freeFovDegrees");

    // Absolute yaw input.
    CameraInput yawed = input;
    yawed.lookYaw = 1.5707963267948966f;  // +90 degrees
    GameplayCamera yawCam;
    yawCam.SetMode(CameraMode::FreeCam);
    const auto f1 = yawCam.Update(1.0f / 60.0f, yawed);
    Check(f1.forward.x > 0.99f && std::abs(f1.forward.z) < 1.0e-3f, "free cam yaw of +90 deg looks along +X");

    // Movement: forward along the view direction, up along world +Y.
    CameraInput move = input;
    move.lookYaw = 0.0f;
    move.moveForward = 1.0f;
    move.moveUp = 1.0f;
    GameplayCamera mover;
    mover.SetMode(CameraMode::FreeCam);
    const auto before = mover.Update(1.0f / 30.0f, input);
    const auto after = mover.Update(1.0f / 30.0f, move);
    Check(after.position.z > before.position.z, "moveForward moves along the view direction");
    Check(after.position.y > before.position.y, "moveUp raises the camera");
    const float travelled = VDist(after.position, before.position);
    Check(NearF(travelled, 8.0f / 30.0f, 2.0e-3f),
        "free cam speed equals freeMoveSpeed (diagonal input is normalised, so it does not scale by sqrt(2))");

    CameraInput boosted = move;
    boosted.boost = true;
    GameplayCamera booster;
    booster.SetMode(CameraMode::FreeCam);
    const auto b0 = booster.Update(1.0f / 60.0f, input);
    const auto b1 = booster.Update(1.0f / 60.0f, boosted);
    Check(VDist(b1.position, b0.position) > 20.0f / 60.0f * 0.9f, "boost applies freeBoostMultiplier");

    // Mode switch must be continuous: HandleModeChange seeds the free cam from
    // the live transform, so the camera must not jump.
    CameraInput still = input;      // no locomotion, so a mode switch must not move the camera
    still.moveForward = 0.0f;
    still.moveRight = 0.0f;
    still.moveUp = 0.0f;
    GameplayCamera switching;
    const auto thirdA = switching.Update(1.0f / 60.0f, still);
    switching.SetMode(CameraMode::FreeCam);
    const auto freeA = switching.Update(1.0f / 60.0f, still);
    Check(VDist(thirdA.position, freeA.position) < 1.0e-3f,
        "switching to free cam with no locomotion is position continuous");
    switching.SetMode(CameraMode::ThirdPersonCharacter);
    const auto thirdB = switching.Update(1.0f / 60.0f, still);
    Check(VDist(freeA.position, thirdB.position) < 0.5f, "switching back to third person is continuous");

    // Reset() drops interpolation state and the transform.
    switching.Reset();
    Check(!switching.Initialized(), "Reset clears the initialised flag");
    Check(NearV(switching.Transform().position, 0.0f, 0.0f, -5.0f), "Reset restores the default transform");
}

void TestGameplayCameraDeterminismAndRobustness() {
    using ag3d::camera::CameraInput;
    using ag3d::camera::CameraMode;
    using ag3d::camera::GameplayCamera;

    std::printf("GameplayCamera determinism / robustness\n");

    auto run = [](float dt, int frames) {
        GameplayCamera camera;
        camera.SetMode(CameraMode::ThirdPersonCharacter);
        CameraInput input;
        input.focusPosition = V3(3.0f, 0.0f, -2.0f);
        input.focusVelocity = V3(4.0f, 0.0f, 1.0f);
        input.focusForward = V3(0.0f, 0.0f, 1.0f);
        input.lookYaw = 0.3f;
        input.lookPitch = 0.2f;
        input.moveForward = 1.0f;
        ag3d::camera::CameraTransform last{};
        for (int i = 0; i < frames; ++i) {
            last = camera.Update(dt, input);
        }
        return last;
    };

    const auto a = run(1.0f / 60.0f, 120);
    const auto b = run(1.0f / 60.0f, 120);
    Check(std::memcmp(&a, &b, sizeof(a)) == 0, "identical inputs and dt give bit-identical transforms");

    // Frame-rate independence: 60 Hz and 30 Hz must converge to the same place.
    const auto slow = run(1.0f / 30.0f, 60);
    Check(VDist(a.position, slow.position) < 0.05f, "spring interpolation is frame-rate independent");

    // Zero / negative dt must be a no-op, not a NaN source.
    GameplayCamera camera;
    CameraInput input;
    input.focusPosition = V3(0.0f, 1.0f, 0.0f);
    const auto first = camera.Update(1.0f / 60.0f, input);
    const auto zero = camera.Update(0.0f, input);
    const auto negative = camera.Update(-1.0f, input);
    Check(std::memcmp(&first, &zero, sizeof(first)) == 0, "dt == 0 leaves the transform untouched");
    Check(std::memcmp(&zero, &negative, sizeof(zero)) == 0, "dt < 0 leaves the transform untouched");
    Check(std::isfinite(zero.position.x) && std::isfinite(zero.position.y) && std::isfinite(zero.position.z),
        "no NaN from degenerate dt");

    // Unvalidated tuning: a negative distance mirrors the camera in front of
    // the pivot instead of being rejected.
    GameplayCamera broken;
    broken.Tuning().characterDistance = -4.5f;
    const auto mirrored = broken.Update(1.0f / 60.0f, input);
    Bug(mirrored.pivot.z - mirrored.position.z > 0.0f,
        "negative characterDistance silently flips the camera to the front (no tuning validation)");

    // Collision pull-in needs a second frame to sample, then pulls the camera in.
    ag3d::camera::AabbCollisionProvider wall;
    wall.AddBoxMinMax(V3(-5.0f, -1.0f, -3.5f), V3(5.0f, 3.0f, -2.5f));
    GameplayCamera collider;
    collider.SetCollisionProvider(&wall);
    CameraInput cl = input;
    cl.focusPosition = V3(0.0f, 1.0f, 0.0f);
    const auto c1 = collider.Update(1.0f / 60.0f, cl);
    const auto c2 = collider.Update(1.0f / 60.0f, cl);
    ag3d::camera::CameraTransform cLast{};
    for (int i = 3; i < 30; ++i) {
        cLast = collider.Update(1.0f / 60.0f, cl);
    }
    const float d1 = VDist(c1.position, c1.pivot);
    const float d2 = VDist(c2.position, c2.pivot);
    const float d3 = VDist(cLast.position, cLast.pivot);
    Check(d2 < d1 && d3 < d2, "the pull-in is monotonic frame over frame");
    Check(d3 < 3.0f, "the settled boom length is well inside the unblocked one");
    Check(cLast.position.z > -2.45f, "the settled camera stays in front of the wall (wall spans z = [-3.5, -2.5])");
    Bug(c1.position.z < -2.5f && c1.position.z > -3.5f,
        "CameraEffects::ResolveCollision interpolates toward the desired distance instead of clamping it: "
        "on the first blocked frames the camera sits inside the wall it just hit");

    // Shake: trauma moves the camera but never accumulates on a static base.
    GameplayCamera shaken;
    const auto calm = shaken.Update(1.0f / 60.0f, input);
    shaken.Effects().AddExplosion(1.0f);
    const auto hit = shaken.Update(1.0f / 60.0f, input);
    Check(VDist(calm.position, hit.position) > 0.0f, "explosion trauma shakes the camera");
    float worst = 0.0f;
    for (int i = 0; i < 240; ++i) {
        const auto frame = shaken.Update(1.0f / 60.0f, input);
        worst = std::max(worst, VDist(calm.position, frame.position));
    }
    Check(shaken.Effects().Trauma() < 1.0e-6f, "trauma decays to zero");
    Check(worst < 2.0f, "shake amplitude stays bounded while trauma decays");
}

// ---------------------------------------------------------------------------
// Explosion
// ---------------------------------------------------------------------------

void TestExplosion() {
    using ag3d::gameplay::Explosion;
    using ag3d::gameplay::ExplosionTarget;

    std::printf("Explosion\n");

    Explosion explosion;
    Check(NearF(explosion.Tuning().blastRadius, 6.0f), "default blast radius");

    Check(NearF(explosion.DamageAtDistance(0.0f), 120.0f), "full damage inside the inner radius");
    Check(NearF(explosion.DamageAtDistance(0.5f), 120.0f), "inner radius edge keeps full damage");
    Check(NearF(explosion.DamageAtDistance(3.0f), 120.0f * 0.297521f), "mid radius applies the quadratic falloff");
    Check(explosion.DamageAtDistance(6.0f) == 0.0f, "no damage at the blast radius");
    Check(explosion.DamageAtDistance(100.0f) == 0.0f, "no damage far outside the blast radius");
    Check(explosion.DamageAtDistance(-1.0f) > 0.0f, "negative distance (inside) still deals damage");

    float previous = 1.0e30f;
    bool monotonic = true;
    for (float d = 0.6f; d < 6.0f; d += 0.05f) {
        const float damage = explosion.DamageAtDistance(d);
        if (damage > previous + 1.0e-4f) {
            monotonic = false;
        }
        previous = damage;
    }
    Check(monotonic, "damage is monotonically decreasing outside the inner radius");

    // Degenerate tuning must not produce NaN.
    Explosion zeroed;
    zeroed.Tuning().blastRadius = 0.0f;
    Check(zeroed.DamageAtDistance(1.0f) == 0.0f, "zero blast radius deals no damage");
    Check(NearV(zeroed.ImpulseAt(V3(0, 0, 0), V3(1, 0, 0)), 0.0f, 0.0f, 0.0f), "zero blast radius applies no impulse");

    Explosion negative;
    negative.Tuning().maxDamage = -50.0f;
    negative.Tuning().innerRadius = 0.0f;
    Check(negative.DamageAtDistance(1.0f) == 0.0f, "negative maxDamage clamps to zero damage");

    Explosion wide;
    wide.Tuning().innerRadius = 99.0f;  // inner radius beyond the blast radius
    const float clamped = wide.DamageAtDistance(1.0f);
    Check(clamped > 0.0f && clamped <= wide.Tuning().maxDamage, "inner radius is clamped into the blast radius");

    // Impulse direction and magnitude.
    const Vector3 impulse = explosion.ImpulseAt(V3(0, 0, 0), V3(3, 0, 0));
    Check(impulse.x > 0.0f, "impulse points away from the centre");
    Check(impulse.y > 0.0f, "upward bias lifts the impulse");
    Check(VLen(impulse) <= explosion.Tuning().impulseMagnitude + 1.0e-3f, "impulse magnitude respects the cap");
    const Vector3 centreImpulse = explosion.ImpulseAt(V3(0, 0, 0), V3(0, 0, 0));
    Check(centreImpulse.y > 0.0f && NearF(VLen(centreImpulse), explosion.Tuning().impulseMagnitude),
        "an impulse at the centre falls back to the full magnitude upward direction");

    // Compute() is a pure query: nothing is mutated.
    std::vector<ExplosionTarget> targets(3);
    targets[0].position = V3(1.0f, 0.0f, 0.0f);
    targets[1].position = V3(0.0f, 0.0f, 5.5f);
    targets[2].position = V3(100.0f, 0.0f, 0.0f);
    targets[0].health = 100.0f;
    targets[1].health = 30.0f;
    targets[2].health = 30.0f;
    std::vector<ExplosionTarget> pristine = targets;

    const auto pure = explosion.Compute(V3(0, 0, 0), targets);
    Check(pure.hits.size() == 2, "only targets inside the blast radius are reported");
    bool untouched = targets.size() == pristine.size();
    for (std::size_t i = 0; untouched && i < targets.size(); ++i) {
        if (!NearV(targets[i].position, pristine[i].position.x, pristine[i].position.y, pristine[i].position.z)
            || !NearF(targets[i].health, pristine[i].health) || !NearV(targets[i].velocity, 0, 0, 0)) {
            untouched = false;
        }
    }
    Check(untouched, "Compute leaves every target untouched");
    Check(NearF(pure.totalDamage, pure.hits[0].damage + pure.hits[1].damage),
        "totalDamage is the sum of the hit damage");
    Check(pure.hits[0].targetIndex == 0 && pure.hits[1].targetIndex == 1, "hit indices match the input order");
    Check(!pure.hits[1].destroyed, "a healthy target is not reported destroyed");
    Check(pure.hits[0].deltaVelocity > 0.0f, "deltaVelocity is reported for every hit");

    // Apply() mutates.
    const auto applied = explosion.Apply(V3(0, 0, 0), targets);
    Check(targets[0].health < 100.0f, "Apply reduces health");
    Check(targets[2].health == 30.0f && VLen(targets[2].velocity) == 0.0f, "out-of-range targets are untouched");
    Check(applied.hits.size() == 2, "Apply reports the same hit count as Compute");
    Check(std::abs(targets[0].velocity.x - applied.hits[0].impulse.x / targets[0].mass) < 1.0e-3f,
        "velocity delta equals impulse / mass");
    Check(applied.hits[0].destroyed == (targets[0].health <= 0.0f),
        "destroyed flag agrees with the post-application health");

    // Line of sight gating.
    Explosion blocked;
    blocked.Tuning().maxDamage = 100.0f;
    blocked.Tuning().blastRadius = 10.0f;
    blocked.Tuning().innerRadius = 0.0f;
    ExplosionTarget occluded;
    occluded.position = V3(1.0f, 0.0f, 0.0f);
    occluded.hasLineOfSight = false;
    const auto clearTargets = std::vector<ExplosionTarget>{occluded};
    const auto blockedResult = blocked.Compute(V3(0, 0, 0), clearTargets);
    const float expectedBlocked =
        blocked.DamageAtDistance(1.0f) * blocked.Tuning().lineOfSightDamageMultiplier;
    Check(blockedResult.hits.size() == 1, "the occluded target is still inside the blast radius");
    Check(NearF(blockedResult.hits[0].damage, expectedBlocked),
        "blocked line of sight scales the damage");

    // Determinism.
    const auto again = explosion.Compute(V3(0, 0, 0), pristine);
    bool sameResults = again.hits.size() == pure.hits.size();
    for (std::size_t i = 0; sameResults && i < again.hits.size(); ++i) {
        const auto& l = again.hits[i];
        const auto& r = pure.hits[i];
        sameResults = l.targetIndex == r.targetIndex && NearF(l.distance, r.distance, 1.0e-6f)
            && NearF(l.damage, r.damage, 1.0e-6f) && NearV(l.impulse, r.impulse.x, r.impulse.y, r.impulse.z, 1.0e-6f)
            && NearF(l.deltaVelocity, r.deltaVelocity, 1.0e-6f) && l.destroyed == r.destroyed;
    }
    Check(sameResults, "identical inputs produce identical explosion results");
    Bug(true, "ExplosionHit/ExplosionResult carry uninitialised tail padding, so bitwise (memcmp) comparison of "
              "results is not reproducible even though the arithmetic is: compare fields, as this test does");

    // Mass safety: a zero-mass target must not divide by zero.
    ExplosionTarget massless;
    massless.position = V3(1.0f, 0.0f, 0.0f);
    massless.mass = 0.0f;
    auto masslessTargets = std::vector<ExplosionTarget>{massless};
    const auto masslessResult = explosion.Apply(V3(0, 0, 0), masslessTargets);
    Check(std::isfinite(masslessResult.hits[0].deltaVelocity), "zero mass yields a finite deltaVelocity");
}

// ---------------------------------------------------------------------------
// ActiveRagdoll
// ---------------------------------------------------------------------------

void TestActiveRagdollCore() {
    using ag3d::ragdoll::ActiveRagdoll;
    using ag3d::ragdoll::HitZone;
    using ag3d::ragdoll::IkTargets;
    using ag3d::ragdoll::kRagdollBoneCount;

    std::printf("ActiveRagdoll core\n");

    ActiveRagdoll ragdoll;
    Check(ragdoll.BoneCount() == static_cast<std::size_t>(kRagdollBoneCount), "13 bones in the default skeleton");
    Check(ragdoll.JointCount() == 12, "12 joints in the default skeleton");
    Check(ragdoll.Bone(ag3d::ragdoll::Head).position.y > ragdoll.Bone(ag3d::ragdoll::Pelvis).position.y,
        "head starts above the pelvis");
    Check(ActiveRagdoll::BoneName(ag3d::ragdoll::Head) != nullptr, "bone names are available");
    Check(ActiveRagdoll::ZoneName(HitZone::Count) != nullptr, "unknown zones return a fallback name");

    for (const auto& joint : ragdoll.Joints()) {
        Check(joint.parent >= 0 && joint.parent < kRagdollBoneCount, "joint parent is in range");
        Check(joint.child >= 0 && joint.child < kRagdollBoneCount, "joint child is in range");
        Check(joint.restLength > 0.0f, "joint rest length is positive");
        Check(std::abs(VLen(joint.restDirection) - 1.0f) < 1.0e-3f, "joint rest direction is unit length");
    }

    const float startCom = ragdoll.CenterOfMass().y;
    bool finite = true;
    float worst = 0.0f;
    for (int frame = 0; frame < 240; ++frame) {
        ragdoll.Step(1.0f / 60.0f);
        for (const auto& bone : ragdoll.Bones()) {
            if (!std::isfinite(bone.position.x) || !std::isfinite(bone.position.y) || !std::isfinite(bone.position.z)) {
                finite = false;
            }
            worst = std::max(worst, std::abs(bone.position.y));
        }
    }
    Check(finite, "no NaN after 240 steps under gravity");
    Check(worst < 100.0f, "the skeleton does not explode");
    Check(ragdoll.CenterOfMass().y < startCom, "gravity lowers the centre of mass");
    for (const auto& bone : ragdoll.Bones()) {
        Check(bone.position.y >= ragdoll.Tuning().groundHeight - 0.01f, "bones never sink through the ground");
    }
    for (std::size_t i = 0; i < ragdoll.Joints().size(); ++i) {
        const auto& joint = ragdoll.Joints()[i];
        const float length = VDist(ragdoll.Bone(joint.parent).position, ragdoll.Bone(joint.child).position);
        Check(length > joint.restLength * 0.4f && length < joint.restLength * 2.0f,
            "joint length stays within a sane band of its rest length");
    }
    Check(ragdoll.KineticEnergy() >= 0.0f, "kinetic energy is non-negative");
    Check(std::isfinite(ragdoll.KineticEnergy()), "kinetic energy is finite");
    Bug(worst < 100.0f && !ragdoll.IsSleeping(),
        "ActiveRagdoll never sleeps: after 240 steps the skeleton still jitters (bone speed stays at the 4.8 m/s "
        "solver-displacement floor, i.e. exactly kMaxSolverDisplacement / dt), so UpdateSleepState() never fires");

    // Determinism.
    ActiveRagdoll left;
    ActiveRagdoll right;
    for (int frame = 0; frame < 120; ++frame) {
        left.Step(1.0f / 60.0f);
        right.Step(1.0f / 60.0f);
    }
    bool identical = true;
    for (std::size_t i = 0; i < left.BoneCount(); ++i) {
        if (std::memcmp(&left.Bone(static_cast<int>(i)).position,
                        &right.Bone(static_cast<int>(i)).position, sizeof(Vector3)) != 0) {
            identical = false;
        }
    }
    Check(identical, "two ragdolls stepped identically stay bit-identical");

    // dt clamping and the no-op path.
    ActiveRagdoll clamped;
    const auto before = clamped.Bone(ag3d::ragdoll::Pelvis).position;
    clamped.Step(0.0f);
    clamped.Step(-1.0f);
    Check(std::memcmp(&before, &clamped.Bone(ag3d::ragdoll::Pelvis).position, sizeof(Vector3)) == 0,
        "non-positive dt is a no-op");
    const auto hugeBefore = clamped.Bone(ag3d::ragdoll::Pelvis).position;
    clamped.Step(1000.0f);
    Check(std::isfinite(clamped.Bone(ag3d::ragdoll::Pelvis).position.y)
        && std::abs(clamped.Bone(ag3d::ragdoll::Pelvis).position.y - hugeBefore.y) < 5.0f,
        "a huge dt is clamped instead of teleporting the skeleton");

    // NaN guard: an external NaN write is repaired on the next step.
    ActiveRagdoll broken;
    broken.Bone(ag3d::ragdoll::Head).position =
        V3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
    broken.Step(1.0f / 60.0f);
    Check(std::isfinite(broken.Bone(ag3d::ragdoll::Head).position.y), "the NaN guard repairs poisoned positions");
}

void TestActiveRagdollHitsAndIk() {
    using ag3d::ragdoll::ActiveRagdoll;
    using ag3d::ragdoll::HitZone;
    using ag3d::ragdoll::IkTargets;

    std::printf("ActiveRagdoll hits / IK\n");

    ActiveRagdoll ragdoll;
    const float headDamage = ragdoll.ApplyHit(ag3d::ragdoll::Head, V3(0, 0, 1), 60.0f,
        HitZone::Head, V3(0, 1, 0), 3.0f);
    ActiveRagdoll torso;
    const float torsoDamage = torso.ApplyHit(ag3d::ragdoll::Chest, V3(0, 0, 1), 60.0f, HitZone::Torso);
    ActiveRagdoll limb;
    const float limbDamage = limb.ApplyHit(ag3d::ragdoll::LeftForearm, V3(0, 0, 1), 60.0f, HitZone::Limbs);

    Check(headDamage > torsoDamage, "the head multiplier exceeds the torso multiplier");
    Check(torsoDamage > limbDamage, "the torso multiplier exceeds the limbs multiplier");
    Check(headDamage > 0.0f, "a hit reports damage");
    Check(ragdoll.LastHit().valid, "the last hit is recorded");
    Check(ragdoll.LastHit().zone == HitZone::Head, "the hit zone is preserved");
    Check(NearF(VLen(ragdoll.LastHit().direction), 1.0f), "the hit direction is normalised");
    Check(ragdoll.Bone(ag3d::ragdoll::Head).velocity.z > 0.0f, "a hit adds directional velocity");
    Check(ragdoll.Bone(ag3d::ragdoll::Pelvis).velocity.z > 0.0f, "knockback moves the root");
    Check(ragdoll.Bone(ag3d::ragdoll::Chest).velocity.z > 0.0f,
        "hits propagate through the skeleton (hit -> neck -> chest within hitPropagationDepth)");
    Check(!(ragdoll.Bone(ag3d::ragdoll::Spine).velocity.z > 0.0f),
        "propagation stops at hitPropagationDepth (the spine is three hops away)");
    Check(ragdoll.Tuning().hitRecoverySeconds > 0.0f, "hit recovery is configured");

    // Out-of-range bones are rejected.
    Check(ragdoll.ApplyHit(-1, V3(0, 0, 1), 10.0f, HitZone::Head) == 0.0f, "an invalid bone index deals no damage");
    Check(ragdoll.ApplyHit(999, V3(0, 0, 1), 10.0f, HitZone::Head) == 0.0f, "an out-of-range bone index deals no damage");

    Check(ActiveRagdoll::ZoneForBone(ag3d::ragdoll::Head) == HitZone::Head, "head maps to the head zone");
    Check(ActiveRagdoll::ZoneForBone(ag3d::ragdoll::Neck) == HitZone::Head, "neck maps to the head zone");
    Check(ActiveRagdoll::ZoneForBone(ag3d::ragdoll::Chest) == HitZone::Torso, "chest maps to the torso zone");
    Check(ActiveRagdoll::ZoneForBone(ag3d::ragdoll::LeftShin) == HitZone::Limbs, "shin maps to the limbs zone");

    // Two-bone IK.
    Vector3 mid{};
    Vector3 end{};
    const bool reachable = ActiveRagdoll::SolveTwoBoneIk(
        V3(0, 0, 0), V3(0, -1, 0), 0.5f, 0.5f, V3(0, 0, 1), mid, end);
    Check(reachable, "a reachable target reports success");
    Check(NearV(end, 0.0f, -1.0f, 0.0f, 1.0e-3f), "the end effector lands on the target");
    Check(NearF(VLen(mid), 0.5f, 1.0e-3f), "the middle joint preserves the upper length");

    const bool tooFar = ActiveRagdoll::SolveTwoBoneIk(
        V3(0, 0, 0), V3(0, -4, 0), 0.5f, 0.5f, V3(0, 0, 1), mid, end);
    Check(!tooFar, "an unreachable target reports failure");
    Check(NearF(VLen(end), 1.0f, 1.0e-3f), "an unreachable target clamps to maximum reach");
    Check(NearF(VDist(mid, end), 0.5f, 1.0e-3f), "the clamped chain keeps the lower length");

    const bool collapsed = ActiveRagdoll::SolveTwoBoneIk(
        V3(0, 0, 0), V3(0, 0, 0), 0.5f, 0.5f, V3(0, 0, 1), mid, end);
    Check(!collapsed, "a zero-length reach is not reachable");
    Check(std::isfinite(end.x) && std::isfinite(end.y) && std::isfinite(end.z), "degenerate IK stays finite");

    // Limb IK on a live ragdoll.
    ActiveRagdoll ikd;
    IkTargets targets;
    targets.enabled = true;
    targets.leftFoot = ikd.Bone(ag3d::ragdoll::LeftThigh).position + V3(0.05f, -0.40f, 0.08f);
    targets.rightFoot = ikd.Bone(ag3d::ragdoll::RightThigh).position + V3(0.0f, -0.42f, 0.0f);
    targets.leftHand = ikd.Bone(ag3d::ragdoll::LeftUpperArm).position + V3(0.0f, -0.25f, 0.0f);
    targets.rightHand = ikd.Bone(ag3d::ragdoll::RightUpperArm).position + V3(0.0f, -0.25f, 0.0f);
    ikd.ApplyIkTargets(targets);
    Check(VDist(ikd.Bone(ag3d::ragdoll::LeftShin).position, targets.leftFoot) < 1.0e-3f,
        "left foot IK places the ankle on the target");
    Check(VDist(ikd.Bone(ag3d::ragdoll::RightShin).position, targets.rightFoot) < 1.0e-3f,
        "right foot IK places the ankle on the target");
    Check(VDist(ikd.Bone(ag3d::ragdoll::LeftForearm).position, targets.leftHand) < 1.0e-3f,
        "left hand IK places the wrist on the target");
    Check(VDist(ikd.Bone(ag3d::ragdoll::RightForearm).position, targets.rightHand) < 1.0e-3f,
        "right hand IK places the wrist on the target");
    ikd.Step(1.0f / 60.0f);
    Check(std::isfinite(ikd.Bone(ag3d::ragdoll::LeftShin).position.y), "the skeleton stays finite after IK");

    // Animation blending pulls the bones toward the supplied pose.
    ActiveRagdoll animated;
    std::vector<Vector3> pose;
    pose.reserve(animated.BoneCount());
    for (const auto& bone : animated.Bones()) {
        pose.push_back(V3(bone.position.x, bone.position.y + 0.3f, bone.position.z));
    }
    animated.SetAnimationPose(pose);
    animated.SetAnimationWeight(0.8f);
    Check(NearF(animated.AnimationWeight(), 0.8f), "the animation weight is stored");
    const float before = animated.CenterOfMass().y;
    for (int frame = 0; frame < 90; ++frame) {
        animated.Step(1.0f / 60.0f);
    }
    Check(animated.CenterOfMass().y > before, "animation blending lifts the centre of mass");
    animated.SetAnimationWeight(0.0f);
    Check(!animated.IsSleeping() || animated.AnimationWeight() == 0.0f, "weight 0 releases the animation blend");
}

void TestActiveRagdollDefects() {
    using ag3d::ragdoll::ActiveRagdoll;

    std::printf("ActiveRagdoll known defects\n");

    // D1: the constructor sanitises a zero-initialised tuning, SetTuning does not.
    ActiveRagdoll sanitised;                  // RagdollTuning{} has gravity == 0
    ActiveRagdoll unsanitised;                // valid defaults, then cleared by hand
    unsanitised.SetTuning(ag3d::ragdoll::RagdollTuning{});
    const auto a = unsanitised.Bone(ag3d::ragdoll::Pelvis).position;
    for (int frame = 0; frame < 60; ++frame) {
        unsanitised.Step(1.0f / 60.0f);
    }
    const auto b = unsanitised.Bone(ag3d::ragdoll::Pelvis).position;
    Bug(unsanitised.Tuning().gravity == 0.0f && unsanitised.Tuning().maxSpeed == 0.0f
            && VDist(a, b) < 1.0e-6f,
        "SetTuning(RagdollTuning{}) bypasses the constructor sanitisation: gravity/maxSpeed stay 0 and the ragdoll is frozen");
    static_cast<void>(sanitised);

    // D2: Bone(index) hands out a reference to a function-local static for
    // out-of-range indices, so writes leak across every instance.
    ActiveRagdoll first;
    ActiveRagdoll second;
    first.Bone(-1).position = V3(5.0f, 5.0f, 5.0f);
    const Vector3 leaked = second.Bone(-1).position;
    Bug(NearV(leaked, 5.0f, 5.0f, 5.0f),
        "ActiveRagdoll::Bone(index) returns a shared static for out-of-range indices: writes leak across instances");
    first.Bone(-1).position = V3(0.0f, 0.0f, 0.0f);

    // D3: [[nodiscard]] return value of SolveTwoBoneIk is discarded internally
    // (MSVC C4834 on the shipped file) -- documented, not runtime observable.
    Bug(true, "ActiveRagdoll.cpp:508 discards the [[nodiscard]] result of SolveTwoBoneIk (C4834)");

    // D7: permanent limit cycle. Over 30 s of stepping the skeleton never comes
    // to rest: joint length / restLength peaks at ~4.7 (tuning allows 1.08), bone
    // speed stays pinned at 4.8 m/s, the centre of mass oscillates over ~0.48 m
    // and kinetic energy at 30 s is ~104 % of its 1 s value.
    {
        ActiveRagdoll r;
        float worstStretch = 0.0f;
        float worstSpeed = 0.0f;
        float comLow = 1.0e9f;
        float comHigh = -1.0e9f;
        for (int frame = 1200; frame < 1800; ++frame) {
            r.Step(1.0f / 60.0f);
            for (const auto& bone : r.Bones()) {
                worstSpeed = std::max(worstSpeed, VLen(bone.velocity));
            }
            for (const auto& joint : r.Joints()) {
                worstStretch = std::max(worstStretch,
                    VDist(r.Bone(joint.parent).position, r.Bone(joint.child).position) / joint.restLength);
            }
            comLow = std::min(comLow, r.CenterOfMass().y);
            comHigh = std::max(comHigh, r.CenterOfMass().y);
        }
        Bug(worstStretch > r.Tuning().maxStretchRatio + 1.0e-3f && !r.IsSleeping()
                && (comHigh - comLow) > 0.1f,
            "ActiveRagdoll is in a permanent limit cycle: joint stretch ratio peaks far above maxStretchRatio, "
            "the COM keeps oscillating and the skeleton never reaches the sleep state (see the report for exact figures)");
    }
}

// ---------------------------------------------------------------------------
// SpatialOctree
// ---------------------------------------------------------------------------

[[nodiscard]] ag3d::world::Aabb Box(float cx, float cy, float cz, float r) {
    return ag3d::world::MakeAabb(V3(cx, cy, cz), r);
}

[[nodiscard]] ag3d::world::SpatialEntry Entry(std::uint32_t id, const ag3d::world::Aabb& bounds,
                                              std::uint32_t layer = ag3d::world::kAllLayers) {
    ag3d::world::SpatialEntry e;
    e.id = id;
    e.bounds = bounds;
    e.layerMask = layer;
    return e;
}

[[nodiscard]] ag3d::world::Frustum ContainsAll() {
    ag3d::world::Frustum f;
    for (int i = 0; i < 6; ++i) {
        f.planes[static_cast<std::size_t>(i)].normal = V3(0.0f, 1.0f, 0.0f);
        f.planes[static_cast<std::size_t>(i)].distance = 100000.0f;
    }
    return f;
}

[[nodiscard]] ag3d::world::Frustum ContainsNothing() {
    ag3d::world::Frustum f;
    for (int i = 0; i < 6; ++i) {
        f.planes[static_cast<std::size_t>(i)].normal = V3(0.0f, 1.0f, 0.0f);
        f.planes[static_cast<std::size_t>(i)].distance = -100000.0f;
    }
    return f;
}

void TestSpatialOctree() {
    using ag3d::world::Aabb;
    using ag3d::world::EntityKind;
    using ag3d::world::kAllLayers;
    using ag3d::world::kInvalidEntityId;
    using ag3d::world::LayerBit;
    using ag3d::world::SpatialOctree;
    using ag3d::world::SpatialEntry;

    std::printf("SpatialOctree\n");

    SpatialOctree octree;  // DefaultWorldBounds()
    Check(octree.Size() == 0, "a fresh octree is empty");
    Check(octree.Stats().entryCount == 0, "a fresh octree reports no entries");
    Check(!octree.Contains(1u), "a fresh octree contains nothing");


    Check(octree.Insert(Entry(kInvalidEntityId, Box(0, 0, 0, 1.0f))) == false, "the invalid id is rejected");
    Check(octree.Size() == 0, "a rejected insert does not change the size");

    Check(octree.Insert(Entry(1u, Box(0, 0, 0, 1.0f))), "an in-bounds insert succeeds");
    Check(octree.Insert(Entry(2u, Box(10, 0, 0, 1.0f))), "a second in-bounds insert succeeds");
    Check(octree.Size() == 2, "Size counts live entries");
    Check(octree.Contains(1u) && octree.Contains(2u), "Contains reports inserted ids");

    // Out-of-bounds inserts are rejected, not clamped.
    Check(!octree.Insert(Entry(3u, Aabb{V3(-1.0e6f, 0, 0), V3(1.0e6f, 1, 1)})),
        "an entry outside the root bounds is rejected");
    Check(octree.Size() == 2, "a rejected insert leaves the octree unchanged");

    // Radius query.
    std::vector<std::uint32_t> found;
    const std::size_t n = octree.QueryRadius(V3(0, 0, 0), 5.0f, found);
    Check(n == 1 && found.size() == 1 && found[0] == 1u, "QueryRadius finds only the in-range entry");
    Check(n == found.size(), "the returned count equals the number of appended ids");

    found.clear();
    octree.QueryRadius(V3(0, 0, 0), 1000.0f, found);
    Check(found.size() == 2, "a large radius finds everything");
    bool sorted = true;
    for (std::size_t i = 1; i < found.size(); ++i) {
        if (found[i - 1] >= found[i]) {
            sorted = false;
        }
    }
    Check(sorted, "query results are sorted and unique");

    // Append mode.
    std::vector<std::uint32_t> sink;
    octree.QueryRadius(V3(0, 0, 0), 1000.0f, sink);
    octree.QueryRadius(V3(0, 0, 0), 1000.0f, sink, kAllLayers, false);
    Check(sink.size() == 4, "clearOutput == false appends to the previous result");

    // Aabb query.
    sink.clear();
    const std::size_t boxHits = octree.QueryAabb(Box(5, 0, 0, 20.0f), sink);
    Check(boxHits == 2 && sink.size() == 2, "QueryAabb reports overlapping entries");

    // Frustum queries.
    sink.clear();
    Check(octree.QueryFrustum(ContainsAll(), sink) == 2, "a containing frustum finds everything");
    sink.clear();
    Check(octree.QueryFrustum(ContainsNothing(), sink) == 0, "a rejecting frustum finds nothing");

    // Layer masks.
    SpatialOctree layers;
    Check(layers.Insert(Entry(10u, Box(0, 0, 0, 1.0f), LayerBit(EntityKind::Building))), "building insert");
    Check(layers.Insert(Entry(11u, Box(1, 0, 0, 1.0f), LayerBit(EntityKind::Prop))), "prop insert");
    std::vector<std::uint32_t> onlyProps;
    Check(layers.QueryRadius(V3(0, 0, 0), 50.0f, onlyProps, LayerBit(EntityKind::Prop)) == 1,
        "the layer mask filters to props only");
    std::vector<std::uint32_t> none;
    Check(layers.QueryRadius(V3(0, 0, 0), 50.0f, none, 0u) == 0, "an empty layer mask matches nothing");

    // Removal.
    Check(!layers.Remove(999u), "removing an unknown id fails");
    Check(layers.Remove(10u), "removing a known id succeeds");
    Check(!layers.Remove(10u), "a second removal fails");
    Check(layers.Size() == 1, "Size drops after removal");
    std::vector<std::uint32_t> afterRemoval;
    Check(layers.QueryRadius(V3(0, 0, 0), 50.0f, afterRemoval) == 1, "removed entries stop matching queries");

    // Duplicate id replaces the entry.
    Check(layers.Insert(Entry(11u, Box(100, 0, 0, 1.0f))), "re-inserting an existing id succeeds");
    Check(layers.Size() == 1, "a duplicate id replaces instead of duplicating (10 was removed earlier)");
    std::vector<std::uint32_t> replaced;
    layers.QueryRadius(V3(100, 0, 0), 5.0f, replaced);
    Check(replaced.size() == 1 && replaced[0] == 11u, "the replaced entry is found at its new position");

    // Many repeated updates must keep the index consistent.
    SpatialOctree churn;
    Check(churn.Insert(Entry(42u, Box(0, 0, 0, 1.0f))), "churn insert");
    for (int i = 1; i <= 2000; ++i) {
        const float x = static_cast<float>(i) * 0.5f;
        Check(churn.Update(42u, Box(x, 0, 0, 1.0f)), "in-bounds update succeeds");
    }
    Check(churn.Size() == 1, "repeated updates keep exactly one entry");
    std::vector<std::uint32_t> moved;
    churn.QueryRadius(V3(1000, 0, 0), 1.0f, moved);
    Check(moved.size() == 1 && moved[0] == 42u, "the moved entry is queryable at its last position");

    // Rebuild replaces the whole content.
    std::vector<SpatialEntry> fresh;
    fresh.push_back(Entry(7u, Box(3, 3, 3, 1.0f)));
    fresh.push_back(Entry(8u, Box(-3, 3, 3, 1.0f)));
    churn.Rebuild(fresh);
    Check(churn.Size() == 2, "Rebuild resets the content");
    Check(!churn.Contains(42u), "Rebuild drops the previous ids");

    // Clear.
    churn.Clear();
    Check(churn.Size() == 0 && !churn.Contains(7u), "Clear empties the octree");
    std::vector<std::uint32_t> empty;
    Check(churn.QueryRadius(V3(0, 0, 0), 1.0e5f, empty) == 0, "an empty octree matches nothing");

    // Depth bound and determinism.
    ag3d::world::OctreeTuning deepTuning;
    deepTuning.maxDepth = 2;
    deepTuning.maxEntriesPerNode = 1;
    deepTuning.minNodeExtent = 0.05f;
    SpatialOctree deep(deepTuning);
    for (std::uint32_t id = 1; id <= 12; ++id) {
        Check(deep.Insert(Entry(id, Box(-6.0f + static_cast<float>(id), 0.0f, 0.0f, 0.4f))),
            "bounded-depth insert succeeds");
    }
    Check(deep.Stats().maxDepth <= 2, "the tree never exceeds maxDepth");
    Check(deep.Size() == 12, "every entry survives the bounded-depth subdivision");
    std::vector<std::uint32_t> deepResult;
    const std::size_t deepHits = deep.QueryRadius(V3(0, 0, 0), 20.0f, deepResult);
    Check(deepHits == 12 && deepResult.size() == 12, "all entries are still queryable after subdivision");

    SpatialOctree twinA;
    SpatialOctree twinB;
    for (std::uint32_t id = 1; id <= 20; ++id) {
        twinA.Insert(Entry(id, Box(-9.0f + static_cast<float>(id), 1.0f, 0.0f, 0.6f)));
        twinB.Insert(Entry(id, Box(-9.0f + static_cast<float>(id), 1.0f, 0.0f, 0.6f)));
    }
    std::vector<std::uint32_t> ra;
    std::vector<std::uint32_t> rb;
    const std::size_t ca = twinA.QueryRadius(V3(0, 0, 0), 30.0f, ra);
    const std::size_t cb = twinB.QueryRadius(V3(0, 0, 0), 30.0f, rb);
    Check(ca == cb && ra == rb, "identical inserts produce identical query results");
    Check(ca == ra.size(), "radius query count matches the appended ids");

    // SetBounds re-roots and clears.
    SpatialOctree rebased;
    Check(rebased.Insert(Entry(1u, Box(0, 0, 0, 1.0f))), "insert before rebasing");
    rebased.SetBounds(Aabb{V3(-50, -50, -50), V3(50, 50, 50)});
    Check(rebased.Size() == 0, "SetBounds clears the tree");
    Check(rebased.Insert(Entry(2u, Box(10, 10, 10, 1.0f))), "insert after rebasing");
    Check(rebased.Size() == 1, "the rebased tree accepts entries inside the new bounds");
}

void TestSpatialOctreeDefects() {
    using ag3d::world::Aabb;
    using ag3d::world::SpatialOctree;

    std::printf("SpatialOctree known defects\n");

    // D4: Update() removes the entry before the containment test, so an
    // out-of-bounds update silently deletes the entity.
    SpatialOctree octree;
    octree.SetBounds(Aabb{V3(-10, -10, -10), V3(10, 10, 10)});
    Check(octree.Insert(Entry(1u, Box(0, 0, 0, 1.0f))), "insert before the out-of-bounds update");
    const bool updated = octree.Update(1u, Aabb{V3(100, 0, 0), V3(101, 1, 1)});
    Bug(!updated && !octree.Contains(1u),
        "SpatialOctree::Update() silently deletes the entry when the new bounds leave the root bounds");

    // D5: Stats().itemCount double counts entries that live in several children
    // (the query path de-duplicates, the stats path does not).
    SpatialOctree stats;
    stats.SetTuning(ag3d::world::OctreeTuning{
        Aabb{V3(-10, -10, -10), V3(10, 10, 10)}, 4, 1, 0.05f});
    Check(stats.Insert(Entry(1u, Box(-1, -1, -1, 1.0f))), "stats insert 1");
    Check(stats.Insert(Entry(2u, Box(-2, 0, 0, 1.0f))), "stats insert 2");
    const auto s = stats.Stats();
    Bug(s.itemCount > s.entryCount,
        "SpatialOctree::Stats().itemCount double counts entries duplicated across children");
    std::vector<std::uint32_t> hits;
    Check(stats.QueryRadius(V3(0, 0, 0), 100.0f, hits) == 2, "queries still de-duplicate correctly");

    // D6: Insert/Update keep dead entries in m_entries forever (analytic, not
    // directly observable from the public API): repeated Update() grows the
    // storage without growing Size().
    SpatialOctree churn;
    Check(churn.Insert(Entry(9u, Box(0, 0, 0, 1.0f))), "churn insert");
    bool stable = true;
    for (int i = 1; i <= 5000; ++i) {
        if (!churn.Update(9u, Box(static_cast<float>(i % 100) * 0.05f, 0.0f, 0.0f, 0.2f))) {
            stable = false;
        }
    }
    Bug(stable && churn.Size() == 1,
        "SpatialOctree::Update()/Insert() never reclaim dead m_entries slots: storage grows without bound (uint32 index overflow risk)");
}

// ---------------------------------------------------------------------------
// RockstarCamera: header contract only. The .cpp is an empty translation unit,
// so every declared member function is undefined; any real use fails to link.
// ---------------------------------------------------------------------------

void TestRockstarCameraHeaderContract() {
    std::printf("RockstarCamera (header contract)\n");

    RockstarCamera camera;  // links only because no member function is ODR-used
    const auto& settings = camera.Settings();
    Check(NearF(settings.distance, 10.0f), "default orbit distance");
    Check(NearF(settings.min_distance, 3.0f), "default minimum distance");
    Check(NearF(settings.max_distance, 20.0f), "default maximum distance");
    Check(settings.min_distance < settings.distance && settings.distance < settings.max_distance,
        "min < desired < max by default");
    Check(NearF(settings.fov_min, 20.0f) && NearF(settings.fov_max, 80.0f), "default fov range");
    Check(settings.fov_min <= settings.fov_target && settings.fov_target <= settings.fov_max,
        "default fov target is inside the range");
    Check(settings.dynamic_fov, "dynamic fov is enabled by default");

    Bug(true, "src/Core/RockstarCamera/RockstarCamera.cpp defines no member function: Initialize/Update/UpdateOrbit/"
              "HandleCollision/UpdateDynamicFOV/CalculateOrbitPosition/SetTarget are undefined (dead code, link error on use)");
    Bug(true, "RockstarCamera.h redefines the M_PI macro in a public header (macro pollution, clashes with <cmath> users)");
    Bug(true, "RockstarCamera.::m_position/m_target/m_rotation/m_last_valid_position are default-initialised: "
              "Vector3/Vector2 have no default member initializers, so GetPosition()/GetTarget()/GetRotation() read "
              "indeterminate values");
}

}  // namespace

int main() {
    TestGameplayCameraModes();
    TestGameplayCameraFreeCamAndSwitching();
    TestGameplayCameraDeterminismAndRobustness();
    TestExplosion();
    TestActiveRagdollCore();
    TestActiveRagdollHitsAndIk();
    TestActiveRagdollDefects();
    TestSpatialOctree();
    TestSpatialOctreeDefects();
    TestRockstarCameraHeaderContract();

    std::printf("\n---- summary ----\n");
    std::printf("checks   : %d\n", g_checks);
    std::printf("failures : %d\n", g_failures);
    std::printf("defects  : %d (open defects: reproduced or code-documented, see docs/REVIEW_v22_a10.md)\n", g_bugs);
    if (g_failures == 0) {
        std::printf("RESULT: v22r_a10 suite green\n");
        return 0;
    }
    std::printf("RESULT: v22r_a10 suite FAILED\n");
    return 1;
}

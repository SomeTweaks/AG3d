#include "Camera/CameraEffects.h"
#include "Camera/GameplayCamera.h"

#include <cmath>
#include <iostream>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool NearVector(
    const Vector3& lhs,
    const Vector3& rhs,
    float epsilon = 1.0e-3f) {
    return Near(lhs.x, rhs.x, epsilon)
        && Near(lhs.y, rhs.y, epsilon)
        && Near(lhs.z, rhs.z, epsilon);
}

void StepCamera(
    ag3d::camera::GameplayCamera& camera,
    const ag3d::camera::CameraInput& input,
    int ticks,
    ag3d::camera::CameraTransform* last = nullptr) {
    ag3d::camera::CameraTransform transform;
    for (int tick = 0; tick < ticks; ++tick) {
        transform = camera.Update(1.0f / 60.0f, input);
    }
    if (last != nullptr) {
        *last = transform;
    }
}

void TestThirdPersonFollow() {
    using namespace ag3d::camera;

    GameplayCameraTuning tuning;
    tuning.characterDistance = 4.0f;
    tuning.characterLookAtHeight = 1.5f;
    tuning.characterShoulderOffset = 0.0f;
    tuning.characterPitchDegrees = 10.0f;
    tuning.characterVelocityLead = 0.0f;
    tuning.characterFovDegrees = 60.0f;

    GameplayCamera camera(tuning);
    Check(camera.Mode() == CameraMode::ThirdPersonCharacter,
        "camera should default to third person");

    CameraInput input;
    input.focusPosition = {0.0f, 0.0f, 0.0f};
    input.focusForward = {0.0f, 0.0f, 1.0f};

    CameraTransform transform;
    StepCamera(camera, input, 240, &transform);

    Check(transform.position.z < -2.5f, "character camera should sit behind the focus");
    Check(transform.position.y > 1.8f, "character camera should sit above the focus");
    Check(transform.forward.z > 0.9f, "character camera should look toward the focus");
    Check(Near(transform.fovDegrees, 60.0f, 0.5f), "character camera should use its base FOV");
    Check(Near(transform.pitch, DegreesToRadians(-10.0f), 0.02f),
        "character camera should apply its downward pitch");
    Check(Near(transform.position.x, 0.0f, 0.01f), "zero shoulder offset should center the camera");

    GameplayCamera duplicate(tuning);
    CameraTransform duplicateTransform;
    StepCamera(duplicate, input, 240, &duplicateTransform);
    Check(NearVector(transform.position, duplicateTransform.position, 1.0e-4f),
        "camera should be deterministic for identical inputs");
    Check(NearVector(transform.forward, duplicateTransform.forward, 1.0e-4f),
        "camera orientation should be deterministic for identical inputs");

    // A sudden focus jump must be absorbed by the spring rather than teleporting.
    CameraInput jumped = input;
    jumped.focusPosition = {20.0f, 0.0f, 0.0f};
    const CameraTransform firstTick = camera.Update(1.0f / 60.0f, jumped);
    Check(firstTick.position.x < 5.0f, "spring should not teleport to a jumped focus");
    Check(firstTick.position.x > 0.0f, "spring should start moving toward the jumped focus");

    CameraTransform settled;
    StepCamera(camera, jumped, 240, &settled);
    Check(Near(settled.position.x, 20.0f, 1.0f),
        "spring should settle behind the jumped focus");

    camera.SetMode(CameraMode::ThirdPersonCharacter);
    Check(camera.Mode() == CameraMode::ThirdPersonCharacter, "mode setter should retain the mode");
}

void TestVehicleChase() {
    using namespace ag3d::camera;

    GameplayCameraTuning tuning;
    tuning.vehicleBaseDistance = 6.0f;
    tuning.vehicleMaxDistance = 11.0f;
    tuning.vehicleBaseFovDegrees = 62.0f;
    tuning.vehicleMaxFovDegrees = 80.0f;
    tuning.vehicleSpeedForMaxDistance = 45.0f;
    tuning.vehicleLookAhead = 0.0f;
    tuning.vehicleVelocityLead = 0.0f;
    tuning.vehicleLookAtHeight = 1.0f;

    GameplayCamera camera(tuning);
    camera.SetMode(CameraMode::VehicleChase);
    Check(camera.Mode() == CameraMode::VehicleChase, "camera should switch to vehicle chase");

    CameraInput input;
    input.focusPosition = {0.0f, 0.0f, 0.0f};
    input.focusForward = {0.0f, 0.0f, 1.0f};
    input.speed = 0.0f;

    CameraTransform slow;
    StepCamera(camera, input, 240, &slow);
    const float slowDistance = Distance(slow.position, slow.pivot);

    input.speed = 45.0f;
    CameraTransform fast;
    StepCamera(camera, input, 240, &fast);
    const float fastDistance = Distance(fast.position, fast.pivot);

    Check(fastDistance > slowDistance + 2.0f,
        "vehicle camera distance should grow with speed");
    Check(fast.fovDegrees > slow.fovDegrees + 10.0f,
        "vehicle camera FOV should grow with speed");
    Check(Near(slow.fovDegrees, 62.0f, 1.0f), "slow vehicle camera should use base FOV");
    Check(Near(fast.fovDegrees, 80.0f, 1.0f), "fast vehicle camera should reach max FOV");
    Check(fast.position.z < slow.position.z,
        "fast vehicle camera should trail farther behind the focus");
}

void TestCinematicOrbit() {
    using namespace ag3d::camera;

    GameplayCameraTuning tuning;
    tuning.orbitRadius = 12.0f;
    tuning.orbitHeight = 5.0f;
    tuning.orbitSpeedDegrees = 12.0f;
    tuning.orbitFovDegrees = 55.0f;
    tuning.orbitLookAtHeight = 1.2f;
    tuning.orbitBobAmplitude = 0.0f;

    GameplayCamera camera(tuning);
    camera.SetMode(CameraMode::CinematicOrbit);

    CameraInput input;
    input.focusPosition = {0.0f, 0.0f, 0.0f};

    const CameraTransform first = camera.Update(1.0f / 60.0f, input);
    CameraTransform last;
    StepCamera(camera, input, 60, &last);

    const float yawDelta = std::abs(WrapAngle(last.yaw - first.yaw));
    Check(yawDelta > 0.05f, "cinematic orbit should rotate over time");
    Check(Near(last.fovDegrees, 55.0f, 0.5f), "cinematic orbit should use its tuned FOV");

    const float orbitDistance = Distance(last.position, last.pivot);
    Check(orbitDistance > 11.0f && orbitDistance < 15.0f,
        "cinematic orbit should keep a stable radius");
    Check(last.position.y > last.pivot.y, "cinematic orbit should sit above its pivot");
}

void TestFreeCam() {
    using namespace ag3d::camera;

    GameplayCameraTuning tuning;
    tuning.freeMoveSpeed = 8.0f;
    tuning.freeBoostMultiplier = 3.0f;
    tuning.freeFovDegrees = 65.0f;

    GameplayCamera camera(tuning);
    camera.SetMode(CameraMode::FreeCam);

    CameraInput input;
    input.focusPosition = {0.0f, 0.0f, 0.0f};
    input.focusForward = {0.0f, 0.0f, 1.0f};
    input.lookYaw = 0.0f;
    input.lookPitch = 0.0f;
    input.moveForward = 1.0f;

    CameraTransform normal;
    StepCamera(camera, input, 60, &normal);
    Check(normal.position.z > 0.0f, "free camera should move forward");
    Check(normal.forward.z > 0.99f, "free camera should keep its view direction");
    Check(Near(normal.fovDegrees, 65.0f, 0.5f), "free camera should use its tuned FOV");

    GameplayCamera boosted(tuning);
    boosted.SetMode(CameraMode::FreeCam);
    CameraInput boostInput = input;
    boostInput.boost = true;

    CameraTransform fast;
    StepCamera(boosted, boostInput, 60, &fast);
    Check(fast.position.z > normal.position.z + 5.0f,
        "free camera boost should increase movement speed");

    // Look angles are absolute for free cam.
    CameraInput turn = input;
    turn.moveForward = 0.0f;
    turn.lookYaw = DegreesToRadians(90.0f);
    CameraTransform turned;
    StepCamera(boosted, turn, 2, &turned);
    Check(turned.forward.x > 0.99f, "free camera yaw should rotate the view toward +X");
}

void TestCollisionPullIn() {
    using namespace ag3d::camera;

    GameplayCameraTuning tuning;
    tuning.characterDistance = 4.0f;
    tuning.characterLookAtHeight = 1.5f;
    tuning.characterShoulderOffset = 0.0f;
    tuning.characterPitchDegrees = 10.0f;
    tuning.characterVelocityLead = 0.0f;

    GameplayCamera freeCamera(tuning);
    CameraInput input;
    input.focusPosition = {0.0f, 0.0f, 0.0f};
    input.focusForward = {0.0f, 0.0f, 1.0f};

    CameraTransform freeTransform;
    StepCamera(freeCamera, input, 240, &freeTransform);
    const float freeDistance = Distance(freeTransform.position, freeTransform.pivot);

    AabbCollisionProvider provider;
    provider.AddBox({0.0f, 1.5f, -2.5f}, {5.0f, 2.0f, 0.5f});

    GameplayCamera blockedCamera(tuning);
    blockedCamera.SetCollisionProvider(&provider);

    CameraTransform blocked;
    StepCamera(blockedCamera, input, 240, &blocked);
    const float blockedDistance = Distance(blocked.position, blocked.pivot);

    Check(blockedDistance < freeDistance - 1.5f,
        "geometry behind the camera should pull it inward");
    Check(blocked.position.z > -2.05f,
        "pulled-in camera should stay in front of the wall");
    Check(blockedDistance > 0.5f, "collision pull-in should respect the minimum distance");
    Check(Near(blocked.position.x, 0.0f, 0.01f), "collision pull-in should stay on the view ray");

    // Removing the wall lets the camera recover to its full distance.
    provider.Clear();
    CameraTransform recovered;
    StepCamera(blockedCamera, input, 240, &recovered);
    Check(Near(Distance(recovered.position, recovered.pivot), freeDistance, 0.5f),
        "camera should recover after the obstruction is removed");
}

void TestCameraShake() {
    using namespace ag3d::camera;

    CameraTransform base;
    base.position = {0.0f, 2.0f, -5.0f};
    base.pivot = {0.0f, 0.0f, 0.0f};
    base.forward = Normalize(base.pivot - base.position);
    base.right = Normalize(Cross({0.0f, 1.0f, 0.0f}, base.forward));
    base.up = Normalize(Cross(base.forward, base.right));
    base.yaw = YawFromDirectionXZ(base.forward);
    base.pitch = PitchFromDirection(base.forward);
    base.fovDegrees = 60.0f;

    CameraEffects effects;
    effects.SetTrauma(5.0f);
    Check(Near(effects.Trauma(), 1.0f), "trauma should clamp to one");

    effects.Reset();
    Check(Near(effects.Trauma(), 0.0f), "reset should clear trauma");
    Check(NearVector(effects.Apply(1.0f / 60.0f, base, nullptr).position, base.position),
        "zero trauma should leave the transform untouched");

    effects.Reset();
    effects.AddExplosion(1.0f);
    Check(effects.Trauma() > 0.5f, "explosion should add trauma");

    const CameraTransform shaken = effects.Apply(1.0f / 60.0f, base, nullptr);
    const float positionOffset = Distance(shaken.position, base.position);
    const float orientationOffset = std::abs(WrapAngle(shaken.yaw - base.yaw));
    Check(positionOffset > 1.0e-5f || orientationOffset > 1.0e-5f,
        "trauma should offset the camera transform");

    CameraEffects duplicate;
    duplicate.AddExplosion(1.0f);
    const CameraTransform duplicateShaken = duplicate.Apply(1.0f / 60.0f, base, nullptr);
    Check(NearVector(shaken.position, duplicateShaken.position, 1.0e-5f),
        "shake position should be deterministic for the same seed");
    Check(Near(shaken.yaw, duplicateShaken.yaw, 1.0e-5f),
        "shake rotation should be deterministic for the same seed");

    effects.AddImpact(0.5f);
    Check(effects.Trauma() > 0.5f, "impact should add trauma");

    CameraTransform settled;
    for (int tick = 0; tick < 600; ++tick) {
        settled = effects.Apply(1.0f / 60.0f, base, nullptr);
    }
    Check(effects.Trauma() < 1.0e-3f, "trauma should decay to zero");
    Check(NearVector(settled.position, base.position, 1.0e-5f),
        "camera should return to the base position after shake decays");
    Check(Near(settled.yaw, base.yaw, 1.0e-5f),
        "camera should return to the base orientation after shake decays");

    effects.SetSeed(1234u);
    effects.Reset();
    effects.AddExplosion(1.0f);
    const CameraTransform reseeded = effects.Apply(1.0f / 60.0f, base, nullptr);

    effects.SetSeed(1234u);
    effects.Reset();
    effects.AddExplosion(1.0f);
    const CameraTransform reseededAgain = effects.Apply(1.0f / 60.0f, base, nullptr);
    Check(NearVector(reseeded.position, reseededAgain.position, 1.0e-5f),
        "explicit seeds should reproduce the same shake");
}

void TestCollisionRaycast() {
    using namespace ag3d::camera;

    AabbCollisionProvider provider;
    provider.AddBox({0.0f, 0.0f, 5.0f}, {1.0f, 1.0f, 1.0f});
    provider.AddSphere({4.0f, 0.0f, 0.0f}, 1.0f);

    const CameraRayHit boxHit = provider.Raycast(
        {0.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        20.0f);
    Check(boxHit.hit, "ray should hit the box");
    Check(Near(boxHit.distance, 4.0f, 0.01f), "box hit distance should match its near face");
    Check(Near(boxHit.normal.z, -1.0f, 0.01f), "box hit normal should face the ray origin");

    const CameraRayHit sphereHit = provider.Raycast(
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        20.0f);
    Check(sphereHit.hit, "ray should hit the sphere");
    Check(Near(sphereHit.distance, 3.0f, 0.01f), "sphere hit distance should match its surface");

    const CameraRayHit miss = provider.Raycast(
        {0.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        20.0f);
    Check(!miss.hit, "ray should miss when no geometry intersects");
}

} // namespace

int main() {
    TestThirdPersonFollow();
    TestVehicleChase();
    TestCinematicOrbit();
    TestFreeCam();
    TestCollisionPullIn();
    TestCameraShake();
    TestCollisionRaycast();

    if (g_failures == 0) {
        std::cout << "All camera tests passed.\n";
        return 0;
    }

    std::cerr << g_failures << " camera test(s) failed.\n";
    return 1;
}

#include "Gameplay/Player/PlayerController.h"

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

void Simulate(ag3d::player::PlayerController& controller, const ag3d::player::PlayerInput& input, int frames) {
    for (int frame = 0; frame < frames; ++frame) {
        static_cast<void>(controller.Step(input, 1.0f / 60.0f));
    }
}

void TestGravityAndWalking() {
    using namespace ag3d;
    using namespace ag3d::player;

    PlayerCollisionWorld world;
    world.AddSolid({{-60.0f, -2.0f, -60.0f}, {60.0f, 0.0f, 60.0f}});

    PlayerTuning tuning;
    PlayerController controller(tuning, &world);
    controller.Reset({0.0f, 0.05f, 0.0f}, 0.0f);
    Simulate(controller, {}, 60);

    Check(controller.State().grounded, "player should settle on the ground");
    Check(Near(controller.State().position.y, 0.0f, 0.02f), "feet should rest on the ground surface");

    PlayerInput walk;
    walk.moveForward = 1.0f;
    walk.yawRadians = 0.0f;
    Simulate(controller, walk, 120);
    Check(controller.State().position.z > 3.0f, "walking should move the player forward");
    Check(controller.State().speed > 4.0f, "walking should reach walk speed");
    Check(controller.State().speed < tuning.sprintSpeed, "walking should stay below sprint speed");
    Check(controller.State().moveState == PlayerMoveState::Walking,
        "state should report walking while moving");

    controller.Reset({0.0f, 0.02f, 0.0f}, 0.0f);
    Simulate(controller, {}, 30);
    PlayerInput sprint;
    sprint.moveForward = 1.0f;
    sprint.sprintHeld = true;
    Simulate(controller, sprint, 90);
    Check(controller.State().speed > tuning.walkSpeed + 1.0f,
        "sprint should exceed walk speed");
    Check(controller.State().stamina < tuning.staminaMax,
        "sprinting should consume stamina");
    Check(controller.State().moveState == PlayerMoveState::Sprinting,
        "state should report sprinting");
}

void TestJumpAndCrouch() {
    using namespace ag3d;
    using namespace ag3d::player;

    PlayerCollisionWorld world;
    world.AddSolid({{-40.0f, -2.0f, -40.0f}, {40.0f, 0.0f, 40.0f}});

    PlayerController controller({}, &world);
    controller.Reset({0.0f, 0.02f, 0.0f}, 0.0f);
    Simulate(controller, {}, 30);

    PlayerInput jump;
    jump.jumpPressed = true;
    const PlayerState launched = controller.Step(jump, 1.0f / 60.0f);
    Check(!launched.grounded, "jump should leave the ground");
    Check(launched.velocity.y > 0.0f, "jump should create upward velocity");

    float peak = launched.position.y;
    for (int frame = 0; frame < 120; ++frame) {
        const PlayerState state = controller.Step({}, 1.0f / 60.0f);
        peak = std::max(peak, state.position.y);
    }
    Check(peak > 0.6f, "jump should gain meaningful height");
    Check(controller.State().grounded, "player should land after a jump");
    Check(Near(controller.State().position.y, 0.0f, 0.05f), "landing should return to the floor");

    controller.Reset({0.0f, 0.02f, 0.0f}, 0.0f);
    Simulate(controller, {}, 20);
    PlayerInput crouch;
    crouch.crouchHeld = true;
    Simulate(controller, crouch, 90);
    Check(controller.State().crouching, "crouch input should engage crouching");
    Check(controller.State().height < 1.10f, "crouching should lower the capsule");

    Simulate(controller, {}, 120);
    Check(!controller.State().crouching, "releasing crouch in open space should stand up");
    Check(controller.State().height > 1.70f, "standing should restore full height");

    // Low ceiling: standing must be blocked while the capsule would intersect.
    world.AddSolid({{-2.0f, 1.25f, -2.0f}, {2.0f, 3.0f, 2.0f}});
    controller.Reset({0.0f, 0.02f, 0.0f}, 0.0f);
    Simulate(controller, crouch, 90);
    Simulate(controller, {}, 90);
    Check(controller.State().crouching, "low ceiling should prevent standing");
    Check(controller.State().height < 1.10f, "player should stay crouched under a ceiling");

    world.Clear();
    world.AddSolid({{-40.0f, -2.0f, -40.0f}, {40.0f, 0.0f, 40.0f}});
    Simulate(controller, {}, 120);
    Check(!controller.State().crouching, "player should stand once headroom returns");
}

void TestSlopeSliding() {
    using namespace ag3d;
    using namespace ag3d::player;

    PlayerCollisionWorld world;
    const Vector3 normal = Normalize(Vector3{0.0f, std::cos(DegreesToRadians(55.0f)), std::sin(DegreesToRadians(55.0f))});
    PlaneCollider slope;
    slope.plane = Plane::FromPointNormal({0.0f, 0.0f, 0.0f}, normal);
    world.AddPlane(slope);

    PlayerTuning tuning;
    tuning.maxSlopeDegrees = 48.0f;
    PlayerController controller(tuning, &world);
    controller.Reset({0.0f, 0.05f, 0.0f}, 0.0f);

    const Vector3 slide = controller.ComputeSlideAcceleration(normal);
    Check(slide.z > 0.1f, "steep slope should produce downhill acceleration");
    Check(Near(Dot(slide, normal), 0.0f, 0.2f), "slide acceleration should be tangential");

    const Vector3 flatSlide = controller.ComputeSlideAcceleration({0.0f, 1.0f, 0.0f});
    Check(LengthSquared(flatSlide) < 1.0e-5f, "flat ground should not slide");

    Simulate(controller, {}, 180);
    Check(controller.State().position.z > 0.5f, "player should slide downhill along +Z");
    Check(controller.State().position.y < -0.2f, "sliding downhill should lose height");
    Check(controller.State().grounded, "sliding should remain grounded");
}

} // namespace

int main() {
    TestGravityAndWalking();
    TestJumpAndCrouch();
    TestSlopeSliding();

    if (g_failures == 0) {
        std::cout << "All player tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " player test(s) failed.\n";
    return 1;
}

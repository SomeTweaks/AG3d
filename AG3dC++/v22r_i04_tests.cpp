// AG3D v22 Round 4 AI Review Regression Tests 
// Tests for the v22 AI module (src/AI) including AIMath, Perception, TaskFSM, 
// PopulationSpawner, RoadNetwork and TrafficVehicle (v22). 
// Compile: cl /std:c++20 /EHsc /I src v22r_i04_tests.cpp /Fe:v22r_i04_tests.exe 
#include "AI/Core/Perception.h" 
#include "AI/Core/TaskFSM.h" 
#include "AI/Population/PopulationSpawner.h" 
#include "AI/Population/RoadNetwork.h" 
#include "AI/v22/TrafficVehicle.h" 
#include <cmath> 
#include <cstdint> 
#include <iostream> 
#include <vector> 
namespace { 
int g_failures = 0; 
void Check(bool condition, const char* message) { 
    if (!condition) { 
        std::cerr << ""FAIL: "" << message << ""\n""; 
        ++g_failures; 
    } 
} 
[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) { 
    return std::abs(lhs - rhs) <= epsilon; 
} 
// --------------------------------------------------------------------------- 
// AIMath / DeterministicRng 
// --------------------------------------------------------------------------- 
void TestAIMathRng() { 
    using namespace ag3d::ai; 
    DeterministicRng zero; 
    DeterministicRng explicitZero(0u); 
    Check(zero.NextUInt32() == explicitZero.NextUInt32(), 
        "zero seed should map to the canonical state"); 
    DeterministicRng a(0x9E3779B9u); 
    DeterministicRng b(0x9E3779B9u); 
        Check(a.NextUInt32() == b.NextUInt32(), 
            "DeterministicRng should be bit-identical for the same seed"); 
    } 
    DeterministicRng c(0x12345678u); 
    bool diverged = false; 
// --------------------------------------------------------------------------- 
// AIMath / DeterministicRng 
// --------------------------------------------------------------------------- 
void TestAIMathRng() { 
    using namespace ag3d::ai; 
    DeterministicRng zero; 
    DeterministicRng explicitZero(0u); 
    Check(zero.NextUInt32() == explicitZero.NextUInt32(), 
        "zero seed should map to the canonical state"); 
    DeterministicRng a(0x9E3779B9u); 
    DeterministicRng b(0x9E3779B9u); 
    for (int i = 0; i < 1000; ++i) { 
        Check(a.NextUInt32() == b.NextUInt32(), 
            "DeterministicRng should be bit-identical for the same seed"); 
    } 
    DeterministicRng c(0x12345678u); 
    bool diverged = false; 
    for (int i = 0; i < 100; ++i) { 
    if (a.NextUInt32() != c.NextUInt32()) { diverged = true; break; } 
    } 
    Check(diverged, "different seeds should produce different streams"); 
    DeterministicRng rng(42u); 
    for (int i = 0; i < 10000; ++i) { 
        const float f = rng.NextFloat01(); 
    } 
    for (int i = 0; i < 10000; ++i) { 
        const float f = rng.NextSignedFloat(); 
    } 
    Check(Near(DegreesToRadians(180.0f), 3.141592653589793f, 1e-6f), "DegreesToRadians(180) should equal pi"); 
    Check(Near(RadiansToDegrees(3.141592653589793f), 180.0f, 1e-6f), "RadiansToDegrees(pi) should equal 180"); 
    Check(Saturate(-0.5f) == 0.0f, "Saturate should clamp to 0"); 
    Check(Saturate(1.5f) == 1.0f, "Saturate should clamp to 1"); 
    Check(Saturate(0.5f) == 0.5f, "Saturate should pass through mid-range"); 
    Check(Length(Vector3{3.0f, 0.0f, 4.0f}) == 5.0f, "3-4-5 triangle length"); 
    Check(Distance(Vector3{0,0,0}, Vector3{3,0,4}) == 5.0f, "3-4-5 distance"); 
    Check(Near(Dot(Vector3{1,0,0}, Vector3{0,1,0}), 0.0f), "orthogonal dot is zero"); 
    Check(Near(Dot(Vector3{1,0,0}, Vector3{1,0,0}), 1.0f), "self dot is one"); 
    Check(Near(LengthSquared(Vector3{3,0,4}), 25.0f), "3-4-5 length squared"); 
    Check(Near(Normalize(Vector3{3,0,0}).x, 1.0f), "normalize X unit vector"); 
    Check(Near(Normalize(Vector3{0,0,0}).z, 1.0f), "zero vector falls back to +Z"); 
    Check(Near(WrapAngle(0.0f), 0.0f), "WrapAngle(0) is zero"); 
    Check(Near(WrapAngle(6.283185307f), 0.0f, 1e-5f), "WrapAngle(2pi) wraps to zero"); 
    Check(Near(YawFromDirectionXZ(Vector3{0,0,1}), 0.0f), "forward +Z yaw is zero"); 
    Check(Near(YawFromDirectionXZ(Vector3{1,0,0}), 1.570796327f, 1e-5f), "forward +X yaw is pi/2"); 
    Check(Near(DirectionFromYawXZ(0.0f).z, 1.0f), "yaw 0 direction is +Z"); 
    Check(Near(DirectionFromYawXZ(1.570796327f).x, 1.0f, 1e-5f), "yaw pi/2 direction is +X"); 
} 
// --------------------------------------------------------------------------- 
// Perception 
// --------------------------------------------------------------------------- 
void TestPerception() { 
    using namespace ag3d::ai; 
    PerceptionTuning tuning; 
    tuning.visionRange = 40.0f; 
    tuning.visionHalfAngleDegrees = 45.0f; 
    tuning.verticalHalfAngleDegrees = 30.0f; 
    tuning.hearingRadius = 20.0f; 
    tuning.closeSenseRadius = 2.0f; 
    tuning.memorySeconds = 2.0f; 
    tuning.hearingConfidence = 0.55f; 
    tuning.threatConfidenceThreshold = 0.1f; 
    Perception perception(tuning); 
    PerceptionTarget front; 
    front.id = 1; 
    front.position = {0.0f, 0.0f, 10.0f}; 
    front.threatWeight = 1.0f; 
    PerceptionTarget behind; 
    behind.id = 2; 
    behind.position = {0.0f, 0.0f, -8.0f}; 
    behind.soundLevel = 1.0f; 
    behind.threatWeight = 5.0f; 
    PerceptionTarget side; 
    side.id = 3; 
    side.position = {10.0f, 0.0f, 0.0f}; 
    side.threatWeight = 0.5f; 
    const Vector3 observer{0.0f, 0.0f, 0.0f}; 
    const Vector3 forward{0.0f, 0.0f, 1.0f}; 

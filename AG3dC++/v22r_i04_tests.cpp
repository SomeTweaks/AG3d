// AG3D v22 Round 4 AI Review Regression Tests
// Tests for v22 AI module (src/AI): AIMath, Perception, TaskFSM,
// PopulationSpawner, RoadNetwork.
// Compile: cl /std:c++20 /EHsc /I src v22r_i04_tests.cpp /Fe:v22r_i04_tests.exe
#include "AI/Core/Perception.h"
#include "AI/Core/TaskFSM.h"
#include "AI/Population/PopulationSpawner.h"
#include "AI/Population/RoadNetwork.h"
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>
namespace {
int g_failures = 0;
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}
[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

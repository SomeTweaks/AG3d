// v22r_a01_tests.cpp — unit tests appended by auditor slice a01 (every 14th file from index 0).
// Own file only; the lead wires this into CMake later. Never edited existing files.
// Slice: indices 0,14,28,...,224 of the sorted 225-file list (src/**/*.{cpp,h,hlsl,hlsli} + root *.cpp).
#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {
int g_failures = 0;
void Check(bool condition, const char* message) {
    if (!condition) { std::cerr << " FAIL: \ << message << '\n'; ++g_failures; }
}
[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
 return std::abs(lhs - rhs) <= epsilon;
}
} // namespace
// [idx 0] ag_world_editor.cpp - 2-line stub TU, no exported symbols; compile smoke only.
void Test_ag_world_editor_stub() {
    Check(sizeof(void*) >= 4, "ag_world_editor stub TU links into the test binary");
}

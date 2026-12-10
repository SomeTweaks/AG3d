// ---------------------------------------------------------------------------
// v22r_b17_tests.cpp - regression tests for REVIEW_v22_b17.md (PHYSICS round 2).
//
// Scope: findings P1..P26 in F:\AG3D\AG3dC++\docs\REVIEW_v22_b17.md.
//
// Design notes
// ------------
// * Fully self-contained: no engine headers are included, so this file builds
//   with any C++20 compiler:
//       cl /std:c++20 /EHsc v22r_b17_tests.cpp && v22r_b17_tests.exe
// * Every numeric test re-implements the exact formula that lives in the engine
//   source (src\Physics\**, src\Core\Math\AGMath.h, src\Renderer\**) and asserts
//   the *correct* contract. A bug check therefore FAILS on today's tree and
//   PASSES once the fix in REVIEW_v22_b17.md is applied - it is a gate, not a
//   snapshot.
// * Source-text tests read the engine tree when it is present and degrade to
//   SKIP otherwise, so the binary is runnable in a bare tree.
// * Determinism: no rand(), no time(), no mutable statics.
// ---------------------------------------------------------------------------
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;
int g_skips = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

void Skip(const char* message) {
    ++g_skips;
    std::cerr << "SKIP: " << message << '\n';
}

[[nodiscard]] bool Near(float lhs, float rhs, float eps = 1.0e-4f) {
    return std::fabs(lhs - rhs) <= eps;
}

// ---------------------------------------------------------------------------
// Minimal math mirror of ag3d:: (AGMath.h) used by the physics mirrors.
// ---------------------------------------------------------------------------
struct V3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
[[nodiscard]] V3 Add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
[[nodiscard]] V3 Sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
[[nodiscard]] V3 Mul(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
[[nodiscard]] float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
[[nodiscard]] V3 Cross(V3 a, V3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
[[nodiscard]] float Len(V3 a) { return std::sqrt(Dot(a, a)); }
[[nodiscard]] V3 Norm(V3 a, V3 fallback = {0.0f, 1.0f, 0.0f}) {
    if (Dot(a, a) <= 1.0e-12f) return fallback;
    return Mul(a, 1.0f / std::sqrt(Dot(a, a)));
}
[[nodiscard]] float Saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
constexpr float kPi = 3.14159265358979323846f;

// ---------------------------------------------------------------------------
// Source location. Accepts, in order:
//   AG3D_SRC_ROOT  - directory containing Physics\ and Core\Math\
//   the default    - F:\AG3D\AG3dC++\src
// ---------------------------------------------------------------------------
[[nodiscard]] std::string SrcRoot() {
    if (const char* env = std::getenv("AG3D_SRC_ROOT")) {
        if (*env) return env;
    }
    return "F:\\AG3D\\AG3dC++\\src";
}

[[nodiscard]] std::string ReadFileOrEmpty(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

[[nodiscard]] bool SourceHas(const std::string& relative, const char* needle) {
    const std::string text = ReadFileOrEmpty(SrcRoot() + "\\" + relative);
    if (text.empty()) return false;
    return text.find(needle) != std::string::npos;
}

[[nodiscard]] bool SourceAvailable(const std::string& relative) {
    return !ReadFileOrEmpty(SrcRoot() + "\\" + relative).empty();
}


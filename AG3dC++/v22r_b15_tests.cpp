#include <iostream>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <cmath>
#include <algorithm>
#include <random>
#include <chrono>

namespace fs = std::filesystem;

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << " FAIL: \ << message << \\\n\;
 ++g_failures;
 } else {
 std::cout << \PASS: \ << message << \\\n\;
 }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
 return std::abs(lhs - rhs) <= epsilon;
}


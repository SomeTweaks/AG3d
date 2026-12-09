// AG3D v22 Round 1 Audit Regression Tests  
// Tests for critical issues found in REVIEW_v22_a01.md  
// Compile: cl /std:c++20 /EHsc /I src v22r_a01_tests.cpp /Fe:v22r_a01_tests.exe  
  
#include <cassert>  
#include <cmath>  
#include <cstdint>  
#include <vector>  
#include <string>  
#include <unordered_map>  
#include <memory>  
 
// Test 1: ApproxEqual usage (V4 determinism violation)  
namespace ag3d {  
    inline bool ApproxEqual(float a, float b, float eps = 1e-3f) {  
        return std::abs(a - b) <= eps;  
    }  
}  
  
void TestApproxEqual() {  
    using namespace ag3d;  
    assert(ApproxEqual(1.0f, 1.0001f));  
    assert(!ApproxEqual(1.0f, 1.01f));  
    assert(ApproxEqual(-0.5f, -0.5001f));  
    assert(ApproxEqual(0.0f, 1e-4f));  
}  
 

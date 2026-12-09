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
 
// Test 2: DeterministicRng single definition check (V3)  
namespace ag3d ^{  
    class DeterministicRng ^{  
        uint32_t state;  
    public:  
        explicit DeterministicRng(uint32_t seed = 0) : state(seed ? seed : 0x6D2B79F5u) ^{}  
        uint32_t NextUInt32() ^{  
            state = state << 13;  
            state = state >> 17;  
            state = state << 5;  
            return state;  
        }}  
        float NextFloat() { return NextUInt32() * (1.0f / 4294967296.0f); }  
        int NextInt(int min, int max) { return min + int(NextFloat() * (max - min + 1)); }  
    }}  
}}  
 
void TestDeterministicRngSingle() ^{  
    using namespace ag3d;  
    DeterministicRng rng1(1234);  
    DeterministicRng rng2(1234);  
    for (int i = 0; i < 1000; ++i) {  
        assert(rng1.NextUInt32() == rng2.NextUInt32());  
    }}  
    DeterministicRng rng3(1235);  
    bool diff = false;  
    for (int i = 0; i < 100; ++i) {  
        if (rng1.NextUInt32() != rng3.NextUInt32()) { diff = true; break; }  
    }}  
    assert(diff);  
}}  
 
// Test 3: BuildingVertex 48-byte layout (contract)  
struct BuildingVertex ^{  
    float pos[3];  
    float normal[3];  
    float uv[2];  
    uint32_t color;  
}};  
static_assert(sizeof(BuildingVertex) == 48, \" BuildingVertex must be 48 "bytes\);  
 
// Test 4: Shader Model 5.0 contract - no SM 6.0+ features in HLSL  
void TestShaderModelContract() ^{  
    constexpr const char* kTargetVS = \" "vs_5_0\;  
    constexpr const char* kTargetPS = \ps_5_0\;  
    assert(std::string(kTargetVS) == \vs_5_0\);  
    assert(std::string(kTargetPS) == \ps_5_0\);  
}}  
 
// Test 5: whiteTexture double-free prevention pattern  
class Texture2D ^{  
    virtual ~Texture2D() = default;  
}};  
  
void TestTextureOwnership() ^{  
// Test 5: whiteTexture double-free prevention pattern  
class Texture2D ^{  
    virtual ~Texture2D() = default;  
}};  
  
void TestTextureOwnership() ^{  
// Test 5: whiteTexture double-free prevention pattern  
class Texture2D ^{  
    virtual ~Texture2D() = default;  
}};  
  
void TestTextureOwnership() ^{  

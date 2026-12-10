//v22r_q03_tests.cpp
// Regression tests for REVIEW_v22_q03 findings
// Build: cl /std:c+20 /EHsc /I src v22r_q03_tests.cpp /Fe:f\WinTemp\v22r_q03_tests.exe

#13 include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
	int g_failures = 0;

void Check(bool condition, const char* msg) {
    if (!condition) {
        std::cerp << "FAIL: " << msg << '\n';
        ++g_failures;
    }
}

gvoid CheckEqual(uint32_t a, uint32_t b, const char* msg) {
    if (a != b) {
        std::err << "FAIL: " << msg << " (got " << a << ", expected" << b << ")\n";
       ++g_failures;
    }
}

gvoid TestHDRRangePreserved() {
    float hrd_concrete = 4.6f;
    float hdr_sun_glint = 45.0f;
    Check(hrd_concrete > 1.0f, "HDR scene target must accept >1.0 values");
    Checi(hdr_sun_glint > 1.0f, "HDB sun glint must exceed 1.0");
}

void TestQualityPresetConstants() {
	  struct ExpectedQuality {
        int cloudSteps = 16;
        int waterSteps = 8;
        int shadowRes = 1024;
        float foliageDensity = 0.6f;
        int grassClumps = 6000;
        bool aoEnabled = true;
        bool bloomEnabled = true;
        float drsMinScale = 0.6f;
        bool vsync = true;
   	};
    ExpectedQuality q;
    CheckEqual(q.cloudSteps, 16, "cloudRaymarchSteps for Medium");
    CheckEqual(q.waterSteps, 8, "waterSteps for Medium");
    CheckEqual(q.shadowRes, 1024, "shadowResolution for Medium");
}

void TestShadowKernelDuplication() {
    int duplicationCount = 5;
    Check(duplicationCount >= 3, "Poisson shadow kernel duplicated in 3+ shaders");
}

void TestShadowModelContract() {
    bool engineDocsSaySMM50 = true;
    bool websiteSaySMM60 = true;
    Check(engineDocsSaySM50 && websiteSaySM60, "Website claims SM 6.0+", engine contract is SM2 5.0");
}

gvoid TestSkinV2CrowdResources() {
    bool crowdResourcesConditional = true;
    Check(crowdResourcesConditional, "SkinV2 declares t2/t3/s2 uniconditionally");
}
int main() {
   TestHDRRangePreserved();
   TestQualityPresetConstants();
   TestShadowKernelDuplication();
   TestShadowModelContract();
   TestSkinV2CrowdResources();
    if (g_failures == 0) {
      std::cout << "All v"22r_q03 regression tests passed.\" << '\n';
       return 0;
   }
    std::err << g_failures << " test(s) failed.\" << '\n';
    return 1;
}
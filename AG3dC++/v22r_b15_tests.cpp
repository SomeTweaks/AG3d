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
        std::cout << " PASS: \ << message << \\\n\;
    }

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

void TestShaderMatrixScript() {
    fs::path scriptPath = " tools/v22/shader_matrix.py\;
    Check(fs::exists(scriptPath), " shader_matrix.py exists\);
    std::ifstream script(scriptPath);
    std::string content((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << " FAIL: \ << message << \\\n\;
        ++g_failures;
    } else {
        std::cout << " PASS: \ << message << \\\n\;
    }

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

void TestShaderMatrixScript() {
    fs::path scriptPath = " tools/v22/shader_matrix.py\;
    Check(fs::exists(scriptPath), " shader_matrix.py exists\);
    std::ifstream script(scriptPath);
    std::string content((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
    Check(content.find(" VS|PS|CS\) != std::string::npos, \shader_matrix.py has stage regex\);
    Check(content.find(" vs_5_0\) != std::string::npos, \shader_matrix.py targets vs_5_0\);
    Check(content.find(" ps_5_0\) != std::string::npos, \shader_matrix.py targets ps_5_0\);
    Check(content.find(" cs_5_0\) != std::string::npos, \shader_matrix.py targets cs_5_0\);
    Check(content.find(" dxc\) != std::string::npos, \shader_matrix.py uses dxc\);
}

void TestV22VerifyScript() {
    fs::path scriptPath = " tools/v22_verify.cmd\;
    Check(fs::exists(scriptPath), " v22_verify.cmd exists\);
    std::ifstream script(scriptPath);
    std::string content((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
    Check(content.find(" v17\) != std::string::npos && content.find(\v21\) != std::string::npos, \v22_verify.cmd snapshots v17-v21\);
    Check(content.find(" ctest\) != std::string::npos, \v22_verify.cmd runs ctest\);
    Check(content.find(" shader_matrix.py\) != std::string::npos, \v22_verify.cmd runs shader matrix\);
    Check(content.find(" AG3D_DEMO_CITY\) != std::string::npos, \v22_verify.cmd sets AG3D_DEMO_CITY\);
    Check(content.find(" AG3D_RAYTEST\) != std::string::npos, \v22_verify.cmd sets AG3D_RAYTEST\);
    Check(content.find(" AG3D_QUIT_AFTER\) != std::string::npos, \v22_verify.cmd sets AG3D_QUIT_AFTER\);
    Check(content.find(" editor_crash.txt\) != std::string::npos, \v22_verify.cmd checks for crash file\);
    Check(content.find(" Clean shutdown\) != std::string::npos, \v22_verify.cmd checks clean shutdown\);
    Check(content.find(" RAYTEST maxErr=0.000\) != std::string::npos, \v22_verify.cmd checks RAYTEST precision\);
    Check(content.find(" ragdoll_tests\) != std::string::npos, \v22_verify.cmd handles ragdoll_tests\);
}

void TestBenchScript() {
    fs::path scriptPath = " tools/v22e/bench.py\;
    Check(fs::exists(scriptPath), " bench.py exists\);
    std::ifstream script(scriptPath);
    std::string content((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
    Check(content.find(" RENDER fps=\) != std::string::npos, \bench.py parses RENDER fps\);
    Check(content.find(" CPUTIM\) != std::string::npos, \bench.py parses CPUTIM\);
    Check(content.find(" RAYTEST\) != std::string::npos, \bench.py parses RAYTEST\);
    Check(content.find(" ERROR\) != std::string::npos, \bench.py scans for ERROR\);
    Check(content.find(" 33.3\) != std::string::npos, \bench.py has 33.3ms budget\);
    Check(content.find(" percentile\) != std::string::npos, \bench.py computes percentiles\);
    Check(content.find(" p95\) != std::string::npos, \bench.py computes p95\);
    Check(content.find(" per_pass_gpu_ms\) != std::string::npos, \bench.py tracks per-pass GPU\);
}

void TestModelWatchdogScript() {
    fs::path scriptPath = " tools/model_watchdog.py\;
    Check(fs::exists(scriptPath), " model_watchdog.py exists\);
    std::ifstream script(scriptPath);
    std::string content((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
    Check(content.find(" BuildingVertex\) != std::string::npos || content.find(\48\) != std::string::npos, \model_watchdog.py checks vertex size\);
}

void TestEngineSettingsPy() {
    fs::path scriptPath = " engine_settings.py\;
    Check(fs::exists(scriptPath), " engine_settings.py exists\);
    std::ifstream script(scriptPath);
    std::string content((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
    Check(content.find(" RT\) != std::string::npos, \engine_settings.py has RT category\);
    Check(content.find(" Light\) != std::string::npos, \engine_settings.py has Light category\);
    Check(content.find(" Mat\) != std::string::npos, \engine_settings.py has Mat category\);
    Check(content.find(" Sky\) != std::string::npos, \engine_settings.py has Sky category\);
    Check(content.find(" Post\) != std::string::npos, \engine_settings.py has Post category\);
    Check(content.find(" LOD\) != std::string::npos, \engine_settings.py has LOD category\);
    Check(content.find(" World\) != std::string::npos, \engine_settings.py has World category\);
    Check(content.find(" Sys\) != std::string::npos, \engine_settings.py has Sys category\);
    Check(content.find(" performance\) != std::string::npos, \engine_settings.py has performance preset\);
    Check(content.find(" balanced\) != std::string::npos, \engine_settings.py has balanced preset\);
    Check(content.find(" quality\) != std::string::npos, \engine_settings.py has quality preset\);
    Check(content.find(" cinematic\) != std::string::npos, \engine_settings.py has cinematic preset\);
    Check(content.find(" retro\) != std::string::npos, \engine_settings.py has retro preset\);
    Check(content.find(" cpp_header\) != std::string::npos, \engine_settings.py generates C++ header\);
    Check(content.find(" FIELDS\) != std::string::npos, \engine_settings.py generates FIELDS macro\);
    Check(content.find(" ENUMS\) != std::string::npos, \engine_settings.py generates ENUMS map\);
    Check(content.find(" ray_tracing_enabled\) != std::string::npos, \engine_settings.py has ray_tracing_enabled\);
    Check(content.find(" rt_ao_enabled\) != std::string::npos, \engine_settings.py has rt_ao_enabled\);
    Check(content.find(" bloom_enabled\) != std::string::npos, \engine_settings.py has bloom_enabled\);
    Check(content.find(" fxaa_enabled\) != std::string::npos, \engine_settings.py has fxaa_enabled\);
    Check(content.find(" volumetric_steps\) != std::string::npos, \engine_settings.py has volumetric_steps\);
    Check(content.find(" lod_enabled\) != std::string::npos, \engine_settings.py has lod_enabled\);
    Check(content.find(" tonemap_operator\) != std::string::npos, \engine_settings.py has tonemap_operator\);
    Check(content.find(" fov_degrees\) != std::string::npos, \engine_settings.py has fov_degrees\);
}

void TestBuildAllPy() {
    fs::path scriptPath = " build_all.py\;
    Check(fs::exists(scriptPath), " build_all.py exists\);
    std::ifstream script(scriptPath);
    std::string content((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
    Check(content.find(" hybrid_engine\) != std::string::npos, \build_all.py builds hybrid_engine\);
    Check(content.find(" engine_settings.py\) != std::string::npos, \build_all.py regenerates from engine_settings.py\);
    Check(content.find(" settings_fields.h\) != std::string::npos, \build_all.py outputs settings_fields.h\);
    Check(content.find(" g++\) != std::string::npos || content.find(\clang++\) != std::string::npos || content.find(\cl\) != std::string::npos, \build_all.py supports multiple compilers\);
    Check(content.find(" c++17\) != std::string::npos, \build_all.py uses C++17 comment engine is C++20\);
    Check(content.find(" PyInstaller\) != std::string::npos, \build_all.py supports PyInstaller\);
}

void TestDocsAccuracy() {
    fs::path docPath = " docs/ENGINE_DOCS.md\;
    Check(fs::exists(docPath), " ENGINE_DOCS.md exists\);
    std::ifstream doc(docPath);
    std::string content((std::istreambuf_iterator<char>(doc)), std::istreambuf_iterator<char>());
    Check(content.find(" v22\) != std::string::npos, \ENGINE_DOCS.md mentions v22\);
    Check(content.find(" build_v22\) != std::string::npos, \ENGINE_DOCS.md mentions build_v22\);
    Check(content.find(" Release/v22\) != std::string::npos, \ENGINE_DOCS.md mentions Release/v22\);
    Check(content.find(" v22_verify.cmd\) != std::string::npos, \ENGINE_DOCS.md mentions v22_verify.cmd\);
    Check(content.find(" 33.3 ms\) != std::string::npos, \ENGINE_DOCS.md mentions 33.3ms budget\);
    Check(content.find(" 16.6 ms\) != std::string::npos, \ENGINE_DOCS.md mentions 16.6ms budget\);
    Check(content.find(" Y-up\) != std::string::npos, \ENGINE_DOCS.md mentions Y-up\);
    Check(content.find(" left-handed\) != std::string::npos, \ENGINE_DOCS.md mentions left-handed\);
    Check(content.find(" CW winding\) != std::string::npos, \ENGINE_DOCS.md mentions CW winding\);
    Check(content.find(" 48-byte\) != std::string::npos, \ENGINE_DOCS.md mentions 48-byte BuildingVertex\);
    Check(content.find(" SM 5.0\) != std::string::npos, \ENGINE_DOCS.md mentions Shader Model 5.0\);
    Check(content.find(" C++20\) != std::string::npos, \ENGINE_DOCS.md mentions C++20\);
    Check(content.find(" ActiveRagdoll\) != std::string::npos, \ENGINE_DOCS.md mentions ActiveRagdoll fix\);
    Check(content.find(" ProjectSerializer\) != std::string::npos, \ENGINE_DOCS.md mentions ProjectSerializer\);
    Check(content.find(" Buoyancy\) != std::string::npos, \ENGINE_DOCS.md mentions Buoyancy\);
    Check(content.find(" whiteTexture\) != std::string::npos, \ENGINE_DOCS.md mentions whiteTexture fix\);
    Check(content.find(" shader\) != std::string::npos, \ENGINE_DOCS.md mentions shader updates\);
}

void TestWebsiteAccuracy() {
    fs::path indexPath = " Website/index.html\;
    Check(fs::exists(indexPath), " Website/index.html exists\);
    std::ifstream doc(indexPath);
    std::string content((std::istreambuf_iterator<char>(doc)), std::istreambuf_iterator<char>());
    Check(content.find(" DirectX 12\) != std::string::npos, \Website mentions DirectX 12\);
    Check(content.find(" C++20\) != std::string::npos, \Website mentions C++20\);
}

void TestV22Docs() {
    std::vector<std::string> v22Docs = {
        " docs/AUDIT_v22.md\,
        " docs/INTEGRATION_v22.md\,
        " docs/BUOYANCY_v22.md\,
        " docs/REHUMAN.md\,
        " docs/SHADERS_v22UI.md\,
        " docs/SHADERS_v22RH.md\,
        " docs/SHADERS_v22FX.md\,
        " docs/PCG_v22C.md\,
        " docs/PCG_v22D.md\,
        " docs/GAMEPLAY_v22.md\,
        " docs/AUDIO_v22.md\,
        " docs/TESTS_v22.md\,
        " docs/PRESETS_v22.md\,
        " docs/NAV_v22.md\,
        " docs/V22_PLAN.md\,
        " docs/V22E.md\,
        " docs/V22D.md\
    };
    for (const auto& doc : v22Docs) {
        Check(fs::exists(doc), (" doc exists: \ + doc).c_str());
    }
}

void TestCMakeListsConsistency() {
    fs::path cmakePath = " CMakeLists.txt\;
    Check(fs::exists(cmakePath), " CMakeLists.txt exists\);
    std::ifstream cmake(cmakePath);
    std::string content((std::istreambuf_iterator<char>(cmake)), std::istreambuf_iterator<char>());
    Check(content.find(" CXX_STANDARD 20\) != std::string::npos || content.find(\c++20\) != std::string::npos, \CMakeLists.txt sets C++20\);
    Check(content.find(" PCGv22\) != std::string::npos, \CMakeLists.txt has PCGv22\);
    Check(content.find(" PCGv22b\) != std::string::npos, \CMakeLists.txt has PCGv22b\);
    Check(content.find(" AudioV22\) != std::string::npos, \CMakeLists.txt has AudioV22\);
    Check(content.find(" GameplayV22\) != std::string::npos, \CMakeLists.txt has GameplayV22\);
    Check(content.find(" NavV22\) != std::string::npos, \CMakeLists.txt has NavV22\);
    Check(content.find(" v22_feature_tests\) != std::string::npos, \CMakeLists.txt has v22_feature_tests\);
    Check(content.find(" v22pcgd_tests\) != std::string::npos, \CMakeLists.txt has v22pcgd_tests\);
    Check(content.find(" v22c_audio_tests\) != std::string::npos, \CMakeLists.txt has v22c_audio_tests\);
    Check(content.find(" v22f_gameplay_tests\) != std::string::npos, \CMakeLists.txt has v22f_gameplay_tests\);
    Check(content.find(" Shaders\) != std::string::npos, \CMakeLists.txt copies shaders\);
}

void TestShaderFilesExist() {
    std::vector<std::string> shaders = {
        " src/Shaders/v22ui/OverlayV2.hlsl\,
        " src/Shaders/v22fx/ParticleV2.hlsl\,
        " src/Shaders/v22fx/ExplosionV2.hlsl\,
        " src/Shaders/v22fx/RainV2.hlsl\,
        " src/Shaders/v22fx/MuzzleFlashV2.hlsl\,
        " src/Shaders/v22rh/SkinV2.hlsl\,
        " src/Shaders/v22rh/HairV2.hlsl\,
        " src/Shaders/v22rh/EyeV2.hlsl\,
        " src/Shaders/v22rh/ClothV2.hlsl\,
        " src/Shaders/v22/BuildingV2.hlsl\,
        " src/Shaders/v22/WaterV2.hlsl\,
        " src/Shaders/v22/PostV2.hlsl\,
        " src/Shaders/v22/AtmosphereSkyV2.hlsl\,
        " src/Shaders/BuildingPBR.hlsl\,
        " src/Shaders/ProceduralWater.hlsl\,
        " src/Shaders/PostProcess.hlsl\,
        " src/Shaders/AtmosphereSky.hlsl\,
        " src/Shaders/ReHumanSkin.hlsl\,
        " src/Shaders/ReHumanEye.hlsl\,
        " src/Shaders/ReHumanHair.hlsl\,
        " src/Shaders/ReHumanCloth.hlsl\
    };
    for (const auto& shader : shaders) {
        Check(fs::exists(shader), (" shader exists: \ + shader).c_str());
    }
}

void TestTestFilesExist() {
    std::vector<std::string> tests = {
        " AI_tests.cpp\,
        " Atmosphere_tests.cpp\,
        " BuildingGenerator_tests.cpp\,
        " Camera_tests.cpp\,
        " CityRoadGridGenerator_tests.cpp\,
        " GameplayWeapons_tests.cpp\,
        " LPPE_tests.cpp\,
        " ModelHierarchy_tests.cpp\,
        " OpenWorldProject_tests.cpp\,
        " OpenWorldScene_tests.cpp\,
        " Player_tests.cpp\,
        " ProceduralFoliage_tests.cpp\,
        " Ragdoll_tests.cpp\,
        " ReHuman_tests.cpp\,
        " SceneSerializer_tests.cpp\,
        " Streaming_tests.cpp\,
        " TerrainPartition_tests.cpp\,
        " WaterSimulation_tests.cpp\,
        " v22_feature_tests.cpp\,
        " v22pcgd_tests.cpp\,
        " v22pcg_tests.cpp\,
        " v22c_audio_tests.cpp\,
        " v22f_gameplay_tests.cpp\
    };
    for (const auto& test : tests) {
        Check(fs::exists(test), (" test exists: \ + test).c_str());
    }
}

void TestDeterminismCompliance() {
    std::vector<std::pair<std::string, bool>> checks = {
        {" src/Core/Math/AGMath.h\, true},
        {" src/PCG/BuildingGenerator.cpp\, false},
    };
    for (const auto& pair : checks) {
        const auto& file = pair.first;
        const auto shouldHaveEngineRng = pair.second;
        if (!fs::exists(file)) continue;
        std::ifstream f(file);
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        bool hasEngineRng = content.find(" DeterministicRng\) != std::string::npos || content.find(\ag3d::DeterministicRng\) != std::string::npos;
        bool hasPrivateRng = content.find(" class Rng\) != std::string::npos || content.find(\struct Rng\) != std::string::npos;
        if (shouldHaveEngineRng) {
            Check(hasEngineRng, (file + " uses engine DeterministicRng\).c_str());
        }
        if (hasPrivateRng) {

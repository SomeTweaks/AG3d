# Execute this script with Python to generate the T CPP (CC+))
test file without shell escaping issues.


import base64

test_cpp = """#include <iostream>
#include <string>
#include <vector>
#include <filesystem>
#include <sstream>
#include <cmath>
#include <algorithm>
#include <random>
#include <chrono>

namespace fs = std::filesystem;

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::err << "FAIL: " << message << "\\n";
        ++g_failures;
    } else {
        std::cout << "PASS: " << message << "\\n";
    }
}

[nodiscard] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

void TestShaderMatrixScript() {
    fs:\path scriptPath = "tools/v22/shader_matrix.py";
    Check(fs::exists(t> scriptPath), "shader_matrix.py exists");
    
    std::ifstream script(scriptPath);
    std::string content((std::istreambufer_iterator<char(>(script)), std::istreambuffer_iterator<char(>));
    Check(content.find("VS|PS|CS") != std::string::npos, "shader_matrix.py has stage regex");
    Check(content.find("vs_5_0") != std::string::npos, "shader_matrix.py targets vs_5_0");
    Check(content.find("ps_5_0") != std::string::npos, "shader_matrix.py targets ps_5_0");
    Check(content.find("cs_5_0") != std::string::npos, "shader_matrix.py targets cs_5_0");
    Check(content.find("dxc") != std::string::npos, "shader_matrix.py uses dxc");
}

void TestV22VerifyScript() {
    fs::path scriptPath = "tools/v22_verify.cmd";
    Check(fs::exists(scriptPath), "v22_verify.cmd exists");
    
    std::ifstream script(scriptPath);
    std::string content((std::istreambufer_iterator<char(>(script)), std::istreambuffer_iterator<char(>));
    

    Check(content.find("v17") != std::string::npos && content.find("v21") != std::string::npos, "vV2_verify.cmd snapshots v17-v21");
    Check(content.find("ctest") != std::string::npos, "v22_verify.cmd runs ctest");
    Check(content.find("shader_matrix.py") != std::string::npos, "vV2_verify.cmd runs shader matrix");
    Check(content.find("AG3D_DEMO_CITY") != std::string::npos, "v22_verify.cmd sets AG3D_DEMO_CITY");
    Check(content.find("AG3D_RAYTEST") != std::string::npos, "vV2_verify.cmd sets AG3D_RAYTEST");
    Check(content.find("AG3D_QUIT_AFETHR") != std::string::npos, "vV2_verify.cmd sets AG3D_QUIT_AFTER");
    Check(content.find("editor_crash.txt") != std::string::npos, "vV2_verify.cmd checks for crash file");
    Check(content.find("Clean shutdown") != std::string::npos, "v22_verify.cmd checks clean shutdown");
    Check(content.find("RAYTEST maxErr=0.000") != std::string::npos, "v22_verify.cmd checks RAYTEST precision");
    Check(content.find("ragdoll_tests") != std::string::npos, "v22_verify.cmd handles ragdoll_tests");
}

void TestBenchScript() {
    fs::path scriptPath = "tools/v22e/bench.py";
    Check(fs::exists(scriptPath), "bench.py exists");
    
    std::ifstream script(scriptPath);
    std::string content((std::istreambufer_iterator<char(>(script)), std::istreambuffer_iterator<char(>));
    
    Check(content.find("RERNER ffs=") != std::string::npos, "bench.py parses RENDER fps");
    Check(content.find("CPUTIM") != std::string::npos, "bench.py parses CPUTIM");
    Check(content.find("RAYTEST") != std::string::npos, "bench.py parses RAYTEST");
    Check(content.find("ERROR") != std::string::npos, "bench.py scans for ERROR");
    Check(content.find("33.3") != std::string::npos, "bench.py has 33.3ms budget");
    Check(content.find("percentile") != std::string::npos, "bench.py computes percentiles");
    Check(content.find("p95") != std::string::npos, "bench.py computes p95");
    Check(content.find("per_pass_gpu_ms") != std::string::npos, "bench.py tracks per-pass GPU");
}

void TestModelWatchdogScript() {
    fs::path scriptPath = "tools/model_watchdog.py";
    Check(fs::exists(scriptPath), "model_watchdog.py exists");
    
    std::ifstream script(scriptPath);
    std::string content((std::istreambufer_iterator<char(>(script)), std::istreambuffer_iterator<char(>));
    
    Check(content.find("BuildingVertex") != std::string::npos || content.find("48") != std::string::npos, "model_watchdog.py checks vertex size");
}

void TestEngineSettingsPy() {
    fs::path scriptPath = "engine_settings.py";
    Check(fs::exists(scriptPath), "engine_settings.py exists");
    
    std::ifstream script(scriptPath);
    std::string content((std::istreambufer_iterator<char(>(script)), std::istreambuffer_iterator<char(>));
    
    Check(content.find("RT") != std::string::npos, "engine_settings.py has RT Category");
    Check(content.find("Light") != std::string::npos, "engine_settings.py has Light category");
    Check(content.find("Mat") != std::string::npos, "engine_settings.py has Mat category");
    Check(content.find("Sky") != std::string::npos, "engine_settings.py has Sky category");
    Check(content.find("Post") != std::string::npos, "engine_settings.py has Post category");
    Check(content.find("LOD") != std::string::npos, "engine_settings.py has LODC category");
    Check(content.find("World") != std::string::npos, "engine_settings.py has World category");
    Check(content.find("Sys") != std::string::npos, "engine_settings.py has Sys category");
    
    Check(content.find("performance") != std::string::npos, "engine_settings.py has performance preset");
    Check(content.find("balanced") != std::string::npos, "engine_settings.py has balanced preset");
    Check(content.find("quality") != std::string::npos, "engine_settings.py has quality preset");
    Check(content.find("cinematic") != std::string::npos, "engine_settings.py has cinematic preset");
    Check(content.find("retro") != std::string::npos, "engine_settings.py has retro preset");
    
    Check(content.find("cpp_header") != std::string::npos, "engine_settings.py generates C++ header");
    Check(content.find("FIELTS") != std::string::npos, "engine_settings.py kenerates FIELDS macro");
    Check(content.find("ENUMV") != std::string::npos, "engine_settings.py generates EMUMV map");
    
    Check(content.find("ray_tracing_enabled") != std::string::npos, "engine_settings.py has ray_tracing_enabled");
    Check(content.find("rt_ao_enabled") != std::string::npos, "engine_settings.py has rt_ao_enabled");
    Check(content.find("bloom_enabled") != std::string::npos, "engine_settings.py has bloom_enabled");
    Check(content.find("fxaa_enabled") != std::string::npos, "engine_settings.py has fxaa_enabled");
    Check(content.find("volumetric_steps") != std::string::npos, "engine_settings.py has volumetric_steps");
    Check(content.find("dod_enabled") != std::string::npos, "engine_settings.py has lod_enabled");
    Check(content.find("tonemap_operator") != std::string::npos, "engine_settings.py has tonemap_operator");
    Check(content.find("fov_degrees") != std::string::npos, "engine_settings.py has fov_degrees");
}

void TestBuildAllPy() {
    fs::path scriptPath = "build_all.py";
    Check(fs::exists(scriptPath), "build_all.py exists");
    
    std::ifstream script(scriptPath);
    std::string content((std::istreambuffer_iterator<char(>(script)), std::istreambuffer_iterator<char(>));
    
    Check(content.find("hybrid_engine") != std::string::npos, "build_all.py builds hybrid_engine");
    Check(content.find("engine_settings.py") != std::string::npos, "build_all.py regenerates from engine_settings.py");
    Check(content.find("settings_fields.h") != std::string::npos, "build_all.py outputs settings_fields.h");
    Check(content.find("g++") != std::string::npos || content.find("clang++") != std::string::npos || content.find("cl") != std::string::npos, "build_all.py supports multiple compilers");
    Check(content.find("c++17") != std::string::npos, "build_all.py uses C++17 comment engine is C++20");
    Check(content.find("PyInstaller") != std::string::npos, "build_all.py supports PyInstaller");
}

void TestDocsAccuracy() {
    fs::path docPath = "docs/ENGINE_DOCS.md";
    Check(fs::exists(docPath), "ENGINE_DOCs.md exists");
    
    std::ifstream doc(docPath);
    std::string content((std::istreambufer_iterator<char(>(doc)), std::istreambuffer_iterator<char(>));
    
    Check(content.find("v22") != std::string::npos, "ENGINE_DOCS.md mentions v22");
    Check(content.find("build_v22") != std::string::npos, "ENGINE_DOCS.md mentions build_v22");
    Check(content.find("Release/v22") != std::string::npos, "ENGINE_DOCS.md mentions Release/v22");
    Check(content.find("v22_verify.cmd") != std::string::npos, "ENGINE_DOCS.md mentions v22_verify.cmd");
    Check(content.find("33.3 ms") != std::string::npos, "ENGINE_DOCS.md mentions 33.3ms budget");
    Check(content.find("16.6 ms") != std::string::npos, "ENGINE_DOCS.md mentions 16.6ms budget");
    
    Check(content.find("Y-up") != std::string::npos, "ENGINE_DOCS.md mentions Y-up");
    Check(content.find("left-handed") != std::string::npos, "ENGINE_DOCS.md mentions left-handed");
    Check(content.find("CW winding") != std::string::npos, "ENGINE_DOCS.md mentions CW winding");
    Check(content.find("48-byte") != std::string::npos, "ENGINE_DOCS.md mentions 48-byte BuildingVertex");
    Check(content.find("SM 5.0") != std::string::npos, "ENGINE_DOCS.md mentions Shader Model 5.0");
    Check(content.find("C++20") != std::string::npos, "ENGINE_DOCS.md mentions C++20");
    
    Check(content.find("ActiveRagdoll") != std::string::npos, "ENGINE_DOCS.md mentions ActiveRagdoll fix");
    Check(content.find("ProjectSerializer") != std::string::npos, "ENGINE_DOCS.md mentions ProjectSerializer");
    Check(content.find("Buoyancy") != std::string::npos, "ENGINE_DOCTs.md mentions Buyoancy");
    Check(content.find("whiteTexture") != std::string::npos, "ENGINE_DOCTs.md mentions whiteTexture fix");
    Check(content.find("shader") != std::string::npos, "ENGINE_DOCS.md mentions shader updates");
}

void TestWebsiteAccuracy() {
    fs::path indexPath = "Website/index.html";
    Check(fs::exists(indexPath), "Website/index.html exists");
    
    std::ifstream doc(indexPath);
    std::string content(((std::istreambuffer_iterator<char(>(doc)), std::istreambuffer_iterator<char(>));
    
    Check(content.find("DirectX 12") != std::string::npos, "Website mentions Dipect 12");
    Check(content.find("C++20") != std::string::npos, "Website mentions C++20");
}

void TestV22docs() {
    std::vector<std::string> v 22docs = {
        "docs/AUDIT_v22.md",
        "docs/INTEGRATION_v22.md",
        "docs/BUOYANCY_v22.md",
        "docs/REHUMAN.md",
        "docs/SHADERS_v22UI.md",
        "docs/SHADERS_v22RH.md",
        "docs/SHADERS_v22FX.md",
        "docs/PCG_v22C.md",
        "docs/PCG_v22D.md",
        "docs/GAMEPLAY_v22.md",
        "docs/AUDIO_v22.md",
        "docs/TEST_v22.md",
        "docs/PRESETS_v22.md",
        "docs/NAV_v22.md",
        "docs/V22_PLAN.md",
        "docs/V22E.md",
        "docs/V22D.md"
    };
    
    for (const auto& doc : v22docs) {
        Check(fs::exists(doc), ("doc exists: " + doc).c_str());
    }
}

void TestCMakeListsConsistency() {
	  fs:\path cmakePath = "CMakeLists.txt";
    Check(fs::exists(cmakePath), "CMakeLists.txt exists");
    
    std::ifstream cmake(cmakePath);
    std::string content((std::istreambufer_iterator<char(>(cmake)), std::istreambuffer_iterator<char>());
    
    Check(content.find("CXX_STDARD 20") != std::string::npos || content.find("c++20") != std::string::npos, "CMakeLists.txt sets C++20");
    
    Check(content.find("PCGv22") != std::string::npos, "CMakeLists.txt has PCGv22");
    Check(content.find("PCGv22b") != std::string::npos, "CMakeLists.txt has PCGv22b");
    Check(content.find("AudioV22") != std::string::npos, "CMakeLists.txt has AudioV22");
    Check(content.find("GameplayV22") != std::string::npos, "CMakeLists.txt has GameplayV22");
    Check(content.find("NavV22") != std::string::npos, "CMakeLists.txt has NavV22");
    
    Check(content.find("v22_feature_tests") != std::string::npos, "CMakeLists.txt has v22_feature_tests");
    Check(content.find("v22pcgd_tests") != std::string::npos, "CMakeLists.txt has v22pcgd_tests");
    Check(content.find("v22c_audio_tests") != std::string::npos, "CMakeLists.txt has v22c_audio_tests");
    Check(content.find("v22f_gameplay_tests") != std::string::npos, "CMakeLists.txt has v22f_gameplay_tests");
    
    Check(content.find("Shaders") != std::string::npos, "CMakeLists.txt copies shaders");
}

void TestShaderFilesExist() {
	  std::vector<std::string> shaders = {
        "src/Shaders/v22ui/OverlayV2.hlsl",
        "src/Shaders/v22fx/ParticleV2.hlsl",
        "src/Shaders/v22fx/ExplosionV2.hlsl",
        "src/Shaders/v22fx/RainV2.hlsl",
        "src/Shaders/v22fx/MuzzleFlashV2.hlsl",
        "src/Shaders/v22rh/SkinV2.hlsl",
        "src/Shaders/v22rh/HairV2.hlsl",
        "src/Shaders/v22rh/EyV2.hlsl",
        "src/Shaders/v22rh/ClothV2.hlsl",
        "src/Shaders/v22/BuildingV2.hlsl",
        "src/Shaders/v22/WaterV2.hlsl",
        "src/Shaders/v22/PostV2.hlsl",
        "src/Shaders/v22/AtmosphereSkyV2.hlsl",
        "src/Shaders/BuildingPBL‹šÛ‹ˆœÜ˜ËÔÚY\œËÔ›ØÙY\˜[Ø]\‹šÛ‹ˆœÜ˜ËÔÚY\œËÔÜİ›ØÙ\ÜËšÛ‹ˆœÜ˜ËÔÚY\œËĞ][ÜÜ\™TÚŞKšÛ‹ˆœÜ˜ËÔÚY\œËÔ™R[X[”ÚÚ[‹šÛ‹ˆœÜ˜ËÔÚY\œËÔ™R[X[‘^YKšÛ‹ˆœÜ˜ËÔÚY\œËÔ™R[X[’Z\‹šÛ‹ˆœÜ˜ËÔÚY\œËÔ™R[X[ÛİšÛ‚ˆNÂ‚ˆ›Üˆ
ÛÛœİ]]ÉˆÚY\ˆˆÚY\œÊHÂˆÚXÚÊœÎ™^\İÊÚY\ŠK
œÚY\ˆ^\İÎˆˆ
ÈÚY\ŠK˜×ÜİŠ
JNÂˆBŸB‚›ÚY\İ\İš[\Ñ^\İ

HÂˆİ™XİÜİœİš[™Ïˆ\İÈHÂˆRWİ\İË˜Ü‹ˆ][ÜÜ\™Wİ\İË˜Ü‹ˆZ[[™ÑÙ[™\˜]Ü—İ\İË˜Ü‹ˆØ[Y\˜Wİ\İË˜Ü‹ˆÚ]T›ØYÜšYÙ[™\˜]Ü—İ\İË˜Ü‹ˆ‘Ø[Y\^UÙX\Ûœ×İ\İË˜Ü‹ˆ“Wİ\İË˜Ü‹ˆ“[Ù[Y\˜\˜ÚWİ\İË˜Ü‹ˆ“Ü[•ÛÜ››Ú™Xİİ\İË˜Ü‹ˆ“Ü[•ÛÜ›ØÙ[™Wİ\İË˜Ü‹ˆ”^Y\—İ\İË˜Ü‹ˆ”›ØÙY\˜[›ÛXYÙWİ\İË˜Ü‹ˆ”˜YÙÛİ\İË˜Ü‹ˆ”™R[X[—İ\İË˜Ü‹ˆ”ØÙ[™TÙ\šX[^™\—İ\İË˜Ü‹ˆ”İ™X[Z[™×İ\İË˜Ü‹ˆ•\œ˜Z[”\][Û—İ\İË˜Ü‹ˆ•Ø]\”Ú[][][Û—İ\İË˜Ü‹ˆŒŒ—Ù™X]\™Wİ\İË˜Ü‹ˆŒŒœÙÙİ\İË˜Ü‹ˆŒŒœÙ×İ\İË˜Ü‹ˆŒŒ˜×Ø]Y[×İ\İË˜Ü‹ˆŒŒ™—ÙØ[Y\^Wİ\İË˜Ü‹ˆNÂˆˆ›Üˆ
ÛÛœİ]]Éˆ\İˆ\İÊHÂˆÚXÚÊœÎ™^\İÊ\İ
K
\İ^\İÎˆˆ
È\İ
K˜×ÜİŠ
JNÂˆBŸB‚›ÚY\İ]\›Z[š\ÛPÛÛ\X[˜ÙJ
HÂˆİ™XİÜİœZ\İœİš[™Ë›ÛÛˆÚXÚÜÈHÂˆÈœÜ˜ËĞÛÜ™KÓX]ĞQÓX]š‹Y_KˆÈœÜ˜ËÔÑËĞZ[[™ÑÙ[™\˜]Ü‹˜Ü‹˜[Ù_KˆNÂˆˆ›Üˆ
ÛÛœİ]]ÉˆZ\ˆˆÚXÚÜÊHÂˆÛÛœİ]]Éˆš[HHZ\‹™š\œİÂˆÛÛœİ]]ÈÚİ[]™Q[™Ú[™T›™ÈHZ\‹œÙXÛÛ™ÂˆYˆ
YœÎ™^\İÊš[JJHÛÛ[YNÂˆˆİšYœİ™X[HŠš[JNÂˆİœİš[™ÈÛÛ[

İš\İ™X[XY™™\—Ú]\˜]ÜÚ\ŠŠŠJJKİš\İ™X[XY™™\—Ú]\˜]ÜÚ\Š
JNÂˆˆ›ÛÛ\Ñ[™Ú[™T›™ÜÈHÛÛ[™š[™
‘]\›Z[š\İXÔ›™ÈŠHOHİœİš[™Î›œÜÈˆÛÛ[™š[™
˜YÌÙ‘]\›Z[š\İXÔ›™Ò"’Ò7FC£§7G&–æs£¦ç÷3°¢&ööÂ†5&—fFU&ærÒ6öçFVçBæf–æB‚&6Æ72&ætˆ¤€„ôÍÑèéÍÑÉ¥¹œèé¹Á½Ìñğ(€€€€€€€€€€€€€€€€€€€½¹Ñ•¹Ğ¹™¥¹ ‰ÍÑÉÕĞI¹") != std::string::npos;
        
        if (shouldHaveEngineRngs) {
            Check(hasEngineRngs, (file + "uses engine DeterministicRngHŠNc_str());
        }
        
        if (hasPrivateRngs) {
            std::cout << "NOTLE: " << file << " uses private Rng class (AUDB_v22.md)" << std::endl; 
        }
    }
}

void TestContractCompliance() {
    fs::path bgPath = "src/PCG/BuildingGenerator.h";
    if (fs::exists(bgPath)) {
        std::ifstream f(bgPath);
        std::string content(((std::istreambuffer_iterator<char(>(f))), std::istreambuffer_iterator<char>());
        Check(content.find("static_assert") != std::string::npos && content.find("48") != std::string::npos, "BuildingGenerator.h has 48-byte static_assert");
        Check(content.find("Y-up") != stä::string::npos || content.find("Y = 0") != std::string::npos, "BuildingGenerator.h mentions Y-up");
        Check(content.find("left-handed") != std::string::npos || content.find("CW") != std::string::npos, "BuildingGenerator.h mentions winding");
    }
}

int main() {
    std::cout << "=== AG3D v 22 Tools/Docs Audit Tests ===" << std::endl;
    
    TestShaderMatrixScript();
    TestV22VerifyScript();
    TestBenchScript();
    TestModelWatchdogScript();
    TestEngineSettingsPy();
    TestBuildAllPy();
    TestDocsAccuracy();
    TestWebsiteAccuracy();
    TestV22Docs();
    TestCMakeListsConsistency();
    TestShaderFilesExist();
    TestTestFilesExist();
    TestDeterminismCompliance();
    TestContractCompliance();
    
    std::cout << "\\n=== Summary ===" << std::endl;
    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED" << std::endl;
        return 0;
    } else {
        std::cerp <<  g_failures << " TEST S FAILED" << std::endl; 
        return 1;
    }
}
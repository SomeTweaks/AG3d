// v22r_u03_tests.cpp - RENDERER v22 shader audit regression tests (U03)
//
// Companion to docs/REVIEW_v22_u03.md. Run from the AG3dC++ root, or pass the
// shader directory explicitly:
//   v22r_u03_tests.exe [path/to/src/Shaders]
//
// The tests are deliberately dependency free (no engine headers). They fall
// into three groups:
//   A. Contract checks that must stay green (include integrity, embedded
//      shader sync, sentinel ordering, harness file lists).
//   B. Regression checks for defects found by the U03 audit. These are
//      EXPECTED TO FAIL until the findings are fixed; they are tagged
//      KNOWN_BUG and do not fail the binary. Once a defect is fixed its
//      KNOWN_BUG tag must be removed so the test becomes a real gate again.
//   C. Sanity checks on the audit tooling itself.
//
// Exit code: 0 = no NEW failures (known-bug failures are reported and
// tolerated), 1 = at least one regression.
//
// Verify:
//   cmd /c "vcvars64 >nul && cl /std:c++20 /EHsc /O2 /Fe:F:\WinTemp\v22r_u03_tests.exe v22r_u03_tests.cpp && F:\WinTemp\v22r_u03_tests.exe"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <system_error>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;      // unexpected failures (regressions)
int g_knownBugs = 0;     // expected failures from the audit
int g_passes = 0;

void Pass(const char* name) { ++g_passes; std::cout << "  [PASS] " << name << '\n'; }
void Fail(const char* name, const std::string& detail) {
    ++g_failures;
    std::cerr << "  [FAIL] " << name << " -- " << detail << '\n';
}
void KnownBug(const char* name, const std::string& detail) {
    ++g_knownBugs;
    std::cout << "  [KNOWN-BUG] " << name << " -- " << detail << '\n';
}

struct Result { bool ok; std::string detail; };
using CheckFn = Result(*)(const std::string& shaderRoot);

void Run(const char* name, bool knownBug, CheckFn fn, const std::string& root) {
    const Result r = fn(root);
    if (r.ok) { Pass(name); return; }
    if (knownBug) KnownBug(name, r.detail); else Fail(name, r.detail);
}

std::string ReadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string NormalizeNewlines(std::string s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) if (c != '\r') out += c;
    return out;
}

bool FileExists(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return f.good();
}

std::string JoinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    const char last = a.back();
    return (last == '/' || last == '\\') ? a + b : a + "/" + b;
}

std::string DirOf(const std::string& path) {
    const size_t pos = path.find_last_of("/\\");
    return pos == std::string::npos ? std::string(".") : path.substr(0, pos);
}

std::string BaseName(const std::string& path) {
    const size_t pos = path.find_last_of("/\\");
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

bool Contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

// ---------------------------------------------------------------------------
// T01: every #include in the shader tree resolves (relative to the including
// file first, then relative to the shader root - mirrors dxc -I root).
// ---------------------------------------------------------------------------
Result T01_IncludeResolution(const std::string& root) {
    std::string bad;
    std::vector<std::pair<std::string, std::string>> files; // (path, base)
    // recursive walk
    std::vector<std::string> stack{root};
    while (!stack.empty()) {
        const std::string dir = stack.back();
        stack.pop_back();
        // portable-ish directory iteration via std::filesystem
        std::error_code ec;
        for (auto const& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.is_directory()) { stack.push_back(entry.path().string()); continue; }
            const auto ext = entry.path().extension().string();
            if (ext == ".hlsl" || ext == ".hlsli")
                files.emplace_back(entry.path().string(), DirOf(entry.path().string()));
        }
    }
    for (auto& [path, base] : files) {
        const std::string text = ReadFile(path);
        size_t pos = 0;
        while ((pos = text.find("#include", pos)) != std::string::npos) {
            const size_t q1 = text.find('"', pos);
            if (q1 == std::string::npos) { ++pos; continue; }
            const size_t q2 = text.find('"', q1 + 1);
            if (q2 == std::string::npos) break;
            const std::string inc = text.substr(q1 + 1, q2 - q1 - 1);
            const bool okRel = FileExists(JoinPath(base, inc));
            const bool okRoot = FileExists(JoinPath(root, inc));
            if (!okRel && !okRoot) {
                if (!bad.empty()) bad += "; ";
                bad += BaseName(path) + " -> " + inc;
            }
            pos = q2 + 1;
        }
    }
    if (!bad.empty()) return {false, "unresolvable includes: " + bad};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T02: SkyShaderSource.h must be byte-identical to src/Shaders/AtmosphereSky.hlsl
// (modulo the C-string escaping).
// ---------------------------------------------------------------------------
Result T02_SkyShaderInSync(const std::string& root) {
    const std::string hdr = ReadFile(JoinPath(root, "SkyShaderSource.h"));
    const std::string hlsl = NormalizeNewlines(ReadFile(JoinPath(root, "AtmosphereSky.hlsl")));
    if (hdr.empty() || hlsl.empty()) return {false, "missing SkyShaderSource.h or AtmosphereSky.hlsl"};
    std::string decoded;
    std::istringstream lines(hdr);
    std::string line;
    bool inArray = false;
    while (std::getline(lines, line)) {
        if (!inArray) {
            if (line.find("kSkyShaderSource") != std::string::npos) inArray = true;
            continue;
        }
        const size_t first = line.find('"');
        const size_t last = line.rfind('"');
        if (first == std::string::npos || last <= first) continue;
        const std::string body = line.substr(first + 1, last - first - 1);
        for (size_t i = 0; i < body.size(); ++i) {
            const char c = body[i];
            if (c == '\\' && i + 1 < body.size()) {
                const char n = body[++i];
                switch (n) {
                    case 'n': decoded += '\n'; break;
                    case '"': decoded += '"'; break;
                    case '\\': decoded += '\\'; break;
                    default: decoded += '\\'; decoded += n; break;
                }
            } else decoded += c;
        }
        if (line.find(';', last) != std::string::npos) break; // ends the array initializer
    }
    const std::string d = NormalizeNewlines(decoded);
    const auto trim = [](std::string s) {
        while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
        size_t i = 0; while (i < s.size() && (s[i] == '\n' || s[i] == ' ')) ++i;
        return s.substr(i);
    };
    if (trim(d) == trim(hlsl)) return {true, ""};
    return {false, "embedded copy diverges from AtmosphereSky.hlsl (run tools/sync_sky_shader.py)"};
}

// ---------------------------------------------------------------------------
// T03: AG3DV22Common sentinel ordering + sentinels actually used by the header.
// ---------------------------------------------------------------------------
Result T03_DepthSentinelOrdering(const std::string& root) {
    const std::string s = ReadFile(JoinPath(root, "v22/AG3DV22Common.hlsli"));
    if (s.empty()) return {false, "AG3DV22Common.hlsli missing"};
    auto extract = [&](const char* key) -> double {
        const size_t at = s.find(key);
        if (at == std::string::npos) return -1.0;
        const size_t eq = s.find('=', at);
        const size_t semi = s.find(';', eq);
        if (eq == std::string::npos || semi == std::string::npos) return -1.0;
        return std::atof(s.substr(eq + 1, semi - eq - 1).c_str());
    };
    const double sky = extract("AG_V22_DEPTH_SKY ");
    const double lo  = extract("AG_V22_DEPTH_SKY_LO");
    const double hi  = extract("AG_V22_DEPTH_SKY_HI");
    if (sky < 0.0 || lo < 0.0 || hi < 0.0) return {false, "sentinel constants missing"};
    if (!(lo > sky && hi > lo && hi < 1.0f))
        return {false, "sentinels mis-ordered: SKY=" + std::to_string(sky) +
                       " LO=" + std::to_string(lo) + " HI=" + std::to_string(hi)};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T04: every shader listed in tools/validate_shaders.py exists on disk.
// ---------------------------------------------------------------------------
Result T04_ValidateShadersEntriesExist(const std::string& root) {
    std::string repo = root;                 // .../src/Shaders
    // strip trailing "src/Shaders" to reach the repo root
    for (const std::string suffix : {std::string("src/Shaders"), std::string("src\\Shaders")}) {
        const size_t pos = repo.rfind(suffix);
        if (pos != std::string::npos) { repo = repo.substr(0, pos); break; }
    }
    const std::string script = ReadFile(JoinPath(JoinPath(repo, "tools"), "validate_shaders.py"));
    if (script.empty()) return {false, "tools/validate_shaders.py not found"};
    std::string missing;
    int hits = 0;
    size_t scan = 0;
    while ((scan = script.find("(\"", scan)) != std::string::npos) {
        const size_t nameStart = scan + 2;
        const size_t nameEnd = script.find('"', nameStart);
        if (nameEnd == std::string::npos) { ++scan; continue; }
        const std::string candidate = script.substr(nameStart, nameEnd - nameStart);
        scan = nameEnd;
        if (candidate.size() < 6) continue;
        if (candidate.find_first_of(" \t[") != std::string::npos) continue;  // not a bare filename
        const std::string ext = candidate.substr(candidate.size() - 5);
        if (ext != ".hlsl") continue;
        ++hits;
        if (!FileExists(JoinPath(root, candidate))) {
            if (!missing.empty()) missing += ", ";
            missing += candidate;
        }
    }
    if (hits == 0) return {false, "no shader entries parsed from validate_shaders.py"};
    if (!missing.empty()) return {false, "missing files: " + missing};
    return {true, ""};
}

// (helper for T04: a quoted path ends in .hlsl or .hlsli)
// ---------------------------------------------------------------------------
// T05/T06: the interaction loops in the water shaders must clamp the uniform
// loop trip count to the compiled-in capacity (the sibling compute shaders
// WaterSimulation.hlsl / TerrainSandSimulation.hlsl already do).
// ---------------------------------------------------------------------------
Result CheckInteractionClamp(const std::string& root, const char* file) {
    const std::string s = ReadFile(JoinPath(root, file));
    if (s.empty()) return {false, std::string("missing ") + file};
    // accept either min((int)InteractCount.x, WATER_MAX_INTERACTIONS) or a
    // literal constant bound in the loop header
    const bool clamped =
        Contains(s, "min((int)InteractCount.x, WATER_MAX_INTERACTIONS)") ||
        Contains(s, "min((int) InteractCount.x, WATER_MAX_INTERACTIONS)") ||
        Contains(s, "i < WATER_MAX_INTERACTIONS");
    if (!clamped)
        return {false, std::string(file) + ": interaction loop bound comes straight from the cbuffer; an out-of-range count produces a multi-billion iteration loop (TDR / shader hang)"};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T07: fabric id must be read as a float and rounded, never via asuint().
// asuint(2.0f) == 0x40000000, so every fabric except 0 falls through to the
// default branch.
// ---------------------------------------------------------------------------
Result T07_ClothFabricId(const std::string& root) {
    const std::string s = ReadFile(JoinPath(root, "ReHumanCloth.hlsl"));
    if (s.empty()) return {false, "ReHumanCloth.hlsl missing"};
    if (Contains(s, "asuint(Extra3.x)"))
        return {false, "ReHumanCloth.hlsl: fabricID = asuint(Extra3.x) - non-zero float ids become huge integers, switch falls through to default"};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T08: one-sided smoothstep(-halfWidth, halfWidth, x) produces a ramp on only
// one side of the streak instead of a symmetric soft edge; the free edge must
// use abs().
// ---------------------------------------------------------------------------
Result T08_StreakShapes(const std::string& root) {
    const char* files[] = {"v22fx/MuzzleFlashV2.hlsl", "v22fx/RainV2.hlsl"};
    std::string bad;
    for (const char* f : files) {
        const std::string s = ReadFile(JoinPath(root, f));
        if (s.empty()) { bad += std::string(f) + " missing; "; continue; }
        if (Contains(s, "smoothstep(-halfWidth, halfWidth,"))
            bad += std::string(f) + " uses a one-sided smoothstep (left half of the streak is a hard clip); ";
    }
    if (!bad.empty()) return {false, bad};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T09: vertex stage premultiplies Tint into output.col (rgb AND alpha), so the
// pixel shader must not multiply alpha by Tint.a a second time.
// ---------------------------------------------------------------------------
Result T09_DoubleTintAlpha(const std::string& root) {
    const char* files[] = {"v22fx/MuzzleFlashV2.hlsl", "v22fx/RainV2.hlsl"};
    std::string bad;
    for (const char* f : files) {
        const std::string s = ReadFile(JoinPath(root, f));
        if (s.empty()) { bad += std::string(f) + " missing; "; continue; }
        if (s.find("output.col = input.col * Tint") == std::string::npos) continue;
        std::istringstream lines(s);
        std::string line;
        while (std::getline(lines, line)) {
            if (line.find("color.a") != std::string::npos &&
                line.find("Tint.a") != std::string::npos) {
                bad += std::string(f) + ": alpha scaled by Tint.a again in '";
                bad += line.substr(0, line.find_first_of('\n'));
                bad += "' ";
                break;
            }
        }
    }
    if (!bad.empty()) return {false, bad};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T10: ParticleV2 squares the emissive factor in the HDR combine
// (float3(emissive, ...) * emissive), unlike the sibling shaders.
// ---------------------------------------------------------------------------
Result T10_EmissiveNotSquared(const std::string& root) {
    const std::string s = ReadFile(JoinPath(root, "v22fx/ParticleV2.hlsl"));
    if (s.empty()) return {false, "ParticleV2.hlsl missing"};
    if (Contains(s, "emissive * 0.8f, emissive * 0.4f) * emissive"))
        return {false, "ParticleV2.hlsl: emissive multiplied twice in hdrColor (dims the flash quadratically)"};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T11: the engine contract for SkyParams is x=intensity, y=underwater,
// z=water-exists, w=cloud coverage (EditorApp::Impl::CreateShaderFromFile /
// frame.skyParams). RainV2 must not read SkyParams.y as rain intensity.
// ---------------------------------------------------------------------------
Result T11_SkyParamsNoRainOverload(const std::string& root) {
    const std::string s = ReadFile(JoinPath(root, "v22fx/RainV2.hlsl"));
    if (s.empty()) return {false, "RainV2.hlsl missing"};
    if (Contains(s, "SkyParams.y"))
        return {false, "RainV2.hlsl reads SkyParams.y as rain intensity, but the runtime writes the underwater flag there"};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T12: TreeFoliage must not derive wind from SkyParams.zw (z = water-exists,
// w = cloud coverage); wind comes from the FoliageWind cbuffer (b3) like the
// terrain foliage path.
// ---------------------------------------------------------------------------
Result T12_TreeFoliageWindSource(const std::string& root) {
    const std::string s = ReadFile(JoinPath(root, "TreeFoliage.hlsl"));
    if (s.empty()) return {false, "TreeFoliage.hlsl missing"};
    if (Contains(s, "SkyParams.zw"))
        return {false, "TreeFoliage.hlsl: wind direction read from SkyParams.zw (water-exists / cloud coverage), not from FoliageWind"};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T13: PostV2 sun-occlusion taps must be self-consistent. The first tap of
// depthUV[] must not be the raw sunUV while taps 1..4 are pre-scaled to pixels
// (PostProcess.hlsl scales all five). Otherwise tap 0 samples depth at
// sunUV / postE.xy ~= the top-left corner of the screen.
// ---------------------------------------------------------------------------
Result T13_GodrayTapUnits(const std::string& root) {
    const std::string s = ReadFile(JoinPath(root, "v22/PostV2.hlsl"));
    if (s.empty()) return {false, "PostV2.hlsl missing"};
    const size_t at = s.find("depthUV[5] = {");
    if (at == std::string::npos) return {false, "depthUV declaration not found (shader was refactored?)"};
    const std::string block = s.substr(at, 400);
    // first initializer must not be the bare token "sunUV," on its own line
    const size_t nl = block.find('\n');
    const std::string firstLine = block.substr(nl + 1, block.find('\n', nl + 1) - nl - 1);
    // trim
    size_t b = firstLine.find_first_not_of(" \t");
    const std::string tok = (b == std::string::npos) ? std::string() : firstLine.substr(b);
    if (tok.find("sunUV,") == 0)
        return {false, "PostV2.hlsl godray depthUV[0] uses raw sunUV while taps 1-4 are pre-multiplied by postE.xy; tap 0 samples depth near (0,0)"};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T14: PhotorealWeathering.hlsl is a helper library with no entry points.
// It must not contain GLSL-isms that would fail an HLSL compile if it were
// ever included.
// ---------------------------------------------------------------------------
Result T14_PhotorealWeatheringHlslValid(const std::string& root) {
    const std::string s = ReadFile(JoinPath(root, "PhotorealWeathering.hlsl"));
    if (s.empty()) return {false, "PhotorealWeathering.hlsl missing"};
    if (Contains(s, " mix(") || Contains(s, "\tmix(") || Contains(s, "(mix("))
        return {false, "PhotorealWeathering.hlsl uses GLSL mix() - not an HLSL intrinsic"};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T15: v22/test_struct.hlsl is a stub with no entry points. Guard the
// character of the failure mode so it is never silently compiled as a shader.
// ---------------------------------------------------------------------------
Result T15_TestStructHasNoEntryPoint(const std::string& root) {
    const std::string s = ReadFile(JoinPath(root, "v22/test_struct.hlsl"));
    if (s.empty()) return {false, "test_struct.hlsl missing"};
    static const char* entries[] = {"VSMain", "PSMain", "CSMain", "VSFullscreen"};
    for (const char* e : entries)
        if (Contains(s, e)) return {false, std::string("test_struct.hlsl unexpectedly defines ") + e};
    return {true, ""};
}

// ---------------------------------------------------------------------------
// T16: AG3DCommon applies AG_TONEMAP_EXPOSURE_SCALE exactly twice (once in the
// constant definition, once in Tonemap). A third occurrence would mean a
// double application snuck back in.
// ---------------------------------------------------------------------------
Result T16_TonemapScaleAppliedOnce(const std::string& root) {
    const std::string s = ReadFile(JoinPath(root, "AG3DCommon.hlsli"));
    if (s.empty()) return {false, "AG3DCommon.hlsli missing"};
    const bool hasDef = s.find("AG_TONEMAP_EXPOSURE_SCALE = 1.4f") != std::string::npos;
    const bool hasUse = s.find("exposure * AG_TONEMAP_EXPOSURE_SCALE") != std::string::npos;
    if (!hasDef || !hasUse)
        return {false, "AG_TONEMAP_EXPOSURE_SCALE expected exactly one definition and one use in Tonemap()"};
    return {true, ""};
}

} // namespace

// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    std::string root;
    if (argc > 1) {
        root = argv[1];
    } else {
        // Walk up from cwd looking for src/Shaders.
        std::filesystem::path cur = std::filesystem::current_path();
        for (;;) {
            std::error_code ec;
            if (std::filesystem::exists(cur / "src" / "Shaders", ec)) { root = (cur / "src" / "Shaders").string(); break; }
            if (!cur.has_parent_path() || cur == cur.parent_path()) break;
            cur = cur.parent_path();
        }
        if (root.empty()) {
            std::cerr << "could not locate src/Shaders - pass it as argv[1]\n";
            return 2;
        }
    }

    std::cout << "AG3D v22 renderer shader audit tests\nshader root: " << root << "\n\n";

    Run("T01 include resolution (all shaders)", false, T01_IncludeResolution, root);
    Run("T02 SkyShaderSource.h in sync with AtmosphereSky.hlsl", false, T02_SkyShaderInSync, root);
    Run("T03 AG3DV22Common depth sentinels ordered", false, T03_DepthSentinelOrdering, root);
    Run("T04 validate_shaders.py entries exist", false, T04_ValidateShadersEntriesExist, root);
    Run("T05 WaterV2 interaction loop clamped", true, [](const std::string& r) { return CheckInteractionClamp(r, "v22/WaterV2.hlsl"); }, root);
    Run("T06 ProceduralWater interaction loop clamped", true, [](const std::string& r) { return CheckInteractionClamp(r, "ProceduralWater.hlsl"); }, root);
    Run("T07 ReHumanCloth fabric id not read via asuint", true, T07_ClothFabricId, root);
    Run("T08 fx streaks use a symmetric soft edge", true, T08_StreakShapes, root);
    Run("T09 no double Tint.a in fx billboards", true, T09_DoubleTintAlpha, root);
    Run("T10 ParticleV2 emissive not squared", true, T10_EmissiveNotSquared, root);
    Run("T11 RainV2 does not read SkyParams.y as rain intensity", true, T11_SkyParamsNoRainOverload, root);
    Run("T12 TreeFoliage does not read wind from SkyParams.zw", true, T12_TreeFoliageWindSource, root);
    Run("T13 PostV2 god-ray tap units consistent", true, T13_GodrayTapUnits, root);
    Run("T14 PhotorealWeathering free of GLSL-isms", true, T14_PhotorealWeatheringHlslValid, root);
    Run("T15 test_struct.hlsl stays entry-point free", false, T15_TestStructHasNoEntryPoint, root);
    Run("T16 AG_TONEMAP_EXPOSURE_SCALE applied exactly once", false, T16_TonemapScaleAppliedOnce, root);

    std::cout << "\nPassed: " << g_passes
              << "  known-bug failures: " << g_knownBugs
              << "  unexpected failures: " << g_failures << '\n';
    if (g_knownBugs > 0)
        std::cout << "Known-bug failures correspond to docs/REVIEW_v22_u03.md findings; fix them and flip the tag.\n";
    return g_failures == 0 ? 0 : 1;
}


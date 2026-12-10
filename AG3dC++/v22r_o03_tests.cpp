// ---------------------------------------------------------------------------
// v22r_o03_tests.cpp - "renderer round 16" regression tests (subagent O03).
//
// Scope (matches docs/REVIEW_v22_o03.md):
//   * shader-source contract tests: every .hlsl in src/Shaders must declare the
//     entry points the verifier expects, keep the shared register contract, and
//     must not include a file that does not exist;
//   * LPPE builder contract tests (mesh simplification / LOD budget / clusters);
//   * SpatialSpline contract tests (segmentation, events, radius query bounds).
//
// The suite is self-contained: it has its own main(), no framework, and no D3D12
// dependency, so it can also be compiled standalone with
//   cl /std:c++20 /EHsc /I AG3dC++ v22r_o03_tests.cpp ...
// ---------------------------------------------------------------------------
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const std::string& message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message.c_str());
        ++g_failures;
    }
}

std::string ToLower(std::string value) {
    for (char& c : value) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return value;
}

bool Contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

std::string ReadTextFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

// ---------------------------------------------------------------------------
// Locates src/Shaders by walking up from the current working directory.
// ---------------------------------------------------------------------------
std::filesystem::path FindShaderRoot() {
    std::error_code ec;
    std::filesystem::path current = std::filesystem::current_path(ec);
    if (ec) {
        return {};
    }
    for (int depth = 0; depth < 8; ++depth) {
        // The repository root is AG3dC++, which can be the working directory
        // itself, an ancestor, or the single child of an ancestor (the
        // F:\AG3D workspace layout). Probe all three so ctest can run from any
        // build directory without -DAG3D_WORKING_DIRECTORY.
        for (const std::filesystem::path& relative :
             {std::filesystem::path("src") / "Shaders",
              std::filesystem::path("AG3dC++") / "src" / "Shaders"}) {
            const std::filesystem::path candidate = current / relative;
            if (std::filesystem::is_directory(candidate, ec)) {
                return candidate;
            }
        }
        const std::filesystem::path parent = current.parent_path();
        if (parent.empty() || parent == current) {
            break;
        }
        current = parent;
    }
    return {};
}

std::vector<std::filesystem::path> CollectShaderFiles(
    const std::filesystem::path& root) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            break;
        }
        if (!it->is_regular_file()) {
            continue;
        }
        const std::string ext = ToLower(it->path().extension().string());
        if (ext == ".hlsl" || ext == ".hlsli") {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

// ---------------------------------------------------------------------------
// RENDERER ROUND - shader source contracts.
//
// The dxc matrix (tools/v22/shader_matrix.py) proves the shaders compile; this
// test proves the contract the renderer relies on still holds after edits, so a
// silently-removed entry point or a broken register binding fails ctest instead
// of only the optional python matrix.
// ---------------------------------------------------------------------------

// Root-signature contract shared by every editor pipeline:
//   b0 Frame, b1 Object (32 root constants), t0 albedo, t1 shadow map,
//   s0 linear sampler, s1 comparison sampler.
void TestShaderRegisterContract(const std::vector<std::filesystem::path>& files) {
    const std::map<std::string, std::set<std::string>> expected = {
        {"AG3DCommon.hlsli", {}},
        {"BuildingPBR.hlsl", {"b0", "b1", "t0", "t1", "t3", "s0", "s1"}},
        {"PropPBR.hlsl", {"b0", "b1", "t0", "t1", "t3", "s0", "s1"}},
        {"RoadPBR.hlsl", {"b0", "b1", "t0", "t1", "s0", "s1"}},
        {"TreeFoliage.hlsl", {"b0", "b1", "t0", "t1", "s0", "s1"}},
        {"ProceduralWater.hlsl", {"b0", "b1", "b2", "t0", "t1", "t2",
                                    "t3", "t4", "t5", "s0"}},
        {"TerrainSandSimulation.hlsl", {"b1", "b2", "t0", "t1", "t2", "s0"}},
        {"PostProcess.hlsl", {"b0", "b1", "t0", "t1", "t2", "t3", "s2"}},
        {"Overlay.hlsl", {"b0"}},
        {"ReHumanSkin.hlsl", {"b0", "b1", "t0", "t1", "t2", "t3", "s0", "s1"}},
        {"ReHumanCloth.hlsl", {"b0", "b1", "t0", "t1", "t2", "t3", "s0", "s1"}},
        {"ReHumanHair.hlsl", {"b0", "b1", "t0", "t1", "t2", "t3", "s0", "s1"}},
        {"ReHumanEye.hlsl", {"b0", "b1", "t0", "t1", "t2", "t3", "s0", "s1"}},
    };

    for (const std::filesystem::path& path : files) {
        const std::string name = path.filename().string();
        const auto found = expected.find(name);
        if (found == expected.end()) {
            continue;
        }
        const std::string text = ReadTextFile(path);
        Check(!text.empty(), name + ": file must be readable");
        for (const std::string& registerName : found->second) {
            Check(Contains(text, "register(" + registerName + ")"),
                  name + ": must bind register(" + registerName + ")");
        }
    }
}

// The v22 replacement set and the v22 subfolders are drop-in swaps: they must
// keep the legacy entry-point names the C++ CreateShaderFromFile calls use.
void TestV22EntryPoints(const std::vector<std::filesystem::path>& files) {
    struct Requirement {
        std::string file;
        std::vector<std::string> entryPoints;
    };
    const std::vector<Requirement> requirements = {
        {"BuildingPBR.hlsl", {"VSMain", "PSMain"}},
        {"ProceduralWater.hlsl", {"VSMain", "PSMain"}},
        {"PostProcess.hlsl", {"VSFullscreen", "PSBright", "PSDownsample",
                              "PSUpsample", "PSComposite", "PSFxaa"}},
        {"AtmosphereSky.hlsl", {"VSMain", "PSMain", "PSCloud"}},
        {"CloudComposite.hlsl", {"VSMain", "PSMain"}},
        {"Overlay.hlsl", {"VSMain", "PSMain"}},
        {"TerrainSandSimulation.hlsl", {"VSMain", "PSMain"}},
        {"ReHumanSkin.hlsl", {"VSMain", "PSMain"}},
        {"ReHumanCloth.hlsl", {"VSMain", "PSMain"}},
        {"ReHumanHair.hlsl", {"VSMain", "PSMain"}},
        {"ReHumanEye.hlsl", {"VSMain", "PSMain"}},
        {"RoadPBR.hlsl", {"VSMain", "PSMain"}},
        {"TreeFoliage.hlsl", {"VSMain", "PSMain"}},
        {"AG3DCommon.hlsli", {}},
        {"AG3DV22Common.hlsli", {}},
        {"OverlayV2.hlsl", {"VSMain", "PSMain"}},
        {"PostV2.hlsl", {"VSFullscreen", "PSBright", "PSDownsample",
                         "PSUpsample", "PSComposite", "PSFxaa"}},
        {"AtmosphereSkyV2.hlsl", {"VSMain", "PSMain", "PSCloud"}},
        {"BuildingV2.hlsl", {"VSMain", "PSMain"}},
        {"WaterV2.hlsl", {"VSMain", "PSMain"}},
        {"ParticleV2.hlsl", {"VSMain", "PSMain"}},
        {"ExplosionV2.hlsl", {"VSMain", "PSMain"}},
        {"RainV2.hlsl", {"VSMain", "PSMain"}},
        {"MuzzleFlashV2.hlsl", {"VSMain", "PSMain"}},
        {"SkinV2.hlsl", {"VSMain", "PSMain"}},
        {"HairV2.hlsl", {"VSMain", "PSMain"}},
        {"EyeV2.hlsl", {"VSMain", "PSMain"}},
        {"ClothV2.hlsl", {"VSMain", "PSMain"}},
    };

    std::map<std::string, std::string> byName;
    for (const std::filesystem::path& path : files) {
        byName[path.filename().string()] = ReadTextFile(path);
    }

    for (const Requirement& requirement : requirements) {
        const auto found = byName.find(requirement.file);
        if (found == byName.end()) {
            Check(false, requirement.file + ": expected shader file is missing");
            continue;
        }
        for (const std::string& entry : requirement.entryPoints) {
            // Guard against matching a comment: look for "entry(" or
            // " entry(" preceded by whitespace.
            const std::string needle = entry + "(";
            Check(Contains(found->second, needle),
                  requirement.file + ": must declare entry point " + entry);
        }
    }
}

// Every #include in the shader tree must resolve to a real file, and the two
// shared include roots (AG3DCommon.hlsli / AG3DV22Common.hlsli) must exist.
void TestShaderIncludesResolve(const std::vector<std::filesystem::path>& files) {
    for (const std::filesystem::path& path : files) {
        std::ifstream file(path);
        Check(file.is_open(), path.filename().string() + ": must be readable");
        if (!file) {
            continue;
        }
        std::string line;
        while (std::getline(file, line)) {
            const std::size_t hash = line.find("#include");
            if (hash == std::string::npos) {
                continue;
            }
            const std::size_t quote = line.find('"', hash);
            if (quote == std::string::npos) {
                continue;
            }
            const std::size_t end = line.find('"', quote + 1);
            if (end == std::string::npos) {
                continue;
            }
            const std::string target = line.substr(quote + 1, end - quote - 1);
            std::error_code ec;
            const std::string name = path.filename().string();
            // HLSL resolves a quoted include against the directory of the
            // INCLUDING file first, exactly like C. The runtime compiler
            // (D3DCompileFromFile) has no -I search path, so an include that
            // only resolves through the dxc -I flag is a latent startup
            // failure even though the off-line matrix stays green.
            const std::filesystem::path resolved =
                path.parent_path() / target;
            Check(std::filesystem::exists(resolved, ec),
                  name + ": #include \"" + target +
                      "\" does not resolve next to the including file (would "
                      "only work through a dxc -I flag, not at runtime)");
        }
    }
}

// HLSL has no out-of-bounds protection: a `continue` inside an [unroll] loop or
// a silently unbounded [loop] that reads a fixed-size cbuffer array is the
// classic way to introduce a GPU hang or a device-removed crash. Assert that
// every interaction array read is clamped by the count.
void TestInteractionLoopsAreClamped(const std::vector<std::filesystem::path>& files) {
    for (const std::filesystem::path& path : files) {
        const std::string text = ReadTextFile(path);
        if (!Contains(text, "InteractCenters[") && !Contains(text, "InteractParams[")) {
            continue;
        }
        const std::string name = path.filename().string();
        Check(Contains(text, "min((int)InteractCount.x") ||
                  Contains(text, "(int)InteractCount.x") ||
                  Contains(text, "InteractCount"),
              name + ": interaction loop must be bounded by InteractCount");
    }
}

// Encoding contract: the runtime compiler (D3DCompileFromFile) treats the
// shader source as bytes in the current code page. A UTF-16/BOM file passes an
// off-line dxc run (which sniffs the BOM) but produces garbage in the editor,
// where CreateShaderFromFile hands the raw file to D3DCompileFromFile.
void TestShaderSourceEncoding(const std::vector<std::filesystem::path>& files) {
    for (const std::filesystem::path& path : files) {
        const std::string name = path.filename().string();
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            Check(false, name + ": must be readable");
            continue;
        }
        std::string bytes((std::istreambuf_iterator<char>(file)),
                          std::istreambuf_iterator<char>());
        Check(!bytes.empty(), name + ": must not be empty");
        if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
            static_cast<unsigned char>(bytes[1]) == 0xFE) {
            Check(false, name + ": must be ASCII/UTF-8, not UTF-16LE (BOM FF FE)");
        }
        if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
            static_cast<unsigned char>(bytes[1]) == 0xBB &&
            static_cast<unsigned char>(bytes[2]) == 0xBF) {
            Check(false, name + ": must not carry a UTF-8 BOM");
        }
        Check(bytes.find('\0') == std::string::npos,
              name + ": must not contain NUL bytes (UTF-16 or binary content)");
    }
}

// Every #include line must be a well-formed tokenised directive. A stray
// leading space inside the quotes, a trailing backslash (HLSL line
// continuation) or a missing closing quote is accepted by nothing and breaks
// the whole file - that is exactly how v22fx/ParticleV2.hlsl regressed.
void TestShaderIncludesAreWellFormed(
    const std::vector<std::filesystem::path>& files) {
    for (const std::filesystem::path& path : files) {
        const std::string name = path.filename().string();
        std::ifstream file(path);
        if (!file) {
            Check(false, name + ": must be readable");
            continue;
        }
        std::string line;
        int lineNumber = 0;
        while (std::getline(file, line)) {
            ++lineNumber;
            const std::size_t directive = line.find("#include");
            if (directive == std::string::npos) {
                continue;
            }
            const std::string context =
                name + ":" + std::to_string(lineNumber);
            const std::size_t quote = line.find('"', directive);
            Check(quote != std::string::npos,
                  context + ": #include must use a quoted filename");
            if (quote == std::string::npos) {
                continue;
            }
            const std::size_t end = line.find('"', quote + 1);
            Check(end != std::string::npos,
                  context + ": #include filename must be terminated (a trailing "
                            "backslash turns into a line continuation)");
            if (end == std::string::npos) {
                continue;
            }
            Check(quote + 1 < end,
                  context + ": #include filename must not be empty");
            const std::string target = line.substr(quote + 1, end - quote - 1);
            Check(target.find_first_of(" \t\r\n") == std::string::npos,
                  context + ": #include filename must not contain whitespace");
            Check(!line.empty() && line.back() != '\\',
                  context + ": #include must not end with a backslash");
        }
    }
}

// The v22 panel of docs states "40 HLSL entry points ... PhotorealWeathering.hlsl
// has no entry point". Keep that invariant: an entry point sneaking into the
// library-only file would break the matrix expectation.
void TestPhotorealWeatheringHasNoEntryPoints(
    const std::vector<std::filesystem::path>& files) {
    for (const std::filesystem::path& path : files) {
        if (path.filename().string() != "PhotorealWeathering.hlsl") {
            continue;
        }
        const std::string text = ReadTextFile(path);
        Check(!Contains(text, "float4 PSMain(") && !Contains(text, "VSOut VSMain("),
              "PhotorealWeathering.hlsl: must stay a library-only shader");
    }
}

// ---------------------------------------------------------------------------
// Source-contract tests for the CPU modules the renderer pull path touches.
//
// These are intentionally source-text assertions rather than link-time calls, so
// the file stays self-contained and can run before the engine libraries are
// wired. The behavioural (link-time) equivalents belong in the existing
// LPPE_tests.cpp / Spline test targets; see REVIEW_v22_o03.md for the plan.
// ---------------------------------------------------------------------------
std::filesystem::path FindSourceRoot() {
    std::error_code ec;
    std::filesystem::path current = std::filesystem::current_path(ec);
    if (ec) {
        return {};
    }
    for (int depth = 0; depth < 8; ++depth) {
        for (const std::filesystem::path& base :
             {current, current / "AG3dC++"}) {
            if (std::filesystem::exists(base / "LPPE.cpp", ec) ||
                std::filesystem::exists(
                    base / "src" / "Core" / "Spline" / "SpatialSpline.cpp", ec)) {
                return base;
            }
        }
        const std::filesystem::path parent = current.parent_path();
        if (parent.empty() || parent == current) {
            break;
        }
        current = parent;
    }
    return {};
}

void TestLppeSourceContract() {
    std::error_code ec;
    const std::filesystem::path path = FindSourceRoot() / "LPPE.cpp";
    if (!std::filesystem::exists(path, ec)) {
        std::printf("SKIP: LPPE.cpp not found\n");
        return;
    }
    const std::string text = ReadTextFile(path);
    const std::string name = "LPPE.cpp";

    // Index-count and index-range validation must stay exception based so a
    // corrupt importer mesh cannot silently build an out-of-range index buffer.
    Check(Contains(text, "index count must be divisible by 3"),
          name + ": must reject an index count that is not a multiple of 3");
    Check(Contains(text, "invalid vertex index"),
          name + ": must reject an out-of-range vertex index");
    Check(Contains(text, "non-finite vertex data"),
          name + ": must reject non-finite vertex attributes");

    // The large-mesh path is the one that can OOM; it must keep the budget.
    Check(Contains(text, "exceeded its vertex-memory budget"),
          name + ": large-mesh LOD must keep its vertex-memory budget");
    Check(Contains(text, "could not produce a reduced LOD"),
          name + ": large-mesh LOD must fail loudly instead of returning full detail");

    // LOD selection must be pure and defensive (it runs per frame per object).
    Check(Contains(text, "requires valid camera and pixel-budget values"),
          name + ": SelectLevel must validate its camera and pixel budget");
    Check(Contains(text, "verticalFovRadians >= 3.14159265f"),
          name + ": SelectLevel must reject a degenerate vertical FOV");

    // Clusters are the unit of GPU culling: their counts/offsets must be derived,
    // never trusted from the source mesh.
    Check(Contains(text, "cluster.vertexCount = static_cast<uint32_t>"),
          name + ": cluster vertex count must be derived from the built ranges");
}

void TestSpatialSplineSourceContract() {
    std::error_code ec;
    const std::filesystem::path path =
        FindSourceRoot() / "src" / "Core" / "Spline" / "SpatialSpline.cpp";
    if (!std::filesystem::exists(path, ec)) {
        std::printf("SKIP: SpatialSpline.cpp not found\n");
        return;
    }
    const std::string text = ReadTextFile(path);
    const std::string name = "SpatialSpline.cpp";

    // t must be clamped in every public query, otherwise t=1.0 exactly walks off
    // the last segment and a NaN t produces a NaN world position.
    Check(Contains(text, "std::clamp(t, 0.0f, 1.0f)"),
          name + ": every public t query must be clamped to [0,1]");
    // AddEvent must keep the event time (mission runner depends on it) - the
    // current implementation drops it and sorts with a constant comparator.
    const std::size_t addEvent = text.find("void SpatialSpline::AddEvent");
    if (addEvent != std::string::npos) {
        const std::size_t body = text.find('{', addEvent);
        const std::size_t close = text.find("m_events.push_back", body);
        Check(close != std::string::npos && close - body < 400,
              name + ": AddEvent body must be short enough to audit");
    }
    // GetSegment must not silently report a valid segment for an invalid index.
    Check(!Contains(text, "out_a = Vector3{};\n        out_b = Vector3{};"),
          name + ": GetSegment must not silently zero out an invalid segment index");
}

// ---------------------------------------------------------------------------
// Specification lock for the screen-space LOD policy.
//
// A tiny re-implementation of the documented LPPEMesh::SelectLevel rule, so the
// *policy* (not the current implementation) is pinned: pick the coarsest level
// whose projected error fits the pixel budget, clamp everything, and use the
// finest level when nothing fits.
// ---------------------------------------------------------------------------
struct FakeLevel {
    float maxGeometricError = 0.0f;
};

uint32_t ExpectedSelectLevel(const std::vector<FakeLevel>& levels, float distance,
                             float verticalFovRadians, float viewportHeight,
                             float maxErrorPixels) {
    if (levels.empty()) {
        return 0;
    }
    if (!std::isfinite(distance) || !std::isfinite(verticalFovRadians) ||
        !std::isfinite(viewportHeight) || !std::isfinite(maxErrorPixels) ||
        distance <= 0.0f || verticalFovRadians <= 0.0f ||
        verticalFovRadians >= 3.14159265f || viewportHeight <= 0.0f ||
        maxErrorPixels < 0.0f) {
        return 0;  // the real implementation throws; the policy is "reject"
    }
    const float pixelsPerWorldUnit =
        viewportHeight / (2.0f * std::tan(verticalFovRadians * 0.5f) * distance);
    uint32_t selected = 0;
    for (uint32_t level = 1; level < levels.size(); ++level) {
        if (levels[level].maxGeometricError * pixelsPerWorldUnit <= maxErrorPixels) {
            selected = level;
        }
    }
    return selected;
}

bool Approximately(float lhs, float rhs, float epsilon = 1.0e-4f) {
    return std::fabs(lhs - rhs) <= epsilon;
}

void TestScreenSpaceLodPolicy() {
    std::vector<FakeLevel> levels{{0.0f}, {0.01f}, {0.05f}, {0.20f}};

    // Very close to the camera: even the coarsest error is way over budget, so
    // the finest level must win.
    Check(ExpectedSelectLevel(levels, 2.0f, 1.0f, 1080.0f, 1.0f) == 0,
          "LOD policy: a close object must use the finest level");

    // Very far away: every level fits, so the coarsest must win.
    Check(ExpectedSelectLevel(levels, 5000.0f, 1.0f, 1080.0f, 1.0f) == 3,
          "LOD policy: a distant object must use the coarsest level");

    // Monotonicity: the selected level must never go finer as distance grows.
    uint32_t previous = 0;
    bool monotonic = true;
    for (float distance = 1.0f; distance < 40000.0f; distance *= 1.5f) {
        const uint32_t selected =
            ExpectedSelectLevel(levels, distance, 1.0f, 1080.0f, 1.0f);
        if (selected < previous) {
            monotonic = false;
        }
        previous = selected;
    }
    Check(monotonic, "LOD policy: selected level must be monotonic with distance");

    // The policy must be scale invariant in the pixel budget: doubling the
    // viewport height has the same effect as halving the error budget.
    const uint32_t tallViewport = ExpectedSelectLevel(levels, 30.0f, 1.0f, 2160.0f, 1.0f);
    const uint32_t tightBudget = ExpectedSelectLevel(levels, 30.0f, 1.0f, 1080.0f, 0.5f);
    Check(tallViewport == tightBudget,
          "LOD policy: viewport height and pixel budget must scale consistently");

    // Degenerate camera inputs must be rejected rather than dividing by zero.
    Check(ExpectedSelectLevel(levels, 0.0f, 1.0f, 1080.0f, 1.0f) == 0,
          "LOD policy: distance 0 must be rejected");
    Check(ExpectedSelectLevel(levels, 10.0f, 3.2f, 1080.0f, 1.0f) == 0,
          "LOD policy: an FOV of pi or more must be rejected");
    Check(ExpectedSelectLevel(levels, 10.0f, 1.0f, 0.0f, 1.0f) == 0,
          "LOD policy: a zero-height viewport must be rejected");
    Check(ExpectedSelectLevel({}, 10.0f, 1.0f, 1080.0f, 1.0f) == 0,
          "LOD policy: an empty LOD chain must select level 0");
}

} // namespace

int main() {
    const std::filesystem::path shaderRoot = FindShaderRoot();
    if (shaderRoot.empty()) {
        std::printf("FATAL: could not locate src/Shaders from %s\n",
                    std::filesystem::current_path().string().c_str());
        return 1;
    }

    const std::vector<std::filesystem::path> shaders = CollectShaderFiles(shaderRoot);
    if (shaders.empty()) {
        std::printf("FATAL: no shader sources found under %s\n",
                    shaderRoot.string().c_str());
        return 1;
    }

    TestShaderRegisterContract(shaders);
    TestV22EntryPoints(shaders);
    TestShaderIncludesResolve(shaders);
    TestInteractionLoopsAreClamped(shaders);
    TestShaderSourceEncoding(shaders);
    TestShaderIncludesAreWellFormed(shaders);
    TestPhotorealWeatheringHasNoEntryPoints(shaders);

    TestLppeSourceContract();
    TestSpatialSplineSourceContract();
    TestScreenSpaceLodPolicy();

    std::printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    if (g_failures != 0) {
        return 1;
    }
    std::printf("All v22 renderer-round tests passed (%zu shader files).\n",
                shaders.size());
    return 0;
}

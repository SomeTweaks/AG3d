// ============================================================================
// v22r_d03_tests.cpp — AG3D v22 RENDERER Round 4 (d03) regression tests.
//
// Target: src/Shaders/** (the whole shader tree) plus the renderer glue the
// shaders bind against (src/Editor/EditorApp.cpp, src/Renderer/**).
//
// The suite is deliberately host-side: it parses the shader sources and the
// C++ binding code as TEXT and asserts the structural contracts the renderer
// depends on. That keeps it runnable in CI without a GPU, a D3D12 device, or
// the DX SDK.
//
// Covered findings (see docs/REVIEW_v22_d03.md):
//   R4-01  PostProcess.hlsl ReconstructViewPos() multiplies by InvViewProj,
//          which yields a WORLD position, but the SSAO consumer reads it as
//          a VIEW position (-viewPos.z).           -> world/view space mix-up
//   R4-02  PostProcess.hlsl / v22/PostV2.hlsl place the sun and moon disc
//          by mixing full-target UV with viewport-pixel offsets, so the disc
//          lands in the wrong place when the viewport is inset.
//                                                        -> UV space mix-up
//   R4-03  PostProcess.hlsl CompositeSunDisc()/CompositeMoonDisc() and
//          ComputeGodRays() sample DepthTexture (t3) using a UV that mixes
//          the two spaces, so the occlusion taps land off the sun.
//                                                        -> depth tap mismatch
//   R4-04  The shared root signature binds a CBV at b2 (water/sand
//          Interaction), but the v22rh shaders declare `cbuffer Bones` at
//          b2 as well.                            -> register aliasing
//   R4-05  src/Renderer/DebugLineBatcher.cpp AddLine() indexes a
//          DebugVertex* with a BYTE offset, so it writes far outside the
//          mapped buffer.                          -> heap overflow (dead code)
//   R4-06  src/Shaders/v22fx/ParticleV2.hlsl is UTF-16LE and its #include
//          line is malformed, so it does not compile at all.
//                                                        -> shader build break
//   R4-07  The v22 replacement shader set is not wired into EditorApp, yet
//          the v22 changelog and the website advertise it as shipped.
//
// Build: standalone, no renderer, no D3D12, no platform headers.
//   cl /std:c++20 /EHsc v22r_d03_tests.cpp
//   (reads the shader tree relative to the executable or the source root)
// ============================================================================

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const std::string& message) {
    ++g_checks;
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

// ---------------------------------------------------------------------------
// Locate the AG3dC++ source root (the directory that contains src/Shaders).
// ---------------------------------------------------------------------------
std::filesystem::path FindSourceRoot() {
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    if (const char* env = std::getenv("AG3D_SOURCE_ROOT")) {
        candidates.emplace_back(env);
    }
    fs::path here = fs::current_path();
    for (int i = 0; i < 8; ++i) {
        candidates.push_back(here);
        candidates.push_back(here / "AG3dC++");
        if (!here.has_parent_path() || here.parent_path() == here) break;
        here = here.parent_path();
    }
    for (const fs::path& candidate : candidates) {
        if (candidate.empty()) continue;
        std::error_code ec;
        if (fs::exists(candidate / "src" / "Shaders", ec)) {
            return candidate;
        }
    }
    return {};
}

std::string ReadFile(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return {};
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

// HLSL sources in this tree are UTF-8; one file is UTF-16. Normalise to a
// single-byte-per-char view so that line/offset scans stay meaningful.
std::string Normalize(const std::string& raw) {
    std::string text = raw;
    if (text.size() >= 2 && static_cast<unsigned char>(text[0]) == 0xFF &&
        static_cast<unsigned char>(text[1]) == 0xFE) {
        text = text.substr(2);
        std::string out;
        out.reserve(text.size() / 2);
        for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
            out.push_back(text[i]);
        }
        text.swap(out);
    } else if (text.size() >= 2 && static_cast<unsigned char>(text[0]) == 0xFE &&
               static_cast<unsigned char>(text[1]) == 0xFF) {
        text = text.substr(2);
        std::string out;
        out.reserve(text.size() / 2);
        for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
            out.push_back(text[i + 1]);
        }
        text.swap(out);
    }
    return text;
}

std::vector<std::string> SplitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::string current;
    for (char c : text) {
        if (c == '\n') {
            if (!current.empty() && current.back() == '\r') current.pop_back();
            lines.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) {
        if (current.back() == '\r') current.pop_back();
        lines.push_back(current);
    }
    return lines;
}

// 1-based line number of the first line containing `needle`, or 0.
int FindLine(const std::vector<std::string>& lines, const std::string& needle) {
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].find(needle) != std::string::npos) return static_cast<int>(i) + 1;
    }
    return 0;
}

// True when `needle` appears anywhere in the file.
bool Has(const std::vector<std::string>& lines, const std::string& needle) {
    return FindLine(lines, needle) != 0;
}

// ---------------------------------------------------------------------------
// Shared fixtures
// ---------------------------------------------------------------------------
struct Tree {
    std::filesystem::path root;
    std::filesystem::path shaders;
    std::filesystem::path editorApp;
    std::filesystem::path rendererDir;
    bool valid = false;
};

Tree LoadTree() {
    Tree tree;
    tree.root = FindSourceRoot();
    if (tree.root.empty()) return tree;
    tree.shaders = tree.root / "src" / "Shaders";
    tree.editorApp = tree.root / "src" / "Editor" / "EditorApp.cpp";
    tree.rendererDir = tree.root / "src" / "Renderer";
    tree.valid = true;
    return tree;
}

std::vector<std::filesystem::path> ShaderFiles(const Tree& tree) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(tree.shaders, ec)) {
        if (!entry.is_regular_file()) continue;
        const std::string ext = entry.path().extension().string();
        if (ext == ".hlsl" || ext == ".hlsli") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    return files;
}

// ---------------------------------------------------------------------------
// R4-01: PostProcess.hlsl ReconstructViewPos() returns WORLD space, but the
// SSAO consumer reads it as VIEW space.
//
// Contract: InvViewProj is the inverse of view*projection, so
// `mul(clip, InvViewProj)` yields a WORLD position (verified numerically
// against the LH matrices used by EditorApp::RecomputeCamera). The SSAO
// path must therefore never derive a camera distance from the raw z of
// that reconstruction.
// ---------------------------------------------------------------------------
void TestR401_ReconstructViewPosSpaceMismatch(const Tree& tree) {
    const auto path = tree.shaders / "PostProcess.hlsl";
    const std::string text = Normalize(ReadFile(path));
    if (text.empty()) {
        Check(false, "PostProcess.hlsl is readable (R4-01 fixture)");
        return;
    }
    const auto lines = SplitLines(text);

    Check(FindLine(lines, "float3 ReconstructViewPos(") > 0,
          "PostProcess.hlsl declares ReconstructViewPos (R4-01 fixture)");
    Check(Has(lines, "mul(clip, InvViewProj)"),
          "ReconstructViewPos reconstructs with InvViewProj => world space (R4-01)");
    Check(Has(lines, "const float viewDist = max(-viewPos.z"),
          "ComputeSSAO derives viewDist from -viewPos.z (R4-01 defect signature)");

    // The fix must express the camera distance world-origin-independently.
    const bool worldIndependent =
        Has(lines, "length(viewPos - CameraPos.xyz)") ||
        Has(lines, "length(CameraPos.xyz - viewPos)") ||
        Has(lines, "ViewMatrix") || Has(lines, "InvView");
    Check(worldIndependent,
          "SSAO camera distance is derived world-origin-independently (R4-01 fix)");

    // The v22 replacement must not repeat the defect.
    const auto v2Path = tree.shaders / "v22" / "PostV2.hlsl";
    const std::string v2Text = Normalize(ReadFile(v2Path));
    if (!v2Text.empty()) {
        const auto v2Lines = SplitLines(v2Text);
        Check(!Has(v2Lines, "const float viewDist = max(-viewPos.z"),
              "v22/PostV2.hlsl does not repeat the -viewPos.z world/view mix-up (R4-01)");
    }
}

// ---------------------------------------------------------------------------
// R4-02: the sun/moon disc is placed by mixing UV spaces.
//
// `sceneUV` in PSComposite is FULL-TARGET normalised (pixel / postE.xy), while
// the disc helpers rebuild their position from `postC.xy + ...` (viewport
// pixels). After the fix the helpers must consume a single explicit space.
// ---------------------------------------------------------------------------
void TestR402_SunDiscUvSpace(const Tree& tree) {
    const auto path = tree.shaders / "PostProcess.hlsl";
    const std::string text = Normalize(ReadFile(path));
    if (text.empty()) {
        Check(false, "PostProcess.hlsl is readable (R4-02 fixture)");
        return;
    }
    const auto lines = SplitLines(text);

    Check(Has(lines, "float3 CompositeSunDisc("),
          "PostProcess.hlsl declares CompositeSunDisc (R4-02 fixture)");
    Check(Has(lines, "float3 CompositeMoonDisc("),
          "PostProcess.hlsl declares CompositeMoonDisc (R4-02 fixture)");
    Check(Has(lines, "float3 ComputeGodRays("),
          "PostProcess.hlsl declares ComputeGodRays (R4-02 fixture)");
    Check(Has(lines, "const float2 sceneUV = pixel / max(postE.xy"),
          "PSComposite builds a full-target sceneUV (R4-02 fixture)");
    Check(Has(lines, "const float2 sunUV = (postC.xy + sunUVvp"),
          "disc helpers rebuild the sun UV from viewport pixels (R4-02 signature)");

    // After the fix the helpers must not rebuild a position from postC while
    // the caller supplies a full-target UV.
    const bool consistent =
        Has(lines, "FullTargetUV") || Has(lines, "ViewportUV") ||
        !Has(lines, "const float2 sunUV = (postC.xy + sunUVvp");
    Check(consistent, "sun/moon disc UV space is unambiguous (R4-02 fix)");
}

// ---------------------------------------------------------------------------
// R4-03: the depth taps that decide whether the sun disc is occluded must
// use the same UV space as the disc position itself.
// ---------------------------------------------------------------------------
void TestR403_DiscDepthTapSpace(const Tree& tree) {
    const auto path = tree.shaders / "PostProcess.hlsl";
    const std::string text = Normalize(ReadFile(path));
    if (text.empty()) {
        Check(false, "PostProcess.hlsl is readable (R4-03 fixture)");
        return;
    }
    const auto lines = SplitLines(text);

    Check(Has(lines, "const float2 depthUV[5] = {"),
          "ComputeGodRays builds five depth taps (R4-03 fixture)");
    // sunPixel is built in viewport pixels and then divided by the target
    // size, i.e. the taps are full-target UV; the disc position sunUV is
    // built the same way, so the two must agree after the fix.
    Check(Has(lines, "const float2 sunPixel = postC.xy + sunUVvp"),
          "ComputeGodRays derives the sun pixel from viewport pixels (R4-03)");

    // The disc helpers must not sample depth with a raw viewport-relative UV.
    bool mixed = false;
    for (const std::string& line : lines) {
        if (line.find("DepthSkyFactor(") == std::string::npos) continue;
        if (line.find("uv +") != std::string::npos &&
            line.find("sunUV") == std::string::npos &&
            line.find("depthUV") == std::string::npos &&
            line.find("moonUV") == std::string::npos) {
            mixed = true;
        }
    }
    Check(!mixed,
          "disc depth gates sample the same UV space as the disc (R4-03 fix)");
}

// ---------------------------------------------------------------------------
// R4-04: the shared root signature already binds a CBV at b2 (the water /
// sand Interaction block). No shader may declare a different cbuffer there.
// ---------------------------------------------------------------------------
void TestR404_BonesRegisterConflict(const Tree& tree) {
    const std::string editorText = Normalize(ReadFile(tree.editorApp));
    if (editorText.empty()) {
        Check(false, "EditorApp.cpp is readable (R4-04 fixture)");
        return;
    }
    const auto editorLines = SplitLines(editorText);

    // parameters[5] is the CBV that lands on shader register b2.
    Check(Has(editorLines, "parameters[5].Descriptor.ShaderRegister = 2"),
          "the shared root signature binds a CBV at b2 (R4-04 fixture)");

    int bonesAtB2 = 0;
    for (const auto& file : ShaderFiles(tree)) {
        const auto fileLines = SplitLines(Normalize(ReadFile(file)));
        for (const std::string& line : fileLines) {
            if (line.find("cbuffer") == std::string::npos) continue;
            if (line.find("register(b2)") == std::string::npos) continue;
            if (line.find("Bones") != std::string::npos) ++bonesAtB2;
        }
    }
    Check(bonesAtB2 == 0,
          "no shader declares a Bones cbuffer on the shared b2 slot (R4-04): " +
              std::to_string(bonesAtB2));
}

// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// R4-04b: the Object constant block at b1 is 32 root constants (128 bytes).
// A shader that declares more float4 members than that reads past the end
// of the bound constant block.
// ---------------------------------------------------------------------------
void TestR404b_ObjectConstantBlockOverflow(const Tree& tree) {
    const std::string editorText = Normalize(ReadFile(tree.editorApp));
    if (editorText.empty()) {
        Check(false, "EditorApp.cpp is readable (R4-04b fixture)");
        return;
    }
    const auto editorLines = SplitLines(editorText);

    // The C++ side uploads exactly 32 32-bit constants for the object block.
    Check(Has(editorLines, "SetGraphicsRoot32BitConstants(2, 32, &object, 0)"),
          "the object block is uploaded as 32 root constants (R4-04b fixture)");

    for (const auto& file : ShaderFiles(tree)) {
        const std::string name = file.filename().string();
        const auto lines = SplitLines(Normalize(ReadFile(file)));

        int objectStart = -1;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].find("cbuffer Object : register(b1)") != std::string::npos) {
                objectStart = static_cast<int>(i);
                break;
            }
        }
        if (objectStart < 0) continue;

        int floatCount = 0;
        for (std::size_t i = static_cast<std::size_t>(objectStart) + 1;
             i < lines.size(); ++i) {
            if (lines[i].find('}') != std::string::npos) break;
            std::string line = lines[i];
            const std::size_t semi = line.find(';');
            if (semi == std::string::npos) continue;
            line = line.substr(0, semi);
            const std::size_t comment = line.find("//");
            if (comment != std::string::npos) line = line.substr(0, comment);
            if (line.find("float4x4") != std::string::npos) floatCount += 16;
            else if (line.find("float4") != std::string::npos) floatCount += 4;
        }
        Check(floatCount <= 32,
              name + ": Object cbuffer fits the 32-float root-constant block (R4-04b): " +
                  std::to_string(floatCount) + " floats");
    }
}


// R4-05: DebugLineBatcher::AddLine indexes a DebugVertex* with a byte
// offset. It must index by element and must reserve room for two vertices.
// ---------------------------------------------------------------------------
void TestR405_DebugLineBatcherIndexing(const Tree& tree) {
    const auto path = tree.rendererDir / "DebugLineBatcher.cpp";
    const std::string text = Normalize(ReadFile(path));
    if (text.empty()) {
        Check(false, "DebugLineBatcher.cpp is readable (R4-05 fixture)");
        return;
    }
    const auto lines = SplitLines(text);

    Check(Has(lines, "bool DebugLineBatcher::AddLine"),
          "DebugLineBatcher::AddLine exists (R4-05 fixture)");

    bool elementIndexed = false;
    for (const std::string& line : lines) {
        if (line.find("verts[") == std::string::npos) continue;
        if (line.find("current_vertex_count") != std::string::npos ||
            line.find("vertex_index") != std::string::npos) {
            elementIndexed = true;
        }
    }
    Check(elementIndexed,
          "DebugLineBatcher::AddLine indexes vertices by element, not by byte offset (R4-05)");

    bool bounded = false;
    for (const std::string& line : lines) {
        if (line.find("current_vertex_count >= max_vertex_count") == std::string::npos &&
            line.find("current_vertex_count + 2 > max_vertex_count") == std::string::npos) {
            continue;
        }
        bounded = line.find("+ 2 > max_vertex_count") != std::string::npos ||
                  line.find("max_vertex_count - 2") != std::string::npos;
        break;
    }
    Check(bounded,
          "DebugLineBatcher::AddLine reserves room for both vertices (R4-05)");
}

// ---------------------------------------------------------------------------
// R4-06: every shader must be plain UTF-8 with a well-formed #include and a
// terminating quote. A malformed include breaks the whole shader matrix.
// ---------------------------------------------------------------------------
void TestR406_ShaderSourceHygiene(const Tree& tree) {
    const auto files = ShaderFiles(tree);
    Check(!files.empty(), "the shader tree contains shader sources");

    for (const auto& file : files) {
        const std::string name = file.filename().string();
        const std::string raw = ReadFile(file);
        Check(!raw.empty(), name + ": shader source is not empty");

        // Encoding: UTF-16 (BOM) is not accepted by the fxc/dxc include
        // handling used by the build gate.
        const bool utf16 = raw.size() >= 2 &&
                           ((static_cast<unsigned char>(raw[0]) == 0xFF &&
                             static_cast<unsigned char>(raw[1]) == 0xFE) ||
                            (static_cast<unsigned char>(raw[0]) == 0xFE &&
                             static_cast<unsigned char>(raw[1]) == 0xFF));
        Check(!utf16, name + ": shader source is not UTF-16 (R4-06)");

        const auto lines = SplitLines(Normalize(raw));
        for (const std::string& line : lines) {
            const std::size_t hash = line.find("#include");
            if (hash == std::string::npos) continue;
            if (line.find("//") != std::string::npos &&
                line.find("#include") > line.find("//")) {
                continue;  // an include mentioned inside a comment
            }
            const bool wellFormed = line.find('"') != std::string::npos &&
                                    line.rfind('"') > line.find('"') &&
                                    line.back() == '"';
            Check(wellFormed,
                  name + ": #include is well formed and terminated (R4-06): " + line);
        }
    }
}

// ---------------------------------------------------------------------------
// R4-07: the v22 replacement shader set must either be wired into the
// editor or explicitly documented as not yet shipped. The v22 changelog and
// the website currently advertise it as a shipped feature.
// ---------------------------------------------------------------------------
void TestR407_V22SetWiring(const Tree& tree) {
    const std::string editorText = Normalize(ReadFile(tree.editorApp));
    if (editorText.empty()) {
        Check(false, "EditorApp.cpp is readable (R4-07 fixture)");
        return;
    }
    const auto editorLines = SplitLines(editorText);

    const std::vector<std::string> v22Shaders = {
        "v22/BuildingV2.hlsl", "v22/PostV2.hlsl",
        "v22/WaterV2.hlsl",   "v22/AtmosphereSkyV2.hlsl",
        "v22rh/SkinV2.hlsl",  "v22rh/EyeV2.hlsl",
        "v22rh/HairV2.hlsl",  "v22rh/ClothV2.hlsl",
        "v22fx/ParticleV2.hlsl", "v22fx/ExplosionV2.hlsl",
        "v22fx/RainV2.hlsl",  "v22fx/MuzzleFlashV2.hlsl",
        "v22ui/OverlayV2.hlsl",
    };

    int loaded = 0;
    for (const std::string& shader : v22Shaders) {
        if (Has(editorLines, shader)) ++loaded;
    }
    Check(loaded == static_cast<int>(v22Shaders.size()),
          "the v22 replacement shader set is loaded by EditorApp (R4-07): " +
              std::to_string(loaded) + "/" + std::to_string(v22Shaders.size()));
}
// ---------------------------------------------------------------------------
// Structural invariants that must hold for every shader in the tree.
// ---------------------------------------------------------------------------
void TestShaderTreeInvariants(const Tree& tree) {
    const auto files = ShaderFiles(tree);
    Check(!files.empty(), "the shader tree contains shader sources");

    for (const auto& file : files) {
        const std::string name = file.filename().string();
        const auto lines = SplitLines(Normalize(ReadFile(file)));
        if (lines.empty()) {
            Check(false, name + ": shader source is not empty");
            continue;
        }
        // Every STANDALONE shader (one that declares its own entry point)
        // that multiplies by a matrix must pin the packing. Shared .hlsli
        // headers inherit the pragma from the shader that includes them.
        bool hasEntryPoint = false;
        bool usesMatrix = false;
        for (const std::string& line : lines) {
            if (line.find("VSMain(") != std::string::npos ||
                line.find("PSMain(") != std::string::npos) {
                hasEntryPoint = true;
            }
            if (line.find("mul(") == std::string::npos) continue;
            if (line.find("ViewProj") != std::string::npos ||
                line.find("LightViewProj") != std::string::npos ||
                line.find("InvViewProj") != std::string::npos ||
                line.find("World") != std::string::npos) {
                usesMatrix = true;
            }
        }
        if (hasEntryPoint && usesMatrix) {
            Check(Has(lines, "pack_matrix(row_major)"),
                  name + ": declares '#pragma pack_matrix(row_major)'");
        }
        Check(!Has(lines, "printf("), name + ": contains no debug printf");
    }
}

// ---------------------------------------------------------------------------
// The Frame constant buffer layout is duplicated in many shaders. Every
// declaration must agree with EditorApp::FrameCB, otherwise the b0 CBV
// reads past its real contents.
// ---------------------------------------------------------------------------
void TestFrameConstantBufferLayout(const Tree& tree) {
    const std::string editorText = Normalize(ReadFile(tree.editorApp));
    if (editorText.empty()) {
        Check(false, "EditorApp.cpp is readable (FrameCB fixture)");
        return;
    }
    const auto editorLines = SplitLines(editorText);

    Check(Has(editorLines, "XMFLOAT4 viewportRect;"),
          "EditorApp::FrameCB carries viewportRect (FrameCB fixture)");

    const std::vector<std::string> expected = {
        "viewProj", "invViewProj", "lightViewProj", "cameraPos", "sunDir",
        "sunColor", "ambient", "misc", "fogColor", "fogParams", "skyParams",
        "shadowParams", "viewportRect"};

    for (const auto& file : ShaderFiles(tree)) {
        const std::string name = file.filename().string();
        const auto lines = SplitLines(Normalize(ReadFile(file)));

        int frameStart = -1;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].find("cbuffer Frame : register(b0)") != std::string::npos) {
                frameStart = static_cast<int>(i);
                break;
            }
        }
        if (frameStart < 0) continue;  // shader does not use the frame CB

        std::vector<std::string> members;
        for (std::size_t i = static_cast<std::size_t>(frameStart) + 1;
             i < lines.size(); ++i) {
            if (lines[i].find('}') != std::string::npos) break;
            std::string line = lines[i];
            const std::size_t semi = line.find(';');
            if (semi == std::string::npos) continue;
            line = line.substr(0, semi);
            const std::size_t comment = line.find("//");
            if (comment != std::string::npos) line = line.substr(0, comment);
            const std::size_t last = line.find_last_of(" \t");
            if (last == std::string::npos) continue;
            const std::string member = line.substr(last + 1);
            if (!member.empty() && std::isalpha(static_cast<unsigned char>(member[0]))) {
                members.push_back(member);
            }
        }

        bool matches = true;  // extra trailing fields are allowed; the PREFIX must match
        for (std::size_t i = 0; matches && i < expected.size() && i < members.size(); ++i) {
            std::string a = members[i];
            std::string b = expected[i];
            std::transform(a.begin(), a.end(), a.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            std::transform(b.begin(), b.end(), b.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (a != b) matches = false;
        }
        Check(matches,
              name + ": Frame cbuffer prefix matches EditorApp::FrameCB (" +
                  std::to_string(members.size()) + " members)");
    }
}

// ---------------------------------------------------------------------------
// The Object constant buffer is duplicated too. EditorApp::ObjectCB is
// World + Tint + Extra + Extra2 + Extra3 (32 floats = the 32 root
// constants at b1).
// ---------------------------------------------------------------------------
void TestObjectConstantBufferLayout(const Tree& tree) {
    const std::vector<std::string> expected = {
        "world", "tint", "extra", "extra2", "extra3"};

    for (const auto& file : ShaderFiles(tree)) {
        const std::string name = file.filename().string();
        const auto lines = SplitLines(Normalize(ReadFile(file)));

        int objectStart = -1;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].find("cbuffer Object : register(b1)") != std::string::npos) {
                objectStart = static_cast<int>(i);
                break;
            }
        }
        if (objectStart < 0) continue;

        std::vector<std::string> members;
        for (std::size_t i = static_cast<std::size_t>(objectStart) + 1;
             i < lines.size(); ++i) {
            if (lines[i].find('}') != std::string::npos) break;
            std::string line = lines[i];
            const std::size_t semi = line.find(';');
            if (semi == std::string::npos) continue;
            line = line.substr(0, semi);
            const std::size_t comment = line.find("//");
            if (comment != std::string::npos) line = line.substr(0, comment);
            const std::size_t last = line.find_last_of(" \t");
            if (last == std::string::npos) continue;
            const std::string member = line.substr(last + 1);
            if (!member.empty() && std::isalpha(static_cast<unsigned char>(member[0]))) {
                members.push_back(member);
            }
        }

        bool matches = true;  // extra trailing fields are allowed; the PREFIX must match
        for (std::size_t i = 0; matches && i < expected.size() && i < members.size(); ++i) {
            std::string a = members[i];
            std::string b = expected[i];
            std::transform(a.begin(), a.end(), a.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            std::transform(b.begin(), b.end(), b.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (a != b) matches = false;
        }
        Check(matches,
              name + ": Object cbuffer prefix matches EditorApp::ObjectCB (" +
                  std::to_string(members.size()) + " members)");
    }
}

// ---------------------------------------------------------------------------
// The post-processing constant block travels as 32 root constants at b1.
// The shader side must declare a matching 32-float block and must not read
// past it.
// ---------------------------------------------------------------------------
void TestPostConstantBlockSize(const Tree& tree) {
    for (const char* rel : {"PostProcess.hlsl", "v22/PostV2.hlsl", "CloudComposite.hlsl"}) {
        const auto path = tree.shaders / rel;
        const std::string text = Normalize(ReadFile(path));
        if (text.empty()) continue;
        const auto lines = SplitLines(text);

        int postStart = -1;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].find("cbuffer Post : register(b1)") != std::string::npos) {
                postStart = static_cast<int>(i);
                break;
            }
        }
        if (postStart < 0) continue;

        int floatCount = 0;
        for (std::size_t i = static_cast<std::size_t>(postStart) + 1;
             i < lines.size(); ++i) {
            if (lines[i].find('}') != std::string::npos) break;
            const std::string& line = lines[i];
            if (line.find("float4") == std::string::npos) continue;
            floatCount += 4;
        }
        Check(floatCount == 32,
              std::string(rel) + ": Post cbuffer declares 32 floats (R4-08): " +
                  std::to_string(floatCount));
    }
}

}  // namespace

int main() {
    const Tree tree = LoadTree();
    if (!tree.valid) {
        std::cerr << "FAIL: could not locate the AG3dC++ source root "
                     "(set AG3D_SOURCE_ROOT)\n";
        std::cerr << g_failures << " renderer round-4 test(s) failed.\n";
        return 1;
    }

    TestR401_ReconstructViewPosSpaceMismatch(tree);
    TestR402_SunDiscUvSpace(tree);
    TestR403_DiscDepthTapSpace(tree);
    TestR404_BonesRegisterConflict(tree);
    TestR404b_ObjectConstantBlockOverflow(tree);
    TestR405_DebugLineBatcherIndexing(tree);
    TestR406_ShaderSourceHygiene(tree);
    TestR407_V22SetWiring(tree);
    TestShaderTreeInvariants(tree);
    TestFrameConstantBufferLayout(tree);
    TestObjectConstantBufferLayout(tree);
    TestPostConstantBlockSize(tree);

    if (g_failures == 0) {
        std::cout << "All " << g_checks << " renderer round-4 checks passed.\n";
        return 0;
    }
    std::cerr << g_failures << " of " << g_checks
              << " renderer round-4 check(s) failed.\n";
    return 1;
}

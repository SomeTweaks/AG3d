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

}  // namespace
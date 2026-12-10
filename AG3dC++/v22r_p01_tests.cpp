// v22r_p01_tests.cpp - AG3D v22 security regression tests (audit subagent P01)
// Read-only audit deliverable. No engine source file is modified.
//
// Build (MSVC, C++20, from F:\AG3D\AG3dC++):
//   cl /std:c++20 /EHsc /W3 /I src /I . v22r_p01_tests.cpp ^
//      src\Core\SceneSerializer.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp ^
//      src\Assets\ModelImporter.cpp vendor\tinygltf\tiny_gltf.cpp /Fe:v22r_p01_tests.exe
//
// Usage:
//   v22r_p01_tests.exe                 run all guards + hostile-input probes
//   v22r_p01_tests.exe --probe NAME    (internal) execute one hostile input
//
// Probe exit codes:
//   0    input handled safely (no crash, contract respected)
//   42   defect detected inside the probe (contract violation asserted)
//   *    abnormal termination (uncaught exception / abort / access violation)
//        -> also a confirmed defect; reproduce under a debugger or ASan build.
//
// [REG-*] guards must pass on correct code (regression protection).
// [BUG-*] probes document confirmed findings from docs\REVIEW_v22_p01.md.
//         They are expected to end in 42/* until the fix plan is applied.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "Core/Math/AGMath.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "Core/SceneSerializer.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"
#include "Assets/ModelImporter.h"
#include "vendor/tinygltf/tiny_gltf.h"

namespace fs = std::filesystem;

static const int kDefectExit = 42;

static int g_guard_total = 0;
static int g_guard_failed = 0;

static void Guard(bool ok, const char* id, const char* what) {
    ++g_guard_total;
    if (!ok) {
        ++g_guard_failed;
        std::printf("  [REG GUARD FAILED] %s : %s\n", id, what);
    }
}

static fs::path TempPath(const char* name) {
    return fs::temp_directory_path() / name;
}

static void WriteText(const fs::path& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    f << text;
}

static void WriteBytes(const fs::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream f(path, std::ios::binary);
    if (!bytes.empty()) {
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    }
}

static void PushU32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
}

// Build a minimal but structurally valid GLB container (magic, version,
// total length, JSON chunk, optional BIN chunk). The JSON text is fully
// attacker controlled by the caller, exactly like a real asset.
static std::vector<uint8_t> BuildGlb(const std::string& json,
                                     const std::vector<uint8_t>& bin) {
    std::vector<uint8_t> out;
    PushU32(out, 0x46546C67u);          // glTF
    PushU32(out, 2u);                   // version
    const uint32_t jsonLen = static_cast<uint32_t>(json.size());
    const uint32_t jsonPad = (4u - (jsonLen % 4u)) % 4u;
    const uint32_t binLen = static_cast<uint32_t>(bin.size());
    const uint32_t binPad = (4u - (binLen % 4u)) % 4u;
    const uint32_t total = 12u + 8u + jsonLen + jsonPad + 8u + binLen + binPad;
    PushU32(out, total);
    PushU32(out, jsonLen);
    PushU32(out, 0x4E4F534Au);          // JSON
    out.insert(out.end(), json.begin(), json.end());
    for (uint32_t i = 0; i < jsonPad; ++i) out.push_back(0x20u);
    PushU32(out, binLen);
    PushU32(out, 0x004E4942u);          // BIN\0
    out.insert(out.end(), bin.begin(), bin.end());
    for (uint32_t i = 0; i < binPad; ++i) out.push_back(0u);
    return out;
}

// 16 floats of BIN payload: enough for four VEC3 accessors.
static std::vector<uint8_t> MakeBin() {
    std::vector<uint8_t> bin;
    for (int i = 0; i < 16; ++i) {
        const float v = static_cast<float>(i) * 0.25f;
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
        for (size_t b = 0; b < sizeof(float); ++b) bin.push_back(p[b]);
    }
    return bin;
}

// Reusable well-formed glTF JSON (POSITION only).
static std::string ValidGltfJson() {
    const char* json =
R"("{"asset":{"version":"2.0"},")"
R"("buffers":[{"byteLength":64}],")"
R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48}],")"
R"("accessors":[{"bufferView":0,"byteOffset":0,"componentType":5126,"count":4,"type":"VEC3"}],")"
R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],")"
R"("scene":0})";
    return std::string(json);
}
    return std::string()
        + "{"asset":{"version":"2.0"},"
        + "buffers":[{"byteLength":64}],"
        + "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48}],"
        + "accessors":[{"bufferView":0,"byteOffset":0,"componentType":5126,"
          "count":4,"type":"VEC3"}],"
        + "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"
        + "scene":0}";
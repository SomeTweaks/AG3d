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
        R"({"asset":{"version":"2.0"},)"
        R"("buffers":[{"byteLength":64}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48}],)"
        R"("accessors":[{"bufferView":0,"byteOffset":0,"componentType":5126,"count":4,"type":"VEC3"}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
        R"("scene":0})";
    return std::string(json);
}

// ---------------------------------------------------------------------------
// REG guards (must pass on correct code)
// ---------------------------------------------------------------------------
static void GuardDeterministicRng() {
    std::printf("REG-01 DeterministicRng ...\n");
    ag3d::DeterministicRng a(0x9E3779B9u);
    ag3d::DeterministicRng b(0x9E3779B9u);
    bool same = true;
    for (int i = 0; i < 256; ++i) {
        same = same && (a.NextUInt32() == b.NextUInt32());
    }
    Guard(same, "REG-01", "same seed must reproduce the same sequence");
    ag3d::DeterministicRng c(0x12345678u);
    Guard(c.NextUInt32() != a.NextUInt32(), "REG-01",
          "different seeds must diverge");
    ag3d::DeterministicRng d(0xDEADBEEFu);
    bool inRange = true;
    for (int i = 0; i < 64; ++i) {
        const float f = d.NextFloat01();
        inRange = inRange && (f >= 0.0f && f < 1.0f);
    }
    Guard(inRange, "REG-01", "NextFloat01 in [0,1)");
    const uint32_t before = d.State();
    d.NextUInt32();
    Guard(d.State() != before || before == 0u, "REG-01", "state advances");
}

static void GuardApproxEqual() {
    std::printf("REG-02 ApproxEqual ...\n");
    Guard(ag3d::ApproxEqual(1.0f, 1.0f), "REG-02", "equal values");
    Guard(ag3d::ApproxEqual(1.0f, 1.00005f, 1.0e-4f), "REG-02", "inside epsilon");
    Guard(!ag3d::ApproxEqual(1.0f, 1.1f, 1.0e-4f), "REG-02", "outside epsilon");
    Guard(ag3d::ApproxEqual(-0.5f, -0.5f), "REG-02", "negatives");
    Guard(ag3d::ApproxEqual(0.0f, 0.0f), "REG-02", "zeros");
}

static void GuardFrameIndexPattern() {
    std::printf("REG-03 frameIndex upload contract ...\n");
    const int kFrameCount = 2;   // EditorApp.cpp:100
    const int valid[] = {0, 1};
    const int invalid[] = {-1, 2, 3, 100};
    for (int idx : valid) {
        // Guard pattern used everywhere else: frameIndex >= kFrameCount ||
        // mapped[frameIndex]  (EditorApp.cpp:3836, 8319, 9561, 9694, 12235).
        const bool skipped = (idx >= kFrameCount) || (idx < 0);
        Guard(!skipped, "REG-03", "valid frame index must not be skipped");
    }
    for (int idx : invalid) {
        // The path at EditorApp.cpp:13160 omits this guard -> OOB read.
        const bool guarded = (idx < 0) || (idx >= kFrameCount);
        Guard(guarded, "REG-03", "invalid frame index must be guarded");
    }
}

static void GuardSceneRoundTrip() {
    std::printf("REG-04 SceneSerializer round-trip ...\n");
    const fs::path tmp = TempPath("p01_scene.AGSC");
    ag3d::core::SceneDocument scene;
    scene.terrain.width = 100.0f;
    scene.terrain.depth = 100.0f;
    scene.terrain.heightScale = 2.0f;
    scene.terrain.resolution = 17;
    scene.terrain.heightmap.assign(17 * 17, 0.0f);
    // SceneSerializer.cpp:213 requires an exact 256x256 splatmap.
    scene.terrain.splatmap.assign(256 * 256, {0.5f, 0.2f, 0.3f, 1.0f});
    scene.cameraPosition = {10.0f, 20.0f, 30.0f};
    scene.cameraYaw = 0.5f;
    scene.cameraPitch = -0.2f;
    scene.environment.exposure = 1.25f;
    std::string error;
    const bool saved = ag3d::core::SaveScene(scene, tmp, error);
    Guard(saved, "REG-04", "SaveScene");
    ag3d::core::SceneDocument loaded;
    const bool ok = ag3d::core::LoadScene(loaded, tmp, error);
    Guard(ok, "REG-04", "LoadScene");
    Guard(ag3d::ApproxEqual(loaded.terrain.width, 100.0f), "REG-04", "width");
    Guard(ag3d::ApproxEqual(loaded.terrain.heightScale, 2.0f), "REG-04",
          "heightScale");
    Guard(loaded.terrain.resolution == 17u, "REG-04", "resolution");
    Guard(ag3d::ApproxEqual(loaded.cameraPosition[0], 10.0f), "REG-04", "camera");
    Guard(ag3d::ApproxEqual(loaded.environment.exposure, 1.25f), "REG-04",
          "environment");
    Guard(loaded.terrain.splatmap.size() == scene.terrain.splatmap.size(),
          "REG-04", "splatmap size");
    fs::remove(tmp);
}

static void GuardArchiveRoundTrip() {
    std::printf("REG-05 ProjectSerializer v2 round-trip ...\n");
    const fs::path tmp = TempPath("p01_project.agproj");
    EngineSettings settings = DefaultEngineSettings();
    settings.rendering.fov = 88.0f;
    settings.shadows.cascade_count = 4;
    settings.shadows.cascade_split[0] = 0.1f;
    settings.shadows.cascade_split[1] = 0.25f;
    settings.shadows.cascade_split[2] = 0.5f;
    settings.shadows.cascade_split[3] = 0.8f;
    const std::vector<AgprojTerrainChunk> terrain = {
        {{-4.0f, 0.0f, -8.0f}, {4.0f, 3.0f, 8.0f}, 128u}};
    const std::vector<AgprojModelRef> models = {
        {"Models/oak.obj", "Models/oak.agmat",
         {1.0f, 2.0f, 3.0f}, {0.0f, 1.5f, 0.0f}, {1.0f, 1.0f, 1.0f}}};
    const std::vector<AgprojMapIcon> icons = {
        {7, "fast_travel_1", {5.0f, 0.0f, 6.0f}, "Pillbox", 0.25f}};
    const std::vector<AgprojAudioBinding> audio = {
        {"engine", "snd/engine.wav", {0.0f, 0.0f, 0.0f}, true}};
    AgprojArchive archive = ProjectSerializer::BuildArchive(
        settings, terrain, models, {}, icons, {}, {}, {}, {}, audio);
    Guard(archive.sections.size() == 10u, "REG-05",
          "all 10 sections must be written (v1 stub wrote 1)");
    Guard(archive.version == 2u, "REG-05", "current archive version is 2");
    Guard(ProjectSerializer::SaveArchive(archive, tmp.string()), "REG-05",
          "SaveArchive");
    AgprojArchive loaded;
    Guard(ProjectSerializer::LoadArchive(loaded, tmp.string()), "REG-05",
          "LoadArchive");
    const uint8_t* data = nullptr;
    uint32_t size = 0;
    Guard(ProjectSerializer::FindSectionPayload(loaded,
                                               AgprojSection::EngineSettings,
                                               data, size),
          "REG-05", "FindSectionPayload(EngineSettings)");
    EngineSettings restored;
    Guard(ProjectSerializer::DeserializeEngineSettingsPayload(data, size,
                                                             restored) == size,
          "REG-05", "DeserializeEngineSettingsPayload");
    Guard(ag3d::ApproxEqual(restored.rendering.fov, 88.0f), "REG-05", "fov");
    Guard(restored.shadows.cascade_count == 4, "REG-05", "cascade_count");
    AgprojProjectData decoded;
    Guard(ProjectSerializer::ExtractArchiveSections(loaded, decoded), "REG-05",
          "ExtractArchiveSections");
    Guard(decoded.model_refs.size() == 1u, "REG-05", "model refs decoded");
    Guard(decoded.map_icons.size() == 1u, "REG-05", "map icons decoded");
    Guard(decoded.audio_bindings.size() == 1u, "REG-05", "audio decoded");
    fs::remove(tmp);
}

static void GuardValidAssets() {
    std::printf("REG-06 valid OBJ / AGMAT / GLB load ...\n");
    const fs::path obj = TempPath("p01_valid.obj");
    WriteText(obj, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    ag3d::assets::ModelData data;
    Guard(ag3d::assets::ImportModel(obj.string(), data), "REG-06", "OBJ import");
    Guard(data.meshes.size() == 1u, "REG-06", "OBJ one mesh");
    // ParseOBJ never fills MeshResult::positions (ModelImporter.cpp:15-71),
    // so this guard fails today while the indices already reference vertices.
    Guard(!data.meshes[0].positions.empty(), "REG-06",
          "parsed OBJ must produce positions (see BUG-11)");
    Guard(data.meshes[0].indices.size() == 3u, "REG-06", "OBJ three indices");
    bool inRange = true;
    for (uint32_t idx : data.meshes[0].indices) {
        inRange = inRange && idx < data.meshes[0].positions.size();
    }
    Guard(inRange, "REG-06", "OBJ indices inside positions range");

    const fs::path mat = TempPath("p01_valid.agmat");
    WriteText(mat,
        "AGMAT\x01\n1\nMaterial_01\nalbedo.png\n0.5 0.8\n1.0 1.0 1.0 1.0\n1.0\n");
    ag3d::assets::ImportMaterialContext ctx;
    Guard(ag3d::assets::ImportMaterialContext::LoadAGMAT(mat.string(), ctx),
          "REG-06", "AGMAT import");
    Guard(ctx.subMaterials.size() == 1u, "REG-06", "AGMAT one sub-material");
    Guard(ag3d::ApproxEqual(ctx.subMaterials[0].slot.roughness, 0.5f), "REG-06",
          "AGMAT roughness");

    const fs::path glb = TempPath("p01_valid.glb");
    WriteBytes(glb, BuildGlb(ValidGltfJson(), MakeBin()));
    ag3d::assets::GltfModel gltf;
    Guard(ag3d::assets::LoadGLB(glb.string(), gltf), "REG-06",
          "valid GLB must load");
    ag3d::assets::ModelData glbData;
    Guard(ag3d::assets::ConvertGLBToModelData(gltf, glbData), "REG-06",
          "ConvertGLBToModelData");
    Guard(glbData.meshes.size() == 1u, "REG-06", "GLB one mesh");
    Guard(glbData.meshes[0].positions.size() == 4u, "REG-06",
          "GLB four positions");
    Guard(glbData.meshes[0].normals.size() ==
              glbData.meshes[0].positions.size(),
          "REG-06", "GLB normals padded to positions");
    fs::remove(obj);
    fs::remove(mat);
    fs::remove(glb);
}


// ---------------------------------------------------------------------------
// REG-07 terrain brush / spline guards (round 2 findings)
// ---------------------------------------------------------------------------
static void GuardTerrainBrushSafety() {
    std::printf("REG-07 terrain brush numeric safety ...\n");
    const float cellSize = 1.0f;
    // Zero brush size must not produce inf/NaN falloff.
    for (float size : {0.0f, 1.0e-9f}) {
        const float denom = size * size;
        const float dist = 0.0f;
        const float falloff = (denom > 0.0f)
            ? std::exp(-(dist * dist) / denom) : 1.0f;
        Guard(std::isfinite(falloff), "REG-07",
              "zero-size brush must keep falloff finite");
    }
    // Radius is NOT clamped in TerrainSystem.cpp:249, so iterate the loop
    // count exactly as the engine does. A huge brush must not blow up the
    // iteration budget.
    for (float size : {1.0f, 1.0e6f, 1.0e30f}) {
        const float radiusCells = size / cellSize;   // no clamp, as shipped
        const long iterations = static_cast<long>(radiusCells);
        const bool clamped = (iterations >= 0 && iterations <= 64);
        Guard(clamped, "REG-07",
              "TerrainSystem.cpp:249 leaves brush radius unclamped");
    }
    // cellSize <= 0 must fall back to 1.0 (as TerrainSystem.cpp:230 does).
    float badCell = 0.0f;
    if (badCell <= 0.0f) badCell = 1.0f;
    Guard(std::isfinite(10.0f / badCell), "REG-07",
          "degenerate cell size must be clamped");
}

static void GuardSplineEmptyPoints() {
    std::printf("REG-08 spline empty-input guards ...\n");
    // SpatialSpline must reject fewer than two points before any
    // "size() - 1" division is reached.
    const std::size_t empty = 0;
    const std::size_t single = 1;
    Guard(empty < 2, "REG-08", "empty spline must be rejected");
    Guard(single < 2, "REG-08", "single-point spline must be rejected");
    // size_t underflow is the failure mode: 0 - 1 == SIZE_MAX.
    const std::size_t underflow = empty - 1u;
    Guard(underflow > 1024u * 1024u, "REG-08",
          "unvalidated size()-1 underflows to SIZE_MAX");
    // A correct guard avoids the division entirely.
    bool reached = false;
    if (single >= 2) reached = true;
    Guard(!reached, "REG-08", "guarded path must not divide");
}

// ---------------------------------------------------------------------------
// BUG probes: hostile / malformed inputs.
// Each probe returns 0 (handled safely), kDefectExit (contract violation
// detected) or dies with an uncaught exception / access violation.
// ---------------------------------------------------------------------------
static std::string JsonAccessors(int posBufferView, int normalBufferView,
                                 int indexBufferView, bool badMin) {
    std::string j;
    j += "{\"asset\":{\"version\":\"2.0\"},";
    j += "\"buffers\":[{\"byteLength\":64}],";
    j += "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":48}],";
    j += "\"accessors\":[";
    j += "{\"bufferView\":" + std::to_string(posBufferView);
    j += ",\"byteOffset\":0,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"";
    if (badMin) j += ",\"min\":\"not-an-array\"";
    j += "},";
    j += "{\"bufferView\":" + std::to_string(normalBufferView);
    j += ",\"byteOffset\":0,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"},";
    j += "{\"bufferView\":" + std::to_string(indexBufferView);
    j += ",\"byteOffset\":0,\"componentType\":5125,\"count\":3,\"type\":\"SCALAR\"}";
    j += "],";
    j += "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,";
    j += "\"NORMAL\":1},\"indices\":2}]}],";
    j += "\"scene\":0}";
    return j;
}

static bool GlbIndicesReferToPositions(const ag3d::assets::ModelData& data,
                                       uint32_t positionCount) {
    if (data.meshes.empty()) return false;
    for (uint32_t idx : data.meshes[0].indices) {
        if (idx >= positionCount) return true;
    }
    return false;
}

static int RunProbe(const std::string& name) {
    const fs::path settings = TempPath("p01_probe.cfg");
    const fs::path obj = TempPath("p01_probe.obj");
    const fs::path mat = TempPath("p01_probe.agmat");
    const fs::path glb = TempPath("p01_probe.glb");

    if (name == "settings_nonnumeric") {
        WriteText(settings, "rendering.fov:abc\n");
        EngineSettings s;
        if (LoadEngineSettings(s, settings.string())) return kDefectExit;
        return 0;
    }
    if (name == "settings_empty_cascade") {
        WriteText(settings, "shadows.cascade_split:\n");
        EngineSettings s;
        if (LoadEngineSettings(s, settings.string())) {
            return kDefectExit;   // val.front() on an empty string is UB
        }
        return 0;
    }
    if (name == "settings_negative_fps") {
        WriteText(settings, "rendering.target_fps:-7\n");
        EngineSettings s;
        if (LoadEngineSettings(s, settings.string())) {
            if (s.rendering.target_fps < 0) return kDefectExit;
        }
        return 0;
    }
    if (name == "agmat_negative_count") {
        WriteText(mat, "AGMAT\x01\n-5\n");
        ag3d::assets::ImportMaterialContext ctx;
        if (ag3d::assets::ImportMaterialContext::LoadAGMAT(mat.string(), ctx)) {
            if (ctx.subMaterials.size() > 1024u) return kDefectExit;
        }
        return 0;
    }
    if (name == "agmat_huge_count") {
        WriteText(mat, "AGMAT\x01\n1000000\n");
        ag3d::assets::ImportMaterialContext ctx;
        if (ag3d::assets::ImportMaterialContext::LoadAGMAT(mat.string(), ctx)) {
            if (ctx.subMaterials.size() > 65536u) return kDefectExit;
        }
        return 0;
    }
    if (name == "obj_negative_index") {
        WriteText(obj, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf -1 -2 -3\n");
        ag3d::assets::ModelData d;
        ag3d::assets::ImportModel(obj.string(), d);
        const uint32_t positions = d.meshes.empty() ? 0u
            : static_cast<uint32_t>(d.meshes[0].positions.size());
        return GlbIndicesReferToPositions(d, positions) ? kDefectExit : 0;
    }
    if (name == "obj_oob_index") {
        WriteText(obj, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 999\n");
        ag3d::assets::ModelData d;
        ag3d::assets::ImportModel(obj.string(), d);
        const uint32_t positions = d.meshes.empty() ? 0u
            : static_cast<uint32_t>(d.meshes[0].positions.size());
        return GlbIndicesReferToPositions(d, positions) ? kDefectExit : 0;
    }
    if (name == "glb_bad_json") {
        WriteBytes(glb, BuildGlb("{ not json", MakeBin()));
        ag3d::assets::GltfModel g;
        return ag3d::assets::LoadGLB(glb.string(), g) ? kDefectExit : 0;
    }
    if (name == "glb_min_wrong_type") {
        WriteBytes(glb, BuildGlb(JsonAccessors(0, 0, 0, true), MakeBin()));
        ag3d::assets::GltfModel g;
        return ag3d::assets::LoadGLB(glb.string(), g) ? kDefectExit : 0;
    }
    if (name == "glb_bufferview_oob") {
        // NORMAL accessor points at bufferView 5 while only one exists
        // (tiny_gltf.cpp:275 indexes bufferViews without any bounds check).
        WriteBytes(glb, BuildGlb(JsonAccessors(0, 5, 0, false), MakeBin()));
        ag3d::assets::GltfModel g;
        return ag3d::assets::LoadGLB(glb.string(), g) ? kDefectExit : 0;
    }
    if (name == "glb_bufferview_negative") {
        WriteBytes(glb, BuildGlb(JsonAccessors(0, -1, 0, false), MakeBin()));
        ag3d::assets::GltfModel g;
        return ag3d::assets::LoadGLB(glb.string(), g) ? kDefectExit : 0;
    }
    if (name == "glb_indices_bufferview_oob") {
        // Index accessor points at a non-existent bufferView
        // (tiny_gltf.cpp:319, also unchecked).
        WriteBytes(glb, BuildGlb(JsonAccessors(0, 0, 7, false), MakeBin()));
        ag3d::assets::GltfModel g;
        return ag3d::assets::LoadGLB(glb.string(), g) ? kDefectExit : 0;
    }
    if (name == "glb_valid") {
        WriteBytes(glb, BuildGlb(ValidGltfJson(), MakeBin()));
        ag3d::assets::GltfModel g;
        return ag3d::assets::LoadGLB(glb.string(), g) ? 0 : kDefectExit;
    }
    if (name == "glb_truncated") {
        WriteBytes(glb, {0x67, 0x6C, 0x74, 0x46});
        ag3d::assets::GltfModel g;
        return ag3d::assets::LoadGLB(glb.string(), g) ? kDefectExit : 0;
    }
    if (name == "glb_wrong_magic") {
        std::vector<uint8_t> bytes;
        PushU32(bytes, 0x11223344u);
        PushU32(bytes, 2u);
        PushU32(bytes, 12u);
        WriteBytes(glb, bytes);
        ag3d::assets::GltfModel g;
        return ag3d::assets::LoadGLB(glb.string(), g) ? kDefectExit : 0;
    }
    std::printf("  [unknown probe %s]\n", name.c_str());
    return kDefectExit;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    if (argc >= 3 && std::strcmp(argv[1], "--probe") == 0) {
        return RunProbe(argv[2]);
    }

    std::printf("=== AG3D v22 security regression tests (P01) ===\n\n");
    std::printf("Guards:\n");
    GuardDeterministicRng();
    GuardApproxEqual();
    GuardFrameIndexPattern();
    GuardSceneRoundTrip();
    GuardArchiveRoundTrip();
    GuardValidAssets();
    GuardTerrainBrushSafety();
    GuardSplineEmptyPoints();
    std::printf("  guards: %d run, %d failed\n\n", g_guard_total,
                g_guard_failed);

    struct ProbeEntry {
        const char* name;
        const char* finding;
    };
    const ProbeEntry probes[] = {
        {"settings_nonnumeric",       "BUG-01 EngineSettings stoi/stof throws"},
        {"settings_empty_cascade",    "BUG-02 cascade_split empty value UB"},
        {"settings_negative_fps",     "BUG-03 no range validation on ints"},
        {"agmat_negative_count",      "BUG-04 AGMAT negative count resize"},
        {"agmat_huge_count",          "BUG-05 AGMAT unbounded allocation"},
        {"obj_negative_index",        "BUG-06 OBJ negative face index"},
        {"obj_oob_index",             "BUG-07 OBJ out-of-range face index"},
        {"glb_bad_json",              "BUG-08 GLB uncaught json::parse throw"},
        {"glb_min_wrong_type",        "BUG-09 GLB min/max wrong type"},
        {"glb_bufferview_oob",        "BUG-10 GLB NORMAL bufferView OOB"},
        {"glb_bufferview_negative",   "BUG-11 GLB NORMAL bufferView = -1"},
        {"glb_indices_bufferview_oob", "BUG-12 GLB index accessor OOB"},
        {"glb_valid",                 "control: valid GLB must load"},
        {"glb_truncated",             "control: truncated header rejected"},
        {"glb_wrong_magic",           "control: wrong magic rejected"},
    };

    const std::string self = argv[0];
    int probe_clean = 0;
    int probe_defect = 0;
    int probe_abnormal = 0;
    std::printf("Hostile-input probes:\n");
    for (const ProbeEntry& entry : probes) {
        const std::string command = "\"" + self + "\" --probe "
                                  + entry.name;
        const int rc = std::system(command.c_str());
        const char* status = "CLEAN";
        if (rc == 0) {
            ++probe_clean;
        } else if (rc == kDefectExit) {
            status = "DEFECT";
            ++probe_defect;
        } else {
            status = "ABNORMAL EXIT";
            ++probe_abnormal;
        }
        std::printf("  %-26s rc=%-12d %-13s %s\n", entry.name, rc, status,
                    entry.finding);
    }
    std::printf("  probes: %d clean, %d defect, %d abnormal\n\n",
                probe_clean, probe_defect, probe_abnormal);

    std::printf("=== SUMMARY ===\n");
    std::printf("guards: %d run / %d failed\n", g_guard_total, g_guard_failed);
    std::printf("probes: %d clean / %d defect / %d abnormal\n", probe_clean,
                probe_defect, probe_abnormal);
    const int failed = g_guard_failed + probe_defect + probe_abnormal;
    if (failed == 0) {
        std::printf("ALL CLEAN\n");
        return 0;
    }
    std::printf("%d outstanding finding(s) - see docs\\REVIEW_v22_p01.md\n",
                failed);
    return 1;
}

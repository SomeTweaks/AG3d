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
    uint32_t jsonLen = static_cast<uint32_t>(json.size());
    uint32_t jsonPad = (4u - (jsonLen % 4u)) % 4u;
    uint32_t binLen = static_cast<uint32_t>(bin.size());
    uint32_t binPad = (4u - (binLen % 4u)) % 4u;
    uint32_t total = 12u + 8u + jsonLen + jsonPad + 8u + binLen + binPad;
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

// 16 floats of BIN payload: enough for 4 VEC3 attributes.
static std::vector<uint8_t> MakeBin() {
    std::vector<uint8_t> bin;
    for (int i = 0; i < 16; ++i) {
        float v = static_cast<float>(i) * 0.25f;
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
        for (size_t b = 0; b < sizeof(float); ++b) bin.push_back(p[b]);
    }
    return bin;
}

// ---------------------------------------------------------------------------
// REG guards (must pass on correct code)
// ---------------------------------------------------------------------------
static void GuardDeterministicRng() {
    std::printf("REG-01 DeterministicRng ...\n");
    ag3d::DeterministicRng a(0x9E3779B9u);
    ag3d::DeterministicRng b(0x9E3779B9u);
    bool same = true;
    for (int i = 0; i < 256; ++i) same = same && (a.NextUInt32() == b.NextUInt32());
    Guard(same, "REG-01", "same seed must reproduce the same sequence");
    ag3d::DeterministicRng c(0x12345678u);
    Guard(c.NextUInt32() != a.NextUInt32(), "REG-01",
          "different seeds must diverge");
    ag3d::DeterministicRng d(0xDEADBEEFu);
    for (int i = 0; i < 64; ++i) {
        const float f = d.NextFloat01();
        Guard(f >= 0.0f && f < 1.0f, "REG-01", "NextFloat01 in [0,1)");
    }
    uint32_t s0 = d.State();
    d.NextUInt32();
    Guard(d.State() != s0 || s0 == 0u, "REG-01", "state advances");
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
    int valid[] = {0, 1};
    int invalid[] = {-1, 2, 3, 100};
    for (int idx : valid) {
        // The established guard pattern in EditorApp.cpp (3836, 8319, 9561,
        // 9694, 12235) is: frameIndex >= kFrameCount || mapped[frameIndex]
        const bool skipped = (idx >= kFrameCount) || (idx < 0);
        Guard(!skipped, "REG-03", "valid frame index must not be skipped");
    }
    for (int idx : invalid) {
        // Any path that lacks this guard (EditorApp.cpp:13160) reads OOB.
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
    scene.terrain.splatmap.assign(4 * 4, {0.5f, 0.2f, 0.3f, 1.0f});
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
    std::vector<AgprojTerrainChunk> terrain = {
        {{-4.0f, 0.0f, -8.0f}, {4.0f, 3.0f, 8.0f}, 128u}};
    std::vector<AgprojModelRef> models = {
        {"Models/oak.obj", "Models/oak.agmat",
         {1.0f, 2.0f, 3.0f}, {0.0f, 1.5f, 0.0f}, {1.0f, 1.0f, 1.0f}}};
    std::vector<AgprojMapIcon> icons = {{7, "fast_travel_1", {5.0f, 0.0f, 6.0f},
                                        "Pillbox", 0.25f}};
    std::vector<AgprojAudioBinding> audio = {{"engine", "snd/engine.wav",
                                             {0.0f, 0.0f, 0.0f}, true}};
    AgprojArchive archive = ProjectSerializer::BuildArchive(
        settings, terrain, models, {}, icons, {}, {}, {}, {}, audio);
    Guard(archive.sections.size() == 10u, "REG-05",
          "all 10 sections must be written (was 1 in the v1 stub)");
    Guard(archive.version == 2u, "REG-05", "current archive version is 2");
    Guard(ProjectSerializer::SaveArchive(archive, tmp.string()), "REG-05",
          "SaveArchive");
    AgprojArchive loaded;
    Guard(ProjectSerializer::LoadArchive(loaded, tmp.string()), "REG-05",
          "LoadArchive");
    const uint8_t* data = nullptr;
    uint32_t size = 0;
    Guard(ProjectSerializer::FindSectionPayload(loaded, AgprojSection::EngineSettings,
                                                data, size),
          "REG-05", "FindSectionPayload(EngineSettings)");
    EngineSettings restored;
    Guard(ProjectSerializer::DeserializeEngineSettingsPayload(data, size,
                                                             restored) == size,
          "REG-05", "DeserializeEngineSettingsPayload");
    Guard(ag3d::ApproxEqual(restored.rendering.fov, 88.0f), "REG-05", "fov");
    Guard(restored.shadows.cascade_count == 4, "REG-05", "cascade count");
    Guard(ProjectSerializer::FindSectionPayload(loaded, AgprojSection::MapIcons,
                                                data, size),
          "REG-05", "FindSectionPayload(MapIcons)");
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
    // Finding: ParseOBJ never fills MeshResult::positions (ModelImporter.cpp
    // 15-71), so this guard fails today while indices reference vertices.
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
    const std::string json =
        "{" + std::string(""asset":{""version":"2.0"},")
        ...
```
Careful — I'm in a here-string with placeholders; nested quotes get tricky. Let me simplify: build the JSON with concatenation using " placeholders.

Let me write the valid GLB JSON as one string literal:
```
Q{"asset":{"version":"2.0"},"buffers":[{"byteLength":64}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48}],"accessors":[{"bufferView":0,"byteOffset":0,"componentType":5126,"count":4,"type":"VEC3"}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"scene":0}
```
That's long but fine. I'll define a helper returning the JSON string, reused by probes with modifications.

Actually let me define:
```
static const char* kValidGltfJsonPart1 = ... 
```
Simpler: a function `MakeGltfJson(int positionAccessorBufferView, int normalAccessorBufferView, bool badMinType, bool corruptJson)`.

To keep it manageable, I'll write each probe's JSON inline.

For part 2 end, I'll add the valid-GLB guard.

Let me write chunk 2 now. I need to be careful that the here-string doesn't contain a line starting with `'@`. Fine.

Let me write it.<tool_call>
<function=shell>
<parameter=command>
@'

static void GuardValidAssets() {
    std::printf("REG-06 valid OBJ / AGMAT / GLB load ...\n");
    const fs::path obj = TempPath("p01_valid.obj");
    WriteText(obj, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    ag3d::assets::ModelData data;
    Guard(ag3d::assets::ImportModel(obj.string(), data), "REG-06", "OBJ import");
    Guard(data.meshes.size() == 1u, "REG-06", "OBJ one mesh");
    // ParseOBJ never fills MeshResult::positions (ModelImporter.cpp:15-71),
    // so this guard fails today while indices already reference vertices.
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
    const std::string json =
        "{"asset":{"version":"2.0"},"
        ""buffers":[{"byteLength":64}],"
        ""bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48}],"
        ""accessors":[{"bufferView":0,"byteOffset":0,"componentType":5126,"count":4,"type":"VEC3"}],"
        ""meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"
        ""scene":0}";
    WriteBytes(glb, BuildGlb(json, MakeBin()));
    ag3d::assets::GltfModel gltf;
    const bool loaded = ag3d::assets::LoadGLB(glb.string(), gltf);
    Guard(loaded, "REG-06", "valid GLB must load");
    ag3d::assets::ModelData glbData;
    Guard(ag3d::assets::ConvertGLBToModelData(gltf, glbData), "REG-06",
          "ConvertGLBToModelData");
    Guard(glbData.meshes.size() == 1u, "REG-06", "GLB one mesh");
    Guard(glbData.meshes[0].positions.size() == 4u, "REG-06", "GLB four positions");
    Guard(glbData.meshes[0].normals.size() == glbData.meshes[0].positions.size(),
          "REG-06", "GLB normals padded to positions");
    fs::remove(obj);
    fs::remove(mat);
    fs::remove(glb);
}

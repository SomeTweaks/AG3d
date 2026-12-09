// v22r_c14_tests.cpp - AG3D v22r C14 asset/importer regression tests (NEW file).
//
// Scope (audit C14 round): textureManager.h, src/Assets/ModelImporter.*,
// ModelHierarchy.* (WARP device), ProjectSerializer, SceneSerializer AGPAK
// primitives, OpenWorldProject loader.
//
// Conventions follow the repo test style (own main(), Require/Check, temp
// files under std::filesystem::temp_directory_path(), no test framework).
//
// Self-contained translation unit: the needed .cpp files are #included
// (same pattern as SceneSerializer_tests.cpp, which includes
// ProjectSerializer.cpp). MSVC link libs are pulled via #pragma comment.
//
// Expected-failure policy: checks guarded by CheckKnown are "documenting"
// tests - they assert the DESIRED behavior and print KNOWN-ISSUE when they
// fail, so the suite still exits 0 while making each unfixed defect visible
// in the log (see docs/REVIEW_v22_c14.md and docs/TESTS_v22.md).

#include "src/Core/SceneSerializer.h"
#include "src/Core/ProjectSerializer/ProjectSerializer.cpp"
#include "src/Core/SceneSerializer.cpp"
#include "OpenWorldProject.cpp"
// C14-M6 (confirmed): src/Assets/ModelImporter.h:3 includes
// "../../Core/Math/AGMath.h", which resolves to AG3dC++/Core/Math/AGMath.h -
// a path that does not exist in the repo. The module cannot compile in-tree
// (it is not referenced by CMakeLists.txt either). Its tests are opt-in:
#if defined(AG3D_C14_ENABLE_MODELIMPORTER)
#include "src/Assets/ModelImporter.cpp"
#endif // AG3D_C14_ENABLE_MODELIMPORTER
#include "ModelHierarchy.cpp"
#include "textureManager.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_knownIssueFailures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

// Documents a defect that is still open: a failure here is expected until the
// fix lands, so it is counted separately and logged as KNOWN-ISSUE.
void CheckKnown(bool condition, const char* issueId, const char* message) {
    if (!condition) {
        std::cerr << "KNOWN-ISSUE (expected failure until fixed) " << issueId
                  << ": " << message << '\n';
        ++g_knownIssueFailures;
    }
}

void Require(bool condition) {
    if (!condition) {
        std::cerr << "FATAL: hard requirement failed\n";
        std::abort();
    }
}

// Reads a file into bytes (kept separate so corruption tests do not depend on
// SceneSerializer's internal ReadFile).
bool ReadArchiveBytes(const std::string& path, std::vector<uint8_t>& bytes) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) return false;
    const std::streamoff length = file.tellg();
    if (length < 0) return false;
    bytes.resize(static_cast<size_t>(length));
    file.seekg(0);
    if (!bytes.empty()) {
        file.read(reinterpret_cast<char*>(bytes.data()), length);
        if (!file.good()) return false;
    }
    return true;
}

const std::filesystem::path TempDir() {
    return std::filesystem::temp_directory_path() / "ag3d_v22r_c14_tests";
}

bool WriteTextFile(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) return false;
    file << text;
    file.flush();
    return file.good();
}

// ---------------------------------------------------------------------------
// 1) textureManager.h - device-free API contracts.
// ---------------------------------------------------------------------------
void TestTextureManagerContracts() {
    TextureManager manager; // No Init(): device/heap stay null.

    // Missing file must fall back to the (uninitialized) white index, not crash.
    const uint32_t failed = manager.LoadTexture("Z:/definitely/missing.png");
    Check(failed == 0, "LoadTexture miss should return the default white index");

    // Out-of-range handle request must return a null descriptor, not crash.
    const D3D12_GPU_DESCRIPTOR_HANDLE handle = manager.GetSrvGpuHandle(12345);
    Check(handle.ptr == 0, "GetSrvGpuHandle out-of-range without Init returns null");

    // CreateTextureFromRaw without a device / with bad dimensions must throw.
    const uint8_t pixel[4] = {255, 255, 255, 255};
    bool threw = false;
    try {
        static_cast<void>(manager.CreateTextureFromRaw("no-device", pixel, 1, 1, 4));
    } catch (const std::exception&) {
        threw = true;
    }
    Check(threw, "CreateTextureFromRaw without a device must throw");

    threw = false;
    try {
        const uint8_t rgba16[16] = {};
        static_cast<void>(manager.CreateTextureFromRaw("bad-channels", rgba16, 2, 2, 3));
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw, "CreateTextureFromRaw must reject non-RGBA channel counts");

    threw = false;
    try {
        static_cast<void>(manager.CreateTextureFromRaw("bad-dims", pixel, 0, 1, 4));
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw, "CreateTextureFromRaw must reject non-positive dimensions");

    // KNOWN-ISSUE C14-A3/A4: STB_IMAGE_IMPLEMENTATION lives in a header (ODR)
    // and upload heaps are never released after CommitUploadCommands (leak).
    std::cout << "note: C14-A3/A4 (ODR stb in header, upload-heap leak) require source fixes;"
              << " see docs/REVIEW_v22_c14.md\n";
}

// ---------------------------------------------------------------------------
// 2) src/Assets/ModelImporter.cpp - OBJ/AGMAT hostile inputs.
// ---------------------------------------------------------------------------
#if defined(AG3D_C14_ENABLE_MODELIMPORTER)
void TestModelImporterHostiles() {
    const auto dir = TempDir();
    std::filesystem::create_directories(dir);

    // Baseline: a minimal valid OBJ must import with positions AND indices.
    {
        const auto path = dir / "valid.obj";
        Require(WriteTextFile(path, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"));
        ag3d::assets::ModelData data;
        Check(ag3d::assets::ImportModel(path.string(), data),
              "valid minimal OBJ should import");
        if (!data.meshes.empty()) {
            const auto& mesh = data.meshes.front();
            CheckKnown(!mesh.positions.empty(), "C14-A1",
                       "OBJ import must fill mesh.positions (parser discards verts)");
            bool inBounds = true;
            for (const uint32_t index : mesh.indices) {
                if (index >= mesh.positions.size()) inBounds = false;
            }
            CheckKnown(inBounds, "C14-M1",
                       "OBJ face indices must stay inside the vertex count");
        }
    }

    // Hostile: 0-based face index (OBJ indices are 1-based).
    {
        const auto path = dir / "face_zero.obj";
        Require(WriteTextFile(path, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 0 1 2\n"));
        ag3d::assets::ModelData data;
        static_cast<void>(ag3d::assets::ImportModel(path.string(), data));
        bool inBounds = false;
        if (!data.meshes.empty()) {
            inBounds = true;
            for (const uint32_t index : data.meshes.front().indices) {
                if (index >= data.meshes.front().positions.size()) inBounds = false;
            }
        }
        CheckKnown(inBounds, "C14-M1",
                   "f 0 1 2 must be rejected (0xFFFFFFFF wrap today)");
    }

    // Hostile: out-of-range face index.
    {
        const auto path = dir / "face_oob.obj";
        Require(WriteTextFile(path,
            "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 999999 999999 999999\n"));
        ag3d::assets::ModelData data;
        static_cast<void>(ag3d::assets::ImportModel(path.string(), data));
        bool inBounds = false;
        if (!data.meshes.empty()) {
            inBounds = true;
            for (const uint32_t index : data.meshes.front().indices) {
                if (index >= data.meshes.front().positions.size()) inBounds = false;
            }
        }
        CheckKnown(inBounds, "C14-M1",
                   "f 999999 must be rejected (OOB index today)");
    }

    // Documented grammar: textured faces (v/vt/vn) must parse.
    {
        const auto path = dir / "face_vt.obj";
        Require(WriteTextFile(path,
            "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\n"
            "vn 0 0 1\nvn 0 0 1\nvn 0 0 1\nf 1/1/1 2/2/2 3/3/3\n"));
        ag3d::assets::ModelData data;
        static_cast<void>(ag3d::assets::ImportModel(path.string(), data));
        const bool hasIndices =
            !data.meshes.empty() && !data.meshes.front().indices.empty();
        CheckKnown(hasIndices, "C14-A2",
                   "v/vt/vn faces must be parsed (silently dropped today)");
    }

    // Hostile AGMAT: negative and oversized material counts must be rejected.
    const std::string agmatMagic = std::string("AGMAT\x01", 6) + "\n";
    {
        const auto badNeg = dir / "agmat_neg.agmat";
        Require(WriteTextFile(badNeg, agmatMagic + "-2147483648\n"));
        ag3d::assets::ImportMaterialContext ctx;
        bool cleanReject = false;
        try {
            cleanReject = !ag3d::assets::ImportMaterialContext::LoadAGMAT(
                badNeg.string(), ctx);
        } catch (const std::exception&) {
            cleanReject = false;
        }
        CheckKnown(cleanReject, "C14-M3",
                   "AGMAT negative count must be rejected without throwing");

        const auto badHuge = dir / "agmat_huge.agmat";
        Require(WriteTextFile(badHuge, agmatMagic + "2000000000\n"));
        ag3d::assets::ImportMaterialContext ctx2;
        cleanReject = false;
        try {
            cleanReject = !ag3d::assets::ImportMaterialContext::LoadAGMAT(
                badHuge.string(), ctx2);
        } catch (const std::exception&) {
            cleanReject = false;
        }
        CheckKnown(cleanReject, "C14-M3",
                   "AGMAT oversized count must be rejected without throwing");
    }

    // Empty OBJ must not report success.
    {
        const auto path = dir / "empty.obj";
        Require(WriteTextFile(path, "# only a comment\n"));
        ag3d::assets::ModelData data;
        CheckKnown(!ag3d::assets::ImportModel(path.string(), data), "C14-M7",
                   "comment-only OBJ must not import as an empty success");
    }
}

// ---------------------------------------------------------------------------
#endif // AG3D_C14_ENABLE_MODELIMPORTER

// 3) ModelHierarchy.cpp - the editor OBJ importer (WARP device).
// ---------------------------------------------------------------------------
ID3D12Device* CreateWarpDevice() {
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    IDXGIAdapter* adapter = nullptr;
    if (FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))) {
        factory->Release();
        return nullptr;
    }
    ID3D12Device* device = nullptr;
    if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0,
                                 IID_PPV_ARGS(&device)))) {
        adapter->Release();
        factory->Release();
        return nullptr;
    }
    adapter->Release();
    factory->Release();
    return device;
}

void TestModelHierarchyParser() {
    ID3D12Device* device = CreateWarpDevice();
    if (device == nullptr) {
        std::cerr << "SKIP: WARP device unavailable; ModelHierarchy tests skipped\n";
        return;
    }

    const auto dir = TempDir();
    std::filesystem::create_directories(dir);

    // Valid quad-pair OBJ loads and produces a submesh.
    {
        const auto path = dir / "cube.obj";
        Require(WriteTextFile(path,
            "v -1 -1 0\nv 1 -1 0\nv 1 1 0\nv -1 1 0\nf 1 2 3\nf 1 3 4\n"));
        ModelHierarchy model;
        Check(model.LoadFromFile(device, path.string()),
              "valid OBJ should load through ModelHierarchy");
        Check(!model.subMeshes.empty(), "valid OBJ should create a submesh");
        model.Release();
    }

    // 0-based face index must be rejected (this parser validates).
    {
        const auto path = dir / "mh_face_zero.obj";
        Require(WriteTextFile(path, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 0 1 2\n"));
        ModelHierarchy model;
        Check(!model.LoadFromFile(device, path.string()),
              "f 0 1 2 must be rejected by ModelHierarchy");
    }

    // Out-of-range face index must be rejected.
    {
        const auto path = dir / "mh_face_oob.obj";
        Require(WriteTextFile(path, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 99\n"));
        ModelHierarchy model;
        Check(!model.LoadFromFile(device, path.string()),
              "out-of-range face index must be rejected by ModelHierarchy");
    }

    // KNOWN-ISSUE C14-A6: a malformed vertex line currently pushes a silent
    // {0,0,0} vertex instead of failing the load.
    {
        const auto path = dir / "mh_bad_vertex.obj";
        Require(WriteTextFile(path,
            "v abc def ghi\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"));
        ModelHierarchy model;
        CheckKnown(!model.LoadFromFile(device, path.string()), "C14-A6",
                   "malformed 'v' line must fail the load (injects {0,0,0} today)");
    }

    device->Release();
}

// ---------------------------------------------------------------------------
// 4) ProjectSerializer - archive hardening.
// ---------------------------------------------------------------------------
void TestProjectSerializerHardening() {
    using namespace ProjectSerializer;
    const auto dir = TempDir();
    std::filesystem::create_directories(dir);
    const auto path = dir / "roundtrip.agproj";

    EngineSettings settings = DefaultEngineSettings();
    std::vector<AgprojModelRef> models;
    models.push_back({"Models/oak.obj", "Models/oak.agmat",
                      {1.0f, 2.0f, 3.0f}, {0.0f, 1.5f, 0.0f},
                      {1.0f, 1.0f, 1.0f}});
    const AgprojArchive archive = BuildArchive(settings, {}, models, {}, {}, {},
                                               {}, {}, {}, {});
    Require(SaveArchive(archive, path.string()));
    AgprojArchive loaded;
    Require(LoadArchive(loaded, path.string()));
    AgprojProjectData parsed;
    Require(ExtractArchiveSections(loaded, parsed));
    Check(parsed.model_refs.size() == 1 &&
              parsed.model_refs[0].model_path == "Models/oak.obj",
          "baseline .agproj round-trip must preserve model refs");

    // Corrupt section size (beyond payload) must be rejected.
    {
        std::vector<uint8_t> bytes;
        Require(ReadArchiveBytes(path.string(), bytes));
        if (bytes.size() >= 74) {
            // Layout: magic(4) version(4) count(4); section table entries of
            // 12 bytes each start at 12: section(4) offset(4) size(4). The
            // first entry's size field sits at 12 + 8 = 20.
            const uint32_t huge = 0xFFFFFFF0u;
            std::memcpy(bytes.data() + 20, &huge, sizeof(huge));
            const auto corrupt = dir / "corrupt_section.agproj";
            std::ofstream out(corrupt, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
            out.close();
            AgprojArchive rejected;
            Check(!LoadArchive(rejected, corrupt.string()),
                  "section size beyond payload must be rejected");
        }
    }

    // KNOWN-ISSUE C14-A9: non-finite floats are accepted by every section
    // (SceneSerializer rejects them; ProjectSerializer must match).
    {
        std::vector<AgprojModelRef> nanModels;
        const float nan = std::numeric_limits<float>::quiet_NaN();
        nanModels.push_back({"m", "m", {nan, 0.0f, 0.0f}, {}, {}});
        const AgprojArchive nanArchive =
            BuildArchive(settings, {}, nanModels, {}, {}, {}, {}, {}, {}, {});
        Require(SaveArchive(nanArchive, path.string()));
        AgprojArchive nanLoaded;
        Require(LoadArchive(nanLoaded, path.string()));
        AgprojProjectData nanParsed;
        const bool accepted = ExtractArchiveSections(nanLoaded, nanParsed) &&
                              !nanParsed.model_refs.empty();
        CheckKnown(!accepted, "C14-A9",
                   "NaN positions must be rejected (SceneSerializer precedent)");
    }

    // KNOWN-ISSUE C14-A9b: writer accepts strings the reader rejects (>1 MiB).
    {
        std::string hugePath(2u * 1024u * 1024u, 'a');
        std::vector<AgprojModelRef> bigModels;
        bigModels.push_back({hugePath, "", {}, {}, {}});
        const AgprojArchive bigArchive =
            BuildArchive(settings, {}, bigModels, {}, {}, {}, {}, {}, {}, {});
        Require(SaveArchive(bigArchive, path.string()));
        AgprojArchive bigLoaded;
        const bool loadOk = LoadArchive(bigLoaded, path.string());
        AgprojProjectData bigParsed;
        const bool extractOk = loadOk &&
                               ExtractArchiveSections(bigLoaded, bigParsed) &&
                               !bigParsed.model_refs.empty();
        CheckKnown(extractOk, "C14-A9b",
                   "write/load string-length rules must be symmetric (>1MiB path)");
    }
}

// ---------------------------------------------------------------------------
// 5) SceneSerializer AGPAK primitives - hostile payloads must be rejected.
// ---------------------------------------------------------------------------
void TestAgpakHostiles() {
    std::string error;

    // rowPitch below width*bpp must be rejected.
    {
        ag3d::core::TextureAssetBuffer texture;
        texture.width = 4;
        texture.height = 4;
        texture.bytesPerPixel = 4;
        texture.pixelFormat = 28;
        texture.rowPitch = 8; // too small: needs >= 16
        texture.pixels.assign(64, 0x5A);
        std::vector<uint8_t> payload;
        Check(!ag3d::core::EncodeTextureAsset(texture, payload, error),
              "rowPitch < width*bpp must be rejected by EncodeTextureAsset");
    }

    // Truncated texture payload must be rejected.
    {
        ag3d::core::TextureAssetBuffer texture;
        texture.width = 2;
        texture.height = 2;
        texture.bytesPerPixel = 4;
        texture.pixelFormat = 28;
        texture.rowPitch = 8;
        texture.pixels = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
        std::vector<uint8_t> payload;
        Require(ag3d::core::EncodeTextureAsset(texture, payload, error));
        payload.resize(payload.size() - 4);
        ag3d::core::TextureAssetBuffer decoded;
        Check(!ag3d::core::DecodeTextureAsset(payload, decoded, error),
              "truncated texture payload must be rejected");
    }

    // Overlapping AGPAK entry ranges must be rejected.
    {
        const auto dir = TempDir();
        std::filesystem::create_directories(dir);
        const auto packagePath = dir / "overlap.AGPAK";
        std::vector<ag3d::core::AssetPackageEntry> entries = {
            {"a", ag3d::core::AssetEntryType::RawFile, {1, 2, 3, 4}},
            {"b", ag3d::core::AssetEntryType::RawFile, {5, 6, 7, 8}}};
        Require(ag3d::core::SaveAssetPackage(entries, packagePath, error));
        std::vector<uint8_t> bytes;
        Require(ReadArchiveBytes(packagePath.string(), bytes));
        // Layout: magic(8) version(4) count(4) dirSize(8); per directory entry:
        // type(4) nameLen(4) name(1) offset(8) size(8). Entry "a" record ends
        // at 24+25=49; entry "b" offset field sits at 49+4+4+1=58. Entry "a"
        // payload starts at 24 + dirSize(50) = 74.
        if (bytes.size() >= 74 + 8) {
            const size_t entryBOffsetField = 58;
            const uint64_t offsetA = 74;
            std::memcpy(bytes.data() + entryBOffsetField, &offsetA,
                        sizeof(offsetA));
            const auto overlapping = dir / "overlap_bad.AGPAK";
            std::ofstream out(overlapping, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
            out.close();
            std::vector<ag3d::core::AssetPackageEntry> loaded;
            Check(!ag3d::core::LoadAssetPackage(loaded, overlapping, error),
                  "overlapping AGPAK ranges must be rejected");
        }
    }
}

// ---------------------------------------------------------------------------
// 6) OpenWorldProject - hostile world files must be rejected.
// ---------------------------------------------------------------------------
void TestOpenWorldProjectHostiles() {
    const auto dir = TempDir();
    std::filesystem::create_directories(dir);
    std::string error;

    // Oversized placed-model count.
    {
        const auto path = dir / "huge_models.ag3dworld";
        Require(WriteTextFile(path,
            "AG3D_WORLD 8\nterrain_enabled 1\nterrain 64 10.0\n"
            "camera_position 0 0 0\ncamera_rotation 0 0\ncamera_controls 5 1\n"
            "model \"m.obj\"\nplaced_models 999999\n"));
        OpenWorldProjectData data;
        Check(!LoadOpenWorldProject(path.string(), data, error),
              "oversized placed_models count must be rejected");
    }

    // Non-finite camera.
    {
        const auto path = dir / "nan_camera.ag3dworld";
        Require(WriteTextFile(path,
            "AG3D_WORLD 8\nterrain_enabled 1\nterrain 64 10.0\n"
            "camera_position nan 0 0\ncamera_rotation 0 0\ncamera_controls 5 1\n"
            "model \"m.obj\"\nplaced_models 0\n"));
        OpenWorldProjectData data;
        Check(!LoadOpenWorldProject(path.string(), data, error),
              "NaN camera position must be rejected");
    }

    // Trailing garbage.
    {
        const auto path = dir / "trailing.ag3dworld";
        Require(WriteTextFile(path,
            "AG3D_WORLD 8\nterrain_enabled 1\nterrain 64 10.0\n"
            "camera_position 0 0 0\ncamera_rotation 0 0\ncamera_controls 5 1\n"
            "model \"m.obj\"\nplaced_models 0\nUNEXPECTED trailing tokens\n"));
        OpenWorldProjectData data;
        Check(!LoadOpenWorldProject(path.string(), data, error),
              "trailing data must be rejected");
    }

    // Valid file still loads.
    {
        const auto path = dir / "valid.ag3dworld";
        Require(WriteTextFile(path,
            "AG3D_WORLD 8\nterrain_enabled 1\nterrain 4 10.0\n"
            "camera_position 0 0 0\ncamera_rotation 0 0\ncamera_controls 5 1\n"
            "model \"m.obj\"\nplaced_models 0\nfoliage_instances 0\n"
            "water_sources 0\nterrain_vertices 0\nterrain_material \"a\" \"b\" 1\n"));
        OpenWorldProjectData data;
        Check(LoadOpenWorldProject(path.string(), data, error),
              "valid AG3D_WORLD file must load");
    }
}

} // namespace

int main() {
    std::filesystem::create_directories(TempDir());
    std::cout << "v22r_c14_tests: asset/importer regression suite\n";

    TestTextureManagerContracts();
#if defined(AG3D_C14_ENABLE_MODELIMPORTER)
    TestModelImporterHostiles();
#else
        std::cout << "note: ModelImporter tests disabled (C14-M6, broken include src/Assets/ModelImporter.h:3)\n";
#endif // AG3D_C14_ENABLE_MODELIMPORTER
    TestModelHierarchyParser();
    TestProjectSerializerHardening();
    TestAgpakHostiles();
    TestOpenWorldProjectHostiles();

    std::cout << "hard failures: " << g_failures << '\n';
    std::cout << "known-issue failures (documented in docs/REVIEW_v22_c14.md): "
              << g_knownIssueFailures << '\n';

    if (g_failures == 0) {
        std::cout << "All v22r_c14 hard checks passed.\n";
        return 0;
    }
    std::cerr << g_failures << " v22r_c14 test(s) failed.\n";
    return 1;
}

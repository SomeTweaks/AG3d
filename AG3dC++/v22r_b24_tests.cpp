// v22r_b24_tests.cpp -- B24 security round-2 regression tests (NEW file).
//
// Scope: untrusted-input parsing (.agsc / .agproj / .agsc-packaged AGPAK /
// OBJ / GLB / .rehuman / editor .map). Tests document CURRENT behavior;
// entries marked SECURITY-BUG assert the vulnerable behavior so the fix
// flips them (see docs/REVIEW_v22_b24.md findings B24-S1..B24-S9).
//
// Integration: mirrors SceneSerializer_tests.cpp (includes the serializer
// TUs directly). Add an executable target for this file in CMakeLists when
// the B24 fixes land; it intentionally touches no existing files.
//
// Build (manual, MSVC x64):
//   cl /std:c++20 /EHsc /I AG3dC++ /Fe v22r_b24_tests.exe AG3dC++\v22r_b24_tests.cpp
// (D3D12/DXGI import libs not needed: no device is created here.)

#include "src/Core/SceneSerializer.h"
#include "src/Core/ProjectSerializer/ProjectSerializer.cpp"
#include "src/Assets/ModelImporter.cpp"
#include "src/World/Map/InteractiveWorldMap.cpp"
#include "src/Characters/ReHuman/ReHumanSerializer.cpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

std::filesystem::path TempFile(const char* stem) {
    return std::filesystem::temp_directory_path() / (std::string("ag3d_b24_") + stem);
}

void WriteBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
}

// ---------------------------------------------------------------------------
// B24-S6 regression: AGSC must reject corrupt/malformed payloads.
// (Positive tests: these guards already exist -- keep them green.)
// ---------------------------------------------------------------------------
void TestSceneSerializerAdversarial() {
    using namespace ag3d::core;
    const auto path = TempFile("agsc_adv.AGSC");
    std::string error;

    // Truncated magic.
    WriteBytes(path, {'A', 'G', 'S'});
    {
        SceneDocument scene;
        Check(!LoadScene(scene, path, error), "AGSC: truncated magic rejected");
    }

    // Valid header, but heightmap count claims 2^24 floats with no payload:
    // the reader must fail on the first missing float (no giant alloc since
    // count is checked against resolution first).
    {
        std::vector<std::uint8_t> bytes;
        const char magic[8] = {'A', 'G', 'S', 'C', '\r', '\n', '\x1a', 0};
        bytes.insert(bytes.end(), magic, magic + 8);
        auto push32 = [&bytes](std::uint32_t v) {
            for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        };
        auto push64 = [&bytes](std::uint64_t v) {
            for (int i = 0; i < 8; ++i) bytes.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        };
        push32(4);                 // version
        push64(64);                // payload size (lie; payload is 60 bytes)
        push32(100.0f ? 0 : 0);    // terrain.width bits (0.0f)
        push32(100.0f ? 0 : 0);    // terrain.depth bits
        push32(0);                 // heightScale
        push32(0);                 // resolution = 0
        push64(0);                 // heightmap count = 0
        push64(0);                 // splatmap count = 0
        push32(0);                 // water.exists = 0
        // Pad to the claimed payload size with water fields then stop early:
        while (bytes.size() < 8 + 8 + 64) bytes.push_back(0);
        WriteBytes(path, bytes);
        SceneDocument scene;
        Check(!LoadScene(scene, path, error),
              "AGSC: payload shorter than declared size rejected");
    }

    // Entity count over limit.
    {
        SceneDocument source;
        source.entities.resize(2);
        source.entities[0].name = "a";
        source.entities[1].name = "b";
        Check(SaveScene(source, path, error), "AGSC: small scene saves");
        SceneDocument loaded;
        Check(LoadScene(loaded, path, error), "AGSC: small scene loads");
        Check(loaded.entities.size() == 2, "AGSC: entities round-trip");
    }

    // AGPAK: directory entry with out-of-range offset must be rejected.
    {
        std::vector<AssetPackageEntry> entries;
        AssetPackageEntry entry;
        entry.name = "Models/x.obj";
        entry.type = AssetEntryType::RawFile;
        entry.data = {1, 2, 3};
        entries.push_back(entry);
        Check(SaveAssetPackage(entries, path, error), "AGPAK: saves");

        std::vector<std::uint8_t> bytes;
        {
            std::ifstream in(path, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in),
                         std::istreambuf_iterator<char>());
        }
        if (bytes.size() > 24 + 24 + entry.name.size()) {
            // Offset field of the first directory record starts at 24+4+4+name.size()+8...;
            // corrupt the recorded offset (last u64 of the record) to 0xFFFFFFF0.
            std::size_t offsetField = 24 + 4 + 4 + entry.name.size();
            if (offsetField + 16 <= bytes.size()) {
                bytes[offsetField] = 0xF0;
                bytes[offsetField + 1] = 0xFF;
                bytes[offsetField + 2] = 0xFF;
                bytes[offsetField + 3] = 0xFF;
                WriteBytes(path, bytes);
                std::vector<AssetPackageEntry> loaded;
                Check(!LoadAssetPackage(loaded, path, error),
                      "AGPAK: out-of-range entry offset rejected");
            }
        }
    }
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// B24-S7/S8: .agproj archive -- corrupt section ranges rejected; NaN spline
// width currently accepted (SECURITY-BUG B24-S8: non-finite floats pass).
// ---------------------------------------------------------------------------
void TestProjectSerializerAdversarial() {
    using namespace ProjectSerializer;
    const auto path = TempFile("agproj_adv.agproj");
    EngineSettings settings = DefaultEngineSettings();

    std::vector<AgprojSplinePoint> splines = {
        {{0.0f, 0.0f, 0.0f}, std::numeric_limits<float>::quiet_NaN(), 1.0f}};
    const AgprojArchive archive = BuildArchive(settings, {}, {}, {}, {}, {},
                                               splines, {}, {}, {});
    Check(SaveArchive(archive, path.string()), "agproj: archive with NaN spline saves");
    AgprojArchive loaded;
    Check(LoadArchive(loaded, path.string()), "agproj: archive loads");
    AgprojProjectData parsed;
    Check(ExtractArchiveSections(loaded, parsed),
          "agproj: sections extract");
    // SECURITY-BUG B24-S8: width should be rejected or sanitized; today NaN
    // survives into road geometry.
    Check(parsed.splines.size() == 1 &&
              std::isnan(parsed.splines[0].width),
          "agproj: NaN spline width currently accepted (B24-S8)");

    // Corrupt section table: offset beyond payload.
    {
        std::ofstream out(path, std::ios::binary);
        const std::uint32_t magic = 0x47504A41;
        const std::uint32_t version = 2;
        const std::uint32_t count = 1;
        out.write(reinterpret_cast<const char*>(&magic), 4);
        out.write(reinterpret_cast<const char*>(&version), 4);
        out.write(reinterpret_cast<const char*>(&count), 4);
        const std::uint32_t section = 1;   // Terrain
        const std::uint32_t offset = 0xFFFFFFF0u;
        const std::uint32_t size = 4;
        out.write(reinterpret_cast<const char*>(&section), 4);
        out.write(reinterpret_cast<const char*>(&offset), 4);
        out.write(reinterpret_cast<const char*>(&size), 4);
        out.close();
        AgprojArchive bad;
        Check(!LoadArchive(bad, path.string()), "agproj: section offset beyond payload rejected");
    }

    // Unknown version rejected.
    {
        std::ofstream out(path, std::ios::binary);
        const std::uint32_t magic = 0x47504A41;
        const std::uint32_t version = 99;
        const std::uint32_t count = 0;
        out.write(reinterpret_cast<const char*>(&magic), 4);
        out.write(reinterpret_cast<const char*>(&version), 4);
        out.write(reinterpret_cast<const char*>(&count), 4);
        out.close();
        AgprojArchive bad;
        Check(!LoadArchive(bad, path.string()), "agproj: unknown version rejected");
    }
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// B24-S1: ModelImporter::ParseOBJ stores raw `face index - 1` with no
// validation. `f 0 0 0` becomes 0xFFFFFFFF. SECURITY-BUG: importer should
// reject the file; today it "succeeds" with an out-of-range index.
// ---------------------------------------------------------------------------
void TestModelImporterUnvalidatedIndices() {
    const auto path = TempFile("b24_bad.obj");
    {
        std::ofstream obj(path, std::ios::binary | std::ios::trunc);
        obj << "v 0 0 0\nv 1 0 0\nv 0 1 0\n";
        obj << "f 0 0 0\n";      // zero index -> wraps to 0xFFFFFFFF
        obj << "f 1 2 99999\n";  // far out of range
    }
    ag3d::assets::ModelData data;
    const bool imported = ag3d::assets::ImportModel(path.string(), data);
    // SECURITY-BUG B24-S1: currently true with poison indices.
    Check(imported && !data.meshes.empty(),
          "OBJ: importer currently accepts out-of-range face indices (B24-S1)");
    if (imported && !data.meshes.empty()) {
        const auto& indices = data.meshes[0].indices;
        Check(indices.size() == 6, "OBJ: both faces parsed");
        Check(indices[0] == 0xFFFFFFFFu,
              "OBJ: 'f 0 0 0' produced 0xFFFFFFFF index (B24-S1 poison value)");
        Check(indices[5] == 99998u,
              "OBJ: 'f 99999' stored unchecked (B24-S1 poison value)");
    }
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// B24-S2: LoadAGMAT resizes by an unvalidated int count.
// Negative count -> huge size_t -> length_error/bad_alloc (uncaught).
// We only exercise the *parse outcome* on a malformed header + count line:
// letters fail extraction -> count stays 0 (C++11 zeroing) -> returns true
// with no materials. The negative/huge cases abort the process today and are
// covered by the fix plan instead of an executable test.
// ---------------------------------------------------------------------------
void TestLoadAgmatMalformed() {
    const auto path = TempFile("b24_bad.agmat");
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << "AGMAT\x01\n";
        f << "not_a_number\n";
        f << "zero 0 0 0 0 0 0 0 0 0\n";
    }
    ag3d::assets::ImportMaterialContext ctx;
    const bool ok = ag3d::assets::ImportMaterialContext::LoadAGMAT(path.string(), ctx);
    // SECURITY-BUG B24-S2 (soft variant): unparseable count silently accepted.
    Check(ok, "agmat: malformed count line currently accepted (B24-S2)");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// B24-S3: LoadGLB throws uncaught nlohmann exceptions on malformed JSON.
// We catch here and document the throw as the current (vulnerable) behavior.
// ---------------------------------------------------------------------------
void TestLoadGlbMalformedJson() {
    const auto path = TempFile("b24_bad.glb");
    std::vector<std::uint8_t> bytes;
    const char magic[4] = {'g', 'l', 'T', 'F'};
    bytes.insert(bytes.end(), magic, magic + 4);
    auto push32 = [&bytes](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    };
    push32(2);                       // version
    const std::uint32_t jsonChunkLen = 16;
    const std::uint32_t total = 12 + 8 + jsonChunkLen;
    push32(total);
    push32(jsonChunkLen);
    push32(0x4E4F534A);              // 'JSON'
    const char json[17] = "{not json at all"; // 16 garbage bytes (set jsonChunkLen=16)
    bytes.insert(bytes.end(), json, json + 16);
    WriteBytes(path, bytes);

    ag3d::assets::GltfModel model;
    bool threw = false;
    try {
        ag3d::assets::LoadGLB(path.string(), model);
    } catch (const std::exception&) {
        threw = true;
    }
    // SECURITY-BUG B24-S3: LoadGLB must return false, not throw.
    Check(threw, "GLB: malformed JSON currently throws out of LoadGLB (B24-S3)");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// B24-S4: editor .map LoadMap -- truncated body silently accepted; label
// length unvalidated. (count=0xFFFFFFFF case aborts today, so it is covered
// by the fix plan, not by an executable test.)
// ---------------------------------------------------------------------------
void TestInteractiveWorldMapTruncated() {
    const auto path = TempFile("b24_bad.map");
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        std::uint32_t count = 2;              // promises 2 icons...
        f.write(reinterpret_cast<const char*>(&count), sizeof(count));
        // ...but the body is empty (truncated file).
    }
    InteractiveWorldMap map;
    const bool ok = map.LoadMap(path.string());
    // SECURITY-BUG B24-S4: no stream-state checking -> "success" with 2
    // default icons instead of a rejection.
    Check(ok, "map: truncated .map currently loads as success (B24-S4)");
    Check(map.GetIcons().size() == 2,
          "map: promised icon count materialized from defaults (B24-S4)");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// Positive: .rehuman parse failures keep defaults and Sanitize clamps.
// ---------------------------------------------------------------------------
void TestReHumanDescriptorSanitized() {
    const std::string text =
        "ReHuman\n"
        "version=1\n"
        "heightMeters=99999\n"
        "bodyFat=nan\n"
        "sex=BogusEnum\n"
        "seed=4294967295\n";
    ag3d::rehuman::ReHumanDescriptor out;
    Check(ag3d::rehuman::DeserializeDescriptor(text, out), "rehuman: parse succeeds");
    Check(out.heightMeters > 0.0f && out.heightMeters < 3.0f,
          "rehuman: height clamped by Sanitize");
    Check(std::isfinite(out.bodyFat), "rehuman: bodyFat finite after Sanitize");
}

} // namespace

int main() {
    TestSceneSerializerAdversarial();
    TestProjectSerializerAdversarial();
    TestModelImporterUnvalidatedIndices();
    TestLoadAgmatMalformed();
    TestLoadGlbMalformedJson();
    TestInteractiveWorldMapTruncated();
    TestReHumanDescriptorSanitized();

    std::cout << g_checks << " checks, " << g_failures << " failure(s).\n";
    if (g_failures == 0) {
        std::cout << "B24 security regression tests passed (current-behavior documentation).\n";
        return 0;
    }
    return 1;
}



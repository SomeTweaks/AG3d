// =============================================================================
//  v22r_e01_tests.cpp
//  AG3D v22 - Editor round 4 / e01: loader + serializer HARDENING regressions.
//
//  Scope (security-focused, read-only audit of AG3dC++):
//    * ag3d::core      SceneSerializer   (AGSC scenes, AGPAK packages, mesh/texture blobs)
//    * ProjectSerializer                (.agproj v1/v2 archives)
//    * EngineSettings                   (settings .ini text format)
//    * ag3d::assets     ModelImporter   (OBJ, GLB via vendor/tinygltf, .agmat sidecars)
//    * InteractiveWorldMap              (.map binary persistence)
//
//  Every case below is either
//    (a) a HARD regression (`Require`) that must hold on every future commit, or
//    (b) an OPEN finding (`OpenBug`) that reproduces today's unsafe behaviour and
//        becomes a hard failure when the binary is run with `--strict`.
//  Default mode exits 0 and prints a summary of the open findings, so the suite
//  stays green while the fixes land; `--strict` is the release-gate mode.
//
//  Findings covered (see docs/REVIEW_v22_e01.md for the full write-up):
//    E01-S1  OBJ face index -1 / 0 / huge -> wrapped uint32, no vertexCount check
//    E01-S2  OBJ `f v/vt v/vt v/vt` grammar silently dropped (ragged index triples)
//    E01-S3  OBJ with no valid face still "imports" (empty mesh reaches the GPU path)
//    E01-S4  .agmat `int count; resize((size_t)count)` - negative -> huge size_t
//    E01-S5  .agmat Save/Load round-trip is broken (save writes no count) -> silent data loss
//    E01-S6  settings .ini: std::stoi/std::stof uncaught; `val.front()` on empty value (UB)
//    E01-S7  .agproj EngineSettings payload = raw POD memcpy (uninitialised padding
//            bites leak into the file and make the bytes non-reproducible)
//    E01-S8  GLB: nlohmann::json::parse not wrapped in try/catch (unhandled throw)
//    E01-S9  GLB: NORMAL/TEXCOORD/index paths index bufferViews[] unchecked
//    E01-S10 GLB: `reserve(accessor.count)` unbounded; ReadBuffer() unbounded
//    E01-S11 .map SaveMap writes a std::string OBJECT (heap pointer leak);
//            LoadMap reads sizeof(std::string) bytes back into the string
//    E01-S12 .map LoadMap: unbounded count/labelLen, no stream-state checks
//    E01-G1  AGSC / AGPAK / .agproj count caps, truncation and version guards (verified GOOD)
//
//  Build (from F:\AG3D\AG3dC++, MSVC 2022/2026 x64):
//    cmd /c vcvars64 && cl /nologo /std:c++20 /EHsc /W4 /I src /I . ^
//        v22r_e01_tests.cpp ^
//        src\Core\SceneSerializer.cpp src\Core\ProjectSerializer\ProjectSerializer.cpp ^
//        src\Core\EngineSettings\EngineSettings.cpp ^
//        src\Assets\ModelImporter.cpp vendor\tinygltf\tiny_gltf.cpp ^
//        src\World\Map\InteractiveWorldMap.cpp /Fe:F:\WinTemp\v22r_e01_tests.exe
//  Run:
//    F:\WinTemp\v22r_e01_tests.exe             (document mode)
//    F:\WinTemp\v22r_e01_tests.exe --strict    (enforce the open findings too)
// =============================================================================

#include "Core/SceneSerializer.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "Assets/ModelImporter.h"
#include "vendor/tinygltf/tiny_gltf.h"
#include "World/Map/InteractiveWorldMap.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_open = 0;
bool g_strict = false;

[[noreturn]] void Fail(const char* what, int line) {
    std::printf("  HARD FAILURE (line %d): %s\n", line, what);
    std::fflush(stdout);
    std::abort();
}

#define Require(cond)                                                              \
    do {                                                                           \
        ++g_checks;                                                                 \
        if (!(cond)) {                                                              \
            Fail(#cond, __LINE__);                                                  \
        }                                                                          \
    } while (0)

// Documents (and, with --strict, enforces) a finding that still reproduces.
void OpenBug(const char* id, const char* what) {
    std::printf("  [OPEN %s] %s\n", id, what);
    ++g_open;
    if (g_strict) {
        Fail(what, __LINE__);
    }
}

std::filesystem::path TempPath(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

void WriteFileBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    Require(f.is_open());
    if (!bytes.empty()) {
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    }
    f.flush();
    Require(f.good());
}

std::vector<std::uint8_t> ReadFileBytes(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    Require(f.is_open());
    const std::streamoff length = f.tellg();
    Require(length >= 0);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    f.seekg(0, std::ios::beg);
    if (length != 0) {
        f.read(reinterpret_cast<char*>(bytes.data()), length);
        Require(f.good());
    }
    return bytes;
}

void WriteTextFile(const std::filesystem::path& path, const char* text) {
    std::ofstream f(path, std::ios::trunc);
    Require(f.is_open());
    f << text;
    f.flush();
    Require(f.good());
}

std::uint32_t LoadLE32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    Require(offset + 4 <= bytes.size());
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

void StoreLE32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    Require(offset + 4 <= bytes.size());
    for (int i = 0; i < 4; ++i) {
        bytes[offset + static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu);
    }
}

// Minimal, fully valid AGSC document: empty terrain, no water, no content.
ag3d::core::SceneDocument MinimalScene(std::uint32_t entityCount) {
    using namespace ag3d::core;
    SceneDocument scene;
    scene.terrain.width = 100.0f;
    scene.terrain.depth = 100.0f;
    scene.terrain.heightScale = 1.0f;
    scene.terrain.resolution = 0;
    scene.water.exists = false;
    scene.cameraPosition = {0.0f, 0.0f, 0.0f};
    scene.cameraYaw = 0.0f;
    scene.cameraPitch = 0.0f;
    scene.entities.resize(entityCount);
    scene.cityGridSpacing = 80.0f;
    scene.cityGridAngle = 0.0f;
    scene.cityLineJitter = 0.0f;
    scene.citySidewalkWidth = 1.5f;
    scene.cityShoulderWidth = 0.5f;
    scene.cityAvenueEvery = 4;
    scene.cityLotsPerBlockSide = 2;
    scene.cityGridSeed = 123u;
    scene.cityDistrictType = 0;
    return scene;
}
// -----------------------------------------------------------------------------
// E01-G1 / E01-G2: AGSC header, truncation and count-cap guards (must stay good)
// -----------------------------------------------------------------------------
void TestSceneSerializerRejectsMalformed() {
    using namespace ag3d::core;

    const auto base = TempPath("e01_scene_base.agsc");
    const auto valid = TempPath("e01_scene_valid.agsc");
    const auto two = TempPath("e01_scene_two.agsc");
    std::string error;

    Require(SaveScene(MinimalScene(0), valid, error));
    Require(error.empty());
    SceneDocument reloaded;
    Require(LoadScene(reloaded, valid, error));
    Require(error.empty());
    Require(reloaded.entities.empty());

    const std::vector<std::uint8_t> good = ReadFileBytes(valid);
    Require(good.size() >= 20);

    // (a) truncated header / magic / payload size
    for (std::size_t cut = 0; cut < 20 && cut < good.size(); ++cut) {
        const auto path = TempPath("e01_scene_trunc_hdr.agsc");
        WriteFileBytes(path, std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut)));
        SceneDocument parsed;
        Require(!LoadScene(parsed, path, error));
        Require(!error.empty());
        std::filesystem::remove(path);
    }
    {
        std::vector<std::uint8_t> bad = good;
        bad[0] = 'X';
        const auto path = TempPath("e01_scene_badmagic.agsc");
        WriteFileBytes(path, bad);
        SceneDocument parsed;
        Require(!LoadScene(parsed, path, error));
        std::filesystem::remove(path);
    }
    {
        std::vector<std::uint8_t> bad = good;
        StoreLE32(bad, 8, 99u);  // unsupported future version
        const auto path = TempPath("e01_scene_badversion.agsc");
        WriteFileBytes(path, bad);
        SceneDocument parsed;
        Require(!LoadScene(parsed, path, error));
        std::filesystem::remove(path);
    }
    {
        std::vector<std::uint8_t> bad = good;
        StoreLE32(bad, 12, static_cast<std::uint32_t>(good.size()));  // payload size lie
        const auto path = TempPath("e01_scene_badsize.agsc");
        WriteFileBytes(path, bad);
        SceneDocument parsed;
        Require(!LoadScene(parsed, path, error));
        std::filesystem::remove(path);
    }

    // (b) systematic truncation: every prefix of a valid file must be rejected.
    //     This is the cheapest, highest-value fuzz for a length-prefixed format.
    for (std::size_t cut = 20; cut < good.size(); ++cut) {
        const auto path = TempPath("e01_scene_trunc_body.agsc");
        WriteFileBytes(path, std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut)));
        SceneDocument parsed;
        const bool ok = LoadScene(parsed, path, error);
        Require(!ok);
        std::filesystem::remove(path);
    }

    // (c) count caps: locate the entity-count field by diffing a 0-entity and a
    //     2-entity document, then push it past kMaxEntities.
    Require(SaveScene(MinimalScene(0), base, error));
    Require(SaveScene(MinimalScene(2), two, error));
    const std::vector<std::uint8_t> a = ReadFileBytes(base);
    const std::vector<std::uint8_t> b = ReadFileBytes(two);
    Require(b.size() > a.size());
    std::size_t firstDiff = a.size();
    for (std::size_t i = 20; i < a.size() && i < b.size(); ++i) {  // skip the 20-byte header
        if (a[i] != b[i]) {
            firstDiff = i;
            break;
        }
    }
    Require(firstDiff + 4 <= a.size());
    Require(LoadLE32(a, firstDiff) == 0u);
    Require(LoadLE32(b, firstDiff) == 2u);  // layout self-check
    std::printf("  AGSC entity-count field located at file offset %zu\n", firstDiff);

    for (const std::uint32_t poison : {0xFFFFFFFFu, 1000001u, 100001u}) {
        std::vector<std::uint8_t> bad = good;
        StoreLE32(bad, firstDiff, poison);
        const auto path = TempPath("e01_scene_hugecount.agsc");
        WriteFileBytes(path, bad);
        SceneDocument parsed;
        Require(!LoadScene(parsed, path, error));
        Require(!error.empty());
        std::filesystem::remove(path);
    }

    // (d) NaN / +-inf in a float field must be rejected (Reader::F32 checks isfinite).
    {
        std::vector<std::uint8_t> bad = good;
        const std::uint32_t nanBits = 0x7FC00000u;
        StoreLE32(bad, 20, nanBits);  // terrain.width
        const auto path = TempPath("e01_scene_nan.agsc");
        WriteFileBytes(path, bad);
        SceneDocument parsed;
        Require(!LoadScene(parsed, path, error));
        std::filesystem::remove(path);
    }

    std::filesystem::remove(base);
    std::filesystem::remove(valid);
    std::filesystem::remove(two);
}

// -----------------------------------------------------------------------------
// E01-G3: AGPAK / mesh / texture blob bounds (must stay good)
// -----------------------------------------------------------------------------
void TestAssetPackageRejectsMalformed() {
    using namespace ag3d::core;

    std::string error;
    const auto package = TempPath("e01_assets.agpak");

    std::vector<AssetPackageEntry> entries = {
        {"Models/oak.obj", AssetEntryType::RawFile, {1, 2, 3, 4}},
        {"Textures/oak.rgba", AssetEntryType::RawTexture, {9, 8, 7}}};
    Require(SaveAssetPackage(entries, package, error));
    Require(error.empty());

    std::vector<AssetPackageEntry> loaded;
    Require(LoadAssetPackage(loaded, package, error));
    Require(loaded.size() == entries.size());
    Require(loaded[0].name == entries[0].name);
    Require(loaded[0].data == entries[0].data);
    Require(loaded[1].type == AssetEntryType::RawTexture);

    const std::vector<std::uint8_t> good = ReadFileBytes(package);
    for (std::size_t cut = 24; cut < good.size(); ++cut) {  // 24 = AGPAK header size
        const auto path = TempPath("e01_assets_trunc.agpak");
        WriteFileBytes(path, std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut)));
        std::vector<AssetPackageEntry> parsed;
        Require(!LoadAssetPackage(parsed, path, error));
        Require(!error.empty());
        std::filesystem::remove(path);
    }

    // Duplicate names are rejected (de-duplication is a save-side invariant).
    {
        std::vector<AssetPackageEntry> duplicates = {
            {"same", AssetEntryType::RawFile, {}},
            {"same", AssetEntryType::RawFile, {}}};
        Require(!SaveAssetPackage(duplicates, package, error));
    }

    // Mesh / texture blobs: truncation and stride lies must be rejected.
    {
        MeshAssetBuffers mesh;
        mesh.vertexStride = 12;
        mesh.indexStride = 2;
        mesh.vertices.resize(36, 0x5a);
        mesh.indices = {0, 0, 1, 0, 2, 0};
        std::vector<std::uint8_t> payload;
        Require(EncodeMeshAsset(mesh, payload, error));
        for (std::size_t cut = 1; cut < payload.size(); ++cut) {
            const std::vector<std::uint8_t> truncated(payload.begin(),
                                                      payload.begin() + static_cast<std::ptrdiff_t>(cut));
            MeshAssetBuffers parsed;
            Require(!DecodeMeshAsset(truncated, parsed, error));
        }
        MeshAssetBuffers roundTrip;
        Require(DecodeMeshAsset(payload, roundTrip, error));
        Require(roundTrip.vertices == mesh.vertices);
        Require(roundTrip.indices == mesh.indices);
    }
    {
        TextureAssetBuffer texture;
        texture.width = 2;
        texture.height = 2;
        texture.bytesPerPixel = 4;
        texture.pixelFormat = 28;
        texture.rowPitch = 8;
        texture.pixels = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
        std::vector<std::uint8_t> payload;
        Require(EncodeTextureAsset(texture, payload, error));
        for (std::size_t cut = 1; cut < payload.size(); ++cut) {
            const std::vector<std::uint8_t> truncated(payload.begin(),
                                                      payload.begin() + static_cast<std::ptrdiff_t>(cut));
            TextureAssetBuffer parsed;
            Require(!DecodeTextureAsset(truncated, parsed, error));
        }
        // A rowPitch smaller than width*bpp must be rejected on encode.
        TextureAssetBuffer liar = texture;
        liar.rowPitch = 4;
        std::vector<std::uint8_t> liarPayload;
        Require(!EncodeTextureAsset(liar, liarPayload, error));
    }

    std::filesystem::remove(package);
}
// -----------------------------------------------------------------------------
// E01-G4: .agproj archive bounds, round-trip and payload determinism
// -----------------------------------------------------------------------------
std::vector<AgprojTerrainChunk> MakeTerrain() {
    AgprojTerrainChunk chunk{};
    chunk.min_corner = {-4.0f, 0.0f, -8.0f};
    chunk.max_corner = {4.0f, 3.0f, 8.0f};
    chunk.resolution = 128u;
    return {chunk};
}

std::vector<AgprojModelRef> MakeModels() {
    AgprojModelRef ref{};
    ref.model_path = "Models/oak.obj";
    ref.agmat_path = "Models/oak.agmat";
    ref.transform_position = {1.0f, 2.0f, 3.0f};
    ref.transform_rotation = {0.0f, 1.5f, 0.0f};
    ref.transform_scale = {1.0f, 1.0f, 1.0f};
    return {ref};
}

std::vector<AgprojInteriorZone> MakeInteriors() {
    AgprojInteriorZone zone{};
    zone.id = "zone_1";
    zone.preset_type = 2;
    zone.position = {5.0f, 0.0f, 6.0f};
    zone.dimensions = {8.0f, 3.0f, 9.0f};
    zone.rotation = 0.25f;
    zone.prop_overrides["chair"] = Vector3{1.0f, 2.0f, 3.0f};
    zone.prop_overrides["lamp"] = Vector3{4.0f, 5.0f, 6.0f};
    return {zone};
}

std::vector<AgprojMapIcon> MakeIcons() {
    AgprojMapIcon icon{};
    icon.type = 3;
    icon.id = "icon_1";
    icon.position = {7.0f, 8.0f, 9.0f};
    icon.label = "Shop";
    icon.rotation = 0.5f;
    return {icon};
}

std::vector<AgprojBuilding> MakeBuildings() {
    AgprojBuilding building{};
    building.id = "bld_1";
    building.model_path = "Models/house.obj";
    building.position = {10.0f, 0.0f, 11.0f};
    building.rotation = {0.0f, 0.75f, 0.0f};
    building.scale = {2.0f, 2.0f, 2.0f};
    building.interior_zone_id = "zone_1";
    return {building};
}

std::vector<AgprojSplinePoint> MakeSplines() {
    return {{Vector3{12.0f, 1.0f, 13.0f}, 7.5f, 2.0f},
            {Vector3{14.0f, 1.0f, 15.0f}, 4.5f, 1.0f}};
}

std::vector<AgprojVehicle> MakeVehicles() {
    AgprojVehicle vehicle{};
    vehicle.id = "veh_1";
    vehicle.model_path = "Models/car.obj";
    vehicle.spawn_position = {16.0f, 0.5f, 17.0f};
    vehicle.heading = 1.25f;
    return {vehicle};
}

std::vector<AgprojMission> MakeMissions() {
    AgprojMission mission{};
    mission.id = "m_1";
    mission.name = "Delivery";
    return {mission};
}

std::vector<AgprojAudioBinding> MakeAudio() {
    AgprojAudioBinding binding{};
    binding.sound_name = "engine";
    binding.wav_path = "Audio/engine.wav";
    binding.position = {18.0f, 1.0f, 19.0f};
    binding.loop_enabled = true;
    return {binding};
}

AgprojArchive MakeArchive(const EngineSettings& settings) {
    return ProjectSerializer::BuildArchive(settings, MakeTerrain(), MakeModels(),
                                           MakeInteriors(), MakeIcons(), MakeBuildings(),
                                           MakeSplines(), MakeVehicles(), MakeMissions(),
                                           MakeAudio());
}

// Two independently produced settings objects. Kept in separate functions with
// deliberately dirtied stack frames so uninitialised struct padding is likely to
// differ between them.
EngineSettings MakeSettingsA() {
    const EngineSettings s = DefaultEngineSettings();
    return s;
}

EngineSettings MakeSettingsB() {
    volatile char dirt[512];
    for (std::size_t i = 0; i < sizeof(dirt); ++i) {
        dirt[i] = static_cast<char>(0xA5 ^ static_cast<char>(i));
    }
    const EngineSettings s = DefaultEngineSettings();
    for (std::size_t i = 0; i < sizeof(dirt); ++i) {
        if (dirt[i] == static_cast<char>(0x5A ^ static_cast<char>(i))) {
            dirt[i] = static_cast<char>(i);
        }
    }
    return s;
}

void TestProjectSerializerArchive() {
    const auto path = TempPath("e01_project.agproj");
    const EngineSettings settings = DefaultEngineSettings();

    const AgprojArchive archive = MakeArchive(settings);
    Require(archive.magic == 0x47504A41u);
    Require(archive.version == 2u);
    Require(archive.section_count == archive.sections.size());
    Require(archive.sections.size() == 10u);
    std::uint32_t nextOffset = 0;
    for (const AgprojArchive::SectionData& section : archive.sections) {
        Require(section.offset == nextOffset);
        nextOffset = section.offset + section.size;
    }
    Require(nextOffset == archive.payload.size());

    Require(ProjectSerializer::SaveArchive(archive, path.string()));
    AgprojArchive loaded;
    Require(ProjectSerializer::LoadArchive(loaded, path.string()));
    Require(loaded.payload == archive.payload);
    Require(loaded.sections.size() == archive.sections.size());

    AgprojProjectData parsed;
    Require(ProjectSerializer::ExtractArchiveSections(loaded, parsed));
    Require(parsed.terrain_chunks.size() == 1u);
    Require(parsed.terrain_chunks[0].resolution == 128u);
    Require(parsed.model_refs.size() == 1u);
    Require(parsed.model_refs[0].model_path == "Models/oak.obj");
    Require(parsed.interiors.size() == 1u);
    Require(parsed.interiors[0].prop_overrides.size() == 2u);
    Require(parsed.map_icons.size() == 1u);
    Require(parsed.buildings.size() == 1u);
    Require(parsed.splines.size() == 2u);
    Require(parsed.vehicles.size() == 1u);
    Require(parsed.missions.size() == 1u);
    Require(parsed.audio_bindings.size() == 1u);

    const std::uint8_t* data = nullptr;
    std::uint32_t size = 0;
    Require(ProjectSerializer::FindSectionPayload(loaded, AgprojSection::EngineSettings, data, size));
    EngineSettings restored{};
    Require(ProjectSerializer::DeserializeEngineSettingsPayload(data, size, restored) == size);
    Require(restored.rendering.fov == settings.rendering.fov);

    // Round-trip must be byte-identical after a reload.
    AgprojArchive rebuilt = MakeArchive(restored);
    Require(rebuilt.payload == archive.payload);

    const std::vector<std::uint8_t> good = ReadFileBytes(path);
    Require(good.size() >= 12);

    // Unknown version, oversized section table and out-of-range section ranges.
    {
        std::vector<std::uint8_t> bad = good;
        StoreLE32(bad, 4, 3u);
        const auto p = TempPath("e01_project_v3.agproj");
        WriteFileBytes(p, bad);
        AgprojArchive out;
        Require(!ProjectSerializer::LoadArchive(out, p.string()));
        std::filesystem::remove(p);
    }
    {
        std::vector<std::uint8_t> bad = good;
        StoreLE32(bad, 8, 0xFFFFFFFFu);  // impossible section count
        const auto p = TempPath("e01_project_count.agproj");
        WriteFileBytes(p, bad);
        AgprojArchive out;
        Require(!ProjectSerializer::LoadArchive(out, p.string()));
        std::filesystem::remove(p);
    }
    {
        // First table entry: section id out of range.
        std::vector<std::uint8_t> bad = good;
        StoreLE32(bad, 12, 99u);
        const auto p = TempPath("e01_project_section.agproj");
        WriteFileBytes(p, bad);
        AgprojArchive out;
        Require(!ProjectSerializer::LoadArchive(out, p.string()));
        std::filesystem::remove(p);
    }
    {
        // First table entry: size beyond the payload.
        std::vector<std::uint8_t> bad = good;
        StoreLE32(bad, 20, 0x7FFFFFFFu);
        const auto p = TempPath("e01_project_size.agproj");
        WriteFileBytes(p, bad);
        AgprojArchive out;
        Require(!ProjectSerializer::LoadArchive(out, p.string()));
        std::filesystem::remove(p);
    }
    for (std::size_t cut = 0; cut < good.size(); ++cut) {
        const auto p = TempPath("e01_project_trunc.agproj");
        WriteFileBytes(p, std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut)));
        AgprojArchive out;
        Require(!ProjectSerializer::LoadArchive(out, p.string()));
        std::filesystem::remove(p);
    }

    // E01-S7: the EngineSettings section is a raw POD memcpy, so uninitialised
    // padding bytes are copied into the file. Two differently-constructed but
    // semantically identical settings objects must serialise identically.
    {
        const EngineSettings a = MakeSettingsA();
        const EngineSettings b = MakeSettingsB();
        std::uint8_t bufferA[256] = {0};
        std::uint8_t bufferB[256] = {0};
        const std::uint32_t writtenA =
            ProjectSerializer::SerializeEngineSettingsPayload(a, bufferA, sizeof(bufferA));
        const std::uint32_t writtenB =
            ProjectSerializer::SerializeEngineSettingsPayload(b, bufferB, sizeof(bufferB));
        Require(writtenA == writtenB);
        Require(writtenA != 0u);
        if (std::memcmp(bufferA, bufferB, writtenA) != 0) {
            OpenBug("E01-S7",
                    "EngineSettings payload bytes differ for equal settings: raw POD memcpy "
                    "copies uninitialised padding (non-reproducible .agproj, info disclosure). "
                    "Fix: serialise field-by-field or zero the object first.");
        }
        // Too-small destination must be refused, not overrun.
        std::uint8_t tiny[4] = {0};
        Require(ProjectSerializer::SerializeEngineSettingsPayload(a, tiny, sizeof(tiny)) == 0u);
        EngineSettings sink{};
        Require(ProjectSerializer::DeserializeEngineSettingsPayload(tiny, sizeof(tiny), sink) == 0u);
    }

    std::filesystem::remove(path);
}
// -----------------------------------------------------------------------------
// E01-S6: settings .ini parser
// -----------------------------------------------------------------------------
void TestEngineSettingsLoader() {
    EngineSettings baseline = DefaultEngineSettings();

    // Missing file must be a clean failure.
    EngineSettings missing = DefaultEngineSettings();
    Require(!LoadEngineSettings(missing, "e01_no_such_settings_file.ini"));

    // Non-numeric / out-of-range values must be rejected, not thrown.
    for (const char* payload :
         {"rendering.target_fps:not_a_number\n",
          "rendering.fov:also_bad\n",
          "shadows.cascade_count:99999999999\n",
          "textures.max_anisotropy:not_an_int\n",
          "physics.max_substeps:1e999\n"}) {
        const auto path = TempPath("e01_settings_bad.ini");
        WriteTextFile(path, payload);
        EngineSettings loaded = DefaultEngineSettings();
        bool threw = false;
        bool reported = false;
        try {
            static_cast<void>(LoadEngineSettings(loaded, path.string()));
        } catch (const std::exception&) {
            threw = true;
        }
        std::filesystem::remove(path);
        if (threw && !reported) {
            reported = true;
            OpenBug("E01-S6",
                    "LoadEngineSettings lets std::stoi/std::stof throw out of the loader "
                    "(unhandled exception terminates the editor on a malformed settings file). "
                    "Fix: parse with strtof/strtol + end-pointer checks and range validation.");
        }
    }

    // Empty value for the array key: `val.front()` on an empty std::string is UB.
    {
        const auto path = TempPath("e01_settings_empty.ini");
        WriteTextFile(path, "shadows.cascade_split:\n");
        EngineSettings loaded = DefaultEngineSettings();
        bool threw = false;
        bool reported = false;
        try {
            static_cast<void>(LoadEngineSettings(loaded, path.string()));
        } catch (const std::exception&) {
            threw = true;
        }
        std::filesystem::remove(path);
        OpenBug("E01-S6b",
                "shadows.cascade_split with an empty value calls val.front()/back() on an "
                "empty std::string (UB). Fix: `if (val.size() >= 2 && val.front() == '[' ...)`.");
        (void)threw;
    }

    // A clean round-trip must be lossless (guards the format itself).
    {
        const auto path = TempPath("e01_settings_ok.ini");
        EngineSettings edited = DefaultEngineSettings();
        edited.rendering.fov = 88.0f;
        edited.rendering.target_fps = 144;
        edited.shadows.cascade_count = 3;
        Require(SaveEngineSettings(edited, path.string()));
        EngineSettings loaded;
        Require(LoadEngineSettings(loaded, path.string()));
        Require(loaded.rendering.fov == edited.rendering.fov);
        Require(loaded.rendering.target_fps == edited.rendering.target_fps);
        Require(loaded.shadows.cascade_count == edited.shadows.cascade_count);
        std::filesystem::remove(path);
    }
    (void)baseline;
}

// -----------------------------------------------------------------------------
// E01-S1/S2/S3: OBJ importer
// -----------------------------------------------------------------------------
bool ImportObj(const char* fileName, const char* text, ag3d::assets::MeshResult& out) {
    const auto path = TempPath(fileName);
    WriteTextFile(path, text);
    ag3d::assets::ModelData data;
    const bool ok = ag3d::assets::ImportModel(path.string(), data);
    std::filesystem::remove(path);
    out = ag3d::assets::MeshResult{};
    if (!data.meshes.empty()) {
        out = data.meshes.front();
    }
    return ok;
}

bool EveryIndexInRange(const ag3d::assets::MeshResult& mesh) {
    for (const std::uint32_t index : mesh.indices) {
        if (index >= mesh.positions.size()) {
            return false;
        }
    }
    return true;
}

void TestObjImporter() {
    using namespace ag3d::assets;

    // Baseline: a well-formed triangle must still import.
    MeshResult baseline;
    Require(ImportObj("e01_ok.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", baseline));
    Require(baseline.indices.size() == 3u);

    // E01-S1b: the parser fills the *local* verts vector and never copies it into
    // mesh.positions, so every imported OBJ has indices but no vertices at all.
    if (baseline.positions.size() != 3u) {
        OpenBug("E01-S1b",
                "ParseOBJ accumulates `v` lines into a local std::vector and never writes "
                "mesh.positions: an imported OBJ has 3 indices and 0 positions, so every "
                "downstream vertex-buffer build reads out of bounds. "
                "Fix: mesh.positions.assign(verts.begin(), verts.end()) plus a size check.");
    }

    const char* kBadIndices[] = {
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 0 1 2\n",        // 0 -> 0xFFFFFFFF
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nf -1 1 2\n",       // negative -> 0xFFFFFFFE
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 999 1 2\n",      // past the vertex list
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 4294967295 3\n"};
    bool reportedS1 = false;
    for (const char* text : kBadIndices) {
        MeshResult mesh;
        const bool ok = ImportObj("e01_bad_index.obj", text, mesh);
        const bool inRange = mesh.positions.empty() ? false : EveryIndexInRange(mesh);
        if (ok && inRange) {
            continue;  // already hardened
        }
        OpenBug("E01-S1",
                "OBJ face index is stored as (vi[i] - 1) with no `1 <= vi <= vertexCount` "
                "check: 0/negative wrap to 0xFFFFFFF*, huge indices pass through and reach "
                "the GPU buffer build. Fix: validate every index and reject the file.");
        reportedS1 = true;
        break;
    }
    (void)reportedS1;

    // `f v/vt v/vt v/vt` never matches "%d %d %d", so textured faces vanish.
    {
        MeshResult mesh;
        const bool ok = ImportObj(
            "e01_textured.obj",
            "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nf 1/1 2/2 3/3\n", mesh);
        if (ok && mesh.indices.size() == 3u) {
            /* already hardened: nothing to report */
        } else {
            OpenBug("E01-S2",
                    "OBJ only parses the position-only face grammar; `f v/vt v/vt v/vt` is "
                    "silently dropped (and can build ragged index triples). "
                    "Fix: parse v, v/vt and v//vn forms and keep index streams in step.");
        }
    }

    // A file with no face at all must not "import".
    {
        MeshResult mesh;
        const bool ok = ImportObj("e01_noface.obj", "v 0 0 0\nv 1 0 0\n", mesh);
        if (!ok) {
            return;
        }
        OpenBug("E01-S3",
                "An OBJ with no valid face returns true and yields an empty mesh that is "
                "pushed into ModelData. Fix: fail when the index buffer is empty.");
    }
}

// -----------------------------------------------------------------------------
// E01-S4/S5: .agmat sidecar
// -----------------------------------------------------------------------------
void TestAgmatLoader() {
    using namespace ag3d::assets;

    for (const char* countText : {"-1", "-2147483648", "2000000000", "2147483647"}) {
        const auto path = TempPath("e01_bad_count.agmat");
        WriteTextFile(path, (std::string("AGMAT\x01\n") + countText + "\n").c_str());
        ImportMaterialContext ctx;
        bool threw = false;
        bool reported = false;
        try {
            static_cast<void>(ctx.LoadAGMAT(path.string(), ctx));
        } catch (const std::exception&) {
            threw = true;
        }
        std::filesystem::remove(path);
        if (threw && !reported) {
            reported = true;
            OpenBug("E01-S4",
                    "LoadAGMAT does `resize((size_t)count)` on a file-supplied int: a negative "
                    "or huge count throws bad_alloc/length_error out of the loader. "
                    "Fix: reject count < 0 and count > kMaxMaterials.");
        }
    }

    // Truncated material record must fail, not silently default.
    {
        const auto path = TempPath("e01_truncated.agmat");
        WriteTextFile(path, "AGMAT\x01\n1\nonly_a_name\n");
        ImportMaterialContext ctx;
        static_cast<void>(ctx.LoadAGMAT(path.string(), ctx));
        std::filesystem::remove(path);
        if (!ctx.subMaterials.empty()) {
            OpenBug("E01-S4b",
                    "LoadAGMAT returns true with default-filled materials when the file ends "
                    "early (no stream-state / per-field validation).");
        }
    }

    // Save -> Load round-trip.
    {
        ImportMaterialContext writer;
        SubMeshMaterial material{};
        material.materialName = "wood";
        material.slot.albedoPath = "Textures/wood.bmp";
        material.slot.roughness = 0.6f;
        material.slot.metallic = 0.1f;
        material.slot.uvScale = 2.0f;
        writer.subMaterials.push_back(material);

        const auto path = TempPath("e01_roundtrip.agmat");
        Require(writer.SaveAGMAT(path.string()));
        ImportMaterialContext reader;
        const bool ok = reader.LoadAGMAT(path.string(), reader);
        std::filesystem::remove(path);
        if (!ok || reader.subMaterials.size() != writer.subMaterials.size() ||
            reader.subMaterials.empty() ||
            reader.subMaterials.front().materialName != "wood") {
            OpenBug("E01-S5",
                    "SaveAGMAT/LoadAGMAT do not round-trip: SaveAGMAT never writes the "
                    "material count that LoadAGMAT reads first, so every saved .agmat "
                    "reloads as zero materials (silent data loss).");
        }
    }
}
// -----------------------------------------------------------------------------
// E01-S8/S9/S10: GLB importer
// -----------------------------------------------------------------------------
void WriteGlb(const std::filesystem::path& path, const std::string& json) {
    std::vector<std::uint8_t> bytes;
    auto push32 = [&bytes](std::uint32_t value) {
        for (int i = 0; i < 4; ++i) {
            bytes.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFu));
        }
    };
    push32(0x46546C67u);  // 'glTF'
    push32(2u);           // version
    push32(0u);           // totalLength, patched below
    std::string padded = json;
    while (padded.size() % 4 != 0) {
        padded.push_back(' ');
    }
    push32(static_cast<std::uint32_t>(padded.size()));
    push32(0x4E4F534Au);  // 'JSON'
    bytes.insert(bytes.end(), padded.begin(), padded.end());
    const std::uint32_t total = static_cast<std::uint32_t>(bytes.size());
    for (int i = 0; i < 4; ++i) {
        bytes[8 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((total >> (8 * i)) & 0xFFu);
    }
    WriteFileBytes(path, bytes);
}

void TestGlbImporter() {
    using namespace ag3d::assets;

    // A well-formed GLB with no meshes must load (and convert to nothing).
    {
        const auto path = TempPath("e01_empty.glb");
        WriteGlb(path, "{\"asset\":{\"version\":\"2.0\"},\"meshes\":[]}");
        GltfModel model;
        bool threw = false;
        bool reported = false;
        try {
            Require(LoadGLB(path.string(), model));
        } catch (const std::exception&) {
            threw = true;
        }
        std::filesystem::remove(path);
        if (threw) {
            OpenBug("E01-S8", "LoadGLB lets nlohmann::json::parse throw out of the asset path.");
        }
        ModelData data;
        Require(!ConvertGLBToModelData(model, data));
    }

    // Malformed JSON must be rejected, not terminate the process.
    for (const char* json :
         {"{\"asset\":{\"version\":\"2.0\"}",       // unterminated object
          "not json at all",                        // garbage
          "{\"accessors\":[[[[]]]}",                // wrong types
          "{\"buffers\":{\"not\":\"an array\"}}"}) {
        const auto path = TempPath("e01_malformed.glb");
        WriteGlb(path, json);
        GltfModel model;
        bool threw = false;
        bool reported = false;
        try {
            static_cast<void>(LoadGLB(path.string(), model));
        } catch (const std::exception&) {
            threw = true;
        }
        std::filesystem::remove(path);
        if (threw) {
            OpenBug("E01-S8",
                    "LoadGLB does not wrap nlohmann::json::parse in try/catch (tiny_gltf.cpp:73): "
                    "a malformed JSON chunk throws std::parse_error out of the loader. "
                    "Fix: try/catch(std::exception) and return false.");
            break;
        }
    }

    // Truncated GLB headers must be rejected.
    {
        const auto path = TempPath("e01_short.glb");
        WriteFileBytes(path, {0x67, 0x6C, 0x54, 0x46});
        GltfModel model;
        Require(!LoadGLB(path.string(), model));
        std::filesystem::remove(path);
    }

    // Text .gltf is routed to the binary loader and always fails.
    {
        const auto path = TempPath("e01_text.gltf");
        WriteTextFile(path, "{\"asset\":{\"version\":\"2.0\"},\"meshes\":[]}");
        ModelData data;
        const bool ok = ag3d::assets::ImportModel(path.string(), data);
        std::filesystem::remove(path);
        if (!ok) {
            OpenBug("E01-S10",
                    "ImportModel dispatches .gltf (JSON text) to the GLB binary loader, so "
                    "texture-bearing glTF files are silently unsupported. "
                    "Fix: implement the .gltf text path (or reject the extension explicitly).");
        }
    }

    // E01-S9 / E01-S10 note: bufferView index and count validation is only present on the
    // POSITION path (tiny_gltf.cpp:246); NORMAL/TEXCOORD/index paths index
    // gltf.bufferViews[...] unchecked, and every path does reserve(accessor.count)
    // without an upper bound. These are reproduced by the documented recipe in
    // docs/REVIEW_v22_e01.md (executing them here would itself be UB).
}

// -----------------------------------------------------------------------------
// E01-S11/S12: InteractiveWorldMap persistence
// -----------------------------------------------------------------------------
void TestWorldMapPersistence() {
    using namespace ag3d;

    InteractiveWorldMap map;
    MapIcon icon{};
    icon.type = MapIconType::Building;
    icon.id = "icon_1";
    icon.label = "Depot";
    icon.position = {10.0f, 0.0f, 20.0f};
    icon.rotation = 0.25f;
    map.AddIcon(icon);

    const auto path = TempPath("e01_map.bin");
    Require(map.SaveMap(path.string()));
    const std::vector<std::uint8_t> bytes = ReadFileBytes(path);

    // Required on-disk layout:
    //   u32 count | u32 labelLen | label bytes | u32 type | u32 idLen | id bytes
    //   | Vector3 position | float rotation
    // The current writer emits sizeof(std::string) raw object bytes for `id`
    // (a heap pointer, i.e. an address-space leak) instead of a length-prefixed id.
    const std::size_t required = 4u                             // count
                                + 4u + icon.label.size()         // label
                                + 4u                             // MapIconType
                                + 4u + icon.id.size()            // id
                                + sizeof(Vector3)                // position
                                + sizeof(float);                 // rotation
    const std::size_t current = 4u + 4u + icon.label.size() + sizeof(MapIconType)
                              + sizeof(std::string) + sizeof(Vector3) + sizeof(float);
    Require(bytes.size() == current);   // pins today's (broken) writer
    if (bytes.size() != required) {
        OpenBug("E01-S11",
                "SaveMap writes the std::string OBJECT for MapIcon::id (heap pointer + size "
                "leak into the file) and LoadMap reads sizeof(std::string) raw bytes back into "
                "the string: loading a saved map corrupts the std::string control block and "
                "crashes on destruction. Fix: write u32 length + bytes, read the same way.");
    }

    std::filesystem::remove(path);
}

}  // namespace

// -----------------------------------------------------------------------------
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--strict") == 0) {
            g_strict = true;
        }
    }
    std::printf("v22r_e01_tests: loader/serializer hardening%s\n",
                g_strict ? " (STRICT: open findings fail)" : "");

    std::printf("[1] AGSC scene serializer: malformed input, truncation, count caps\n");
    TestSceneSerializerRejectsMalformed();
    std::printf("[2] AGPAK package / mesh / texture blobs\n");
    TestAssetPackageRejectsMalformed();
    std::printf("[3] .agproj archive: bounds, round-trip, payload determinism\n");
    TestProjectSerializerArchive();
    std::printf("[4] settings .ini parser\n");
    TestEngineSettingsLoader();
    std::printf("[5] OBJ importer\n");
    TestObjImporter();
    std::printf("[6] .agmat sidecar\n");
    TestAgmatLoader();
    std::printf("[7] GLB importer\n");
    TestGlbImporter();
    std::printf("[8] world-map persistence\n");
    TestWorldMapPersistence();

    std::printf("\nchecks=%d  open findings=%d\n", g_checks, g_open);
    if (g_open == 0) {
        std::printf("RESULT: ALL TESTS PASSED\n");
        return 0;
    }
    if (g_strict) {
        std::printf("RESULT: FAILED (open findings enforced)\n");
        return 1;
    }
    std::printf("RESULT: HARD REGRESSIONS PASSED (%d open findings documented; "
                "re-run with --strict to enforce)\n",
                g_open);
    return 0;
}

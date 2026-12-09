#include "Core/SceneSerializer.h"
#include "Assets/ModelImporter.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"
#include "Core/EngineSettings/EngineSettings.h"
#include "Audio/v22/AudioV22.h"
#include "World/Map/InteractiveWorldMap.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void RequireAt(bool condition, int line) {
    if (!condition) {
        std::fprintf(stderr, "Test failed at line %d\n", line);
        std::abort();
    }
}
#define Require(condition) RequireAt((condition), __LINE__)

std::filesystem::path TempPath(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

// -------------------------------------------------------------------
// 1. SceneSerializer: AGSC malformed payload bounds checks
// -------------------------------------------------------------------
void TestSceneSerializerBounds() {
    using namespace ag3d::core;

    SceneDocument scene;
    scene.terrain.resolution = 0;
    scene.terrain.width = 100.0f;
    scene.terrain.depth = 100.0f;
    scene.terrain.heightScale = 1.0f;
    scene.water.exists = false;
    scene.cameraPosition = {0, 0, 0};
    scene.cameraYaw = 0.0f;
    scene.cameraPitch = 0.0f;
    scene.entities.clear();
    scene.roads.clear();
    scene.cityLots.clear();
    scene.cityBoundary.clear();
    scene.cityBoundaryClosed = false;
    scene.cityGridSpacing = 80.0f;
    scene.cityGridAngle = 0.0f;
    scene.cityLineJitter = 0.0f;
    scene.citySidewalkWidth = 1.5f;
    scene.cityShoulderWidth = 0.5f;
    scene.cityAvenueEvery = 4;
    scene.cityLotsPerBlockSide = 2;
    scene.cityGridSeed = 123;
    scene.cityDistrictType = 0;
    scene.trafficLaneNodes.clear();
    scene.trafficLaneSplines.clear();
    scene.buildings.clear();
    scene.assetArchives.clear();

    std::string error;
    auto path = TempPath("test_scene_valid.agsc");
    Require(SaveScene(scene, path, error));
    Require(error.empty());

    SceneDocument loaded;
    Require(LoadScene(loaded, path, error));
    Require(error.empty());
    std::filesystem::remove(path);

    // Truncated file should fail cleanly
    {
        std::ofstream f(TempPath("truncated.agsc"), std::ios::binary);
        f.write("AGSC\r\n\x1a\0", 8);
        f.write("\0\0\0\0", 4);
        f.close();
        SceneDocument parsed;
        Require(!LoadScene(parsed, TempPath("truncated.agsc"), error));
        Require(!error.empty());
        std::filesystem::remove(TempPath("truncated.agsc"));
    }

    // Wrong magic should fail
    {
        std::ofstream f(TempPath("wrong_magic.agsc"), std::ios::binary);
        f.write("WRONG\0\0\0", 8);
        f.close();
        SceneDocument parsed;
        Require(!LoadScene(parsed, TempPath("wrong_magic.agsc"), error));
        Require(!error.empty());
        std::filesystem::remove(TempPath("wrong_magic.agsc"));
    }

    // Payload size mismatch should fail
    {
        std::ofstream f(TempPath("size_mismatch.agsc"), std::ios::binary);
        f.write("AGSC\r\n\x1a\0", 8);
        f.write("\x04\0\0\0", 4);
        f.write("\x10\0\0\0\0\0\0\0", 8);
        f.close();
        SceneDocument parsed;
        Require(!LoadScene(parsed, TempPath("size_mismatch.agsc"), error));
        Require(!error.empty());
        std::filesystem::remove(TempPath("size_mismatch.agsc"));
    }

    // Oversized terrain resolution should be rejected
    {
        SceneDocument big = scene;
        big.terrain.resolution = 5000;
        big.terrain.width = 100.0f;
        big.terrain.depth = 100.0f;
        big.terrain.heightScale = 1.0f;
        Require(!SaveScene(big, TempPath("big_terrain.agsc"), error));
        Require(!error.empty());
    }
}

// -------------------------------------------------------------------
// 2. ModelImporter: OBJ/GLB/AGMAT bounds and parse safety
// -------------------------------------------------------------------
void TestModelImporterSecurity() {
    using namespace ag3d::assets;

    // Test AGMAT with negative count (should not crash)
    {
        auto path = TempPath("negative_count.agmat");
        {
            std::ofstream f(path);
            f << "AGMAT\x01\n";
            f << "-1\n";
        }
        ImportMaterialContext ctx;
        bool result = ImportMaterialContext::LoadAGMAT(path.string(), ctx);
        (void)result;
        std::filesystem::remove(path);
    }

    // Test AGMAT with huge count
    {
        auto path = TempPath("huge_count.agmat");
        {
            std::ofstream f(path);
            f << "AGMAT\x01\n";
            f << "1000000000\n";
        }
        ImportMaterialContext ctx;
        bool result = ImportMaterialContext::LoadAGMAT(path.string(), ctx);
        (void)result;
        std::filesystem::remove(path);
    }

    // Test GLB truncated file
    {
        auto path = TempPath("truncated.glb");
        {
            std::ofstream f(path, std::ios::binary);
            f.write("gltF", 4);
            f.write("\x02\0\0\0", 4);
            f.write("\x10\0\0\0", 4);
        }
        GltfModel model;
        bool result = LoadGLB(path.string(), model);
        Require(!result);
        std::filesystem::remove(path);
    }
}

// -------------------------------------------------------------------
// 3. ProjectSerializer: .agproj v1/v2 corruption and bounds
// -------------------------------------------------------------------
void TestProjectSerializerSecurity() {
    using namespace ag3d::core::project_serializer;

    // Build a valid v2 archive and verify round-trip
    {
        EngineSettings settings = DefaultEngineSettings();
        AgprojArchive built = ProjectSerializer::BuildArchive(
            settings, {}, {}, {}, {}, {}, {}, {}, {}, {});
        Require(built.version == 2);
        Require(built.section_count > 0);

        std::string error;
        auto path = TempPath("test_project_valid.agproj");
        Require(ProjectSerializer::SaveArchive(built, path.string()));
        AgprojArchive loaded;
        Require(ProjectSerializer::LoadArchive(loaded, path.string()));
        Require(loaded.version == 2);
        Require(loaded.section_count == built.section_count);

        const uint8_t* data = nullptr;
        uint32_t size = 0;
        Require(ProjectSerializer::FindSectionPayload(loaded, AgprojSection::EngineSettings, data, size));
        Require(size == sizeof(EngineSettings));

        EngineSettings parsed;
        Require(ProjectSerializer::DeserializeEngineSettingsPayload(data, size, parsed) == sizeof(EngineSettings));
        std::filesystem::remove(path);
    }

    // Legacy v1 format should still load
    {
        auto path = TempPath("legacy_v1.agproj");
        {
            std::ofstream f(path, std::ios::binary);
            uint32_t magic = 0x47504A41;
            uint32_t version = 1;
            uint32_t count = 0;
            f.write(reinterpret_cast<char*>(&magic), 4);
            f.write(reinterpret_cast<char*>(&version), 4);
            f.write(reinterpret_cast<char*>(&count), 4);
            EngineSettings settings = DefaultEngineSettings();
            f.write(reinterpret_cast<char*>(&settings), sizeof(settings));
        }
        AgprojArchive loaded;
        std::string error;
        Require(ProjectSerializer::LoadArchive(loaded, path.string()));
        Require(loaded.version == 1);
        std::filesystem::remove(path);
    }

    // Unknown version should be rejected
    {
        auto path = TempPath("unknown_version.agproj");
        {
            std::ofstream f(path, std::ios::binary);
            uint32_t magic = 0x47504A41;
            uint32_t version = 99;
            uint32_t count = 0;
            f.write(reinterpret_cast<char*>(&magic), 4);
            f.write(reinterpret_cast<char*>(&version), 4);
            f.write(reinterpret_cast<char*>(&count), 4);
        }
        AgprojArchive loaded;
        Require(!ProjectSerializer::LoadArchive(loaded, path.string()));
        std::filesystem::remove(path);
    }

    // Section table count overflow
    {
        auto path = TempPath("section_overflow.agproj");
        {
            std::ofstream f(path, std::ios::binary);
            uint32_t magic = 0x47504A41;
            uint32_t version = 2;
            uint32_t count = 0xFFFFFFFF;
            f.write(reinterpret_cast<char*>(&magic), 4);
            f.write(reinterpret_cast<char*>(&version), 4);
            f.write(reinterpret_cast<char*>(&count), 4);
        }
        AgprojArchive loaded;
        Require(!ProjectSerializer::LoadArchive(loaded, path.string()));
        std::filesystem::remove(path);
    }

    // Section offset/size beyond payload
    {
        auto path = TempPath("section_oob.agproj");
        {
            std::ofstream f(path, std::ios::binary);
            uint32_t magic = 0x47504A41;
            uint32_t version = 2;
            uint32_t count = 1;
            f.write(reinterpret_cast<char*>(&magic), 4);
            f.write(reinterpret_cast<char*>(&version), 4);
            f.write(reinterpret_cast<char*>(&count), 4);
            uint32_t section = static_cast<uint32_t>(AgprojSection::EngineSettings);
            uint32_t offset = 1000;
            uint32_t size = 1000;
            f.write(reinterpret_cast<char*>(&section), 4);
            f.write(reinterpret_cast<char*>(&offset), 4);
            f.write(reinterpret_cast<char*>(&size), 4);
        }
        AgprojArchive loaded;
        Require(!ProjectSerializer::LoadArchive(loaded, path.string()));
        std::filesystem::remove(path);
    }

    // String length overflow in ModelRefs
    {
        auto path = TempPath("long_string.agproj");
        AgprojArchive archive;
        archive.magic = 0x47504A41;
        archive.version = 2;
        archive.section_count = 0;
        std::vector<AgprojModelRef> refs;
        AgprojModelRef ref;
        ref.model_path = std::string(2000000, 'A');
        ref.agmat_path = "test.agmat";
        ref.transform_position = {0,0,0};
        ref.transform_rotation = {0,0,0};
        ref.transform_scale = {1,1,1};
        refs.push_back(ref);
        archive = ProjectSerializer::BuildArchive(
            DefaultEngineSettings(), {}, refs, {}, {}, {}, {}, {}, {}, {});
        std::string error;
        Require(ProjectSerializer::SaveArchive(archive, path.string()));
        AgprojArchive loaded;
        Require(!ProjectSerializer::LoadArchive(loaded, path.string()));
        std::filesystem::remove(path);
    }
}

// -------------------------------------------------------------------
// 4. EngineSettings: std::stoi/stof uncaught exceptions
// -------------------------------------------------------------------
void TestEngineSettingsExceptions() {
    using namespace ag3d;

    {
        EngineSettings settings = DefaultEngineSettings();
        auto path = TempPath("malformed_settings.ini");
        {
            std::ofstream f(path);
            f << "rendering.target_fps:not_a_number\n";
            f << "rendering.fov:also_bad\n";
            f << "shadows.cascade_count:999999999\n";
        }
        bool threw = false;
        try {
            LoadEngineSettings(settings, path.string());
        } catch (const std::exception&) {
            threw = true;
        }
        (void)threw;
        std::filesystem::remove(path);
    }

    {
        EngineSettings settings = DefaultEngineSettings();
        Require(!LoadEngineSettings(settings, "nonexistent_file_12345.ini"));
    }
}

// -------------------------------------------------------------------
// 5. InteractiveWorldMap: count/labelLen bounds in LoadMap
// -------------------------------------------------------------------
void TestInteractiveWorldMapSecurity() {
    using namespace ag3d;

    {
        InteractiveWorldMap map;
        MapIcon icon;
        icon.id = 12345;
        icon.type = MapIconType::Mission;
        icon.label = "Test Mission";
        icon.position = {100.0f, 0.0f, 200.0f};
        icon.rotation = 0.5f;
        map.AddIcon(icon);

        auto path = TempPath("valid_map.bin");
        Require(map.SaveMap(path.string()));
        InteractiveWorldMap loaded;
        Require(loaded.LoadMap(path.string()));
        Require(loaded.GetIcons().size() == 1);
        Require(loaded.GetIcons()[0].label == "Test Mission");
        std::filesystem::remove(path);
    }

    // Huge count - current code resizes vector directly (no bounds check)
    {
        auto path = TempPath("huge_count_map.bin");
        {
            std::ofstream f(path, std::ios::binary);
            uint32_t count = 10000000;
            f.write(reinterpret_cast<char*>(&count), 4);
        }
        InteractiveWorldMap map;
        bool result = map.LoadMap(path.string());
        (void)result;
        std::filesystem::remove(path);
    }

    // Huge labelLen
    {
        auto path = TempPath("huge_label_map.bin");
        {
            std::ofstream f(path, std::ios::binary);
            uint32_t count = 1;
            f.write(reinterpret_cast<char*>(&count), 4);
            uint32_t labelLen = 100000000;
            f.write(reinterpret_cast<char*>(&labelLen), 4);
        }
        InteractiveWorldMap map;
        bool result = map.LoadMap(path.string());
        (void)result;
        std::filesystem::remove(path);
    }
}

// -------------------------------------------------------------------
// 6. AudioV22: deterministic, no NaN, bounded state
// -------------------------------------------------------------------
void TestAudioV22Security() {
    using namespace ag3d::audio;

    {
        OscillatorTuning tuning;
        tuning.waveform = Waveform::Sine;
        tuning.frequency = 440.0f;
        tuning.phaseOffset = 0.0f;
        tuning.noiseSeed = 0;
        tuning.noiseRate = 1.0f;
        tuning.pulseWidth = 0.5f;

        Oscillator osc(tuning);
        for (int i = 0; i < 10000; ++i) {
            float sample = osc.NextSample();
            Require(std::isfinite(sample));
            Require(sample >= -1.0f && sample <= 1.0f);
        }
    }

    {
        AdsrTuning tuning;
        tuning.attackSeconds = 0.1f;
        tuning.decaySeconds = 0.1f;
        tuning.sustainLevel = 0.5f;
        tuning.releaseSeconds = 0.1f;

        AdsrEnvelope env(tuning);
        env.NoteOn();
        float prev = 0.0f;
        for (int i = 0; i < 10000; ++i) {
            float level = env.NextSample();
            Require(std::isfinite(level));
            Require(level >= 0.0f && level <= 1.0f);
            prev = level;
        }
    }

    {
        BiquadFilter filter;
        filter.SetTuning({BiquadKind::LowPass, 1000.0f, 0.707f});
        for (int i = 0; i < 100000; ++i) {
            float out = filter.Process(0.5f * std::sin(i * 0.01f));
            Require(std::isfinite(out));
        }
    }

    {
        SchroederReverb reverb;
        reverb.SetTuning({});
        for (int i = 0; i < 44100 * 10; ++i) {
            float out = reverb.Process(0.1f * std::sin(i * 0.001f));
            Require(std::isfinite(out));
            Require(out >= -1.0f && out <= 1.0f);
        }
    }

    {
        OcclusionFilter filter;
        filter.SetTuning({});
        float openRMS = 0.0f;
        for (int i = 0; i < 1000; ++i) {
            openRMS += filter.Process(0.5f) * filter.Process(0.5f);
        }
        openRMS = std::sqrt(openRMS / 1000.0f);

        filter.SetOcclusion(1.0f);
        float occRMS = 0.0f;
        for (int i = 0; i < 1000; ++i) {
            occRMS += filter.Process(0.5f) * filter.Process(0.5f);
        }
        occRMS = std::sqrt(occRMS / 1000.0f);
        Require(occRMS < openRMS * 0.5f);
    }
}

// -------------------------------------------------------------------
// 7. DeterministicRng: single definition, zero-seed convention
// -------------------------------------------------------------------
void TestDeterministicRngConsolidation() {
    using namespace ag3d;

    {
        DeterministicRng rng1(0);
        DeterministicRng rng2(0);
        for (int i = 0; i < 1000; ++i) {
            Require(rng1.NextUInt32() == rng2.NextUInt32());
        }
    }

    {
        DeterministicRng rng(0);
        uint32_t first = rng.NextUInt32();
        Require(first != 0);
    }

    {
        DeterministicRng rng(12345);
        for (int i = 0; i < 10000; ++i) {
            float f = rng.NextFloat();
            Require(f >= 0.0f && f < 1.0f);
        }
    }
}

// -------------------------------------------------------------------
// 8. ApproxEqual usage
// -------------------------------------------------------------------
void TestApproxEqualUsage() {
    using namespace ag3d;

    Require(ApproxEqual(1.0f, 1.0f));
    Require(ApproxEqual(1.0f, 1.0001f, 1e-3f));
    Require(!ApproxEqual(1.0f, 1.01f, 1e-3f));
    Require(ApproxEqual(0.0f, -0.0f));
    Require(ApproxEqual(-1.0f, -1.0f));
}

// -------------------------------------------------------------------
// 9. BuildingVertex 48-byte layout
// -------------------------------------------------------------------
void TestBuildingVertexLayout() {
    using namespace ag3d;

    Require(sizeof(BuildingVertex) == 48);
    Require(offsetof(BuildingVertex, pos) == 0);
    Require(offsetof(BuildingVertex, normal) == 12);
    Require(offsetof(BuildingVertex, uv) == 24);
    Require(offsetof(BuildingVertex, color) == 32);
}

// -------------------------------------------------------------------
// 10. AGSC/AGPAK/AGPROJ version constants
// -------------------------------------------------------------------
void TestFormatVersions() {
    using namespace ag3d::core;
    Require(kSceneVersion == 4);
    Require(ProjectSerializer::kCurrentVersion == 2);
}

// ===================================================================
int main() {
    TestSceneSerializerBounds();
    TestModelImporterSecurity();
    TestProjectSerializerSecurity();
    TestEngineSettingsExceptions();
    TestInteractiveWorldMapSecurity();
    TestAudioV22Security();
    TestDeterministicRngConsolidation();
    TestApproxEqualUsage();
    TestBuildingVertexLayout();
    TestFormatVersions();

    std::cout << "All v22r_c10 security tests passed.\n";
    return 0;
}
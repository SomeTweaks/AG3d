#pragma once

#include "../../Core/Math/AGMath.h"
#include <string>
#include <vector>
#include <map>
#include <cstdint>

// Forward declaration for EngineSettings (defined in EngineSettings.h).
struct EngineSettings;

// ====================================================================
// ProjectSerializer: Single binary .agproj archive packaging all project data.
// ====================================================================

// -------------------------------------------------------------------
// Sub-archive types stored within the .agproj file.
// -------------------------------------------------------------------
enum class AgprojSection : uint32_t {
    None = 0,
    Terrain = 1,
    Models = 2,
    Interiors = 3,
    MapIcons = 4,
    Buildings = 5,
    Splines = 6,
    Vehicles = 7,
    Missions = 8,
    AudioBindings = 9,
    EngineSettings = 10,
    Count = 11
};

// -------------------------------------------------------------------
// Minimal terrain heightmap chunk snapshot.
// -------------------------------------------------------------------
struct AgprojTerrainChunk {
    Vector3 min_corner;
    Vector3 max_corner;
    uint32_t resolution;
};

// -------------------------------------------------------------------
// Model reference entry within the .agproj archive.
// -------------------------------------------------------------------
struct AgprojModelRef {
    std::string model_path;
    std::string agmat_path;
    Vector3 transform_position;
    Vector3 transform_rotation;
    Vector3 transform_scale;
};

// -------------------------------------------------------------------
// Interior zone entry.
// -------------------------------------------------------------------
struct AgprojInteriorZone {
    std::string id;
    int preset_type;
    Vector3 position;
    Vector3 dimensions;
    float rotation;
    std::map<std::string, Vector3> prop_overrides;
};

// -------------------------------------------------------------------
// Map icon entry.
// -------------------------------------------------------------------
struct AgprojMapIcon {
    int type;
    std::string id;
    Vector3 position;
    std::string label;
    float rotation;
};

// -------------------------------------------------------------------
// Building/prop entry.
// -------------------------------------------------------------------
struct AgprojBuilding {
    std::string id;
    std::string model_path;
    Vector3 position;
    Vector3 rotation;
    Vector3 scale;
    std::string interior_zone_id;
};

// -------------------------------------------------------------------
// Spline point entry.
// -------------------------------------------------------------------
struct AgprojSplinePoint {
    Vector3 position;
    float width;
    float road_type;
};

// -------------------------------------------------------------------
// Vehicle definition entry.
// -------------------------------------------------------------------
struct AgprojVehicle {
    std::string id;
    std::string model_path;
    Vector3 spawn_position;
    float heading;
};

// -------------------------------------------------------------------
// Mission/script entry.
// -------------------------------------------------------------------
struct AgprojMission {
    std::string id;
    std::string name;
};

// -------------------------------------------------------------------
// Audio binding entry.
// -------------------------------------------------------------------
struct AgprojAudioBinding {
    std::string sound_name;
    std::string wav_path;
    Vector3 position;
    bool loop_enabled;
};

// -------------------------------------------------------------------
// Main .agproj archive container.
// -------------------------------------------------------------------
struct AgprojArchive {
    uint32_t magic = 0x47504A41; // 'AGPJ' in little-endian
    uint32_t version = 1;
    uint32_t section_count = 0;

    struct SectionData {
        AgprojSection section;
        uint32_t offset;
        uint32_t size;
    };
    std::vector<SectionData> sections;
    std::vector<uint8_t> payload;
};

// -------------------------------------------------------------------
// All typed sections decoded from an .agproj archive. EngineSettings is
// decoded separately with DeserializeEngineSettingsPayload().
// -------------------------------------------------------------------
struct AgprojProjectData {
    std::vector<AgprojTerrainChunk> terrain_chunks;
    std::vector<AgprojModelRef> model_refs;
    std::vector<AgprojInteriorZone> interiors;
    std::vector<AgprojMapIcon> map_icons;
    std::vector<AgprojBuilding> buildings;
    std::vector<AgprojSplinePoint> splines;
    std::vector<AgprojVehicle> vehicles;
    std::vector<AgprojMission> missions;
    std::vector<AgprojAudioBinding> audio_bindings;
};

// ====================================================================
// ProjectSerializer namespace: declarations only; implementations in .cpp.
// ====================================================================
namespace ProjectSerializer {

// -------------------------------------------------------------------
// Locate a section's payload inside a loaded archive.
// Returns false when the section is absent or its recorded range is invalid.
// -------------------------------------------------------------------
bool FindSectionPayload(const AgprojArchive& archive, AgprojSection section,
                        const uint8_t*& data, uint32_t& size);

// -------------------------------------------------------------------
// Decode every typed section of a loaded archive. Missing sections are
// simply left empty; a malformed payload returns false.
// -------------------------------------------------------------------
bool ExtractArchiveSections(const AgprojArchive& archive, AgprojProjectData& out);

// -------------------------------------------------------------------
// Save the complete project archive to a .agproj file.
// Returns true on success.
// -------------------------------------------------------------------
bool SaveArchive(const AgprojArchive& archive, const std::string& filepath);

// -------------------------------------------------------------------
// Load a .agproj archive and populate the given structure.
// Returns true on success.
// -------------------------------------------------------------------
bool LoadArchive(AgprojArchive& archive, const std::string& filepath);

// -------------------------------------------------------------------
// Build a full .agproj archive from engine components.
// -------------------------------------------------------------------
AgprojArchive BuildArchive(
    const EngineSettings& engine_settings,
    const std::vector<AgprojTerrainChunk>& terrain_chunks,
    const std::vector<AgprojModelRef>& model_refs,
    const std::vector<AgprojInteriorZone>& interiors,
    const std::vector<AgprojMapIcon>& map_icons,
    const std::vector<AgprojBuilding>& buildings,
    const std::vector<AgprojSplinePoint>& splines,
    const std::vector<AgprojVehicle>& vehicles,
    const std::vector<AgprojMission>& missions,
    const std::vector<AgprojAudioBinding>& audio_bindings
);

// -------------------------------------------------------------------
// Serialize EngineSettings into a binary payload (uint8_t array).
// Returns the number of bytes written.
// -------------------------------------------------------------------
uint32_t SerializeEngineSettingsPayload(const EngineSettings& settings, uint8_t* out_buffer, uint32_t buffer_size);

// -------------------------------------------------------------------
// Deserialize EngineSettings binary payload back into EngineSettings.
// Returns the number of bytes read.
// -------------------------------------------------------------------
uint32_t DeserializeEngineSettingsPayload(const uint8_t* buffer, uint32_t buffer_size, EngineSettings& out_settings);

} // namespace ProjectSerializer
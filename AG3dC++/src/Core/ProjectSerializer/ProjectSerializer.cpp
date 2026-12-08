#include "ProjectSerializer.h"
#include "../EngineSettings/EngineSettings.h"
#include <algorithm>
#include <fstream>
#include <cstring>
#include <limits>

namespace {

// .agproj format:
//   v1 (legacy): magic, version, section_count, payload (no section table;
//                the payload is the single EngineSettings blob).
//   v2 (current): magic, version, section_count,
//                 section_count * { section, offset, size }, payload.
// All integers are native-endian u32, matching the original stub.
constexpr uint32_t kArchiveMagic = 0x47504A41;   // 'AGPJ'
constexpr uint32_t kLegacyVersion = 1;
constexpr uint32_t kCurrentVersion = 2;
constexpr uint32_t kSectionTableEntrySize = 12;
constexpr uint32_t kMaxStringLength = 1u << 20;  // guard against corrupt files

// -------------------------------------------------------------------
// Little-endian-agnostic append helpers (write native u32/f32, as v1 did).
// -------------------------------------------------------------------
struct BinaryWriter {
    std::vector<uint8_t>& bytes;

    void Raw(const void* data, uint32_t size) {
        const uint8_t* first = static_cast<const uint8_t*>(data);
        bytes.insert(bytes.end(), first, first + size);
    }
    void U32(uint32_t value) { Raw(&value, sizeof(value)); }
    void I32(int32_t value) { Raw(&value, sizeof(value)); }
    void F32(float value) { Raw(&value, sizeof(value)); }
    void U8(uint8_t value) { Raw(&value, sizeof(value)); }
    void Vec3(const Vector3& value) {
        F32(value.x); F32(value.y); F32(value.z);
    }
    void String(const std::string& value) {
        const uint32_t length = static_cast<uint32_t>(value.size());
        U32(length);
        if (length != 0) Raw(value.data(), length);
    }
};

struct BinaryReader {
    const uint8_t* data = nullptr;
    uint32_t size = 0;
    uint32_t offset = 0;
    bool ok = true;

    const uint8_t* Take(uint32_t count) {
        if (!ok || count > size - offset) {
            ok = false;
            return nullptr;
        }
        const uint8_t* result = data + offset;
        offset += count;
        return result;
    }
    uint32_t U32() {
        const uint8_t* bytes = Take(sizeof(uint32_t));
        uint32_t value = 0;
        if (bytes) std::memcpy(&value, bytes, sizeof(value));
        return value;
    }
    int32_t I32() { return static_cast<int32_t>(U32()); }
    float F32() {
        const uint8_t* bytes = Take(sizeof(float));
        float value = 0.0f;
        if (bytes) std::memcpy(&value, bytes, sizeof(value));
        return value;
    }
    uint8_t U8() {
        const uint8_t* bytes = Take(1);
        return bytes ? *bytes : 0;
    }
    Vector3 Vec3() { return {F32(), F32(), F32()}; }
    std::string String() {
        const uint32_t length = U32();
        if (!ok || length > kMaxStringLength) {
            ok = false;
            return {};
        }
        const uint8_t* bytes = Take(length);
        return bytes ? std::string(reinterpret_cast<const char*>(bytes), length) : std::string{};
    }
};

// -------------------------------------------------------------------
// Per-section serializers. Every section starts with a u32 element count
// so a reader can skip a section it does not understand.
// -------------------------------------------------------------------
std::vector<uint8_t> SerializeTerrainChunks(const std::vector<AgprojTerrainChunk>& items) {
    std::vector<uint8_t> bytes;
    BinaryWriter w{bytes};
    w.U32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.Vec3(item.min_corner);
        w.Vec3(item.max_corner);
        w.U32(item.resolution);
    }
    return bytes;
}

bool DeserializeTerrainChunks(const uint8_t* data, uint32_t size, std::vector<AgprojTerrainChunk>& out) {
    BinaryReader r{data, size, 0, true};
    const uint32_t count = r.U32();
    if (!r.ok || count > size / 28u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        AgprojTerrainChunk item{};
        item.min_corner = r.Vec3();
        item.max_corner = r.Vec3();
        item.resolution = r.U32();
        if (!r.ok) return false;
        out.push_back(item);
    }
    return r.ok;
}

std::vector<uint8_t> SerializeModelRefs(const std::vector<AgprojModelRef>& items) {
    std::vector<uint8_t> bytes;
    BinaryWriter w{bytes};
    w.U32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.String(item.model_path);
        w.String(item.agmat_path);
        w.Vec3(item.transform_position);
        w.Vec3(item.transform_rotation);
        w.Vec3(item.transform_scale);
    }
    return bytes;
}

bool DeserializeModelRefs(const uint8_t* data, uint32_t size, std::vector<AgprojModelRef>& out) {
    BinaryReader r{data, size, 0, true};
    const uint32_t count = r.U32();
    if (!r.ok || count > size / 12u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        AgprojModelRef item{};
        item.model_path = r.String();
        item.agmat_path = r.String();
        item.transform_position = r.Vec3();
        item.transform_rotation = r.Vec3();
        item.transform_scale = r.Vec3();
        if (!r.ok) return false;
        out.push_back(std::move(item));
    }
    return r.ok;
}

std::vector<uint8_t> SerializeInteriors(const std::vector<AgprojInteriorZone>& items) {
    std::vector<uint8_t> bytes;
    BinaryWriter w{bytes};
    w.U32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.String(item.id);
        w.I32(item.preset_type);
        w.Vec3(item.position);
        w.Vec3(item.dimensions);
        w.F32(item.rotation);
        w.U32(static_cast<uint32_t>(item.prop_overrides.size()));
        for (const auto& [key, value] : item.prop_overrides) {
            w.String(key);
            w.Vec3(value);
        }
    }
    return bytes;
}

bool DeserializeInteriors(const uint8_t* data, uint32_t size, std::vector<AgprojInteriorZone>& out) {
    BinaryReader r{data, size, 0, true};
    const uint32_t count = r.U32();
    if (!r.ok || count > size / 12u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        AgprojInteriorZone item{};
        item.id = r.String();
        item.preset_type = r.I32();
        item.position = r.Vec3();
        item.dimensions = r.Vec3();
        item.rotation = r.F32();
        const uint32_t overrideCount = r.U32();
        if (!r.ok || overrideCount > size / 8u) return false;
        for (uint32_t j = 0; j < overrideCount; ++j) {
            std::string key = r.String();
            Vector3 value = r.Vec3();
            if (!r.ok) return false;
            item.prop_overrides[std::move(key)] = value;
        }
        out.push_back(std::move(item));
    }
    return r.ok;
}

std::vector<uint8_t> SerializeMapIcons(const std::vector<AgprojMapIcon>& items) {
    std::vector<uint8_t> bytes;
    BinaryWriter w{bytes};
    w.U32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.I32(item.type);
        w.String(item.id);
        w.Vec3(item.position);
        w.String(item.label);
        w.F32(item.rotation);
    }
    return bytes;
}

bool DeserializeMapIcons(const uint8_t* data, uint32_t size, std::vector<AgprojMapIcon>& out) {
    BinaryReader r{data, size, 0, true};
    const uint32_t count = r.U32();
    if (!r.ok || count > size / 12u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        AgprojMapIcon item{};
        item.type = r.I32();
        item.id = r.String();
        item.position = r.Vec3();
        item.label = r.String();
        item.rotation = r.F32();
        if (!r.ok) return false;
        out.push_back(std::move(item));
    }
    return r.ok;
}

std::vector<uint8_t> SerializeBuildings(const std::vector<AgprojBuilding>& items) {
    std::vector<uint8_t> bytes;
    BinaryWriter w{bytes};
    w.U32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.String(item.id);
        w.String(item.model_path);
        w.Vec3(item.position);
        w.Vec3(item.rotation);
        w.Vec3(item.scale);
        w.String(item.interior_zone_id);
    }
    return bytes;
}

bool DeserializeBuildings(const uint8_t* data, uint32_t size, std::vector<AgprojBuilding>& out) {
    BinaryReader r{data, size, 0, true};
    const uint32_t count = r.U32();
    if (!r.ok || count > size / 12u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        AgprojBuilding item{};
        item.id = r.String();
        item.model_path = r.String();
        item.position = r.Vec3();
        item.rotation = r.Vec3();
        item.scale = r.Vec3();
        item.interior_zone_id = r.String();
        if (!r.ok) return false;
        out.push_back(std::move(item));
    }
    return r.ok;
}

std::vector<uint8_t> SerializeSplines(const std::vector<AgprojSplinePoint>& items) {
    std::vector<uint8_t> bytes;
    BinaryWriter w{bytes};
    w.U32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.Vec3(item.position);
        w.F32(item.width);
        w.F32(item.road_type);
    }
    return bytes;
}

bool DeserializeSplines(const uint8_t* data, uint32_t size, std::vector<AgprojSplinePoint>& out) {
    BinaryReader r{data, size, 0, true};
    const uint32_t count = r.U32();
    if (!r.ok || count > size / 20u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        AgprojSplinePoint item{};
        item.position = r.Vec3();
        item.width = r.F32();
        item.road_type = r.F32();
        if (!r.ok) return false;
        out.push_back(item);
    }
    return r.ok;
}

std::vector<uint8_t> SerializeVehicles(const std::vector<AgprojVehicle>& items) {
    std::vector<uint8_t> bytes;
    BinaryWriter w{bytes};
    w.U32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.String(item.id);
        w.String(item.model_path);
        w.Vec3(item.spawn_position);
        w.F32(item.heading);
    }
    return bytes;
}

bool DeserializeVehicles(const uint8_t* data, uint32_t size, std::vector<AgprojVehicle>& out) {
    BinaryReader r{data, size, 0, true};
    const uint32_t count = r.U32();
    if (!r.ok || count > size / 12u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        AgprojVehicle item{};
        item.id = r.String();
        item.model_path = r.String();
        item.spawn_position = r.Vec3();
        item.heading = r.F32();
        if (!r.ok) return false;
        out.push_back(std::move(item));
    }
    return r.ok;
}

std::vector<uint8_t> SerializeMissions(const std::vector<AgprojMission>& items) {
    std::vector<uint8_t> bytes;
    BinaryWriter w{bytes};
    w.U32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.String(item.id);
        w.String(item.name);
    }
    return bytes;
}

bool DeserializeMissions(const uint8_t* data, uint32_t size, std::vector<AgprojMission>& out) {
    BinaryReader r{data, size, 0, true};
    const uint32_t count = r.U32();
    if (!r.ok || count > size / 8u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        AgprojMission item{};
        item.id = r.String();
        item.name = r.String();
        if (!r.ok) return false;
        out.push_back(std::move(item));
    }
    return r.ok;
}

std::vector<uint8_t> SerializeAudioBindings(const std::vector<AgprojAudioBinding>& items) {
    std::vector<uint8_t> bytes;
    BinaryWriter w{bytes};
    w.U32(static_cast<uint32_t>(items.size()));
    for (const auto& item : items) {
        w.String(item.sound_name);
        w.String(item.wav_path);
        w.Vec3(item.position);
        w.U8(item.loop_enabled ? 1 : 0);
    }
    return bytes;
}

bool DeserializeAudioBindings(const uint8_t* data, uint32_t size, std::vector<AgprojAudioBinding>& out) {
    BinaryReader r{data, size, 0, true};
    const uint32_t count = r.U32();
    if (!r.ok || count > size / 8u) return false;
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        AgprojAudioBinding item{};
        item.sound_name = r.String();
        item.wav_path = r.String();
        item.position = r.Vec3();
        item.loop_enabled = r.U8() != 0;
        if (!r.ok) return false;
        out.push_back(std::move(item));
    }
    return r.ok;
}

template <typename T>
void AppendVector(AgprojArchive& archive, AgprojSection section,
                  const std::vector<T>& items,
                  std::vector<uint8_t> (*serializer)(const std::vector<T>&)) {
    const std::vector<uint8_t> bytes = serializer(items);
    if (bytes.empty()) return;
    const uint32_t offset = static_cast<uint32_t>(archive.payload.size());
    archive.payload.insert(archive.payload.end(), bytes.begin(), bytes.end());
    archive.sections.push_back({section, offset, static_cast<uint32_t>(bytes.size())});
}

} // namespace

// -------------------------------------------------------------------
// Append a section's serialized data to the archive payload.
// Returns the offset where the data was written.
// -------------------------------------------------------------------
uint32_t AppendSection(AgprojArchive& archive, AgprojSection section, const uint8_t* data, uint32_t size) {
    const uint32_t offset = static_cast<uint32_t>(archive.payload.size());
    archive.payload.resize(offset + size);
    if (size != 0) std::copy(data, data + size, archive.payload.begin() + offset);
    archive.section_count++;
    archive.sections.push_back({section, offset, size});
    return offset;
}

// -------------------------------------------------------------------
// Save the complete project archive to a .agproj file (format v2).
// -------------------------------------------------------------------
bool ProjectSerializer::SaveArchive(const AgprojArchive& archive, const std::string& filepath) {
    std::ofstream f(filepath, std::ios::binary);
    if (!f.is_open()) return false;

    const uint32_t magic = kArchiveMagic;
    const uint32_t version = kCurrentVersion;
    const uint32_t count = static_cast<uint32_t>(archive.sections.size());
    f.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    f.write(reinterpret_cast<const char*>(&version), sizeof(version));
    f.write(reinterpret_cast<const char*>(&count), sizeof(count));

    for (const AgprojArchive::SectionData& entry : archive.sections) {
        const uint32_t section = static_cast<uint32_t>(entry.section);
        f.write(reinterpret_cast<const char*>(&section), sizeof(section));
        f.write(reinterpret_cast<const char*>(&entry.offset), sizeof(entry.offset));
        f.write(reinterpret_cast<const char*>(&entry.size), sizeof(entry.size));
    }
    if (!archive.payload.empty()) {
        f.write(reinterpret_cast<const char*>(archive.payload.data()),
                static_cast<std::streamsize>(archive.payload.size()));
    }
    f.close();
    return f.good();
}

// -------------------------------------------------------------------
// Load a .agproj archive. v1 (header + EngineSettings payload only) and
// v2 (header + section table + payload) are both accepted.
// -------------------------------------------------------------------
bool ProjectSerializer::LoadArchive(AgprojArchive& archive, const std::string& filepath) {
    std::ifstream f(filepath, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    const std::streamsize fileSize = f.tellg();
    if (fileSize < 12) return false;
    f.seekg(0, std::ios::beg);

    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t count = 0;
    f.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    f.read(reinterpret_cast<char*>(&version), sizeof(version));
    f.read(reinterpret_cast<char*>(&count), sizeof(count));
    if (!f.good() || magic != kArchiveMagic) return false;

    AgprojArchive loaded;
    loaded.magic = magic;
    loaded.version = version;

    if (version == kLegacyVersion) {
        // Legacy files have no section table. Their payload is the single
        // EngineSettings blob written by the original stub.
        const std::streamsize remaining = fileSize - 12;
        if (remaining < 0 || remaining > std::numeric_limits<uint32_t>::max()) return false;
        loaded.payload.resize(static_cast<std::size_t>(remaining));
        if (remaining != 0) {
            f.read(reinterpret_cast<char*>(loaded.payload.data()), remaining);
            if (!f.good()) return false;
        }
        if (!loaded.payload.empty()) {
            loaded.sections.push_back({AgprojSection::EngineSettings, 0,
                                       static_cast<uint32_t>(loaded.payload.size())});
        }
    } else if (version == kCurrentVersion) {
        if (count > static_cast<uint32_t>((fileSize - 12) / kSectionTableEntrySize)) return false;
        loaded.sections.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t section = 0;
            uint32_t offset = 0;
            uint32_t size = 0;
            f.read(reinterpret_cast<char*>(&section), sizeof(section));
            f.read(reinterpret_cast<char*>(&offset), sizeof(offset));
            f.read(reinterpret_cast<char*>(&size), sizeof(size));
            if (!f.good()) return false;
            if (section >= static_cast<uint32_t>(AgprojSection::Count)) return false;
            loaded.sections.push_back({static_cast<AgprojSection>(section), offset, size});
        }
        const std::streamsize remaining = fileSize - 12 - static_cast<std::streamsize>(count) * kSectionTableEntrySize;
        if (remaining < 0 || remaining > std::numeric_limits<uint32_t>::max()) return false;
        loaded.payload.resize(static_cast<std::size_t>(remaining));
        if (remaining != 0) {
            f.read(reinterpret_cast<char*>(loaded.payload.data()), remaining);
            if (!f.good()) return false;
        }
        const uint32_t payloadSize = static_cast<uint32_t>(loaded.payload.size());
        for (const AgprojArchive::SectionData& entry : loaded.sections) {
            if (entry.offset > payloadSize || entry.size > payloadSize - entry.offset) return false;
        }
    } else {
        return false; // Unknown future version: fail explicitly, never guess a layout.
    }

    loaded.section_count = static_cast<uint32_t>(loaded.sections.size());
    archive = std::move(loaded);
    return true;
}

bool ProjectSerializer::FindSectionPayload(const AgprojArchive& archive, AgprojSection section,
                                           const uint8_t*& data, uint32_t& size) {
    const uint32_t payloadSize = static_cast<uint32_t>(archive.payload.size());
    for (const AgprojArchive::SectionData& entry : archive.sections) {
        if (entry.section != section) continue;
        if (entry.offset > payloadSize || entry.size > payloadSize - entry.offset) return false;
        data = archive.payload.data() + entry.offset;
        size = entry.size;
        return true;
    }
    data = nullptr;
    size = 0;
    return false;
}

bool ProjectSerializer::ExtractArchiveSections(const AgprojArchive& archive, AgprojProjectData& out) {
    const uint8_t* data = nullptr;
    uint32_t size = 0;

    auto extract = [&](AgprojSection section, auto deserializer, auto& destination) {
        if (!FindSectionPayload(archive, section, data, size)) return true; // absent section is valid
        return deserializer(data, size, destination);
    };

    if (!extract(AgprojSection::Terrain, DeserializeTerrainChunks, out.terrain_chunks)) return false;
    if (!extract(AgprojSection::Models, DeserializeModelRefs, out.model_refs)) return false;
    if (!extract(AgprojSection::Interiors, DeserializeInteriors, out.interiors)) return false;
    if (!extract(AgprojSection::MapIcons, DeserializeMapIcons, out.map_icons)) return false;
    if (!extract(AgprojSection::Buildings, DeserializeBuildings, out.buildings)) return false;
    if (!extract(AgprojSection::Splines, DeserializeSplines, out.splines)) return false;
    if (!extract(AgprojSection::Vehicles, DeserializeVehicles, out.vehicles)) return false;
    if (!extract(AgprojSection::Missions, DeserializeMissions, out.missions)) return false;
    if (!extract(AgprojSection::AudioBindings, DeserializeAudioBindings, out.audio_bindings)) return false;
    return true;
}

// -------------------------------------------------------------------
// Build a full .agproj archive from engine components.
// -------------------------------------------------------------------
AgprojArchive ProjectSerializer::BuildArchive(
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
) {
    AgprojArchive archive;
    archive.magic = kArchiveMagic;
    archive.version = kCurrentVersion;
    archive.section_count = 0;

    uint8_t payload_buffer[256] = { 0 };
    const uint32_t bytes_written = SerializeEngineSettingsPayload(engine_settings, payload_buffer, sizeof(payload_buffer));
    AppendSection(archive, AgprojSection::EngineSettings, payload_buffer, bytes_written);

    // Each remaining section is count-prefixed, so future versions can skip
    // sections they do not understand without breaking older readers.
    AppendVector(archive, AgprojSection::Terrain, terrain_chunks, SerializeTerrainChunks);
    AppendVector(archive, AgprojSection::Models, model_refs, SerializeModelRefs);
    AppendVector(archive, AgprojSection::Interiors, interiors, SerializeInteriors);
    AppendVector(archive, AgprojSection::MapIcons, map_icons, SerializeMapIcons);
    AppendVector(archive, AgprojSection::Buildings, buildings, SerializeBuildings);
    AppendVector(archive, AgprojSection::Splines, splines, SerializeSplines);
    AppendVector(archive, AgprojSection::Vehicles, vehicles, SerializeVehicles);
    AppendVector(archive, AgprojSection::Missions, missions, SerializeMissions);
    AppendVector(archive, AgprojSection::AudioBindings, audio_bindings, SerializeAudioBindings);

    archive.section_count = static_cast<uint32_t>(archive.sections.size());
    return archive;
}

// -------------------------------------------------------------------
// Serialize EngineSettings into a binary payload.
// -------------------------------------------------------------------
uint32_t ProjectSerializer::SerializeEngineSettingsPayload(const EngineSettings& settings, uint8_t* out_buffer, uint32_t buffer_size) {
    constexpr uint32_t expected_size = sizeof(EngineSettings);
    if (buffer_size < expected_size || out_buffer == nullptr) return 0;
    std::memcpy(out_buffer, &settings, expected_size);
    return expected_size;
}

// -------------------------------------------------------------------
// Deserialize EngineSettings binary payload.
// -------------------------------------------------------------------
uint32_t ProjectSerializer::DeserializeEngineSettingsPayload(const uint8_t* buffer, uint32_t buffer_size, EngineSettings& out_settings) {
    constexpr uint32_t expected_size = sizeof(EngineSettings);
    if (buffer_size < expected_size || buffer == nullptr) return 0;
    std::memcpy(&out_settings, buffer, expected_size);
    return expected_size;
}

#include "SceneSerializer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <type_traits>

namespace ag3d::core {
namespace {

constexpr std::uint32_t kVersion = 1;
constexpr std::uint32_t kSceneVersion = 4;
constexpr std::size_t kMaxFileBytes = 2ull * 1024ull * 1024ull * 1024ull;
constexpr std::uint32_t kMaxEntities = 100000;
constexpr std::uint32_t kMaxRoads = 100000;
constexpr std::uint32_t kMaxCityLots = 250000;
constexpr std::uint32_t kMaxBuildings = 200000;
constexpr std::uint32_t kMaxBuildingImpacts = 1000000;
constexpr std::uint32_t kMaxPoints = 1000000;
constexpr std::uint32_t kMaxTrafficLaneNodes = 1000000;
constexpr std::uint32_t kMaxTrafficLaneSplines = 1000000;
constexpr std::size_t kMaxTrafficLanePoints = 10000000;
constexpr std::uint32_t kMaxStrings = 100000;
constexpr std::uint32_t kMaxStringBytes = 1024 * 1024;
constexpr std::uint32_t kMaxAssetEntries = 100000;

constexpr std::array<std::uint8_t, 8> kSceneMagic{
    'A', 'G', 'S', 'C', '\r', '\n', 0x1a, 0};
constexpr std::array<std::uint8_t, 8> kPackageMagic{
    'A', 'G', 'P', 'A', 'K', '\r', '\n', 0x1a};
constexpr std::array<std::uint8_t, 8> kMeshMagic{
    'A', 'G', 'M', 'E', 'S', 'H', '\r', '\n'};
constexpr std::array<std::uint8_t, 8> kTextureMagic{
    'A', 'G', 'T', 'E', 'X', '\r', '\n', 0x1a};

class Writer {
public:
    void U32(std::uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8)
            bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }

    void U64(std::uint64_t value) {
        for (unsigned shift = 0; shift < 64; shift += 8)
            bytes.push_back(static_cast<std::uint8_t>(value >> shift));
    }

    void F32(float value) {
        if (!std::isfinite(value))
            valid = false;
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        U32(bits);
    }

    bool String(const std::string& value) {
        if (value.size() > kMaxStringBytes)
            return false;
        U32(static_cast<std::uint32_t>(value.size()));
        bytes.insert(bytes.end(), value.begin(), value.end());
        return true;
    }

    void Raw(const std::uint8_t* data, std::size_t size) {
        if (size == 0)
            return;
        bytes.insert(bytes.end(), data, data + size);
    }

    std::vector<std::uint8_t> bytes;
    bool valid = true;
};

class Reader {
public:
    Reader(const std::uint8_t* data, std::size_t size)
        : m_data(data), m_size(size) {}

    bool U32(std::uint32_t& value) {
        if (!Has(4))
            return false;
        value = static_cast<std::uint32_t>(m_data[m_offset]) |
                (static_cast<std::uint32_t>(m_data[m_offset + 1]) << 8) |
                (static_cast<std::uint32_t>(m_data[m_offset + 2]) << 16) |
                (static_cast<std::uint32_t>(m_data[m_offset + 3]) << 24);
        m_offset += 4;
        return true;
    }

    bool U64(std::uint64_t& value) {
        if (!Has(8))
            return false;
        value = 0;
        for (unsigned i = 0; i < 8; ++i)
            value |= static_cast<std::uint64_t>(m_data[m_offset + i]) << (8 * i);
        m_offset += 8;
        return true;
    }

    bool F32(float& value) {
        std::uint32_t bits = 0;
        if (!U32(bits))
            return false;
        std::memcpy(&value, &bits, sizeof(value));
        return std::isfinite(value);
    }

    bool String(std::string& value) {
        std::uint32_t length = 0;
        if (!U32(length) || length > kMaxStringBytes || !Has(length))
            return false;
        value.assign(reinterpret_cast<const char*>(m_data + m_offset), length);
        m_offset += length;
        return true;
    }

    bool Raw(std::uint8_t* output, std::size_t size) {
        if (!Has(size))
            return false;
        std::memcpy(output, m_data + m_offset, size);
        m_offset += size;
        return true;
    }

    bool Skip(std::size_t size) {
        if (!Has(size))
            return false;
        m_offset += size;
        return true;
    }

    [[nodiscard]] std::size_t Offset() const { return m_offset; }
    [[nodiscard]] std::size_t Remaining() const { return m_size - m_offset; }

private:
    bool Has(std::size_t size) const {
        return size <= m_size - m_offset;
    }

    const std::uint8_t* m_data;
    std::size_t m_size;
    std::size_t m_offset = 0;
};

bool ReadFile(const std::filesystem::path& path,
              std::vector<std::uint8_t>& bytes, std::string& error) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        error = "Unable to open file for reading: " + path.string();
        return false;
    }
    const std::streamoff length = file.tellg();
    if (length < 0 || static_cast<std::uint64_t>(length) > kMaxFileBytes) {
        error = "File size is invalid or exceeds the 2 GiB limit.";
        return false;
    }
    bytes.resize(static_cast<std::size_t>(length));
    file.seekg(0, std::ios::beg);
    if (!bytes.empty() &&
        !file.read(reinterpret_cast<char*>(bytes.data()), length)) {
        error = "Failed while reading file: " + path.string();
        return false;
    }
    return true;
}

bool WriteFile(const std::filesystem::path& path,
               const std::vector<std::uint8_t>& bytes, std::string& error) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "Unable to open file for writing: " + path.string();
        return false;
    }
    if (!bytes.empty())
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    file.flush();
    if (!file) {
        error = "Failed while writing file: " + path.string();
        return false;
    }
    return true;
}

template <std::size_t N>
void WriteFloats(Writer& writer, const std::array<float, N>& values) {
    for (float value : values)
        writer.F32(value);
}

template <std::size_t N>
bool ReadFloats(Reader& reader, std::array<float, N>& values) {
    for (float& value : values) {
        if (!reader.F32(value))
            return false;
    }
    return true;
}

bool ValidCount(std::uint32_t count, std::uint32_t limit) {
    return count <= limit;
}

bool SerializeScenePayload(const SceneDocument& scene, Writer& writer) {
    const SceneTerrain& terrain = scene.terrain;
    const std::uint64_t expectedHeightCount =
        static_cast<std::uint64_t>(terrain.resolution) * terrain.resolution;
    if (terrain.resolution > 0 &&
        (terrain.heightmap.size() != expectedHeightCount ||
         (!terrain.splatmap.empty() && terrain.splatmap.size() != 256u * 256u)))
        return false;
    if (terrain.resolution == 0 &&
        (!terrain.heightmap.empty() || !terrain.splatmap.empty()))
        return false;
    if (scene.entities.size() > kMaxEntities ||
        scene.roads.size() > kMaxRoads ||
        scene.cityLots.size() > kMaxCityLots ||
        scene.cityBoundary.size() > 4096 ||
        (scene.cityBoundaryClosed && scene.cityBoundary.size() < 3) ||
        scene.trafficLaneNodes.size() > kMaxTrafficLaneNodes ||
        scene.trafficLaneSplines.size() > kMaxTrafficLaneSplines ||
        scene.assetArchives.size() > kMaxStrings)
        return false;
    if (!std::isfinite(scene.cityGridSpacing) ||
        !std::isfinite(scene.cityGridAngle) ||
        !std::isfinite(scene.cityLineJitter) ||
        !std::isfinite(scene.citySidewalkWidth) ||
        !std::isfinite(scene.cityShoulderWidth) ||
        scene.cityGridSpacing < 40.0f || scene.cityGridSpacing > 250.0f ||
        std::fabs(scene.cityGridAngle) > 3.14159265f ||
        scene.cityLineJitter < 0.0f || scene.cityLineJitter > 20.0f ||
        scene.citySidewalkWidth < 0.5f || scene.citySidewalkWidth > 6.0f ||
        scene.cityShoulderWidth < 0.0f || scene.cityShoulderWidth > 20.0f ||
        scene.cityDistrictType > 3 || scene.cityAvenueEvery < 2 ||
        scene.cityAvenueEvery > 12 || scene.cityLotsPerBlockSide < 1 ||
        scene.cityLotsPerBlockSide > 8)
        return false;
    if (scene.water.exists &&
        (scene.water.sizeX <= 0.0f || scene.water.sizeZ <= 0.0f))
        return false;

    writer.F32(terrain.width);
    writer.F32(terrain.depth);
    writer.F32(terrain.heightScale);
    writer.U32(terrain.resolution);
    writer.U64(terrain.heightmap.size());
    for (float height : terrain.heightmap)
        writer.F32(height);
    writer.U64(terrain.splatmap.size());
    for (const auto& weight : terrain.splatmap)
        WriteFloats(writer, weight);

    writer.U32(scene.water.exists ? 1u : 0u);
    writer.F32(scene.water.level);
    writer.F32(scene.water.sizeX);
    writer.F32(scene.water.sizeZ);
    WriteFloats(writer, scene.water.color);
    writer.F32(scene.water.opacity);
    writer.F32(scene.water.waveHeight);
    writer.F32(scene.water.waveSpeed);
    writer.F32(scene.water.waveScale);
    if (scene.water.paint.size() != 0 &&
        scene.water.paint.size() != 128u * 128u)
        return false;
    writer.U64(scene.water.paint.size());
    for (const auto& texel : scene.water.paint)
        WriteFloats(writer, texel);

    WriteFloats(writer, scene.environment.sunDirection);
    WriteFloats(writer, scene.environment.sunColor);
    WriteFloats(writer, scene.environment.ambient);
    WriteFloats(writer, scene.environment.fogColor);
    writer.F32(scene.environment.exposure);
    writer.F32(scene.environment.fogDensity);
    writer.F32(scene.environment.fogHeightFalloff);
    writer.F32(scene.environment.fogAmount);
    WriteFloats(writer, scene.environment.windDirection);
    writer.F32(scene.environment.windSpeed);
    writer.F32(scene.environment.windGust);
    writer.F32(scene.environment.windTurbulence);

    WriteFloats(writer, scene.cameraPosition);
    writer.F32(scene.cameraYaw);
    writer.F32(scene.cameraPitch);

    writer.U32(static_cast<std::uint32_t>(scene.entities.size()));
    for (const SceneEntity& entity : scene.entities) {
        if (entity.containerType > 2)
            return false;
        if (!writer.String(entity.name) || !writer.String(entity.sourcePath) ||
            !writer.String(entity.albedoPath) || !writer.String(entity.kind))
            return false;
        WriteFloats(writer, entity.position);
        WriteFloats(writer, entity.rotation);
        WriteFloats(writer, entity.scale);
        WriteFloats(writer, entity.tint);
        writer.U32(entity.visible ? 1u : 0u);
        writer.F32(entity.audioRadius);
        writer.U32(entity.hasMaterialContainer ? 1u : 0u);
        writer.F32(entity.containerCapacity);
        writer.F32(entity.containerFill);
        writer.U32(entity.containerType);
        writer.F32(entity.pourAngleThreshold);
    }

    writer.U32(static_cast<std::uint32_t>(scene.roads.size()));
    for (const SceneRoadSpline& road : scene.roads) {
        if (road.points.size() > kMaxPoints || !writer.String(road.name))
            return false;
        writer.U32(static_cast<std::uint32_t>(road.points.size()));
        for (const SceneRoadPoint& point : road.points) {
            WriteFloats(writer, point.position);
            writer.F32(point.width);
            writer.F32(point.roadType);
        }
    }

    writer.U32(static_cast<std::uint32_t>(scene.cityLots.size()));
    for (const SceneCityLot& lot : scene.cityLots) {
        if (lot.boundary.size() > kMaxPoints || lot.districtType > 3 ||
            !writer.String(lot.name))
            return false;
        writer.U32(static_cast<std::uint32_t>(lot.boundary.size()));
        for (const auto& point : lot.boundary)
            WriteFloats(writer, point);
        WriteFloats(writer, lot.frontDirection);
        WriteFloats(writer, lot.boundsMinimum);
        WriteFloats(writer, lot.boundsMaximum);
        writer.U32(lot.districtType);
    }

    writer.U32(static_cast<std::uint32_t>(scene.assetArchives.size()));
    for (const std::string& archive : scene.assetArchives) {
        if (!writer.String(archive))
            return false;
    }
    writer.U32(static_cast<std::uint32_t>(scene.cityBoundary.size()));
    for (const auto& point : scene.cityBoundary)
        WriteFloats(writer, point);
    writer.U32(scene.cityBoundaryClosed ? 1u : 0u);
    writer.F32(scene.cityGridSpacing);
    writer.F32(scene.cityGridAngle);
    writer.F32(scene.cityLineJitter);
    writer.F32(scene.citySidewalkWidth);
    writer.F32(scene.cityShoulderWidth);
    writer.U32(scene.cityAvenueEvery);
    writer.U32(scene.cityLotsPerBlockSide);
    writer.U32(scene.cityGridSeed);
    writer.U32(scene.cityDistrictType);
    writer.U32(static_cast<std::uint32_t>(scene.trafficLaneNodes.size()));
    for (const SceneTrafficLaneNode& node : scene.trafficLaneNodes) {
        WriteFloats(writer, node.position);
        writer.U32(node.intersectionIndex);
        writer.U32(node.boundary ? 1u : 0u);
    }
    writer.U32(static_cast<std::uint32_t>(scene.trafficLaneSplines.size()));
    std::size_t totalLanePoints = 0;
    for (const SceneTrafficLaneSpline& spline : scene.trafficLaneSplines) {
        if (spline.fromNode >= scene.trafficLaneNodes.size() ||
            spline.toNode >= scene.trafficLaneNodes.size() ||
            spline.roadType > 4 || spline.points.size() < 2 ||
            spline.points.size() > kMaxPoints ||
            totalLanePoints > kMaxTrafficLanePoints - spline.points.size())
            return false;
        totalLanePoints += spline.points.size();
        writer.U32(spline.fromNode);
        writer.U32(spline.toNode);
        writer.U32(spline.roadType);
        writer.U32(spline.turn ? 1u : 0u);
        writer.U32(static_cast<std::uint32_t>(spline.points.size()));
        for (const auto& point : spline.points)
            WriteFloats(writer, point);
    }
    if (scene.buildings.size() > kMaxBuildings)
        return false;
    writer.U32(static_cast<std::uint32_t>(scene.buildings.size()));
    for (const SceneBuilding& building : scene.buildings) {
        if (building.impacts.size() > kMaxBuildingImpacts)
            return false;
        writer.U32(building.style);
        writer.U32(building.seed);
        WriteFloats(writer, building.position);
        writer.F32(building.yawRadians);
        writer.F32(building.footprintWidth);
        writer.F32(building.footprintDepth);
        writer.U32(static_cast<std::uint32_t>(building.floors));
        writer.F32(building.litFraction);
        writer.U32(static_cast<std::uint32_t>(building.impacts.size()));
        for (const auto& impact : building.impacts)
            WriteFloats(writer, impact);
    }
    return writer.valid;
}

bool DeserializeScenePayload(Reader& reader, SceneDocument& scene,
                             std::uint32_t version) {
    SceneDocument parsed;
    std::uint64_t count64 = 0;
    if (!reader.F32(parsed.terrain.width) ||
        !reader.F32(parsed.terrain.depth) ||
        !reader.F32(parsed.terrain.heightScale) ||
        !reader.U32(parsed.terrain.resolution) ||
        !reader.U64(count64) || count64 > 16777216)
        return false;
    if (parsed.terrain.resolution > 0 &&
        (parsed.terrain.width <= 0.0f || parsed.terrain.depth <= 0.0f))
        return false;
    const std::uint64_t expected =
        static_cast<std::uint64_t>(parsed.terrain.resolution) *
        parsed.terrain.resolution;
    if ((parsed.terrain.resolution == 0 && count64 != 0) ||
        (parsed.terrain.resolution != 0 && count64 != expected))
        return false;
    parsed.terrain.heightmap.resize(static_cast<std::size_t>(count64));
    for (float& height : parsed.terrain.heightmap) {
        if (!reader.F32(height))
            return false;
    }
    if (!reader.U64(count64) ||
        (count64 != 0 && count64 != 256u * 256u))
        return false;
    parsed.terrain.splatmap.resize(static_cast<std::size_t>(count64));
    for (auto& weight : parsed.terrain.splatmap) {
        if (!ReadFloats(reader, weight))
            return false;
    }

    std::uint32_t flag = 0;
    if (!reader.U32(flag) || flag > 1)
        return false;
    parsed.water.exists = flag != 0;
    if (!reader.F32(parsed.water.level) ||
        !reader.F32(parsed.water.sizeX) ||
        !reader.F32(parsed.water.sizeZ) ||
        !ReadFloats(reader, parsed.water.color) ||
        !reader.F32(parsed.water.opacity) ||
        !reader.F32(parsed.water.waveHeight) ||
        !reader.F32(parsed.water.waveSpeed) ||
        !reader.F32(parsed.water.waveScale) ||
        !reader.U64(count64) ||
        (count64 != 0 && count64 != 128u * 128u))
        return false;
    if (parsed.water.exists &&
        (parsed.water.sizeX <= 0.0f || parsed.water.sizeZ <= 0.0f))
        return false;
    parsed.water.paint.resize(static_cast<std::size_t>(count64));
    for (auto& texel : parsed.water.paint) {
        if (!ReadFloats(reader, texel))
            return false;
    }

    if (!ReadFloats(reader, parsed.environment.sunDirection) ||
        !ReadFloats(reader, parsed.environment.sunColor) ||
        !ReadFloats(reader, parsed.environment.ambient) ||
        !ReadFloats(reader, parsed.environment.fogColor) ||
        !reader.F32(parsed.environment.exposure) ||
        !reader.F32(parsed.environment.fogDensity) ||
        !reader.F32(parsed.environment.fogHeightFalloff) ||
        !reader.F32(parsed.environment.fogAmount) ||
        !ReadFloats(reader, parsed.environment.windDirection) ||
        !reader.F32(parsed.environment.windSpeed) ||
        !reader.F32(parsed.environment.windGust) ||
        !reader.F32(parsed.environment.windTurbulence) ||
        !ReadFloats(reader, parsed.cameraPosition) ||
        !reader.F32(parsed.cameraYaw) || !reader.F32(parsed.cameraPitch))
        return false;

    std::uint32_t count = 0;
    if (!reader.U32(count) || !ValidCount(count, kMaxEntities))
        return false;
    parsed.entities.resize(count);
    for (SceneEntity& entity : parsed.entities) {
        if (!reader.String(entity.name) || !reader.String(entity.sourcePath) ||
            !reader.String(entity.albedoPath) || !reader.String(entity.kind) ||
            !ReadFloats(reader, entity.position) ||
            !ReadFloats(reader, entity.rotation) ||
            !ReadFloats(reader, entity.scale) ||
            !ReadFloats(reader, entity.tint) ||
            !reader.U32(flag) || flag > 1)
            return false;
        entity.visible = flag != 0;
        if (!reader.F32(entity.audioRadius) ||
            !reader.U32(flag) || flag > 1)
            return false;
        entity.hasMaterialContainer = flag != 0;
        if (!reader.F32(entity.containerCapacity) ||
            !reader.F32(entity.containerFill) ||
            !reader.U32(entity.containerType) ||
            !reader.F32(entity.pourAngleThreshold))
            return false;
        if (entity.containerType > 2 ||
            (entity.hasMaterialContainer &&
             (entity.containerCapacity <= 0.0f || entity.containerFill < 0.0f)))
            return false;
    }

    if (!reader.U32(count) || !ValidCount(count, kMaxRoads))
        return false;
    parsed.roads.resize(count);
    for (SceneRoadSpline& road : parsed.roads) {
        if (!reader.String(road.name) || !reader.U32(count) ||
            !ValidCount(count, kMaxPoints))
            return false;
        road.points.resize(count);
        for (SceneRoadPoint& point : road.points) {
            if (!ReadFloats(reader, point.position) ||
                !reader.F32(point.width) || !reader.F32(point.roadType))
                return false;
        }
    }

    if (!reader.U32(count) || !ValidCount(count, kMaxCityLots))
        return false;
    parsed.cityLots.resize(count);
    for (SceneCityLot& lot : parsed.cityLots) {
        if (!reader.String(lot.name) || !reader.U32(count) ||
            !ValidCount(count, kMaxPoints))
            return false;
        lot.boundary.resize(count);
        for (auto& point : lot.boundary) {
            if (!ReadFloats(reader, point))
                return false;
        }
        if (version >= 2 &&
            (!ReadFloats(reader, lot.frontDirection) ||
             !ReadFloats(reader, lot.boundsMinimum) ||
             !ReadFloats(reader, lot.boundsMaximum) ||
             !reader.U32(lot.districtType) || lot.districtType > 3))
            return false;
    }

    if (!reader.U32(count) || !ValidCount(count, kMaxStrings))
        return false;
    parsed.assetArchives.resize(count);
    for (std::string& archive : parsed.assetArchives) {
        if (!reader.String(archive))
            return false;
    }
    if (version >= 2) {
        if (!reader.U32(count) || count > 4096)
            return false;
        parsed.cityBoundary.resize(count);
        for (auto& point : parsed.cityBoundary) {
            if (!ReadFloats(reader, point))
                return false;
        }
        if (!reader.U32(flag) || flag > 1)
            return false;
        parsed.cityBoundaryClosed = flag != 0;
        if (!reader.F32(parsed.cityGridSpacing) ||
            !reader.F32(parsed.cityGridAngle) ||
            !reader.F32(parsed.cityLineJitter) ||
            !reader.F32(parsed.citySidewalkWidth) ||
            !reader.F32(parsed.cityShoulderWidth) ||
            !reader.U32(parsed.cityAvenueEvery) ||
            !reader.U32(parsed.cityLotsPerBlockSide) ||
            !reader.U32(parsed.cityGridSeed) ||
            !reader.U32(parsed.cityDistrictType) ||
            parsed.cityGridSpacing < 40.0f ||
            parsed.cityGridSpacing > 250.0f ||
            std::fabs(parsed.cityGridAngle) > 3.14159265f ||
            parsed.cityLineJitter < 0.0f ||
            parsed.cityLineJitter > 20.0f ||
            parsed.citySidewalkWidth < 0.5f ||
            parsed.citySidewalkWidth > 6.0f ||
            parsed.cityShoulderWidth < 0.0f ||
            parsed.cityShoulderWidth > 20.0f ||
            parsed.cityAvenueEvery < 2 || parsed.cityAvenueEvery > 12 ||
            parsed.cityLotsPerBlockSide < 1 ||
            parsed.cityLotsPerBlockSide > 8 ||
            parsed.cityDistrictType > 3)
            return false;
    }
    if (version >= 3) {
        if (!reader.U32(count) || !ValidCount(count, kMaxTrafficLaneNodes))
            return false;
        parsed.trafficLaneNodes.resize(count);
        for (SceneTrafficLaneNode& node : parsed.trafficLaneNodes) {
            if (!ReadFloats(reader, node.position) ||
                !reader.U32(node.intersectionIndex) ||
                !reader.U32(flag) || flag > 1)
                return false;
            node.boundary = flag != 0;
        }
        if (!reader.U32(count) ||
            !ValidCount(count, kMaxTrafficLaneSplines))
            return false;
        parsed.trafficLaneSplines.resize(count);
        std::size_t totalLanePoints = 0;
        for (SceneTrafficLaneSpline& spline :
             parsed.trafficLaneSplines) {
            std::uint32_t turn = 0;
            std::uint32_t pointCount = 0;
            if (!reader.U32(spline.fromNode) ||
                !reader.U32(spline.toNode) ||
                !reader.U32(spline.roadType) ||
                !reader.U32(turn) || turn > 1 ||
                !reader.U32(pointCount) || pointCount < 2 ||
                pointCount > kMaxPoints ||
                spline.fromNode >= parsed.trafficLaneNodes.size() ||
                spline.toNode >= parsed.trafficLaneNodes.size() ||
                spline.roadType > 4 ||
                totalLanePoints > kMaxTrafficLanePoints - pointCount)
                return false;
            totalLanePoints += pointCount;
            spline.turn = turn != 0;
            spline.points.resize(pointCount);
            for (auto& point : spline.points) {
                if (!ReadFloats(reader, point))
                    return false;
            }
        }
    }
    if (version >= 4) {
        if (!reader.U32(count) || !ValidCount(count, kMaxBuildings))
            return false;
        parsed.buildings.resize(count);
        for (SceneBuilding& building : parsed.buildings) {
            std::uint32_t floors = 0;
            std::uint32_t impactCount = 0;
            // v22: DistrictStyle runs 0..13 (Brutalist) — accept the full enum
            // range, otherwise v22 city scenes save fine but fail to reload.
            if (!reader.U32(building.style) || building.style > 13u ||
                !reader.U32(building.seed) ||
                !ReadFloats(reader, building.position) ||
                !reader.F32(building.yawRadians) ||
                !reader.F32(building.footprintWidth) ||
                !reader.F32(building.footprintDepth) ||
                !reader.U32(floors) || floors > 256 ||
                !reader.F32(building.litFraction) ||
                !reader.U32(impactCount) ||
                !ValidCount(impactCount, kMaxBuildingImpacts))
                return false;
            building.floors = static_cast<int>(floors);
            building.impacts.resize(impactCount);
            for (auto& impact : building.impacts) {
                if (!ReadFloats(reader, impact))
                    return false;
            }
        }
    }
    if (reader.Remaining() != 0)
        return false;
    scene = std::move(parsed);
    return true;
}

} // namespace

bool SaveScene(const SceneDocument& scene, const std::filesystem::path& path,
               std::string& error) {
    error.clear();
    Writer payload;
    if (!SerializeScenePayload(scene, payload)) {
        error = "Scene data exceeds format limits or has inconsistent terrain data.";
        return false;
    }
    Writer file;
    file.Raw(kSceneMagic.data(), kSceneMagic.size());
    file.U32(kSceneVersion);
    file.U64(payload.bytes.size());
    file.Raw(payload.bytes.data(), payload.bytes.size());
    return WriteFile(path, file.bytes, error);
}

bool LoadScene(SceneDocument& scene, const std::filesystem::path& path,
               std::string& error) {
    error.clear();
    std::vector<std::uint8_t> bytes;
    if (!ReadFile(path, bytes, error))
        return false;
    if (bytes.size() < 20 ||
        !std::equal(kSceneMagic.begin(), kSceneMagic.end(), bytes.begin())) {
        error = "Invalid AGSC signature or truncated header.";
        return false;
    }
    Reader header(bytes.data() + kSceneMagic.size(),
                  bytes.size() - kSceneMagic.size());
    std::uint32_t version = 0;
    std::uint64_t payloadSize = 0;
    if (!header.U32(version) || version < 1 || version > kSceneVersion ||
        !header.U64(payloadSize) || payloadSize != header.Remaining()) {
        error = "Unsupported AGSC version or invalid payload size.";
        return false;
    }
    SceneDocument parsed;
    Reader payload(bytes.data() + 20, static_cast<std::size_t>(payloadSize));
    if (!DeserializeScenePayload(payload, parsed, version)) {
        error = "AGSC payload is malformed or contains invalid values.";
        return false;
    }
    scene = std::move(parsed);
    return true;
}

bool EncodeMeshAsset(const MeshAssetBuffers& mesh,
                     std::vector<std::uint8_t>& payload, std::string& error) {
    error.clear();
    if (mesh.vertexStride == 0 ||
        (mesh.indexStride != 2 && mesh.indexStride != 4) ||
        mesh.vertices.empty() || mesh.indices.empty() ||
        mesh.vertices.size() % mesh.vertexStride != 0 ||
        mesh.indices.size() % mesh.indexStride != 0 ||
        mesh.vertices.size() > kMaxFileBytes ||
        mesh.indices.size() > kMaxFileBytes - mesh.vertices.size()) {
        error = "Mesh buffers have invalid strides, sizes, or are empty.";
        return false;
    }
    Writer writer;
    writer.Raw(kMeshMagic.data(), kMeshMagic.size());
    writer.U32(kVersion);
    writer.U32(mesh.vertexStride);
    writer.U32(mesh.indexStride);
    writer.U64(mesh.vertices.size());
    writer.U64(mesh.indices.size());
    writer.Raw(mesh.vertices.data(), mesh.vertices.size());
    writer.Raw(mesh.indices.data(), mesh.indices.size());
    payload = std::move(writer.bytes);
    return true;
}

bool DecodeMeshAsset(const std::vector<std::uint8_t>& payload,
                     MeshAssetBuffers& mesh, std::string& error) {
    error.clear();
    constexpr std::size_t headerSize = 36;
    if (payload.size() < headerSize ||
        !std::equal(kMeshMagic.begin(), kMeshMagic.end(), payload.begin())) {
        error = "Invalid AGPAK mesh payload header.";
        return false;
    }
    Reader reader(payload.data() + kMeshMagic.size(),
                  payload.size() - kMeshMagic.size());
    std::uint32_t version = 0;
    MeshAssetBuffers parsed;
    std::uint64_t vertexBytes = 0;
    std::uint64_t indexBytes = 0;
    if (!reader.U32(version) || version != kVersion ||
        !reader.U32(parsed.vertexStride) ||
        !reader.U32(parsed.indexStride) ||
        !reader.U64(vertexBytes) || !reader.U64(indexBytes) ||
        parsed.vertexStride == 0 ||
        (parsed.indexStride != 2 && parsed.indexStride != 4) ||
        vertexBytes == 0 || indexBytes == 0 ||
        vertexBytes % parsed.vertexStride != 0 ||
        indexBytes % parsed.indexStride != 0 ||
        vertexBytes > reader.Remaining() ||
        indexBytes != reader.Remaining() - vertexBytes) {
        error = "Mesh payload has invalid strides or buffer lengths.";
        return false;
    }
    parsed.vertices.resize(static_cast<std::size_t>(vertexBytes));
    parsed.indices.resize(static_cast<std::size_t>(indexBytes));
    if (!reader.Raw(parsed.vertices.data(), parsed.vertices.size()) ||
        !reader.Raw(parsed.indices.data(), parsed.indices.size())) {
        error = "Mesh payload is truncated.";
        return false;
    }
    mesh = std::move(parsed);
    return true;
}

bool EncodeTextureAsset(const TextureAssetBuffer& texture,
                        std::vector<std::uint8_t>& payload, std::string& error) {
    error.clear();
    const std::uint64_t minimumRowPitch =
        static_cast<std::uint64_t>(texture.width) * texture.bytesPerPixel;
    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(texture.rowPitch) * texture.height;
    if (texture.width == 0 || texture.height == 0 ||
        texture.bytesPerPixel == 0 || texture.bytesPerPixel > 16 ||
        texture.rowPitch < minimumRowPitch ||
        texture.pixels.size() != expectedBytes ||
        texture.pixels.size() > kMaxFileBytes) {
        error = "Texture dimensions, row pitch, or pixel buffer are invalid.";
        return false;
    }
    Writer writer;
    writer.Raw(kTextureMagic.data(), kTextureMagic.size());
    writer.U32(kVersion);
    writer.U32(texture.width);
    writer.U32(texture.height);
    writer.U32(texture.bytesPerPixel);
    writer.U32(texture.pixelFormat);
    writer.U32(texture.rowPitch);
    writer.U64(texture.pixels.size());
    writer.Raw(texture.pixels.data(), texture.pixels.size());
    payload = std::move(writer.bytes);
    return true;
}

bool DecodeTextureAsset(const std::vector<std::uint8_t>& payload,
                        TextureAssetBuffer& texture, std::string& error) {
    error.clear();
    constexpr std::size_t headerSize = 40;
    if (payload.size() < headerSize ||
        !std::equal(kTextureMagic.begin(), kTextureMagic.end(), payload.begin())) {
        error = "Invalid AGPAK texture payload header.";
        return false;
    }
    Reader reader(payload.data() + kTextureMagic.size(),
                  payload.size() - kTextureMagic.size());
    std::uint32_t version = 0;
    std::uint64_t pixelBytes = 0;
    TextureAssetBuffer parsed;
    if (!reader.U32(version) || version != kVersion ||
        !reader.U32(parsed.width) || !reader.U32(parsed.height) ||
        !reader.U32(parsed.bytesPerPixel) ||
        !reader.U32(parsed.pixelFormat) ||
        !reader.U32(parsed.rowPitch) || !reader.U64(pixelBytes) ||
        parsed.width == 0 || parsed.height == 0 ||
        parsed.bytesPerPixel == 0 || parsed.bytesPerPixel > 16 ||
        parsed.rowPitch < static_cast<std::uint64_t>(parsed.width) *
                              parsed.bytesPerPixel ||
        pixelBytes != static_cast<std::uint64_t>(parsed.rowPitch) *
                          parsed.height ||
        pixelBytes != reader.Remaining()) {
        error = "Texture payload dimensions or byte count are invalid.";
        return false;
    }
    parsed.pixels.resize(static_cast<std::size_t>(pixelBytes));
    if (!reader.Raw(parsed.pixels.data(), parsed.pixels.size())) {
        error = "Texture payload is truncated.";
        return false;
    }
    texture = std::move(parsed);
    return true;
}

bool SaveAssetPackage(const std::vector<AssetPackageEntry>& entries,
                      const std::filesystem::path& path, std::string& error) {
    error.clear();
    if (entries.size() > kMaxAssetEntries) {
        error = "AGPAK contains too many entries.";
        return false;
    }

    std::set<std::string> names;
    for (const AssetPackageEntry& entry : entries) {
        if (entry.name.empty() || entry.name.size() > kMaxStringBytes ||
            !names.insert(entry.name).second ||
            static_cast<std::uint32_t>(entry.type) >
                static_cast<std::uint32_t>(AssetEntryType::RawTexture)) {
            error = "AGPAK entry names must be unique and entry types valid.";
            return false;
        }
    }

    constexpr std::uint64_t headerSize = 24;
    std::uint64_t directorySize = 0;
    for (const AssetPackageEntry& entry : entries)
        directorySize += 24u + entry.name.size();
    Writer indexedDirectory;
    std::uint64_t dataOffset = headerSize + directorySize;
    for (const AssetPackageEntry& entry : entries) {
        indexedDirectory.U32(static_cast<std::uint32_t>(entry.type));
        if (!indexedDirectory.String(entry.name)) {
            error = "AGPAK entry name exceeds format limits.";
            return false;
        }
        indexedDirectory.U64(dataOffset);
        indexedDirectory.U64(entry.data.size());
        if (entry.data.size() > std::numeric_limits<std::uint64_t>::max() -
                                    dataOffset) {
            error = "AGPAK package size overflow.";
            return false;
        }
        dataOffset += entry.data.size();
    }
    if (dataOffset > kMaxFileBytes) {
        error = "AGPAK package exceeds the 2 GiB limit.";
        return false;
    }

    Writer file;
    file.Raw(kPackageMagic.data(), kPackageMagic.size());
    file.U32(kVersion);
    file.U32(static_cast<std::uint32_t>(entries.size()));
    file.U64(indexedDirectory.bytes.size());
    file.Raw(indexedDirectory.bytes.data(), indexedDirectory.bytes.size());
    for (const AssetPackageEntry& entry : entries)
        file.Raw(entry.data.data(), entry.data.size());
    return WriteFile(path, file.bytes, error);
}

bool LoadAssetPackage(std::vector<AssetPackageEntry>& entries,
                      const std::filesystem::path& path, std::string& error) {
    error.clear();
    std::vector<std::uint8_t> bytes;
    if (!ReadFile(path, bytes, error))
        return false;
    if (bytes.size() < 24 ||
        !std::equal(kPackageMagic.begin(), kPackageMagic.end(), bytes.begin())) {
        error = "Invalid AGPAK signature or truncated header.";
        return false;
    }
    Reader header(bytes.data() + kPackageMagic.size(),
                  bytes.size() - kPackageMagic.size());
    std::uint32_t version = 0;
    std::uint32_t count = 0;
    std::uint64_t directorySize = 0;
    if (!header.U32(version) || version != kVersion ||
        !header.U32(count) || !ValidCount(count, kMaxAssetEntries) ||
        !header.U64(directorySize) || directorySize > header.Remaining()) {
        error = "Unsupported AGPAK version or invalid directory size.";
        return false;
    }
    const std::size_t dataStart = 24 + static_cast<std::size_t>(directorySize);
    Reader directory(bytes.data() + 24, static_cast<std::size_t>(directorySize));
    struct DirectoryEntry {
        std::string name;
        AssetEntryType type;
        std::uint64_t offset;
        std::uint64_t size;
    };
    std::vector<DirectoryEntry> records;
    records.reserve(count);
    std::set<std::string> names;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t rawType = 0;
        DirectoryEntry record{};
        if (!directory.U32(rawType) ||
            rawType > static_cast<std::uint32_t>(AssetEntryType::RawTexture) ||
            !directory.String(record.name) ||
            !directory.U64(record.offset) || !directory.U64(record.size) ||
            record.offset < dataStart ||
            record.offset > bytes.size() ||
            record.size > bytes.size() - record.offset ||
            !names.insert(record.name).second) {
            error = "AGPAK directory contains invalid or duplicate entries.";
            return false;
        }
        record.type = static_cast<AssetEntryType>(rawType);
        if (record.size > 0)
            ranges.emplace_back(record.offset, record.offset + record.size);
        records.push_back(std::move(record));
    }
    if (directory.Remaining() != 0) {
        error = "AGPAK directory size does not match its entries.";
        return false;
    }
    std::sort(ranges.begin(), ranges.end());
    for (std::size_t i = 1; i < ranges.size(); ++i) {
        if (ranges[i].first < ranges[i - 1].second) {
            error = "AGPAK entry payload ranges overlap.";
            return false;
        }
    }
    std::vector<AssetPackageEntry> parsed;
    parsed.reserve(records.size());
    for (const DirectoryEntry& record : records) {
        AssetPackageEntry entry;
        entry.name = record.name;
        entry.type = record.type;
        entry.data.assign(bytes.begin() + static_cast<std::size_t>(record.offset),
                          bytes.begin() + static_cast<std::size_t>(
                                              record.offset + record.size));
        parsed.push_back(std::move(entry));
    }
    entries = std::move(parsed);
    return true;
}

} // namespace ag3d::core

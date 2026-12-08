#pragma once

#include "../../Core/Math/AGMath.h"

#include <string>
#include <vector>
#include <map>

// Forward-declared types used by the interface.
struct InteriorZone;
struct MapIcon;
enum class InteriorPresetType;
enum class MapIconType;

// ---------------------------------------------------------------------
// Interior preset types.
// ---------------------------------------------------------------------
enum class InteriorPresetType {
    Shop,
    Warehouse,
    Garage,
    Office,
    Safehouse
};

// Map icon types for the live world map.
enum class MapIconType {
    RoadStart,
    RoadEnd,
    Building,
    Interior,
    Safezone,
    SpawnPoint
};

// Helper names.
inline const char* InteriorPresetName(InteriorPresetType type) {
    switch (type) {
        case InteriorPresetType::Shop: return "Shop";
        case InteriorPresetType::Warehouse: return "Warehouse";
        case InteriorPresetType::Garage: return "Garage";
        case InteriorPresetType::Office: return "Office";
        case InteriorPresetType::Safehouse: return "Safehouse";
        default: return "Unknown";
    }
}
inline const char* MapIconName(MapIconType type) {
    switch (type) {
        case MapIconType::RoadStart: return "Road Start";
        case MapIconType::RoadEnd: return "Road End";
        case MapIconType::Building: return "Building";
        case MapIconType::Interior: return "Interior";
        case MapIconType::Safezone: return "Safezone";
        case MapIconType::SpawnPoint: return "Spawn Point";
        default: return "Unknown";
    }
}

// ---------------------------------------------------------------------
// Interior zone definition.
// ---------------------------------------------------------------------
struct InteriorZone {
    std::string id;
    InteriorPresetType presetType;
    Vector3 position;
    Vector3 dimensions;  // width, height_unused, depth
    float rotation;  // yaw in degrees
    std::map<std::string, Vector3> propOverrides;
};

// ---------------------------------------------------------------------
// Map icon for the live world map.
// ---------------------------------------------------------------------
struct MapIcon {
    MapIconType type;
    std::string id;
    Vector3 position;
    std::string label;
    float rotation;
};

// ---------------------------------------------------------------------
// Interactive World Map system.
// ---------------------------------------------------------------------
class InteractiveWorldMap final {
public:
    InteractiveWorldMap() = default;

    void AddIcon(const MapIcon& icon);
    void RemoveIcon(const std::string& id);
    [[nodiscard]] const std::vector<MapIcon>& GetIcons() const;
    const MapIcon* FindIcon(const std::string& id) const;

    // Apply a preset to generate an InteriorZone.
    InteriorZone ApplyPreset(InteriorPresetType presetType,
                             const Vector3& position,
                             float rotation = 0.0f);

    // Save/load persistence.
    bool SaveMap(const std::string& filepath);
    bool LoadMap(const std::string& filepath);

private:
    std::vector<MapIcon> m_icons;
};
#include "InteractiveWorldMap.h"

#include <algorithm>
#include <fstream>

void InteractiveWorldMap::AddIcon(const MapIcon& icon) {
    for (const auto& existing : m_icons) {
        if (existing.id == icon.id) return;
    }
    m_icons.push_back(icon);
}

void InteractiveWorldMap::RemoveIcon(const std::string& id) {
    m_icons.erase(std::remove_if(m_icons.begin(), m_icons.end(),
                                 [&id](const MapIcon& icon) { return icon.id == id; }),
                  m_icons.end());
}

const std::vector<MapIcon>& InteractiveWorldMap::GetIcons() const {
    return m_icons;
}

const MapIcon* InteractiveWorldMap::FindIcon(const std::string& id) const {
    for (const auto& icon : m_icons) {
        if (icon.id == id) return &icon;
    }
    return nullptr;
}

InteriorZone InteractiveWorldMap::ApplyPreset(InteriorPresetType presetType,
                                              const Vector3& position,
                                              float rotation) {
    InteriorZone zone;
    zone.id = "interior_" + std::to_string(static_cast<int>(presetType));
    zone.presetType = presetType;
    zone.position = position;
    zone.rotation = rotation;

    // Generate dimensions based on preset type.
    switch (presetType) {
        case InteriorPresetType::Shop:
            zone.dimensions = { 8.0f, 0.0f, 6.0f };
            break;
        case InteriorPresetType::Warehouse:
            zone.dimensions = { 20.0f, 0.0f, 30.0f };
            break;
        case InteriorPresetType::Garage:
            zone.dimensions = { 12.0f, 0.0f, 8.0f };
            break;
        case InteriorPresetType::Office:
            zone.dimensions = { 15.0f, 0.0f, 10.0f };
            break;
        case InteriorPresetType::Safehouse:
            zone.dimensions = { 10.0f, 0.0f, 12.0f };
            break;
        default:
            zone.dimensions = { 10.0f, 0.0f, 10.0f };
            break;
    }
    return zone;
}

bool InteractiveWorldMap::SaveMap(const std::string& filepath) {
    std::ofstream f(filepath, std::ios::binary);
    if (!f.is_open()) return false;
    uint32_t count = static_cast<uint32_t>(m_icons.size());
    f.write(reinterpret_cast<const char*>(&count), sizeof(count));
    for (const auto& icon : m_icons) {
        uint32_t labelLen = static_cast<uint32_t>(icon.label.size());
        f.write(reinterpret_cast<const char*>(&labelLen), sizeof(labelLen));
        f.write(icon.label.c_str(), labelLen);
        f.write(reinterpret_cast<const char*>(&icon.type), sizeof(icon.type));
        // Length-prefix the id like label: writing raw sizeof(std::string)
        // object bytes stores a heap pointer that dangles after load (UB/crash).
        uint32_t idLen = static_cast<uint32_t>(icon.id.size());
        f.write(reinterpret_cast<const char*>(&idLen), sizeof(idLen));
        f.write(icon.id.c_str(), idLen);
        f.write(reinterpret_cast<const char*>(&icon.position), sizeof(icon.position));
        f.write(reinterpret_cast<const char*>(&icon.rotation), sizeof(icon.rotation));
    }
    return true;
}

bool InteractiveWorldMap::LoadMap(const std::string& filepath) {
    std::ifstream f(filepath, std::ios::binary);
    if (!f.is_open()) return false;
    uint32_t count;
    f.read(reinterpret_cast<char*>(&count), sizeof(count));
    m_icons.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t labelLen;
        f.read(reinterpret_cast<char*>(&labelLen), sizeof(labelLen));
        m_icons[i].label.resize(labelLen);
        f.read(&m_icons[i].label[0], labelLen);
        f.read(reinterpret_cast<char*>(&m_icons[i].type), sizeof(m_icons[i].type));
        uint32_t idLen = 0;
        f.read(reinterpret_cast<char*>(&idLen), sizeof(idLen));
        if (!f || idLen > (1u << 20)) {  // cap: 1 MiB sanity bound on hostile files
            m_icons.clear();
            return false;
        }
        m_icons[i].id.resize(idLen);
        if (idLen > 0)
            f.read(&m_icons[i].id[0], idLen);
        f.read(reinterpret_cast<char*>(&m_icons[i].position), sizeof(m_icons[i].position));
        f.read(reinterpret_cast<char*>(&m_icons[i].rotation), sizeof(m_icons[i].rotation));
    }
    return true;
}
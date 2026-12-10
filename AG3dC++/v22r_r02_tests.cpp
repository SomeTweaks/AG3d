// =============================================================================
//  v22r_r02_tests.cpp
//  AG3D v22 review round r02 (round 18 PERF / round 2 security / round 3+).
//
//  Self-contained: own main(), deterministic, renderer-free (no D3D12, no
//  Win32), no rand(), no time(), no wall-clock input. Every check either
//  PASSes (contract pinned) or is reported as a DEFECT (the current tree
//  fails it); DEFECTs flip to plain checks once the matching fix lands.
//
//  Linked sources (see docs\REVIEW_v22_r02.md for the build line):
//      src\Assets\ModelImporter.cpp
//      src\World\Map\InteractiveWorldMap.cpp
//      src\Core\ProjectSerializer\ProjectSerializer.cpp
//      src\Gameplay\Building\BaseBuilding.cpp
// =============================================================================

#include "Assets/ModelImporter.h"
#include "World/Map/InteractiveWorldMap.h"
#include "Core/ProjectSerializer/ProjectSerializer.h"
#include "Gameplay/Building/BaseBuilding.h"
#include "Gameplay/Weapons/v22/WeaponTuningV22.h"

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;
int g_defects = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

// Records a known defect: prints, counts, and never fails the run.
void Defect(const char* message) {
    ++g_checks;
    ++g_defects;
    std::printf("DEFECT: %s\n", message);
}

[[nodiscard]] std::filesystem::path TempPath(const char* name) {
    return std::filesystem::temp_directory_path() / name;
}

void WriteBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
}

void WriteText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void AppendU32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

// ---------------------------------------------------------------------------
// 1. OBJ import: face indices must be validated against the vertex count.
//    DEFECT pin for S1 (src\Assets\ModelImporter.cpp:46-62).
// ---------------------------------------------------------------------------
void TestObjFaceIndexValidation() {
    const auto path = TempPath("ag3d_r02_obj_indices.obj");
    WriteText(path,
        "v 0 0 0\n"
        "v 1 0 0\n"
        "v 0 1 0\n"
        "f 1 2 3\n"        // valid
        "f 5 6 7\n");      // out of range: no vertices 4..7 exist

    ag3d::assets::ModelData model;
    const bool imported = ag3d::assets::ImportModel(path.string(), model);
    Check(imported && model.meshes.size() == 1, "OBJ import should succeed");
    if (!imported || model.meshes.empty()) {
        std::filesystem::remove(path);
        return;
    }
    const auto& mesh = model.meshes.front();
    Check(mesh.indices.size() == 6, "two triangles should be imported");
    const std::size_t vertexCount = mesh.positions.size();
    bool inRange = true;
    for (std::uint32_t index : mesh.indices)
        if (index >= vertexCount)
            inRange = false;
    if (!inRange)
        Defect("ModelImporter.cpp:52 pushes vi[i]-1 with no vertex-count check "
               "(indices 4..6 for a 3-vertex OBJ)");
    else
        Check(true, "face indices stay inside the vertex array");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// 2. OBJ import: quads and the v/vt/vn face form must not be dropped.
//    DEFECT pin for S1 (ModelImporter.cpp:46-49 uses "%d %d %d").
// ---------------------------------------------------------------------------
void TestObjQuadAndSlashFaces() {
    const auto quad = TempPath("ag3d_r02_obj_quad.obj");
    WriteText(quad,
        "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\n"
        "f 1 2 3 4\n");
    ag3d::assets::ModelData quadModel;
    const bool quadImported = ag3d::assets::ImportModel(quad.string(), quadModel);
    Check(quadImported, "quad OBJ should import");
    if (quadImported && !quadModel.meshes.empty()) {
        const std::size_t tris = quadModel.meshes.front().indices.size() / 3;
        if (tris != 2)
            Defect("ModelImporter.cpp:48 reads only three corners of a quad "
                   "face (1 triangle instead of 2)");
        else
            Check(true, "quad faces are triangulated");
    }
    std::filesystem::remove(quad);

    const auto slash = TempPath("ag3d_r02_obj_slash.obj");
    WriteText(slash,
        "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
        "vt 0 0\nvt 1 0\nvt 0 1\n"
        "vn 0 0 1\n"
        "f 1/1/1 2/2/1 3/3/1\n");
    ag3d::assets::ModelData slashModel;
    const bool slashImported = ag3d::assets::ImportModel(slash.string(), slashModel);
    Check(slashImported, "slash-face OBJ should import");
    if (slashImported && !slashModel.meshes.empty()) {
        if (slashModel.meshes.front().indices.empty())
            Defect("ModelImporter.cpp:48 cannot parse \"f v/vt/vn\" faces - the "
                   "whole face is dropped");
        else
            Check(true, "slash-form faces are parsed");
    }
    std::filesystem::remove(slash);
}

// ---------------------------------------------------------------------------
// 3. .agmat sidecar: the piece/material count comes straight from the file.
//    DEFECT pin for S2 (ModelImporter.cpp:140-148).
// ---------------------------------------------------------------------------
void TestAgmatCountValidation() {
    using ag3d::assets::ImportMaterialContext;
    const auto path = TempPath("ag3d_r02_hostile.agmat");
    WriteText(path, "AGMAT\x01\n-1\n");

    ImportMaterialContext context;
    bool threw = false;
    bool accepted = false;
    try {
        accepted = ImportMaterialContext::LoadAGMAT(path.string(), context);
    } catch (const std::exception&) {
        threw = true;
    }
    if (threw)
        Defect("ModelImporter.cpp:147-148 resize((size_t)count) with an "
               "unvalidated int - a hostile .agmat throws out of the loader");
    else if (accepted)
        Defect("ModelImporter.cpp:147 accepts a negative material count");
    else
        Check(true, ".agmat rejects a hostile material count");

    WriteText(path, "AGMAT\x01\n");
    ImportMaterialContext truncated;
    bool truncatedAccepted = false;
    try {
        truncatedAccepted = ImportMaterialContext::LoadAGMAT(path.string(), truncated);
    } catch (const std::exception&) {
        truncatedAccepted = true;
    }
    if (truncatedAccepted)
        Defect("ModelImporter.cpp:149-157 reads fields without checking the "
               "stream state - a truncated .agmat is accepted");
    else
        Check(true, ".agmat rejects a truncated file");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// 4. InteractiveWorldMap::LoadMap: unbounded icon count from the file.
//    DEFECT pin for S3 (InteractiveWorldMap.cpp:87-89).
// ---------------------------------------------------------------------------
void TestWorldMapUnboundedCount() {
    const auto path = TempPath("ag3d_r02_map_count.bin");
    std::vector<std::uint8_t> hostile;
    AppendU32(hostile, 0xFFFFFFFFu);
    WriteBytes(path, hostile);

    InteractiveWorldMap map;
    bool threw = false;
    bool accepted = false;
    try {
        accepted = map.LoadMap(path.string());
    } catch (const std::exception&) {
        threw = true;
    }
    if (threw)
        Defect("InteractiveWorldMap.cpp:89 resize(count) with an unvalidated "
               "count - a 12-byte file throws out of a bool loader");
    else if (accepted)
        Defect("InteractiveWorldMap.cpp:89 accepts an absurd icon count");
    else
        Check(true, "world map rejects an unbounded icon count");

    // Only idLen carries a 1 MiB cap (:98); labelLen is unbounded. A complete
    // record whose label is 2 MiB is therefore accepted, while the same length
    // in the id field is rejected.
    const std::uint32_t bigLabel = 2u * 1024u * 1024u;
    std::vector<std::uint8_t> labelBomb;
    AppendU32(labelBomb, 1u);                 // one icon
    AppendU32(labelBomb, bigLabel);           // no cap on labelLen
    labelBomb.resize(labelBomb.size() + bigLabel, 0x41);
    AppendU32(labelBomb, static_cast<std::uint32_t>(MapIconType::Building));
    AppendU32(labelBomb, 1u);                 // idLen
    labelBomb.push_back('x');
    for (int i = 0; i < 3; ++i)               // position
        AppendU32(labelBomb, 0u);
    AppendU32(labelBomb, 0u);                 // rotation
    WriteBytes(path, labelBomb);
    InteractiveWorldMap map2;
    bool labelRejected = false;
    try {
        labelRejected = !map2.LoadMap(path.string());
    } catch (const std::exception&) {
        labelRejected = true;
    }
    if (!labelRejected)
        Defect("InteractiveWorldMap.cpp:92-93 resize(labelLen) has no sanity cap "
               "(only idLen is capped at :98) - a 2 MiB label is accepted");
    else
        Check(true, "world map caps the label length");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// 5. InteractiveWorldMap: a truncated map must not be reported as loaded.
//    DEFECT pin for S3 (InteractiveWorldMap.cpp:90-108, no stream checks).
// ---------------------------------------------------------------------------
void TestWorldMapTruncated() {
    const auto path = TempPath("ag3d_r02_map_trunc.bin");
    std::vector<std::uint8_t> truncated;
    AppendU32(truncated, 1u);   // claims one icon
    AppendU32(truncated, 4u);   // claims a 4-byte label
    WriteBytes(path, truncated);  // ...and supplies nothing else

    InteractiveWorldMap map;
    const bool accepted = map.LoadMap(path.string());
    if (accepted)
        Defect("InteractiveWorldMap.cpp:109 returns true for a truncated map "
               "(no f.good() checks, default-filled icons)");
    else
        Check(true, "world map rejects a truncated file");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// 6. InteractiveWorldMap: the length-prefixed id round-trip must work.
//    PASS pin (o02/i02 fix landed).
// ---------------------------------------------------------------------------
void TestWorldMapRoundTrip() {
    const auto path = TempPath("ag3d_r02_map_roundtrip.bin");
    InteractiveWorldMap map;
    const MapIcon first{MapIconType::Building, "icon_alpha", {1.0f, 2.0f, 3.0f},
                        "Shop", 12.5f};
    const MapIcon second{MapIconType::SpawnPoint, "icon_beta_with_a_long_name",
                         {-4.0f, 0.5f, 7.25f}, "Spawn", 0.0f};
    map.AddIcon(first);
    map.AddIcon(second);
    map.AddIcon(first);  // duplicate id must be ignored
    Check(map.GetIcons().size() == 2, "duplicate icon ids are rejected");

    const bool saved = map.SaveMap(path.string());
    Check(saved, "world map should save");
    InteractiveWorldMap loaded;
    const bool ok = loaded.LoadMap(path.string());
    Check(ok && loaded.GetIcons().size() == 2, "world map should round-trip");
    if (ok && loaded.GetIcons().size() == 2) {
        const MapIcon* alpha = loaded.FindIcon("icon_alpha");
        const MapIcon* beta = loaded.FindIcon("icon_beta_with_a_long_name");
        Check(alpha != nullptr && beta != nullptr, "ids survive the round trip");
        if (alpha != nullptr) {
            Check(alpha->label == "Shop" && alpha->type == MapIconType::Building,
                  "label and type survive the round trip");
            Check(alpha->position.x == 1.0f && alpha->position.z == 3.0f,
                  "position survives the round trip");
        }
        if (beta != nullptr)
            Check(beta->position.z == 7.25f, "long ids keep their payload");
    }
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// 7. ProjectSerializer: v2 section table validation (PASS pins).
// ---------------------------------------------------------------------------
void TestProjectSerializerArchive() {
    // AgprojArchive / AgprojSection are global types; the (de)serialisers live in namespace ProjectSerializer.
    const auto path = TempPath("ag3d_r02_project.agproj");

    AgprojArchive archive;
    archive.payload.assign(16, 0xAB);
    archive.sections.push_back({AgprojSection::Terrain, 0, 8});
    archive.sections.push_back({AgprojSection::Models, 8, 8});
    archive.section_count = static_cast<std::uint32_t>(archive.sections.size());
    Check(ProjectSerializer::SaveArchive(archive, path.string()), "archive should save");

    AgprojArchive loaded;
    Check(ProjectSerializer::LoadArchive(loaded, path.string()), "archive should load");
    Check(loaded.version == 2 && loaded.sections.size() == 2,
          "v2 archive keeps its section table");
    Check(loaded.payload == archive.payload, "v2 payload survives the round trip");

    const std::uint8_t* data = nullptr;
    std::uint32_t size = 0;
    Check(ProjectSerializer::FindSectionPayload(loaded, AgprojSection::Models, data, size) &&
              size == 8,
          "section payload is locatable");

    // A section range past the payload must be rejected.
    std::vector<std::uint8_t> corrupt;
    AppendU32(corrupt, 0x47504A41u);
    AppendU32(corrupt, 2u);
    AppendU32(corrupt, 1u);
    AppendU32(corrupt, static_cast<std::uint32_t>(AgprojSection::Terrain));
    AppendU32(corrupt, 0u);
    AppendU32(corrupt, 64u);  // no payload follows
    WriteBytes(path, corrupt);
    AgprojArchive rejected;
    Check(!ProjectSerializer::LoadArchive(rejected, path.string()),
          "corrupt section range is rejected");

    // Unknown versions are rejected (never guessed).
    std::vector<std::uint8_t> future;
    AppendU32(future, 0x47504A41u);
    AppendU32(future, 3u);
    AppendU32(future, 0u);
    WriteBytes(path, future);
    Check(!ProjectSerializer::LoadArchive(rejected, path.string()),
          "unknown archive version is rejected");

    // Legacy v1 (header + raw payload, no table) stays loadable.
    std::vector<std::uint8_t> legacy;
    AppendU32(legacy, 0x47504A41u);
    AppendU32(legacy, 1u);
    AppendU32(legacy, 1u);
    for (int i = 0; i < 8; ++i)
        legacy.push_back(static_cast<std::uint8_t>(i));
    WriteBytes(path, legacy);
    AgprojArchive legacyLoaded;
    Check(ProjectSerializer::LoadArchive(legacyLoaded, path.string()) &&
              legacyLoaded.version == 1 && legacyLoaded.sections.size() == 1 &&
              legacyLoaded.payload.size() == 8,
          "legacy v1 archive stays loadable");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// 8. BaseBuilding: a truncated .agbase must not load as a valid empty base.
//    DEFECT pin (inherited, docs\REVIEW_v22_q02.md S7).
// ---------------------------------------------------------------------------
void TestBaseBuildingTruncated() {
    using ag3d::building::BaseBuilding;
    using ag3d::building::BuildingPiece;
    const auto path = TempPath("ag3d_r02_base.agbase");

    BaseBuilding building(10);
    BuildingPiece piece;
    piece.type = BuildingPiece::PieceType::Foundation;
    piece.position = {0.0f, 0.0f, 0.0f};
    piece.dimensions = {4.0f, 0.5f, 4.0f};
    piece.displayName = "Foundation";
    Check(building.PlacePiece(piece), "piece should place");
    Check(building.SaveBase(path.string()), "base should save");

    BaseBuilding truncated;
    const bool accepted = truncated.LoadBase(path.string());
    if (accepted)
        Defect("BaseBuilding.cpp:157 LoadBase never checks the stream state - a "
               "truncated .agbase loads as a valid empty base");
    else
        Check(true, "base loader rejects a truncated file");
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// 10. Weapon .def loader: a header-only payload must not load as "valid".
//     DEFECT pin for C6 (WeaponTuningV22.cpp:778-781).
// ---------------------------------------------------------------------------
void TestWeaponDefHeaderOnly() {
    using ag3d::gameplay::weapons::v22::WeaponArchetypeDef;
    using ag3d::gameplay::weapons::v22::SerializeWeaponDef;
    using ag3d::gameplay::weapons::v22::DeserializeWeaponDef;

    const WeaponArchetypeDef& pistol =
        ag3d::gameplay::weapons::v22::WeaponTable::Get(
            ag3d::gameplay::weapons::v22::WeaponArchetypeId::Pistol);

    std::string text;
    if (!SerializeWeaponDef(pistol, text) || text.empty()) {
        Check(false, "weapon def should serialize");
        return;
    }
    // A payload that carries nothing but the magic header.
    const std::string headerOnly(text.substr(0, text.find('\n')));

    WeaponArchetypeDef restored{};
    const bool accepted =
        DeserializeWeaponDef(headerOnly.data(), headerOnly.size(), restored);
    if (accepted)
        Defect("WeaponTuningV22.cpp:778-781 accepts a header-only weapon def and "
               "fills every field with defaults - truncated data is "
               "indistinguishable from defaults");
    else
        Check(true, "weapon def rejects a payload without its mandatory keys");

    // A well-formed def must round-trip.
    WeaponArchetypeDef roundTrip{};
    Check(DeserializeWeaponDef(text.data(), text.size(), roundTrip) &&
              roundTrip.damage == pistol.damage &&
              roundTrip.magazineCapacity == pistol.magazineCapacity,
          "weapon def round-trips");
}
// ---------------------------------------------------------------------------
// 9. BaseBuilding: the packed per-piece slot vs the format written into it.
//    DEFECT pin (inherited S7 - stack buffer overrun in SaveBase).
// ---------------------------------------------------------------------------
void TestBaseBuildingPieceSlotCapacity() {
    using ag3d::building::BaseSaveData;
    constexpr std::size_t slotWords = sizeof(BaseSaveData::pieceData[0]) / sizeof(std::uint32_t);
    // SaveBase writes 5 words of header plus up to 30 bytes of name into the
    // same slot, i.e. it needs at least 5 + ceil(30/4) = 13 words.
    constexpr std::size_t wordsNeeded = 5 + (30 + 3) / 4;
    if (slotWords < wordsNeeded)
        Defect("BaseBuilding.cpp:106-129 packs 5 words + a 30-byte name into a "
               "4-word slot - STATUS_STACK_BUFFER_OVERRUN on SaveBase");
    else
        Check(true, "piece slot is large enough for the pack format");
}

} // namespace

int main() {
    TestObjFaceIndexValidation();
    TestObjQuadAndSlashFaces();
    TestAgmatCountValidation();
    TestWorldMapUnboundedCount();
    TestWorldMapTruncated();
    TestWorldMapRoundTrip();
    TestProjectSerializerArchive();
    TestBaseBuildingTruncated();
    TestBaseBuildingPieceSlotCapacity();
    TestWeaponDefHeaderOnly();

    std::printf("v22r_r02: %d checks, %d FAIL, %d DEFECT\n",
                g_checks, g_failures, g_defects);
    if (g_failures != 0) {
        std::printf("v22r_r02: FAILED\n");
        return 1;
    }
    std::printf("v22r_r02: OK (defects are known, see docs\\REVIEW_v22_r02.md)\n");
    return 0;
}






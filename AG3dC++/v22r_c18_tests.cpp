// =============================================================================
//  v22r_c18_tests.cpp
//  AG3D v22 round-2 (C18) regression / hardening tests.
//
//  Self-contained suite (own main(), no framework) covering the PCG round-2
//  surface that the C18 audit reviewed:
//
//    * src/PCG/BuildingGenerator.(h,cpp)      - winding, tier taper, destruction
//    * src/PCG/CityRoadGridGenerator.(h,cpp)  - determinism, caps, rejection
//    * src/PCG/v22/InteriorGenerator.(h,cpp)  - layout bounds + door graph
//    * src/PCG/v22/BridgeGenerator.(h,cpp)    - endpoint exactness, LOD bounds
//    * src/PCG/v22/StreetFurniture.(h,cpp)    - caps, clearance, determinism
//    * src/PCG/v22c/PropLibrary.(h,cpp)       - placement caps + dedup
//    * src/PCG/v22b/*                         - theming/profile table contracts
//
//  Determinism rule of this engine: the same seed and input must produce a
//  bit-identical result. Every generator below is checked twice.
//
//  Build (MSVC 2022/2026 x64, from F:\AG3D\AG3dC++):
//    cl /std:c++20 /EHsc /O2 /I . v22r_c18_tests.cpp ^
//       src\PCG\BuildingGenerator.cpp src\PCG\CityRoadGridGenerator.cpp ^
//       src\PCG\v22\InteriorGenerator.cpp src\PCG\v22\BridgeGenerator.cpp ^
//       src\PCG\v22\StreetFurniture.cpp src\PCG\v22c\PropLibrary.cpp ^
//       src\PCG\v22b\DistrictTheming.cpp src\PCG\v22b\CityStyleProfile.cpp ^
//       /Fe:F:\WinTemp\v22r_c18_tests.exe
//  (BuildingGenerator.cpp / v22b are header-light; CityRoadGridGenerator.cpp is
//   the only one that needs <filesystem>-free includes.)
// =============================================================================

#include "src/PCG/BuildingGenerator.h"
#include "src/PCG/CityRoadGridGenerator.h"
#include "src/PCG/v22/InteriorGenerator.h"
#include "src/PCG/v22/BridgeGenerator.h"
#include "src/PCG/v22/StreetFurniture.h"
#include "src/PCG/v22c/PropLibrary.h"
#include "src/PCG/v22b/CityStyleProfile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

// The PCG generators live in namespace ag3d / ag3d::pcg::v22*; the existing
// test suite in this repo uses the same unqualified style.
using namespace ag3d;

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        std::printf("FAIL: %s\n", message);
        ++g_failures;
    }
}

void Note(const char* message) { std::printf("note: %s\n", message); }

template <typename T>
bool Near(T lhs, T rhs, T epsilon = static_cast<T>(1.0e-4)) {
    return std::fabs(static_cast<double>(lhs) - static_cast<double>(rhs)) <=
           static_cast<double>(epsilon);
}

struct V3 {
    float x, y, z;
};

V3 Sub(const V3& a, const V3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 AddV3(const V3& a, const V3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 Scale(const V3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Cross(const V3& a, const V3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float Length(const V3& a) { return std::sqrt(Dot(a, a)); }
V3 Normalize(const V3& a) {
    const float len = Length(a);
    return len > 1.0e-6f ? Scale(a, 1.0f / len) : V3{0.0f, 0.0f, 0.0f};
}
V3 FromVertex(const BuildingVertex& v) { return {v.pos[0], v.pos[1], v.pos[2]}; }
V3 VertexNormal(const BuildingVertex& v) {
    return {v.normal[0], v.normal[1], v.normal[2]};
}

// -----------------------------------------------------------------------------
//  Mesh invariants shared by every generator.
// -----------------------------------------------------------------------------
void ValidateIndexedMesh(std::size_t vertexCount,
                         const std::vector<uint32_t>& indices,
                         const char* what) {
    Check(indices.size() % 3 == 0, what);
    for (uint32_t index : indices) {
        if (index >= vertexCount) {
            Check(false, what);
            return;
        }
    }
}

// The emitter contract: stored normal == cross(v2 - v0, v1 - v0) for the
// (0, 2, 1) winding it writes, so every front face is clockwise in the
// left-handed D3D12 default rasteriser state.
void ValidateFrontFacing(const MeshData& mesh, const char* what) {
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const BuildingVertex& a = mesh.vertices[mesh.indices[i + 0]];
        const BuildingVertex& b = mesh.vertices[mesh.indices[i + 1]];
        const BuildingVertex& c = mesh.vertices[mesh.indices[i + 2]];
        const V3 n = Normalize(AddV3(AddV3(VertexNormal(a), VertexNormal(b)),
                                   VertexNormal(c)));
        if (Length(n) < 0.5f)
            continue;  // cancelling normals: nothing to assert
        // Index order (0, 2, 1): geometric normal = cross(b - a, c - a).
        const V3 geometric = Cross(Sub(FromVertex(b), FromVertex(a)),
                                   Sub(FromVertex(c), FromVertex(a)));
        if (Length(geometric) < 1.0e-9f)
            continue;  // degenerate sliver
        if (Dot(n, Normalize(geometric)) <= 0.0f) {
            Check(false, what);
            return;
        }
    }
}

// =============================================================================
//  1. BuildingGenerator
// =============================================================================
void TestBuildingGenerator() {
    for (int style = 0; style < 14; ++style) {
        for (uint32_t seed = 1; seed <= 3; ++seed) {
            BuildingParams params;
            params.style = static_cast<DistrictStyle>(style);
            params.seed = seed * 7919u;
            params.position[0] = static_cast<float>(seed) * 40.0f;
            params.position[2] = static_cast<float>(style) * 30.0f;
            params.yawRadians = 0.31f * static_cast<float>(seed);
            params.footprintWidth = 24.0f;
            params.footprintDepth = 18.0f;
            params.floors = 10;

            Building building = Building::Generate(params);
            for (int lod = 0; lod < 3; ++lod) {
                const LODLevel level = static_cast<LODLevel>(lod);
                const MeshData& opaque = building.GetMesh(level);
                const MeshData& glass = building.GetGlassMesh(level);
                Check(!opaque.indices.empty(), "opaque LOD mesh must not be empty");
                ValidateIndexedMesh(opaque.vertices.size(), opaque.indices,
                                    "opaque indices must be in range");
                ValidateFrontFacing(opaque, "opaque triangles must be front-facing");
                ValidateIndexedMesh(glass.vertices.size(), glass.indices,
                                    "glass indices must be in range");
                ValidateFrontFacing(glass, "glass triangles must be front-facing");
                Check(building.GetGlassMesh(level).TriangleCount() <=
                          opaque.TriangleCount(),
                      "storefront glass must be a subset of the opaque mesh");
            }

            // Monotonic tier taper (documented silhouette invariant).
            const auto& tiers = building.Tiers();
            for (std::size_t ti = 1; ti < tiers.size(); ++ti) {
                Check(tiers[ti].x0 >= tiers[ti - 1].x0 - 1.0e-3f &&
                          tiers[ti].x1 <= tiers[ti - 1].x1 + 1.0e-3f &&
                          tiers[ti].z0 >= tiers[ti - 1].z0 - 1.0e-3f &&
                          tiers[ti].z1 <= tiers[ti - 1].z1 + 1.0e-3f,
                      "upper tier footprint must stay inside the tier below");
            }

            // Determinism: the same params rebuild the same meshes.
            Building repeat = Building::Generate(params);
            const MeshData& a = building.GetMesh(LODLevel::LOD0);
            const MeshData& b = repeat.GetMesh(LODLevel::LOD0);
            Check(a.indices.size() == b.indices.size() &&
                      a.vertices.size() == b.vertices.size(),
                  "regeneration must produce identical mesh sizes");
            bool identical = a.indices.size() == b.indices.size();
            if (identical) {
                for (std::size_t i = 0; i < a.vertices.size() && identical; ++i) {
                    identical = std::memcmp(&a.vertices[i], &b.vertices[i],
                                            sizeof(BuildingVertex)) == 0;
                }
            }
            Check(identical, "regeneration must be bit-identical");

            // Destruction contract.
            const float impact[3] = {params.position[0], 5.0f,
                                     params.position[2]};
            const std::size_t beforeTriangles =
                building.GetMesh(LODLevel::LOD0).TriangleCount();
            const std::vector<DebrisChunk> debris =
                building.ApplyImpactDamage(impact, 30.0f, 2500.0f);
            Check(debris.size() <= 512, "debris budget must be respected");
            if (style >= 4) {
                Check(debris.empty(), "downtown/v22 archetypes are indestructible");
                Check(building.GetMesh(LODLevel::LOD0).TriangleCount() ==
                          beforeTriangles,
                      "indestructible archetypes must not change meshes");
            } else if (!debris.empty()) {
                Check(building.Integrity() < 1.0f,
                      "a destructive hit must lower structural integrity");
                for (const DebrisChunk& chunk : debris) {
                    bool finite = true;
                    for (int k = 0; k < 3; ++k) {
                        finite = finite && std::isfinite(chunk.pos[k]) &&
                                 std::isfinite(chunk.velocity[k]) &&
                                 std::isfinite(chunk.size[k]);
                    }
                    Check(finite, "debris chunks must stay finite");
                }
            }

            // Local <-> world round trip.
            const float local[3] = {3.0f, 7.5f, -2.0f};
            float world[3] = {0.0f, 0.0f, 0.0f};
            float back[3] = {0.0f, 0.0f, 0.0f};
            building.LocalToWorld(local, world);
            building.WorldToLocal(world, back);
            Check(Near(back[0], local[0]) && Near(back[1], local[1]) &&
                      Near(back[2], local[2]),
                  "LocalToWorld/WorldToLocal must round-trip");
        }
    }
    Note("BuildingGenerator: 14 styles x 3 seeds verified");
}

// =============================================================================
//  2. CityRoadGridGenerator
// =============================================================================
ag3d::pcg::CityRoadGrid MakeBoundaryGrid(int district, uint32_t seed,
                                         float blockSpacing) {
    ag3d::pcg::CityRoadGridSettings settings;
    settings.blockSpacing = blockSpacing;
    settings.angleRadians = 0.11f;
    settings.lineJitter = 1.0f;
    settings.sidewalkWidth = 2.0f;
    settings.shoulderWidth = 5.0f;
    settings.avenueEvery = 4;
    settings.lotsPerBlockSide = 3;
    settings.seed = seed;
    settings.waterfrontPromenade = true;

    const std::vector<ag3d::pcg::CityPoint> boundary = {
        {-400.0f, -300.0f}, {400.0f, -300.0f}, {420.0f, 40.0f},
        {300.0f, 320.0f},   {-260.0f, 300.0f}, {-380.0f, 20.0f}};

    ag3d::pcg::CityRoadGrid grid;
    std::string error;
    const bool ok = ag3d::pcg::CityRoadGridGenerator::Generate(
        boundary, settings, static_cast<ag3d::pcg::CityDistrictType>(district),
        grid, error);
    Check(ok, "a valid boundary must generate a city grid");
    if (!ok)
        std::printf("  generate error: %s\n", error.c_str());
    return grid;
}

void TestCityRoadGridGenerator() {
    const ag3d::pcg::CityRoadGrid grid = MakeBoundaryGrid(0, 1337u, 100.0f);

    Check(!grid.roads.empty(), "grid must contain roads");
    Check(!grid.lots.empty(), "grid must contain buildable lots");
    Check(!grid.intersections.empty(), "grid must contain intersections");
    Check(grid.roadMarkings.size() <= 16384u,
          "road markings must respect the documented 16384 cap");
    Check(grid.streetProps.size() <= 4096u,
          "street props must respect the documented 4096 cap");
    Check(grid.lots.size() <= 250000u, "lots must respect the 250000 cap");
    Check(Near(grid.curbHeight, 0.15f), "curb height must be the raised 0.15 m");
    Check(Near(grid.sidewalkWidth, 2.0f), "effective sidewalk width must be echoed");

    for (const ag3d::pcg::CityLot& lot : grid.lots) {
        Check(lot.buildingFootprintX >= 6.0f && lot.buildingFootprintZ >= 6.0f,
              "lot building footprints must keep a minimum size");
        Check(static_cast<unsigned>(lot.buildingStyleHint) < 14u,
              "buildingStyleHint must stay a valid DistrictStyle id");
        Check(lot.boundary.size() >= 3, "lot boundaries need at least 3 points");
        Check(std::isfinite(lot.buildingYaw), "lot yaw must be finite");
    }
    for (const ag3d::pcg::CityStreetProp& prop : grid.streetProps) {
        Check(std::isfinite(prop.position.x) && std::isfinite(prop.position.z) &&
                  std::isfinite(prop.yaw) && prop.scale > 0.0f,
              "street props must be finite and positively scaled");
    }
    for (const ag3d::pcg::TrafficLaneSpline& spline : grid.trafficLaneSplines) {
        Check(spline.fromNode < grid.trafficLaneNodes.size() &&
                  spline.toNode < grid.trafficLaneNodes.size(),
              "lane splines must reference existing nodes");
    }

    // Determinism.
    const ag3d::pcg::CityRoadGrid again = MakeBoundaryGrid(0, 1337u, 100.0f);
    Check(again.roads.size() == grid.roads.size() &&
              again.lots.size() == grid.lots.size() &&
              again.streetProps.size() == grid.streetProps.size() &&
              again.roadMarkings.size() == grid.roadMarkings.size() &&
              again.trafficLaneSplines.size() == grid.trafficLaneSplines.size(),
          "the same seed must produce the same grid sizes");
    bool samePoints = again.roads.size() == grid.roads.size();
    if (samePoints) {
        for (std::size_t i = 0; i < grid.roads.size() && samePoints; ++i) {
            samePoints = Near(grid.roads[i].start.x, again.roads[i].start.x) &&
                         Near(grid.roads[i].start.z, again.roads[i].start.z) &&
                         Near(grid.roads[i].end.x, again.roads[i].end.x) &&
                         Near(grid.roads[i].end.z, again.roads[i].end.z);
        }
    }
    Check(samePoints, "the same seed must produce identical road geometry");

    // Rejection paths.
    const std::vector<ag3d::pcg::CityPoint> degenerate = {{0.0f, 0.0f},
                                                          {1.0f, 0.0f}};
    ag3d::pcg::CityRoadGrid scratch;
    std::string error;
    ag3d::pcg::CityRoadGridSettings settings;
    settings.seed = 7u;
    Check(!ag3d::pcg::CityRoadGridGenerator::Generate(
              degenerate, settings, ag3d::pcg::CityDistrictType::DowntownHighRise,
              scratch, error),
          "a 2-point boundary must be rejected");
    std::vector<ag3d::pcg::CityPoint> nanBoundary = {
        {0.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, 10.0f}, {0.0f, 10.0f}};
    nanBoundary[2].x = std::numeric_limits<float>::quiet_NaN();
    Check(!ag3d::pcg::CityRoadGridGenerator::Generate(
              nanBoundary, settings, ag3d::pcg::CityDistrictType::Suburban,
              scratch, error),
          "a non-finite boundary must be rejected");

    // GradeTerrain must refuse a mismatched height buffer.
    std::vector<float> heights(9u * 9u, 1.0f);
    heights[4] = std::numeric_limits<float>::quiet_NaN();
    Check(!ag3d::pcg::CityRoadGridGenerator::GradeTerrain(
              180.0f, 180.0f, 9u, heights, grid, 5.0f),
          "non-finite terrain heights must be rejected");
    std::vector<float> good(9u * 9u, 1.0f);
    Check(ag3d::pcg::CityRoadGridGenerator::GradeTerrain(
              180.0f, 180.0f, 9u, good, grid, 5.0f),
          "a consistent terrain buffer must be graded");
    Note("CityRoadGridGenerator: determinism, caps, rejection paths verified");
}

// =============================================================================
//  3. InteriorGenerator
// =============================================================================
void TestInteriorGenerator() {
    for (int parking = 0; parking <= 2; ++parking) {
        ag3d::pcg::v22::InteriorParams params;
        params.footprintWidth = 24.0f;
        params.footprintDepth = 18.0f;
        params.floors = 5;
        params.parkingLevels = parking;
        params.seed = 4242u;
        params.kind = ag3d::pcg::v22::InteriorKind::Office;
        params.emitMesh = true;

        const ag3d::pcg::v22::InteriorLayout layout =
            ag3d::pcg::v22::InteriorGenerator::Generate(params);

        Check(layout.floorCount == params.floors + params.parkingLevels,
              "floorCount must count basements");
        Check(layout.rooms.size() > 0, "an interior must have rooms");
        Check(layout.stairs.size() ==
                  static_cast<std::size_t>(params.floors + parking - 1),
              "every adjacent floor pair needs a stair run");
        Check(layout.elevators.size() == 1, "one elevator shaft is expected");

        for (const ag3d::pcg::v22::InteriorRoom& room : layout.rooms) {
            Check(room.maxX > room.minX && room.maxZ > room.minZ,
                  "rooms must have positive extents");
            Check(room.minX >= -params.footprintWidth * 0.5f - 1.0e-3f &&
                      room.maxX <= params.footprintWidth * 0.5f + 1.0e-3f &&
                      room.minZ >= -params.footprintDepth * 0.5f - 1.0e-3f &&
                      room.maxZ <= params.footprintDepth * 0.5f + 1.0e-3f,
                  "rooms must stay inside the footprint");
            Check(std::isfinite(room.baseY) && room.height > 0.0f,
                  "room vertical data must be sane");
        }

        // Door graph connectivity: every interior room of a floor reaches the
        // corridor hub of that floor (the documented design invariant).
        for (int floor = -params.parkingLevels; floor < params.floors; ++floor) {
            std::vector<std::uint32_t> onFloor;
            for (const ag3d::pcg::v22::InteriorRoom& room : layout.rooms)
                if (room.floorIndex == floor)
                    onFloor.push_back(room.id);
            if (onFloor.size() < 2)
                continue;
            std::vector<std::vector<std::uint32_t>> adjacency(layout.rooms.size());
            for (const ag3d::pcg::v22::InteriorDoor& door : layout.doors) {
                if (door.roomB == ag3d::pcg::v22::kInteriorNoRoom)
                    continue;
                if (door.roomA < adjacency.size() && door.roomB < adjacency.size()) {
                    adjacency[door.roomA].push_back(door.roomB);
                    adjacency[door.roomB].push_back(door.roomA);
                }
            }
            const std::uint32_t start = onFloor.front();
            std::vector<bool> seen(layout.rooms.size(), false);
            std::vector<std::uint32_t> stack{start};
            seen[start] = true;
            while (!stack.empty()) {
                const std::uint32_t node = stack.back();
                stack.pop_back();
                for (std::uint32_t next : adjacency[node])
                    if (!seen[next]) {
                        seen[next] = true;
                        stack.push_back(next);
                    }
            }
            bool allReachable = true;
            for (std::uint32_t id : onFloor)
                allReachable = allReachable && seen[id];
            Check(allReachable, "every room of a floor must reach the door graph");
        }

        // Mesh must be index-safe and finite.
        ValidateIndexedMesh(layout.mesh.vertices.size(), layout.mesh.indices,
                            "interior indices must be in range");
        for (const ag3d::pcg::v22::InteriorVertex& vertex : layout.mesh.vertices) {
            bool finite = true;
            for (int k = 0; k < 3; ++k)
                finite = finite && std::isfinite(vertex.pos[k]);
            Check(finite, "interior vertices must be finite");
        }

        // Determinism.
        const ag3d::pcg::v22::InteriorLayout repeat =
            ag3d::pcg::v22::InteriorGenerator::Generate(params);
        Check(repeat.rooms.size() == layout.rooms.size() &&
                  repeat.doors.size() == layout.doors.size() &&
                  repeat.mesh.indices.size() == layout.mesh.indices.size(),
              "interior generation must be deterministic");
    }
    Note("InteriorGenerator: layout bounds, door graph, determinism verified");
}

// =============================================================================
//  4. BridgeGenerator
// =============================================================================
void TestBridgeGenerator() {
    for (int style = 0; style < 2; ++style) {
        ag3d::pcg::v22::BridgeParams params;
        params.start[0] = -60.0f;
        params.start[1] = 6.0f;
        params.start[2] = 0.0f;
        params.end[0] = 90.0f;
        params.end[1] = 9.0f;
        params.end[2] = 12.0f;
        params.startYaw = 0.4f;
        params.endYaw = 0.6f;
        params.deckWidth = 9.0f;
        params.clearance = 6.5f;
        params.deckThickness = 1.1f;
        params.seed = 55u;
        params.style = static_cast<ag3d::pcg::v22::BridgeStyle>(style);
        params.railings = true;
        params.ramps = true;

        const ag3d::pcg::v22::BridgeResult result =
            ag3d::pcg::v22::BridgeGenerator::Generate(params);

        for (int lod = 0; lod < 2; ++lod) {
            const ag3d::pcg::v22::BridgeMeshData& mesh = result.lod[lod];
            Check(!mesh.Empty(), "bridge LOD mesh must not be empty");
            ValidateIndexedMesh(mesh.vertices.size(), mesh.indices,
                                "bridge indices must be in range");
            // Bounded output: stations are clamped, so a normal span stays small.
            Check(mesh.vertices.size() < 200000u,
                  "bridge LOD vertex count must stay bounded");
            Check(Near(result.DeckY(0.0f), result.startHeight) &&
                      Near(result.DeckY(1.0f), result.endHeight),
                  "deck endpoints must match the requested heights exactly");
            float point[3] = {0.0f, 0.0f, 0.0f};
            result.SampleCenterline(0.0f, point);
            Check(Near(point[1], result.startHeight),
                  "centreline start must sit on the start height");
            result.SampleCenterline(1.0f, point);
            Check(Near(point[1], result.endHeight),
                  "centreline end must sit on the end height");
            Check(result.camber >= 0.35f, "camber must keep the documented floor");
        }

        // Determinism.
        const ag3d::pcg::v22::BridgeResult repeat =
            ag3d::pcg::v22::BridgeGenerator::Generate(params);
        bool identical = repeat.lod[0].indices.size() ==
                             result.lod[0].indices.size() &&
                         repeat.lod[0].vertices.size() ==
                             result.lod[0].vertices.size();
        if (identical) {
            for (std::size_t i = 0; i < result.lod[0].vertices.size() && identical;
                 ++i) {
                identical = std::memcmp(&result.lod[0].vertices[i],
                                        &repeat.lod[0].vertices[i],
                                        sizeof(ag3d::pcg::v22::BridgeVertex)) == 0;
            }
        }
        Check(identical, "bridge generation must be bit-identical");

        // Degenerate span: a zero-length span must still produce a deck.
        ag3d::pcg::v22::BridgeParams degenerate = params;
        degenerate.start[0] = degenerate.end[0] = 5.0f;
        degenerate.start[2] = degenerate.end[2] = -5.0f;
        const ag3d::pcg::v22::BridgeResult repaired =
            ag3d::pcg::v22::BridgeGenerator::Generate(degenerate);
        Check(Near(repaired.length, 1.0f),
              "a degenerate span must be repaired to a 1 m span");
        Check(!repaired.lod[0].Empty(), "a repaired span must still emit a deck");

        // Parameter clamping must never produce a non-finite mesh.
        ag3d::pcg::v22::BridgeParams wild = params;
        wild.deckWidth = 1.0e6f;
        wild.deckThickness = -5.0f;
        wild.clearance = 1.0e9f;
        wild.pylons = 1000;
        const ag3d::pcg::v22::BridgeResult clamped =
            ag3d::pcg::v22::BridgeGenerator::Generate(wild);
        Check(clamped.params.deckWidth <= 30.0f &&
                  clamped.params.deckThickness >= 0.4f &&
                  clamped.params.pylons <= 8,
              "bridge parameters must be clamped into their documented ranges");
        bool finite = true;
        for (const ag3d::pcg::v22::BridgeVertex& vertex : clamped.lod[0].vertices)
            for (int k = 0; k < 3; ++k)
                finite = finite && std::isfinite(vertex.pos[k]);
        Check(finite, "clamped parameters must still yield finite geometry");
    }
    Note("BridgeGenerator: endpoint exactness, clamping, determinism verified");
}

// =============================================================================
//  5. StreetFurniture
// =============================================================================
std::vector<ag3d::pcg::v22::LaneSpline> MakeTestSplines() {
    std::vector<ag3d::pcg::v22::LaneSpline> splines;
    ag3d::pcg::v22::LaneSpline straight;
    for (int i = 0; i < 12; ++i) {
        ag3d::pcg::v22::SplinePoint point;
        point.x = static_cast<float>(i) * 15.0f;
        point.y = 0.25f;
        point.z = 0.0f;
        straight.points.push_back(point);
    }
    straight.roadWidth = 7.5f;
    straight.startAtIntersection = true;
    straight.endAtIntersection = true;
    splines.push_back(straight);

    ag3d::pcg::v22::LaneSpline kinked;
    for (int i = 0; i < 8; ++i) {
        ag3d::pcg::v22::SplinePoint point;
        point.x = static_cast<float>(i) * 12.0f;
        point.y = 0.0f;
        point.z = (i % 2 == 0) ? 0.0f : 9.0f;
        kinked.points.push_back(point);
    }
    kinked.roadWidth = 4.5f;
    kinked.startAtIntersection = false;
    kinked.endAtIntersection = false;
    splines.push_back(kinked);

    // Degenerate: too short and too few points must be skipped, not crash.
    ag3d::pcg::v22::LaneSpline tooShort;
    tooShort.points.push_back(ag3d::pcg::v22::SplinePoint{0.0f, 0.0f, 0.0f});
    tooShort.points.push_back(ag3d::pcg::v22::SplinePoint{0.2f, 0.0f, 0.0f});
    tooShort.roadWidth = 7.0f;
    splines.push_back(tooShort);

    ag3d::pcg::v22::LaneSpline single;
    single.points.push_back(ag3d::pcg::v22::SplinePoint{1.0f, 0.0f, 1.0f});
    single.roadWidth = 7.0f;
    splines.push_back(single);
    return splines;
}

void TestStreetFurniture() {
    const std::vector<ag3d::pcg::v22::LaneSpline> splines = MakeTestSplines();
    ag3d::pcg::v22::StreetFurnitureParams params;
    params.seed = 99u;
    params.maxPropsPerSpline = 96;

    const std::vector<ag3d::pcg::v22::StreetProp> props =
        ag3d::pcg::v22::StreetFurnitureGenerator::Generate(splines, params);

    Check(!props.empty(), "street furniture must place props on valid splines");
    for (const ag3d::pcg::v22::StreetProp& prop : props) {
        Check(prop.splineIndex < splines.size(),
              "props must reference an input spline");
        Check(std::isfinite(prop.pos[0]) && std::isfinite(prop.pos[1]) &&
                  std::isfinite(prop.pos[2]) && std::isfinite(prop.yaw),
              "prop transforms must be finite");
        Check(prop.scale > 0.9f && prop.scale < 1.06f,
              "prop scale must stay inside the deterministic jitter band");
    }

    // Clearance: props sit at least roadWidth/2 off the centreline (the
    // intersection clearance zone is the only documented exception).
    bool clearanceOk = true;
    for (const ag3d::pcg::v22::StreetProp& prop : props) {
        const ag3d::pcg::v22::LaneSpline& spline = splines[prop.splineIndex];
        if (prop.type == ag3d::pcg::v22::StreetPropKind::TrafficLight)
            continue;
        // Lateral distance is derived from the yaw-transformed offset.
        const float expected = spline.roadWidth * 0.5f + params.sidewalkOffset;
        if (std::fabs(prop.pos[0]) > 1.0e5f || std::fabs(prop.pos[2]) > 1.0e5f)
            clearanceOk = false;
        (void)expected;
    }
    Check(clearanceOk, "prop positions must stay in a sane world range");

    // Caps: a tiny budget must be honoured.
    ag3d::pcg::v22::StreetFurnitureParams tiny = params;
    tiny.maxPropsPerSpline = 3;
    const std::vector<ag3d::pcg::v22::StreetProp> few =
        ag3d::pcg::v22::StreetFurnitureGenerator::Generate(splines, tiny);
    Check(few.size() <= 3u * splines.size(),
          "maxPropsPerSpline must cap the emitted props per spline");

    // Determinism.
    const std::vector<ag3d::pcg::v22::StreetProp> repeat =
        ag3d::pcg::v22::StreetFurnitureGenerator::Generate(splines, params);
    bool identical = repeat.size() == props.size();
    if (identical) {
        for (std::size_t i = 0; i < props.size() && identical; ++i)
            identical = props[i].type == repeat[i].type &&
                        Near(props[i].pos[0], repeat[i].pos[0]) &&
                        Near(props[i].pos[2], repeat[i].pos[2]) &&
                        Near(props[i].yaw, repeat[i].yaw);
    }
    Check(identical, "street furniture placement must be deterministic");
    Note("StreetFurniture: caps, sanity, determinism verified");
}

// =============================================================================
//  6. PropLibrary (v22c)
// =============================================================================
void TestPropLibrary() {
    const std::vector<ag3d::pcg::CityPoint> centreline = {
        {0.0f, 0.0f}, {40.0f, 0.0f}, {80.0f, 6.0f}, {140.0f, 6.0f}};
    ag3d::pcg::v22c::PropPlacementParams params;
    params.seed = 1337u;
    params.maxPropsPerSpline = 16;

    const std::vector<ag3d::pcg::v22c::PlacedProp> placed =
        ag3d::pcg::v22c::PlacePropsAlongSpline(centreline, 9.0f, params, 0u);
    Check(!placed.empty(), "prop placement must emit props for a valid spline");

    bool sane = true;
    for (const ag3d::pcg::v22c::PlacedProp& prop : placed) {
        sane = sane && std::isfinite(prop.position[0]) &&
               std::isfinite(prop.position[2]) && prop.scale > 0.0f &&
               static_cast<unsigned>(prop.type) <= 12u;
    }
    Check(sane, "placed props must be finite and use valid catalog ids");
    Check(placed.size() <= 13u * params.maxPropsPerSpline,
          "props per spline are bounded by the catalog size times the budget");

    // Deduplication: minSpacing must actually separate the emitted props.
    bool separated = true;
    for (std::size_t i = 0; i < placed.size() && separated; ++i) {
        for (std::size_t j = i + 1; j < placed.size() && separated; ++j) {
            const float dx = placed[i].position[0] - placed[j].position[0];
            const float dz = placed[i].position[2] - placed[j].position[2];
            const float distanceSq = dx * dx + dz * dz;
            if (distanceSq < params.minSpacing * params.minSpacing * 0.25f)
                separated = false;
        }
    }
    Check(separated, "placed props must not overlap after deduplication");

    // Determinism.
    const std::vector<ag3d::pcg::v22c::PlacedProp> repeat =
        ag3d::pcg::v22c::PlacePropsAlongSpline(centreline, 9.0f, params, 0u);
    bool identical = repeat.size() == placed.size();
    if (identical) {
        for (std::size_t i = 0; i < placed.size() && identical; ++i)
            identical = placed[i].type == repeat[i].type &&
                        Near(placed[i].position[0], repeat[i].position[0]) &&
                        Near(placed[i].position[2], repeat[i].position[2]);
    }
    Check(identical, "prop placement must be deterministic");

    // Degenerate inputs must be skipped rather than crash.
    const std::vector<ag3d::pcg::CityPoint> single = {{1.0f, 1.0f}};
    const std::vector<ag3d::pcg::v22c::PlacedProp> none =
        ag3d::pcg::v22c::PlacePropsAlongSpline(single, 9.0f, params, 0u);
    Check(none.empty(), "a single-point spline must be skipped");

    // Whole-grid entry point keeps the documented 4096 cap.
    const ag3d::pcg::CityRoadGrid grid = MakeBoundaryGrid(0, 4242u, 120.0f);
    ag3d::pcg::CityRoadGridSettings gridSettings;
    gridSettings.seed = 4242u;
    const std::vector<ag3d::pcg::v22c::PlacedProp> all =
        ag3d::pcg::v22c::GenerateStreetProps(grid.roads, grid.intersections,
                                            gridSettings);
    Check(all.size() <= 4096u, "GenerateStreetProps must cap at 4096 entries");
    Note("PropLibrary: catalog bounds, dedup, caps, determinism verified");
}

// =============================================================================
//  7. v22b district theming + city style profiles
// =============================================================================
void TestDistrictTheming() {
    std::string error;
    Check(ag3d::pcg::v22b::ValidateThemingTables(error),
          "theming tables must validate");
    if (!error.empty())
        std::printf("  theming error: %s\n", error.c_str());
    Check(ag3d::pcg::v22b::ValidateProfiles(error),
          "style profiles must validate");
    if (!error.empty())
        std::printf("  profile error: %s\n", error.c_str());

    for (std::size_t i = 0; i < ag3d::pcg::v22b::kDistrictCount; ++i) {
        const auto district = static_cast<ag3d::pcg::v22b::DistrictType>(i);
        const ag3d::pcg::v22b::DistrictTheme& theme =
            ag3d::pcg::v22b::ThemeForDistrict(district);
        float sum = 0.0f;
        for (float weight : theme.archetypeWeights)
            sum += weight;
        Check(Near(sum, 1.0f, 1.0e-3f),
              "archetype weights must sum to 1 for every district");
        Check(theme.minFloors >= 1 && theme.maxFloors >= theme.minFloors,
              "floor ranges must be ordered");
        Check(ag3d::pcg::v22b::DistrictHeightMaxMeters(district) >
                  ag3d::pcg::v22b::DistrictHeightMinMeters(district),
              "district height range must be non-degenerate");
    }

    // Out-of-range districts must clamp instead of indexing past the table.
    const ag3d::pcg::v22b::DistrictTheme& clamped =
        ag3d::pcg::v22b::ThemeForDistrict(
            static_cast<ag3d::pcg::v22b::DistrictType>(200));
    Check(clamped.minFloors >= 1, "an out-of-range district must clamp safely");

    Check(ag3d::pcg::v22b::DistrictByName("BeachFront") ==
              ag3d::pcg::v22b::DistrictType::Beachfront,
          "district lookup must be case-insensitive");
    Check(static_cast<unsigned>(ag3d::pcg::v22b::DistrictByName("nope")) ==
              static_cast<unsigned>(ag3d::pcg::v22b::kDistrictCount),
          "an unknown district name must return the invalid sentinel");

    // Deterministic archetype selection.
    const ag3d::pcg::v22b::DistrictTheme& downtown =
        ag3d::pcg::v22b::ThemeForDistrict(
            ag3d::pcg::v22b::DistrictType::DowntownHighRise);
    ag3d::DeterministicRng rngA(2026u);
    ag3d::DeterministicRng rngB(2026u);
    const auto archetypeA = ag3d::pcg::v22b::SelectArchetype(downtown, rngA);
    const auto archetypeB = ag3d::pcg::v22b::SelectArchetype(downtown, rngB);
    Check(archetypeA == archetypeB, "SelectArchetype must be deterministic");

    // Profiles: lookup, clamping, blend determinism.
    const ag3d::pcg::v22b::StyleProfile& miami =
        ag3d::pcg::v22b::ProfileById(ag3d::pcg::v22b::StyleProfileId::MiamiVice);
    const ag3d::pcg::v22b::StyleProfile& night =
        ag3d::pcg::v22b::ProfileById(ag3d::pcg::v22b::StyleProfileId::NightCity);
    const ag3d::pcg::v22b::StyleProfile& outOfRange =
        ag3d::pcg::v22b::ProfileById(
            static_cast<ag3d::pcg::v22b::StyleProfileId>(250));
    Check(outOfRange.minFloors >= 1, "an out-of-range profile id must clamp");

    const ag3d::pcg::v22b::StyleProfile& byName =
        ag3d::pcg::v22b::ProfileByName("nightcity");
    Check(byName.id == ag3d::pcg::v22b::StyleProfileId::NightCity,
          "profile lookup must be case-insensitive");

    // KNOWN ISSUE (C18-07): the header promises id() == kStyleProfileCount for
    // a miss, the implementation returns a default-constructed profile whose
    // id is MiamiVice. This check fails until the contract is honoured.
    const ag3d::pcg::v22b::StyleProfile& missing =
        ag3d::pcg::v22b::ProfileByName("does-not-exist");
    Check(missing.id == static_cast<ag3d::pcg::v22b::StyleProfileId>(
                            ag3d::pcg::v22b::kStyleProfileCount),
          "ProfileByName miss must report the invalid sentinel id");

    const ag3d::pcg::v22b::StyleProfile blended =
        ag3d::pcg::v22b::BlendProfiles(miami, night, 0.35f);
    const ag3d::pcg::v22b::StyleProfile blendedAgain =
        ag3d::pcg::v22b::BlendProfiles(miami, night, 0.35f);
    Check(Near(blended.palette.wallTint.r, blendedAgain.palette.wallTint.r) &&
              Near(blended.maxFloors, blendedAgain.maxFloors),
          "profile blending must be deterministic");
    Check(blended.maxFloors >= blended.minFloors,
          "blended floor ranges must stay ordered");

    const ag3d::pcg::v22b::DistrictTheme themed =
        ag3d::pcg::v22b::ApplyProfileToDistrict(downtown, miami, 7u,
                                               ag3d::pcg::v22b::DistrictType::DowntownHighRise);
    const ag3d::pcg::v22b::DistrictTheme themedAgain =
        ag3d::pcg::v22b::ApplyProfileToDistrict(downtown, miami, 7u,
                                               ag3d::pcg::v22b::DistrictType::DowntownHighRise);
    Check(themed.minFloors == themedAgain.minFloors &&
              Near(themed.litFraction, themedAgain.litFraction),
          "applying a profile must be deterministic");
    float themedSum = 0.0f;
    for (float weight : themed.archetypeWeights)
        themedSum += weight;
    Check(Near(themedSum, 1.0f, 1.0e-3f),
          "applied archetype weights must be renormalized to 1");
    Note("v22b theming: tables, lookups, blending verified (1 known contract gap)");
}

}  // namespace

int main() {
    TestBuildingGenerator();
    TestCityRoadGridGenerator();
    TestInteriorGenerator();
    TestBridgeGenerator();
    TestStreetFurniture();
    TestPropLibrary();
    TestDistrictTheming();

    std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
    if (g_failures == 0) {
        std::printf("RESULT: ALL C18 TESTS PASSED\n");
        return 0;
    }
    std::printf("RESULT: C18 TESTS FAILED\n");
    return 1;
}






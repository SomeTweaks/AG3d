// ============================================================================
// v22r_d05_tests.cpp - AG3D v22 PCG Round 4 (d05) regression tests.
//
// Covers every module under src/PCG:
//   - BuildingGenerator        (14 styles, determinism, damage, transforms)
//   - CityRoadGridGenerator    (grid, lots, markings caps, grading, promenade)
//   - v22/BridgeGenerator      (deck continuity, clamps, degenerate spans)
//   - v22/InteriorGenerator    (hub connectivity, stairs, determinism)
//   - v22/StreetFurniture      (spacing, clearance, per-spline cap)
//   - v22b/DistrictTheming     (tables, weights, name lookup sentinel)
//   - v22b/CityStyleProfile    (profiles, blending, apply determinism)
//   - v22c/PropLibrary         (determinism, catalog, 4096 cap, weight bug)
//
// Known regression encoded on purpose (fails until fixed, see
// docs/REVIEW_v22_d05.md finding PL-1):
//   - PropLibrary weight truncation: types with weight < 1.0 currently
//     collapse to 1 prop per spline instead of count * weight.
//
// Build (MSVC, from AG3dC++ root):
//   cl /std:c++20 /EHsc /O2 /I . /I src ^
//     v22r_d05_tests.cpp ^
//     src\PCG\BuildingGenerator.cpp src\PCG\CityRoadGridGenerator.cpp ^
//     src\PCG\v22\BridgeGenerator.cpp src\PCG\v22\InteriorGenerator.cpp ^
//     src\PCG\v22\StreetFurniture.cpp src\PCG\v22b\DistrictTheming.cpp ^
//     src\PCG\v22b\CityStyleProfile.cpp src\PCG\v22c\PropLibrary.cpp ^
//     /Fe:v22r_d05_tests.exe
// ============================================================================

#include "src/PCG/BuildingGenerator.h"
#include "src/PCG/CityRoadGridGenerator.h"
#include "src/PCG/v22/BridgeGenerator.h"
#include "src/PCG/v22/InteriorGenerator.h"
#include "src/PCG/v22/StreetFurniture.h"
#include "src/PCG/v22b/DistrictTheming.h"
#include "src/PCG/v22b/CityStyleProfile.h"
#include "src/PCG/v22c/PropLibrary.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

using namespace ag3d;
using namespace ag3d::pcg;
using namespace ag3d::pcg::v22;
using namespace ag3d::pcg::v22b;
using namespace ag3d::pcg::v22c;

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

bool Near(float a, float b, float eps = 1.0e-3f) {
    return std::fabs(a - b) <= eps;
}

// ---------------------------------------------------------------------------
// BuildingGenerator
// ---------------------------------------------------------------------------

void TestBuildingDeterminismAndTaper() {
    for (int style = 0; style < 14; ++style) {
        BuildingParams p;
        p.style = static_cast<DistrictStyle>(style);
        p.seed = 12345u + static_cast<std::uint32_t>(style);
        p.footprintWidth = 26.0f;
        p.footprintDepth = 20.0f;
        p.floors = 12;

        Building a = Building::Generate(p);
        Building b = Building::Generate(p);

        char msg[128];
        std::snprintf(msg, sizeof(msg), "style %d LOD0 non-empty", style);
        Check(!a.GetMesh(LODLevel::LOD0).indices.empty(), msg);

        const MeshData& ma = a.GetMesh(LODLevel::LOD0);
        const MeshData& mb = b.GetMesh(LODLevel::LOD0);
        std::snprintf(msg, sizeof(msg), "style %d deterministic vertices", style);
        Check(ma.vertices.size() == mb.vertices.size(), msg);
        bool same = ma.vertices.size() == mb.vertices.size();
        for (std::size_t i = 0; same && i < ma.vertices.size(); ++i) {
            for (int k = 0; k < 3; ++k) {
                same &= ma.vertices[i].pos[k] == mb.vertices[i].pos[k];
                same &= ma.vertices[i].normal[k] == mb.vertices[i].normal[k];
            }
        }
        std::snprintf(msg, sizeof(msg), "style %d bit-identical LOD0", style);
        Check(same, msg);

        const auto& tiers = a.Tiers();
        bool taper = true;
        for (std::size_t t = 1; t < tiers.size(); ++t) {
            taper &= tiers[t].x0 >= tiers[t - 1].x0 - 1.0e-3f;
            taper &= tiers[t].x1 <= tiers[t - 1].x1 + 1.0e-3f;
            taper &= tiers[t].z0 >= tiers[t - 1].z0 - 1.0e-3f;
            taper &= tiers[t].z1 <= tiers[t - 1].z1 + 1.0e-3f;
        }
        std::snprintf(msg, sizeof(msg), "style %d monotonic tier taper", style);
        Check(taper, msg);
    }
}

void TestBuildingDamage() {
    // Destructible legacy style: damage opens holes, drops integrity, debris.
    BuildingParams p;
    p.style = DistrictStyle::MidtownShopBlock;
    p.seed = 777u;
    p.footprintWidth = 22.0f;
    p.footprintDepth = 18.0f;
    p.floors = 6;
    Building shop = Building::Generate(p);

    const float integrityBefore = shop.Integrity();
    Check(Near(integrityBefore, 1.0f), "fresh building integrity is 1.0");

    float local[3] = {0.0f, 2.0f, 0.0f};
    float world[3];
    shop.LocalToWorld(local, world);
    const std::vector<DebrisChunk> debris =
        shop.ApplyImpactDamage(world, 12.0f, 3000.0f);
    Check(!debris.empty(), "strong impact spawns debris on destructible style");
    Check(shop.Integrity() < integrityBefore,
          "impact lowers Integrity()");

    // Non-destructible archetypes (downtown + v22): no debris, no changes.
    const int nonDestructible[] = {4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    for (int style : nonDestructible) {
        BuildingParams q;
        q.style = static_cast<DistrictStyle>(style);
        q.seed = 31u;
        q.footprintWidth = 24.0f;
        q.footprintDepth = 20.0f;
        q.floors = 10;
        Building b = Building::Generate(q);
        const std::size_t before = b.GetMesh(LODLevel::LOD0).indices.size();
        const float impact[3] = {q.position[0], 5.0f, q.position[2]};
        const auto d = b.ApplyImpactDamage(impact, 40.0f, 9999.0f);
        Check(d.empty(), "archetype style impact spawns no debris");
        Check(b.GetMesh(LODLevel::LOD0).indices.size() == before,
              "archetype style mesh unchanged by impact");
    }

    // Debris budget: a huge blast over the whole building is still capped.
    BuildingParams r;
    r.style = DistrictStyle::ModernBalconyHighRise;
    r.seed = 4242u;
    r.footprintWidth = 30.0f;
    r.footprintDepth = 24.0f;
    r.floors = 40;
    Building tower = Building::Generate(r);
    const float bigImpact[3] = {r.position[0], 20.0f, r.position[2]};
    const auto capped = tower.ApplyImpactDamage(bigImpact, 200.0f, 1.0e6f);
    Check(capped.size() <= 512u, "debris capped at 512 chunks per impact");
}

void TestBuildingTransformsAndLOD() {
    BuildingParams p;
    p.style = DistrictStyle::ModernBalconyHighRise;
    p.seed = 99u;
    p.position[0] = 100.0f;
    p.position[2] = -50.0f;
    p.yawRadians = 0.7f;
    Building b = Building::Generate(p);

    bool roundtrip = true;
    for (int i = 0; i < 8; ++i) {
        const float local[3] = {static_cast<float>(i) * 2.0f - 7.0f,
                                static_cast<float>(i) * 0.75f,
                                3.0f - static_cast<float>(i)};
        float world[3];
        float back[3];
        b.LocalToWorld(local, world);
        b.WorldToLocal(world, back);
        roundtrip &= Near(local[0], back[0], 1.0e-3f);
        roundtrip &= Near(local[1], back[1], 1.0e-3f);
        roundtrip &= Near(local[2], back[2], 1.0e-3f);
    }
    Check(roundtrip, "LocalToWorld/WorldToLocal round-trip under yaw");

    float bmin[3], bmax[3], wmin[3], wmax[3];
    b.LocalBounds(bmin, bmax);
    b.WorldBounds(wmin, wmax);
    Check(wmin[1] >= bmin[1] + p.position[1] - 1.0e-3f &&
              wmax[1] <= bmax[1] + p.position[1] + 1.0e-3f,
          "WorldBounds Y equals local Y shifted by position");

    // LOD selection: near -> LOD0, mid -> LOD1, far -> LOD2.
    float mn[3], mx[3];
    b.WorldBounds(mn, mx);
    const float centre[3] = {(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f,
                             (mn[2] + mx[2]) * 0.5f};
    BuildingGenerator gen;
    const uint32_t id = gen.AddBuilding(p);
    Check(id == 0u, "AddBuilding returns sequential ids");
    Check(gen.SelectLOD(id, centre) == LODLevel::LOD0,
          "camera at centre selects LOD0");
    const float mid[3] = {centre[0] + 200.0f, centre[1], centre[2]};
    Check(gen.SelectLOD(id, mid) == LODLevel::LOD1, "200 m selects LOD1");
    const float far[3] = {centre[0] + 1000.0f, centre[1], centre[2]};
    Check(gen.SelectLOD(id, far) == LODLevel::LOD2, "1 km selects LOD2");
    Check(gen.SelectLOD(9999u, centre) == LODLevel::LOD2,
          "invalid id safely selects LOD2");
}

void TestBuildingCity() {
    BuildingGenerator gen;
    CityParams cp;
    cp.seed = 2026u;
    cp.blocksX = 3;
    cp.blocksZ = 3;
    const auto ids = gen.GenerateCity(cp);
    Check(ids.size() == 9u, "3x3 city generates 9 buildings");
    Check(gen.BuildingCount() == 9u, "generator owns every city building");
    // Waterfront row is forced for bz == 0.
    bool waterfront = false;
    for (uint32_t id : ids) {
        if (gen.Get(id).Params().style == DistrictStyle::WaterfrontWarehouse)
            waterfront = true;
    }
    Check(waterfront, "first row is the waterfront warehouse strip");
}

// ---------------------------------------------------------------------------
// CityRoadGridGenerator
// ---------------------------------------------------------------------------

const std::vector<CityPoint>& TestBoundary() {
    static const std::vector<CityPoint> boundary{
        {-220.0f, -180.0f}, {220.0f, -180.0f},
        {220.0f, 180.0f},   {-220.0f, 180.0f}};
    return boundary;
}

CityRoadGrid MakeGrid(CityDistrictType district, bool promenade = false) {
    CityRoadGridSettings settings;
    settings.blockSpacing = 80.0f;
    settings.lineJitter = 0.0f;
    settings.waterfrontPromenade = promenade;
    CityRoadGrid grid;
    std::string error;
    if (!CityRoadGridGenerator::Generate(TestBoundary(), settings, district,
                                         grid, error)) {
        return {};
    }
    return grid;
}

void TestCityGridBasicsAndDeterminism() {
    CityRoadGrid a = MakeGrid(CityDistrictType::MidtownShops);
    Check(!a.roads.empty(), "grid generates roads");
    Check(!a.intersections.empty(), "grid generates intersections");
    Check(!a.lots.empty(), "grid generates buildable lots");
    Check(!a.trafficLaneNodes.empty(), "grid generates lane nodes");
    Check(!a.trafficLaneSplines.empty(), "grid generates lane splines");
    Check(a.roadMarkings.size() <= 16384u,
          "roadMarkings respects the documented 16384 cap");

    CityRoadGrid b = MakeGrid(CityDistrictType::MidtownShops);
    Check(a.roads.size() == b.roads.size() &&
              a.lots.size() == b.lots.size() &&
              a.streetProps.size() == b.streetProps.size() &&
              a.roadMarkings.size() == b.roadMarkings.size(),
          "grid generation is deterministic in counts");
    bool same = true;
    for (std::size_t i = 0; same && i < a.roads.size(); ++i) {
        same &= a.roads[i].start.x == b.roads[i].start.x &&
                a.roads[i].end.z == b.roads[i].end.z &&
                a.roads[i].width == b.roads[i].width;
    }
    Check(same, "grid generation is bit-deterministic on roads");

    for (const CityLot& lot : a.lots) {
        Check(lot.boundary.size() >= 3, "lot boundary is a polygon");
        Check(lot.boundsMaximum.x >= lot.boundsMinimum.x &&
                  lot.boundsMaximum.z >= lot.boundsMinimum.z,
              "lot bounds are ordered");
        Check(std::isfinite(lot.buildingYaw), "lot building hint yaw finite");
        Check(lot.buildingFootprintX >= 6.0f &&
                  lot.buildingFootprintZ >= 6.0f,
              "lot building hint footprint respects the 6 m floor");
    }
    // District -> archetype hint mapping (AddLots kStyleMap).
    CityRoadGrid suburban = MakeGrid(CityDistrictType::Suburban);
    bool hintOk = true;
    for (const CityLot& lot : suburban.lots)
        hintOk &= lot.buildingStyleHint == 11u;  // BrickWalkUp
    Check(hintOk, "suburban lots hint at BrickWalkUp (11)");
    bool midtownHint = true;
    for (const CityLot& lot : a.lots)
        midtownHint &= lot.buildingStyleHint == 2u;  // MidtownShopBlock
    Check(midtownHint, "midtown lots hint at MidtownShopBlock (2)");
}

void TestCityGridMarkingsAndPromenade() {
    CityRoadGrid grid = MakeGrid(CityDistrictType::MidtownShops);
    bool hasEdge = false, hasCrosswalk = false, hasStop = false;
    for (const CityRoadMarking& m : grid.roadMarkings) {
        hasEdge |= m.type == CityRoadMarkingType::EdgeLine;
        hasCrosswalk |= m.type == CityRoadMarkingType::CrosswalkStripe;
        hasStop |= m.type == CityRoadMarkingType::StopLine;
        Check(std::isfinite(m.length) && m.length > 0.0f,
              "marking length positive and finite");
    }
    Check(hasEdge && hasCrosswalk && hasStop,
          "edge lines, crosswalks and stop lines are emitted");

    CityRoadGrid prom = MakeGrid(CityDistrictType::MidtownShops, true);
    bool foundPromenade = false;
    for (const CityRoadSegment& road : prom.roads) {
        if (road.type == CityRoadType::Promenade) {
            foundPromenade = true;
            Check(road.forwardLanes == 0 && road.backwardLanes == 0,
                  "promenade is pedestrian (0 lanes)");
        }
    }
    Check(foundPromenade, "waterfrontPromenade emits a promenade ribbon");
}

void TestCityGridValidation() {
    CityRoadGrid grid;
    std::string error;
    const std::vector<CityPoint> tooSmall{
        {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
    Check(!CityRoadGridGenerator::Generate(
              tooSmall, {}, CityDistrictType::MidtownShops, grid, error),
          "tiny boundary rejected");
    const std::vector<CityPoint> bowtie{
        {-100.0f, -100.0f}, {100.0f, 100.0f},
        {100.0f, -100.0f},  {-100.0f, 100.0f}};
    Check(!CityRoadGridGenerator::Generate(
              bowtie, {}, CityDistrictType::MidtownShops, grid, error),
          "self-intersecting boundary rejected");

    // GradeTerrain: validates heights size and flattens near roads.
    CityRoadGrid ok = MakeGrid(CityDistrictType::MidtownShops);
    const std::uint32_t res = 33;
    std::vector<float> heights(res * res);
    for (std::uint32_t z = 0; z < res; ++z) {
        for (std::uint32_t x = 0; x < res; ++x) {
            heights[z * res + x] =
                5.0f + (((x / 2) + (z / 2)) % 2) * 4.0f;  // coarse checkerboard
        }
    }
    const std::vector<float> original = heights;
    Check(CityRoadGridGenerator::GradeTerrain(
              440.0f, 360.0f, res, heights, ok, 4.0f),
          "GradeTerrain accepts a matching height field");
    Check(!CityRoadGridGenerator::GradeTerrain(
              440.0f, 360.0f, res + 1, heights, ok, 4.0f),
          "GradeTerrain rejects a mismatched height count");
    bool changed = false;
    for (std::size_t i = 0; i < heights.size(); ++i)
        changed |= std::fabs(heights[i] - original[i]) > 1.0e-4f;
    Check(changed, "GradeTerrain modified at least one sample");
}

// ---------------------------------------------------------------------------
// BridgeGenerator
// ---------------------------------------------------------------------------

void TestBridge() {
    BridgeParams p;
    p.start[0] = 0.0f;  p.start[1] = 7.0f;  p.start[2] = 0.0f;
    p.end[0] = 90.0f;   p.end[1] = 8.5f;    p.end[2] = 0.0f;
    p.deckWidth = 11.0f;
    p.seed = 5u;

    BridgeResult r = BridgeGenerator::Generate(p);
    Check(Near(r.DeckY(0.0f), p.start[1], 1.0e-4f),
          "deck height at t=0 equals start height exactly");
    Check(Near(r.DeckY(1.0f), p.end[1], 1.0e-4f),
          "deck height at t=1 equals end height exactly");
    Check(r.DeckY(0.5f) > 0.5f * (p.start[1] + p.end[1]),
          "midspan camber raises the deck above the chord");

    float c0[3], c1[3];
    r.SampleCenterline(0.0f, c0);
    r.SampleCenterline(1.0f, c1);
    Check(Near(c0[1], p.start[1], 1.0e-4f) && Near(c1[1], p.end[1], 1.0e-4f),
          "sampled centreline endpoints are exact");
    Check(r.length >= 90.0f, "main span plan length matches the endpoints");

    bool ok = true;
    for (int lod = 0; lod < 2; ++lod) {
        const BridgeMeshData& m = r.lod[lod];
        ok &= !m.Empty();
        ok &= m.indices.size() % 3 == 0;
        for (std::uint32_t idx : m.indices)
            ok &= idx < m.vertices.size();
    }
    Check(ok, "bridge meshes non-empty with in-range indices");

    // Determinism.
    BridgeResult r2 = BridgeGenerator::Generate(p);
    Check(r.lod[0].vertices.size() == r2.lod[0].vertices.size() &&
              r.camber == r2.camber,
          "bridge generation is deterministic");

    // Clamps and degenerate span.
    BridgeParams q;
    q.start[0] = 0.0f; q.start[2] = 0.0f;
    q.end[0] = 0.0f;   q.end[2] = 0.0f;   // zero span
    q.deckWidth = 500.0f;
    q.deckThickness = 99.0f;
    BridgeResult d = BridgeGenerator::Generate(q);
    Check(Near(d.params.deckWidth, 30.0f) &&
              Near(d.params.deckThickness, 3.0f),
          "bridge params clamp to documented ranges");
    Check(d.length >= 1.0f, "degenerate span is lifted to the 1 m minimum");
}

// ---------------------------------------------------------------------------
// InteriorGenerator
// ---------------------------------------------------------------------------

void TestInterior() {
    InteriorParams p;
    p.footprintWidth = 30.0f;
    p.footprintDepth = 20.0f;
    p.floors = 5;
    p.parkingLevels = 1;
    p.seed = 42u;
    p.kind = InteriorKind::Residential;

    InteriorLayout a = InteriorGenerator::Generate(p);
    InteriorLayout b = InteriorGenerator::Generate(p);
    Check(a.rooms.size() == b.rooms.size() && a.doors.size() == b.doors.size(),
          "interior generation is deterministic in counts");
    bool same = true;
    for (std::size_t i = 0; same && i < a.rooms.size(); ++i) {
        same &= a.rooms[i].minX == b.rooms[i].minX &&
                a.rooms[i].maxZ == b.rooms[i].maxZ &&
                a.rooms[i].id == b.rooms[i].id;
    }
    Check(same, "interior generation is bit-deterministic on rooms");

    Check(a.floorCount == p.floors + p.parkingLevels,
          "floorCount includes basements");
    Check(Near(InteriorGenerator::FloorBaseY(p, 0), 0.0f),
          "floor 0 sits at y = 0");
    Check(InteriorGenerator::FloorHeight(p, 0) == p.groundFloorHeight,
          "floor 0 uses groundFloorHeight");

    // Hub connectivity: every room on a floor reaches every other room of
    // that floor through doors (BFS over the door graph).
    for (int f = -p.parkingLevels; f < p.floors; ++f) {
        std::vector<std::uint32_t> floorRooms;
        for (const InteriorRoom& room : a.rooms)
            if (room.floorIndex == f) floorRooms.push_back(room.id);
        if (floorRooms.size() < 2) continue;
        std::vector<char> seen(a.rooms.size(), 0);
        std::vector<std::uint32_t> queue{floorRooms[0]};
        seen[floorRooms[0]] = 1;
        while (!queue.empty()) {
            const std::uint32_t cur = queue.back();
            queue.pop_back();
            for (const InteriorDoor& d : a.doors) {
                std::uint32_t other = kInteriorNoRoom;
                if (d.roomA == cur && d.roomB != kInteriorNoRoom)
                    other = d.roomB;
                else if (d.roomB == cur)
                    other = d.roomA;
                if (other != kInteriorNoRoom && !seen[other]) {
                    seen[other] = 1;
                    queue.push_back(other);
                }
            }
        }
        bool connected = true;
        for (std::uint32_t id : floorRooms) connected &= seen[id] != 0;
        Check(connected, "every room of a floor reaches the corridor hub");
    }

    // Stairs: step geometry matches the floor span exactly.
    for (const InteriorStairRun& run : a.stairs) {
        Check(Near(run.topY - run.baseY,
                   run.stepRise * static_cast<float>(run.steps), 1.0e-3f),
              "stair rise*steps equals the floor-to-floor height");
        Check(Near(run.runLength,
                   run.stepRun * static_cast<float>(run.steps), 1.0e-3f),
              "stair run*steps equals the declared run length");
    }

    // Clamp: 99 floors -> 40.
    InteriorParams big = p;
    big.floors = 99;
    InteriorLayout clamped = InteriorGenerator::Generate(big);
    int maxFloor = -100;
    for (const InteriorRoom& room : clamped.rooms)
        maxFloor = std::max(maxFloor, room.floorIndex);
    Check(maxFloor <= 39, "floors clamp to the documented [1, 40] range");
}

// ---------------------------------------------------------------------------
// StreetFurniture
// ---------------------------------------------------------------------------

void TestStreetFurniture() {
    LaneSpline spline;
    spline.points = {{0.0f, 0.0f, 0.0f}, {50.0f, 0.0f, 0.0f},
                     {100.0f, 0.0f, 0.0f}};
    spline.roadWidth = 7.0f;
    spline.startAtIntersection = true;
    spline.endAtIntersection = true;

    StreetFurnitureParams params;
    params.seed = 99u;
    params.lamppostSpacing = 20.0f;
    params.maxPropsPerSpline = 24;

    const auto a = StreetFurnitureGenerator::Generate({spline}, params);
    const auto b = StreetFurnitureGenerator::Generate({spline}, params);
    Check(a.size() == b.size(), "street furniture is deterministic in count");
    bool same = true;
    for (std::size_t i = 0; same && i < a.size(); ++i) {
        same &= a[i].pos[0] == b[i].pos[0] && a[i].pos[2] == b[i].pos[2] &&
                a[i].type == b[i].type;
    }
    Check(same, "street furniture is bit-deterministic");

    // Per-spline cap (counted per emit call, so the total can exceed it only
    // through the bench-bin pair; both increments are guarded identically).
    std::uint32_t maxPerKind = 0;
    for (auto kind : {StreetPropKind::Lamppost, StreetPropKind::Bench,
                      StreetPropKind::FireHydrant}) {
        std::uint32_t count = 0;
        for (const StreetProp& prop : a) count += prop.type == kind;
        maxPerKind = std::max(maxPerKind, count);
    }
    Check(maxPerKind <= params.maxPropsPerSpline,
          "per-kind prop count respects maxPropsPerSpline");

    // Props keep the documented lateral clearance from the centreline.
    const float maxLat =
        spline.roadWidth * 0.5f + params.sidewalkOffset + 0.6f;
    bool clearance = true;
    for (const StreetProp& prop : a) {
        // Spline is the X axis: lateral distance is |z|.
        clearance &= std::fabs(prop.pos[2]) <= maxLat;
    }
    Check(clearance, "props sit beyond the road edge but within the offset");

    // Intersection ends suppress props inside the clearance zone.
    bool insideZone = false;
    for (const StreetProp& prop : a) {
        if (prop.type == StreetPropKind::Lamppost &&
            (prop.arcLength < params.intersectionClearance ||
             prop.arcLength > 100.0f - params.intersectionClearance))
            insideZone = true;
    }
    Check(!insideZone, "lampposts avoid the intersection clearance zones");
}

// ---------------------------------------------------------------------------
// DistrictTheming + CityStyleProfile
// ---------------------------------------------------------------------------

void TestThemingTables() {
    std::string error;
    Check(ValidateThemingTables(error), "theming tables validate");

    for (std::size_t i = 0; i < kDistrictCount; ++i) {
        const DistrictType district = static_cast<DistrictType>(i);
        const DistrictTheme& theme = ThemeForDistrict(district);
        float sum = 0.0f;
        for (float w : theme.archetypeWeights) sum += w;
        Check(std::fabs(sum - 1.0f) < 1.0e-3f,
              "archetype weights sum to 1 for every district");
        Check(theme.minFloors >= 1 && theme.maxFloors >= theme.minFloors,
              "floor range sane for every district");
    }

    const DistrictType miss = DistrictByName("not-a-district");
    Check(static_cast<std::size_t>(miss) == kDistrictCount, "DistrictByName miss returns the sentinel");
    Check(DistrictByName("DOWNTOWN") == DistrictType::DowntownHighRise,
          "DistrictByName is case-insensitive");
    Check(ThemeForDistrict(static_cast<DistrictType>(99)).district ==
              DistrictType::MidtownShops,
          "out-of-range district falls back to MidtownShops");

    // Deterministic archetype selection.
    DistrictTheme theme = ThemeForDistrict(DistrictType::DowntownHighRise);
    DeterministicRng r1(1234u);
    DeterministicRng r2(1234u);
    bool deterministic = true;
    for (int i = 0; i < 32; ++i)
        deterministic &= SelectArchetype(theme, r1) == SelectArchetype(theme, r2);
    Check(deterministic, "SelectArchetype is deterministic per seed");
}

void TestStyleProfiles() {
    std::string error;
    Check(ValidateProfiles(error), "style profiles validate");

    const StyleProfile& miami = ProfileById(StyleProfileId::MiamiVice);
    Check(miami.name == "MiamiVice", "profile lookup by id");
    Check(ProfileName(StyleProfileId::NightCity) == "NightCity",
          "profile name lookup");

    // Blend: weight 0 == a, weight 1 == b (float params).
    const StyleProfile& night = ProfileById(StyleProfileId::NightCity);
    const StyleProfile blend0 = BlendProfiles(miami, night, 0.0f);
    const StyleProfile blend1 = BlendProfiles(miami, night, 1.0f);
    Check(Near(blend0.litFraction, miami.litFraction),
          "blend at w=0 keeps profile a");
    Check(Near(blend1.litFraction, night.litFraction),
          "blend at w=1 keeps profile b");
    Check(blend1.maxFloors >= blend1.minFloors,
          "blended floor range stays ordered");

    // Apply: deterministic + weights renormalized.
    DistrictTheme base = ThemeForDistrict(DistrictType::DowntownHighRise);
    const DistrictTheme t1 =
        ApplyProfileToDistrict(base, miami, 77u, DistrictType::DowntownHighRise);
    const DistrictTheme t2 =
        ApplyProfileToDistrict(base, miami, 77u, DistrictType::DowntownHighRise);
    bool same = true;
    for (std::size_t i = 0; i < kArchetypeCount; ++i)
        same &= t1.archetypeWeights[i] == t2.archetypeWeights[i];
    Check(same, "ApplyProfileToDistrict is deterministic");
    float sum = 0.0f;
    for (float w : t1.archetypeWeights) sum += w;
    Check(std::fabs(sum - 1.0f) < 1.0e-3f,
          "applied archetype weights renormalize to 1");

    // Known contract gap (finding CS-1): a miss currently returns a default
    // profile whose id equals MiamiVice, so callers cannot detect it.
    const StyleProfile& miss = ProfileByName("no-such-profile");
    Check(miss.name.empty(),
          "ProfileByName miss returns the empty default (documented gap)");
}

// ---------------------------------------------------------------------------
// PropLibrary
// ---------------------------------------------------------------------------

void TestPropLibrarySpline() {
    const std::vector<CityPoint> spline{{0.0f, 0.0f}, {200.0f, 0.0f}};
    PropPlacementParams params;
    params.seed = 1337u;
    params.maxPropsPerSpline = 64;
    params.minSpacing = 1.0f;

    const auto a = PlacePropsAlongSpline(spline, 9.0f, params, 0u);
    const auto b = PlacePropsAlongSpline(spline, 9.0f, params, 0u);
    Check(a.size() == b.size(), "prop placement is deterministic in count");
    bool same = true;
    for (std::size_t i = 0; same && i < a.size(); ++i) {
        same &= a[i].position[0] == b[i].position[0] &&
                a[i].position[2] == b[i].position[2] &&
                a[i].type == b[i].type;
    }
    Check(same, "prop placement is bit-deterministic");
    Check(!a.empty(), "a 200 m spline receives props");

    // Dedup: no two placed props are closer than minSpacing.
    bool spaced = true;
    for (std::size_t i = 0; spaced && i < a.size(); ++i) {
        for (std::size_t j = i + 1; j < a.size(); ++j) {
            const float dx = a[i].position[0] - a[j].position[0];
            const float dz = a[i].position[2] - a[j].position[2];
            if (dx * dx + dz * dz < params.minSpacing * params.minSpacing) {
                spaced = false;
                break;
            }
        }
    }
    Check(spaced, "dedup keeps props at least minSpacing apart");

    // PL-1 regression: PalmTree has catalog weight 0.8, so a 200 m spline
    // with a 2.0 m footprint should host ~80 palms (pre-cap), certainly more
    // than one. Current code truncates 0.8 to 0 and clamps to 1.
    std::uint32_t palms = 0;
    for (const PlacedProp& prop : a)
        palms += prop.type == CityStreetPropType::PalmTree;
    Check(palms > 1u,
          "PalmTree (weight 0.8) is placed more than once per spline "
          "(fails until PropLibrary.cpp weight truncation is fixed)");
}

void TestPropLibraryIntersectionAndCap() {
    CityRoadIntersection intersection;
    intersection.position = {0.0f, 0.0f};
    intersection.axisUDirection = {1.0f, 0.0f};
    intersection.axisVDirection = {0.0f, 1.0f};
    intersection.axisUWidth = 18.0f;
    intersection.axisVWidth = 4.5f;

    PropPlacementParams params;
    params.seed = 7u;
    const auto props = PlacePropsAtIntersection(intersection, 9.0f, params, 0u);
    Check(props.size() >= 2u, "intersection places the two traffic lights");
    bool lights = false;
    for (const PlacedProp& prop : props) {
        lights |= prop.type == CityStreetPropType::TrafficLight &&
                  (prop.zone == PlacedProp::Zone::AtIntersectionStart ||
                   prop.zone == PlacedProp::Zone::AtIntersectionEnd);
    }
    Check(lights, "traffic lights are tagged as intersection zone props");

    // Whole-grid generation respects the 4096 cap.
    CityRoadGrid grid = MakeGrid(CityDistrictType::MidtownShops);
    const auto all = GenerateStreetProps(grid.roads, grid.intersections,
                                         CityRoadGridSettings{});
    Check(all.size() <= 4096u, "GenerateStreetProps respects the 4096 cap");
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

}  // namespace

int main() {
    TestBuildingDeterminismAndTaper();
    TestBuildingDamage();
    TestBuildingTransformsAndLOD();
    TestBuildingCity();
    TestCityGridBasicsAndDeterminism();
    TestCityGridMarkingsAndPromenade();
    TestCityGridValidation();
    TestBridge();
    TestInterior();
    TestStreetFurniture();
    TestThemingTables();
    TestStyleProfiles();
    TestPropLibrarySpline();
    TestPropLibraryIntersectionAndCap();

    if (g_failures == 0) {
        std::cout << "All " << g_checks << " PCG round-4 (d05) checks passed.\n";
        return 0;
    }
    std::cerr << g_failures << " of " << g_checks
              << " PCG round-4 (d05) check(s) failed.\n";
    return 1;
}




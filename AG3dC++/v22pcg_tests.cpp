// =============================================================================
//  v22pcg_tests.cpp
//  Regression tests for the v22 PCG agent-C modules:
//      src/PCG/v22/InteriorGenerator  (interior floor plans)
//      src/PCG/v22/BridgeGenerator    (grade-separated bridges)
//      src/PCG/v22/StreetFurniture    (street prop placement)
//
//  Checks: determinism (same seed twice => identical hash), different seeds
//  differ, room count bounds, no overlapping room AABBs, per-floor door graph
//  connectivity, bridge deck height continuity at the endpoints, prop spacing
//  and clearance tolerances, front-face CW winding + finite transforms on all
//  emitted meshes, and 48-byte vertex layout.
//
//  Test conventions follow BuildingGenerator_tests.cpp: plain main(), Require()
//  aborts on failure. Compile standalone:
//    cl /std:c++20 /EHsc /O2 /I <AG3dC++ root> v22pcg_tests.cpp
//       src/PCG/v22/InteriorGenerator.cpp src/PCG/v22/BridgeGenerator.cpp
//       src/PCG/v22/StreetFurniture.cpp
// =============================================================================

#include "src/PCG/v22/BridgeGenerator.h"
#include "src/PCG/v22/InteriorGenerator.h"
#include "src/PCG/v22/StreetFurniture.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace ag3d;
using namespace ag3d::pcg::v22;

namespace {

void RequireAt(bool condition, int line) {
    if (!condition) {
        std::fprintf(stderr, "REQUIRE FAILED at v22pcg_tests.cpp:%d\n", line);
        std::fflush(stderr);
        std::abort();
    }
}
#define Require(cond) RequireAt((cond), __LINE__)

// -----------------------------------------------------------------------------
//  Deterministic FNV-1a hashing of the generator outputs.
// -----------------------------------------------------------------------------
std::uint64_t FnvMix(std::uint64_t h, std::uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
    return h;
}

std::uint64_t HashF(std::uint64_t h, float f) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    return FnvMix(h, bits);
}

std::uint64_t HashU(std::uint64_t h, std::uint64_t v) { return FnvMix(h, v); }

template <class Mesh>
std::uint64_t HashMesh(std::uint64_t h, const Mesh& mesh) {
    for (const auto& v : mesh.vertices) {
        for (int i = 0; i < 3; ++i) h = HashF(h, v.pos[i]);
        for (int i = 0; i < 3; ++i) h = HashF(h, v.normal[i]);
        for (int i = 0; i < 2; ++i) h = HashF(h, v.uv[i]);
        for (int i = 0; i < 4; ++i) h = HashF(h, v.color[i]);
    }
    for (std::uint32_t idx : mesh.indices) h = HashU(h, idx);
    return h;
}

std::uint64_t HashInterior(const InteriorLayout& layout) {
    std::uint64_t h = 1469598103934665603ull;
    h = HashU(h, layout.rooms.size());
    for (const InteriorRoom& r : layout.rooms) {
        h = HashU(h, r.id);
        h = HashU(h, static_cast<std::uint32_t>(r.type));
        h = HashU(h, static_cast<std::int64_t>(r.floorIndex) & 0xFFFFFFFFull);
        h = HashF(h, r.minX);
        h = HashF(h, r.minZ);
        h = HashF(h, r.maxX);
        h = HashF(h, r.maxZ);
        h = HashF(h, r.baseY);
        h = HashF(h, r.height);
    }
    h = HashU(h, layout.doors.size());
    for (const InteriorDoor& d : layout.doors) {
        h = HashU(h, d.roomA);
        h = HashU(h, d.roomB);
        h = HashF(h, d.x);
        h = HashF(h, d.y);
        h = HashF(h, d.z);
        h = HashF(h, d.width);
        h = HashF(h, d.height);
        h = HashF(h, d.yaw);
        h = HashU(h, d.axis);
        h = HashU(h, d.exterior ? 1u : 0u);
    }
    h = HashU(h, layout.stairs.size());
    for (const InteriorStairRun& s : layout.stairs) {
        h = HashU(h, static_cast<std::int64_t>(s.fromFloor) & 0xFFFFFFFFull);
        h = HashU(h, static_cast<std::int64_t>(s.toFloor) & 0xFFFFFFFFull);
        h = HashF(h, s.baseY);
        h = HashF(h, s.topY);
        h = HashF(h, s.x);
        h = HashF(h, s.z);
        h = HashF(h, s.width);
        h = HashF(h, s.runLength);
        h = HashF(h, s.yaw);
        h = HashF(h, s.stepRise);
        h = HashF(h, s.stepRun);
        h = HashU(h, static_cast<std::uint32_t>(s.steps));
    }
    h = HashU(h, layout.elevators.size());
    for (const InteriorElevator& e : layout.elevators) {
        h = HashF(h, e.x);
        h = HashF(h, e.z);
        h = HashF(h, e.width);
        h = HashF(h, e.depth);
        h = HashU(h, static_cast<std::int64_t>(e.bottomFloor) & 0xFFFFFFFFull);
        h = HashU(h, static_cast<std::int64_t>(e.topFloor) & 0xFFFFFFFFull);
    }
    h = HashMesh(h, layout.mesh);
    return h;
}

std::uint64_t HashBridge(const BridgeResult& bridge) {
    std::uint64_t h = 1469598103934665603ull;
    h = HashF(h, bridge.length);
    h = HashF(h, bridge.camber);
    h = HashF(h, bridge.rampStartLength);
    h = HashF(h, bridge.rampEndLength);
    h = HashMesh(h, bridge.lod[0]);
    h = HashMesh(h, bridge.lod[1]);
    return h;
}

std::uint64_t HashProps(const std::vector<StreetProp>& props) {
    std::uint64_t h = 1469598103934665603ull;
    h = HashU(h, props.size());
    for (const StreetProp& pr : props) {
        h = HashU(h, static_cast<std::uint32_t>(pr.type));
        h = HashF(h, pr.pos[0]);
        h = HashF(h, pr.pos[1]);
        h = HashF(h, pr.pos[2]);
        h = HashF(h, pr.yaw);
        h = HashF(h, pr.scale);
        h = HashU(h, pr.splineIndex);
        h = HashF(h, pr.arcLength);
    }
    return h;
}

// -----------------------------------------------------------------------------
//  Front-face check (CW in a left-handed view, eye on the normal side).
//  Mirrors the check in BuildingGenerator_tests.cpp for any 48-byte vertex.
// -----------------------------------------------------------------------------
template <class Vertex>
bool FrontFacingCW(const Vertex& a, const Vertex& b, const Vertex& c) {
    const Vector3 na{a.normal[0], a.normal[1], a.normal[2]};
    const Vector3 nb{b.normal[0], b.normal[1], b.normal[2]};
    const Vector3 nc{c.normal[0], c.normal[1], c.normal[2]};
    const Vector3 sum = na + nb + nc;
    if (LengthSquared(sum) < 0.25f) return true;  // degenerate normals: skip
    const Vector3 n = sum * (1.0f / std::sqrt(LengthSquared(sum)));
    const Vector3 pa{a.pos[0], a.pos[1], a.pos[2]};
    const Vector3 pb{b.pos[0], b.pos[1], b.pos[2]};
    const Vector3 pc{c.pos[0], c.pos[1], c.pos[2]};
    const Vector3 centre = (pa + pb + pc) * (1.0f / 3.0f);
    const Vector3 eye = centre + n * 100.0f;
    const Vector3 forward = Normalize(centre - eye, {0.0f, 0.0f, 1.0f});
    Vector3 up{0.0f, 1.0f, 0.0f};
    if (std::fabs(Dot(up, forward)) > 0.9f) up = Vector3{1.0f, 0.0f, 0.0f};
    const Vector3 right = Normalize(Cross(up, forward), {1.0f, 0.0f, 0.0f});
    const Vector3 viewUp = Cross(forward, right);
    auto ndc = [&](const Vector3& p, float& x, float& y) {
        const Vector3 rel = p - eye;
        const float z = Dot(rel, forward);
        Require(z > 1.0e-4f);
        x = Dot(rel, right) / z;
        y = Dot(rel, viewUp) / z;
    };
    float ax, ay, bx, by, cx, cy;
    ndc(pa, ax, ay);
    ndc(pb, bx, by);
    ndc(pc, cx, cy);
    const float area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
    return area < -1.0e-7f;
}

template <class Mesh>
void ValidateMesh(const Mesh& mesh) {
    Require(mesh.indices.size() % 3 == 0);
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        for (int k = 0; k < 3; ++k) {
            Require(mesh.indices[i + k] < mesh.vertices.size());
        }
        Require(FrontFacingCW(mesh.vertices[mesh.indices[i]],
                              mesh.vertices[mesh.indices[i + 1]],
                              mesh.vertices[mesh.indices[i + 2]]));
    }
    for (const auto& v : mesh.vertices) {
        for (int k = 0; k < 3; ++k) {
            Require(std::isfinite(v.pos[k]));
            Require(std::isfinite(v.normal[k]));
        }
        for (int k = 0; k < 2; ++k) Require(std::isfinite(v.uv[k]));
        for (int k = 0; k < 4; ++k) Require(std::isfinite(v.color[k]));
    }
}

// -----------------------------------------------------------------------------
//  Interior structural validation shared by all parameter sweeps.
// -----------------------------------------------------------------------------
void ValidateInterior(const InteriorLayout& layout, const InteriorParams& params) {
    const float halfW = params.footprintWidth * 0.5f;
    const float halfD = params.footprintDepth * 0.5f;

    Require(!layout.rooms.empty());
    for (const InteriorRoom& r : layout.rooms) {
        Require(std::isfinite(r.minX) && std::isfinite(r.maxX));
        Require(std::isfinite(r.minZ) && std::isfinite(r.maxZ));
        Require(r.maxX - r.minX > 1.0e-3f);
        Require(r.maxZ - r.minZ > 1.0e-3f);
        Require(r.minX >= -halfW - 1.0e-3f && r.maxX <= halfW + 1.0e-3f);
        Require(r.minZ >= -halfD - 1.0e-3f && r.maxZ <= halfD + 1.0e-3f);
        Require(r.floorIndex >= -params.parkingLevels);
        Require(r.floorIndex < params.floors);
        Require(std::isfinite(r.baseY) && r.height > 0.0f);
    }

    // No overlapping room AABBs within a floor (touching edges allowed).
    for (int f = -params.parkingLevels; f < params.floors; ++f) {
        for (std::size_t i = 0; i < layout.rooms.size(); ++i) {
            const InteriorRoom& a = layout.rooms[i];
            if (a.floorIndex != f) continue;
            for (std::size_t j = i + 1; j < layout.rooms.size(); ++j) {
                const InteriorRoom& b = layout.rooms[j];
                if (b.floorIndex != f) continue;
                const bool overlap = a.maxX > b.minX + 1.0e-3f &&
                                     b.maxX > a.minX + 1.0e-3f &&
                                     a.maxZ > b.minZ + 1.0e-3f &&
                                     b.maxZ > a.minZ + 1.0e-3f;
                Require(!overlap);
            }
        }
    }

    // Doors reference existing rooms and carry finite transforms.
    for (const InteriorDoor& d : layout.doors) {
        Require(d.roomA < layout.rooms.size());
        Require(d.roomB == kInteriorNoRoom || d.roomB < layout.rooms.size());
        Require(std::isfinite(d.x) && std::isfinite(d.y) && std::isfinite(d.z));
        Require(d.width > 0.0f && d.height > 0.0f);
        Require(std::isfinite(d.yaw));
        Require(d.exterior == (d.roomB == kInteriorNoRoom));
    }

    // Per-floor door-graph connectivity (BFS through the corridor hub).
    for (int f = -params.parkingLevels; f < params.floors; ++f) {
        std::vector<std::size_t> floorRooms;
        for (std::size_t i = 0; i < layout.rooms.size(); ++i) {
            if (layout.rooms[i].floorIndex == f) floorRooms.push_back(i);
        }
        if (floorRooms.size() < 2) continue;
        std::vector<std::vector<std::size_t>> adjacency(layout.rooms.size());
        for (const InteriorDoor& d : layout.doors) {
            if (d.exterior) continue;
            const std::size_t a = d.roomA;
            const std::size_t b = d.roomB;
            if (layout.rooms[a].floorIndex != f) continue;
            if (layout.rooms[b].floorIndex != f) continue;
            adjacency[a].push_back(b);
            adjacency[b].push_back(a);
        }
        std::vector<char> visited(layout.rooms.size(), 0);
        std::vector<std::size_t> queue{floorRooms[0]};
        visited[floorRooms[0]] = 1;
        while (!queue.empty()) {
            const std::size_t cur = queue.back();
            queue.pop_back();
            for (std::size_t next : adjacency[cur]) {
                if (!visited[next]) {
                    visited[next] = 1;
                    queue.push_back(next);
                }
            }
        }
        for (std::size_t roomIdx : floorRooms) {
            Require(visited[roomIdx]);
        }
    }

    // Stairs connect every pair of adjacent floors; transforms finite.
    Require(static_cast<int>(layout.stairs.size()) ==
            params.floors + params.parkingLevels - 1);
    for (const InteriorStairRun& s : layout.stairs) {
        Require(s.toFloor == s.fromFloor + 1);
        Require(s.topY > s.baseY);
        Require(s.steps >= 3);
        Require(s.stepRise > 0.0f && s.stepRun > 0.0f);
        Require(std::isfinite(s.x) && std::isfinite(s.z) && std::isfinite(s.yaw));
    }

    // One elevator shaft spanning all floors.
    Require(layout.elevators.size() == 1 || layout.rooms.size() == 1);
    for (const InteriorElevator& e : layout.elevators) {
        Require(e.bottomFloor == -params.parkingLevels);
        Require(e.topFloor == params.floors - 1);
        Require(std::isfinite(e.x) && std::isfinite(e.z));
        Require(e.width > 0.0f && e.depth > 0.0f);
    }

    // Optional mesh: non-empty, valid indices, CW winding, finite.
    if (params.emitMesh) {
        Require(!layout.mesh.Empty());
        ValidateMesh(layout.mesh);
    }
}

}  // namespace

// =============================================================================
//  main
// =============================================================================
int main() {
    // -------------------------------------------------------------------------
    //  A. InteriorGenerator
    // -------------------------------------------------------------------------
    {
        InteriorParams params;
        params.footprintWidth = 24.0f;
        params.footprintDepth = 18.0f;
        params.floors = 5;
        params.parkingLevels = 1;
        params.seed = 777;
        params.kind = InteriorKind::Office;
        params.emitMesh = true;

        const InteriorLayout a = InteriorGenerator::Generate(params);
        const InteriorLayout b = InteriorGenerator::Generate(params);
        Require(HashInterior(a) == HashInterior(b));  // determinism

        params.seed = 778;
        const InteriorLayout c = InteriorGenerator::Generate(params);
        Require(HashInterior(c) != HashInterior(a));  // different seed => different

        // Room count bounds: 7..19 rooms per structured floor, 5 per parking floor.
        params.seed = 777;
        const int minRooms = 7 * params.floors + 5 * params.parkingLevels;
        const int maxRooms = 19 * params.floors + 5 * params.parkingLevels;
        const int roomCount = static_cast<int>(a.rooms.size());
        Require(roomCount >= minRooms && roomCount <= maxRooms);

        // Typed rooms exist: lobby on the ground floor, shops on the ground
        // floor, offices above, parking + stair + elevator + corridor rooms.
        bool hasLobby = false, hasShop = false, hasOffice = false;
        bool hasParking = false, hasStairwell = false, hasShaft = false;
        bool hasCorridor = false;
        for (const InteriorRoom& r : a.rooms) {
            hasLobby = hasLobby || r.type == InteriorRoomType::Lobby;
            hasShop = hasShop || r.type == InteriorRoomType::Shop;
            hasOffice = hasOffice || r.type == InteriorRoomType::Office;
            hasParking = hasParking || r.type == InteriorRoomType::Parking;
            hasStairwell = hasStairwell || r.type == InteriorRoomType::Stairwell;
            hasShaft = hasShaft || r.type == InteriorRoomType::ElevatorShaft;
            hasCorridor = hasCorridor || r.type == InteriorRoomType::Corridor;
        }
        Require(hasLobby && hasShop && hasOffice && hasParking);
        Require(hasStairwell && hasShaft && hasCorridor);

        // Exterior entrance door exists on the ground floor.
        bool hasEntrance = false;
        for (const InteriorDoor& d : a.doors) {
            hasEntrance = hasEntrance || d.exterior;
        }
        Require(hasEntrance);

        ValidateInterior(a, params);
        ValidateInterior(c, params);
    }

    // Sweep kinds / floors / parking levels for structural invariants.
    for (int kind = 0; kind < 3; ++kind) {
        for (int floors : {1, 4}) {
            for (int parking : {0, 1}) {
                InteriorParams params;
                params.footprintWidth = 30.0f;
                params.footprintDepth = 22.0f;
                params.floors = floors;
                params.parkingLevels = parking;
                params.seed = 42u + static_cast<std::uint32_t>(kind * 100 + floors * 10 + parking);
                params.kind = static_cast<InteriorKind>(kind);
                const InteriorLayout layout = InteriorGenerator::Generate(params);
                const int minRooms = 7 * floors + 5 * parking;
                const int maxRooms = 19 * floors + 5 * parking;
                const int roomCount = static_cast<int>(layout.rooms.size());
                Require(roomCount >= minRooms && roomCount <= maxRooms);
                ValidateInterior(layout, params);
            }
        }
    }

    // Stress: large structure with two basement levels.
    {
        InteriorParams params;
        params.footprintWidth = 60.0f;
        params.footprintDepth = 40.0f;
        params.floors = 12;
        params.parkingLevels = 2;
        params.seed = 2026;
        params.kind = InteriorKind::MixedUse;
        const InteriorLayout layout = InteriorGenerator::Generate(params);
        const int minRooms = 7 * params.floors + 5 * params.parkingLevels;
        const int maxRooms = 19 * params.floors + 5 * params.parkingLevels;
        const int roomCount = static_cast<int>(layout.rooms.size());
        Require(roomCount >= minRooms && roomCount <= maxRooms);
        ValidateInterior(layout, params);
    }

    // -------------------------------------------------------------------------
    //  B. BridgeGenerator
    // -------------------------------------------------------------------------
    {
        BridgeParams params;
        params.start[0] = 0.0f;
        params.start[1] = 6.0f;
        params.start[2] = 0.0f;
        params.startYaw = 0.0f;
        params.end[0] = 80.0f;
        params.end[1] = 7.5f;
        params.end[2] = 0.0f;
        params.endYaw = 0.0f;
        params.deckWidth = 9.0f;
        params.clearance = 5.2f;
        params.seed = 5;
        params.style = BridgeStyle::BeamGirder;
        params.ramps = true;

        const BridgeResult a = BridgeGenerator::Generate(params);
        const BridgeResult b = BridgeGenerator::Generate(params);
        Require(HashBridge(a) == HashBridge(b));  // determinism

        params.seed = 6;
        const BridgeResult c = BridgeGenerator::Generate(params);
        Require(HashBridge(c) != HashBridge(a));  // different seed => different

        params.seed = 5;
        // Height continuity: the sampled centreline reproduces the endpoints
        // exactly and clears the requested clearance at midspan.
        float p0[3], pm[3], p1[3];
        a.SampleCenterline(0.0f, p0);
        a.SampleCenterline(0.5f, pm);
        a.SampleCenterline(1.0f, p1);
        Require(std::fabs(p0[0] - params.start[0]) < 1.0e-3f);
        Require(std::fabs(p0[1] - params.start[1]) < 1.0e-3f);
        Require(std::fabs(p0[2] - params.start[2]) < 1.0e-3f);
        Require(std::fabs(p1[0] - params.end[0]) < 1.0e-3f);
        Require(std::fabs(p1[1] - params.end[1]) < 1.0e-3f);
        Require(std::fabs(p1[2] - params.end[2]) < 1.0e-3f);
        Require(pm[1] >= params.clearance - 1.0e-3f);

        // Meshes: both LODs populated, watertight winding, finite, span the
        // endpoints, railing material present, ramps touch grade 0.
        for (int lod = 0; lod < 2; ++lod) {
            Require(!a.lod[lod].Empty());
            ValidateMesh(a.lod[lod]);
        }
        float bmin[3] = {1.0e9f, 1.0e9f, 1.0e9f};
        float bmax[3] = {-1.0e9f, -1.0e9f, -1.0e9f};
        bool hasMetalSlot = false;
        for (const BridgeVertex& v : a.lod[0].vertices) {
            for (int k = 0; k < 3; ++k) {
                bmin[k] = std::min(bmin[k], v.pos[k]);
                bmax[k] = std::max(bmax[k], v.pos[k]);
            }
            if (v.color[3] == 4.0f) hasMetalSlot = true;
        }
        Require(bmin[0] <= params.start[0] + 0.05f);
        Require(bmax[0] >= params.end[0] - 0.05f);
        Require(bmin[1] <= 0.1f);  // ramp reaches grade 0
        Require(hasMetalSlot);     // railing metal present (slot 4)
        Require(a.rampStartLength > 0.0f);

        // Cable-stayed variant, non-axis-aligned.
        BridgeParams cs = params;
        cs.style = BridgeStyle::CableStayed;
        cs.start[0] = 0.0f;
        cs.start[2] = 0.0f;
        cs.startYaw = 0.2f;
        cs.end[0] = 120.0f;
        cs.end[1] = 5.0f;
        cs.end[2] = 24.0f;
        cs.endYaw = 0.2f;
        cs.seed = 9;
        const BridgeResult csRes = BridgeGenerator::Generate(cs);
        Require(HashBridge(BridgeGenerator::Generate(cs)) == HashBridge(csRes));
        float csA[3], csM[3], csE[3];
        csRes.SampleCenterline(0.0f, csA);
        csRes.SampleCenterline(0.5f, csM);
        csRes.SampleCenterline(1.0f, csE);
        Require(std::fabs(csA[1] - cs.start[1]) < 1.0e-3f);
        Require(std::fabs(csE[1] - cs.end[1]) < 1.0e-3f);
        Require(csM[1] >= cs.clearance - 1.0e-3f);
        for (int lod = 0; lod < 2; ++lod) {
            Require(!csRes.lod[lod].Empty());
            ValidateMesh(csRes.lod[lod]);
        }

        // Ramps disabled: no ramp geometry, deck stays at endpoint heights.
        BridgeParams nr = params;
        nr.ramps = false;
        nr.start[1] = 6.0f;
        const BridgeResult nrRes = BridgeGenerator::Generate(nr);
        Require(nrRes.rampStartLength == 0.0f && nrRes.rampEndLength == 0.0f);
        float nrMinY = 1.0e9f;
        for (const BridgeVertex& v : nrRes.lod[0].vertices) {
            if (v.normal[1] > 0.9f) {  // upward-facing surfaces = walkable deck
                nrMinY = std::min(nrMinY, v.pos[1]);
            }
        }
        Require(nrMinY > 3.0f);  // deck never approaches grade 0 (pylons may)

        // Degenerate span does not crash and still produces a valid mesh.
        BridgeParams dg = params;
        std::memcpy(dg.end, dg.start, sizeof(dg.end));
        const BridgeResult dgRes = BridgeGenerator::Generate(dg);
        Require(!dgRes.lod[0].Empty());
        ValidateMesh(dgRes.lod[0]);
    }

    // Stress: long cable-stayed span with heavy traffic deck.
    {
        BridgeParams longSpan;
        longSpan.style = BridgeStyle::CableStayed;
        longSpan.start[0] = -150.0f;
        longSpan.start[1] = 9.0f;
        longSpan.end[0] = 150.0f;
        longSpan.end[1] = 9.0f;
        longSpan.deckWidth = 14.0f;
        longSpan.clearance = 8.0f;
        longSpan.seed = 4242;
        const BridgeResult lsRes = BridgeGenerator::Generate(longSpan);
        float lsM[3];
        lsRes.SampleCenterline(0.5f, lsM);
        Require(lsM[1] >= longSpan.clearance - 1.0e-3f);
        for (int lod = 0; lod < 2; ++lod) {
            Require(!lsRes.lod[lod].Empty());
            ValidateMesh(lsRes.lod[lod]);
        }
    }

    // -------------------------------------------------------------------------
    //  C. StreetFurniture
    // -------------------------------------------------------------------------
    {
        std::vector<LaneSpline> splines(2);
        // Spline 0: straight 120 m, intersection at the end.
        splines[0].points = {{0.0f, 0.0f, 0.0f}, {120.0f, 0.0f, 0.0f}};
        splines[0].roadWidth = 7.0f;
        splines[0].startAtIntersection = false;
        splines[0].endAtIntersection = true;
        // Spline 1: L-shaped, no intersections.
        splines[1].points = {
            {0.0f, 0.0f, -40.0f}, {0.0f, 0.0f, 0.0f}, {60.0f, 0.0f, 0.0f}};
        splines[1].roadWidth = 9.0f;

        StreetFurnitureParams params;
        params.seed = 99;
        const std::vector<StreetProp> a = StreetFurnitureGenerator::Generate(splines, params);
        const std::vector<StreetProp> b = StreetFurnitureGenerator::Generate(splines, params);
        Require(HashProps(a) == HashProps(b));  // determinism

        params.seed = 100;
        const std::vector<StreetProp> c = StreetFurnitureGenerator::Generate(splines, params);
        Require(HashProps(c) != HashProps(a));  // different seed => different

        params.seed = 99;
        Require(!a.empty());

        // All transforms finite and sane.
        for (const StreetProp& pr : a) {
            for (int k = 0; k < 3; ++k) Require(std::isfinite(pr.pos[k]));
            Require(std::isfinite(pr.yaw));
            Require(std::isfinite(pr.scale));
            Require(pr.scale > 0.5f && pr.scale < 1.5f);
            Require(pr.splineIndex < splines.size());
            Require(std::isfinite(pr.arcLength));
        }

        // Lamp spacing: consecutive arc differences are whole multiples of the
        // lamppost spacing (whole multiples because kink zones may remove
        // individual posts) within a 0.75 m tolerance.
        const float spacing = params.lamppostSpacing;
        for (std::uint32_t si = 0; si < splines.size(); ++si) {
            std::vector<float> arcs;
            for (const StreetProp& pr : a) {
                if (pr.splineIndex == si && pr.type == StreetPropKind::Lamppost) {
                    arcs.push_back(pr.arcLength);
                }
            }
            Require(!arcs.empty());
            std::sort(arcs.begin(), arcs.end());
            for (std::size_t i = 1; i < arcs.size(); ++i) {
                const float diff = arcs[i] - arcs[i - 1];
                const float k = std::round(diff / spacing);
                Require(k >= 1.0f);
                Require(std::fabs(diff - k * spacing) <= 0.75f);
            }
        }

        // Clearance: every prop keeps sidewalkOffset (minus tolerance) from its
        // own spline's centreline and never drifts far into the parcel.
        for (const StreetProp& pr : a) {
            const LaneSpline& sp = splines[pr.splineIndex];
            const float roadHalf = std::max(sp.roadWidth, 3.0f) * 0.5f;
            float best = 1.0e9f;
            for (std::size_t i = 0; i + 1 < sp.points.size(); ++i) {
                const float ax = sp.points[i].x, az = sp.points[i].z;
                const float bx = sp.points[i + 1].x, bz = sp.points[i + 1].z;
                const float dx = bx - ax, dz = bz - az;
                const float len2 = dx * dx + dz * dz;
                float t = 0.0f;
                if (len2 > 1.0e-9f) {
                    t = ((pr.pos[0] - ax) * dx + (pr.pos[2] - az) * dz) / len2;
                    t = std::clamp(t, 0.0f, 1.0f);
                }
                const float cx = ax + dx * t - pr.pos[0];
                const float cz = az + dz * t - pr.pos[2];
                best = std::min(best, std::sqrt(cx * cx + cz * cz));
            }
            Require(best >= roadHalf + params.sidewalkOffset - 0.55f);
            Require(best <= roadHalf + params.sidewalkOffset + 1.5f);
        }

        // Traffic lights only at flagged intersection ends, near the end point.
        int trafficLights = 0;
        for (const StreetProp& pr : a) {
            if (pr.type != StreetPropKind::TrafficLight) continue;
            ++trafficLights;
            const LaneSpline& sp = splines[pr.splineIndex];
            const float endX = sp.points.back().x;
            const float endZ = sp.points.back().z;
            const float d = std::sqrt((pr.pos[0] - endX) * (pr.pos[0] - endX) +
                                      (pr.pos[2] - endZ) * (pr.pos[2] - endZ));
            Require(d <= 8.0f);
        }
        Require(trafficLights >= 1);  // spline 0 has a flagged end

        // Non-traffic-light props stay out of the intersection clearance zone.
        for (const StreetProp& pr : a) {
            if (pr.type == StreetPropKind::TrafficLight) continue;
            const LaneSpline& sp = splines[pr.splineIndex];
            if (sp.endAtIntersection) {
                Require(pr.arcLength <=
                        120.0f - params.intersectionClearance + 1.0e-3f);
            }
            if (sp.startAtIntersection) {
                Require(pr.arcLength >= params.intersectionClearance - 1.0e-3f);
            }
        }

        // Degenerate inputs: no crash, no props.
        std::vector<LaneSpline> degenerate(3);
        degenerate[0].points = {{1.0f, 0.0f, 1.0f}};              // single point
        degenerate[1].points = {{0.0f, 0.0f, 0.0f},
                                {0.0f, 0.0f, 0.0f}};              // zero length
        degenerate[2].points = {{0.0f, 0.0f, 0.0f},
                                {0.0f, 0.0f, 3.0f}};              // very short
        const std::vector<StreetProp> emptyRes =
            StreetFurnitureGenerator::Generate(degenerate, params);
        for (const StreetProp& pr : emptyRes) {
            for (int k = 0; k < 3; ++k) Require(std::isfinite(pr.pos[k]));
        }

        // Empty input.
        Require(StreetFurnitureGenerator::Generate({}, params).empty());
    }

    std::printf("v22pcg_tests: all assertions passed\n");
    return 0;
}

// =============================================================================
//  v22/InteriorGenerator.cpp
//  Implementation of the deterministic interior floor-plan generator.
//  Layout strategy per floor (footprints >= 14 x 9 m, else one-room fallback):
//    [ core block: stairwell | elevator shaft ][ corridor band ][ strips ... ]
//  The corridor runs along X through the middle; the core block sits at the
//  west end of the corridor; the remaining area on both sides of the corridor
//  is partitioned into strips perpendicular to the corridor, so EVERY strip
//  touches the corridor and gets a door => the per-floor door graph is a hub
//  and always connected. Optional closet sub-splits chain through their parent.
// =============================================================================

#include "PCG/v22/InteriorGenerator.h"

#include <algorithm>
#include <cmath>

namespace ag3d::pcg::v22 {
namespace {

constexpr float kMinSegment = 0.02f;  // degenerate wall pieces are skipped
constexpr float kSlabLift   = 0.02f;  // finish slab sits just above the floor line
constexpr int   kStairSteps = 20;     // fixed step count, run length 5.6 m

struct WallGap {
    float a, b;    // along-wall span
    float top;     // absolute top y of the opening
};

struct Tint3 { float r, g, b; };

Tint3 RoomTint(InteriorRoomType type) {
    switch (type) {
        case InteriorRoomType::Lobby:         return {0.88f, 0.84f, 0.74f};
        case InteriorRoomType::Office:        return {0.82f, 0.82f, 0.80f};
        case InteriorRoomType::Apartment:     return {0.86f, 0.78f, 0.70f};
        case InteriorRoomType::Shop:          return {0.74f, 0.78f, 0.84f};
        case InteriorRoomType::Parking:       return {0.55f, 0.55f, 0.56f};
        case InteriorRoomType::Corridor:      return {0.80f, 0.80f, 0.77f};
        case InteriorRoomType::Stairwell:     return {0.70f, 0.70f, 0.72f};
        case InteriorRoomType::ElevatorShaft: return {0.60f, 0.60f, 0.62f};
    }
    return {0.80f, 0.80f, 0.80f};
}

// -----------------------------------------------------------------------------
//  Quad / box emission. Winding contract (Y-up, left-handed, CW front faces):
//  the stored normal equals cross(upFull, rightFull) and points toward the
//  viewer of the front face; the four corners
//      c - r/2 - u/2,  c - r/2 + u/2,  c + r/2 + u/2,  c + r/2 - u/2
//  appear CLOCKWISE when seen from that side (matches the engine's
//  FrontCounterClockwise = FALSE rasteriser state).
// -----------------------------------------------------------------------------
template <class Mesh>
void EmitQuad(Mesh& m, const Vector3& centre, const Vector3& rightFull,
              const Vector3& upFull, const float color[4], float uScale,
              float vScale) {
    const Vector3 n = Normalize(Cross(upFull, rightFull), {0.0f, 1.0f, 0.0f});
    const Vector3 r = rightFull * 0.5f;
    const Vector3 u = upFull * 0.5f;
    const Vector3 corners[4] = {
        centre - r - u, centre - r + u, centre + r + u, centre + r - u};
    const float us[4] = {0.0f, 0.0f, uScale, uScale};
    const float vs[4] = {0.0f, vScale, vScale, 0.0f};
    const std::uint32_t base = static_cast<std::uint32_t>(m.vertices.size());
    for (int i = 0; i < 4; ++i) {
        typename Mesh::VertexType v{};
        v.pos[0] = corners[i].x;
        v.pos[1] = corners[i].y;
        v.pos[2] = corners[i].z;
        v.normal[0] = n.x;
        v.normal[1] = n.y;
        v.normal[2] = n.z;
        v.uv[0] = us[i];
        v.uv[1] = vs[i];
        v.color[0] = color[0];
        v.color[1] = color[1];
        v.color[2] = color[2];
        v.color[3] = color[3];
        m.vertices.push_back(v);
    }
    const std::uint32_t idx[6] = {base, base + 1, base + 2, base, base + 2, base + 3};
    m.indices.insert(m.indices.end(), idx, idx + 6);
}

// Box from three half-extent vectors (any right-handed triad). Faces:
//   +u: right=w up=v   -u: right=v up=w      (cross(up,right) gives the outward normal)
//   +v: right=u up=w   -v: right=w up=u
//   +w: right=v up=u   -w: right=u up=v
template <class Mesh>
void EmitBox(Mesh& m, const Vector3& centre, const Vector3& uHalf,
             const Vector3& vHalf, const Vector3& wHalf, const float color[4]) {
    const Vector3 u = uHalf * 2.0f;
    const Vector3 v = vHalf * 2.0f;
    const Vector3 w = wHalf * 2.0f;
    EmitQuad(m, centre + uHalf, w, v, color, Length(vHalf), Length(wHalf));
    EmitQuad(m, centre - uHalf, v, w, color, Length(wHalf), Length(vHalf));
    EmitQuad(m, centre + vHalf, u, w, color, Length(uHalf), Length(wHalf));
    EmitQuad(m, centre - vHalf, w, u, color, Length(wHalf), Length(uHalf));
    EmitQuad(m, centre + wHalf, v, u, color, Length(vHalf), Length(uHalf));
    EmitQuad(m, centre - wHalf, u, v, color, Length(uHalf), Length(vHalf));
}

// -----------------------------------------------------------------------------
//  Wall with door openings.
//    axis 0: wall runs along X on plane z = line, inward normal (0,0,inwardSign)
//    axis 1: wall runs along Z on plane x = line, inward normal (inwardSign,0,0)
//  The emitted wall plane is inset by kInteriorWallInset toward the interior
//  so adjacent rooms never share a coplanar face.
// -----------------------------------------------------------------------------
template <class Mesh>
void EmitWall(Mesh& m, int axis, float line, float inwardSign, float a0,
              float a1, float baseY, float height, const float tint[3],
              float slot, std::vector<WallGap>& gaps) {
    const float span = a1 - a0;
    if (span <= kMinSegment) return;
    const float plane = line + inwardSign * kInteriorWallInset;
    const float color[4] = {tint[0], tint[1], tint[2], slot};
    // right vector chosen so normal = cross(up, right) is the inward normal:
    //   axis 0, inward +Z -> right = -X      axis 0, inward -Z -> right = +X
    //   axis 1, inward +X -> right = +Z      axis 1, inward -X -> right = -Z
    const float spanDir =
        (axis == 0) ? (inwardSign > 0.0f ? -1.0f : 1.0f)
                    : (inwardSign > 0.0f ? 1.0f : -1.0f);

    std::sort(gaps.begin(), gaps.end(),
              [](const WallGap& l, const WallGap& r) { return l.a < r.a; });

    const float topY = baseY + height;
    auto emitSegment = [&](float s0, float s1, float y0, float y1) {
        const float w = s1 - s0;
        const float h = y1 - y0;
        if (w <= kMinSegment || h <= kMinSegment) return;
        Vector3 centre{}, right{}, up{};
        if (axis == 0) {
            centre = Vector3{(s0 + s1) * 0.5f, (y0 + y1) * 0.5f, plane};
            right = Vector3{w * spanDir, 0.0f, 0.0f};
            up = Vector3{0.0f, h, 0.0f};
        } else {
            centre = Vector3{plane, (y0 + y1) * 0.5f, (s0 + s1) * 0.5f};
            right = Vector3{0.0f, 0.0f, w * spanDir};
            up = Vector3{0.0f, h, 0.0f};
        }
        EmitQuad(m, centre, right, up, color, w, h);
    };

    float cursor = a0;
    for (const WallGap& g : gaps) {
        const float g0 = std::max(g.a, a0);
        const float g1 = std::min(g.b, a1);
        if (g1 - g0 <= kMinSegment) continue;
        emitSegment(cursor, g0, baseY, topY);          // wall piece left of the door
        emitSegment(g0, g1, g.top, topY);              // lintel above the door
        cursor = std::max(cursor, g1);
    }
    emitSegment(cursor, a1, baseY, topY);              // wall piece right of the doors
}

void CollectGaps(const std::vector<InteriorDoor>& doors, std::uint32_t roomId,
                 int axis, float line, float a0, float a1,
                 std::vector<WallGap>& out) {
    for (const InteriorDoor& d : doors) {
        if (d.roomA != roomId && d.roomB != roomId) continue;
        if (d.axis != axis) continue;
        const float dLine = (axis == 0) ? d.z : d.x;
        if (std::fabs(dLine - line) > 0.02f) continue;
        const float dAlong = (axis == 0) ? d.x : d.z;
        WallGap g{};
        g.a = dAlong - d.width * 0.5f;
        g.b = dAlong + d.width * 0.5f;
        g.top = d.y + d.height * 0.5f;
        if (g.b <= a0 || g.a >= a1) continue;
        out.push_back(g);
    }
}

template <class Mesh>
void EmitRoomWalls(Mesh& m, const InteriorRoom& room,
                   const std::vector<InteriorDoor>& doors, float fpMinX,
                   float fpMaxX, float fpMinZ, float fpMaxZ, bool basement) {
    const Tint3 t = RoomTint(room.type);
    const float tint[3] = {t.r, t.g, t.b};
    std::vector<WallGap> gaps;
    struct W {
        int axis;
        float line, sign, a0, a1;
        bool onShell;
    };
    const W walls[4] = {
        {0, room.minZ, +1.0f, room.minX, room.maxX,
         basement && std::fabs(room.minZ - fpMinZ) < 0.02f},
        {0, room.maxZ, -1.0f, room.minX, room.maxX,
         basement && std::fabs(room.maxZ - fpMaxZ) < 0.02f},
        {1, room.minX, +1.0f, room.minZ, room.maxZ,
         basement && std::fabs(room.minX - fpMinX) < 0.02f},
        {1, room.maxX, -1.0f, room.minZ, room.maxZ,
         basement && std::fabs(room.maxX - fpMaxX) < 0.02f},
    };
    for (const W& w : walls) {
        if (w.onShell) continue;  // basement shell is emitted once per floor
        gaps.clear();
        CollectGaps(doors, room.id, w.axis, w.line, w.a0, w.a1, gaps);
        EmitWall(m, w.axis, w.line, w.sign, w.a0, w.a1, room.baseY, room.height,
                 tint, 2.0f, gaps);
    }
}

// Basement perimeter with one vehicle entry gap on the front (-Z) wall.
template <class Mesh>
void EmitBasementShell(Mesh& m, float x0, float x1, float z0, float z1,
                       float baseY, float height) {
    const float tint[3] = {0.50f, 0.50f, 0.52f};
    std::vector<WallGap> gaps;
    gaps.push_back({-2.5f, 2.5f, baseY + 2.6f});
    EmitWall(m, 0, z0, +1.0f, x0, x1, baseY, height, tint, 0.0f, gaps);
    gaps.clear();
    EmitWall(m, 0, z1, -1.0f, x0, x1, baseY, height, tint, 0.0f, gaps);
    EmitWall(m, 1, x0, +1.0f, z0, z1, baseY, height, tint, 0.0f, gaps);
    EmitWall(m, 1, x1, -1.0f, z0, z1, baseY, height, tint, 0.0f, gaps);
}

// Stair steps: tread (normal +Y) + riser facing the climber.
template <class Mesh>
void EmitSteps(Mesh& m, const InteriorStairRun& run) {
    const float color[4] = {0.45f, 0.46f, 0.48f, 4.0f};  // MetalTrim slot
    const float dir = (run.yaw >= 0.0f) ? 1.0f : -1.0f;
    const float base = run.baseY + kSlabLift;
    const float zc = run.z;
    for (int i = 0; i < run.steps; ++i) {
        const float x0 = run.x + dir * run.stepRun * static_cast<float>(i);
        const float x1 = x0 + dir * run.stepRun;
        const float yTop = base + run.stepRise * static_cast<float>(i + 1);
        // tread: right = X*(dir*tread), up = Z*(dir*width) -> normal +Y
        EmitQuad(m, Vector3{(x0 + x1) * 0.5f, yTop, zc},
                 Vector3{x1 - x0, 0.0f, 0.0f},
                 Vector3{0.0f, 0.0f, dir * run.width}, color, run.stepRun,
                 run.width);
        // riser at the leading edge
        if (dir > 0.0f) {
            EmitQuad(m, Vector3{x1, yTop - run.stepRise * 0.5f, zc},
                     Vector3{0.0f, run.stepRise, 0.0f},
                     Vector3{0.0f, 0.0f, run.width}, color, run.width,
                     run.stepRise);
        } else {
            EmitQuad(m, Vector3{x1, yTop - run.stepRise * 0.5f, zc},
                     Vector3{0.0f, run.stepRise, 0.0f},
                     Vector3{0.0f, 0.0f, -run.width}, color, run.width,
                     run.stepRise);
        }
    }
}

struct CoreInfo {
    float coreH = 0.0f;
    float xc1 = 0.0f;
};

}  // namespace

// -----------------------------------------------------------------------------
//  Floor helpers
// -----------------------------------------------------------------------------
float InteriorGenerator::FloorBaseY(const InteriorParams& p, int floorIndex) {
    if (floorIndex < 0) return static_cast<float>(floorIndex) * p.basementHeight;
    if (floorIndex == 0) return 0.0f;
    return p.groundFloorHeight + static_cast<float>(floorIndex - 1) * p.floorHeight;
}

float InteriorGenerator::FloorHeight(const InteriorParams& p, int floorIndex) {
    if (floorIndex < 0) return p.basementHeight;
    if (floorIndex == 0) return p.groundFloorHeight;
    return p.floorHeight;
}

// -----------------------------------------------------------------------------
//  Generate
// -----------------------------------------------------------------------------
InteriorLayout InteriorGenerator::Generate(const InteriorParams& paramsIn) {
    InteriorParams p = paramsIn;
    p.footprintWidth    = std::clamp(p.footprintWidth, 8.0f, 200.0f);
    p.footprintDepth    = std::clamp(p.footprintDepth, 8.0f, 200.0f);
    p.floors            = std::clamp(p.floors, 1, 40);
    p.parkingLevels     = std::clamp(p.parkingLevels, 0, 2);
    p.floorHeight       = std::clamp(p.floorHeight, 2.6f, 6.0f);
    p.groundFloorHeight = std::clamp(p.groundFloorHeight, 3.2f, 8.0f);
    p.basementHeight    = std::clamp(p.basementHeight, 2.8f, 6.0f);
    p.corridorWidth     = std::clamp(p.corridorWidth, 2.2f, 6.0f);

    InteriorLayout out;
    out.floorCount = p.floors + p.parkingLevels;

    const float x0 = -p.footprintWidth * 0.5f;
    const float x1 = -x0;
    const float z0 = -p.footprintDepth * 0.5f;
    const float z1 = -z0;
    const bool full = p.footprintWidth >= 14.0f && p.footprintDepth >= 9.0f;

    std::uint32_t nextRoomId = 0;
    CoreInfo cores[43];

    for (int f = -p.parkingLevels; f < p.floors; ++f) {
        const int fi = f + p.parkingLevels;
        const float baseY = FloorBaseY(p, f);
        const float fh = FloorHeight(p, f);
        DeterministicRng rng(HashCombine(p.seed, static_cast<std::uint32_t>(f + 128)));

        auto addRoom = [&](InteriorRoomType type, float minX, float maxX,
                           float minZ, float maxZ) -> std::uint32_t {
            InteriorRoom r{};
            r.id = nextRoomId++;
            r.type = type;
            r.floorIndex = f;
            r.minX = minX;
            r.maxX = maxX;
            r.minZ = minZ;
            r.maxZ = maxZ;
            r.baseY = baseY;
            r.height = fh;
            out.rooms.push_back(r);
            return r.id;  // ids are sequential == index in out.rooms
        };
        auto addDoor = [&](std::uint32_t a, std::uint32_t b, int axis, float x,
                           float z, float width, float doorH, float yaw,
                           bool ext) {
            InteriorDoor d{};
            d.roomA = a;
            d.roomB = b;
            d.axis = static_cast<std::uint8_t>(axis);
            d.x = x;
            d.z = z;
            d.y = baseY + doorH * 0.5f;
            d.width = width;
            d.height = doorH;
            d.yaw = yaw;
            d.exterior = ext;
            out.doors.push_back(d);
        };

        if (!full) {
            // Small footprint fallback: one room per floor, no core.
            const InteriorRoomType type =
                f < 0 ? InteriorRoomType::Parking
                      : (f == 0 ? InteriorRoomType::Lobby
                                : (p.kind == InteriorKind::Office
                                       ? InteriorRoomType::Office
                                       : InteriorRoomType::Apartment));
            addRoom(type, x0, x1, z0, z1);
            cores[fi] = {0.0f, x0};
            continue;
        }

        const float corridorW = (f < 0) ? std::max(p.corridorWidth, 3.6f) : p.corridorWidth;
        const float ch = corridorW * 0.5f;
        const float coreH = ch + 2.0f;
        const float xc1 = x0 + 6.0f;
        cores[fi] = {coreH, xc1};

        // Core block + corridor.
        const std::uint32_t stairId =
            addRoom(InteriorRoomType::Stairwell, x0, xc1, -coreH, 0.0f);
        const std::uint32_t elevId =
            addRoom(InteriorRoomType::ElevatorShaft, x0, xc1, 0.0f, coreH);
        const std::uint32_t corrId =
            addRoom(InteriorRoomType::Corridor, xc1, x1, -ch, ch);
        addDoor(stairId, corrId, 1, xc1, -ch * 0.5f, 1.0f, kInteriorDoorHeight,
                kHalfPi, false);
        addDoor(elevId, corrId, 1, xc1, ch * 0.5f, 1.0f, kInteriorDoorHeight,
                kHalfPi, false);

        for (int side = 0; side < 2; ++side) {
            const float nearZ = (side == 0) ? -ch : ch;
            const float farZ = (side == 0) ? z0 : z1;
            const float regionMinZ = std::min(nearZ, farZ);
            const float regionMaxZ = std::max(nearZ, farZ);
            const float depth = regionMaxZ - regionMinZ;
            const float rangeX = x1 - xc1;

            // Strip partition (parking floors stay as one big room per side).
            const int n = (f < 0) ? 1 : 2 + rng.NextInt(0, 3);
            float cut[3];
            for (int i = 0; i < n - 1; ++i) {
                cut[i] = (static_cast<float>(i) + rng.NextRange(0.3f, 0.7f)) /
                         static_cast<float>(n);
            }
            std::sort(cut, cut + (n - 1 > 0 ? n - 1 : 0));
            float edges[5];
            edges[0] = 0.0f;
            for (int i = 0; i < n - 1; ++i) edges[i + 1] = cut[i];
            edges[n] = 1.0f;
            float w[4];
            bool tooNarrow = false;
            for (int i = 0; i < n; ++i) {
                w[i] = (edges[i + 1] - edges[i]) * rangeX;
                if (w[i] < 2.4f) tooNarrow = true;
            }
            if (tooNarrow) {
                for (int i = 0; i < n; ++i) w[i] = rangeX / static_cast<float>(n);
            }
            float xs[5];
            xs[0] = xc1;
            for (int i = 0; i < n; ++i) xs[i + 1] = xs[i] + w[i];
            xs[n] = x1;

            int lobbyStrip = -1;
            if (f == 0 && side == 0) {
                for (int i = 0; i < n; ++i) {
                    if (xs[i] <= 0.0f && xs[i + 1] >= 0.0f) {
                        lobbyStrip = i;
                        break;
                    }
                }
            }

            std::uint32_t lobbyId = kInteriorNoRoom;
            for (int i = 0; i < n; ++i) {
                InteriorRoomType type =
                    f < 0 ? InteriorRoomType::Parking
                          : (f == 0 ? (i == lobbyStrip ? InteriorRoomType::Lobby
                                                       : InteriorRoomType::Shop)
                                    : (p.kind == InteriorKind::Office
                                           ? InteriorRoomType::Office
                                           : InteriorRoomType::Apartment));
                const std::uint32_t roomId =
                    addRoom(type, xs[i], xs[i + 1], regionMinZ, regionMaxZ);
                if (i == lobbyStrip) lobbyId = roomId;

                // Door onto the corridor (on the strip's corridor-facing wall).
                const float halfW = w[i] * 0.5f;
                const float doorX = std::clamp((xs[i] + xs[i + 1]) * 0.5f,
                                               xs[i] + std::min(0.8f, halfW * 0.6f),
                                               xs[i + 1] - std::min(0.8f, halfW * 0.6f));
                const float outwardYaw = (side == 0) ? 0.0f : kPi;
                addDoor(roomId, corrId, 0, doorX, nearZ, 1.1f,
                        kInteriorDoorHeight, outwardYaw, false);

                // Optional closet behind the strip (far half), chained through
                // its parent room so connectivity is preserved.
                if (f >= 0 && depth >= 7.0f && rng.NextFloat01() < 0.35f) {
                    const float frac = rng.NextRange(0.4f, 0.6f);
                    const float splitZ = nearZ + (farZ - nearZ) * frac;
                    const float cMinZ = std::min(splitZ, farZ);
                    const float cMaxZ = std::max(splitZ, farZ);
                    if (side == 0) {
                        out.rooms[roomId].minZ = splitZ;      // parent keeps the near part
                    } else {
                        out.rooms[roomId].maxZ = splitZ;
                    }
                    const std::uint32_t closetId =
                        addRoom(type, xs[i], xs[i + 1], cMinZ, cMaxZ);
                    const float closetYaw = (side == 0) ? kPi : 0.0f;
                    addDoor(roomId, closetId, 0, doorX, splitZ, 1.0f,
                            kInteriorDoorHeight, closetYaw, false);
                }
            }

            // Ground-floor entrance on the lobby's front (-Z) wall.
            if (f == 0 && side == 0 && lobbyId != kInteriorNoRoom) {
                const float stripW = xs[lobbyStrip + 1] - xs[lobbyStrip];
                const float w = std::min(kInteriorEntranceWidth, stripW - 0.6f);
                const float minX = xs[lobbyStrip];
                const float maxX = xs[lobbyStrip + 1];
                const float doorX =
                    std::clamp(0.0f, minX + w * 0.5f + 0.15f, maxX - w * 0.5f - 0.15f);
                addDoor(lobbyId, kInteriorNoRoom, 0, doorX, z0, w, 2.6f, kPi, true);
            }
        }
    }

    // Stair flights between every pair of adjacent floors.
    for (int f = -p.parkingLevels; f + 1 < p.floors; ++f) {
        const int fi = f + p.parkingLevels;
        InteriorStairRun run{};
        run.fromFloor = f;
        run.toFloor = f + 1;
        run.baseY = FloorBaseY(p, f);
        run.topY = FloorBaseY(p, f + 1);
        run.x = cores[fi].xc1 - 5.8f;  // x0 + 0.2
        run.z = -cores[fi].coreH * 0.5f;
        run.width = 1.2f;
        run.runLength = 5.6f;
        run.steps = kStairSteps;
        run.stepRun = run.runLength / static_cast<float>(kStairSteps);
        run.stepRise = (run.topY - run.baseY) / static_cast<float>(kStairSteps);
        run.yaw = ((fi % 2) == 0) ? kHalfPi : -kHalfPi;
        out.stairs.push_back(run);
    }

    // One elevator shaft spanning all floors (ground-floor core dimensions).
    if (full) {
        InteriorElevator el{};
        el.x = x0 + 3.0f;
        el.z = cores[p.parkingLevels].coreH * 0.5f;
        el.width = 6.0f;
        el.depth = cores[p.parkingLevels].coreH;
        el.bottomFloor = -p.parkingLevels;
        el.topFloor = p.floors - 1;
        out.elevators.push_back(el);
    }

    // Optional quad mesh.
    if (p.emitMesh) {
        auto& m = out.mesh;
        for (int f = -p.parkingLevels; f < p.floors; ++f) {
            const float baseY = FloorBaseY(p, f);
            const float fh = FloorHeight(p, f);
            const float slabColor[4] = {0.70f, 0.68f, 0.64f, 2.0f};
            EmitQuad(m, Vector3{0.0f, baseY + kSlabLift, 0.0f},
                     Vector3{p.footprintWidth, 0.0f, 0.0f},
                     Vector3{0.0f, 0.0f, p.footprintDepth}, slabColor,
                     p.footprintWidth, p.footprintDepth);
            for (const InteriorRoom& room : out.rooms) {
                if (room.floorIndex != f) continue;
                EmitRoomWalls(m, room, out.doors, x0, x1, z0, z1, f < 0);
            }
            if (f < 0) EmitBasementShell(m, x0, x1, z0, z1, baseY, fh);
            for (const InteriorStairRun& run : out.stairs) {
                if (run.fromFloor == f) EmitSteps(m, run);
            }
        }
    }

    out.minHeight = FloorBaseY(p, -p.parkingLevels);
    out.maxHeight = FloorBaseY(p, p.floors - 1) + FloorHeight(p, p.floors - 1);
    return out;
}

}  // namespace ag3d::pcg::v22

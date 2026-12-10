// =============================================================================
//  BuildingGenerator.cpp
//  AGGE — Advanced Generative Game Engine
//
//  Implementation of the procedural building / skyscraper generator declared in
//  BuildingGenerator.h. Pure C++20: no renderer, platform or third-party headers.
//
//  Geometry is emitted into BUILDING-LOCAL space with Y up, in the left-handed
//  D3D12 convention. Front faces are clockwise so the output is directly usable
//  by the default rasteriser state (FrontCounterClockwise = FALSE).
// =============================================================================

#include "PCG/BuildingGenerator.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <limits>

namespace ag3d {
namespace {

// -----------------------------------------------------------------------------
//  Small vector helpers (raw float[3])
// -----------------------------------------------------------------------------
inline void Set3(float* d, float x, float y, float z) {
    d[0] = x;
    d[1] = y;
    d[2] = z;
}

inline void Copy3(const float* s, float* d) {
    d[0] = s[0];
    d[1] = s[1];
    d[2] = s[2];
}

inline void Cross3(const float* a, const float* b, float* out) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

inline float Dot3(const float* a, const float* b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

inline float Length3(const float* a) {
    return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
}

inline void Normalize3(float* a) {
    const float len = Length3(a);
    if (len > 1.0e-6f) {
        const float inv = 1.0f / len;
        a[0] *= inv;
        a[1] *= inv;
        a[2] *= inv;
    }
}

inline float DistanceSq3(const float* a, const float* b) {
    const float dx = a[0] - b[0];
    const float dy = a[1] - b[1];
    const float dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz;
}

inline float saturate(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

constexpr float kDowntownFloorHeight = 3.5f;
constexpr float kLoggiaRecessDepth = 1.8f;
constexpr float kLoggiaSlabThickness = 0.18f;
constexpr float kLoggiaColumnSize = 0.35f;
constexpr float kLoggiaColumnSpacing = 5.0f;
constexpr float kRailingUvMarker = 4096.0f;  // uv.x >= 4096 marks balustrade glass

bool IsDowntownStyle(DistrictStyle style) {
    return static_cast<uint8_t>(style) >=
               static_cast<uint8_t>(DistrictStyle::DowntownDiagonalSlopedGlass) &&
           static_cast<uint8_t>(style) <=
               static_cast<uint8_t>(DistrictStyle::DowntownLimestoneBlock);
}

// v22 facade archetypes (MiamiArtDeco .. Brutalist), appended after the
// downtown IDs so serialized style values stay stable.
bool IsV22Archetype(DistrictStyle style) {
    return static_cast<uint8_t>(style) >=
               static_cast<uint8_t>(DistrictStyle::MiamiArtDeco) &&
           static_cast<uint8_t>(style) <=
               static_cast<uint8_t>(DistrictStyle::Brutalist);
}

// The downtown archetypes and the v22 archetypes are pure static geometry:
// impacts never open holes, spawn debris or change their meshes.
bool IsNonDestructibleDowntownStyle(DistrictStyle style) {
    return IsDowntownStyle(style) || IsV22Archetype(style);
}

bool UsesDeepLoggias(DistrictStyle style) {
    // Every downtown glass archetype gets the deep 1.8 m loggia; the punched
    // limestone block keeps its masonry window reveals instead.
    return style == DistrictStyle::ModernBalconyHighRise ||
           (IsDowntownStyle(style) &&
            style != DistrictStyle::DowntownLimestoneBlock);
}

// Deterministic per-seed pseudo random helper.
class Rng {
public:
    // Zero seed maps to the same constant as ag3d::DeterministicRng
    // (AGMath.h) so PCG and gameplay produce identical streams for seed 0.
    explicit Rng(uint32_t seed) : state_(seed == 0 ? 0x6D2B79F5u : seed) {}

    uint32_t NextU32() {
        // xorshift32
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return state_;
    }

    float NextFloat() {
        return static_cast<float>(NextU32() & 0x00ffffffu) /
               static_cast<float>(0x01000000u);
    }

    int Range(int lo, int hi) {  // inclusive
        if (hi <= lo)
            return lo;
        return lo + static_cast<int>(NextU32() % static_cast<uint32_t>(hi - lo + 1));
    }

    bool Chance(float p) { return NextFloat() < p; }

private:
    uint32_t state_;
};

// -----------------------------------------------------------------------------
//  Structural health per material
// -----------------------------------------------------------------------------
float CellHealth(CellType type) {
    switch (type) {
        case CellType::GlassPanel:   return 25.0f;
        case CellType::ExteriorWall: return 200.0f;
        case CellType::FloorSlab:    return 320.0f;
        case CellType::Balcony:      return 80.0f;
        case CellType::Column:       return 500.0f;
        default:                     return 0.0f;
    }
}

MaterialSlot SlotForCell(CellType type) {
    switch (type) {
        case CellType::GlassPanel:   return MaterialSlot::ReflectiveGlass;
        case CellType::Balcony:      return MaterialSlot::MetalTrim;
        case CellType::Column:       return MaterialSlot::ConcreteWall;
        default:                     return MaterialSlot::ConcreteWall;
    }
}

void MakeCell(StructuralCell& cell, CellType type, const float center[3],
              uint8_t flags = 0) {
    cell.type = type;
    cell.original = type;
    cell.flags = flags;
    cell.health = CellHealth(type);
    cell.maxHealth = cell.health;
    Copy3(center, cell.center);
}

// Colour temperature of a real interior room behind the glass. These are
// material tints for the interior-mapping pass, NOT HDR neon radiance: the
// shader turns them into muted 2800 K / 4500 K rooms.
void LightColour(uint8_t state, float out[3]) {
    switch (state) {
        case 1: Set3(out, 0.92f, 0.72f, 0.50f); break;  // ~2800 K warm
        case 2: Set3(out, 0.68f, 0.80f, 0.94f); break;  // ~4500 K cool
        case 3: Set3(out, 0.86f, 0.86f, 0.82f); break;  // neutral office
        default: Set3(out, 0.0f, 0.0f, 0.0f); break;
    }
}

// The only coloured architectural accent in the whole generator: small purple
// recessed bulbs under canopies / soffits and street-level wall sconces.
void PurpleBulbColour(float out[3]) {
    Set3(out, 0.55f, 0.15f, 0.95f);
}

// Sun-bleached Miami pastel wall palette (high value, low chroma). One shared
// table keeps facade tints, plinths and the shader-side stucco classifier in
// agreement; the variant is taken from the deterministic seed stream.
void PastelWall(uint32_t variant, float out[3]) {
    static const float palette[8][3] = {
        {0.95f, 0.74f, 0.68f},  // coral
        {0.74f, 0.91f, 0.86f},  // seafoam
        {0.96f, 0.90f, 0.66f},  // butter
        {0.82f, 0.78f, 0.95f},  // lavender
        {0.70f, 0.88f, 0.94f},  // sky aqua
        {0.96f, 0.83f, 0.78f},  // peach
        {0.88f, 0.94f, 0.80f},  // pistachio
        {0.94f, 0.88f, 0.92f}   // blush lilac
    };
    Copy3(palette[variant & 7u], out);
}

}  // namespace

namespace detail {

// =============================================================================
//  MeshEmitter — writes clockwise, outward-facing triangles into a MeshData.
// =============================================================================
class MeshEmitter {
public:
    explicit MeshEmitter(MeshData& mesh) : mesh_(mesh) {}

    MeshData& Mesh() { return mesh_; }

    void Push(const float p[3], const float n[3], float u, float v,
              const float tint[3], MaterialSlot slot) {
        BuildingVertex vertex{};
        vertex.pos[0] = p[0];
        vertex.pos[1] = p[1];
        vertex.pos[2] = p[2];
        vertex.normal[0] = n[0];
        vertex.normal[1] = n[1];
        vertex.normal[2] = n[2];
        vertex.uv[0] = u;
        vertex.uv[1] = v;
        vertex.color[0] = tint[0];
        vertex.color[1] = tint[1];
        vertex.color[2] = tint[2];
        vertex.color[3] = static_cast<float>(static_cast<int>(slot));
        mesh_.vertices.push_back(vertex);
    }

    // Quad with corner order (o, o+up, o+up+right, o+right). The indices are
    // emitted as (0,2,1)/(0,3,2), which is the clockwise front-face winding
    // D3D expects for this left-handed layout (FrontCounterClockwise = FALSE).
    // right x up is the outward normal of the surface.
    void Quad(const float o[3], const float right[3], const float up[3],
              float uLen, float vLen, const float tint[3], MaterialSlot slot,
              float uOff = 0.0f, float vOff = 0.0f) {
        float n[3];
        Cross3(right, up, n);
        Normalize3(n);

        const float p0[3] = {o[0], o[1], o[2]};
        const float p1[3] = {o[0] + up[0], o[1] + up[1], o[2] + up[2]};
        const float p2[3] = {p1[0] + right[0], p1[1] + right[1], p1[2] + right[2]};
        const float p3[3] = {o[0] + right[0], o[1] + right[1], o[2] + right[2]};

        const uint32_t base = static_cast<uint32_t>(mesh_.vertices.size());
        Push(p0, n, uOff, vOff, tint, slot);
        Push(p1, n, uOff, vOff + vLen, tint, slot);
        Push(p2, n, uOff + uLen, vOff + vLen, tint, slot);
        Push(p3, n, uOff + uLen, vOff, tint, slot);
        mesh_.indices.push_back(base + 0);
        mesh_.indices.push_back(base + 2);
        mesh_.indices.push_back(base + 1);
        mesh_.indices.push_back(base + 0);
        mesh_.indices.push_back(base + 3);
        mesh_.indices.push_back(base + 2);
    }

    // Quad with explicit per-corner normals (for smooth circular towers).
    // Corner order matches Quad(o, o+up, o+up+right, o+right).
    // swapUV is for vertical faces whose geometry right vector points up:
    // it keeps U along the arc and V up the wall instead of rotating the UVs.
    void QuadN(const float o[3], const float right[3], const float up[3],
               const float n0[3], const float n1[3], const float n2[3],
               const float n3[3], float uLen, float vLen,
               const float tint[3], MaterialSlot slot, float uOff = 0.0f,
               float vOff = 0.0f, bool swapUV = false) {
        const float p0[3] = {o[0], o[1], o[2]};
        const float p1[3] = {o[0] + up[0], o[1] + up[1], o[2] + up[2]};
        const float p2[3] = {p1[0] + right[0], p1[1] + right[1],
                             p1[2] + right[2]};
        const float p3[3] = {o[0] + right[0], o[1] + right[1],
                             o[2] + right[2]};
        const uint32_t base = static_cast<uint32_t>(mesh_.vertices.size());
        if (swapUV) {
            Push(p0, n0, uOff, vOff, tint, slot);
            Push(p1, n1, uOff + uLen, vOff, tint, slot);
            Push(p2, n2, uOff + uLen, vOff + vLen, tint, slot);
            Push(p3, n3, uOff, vOff + vLen, tint, slot);
        } else {
            Push(p0, n0, uOff, vOff, tint, slot);
            Push(p1, n1, uOff, vOff + vLen, tint, slot);
            Push(p2, n2, uOff + uLen, vOff + vLen, tint, slot);
            Push(p3, n3, uOff + uLen, vOff, tint, slot);
        }
        mesh_.indices.push_back(base + 0);
        mesh_.indices.push_back(base + 2);
        mesh_.indices.push_back(base + 1);
        mesh_.indices.push_back(base + 0);
        mesh_.indices.push_back(base + 3);
        mesh_.indices.push_back(base + 2);
    }

    // Single triangle with explicit normals and caller-supplied winding
    // (a, b, c). Callers must pass the corners in the D3D clockwise
    // front-face order, like Quad/QuadN emit internally.
    void Tri(const float a[3], const float b[3], const float c[3],
             const float na[3], const float nb[3], const float nc[3],
             float ua, float va, float ub, float vb, float uc, float vc,
             const float tint[3], MaterialSlot slot) {
        const uint32_t base = static_cast<uint32_t>(mesh_.vertices.size());
        Push(a, na, ua, va, tint, slot);
        Push(b, nb, ub, vb, tint, slot);
        Push(c, nc, uc, vc, tint, slot);
        mesh_.indices.push_back(base + 0);
        mesh_.indices.push_back(base + 1);
        mesh_.indices.push_back(base + 2);
    }

    // Axis-aligned box with all six outward faces.
    void Box(float x0, float y0, float z0, float x1, float y1, float z1,
             const float tint[3], MaterialSlot slot) {
        if (x1 < x0) std::swap(x0, x1);
        if (y1 < y0) std::swap(y0, y1);
        if (z1 < z0) std::swap(z0, z1);
        const float w = x1 - x0;
        const float h = y1 - y0;
        const float d = z1 - z0;
        if (w <= 1.0e-4f || h <= 1.0e-4f || d <= 1.0e-4f)
            return;

        const float rxp[3] = {w, 0.0f, 0.0f};
        const float rxn[3] = {-w, 0.0f, 0.0f};
        const float rzp[3] = {0.0f, 0.0f, d};
        const float rzn[3] = {0.0f, 0.0f, -d};
        const float uy[3] = {0.0f, h, 0.0f};
        const float uzp[3] = {0.0f, 0.0f, d};
        const float uzn[3] = {0.0f, 0.0f, -d};

        const float pzp[3] = {x0, y0, z1};
        Quad(pzp, rxp, uy, w, h, tint, slot);
        const float pzn[3] = {x1, y0, z0};
        Quad(pzn, rxn, uy, w, h, tint, slot);
        const float pxp[3] = {x1, y0, z1};
        Quad(pxp, rzn, uy, d, h, tint, slot);
        const float pxn[3] = {x0, y0, z0};
        Quad(pxn, rzp, uy, d, h, tint, slot);
        const float pyp[3] = {x0, y1, z1};
        Quad(pyp, rxp, uzn, w, d, tint, slot);
        const float pyn[3] = {x0, y0, z0};
        Quad(pyn, rxp, uzp, w, d, tint, slot);
    }

private:
    MeshData& mesh_;
};

// =============================================================================
//  Tiny 5x7 pixel font used to bake emissive shop signs / billboards.
// =============================================================================
const uint8_t kFont5x7[36][7] = {
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},  // A
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},  // B
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},  // C
    {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E},  // D
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},  // E
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},  // F
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F},  // G
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},  // H
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},  // I
    {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C},  // J
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},  // K
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},  // L
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},  // M
    {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11},  // N
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},  // O
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},  // P
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D},  // Q
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},  // R
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E},  // S
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},  // T
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},  // U
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},  // V
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A},  // W
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},  // X
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04},  // Y
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},  // Z
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},  // 0
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},  // 1
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},  // 2
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},  // 3
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},  // 4
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},  // 5
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},  // 6
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},  // 7
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},  // 8
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},  // 9
};

int GlyphIndex(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a';
    if (c >= '0' && c <= '9') return 26 + (c - '0');
    return -1;
}

// Emits vertical text on a sign plane. right x up must equal normal.
void EmitText(MeshEmitter& em, const std::string& text, const float center[3],
              const float right[3], const float up[3], float capHeight,
              const float colour[3],
              MaterialSlot slot = MaterialSlot::MetalTrim) {
    float normal[3];
    Cross3(right, up, normal);
    Normalize3(normal);

    const float pixelH = capHeight / 7.0f;
    const float pixelW = pixelH;
    const float charW = pixelW * 5.0f;
    const float advance = charW * 1.45f;
    const float total = advance * static_cast<float>(text.size());

    for (std::size_t i = 0; i < text.size(); ++i) {
        const int glyph = GlyphIndex(text[i]);
        if (glyph < 0)
            continue;
        for (int row = 0; row < 7; ++row) {
            const uint8_t bits = kFont5x7[glyph][row];
            for (int col = 0; col < 5; ++col) {
                if ((bits & (1u << (4 - col))) == 0)
                    continue;
                const float baseU = static_cast<float>(i) * advance -
                                    total * 0.5f + static_cast<float>(col) * pixelW;
                const float baseV = capHeight * 0.5f -
                                    static_cast<float>(row + 1) * pixelH;
                float o[3];
                for (int k = 0; k < 3; ++k) {
                    o[k] = center[k] + right[k] * baseU + up[k] * baseV +
                           normal[k] * 0.012f;
                }
                const float r[3] = {right[0] * pixelW, right[1] * pixelW,
                                    right[2] * pixelW};
                const float u[3] = {up[0] * pixelH, up[1] * pixelH,
                                    up[2] * pixelH};
                em.Quad(o, r, u, pixelW, pixelH, colour, slot);
            }
        }
    }
}

}  // namespace detail

namespace detail {

// -----------------------------------------------------------------------------
//  Side basis: side 0 = -Z (front), 1 = +X, 2 = +Z, 3 = -X.
//  * dir  : direction that runs along the facade
//  * nrm  : outward normal
//  * origin: start corner at the bottom of the facade
//  * right x up == nrm, which is what makes the emitted quads front-facing.
// -----------------------------------------------------------------------------
void SideBasis(const Tier& t, int side, float origin[3], float dir[3],
               float nrm[3], float& length) {
    switch (side) {
        case 0:
            Set3(origin, t.x1, t.baseY, t.z0);
            Set3(dir, -1.0f, 0.0f, 0.0f);
            Set3(nrm, 0.0f, 0.0f, -1.0f);
            length = t.x1 - t.x0;
            break;
        case 1:
            Set3(origin, t.x1, t.baseY, t.z1);
            Set3(dir, 0.0f, 0.0f, -1.0f);
            Set3(nrm, 1.0f, 0.0f, 0.0f);
            length = t.z1 - t.z0;
            break;
        case 2:
            Set3(origin, t.x0, t.baseY, t.z1);
            Set3(dir, 1.0f, 0.0f, 0.0f);
            Set3(nrm, 0.0f, 0.0f, 1.0f);
            length = t.x1 - t.x0;
            break;
        default:
            Set3(origin, t.x0, t.baseY, t.z0);
            Set3(dir, 0.0f, 0.0f, 1.0f);
            Set3(nrm, -1.0f, 0.0f, 0.0f);
            length = t.z1 - t.z0;
            break;
    }
}

void SidePoint(const Tier& t, int side, float along, float y, float outward,
               float out[3]) {
    float origin[3], dir[3], nrm[3], length;
    SideBasis(t, side, origin, dir, nrm, length);
    out[0] = origin[0] + dir[0] * along + nrm[0] * outward;
    out[1] = y;
    out[2] = origin[2] + dir[2] * along + nrm[2] * outward;
}

// Sampled point on a curved tier outline (superellipse in the XZ plane).
// p=2 gives a circle/ellipse, larger p gives a rounded rectangle with smooth
// normals, so cylinders, ovals and soft-cornered slabs share one emitter.
struct CurvePt {
    float x = 0.0f, z = 0.0f;
    float nx = 0.0f, nz = 0.0f;
};

CurvePt SampleCurve(const Tier& t, float angle) {
    const float cx = (t.x0 + t.x1) * 0.5f;
    const float cz = (t.z0 + t.z1) * 0.5f;
    float rx = (t.x1 - t.x0) * 0.5f;
    float rz = (t.z1 - t.z0) * 0.5f;
    float power = std::max(2.0f, t.shapePower);
    if (t.shape == TierShape::Cylinder) {
        const float r = std::min(rx, rz);
        rx = r;
        rz = r;
        power = 2.0f;
    } else if (t.shape == TierShape::Oval) {
        power = 2.0f;
    }

    const float c = std::cos(angle);
    const float s = std::sin(angle);
    const float ax = std::pow(std::fabs(c), 2.0f / power);
    const float az = std::pow(std::fabs(s), 2.0f / power);

    CurvePt pt;
    pt.x = cx + rx * (c < 0.0f ? -ax : ax);
    pt.z = cz + rz * (s < 0.0f ? -az : az);

    // True radial vertex normals for circular towers: normalize(float3(x,0,z))
    // eliminates every trace of vertical faceting / ribbing.
    if (t.shape == TierShape::Cylinder) {
        const float dx = pt.x - cx;
        const float dz = pt.z - cz;
        const float dl = std::sqrt(dx * dx + dz * dz);
        if (dl > 1.0e-5f) {
            pt.nx = dx / dl;
            pt.nz = dz / dl;
            return pt;
        }
    }

    // Gradient of |x/rx|^p + |z/rz|^p = 1 gives the smooth outward normal.
    const float gx = (ax > 1.0e-5f)
                         ? (power / rx) * std::pow(ax, power - 1.0f) *
                               (c < 0.0f ? -1.0f : 1.0f)
                         : 0.0f;
    const float gz = (az > 1.0e-5f)
                         ? (power / rz) * std::pow(az, power - 1.0f) *
                               (s < 0.0f ? -1.0f : 1.0f)
                         : 0.0f;
    const float len = std::sqrt(gx * gx + gz * gz);
    if (len > 1.0e-5f) {
        pt.nx = gx / len;
        pt.nz = gz / len;
    } else {
        pt.nx = 0.0f;
        pt.nz = 1.0f;
    }
    return pt;
}

// =============================================================================
//  Factory — builds the tier/facade description and emits the three LOD meshes.
// =============================================================================
class Factory {
public:
    static void Build(Building& b, const BuildingParams& p);
    static void Emit(Building& b, LODLevel lod);

private:
    static void BuildFacade(Building& b, Tier& t, uint32_t seed);
    static void BuildCurvedFacade(Building& b, Tier& t, uint32_t seed);
    static void AddRoofProps(Building& b, Tier& t, Rng& rng);
    static void AddSigns(Building& b, Rng& rng);

    static void EmitTier(Building& b, const Tier& t, MeshEmitter& em,
                         LODLevel lod);
    static void EmitCurvedTier(Building& b, const Tier& t, MeshEmitter& em,
                               LODLevel lod);
    static void EmitFacadeDetailed(Building& b, const Tier& t, MeshEmitter& em,
                                   LODLevel lod);
    static void EmitFacadeCoarse(Building& b, const Tier& t, MeshEmitter& em,
                                 LODLevel lod);
    static void EmitRoof(Building& b, const Tier& t, MeshEmitter& em,
                         LODLevel lod);
    static void EmitCurvedRoof(Building& b, const Tier& t, MeshEmitter& em,
                               LODLevel lod);
    static void EmitDowntownArchitecture(Building& b, MeshEmitter& em,
                                         LODLevel lod);
    static void EmitInterior(Building& b, const Tier& t, MeshEmitter& em);
    static void EmitProps(Building& b, MeshEmitter& em, LODLevel lod);
    static void EmitPurpleBulbs(Building& b, MeshEmitter& em);
    static void EmitBillboards(Building& b, MeshEmitter& em, LODLevel lod);
    static void EmitSignGeometry(Building& b, MeshEmitter& em);
};

// -----------------------------------------------------------------------------
//  Build: deterministic tier + facade description.
// -----------------------------------------------------------------------------
void Factory::Build(Building& b, const BuildingParams& p) {
    b.params_ = p;
    b.tiers_.clear();
    b.roofProps_.clear();
    b.signs_.clear();
    b.damageCounter_ = 0;
    b.structuralTotal_ = 0;

    Rng rng(p.seed);
    const DistrictStyle style = p.style;

    // Sun-bleached Miami / modernist palette. Every building picks one wall
    // family and one glass family so the skyline never repeats itself.
    const float whiteArch[3]    = {0.90f, 0.91f, 0.93f};
    const float whiteWarm[3]    = {0.88f, 0.86f, 0.82f};
    const float cream[3]        = {0.87f, 0.84f, 0.77f};
    const float limestone[3]    = {0.80f, 0.76f, 0.68f};
    const float sand[3]         = {0.82f, 0.77f, 0.68f};
    const float silverWall[3]   = {0.64f, 0.67f, 0.70f};
    const float slate[3]        = {0.40f, 0.43f, 0.46f};
    const float aquaGlass[3]    = {0.18f, 0.36f, 0.38f};
    const float silverGlass[3]  = {0.23f, 0.29f, 0.33f};
    const float blueGlass[3]    = {0.13f, 0.25f, 0.40f};
    const float tealGlass[3]    = {0.12f, 0.31f, 0.34f};
    const float emeraldGlass[3] = {0.10f, 0.34f, 0.30f};
    const float warmGlass[3]    = {0.20f, 0.24f, 0.22f};
    const float bronzeGlass[3]  = {0.34f, 0.23f, 0.16f};
    const float* downtownGlass =
        (rng.NextU32() % 3u == 0u) ? emeraldGlass
        : (rng.NextU32() % 2u == 0u) ? tealGlass : bronzeGlass;

    float width = p.footprintWidth > 1.0f
                      ? p.footprintWidth
                      : (IsDowntownStyle(style) ? 34.0f
                         : IsV22Archetype(style)
                               ? (style == DistrictStyle::BrickWalkUp ? 18.0f
                                  : style == DistrictStyle::Brutalist ? 30.0f
                                                                     : 26.0f)
                         : style == DistrictStyle::ModernBalconyHighRise ? 30.0f
                         : style == DistrictStyle::SteppedCivicCenter ? 44.0f
                         : style == DistrictStyle::WaterfrontWarehouse ? 38.0f
                                                                        : 20.0f);
    float depth = p.footprintDepth > 1.0f
                      ? p.footprintDepth
                      : (IsDowntownStyle(style) ? 30.0f
                         : IsV22Archetype(style)
                               ? (style == DistrictStyle::BrickWalkUp ? 16.0f
                                  : style == DistrictStyle::Brutalist ? 26.0f
                                                                     : 22.0f)
                         : style == DistrictStyle::ModernBalconyHighRise ? 24.0f
                         : style == DistrictStyle::SteppedCivicCenter ? 36.0f
                         : style == DistrictStyle::WaterfrontWarehouse ? 22.0f
                                                                        : 18.0f);
    int floors = p.floors > 0
                     ? p.floors
                     : (IsDowntownStyle(style)
                            ? (style == DistrictStyle::DowntownLimestoneBlock
                                   ? 18 + rng.Range(0, 12)
                                   : 32 + rng.Range(0, 20))
                            : IsV22Archetype(style)
                                  ? (style == DistrictStyle::BrickWalkUp
                                         ? 4 + rng.Range(0, 3)
                                         : style == DistrictStyle::ArtNouveau
                                               ? 5 + rng.Range(0, 4)
                                               : style == DistrictStyle::Brutalist
                                                     ? 6 + rng.Range(0, 8)
                                                     : style ==
                                                               DistrictStyle::
                                                                   MiamiArtDeco
                                                           ? 10 + rng.Range(0, 14)
                                                           : 20 + rng.Range(0, 20))
                            : style == DistrictStyle::ModernBalconyHighRise
                                  ? 10 + rng.Range(0, 31)
                                  : style == DistrictStyle::SteppedCivicCenter
                                        ? 5 + rng.Range(0, 14)
                                        : style == DistrictStyle::WaterfrontWarehouse
                                              ? 2 + rng.Range(0, 3)
                                              : 3 + rng.Range(0, 6));
    floors = std::clamp(floors, 2, 60);

    auto baseTier = [](float x0, float x1, float z0, float z1, float baseY,
                       int tierFloors, float floorHeight, bool ground) {
        Tier t;
        t.x0 = x0;
        t.x1 = x1;
        t.z0 = z0;
        t.z1 = z1;
        t.baseY = baseY;
        t.floors = tierFloors;
        t.floorHeight = floorHeight;
        t.isGround = ground;
        return t;
    };

    auto makeTier = [&](float x0, float x1, float z0, float z1, float y,
                        int tierFloors, float floorHeight, bool ground,
                        TierShape shape) {
        Tier t = baseTier(x0, x1, z0, z1, y, tierFloors, floorHeight, ground);
        t.shape = shape;
        if (shape == TierShape::Cylinder || shape == TierShape::Oval) {
            t.shapePower = 2.0f;
        } else if (shape == TierShape::RoundedRect) {
            t.shapePower = 3.8f + rng.NextFloat() * 2.4f;
        } else {
            t.shapePower = 4.0f;
        }
        t.radialSegments = shape == TierShape::Rectangular
                               ? 0
                               : (shape == TierShape::Cylinder
                                      ? 48
                                      : 36 + static_cast<int>(rng.Range(0, 13)));
        t.curvePhase = rng.NextFloat() * 6.2831853f;
        return t;
    };

    switch (style) {
        case DistrictStyle::ModernBalconyHighRise: {
            const float* wallPal = &whiteArch[0];
            const float* glassPal = &aquaGlass[0];
            const int palette = rng.Range(0, 7);
            // Miami skyline: mostly sun-bleached white / cream towers with
            // blue/aqua glass, occasional teal and a rare emerald signature
            // glass tower like the reference skyline.
            if (palette == 3) { wallPal = &whiteWarm[0]; glassPal = &silverGlass[0]; }
            else if (palette == 4) { wallPal = &cream[0]; glassPal = &aquaGlass[0]; }
            else if (palette == 5) { wallPal = &limestone[0]; glassPal = &tealGlass[0]; }
            else if (palette == 6) { wallPal = &silverWall[0]; glassPal = &blueGlass[0]; }
            else if (palette == 7) { wallPal = &silverWall[0]; glassPal = &emeraldGlass[0]; }

            // Varied silhouettes: rectangular glass slabs dominate, with
            // cylinders, ovals and soft-cornered towers mixed in.
            TierShape shape = TierShape::Rectangular;
            const float pick = rng.NextFloat();
            if (floors >= 8) {
                if (pick < 0.22f) shape = TierShape::Cylinder;
                else if (pick < 0.34f) shape = TierShape::Oval;
                else if (pick < 0.58f) shape = TierShape::RoundedRect;
                else shape = TierShape::Rectangular;
            } else {
                shape = rng.Chance(0.45f) ? TierShape::RoundedRect
                                          : TierShape::Rectangular;
            }

            // Two to three storey street podium: colonnade, recessed
            // storefronts, lobby depth and a strong terrace ledge. The tower
            // starts on top of it instead of directly above a single shop
            // floor, which gives the skyline its GTA-style base.
            const int podiumFloors =
                std::clamp(2 + (rng.Chance(0.55f) ? 1 : 0), 2,
                           std::max(2, floors - 1));
            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f,
                                   podiumFloors, kDowntownFloorHeight, true,
                                   rng.Chance(0.35f) ? TierShape::RoundedRect
                                                     : TierShape::Rectangular);
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.balconyDepth = 1.35f;
            ground.groundSill = 0.30f;
            ground.groundHead = 3.55f;
            ground.cornice = true;
            Copy3(wallPal, ground.wallTint);
            Copy3(glassPal, ground.glassTint);
            Set3(ground.trimTint, 0.20f, 0.22f, 0.24f);
            b.tiers_.push_back(ground);

            const float podiumTop = ground.baseY + ground.TotalHeight();
            const int crownFloors =
                floors >= 10 ? std::max(1, floors / 8) : 0;
            const int towerFloors =
                std::max(1, floors - podiumFloors - crownFloors);

            const float inset =
                (shape == TierShape::Cylinder || shape == TierShape::Oval)
                    ? 2.2f
                    : 1.1f;
            Tier tower = makeTier(-width * 0.5f + inset,
                                  width * 0.5f - inset,
                                  -depth * 0.5f + inset,
                                  depth * 0.5f - inset, podiumTop, towerFloors,
                                  kDowntownFloorHeight, false, shape);
            // Continuous glass core exactly 1.8 m behind the loggia lip.
            tower.surface = SurfaceStyle::GlassCurtain;
            tower.roof = RoofType::Flat;
            tower.balconyDepth = kLoggiaRecessDepth;
            tower.cornice = true;
            tower.wrapBalcony = shape != TierShape::Rectangular;
            tower.wrapBalconyDepth = kLoggiaRecessDepth;
            Copy3(wallPal, tower.wallTint);
            Copy3(glassPal, tower.glassTint);
            // Dark anodised aluminium mullions / fins, not bright silver.
            Set3(tower.trimTint, 0.20f, 0.22f, 0.24f);
            b.tiers_.push_back(tower);

            float y = podiumTop + static_cast<float>(towerFloors) *
                                      kDowntownFloorHeight;
            if (crownFloors > 0) {
                const float crownScale = 0.58f + rng.NextFloat() * 0.20f;
                Tier crown = makeTier(
                    -width * 0.5f * crownScale, width * 0.5f * crownScale,
                    -depth * 0.5f * crownScale, depth * 0.5f * crownScale, y,
                    crownFloors, kDowntownFloorHeight, false,
                    rng.Chance(0.55f) ? TierShape::RoundedRect
                                     : TierShape::Rectangular);
                crown.surface = SurfaceStyle::GlassCurtain;
                crown.roof = RoofType::Flat;
                crown.cornice = true;
                crown.balconyDepth = kLoggiaRecessDepth;
                crown.wrapBalcony = crown.IsCurved();
                crown.wrapBalconyDepth = kLoggiaRecessDepth;
                Copy3(whiteArch, crown.wallTint);
                Copy3(glassPal, crown.glassTint);
                Set3(crown.trimTint, 0.24f, 0.25f, 0.27f);
                b.tiers_.push_back(crown);
            }
            b.theme_ = ShopTheme::Bank;
            break;
        }
        case DistrictStyle::SteppedCivicCenter: {
            const int palette = rng.Range(0, 3);
            const float* wallPal =
                palette == 0 ? &whiteArch[0]
                             : (palette == 1 ? &limestone[0] : &sand[0]);
            const float* glassPal =
                palette == 0 ? &aquaGlass[0]
                             : (palette == 1 ? &silverGlass[0] : &tealGlass[0]);

            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f, 1, 4.2f,
                                   true,
                                   rng.Chance(0.45f) ? TierShape::RoundedRect
                                                     : TierShape::Rectangular);
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.40f;
            ground.groundHead = 3.45f;
            Copy3(wallPal, ground.wallTint);
            Copy3(glassPal, ground.glassTint);
            Set3(ground.trimTint, 0.42f, 0.40f, 0.35f);
            b.tiers_.push_back(ground);

            const int upper = std::max(1, floors - 1);
            const int tiers = upper >= 8 ? 3 : 2;
            int remaining = upper;
            float y = kGroundFloorHeight;
            float scale = 0.86f;
            for (int i = 0; i < tiers; ++i) {
                const int remainingTiers = tiers - i;
                const int tf = std::max(
                    1, remaining / remainingTiers);
                remaining -= tf;
                const float hw = width * 0.5f * scale;
                const float hd = depth * 0.5f * scale;
                TierShape shape = TierShape::RoundedRect;
                if (i == tiers - 1 && rng.Chance(0.5f))
                    shape = TierShape::Cylinder;
                else if (i == 0 && rng.Chance(0.25f))
                    shape = TierShape::Oval;
                Tier t = makeTier(-hw, hw, -hd, hd, y, tf, 4.0f, false,
                                  shape);
                t.surface = rng.Chance(0.4f) ? SurfaceStyle::GlassCurtain
                                             : SurfaceStyle::Concrete;
                t.roof = RoofType::Flat;
                t.cornice = true;
                t.lean = 0.004f;
                t.wrapBalcony = shape != TierShape::Rectangular &&
                                rng.Chance(0.62f);
                t.wrapBalconyDepth = 1.0f + rng.NextFloat() * 0.4f;
                Copy3(wallPal, t.wallTint);
                Copy3(glassPal, t.glassTint);
                Set3(t.trimTint, 0.44f, 0.41f, 0.35f);
                b.tiers_.push_back(t);
                y += static_cast<float>(tf) * 4.0f;
                scale *= 0.82f;
            }
            b.theme_ = ShopTheme::Bank;
            break;
        }
        case DistrictStyle::MidtownShopBlock: {
            // Four wall families: red brick, warm stucco, cream masonry and a
            // Miami pastel render. The pastel case is what gives the low-rise
            // shopping streets their Vice-City colour; the shader classifies
            // it from the tint so no extra material slot is needed.
            const int palette = rng.Range(0, 4);
            float brick[3] = {0.42f, 0.24f, 0.18f};
            float stucco[3] = {0.80f, 0.75f, 0.65f};
            float pastel[3];
            PastelWall(rng.NextU32(), pastel);
            const float* wallPal =
                palette == 0 ? &brick[0]
                : (palette == 1 ? &stucco[0]
                : (palette == 2 ? &whiteWarm[0] : &pastel[0]));
            const float* glassPal =
                palette == 0 ? &warmGlass[0]
                : (palette == 1 ? &aquaGlass[0]
                : (palette == 2 ? &silverGlass[0] : &aquaGlass[0]));

            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f, 1, 3.8f,
                                   true,
                                   rng.Chance(0.3f) ? TierShape::RoundedRect
                                                    : TierShape::Rectangular);
            ground.surface = palette == 0 ? SurfaceStyle::Brick
                                          : SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.35f;
            ground.groundHead = 3.25f;
            Copy3(wallPal, ground.wallTint);
            Copy3(glassPal, ground.glassTint);
            Set3(ground.trimTint, 0.28f, 0.22f, 0.17f);
            b.tiers_.push_back(ground);

            const int upper = std::max(1, floors - 1);
            const int tiers = upper >= 3 ? 2 : 1;
            int remaining = upper;
            float y = kGroundFloorHeight;
            for (int i = 0; i < tiers; ++i) {
                const int tf = std::max(1, remaining / (tiers - i));
                remaining -= tf;
                const float inset = (i == 0) ? 0.35f : 1.0f;
                Tier t = makeTier(
                    -width * 0.5f + inset, width * 0.5f - inset,
                    -depth * 0.5f + inset, depth * 0.5f - inset, y, tf, 3.6f,
                    false, rng.Chance(0.22f) ? TierShape::RoundedRect
                                             : TierShape::Rectangular);
                t.surface = ground.surface;
                t.roof = RoofType::Flat;
                // Shallow iron-and-glass juliet balconies instead of deep
                // slabs, so the street wall keeps its masonry rhythm.
                t.balconyDepth = 0.72f;
                t.cornice = (i == tiers - 1);
                Copy3(wallPal, t.wallTint);
                Copy3(glassPal, t.glassTint);
                Set3(t.trimTint, 0.27f, 0.20f, 0.15f);
                b.tiers_.push_back(t);
                y += static_cast<float>(tf) * 3.6f;
            }
            b.theme_ = rng.Chance(0.5f) ? ShopTheme::BurgerJoint
                                         : ShopTheme::Mart;
            break;
        }
        case DistrictStyle::DowntownDiagonalSlopedGlass: {
            const int podiumFloors = std::min(2, floors - 1);
            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f,
                                   podiumFloors, kDowntownFloorHeight, true,
                                   TierShape::Rectangular);
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.30f;
            ground.groundHead = 3.65f;
            Copy3(silverWall, ground.wallTint);
            Copy3(blueGlass, ground.glassTint);
            Set3(ground.trimTint, 0.16f, 0.19f, 0.23f);
            b.tiers_.push_back(ground);

            Tier shaft = makeTier(-width * 0.5f + 1.0f, width * 0.5f - 1.0f,
                                  -depth * 0.5f + 1.0f, depth * 0.5f - 1.0f,
                                  ground.TotalHeight(), floors - podiumFloors,
                                  kDowntownFloorHeight, false,
                                  TierShape::RoundedRect);
            // Sixteen large superellipse facets read as folded steel and glass,
            // rather than a smoothly cylindrical residential tower.
            shaft.radialSegments = 16;
            shaft.shapePower = 7.5f;
            shaft.surface = SurfaceStyle::GlassCurtain;
            shaft.roof = RoofType::Flat;  // closed wedge is emitted above this cap
            shaft.roofRise = 8.0f + rng.NextFloat() * 5.0f;
            shaft.roofOverhang = 0.65f;
            Copy3(silverGlass, shaft.wallTint);
            Copy3(downtownGlass, shaft.glassTint);
            Set3(shaft.trimTint, 0.12f, 0.15f, 0.19f);
            b.tiers_.push_back(shaft);
            b.theme_ = ShopTheme::Bank;
            break;
        }
        case DistrictStyle::DowntownWhiteRibbedPodium: {
            const int podiumFloors = std::min({4, std::max(1, floors / 6),
                                               floors - 1});
            Tier podium = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f,
                                   podiumFloors, kDowntownFloorHeight, true,
                                   TierShape::RoundedRect);
            podium.radialSegments = 20;
            podium.shapePower = 10.0f;  // crisp chamfered podium corners
            podium.surface = SurfaceStyle::Concrete;
            podium.roof = RoofType::Flat;
            podium.cornice = true;
            podium.groundSill = 0.28f;
            podium.groundHead = 3.65f;
            Copy3(whiteArch, podium.wallTint);
            Copy3(blueGlass, podium.glassTint);
            Set3(podium.trimTint, 0.22f, 0.24f, 0.27f);
            b.tiers_.push_back(podium);

            Tier core = makeTier(-width * 0.5f + 1.25f, width * 0.5f - 1.25f,
                                 -depth * 0.5f + 1.25f, depth * 0.5f - 1.25f,
                                 podium.TotalHeight(), floors - podiumFloors,
                                 kDowntownFloorHeight, false,
                                 TierShape::Rectangular);
            core.surface = SurfaceStyle::GlassCurtain;
            core.roof = RoofType::Flat;
            Copy3(whiteArch, core.wallTint);
            Copy3(downtownGlass, core.glassTint);
            core.glassTint[0] *= 0.58f;
            core.glassTint[1] *= 0.66f;
            core.glassTint[2] *= 0.74f;
            Set3(core.trimTint, 0.15f, 0.17f, 0.20f);
            b.tiers_.push_back(core);
            b.theme_ = ShopTheme::Bank;
            break;
        }
        case DistrictStyle::DowntownCantileveredCrown: {
            const int podiumFloors = std::min(2, floors - 1);
            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f,
                                   podiumFloors, kDowntownFloorHeight, true,
                                   TierShape::Rectangular);
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.30f;
            ground.groundHead = 3.65f;
            Copy3(whiteWarm, ground.wallTint);
            Copy3(downtownGlass, ground.glassTint);
            Set3(ground.trimTint, 0.34f, 0.20f, 0.12f);
            b.tiers_.push_back(ground);

            Tier tower = makeTier(-width * 0.5f + 0.85f, width * 0.5f - 0.85f,
                                  -depth * 0.5f + 0.85f, depth * 0.5f - 0.85f,
                                  ground.TotalHeight(), floors - podiumFloors,
                                  kDowntownFloorHeight, false,
                                  TierShape::Rectangular);
            tower.surface = SurfaceStyle::GlassCurtain;
            tower.roof = RoofType::Flat;
            tower.roofRise = kDowntownFloorHeight;  // open column crown + cap
            tower.balconyDepth = kLoggiaRecessDepth;
            tower.cornice = false;
            Copy3(whiteArch, tower.wallTint);
            Copy3(downtownGlass, tower.glassTint);
            Set3(tower.trimTint, 0.40f, 0.23f, 0.13f);
            b.tiers_.push_back(tower);
            b.theme_ = ShopTheme::Bank;
            break;
        }
        case DistrictStyle::DowntownCurvedSail: {
            const int podiumFloors = std::min(2, floors - 1);
            const int crownSteps = floors >= 10 ? 2 : 0;
            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f,
                                   podiumFloors, kDowntownFloorHeight, true,
                                   TierShape::Rectangular);
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.30f;
            ground.groundHead = 3.65f;
            Copy3(whiteWarm, ground.wallTint);
            Copy3(tealGlass, ground.glassTint);
            Set3(ground.trimTint, 0.26f, 0.28f, 0.29f);
            b.tiers_.push_back(ground);

            const int shaftFloors = floors - podiumFloors - crownSteps;
            Tier sail = makeTier(-width * 0.5f + 1.10f, width * 0.5f - 1.10f,
                                 -depth * 0.5f + 1.10f, depth * 0.5f - 1.10f,
                                 ground.TotalHeight(), shaftFloors,
                                 kDowntownFloorHeight, false,
                                 TierShape::RoundedRect);
            sail.radialSegments = 40;
            sail.shapePower = 2.65f;
            sail.surface = SurfaceStyle::GlassCurtain;
            sail.roof = RoofType::Flat;
            Copy3(whiteWarm, sail.wallTint);
            Copy3(downtownGlass, sail.glassTint);
            Set3(sail.trimTint, 0.22f, 0.25f, 0.27f);
            b.tiers_.push_back(sail);

            float y = sail.baseY + sail.TotalHeight();
            float sx0 = sail.x0, sx1 = sail.x1, sz0 = sail.z0, sz1 = sail.z1;
            for (int step = 0; step < crownSteps; ++step) {
                const float scale = step == 0 ? 0.70f : 0.50f;
                const float hw = (sail.x1 - sail.x0) * 0.5f * scale;
                const float hd = (sail.z1 - sail.z0) * 0.5f * scale;
                sx0 = std::max(sx0, -hw);
                sx1 = std::min(sx1, hw);
                sz0 = std::max(sz0, -hd);
                sz1 = std::min(sz1, hd);
                Tier crown = makeTier(sx0, sx1, sz0, sz1, y, 1,
                                      kDowntownFloorHeight, false,
                                      TierShape::Rectangular);
                crown.surface = SurfaceStyle::Concrete;
                crown.roof = RoofType::Flat;
                crown.cornice = step == crownSteps - 1;
                Copy3(whiteWarm, crown.wallTint);
                Copy3(silverGlass, crown.glassTint);
                Set3(crown.trimTint, 0.30f, 0.32f, 0.34f);
                b.tiers_.push_back(crown);
                y += kDowntownFloorHeight;
            }
            b.theme_ = ShopTheme::Bank;
            break;
        }
        case DistrictStyle::DowntownLimestoneBlock: {
            float warmStone[3] = {limestone[0], limestone[1], limestone[2]};
            const float warmth = 0.90f + rng.NextFloat() * 0.18f;
            warmStone[0] *= warmth;
            warmStone[1] *= 0.94f + rng.NextFloat() * 0.10f;
            warmStone[2] *= 0.88f + rng.NextFloat() * 0.10f;
            const int podiumFloors = std::min(2, floors - 1);
            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f,
                                   podiumFloors, kDowntownFloorHeight, true,
                                   TierShape::Rectangular);
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.40f;
            ground.groundHead = 3.40f;
            Copy3(warmStone, ground.wallTint);
            Copy3(warmGlass, ground.glassTint);
            Set3(ground.trimTint, 0.34f, 0.25f, 0.18f);
            b.tiers_.push_back(ground);

            int remaining = floors - podiumFloors;
            const int upperFloors = remaining >= 8 ? remaining / 6 : 0;
            const int mainFloors = remaining - upperFloors;
            Tier main = makeTier(-width * 0.5f + 0.35f, width * 0.5f - 0.35f,
                                 -depth * 0.5f + 0.35f, depth * 0.5f - 0.35f,
                                 ground.TotalHeight(), mainFloors,
                                 kDowntownFloorHeight, false,
                                 TierShape::Rectangular);
            main.surface = SurfaceStyle::Concrete;
            main.roof = RoofType::Flat;
            main.cornice = upperFloors == 0;
            Copy3(warmStone, main.wallTint);
            Copy3(warmGlass, main.glassTint);
            Set3(main.trimTint, 0.30f, 0.22f, 0.16f);
            b.tiers_.push_back(main);

            if (upperFloors > 0) {
                Tier upper = makeTier(-width * 0.5f + 1.30f,
                                      width * 0.5f - 1.30f,
                                      -depth * 0.5f + 1.30f,
                                      depth * 0.5f - 1.30f,
                                      main.baseY + main.TotalHeight(), upperFloors,
                                      kDowntownFloorHeight, false,
                                      TierShape::Rectangular);
                upper.surface = SurfaceStyle::Concrete;
                upper.roof = RoofType::Flat;
                upper.cornice = true;
                Copy3(warmStone, upper.wallTint);
                Copy3(warmGlass, upper.glassTint);
                Set3(upper.trimTint, 0.30f, 0.22f, 0.16f);
                b.tiers_.push_back(upper);
            }
            b.theme_ = ShopTheme::Bank;
            break;
        }
        case DistrictStyle::WaterfrontWarehouse: {
            const float hallH = 6.0f;
            Tier hall = makeTier(-width * 0.5f, width * 0.5f,
                                 -depth * 0.5f, depth * 0.5f, 0.0f, floors,
                                 hallH, true, TierShape::Rectangular);
            hall.surface = SurfaceStyle::Corrugated;
            hall.roof = floors >= 3 && rng.Chance(0.35f) ? RoofType::Shed
                                                          : RoofType::Gable;
            hall.roofSide = 2;
            hall.roofRise = 3.2f + rng.NextFloat() * 1.4f;
            hall.roofOverhang = 0.75f + rng.NextFloat() * 0.3f;
            hall.groundSill = 0.45f;
            hall.groundHead = 3.9f;
            Copy3(slate, hall.wallTint);
            hall.wallTint[0] *= 0.85f + rng.NextFloat() * 0.3f;
            hall.wallTint[1] *= 0.85f + rng.NextFloat() * 0.3f;
            hall.wallTint[2] *= 0.85f + rng.NextFloat() * 0.3f;
            Copy3(silverGlass, hall.glassTint);
            Set3(hall.trimTint, 0.28f, 0.29f, 0.31f);
            b.tiers_.push_back(hall);
            b.theme_ = ShopTheme::Warehouse;
            break;
        }
        case DistrictStyle::MiamiArtDeco: {
            // Pastel stepped tower with vertical fins, deco crown. Eight
            // Miami hues instead of six, shared with the other pastel styles.
            const int podiumFloors = std::min(2, floors - 1);
            const int pastelHue = rng.Range(0, 7);
            float pastelWall[3];
            PastelWall(static_cast<uint32_t>(pastelHue), pastelWall);
            float decoGlass[3] = {0.15f, 0.18f, 0.22f};
            float goldTrim[3] = {0.75f, 0.60f, 0.25f};

            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f,
                                   podiumFloors, kDowntownFloorHeight, true,
                                   TierShape::Rectangular);
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.35f;
            ground.groundHead = 3.55f;
            ground.awnings = true;
            Set3(ground.awningTint, 0.85f, 0.35f, 0.30f);
            Copy3(pastelWall, ground.wallTint);
            Copy3(decoGlass, ground.glassTint);
            Copy3(goldTrim, ground.trimTint);
            b.tiers_.push_back(ground);

            const int remaining = floors - podiumFloors;
            const int stepCount = std::max(1, remaining / 5);
            int floorsLeft = remaining;
            float y = ground.TotalHeight();
            float scale = 0.92f;
            for (int step = 0; step < stepCount; ++step) {
                const int tf = std::max(1, floorsLeft / (stepCount - step));
                floorsLeft -= tf;
                const float hw = width * 0.5f * scale;
                const float hd = depth * 0.5f * scale;
                Tier t = makeTier(-hw, hw, -hd, hd, y, tf,
                                  kDowntownFloorHeight, false,
                                  TierShape::Rectangular);
                t.surface = SurfaceStyle::Concrete;
                t.roof = RoofType::Flat;
                t.cornice = (step == stepCount - 1);
                t.lean = 0.002f;
                t.balconyDepth = 0.70f;  // compact deco juliet rails
                Copy3(pastelWall, t.wallTint);
                Copy3(decoGlass, t.glassTint);
                Copy3(goldTrim, t.trimTint);
                b.tiers_.push_back(t);
                y += static_cast<float>(tf) * kDowntownFloorHeight;
                scale *= 0.88f;
            }
            b.theme_ = ShopTheme::Bank;
            break;
        }
        case DistrictStyle::ModernGlassTower: {
            // Flush glass slab with dark spandrel bands.
            const int podiumFloors = std::min(2, floors - 1);
            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f,
                                   podiumFloors, kDowntownFloorHeight, true,
                                   TierShape::Rectangular);
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.25f;
            ground.groundHead = 3.65f;
            Copy3(silverWall, ground.wallTint);
            Copy3(blueGlass, ground.glassTint);
            Set3(ground.trimTint, 0.12f, 0.14f, 0.18f);
            b.tiers_.push_back(ground);

            Tier shaft = makeTier(-width * 0.5f + 0.5f, width * 0.5f - 0.5f,
                                  -depth * 0.5f + 0.5f, depth * 0.5f - 0.5f,
                                  ground.TotalHeight(), floors - podiumFloors,
                                  kDowntownFloorHeight, false,
                                  TierShape::Rectangular);
            shaft.surface = SurfaceStyle::GlassCurtain;
            shaft.roof = RoofType::Flat;
            Copy3(silverGlass, shaft.wallTint);
            Copy3(blueGlass, shaft.glassTint);
            Set3(shaft.trimTint, 0.08f, 0.10f, 0.14f);
            b.tiers_.push_back(shaft);
            b.theme_ = ShopTheme::Bank;
            break;
        }
        case DistrictStyle::BrickWalkUp: {
            // Brick mid-rise, stoop, fire escape, water tank.
            float brick[3] = {0.48f, 0.28f, 0.20f};
            float mortar[3] = {0.65f, 0.60f, 0.55f};

            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f, 1, 3.8f,
                                   true, TierShape::Rectangular);
            ground.surface = SurfaceStyle::Brick;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.40f;
            ground.groundHead = 3.10f;
            ground.stoop = true;
            Copy3(brick, ground.wallTint);
            Copy3(warmGlass, ground.glassTint);
            Copy3(mortar, ground.trimTint);
            b.tiers_.push_back(ground);

            const int upper = std::max(1, floors - 1);
            const int tiers = upper >= 4 ? 2 : 1;
            int remaining = upper;
            float y = kGroundFloorHeight;
            for (int i = 0; i < tiers; ++i) {
                const int tf = std::max(1, remaining / (tiers - i));
                remaining -= tf;
                Tier t = makeTier(-width * 0.5f + 0.3f, width * 0.5f - 0.3f,
                                  -depth * 0.5f + 0.3f, depth * 0.5f - 0.3f,
                                  y, tf, 3.6f, false,
                                  TierShape::Rectangular);
                t.surface = SurfaceStyle::Brick;
                t.roof = RoofType::Flat;
                t.balconyDepth = 0.8f;
                t.cornice = (i == tiers - 1);
                Copy3(brick, t.wallTint);
                Copy3(warmGlass, t.glassTint);
                Copy3(mortar, t.trimTint);
                b.tiers_.push_back(t);
                y += static_cast<float>(tf) * 3.6f;
            }
            b.theme_ = rng.Chance(0.5f) ? ShopTheme::BurgerJoint
                                         : ShopTheme::Mart;
            break;
        }
        case DistrictStyle::ArtNouveau: {
            // Soft-cornered shell, arched windows, finials. Occasionally
            // rendered in a Miami pastel instead of the classic cream.
            float auWall[3] = {0.92f, 0.88f, 0.78f};
            if (rng.Chance(0.55f))
                PastelWall(rng.NextU32(), auWall);
            float verdeGlass[3] = {0.10f, 0.28f, 0.22f};
            float bronze[3] = {0.55f, 0.38f, 0.22f};

            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f, 1, 4.0f,
                                   true, TierShape::RoundedRect);
            ground.shapePower = 3.5f;
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = true;
            ground.groundSill = 0.35f;
            ground.groundHead = 3.30f;
            ground.awnings = true;
            Set3(ground.awningTint, 0.60f, 0.30f, 0.45f);
            Copy3(auWall, ground.wallTint);
            Copy3(verdeGlass, ground.glassTint);
            Copy3(bronze, ground.trimTint);
            b.tiers_.push_back(ground);

            const int upper = std::max(1, floors - 1);
            const int tiers = std::max(1, upper / 4);
            int remaining = upper;
            float y = kGroundFloorHeight;
            for (int i = 0; i < tiers; ++i) {
                const int tf = std::max(1, remaining / (tiers - i));
                remaining -= tf;
                const float hw = width * 0.5f * (0.92f - i * 0.04f);
                const float hd = depth * 0.5f * (0.92f - i * 0.04f);
                Tier t = makeTier(-hw, hw, -hd, hd, y, tf, 3.5f, false,
                                  TierShape::RoundedRect);
                t.shapePower = 3.5f + rng.NextFloat() * 1.0f;
                t.surface = SurfaceStyle::Concrete;
                t.roof = (i == tiers - 1 && rng.Chance(0.3f)) ? RoofType::Gable
                                                               : RoofType::Flat;
                if (t.roof == RoofType::Gable) {
                    t.roofRise = 2.5f + rng.NextFloat() * 1.5f;
                    t.roofOverhang = 0.6f;
                }
                t.cornice = true;
                t.wrapBalcony = true;
                t.wrapBalconyDepth = 0.9f;
                t.balconyDepth = 0.85f;  // small arched-window juliet rails
                Copy3(auWall, t.wallTint);
                Copy3(verdeGlass, t.glassTint);
                Copy3(bronze, t.trimTint);
                b.tiers_.push_back(t);
                y += static_cast<float>(tf) * 3.5f;
            }
            b.theme_ = ShopTheme::Mart;
            break;
        }
        case DistrictStyle::Brutalist: {
            // Raw concrete, deep reveals, protruding slabs.
            float rawConcrete[3] = {0.48f, 0.48f, 0.46f};
            float darkGlass[3] = {0.08f, 0.09f, 0.10f};

            Tier ground = makeTier(-width * 0.5f, width * 0.5f,
                                   -depth * 0.5f, depth * 0.5f, 0.0f, 1, 4.2f,
                                   true, TierShape::Rectangular);
            ground.surface = SurfaceStyle::Concrete;
            ground.roof = RoofType::Flat;
            ground.cornice = false;
            ground.groundSill = 0.50f;
            ground.groundHead = 3.00f;
            Copy3(rawConcrete, ground.wallTint);
            Copy3(darkGlass, ground.glassTint);
            Set3(ground.trimTint, 0.35f, 0.35f, 0.33f);
            b.tiers_.push_back(ground);

            const int upper = std::max(1, floors - 1);
            const int tiers = std::max(1, upper / 5);
            int remaining = upper;
            float y = kGroundFloorHeight;
            for (int i = 0; i < tiers; ++i) {
                const int tf = std::max(1, remaining / (tiers - i));
                remaining -= tf;
                const float inset = 0.5f + i * 0.3f;
                Tier t = makeTier(-width * 0.5f + inset, width * 0.5f - inset,
                                  -depth * 0.5f + inset, depth * 0.5f - inset,
                                  y, tf, 3.8f, false,
                                  TierShape::Rectangular);
                t.surface = SurfaceStyle::Concrete;
                t.roof = RoofType::Flat;
                t.cornice = false;
                t.lean = 0.006f; // battered walls
                Copy3(rawConcrete, t.wallTint);
                Copy3(darkGlass, t.glassTint);
                Set3(t.trimTint, 0.30f, 0.30f, 0.28f);
                b.tiers_.push_back(t);
                y += static_cast<float>(tf) * 3.8f;
            }
            b.theme_ = ShopTheme::Warehouse;
            break;
        }
        default: {
            // Fallback: WaterfrontWarehouse (should never reach here)
            const float hallH = 6.0f;
            Tier hall = makeTier(-width * 0.5f, width * 0.5f,
                                  -depth * 0.5f, depth * 0.5f, 0.0f, floors,
                                  hallH, true, TierShape::Rectangular);
            hall.surface = SurfaceStyle::Corrugated;
            hall.roof = RoofType::Gable;
            hall.roofSide = 2;
            hall.roofRise = 3.5f;
            hall.roofOverhang = 0.8f;
            Copy3(slate, hall.wallTint);
            Copy3(silverGlass, hall.glassTint);
            Set3(hall.trimTint, 0.28f, 0.29f, 0.31f);
            b.tiers_.push_back(hall);
            b.theme_ = ShopTheme::Warehouse;
            break;
        }
    }

    // Hard silhouette invariant: every upper footprint is a subset of the tier
    // below. Clamp first (including pathological tiny authored footprints), then
    // assert the result so a future archetype cannot introduce a narrow stem.
    for (Tier& tier : b.tiers_) {
        const float cx = (tier.x0 + tier.x1) * 0.5f;
        const float cz = (tier.z0 + tier.z1) * 0.5f;
        if (tier.x1 - tier.x0 < 1.5f) {
            tier.x0 = cx - 0.75f;
            tier.x1 = cx + 0.75f;
        }
        if (tier.z1 - tier.z0 < 1.5f) {
            tier.z0 = cz - 0.75f;
            tier.z1 = cz + 0.75f;
        }
    }
    for (std::size_t i = 1; i < b.tiers_.size(); ++i) {
        const Tier& lower = b.tiers_[i - 1];
        Tier& upper = b.tiers_[i];
        upper.x0 = std::max(upper.x0, lower.x0);
        upper.x1 = std::min(upper.x1, lower.x1);
        upper.z0 = std::max(upper.z0, lower.z0);
        upper.z1 = std::min(upper.z1, lower.z1);
        const auto repairAxis = [](float lower0, float lower1, float& upper0,
                                   float& upper1) {
            if (upper1 - upper0 >= 1.5f)
                return;
            const float centre = std::clamp((upper0 + upper1) * 0.5f,
                                            lower0 + 0.75f, lower1 - 0.75f);
            upper0 = centre - 0.75f;
            upper1 = centre + 0.75f;
        };
        repairAxis(lower.x0, lower.x1, upper.x0, upper.x1);
        repairAxis(lower.z0, lower.z1, upper.z0, upper.z1);
        assert(upper.x0 >= lower.x0 - 1.0e-4f &&
               upper.x1 <= lower.x1 + 1.0e-4f &&
               upper.z0 >= lower.z0 - 1.0e-4f &&
               upper.z1 <= lower.z1 + 1.0e-4f &&
               upper.x1 > upper.x0 && upper.z1 > upper.z0);
    }

    // One shared curve phase per building: stacked curved tiers line up, so a
    // tower never reads as a twisted / spiral stack.
    {
        float sharedPhase = -1.0f;
        for (Tier& tier : b.tiers_) {
            if (!tier.IsCurved())
                continue;
            if (sharedPhase < 0.0f)
                sharedPhase = tier.curvePhase;
            else
                tier.curvePhase = sharedPhase;
        }
    }

    for (Tier& tier : b.tiers_) {
        if (tier.IsCurved())
            BuildCurvedFacade(b, tier, rng.NextU32());
        else
            BuildFacade(b, tier, rng.NextU32());
    }

    if (!b.tiers_.empty())
        AddRoofProps(b, b.tiers_.back(), rng);
    AddSigns(b, rng);

    // Conservative local bounds (balconies / roof overhang included).
    float maxX = 0.0f;
    float maxZ = 0.0f;
    float maxY = 0.0f;
    for (const Tier& tier : b.tiers_) {
        maxX = std::max({maxX, std::fabs(tier.x0), std::fabs(tier.x1)});
        maxZ = std::max({maxZ, std::fabs(tier.z0), std::fabs(tier.z1)});
        maxY = std::max(maxY, tier.baseY + tier.TotalHeight() + tier.roofRise);
    }
    for (const RoofProp& prop : b.roofProps_)
        maxY = std::max(maxY, prop.pos[1] + prop.size[1] + 0.4f);
    b.height_ = maxY;
    Set3(b.bmin_, -maxX - 2.5f, 0.0f, -maxZ - 2.5f);
    Set3(b.bmax_, maxX + 2.5f, maxY + 1.5f, maxZ + 2.5f);

    // Total structural cell count drives Integrity().
    b.structuralTotal_ = 0;
    auto countGrid = [&](const FacadeGrid& grid) {
        for (const StructuralCell& c : grid.panel)
            if (c.type != CellType::Empty) ++b.structuralTotal_;
        for (const StructuralCell& c : grid.slab)
            if (c.type != CellType::Empty) ++b.structuralTotal_;
        for (const StructuralCell& c : grid.balcony)
            if (c.type != CellType::Empty) ++b.structuralTotal_;
        for (const StructuralCell& c : grid.column)
            if (c.type != CellType::Empty) ++b.structuralTotal_;
    };
    for (const Tier& tier : b.tiers_) {
        for (int side = 0; side < 4; ++side)
            countGrid(tier.facade[side]);
        if (tier.IsCurved())
            countGrid(tier.ring);
    }
}

}  // namespace detail

namespace detail {

// -----------------------------------------------------------------------------
//  Facade grid: panes, spandrel slabs, balconies and columns.
// -----------------------------------------------------------------------------
void Factory::BuildFacade(Building& b, Tier& t, uint32_t seed) {
    Rng rng(seed ^ 0x51ed270bu);
    const DistrictStyle style = b.params_.style;
    const float lengths[4] = {t.x1 - t.x0, t.z1 - t.z0, t.x1 - t.x0,
                              t.z1 - t.z0};
    const float targetBay =
        style == DistrictStyle::DowntownLimestoneBlock ? 3.2f
        : style == DistrictStyle::DowntownWhiteRibbedPodium ? 4.0f
        : style == DistrictStyle::DowntownDiagonalSlopedGlass ? 4.5f
        : IsDowntownStyle(style) ? 5.0f
        : style == DistrictStyle::ModernBalconyHighRise ? 5.0f
        : style == DistrictStyle::SteppedCivicCenter ? 5.6f
        : style == DistrictStyle::WaterfrontWarehouse ? 6.4f
                                                      : 3.9f;

    for (int side = 0; side < 4; ++side) {
        const int bays = std::clamp(
            static_cast<int>(std::lround(lengths[side] / targetBay)), 1, 40);
        const int floors = t.floors;
        t.bays[side] = bays;

        FacadeGrid& grid = t.facade[side];
        grid.bays = bays;
        grid.floors = floors;
        grid.panel.assign(static_cast<std::size_t>(bays) * floors, {});
        grid.slab.assign(static_cast<std::size_t>(bays) * floors, {});
        grid.balcony.assign(static_cast<std::size_t>(bays) * floors, {});
        grid.column.assign(static_cast<std::size_t>(bays + 1) * floors, {});

        int billboards = 0;
        for (int f = 0; f < floors; ++f) {
            const float floorY = t.FloorY(f);
            const float floorH = t.FloorH(f);
            const bool ground = t.isGround && f == 0;

            for (int j = 0; j < bays; ++j) {
                const std::size_t idx =
                    static_cast<std::size_t>(f) * bays + j;
                const float along = lengths[side] * (static_cast<float>(j) + 0.5f) /
                                    static_cast<float>(bays);
                const float centreY = floorY + floorH * 0.5f;
                float centre[3];
                SidePoint(t, side, along, centreY, 0.10f, centre);

                CellType type = CellType::ExteriorWall;
                uint8_t flags = 0;

                if (style == DistrictStyle::ModernBalconyHighRise) {
                    // The whole street podium is glazed retail / lobby space,
                    // held behind the colonnade the emitter builds below. The
                    // entry door is the only opening: every upper floor in the
                    // podium and the tower is sealed glazing.
                    if (t.isGround) {
                        type = CellType::GlassPanel;
                        if (ground && side == 0 && j == bays / 2)
                            flags |= kCellDoor;
                    } else if (t.surface == SurfaceStyle::GlassCurtain) {
                        // Cohesive floor-to-ceiling curtain wall: every bay on
                        // every upper floor is glass. The old per-cell random
                        // glass/masonry mix produced a checkerboard facade.
                        type = CellType::GlassPanel;
                    } else {
                        // White / limestone masonry: solid walls with punched
                        // individual rectangular windows (0.20 m recess).
                        type = CellType::ExteriorWall;
                    }
                    // Doors belong to the street. Upper floors are sealed
                    // glazing, so no kCellDoor may ever be emitted here.
                } else if (IsDowntownStyle(style)) {
                    if (t.isGround) {
                        type = CellType::GlassPanel;
                        if (ground && side == 0 && j == bays / 2)
                            flags |= kCellDoor;
                    } else {
                        // Limestone uses small punched cells; the other four
                        // downtown skins have sealed floor-to-floor glass.
                        type = style == DistrictStyle::DowntownLimestoneBlock
                                   ? CellType::ExteriorWall
                                   : CellType::GlassPanel;
                    }
                } else if (style == DistrictStyle::SteppedCivicCenter) {
                    type = CellType::ExteriorWall;
                    if (ground && side == 0 && j == bays / 2)
                        flags |= kCellDoor;
                } else if (style == DistrictStyle::MidtownShopBlock) {
                    if (ground) {
                        type = CellType::GlassPanel;
                        if (side == 0 && j == bays / 2)
                            flags |= kCellDoor;
                    }
                } else {
                    type = CellType::ExteriorWall;
                    if (ground && side == 0 && (j % 2) == 0)
                        flags |= kCellLoadingBay;
                }

                // GTA-style facade variety: every masonry bay deterministically
                // picks one of four window languages (plain / twin / ribbon /
                // arched). The flags are purely geometric - destruction state
                // and structural health are untouched - and LOD0 emits the
                // matching framing. A subset of curtain-wall bays gets a centre
                // transom so a glass tower stops reading as a perfect grid.
                if (!ground && (flags & (kCellDoor | kCellLoadingBay)) == 0) {
                    if (type == CellType::ExteriorWall &&
                        !IsDowntownStyle(style) && !UsesDeepLoggias(style)) {
                        const int pattern = rng.Range(0, 9);
                        if (pattern < 3)
                            flags |= kCellWinTwin;
                        else if (pattern < 5)
                            flags |= kCellWinRibbon;
                        else if (pattern < 7)
                            flags |= kCellWinArched;
                    } else if (type == CellType::GlassPanel &&
                               t.surface == SurfaceStyle::GlassCurtain &&
                               rng.Chance(0.30f)) {
                        flags |= kCellWinTwin;
                    }
                }

                if (!ground && billboards < 2 &&
                    (style == DistrictStyle::SteppedCivicCenter ||
                     style == DistrictStyle::MidtownShopBlock) &&
                    rng.Chance(0.04f)) {
                    flags |= kCellBillboard;
                    ++billboards;
                    Billboard bb;
                    bb.side = side;
                    bb.bay0 = j;
                    bb.bays = 1;
                    bb.floor0 = f;
                    bb.floors = 1;
                    Set3(bb.colorA, 1.8f + rng.NextFloat() * 1.4f,
                         0.25f + rng.NextFloat() * 0.7f,
                         0.9f + rng.NextFloat() * 1.6f);
                    Set3(bb.colorB, 0.25f + rng.NextFloat() * 0.6f,
                         1.1f + rng.NextFloat() * 1.3f,
                         1.6f + rng.NextFloat() * 1.2f);
                    bb.textIndex = static_cast<uint8_t>(rng.Range(0, 3));
                    t.billboards.push_back(bb);
                }

                uint8_t lightState = 0;
                if (ground) {
                    lightState = 1;
                } else if (rng.Chance(b.params_.litFraction)) {
                    lightState = static_cast<uint8_t>(1 + rng.Range(0, 3));
                }

                MakeCell(grid.panel[idx], type, centre, flags);
                grid.panel[idx].lightState = lightState;

                // Spandrel / floor band.
                float slabCentre[3];
                SidePoint(t, side, along, floorY + floorH - 0.16f, 0.12f,
                          slabCentre);
                MakeCell(grid.slab[idx], CellType::FloorSlab, slabCentre);

                // Balconies (modern) / fire-escape landings (midtown). Modern
                // towers get a continuous wrap-around balcony band on every
                // other floor: a regular duplex rhythm, not isolated random
                // cells. The emitter merges adjacent cells into one slab.
                bool makeBalcony = false;
                if (UsesDeepLoggias(style) && !ground) {
                    // Every floor is a usable deep loggia, not a thick ring on
                    // alternating levels. Slab/rail emission is merged per side.
                    makeBalcony = true;
                } else if (style == DistrictStyle::MidtownShopBlock && !ground &&
                           side == 0 && f > 0 && (f % 3) == 1 &&
                           (j % 4) == 0 && rng.Chance(0.45f)) {
                    makeBalcony = true;
                } else if (!ground &&
                           (style == DistrictStyle::MidtownShopBlock ||
                            style == DistrictStyle::BrickWalkUp ||
                            style == DistrictStyle::MiamiArtDeco ||
                            style == DistrictStyle::ArtNouveau) &&
                           ((f + j) % 3 == 1) && rng.Chance(0.55f)) {
                    // Irregular compact juliet balconies on masonry streets:
                    // the shallow 0.7-0.85 m slabs break up the facade rhythm
                    // without turning every bay into a pancake stack.
                    makeBalcony = true;
                }
                if (makeBalcony) {
                    float balconyCentre[3];
                    SidePoint(t, side, along, floorY + 0.12f,
                              t.balconyDepth * 0.5f, balconyCentre);
                    MakeCell(grid.balcony[idx], CellType::Balcony, balconyCentre,
                             style == DistrictStyle::MidtownShopBlock
                                 ? kCellFireEscape
                                 : 0);
                }
            }

            // Columns / mullions at bay boundaries.
            for (int j = 0; j <= bays; ++j) {
                const std::size_t idx =
                    static_cast<std::size_t>(f) * (bays + 1) + j;
                const float along = lengths[side] * static_cast<float>(j) /
                                    static_cast<float>(bays);
                float centre[3];
                SidePoint(t, side, along, floorY + floorH * 0.5f, 0.14f,
                          centre);
                MakeCell(grid.column[idx], CellType::Column, centre);
            }
        }
    }
}

// -----------------------------------------------------------------------------
//  Curved facade grid: one bay per radial segment. Drives destruction and
//  integrates with the same integrity / support rules as rectangular tiers.
// -----------------------------------------------------------------------------
void Factory::BuildCurvedFacade(Building& b, Tier& t, uint32_t seed) {
    (void)b;
    Rng rng(seed ^ 0x27d4eb2du);
    const int seg = std::clamp(t.radialSegments, 12, 64);
    t.radialSegments = seg;
    FacadeGrid& grid = t.ring;
    grid.bays = seg;
    grid.floors = t.floors;
    grid.panel.assign(static_cast<std::size_t>(seg) * t.floors, {});
    grid.slab.assign(static_cast<std::size_t>(seg) * t.floors, {});
    grid.balcony.assign(static_cast<std::size_t>(seg) * t.floors, {});
    grid.column.assign(static_cast<std::size_t>(seg + 1) * t.floors, {});
    for (int s = 0; s < 4; ++s) {
        t.bays[s] = 0;
        t.facade[s] = {};
    }

    for (int f = 0; f < t.floors; ++f) {
        const float floorY = t.FloorY(f);
        const float floorH = t.FloorH(f);
        const bool ground = t.isGround && f == 0;
        // Downtown glass shafts are coherent sealed shells. Legacy curved
        // civic tiers may retain their alternating masonry ribbons.
        const DistrictStyle style = b.params_.style;
        const bool forcedGlass =
            style == DistrictStyle::ModernBalconyHighRise ||
            style == DistrictStyle::DowntownDiagonalSlopedGlass ||
            style == DistrictStyle::DowntownCurvedSail;
        const bool ribbon = ground || forcedGlass || rng.Chance(0.72f);
        for (int s = 0; s < seg; ++s) {
            const std::size_t idx =
                static_cast<std::size_t>(f) * seg + s;
            const float angle =
                6.2831853f * (static_cast<float>(s) + 0.5f) /
                    static_cast<float>(seg) +
                t.curvePhase;
            const CurvePt cp = SampleCurve(t, angle);

            CellType type = ribbon ? CellType::GlassPanel
                                   : CellType::ExteriorWall;
            float centre[3] = {cp.x + cp.nx * 0.10f,
                               floorY + floorH * 0.5f,
                               cp.z + cp.nz * 0.10f};
            // Rounded masonry tiers (Art Nouveau shells, civic steps) take the
            // same four window languages as their flat-walled cousins.
            uint8_t flags = 0;
            if (!ground && type == CellType::ExteriorWall) {
                const int pattern = rng.Range(0, 9);
                if (pattern < 3)
                    flags |= kCellWinTwin;
                else if (pattern < 5)
                    flags |= kCellWinRibbon;
                else if (pattern < 7)
                    flags |= kCellWinArched;
            }
            MakeCell(grid.panel[idx], type, centre, flags);
            grid.panel[idx].lightState =
                ground ? 1
                       : (rng.Chance(b.params_.litFraction)
                              ? static_cast<uint8_t>(1 + rng.Range(0, 3))
                              : 0);

            float slabCentre[3] = {cp.x + cp.nx * 0.12f,
                                   floorY + floorH - 0.15f,
                                   cp.z + cp.nz * 0.12f};
            MakeCell(grid.slab[idx], CellType::FloorSlab, slabCentre);

            // Continuous wrap-around balconies on a regular alternating-floor
            // rhythm; the emitter joins every segment into one cantilevered
            // ring with a glass balustrade.
            if (t.wrapBalcony && !ground &&
                (UsesDeepLoggias(style) || (f % 2) == 1)) {
                float balconyCentre[3] = {
                    cp.x + cp.nx * t.wrapBalconyDepth * 0.5f,
                    floorY + 0.09f,
                    cp.z + cp.nz * t.wrapBalconyDepth * 0.5f};
                MakeCell(grid.balcony[idx], CellType::Balcony,
                         balconyCentre);
            }
        }
        for (int s = 0; s <= seg; ++s) {
            const std::size_t idx =
                static_cast<std::size_t>(f) * (seg + 1) + s;
            const float angle =
                6.2831853f * static_cast<float>(s) /
                    static_cast<float>(seg) +
                t.curvePhase;
            const CurvePt cp = SampleCurve(t, angle);
            float centre[3] = {cp.x + cp.nx * 0.13f,
                               floorY + floorH * 0.5f,
                               cp.z + cp.nz * 0.13f};
            MakeCell(grid.column[idx], CellType::Column, centre);
        }
    }
}

}  // namespace detail

namespace detail {

// -----------------------------------------------------------------------------
//  Roof props.
// -----------------------------------------------------------------------------
void Factory::AddRoofProps(Building& b, Tier& t, Rng& rng) {
    if (t.roof != RoofType::Flat)
        return;  // pitched roofs carry their clutter on the walls instead

    const float topY = t.baseY + t.TotalHeight();
    float insetX = std::min(3.0f, (t.x1 - t.x0) * 0.18f);
    float insetZ = std::min(3.0f, (t.z1 - t.z0) * 0.18f);
    if (t.IsCurved()) {
        // Keep rooftop plant inside the inscribed area of the round shell.
        const float extra = std::min(t.x1 - t.x0, t.z1 - t.z0) * 0.16f;
        insetX += extra;
        insetZ += extra;
    }
    const float x0 = t.x0 + insetX;
    const float x1 = t.x1 - insetX;
    const float z0 = t.z0 + insetZ;
    const float z1 = t.z1 - insetZ;
    if (x1 - x0 < 2.0f || z1 - z0 < 2.0f)
        return;

    auto addProp = [&](RoofPropType type, float px, float py, float pz,
                       float sx, float sy, float sz) {
        RoofProp prop;
        prop.type = type;
        Set3(prop.pos, px, py, pz);
        Set3(prop.size, sx, sy, sz);
        b.roofProps_.push_back(prop);
    };

    const DistrictStyle style = b.params_.style;
    if (style == DistrictStyle::DowntownDiagonalSlopedGlass)
        return;  // no plant protruding through the finished diagonal crown
    if (style == DistrictStyle::ModernBalconyHighRise) {
        // Stepped mechanical penthouse: a large bulkhead with a smaller
        // setback volume on top, plus a duct cluster, so the roofline reads
        // as a real plant deck rather than one lonely box.
        addProp(RoofPropType::Bulkhead, x0 + 3.0f, topY, z0 + 3.0f, 4.4f, 2.9f,
                3.6f);
        addProp(RoofPropType::Bulkhead, x0 + 3.2f, topY + 2.9f, z0 + 3.4f,
                2.8f, 1.7f, 2.4f);
        addProp(RoofPropType::HVAC, x1 - 4.0f, topY, z0 + 3.2f, 3.6f, 1.5f,
                2.8f);
        addProp(RoofPropType::HVAC, x0 + 4.0f, topY, z1 - 3.2f, 2.8f, 1.2f,
                2.2f);
        addProp(RoofPropType::HVAC, (x0 + x1) * 0.5f - 2.6f, topY,
                (z0 + z1) * 0.5f + 2.2f, 2.2f, 0.9f, 1.6f);
        if (topY > 34.0f) {
            addProp(RoofPropType::Helipad, (x0 + x1) * 0.5f + 1.2f, topY,
                    (z0 + z1) * 0.5f - 1.0f, std::min(9.0f, x1 - x0),
                    0.35f, std::min(9.0f, z1 - z0));
        }
        addProp(RoofPropType::Antenna, x1 - 2.0f, topY, z1 - 2.0f, 0.30f,
                7.0f, 0.30f);
    } else if (style == DistrictStyle::SteppedCivicCenter) {
        addProp(RoofPropType::HVAC, x0 + 3.0f, topY, z0 + 3.0f, 3.2f, 1.3f,
                2.6f);
        addProp(RoofPropType::Antenna, (x0 + x1) * 0.5f, topY,
                (z0 + z1) * 0.5f, 0.28f, 8.0f, 0.28f);
        addProp(RoofPropType::WaterTank, x1 - 3.0f, topY, z1 - 3.0f, 3.0f,
                3.2f, 3.0f);
    } else if (style == DistrictStyle::MidtownShopBlock) {
        addProp(RoofPropType::WaterTank, x0 + 2.5f, topY, z0 + 2.5f, 2.8f,
                3.0f, 2.8f);
        addProp(RoofPropType::Bulkhead, x1 - 3.0f, topY, z1 - 3.0f, 3.4f,
                2.4f, 3.0f);
        addProp(RoofPropType::HVAC, (x0 + x1) * 0.5f, topY, z0 + 2.0f, 2.6f,
                1.1f, 2.0f);
    } else if (style == DistrictStyle::DowntownWhiteRibbedPodium) {
        addProp(RoofPropType::Bulkhead, x0 + 2.6f, topY, z0 + 2.6f,
                3.4f, 2.2f, 3.2f);
        addProp(RoofPropType::Antenna, (x0 + x1) * 0.5f, topY,
                (z0 + z1) * 0.5f, 0.58f,
                std::clamp(t.TotalHeight() * 0.16f, 16.0f, 26.0f), 0.58f);
    } else if (style == DistrictStyle::DowntownCantileveredCrown) {
        // Low plant sits on the finished main roof, below the floating cap.
        addProp(RoofPropType::HVAC, x0 + 2.4f, topY, z0 + 2.4f,
                2.8f, 1.0f, 2.2f);
        addProp(RoofPropType::HVAC, x1 - 2.4f, topY, z1 - 2.4f,
                2.6f, 0.9f, 2.0f);
    } else if (style == DistrictStyle::DowntownCurvedSail) {
        addProp(RoofPropType::HVAC, x0 + 2.0f, topY, z0 + 2.0f,
                2.6f, 1.1f, 2.2f);
        addProp(RoofPropType::Bulkhead, x1 - 2.0f, topY, z1 - 2.0f,
                2.4f, 1.8f, 2.2f);
    } else if (style == DistrictStyle::DowntownLimestoneBlock) {
        addProp(RoofPropType::Bulkhead, x0 + 2.8f, topY, z0 + 2.8f,
                3.8f, 2.5f, 3.2f);
        addProp(RoofPropType::HVAC, x1 - 2.5f, topY, z1 - 2.5f,
                2.8f, 1.2f, 2.2f);
    } else {
        addProp(RoofPropType::HVAC, x0 + 3.0f, topY, z0 + 3.0f, 3.4f, 1.5f,
                2.6f);
        addProp(RoofPropType::HVAC, x1 - 3.0f, topY, z1 - 3.0f, 3.0f, 1.4f,
                2.4f);
    }
}

// -----------------------------------------------------------------------------
//  Ground-floor shop signs (descriptors + baked pixel-font geometry later).
// -----------------------------------------------------------------------------
void Factory::AddSigns(Building& b, Rng& rng) {
    if (b.tiers_.empty())
        return;
    Tier& ground = b.tiers_.front();
    if (!ground.isGround)
        return;

    // GTA-style shopfront signage: each theme has three names and its own
    // neon colour. All glyph geometry is slot 3 emissive; BuildingPBR.hlsl
    // drives the glow hard after dusk and keeps it subtle in daylight.
    static const char* kShopNames[4][3] = {
        {"BANK OF DEBT", "CASH 24", "VAULT ONE"},
        {"OBESE'N KILO", "BURGER 88", "GRILL HOUSE"},
        {"26' MART", "OPEN LATE", "CORNER SHOP"},
        {"PORT 7", "DOCKSIDE", "FREIGHT CO"}
    };
    static const float kShopNeon[4][3] = {
        {1.00f, 0.78f, 0.42f},  // warm bank gold
        {1.05f, 0.42f, 0.34f},  // coral neon
        {0.42f, 0.95f, 0.78f},  // mint neon
        {0.45f, 0.70f, 1.05f}   // cold dock blue
    };

    const int themeIndex = static_cast<int>(b.theme_);
    const int nameIndex = rng.Range(0, 2);
    const char* text = kShopNames[themeIndex][nameIndex];

    const float length = ground.x1 - ground.x0;
    SignInfo sign;
    sign.text = text;
    SidePoint(ground, 0, length * 0.5f,
              ground.baseY + (ground.isGround ? 3.70f : 3.2f), 0.44f,
              sign.center);
    Set3(sign.right, -1.0f, 0.0f, 0.0f);
    Set3(sign.up, 0.0f, 1.0f, 0.0f);
    Set3(sign.normal, 0.0f, 0.0f, -1.0f);
    sign.width = std::min(7.0f, length * 0.55f);
    sign.height = 1.05f;
    Copy3(kShopNeon[themeIndex], sign.emissive);
    sign.isBillboard = false;
    sign.isInterior = false;
    b.signs_.push_back(sign);

    // A second fascia name further down the shopfront, in a complementary
    // hue, so a wide block reads as two independent stores at night.
    if (length > 15.0f && rng.Chance(0.75f)) {
        SignInfo second = sign;
        second.text = kShopNames[themeIndex][(nameIndex + 1) % 3];
        SidePoint(ground, 0, length * 0.20f, ground.baseY + 3.70f, 0.44f,
                  second.center);
        second.width = std::min(5.5f, length * 0.32f);
        float neon2[3];
        Copy3(kShopNeon[themeIndex], neon2);
        neon2[0] = 1.10f - neon2[0] * 0.45f;
        neon2[2] = 0.90f + neon2[2] * 0.25f;
        Copy3(neon2, second.emissive);
        b.signs_.push_back(second);
    }

    // Projecting blade sign on the +X wall. right x up == normal is kept by
    // pointing right along -X (out of the wall) and up along +Y, which gives
    // a -Z facing sign readable from the front street; the glyph string is
    // reversed to compensate for the mirrored U direction.
    if (rng.Chance(0.60f)) {
        const char* bladeText = themeIndex == 1 ? "EAT"
                               : themeIndex == 2 ? "MART"
                                                 : "OPEN";
        SignInfo blade;
        blade.text = std::string(bladeText);
        std::reverse(blade.text.begin(), blade.text.end());
        const float sideZ = ground.z1 - ground.z0;
        SidePoint(ground, 1, sideZ * 0.55f, ground.baseY + 3.15f, 0.85f,
                  blade.center);
        Set3(blade.right, -1.0f, 0.0f, 0.0f);
        Set3(blade.up, 0.0f, 1.0f, 0.0f);
        Set3(blade.normal, 0.0f, 0.0f, -1.0f);
        blade.width = 1.55f;
        blade.height = 0.78f;
        Copy3(kShopNeon[themeIndex], blade.emissive);
        b.signs_.push_back(blade);
    }

    // A second, cool-toned interior sign visible through the doorway.
    if (rng.Chance(0.7f)) {
        SignInfo interior = sign;
        interior.text = (b.theme_ == ShopTheme::Mart) ? "OPEN" : "24H";
        SidePoint(ground, 2, (ground.z1 - ground.z0) * 0.5f,
                  ground.baseY + 2.6f, -0.90f, interior.center);
        // Face back into the shop. right x up must give -Z, and reading from
        // the street the glyphs still run left-to-right.
        Set3(interior.right, -1.0f, 0.0f, 0.0f);
        Set3(interior.normal, 0.0f, 0.0f, -1.0f);
        Set3(interior.emissive, 0.42f, 0.62f, 0.82f);
        interior.isInterior = true;
        b.signs_.push_back(interior);
    }
}

}  // namespace detail

namespace detail {

// Emits an axis-aligned box described in side-local coordinates
// (along the facade x outward x height). Sides are axis-aligned, so the box
// can be converted to a world-aligned AABB directly.
void EmitSideBox(MeshEmitter& em, const Tier& t, int side, float alongStart,
                 float alongEnd, float outMin, float outMax, float y0, float y1,
                 const float tint[3], MaterialSlot slot) {
    float a[3], b[3], c[3], d[3];
    SidePoint(t, side, alongStart, y0, outMin, a);
    SidePoint(t, side, alongEnd, y0, outMin, b);
    SidePoint(t, side, alongStart, y0, outMax, c);
    SidePoint(t, side, alongEnd, y0, outMax, d);
    const float minX = std::min({a[0], b[0], c[0], d[0]});
    const float maxX = std::max({a[0], b[0], c[0], d[0]});
    const float minZ = std::min({a[2], b[2], c[2], d[2]});
    const float maxZ = std::max({a[2], b[2], c[2], d[2]});
    em.Box(minX, y0, minZ, maxX, y1, maxZ, tint, slot);
}

void Factory::Emit(Building& b, LODLevel lod) {
    MeshData& mesh = b.lod_[static_cast<int>(lod)];
    mesh.Clear();
    MeshEmitter em(mesh);

    // Deep concrete foundation skirt + street-side plaza apron. The skirt
    // runs 2 m below local ground so no footprint corner can float on a hill,
    // and the apron ties the entrance to the sidewalk/curb.
    if (!b.tiers_.empty()) {
        const Tier& g = b.tiers_.front();
        float fx0 = g.x0, fx1 = g.x1, fz0 = g.z0, fz1 = g.z1;
        for (const Tier& tier : b.tiers_) {
            fx0 = std::min(fx0, tier.x0);
            fx1 = std::max(fx1, tier.x1);
            fz0 = std::min(fz0, tier.z0);
            fz1 = std::max(fz1, tier.z1);
        }
        float foundation[3] = {0.46f, 0.47f, 0.49f};
        float plaza[3] = {0.58f, 0.59f, 0.60f};
        em.Box(fx0 - 0.55f, -2.0f, fz0 - 0.55f, fx1 + 0.55f, 0.08f,
               fz1 + 0.55f, foundation, MaterialSlot::ConcreteWall);

        // GTA-style street plinth: a dark polished-granite skirt around the
        // ground tier, capped by a slim anodised reveal. Emitted as four
        // perimeter bands (not a solid box) so the modelled shop interior at
        // y ~= 0.11 stays visible through the glass.
        float plinth[3] = {g.wallTint[0] * 0.42f, g.wallTint[1] * 0.42f,
                           g.wallTint[2] * 0.44f};
        const float plinthTop = g.baseY + 0.52f;
        for (int side = 0; side < 4; ++side) {
            const float sideLen =
                (side == 0 || side == 2) ? (g.x1 - g.x0) : (g.z1 - g.z0);
            EmitSideBox(em, g, side, -0.55f, sideLen + 0.55f, 0.0f, 0.12f,
                        g.baseY + 0.08f, plinthTop, plinth,
                        MaterialSlot::ConcreteWall);
            if (lod == LODLevel::LOD0)
                EmitSideBox(em, g, side, -0.58f, sideLen + 0.58f, 0.0f, 0.15f,
                            plinthTop, plinthTop + 0.06f, g.trimTint,
                            MaterialSlot::MetalTrim);
        }

        // Plaza in front of the street-facing entrance (local -Z).
        em.Box(fx0 + 0.4f, 0.02f, fz0 - 3.4f, fx1 - 0.4f, 0.12f, fz0 + 0.10f,
               plaza, MaterialSlot::ConcreteWall);
    }

    for (const Tier& tier : b.tiers_) {
        if (tier.IsCurved()) {
            EmitCurvedTier(b, tier, em, lod);
            continue;
        }
        if (lod != LODLevel::LOD0) {
            // Rectangular LOD1/2 keep the closed shell and a single glazing
            // ribbon per floor. Expensive reveals, rails and mullions are LOD0.
            EmitFacadeCoarse(b, tier, em, lod);
            EmitRoof(b, tier, em, lod);
        } else {
            EmitTier(b, tier, em, lod);
        }
    }

    EmitDowntownArchitecture(b, em, lod);
    EmitProps(b, em, lod);
    EmitBillboards(b, em, lod);
    if (lod == LODLevel::LOD0) {
        EmitPurpleBulbs(b, em);
        EmitSignGeometry(b, em);
    }
}

void Factory::EmitTier(Building& b, const Tier& t, MeshEmitter& em,
                       LODLevel lod) {
    EmitFacadeDetailed(b, t, em, lod);
    EmitRoof(b, t, em, lod);
    if (lod == LODLevel::LOD0 && t.isGround)
        EmitInterior(b, t, em);
}

// -----------------------------------------------------------------------------
//  Curved shell: continuous smooth-normal glass ribbons, recessed 0.25 m,
//  white slab rings, optional wrap-around balconies and a circular roof.
// -----------------------------------------------------------------------------
void Factory::EmitCurvedTier(Building& b, const Tier& t, MeshEmitter& em,
                             LODLevel lod) {
    (void)b;
    int seg = t.radialSegments > 0 ? t.radialSegments : 48;
    if (lod == LODLevel::LOD1)
        seg = std::max(16, seg * 2 / 3);
    else if (lod == LODLevel::LOD2)
        seg = std::max(8, seg / 3);
    seg = std::clamp(seg, 8, 64);

    std::vector<CurvePt> pts(static_cast<std::size_t>(seg) + 1);
    std::vector<float> arc(static_cast<std::size_t>(seg) + 1, 0.0f);
    for (int s = 0; s <= seg; ++s) {
        const float angle =
            6.2831853f * static_cast<float>(s) / static_cast<float>(seg) +
            t.curvePhase;
        pts[static_cast<std::size_t>(s)] = SampleCurve(t, angle);
        if (s > 0) {
            const CurvePt& a = pts[static_cast<std::size_t>(s - 1)];
            const CurvePt& c = pts[static_cast<std::size_t>(s)];
            const float dx = c.x - a.x;
            const float dz = c.z - a.z;
            arc[static_cast<std::size_t>(s)] =
                arc[static_cast<std::size_t>(s - 1)] +
                std::sqrt(dx * dx + dz * dz);
        }
    }

    const FacadeGrid& grid = t.ring;
    const int gridBays = grid.bays > 0 ? grid.bays : seg;
    // Glass towers read as a single sleek skin; masonry towers punch deeper
    // individual windows. Neither ever gets a protruding slab on every floor.
    const bool glassShell = t.surface == SurfaceStyle::GlassCurtain;
    const float glassOff = glassShell ? -0.09f : -0.20f;
    auto panelAt = [&](int f, int s) -> const StructuralCell& {
        static const StructuralCell empty{};
        if (grid.panel.empty())
            return empty;
        const int j = ((s % gridBays) + gridBays) % gridBays;
        return grid.panel[static_cast<std::size_t>(f) * gridBays + j];
    };
    auto balconyAt = [&](int f, int s) -> const StructuralCell& {
        static const StructuralCell empty{};
        if (grid.balcony.empty())
            return empty;
        const int j = ((s % gridBays) + gridBays) % gridBays;
        return grid.balcony[static_cast<std::size_t>(f) * gridBays + j];
    };

    const float upY[3] = {0.0f, 1.0f, 0.0f};
    const float downY[3] = {0.0f, -1.0f, 0.0f};

    // Vertical curved surface between angles s..s+1 at a radial offset.
    // The geometric "right" vector is vertical here, so swapUV keeps U along
    // the arc and V up the wall (UVs are metres, matching flat facades).
    auto radialQuad = [&](const CurvePt& a, const CurvePt& c, float off,
                          float yb, float yt, const float tint[3],
                          MaterialSlot slot, float uOff) {
        if (yt <= yb)
            return;
        float o[3] = {a.x + a.nx * off, yb, a.z + a.nz * off};
        const float right[3] = {0.0f, yt - yb, 0.0f};
        const float up[3] = {c.x - a.x, 0.0f, c.z - a.z};
        const float n0[3] = {a.nx, 0.0f, a.nz};
        const float n1[3] = {c.nx, 0.0f, c.nz};
        em.QuadN(o, right, up, n0, n1, n1, n0, Length3(up),
                 yt - yb, tint, slot, uOff, yb, true);
    };

    // Horizontal / sloped ring between two radial offsets.
    auto ringTop = [&](const CurvePt& a, const CurvePt& c, float offIn,
                       float offOut, float y, const float tint[3],
                       MaterialSlot slot, float uOff) {
        float o[3] = {a.x + a.nx * offIn, y, a.z + a.nz * offIn};
        const float right[3] = {c.x - a.x, 0.0f, c.z - a.z};
        const float up[3] = {a.nx * (offOut - offIn), 0.0f,
                             a.nz * (offOut - offIn)};
        em.QuadN(o, right, up, upY, upY, upY, upY, Length3(right),
                 Length3(up), tint, slot, uOff, 0.0f);
    };
    auto ringBottom = [&](const CurvePt& a, const CurvePt& c, float offIn,
                          float offOut, float y, const float tint[3],
                          MaterialSlot slot, float uOff,
                          bool recessUV = false) {
        float o[3] = {a.x + a.nx * offIn, y, a.z + a.nz * offIn};
        const float right[3] = {a.nx * (offOut - offIn), 0.0f,
                                a.nz * (offOut - offIn)};
        const float up[3] = {c.x - a.x, 0.0f, c.z - a.z};
        const float radialLength = Length3(right);
        // Loggia soffits put depth in U: outer lip = 0, inner wall = depth.
        em.QuadN(o, right, up, downY, downY, downY, downY,
                 recessUV ? -radialLength : radialLength, Length3(up), tint,
                 slot, recessUV ? (offOut - offIn) : uOff,
                 recessUV ? uOff : 0.0f);
    };

    for (int f = 0; f < t.floors; ++f) {
        const float y0 = t.FloorY(f);
        const float h = t.FloorH(f);
        const float y1 = y0 + h;
        const bool ground = t.isGround && f == 0;

        bool floorAlive = false;
        for (int s = 0; s < seg; ++s) {
            if (panelAt(f, s).type != CellType::Empty) {
                floorAlive = true;
                break;
            }
        }
        if (!floorAlive)
            continue;

        for (int s = 0; s < seg; ++s) {
            const StructuralCell& cell = panelAt(f, s);
            if (cell.type == CellType::Empty)
                continue;
            const CurvePt& a = pts[static_cast<std::size_t>(s)];
            const CurvePt& c = pts[static_cast<std::size_t>(s + 1)];
            const float u = arc[static_cast<std::size_t>(s)];

            const bool ribbon = cell.type == CellType::GlassPanel;
            float glassTint[3];
            if (cell.lightState > 0)
                LightColour(cell.lightState, glassTint);
            else
                Copy3(t.glassTint, glassTint);

            const bool loggia = UsesDeepLoggias(b.params_.style) && !ground &&
                                balconyAt(f, s).type != CellType::Empty;
            if (glassShell && ribbon) {
                // The loggia core is on the tier plane while the slab lip is
                // 1.8 m outside it. Other curtain glass keeps its small reveal.
                radialQuad(a, c, loggia ? 0.0f : glassOff, y0, y1, glassTint,
                           loggia ? MaterialSlot::LoggiaGlass
                                  : MaterialSlot::ReflectiveGlass,
                           u);
            } else {
                // Same four window languages as flat masonry, projected onto
                // the sampled superellipse shell.
                const bool twin = (cell.flags & kCellWinTwin) != 0;
                const bool ribbon = (cell.flags & kCellWinRibbon) != 0;
                const bool arched = (cell.flags & kCellWinArched) != 0;
                const float sill = ground ? t.groundSill
                                          : (ribbon ? h * 0.18f : h * 0.30f);
                const float head = ground ? t.groundHead
                                          : (ribbon ? h * 0.88f
                                                    : (arched ? h * 0.82f
                                                              : h * 0.74f));
                radialQuad(a, c, 0.0f, y0, y0 + sill, t.wallTint,
                           MaterialSlot::ConcreteWall, u);
                radialQuad(a, c, 0.0f, y0 + head, y1, t.wallTint,
                           MaterialSlot::ConcreteWall, u);
                radialQuad(a, c, glassOff, y0 + sill, y0 + head, glassTint,
                           MaterialSlot::ReflectiveGlass, u);
                if (lod == LODLevel::LOD0) {
                    // Watertight reveals, only up close.
                    ringTop(a, c, glassOff, 0.0f, y0 + sill, t.wallTint,
                            MaterialSlot::ConcreteWall, u);
                    ringBottom(a, c, glassOff, 0.0f, y0 + head, t.wallTint,
                               MaterialSlot::ConcreteWall, u);
                    if (twin && !ground) {
                        float o[3] = {a.x + a.nx * (glassOff + 0.02f),
                                      y0 + sill,
                                      a.z + a.nz * (glassOff + 0.02f)};
                        const float right[3] = {0.0f, head - sill, 0.0f};
                        const float upv[3] = {c.x - a.x, 0.0f, c.z - a.z};
                        const float nn[3] = {a.nx, 0.0f, a.nz};
                        const float inv = 1.0f / std::max(Length3(upv), 1.0e-4f);
                        const float width = 0.055f;
                        const float upScaled[3] = {upv[0] * inv * width, 0.0f,
                                                   upv[2] * inv * width};
                        em.QuadN(o, right, upScaled, nn, nn, nn, nn, width,
                                 head - sill, t.trimTint,
                                 MaterialSlot::MetalTrim, u, y0 + sill, true);
                    }
                    if (arched && !ground) {
                        // Three shallow steps approximate the segmental
                        // lintel on the curved shell.
                        const float segLen =
                            arc[static_cast<std::size_t>(s + 1)] - u;
                        for (int k = 0; k < 3; ++k) {
                            const float frac =
                                (static_cast<float>(k) + 0.5f) / 3.0f;
                            const float a0 = 6.2831853f *
                                                 (static_cast<float>(s) + frac - 0.12f) /
                                                 static_cast<float>(seg) +
                                             t.curvePhase;
                            const float a1 = 6.2831853f *
                                                 (static_cast<float>(s) + frac + 0.12f) /
                                                 static_cast<float>(seg) +
                                             t.curvePhase;
                            const CurvePt pa = SampleCurve(t, a0);
                            const CurvePt pc = SampleCurve(t, a1);
                            const float lift =
                                0.22f * (1.0f - std::fabs(frac * 2.0f - 1.0f));
                            radialQuad(pa, pc, 0.03f,
                                       y0 + head + 0.02f + lift,
                                       y0 + head + 0.08f + lift,
                                       t.trimTint, MaterialSlot::MetalTrim,
                                       u + segLen * (frac - 0.12f));
                        }
                    }
                }
            }
        }

        // One thin shadow line every few floors (never a protruding slab on
        // every level) keeps a masonry tower articulated without pancaking it.
        if (!glassShell && lod == LODLevel::LOD0 && (f % 4) == 3) {
            const float by = y1 - 0.02f;
            for (int s = 0; s < seg; ++s) {
                const CurvePt& a = pts[static_cast<std::size_t>(s)];
                const CurvePt& c = pts[static_cast<std::size_t>(s + 1)];
                radialQuad(a, c, -0.015f, by - 0.02f, by + 0.03f,
                           t.trimTint, MaterialSlot::MetalTrim,
                           arc[static_cast<std::size_t>(s)]);
            }
        }

        // Continuous 0.18 m loggia rings. The dedicated soffit skin carries
        // radial recess depth in U and the tinted balustrade is split to glass.
        if (t.wrapBalcony && !ground &&
            (UsesDeepLoggias(b.params_.style) || (f % 2) == 1) &&
            lod != LODLevel::LOD2) {
            const float depth = t.wrapBalconyDepth;
            const float by0 = y0 + 0.02f;
            const float by1 = by0 + kLoggiaSlabThickness;
            const float railTop = y0 + 1.14f;
            for (int s = 0; s < seg; ++s) {
                if (balconyAt(f, s).type == CellType::Empty)
                    continue;
                const CurvePt& a = pts[static_cast<std::size_t>(s)];
                const CurvePt& c = pts[static_cast<std::size_t>(s + 1)];
                const float u = arc[static_cast<std::size_t>(s)];
                ringTop(a, c, 0.0f, depth, by1, t.wallTint,
                        MaterialSlot::ConcreteWall, u);
                ringBottom(a, c, 0.0f, depth, by0, t.wallTint,
                           MaterialSlot::ConcreteWall, u);
                if (UsesDeepLoggias(b.params_.style)) {
                    ringBottom(a, c, 0.0f, depth, by0 - 0.001f, t.wallTint,
                               MaterialSlot::LoggiaSoffit, u, true);
                }
                radialQuad(a, c, depth, by0, by1, t.wallTint,
                           MaterialSlot::ConcreteWall, u);
                float balGlass[3];
                Copy3(t.glassTint, balGlass);
                balGlass[0] += 0.05f;
                balGlass[1] += 0.08f;
                balGlass[2] += 0.10f;
                radialQuad(a, c, depth - 0.05f, by1, railTop, balGlass,
                           MaterialSlot::ReflectiveGlass, kRailingUvMarker);
            }
            if (lod == LODLevel::LOD0 && UsesDeepLoggias(b.params_.style)) {
                const float meanSegment = arc.back() / static_cast<float>(seg);
                const int stride = std::max(1, static_cast<int>(std::lround(
                    kLoggiaColumnSpacing / std::max(meanSegment, 0.1f))));
                for (int s = 0; s < seg; s += stride) {
                    if (balconyAt(f, s).type == CellType::Empty)
                        continue;
                    const CurvePt& cp = pts[static_cast<std::size_t>(s)];
                    const float px = cp.x + cp.nx * (depth - 0.175f);
                    const float pz = cp.z + cp.nz * (depth - 0.175f);
                    em.Box(px - 0.175f, by1, pz - 0.175f,
                           px + 0.175f, y1 + 0.02f, pz + 0.175f,
                           t.wallTint, MaterialSlot::ConcreteWall);
                }
            }
        }
    }

    // Full-height vertical mullions / structural fins. These are one tall quad
    // per stride instead of a box on every floor, so they cost almost nothing.
    if (lod != LODLevel::LOD2) {
        const int stride = (t.shape == TierShape::Cylinder ||
                            t.shape == TierShape::Oval)
                               ? 4
                               : 3;
        const float makeOff = glassShell ? 0.02f : 0.0f;
        const float topY = t.baseY + t.TotalHeight();
        for (int s = 0; s < seg; s += stride) {
            const CurvePt& a = pts[static_cast<std::size_t>(s)];
            const CurvePt& c = pts[static_cast<std::size_t>(s + 1)];
            float o[3] = {a.x + a.nx * (glassOff + makeOff), t.baseY,
                          a.z + a.nz * (glassOff + makeOff)};
            const float right[3] = {0.0f, topY - t.baseY, 0.0f};
            const float up[3] = {c.x - a.x, 0.0f, c.z - a.z};
            const float nn[3] = {a.nx, 0.0f, a.nz};
            const float inv = 1.0f / std::max(Length3(up), 1.0e-4f);
            const float width = 0.055f;
            const float upScaled[3] = {up[0] * inv * width, 0.0f,
                                       up[2] * inv * width};
            em.QuadN(o, right, upScaled, nn, nn, nn, nn, width,
                     topY - t.baseY, t.trimTint, MaterialSlot::MetalTrim,
                     arc[static_cast<std::size_t>(s)], t.baseY, true);
        }
    }

    EmitCurvedRoof(b, t, em, lod);
    if (lod == LODLevel::LOD0 && t.isGround)
        EmitInterior(b, t, em);
}

void Factory::EmitCurvedRoof(Building& b, const Tier& t, MeshEmitter& em,
                             LODLevel lod) {
    (void)b;
    int seg = t.radialSegments > 0 ? t.radialSegments : 48;
    if (lod == LODLevel::LOD1)
        seg = std::max(16, seg * 2 / 3);
    else if (lod == LODLevel::LOD2)
        seg = std::max(8, seg / 3);
    seg = std::clamp(seg, 8, 64);

    const float top = t.baseY + t.TotalHeight();
    const float up[3] = {0.0f, 1.0f, 0.0f};
    const CurvePt center = SampleCurve(t, 0.0f);
    const float cx = (t.x0 + t.x1) * 0.5f;
    const float cz = (t.z0 + t.z1) * 0.5f;
    (void)center;

    for (int s = 0; s < seg; ++s) {
        const CurvePt a = SampleCurve(
            t, 6.2831853f * static_cast<float>(s) / static_cast<float>(seg) +
                   t.curvePhase);
        const CurvePt c = SampleCurve(
            t, 6.2831853f * static_cast<float>(s + 1) /
                       static_cast<float>(seg) + t.curvePhase);
        const float pc[3] = {cx, top, cz};
        const float pa[3] = {a.x, top, a.z};
        const float pb[3] = {c.x, top, c.z};
        // centre, next, previous -> clockwise front face (+Y normal),
        // matching the winding convention used by Quad/QuadN.
        em.Tri(pc, pb, pa, up, up, up, cx, cz, c.x, c.z, a.x, a.z,
               t.wallTint, MaterialSlot::ConcreteWall);
    }

    // Parapet ring.
    const float ph = lod == LODLevel::LOD2 ? 0.35f : 0.68f;
    const float pt = 0.24f;
    for (int s = 0; s < seg; ++s) {
        const CurvePt a = SampleCurve(
            t, 6.2831853f * static_cast<float>(s) / static_cast<float>(seg) +
                   t.curvePhase);
        const CurvePt c = SampleCurve(
            t, 6.2831853f * static_cast<float>(s + 1) /
                       static_cast<float>(seg) + t.curvePhase);
        // Outer fascia.
        float o[3] = {a.x, top, a.z};
        const float right[3] = {0.0f, ph, 0.0f};
        const float upv[3] = {c.x - a.x, 0.0f, c.z - a.z};
        const float n0[3] = {a.nx, 0.0f, a.nz};
        const float n1[3] = {c.nx, 0.0f, c.nz};
        em.QuadN(o, right, upv, n0, n1, n1, n0, ph, Length3(upv),
                 t.wallTint, MaterialSlot::ConcreteWall);
        // Top cap of the parapet.
        float t0[3] = {a.x - a.nx * pt, top + ph, a.z - a.nz * pt};
        const float tr[3] = {c.x - a.x, 0.0f, c.z - a.z};
        const float tu[3] = {a.nx * pt, 0.0f, a.nz * pt};
        em.QuadN(t0, tr, tu, up, up, up, up, Length3(tr), pt, t.wallTint,
                 MaterialSlot::ConcreteWall);
        // Inner fascia.
        float io[3] = {a.x - a.nx * pt, top, a.z - a.nz * pt};
        const float in0[3] = {-a.nx, 0.0f, -a.nz};
        const float in1[3] = {-c.nx, 0.0f, -c.nz};
        // Swap right/up and remap the corner normals so the inward-facing
        // fascia is front-facing from inside the parapet (was back-face culled).
        em.QuadN(io, upv, right, in0, in0, in1, in1, Length3(upv), ph,
                 t.wallTint, MaterialSlot::ConcreteWall);
    }

    // Frameless glass crown / terrace ring above the concrete parapet. The
    // 4096 marker in U selects the plain reflective-glass path in the shader
    // (no parallax rooms inside a 0.85 m railing).
    const bool modernTower =
        b.params_.style == DistrictStyle::ModernBalconyHighRise;
    const bool crownTier = &t == &b.tiers_.back() && !t.isGround;
    const bool terraceTier = t.isGround && t.floors >= 2;
    if (modernTower && lod != LODLevel::LOD2 &&
        (crownTier || terraceTier)) {
        const float glassH = crownTier ? 0.85f : 0.75f;
        const float glassBase = top + ph + 0.02f;
        for (int s = 0; s < seg; ++s) {
            const CurvePt a = SampleCurve(
                t, 6.2831853f * static_cast<float>(s) /
                           static_cast<float>(seg) +
                       t.curvePhase);
            const CurvePt c = SampleCurve(
                t, 6.2831853f * static_cast<float>(s + 1) /
                           static_cast<float>(seg) +
                       t.curvePhase);
            const float o[3] = {a.x - a.nx * 0.10f, glassBase,
                                a.z - a.nz * 0.10f};
            const float right[3] = {0.0f, glassH, 0.0f};
            const float upv[3] = {c.x - a.x, 0.0f, c.z - a.z};
            const float n0[3] = {a.nx, 0.0f, a.nz};
            const float n1[3] = {c.nx, 0.0f, c.nz};
            const float len = Length3(upv);
            em.QuadN(o, right, upv, n0, n1, n1, n0, len, glassH,
                     t.glassTint, MaterialSlot::ReflectiveGlass, kRailingUvMarker,
                     glassBase, true);
            // Cap rail.
            const float ro[3] = {a.x - a.nx * 0.10f,
                                 glassBase + glassH - 0.04f,
                                 a.z - a.nz * 0.10f};
            const float rr[3] = {0.0f, 0.08f, 0.0f};
            em.QuadN(ro, rr, upv, n0, n1, n1, n0, len, 0.08f,
                     t.trimTint, MaterialSlot::MetalTrim, kRailingUvMarker,
                     glassBase + glassH - 0.04f, true);
        }
    }
}

void Factory::EmitFacadeDetailed(Building& b, const Tier& t, MeshEmitter& em,
                                 LODLevel lod) {
    const DistrictStyle style = b.params_.style;
    const float lengths[4] = {t.x1 - t.x0, t.z1 - t.z0, t.x1 - t.x0,
                              t.z1 - t.z0};

    for (int side = 0; side < 4; ++side) {
        float origin[3], dir[3], nrm[3], sideLength;
        SideBasis(t, side, origin, dir, nrm, sideLength);
        const int bays = t.bays[side];
        if (bays <= 0)
            continue;
        const FacadeGrid& grid = t.facade[side];
        const float bayWidth = sideLength / static_cast<float>(bays);
        // Multi-storey street podium: deep colonnade, a recessed lobby and a
        // strong terrace ledge where the tower steps back.
        const bool modernPodium =
            style == DistrictStyle::ModernBalconyHighRise && t.isGround &&
            t.floors >= 2;
        const float podiumTop = t.baseY + t.TotalHeight();

        // Street-level colonnade. Slender concrete piers stand just proud of
        // the recessed lobby glazing and run the full height of the podium,
        // capped by the deep terrace beam at the top. This is what gives the
        // tower its grounded, GTA-style base instead of a glass box sitting
        // straight on the pavement.
        if (modernPodium) {
            const float pierTop = podiumTop - 0.62f;
            const float pierProj = 0.55f;
            const float pierW =
                std::clamp(bayWidth * 0.14f, 0.34f, 0.62f);
            // BuildFacade puts the single entry in bay bays/2 of the front
            // side. Do not drop a pier into that opening.
            const float doorCentre =
                bayWidth * (static_cast<float>(bays / 2) + 0.5f);
            const int stride = bays >= 6 ? 2 : 1;
            for (int j = 0; j <= bays; j += stride) {
                const float along = bayWidth * static_cast<float>(j);
                if (side == 0 &&
                    std::fabs(along - doorCentre) < pierW * 0.5f + 1.4f)
                    continue;
                EmitSideBox(em, t, side, along - pierW * 0.5f,
                            along + pierW * 0.5f, 0.0f, pierProj, t.baseY,
                            pierTop, t.wallTint,
                            MaterialSlot::ConcreteWall);
                // Dark anodised capital at each podium floor line, so the
                // colonnade reads as storeys rather than one tall stilt.
                if (lod == LODLevel::LOD0) {
                    for (int pf = 1; pf < t.floors; ++pf) {
                        const float yy = t.FloorY(pf) - 0.10f;
                        EmitSideBox(em, t, side, along - pierW * 0.5f - 0.035f,
                                    along + pierW * 0.5f + 0.035f, 0.0f,
                                    pierProj + 0.035f, yy - 0.16f, yy,
                                    t.trimTint, MaterialSlot::MetalTrim);
                    }
                }
            }
        }

        auto wallQuad = [&](float alongStart, float width, float yb, float yt,
                            float outward, const float tint[3],
                            MaterialSlot slot, float uvMarker = 0.0f) {
            if (width <= 1.0e-3f || yt <= yb)
                return;
            float o[3];
            SidePoint(t, side, alongStart, yb, outward, o);
            const float r[3] = {dir[0] * width, 0.0f, dir[2] * width};
            const float u[3] = {0.0f, yt - yb, 0.0f};
            em.Quad(o, r, u, width, yt - yb, tint, slot,
                    alongStart + uvMarker, yb);
        };

        for (int f = 0; f < t.floors; ++f) {
            const float y0 = t.FloorY(f);
            const float h = t.FloorH(f);
            const float y1 = y0 + h;
            const bool ground = t.isGround && f == 0;

            for (int j = 0; j < bays; ++j) {
                const std::size_t idx =
                    static_cast<std::size_t>(f) * bays + j;
                const StructuralCell& panel = grid.panel[idx];
                if (panel.type == CellType::Empty)
                    continue;

                const float along = bayWidth * static_cast<float>(j);
                // Every pane is real tinted glass. The shader derives warm /
                // cool 3D rooms behind it via interior mapping, so a lit
                // window is never a flat emissive rectangle.
                float glassTint[3];
                if (panel.lightState > 0) {
                    LightColour(panel.lightState, glassTint);
                } else {
                    Copy3(t.glassTint, glassTint);
                }
                const MaterialSlot glassSlot = MaterialSlot::ReflectiveGlass;

                // Doorways and loading bays are genuine openings. They must
                // win over the "glass panel" classification, otherwise every
                // ground-floor shop door on a glass-fronted block is sealed
                // shut with a pane and the street is never walkable.
                if ((panel.flags & (kCellDoor | kCellLoadingBay)) == 0) {
                    // Watertight punched opening. Four exact wall pieces tile
                    // the bay with no gaps or overlaps; a 0.25 m deep reveal
                    // connects the facade plane to one continuous glass pane.
                    const bool fullGlass =
                        panel.type == CellType::GlassPanel;
                    const bool curtainTower =
                        fullGlass && !ground &&
                        t.surface == SurfaceStyle::GlassCurtain;
                    // Deep-loggia towers keep the glass core on the tier
                    // plane: the 1.8 m balcony slab protrudes past it, so the
                    // pane (slot 5) sits at the back of a real loggia cavity.
                    const bool loggia =
                        UsesDeepLoggias(style) && curtainTower &&
                        grid.balcony[idx].type != CellType::Empty;
                    if (curtainTower) {
                        // Sleek continuous curtain wall: one flush pane per
                        // bay per floor, no slab, no recess shadow canyon.
                        wallQuad(along, bayWidth, y0, y1,
                                 loggia ? 0.0f : -0.09f, glassTint,
                                 loggia ? MaterialSlot::LoggiaGlass : glassSlot);
                    } else {
                    const float margin = fullGlass
                        ? std::min(0.22f, bayWidth * 0.10f)
                        : bayWidth * 0.16f;
                    float sill = ground ? t.groundSill
                                        : (fullGlass ? 0.28f : h * 0.30f);
                    float head = ground ? t.groundHead
                                        : (fullGlass ? (h - 0.30f)
                                                     : (h * 0.80f));
                    sill = std::min(sill, h - 0.55f);
                    head = std::max(std::min(head, h - 0.06f), sill + 0.35f);
                    const float a0 = along + margin;
                    const float a1 = along + bayWidth - margin;
                    // Masonry punches windows 0.20 m into the wall; curtain
                    // glass sits in a shallow 0.25 m reveal (the fast path
                    // above keeps glass towers even closer to flush).
                    float glassOut =
                        (t.surface == SurfaceStyle::GlassCurtain) ? -0.25f
                                                                   : -0.20f;
                    // The lobby and shopfront glazing sits deep behind the
                    // colonnade, so the ground floor reads as real space.
                    if (ground && modernPodium)
                        glassOut = -0.55f;
                    const float depth = -glassOut;  // reveal depth, positive
                    const float openW = std::max(a1 - a0, 0.05f);
                    const float openH = std::max(head - sill, 0.05f);

                    // 1. Wall plane pieces; shared edges meet exactly.
                    if (sill > 0.001f)
                        wallQuad(along, bayWidth, y0, y0 + sill, 0.0f,
                                 t.wallTint, MaterialSlot::ConcreteWall);
                    if (y1 - (y0 + head) > 0.001f)
                        wallQuad(along, bayWidth, y0 + head, y1, 0.0f,
                                 t.wallTint, MaterialSlot::ConcreteWall);
                    if (margin > 0.001f) {
                        wallQuad(along, margin, y0 + sill, y0 + head, 0.0f,
                                 t.wallTint, MaterialSlot::ConcreteWall);
                        wallQuad(a1, margin, y0 + sill, y0 + head, 0.0f,
                                 t.wallTint, MaterialSlot::ConcreteWall);
                    }

                    // 2. Reveal surfaces, all facing into the opening.
                    {
                        float o[3];
                        SidePoint(t, side, a0, y0 + sill, glassOut, o);
                        const float r[3] = {nrm[0] * depth, 0.0f,
                                            nrm[2] * depth};
                        const float u[3] = {dir[0] * openW, 0.0f,
                                            dir[2] * openW};
                        em.Quad(o, r, u, depth, openW, t.wallTint,
                                MaterialSlot::ConcreteWall, a0, y0 + sill);
                    }
                    {
                        float o[3];
                        SidePoint(t, side, a0, y0 + head, glassOut, o);
                        const float r[3] = {dir[0] * openW, 0.0f,
                                            dir[2] * openW};
                        const float u[3] = {nrm[0] * depth, 0.0f,
                                            nrm[2] * depth};
                        em.Quad(o, r, u, openW, depth, t.wallTint,
                                MaterialSlot::ConcreteWall, a0, y0 + head);
                    }
                    {
                        float o[3];
                        SidePoint(t, side, a0, y0 + sill, glassOut, o);
                        const float r[3] = {-nrm[0] * depth, 0.0f,
                                            -nrm[2] * depth};
                        const float u[3] = {0.0f, openH, 0.0f};
                        em.Quad(o, r, u, depth, openH, t.wallTint,
                                MaterialSlot::ConcreteWall, a0, y0 + sill);
                    }
                    {
                        float o[3];
                        SidePoint(t, side, a1, y0 + sill, glassOut, o);
                        const float r[3] = {nrm[0] * depth, 0.0f,
                                            nrm[2] * depth};
                        const float u[3] = {0.0f, openH, 0.0f};
                        em.Quad(o, r, u, depth, openH, t.wallTint,
                                MaterialSlot::ConcreteWall, a0, y0 + sill);
                    }

                    // 3. Glass pane, slightly oversized so it tucks behind the
                    //    reveals and never leaves a seam.
                    wallQuad(a0 - 0.01f, openW + 0.02f, y0 + sill - 0.01f,
                             y0 + head + 0.01f, glassOut, glassTint, glassSlot);

                    if (lod == LODLevel::LOD0) {
                        // Slim protruding mullion frame; crisp 3D architecture,
                        // never an emissive strip.
                        const float trim = fullGlass ? 0.075f : 0.065f;
                        wallQuad(a0 - trim, trim, y0 + sill - trim,
                                 y0 + head + trim, 0.06f, t.trimTint,
                                 MaterialSlot::MetalTrim);
                        wallQuad(a1, trim, y0 + sill - trim,
                                 y0 + head + trim, 0.06f, t.trimTint,
                                 MaterialSlot::MetalTrim);
                        wallQuad(a0 - 0.01f, openW + 0.02f,
                                 y0 + sill - trim, y0 + sill, 0.06f,
                                 t.trimTint, MaterialSlot::MetalTrim);
                        wallQuad(a0 - 0.01f, openW + 0.02f, y0 + head,
                                 y0 + head + trim, 0.06f, t.trimTint,
                                 MaterialSlot::MetalTrim);
                        if (fullGlass &&
                            (style == DistrictStyle::ModernBalconyHighRise ||
                             (panel.flags & kCellWinTwin) != 0)) {
                            wallQuad((a0 + a1) * 0.5f - 0.03f, 0.06f,
                                     y0 + sill, y0 + head, 0.07f, t.trimTint,
                                     MaterialSlot::MetalTrim);
                        }
                    }
                    }  // curtain-wall fast path
                } else {
                    const float doorW = std::min(kDoorWidth, bayWidth * 0.72f);
                    const bool isDoor = (panel.flags & kCellDoor) != 0;
                    const bool isBay = (panel.flags & kCellLoadingBay) != 0;

                    if (isDoor) {
                        const float sideStrip = (bayWidth - doorW) * 0.5f;
                        const float doorH = 2.55f;
                        wallQuad(along, sideStrip, y0, y1, 0.0f, t.wallTint,
                                 MaterialSlot::ConcreteWall);
                        wallQuad(along + bayWidth - sideStrip, sideStrip, y0, y1,
                                 0.0f, t.wallTint, MaterialSlot::ConcreteWall);
                        wallQuad(along + sideStrip, doorW, y0 + doorH, y1, 0.0f,
                                 t.wallTint, MaterialSlot::ConcreteWall);
                        if (lod == LODLevel::LOD0) {
                            wallQuad(along + sideStrip, doorW, y0 + doorH,
                                     y0 + doorH + 0.12f, 0.05f, t.trimTint,
                                     MaterialSlot::MetalTrim);
                        }
                    } else if (isBay) {
                        const float openH = 3.2f;
                        wallQuad(along, bayWidth, y0 + openH, y1, 0.0f,
                                 t.wallTint, MaterialSlot::ConcreteWall);
                        wallQuad(along, 0.25f, y0, y0 + openH, 0.0f, t.trimTint,
                                 MaterialSlot::MetalTrim);
                        wallQuad(along + bayWidth - 0.25f, 0.25f, y0,
                                 y0 + openH, 0.0f, t.trimTint,
                                 MaterialSlot::MetalTrim);
                        wallQuad(along + 0.25f, bayWidth - 0.5f, y0,
                                 y0 + 0.18f, 0.0f, t.trimTint,
                                 MaterialSlot::MetalTrim);
                    } else {
                        // Window language picked in BuildFacade: plain, twin,
                        // ribbon or arched. All four keep the watertight wall
                        // tiling; only the sill/head and framing change, so
                        // the clockwise winding contract is untouched.
                        const bool twin = (panel.flags & kCellWinTwin) != 0;
                        const bool ribbon = (panel.flags & kCellWinRibbon) != 0;
                        const bool arched = (panel.flags & kCellWinArched) != 0;
                        const float sill = ground
                                               ? t.groundSill
                                               : (ribbon ? h * 0.18f : h * 0.30f);
                        const float head = ground
                                               ? t.groundHead
                                               : (ribbon ? h * 0.88f
                                                         : (arched ? h * 0.86f
                                                                   : h * 0.80f));
                        const float margin =
                            bayWidth * (ribbon ? 0.055f : 0.16f);
                        const float winW = bayWidth - margin * 2.0f;
                        const float winH = std::max(head - sill, 0.4f);

                        wallQuad(along, bayWidth, y0, y0 + sill, 0.0f,
                                 t.wallTint, MaterialSlot::ConcreteWall);
                        wallQuad(along, bayWidth, y0 + sill + winH, y1, 0.0f,
                                 t.wallTint, MaterialSlot::ConcreteWall);
                        wallQuad(along, margin, y0 + sill, y0 + sill + winH,
                                 0.0f, t.wallTint, MaterialSlot::ConcreteWall);
                        wallQuad(along + bayWidth - margin, margin, y0 + sill,
                                 y0 + sill + winH, 0.0f, t.wallTint,
                                 MaterialSlot::ConcreteWall);
                        if (twin && !ground) {
                            const float gap = 0.10f;
                            const float paneW = (winW - gap) * 0.5f;
                            wallQuad(along + margin, paneW, y0 + sill,
                                     y0 + sill + winH, -0.04f, glassTint,
                                     glassSlot);
                            wallQuad(along + margin + paneW + gap, paneW,
                                     y0 + sill, y0 + sill + winH, -0.04f,
                                     glassTint, glassSlot);
                        } else {
                            wallQuad(along + margin, winW, y0 + sill,
                                     y0 + sill + winH, -0.04f, glassTint,
                                     glassSlot);
                        }

                        if (lod == LODLevel::LOD0) {
                            const float trim = 0.065f;
                            wallQuad(along + margin - trim, winW + trim * 2.0f,
                                     y0 + sill - trim, y0 + sill, 0.05f,
                                     t.trimTint, MaterialSlot::MetalTrim);
                            wallQuad(along + margin - trim, winW + trim * 2.0f,
                                     y0 + sill + winH, y0 + sill + winH + trim,
                                     0.05f, t.trimTint,
                                     MaterialSlot::MetalTrim);
                            if (twin && !ground && winW > 0.4f) {
                                wallQuad(along + margin + (winW - 0.10f) * 0.5f,
                                         0.10f, y0 + sill, y0 + sill + winH,
                                         0.06f, t.trimTint,
                                         MaterialSlot::MetalTrim);
                            }
                            if (arched && !ground && winW > 0.5f) {
                                // Five short segments approximate a shallow
                                // segmental lintel above the punched pane.
                                const float segW = winW / 5.0f;
                                for (int s = 0; s < 5; ++s) {
                                    const float u =
                                        (static_cast<float>(s) + 0.5f) / 5.0f;
                                    const float lift =
                                        0.26f * (1.0f - std::fabs(u * 2.0f - 1.0f));
                                    wallQuad(along + margin + segW * s,
                                             segW - 0.02f,
                                             y0 + head + 0.02f + lift,
                                             y0 + head + 0.08f + lift, 0.07f,
                                             t.trimTint, MaterialSlot::MetalTrim);
                                }
                            }
                        }
                    }
                }

                // No protruding spandrel box: the shader draws the floor band
                // and masonry windows already have recessed reveals.
            }

            // Continuous balcony bands. Adjacent balcony cells on this floor
            // merge into one cantilevered slab with a single glass balustrade,
            // so duplex/triplex towers read as clean ribbons instead of a
            // string of isolated per-bay pancakes.
            if (lod != LODLevel::LOD2) {
                for (int runStart = 0; runStart < bays;) {
                    const StructuralCell& first = grid.balcony[
                        static_cast<std::size_t>(f) * bays + runStart];
                    if (first.type == CellType::Empty) {
                        ++runStart;
                        continue;
                    }
                    const bool fireEscape =
                        (first.flags & kCellFireEscape) != 0;
                    int runEnd = runStart;
                    while (runEnd + 1 < bays) {
                        const StructuralCell& next = grid.balcony[
                            static_cast<std::size_t>(f) * bays + runEnd + 1];
                        if (next.type == CellType::Empty)
                            break;
                        if (((next.flags & kCellFireEscape) != 0) !=
                            fireEscape)
                            break;
                        ++runEnd;
                    }

                    const float startAlong =
                        bayWidth * static_cast<float>(runStart);
                    const float endAlong =
                        bayWidth * static_cast<float>(runEnd + 1);
                    const float runWidth = endAlong - startAlong;
                    const float depth = t.balconyDepth;

                    if (fireEscape) {
                        // Individual metal landings with slim rails.
                        const float width = bayWidth * 0.92f;
                        for (int j = runStart; j <= runEnd; ++j) {
                            const float start =
                                bayWidth * static_cast<float>(j) +
                                (bayWidth - width) * 0.5f;
                            EmitSideBox(em, t, side, start, start + width,
                                        0.0f, depth, y0 + 0.02f, y0 + 0.08f,
                                        t.wallTint,
                                        MaterialSlot::ConcreteWall);
                            EmitSideBox(em, t, side, start, start + width,
                                        depth - 0.06f, depth, y0 + 0.08f,
                                        y0 + 1.02f, t.trimTint,
                                        MaterialSlot::MetalTrim);
                            EmitSideBox(em, t, side, start, start + width,
                                        0.0f, 0.05f, y0 + 1.02f, y0 + 1.06f,
                                        t.trimTint,
                                        MaterialSlot::MetalTrim);
                        }
                    } else {
                        // 0.18 m cantilevered slab edge, then a full-width
                        // frameless reflective-glass balustrade.
                        const float slabTop = y0 + 0.20f;
                        const float railTop = y0 + 1.14f;
                        EmitSideBox(em, t, side, startAlong, endAlong, 0.0f,
                                    depth, y0 + 0.02f, slabTop, t.wallTint,
                                    MaterialSlot::ConcreteWall);

                        if (UsesDeepLoggias(style)) {
                            // Loggia soffit: the slab underside carries the
                            // recess depth in UV.x (0 at the outer lip,
                            // 1.8 m at the inner glass wall) so the shader can
                            // ramp its analytical crevice AO. Dropped 1 mm
                            // below the slab box face to avoid z-fighting.
                            const float soffitY = y0 + 0.019f;
                            float so[3];
                            SidePoint(t, side, startAlong, soffitY, 0.0f, so);
                            const float sRight[3] = {nrm[0] * depth, 0.0f,
                                                      nrm[2] * depth};
                            const float sUp[3] = {-dir[0] * runWidth, 0.0f,
                                                  -dir[2] * runWidth};
                            em.Quad(so, sRight, sUp, -depth, 0.0f, t.wallTint,
                                    MaterialSlot::LoggiaSoffit, depth, soffitY);
                            // Perimeter columns 0.35 m every 5 m at the lip.
                            const int cols = std::max(
                                1, static_cast<int>(std::lround(
                                       runWidth / kLoggiaColumnSpacing)));
                            for (int c = 0; c <= cols; ++c) {
                                const float colAlong =
                                    startAlong +
                                    runWidth * static_cast<float>(c) /
                                        static_cast<float>(cols);
                                EmitSideBox(em, t, side,
                                            colAlong - kLoggiaColumnSize * 0.5f,
                                            colAlong + kLoggiaColumnSize * 0.5f,
                                            depth - kLoggiaColumnSize, depth,
                                            y0 + 0.02f, railTop, t.wallTint,
                                            MaterialSlot::ConcreteWall);
                            }
                        }

                        float balGlass[3];
                        Copy3(t.glassTint, balGlass);
                        balGlass[0] += 0.05f;
                        balGlass[1] += 0.08f;
                        balGlass[2] += 0.10f;
                        wallQuad(startAlong + 0.02f, runWidth - 0.04f,
                                 slabTop, railTop, depth - 0.07f, balGlass,
                                 MaterialSlot::ReflectiveGlass, kRailingUvMarker);

                        // Return panels close the balcony at both ends, so a
                        // run still reads as a solid tray from an angle.
                        const float retH = railTop - slabTop;
                        {
                            float ro[3];
                            SidePoint(t, side, startAlong, slabTop, 0.0f, ro);
                            const float rr[3] = {nrm[0] * depth, 0.0f,
                                                 nrm[2] * depth};
                            const float ru[3] = {0.0f, retH, 0.0f};
                            em.Quad(ro, rr, ru, depth, retH, balGlass,
                                    MaterialSlot::ReflectiveGlass, kRailingUvMarker,
                                    slabTop);
                        }
                        {
                            float ro[3];
                            SidePoint(t, side, endAlong, slabTop, 0.0f, ro);
                            const float rr[3] = {-nrm[0] * depth, 0.0f,
                                                 -nrm[2] * depth};
                            const float ru[3] = {0.0f, retH, 0.0f};
                            em.Quad(ro, rr, ru, depth, retH, balGlass,
                                    MaterialSlot::ReflectiveGlass, kRailingUvMarker,
                                    slabTop);
                        }

                        // Slim anodised handrail and regular posts.
                        EmitSideBox(em, t, side, startAlong, endAlong,
                                    depth - 0.10f, depth - 0.02f, railTop,
                                    railTop + 0.05f, t.trimTint,
                                    MaterialSlot::MetalTrim);
                        const int posts = std::max(
                            1, static_cast<int>(
                                   std::lround(runWidth / 2.4f)));
                        for (int p = 0; p <= posts; ++p) {
                            const float postAlong =
                                startAlong +
                                runWidth * static_cast<float>(p) /
                                    static_cast<float>(
                                        std::max(posts, 1));
                            EmitSideBox(em, t, side, postAlong - 0.035f,
                                        postAlong + 0.035f, depth - 0.10f,
                                        depth - 0.02f, slabTop, railTop,
                                        t.trimTint,
                                        MaterialSlot::MetalTrim);
                        }
                    }
                    runStart = runEnd + 1;
                }
            }

            // Full-height vertical mullions / fins on glass curtain tiers,
            // drawn once per tier instead of a box on every floor.
            if (lod == LODLevel::LOD0 &&
                t.surface == SurfaceStyle::GlassCurtain) {
                const float top = t.baseY + t.TotalHeight();
                for (int j = 0; j <= bays; j += 2) {
                    const float along = bayWidth * static_cast<float>(j);
                    wallQuad(along - 0.03f, 0.06f, t.baseY, top, 0.05f,
                             t.trimTint, MaterialSlot::MetalTrim);
                }
            }
        }

        // Cornice band (structural overhang only, never an emissive strip).
        if (t.cornice && lod == LODLevel::LOD0) {
            const float top = t.baseY + t.TotalHeight();
            EmitSideBox(em, t, side, -0.35f, sideLength + 0.35f, 0.0f, 0.40f,
                        top - 0.55f, top - 0.10f, t.wallTint,
                        MaterialSlot::ConcreteWall);

            // Art-deco / classical dentil course: small projecting blocks
            // under the cornice plus a continuous shadow reveal. Pure metal
            // trim, so it never reads as a glowing edge strip.
            if (style == DistrictStyle::MiamiArtDeco ||
                style == DistrictStyle::ArtNouveau ||
                style == DistrictStyle::SteppedCivicCenter ||
                style == DistrictStyle::DowntownLimestoneBlock ||
                style == DistrictStyle::MidtownShopBlock) {
                EmitSideBox(em, t, side, -0.35f, sideLength + 0.35f, 0.0f,
                            0.42f, top - 0.82f, top - 0.76f, t.trimTint,
                            MaterialSlot::MetalTrim);
                const int dentils =
                    std::max(2, static_cast<int>(sideLength / 1.25f));
                for (int d = 0; d < dentils; ++d) {
                    const float along =
                        sideLength * (static_cast<float>(d) + 0.5f) /
                        static_cast<float>(dentils);
                    EmitSideBox(em, t, side, along - 0.16f, along + 0.16f,
                                0.40f, 0.52f, top - 0.78f, top - 0.56f,
                                t.trimTint, MaterialSlot::MetalTrim);
                }
            }
        }

        // Ground-tier storefront awnings & stoop (LOD0 only).
        if (t.isGround && lod == LODLevel::LOD0 && side == 0) {
            // Awnings: slanted canvas over each shop bay.
            if (t.awnings) {
                const float awningY = t.groundHead + 0.15f;
                const float awningProj = 1.35f;
                const float awningDrop = 0.45f;
                for (int j = 0; j < bays; ++j) {
                    const std::size_t idx =
                        static_cast<std::size_t>(0) * bays + j; // ground floor
                    const StructuralCell& panel = grid.panel[idx];
                    if (panel.type != CellType::GlassPanel ||
                        (panel.flags & kCellDoor) != 0)
                        continue; // skip doorway bay
                    const float along = bayWidth * static_cast<float>(j);
                    const float margin = bayWidth * 0.08f;
                    // Valance front face.
                    wallQuad(along + margin, bayWidth - margin * 2.0f,
                             awningY, awningY + awningDrop, awningProj,
                             t.awningTint, MaterialSlot::ConcreteWall);
                    // Top face (slanted back to wall).
                    {
                        float o[3];
                        SidePoint(t, side, along + margin, awningY, awningProj, o);
                        const float r[3] = {dir[0] * (bayWidth - margin * 2.0f), 0.0f,
                                            dir[2] * (bayWidth - margin * 2.0f)};
                        const float u[3] = {0.0f, 0.0f, -awningProj};
                        em.Quad(o, r, u, bayWidth - margin * 2.0f, awningProj,
                                t.awningTint, MaterialSlot::ConcreteWall,
                                along + margin, awningY);
                    }
                    // Side returns.
                    float oL[3], oR[3];
                    SidePoint(t, side, along + margin, awningY, 0.0f, oL);
                    SidePoint(t, side, along + margin, awningY, awningProj, oR);
                    const float rSide[3] = {0.0f, awningDrop, 0.0f};
                    const float uSide[3] = {nrm[0] * awningProj, 0.0f,
                                            nrm[2] * awningProj};
                    em.Quad(oL, rSide, uSide, awningDrop, awningProj,
                            t.awningTint, MaterialSlot::ConcreteWall);
                    SidePoint(t, side, along + bayWidth - margin, awningY, 0.0f, oL);
                    SidePoint(t, side, along + bayWidth - margin, awningY, awningProj, oR);
                    const float uSideR[3] = {-nrm[0] * awningProj, 0.0f,
                                             -nrm[2] * awningProj};
                    em.Quad(oL, rSide, uSideR, awningDrop, awningProj,
                            t.awningTint, MaterialSlot::ConcreteWall);
                }
            }
            // Stoop: entrance steps + small canopy over the door.
            if (t.stoop) {
                const int doorBay = bays / 2;
                const float along = bayWidth * static_cast<float>(doorBay);
                const float doorW = std::min(kDoorWidth, bayWidth * 0.72f);
                const float sideStrip = (bayWidth - doorW) * 0.5f;
                const float stepDepth = 1.2f;
                const float stepH = 0.22f;
                const int numSteps = 3;
                for (int s = 0; s < numSteps; ++s) {
                    const float yStep = t.baseY + static_cast<float>(s) * stepH;
                    const float proj = stepDepth - static_cast<float>(s) * 0.15f;
                    wallQuad(along + sideStrip, doorW, yStep, yStep + stepH,
                             proj, t.wallTint, MaterialSlot::ConcreteWall);
                }
                // Canopy over the door.
                const float canopyY = t.baseY + numSteps * stepH + 0.15f;
                const float canopyProj = 0.9f;
                const float canopyThick = 0.10f;
                wallQuad(along + sideStrip, doorW, canopyY, canopyY + canopyThick,
                         canopyProj, t.trimTint, MaterialSlot::ConcreteWall);
                // Canopy fascia.
                float o[3];
                SidePoint(t, side, along + sideStrip, canopyY, canopyProj, o);
                const float r[3] = {dir[0] * doorW, 0.0f, dir[2] * doorW};
                const float u[3] = {0.0f, canopyThick, 0.0f};
                em.Quad(o, r, u, doorW, canopyThick, t.trimTint,
                        MaterialSlot::MetalTrim);
            }
        }
    }
}

// -----------------------------------------------------------------------------
//  Downtown Miami archetype accents: white pilaster ribs, the terracotta /
//  bronze cantilevered crown cap on top-floor columns, curved-sail corner
//  piers and the red/white communications spire. LOD-gated so distant
//  towers stay cheap (LOD2 gets nothing here).
// -----------------------------------------------------------------------------
void Factory::EmitDowntownArchitecture(Building& b, MeshEmitter& em,
                                        LODLevel lod) {
    const DistrictStyle style = b.params_.style;
    if (!IsDowntownStyle(style) || b.tiers_.empty())
        return;

    const float white[3]      = {0.90f, 0.91f, 0.93f};
    const float offWhite[3]   = {0.86f, 0.85f, 0.80f};
    const float terracotta[3] = {0.62f, 0.34f, 0.24f};
    const float bronze[3]     = {0.42f, 0.30f, 0.20f};
    const float red[3]        = {0.72f, 0.12f, 0.10f};
    const float pool[3]       = {0.055f, 0.56f, 0.67f};
    const float planter[3]    = {0.12f, 0.24f, 0.16f};
    const float glassRail[3]  = {0.24f, 0.58f, 0.66f};
    const float pentGlass[3]  = {0.20f, 0.31f, 0.34f};
    const float helipadLight[3] = {0.95f, 0.26f, 0.08f};

    for (const Tier& t : b.tiers_) {
        if (t.isGround)
            continue;
        const float top = t.baseY + t.TotalHeight();
        const bool topTier = &t == &b.tiers_.back();

        // Podium terrace between the broad 2-4 floor base and the tower
        // shaft: recessed turquoise pool, planted perimeter beds, and a
        // continuous glass balustrade. All geometry sits on the real tier
        // roof and is emitted only at LOD0 (small budget cost, silhouette
        // and colour payoff at street level).
        const bool podiumDeck = t.baseY > 0.1f &&
            (style == DistrictStyle::DowntownWhiteRibbedPodium ||
             style == DistrictStyle::DowntownDiagonalSlopedGlass ||
             style == DistrictStyle::DowntownCantileveredCrown ||
             style == DistrictStyle::DowntownCurvedSail) &&
            !t.isGround && lod == LODLevel::LOD0;
        if (podiumDeck) {
            const float deckY = t.baseY - 0.025f;
            const float insetX = std::max(1.8f, (t.x1 - t.x0) * 0.10f);
            const float insetZ = std::max(1.8f, (t.z1 - t.z0) * 0.10f);
            const float poolW = std::max(3.0f, (t.x1 - t.x0) * 0.28f);
            const float poolD = std::max(2.5f, (t.z1 - t.z0) * 0.22f);
            const float cx = (t.x0 + t.x1) * 0.5f;
            const float cz = (t.z0 + t.z1) * 0.5f;
            em.Box(cx - poolW * 0.5f, deckY, cz - poolD * 0.5f,
                   cx + poolW * 0.5f, deckY + 0.08f, cz + poolD * 0.5f,
                   pool, MaterialSlot::ReflectiveGlass);
            // Raised planter beds at the four podium corners.
            const float planW = std::max(1.4f, (t.x1 - t.x0) * 0.10f);
            const float planD = std::max(1.4f, (t.z1 - t.z0) * 0.10f);
            for (int sx : {-1, 1}) for (int sz : {-1, 1}) {
                const float px = sx < 0 ? t.x0 + insetX : t.x1 - insetX;
                const float pz = sz < 0 ? t.z0 + insetZ : t.z1 - insetZ;
                em.Box(px - planW * 0.5f, deckY, pz - planD * 0.5f,
                       px + planW * 0.5f, deckY + 0.48f, pz + planD * 0.5f,
                       planter, MaterialSlot::ConcreteWall);
            }
            // Glass perimeter guardrail, split into four straight runs.
            const float railBase = deckY + 0.02f;
            const float railTop = deckY + 1.10f;
            em.Box(t.x0 + 0.35f, railBase, t.z0 + 0.18f,
                   t.x1 - 0.35f, railTop, t.z0 + 0.30f,
                   glassRail, MaterialSlot::ReflectiveGlass);
            em.Box(t.x0 + 0.35f, railBase, t.z1 - 0.30f,
                   t.x1 - 0.35f, railTop, t.z1 - 0.18f,
                   glassRail, MaterialSlot::ReflectiveGlass);
            em.Box(t.x0 + 0.18f, railBase, t.z0 + 0.35f,
                   t.x0 + 0.30f, railTop, t.z1 - 0.35f,
                   glassRail, MaterialSlot::ReflectiveGlass);
            em.Box(t.x1 - 0.30f, railBase, t.z0 + 0.35f,
                   t.x1 - 0.18f, railTop, t.z1 - 0.35f,
                   glassRail, MaterialSlot::ReflectiveGlass);
        }

        // Rooftop plant: a compact glass mechanical penthouse on the crown;
        // a circular-style helipad ring and four corner lights make the
        // highest roof readable without a heavyweight prop asset.
        if (topTier && lod == LODLevel::LOD0 && !t.IsCurved() &&
            style != DistrictStyle::DowntownLimestoneBlock) {
            const float roofW = t.x1 - t.x0;
            const float roofD = t.z1 - t.z0;
            const float pentW = std::min(roofW * 0.36f, 11.0f);
            const float pentD = std::min(roofD * 0.32f, 9.0f);
            const float cx = (t.x0 + t.x1) * 0.5f;
            const float cz = (t.z0 + t.z1) * 0.5f;
            const float pentH = 2.1f;
            em.Box(cx - pentW * 0.5f, top, cz - pentD * 0.5f,
                   cx + pentW * 0.5f, top + pentH, cz + pentD * 0.5f,
                   pentGlass, MaterialSlot::ReflectiveGlass);
            const float padRadius = std::min(roofW, roofD) * 0.18f;
            const float hx = t.x1 - padRadius - 2.0f;
            const float hz = t.z1 - padRadius - 2.0f;
            for (int seg = 0; seg < 32; ++seg) {
                const float a0 = 6.2831853f * seg / 32.0f;
                const float a1 = 6.2831853f * (seg + 1) / 32.0f;
                const float inner = padRadius * 0.82f;
                const float outer = padRadius;
                const float x0 = hx + std::cos(a0) * inner;
                const float z0 = hz + std::sin(a0) * inner;
                const float x1 = hx + std::cos(a0) * outer;
                const float z1 = hz + std::sin(a0) * outer;
                const float x2 = hx + std::cos(a1) * inner;
                const float z2 = hz + std::sin(a1) * inner;
                const float x3 = hx + std::cos(a1) * outer;
                const float z3 = hz + std::sin(a1) * outer;
                em.Box(std::min({x0,x1,x2,x3}), top + 0.03f,
                       std::min({z0,z1,z2,z3}),
                       std::max({x0,x1,x2,x3}), top + 0.08f,
                       std::max({z0,z1,z2,z3}), white,
                       MaterialSlot::MetalTrim);
            }
            for (int k = 0; k < 4; ++k) {
                const float lx = (k & 1) ? t.x1 - 1.0f : t.x0 + 1.0f;
                const float lz = (k & 2) ? t.z1 - 1.0f : t.z0 + 1.0f;
                em.Box(lx - 0.12f, top, lz - 0.12f,
                       lx + 0.12f, top + 0.35f, lz + 0.12f,
                       helipadLight, MaterialSlot::EmissiveLit);
            }
        }

        if (style == DistrictStyle::DowntownWhiteRibbedPodium &&
            lod != LODLevel::LOD2 && !t.IsCurved()) {
            // Dense vertical white pilasters on every bay line, full tier
            // height: the ribbed white podium-tower skin framing the dark
            // glass core.
            for (int side = 0; side < 4; ++side) {
                float origin[3], dir[3], nrm[3], sideLength;
                SideBasis(t, side, origin, dir, nrm, sideLength);
                const int bays = std::max(1, t.bays[side]);
                for (int j = 0; j <= bays; ++j) {
                    const float along =
                        sideLength * static_cast<float>(j) /
                        static_cast<float>(bays);
                    float o[3];
                    SidePoint(t, side, along - 0.06f, t.baseY, 0.10f, o);
                    const float r[3] = {dir[0] * 0.12f, 0.0f,
                                        dir[2] * 0.12f};
                    const float u[3] = {0.0f, top - t.baseY, 0.0f};
                    em.Quad(o, r, u, 0.12f, top - t.baseY, white,
                            MaterialSlot::ConcreteWall, along, t.baseY);
                }
            }
        }

        if (style == DistrictStyle::DowntownCurvedSail && t.IsCurved() &&
            lod != LODLevel::LOD2) {
            // Off-white corner piers framing the curved sail glass.
            for (int k = 0; k < 4; ++k) {
                const float ang = 0.78539816f +
                                  static_cast<float>(k) * 1.57079633f +
                                  t.curvePhase;
                const CurvePt cp = SampleCurve(t, ang);
                em.Box(cp.x - 0.30f, t.baseY, cp.z - 0.30f,
                       cp.x + 0.30f, top, cp.z + 0.30f, offWhite,
                       MaterialSlot::ConcreteWall);
            }
        }

        if (style == DistrictStyle::DowntownCantileveredCrown && topTier &&
            !t.IsCurved()) {
            // Overhanging flat terracotta/bronze roof cap carried on
            // top-floor perimeter columns.
            const float over = 1.7f;
            const float capBot = top - 0.65f;
            const float colBot = top - t.floorHeight;
            em.Box(t.x0 - over, capBot, t.z0 - over,
                   t.x1 + over, capBot + 0.55f, t.z1 + over,
                   terracotta, MaterialSlot::ConcreteWall);
            const float cx[4] = {t.x0, t.x1, t.x0, t.x1};
            const float cz[4] = {t.z0, t.z0, t.z1, t.z1};
            for (int k = 0; k < 4; ++k)
                em.Box(cx[k] - 0.25f, colBot, cz[k] - 0.25f,
                       cx[k] + 0.25f, capBot, cz[k] + 0.25f,
                       bronze, MaterialSlot::ConcreteWall);
            const float mx = (t.x0 + t.x1) * 0.5f;
            const float mz = (t.z0 + t.z1) * 0.5f;
            em.Box(mx - 0.25f, colBot, t.z0 - 0.25f,
                   mx + 0.25f, capBot, t.z0 + 0.25f, bronze,
                   MaterialSlot::ConcreteWall);
            em.Box(mx - 0.25f, colBot, t.z1 - 0.25f,
                   mx + 0.25f, capBot, t.z1 + 0.25f, bronze,
                   MaterialSlot::ConcreteWall);
            em.Box(t.x0 - 0.25f, colBot, mz - 0.25f,
                   t.x0 + 0.25f, capBot, mz + 0.25f, bronze,
                   MaterialSlot::ConcreteWall);
            em.Box(t.x1 - 0.25f, colBot, mz - 0.25f,
                   t.x1 + 0.25f, capBot, mz + 0.25f, bronze,
                   MaterialSlot::ConcreteWall);
        }

        if (style == DistrictStyle::DowntownWhiteRibbedPodium && topTier) {
            // Tall red/white communications spire.
            const float cx = (t.x0 + t.x1) * 0.5f;
            const float cz = (t.z0 + t.z1) * 0.5f;
            const float h = 15.0f;
            em.Box(cx - 0.30f, top, cz - 0.30f,
                   cx + 0.30f, top + h, cz + 0.30f, white,
                   MaterialSlot::MetalTrim);
            for (int i = 0; i < 3; ++i) {
                const float y0 = top + h * (0.15f + 0.28f * i);
                em.Box(cx - 0.37f, y0, cz - 0.37f,
                       cx + 0.37f, y0 + 0.55f, cz + 0.37f, red,
                       MaterialSlot::MetalTrim);
            }
            em.Box(cx - 0.10f, top + h, cz - 0.10f,
                   cx + 0.10f, top + h + 3.5f, cz + 0.10f, red,
                   MaterialSlot::EmissiveLit);
        }
    }
}

}  // namespace detail

namespace detail {

void Factory::EmitFacadeCoarse(Building& b, const Tier& t, MeshEmitter& em,
                               LODLevel lod) {
    (void)lod;
    const float lengths[4] = {t.x1 - t.x0, t.z1 - t.z0, t.x1 - t.x0,
                              t.z1 - t.z0};
    for (int side = 0; side < 4; ++side) {
        float origin[3], dir[3], nrm[3], sideLength;
        SideBasis(t, side, origin, dir, nrm, sideLength);
        const int bays = t.bays[side];
        if (bays <= 0)
            continue;
        const FacadeGrid& grid = t.facade[side];
        const float bayWidth = sideLength / static_cast<float>(bays);

        for (int f = 0; f < t.floors; ++f) {
            bool floorAlive = false;
            int glassCount = 0;
            int aliveCount = 0;
            int litState = 0;
            for (int j = 0; j < bays; ++j) {
                const StructuralCell& panel =
                    grid.panel[static_cast<std::size_t>(f) * bays + j];
                if (panel.type == CellType::Empty)
                    continue;
                floorAlive = true;
                ++aliveCount;
                if (panel.type == CellType::GlassPanel) {
                    ++glassCount;
                    if (litState == 0)
                        litState = panel.lightState;
                }
            }
            if (!floorAlive)
                continue;

            const float y0 = t.FloorY(f);
            const float y1 = y0 + t.FloorH(f);
            float o[3];
            SidePoint(t, side, 0.0f, y0, 0.0f, o);
            const float r[3] = {dir[0] * sideLength, 0.0f, dir[2] * sideLength};
            const float u[3] = {0.0f, y1 - y0, 0.0f};
            em.Quad(o, r, u, sideLength, y1 - y0, t.wallTint,
                    MaterialSlot::ConcreteWall, 0.0f, y0);

            // Coarse LODs are seen from far away, so one glass ribbon per
            // floor is enough. It must sit IN FRONT of the concrete wall:
            // the old code buried it 2 cm inside, turning every distant tower
            // into a windowless grey box.
            float glass[3];
            if (litState > 0)
                LightColour(static_cast<uint8_t>(litState), glass);
            else
                Copy3(t.glassTint, glass);
            const bool ribbon = glassCount * 2 >= aliveCount;
            const float wy0 = y0 + (y1 - y0) * (ribbon ? 0.18f : 0.32f);
            const float wy1 = y0 + (y1 - y0) * (ribbon ? 0.88f : 0.78f);
            float go[3];
            SidePoint(t, side, 0.0f, wy0, 0.035f, go);
            const float gu[3] = {0.0f, wy1 - wy0, 0.0f};
            em.Quad(go, r, gu, sideLength, wy1 - wy0, glass,
                    MaterialSlot::ReflectiveGlass, 0.0f, wy0);
            (void)bayWidth;
        }
    }
}

void Factory::EmitRoof(Building& b, const Tier& t, MeshEmitter& em,
                       LODLevel lod) {
    const float top = t.baseY + t.TotalHeight();
    const float w = t.x1 - t.x0;
    const float d = t.z1 - t.z0;
    if (w <= 0.01f || d <= 0.01f)
        return;

    if (t.roof == RoofType::Gable) {
        const float zc = (t.z0 + t.z1) * 0.5f;
        const float over = t.roofOverhang;
        const float rise = t.roofRise;
        const float x0 = t.x0 - over;
        const float x1 = t.x1 + over;
        const float z0 = t.z0 - over;
        const float z1 = t.z1 + over;

        const float leftO[3] = {x0, top, z0};
        const float leftR[3] = {x1 - x0, 0.0f, 0.0f};
        const float leftU[3] = {0.0f, rise, zc - z0};
        em.Quad(leftO, leftR, leftU, x1 - x0, Length3(leftU), t.wallTint,
                MaterialSlot::ConcreteWall);

        const float rightO[3] = {x1, top + rise, zc};
        const float rightR[3] = {-(x1 - x0), 0.0f, 0.0f};
        const float rightU[3] = {0.0f, -rise, z1 - zc};
        em.Quad(rightO, rightR, rightU, x1 - x0, Length3(rightU), t.wallTint,
                MaterialSlot::ConcreteWall);

        // Ridge cap.
        em.Box(x0, top + rise - 0.10f, zc - 0.18f, x1, top + rise + 0.10f,
               zc + 0.18f, t.trimTint, MaterialSlot::MetalTrim);
        return;
    }

    if (t.roof == RoofType::Shed) {
        const float over = t.roofOverhang;
        const float rise = t.roofRise;
        const float x0 = t.x0 - over;
        const float x1 = t.x1 + over;
        const float z0 = t.z0 - over;
        const float z1 = t.z1 + over;
        if (t.roofSide == 2) {
            const float o[3] = {x0, top, z1};
            const float r[3] = {x1 - x0, 0.0f, 0.0f};
            const float u[3] = {0.0f, rise, -(z1 - z0)};
            em.Quad(o, r, u, x1 - x0, Length3(u), t.wallTint,
                    MaterialSlot::ConcreteWall);
        } else {
            const float o[3] = {x0, top, z0};
            const float r[3] = {x1 - x0, 0.0f, 0.0f};
            const float u[3] = {0.0f, rise, (z1 - z0)};
            em.Quad(o, r, u, x1 - x0, Length3(u), t.wallTint,
                    MaterialSlot::ConcreteWall);
        }
        return;
    }

    // Flat roof cap.
    const float o[3] = {t.x0, top, t.z1};
    const float r[3] = {w, 0.0f, 0.0f};
    const float u[3] = {0.0f, 0.0f, -d};
    em.Quad(o, r, u, w, d, t.wallTint, MaterialSlot::ConcreteWall, 0.0f, 0.0f);

    // Parapet.
    const float ph = (lod == LODLevel::LOD2) ? 0.35f : 0.65f;
    const float pt = 0.26f;
    em.Box(t.x0, top, t.z0, t.x1, top + ph, t.z0 + pt, t.wallTint,
           MaterialSlot::ConcreteWall);
    em.Box(t.x0, top, t.z1 - pt, t.x1, top + ph, t.z1, t.wallTint,
           MaterialSlot::ConcreteWall);
    em.Box(t.x0, top, t.z0, t.x0 + pt, top + ph, t.z1, t.wallTint,
           MaterialSlot::ConcreteWall);
    em.Box(t.x1 - pt, top, t.z0, t.x1, top + ph, t.z1, t.wallTint,
           MaterialSlot::ConcreteWall);

    if (t.cornice && lod == LODLevel::LOD0) {
        em.Box(t.x0 - 0.35f, top - 0.55f, t.z0 - 0.35f, t.x1 + 0.35f,
               top - 0.08f, t.z1 + 0.35f, t.wallTint,
               MaterialSlot::ConcreteWall);
    }

    // Frameless glass crown / terrace balustrade. Slot 1 quads carry the
    // 4096 marker in U, which the building shader recognises as a plain
    // reflective glass panel instead of carving a parallax room into a
    // 0.85 m tall railing. The top rail is dark anodised aluminium.
    const bool modernTower =
        b.params_.style == DistrictStyle::ModernBalconyHighRise;
    const bool crownTier = &t == &b.tiers_.back() && !t.isGround;
    const bool terraceTier = t.isGround && t.floors >= 2;
    if (modernTower && lod != LODLevel::LOD2 &&
        (crownTier || terraceTier)) {
        const float glassH = crownTier ? 0.85f : 0.75f;
        const float glassBase = top + ph + 0.02f;
        const float glassTop = glassBase + glassH;
        const float inset = 0.13f;
        const float railT = 0.06f;

        // Front / back panes. The U offset start is the marker itself.
        {
            const float o[3] = {t.x1 - 0.04f, glassBase, t.z0 + inset};
            const float r[3] = {-(w - 0.08f), 0.0f, 0.0f};
            const float u[3] = {0.0f, glassH, 0.0f};
            em.Quad(o, r, u, w - 0.08f, glassH, t.glassTint,
                    MaterialSlot::ReflectiveGlass, kRailingUvMarker, glassBase);
        }
        {
            const float o[3] = {t.x0 + 0.04f, glassBase, t.z1 - inset};
            const float r[3] = {w - 0.08f, 0.0f, 0.0f};
            const float u[3] = {0.0f, glassH, 0.0f};
            em.Quad(o, r, u, w - 0.08f, glassH, t.glassTint,
                    MaterialSlot::ReflectiveGlass, kRailingUvMarker, glassBase);
        }
        {
            const float o[3] = {t.x0 + inset, glassBase, t.z0 + 0.04f};
            const float r[3] = {0.0f, 0.0f, d - 0.08f};
            const float u[3] = {0.0f, glassH, 0.0f};
            em.Quad(o, r, u, d - 0.08f, glassH, t.glassTint,
                    MaterialSlot::ReflectiveGlass, kRailingUvMarker, glassBase);
        }
        {
            const float o[3] = {t.x1 - inset, glassBase, t.z1 - 0.04f};
            const float r[3] = {0.0f, 0.0f, -(d - 0.08f)};
            const float u[3] = {0.0f, glassH, 0.0f};
            em.Quad(o, r, u, d - 0.08f, glassH, t.glassTint,
                    MaterialSlot::ReflectiveGlass, kRailingUvMarker, glassBase);
        }

        // Continuous cap rail on all four sides.
        em.Box(t.x0, glassTop, t.z0 + inset - 0.04f, t.x1, glassTop + railT,
               t.z0 + inset + 0.04f, t.trimTint, MaterialSlot::MetalTrim);
        em.Box(t.x0, glassTop, t.z1 - inset - 0.04f, t.x1, glassTop + railT,
               t.z1 - inset + 0.04f, t.trimTint, MaterialSlot::MetalTrim);
        em.Box(t.x0 + inset - 0.04f, glassTop, t.z0, t.x0 + inset + 0.04f,
               glassTop + railT, t.z1, t.trimTint, MaterialSlot::MetalTrim);
        em.Box(t.x1 - inset - 0.04f, glassTop, t.z0, t.x1 - inset + 0.04f,
               glassTop + railT, t.z1, t.trimTint, MaterialSlot::MetalTrim);
    }
}

void Factory::EmitInterior(Building& b, const Tier& t, MeshEmitter& em) {
    (void)b;
    // Sit above the 0.08 m foundation cap so the tiled floor is not buried
    // inside the foundation box (which made every shop read as bare concrete).
    const float floorY = t.baseY + 0.11f;
    const float ceilY = t.baseY + kGroundFloorHeight - 0.14f;
    const float h = ceilY - floorY;
    if (h <= 0.4f)
        return;

    // Deep enough that side windows look into a room rather than at a wall
    // pressed against the glass.
    const float inset = t.IsCurved() ? 1.35f : 0.85f;
    const float ix0 = t.x0 + inset;
    const float ix1 = t.x1 - inset;
    const float iz0 = t.z0 + inset;
    const float iz1 = t.z1 - inset;
    const float iw = ix1 - ix0;
    const float id = iz1 - iz0;
    if (iw <= 0.4f || id <= 0.4f)
        return;

    // The tiled floor runs just behind the shop glass so there is no dark void
    // at the base of the storefront, while never poking out through the pane
    // (ground-floor glass is recessed 0.20-0.25 m). Curved shells keep the
    // floor well inside the superellipse.
    const float floorInset = t.IsCurved() ? 0.90f : 0.26f;
    const float fx0 = t.x0 + floorInset;
    const float fx1 = t.x1 - floorInset;
    const float fz0 = t.z0 + floorInset;
    const float fz1 = t.z1 - floorInset;
    const float fw = fx1 - fx0;
    const float fd = fz1 - fz0;

    float interiorTint[3] = {0.32f, 0.30f, 0.27f};
    float floorTint[3] = {0.24f, 0.22f, 0.20f};

    // Floor (up).
    {
        const float o[3] = {fx0, floorY, fz1};
        const float r[3] = {fw, 0.0f, 0.0f};
        const float u[3] = {0.0f, 0.0f, -fd};
        em.Quad(o, r, u, fw, fd, floorTint, MaterialSlot::Interior);
    }
    // Ceiling (down).
    {
        const float o[3] = {ix0, ceilY, iz0};
        const float r[3] = {iw, 0.0f, 0.0f};
        const float u[3] = {0.0f, 0.0f, id};
        em.Quad(o, r, u, iw, id, interiorTint, MaterialSlot::Interior);
    }
    // Back wall (normal -Z).
    {
        const float o[3] = {ix1, floorY, iz1};
        const float r[3] = {-iw, 0.0f, 0.0f};
        const float u[3] = {0.0f, h, 0.0f};
        em.Quad(o, r, u, iw, h, interiorTint, MaterialSlot::Interior);
    }
    // Left wall (normal +X).
    {
        const float o[3] = {ix0, floorY, iz1};
        const float r[3] = {0.0f, 0.0f, -id};
        const float u[3] = {0.0f, h, 0.0f};
        em.Quad(o, r, u, id, h, interiorTint, MaterialSlot::Interior);
    }
    // Right wall (normal -X).
    {
        const float o[3] = {ix1, floorY, iz0};
        const float r[3] = {0.0f, 0.0f, id};
        const float u[3] = {0.0f, h, 0.0f};
        em.Quad(o, r, u, id, h, interiorTint, MaterialSlot::Interior);
    }
    // No interior front wall: shopfront glazing and open doorways look
    // straight into the room instead of at a wall 30 cm behind the glass.

    // Structural pillars.
    const float pillarX[2] = {ix0 + iw * 0.28f, ix1 - iw * 0.28f};
    for (float px : pillarX) {
        em.Box(px - 0.22f, floorY, iz0 + id * 0.45f, px + 0.22f, ceilY,
               iz0 + id * 0.45f + 0.44f, interiorTint,
               MaterialSlot::ConcreteWall);
    }

    // Shop counter + back shelving.
    float counterTint[3] = {0.30f, 0.26f, 0.22f};
    em.Box(ix0 + iw * 0.18f, floorY, iz0 + id * 0.58f,
           ix0 + iw * 0.82f, floorY + 1.08f, iz0 + id * 0.70f,
           counterTint, MaterialSlot::Interior);
    em.Box(ix0 + iw * 0.10f, floorY, iz1 - 0.45f,
           ix0 + iw * 0.90f, floorY + 1.9f, iz1 - 0.20f,
           counterTint, MaterialSlot::Interior);

    // Ceiling light panels (emissive, facing down).
    float lightTint[3] = {0.95f, 0.86f, 0.70f};
    const float lightY = ceilY - 0.02f;
    for (int i = 0; i < 2; ++i) {
        const float cx = ix0 + iw * (0.32f + 0.36f * static_cast<float>(i));
        const float o[3] = {cx - 0.9f, lightY, iz0 + id * 0.35f};
        const float r[3] = {1.8f, 0.0f, 0.0f};
        // +Z gives a downward-facing winding, matching the interior ceiling.
        const float u[3] = {0.0f, 0.0f, 1.2f};
        em.Quad(o, r, u, 1.8f, 1.2f, lightTint,
                MaterialSlot::EmissiveLit);
    }
}

}  // namespace detail

namespace detail {

void Factory::EmitProps(Building& b, MeshEmitter& em, LODLevel lod) {
    float hvac[3] = {0.35f, 0.37f, 0.39f};
    float metal[3] = {0.43f, 0.45f, 0.48f};
    float dark[3] = {0.09f, 0.09f, 0.10f};
    float white[3] = {0.62f, 0.62f, 0.58f};
    float red[3] = {1.2f, 0.10f, 0.06f};

    for (const RoofProp& prop : b.roofProps_) {
        const float cx = prop.pos[0];
        const float cy = prop.pos[1];
        const float cz = prop.pos[2];
        const float sx = prop.size[0];
        const float sy = prop.size[1];
        const float sz = prop.size[2];
        const float x0 = cx - sx * 0.5f;
        const float x1 = cx + sx * 0.5f;
        const float z0 = cz - sz * 0.5f;
        const float z1 = cz + sz * 0.5f;

        switch (prop.type) {
            case RoofPropType::HVAC: {
                em.Box(x0, cy, z0, x1, cy + sy, z1, hvac,
                       MaterialSlot::MetalTrim);
                if (lod != LODLevel::LOD2) {
                    em.Box(x0 + sx * 0.12f, cy + sy, z0 + sz * 0.15f,
                           x1 - sx * 0.12f, cy + sy + 0.08f,
                           z1 - sz * 0.15f, metal, MaterialSlot::MetalTrim);
                    for (int i = 1; i <= 3; ++i) {
                        const float v = static_cast<float>(i) / 4.0f;
                        em.Box(x0 + sx * 0.10f, cy + sy * v,
                               z1, x1 - sx * 0.10f, cy + sy * v + 0.05f,
                               z1 + 0.03f, dark, MaterialSlot::MetalTrim);
                    }
                }
                break;
            }
            case RoofPropType::Helipad: {
                em.Box(x0, cy, z0, x1, cy + sy, z1, dark,
                       MaterialSlot::MetalTrim);
                if (lod != LODLevel::LOD2) {
                    const float topY = cy + sy + 0.02f;
                    float center[3] = {cx, topY, cz};
                    const float right[3] = {1.0f, 0.0f, 0.0f};
                    const float up[3] = {0.0f, 0.0f, -1.0f};
                    // Painted markings, not light strips.
                    EmitText(em, "H", center, right, up,
                             std::min(sx, sz) * 0.55f, white,
                             MaterialSlot::MetalTrim);
                    const float paint[3] = {0.55f, 0.55f, 0.52f};
                    em.Box(x0 + 0.3f, cy + sy, z0 + 0.3f, x1 - 0.3f,
                           cy + sy + 0.03f, z0 + 0.42f, paint,
                           MaterialSlot::MetalTrim);
                    em.Box(x0 + 0.3f, cy + sy, z1 - 0.42f, x1 - 0.3f,
                           cy + sy + 0.03f, z1 - 0.3f, paint,
                           MaterialSlot::MetalTrim);
                }
                break;
            }
            case RoofPropType::Antenna: {
                em.Box(x0, cy, z0, x1, cy + sy, z1, metal,
                       MaterialSlot::MetalTrim);
                if (lod != LODLevel::LOD2) {
                    em.Box(x0 - 0.04f, cy + sy, z0 - 0.04f, x1 + 0.04f,
                           cy + sy + 0.35f, z1 + 0.04f, red,
                           MaterialSlot::EmissiveLit);
                }
                break;
            }
            case RoofPropType::WaterTank: {
                em.Box(x0, cy, z0, x1, cy + sy, z1, metal,
                       MaterialSlot::MetalTrim);
                if (lod != LODLevel::LOD2) {
                    em.Box(x0 - 0.10f, cy + sy, z0 - 0.10f, x1 + 0.10f,
                           cy + sy + 0.22f, z1 + 0.10f, dark,
                           MaterialSlot::MetalTrim);
                    for (int i = 0; i < 4; ++i) {
                        const float lx = (i & 1) ? x1 - 0.25f : x0;
                        const float lz = (i & 2) ? z1 - 0.25f : z0;
                        em.Box(lx, cy - 0.9f, lz, lx + 0.25f, cy, lz + 0.25f,
                               metal, MaterialSlot::MetalTrim);
                    }
                }
                break;
            }
            case RoofPropType::Bulkhead:
            default: {
                em.Box(x0, cy, z0, x1, cy + sy, z1, hvac,
                       MaterialSlot::ConcreteWall);
                if (lod != LODLevel::LOD2) {
                    const float o[3] = {cx - sx * 0.20f, cy,
                                        z1 + 0.015f};
                    const float r[3] = {sx * 0.40f, 0.0f, 0.0f};
                    const float u[3] = {0.0f, sy * 0.72f, 0.0f};
                    em.Quad(o, r, u, sx * 0.40f, sy * 0.72f, dark,
                            MaterialSlot::MetalTrim);
                }
                break;
            }
        }
    }
}

// -----------------------------------------------------------------------------
//  Purple architectural accent bulbs.
//
//  The brief allows exactly one coloured light: small, discreet purple bulbs
//  under the ground-floor entrance canopy, beneath stepped terrace soffits and
//  as street-level wall sconces. They are centimetre-scale emitters, so they
//  read as real fittings rather than glowing walls or neon edge strips.
// -----------------------------------------------------------------------------
void Factory::EmitPurpleBulbs(Building& b, MeshEmitter& em) {
    if (b.tiers_.empty())
        return;
    float purple[3];
    PurpleBulbColour(purple);
    // Small HDR gain so the bulb itself reads as a light, but the emissive
    // area stays tiny.
    const float bulb[3] = {purple[0] * 2.4f, purple[1] * 2.4f,
                           purple[2] * 2.4f};
    const float half = 0.05f;

    auto bulbAt = [&](const Tier& t, int side, float along, float y) {
        float p[3];
        SidePoint(t, side, along, y, 0.11f, p);
        em.Box(p[0] - half, p[1] - 0.03f, p[2] - half, p[0] + half,
               p[1] + 0.03f, p[2] + half, bulb, MaterialSlot::EmissiveLit);
    };

    const Tier& ground = b.tiers_.front();
    const float gw = ground.x1 - ground.x0;
    const float gd = ground.z1 - ground.z0;

    // Entrance canopy; the purple downlights sit in its soffit. Keep it above
    // the baked shop sign (top ~4.1 m) so the lettering is never clipped by
    // the slab. Modern podium towers get a deeper cantilevered canopy with a
    // dark anodised fascia, matching the recessed lobby and colonnade.
    const float canopyY = ground.isGround ? 4.16f : 3.50f;
    const float canopyW = gw * 0.62f;
    const float canopyX = (ground.x0 + ground.x1) * 0.5f;
    const bool modernPodium =
        b.params_.style == DistrictStyle::ModernBalconyHighRise;
    const float canopyProj = modernPodium ? 1.75f : 0.95f;
    const float canopyThick = modernPodium ? 0.10f : 0.14f;
    em.Box(canopyX - canopyW * 0.5f, canopyY + 0.02f, ground.z0 - canopyProj,
           canopyX + canopyW * 0.5f, canopyY + 0.02f + canopyThick,
           ground.z0 + 0.05f, ground.wallTint, MaterialSlot::ConcreteWall);
    if (modernPodium) {
        const float fz0 = ground.z0 - canopyProj;
        const float fy0 = canopyY - 0.015f;
        const float fy1 = canopyY + 0.02f + canopyThick;
        // Fascia along the outer edge and both flanks.
        em.Box(canopyX - canopyW * 0.5f, fy0, fz0, canopyX + canopyW * 0.5f,
               fy1, fz0 + 0.07f, ground.trimTint, MaterialSlot::MetalTrim);
        em.Box(canopyX - canopyW * 0.5f, fy0, fz0,
               canopyX - canopyW * 0.5f + 0.07f, fy1, ground.z0 + 0.05f,
               ground.trimTint, MaterialSlot::MetalTrim);
        em.Box(canopyX + canopyW * 0.5f - 0.07f, fy0, fz0,
               canopyX + canopyW * 0.5f, fy1, ground.z0 + 0.05f,
               ground.trimTint, MaterialSlot::MetalTrim);
    }

    // Recessed downlights in the entrance canopy (front facade, side 0).
    const int canopy = std::clamp(static_cast<int>(gw / 4.5f), 3, 8);
    const float bulbOut = modernPodium ? canopyProj * 0.55f : 0.11f;
    for (int i = 0; i < canopy; ++i) {
        const float along = gw * (static_cast<float>(i) + 0.5f) /
                            static_cast<float>(canopy);
        float p[3];
        SidePoint(ground, 0, along, canopyY - 0.02f, bulbOut, p);
        em.Box(p[0] - half, p[1] - 0.03f, p[2] - half, p[0] + half,
               p[1] + 0.03f, p[2] + half, bulb, MaterialSlot::EmissiveLit);
    }

    // Street-level wall sconces down the long side walls.
    const int sconcesZ = std::clamp(static_cast<int>(gd / 7.0f), 2, 7);
    for (int side : {1, 3}) {
        for (int i = 0; i < sconcesZ; ++i) {
            const float along = gd * (static_cast<float>(i) + 0.5f) /
                                static_cast<float>(sconcesZ);
            bulbAt(ground, side, along, 2.85f);
        }
    }
    const int sconcesX = std::clamp(static_cast<int>(gw / 9.0f), 1, 4);
    for (int i = 0; i < sconcesX; ++i) {
        const float along = gw * (static_cast<float>(i) + 0.5f) /
                            static_cast<float>(sconcesX);
        bulbAt(ground, 2, along, 2.85f);
    }

    // Discreet downlights under each stepped terrace soffit.
    for (std::size_t ti = 1; ti < b.tiers_.size(); ++ti) {
        const Tier& t = b.tiers_[ti];
        const float y = t.baseY - 0.07f;
        if (t.IsCurved()) {
            const int seg = std::max(8, t.radialSegments);
            const int count = std::clamp(seg / 3, 6, 14);
            for (int i = 0; i < count; ++i) {
                const float angle =
                    6.2831853f * (static_cast<float>(i) + 0.5f) /
                        static_cast<float>(count) +
                    t.curvePhase;
                const CurvePt cp = SampleCurve(t, angle);
                const float px = cp.x + cp.nx * 0.13f;
                const float pz = cp.z + cp.nz * 0.13f;
                em.Box(px - half, y - 0.03f, pz - half, px + half,
                       y + 0.03f, pz + half, bulb,
                       MaterialSlot::EmissiveLit);
            }
            continue;
        }
        const float tw = t.x1 - t.x0;
        const float td = t.z1 - t.z0;
        const int nx = std::clamp(static_cast<int>(tw / 6.0f), 2, 6);
        const int nz = std::clamp(static_cast<int>(td / 6.0f), 2, 6);
        for (int i = 0; i < nx; ++i) {
            const float along = tw * (static_cast<float>(i) + 0.5f) /
                                static_cast<float>(nx);
            bulbAt(t, 0, along, y);
            bulbAt(t, 2, along, y);
        }
        for (int i = 0; i < nz; ++i) {
            const float along = td * (static_cast<float>(i) + 0.5f) /
                                static_cast<float>(nz);
            bulbAt(t, 1, along, y);
            bulbAt(t, 3, along, y);
        }
    }
}

void Factory::EmitBillboards(Building& b, MeshEmitter& em, LODLevel lod) {
    if (lod == LODLevel::LOD2)
        return;

    float dark[3] = {0.055f, 0.052f, 0.060f};
    float ink[3] = {0.58f, 0.55f, 0.50f};

    for (const Tier& t : b.tiers_) {
        const float lengths[4] = {t.x1 - t.x0, t.z1 - t.z0, t.x1 - t.x0,
                                  t.z1 - t.z0};
        for (const Billboard& bb : t.billboards) {
            const int bays = t.bays[bb.side];
            if (bays <= 0)
                continue;
            const float bayWidth = lengths[bb.side] / static_cast<float>(bays);
            const float along =
                bayWidth * (static_cast<float>(bb.bay0) +
                            0.5f * static_cast<float>(std::max(1, bb.bays)));
            const float y = t.FloorY(bb.floor0) +
                            t.FloorH(bb.floor0) * 0.5f;
            const float width = bayWidth * static_cast<float>(bb.bays) * 0.90f;
            const float height =
                t.FloorH(bb.floor0) * static_cast<float>(bb.floors) * 0.58f;
            const float start = along - width * 0.5f;

            float dir[3], nrm[3], origin[3], sideLength;
            SideBasis(t, bb.side, origin, dir, nrm, sideLength);

            EmitSideBox(em, t, bb.side, start, start + width, 0.30f, 0.48f,
                        y - height * 0.5f - 0.12f,
                        y + height * 0.5f + 0.12f, dark,
                        MaterialSlot::MetalTrim);

            // Printed poster face: matte, no self-illuminated colour panels.
            float face[3];
            SidePoint(t, bb.side, start, y - height * 0.5f, 0.50f, face);
            const float r[3] = {dir[0] * width, 0.0f, dir[2] * width};
            const float up[3] = {0.0f, height, 0.0f};
            em.Quad(face, r, up, width, height, dark,
                    MaterialSlot::MetalTrim);

            float center[3];
            SidePoint(t, bb.side, along, y, 0.52f, center);
            const float upDir[3] = {0.0f, 1.0f, 0.0f};
            EmitText(em, bb.textIndex == 0 ? "AG3D" : "CITY", center, dir,
                     upDir, height * 0.34f, ink, MaterialSlot::MetalTrim);
        }
    }
}

void Factory::EmitSignGeometry(Building& b, MeshEmitter& em) {
    float backing[3] = {0.055f, 0.060f, 0.075f};
    for (const SignInfo& sign : b.signs_) {
        // Dark fascia board behind the lettering. Without it the thin
        // emissive glyphs wash out against a sunlit concrete wall.
        const float panelW = sign.width * 1.10f;
        const float panelH = sign.height * 0.85f;
        float o[3];
        for (int k = 0; k < 3; ++k) {
            o[k] = sign.center[k] - sign.normal[k] * 0.012f -
                   sign.right[k] * panelW * 0.5f -
                   sign.up[k] * panelH * 0.5f;
        }
        const float r[3] = {sign.right[0] * panelW, sign.right[1] * panelW,
                            sign.right[2] * panelW};
        const float u[3] = {sign.up[0] * panelH, sign.up[1] * panelH,
                            sign.up[2] * panelH};
        em.Quad(o, r, u, panelW, panelH, backing,
                MaterialSlot::MetalTrim);

        // Keep the baked pixel lettering inside the sign's advertised width,
        // otherwise a long name on a narrow shop spills past the facade.
        const float chars = static_cast<float>(std::max<std::size_t>(1, sign.text.size()));
        const float widthLimited = (sign.width * 0.90f) / (1.0357f * chars);
        const float capHeight = std::min(sign.height * 0.72f, widthLimited);
        EmitText(em, sign.text, sign.center, sign.right, sign.up,
                 capHeight, sign.emissive, MaterialSlot::EmissiveLit);
    }
}

}  // namespace detail

// Move ground-floor shop glass triangles out of the opaque mesh. The editor
// draws this small mesh in a blended pass, so the real tiles, pillars,
// counters and signs inside the shop stay visible through the pane.
static void SplitStorefrontGlass(MeshData& opaque, MeshData& glass) {
    glass.Clear();
    if (opaque.indices.empty())
        return;

    std::vector<std::int32_t> remap(opaque.vertices.size(), -1);
    std::vector<std::uint32_t> opaqueIndices;
    opaqueIndices.reserve(opaque.indices.size());
    glass.indices.reserve(opaque.indices.size() / 4);

    auto isGlass = [](const BuildingVertex& v) {
        return v.color[3] > 0.5f && v.color[3] < 1.5f;
    };

    for (std::size_t i = 0; i + 2 < opaque.indices.size(); i += 3) {
        const std::uint32_t ia = opaque.indices[i + 0];
        const std::uint32_t ib = opaque.indices[i + 1];
        const std::uint32_t ic = opaque.indices[i + 2];
        const BuildingVertex& a = opaque.vertices[ia];
        const BuildingVertex& b = opaque.vertices[ib];
        const BuildingVertex& c = opaque.vertices[ic];
        // UV V is height above the building base, so entirely-below-4.55 m
        // glass is exactly the ground-floor shopfront. Requiring every corner
        // (not just the centroid) keeps tall upper-floor panes out.
        const bool shopGlass = isGlass(a) && isGlass(b) && isGlass(c) &&
                               a.uv[1] < 4.55f && b.uv[1] < 4.55f &&
                               c.uv[1] < 4.55f;
        if (!shopGlass) {
            opaqueIndices.push_back(ia);
            opaqueIndices.push_back(ib);
            opaqueIndices.push_back(ic);
            continue;
        }
        for (std::uint32_t index : {ia, ib, ic}) {
            std::int32_t& mapped = remap[index];
            if (mapped < 0) {
                mapped = static_cast<std::int32_t>(glass.vertices.size());
                glass.vertices.push_back(opaque.vertices[index]);
            }
            glass.indices.push_back(static_cast<std::uint32_t>(mapped));
        }
    }
    opaque.indices.swap(opaqueIndices);
}

// =============================================================================
//  Building
// =============================================================================
Building Building::Generate(const BuildingParams& params) {
    Building building;
    detail::Factory::Build(building, params);
    building.RebuildMeshes();
    return building;
}

void Building::RebuildMeshes() {
    for (int i = 0; i < 3; ++i) {
        detail::Factory::Emit(*this, static_cast<LODLevel>(i));
        ++lod_[i].version;
    }
    SplitStorefrontGlass(lod_[0], lodGlass_[0]);
    lodGlass_[1].Clear();
    lodGlass_[2].Clear();
}

std::vector<DebrisChunk> Building::ApplyImpactDamage(const float impactPos[3],
                                                      float radius,
                                                      float impulse) {
    std::vector<DebrisChunk> debris;
    ApplyImpactInternal(impactPos, radius, impulse, 512, debris);
    return debris;
}

bool Building::ApplyImpactInternal(const float impactWorld[3], float radius,
                                   float impulse, std::size_t debrisBudget,
                                   std::vector<DebrisChunk>& out) {
    if (radius <= 0.0f || impulse <= 0.0f)
        return false;

    // Downtown Miami archetypes are indestructible by design: impacts never
    // open holes, spawn debris or change the meshes.
    if (IsNonDestructibleDowntownStyle(params_.style))
        return false;

    bool meshChanged = false;
    Rng rng(params_.seed ^ (0x9e3779b9u * (damageCounter_ + 1)));
    std::size_t spawned = 0;

    auto spawnDebris = [&](const StructuralCell& cell, CellType original) {
        if (spawned >= debrisBudget || out.size() >= debrisBudget)
            return;
        float world[3];
        LocalToWorld(cell.center, world);
        DebrisChunk chunk{};
        chunk.pos[0] = world[0];
        chunk.pos[1] = world[1];
        chunk.pos[2] = world[2];

        float extent = 0.6f;
        switch (original) {
            case CellType::GlassPanel:   extent = 0.35f; break;
            case CellType::FloorSlab:    extent = 1.4f; break;
            case CellType::Column:       extent = 0.5f; break;
            case CellType::Balcony:      extent = 0.8f; break;
            case CellType::ExteriorWall: extent = 0.9f; break;
            default:                     extent = 0.5f; break;
        }
        chunk.size[0] = extent * (0.6f + rng.NextFloat() * 0.8f);
        chunk.size[1] = extent * (0.5f + rng.NextFloat() * 0.9f);
        chunk.size[2] = extent * (0.6f + rng.NextFloat() * 0.8f);

        float dx = world[0] - impactWorld[0];
        float dy = world[1] - impactWorld[1];
        float dz = world[2] - impactWorld[2];
        float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (len < 1.0e-3f) {
            dx = rng.NextFloat() - 0.5f;
            dy = 0.5f;
            dz = rng.NextFloat() - 0.5f;
            len = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        const float inv = 1.0f / std::max(len, 1.0e-3f);
        const float speed = 3.0f + rng.NextFloat() * 6.0f;
        chunk.velocity[0] = dx * inv * speed + (rng.NextFloat() - 0.5f) * 2.0f;
        chunk.velocity[1] = std::fabs(dy) * inv * speed * 0.5f + 2.0f +
                            rng.NextFloat() * 4.0f;
        chunk.velocity[2] = dz * inv * speed + (rng.NextFloat() - 0.5f) * 2.0f;
        chunk.materialID = static_cast<uint8_t>(SlotForCell(original));
        out.push_back(chunk);
        ++spawned;
    };

    auto applyToCells = [&](std::vector<StructuralCell>& cells) {
        for (StructuralCell& cell : cells) {
            if (cell.type == CellType::Empty)
                continue;
            float world[3];
            LocalToWorld(cell.center, world);
            const float distSq = DistanceSq3(world, impactWorld);
            if (distSq > radius * radius)
                continue;
            const float dist = std::sqrt(distSq);
            const float falloff = 1.0f - saturate(dist / radius);
            const float damage = impulse * falloff * falloff;
            if (damage <= 0.0f)
                continue;
            cell.health -= damage;
            if (cell.health <= 0.0f) {
                spawnDebris(cell, cell.original);
                cell.type = CellType::Empty;
                cell.health = 0.0f;
                meshChanged = true;
            }
        }
    };

    auto damageGrid = [&](FacadeGrid& grid) {
        applyToCells(grid.panel);
        applyToCells(grid.slab);
        applyToCells(grid.balcony);
        applyToCells(grid.column);
    };

    for (Tier& tier : tiers_) {
        for (int side = 0; side < 4; ++side)
            damageGrid(tier.facade[side]);
        if (tier.IsCurved())
            damageGrid(tier.ring);
    }

    // Support pass: unsupported balconies and slab bays fall when the columns
    // underneath them are gone. This is what turns a local hit into a chain of
    // collapsing floors instead of a floating facade.
    auto supportGrid = [&](FacadeGrid& grid) {
        const int bays = grid.bays;
        const int floors = grid.floors;
        if (bays <= 0 || floors <= 0)
            return;
        for (int f = 1; f < floors; ++f) {
            for (int j = 0; j < bays; ++j) {
                const std::size_t idx =
                    static_cast<std::size_t>(f) * bays + j;
                if (idx >= grid.balcony.size())
                    continue;
                StructuralCell& balcony = grid.balcony[idx];
                if (balcony.type == CellType::Empty)
                    continue;
                const std::size_t c0 =
                    static_cast<std::size_t>(f) * (bays + 1) + j;
                const std::size_t c1 = c0 + 1;
                if (c1 >= grid.column.size())
                    continue;
                const bool leftGone = grid.column[c0].type == CellType::Empty;
                const bool rightGone = grid.column[c1].type == CellType::Empty;
                if (leftGone && rightGone) {
                    spawnDebris(balcony, balcony.original);
                    balcony.type = CellType::Empty;
                    meshChanged = true;
                }
            }
        }
    };

    for (Tier& tier : tiers_) {
        for (int side = 0; side < 4; ++side)
            supportGrid(tier.facade[side]);
        if (tier.IsCurved())
            supportGrid(tier.ring);
    }

    if (meshChanged) {
        ++damageCounter_;
        RebuildMeshes();
    }
    return meshChanged;
}

void Building::LocalBounds(float outMin[3], float outMax[3]) const {
    Copy3(bmin_, outMin);
    Copy3(bmax_, outMax);
}

void Building::LocalToWorld(const float local[3], float world[3]) const {
    const float c = std::cos(params_.yawRadians);
    const float s = std::sin(params_.yawRadians);
    world[0] = local[0] * c + local[2] * s + params_.position[0];
    world[1] = local[1] + params_.position[1];
    world[2] = -local[0] * s + local[2] * c + params_.position[2];
}

void Building::WorldToLocal(const float world[3], float local[3]) const {
    const float c = std::cos(params_.yawRadians);
    const float s = std::sin(params_.yawRadians);
    const float dx = world[0] - params_.position[0];
    const float dz = world[2] - params_.position[2];
    local[0] = dx * c - dz * s;
    local[1] = world[1] - params_.position[1];
    local[2] = dx * s + dz * c;
}

void Building::WorldBounds(float outMin[3], float outMax[3]) const {
    const float c = std::cos(params_.yawRadians);
    const float s = std::sin(params_.yawRadians);
    const float xs[2] = {bmin_[0], bmax_[0]};
    const float zs[2] = {bmin_[2], bmax_[2]};
    float minX = std::numeric_limits<float>::max();
    float maxX = -std::numeric_limits<float>::max();
    float minZ = std::numeric_limits<float>::max();
    float maxZ = -std::numeric_limits<float>::max();
    for (float x : xs) {
        for (float z : zs) {
            const float wx = x * c + z * s + params_.position[0];
            const float wz = -x * s + z * c + params_.position[2];
            minX = std::min(minX, wx);
            maxX = std::max(maxX, wx);
            minZ = std::min(minZ, wz);
            maxZ = std::max(maxZ, wz);
        }
    }
    outMin[0] = minX;
    outMin[1] = bmin_[1] + params_.position[1];
    outMin[2] = minZ;
    outMax[0] = maxX;
    outMax[1] = bmax_[1] + params_.position[1];
    outMax[2] = maxZ;
}

int Building::FloorCount() const {
    int count = 0;
    for (const Tier& tier : tiers_)
        count += tier.floors;
    return count;
}

float Building::Integrity() const {
    if (structuralTotal_ == 0)
        return 1.0f;
    std::size_t standing = 0;
    auto countGrid = [&](const FacadeGrid& grid) {
        for (const StructuralCell& c : grid.panel)
            if (c.type != CellType::Empty) ++standing;
        for (const StructuralCell& c : grid.slab)
            if (c.type != CellType::Empty) ++standing;
        for (const StructuralCell& c : grid.balcony)
            if (c.type != CellType::Empty) ++standing;
        for (const StructuralCell& c : grid.column)
            if (c.type != CellType::Empty) ++standing;
    };
    for (const Tier& tier : tiers_) {
        for (int side = 0; side < 4; ++side)
            countGrid(tier.facade[side]);
        if (tier.IsCurved())
            countGrid(tier.ring);
    }
    return static_cast<float>(standing) /
           static_cast<float>(structuralTotal_);
}

// =============================================================================
//  BuildingGenerator
// =============================================================================
uint32_t BuildingGenerator::AddBuilding(const BuildingParams& params) {
    const uint32_t id = static_cast<uint32_t>(buildings_.size());
    buildings_.push_back(Building::Generate(params));
    return id;
}

std::vector<uint32_t> BuildingGenerator::GenerateCity(const CityParams& params) {
    std::vector<uint32_t> ids;
    Rng rng(params.seed);
    const int blocksX = std::clamp(params.blocksX, 1, 32);
    const int blocksZ = std::clamp(params.blocksZ, 1, 32);
    const float pitch = std::max(params.blockSize + params.streetWidth, 10.0f);
    const int total = blocksX * blocksZ;
    ids.reserve(static_cast<std::size_t>(std::min(total, 200)));

    for (int bz = 0; bz < blocksZ && ids.size() < 200; ++bz) {
        for (int bx = 0; bx < blocksX && ids.size() < 200; ++bx) {
            const float cx = params.origin[0] +
                             (static_cast<float>(bx) -
                              static_cast<float>(blocksX - 1) * 0.5f) *
                                 pitch;
            const float cz = params.origin[2] +
                             (static_cast<float>(bz) -
                              static_cast<float>(blocksZ - 1) * 0.5f) *
                                 pitch;

            const float nx =
                blocksX > 1
                    ? std::fabs(static_cast<float>(bx) -
                                static_cast<float>(blocksX - 1) * 0.5f) /
                          (static_cast<float>(blocksX - 1) * 0.5f)
                    : 0.0f;
            const float nz =
                blocksZ > 1
                    ? std::fabs(static_cast<float>(bz) -
                                static_cast<float>(blocksZ - 1) * 0.5f) /
                          (static_cast<float>(blocksZ - 1) * 0.5f)
                    : 0.0f;
            const float centreDist = std::max(nx, nz);

            BuildingParams bp;
            bp.seed = rng.NextU32();
            bp.position[0] = cx;
            bp.position[1] = params.origin[1];
            bp.position[2] = cz;
            bp.yawRadians = (rng.NextFloat() - 0.5f) * 0.18f;
            bp.footprintWidth = params.blockSize * (0.56f + rng.NextFloat() * 0.18f);
            bp.footprintDepth = params.blockSize * (0.56f + rng.NextFloat() * 0.18f);
            bp.litFraction = params.litFraction;

            if (params.waterfrontRow && bz == 0) {
                bp.style = DistrictStyle::WaterfrontWarehouse;
                bp.footprintDepth = params.blockSize * 0.72f;
            } else if (centreDist < 0.35f) {
                // Dense downtown core: the five Miami archetypes mixed with
                // the legacy glass tower. Hero towers 30..54 floors,
                // limestone mid-rise filler 18..30.
                static const DistrictStyle kCore[6] = {
                    DistrictStyle::ModernBalconyHighRise,
                    DistrictStyle::DowntownDiagonalSlopedGlass,
                    DistrictStyle::DowntownWhiteRibbedPodium,
                    DistrictStyle::DowntownCantileveredCrown,
                    DistrictStyle::DowntownCurvedSail,
                    DistrictStyle::DowntownLimestoneBlock};
                bp.style = kCore[rng.NextU32() % 6u];
                bp.floors = bp.style == DistrictStyle::DowntownLimestoneBlock
                                ? 18 + rng.Range(0, 12)
                                : 30 + rng.Range(0, 25);
            } else if (centreDist < 0.7f) {
                bp.style = (bz % 3 == 0) ? DistrictStyle::SteppedCivicCenter
                        : (rng.NextFloat() < 0.40f
                               ? DistrictStyle::DowntownLimestoneBlock
                               : DistrictStyle::MidtownShopBlock);
                if (bp.style == DistrictStyle::DowntownLimestoneBlock)
                    bp.floors = 18 + rng.Range(0, 12);
            } else {
                bp.style = DistrictStyle::MidtownShopBlock;
                bp.floors = 3 + rng.Range(0, 3);
            }

            ids.push_back(AddBuilding(bp));
        }
    }
    return ids;
}

LODLevel BuildingGenerator::SelectLOD(uint32_t id, const float cameraPos[3],
                                       float lod0Distance,
                                       float lod1Distance) const {
    if (id >= buildings_.size())
        return LODLevel::LOD2;
    const Building& building = buildings_[id];
    float mn[3], mx[3];
    building.WorldBounds(mn, mx);
    const float cx = (mn[0] + mx[0]) * 0.5f;
    const float cy = (mn[1] + mx[1]) * 0.5f;
    const float cz = (mn[2] + mx[2]) * 0.5f;
    float d[3] = {cameraPos[0] - cx, cameraPos[1] - cy, cameraPos[2] - cz};
    const float dist = Length3(d);
    if (dist <= lod0Distance)
        return LODLevel::LOD0;
    if (dist <= lod1Distance)
        return LODLevel::LOD1;
    return LODLevel::LOD2;
}

std::vector<DebrisChunk> BuildingGenerator::ApplyImpactDamage(
    const float impactPos[3], float radius, float impulse) {
    std::vector<DebrisChunk> allDebris;
    lastDamaged_.clear();
    for (std::size_t i = 0; i < buildings_.size(); ++i) {
        if (allDebris.size() >= 512)
            break;
        const std::size_t budget = 512 - allDebris.size();
        std::vector<DebrisChunk> chunk;
        const bool changed = buildings_[i].ApplyImpactInternal(
            impactPos, radius, impulse, budget, chunk);
        if (changed)
            lastDamaged_.push_back(static_cast<uint32_t>(i));
        for (DebrisChunk& d : chunk)
            allDebris.push_back(d);
    }
    return allDebris;
}

}  // namespace ag3d

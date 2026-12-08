// =============================================================================
//  BuildingGenerator.h
//  AGGE — Advanced Generative Game Engine
//
//  Procedural city-building & skyscraper generator with structural destruction.
//
//  * Standard C++20 only (<array>, <cmath>, <cstdint>, <random>, <string>, <vector>)
//  * Y-up (Y = 0 is street level), LEFT-HANDED, CLOCKWISE front-face winding
//    (D3D12 default rasterizer state: FrontCounterClockwise = FALSE, CullMode = BACK)
//  * Output = clean indexed triangle meshes of BuildingVertex (48 bytes, 32-bit indices)
//
//  Conventions
//  -----------
//  - Meshes are generated in BUILDING-LOCAL space (origin = centre of the footprint at
//    street level). The world transform of a building is
//        world = RotationY(yawRadians) * Translation(position)         (row-vector, like
//    XMMatrixRotationY). ApplyImpactDamage() takes/returns WORLD space values.
//  - UVs are expressed in METERS (u = along the surface, v = up the surface) so the
//    engine can tile any material texture at a fixed texel density.
//  - color.rgb : material tint  (slots 0,1,2,4)  or  HDR emissive radiance (slot 3)
//    color.a   : material slot ID  (0 concrete/wall, 1 reflective glass,
//                                   2 interior floor/wall, 3 lit window / emissive sign,
//                                   4 metal / trim, 5 recessed loggia glass,
//                                   6 loggia soffit; UV.x = depth from outer lip)
//    Slot 1 glass on the ground-floor storefronts is intended to be blended / SSR so
//    the modelled interior is visible through it; upper-floor glass may be opaque.
//    Cracked (damaged) glass is signalled by a brighter, whiter tint on slot 1.
//  - Destruction "impulse" is expressed in abstract damage points: glass breaks at ~25,
//    corrugated metal ~80, concrete walls ~200, slabs ~320, columns ~500, i.e. a
//    car-crash ≈ 400, rocket ≈ 2500 (scaled by (1 - d/r)^2 over the blast radius).
// =============================================================================
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace ag3d {

// -----------------------------------------------------------------------------
//  Public constants
// -----------------------------------------------------------------------------
inline constexpr float kGroundFloorHeight = 4.5f;  // walkable hollow ground floor
inline constexpr float kDoorWidth         = 2.8f;  // open doorway width

// -----------------------------------------------------------------------------
//  Vertex / mesh
// -----------------------------------------------------------------------------
struct BuildingVertex {
    float pos[3];
    float normal[3];
    float uv[2];
    float color[4];  // RGB = material tint / emissive radiance, A = material slot ID
};
static_assert(sizeof(BuildingVertex) == 48, "BuildingVertex must be tightly packed");

enum class MaterialSlot : uint8_t {
    ConcreteWall    = 0,
    ReflectiveGlass = 1,
    Interior        = 2,
    EmissiveLit     = 3,
    MetalTrim       = 4,
    LoggiaGlass     = 5,
    LoggiaSoffit    = 6
};

struct MeshData {
    std::vector<BuildingVertex> vertices;
    std::vector<uint32_t>       indices;
    uint32_t                    version = 0;  // bumps every rebuild -> re-upload GPU buffers

    void        Clear() { vertices.clear(); indices.clear(); }
    std::size_t TriangleCount() const { return indices.size() / 3; }
};

// -----------------------------------------------------------------------------
//  Styles / LODs / structural cells
// -----------------------------------------------------------------------------
enum class DistrictStyle : uint8_t {
    ModernBalconyHighRise = 0,  // sleek towers, deep loggias, glass balconies
    SteppedCivicCenter = 1,     // trapezoidal stepped terraces and concrete cornices
    MidtownShopBlock = 2,       // 3-6 storey brick/stucco blocks, fire escapes
    WaterfrontWarehouse = 3,    // pitched-roof port hangars and loading bays
    // Downtown archetypes are appended: serialized legacy style IDs stay stable.
    DowntownDiagonalSlopedGlass = 4,
    DowntownWhiteRibbedPodium = 5,
    DowntownCantileveredCrown = 6,
    DowntownCurvedSail = 7,
    DowntownLimestoneBlock = 8,
    // v22 appended facade archetypes; serialized legacy style IDs stay stable.
    // All five are static (non-destructible) like the downtown archetypes.
    MiamiArtDeco      = 9,   // pastel stepped tower, vertical fins, deco crown
    ModernGlassTower  = 10,  // flush glass slab with dark spandrel bands
    BrickWalkUp       = 11,  // brick mid-rise, stoop, fire escape, water tank
    ArtNouveau        = 12,  // soft-cornered shell, arched windows, finials
    Brutalist         = 13   // raw concrete, deep reveals, protruding slabs
};

enum class LODLevel : uint8_t { LOD0 = 0, LOD1 = 1, LOD2 = 2 };

enum class CellType : uint8_t {
    Empty = 0,       // open (doorway) or destroyed
    GlassPanel,
    ExteriorWall,
    FloorSlab,
    Balcony,
    Column
};

enum class RoofType : uint8_t { Flat, Shed, Gable };
enum class SurfaceStyle : uint8_t { GlassCurtain, Concrete, Brick, Corrugated };
enum class TierShape : uint8_t {
    Rectangular = 0,  // sharp modernist box
    RoundedRect = 1,  // superellipse / soft-cornered slab tower
    Cylinder = 2,     // true circular tower
    Oval = 3          // elliptical glass skyscraper
};
enum class ShopTheme : uint8_t { Bank, BurgerJoint, Mart, Warehouse };
enum class RoofPropType : uint8_t {
    HVAC, Helipad, Antenna, WaterTank, Bulkhead,
    // v22 appended rooftop props (legacy IDs unchanged):
    SolarPanel = 5,    // tilted photovoltaic panel on a post
    Skylight = 6,      // glazed rooflight box
    VentStack = 7,     // louvered ventilation stack with cap
    SatelliteDish = 8, // stick + tilted dish
    Pergola = 9,       // open beam frame on posts
    ACUnit = 10        // compact condenser with fan top
};

enum CellFlags : uint8_t {
    kCellNone       = 0,
    kCellDoor       = 1,   // personnel doorway (2.4 m wide opening)
    kCellLoadingBay = 2,   // warehouse loading bay opening
    kCellBillboard  = 4,   // wall cell carrying an illuminated billboard
    kCellFireEscape = 8,   // balcony cell that is a metal fire-escape landing
    // v22 window-pattern flags (purely geometric, no destruction impact):
    kCellWinTwin   = 16,   // masonry bay split into two panes + centre mullion
    kCellWinRibbon = 32,   // full-bay ribbon window (low sill, high head)
    kCellWinArched = 64    // arched head: lintel trim + taller pane
};

struct StructuralCell {
    CellType type        = CellType::Empty;  // current state
    CellType original    = CellType::Empty;  // state at generation time
    uint8_t  lightState  = 0;                // 0 off, 1 warm room, 2 cool room, 3 neutral room
    uint8_t  flags       = 0;                // CellFlags
    float    health      = 0.0f;
    float    maxHealth   = 0.0f;
    float    center[3]   = {0.0f, 0.0f, 0.0f};  // building-local cell centre
};

struct FacadeGrid {
    int bays   = 0;
    int floors = 0;
    std::vector<StructuralCell> panel;    // bays * floors     : GlassPanel / ExteriorWall / Empty
    std::vector<StructuralCell> slab;     // bays * floors     : FloorSlab spandrel beam
    std::vector<StructuralCell> balcony;  // bays * floors     : Balcony / fire-escape landing
    std::vector<StructuralCell> column;   // (bays+1) * floors : Column
};

struct Billboard {
    int     side = 0, bay0 = 0, bays = 0, floor0 = 0, floors = 0;
    float   colorA[3] = {2.5f, 0.4f, 1.2f};
    float   colorB[3] = {0.3f, 1.8f, 2.6f};
    uint8_t textIndex = 0;
};

struct RoofProp {
    RoofPropType type = RoofPropType::HVAC;
    float        pos[3]  = {0, 0, 0};  // base-centre, building-local
    float        size[3] = {1, 1, 1};
};

struct Tier {
    float x0 = 0, x1 = 0, z0 = 0, z1 = 0;  // footprint rectangle at tier base (local)
    float baseY       = 0.0f;
    int   floors      = 1;
    float floorHeight = 3.6f;   // height of floors (ground tier: floors >= 1; floor 0 = 4.2 m)
    bool  isGround    = false;
    float lean        = 0.0f;   // horizontal inset per metre of height (trapezoidal walls)
    RoofType     roof = RoofType::Flat;
    int          roofSide     = 0;      // Shed: index of the LOW edge side
    float        roofRise     = 0.0f;
    float        roofOverhang = 0.0f;
    SurfaceStyle surface = SurfaceStyle::Concrete;
    bool  cornice = false;
    float wallTint[3]  = {0.6f, 0.6f, 0.6f};
    float glassTint[3] = {0.2f, 0.4f, 0.5f};
    float trimTint[3]  = {0.2f, 0.2f, 0.22f};
    float uplight[3]   = {0.0f, 0.0f, 0.0f};  // reserved; facade uplight strips are not used
    float balconyDepth = 1.5f;
    float groundSill   = 0.45f;  // storefront glass bottom (ground tier)
    float groundHead   = 3.4f;   // storefront glass top    (ground tier)
    // v22 storefront dressing (ground tier only, emitted at LOD0):
    bool  awnings     = false;   // slanted canvas awnings over the shop bays
    float awningTint[3] = {0.80f, 0.30f, 0.25f};
    bool  stoop       = false;   // entrance steps + small canopy over the door
    int   bays[4]      = {0, 0, 0, 0};
    FacadeGrid             facade[4];  // side 0 = -Z (front, doorway), 1 = +X, 2 = +Z, 3 = -X
    std::vector<Billboard> billboards;

    // --- Curved / circular incarnation -------------------------------------
    // Curved tiers are emitted as a sampled superellipse shell instead of the
    // four flat facade grids. Structural destruction for them is tracked in
    // `ring` (one bay per radial segment).
    TierShape shape            = TierShape::Rectangular;
    float     shapePower       = 4.0f;   // 2 = ellipse, 4..6 = rounded rectangle
    int       radialSegments   = 28;     // smooth-normal segment count
    float     curvePhase       = 0.0f;   // rad, keeps neighbouring seeds distinct
    bool      wrapBalcony      = false;  // continuous curved balcony rings
    float     wrapBalconyDepth = 1.25f;
    FacadeGrid ring;

    bool IsCurved() const { return shape != TierShape::Rectangular; }

    float FloorH(int f) const { return (isGround && f == 0) ? kGroundFloorHeight : floorHeight; }
    float FloorY(int f) const {
        if (!isGround) return baseY + static_cast<float>(f) * floorHeight;
        return f == 0 ? baseY : baseY + kGroundFloorHeight + static_cast<float>(f - 1) * floorHeight;
    }
    float TotalHeight() const {
        return isGround ? kGroundFloorHeight + static_cast<float>(floors - 1) * floorHeight
                        : static_cast<float>(floors) * floorHeight;
    }
};

// -----------------------------------------------------------------------------
//  Damage / debris / signs
// -----------------------------------------------------------------------------
struct DebrisChunk {
    float   pos[3];       // WORLD position
    float   size[3];      // full extents (m)
    float   velocity[3];  // WORLD m/s
    uint8_t materialID;   // same slot IDs as BuildingVertex.color[3]
};

// Text sign / billboard descriptor (building-local) so the engine can overlay real fonts/art.
// The generator also bakes pixel-font emissive geometry for the shop signs at LOD0.
struct SignInfo {
    std::string text;
    float       center[3]   = {0, 0, 0};
    float       right[3]    = {1, 0, 0};
    float       up[3]       = {0, 1, 0};
    float       normal[3]   = {0, 0, -1};
    float       width       = 1.0f;
    float       height      = 1.0f;
    float       emissive[3] = {1, 1, 1};
    bool        isBillboard = false;
    bool        isInterior  = false;
};

// -----------------------------------------------------------------------------
//  Parameters
// -----------------------------------------------------------------------------
struct BuildingParams {
    DistrictStyle style          = DistrictStyle::ModernBalconyHighRise;
    uint32_t      seed           = 1;
    float         position[3]    = {0.0f, 0.0f, 0.0f};  // world position of footprint centre at street level
    float         yawRadians     = 0.0f;
    float         footprintWidth = 0.0f;  // X extent in meters, 0 = automatic for the style
    float         footprintDepth = 0.0f;  // Z extent in meters, 0 = automatic for the style
    int           floors         = 0;     // total floors, 0 = automatic
    float         litFraction    = 0.55f; // fraction of upper-floor rooms lit at night [0,1]
};

struct CityParams {
    uint32_t seed          = 2026;
    int      blocksX       = 5;
    int      blocksZ       = 5;
    float    blockSize     = 76.0f;   // lot size per block (m)
    float    streetWidth   = 22.0f;   // gap between blocks (m)
    float    origin[3]     = {0.0f, 0.0f, 0.0f};
    float    litFraction   = 0.55f;
    bool     waterfrontRow = true;    // first Z row becomes a warehouse/port strip
};

// -----------------------------------------------------------------------------
//  Building
// -----------------------------------------------------------------------------
namespace detail {
class Factory;
class MeshEmitter;
}  // namespace detail

class Building {
public:
    Building() = default;

    // Builds structure, cells and all three LOD meshes.
    static Building Generate(const BuildingParams& params);

    // Mesh access (building-local space).
    const MeshData& GetMesh(LODLevel lod) const { return lod_[static_cast<int>(lod)]; }

    // Ground-floor shop glass, split out of the opaque mesh so the editor can
    // draw it in a blended pass and the modelled interior reads through it.
    const MeshData& GetGlassMesh(LODLevel lod) const {
        return lodGlass_[static_cast<int>(lod)];
    }

    // Applies an impact (WORLD space). Shatters glass, breaches walls/slabs, drops unsupported
    // balconies/slabs, rebuilds this building's 3 LOD meshes and returns the spawned debris.
    std::vector<DebrisChunk> ApplyImpactDamage(const float impactPos[3], float radius, float impulse);

    void RebuildMeshes();

    // Info.
    const BuildingParams&         Params() const { return params_; }
    const std::vector<Tier>&      Tiers() const { return tiers_; }
    const std::vector<RoofProp>&  RoofProps() const { return roofProps_; }
    const std::vector<SignInfo>&  Signs() const { return signs_; }
    ShopTheme                     Theme() const { return theme_; }
    void  LocalBounds(float outMin[3], float outMax[3]) const;
    void  WorldBounds(float outMin[3], float outMax[3]) const;   // conservative AABB (handles yaw)
    float TotalHeight() const { return height_; }
    int   FloorCount() const;
    float Integrity() const;  // 0..1 : fraction of structural cells still standing
    void  LocalToWorld(const float local[3], float world[3]) const;
    void  WorldToLocal(const float world[3], float local[3]) const;

private:
    friend class detail::Factory;
    friend class detail::MeshEmitter;
    friend class BuildingGenerator;

    bool ApplyImpactInternal(const float impactWorld[3], float radius, float impulse,
                             std::size_t debrisBudget, std::vector<DebrisChunk>& out);

    BuildingParams            params_;
    std::vector<Tier>         tiers_;
    std::vector<RoofProp>     roofProps_;
    std::vector<SignInfo>     signs_;
    ShopTheme                 theme_ = ShopTheme::Bank;
    MeshData                  lod_[3];
    MeshData                  lodGlass_[3];
    float                     bmin_[3] = {0, 0, 0};
    float                     bmax_[3] = {0, 0, 0};
    float                     height_  = 0.0f;
    uint32_t                  damageCounter_ = 0;
    std::size_t               structuralTotal_ = 0;
};

// -----------------------------------------------------------------------------
//  BuildingGenerator : owns every building of the streamed city
// -----------------------------------------------------------------------------
class BuildingGenerator {
public:
    uint32_t AddBuilding(const BuildingParams& params);
    std::vector<uint32_t> GenerateCity(const CityParams& params);

    std::size_t     BuildingCount() const { return buildings_.size(); }
    const Building& Get(uint32_t id) const { return buildings_[id]; }
    const MeshData& GetMesh(uint32_t id, LODLevel lod) const { return buildings_[id].GetMesh(lod); }
    const MeshData& GetGlassMesh(uint32_t id, LODLevel lod) const {
        return buildings_[id].GetGlassMesh(lod);
    }

    // Distance-based LOD selection (camera in WORLD space).
    LODLevel SelectLOD(uint32_t id, const float cameraPos[3],
                       float lod0Distance = 110.0f, float lod1Distance = 320.0f) const;

    // World-space impact against every building in range. Returns all spawned debris
    // (capped at 512 chunks per call). DamagedBuildings() lists ids whose meshes changed.
    std::vector<DebrisChunk> ApplyImpactDamage(const float impactPos[3], float radius, float impulse);
    const std::vector<uint32_t>& DamagedBuildings() const { return lastDamaged_; }

    void Clear() { buildings_.clear(); lastDamaged_.clear(); }

private:
    std::vector<Building>  buildings_;
    std::vector<uint32_t>  lastDamaged_;
};

}  // namespace ag3d

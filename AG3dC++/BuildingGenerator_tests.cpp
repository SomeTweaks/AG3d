// Regression test: procedural building meshes must use the D3D12 default
// front-face winding (CullMode = BACK, FrontCounterClockwise = FALSE).
//
// With a left-handed view/projection, a front face is clockwise in NDC, i.e.
// its signed screen-space area is negative. The renderer relies on this for
// both GetMesh() (opaque) and GetGlassMesh() (blended storefronts), so every
// triangle is checked from the side its vertex normals point toward.

#include "src/PCG/BuildingGenerator.h"

#include <cmath>
#include <cstdlib>
#include <vector>

using namespace ag3d;

namespace {

struct V3 {
    float x, y, z;
};

V3 Sub(const V3& a, const V3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 Add(const V3& a, const V3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 Scale(const V3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Cross(const V3& a, const V3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}
float Length(const V3& a) { return std::sqrt(Dot(a, a)); }
V3 Normalize(const V3& a) {
    const float len = Length(a);
    return len > 1.0e-6f ? Scale(a, 1.0f / len) : V3{0, 0, 0};
}
V3 FromVertex(const BuildingVertex& v) {
    return {v.pos[0], v.pos[1], v.pos[2]};
}
V3 VertexNormal(const BuildingVertex& v) {
    return {v.normal[0], v.normal[1], v.normal[2]};
}

void Require(bool condition) {
    if (!condition)
        std::abort();
}

bool IsFrontFacing(const BuildingVertex& a, const BuildingVertex& b,
                   const BuildingVertex& c) {
    V3 normal = Normalize(Add(Add(VertexNormal(a), VertexNormal(b)),
                              VertexNormal(c)));
    if (Length(normal) < 0.5f)
        return true;  // degenerate / cancelling normals: nothing to check

    const V3 pa = FromVertex(a);
    const V3 pb = FromVertex(b);
    const V3 pc = FromVertex(c);
    const V3 centre = Scale(Add(Add(pa, pb), pc), 1.0f / 3.0f);

    // Eye on the side the surface is meant to be seen from.
    const V3 eye = Add(centre, Scale(normal, 100.0f));
    const V3 forward = Normalize(Sub(centre, eye));
    V3 up = {0.0f, 1.0f, 0.0f};
    if (std::fabs(Dot(up, forward)) > 0.9f)
        up = {1.0f, 0.0f, 0.0f};
    const V3 right = Normalize(Cross(up, forward));
    const V3 viewUp = Cross(forward, right);

    auto ndc = [&](const V3& p, float& x, float& y) {
        const V3 rel = Sub(p, eye);
        const float z = Dot(rel, forward);
        Require(z > 1.0e-4f);
        x = Dot(rel, right) / z;
        y = Dot(rel, viewUp) / z;
    };
    float ax = 0, ay = 0, bx = 0, by = 0, cx = 0, cy = 0;
    ndc(pa, ax, ay);
    ndc(pb, bx, by);
    ndc(pc, cx, cy);
    const float area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
    return area < -1.0e-7f;
}

void ValidateMesh(const MeshData& mesh) {
    Require(mesh.indices.size() % 3 == 0);
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        Require(mesh.indices[i + 0] < mesh.vertices.size());
        Require(mesh.indices[i + 1] < mesh.vertices.size());
        Require(mesh.indices[i + 2] < mesh.vertices.size());
        Require(IsFrontFacing(mesh.vertices[mesh.indices[i + 0]],
                              mesh.vertices[mesh.indices[i + 1]],
                              mesh.vertices[mesh.indices[i + 2]]));
    }
}

}  // namespace

int main() {
    // Styles 0..3: legacy districts
    // Styles 4..8: Miami downtown archetypes (DiagonalSlopedGlass, WhiteRibbedPodium,
    //              CantileveredCrown, CurvedSail, LimestoneBlock).
    // Styles 9..13: v22 facade archetypes (MiamiArtDeco, ModernGlassTower,
    //               BrickWalkUp, ArtNouveau, Brutalist).
    // All downtown (4..8) and v22 (9..13) styles are non-destructible.
    for (int style = 0; style < 14; ++style) {
        for (int seed = 1; seed <= 3; ++seed) {
            BuildingParams params;
            params.style = static_cast<DistrictStyle>(style);
            params.seed = static_cast<std::uint32_t>(seed) * 7919u;
            params.position[0] = static_cast<float>(seed) * 40.0f;
            params.position[2] = static_cast<float>(style) * 30.0f;
            params.footprintWidth = 24.0f;
            params.footprintDepth = 18.0f;
            params.floors = 10;

            Building building = Building::Generate(params);
            for (int lod = 0; lod < 3; ++lod) {
                const LODLevel level = static_cast<LODLevel>(lod);
                const MeshData& opaque = building.GetMesh(level);
                const MeshData& glass = building.GetGlassMesh(level);
                Require(!opaque.indices.empty());
                ValidateMesh(opaque);
                ValidateMesh(glass);
            }
            Require(!building.GetMesh(LODLevel::LOD0).indices.empty());
            Require(!building.GetGlassMesh(LODLevel::LOD0).indices.empty());

            // Monotonic tier tapering: every upper tier footprint must be a
            // subset of the tier below (no narrow-stem bugs, no holes).
            const auto& tiers = building.Tiers();
            for (std::size_t ti = 1; ti < tiers.size(); ++ti) {
                Require(tiers[ti].x0 >= tiers[ti - 1].x0 - 1.0e-3f);
                Require(tiers[ti].x1 <= tiers[ti - 1].x1 + 1.0e-3f);
                Require(tiers[ti].z0 >= tiers[ti - 1].z0 - 1.0e-3f);
                Require(tiers[ti].z1 <= tiers[ti - 1].z1 + 1.0e-3f);
            }

            // Downtown (4..8) and v22 (9..13) archetypes are indestructible:
            // an impact must not open holes, spawn debris or change the meshes.
            if (style >= 4) {
                const float impact[3] = {params.position[0], 5.0f,
                                         params.position[2]};
                const MeshData before = building.GetMesh(LODLevel::LOD0);
                Require(building.ApplyImpactDamage(impact, 30.0f, 2500.0f)
                            .empty());
                const MeshData& after = building.GetMesh(LODLevel::LOD0);
                Require(after.indices.size() == before.indices.size());
            }
        }
    }
    return 0;
}

#include "ReHumanMesh.h"
#include "ReHumanSkeleton.h"
#include "ReHumanTypes.h"

#include "../../src/Assets/ModelImporter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace ag3d::rehuman {
namespace {

// ---------------------------------------------------------------------------
// GLB Base Template Loader
// Loads the sculpted base human from GLB files using the engine's gltf loader
// ---------------------------------------------------------------------------
bool LoadGLBTemplate(const std::string& filepath, ReHumanOBJMesh& outMesh) {
    if (!std::filesystem::exists(filepath))
        return false;

    ag3d::assets::ModelData modelData;
    if (!ag3d::assets::ImportModel(filepath, modelData))
        return false;

    if (modelData.meshes.empty())
        return false;

    // Use the largest mesh as the base template
    size_t maxVerts = 0;
    const ag3d::assets::MeshResult* baseMesh = nullptr;
    for (const auto& mesh : modelData.meshes) {
        if (mesh.positions.size() > maxVerts) {
            maxVerts = mesh.positions.size();
            baseMesh = &mesh;
        }
    }

    if (!baseMesh)
        return false;

    // Convert MeshResult to ReHumanOBJMesh
    outMesh.vertices.reserve(baseMesh->positions.size());
    for (size_t i = 0; i < baseMesh->positions.size(); ++i) {
        ReHumanOBJVertex vert{};
        vert.position = baseMesh->positions[i];
        if (i < baseMesh->normals.size()) {
            vert.normal = baseMesh->normals[i];
        } else {
            vert.normal = {0.0f, 1.0f, 0.0f};
        }
        if (i < baseMesh->texcoords.size()) {
            vert.uv = baseMesh->texcoords[i];
        }
        outMesh.vertices.push_back(vert);
    }
    outMesh.indices = baseMesh->indices;

    // Calculate bounds
    if (!outMesh.vertices.empty()) {
        float yMin = std::numeric_limits<float>::max();
        float yMax = std::numeric_limits<float>::lowest();
        for (const auto& v : outMesh.vertices) {
            yMin = std::min(yMin, v.position.y);
            yMax = std::max(yMax, v.position.y);
        }
        outMesh.boundsYMin = yMin;
        outMesh.boundsHeight = yMax - yMin;
    }

    return !outMesh.vertices.empty();
}

// ---------------------------------------------------------------------------
// Base Template OBJ Parser
// Parses triangulated OBJ with v, vt, vn, and f (v/vt/vn) indices
// ---------------------------------------------------------------------------
bool ParseOBJTriangulated(const std::string& filepath, ReHumanOBJMesh& outMesh) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
        return false;
    }

    std::vector<Vector3> positions;
    std::vector<Vector3> normals;
    std::vector<Vector2> uvs;

    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;

        // Vertex: v x y z
        if (line.rfind("v ", 0) == 0) {
            float x, y, z;
            if (sscanf_s(line.c_str() + 2, "%f %f %f", &x, &y, &z) == 3) {
                positions.push_back({x, y, z});
            }
        }
        // Texture coord: vt u v
        else if (line.rfind("vt ", 0) == 0) {
            float u, v;
            if (sscanf_s(line.c_str() + 3, "%f %f", &u, &v) == 2) {
                uvs.push_back({u, 1.0f - v}); // Flip V for D3D
            }
        }
        // Normal: vn x y z
        else if (line.rfind("vn ", 0) == 0) {
            float x, y, z;
            if (sscanf_s(line.c_str() + 3, "%f %f %f", &x, &y, &z) == 3) {
                normals.push_back(Normalize(Vector3{x, y, z}));
            }
        }
    }

    // Re-read to build vertices from face data, de-duplicating v/vt/vn tuples.
    file.clear();
    file.seekg(0);
    std::map<std::tuple<int, int, int>, std::uint32_t> vertexCache;

    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (line.rfind("f ", 0) != 0) continue;

        int vi[3], vti[3], vni[3];
        if (sscanf_s(line.c_str() + 2, "%d/%d/%d %d/%d/%d %d/%d/%d",
                     &vi[0], &vti[0], &vni[0],
                     &vi[1], &vti[1], &vni[1],
                     &vi[2], &vti[2], &vni[2]) == 9) {
            for (int i = 0; i < 3; ++i) {
                auto key = std::make_tuple(vi[i], vti[i], vni[i]);
                auto it = vertexCache.find(key);
                if (it != vertexCache.end()) {
                    outMesh.indices.push_back(it->second);
                } else {
                    ReHumanOBJVertex vert{};
                    if (vi[i] > 0 && vi[i] <= static_cast<int>(positions.size())) {
                        vert.position = positions[vi[i] - 1];
                    }
                    if (vti[i] > 0 && vti[i] <= static_cast<int>(uvs.size())) {
                        vert.uv = uvs[vti[i] - 1];
                    }
                    if (vni[i] > 0 && vni[i] <= static_cast<int>(normals.size())) {
                        vert.normal = normals[vni[i] - 1];
                    } else {
                        vert.normal = Vector3{0.0f, 1.0f, 0.0f};
                    }
                    const std::uint32_t vertIdx = static_cast<std::uint32_t>(outMesh.vertices.size());
                    outMesh.vertices.push_back(vert);
                    vertexCache[key] = vertIdx;
                    outMesh.indices.push_back(vertIdx);
                }
            }
        }
    }

    return !outMesh.vertices.empty();
}

struct BoneWeight {
    ReHumanBone bone = ReHumanBone::Root;
    float weight = 0.0f;
};

using Weights = std::array<BoneWeight, 4>;

[[nodiscard]] Weights Single(ReHumanBone bone) noexcept {
    Weights result{};
    result[0] = {bone, 1.0f};
    return result;
}

[[nodiscard]] Weights Blend2(ReHumanBone a, ReHumanBone b, float t) noexcept {
    Weights result{};
    const float blend = Saturate(t);
    result[0] = {a, 1.0f - blend};
    result[1] = {b, blend};
    return result;
}

[[nodiscard]] Weights FromCandidates(const Vector3& point,
                                     const ReHumanSkeleton& skeleton,
                                     const std::vector<ReHumanBone>& candidates) {
    Weights result{};
    std::array<BoneWeight, 16> raw{};
    const std::size_t count = std::min(candidates.size(), raw.size());
    for (std::size_t index = 0; index < count; ++index) {
        const float distanceSquared = skeleton.DistanceSquaredToBone(point, candidates[index]);
        const float weight = 1.0f / ((distanceSquared + 0.0009f) * (distanceSquared + 0.0009f));
        raw[index] = {candidates[index], weight};
    }
    std::sort(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(count),
              [](const BoneWeight& lhs, const BoneWeight& rhs) {
                  return lhs.weight > rhs.weight;
              });
    for (std::size_t index = 0; index < 4; ++index) {
        result[index] = raw[index];
    }
    return result;
}

[[nodiscard]] Vector4 HairColor(const ReHumanDescriptor& d, float variation = 0.0f) {
    const float grey = Saturate(d.hairGrey + variation);
    const float red = Lerp(d.hairColor.x, 0.72f, grey);
    const float green = Lerp(d.hairColor.y, 0.70f, grey);
    const float blue = Lerp(d.hairColor.z, 0.68f, grey);
    return {red, green, blue, 1.0f};
}

[[nodiscard]] Vector4 SkinColor(const ReHumanDescriptor& d) {
    return {d.skinColor.x, d.skinColor.y, d.skinColor.z, 1.0f};
}

struct MeshBuilder {
    const ReHumanSkeleton& skeleton;
    const ReHumanDescriptor& descriptor;
    const ReHumanMeshDensity& density;
    ReHumanMesh mesh;

    bool inSubmesh = false;
    std::string submeshName;
    ReHumanMaterialSlot submeshMaterial = ReHumanMaterialSlot::Skin;
    std::uint32_t submeshStart = 0;

    MeshBuilder(const ReHumanSkeleton& skeletonIn,
                const ReHumanDescriptor& descriptorIn,
                const ReHumanMeshDensity& densityIn)
        : skeleton(skeletonIn), descriptor(descriptorIn), density(densityIn) {}

    void Begin(const std::string& name, ReHumanMaterialSlot material) {
        End();
        inSubmesh = true;
        submeshName = name;
        submeshMaterial = material;
        submeshStart = static_cast<std::uint32_t>(mesh.indices.size());
    }

    void End() {
        if (!inSubmesh) {
            return;
        }
        const std::uint32_t end = static_cast<std::uint32_t>(mesh.indices.size());
        if (end > submeshStart) {
            ReHumanSubmesh submesh;
            submesh.name = submeshName;
            submesh.material = submeshMaterial;
            submesh.indexStart = submeshStart;
            submesh.indexCount = end - submeshStart;
            mesh.submeshes.push_back(std::move(submesh));
        }
        inSubmesh = false;
    }

    std::uint32_t Vertex(const Vector3& position, const Vector2& uv,
                         const Weights& weights,
                         const Vector4& color = Vector4{1.0f, 1.0f, 1.0f, 1.0f}) {
        std::array<BoneWeight, 4> sorted = weights;
        for (BoneWeight& entry : sorted) {
            if (!(entry.weight > 0.0f)) {
                entry.weight = 0.0f;
            }
        }
        std::sort(sorted.begin(), sorted.end(),
                  [](const BoneWeight& lhs, const BoneWeight& rhs) {
                      return lhs.weight > rhs.weight;
                  });
        float total = 0.0f;
        for (const BoneWeight& entry : sorted) {
            total += entry.weight;
        }
        ReHumanVertex vertex;
        vertex.position = position;
        vertex.uv = uv;
        vertex.color = color;
        if (total <= kEpsilon) {
            vertex.boneIndices[0] = static_cast<std::uint32_t>(BoneIndex(ReHumanBone::Root));
            vertex.boneWeights[0] = 1.0f;
        } else {
            for (std::size_t index = 0; index < 4; ++index) {
                vertex.boneIndices[index] = static_cast<std::uint32_t>(BoneIndex(sorted[index].bone));
                vertex.boneWeights[index] = sorted[index].weight / total;
            }
        }
        mesh.vertices.push_back(vertex);
        return static_cast<std::uint32_t>(mesh.vertices.size() - 1);
    }

    void Triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        mesh.indices.push_back(a);
        mesh.indices.push_back(b);
        mesh.indices.push_back(c);
    }

    void Quad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
        Triangle(a, b, c);
        Triangle(a, c, d);
    }

    void HorizontalLoft(const std::vector<Vector3>& centers,
                        const std::vector<Vector2>& radii,
                        int segments,
                        const std::vector<ReHumanBone>& candidates,
                        const Vector4& color,
                        bool capStart,
                        bool capEnd) {
        if (centers.size() < 2 || radii.size() != centers.size() || segments < 3) {
            return;
        }
        std::vector<std::vector<std::uint32_t>> rings(centers.size());
        for (std::size_t ring = 0; ring < centers.size(); ++ring) {
            rings[ring].resize(static_cast<std::size_t>(segments));
            for (int segment = 0; segment < segments; ++segment) {
                const float angle = kTwoPi * static_cast<float>(segment)
                                  / static_cast<float>(segments);
                const Vector3 point{
                    centers[ring].x + std::cos(angle) * radii[ring].x,
                    centers[ring].y,
                    centers[ring].z + std::sin(angle) * radii[ring].y,
                };
                rings[ring][static_cast<std::size_t>(segment)] = Vertex(
                    point,
                    {static_cast<float>(segment) / static_cast<float>(segments),
                     static_cast<float>(ring) / static_cast<float>(centers.size() - 1)},
                    FromCandidates(point, skeleton, candidates), color);
            }
        }
        for (std::size_t ring = 0; ring + 1 < rings.size(); ++ring) {
            for (int segment = 0; segment < segments; ++segment) {
                const int next = (segment + 1) % segments;
                const std::uint32_t a = rings[ring][static_cast<std::size_t>(segment)];
                const std::uint32_t b = rings[ring][static_cast<std::size_t>(next)];
                const std::uint32_t c = rings[ring + 1][static_cast<std::size_t>(next)];
                const std::uint32_t d = rings[ring + 1][static_cast<std::size_t>(segment)];
                Triangle(a, c, b);
                Triangle(a, d, c);
            }
        }
        if (capStart) {
            const std::uint32_t center = Vertex(centers.front(), {0.5f, 0.0f},
                FromCandidates(centers.front(), skeleton, candidates), color);
            for (int segment = 0; segment < segments; ++segment) {
                const int next = (segment + 1) % segments;
                Triangle(center, rings.front()[static_cast<std::size_t>(next)],
                         rings.front()[static_cast<std::size_t>(segment)]);
            }
        }
        if (capEnd) {
            const std::uint32_t center = Vertex(centers.back(), {0.5f, 1.0f},
                FromCandidates(centers.back(), skeleton, candidates), color);
            for (int segment = 0; segment < segments; ++segment) {
                const int next = (segment + 1) % segments;
                Triangle(center, rings.back()[static_cast<std::size_t>(segment)],
                         rings.back()[static_cast<std::size_t>(next)]);
            }
        }
    }

    void Tube(const std::vector<Vector3>& path,
              const std::vector<float>& radii,
              const std::vector<Weights>& weights,
              int radialSegments,
              const Vector4& color,
              bool capStart = true,
              bool capEnd = true) {
        if (path.size() < 2 || radii.size() != path.size() || weights.size() != path.size()
            || radialSegments < 3) {
            return;
        }
        std::vector<std::vector<std::uint32_t>> rings(path.size());
        for (std::size_t index = 0; index < path.size(); ++index) {
            const Vector3 previous = path[index == 0 ? 0 : index - 1];
            const Vector3 next = path[index + 1 >= path.size() ? path.size() - 1 : index + 1];
            const Vector3 tangent = Normalize(next - previous, {0.0f, 1.0f, 0.0f});
            const Vector3 u = AnyOrthogonal(tangent);
            const Vector3 v = Cross(tangent, u);
            rings[index].resize(static_cast<std::size_t>(radialSegments));
            for (int segment = 0; segment < radialSegments; ++segment) {
                const float angle = kTwoPi * static_cast<float>(segment)
                                  / static_cast<float>(radialSegments);
                const Vector3 point = path[index]
                    + u * (std::cos(angle) * radii[index])
                    + v * (std::sin(angle) * radii[index]);
                rings[index][static_cast<std::size_t>(segment)] = Vertex(
                    point,
                    {static_cast<float>(segment) / static_cast<float>(radialSegments),
                     static_cast<float>(index) / static_cast<float>(path.size() - 1)},
                    weights[index], color);
            }
        }
        for (std::size_t index = 0; index + 1 < rings.size(); ++index) {
            for (int segment = 0; segment < radialSegments; ++segment) {
                const int next = (segment + 1) % radialSegments;
                const std::uint32_t a = rings[index][static_cast<std::size_t>(segment)];
                const std::uint32_t b = rings[index][static_cast<std::size_t>(next)];
                const std::uint32_t c = rings[index + 1][static_cast<std::size_t>(next)];
                const std::uint32_t d = rings[index + 1][static_cast<std::size_t>(segment)];
                Triangle(a, c, b);
                Triangle(a, d, c);
            }
        }
        if (capStart) {
            const std::uint32_t center = Vertex(path.front(), {0.5f, 0.0f},
                                                weights.front(), color);
            for (int segment = 0; segment < radialSegments; ++segment) {
                const int next = (segment + 1) % radialSegments;
                Triangle(center, rings.front()[static_cast<std::size_t>(next)],
                         rings.front()[static_cast<std::size_t>(segment)]);
            }
        }
        if (capEnd) {
            const std::uint32_t center = Vertex(path.back(), {0.5f, 1.0f},
                                                weights.back(), color);
            for (int segment = 0; segment < radialSegments; ++segment) {
                const int next = (segment + 1) % radialSegments;
                Triangle(center, rings.back()[static_cast<std::size_t>(segment)],
                         rings.back()[static_cast<std::size_t>(next)]);
            }
        }
    }

    void Ellipsoid(const Vector3& center,
                   const Vector3& radii,
                   int segments,
                   int rings,
                   const Weights& weights,
                   const Vector4& color,
                   const std::function<Vector3(const Vector3&)>& deform = {}) {
        segments = std::max(segments, 6);
        rings = std::max(rings, 4);
        auto transform = [&](Vector3 point) {
            if (deform) {
                point = deform(point);
            }
            return point;
        };
        const std::uint32_t top = Vertex(transform(center + Vector3{0.0f, radii.y, 0.0f}),
                                         {0.5f, 0.0f}, weights, color);
        std::vector<std::vector<std::uint32_t>> ringVertices(static_cast<std::size_t>(rings - 1));
        for (int ring = 1; ring < rings; ++ring) {
            const float theta = kPi * static_cast<float>(ring) / static_cast<float>(rings);
            const float sinTheta = std::sin(theta);
            const float cosTheta = std::cos(theta);
            ringVertices[static_cast<std::size_t>(ring - 1)].resize(static_cast<std::size_t>(segments));
            for (int segment = 0; segment < segments; ++segment) {
                const float phi = kTwoPi * static_cast<float>(segment)
                                / static_cast<float>(segments);
                const Vector3 point = center + Vector3{
                    radii.x * sinTheta * std::cos(phi),
                    radii.y * cosTheta,
                    radii.z * sinTheta * std::sin(phi),
                };
                ringVertices[static_cast<std::size_t>(ring - 1)][static_cast<std::size_t>(segment)] =
                    Vertex(transform(point),
                           {static_cast<float>(segment) / static_cast<float>(segments),
                            static_cast<float>(ring) / static_cast<float>(rings)},
                           weights, color);
            }
        }
        const std::uint32_t bottom = Vertex(transform(center - Vector3{0.0f, radii.y, 0.0f}),
                                            {0.5f, 1.0f}, weights, color);

        for (int segment = 0; segment < segments; ++segment) {
            const int next = (segment + 1) % segments;
            Triangle(top, ringVertices.front()[static_cast<std::size_t>(next)],
                     ringVertices.front()[static_cast<std::size_t>(segment)]);
        }
        for (std::size_t ring = 0; ring + 1 < ringVertices.size(); ++ring) {
            for (int segment = 0; segment < segments; ++segment) {
                const int next = (segment + 1) % segments;
                const std::uint32_t a = ringVertices[ring][static_cast<std::size_t>(segment)];
                const std::uint32_t b = ringVertices[ring][static_cast<std::size_t>(next)];
                const std::uint32_t c = ringVertices[ring + 1][static_cast<std::size_t>(next)];
                const std::uint32_t d = ringVertices[ring + 1][static_cast<std::size_t>(segment)];
                Triangle(a, b, c);
                Triangle(a, c, d);
            }
        }
        for (int segment = 0; segment < segments; ++segment) {
            const int next = (segment + 1) % segments;
            Triangle(bottom, ringVertices.back()[static_cast<std::size_t>(segment)],
                     ringVertices.back()[static_cast<std::size_t>(next)]);
        }
    }

    void Disc(const Vector3& center,
              const Vector3& normal,
              float radius,
              int segments,
              const Weights& weights,
              const Vector4& color) {
        const Vector3 n = Normalize(normal, {0.0f, 0.0f, 1.0f});
        const Vector3 u = AnyOrthogonal(n);
        const Vector3 v = Cross(n, u);
        const std::uint32_t centerIndex = Vertex(center, {0.5f, 0.5f}, weights, color);
        std::vector<std::uint32_t> ring(static_cast<std::size_t>(segments));
        for (int segment = 0; segment < segments; ++segment) {
            const float angle = kTwoPi * static_cast<float>(segment)
                              / static_cast<float>(segments);
            const Vector3 point = center + u * (std::cos(angle) * radius)
                                         + v * (std::sin(angle) * radius);
            ring[static_cast<std::size_t>(segment)] = Vertex(
                point, {0.5f + std::cos(angle) * 0.5f, 0.5f + std::sin(angle) * 0.5f},
                weights, color);
        }
        for (int segment = 0; segment < segments; ++segment) {
            const int next = (segment + 1) % segments;
            Triangle(centerIndex, ring[static_cast<std::size_t>(segment)],
                     ring[static_cast<std::size_t>(next)]);
        }
    }

    void Box(const Vector3& center,
             const Vector3& halfExtents,
             const Weights& weights,
             const Vector4& color,
             const Quat& rotation = Quat::Identity()) {
        std::array<Vector3, 8> points{};
        for (int index = 0; index < 8; ++index) {
            const Vector3 local{
                (index & 1) ? halfExtents.x : -halfExtents.x,
                (index & 2) ? halfExtents.y : -halfExtents.y,
                (index & 4) ? halfExtents.z : -halfExtents.z,
            };
            points[static_cast<std::size_t>(index)] = center + rotation.Rotate(local);
        }
        std::array<std::uint32_t, 8> indices{};
        for (int index = 0; index < 8; ++index) {
            indices[static_cast<std::size_t>(index)] = Vertex(
                points[static_cast<std::size_t>(index)],
                {static_cast<float>(index & 1), static_cast<float>((index >> 1) & 1)},
                weights, color);
        }
        const std::uint32_t faces[6][4] = {
            {0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4},
            {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5},
        };
        for (const auto& face : faces) {
            Quad(indices[face[0]], indices[face[1]], indices[face[2]], indices[face[3]]);
        }
    }

    void Torus(const Vector3& center,
               const Vector3& normal,
               float majorRadius,
               float minorRadius,
               int majorSegments,
               int minorSegments,
               const Weights& weights,
               const Vector4& color) {
        const Vector3 n = Normalize(normal, {0.0f, 1.0f, 0.0f});
        const Vector3 u = AnyOrthogonal(n);
        const Vector3 v = Cross(n, u);
        std::vector<std::vector<std::uint32_t>> rings(static_cast<std::size_t>(majorSegments));
        for (int major = 0; major < majorSegments; ++major) {
            const float majorAngle = kTwoPi * static_cast<float>(major)
                                   / static_cast<float>(majorSegments);
            const Vector3 ringCenter = center + u * (std::cos(majorAngle) * majorRadius)
                                               + v * (std::sin(majorAngle) * majorRadius);
            const Vector3 tangent = Normalize(-u * std::sin(majorAngle)
                                               + v * std::cos(majorAngle), {1.0f, 0.0f, 0.0f});
            const Vector3 side = Normalize(ringCenter - center, u);
            rings[static_cast<std::size_t>(major)].resize(static_cast<std::size_t>(minorSegments));
            for (int minor = 0; minor < minorSegments; ++minor) {
                const float minorAngle = kTwoPi * static_cast<float>(minor)
                                       / static_cast<float>(minorSegments);
                const Vector3 point = ringCenter
                    + side * (std::cos(minorAngle) * minorRadius)
                    + tangent * (std::sin(minorAngle) * minorRadius);
                rings[static_cast<std::size_t>(major)][static_cast<std::size_t>(minor)] = Vertex(
                    point,
                    {static_cast<float>(major) / static_cast<float>(majorSegments),
                     static_cast<float>(minor) / static_cast<float>(minorSegments)},
                    weights, color);
            }
        }
        for (int major = 0; major < majorSegments; ++major) {
            const int nextMajor = (major + 1) % majorSegments;
            for (int minor = 0; minor < minorSegments; ++minor) {
                const int nextMinor = (minor + 1) % minorSegments;
                const std::uint32_t a = rings[static_cast<std::size_t>(major)][static_cast<std::size_t>(minor)];
                const std::uint32_t b = rings[static_cast<std::size_t>(major)][static_cast<std::size_t>(nextMinor)];
                const std::uint32_t c = rings[static_cast<std::size_t>(nextMajor)][static_cast<std::size_t>(nextMinor)];
                const std::uint32_t d = rings[static_cast<std::size_t>(nextMajor)][static_cast<std::size_t>(minor)];
                Triangle(a, c, b);
                Triangle(a, d, c);
            }
        }
    }

    void Finish() {
        End();
        mesh.bounds.minimum = {std::numeric_limits<float>::max(),
                               std::numeric_limits<float>::max(),
                               std::numeric_limits<float>::max()};
        mesh.bounds.maximum = {-std::numeric_limits<float>::max(),
                               -std::numeric_limits<float>::max(),
                               -std::numeric_limits<float>::max()};
        for (ReHumanVertex& vertex : mesh.vertices) {
            mesh.bounds.minimum = Min(mesh.bounds.minimum, vertex.position);
            mesh.bounds.maximum = Max(mesh.bounds.maximum, vertex.position);
        }
        std::vector<Vector3> normals(mesh.vertices.size(), Vector3{0.0f, 0.0f, 0.0f});
        for (std::size_t index = 0; index + 2 < mesh.indices.size(); index += 3) {
            const std::uint32_t ia = mesh.indices[index];
            const std::uint32_t ib = mesh.indices[index + 1];
            const std::uint32_t ic = mesh.indices[index + 2];
            if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) {
                continue;
            }
            const Vector3& a = mesh.vertices[ia].position;
            const Vector3& b = mesh.vertices[ib].position;
            const Vector3& c = mesh.vertices[ic].position;
            const Vector3 faceNormal = Cross(b - a, c - a);
            normals[ia] += faceNormal;
            normals[ib] += faceNormal;
            normals[ic] += faceNormal;
        }
        for (std::size_t index = 0; index < mesh.vertices.size(); ++index) {
            Vector3 normal = Normalize(normals[index], {0.0f, 1.0f, 0.0f});
            mesh.vertices[index].normal = normal;
            const Vector3 tangent = AnyOrthogonal(normal);
            mesh.vertices[index].tangent = {tangent.x, tangent.y, tangent.z, 1.0f};
        }
    }
};

[[nodiscard]] Vector3 LerpPoint(const Vector3& a, const Vector3& b, float t) {
    return Lerp(a, b, Saturate(t));
}

[[nodiscard]] std::vector<Vector3> SubdivideSegment(const Vector3& a, const Vector3& b, int steps) {
    std::vector<Vector3> points;
    steps = std::max(steps, 1);
    points.reserve(static_cast<std::size_t>(steps) + 1);
    for (int index = 0; index <= steps; ++index) {
        points.push_back(LerpPoint(a, b, static_cast<float>(index) / static_cast<float>(steps)));
    }
    return points;
}

[[nodiscard]] std::vector<float> RadiusCurve(float start, float end, int steps) {
    std::vector<float> radii;
    steps = std::max(steps, 1);
    radii.reserve(static_cast<std::size_t>(steps) + 1);
    for (int index = 0; index <= steps; ++index) {
        const float t = static_cast<float>(index) / static_cast<float>(steps);
        radii.push_back(Lerp(start, end, t));
    }
    return radii;
}

[[nodiscard]] Vector3 DeformHeadPoint(const Vector3& point,
                                      const Vector3& center,
                                      const Vector3& radii,
                                      const ReHumanDescriptor& d,
                                      const ReHumanMetrics& m) {
    Vector3 local = point - center;
    const float nx = local.x / std::max(radii.x, kEpsilon);
    const float ny = local.y / std::max(radii.y, kEpsilon);
    const float nz = local.z / std::max(radii.z, kEpsilon);

    float faceWidth = 1.0f;
    float jaw = 1.0f;
    float chin = 0.0f;
    float cheek = 0.0f;
    float brow = 0.0f;
    float forehead = 0.0f;

    switch (d.faceShape) {
    case FaceShape::Round:
        faceWidth += 0.08f;
        jaw += 0.04f;
        cheek += 0.05f;
        break;
    case FaceShape::Square:
        jaw += 0.12f;
        chin += 0.03f;
        break;
    case FaceShape::Heart:
        faceWidth += 0.04f;
        jaw -= 0.06f;
        chin += 0.04f;
        cheek += 0.06f;
        break;
    case FaceShape::Diamond:
        jaw -= 0.08f;
        cheek += 0.10f;
        break;
    case FaceShape::Long:
        faceWidth -= 0.06f;
        break;
    case FaceShape::Angular:
        jaw += 0.08f;
        cheek += 0.04f;
        brow += 0.04f;
        break;
    case FaceShape::Oval:
        break;
    }

    faceWidth += d.faceWidth * 0.12f;
    jaw += d.jawWidth * 0.16f;
    chin += d.chinProjection * 0.06f;
    cheek += d.cheekboneWidth * 0.10f;
    brow += d.browRidge * 0.05f;
    forehead += d.foreheadHeight * 0.05f;

    if (ny < 0.1f) {
        const float lower = Saturate((0.1f - ny) / 1.1f);
        local.x *= 1.0f + (jaw - 1.0f) * lower;
    }
    local.x *= faceWidth;
    if (nz > 0.25f && ny < -0.1f) {
        const float frontLower = Saturate((nz - 0.25f) / 0.75f)
                               * Saturate((-ny - 0.1f) / 0.9f);
        local.z += chin * m.headDepth * frontLower;
    }
    if (nz > 0.1f && std::abs(ny) < 0.45f) {
        const float side = Saturate(std::abs(nx));
        local.x += std::copysign(cheek * m.headWidth * side * 0.35f, local.x);
    }
    if (nz > 0.2f && ny > 0.15f) {
        local.z += brow * m.headDepth * Saturate((ny - 0.15f) / 0.5f);
        local.y += forehead * m.headHeight * Saturate((ny - 0.2f) / 0.5f) * 0.3f;
    }
    if (d.faceAsymmetry > 0.0f) {
        const float asymmetry = std::sin(ny * 9.0f + nz * 5.0f) * d.faceAsymmetry * 0.004f * m.headWidth;
        local.x += asymmetry;
    }
    return center + local;
}

void BuildTorso(MeshBuilder& builder,
                const ReHumanDescriptor& d,
                const ReHumanSkeleton& skeleton,
                const ReHumanMetrics& m,
                const ReHumanMeshDensity& density,
                ReHumanMaterialSlot slot,
                float offset,
                float startT,
                float endT,
                const Vector4& color) {
    const float h = d.heightMeters;
    const float hipY = m.hipHeight;
    const float neckY = skeleton.RestHead(ReHumanBone::Neck).y;
    const float height = neckY - hipY;
    const int rings = std::max(density.torsoRings, 4);
    std::vector<Vector3> centers;
    std::vector<Vector2> radii;
    centers.reserve(static_cast<std::size_t>(rings));
    radii.reserve(static_cast<std::size_t>(rings));
    const std::vector<ReHumanBone> candidates = {
        ReHumanBone::Hips, ReHumanBone::Spine01, ReHumanBone::Spine02,
        ReHumanBone::Spine03, ReHumanBone::Neck,
    };
    for (int ring = 0; ring < rings; ++ring) {
        const float t = Lerp(startT, endT,
                             static_cast<float>(ring) / static_cast<float>(rings - 1));
        const float y = hipY + height * t;
        const float waist = m.waistWidth;
        const float chest = m.shoulderWidth;
        float rx = 0.0f;
        float rz = 0.0f;
        if (t < 0.18f) {
            const float blend = t / 0.18f;
            rx = Lerp(m.hipWidth * 0.52f, waist * 0.50f, blend);
            rz = Lerp(m.hipWidth * 0.40f, waist * 0.38f, blend);
        } else if (t < 0.45f) {
            const float blend = (t - 0.18f) / 0.27f;
            rx = Lerp(waist * 0.50f, chest * 0.45f, blend);
            rz = Lerp(waist * 0.38f, m.chestDepth * 0.55f, blend);
        } else if (t < 0.82f) {
            const float blend = (t - 0.45f) / 0.37f;
            rx = Lerp(chest * 0.45f, chest * 0.48f, blend);
            rz = Lerp(m.chestDepth * 0.55f, m.chestDepth * 0.50f, blend);
        } else {
            const float blend = (t - 0.82f) / 0.18f;
            rx = Lerp(chest * 0.48f, m.neckRadius * 1.5f, blend);
            rz = Lerp(m.chestDepth * 0.50f, m.neckRadius * 1.4f, blend);
        }
        rx += offset;
        rz += offset;
        const float belly = d.bellySize * 0.06f * h * Saturate(1.0f - std::abs(t - 0.25f) / 0.35f);
        const float glute = d.gluteSize * 0.035f * h * Saturate(1.0f - std::abs(t - 0.05f) / 0.25f);
        centers.push_back({0.0f, y, belly});
        radii.push_back({rx, rz});
        if (glute > 0.0f) {
            centers.back().z -= glute * 0.5f;
        }
    }
    builder.HorizontalLoft(centers, radii, density.radialSegments, candidates, color,
                           startT <= 0.001f, endT >= 0.999f);
}

void BuildArm(MeshBuilder& builder,
              const ReHumanDescriptor& d,
              const ReHumanSkeleton& skeleton,
              const ReHumanMetrics& m,
              const ReHumanMeshDensity& density,
              bool left,
              ReHumanMaterialSlot slot,
              float offset,
              float lengthScale,
              const Vector4& color) {
    const float h = d.heightMeters;
    const ReHumanBone shoulderBone = left ? ReHumanBone::LeftClavicle : ReHumanBone::RightClavicle;
    const ReHumanBone upperBone = left ? ReHumanBone::LeftUpperArm : ReHumanBone::RightUpperArm;
    const ReHumanBone lowerBone = left ? ReHumanBone::LeftLowerArm : ReHumanBone::RightLowerArm;
    const ReHumanBone handBone = left ? ReHumanBone::LeftHand : ReHumanBone::RightHand;
    const Vector3 shoulder = skeleton.RestTail(shoulderBone);
    const Vector3 elbow = skeleton.RestHead(lowerBone);
    const Vector3 wrist = skeleton.RestHead(handBone);
    const int steps = std::max(density.limbRings, 2);
    std::vector<Vector3> path;
    std::vector<float> radii;
    const std::vector<ReHumanBone> candidates = {shoulderBone, upperBone, lowerBone, handBone};

    const float upperRadius = h * 0.031f * (0.9f + d.muscleMass * 0.22f) + offset;
    const float elbowRadius = h * 0.023f + offset;
    const float wristRadius = h * 0.017f + offset;

    const auto upperPoints = SubdivideSegment(shoulder, elbow, steps);
    const auto upperRadii = RadiusCurve(upperRadius, elbowRadius, steps);
    for (std::size_t index = 0; index < upperPoints.size(); ++index) {
        path.push_back(upperPoints[index]);
        radii.push_back(upperRadii[index]);
    }
    const auto lowerPoints = SubdivideSegment(elbow, wrist, steps);
    const auto lowerRadii = RadiusCurve(elbowRadius, wristRadius, steps);
    for (std::size_t index = 1; index < lowerPoints.size(); ++index) {
        path.push_back(lowerPoints[index]);
        radii.push_back(lowerRadii[index]);
    }

    if (lengthScale < 0.999f) {
        const std::size_t keep = static_cast<std::size_t>(
            std::max(2.0f, static_cast<float>(path.size()) * Saturate(lengthScale)));
        path.resize(keep);
        radii.resize(keep);
    }

    std::vector<Weights> weights;
    weights.reserve(path.size());
    for (const Vector3& point : path) {
        weights.push_back(FromCandidates(point, skeleton, candidates));
    }
    builder.Tube(path, radii, weights, density.radialSegments, color, true, false);

    if (slot != ReHumanMaterialSlot::Skin) {
        return;
    }

    const Vector3 handDir = Normalize(wrist - elbow, {0.0f, -1.0f, 0.0f});
    const Vector3 knuckles = skeleton.RestTail(handBone);
    std::vector<Vector3> palmPath = SubdivideSegment(wrist, knuckles, std::max(2, density.limbRings / 2));
    std::vector<float> palmRadii = RadiusCurve(h * 0.021f, h * 0.024f, std::max(2, density.limbRings / 2));
    std::vector<Weights> palmWeights;
    for (const Vector3& point : palmPath) {
        palmWeights.push_back(FromCandidates(point, skeleton, {lowerBone, handBone}));
    }
    builder.Tube(palmPath, palmRadii, palmWeights, density.radialSegments, color, true, true);

    if (!density.fingers) {
        return;
    }

    const ReHumanBone fingerBones[4][3] = {
        {left ? ReHumanBone::LeftIndex01 : ReHumanBone::RightIndex01,
         left ? ReHumanBone::LeftIndex02 : ReHumanBone::RightIndex02,
         left ? ReHumanBone::LeftIndex03 : ReHumanBone::RightIndex03},
        {left ? ReHumanBone::LeftMiddle01 : ReHumanBone::RightMiddle01,
         left ? ReHumanBone::LeftMiddle02 : ReHumanBone::RightMiddle02,
         left ? ReHumanBone::LeftMiddle03 : ReHumanBone::RightMiddle03},
        {left ? ReHumanBone::LeftRing01 : ReHumanBone::RightRing01,
         left ? ReHumanBone::LeftRing02 : ReHumanBone::RightRing02,
         left ? ReHumanBone::LeftRing03 : ReHumanBone::RightRing03},
        {left ? ReHumanBone::LeftPinky01 : ReHumanBone::RightPinky01,
         left ? ReHumanBone::LeftPinky02 : ReHumanBone::RightPinky02,
         left ? ReHumanBone::LeftPinky03 : ReHumanBone::RightPinky03},
    };
    for (int finger = 0; finger < 4; ++finger) {
        std::vector<Vector3> fingerPath;
        for (int segment = 0; segment < 3; ++segment) {
            const ReHumanBone bone = fingerBones[finger][segment];
            fingerPath.push_back(skeleton.RestHead(bone));
            if (segment == 2) {
                fingerPath.push_back(skeleton.RestTail(bone));
            }
        }
        std::vector<float> fingerRadii;
        for (std::size_t index = 0; index < fingerPath.size(); ++index) {
            const float t = static_cast<float>(index) / static_cast<float>(fingerPath.size() - 1);
            fingerRadii.push_back(Lerp(h * 0.0068f, h * 0.0042f, t) + offset);
        }
        std::vector<Weights> fingerWeights;
        for (const Vector3& point : fingerPath) {
            fingerWeights.push_back(FromCandidates(point, skeleton,
                {handBone, fingerBones[finger][0], fingerBones[finger][1], fingerBones[finger][2]}));
        }
        builder.Tube(fingerPath, fingerRadii, fingerWeights,
                     std::max(5, density.radialSegments / 3), color, true, true);
    }

    const ReHumanBone thumbBones[3] = {
        left ? ReHumanBone::LeftThumb01 : ReHumanBone::RightThumb01,
        left ? ReHumanBone::LeftThumb02 : ReHumanBone::RightThumb02,
        left ? ReHumanBone::LeftThumb03 : ReHumanBone::RightThumb03,
    };
    std::vector<Vector3> thumbPath;
    for (int segment = 0; segment < 3; ++segment) {
        thumbPath.push_back(skeleton.RestHead(thumbBones[segment]));
        if (segment == 2) {
            thumbPath.push_back(skeleton.RestTail(thumbBones[segment]));
        }
    }
    std::vector<float> thumbRadii;
    for (std::size_t index = 0; index < thumbPath.size(); ++index) {
        const float t = static_cast<float>(index) / static_cast<float>(thumbPath.size() - 1);
        thumbRadii.push_back(Lerp(h * 0.008f, h * 0.005f, t) + offset);
    }
    std::vector<Weights> thumbWeights;
    for (const Vector3& point : thumbPath) {
        thumbWeights.push_back(FromCandidates(point, skeleton,
            {handBone, thumbBones[0], thumbBones[1], thumbBones[2]}));
    }
    builder.Tube(thumbPath, thumbRadii, thumbWeights,
                 std::max(5, density.radialSegments / 3), color, true, true);
}

void BuildLeg(MeshBuilder& builder,
              const ReHumanDescriptor& d,
              const ReHumanSkeleton& skeleton,
              const ReHumanMetrics& m,
              const ReHumanMeshDensity& density,
              bool left,
              ReHumanMaterialSlot slot,
              float offset,
              float lengthScale,
              const Vector4& color) {
    const float h = d.heightMeters;
    const ReHumanBone upperBone = left ? ReHumanBone::LeftUpperLeg : ReHumanBone::RightUpperLeg;
    const ReHumanBone lowerBone = left ? ReHumanBone::LeftLowerLeg : ReHumanBone::RightLowerLeg;
    const ReHumanBone footBone = left ? ReHumanBone::LeftFoot : ReHumanBone::RightFoot;
    const ReHumanBone toeBone = left ? ReHumanBone::LeftToe : ReHumanBone::RightToe;
    const Vector3 hip = skeleton.RestHead(upperBone);
    const Vector3 knee = skeleton.RestHead(lowerBone);
    const Vector3 ankle = skeleton.RestHead(footBone);
    const Vector3 ball = skeleton.RestTail(footBone);
    const Vector3 toe = skeleton.RestTail(toeBone);
    const int steps = std::max(density.limbRings, 2);
    std::vector<Vector3> path;
    std::vector<float> radii;
    const std::vector<ReHumanBone> candidates = {upperBone, lowerBone, footBone, toeBone};

    const float thighRadius = h * 0.058f * (0.92f + d.muscleMass * 0.16f) + offset;
    const float kneeRadius = h * 0.035f + offset;
    const float calfRadius = h * 0.044f + offset;
    const float ankleRadius = h * 0.022f + offset;

    const auto upperPoints = SubdivideSegment(hip, knee, steps);
    const auto upperRadii = RadiusCurve(thighRadius, kneeRadius, steps);
    for (std::size_t index = 0; index < upperPoints.size(); ++index) {
        path.push_back(upperPoints[index]);
        radii.push_back(upperRadii[index]);
    }
    const auto lowerPoints = SubdivideSegment(knee, ankle, steps);
    std::vector<float> lowerRadii;
    for (int index = 0; index <= steps; ++index) {
        const float t = static_cast<float>(index) / static_cast<float>(steps);
        lowerRadii.push_back(Lerp(kneeRadius, ankleRadius, t)
                             + std::sin(t * kPi) * (calfRadius - kneeRadius) * 0.8f);
    }
    for (std::size_t index = 1; index < lowerPoints.size(); ++index) {
        path.push_back(lowerPoints[index]);
        radii.push_back(lowerRadii[index]);
    }

    if (lengthScale < 0.999f) {
        const std::size_t keep = static_cast<std::size_t>(
            std::max(2.0f, static_cast<float>(path.size()) * Saturate(lengthScale)));
        path.resize(keep);
        radii.resize(keep);
    }

    std::vector<Weights> weights;
    weights.reserve(path.size());
    for (const Vector3& point : path) {
        weights.push_back(FromCandidates(point, skeleton, candidates));
    }
    builder.Tube(path, radii, weights, density.radialSegments, color, true, false);

    if (slot != ReHumanMaterialSlot::Skin) {
        return;
    }

    std::vector<Vector3> footPath = SubdivideSegment(ankle, ball, std::max(2, steps / 2));
    footPath.push_back(toe);
    std::vector<float> footRadii = RadiusCurve(h * 0.027f, h * 0.023f, std::max(2, steps / 2));
    footRadii.push_back(h * 0.014f);
    std::vector<Weights> footWeights;
    for (const Vector3& point : footPath) {
        footWeights.push_back(FromCandidates(point, skeleton, {lowerBone, footBone, toeBone}));
    }
    builder.Tube(footPath, footRadii, footWeights, density.radialSegments, color, true, true);
}

void BuildPelvicAnatomy(MeshBuilder& builder,
                        const ReHumanDescriptor& d,
                        const ReHumanSkeleton& skeleton,
                        const ReHumanMetrics& m,
                        const Vector4& color) {
    if (d.anatomy == AnatomyDetail::None) {
        return;
    }
    const float h = d.heightMeters;
    const float hipY = m.hipHeight;
    const Vector3 base{0.0f, hipY - h * 0.020f, m.hipWidth * 0.16f};
    const Weights weights = Single(ReHumanBone::Hips);
    if (d.sex == Sex::Male) {
        builder.Ellipsoid(base + Vector3{0.0f, 0.0f, h * 0.010f},
                          {h * 0.020f, h * 0.022f, h * 0.026f},
                          12, 8, weights, color);
        if (d.anatomy == AnatomyDetail::Full) {
            builder.Ellipsoid(base + Vector3{-h * 0.010f, -h * 0.008f, h * 0.020f},
                              {h * 0.012f, h * 0.014f, h * 0.014f},
                              10, 7, weights, color);
            builder.Ellipsoid(base + Vector3{h * 0.010f, -h * 0.008f, h * 0.020f},
                              {h * 0.012f, h * 0.014f, h * 0.014f},
                              10, 7, weights, color);
        }
    } else {
        builder.Ellipsoid(base + Vector3{0.0f, h * 0.004f, h * 0.014f},
                          {h * 0.026f, h * 0.020f, h * 0.018f},
                          12, 8, weights, color);
        if (d.anatomy == AnatomyDetail::Full) {
            builder.Ellipsoid(base + Vector3{-h * 0.012f, -h * 0.004f, h * 0.024f},
                              {h * 0.010f, h * 0.018f, h * 0.012f},
                              10, 7, weights, color);
            builder.Ellipsoid(base + Vector3{h * 0.012f, -h * 0.004f, h * 0.024f},
                              {h * 0.010f, h * 0.018f, h * 0.012f},
                              10, 7, weights, color);
        }
    }
}

void BuildHead(MeshBuilder& builder,
               const ReHumanDescriptor& d,
               const ReHumanSkeleton& skeleton,
               const ReHumanMetrics& m,
               const ReHumanMeshDensity& density) {
    const float h = d.heightMeters;
    const Vector3 headBase = skeleton.RestHead(ReHumanBone::Head);
    const Vector3 headTop = skeleton.RestTail(ReHumanBone::Head);
    const Vector3 center{0.0f, (headBase.y + headTop.y) * 0.5f, m.headDepth * 0.05f};
    const Vector3 radii{m.headWidth * 0.5f, m.headHeight * 0.5f, m.headDepth * 0.5f};
    const Weights headWeights = Single(ReHumanBone::Head);
    const Vector4 skin = SkinColor(d);

    builder.Ellipsoid(center, radii,
                      density.headSegments, density.headRings,
                      headWeights, skin,
                      [&](const Vector3& point) {
                          return DeformHeadPoint(point, center, radii, d, m);
                      });

    if (!density.faceDetails) {
        return;
    }

    const Vector3 bridge = center + Vector3{0.0f, m.headHeight * 0.11f, radii.z * 0.88f};
    const Vector3 noseTip = center + Vector3{0.0f, -m.headHeight * 0.02f,
                                             radii.z * 1.02f + d.noseLength * h * 0.010f};
    std::vector<Vector3> nosePath = SubdivideSegment(bridge, noseTip, 4);
    std::vector<float> noseRadii = RadiusCurve(h * 0.011f, h * 0.016f + d.noseWidth * h * 0.003f, 4);
    std::vector<Weights> noseWeights(nosePath.size(), headWeights);
    builder.Tube(nosePath, noseRadii, noseWeights, std::max(8, density.radialSegments / 2), skin, true, true);
    const float nostril = h * 0.010f + d.nostrilFlare * h * 0.002f;
    builder.Ellipsoid(noseTip + Vector3{-h * 0.010f, -h * 0.003f, 0.0f},
                      {nostril, nostril * 0.8f, nostril}, 10, 6, headWeights, skin);
    builder.Ellipsoid(noseTip + Vector3{h * 0.010f, -h * 0.003f, 0.0f},
                      {nostril, nostril * 0.8f, nostril}, 10, 6, headWeights, skin);

    const float earScale = 1.0f + d.earSize * 0.15f;
    const float earY = center.y + m.headHeight * 0.02f;
    builder.Ellipsoid({-radii.x * 0.98f, earY, center.z - m.headDepth * 0.04f},
                      {h * 0.010f * earScale, h * 0.028f * earScale, h * 0.017f * earScale},
                      12, 8, headWeights, skin);
    builder.Ellipsoid({radii.x * 0.98f, earY, center.z - m.headDepth * 0.04f},
                      {h * 0.010f * earScale, h * 0.028f * earScale, h * 0.017f * earScale},
                      12, 8, headWeights, skin);

    const float mouthY = center.y - m.headHeight * 0.18f;
    const float mouthZ = center.z + radii.z * 0.93f;
    const float lipWidth = h * 0.024f + d.mouthWidth * h * 0.004f;
    builder.Ellipsoid({0.0f, mouthY + h * 0.007f, mouthZ},
                      {lipWidth, h * 0.007f + d.lipUpper * h * 0.002f, h * 0.009f},
                      14, 7, headWeights, {0.62f, 0.28f, 0.26f, 1.0f});
    builder.Ellipsoid({0.0f, mouthY - h * 0.007f, mouthZ},
                      {lipWidth, h * 0.008f + d.lipLower * h * 0.002f, h * 0.009f},
                      14, 7, headWeights, {0.64f, 0.29f, 0.27f, 1.0f});

    (void)mouthY;
    (void)mouthZ;
}

void BuildClothing(MeshBuilder& builder,
                   const ReHumanDescriptor& d,
                   const ReHumanSkeleton& skeleton,
                   const ReHumanMetrics& m,
                   const ReHumanMeshDensity& density) {
    if (!d.clothed || !density.clothing) {
        return;
    }
    const float h = d.heightMeters;
    const float fitOffset = h * (0.006f + (1.0f - d.garmentFit) * 0.008f);
    const Vector4 top{d.topColor.x, d.topColor.y, d.topColor.z, 1.0f};
    const Vector4 bottom{d.bottomColor.x, d.bottomColor.y, d.bottomColor.z, 1.0f};
    const Vector4 shoe{d.shoeColor.x, d.shoeColor.y, d.shoeColor.z, 1.0f};

    builder.Begin("underwear", ReHumanMaterialSlot::Underwear);
    BuildTorso(builder, d, skeleton, m, density, ReHumanMaterialSlot::Underwear,
               fitOffset * 0.4f, 0.02f, 0.24f,
               {0.10f, 0.10f, 0.11f, 1.0f});
    builder.End();

    builder.Begin("top", ReHumanMaterialSlot::TopGarment);
    BuildTorso(builder, d, skeleton, m, density, ReHumanMaterialSlot::TopGarment,
               fitOffset, 0.10f, 0.94f, top);
    if (d.sleeveLength > 0.02f) {
        BuildArm(builder, d, skeleton, m, density, true, ReHumanMaterialSlot::TopGarment,
                 fitOffset, d.sleeveLength, top);
        BuildArm(builder, d, skeleton, m, density, false, ReHumanMaterialSlot::TopGarment,
                 fitOffset, d.sleeveLength, top);
    }
    if (d.hasJacket) {
        BuildTorso(builder, d, skeleton, m, density, ReHumanMaterialSlot::TopGarment,
                   fitOffset * 2.2f, 0.14f, 0.92f,
                   {top.x * 0.75f, top.y * 0.75f, top.z * 0.78f, 1.0f});
        const Vector3 neck = skeleton.RestHead(ReHumanBone::Neck);
        builder.Torus({0.0f, neck.y + h * 0.012f, neck.z},
                      {0.0f, 1.0f, 0.0f}, m.neckRadius * 1.8f, h * 0.009f,
                      std::max(12, density.radialSegments / 2), 6,
                      Single(ReHumanBone::Neck),
                      {top.x * 0.8f, top.y * 0.8f, top.z * 0.82f, 1.0f});
    }
    builder.End();

    builder.Begin("bottom", ReHumanMaterialSlot::BottomGarment);
    BuildTorso(builder, d, skeleton, m, density, ReHumanMaterialSlot::BottomGarment,
               fitOffset, 0.0f, 0.20f, bottom);
    BuildLeg(builder, d, skeleton, m, density, true, ReHumanMaterialSlot::BottomGarment,
             fitOffset, d.trouserLength, bottom);
    BuildLeg(builder, d, skeleton, m, density, false, ReHumanMaterialSlot::BottomGarment,
             fitOffset, d.trouserLength, bottom);
    builder.End();

    builder.Begin("shoes", ReHumanMaterialSlot::Shoes);
    const float shoeOffset = fitOffset * 1.2f;
    for (int sideIndex = 0; sideIndex < 2; ++sideIndex) {
        const bool left = sideIndex == 0;
        const ReHumanBone footBone = left ? ReHumanBone::LeftFoot : ReHumanBone::RightFoot;
        const ReHumanBone toeBone = left ? ReHumanBone::LeftToe : ReHumanBone::RightToe;
        const Vector3 ankle = skeleton.RestHead(footBone);
        const Vector3 ball = skeleton.RestTail(footBone);
        const Vector3 toe = skeleton.RestTail(toeBone);
        std::vector<Vector3> path = SubdivideSegment(ankle, ball, 2);
        path.push_back(toe);
        std::vector<float> radii = RadiusCurve(h * 0.032f, h * 0.028f, 2);
        radii.push_back(h * 0.019f);
        std::vector<Weights> weights;
        for (const Vector3& point : path) {
            weights.push_back(FromCandidates(point, skeleton, {footBone, toeBone}));
        }
        for (float& radius : radii) {
            radius += shoeOffset;
        }
        builder.Tube(path, radii, weights, density.radialSegments, shoe, true, true);
        builder.Box({ankle.x, ankle.y - h * 0.022f, ankle.z + m.footLength * 0.30f},
                    {h * 0.026f + shoeOffset, h * 0.008f, m.footLength * 0.34f},
                    FromCandidates(ankle, skeleton, {footBone, toeBone}), shoe);
    }
    builder.End();

    builder.Begin("accessories", ReHumanMaterialSlot::Accessory);
    if (d.hasGlasses) {
        const float eyeX = m.eyeSeparation * 0.5f;
        const Vector3 headBase = skeleton.RestHead(ReHumanBone::Head);
        const Vector3 headTop = skeleton.RestTail(ReHumanBone::Head);
        const float eyeY = (headBase.y + headTop.y) * 0.5f + m.headHeight * 0.055f;
        const float eyeZ = m.headDepth * 0.05f + m.headDepth * 0.34f;
        const Weights headWeights = Single(ReHumanBone::Head);
        const Vector4 frame{0.035f, 0.035f, 0.04f, 1.0f};
        builder.Torus({-eyeX, eyeY, eyeZ + m.headDepth * 0.08f}, {0.0f, 0.0f, 1.0f},
                      m.headWidth * 0.12f, h * 0.0025f, 16, 5, headWeights, frame);
        builder.Torus({eyeX, eyeY, eyeZ + m.headDepth * 0.08f}, {0.0f, 0.0f, 1.0f},
                      m.headWidth * 0.12f, h * 0.0025f, 16, 5, headWeights, frame);
        builder.Box({0.0f, eyeY, eyeZ + m.headDepth * 0.08f},
                    {m.headWidth * 0.06f, h * 0.002f, h * 0.002f},
                    headWeights, frame);
    }
    if (d.hasWatch) {
        const ReHumanBone wristBone = ReHumanBone::LeftLowerArm;
        const Vector3 wrist = skeleton.RestHead(wristBone);
        builder.Torus({wrist.x, wrist.y, wrist.z}, {0.0f, 0.0f, 1.0f},
                      h * 0.019f, h * 0.004f, 16, 5,
                      Single(wristBone), {0.12f, 0.12f, 0.13f, 1.0f});
    }
    if (d.hasHat) {
        const Vector3 headTop = skeleton.RestTail(ReHumanBone::Head);
        const Weights headWeights = Single(ReHumanBone::Head);
        builder.Ellipsoid({0.0f, headTop.y - m.headHeight * 0.10f, 0.0f},
                          {m.headWidth * 0.56f, m.headHeight * 0.34f, m.headDepth * 0.56f},
                          20, 10, headWeights, {0.08f, 0.08f, 0.09f, 1.0f});
        builder.Disc({0.0f, headTop.y - m.headHeight * 0.16f, 0.0f},
                     {0.0f, 1.0f, 0.0f}, m.headWidth * 0.72f,
                     24, headWeights, {0.07f, 0.07f, 0.08f, 1.0f});
    }
    builder.End();
}

} // namespace

// ---------------------------------------------------------------------------
// Base Template OBJ Loading Implementation
// ---------------------------------------------------------------------------

bool LoadOBJTemplate(const std::string& filepath, ReHumanOBJMesh& outMesh) {
    if (!ParseOBJTriangulated(filepath, outMesh)) {
        return false;
    }

    if (outMesh.vertices.empty()) {
        return false;
    }

    float yMin = std::numeric_limits<float>::max();
    float yMax = std::numeric_limits<float>::lowest();
    for (const auto& v : outMesh.vertices) {
        yMin = std::min(yMin, v.position.y);
        yMax = std::max(yMax, v.position.y);
    }

    outMesh.boundsYMin = yMin;
    outMesh.boundsHeight = yMax - yMin;
    return true;
}

void NormalizeOBJMesh(ReHumanOBJMesh& mesh, float targetHeight) {
    if (mesh.vertices.empty() || mesh.boundsHeight <= 0.0f) {
        return;
    }

    const float scale = targetHeight / mesh.boundsHeight;

    // Place the lowest point (feet) at Y = 0 and centre the body on X/Z.
    float minX = std::numeric_limits<float>::max();
    float maxX = std::numeric_limits<float>::lowest();
    float minZ = std::numeric_limits<float>::max();
    float maxZ = std::numeric_limits<float>::lowest();
    for (const auto& v : mesh.vertices) {
        minX = std::min(minX, v.position.x);
        maxX = std::max(maxX, v.position.x);
        minZ = std::min(minZ, v.position.z);
        maxZ = std::max(maxZ, v.position.z);
    }
    const float centerX = (minX + maxX) * 0.5f;
    const float centerZ = (minZ + maxZ) * 0.5f;

    for (auto& v : mesh.vertices) {
        v.position.x = (v.position.x - centerX) * scale;
        v.position.y = (v.position.y - mesh.boundsYMin) * scale;
        v.position.z = (v.position.z - centerZ) * scale;
        v.normal = Normalize(v.normal, {0.0f, 1.0f, 0.0f});
    }

    mesh.boundsYMin = 0.0f;
    mesh.boundsHeight = targetHeight;

    // Verify triangle winding for D3D12 left-handed clockwise front-face culling.
    // In this left-handed, +Z-forward space the geometric face normal
    // Cross(b - a, c - a) points away from the viewer for clockwise triangles,
    // so triangles whose supplied normal opposes the geometric normal are
    // flipped to keep shading and culling consistent.
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const std::uint32_t ia = mesh.indices[i];
        const std::uint32_t ib = mesh.indices[i + 1];
        const std::uint32_t ic = mesh.indices[i + 2];
        if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) {
            continue;
        }
        const Vector3& a = mesh.vertices[ia].position;
        const Vector3& b = mesh.vertices[ib].position;
        const Vector3& c = mesh.vertices[ic].position;
        const Vector3 faceNormal = Normalize(Cross(b - a, c - a), {0.0f, 1.0f, 0.0f});
        const Vector3& vertexNormal = mesh.vertices[ia].normal;
        if (Dot(faceNormal, vertexNormal) < 0.0f) {
            std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
        }
    }
}

void ConvertOBJToSkinnedMesh(const ReHumanOBJMesh& objMesh,
                              const ReHumanSkeleton& skeleton,
                              ReHumanMesh& outSkinned) {
    outSkinned.Clear();
    outSkinned.vertices.reserve(objMesh.vertices.size());
    outSkinned.indices = objMesh.indices;

    // Auto-skin: bind each vertex to the closest bones in the 60-bone rig.
    const std::vector<ReHumanBone> candidates = {
        ReHumanBone::Hips, ReHumanBone::Spine01, ReHumanBone::Spine02,
        ReHumanBone::Spine03, ReHumanBone::Neck, ReHumanBone::Head,
        ReHumanBone::Jaw,
        ReHumanBone::LeftClavicle, ReHumanBone::RightClavicle,
        ReHumanBone::LeftUpperArm, ReHumanBone::RightUpperArm,
        ReHumanBone::LeftLowerArm, ReHumanBone::RightLowerArm,
        ReHumanBone::LeftHand, ReHumanBone::RightHand,
        ReHumanBone::LeftUpperLeg, ReHumanBone::RightUpperLeg,
        ReHumanBone::LeftLowerLeg, ReHumanBone::RightLowerLeg,
        ReHumanBone::LeftFoot, ReHumanBone::RightFoot,
        ReHumanBone::LeftToe, ReHumanBone::RightToe,
    };

    for (const auto& objVert : objMesh.vertices) {
        ReHumanVertex vert{};
        vert.position = objVert.position;
        vert.normal = Normalize(objVert.normal, {0.0f, 1.0f, 0.0f});
        vert.uv = objVert.uv;
        vert.color = Vector4{1.0f, 1.0f, 1.0f, 1.0f};

        const Vector3 tangent = AnyOrthogonal(vert.normal);
        vert.tangent = {tangent.x, tangent.y, tangent.z, 1.0f};

        Weights weights = FromCandidates(objVert.position, skeleton, candidates);
        float total = 0.0f;
        for (const auto& entry : weights) {
            total += entry.weight;
        }
        if (total > kEpsilon) {
            for (auto& entry : weights) {
                entry.weight /= total;
            }
        } else {
            weights = Single(ReHumanBone::Hips);
        }

        for (std::size_t index = 0; index < 4; ++index) {
            vert.boneIndices[index] = static_cast<std::uint32_t>(BoneIndex(weights[index].bone));
            vert.boneWeights[index] = weights[index].weight;
        }

        outSkinned.vertices.push_back(vert);
    }

    ReHumanSubmesh submesh;
    submesh.name = "body";
    submesh.material = ReHumanMaterialSlot::Skin;
    submesh.indexStart = 0;
    submesh.indexCount = static_cast<std::uint32_t>(outSkinned.indices.size());
    outSkinned.submeshes.push_back(submesh);

    Vector3 minBound{std::numeric_limits<float>::max()};
    Vector3 maxBound{-std::numeric_limits<float>::max()};
    for (const auto& v : outSkinned.vertices) {
        minBound = Min(minBound, v.position);
        maxBound = Max(maxBound, v.position);
    }
    outSkinned.bounds = {minBound, maxBound};
}

void ApplySeedMorphing(ReHumanOBJMesh& mesh,
                       const ReHumanDescriptor& descriptor,
                       std::uint32_t seed) {
    const float height = descriptor.heightMeters;
    const float shoulderFactor = descriptor.shoulderWidthScale;
    const float waistFactor = descriptor.waistWidthScale;
    const float muscle = descriptor.muscleMass;
    const float jaw = descriptor.jawWidth;
    const float hip = descriptor.hipWidthScale;

    // Deterministic seed-driven variation in [-1, 1].
    DeterministicRng rng(seed);
    const float heightVariation = (rng.NextFloat01() - 0.5f) * 0.04f;
    const float shoulderVariation = (rng.NextFloat01() - 0.5f) * 0.06f;
    const float waistVariation = (rng.NextFloat01() - 0.5f) * 0.05f;
    const float muscleVariation = (rng.NextFloat01() - 0.5f) * 0.10f;
    const float jawVariation = (rng.NextFloat01() - 0.5f) * 0.03f;

    const float targetHeight = mesh.boundsHeight > kEpsilon ? mesh.boundsHeight : 1.78f;
    const float heightScale = (height * (1.0f + heightVariation)) / targetHeight;

    for (auto& v : mesh.vertices) {
        Vector3 pos = v.position;
        const float t = Saturate(pos.y / std::max(targetHeight, kEpsilon));

        // Height: scale vertically from the feet.
        pos.y *= heightScale;

        // Shoulders: widen the upper torso region.
        const float shoulderWeight = Saturate((t - 0.55f) / 0.35f);
        pos.x *= 1.0f + (shoulderFactor - 1.0f + shoulderVariation) * shoulderWeight;

        // Waist: narrow the midsection.
        const float waistWeight = Saturate(1.0f - std::abs(t - 0.42f) / 0.18f);
        pos.x *= 1.0f - (waistFactor - 1.0f + waistVariation) * waistWeight;

        // Hips.
        const float hipWeight = Saturate(1.0f - std::abs(t - 0.28f) / 0.16f);
        pos.x *= 1.0f + (hip - 1.0f) * hipWeight;

        // Muscle bulk: push the torso outward along its radial direction.
        const float muscleWeight = Saturate(1.0f - std::abs(t - 0.55f) / 0.30f);
        const float bulk = (muscle - 0.5f + muscleVariation) * 0.045f * muscleWeight;
        const float radial = std::sqrt(pos.x * pos.x + pos.z * pos.z);
        if (radial > kEpsilon) {
            const float scale = 1.0f + bulk / radial;
            pos.x *= scale;
            pos.z *= scale;
        }

        // Jawline: narrow/widen the lower head region.
        const float headWeight = Saturate((t - 0.82f) / 0.18f);
        const float jawScale = 1.0f + (jaw + jawVariation) * 0.05f * headWeight;
        pos.x *= jawScale;

        v.position = pos;
    }

    float yMin = std::numeric_limits<float>::max();
    float yMax = -std::numeric_limits<float>::max();
    for (const auto& v : mesh.vertices) {
        yMin = std::min(yMin, v.position.y);
        yMax = std::max(yMax, v.position.y);
    }
    mesh.boundsYMin = yMin;
    mesh.boundsHeight = yMax - yMin;
}

void HideCoveredAnatomy(ReHumanOBJMesh& mesh,
                        const ReHumanDescriptor& descriptor) {
    if (!descriptor.clothed || mesh.vertices.empty()) {
        return;
    }

    // Fitted clothing shells: duplicate the covered body regions and offset the
    // copies outwards along their normals so garments sit above the skin.
    const float fit = Saturate(descriptor.garmentFit);
    const float thickness = 0.006f + (1.0f - fit) * 0.012f;
    const float bodyHeight = std::max(mesh.boundsHeight, kEpsilon);

    struct Region {
        float yMin;
        float yMax;
        bool legs;
    };
    const Region regions[] = {
        {0.30f, 0.56f, false},  // top garment
        {0.02f, 0.30f, false},  // bottom garment
        {0.00f, 0.06f, true},   // shoes
    };

    for (const Region& region : regions) {
        const float yStart = mesh.boundsYMin + bodyHeight * region.yMin;
        const float yEnd = mesh.boundsYMin + bodyHeight * region.yMax;

        std::vector<std::uint32_t> remap(mesh.vertices.size(), 0xFFFFFFFFu);
        std::vector<std::uint32_t> shellIndices;
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const std::uint32_t ia = mesh.indices[i];
            const std::uint32_t ib = mesh.indices[i + 1];
            const std::uint32_t ic = mesh.indices[i + 2];
            const Vector3& a = mesh.vertices[ia].position;
            const Vector3& b = mesh.vertices[ib].position;
            const Vector3& c = mesh.vertices[ic].position;
            const float centreY = (a.y + b.y + c.y) / 3.0f;
            if (centreY < yStart || centreY > yEnd) {
                continue;
            }
            for (std::uint32_t index : {ia, ib, ic}) {
                if (remap[index] == 0xFFFFFFFFu) {
                    const ReHumanOBJVertex& source = mesh.vertices[index];
                    ReHumanOBJVertex shell = source;
                    shell.position = source.position + source.normal * thickness;
                    remap[index] = static_cast<std::uint32_t>(mesh.vertices.size());
                    mesh.vertices.push_back(shell);
                }
                shellIndices.push_back(remap[index]);
            }
        }
        mesh.indices.insert(mesh.indices.end(), shellIndices.begin(), shellIndices.end());
    }
}

// Generates the two cheaper LODs from a full-detail mesh.
//
// The decimation keeps every Nth triangle, which preserves the skinning
// weights, tangents and UVs untouched - no re-welding, no re-derivation of
// normals. The important part is that it decimates *per submesh* and rewrites
// the index ranges, so LOD1/LOD2 keep the same 15 material slots as the hero
// mesh instead of collapsing to one 'body' submesh.
//
// The old implementation collapsed everything into a single submesh whose
// material was `submeshes.front().material` (skin), so teeth, nails, hair,
// eyes and both garments all rendered with skin parameters on the exported
// LODs (REVIEW_v22_b13.md RH-06). Because `MeshBuilder` emits submeshes in
// ascending material-slot order, every submesh of the source is contiguous and
// non-overlapping, which makes the per-submesh walk exact rather than a
// heuristic.
void GenerateLODs(const ReHumanMesh& source, ReHumanMesh& outLod1, ReHumanMesh& outLod2) {
    outLod1 = source;
    outLod2 = source;

    // Ranges are read through a local vector so the const input is never
    // mutated, and a source without submeshes still decimates as one range
    // instead of producing an index buffer nothing covers.
    const auto rangesOf = [](const ReHumanMesh& in) {
        std::vector<ReHumanSubmesh> ranges = in.submeshes;
        if (ranges.empty()) {
            ReHumanSubmesh whole;
            whole.name = "body";
            whole.indexStart = 0;
            whole.indexCount = static_cast<std::uint32_t>(in.indices.size());
            ranges.push_back(whole);
        }
        return ranges;
    };

    // Decimate by keeping every Nth triangle; this preserves skinning data and
    // is cheap enough to run at generation time. The walk is per submesh and
    // the emitted ranges are stitched back in submesh order, so the LOD keeps
    // the source's material slots.
    const auto decimate = [&rangesOf](const ReHumanMesh& in, std::size_t stride) {
        ReHumanMesh out;
        if (in.indices.empty() || stride <= 1) {
            return in;
        }
        const std::vector<ReHumanSubmesh> ranges = rangesOf(in);

        std::vector<std::uint32_t> remap(in.vertices.size(), 0xFFFFFFFFu);
        std::vector<std::vector<std::uint32_t>> perSubmesh(ranges.size());

        std::uint32_t triangleCursor = 0;
        for (std::size_t submesh = 0; submesh < ranges.size(); ++submesh) {
            const ReHumanSubmesh& range = ranges[submesh];
            const std::uint32_t end = std::min(range.indexStart + range.indexCount,
                                              static_cast<std::uint32_t>(in.indices.size()));
            for (std::uint32_t first = range.indexStart; first + 2 < end; first += 3) {
                if ((triangleCursor++ % stride) != 0) {
                    continue;
                }
                for (std::size_t corner = 0; corner < 3; ++corner) {
                    const std::uint32_t index = in.indices[first + corner];
                    if (remap[index] == 0xFFFFFFFFu) {
                        remap[index] = static_cast<std::uint32_t>(out.vertices.size());
                        out.vertices.push_back(in.vertices[index]);
                    }
                    perSubmesh[submesh].push_back(remap[index]);
                }
            }
        }

        // Stitch the per-submesh buffers into one index buffer, then rewrite
        // the ranges. `ReHumanMesh::Validate` rejects a zero-length submesh
        // range, so a submesh that decimated away entirely is dropped rather
        // than emitted.
        for (std::size_t submesh = 0; submesh < ranges.size(); ++submesh) {
            if (perSubmesh[submesh].empty()) {
                continue;
            }
            ReHumanSubmesh copy = ranges[submesh];
            copy.indexStart = static_cast<std::uint32_t>(out.indices.size());
            copy.indexCount = static_cast<std::uint32_t>(perSubmesh[submesh].size());
            out.submeshes.push_back(copy);
            out.indices.insert(out.indices.end(), perSubmesh[submesh].begin(),
                               perSubmesh[submesh].end());
        }
        out.bounds = in.bounds;
        return out;
    };

    // LOD1 halves the triangle count, LOD2 quarters it. The per-submesh walk
    // above is the only correctness requirement: the emitted ranges must tile
    // the index buffer exactly, which `ReHumanMesh::Validate` re-checks.
    outLod1 = decimate(source, 2);
    outLod2 = decimate(source, 4);
}

// ---------------------------------------------------------------------------
// ReHumanMeshGenerator
// ---------------------------------------------------------------------------

ReHumanMesh ReHumanMeshGenerator::Generate(const ReHumanDescriptor& descriptor,
                                           const ReHumanSkeleton& skeleton,
                                           LodLevel lod) const {
    ReHumanDescriptor d = descriptor;
    Sanitize(d);
    const ReHumanMetrics m = ComputeMetrics(d);
    const ReHumanMeshDensity density = GetMeshDensity(lod);
    MeshBuilder builder(skeleton, d, density);
    const Vector4 skin = SkinColor(d);

    builder.Begin("body", ReHumanMaterialSlot::Skin);
    BuildTorso(builder, d, skeleton, m, density, ReHumanMaterialSlot::Skin, 0.0f, 0.0f, 1.0f, skin);
    BuildArm(builder, d, skeleton, m, density, true, ReHumanMaterialSlot::Skin, 0.0f, 1.0f, skin);
    BuildArm(builder, d, skeleton, m, density, false, ReHumanMaterialSlot::Skin, 0.0f, 1.0f, skin);
    BuildLeg(builder, d, skeleton, m, density, true, ReHumanMaterialSlot::Skin, 0.0f, 1.0f, skin);
    BuildLeg(builder, d, skeleton, m, density, false, ReHumanMaterialSlot::Skin, 0.0f, 1.0f, skin);
    BuildPelvicAnatomy(builder, d, skeleton, m, skin);
    builder.End();

    builder.Begin("neck", ReHumanMaterialSlot::Skin);
    {
        const Vector3 neck = skeleton.RestHead(ReHumanBone::Neck);
        const Vector3 headBase = skeleton.RestHead(ReHumanBone::Head);
        std::vector<Vector3> path = SubdivideSegment(neck, headBase, std::max(2, density.limbRings / 2));
        std::vector<float> radii(path.size(), m.neckRadius);
        std::vector<Weights> weights;
        for (const Vector3& point : path) {
            weights.push_back(FromCandidates(point, skeleton, {ReHumanBone::Neck, ReHumanBone::Head}));
        }
        builder.Tube(path, radii, weights, density.radialSegments, skin, true, false);
    }
    builder.End();

    builder.Begin("head", ReHumanMaterialSlot::Skin);
    BuildHead(builder, d, skeleton, m, density);
    builder.End();

    builder.Begin("eyes", ReHumanMaterialSlot::EyeSclera);
    {
        const Vector3 headBase = skeleton.RestHead(ReHumanBone::Head);
        const Vector3 headTop = skeleton.RestTail(ReHumanBone::Head);
        const Vector3 center{0.0f, (headBase.y + headTop.y) * 0.5f, m.headDepth * 0.05f};
        const float eyeX = m.eyeSeparation * 0.5f;
        const float eyeY = center.y + m.headHeight * 0.055f;
        const float eyeZ = center.z + m.headDepth * 0.34f;
        const float eyeRadius = m.eyeRadius;
        builder.Ellipsoid({-eyeX, eyeY, eyeZ}, {eyeRadius, eyeRadius, eyeRadius},
                          std::max(12, density.headSegments / 2), std::max(8, density.headRings / 2),
                          Single(ReHumanBone::LeftEye), {0.92f, 0.91f, 0.88f, 1.0f});
        builder.Ellipsoid({eyeX, eyeY, eyeZ}, {eyeRadius, eyeRadius, eyeRadius},
                          std::max(12, density.headSegments / 2), std::max(8, density.headRings / 2),
                          Single(ReHumanBone::RightEye), {0.92f, 0.91f, 0.88f, 1.0f});
    }
    builder.End();

    builder.Begin("iris", ReHumanMaterialSlot::EyeIris);
    {
        const Vector3 headBase = skeleton.RestHead(ReHumanBone::Head);
        const Vector3 headTop = skeleton.RestTail(ReHumanBone::Head);
        const Vector3 center{0.0f, (headBase.y + headTop.y) * 0.5f, m.headDepth * 0.05f};
        const float eyeX = m.eyeSeparation * 0.5f;
        const float eyeY = center.y + m.headHeight * 0.055f;
        const float eyeZ = center.z + m.headDepth * 0.34f;
        const float eyeRadius = m.eyeRadius;
        const Vector4 iris{d.irisColor.x, d.irisColor.y, d.irisColor.z, 1.0f};
        builder.Disc({-eyeX, eyeY, eyeZ + eyeRadius * 0.96f}, {0.0f, 0.0f, 1.0f},
                     eyeRadius * 0.55f, std::max(12, density.headSegments / 2),
                     Single(ReHumanBone::LeftEye), iris);
        builder.Disc({eyeX, eyeY, eyeZ + eyeRadius * 0.96f}, {0.0f, 0.0f, 1.0f},
                     eyeRadius * 0.55f, std::max(12, density.headSegments / 2),
                     Single(ReHumanBone::RightEye), iris);
    }
    builder.End();

    if (density.teeth) {
        builder.Begin("teeth", ReHumanMaterialSlot::Teeth);
        {
            const Vector3 headBase = skeleton.RestHead(ReHumanBone::Head);
            const Vector3 headTop = skeleton.RestTail(ReHumanBone::Head);
            const Vector3 center{0.0f, (headBase.y + headTop.y) * 0.5f, m.headDepth * 0.05f};
            const float mouthY = center.y - m.headHeight * 0.18f;
            const float mouthZ = center.z + m.headDepth * 0.47f;
            const float toothArc = d.heightMeters * 0.026f;
            const int toothCount = density.faceDetails ? 8 : 4;
            for (int index = 0; index < toothCount; ++index) {
                const float t = static_cast<float>(index) / static_cast<float>(std::max(1, toothCount - 1));
                const float x = Lerp(-toothArc, toothArc, t);
                const float z = mouthZ - std::abs(x) * 0.35f;
                builder.Box({x, mouthY + d.heightMeters * 0.012f, z},
                            {d.heightMeters * 0.0038f, d.heightMeters * 0.005f, d.heightMeters * 0.003f},
                            Blend2(ReHumanBone::Head, ReHumanBone::Jaw, 0.35f),
                            {0.92f, 0.90f, 0.82f, 1.0f});
                builder.Box({x, mouthY - d.heightMeters * 0.010f, z},
                            {d.heightMeters * 0.0036f, d.heightMeters * 0.0045f, d.heightMeters * 0.0028f},
                            Blend2(ReHumanBone::Jaw, ReHumanBone::Head, 0.65f),
                            {0.90f, 0.88f, 0.80f, 1.0f});
            }
        }
        builder.End();
    }

    if (density.nails) {
        builder.Begin("nails", ReHumanMaterialSlot::Nails);
        {
            const Vector4 nailColor{0.85f, 0.82f, 0.78f, 1.0f};
            for (int hand = 0; hand < 2; ++hand) {
                const bool left = hand == 0;
                const ReHumanBone handBone = left ? ReHumanBone::LeftHand : ReHumanBone::RightHand;
                const ReHumanBone fingerBones[4][3] = {
                    {left ? ReHumanBone::LeftIndex01 : ReHumanBone::RightIndex01,
                     left ? ReHumanBone::LeftIndex02 : ReHumanBone::RightIndex02,
                     left ? ReHumanBone::LeftIndex03 : ReHumanBone::RightIndex03},
                    {left ? ReHumanBone::LeftMiddle01 : ReHumanBone::RightMiddle01,
                     left ? ReHumanBone::LeftMiddle02 : ReHumanBone::RightMiddle02,
                     left ? ReHumanBone::LeftMiddle03 : ReHumanBone::RightMiddle03},
                    {left ? ReHumanBone::LeftRing01 : ReHumanBone::RightRing01,
                     left ? ReHumanBone::LeftRing02 : ReHumanBone::RightRing02,
                     left ? ReHumanBone::LeftRing03 : ReHumanBone::RightRing03},
                    {left ? ReHumanBone::LeftPinky01 : ReHumanBone::RightPinky01,
                     left ? ReHumanBone::LeftPinky02 : ReHumanBone::RightPinky02,
                     left ? ReHumanBone::LeftPinky03 : ReHumanBone::RightPinky03},
                };
                for (int finger = 0; finger < 4; ++finger) {
                    const ReHumanBone tipBone = fingerBones[finger][2];
                    const Vector3 tipPos = skeleton.RestTail(tipBone);
                    builder.Disc(tipPos + Vector3{0.0f, 0.0f, d.heightMeters * 0.0015f},
                                 {0.0f, 0.0f, 1.0f}, d.heightMeters * 0.006f,
                                 8, Single(tipBone), nailColor);
                }
                const ReHumanBone thumbBone = left ? ReHumanBone::LeftThumb03 : ReHumanBone::RightThumb03;
                const Vector3 thumbTip = skeleton.RestTail(thumbBone);
                builder.Disc(thumbTip + Vector3{0.0f, 0.0f, d.heightMeters * 0.0015f},
                             {0.0f, 0.0f, 1.0f}, d.heightMeters * 0.007f,
                             8, Single(thumbBone), nailColor);
            }
            for (int foot = 0; foot < 2; ++foot) {
                const bool left = foot == 0;
                const ReHumanBone toeBone = left ? ReHumanBone::LeftToe : ReHumanBone::RightToe;
                const Vector3 toeTip = skeleton.RestTail(toeBone);
                builder.Disc(toeTip + Vector3{0.0f, 0.0f, d.heightMeters * 0.001f},
                             {0.0f, 0.0f, 1.0f}, d.heightMeters * 0.008f,
                             8, Single(toeBone), nailColor);
            }
        }
        builder.End();
    }

    builder.Begin("tongue", ReHumanMaterialSlot::Tongue);
    {
        const Vector3 headBase = skeleton.RestHead(ReHumanBone::Head);
        const Vector3 headTop = skeleton.RestTail(ReHumanBone::Head);
        const Vector3 center{0.0f, (headBase.y + headTop.y) * 0.5f, m.headDepth * 0.05f};
        const float mouthY = center.y - m.headHeight * 0.18f;
        const float mouthZ = center.z + m.headDepth * 0.40f;
        builder.Ellipsoid({0.0f, mouthY, mouthZ},
                          {d.heightMeters * 0.018f, d.heightMeters * 0.008f, d.heightMeters * 0.022f},
                          10, 6, Blend2(ReHumanBone::Jaw, ReHumanBone::Head, 0.5f),
                          {0.65f, 0.30f, 0.28f, 1.0f});
    }
    builder.End();

    BuildClothing(builder, d, skeleton, m, density);
    builder.Finish();

    return builder.mesh;
}

ReHumanMesh ReHumanMeshGenerator::GenerateFromBaseTemplate(const ReHumanDescriptor& descriptor,
                                                            const ReHumanSkeleton& skeleton,
                                                            Sex sex,
                                                            LodLevel lod) const {
    return GenerateFromBaseTemplate(descriptor, skeleton, sex,
                                    "assets/Models/ReHumanBase/", lod);
}

ReHumanMesh ReHumanMeshGenerator::GenerateFromBaseTemplate(const ReHumanDescriptor& descriptor,
                                                            const ReHumanSkeleton& skeleton,
                                                            Sex sex,
                                                            const std::string& templateDirectory,
                                                            LodLevel lod) const {
    // Search for GLB base templates first (preferred format), then OBJ
    // GLB files are in "ReHuman Base" folder, OBJ in "ReHumanBase"
    std::vector<std::string> glbPaths = {
        templateDirectory,                        // Editor passes "ReHuman Base" dir
        "F:/AG3D/assets/ReHuman Base",           // Absolute path to GLB folder
        "F:/AG3D/Release/assets/ReHuman Base",   // Release copy
        "F:/AG3D/assets/Models/ReHumanBase/../ReHuman Base",
    };
    
    std::vector<std::string> objPaths = {
        "F:/AG3D/assets/Models/ReHumanBase",
        "F:/AG3D/Release/assets/Models/ReHumanBase",
        templateDirectory,
    };
    
    const char* glbName = (sex == Sex::Male ? "/Base_male.glb" : "/Base_female.glb");
    const char* objName = (sex == Sex::Male ? "/base_male.obj" : "/base_female.obj");
    
    ReHumanOBJMesh objMesh;
    std::string foundPath;
    bool loaded = false;
    
    // Try GLB first
    for (const auto& basePath : glbPaths) {
        std::string path = basePath + glbName;
        if (std::filesystem::exists(path)) {
            if (LoadGLBTemplate(path, objMesh)) {
                foundPath = path;
                loaded = true;
                break;
            }
        }
    }
    
    // Fall back to OBJ
    if (!loaded) {
        for (const auto& basePath : objPaths) {
            std::string path = basePath + objName;
            if (std::filesystem::exists(path)) {
                if (LoadOBJTemplate(path, objMesh)) {
                    foundPath = path;
                    loaded = true;
                    break;
                }
            }
        }
    }
    
    if (!loaded) {
        // No template found, fall back to procedural
        std::ofstream log("editor_log.txt", std::ios::app);
        if (log.is_open()) {
            log << "REHUMAN: No base template found, using procedural fallback\n";
        }
        return Generate(descriptor, skeleton, lod);
    }
    
    // Log success
    {
        std::ofstream log("editor_log.txt", std::ios::app);
        if (log.is_open()) {
            log << "REHUMAN: Loaded base template: " << foundPath 
                << " (" << objMesh.vertices.size() << " verts, " 
                << (objMesh.indices.size() / 3) << " tris)\n";
        }
    }
    
    // Normalise scale and origin: feet at Y = 0, target height in metres.
    NormalizeOBJMesh(objMesh, descriptor.heightMeters);

    // Apply the deterministic seed-driven morph.
    ApplySeedMorphing(objMesh, descriptor, descriptor.seed);

    // Bind the template to the 60-bone ReHuman skeleton.
    ReHumanMesh skinned;
    ConvertOBJToSkinnedMesh(objMesh, skeleton, skinned);

    // Add fitted clothing shells over the covered anatomy.
    if (descriptor.clothed) {
        ReHumanOBJMesh clothed = objMesh;
        HideCoveredAnatomy(clothed, descriptor);
        ReHumanMesh clothedMesh;
        ConvertOBJToSkinnedMesh(clothed, skeleton, clothedMesh);
        if (!clothedMesh.vertices.empty()) {
            skinned.vertices.insert(skinned.vertices.end(),
                                    clothedMesh.vertices.begin(), clothedMesh.vertices.end());
            const std::uint32_t vertexOffset = static_cast<std::uint32_t>(
                skinned.vertices.size() - clothedMesh.vertices.size());
            for (std::uint32_t index : clothedMesh.indices) {
                skinned.indices.push_back(index + vertexOffset);
            }
            ReHumanSubmesh shell;
            shell.name = "garment";
            shell.material = ReHumanMaterialSlot::TopGarment;
            shell.indexStart = static_cast<std::uint32_t>(
                skinned.indices.size() - clothedMesh.indices.size());
            shell.indexCount = static_cast<std::uint32_t>(clothedMesh.indices.size());
            skinned.submeshes.push_back(shell);
        }
    }

    // Lower LODs are decimated versions of the same skinned mesh.
    if (lod != LodLevel::Hero && lod != LodLevel::Cinematic) {
        ReHumanMesh lod1;
        ReHumanMesh lod2;
        GenerateLODs(skinned, lod1, lod2);
        if (lod == LodLevel::Gameplay) {
            return lod1;
        }
        return lod2;
    }

    return skinned;
}

// ---------------------------------------------------------------------------
// ReHumanMesh
// ---------------------------------------------------------------------------

void ReHumanMesh::Clear() noexcept {
    vertices.clear();
    indices.clear();
    submeshes.clear();
    bounds = {};
}

bool ReHumanMesh::HasMaterial(ReHumanMaterialSlot slot) const noexcept {
    return std::any_of(submeshes.begin(), submeshes.end(),
                       [slot](const ReHumanSubmesh& submesh) {
                           return submesh.material == slot;
                       });
}

bool ReHumanMesh::Validate(std::string* error) const {
    auto fail = [&](const std::string& message) {
        if (error != nullptr) {
            *error = message;
        }
        return false;
    };
    if (vertices.empty() || indices.empty()) {
        return fail("mesh is empty");
    }
    if (indices.size() % 3 != 0) {
        return fail("index count is not a multiple of three");
    }
    for (std::uint32_t index : indices) {
        if (index >= vertices.size()) {
            return fail("index out of range");
        }
    }
    for (const ReHumanVertex& vertex : vertices) {
        if (!IsFinite(vertex.position) || !IsFinite(vertex.normal)) {
            return fail("non-finite vertex data");
        }
        float weightSum = 0.0f;
        for (int index = 0; index < 4; ++index) {
            if (!(vertex.boneWeights[index] >= 0.0f)) {
                return fail("negative skin weight");
            }
            if (vertex.boneIndices[index] >= kReHumanBoneCount) {
                return fail("bone index out of range");
            }
            weightSum += vertex.boneWeights[index];
        }
        if (std::abs(weightSum - 1.0f) > 0.01f) {
            return fail("skin weights do not sum to one");
        }
    }
    std::uint32_t expectedStart = 0;
    for (const ReHumanSubmesh& submesh : submeshes) {
        if (submesh.indexStart != expectedStart) {
            return fail("submesh index ranges are not contiguous");
        }
        if (submesh.indexCount == 0 || submesh.indexStart + submesh.indexCount > indices.size()) {
            return fail("submesh index range out of bounds");
        }
        expectedStart += submesh.indexCount;
    }
    if (expectedStart != indices.size()) {
        return fail("submeshes do not cover the index buffer");
    }
    return true;
}

ReHumanMeshDensity GetMeshDensity(LodLevel level) noexcept {
    ReHumanMeshDensity density;
    switch (level) {
    case LodLevel::Cinematic:
        // Hero/close-up: very dense head (64 seg × 40 rings), hands with nails, full anatomy
        density = {64, 28, 18, 64, 40, 4, true, true, true, true, true, true};
        break;
    case LodLevel::Hero:
        // Gameplay hero: dense head (48 seg × 32 rings), detailed hands, teeth, nails
        density = {48, 22, 14, 48, 32, 3, true, true, true, true, true, true};
        break;
    case LodLevel::Gameplay:
        // Standard gameplay: moderate head (32 seg × 20 rings), simplified hands
        density = {32, 14, 8, 32, 20, 2, true, true, true, false, true, true};
        break;
    case LodLevel::Background:
        // Crowd/background: low head (20 seg × 12 rings), mitt hands
        density = {20, 8, 5, 20, 12, 1, false, false, false, false, false, true};
        break;
    case LodLevel::Proxy:
        // Far distance/imposter: minimal (12 seg × 8 rings), no face details
        density = {12, 5, 3, 12, 8, 1, false, false, false, false, false, true};
        break;
    }
    return density;
}

} // namespace ag3d::rehuman

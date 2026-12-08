#include "ModelHierarchy.h"
#include <iostream>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <unordered_map>
#include <iomanip>
#include <limits>
#include <stdexcept>
#include <charconv>

using std::min;
using std::max;

void MaterialDescriptor::Save(const std::string& path) {
    std::ofstream f(path);
    if (!f.is_open()) return;
    f << "# AG3D Material File\n";
    f << "Color " << baseColorFactor.x << " " << baseColorFactor.y << " " << baseColorFactor.z << " " << baseColorFactor.w << "\n";
    f << "Roughness " << roughnessFactor << "\n";
    f << "Metallic " << metallicFactor << "\n";
    f << "Texture " << std::quoted(albedoTexturePath) << "\n";
    f << "TextureTiling " << textureTiling << "\n";
}

void MaterialDescriptor::Load(const std::string& path) {
    std::ifstream f(path);
    if (!f.is_open()) return;
    std::string token;
    while (f >> token) {
        if (token == "Color") f >> baseColorFactor.x >> baseColorFactor.y >> baseColorFactor.z >> baseColorFactor.w;
        else if (token == "Roughness") f >> roughnessFactor;
        else if (token == "Metallic") f >> metallicFactor;
        else if (token == "Texture") f >> std::quoted(albedoTexturePath);
        else if (token == "TextureTiling") f >> textureTiling;
    }
}

void SubMesh::CreateGPUBuffers(ID3D12Device* device) {
    if (vertexBuffer) vertexBuffer->Release();
    if (indexBuffer) indexBuffer->Release();
    vertexBuffer = nullptr;
    indexBuffer = nullptr;

    if (cpuVertices.size() > std::numeric_limits<uint32_t>::max() ||
        cpuIndices.size() > std::numeric_limits<uint32_t>::max() ||
        cpuVertices.size() > std::numeric_limits<UINT>::max() / sizeof(VertexLayout) ||
        cpuIndices.size() > std::numeric_limits<UINT>::max() / sizeof(uint32_t)) {
        throw std::runtime_error("Mesh is too large to upload to Direct3D 12");
    }
    vertexCount = static_cast<uint32_t>(cpuVertices.size());
    indexCount = static_cast<uint32_t>(cpuIndices.size());
    if (vertexCount == 0) return;
    if (!device) {
        throw std::runtime_error("Mesh upload requires a valid Direct3D 12 device");
    }

    UINT vbSize = vertexCount * sizeof(VertexLayout);
    D3D12_HEAP_PROPERTIES uHeap{D3D12_HEAP_TYPE_UPLOAD};
    D3D12_RESOURCE_DESC vbDesc{};
    vbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    vbDesc.Width = vbSize; vbDesc.Height = 1; vbDesc.DepthOrArraySize = 1; vbDesc.MipLevels = 1;
    vbDesc.SampleDesc.Count = 1; vbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    HRESULT result = device->CreateCommittedResource(
        &uHeap, D3D12_HEAP_FLAG_NONE, &vbDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(&vertexBuffer));
    if (FAILED(result)) {
        vertexBuffer = nullptr;
        throw std::runtime_error("Failed to allocate the mesh vertex buffer");
    }

    void* mappedVData = nullptr;
    result = vertexBuffer->Map(0, nullptr, &mappedVData);
    if (FAILED(result) || !mappedVData) {
        vertexBuffer->Release();
        vertexBuffer = nullptr;
        throw std::runtime_error("Failed to map the mesh vertex buffer");
    }
    memcpy(mappedVData, cpuVertices.data(), vbSize);
    vertexBuffer->Unmap(0, nullptr);

    vbView.BufferLocation = vertexBuffer->GetGPUVirtualAddress();
    vbView.StrideInBytes = sizeof(VertexLayout);
    vbView.SizeInBytes = vbSize;

    if (indexCount > 0) {
        UINT ibSize = indexCount * sizeof(uint32_t);
        D3D12_RESOURCE_DESC ibDesc = vbDesc;
        ibDesc.Width = ibSize;

        result = device->CreateCommittedResource(
            &uHeap, D3D12_HEAP_FLAG_NONE, &ibDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
            IID_PPV_ARGS(&indexBuffer));
        if (FAILED(result)) {
            vertexBuffer->Release();
            vertexBuffer = nullptr;
            indexBuffer = nullptr;
            throw std::runtime_error("Failed to allocate the mesh index buffer");
        }

        void* mappedIData = nullptr;
        result = indexBuffer->Map(0, nullptr, &mappedIData);
        if (FAILED(result) || !mappedIData) {
            indexBuffer->Release();
            indexBuffer = nullptr;
            vertexBuffer->Release();
            vertexBuffer = nullptr;
            throw std::runtime_error("Failed to map the mesh index buffer");
        }
        memcpy(mappedIData, cpuIndices.data(), ibSize);
        indexBuffer->Unmap(0, nullptr);

        ibView.BufferLocation = indexBuffer->GetGPUVirtualAddress();
        ibView.Format = DXGI_FORMAT_R32_UINT;
        ibView.SizeInBytes = ibSize;
    }
}

SubMeshType ModelHierarchy::DeduceMeshType(const std::string& rawName, Vec3 center) {
    std::string s = rawName;
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);

    bool isWheel = (s.find("wheel") != std::string::npos || s.find("tire") != std::string::npos || s.find("rim") != std::string::npos);
    if (isWheel) {
        if (s.find("fl") != std::string::npos || s.find("front_left") != std::string::npos || (center.x < -0.2f && center.z > 0.0f))
            return SubMeshType::Wheel_FL;
        if (s.find("fr") != std::string::npos || s.find("front_right") != std::string::npos || (center.x > 0.2f && center.z > 0.0f))
            return SubMeshType::Wheel_FR;
        if (s.find("rl") != std::string::npos || s.find("rear_left") != std::string::npos || (center.x < -0.2f && center.z < 0.0f))
            return SubMeshType::Wheel_RL;
        if (s.find("rr") != std::string::npos || s.find("rear_right") != std::string::npos || (center.x > 0.2f && center.z < 0.0f))
            return SubMeshType::Wheel_RR;
    }
    if (s.find("interior") != std::string::npos || s.find("seat") != std::string::npos || s.find("dash") != std::string::npos)
        return SubMeshType::Interior;
    if (s.find("glass") != std::string::npos || s.find("windshield") != std::string::npos)
        return SubMeshType::Glass;
    if (s.find("body") != std::string::npos || s.find("chassis") != std::string::npos)
        return SubMeshType::Body;

    return SubMeshType::Generic;
}

bool ModelHierarchy::LoadFromFile(ID3D12Device* device, const std::string& path) {
    ModelHierarchy loaded;
    try {
        if (!loaded.LoadFromFileInternal(device, path)) {
            return false;
        }
    } catch (...) {
        loaded.Release();
        throw;
    }

    Release();
    name.swap(loaded.name);
    subMeshes.swap(loaded.subMeshes);
    meshNameToIndex.swap(loaded.meshNameToIndex);
    return true;
}

bool ModelHierarchy::LoadFromFileInternal(ID3D12Device* device, const std::string& path) {
    name = path.substr(path.find_last_of("/\\") + 1);

    std::ifstream file(path);
    if (!file.is_open()) return false;

    std::vector<Vec3> temp_pos;
    std::vector<Vec2> temp_uv;
    std::vector<Vec3> temp_norm;

    struct RawSubMeshData {
        std::string name = "Body";
        std::vector<VertexLayout> vertices;
        std::vector<uint32_t> indices;
        struct VertexKey {
            int position;
            int texCoord;
            int normal;

            bool operator==(const VertexKey& other) const {
                return position == other.position &&
                       texCoord == other.texCoord && normal == other.normal;
            }
        };
        struct VertexKeyHash {
            size_t operator()(const VertexKey& key) const {
                size_t hash = std::hash<int>{}(key.position);
                hash ^= std::hash<int>{}(key.texCoord) + 0x9e3779b9u +
                        (hash << 6) + (hash >> 2);
                hash ^= std::hash<int>{}(key.normal) + 0x9e3779b9u +
                        (hash << 6) + (hash >> 2);
                return hash;
            }
        };
        std::unordered_map<VertexKey, uint32_t, VertexKeyHash> vertexLookup;
    };

    std::vector<RawSubMeshData> rawGroups;
    rawGroups.push_back(RawSubMeshData{});

    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::stringstream ss(line);
        std::string type;
        ss >> type;

        if (type == "v") {
            Vec3 v; ss >> v.x >> v.y >> v.z;
            temp_pos.push_back(v);
        } else if (type == "vt") {
            Vec2 uv; ss >> uv.u >> uv.v;
            uv.v = 1.0f - uv.v;
            temp_uv.push_back(uv);
        } else if (type == "vn") {
            Vec3 n; ss >> n.x >> n.y >> n.z;
            temp_norm.push_back(n);
        } else if (type == "o" || type == "g" || type == "usemtl") {
            std::string subName;
            ss >> subName;
            if (!subName.empty()) {
                if (!rawGroups.back().vertices.empty()) {
                    rawGroups.push_back(RawSubMeshData{});
                }
                rawGroups.back().name = subName;
            }
        } else if (type == "f") {
            RawSubMeshData& currentMesh = rawGroups.back();
            std::string vertStr;
            uint32_t firstFaceIndex = 0;
            uint32_t previousFaceIndex = 0;
            size_t faceVertexCount = 0;
            while (ss >> vertStr) {
                const size_t firstSlash = vertStr.find('/');
                const size_t secondSlash = firstSlash == std::string::npos
                    ? std::string::npos : vertStr.find('/', firstSlash + 1);
                const size_t positionEnd = firstSlash == std::string::npos
                    ? vertStr.size() : firstSlash;
                const size_t texCoordBegin = firstSlash == std::string::npos
                    ? vertStr.size() : firstSlash + 1;
                const size_t texCoordEnd = secondSlash == std::string::npos
                    ? vertStr.size() : secondSlash;
                const size_t normalBegin = secondSlash == std::string::npos
                    ? vertStr.size() : secondSlash + 1;
                int pi = 0, ti = 0, ni = 0;
                const auto parseIndex = [&vertStr](size_t begin, size_t end, int& value) {
                    if (begin == end) {
                        value = 0;
                        return true;
                    }
                    const auto parsed = std::from_chars(
                        vertStr.data() + begin, vertStr.data() + end, value);
                    return parsed.ec == std::errc{} && parsed.ptr == vertStr.data() + end;
                };
                if (!parseIndex(0, positionEnd, pi) ||
                    !parseIndex(texCoordBegin, texCoordEnd, ti) ||
                    !parseIndex(normalBegin, vertStr.size(), ni)) {
                    return false;
                }

                if (pi < 0) pi = (int)temp_pos.size() + pi + 1;
                if (ti < 0) ti = (int)temp_uv.size() + ti + 1;
                if (ni < 0) ni = (int)temp_norm.size() + ni + 1;

                if (pi <= 0 || pi > static_cast<int>(temp_pos.size()) ||
                    ti < 0 || ti > static_cast<int>(temp_uv.size()) ||
                    ni < 0 || ni > static_cast<int>(temp_norm.size())) {
                    return false;
                }

                const RawSubMeshData::VertexKey key{pi, ti, ni};
                const auto found = currentMesh.vertexLookup.find(key);
                uint32_t vertexIndex = 0;
                if (found != currentMesh.vertexLookup.end()) {
                    vertexIndex = found->second;
                } else {
                    if (currentMesh.vertices.size() >= std::numeric_limits<uint32_t>::max()) {
                        return false;
                    }
                    VertexLayout vertex{};
                    vertex.position = temp_pos[static_cast<size_t>(pi - 1)];
                    vertex.texCoord = ti > 0
                        ? temp_uv[static_cast<size_t>(ti - 1)] : Vec2{0, 0};
                    vertex.normal = ni > 0
                        ? temp_norm[static_cast<size_t>(ni - 1)] : Vec3{0, 1, 0};
                    vertex.tangent = Vec3{1, 0, 0};
                    vertexIndex = static_cast<uint32_t>(currentMesh.vertices.size());
                    currentMesh.vertices.push_back(vertex);
                    currentMesh.vertexLookup.emplace(key, vertexIndex);
                }

                if (faceVertexCount == 0) {
                    firstFaceIndex = vertexIndex;
                } else if (faceVertexCount == 1) {
                    previousFaceIndex = vertexIndex;
                } else {
                    currentMesh.indices.push_back(firstFaceIndex);
                    currentMesh.indices.push_back(previousFaceIndex);
                    currentMesh.indices.push_back(vertexIndex);
                    previousFaceIndex = vertexIndex;
                }
                ++faceVertexCount;
            }
        }
    }

    const bool hasSourceNormals = !temp_norm.empty();
    for (RawSubMeshData& group : rawGroups) {
        decltype(group.vertexLookup){}.swap(group.vertexLookup);
    }
    std::vector<Vec3>().swap(temp_pos);
    std::vector<Vec2>().swap(temp_uv);
    std::vector<Vec3>().swap(temp_norm);

    // Global Auto-Scale to 4.6m (Mercedes SUV Size)
    Vec3 globalMin(1e30f, 1e30f, 1e30f), globalMax(-1e30f, -1e30f, -1e30f);
    for (auto& g : rawGroups) {
        for (auto& v : g.vertices) {
            globalMin.x = std::min(globalMin.x, v.position.x); globalMin.y = std::min(globalMin.y, v.position.y); globalMin.z = std::min(globalMin.z, v.position.z);
            globalMax.x = std::max(globalMax.x, v.position.x); globalMax.y = std::max(globalMax.y, v.position.y); globalMax.z = std::max(globalMax.z, v.position.z);
        }
    }

    Vec3 globalCenter = (globalMin + globalMax) * 0.5f;
    Vec3 extents = globalMax - globalMin;
    float maxDim = std::max({extents.x, extents.y, extents.z});
    float scale = (maxDim > 1e-4f) ? (4.6f / maxDim) : 1.0f;

    for (auto& g : rawGroups) {
        if (g.vertices.empty()) continue;

        SubMesh sm{};
        sm.name = g.name;

        Vec3 groupMin(1e30f, 1e30f, 1e30f), groupMax(-1e30f, -1e30f, -1e30f);
        for (auto& v : g.vertices) {
            v.position.x = (v.position.x - globalCenter.x) * scale;
            v.position.y = (v.position.y - globalMin.y) * scale;
            v.position.z = (v.position.z - globalCenter.z) * scale;

            groupMin.x = std::min(groupMin.x, v.position.x); groupMin.y = std::min(groupMin.y, v.position.y); groupMin.z = std::min(groupMin.z, v.position.z);
            groupMax.x = std::max(groupMax.x, v.position.x); groupMax.y = std::max(groupMax.y, v.position.y); groupMax.z = std::max(groupMax.z, v.position.z);
        }

        sm.pivot = (groupMin + groupMax) * 0.5f;
        sm.type = DeduceMeshType(sm.name, sm.pivot);

        // Center wheel vertices on axle pivot so wheel-spin rotates in place
        if (sm.type == SubMeshType::Wheel_FL || sm.type == SubMeshType::Wheel_FR ||
            sm.type == SubMeshType::Wheel_RL || sm.type == SubMeshType::Wheel_RR) {
            for (auto& v : g.vertices) {
                v.position = v.position - sm.pivot;
            }
            sm.localTransform = Mat4::Translation(sm.pivot);
            sm.material.baseColorFactor = {0.12f, 0.12f, 0.13f, 1.0f}; // Rubber
            sm.material.roughnessFactor = 0.85f;
            sm.material.metallicFactor = 0.10f;
        } else if (sm.type == SubMeshType::Glass) {
            sm.material.baseColorFactor = {0.08f, 0.12f, 0.18f, 0.70f}; // Tinted Glass
            sm.material.roughnessFactor = 0.05f;
            sm.material.metallicFactor = 0.95f;
        } else if (sm.type == SubMeshType::Interior) {
            sm.material.baseColorFactor = {0.16f, 0.16f, 0.17f, 1.0f}; // Matte interior
            sm.material.roughnessFactor = 0.90f;
            sm.material.metallicFactor = 0.0f;
        } else {
            sm.material.baseColorFactor = {0.10f, 0.22f, 0.55f, 1.0f}; // Metallic Blue Paint
            sm.material.roughnessFactor = 0.15f;
            sm.material.metallicFactor = 0.85f;
        }

        // Generate Normals & Tangents if missing
        if (!hasSourceNormals) {
            std::vector<Vec3> normalSums(g.vertices.size(), Vec3{0, 0, 0});
            for (size_t i = 0; i + 2 < g.indices.size(); i += 3) {
                const uint32_t i0 = g.indices[i];
                const uint32_t i1 = g.indices[i + 1];
                const uint32_t i2 = g.indices[i + 2];
                const Vec3 edge1 = g.vertices[i1].position - g.vertices[i0].position;
                const Vec3 edge2 = g.vertices[i2].position - g.vertices[i0].position;
                const Vec3 normal = edge1.cross(edge2);
                normalSums[i0] = normalSums[i0] + normal;
                normalSums[i1] = normalSums[i1] + normal;
                normalSums[i2] = normalSums[i2] + normal;
            }
            for (size_t i = 0; i < g.vertices.size(); ++i) {
                g.vertices[i].normal = normalSums[i].normalize();
            }
        }

        sm.cpuVertices = std::move(g.vertices);
        sm.cpuIndices = std::move(g.indices);

        const uint32_t subMeshIndex = static_cast<uint32_t>(subMeshes.size());
        meshNameToIndex[sm.name] = subMeshIndex;
        subMeshes.push_back(std::move(sm));
        subMeshes.back().CreateGPUBuffers(device);
    }

    return !subMeshes.empty();
}

void ModelHierarchy::AutoSliceCar(ID3D12Device* device) {
    if (subMeshes.empty()) return;
    SubMesh root = std::move(subMeshes[0]);
    Release();

    SubMesh chassis, fl, fr, rl, rr;
    chassis.name = "Body_Chassis"; chassis.type = SubMeshType::Body;
    fl.name = "Wheel_FL"; fl.type = SubMeshType::Wheel_FL;
    fr.name = "Wheel_FR"; fr.type = SubMeshType::Wheel_FR;
    rl.name = "Wheel_RL"; rl.type = SubMeshType::Wheel_RL;
    rr.name = "Wheel_RR"; rr.type = SubMeshType::Wheel_RR;

    float wheelYThreshold = 0.55f; // Bottom 55cm contains tires
    float xThreshold = 0.65f;      // Outer sides
    float zThreshold = 0.80f;      // Front / Rear split

    for (size_t i = 0; i + 2 < root.cpuVertices.size(); i += 3) {
        Vec3 triCenter = (root.cpuVertices[i].position + root.cpuVertices[i + 1].position + root.cpuVertices[i + 2].position) * 0.333f;
        SubMesh* target = &chassis;

        if (triCenter.y < wheelYThreshold && fabsf(triCenter.x) > xThreshold) {
            if (triCenter.x < -xThreshold && triCenter.z > zThreshold) target = &fl;
            else if (triCenter.x > xThreshold && triCenter.z > zThreshold) target = &fr;
            else if (triCenter.x < -xThreshold && triCenter.z < -zThreshold) target = &rl;
            else if (triCenter.x > xThreshold && triCenter.z < -zThreshold) target = &rr;
        }

        uint32_t baseIdx = (uint32_t)target->cpuVertices.size();
        for (int j = 0; j < 3; j++) {
            target->cpuVertices.push_back(root.cpuVertices[i + j]);
            target->cpuIndices.push_back(baseIdx + j);
        }
    }

    SubMesh* wheels[] = {&fl, &fr, &rl, &rr};
    for (auto w : wheels) {
        if (w->cpuVertices.empty()) continue;
        Vec3 wMin(1e30f, 1e30f, 1e30f), wMax(-1e30f, -1e30f, -1e30f);
        for (auto& v : w->cpuVertices) {
            wMin.x = std::min(wMin.x, v.position.x); wMin.y = std::min(wMin.y, v.position.y); wMin.z = std::min(wMin.z, v.position.z);
            wMax.x = std::max(wMax.x, v.position.x); wMax.y = std::max(wMax.y, v.position.y); wMax.z = std::max(wMax.z, v.position.z);
        }
        w->pivot = (wMin + wMax) * 0.5f;
        for (auto& v : w->cpuVertices) {
            v.position = v.position - w->pivot; // Center on axle pivot
        }
        w->localTransform = Mat4::Translation(w->pivot);
        w->material.baseColorFactor = {0.12f, 0.12f, 0.13f, 1.0f}; // Rubber
        w->material.roughnessFactor = 0.85f;
        w->material.metallicFactor = 0.10f;
        w->CreateGPUBuffers(device);
        subMeshes.push_back(std::move(*w));
    }

    chassis.material = root.material;
    chassis.CreateGPUBuffers(device);
    subMeshes.push_back(std::move(chassis));
}

void ModelHierarchy::UpdateWheelTransform(SubMeshType wheelType, float steeringRad, float spinRad, Vec3 suspensionOffset) {
    for (auto& sm : subMeshes) {
        if (sm.type == wheelType) {
            Mat4 steer = Mat4::RotationY(steeringRad);
            Mat4 spin  = Mat4::RotationX(spinRad);
            Mat4 offset = Mat4::Translation(sm.pivot + suspensionOffset);
            sm.runtimeTransform = spin * steer * offset;
            sm.localTransform = Mat4::Identity();
        }
    }
}

void ModelHierarchy::Release() {
    for (auto& sm : subMeshes) {
        if (sm.vertexBuffer) sm.vertexBuffer->Release();
        if (sm.indexBuffer) sm.indexBuffer->Release();
    }
    subMeshes.clear();
    meshNameToIndex.clear();
}
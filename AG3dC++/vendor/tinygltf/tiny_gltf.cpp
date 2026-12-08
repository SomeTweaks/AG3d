// Minimal GLB/gltf loader implementation
#include "tiny_gltf.h"
#include <fstream>
#include <sstream>
#include <cstring>
#include <algorithm>
#include <stdexcept>
#include "../nlohmann/json.hpp"

namespace ag3d::assets {

// Helper to read binary data
static void ReadBuffer(const uint8_t* data, size_t offset, size_t size, std::vector<uint8_t>& out) {
    out.assign(data + offset, data + offset + size);
}

static GltfVec3 ReadVec3(const nlohmann::json& j) {
    return {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
}

static GltfVec4 ReadVec4(const nlohmann::json& j) {
    return {j[0].get<float>(), j[1].get<float>(), j[2].get<float>(), j[3].get<float>()};
}

static GltfVec2 ReadVec2(const nlohmann::json& j) {
    return {j[0].get<float>(), j[1].get<float>()};
}

bool LoadGLB(const std::string& filepath, GltfModel& outModel) {
    std::ifstream file(filepath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) return false;
    
    size_t fileSize = file.tellg();
    file.seekg(0);
    
    std::vector<uint8_t> fileData(fileSize);
    file.read(reinterpret_cast<char*>(fileData.data()), fileSize);
    file.close();
    
    // Check GLB magic
    if (fileSize < 12) return false;
    const uint32_t* magic = reinterpret_cast<const uint32_t*>(fileData.data());
    if (magic[0] != 0x46546C67) return false; // "gltF"
    
    uint32_t version = magic[1];
    uint32_t totalLength = magic[2];
    if (totalLength != fileSize) return false;
    
    size_t offset = 12;
    
    // Parse chunks
    std::string jsonStr;
    std::vector<uint8_t> binData;
    
    while (offset + 8 <= fileData.size()) {
        uint32_t chunkLength = *reinterpret_cast<const uint32_t*>(fileData.data() + offset);
        uint32_t chunkType = *reinterpret_cast<const uint32_t*>(fileData.data() + offset + 4);
        offset += 8;
        
        if (offset + chunkLength > fileData.size()) break;
        
        if (chunkType == 0x4E4F534A) { // "JSON"
            jsonStr.assign(reinterpret_cast<const char*>(fileData.data() + offset), chunkLength);
        } else if (chunkType == 0x004E4942) { // "BIN\0"
            binData.assign(fileData.data() + offset, fileData.data() + offset + chunkLength);
        }
        offset += chunkLength;
    }
    
    if (jsonStr.empty()) return false;
    
    // Parse JSON
    nlohmann::json j = nlohmann::json::parse(jsonStr);
    
    // Parse buffers
    if (j.contains("buffers")) {
        for (const auto& b : j["buffers"]) {
            GltfBuffer buffer;
            buffer.uri = b.value("uri", "");
            buffer.data = binData; // GLB stores binary data in BIN chunk
            outModel.buffers.push_back(std::move(buffer));
        }
    }
    
    // Parse bufferViews
    if (j.contains("bufferViews")) {
        for (const auto& bv : j["bufferViews"]) {
            GltfBufferView view;
            view.buffer = bv.value("buffer", 0);
            view.byteOffset = bv.value("byteOffset", 0);
            view.byteLength = bv.value("byteLength", 0);
            view.byteStride = bv.value("byteStride", 0);
            view.target = bv.value("target", 0);
            outModel.bufferViews.push_back(view);
        }
    }
    
    // Parse accessors
    if (j.contains("accessors")) {
        for (const auto& acc : j["accessors"]) {
            GltfAccessor accessor;
            accessor.bufferView = acc.value("bufferView", -1);
            accessor.byteOffset = acc.value("byteOffset", 0);
            accessor.componentType = acc.value("componentType", 5126);
            accessor.count = acc.value("count", 0);
            accessor.type = acc.value("type", "SCALAR");
            if (acc.contains("min")) {
                accessor.minVal = ReadVec3(acc["min"]);
            }
            if (acc.contains("max")) {
                accessor.maxVal = ReadVec3(acc["max"]);
            }
            outModel.accessors.push_back(accessor);
        }
    }
    
    // Parse meshes
    if (j.contains("meshes")) {
        for (const auto& m : j["meshes"]) {
            GltfMesh mesh;
            mesh.name = m.value("name", "Mesh");
            if (m.contains("primitives")) {
                for (const auto& p : m["primitives"]) {
                    GltfPrimitive prim;
                    prim.mode = p.value("mode", 4);
                    prim.indices = p.value("indices", -1);
                    prim.material = p.value("material", -1);
                    
                    if (p.contains("attributes")) {
                        for (const auto& [attrName, attrVal] : p["attributes"].items()) {
                            GltfAttribute attr;
                            attr.name = attrName;
                            // The value is the accessor index
                            if (attrVal.is_number_integer()) {
                                attr.bufferView = attrVal.get<int>();
                            }
                            prim.attributes[attrName] = attr;
                        }
                    }
                    mesh.primitives.push_back(prim);
                }
            }
            outModel.meshes.push_back(mesh);
        }
    }
    
    // Parse materials
    if (j.contains("materials")) {
        for (const auto& mat : j["materials"]) {
            GltfMaterial material;
            material.name = mat.value("name", "Material");
            if (mat.contains("pbrMetallicRoughness")) {
                auto& pbr = mat["pbrMetallicRoughness"];
                if (pbr.contains("baseColorFactor")) {
                    material.baseColorFactor = ReadVec4(pbr["baseColorFactor"]);
                }
                if (pbr.contains("baseColorTexture")) {
                    material.baseColorTexture = pbr["baseColorTexture"].value("index", -1);
                }
                material.metallicFactor = pbr.value("metallicFactor", 1.0f);
                material.roughnessFactor = pbr.value("roughnessFactor", 1.0f);
            }
            outModel.materials.push_back(material);
        }
    }
    
    // Parse nodes
    if (j.contains("nodes")) {
        for (const auto& n : j["nodes"]) {
            GltfNode node;
            node.name = n.value("name", "Node");
            node.mesh = n.value("mesh", -1);
            node.skin = n.value("skin", -1);
            if (n.contains("translation")) node.translation = ReadVec3(n["translation"]);
            if (n.contains("rotation")) node.rotation = ReadVec4(n["rotation"]);
            if (n.contains("scale")) node.scale = ReadVec3(n["scale"]);
            if (n.contains("children")) {
                for (const auto& c : n["children"]) node.children.push_back(c.get<int>());
            }
            outModel.nodes.push_back(node);
        }
    }
    
    // Parse skins
    if (j.contains("skins")) {
        for (const auto& s : j["skins"]) {
            GltfSkin skin;
            skin.name = s.value("name", "Skin");
            if (s.contains("joints")) {
                for (const auto& j : s["joints"]) skin.joints.push_back(j.get<int>());
            }
            skin.inverseBindMatrices = s.value("inverseBindMatrices", -1);
            outModel.skins.push_back(skin);
        }
    }
    
    // Parse scenes
    if (j.contains("scenes")) {
        for (const auto& sc : j["scenes"]) {
            GltfScene scene;
            scene.name = sc.value("name", "Scene");
            if (sc.contains("nodes")) {
                for (const auto& n : sc["nodes"]) scene.nodes.push_back(n.get<int>());
            }
            outModel.scenes.push_back(scene);
        }
    }
    
    outModel.defaultScene = j.value("scene", 0);
    
    return true;
}

bool ConvertGLBToModelData(const GltfModel& gltf, ModelData& outData) {
    if (gltf.meshes.empty()) return false;
    
    outData.unitScale = 1.0f;
    outData.pivotBottomCenter = true;
    outData.sourcePath = "";
    
    // For each mesh, extract vertex data
    for (size_t meshIdx = 0; meshIdx < gltf.meshes.size(); ++meshIdx) {
        const auto& mesh = gltf.meshes[meshIdx];
        
        for (const auto& prim : mesh.primitives) {
            MeshResult result;
            result.name = mesh.name + "_prim" + std::to_string(&prim - &mesh.primitives[0]);
            
            // Get position attribute (required)
            auto posIt = prim.attributes.find("POSITION");
            if (posIt == prim.attributes.end()) continue;
            
            // We need to resolve the accessor
            int posAccessorIdx = -1;
            for (const auto& [name, attr] : prim.attributes) {
                // The attribute stores accessor index in bufferView field for our simple parser
                if (name == "POSITION") {
                    posAccessorIdx = attr.bufferView;
                    break;
                }
            }
            
            if (posAccessorIdx < 0 || posAccessorIdx >= static_cast<int>(gltf.accessors.size())) continue;
            
            const auto& posAccessor = gltf.accessors[posAccessorIdx];
            if (posAccessor.bufferView < 0 || posAccessor.bufferView >= static_cast<int>(gltf.bufferViews.size())) continue;
            
            const auto& posView = gltf.bufferViews[posAccessor.bufferView];
            if (posView.buffer >= static_cast<int>(gltf.buffers.size())) continue;
            
            const auto& buffer = gltf.buffers[posView.buffer];
            
            // Read positions
            size_t posOffset = posView.byteOffset + posAccessor.byteOffset;
            size_t posStride = posView.byteStride ? posView.byteStride : 12; // 3 floats
            int vecSize = (posAccessor.type == "VEC3") ? 3 : 3;
            
            result.positions.reserve(posAccessor.count);
            for (int i = 0; i < posAccessor.count; ++i) {
                size_t offset = posOffset + i * posStride;
                if (offset + vecSize * 4 <= buffer.data.size()) {
                    float x = *reinterpret_cast<const float*>(&buffer.data[offset]);
                    float y = *reinterpret_cast<const float*>(&buffer.data[offset + 4]);
                    float z = *reinterpret_cast<const float*>(&buffer.data[offset + 8]);
                    result.positions.push_back({x, y, z});
                }
            }
            
            // Read normals
            auto normIt = prim.attributes.find("NORMAL");
            if (normIt != prim.attributes.end()) {
                int normAccessorIdx = normIt->second.bufferView;
                if (normAccessorIdx >= 0 && normAccessorIdx < static_cast<int>(gltf.accessors.size())) {
                    const auto& normAccessor = gltf.accessors[normAccessorIdx];
                    const auto& normView = gltf.bufferViews[normAccessor.bufferView];
                    const auto& normBuffer = gltf.buffers[normView.buffer];
                    size_t normOffset = normView.byteOffset + normAccessor.byteOffset;
                    size_t normStride = normView.byteStride ? normView.byteStride : 12;
                    
                    result.normals.reserve(normAccessor.count);
                    for (int i = 0; i < normAccessor.count; ++i) {
                        size_t offset = normOffset + i * normStride;
                        if (offset + 12 <= normBuffer.data.size()) {
                            float x = *reinterpret_cast<const float*>(&normBuffer.data[offset]);
                            float y = *reinterpret_cast<const float*>(&normBuffer.data[offset + 4]);
                            float z = *reinterpret_cast<const float*>(&normBuffer.data[offset + 8]);
                            result.normals.push_back({x, y, z});
                        }
                    }
                }
            }
            
            // Read texcoords
            auto uvIt = prim.attributes.find("TEXCOORD_0");
            if (uvIt != prim.attributes.end()) {
                int uvAccessorIdx = uvIt->second.bufferView;
                if (uvAccessorIdx >= 0 && uvAccessorIdx < static_cast<int>(gltf.accessors.size())) {
                    const auto& uvAccessor = gltf.accessors[uvAccessorIdx];
                    const auto& uvView = gltf.bufferViews[uvAccessor.bufferView];
                    const auto& uvBuffer = gltf.buffers[uvView.buffer];
                    size_t uvOffset = uvView.byteOffset + uvAccessor.byteOffset;
                    size_t uvStride = uvView.byteStride ? uvView.byteStride : 8;
                    
                    result.texcoords.reserve(uvAccessor.count);
                    for (int i = 0; i < uvAccessor.count; ++i) {
                        size_t offset = uvOffset + i * uvStride;
                        if (offset + 8 <= uvBuffer.data.size()) {
                            float u = *reinterpret_cast<const float*>(&uvBuffer.data[offset]);
                            float v = *reinterpret_cast<const float*>(&uvBuffer.data[offset + 4]);
                            result.texcoords.push_back({u, 1.0f - v}); // Flip V
                        }
                    }
                }
            }
            
            // Read indices
            if (prim.indices >= 0 && prim.indices < static_cast<int>(gltf.accessors.size())) {
                const auto& idxAccessor = gltf.accessors[prim.indices];
                const auto& idxView = gltf.bufferViews[idxAccessor.bufferView];
                const auto& idxBuffer = gltf.buffers[idxView.buffer];
                size_t idxOffset = idxView.byteOffset + idxAccessor.byteOffset;
                
                result.indices.reserve(idxAccessor.count);
                int componentType = idxAccessor.componentType;
                
                if (componentType == 5123) { // UNSIGNED_SHORT
                    for (int i = 0; i < idxAccessor.count; ++i) {
                        size_t offset = idxOffset + i * 2;
                        if (offset + 2 <= idxBuffer.data.size()) {
                            uint16_t idx = *reinterpret_cast<const uint16_t*>(&idxBuffer.data[offset]);
                            result.indices.push_back(idx);
                        }
                    }
                } else if (componentType == 5125) { // UNSIGNED_INT
                    for (int i = 0; i < idxAccessor.count; ++i) {
                        size_t offset = idxOffset + i * 4;
                        if (offset + 4 <= idxBuffer.data.size()) {
                            uint32_t idx = *reinterpret_cast<const uint32_t*>(&idxBuffer.data[offset]);
                            result.indices.push_back(idx);
                        }
                    }
                }
            }
            
            // Ensure we have normals and texcoords
            if (result.normals.size() < result.positions.size()) {
                result.normals.resize(result.positions.size(), Vector3{0.0f, 1.0f, 0.0f});
            }
            if (result.texcoords.size() < result.positions.size()) {
                result.texcoords.resize(result.positions.size(), Vector2{0.0f, 0.0f});
            }
            
            outData.meshes.push_back(std::move(result));
            outData.meshToMaterial.push_back(prim.material >= 0 ? prim.material : 0);
        }
    }
    
    // Material names
    for (const auto& mat : gltf.materials) {
        outData.materialNames.push_back(mat.name.empty() ? "Material_" + std::to_string(outData.materialNames.size()) : mat.name);
    }
    if (outData.materialNames.empty()) {
        outData.materialNames.push_back("Default");
    }
    
    return true;
}

} // namespace ag3d::assets
// Minimal GLB/gltf loader for ReHuman base meshes
// Based on tinygltf concepts but simplified for our use case
#pragma once

#include <string>
#include <vector>
#include <map>
#include <cstdint>
#include <memory>

#include "../../src/Assets/ModelImporter.h"

namespace ag3d::assets {

struct GltfVec3 { float x, y, z; };
struct GltfVec2 { float x, y; };
struct GltfVec4 { float x, y, z, w; };

struct GltfAttribute {
    std::string name;
    int bufferView = -1;
    int byteOffset = 0;
    std::string type; // "SCALAR", "VEC2", "VEC3", "VEC4"
    int componentType = 5126; // FLOAT
    int count = 0;
    int byteStride = 0;
    GltfVec3 minVal{0,0,0}, maxVal{0,0,0};
};

struct GltfPrimitive {
    std::map<std::string, GltfAttribute> attributes;
    int indices = -1;
    int material = -1;
    int mode = 4; // TRIANGLES
};

struct GltfMesh {
    std::string name;
    std::vector<GltfPrimitive> primitives;
};

struct GltfBufferView {
    int buffer = 0;
    int byteOffset = 0;
    int byteLength = 0;
    int byteStride = 0;
    int target = 0;
};

struct GltfBuffer {
    std::vector<uint8_t> data;
    std::string uri;
};

struct GltfAccessor {
    int bufferView = -1;
    int byteOffset = 0;
    int componentType = 5126;
    int count = 0;
    std::string type;
    GltfVec3 minVal{0,0,0}, maxVal{0,0,0};
};

struct GltfMaterial {
    std::string name;
    GltfVec4 baseColorFactor{1,1,1,1};
    int baseColorTexture = -1;
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
};

struct GltfNode {
    std::string name;
    int mesh = -1;
    int skin = -1;
    GltfVec3 translation{0,0,0};
    GltfVec4 rotation{0,0,0,1};
    GltfVec3 scale{1,1,1};
    std::vector<int> children;
};

struct GltfSkin {
    std::string name;
    std::vector<int> joints;
    int inverseBindMatrices = -1;
};

struct GltfScene {
    std::string name;
    std::vector<int> nodes;
};

struct GltfModel {
    std::vector<GltfBuffer> buffers;
    std::vector<GltfBufferView> bufferViews;
    std::vector<GltfAccessor> accessors;
    std::vector<GltfMesh> meshes;
    std::vector<GltfMaterial> materials;
    std::vector<GltfNode> nodes;
    std::vector<GltfSkin> skins;
    std::vector<GltfScene> scenes;
    int defaultScene = 0;
};

// Parse GLB/gltf file
bool LoadGLB(const std::string& filepath, GltfModel& outModel);

// Convert loaded GLB to our ModelData format
bool ConvertGLBToModelData(const GltfModel& gltf, ModelData& outData);

} // namespace ag3d::assets
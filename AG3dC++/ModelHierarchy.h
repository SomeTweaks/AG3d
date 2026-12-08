#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <vector>
#include <string>
#include <memory>
#include <unordered_map>
#include <cmath>
#include <cstdint>
#include <algorithm>

struct Vec2 { float u=0, v=0; };
struct Vec3 { 
    float x=0, y=0, z=0; 
    Vec3()=default;
    Vec3(float x, float y, float z): x(x), y(y), z(z) {}
    Vec3 operator+(Vec3 b) const { return {x+b.x, y+b.y, z+b.z}; }
    Vec3 operator-(Vec3 b) const { return {x-b.x, y-b.y, z-b.z}; }
    Vec3 operator*(float s) const { return {x*s, y*s, z*s}; }
    float dot(Vec3 b) const { return x*b.x + y*b.y + z*b.z; }
    Vec3 cross(Vec3 b) const { return {y*b.z - z*b.y, z*b.x - x*b.z, x*b.y - y*b.x}; }
    float length() const { return sqrtf(std::max(0.0f, dot(*this))); }
    Vec3 normalize() const { float l = length(); return l > 1e-6f ? *this * (1.0f / l) : Vec3(0,1,0); }
};
struct Vec4 { float x=0, y=0, z=0, w=1; };

struct AABB {
    Vec3 min;
    Vec3 max;
};

struct Mat4 {
    float m[4][4] = {0};
    Mat4() { m[0][0]=1; m[1][1]=1; m[2][2]=1; m[3][3]=1; }
    static Mat4 Identity() { return Mat4(); }
    Mat4 operator*(const Mat4& b) const {
        Mat4 r;
        for (int i = 0; i < 4; i++) {
            for (int j = 0; j < 4; j++) {
                r.m[i][j] = m[i][0]*b.m[0][j] + m[i][1]*b.m[1][j] + m[i][2]*b.m[2][j] + m[i][3]*b.m[3][j];
            }
        }
        return r;
    }
    static Mat4 Translation(Vec3 t) {
        Mat4 r; r.m[3][0] = t.x; r.m[3][1] = t.y; r.m[3][2] = t.z; return r;
    }
    static Mat4 RotationX(float a) {
        Mat4 r; float c = cosf(a), s = sinf(a);
        r.m[1][1] = c;  r.m[1][2] = s;
        r.m[2][1] = -s; r.m[2][2] = c;
        return r;
    }
    static Mat4 RotationY(float a) {
        Mat4 r; float c = cosf(a), s = sinf(a);
        r.m[0][0] = c;  r.m[0][2] = s;
        r.m[2][0] = -s; r.m[2][2] = c;
        return r;
    }
    static Mat4 LookAtLH(Vec3 eye, Vec3 target, Vec3 up) {
        Vec3 z = (target - eye).normalize();
        Vec3 x = up.cross(z).normalize();
        Vec3 y = z.cross(x);
        Mat4 r;
        r.m[0][0] = x.x;  r.m[0][1] = y.x;  r.m[0][2] = z.x;  r.m[0][3] = 0.0f;
        r.m[1][0] = x.y;  r.m[1][1] = y.y;  r.m[1][2] = z.y;  r.m[1][3] = 0.0f;
        r.m[2][0] = x.z;  r.m[2][1] = y.z;  r.m[2][2] = z.z;  r.m[2][3] = 0.0f;
        r.m[3][0] = -x.dot(eye);
        r.m[3][1] = -y.dot(eye);
        r.m[3][2] = -z.dot(eye);
        r.m[3][3] = 1.0f;
        return r;
    
    }

    
    static Mat4 PerspectiveFovLH(float fovY, float aspect, float zn, float zf) {
        float h = 1.0f / tanf(fovY * 0.5f);
        float w = h / aspect;
        float d = zf / (zf - zn);
        Mat4 r;
        r.m[0][0] = w;    r.m[0][1] = 0.0f; r.m[0][2] = 0.0f;     r.m[0][3] = 0.0f;
        r.m[1][0] = 0.0f; r.m[1][1] = h;    r.m[1][2] = 0.0f;     r.m[1][3] = 0.0f;
        r.m[2][0] = 0.0f; r.m[2][1] = 0.0f; r.m[2][2] = d;       r.m[2][3] = 1.0f;
        r.m[3][0] = 0.0f; r.m[3][0] = 0.0f; r.m[3][2] = -zn * d; r.m[3][3] = 0.0f;
        return r;
    }
};

struct VertexLayout {
    Vec3 position;
    Vec2 texCoord;
    Vec3 normal;
    Vec3 tangent;
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
};

struct MaterialDescriptor {
    std::string name;
    Vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    float metallicFactor = 0.85f;
    float roughnessFactor = 0.18f;
    float textureTiling = 1.0f;
    std::string albedoTexturePath = "";

    void Save(const std::string& path);
    void Load(const std::string& path);
};

enum class SubMeshType {
    Body,
    Wheel_FL,
    Wheel_FR,
    Wheel_RL,
    Wheel_RR,
    Interior,
    Glass,
    Generic
};

struct SubMesh {
    std::string name;
    SubMeshType type = SubMeshType::Generic;
    uint32_t vertexCount = 0;
    uint32_t indexCount = 0;

    std::vector<VertexLayout> cpuVertices;
    std::vector<uint32_t> cpuIndices;

    ID3D12Resource* vertexBuffer = nullptr;
    ID3D12Resource* indexBuffer = nullptr;
    D3D12_VERTEX_BUFFER_VIEW vbView{};
    D3D12_INDEX_BUFFER_VIEW ibView{};

    Vec3 pivot{0.0f, 0.0f, 0.0f};
    Mat4 localTransform = Mat4::Identity();
    Mat4 runtimeTransform = Mat4::Identity();
    MaterialDescriptor material;

    void CreateGPUBuffers(ID3D12Device* device);
};

class ModelHierarchy {
public:
    std::string name;
    std::vector<SubMesh> subMeshes;
    std::unordered_map<std::string, uint32_t> meshNameToIndex;

    bool LoadFromFile(ID3D12Device* device, const std::string& path);
    void AutoSliceCar(ID3D12Device* device);
    void UpdateWheelTransform(SubMeshType wheelType, float steeringRad, float spinRad, Vec3 suspensionOffset);
    void Release();

private:
    bool LoadFromFileInternal(ID3D12Device* device, const std::string& path);
    SubMeshType DeduceMeshType(const std::string& rawName, Vec3 center);
};
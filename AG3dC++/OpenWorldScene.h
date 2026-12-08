#pragma once

#include "ModelHierarchy.h"
#include <windows.h>

class EditorCamera {
public:
    Vec3 position{0.0f, 90.0f, -210.0f};
    float yaw = 0.0f;
    float pitch = -0.22f;
    float moveSpeed = 90.0f;
    float lookSensitivity = 0.0025f;
    bool wasLookEnabled = false;

    void Update(HWND window, float deltaSeconds, bool enabled);
    Mat4 GetViewMatrix() const;
};

SubMesh BuildProceduralOpenWorldTerrain(uint32_t gridCells = 128, float cellSize = 16.0f);
float SampleProceduralOpenWorldTerrainHeight(float x, float z);
bool RecalculateProceduralOpenWorldTerrainNormals(SubMesh& terrain);
bool SculptProceduralOpenWorldTerrain(SubMesh& terrain, float centerX,
                                      float centerZ, float radius,
                                      float strength, bool lowerTerrain);
bool PaintProceduralOpenWorldTerrain(SubMesh& terrain, float centerX,
                                     float centerZ, float radius,
                                     Vec4 color, float opacity);
bool PaintProceduralOpenWorldTerrainTexture(SubMesh& terrain, float centerX,
                                            float centerZ, float radius,
                                            float opacity);
bool FillProceduralOpenWorldTerrainTexture(SubMesh& terrain, float weight);

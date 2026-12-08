#pragma once
#include "imgui.h"
#include "settings_fields.h"
#include "ModelHierarchy.h"
#include "OpenWorldScene.h"
#include "OpenWorldProject.h"
#include <filesystem>
#include <algorithm>
#include <cctype>
#include <vector>
#include <string>

namespace fs = std::filesystem;

enum class EditorTool {
    Select,
    Sculpt,
    Foliage,
    Paint
};

class EditorWorkspace {
public:
    int selectedSubMeshIndex = 0;
    fs::path currentDirectory = ".";
    std::string selectedAssetPath = "";
    bool requestModelLoad = false;
    std::string requestedModelPath = "";
    bool requestTerrainRegenerate = false;
    bool requestWorldSave = false;
    bool requestWorldLoad = false;
    bool requestTerrainCreate = false;
    bool requestModelPlacement = false;
    bool requestTerrainSculpt = false;
    bool requestTerrainPaint = false;
    bool requestFoliagePaint = false;
    bool requestTerrainTextureFill = false;
    bool requestTerrainTextureClear = false;
    bool requestTerrainTextureReset = false;
    bool requestWaterCreate = false;
    bool requestWaterToggle = false;
    bool waterSimulationActive = false;
    std::string requestedPlacementPath;
    float requestedPlacementU = 0.5f;
    float requestedPlacementV = 0.5f;
    EditorTool activeTool = EditorTool::Select;
    float brushRadius = 24.0f;
    float brushStrength = 5.0f;
    float paintOpacity = 0.65f;
    Vec4 paintColor{0.25f, 0.34f, 0.16f, 1.0f};
    bool lowerTerrain = false;
    bool terrainSettingsChanged = false;
    std::string worldProjectStatus;
    uint32_t lppeActiveLevel = 0;
    uint32_t lppeLevelCount = 0;

    void ApplyEditorTheme() {
        ImGuiStyle& style = ImGui::GetStyle();
        ImVec4* colors = style.Colors;

        colors[ImGuiCol_WindowBg]           = ImVec4(0.11f, 0.11f, 0.12f, 1.00f);
        colors[ImGuiCol_Header]             = ImVec4(0.20f, 0.22f, 0.24f, 1.00f);
        colors[ImGuiCol_HeaderHovered]      = ImVec4(0.26f, 0.59f, 0.98f, 0.65f);
        colors[ImGuiCol_HeaderActive]       = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
        colors[ImGuiCol_Button]             = ImVec4(0.18f, 0.19f, 0.20f, 1.00f);
        colors[ImGuiCol_ButtonHovered]      = ImVec4(0.28f, 0.30f, 0.32f, 1.00f);
        colors[ImGuiCol_ButtonActive]       = ImVec4(0.06f, 0.53f, 0.98f, 1.00f);
        colors[ImGuiCol_FrameBg]            = ImVec4(0.16f, 0.16f, 0.17f, 1.00f);
        colors[ImGuiCol_FrameBgHovered]     = ImVec4(0.22f, 0.23f, 0.25f, 1.00f);
        colors[ImGuiCol_FrameBgActive]      = ImVec4(0.28f, 0.29f, 0.32f, 1.00f);
        colors[ImGuiCol_Tab]                = ImVec4(0.14f, 0.15f, 0.17f, 1.00f);
        colors[ImGuiCol_TabHovered]         = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
        colors[ImGuiCol_TabActive]          = ImVec4(0.20f, 0.22f, 0.24f, 1.00f);
        colors[ImGuiCol_TitleBg]            = ImVec4(0.09f, 0.09f, 0.10f, 1.00f);
        colors[ImGuiCol_TitleBgActive]      = ImVec4(0.12f, 0.12f, 0.13f, 1.00f);

        style.WindowRounding = 4.0f;
        style.FrameRounding = 3.0f;
        style.GrabRounding = 3.0f;
        style.ScrollbarRounding = 4.0f;
    }

    void RenderWorkspace(D3D12_GPU_DESCRIPTOR_HANDLE viewportTextureSRV,
                         ModelHierarchy& model, ID3D12Device* device,
                         EditorCamera& camera, uint32_t& terrainGridCells,
                         float& terrainCellSize, bool& hasTerrain,
                         std::vector<OpenWorldPlacedModel>& placedModels,
                         int& selectedPlacedModel,
                         std::vector<Vec3>& foliageInstances,
                         std::string& terrainTexturePath,
                         std::string& terrainPaintTexturePath,
                         float& terrainTextureTiling,
                         bool selectedModelHasLPPE) {
        ApplyEditorTheme();

        ImGuiIO& io = ImGui::GetIO();
        float screenW = io.DisplaySize.x;
        float screenH = io.DisplaySize.y;

        const float topMenuH = 24.0f;
        const float leftW = std::clamp(screenW * 0.19f, 220.0f, 320.0f);
        const float rightW = std::clamp(screenW * 0.23f, 280.0f, 380.0f);
        const float bottomH = std::clamp(screenH * 0.28f, 180.0f, 300.0f);
        const float centerW = std::max(1.0f, screenW - leftW - rightW);
        const float centerH = std::max(1.0f, screenH - topMenuH - bottomH);

        // 1. Top Menu Bar
        RenderTopMenuBar(model, hasTerrain);

        // 2. Left Panel: Scene Hierarchy
        ImGui::SetNextWindowPos(ImVec2(0.0f, topMenuH));
        ImGui::SetNextWindowSize(ImVec2(leftW, screenH - topMenuH - bottomH));
        RenderSceneHierarchy(model, hasTerrain, placedModels, selectedPlacedModel,
                             terrainPaintTexturePath);

        // 3. Center Panel: 3D Viewport
        ImGui::SetNextWindowPos(ImVec2(leftW, topMenuH));
        ImGui::SetNextWindowSize(ImVec2(centerW, centerH));
        RenderMainViewport(viewportTextureSRV, centerW, centerH, hasTerrain,
                           foliageInstances, placedModels, selectedPlacedModel,
                           terrainPaintTexturePath);

        // 4. Right Panel: Details / Inspector
        ImGui::SetNextWindowPos(ImVec2(screenW - rightW, topMenuH));
        ImGui::SetNextWindowSize(ImVec2(rightW, screenH - topMenuH));
        RenderInspectorPanel(model, device, camera, terrainGridCells, terrainCellSize,
                             hasTerrain, foliageInstances, placedModels,
                             selectedPlacedModel, terrainTexturePath,
                             terrainPaintTexturePath, terrainTextureTiling,
                             selectedModelHasLPPE);

        // 5. Bottom Panel: Content Browser
        ImGui::SetNextWindowPos(ImVec2(0.0f, screenH - bottomH));
        ImGui::SetNextWindowSize(ImVec2(screenW - rightW, bottomH));
        RenderContentBrowser(model);
    }

private:
    static bool IsTextureFile(const fs::path& path) {
        std::string extension = path.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return extension == ".png" || extension == ".jpg" ||
               extension == ".jpeg" || extension == ".bmp" ||
               extension == ".tga" || extension == ".psd" ||
               extension == ".gif";
    }

    static bool AcceptTextureDrop(std::string& destination) {
        if (!ImGui::BeginDragDropTarget()) {
            return false;
        }
        const ImGuiPayload* payload =
            ImGui::AcceptDragDropPayload("AG3D_TEXTURE_PATH");
        bool accepted = false;
        if (payload && payload->Delivery && payload->Data &&
            payload->DataSize > 1) {
            std::string path(static_cast<const char*>(payload->Data),
                             static_cast<size_t>(payload->DataSize) - 1);
            if (IsTextureFile(fs::path(path))) {
                destination = std::move(path);
                accepted = true;
            }
        }
        ImGui::EndDragDropTarget();
        return accepted;
    }

    void RenderTopMenuBar(ModelHierarchy& model, bool hasTerrain) {
        if (ImGui::BeginMainMenuBar()) {
            if (ImGui::BeginMenu("File")) {
                if (ImGui::MenuItem("Save World", "Ctrl+Shift+S")) {
                    requestWorldSave = true;
                }
                if (ImGui::MenuItem("Load World")) {
                    requestWorldLoad = true;
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Save All Materials (.mat)", "Ctrl+S")) {
                    for (auto& sm : model.subMeshes) sm.material.Save(sm.name + ".mat");
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Exit", "Alt+F4")) { PostQuitMessage(0); }
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("World")) {
                if (!hasTerrain && ImGui::MenuItem("Create Landscape")) {
                    requestTerrainCreate = true;
                } else if (hasTerrain && ImGui::MenuItem("Regenerate Procedural Landscape")) {
                    requestTerrainRegenerate = true;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Tools")) {
                if (ImGui::MenuItem("Select", nullptr, activeTool == EditorTool::Select)) {
                    activeTool = EditorTool::Select;
                }
                if (hasTerrain &&
                    ImGui::MenuItem("Sculpt Landscape", nullptr,
                                    activeTool == EditorTool::Sculpt)) {
                    activeTool = EditorTool::Sculpt;
                }
                if (ImGui::MenuItem("Paint Foliage", nullptr,
                                    activeTool == EditorTool::Foliage)) {
                    activeTool = EditorTool::Foliage;
                }
                if (ImGui::MenuItem("Paint Landscape", nullptr,
                                    activeTool == EditorTool::Paint)) {
                    activeTool = EditorTool::Paint;
                }
                ImGui::EndMenu();
            }
            ImGui::EndMainMenuBar();
        }
    }

    void RenderSceneHierarchy(ModelHierarchy& model, bool hasTerrain,
                              std::vector<OpenWorldPlacedModel>& placedModels,
                              int& selectedPlacedModel,
                              std::string& terrainPaintTexturePath) {
        ImGui::Begin("Scene Hierarchy", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
        if (ImGui::TreeNodeEx("World", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (hasTerrain) {
                ImGui::TreeNodeEx("Landscape##terrain",
                    ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen);
                if (AcceptTextureDrop(terrainPaintTexturePath)) {
                    requestTerrainTextureReset = true;
                }
            }
            if (ImGui::TreeNodeEx("Placed Models", ImGuiTreeNodeFlags_DefaultOpen)) {
                for (size_t i = 0; i < placedModels.size(); ++i) {
                    const std::string label =
                        fs::path(placedModels[i].path).filename().string() +
                        "##placed_" + std::to_string(i);
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::Checkbox("##visible", &placedModels[i].visible);
                    ImGui::SameLine();
                    if (ImGui::Selectable(label.c_str(),
                                          selectedPlacedModel == static_cast<int>(i))) {
                        selectedPlacedModel = static_cast<int>(i);
                    }
                    if (AcceptTextureDrop(placedModels[i].texturePath)) {
                        selectedPlacedModel = static_cast<int>(i);
                    }
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
            if (!model.subMeshes.empty() &&
                ImGui::TreeNodeEx(model.name.empty() ? "Imported Model" : model.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                for (size_t i = 0; i < model.subMeshes.size(); i++) {
                    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
                    if (selectedSubMeshIndex == (int)i) flags |= ImGuiTreeNodeFlags_Selected;

                    const uint32_t triangleCount = model.subMeshes[i].indexCount > 0
                        ? model.subMeshes[i].indexCount / 3
                        : model.subMeshes[i].vertexCount / 3;
                    std::string label = model.subMeshes[i].name + " [" + std::to_string(triangleCount) + " tris]";
                    ImGui::TreeNodeEx((void*)(intptr_t)i, flags, "%s", label.c_str());

                    if (ImGui::IsItemClicked()) {
                        selectedSubMeshIndex = (int)i;
                    }
                    if (AcceptTextureDrop(model.subMeshes[i].material.albedoTexturePath)) {
                        selectedSubMeshIndex = static_cast<int>(i);
                    }
                }
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
        ImGui::End();
    }

    void RenderInspectorPanel(ModelHierarchy& model, ID3D12Device* device,
                              EditorCamera& camera, uint32_t& terrainGridCells,
                              float& terrainCellSize, bool& hasTerrain,
                              std::vector<Vec3>& foliageInstances,
                              std::vector<OpenWorldPlacedModel>& placedModels,
                              int selectedPlacedModel,
                              std::string& terrainTexturePath,
                              std::string& terrainPaintTexturePath,
                              float& terrainTextureTiling,
                              bool selectedModelHasLPPE) {
        ImGui::Begin("Details / Inspector", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);

        if (selectedPlacedModel >= 0 &&
            static_cast<size_t>(selectedPlacedModel) < placedModels.size() &&
            ImGui::CollapsingHeader("Selected Model Transform",
                                    ImGuiTreeNodeFlags_DefaultOpen)) {
            OpenWorldPlacedModel& selected =
                placedModels[static_cast<size_t>(selectedPlacedModel)];
            ImGui::TextWrapped("%s", fs::path(selected.path).filename().string().c_str());
            ImGui::DragFloat3("Location", &selected.position.x, 0.5f);
            ImGui::DragFloat("Yaw (deg)", &selected.yawDegrees, 0.5f);
            ImGui::DragFloat("Uniform scale", &selected.uniformScale, 0.01f,
                             0.01f, 100.0f, "%.2f");
            selected.uniformScale = std::clamp(selected.uniformScale, 0.01f, 100.0f);
            if (selectedModelHasLPPE) {
                ImGui::Checkbox("Use LPPE (Nanite-like LOD)", &selected.useLPPE);
            } else {
                ImGui::TextDisabled("LPPE unavailable for this mesh (< 500 triangles).");
            }
            if (ImGui::Button("Clear selected model texture", ImVec2(-1, 24)) &&
                !selected.texturePath.empty()) {
                selected.texturePath.clear();
            }
            ImGui::TextDisabled("Drop a texture on the model in the hierarchy.");
            if (AcceptTextureDrop(selected.texturePath)) {
                worldProjectStatus = "Applied texture to selected model";
            }
            if (!selected.texturePath.empty()) {
                ImGui::TextWrapped("Texture: %s", fs::path(selected.texturePath).filename().string().c_str());
                ImGui::DragFloat("Texture repeat", &selected.textureTiling,
                                 0.05f, 0.01f, 128.0f, "%.2f");
                selected.textureTiling =
                    std::clamp(selected.textureTiling, 0.01f, 128.0f);
            }
        }

        if (selectedSubMeshIndex >= 0 && selectedSubMeshIndex < (int)model.subMeshes.size()) {
            SubMesh& sm = model.subMeshes[selectedSubMeshIndex];

            if (ImGui::CollapsingHeader("Material Editor (.mat)", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Text("Active Mesh: %s", sm.name.c_str());
                ImGui::ColorEdit4("Base Color", &sm.material.baseColorFactor.x);
                ImGui::SliderFloat("Roughness", &sm.material.roughnessFactor, 0.0f, 1.0f);
                ImGui::SliderFloat("Metallic", &sm.material.metallicFactor, 0.0f, 1.0f);
                ImGui::DragFloat("Texture repeat", &sm.material.textureTiling,
                                 0.05f, 0.01f, 128.0f, "%.2f");
                sm.material.textureTiling =
                    std::clamp(sm.material.textureTiling, 0.01f, 128.0f);

                char texBuf[256];
                strncpy(texBuf, sm.material.albedoTexturePath.c_str(), sizeof(texBuf) - 1);
                texBuf[sizeof(texBuf) - 1] = '\0';
                if (ImGui::InputText("Albedo Texture", texBuf, sizeof(texBuf))) {
                    sm.material.albedoTexturePath = texBuf;
                }
                if (ImGui::Button("Clear active mesh texture", ImVec2(-1, 24)) &&
                    !sm.material.albedoTexturePath.empty()) {
                    sm.material.albedoTexturePath.clear();
                }
                AcceptTextureDrop(sm.material.albedoTexturePath);

                if (ImGui::Button("Save .MAT File")) {
                    sm.material.Save(sm.name + ".mat");
                }
                ImGui::SameLine();
                if (ImGui::Button("Load .MAT File")) {
                    sm.material.Load(sm.name + ".mat");
                }
            }
        }

        if (ImGui::CollapsingHeader("Landscape", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (!hasTerrain) {
                ImGui::TextWrapped("This world is empty. Create a landscape when you are ready.");
                if (ImGui::Button("Create Landscape", ImVec2(-1, 28))) {
                    requestTerrainCreate = true;
                }
            } else {
                ImGui::Text("Procedural heightfield");
                int gridCells = static_cast<int>(terrainGridCells);
                if (ImGui::SliderInt("Grid cells", &gridCells, 16, 512)) {
                    terrainGridCells = static_cast<uint32_t>(gridCells);
                    terrainSettingsChanged = true;
                }
                if (ImGui::SliderFloat("Cell size (m)", &terrainCellSize, 2.0f, 64.0f, "%.1f")) {
                    terrainSettingsChanged = true;
                }
                ImGui::Text("World size: %.0f x %.0f m",
                            terrainGridCells * terrainCellSize,
                            terrainGridCells * terrainCellSize);
                ImGui::Text("Base: %s",
                    terrainTexturePath.empty() ? "(default)" :
                    fs::path(terrainTexturePath).filename().string().c_str());
                ImGui::Button("Drop base texture here", ImVec2(-1, 24));
                AcceptTextureDrop(terrainTexturePath);
                if (!terrainTexturePath.empty() &&
                    ImGui::Button("Clear base texture", ImVec2(-1, 22))) {
                    terrainTexturePath.clear();
                }
                ImGui::Text("Paint layer: %s",
                    terrainPaintTexturePath.empty() ? "(none)" :
                    fs::path(terrainPaintTexturePath).filename().string().c_str());
                ImGui::Button("Drop paint texture here", ImVec2(-1, 24));
                if (AcceptTextureDrop(terrainPaintTexturePath)) {
                    requestTerrainTextureReset = true;
                }
                if (!terrainPaintTexturePath.empty() &&
                    ImGui::Button("Remove paint texture", ImVec2(-1, 22))) {
                    terrainPaintTexturePath.clear();
                    requestTerrainTextureReset = true;
                }
                ImGui::DragFloat("Texture repeat", &terrainTextureTiling,
                                 0.05f, 0.01f, 128.0f, "%.2f");
                terrainTextureTiling =
                    std::clamp(terrainTextureTiling, 0.01f, 128.0f);
                if (ImGui::Button("Fill landscape with paint texture",
                                  ImVec2(-1, 26))) {
                    requestTerrainTextureFill = true;
                }
                if (ImGui::Button("Clear painted texture layer",
                                  ImVec2(-1, 26))) {
                    requestTerrainTextureClear = true;
                }
                ImGui::Text("LPPE LOD: %u / %u", lppeActiveLevel,
                            lppeLevelCount > 0 ? lppeLevelCount - 1 : 0);
                if (ImGui::Button("Apply / Regenerate Landscape", ImVec2(-1, 28))) {
                    requestTerrainRegenerate = true;
                }
            }
            ImGui::TextDisabled("WASD + right mouse: fly camera; Q/E: vertical; Shift: fast.");
        }

        if (ImGui::CollapsingHeader("World Tools", ImGuiTreeNodeFlags_DefaultOpen)) {
            const char* tools[] = {"Select", "Sculpt", "Foliage", "Paint"};
            int currentTool = static_cast<int>(activeTool);
            if (ImGui::Combo("Active tool", &currentTool, tools, 4)) {
                activeTool = static_cast<EditorTool>(currentTool);
            }
            if (activeTool != EditorTool::Select) {
                ImGui::SliderFloat("Brush radius (m)", &brushRadius, 1.0f, 128.0f);
            }
            if (activeTool == EditorTool::Sculpt) {
                ImGui::SliderFloat("Brush strength", &brushStrength, 0.1f, 30.0f);
                ImGui::Checkbox("Lower terrain", &lowerTerrain);
                if (!hasTerrain) {
                    ImGui::TextDisabled("Create a landscape to sculpt.");
                }
            } else if (activeTool == EditorTool::Foliage) {
                ImGui::Text("Foliage instances: %zu", foliageInstances.size());
                ImGui::TextDisabled("GPU instancing: two draws for the foliage batch.");
                ImGui::TextDisabled("Click the landscape to paint trees.");
            } else if (activeTool == EditorTool::Paint) {
                ImGui::ColorEdit4("Terrain paint color", &paintColor.x);
                ImGui::SliderFloat("Paint opacity", &paintOpacity, 0.05f, 1.0f);
            }
            ImGui::TextDisabled("Left-click in viewport applies the active tool.");
        }

        if (ImGui::CollapsingHeader("Water Simulation", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::Button("+ Water", ImVec2(-1, 26))) {
                requestWaterCreate = true;
            }
            if (ImGui::Button(waterSimulationActive ? "Pause Simulation" : "Simulate",
                              ImVec2(-1, 26))) {
                requestWaterToggle = true;
            }
            ImGui::TextDisabled("Sources and particles are GPU-instanced in one batch.");
        }

        if (!worldProjectStatus.empty()) {
            ImGui::Separator();
            ImGui::TextWrapped("%s", worldProjectStatus.c_str());
        }

        if (ImGui::CollapsingHeader("Editor Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SliderFloat("Fly Speed (m/s)", &camera.moveSpeed, 5.0f, 300.0f);
            ImGui::SliderFloat("Look Sensitivity", &camera.lookSensitivity, 0.0005f, 0.01f, "%.4f");
            ImGui::Text("Position: %.1f, %.1f, %.1f",
                        camera.position.x, camera.position.y, camera.position.z);
        }

        ImGui::End();
    }

    void RenderContentBrowser(ModelHierarchy& model) {
        ImGui::Begin("Content Browser", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
        ImGui::Text("Folder: %s", currentDirectory.string().c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("Double-click OBJ to preview; drag OBJ to place, or textures to apply.");
        if (ImGui::Button("Up [..]")) {
            if (currentDirectory.has_parent_path()) currentDirectory = currentDirectory.parent_path();
        }
        ImGui::Separator();

        float padding = 12.0f;
        float thumbSize = 75.0f;
        float cellSize = thumbSize + padding;
        float availW = ImGui::GetContentRegionAvail().x;
        int cols = (int)(availW / cellSize);
        if (cols < 1) cols = 1;

        ImGui::Columns(cols, nullptr, false);

        if (fs::exists(currentDirectory)) {
            for (auto& entry : fs::directory_iterator(currentDirectory)) {
                std::string fname = entry.path().filename().string();
                if (entry.is_directory()) {
                    if (ImGui::Button(("[DIR]\n" + fname).c_str(), ImVec2(thumbSize, thumbSize))) {
                        currentDirectory /= entry.path().filename();
                    }
                } else {
                    const std::string extension = [&entry]() {
                        std::string value = entry.path().extension().string();
                        std::transform(value.begin(), value.end(), value.begin(),
                            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                        return value;
                    }();
                    if (ImGui::Button(fname.c_str(), ImVec2(thumbSize, thumbSize))) {
                        selectedAssetPath = entry.path().string();
                        if (extension == ".obj" && ImGui::IsMouseDoubleClicked(0)) {
                            requestModelLoad = true;
                            requestedModelPath = selectedAssetPath;
                        }
                        if (fname.find(".mat") != std::string::npos && selectedSubMeshIndex < (int)model.subMeshes.size()) {
                            model.subMeshes[selectedSubMeshIndex].material.Load(selectedAssetPath);
                        }
                    }
                    if ((extension == ".obj" || IsTextureFile(entry.path())) &&
                        ImGui::BeginDragDropSource()) {
                        const std::string assetPath = entry.path().string();
                        const bool texture = IsTextureFile(entry.path());
                        ImGui::SetDragDropPayload(
                            texture ? "AG3D_TEXTURE_PATH" : "AG3D_MODEL_PATH",
                            assetPath.c_str(), assetPath.size() + 1);
                        ImGui::Text(texture ? "Apply %s as a texture" :
                                             "Place %s in the viewport",
                                    fname.c_str());
                        ImGui::EndDragDropSource();
                    }
                }
                ImGui::NextColumn();
            }
        }
        ImGui::Columns(1);
        ImGui::End();
    }

    void RenderMainViewport(D3D12_GPU_DESCRIPTOR_HANDLE viewportSRV, float w, float h,
                            bool hasTerrain, std::vector<Vec3>& foliageInstances,
                            std::vector<OpenWorldPlacedModel>& placedModels,
                            int selectedPlacedModel,
                            std::string& terrainPaintTexturePath) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);

        ImVec2 vpSize = ImGui::GetContentRegionAvail();
        ImGui::Image((ImTextureID)(uintptr_t)viewportSRV.ptr, vpSize);
        const bool viewportHovered = ImGui::IsItemHovered();
        const ImVec2 viewportMin = ImGui::GetItemRectMin();
        const ImVec2 viewportMax = ImGui::GetItemRectMax();
        if (viewportHovered && ImGui::IsMouseClicked(0)) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            requestedPlacementU = std::clamp(
                (mouse.x - viewportMin.x) /
                    std::max(1.0f, viewportMax.x - viewportMin.x),
                0.0f, 1.0f);
            requestedPlacementV = std::clamp(
                (mouse.y - viewportMin.y) /
                    std::max(1.0f, viewportMax.y - viewportMin.y),
                0.0f, 1.0f);
            if (activeTool == EditorTool::Sculpt && hasTerrain) {
                requestTerrainSculpt = true;
            } else if (activeTool == EditorTool::Foliage && hasTerrain) {
                requestFoliagePaint = true;
            } else if (activeTool == EditorTool::Paint && hasTerrain) {
                requestTerrainPaint = true;
            }
        }
        if (ImGui::BeginDragDropTarget()) {
            const ImGuiPayload* modelPayload =
                ImGui::AcceptDragDropPayload("AG3D_MODEL_PATH");
            if (modelPayload && modelPayload->Delivery && modelPayload->Data &&
                modelPayload->DataSize > 1) {
                const std::string path(
                    static_cast<const char*>(modelPayload->Data),
                    static_cast<size_t>(modelPayload->DataSize) - 1);
                const ImVec2 min = ImGui::GetItemRectMin();
                const ImVec2 max = ImGui::GetItemRectMax();
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                const float width = std::max(1.0f, max.x - min.x);
                const float height = std::max(1.0f, max.y - min.y);
                requestedPlacementPath = path;
                requestedPlacementU = std::clamp((mouse.x - min.x) / width, 0.0f, 1.0f);
                requestedPlacementV = std::clamp((mouse.y - min.y) / height, 0.0f, 1.0f);
                requestModelPlacement = true;
            } else {
                const ImGuiPayload* texturePayload =
                    ImGui::AcceptDragDropPayload("AG3D_TEXTURE_PATH");
                if (texturePayload && texturePayload->Delivery &&
                    texturePayload->Data && texturePayload->DataSize > 1) {
                    std::string path(
                        static_cast<const char*>(texturePayload->Data),
                        static_cast<size_t>(texturePayload->DataSize) - 1);
                    if (IsTextureFile(fs::path(path))) {
                        if (selectedPlacedModel >= 0 &&
                            static_cast<size_t>(selectedPlacedModel) <
                                placedModels.size()) {
                            placedModels[static_cast<size_t>(selectedPlacedModel)]
                                .texturePath = std::move(path);
                        } else if (hasTerrain) {
                            terrainPaintTexturePath = std::move(path);
                            requestTerrainTextureReset = true;
                        }
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        ImGui::End();
        ImGui::PopStyleVar();
    }
};
#pragma once

#include <string>
#include <fstream>
#include "../../Core/Math/AGMath.h"

// ---------------------------------------------------------------------
// Engine Settings: 30+ photorealistic graphics parameters.
// All values are plain old data (POD) for deterministic serialization,
// and are designed to be bound directly to ImGui sliders/inputs.
// ---------------------------------------------------------------------
struct EngineSettings {
    // === Rendering ===
    struct Rendering {
        bool vsync_enabled = true;
        int  target_fps = 60;
        bool motion_blur_enabled = true;
        float motion_blur_strength = 0.5f;
        float fov = 75.0f;
        float aspect_ratio = 16.0f / 9.0f;  // 16:9 or 9:16 switching
        bool rule_of_thirds_enabled = false;
        float dof_distance = 10.0f;
        float dof_fstop = 2.8f;
        bool aces_tonemapping = true;
        int  antialiasing_samples = 4;
    } rendering;

    // === FSR / Upscaling ===
    struct FSR {
        bool enabled = true;
        int  quality_level = 2;  // 0=Performance, 1=Balanced, 2=Quality, 3=UltraQuality
        bool sharpen_enabled = true;
        float sharpen_strength = 0.25f;
    } fsr;

    // === Shadows ===
    struct Shadows {
        bool enabled = true;
        int  cascade_count = 4;
        float cascade_split[4] = { 0.1f, 0.25f, 0.5f, 0.8f };
        bool pcso_enabled = true;      // Percentage-Closer Soft Shadows
        bool pcf_enabled = true;       // Percentage-Closer Filtering
        float max_distance = 200.0f;
    } shadows;

    // === Volumetric Fog ===
    struct VolumetricFog {
        bool enabled = true;
        float density = 0.05f;
        float light_scattering = 1.5f;
        float height_falloff = 0.02f;
        bool height_foil_enabled = false;
        float height_foil_height = 2.0f;
    } volumetric_fog;

    // === Textures ===
    struct Textures {
        bool anistropic_filtering = true;
        int  max_anisotropy = 16;
        int  texture_max_size = 4096;
        bool srgb_enabled = true;
    } textures;

    // === Post-Processing ===
    struct PostProcess {
        bool bloom_enabled = true;
        float bloom_threshold = 0.6f;
        float bloom_intensity = 1.5f;
        bool color_grading_enabled = true;
        bool film_grain_enabled = false;
        float film_grain_intensity = 0.1f;
    } post_process;

    // === AI / Navigation ===
    struct AINavigation {
        bool ai_enabled = true;
        bool pathfinding_smoothing = true;
        float agent_radius = 0.5f;
        float agent_height = 2.0f;
    } ai_navigation;

    // === Physics ===
    struct Physics {
        bool enabled = true;
        int  max_substeps = 4;
        float fixed_time_step = 1.0f / 60.0f;
        float max_delta_time = 1.0f / 30.0f;
    } physics;

    // === Grass / Foliage ===
    struct Grass {
        bool enabled = true;
        int  max_grass_patches = 10000;
        float draw_distance = 100.0f;
        float wind_speed = 1.0f;
        float wind_frequency = 0.1f;
    } grass;

    // === Debug / Profiling ===
    struct Debug {
        bool show_fps = false;
        bool show_profiler = false;
        bool draw_bounding_volumes = false;
        bool enable_assimp_optimizations = true;
    } debug;
};

// ---------------------------------------------------------------------
// Default engine settings (photorealistic, grounded, no neon/cyberpunk).
// ---------------------------------------------------------------------
inline EngineSettings DefaultEngineSettings() {
    EngineSettings s;
    // Rendering defaults already set in struct initializers above.
    // FSR: quality level set to Balanced.
    s.fsr.quality_level = 2;
    // Shadows: 4 cascades, PCSS enabled.
    s.shadows.pcso_enabled = true;
    // Volumetric fog: light scattering for natural God-ray effect.
    s.volumetric_fog.light_scattering = 1.5f;
    // Textures: Anisotropic filtering on.
    s.textures.anistropic_filtering = true;
    s.textures.max_anisotropy = 16;
    // Post-process: bloom and film grain off by default for purity.
    s.post_process.bloom_enabled = true;
    s.post_process.bloom_threshold = 0.6f;
    s.post_process.bloom_intensity = 1.5f;
    // AI: smoothing and agent sizes.
    s.ai_navigation.pathfinding_smoothing = true;
    s.ai_navigation.agent_radius = 0.5f;
    s.ai_navigation.agent_height = 2.0f;
    // Physics: 4 substeps, 60Hz fixed step.
    s.physics.max_substeps = 4;
    s.physics.fixed_time_step = 1.0f / 60.0f;
    s.physics.max_delta_time = 1.0f / 30.0f;
    // Grass: default draw distance.
    s.grass.max_grass_patches = 10000;
    s.grass.draw_distance = 100.0f;
    s.grass.wind_speed = 1.0f;
    s.grass.wind_frequency = 0.1f;
    // Debug.
    s.debug.show_fps = false;
    s.debug.show_profiler = false;
    s.debug.draw_bounding_volumes = false;
    s.debug.enable_assimp_optimizations = true;
    return s;
}

// ---------------------------------------------------------------------
// Save/Load engine settings to/from JSON text (human-readable persistence).
// ---------------------------------------------------------------------
inline bool SaveEngineSettings(const EngineSettings& settings, const std::string& filepath) {
    std::ofstream f(filepath);
    if (!f.is_open()) return false;

    // Rendering
    f << "rendering.vsync_enabled:" << (settings.rendering.vsync_enabled ? "1" : "0") << "\n";
    f << "rendering.target_fps:" << settings.rendering.target_fps << "\n";
    f << "rendering.motion_blur_enabled:" << (settings.rendering.motion_blur_enabled ? "1" : "0") << "\n";
    f << "rendering.motion_blur_strength:" << settings.rendering.motion_blur_strength << "\n";
    f << "rendering.fov:" << settings.rendering.fov << "\n";
    f << "rendering.aspect_ratio:" << settings.rendering.aspect_ratio << "\n";
    f << "rendering.rule_of_thirds_enabled:" << (settings.rendering.rule_of_thirds_enabled ? "1" : "0") << "\n";
    f << "rendering.dof_distance:" << settings.rendering.dof_distance << "\n";
    f << "rendering.dof_fstop:" << settings.rendering.dof_fstop << "\n";
    f << "rendering.aces_tonemapping:" << (settings.rendering.aces_tonemapping ? "1" : "0") << "\n";
    f << "rendering.antialiasing_samples:" << settings.rendering.antialiasing_samples << "\n";

    // FSR
    f << "fsr.enabled:" << (settings.fsr.enabled ? "1" : "0") << "\n";
    f << "fsr.quality_level:" << settings.fsr.quality_level << "\n";
    f << "fsr.sharpen_enabled:" << (settings.fsr.sharpen_enabled ? "1" : "0") << "\n";
    f << "fsr.sharpen_strength:" << settings.fsr.sharpen_strength << "\n";

    // Shadows
    f << "shadows.enabled:" << (settings.shadows.enabled ? "1" : "0") << "\n";
    f << "shadows.cascade_count:" << settings.shadows.cascade_count << "\n";
    f << "shadows.cascade_split:[" << settings.shadows.cascade_split[0] << "," << settings.shadows.cascade_split[1] << "," << settings.shadows.cascade_split[2] << "," << settings.shadows.cascade_split[3] << "]\n";
    f << "shadows.pcso_enabled:" << (settings.shadows.pcso_enabled ? "1" : "0") << "\n";
    f << "shadows.pcf_enabled:" << (settings.shadows.pcf_enabled ? "1" : "0") << "\n";
    f << "shadows.max_distance:" << settings.shadows.max_distance << "\n";

    // Volumetric Fog
    f << "volumetric_fog.enabled:" << (settings.volumetric_fog.enabled ? "1" : "0") << "\n";
    f << "volumetric_fog.density:" << settings.volumetric_fog.density << "\n";
    f << "volumetric_fog.light_scattering:" << settings.volumetric_fog.light_scattering << "\n";
    f << "volumetric_fog.height_falloff:" << settings.volumetric_fog.height_falloff << "\n";
    f << "volumetric_fog.height_foil_enabled:" << (settings.volumetric_fog.height_foil_enabled ? "1" : "0") << "\n";
    f << "volumetric_fog.height_foil_height:" << settings.volumetric_fog.height_foil_height << "\n";

    // Textures
    f << "textures.anistropic_filtering:" << (settings.textures.anistropic_filtering ? "1" : "0") << "\n";
    f << "textures.max_anisotropy:" << settings.textures.max_anisotropy << "\n";
    f << "textures.texture_max_size:" << settings.textures.texture_max_size << "\n";
    f << "textures.srgb_enabled:" << (settings.textures.srgb_enabled ? "1" : "0") << "\n";

    // Post-Processing
    f << "post_process.bloom_enabled:" << (settings.post_process.bloom_enabled ? "1" : "0") << "\n";
    f << "post_process.bloom_threshold:" << settings.post_process.bloom_threshold << "\n";
    f << "post_process.bloom_intensity:" << settings.post_process.bloom_intensity << "\n";
    f << "post_process.color_grading_enabled:" << (settings.post_process.color_grading_enabled ? "1" : "0") << "\n";
    f << "post_process.film_grain_enabled:" << (settings.post_process.film_grain_enabled ? "1" : "0") << "\n";
    f << "post_process.film_grain_intensity:" << settings.post_process.film_grain_intensity << "\n";

    // AI Navigation
    f << "ai_navigation.ai_enabled:" << (settings.ai_navigation.ai_enabled ? "1" : "0") << "\n";
    f << "ai_navigation.pathfinding_smoothing:" << (settings.ai_navigation.pathfinding_smoothing ? "1" : "0") << "\n";
    f << "ai_navigation.agent_radius:" << settings.ai_navigation.agent_radius << "\n";
    f << "ai_navigation.agent_height:" << settings.ai_navigation.agent_height << "\n";

    // Physics
    f << "physics.enabled:" << (settings.physics.enabled ? "1" : "0") << "\n";
    f << "physics.max_substeps:" << settings.physics.max_substeps << "\n";
    f << "physics.fixed_time_step:" << settings.physics.fixed_time_step << "\n";
    f << "physics.max_delta_time:" << settings.physics.max_delta_time << "\n";

    // Grass
    f << "grass.enabled:" << (settings.grass.enabled ? "1" : "0") << "\n";
    f << "grass.max_grass_patches:" << settings.grass.max_grass_patches << "\n";
    f << "grass.draw_distance:" << settings.grass.draw_distance << "\n";
    f << "grass.wind_speed:" << settings.grass.wind_speed << "\n";
    f << "grass.wind_frequency:" << settings.grass.wind_frequency << "\n";

    // Debug
    f << "debug.show_fps:" << (settings.debug.show_fps ? "1" : "0") << "\n";
    f << "debug.show_profiler:" << (settings.debug.show_profiler ? "1" : "0") << "\n";
    f << "debug.draw_bounding_volumes:" << (settings.debug.draw_bounding_volumes ? "1" : "0") << "\n";
    f << "debug.enable_assimp_optimizations:" << (settings.debug.enable_assimp_optimizations ? "1" : "0") << "\n";

    f.close();
    return true;
}

inline bool LoadEngineSettings(EngineSettings& settings, const std::string& filepath) {
    std::ifstream f(filepath);
    if (!f.is_open()) return false;

    std::string line;
    while (std::getline(f, line)) {
        // Parse "key:value" lines
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = line.substr(0, colon);
        std::string val = line.substr(colon + 1);

        if (key == "rendering.vsync_enabled") settings.rendering.vsync_enabled = (val == "1");
        else if (key == "rendering.target_fps") settings.rendering.target_fps = std::stoi(val);
        else if (key == "rendering.motion_blur_enabled") settings.rendering.motion_blur_enabled = (val == "1");
        else if (key == "rendering.motion_blur_strength") settings.rendering.motion_blur_strength = std::stof(val);
        else if (key == "rendering.fov") settings.rendering.fov = std::stof(val);
        else if (key == "rendering.aspect_ratio") settings.rendering.aspect_ratio = std::stof(val);
        else if (key == "rendering.rule_of_thirds_enabled") settings.rendering.rule_of_thirds_enabled = (val == "1");
        else if (key == "rendering.dof_distance") settings.rendering.dof_distance = std::stof(val);
        else if (key == "rendering.dof_fstop") settings.rendering.dof_fstop = std::stof(val);
        else if (key == "rendering.aces_tonemapping") settings.rendering.aces_tonemapping = (val == "1");
        else if (key == "rendering.antialiasing_samples") settings.rendering.antialiasing_samples = std::stoi(val);
        else if (key == "fsr.enabled") settings.fsr.enabled = (val == "1");
        else if (key == "fsr.quality_level") settings.fsr.quality_level = std::stoi(val);
        else if (key == "fsr.sharpen_enabled") settings.fsr.sharpen_enabled = (val == "1");
        else if (key == "fsr.sharpen_strength") settings.fsr.sharpen_strength = std::stof(val);
        else if (key == "shadows.enabled") settings.shadows.enabled = (val == "1");
        else if (key == "shadows.cascade_count") settings.shadows.cascade_count = std::stoi(val);
        else if (key == "shadows.cascade_split") {
            // Parse cascade split array [a,b,c,d]
            if (val.front() == '[' && val.back() == ']') {
                val = val.substr(1, val.size() - 2);
                size_t pos = 0;
                int i = 0;
                while (i < 4 && (pos = val.find(',')) != std::string::npos) {
                    settings.shadows.cascade_split[i++] = std::stof(val.substr(0, pos));
                    val.erase(0, pos + 1);
                }
                if (i < 4) settings.shadows.cascade_split[i] = std::stof(val);
            }
        }
        else if (key == "shadows.pcso_enabled") settings.shadows.pcso_enabled = (val == "1");
        else if (key == "shadows.pcf_enabled") settings.shadows.pcf_enabled = (val == "1");
        else if (key == "shadows.max_distance") settings.shadows.max_distance = std::stof(val);
        else if (key == "volumetric_fog.enabled") settings.volumetric_fog.enabled = (val == "1");
        else if (key == "volumetric_fog.density") settings.volumetric_fog.density = std::stof(val);
        else if (key == "volumetric_fog.light_scattering") settings.volumetric_fog.light_scattering = std::stof(val);
        else if (key == "volumetric_fog.height_falloff") settings.volumetric_fog.height_falloff = std::stof(val);
        else if (key == "volumetric_fog.height_foil_enabled") settings.volumetric_fog.height_foil_enabled = (val == "1");
        else if (key == "volumetric_fog.height_foil_height") settings.volumetric_fog.height_foil_height = std::stof(val);
        else if (key == "textures.anistropic_filtering") settings.textures.anistropic_filtering = (val == "1");
        else if (key == "textures.max_anisotropy") settings.textures.max_anisotropy = std::stoi(val);
        else if (key == "textures.texture_max_size") settings.textures.texture_max_size = std::stoi(val);
        else if (key == "textures.srgb_enabled") settings.textures.srgb_enabled = (val == "1");
        else if (key == "post_process.bloom_enabled") settings.post_process.bloom_enabled = (val == "1");
        else if (key == "post_process.bloom_threshold") settings.post_process.bloom_threshold = std::stof(val);
        else if (key == "post_process.bloom_intensity") settings.post_process.bloom_intensity = std::stof(val);
        else if (key == "post_process.color_grading_enabled") settings.post_process.color_grading_enabled = (val == "1");
        else if (key == "post_process.film_grain_enabled") settings.post_process.film_grain_enabled = (val == "1");
        else if (key == "post_process.film_grain_intensity") settings.post_process.film_grain_intensity = std::stof(val);
        else if (key == "ai_navigation.ai_enabled") settings.ai_navigation.ai_enabled = (val == "1");
        else if (key == "ai_navigation.pathfinding_smoothing") settings.ai_navigation.pathfinding_smoothing = (val == "1");
        else if (key == "ai_navigation.agent_radius") settings.ai_navigation.agent_radius = std::stof(val);
        else if (key == "ai_navigation.agent_height") settings.ai_navigation.agent_height = std::stof(val);
        else if (key == "physics.enabled") settings.physics.enabled = (val == "1");
        else if (key == "physics.max_substeps") settings.physics.max_substeps = std::stoi(val);
        else if (key == "physics.fixed_time_step") settings.physics.fixed_time_step = std::stof(val);
        else if (key == "physics.max_delta_time") settings.physics.max_delta_time = std::stof(val);
        else if (key == "grass.enabled") settings.grass.enabled = (val == "1");
        else if (key == "grass.max_grass_patches") settings.grass.max_grass_patches = std::stoi(val);
        else if (key == "grass.draw_distance") settings.grass.draw_distance = std::stof(val);
        else if (key == "grass.wind_speed") settings.grass.wind_speed = std::stof(val);
        else if (key == "grass.wind_frequency") settings.grass.wind_frequency = std::stof(val);
        else if (key == "debug.show_fps") settings.debug.show_fps = (val == "1");
        else if (key == "debug.show_profiler") settings.debug.show_profiler = (val == "1");
        else if (key == "debug.draw_bounding_volumes") settings.debug.draw_bounding_volumes = (val == "1");
        else if (key == "debug.enable_assimp_optimizations") settings.debug.enable_assimp_optimizations = (val == "1");
    }

    f.close();
    return true;
}
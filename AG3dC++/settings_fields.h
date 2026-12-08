#pragma once
#include <string>
#include <vector>
#include <map>

#define FIELDS(X) \
 /* Hardware & Memory Budgets (Radeon 860M 8GB) */ \
 X(target_resolution_w, 1635.0f) \
 X(target_resolution_h, 920.0f) \
 X(vram_budget_mb, 6144.0f) \
 X(texture_streaming_pool_mb, 2048.0f) \
 X(target_framerate, 60.0f) \
 X(vsync_enabled, 1.0f) \
 /* Ray Tracing & Shadows */ \
 X(rt_shadows_enabled, 1.0f) \
 X(rt_shadow_radius_meters, 30.0f) \
 X(rt_shadow_spp, 1.0f) \
 X(rt_shadow_softness, 0.15f) \
 X(csm_fallback_distance, 350.0f) \
 X(csm_cascade_count, 3.0f) \
 X(rt_ambient_occlusion, 1.0f) \
 X(rt_ao_half_res, 1.0f) \
 /* Shading & SSR */ \
 X(anisotropy_level, 8.0f) \
 X(normal_mapping_enabled, 1.0f) \
 X(ssr_enabled, 1.0f) \
 X(ssr_max_steps, 32.0f) \
 X(ssr_thickness, 0.45f) \
 X(roughness_multiplier, 1.0f) \
 X(specular_intensity, 1.0f) \
 /* World & Foliage */ \
 X(chunk_streaming_speed, 3.0f) \
 X(chunk_view_distance, 400.0f) \
 X(foliage_density, 0.85f) \
 X(foliage_render_distance, 180.0f) \
 X(autolod_enabled, 1.0f) \
 X(autolod_aggressiveness, 1.2f) \
 /* Vehicle Dynamics (Forza Raycast) */ \
 X(veh_mass_kg, 1480.0f) \
 X(veh_drivetrain_type, 2.0f) /* 0 = FWD, 1 = RWD, 2 = AWD */ \
 X(veh_horsepower, 650.0f) \
 X(veh_max_steer_angle, 0.65f) \
 X(veh_spring_stiffness, 38000.0f) \
 X(veh_damper_stiffness, 4800.0f) \
 X(veh_suspension_rest_len, 0.55f) \
 X(veh_tire_friction_lat, 1.35f) \
 X(veh_tire_friction_long, 1.25f) \
 X(veh_brake_torque, 4200.0f) \
 X(veh_anti_roll_bar, 2500.0f) \
 X(veh_engine_sound_volume, 0.85f) \
 /* Water Physics */ \
 X(water_drag_coefficient, 0.002f) \
 X(water_gerstner_waves, 4.0f) \
 X(water_wave_speed, 1.2f) \
 X(water_mode_b_enabled, 1.0f)

struct EngineConfig {
#define DECLARE_FIELD(name, default_val) float name = default_val;
    FIELDS(DECLARE_FIELD)
#undef DECLARE_FIELD
};

extern EngineConfig g_Config;
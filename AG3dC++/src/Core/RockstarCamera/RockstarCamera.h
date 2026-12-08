#pragma once

#include "../../Core/Math/AGMath.h"
#include <string>

// ---------------------------------------------------------------------
// Rockstar Camera component.
// A third-person orbit camera with velocity lag, collision pull-in,
// and dynamic FOV tracking. Intended for realistic character following.
// ---------------------------------------------------------------------
struct RockstarCameraSettings {
    // Orbit parameters
    float distance = 10.0f;         // Desired distance from target
    float min_distance = 3.0f;      // Minimum allowed distance
    float max_distance = 20.0f;     // Maximum allowed distance
    float orbit_speed = 2.0f;       // Degrees per second for manual orbit
    // Velocity lag (smoothing)
    float lag_position = 8.0f;      // Higher = less lag, more responsive (meters/sec)
    float lag_rotation = 6.0f;      // Higher = less lag, more responsive (degrees/sec)
    // Collision pull-in
    float collision_pull_in = 0.5f; // How much to pull in when colliding (0=none, 1=full)
    // Dynamic FOV
    bool dynamic_fov = true;
    float fov_min = 20.0f;
    float fov_max = 80.0f;
    float fov_target = 75.0f;       // Base FOV when no motion
    float fov_move_multiplier = 1.5f; // FOV increase when character is moving
};

#define M_PI 3.14159265358979323846f

class RockstarCamera final {
public:
    RockstarCamera() = default;

    // Initialize the camera with a target entity to follow.
    // The target must have a Transform (position/rotation).
    void Initialize(const std::string& target_entity_id);

    // Update camera input and state (called once per frame).
    // Input: forward/backward, left/right look offsets.
    void Update(float forward, float right, float delta_time);

    // Get the current camera world position.
    [[nodiscard]] Vector3 GetPosition() const { return m_position; }

    // Get the current camera target point (usually the target entity position).
    [[nodiscard]] Vector3 GetTarget() const { return m_target; }

    // Get the current camera rotation (yaw, pitch).
    [[nodiscard]] Vector2 GetRotation() const { return m_rotation; }

    // Get the effective FOV based on dynamic state.
    [[nodiscard]] float GetFOV() const { return m_fov; }

    // Set the target entity ID (can be called at runtime for cutscenes etc.).
    void SetTarget(const std::string& target_entity_id);

    // Settings accessor.
    [[nodiscard]] const RockstarCameraSettings& Settings() const { return m_settings; }
    RockstarCameraSettings& Settings() { return m_settings; }

private:
    // Update orbit angles based on lag.
    void UpdateOrbit(float delta_time);

    // Check and handle collision with environment, adjusting distance.
    void HandleCollision(float delta_time);

    // Update dynamic FOV based on target velocity.
    void UpdateDynamicFOV(float delta_time, float target_speed);

    // Rotate around the target vector.
    Vector3 CalculateOrbitPosition() const;

    RockstarCameraSettings m_settings;

    // Internal state.
    Vector3 m_position;          // Camera world position
    Vector3 m_target;            // Target world position (the entity being followed)
    Vector2 m_rotation;          // Orbit: pitch (x), yaw (y) in degrees
    std::string m_target_entity_id; // Entity being followed

    // Temporary: last valid position before collision.
    Vector3 m_last_valid_position;
    // Frame counter for debugging/state.
    int m_frame_count = 0;
    float m_fov = 75.0f;         // Current effective FOV
};
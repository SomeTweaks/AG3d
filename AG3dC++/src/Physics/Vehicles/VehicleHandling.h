#pragma once

#include "../../Core/Math/EngineTypes.h"
#include <vector>

namespace ag3d {
namespace physics {

struct VehicleHandling {
    // Tunable parameters for vehicle handling
    float maxSpeed = 300.0f;          // km/h
    float acceleration = 5.0f;        // km/h per second
    float turnRadius = 20.0f;        // meters
    float driftFactor = 0.75f;       // drift multiplier
    float m_currentSpeed = 0.0f; // km/h
    float m_turnAngle = 0.0f; // heading in radians
    struct Wheel {
        Vector3 position;
        Vector3 rotation;
        float currentSpeed = 0.0f; // km/h
        float turnAngle = 0.0f; // heading in radians
    };
    std::vector<Wheel> wheels;

    // Methods
    // Methods
    void ApplyHandling();
};

}} // namespace ag3d::physics

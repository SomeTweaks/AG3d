#include "VehicleHandling.h"
#include "../../Core/Math/EngineTypes.h"
#include <cmath>
#include <iostream>

namespace ag3d {
namespace physics {

void VehicleHandling::ApplyHandling() {
    // Apply handling: update speed and turn.
    static const float dt = 0.016f; // 60 FPS
    // Assume m_currentSpeed member exists.
    m_currentSpeed += acceleration * dt;
    if (m_currentSpeed > maxSpeed) m_currentSpeed = maxSpeed;
    // Turn calculation
    float turnStep = turnRadius * dt;
    m_turnAngle += turnStep;
    // Update wheel positions
    for (auto &wheel : wheels) {
        wheel.position.x += std::sin(m_turnAngle) * turnStep;
        wheel.position.y += std::cos(m_turnAngle) * turnStep;
    }
    std::cout << "Vehicle speed=" << m_currentSpeed << ", turn=" << m_turnAngle << "\n";
}

}} // namespace ag3d::physics

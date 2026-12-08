#pragma once

#include "../../Core/Math/EngineTypes.h"
#include <vector>

namespace ag3d {
namespace physics {

struct Wheel {
    float radius;
    float width;
    float load;
};

struct Suspension {
    std::vector<Wheel> wheels;
    float springRate = 0.5f;
    float damperRate = 0.3f;
    void ApplySuspension();
};

}} // namespace ag3d::physics

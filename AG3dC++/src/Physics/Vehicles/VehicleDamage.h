#pragma once

#include "../../Core/Math/EngineTypes.h"
#include <vector>

namespace ag3d {
namespace physics {

struct VehicleDamage {
    std::vector<float> hullDamage;
    std::vector<float> wheelDamage;
    void ApplyDamage();
};

}} // namespace ag3d::physics

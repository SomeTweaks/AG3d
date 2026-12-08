#include "VehicleDamage.h"
#include <iostream>

namespace ag3d {
namespace physics {

void VehicleDamage::ApplyDamage() {
    // Simple placeholder: sum damage values.
    for (auto dmg : hullDamage) {
        std::cout << "Hull damage=" << dmg << "\n";
    }
}

}} // namespace ag3d::physics

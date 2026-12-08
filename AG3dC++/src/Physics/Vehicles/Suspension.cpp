#include "Suspension.h"
#include <iostream>

namespace ag3d {
namespace physics {

void Suspension::ApplySuspension() {
    // Placeholder: iterate wheels and apply spring/damper.
    for (auto &w : wheels) {
        std::cout << "Wheel radius=" << w.radius << ", width=" << w.width << "\n";
    }
}

}} // namespace ag3d::physics

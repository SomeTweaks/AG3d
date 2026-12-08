#include "WaterSimulation.h"

#include <stdexcept>

namespace {

void Require(bool condition)
{
    if (!condition) {
        throw std::runtime_error("Water simulation test failed");
    }
}

}

int main()
{
    WaterSimulation simulation;
    simulation.AddSource(Vec3(0.0f, 10.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f));
    const auto flatGround = [](float, float) { return 0.0f; };
    simulation.Update(0.05f, flatGround);
    Require(simulation.GetParticles().empty());

    simulation.SetSimulating(true);
    simulation.Update(0.05f, flatGround);
    Require(!simulation.GetParticles().empty());
    const float initialY = simulation.GetParticles().front().position.y;
    simulation.Update(0.05f, flatGround);
    Require(simulation.GetParticles().front().position.y < initialY);

    simulation.RestoreSources({});
    Require(simulation.GetSources().empty());
    Require(simulation.GetParticles().empty());
    Require(!simulation.IsSimulating());

    bool rejectedInvalidSource = false;
    try {
        simulation.AddSource(Vec3{}, Vec3(0.0f, 1.0f, 1.0f));
    } catch (const std::invalid_argument&) {
        rejectedInvalidSource = true;
    }
    Require(rejectedInvalidSource);
}

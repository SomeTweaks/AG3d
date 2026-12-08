#include "WaterSimulation.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace {

bool IsFinite(Vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) &&
           std::isfinite(value.z);
}

bool IsValidSource(const WaterSource& source)
{
    return IsFinite(source.position) && IsFinite(source.size) &&
           source.size.x > 0.0f && source.size.y > 0.0f &&
           source.size.z > 0.0f;
}

}

void WaterSimulation::AddSource(Vec3 position, Vec3 size)
{
    WaterSource source;
    source.position = position;
    source.size = size;
    if (!IsValidSource(source)) {
        throw std::invalid_argument("Water source position and size must be finite and positive");
    }
    m_sources.push_back(source);
}

void WaterSimulation::RestoreSources(std::vector<WaterSource> sources)
{
    if (sources.size() > 4096) {
        throw std::invalid_argument("World contains too many water sources");
    }
    for (const WaterSource& source : sources) {
        if (!IsValidSource(source)) {
            throw std::invalid_argument("World contains an invalid water source");
        }
    }
    m_sources = std::move(sources);
    m_particles.clear();
    m_simulating = false;
}

float WaterSimulation::RandomUnit()
{
    m_randomState = m_randomState * 1664525u + 1013904223u;
    return static_cast<float>(m_randomState >> 8) / 16777215.0f;
}

void WaterSimulation::Update(
    float deltaSeconds,
    const std::function<float(float, float)>& groundHeight)
{
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f || !groundHeight) {
        throw std::invalid_argument("Water simulation timestep and ground sampler are required");
    }
    if (!m_simulating || deltaSeconds == 0.0f) {
        return;
    }
    const float dt = std::min(deltaSeconds, 0.05f);
    constexpr float emissionRate = 80.0f;
    for (WaterSource& source : m_sources) {
        source.emissionAccumulator += dt * emissionRate;
        while (source.emissionAccumulator >= 1.0f &&
               m_particles.size() < MaxParticles) {
            source.emissionAccumulator -= 1.0f;
            const float halfX = source.size.x * 0.4f;
            const float halfZ = source.size.z * 0.4f;
            WaterParticle particle;
            particle.position = Vec3(
                source.position.x + (RandomUnit() * 2.0f - 1.0f) * halfX,
                source.position.y + source.size.y * 0.5f,
                source.position.z + (RandomUnit() * 2.0f - 1.0f) * halfZ);
            particle.velocity = Vec3(
                (RandomUnit() - 0.5f) * 0.35f, -0.5f,
                (RandomUnit() - 0.5f) * 0.35f);
            m_particles.push_back(particle);
        }
    }

    for (WaterParticle& particle : m_particles) {
        particle.age += dt;
        particle.velocity.y -= 9.81f * dt;
        particle.position = particle.position + particle.velocity * dt;
        const float floorHeight =
            groundHeight(particle.position.x, particle.position.z);
        if (!std::isfinite(floorHeight)) {
            throw std::runtime_error("Water ground sampler returned a non-finite height");
        }
        if (particle.position.y < floorHeight + 0.12f) {
            particle.position.y = floorHeight + 0.12f;
            particle.velocity.y = 0.0f;
            particle.velocity.x *= std::max(0.0f, 1.0f - 4.0f * dt);
            particle.velocity.z *= std::max(0.0f, 1.0f - 4.0f * dt);
        }
    }

    m_particles.erase(std::remove_if(m_particles.begin(), m_particles.end(),
        [](const WaterParticle& particle) { return particle.age > 30.0f; }),
        m_particles.end());
}

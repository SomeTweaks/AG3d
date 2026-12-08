#pragma once

#include "ModelHierarchy.h"

#include <cstddef>
#include <functional>
#include <vector>

struct WaterSource {
    Vec3 position;
    Vec3 size{2.0f, 2.0f, 2.0f};
    float emissionAccumulator = 0.0f;
};

struct WaterParticle {
    Vec3 position;
    Vec3 velocity;
    float age = 0.0f;
};

class WaterSimulation {
public:
    static constexpr size_t MaxParticles = 512;

    void AddSource(Vec3 position, Vec3 size);
    void SetSimulating(bool simulating) { m_simulating = simulating; }
    bool IsSimulating() const { return m_simulating; }
    void Update(float deltaSeconds,
                const std::function<float(float, float)>& groundHeight);

    const std::vector<WaterSource>& GetSources() const { return m_sources; }
    const std::vector<WaterParticle>& GetParticles() const { return m_particles; }
    std::vector<WaterSource>& GetSources() { return m_sources; }
    void ClearParticles() { m_particles.clear(); }
    void RestoreSources(std::vector<WaterSource> sources);

private:
    std::vector<WaterSource> m_sources;
    std::vector<WaterParticle> m_particles;
    bool m_simulating = false;
    unsigned int m_randomState = 0xA63D1207u;

    float RandomUnit();
};

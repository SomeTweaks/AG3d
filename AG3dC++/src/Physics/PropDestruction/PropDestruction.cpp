#include "PropDestruction.h"

// External config objects defined once in this translation unit.
const PropDestructionConfig g_DefaultFenceConfig = { 15.0f, 100.0f, 300.0f, 0.1f, true };
const PropDestructionConfig g_DefaultGlassConfig = { 5.0f, 20.0f, 50.0f, 0.0f, false };
const PropDestructionConfig g_DefaultPostConfig = { 80.0f, 500.0f, 2000.0f, 0.2f, true };

PropDestruction::PropDestruction(const PropDestructionConfig& config)
    : m_config(config), m_crackProgress(0.0f)
{
}

PropDestructionResult PropDestruction::CheckBreak(float impactForce,
                                                  const Vector3& impactPoint,
                                                  const Vector3& impactDirection) const
{
    PropDestructionResult result;
    result.broke = false;
    result.impactForce = impactForce;
    result.config = m_config;
    result.impactPoint = impactPoint;
    result.impactDirection = impactDirection;

    // Stage 2: Does the impact exceed the break force threshold?
    if (impactForce >= m_config.breakForceThreshold) {
        result.broke = true;
        return result;
    }

    // Stage 1: Light impacts bend/crack (visual only, no simulation).
    if (impactForce > 0.0f) {
        float frac = impactForce / m_config.breakForceThreshold;
        if (frac > 0.0f && frac < 1.0f) {
            m_crackProgress = ag3d::Saturate(m_crackProgress + frac * 0.1f);
        }
        result.broke = false;
    }

    return result;
}

bool PropDestruction::ApplyBendImpulse(float force, const Vector3& /*point*/,
                                       const Vector3& /*direction*/)
{
    if (force > 0.0f) {
        float frac = force / m_config.breakForceThreshold;
        if (frac > 0.0f && frac < 1.0f) {
            m_crackProgress = ag3d::Saturate(m_crackProgress + frac * 0.1f);
            return true;
        }
    }
    return false;
}

void PropDestruction::SetConfig(const PropDestructionConfig& config)
{
    m_config = config;
    m_crackProgress = 0.0f;
}
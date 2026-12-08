#pragma once

#include "../../Core/Math/AGMath.h"

#include <string>
#include <vector>
#include <array>

// ---------------------------------------------------------------------
// PropDestructionConfig — Inspector-exposed tuning for a prop.
// ---------------------------------------------------------------------
// Mass in kg, structural strength in Newtons, break force threshold in Newtons.
// RecoveryRate: 0 = permanent damage, 1 = fully recover.
// FragmentOnBreak: whether the prop fragments into simulated RigidBodies on break.
struct PropDestructionConfig {
    float mass;                        // kg (typical: 1..5000)
    float structuralStrength;          // Newtons (typical: 10..500)
    float breakForceThreshold;         // Newtons (typical: 100..5000)
    float recoveryRate;                // 0..1 (0=permanent damage, 1=fully recover)
    bool  fragmentOnBreak;             // toggle
};

// ---------------------------------------------------------------------
// PropDestructionResult — outcome of a damage check.
// ---------------------------------------------------------------------
struct PropDestructionResult {
    bool broke;                 // True if the prop broke this frame.
    float impactForce;          // The impact force that was applied (Newtons).
    PropDestructionConfig config; // The config that was used.
    Vector3 impactPoint;        // World position of the impact (for debris spawn).
    Vector3 impactDirection;    // World direction of the impulse.
};

// ---------------------------------------------------------------------
// Two-Stage Prop Destruction:
// Stage 1: Light impacts bend/crack the object (visual only, no simulation).
// Stage 2: Impacts exceeding BreakForceThreshold detach the prop into
//          simulated RigidBodies with debris.
// ---------------------------------------------------------------------
class PropDestruction final {
public:
    explicit PropDestruction(const PropDestructionConfig& config);

    // Check if an impact breaks the prop.
    // impactForce: magnitude of the impacting force (Newtons).
    // impactPoint: world position of impact (for debris spawning).
    // impactDirection: world direction of the impulse.
    // Returns result describing whether the prop broke and with what force.
    PropDestructionResult CheckBreak(float impactForce, const Vector3& impactPoint,
                                      const Vector3& impactDirection) const;

    // Apply a "near-miss" bending impulse.
    // Returns true if the prop sustained visible damage (crack spread).
    bool ApplyBendImpulse(float force, const Vector3& point, const Vector3& direction);

    // Get the current config.
    [[nodiscard]] const PropDestructionConfig& Config() const { return m_config; }

    // Update config (e.g., from Inspector changes).
    void SetConfig(const PropDestructionConfig& config);

private:
    PropDestructionConfig m_config;
    // Internal state: cumulative "crack" progress [0,1] per breakable segment.
    // Mutable allows modification within const methods (e.g., crack tracking).
    mutable float m_crackProgress;
};

// ---------------------------------------------------------------------
// Pre-defined prop configs for common objects.
// These are defined in the .cpp file to avoid ODR issues when included
// in multiple translation units; the inline declarations here provide the
// signatures for convenience when forward-declaring.
// ---------------------------------------------------------------------
// Default fence config: light, breaks relatively easily.
extern const PropDestructionConfig g_DefaultFenceConfig;
// Default glass config: fragile, no fragmentation.
extern const PropDestructionConfig g_DefaultGlassConfig;
// Default post (wall/barrier) config: heavy, requires significant force.
extern const PropDestructionConfig g_DefaultPostConfig;

// Convenience inline references (defined after the config objects).
inline const PropDestructionConfig& DefaultFenceConfig() { return g_DefaultFenceConfig; }
inline const PropDestructionConfig& DefaultGlassConfig() { return g_DefaultGlassConfig; }
inline const PropDestructionConfig& DefaultPostConfig() { return g_DefaultPostConfig; }
// ---------------------------------------------------------------------------
// BuoyancyV22.h
//
// AG3D v22 — deterministic, sample-based hull flotation.
//
//   * Per-sample hull flotation: each hull sample is a vertical water column
//     (area x column height); displaced volume = area * submerged depth.
//   * Drag in water (linear + quadratic), relative to the surface water motion.
//   * Angular damping while submerged.
//   * Wave following from Gerstner wave parameters (surface-normal buoyancy
//     plus explicit pitch/roll alignment torque toward the local surface normal).
//   * Stability metrics: kinetic/potential/total energy, submerged fraction,
//     displaced volume, settled depth, peak pitch/roll, finiteness.
//
// Pure C++20. No renderer, no platform, no heap allocations in Step().
// Depends only on src/Core/Math/AGMath.h.
//
// Conventions: Y-up, left-handed, metres/seconds/radians. The water surface is
// the XZ plane at some base height; +Y is up. All simulation is deterministic
// for a fixed time step and a fixed wave spectrum.
// ---------------------------------------------------------------------------

#pragma once

#include "Core/Math/AGMath.h"

#include <cstdint>
#include <vector>

namespace ag3d::water::v22 {

// ---------------------------------------------------------------------------
// Gerstner wave spectrum
//
// Convention mirrors src/Shaders/v22/WaterV2.hlsl:
//   phase  = k * dot(dir, xz) - speed * t + offset,  k = 2*pi / wavelength
//   disp   = (dir.x * a * cos(phase), a * sin(phase), dir.y * a * cos(phase))
//            with a = amplitude * steepness
//   normal = normalize((0,1,0) + sum(-dir * k * a * sin(phase)))
//   vel    = d(disp)/dt = (dir.x * a * speed * sin, -a * speed * cos, dir.y * a * speed * sin)
//
// Waves with speed <= 0 use deep-water dispersion: speed = sqrt(g / k) * 0.9f.
// ---------------------------------------------------------------------------
struct GerstnerWave {
    Vector3 direction{};    // horizontal direction (x, z); y is ignored, auto-normalized
    float wavelength = 12.0f;   // metres, must be > 0
    float amplitude = 0.5f;     // metres vertical amplitude, must be > 0
    float steepness = 0.3f;     // horizontal displacement factor, typically 0..1
    float speed = 0.0f;         // m/s along direction; 0 => deep-water dispersion
    float phaseOffset = 0.0f;   // radians
};

struct WaveSpectrum {
    std::vector<GerstnerWave> waves;
    float gravity = 9.81f;      // m/s^2
    float baseHeight = 0.0f;    // mean water level, world y
    float time = 0.0f;          // seconds
};

// ---------------------------------------------------------------------------
// Water surface query
// ---------------------------------------------------------------------------
struct SurfaceSample {
    Vector3 position{};   // world point on the displaced surface
    Vector3 normal{};     // unit analytic normal (Y-up when flat)
    Vector3 velocity{};   // surface particle velocity at the point
};

class WaveSurface {
public:
    WaveSurface() = default;
    explicit WaveSurface(const WaveSpectrum& spectrum);

    void SetSpectrum(const WaveSpectrum& spectrum);
    [[nodiscard]] const WaveSpectrum& GetSpectrum() const noexcept { return m_spectrum; }

    void SetTime(float t) noexcept { m_spectrum.time = t; }
    [[nodiscard]] float GetTime() const noexcept { return m_spectrum.time; }

    // Evaluate height, analytic normal and surface velocity at world (x, z).
    [[nodiscard]] SurfaceSample Evaluate(float x, float z) const noexcept {
        SurfaceSample result;
        result.position = {x, m_spectrum.baseHeight, z};
        result.normal = {0.0f, 1.0f, 0.0f};
        result.velocity = {0.0f, 0.0f, 0.0f};

        const float g = m_spectrum.gravity;
        const float t = m_spectrum.time;

        for (const GerstnerWave& wave : m_spectrum.waves) {
            if (wave.wavelength <= 1.0e-6f || wave.amplitude <= 0.0f) {
                continue;
            }

            // Horizontal propagation direction (normalised in the XZ plane).
            Vector3 dir = {wave.direction.x, 0.0f, wave.direction.z};
            const float dirLengthSquared = Dot(dir, dir);
            if (dirLengthSquared <= 1.0e-12f) {
                dir = {1.0f, 0.0f, 0.0f};
            } else {
                dir = dir * (1.0f / std::sqrt(dirLengthSquared));
            }

            const float k = kTwoPi / wave.wavelength;
            float speed = wave.speed;
            if (speed <= 0.0f) {
                // Deep-water dispersion, matching the editor water shader.
                speed = std::sqrt(g / k) * 0.9f;
            }

            const float phase = k * Dot(dir, Vector3{x, 0.0f, z}) - speed * t + wave.phaseOffset;
            const float s = std::sin(phase);
            const float c = std::cos(phase);
            const float a = wave.amplitude * wave.steepness;

            // Gerstner displacement.
            result.position.x += dir.x * a * c;
            result.position.y += a * s;
            result.position.z += dir.z * a * c;

            // Analytic normal contribution (accumulated, normalised at the end).
            result.normal.x -= dir.x * k * a * s;
            result.normal.z -= dir.z * k * a * s;

            // Surface particle velocity = d(displacement)/dt.
            result.velocity.x += dir.x * a * speed * s;
            result.velocity.y += -a * speed * c;
            result.velocity.z += dir.z * a * speed * s;
        }

        result.normal = Normalize(result.normal, {0.0f, 1.0f, 0.0f});
        return result;
    }
    [[nodiscard]] float Height(float x, float z) const noexcept { return Evaluate(x, z).position.y; }

private:
    WaveSpectrum m_spectrum;
};

// ---------------------------------------------------------------------------
// Hull definition: sample points in body-local space
// ---------------------------------------------------------------------------
struct BuoyancySample {
    Vector3 localPoint{};     // sample point in body-local space
    float area = 0.0f;        // waterplane area represented by this sample (m^2, >= 0)
    float columnHeight = 2.0f;// vertical extent of the sample column (m, > 0)
};

struct Hull {
    std::vector<BuoyancySample> samples;
    Vector3 halfExtents{};    // used for the inertia approximation and metrics
};

// ---------------------------------------------------------------------------
// Rigid body state
// ---------------------------------------------------------------------------
struct BodyState {
    Vector3 position{};         // centre of mass, world space
    Vector3 velocity{};         // linear velocity, world space
    Quat orientation{};         // local-to-world rotation
    Vector3 angularVelocity{};  // rad/s, world space
    float mass = 1000.0f;       // kg, must be > 0
};

// ---------------------------------------------------------------------------
// Tuning — all public fields (suitable for ImGui binding)
// ---------------------------------------------------------------------------
struct BuoyancyTuning {
    // ---- Fluid ------------------------------------------------------------
    float waterDensity = 1000.0f;   // kg/m^3
    float gravity = 9.81f;          // m/s^2

    // ---- Buoyancy ---------------------------------------------------------
    // displaced volume per sample = area * clamp(depth, 0, columnHeight)
    // multiplied by this scale.
    float submergedVolumeScale = 1.0f;

    // Direction of the buoyancy force:
    //   true  -> along the local surface normal (hull aligns to the waves)
    //   false -> straight up (no wave alignment from buoyancy alone)
    bool buoyancyFollowsNormal = true;

    // ---- Drag in water (per submerged sample, relative to surface motion) -
    // F_drag = -(linearDrag * v + quadraticDrag * |v| * v) * submersion
    float linearDrag = 20.0f;       // N / (m/s)
    float quadraticDrag = 100.0f;   // N / (m/s)^2

    // ---- Angular damping (while any part is submerged) --------------------
    // torque = -(angularDamping * w + rotationalDrag * |w| * w) * submersion
    float angularDamping = 10.0f;   // N*m*s/rad
    float rotationalDrag = 6.0f;    // N*m*s^2/rad^2

    // ---- Explicit wave following ------------------------------------------
    // Alignment torque rotating the hull toward the local surface normal
    // (pitch/roll tracking), scaled by submersion.
    bool enableWaveFollowing = true;
    float waveFollowGain = 12.0f;   // N*m / rad
    float waveFollowDamping = 4.0f; // N*m*s/rad

    // ---- Global damping while in water (applied at COM) -------------------
    float waterLinearDamping = 0.0f;    // 1/s
    float waterAngularDamping = 0.0f;   // 1/s

    // ---- Integration ------------------------------------------------------
    // Step(dt) splits dt into sub-steps: count is bounded by maxSubsteps.
    int maxSubsteps = 4;
    float maxSubstepDt = 1.0f / 60.0f;

    // ---- Inertia approximation --------------------------------------------
    // Diagonal inertia estimated from hull half extents (mass/12 * (a^2+b^2)).
    // When inertiaOverride > 0 it is used as a scalar for all axes instead.
    float inertiaOverride = 0.0f;   // kg*m^2, 0 => estimate from hull
};

// ---------------------------------------------------------------------------
// Forces evaluated for a given state (buoyancy + drag (+ damping), gravity is
// added by the integrator).
// ---------------------------------------------------------------------------
struct BuoyancyForces {
    Vector3 force{};              // total force from water, world space
    Vector3 torque{};             // total torque about COM, world space
    float submergedFraction = 0.0f; // fraction of samples touching water [0,1]
    float displacedVolume = 0.0f;   // m^3
    Vector3 applicationPoint{};   // submission-weighted point of application
};

// ---------------------------------------------------------------------------
// Stability metrics (updated every Step())
// ---------------------------------------------------------------------------
struct StabilityMetrics {
    float kineticEnergy = 0.0f;     // J
    float potentialEnergy = 0.0f;   // J, m * g * height above mean water level
    float totalEnergy = 0.0f;       // J
    float submergedFraction = 0.0f; // fraction of hull samples in water
    float displacedVolume = 0.0f;   // m^3
    float settledDepth = 0.0f;      // m, baseHeight - COM.y (positive = below)
    float maxPitch = 0.0f;          // rad, peak since last reset
    float maxRoll = 0.0f;           // rad, peak since last reset
    bool inWater = false;
    bool finite = true;
};

// ---------------------------------------------------------------------------
// Simulator
// ---------------------------------------------------------------------------
class BuoyancyV22 {
public:
    BuoyancyV22() = default;
    BuoyancyV22(const BuoyancyTuning& tuning, const Hull& hull,
                const WaveSpectrum& spectrum = {});

    void SetTuning(const BuoyancyTuning& tuning) { m_tuning = tuning; }
    void SetHull(const Hull& hull) { m_hull = hull; }
    void SetSpectrum(const WaveSpectrum& spectrum) { m_surface.SetSpectrum(spectrum); }
    void SetTime(float t) { m_surface.SetTime(t); m_time = t; }
    void SetState(const BodyState& state) { m_state = state; }
    [[nodiscard]] void ResetPeakAngles() {
        m_metrics.maxPitch = 0.0f;
        m_metrics.maxRoll = 0.0f;
    }

    [[nodiscard]] const BuoyancyTuning& GetTuning() const noexcept { return m_tuning; }
    [[nodiscard]] const Hull& GetHull() const noexcept { return m_hull; }
    [[nodiscard]] const WaveSurface& GetSurface() const noexcept { return m_surface; }
    [[nodiscard]] const BodyState& GetState() const noexcept { return m_state; }
    [[nodiscard]] const StabilityMetrics& GetMetrics() const noexcept { return m_metrics; }
    [[nodiscard]] float GetTime() const noexcept { return m_time; }

    // Advance the simulation by dt (bounded sub-steps of fixed size).
    void Step(float dt);

    // Evaluate water forces for a state without integrating (deterministic,
    // no state mutation). Gravity is not included.
    [[nodiscard]] BuoyancyForces EvaluateForces(const BodyState& state) const;

private:
    void IntegrateSubstep(float subDt);
    [[nodiscard]] static Vector3 InverseInertiaDiagonal(float mass,
                                                        const Vector3& halfExtents,
                                                        float inertiaOverride) noexcept;
    [[nodiscard]] static float ExtractPitch(const Quat& orientation) noexcept;
    [[nodiscard]] static float ExtractRoll(const Quat& orientation) noexcept;
    void UpdateMetrics(const BuoyancyForces& lastForces);

    BuoyancyTuning m_tuning{};
    Hull m_hull{};
    WaveSurface m_surface{};
    BodyState m_state{};
    StabilityMetrics m_metrics{};
    BuoyancyForces m_lastForces{};
    float m_time = 0.0f;
};

} // namespace ag3d::water::v22

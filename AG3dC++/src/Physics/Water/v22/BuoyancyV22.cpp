// ---------------------------------------------------------------------------
// BuoyancyV22.cpp
//
// AG3D v22 — deterministic, sample-based hull flotation.
// See BuoyancyV22.h for the design overview and conventions.
// ---------------------------------------------------------------------------

#include "BuoyancyV22.h"

#include <cmath>
#include <limits>

namespace ag3d::water::v22 {

namespace {

[[nodiscard]] inline float SafeClamp(float value, float minimum, float maximum) noexcept {
    return std::min(std::max(value, minimum), maximum);
}

} // namespace

// ---------------------------------------------------------------------------
// Wave surface
// ---------------------------------------------------------------------------
WaveSurface::WaveSurface(const WaveSpectrum& spectrum) : m_spectrum(spectrum) {}

void WaveSurface::SetSpectrum(const WaveSpectrum& spectrum) { m_spectrum = spectrum; }

SurfaceSample WaveSurface::Evaluate(float x, float z) const {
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

// ---------------------------------------------------------------------------
// Inertia (diagonal, world-space approximation)
// ---------------------------------------------------------------------------
Vector3 BuoyancyV22::InverseInertiaDiagonal(float mass, const Vector3& halfExtents,
                                            float inertiaOverride) noexcept {
    if (inertiaOverride > 0.0f) {
        const float inverse = 1.0f / inertiaOverride;
        return {inverse, inverse, inverse};
    }
    const Vector3 e = Abs(halfExtents);
    const float m12 = mass / 12.0f;
    const float ixx = m12 * (e.y * e.y + e.z * e.z);
    const float iyy = m12 * (e.x * e.x + e.z * e.z);
    const float izz = m12 * (e.x * e.x + e.y * e.y);
    const float safe = 1.0e-6f;
    return {ixx > safe ? 1.0f / ixx : 1.0f / safe,
            iyy > safe ? 1.0f / iyy : 1.0f / safe,
            izz > safe ? 1.0f / izz : 1.0f / safe};
}

float BuoyancyV22::ExtractPitch(const Quat& orientation) noexcept {
    // Forward is local +Z; pitch tilts it up/down in Y.
    const Vector3 forward = orientation.Rotate(Vector3{0.0f, 0.0f, 1.0f});
    return std::asin(SafeClamp(-forward.y, -1.0f, 1.0f));
}

float BuoyancyV22::ExtractRoll(const Quat& orientation) noexcept {
    // Right is local +X; roll tilts it up/down in Y.
    const Vector3 right = orientation.Rotate(Vector3{1.0f, 0.0f, 0.0f});
    return std::asin(SafeClamp(right.y, -1.0f, 1.0f));
}

// ---------------------------------------------------------------------------
// Forces
// ---------------------------------------------------------------------------
BuoyancyForces BuoyancyV22::EvaluateForces(const BodyState& state) const {
    BuoyancyForces out;
    const float rho = m_tuning.waterDensity;
    const float g = m_tuning.gravity;
    const Vector3 up{0.0f, 1.0f, 0.0f};
    const float mass = std::max(state.mass, 1.0e-6f);

#ifdef BUOYANCY_V22_DEBUG_FORCE
    static int dbgCalls = 0;
    const int myDbgCall = dbgCalls++;
#endif

    int submergedCount = 0;
    float displacedVolume = 0.0f;
    float forceSumX = 0.0f, forceSumY = 0.0f, forceSumZ = 0.0f;
    float torqueSumX = 0.0f, torqueSumY = 0.0f, torqueSumZ = 0.0f;
    Vector3 sumApplicationPoint{};
    float submissionWeightSum = 0.0f;

    const Vector3 com = state.position;

    for (const BuoyancySample& sample : m_hull.samples) {
        if (sample.area <= 0.0f || sample.columnHeight <= 0.0f) {
            continue;
        }

        const Vector3 worldPoint = com + state.orientation.Rotate(sample.localPoint);
        const SurfaceSample surface = m_surface.Evaluate(worldPoint.x, worldPoint.z);

        const float depth = surface.position.y - worldPoint.y;
        const float fraction = SafeClamp(depth / sample.columnHeight, 0.0f, 1.0f);
        if (fraction <= 0.0f) {
            continue;
        }

        const float volume = SafeClamp(sample.area * depth, 0.0f,
                                       sample.area * sample.columnHeight);
        displacedVolume += volume;
        ++submergedCount;

        // Buoyancy: rho * g * displaced volume, along the surface normal when
        // following waves, straight up otherwise.
        const Vector3 buoyDir =
            m_tuning.buoyancyFollowsNormal ? surface.normal : up;
        const Vector3 buoyForce =
            buoyDir * (rho * g * volume * m_tuning.submergedVolumeScale);
        forceSumX += buoyForce.x;
        forceSumY += buoyForce.y;
        forceSumZ += buoyForce.z;

        const Vector3 r = worldPoint - com;
#ifdef BUOYANCY_V22_DEBUG_FORCE
        if (myDbgCall < 2) {
            fprintf(stderr, "DBG call %d sample vol=%f Fy=%f forceSumY=%f\n", myDbgCall, volume, buoyForce.y, forceSumY);
        }
#endif

        const Vector3 tBuoy = Cross(r, buoyForce);
        torqueSumX += tBuoy.x;
        torqueSumY += tBuoy.y;
        torqueSumZ += tBuoy.z;

        // Drag relative to the surface water motion at this sample.
        const Vector3 pointVelocity =
            state.velocity + Cross(state.angularVelocity, r);
        const Vector3 relVelocity = pointVelocity - surface.velocity;
        const float relSpeed = Length(relVelocity);
        const Vector3 drag = -(m_tuning.linearDrag * relVelocity +
                               m_tuning.quadraticDrag * relSpeed * relVelocity) *
                             fraction;
        forceSumX += drag.x;
        forceSumY += drag.y;
        forceSumZ += drag.z;
        const Vector3 tDrag = Cross(r, drag);
        torqueSumX += tDrag.x;
        torqueSumY += tDrag.y;
        torqueSumZ += tDrag.z;

        sumApplicationPoint += worldPoint * fraction;
        submissionWeightSum += fraction;
    }

    const float sampleCount = static_cast<float>(m_hull.samples.size());
    const float submersion = sampleCount > 0.0f
                                 ? static_cast<float>(submergedCount) / sampleCount
                                 : 0.0f;

    out.submergedFraction = submersion;
    out.displacedVolume = displacedVolume;
    out.applicationPoint =
        submissionWeightSum > 0.0f
            ? sumApplicationPoint * (1.0f / submissionWeightSum)
            : com;

    if (submersion > 0.0f) {
        // Angular damping.
        const Vector3 omega = state.angularVelocity;
        const float omegaSpeed = Length(omega);
        const Vector3 angularDrag = -(m_tuning.angularDamping * omega +
                                      m_tuning.rotationalDrag * omegaSpeed * omega) *
                                     submersion;
        torqueSumX += angularDrag.x;
        torqueSumY += angularDrag.y;
        torqueSumZ += angularDrag.z;

        // Explicit wave following: align hull up-axis with the surface normal
        // at the centre of mass (pitch/roll tracking).
        if (m_tuning.enableWaveFollowing && submergedCount > 0) {
            const SurfaceSample comSurface = m_surface.Evaluate(com.x, com.z);
            const Vector3 upWorld = state.orientation.Rotate(up);
            const Vector3 tiltAxis = Cross(upWorld, comSurface.normal);
            const float tiltAngle = Length(tiltAxis);
            if (tiltAngle > 1.0e-6f) {
                const Vector3 axis = tiltAxis * (1.0f / tiltAngle);
                const float omegaAlong = Dot(omega, axis);
                const Vector3 tFollow = axis * (-m_tuning.waveFollowGain * tiltAngle -
                                                m_tuning.waveFollowDamping * omegaAlong);
                torqueSumX += tFollow.x;
                torqueSumY += tFollow.y;
                torqueSumZ += tFollow.z;
            }
        }

        // Global linear/angular damping while in water.
        forceSumX += state.velocity.x * (-m_tuning.waterLinearDamping * mass) * submersion;
        forceSumY += state.velocity.y * (-m_tuning.waterLinearDamping * mass) * submersion;
        forceSumZ += state.velocity.z * (-m_tuning.waterLinearDamping * mass) * submersion;
        const Vector3 tDamp = state.angularVelocity *
                              (-m_tuning.waterAngularDamping * mass * submersion);
        torqueSumX += tDamp.x;
        torqueSumY += tDamp.y;
        torqueSumZ += tDamp.z;
    }

    out.force = Vector3{forceSumX, forceSumY, forceSumZ};
    out.torque = Vector3{torqueSumX, torqueSumY, torqueSumZ};

    return out;
}

// ---------------------------------------------------------------------------
// Integration
// ---------------------------------------------------------------------------
void BuoyancyV22::IntegrateSubstep(float subDt) {
    const BuoyancyForces forces = EvaluateForces(m_state);
    m_lastForces = forces;

    const float mass = std::max(m_state.mass, 1.0e-6f);
    const Vector3 gravityForce = {0.0f, -mass * m_tuning.gravity, 0.0f};
    const Vector3 totalForce = forces.force + gravityForce;

    // Semi-implicit Euler: velocity first, then position.
    m_state.velocity += totalForce * (1.0f / mass) * subDt;
    m_state.position += m_state.velocity * subDt;

    // Angular: constant diagonal world-space inertia (approximation documented
    // in the header); world-space angular velocity integration.
    const Vector3 invI = InverseInertiaDiagonal(mass, m_hull.halfExtents,
                                                m_tuning.inertiaOverride);
    const Vector3 angularAccel = {forces.torque.x * invI.x,
                                  forces.torque.y * invI.y,
                                  forces.torque.z * invI.z};
    m_state.angularVelocity += angularAccel * subDt;

    // Exact finite rotation about the (world) angular velocity axis.
    const float omegaSquared = Dot(m_state.angularVelocity, m_state.angularVelocity);
    if (omegaSquared > 1.0e-12f) {
        const Quat delta = Quat::FromAxisAngle(m_state.angularVelocity,
                                               std::sqrt(omegaSquared) * subDt);
        m_state.orientation = (delta * m_state.orientation).Normalized();
    }

    m_time += subDt;
}

void BuoyancyV22::Step(float dt) {
    if (dt <= 0.0f) {
        return;
    }
    const float maxDt = std::max(m_tuning.maxSubstepDt, 1.0e-6f);
    int subSteps = 1;
    if (dt > maxDt) {
        subSteps = static_cast<int>(std::ceil(dt / maxDt));
    }
    subSteps = std::max(1, std::min(subSteps, std::max(m_tuning.maxSubsteps, 1)));
    const float subDt = dt / static_cast<float>(subSteps);

    for (int i = 0; i < subSteps; ++i) {
        IntegrateSubstep(subDt);
    }

    UpdateMetrics(m_lastForces);
}

void BuoyancyV22::UpdateMetrics(const BuoyancyForces& lastForces) {
    const float mass = std::max(m_state.mass, 1.0e-6f);
    const Vector3 omega = m_state.angularVelocity;
    const Vector3 invI = InverseInertiaDiagonal(mass, m_hull.halfExtents,
                                                m_tuning.inertiaOverride);

    // Kinetic energy: 0.5 * m * v^2 + 0.5 * omega . (I omega).
    // With diagonal inverse inertia: omega . (I omega) = sum(w_i^2 / invI_i).
    const float kineticEnergy =
        0.5f * mass * Dot(m_state.velocity, m_state.velocity) +
        0.5f * (omega.x * omega.x / invI.x + omega.y * omega.y / invI.y +
                omega.z * omega.z / invI.z);

    const float potentialEnergy =
        mass * m_tuning.gravity *
        (m_state.position.y - m_surface.GetSpectrum().baseHeight);

    const float pitch = ExtractPitch(m_state.orientation);
    const float roll = ExtractRoll(m_state.orientation);
    if (std::abs(pitch) > m_metrics.maxPitch) {
        m_metrics.maxPitch = std::abs(pitch);
    }
    if (std::abs(roll) > m_metrics.maxRoll) {
        m_metrics.maxRoll = std::abs(roll);
    }

    m_metrics.kineticEnergy = kineticEnergy;
    m_metrics.potentialEnergy = potentialEnergy;
    m_metrics.totalEnergy = kineticEnergy + potentialEnergy;
    m_metrics.submergedFraction = lastForces.submergedFraction;
    m_metrics.displacedVolume = lastForces.displacedVolume;
    m_metrics.settledDepth = m_surface.GetSpectrum().baseHeight - m_state.position.y;
    m_metrics.inWater = lastForces.submergedFraction > 0.0f;
    m_metrics.finite = IsFinite(m_state.position) && IsFinite(m_state.velocity) &&
                       std::isfinite(m_state.orientation.x) &&
                       std::isfinite(m_state.orientation.y) &&
                       std::isfinite(m_state.orientation.z) &&
                       std::isfinite(m_state.orientation.w) &&
                       IsFinite(m_state.angularVelocity) &&
                       std::isfinite(kineticEnergy) &&
                       std::isfinite(potentialEnergy);
}

BuoyancyV22::BuoyancyV22(const BuoyancyTuning& tuning, const Hull& hull,
                         const WaveSpectrum& spectrum)
    : m_tuning(tuning), m_hull(hull), m_surface(spectrum) {}

} // namespace ag3d::water::v22

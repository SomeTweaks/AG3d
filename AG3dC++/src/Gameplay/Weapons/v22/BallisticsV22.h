// =============================================================================
//  Gameplay/Weapons/v22/BallisticsV22.h
//  AG3D — deterministic projectile ballistics core (gameplay/v22).
//
//  A reusable, renderer-free projectile simulation: gravity, wind, exponential
//  linear drag, ranged expiry, per-material penetration budgets and tracer
//  event emission. It is intentionally independent of src/Gameplay/Weapons
//  (Weapon.h / Projectile.h) so GameplayWeapons can adopt it later without a
//  rewrite: the host owns geometry and supplies an ImpactProbe callback, the
//  sim owns the numerics and the event stream.
//
//  Hard constraints (same contract as src/Audio/v22, src/PCG/v22 and
//  src/Gameplay/v22):
//    * C++20, no platform headers, no D3D12, no rand(), no time(), no static
//      mutable state. Two sims built from the same tuning, stepped with the
//      same dt sequence, are bit-identical (see v22h_weapons_tests.cpp).
//    * The only dependency is Core/Math/AGMath.h (Vector3, DeterministicRng,
//      HashCombine) — no GameplayMath.h, no renderer, no editor.
//    * Everything is plain public data (tuning structs) so an editor / ImGui
//      layer can bind directly.
//    * Fixed timestep: Step(dt) accumulates real time and runs N ticks of
//      exactly fixedDt, so behaviour never depends on the host frame rate.
//      Substep count is bounded by maxSubstepsPerFrame.
//    * No heap allocation inside the tick loop: projectiles live in a fixed
//      pool of size maxProjectiles and events in a bounded ring/history.
// =============================================================================

#pragma once

#include "../../../Core/Math/AGMath.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ag3d::gameplay::weapons::v22 {

// -----------------------------------------------------------------------------
//  Materials. Ordered by "stopping power"; hardness is expressed in
//  RHA-equivalent millimetres per millimetre of material, so a round must
//  spend penetrationPower (in RHA mm) to punch through.
// -----------------------------------------------------------------------------
enum class MaterialKind : std::uint8_t {
    None = 0,       // vacuum / air: never sampled as an impact
    Flesh = 1,      // soft tissue
    Wood = 2,
    SheetMetal = 3,
    Concrete = 4,
    Steel = 5,
    Armor = 6,      // ceramic / composite: stops rifle rounds
};

struct MaterialInfo {
    MaterialKind kind = MaterialKind::None;
    const char* name = "None";
    // RHA mm per mm of material. 0 means the region is pass-through.
    float hardness = 0.0f;
    // Fraction of hitting speed retained when the round punches through.
    float penetrationSpeedRetention = 0.75f;
    // Fraction of energy (damage) retained after a penetration.
    float damageRetention = 0.6f;
    // True when the material is expected to stop most small arms fire; used
    // by tools / HUD only, never by the simulation.
    bool stopsTracers = false;
};

// Static table lookup (definition lives in BallisticsV22.cpp).
[[nodiscard]] const MaterialInfo& MaterialInfoFor(MaterialKind kind) noexcept;

// -----------------------------------------------------------------------------
//  Tuning. Public fields only; safe to expose through the editor.
// -----------------------------------------------------------------------------
struct BallisticTuning {
    // Fixed simulation timestep. Every integration tick is exactly this long
    // so 30 / 60 / 144 Hz hosts produce identical trajectories.
    float fixedDt = 1.0f / 120.0f;

    // Max distance a projectile may travel per substep (metres). Prevents
    // tunneling: at 880 m/s and 120 Hz a tick moves 7.3 m, so without this
    // cap fast rounds skip thin walls entirely.
    float maxSubstepMeters = 0.5f;
    // Upper bound on ticks consumed per Step(): protects the host from a
    // death spiral after a long stall without introducing nondeterminism.
    int maxSubstepsPerFrame = 8;
    // Clamp for the external dt handed to Step(): anything above is dropped,
    // the accumulated remainder is preserved. <= 0 disables the clamp.
    float maxFrameSeconds = 0.25f;
    // Constant acceleration (m/s^2). Default earth gravity.
    Vector3 gravity{0.0f, -9.81f, 0.0f};
    // Per-projectile gravity multiplier (grenades float, heavy rounds drop).
    float gravityScale = 1.0f;
    // Steady wind velocity (m/s); drag relaxes projectiles toward it instead
    // of toward rest, exactly like Projectile::ApplyAcceleration.
    Vector3 wind{};
    // Exponential linear drag coefficient (1/s). 0 = vacuum.
    float linearDrag = 0.0f;
    // Hard speed clamp, guards against integrator blow-ups.
    float maxSpeed = 2000.0f;
    // Penetration budget handed to every spawned projectile, in RHA mm.
    float penetrationPower = 12.0f;
    // Projectiles below this speed expire (ExpireReason::Slow).
    float minSpeed = 1.0f;
    // Lifetime / range expiry (seconds and metres). <= 0 disables the check.
    float maxLifetimeSeconds = 6.0f;
    float maxRange = 900.0f;
    // Damage carried by every spawned projectile at full muzzle energy.
    float baseDamage = 24.0f;
    // Tracer emission: every Nth spawned projectile is a tracer and emits a
    // tracer event every tracerEveryNTicks simulation ticks.
    std::uint32_t tracerEveryNthProjectile = 4u;
    int tracerEveryNTicks = 3;
    // Deterministic per-tick tracer wobble (visual only, degrees).
    float tracerJitterDegrees = 0.35f;
    // Hard pool bound. Spawning into a full pool recycles the oldest slot.
    int maxProjectiles = 256;
    // Hard bound on the retained event history (queue + history share it).
    int maxEvents = 4096;
    // Seed for the rolling event hash. Never feeds the simulation.
    std::uint32_t historyHashSeed = 0x42414C4Cu; // "BALL"
};

// -----------------------------------------------------------------------------
//  Impact query. The host owns geometry; the sim never touches scene data.
// -----------------------------------------------------------------------------
struct ImpactSample {
    // True when `position` is inside a solid region the projectile cannot
    // simply fly through.
    bool hit = false;
    MaterialKind material = MaterialKind::None;
    // Surface normal at the entry point (used by renderer / FX only).
    Vector3 normal{0.0f, 1.0f, 0.0f};
    // Material thickness in millimetres; hardness * thickness is the cost in
    // RHA mm taken out of the projectile's penetration budget.
    float thicknessMillimeters = 10.0f;
};

// Pure function: (position, user) -> impact sample. Must be deterministic and
// must not touch mutable global state. Returning "hit = true" at the very
// first sampled position makes the projectile expire immediately, which is a
// supported (if unusual) host configuration.
using ImpactProbe = ImpactSample (*)(const Vector3& position, void* userData);

// -----------------------------------------------------------------------------
//  Runtime read-back.
// -----------------------------------------------------------------------------
enum class BallisticEventKind : std::uint8_t {
    Tracer = 0,
    Impact = 1,       // round stopped inside the material
    Penetration = 2,  // round punched through and kept flying
    Expire = 3,       // lifetime / range / slow / stop
};

enum class ExpireReason : std::uint8_t {
    Stopped = 0,   // penetration budget exhausted (round embedded)
    Lifetime = 1,
    Range = 2,
    Slow = 3,
};

struct BallisticEvent {
    BallisticEventKind kind = BallisticEventKind::Tracer;
    ExpireReason expireReason = ExpireReason::Lifetime;
    std::uint32_t projectileId = 0;
    // Monotonic per-projectile serial (spawn order), stable across replays.
    std::uint32_t serial = 0;
    // Simulation time of the event in seconds (tick index * fixedDt).
    float timeSeconds = 0.0f;
    Vector3 position{};
    Vector3 velocity{};
    // Tracer-only deterministic wobble offset (visual).
    Vector3 jitterOffset{};
    MaterialKind material = MaterialKind::None;
    bool penetrated = false;
    float penetrationRemaining = 0.0f;
    // Energy-scaled damage delivered at this event (0 for tracers).
    float damage = 0.0f;
};

// Plain projectile state. Public so the editor / debugger can read it.
struct BallisticProjectile {
    Vector3 position{};
    Vector3 previousPosition{};
    Vector3 velocity{};
    // Muzzle velocity, kept so damage scales with remaining energy.
    Vector3 initialVelocity{};
    // Simulation tick the projectile was spawned on; age is derived from
    // (currentTick - spawnTick) * fixedDt so it never accumulates float error
    // and lifetime expiry stays exact in ticks.
    std::uint64_t spawnTick = 0u;
    float ageSeconds = 0.0f;
    float traveledDistance = 0.0f;
    float penetrationRemaining = 0.0f;
    std::uint32_t serial = 0;
    std::uint32_t seed = 0;
    // True when the projectile sits inside a solid region (entry already
    // resolved). The region is only tested for entry, never re-tested.
    bool insideMaterial = false;
    bool tracer = false;
    bool active = false;
};

// -----------------------------------------------------------------------------
//  BallisticSim
// -----------------------------------------------------------------------------
class BallisticSim final {
public:
    // Delegate to the tuning ctor so the projectile pool is always sized —
    // a default-constructed sim used to index an empty vector in Spawn().
    BallisticSim() : BallisticSim(BallisticTuning{}) {}
    explicit BallisticSim(BallisticTuning tuning);

    // Re-seeds everything from the tuning. Deterministic: the resulting state
    // is a pure function of the tuning.
    void Reset() noexcept;
    void SetTuning(const BallisticTuning& tuning) noexcept;

    [[nodiscard]] BallisticTuning& Tuning() noexcept { return m_tuning; }
    [[nodiscard]] const BallisticTuning& Tuning() const noexcept { return m_tuning; }

    // Host-owned geometry probe. Pass nullptr to return to vacuum mode.
    void SetImpactProbe(ImpactProbe probe, void* userData = nullptr) noexcept;
    [[nodiscard]] bool HasImpactProbe() const noexcept { return m_probe != nullptr; }

    // Spawns a projectile. Returns its pool id (stable until it expires or is
    // recycled). `seed` only feeds the deterministic tracer wobble; the
    // trajectory itself is a pure function of tuning + spawn arguments.
    [[nodiscard]] std::uint32_t Spawn(
        const Vector3& origin,
        const Vector3& velocity,
        std::uint32_t seed = 0u) noexcept;

    // Immediately expires a projectile (ExpireReason::Stopped).
    void Kill(std::uint32_t projectileId) noexcept;

    [[nodiscard]] const BallisticProjectile& Projectile(std::uint32_t id) const noexcept;
    // Full pool, for debuggers / tests that scan for NaN or leak checks.
    [[nodiscard]] const std::vector<BallisticProjectile>& Projectiles() const noexcept {
        return m_projectiles;
    }
    [[nodiscard]] bool IsActive(std::uint32_t projectileId) const noexcept;
    [[nodiscard]] int ActiveProjectileCount() const noexcept;
    [[nodiscard]] int ProjectileCapacity() const noexcept { return static_cast<int>(m_projectiles.size()); }

    // Advances the simulation. `dt` is real frame time; the sim converts it to
    // whole fixedDt ticks. Non-finite or negative dt is ignored. The number of
    // ticks per call is bounded by maxSubstepsPerFrame.
    void Step(float dt) noexcept;
    // Runs exactly one fixed tick. Step() is the public entry point; this is
    // exposed for tests and for hosts that already run a fixed timestep.
    void StepOnce() noexcept;

    // Event queue (FIFO, drained by the host) and full fire history.
    [[nodiscard]] bool PopEvent(BallisticEvent& out) noexcept;
    [[nodiscard]] std::size_t DrainEvents(std::vector<BallisticEvent>& out) noexcept;
    [[nodiscard]] std::size_t PendingEventCount() const noexcept { return m_queue.size(); }
    [[nodiscard]] const std::vector<BallisticEvent>& History() const noexcept { return m_history; }

    // Rolling hash over the event history (quantized values only, so it is
    // stable across optimization levels). Pinned in the tests.
    [[nodiscard]] std::uint32_t HistoryHash() const noexcept { return m_historyHash; }

    // Simulation bookkeeping.
    [[nodiscard]] std::uint64_t Tick() const noexcept { return m_tick; }
    [[nodiscard]] float ElapsedSeconds() const noexcept { return m_elapsedSeconds; }
    [[nodiscard]] float AccumulatorSeconds() const noexcept { return m_accumulator; }
    [[nodiscard]] std::uint32_t SpawnedCount() const noexcept { return m_spawnSerial; }

    // Fraction of the muzzle energy a projectile still carries (damage scale).
    [[nodiscard]] static float EnergyFraction(const BallisticProjectile& projectile) noexcept;

private:
    void Integrate(std::uint32_t id, BallisticProjectile& projectile, float dt) noexcept;
    void ResolveImpact(
        std::uint32_t id,
        BallisticProjectile& projectile,
        const ImpactSample& sample) noexcept;
    void Deactivate(std::uint32_t id, BallisticProjectile& projectile, ExpireReason reason) noexcept;
    // Marks a projectile inactive without emitting an event (used by the stop
    // paths, which emit their own Impact event).
    void MarkInactive(BallisticProjectile& projectile) noexcept;
    void Emit(
        std::uint32_t id,
        BallisticEventKind kind,
        const BallisticProjectile& projectile,
        const ImpactSample* sample,
        bool penetrated,
        ExpireReason reason) noexcept;
    void PushHistory(const BallisticEvent& event) noexcept;

    BallisticTuning m_tuning{};
    std::vector<BallisticProjectile> m_projectiles{};
    std::vector<BallisticEvent> m_queue{};
    std::vector<BallisticEvent> m_history{};
    ImpactProbe m_probe = nullptr;
    void* m_probeUserData = nullptr;
    std::uint32_t m_nextSlot = 0u;
    std::uint32_t m_spawnSerial = 0u;
    std::uint32_t m_historyHash = 0u;
    std::uint64_t m_tick = 0u;
    float m_stepDt = 1.0f / 120.0f;  // effective substep dt (<= fixedDt, tunneling cap)
    float m_elapsedSeconds = 0.0f;
    float m_accumulator = 0.0f;
};

// Quantizes a float to a deterministic 32-bit lattice at 1/1024 resolution.
// Used by the event hash and by anything that must compare identically across
// optimization levels or compilers.
[[nodiscard]] inline std::int32_t QuantizeBallistic(float value) noexcept {
    if (!std::isfinite(value)) {
        return 0;
    }
    const float scaled = std::clamp(value, -1048576.0f, 1048576.0f) * 1024.0f;
    return static_cast<std::int32_t>(std::lround(scaled));
}

} // namespace ag3d::gameplay::weapons::v22
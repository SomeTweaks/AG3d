# AG3D v22 — Deterministic Buoyancy (src/Physics/Water/v22)

# Overview

`BuoyancyV22` is a deterministic, sample-based hull flotation module for rigid
bodies floating on water. It is pure simulation logic: no renderer, no
platform, no heap allocations inside `Step()`, and it depends only on
`src/Core/Math/AGMath.h`.

Conventions: Y-up, left-handed, metres/seconds/radians. The water surface is
the XZ plane at some base height; +Y is up.

# Files

| File | Purpose |
|------|---------|
| `src/Physics/Water/v22/BuoyancyV22.h` | Tuning, hull, state, wave-spectrum and surface-query types; `BuoyancyV22` simulator class |
| `src/Physics/Water/v22/BuoyancyV22.cpp` | Implementation: Gerstner wave surface, per-sample buoyancy/drag, integration, metrics |
| `v22i_buoyancy_tests.cpp` | Self-contained unit tests (own `main()`, no framework) |
| `docs/BUOYANCY_v22.md` | This document |

The existing `src/Physics/Water/Buoyancy.{h,cpp}` placeholder is untouched; the
v22 module lives in its own directory and is compiled standalone for testing
(see below). No `CMakeLists.txt` changes are required.

# API

## Wave spectrum — `GerstnerWave`, `WaveSpectrum`

The surface is a sum of Gerstner wave components, matching the convention used
in `src/Shaders/v22/WaterV22.hlsl`:

```
phase  = k * dot(dir, xz) - speed * t + offset,   k = 2*pi / wavelength
disp   = (dir.x * a * cos(phase), a * sin(phase), dir.y * a * cos(phase)),
         a = amplitude * steepness
normal = normalize((0,1,0) + sum(-dir * k * a * sin(phase)))
vel    = d(disp)/dt
```

Waves with `speed <= 0` use deep-water dispersion `speed = sqrt(g / k) * 0.9f`.

`WaveSpectrum` holds the wave list, gravity, mean water level (`baseHeight`)
and the current simulation `time`.

## Wave surface — `WaveSurface`

`Evaluate(x, z)` returns a `SurfaceSample` (world position on the displaced
surface, analytic unit normal, surface particle velocity) at world XZ
coordinates. Querying is a pure function of `(x, z, spectrum, time)`.

## Hull — `Hull`, `BuoyancySample`

The hull is a set of sample points in body-local space. Each sample represents
a vertical water column of `area` (m²) and `columnHeight` (m). At each step,
every sample is queried against the surface; the submerged depth contributes
`area * depth` to the displaced volume and generates a buoyancy force
`rho * g * displacedVolume` applied at the world sample point (hence creating
torque about the centre of mass). Samples above the surface contribute nothing.

## Tuning — `BuoyancyTuning` (all public fields)

| Field | Meaning | Default |
|-------|---------|---------|
| `waterDensity` | Fluid density (kg/m³) | 1000 |
| `gravity` | Gravity (m/s²) | 9.81 |
| `submergedVolumeScale` | Multiplier on displaced volume | 1 |
| `buoyancyFollowsNormal` | Buoyancy along surface normal (wave alignment) vs straight up | true |
| `linearDrag` | Linear drag coefficient N/(m/s) | 20 |
| `quadraticDrag` | Quadratic drag coefficient N/(m/s)² | 100 |
| `angularDamping` | Angular damping N·m·s/rad | 10 |
| `rotationalDrag` | Quadratic angular damping N·m·s²/rad² | 6 |
| `enableWaveFollowing` | Explicit pitch/roll alignment to surface normal | true |
| `waveFollowGain` | Alignment torque gain N·m/rad | 12 |
| `waveFollowDamping` | Alignment damping N·m·s/rad | 4 |
| `waterLinearDamping` | Global linear damping 1/s while in water | 0 |
| `waterAngularDamping` | Global angular damping 1/s while in water | 0 |
| `maxSubsteps` | Bound on sub-step count per `Step()` | 4 |
| `maxSubstepDt` | Maximum sub-step size (s) | 1/60 |
| `inertiaOverride` | Scalar inertia override kg·m² (0 = estimate from hull) | 0 |

## Rigid body state — `BodyState`

Position, velocity, orientation (`Quat`), angular velocity (rad/s, world space)
and mass (kg).

## Simulator — `BuoyancyV22`

`Step(dt)` advances the simulation by `dt`, splitting it into a bounded number
of fixed-size sub-steps (count bounded by `maxSubsteps`). Each sub-step:

1. Evaluates per-sample buoyancy (rho * g * displaced volume along the surface
   normal when `buoyancyFollowsNormal`, else straight up) and drag relative to
   the surface water motion, applied at each sample point (force + torque).
2. Adds gravity, angular damping and (optionally) global water damping.
3. Integrates with semi-implicit Euler and an exact finite rotation about the
   world angular-velocity axis; the orientation quaternion is re-normalized.

`EvaluateForces(state)` computes the same water forces without integrating
(gravity excluded) — useful for probing or meta-control.

`GetMetrics()` returns `StabilityMetrics` updated every `Step()`:
kinetic/potential/total energy, submerged fraction, displaced volume, settled
depth (mean water level minus COM height), peak pitch/roll since the last
`ResetPeakAngles()`, in-water flag and a finiteness flag.

# Unit tests — `v22i_buoyancy_tests.cpp`

Self-contained suite (own `main()`, no framework). Covers:

1. **Determinism** — two independent runs produce a bitwise-identical
   trajectory; a pinned FNV-1a golden hash of the trajectory
   (`kGoldenTrajectoryHash = 0x3de13ce84c26ddaf`) guards against silent
   changes to the math.
2. **Settled waterline** — a single-sample hull settles at the analytically
   expected depth `depth = mass / (waterDensity * waterplaneArea)`.
3. **Multi-sample hull** — a four-corner hull settles at the depth predicted by
   the summed waterplane area, with near-zero pitch/roll.
4. **Heavier body sits lower** — equilibrium depth grows with mass.
5. **No NaN over 100k steps** — every step remains finite and bounded in waves.
6. **Wave following reduces pitch** — with Gerstner waves, the hull's pitch
   stays locked to the local surface slope (mean tracking error ~0.02 rad with
   following vs ~0.05 rad without).
7. **Flat water settles** — angular velocity, pitch and roll damp to ~0; the
   hull stays floating at the expected depth.
8. **Energy decays** — mechanical energy drops by >50% and kinetic energy
   decays to rest (no perpetual motion).

## Verify

From `F:\AG3D\AG3dC++`, using the MSVC 2022 x64 tools:

```cmd
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /std:c++20 /EHsc /I src v22i_buoyancy_tests.cpp src\Physics\Water\v22\*.cpp /Fe:F:\WinTemp\v22i_tests.exe
F:\WinTemp\v22i_tests.exe
```

Expected output: `RESULT: ALL TESTS PASSED`, exit code 0.

The pinned golden hash (`0x3de13ce84c26ddaf`) was measured on this exact
compiler/toolchain (`cl 19.44`, `/std:c++20 /EHsc`). Changing the physics or
tuning defaults will change the hash; update the constant and this document
together.

# Design notes

* Buoyancy is sample-based per vertical column; the hull need not be a closed
  mesh — sample points with area/column height define the wetted surface.
* Forces are applied at sample world points, so buoyancy and drag generate
  correct torque about the centre of mass (heave/pitch/roll coupling).
* `Step()` uses bounded sub-steps (`maxSubsteps`) so large `dt` values remain
  bounded; sub-step size is capped at `maxSubstepDt`.
* All arithmetic uses `ag3d::` primitives from `AGMath.h`; no `rand()`, no
  time calls, no renderer includes — fully deterministic for a fixed step and
  spectrum.
* The diagonal inertia is estimated from hull half extents
  (`mass/12 * (a²+b²)` per axis) and treated as constant in world space — an
  approximation adequate for gameplay-scale flotation; `inertiaOverride` can
  override it.
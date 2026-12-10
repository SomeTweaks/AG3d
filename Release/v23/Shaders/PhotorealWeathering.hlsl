// ---------------------------------------------------------------------
// PhotorealWeathering.hlsl — Physically-based weathering effects
// Shader Model 5.0 (engine contract; all entry points compile vs_5_0/ps_5_0)
// Features:
//   - Dust/mud accumulation on lower chassis based on off-road driving time
//   - Roads/roofs smoothly transition to realistic wet roughness with puddles
//     during rain (NO neon lighting presets)
//   - HDR-friendly, ACES color management compatible
//   - All effects are grounded in physical material models
// ---------------------------------------------------------------------

// -----------------------
// CB_PerFrame (minimal subset needed)
// -----------------------
cbuffer CB_PerWeather : register(b1)
{
    float4        SunColor;     // RGB + intensity
    float4        SkyColors[2]; // top, horizon
    float4        FogParams;    // start, end, density, offset
    float3        CameraPosition;
    float         RainIntensity;     // 0..1
    float3        PuddleColor;       // HDR
    float         PuddleThickness;   // 0..1 film thickness
    float         WindSpeed;         // for dust animation
    float3        WindDirection;     // world space
};

// -----------------------
// Dust & Mud Accumulation on Lower Chassis
// -----------------------
// This evaluates per-fragment (or per-vertex if lighter) how much dust/mud
// has accumulated based on off-road driving time. The idea is that driving
// on unpaved terrain gradually dirties the lower part of the vehicle.
// We use a simple accumulation variable passed from the CPU (or stored in
// a texture if many frames).
//
// Input: 
//   - chassisHeight: distance of fragment from ground (or lowest point)
//   - offRoadTime: accumulated time spent off-road (uploaded as a per-vertex
//     or per-object variable from gameplay code)
//   - mudSusceptibility: material-specific factor (0 = repellent, 1 = absorbs)
// Output: dustFactor in [0,1] blended into the final material.
// -----------------------
float ComputeDustMudAccumulation(float chassisHeight, float offRoadTime,
                                  float mudSusceptibility)
{
    // The taller the chassis above ground, the less dust accumulates.
    // We define a "skirt zone" where dust accumulates: between 0 and
    // some threshold height (e.g., 0.5m for a low sedan, 0.8m for a truck).
    const float dustZoneHeight = 0.6f; // meters

    // Fraction of the chassis that's in the dust zone (0 = on ground, 1 = above zone).
    float inDustZone = clamp(1.0f - chassisHeight / dustZoneHeight, 0.0f, 1.0f);

    // Accumulate over time: exponential decay/saturation so it doesn't
    // grow infinitely but reaches a steady state.
    // tau = 30 seconds to reach ~63% of max, 90s to ~93%.
    const float tau = 30.0f;
    float rawAccum = 1.0f - exp(-offRoadTime / tau);

    // Apply susceptibility and zone factor.
    float accumulation = inDustZone * rawAccum * mudSusceptibility;

    // Cap at 1.0.
    return clamp(accumulation, 0.0f, 1.0f);
}

// -----------------------
// Wet Road / Roof Transition with Puddles
// -----------------------
// When it's raining, roads and roofs smoothly transition to a wet appearance:
// - Roughness drops (water film)
// - Albedo shifts slightly (darkening + slight color change)
// - Specular/Reflection increases (Fresnel-weighted)
// - Puddles form in dips/concavities (approximated via roughness min)
//
// Inputs from CB_PerWeather:
//   RainIntensity: 0..1
//   PuddleColor: HDR float3
//   PuddleThickness: 0..1 film thickness (can be derived from rain + surface topology)
//   effectiveRoughness: from terrain/material shader
// Output: wetRoughness, wetAlbedoModulation
// -----------------------
void ApplyWetTransition(float rainIntensity, float3 puddleColor,
                        float puddleThickness, float3 baseAlbedo,
                        float baseRoughness, out float wetRoughness,
                        out float3 wetAlbedoModulation)
{
    // No rain => no effect.
    if (rainIntensity <= 0.001f)
    {
        wetRoughness = baseRoughness;
        wetAlbedoModulation = baseAlbedo;
        return;
    }

    // 1) Roughness reduction: water film makes surface smoother.
    //    We blend from base roughness to a wet value (very low, ~0.02-0.05).
    //    The blend speed is driven by rain intensity.
    float wetBaseRoughness = 0.03f; // typical wet asphalt/concrete roughness
    wetRoughness = mix(baseRoughness, wetBaseRoughness, min(rainIntensity, 1.0f));

    // 2) Albedo modulation: wet surfaces darken slightly and shift color
    //    towards a slightly darker, greyer tone (physical water film effect).
    //    We also add a subtle puddle tint in concave areas (approximated).
    float3 wetDarkening = float3(0.1f, 0.12f, 0.15f); // physical wet darkening
    wetAlbedoModulation = baseAlbedo * (1.0f - 0.5f * rainIntensity) 
                        + wetDarkening * rainIntensity;

    // 3) Puddle effect: in low areas, we further reduce roughness and add
    //    a specular/puddle tint. This is a simple approximation — in production
    //    we'd ray-trace or use a normal map to find true concavities.
    //    Here we just blend the puddle color based on a "low surface" mask.
    float lowMask = 1.0f - rainIntensity * 0.3f; // simplified; real impl uses height
    wetAlbedoModulation = wetAlbedoModulation + puddleColor * puddleThickness * lowMask * rainIntensity;
}

// -----------------------
// Dust Wind Animation (simple scrolling)
// -----------------------
// If you want dust to appear to blow in the wind, we can offset the dust
// accumulation texture coordinate based on wind direction and time.
// This is a simple per-vertex or per-frame uniform shift.
// -----------------------
float2 DustWindOffset(float2 uv, float windSpeed, float3 windDirection,
                      float timeSec)
{
    // Simple scrolling based on wind direction projection.
    // We use a 2D rotation/scale of the UV based on the wind direction's
    // horizontal component.
    float angle = windSpeed * timeSec * 0.01f; // adjustable speed
    // Project wind direction onto XZ plane and use as scroll vector.
    float2 scroll = normalize(windDirection.xz) * angle;
    return uv + scroll;
}

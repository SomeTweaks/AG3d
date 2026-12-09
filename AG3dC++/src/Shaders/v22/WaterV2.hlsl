// ---------------------------------------------------------------------------
// WaterV2.hlsl - AG3D v22 procedural deep water (texture-free).
//
//   * Gerstner swell with analytic wave normals
//   * Rain wetness roughening driven by SkyParams.w + camera-centred ring ripples
//   * Shore foam from the terrain height map (t2)
//   * GGX sun glint (alpha 0.06 -> a2 = 0.0036) + broad sheen
//   * Schlick Fresnel + analytic sky-reflection approximation (SkyRadiance)
//     plus a short screen-space trace for local scene mirrors
//   * Optical Beer-Lambert absorption with wavelength-dependent sigmaA
//   * Alpha-blended linear output: RGB = water colour, A = water opacity.
//     Pipeline state: alpha blend (SrcAlpha/InvSrcAlpha), depth test ON,
//     depth writes OFF, render water back-to-front.
//   * Deep water only: puddle / wet-road reflections are owned by RoadPBR.
//
// CB layout, resource slots and entry points mirror ProceduralWater.hlsl so
// the editor can swap the shader by filename:
//   b0 Frame : ViewProj, InvViewProj, LightViewProj, CameraPos, SunDir,
//              SunColor, Ambient, Misc (x=time,y=width,z=height,w=exposure),
//              FogColor, FogParams (y=density,z=heightFalloff,w=amount),
//              SkyParams (x=intensity,y=underwater), ShadowParams,
//              ViewportRect (xy=origin,zw=size)
//   b1 Object: World, Tint (rgb+a), Extra (x=waveScale,y=waveSpeed,
//              z=waveHeight,w=opacity), Extra2 (x=terrainSize,y=waterLevel,
//              z=foamAmount), Extra3 (z=terrainDepth)
//   b2 Interaction: InteractCenters[64], InteractParams[64], InteractCount
//   t0 CloudNoise, t1 WaterSim, t2 HeightMap, t3 PaintMap, t4 SceneColor,
//   t5 SceneDepth, s0 Linear
//
// SM 5.0, Y-up, left-handed, clockwise winding.
// ---------------------------------------------------------------------------
#pragma pack_matrix(row_major)

#include "../AG3DCommon.hlsli"

#define WATER_MAX_INTERACTIONS 64

cbuffer Frame : register(b0)
{
    float4x4 ViewProj;
    float4x4 InvViewProj;
    float4x4 LightViewProj;
    float4 CameraPos;
    float4 SunDir;
    float4 SunColor;
    float4 Ambient;
    float4 Misc;          // x=time, y=width, z=height, w=exposure
    float4 FogColor;
    float4 FogParams;     // y=density, z=height falloff, w=amount
    float4 SkyParams;     // x=intensity, y=underwater
    float4 ShadowParams;
    float4 ViewportRect;  // xy=origin, zw=size in render-target pixels
};

cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;          // rgb + alpha
    float4 Extra;         // x=wave scale, y=wave speed, z=wave height, w=opacity
    float4 Extra2;        // x=terrain size, y=water level, z=foam amount
    float4 Extra3;        // z=terrain depth
};

// Objects intersecting the surface drive local ripples and foam rings.
cbuffer Interaction : register(b2)
{
    float4 InteractCenters[WATER_MAX_INTERACTIONS]; // xyz = centre, w = waterline radius
    float4 InteractParams[WATER_MAX_INTERACTIONS];  // x=strength, y=foam, z=phase
    float4 InteractCount;                           // x = active count
};

Texture3D<float4> CloudNoiseTexture : register(t0);
Texture2D<float2> WaterSimulationState : register(t1);
Texture2D HeightMap : register(t2);
Texture2D PaintMap  : register(t3);
Texture2D<float4> SceneColorTexture : register(t4);
Texture2D<float> SceneDepthTexture : register(t5);
SamplerState LinearSampler : register(s0);

static const float2 kWaveDirs[4] =
{
    normalize(float2(1.0f, 0.30f)),
    normalize(float2(-0.55f, 1.0f)),
    normalize(float2(0.85f, -0.65f)),
    normalize(float2(-0.25f, -1.0f))
};

static const float kWaveLengths[4] = {18.0f, 11.0f, 7.1f, 4.6f};
static const float kWaveSteepness[4] = {0.42f, 0.32f, 0.24f, 0.17f};

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

struct VSOut
{
    float4 sv   : SV_POSITION;
    float3 wpos : TEXCOORD0;
    float3 nrm  : TEXCOORD1;
    float2 uv   : TEXCOORD2;
    float4 col  : TEXCOORD3;
    float  crest : TEXCOORD4;
    float  waveVelocity : TEXCOORD5;
    float  waveCurvature : TEXCOORD6;
};

// Returns displacement and analytic normal for a world-space XZ point.
void GerstnerWaves(float2 baseXZ, float time, float amplitude, float scale,
                   float farBlend,
                   out float3 displacement, out float3 normal, out float crest)
{
    float3 disp = float3(0.0f, 0.0f, 0.0f);
    float3 n = float3(0.0f, 1.0f, 0.0f);
    float crestAccum = 0.0f;

    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        if (farBlend > 0.99f && i >= 2)
            continue;

        float wavelength = kWaveLengths[i] * max(scale, 0.15f);
        float k = 2.0f * AG_PI / wavelength;
        float2 dir = kWaveDirs[i];
        float speed = sqrt(9.81f / k) * 0.9f;
        float phase = k * dot(dir, baseXZ) - time * speed + float(i) * 1.7f;
        float waveMask = i < 2 ? 1.0f : 1.0f - farBlend;
        float a = amplitude * kWaveSteepness[i] /
                  (1.0f + float(i) * 0.55f) * waveMask;

        float s = sin(phase);
        float c = cos(phase);

        disp.x += dir.x * a * c;
        disp.z += dir.y * a * c;
        disp.y += a * s;

        n.x -= dir.x * k * a * s;
        n.z -= dir.y * k * a * s;

        crestAccum += a * s;
    }

    normal = normalize(n);
    displacement = disp;
    crest = crestAccum;
}

VSOut VSMain(VSIn input)
{
    VSOut output;
    float3 baseWorld = mul(float4(input.pos, 1.0f), World).xyz;

    float scale = max(Extra.x, 0.15f);
    float speed = Extra.y;
    float amplitude = Extra.z;
    float t = Misc.x * speed;

    float3 displacement;
    float3 normal;
    float crest;
    const float2 cameraRelativeXZ = baseWorld.xz - CameraPos.xz;
    float localDistance = length(cameraRelativeXZ);
    float farBlend = smoothstep(30.0f, 60.0f, localDistance);
    float farWaveScale = lerp(1.0f, 64.0f, farBlend);
    float farWaveAmplitude = lerp(1.0f, 0.20f, farBlend);
    GerstnerWaves(baseWorld.xz, t, amplitude * farWaveAmplitude,
                  scale * farWaveScale, farBlend,
                  displacement, normal, crest);

    const float simulationExtent = 80.0f;
    const float simulationCell = simulationExtent / 256.0f;
    float2 simulationUV = cameraRelativeXZ / simulationExtent + 0.5f;
    float2 simulationState = WaterSimulationState.SampleLevel(
        LinearSampler, saturate(simulationUV), 0.0f);
    float simulationWeight =
        1.0f - smoothstep(30.0f, 40.0f, localDistance);
    float3 simulationNormal = normal;
    float waveCurvature = 0.0f;
    if (simulationWeight > 0.001f)
    {
        float2 texel = 1.0f / 256.0f;
        float left = WaterSimulationState.SampleLevel(
            LinearSampler, saturate(simulationUV - float2(texel.x, 0.0f)), 0.0f).x;
        float right = WaterSimulationState.SampleLevel(
            LinearSampler, saturate(simulationUV + float2(texel.x, 0.0f)), 0.0f).x;
        float down = WaterSimulationState.SampleLevel(
            LinearSampler, saturate(simulationUV - float2(0.0f, texel.y)), 0.0f).x;
        float up = WaterSimulationState.SampleLevel(
            LinearSampler, saturate(simulationUV + float2(0.0f, texel.y)), 0.0f).x;
        float downLeft = WaterSimulationState.SampleLevel(
            LinearSampler, saturate(simulationUV + float2(-texel.x, texel.y)), 0.0f).x;
        float downRight = WaterSimulationState.SampleLevel(
            LinearSampler, saturate(simulationUV + float2(texel.x, texel.y)), 0.0f).x;
        float upLeft = WaterSimulationState.SampleLevel(
            LinearSampler, saturate(simulationUV - texel), 0.0f).x;
        float upRight = WaterSimulationState.SampleLevel(
            LinearSampler, saturate(simulationUV + float2(texel.x, -texel.y)),
            0.0f).x;
        float laplacian = left + right + down + up - 4.0f * simulationState.x;
        waveCurvature = abs(laplacian) /
                        (simulationCell * simulationCell);
        float gradientX = (upRight + 2.0f * right + downRight -
                           upLeft - 2.0f * left - downLeft) * 0.125f;
        float gradientZ = (downLeft + 2.0f * down + downRight -
                           upLeft - 2.0f * up - upRight) * 0.125f;
        simulationNormal = normalize(float3(
            -gradientX * 1.5f / simulationCell, 1.0f,
            -gradientZ * 1.5f / simulationCell));
    }
    float2 terrainExtent = float2(Extra2.x, max(Extra3.z, 1.0f));
    float2 terrainUV = baseWorld.xz / terrainExtent + 0.5f;
    float insideTerrain = step(0.0f, terrainUV.x) * step(terrainUV.x, 1.0f) *
                          step(0.0f, terrainUV.y) * step(terrainUV.y, 1.0f);
    float terrainHeight = HeightMap.SampleLevel(
        LinearSampler, saturate(terrainUV), 0.0f).r;
    float waterDepth = Extra2.y - terrainHeight;
    float shoreFactor = lerp(1.0f, saturate(waterDepth * 1.8f), insideTerrain);
    float effectiveSimulationWeight = simulationWeight * shoreFactor;
    normal = normalize(lerp(normal, simulationNormal, effectiveSimulationWeight));
    normal = normalize(lerp(float3(0.0f, 1.0f, 0.0f), normal, shoreFactor));

    float3 worldPos = baseWorld + displacement * shoreFactor;
    worldPos.y += simulationState.x * 1.5f * effectiveSimulationWeight;
    output.wpos = worldPos;
    output.nrm = normal;
    output.uv = input.uv;
    output.col = input.col;
    output.crest = (crest + simulationState.x * 1.5f * simulationWeight) *
                   shoreFactor;
    output.waveVelocity = simulationState.y * effectiveSimulationWeight;
    output.waveCurvature = waveCurvature * effectiveSimulationWeight;
    output.sv = mul(float4(worldPos, 1.0f), ViewProj);
    return output;
}

float SampleCloudShadow(float3 worldPos)
{
    float3 lightDir = normalize(SunDir.xyz);
    if (SkyParams.y > 0.5f || lightDir.y <= 0.05f)
        return 1.0f;

    const float cloudBase = 30.0f;
    const float cloudTop = 300.0f;
    const float cloudThickness = cloudTop - cloudBase;
    float rayStart = max((cloudBase - worldPos.y) / lightDir.y, 0.0f);
    float rayEnd = (cloudTop - worldPos.y) / lightDir.y;
    if (rayEnd <= rayStart)
        return 1.0f;

    float stepLength = (rayEnd - rayStart) / 3.0f;
    float opticalDepth = 0.0f;
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        float distanceAlongLight = rayStart + (float(i) + 0.5f) * stepLength;
        float3 samplePos = worldPos + lightDir * distanceAlongLight;
        float h = saturate((samplePos.y - cloudBase) / cloudThickness);
        float4 noise = CloudNoiseTexture.SampleLevel(
            LinearSampler, frac(samplePos * float3(0.0012f, 0.0012f, 0.0012f) +
                                float3(Misc.x * 0.0012f, 0.0f, Misc.x * 0.0007f)), 0.0f);
        float coverage = lerp(lerp(0.88f, 0.65f, h), lerp(0.45f, 0.42f, h),
                              saturate(SkyParams.w));
        float macro = saturate(noise.r * 0.75f + noise.g * 0.25f);
        float shape = smoothstep(coverage, coverage + 0.10f, macro);
        float heightProfile = smoothstep(0.01f, 0.06f, h) *
                              (1.0f - smoothstep(0.80f, 1.0f, h));
        float baseDensity = shape * heightProfile;
        float detail = saturate(noise.g * 0.25f + noise.b * 0.75f);
        float density = saturate(baseDensity - detail * 0.62f * (1.0f - baseDensity));
        opticalDepth += density * (stepLength / cloudThickness) * 1.5f;
    }

    return lerp(1.0f, exp(-opticalDepth), 0.96f);
}

float4 TraceScreenReflection(float3 origin, float3 direction)
{
    float4 result = 0.0f;
    // Six steps with quadratically growing step length - cheap local mirror.
    [loop]
    for (int i = 0; i < 6; ++i)
    {
        float distanceAlongRay = (float(i) + 1.0f) *
                                 (float(i) + 1.0f) * 2.2f;
        float3 rayPosition = origin + direction * distanceAlongRay;
        float4 clip = mul(float4(rayPosition, 1.0f), ViewProj);
        if (clip.w <= 0.001f)
            break;

        float3 ndc = clip.xyz / clip.w;
        if (ndc.z < 0.0f || ndc.z > 1.0f)
            break;
        float2 viewportUV = float2(ndc.x * 0.5f + 0.5f,
                                   0.5f - ndc.y * 0.5f);
        if (any(viewportUV < 0.0f) || any(viewportUV > 1.0f))
            break;

        float2 pixel = ViewportRect.xy + viewportUV * ViewportRect.zw;
        float2 screenUV = pixel / max(Misc.yz, float2(1.0f, 1.0f));
        float sceneDepth = SceneDepthTexture.SampleLevel(
            LinearSampler, screenUV, 0.0f);
        if (sceneDepth < 0.999f && ndc.z >= sceneDepth - 0.0008f)
        {
            float4 sceneWorld = mul(float4(ndc.xy, sceneDepth, 1.0f),
                                    InvViewProj);
            if (abs(sceneWorld.w) > 1.0e-5f)
            {
                sceneWorld.xyz /= sceneWorld.w;
                float hitDistance = dot(sceneWorld.xyz - origin, direction);
                float tolerance = max(0.25f, distanceAlongRay * 0.025f);
                if (abs(hitDistance - distanceAlongRay) <= tolerance)
                {
                    float confidence =
                        (1.0f - saturate(distanceAlongRay / 250.0f)) *
                        (1.0f - saturate(abs(hitDistance - distanceAlongRay) /
                                         tolerance));
                    result = float4(SceneColorTexture.SampleLevel(
                                        LinearSampler, screenUV, 0.0f).rgb,
                                    confidence);
                    break;
                }
            }
        }
    }

    return result;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    float3 N = normalize(input.nrm);
    float3 V = normalize(CameraPos.xyz - input.wpos);
    float3 L = normalize(SunDir.xyz);
    float2 screenUV = input.sv.xy / max(Misc.yz, float2(1.0f, 1.0f));

    // Rain wetness: SkyParams.w is the live storm/coverage control.
    float rainWet = WeatherWetness01(SkyParams.w);

    // High-frequency ripple detail - analytic gradient, one noise eval.
    float2 rippleUV = input.wpos.xz * 0.9f + float2(Misc.x * 0.11f, Misc.x * 0.07f);
    N = normalize(N + ProceduralBumpD(rippleUV, 1.0f,
                                      0.28f + rainWet * 0.20f));
    if (rainWet > 0.001f)
    {
        N = normalize(N + ProceduralBumpD(
            input.wpos.xz * 3.1f + float2(Misc.x * 0.9f, -Misc.x * 0.7f),
            1.0f, 0.30f * rainWet));
    }

    // Rain rings: concentric ripples expanding from the camera position.
    if (rainWet > 0.001f)
    {
        float2 toCam = CameraPos.xz - input.wpos.xz;
        float dist = max(length(toCam), 0.001f);
        float2 outward = toCam / dist;
        float ring = sin(dist * 14.0f - Misc.x * 6.0f + SkyParams.w * 3.0f);
        N = normalize(N + float3(outward.x, 0.0f, outward.y) *
                      ring * rainWet * 0.35f * saturate(1.0f - dist / 60.0f));
    }

    // Mesh interaction: objects in the water push out wave rings and foam.
    float3 interactNormal = float3(0.0f, 0.0f, 0.0f);
    float interactFoam = 0.0f;
    int interactCount = (int)InteractCount.x;
    [loop]
    for (int i = 0; i < interactCount; ++i)
    {
        float4 c = InteractCenters[i];
        float4 p = InteractParams[i];
        float2 toCentre = input.wpos.xz - c.xz;
        float dist = length(toCentre);
        float ring = max(c.w, 0.15f);
        if (dist > ring * 3.4f)
            continue;

        float2 outward = toCentre / max(dist, 0.001f);
        float spread = 1.0f - saturate((dist - ring) / (ring * 1.9f));
        float ripple = sin(dist * 7.0f - Misc.x * 4.2f + p.z);
        float crestRing = 1.0f - saturate(abs(dist - ring) / max(ring * 0.55f, 0.12f));

        interactNormal += float3(outward.x, 0.0f, outward.y) *
                          ripple * spread * p.x * 0.22f;
        float foamStrength = p.w > 0.5f ? p.y : p.y * p.x;
        interactFoam = max(interactFoam, crestRing * foamStrength);
    }
    N = normalize(N + interactNormal);

    // Shore depth from the terrain height map (t2).
    float2 terrainExtent = float2(Extra2.x, max(Extra3.z, 1.0f));
    float2 heightUV = input.wpos.xz / terrainExtent + 0.5f;
    float insideTerrain = step(0.0f, heightUV.x) * step(heightUV.x, 1.0f) *
                          step(0.0f, heightUV.y) * step(heightUV.y, 1.0f);
    float sampledTerrainHeight =
        HeightMap.SampleLevel(LinearSampler, saturate(heightUV), 0).r;
    float terrainHeight = lerp(input.wpos.y - 20.0f, sampledTerrainHeight, insideTerrain);
    float thickness = max(input.wpos.y - terrainHeight, 0.0f);

    // Schlick Fresnel (pow 5 expanded into multiplies).
    float NdotV = saturate(dot(N, V));
    float fresnelBase = 1.0f - NdotV;
    float fresnelBase2 = fresnelBase * fresnelBase;
    float fresnel = 0.02f + 0.98f * fresnelBase2 * fresnelBase2 * fresnelBase;

    // Sky reflection approximation - analytic hemisphere sky.
    float3 reflectionDir = reflect(-V, N);
    reflectionDir.y = abs(reflectionDir.y);
    float3 reflection = SkyRadiance(reflectionDir, L, SunColor.rgb);

    // Short screen-space trace for local scene mirrors (roads, buildings).
    float3 screenReflection = 0.0f;
    float reflectionConfidence = 0.0f;
    if (fresnel > 0.08f)
    {
        float4 sr = TraceScreenReflection(input.wpos + N * 0.08f,
                                          normalize(reflectionDir));
        screenReflection = sr.rgb;
        reflectionConfidence = sr.a;
    }
    reflection = lerp(reflection, screenReflection, reflectionConfidence * 0.9f);

    // GGX sun glint over the perturbed wave facets (alpha 0.06) + broad sheen.
    float3 H = normalize(L + V);
    float NdotH = saturate(dot(N, H));
    float HdotV = saturate(dot(H, V));
    float hvBase = 1.0f - HdotV;
    float hv2 = hvBase * hvBase;
    float fresG = 0.02f + 0.98f * hv2 * hv2 * hvBase;  // Schlick pow 5
    float a2g = 0.0036f;  // alpha = 0.06, tight lobe from wave facets
    float dG = NdotH * NdotH * (a2g - 1.0f) + 1.0f;
    float Dg = a2g / max(AG_PI * dG * dG, 1e-5f);
    float glitter = Dg * fresG * 2.2f;
    float3 specular = SunColor.rgb * (glitter + pow(NdotH, 24.0f) * 0.06f);
    float3 broadSpecular = SunColor.rgb * pow(NdotH, 6.0f) * 0.015f;

    float cloudShadow = SampleCloudShadow(input.wpos);

    // Painted water types: swamp / murky vs clear tropical.
    float4 paint = PaintMap.SampleLevel(LinearSampler, saturate(heightUV), 0);
    float paintMask = saturate(paint.a) * insideTerrain;
    float3 bodyColor = Tint.rgb;
    bodyColor = lerp(bodyColor, paint.rgb, paintMask * 0.92f);

    // Optical Beer-Lambert absorption, wavelength-dependent sigmaA.
    const float3 sigmaAMurky = float3(0.36f, 0.18f, 0.115f);
    const float3 sigmaAClear = float3(0.20f, 0.048f, 0.033f);
    float3 sigmaA = lerp(sigmaAMurky, sigmaAClear, 1.0f - paintMask);
    float3 sigmaS = float3(0.085f, 0.125f, 0.135f) *
                    (1.0f - paintMask * 0.55f);
    float3 transmittance = exp(-thickness * sigmaA);
    float3 scatterAlbedo = sigmaS / max(sigmaA + sigmaS, 1e-4f);
    float3 inscatterColor =
        scatterAlbedo * (float3(0.10f, 0.17f, 0.20f) +
                         SunColor.rgb * 0.05f * saturate(L.y));

    float2 refractionOffset = N.xz * (0.0018f + 0.010f * saturate(thickness / 6.0f)) *
                              (1.0f - fresnel);
    float2 refractionUV = saturate(screenUV + refractionOffset);
    float3 sceneColor = SceneColorTexture.SampleLevel(
        LinearSampler, refractionUV, 0.0f).rgb;
    float3 transmittedColor = sceneColor * transmittance +
                              (bodyColor * 0.30f + inscatterColor) *
                              (1.0f - transmittance);

    // Caustics from interference of two noise layers.
    float causticTime = Misc.x * 0.035f;
    float causticA = Fbm2(input.wpos.xz * 0.36f +
                          float2(causticTime, -causticTime * 0.63f));
    float causticB = Fbm2(input.wpos.xz * 0.51f +
                          float2(-causticTime * 0.72f, causticTime));
    float causticDifference = causticA - causticB;
    float causticRed   = pow(saturate(1.0f - abs(causticDifference - 0.045f) * 3.2f), 8.0f);
    float causticGreen = pow(saturate(1.0f - abs(causticDifference) * 3.2f), 8.0f);
    float causticBlue  = pow(saturate(1.0f - abs(causticDifference + 0.045f) * 3.2f), 8.0f);
    float3 caustics = float3(causticRed, causticGreen, causticBlue) *
                      saturate(1.0f - thickness / 4.0f);

    // Subsurface scatter toward the viewer.
    float shallow = saturate(1.0f - thickness / 4.2f);
    float transmission = saturate(0.5f + 0.5f * dot(-N, L));
    float viewScatter = pow(saturate(dot(-V, L)), 2.0f);
    float subsurface = (0.18f + shallow * 0.82f) *
                       transmission * viewScatter * (1.0f - fresnel);

    // White foam: shoreline band (height-map depth), crest foam,
    // velocity/curvature foam, rain whitecaps.
    float foamNoise = Fbm2(input.wpos.xz * 1.6f + float2(Misc.x * 0.15f, 0.0f));
    float shoreline = 1.0f - smoothstep(0.0f, 0.55f, thickness);
    float crestFoam = smoothstep(0.08f, 0.28f, input.crest) *
                      smoothstep(0.50f, 0.78f, foamNoise);
    float velocityFoam = smoothstep(0.08f, 0.55f, abs(input.waveVelocity));
    float curvatureFoam = smoothstep(0.08f, 0.45f, input.waveCurvature);
    float dynamicFoam = max(velocityFoam, curvatureFoam * 0.75f);
    float foamDetail = Fbm2(input.wpos.xz * 4.2f +
                            float2(Misc.x * 0.3f, Misc.x * 0.2f));
    float foam = saturate(shoreline * (0.15f + foamNoise * 0.55f + foamDetail * 0.30f) +
                          crestFoam * 0.70f +
                          dynamicFoam * 0.65f +
                          interactFoam * 0.90f);
    foam = smoothstep(0.30f, 0.72f, foam);
    foam *= saturate(Extra2.z) * (0.8f + 0.45f * rainWet);

    float3 color = lerp(transmittedColor * cloudShadow, reflection, fresnel);
    color += (specular + broadSpecular) * cloudShadow;
    color += float3(0.035f, 0.17f, 0.20f) * subsurface;
    color += float3(0.05f, 0.19f, 0.18f) * caustics * cloudShadow;
    color = lerp(color, float3(0.92f, 0.97f, 1.0f), foam);

    // Fog matched to the atmosphere.
    float fog = HeightFog(input.wpos, CameraPos.xyz, FogParams.y, FogParams.z) *
                FogParams.w;
    float horizonFog = 1.0f - smoothstep(0.025f, 0.16f, NdotV);
    fog = max(fog, horizonFog);
    float3 fogDir = normalize(float3(-V.x, abs(V.y), -V.z));
    color = lerp(color, SkyRadiance(fogDir, L, SunColor.rgb), saturate(fog));

    // Linear HDR output - tonemap happens once in post-processing. Alpha is
    // the water opacity so the pipeline can alpha-blend
    // (SrcAlpha / InvSrcAlpha) with depth writes disabled; render back-to-front.
    float surfaceCoverage = saturate(Extra.w + fresnel * 0.20f + foam * 0.15f);
    return float4(color, surfaceCoverage);
}

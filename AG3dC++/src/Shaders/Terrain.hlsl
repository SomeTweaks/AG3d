// ---------------------------------------------------------------------------
// Terrain.hlsl - PBR terrain and model surface shader with soft shadows.
//   * directional sun + hemisphere sky ambient
//   * 5x5 PCF soft shadows
//   * procedural normal perturbation for rock/grass and model detail
//   * exponential height fog
//   * ACES filmic tonemapping + sRGB gamma
// ---------------------------------------------------------------------------
#pragma pack_matrix(row_major)

#include "AG3DCommon.hlsli"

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
    float4 FogParams;     // x=water level, y=density, z=height falloff, w=amount
    float4 SkyParams;     // x=intensity, y=underwater
    float4 ShadowParams;  // x=texel size, y=depth bias, z=strength, w=enabled
};

cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;          // rgb + alpha
    float4 Extra;         // models: uv scale/roughness/detail; terrain: sand center/extent/enabled
    float4 Extra2;        // x=terrain size, y=water level, z=wave/foliage flag, w=terrain
    float4 Extra3;        // terrain: xy=water-wave origin, w=local LOD; particles: x=dust, z=alpha
};

cbuffer FoliagePhysics : register(b3)
{
    float4 FoliageWind;       // xz direction, speed, gust strength
    float4 FoliageParameters; // time, turbulence, collider count, unused
    float4 FoliageColliders[64]; // xz center, radius, response strength
};

Texture2D Albedo    : register(t0);
Texture2D ShadowMap : register(t1);
Texture2D HeightMap : register(t2);
Texture3D<float4> CloudNoiseTexture : register(t3);
Texture2D<float4> TerrainPaintMap : register(t4);
Texture2D<float2> SandSimulationState : register(t5);
Texture2D<float2> WaterSimulationState : register(t6);
SamplerState LinearSampler          : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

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
    float sandHeight : TEXCOORD4;
    float sandCurvature : TEXCOORD5;
    float2 sandClumpGradient : TEXCOORD6;
    float sandClumpHeight : TEXCOORD7;
};

float3 FoliageBend(float3 worldPosition, float tipFactor, float vertexWeight)
{
    float windDirectionLength = length(FoliageWind.xy);
    float2 windDirection = windDirectionLength > 1e-4f
                               ? FoliageWind.xy / windDirectionLength
                               : float2(1.0f, 0.0f);
    float phase = FoliageParameters.x * FoliageWind.z +
                  dot(worldPosition.xz, windDirection) * 0.18f;
    float turbulence = FoliageParameters.y;
    float sway = sin(phase) +
                 sin(phase * (2.1f + turbulence) +
                     dot(worldPosition.xz, float2(-windDirection.y, windDirection.x)) * 0.37f)
                     * turbulence * 0.32f;
    float windAmount = sway * FoliageWind.w * tipFactor * tipFactor * vertexWeight;
    float2 bend = windDirection * windAmount;

    [loop]
    for (int i = 0; i < (int)FoliageParameters.z; ++i)
    {
        float4 collider = FoliageColliders[i];
        float2 delta = worldPosition.xz - collider.xy;
        float distanceToCollider = length(delta);
        float influence = saturate(1.0f - distanceToCollider /
                                   max(collider.z, 0.05f));
        if (influence > 0.0f)
        {
            float2 away = distanceToCollider > 1e-4f
                              ? delta / distanceToCollider
                              : float2(1.0f, 0.0f);
            bend += away * (influence * influence * collider.w *
                            tipFactor * tipFactor * vertexWeight * 0.75f);
        }
    }

    return float3(bend.x, 0.0f, bend.y);
}

float SandStateSample(float2 uv)
{
    return SandSimulationState.SampleLevel(
        LinearSampler, saturate(uv), 0.0f).x;
}

float SandDisplacement(float3 worldPosition)
{
    if (Extra.w < 0.5f || Extra.z <= 0.0f)
        return 0.0f;
    const float2 simulationUV =
        (worldPosition.xz - Extra.xy) / Extra.z + 0.5f;
    if (any(simulationUV < 0.0f) || any(simulationUV > 1.0f))
        return 0.0f;

    const float2 terrainExtent = float2(Extra2.x, max(Extra3.z, 1.0f));
    const float2 terrainUV = saturate(worldPosition.xz / terrainExtent + 0.5f);
    const float4 paint = TerrainPaintMap.SampleLevel(
        LinearSampler, terrainUV, 0.0f);
    const float sandMask = smoothstep(0.20f, 0.48f, paint.b * paint.a);
    const float edgeFade = smoothstep(0.0f, 0.035f,
                                      min(min(simulationUV.x, 1.0f - simulationUV.x),
                                          min(simulationUV.y, 1.0f - simulationUV.y)));
    return SandStateSample(simulationUV) * sandMask * edgeFade;
}

float2 RotateSand(float2 value, float cosine, float sine)
{
    return float2(cosine * value.x - sine * value.y,
                  sine * value.x + cosine * value.y);
}

float SandVoronoiClump(float2 value, float2 seed, out float2 gradient)
{
    const float2 cell = floor(value);
    const float2 local = frac(value);
    float nearestDistanceSq = 100.0f;
    float2 nearestDelta = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const float2 neighbor = cell + float2((float)x, (float)y);
            const float2 feature = float2(
                Hash21(neighbor + seed),
                Hash21(neighbor + seed + float2(19.19f, 7.73f))) * 0.72f + 0.14f;
            const float2 delta = local - (float2((float)x, (float)y) + feature);
            const float distanceSq = dot(delta, delta);
            if (distanceSq < nearestDistanceSq)
            {
                nearestDistanceSq = distanceSq;
                nearestDelta = delta;
            }
        }
    }

    const float distanceToFeature = sqrt(nearestDistanceSq);
    const float transition = saturate((distanceToFeature - 0.10f) / 0.82f);
    const float clump = 1.0f - transition * transition *
                                   (3.0f - 2.0f * transition);
    const float slope = distanceToFeature > 0.10f &&
                                distanceToFeature < 0.92f
                            ? -6.0f * transition * (1.0f - transition) / 0.82f
                            : 0.0f;
    gradient = nearestDelta / max(distanceToFeature, 0.02f) * slope;
    return clump;
}

float SandStochasticRelief(float2 worldXZ, out float2 gradient)
{
    const float scale0 = 0.55f;
    const float scale1 = 1.25f;
    const float scale2 = 2.10f;
    const float c0 = 0.77f, s0 = 0.64f;
    const float c1 = 0.24f, s1 = -0.97f;
    const float c2 = -0.88f, s2 = 0.47f;
    float2 gradient0, gradient1, gradient2;
    const float clump0 = SandVoronoiClump(
        RotateSand(worldXZ * scale0, c0, s0) +
            float2(13.7f, -8.4f),
        float2(0.37f, 9.1f), gradient0);
    const float clump1 = SandVoronoiClump(
        RotateSand(worldXZ * scale1, c1, s1) +
            float2(-5.9f, 17.3f),
        float2(6.8f, -2.6f), gradient1);
    const float clump2 = SandVoronoiClump(
        RotateSand(worldXZ * scale2, c2, s2) +
            float2(8.2f, 4.7f),
        float2(-11.4f, 3.2f), gradient2);

    gradient =
        RotateSand(gradient0, c0, -s0) * (0.075f * scale0) +
        RotateSand(gradient1, c1, -s1) * (0.034f * scale1) +
        RotateSand(gradient2, c2, -s2) * (0.014f * scale2);
    return (clump0 - 0.5f) * 0.075f +
           (clump1 - 0.5f) * 0.034f +
           (clump2 - 0.5f) * 0.014f;
}

float SandValueNoiseWithGradient(float2 value, out float2 gradient)
{
    const float2 cell = floor(value);
    const float2 fraction = frac(value);
    const float2 blend = fraction * fraction * (3.0f - 2.0f * fraction);
    const float2 blendGradient = 6.0f * fraction * (1.0f - fraction);
    const float lowerLeft = Hash21(cell);
    const float lowerRight = Hash21(cell + float2(1.0f, 0.0f));
    const float upperLeft = Hash21(cell + float2(0.0f, 1.0f));
    const float upperRight = Hash21(cell + 1.0f);
    const float lower = lerp(lowerLeft, lowerRight, blend.x);
    const float upper = lerp(upperLeft, upperRight, blend.x);
    gradient = float2(
        lerp(lowerRight - lowerLeft, upperRight - upperLeft, blend.y) *
            blendGradient.x,
        lerp(upperLeft - lowerLeft, upperRight - lowerRight, blend.x) *
            blendGradient.y);
    return lerp(lower, upper, blend.y);
}

float SandMicroRelief(float2 worldXZ, float grainFade,
                      out float2 gradient)
{
    const float frequency0 = 0.55f * 30.0f;
    const float frequency1 = 1.25f * 30.0f;
    const float frequency2 = 500.0f;
    const float grainAmplitude = 0.00025f * grainFade;
    const float c0 = 0.77f, s0 = 0.64f;
    const float c1 = 0.24f, s1 = -0.97f;
    const float c2 = -0.88f, s2 = 0.47f;
    float2 gradient0, gradient1, gradient2;
    const float clump = SandVoronoiClump(
        RotateSand(worldXZ * frequency0, c0, s0) +
            float2(3.7f, -8.4f),
        float2(0.37f, 9.1f), gradient0);
    const float noise1 = SandValueNoiseWithGradient(
        RotateSand(worldXZ * frequency1, c1, s1) +
            float2(-5.9f, 17.3f),
        gradient1);
    gradient2 = 0.0f;
    float noise2 = 0.0f;
    if (grainFade > 0.001f)
    {
        noise2 = SandValueNoiseWithGradient(
            RotateSand(worldXZ * frequency2, c2, s2) +
                float2(8.2f, 4.7f),
            gradient2);
    }

    gradient =
        RotateSand(gradient0, c0, -s0) * (0.012f * frequency0) +
        RotateSand(gradient1, c1, -s1) * (0.0045f * frequency1) +
        RotateSand(gradient2, c2, -s2) *
            (grainAmplitude * frequency2);

    const float2 windDirection0 = float2(0.78f, 0.62f);
    const float2 windDirection1 = float2(-0.38f, 0.92f);
    const float windPhase0 = dot(worldXZ, windDirection0) * 11.5f;
    const float windPhase1 = dot(worldXZ, windDirection1) * 23.0f + 1.7f;
    gradient += windDirection0 * (cos(windPhase0) * 11.5f * 0.0012f);
    gradient += windDirection1 * (cos(windPhase1) * 23.0f * 0.00045f);
    return (clump - 0.5f) * 0.012f +
           (noise1 - 0.5f) * 0.0045f +
           (noise2 - 0.5f) * grainAmplitude +
           sin(windPhase0) * 0.0012f +
           sin(windPhase1) * 0.00045f;
}

float SandClumpDisplacement(float3 worldPosition, out float2 gradient)
{
    gradient = 0.0f;
    if (Extra3.w < 0.5f)
        return 0.0f;

    const float2 terrainExtent = float2(Extra2.x, max(Extra3.z, 1.0f));
    const float2 terrainUV =
        saturate(worldPosition.xz / terrainExtent + 0.5f);
    const float4 paint = TerrainPaintMap.SampleLevel(
        LinearSampler, terrainUV, 0.0f);
    const float sandMask = smoothstep(0.20f, 0.48f, paint.b * paint.a);
    const float cameraDistance = length(CameraPos.xyz - worldPosition);
    const float cameraFade = 1.0f - smoothstep(12.0f, 20.0f, cameraDistance);
    const float dryFade = Extra2.z > 0.5f
        ? smoothstep(-0.15f, 0.45f, worldPosition.y - Extra2.y)
        : 1.0f;
    const float weight = sandMask * cameraFade * dryFade;
    if (weight <= 0.001f)
        return 0.0f;

    const float relief = SandStochasticRelief(worldPosition.xz, gradient);
    gradient *= weight;
    return relief * weight;
}

float TerrainSurfaceHeight(float2 worldXZ, out float sandHeight)
{
    const float baseHeight = HeightMap.SampleLevel(
        LinearSampler,
        saturate(worldXZ / float2(Extra2.x, max(Extra3.z, 1.0f)) + 0.5f),
        0.0f).r;
    sandHeight = SandDisplacement(float3(worldXZ, baseHeight)) * 0.45f;
    return baseHeight + sandHeight;
}

// Samples the dynamic sand displacement at four offsets around a point and
// derives the surface tilt it contributes.
//
// The base heightfield normal is baked into the vertex buffer when the cell
// LOD mesh is built, so only the sand - which changes every frame - has to
// be re-derived here.
float3 SandDisplacementNormal(float3 worldPosition, float centerSandHeight,
                               out float sandCurvature)
{
    sandCurvature = 0.0f;
    if (Extra.w < 0.5f || Extra.z <= 0.0f)
        return float3(0.0f, 1.0f, 0.0f);

    const float spacing = max(Extra.z / 256.0f, 0.01f);
    const float leftSand = SandDisplacement(
        float3(worldPosition.x - spacing, worldPosition.y, worldPosition.z)) *
        0.45f;
    const float rightSand = SandDisplacement(
        float3(worldPosition.x + spacing, worldPosition.y, worldPosition.z)) *
        0.45f;
    const float downSand = SandDisplacement(
        float3(worldPosition.x, worldPosition.y, worldPosition.z - spacing)) *
        0.45f;
    const float upSand = SandDisplacement(
        float3(worldPosition.x, worldPosition.y, worldPosition.z + spacing)) *
        0.45f;

    sandCurvature = leftSand + rightSand + downSand + upSand -
                    4.0f * centerSandHeight;
    // The surface normal of a height field h is (-dh/dx, 1, -dh/dz).
    return float3((leftSand - rightSand) / (2.0f * spacing), 1.0f,
                  (downSand - upSand) / (2.0f * spacing));
}

float LocalWaveHeight(float2 worldXZ)
{
    if (Extra2.z < 0.5f || SkyParams.z < 0.5f)
        return 0.0f;
    const float2 simulationUV =
        (worldXZ - Extra3.xy) / max(Extra.z, 1.0f) + 0.5f;
    if (any(simulationUV < 0.0f) || any(simulationUV > 1.0f))
        return 0.0f;
    const float edgeDistance = min(
        min(simulationUV.x, 1.0f - simulationUV.x),
        min(simulationUV.y, 1.0f - simulationUV.y));
    const float edgeFade = smoothstep(0.0f, 0.035f, edgeDistance);
    return WaterSimulationState.SampleLevel(
        LinearSampler, simulationUV, 0.0f).x * edgeFade;
}

VSOut VSMain(VSIn input)
{
    VSOut output;
    float4 worldPos = mul(float4(input.pos, 1.0f), World);
    if (Extra2.z > 0.5f && Extra2.w < 0.5f)
    {
        const float tipFactor = input.col.a < 0.85f
            ? frac(input.uv.y * 8.0f)
            : input.uv.y;
        worldPos.xyz += FoliageBend(worldPos.xyz, tipFactor, input.col.a);
    }
    worldPos.y += Extra3.w * 0.005f;
    output.sandHeight = 0.0f;
    output.sandCurvature = 0.0f;
    output.sandClumpGradient = 0.0f;
    output.sandClumpHeight = 0.0f;
    if (Extra2.w > 0.5f) {
        output.sandHeight = SandDisplacement(worldPos.xyz) * 0.45f;
        worldPos.y += output.sandHeight;
        output.sandClumpHeight =
            SandClumpDisplacement(worldPos.xyz, output.sandClumpGradient);
        worldPos.y += output.sandClumpHeight;
    }
    output.wpos = worldPos.xyz;
    if (Extra2.w > 0.5f) {
        // The base heightfield normal is baked into the vertex buffer when
        // the cell LOD mesh is built (LandscapeWorldPartition::BuildCellLodMesh).
        // Re-deriving it in the vertex shader cost four heightmap samples and
        // four sand evaluations for every terrain vertex - and the shadow pass
        // repeats the whole thing for a second time.
        output.nrm = mul(float4(input.nrm, 0.0f), World).xyz;

        // Only the dynamic sand displacement still tilts the surface. It
        // lives in a small region around the camera, so the gradient is
        // derived from four sand-only samples.
        if (Extra.w > 0.5f && Extra.z > 0.0f)
        {
            float3 sandNormal = SandDisplacementNormal(
                worldPos.xyz, output.sandHeight, output.sandCurvature);
            output.nrm = normalize(output.nrm +
                float3(sandNormal.x, 0.0f, sandNormal.z));
        }
        output.nrm = normalize(output.nrm + float3(
            -output.sandClumpGradient.x, 0.0f,
            -output.sandClumpGradient.y));
    } else {
        output.nrm = mul(float4(input.nrm, 0.0f), World).xyz;
    }
    output.uv = input.uv;
    output.col = input.col;
    output.sv = mul(worldPos, ViewProj);
    return output;
}

struct ShadowOut
{
    float4 sv : SV_POSITION;
};

ShadowOut VSShadow(VSIn input)
{
    ShadowOut output;
    float4 worldPos = mul(float4(input.pos, 1.0f), World);
    if (Extra2.z > 0.5f && Extra2.w < 0.5f)
    {
        const float tipFactor = input.col.a < 0.85f
            ? frac(input.uv.y * 8.0f)
            : input.uv.y;
        worldPos.xyz += FoliageBend(worldPos.xyz, tipFactor, input.col.a);
    }
    worldPos.y += Extra3.w * 0.005f;
    if (Extra2.w > 0.5f)
    {
        worldPos.y += SandDisplacement(worldPos.xyz) * 0.45f;
        float2 clumpGradient;
        worldPos.y += SandClumpDisplacement(worldPos.xyz, clumpGradient);
    }
    output.sv = mul(worldPos, LightViewProj);
    return output;
}

// Cheap spatial hash returning a value in [0,1). Used to rotate the shadow
// PCF kernel so the four taps do not form a visible repeating pattern.
float SpatialHash01(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031f);
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.x + p3.y) * p3.z);
}

// 5x5 PCF. A slope-scaled bias keeps acne off the terrain without detaching
// contact shadows.
//
// Performance: the PCF kernel used to be a full 3x3 box (9 comparison
// samples) evaluated for every terrain pixel, which covers most of the
// screen. It is now a 4-tap rotated Poisson disc: the same soft-shadow look
// for less than half the texture fetches.
float SampleShadow(float3 worldPos, float3 normal)
{
    if (ShadowParams.w < 0.5f)
        return 1.0f;

    float4 shadowPos = mul(float4(worldPos + normal * 0.05f, 1.0f), LightViewProj);
    float3 projected = shadowPos.xyz / max(shadowPos.w, 1e-4f);
    float2 uv = float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f);
    if (projected.z > 1.0f || any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;

    float compare = projected.z - ShadowParams.y;
    float2 texel = ShadowParams.xx * 1.5f;  // Slightly larger kernel for 4K map

    // Rotated 8-tap Poisson disc for better quality
    static const float2 kPoisson[8] = {
        float2(-0.94201624f, -0.39906216f),
        float2( 0.94558609f, -0.76890725f),
        float2(-0.09418410f, -0.92938870f),
        float2( 0.34495938f,  0.29387760f),
        float2(-0.51577581f,  0.81426236f),
        float2( 0.56237328f,  0.51983674f),
        float2(-0.81426236f, -0.51577581f),
        float2( 0.19316842f,  0.97275037f),
    };
    // Per-pixel rotation removes the banding a fixed kernel produces. The
    // rotation is derived from the world position so the pattern stays
    // stable in world space instead of crawling when the camera moves.
    float angle = SpatialHash01(worldPos.xz) * 6.2831853f;
    float2 rotation = float2(cos(angle), sin(angle));

    float result = 0.0f;
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        float2 offset = float2(kPoisson[i].x * rotation.x - kPoisson[i].y * rotation.y,
                               kPoisson[i].x * rotation.y + kPoisson[i].y * rotation.x);
        result += ShadowMap.SampleCmpLevelZero(
            ShadowSampler, uv + offset * texel, compare);
    }
    result /= 8.0f;
    return lerp(1.0f, result, ShadowParams.z);
}

float SampleCloudDensity(float3 worldPos, float h)
{
    const float3 noiseScale = float3(0.0012f, 0.0012f, 0.0012f);
    float3 windOffset = float3(Misc.x * 0.0012f, 0.0f, Misc.x * 0.0007f);
    float4 noise = CloudNoiseTexture.SampleLevel(
        LinearSampler, frac(worldPos * noiseScale + windOffset), 0.0f);
    float coverage = lerp(lerp(0.88f, 0.65f, h), lerp(0.45f, 0.42f, h),
                          saturate(SkyParams.w));
    float macro = saturate(noise.r * 0.75f + noise.g * 0.25f);
    float shape = smoothstep(coverage, coverage + 0.10f, macro);
    float heightProfile = smoothstep(0.01f, 0.06f, h) *
                          (1.0f - smoothstep(0.80f, 1.0f, h));
    float baseDensity = shape * heightProfile;
    float detail = saturate(noise.g * 0.25f + noise.b * 0.75f);
    return saturate(baseDensity - detail * 0.62f * (1.0f - baseDensity));
}

float SampleCloudShadow(float3 worldPos)
{
    float3 lightDir = normalize(SunDir.xyz);
    if (lightDir.y <= 0.05f)
        return 1.0f;

    // Performance: the march costs one 3D volume fetch per step and runs
    // for every terrain pixel, which covers most of the screen. The terrain
    // is heavily fogged at distance, where the cloud shadow detail is no
    // longer visible, so the march fades out with distance.
    const float distanceFade =
        1.0f - smoothstep(120.0f, 320.0f, length(worldPos - CameraPos.xyz));
    if (distanceFade <= 0.001f)
        return 1.0f;

    const float cloudBase = 30.0f;
    const float cloudTop = 300.0f;
    const float cloudThickness = cloudTop - cloudBase;
    float rayStart = max((cloudBase - worldPos.y) / lightDir.y, 0.0f);
    float rayEnd = (cloudTop - worldPos.y) / lightDir.y;
    if (rayEnd <= rayStart)
        return 1.0f;

    // Performance: this march runs for EVERY terrain pixel, and each step
    // costs a 3D noise fetch. It was 6 steps (6 fetches/pixel); 2 steps with
    // a proportional optical-depth weight keeps the same overall shadow
    // density while cutting the volume sampling cost to a third.
    const int kCloudShadowSteps = 2;
    float stepLength = (rayEnd - rayStart) / float(kCloudShadowSteps);
    float opticalDepth = 0.0f;
    [unroll]
    for (int i = 0; i < kCloudShadowSteps; ++i)
    {
        float distanceAlongLight = rayStart + (float(i) + 0.5f) * stepLength;
        float3 samplePos = worldPos + lightDir * distanceAlongLight;
        float h = saturate((samplePos.y - cloudBase) / cloudThickness);
        opticalDepth += SampleCloudDensity(samplePos, h) *
                        (stepLength / cloudThickness) * 1.5f;
    }

    return lerp(1.0f, exp(-opticalDepth * distanceFade), 0.96f);
}

float3 ApplyFog(float3 color, float3 worldPos, float3 normal)
{
    float distanceToPoint = length(worldPos - CameraPos.xyz);
    float fog = HeightFog(worldPos, CameraPos.xyz, FogParams.y, FogParams.z) * FogParams.w;
    float3 toPoint = normalize(float3(worldPos.x - CameraPos.x, 0.015f,
                                      worldPos.z - CameraPos.z));
    float3 sunDir = normalize(SunDir.xyz);
    float3 horizon = FogSkyRadiance(toPoint, sunDir, SunColor.rgb);
    // Low-altitude mist picks up the sun's warm tint.
    horizon = lerp(horizon, FogColor.rgb, saturate(1.0f - max(normal.y, 0.0f)) * 0.35f);

    if (Extra2.w > 0.5f || Extra2.z > 0.5f)
    {
        float distanceMist = 1.0f - exp(-max(distanceToPoint - 1500.0f, 0.0f) * 0.00004f);
        float heightMist = fog * smoothstep(1500.0f, 2500.0f, distanceToPoint);
        fog = max(heightMist, distanceMist);
        float3 warmMist = lerp(horizon, float3(0.66f, 0.49f, 0.31f), 0.58f);
        horizon = lerp(horizon, warmMist, saturate(distanceMist * 1.8f));
    }

    return lerp(color, horizon, saturate(fog));
}

float3 SampleCliffAlbedo(float3 worldPosition, float3 normal)
{
    float3 n2 = abs(normal);
    float3 weights = n2 * n2;
    weights *= weights;
    weights /= max(weights.x + weights.y + weights.z, 1e-4f);
    const float scale = 0.065f;
    // Performance: the triplanar blend raised the weights to the fourth
    // power, so an axis that holds a few percent contributes almost
    // nothing - but it still costs a full texture fetch. Only the axes that
    // actually contribute are sampled.
    float3 result = float3(0.0f, 0.0f, 0.0f);
    if (weights.x > 0.02f)
        result += Albedo.Sample(LinearSampler,
                                worldPosition.zy * scale).rgb * weights.x;
    if (weights.y > 0.02f)
        result += Albedo.Sample(LinearSampler,
                                worldPosition.xz * scale).rgb * weights.y;
    if (weights.z > 0.02f)
        result += Albedo.Sample(LinearSampler,
                                worldPosition.xy * scale).rgb * weights.z;
    return result;
}

float TerrainDetail(float2 worldXZ, float midFade, float fineFade)
{
    // Performance: the two FBM evaluations used five octaves each (40 hash
    // evaluations). The coarse and medium layers only modulate albedo, so
    // two octaves are indistinguishable there and cost 40% less, and the
    // medium and fine layers are faded out with distance because their
    // features fall below a pixel on the horizon.
    const float coarse = Fbm2Coarse(worldXZ * 0.075f);
    float medium = 0.5f;
    float fine = 0.5f;
    if (midFade > 0.001f)
    {
        medium = lerp(0.5f,
                      Fbm2Coarse(worldXZ * 0.42f + float2(13.7f, -8.4f)),
                      midFade);
    }
    if (fineFade > 0.001f)
    {
        fine = lerp(0.5f,
                    ValueNoise(worldXZ * 3.8f + float2(-5.9f, 17.3f)),
                    fineFade);
    }
    return coarse * 0.48f + medium * 0.34f + fine * 0.18f;
}

float GrassCarpetBladeMask(float2 worldXZ)
{
    const float2 grid = worldXZ * 6.0f;
    const float2 cell = floor(grid);
    const float2 local = frac(grid) - 0.5f;
    const float seedX = Hash21(cell + float2(13.7f, 4.1f));
    const float seedZ = Hash21(cell + float2(-8.3f, 21.9f));
    const float widthX = 0.035f + Hash21(cell + 5.2f) * 0.025f;
    const float widthZ = widthX * 0.88f;
    const float taperX = 1.0f - 0.65f * saturate(abs(local.x) * 2.0f);
    const float taperZ = 1.0f - 0.65f * saturate(abs(local.y) * 2.0f);
    const float bladeX =
        (1.0f - smoothstep(widthX * taperX,
                           widthX * taperX + 0.035f,
                           abs(local.y - (seedX - 0.5f) * 0.24f))) *
        (1.0f - smoothstep(0.42f, 0.52f, abs(local.x)));
    const float bladeZ =
        (1.0f - smoothstep(widthZ * taperZ,
                           widthZ * taperZ + 0.035f,
                           abs(local.x - (seedZ - 0.5f) * 0.24f))) *
        (1.0f - smoothstep(0.42f, 0.52f, abs(local.y)));
    return max(bladeX, bladeZ);
}

float TerrainTrailMask(float2 worldXZ)
{
    // Performance: the domain warp used two value-noise evaluations (eight
    // hashes). A single cheap hash-driven warp gives the same broken-up
    // trail shape at half the cost.
    const float2 warp = float2(
        Hash21(floor(worldXZ * 0.035f) + float2(4.7f, 0.0f)),
        Hash21(floor(worldXZ * 0.035f) + float2(0.0f, 19.3f))) - 0.5f;
    const float2 trailUV = (worldXZ + warp * 3.0f) * 0.052f;
    const float broad = ValueNoise(trailUV);
    const float breakup = ValueNoise(trailUV * 3.1f + 8.6f);
    const float ridge = abs(broad - 0.5f);
    const float trail = 1.0f - smoothstep(
        0.018f + breakup * 0.022f, 0.075f + breakup * 0.045f, ridge);
    return trail * smoothstep(0.20f, 0.72f, breakup);
}

float3 TerrainFastBump(float2 uv, float scale, float strength)
{
    const float2 p = uv * scale;
    // Analytic gradients: one hash set per octave instead of three. The
    // 0.09 factor matches the sampling step of the old finite-difference
    // version so the perturbation amplitude is unchanged.
    const float3 coarse = ValueNoiseD(p * 0.65f + float2(7.3f, -2.1f));
    const float3 fine = ValueNoiseD(p * 2.8f + float2(-11.7f, 5.4f));
    const float2 gradCoarse = coarse.yz * 0.65f;
    const float2 gradFine = fine.yz * 2.8f;
    const float2 grad = -0.09f * (gradCoarse * 2.8f + gradFine * 0.7f);
    return float3(grad.x * strength, 0.0f, grad.y * strength);
}

float3 TerrainTriplanarBump(float3 worldPosition, float3 normal,
                            float scale, float strength)
{
    float3 n2 = abs(normal);
    float3 weights = n2 * n2;
    weights *= weights;
    weights /= max(weights.x + weights.y + weights.z, 1e-4f);

    // Performance: the triplanar projection evaluated all three axes even
    // though the third one usually contributes almost nothing. The two
    // dominant axes are used instead, which is visually indistinguishable
    // and a third cheaper.
    float3 worldBump = float3(0.0f, 0.0f, 0.0f);
    if (weights.x > 0.02f)
    {
        float3 bumpX = TerrainFastBump(worldPosition.zy, scale, strength);
        worldBump += float3(0.0f, bumpX.z, bumpX.x) * weights.x;
    }
    if (weights.y > 0.02f)
    {
        float3 bumpY = TerrainFastBump(worldPosition.xz, scale, strength);
        worldBump += float3(bumpY.x, 0.0f, bumpY.z) * weights.y;
    }
    if (weights.z > 0.02f)
    {
        float3 bumpZ = TerrainFastBump(worldPosition.xy, scale, strength);
        worldBump += float3(bumpZ.x, bumpZ.z, 0.0f) * weights.z;
    }
    return worldBump;
}

float4 PSMain(VSOut input) : SV_TARGET
{
    float3 N = normalize(input.nrm);
    float3 albedo = float3(1.0f, 1.0f, 1.0f);
    float terrainGrassCoverage = 0.0f;  // v22: hoisted for the grass SSS term
    float roughness = 0.8f;
    float specScale = 0.3f;
    float sandCoverage = 0.0f;
    float sandWaterFilm = 0.0f;
    float sandCloseDetail = 0.0f;
    float sandGrainVariation = 0.0f;
    float sandFineGrainFade = 0.0f;
    float sandGrainHash = 0.5f;
    const float3 sandClumpNormal = normalize(float3(
        -input.sandClumpGradient.x, 1.0f,
        -input.sandClumpGradient.y));
    float3 sandMicroNormal = sandClumpNormal;
    const bool terrain = Extra2.w > 0.5f;
    const bool foliage = Extra2.z > 0.5f && Extra2.w < 0.5f;
    const bool particle = Extra3.z > 0.5f && Extra2.w < 0.5f;
    if (terrain)
    {
        // Distance to the camera. Used by the detail LOD below and by the
        // grass / sand detail fades further down, so it is computed once.
        const float cameraDistance = length(CameraPos.xyz - input.wpos);

        // Detail LOD.
        //
        // Performance: the fine noise layers used to be evaluated for every
        // terrain pixel, including the thousands of distant ones where a
        // single texel covers metres of ground. They are faded out with
        // distance instead, which removes both their cost and the shimmering
        // they produced. This is the standard technique used to keep a
        // close-up surface detailed without paying for it on the horizon.
        const float microNormalFade =
            1.0f - smoothstep(35.0f, 90.0f, cameraDistance);
        const float midDetailFade =
            1.0f - smoothstep(60.0f, 160.0f, cameraDistance);
        const float fineDetailFade =
            1.0f - smoothstep(18.0f, 45.0f, cameraDistance);

        const float2 terrainUV = input.wpos.xz * 0.055f;
        float4 terrainSample = Albedo.Sample(LinearSampler, terrainUV);
        const float4 materialPaint = TerrainPaintMap.Sample(
            LinearSampler,
            saturate(input.wpos.xz /
                     float2(Extra2.x, max(Extra3.z, 1.0f)) + 0.5f));
        const float3 paintWeights = max(materialPaint.rgb, 0.0f);
        const float weightSum = max(paintWeights.x + paintWeights.y +
                                    paintWeights.z, 1e-4f);
        const float3 normalizedWeights = paintWeights / weightSum;
        const float paintCoverage = saturate(materialPaint.a);
        float3 grassTex = terrainSample.rgb;
        const float terrainDetail =
            TerrainDetail(input.wpos.xz, midDetailFade, fineDetailFade);
        // The neutral value of the noise functions is 0.5, so fading towards
        // it keeps the average brightness unchanged.
        float fineDetail = 0.5f;
        float soilMidDetail = 0.5f;
        float soilFineDetail = 0.5f;
        float soilGrain = 0.5f;
        if (midDetailFade > 0.001f)
        {
            fineDetail = lerp(0.5f, ValueNoise(
                input.wpos.xz * 16.7f + float2(31.3f, -12.8f)),
                midDetailFade);
            soilMidDetail = lerp(0.5f, ValueNoise(
                input.wpos.xz * 12.5f + float2(-17.2f, 4.9f)),
                midDetailFade);
        }
        if (fineDetailFade > 0.001f)
        {
            soilFineDetail = lerp(0.5f, ValueNoise(
                input.wpos.xz * 46.0f + float2(8.1f, 23.7f)),
                fineDetailFade);
            soilGrain = lerp(0.5f,
                Hash21(floor(input.wpos.xz * 115.0f)), fineDetailFade);
        }
        float slope = saturate(1.0f - N.y);
        float rockMask = smoothstep(0.30f, 0.70f, slope);

        float3 soilReflectance = clamp(
            input.col.rgb * float3(0.32f, 0.38f, 0.28f),  // more natural grass tint (less saturated)
            float3(0.035f, 0.035f, 0.035f),
            float3(0.20f, 0.20f, 0.20f));
        float textureValue = dot(grassTex, float3(0.2126f, 0.7152f, 0.0722f));
        const float textureVariation =
            0.82f + textureValue * 0.48f + (terrainDetail - 0.5f) * 0.34f;
        const float dirtTrail = TerrainTrailMask(input.wpos.xz) *
            (1.0f - rockMask) * (1.0f - paintCoverage * 0.85f);
        const float3 loamAlbedo = float3(0.125f, 0.078f, 0.043f) *
            (0.78f + terrainDetail * 0.42f);
        albedo = lerp(soilReflectance * textureVariation,
                      loamAlbedo, dirtTrail * 0.76f);
        albedo *= 0.86f + fineDetail * 0.13f +
                  soilMidDetail * 0.09f + soilFineDetail * 0.05f +
                  (soilGrain - 0.5f) * 0.035f;
        if (rockMask > 0.02f)
        {
            float3 cliffSample = SampleCliffAlbedo(input.wpos, N);
            float3 triWeights = pow(abs(N), 4.0f);
            triWeights /= max(triWeights.x + triWeights.y + triWeights.z, 1e-4f);
            // v22r: boulder look — three noise scales: coarse strata,
            // mid fracture veins, and fine grain, so rocks read as solid
            // boulders rather than a flat grey slope.
            float rockCoarse = 0.0f;
            float rockFracture = 0.0f;
            float rockGrain = 0.0f;
            if (triWeights.x > 0.02f)
            {
                rockCoarse += ValueNoise(
                    input.wpos.zy * 0.22f + float2(4.1f, 8.7f)) * triWeights.x;
                rockFracture += ValueNoise(
                    input.wpos.zy * 1.65f + float2(21.7f, -3.4f)) * triWeights.x;
                rockGrain += ValueNoise(
                    input.wpos.zy * 6.5f + float2(-13.1f, 5.7f)) * triWeights.x;
            }
            if (triWeights.y > 0.02f)
            {
                rockCoarse += ValueNoise(
                    input.wpos.xz * 0.22f + float2(-7.3f, 2.9f)) * triWeights.y;
                rockFracture += ValueNoise(
                    input.wpos.xz * 1.65f + float2(-9.8f, 16.1f)) * triWeights.y;
                rockGrain += ValueNoise(
                    input.wpos.xz * 6.5f + float2(8.9f, -4.2f)) * triWeights.y;
            }
            if (triWeights.z > 0.02f)
            {
                rockCoarse += ValueNoise(
                    input.wpos.xy * 0.22f + float2(13.5f, -6.2f)) * triWeights.z;
                rockFracture += ValueNoise(
                    input.wpos.xy * 1.65f + float2(6.4f, 27.3f)) * triWeights.z;
                rockGrain += ValueNoise(
                    input.wpos.xy * 6.5f + float2(-5.3f, 11.8f)) * triWeights.z;
            }
            const float fractureEdge =
                1.0f - smoothstep(0.025f, 0.12f, abs(rockFracture - 0.5f));
            const float cliffDetail =
                saturate(dot(cliffSample, float3(0.2126f, 0.7152f, 0.0722f)) *
                         1.5f + rockCoarse * 0.42f + rockGrain * 0.18f);
            // Warm granite palette: dark base to sun-lit top, with fracture
            // veins darkening the creases.
            float3 cliffAlbedo = lerp(float3(0.055f, 0.052f, 0.048f),
                                      float3(0.24f, 0.22f, 0.19f), cliffDetail);
            cliffAlbedo *= 1.0f - fractureEdge * 0.30f;
            // Slight warm tint on sun-facing rock.
            cliffAlbedo *= float3(1.06f, 1.0f, 0.92f);
            albedo = lerp(albedo, cliffAlbedo, rockMask * 0.88f);
        }
        albedo = min(albedo * (0.86f + terrainDetail * 0.28f),
                     float3(0.22f, 0.22f, 0.22f));

        float2 detailUV = input.wpos.xz * 0.85f;
        N = normalize(N + ProceduralBumpD(detailUV, 1.0f,
                                          (0.65f + rockMask * 0.8f) *
                                          microNormalFade));
        N = normalize(N + float3(
            (soilMidDetail - soilFineDetail) * 0.12f, 0.0f,
            (soilFineDetail - fineDetail) * 0.12f) *
            min(midDetailFade, fineDetailFade));
        if (rockMask > 0.02f)
            N = normalize(N + TerrainTriplanarBump(
                input.wpos, N, 0.42f, 0.62f) * rockMask);
        roughness = lerp(0.92f, 0.82f, rockMask);
        roughness = lerp(roughness, 0.86f, dirtTrail * 0.76f);
        specScale = lerp(0.12f, 0.32f, rockMask);
        specScale = lerp(specScale, 0.18f, dirtTrail * 0.76f);

        // Performance: the painted surface colour, its roughness and its
        // micro-normal are only used when the paint map actually covers the
        // pixel. On unpainted terrain - the common case - three noise
        // evaluations and a whole noise field were computed and then thrown
        // away by the blend factor.
        if (paintCoverage > 0.001f)
        {
            const float grassNoise =
                0.88f + ValueNoise(input.wpos.xz * 2.1f) * 0.24f;
            const float rockNoise =
                0.88f + ValueNoise(input.wpos.xz * 1.35f + 6.7f) * 0.24f;
            const float sandNoise =
                0.86f + ValueNoise(input.wpos.xz * 7.5f) * 0.28f;
            const float3 paintedAlbedo =
                float3(0.045f, 0.105f, 0.032f) * grassNoise * normalizedWeights.x +
                float3(0.115f, 0.105f, 0.090f) * rockNoise * normalizedWeights.y +
                float3(0.185f, 0.151f, 0.098f) * sandNoise * normalizedWeights.z;
            albedo = lerp(albedo, paintedAlbedo, paintCoverage);
            const float paintedRoughness =
                0.91f * normalizedWeights.x + 0.78f * normalizedWeights.y +
                0.84f * normalizedWeights.z;
            roughness = lerp(roughness, paintedRoughness, paintCoverage);
            const float paintDetail =
                normalizedWeights.x * 0.38f + normalizedWeights.y * 0.9f +
                normalizedWeights.z * 0.22f;
            N = normalize(N + ProceduralBumpD(input.wpos.xz *
                                               (2.0f + normalizedWeights.y * 3.0f),
                                               1.0f,
                                               paintDetail * paintCoverage));
        }
        const float vertexGrassCoverage = saturate(
            (input.col.g - max(input.col.r, input.col.b)) * 5.0f);
        const float grassCoverage = max(
            normalizedWeights.x * paintCoverage,
            vertexGrassCoverage * (1.0f - paintCoverage));
        terrainGrassCoverage = grassCoverage;  // v22: used by the SSS term
        if (grassCoverage > 0.001f)
        {
            const float grassDetailFade =
                1.0f - smoothstep(18.0f, 45.0f, cameraDistance);
            // Performance: the grass carpet detail is faded out beyond a few
            // tens of metres, so the four noise evaluations behind it are
            // skipped entirely once the fade reaches zero.
            if (grassDetailFade > 0.001f)
            {
                const float bladeMask = GrassCarpetBladeMask(input.wpos.xz);
                const float grassNoise = ValueNoise(
                    input.wpos.xz * 34.0f + float2(7.7f, -13.1f));
                const float grassMicroNoise = ValueNoise(
                    input.wpos.xz * 91.0f + float2(-21.3f, 8.6f));
                const float grassBroadNoise = ValueNoise(
                    input.wpos.xz * 7.4f + float2(16.2f, -5.3f));
                const float grassGrain =
                    Hash21(floor(input.wpos.xz * 145.0f));
                const float bladeTone = lerp(0.78f, 1.18f, bladeMask);
                const float fineTone =
                    0.89f + grassBroadNoise * 0.13f + grassNoise * 0.10f +
                    grassMicroNoise * 0.06f + (grassGrain - 0.5f) * 0.045f;
                const float detailWeight = grassCoverage * grassDetailFade;
                albedo = lerp(albedo, albedo * bladeTone * fineTone,
                              detailWeight);
                N = normalize(N + float3(
                    (grassBroadNoise - grassNoise) * 0.18f +
                        (grassNoise - grassMicroNoise) * 0.12f,
                    0.0f, (bladeMask - grassBroadNoise) * 0.18f +
                        (grassBroadNoise - grassMicroNoise) * 0.12f) *
                        detailWeight);
            }
        }
        sandCoverage = normalizedWeights.z * paintCoverage;
        // v22r: beach band blending — widen the wet band and add a dry/wet
        // gradient so the shoreline reads as a proper tropical beach: bright
        // dry sand above the waterline, dark wet sand in the swash zone, and
        // a thin foam-tide line right at the water's edge.
        if (sandCoverage > 0.001f)
        {
            const float closeDetail = 1.0f - smoothstep(
                10.0f, 20.0f, cameraDistance);
            sandCloseDetail = closeDetail;
            sandFineGrainFade =
                1.0f - smoothstep(0.03f, 0.5f, cameraDistance);
            const float localWaterHeight =
                Extra2.z > 0.5f
                    ? LocalWaveHeight(input.wpos.xz)
                    : 0.0f;
            const float aboveWater =
                input.wpos.y - (Extra2.y + localWaterHeight);
            // Wide wet band (swash zone) plus a sharper tide line.
            const float beachWetness = Extra2.z > 0.5f
                ? 1.0f - smoothstep(-0.15f, 0.55f, aboveWater)
                : 0.0f;
            sandWaterFilm = beachWetness * sandCoverage;
            // Bright dry-sand boost just above the wet band.
            const float drySandBoost = Extra2.z > 0.5f
                ? smoothstep(0.55f, 1.4f, aboveWater)
                : 0.0f;

            if (closeDetail > 0.001f)
            {
                float2 microGradient;
                float microHeight =
                    SandMicroRelief(input.wpos.xz, sandFineGrainFade,
                                    microGradient);
                const float looseClods =
                    saturate(-input.sandHeight / 0.35f);
                microGradient *= 1.0f + looseClods * 0.65f;
                microHeight *= 1.0f + looseClods * 0.45f;
                sandMicroNormal = normalize(float3(
                    -microGradient.x, 1.0f, -microGradient.y));
                if (sandFineGrainFade > 0.001f)
                    sandGrainHash = Hash21(
                        floor(input.wpos.xz * 500.0f) +
                        float2(17.31f, 6.87f));
                sandGrainVariation =
                    clamp(microHeight * 8.0f, -0.16f, 0.16f) *
                    closeDetail +
                    (sandGrainHash - 0.5f) * 0.045f *
                        sandFineGrainFade;
                N = normalize(lerp(
                    N, sandMicroNormal,
                    closeDetail * sandCoverage *
                        (1.0f - sandWaterFilm * 0.9f)));
            }

            const float ridgeLight = saturate(dot(
                sandMicroNormal, normalize(SunDir.xyz)) * 2.5f);
            // v22r: bright tropical dry sand (warm cream) with sun-facing
            // ridge highlight; the drySandBoost variable widens the bright
            // band above the wet zone.
            const float3 drySand = lerp(
                float3(0.22f, 0.18f, 0.13f),
                float3(0.42f, 0.34f, 0.22f), ridgeLight);
            albedo = lerp(albedo, drySand, sandCoverage);
            albedo *= 1.0f + sandGrainVariation * sandCoverage;
            // Brighten the dry band above the swash zone.
            albedo *= 1.0f + drySandBoost * 0.22f * sandCoverage;

            const float cavityAO =
                saturate(input.sandCurvature * 3.0f) *
                sandCoverage * 0.32f +
                saturate(-input.sandHeight / 0.35f) *
                    sandCoverage * 0.18f;
            const float raisedRim =
                saturate(-input.sandCurvature * 3.0f) *
                sandCoverage * 0.075f +
                saturate(input.sandClumpHeight * 14.0f) *
                    sandCoverage * 0.04f;
            const float clumpCavity =
                saturate(-input.sandClumpHeight * 14.0f) *
                sandCoverage * 0.18f;
            albedo *= 1.0f - cavityAO - clumpCavity;
            albedo *= 1.0f + raisedRim;

            albedo = lerp(albedo, float3(0.14f, 0.11f, 0.07f),
                          sandWaterFilm);
            roughness = lerp(roughness, 0.92f, sandCoverage);
            specScale = lerp(specScale, 0.0f, sandCoverage);
            roughness = lerp(roughness, 0.15f, sandWaterFilm);
            specScale = lerp(specScale, 0.52f, sandWaterFilm);
        }
    }
    else if (foliage)
    {
        const float foliageDistance = length(CameraPos.xyz - input.wpos);
        if (input.col.a < 0.85f)
        {
            const float bladeAlpha = Albedo.Sample(
                LinearSampler, input.uv).a;
            clip(bladeAlpha - 0.5f);
            const float2 terrainUV = saturate(
                input.wpos.xz /
                    float2(max(Extra2.x, 1.0f), max(Extra3.z, 1.0f)) +
                0.5f);
            const float groundHeight = HeightMap.SampleLevel(
                LinearSampler, terrainUV, 0.0f).r;
            const float3 groundWeights = max(
                TerrainPaintMap.SampleLevel(
                    LinearSampler, terrainUV, 0.0f).rgb, 0.0f);
            const float weightSum = max(
                groundWeights.x + groundWeights.y + groundWeights.z, 1e-4f);
            const float grassWeight = groundWeights.x / weightSum;
            const float sandWeight = groundWeights.z / weightSum;
            if (groundHeight <= Extra2.y + 0.35f ||
                sandWeight > 0.25f || grassWeight <= 0.3f)
                clip(-1.0f);
        }
        else if (input.col.a < 0.96f)
        {
            const float2 shrubUV = input.uv * 2.0f - 1.0f;
            const float edgeNoise = ValueNoise(
                input.uv * 13.0f + input.wpos.xz * 0.07f);
            const float shrubAlpha = 1.0f - length(shrubUV) +
                                     (edgeNoise - 0.5f) * 0.24f;
            clip(shrubAlpha - 0.08f);
        }
        if (input.col.a > 0.68f && input.col.a < 0.96f)
        {
            const float densityFade =
                1.0f - smoothstep(14.0f, 18.0f, foliageDistance);
            const float bladeThreshold =
                Hash21(floor(input.col.rb * 127.0f));
            clip(densityFade - bladeThreshold);
            clip(18.0f - foliageDistance);
        }
        const float2 localFoliageUV = input.col.a < 0.85f
            ? frac(input.uv * 8.0f)
            : input.uv;
        float rootAO = lerp(
            0.48f, 1.0f, smoothstep(0.0f, 0.38f, localFoliageUV.y));
        if (input.col.a < 0.5f)
        {
            float2 barkUV = input.uv * float2(5.0f, 22.0f);
            float barkGrain = Fbm2(barkUV);
            albedo = input.col.rgb * Tint.rgb * (0.30f + barkGrain * 0.18f);
            N = normalize(N + ProceduralBump(barkUV, 1.0f, 0.45f));
            roughness = 0.82f;
            specScale = 0.16f;
        }
        else
        {
            albedo = min(input.col.rgb * Tint.rgb * 0.48f * rootAO,
                         float3(0.22f, 0.22f, 0.22f));
            const float warmTip = smoothstep(0.62f, 1.0f, localFoliageUV.y);
            albedo *= lerp(1.0f, float3(1.18f, 1.08f, 0.82f),
                          warmTip * 0.28f);
            const float vein = 1.0f - smoothstep(
                0.0f, 0.16f, abs(localFoliageUV.x - 0.5f));
            albedo *= lerp(0.92f, 1.08f, vein);
            roughness = clamp(Extra.y, 0.25f, 1.0f);
            specScale = 0.38f;
        }
    }
    else
    {
        float2 uv = input.uv * max(Extra.x, 0.001f);
        float3 tex = Albedo.Sample(LinearSampler, uv).rgb;
        albedo = tex * Tint.rgb * input.col.rgb;
        if (particle)
        {
            roughness = 1.0f;
            specScale = 0.025f;
        }
        else
        {
            float3 bump = ProceduralBump(uv, 20.0f, 0.30f);
            N = normalize(N + bump);
            roughness = clamp(Extra.y, 0.05f, 1.0f);
            specScale = 0.55f;
        }
    }

    // v22: wetness is the max of the shoreline water film (water exists ->
    // wet band around the waterline) and the rain wetness (storm cloud
    // coverage is the shader-visible weather proxy; WeatherSystem.wetness is
    // not wired into FrameCB). Sand keeps its own film via sandWaterFilm.
    float wetness = SkyParams.z > 0.5f
                        ? 1.0f - smoothstep(0.0f, 0.4f,
                                            abs(input.wpos.y - FogParams.x))
                        : 0.0f;
    wetness = max(wetness, WeatherWetness01(SkyParams.w));
    wetness *= 1.0f - step(0.001f, sandCoverage);
    albedo *= lerp(1.0f, 0.68f, wetness);
    roughness = lerp(roughness, 0.18f, wetness);
    specScale = lerp(specScale, 0.82f, wetness);

    float3 L = normalize(SunDir.xyz);
    float3 V = normalize(CameraPos.xyz - input.wpos);
    float3 H = normalize(L + V);
    float NdotL = saturate(dot(N, L));
    float NdotV = saturate(dot(N, V));
    float NdotH = saturate(dot(N, H));
    float shadow = SampleShadow(input.wpos, N);
    if (terrain)
        shadow *= SampleCloudShadow(input.wpos);

    // Hemisphere ambient: cool sky above, warm ground bounce below.
    float3 ambient = HemisphereAmbient(N, Ambient.rgb);
    // Terrain and foliage share this shader; keep them at full sun strength
    // (they used to be dimmed to 18%, which is why the ground read so dark).
    float terrainOrFoliageLightScale = 0.85f;
    float3 surfaceSunColor = SunColor.rgb * terrainOrFoliageLightScale;
    const float microSunVisibility =
        saturate(dot(sandMicroNormal, L) * 1.4f);
    const float sandMicroShadow = terrain && sandCoverage > 0.001f
        ? lerp(1.0f, microSunVisibility, sandCloseDetail)
        : 1.0f;

    // GGX PBR specular for terrain - much more realistic than Blinn-Phong
    float a = max(roughness * roughness, 0.001f);
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    float D = a2 / max(3.14159265f * d * d, 1e-5f);
    float k = a * 0.5f;
    float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                (NdotV / (NdotV * (1.0f - k) + k));
    float fresnel = 0.04f + 0.96f * pow(1.0f - saturate(dot(H, V)), 5.0f);
    float spec = D * vis * fresnel * NdotL * shadow;

    // Energy-conserving diffuse (Burley/Gotanda style)
    float fd90 = 0.5f + 2.0f * roughness * NdotH * NdotH;
    float diffuseFresnel = 1.0f + (fd90 - 1.0f) * pow(1.0f - NdotL, 5.0f);
    diffuseFresnel *= 1.0f + (fd90 - 1.0f) * pow(1.0f - NdotV, 5.0f);
    float3 diffuseBRDF = albedo / 3.14159265f * diffuseFresnel;

    float3 color = diffuseBRDF *
        (surfaceSunColor * NdotL * shadow *
             lerp(1.0f, sandMicroShadow, sandCoverage) +
         ambient);
    color += surfaceSunColor * spec * specScale;
    color += Ambient.rgb * sandWaterFilm * fresnel * 0.35f;
    if (sandCoverage > 0.001f)
    {
        const float grainFacet = smoothstep(
            0.996f, 0.9999f, sandGrainHash);
        const float sunGlint =
            pow(saturate(dot(reflect(-L, N), V)), 128.0f) *
            NdotL * shadow * grainFacet * sandCoverage *
            sandCloseDetail * sandFineGrainFade * 0.08f;
        color += SunColor.rgb * sunGlint;
    }
    if (foliage)
    {
        float backlit = saturate(dot(-N, L));
        float translucency = backlit * (0.22f + 0.34f * saturate(input.uv.y));
        color += albedo * surfaceSunColor * translucency * shadow;
    }
    // v22r: SSS on the grass carpet - backlit blades glow warm green-gold
    // toward the sun, which is what makes lawns read as lush vegetation and
    // not as green paint. Two lobes: a broad wrap term plus a tighter
    // backlight lobe, gated by the grass coverage and the sun shadow. The
    // colour is a warm sun-lit green-gold so sunlit lawns bloom.
    if (terrain && terrainGrassCoverage > 0.001f)
    {
        const float backlit = saturate(dot(-V, L));
        const float wrap = saturate((dot(N, L) + 0.7f) / 1.7f);
        color += albedo * surfaceSunColor *
                 float3(1.0f, 0.95f, 0.55f) *
                 (pow(backlit, 2.0f) * 0.22f +
                  pow(backlit, 6.0f) * 0.12f +
                  wrap * backlit * 0.10f) *
                 terrainGrassCoverage * shadow;
    }

    // Shadows never go fully black: faint skylight leaks into occlusion.
    color += albedo * ambient * (1.0f - shadow) * 0.25f;

    color = ApplyFog(color, input.wpos, N);

    // Underwater absorption: everything below the surface picks up a teal
    // cast that deepens with distance from the camera.
    if (SkyParams.y > 0.5f)
    {
        float distToCam = length(CameraPos.xyz - input.wpos);
        float absorb = 1.0f - exp(-distToCam * 0.055f);
        float3 deepTint = float3(0.010f, 0.095f, 0.130f);
        color = lerp(color * float3(0.72f, 0.98f, 1.05f), deepTint,
                     saturate(absorb) * 0.92f);
    }

    float alpha = particle ? saturate(Tint.a * input.col.a)
                           : saturate(Tint.a);
    if (particle && Extra3.x > 0.5f)
    {
        const float radialDistance = length((input.uv - 0.5f) * 2.0f);
        alpha *= 1.0f - smoothstep(0.35f, 0.98f, radialDistance);
    }
    // The scene target is linear HDR; the tonemap happens once, in the
    // post-processing composite.
    return float4(color, alpha);
}
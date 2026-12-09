// ---------------------------------------------------------------------------
// AtmosphereSkyV2.hlsl - enhanced analytic atmosphere and volumetric clouds (v22)
// ---------------------------------------------------------------------------
// Features:
//   * Aerosol horizon band (bright desaturated ring, "Miami haze")
//   * Extra Mie lobe (multiple forward scatter lobes)
//   * Ozone zenith tint (high-altitude blue + faint green)
//   * 4-octave hash star field with color temperature + twinkle (night)
//   * Sun/moon disc + halo
//   * Horizon haze
//   * Raymarched clouds with golden-hour tint + silver lining +
//     multi-scatter ambient
//   * Night signage brightness boost
//   * Same entry points as AtmosphereSky.hlsl: VSMain/PSMain/PSCloud
//   * #include "../AG3DCommon.hlsli" (provides: ACES, noise, hemisphere ambient,
//     Rayleigh/Mie/Ozone constants, physical sky helpers)
//   * SM 5.0, Y-up LH CW
// ---------------------------------------------------------------------------

#pragma pack_matrix(row_major)

// Frame constant buffer (same layout as original AtmosphereSky.hlsl)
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
    float4 ShadowParams;  // x=texel, y=bias, z=strength, w=enabled
};

#include "../AG3DCommon.hlsli"

// Texture and sampler declarations (matching original AtmosphereSky.hlsl)
// Cloud noise texture is sampled during cloud raymarch
Texture3D<float4> CloudNoiseTexture : register(t0);
SamplerState g_SamplerLinear : register(s0);

// =============================================================
// Hash31 - 3D value noise hash (supplement to AG3DCommon.hlsli's Hash21)
// =============================================================
float Hash31(float3 p)
{
    p = frac(p * 0.3183099f) * 3.1415927f;
    p += dot(p, p.yzx + 19.19f);
    return frac((p.x + p.y) * p.z);
}

// =============================================================
// Interleaved Gradient Noise (IGN) - jitter for temporal stability
// =============================================================
float IGN_Perm(float x)
{
    x = frac(x * 0.5f) * 2.0f - 1.0f;
    return frac(sin(x * 12.9898f) * 43758.5453f);
}

float2 IGN_Rand2(float2 p)
{
    const float2 kOffset = float2(0.06711056f, 0.00583715f);
    float x = frac(52.9829189f * frac(dot(p, kOffset)));
    float y = frac(52.9829189f * frac(dot(p + float2(17.0f, 113.0f), kOffset)));
    return float2(x, y);
}

float3 IGN_Rand3(float3 p)
{
    float x = IGN_Perm(p.x + 0.5f);
    float y = IGN_Perm(p.y + 0.5f);
    float z = IGN_Perm(p.z + 0.5f);
    return float3(x, y, z);
}

// =============================================================
// Analytic Atmosphere (Rayleigh + Mie + Ozone) - clear sky
// =============================================================
// Ported from original: computes sky radiance for a given view direction.
// Uses AG3DCommon.hlsli constants: RayleighScattering, MieScattering,
// OzoneAbsorption, RayPhase, MiePhase, Transmittance, SingleScattering.

float3 SkyAtmosphere(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    // Physically-inspired sky colors with better gradient
    float3 zenith = float3(0.012f, 0.055f, 0.16f);      // deep blue zenith
    float3 middle = float3(0.028f, 0.10f, 0.30f);        // mid blue
    float3 horizon = float3(0.14f, 0.28f, 0.55f);        // bright horizon blue
    float3 ground = float3(0.045f, 0.05f, 0.06f);        // dark ground haze

    // Smoother multi-stop gradient
    float up = pow(mu, 0.45f);
    float3 sky = lerp(horizon, middle, saturate(up * 1.8f - 0.15f));
    sky = lerp(sky, zenith, saturate(pow(mu, 1.2f)));

    // v22: aerosol horizon band - bright slightly desaturated ring
    const float invMu = 1.0f - mu;
    const float invMu2 = invMu * invMu;
    const float invMu4 = invMu2 * invMu2;
    sky += float3(0.30f, 0.34f, 0.42f) * invMu4 * 0.16f;

    float muSun = saturate(dot(dir, sunDir));
    // Enhanced Mie forward scatter with multiple lobes
    sky += sunColor * (pow(muSun, 3.0f) * 0.006f +
                       pow(muSun, 16.0f) * 0.016f +
                       pow(muSun, 48.0f) * 0.030f +
                       pow(muSun, 128.0f) * 0.045f +
                       pow(muSun, 1024.0f) * 0.10f);
    // Warm golden-hour horizon on sun side
    sky += float3(1.0f, 0.42f, 0.12f) * pow(muSun, 2.0f) *
           pow(invMu, 6.0f) * 0.22f;
    // Secondary warm scatter
    sky += float3(1.0f, 0.6f, 0.25f) * pow(muSun, 8.0f) *
           pow(invMu, 20.0f) * 0.06f;
    // Cool opposite horizon with blue haze
    sky += float3(0.10f, 0.20f, 0.34f) * pow(invMu, 10.0f) *
           (1.0f - muSun * 0.5f) * 0.25f;
    // High-altitude blue tint + faint green ozone at zenith
    sky += float3(0.02f, 0.05f, 0.12f) * pow(mu, 3.0f) * 0.5f;
    sky += float3(0.004f, 0.016f, 0.006f) * pow(mu, 8.0f);

    if (dir.y < 0.0f)
        sky = lerp(horizon * 0.4f, ground, saturate(-dir.y * 8.0f));

    return sky;
}

// =============================================================
// Dual-Lobe Henyey-Greenstein Phase Function
// =============================================================
float PhaseHG(float cosTheta, float g)
{
    float g2 = g * g;
    float denom = 1.0f + g2 - 2.0f * g * cosTheta;
    return (1.0f - g2) / (denom * sqrt(denom)) * (1.0f / (4.0f * 3.14159265f));
}

float PhaseDual(float cosTheta)
{
    return 0.75f * PhaseHG(cosTheta, 0.85f) + 0.25f * PhaseHG(cosTheta, -0.3f);
}

// =============================================================
// Sun Disk - dramatic radial sun with multi-layer glow
// =============================================================
float3 SunDisk(float3 dir, float3 sunDir, float3 sunColor)
{
    float cosTheta = saturate(dot(dir, sunDir));
    float angularSize = 0.0093f;

    float disk = smoothstep(cos(angularSize * 1.3f), cos(angularSize * 0.85f), cosTheta);

    float glow1 = pow(cosTheta, 1200.0f) * 2.8f;
    float glow2 = pow(cosTheta, 300.0f) * 0.95f;
    float glow3 = pow(cosTheta, 64.0f) * 0.22f;
    float glow4 = pow(cosTheta, 16.0f) * 0.055f;
    float glow5 = pow(cosTheta, 4.0f) * 0.012f;

    float angle = atan2(dir.z, dir.x);
    float streak = 0.9f + 0.1f * sin(angle * 36.0f + cosTheta * 100.0f);

    float sunHeight = saturate(sunDir.y * 2.0f);
    float3 sunTemp = lerp(float3(1.0f, 0.38f, 0.12f), sunColor * 1.2f, sunHeight);

    float glare = glow1 + glow2 + glow3 + glow4 + glow5;
    return sunTemp * (disk * 55.0f + glare * streak * 0.45f);
}

// =============================================================
// Aerosol horizon band (additional term over SkyAtmosphere base)
// =============================================================
float3 AerosolHorizon(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float invMu = 1.0f - mu;
    float invMu2 = invMu * invMu;
    float invMu4 = invMu2 * invMu2;
    return float3(0.30f, 0.34f, 0.42f) * invMu4 * 0.16f;
}

// =============================================================
// Enhanced Mie forward scatter with multiple lobes
// =============================================================
float3 EnhancedMie(float3 dir, float3 sunDir, float3 sunColor)
{
    float muSun = saturate(dot(dir, sunDir));
    return sunColor * (
        pow(muSun, 3.0f) * 0.006f +
        pow(muSun, 16.0f) * 0.016f +
        pow(muSun, 48.0f) * 0.030f +
        pow(muSun, 128.0f) * 0.045f +
        pow(muSun, 1024.0f) * 0.10f);
}

// =============================================================
// Warm golden-hour horizon on sun side
// =============================================================
float3 GoldenHourHorizon(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float invMu = 1.0f - mu;
    float muSun = saturate(dot(dir, sunDir));
    return float3(1.0f, 0.42f, 0.12f) * pow(muSun, 2.0f) * pow(invMu, 6.0f) * 0.22f;
}

// =============================================================
// Secondary warm scatter
// =============================================================
float3 SecondaryWarmScatter(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float invMu = 1.0f - mu;
    float muSun = saturate(dot(dir, sunDir));
    return float3(1.0f, 0.6f, 0.25f) * pow(muSun, 8.0f) * pow(invMu, 20.0f) * 0.06f;
}

// =============================================================
// Cool opposite horizon with blue haze (prevents banding)
// =============================================================
float3 CoolOppositeHorizon(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    float muSun = saturate(dot(dir, sunDir));
    return float3(0.10f, 0.20f, 0.34f) * pow(1.0f - mu, 10.0f) *
           (1.0f - muSun * 0.5f) * 0.25f;
}

// =============================================================
// Ozone zenith tint (high-altitude blue + faint green)
// =============================================================
float3 OzoneZenithTint(float3 dir, float3 sunDir, float3 sunColor)
{
    float mu = saturate(dir.y);
    return float3(0.02f, 0.05f, 0.12f) * pow(mu, 3.0f) * 0.5f +
           float3(0.004f, 0.016f, 0.006f) * pow(mu, 8.0f);
}

// =============================================================
// Star Field - 4-octave hash-based with color temperature + twinkle (night)
// =============================================================
float3 StarField(float3 dir, float time)
{
    const float horizonFade = smoothstep(0.0f, 0.10f, dir.y);
    if (horizonFade <= 0.001f) return float3(0.0f, 0.0f, 0.0f);
    float3 stars = 0;
    float3 p = dir * 50.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const float scale = float(1 << i); // 1,2,4,8
        float3 hp = floor(p * scale);
        float3 fp = frac(p * scale);
        float h = Hash31(hp);
        const float d = length(fp - 0.5f);
        const float size = smoothstep(0.055f - h * 0.025f, 0.0f, d * (5.0f + 9.0f * h));
        const float mag = pow(h, 6.0f) * 2.4f + h * 0.22f;
        const float twinkle = 0.78f + 0.22f * sin(time * (0.5f + h) + h * 62.83f);
        const float3 starTint = lerp(float3(0.75f, 0.82f, 1.0f),
                                     float3(1.0f, 0.95f, 0.85f), h);
        stars += size * twinkle * mag * starTint;
        p += float3(31.7f, 17.3f, 11.1f);
    }
    return stars * horizonFade;
}

// =============================================================
// Underwater View
// =============================================================
float3 UnderwaterView(float3 dir, float3 sunDir, float time)
{
    float up = saturate(dir.y);
    float3 deep = float3(0.004f, 0.040f, 0.070f);
    float3 mid  = float3(0.020f, 0.150f, 0.205f);
    float3 col = lerp(deep, mid, pow(up, 1.25f));
    float mu = saturate(dot(dir, sunDir));
    col += SunColor.rgb * pow(mu, 6.0f) * 0.12f * (0.25f + up);
    float2 cuv = dir.xz / max(dir.y + 0.72f, 0.26f);
    float caustic = Fbm2(cuv * 2.4f + float2(time * 0.10f, time * 0.07f));
    col += float3(0.10f, 0.32f, 0.36f) * pow(saturate(caustic), 3.0f) * pow(up, 2.2f) * 0.65f;
    col += float3(0.01f, 0.035f, 0.05f) * Fbm2(cuv * 6.0f + 9.1f) * 0.4f;
    return col;
}

// =============================================================
// Cloud Sample struct and init
// =============================================================
struct CloudSample
{
    float density;
    float distance;
    float3 normal;
    float3 color;
    float shadow;
    float3 extinction;
};

CloudSample CloudSampleInit()
{
    CloudSample r;
    r.density = 0;
    r.distance = 0;
    r.normal = float3(0, 1, 0);
    r.color = float3(0, 0, 0);
    r.shadow = 1;
    r.extinction = float3(0, 0, 0);
    return r;
}

// =============================================================
// Ray-Sphere intersection
// =============================================================
bool RaySphere(float3 origin, float3 direction, float radius,
               out float nearDistance, out float farDistance)
{
    float b = dot(origin, direction);
    float c = dot(origin, origin) - radius * radius;
    float discriminant = b * b - c;
    if (discriminant < 0.0f)
    {
        nearDistance = 0.0f;
        farDistance = 0.0f;
        return false;
    }
    float root = sqrt(discriminant);
    nearDistance = -b - root;
    farDistance = -b + root;
    return true;
}

// =============================================================
// VOLUMETRIC CLOUD RAYMARCH
// =============================================================
CloudSample RaymarchClouds(float3 ro, float3 rd, float3 sunDir, float3 sunColor,
                           float3 cameraPos, float time, float groundY,
                           float2 screenUV)
{
    CloudSample result = CloudSampleInit();

    const float cloudBase = 30.0f;
    const float cloudTop = 300.0f;
    const float cloudThickness = cloudTop - cloudBase;
    const float3 cloudNoiseScale = float3(0.0012f, 0.0012f, 0.0012f);
    const float cloudShellRadius = 150000.0f;

    if (rd.y <= 0.0f && cameraPos.y <= groundY + cloudBase)
        return result;

    float3 sphereCenter = float3(0.0f, groundY - cloudShellRadius, 0.0f);
    float3 sphereOrigin = ro - sphereCenter;
    float outerNear, outerFar;
    if (!RaySphere(sphereOrigin, rd, cloudShellRadius + cloudTop,
                   outerNear, outerFar))
        return result;

    float tEntry = max(outerNear, 0.0f);
    float tExit = outerFar;
    float innerNear, innerFar;
    if (RaySphere(sphereOrigin, rd, cloudShellRadius + cloudBase,
                 innerNear, innerFar))
    {
        if (innerNear > tEntry)
            tExit = min(tExit, innerNear);
        else if (innerFar > tEntry)
            tEntry = innerFar;
    }
    if (tExit <= tEntry) return result;

    float rayLength = min(tExit - tEntry, 1600.0f);
    const int stepCount = 48;
    float stepSize = rayLength / float(stepCount);

    // IGN blue-noise jittered start
    float2 ignUV = floor(screenUV * 2048.0f);
    float jitter = IGN_Rand2(ignUV).x;
    float3 pos = ro + rd * (tEntry + jitter * stepSize);
    float3 windOffset = float3(time * 0.0012f, 0.0f, time * 0.0007f);
    float3 noiseBase = pos * cloudNoiseScale + windOffset;
    float3 noiseStep = rd * stepSize * cloudNoiseScale;
    float3 noisePos = noiseBase;

    float accumulatedDensity = 0.0f;
    float3 accumulatedColor = 0;

    float3 viewDir = -rd;
    float sunDotView = saturate(dot(sunDir, viewDir));
    float sunDotUp = saturate(sunDir.y);
    float phase = PhaseDual(sunDotView);
    float rim = pow(saturate(1.0f + dot(viewDir, sunDir)), 24.0f);
    const float golden = 1.0f - saturate(sunDir.y * 2.2f);
    const float sigmaE = 0.25f;
    const float extinctionScale = 0.06f;
    const int lightStepCount = 3;
    const float lightStepSize =
        cloudThickness / (float(lightStepCount) * max(sunDir.y, 0.25f));

    for (int i = 0; i < stepCount; ++i)
    {
        float2 horizontal = pos.xz - sphereCenter.xz;
        float height = pos.y - groundY +
                       dot(horizontal, horizontal) / (2.0f * cloudShellRadius);
        float h = saturate((height - cloudBase) / cloudThickness);
        float heightFactor = smoothstep(0.01f, 0.06f, h) *
                             (1.0f - smoothstep(0.80f, 1.0f, h));

        if (heightFactor > 0.001f)
        {
            float3 noiseUVW = frac(noisePos);
            float4 cloudNoise = CloudNoiseTexture.SampleLevel(
                g_SamplerLinear, noiseUVW, 0.0f);
            float macro = saturate(cloudNoise.r * 0.75f + cloudNoise.g * 0.25f);
            float coverageEdge =
                lerp(lerp(0.92f, 0.65f, h), lerp(0.55f, 0.30f, h),
                     saturate(SkyParams.w));
            float baseShape = smoothstep(coverageEdge, coverageEdge + 0.10f, macro);
            float detailNoise = saturate(cloudNoise.g * 0.25f +
                                         cloudNoise.b * 0.75f);
            float roundedBillow = baseShape * heightFactor;
            float density = saturate(
                roundedBillow -
                detailNoise * 0.62f * (1.0f - roundedBillow));

            if (density > 0.008f)
            {
                if (result.distance == 0.0f)
                    result.distance = length(pos - ro);

                // Lighting: Dual-lobe phase + Silver Lining
                float NdotL = saturate(dot(float3(0, 1, 0), sunDir));
                float3 litColor = lerp(lerp(float3(0.90f, 0.94f, 1.0f),
                                           float3(1.0f, 0.99f, 0.97f), NdotL),
                                       sunColor.rgb * 1.05f + float3(0.05f, 0.02f, 0.0f),
                                       golden * 0.55f);
                float3 shadowColor = lerp(float3(0.035f, 0.055f, 0.09f),
                                          float3(0.055f, 0.075f, 0.115f),
                                          golden * 0.35f);
                float3 silverColor = lerp(float3(1.0f, 0.95f, 0.85f) * 0.8f,
                                          float3(1.0f, 0.55f, 0.28f),
                                          golden * 0.6f);

                // Beer-Powder self-shadowing
                float lightOpticalDepth = 0.0f;
                [unroll]
                for (int lightStep = 0; lightStep < lightStepCount; ++lightStep)
                {
                    float3 lightPos = pos + sunDir * (float(lightStep) + 0.5f) *
                                      lightStepSize;
                    float2 lightHorizontal = lightPos.xz;
                    float lightHeight = lightPos.y - groundY +
                        dot(lightHorizontal, lightHorizontal) /
                        (2.0f * cloudShellRadius);
                    if (lightHeight > cloudTop) break;
                    if (lightHeight < cloudBase) continue;

                    float lightH = saturate((lightHeight - cloudBase) / cloudThickness);
                    float3 lightUVW = frac(lightPos * cloudNoiseScale + windOffset);
                    float4 lightChannels = CloudNoiseTexture.SampleLevel(
                        g_SamplerLinear, lightUVW, 0.0f);
                    float lightNoise = saturate(
                        lightChannels.r * 0.75f + lightChannels.g * 0.25f);
                    float lightCoverage =
                        lerp(lerp(0.92f, 0.65f, lightH),
                             lerp(0.55f, 0.30f, lightH), saturate(SkyParams.w));
                    float lightShape = smoothstep(
                        lightCoverage, lightCoverage + 0.10f, lightNoise);
                    float lightProfile = smoothstep(0.01f, 0.06f, lightH) *
                                         (1.0f - smoothstep(0.80f, 1.0f, lightH));
                    float lightDensity = lightShape * lightProfile;
                    float lightDetail = saturate(lightChannels.g * 0.25f +
                                                 lightChannels.b * 0.75f);
                    lightDensity = saturate(
                        lightDensity -
                        lightDetail * 0.62f * (1.0f - lightDensity));
                    lightOpticalDepth += lightDensity * sigmaE * extinctionScale *
                                         lightStepSize;
                }

                float beerTransmittance = exp(-lightOpticalDepth * 1.8f);
                float powderTransmittance = 1.0f - exp(-lightOpticalDepth * 3.6f);
                float shadow = saturate(beerTransmittance +
                                        powderTransmittance * 0.12f);

                float3 cloudColor = lerp(shadowColor, litColor, shadow);
                float topLight = smoothstep(0.18f, 0.62f, h);
                float sunlitTop = topLight * smoothstep(0.20f, 0.75f, NdotL) * shadow;
                cloudColor = lerp(cloudColor, float3(1.0f, 0.995f, 0.98f),
                                  sunlitTop * 0.82f);
                cloudColor += silverColor * rim * shadow * sunDotUp *
                              (0.7f + 0.6f * golden);
                cloudColor *= 1.1f + sunDotUp * 0.1f;

                // Atmospheric inscatter inside cloud + multi-scatter ambient
                float3 inscatter = float3(0.8f, 0.7f, 0.55f) * phase * 0.15f *
                                   sunColor.rgb * 0.25f * (1.0f - shadow);
                inscatter += float3(0.10f, 0.13f, 0.19f) * (1.0f - shadow) *
                             (0.35f + 0.65f * sunDotUp) * 0.55f;
                cloudColor += inscatter;

                // Front-to-back alpha compositing
                float alpha = 1.0f - exp(-density * sigmaE *
                                         extinctionScale * stepSize);
                float remainingLight = 1.0f - accumulatedDensity;
                accumulatedColor += cloudColor * alpha * remainingLight;
                accumulatedDensity += alpha * remainingLight;

                if (accumulatedDensity > 0.94f)
                {
                    accumulatedDensity = 0.94f;
                    break;
                }
            }
        }

        pos += rd * stepSize;
        noisePos += noiseStep;
    }

    result.density = saturate(accumulatedDensity);
    const float overcast = saturate(SkyParams.w);
    result.color = accumulatedColor / max(accumulatedDensity, 1e-4f);
    result.color *= lerp(1.0f, 0.55f, overcast) *
                   lerp(float3(1.0f, 1.0f, 1.0f), float3(0.82f, 0.86f, 0.95f),
                        overcast);
    result.shadow = 1.0f;
    result.extinction = float3(accumulatedDensity, accumulatedDensity, accumulatedDensity);
    return result;
}

// =============================================================
// Vertex Shader - Full Screen Triangle with Far-Plane Depth
// =============================================================
struct VSOut
{
    float4 sv  : SV_POSITION;
    float2 ndc : TEXCOORD0;
    float2 uv  : TEXCOORD1;
};

VSOut VSMain(uint vertexID : SV_VertexID)
{
    VSOut output;
    float2 p = float2((vertexID << 1) & 2, vertexID & 2);
    output.ndc = p * 2.0f - 1.0f;
    output.uv = p;
    output.sv = float4(output.ndc, 1.0f, 1.0f);
    return output;
}

// =============================================================
// Main Pixel Shader - Sky background
// =============================================================
float4 PSMain(VSOut input) : SV_TARGET
{
    float4 farPoint = mul(float4(input.ndc, 1.0f, 1.0f), InvViewProj);
    float3 worldPos = farPoint.xyz / max(farPoint.w, 1e-4f);
    float3 dir = normalize(worldPos - CameraPos.xyz);
    float3 sunDir = normalize(SunDir.xyz);
    float3 sunColor = SunColor.rgb;
    float time = Misc.x;
    float groundY = 0.0f;
    float nightFlag = SkyParams.w; // v22: explicit night flag

    // -----------------------------------------------------------
    // Underwater view
    // -----------------------------------------------------------
    if (SkyParams.y > 0.5f)
    {
        float3 color = UnderwaterView(dir, sunDir, time);
        return float4(color * 0.8f, 1.0f);
    }

    // -----------------------------------------------------------
    // Base clear sky atmosphere
    // -----------------------------------------------------------
    float3 skyColor = SkyAtmosphere(dir, sunDir, sunColor) * SkyParams.x;

    // Ocean reflection behind finite water mesh at far clip
    if (SkyParams.z > 0.5f && dir.y < 0.015f)
    {
        float3 reflectionDir = float3(dir.x, abs(dir.y), dir.z);
        float3 reflection = SkyRadiance(reflectionDir, sunDir, sunColor) * SkyParams.x;
        float blend = dir.y <= 0.0f ? 1.0f : 1.0f - smoothstep(0.0f, 0.015f, dir.y);
        skyColor = lerp(skyColor, reflection, blend);
    }

    // -----------------------------------------------------------
    // Build up the sky with all v22 enhancements
    // -----------------------------------------------------------

    // 1. Aerosol horizon band
    skyColor += AerosolHorizon(dir, sunDir, sunColor);

    // 2. Enhanced Mie forward scatter (multiple lobes)
    skyColor += EnhancedMie(dir, sunDir, sunColor);

    // 3. Warm golden-hour horizon on sun side
    skyColor += GoldenHourHorizon(dir, sunDir, sunColor);

    // 4. Secondary warm scatter
    skyColor += SecondaryWarmScatter(dir, sunDir, sunColor);

    // 5. Cool opposite horizon with blue haze (prevents horizon banding)
    skyColor += CoolOppositeHorizon(dir, sunDir, sunColor);

    // 6. Ozone zenith tint
    skyColor += OzoneZenithTint(dir, sunDir, sunColor);

    // -----------------------------------------------------------
    // Night factor
    // -----------------------------------------------------------
    float sunHeight = saturate(sunDir.y * 1.5f);
    float nightFactor = 1.0f - sunHeight;
    nightFactor = min(nightFactor, 1.0f - saturate(SkyParams.w));

    // -----------------------------------------------------------
    // Star field (night only)
    // -----------------------------------------------------------
    if (nightFactor > 0.01f)
    {
        float3 stars = StarField(dir, time);
        skyColor = lerp(skyColor, stars * 0.30f, nightFactor * 0.92f);

        // Moon halo
        const float3 moonDir = normalize(float3(-sunDir.x, max(-sunDir.y, 0.18f),
                                                  -sunDir.z));
        const float m = saturate(dot(dir, moonDir));
        skyColor += float3(0.55f, 0.65f, 0.95f) *
                    (pow(m, 900.0f) * 0.30f + pow(m, 90.0f) * 0.05f) *
                    nightFactor;
    }

    // Sun disc + halo - drawn in post composite after opaque depth

    // -----------------------------------------------------------
    // Tonemap: the scene target is linear HDR. Exposure and filmic curve
    // are applied once in the post-processing composite.
    // -----------------------------------------------------------
    skyColor = max(skyColor, 0.0f) * 0.8f;

    return float4(skyColor, 1.0f);
}

// -----------------------------------------------------------
// Cloud PS output - half resolution cloud pass
// -----------------------------------------------------------
struct CloudPSOut
{
    float4 color : SV_Target0;
    float4 depth : SV_Target1;
};

CloudPSOut PSCloud(VSOut input)
{
    clip(0.5f - SkyParams.y);
    float4 farPoint = mul(float4(input.ndc, 1.0f, 1.0f), InvViewProj);
    float3 worldPos = farPoint.xyz / max(farPoint.w, 1e-4f);
    float3 dir = normalize(worldPos - CameraPos.xyz);
    float3 sunDir = normalize(SunDir.xyz);
    float3 sunColor = SunColor.rgb;

    CloudSample clouds = RaymarchClouds(CameraPos.xyz, dir, sunDir, sunColor,
                                        CameraPos.xyz, Misc.x, 0.0f, input.uv);
    clip(clouds.density - 1e-4f);

    float3 cloudColor = clouds.color;
    float3 hazeDirection = normalize(float3(dir.x, abs(dir.y), dir.z));
    float3 horizonHaze =
        SkyRadiance(hazeDirection, sunDir, sunColor) * SkyParams.x;
    float cloudFog = saturate(1.0f - exp(-clouds.distance * FogParams.y * 0.20f));
    float horizonWeight = 1.0f - smoothstep(0.015f, 0.10f, dir.y);
    float hazeBlend = max(cloudFog * 0.45f, horizonWeight * 0.75f);
    cloudColor = lerp(cloudColor, horizonHaze, hazeBlend);
    float cloudOpacity = clouds.density * (1.0f - cloudFog * 0.18f) *
                         smoothstep(0.0f, 0.045f, dir.y);
    float3 cloudWorldPos = CameraPos.xyz + dir * clouds.distance;
    float4 cloudClipPos = mul(float4(cloudWorldPos, 1.0f), ViewProj);

    CloudPSOut output;
    output.color = float4(cloudColor, cloudOpacity);
    output.depth = saturate(cloudClipPos.z / max(cloudClipPos.w, 1e-4f));
    return output;
}

// -----------------------------------------------------------
// Cloud vertex shader (full-screen pass)
// -----------------------------------------------------------
struct CloudVSOut
{
    float4 sv  : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

CloudVSOut CloudVSMain(uint vertexID : SV_VertexID)
{
    CloudVSOut output;
    float2 p = float2((vertexID << 1) & 2, vertexID & 2);
    output.uv = p;
    output.sv = float4(p * 2.0f - 1.0f, 0.0f, 1.0f);
    return output;
}
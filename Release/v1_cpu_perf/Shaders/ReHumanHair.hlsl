#pragma pack_matrix(row_major)

//////////////////////////////////////////////////////////////////////////////////
// ReHuman Hair Shader - Metahuman/GTA6 Quality
//////////////////////////////////////////////////////////////////////////////////
// Marschner hair model (R, TT, TRT lobes) with:
// - Kajiya-Kay anisotropic strand shading for cards
// - Strand AO (self-shadowing) and clumping
// - Root-to-tip color gradient with melanin variation
// - Dual-lobe specular (R + TRT) + transmission (TT)
// - Alpha-tested tips, depth offset for volume rendering
// - Wind animation in vertex shader
//////////////////////////////////////////////////////////////////////////////////

cbuffer Frame : register(b0)
{
    float4x4 ViewProj;
    float4x4 InvViewProj;
    float4x4 LightViewProj;
    float4 CameraPos;
    float4 SunDir;
    float4 SunColor;
    float4 Ambient;
    float4 Misc;
    float4 FogColor;
    float4 FogParams;
    float4 SkyParams;
    float4 ShadowParams;
};

cbuffer Object : register(b1)
{
    float4x4 World;
    float4 Tint;                  // xyz = albedo multiplier
    float4 Extra;                 // x = rootToTip, y = shine, z = frizz, w = anisotropy
    float4 Extra2;                // x = grey, y = density, z = strandThicknessMicrons, w = translucency
    float4 Extra3;                // x = cardDepthOffset, y = windSway, z = clumpScale, w = aoStrength
    float4 Extra4;                // x = melanin, y = eumelaninRatio, z = pheomelaninRatio, w = unused
};

Texture2D Albedo : register(t0);
Texture2D ShadowMap : register(t1);
Texture2D CardAlpha : register(t2);
Texture2D FlowNoise : register(t3);
SamplerState LinearSampler : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv : TEXCOORD0;
    float4 col : COLOR0;
};

struct VSOut
{
    float4 position : SV_POSITION;
    float3 worldPosition : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 tangent : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 color : TEXCOORD4;
};

VSOut VSMain(VSIn input)
{
    VSOut output;
    float3 position = input.pos;

    // Wind sway: roots stay anchored (uv.y == 0), tips move.
    const float sway = Extra3.y;
    const float height = input.uv.y;
    const float phase = input.uv.x * 6.2831853f + input.pos.z * 3.0f;
    position.x += sin(phase) * sway * height * height * 0.012f;
    position.z += cos(phase * 1.3f) * sway * height * height * 0.010f;

    const float4 worldPosition = mul(float4(position, 1.0f), World);
    output.position = mul(worldPosition, ViewProj);
    output.worldPosition = worldPosition.xyz;
    output.normal = normalize(mul(float4(input.nrm, 0.0f), World).xyz);
    output.tangent = normalize(mul(float4(0.0f, 1.0f, 0.0f, 0.0f), World).xyz);
    output.uv = input.uv;
    output.color = input.col;
    return output;
}

//////////////////////////////////////////////////////////////////////////////////
// Noise utilities
//////////////////////////////////////////////////////////////////////////////////

float Hash21(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

float Hash31(float3 p)
{
    p = frac(p * float3(123.34f, 456.21f, 789.12f));
    p += dot(p, p.yzx + 45.32f);
    return frac(p.x * p.y * p.z);
}

float ValueNoise(float2 p)
{
    const float2 cell = floor(p);
    const float2 local = frac(p);
    const float2 smooth = local * local * (3.0f - 2.0f * local);
    const float a = Hash21(cell);
    const float b = Hash21(cell + float2(1.0f, 0.0f));
    const float c = Hash21(cell + float2(0.0f, 1.0f));
    const float d = Hash21(cell + 1.0f);
    return lerp(lerp(a, b, smooth.x), lerp(c, d, smooth.x), smooth.y);
}

// Voronoi for clumping
float2 Voronoi(float2 p)
{
    float2 cell = floor(p);
    float2 local = frac(p);
    float minDist = 10.0f;
    float2 closest = float2(0,0);
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            float2 offset = float2(x, y);
            float2 neighbor = cell + offset;
            float2 random = frac(sin(neighbor * float2(123.34f, 456.21f)) * 43758.5453f);
            float2 diff = neighbor + random - p;
            float dist = dot(diff, diff);
            if (dist < minDist)
            {
                minDist = dist;
                closest = random;
            }
        }
    }
    return float2(sqrt(minDist), closest.x);
}

//////////////////////////////////////////////////////////////////////////////////
// Strand tangent from card UV and flow noise
//////////////////////////////////////////////////////////////////////////////////

float3 StrandTangent(float3 normal, float3 tangent, float2 uv, float frizz)
{
    const float flow = FlowNoise.Sample(LinearSampler, uv * 4.0f).r * 2.0f - 1.0f;
    const float3 bitangent = cross(normal, tangent);
    return normalize(tangent + bitangent * flow * 0.35f);
}

//////////////////////////////////////////////////////////////////////////////////
// Marschner Hair Model (R, TT, TRT lobes)
// Based on Marschner et al. 2003, d'Eon et al. 2011, Chiang et al. 2016
//////////////////////////////////////////////////////////////////////////////////

float3 MarschnerHair(
    float3 tangent, float3 normal, float3 viewDirection, float3 lightDirection,
    float3 albedo, float roughness, float shine,
    float melanin, float eumelaninRatio, float pheomelaninRatio)
{
    const float3 halfVector = normalize(lightDirection + viewDirection);
    const float TdotH = dot(tangent, halfVector);
    const float sinTH = sqrt(max(1.0f - TdotH * TdotH, 0.0f));

    // Longitudinal shift for TRT (secondary reflection)
    const float eta = 1.55f; // Hair IOR
    const float sinThetaT = sinTH / eta;
    const float cosThetaT = sqrt(max(1.0f - sinThetaT * sinThetaT, 0.0f));
    const float phi = asin(sinThetaT);
    const float thetaT = acos(cosThetaT);
    const float shift = 2.0f * phi - 6.2831853f / 3.0f; // 120 degree azimuthal offset for TRT

    // Shifted tangent for TRT
    const float3 bitangent = normalize(cross(normal, tangent));
    const float3 shiftedTangent = normalize(cos(shift) * tangent + sin(shift) * bitangent);
    const float TdotH2 = dot(shiftedTangent, halfVector);
    const float sinTH2 = sqrt(max(1.0f - TdotH2 * TdotH2, 0.0f));

    // ---------- Longitudinal scattering functions (approximated) ----------
    // R lobe: primary reflection (cuticle) - sharp, white
    // M_R(theta) ~ Gaussian centered at 0
    const float beta_R = lerp(15.0f, 5.0f, roughness); // roughness controls spread
    const float R = exp(-sinTH * sinTH * beta_R) * 1.2f;

    // TT lobe: transmission through cortex - broad, colored by melanin
    // M_TT(theta) ~ broader Gaussian
    const float beta_TT = lerp(4.0f, 1.5f, roughness);
    const float TT = exp(-sinTH * sinTH * beta_TT) * 0.4f;

    // TRT lobe: internal reflection - secondary highlight, shifted, colored
    const float beta_TRT = lerp(8.0f, 3.0f, roughness);
    const float TRT = exp(-sinTH2 * sinTH2 * beta_TRT) * 0.7f;

    // Melanin absorption for TT/TRT
    // Eumelanin (brown/black) absorbs broadly; Pheomelanin (red) absorbs blue/green
    const float3 absorption = float3(
        lerp(0.1f, 0.8f, melanin * eumelaninRatio) + lerp(0.05f, 0.4f, melanin * pheomelaninRatio), // R
        lerp(0.1f, 0.6f, melanin * eumelaninRatio) + lerp(0.02f, 0.2f, melanin * pheomelaninRatio), // G
        lerp(0.1f, 0.3f, melanin * eumelaninRatio) + lerp(0.01f, 0.1f, melanin * pheomelaninRatio)  // B
    );
    const float3 transmissionColor = float3(1.0f, 1.0f, 1.0f) - absorption;

    // Specular components
    const float3 R_color = float3(1.0f, 1.0f, 1.0f);           // White highlight
    const float3 TT_color = albedo * transmissionColor * 0.5f; // Colored transmission
    const float3 TRT_color = albedo * transmissionColor * float3(1.15f, 0.85f, 0.65f); // Warm TRT

    const float3 specular = (R * R_color + TT * TT_color + TRT * TRT_color) * shine * SunColor.rgb;

    return specular;
}

//////////////////////////////////////////////////////////////////////////////////
// Strand AO (self-shadowing along strand)
//////////////////////////////////////////////////////////////////////////////////

float StrandAO(float3 tangent, float3 viewDirection, float3 lightDirection, float uv_y)
{
    // Approximate strand self-shadowing based on view/light angle to tangent
    const float TdotV = abs(dot(tangent, viewDirection));
    const float TdotL = abs(dot(tangent, lightDirection));

    // AO is stronger when viewing along strand (grazing) and light is perpendicular
    const float ao = saturate(1.0f - TdotV * 0.5f) * saturate(1.0f - TdotL * 0.3f);
    // Root is darker (more self-shadowed)
    const float rootFactor = lerp(0.35f, 1.0f, saturate(uv_y * 2.5f));
    return ao * rootFactor;
}

//////////////////////////////////////////////////////////////////////////////////
// Clumping factor (group strands into locks)
//////////////////////////////////////////////////////////////////////////////////

float ClumpFactor(float2 uv, float clumpScale, float seed)
{
    const float2 clumpUV = uv * clumpScale + seed;
    float2 voronoiResult = Voronoi(clumpUV);
    // Smooth clump transition
    return smoothstep(0.15f, 0.35f, voronoiResult.x);
}

//////////////////////////////////////////////////////////////////////////////////
// Pixel Shader
//////////////////////////////////////////////////////////////////////////////////

float4 PSMain(VSOut input) : SV_TARGET
{
    const float alpha = CardAlpha.Sample(LinearSampler, input.uv).r * input.color.a;

    // Strand thickness in microns mapped to alpha cutoff (35-140 microns -> 0.1-0.5)
    const float strandThickness = Extra2.z;
    const float alphaCutoff = (strandThickness > 1.0f) ? lerp(0.1f, 0.5f, saturate((strandThickness - 35.0f) / 105.0f)) : 0.35f;
    if (alpha < alphaCutoff)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    clip(alpha - alphaCutoff);

    const float3 viewDirection = normalize(CameraPos.xyz - input.worldPosition);
    const float3 normal = normalize(input.normal);
    const float3 tangent = StrandTangent(normal, normalize(input.tangent), input.uv, Extra.z);
    const float3 bitangent = normalize(cross(normal, tangent));

    // ===== ALBEDO WITH ROOT-TO-TIP GRADIENT =====
    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb * Tint.rgb;
    albedo *= input.color.rgb;

    // Root-to-tip gradient: darker roots, lighter tips
    const float tip = saturate(input.uv.y * Extra.x);
    albedo = lerp(albedo * 0.5f, albedo * 1.4f, tip);

    // Grey hair (melanin loss)
    const float grey = Extra2.x;
    albedo = lerp(albedo, float3(0.75f, 0.73f, 0.70f) * (0.6f + tip * 0.5f), grey);

    // Frizz (high-frequency color variation)
    const float frizz = Hash21(floor(input.uv * float2(280.0f, 50.0f))) - 0.5f;
    albedo *= 1.0f + frizz * Extra.z * 0.45f;

    // Melanin variation along strand (procedural)
    const float melanin = Extra4.x;
    const float eumelaninRatio = Extra4.y;
    const float pheomelaninRatio = Extra4.z;
    const float melaninVar = ValueNoise(input.uv * 180.0f + 5.0f);
    albedo *= lerp(0.9f, 1.1f, melaninVar * 0.1f);

    // Clamp
    albedo = clamp(albedo, float3(0.008f, 0.006f, 0.005f), float3(0.55f, 0.5f, 0.45f));

    // ===== CLUMPING (shift UV for color variation within clumps) =====
    const float clump = ClumpFactor(input.uv, Extra3.z * 50.0f, input.worldPosition.x * 0.1f);
    const float3 clumpColor = lerp(albedo, albedo * 0.9f, clump * 0.3f);
    albedo = clumpColor;

    // ===== LIGHTING =====
    const float3 lightDirection = normalize(SunDir.xyz);
    const float NdotL = saturate((dot(normal, lightDirection) + 0.5f) / 1.5f); // Wrapped diffuse
    const float NdotV = saturate(dot(normal, viewDirection)) + 1e-4f;

    // ===== MARSCHNER HAIR SHADING =====
    const float roughness = clamp(1.0f - Extra.y, 0.1f, 0.6f);
    const float shine = Extra.y;

    const float3 specular = MarschnerHair(
        tangent, normal, viewDirection, lightDirection,
        albedo, roughness, shine,
        melanin, eumelaninRatio, pheomelaninRatio
    );

    // ===== TRANSLUCENCY (glow at grazing/backlight) =====
    const float back = saturate(dot(viewDirection, -lightDirection));
    const float grazing = pow(1.0f - NdotV, 3.0f);
    const float3 translucency = albedo *
        (pow(back, 4.0f) * 0.5f + pow(back, 12.0f) * 0.3f + grazing * 0.4f) *
        Extra2.w * float3(1.0f, 0.8f, 0.55f);

    // ===== STRAND AO (self-shadowing) =====
    const float strandAO = StrandAO(tangent, viewDirection, lightDirection, input.uv.y);

    // ===== DEPTH AO (from card alpha overlap) =====
    const float depthAO = saturate(alpha * 2.5f);

    // ===== ROOT AO (darker at roots) =====
    const float rootAO = lerp(0.4f, 1.0f, saturate(input.uv.y * 2.5f));

    // ===== AMBIENT (hemisphere) =====
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 skyAmb = Ambient.rgb * float3(0.6f, 0.72f, 0.95f);
    const float3 groundAmb = Ambient.rgb * float3(0.38f, 0.32f, 0.26f);
    const float3 ambient = lerp(groundAmb, skyAmb, up) * albedo * 0.9f;

    // ===== SHADOW =====
    float shadow = 1.0f;
    if (ShadowParams.w > 0.5f)
    {
        const float4 shadowPosition = mul(float4(input.worldPosition + normal * 0.01f, 1.0f), LightViewProj);
        const float3 projected = shadowPosition.xyz / max(shadowPosition.w, 1.0e-4f);
        const float2 uv = float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f);
        if (!(projected.z > 1.0f || any(uv < 0.0f) || any(uv > 1.0f)))
        {
            const float2 texel = ShadowParams.xx * 1.5f;
            const float compare = projected.z - ShadowParams.y;
            static const float2 kPoisson[4] = {
                float2(-0.94201624f, -0.39906216f),
                float2( 0.94558609f, -0.76890725f),
                float2(-0.09418410f, -0.92938870f),
                float2( 0.34495938f,  0.29387760f),
            };
            float3 hash = frac(float3(input.worldPosition.xz, input.worldPosition.z) * float3(0.1031f, 0.1030f, 0.0973f));
            hash += dot(hash, hash.yzx + 33.33f);
            float angle = frac((hash.x + hash.y) * hash.z) * 6.2831853f;
            float2 rotation = float2(cos(angle), sin(angle));
            float vis = 0.0f;
            [unroll]
            for (int i = 0; i < 4; ++i)
            {
                float2 offset = float2(kPoisson[i].x * rotation.x - kPoisson[i].y * rotation.y,
                                       kPoisson[i].x * rotation.y + kPoisson[i].y * rotation.x);
                vis += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv + offset * texel, compare);
            }
            shadow = lerp(1.0f, vis * 0.25f, ShadowParams.z);
        }
    }

    // ===== FINAL COMPOSITION =====
    const float aoTotal = rootAO * depthAO * strandAO * Extra3.w;

    const float3 color = albedo * SunColor.rgb * NdotL * 0.65f * aoTotal
                       + specular * aoTotal
                       + translucency * SunColor.rgb * depthAO
                       + ambient * aoTotal;

    return float4(color, alpha);
}
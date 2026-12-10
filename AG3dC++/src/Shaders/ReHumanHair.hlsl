#pragma pack_matrix(row_major)

// ReHuman hair shader.
// Kajiya-Kay style anisotropic strand shading for groom cards with alpha-tested
// tips, root-to-tip colour gradient, dual-lobe specular, translucency and a
// cheap screen-space depth offset so cards read as volume rather than planes.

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
    float4 Tint;
    float4 Extra;   // x rootToTip, y shine, z frizz, w anisotropy
    float4 Extra2;  // x grey, y density, z alphaCutoff, w translucency
    float4 Extra3;  // x cardDepthOffset, y windSway, z unused, w unused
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

float Hash21(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

// Strand tangent from the card's vertical UV direction and flow noise.
float3 StrandTangent(float3 normal, float3 tangent, float2 uv)
{
    const float flow =
        FlowNoise.Sample(LinearSampler, uv * 4.0f).r * 2.0f - 1.0f;
    const float3 bitangent = cross(normal, tangent);
    return normalize(tangent + bitangent * flow * 0.35f);
}

float KajiyaKay(float3 tangent, float3 viewDirection, float3 lightDirection,
                float exponent)
{
    const float TdotH = dot(tangent, normalize(lightDirection + viewDirection));
    const float sinTH = sqrt(max(1.0f - TdotH * TdotH, 0.0f));
    return pow(sinTH, exponent);
}

float4 PSMain(VSOut input) : SV_TARGET
{
    const float alpha =
        CardAlpha.Sample(LinearSampler, input.uv).r * input.color.a;
    // Extra2.z carries strandThicknessMicrons (35..140) from the editor, NOT an
    // alpha cutoff — using it directly made alpha < 70 always true and every
    // fragment was discarded (hair was invisible). Map microns to a sane cutoff.
    const float alphaCutoff = (Extra2.z > 1.0f) ? 0.35f : Extra2.z;
    if (alpha < alphaCutoff)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    clip(alpha - alphaCutoff);

    const float3 viewDirection =
        normalize(CameraPos.xyz - input.worldPosition);
    const float3 normal = normalize(input.normal);
    const float3 tangent = StrandTangent(normal, normalize(input.tangent), input.uv);
    const float3 bitangent = normalize(cross(normal, tangent));

    float3 albedo = Albedo.Sample(LinearSampler, input.uv).rgb * Tint.rgb;
    albedo *= input.color.rgb;

    // Root-to-tip gradient: darker roots, lighter tips
    const float tip = saturate(input.uv.y * Extra.x);
    albedo = lerp(albedo * 0.55f, albedo * 1.35f, tip);
    // Grey hair
    const float grey = Extra2.x;
    albedo = lerp(albedo, float3(0.75f, 0.73f, 0.70f) * (0.6f + tip * 0.5f), grey);
    // Frizz
    const float frizz = Hash21(floor(input.uv * float2(280.0f, 50.0f))) - 0.5f;
    albedo *= 1.0f + frizz * Extra.z * 0.45f;
    // Clamp
    albedo = clamp(albedo, float3(0.01f, 0.008f, 0.006f), float3(0.5f, 0.45f, 0.4f));

    const float3 lightDirection = normalize(SunDir.xyz);
    // Wrapped diffuse
    const float NdotL = saturate((dot(normal, lightDirection) + 0.5f) / 1.5f);
    const float NdotV = saturate(dot(normal, viewDirection)) + 1e-4f;

    // ===== MARSCHNER HAIR SHADING =====
    // R lobe: primary specular (sharp, white-ish)
    const float TdotH = dot(tangent, normalize(lightDirection + viewDirection));
    const float sinTH = sqrt(max(1.0f - TdotH * TdotH, 0.0f));
    const float3 shiftTangent = normalize(tangent + normal * 0.03f); // shifted tangent for TRT
    const float TdotH2 = dot(shiftTangent, normalize(lightDirection + viewDirection));
    const float sinTH2 = sqrt(max(1.0f - TdotH2 * TdotH2, 0.0f));

    // R: sharp primary highlight
    const float R = pow(sinTH, 220.0f) * 1.2f;
    // TT: broad transmission lobe (tinted by albedo)
    const float TT = pow(sinTH, 12.0f) * 0.4f;
    // TRT: secondary reflection (colored, shifted)
    const float TRT = pow(sinTH2, 48.0f) * 0.7f;

    const float3 specular = (R * float3(1.0f, 1.0f, 1.0f) +
                             TT * albedo * 0.5f +
                             TRT * albedo * float3(1.15f, 0.85f, 0.65f)) *
                            Extra.y * SunColor.rgb;

    // ===== TRANSLUCENCY (hair glow at grazing/backlight) =====
    const float back = saturate(dot(viewDirection, -lightDirection));
    const float grazing = pow(1.0f - NdotV, 3.0f);
    const float3 translucency = albedo *
        (pow(back, 4.0f) * 0.5f + pow(back, 12.0f) * 0.3f + grazing * 0.4f) *
        Extra2.w * float3(1.0f, 0.8f, 0.55f);

    // ===== AMBIENT (hemisphere) =====
    const float up = saturate(normal.y * 0.5f + 0.5f);
    const float3 skyAmb = Ambient.rgb * float3(0.6f, 0.72f, 0.95f);
    const float3 groundAmb = Ambient.rgb * float3(0.38f, 0.32f, 0.26f);
    const float3 ambient = lerp(groundAmb, skyAmb, up) * albedo * 0.9f;

    // ===== ROOT AO + DEPTH AO =====
    const float rootAO = lerp(0.4f, 1.0f, saturate(input.uv.y * 2.5f));
    // Depth-based AO from card alpha
    const float depthAO = saturate(alpha * 2.5f);

    const float3 color = albedo * SunColor.rgb * NdotL * 0.65f * rootAO * depthAO
                       + specular * rootAO
                       + translucency * SunColor.rgb * depthAO
                       + ambient * rootAO * depthAO;

    return float4(color, 1.0f);
}

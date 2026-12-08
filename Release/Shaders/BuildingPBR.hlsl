// ---------------------------------------------------------------------------
// BuildingPBR.hlsl - material shader for procedural city buildings.
//
// The generator writes one mesh per building and material slot per vertex:
//   slot 0 : weathered concrete / brick / stucco / corrugated metal walls
//   slot 1 : reflective tinted glass (curtain walls, storefronts, balustrades)
//   slot 2 : interior floor / wall / ceiling tiles (hollow ground floor)
//   slot 3 : tiny purple accent bulbs, shop-sign lettering and aircraft beacons
//   slot 4 : brushed metal trim (mullions, cornices, rails, HVAC)
//
// No wall, edge, cornice or roof trim is ever emissive. The only coloured
// light is the discreet purple bulb geometry the generator places under
// canopies / soffits. Glass slot 1 uses procedural 3D interior mapping: the
// facade UVs are laid out in metres, so the shader carves them into room cells
// and projects a parallaxed box interior behind each pane. Lit rooms glow
// softly warm (~2800 K) or cool (~4500 K) from the inside; dark rooms reflect
// the analytic sky. This gives the towers real depth at night with no interior
// geometry on the upper floors and no glowing panels.
//
// Register layout matches every other editor pipeline: b0 Frame, b1 Object as
// 32-bit root constants, t0 albedo, t1 shadow map, t3 cloud noise, s0/s1.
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
    float4 Extra;         // x=uv scale, y=roughness, z=triplanar, w=specular
    float4 Extra2;        // building seed / night factor (unused by default)
    float4 Extra3;        // x=bay width (m), y=upper floor height (m), z/w free
};

Texture2D Albedo    : register(t0);
Texture2D ShadowMap : register(t1);
Texture3D<float4> CloudNoiseTexture : register(t3);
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
};

VSOut VSMain(VSIn input)
{
    VSOut output;
    const float4 worldPosition = mul(float4(input.pos, 1.0f), World);
    output.sv = mul(worldPosition, ViewProj);
    output.wpos = worldPosition.xyz;
    output.nrm = normalize(mul(float4(input.nrm, 0.0f), World).xyz);
    output.uv = input.uv;
    output.col = input.col;
    return output;
}

// ---------------------------------------------------------------------------
// Shadows (same 8-tap Poisson kernel as the props, so the city and the props
// cast consistent soft shadows).
// ---------------------------------------------------------------------------
float SampleBuildingShadow(float3 worldPosition, float3 normal)
{
    if (ShadowParams.w < 0.5f)
        return 1.0f;

    const float4 shadowPosition =
        mul(float4(worldPosition + normal * 0.04f, 1.0f), LightViewProj);
    const float3 projected = shadowPosition.xyz / max(shadowPosition.w, 1.0e-4f);
    const float2 uv =
        float2(projected.x * 0.5f + 0.5f, 0.5f - projected.y * 0.5f);
    if (projected.z > 1.0f || any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;

    const float2 texel = ShadowParams.xx * 1.5f;
    const float compare = projected.z - ShadowParams.y;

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
    float3 hash = frac(float3(worldPosition.xz, worldPosition.z) *
                       float3(0.1031f, 0.1030f, 0.0973f));
    hash += dot(hash, hash.yzx + 33.33f);
    const float angle = frac((hash.x + hash.y) * hash.z) * 6.2831853f;
    const float2 rotation = float2(cos(angle), sin(angle));

    float visibility = 0.0f;
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        const float2 offset = float2(kPoisson[i].x * rotation.x -
                                     kPoisson[i].y * rotation.y,
                                     kPoisson[i].x * rotation.y +
                                     kPoisson[i].y * rotation.x);
        visibility += ShadowMap.SampleCmpLevelZero(
            ShadowSampler, uv + offset * texel, compare);
    }
    return lerp(1.0f, visibility * 0.125f, ShadowParams.z);
}

float BuildingCloudShadow(float3 worldPos)
{
    const float3 lightDir = normalize(SunDir.xyz);
    if (lightDir.y <= 0.05f)
        return 1.0f;

    const float distanceFade =
        1.0f - smoothstep(160.0f, 380.0f, length(worldPos - CameraPos.xyz));
    if (distanceFade <= 0.001f)
        return 1.0f;

    const float cloudBase = 30.0f;
    const float cloudTop = 300.0f;
    const float cloudThickness = cloudTop - cloudBase;
    const float rayStart = max((cloudBase - worldPos.y) / lightDir.y, 0.0f);
    const float rayEnd = (cloudTop - worldPos.y) / lightDir.y;
    if (rayEnd <= rayStart)
        return 1.0f;

    const float3 noiseScale = float3(0.0012f, 0.0012f, 0.0012f);
    const float3 windOffset = float3(Misc.x * 0.0012f, 0.0f, Misc.x * 0.0007f);
    const float3 samplePos = worldPos + lightDir * (rayStart + rayEnd) * 0.5f;
    const float4 noise = CloudNoiseTexture.SampleLevel(
        LinearSampler, frac(samplePos * noiseScale + windOffset), 0.0f);
    const float h = saturate((samplePos.y - cloudBase) / cloudThickness);
    // SkyParams.w carries the live cloud-coverage control (0 clear .. 1 storm).
    const float coverage = lerp(0.88f, 0.42f, saturate(SkyParams.w));
    const float macro = saturate(noise.r * 0.75f + noise.g * 0.25f);
    const float shape = smoothstep(coverage, coverage + 0.10f, macro);
    const float detail = saturate(noise.g * 0.25f + noise.b * 0.75f);
    return lerp(1.0f, 1.0f - shape * 0.5f * (1.0f - detail * 0.5f), distanceFade);
}

// ---------------------------------------------------------------------------
// Procedural 3D interior mapping for reflective glass.
//
// UV is in metres along the facade and up the surface, so dividing it by a
// room size carves the whole building into a coherent grid of windows. Each
// cell gets a stable random state (lit/dark, warm/cool, room depth). A short
// parallax march along the view direction reveals the back wall, ceiling and
// side walls of a box interior, which is enough to read as a real room.
// ---------------------------------------------------------------------------
struct InteriorSample
{
    float3 colour;
    float  emissive;
};

InteriorSample InteriorMapping(float2 uv, float3 N, float3 V, float3 tint,
                               float litBias, float detail,
                               float bayWidth, float floorHeight)
{
    const float3 L = normalize(SunDir.xyz);
    const float groundH = 4.5f;
    // UV is in metres. Align the room grid to the real architectural bays and
    // floors (Extra3 from the editor) instead of imposing an arbitrary grid
    // that cuts each window into mismatched fake rooms.
    const float bay = max(bayWidth, 1.2f);
    float gridY;
    if (uv.y < groundH)
        gridY = uv.y / groundH;
    else
        gridY = 1.0f + (uv.y - groundH) / max(floorHeight, 2.4f);
    const float2 grid = float2(uv.x / bay, gridY);
    const float2 cell = floor(grid);
    const float2 cellUV = frac(grid);

    // Anti-aliased mullion grid. The frame stays a narrow metal line: widening
    // it with distance used to turn entire floors into thick pale bands, which
    // read as pancake balconies instead of window framing. Distance instead
    // fades the grid amplitude via `detail`.
    const float2 fw = max(fwidth(grid), float2(1.0e-4f, 1.0e-4f));
    const float2 edge = min(cellUV, 1.0f - cellUV);
    const float aa = clamp(max(fw.x, fw.y) * 1.5f, 0.004f, 0.035f);
    const float frame = saturate(1.0f - smoothstep(aa * 0.35f,
                                                   aa * 0.35f + 0.012f,
                                                   min(edge.x, edge.y)));

    // Stable per-room pseudo-random state.
    const float h0 = Hash21(cell);
    const float h1 = Hash21(cell * 1.37f + float2(11.7f, 3.1f));
    const float h2 = Hash21(cell * 0.71f + float2(5.3f, 21.9f));
    const float h3 = Hash21(cell * 2.13f + float2(31.4f, 9.7f));

    // Facade tangent basis derived from the true normal, so curved towers get
    // a correct parallax direction as well.
    const float3 upAxis = float3(0.0f, 1.0f, 0.0f);
    float3 tangent = cross(upAxis, N);
    tangent = length(tangent) > 1.0e-4f ? normalize(tangent)
                                        : float3(1.0f, 0.0f, 0.0f);

    const float facing = saturate(dot(N, V));
    const float3 viewInto = -V;
    const float depth = 0.55f + h2 * 1.05f;
    const float2 viewLocal = float2(dot(viewInto, tangent),
                                    dot(viewInto, upAxis));

    // Parallax into a box room. The clamp keeps glancing views sane.
    const float2 room = cellUV + viewLocal * (depth / max(facing, 0.22f)) * 0.5f;
    const float2 roomC = saturate(room);

    // Side walls shade slightly darker; ceiling and floor catch the light.
    const float sideShade = saturate(smoothstep(0.00f, 0.10f, roomC.x) *
                                     smoothstep(0.00f, 0.10f, 1.0f - roomC.x) +
                                     0.16f);

    // Soft lit/unlit blend instead of a hard step so rooms fade naturally.
    const float lit = saturate((litBias - h0) * 3.5f + 0.62f);
    const float warm = step(0.5f, h1);
    const float3 coolLight = float3(0.72f, 0.84f, 1.00f);
    const float3 warmLight = float3(1.08f, 0.80f, 0.56f);
    float3 roomLight = lerp(coolLight, warmLight, warm);
    roomLight = lerp(roomLight, tint * 1.5f + 0.12f, 0.20f);

    const float ceiling = 0.55f + 0.55f * saturate(roomC.y);
    const float floorShade = 0.55f + 0.45f * saturate(roomC.y * 2.0f);
    float3 interior = roomLight * (0.28f + 0.95f * lit) * ceiling *
                      sideShade * floorShade;

    // Venetian blinds in some rooms.
    const float blindMask = step(0.62f, h3) *
                            smoothstep(0.95f, 0.55f, roomC.y);
    const float slats = 0.55f + 0.45f * sin(roomC.y * 42.0f);
    interior *= lerp(1.0f, slats, blindMask * 0.75f);

    // Furniture / partition silhouettes at the back of the room.
    const float furniture = smoothstep(0.62f, 0.90f, h1) *
                            (1.0f - smoothstep(0.05f, 0.50f, roomC.y));
    interior *= 1.0f - furniture * 0.50f;

    // Base interior ambient: unlit rooms stay dimly readable, never black.
    interior += float3(0.14f, 0.17f, 0.21f) * (0.5f + 0.5f * ceiling);

    // Bright Fresnel sky + sun reflection. This is what makes the glass read
    // as blue-silver Miami curtain wall in daylight instead of a dark hole.
    const float3 R = reflect(-V, N);
    float3 sky = SkyRadiance(R, L, SunColor.rgb);
    const float3 skyTint = float3(0.45f, 0.68f, 0.92f);
    const float skyUp = saturate(R.y * 0.5f + 0.55f);
    sky = lerp(sky, skyTint * (0.85f + 0.55f * skyUp), 0.5f);
    const float fresnel = 0.18f + 0.82f * pow(1.0f - facing, 4.0f);
    const float sunGlint = pow(saturate(dot(R, L)), 200.0f) * 2.8f;

    // Ground-floor storefronts are also drawn in a blended pass flagged by
    // Extra3.w, so a pane reaching above the 4.6 m line still uses the open
    // shopfront response across its full height.
    const bool storefront = uv.y < 4.6f || Extra3.w > 0.5f;
    const float storeMix = storefront ? 1.0f : 0.0f;

    // Dark blue-silver architectural glass base. Bright Fresnel sky/sunset
    // reflections and warm lit rooms sit on top.
    const float3 darkGlass = float3(0.06f, 0.12f, 0.18f);
    float3 roomVisible = storefront ? interior * 0.12f
                                    : interior * saturate(lit * 1.20f);

    float3 glass = darkGlass * (1.0f - fresnel * 0.78f) +
                   sky * fresnel * 1.75f +
                   roomVisible +
                   float3(0.55f, 0.62f, 0.72f) * pow(fresnel, 3.0f) * 0.18f +
                   SunColor.rgb * sunGlint * lerp(1.0f, 0.55f, storeMix);

    // Crisp anodised-aluminium mullions and floor bands (light enough that the
    // grid reads as metal, not as black gaps between pancakes).
    const float3 frameColour = float3(0.36f, 0.38f, 0.43f);
    glass = lerp(glass, frameColour, frame * 0.72f * detail);

    // Distance / grazing-angle fade to a smooth averaged reflection kills all
    // high-frequency aliasing, but keeps the dark glazing colour so far towers
    // never turn grey.
    const float3 smoothGlass = sky * (0.34f + 0.40f * fresnel) +
                               darkGlass * 0.95f;
    glass = lerp(smoothGlass, glass, saturate(0.30f + detail * 0.70f));

    InteriorSample result;
    result.colour = max(glass, 0.0f);
    result.emissive = 0.0f;
    return result;
}

// ---------------------------------------------------------------------------
// Surface detail per material slot.
// ---------------------------------------------------------------------------
float3 WeatheredConcrete(float2 uv, float3 N, float3 baseTint, inout float roughness)
{
    const float2 p = uv * 0.55f;
    const float broad = Fbm2Low(p);
    const float stain = Fbm2Low(p * 0.31f + 13.0f);
    const float streak = Fbm2Low(float2(uv.x * 0.9f, uv.y * 0.08f));

    float3 colour = baseTint * (0.78f + broad * 0.42f);
    // Rain streaks darken the concrete below window sills.
    colour *= lerp(1.0f, 0.62f, smoothstep(0.35f, 0.85f, streak) * 0.55f);
    // Dirt settling in the lower courses.
    const float grime = saturate(1.0f - uv.y * 0.12f) * 0.20f;
    colour = lerp(colour, colour * float3(0.55f, 0.52f, 0.46f), grime);
    // Sparse brick / aggregate flecks.
    const float fleck = step(0.93f, ValueNoise(p * 9.0f));
    colour *= 1.0f - fleck * 0.12f;

    // Weathered brick coursing. Detected from the reddish wall tint so the
    // same slot can render concrete, stucco and brick without a material map.
    const float brickMask = saturate((baseTint.r - baseTint.g) * 2.4f +
                                     (baseTint.r - baseTint.b) * 1.6f);
    if (brickMask > 0.06f)
    {
        float2 brickUV = float2(uv.x / 0.24f, uv.y / 0.085f);
        const float row = floor(brickUV.y);
        brickUV.x += fmod(row, 2.0f) * 0.5f;
        const float2 bf = frac(brickUV);
        const float faceX = smoothstep(0.015f, 0.055f, bf.x) *
                            smoothstep(1.0f, 0.945f, bf.x);
        const float faceY = smoothstep(0.03f, 0.09f, bf.y) *
                            smoothstep(1.0f, 0.91f, bf.y);
        const float brickFace = faceX * faceY;
        const float brickVar = 0.88f + Hash21(floor(brickUV)) * 0.24f;
        const float3 brickColour = baseTint * brickVar *
                                   lerp(0.58f, 1.0f, brickFace);
        colour = lerp(colour, brickColour, brickMask * 0.75f);
    }

    roughness = 0.82f + stain * 0.15f;
    return colour;
}

float3 BrushedMetal(float2 uv, float3 baseTint, inout float roughness)
{
    // Fine anisotropic streaks along the metal length, plus panel joins.
    const float streak = ValueNoise(float2(uv.x * 120.0f, uv.y * 3.0f));
    const float broad = Fbm2Low(uv * 0.4f);
    const float seam = smoothstep(0.02f, 0.0f,
                                  abs(frac(uv.y / 1.6f) - 0.5f) - 0.485f);
    float3 colour = baseTint * (0.82f + streak * 0.18f + broad * 0.12f);
    colour *= 1.0f - seam * 0.25f;
    roughness = 0.30f + streak * 0.18f;
    return colour;
}

float3 InteriorTiles(float2 uv, float3 baseTint, inout float roughness)
{
    const float2 tile = frac(uv / 0.60f);
    const float2 grid = abs(tile - 0.5f) * 2.0f;
    const float grout = smoothstep(0.94f, 1.0f, max(grid.x, grid.y));
    const float dirt = Fbm2Low(uv * 1.6f);
    float3 colour = baseTint * (0.82f + dirt * 0.30f);
    colour = lerp(colour, baseTint * 0.45f, grout * 0.7f);
    roughness = 0.42f + dirt * 0.18f + grout * 0.3f;
    return colour;
}

float3 ApplyBuildingFog(float3 color, float3 worldPos, float3 normal)
{
    const float fog = HeightFog(worldPos, CameraPos.xyz, FogParams.y,
                                FogParams.z) * FogParams.w;
    const float3 toPoint = normalize(float3(worldPos.x - CameraPos.x, 0.015f,
                                           worldPos.z - CameraPos.z));
    const float3 sunDir = normalize(SunDir.xyz);
    float3 horizon = FogSkyRadiance(toPoint, sunDir, SunColor.rgb);
    horizon = lerp(horizon, FogColor.rgb,
                   saturate(1.0f - max(normal.y, 0.0f)) * 0.35f);
    return lerp(color, horizon, saturate(fog));
}

float4 PSMain(VSOut input) : SV_TARGET
{
    const int slot = (int)clamp(round(input.col.a), 0.0f, 4.0f);
    const float3 N = normalize(input.nrm);
    const float3 V = normalize(CameraPos.xyz - input.wpos);
    const float cameraDistance = length(CameraPos.xyz - input.wpos);

    const float3 L = normalize(SunDir.xyz);
    const float3 H = normalize(L + V);
    const float NdotL = saturate(dot(N, L));
    const float NdotV = saturate(dot(N, V));
    const float NdotH = saturate(dot(N, H));

    const float shadow = SampleBuildingShadow(input.wpos, N) *
                         BuildingCloudShadow(input.wpos);

    const float3 skyAmbient = Ambient.rgb * (0.55f + 0.45f * saturate(N.y));
    const float3 groundAmbient =
        float3(0.10f, 0.085f, 0.065f) * saturate(1.0f - N.y);
    const float3 ambient = skyAmbient + groundAmbient * Ambient.rgb * 0.7f;

    float3 albedo = input.col.rgb;
    float roughness = 0.75f;
    float specular = 1.0f;
    float3 emissive = float3(0.0f, 0.0f, 0.0f);
    float glassAmount = 0.0f;
    float3 glassFinal = float3(0.0f, 0.0f, 0.0f);

    if (slot == 0)
    {
        albedo = WeatheredConcrete(input.uv, N, input.col.rgb, roughness);
        specular = 0.6f;
    }
    else if (slot == 1)
    {
        // Extra2.y carries the authored lit fraction from the editor.
        const float litBias = Extra2.y > 0.001f ? saturate(Extra2.y) : 0.55f;
        // Extra3 carries the real architectural bay / floor spacing so the
        // parallax rooms line up with the glazing instead of cutting across it.
        const float bayX = Extra3.x > 0.5f ? Extra3.x : 3.2f;
        const float bayZ = Extra3.z > 0.5f ? Extra3.z : bayX;
        const float bayWidth = abs(N.z) >= abs(N.x) ? bayX : bayZ;
        const float floorHeight = Extra3.y > 2.0f ? Extra3.y : 4.0f;
        // Fade the expensive interior detail out at distance and at grazing
        // angles where it would alias; the average sky reflection remains.
        const float detail = saturate(1.35f - cameraDistance / 520.0f) *
                             (0.35f + 0.65f *
                              smoothstep(0.03f, 0.45f, NdotV));
        const InteriorSample room = InteriorMapping(input.uv, N, V,
                                                    input.col.rgb, litBias,
                                                    detail, bayWidth,
                                                    floorHeight);
        albedo = room.colour;
        emissive = float3(0.0f, 0.0f, 0.0f);
        glassFinal = room.colour;
        glassAmount = 1.0f;
        roughness = 0.08f;
        specular = 1.6f;
    }
    else if (slot == 2)
    {
        albedo = InteriorTiles(input.uv, input.col.rgb, roughness);
        // Shop interiors receive almost no direct sun. A gentle warm fill keeps
        // the tiles, pillars, counters and shelving readable through the
        // transparent storefront without turning them into glowing panels.
        emissive = albedo * float3(1.50f, 1.20f, 0.90f) * 0.85f;
        specular = 0.35f;
    }
    else if (slot == 3)
    {
        // Tiny purple bulbs, sign lettering and beacons. Very small emitters,
        // so keep the radiance modest; this must never read as a neon strip.
        const float variation = 0.90f + ValueNoise(input.uv * 1.5f) * 0.18f;
        emissive = input.col.rgb * variation * 0.95f;
        albedo = input.col.rgb * 0.06f;
        roughness = 0.5f;
        specular = 0.0f;
    }
    else
    {
        albedo = BrushedMetal(input.uv, input.col.rgb, roughness);
        specular = 1.2f;
    }

    // Cheap architectural crevice AO: grime and occlusion collect near street
    // level and in the panel joints, keeping facades grounded instead of flat.
    if (slot != 1 && slot != 2 && slot != 3)
    {
        const float cavity = 0.86f + 0.14f * Fbm2Low(input.uv * 1.7f + 4.0f);
        albedo *= cavity;
        // Vertical facades darken toward the street; roofs stay evenly lit.
        if (abs(N.y) < 0.5f)
        {
            // Strong contact AO where walls meet the pavement.
            const float baseAO = 0.42f + 0.58f * smoothstep(0.0f, 4.5f,
                                                            input.uv.y);
            albedo *= baseAO;
        }
    }

    // GGX + Smith specular.
    const float a = max(roughness * roughness, 0.001f);
    const float a2 = a * a;
    const float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    const float D = a2 / max(AG_PI * d * d, 1e-5f);
    const float k = a * 0.5f;
    const float NdotV_s = saturate(NdotV) + 1e-4f;
    const float vis = (NdotL / (NdotL * (1.0f - k) + k)) *
                      (NdotV_s / (NdotV_s * (1.0f - k) + k));
    const float fresnel = 0.04f + 0.96f * pow(1.0f - NdotV_s, 5.0f);
    const float spec = D * vis * fresnel * NdotL * shadow;

    const float fd90 = 0.5f + 2.0f * roughness * NdotH * NdotH;
    const float diffFresnel =
        (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotL, 5.0f)) *
        (1.0f + (fd90 - 1.0f) * pow(1.0f - NdotV_s, 5.0f));

    float3 colour = albedo *
                    (SunColor.rgb * NdotL * shadow + ambient) *
                    diffFresnel / AG_PI;
    colour += SunColor.rgb * spec * specular * 2.2f;

    // Glass bypasses the generic diffuse/specular response: the interior
    // mapping already produced a bright, physically plausible sky reflection
    // plus room lighting, so a PBR multiply here would only darken it.
    if (slot == 1)
    {
        colour = glassFinal;
    }

    colour += emissive;
    colour += albedo * ambient * (1.0f - shadow) * 0.35f;
    colour = ApplyBuildingFog(colour, input.wpos, N);

    if (SkyParams.y > 0.5f)
    {
        const float absorb = 1.0f - exp(-cameraDistance * 0.055f);
        const float3 deepTint = float3(0.010f, 0.095f, 0.130f);
        colour = lerp(colour * float3(0.72f, 0.98f, 1.05f), deepTint,
                      saturate(absorb) * 0.92f);
    }

    // Storefront glazing is drawn in a blended pass at alpha 0.35 so the real
    // interior reads through; upper-floor glass stays opaque. Extra3.w marks
    // the split shopfront mesh regardless of where its top rail lands.
    float alpha = saturate(Tint.a);
    if (slot == 1 && (input.uv.y < 4.6f || Extra3.w > 0.5f))
        alpha *= 0.35f;
    return float4(colour, alpha);
}

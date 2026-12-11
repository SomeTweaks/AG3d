// ---------------------------------------------------------------------------
// BuildingPBR.hlsl - material shader for procedural city buildings.
//
// The generator writes one mesh per building and material slot per vertex:
//   slot 0 : weathered concrete / brick / stucco / corrugated metal walls
//   slot 1 : reflective tinted glass (curtain walls, storefronts, balustrades)
//   slot 2 : interior floor / wall / ceiling tiles (hollow ground floor)
//   slot 3 : tiny purple accent bulbs, shop-sign lettering and aircraft beacons
//   slot 4 : brushed metal trim (mullions, cornices, rails, HVAC)
//   slot 5 : loggia glass (interior mapping + constant deep cavity AO ~0.20)
//   slot 6 : loggia soffit (concrete underside, analytical uv.x recess AO)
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

// Shared sky reflection response. The analytic sky is warmed by the sun and
// tinted by the pane, so two windows on the same facade never reflect exactly
// the same colour.
float3 GlassSky(float3 R, float3 L, float3 tint, float skyMix)
{
    float3 sky = SkyRadiance(R, L, SunColor.rgb);
    const float3 skyTint =
        lerp(float3(0.42f, 0.64f, 0.90f), tint * 2.0f + 0.05f, 0.35f);
    const float up = saturate(R.y * 0.5f + 0.55f);
    sky = lerp(sky, skyTint * (0.88f + 0.55f * up), skyMix);
    return sky;
}

// Procedural 3D interior mapping for reflective glass.
//
// UV is in metres along the facade and up the surface. The shader carves the
// facade into architectural bays and floors, then casts the view ray into a
// box room behind every pane. The near hit can be the back wall, the ceiling,
// the floor or a side wall, so a glancing view reveals the ceiling receding
// overhead and a steep view looks down at the floor: a real parallax volume,
// not a flat painted backdrop.
//
// Each room has its own warm/cool light, furniture silhouette, TV glow,
// blinds and curtain state. The mullions between panes are dark anodised
// aluminium with a narrow sky highlight.
InteriorSample InteriorMapping(float2 uv, float3 N, float3 V, float3 tint,
                               float litBias, float detail,
                               float bayWidth, float floorHeight)
{
    const float3 L = normalize(SunDir.xyz);
    const float groundH = 4.5f;
    const float bay = max(bayWidth, 1.2f);
    const float floorH = max(floorHeight, 2.4f);

    // Align the room grid to the real bays and storeys. Podium floors use
    // the 4.5 m tall ground storey, everything above uses the tower pitch.
    float gridY;
    if (uv.y < groundH)
        gridY = uv.y / groundH;
    else
        gridY = 1.0f + (uv.y - groundH) / floorH;
    const float2 grid = float2(uv.x / bay, gridY);
    const float2 cell = floor(grid);
    const float2 cellUV = frac(grid);

    // Per-room stable state.
    const float h0 = Hash21(cell);
    const float h1 = Hash21(cell * 1.37f + float2(11.7f, 3.1f));
    const float h2 = Hash21(cell * 0.71f + float2(5.3f, 21.9f));
    const float h3 = Hash21(cell * 2.13f + float2(31.4f, 9.7f));
    const float h4 = Hash21(cell * 3.71f + float2(7.9f, 17.3f));
    const float h5 = Hash21(cell * 0.53f + float2(43.1f, 2.7f));

    // Facade tangent frame from the true normal, so curved towers work too.
    const float3 upAxis = float3(0.0f, 1.0f, 0.0f);
    float3 tangent = cross(upAxis, N);
    tangent = length(tangent) > 1.0e-4f ? normalize(tangent)
                                        : float3(1.0f, 0.0f, 0.0f);

    // Ray direction in cell units: x along the bay, y up the storey, z into
    // the wall. z is clamped so a grazing view never marches to infinity.
    const float3 viewInto = -V;
    float3 d = float3(dot(viewInto, tangent) / bay,
                      dot(viewInto, upAxis) / floorH,
                      dot(viewInto, -N) / bay);
    d.z = max(d.z, 0.12f);
    d = normalize(d);

    // Room depth in cell widths, so a wide bay also gets a deep room.
    const float depthCells = 0.90f + h2 * 1.50f;

    // First hit of the ray with the five room planes.
    const float tx = d.x > 0.0f
                         ? (1.0f - cellUV.x) / max(d.x, 1.0e-4f)
                         : (d.x < 0.0f ? -cellUV.x / min(d.x, -1.0e-4f)
                                       : 1.0e6f);
    const float ty = d.y > 0.0f
                         ? (1.0f - cellUV.y) / max(d.y, 1.0e-4f)
                         : (d.y < 0.0f ? -cellUV.y / min(d.y, -1.0e-4f)
                                       : 1.0e6f);
    const float tz = depthCells / max(d.z, 1.0e-4f);
    const float t = min(tx, min(ty, tz));
    const float3 q = float3(cellUV, 0.0f) + d * t;

    const bool backWall = t >= tz - 1.0e-3f;
    const bool ceilingWall = !backWall && d.y >= 0.0f && t >= ty - 1.0e-3f;
    const bool floorWall = !backWall && d.y < 0.0f && t >= ty - 1.0e-3f;

    // Day / night weighting. Lit rooms are subtle under a noon sun and glow
    // at dusk and night, when the interior light dominates the pane.
    const float night = saturate(1.0f - smoothstep(-0.05f, 0.22f, L.y));
    // v22: ground-floor rooms are slightly more likely to be lit at night
    // (shops stay open), upper floors follow the authored lit fraction.
    const float lit = saturate((litBias + (grid.y < 1.0f ? 0.12f : 0.0f) - h0) *
                               3.2f + 0.58f);
    float litGlow = lit * (0.30f + 0.70f * night);
    // v22: a rare faulty lamp flickers at night - deterministic per room, so
    // the pattern is stable frame to frame.
    const float h6 = Hash21(cell * 4.31f + float2(3.7f, 29.3f));
    litGlow *= 1.0f - 0.22f * step(0.965f, h6) *
               (0.5f + 0.5f * sin(Misc.x * 9.0f + h6 * 91.0f)) * night;

    // Room lamp: warm, cool or neutral, with a per-room intensity.
    const float3 warmLight = float3(1.10f, 0.78f, 0.50f);
    const float3 coolLight = float3(0.66f, 0.80f, 1.00f);
    float3 lampCol = lerp(coolLight, warmLight, step(0.5f, h1));
    lampCol = lerp(lampCol, float3(0.95f, 0.95f, 0.90f),
                   step(0.76f, h4) * 0.6f);
    lampCol *= 0.78f + 0.52f * h4;

    // Wall palette: warm plaster, cool grey or terracotta.
    const float3 wallWarm = float3(0.74f, 0.67f, 0.56f);
    const float3 wallCool = float3(0.55f, 0.62f, 0.68f);
    const float3 wallTerra = float3(0.68f, 0.46f, 0.36f);
    float3 wallCol = h5 < 0.52f
                         ? wallWarm
                         : (h5 < 0.84f ? wallCool : wallTerra);

    // Ceiling panel + point light near the back of the room.
    const float3 lampPos = float3(0.5f, 0.97f, depthCells * 0.55f);
    const float3 dl = (q - lampPos) * float3(bay, floorH, bay);
    const float lampAtten = 1.0f / (1.0f + 0.20f * dot(dl, dl));
    const float3 roomAmbient =
        float3(0.10f, 0.12f, 0.16f) * (0.45f + 0.55f * night);
    const float3 roomLight =
        roomAmbient + lampCol * (0.30f + 2.60f * litGlow) * lampAtten;

    float3 albedo = wallCol;
    float3 emissive = float3(0.0f, 0.0f, 0.0f);

    if (backWall)
    {
        // Painted plaster with a darker wainscot at the bottom.
        albedo *= lerp(0.80f, 1.0f, smoothstep(0.0f, 0.42f, q.y));
        // Low cabinet / sofa silhouette.
        const float fx0 = 0.08f + 0.38f * h3;
        const float fWidth = 0.24f + 0.32f * h4;
        if (q.y < 0.20f + 0.18f * h2 && q.x > fx0 &&
            q.x < fx0 + fWidth)
            albedo = float3(0.12f, 0.10f, 0.09f) + wallCol * 0.16f;
        // Wall art / TV.
        const float px = 0.28f + 0.40f * h1;
        const float py = 0.46f + 0.18f * h0;
        if (abs(q.x - px) < 0.17f && abs(q.y - py) < 0.12f)
        {
            albedo = lerp(float3(0.08f, 0.07f, 0.06f),
                          float3(0.36f, 0.20f, 0.28f), h4);
            if (h3 > 0.60f)
                emissive += float3(0.25f, 0.44f, 0.78f) *
                            (0.55f + 0.45f * sin(Misc.x * 1.7f + h5 * 8.0f));
        }
        // Curtains gathering at both jambs.
        const float curtain = smoothstep(0.90f, 1.0f, q.x) +
                              smoothstep(0.10f, 0.0f, q.x);
        albedo = lerp(albedo, wallCol * 1.08f, saturate(curtain) * 0.65f);
    }
    else if (ceilingWall)
    {
        albedo = float3(0.86f, 0.86f, 0.83f);
        const float2 pc = frac(float2(q.x * 3.0f, q.z * 1.7f) + 0.5f);
        const float panel = step(0.22f, pc.x) * step(pc.x, 0.78f) *
                            step(0.28f, pc.y) * step(pc.y, 0.72f);
        if (litGlow > 0.02f && panel > 0.5f)
            emissive += lampCol * (0.9f + 2.4f * litGlow);
        albedo *= 0.74f + 0.26f * panel;
    }
    else if (floorWall)
    {
        const float wood = step(0.55f, h5);
        albedo = lerp(float3(0.27f, 0.17f, 0.10f),
                      float3(0.35f, 0.33f, 0.30f), wood);
        // Sheen from the ceiling panels.
        albedo += lampCol * litGlow * 0.22f / (1.0f + 6.0f * q.z);
    }
    else
    {
        // Side wall / partition; a faint band marks a structural column.
        albedo = wallCol * 0.72f;
        if (abs(q.z - depthCells * 0.52f) < 0.035f)
            albedo *= 1.18f;
    }

    // Corner contact shadow behind the window and under the ceiling.
    const float cornerAO =
        1.0f - 0.32f * (smoothstep(0.90f, 1.0f, q.x) +
                        smoothstep(0.10f, 0.0f, q.x));
    const float ceilAO = 1.0f - 0.18f * smoothstep(0.80f, 1.0f, q.y);

    float3 roomColour = (albedo * roomLight + emissive) * cornerAO * ceilAO;

    // Venetian blinds drop from the top of some panes. They sit in front of
    // the room, so they are applied in pane space, not room space.
    const float blindMask =
        step(0.62f, h3) * smoothstep(0.94f, 0.52f, cellUV.y);
    const float slats = 0.55f + 0.45f * sin(cellUV.y * 150.0f);
    roomColour *= lerp(1.0f, slats, blindMask * 0.72f);

    // Per-pane glass tint: slightly different hue / density for every pane.
    float3 paneTint = tint * (0.78f + 0.44f * h4);
    paneTint = lerp(paneTint, paneTint.gbr, h5 * 0.18f);

    const float NoV = saturate(dot(N, V));
    const float fresnel = saturate(0.04f + 0.96f * pow(1.0f - NoV, 5.0f));
    const float3 R = reflect(-V, N);
    const float3 sky = GlassSky(R, L, tint, 0.52f + 0.18f * h4);
    const float sunGlint = pow(saturate(dot(R, L)), 320.0f) * 3.2f;

    const float3 darkGlass = float3(0.035f, 0.085f, 0.130f) *
                             (0.70f + 0.60f * h5);
    const float3 transmitted = roomColour * (0.55f + 0.90f * paneTint);

    // Ground-floor glazing is drawn over a modelled shop interior: keep the
    // fake parallax out of the way and show mostly reflection plus a hint of
    // the room, so the real tiles and counters read through the blend.
    const bool storefront = uv.y < 4.6f || Extra3.w > 0.5f;

    float3 glass;
    if (storefront)
    {
        glass = darkGlass * 0.55f +
                sky * (0.16f + 0.70f * fresnel) +
                transmitted * 0.05f +
                SunColor.rgb * sunGlint * 0.45f;
    }
    else
    {
        glass = transmitted * (0.28f + 0.72f * litGlow) +
                darkGlass * (1.0f - fresnel * 0.70f) +
                sky * fresnel * (1.20f + 0.40f * h4) +
                SunColor.rgb * sunGlint;
    }

    // Mullions: narrow dark anodised aluminium with a sky glint on the core.
    const float2 fw = max(fwidth(grid), float2(1.0e-4f, 1.0e-4f));
    const float2 edge = min(cellUV, 1.0f - cellUV);
    const float aa = clamp(max(fw.x, fw.y) * 1.5f, 0.004f, 0.035f);
    const float frame = saturate(1.0f - smoothstep(aa * 0.30f,
                                                   aa * 0.30f + 0.012f,
                                                   min(edge.x, edge.y)));
    const float frameCore = saturate(1.0f - smoothstep(
        aa * 0.10f, aa * 0.10f + 0.005f, min(edge.x, edge.y)));
    const float3 anodised = float3(0.040f, 0.045f, 0.052f) *
                            (0.65f + 0.50f * h4);
    const float3 mullion = anodised +
                           sky * (0.045f + 0.10f * frameCore) +
                           float3(0.10f, 0.105f, 0.115f) * frameCore;
    glass = lerp(glass, mullion, frame * detail);
    // Dark recess right at the jamb, before the mullion starts.
    glass *= lerp(0.58f, 1.0f,
                  smoothstep(0.0f, 0.028f, min(edge.x, edge.y)));

    // Distance and grazing-angle fade to the averaged sky reflection.
    const float3 smoothGlass =
        sky * (0.30f + 0.55f * fresnel) + darkGlass * 1.15f;
    glass = lerp(smoothGlass, glass, saturate(0.35f + detail * 0.65f));

    InteriorSample result;
    result.colour = max(glass, 0.0f);
    result.emissive = 0.0f;
    return result;
}

// Balcony railings, glass crown parapets and other plain glazing carry a
// 4096 marker in U. They are thin tinted sheets, not rooms, so they get a
// clean Fresnel reflection with subtle per-panel variation and joints.
float3 RailingGlass(float2 uv, float3 N, float3 V, float3 tint, float detail)
{
    const float localX = max(uv.x - 4096.0f, 0.0f);
    const float pane = floor(localX / 2.4f);
    const float h = Hash21(float2(pane, 7.31f));
    const float NoV = saturate(dot(N, V));
    const float fresnel = saturate(0.05f + 0.95f * pow(1.0f - NoV, 5.0f));
    const float3 L = normalize(SunDir.xyz);
    const float3 R = reflect(-V, N);
    const float3 sky = GlassSky(R, L, tint, 0.65f);
    const float3 base = tint * (0.45f + 0.45f * h);

    float3 col = base * (0.14f + 0.20f * fresnel) +
                 sky * (0.30f + 1.35f * fresnel) +
                 SunColor.rgb * pow(saturate(dot(R, L)), 400.0f) * 3.5f;

    // Panel joints every 2.4 m and a faint vertical density gradient.
    const float joint = 1.0f - smoothstep(
        0.0f, 0.012f, abs(frac(localX / 2.4f) - 0.5f) - 0.492f);
    col *= 1.0f - joint * 0.35f;
    col *= 0.90f + 0.20f * saturate(uv.y * 0.35f);

    return lerp(sky * 0.55f + base * 0.50f, col, detail);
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
    // Value gate: a sun-bleached coral pastel is reddish but must stay a
    // smooth render, while a {0.42,0.24,0.18} brick is dark enough to course.
    const float wallLuma = dot(baseTint, float3(0.299f, 0.587f, 0.114f));
    const float brickMask = saturate((baseTint.r - baseTint.g) * 2.4f +
                                     (baseTint.r - baseTint.b) * 1.6f) *
                            (1.0f - smoothstep(0.62f, 0.78f, wallLuma));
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
        // A minority of cream / ochre bricks breaks up a uniform red wall.
        const float brickHue = Hash21(floor(brickUV) + 19.7f);
        const float3 brickTone =
            lerp(float3(1.0f, 0.82f, 0.74f), float3(0.90f, 0.96f, 1.0f),
                 step(0.78f, brickHue));
        const float3 brickColour = baseTint * brickVar * brickTone *
                                   lerp(0.58f, 1.0f, brickFace);
        colour = lerp(colour, brickColour, brickMask * 0.75f);
    }

    // Micro-roughness break-up: stucco and concrete are never perfectly
    // smooth, and the high-frequency variation makes grazing sunlight break
    // apart across the surface instead of reading as painted plastic.
    const float micro = ValueNoise(p * 26.0f);
    roughness = clamp(0.78f + stain * 0.14f + (micro - 0.5f) * 0.16f,
                      0.55f, 0.98f);
    return colour;
}

// Miami / Vice-City pastel render. High-value, low-chroma wall tints are
// authored by the generator for the Deco, Art Nouveau and low-rise shop
// blocks; detecting them from the vertex tint avoids a seventh material slot.
// The finish stays matte with a very fine aggregate sparkle so a sunlit pastel
// rolls off through the ACES shoulder instead of clipping to flat white.
float PastelMask(float3 tint)
{
    const float luma = dot(tint, float3(0.299f, 0.587f, 0.114f));
    const float chroma = max(tint.r, max(tint.g, tint.b)) -
                         min(tint.r, min(tint.g, tint.b));
    // Warm coral / peach pastels carry more chroma than a cool seafoam, so
    // they need a wider gate; value alone still separates them from brick.
    const float warm = step(tint.g, tint.r);
    const float chromaGate = lerp(1.0f - smoothstep(0.16f, 0.34f, chroma),
                                  1.0f - smoothstep(0.30f, 0.46f, chroma),
                                  warm);
    return smoothstep(0.70f, 0.84f, luma) * chromaGate;
}

float3 StuccoPastel(float2 uv, float3 baseTint, inout float roughness)
{
    const float fine = ValueNoise(uv * 32.0f);
    const float broad = Fbm2Low(uv * 0.35f + 17.0f);
    float3 colour = baseTint * (0.95f + broad * 0.08f + (fine - 0.5f) * 0.04f);
    roughness = 0.84f + (fine - 0.5f) * 0.05f;
    return colour;
}

// Lit rooms are tagged by the generator with their warm/cool lamp tint in the
// glass vertex colour instead of the dark facade tint. After dusk the pane
// radiates gently from the room behind it; dark panes stay pure reflection.
float3 NightWindowGlow(float3 paneTint, float night, float cavity)
{
    const float signal = saturate((dot(paneTint, float3(0.30f, 0.50f, 0.20f)) -
                                   0.40f) * 2.5f);
    const float3 warm = float3(1.00f, 0.72f, 0.42f);
    const float3 cool = float3(0.55f, 0.76f, 1.00f);
    const float3 lamp = lerp(cool, warm, step(paneTint.b, paneTint.r));
    return lamp * signal * night * cavity * 0.50f;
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
    const int slot = (int)clamp(round(input.col.a), 0.0f, 6.0f);
    float3 N = normalize(input.nrm);
    const float3 V = normalize(CameraPos.xyz - input.wpos);
    const float cameraDistance = length(CameraPos.xyz - input.wpos);

    // v22: concrete / metal micro-grain. One analytic-gradient noise
    // evaluation perturbs the normal so grazing sunlight breaks apart across
    // the facade instead of reading as painted plastic. Faded out with
    // distance where a pixel covers many noise cells (would shimmer).
    if (slot == 0 || slot == 4 || slot == 6)
    {
        const float grainFade = saturate(1.25f - cameraDistance / 280.0f);
        N = normalize(N + ProceduralBumpD(input.uv * 2.2f, 1.0f,
                                           0.55f * grainFade));
    }

    const float3 L = normalize(SunDir.xyz);
    const float3 H = normalize(L + V);
    const float NdotL = saturate(dot(N, L));
    const float NdotV = saturate(dot(N, V));
    const float NdotH = saturate(dot(N, H));

    const float shadow = SampleBuildingShadow(input.wpos, N) *
                         BuildingCloudShadow(input.wpos);

    // Physical hemisphere sky ambient: sky blue from +Y, warm bounce from -Y.
    const float3 ambient = HemisphereAmbient(N, Ambient.rgb);

    float3 albedo = input.col.rgb;
    float roughness = 0.75f;
    float specular = 1.0f;
    float3 emissive = float3(0.0f, 0.0f, 0.0f);
    float glassAmount = 0.0f;
    float3 glassFinal = float3(0.0f, 0.0f, 0.0f);

    // Interior-mapping parameters are hoisted to function scope so both the
    // storefront glass (slot 1) and the recessed loggia glass (slot 5) can
    // share them. Extra2.y carries the authored lit fraction from the editor;
    // Extra3 carries the real architectural bay / floor spacing so the
    // parallax rooms line up with the glazing instead of cutting across it.
    const float litBias = Extra2.y > 0.001f ? saturate(Extra2.y) : 0.55f;
    // Dusk gate shared by lit window panes, loggia rooms and shop signage.
    const float nightF = saturate(1.0f - smoothstep(-0.08f, 0.20f, L.y));
    const float bayX = Extra3.x > 0.5f ? Extra3.x : 3.2f;
    const float bayZ = Extra3.z > 0.5f ? Extra3.z : bayX;
    const float bayWidth = abs(N.z) >= abs(N.x) ? bayX : bayZ;
    const float floorHeight = Extra3.y > 2.0f ? Extra3.y : 4.0f;
    // Fade the expensive interior detail out at distance and at grazing
    // angles where it would alias; the average sky reflection remains.
    const float detail = saturate(1.35f - cameraDistance / 520.0f) *
                         (0.35f + 0.65f * smoothstep(0.03f, 0.45f, NdotV));
    // Analytical loggia cavity AO multiplier applied to the ambient term:
    // 1.0 everywhere except slot 5 (constant deep cavity) and slot 6
    // (uv.x recess ramp), which are handled analytically below.
    float aoMul = 1.0f;

    if (slot == 0)
    {
        // Brick / concrete keep the weathered path; Miami pastel renders take
        // the matte stucco branch. Both are keyed from the authored tint.
        const float pastel = PastelMask(input.col.rgb);
        albedo = pastel > 0.5f
                     ? StuccoPastel(input.uv, input.col.rgb, roughness)
                     : WeatheredConcrete(input.uv, N, input.col.rgb, roughness);
        // Physical albedo clamp in linear space. White concrete still rolls
        // off at 0.72; pastel walls are allowed a higher ceiling so their hue
        // survives the ACES shoulder instead of turning chalk grey.
        const float albedoLuma = dot(albedo, float3(0.299f, 0.587f, 0.114f));
        const float whiteMask = smoothstep(0.60f, 0.80f, albedoLuma);
        const float ceiling = lerp(0.72f, 0.88f, pastel);
        const float floorV = lerp(0.62f, 0.70f, pastel);
        albedo = min(lerp(albedo, clamp(albedo, floorV, ceiling), whiteMask),
                     ceiling);
        specular = lerp(0.6f, 0.45f, pastel);
    }
    else if (slot == 1)
    {
        // litBias / bayWidth / floorHeight / detail are hoisted above.
        if (input.uv.x >= 4096.0f)
        {
            // Balustrade / crown parapet: a plain reflective sheet, not a
            // room. The generator marks this glass with a 4096 U offset.
            albedo = RailingGlass(input.uv, N, V, input.col.rgb, detail);
        }
        else
        {
            const InteriorSample room = InteriorMapping(input.uv, N, V,
                                                        input.col.rgb, litBias,
                                                        detail, bayWidth,
                                                        floorHeight);
            albedo = room.colour;
        }
        emissive = float3(0.0f, 0.0f, 0.0f);
        // GTA-style night windows: lit rooms carry a warm/cool lamp tint in
        // the vertex colour and radiate gently after dusk. Dark panes keep
        // only their analytic sky reflection.
        glassFinal = albedo + NightWindowGlow(input.col.rgb, nightF, 1.0f);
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
        // v22: signage glows harder at night and a few signs flicker subtly.
        const float variation = 0.90f + ValueNoise(input.uv * 1.5f) * 0.18f;
        const float flick = 0.92f + 0.08f * sin(Misc.x * 11.0f +
                                                ValueNoise(input.uv * 3.7f) * 40.0f);
        // Shop lettering and beacons: subtle in daylight, bright after dusk.
        // Still tiny emitters, never glowing wall panels.
        emissive = input.col.rgb * variation * (0.70f + 1.05f * nightF) * flick;
        albedo = input.col.rgb * 0.06f;
        roughness = 0.5f;
        specular = 0.0f;
    }
    else if (slot == 5)
    {
        // TASK 2: Loggia glass - same interior-mapping path as slot 1, but
        // the recessed inner loggia wall reads dark via a constant cavity AO
        // (~0.20) applied both to the glass response and to the ambient term.
        const InteriorSample room = InteriorMapping(input.uv, N, V,
                                                     input.col.rgb, litBias,
                                                     detail, bayWidth,
                                                     floorHeight);
        albedo = room.colour;
        aoMul = 0.20f;
        glassFinal = albedo * aoMul + NightWindowGlow(input.col.rgb, nightF, aoMul);
        glassAmount = 1.0f;
        roughness = 0.08f;
        specular = 1.6f;
    }
    else if (slot == 6)
    {
        // TASK 2: Loggia soffit - a concrete ceiling underside (NOT emissive).
        // uv.x is the recess depth in metres from the outer slab lip:
        // 0 at the lip -> AO 1.0, 1.8 at the inner wall -> AO ~0.20.
        // Only the 0.72 albedo ceiling applies (no white floor lift).
        albedo = WeatheredConcrete(input.uv, N, input.col.rgb, roughness);
        albedo = min(albedo, 0.72f);
        aoMul = lerp(1.0f, 0.20f, smoothstep(0.0f, 1.8f, input.uv.x));
        specular = 0.5f;
    }
    else
    {
        albedo = BrushedMetal(input.uv, input.col.rgb, roughness);
        specular = 1.2f;
    }

    // v22: rain wetness on the solid slots (storm cloud coverage is the
    // shader-visible weather proxy; WeatherSystem.wetness is not wired into
    // FrameCB). Wet concrete / metal darkens and turns glossy, so sun glints
    // and sky streak across the facade after rain. Glass slots are excluded:
    // their Fresnel already carries the reflection response.
    const float wet = WeatherWetness01(SkyParams.w);
    if (slot == 0 || slot == 4 || slot == 6)
    {
        albedo *= lerp(1.0f, 0.68f, wet);
        roughness = lerp(roughness, 0.28f, wet);
        specular = lerp(specular, specular + 0.9f, wet * 0.6f);
    }

    // Cheap architectural crevice AO: grime and occlusion collect near street
    // level and in the panel joints, keeping facades grounded instead of flat.
    // Slots 5/6 are excluded: their loggia AO is handled by aoMul above, so
    // they must not be double-darkened by the street/under-slab rules.
    if (slot == 0 || slot == 4)
    {
        const float cavity = 0.86f + 0.14f * Fbm2Low(input.uv * 1.7f + 4.0f);
        albedo *= cavity;
        // Vertical facades darken toward the pavement and in the band just
        // below every slab / balcony lip. The world height is used, not the
        // per-tier UV, so upper tiers do not get a false street-grime band.
        if (abs(N.y) < 0.5f)
        {
            const float streetAO =
                0.45f + 0.55f * smoothstep(0.0f, 9.0f, input.wpos.y);
            const float pitch = max(Extra3.y, 3.0f);
            const float slabPhase = frac(input.wpos.y / pitch);
            const float underSlab = smoothstep(0.86f, 1.0f, slabPhase);
            const float balconyAO = 1.0f - 0.30f * underSlab;
            albedo *= streetAO * balconyAO;
        }
        // Slab undersides, soffits and balcony ceilings catch almost no sky.
        if (N.y < -0.7f)
            albedo *= 0.55f;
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
                    (SunColor.rgb * NdotL * shadow + ambient * aoMul) *
                    diffFresnel / AG_PI;
    colour += SunColor.rgb * spec * specular * 2.2f;

    // Glass bypasses the generic diffuse/specular response: the interior
    // mapping already produced a bright, physically plausible sky reflection
    // plus room lighting, so a PBR multiply here would only darken it.
    if (slot == 1 || slot == 5)
    {
        colour = glassFinal;
    }

    colour += emissive;
    colour += albedo * ambient * aoMul * (1.0f - shadow) * 0.35f;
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

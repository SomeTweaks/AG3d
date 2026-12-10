// ---------------------------------------------------------------------------
// AG3DCommon.hlsli - shared colour management, noise, sky and fog helpers.
// ---------------------------------------------------------------------------
#ifndef AG3D_COMMON_HLSLI
#define AG3D_COMMON_HLSLI

static const float AG_PI = 3.14159265359f;

// ACES fitted curve (Narkowicz) - good highlight rolloff
float3 ACESFilm(float3 x)
{
    const float a = 2.51f;
    const float b = 0.03f;
    const float c = 2.43f;
    const float d = 0.59f;
    const float e = 0.14f;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

// Uncharted 2 / Hable filmic tonemap - much better contrast and color
// rendition than plain ACES. Used by many AAA games (Uncharted 4, etc.)
float3 Uncharted2Tonemap(float3 x)
{
    const float A = 0.15f;  // shoulder strength
    const float B = 0.50f;  // linear strength
    const float C = 0.10f;  // linear angle
    const float D = 0.20f;  // toe strength
    const float E = 0.02f;  // toe numerator
    const float F = 0.30f;  // toe denominator
    const float W = 11.2f;  // linear white point
    return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
}

float3 Uncharted2Filmic(float3 color, float exposure)
{
    color *= exposure;
    float3 curr = Uncharted2Tonemap(color);
    float3 whiteScale = 1.0f / Uncharted2Tonemap(float3(11.2f, 11.2f, 11.2f));
    return curr * whiteScale;
}

// ASC-CDL color grading: saturation, contrast, and per-channel gain/offset
float3 ColorGrade(float3 color, float saturation, float3 gain, float3 offset)
{
    // Saturation
    float luma = dot(color, float3(0.2126f, 0.7152f, 0.0722f));
    color = lerp(float3(luma, luma, luma), color, saturation);
    // Gain and offset (lift-gamma-gain approximation)
    color = color * gain + offset;
    return color;
}

// ---------------------------------------------------------------------------
// Linear HDR -> display tone map: single-pass ACES filmic (Narkowicz fit of
// the full RRT+ODT, whose output is ALREADY display-referred). v21 applied
// an extra pow(1/2.2) on top, which double-encoded the image: midtones
// washed out grey and sunlit white concrete pinned to a flat 1.0. Applying
// the curve exactly once keeps midtone contrast and lets the ACES shoulder
// roll highlights (sunlit concrete ~0.72 albedo * ~4.6 sun) off smoothly
// below 1.0 instead of hard-clipping to glowing white.
//
// AG_TONEMAP_EXPOSURE_SCALE re-centres the exposure, because the v21
// time-of-day presets were tuned against the old double-gamma curve.
// ---------------------------------------------------------------------------
static const float AG_TONEMAP_EXPOSURE_SCALE = 1.4f;

float3 Tonemap(float3 linearColor, float exposure)
{
    return ACESFilm(max(linearColor, 0.0f) * exposure * AG_TONEMAP_EXPOSURE_SCALE);
}

// ---------------------------------------------------------------------------
// Weather wetness shared by every material shader.
//
// WeatherSystem.wetness is not wired into FrameCB (the editor owns the frame
// constant upload), so the shader-visible rain proxy is the live cloud /
// storm coverage control in SkyParams.w: surfaces only wet up once the sky
// is heavily overcast or stormy (coverage > ~0.4), and dry out again for
// clear weather.
// ---------------------------------------------------------------------------
float WeatherWetness01(float cloudCoverage)
{
    return saturate(smoothstep(0.40f, 0.95f, cloudCoverage));
}

// Temporal film-grain hash: decorrelated per pixel and per frame, so the
// grain animates without a visible lattice pattern.
float HashGrain(float2 pixel, float time)
{
    float h = frac(sin(dot(pixel, float2(12.9898f, 78.233f)) + time * 61.7f) *
                   43758.5453f);
    h = frac(h * 3.1379f +
             frac(dot(pixel + float2(time, -time), float2(39.346f, 11.135f)) *
                  24634.6345f));
    return h;
}

// ---------------------------------------------------------------------------
// Physical hemisphere sky ambient.
//
// Sky-blue irradiance comes from +Y, a subtle warm bounce from -Y, so
// shadowed surfaces stay bright and naturally sky-tinted instead of falling
// to dark muddy grey. The 2.4 lift compensates the 1/PI diffuse division
// used by the PBR materials, keeping shadow fill physically plausible.
// ---------------------------------------------------------------------------
float3 HemisphereAmbient(float3 N, float3 ambient)
{
    const float up = saturate(N.y * 0.5f + 0.5f);
    const float3 skyIrradiance    = float3(0.58f, 0.72f, 1.00f);  // sky blue
    const float3 groundIrradiance = float3(0.46f, 0.38f, 0.27f);  // warm bounce
    return lerp(groundIrradiance, skyIrradiance, up) * ambient * 2.4f;
}

float Hash21(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

float ValueNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0f - 2.0f * f);
    float a = Hash21(i);
    float b = Hash21(i + float2(1.0f, 0.0f));
    float c = Hash21(i + float2(0.0f, 1.0f));
    float d = Hash21(i + float2(1.0f, 1.0f));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float Fbm2(float2 p)
{
    float sum = 0.0f;
    float amplitude = 0.55f;
    [unroll]
    for (int i = 0; i < 5; ++i)
    {
        sum += ValueNoise(p) * amplitude;
        p = p * 2.03f + float2(17.13f, 9.71f);
        amplitude *= 0.5f;
    }
    return sum;
}

// ---------------------------------------------------------------------------
// Gradient-aware noise.
//
// Performance: the old way of deriving a bump map was to evaluate the noise
// field three times (centre, +dx, +dz) and difference the results. With a
// five-octave FBM that is 60 hash evaluations per bump, and the terrain
// shader needed two of them per pixel.
//
// Value noise is a polynomial on each unit cell, so its gradient can be
// evaluated analytically in the same pass that produces the value. That cuts
// the cost of a bump by three times and removes the finite-difference bias.
// ---------------------------------------------------------------------------

// Returns (value, d/dx, d/dy) of the value-noise field at p.
float3 ValueNoiseD(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0f - 2.0f * f);
    float2 du = 6.0f * f * (1.0f - f);
    float a = Hash21(i);
    float b = Hash21(i + float2(1.0f, 0.0f));
    float c = Hash21(i + float2(0.0f, 1.0f));
    float d = Hash21(i + float2(1.0f, 1.0f));
    // Bilinear patch expressed as a bilinear polynomial in u.
    float k1 = b - a;
    float k2 = c - a;
    float k3 = a - b - c + d;
    float value = a + k1 * u.x + k2 * u.y + k3 * u.x * u.y;
    float2 grad = float2(du.x * (k1 + k3 * u.y),
                         du.y * (k2 + k3 * u.x));
    return float3(value, grad.x, grad.y);
}

// Five-octave FBM with the analytic gradient of the whole stack.
// Returns (value, d/dx, d/dy) with respect to the input p.
float3 Fbm2D(float2 p)
{
    float sum = 0.0f;
    float2 grad = float2(0.0f, 0.0f);
    float amplitude = 0.55f;
    // d(octave input)/d(input) - each octave scales the domain by 2.03.
    float chain = 1.0f;
    [unroll]
    for (int i = 0; i < 5; ++i)
    {
        float3 n = ValueNoiseD(p);
        sum += n.x * amplitude;
        grad += n.yz * (amplitude * chain);
        p = p * 2.03f + float2(17.13f, 9.71f);
        amplitude *= 0.5f;
        chain *= 2.03f;
    }
    return float3(sum, grad.x, grad.y);
}

// Four-octave FBM with the analytic gradient. Used for micro-normal detail,
// where the finest octave is below the resolution of the surface anyway.
float3 Fbm2D4(float2 p)
{
    float sum = 0.0f;
    float2 grad = float2(0.0f, 0.0f);
    float amplitude = 0.55f;
    float chain = 1.0f;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float3 n = ValueNoiseD(p);
        sum += n.x * amplitude;
        grad += n.yz * (amplitude * chain);
        p = p * 2.03f + float2(17.13f, 9.71f);
        amplitude *= 0.5f;
        chain *= 2.03f;
    }
    return float3(sum, grad.x, grad.y);
}

// Cheap FBM variants. Lower octave counts are used where the extra detail is
// either faded out with distance or only modulates colour, so the octaves
// are invisible but still cost a full set of hashes per pixel.
float Fbm2Low(float2 p)
{
    float sum = 0.0f;
    float amplitude = 0.55f;
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        sum += ValueNoise(p) * amplitude;
        p = p * 2.03f + float2(17.13f, 9.71f);
        amplitude *= 0.5f;
    }
    return sum;
}

// Two-octave FBM.
//
// The terrain detail stack used three octaves for every layer, which is
// twenty-four hash evaluations per pixel for the two FBM layers alone. The
// third octave of the coarse layer has features around three metres across,
// which is already below a pixel for most of the landscape, so the layers
// were rebuilt with two octaves and the missing octave is faded in with
// distance instead.
float Fbm2Coarse(float2 p)
{
    float sum = 0.0f;
    float amplitude = 0.55f;
    [unroll]
    for (int i = 0; i < 2; ++i)
    {
        sum += ValueNoise(p) * amplitude;
        p = p * 2.03f + float2(17.13f, 9.71f);
        amplitude *= 0.5f;
    }
    return sum;
}

// Analytic sky used by the atmosphere and water reflections. Matching the
// horizon response keeps the distant ocean from exposing a color seam.
float3 SkyRadiance(float3 dir, float3 sunDir, float3 sunColor)
{
    float height = saturate(dir.y);
    float3 zenith = float3(0.018f, 0.068f, 0.18f);
    float3 middle = float3(0.035f, 0.12f, 0.32f);
    float3 horizon = float3(0.09f, 0.22f, 0.58f);
    float3 ground = float3(0.06f, 0.065f, 0.075f);

    float up = pow(height, 0.62f);
    float3 sky = lerp(horizon, middle, saturate(up * 1.45f));
    sky = lerp(sky, zenith, saturate(pow(height, 1.55f)));

    float mu = saturate(dot(dir, sunDir));
    // The integer and half-integer powers are expanded into multiplies.
    // SkyRadiance runs for every terrain and water pixel (it provides the
    // fog colour), so seven transcendental calls per pixel is a measurable
    // cost on a low-end GPU.
    float mu2 = mu * mu;
    float mu4 = mu2 * mu2;
    float mu5 = mu4 * mu;
    float mu8 = mu4 * mu4;
    float mu16 = mu8 * mu8;
    float mu32 = mu16 * mu16;
    float mu64 = mu32 * mu32;
    // Mie forward scattering around the sun.
    sky += sunColor * (mu5 * 0.025f + mu64 * 0.08f);
    // Warm haze hugging the horizon on the sun side.
    float complement = 1.0f - height;
    float complement2 = complement * complement;
    float complement4 = complement2 * complement2;
    float complement8 = complement4 * complement4;
    sky += float3(1.0f, 0.48f, 0.16f) * (mu2 * sqrt(mu)) *
           (complement8 * complement2) * 0.08f;
    // Cool haze opposite the sun keeps the horizon from banding.
    sky += float3(0.16f, 0.26f, 0.36f) *
           (complement8 * complement4 * complement2) * 0.15f;

    if (dir.y < 0.0f)
        sky = lerp(horizon * 0.55f, ground, saturate(-dir.y * 5.0f));

    return sky;
}

// Sky colour used for fog.
//
// Performance: SkyRadiance evaluates the zenith gradient with two pow()
// calls. The fog view direction is almost horizontal (dir.y is around 0.015),
// so those two terms are effectively constants and can be replaced with
// square roots. The function is evaluated for every terrain and water
// pixel, so removing two transcendental calls per pixel is worth it.
float3 FogSkyRadiance(float3 dir, float3 sunDir, float3 sunColor)
{
    const float3 zenith = float3(0.018f, 0.068f, 0.18f);
    const float3 middle = float3(0.035f, 0.12f, 0.32f);
    const float3 horizon = float3(0.09f, 0.22f, 0.58f);
    const float3 ground = float3(0.06f, 0.065f, 0.075f);

    float height = saturate(dir.y);
    float root = sqrt(height);
    float3 sky = lerp(horizon, middle, saturate(root * 1.45f));
    sky = lerp(sky, zenith, saturate(height * root));

    float mu = saturate(dot(dir, sunDir));
    float mu2 = mu * mu;
    float mu4 = mu2 * mu2;
    float mu5 = mu4 * mu;
    float mu8 = mu4 * mu4;
    float mu16 = mu8 * mu8;
    float mu32 = mu16 * mu16;
    float mu64 = mu32 * mu32;
    sky += sunColor * (mu5 * 0.025f + mu64 * 0.08f);

    float complement = 1.0f - height;
    float complement2 = complement * complement;
    float complement4 = complement2 * complement2;
    float complement8 = complement4 * complement4;
    sky += float3(1.0f, 0.48f, 0.16f) * (mu2 * sqrt(mu)) *
           (complement8 * complement2) * 0.08f;
    sky += float3(0.16f, 0.26f, 0.36f) *
           (complement8 * complement4 * complement2) * 0.15f;

    if (dir.y < 0.0f)
        sky = lerp(horizon * 0.55f, ground, saturate(-dir.y * 5.0f));

    return sky;
}

// Exponential height fog with distance falloff.
float HeightFog(float3 worldPos, float3 cameraPos, float density, float heightFalloff)
{
    float3 ray = worldPos - cameraPos;
    float dist = length(ray);
    float falloff = max(heightFalloff, 0.0001f);
    float cameraHeight = max(cameraPos.y, 0.0f);
    float targetHeight = max(worldPos.y, 0.0f);
    float heightDelta = targetHeight - cameraHeight;
    float scaledDelta = heightDelta * falloff;
    float heightIntegral = abs(scaledDelta) > 0.001f
                               ? (1.0f - exp(-scaledDelta)) / scaledDelta
                               : 1.0f;
    float averageHeightDensity = exp(-cameraHeight * falloff) * heightIntegral;
    return saturate(1.0f - exp(-dist * density * averageHeightDensity));
}

// Procedural bump derived from a height field. Returns a world-space offset
// added to the geometric normal.
float3 ProceduralBump(float2 uv, float scale, float strength)
{
    float2 p = uv * scale;
    float h0 = Fbm2(p);
    float hx = Fbm2(p + float2(0.09f, 0.0f));
    float hz = Fbm2(p + float2(0.0f, 0.09f));
    return float3((h0 - hx) * strength, 0.0f, (h0 - hz) * strength);
}

// Analytic-gradient equivalent of ProceduralBump.
//
// The finite-difference version above evaluates the FBM three times. This one
// evaluates it once and uses the analytic gradient, so it is three times
// cheaper. The 0.09 factor reproduces the amplitude of the old version, whose
// sampling step was 0.09 in noise space.
//
// The gradient of a five-octave FBM is noticeably sharper than the
// finite-difference estimate (the finite difference is band-limited by its
// step size). The extra high-frequency detail is desirable for surface
// micro-normals, so the strength is reduced slightly to compensate.
float3 ProceduralBumpD(float2 uv, float scale, float strength)
{
    float3 n = Fbm2D4(uv * scale);
    return float3(-n.y * 0.075f * strength, 0.0f,
                  -n.z * 0.075f * strength);
}

// ---------------------------------------------------------------
// Atmospheric scattering (Rayleigh + Mie + Ozone) - shared
// ---------------------------------------------------------------
float3 RayleighPhase(float cosTheta)
{
    return 0.75f * (1.0f + cosTheta * cosTheta);
}

float3 MiePhase(float cosTheta, float g)
{
    float g2 = g * g;
    float denom = pow(1.0f + g2 - 2.0f * g * cosTheta, 1.5f);
    return (1.0f - g2) / (4.0f * AG_PI * denom);
}

// Spectral Rayleigh scattering coefficients (per meter)
float3 RayleighScattering = float3(5.8f, 13.5f, 33.1f) * 1e-6;
float3 MieScattering = float3(21.0f, 21.0f, 21.0f) * 1e-6; // spectrally flat
float3 OzoneAbsorption = float3(0.6f, 1.8f, 0.1f) * 1e-3; // Chappuis band

// Optical depth integration for single scattering
float3 Transmittance(float3 dir, float3 sunDir, float3 cameraPos, float groundY)
{
    // Rayleigh + Mie + Ozone optical depth to top of atmosphere
    float scaleHeight = 8000.0f;
    float mieScaleHeight = 1200.0f;
    float ozoneScaleHeight = 15000.0f;
    
    float h = max(cameraPos.y, groundY);
    float cosTheta = max(dot(dir, float3(0,1,0)), 0.01f);
    
    // Distance to top of atmosphere
    float R = 6371000.0f;
    float r = R + h;
    float d = -r * cosTheta + sqrt(r * r * cosTheta * cosTheta + 2.0f * R * 100000.0f + 1e10f);
    
    // Optical depth
    float tauR = exp(-h / scaleHeight) * d * 1e-3;
    float tauM = exp(-h / mieScaleHeight) * d * 1e-3;
    float tauO = exp(-h / ozoneScaleHeight) * d * 1e-3;
    
    float3 transmittance = exp(-(RayleighScattering * tauR + MieScattering * tauM + OzoneAbsorption * tauO));
    return saturate(transmittance);
}

// Single scattering radiance
float3 SingleScattering(float3 dir, float3 sunDir, float3 sunColor, float3 cameraPos, float groundY)
{
    float cosTheta = dot(dir, sunDir);
    float3 rayleighPhase = RayleighPhase(cosTheta);
    float3 miePhase = MiePhase(cosTheta, 0.76f);
    
    float3 transmittance = Transmittance(dir, sunDir, cameraPos, groundY);
    float3 sunTransmittance = Transmittance(sunDir, sunDir, cameraPos, groundY);
    
    float3 scattering = RayleighScattering * rayleighPhase + MieScattering * miePhase;
    float3 radiance = sunColor * scattering * transmittance * sunTransmittance * 1000.0f;
    
    return saturate(radiance);
}

// Multiple scattering approximation (diffuse sky)
float3 MultipleScattering(float3 dir, float3 sunDir, float3 sunColor, float height)
{
    float mu = saturate(dir.y);
    float muS = saturate(sunDir.y);
    
    // Ambient sky color from multiple scattering
    float3 zenith = float3(0.012f, 0.045f, 0.15f);
    float3 horizon = float3(0.45f, 0.55f, 0.75f);
    float3 sky = lerp(horizon, zenith, pow(mu, 0.6f));
    
    // Sun glow
    float cosTheta = saturate(dot(dir, sunDir));
    sky += sunColor * (pow(cosTheta, 5.0f) * 0.08f + pow(cosTheta, 64.0f) * 0.6f);
    
    // Warm horizon tint
    sky += float3(1.0f, 0.4f, 0.12f) * pow(cosTheta, 2.0f) * pow(1.0f - mu, 8.0f) * 0.4f;
    
    return sky;
}

#endif // AG3D_COMMON_HLSLI

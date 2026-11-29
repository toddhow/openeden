// The physical atmosphere's compute passes, in Slang (task 0364d1, stage D1 of the Community Shaders parity plan;
// decision 0009: new shaders are written in Slang; ideas only, no code of another project). The method is the one of
// Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique" (EGSR 2020) with Bruneton and
// Neyret's transmittance table; the maths, the constants and the texture parametrisations are explained in
// components/render/physicalatmospheremath.hpp (the CPU twin: change both together; a test reads the constants below
// back). Five compute entries over one descriptor set (Render::PhysicalAtmospherePass,
// components/render/physicalatmosphere.cpp):
//
//   transmittanceMain  256 x 64: the share of the sun's light that reaches height r along a direction (per colour).
//   multiScatterMain   32 x 32: the light that has scattered more than once, as a source (a geometric series with
//                      the share of light that scatters again), for a sun height and an altitude.
//   skyViewMain        192 x 108: the sky radiance for every direction from the camera's height, stored relative to the
//                      sun's azimuth, so it only changes when the sun, the height or the aerosols do.
//   aerialMain         64 x 64 threads, each walking 32 slices of a volume: the light scattered in front of a surface
//                      at a distance along the pixel's ray, and the share of the surface's light that gets through.
//   applyMain          full size: reads the HDR scene and its linear depth and writes the scene with the aerial
//                      perspective applied (sky pixels, depth 0, are left alone: the sky dome draws the sky view).
//
// All radiance is for a sun illuminance of 1; the CPU scales it (params.a.z).
//
// Compiled with: -profile spirv_1_0 -matrix-layout-column-major.

// ---- physicalatmospheremath.hpp constants ----
static const float BOTTOM_RADIUS = 6360.0;
static const float TOP_RADIUS = 6460.0;
static const float RAYLEIGH_R = 0.005802;
static const float RAYLEIGH_G = 0.013558;
static const float RAYLEIGH_B = 0.0331;
static const float RAYLEIGH_SCALE_HEIGHT = 8.0;
static const float MIE_SCATTERING = 0.003996;
static const float MIE_ABSORPTION = 0.0044;
static const float MIE_SCALE_HEIGHT = 1.2;
static const float MIE_G = 0.8;
static const float OZONE_R = 0.00065;
static const float OZONE_G = 0.001881;
static const float OZONE_B = 0.000085;
static const float OZONE_CENTRE = 25.0;
static const float OZONE_HALF_WIDTH = 15.0;
static const float GROUND_ALBEDO = 0.3;
static const int TRANSMITTANCE_WIDTH = 256;
static const int TRANSMITTANCE_HEIGHT = 64;
static const int MULTI_SCATTER_SIZE = 32;
static const int MULTI_SCATTER_DIRECTIONS = 64;
static const int SKY_VIEW_WIDTH = 192;
static const int SKY_VIEW_HEIGHT = 108;
static const int AP_WIDTH = 64;
static const int AP_HEIGHT = 64;
static const int AP_SLICES = 32;
static const float AP_NEAR_KM = 0.02;
static const float AP_FAR_KM = 200.0;
static const float NIGHT_FULL_DEGREES = -9.0;
static const float NIGHT_NONE_DEGREES = -3.0;

// ---- heightfog.hpp constants (task 0388) ----
static const float HF_MAX_START_EXPONENT = 3.0;
static const float HF_MIN_START_EXPONENT = -30.0;
static const float HF_MAX_RAY_EXPONENT = 6.0;
static const float HF_MIN_RAY_EXPONENT = -30.0;
static const float HF_MIST_MIN_SLOPE = 0.01;
static const float HF_MIST_MAX_SLOPE = 0.1;
static const float HF_MIST_LENGTH_KM = 40.0;

static const float PI = 3.14159265358979;

struct Params
{
    float4 a; // x camera radius (km), y aerosol scale, z sun illuminance scale, w sin(sun elevation)
    float4 sun; // xyz: the sun's direction (world, z up, unit)
    float4 forward; // xyz: the camera's forward axis (world, unit); w: scene width
    float4 ap; // x km per game unit, y aerial perspective strength (0: off), z night weight, w scene height
    float4 night; // rgb: the weather's night fog colour (linear)
    float4x4 invViewProjection; // clip to the camera-relative world (rotation only)
    float4 hf0; // height fog (built into the aerial volume by aerialMain): x ground density per game unit (0: off), y 1 / scale height, z camera height above the ground, w the most it can cover
    float4 hf1; // y: 1 for the distance debug view (task 0404 stage 2); x: 1 when the aerial perspective is applied in the forward shaders (task 0404): this pass is then not run at all (the height fog's mist is in the aerial volume since stage 5)
};

[[vk::binding(0, 0)]] ConstantBuffer<Params> params;
[[vk::binding(1, 0)]] [format("rgba16f")] RWTexture2D<float4> transmittanceStore;
[[vk::binding(2, 0)]] Sampler2D transmittanceTex;
[[vk::binding(3, 0)]] [format("rgba16f")] RWTexture2D<float4> multiScatterStore;
[[vk::binding(4, 0)]] Sampler2D multiScatterTex;
[[vk::binding(5, 0)]] [format("rgba16f")] RWTexture2D<float4> skyViewStore;
[[vk::binding(6, 0)]] [format("rgba16f")] RWTexture3D<float4> aerialStore;
[[vk::binding(7, 0)]] Sampler3D aerialTex;
[[vk::binding(8, 0)]] Sampler2D sceneColor;
[[vk::binding(9, 0)]] Sampler2D linearDepth;
[[vk::binding(10, 0)]] [format("rgba16f")] RWTexture2D<float4> sceneStore;

// ---- the medium ----

float3 rayleighScattering()
{
    return float3(RAYLEIGH_R, RAYLEIGH_G, RAYLEIGH_B);
}

float3 extinctionAt(float altitude, float mieScale)
{
    float mie = (MIE_SCATTERING + MIE_ABSORPTION) * exp(-altitude / MIE_SCALE_HEIGHT) * mieScale;
    float air = exp(-altitude / RAYLEIGH_SCALE_HEIGHT);
    float ozone = max(0.0, 1.0 - abs(altitude - OZONE_CENTRE) / OZONE_HALF_WIDTH);
    return rayleighScattering() * air + float3(mie, mie, mie) + float3(OZONE_R, OZONE_G, OZONE_B) * ozone;
}

float rayleighPhase(float c)
{
    return 3.0 / (16.0 * PI) * (1.0 + c * c);
}

float miePhase(float c, float g)
{
    float g2 = g * g;
    float k = 3.0 / (8.0 * PI) * (1.0 - g2) / (2.0 + g2);
    float d = 1.0 + g2 - 2.0 * g * c;
    return k * (1.0 + c * c) / (d * sqrt(max(d, 1e-6)));
}

// ---- rays and the planet ----

float distanceToTop(float r, float mu)
{
    float discriminant = r * r * (mu * mu - 1.0) + TOP_RADIUS * TOP_RADIUS;
    return max(0.0, -r * mu + sqrt(max(discriminant, 0.0)));
}

bool rayHitsGround(float r, float mu)
{
    return mu < 0.0 && r * r * (mu * mu - 1.0) + BOTTOM_RADIUS * BOTTOM_RADIUS >= 0.0;
}

float distanceToGround(float r, float mu)
{
    float discriminant = r * r * (mu * mu - 1.0) + BOTTOM_RADIUS * BOTTOM_RADIUS;
    return max(0.0, -r * mu - sqrt(max(discriminant, 0.0)));
}

// ---- texture parametrisations ----

float unitToTexel(float x, int size)
{
    return (x * float(size - 1) + 0.5) / float(size);
}

float texelToUnit(float uv, int size)
{
    return (uv * float(size) - 0.5) / float(size - 1);
}

float2 transmittanceUv(float r, float mu)
{
    float H = sqrt(TOP_RADIUS * TOP_RADIUS - BOTTOM_RADIUS * BOTTOM_RADIUS);
    float rho = sqrt(max(r * r - BOTTOM_RADIUS * BOTTOM_RADIUS, 0.0));
    float d = distanceToTop(r, mu);
    float dMin = TOP_RADIUS - r;
    float dMax = rho + H;
    float xMu = dMax > dMin ? (d - dMin) / (dMax - dMin) : 0.0;
    float xR = rho / H;
    return float2(unitToTexel(clamp(xMu, 0.0, 1.0), TRANSMITTANCE_WIDTH),
        unitToTexel(clamp(xR, 0.0, 1.0), TRANSMITTANCE_HEIGHT));
}

void transmittanceFromUv(float2 uv, out float r, out float mu)
{
    float H = sqrt(TOP_RADIUS * TOP_RADIUS - BOTTOM_RADIUS * BOTTOM_RADIUS);
    float xMu = texelToUnit(uv.x, TRANSMITTANCE_WIDTH);
    float xR = texelToUnit(uv.y, TRANSMITTANCE_HEIGHT);
    float rho = H * xR;
    r = sqrt(rho * rho + BOTTOM_RADIUS * BOTTOM_RADIUS);
    float dMin = TOP_RADIUS - r;
    float dMax = rho + H;
    float d = dMin + xMu * (dMax - dMin);
    mu = d > 1e-4 ? (H * H - rho * rho - d * d) / (2.0 * r * d) : 1.0;
    mu = clamp(mu, -1.0, 1.0);
}

void skyViewFromUv(float r, float2 uv, out float zenithCos, out float azimuthCos)
{
    float phi = asin(clamp(BOTTOM_RADIUS / max(r, BOTTOM_RADIUS), 0.0, 1.0));
    float horizonAngle = PI - phi;
    float u = clamp(texelToUnit(uv.x, SKY_VIEW_WIDTH), 0.0, 1.0);
    float v = clamp(texelToUnit(uv.y, SKY_VIEW_HEIGHT), 0.0, 1.0);
    float theta;
    if (v < 0.5)
    {
        float t = 1.0 - 2.0 * v;
        theta = horizonAngle * (1.0 - t * t);
    }
    else
    {
        float t = 2.0 * v - 1.0;
        theta = horizonAngle + phi * t * t;
    }
    zenithCos = cos(theta);
    azimuthCos = cos(PI * u * u);
}

float2 skyViewUv(float r, float zenithCos, float azimuthCos)
{
    float phi = asin(clamp(BOTTOM_RADIUS / max(r, BOTTOM_RADIUS), 0.0, 1.0));
    float horizonAngle = PI - phi;
    float theta = acos(clamp(zenithCos, -1.0, 1.0));
    float v;
    if (theta <= horizonAngle)
    {
        float coord = horizonAngle > 0.0 ? theta / horizonAngle : 0.0;
        v = 0.5 * (1.0 - sqrt(max(1.0 - coord, 0.0)));
    }
    else
    {
        float coord = phi > 0.0 ? (theta - horizonAngle) / phi : 0.0;
        v = 0.5 + 0.5 * sqrt(clamp(coord, 0.0, 1.0));
    }
    float psi = acos(clamp(azimuthCos, -1.0, 1.0));
    float u = sqrt(psi / PI);
    return float2(unitToTexel(u, SKY_VIEW_WIDTH), unitToTexel(v, SKY_VIEW_HEIGHT));
}

float3 sphereDirection(int i, int n)
{
    float z = 1.0 - 2.0 * (float(i) + 0.5) / float(n);
    float s = sqrt(max(0.0, 1.0 - z * z));
    float a = 2.39996323 * float(i);
    return float3(s * cos(a), s * sin(a), z);
}

float apSliceDistance(int slice)
{
    return AP_NEAR_KM * pow(AP_FAR_KM / AP_NEAR_KM, float(slice) / float(AP_SLICES - 1));
}

float apSliceCoordinate(float distanceKm)
{
    return float(AP_SLICES - 1) * log(max(distanceKm, 1e-9) / AP_NEAR_KM) / log(AP_FAR_KM / AP_NEAR_KM);
}

// ---- lookups ----

float3 transmittanceLookup(float r, float mu)
{
    return transmittanceTex.SampleLevel(transmittanceUv(r, mu), 0.0).rgb;
}

// The multiple scattering table: x the sun's zenith cosine, y the height in the air.
float3 multiScatterLookup(float r, float sunCos)
{
    float x = clamp(sunCos * 0.5 + 0.5, 0.0, 1.0);
    float y = clamp((r - BOTTOM_RADIUS) / (TOP_RADIUS - BOTTOM_RADIUS), 0.0, 1.0);
    float2 uv = float2(unitToTexel(x, MULTI_SCATTER_SIZE), unitToTexel(y, MULTI_SCATTER_SIZE));
    return multiScatterTex.SampleLevel(uv, 0.0).rgb;
}

float3 safeDivide(float3 a, float3 b)
{
    return float3(b.x > 1e-9 ? a.x / b.x : 0.0, b.y > 1e-9 ? a.y / b.y : 0.0, b.z > 1e-9 ? a.z / b.z : 0.0);
}

// Single scattering plus the multiple scattering source along the part of the ray between t0 and t1 (kilometres from
// `origin`), in `steps` steps. L gains the light scattered towards the start, T loses what the segment takes out.
void integrateSegment(float3 origin, float3 dir, float t0, float t1, float3 sun, float mieScale, int steps,
    inout float3 L, inout float3 T)
{
    float cosView = dot(dir, sun);
    float phaseR = rayleighPhase(cosView);
    float phaseM = miePhase(cosView, MIE_G);
    float dt = (t1 - t0) / float(steps);
    for (int i = 0; i < steps; ++i)
    {
        float t = t0 + (float(i) + 0.5) * dt;
        float3 q = origin + dir * t;
        float rq = length(q);
        float altitude = max(rq - BOTTOM_RADIUS, 0.0);
        float sunCos = dot(q / rq, sun);
        float3 sR = rayleighScattering() * exp(-altitude / RAYLEIGH_SCALE_HEIGHT);
        float sM = MIE_SCATTERING * exp(-altitude / MIE_SCALE_HEIGHT) * mieScale;
        float3 extinction = extinctionAt(altitude, mieScale);
        float3 sunLight = transmittanceLookup(rq, sunCos);
        float lit = rayHitsGround(rq, sunCos) ? 0.0 : 1.0;
        float3 source = (sR * phaseR + float3(sM, sM, sM) * phaseM) * sunLight * lit
            + multiScatterLookup(rq, sunCos) * (sR + float3(sM, sM, sM));
        float3 stepT = exp(-extinction * dt);
        L += T * safeDivide(source - source * stepT, extinction);
        T *= stepT;
    }
}

// ---- the passes ----

[shader("compute")]
[numthreads(8, 8, 1)]
void transmittanceMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uint(TRANSMITTANCE_WIDTH) || id.y >= uint(TRANSMITTANCE_HEIGHT))
        return;
    float2 uv = (float2(id.xy) + 0.5) / float2(TRANSMITTANCE_WIDTH, TRANSMITTANCE_HEIGHT);
    float r, mu;
    transmittanceFromUv(uv, r, mu);
    float length_ = distanceToTop(r, mu);
    const int steps = 64;
    float3 depth = float3(0.0, 0.0, 0.0);
    float previous = 0.0;
    for (int i = 0; i < steps; ++i)
    {
        // Samples gather near the start, where the air is thick: t = length * u^2 at the middle of each interval.
        float u0 = float(i) / float(steps);
        float u1 = float(i + 1) / float(steps);
        float t0 = length_ * u0 * u0;
        float t1 = length_ * u1 * u1;
        float t = 0.5 * (t0 + t1);
        float radius = sqrt(max(r * r + t * t + 2.0 * r * t * mu, 0.0));
        depth += extinctionAt(radius - BOTTOM_RADIUS, params.a.y) * (t1 - t0);
    }
    transmittanceStore[int2(id.xy)] = float4(exp(-depth), 1.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void multiScatterMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uint(MULTI_SCATTER_SIZE) || id.y >= uint(MULTI_SCATTER_SIZE))
        return;
    float2 uv = (float2(id.xy) + 0.5) / float(MULTI_SCATTER_SIZE);
    float sunCos = clamp(texelToUnit(uv.x, MULTI_SCATTER_SIZE) * 2.0 - 1.0, -1.0, 1.0);
    float r = BOTTOM_RADIUS + clamp(texelToUnit(uv.y, MULTI_SCATTER_SIZE), 0.0, 1.0) * (TOP_RADIUS - BOTTOM_RADIUS);
    r = max(r, BOTTOM_RADIUS + 0.0005);
    float3 position = float3(0.0, 0.0, r);
    float3 sun = float3(sqrt(max(0.0, 1.0 - sunCos * sunCos)), 0.0, sunCos);
    const int steps = 20;
    float3 lumSum = float3(0.0, 0.0, 0.0);
    float3 fSum = float3(0.0, 0.0, 0.0);
    for (int d = 0; d < MULTI_SCATTER_DIRECTIONS; ++d)
    {
        float3 dir = sphereDirection(d, MULTI_SCATTER_DIRECTIONS);
        float mu = dir.z;
        bool hitsGround = rayHitsGround(r, mu);
        float tMax = hitsGround ? distanceToGround(r, mu) : distanceToTop(r, mu);
        float3 L = float3(0.0, 0.0, 0.0);
        float3 F = float3(0.0, 0.0, 0.0);
        float3 throughput = float3(1.0, 1.0, 1.0);
        for (int i = 0; i < steps; ++i)
        {
            float u0 = float(i) / float(steps);
            float u1 = float(i + 1) / float(steps);
            float t0 = tMax * u0 * u0;
            float t1 = tMax * u1 * u1;
            float t = 0.5 * (t0 + t1);
            float dt = t1 - t0;
            float3 q = position + dir * t;
            float rq = length(q);
            float altitude = max(rq - BOTTOM_RADIUS, 0.0);
            float qSunCos = dot(q / rq, sun);
            float3 sR = rayleighScattering() * exp(-altitude / RAYLEIGH_SCALE_HEIGHT);
            float sM = MIE_SCATTERING * exp(-altitude / MIE_SCALE_HEIGHT) * params.a.y;
            float3 scatter = sR + float3(sM, sM, sM);
            float3 extinction = extinctionAt(altitude, params.a.y);
            float3 stepT = exp(-extinction * dt);
            float lit = rayHitsGround(rq, qSunCos) ? 0.0 : 1.0;
            float3 sunLight = transmittanceLookup(rq, qSunCos);
            // Isotropic phase: 1 / (4 pi).
            float3 source = scatter * sunLight * lit / (4.0 * PI);
            L += throughput * safeDivide(source - source * stepT, extinction);
            F += throughput * safeDivide(scatter - scatter * stepT, extinction);
            throughput *= stepT;
        }
        if (hitsGround)
        {
            float3 g = position + dir * tMax;
            float groundSunCos = dot(normalize(g), sun);
            float3 sunLight = transmittanceLookup(BOTTOM_RADIUS, groundSunCos);
            L += throughput * sunLight * saturate(groundSunCos) * GROUND_ALBEDO / PI;
        }
        lumSum += L;
        fSum += F;
    }
    float3 L2 = lumSum / float(MULTI_SCATTER_DIRECTIONS);
    float3 f = fSum / float(MULTI_SCATTER_DIRECTIONS);
    float3 psi = L2 / (float3(1.0, 1.0, 1.0) - min(f, float3(0.99, 0.99, 0.99)));
    multiScatterStore[int2(id.xy)] = float4(psi, 1.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void skyViewMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uint(SKY_VIEW_WIDTH) || id.y >= uint(SKY_VIEW_HEIGHT))
        return;
    float2 uv = (float2(id.xy) + 0.5) / float2(SKY_VIEW_WIDTH, SKY_VIEW_HEIGHT);
    float r = params.a.x;
    float zenithCos, azimuthCos;
    skyViewFromUv(r, uv, zenithCos, azimuthCos);
    float sinTheta = sqrt(max(0.0, 1.0 - zenithCos * zenithCos));
    float sinPsi = sqrt(max(0.0, 1.0 - azimuthCos * azimuthCos));
    float3 dir = float3(sinTheta * azimuthCos, sinTheta * sinPsi, zenithCos);
    float sunZenithCos = clamp(params.a.w, -1.0, 1.0);
    float3 sun = float3(sqrt(max(0.0, 1.0 - sunZenithCos * sunZenithCos)), 0.0, sunZenithCos);
    float3 origin = float3(0.0, 0.0, r);
    bool hitsGround = rayHitsGround(r, zenithCos);
    float tMax = hitsGround ? distanceToGround(r, zenithCos) : distanceToTop(r, zenithCos);
    float3 L = float3(0.0, 0.0, 0.0);
    float3 T = float3(1.0, 1.0, 1.0);
    const int segments = 32;
    for (int i = 0; i < segments; ++i)
    {
        float u0 = float(i) / float(segments);
        float u1 = float(i + 1) / float(segments);
        integrateSegment(origin, dir, tMax * u0 * u0, tMax * u1 * u1, sun, params.a.y, 1, L, T);
    }
    if (hitsGround)
    {
        float3 g = origin + dir * tMax;
        float groundSunCos = dot(normalize(g), sun);
        float3 sunLight = transmittanceLookup(BOTTOM_RADIUS, groundSunCos);
        L += T * sunLight * saturate(groundSunCos) * GROUND_ALBEDO / PI;
    }
    skyViewStore[int2(id.xy)] = float4(L, (T.x + T.y + T.z) / 3.0);
}

// The view ray through a pixel's centre (uv in 0..1), camera relative, unit length.
float3 pixelRay(float2 uv)
{
    float2 ndc = uv * 2.0 - 1.0;
    float4 h = mul(params.invViewProjection, float4(ndc, 0.5, 1.0));
    return normalize(h.xyz / h.w);
}

// The height fog's mist (task 0388, merged into the volume by task 0404 stage 5; C++ twin Render::HeightFog and
// Render::PhysicalAtmosphere::addMist). The share of light the mist lets through along a ray that rises dz per unit of
// length, over distanceKm of it.
float mistTransmittanceAt(float dirZ, float distanceKm)
{
    float distanceUnits = distanceKm / params.ap.x;
    float invHeight = params.hf0.y;
    float a0 = clamp(-params.hf0.z * invHeight, HF_MIN_START_EXPONENT, HF_MAX_START_EXPONENT);
    float k = dirZ * invHeight;
    float kd = k * distanceUnits;
    float integral = abs(kd) < 1e-4 ? distanceUnits : (1.0 - exp(clamp(-kd, HF_MIN_RAY_EXPONENT, HF_MAX_RAY_EXPONENT))) / k;
    float tau = params.hf0.x * exp(a0) * integral;
    return 1.0 - params.hf0.w * (1.0 - exp(-max(tau, 0.0)));
}

// The mist's own light for a sun illuminance of 1, per unit of what it blocks: the air's in-scattered light along a nearly
// level ray in this direction (the volume's own rays below the horizon now go on past the planet's sphere, task 0421, but the
// level ray is what the mist lies along), so it is warm toward a low sun. The weather's night colour comes back through the volume's night term.
float3 mistLightFor(float3 dir, float3 sun)
{
    float3 mistDir = normalize(float3(dir.xy, clamp(dir.z, HF_MIST_MIN_SLOPE, HF_MIST_MAX_SLOPE)));
    float3 mistL = float3(0.0, 0.0, 0.0);
    float3 mistT = float3(1.0, 1.0, 1.0);
    integrateSegment(float3(0.0, 0.0, params.a.x), mistDir, 0.0, HF_MIST_LENGTH_KM, sun, params.a.y, 4, mistL, mistT);
    float mistBlock = 1.0 - (mistT.x + mistT.y + mistT.z) / 3.0;
    return mistL / max(mistBlock, 0.02);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void aerialMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= uint(AP_WIDTH) || id.y >= uint(AP_HEIGHT))
        return;
    if (params.ap.y <= 0.0)
    {
        for (int s = 0; s < AP_SLICES; ++s)
            aerialStore[int3(id.xy, s)] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / float2(AP_WIDTH, AP_HEIGHT);
    float3 dir = pixelRay(uv);
    float3 origin = float3(0.0, 0.0, params.a.x);
    float3 sun = normalize(params.sun.xyz);
    // Task 0421: the air goes on past the planet's sphere. The sphere is sea level (z = 0) and the camera is held 2 m
    // above it, so in a world whose ground lies far from z = 0 (Skyrim: Whiterun's plain is near -4,800) every downward
    // ray met it within a few hundred units and the haze stopped there. The pixel's own depth (a slice of this volume) ends
    // the ray at the real surface; below the sphere the air has the density of its surface (`altitude` is clamped at 0).
    // params.hf1.z = 1 gives the old clip at the sphere (a developer aid, OPENEDEN_AERIAL_SPHERE_CLIP).
    float tGround = params.hf1.z > 0.5 && rayHitsGround(params.a.x, dir.z) ? distanceToGround(params.a.x, dir.z) : 1e9;
    float3 L = float3(0.0, 0.0, 0.0);
    float3 T = float3(1.0, 1.0, 1.0);
    float previous = 0.0;
    // Task 0404 stage 5: the height fog's mist is part of this volume, so one transmittance and one in-scattered
    // light drive the surface, the sun shafts and the mist (the apply pass no longer does the mist).
    bool mistOn = params.hf0.x > 0.0;
    float3 mistLight = mistOn ? mistLightFor(dir, sun) : float3(0.0, 0.0, 0.0);
    for (int s = 0; s < AP_SLICES; ++s)
    {
        float sliceEnd = min(apSliceDistance(s), tGround);
        if (sliceEnd > previous)
            integrateSegment(origin, dir, previous, sliceEnd, sun, params.a.y, 3, L, T);
        previous = max(previous, sliceEnd);
        float3 stored = L;
        float meanT = (T.x + T.y + T.z) / 3.0;
        // The last slice is also what the sky layers read as "the sky's light in this direction" (lib/view/aerial.slang
        // aerialSkyRadiance, task 0404 stage 4): no geometry reaches it (about 148 km and more), so it keeps the air alone
        // and the cloud dome, the cirrus and the cloud fade do not take the ground mist's light.
        if (mistOn && s < AP_SLICES - 1)
        {
            // The mist lies in front of the air: it dims what the air scattered and adds its own light (the
            // arithmetic the apply pass had: lerp(hazed, mist, opacity)). C++ twin: Render::PhysicalAtmosphere::addMist.
            // It is measured along the slice's own distance and tied to the real ground (hf0.z), not to the sphere.
            float mistT = mistTransmittanceAt(dir.z, apSliceDistance(s));
            stored = L * mistT + mistLight * (1.0 - mistT);
            meanT *= mistT;
        }
        aerialStore[int3(id.xy, s)] = float4(stored, meanT);
    }
}

[shader("compute")]
[numthreads(16, 16, 1)]
void applyMain(uint3 id : SV_DispatchThreadID)
{
    int2 size = int2(int(params.forward.w), int(params.ap.w));
    if (int(id.x) >= size.x || int(id.y) >= size.y)
        return;
    float3 colour = sceneColor.Load(int3(int2(id.xy), 0)).rgb;
    float depth = linearDepth.Load(int3(int2(id.xy), 0)).r;
    if (params.ap.y <= 0.0 || !(depth > 0.0))
    {
        sceneStore[int2(id.xy)] = float4(colour, 1.0);
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / float2(size);
    float3 dir = pixelRay(uv);
    float along = max(dot(dir, normalize(params.forward.xyz)), 1e-3);
    float3 result = colour;
    // Task 0404: with the composition in the forward shaders the scene already has its aerial perspective.
    if (params.hf1.x < 0.5)
    {
        float distanceKm = depth / along * params.ap.x;
        float coordinate = clamp(apSliceCoordinate(distanceKm), 0.0, float(AP_SLICES - 1));
        if (params.hf1.y > 0.5)
        {
            // Task 0404 stage 2: the distance debug view (twin of aerialDebugDepthColour in lib/view/aerial.slang).
            float t = saturate(coordinate / float(AP_SLICES - 1));
            sceneStore[int2(id.xy)] = float4(t, 1.0 - abs(2.0 * t - 1.0), 1.0 - t, 1.0);
            return;
        }
        float4 v = aerialTex.SampleLevel(float3(uv, (coordinate + 0.5) / float(AP_SLICES)), 0.0);
        // Nearer than the first slice: fade in from nothing.
        v = lerp(float4(0.0, 0.0, 0.0, 1.0), v, saturate(distanceKm / AP_NEAR_KM));
        float3 scattered = v.rgb * params.a.z + params.night.rgb * (1.0 - v.a) * params.ap.z;
        result = colour * v.a + scattered;
    }
    // Task 0404 stage 5: the height fog is in the aerial volume (aerialMain), so one lookup hazes the pixel and the mist.
    sceneStore[int2(id.xy)] = float4(lerp(colour, result, saturate(params.ap.y)), 1.0);
}

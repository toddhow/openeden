#ifndef OPENEDEN_RENDER_PHYSICALATMOSPHEREMATH_H
#define OPENEDEN_RENDER_PHYSICALATMOSPHEREMATH_H

// OpenEden (task 0364d1): the maths of the physical atmosphere, stage D1 of the Community Shaders parity plan. No game
// types. The CPU reference of what files/shaders/comp/physicalatmosphere/physicalatmosphere.slang computes on the GPU
// (its constants are read back by a test: change both together), and the small decisions the renderer makes on the CPU.
//
// The idea in plain words: a planet with a layer of air round it. Light from the sun crosses the air and some of it is
// scattered towards the eye (that is the sky) or taken out of the beam (that is why a low sun is red and why far hills
// are blue). Three kinds of particles do it: air molecules (Rayleigh: blue scatters most), aerosols (Mie: haze and
// dust, scatter all colours alike and mostly forward) and ozone (takes out some red and green, does not scatter). The
// sky for every direction is an integral along the ray; the LUTs of the shader store the parts that do not change fast:
//   - transmittance:  how much of the sun's light reaches height r along a direction with cosine mu to the zenith;
//   - multiple scattering: the light that has scattered more than once, as an extra source;
//   - sky view: the radiance seen in every direction from the camera's height (stored relative to the sun's azimuth);
//   - aerial perspective: for every pixel's ray and a set of distances, the light scattered in front of the surface and
//     how much of the surface's own light gets through.
//
// Sources, reimplemented from the published papers (no code taken from anyone):
//  - Sebastien Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique", Eurographics
//    Symposium on Rendering 2020: the LUT set, the sky view's non-linear parametrisation (the horizon on the middle
//    row), the multiple scattering approximation (a geometric series with the fraction of light that scatters again)
//    and the aerial perspective volume. The coefficients below are the earth-like ones the paper lists.
//  - Eric Bruneton and Fabrice Neyret, "Precomputed Atmospheric Scattering", Eurographics Symposium on Rendering 2008:
//    the transmittance table's parametrisation (the distance to the top of the air, scaled between its smallest and
//    largest value for the height).
//  - Cornette and Shanks (1992) for the aerosol phase function, the usual Rayleigh phase function for the air.
//
// Units: kilometres in the atmosphere. The game's world is small (a unit is 1.4 cm), so a world scale multiplies
// distances and heights when they are turned into kilometres (`kmPerUnit`).

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

#include <vsg/maths/vec2.h>
#include <vsg/maths/vec3.h>
#include <vsg/maths/vec4.h>

#include <components/render/aerialmath.hpp>

namespace Render::PhysicalAtmosphere
{
    constexpr float pi = 3.14159265358979f;

    // The planet and its air (kilometres).
    constexpr float bottomRadiusKm = 6360.f;
    constexpr float topRadiusKm = 6460.f;

    // Rayleigh scattering of the air, per kilometre at sea level, for red, green and blue.
    constexpr vsg::vec3 rayleighScattering{ 0.005802f, 0.013558f, 0.0331f };
    constexpr float rayleighScaleHeightKm = 8.f;
    // Aerosols: scattering and absorption per kilometre at sea level (the same for every colour).
    constexpr float mieScatteringPerKm = 0.003996f;
    constexpr float mieAbsorptionPerKm = 0.00440f;
    constexpr float mieScaleHeightKm = 1.2f;
    // The aerosols' phase function asymmetry (positive: mostly forward).
    constexpr float mieAsymmetry = 0.8f;
    // Ozone absorbs (it does not scatter), in a tent-shaped layer.
    constexpr vsg::vec3 ozoneAbsorption{ 0.000650f, 0.001881f, 0.000085f };
    constexpr float ozoneCentreKm = 25.f;
    constexpr float ozoneHalfWidthKm = 15.f;
    // How much of the light the ground sends back (a diffuse ground).
    constexpr float groundAlbedo = 0.3f;

    // The sizes of the images.
    constexpr int transmittanceWidth = 256;
    constexpr int transmittanceHeight = 64;
    constexpr int multiScatterSize = 32;
    constexpr int multiScatterDirections = 64;
    constexpr int skyViewWidth = 192;
    constexpr int skyViewHeight = 108;
    constexpr int apWidth = 64;
    constexpr int apHeight = 64;
    constexpr int apSlices = 32;
    // The aerial perspective volume's depth range, in kilometres, spread logarithmically over the slices.
    constexpr float apNearKm = 0.02f;
    constexpr float apFarKm = 200.f;

    // The sky at night: the weather's own night colours return below -3 degrees and are complete at -9.
    constexpr float nightFullDegrees = -9.f;
    constexpr float nightNoneDegrees = -3.f;

    // ---- the medium ----------------------------------------------------------------------------------------------

    inline float densityRayleigh(float altitudeKm)
    {
        return std::exp(-altitudeKm / rayleighScaleHeightKm);
    }

    inline float densityMie(float altitudeKm)
    {
        return std::exp(-altitudeKm / mieScaleHeightKm);
    }

    inline float densityOzone(float altitudeKm)
    {
        return std::max(0.f, 1.f - std::fabs(altitudeKm - ozoneCentreKm) / ozoneHalfWidthKm);
    }

    /// The extinction (scattering plus absorption) per kilometre at an altitude. `mieScale` multiplies the aerosols.
    inline vsg::vec3 extinction(float altitudeKm, float mieScale)
    {
        const float mie = (mieScatteringPerKm + mieAbsorptionPerKm) * densityMie(altitudeKm) * mieScale;
        const float air = densityRayleigh(altitudeKm);
        const float ozone = densityOzone(altitudeKm);
        return vsg::vec3(rayleighScattering.x * air + mie + ozoneAbsorption.x * ozone,
            rayleighScattering.y * air + mie + ozoneAbsorption.y * ozone,
            rayleighScattering.z * air + mie + ozoneAbsorption.z * ozone);
    }

    inline float rayleighPhase(float cosTheta)
    {
        return 3.f / (16.f * pi) * (1.f + cosTheta * cosTheta);
    }

    /// Cornette and Shanks.
    inline float miePhase(float cosTheta, float g)
    {
        const float g2 = g * g;
        const float k = 3.f / (8.f * pi) * (1.f - g2) / (2.f + g2);
        const float denominator = 1.f + g2 - 2.f * g * cosTheta;
        return k * (1.f + cosTheta * cosTheta) / (denominator * std::sqrt(std::max(denominator, 1e-6f)));
    }

    // ---- rays and the planet --------------------------------------------------------------------------------------

    /// The distance from radius `r` along a ray with cosine `mu` to the zenith, to the top of the air.
    inline float distanceToTop(float r, float mu)
    {
        const float discriminant = r * r * (mu * mu - 1.f) + topRadiusKm * topRadiusKm;
        return std::max(0.f, -r * mu + std::sqrt(std::max(discriminant, 0.f)));
    }

    inline bool rayHitsGround(float r, float mu)
    {
        return mu < 0.f && r * r * (mu * mu - 1.f) + bottomRadiusKm * bottomRadiusKm >= 0.f;
    }

    /// The distance to the ground; only meaningful when `rayHitsGround`.
    inline float distanceToGround(float r, float mu)
    {
        const float discriminant = r * r * (mu * mu - 1.f) + bottomRadiusKm * bottomRadiusKm;
        return std::max(0.f, -r * mu - std::sqrt(std::max(discriminant, 0.f)));
    }

    /// The share of the sun's light that reaches height r in a direction with cosine mu to the zenith, per colour:
    /// numerical integration of the extinction up to the top of the air (the shader reads a table instead).
    inline vsg::vec3 transmittanceToTop(float r, float mu, float mieScale, int steps = 0)
    {
        const float length = distanceToTop(r, mu);
        const int n = steps > 0 ? steps : std::clamp(static_cast<int>(std::ceil(length / 0.25f)), 32, 4000);
        const float dt = length / static_cast<float>(n);
        vsg::vec3 depth(0.f, 0.f, 0.f);
        for (int i = 0; i < n; ++i)
        {
            const float t = (static_cast<float>(i) + 0.5f) * dt;
            const float radius = std::sqrt(std::max(r * r + t * t + 2.f * r * t * mu, 0.f));
            depth += extinction(radius - bottomRadiusKm, mieScale) * dt;
        }
        return vsg::vec3(std::exp(-depth.x), std::exp(-depth.y), std::exp(-depth.z));
    }

    // ---- the texture parametrisations -----------------------------------------------------------------------------

    /// A coordinate in [0, 1] to the texture coordinate that puts 0 and 1 on the centres of the first and last texel.
    inline float unitToTexel(float x, int size)
    {
        return (x * static_cast<float>(size - 1) + 0.5f) / static_cast<float>(size);
    }

    inline float texelToUnit(float uv, int size)
    {
        return (uv * static_cast<float>(size) - 0.5f) / static_cast<float>(size - 1);
    }

    /// The transmittance table's coordinates for height r and direction cosine mu (Bruneton and Neyret).
    inline vsg::vec2 transmittanceUv(float r, float mu)
    {
        const float H = std::sqrt(topRadiusKm * topRadiusKm - bottomRadiusKm * bottomRadiusKm);
        const float rho = std::sqrt(std::max(r * r - bottomRadiusKm * bottomRadiusKm, 0.f));
        const float d = distanceToTop(r, mu);
        const float dMin = topRadiusKm - r;
        const float dMax = rho + H;
        const float xMu = dMax > dMin ? (d - dMin) / (dMax - dMin) : 0.f;
        const float xR = rho / H;
        return vsg::vec2(unitToTexel(std::clamp(xMu, 0.f, 1.f), transmittanceWidth),
            unitToTexel(std::clamp(xR, 0.f, 1.f), transmittanceHeight));
    }

    /// The inverse: the height and direction cosine of a texel.
    inline std::pair<float, float> transmittanceFromUv(const vsg::vec2& uv)
    {
        const float H = std::sqrt(topRadiusKm * topRadiusKm - bottomRadiusKm * bottomRadiusKm);
        const float xMu = texelToUnit(uv.x, transmittanceWidth);
        const float xR = texelToUnit(uv.y, transmittanceHeight);
        const float rho = H * xR;
        const float r = std::sqrt(rho * rho + bottomRadiusKm * bottomRadiusKm);
        const float dMin = topRadiusKm - r;
        const float dMax = rho + H;
        const float d = dMin + xMu * (dMax - dMin);
        const float mu = d > 1e-4f ? (H * H - rho * rho - d * d) / (2.f * r * d) : 1.f;
        return { r, std::clamp(mu, -1.f, 1.f) };
    }

    /// The sky view's coordinates for a camera at radius r looking at a direction with cosine `zenithCos` to the
    /// zenith, whose horizontal part makes the angle with cosine `azimuthCos` with the sun's. Rows 0 to the middle go
    /// from the zenith to the horizon (the resolution gathers at the horizon, where the colour changes fastest), the
    /// rest from the horizon to the nadir; columns go from the sun's azimuth (0) to the opposite one (1), gathered near
    /// the sun.
    inline vsg::vec2 skyViewUv(float r, float zenithCos, float azimuthCos)
    {
        const float phi = std::asin(std::clamp(bottomRadiusKm / std::max(r, bottomRadiusKm), 0.f, 1.f));
        const float horizonAngle = pi - phi;
        const float theta = std::acos(std::clamp(zenithCos, -1.f, 1.f));
        float v;
        if (theta <= horizonAngle)
        {
            const float coord = horizonAngle > 0.f ? theta / horizonAngle : 0.f;
            v = 0.5f * (1.f - std::sqrt(std::max(1.f - coord, 0.f)));
        }
        else
        {
            const float coord = phi > 0.f ? (theta - horizonAngle) / phi : 0.f;
            v = 0.5f + 0.5f * std::sqrt(std::clamp(coord, 0.f, 1.f));
        }
        const float psi = std::acos(std::clamp(azimuthCos, -1.f, 1.f));
        const float u = std::sqrt(psi / pi);
        return vsg::vec2(unitToTexel(u, skyViewWidth), unitToTexel(v, skyViewHeight));
    }

    /// Task 0428: the zenith cosine of the horizon for a camera at radius r (the level ray at the surface, dipping as
    /// the camera rises). The sky view's lower half is the planet's ground at the camera's own level, which is wrong
    /// for a world whose land lies far from sea level: below this a pixel that no geometry covers reads the sky just
    /// above the horizon instead. C++ twin of physicalsky.slang's `horizonCos` and `HORIZON_MARGIN`.
    inline float horizonZenithCos(float r)
    {
        const float s = bottomRadiusKm / std::max(r, bottomRadiusKm);
        return -std::sqrt(std::max(1.f - s * s, 0.f));
    }

    constexpr float skyHorizonMargin = 0.003f;

    inline float skyZenithCos(float r, float zenithCos)
    {
        return std::max(zenithCos, horizonZenithCos(r) + skyHorizonMargin);
    }

    /// The inverse: {zenith cosine, azimuth cosine}.
    inline std::pair<float, float> skyViewFromUv(float r, const vsg::vec2& uv)
    {
        const float phi = std::asin(std::clamp(bottomRadiusKm / std::max(r, bottomRadiusKm), 0.f, 1.f));
        const float horizonAngle = pi - phi;
        const float u = std::clamp(texelToUnit(uv.x, skyViewWidth), 0.f, 1.f);
        const float v = std::clamp(texelToUnit(uv.y, skyViewHeight), 0.f, 1.f);
        float theta;
        if (v < 0.5f)
        {
            const float t = 1.f - 2.f * v;
            theta = horizonAngle * (1.f - t * t);
        }
        else
        {
            const float t = 2.f * v - 1.f;
            theta = horizonAngle + phi * t * t;
        }
        return { std::cos(theta), std::cos(pi * u * u) };
    }

    /// The i-th of n directions spread evenly over the sphere (a Fibonacci spiral): the multiple scattering's samples.
    inline vsg::vec3 sphereDirection(int i, int n)
    {
        constexpr float goldenAngle = 2.39996323f;
        const float z = 1.f - 2.f * (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
        const float s = std::sqrt(std::max(0.f, 1.f - z * z));
        const float a = goldenAngle * static_cast<float>(i);
        return vsg::vec3(s * std::cos(a), s * std::sin(a), z);
    }

    // ---- the aerial perspective volume ----------------------------------------------------------------------------

    /// The distance the i-th slice stands for.
    inline float apSliceDistanceKm(int slice)
    {
        return apNearKm * std::pow(apFarKm / apNearKm, static_cast<float>(slice) / static_cast<float>(apSlices - 1));
    }

    /// The (continuous) slice coordinate of a distance: slice i is at coordinate i.
    inline float apSliceCoordinate(float distanceKm)
    {
        return static_cast<float>(apSlices - 1) * std::log(std::max(distanceKm, 1e-9f) / apNearKm)
            / std::log(apFarKm / apNearKm);
    }

    // ---- decisions of the renderer --------------------------------------------------------------------------------

    /// 1 below -9 degrees, 0 above -3, a smoothstep between: how much of the weather's own night sky colour is added
    /// to the physical sky (the physical sky itself is dark by then; stars and moons are drawn by their own layers).
    inline float nightWeight(float elevationRadians)
    {
        const float degrees = elevationRadians * 180.f / pi;
        const float t = std::clamp((degrees - nightFullDegrees) / (nightNoneDegrees - nightFullDegrees), 0.f, 1.f);
        return 1.f - t * t * (3.f - 2.f * t);
    }

    /// Kilometres of air per game unit: the real size of a unit times the world scale (at least 1).
    inline float kmPerUnit(float worldScale)
    {
        constexpr float unitsPerMeter = 69.99125109f; // Constants::UnitsPerMeter
        return std::max(worldScale, 1.f) / unitsPerMeter / 1000.f;
    }

    /// The camera's radius from the planet's centre for a height in game units above the world's sea level plane.
    /// The camera is held at least 2 m above the ground and at least 10 m under the top of the air.
    inline float cameraRadiusKm(float heightUnits, float worldScale)
    {
        const float altitude
            = std::clamp(heightUnits * kmPerUnit(worldScale), 0.002f, topRadiusKm - bottomRadiusKm - 0.01f);
        return bottomRadiusKm + altitude;
    }

    /// The distance (game units) along a ray from a camera at `radiusKm` with the cosine `mu` of its angle to the
    /// local up, to the planet's surface; infinity when the ray never meets it. A diagnostic and a test aid.
    inline float groundDistanceUnits(float radiusKm, float mu, float worldScale)
    {
        if (mu >= 0.f)
            return std::numeric_limits<float>::infinity();
        const double r = radiusKm;
        const double discriminant = r * r * mu * mu - r * r + double(bottomRadiusKm) * bottomRadiusKm;
        if (discriminant < 0.0)
            return std::numeric_limits<float>::infinity();
        const double t = -r * mu - std::sqrt(discriminant);
        return static_cast<float>(t / kmPerUnit(worldScale));
    }

    /// The aerosol density factor: the `haze` setting times the weather's thickening (the same rule as the aerial
    /// perspective of the whole-map view: the part of the linear fog's depth above a clear day's, up to a cap).
    inline float mieScaleFor(float fogDepth, float haze, float weatherGain)
    {
        const float excess = std::clamp(fogDepth - Aerial::clearFogDepth, 0.f, Aerial::maxWeatherExcess);
        return std::max(haze, 0.f) * std::exp(weatherGain * excess);
    }

    /// What the sky view and the multiple scattering tables depend on. The aerial perspective volume is rebuilt every
    /// frame (it depends on where the camera looks).
    struct LutInputs
    {
        float sunElevation = 0.f; // radians
        float cameraRadius = bottomRadiusKm; // kilometres
        float mieScale = 1.f;
    };

    /// True when the tables are out of date: the sun moved more than 0.11 degrees, the camera more than 10 m, or the
    /// aerosols changed by more than 0.01.
    inline bool lutNeedsRefresh(const std::optional<LutInputs>& last, const LutInputs& now)
    {
        if (!last)
            return true;
        return std::fabs(last->sunElevation - now.sunElevation) > 0.002f
            || std::fabs(last->cameraRadius - now.cameraRadius) > 0.01f
            || std::fabs(last->mieScale - now.mieScale) > 0.01f;
    }

    // ---- the forward composition (task 0404; twin of composeAtmosphere in lib/view/aerial.slang) --------------------

    /// The distance the volume is looked up with: the fragment's distance from the eye (length of its view-space
    /// position, which is the apply pass's `depth / dot(ray, forward)`), in kilometres.
    inline float composeDistanceKm(float viewDistanceUnits, float worldScale)
    {
        return viewDistanceUnits * kmPerUnit(worldScale);
    }

    /// The volume's third texture coordinate for a distance: slice centres are at (i + 0.5) / slices.
    inline float composeTexCoordZ(float distanceKm)
    {
        const float coordinate = std::clamp(apSliceCoordinate(distanceKm), 0.f, static_cast<float>(apSlices - 1));
        return (coordinate + 0.5f) / static_cast<float>(apSlices);
    }

    /// Nearer than the first slice the volume fades in from "nothing scattered, everything transmitted".
    inline float composeNearShare(float distanceKm)
    {
        return std::clamp(distanceKm / apNearKm, 0.f, 1.f);
    }

    /// The distance debug view (task 0404, stage 2; twin of aerialDebugDepthColour): the slice coordinate over the last
    /// slice, blue near, green in the middle, red far.
    inline vsg::vec3 debugDepthColour(float coordinate)
    {
        const float t = std::clamp(coordinate / static_cast<float>(apSlices - 1), 0.f, 1.f);
        return vsg::vec3(t, 1.f - std::fabs(2.f * t - 1.f), 1.f - t);
    }

    /// `volume` is the volume's texel (scattered radiance for illuminance 1, mean transmittance), `illuminance` the
    /// sun scale, `nightColour` and `night` the weather's night colour and its weight: `src * T + scattered`, the same
    /// arithmetic as the apply pass.
    inline vsg::vec3 compose(const vsg::vec3& src, const vsg::vec4& volume, float distanceKm, float illuminance,
        const vsg::vec3& nightColour, float night)
    {
        const float share = composeNearShare(distanceKm);
        const vsg::vec3 scattered(volume.x * share, volume.y * share, volume.z * share);
        const float transmittance = 1.f + (volume.w - 1.f) * share;
        const vsg::vec3 light = scattered * illuminance + nightColour * ((1.f - transmittance) * night);
        return src * transmittance + light;
    }

    /// The smallest transmittance `uncompose` divides by (twin of kUnhazeMinTransmittance in lib/view/aerial.slang).
    inline constexpr float unhazeMinTransmittance = 0.02f;

    /// Task 0404 stage 5a: takes `compose`'s haze out of a colour again (a colour read back from the hazed scene copy):
    /// `(hazed - scattered) / transmittance`, with the transmittance kept above `unhazeMinTransmittance` so a bed the
    /// air hides almost completely is not divided by zero, and no negative light.
    inline vsg::vec3 uncompose(const vsg::vec3& hazed, const vsg::vec4& volume, float distanceKm, float illuminance,
        const vsg::vec3& nightColour, float night)
    {
        const float share = composeNearShare(distanceKm);
        const vsg::vec3 scattered(volume.x * share, volume.y * share, volume.z * share);
        const float transmittance = 1.f + (volume.w - 1.f) * share;
        const vsg::vec3 light = scattered * illuminance + nightColour * ((1.f - transmittance) * night);
        const float divisor = std::max(transmittance, unhazeMinTransmittance);
        return vsg::vec3(std::max(hazed.x - light.x, 0.f) / divisor, std::max(hazed.y - light.y, 0.f) / divisor,
            std::max(hazed.z - light.z, 0.f) / divisor);
    }

    // ---- the height fog's mist inside the volume (task 0404 stage 5; twin of the mist in aerialMain) --------------

    /// What the mist lets through when its optical depth is `tau` and it can cover at most `maxOpacity`
    /// (Render::HeightFog).
    inline float mistTransmittance(float tau, float maxOpacity)
    {
        return 1.f - maxOpacity * (1.f - std::exp(-std::max(tau, 0.f)));
    }

    /// One volume texel (scattered light for a sun illuminance of 1, mean transmittance) with the mist added in front
    /// of the air: the air's light is dimmed by the mist and the mist adds its own, `mistLight` per unit of what it
    /// blocks. This is what the apply pass did to a hazed pixel (`lerp(hazed, mist, opacity)`), now done once for the
    /// volume, so one transmittance drives the surface, the shafts and the mist.
    inline vsg::vec4 addMist(const vsg::vec4& volume, float mistTransmittanceValue, const vsg::vec3& mistLight)
    {
        const float blocked = 1.f - mistTransmittanceValue;
        return vsg::vec4(volume.x * mistTransmittanceValue + mistLight.x * blocked,
            volume.y * mistTransmittanceValue + mistLight.y * blocked,
            volume.z * mistTransmittanceValue + mistLight.z * blocked, volume.w * mistTransmittanceValue);
    }

    /// The sky layers' tint (task 0404, stage 4; twin of skyLayerTint in lib/view/aerial.slang): the sky's hue (blended
    /// with white by kSkyLayerChromaShare) at a brightness that follows the sky at low light and never passes the
    /// layer's old tint.
    inline constexpr float kSkyLayerChromaShare = 0.6f;
    inline constexpr float kSkyLayerLumaGain = 2.f;
    inline constexpr float kSkyLayerMaxChroma = 3.f;

    inline float luma(const vsg::vec3& c)
    {
        return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    }

    inline constexpr float kSkyLayerSunLow = 0.15f;
    inline constexpr float kSkyLayerSunHigh = 0.45f;

    /// How much of the sky's colour a layer takes: 1 with the sun low (sine of its elevation under kSkyLayerSunLow), 0
    /// above kSkyLayerSunHigh, smooth between (smoothstep).
    inline float skyLayerWeight(float sunUp)
    {
        const float t = std::clamp((sunUp - kSkyLayerSunLow) / (kSkyLayerSunHigh - kSkyLayerSunLow), 0.f, 1.f);
        return 1.f - t * t * (3.f - 2.f * t);
    }

    inline vsg::vec3 skyLayerTint(const vsg::vec3& layerTint, const vsg::vec3& sky, float sunUp)
    {
        const float weight = skyLayerWeight(sunUp);
        if (weight <= 0.f)
            return layerTint;
        const float skyLuma = luma(sky);
        const float oldLuma = luma(layerTint);
        const float inverse = 1.f / std::max(skyLuma, 1e-5f);
        auto channel = [&](float v) {
            const float chroma = std::min(v * inverse, kSkyLayerMaxChroma);
            return 1.f + (chroma - 1.f) * kSkyLayerChromaShare;
        };
        const float brightness = std::min(oldLuma, skyLuma * kSkyLayerLumaGain);
        const vsg::vec3 target = vsg::vec3(channel(sky.x), channel(sky.y), channel(sky.z)) * brightness;
        return layerTint + (target - layerTint) * weight;
    }
}

#endif

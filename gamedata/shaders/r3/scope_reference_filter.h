#ifndef SCOPE_REFERENCE_FILTER_H
#define SCOPE_REFERENCE_FILTER_H
#include "scope_reference_meter.h"
#include "scope_reference_flare_bus.h"
Texture2D scope_reference_filter_source;
SamplerState scope_reference_filter_sampler;
float2 scope_reference_filter_texel;
float scope_reference_filter_threshold;
float scope_reference_filter_range;
float scope_reference_filter_contrast;
int scope_reference_filter_mode;
static const float3 scope_reference_filter_luma = float3(.212639, .715169, .072192);

float2 scope_reference_filter_bounded(float2 p)
{
    return clamp(p, scope_reference_filter_texel * .5, 1. - scope_reference_filter_texel * .5);
}

float3 scope_reference_filter(float2 vUv)
{
    float2 texel = scope_reference_filter_texel;
    int mode = scope_reference_filter_mode;
    float3 sum = float3(0., 0., 0.);
    float weight = 0.;
    if (mode == 0)
    {
        // Live exposure-calibrated optical highlight extraction (driven by PiP Scope Lens Flare Tweaker).
        const float meter = clamp(scope_reference_meter(), 0.05, 8.0);
        const float flareThreshold = pip_flare_threshold();
        const float flareKnee = pip_flare_knee();
        const float flareIntensity = pip_flare_intensity();
        const float flareCap = pip_flare_cap();
        for (int i = 0; i < 64; i++)
        {
            float n = float(i) + .5, a = n * 2.39996323;
            float2 p = scope_reference_filter_bounded(
                vUv + float2(cos(a), sin(a)) * sqrt(n / 64.) * texel * 3.);
            float3 c = max(scope_reference_filter_source.SampleLevel(scope_reference_filter_sampler, p, 0).rgb, 0.0);
            float3 exposed = c * meter;
            float luma = dot(exposed, scope_reference_filter_luma);
            float excess = max(luma - flareThreshold, 0.0);
            float softFactor = excess / (excess + flareKnee);
            sum += exposed * softFactor;
        }
        sum = max(sum / 64., float3(0., 0., 0.));

        float sumLuma = dot(sum, scope_reference_filter_luma);
        if (sumLuma > 1e-5)
        {
            float contrastScale = max(scope_reference_filter_contrast, 0.25);
            float boosted = sumLuma * flareIntensity * (1.0 + 0.35 * contrastScale * min(sumLuma, 6.0));
            float shapedLuma = (boosted * flareCap) / (boosted + flareCap);
            sum *= (shapedLuma / sumLuma);
        }
        // Return in unexposed raw radiance space (scope_reference_tonemap applies meter).
        sum /= meter;
    }
    else if (mode == 3)
    {
        float2 radial = vUv - .5;
        float radius = length(radial);
        float2 direction = radial / max(radius, .0001), tangent = float2(-direction.y, direction.x);
        float strength = smoothstep(.15, .5, radius);
        // Radial/tangential luminance-weighted dispersion, not just RGB offsets.
        for (int i = 0; i < 32; i++)
        {
            float a = (float(i) + .5) * 2.39996323, r = sqrt((float(i) + .5) / 32.);
            float2 offset = (direction * cos(a) * .002 + tangent * sin(a) * .01) * r * strength;
            float3 c = max(scope_reference_filter_source.SampleLevel(scope_reference_filter_sampler,
                scope_reference_filter_bounded(vUv + offset), 0).rgb, 0.0);
            float w = 1. + min(dot(c, scope_reference_filter_luma) * .25, 8.0);
            sum += c * w;
            weight += w;
        }
        sum /= weight;
    }
    else
    {
        // Smooth 13-tap Gaussian blur with live spread control.
        const float spread = pip_flare_blur_spread();
        float2 axis = (mode == 1 ? float2(texel.x, 0.) : float2(0., texel.y)) * (1.4 * spread);
        [unroll] for (int i = -6; i <= 6; i++)
        {
            float fi = float(i);
            float w = exp(-0.5 * (fi * fi) / (2.8 * 2.8));
            sum += scope_reference_filter_source.SampleLevel(scope_reference_filter_sampler,
                scope_reference_filter_bounded(vUv + axis * fi), 0).rgb * w;
            weight += w;
        }
        sum /= weight;
    }

    return max(sum, float3(0, 0, 0));
}
#endif

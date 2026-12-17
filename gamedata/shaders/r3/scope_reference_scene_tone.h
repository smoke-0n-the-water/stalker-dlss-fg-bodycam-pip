#ifndef SCOPE_REFERENCE_SCENE_TONE_H
#define SCOPE_REFERENCE_SCENE_TONE_H

// The Reference capture's raw radiance stores pow(c, gamma), where c is the colour the installed
// combine passes to the installed tonemap() and gamma is the packet's toneMapInputGamma. Display
// values convert to and from it through that installed tonemap() under the main view's exposure,
// whatever its curve. Include after common.h, which declares tonemap().

#include "scope_reference_meter.h"
#include "scope_reference_flare_bus.h"

// Display value of a tone map input under the installed tone map.
float3 scope_reference_tone_display(float3 toneInput, float meter)
{
    float4 low, high;
    tonemap(low, high, max(toneInput, 0), meter);
    return low.rgb;
}

// Display value of a raw radiance.
float3 scope_reference_scene_tone(float3 raw, float gamma, float meter)
{
    return scope_reference_tone_display(pow(max(raw, 0), 1.0 / gamma), meter);
}

// Display value of each channel of toneInput tone mapped as a neutral grey, so channels do not interact.
float3 scope_reference_tone_display_grey(float3 toneInput, float meter)
{
    return float3(scope_reference_tone_display(toneInput.xxx, meter).x,
        scope_reference_tone_display(toneInput.yyy, meter).y, scope_reference_tone_display(toneInput.zzz, meter).z);
}

// Whether the installed curve couples channels: a bright, saturated colour then differs from its channels
// tone mapped as greys.
bool scope_reference_tone_coupled(float meter)
{
    const float3 probe = float3(64, 1, 1.0 / 64) / meter;
    return any(abs(scope_reference_tone_display(probe, meter) - scope_reference_tone_display_grey(probe, meter)) > 1e-4);
}

// Raw radiance whose display value is display.
// Safeguard for Atmospherics 2.69 SSS24 (PBR Neutral + sky2.ps TPDF dither + additive RenderSun in RGBA16F):
// - Invert display safely within [0, 0.994] so bisection never diverges to exp2(12) -> FP16 +INF or red-only spikes.
// - Smoothly recover additive sun HDR radiance above 0.994 (drawn by RenderSun into RGBA16F) in exposure-normalized
//   radiance space so sun lens flares & optical ghosts remain vivid, round, and natural without blowing out.
float3 scope_reference_scene_tone_inverse(float3 display, float gamma, float meter)
{
    const float3 rawDisplay = max(display, 0.0);
    const float3 excess = max(rawDisplay - 0.988, 0.0);
    const float peakDisp = max(rawDisplay.r, max(rawDisplay.g, rawDisplay.b));
    display = clamp(rawDisplay, 0.0, 0.994);
    const bool coupled = scope_reference_tone_coupled(meter);
    float3 low = -24, high = 12;
    [loop] for (int step = 0; step < 24; ++step)
    {
        const float3 middle = 0.5 * (low + high);
        const float3 shown = coupled ? scope_reference_tone_display_grey(exp2(middle), meter)
            : scope_reference_tone_display(exp2(middle), meter);
        const bool3 below = shown < display;
        low = below ? middle : low;
        high = below ? high : middle;
    }
    float3 logInput = 0.5 * (low + high);
    if (coupled)
    {
        const bool clipped = any(display >= 0.994)
            && all(scope_reference_tone_display(exp2(12), meter) <= 1.0);
        const float refineUpper = clipped ? max(logInput.x, max(logInput.y, logInput.z)) : 12.0;
        float3 miss = scope_reference_tone_display(exp2(logInput), meter) - display;
        float error = dot(miss, miss), damping = 1e-3;
        [loop] for (int iteration = 0; iteration < 16 && any(abs(miss) > 2e-4); ++iteration)
        {
            const float h = 1.0 / 256;
            float3x3 jacobian;
            [unroll] for (int k = 0; k < 3; ++k)
            {
                float3 probe = logInput;
                probe[k] += h;
                jacobian[k] = (scope_reference_tone_display(exp2(probe), meter) - display - miss) / h;
            }
            const float3x3 normal = mul(jacobian, transpose(jacobian));
            const float3 gradient = mul(jacobian, miss);
            const float scale = max((normal[0][0] + normal[1][1] + normal[2][2]) / 3, 1e-8);
            bool improved = false;
            [loop] for (int attempt = 0; attempt < 5 && !improved; ++attempt)
            {
                float3x3 damped = normal;
                damped[0][0] += damping * scale;
                damped[1][1] += damping * scale;
                damped[2][2] += damping * scale;
                const float3 c0 = cross(damped[1], damped[2]), c1 = cross(damped[2], damped[0]), c2 = cross(damped[0], damped[1]);
                const float determinant = dot(damped[0], c0);
                const float3 stepLog = -clamp(float3(dot(c0, gradient), dot(c1, gradient), dot(c2, gradient)) / determinant, -4, 4);
                const float3 candidate = clamp(logInput + stepLog, -24, refineUpper);
                const float3 candidateMiss = scope_reference_tone_display(exp2(candidate), meter) - display;
                if (dot(candidateMiss, candidateMiss) < error)
                {
                    logInput = candidate;
                    miss = candidateMiss;
                    error = dot(miss, miss);
                    damping = max(damping * 0.3, 1e-6);
                    improved = true;
                }
                else
                    damping *= 10;
            }
            if (!improved)
                break;
        }
    }
    const float3 toneInput = display <= scope_reference_tone_display(exp2(-24), meter) ? 0 : exp2(logInput);
    const float safeMeter = max(meter, 0.1);
    float3 raw = min(pow(toneInput, gamma), 10.0 / safeMeter);
    const float peakExcess = max(excess.r, max(excess.g, excess.b));
    const float discCore = smoothstep(0.975, 1.0, peakDisp) * 0.25;
    const float sunEnergy = peakExcess + discCore;
    if (sunEnergy > 0.0)
    {
        // Keep natural warm-white sun tint without letting a single channel diverge into a neon-red blob.
        const float3 tintNorm = peakExcess > 1e-4 ? (excess / peakExcess) : float3(1.0, 1.0, 1.0);
        const float3 sunTint = lerp(float3(1.0, 1.0, 1.0), tintNorm, 0.35);
        const float sunBoost = pip_flare_sun_boost();
        raw += (sunTint * sunEnergy * (sunBoost / (1.0 + sunEnergy * 0.35))) / safeMeter;
    }
    return raw;
}

#endif

#include "common.h"
#include "scope_reference_glass_lights.h"

float4 bus_engine_sun_los;
float4 bus_engine_sky_open;

float3 lamp(float3 worldPosition, float3 viewRay, float4 pos, float4 color, float4 direction)
{
    float3 delta = pos.xyz - worldPosition;
    float d2 = max(dot(delta, delta), 1.e-6);
    if (pos.w <= 0 || color.w <= 0) return 0;
    float3 towardLamp = delta * rsqrt(d2);
    float forward = saturate(dot(viewRay, towardLamp));
    return scope_reference_light_incident(color, direction, pos.w, d2, towardLamp)
         * (0.50 + forward * forward);
}

struct SmokeVertex {
    float2 uv : TEXCOORD0;
    float3 world : TEXCOORD1;
    float3 diffuse : TEXCOORD2;
    float3 sun : TEXCOORD3;
    float4 color : COLOR0;
    float fog : FOG;
    float4 position : SV_Position;
};

SmokeVertex main(float4 position : POSITION, float2 uv : TEXCOORD0, float4 color : COLOR0)
{
    SmokeVertex o;
    o.position = mul(m_WVP, position);
    o.world = mul(m_W, position);
    o.uv = uv;
    o.color = unpack_D3DCOLOR(color);
    o.fog = saturate(calc_fogging(float4(o.world, 1)));
    float3 ray = normalize(o.world - eye_position);
    float forward = saturate(dot(ray, -L_sun_dir_w));
    o.sun = L_sun_color * bus_engine_sun_los.x * (0.55 + 1.65 * forward * forward);
    o.diffuse = L_ambient.rgb + L_hemi_color.rgb * bus_engine_sky_open.x
              + lamp(o.world, ray, scope_glass_light0_position, scope_glass_light0_color, scope_glass_light0_direction)
              + lamp(o.world, ray, scope_glass_light1_position, scope_glass_light1_color, scope_glass_light1_direction);
    return o;
}

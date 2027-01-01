"""Probe Light: the load-time edits of the installed Atmospherics shader headers. compile.py writes them into
probe_d3d11_hlsl.h for the engine; the offline shader check applies the same table.
Each edit: (anchor, "before" | "after", text). An anchor must occur exactly once in the file; if one is missing the
engine leaves the installed shaders alone and Probe Light stays off."""
import os

HMODEL = [
    ("void hmodel", "before", """
Texture2D s_probe_light;
Texture2D s_probe_cover;
uniform float4 probe_light_params; // x strength, y 1 = the held gun mirrors the room, z = r_rt_detail
Texture2D s_gun_refl;      // the traced reflections, see REFLECT_LOOKUP
Texture2D s_gun_refl_from;
Texture2D s_gun_mark;      // 1 = the held gun, not the hands
uniform float4 gun_refl_params; // xy size, 0 = no rays for the gun; z = 1 paints every hit pink; w = shine
static float probe_range = 0.0f; // 1 where the probes could reach this pixel
static float3 rt_detail_show = 0.0f; // the light of the room alone
static float rt_stock_ao = 1.0f, rt_share = 1.0f; // r_rt_detail: the installed corner shading, and what the rays left of the light
// Where the rays shaded a place already, the installed shading only adds what it finds beyond that: the darker of the two counts.
float3 rt_ao_mb(float v, float3 albedo, float kept)
{
    return lerp(ao_multibounce(v, albedo), min(ao_multibounce(rt_stock_ao, albedo) / rt_share, 1.0f), kept);
}
float probe_light_at(float3 Pv, out float4 pl)
{
    pl = float4(0.0f, 0.0f, 0.0f, 1.0f);
    [branch] if (probe_light_params.x <= 0.0f || Pv.z <= 0.01f)
        return 0.0f;
    float2 px = (Pv.xy / Pv.z + pos_decompression_params.xy) / pos_decompression_params.zw;
    px += ssfx_jitter.xy * (float2(screen_res.x, -screen_res.y) * 0.5f);
    int3 at = int3(px, 0);
    pl = s_probe_light.Load(at);
    float2 cover = saturate(s_probe_cover.Load(at).xy);
    probe_range = cover.y;
    return cover.x * probe_light_params.x;
}
// Where no probe sees the surface, the stock light stays, but its flat ambient only where the baked light saw some sky.
// Otherwise a sealed room would brighten as the viewer walks out of the reach of the near probes.
float probe_flat_keep(float sky, bool hud)
{
    return hud ? 1.0f : lerp(1.0f, saturate(sky * 4.0f), probe_light_params.x * probe_range);
}
// What everything held mirrors: the installed weather reflection only where there is sky, the light of the room elsewhere.
float3 gun_room(float3 env, float vis, float3 ao, float3 Pv)
{
    float4 room;
    float  w = probe_light_at(Pv, room);
    return env * lerp(1.0f, saturate(room.a / max(vis, 0.05f)), w) + room.rgb * ao * w; // vis has darkened env already
}
// The held gun itself: the traced picture, and the sky where the rays met nothing. The gun stays put on the screen, so
// that is read at the same place. The shine makes it answer like polished metal, whatever its textures say.
void gun_shine(float3 v2Pnt, float3 nw, float3 Pv, float rough, float3 ao, float3 sky_col, float3 env, float3 Rs, inout float3 hdiffuse, inout float3 hspecular)
{
    float2 px = (Pv.xy / Pv.z + pos_decompression_params.xy) / pos_decompression_params.zw + ssfx_jitter.xy * (float2(screen_res.x, -screen_res.y) * 0.5f);
    [branch] if (s_gun_mark.Load(int3(px, 0)).x < 0.5f)
        return;
    // 9 rays with soft weights: 4 would show the single rays while the gun moves
    float2 at   = px * screen_res.zw * gun_refl_params.xy;
    int2   base = int2(floor(at));
    float2 f    = at - floor(at) - 0.5f;
    float4 sum  = 0.0f;
    float  known = 0.0f;
    [unroll] for (int i = 0; i < 9; i++)
    {
        int2   o  = int2(i % 3, i / 3) - 1;
        float4 c  = s_gun_refl.Load(int3(base + o, 0));
        float2 b  = (o == 0) ? 0.75f - f * f : 0.5f * (0.5f + f * float2(o)) * (0.5f + f * float2(o));
        float  tw = (b.x * b.y + 1e-3f) * (c.a > 0.0f && s_gun_refl_from.Load(int3(base + o, 0)).w > 3.5f);
        float  hit = (c.a < 1500.0f) ? 1.0f - saturate(c.a * fog_params.w + fog_params.x) : 0.0f;
        sum   += float4(c.rgb * hit, hit) * tw;
        known += tw;
    }
    sum /= max(known, 1e-5f);
    known = saturate(known * 4.0f);
    float  shine  = saturate(gun_refl_params.w);
    float  share  = known * max(smoothstep(0.4f, 0.2f, rough), shine);
    float3 sky    = SRGBToLinear(hm_env_sample(reflect(v2Pnt, nw), 1.0f)) * sky_col;
    float3 mirror = lerp(env, (sky * (1.0f - sum.a) + sum.rgb) * ao, share);
    float  f0     = lerp(0.6f, 0.3f, rough); // its rough parts stay duller, so the worn edges and engravings keep showing
    float  fres   = f0 + (1.0f - f0) * 0.5f * pow(1.0f - saturate(dot(nw, -v2Pnt)), 5.0f);
    float  gain   = known * shine;
    hdiffuse  *= 1.0f - gain * fres; // what is mirrored does not go in
    hspecular  = mirror * lerp(Rs, max(Rs, fres), gain) * lerp(1.0f, max(gun_refl_params.w, 1.0f), known);
    hspecular  = lerp(hspecular, float3(0.5f, 0.0f, 0.5f), gun_refl_params.z * share * sum.a);
}
"""),
    ("float3 env_s    = Rf.env_s;", "after", """
    [branch] if (m_hud && !M.cloth && probe_light_params.y > 0.5f)
        env_s = gun_room(env_s, vis, so_ao3, Pnt);
"""),
    ("hspecular = env_s * Rs;", "after", """
    [branch] if (m_hud && gun_refl_params.x > 0.5f)
        gun_shine(v2Pnt, nw, Pnt, rough, so_ao3, env_spec_lin, env_s, Rs, hdiffuse, hspecular);"""),
    ("float3 env_d = 0.0f;", "after", """
    float4 probe_l;
    float  probe_w = probe_light_at(Pnt, probe_l);
    if (m_hud) probe_w = 0.0f;
"""),
    # The cube read for the installed diffuse light is kept: the probes' light needs the same value. Read once, not twice.
    ("env_d = SRGBToLinear(hm_env_sample(nwRemap, CUBE_IRR_MIP));", "after", "\n        float3 probe_e = env_d;"),
    ("env_d += amb_col_lin;", "after", """
        env_d -= amb_col_lin * (1.0f - probe_flat_keep(atmos_sky_vis(vis, 1.0f), m_hud));
        [branch] if (probe_w > 0.0f)
        {
            probe_e = max(probe_e - g_lad_e_dn * saturate(0.5f - 0.5f * nwRemap.y), 0.0f);
            env_d = lerp(env_d, (probe_e * env_col_lin + amb_col_lin) * probe_l.a + probe_l.rgb, probe_w);
        }
"""),
    ("env_bk = env_bk * env_col_lin * vis + amb_col_lin;", "after", """
        env_bk -= amb_col_lin * (1.0f - probe_flat_keep(atmos_sky_vis(vis, 1.0f), m_hud));
        env_bk = lerp(env_bk, env_d, probe_w);
"""),
    ("g_lad_vis_sky = atmos_sky_vis(vis, 1.0f);", "after", """
        float3 probe_flat = amb_col_lin * probe_flat_keep(g_lad_vis_sky, m_hud);
        g_lad_vis_sky = lerp(g_lad_vis_sky, probe_l.a, probe_w);
        vis           = lerp(vis, 0.0f, probe_w);
        amb_col_lin   = lerp(probe_flat, amb_col_lin * probe_l.a + probe_l.rgb, probe_w);
"""),
    # r_rt_detail: the darker of its rays and the installed corner shading. Walter 2026-12-28: without the installed one the
    # rooms were paler and lost the small shadows of bumps.
    ("float ao_in = saturate(hm_ao);", "after", """
    bool rt_detail = probe_light_params.z > 0.5f && !m_hud;
    [branch] if (rt_detail && Pnt.z > 0.01f)
    {
        float2 rt_open = saturate(s_probe_cover.Load(int3((Pnt.xy / Pnt.z + pos_decompression_params.xy) / pos_decompression_params.zw + ssfx_jitter.xy * (float2(screen_res.x, -screen_res.y) * 0.5f), 0)).zw);
        rt_stock_ao = ao_in;
        rt_share = max(rt_open.y, 0.02f);
        ao_in = min(ao_in, rt_open.x);
    }
"""),
    ("float3 ao_mb = ao_multibounce(ao, saturate(albedo));", "after", """
    float rt_kept = rt_detail ? probe_w : 0.0f;
    ao_mb = rt_ao_mb(ao, saturate(albedo), rt_kept);
    rt_detail_show = env_d * lerp(ao, min(rt_stock_ao / rt_share, 1.0f), rt_kept);
"""),
    ("ao_multibounce(ao_in, saturate(P_d.albedo))", "before", "lerp("),
    ("ao_multibounce(ao_in, saturate(P_d.albedo))", "after", ", rt_ao_mb(ao_in, saturate(P_d.albedo), 1.0f), rt_kept)"),
]

# Atmospherics 2.69 Hotfix 2 and later work out the light on leaves (amb_f) from amb_col_lin times the share of the sky. The edit above has
# already put both the share and the probes' light into amb_col_lin, so leaves lost it twice (Clorky). Hotfix 1 has no amb_f: it keeps HMODEL.
# Leaf Light With Rays may mix amb_f between these two lines. The original value is used just once.
HMODEL_HF2 = HMODEL + [
    ("float3 amb_f = amb_col_lin * ((M.grass_sheen || pflora_grass_hm) ? 1.0f : g_lad_vis_sky);", "after",
     "\n        float3 probe_amb = lerp(amb_f, amb_col_lin, probe_w);"),
    ("float3 E_up = g_hm_e_up * g_lad_vis_sky * env_col_lin + amb_f;", "before", "amb_f = probe_amb;\n        "),
]

# The sun bounce repeats what the probes already carry; so the function returns nothing.
SUN_BOUNCE = [
    ("float3 Ls = normalize(-Ldynamic_dir.xyz);", "before", "return 0.0f; // Probe Light carries this bounce\n    "),
]

# RT Reflections. The lookup goes into the two installed shaders that make reflections: screenspace_reflections.h
# (puddles) and ssfx_water_ssr.ps (water). Where the screen shows what is reflected, their own result stays.
REFLECT_LOOKUP = """
Texture2D s_rt_refl;      // rgb linear colour of what the ray hit, a = distance to it, 2000 = sky, 0 = not traced
Texture2D s_rt_refl_from; // what it was traced from: z view depth, w = 1 water, 2 puddle, 3 shiny surface, 5 wet ground
uniform float4x4 rt_refl_vp;   // world to clip space of the frame the rays belong to
uniform float4 rt_refl_params; // xy size of the picture, 0 = no result yet; z = 1 paints every hit pink, w share of the ripples
// One smooth read where a point was in that frame. sum = colour and share of the hits, dist = of the closest pixel.
void rt_refl_tap(float4 clip, float kind, float slack, out float4 sum, out float dist, out float known)
{
    sum = 0.0f; dist = 0.0f; known = 0.0f;
    [branch] if (clip.w <= 0.1f)
        return;
    float2 at = (clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f) * rt_refl_params.xy - 0.5f;
    int2   base = int2(floor(at));
    float2 f = at - floor(at);
    float  best = 0.0f;
    [unroll] for (int i = 0; i < 4; i++)
    {
        int2 o  = int2(i & 1, i >> 1);
        int2 px = base + o;
        float4 from = s_rt_refl_from.Load(int3(px, 0)); // reads 0 outside the picture
        float4 c    = s_rt_refl.Load(int3(px, 0));
        float2 b = lerp(1.0f - f, f, float2(o));
        float  w = (b.x * b.y + 1e-3f) * (c.a > 0.0f && abs(from.w - kind) < 0.5f && abs(from.z - clip.w) < clip.w * slack + 0.3f);
        float  hit = (c.a < 1500.0f) ? 1.0f - saturate(c.a * fog_params.w + fog_params.x) : 0.0f; // far away it fades into the sky
        sum   += float4(c.rgb * hit, hit) * w;
        known += w;
        if (w > best) { best = w; dist = c.a; }
    }
    sum /= max(known, 1e-5f);
}
// The traced reflection at view space point P. rgb = display colour of what was hit, a = share of it, the rest is sky.
// known = 0 where nothing was traced. mirror_z = depth of the mirrored thing behind the surface, 0 = sky.
float4 rt_refl_lookup(float3 P, float kind, out float known, out float mirror_z)
{
    float4 sum, moved;
    float  dist, dist2, known2;
    known = 0.0f; mirror_z = 0.0f;
    [branch] if (rt_refl_params.x < 1.0f)
        return 0.0f;
    float3 eye   = mul(m_inv_V, float4(0.0f, 0.0f, 0.0f, 1.0f)).xyz;
    float3 world = mul(m_inv_V, float4(P, 1.0f)).xyz;
    float4 here = mul(rt_refl_vp, float4(world, 1.0f));
    rt_refl_tap(here, kind, 0.15f, sum, dist, known);
    [branch] if (known <= 0.0f && kind < 3.5f)
        return 0.0f;
    [branch] if (known <= 0.0f)
    {
        // Wet ground that the held gun still covered in that picture: take the closest that was traced
        [loop] for (int i = 0; i < 24 && known <= 0.0f; i++)
        {
            float2 o;
            sincos(i * 0.785398f, o.y, o.x);
            o *= (i < 8) ? 4.0f : (i < 16) ? 12.0f : 28.0f;
            rt_refl_tap(here + float4(o * 2.0f / rt_refl_params.xy * here.w, 0.0f, 0.0f), kind, 0.25f, sum, dist, known);
        }
        [branch] if (known <= 0.0f)
            return 0.0f;
    }
    // The picture is a frame or more old. A mirror image moves like a thing behind the mirror, not like its surface.
    rt_refl_tap(mul(rt_refl_vp, float4(world + normalize(world - eye) * dist, 1.0f)), kind, 1000.0f, moved, dist2, known2);
    [flatten] if (known2 > 0.25f)
    {
        sum  = moved;
        dist = dist2;
    }
    known = saturate(known * 4.0f);
    mirror_z = (dist < 1500.0f) ? P.z * (1.0f + dist / max(length(P), 0.01f)) : 0.0f;
    float4 lo, hi;
    tonemap_linear(lo, hi, sum.rgb / max(sum.a, 1e-4f), s_tonemap.Load(int3(0, 0, 0)).x);
    return float4(rt_refl_params.z > 0.5f ? float3(1.0f, 0.0f, 1.0f) : lo.rgb, sum.a);
}
"""

# The ripples of a puddle tear what it mirrors to pieces. The rays, the search on the screen and the sky all have to use the same
# calmer water: here, in GLOSS and in reflect_input.hlsl.
RIPPLES = "[branch] if (%s) N = normalize(lerp(m_inv_V[1].xyz, N, %s)); // level water, seen from the eye\n    "

PUDDLES = [
    ("float3 inVec = normalize(P.xyz);", "before", RIPPLES % ("m_terrain", "rt_refl_params.w")),
    ("void SSFX_ScreenSpaceReflections(", "before", REFLECT_LOOKUP),
    # wet ground (WET_FILM) takes what the rays hit and nothing else: no search on the screen, no sky, which it mirrors already
    ("bool valid_ray_dir = reVec.z > ray_z_lo;", "after", """
    [branch] if (m_terrain ? (gloss.r > 0.99f && gloss.g < 0.01f) : (rough_px > 0.01f && rough_px < 0.02f))
    {
        float film_known, film_z;
        float4 film = rt_refl_lookup(P.xyz, 5.0f, film_known, film_z);
        film.a  *= film_known;
        color    = float4(film.rgb * film.a, film.a);
        hitdepth = film_z;
        return;
    }
    float rt_known = 0.0f, rt_mirror_z = 0.0f;
    float4 rt_c = 0.0f;
    [branch] if (m_terrain) // asked here, before the guess of the sky that it can make needless
    {
        rt_c = rt_refl_lookup(P.xyz, 2.0f, rt_known, rt_mirror_z);
    }"""),
    # Where the rays know a puddle completely, the guess of its sky and cover from the screen is not made: its 6 depth reads,
    # 7 picture reads and the rest changed nothing there, for the lookup below replaced all of it. A ray that saw sky
    # (saw_sky) takes that short way, and gives the same sky_fallback.
    ("(hit_uv.w > 0.0f) && !all(hit_uv.xy)", "before", "(m_terrain && rt_known >= 1.0f) || "),
    # the sky and cover guess gives way to what the ray saw
    ("float3 reflection   = 0.0f;", "before", """float4 rt_shine = 0.0f; // premultiplied, on shiny surfaces
    [branch] if (m_terrain)
    {
        sky_fallback = lerp(sky_fallback, lerp(gloss.rgb, rt_c.rgb, rt_c.a), rt_known);
    }
    else if (weight > 0.008f && rough < 0.4f && HudMask > 0.5f)
    {
        rt_shine = rt_refl_lookup(P.xyz, 3.0f, rt_known, rt_mirror_z);
        rt_shine.a *= rt_known * smoothstep(0.4f, 0.2f, rough) * smoothstep(0.008f, 0.02f, weight); // the rays are mirror sharp
        rt_shine.rgb *= rt_shine.a;
    }
    """),
    # fills what the screen does not show; where the ray left the level the installed reflection stays
    ("color    = float4(reflection, coverage);", "before", """reflection += rt_shine.rgb * (1.0f - coverage);
    coverage   += rt_shine.a * (1.0f - coverage);
    """),
    ("hitdepth = hit_uv.z;", "after", """
    if (rt_known > 0.5f && !(all(hit_uv.xy) && !self_or_steep && hit_conf > 1e-3f))
        hitdepth = rt_mirror_z;"""),
]

# No reflection closer than a metre was a guard for the held gun; it keeps that, the floor under a crouched player does not.
# Open ground and roads while it is wet. The installed pass leaves them out: soil without a puddle has no weight at all.
# They are told to the passes after it by a colour no sky has (soil) or a roughness nothing else has (1 of 63).
WET_FILM = """
uniform float4 rt_wet_params; // x strength, 0 = off, y least weight, so the pink of r_rt_reflections 2 is easy to see, z share of the puddles' ripples
float rt_wet_film(float3 P, float3 N, float4 D, float mtl, float hemi, float2 uv)
{
    float wet = saturate(rain_params.y) * smoothstep(0.1f, 0.35f, hemi); // under a roof it stays dry
    bool soil = abs(mtl - MAT_TERRAIN_SENTINEL) <= MAT_TERRAIN_SENTINEL_E; // has its own mark where others tell that they move
    [branch] if (rt_wet_params.x <= 0.0f || wet <= 0.01f)
        return 0.0f;
    // Read here where it can matter. As an argument it was read for every pixel of the pass, in dry weather and with r_rt_wet 0 too.
    [branch] if (!soil && abs(s_motion_vectors.SampleLevel(smp_nofilter, uv, 0).z) > 0.01f)
        return 0.0f;
    float3 nw = normalize(mul((float3x3)m_inv_V, N));
    wet *= smoothstep(0.6f, 0.85f, nw.y);
    [branch] if (wet <= 0.01f || (!soil && (abs(mtl - MAT_FLORA_SENTINEL) <= MAT_FLORA_SENTINEL_E || atmos_is_hud_mtl(mtl))))
        return 0.0f;
    float3 WorldP = mul(m_inv_V, float4(P, 1.0f)).xyz;
#ifdef GP_BUS_DEBRIS_WATER_DECLARED
    if (gp_under_lake(WorldP))
        return 0.0f;
#endif
    float rough, puddle = 0.0f;
    [branch] if (soil)
    {
        rough  = terrain_ground_rough(D, mtl);
        puddle = terrain_puddle(D, mtl);
    }
    else
    {
        HmMaterial M = hm_material(mtl, D);
        rough = (M.cloth || M.rough < 0.4f) ? 1.0f : M.rough; // smoother ones have their own reflection
    }
    float film = 0.5f * wet * (soil ? smoothstep(0.75f, 0.5f, rough) : smoothstep(1.0f, 0.6f, rough));
    if (film <= puddle)
        return 0.0f;
    float fogD = saturate(length(P) * fog_params.w + fog_params.x);
    float fogH = saturate(exp(-WorldP.y * 0.002f));
    float fres = saturate(FresnelDielectric(saturate(dot(N, -normalize(P))), SSR_WATER_IOR) * rt_wet_params.x);
    float w = film * fres * (1.0f - fogD * fogH) * saturate(ssfx_ssr_2.x);
    return (w > 0.008f) ? max(w, rt_wet_params.y) : 0.0f;
}
"""

GLOSS = [
    ("float3 inVec     = normalize(P.xyz);", "before", RIPPLES % ("m_terrain", "rt_wet_params.z")),
    ("float3 SSR_VisibleSky(float3 dir, float intensity", "before", WET_FILM), # Atmospherics 2.69 Hotfix 2 has one more argument
    ("float  hemi = saturate(gbuf_unpack_hemi(Pos.w));", "after", """
    float wet_film = rt_wet_film(P, N, D, mtl, hemi, I.tc0);
    [branch] if (wet_film > 0.0f)
    {
        if (abs(mtl - MAT_TERRAIN_SENTINEL) <= MAT_TERRAIN_SENTINEL_E)
            return float4(1.0f, 0.0f, 0.0f, sqrt(wet_film));
        return ssr_pack(wet_film.xxx, 1.0f / 63.0f, 0.0f, I.hpos.xy);
    }"""),
    ("M.hud || P.z < 1.0f", "after", " && abs(abs(s_motion_vectors.SampleLevel(smp_nofilter, I.tc0, 0).z) - 1.0f) <= 0.05f"),
]

WATER = [
    ("float4 main( vf I ) : SV_Target", "before", REFLECT_LOOKUP),
    ("refl_skybox = SSFX_calc_sky(vreflect) * G_SSR_WATER_SKY_REFLECTION;", "after", """
	float rt_known, rt_mirror_z;
	float4 rt_c = rt_refl_lookup(Pv, 1.0f, rt_known, rt_mirror_z);
	refl_skybox = lerp(refl_skybox * !ssfx_is_underground.x, rt_c.rgb * G_SSR_WATER_MAP_REFLECTION, rt_c.a * rt_known);
	if (rt_known > 0.5f && !all(ssr_hit_uv.xy))
		HitDepth = rt_mirror_z;
	float4 ssfx_is_underground = 0.0f; // done above, for the sky only"""),
]
# The water of Atmospherics 2.69 Hotfix 1. Its picture also says how much of it is sky and which pixels found nothing (ray_state).
WATER_HF1 = [
    ("float4 main( vf I ) : SV_Target", "before", REFLECT_LOOKUP),
    ("refl_skybox = atmos_water_sky(vreflect) * G_SSR_WATER_SKY_REFLECTION;", "after", """
	float rt_known, rt_mirror_z;
	float4 rt_c = rt_refl_lookup(Pv, 1.0f, rt_known, rt_mirror_z);
	const float rt_share = rt_c.a * rt_known;
	refl_skybox = lerp(refl_skybox * !ssfx_is_underground.x, rt_c.rgb * G_SSR_WATER_MAP_REFLECTION, rt_share);
	sky_vis *= 1.0f - rt_share;
	[flatten] if (rt_known > 0.5f)
	{
		ray_state = 0.0f; // the rays know what the screen does not show
		wtr_ray_beside = 0.0f;
	}
	float4 ssfx_is_underground = 0.0f; // done above, for the sky only"""),
    ("float4 p_current  = mul(m_current, P4);", "before", """[flatten] if (!has_hit && rt_known > 0.5f && rt_mirror_z > 0.0f)
	{
		sky_miss = false;
		P4 = float4(Pv * (rt_mirror_z / Pv.z), 1.0f);
	}
	"""),
]


# The weather's fog inside a building: as much of the way as has no sky above it (the grid of the light beams) gets the light
# of the room instead of the fog's own colour. A column that met a wall in front of this place does not count.
COMBINE = [
    ("float3 atmos_ldr_dither(float3 c, float2 pix)", "before", """
Texture2D s_fog_room;
uniform float4 fog_room_right; // w: 1 = on
uniform float4 fog_room_up;
uniform float4 fog_room_forward;
""" + open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "fog_common.hlsli"), encoding="ascii").read() + """
float4 fog_room(float3 Pv) // rgb: light of the closed share of the way, a: that share
{
    float3 way   = mul((float3x3)m_inv_V, Pv);
    float  depth = max(dot(way, fog_room_forward.xyz), 1e-3f);
    float2 at    = (float2(dot(way, fog_room_right.xyz), -dot(way, fog_room_up.xyz)) / depth * 0.5f + 0.5f) * kFogSize - 0.5f;
    at = clamp(at, 0.0f, kFogSize - 1.001f);
    float  far_  = min(depth, kFogFar);
    uint   cell  = uint(clamp(FogCell(far_), 0.0f, float(kFogCells) - 1.0f));
    float  start = cell ? FogDepth(float(cell)) : 0.0f, end = FogDepth(float(cell) + 1.0f);
    float  part  = saturate((far_ - start) / (end - start));
    float4 sum   = 0.0f;
    float  known = 0.0f;
    [unroll] for (uint i = 0; i < 4; i++)
    {
        uint2  o = uint2(i & 1, i >> 1);
        float2 b = lerp(1.0f - frac(at), frac(at), float2(o));
        uint2  t = uint2(at) + o;
        float4 e = s_fog_room.Load(int3(FogTile(cell) + t, 0));
        float4 s = cell ? s_fog_room.Load(int3(FogTile(cell - 1) + t, 0)) : 0.0f;
        float  w = b.x * b.y * (e.a < 0.0f ? 0.001f : 1.0f) + 1e-6f;
        e.a = e.a < 0.0f ? -1.0f - e.a : e.a;
        s.a = s.a < 0.0f ? -1.0f - s.a : s.a;
        sum   += lerp(s * start, e * end, part) * w; // back from averages to sums
        known += w;
    }
    return sum / (known * depth); // open country further out
}

"""),
    ("float        tm_scale        = I.tc0.w;", "before", """
#if defined(SSFX_FOG) && ATMOS_MIP_FOG
    [branch] if (fog_room_right.w > 0.5f && atmos_fog_amt > 0.0f)
    {
        float4 room = fog_room(P.xyz);
        room.a = saturate(room.a);
        color     = color * (1.0f - room.a) + atmos_nofog_lin * ((1.0f - atmos_fog_amt) * room.a) + max(room.rgb, 0.0f) * atmos_fog_amt;
        skyblend *= 1.0f - room.a;
    }
#endif
    """),
    ("float3 color = L.rgb + hdiffuse.rgb + hspecular.rgb;", "after", """
    [flatten] if (probe_light_params.z > 1.5f)
        color = rt_detail_show; // r_rt_detail 2
"""),
]
# Atmospherics smooths the noise of its sun bounce: every dark pixel takes over light from places up to 30 cm away, other ones each
# frame, four frames in turn. In the sharp shadow of a rail that light jumped to and fro. SUN_BOUNCE took the bounce out, so there
# is nothing to smooth. Versions of combine_1.ps without this get COMBINE alone.
COMBINE_CALM = COMBINE + [
    ("if (dot(Nn0, up) > 0.90f) return L0.rgb;", "before", "return L0.rgb; // Probe Light: no sun bounce, no noise\n    "),
]


# Smoke, dust and debris: the vertex shader of all "particles" shaders takes the light of the air from the grid of the light
# beams. The engine swaps it in for one draw at a time (probe_light::LightParticles), with the constants of the installed one:
# it may read nothing but its own buffer, textures and the vertex, or the installed buffers would move to other slots.
SMOKE_LIGHT = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "fog_common.hlsli"), encoding="ascii").read() + """
Texture2D<float4> smoke_grid : register(t100); // OutSmoke in fog_trace.hlsl
Texture2D<float4> smoke_tonemap : register(t101);
cbuffer rt_smoke : register(b13) // SmokeConstants in probe_light.cpp
{
    float4 smoke_eye;     // the view the grid was made from; w: 1 = paint it pink, 2 = the light alone
    float4 smoke_right;   // divided by its half size
    float4 smoke_up;      // w: how far light may lift it above the installed brightness
    float4 smoke_forward; // w: the least share of the installed brightness
    float4 smoke_torch;   // the player's flashlight as a lamp: position, 1 / range^2
    float4 smoke_torch_color; // black = off
    float4 smoke_torch_dir;   // w: cosine of half the cone
};

static const float kSmokeShown = 0.55f; // a white wall this bright in the picture leaves the smoke as its author made it

float3 smoke_light(float3 P)
{
    float3 d     = P - smoke_eye.xyz;
    float  depth = dot(d, smoke_forward.xyz);
    float2 at    = (float2(dot(d, smoke_right.xyz), -dot(d, smoke_up.xyz)) / max(depth, 0.25f) * 0.5f + 0.5f) * kFogSize - 0.5f;
    at = clamp(at, 0.0f, kFogSize - 1.001f);
    float  cell  = clamp(FogCell(depth) - 0.5f, 0.0f, float(kFogCells) - 1.001f);
    float3 light = 0.0f;
    [unroll] for (uint i = 0; i < 8; i++)
    {
        uint3  o = uint3(i & 1, (i >> 1) & 1, i >> 2);
        float3 w = lerp(1.0f - frac(float3(at, cell)), frac(float3(at, cell)), float3(o));
        light += smoke_grid.Load(int3(FogTile(uint(cell) + o.z) + uint2(at) + o.xy, 0)).rgb * (w.x * w.y * w.z);
    }

    float3 to  = smoke_torch.xyz - P; // the falloff of LampLight in probe_scene.hlsli
    float  rsq = max(dot(to, to), 0.0025f), r2 = rsq * smoke_torch.w, window = saturate(1.0f - r2 * r2);
    light += smoke_torch_color.rgb * (window * window / (1.0f + 4.0f * r2) * smoothstep(smoke_torch_dir.w, lerp(smoke_torch_dir.w, 1.0f, 0.25f), -dot(smoke_torch_dir.xyz, to) * rsqrt(rsq)));

    float3 shown = tonemap_sRGB(max(light, 0.0f) * smoke_tonemap.Load(int3(0, 0, 0)).x, PBRN_WHITE) / kSmokeShown;
    shown = max(min(shown, 1.0f), smoke_forward.w) + max(shown - 1.0f, 0.0f) * smoke_up.w; // at most 1 / kSmokeShown at 1
    return lerp(shown, 1.0f, smoothstep(kFogFar * 0.8f, kFogFar, depth));
}

"""

PARTICLE = [
    ("v2p main (vv v)", "before", SMOKE_LIGHT),
    ("return o;", "before", "o.c.rgb = smoke_eye.w == 1.0f ? float3(1.0f, 0.0f, 0.6f) : (smoke_eye.w > 1.0f ? kSmokeShown : o.c.rgb) * smoke_light(v.P.xyz);\n\t"),
]

# The smoke of the player's gun (Bodycam) lights itself with the sun, the open sky and two lamps, walls or not. The light of the air
# takes their place, as bright as a white wall there; the sun keeps its share of it, so the puff still shades itself and glows against it.
GUN_SMOKE = [
    ("SmokeVertex main(", "before", SMOKE_LIGHT),
    ("return o;", "before", """float3 smoke_here = smoke_light(position.xyz) * kSmokeShown; // not o.world: that is relative to the hands' frame
    float  smoke_phase = 0.55 + 1.65 * forward * forward;
    float3 smoke_sun = o.sun / (o.sun + o.diffuse * smoke_phase + 1.e-4);
    o.sun = smoke_here * smoke_sun * smoke_phase;
    o.diffuse = smoke_here * (1 - smoke_sun);
    if (smoke_eye.w == 1.0f)
    {
        o.sun = 0;
        o.diffuse = float3(1.0f, 0.0f, 0.6f);
    }
    """),
]


# Ray traced sun shadows (r_rt_sun): the darker of the rays and the shadow maps, which then hold only what the rays do not know.
_SUN_DECLARE = ('#include "shadow.h"', "before", """
Texture2D s_rt_sun;           // sun_blur.hlsl: 1 = the sun is seen
uniform float4 rt_sun_params; // x 1 = there is one for this view, y width of the maps' own blur, z 1 = paint its shadows pink, w 1 = the maps are not needed
#define RT_SUN_MAP_BLUR rt_sun_params.y
""")
_SUN_LOOKUP = """
	const float rt_sun = rt_sun_params.x > 0.0f ? s_rt_sun.Load(int3(I.hpos.xy, 0)).x : 1.0f;
	[branch] if (rt_sun_params.z > 0.0f && rt_sun < 0.99f)
		return float4(0.6f, 0.0f, 0.4f, 0.0f) * (1.0f - rt_sun);
	s *= rt_sun;
	"""
SUN_NEAR = [_SUN_DECLARE, ("float s_noss = s;", "before", _SUN_LOOKUP)]
SUN_FAR = [_SUN_DECLARE, ("float s_noss = s;", "before", _SUN_LOOKUP)]
# Atmospherics 2.69 Hotfix 2 works out the sun on grass and leaves apart from the rest: up close from the map's own result, and the
# further away, the more from how deep the map says a leaf lies in the shade. With rays the map is empty, so everything lies in the sun.
# At zero distance the result is just the shadow times contact, already in s_rgb in both passes.
_SUN_LEAVES = ("if (leaf_kind > 0", "after", " && rt_sun_params.x <= 0.0f")
SUN_NEAR_HF2 = [_SUN_DECLARE, ("float \ts \t= clouds * s_map;", "before", _SUN_LOOKUP.replace("s *= rt_sun;", "s_map *= rt_sun;")),
                _SUN_LEAVES]
SUN_FAR_HF2 = SUN_FAR + [_SUN_LEAVES]
SUN_MAP = [("#if SUN_QUALITY > 3 // Blocker search ( Penumbra ) and filter", "before", """
#ifdef RT_SUN_MAP_BLUR
	[branch] if (rt_sun_params.w > 0.0f)
		return 1.0f;
#endif
"""), ("float fRatio = 4.0f / float(m_SMAP_res.x);", "after", """
#ifdef RT_SUN_MAP_BLUR
	fRatio *= RT_SUN_MAP_BLUR;
#endif
""")]
# The one of Atmospherics 2.69 Hotfix 1: its blur has three widths, the narrowest is the closest to ours.
SUN_MAP_HF1 = [("int n = shadow_kernel();", "after", """
#ifdef RT_SUN_MAP_BLUR
	[branch] if (rt_sun_params.w > 0.0f)
		return 1.0f;
	if (RT_SUN_MAP_BLUR < 1.0f)
		n = 3;
#endif
""")]


# The player's flashlight (r_rt_lamps), lamps and fires (r_rt_lamp_shadows): the darker of the rays and the shadow map, which then
# holds the grass at most. A lamp whose rays are only coming or going has its whole map, and the picture goes over from one to the other.
_LAMP_LOOKUP = """
Texture2D s_rt_lamp;           // sun_blur.hlsl, four lights with half the width and height each: 1 = the lamp is seen
uniform float4 rt_lamp_place;  // xy where this light's begins
uniform float4 rt_lamp_params; // x the share of the rays, 0 = there are none for this lamp and view, y 1 = paint its shadows pink, zw its last pixel

// Its pixels are the upper left of each four here. In between, those count most that lie as deep as this one.
float rt_lamp_seen(int2 at)
{
	const int2 last = int2(rt_lamp_params.zw), q = at >> 1, odd = at & 1;
	[branch] if (!any(odd)) // the upper left of its four: one texel, not the same read four times
		return s_rt_lamp.Load(int3(min(q, last) + int2(rt_lamp_place.xy), 0)).x;
	const float z = s_position.Load(int3(at, 0)).z;
	float sum = 0.0f, weight = 0.0f;
	[unroll] for (int i = 0; i < 4; ++i)
	{
		if (((i & 1) && !odd.x) || ((i & 2) && !odd.y)) // skip both repeats so the two weights keep their ratio
			continue;
		const int2 side = int2(i & 1, i >> 1);
		const int2 c = min(q + side * odd, last);
		const float w = 1.0f / (0.002f + abs(s_position.Load(int3(c * 2, 0)).z - z) / max(z, 0.01f));
		sum += s_rt_lamp.Load(int3(c + int2(rt_lamp_place.xy), 0)).x * w;
		weight += w;
	}
	return sum / weight;
}
"""
LAMP = [
    ('#include "shadow.h"', "before", _LAMP_LOOKUP),
    ("float s_noss  = s;", "before", """
	const float rt_lamp = rt_lamp_params.x > 0.0f ? rt_lamp_seen(int2(pos2d.xy)) : 1.0f;
	[branch] if (rt_lamp_params.y > 0.0f && rt_lamp < 0.99f)
		return float4(0.6f, 0.0f, 0.4f, 0.0f) * (1.0f - rt_lamp) * max(lightmap.r, max(lightmap.g, lightmap.b));
	s = rt_lamp_params.x < 1.0f ? lerp(s, rt_lamp, rt_lamp_params.x) : s * rt_lamp;
	"""),
]
# Lamps that shine all around and have no shadow map (r_rt_lamp_shadows_all).
LAMP_OPEN = [
    ('#include "atmos_hud_hs.h"', "after", "\n" + _LAMP_LOOKUP),
    ("float4 light = plight_local_shade_d( m, _P.xyz, _N.xyz, _C, ld, att );", "after", """
	const float rt_lamp = rt_lamp_params.x > 0.0f ? rt_lamp_seen(int2(pos2d.xy)) : 1.0f;
	[branch] if (rt_lamp_params.y > 0.0f && rt_lamp < 0.99f)
		return float4(0.6f, 0.0f, 0.4f, 0.0f) * (1.0f - rt_lamp);
	light *= lerp(1.0f, rt_lamp, rt_lamp_params.x);
"""),
]


def apply_any(text, *tables):
    """The first table whose places are all there."""
    for edits in tables[:-1]:
        try:
            return apply(text, edits)
        except ValueError:
            pass
    return apply(text, tables[-1])


def apply(text, edits):
    for anchor, where, add in edits:
        if text.count(anchor) != 1:
            raise ValueError("anchor %r occurs %d times" % (anchor, text.count(anchor)))
        text = text.replace(anchor, add + anchor if where == "before" else anchor + add)
    return text

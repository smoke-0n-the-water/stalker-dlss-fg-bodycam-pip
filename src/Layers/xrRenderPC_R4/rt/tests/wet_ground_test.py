"""Does wet ground ask for rays, with the shaders of an MO2 profile? Usage, after shaders/shader_check.py <modlist> <work dir>:
python -X utf8 wet_ground_test.py <work dir>. About half a minute, on the software renderer."""
import concurrent.futures as cf
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
work = os.path.abspath(sys.argv[1])
tree = os.path.join(work, "trees", "patched")
sys.path.insert(0, r"C:\Users\Walter\Tools\shader_compat")
import shader_compat as base  # noqa: E402

out = os.path.join(work, "wet")
os.makedirs(out, exist_ok=True)
# a flat plane, written with the installed mods' own packing and terrain mark
open(os.path.join(tree, "wet_scene.ps"), "w").write("""
#include "screenspace_common.h"
#include "screenspace_materials.h"
uniform float4 wet_test; // x material, y 1 = soil, z mark, w hemi
uniform float4 wet_bumps; // x depth of the parallax in metres, y tilt of the bumps, z gloss of all of it, 0 = none
uniform float4 wet_slope; // xy how much the ground rises to the right and ahead, z the held gun covers all from this pixel on, 0 = none
float wet_hash(float2 p) { return frac(sin(dot(p, float2(12.9898f, 78.233f))) * 43758.5453f); }
struct Out { float4 position : SV_Target0; float4 color : SV_Target1; float4 mv : SV_Target2; };
Out main(p_screen I)
{
	Out o;
	float2 dir = I.hpos.xy * pos_decompression_params.zw - pos_decompression_params.xy;
	float2 stone = floor(I.hpos.xy / 6.0f); // pebbles of a few pixels
	float2 tilt = (float2(wet_hash(stone), wet_hash(stone + 7.0f)) - 0.5f) * 2.0f * wet_bumps.y;
	o.position = float4(gbuf_pack_normal(normalize(float3(0.001f + tilt.x, 1.0f, 0.001f + tilt.y))),
		(1.7f + wet_hash(stone + 3.0f) * wet_bumps.x) / (wet_slope.x * dir.x + wet_slope.y - dir.y), gbuf_pack_hemi_mtl(wet_test.w, wet_test.x));
	o.color = float4(0.3f, 0.3f, 0.3f, wet_bumps.y > 0.0f ? 0.42f : I.hpos.x * screen_res.z);
	if (wet_bumps.z > 0.0f)
		o.color.a = wet_bumps.z;
	o.mv = float4(0.0f, 0.0f, wet_test.z == -1.0f ? SSFX_MAT_TERRAIN : wet_test.z, 0.0f);
	if (wet_slope.z > 0.0f && I.hpos.x >= wet_slope.z)
	{
		o.position.zw = float2(0.5f, gbuf_pack_hemi_mtl(0.5f, 0.376f));
		o.mv.z = 1.0f;
	}
	if (wet_slope.w > 0.0f) // a round gun all over the picture, with fine bumps
	{
		float a = (I.hpos.x - 0.5f / screen_res.z) * 0.008f;
		float2 dot3 = floor(I.hpos.xy / 3.0f);
		float2 bump = (float2(wet_hash(dot3), wet_hash(dot3 + 5.0f)) - 0.5f) * 2.0f * wet_slope.w;
		o.position = float4(gbuf_pack_normal(normalize(float3(sin(a) + bump.x, bump.y, -cos(a)))), 0.5f, gbuf_pack_hemi_mtl(0.5f, 0.376f));
		o.mv.z = 1.0f;
		o.color = 1.0f;
	}
	return o;
}
""")


def compile_ps(n):
    args = [base.FXC, "/nologo", "/T", "ps_5_0", "/E", "main", "/Fo", os.path.join(out, n + ".cso")]
    for k, v in base.DEFINES.items():
        args += ["/D", "%s=%s" % (k, v)]
    r = subprocess.run(args + [n + ".ps"], cwd=tree, capture_output=True, text=True, errors="replace")
    return r.returncode, r.stdout + r.stderr


def compile_exe():
    vs = glob.glob(r"C:\Program Files*\Microsoft Visual Studio\2022\*\VC\Auxiliary\Build\vcvars64.bat")[0]
    r = subprocess.run('"%s" >nul 2>nul && cl -nologo -std:c++17 -EHsc -O2 "%s" -Fe:wet.exe -link d3d11.lib d3dcompiler.lib dxguid.lib'
                       % (vs, os.path.join(HERE, "wet_ground_test.cpp")), shell=True, cwd=out, capture_output=True, text=True, errors="replace")
    return r.returncode, r.stdout + r.stderr


with cf.ThreadPoolExecutor(4) as pool:
    jobs = [pool.submit(compile_exe)] + [pool.submit(compile_ps, n) for n in ("wet_scene", "ssfx_ssr_gloss", "reflect_input")]
    for j in jobs:
        code, text = j.result()
        if code:
            print("\n".join(l for l in text.splitlines() if "error" in l))
            print("FAIL  does not compile")
            sys.exit(1)
sys.exit(subprocess.run([os.path.join(out, "wet.exe")], cwd=out).returncode)

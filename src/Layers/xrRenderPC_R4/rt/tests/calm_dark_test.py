"""Do narrow dark shadows hold still in combine_1.ps, stock and patched? Usage, after shaders/shader_check.py <modlist> <work dir>:
python -X utf8 calm_dark_test.py <work dir>. Some seconds, on the software renderer."""
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
work = os.path.abspath(sys.argv[1])
sys.path.insert(0, r"C:\Users\Walter\Tools\shader_compat")
import shader_compat as base  # noqa: E402

out = os.path.join(work, "calm")
os.makedirs(out, exist_ok=True)
# a flat wall 3 m ahead in dim light, with the slanted shadow of a rail, 22 pixels wide
SCENE = """
#include "common.h"
struct Out { float4 position : SV_Target0; float4 color : SV_Target1; float4 light : SV_Target2; };
Out main(p_screen I)
{
	Out o;
	o.position = float4(gbuf_pack_normal(float3(0.0f, 0.0f, -1.0f)), 3.0f, gbuf_pack_hemi_mtl(0.5f, 0.2f));
	o.color = float4(0.4f, 0.4f, 0.4f, 0.0f);
	o.light = abs(dot(I.hpos.xy - 128.0f, float2(-0.407f, 0.914f))) < 11.0f ? 0.0f : float4(0.01f, 0.01f, 0.01f, 0.0f);
	return o;
}
"""
# the installed function itself, called the way its main calls it
LIGHT = """
#define main combine_main
#include "combine_1_nomsaa.ps"
#undef main
float4 main(_input I) : SV_Target0
{
	int3 at = int3(I.pos2d.xy, 0);
	float4 L = s_accumulator.Load(at), D = s_diffuse.Load(at), G = s_position.Load(at);
	float3 N = gbuf_unpack_normal(G.xy);
	float4 P = float4(G.z * (I.pos2d.xy * pos_decompression_params.zw - pos_decompression_params.xy), G.z, gbuf_unpack_mtl(G.w));
	return float4(atmos_bnc_denoise(L, I.pos2d.xy, P, normalize(N), D, atmos_bnc_quad(L, P, normalize(N), D, I.pos2d.xy)), 1.0f);
}
"""


def run(args, cwd):
    r = subprocess.run(args, cwd=cwd, capture_output=True, text=True, errors="replace", shell=isinstance(args, str))
    if r.returncode:
        print("\n".join([l for l in (r.stdout + r.stderr).splitlines() if "error" in l][:20]))
        print("FAIL  does not compile")
        sys.exit(1)


defines = [x for k, v in base.DEFINES.items() for x in ("/D", "%s=%s" % (k, v))]
for tree, name, text in (("patched", "calm_scene", SCENE), ("stock", "calm_light", LIGHT), ("patched", "calm_light", LIGHT)):
    folder = os.path.join(work, "trees", tree)
    open(os.path.join(folder, name + ".ps"), "w").write(text)
    run([base.FXC, "/nologo", "/T", "ps_5_0", "/E", "main", "/Fo", os.path.join(out, name + ("" if name == "calm_scene" else "_" + tree) + ".cso")] + defines + [name + ".ps"], folder)
vs = glob.glob(r"C:\Program Files*\Microsoft Visual Studio\2022\*\VC\Auxiliary\Build\vcvars64.bat")[0]
run('"%s" >nul 2>nul && cl -nologo -std:c++17 -EHsc -O2 "%s" -Fe:calm.exe -link d3d11.lib d3dcompiler.lib dxguid.lib' % (vs, os.path.join(HERE, "calm_dark_test.cpp")), out)
sys.exit(subprocess.run([os.path.join(out, "calm.exe")], cwd=out).returncode)

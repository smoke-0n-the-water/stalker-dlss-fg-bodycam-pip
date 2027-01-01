"""Probe Light and RT Reflections shaders: compiles the .hlsl files for D3D12 with the Windows SDK's DXC and embeds the D3D11 sources as text.
Run after changing any .hlsl/.hlsli here: python -I -X utf8 compile.py"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import patches  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
DXC = os.path.join(os.environ["ProgramFiles(x86)"], r"Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe")

for name, source, *more in [(n, n) for n in ("detail_blur", "detail_trace", "fog_trace", "probe_trace", "reflect_trace", "skin", "streak_trace", "sun_blur", "sun_trace", "torch_points", "torch_probes", "tree_wind")] + [("lamp_trace", "sun_trace", "-D", "LAMP"), ("lamp_blur", "sun_blur", "-D", "LAMP"), ("sun_wide", "sun_blur", "-D", "WIDE")]:
    r = subprocess.run([DXC, "-nologo", "-T", "cs_6_5", "-E", "main", "-O3", "-I", HERE, "-Fh", os.path.join(HERE, name + "_cs.h"),
                        "-Vn", "g_%s_cs" % name, *more, os.path.join(HERE, source + ".hlsl")])
    if r.returncode:
        sys.exit(r.returncode)

common = open(os.path.join(HERE, "probe_common.hlsli"), encoding="ascii").read()
fog_common = open(os.path.join(HERE, "fog_common.hlsli"), encoding="ascii").read()


def c_text(t):
    return "\n".join('\t"%s"' % l.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") for l in t.splitlines(True))


out = ["// Made by compile.py from probe_resolve.hlsl, probe_sky.hlsl, probe_cookie.hlsl, gun_mark.hlsl, held_mark.hlsl, reflect_input.hlsl, reflect_water.hlsl, fog_combine.hlsl, probe_common.hlsli and patches.py. Do not edit.\n"]
for name in ("probe_resolve", "probe_sky", "probe_cookie", "gun_mark", "held_mark", "reflect_input", "reflect_water", "fog_combine"):
    text = open(os.path.join(HERE, name + ".hlsl"), encoding="ascii").read().replace('#include "probe_common.hlsli"\n', common).replace('#include "fog_common.hlsli"\n', fog_common)
    out.append("static const char g_%s_hlsl[] =\n" % name)
    out.append(c_text(text) + ";\n")
for name, edits in (("hmodel", patches.HMODEL), ("hmodel_hf2", patches.HMODEL_HF2), ("sun_bounce", patches.SUN_BOUNCE), ("puddles", patches.PUDDLES), ("water", patches.WATER), ("water_hf1", patches.WATER_HF1), ("gloss", patches.GLOSS), ("combine", patches.COMBINE), ("combine_calm", patches.COMBINE_CALM), ("particle", patches.PARTICLE), ("gun_smoke", patches.GUN_SMOKE), ("sun_near", patches.SUN_NEAR), ("sun_far", patches.SUN_FAR), ("sun_near_hf2", patches.SUN_NEAR_HF2), ("sun_far_hf2", patches.SUN_FAR_HF2), ("sun_map", patches.SUN_MAP), ("sun_map_hf1", patches.SUN_MAP_HF1), ("lamp", patches.LAMP), ("lamp_open", patches.LAMP_OPEN)):
    out.append("static const ShaderEdit g_%s_edits[] = {\n" % name)
    for anchor, where, add in edits:
        out.append("\t{\n%s,\n\t%s,\n%s},\n" % (c_text(anchor), "true" if where == "before" else "false", c_text(add)))
    out.append("};\n")
open(os.path.join(HERE, "probe_d3d11_hlsl.h"), "w", encoding="ascii", newline="\n").write("".join(out))

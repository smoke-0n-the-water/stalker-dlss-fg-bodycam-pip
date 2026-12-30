"""Probe Light offline shader check: stacks the shaders of an MO2 profile and compiles every shader Probe Light
touches, stock and patched. Usage: python -X utf8 shader_check.py <modlist.txt> <work dir>
Needs C:\\Users\\Walter\\Tools\\shader_compat (its unpacked vanilla shaders and compile settings)."""
import concurrent.futures as cf
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
modlist, work = sys.argv[1:3]
sys.argv = sys.argv[:1]
os.environ.setdefault("SLOPRAY_REPO_SHADERS", os.path.normpath(os.path.join(HERE, r"..\..\..\..\..\gamedata\shaders\r3")))
sys.path[:0] = [HERE, r"C:\Users\Walter\Tools\shader_compat"]
import shader_compat as base  # noqa: E402
import shader_compat_v080 as v  # noqa: E402
import patches  # noqa: E402

base.WORK = os.path.join(work, "trees")
on = [l[1:].rstrip("\r\n") for l in open(modlist, encoding="utf8") if l.startswith("+")][::-1]
layers = list(v.BASE_LAYERS) + [(n, os.path.join(v.MODS, n)) for n in on]
layers.insert(3, ("loose Anomaly\\gamedata", os.path.join(v.ROOT, "Anomaly", "gamedata")))
stock, owner = base.build_tree("stock", layers)
patched = os.path.join(base.WORK, "patched")
shutil.rmtree(patched, ignore_errors=True)
shutil.copytree(stock, patched)
for name, edits in (("hmodel.h", patches.HMODEL), ("atmos_sun_bounce.h", patches.SUN_BOUNCE),
                    ("screenspace_reflections.h", patches.PUDDLES), ("ssfx_water_ssr.ps", (patches.WATER, patches.WATER_HF1)),
                    ("ssfx_ssr_gloss.ps", patches.GLOSS), ("combine_1.ps", (patches.COMBINE_CALM, patches.COMBINE)), ("particle.vs", patches.PARTICLE), ("bodycam_gun_smoke.vs", patches.GUN_SMOKE),
                    ("accum_sun_near.ps", (patches.SUN_NEAR_HF2, patches.SUN_NEAR)), ("accum_sun_far.ps", (patches.SUN_FAR_HF2, patches.SUN_FAR)), ("shadow.h", (patches.SUN_MAP, patches.SUN_MAP_HF1)), ("accum_base.ps", patches.LAMP),
                    ("accum_omni_unshadowed.ps", patches.LAMP_OPEN)):
    p = os.path.join(patched, name)
    text = patches.apply_any(open(p, encoding="latin-1", newline="").read(), *(edits if isinstance(edits, tuple) else (edits,)))
    open(p, "w", encoding="latin-1", newline="").write(text)
    print("patched", name, "from", owner.get(name))
common = open(os.path.join(HERE, "probe_common.hlsli")).read()
for n in ("probe_resolve", "probe_sky", "probe_cookie", "gun_mark", "held_mark", "reflect_input", "reflect_water", "fog_combine"):
    t = open(os.path.join(HERE, n + ".hlsl")).read().replace('#include "probe_common.hlsli"\n', common).replace('#include "fog_common.hlsli"\n', open(os.path.join(HERE, "fog_common.hlsli")).read())
    open(os.path.join(patched, n + ".ps"), "w").write(t)

names = ["combine_1_nomsaa.ps", "scope_reference_capture.ps", "accum_sun_near_nomsaa_nominmax.ps",
         "accum_sun_near_nomsaa_minmax.ps", "accum_sun_far_nomsaa.ps",
         "accum_spot_normal_nomsaa.ps", "accum_spot_fullsize_nomsaa.ps", "accum_spot_unshadowed_nomsaa.ps",
         "accum_omni_normal_nomsaa.ps", "accum_omni_transluent_nomsaa.ps", "accum_omni_unshadowed_nomsaa.ps",
         "ssfx_ssr.ps", "ssfx_water_ssr.ps", "ssfx_ssr_gloss.ps", "particle.vs", "bodycam_gun_smoke.vs"]
jobs = [(stock, "stock", n) for n in names]
jobs += [(patched, "patched", n) for n in names + ["probe_resolve.ps", "probe_sky.ps", "probe_cookie.ps", "gun_mark.ps", "held_mark.ps", "reflect_input.ps", "reflect_water.ps", "fog_combine.ps"]]
bad = 0
with cf.ThreadPoolExecutor(8) as pool:
    results = pool.map(lambda j: base.compile_one(j[0], j[2], dict(base.DEFINES)), jobs)
    for (_, tag, n), (ok, err) in zip(jobs, results):
        bad += not ok
        print("%-8s %-36s %s" % (tag, n, "ok" if ok else "FAIL"))
        if not ok:
            print("\n".join("    " + str(e) for e in err))


def layout(tree, soft, shader):
    """What the vertex shader of smoke reads and where, as fxc lists it: the engine binds the installed one's for both."""
    out = os.path.join(work, "particle.txt")
    defines = dict(base.DEFINES)
    defines.pop("USE_SOFT_PARTICLES", None)
    if soft:
        defines["USE_SOFT_PARTICLES"] = "1"
    subprocess.run([base.FXC, "/nologo", "/T", "vs_5_0", "/E", "main", "/Fc", out, "/Fo", "NUL"] +
                   [x for k, v in defines.items() for x in ("/D", "%s=%s" % (k, v))] + [shader], cwd=tree, check=True, capture_output=True)
    lines = [l for l in open(out, encoding="latin-1") if l.startswith("//")]
    text = "".join(lines)
    slots = [l.split() for l in lines if len(l.split()) >= 5 and l.split()[2] in ("cbuffer", "texture", "sampler", "buffer")]
    # variables with their offsets, unused ones as well; [unused] differs between the two only when the edits read more
    variables = [" ".join(l.split()) for l in lines if "Offset:" in l]
    signature = text[text.index("// Input signature:"):text.index("// Approximately")] if "// Approximately" in text else text[text.index("// Input signature:"):]
    return slots, variables, signature


for shader, soft in (("particle.vs", False), ("particle.vs", True), ("bodycam_gun_smoke.vs", False)):
    a, b = layout(stock, soft, shader), layout(patched, soft, shader)
    mine = ("smoke_", "rt_smoke")
    same = (a[0] == [x for x in b[0] if not x[1].startswith(mine)], a[1] == [x for x in b[1] if " smoke_" not in x], a[2] == b[2])
    taken = sorted(x[-2] for x in b[0] if x[1].startswith(mine))
    ok = all(same) and len(taken) == 3
    bad += not ok
    print("%s, soft %d: the same slots %s, constants %s, inputs and outputs %s; its own %s: %s" % (shader, soft, *same, taken, "ok" if ok else "FAIL"))
print("failures:", bad)
sys.exit(bool(bad))

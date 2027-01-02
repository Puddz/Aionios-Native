"""Build synthetic NVN probes outside the checkout. No game files are required."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gpu", action="store_true", help="run Vulkan 1.3 stream-out probes with validation")
    args = parser.parse_args()
    tests = Path(__file__).resolve().parent
    vendor = tests.parents[1] / "third_party" / "fefw-recomp"
    nvn = vendor / "runtime/src/gfx/nvn"
    sdk = Path(os.environ["VULKAN_SDK"]).resolve()
    volk = vendor / "build/runtime-gfx/_deps/volk-src"
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)

        def run(*command: str | Path) -> None:
            result = subprocess.run(command, cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, errors="replace")
            print(result.stdout, end="")
            result.check_returncode()
            if "VUID-" in result.stdout or "Validation Error" in result.stdout:
                raise RuntimeError("Vulkan validation failed")

        def build(name: str, *extra: str | Path) -> Path:
            print(name, flush=True)
            exe = work / (name + ".exe")
            run("clang++", "-std=c++20", "-I", sdk / "Include", "-I", nvn, tests / (name + ".cpp"),
                *extra, "-o", exe)
            return exe

        rewrite = build("test_spirv_nan")
        run(rewrite)
        run(build("test_mirror_ranges"))
        run(build("test_range_memo"))
        run(build("test_viewport_fit"))
        run(build("test_touch"))
        run(build("test_combat_buttons"))
        run(build("test_confirm_a"))
        run(build("test_tactics"))
        run(build("test_xc3_tick"))
        run(build("test_xc3_face"))
        run(build("test_quit_menu"))
        run(build("test_mark_checked"))
        run(build("test_cheat_overlap"))
        run(build("test_exact_items"))
        run(build("test_nav_line"))
        run(build("test_far_animation"))
        run(build("test_idle_copies"))
        run(build("test_stale_targets"))
        run(build("test_dmabuf_policy"))
        run(build("test_battle_music"))
        run(build("test_save_date"))
        run(build("test_prompts", "-I", volk, "-I", vendor / "runtime/include"))
        run(build("test_title", "-I", volk, "-I", vendor / "runtime/include", "-lgdi32"))
        run(build("test_counter_scan", "-I", volk, "-I", nvn / "third_party", "-I", vendor / "runtime/include"))
        run(build("test_geometry_xfb", nvn / "nvn_spirv_patch.cpp"), work / "geom.spv")
        run("spirv-val", "--target-env", "vulkan1.3", work / "geom.spv")
        if args.gpu:
            vert = work / "point.vert"
            vert.write_text("#version 450\nvoid main(){gl_Position=vec4(0,0,0,1);}\n")
            run("glslangValidator", "-V", vert, "-o", work / "point.spv")
            probe = build("test_xfb_vulkan", sdk / "Lib/vulkan-1.lib")
            run(probe)
            run(probe, "--statistics")

            # The probe expects (0,0,1), (1,0,1). Supply nonconstant NaN operands in both orders
            # and clamp NaN and infinity. Keep this independent of the register retention fixture.
            numeric = work / "numeric.geom"
            numeric.write_text("""#version 450
layout(points) in;
layout(points, max_vertices=2) out;
layout(location=0, xfb_buffer=0, xfb_offset=0, xfb_stride=12) out vec3 value;
void main() {
    float x = uintBitsToFloat(0x7fc00000u | uint(gl_PrimitiveIDIn));
    float inf = uintBitsToFloat(0x7f800000u | (uint(gl_PrimitiveIDIn) & 0x80000000u));
    value = vec3(min(x,0.0), clamp(x,0.0,1.0), max(1.0,x));
    EmitVertex();
    EndPrimitive();
    value = vec3(max(x,1.0), min(0.0,x), clamp(inf,0.0,1.0));
    EmitVertex();
    EndPrimitive();
}
""")
            run("glslangValidator", "-V", numeric, "-o", work / "numeric.spv")
            run(rewrite, work / "numeric.spv", work / "geom.spv")
            run("spirv-val", "--target-env", "vulkan1.3", work / "geom.spv")
            run(probe)


if __name__ == "__main__":
    main()

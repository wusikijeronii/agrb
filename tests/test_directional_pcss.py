"""Check the production PCSS filter against a circular sun over a straight occluder edge."""
import argparse
import math
import subprocess
import tempfile
from pathlib import Path

INCLUDE = Path(__file__).resolve().parents[1] / "include"
PROBE = """#version 450
#include <agrb/shaders/directional_pcss.glsl>
layout(local_size_x=1) in;
layout(binding=0) uniform sampler2D depths;
layout(binding=2) uniform sampler2D plane;
layout(std430, binding=1) buffer Result { float visibility[]; };
void main()
{
    int x = int(gl_GlobalInvocationID.x);
    int height = int(gl_GlobalInvocationID.y);
    float gap = height == 0 ? 0.002 : height == 1 ? 0.25 : 0.5;
    visibility[7 * height + x] = agrb_directional_pcss(depths,
        vec2(0.5 + float(x - 3) / 16.0, 0.5), 0.25 + gap, vec2(0), vec2(0.5));
    if (x == 0 && height == 0)
    {
        visibility[21] = agrb_directional_pcss(plane, vec2(0.493, 0.5), 0.1 + 0.7 * 0.493 - 0.0001,
                                               vec2(0.7, 0.0), vec2(0.45));
        // Move less than one texel inside a penumbra. Nearest comparisons plateau at both positions.
        float a = agrb_directional_pcss(depths, vec2(0.442, 0.5), 0.5, vec2(0), vec2(0.5));
        float b = agrb_directional_pcss(depths, vec2(0.443, 0.5), 0.5, vec2(0), vec2(0.5));
        visibility[22] = b - a;
        // A pixel spanning eight texels covers two shadowed texels even though its center is lit.
        visibility[23] = agrb_directional_pcss(depths, vec2(0.5 + 2.0 / 128.0, 0.5), 0.5,
            vec2(0), vec2(0), vec2(0), vec3(0,0,1), vec2(8.0 / 128.0, 0));
    }
}
"""


def disk_visibility(distance, radius):
    t = max(-1.0, min(1.0, distance / radius))
    return (math.acos(-t) + t * math.sqrt(1.0 - t * t)) / math.pi


def run(amber, glslc):
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        (folder / "probe.comp").write_text(PROBE)
        subprocess.run([glslc, f"-I{INCLUDE}", "probe.comp", "-o", "probe.spv"], cwd=folder, check=True)
        # Nearest filtering places the infinitely tall blocker edge exactly at u=0.5.
        row = "0.25 " * 64 + "1 " * 64
        slope_row = " ".join(f"{0.1 + 0.7 * (i + 0.5) / 128:.8f}" for i in range(128)) + " "
        script = [
            "#!amber", "SHADER compute probe SPIRV-BIN FILE probe.spv",
            "IMAGE map FORMAT R32_SFLOAT DIM_2D WIDTH 128 HEIGHT 32 DATA " + row * 32 + "END",
            "IMAGE plane FORMAT R32_SFLOAT DIM_2D WIDTH 128 HEIGHT 32 DATA " + slope_row * 32 + "END",
            "SAMPLER closest", "BUFFER result DATA_TYPE float SIZE 24 FILL 0",
            "PIPELINE compute evaluate", "ATTACH probe",
            "BIND BUFFER map AS combined_image_sampler SAMPLER closest DESCRIPTOR_SET 0 BINDING 0",
            "BIND BUFFER plane AS combined_image_sampler SAMPLER closest DESCRIPTOR_SET 0 BINDING 2",
            "BIND BUFFER result AS storage DESCRIPTOR_SET 0 BINDING 1", "END", "RUN evaluate 7 3 1",
        ]
        for height, gap in enumerate((0.002, 0.25, 0.5)):
            for x in range(7):
                distance = (x - 3) / 16
                if height == 0:
                    # A pixel centered on the blocker boundary is half covered.
                    expected, tolerance = (0.5 if distance == 0 else float(distance > 0)), 0.00001
                else:
                    expected, tolerance = disk_visibility(distance, gap * 0.5), 0.09
                script.append(f"EXPECT result IDX {4 * (7 * height + x)} TOLERANCE {tolerance:.6f} EQ {expected:.7f}")
        script.append("EXPECT result IDX 84 EQ 1.0")
        script.append("EXPECT result IDX 88 TOLERANCE 0.001 EQ 0.008")
        script.append("EXPECT result IDX 92 TOLERANCE 0.0001 EQ 0.75")
        (folder / "test.amber").write_text("\n".join(script) + "\n")
        subprocess.run([amber, "test.amber"], cwd=folder, check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--amber", default="amber")
    parser.add_argument("--glslc", default="glslc")
    args = parser.parse_args()
    run(args.amber, args.glslc)

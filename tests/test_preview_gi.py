"""Exercise the application's spatial GI lookup on Vulkan. Requires glslc and Amber."""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

PROBE = """#version 450
layout(local_size_x=1) in;
layout(std430,binding=0) readonly buffer Field { vec4 probes[]; };
layout(std430,binding=1) buffer Readback { vec4 values[]; };
#define AGRB_PREVIEW_LOAD(i) probes[i]
#include <agrb/shaders/preview_gi.glsl>
void main()
{
    const vec3 positions[] = vec3[](vec3(2.5,1.5,1.5), vec3(2.5,1.5,1.5), vec3(3.95,1.5,1.5),
                                    vec3(3.95,1.5,1.5), vec3(5.5,1.5,1.5), vec3(-1,1,1));
    const vec3 normals[] = vec3[](vec3(1,0,0),vec3(-1,0,0),vec3(0,1,0),vec3(1,0,0),vec3(0,1,0),vec3(1,0,0));
    uint i = gl_GlobalInvocationID.x;
    if (i >= 6)
    {
        // The receiver lies inside the occupied wall voxel, at its center.
        // Its shading normal stays tangent, while geometry selects one side of the wall.
        vec3 side = i == 6 ? vec3(-1,0,0) : vec3(1,0,0);
        values[i] = vec4(agrb_preview_irradiance(vec3(4.5,1.5,1.5), side, vec3(0,1,0),
                                                 vec3(0), 1.0, ivec3(8,3,3), 3), 0);
        return;
    }
    values[i] = vec4(agrb_preview_irradiance(positions[i], normals[i], vec3(0), 1.0, ivec3(8,3,3), 3), 0);
}
"""


def run(amber, glslc):
    include = Path(__file__).resolve().parents[1] / "include"
    field = [(0, 0, 0, 0)] * 3
    back_cells = []
    for yz in range(3 * 3):
        for x in range(8):
            back = 6 * (8 * 3 * 3 + yz)
            for face in range(6):
                if x == 4:
                    # Two ambient cubes on one thin sheet. The back offset is relative to base.
                    metadata = (back + 2, 1, 0, 0, 4.5, 0)
                    field.append((0, 1, 0, metadata[face]))
                    back_cells.append((float(face in (0, 2)), 0, 0, 0))
                else:
                    field.append((float(x < 4 and face in (0, 2)), float(x > 4), 0, 0))
    field.extend(back_cells)
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        (folder / "field.bin").write_bytes(b"".join(struct.pack("<4f", *v) for v in field))
        (folder / "lookup.comp").write_text(PROBE)
        subprocess.run([glslc, f"-I{include}", "lookup.comp", "-o", "lookup.spv"], cwd=folder, check=True)
        script = [
            "#!amber", "SHADER compute lookup SPIRV-BIN FILE lookup.spv",
            f"BUFFER field DATA_TYPE vec4<float> SIZE {len(field)} FILE BINARY field.bin",
            "BUFFER out DATA_TYPE vec4<float> SIZE 8 FILL 0",
            "PIPELINE compute probe", "ATTACH lookup",
            "BIND BUFFER field AS storage DESCRIPTOR_SET 0 BINDING 0",
            "BIND BUFFER out AS storage DESCRIPTOR_SET 0 BINDING 1", "END", "RUN probe 8 1 1",
        ]
        for n, rgb in enumerate(("1 0 0", "0 0 0", "1 0 0", "1 0 0", "0 1 0", "0 0 0", "1 0 0", "0 1 0")):
            script.append(f"EXPECT out IDX {16*n} TOLERANCE 0.00001 EQ {rgb} 0")
        (folder / "test.amber").write_text("\n".join(script) + "\n")
        subprocess.run([amber, "test.amber"], cwd=folder, check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--amber", default="amber")
    parser.add_argument("--glslc", default="glslc")
    args = parser.parse_args()
    run(args.amber, args.glslc)

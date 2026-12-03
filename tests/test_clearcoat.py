"""Verify the shipping dielectric coat BRDF against an independent double-precision GGX calculation."""
import argparse
import math
from pathlib import Path
import subprocess
import tempfile


def run(amber, glslc):
    include = Path(__file__).resolve().parents[1] / "include"
    cases = [(1., 1., .25, 1.), (.5, .5, .35, .6), (.1, .3, .6, 1.), (.8, -.2, .4, 1.)]
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shader = ["#version 450", "#include <agrb/shaders/clearcoat.glsl>",
                  "layout(local_size_x=1) in;", "layout(std430,binding=0) buffer Output { vec4 r[]; };",
                  "void main() { vec3 n=vec3(0,0,1);"]
        expectations = []
        for i, (nv, nl, rough, weight) in enumerate(cases):
            vx, lx = math.sqrt(1 - nv*nv), -math.sqrt(1 - nl*nl)
            shader += [f"{{vec3 v=vec3({vx},0,{nv}), l=vec3({lx},0,{nl});",
                       f"float f=agrb_coat_fraction(dot(n,v),{weight});",
                       f"float brdf=agrb_coat_brdf(n,v,l,{rough});",
                       f"r[{i}]=vec4(f,brdf,f*brdf,1.-f);}}"]
            fresnel = weight * (.04 + .96*(1-nv)**5)
            lobe = 0
            if nl > 0:
                nh = (nv + nl)/math.hypot(vx + lx, nv + nl)
                a2 = rough**4
                distribution = a2/(math.pi*(1+(a2-1)*nh**2)**2)
                g = 2/(math.sqrt(1+a2*(1-nv*nv)/(nv*nv))+math.sqrt(1+a2*(1-nl*nl)/(nl*nl)))
                lobe = distribution*g/(4*nv*nl)
            vals = [fresnel, lobe, fresnel*lobe, 1-fresnel]
            expectations.append(f"EXPECT result IDX {16*i} TOLERANCE 0.0002 EQ " + " ".join(f"{v:.8f}" for v in vals))
        (work/"test.comp").write_text("\n".join(shader + ["}"]))
        subprocess.run([glslc, f"-I{include}", "test.comp", "-o", "test.spv"], cwd=work, check=True)
        script = ["#!amber", "SHADER compute brdf SPIRV-BIN FILE test.spv",
                  f"BUFFER result DATA_TYPE vec4<float> SIZE {len(cases)} FILL 0",
                  "PIPELINE compute test", "ATTACH brdf", "BIND BUFFER result AS storage DESCRIPTOR_SET 0 BINDING 0",
                  "END", "RUN test 1 1 1"] + expectations
        (work/"test.amber").write_text("\n".join(script)+"\n")
        subprocess.run([amber, "test.amber"], cwd=work, check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--amber", default="amber")
    parser.add_argument("--glslc", default="glslc")
    args = parser.parse_args()
    run(args.amber, args.glslc)

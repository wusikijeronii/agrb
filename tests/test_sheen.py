"""Compare GPU Charlie BRDF, attenuation and baked moments with independent quadrature."""
import argparse
import math
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def projected(nv, inv_alpha):
    # Positive projection of all microfacet normals, integrated in polar coordinates.
    n = 2048
    result = 0.
    for i in range(n):
        theta = math.pi*(i+.5)/(2*n)
        nh, sh = math.cos(theta), math.sin(theta)
        a, b = nv*nh, math.sqrt(1-nv*nv)*sh
        end = math.pi if a >= b else math.acos(-a/b)
        result += (a*end+b*math.sin(end))*sh**(inv_alpha+1)
    return result*(2+inv_alpha)/(2*n)


def run(amber, glslc):
    data = (ROOT/'src/sheen_lut.inc').read_text()
    packed = bytes(int(v) for v in data.split(',') if v.strip())
    atlas = list(struct.iter_unpack('<4e', packed))
    # Check white-environment energy and mirror symmetry of the four IBL sectors.
    for row in range(32):
        for col in range(32):
            i = row*96+col
            e, p, _, _ = atlas[i]
            assert 0 <= e <= 1.001 and p > 0
            assert abs(e - atlas[i+32][0] - atlas[i+64][0]) < .001
    shader = ['#version 450', '#include <agrb/shaders/sheen.glsl>', 'layout(local_size_x=1) in;',
              'layout(std430,binding=0) buffer Output { vec4 r[]; };','void main(){']
    script = ['#!amber','SHADER compute check SPIRV-BIN FILE test.spv','BUFFER result DATA_TYPE vec4<float> SIZE 3 FILL 0',
              'PIPELINE compute test','ATTACH check','BIND BUFFER result AS storage DESCRIPTOR_SET 0 BINDING 0',
              'END','RUN test 1 1 1']
    for i,(x,y,rough) in enumerate(((9,8,14),(17,8,27),(25,18,23))):
        nv,nl,r=(x/31)**2,(y/31)**2,rough/31
        inv_alpha = 1/max(.01,r*r)
        pv,pl = projected(nv,inv_alpha),projected(nl,inv_alpha)
        av,al = atlas[96*rough+x][1],atlas[96*rough+y][1]
        assert abs(pv-av)<.002 and abs(pl-al)<.002
        cos_phi=.5
        nh=(nv+nl)/math.sqrt(2*(1+nv*nl+math.sqrt((1-nv*nv)*(1-nl*nl))*cos_phi))
        d=(2+inv_alpha)*math.sin(math.acos(nh))**inv_alpha/(2*math.pi)
        correlated=1/(4*(nl*pv+nv*pl-nv*nl))
        shader.append(f'r[{i}]=vec4(agrb_sheen_brdf({nv},{nl},{nh},{r},{av},{al}),0,0,1);')
        script.append(f'EXPECT result IDX {16*i} TOLERANCE 0.001 EQ {d*correlated:.9f} 0 0 1')
    with tempfile.TemporaryDirectory() as root:
        path=Path(root)
        (path/'test.comp').write_text('\n'.join(shader+['}']))
        subprocess.run([glslc,f'-I{ROOT / "include"}','test.comp','-o','test.spv'],cwd=path,check=True)
        (path/'test.amber').write_text('\n'.join(script)+'\n')
        subprocess.run([amber,'test.amber'],cwd=path,check=True)


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--amber',default='amber')
    parser.add_argument('--glslc',default='glslc')
    args=parser.parse_args()
    run(args.amber,args.glslc)

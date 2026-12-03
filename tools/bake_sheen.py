"""Bake directional albedo, Smith projected area and four environment lobes for Charlie cloth."""
import math
import struct
from pathlib import Path

SIZE = 32
STEPS = 96


def projected(nv, exponent):
    # Azimuth-integrated positive projected area of the Charlie microfacet distribution.
    total = 0.
    for i in range(384):
        h = (i + .5) / 384
        a, b = nv*h, math.sqrt((1-nv*nv)*(1-h*h))
        if a >= b:
            integral = 2*math.pi*a
        else:
            phi = math.acos(-a/b)
            integral = 2*(a*phi + b*math.sin(phi))
        total += integral * (1-h*h)**(.5*exponent)
    return total*(2+exponent)/(384*2*math.pi)


def bake():
    raw = bytearray()
    azimuth = [(math.cos(math.pi*(j+.5)/STEPS), math.sin(math.pi*(j+.5)/STEPS)) for j in range(STEPS)]
    for row in range(SIZE):
        exponent = 1/max((row/(SIZE-1))**2, .01)
        samples = []
        for i in range(STEPS):
            nl = (i+.5)/STEPS
            samples.append((nl, math.sqrt(1-nl*nl), projected(nl,exponent)))
        groups = [bytearray() for _ in range(3)]
        for col in range(SIZE):
            nv = (col/(SIZE-1))**2
            sv, pv = math.sqrt(1-nv*nv), projected(nv, exponent)
            sums = [[0.]*4 for _ in range(2)]
            for nl, sl, pl in samples:
                factor = (2+exponent)*nl/(4*(nl*pv+nv*pl-nl*nv)*STEPS*STEPS)
                for j,(c,s) in enumerate(azimuth):
                    x,y = sl*c,sl*s
                    sin2 = max(0,1-(nv+nl)**2/(2*(1+nv*nl+sv*x)))
                    weight = factor*sin2**(.5*exponent)
                    v = sums[j >= STEPS//2]
                    v[0]+=weight;v[1]+=weight*x;v[2]+=weight*y;v[3]+=weight*nl
            groups[0].extend(struct.pack('<4e',sums[0][0]+sums[1][0],pv,0,0))
            for target, moment in zip(groups[1:],sums):
                e,*direction=moment
                target.extend(struct.pack('<4e',e,*(d/e if e>1e-25 else 0 for d in direction)))
        raw.extend(b''.join(groups))
    out = Path(__file__).resolve().parents[1]/'src/sheen_lut.inc'
    out.write_text('\n'.join(','.join(str(b) for b in raw[i:i+24])+',' for i in range(0,len(raw),24))+'\n')


if __name__ == '__main__':
    bake()


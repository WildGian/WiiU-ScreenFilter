"""CPU arithmetic comparison only; not a CafeGLSL or Latte shader test."""
from pathlib import Path
import random, math, struct
root=Path(__file__).resolve().parents[1]
# Single precision model (not GPU instruction rounding/interpolation).
def f(x): return struct.unpack('f',struct.pack('f',x))[0]
def clamp(x): return min(1.,max(0.,x))
rng=random.Random(33)
maxerr=0.; maxcode=0; samples=0
for _ in range(30000):
    rgb=[f(rng.randrange(256)/255) for i in range(3)]
    a=f(rng.randrange(151)/100); b=f(rng.randrange(80,131)/100)
    exponent=f(100/rng.randrange(50,151)); gain=f(rng.randrange(50,151)/100); lift=f(rng.randrange(-20,21)/100)
    luma=f(sum(f(c*f(w)) for c,w in zip(rgb,[.2126,.7152,.0722])))
    x=f(a*b); y=f(f(1-a)*b); bias=f(.5*f(1-b))
    def levels(v):
        v=f(clamp(v)**exponent);v=clamp(f(v*gain));return clamp(f(v+f(f(1-v)*lift)))
    for c in rgb:
        original=f(f(f(f(luma*f(1-a))+f(c*a))-.5)*b+.5)
        fused=f(f(c*x)+f(f(luma*y)+bias))
        old,new=levels(original),levels(fused)
        maxerr=max(maxerr,abs(old-new)); maxcode=max(maxcode,abs(round(old*255)-round(new*255)));samples+=1
assert maxerr < 0.001 and maxcode <= 1,(maxerr,maxcode)
for name in ('filter','gamma','levels','levels_linear'):
    old=(root/'shaders'/f'{name}.frag').read_text(); new=(root/'shaders'/f'{name}_fused.frag').read_text()
    assert 'vec3 rgb = c.rgb * params.x + vec3(y * params.y + params.w);' in new
    assert old.count('pow(')==new.count('pow(')
    assert 'c.a' in new
    assert 'out vec4 params;' in (root/'shaders'/f'{name}_fused.vert').read_text()
print(f'PASS: {samples} channels, max normalized delta {maxerr:.8f}, max 8-bit difference {maxcode} code; all four variants checked')

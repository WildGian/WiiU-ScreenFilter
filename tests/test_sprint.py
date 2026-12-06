"""Host policy and arithmetic checks, not a GX2 implementation."""
from pathlib import Path
import subprocess,tempfile,random,struct
root=Path(__file__).resolve().parents[1];s=(root/'src/main.cpp').read_text()
def extract(start):
    i=s.index(start); j=s.index('{',i); depth=1;k=j+1
    while depth:
        if s[k]=='{':depth+=1
        elif s[k]=='}':depth-=1
        k+=1
    return s[i:k]
policy=extract('static constexpr unsigned fastShaderKind(')
match=extract('static bool textureEntryMatches(')
body='''
int main(){
 for (int gamma=50;gamma<=150;++gamma) for(int gain=50;gain<=150;++gain) for(int black=80;black<=120;++black){
  assert(fastShaderKind(false,true,gamma,gain,black)==0);
  assert(fastShaderKind(true,false,gamma,gain,black)==0);
  bool levels=gain!=100||black!=100;
  unsigned expected=levels?(gamma==50?4:gamma==100?(gain>=100?3:2):1):(gamma==50?5:0);
  assert(fastShaderKind(true,true,gamma,gain,black)==expected);
 }
 GX2Surface a{1,2,3,4}; TextureRegEntry e{a,7,true};
 assert(textureEntryMatches(e,a,7)); assert(!textureEntryMatches(e,a,8));
 for(int i=0;i<4;i++){GX2Surface b=a;b.words[i]++;assert(!textureEntryMatches(e,b,7));}
 e.valid=false;assert(!textureEntryMatches(e,a,7));
}
'''.replace('GX2Surface a{1,2,3,4}', 'GX2Surface a{{1,2,3,4}}')
with tempfile.TemporaryDirectory() as d:
    cpp=Path(d)/'test.cpp';exe=Path(d)/'test'
    cpp.write_text('#include <cassert>\n#include <cstring>\n#include <cstdint>\nstruct GX2Surface{uint32_t words[4];}; struct TextureRegEntry{GX2Surface key;uint32_t epoch;bool valid;};\n'+policy+'\n'+match+'\n'+body)
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra',str(cpp),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True)
def f(x):return struct.unpack('f',struct.pack('f',x))[0]
def clamp(x):return min(1.,max(0.,x))
r=random.Random(34);maxerr=0;maxcode=0
for _ in range(120000):
    x=f(r.uniform(-1,2));gain=f(r.randrange(50,151)/100);lift=f(r.randrange(-20,21)/100);gamma=r.choice([50,100,r.randrange(50,151)])
    old=f(clamp(x)**f(100/gamma));old=clamp(f(old*gain));old=clamp(f(old+f(f(1-old)*lift)))
    if gamma==100 and gain>=1: y=clamp(f(x*gain))
    else:
        y=clamp(x);y=f(y*y) if gamma==50 else f(y**f(100/gamma));y=clamp(f(y*gain))
    new=clamp(f(f(y*f(1-lift))+lift));maxerr=max(maxerr,abs(old-new));maxcode=max(maxcode,abs(round(old*255)-round(new*255)))
assert maxerr<1e-5 and maxcode<=1,(maxerr,maxcode)
assert 'direct && !measure && !profile && cacheTextureRegs.load' in s
assert 'std::memcpy(&entry.key, &textureSource, sizeof(textureSource))' in s
for n in ('levels_fast','levels_linear_fast','levels_linear_bright','levels_square_fast','gamma_square_fast'):
    frag=(root/'shaders'/f'{n}.frag').read_text();vert=(root/'shaders'/f'{n}.vert').read_text()
    assert 'c.a' in frag and 'aPositionUV' in vert
    if n.startswith('levels'): assert 'rgb * levels.z + vec3(levels.y)' in frag and 'out vec3 levels;' in vert
    if 'square' in n: assert 'pow(' not in frag and 'rgb = rgb * rgb;' in frag
    assert f'#include "{n}_gsh.h"' in s and n in (root/'build.sh').read_text()
print(f'PASS: shader selection, texture-key/epoch checks with mock descriptors, 120000 color samples; max delta {maxerr:.8f}, max 8-bit difference {maxcode}')

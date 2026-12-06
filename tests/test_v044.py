"""Recovery: verify first fault is retained and no experimental .43 path remains."""
from pathlib import Path
import subprocess, tempfile
root=Path(__file__).resolve().parents[1]
s=(root/'src/main.cpp').read_text()
a=s.index('static void rememberGPUFault('); b=s.index('static void failGPU(',a)
header='''#include <atomic>
#include <cassert>
#include <cstdint>
struct ColorChannel {};
static ColorChannel tvColor,drcColor;
static std::atomic<int32_t> firstGPUFault{0};
'''
body='''int main(){
 for(int stage: { -50,-51,-53,-54,-55,-57,-60,-61,-62,-63,-64,-79,-80,-90 }) {
   firstGPUFault=0; rememberGPUFault(tvColor,stage); assert(firstGPUFault==stage);
   rememberGPUFault(drcColor,-54); assert(firstGPUFault==stage);
   firstGPUFault=0; rememberGPUFault(drcColor,stage); assert(firstGPUFault==stage-100);
   rememberGPUFault(tvColor,-90); assert(firstGPUFault==stage-100);
 }
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'t.cpp'; exe=Path(d)/'test'; p.write_text('#include <initializer_list>\n'+header+s[a:b]+body)
 subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(p),'-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
assert s.count('firstGPUFault{0}')==1 and 'firstGPUFault.store' not in s
assert s.index('rememberGPUFault(ch, error);')<s.index('failGPU(ch);',s.index('rememberGPUFault(ch, error);'))
for token in ('maximumPerformance','PairContextHandoff','privateContextPrimed','fullShaderKind','levels_full_','sourceCopyBypass','nativeGammaMath'):
 assert token not in s, token
assert 'real_GX2SetupContextStateEx(shaders.ctx, noShadowDisplayList);' in s
assert 'First:%d' in s
assert len(list((root/'shaders').glob('*.frag')))==13
print('PASS: first-fault latch (28 initial stage/channel combinations, later errors never overwrite), legacy context setup, removed .43 experimental paths; UBSan clean.')

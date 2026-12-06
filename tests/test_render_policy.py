"""Host-side test for pure fence decision and source-level regression checks.
Not a GPU emulator or a Wii U build.
"""
from pathlib import Path
import subprocess, tempfile
s=(Path(__file__).resolve().parents[1]/'src/main.cpp').read_text()
a=s.index('static constexpr bool skipCachedShaderFence(')
b=s.index('\n}',a)+2
predicate=s[a:b]
a=s.index("static constexpr bool compactFencePolicy("); b=s.index("\n}",a)+2
predicate += "\n"+s[a:b]
assert 'if (compact && queueCopyFence.load(std::memory_order_relaxed))' in s
assert 'else if (!checkpoint(-64))' in s
assert 'FixedFlag queueCopyFence{true}' in s
assert 'shaderCache.fused == fused' in s
assert 'if ((!wasReady && !openingFast) || !readyNow)' in s
assert 'GX2SetPixelSampler(&shaders.sampler, shaders.samplerUnit)' in s
assert not any(t in s for t in ('earlyTV','earlyDRC','tvEarly','drcEarly','eligibleEarly','Early TV','Early DRC'))
assert 'const bool measure = tvScanPath && profile && !skipTVReadback.load()' in s
assert 'if (isDRC && drcAtSwap.load() && !detailedTiming.load()) {\n        real_GX2CopyColorBufferToScanBuffer(buffer, target);\n        return;' in s
# Keep the original checkpoints which protect copy, draw, context setup and lifetime.
for error in (-50,-51,-54,-57,-60,-61,-62,-63,-64,-79,-80,-53):
    assert f'checkpoint({error})' in s
assert 'skipCachedShaderFence(shaderHit, hit, tvScanPath || drcScanPath, measure, fastCachedFence.load())' in s
assert 'if (tvWarmupStreak < outputWarmup(fastOutputWarmup.load(), rapidStartActive(), tvWarmupFrames))' in s
assert 'if (drcWarmupStreak < outputWarmup(fastOutputWarmup.load(), rapidStartActive(), drcWarmupFrames))' in s
body='''
int main() {
  for(int n=0;n<32;++n){
    bool shader=n&1, scratch=n&2, scan=n&4, measure=n&8, enabled=n&16;
    assert(skipCachedShaderFence(shader,scratch,scan,measure,enabled)==(n==23));
  }
  for(int n=0;n<64;++n) { assert(compactFencePolicy(n&1,n&2,n&4,n&8,n&16,n&32)==(n==39)); }
  std::cout << "PASS: fence predicate (32 combinations); source checks for removed Early, retained mandatory fences, diagnostic readback and DRC fast dispatch\\n";
}
'''
with tempfile.TemporaryDirectory() as d:
    cpp=Path(d)/'test.cpp'; exe=Path(d)/'test'
    cpp.write_text('#include <cassert>\n#include <iostream>\n'+predicate+'\n'+body)
    subprocess.run(['g++','-std=c++20','-Wall','-Wextra',str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)

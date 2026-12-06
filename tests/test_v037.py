"""Host policy checks; not GPU ordering or WUPS hardware validation."""
from pathlib import Path
import subprocess,tempfile
s=(Path(__file__).resolve().parents[1]/'src/main.cpp').read_text()
def extract(start):
 i=s.index(start);j=s.index('{',i);depth=1;k=j+1
 while depth:
  if s[k]=='{':depth+=1
  elif s[k]=='}':depth-=1
  k+=1
 return s[i:k]
policy=s[s.index('struct WarmupPolicy'):s.index('static std::atomic<uint32_t> titleWarmupMs')].replace('static constexpr DiscardedCounter','static std::atomic<uint32_t>')
body='''
int main(){
 constexpr uint64_t game=0x000500001010EC00ULL,home=0x0005001010040200ULL;
 for(int n=0;n<16;++n){
  bool interrupted=n&1, unsafe=n&2, quick=n&4, rapid=n&8;
  auto p=policyForInterruptedStart(game,interrupted,unsafe,quick,rapid,gamePolicy);
  assert(p.ms==(interrupted&&!unsafe&&quick?(rapid?100:500):1500));
  assert(policyForInterruptedStart(home,interrupted,unsafe,quick,rapid,homePolicy).ms==3000);
 }
 for(int n=0;n<32;++n) assert(queueDrawPolicy(n&1,n&2,n&4,n&8,n&16)==(n==19));
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'test.cpp';exe=Path(d)/'test';p.write_text('#include <atomic>\n#include <cassert>\n#include <cstdint>\n'+policy+'\n'+extract('static constexpr bool queueDrawPolicy(')+body)
 subprocess.run(['g++','-std=c++20','-Wall','-Wextra',str(p),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True)
f=extract('static bool filteredCopy(ColorChannel &ch,')
assert f.index('const bool mergeFinal = finalFencePolicy')<f.index('const bool queuedDraw = queueDrawPolicy')<f.index('GX2DrawEx(')<f.index('else if (!checkpoint(-63))')<f.index('GX2Invalidate(GX2_INVALIDATE_MODE_TEXTURE | GX2_INVALIDATE_MODE_COLOR_BUFFER,\n                  output.surface.image')<f.index('GX2CopySurface(&output.surface')<f.index('if (!restoreGameContext()) return true;',f.index('GX2CopySurface(&output.surface'))<f.index('releaseShaders(true); releaseSurfaces(true);')
assert 'if (mergeFinal)' in f and 'else if (!checkpoint(-79))' in f
assert 'const bool lateRestore = scanDestination' in f
assert 'startupInterrupted.exchange(false)' in extract('static void rearmForegroundLocked() {')
assert '!ready && isQuickStartPolicy(titleWarmupMs.load())' in extract('ON_RELEASE_FOREGROUND()')
assert 'skipSameGamma' not in s and 'FixedFlag queueDrawCompletion{true}' in s
print('PASS: interrupted startup policies, queued draw eligibility and source ordering')

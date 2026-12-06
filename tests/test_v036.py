"""Host policy and source-order tests, NOT an emulator of GX2 or AVM."""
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
header='''#include <atomic>
#include <cassert>
#include <cstdint>
constexpr int GX2_TILE_MODE_LINEAR_ALIGNED=1;
struct GX2Surface { void *image=nullptr; int width=0,height=0,format=0,tileMode=0; };
struct GX2ColorBuffer { GX2Surface surface; };
struct TVScratchCache { GX2ColorBuffer input,output; bool ready=false; };
struct Gamma { std::atomic<int32_t> pending{0}; }; static Gamma tv;
static std::atomic<bool> gpuFault{false}; static std::atomic_flag busy=ATOMIC_FLAG_INIT;
static std::atomic<uint32_t> gammaPreWrites{0};
static bool ready=true; static bool canFilter(){return ready;}
static int requests=0,last=0; static void applyRequest(Gamma&,int p){++requests;last=p;}
'''
body='''
int main(){
 for (int n=0;n<32;++n) assert(finalFencePolicy(n&1,n&2,n&4,n&8,n&16)==(n==31));
 int a,b; GX2Surface source{&a,1280,720,7,2}; TVScratchCache c;
 c.output.surface={&b,1280,720,7,2}; c.ready=true;
 assert(scratchMatches(c,source)); // staging intentionally absent
 c.input.surface={&a,1280,720,7,1}; assert(scratchMatches(c,source));
 c.input.surface.width=640; assert(!scratchMatches(c,source));
 c.input.surface={}; c.output.surface.tileMode=1; assert(!scratchMatches(c,source));
 c.output.surface.tileMode=2;c.ready=false;assert(!scratchMatches(c,source));
 tv.pending=120;applyPendingTVGamma(false,true);assert(requests==0 && tv.pending==120);
 ready=false;applyPendingTVGamma(true,true);assert(requests==0 && tv.pending==120);
 ready=true;gpuFault=true;applyPendingTVGamma(true,true);assert(requests==0 && tv.pending==120);
 gpuFault=false;busy.test_and_set();applyPendingTVGamma(true,true);assert(requests==0 && tv.pending==120);busy.clear();
 applyPendingTVGamma(true,true);applyPendingTVGamma(true,false);assert(requests==1 && last==120 && gammaPreWrites==1 && tv.pending==0);
 tv.pending=100;applyPendingTVGamma(true,false);assert(requests==2 && last==100 && gammaPreWrites==1);
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'test.cpp';exe=Path(d)/'test';p.write_text(header+extract('static constexpr bool finalFencePolicy(')+'\n'+extract('static bool scratchMatches(')+'\n'+extract('static void applyPendingTVGamma(')+body)
 subprocess.run(['g++','-std=c++20','-Wall','-Wextra',str(p),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True)
f=extract('static bool filteredCopy(ColorChannel &ch,')
assert f.index('if (inputRebuilt)') < f.index('GX2CopySurface(&buffer->surface')
assert f.index('if (!checkpoint(-63))') < f.index('GX2CopySurface(&output.surface') < f.index('if (!restoreGameContext()) return true;',f.index('GX2CopySurface(&output.surface')) < f.index('retireStaging(surfaceCache,') < f.index('releaseShaders(true); releaseSurfaces(true);')
assert 'if (input.surface.image) DCFlushRange' in f and 'if (inputRebuilt && hit' in f
assert 'cache.directStreak == 64u && cache.input.surface.image' in extract('static bool retireStaging(')
assert 'if (verbose)' in f and 'samplePassTV' in f
swap=extract('DECL_FUNCTION(void, GX2SwapScanBuffers) {')
assert 'if (gammaBeforeSwap.load(std::memory_order_relaxed)) applyPendingTVGamma(gammaSafe, true);\n    real_GX2SwapScanBuffers();\n    applyPendingTVGamma(gammaSafe, false);' in swap
print('PASS: final fence policy, scratch match with absent staging, gamma request safety/one-shot ordering; source checks for fallback allocation and final fence before freeing')

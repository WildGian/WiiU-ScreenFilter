"""Exercise actual rearm function with host stubs; no GX2 hardware emulation."""
from pathlib import Path
import subprocess,tempfile
s=(Path(__file__).resolve().parents[1]/'src/main.cpp').read_text()
def extract(start):
 i=s.index(start); j=s.index('{',i); depth=1; k=j+1
 while depth:
  if s[k]=='{':depth+=1
  if s[k]=='}':depth-=1
  k+=1
 return s[i:k]
policy=s[s.index('struct WarmupPolicy'):s.index('static std::atomic<uint32_t> titleWarmupMs')].replace('static constexpr DiscardedCounter','static std::atomic<uint32_t>')
helper=extract('static void rearmForegroundLocked() {')
header='''#include <atomic>
#include <cassert>
#include <cstdint>
static constexpr uint64_t game=0x000500001010EC00ULL;
static uint64_t id=game; static uint64_t OSGetTitleID(){return id;}
static std::atomic<bool> titleForeground{true}, foregroundRearm{true}, gpuFault{false}, menuActive{false}, fastResumeEnabled{true},zeroDelayResume{true},firstReadyFrame{true},quickGameStart{true},rapidGameStart{true};
static std::atomic<uint32_t> instantFG{0};
struct Color{std::atomic<bool> armed{true};}; static Color tvColor,drcColor;
struct Gamma{std::atomic<int> pending{0},percent{120};std::atomic<bool> enabled{true};};static Gamma tv;
static int tvCopies=2,drcCopies=2, resets=0;
static void resetTitleProgress(){++resets;}
static void rearmFiltersLocked(){tvCopies=drcCopies=0;}
'''
body='''
int main(){
 resumeEligible=true;rearmForegroundLocked();
 assert(!foregroundRearm && !resumeEligible && titleWarmupMs==0 && titleWarmupFrames==1 && fastOutputWarmup && instantFG==1 && resets==1);
 assert(tvCopies==0 && drcCopies==0 && tv.pending==120);
 ++tvCopies;rearmForegroundLocked();assert(tvCopies==1 && resets==1);
 foregroundRearm=true;resumeEligible=true;resumeCopyHazard=true;rearmForegroundLocked();assert(titleWarmupMs==1500 && !fastOutputWarmup);
 foregroundRearm=true;resumeEligible=true;resumeCopyHazard=false;zeroDelayResume=false;rearmForegroundLocked();assert(titleWarmupMs==17 && titleWarmupFrames==2 && fastOutputWarmup);
 foregroundRearm=true;resumeEligible=true;zeroDelayResume=true;gpuFault=true;rearmForegroundLocked();assert(titleWarmupMs==1500 && !fastOutputWarmup);
 foregroundRearm=true;resumeEligible=true;gpuFault=false;menuActive=true;rearmForegroundLocked();assert(titleWarmupMs==1500 && !tvColor.armed && !drcColor.armed);
 menuActive=false; foregroundRearm=true; startupInterrupted=true; resumeEligible=false; resumeCopyHazard=false;
 rearmForegroundLocked(); assert(titleWarmupMs==100 && titleWarmupFrames==6 && startupRestarts==1 && !startupInterrupted);
 foregroundRearm=true; startupInterrupted=true; rapidGameStart=false; rearmForegroundLocked(); assert(titleWarmupMs==500 && startupRestarts==2);
 foregroundRearm=true; startupInterrupted=true; resumeCopyHazard=true; rearmForegroundLocked(); assert(titleWarmupMs==1500 && startupRestarts==2);
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'test.cpp';exe=Path(d)/'test';p.write_text(header+policy+'\nstatic std::atomic<uint32_t> titleWarmupMs{1500}, titleWarmupFrames{45};\n'+helper+body)
 subprocess.run(['g++','-std=c++20','-Wall','-Wextra',str(p),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True)
copy=extract('DECL_FUNCTION(void, GX2CopyColorBufferToScanBuffer,')
assert copy.index('rearmForegroundLocked();')<copy.index('++tvCopies')<copy.index('++drcCopies')
assert 'resumeCopyHazard.store(true)' in copy
unbind=extract('static void beforeContextUnbind() {')
assert 'mayOpenResumeBeforeUnbind(tn, tok, dn, dok)' in unbind and 'advanceTitleGate();' in unbind and '!rearmRequested.load()' in unbind
assert 'if (deferInitial)' in s and 'else if (!checkpoint(-50))' in s and 'if (!checkpoint(-54))' in s
assert 'GX2SetPixelTexture(texture, shaders.samplerUnit)' in s
assert 'contextSetCalls' not in s and 'tvFirstMask' not in s
print('PASS: actual rearm helper, reset once before new evidence, conservative hazard/fault/menu fallback, source-order checks')

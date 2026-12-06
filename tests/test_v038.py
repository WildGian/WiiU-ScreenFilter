"""Compile the actual new gate helpers against a small host GX2/lifecycle mock.
This does not emulate Latte, execute the entire plugin, or certify hardware safety.
"""
from pathlib import Path
import subprocess,tempfile,itertools
s=(Path(__file__).resolve().parents[1]/'src/main.cpp').read_text()
def extract(start):
 i=s.index(start);j=s.index('{',i);depth=1;k=j+1
 while depth:
  if s[k]=='{':depth+=1
  elif s[k]=='}':depth-=1
  k+=1
 return s[i:k]
header=r'''
#include <atomic>
#include <cassert>
#include <cstdint>
static std::atomic<bool> firstGameFrame{true}, titleForeground{true}, titleGateReady{false},foregroundRearm{false},rearmRequested{false},menuActive{false},gpuFault{false},resumeCopyHazard{false},firstReadyFrame{true},drcAtSwap{true},fastOutputWarmup{false};
static std::atomic<uint32_t> titleEligible{0},titleWaitMs{0},titleWarmupMs{100},titleWarmupFrames{6},gateOpens{0},validatedStarts{0};
static uint32_t titleStreak=0;
static bool rapid=true, game=true, mainCore=true, displayList=false, badContext=false, validTV=true, validDRC=true;
static bool rapidStartActive(){return rapid;}
static bool isGameTitle(uint64_t){return game;}
static uint64_t OSGetTitleID(){return 1;}
static bool onGraphicsCore(){return mainCore;}
static bool GX2GetDisplayListWriteStatus(){return displayList;}
static int contextError(){return badContext?-72:0;}
struct Channel{std::atomic<bool> enabled{true},armed{true};bool isNeutral=false;};
static Channel tvColor,drcColor;
static bool neutral(Channel& c){return c.isNeutral;}
static int t1,t2;static int* OSGetCurrentThread(){return &t1;}
static int* tvCopyThread=&t1;static int* drcCopyThread=&t1;
static uint32_t tvCopies=1,drcCopies=1;static bool tvCopySafe=true,drcCopySafe=true;
static std::atomic<bool> tvCopyContended{false},drcCopyContended{false};
struct GX2ColorBuffer{bool valid=false;};enum GX2ScanTarget{GX2_SCAN_TARGET_TV,GX2_SCAN_TARGET_DRC};
static void GX2GetCurrentScanBuffer(GX2ScanTarget t,GX2ColorBuffer* b){b->valid=t==GX2_SCAN_TARGET_TV?validTV:validDRC;}
static bool validScan(const GX2ColorBuffer& b){return b.valid;}
'''
body=r'''
void reset(){titleGateReady=false;titleForeground=true;foregroundRearm=false;rearmRequested=false;menuActive=false;gpuFault=false;resumeCopyHazard=false;firstGameFrame=true;firstReadyFrame=true;drcAtSwap=true;fastOutputWarmup=false;titleWarmupMs=100;titleWarmupFrames=6;titleEligible=0;titleWaitMs=0;titleStreak=0;gateOpens=0;validatedStarts=0;rapid=game=mainCore=validTV=validDRC=true;displayList=badContext=false;tvColor.enabled=drcColor.enabled=tvColor.armed=drcColor.armed=true;tvColor.isNeutral=drcColor.isNeutral=false;tvCopies=drcCopies=1;tvCopySafe=drcCopySafe=true;tvCopyContended=drcCopyContended=false;tvCopyThread=drcCopyThread=&t1;}
void reject(){assert(!tryOpenValidatedStartup());assert(!titleGateReady && titleWarmupMs==100 && titleWarmupFrames==6 && !fastOutputWarmup && gateOpens==0);}
int main(){
 for(unsigned n=0;n<16;n++){bool tn=n&1,tok=n&2,dn=n&4,dok=n&8;assert(allRequestedReady(tn,tok,dn,dok)==((tn||dn)&&(!tn||tok)&&(!dn||dok)));assert(mayOpenResumeBeforeUnbind(tn,tok,dn,dok)==(((tn||dn)&&tok&&dok)||(tn&&tok)));}
 reset();assert(tryOpenValidatedStartup());assert(titleGateReady && titleWarmupMs==0 && titleWarmupFrames==1 && titleEligible==1 && fastOutputWarmup && validatedStarts==1);assert(!tryOpenValidatedStartup() && gateOpens==1);
 reset();firstGameFrame=false;reject();reset();rapid=false;reject();reset();game=false;reject();reset();titleForeground=false;reject();reset();foregroundRearm=true;reject();reset();rearmRequested=true;reject();reset();menuActive=true;reject();reset();gpuFault=true;reject();reset();resumeCopyHazard=true;reject();reset();firstReadyFrame=false;reject();reset();mainCore=false;reject();reset();displayList=true;reject();reset();badContext=true;reject();
 reset();tvCopies=0;reject();reset();drcCopies=0;reject();reset();tvCopySafe=false;reject();reset();drcCopySafe=false;reject();reset();tvCopyContended=true;reject();reset();drcCopyContended=true;reject();reset();tvCopyThread=&t2;reject();reset();drcCopyThread=&t2;reject();reset();validTV=false;reject();reset();validDRC=false;reject();reset();drcAtSwap=false;reject();reset();tvColor.armed=false;reject();reset();drcColor.armed=false;reject();
 reset();drcColor.enabled=false;validDRC=false;drcCopies=0;assert(tryOpenValidatedStartup());reset();tvColor.enabled=false;validTV=false;tvCopies=0;assert(tryOpenValidatedStartup());reset();tvColor.isNeutral=drcColor.isNeutral=true;reject();
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'test.cpp';exe=Path(d)/'test';p.write_text(header+'\n'+extract('static bool coveredCopy(')+'\n'+extract('static constexpr bool mayOpenResumeBeforeUnbind(')+'\n'+extract('static constexpr bool allRequestedReady(')+'\n'+extract('static bool tryOpenValidatedStartup()')+body)
 subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror',str(p),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True)
swap=extract('DECL_FUNCTION(void, GX2SwapScanBuffers)')
assert swap.index('tryOpenValidatedStartup()')<swap.index('tryTVAtSwap()')<swap.index('real_GX2SwapScanBuffers();',swap.index('tryTVAtSwap()'))
unbind=extract('static void beforeContextUnbind() {')
assert 'tryOpenValidatedStartup()' not in unbind and 'mayOpenResumeBeforeUnbind(tn, tok, dn, dok)' in unbind
assert 'coveredCopy(tvCopies' in unbind and 'coveredCopy(drcCopies' in unbind
assert 'skipSameGamma' not in s and 'applicationStartTick' not in s
assert 'if (deferInitial) { if (verbose)' in s and 'if (queuedDraw) { if (verbose)' in s and 'if (mergeFinal) { if (verbose)' in s
print('PASS: actual first-frame gate, 16 boolean combinations, invalid output/lifecycle cases, one-shot gate, partial TV resume, lean counter and swap ordering checks')

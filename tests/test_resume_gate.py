from pathlib import Path
import subprocess
import tempfile
p=Path(__file__).resolve().parents[1]/'src/main.cpp'; s=p.read_text()
def extract(start):
 i=s.index(start); j=s.index('{',i); depth=1; k=j+1
 while depth:
  if s[k]=='{':depth+=1
  if s[k]=='}':depth-=1
  k+=1
 return s[i:k]
policy=s[s.index('struct WarmupPolicy'):s.index('static std::atomic<uint32_t> titleWarmupMs')].replace('static constexpr DiscardedCounter','static std::atomic<uint32_t>')
progress=s[s.index('static OSTime titleStableSince'):s.index('static bool canFilter()')].replace('static constexpr DiscardedCounter titleWaitMs{0}, titleEligible{0};','static std::atomic<uint32_t> titleWaitMs{0}, titleEligible{0};')
advance=extract('static void advanceTitleGate() {')
release=extract('ON_RELEASE_FOREGROUND()').replace('ON_RELEASE_FOREGROUND()', 'void release()')
acquire=extract('ON_ACQUIRED_FOREGROUND()').replace('ON_ACQUIRED_FOREGROUND()', 'void acquire()')
header='''#include <atomic>
#include <cassert>
#include <cstdint>
#include <iostream>
using OSTime=uint64_t;
static constexpr uint64_t game=0x000500001010EC00ULL, home=0x0005001010040200ULL;
static uint64_t id=game; static OSTime clockMs=100;
static std::atomic<bool> titleForeground{true}, titleGateReady{false}, foregroundRearm{false}, menuActive{false}, fastResumeEnabled{true},gpuFault{false},menuFastEligible{false},zeroDelayResume{true},firstReadyFrame{true},quickGameStart{false},rapidGameStart{false};
static std::atomic<uint32_t> gateOpens{0}, foregroundReleases{0}, duplicateAcquires{0}, foregroundReturns{0};
static uint32_t invalidations=0; static void invalidateContext(){++invalidations;}
static uint64_t OSGetTitleID(){return id;} static int OSGetCoreId(){return 1;} static int GX2GetMainCoreId(){return 1;}
static bool displayList=false; static bool GX2GetDisplayListWriteStatus(){return displayList;} static OSTime OSGetSystemTime(){return clockMs;} static OSTime OSTicksToMilliseconds(OSTime t){return t;}
static int contextStatus=0; static int contextError(){return contextStatus;}
struct Channel{std::atomic<bool> armed{true}, enabled{true}; std::atomic<uint32_t> done{10};}; static Channel tvColor,drcColor; static bool neutral(Channel&){return false;}
static int thread; static int* OSGetCurrentThread(){return &thread;}
static int* tvCopyThread=&thread; static int* drcCopyThread=&thread;
static uint32_t tvCopies=1,drcCopies=1; static bool tvCopySafe=true,drcCopySafe=true;
static std::atomic<bool> tvCopyContended{false},drcCopyContended{false};
static constexpr uint32_t titleMaxGapMs=250;
'''
# Use the actual policy declarations and release/acquire hooks, plus a minimal stub of render-side policy selection.
body='''
void chooseResume(){assert(foregroundRearm.exchange(false)); const auto policy=policyForResume(OSGetTitleID(),resumeEligible.exchange(false),gpuFault.load()||menuActive.load()||!fastResumeEnabled.load()); titleWarmupMs.store(policy.ms);titleWarmupFrames.store(policy.frames);resetTitleProgress();fastOutputWarmup.store(policy.ms==gameResumePolicy.ms);}
void steps(int n,int delta){for(int i=0;i<n;++i){advanceTitleGate();clockMs+=delta;}}
int main(){
 assert(policyForTitle(game).ms==1500 && policyForTitle(home).ms==3000);
 assert(policyForResume(game,true,false).ms==17 && policyForResume(game,true,false).frames==2);
 assert(policyForResume(game,false,false).ms==1500);
 assert(policyForResume(game,true,true).ms==1500);
 assert(policyForResume(home,true,false).ms==17);
 assert(resumeOutputWarmupFrames==0);
 for(int n=0;n<32;++n) assert(mayFilterOpeningFrame(n&1,n&2,n&4,n&8,n&16)==(n==30));
 titleGateReady=true;release();release();assert(resumeEligible && foregroundReleases==1);acquire();acquire();assert(duplicateAcquires==1);chooseResume();
 assert(!resumeEligible && titleWarmupMs==17 && !titleGateReady && fastOutputWarmup);
 steps(1,17);assert(!titleGateReady);steps(1,17);assert(titleGateReady);
 release();acquire();chooseResume();contextStatus=-72;steps(40,20);assert(!titleGateReady && titleEligible==0);contextStatus=0;
 tvCopies=0;drcCopies=0;steps(40,20);assert(!titleGateReady && titleEligible==0);tvCopies=1;
 steps(1,20);assert(titleEligible==1 && !titleGateReady);displayList=true;steps(1,20);assert(titleEligible==0);displayList=false;
 steps(1,20);clockMs+=300;steps(1,20);assert(titleEligible==1 && !titleGateReady);steps(4,20);assert(titleGateReady);
 release();acquire();chooseResume();release();acquire();chooseResume();assert(titleWarmupMs==1500 && !fastOutputWarmup);
 titleGateReady=true;tvColor.done=0;release();acquire();chooseResume();assert(titleWarmupMs==1500);tvColor.done=10;
 titleGateReady=true;release();acquire();chooseResume();fastResumeEnabled=false;advanceTitleGate();assert(titleWarmupMs==1500 && !fastOutputWarmup);fastResumeEnabled=true;
 titleGateReady=true;release();acquire();chooseResume();gpuFault=true;advanceTitleGate();assert(titleWarmupMs==1500 && !fastOutputWarmup);gpuFault=false;
 id=home;titleGateReady=true;release();acquire();chooseResume();assert(titleWarmupMs==17 && titleWarmupFrames==2); steps(5,17);assert(titleGateReady);
 assert(policyForResume(home,false,false).ms==3000);assert(policyForResume(home,true,true).ms==3000);
 // zero delay is explicitly selected only for an already proven title.
 assert(policyForResume(game,true,false,true).ms==0 && policyForResume(game,true,false,true).frames==1);
 assert(policyForResume(game,false,false,true).ms==1500);
 assert(policyForResume(home,true,true,true).ms==3000);
 assert(policyForStart(game,true).ms==500 && policyForStart(game,true).frames==15);
 assert(policyForStart(home,true).ms==3000 && policyForStart(game,false).ms==1500);
 id=game; titleGateReady=false; foregroundRearm=false; titleWarmupMs=0; titleWarmupFrames=1; fastOutputWarmup=true; resetTitleProgress();
 tvCopies=0; drcCopies=0; steps(2,20); assert(!titleGateReady);
 tvCopies=1; contextStatus=-72; steps(2,20); assert(!titleGateReady); contextStatus=0;
 tvCopyContended=true; steps(2,20); assert(!titleGateReady); tvCopyContended=false;
 steps(1,20); assert(titleGateReady && titleEligible==1 && titleWaitMs==0);
 titleGateReady=false; resetTitleProgress(); zeroDelayResume=false; steps(1,20); assert(titleWarmupMs==1500 && !titleGateReady); zeroDelayResume=true;
 titleGateReady=false; titleWarmupMs=500; titleWarmupFrames=15; quickGameStart=true; resetTitleProgress(); steps(15,20); assert(!titleGateReady); steps(20,20); assert(titleGateReady);
 assert(policyForStart(game,true,true).ms==100 && policyForStart(game,true,true).frames==6);
 assert(policyForStart(home,true,true).ms==3000 && policyForStart(game,false,true).ms==1500);
 assert(outputWarmup(false,true,8)==2 && outputWarmup(false,true,3)==2 && outputWarmup(true,true,8)==0 && outputWarmup(false,false,8)==8);
 titleGateReady=false; titleWarmupMs=100; titleWarmupFrames=6; rapidGameStart=true; resetTitleProgress();
 steps(5,20);assert(!titleGateReady);steps(1,20);assert(titleGateReady);
 titleGateReady=false; resetTitleProgress(); displayList=true;steps(3,20);assert(!titleGateReady && titleEligible==0);displayList=false;
 steps(2,20); rapidGameStart=false;steps(1,20);assert(!titleGateReady && titleWarmupMs==1500);
 std::cout<<"PASS: cold/resume policies, 17ms + 2 swaps, duplicates, invalid context/copies/display list, gap, unproven/unfinished filters, opt-out/fault fallback, Home resume fast, cold unchanged\\n";

}
'''
with tempfile.TemporaryDirectory() as tmp:
 cpp=Path(tmp)/'test.cpp'; exe=Path(tmp)/'test'
 cpp.write_text(header+policy+'\nstatic std::atomic<uint32_t> titleWarmupMs{otherPolicy.ms}, titleWarmupFrames{otherPolicy.frames};\n'+progress+'\n'+advance+'\n'+release+'\n'+acquire+'\n'+body)

 subprocess.run(["g++", "-std=c++20", str(cpp), "-o", str(exe)],check=True)
 subprocess.run([str(exe)],check=True)

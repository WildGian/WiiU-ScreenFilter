"""Extract actual new policies/helpers and exercise against a host mock.
No physical GX2 commands, no target ABI or hardware validation."""
from pathlib import Path
import subprocess, tempfile
root=Path(__file__).resolve().parents[1]
s=(root/'src/main.cpp').read_text()
def extract(start):
 i=s.index(start);j=s.index('{',i);depth=1;k=j+1
 while depth:
  if s[k]=='{':depth+=1
  elif s[k]=='}':depth-=1
  k+=1
 return s[i:k]
header='#include <cassert>\n#include <atomic>\n#include <cstdint>\nusing OSTime=uint64_t;\nstruct Surface{void* image=nullptr;}; struct GX2ColorBuffer{Surface surface;};\nstruct TVScratchCache{GX2ColorBuffer input; bool ready=false; unsigned directStreak=0;};\nstruct ShaderCache{bool ready=false;unsigned kind=0;};\nstatic TVScratchCache tvScratch;static ShaderCache tvShaders;\nstruct ColorChannel{std::atomic<bool> armed{true};std::atomic<uint32_t> done{0},ms{0};std::atomic<int> status{0};};\nstatic ColorChannel tvColor,drcColor;\nstatic std::atomic<bool> gpuFault{false},diagnosticsEnabled{false},leanScratchInput{true};\nstatic std::atomic<int32_t> firstGPUFault{0};\nstatic std::atomic<uint32_t> pairedFrames{0},pairedFallbacks{0},pairedSampleUs{0},tvPassed{0},stagingReleaseTV{0},specializedPasses{0};\nstatic bool fenceOK=true;static unsigned fences=0,frees=0;static bool GX2DrawDone(){++fences;return fenceOK;}\nstatic void destroyScratch(GX2ColorBuffer& b){assert(b.surface.image);++frees;}\nstatic uint64_t ticks=10000;static OSTime OSGetSystemTime(){return ticks;}static uint64_t OSTicksToMilliseconds(OSTime t){return t/1000;}static uint64_t OSTicksToMicroseconds(OSTime t){return t;}\nstatic void stopColor(ColorChannel& c,int reason){c.status=reason;c.armed=false;}\nstatic void failGPU(ColorChannel& c){gpuFault=true;stopColor(c,-5);tvColor.armed=drcColor.armed=false;}\n'
body='int main(){\n assert(nonoverlap(10,2,12,3)&&nonoverlap(12,3,10,2));assert(!nonoverlap(10,3,12,3)&&!nonoverlap(12,3,10,3)&&!nonoverlap(1,1,1,1)&&!nonoverlap(0,1,2,1)&&!nonoverlap(1,0,2,1));\n for(unsigned n=0;n<16;++n){bool drc=n&1;gpuFault=bool(n&2);firstGPUFault=(n&2)?-154:0;fenceOK=bool(n&4);diagnosticsEnabled=bool(n&8);\n tvScratch={{{reinterpret_cast<void*>(0x1000)}},false,63};tvShaders={false,6};tvColor.done=63;tvColor.ms=0;tvColor.armed=drcColor.armed=true;tvColor.status=0;\n pairedFrames=pairedFallbacks=pairedSampleUs=tvPassed=stagingReleaseTV=specializedPasses=0;fences=frees=0;\n bool good=!(n&2)&&(drc||fenceOK);assert(finishPairedTV(drc,5000,true)==good);assert(fences==(!(n&2)&&!drc?1u:0u));assert(tvScratch.ready==good&&tvShaders.ready==good);assert(tvColor.done==(good?64u:63u));assert(pairedFrames==(good&&drc&&diagnosticsEnabled?1u:0u));assert(pairedFallbacks==(good&&!drc&&diagnosticsEnabled?1u:0u));assert(pairedSampleUs==(good&&drc&&diagnosticsEnabled?5000u:0u));assert(gpuFault==!good);assert(firstGPUFault==((n&2)?-154:good?0:-90));assert(frees==(good?1u:0u));assert(stagingReleaseTV==0&&specializedPasses==0);}\n TVScratchCache c{{{reinterpret_cast<void*>(0x1000)}},true,0};frees=0;for(int n=0;n<63;++n)assert(!retireStaging(c,true));assert(c.directStreak==63&&frees==0);assert(retireStaging(c,true));assert(frees==1&&!c.input.surface.image);assert(!retireStaging(c,true));assert(!retireStaging(c,false)&&c.directStreak==0);\n}\n'
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'test.cpp';exe=Path(d)/'test';p.write_text(header+'\n'.join(extract(a) for a in ('static constexpr bool nonoverlap(','static bool retireStaging(','static void rememberGPUFault(','static bool finishPairedTV('))+body)
 subprocess.run(['g++','-std=c++20','-O2','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(p),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True)
f=extract('static bool filteredCopy(ColorChannel &ch,')
assert f.index('if (deferPair) { *batchPending = true; return true; }')<f.index('releaseShaders(true); releaseSurfaces(true);')
assert 'queuedDraw && mergeFinal && useCache && useShaderCache && hit && shaderHit && !measure && !profile' in f
swap=extract('DECL_FUNCTION(void, GX2SwapScanBuffers)')
assert swap.index('tryTVAtSwap(nullptr, &pairPending,')<swap.index('tryDRCAtSwap(&pairDRCDone)')<swap.index('finishPairedTV(')<swap.index('const bool freeTVBuf')<swap.rindex('real_GX2SwapScanBuffers();')
assert 'shaderCache.kind == fastKind' in f and 'shaderCache.kind = fastKind' in f
assert 'FixedFlag pairedOutputFence{true}' in s
for key in ('sourceCopyBypass','trySourceCopy','nativeGammaMath','nativeGammaKind'):
 assert key not in s
print('PASS: retained pair/range checks, 16 fault/completion/diagnostic combinations, staging retirement after successful fence only; failed source and unused gamma experiments removed; UBSan clean.')

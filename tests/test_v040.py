"""Compile actual changed local resource/texture path with host descriptors; not GX2 emulation."""
from pathlib import Path
import subprocess, tempfile
s=(Path(__file__).resolve().parents[1]/'src/main.cpp').read_text()
def extract(start):
 i=s.index(start);j=s.index('{',i);depth=1;k=j+1
 while depth:
  if s[k]=='{':depth+=1
  elif s[k]=='}':depth-=1
  k+=1
 return s[i:k]
f=extract('static bool filteredCopy(ColorChannel &ch,')
locals_decl=f[f.index('std::optional<GX2ColorBuffer>'):f.index('    auto &shaderCache')]
shader_ref=next(l for l in f.splitlines() if 'ShaderResources &shaders = ' in l)
surface_refs='\n'.join(l for l in f.splitlines() if 'GX2ColorBuffer &input = ' in l or 'GX2ColorBuffer &output = ' in l)
tex_path=f[f.index('    GX2Texture tex;'):f.index('    // Immutable point/clamp sampler')]
header=r'''
#include <cassert>
#include <atomic>
#include <optional>
#include <cstring>
#include <cstdint>
struct GX2Surface { unsigned pitch, address, swizzle, format; };
struct GX2ColorBuffer { GX2Surface surface; unsigned regs[3]; };
struct GX2Texture { GX2Surface surface; unsigned viewFirstMip, viewNumMips, viewFirstSlice, viewNumSlices, compMap, regs; };
#define GX2_COMP_MAP(a,b,c,d) 0x1234u
static unsigned initCount=0;
static void GX2InitTextureRegs(GX2Texture *t){++initCount;t->regs=t->surface.address^t->surface.pitch^t->surface.swizzle;}
'''
body=r'''
struct ShaderResources { TextureRegEntry textures[2]{}; unsigned nextTexture=0; };
struct ShaderCache { ShaderResources resources{}; }; struct SurfaceCache { GX2ColorBuffer input{},output{}; };
static void testLocals(bool useShaderCache, bool useCache){
 ShaderCache shaderCache;SurfaceCache surfaceCache;
'''+locals_decl+shader_ref+'\n'+surface_refs+r'''
 assert(localShaders.has_value()==!useShaderCache);assert(localInput.has_value()==!useCache);assert(localOutput.has_value()==!useCache);
 if(useShaderCache) assert(&shaders==&shaderCache.resources); else assert(&shaders==&*localShaders && shaders.nextTexture==0);
 if(useCache) assert(&input==&surfaceCache.input && &output==&surfaceCache.output);
 else {assert(&input==&*localInput && &output==&*localOutput);assert(input.surface.address==0 && output.regs[2]==0);}
 assert(&input!=&output);
}
static std::atomic<bool> cacheTextureRegs{true};static std::atomic<uint32_t> contextEpoch{1};
static bool testTexture(ShaderResources &shaders, const GX2Surface &textureSource, bool direct=true, bool measure=false, bool profile=false){
'''+tex_path+r'''
 assert(texture->surface.pitch==textureSource.pitch && texture->surface.address==textureSource.address && texture->surface.swizzle==textureSource.swizzle && texture->surface.format==textureSource.format);
 assert(texture->viewFirstMip==0 && texture->viewNumMips==1 && texture->viewFirstSlice==0 && texture->viewNumSlices==1 && texture->compMap==0x1234u);
 assert(texture->regs==(textureSource.address^textureSource.pitch^textureSource.swizzle));
 if(direct && !measure && !profile && cacheTextureRegs) assert(texture==&shaders.textures[0].texture || texture==&shaders.textures[1].texture); else assert(texture==&tex);
 return textureHit;
}
int main(){for(unsigned i=0;i<4;i++)testLocals(i&1,i&2);ShaderResources sh;
 GX2Surface a{100,200,300,400}, b{101,201,301,401};
 assert(!testTexture(sh,a));assert(initCount==1);assert(testTexture(sh,a));assert(initCount==1);
 assert(!testTexture(sh,b));assert(testTexture(sh,a));assert(testTexture(sh,b));assert(initCount==2);
 contextEpoch=2;assert(!testTexture(sh,a));assert(initCount==3);assert(testTexture(sh,a));
 assert(!testTexture(sh,a,false));assert(!testTexture(sh,a,true,true));assert(!testTexture(sh,a,true,false,true));
 cacheTextureRegs=false;assert(!testTexture(sh,a));assert(initCount==7);
 cacheTextureRegs=true;assert(!testTexture(sh,a,false));for(unsigned i=0;i<4;i++){GX2Surface c=a;switch(i){case 0:++c.pitch;break;case 1:++c.address;break;case 2:++c.swizzle;break;case 3:++c.format;break;} assert(!testTexture(sh,c));assert(testTexture(sh,c));}
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'test.cpp';exe=Path(d)/'test';p.write_text(header+extract('struct TextureRegEntry')+';\n'+extract('static bool textureEntryMatches(')+'\n'+extract('static void initSourceTexture(')+'\n'+body)
 subprocess.run(['g++','-std=c++20','-O2','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(p),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True)
assert 'Balanced colors' not in s and 'balancedPreset' not in s and 'colorPresetRequested' not in s
assert f.index('if (!restoreGameContext()) return true;')<f.index('releaseShaders(true); releaseSurfaces(true);')
menu=extract('static WUPSConfigAPICallbackStatus menuOpened(')
assert 'if (diagnosticRowsPresent)' in menu and 'diagnosticRowsPresent &&' in menu
print('PASS: actual lazy fallback construction (4 combinations), cached texture hit/miss, two-buffer rotation, epoch change, descriptor field changes, fallback/diagnostic paths, preset removal and display guards; host UBSan clean')

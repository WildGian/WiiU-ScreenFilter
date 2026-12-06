"""Compile actual menu/storage code with a host WUPS-shaped mock; no target ABI/GPU emulation."""
from pathlib import Path
import subprocess,tempfile,re
root=Path(__file__).resolve().parents[1]
s=(root/'src/main.cpp').read_text()
a=s.index('static constexpr const char *tvKeys[]'); b=s.index('static void request(GammaChannel',a)
menu=s[a:b]
header=r'''
#include "menu_state.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <map>
#include <variant>
#include <vector>
using screenfilter::Settings; using screenfilter::Colors; using screenfilter::presets;
static Settings settings;
struct ColorChannel {std::atomic<bool> enabled{false},armed{false};std::atomic<int32_t> saturation{100},contrast{100},brightness{100},black{100},status{0};std::atomic<uint32_t> done{0};};
static ColorChannel tvColor,drcColor;
static struct {std::atomic<int32_t> percent{100},status{0};} tv;
static std::atomic<int32_t> drcShaderGamma{100},storageLoadStatus{0},storageSaveStatus{0},firstGPUFault{0};
static std::atomic<bool> gpuFault{false},diagnosticsEnabled{false},menuFastEligible{false},menuActive{false},rearmRequested{false},fastResumeEnabled{true};
static std::atomic<uint32_t> pairedFrames{0},pairedFallbacks{0},pairedSampleUs{0},scanQuerySaves{0},samplePassTV{0},samplePassDRC{0},dropTVFrames{0},dropDRCFrames{0};
static void resetDropTrace(){dropTVFrames=0;dropDRCFrames=0;}
static bool neutral(const ColorChannel& c){return c.saturation==100&&c.contrast==100&&c.brightness==100&&c.black==100&&(&c!=&drcColor||drcShaderGamma==100);}
static bool canFilter(){return !menuActive;}
static unsigned invalidations=0;static void invalidateContext(){++invalidations;}
enum WUPSStorageError {WUPS_STORAGE_ERROR_SUCCESS=0, WUPS_STORAGE_ERROR_NOT_FOUND=-16, WUPS_STORAGE_ERROR_UNEXPECTED_DATA_TYPE=-3, WUPS_STORAGE_ERROR_IO_ERROR=-6};
namespace WUPSStorageAPI {
static std::map<std::string,std::variant<int32_t,bool>> data;
static bool failSave=false;
template<class T> WUPSStorageError Get(const char* key,T &value){auto it=data.find(key);if(it==data.end())return WUPS_STORAGE_ERROR_NOT_FOUND;auto *p=std::get_if<T>(&it->second);if(!p)return WUPS_STORAGE_ERROR_UNEXPECTED_DATA_TYPE;value=*p;return WUPS_STORAGE_ERROR_SUCCESS;}
template<class T> WUPSStorageError Store(const char* key,T value){data[key]=value;return WUPS_STORAGE_ERROR_SUCCESS;}
template<class T> WUPSStorageError GetOrStoreDefault(const char* key,T &value,T initial){auto r=Get(key,value);if(r==WUPS_STORAGE_ERROR_NOT_FOUND){value=initial;return Store(key,initial);}return r;}
static WUPSStorageError SaveStorage(){return failSave?WUPS_STORAGE_ERROR_IO_ERROR:WUPS_STORAGE_ERROR_SUCCESS;}
}
using WUPSConfigAPIStatus=int;using WUPSConfigAPICallbackStatus=int;
constexpr int WUPSCONFIG_API_RESULT_SUCCESS=0,WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS=0,WUPSCONFIG_API_CALLBACK_RESULT_ERROR=-1;
using WUPSConfigCategoryHandle=void*;
struct WUPSConfigItemHandle{void*handle=nullptr;};
enum : uint32_t{WUPS_CONFIG_BUTTON_LEFT=1u,WUPS_CONFIG_BUTTON_RIGHT=2u,WUPS_CONFIG_BUTTON_A=16u,WUPS_CONFIG_BUTTON_L=256u,WUPS_CONFIG_BUTTON_R=512u,WUPS_CONFIG_BUTTON_X=1024u};
struct WUPSConfigSimplePadData{uint32_t buttons_h=0,buttons_d=0,buttons_r=0;};
struct WUPSConfigAPIItemOptionsV2{
 const char *displayName=nullptr;void* context=nullptr;
 struct {int32_t(*getCurrentValueDisplay)(void*,char*,int32_t)=nullptr;int32_t(*getCurrentValueSelectedDisplay)(void*,char*,int32_t)=nullptr;void(*onSelected)(void*,bool)=nullptr;void(*restoreDefault)(void*)=nullptr;bool(*isMovementAllowed)(void*)=nullptr;void(*onCloseCallback)(void*)=nullptr;void(*onInput)(void*,WUPSConfigSimplePadData)=nullptr;void(*onDelete)(void*)=nullptr;} callbacks;
};
static std::vector<WUPSConfigAPIItemOptionsV2> registered;
static WUPSConfigAPIItemOptionsV2 pending;
static bool failAdd=false, failStub=false;static unsigned destroys=0;
static std::vector<std::string> layout;
static int WUPSConfigAPI_Item_Create(WUPSConfigAPIItemOptionsV2 o,WUPSConfigItemHandle *h){pending=o;h->handle=&pending;return 0;}
static int WUPSConfigAPI_Category_AddItem(WUPSConfigCategoryHandle,WUPSConfigItemHandle h){assert(h.handle==&pending);if(failAdd)return -1;registered.push_back(pending);layout.push_back(pending.displayName);return 0;}
static int WUPSConfigAPI_Item_Destroy(WUPSConfigItemHandle h){assert(h.handle==&pending);++destroys;return 0;}
static int WUPSConfigItemStub_AddToCategory(WUPSConfigCategoryHandle,const char* name){if(failStub)return -1;layout.push_back(name);return 0;}
'''
body=r'''
static void press(unsigned i,uint32_t b){rowInput(&menuRows[i],{b,b,0});}
static std::string display(unsigned i,bool sel=false){char b[80]{};assert(renderRow(&menuRows[i],b,sizeof(b),sel)==0);return b;}
int main(){
 using namespace WUPSStorageAPI;
 // All 8 combinations of master/TV/DRC, independently of diagnostics.
 for(unsigned n=0;n<16;n++){settings=Settings{};settings.enabled=n&1;settings.tv=n&2;settings.drc=n&4;settings.diagnostics=n&8;commitSettings();assert(tvColor.enabled==bool((n&3)==3));assert(drcColor.enabled==bool((n&5)==5));assert(diagnosticsEnabled==bool(n&8));}
 // First install is disabled, including after a reload; X restores false.
 data.clear();loadPreferences();assert(!settings.enabled&&!settings.tv&&!settings.drc&&!settings.diagnostics&&settings.activePreset==0&&storageLoadStatus==0);
 press(0,WUPS_CONFIG_BUTTON_A);assert(settings.enabled);press(0,WUPS_CONFIG_BUTTON_X);assert(!settings.enabled);savePreferences();loadPreferences();assert(!settings.enabled);
 // Old pre-master-switch configurations retain their original choices.
 data.clear();Store("tvColor",true);Store("drcColor",false);Store("tvGamma",int32_t{120});Store("drcSat",int32_t{130});Store("drcCon",int32_t{111});Store("drcShaderGamma",int32_t{80});Store("finalRenderer",false);Store("firstGameFrame",false);
 loadPreferences();assert(settings.enabled&&settings.tv&&!settings.drc&&!settings.diagnostics&&settings.activePreset==0);assert(tv.percent==120&&drcColor.saturation==130&&drcColor.contrast==111&&drcShaderGamma==80);assert(storageLoadStatus==0);
 const Colors original=settings.drcColors; const Colors tvOriginal=settings.tvColors;
 constexpr Colors expected[4]={{125,108,100,100,98},{145,115,100,100,95},{150,120,100,100,90},{150,130,100,105,85}};
 // All initial DRC/master states, every pair of presets, both ways to restore,
 // with an intervening save/load and manual edit. Only the original is backed up.
 for(bool master:{false,true}) for(bool drc:{false,true}) for(unsigned first=0;first<4;++first) for(unsigned next=0;next<4;++next) for(bool x:{false,true}) {
  settings=Settings{};settings.enabled=master;settings.tv=true;settings.drc=drc;settings.tvColors=tvOriginal;settings.drcColors=original;
  press(8+first,WUPS_CONFIG_BUTTON_A);assert(settings.activePreset==int(first+1)&&settings.drc&&settings.drcColors==expected[first]);
  assert(settings.previous==original&&settings.previousDRC==drc&&settings.enabled==master);
  for(unsigned j=0;j<4;++j) assert((display(8+j).find("\xE2\x97\x89")!=std::string::npos)==(j==first));
  assert(display(8+first,true).find("\xEE\x80\x80/\xEE\x80\x82")!=std::string::npos);
  assert(display(8+(first+1)%4,true).find("\xEE\x80\x80 Apply")!=std::string::npos);
  press(8+(first+1)%4,WUPS_CONFIG_BUTTON_X);assert(settings.activePreset==int(first+1));
  if(next!=first) press(8+next,WUPS_CONFIG_BUTTON_A);
  assert(settings.activePreset==int(next+1)&&settings.drcColors==expected[next]&&settings.previous==original);
  press(13,WUPS_CONFIG_BUTTON_LEFT);assert(settings.drcColors[1]==expected[next][1]-1);
  savePreferences();assert(storageSaveStatus==0);settings=Settings{};loadPreferences();
  assert(settings.activePreset==int(next+1)&&settings.drcColors[1]==expected[next][1]-1&&settings.previous==original&&settings.enabled==master);
  press(8+next,x?WUPS_CONFIG_BUTTON_X:WUPS_CONFIG_BUTTON_A);rowRestore(&menuRows[8+next]);
  assert(settings.activePreset==0&&settings.drc==drc&&settings.drcColors==original&&settings.tvColors==tvOriginal&&settings.enabled==master);
 }
 // Migrate an active 0.99 preset, preserving even edited values and original backup.
 settings=Settings{};settings.enabled=true;settings.drcColors=original;settings.togglePreset(1);settings.drcColors[1]=107;savePreferences();data.erase("enhancedPresetId");loadPreferences();assert(settings.activePreset==1&&settings.drcColors[1]==107);press(11,WUPS_CONFIG_BUTTON_A);assert(settings.activePreset==4&&settings.previous==original);press(11,WUPS_CONFIG_BUTTON_X);assert(settings.drcColors==original&&!settings.drc);
 // All ten controls: every legal starting value, clamp, single L/R press, no
 // auto-repeat on L/R; retain directional hold-repeat and reset behavior.
 for(unsigned i: {2u,3u,4u,5u,6u,12u,13u,14u,15u,16u}){
  auto &r=menuRows[i];for(int v=r.minimum;v<=r.maximum;++v){
   *r.value=v;press(i,WUPS_CONFIG_BUTTON_L);assert(*r.value==std::max(v-20,r.minimum));
   *r.value=v;press(i,WUPS_CONFIG_BUTTON_R);assert(*r.value==std::min(v+20,r.maximum));
   int after=*r.value;for(int k=0;k<30;++k)rowInput(&r,{WUPS_CONFIG_BUTTON_R,0,0});assert(*r.value==after);
   *r.value=v;press(i,WUPS_CONFIG_BUTTON_L|WUPS_CONFIG_BUTTON_R);assert(*r.value==v);
   press(i,WUPS_CONFIG_BUTTON_X|WUPS_CONFIG_BUTTON_R);assert(*r.value==100);
  }
  *r.value=r.minimum;press(i,WUPS_CONFIG_BUTTON_LEFT);assert(*r.value==r.minimum);*r.value=r.maximum;press(i,WUPS_CONFIG_BUTTON_RIGHT);assert(*r.value==r.maximum);press(i,WUPS_CONFIG_BUTTON_X);assert(*r.value==100&&display(i)=="100%");assert(display(i,true).find("\xEE\x80\x82 Reset")!=std::string::npos);rowSelected(&r,true);press(i,WUPS_CONFIG_BUTTON_RIGHT);for(int k=0;k<25;k++)rowInput(&r,{WUPS_CONFIG_BUTTON_RIGHT,0,0});assert(*r.value>101);
 }
 // Reset only colors and cancel preset, restoring the prior independent DRC toggle.
 settings.tv=true;settings.drc=false;settings.enabled=false;settings.diagnostics=true;settings.tvColors=tvOriginal;settings.drcColors=original;press(8,WUPS_CONFIG_BUTTON_A);press(11,WUPS_CONFIG_BUTTON_A);assert(display(17,true)=="\xEE\x80\x80 Reset");press(17,WUPS_CONFIG_BUTTON_A);assert(settings.activePreset==0&&!settings.drc&&settings.tv&&!settings.enabled&&settings.diagnostics);assert(settings.tvColors==screenfilter::neutral&&settings.drcColors==screenfilter::neutral);
 // Global enable preserves independent choices and renderer configuration.
 settings.drc=true;settings.tvColors=tvOriginal;settings.drcColors=original;commitSettings();assert(!tvColor.enabled&&!drcColor.enabled);press(0,WUPS_CONFIG_BUTTON_A);commitSettings();assert(tvColor.enabled&&drcColor.enabled&&tv.percent==120&&drcColor.saturation==130);
 // Diagnostics toggling clears optional samples, never clears fault latch.
 gpuFault=true;firstGPUFault=-90;pairedFrames=5;pairedSampleUs=5000;settings.diagnostics=false;commitSettings();assert(!diagnosticsEnabled&&pairedFrames==0&&pairedSampleUs==0&&gpuFault&&firstGPUFault==-90);
 registered.clear();layout.clear();assert(menuOpened(nullptr)==0&&registered.size()==19);
 const std::vector<std::string> expectedLayout={
 "Enable plugin"," ",std::string(21,' ')+"---------------- TV ----------------",
 "TV Color","Saturation (%)","Contrast (%)","Gamma (%)","Brightness (%)","Black level (%)",
 " ",std::string(20,' ')+"------------ GAMEPAD ------------","GamePad Color",
 "Enhanced GamePad - Preset 1","Enhanced GamePad - Preset 2","Enhanced GamePad - Preset 3","Enhanced GamePad - Preset 4",
 "Saturation (%)","Contrast (%)","Gamma (%)","Brightness (%)","Black level (%)",
 " ",std::string(20,' ')+"------------ SETTINGS ------------","Reset color settings","Diagnostics"};
 assert(layout==expectedLayout);press(18,WUPS_CONFIG_BUTTON_A);assert(display(18,true).find("reopen")!=std::string::npos);commitSettings();registered.clear();layout.clear();assert(menuOpened(nullptr)==0&&registered.size()==25);assert(layout.size()==expectedLayout.size()+7);assert(std::equal(expectedLayout.begin(),expectedLayout.end(),layout.begin()));assert(layout[expectedLayout.size()]=="---------- DIAGNOSTICS ----------");assert(display(21).find("-90")!=std::string::npos);press(18,WUPS_CONFIG_BUTTON_A);assert(display(21)=="Off");
 // Registration failure frees the untransferred item and requests a safe rearm.
 failAdd=true;assert(menuOpened(nullptr)==-1&&destroys==1&&rearmRequested&&!menuActive);failAdd=false;
 failStub=true;assert(menuOpened(nullptr)==-1&&rearmRequested&&!menuActive);failStub=false;
 // Missing preset backup: do not advertise a valid reversible preset, fail closed.
 settings.enabled=true;settings.drc=true;settings.togglePreset(1);savePreferences();data.erase("presetPreviousSat");loadPreferences();assert(settings.activePreset==0&&!settings.enabled&&storageLoadStatus!=0);
 // Invalid ID never indexes the preset array or advertises a selected preset.
 data.clear();Store("enhancedPresetId",int32_t{99});Store("enhancedGamePad",true);loadPreferences();assert(settings.activePreset==0);settings.togglePreset(-1);assert(settings.activePreset==0);
 // Invalid stored ranges normalized without overwriting valid color entries.
 data.clear();Store("tvSat",int32_t{151});Store("tvCon",int32_t{119});loadPreferences();assert(settings.tvColors[0]==100&&settings.tvColors[1]==119);
 failSave=true;savePreferences();assert(storageSaveStatus==-6);
 // Real callback signatures and all rows can be created through the mock API.
 assert(rowMovement(nullptr));rowNoop(nullptr);char tiny[2];assert(rowDisplay(&menuRows[2],tiny,sizeof(tiny))==0&&tiny[1]=='\0');assert(rowDisplay(nullptr,tiny,2)==-1);
}
'''
# Namespace neutral constant and renderer function share a spelling: explicit namespace in body.
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'menu.cpp';exe=Path(d)/'menu';p.write_text(header+menu+body)
 subprocess.run(['g++','-std=c++20','-O2','-Wall','-Wextra','-Werror','-fsanitize=undefined','-I',str(root/'src'),str(p),'-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
assert 'WUPS_USE_STORAGE("screenfilters")' in s
assert 'WUPS_PLUGIN_NAME("Screen Filter")' in s and 'WUPS_PLUGIN_AUTHOR("WildGian")' in s
assert 'WUPS_PLUGIN_VERSION("v1.0.0")' in s
assert 'Maximum performance' not in s and 'Performance defaults' not in s
for token in ('specializedKind','stageQueuePolicy','coldDirectPolicy','sameProgramLayout','levels_gain_only','levels_lift_only','finalRenderer.load'):
 assert token not in s, token
assert 'if (diagnosticsEnabled.load(std::memory_order_relaxed) && (previousDone & 63u)' in s
assert 'if (diagnosticsEnabled.load(std::memory_order_relaxed)) {' in s
assert 'tvColor.enabled.store(settings.effectiveTV())' in s and 'drcColor.enabled.store(settings.effectiveDRC())' in s
# Real gamma restore path uses effective TV toggle and the existing safety gate.
assert 'const int32_t p = ch.enabled.load() ? ch.percent.load() : 100;' in s
assert 'tv.enabled.store(tvColor.enabled.load());\n    request(tv);' in s
assert 'const int32_t target = tv.enabled.load() ? tv.percent.load() : 100;' in s
print('PASS: 16 master/TV/DRC/diagnostics combinations, 128 preset transition/restore cases with persisted backups, every legal value of all 10 ranges L/R +/-20/clamp/hold/X, native A/X UTF-8 bytes, first-install disabled and legacy migration, fault latch, diagnostics and allocation failure; menu layout (3 blank stubs, exact headings and names), stub failure recovery; host UBSan clean.')

"""Host checks for release defaults and explicit completion (not GX2 emulation)."""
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
assert f.count('*completed = true')==1 and f.index('*completed = false')<f.index('if (!canFilter()')
assert f.index('releaseShaders(true); releaseSurfaces(true);')<f.index('*completed = true')
assert f.index('ch.done.fetch_add(1, std::memory_order_relaxed)')<f.index('*completed = true')
for screen in ('TV','DRC'):
 t=extract(f'static uint32_t try{screen}AtSwap(')
 assert '*completed = false' in t and '*completed = true' in t and '&scan, &passed' in t
 assert t.index('if (passed)')<t.index('*completed = true') and 'ch.done.load()' not in t
u=extract('static void beforeContextUnbind() {')
assert 'tryTVAtSwap(&passed) && passed' in u and 'tryDRCAtSwap(&passed) && passed' in u
assert 'tvColor.done.load()' not in u and 'drcColor.done.load()' not in u
close=extract('static void menuClosed()')
assert close.index('commitSettings()')<close.index('savePreferences()')<close.index('request(tv)')
assert 'applyBalancedColorPreset' not in s and 'balancedPreset' not in s and 'colorPresetRequested' not in s
assert 'queueDrawCompletion{true}' in s and 'FixedFlag queueDrawCompletion{true}' in s
print('PASS: completion reporting and pre-unbind coverage source checks; fixed queued policy and save ordering')

#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p "$HOME/bin" "$HOME/wiiu-sdk"
export PATH="$HOME/bin:$PATH"
if ! command -v crane >/dev/null; then
  echo "[1/4] Installing crane"
  curl -fL --retry 2 https://github.com/google/go-containerregistry/releases/download/v0.22.1/go-containerregistry_Linux_x86_64.tar.gz -o /tmp/crane.tar.gz
  tar -xzf /tmp/crane.tar.gz -C "$HOME/bin" crane
fi
export DEVKITPRO="$HOME/wiiu-sdk/opt/devkitpro"
export DEVKITPPC="$DEVKITPRO/devkitPPC"
if [ ! -f "$HOME/wiiu-sdk/.devkitppc-ok" ]; then
  echo "[2/4] Extracting devkitPPC (no progress bar)"
  crane export --platform linux/amd64 ghcr.io/wiiu-env/devkitppc:20260225 - | tar -xf - -C "$HOME/wiiu-sdk" --wildcards --no-anchored 'opt/devkitpro/*'
  touch "$HOME/wiiu-sdk/.devkitppc-ok"
fi
if [ ! -f "$DEVKITPRO/wups/share/wups_rules" ]; then
  echo "[3/4] Extracting WUPS (no progress bar)"
  crane export --platform linux/amd64 ghcr.io/wiiu-env/wiiupluginsystem:20260418 - | tar -xf - -C "$HOME/wiiu-sdk" --wildcards --no-anchored 'artifacts/*'
  cp -a "$HOME/wiiu-sdk/artifacts/." "$DEVKITPRO/"
fi
export PATH="$DEVKITPPC/bin:$DEVKITPRO/tools/bin:$PATH"
powerpc-eabi-g++ --version
echo "[shader] Offline compilation with CafeGLSL v1.0.0-rc1"
CAFEDIR="$HOME/wiiu-sdk/cafeglsl-1.0.0-rc1"
mkdir -p "$CAFEDIR"
if ! find "$CAFEDIR" -type f -name glslcompiler -print -quit | grep -q .; then
  curl -fL --retry 2 'https://github.com/Exzap/CafeGLSL/releases/download/v1.0.0-rc1/cafeglsl-1.0.0-rc1-linux-x86_64.tar.xz' -o "$CAFEDIR/compiler.tar.xz"
  echo "fdbd561539080f1db74ec3f248edee4e1988d329a4d20f2273c72adf55015f97  $CAFEDIR/compiler.tar.xz" | sha256sum -c -
  tar -xJf "$CAFEDIR/compiler.tar.xz" -C "$CAFEDIR"
fi
COMPILER="$(find "$CAFEDIR" -type f -name glslcompiler -print -quit)"
[ -n "$COMPILER" ] || { echo "CafeGLSL executable not found"; exit 1; }
chmod +x "$COMPILER"
"$COMPILER" --uniform-mode block -vs shaders/filter.vert -ps shaders/filter.frag -o shaders/filter.gsh
"$COMPILER" --uniform-mode block -vs shaders/gamma.vert -ps shaders/gamma.frag -o shaders/gamma.gsh
"$COMPILER" --uniform-mode block -vs shaders/levels.vert -ps shaders/levels.frag -o shaders/levels.gsh
"$COMPILER" --uniform-mode block -vs shaders/levels.vert -ps shaders/levels_linear.frag -o shaders/levels_linear.gsh
for name in filter gamma levels levels_linear; do
  "$COMPILER" --uniform-mode block -vs "shaders/${name}_fused.vert" -ps "shaders/${name}_fused.frag" -o "shaders/${name}_fused.gsh"
done
for name in levels_fast levels_linear_fast levels_linear_bright levels_square_fast gamma_square_fast; do
  "$COMPILER" --uniform-mode block -vs "shaders/${name}.vert" -ps "shaders/${name}.frag" -o "shaders/${name}.gsh"
done
python3 - <<'PYSHADER' 
from pathlib import Path
for name in ('filter', 'gamma', 'levels', 'levels_linear', 'filter_fused', 'gamma_fused', 'levels_fused', 'levels_linear_fused', 'levels_fast', 'levels_linear_fast', 'levels_linear_bright', 'levels_square_fast', 'gamma_square_fast'):
    p = Path(f'shaders/{name}.gsh').read_bytes()
    assert p[:4] == b'Gfx2' and len(p) > 32, f'Invalid GFD output: {name}'
    lines = [','.join(f'0x{x:02x}' for x in p[i:i+16]) for i in range(0,len(p),16)]
    Path(f'src/{name}_gsh.h').write_text('#pragma once\n#include <cstdint>\nalignas(64) static const uint8_t '+name+'_gsh[] = {\n'+',\n'.join(lines)+'\n};\n')
PYSHADER
echo "[4/4] Building plugin"
make clean
make -j2
ls -lh screenfilters.wps

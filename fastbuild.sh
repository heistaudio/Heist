#!/bin/bash
# Incremental Linux build (same flags and link order as build_linux.sh). Objects cached in build/obj.
set -e
cd "$(dirname "$0")"
mkdir -p build/obj
SRCS="base wav rex engine filter fx fxdev sampler mod mixer seq song slice plugin drumsynth synthkit kitimport xmlimport gui themes decor_bricks decor_arcade decor_heat files library sound soundid genre app editor_x11 clap_entry vst3_entry"
FL="-std=c++17 -O2 -fPIC -fvisibility=hidden -fno-exceptions -fno-rtti -Wall -Wno-unused-function"
pids=()
for s in $SRCS; do
  o=build/obj/$s.o
  if [ ! -f $o ] || [ src/$s.cpp -nt $o ] || [ -n "$(find src third_party \( -name '*.h' -o -name '*.inc' \) -newer $o)" ]; then
    (cd src && clang++ $FL -I../third_party/clap/include -I../third_party/vst3 -c $s.cpp -o ../$o) &
    pids+=($!)
    if [ ${#pids[@]} -ge 2 ]; then wait ${pids[0]}; pids=("${pids[@]:1}"); fi
  fi
done
for p in "${pids[@]}"; do wait $p; done
OBJS=""; for s in $SRCS; do OBJS="$OBJS build/obj/$s.o"; done
clang++ $FL -shared $OBJS -o build/Heist.so -lX11 -lpthread -Wl,--no-undefined
mkdir -p build/lin && cp build/Heist.so build/lin/Heist.clap   # 10.27: the same plug-in, also as CLAP
mkdir -p build/lin/Heist.vst3/Contents/x86_64-linux && cp build/Heist.so build/lin/Heist.vst3/Contents/x86_64-linux/Heist.so   # 10.28: and as VST3 (a bundle)

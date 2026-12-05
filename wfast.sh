#!/bin/bash
# wfast.sh : incremental Windows build (objects cached in build/wobj; same flags and link order as build_win.sh)
set -e
cd "$(dirname "$0")"
mkdir -p build/wobj
SRCS="base wav rex engine filter fx fxdev sampler mod mixer seq song slice plugin drumsynth synthkit kitimport xmlimport gui themes decor_bricks decor_arcade decor_heat files library sound soundid genre app editor_win clap_entry vst3_entry"
pids=()
for s in $SRCS; do
  o=build/wobj/$s.o
  if [ ! -f $o ] || [ src/$s.cpp -nt $o ] || [ -n "$(find src third_party \( -name '*.h' -o -name '*.inc' \) -newer $o)" ]; then
    tools/wcxx.sh -Wall -Wno-unused-function -Ithird_party/clap/include -Ithird_party/vst3 -c src/$s.cpp -o $o &
    pids+=($!)
    if [ ${#pids[@]} -ge 2 ]; then wait ${pids[0]}; pids=("${pids[@]:1}"); fi
  fi
done
for p in "${pids[@]}"; do wait $p; done
OBJS=""; for s in $SRCS; do OBJS="$OBJS build/wobj/$s.o"; done
tools/wcxx.sh -shared -o build/Heist.dll $OBJS -luser32 -lgdi32 -lshell32 -lcomdlg32 -lole32 -lkernel32 -lucrtbase -lcompiler-rt -Wl,-e,DllMain -s
mkdir -p build/win && cp build/Heist.dll build/win/Heist.clap   # 10.27: the same plug-in, also as CLAP
mkdir -p build/win/Heist.vst3/Contents/x86_64-win && cp build/Heist.dll build/win/Heist.vst3/Contents/x86_64-win/Heist.vst3   # 10.28: and as VST3 (a bundle)

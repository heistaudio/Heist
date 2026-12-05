#!/bin/bash
# Heist - Linux VST2 (.so), CLAP (.clap) and VST3 (.vst3)
set -e
cd "$(dirname "$0")"
mkdir -p build
SRC="src/base.cpp src/wav.cpp src/rex.cpp src/engine.cpp src/filter.cpp src/fx.cpp src/fxdev.cpp src/sampler.cpp src/mod.cpp src/mixer.cpp src/seq.cpp src/song.cpp src/slice.cpp src/plugin.cpp src/drumsynth.cpp src/synthkit.cpp src/kitimport.cpp src/xmlimport.cpp src/gui.cpp src/themes.cpp src/decor_bricks.cpp src/decor_arcade.cpp src/decor_heat.cpp src/files.cpp src/library.cpp src/sound.cpp src/soundid.cpp src/genre.cpp src/app.cpp src/editor_x11.cpp src/clap_entry.cpp src/vst3_entry.cpp"
clang++ -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -fno-exceptions -fno-rtti -Wall -Wno-unused-function -Ithird_party/clap/include -Ithird_party/vst3 \
  $SRC -o build/Heist.so -lX11 -lpthread -Wl,--no-undefined
mkdir -p build/lin && cp build/Heist.so build/lin/Heist.clap   # 10.27: the same plug-in, also as CLAP
mkdir -p build/lin/Heist.vst3/Contents/x86_64-linux && cp build/Heist.so build/lin/Heist.vst3/Contents/x86_64-linux/Heist.so   # 10.28: and as VST3 (a bundle)
echo "built build/Heist.so, build/lin/Heist.clap and build/lin/Heist.vst3"

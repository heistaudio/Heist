#!/bin/bash
# Heist - Windows x64 VST2 (.dll), CLAP (.clap) and VST3 (.vst3), cross-compiled with clang + Wine's Windows headers/import libraries
set -e
cd "$(dirname "$0")"
mkdir -p build
SRC="src/base.cpp src/wav.cpp src/rex.cpp src/engine.cpp src/filter.cpp src/fx.cpp src/fxdev.cpp src/sampler.cpp src/mod.cpp src/mixer.cpp src/seq.cpp src/song.cpp src/slice.cpp src/plugin.cpp src/drumsynth.cpp src/synthkit.cpp src/kitimport.cpp src/xmlimport.cpp src/gui.cpp src/themes.cpp src/decor_bricks.cpp src/decor_arcade.cpp src/decor_heat.cpp src/files.cpp src/library.cpp src/sound.cpp src/soundid.cpp src/genre.cpp src/app.cpp src/editor_win.cpp src/clap_entry.cpp src/vst3_entry.cpp"
tools/wcxx.sh -Wall -Wno-unused-function -Ithird_party/clap/include -Ithird_party/vst3 -shared -o build/Heist.dll $SRC \
  -luser32 -lgdi32 -lshell32 -lcomdlg32 -lole32 -lkernel32 -lucrtbase -lcompiler-rt -Wl,-e,DllMain -s
mkdir -p build/win && cp build/Heist.dll build/win/Heist.clap   # 10.27: the same plug-in, also as CLAP
mkdir -p build/win/Heist.vst3/Contents/x86_64-win && cp build/Heist.dll build/win/Heist.vst3/Contents/x86_64-win/Heist.vst3   # 10.28: and as VST3 (a bundle)
echo "built build/Heist.dll, build/win/Heist.clap and build/win/Heist.vst3"

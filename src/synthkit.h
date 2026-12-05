// 9.34: synth drum kit presets (".mtpreset" text: 8 drum patches, 12 patterns of 8 channels with Triggers / Accents /
// Fills, tempo, swing and step rate) - read into a SynthKit, which App::openSynthKit turns into pads and patterns
#pragma once
#include "drumsynth.h"

struct SynthKitPattern {
  int length = 16;
  bool chained = false;
  char trig[8][33], acc[8][33], fill[8][33];   // '#' = on, one character per step
  SynthKitPattern() { memset(trig, 0, sizeof trig); memset(acc, 0, sizeof acc); memset(fill, 0, sizeof fill); }
};

struct SynthKit {
  char name[96] = {0};
  float tempo = 120, swing = 0, fillRate = 4;
  char stepRate[16] = "1/16";
  bool mute[8] = {};
  DrumVoiceParams v[8];
  SynthKitPattern pat[12];
  int nPat = 0;      // patterns read (a..l)
  int nVoice = 0;    // drum patches read
};

bool IsSynthKitFile(const char* name);           // by its extension
bool ParseSynthKit(const char* text, SynthKit& k);   // false: not that format

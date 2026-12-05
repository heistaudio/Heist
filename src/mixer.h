// Heist - Global Mixer: engine channels, Aux 1-4 and Master (the classic GLOBAL MIXER page), and the plug-in outputs
#pragma once
#include "engine.h"

struct GlobalChan {
  float level = 0;       // dB (fader 2 x^3), kDbOff = -inf
  float pan = 0;         // engines
  float pitch = 0;       // engines, master: semitones -12..12
  int mute = 0, solo = 0;
  int out = OUT_MASTER;  // engines, auxes
  float send[kAuxes] = {0, 0, 0, 0};   // engines
  int pre = 0;           // auxes: "Channel sends are pre-fader"
  FxChain fx;
  ChanRun run;
};

struct Mixer {
  static const int kEngines = 8;
  GlobalChan ech[kEngines], aux[kAuxes], master;   // engine channels, auxes, master
  float* scratch = nullptr;    // 4 x kMixChunk
  float* tmp = nullptr;        // 2 x kMixChunk
  void init();
  void shutdown();
  // after the engines have filled b: engine channels, auxes, master; writes out[0..nOut) at offset off
  void process(MixBus& b, int n, float** out, int nOut, int off, double tempo);
  void freeFx(FxGraveyard& gy, int epoch);
};

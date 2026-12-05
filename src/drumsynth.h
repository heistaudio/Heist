// 9.34: a small two-part drum synth (an oscillator with a pitch modulation + filtered noise, each with its own envelope,
// then distortion, a peak EQ and a level) that renders one hit to a sample. Used to bring synth drum kits saved as text
// presets (8 drum patches + patterns) into Heist: each patch becomes a WAV on a pad.
#pragma once
#include "base.h"

enum { DW_SINE, DW_TRIANGLE, DW_SAW };          // oscillator wave
enum { DM_DECAY, DM_SINE, DM_NOISE };           // pitch modulation: a decaying sweep, an LFO, random
enum { NF_LP, NF_BP, NF_HP };                   // noise filter
enum { NE_EXP, NE_LINEAR, NE_MOD };             // noise envelope: exponential, linear, "modulated" (a few quick bursts, clap-like)

struct DrumVoiceParams {
  char name[64] = {0};
  int wave = DW_SINE;
  float oscFreq = 100, oscAtk = 0, oscDcy = 200;   // Hz, ms, ms
  int modMode = DM_DECAY;
  float modRate = 100, modAmt = 0;                 // Decay: ms; Sine / Noise: Hz. Amount in semitones
  int nFilter = NF_LP;
  float nFreq = 1000, nQ = 0.7f;
  bool nStereo = false;
  int nEnv = NE_EXP;
  float nAtk = 0, nDcy = 100;                      // ms
  float mix = 50;                                  // % oscillator (the rest is noise)
  float dist = 0;                                  // 0..100
  float eqFreq = 1000, eqGain = 0;                 // Hz, dB (a peak band)
  float level = 0;                                 // dB
  float pan = 0;                                   // -100..+100
};

// renders one full-velocity hit. L (and R when the noise is stereo) are malloc'ed, frames returned; the caller frees them.
// *gainDb: what the sample was scaled by to keep it under full scale (add it back as the pad's level)
int RenderDrumVoice(const DrumVoiceParams& v, int sr, float** L, float** R, float* gainDb);

// REX loops (ReCycle's .rx2 and the older .rex / .rcy): the whole loop as audio, its slice points, loop region and tempo.
// 10.73. The reading is adapted from VelociLoops (https://github.com/kunitoki/VelociLoops), a clean-room REX2 reader
// released into the public domain (the Unlicense) - here without the standard library, as the rest of Heist.
#pragma once
#include "base.h"

struct RexLoop {
  int channels = 0, rate = 44100, frames = 0;   // the whole waveform
  float* ch[2] = {nullptr, nullptr};             // planar, malloc'd, gain applied; ch[1] == ch[0] for mono (caller owns ch[0] / ch[1])
  int loopA = 0, loopB = 0;                      // the loop region (frames, end exclusive)
  double beats = 4;                              // its length in quarter notes
  double bpm = 120;                              // the loop's own tempo (its audio's)
  int sigNum = 4, sigDen = 4;
  Vec<int> slices;                               // each slice's first frame, ascending (the first is the loop's start)
  Vec<u8> muted;                                 // per slice: muted in ReCycle
  Vec<u16> points;                               // per slice: how strong a hit it starts (ReCycle's analysis, 0 .. 32767)
};

bool IsRexFile(const char* name);   // by its extension: rx2, rex, rcy
// data: the file's bytes. false (with a reason in err) for a file it can't read; out holds nothing then
bool RexRead(const u8* data, int size, RexLoop* out, Str* err);
// length and rate from the file without decoding it (for the browser's columns): false if not a REX file it can read
bool RexLength(const u8* data, int size, double* seconds, double* rate);

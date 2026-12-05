// Heist - the layer filter (9.25): four algorithms, each with its own list of responses.
//   Japan: an OTA ladder - four one-pole stages in a zero-delay feedback loop (the 2-pole responses are taken from the
//          second stage, so resonance lowers the passband), plus notch / peak stages and stage combinations
//   SVF:   a state-variable filter, 2 and 4 poles (low, high, band, notch, peak)
//   MS20:  the SVF core with a driven, nonlinear resonance (low, band, high, notch)
//   Comb:  a feed-forward / feedback comb (positive / negative) tuned by the cutoff
// 9.55: fitted to the design's measured responses - its SVF is a double-sampled state-variable core (Q 0.72 with no
// resonance, a fixed resonance law that self-oscillates at 100 %, the cutoff held below a quarter of the rate as the
// resonance rises), its Japan a ladder, its comb notches at multiples of twice the cutoff; Drive is an input gain
// (-18 dB at 0 %, about -1.4 dB at the default 30 %, +17.7 dB at 100 %) applied only while the filter is on
#pragma once
#include "base.h"

enum { FALG_JAPAN, FALG_SVF, FALG_MS20, FALG_COMB, FALG_COUNT };
extern const char* const kFilterAlgNames[FALG_COUNT];
int FilterTypeCount(int alg);
// 9.79: a new algorithm keeps the kind of response where it has it (LPF stays LPF, 4 pole stays 4 pole), else its first type
int FilterKeepType(int fromAlg, int fromType, int toAlg);
const char* FilterTypeName(int alg, int type);
// the graph's (and old projects') types: 1 low-pass, 2 high-pass, 3 band-pass, as this algorithm's 2-pole ones
int FilterLegacyType(int alg, int legacy);
// 9.55: a type index saved before 9.55 (the old menu order) -> today's
int FilterTypeFrom954(int alg, int type);
// 9.55: Drive (0..1) -> the filter's input gain
float FilterDriveGain(float drive01);

struct VFilter {
  static const int kCombMax = 4096;   // the comb's longest delay (a 20 Hz cutoff at up to 96 kHz)
  enum { ST_LP1, ST_HP1, ST_LP2, ST_HP2, ST_BP2, ST_N2, ST_P2 };
  struct Stage {
    int kind = ST_LP2;
    float mul = 1;                   // its cutoff, times the filter's
    float f = 0, q = 1.4f, G = 0;    // the state-variable core's tuning / damping; G: a one-pole's
    float low[2] = {0, 0}, band[2] = {0, 0}, s1[2] = {0, 0};
  };
  int alg = FALG_SVF, type = 0, ns = 1;
  Stage st[3];
  // Japan ladder (the LP / BP / HP types)
  bool ladder = false;
  int lmode = 0;                     // 0 LP2, 1 LP4, 2 BP2, 3 BP4, 4 HP2, 5 HP4
  float lG = 0, lk = 0;              // one-pole gain g/(1+g), feedback
  float ls[2][4] = {{0}};
  float outGain = 1;                 // the algorithm's own level (Japan's passband loss with resonance, ...)
  // comb
  float* buf = nullptr;              // 2 x kCombMax, owned by the voice
  int pos = 0;
  float delay = 100, fb = 0, sign = 1, cgain = 1, cff = 0.93f;
  float cLp = 1, cz[2] = {0, 0};      // the comb's damping (a one-pole after it; lower with more resonance)
  void setType(int alg, int type);   // the stages (call before set; reset clears their state)
  void set(float fcHz, float reso01, float sr);
  void reset();
  void run(float& l, float& r);
};

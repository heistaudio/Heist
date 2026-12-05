// 9.34: the drum synth (see drumsynth.h). Rendered at twice the rate and halved, so the bright waves alias less.
#include "drumsynth.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {
const double kPi2 = 6.283185307179586;

struct Rng {
  u32 s;
  float next() { s = s * 1664525u + 1013904223u; return (float)((s >> 8) & 0xFFFF) / 32768.f - 1.f; }
};

// a zero-delay state-variable filter (stable at any Q)
struct Svf {
  double g = 0, k = 1, a1 = 0, a2 = 0, a3 = 0, ic1 = 0, ic2 = 0;
  void set(double f, double q, double sr) {
    f = fmin(fmax(f, 10.0), sr * 0.45);
    g = tan(3.141592653589793 * f / sr);
    k = 1.0 / fmin(fmax(q, 0.1), 500.0);
    a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;
  }
  double run(double x, int mode) {
    double v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2;
    if (mode == NF_LP) return v2;
    if (mode == NF_BP) return k * v1;   // unity at the peak
    return x - k * v1 - v2;             // high-pass
  }
};

// a peak EQ band (the usual biquad)
struct Peak {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  void set(double f, double gainDb, double sr) {
    f = fmin(fmax(f, 20.0), sr * 0.45);
    double A = pow(10.0, gainDb / 40), w = kPi2 * f / sr, al = sin(w) / (2 * 0.9), c = cos(w);
    double a0 = 1 + al / A;
    b0 = (1 + al * A) / a0; b1 = -2 * c / a0; b2 = (1 - al * A) / a0; a1 = -2 * c / a0; a2 = (1 - al / A) / a0;
  }
  double run(double x) {
    double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x; y2 = y1; y1 = y;
    return y;
  }
};

// an envelope: a linear rise over atk, then an exponential fall to -60 dB at dcy (or a straight line to 0)
double Env(double t, double atk, double dcy, bool linear) {
  if (t < atk) return atk > 0 ? t / atk : 1;
  double u = t - atk;
  if (linear) return u >= dcy ? 0 : 1 - u / fmax(dcy, 1e-4);
  return exp(-6.9 * u / fmax(dcy, 1e-4));
}
}   // namespace

int RenderDrumVoice(const DrumVoiceParams& v, int sr, float** outL, float** outR, float* gainDb) {
  const int os = 2;
  const double fs = (double)sr * os;
  double oA = v.oscAtk / 1000.0, oD = fmax(v.oscDcy, 1.0) / 1000.0, nA = v.nAtk / 1000.0, nD = fmax(v.nDcy, 1.0) / 1000.0;
  double mixO = fmin(fmax(v.mix, 0.f), 100.f) / 100.0, mixN = 1 - mixO;
  // how long it sounds: until both parts are down about 70 dB (at most 6 s)
  double lenO = mixO > 0.001 ? oA + oD * 1.05 : 0, lenN = mixN > 0.001 ? nA + nD * (v.nEnv == NE_LINEAR ? 1.0 : 1.05) + (v.nEnv == NE_MOD ? 0.03 : 0) : 0;
  double len = fmin(fmax(fmax(lenO, lenN), 0.05), 6.0) + 0.01;
  int n = (int)(len * fs);
  int frames = n / os;
  bool stereo = v.nStereo && mixN > 0.001;
  float* L = (float*)calloc((size_t)frames, sizeof(float));
  float* R = stereo ? (float*)calloc((size_t)frames, sizeof(float)) : nullptr;
  if (!L || (stereo && !R)) { free(L); free(R); *outL = *outR = nullptr; return 0; }

  Svf fl, fr;
  fl.set(v.nFreq, v.nQ, fs);
  fr.set(v.nFreq, v.nQ, fs);
  // the noise's level after its filter: measured once on plain noise, so a narrow band-pass isn't much quieter than the rest
  Rng rg{0x1234567u};
  double acc = 0;
  {
    Svf t = fl;
    for (int i = 0; i < 16384; i++) { double y = t.run(rg.next(), v.nFilter); if (i >= 4096) acc += y * y; }
  }
  double nNorm = 0.35 / fmax(sqrt(acc / 12288.0), 1e-4);
  Rng rl{0x2468ACEu}, rr{0x13579BDu}, rm{0x0F0F0F0u};
  Peak eqL, eqR;
  eqL.set(v.eqFreq, v.eqGain, fs);
  eqR.set(v.eqFreq, v.eqGain, fs);
  double drive = 1 + fmin(fmax(v.dist, 0.f), 100.f) * 0.15, dnorm = 1 / tanh(drive);
  double ph = 0, modLp = 0, modK = 1 - exp(-kPi2 * fmax(v.modRate, 0.1) / fs);
  double sumL = 0, sumR = 0;
  for (int i = 0; i < n; i++) {
    double t = i / fs;
    // the oscillator: its pitch, then its wave
    double m = 0;
    if (v.modMode == DM_DECAY) m = exp(-6.9 * t / fmax(v.modRate / 1000.0, 1e-4));
    else if (v.modMode == DM_SINE) m = sin(kPi2 * v.modRate * t);
    else { modLp += (rm.next() * 1.7 - modLp) * modK; m = fmin(fmax(modLp * 3, -1.0), 1.0); }
    double f = fmin(fmax(v.oscFreq * pow(2.0, v.modAmt / 12.0 * m), 1.0), fs * 0.45);
    ph += f / fs;
    ph -= floor(ph);
    double w = v.wave == DW_SINE ? sin(kPi2 * ph) : v.wave == DW_TRIANGLE ? 1 - 4 * fabs(ph - 0.5) : 2 * ph - 1;
    double osc = w * 0.5 * Env(t, oA, oD, false);
    // the noise and its envelope
    double ne;
    if (v.nEnv == NE_MOD) {   // three quick bursts 10 ms apart, then the decay
      double bursts = 0;
      for (int b = 0; b < 3; b++) { double tb = t - b * 0.01; if (tb >= 0) bursts = fmax(bursts, exp(-tb / 0.003)); }
      double main = t >= 0.03 ? Env(t - 0.03, nA, nD, false) : 0;
      ne = fmax(bursts, main);
    } else ne = Env(t, nA, nD, v.nEnv == NE_LINEAR);
    double nl = fl.run(rl.next(), v.nFilter) * nNorm * ne;
    double nr = stereo ? fr.run(rr.next(), v.nFilter) * nNorm * ne : nl;
    double yl = osc * mixO + nl * mixN, yr = osc * mixO + nr * mixN;
    if (v.dist > 0.01) { yl = tanh(yl * drive) * dnorm * 0.5; yr = tanh(yr * drive) * dnorm * 0.5; }
    yl = eqL.run(yl);
    if (stereo) yr = eqR.run(yr);
    sumL += yl; sumR += yr;
    if (i % os == os - 1) {   // halve the rate: the mean of the two
      int k = i / os;
      if (k < frames) { L[k] = (float)(sumL / os); if (R) R[k] = (float)(sumR / os); }
      sumL = sumR = 0;
    }
  }
  // its level, kept under full scale (what it took comes back as the pad's level)
  double lev = pow(10.0, v.level / 20.0), peak = 0;
  for (int i = 0; i < frames; i++) { L[i] = (float)(L[i] * lev); peak = fmax(peak, fabs(L[i])); }
  if (R) for (int i = 0; i < frames; i++) { R[i] = (float)(R[i] * lev); peak = fmax(peak, fabs(R[i])); }
  double g = peak > 0.89 ? 0.89 / peak : 1;
  if (g < 1) {
    for (int i = 0; i < frames; i++) L[i] = (float)(L[i] * g);
    if (R) for (int i = 0; i < frames; i++) R[i] = (float)(R[i] * g);
  }
  int fade = Min(frames, sr / 200);   // a 5 ms fade at the end
  for (int i = 0; i < fade; i++) {
    float k = (float)i / fade;
    L[frames - 1 - i] *= k;
    if (R) R[frames - 1 - i] *= k;
  }
  *gainDb = (float)(-20.0 * log10(g));
  *outL = L;
  *outR = R;
  return frames;
}

// Heist - the effect devices added in 9.29
// Own DSP throughout; the design describes what each control does, the circuits here are Heist's.
#include "fxdsp.h"

static inline float PolyBlep(double t, double dt) {   // band-limited step correction
  if (t < dt) { t /= dt; return (float)(t + t - t * t - 1.0); }
  if (t > 1.0 - dt) { t = (t - 1.0) / dt; return (float)(t * t + t + t + 1.0); }
  return 0.f;
}
// oscillator shapes: 0 sine, 1 triangle, 2 saw, 3 square (band-limited)
static inline float OscShape(int m, double ph, double dt) {
  switch (m) {
    case 0: return (float)sin(kTwoPi * ph);
    case 1: return (float)(ph < 0.5 ? 4 * ph - 1 : 3 - 4 * ph);
    case 2: return (float)(2 * ph - 1) - PolyBlep(ph, dt);
    default: {
      float s = ph < 0.5 ? 1.f : -1.f;
      double t2 = ph + 0.5;
      if (t2 >= 1) t2 -= 1;
      return s + PolyBlep(ph, dt) - PolyBlep(t2, dt);
    }
  }
}

// ================================================================ the design's distortion models (9.78)
// Measured, model by model, at five Drive settings (0, 25, 50, 75, 100 %): fxshape.inc holds each
// model's curve, its output stage and its Saturate curve. Between the measured Drive settings a curve is blended from
// its neighbours, each scaled to the small-signal gain in between (so the knee moves smoothly).
#include "fxshape.inc"
static inline float ShTabEval(const float* T, float x) {   // a model curve, on x = s^3 (s in -1 .. 1: fine near 0)
  if (x != x) x = 0.f;
  float s = cbrtf(Clamp(x, -1.f, 1.f));
  float f = (s + 1.f) * 0.5f * (float)(kShTabN - 1);
  int i = Clamp((int)f, 0, kShTabN - 2);
  float t = f - (float)i;
  return T[i] + t * (T[i + 1] - T[i]);
}
static inline float ShOddTab(const float* T, int n, float top, float u) {   // an odd curve tabled on 0 .. top
  float a = fabsf(u) * (float)(n - 1) / top;
  if (!(a < (float)(n - 1))) return u != u ? 0.f : copysignf(T[n - 1], u);   // (past the top, inf, NaN)
  int i = (int)a;
  float v = i >= n - 1 ? T[n - 1] : T[i] + (a - (float)i) * (T[i + 1] - T[i]);
  return copysignf(v, u);
}
static inline float ShOutStage(float u) { return ShOddTab(kShOut, kShOutN, kShOutTop, u); }   // the fixed output stage
static inline float ShSaturate(float u) {                                                        // Saturate (Analog Overdrive)
  float a = fabsf(u);
  if (a <= kShSatTop) return ShOddTab(kShSat, kShSatN, kShSatTop, u);
  float g = 0.9802f * a, v = g / powf(1.f + powf(g / 1.1366f, 2.7199f), 1.f / 2.7199f);   // past the measured top: its soft curve
  return copysignf(v * kShSatJoin, u);
}
// one model at a Drive (0 .. 1): the static curves, Thru, Tube's filters and the RM models' carriers
struct RefShaper {
  double ph = 0;             // RM carrier phase (both channels)
  float srHeld[2] = {0, 0};  // SR Redux: the held sample and the count since it was taken
  double srPh = 1;
  bool srTake = true;
  float hold = 0, hold2 = 0; // RM noise: the held values
  Rng rng;
  Pink pink;
  struct Fo1 { float b0 = 1, b1 = 0, a1 = 0, z[2] = {0, 0};   // a first-order section (bilinear, prewarped)
    void set(double sr, double b1s, double b0s, double a1s, double a0s) {   // H(s) = (b1s s + b0s) / (a1s s + a0s), s in rad/s
      double K = 2 * sr, B0 = b1s * K + b0s, B1 = -b1s * K + b0s, A0 = a1s * K + a0s, A1 = -a1s * K + a0s;
      b0 = (float)(B0 / A0); b1 = (float)(B1 / A0); a1 = (float)(A1 / A0);
    }
    float run(float x, int c) { float y = b0 * x + z[c]; z[c] = Flush(b1 * x - a1 * y); return y; }
    void clear() { z[0] = z[1] = 0; }
  } hp10, tubeHp, tubeSh1, tubeSh2;
  static double Pw(double sr, double f) { return 2 * sr * tan(3.141592653589793 * Min(f, sr * 0.4999) / sr); }
  void setSr(double sr) {
    hp10.set(sr, 1, 0, 1, Pw(sr, 10.0));                               // every model but Thru: a 10 Hz high pass after it
    tubeHp.set(sr, 1, 0, 1, Pw(sr, 126.9));                             // Tube: its coupling high pass and two shelves
    tubeSh1.set(sr, 1 / Pw(sr, 22000.0), 1, 1 / Pw(sr, 2920.9), 1);
    tubeSh2.set(sr, 1 / Pw(sr, 9818.7), 1, 1 / Pw(sr, 18307.1), 1);
  }
  void clear() { ph = 0; hold = hold2 = 0; srHeld[0] = srHeld[1] = 0; srPh = 1; pm = -1; hp10.clear(); tubeHp.clear(); tubeSh1.clear(); tubeSh2.clear(); pink = Pink(); rng = Rng(); srTake = true; }   // (10.74: the noise from its start too)
  static float TableLin(const float* X, const float* Y, int n, float x) {   // piecewise linear (X ascending)
    if (x <= X[0]) return Y[0];
    for (int i = 1; i < n; i++)
      if (x <= X[i]) return Y[i - 1] + (Y[i] - Y[i - 1]) * (x - X[i - 1]) / Max(X[i] - X[i - 1], 1e-6f);
    return Y[n - 1];
  }
  static float TriG(float d) {   // Tri: the fold's gain, log-linear between the measured Drive settings
    d = Clamp(d, 0.f, 1.f);
    for (int i = 1; i < kShTriN; i++)
      if (d <= kShTriD[i]) { float t = (d - kShTriD[i - 1]) / (kShTriD[i] - kShTriD[i - 1]); return kShTriG[i - 1] * powf(kShTriG[i] / kShTriG[i - 1], t); }
    return kShTriG[kShTriN - 1];
  }
  static float Fold(float u) {   // a triangle: slope 1 at 0, +-1 at u = +-1, period 4
    float t = (u + 1.f) * 0.25f;
    t -= floorf(t);
    return 1.f - 4.f * fabsf(t - 0.5f);
  }
  // per block: the two measured Drive settings around d and how the input is scaled for each
  int pm = -1; float pd = -1;
  int ti = 0; float tt = 0, sa = 1, sb = 1; bool tScaled = true;
  float triG = 1; double srInc = 1, rmInc = 0;
  void prepare(int m, float d, double sr) {
    if (m == pm && d == pd) return;
    pm = m; pd = d;
    d = Clamp(d, 0.f, 1.f);
    float dd = d * 4.f;
    ti = Min((int)dd, 3); tt = dd - (float)ti;
    float ga = fabsf(kShGain[m][ti]), gb = fabsf(kShGain[m][ti + 1]);
    tScaled = !(ga < 1e-3f || gb < 1e-3f || ga < 0.05f * gb || gb < 0.05f * ga);
    if (tScaled) { float g = ga * powf(gb / ga, tt); sa = g / ga; sb = g / gb; }
    triG = TriG(d);
    // (held for N samples at 44.1 kHz - the same time at other rates)
    srInc = 44100.0 / ((double)Max(1, (int)lroundf(TableLin(kShSrD, kShSrHold, kShSrN, d))) * sr);
    rmInc = 55.0 * pow(2.0, 6.0 * d) / sr;   // the RM models' carrier: A1 to A7 over the Drive's travel
  }
  float Static(int m, float x) const {
    const float* Ta = kShTab[m][ti];
    const float* Tb = kShTab[m][ti + 1];
    if (tt <= 0.f) return ShTabEval(Ta, x);
    if (!tScaled) return ShTabEval(Ta, x) + tt * (ShTabEval(Tb, x) - ShTabEval(Ta, x));
    float xa = x * sa, xb = x * sb;
    float va = ShTabEval(Ta, xa), vb = ShTabEval(Tb, xb);   // (each curve held at its end past the measured range)
    return va + tt * (vb - va);
  }
  // once per sample, before the channels: the RM carrier, the noise holds, SR Redux's sample clock (prepare first)
  void step(int m) {
    if (m == SH_SRREDUX) {   // a new sample every N (1 .. 101 as Drive rises)
      srPh += srInc;
      srTake = srPh >= 1.0 - 1e-9;
      if (srTake) srPh -= floor(srPh + 1e-9);
      return;
    }
    double p0 = ph;
    ph += rmInc;
    if (m == SH_RMWHITE || m == SH_RMPINK) {   // noise held for half a carrier period
      bool tick = floor(p0 * 2.0) != floor(ph * 2.0);
      float wv = rng.white();
      float pv = pink.run(wv) * kShPinkGain;
      if (tick) { hold = wv; hold2 = pv; }
    }
    ph -= floor(ph);
  }
  float carrier(int m) const {
    double t = ph;
    switch (m) {
      case SH_RMSIN: return (float)sin(6.283185307179586 * t);
      case SH_RMTRI: return (float)(t < 0.5 ? 4 * t - 1 : 3 - 4 * t);
      case SH_RMSAW: return (float)(2 * t - 1 + 8.5 * rmInc);   // (the design's saw lets some dry signal through)
      case SH_RMSQR: return t < 0.5 ? 1.f : -1.f;
      case SH_RMWHITE: return hold;
      default: return hold2;
    }
  }
  // x -> the model's output (before the output gain); c = channel. prepare per block, step per sample first.
  float run(int m, float x, int c) {
    if (m == SH_THRU) return x;
    float w;
    if (m >= SH_RMSIN && m <= SH_RMPINK) w = 0.5f * x * carrier(m);
    else if (m == SH_TRI) w = 0.583f * Fold(triG * x);
    else if (m == SH_SRREDUX) { if (srTake) srHeld[c] = x; w = srHeld[c]; }
    else w = Static(m, x);
    w = hp10.run(w, c);
    if (m == SH_TUBE) w = tubeSh2.run(tubeSh1.run(tubeHp.run(w, c), c), c);
    return w;
  }
};

// Restore (Shaped Distortion): a dynamics stage on the model's output, before Gain and the output stage (centre: none).
// Measured with tone bursts and level steps: a fast and a slow level follower (in dB, on the dry input
// and on the model's output); the gain is k times their difference, capped. Below the centre (k > 0) an attack lifts the
// signal and a fall in level is pushed further down; above it the opposite.
struct ShRestore {
  struct Side { float pk, fa, fr, sa, sr; };          // peak hold ms, fast / slow attack and release (dB per ms)
  struct Set { float k, hi, lo, mix; };               // gain per dB of difference, caps (dB), key mix (1 = dry input)
  static constexpr Side kLo = {0.005f, 9288.f, 0.1221f, 2.1027f, 0.0113f};
  static constexpr Side kHi = {0.0266f, 5280.f, 0.0480f, 3.9679f, 0.0083f};
  static constexpr Set k0 = {1.137f, 13.80f, 45.0f, 0.453f}, k25 = {0.608f, 6.912f, 20.0f, 0.f};
  static constexpr Set k75 = {-0.602f, 8.349f, 40.0f, 1.f}, k100 = {-1.904f, 10.306f, 51.92f, 0.12f};
  struct Det { double pk = 0, f = -100, s = -100; };
  Det d[2][2][2];   // [side lo / hi][key dry / model][channel]
  double sr = 44100;
  void setSr(double s) { sr = s; }
  void clear() { for (auto& a : d) for (auto& b : a) for (auto& c : b) c = Det(); }
  static void Track(Det& t, float v, const Side& S, double sr) {
    double ms = 0.001 * sr, rf = exp(-1.0 / Max(S.pk * ms, 1.0));
    double a = fabs(v); if (!(a < 1e3)) a = a == a ? 1e3 : 0.0;   // (a stray inf / NaN must not stick)
    t.pk = a > t.pk ? a : t.pk * rf;
    double L = 20 * log10(t.pk + 1e-7);
    double e = L - t.f; t.f += e > S.fa / ms ? S.fa / ms : (e < -S.fr / ms ? -S.fr / ms : e);
    e = L - t.s; t.s += e > S.sa / ms ? S.sa / ms : (e < -S.sr / ms ? -S.sr / ms : e);
  }
  // r = Restore 0 .. 1; x = dry input, w = the model's output (this channel); returns the gain
  float gain(float r, float x, float w, int c) {
    int side = r < 0.5f ? 0 : 1;
    for (int k = 0; k < 2; k++) { Track(d[k][0][c], x, k ? kHi : kLo, sr); Track(d[k][1][c], w, k ? kHi : kLo, sr); }   // (both run: no stale levels when Restore crosses the centre)
    Det& dx = d[side][0][c];
    Det& dw = d[side][1][c];
    if (fabsf(r - 0.5f) < 1e-4f) return 1.f;
    Set q;
    auto mixs = [](const Set& a, const Set& b, float t) { return Set{a.k + t * (b.k - a.k), a.hi + t * (b.hi - a.hi), a.lo + t * (b.lo - a.lo), a.mix + t * (b.mix - a.mix)}; };
    if (r <= 0.25f) q = mixs(k0, k25, r / 0.25f);
    else if (r < 0.5f) q = mixs(k25, Set{0, 0, 0, k25.mix}, (r - 0.25f) / 0.25f);
    else if (r <= 0.75f) q = mixs(Set{0, 0, 0, k75.mix}, k75, (r - 0.5f) / 0.25f);
    else q = mixs(k75, k100, (r - 0.75f) / 0.25f);
    double dd = q.mix * (dx.f - dx.s) + (1 - q.mix) * (dw.f - dw.s);
    double g = q.k * dd;
    g = g > q.hi ? q.hi : (g < -q.lo ? -q.lo : g);
    return (float)pow(10.0, g / 20.0);
  }
};

// ================================================================ Shaped Distortion, as designed (9.78)
// model -> (10 Hz high pass) -> Restore -> Gain -> the output stage -> Post Freq (2-pole low pass, 20 Hz - 20 kHz)
// -> Saturate. Gain sits before the output stage, so the output never passes +2.9 dB until Saturate's softer curve.
struct FxShapeDist : FxDsp {
  RefShaper sh;
  Svf post;
  float fP = -1;
  ShRestore rest;
  FxShapeDist(double s) { sr = s; sh.setSr(s); rest.setSr(s); }
  void process(float* L, float* R, int n, const float* p, double) override {
    int model = Clamp((int)lroundf(p[0]), 0, SH_COUNT - 1);
    float drive = Clamp(p[1], 0.f, 1.f), gain = p[3] <= -199.f ? 0.f : DbG(p[3]), rs = Clamp(p[4], 0.f, 1.f);
    bool sat = p[5] > 0.5f;
    if (p[2] != fP) { fP = p[2]; post.set(sr, 20.0 * pow(1000.0, Clamp(fP, 0.f, 1.f)), 1.4142135623730951); }
    float lp, bp, hp;
    sh.prepare(model, drive, sr);
    for (int i = 0; i < n; i++) {
      sh.step(model);
      float x0 = fabsf(L[i]) <= 1e6f ? L[i] : 0.f, x1 = fabsf(R[i]) <= 1e6f ? R[i] : 0.f;   // (a stray inf / NaN must not stick in a filter)
      float w0 = sh.run(model, x0, 0), w1 = sh.run(model, x1, 1);
      w0 *= rest.gain(rs, x0, w0, 0);
      w1 *= rest.gain(rs, x1, w1, 1);
      float y0 = ShOutStage(gain * w0);
      float y1 = ShOutStage(gain * w1);
      post.run(y0, 0, &lp, &bp, &hp); y0 = lp;
      post.run(y1, 1, &lp, &bp, &hp); y1 = lp;
      if (sat) { y0 = ShSaturate(y0); y1 = ShSaturate(y1); }
      L[i] = y0;
      R[i] = y1;
    }
  }
  void reset() override { sh.clear(); post.clear(); rest.clear(); }
};

// 10.93: the Driver as designed (measured, within about -35 dB of the reference's waveform): In Gain, then the model at its
// Drive - the same measured curves as Shaped Distortion with sqrt 3 more headroom (c T(v / c)), so a model's small-signal
// gain is the same but it saturates 4.8 dB higher - then Out Gain, Saturate (Analog Overdrive: a measured soft curve to
// +0.2 dB) and Limit (Analog Limiting: a limiter to -1.65 dBFS on both sides together; its level is 0.26 x the sample's
// own peak + 0.74 x a peak follower with a 77 ms release).
static const int kDrvSatN = 126; static const float kDrvSatTop = 2.5f;
static const float kDrvSat[kDrvSatN] = {0, 0.019979, 0.039947, 0.059891, 0.079802, 0.099668, 0.11948, 0.13923, 0.1589, 0.17848, 0.19797, 0.21735, 0.23662, 0.25577, 0.27479, 0.29367, 0.31239, 0.33096, 0.34936, 0.3676, 0.38566, 0.40352, 0.4212, 0.43868, 0.45596, 0.473, 0.48985, 0.50646, 0.52286, 0.539, 0.55492, 0.5706, 0.586, 0.60118, 0.61618, 0.63083, 0.64522, 0.65936, 0.67322, 0.68681, 0.70012, 0.71311, 0.72595, 0.73842, 0.75474, 0.7668, 0.77871, 0.79061, 0.80165, 0.81236, 0.82276, 0.83294, 0.84283, 0.85232, 0.86167, 0.87054, 0.87921, 0.88752, 0.89541, 0.90347, 0.9107, 0.91821, 0.92498, 0.93165, 0.93803, 0.94393, 0.94992, 0.95529, 0.96092, 0.96554, 0.9706, 0.97494, 0.97906, 0.98328, 0.9869, 0.9906, 0.99358, 0.99683, 0.99973, 1.0023, 1.0046, 1.0068, 1.0091, 1.0105, 1.0126, 1.0138, 1.0155, 1.0163, 1.0177, 1.0182, 1.0193, 1.0198, 1.0203, 1.0209, 1.0212, 1.0216, 1.0216, 1.0217, 1.022, 1.022, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223, 1.0223};
struct FxDriver : FxDsp {
  RefShaper sh;
  float env = 0;
  FxDriver(double s) { sr = s; sh.setSr(s); }
  void process(float* L, float* R, int n, const float* p, double) override {
    const float kC = 1.7320508f, kT = 0.8271f;
    int model = Clamp((int)lroundf(p[0]), 0, SH_COUNT - 1);
    float drive = Clamp(p[1], 0.f, 1.f), in = DbG(p[2]) * (1.f / kC), out = p[3] <= -199.f ? 0.f : DbG(p[3]) * kC;
    bool sat = p[4] > 0.5f, limit = p[5] > 0.5f;
    float rel = TimeCoef(sr, 76.6);
    sh.prepare(model, drive, sr);
    for (int i = 0; i < n; i++) {
      sh.step(model);
      float x0 = fabsf(L[i]) <= 1e6f ? L[i] : 0.f, x1 = fabsf(R[i]) <= 1e6f ? R[i] : 0.f;   // (a stray inf / NaN must not stick)
      float w0 = sh.run(model, x0 * in, 0) * out, w1 = sh.run(model, x1 * in, 1) * out;
      if (sat) { w0 = ShOddTab(kDrvSat, kDrvSatN, kDrvSatTop, w0); w1 = ShOddTab(kDrvSat, kDrvSatN, kDrvSatTop, w1); }
      if (limit) {
        float a = Max(fabsf(w0), fabsf(w1));
        env = a > env ? a : Flush(env + rel * (a - env));
        float lv = 0.258f * a + 0.742f * env;
        if (lv > kT) { float g = kT / lv; w0 *= g; w1 *= g; }
      }
      L[i] = w0;
      R[i] = w1;
    }
  }
  void reset() override { sh.clear(); env = 0; }
};

// 10.93: Maul as designed (measured): two bands summed at half level. Low: a 2-pole low pass (RBJ; 20 Hz .. 20 kHz on
// Freq Low, 1 / Q = sqrt 2 (1 - 5/6 Rez Low)); High: a 2-pole high pass (20 Hz .. 20 kHz on Freq High, Q 0.707 - Rez High
// changes nothing, as designed). Each band then goes through the model at its Drive (as the Driver: c T(v / c), c =
// sqrt 3) and its Gain.
struct FxMaul : FxDsp {
  RefShaper shL, shH;
  BiquadT<double> lo, hi;   // (double: at 192 kHz a 20 Hz resonance in float lost 3 dB)
  float k[3] = {-1, -1, -1};
  FxMaul(double s) { sr = s; shL.setSr(s); shH.setSr(s); }
  void process(float* L, float* R, int n, const float* p, double) override {
    const float kC = 1.7320508f;
    int model = Clamp((int)lroundf(p[0]), 0, SH_COUNT - 1);
    if (p[1] != k[0] || p[2] != k[1]) {
      k[0] = p[1]; k[1] = p[2];
      lo.set(0, sr, 0.9965 * 20.0 * pow(1000.0, Clamp(p[1], 0.f, 1.f)), 1.0 / (1.4142135623730951 * (1.0 - Clamp(p[2], 0.f, 1.f) * 5.0 / 6.0)));
    }
    if (p[5] != k[2]) { k[2] = p[5]; hi.set(1, sr, 20.0 * pow(1000.0, Clamp(p[5], 0.f, 1.f)), 0.7071067811865476); }
    float gl = p[4] <= -199.f ? 0.f : 0.5f * kC * DbG(p[4]), gh = p[8] <= -199.f ? 0.f : 0.5f * kC * DbG(p[8]);
    shL.prepare(model, Clamp(p[3], 0.f, 1.f), sr);
    shH.prepare(model, Clamp(p[7], 0.f, 1.f), sr);
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++) {
      shL.step(model); shH.step(model);
      for (int c = 0; c < 2; c++) {
        float x = io[c][i];
        if (!(fabsf(x) <= 1e6f)) x = 0.f;   // (a stray inf / NaN must not stick in a filter)
        float a = shL.run(model, lo.run(x, c) * (1.f / kC), c), b = shH.run(model, hi.run(x, c) * (1.f / kC), c);   // (filters first)
        io[c][i] = gl * a + gh * b;
      }
    }
  }
  void reset() override { shL.clear(); shH.clear(); lo.clear(); hi.clear(); k[0] = k[1] = k[2] = -1; }
};

// Ring Mod (9.78, measured): Drive is a gain into a soft clip (half scale at its top), times the
// oscillator (Pitch 0 = 440 Hz, up to half the sample rate). Noise modes hold a new value every half period.
// 10.94 (measured, to within 0.1 % of the design): the saw carries a DC of 7.885 x the phase step; the triangle is the
// square integrated with a leak of 0.2 x the phase step, the parabola the saw integrated with a leak of one phase step
// (so its DC grows with the pitch, as designed). Both integrators start from zero. Pink noise: the white values filtered
// pink in their own sequence (-3 dB/octave below the hold rate), not per sample.
struct FxRingModDsp : FxDsp {
  double ph = 0, vt = 0, vp = 0;
  float hold = 0, hold2 = 0;
  Rng rng;
  Pink pink;
  FxRingModDsp(double s) { sr = s; }
  static float Sat(float u) { return ShOddTab(kRmSat, kRmSatN, kRmSatTop, u); }
  void process(float* L, float* R, int n, const float* p, double) override {
    int mode = Clamp((int)lroundf(p[0]), 0, 6);   // (Sine, Triangle, Sawtooth, Square, Parabola, White noise, Pink noise)
    double dt = Clamp((double)p[1], 0.1, sr * 0.5) / sr;
    float g = p[2] <= -199.f ? 0.f : DbG(p[2]);
    for (int i = 0; i < n; i++) {
      double t = ph, p0 = ph, saw = 2 * t - 1 + 7.885 * dt;
      vt = vt * (1 - 0.2 * dt) + 4 * dt * (t < 0.5 ? 1 : -1);   // (both run in every mode: a change of mode carries on)
      vp = vp * (1 - dt) + 8 * dt * saw;
      float o;
      switch (mode) {
        case 0: o = (float)cos(6.283185307179586 * t); break;   // (cos: still sounds at exactly half the sample rate)
        case 1: o = (float)vt; break;
        case 2: o = (float)saw; break;
        case 3: o = t < 0.5 ? 1.f : -1.f; break;
        case 4: o = (float)vp; break;
        case 5: o = hold; break;
        default: o = hold2; break;
      }
      ph += dt;
      if (mode >= 5 && floor(p0 * 2.0) != floor(ph * 2.0)) {   // (a new value every half period)
        float wv = rng.white();
        hold = wv;
        hold2 = pink.run(wv) * 0.6586f;   // 10.94: as designed, the pink filter runs on the held values themselves
      }
      ph -= floor(ph);
      L[i] = 0.5f * Sat(g * L[i]) * o;
      R[i] = 0.5f * Sat(g * R[i]) * o;
    }
  }
  void reset() override { ph = vt = vp = 0; hold = hold2 = 0; pink = Pink(); rng = Rng(); }
  void retrig() override { ph = vt = vp = 0; }
};

// 10.96 (as designed, measured): Dirty DAC = a 2-pole low pass (Butterworth) at (1.5 - Anti Alias) x Frequency, plus a
// second path - the input through a fixed steep band (its response at each Frequency, measured) and the same low pass -
// multiplied by a clock wave at the Frequency (a rounded triangle, so only odd sidebands). The clock runs freely.
static const float kDacF[9] = {1000, 1900, 2350, 3250, 4600, 5500, 7750, 8875, 10000};
static const float kDacG[9][160] = {   // (the modulated path's response at each F, Anti Alias 0)
  {-0.012944f, -0.042436f, -0.060132f, -0.053505f, -0.033400f, -0.007528f, 0.018604f, 0.041458f, 0.059046f, 0.070131f, 0.074429f, 0.073171f, 0.067690f, 0.057571f, 0.044623f, 0.029919f, 0.014882f, 0.000130f, -0.013852f, -0.026035f, -0.036639f, -0.044774f, -0.050920f, -0.054814f, -0.056337f, -0.055840f, -0.053671f, -0.049996f, -0.045066f, -0.039266f, -0.032852f, -0.025941f, -0.018813f, -0.011891f, -0.005311f, 0.000959f, 0.006684f, 0.011694f, 0.016054f, 0.019776f, 0.022981f, 0.024978f, 0.026739f, 0.027526f, 0.027884f, 0.027713f, 0.026957f, 0.025759f, 0.024242f, 0.022435f, 0.020383f, 0.018189f, 0.015902f, 0.013510f, 0.011060f, 0.008702f, 0.006489f, 0.004290f, 0.002235f, 0.000319f, -0.001416f, -0.002989f, -0.004428f, -0.005606f, -0.006688f, -0.007510f, -0.008214f, -0.008767f, -0.009135f, -0.009344f, -0.009431f, -0.009395f, -0.009243f, -0.009000f, -0.008683f, -0.008269f, -0.007761f, -0.007232f, -0.006735f, -0.006128f, -0.005545f, -0.004888f, -0.004272f, -0.003683f, -0.003128f, -0.002537f, -0.002000f, -0.001464f, -0.000975f, -0.000517f, -0.000091f, 0.000300f, 0.000652f, 0.000968f, 0.001246f, 0.001487f, 0.001695f, 0.001866f, 0.001994f, 0.002095f, 0.002187f, 0.002224f, 0.002258f, 0.002235f, 0.002209f, 0.002174f, 0.002138f, 0.002059f, 0.001983f, 0.001873f, 0.001774f, 0.001673f, 0.001558f, 0.001437f, 0.001315f, 0.001193f, 0.001071f, 0.000952f, 0.000836f, 0.000722f, 0.000610f, 0.000504f, 0.000407f, 0.000312f, 0.000226f, 0.000143f, 0.000068f, 0.000000f, -0.000062f, -0.000118f, -0.000168f, -0.000210f, -0.000248f, -0.000281f, -0.000308f, -0.000328f, -0.000345f, -0.000357f, -0.000365f, -0.000368f, -0.000370f, -0.000367f, -0.000361f, -0.000352f, -0.000344f, -0.000329f, -0.000319f, -0.000301f, -0.000285f, -0.000269f, -0.000254f, -0.000236f, -0.000219f, -0.000200f, -0.000183f, -0.000166f, -0.000149f, -0.000132f, -0.000117f, -0.000101f},
  {0.033690f, 0.088610f, 0.072322f, -0.012006f, -0.090496f, -0.132585f, -0.133874f, -0.103106f, -0.054234f, -0.000866f, 0.046495f, 0.081370f, 0.101168f, 0.105728f, 0.097669f, 0.080383f, 0.057374f, 0.032321f, 0.008014f, -0.013392f, -0.030543f, -0.042764f, -0.050079f, -0.052663f, -0.051512f, -0.047247f, -0.040678f, -0.032910f, -0.024390f, -0.015892f, -0.007874f, -0.000714f, 0.005349f, 0.010196f, 0.013807f, 0.016218f, 0.017513f, 0.017859f, 0.017373f, 0.016242f, 0.014637f, 0.012703f, 0.010574f, 0.008373f, 0.006199f, 0.004144f, 0.002258f, 0.000600f, -0.000819f, -0.001981f, -0.002895f, -0.003558f, -0.003997f, -0.004231f, -0.004286f, -0.004192f, -0.003975f, -0.003671f, -0.003293f, -0.002878f, -0.002443f, -0.002000f, -0.001573f, -0.001168f, -0.000797f, -0.000465f, -0.000174f, 0.000072f, 0.000273f, 0.000432f, 0.000552f, 0.000633f, 0.000683f, 0.000704f, 0.000701f, 0.000678f, 0.000640f, 0.000590f, 0.000532f, 0.000469f, 0.000405f, 0.000340f, 0.000278f, 0.000219f, 0.000165f, 0.000117f, 0.000074f, 0.000037f, 0.000006f, -0.000020f, -0.000040f, -0.000055f, -0.000066f, -0.000073f, -0.000076f, -0.000077f, -0.000075f, -0.000072f, -0.000067f, -0.000061f, -0.000055f, -0.000048f, -0.000041f, -0.000035f, -0.000028f, -0.000022f, -0.000017f, -0.000012f, -0.000008f, -0.000005f, -0.000001f, 0.000001f, 0.000003f, 0.000004f, 0.000005f, 0.000006f, 0.000006f, 0.000006f, 0.000006f, 0.000006f, 0.000006f, 0.000005f, 0.000005f, 0.000004f, 0.000004f, 0.000003f, 0.000003f, 0.000002f, 0.000002f, 0.000001f, 0.000001f, 0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000001f, -0.000000f, -0.000001f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, 0.000000f},
  {0.043852f, 0.101501f, 0.047463f, -0.078957f, -0.156713f, -0.159356f, -0.105253f, -0.026308f, 0.049107f, 0.102932f, 0.128072f, 0.126032f, 0.103453f, 0.068823f, 0.030623f, -0.004926f, -0.033564f, -0.053073f, -0.063278f, -0.065043f, -0.060123f, -0.050546f, -0.038299f, -0.025168f, -0.012481f, -0.001312f, 0.007811f, 0.014644f, 0.019139f, 0.021480f, 0.021961f, 0.020947f, 0.018805f, 0.015977f, 0.012730f, 0.009393f, 0.006155f, 0.003194f, 0.000628f, -0.001476f, -0.003094f, -0.004234f, -0.004943f, -0.005252f, -0.005256f, -0.004990f, -0.004546f, -0.003969f, -0.003319f, -0.002643f, -0.001981f, -0.001362f, -0.000808f, -0.000332f, 0.000061f, 0.000370f, 0.000598f, 0.000752f, 0.000841f, 0.000874f, 0.000861f, 0.000815f, 0.000744f, 0.000658f, 0.000561f, 0.000461f, 0.000364f, 0.000272f, 0.000190f, 0.000118f, 0.000057f, 0.000007f, -0.000031f, -0.000060f, -0.000079f, -0.000091f, -0.000096f, -0.000096f, -0.000091f, -0.000084f, -0.000075f, -0.000065f, -0.000055f, -0.000044f, -0.000035f, -0.000026f, -0.000018f, -0.000011f, -0.000005f, -0.000001f, 0.000003f, 0.000005f, 0.000007f, 0.000008f, 0.000008f, 0.000008f, 0.000008f, 0.000007f, 0.000006f, 0.000005f, 0.000005f, 0.000004f, 0.000003f, 0.000002f, 0.000002f, 0.000001f, 0.000001f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000001f, -0.000001f, -0.000001f, -0.000001f, -0.000001f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f},
  {0.060244f, 0.101574f, -0.040984f, -0.200886f, -0.185385f, -0.055847f, 0.082323f, 0.162700f, 0.170068f, 0.122804f, 0.052682f, -0.014789f, -0.062804f, -0.085939f, -0.087006f, -0.072345f, -0.049300f, -0.024644f, -0.002521f, 0.014306f, 0.024890f, 0.029589f, 0.029574f, 0.026116f, 0.020661f, 0.014363f, 0.008139f, 0.002675f, -0.001639f, -0.004680f, -0.006480f, -0.007205f, -0.007096f, -0.006370f, -0.005279f, -0.003998f, -0.002732f, -0.001573f, -0.000595f, 0.000164f, 0.000701f, 0.001033f, 0.001192f, 0.001206f, 0.001128f, 0.000978f, 0.000794f, 0.000600f, 0.000416f, 0.000254f, 0.000120f, 0.000016f, -0.000058f, -0.000106f, -0.000130f, -0.000137f, -0.000131f, -0.000117f, -0.000098f, -0.000078f, -0.000057f, -0.000039f, -0.000023f, -0.000010f, -0.000001f, 0.000005f, 0.000010f, 0.000011f, 0.000012f, 0.000011f, 0.000010f, 0.000008f, 0.000007f, 0.000005f, 0.000003f, 0.000002f, 0.000001f, 0.000000f, -0.000000f, -0.000001f, -0.000001f, -0.000001f, -0.000001f, -0.000001f, -0.000001f, -0.000001f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f},
  {0.073530f, 0.058330f, -0.183007f, -0.231045f, 0.021738f, 0.217717f, 0.216497f, 0.090361f, -0.042933f, -0.115119f, -0.119299f, -0.081778f, -0.032304f, 0.009034f, 0.033601f, 0.041563f, 0.037433f, 0.026716f, 0.014202f, 0.003184f, -0.004666f, -0.008984f, -0.010209f, -0.009231f, -0.007046f, -0.004475f, -0.002079f, -0.000208f, 0.001013f, 0.001629f, 0.001764f, 0.001584f, 0.001231f, 0.000827f, 0.000456f, 0.000163f, -0.000039f, -0.000155f, -0.000201f, -0.000200f, -0.000170f, -0.000127f, -0.000082f, -0.000044f, -0.000015f, 0.000004f, 0.000015f, 0.000019f, 0.000018f, 0.000015f, 0.000012f, 0.000007f, 0.000004f, 0.000001f, -0.000000f, -0.000001f, -0.000001f, -0.000002f, -0.000001f, -0.000001f, -0.000001f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f},
  {-0.084821f, -0.017035f, 0.266881f, 0.155453f, -0.223920f, -0.292146f, -0.095357f, 0.101384f, 0.166376f, 0.122940f, 0.043108f, -0.021132f, -0.051788f, -0.053483f, -0.038484f, -0.018437f, -0.001297f, 0.009438f, 0.013591f, 0.012774f, 0.009264f, 0.005061f, 0.001444f, -0.000993f, -0.002189f, -0.002412f, -0.002033f, -0.001392f, -0.000744f, -0.000232f, 0.000099f, 0.000260f, 0.000294f, 0.000254f, 0.000180f, 0.000104f, 0.000042f, 0.000001f, -0.000021f, -0.000028f, -0.000026f, -0.000020f, -0.000013f, -0.000006f, -0.000002f, 0.000001f, 0.000002f, 0.000002f, 0.000002f, 0.000001f, 0.000001f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f},
  {0.060356f, -0.074359f, -0.184442f, 0.178926f, 0.247946f, -0.104524f, -0.186333f, -0.051121f, 0.046925f, 0.060538f, 0.035076f, 0.005416f, -0.012379f, -0.015683f, -0.010245f, -0.003217f, 0.001446f, 0.003048f, 0.002584f, 0.001368f, 0.000305f, -0.000280f, -0.000427f, -0.000329f, -0.000165f, -0.000035f, 0.000032f, 0.000047f, 0.000036f, 0.000018f, 0.000004f, -0.000003f, -0.000005f, -0.000004f, -0.000002f, -0.000001f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, -0.000000f, 0.000000f, -0.000000f, -0.000000f, -0.000000f},
  {0.047575f, -0.092528f, -0.102198f, 0.242654f, 0.085723f, -0.216067f, -0.073536f, 0.060728f, 0.056306f, 0.022039f, -0.005997f, -0.017216f, -0.012057f, -0.002858f, 0.002434f, 0.003417f, 0.002138f, 0.000564f, -0.000335f, -0.000520f, -0.000342f, -0.000113f, 0.000025f, 0.000064f, 0.000048f, 0.000020f, 0.000001f, -0.000007f, -0.000006f, -0.000003f, -0.000001f, 0.000000f, 0.000001f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, -0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f},
  {0.034035f, -0.090492f, -0.021598f, 0.216564f, -0.071141f, -0.170618f, 0.059533f, 0.055913f, 0.012280f, -0.006682f, -0.017434f, -0.006933f, 0.002041f, 0.003430f, 0.002311f, 0.000360f, -0.000585f, -0.000508f, -0.000211f, 0.000016f, 0.000085f, 0.000054f, 0.000015f, -0.000006f, -0.000010f, -0.000005f, -0.000001f, 0.000001f, 0.000001f, 0.000000f, 0.000000f, -0.000000f, -0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f, 0.000000f},
};
static const float kDacS[9][128] = {   // (the clock wave at each F, its fundamental peaking at phase 0)
  {2.29959f, 2.29085f, 2.26608f, 2.22639f, 2.17349f, 2.10953f, 2.03693f, 1.95819f, 1.87573f, 1.79167f, 1.70773f, 1.62517f, 1.54472f, 1.46661f, 1.39065f, 1.31633f, 1.24293f, 1.16965f, 1.09577f, 1.02071f, 0.94412f, 0.86591f, 0.78625f, 0.70552f, 0.62423f, 0.54296f, 0.46225f, 0.38254f, 0.30410f, 0.22697f, 0.15100f, 0.07585f, 0.00107f, -0.07388f, -0.14947f, -0.22609f, -0.30396f, -0.38308f, -0.46327f, -0.54412f, -0.62511f, -0.70565f, -0.78519f, -0.86328f, -0.93969f, -1.01445f, -1.08785f, -1.16046f, -1.23305f, -1.30649f, -1.38165f, -1.45925f, -1.53975f, -1.62317f, -1.70906f, -1.79644f, -1.88378f, -1.96907f, -2.04997f, -2.12389f, -2.18823f, -2.24057f, -2.27882f, -2.30143f, -2.30752f, -2.29688f, -2.27010f, -2.22840f, -2.17361f, -2.10798f, -2.03403f, -1.95431f, -1.87123f, -1.78693f, -1.70308f, -1.62088f, -1.54098f, -1.46351f, -1.38821f, -1.31446f, -1.24148f, -1.16842f, -1.09454f, -1.01926f, -0.94226f, -0.86348f, -0.78317f, -0.70178f, -0.61989f, -0.53817f, -0.45720f, -0.37748f, -0.29927f, -0.22263f, -0.14737f, -0.07309f, 0.00074f, 0.07472f, 0.14943f, 0.22533f, 0.30270f, 0.38162f, 0.46190f, 0.54314f, 0.62480f, 0.70621f, 0.78674f, 0.86586f, 0.94323f, 1.01876f, 1.09266f, 1.16540f, 1.23771f, 1.31044f, 1.38447f, 1.46057f, 1.53925f, 1.62066f, 1.70446f, 1.78979f, 1.87526f, 1.95899f, 2.03872f, 2.11195f, 2.17613f, 2.22882f, 2.26793f, 2.29185f},
  {2.18848f, 2.18462f, 2.17131f, 2.14868f, 2.11696f, 2.07655f, 2.02795f, 1.97181f, 1.90887f, 1.83996f, 1.76601f, 1.68796f, 1.60680f, 1.52345f, 1.43883f, 1.35373f, 1.26885f, 1.18474f, 1.10178f, 1.02021f, 0.94011f, 0.86140f, 0.78389f, 0.70729f, 0.63124f, 0.55537f, 0.47931f, 0.40275f, 0.32543f, 0.24721f, 0.16802f, 0.08794f, 0.00710f, -0.07425f, -0.15585f, -0.23738f, -0.31855f, -0.39909f, -0.47883f, -0.55765f, -0.63557f, -0.71268f, -0.78921f, -0.86543f, -0.94170f, -1.01838f, -1.09581f, -1.17429f, -1.25401f, -1.33500f, -1.41716f, -1.50017f, -1.58351f, -1.66646f, -1.74812f, -1.82742f, -1.90315f, -1.97403f, -2.03875f, -2.09602f, -2.14464f, -2.18355f, -2.21186f, -2.22892f, -2.23435f, -2.22802f, -2.21011f, -2.18106f, -2.14157f, -2.09255f, -2.03508f, -1.97039f, -1.89977f, -1.82449f, -1.74582f, -1.66491f, -1.58279f, -1.50030f, -1.41811f, -1.33666f, -1.25624f, -1.17691f, -1.09861f, -1.02114f, -0.94423f, -0.86754f, -0.79077f, -0.71361f, -0.63583f, -0.55730f, -0.47795f, -0.39784f, -0.31710f, -0.23593f, -0.15458f, -0.07333f, 0.00756f, 0.08787f, 0.16743f, 0.24616f, 0.32406f, 0.40125f, 0.47789f, 0.55426f, 0.63066f, 0.70742f, 0.78484f, 0.86321f, 0.94273f, 1.02350f, 1.10552f, 1.18864f, 1.27259f, 1.35696f, 1.44121f, 1.52471f, 1.60672f, 1.68644f, 1.76306f, 1.83570f, 1.90354f, 1.96575f, 2.02157f, 2.07029f, 2.11128f, 2.14399f, 2.16798f, 2.18289f},
  {2.15212f, 2.14821f, 2.13733f, 2.11936f, 2.09412f, 2.06137f, 2.02096f, 1.97282f, 1.91706f, 1.85400f, 1.78422f, 1.70852f, 1.62793f, 1.54364f, 1.45692f, 1.36904f, 1.28119f, 1.19436f, 1.10931f, 1.02650f, 0.94607f, 0.86786f, 0.79146f, 0.71624f, 0.64147f, 0.56640f, 0.49038f, 0.41286f, 0.33356f, 0.25241f, 0.16960f, 0.08552f, 0.00075f, -0.08405f, -0.16823f, -0.25120f, -0.33253f, -0.41203f, -0.48973f, -0.56591f, -0.64108f, -0.71589f, -0.79110f, -0.86745f, -0.94556f, -1.02590f, -1.10864f, -1.19368f, -1.28057f, -1.36858f, -1.45672f, -1.54379f, -1.62851f, -1.70958f, -1.78578f, -1.85603f, -1.91949f, -1.97555f, -2.02385f, -2.06427f, -2.09685f, -2.12179f, -2.13931f, -2.14964f, -2.15296f, -2.14933f, -2.13871f, -2.12096f, -2.09587f, -2.06321f, -2.02280f, -1.97459f, -1.91868f, -1.85542f, -1.78537f, -1.70937f, -1.62845f, -1.54384f, -1.45680f, -1.36864f, -1.28055f, -1.19354f, -1.10836f, -1.02549f, -0.94506f, -0.86689f, -0.79056f, -0.71545f, -0.64080f, -0.56585f, -0.48993f, -0.41251f, -0.33327f, -0.25215f, -0.16934f, -0.08525f, -0.00044f, 0.08441f, 0.16863f, 0.25164f, 0.33301f, 0.41251f, 0.49019f, 0.56632f, 0.64142f, 0.71615f, 0.79127f, 0.86752f, 0.94555f, 1.02582f, 1.10852f, 1.19355f, 1.28046f, 1.36853f, 1.45676f, 1.54394f, 1.62878f, 1.70997f, 1.78627f, 1.85660f, 1.92010f, 1.97615f, 2.02439f, 2.06469f, 2.09709f, 2.12180f, 2.13906f, 2.14910f},
  {1.99119f, 1.98800f, 1.98646f, 1.98572f, 1.98424f, 1.98005f, 1.97090f, 1.95452f, 1.92894f, 1.89262f, 1.84469f, 1.78503f, 1.71428f, 1.63379f, 1.54547f, 1.45162f, 1.35469f, 1.25703f, 1.16070f, 1.06728f, 0.97774f, 0.89244f, 0.81109f, 0.73292f, 0.65677f, 0.58132f, 0.50526f, 0.42747f, 0.34718f, 0.26405f, 0.17823f, 0.09026f, 0.00104f, -0.08834f, -0.17675f, -0.26324f, -0.34712f, -0.42813f, -0.50646f, -0.58276f, -0.65807f, -0.73368f, -0.81096f, -0.89114f, -0.97517f, -1.06350f, -1.15600f, -1.25187f, -1.34968f, -1.44746f, -1.54287f, -1.63337f, -1.71653f, -1.79020f, -1.85274f, -1.90321f, -1.94146f, -1.96811f, -1.98449f, -1.99254f, -1.99453f, -1.99284f, -1.98969f, -1.98693f, -1.98577f, -1.98670f, -1.98940f, -1.99278f, -1.99513f, -1.99425f, -1.98772f, -1.97320f, -1.94861f, -1.91242f, -1.86381f, -1.80275f, -1.73002f, -1.64713f, -1.55619f, -1.45969f, -1.36024f, -1.26035f, -1.16221f, -1.06746f, -0.97711f, -0.89150f, -0.81028f, -0.73259f, -0.65717f, -0.58256f, -0.50733f, -0.43024f, -0.35044f, -0.26751f, -0.18157f, -0.09318f, -0.00327f, 0.08700f, 0.17644f, 0.26396f, 0.34881f, 0.43063f, 0.50955f, 0.58618f, 0.66155f, 0.73698f, 0.81389f, 0.89362f, 0.97720f, 1.06519f, 1.15758f, 1.25365f, 1.35204f, 1.45082f, 1.54763f, 1.63990f, 1.72510f, 1.80094f, 1.86566f, 1.91814f, 1.95805f, 1.98585f, 2.00274f, 2.01055f, 2.01149f, 2.00794f, 2.00218f, 1.99614f},
  {1.84070f, 1.84430f, 1.85553f, 1.87270f, 1.89317f, 1.91361f, 1.93035f, 1.93971f, 1.93844f, 1.92394f, 1.89456f, 1.84974f, 1.78998f, 1.71679f, 1.63249f, 1.53993f, 1.44221f, 1.34232f, 1.24289f, 1.14594f, 1.05272f, 0.96368f, 0.87852f, 0.79628f, 0.71560f, 0.63491f, 0.55272f, 0.46780f, 0.37941f, 0.28735f, 0.19200f, 0.09426f, -0.00458f, -0.10308f, -0.19982f, -0.29364f, -0.38380f, -0.47014f, -0.55309f, -0.63366f, -0.71327f, -0.79358f, -0.87626f, -0.96271f, -1.05380f, -1.14969f, -1.24971f, -1.35233f, -1.45522f, -1.55543f, -1.64967f, -1.73458f, -1.80714f, -1.86493f, -1.90646f, -1.93133f, -1.94033f, -1.93542f, -1.91953f, -1.89635f, -1.86996f, -1.84442f, -1.82341f, -1.80982f, -1.80551f, -1.81108f, -1.82582f, -1.84780f, -1.87405f, -1.90084f, -1.92406f, -1.93964f, -1.94392f, -1.93400f, -1.90798f, -1.86517f, -1.80603f, -1.73216f, -1.64605f, -1.55081f, -1.44984f, -1.34647f, -1.24366f, -1.14372f, -1.04816f, -0.95761f, -0.87184f, -0.78992f, -0.71038f, -0.63151f, -0.55158f, -0.46914f, -0.38317f, -0.29324f, -0.19954f, -0.10282f, -0.00429f, 0.09457f, 0.19228f, 0.28751f, 0.37933f, 0.46734f, 0.55172f, 0.63325f, 0.71317f, 0.79304f, 0.87446f, 0.95888f, 1.04729f, 1.14008f, 1.23683f, 1.33632f, 1.43655f, 1.53487f, 1.62826f, 1.71359f, 1.78793f, 1.84889f, 1.89488f, 1.92531f, 1.94070f, 1.94262f, 1.93361f, 1.91694f, 1.89627f, 1.87529f, 1.85739f, 1.84527f},
  {1.51118f, 1.54564f, 1.60269f, 1.67324f, 1.74711f, 1.81425f, 1.86583f, 1.89522f, 1.89861f, 1.87534f, 1.82773f, 1.76068f, 1.68085f, 1.59577f, 1.51273f, 1.43784f, 1.37521f, 1.32643f, 1.29034f, 1.26326f, 1.23944f, 1.21186f, 1.17319f, 1.11682f, 1.03775f, 0.93341f, 0.80404f, 0.65285f, 0.48574f, 0.31069f, 0.13686f, -0.02644f, -0.17090f, -0.29022f, -0.38090f, -0.44279f, -0.47918f, -0.49651f, -0.50375f, -0.51134f, -0.53010f, -0.56991f, -0.63854f, -0.74069f, -0.87729f, -1.04529f, -1.23783f, -1.44483f, -1.65398f, -1.85197f, -2.02584f, -2.16433f, -2.25904f, -2.30529f, -2.30264f, -2.25488f, -2.16968f, -2.05770f, -1.93157f, -1.80449f, -1.68896f, -1.59548f, -1.53159f, -1.50119f, -1.50431f, -1.53725f, -1.59320f, -1.66313f, -1.73689f, -1.80439f, -1.85675f, -1.88728f, -1.89206f, -1.87029f, -1.82420f, -1.75855f, -1.67992f, -1.59575f, -1.51328f, -1.43862f, -1.37587f, -1.32668f, -1.28997f, -1.26212f, -1.23750f, -1.20919f, -1.16996f, -1.11325f, -1.03414f, -0.93006f, -0.80127f, -0.65092f, -0.48487f, -0.31102f, -0.13843f, 0.02368f, 0.16710f, 0.28559f, 0.37572f, 0.43738f, 0.47385f, 0.49156f, 0.49941f, 0.50778f, 0.52740f, 0.56804f, 0.63739f, 0.74006f, 0.87691f, 1.04485f, 1.23702f, 1.44334f, 1.65156f, 1.84846f, 2.02115f, 2.15850f, 2.25221f, 2.29772f, 2.29467f, 2.24694f, 2.16221f, 2.05117f, 1.92641f, 1.80106f, 1.68754f, 1.59622f, 1.53452f, 1.50621f},
  {1.40496f, 1.41291f, 1.43837f, 1.47962f, 1.53385f, 1.59732f, 1.66569f, 1.73426f, 1.79836f, 1.85363f, 1.89634f, 1.92352f, 1.93318f, 1.92433f, 1.89692f, 1.85179f, 1.79048f, 1.71498f, 1.62761f, 1.53071f, 1.42650f, 1.31695f, 1.20363f, 1.08772f, 0.97002f, 0.85098f, 0.73078f, 0.60948f, 0.48706f, 0.36353f, 0.23900f, 0.11368f, -0.01211f, -0.13794f, -0.26336f, -0.38791f, -0.51120f, -0.63292f, -0.75284f, -0.87082f, -0.98669f, -1.10026f, -1.21119f, -1.31889f, -1.42249f, -1.52077f, -1.61219f, -1.69492f, -1.76693f, -1.82618f, -1.87080f, -1.89923f, -1.91050f, -1.90438f, -1.88151f, -1.84346f, -1.79276f, -1.73275f, -1.66748f, -1.60142f, -1.53917f, -1.48514f, -1.44321f, -1.41648f, -1.40696f, -1.41543f, -1.44139f, -1.48307f, -1.53753f, -1.60096f, -1.66887f, -1.73650f, -1.79910f, -1.85232f, -1.89245f, -1.91664f, -1.92307f, -1.91096f, -1.88054f, -1.83293f, -1.76992f, -1.69382f, -1.60711f, -1.51230f, -1.41167f, -1.30714f, -1.20015f, -1.09165f, -0.98210f, -0.87154f, -0.75973f, -0.64626f, -0.53064f, -0.41250f, -0.29159f, -0.16788f, -0.04156f, 0.08695f, 0.21708f, 0.34816f, 0.47946f, 0.61026f, 0.73987f, 0.86766f, 0.99300f, 1.11527f, 1.23375f, 1.34757f, 1.45568f, 1.55679f, 1.64938f, 1.73173f, 1.80205f, 1.85853f, 1.89959f, 1.92401f, 1.93109f, 1.92087f, 1.89420f, 1.85279f, 1.79926f, 1.73699f, 1.66999f, 1.60264f, 1.53945f, 1.48472f, 1.44224f, 1.41500f},
  {1.20966f, 1.21965f, 1.25348f, 1.30878f, 1.38171f, 1.46728f, 1.55976f, 1.65312f, 1.74156f, 1.81983f, 1.88366f, 1.92997f, 1.95696f, 1.96410f, 1.95200f, 1.92217f, 1.87674f, 1.81808f, 1.74855f, 1.67018f, 1.58450f, 1.49243f, 1.39429f, 1.28985f, 1.17853f, 1.05958f, 0.93234f, 0.79640f, 0.65185f, 0.49934f, 0.34009f, 0.17591f, 0.00898f, -0.15825f, -0.32333f, -0.48397f, -0.63829f, -0.78494f, -0.92312f, -1.05264f, -1.17375f, -1.28703f, -1.39318f, -1.49277f, -1.58604f, -1.67272f, -1.75197f, -1.82233f, -1.88184f, -1.92821f, -1.95907f, -1.97231f, -1.96637f, -1.94055f, -1.89528f, -1.83223f, -1.75436f, -1.66586f, -1.57187f, -1.47819f, -1.39085f, -1.31566f, -1.25774f, -1.22110f, -1.20832f, -1.22028f, -1.25619f, -1.31352f, -1.38833f, -1.47553f, -1.56931f, -1.66363f, -1.75264f, -1.83112f, -1.89484f, -1.94075f, -1.96711f, -1.97346f, -1.96046f, -1.92967f, -1.88322f, -1.82351f, -1.75289f, -1.67337f, -1.58646f, -1.49304f, -1.39339f, -1.28728f, -1.17411f, -1.05315f, -0.92377f, -0.78564f, -0.63893f, -0.48437f, -0.32333f, -0.15770f, 0.01020f, 0.17784f, 0.34268f, 0.50241f, 0.65515f, 0.79956f, 0.93495f, 1.06122f, 1.17879f, 1.28840f, 1.39093f, 1.48713f, 1.57741f, 1.66166f, 1.73916f, 1.80851f, 1.86779f, 1.91469f, 1.94677f, 1.96180f, 1.95810f, 1.93479f, 1.89211f, 1.83158f, 1.75598f, 1.66936f, 1.57674f, 1.48386f, 1.39671f, 1.32112f, 1.26225f, 1.22421f},
  {0.92038f, 0.94107f, 0.99565f, 1.08021f, 1.18879f, 1.31395f, 1.44745f, 1.58088f, 1.70643f, 1.81743f, 1.90883f, 1.97748f, 2.02216f, 2.04345f, 2.04340f, 2.02506f, 1.99196f, 1.94754f, 1.89466f, 1.83526f, 1.77006f, 1.69856f, 1.61918f, 1.52949f, 1.42669f, 1.30805f, 1.17136f, 1.01540f, 0.84025f, 0.64742f, 0.43988f, 0.22185f, -0.00150f, -0.22452f, -0.44156f, -0.64750f, -0.83817f, -1.01071f, -1.16371f, -1.29727f, -1.41280f, -1.51268f, -1.59989f, -1.67745f, -1.74798f, -1.81324f, -1.87384f, -1.92911f, -1.97709f, -2.01481f, -2.03861f, -2.04471f, -2.02972f, -1.99121f, -1.92825f, -1.84170f, -1.73442f, -1.61125f, -1.47874f, -1.34472f, -1.21767f, -1.10608f, -1.01767f, -0.95873f, -0.93358f, -0.94413f, -0.98976f, -1.06734f, -1.17152f, -1.29523f, -1.43028f, -1.56805f, -1.70025f, -1.81951f, -1.91993f, -1.99742f, -2.04982f, -2.07689f, -2.08000f, -2.06178f, -2.02559f, -1.97499f, -1.91327f, -1.84301f, -1.76577f, -1.68205f, -1.59126f, -1.49195f, -1.38212f, -1.25967f, -1.12274f, -0.97017f, -0.80178f, -0.61854f, -0.42263f, -0.21733f, -0.00671f, 0.20463f, 0.41204f, 0.61125f, 0.79866f, 0.97174f, 1.12907f, 1.27042f, 1.39658f, 1.50910f, 1.60991f, 1.70093f, 1.78368f, 1.85890f, 1.92638f, 1.98487f, 2.03214f, 2.06523f, 2.08085f, 2.07584f, 2.04767f, 1.99495f, 1.91781f, 1.81818f, 1.69989f, 1.56855f, 1.43121f, 1.29594f, 1.17116f, 1.06497f, 0.98448f, 0.93517f},
};
static const float kDacSgn[9] = {1, -1, -1, -1, -1, 1, -1, -1, -1};   // (measured with the clock half a cycle apart at
                                                                   //  some F; this lines them up so neighbours blend)
struct FxDirtyDac : FxDsp {
  static const int kN = 720, kH = 1024;   // (the band's length up to 192 kHz at 1 kHz)
  double ph = 0;
  float g[kN] = {}, sw[128] = {};
  int gn = 1;
  float hist[2][kH] = {};
  int hp = 0;
  double lb[3] = {1, 0, 0}, la[3] = {1, 0, 0}, rb[3] = {1, 0, 0}, ra[3] = {1, 0, 0};
  double lz[2][2] = {}, rz[2][2] = {};
  float kF = -1, kA = -1;
  FxDirtyDac(double s) { sr = s; }
  static void Lp2(double fc, double sr, double* b, double* a) {   // (Butterworth, as the bilinear transform with prewarp)
    const double r2 = 1.4142135623730951; double k = tan(3.141592653589793 * fmin(fc, sr * 0.49) / sr), n = 1 / (1 + r2 * k + k * k);
    b[0] = k * k * n; b[1] = 2 * b[0]; b[2] = b[0]; a[0] = 1; a[1] = 2 * (k * k - 1) * n; a[2] = (1 - r2 * k + k * k) * n;
  }
  void setup(float F, float aa) {
    int j = 1;
    while (j < 8 && kDacF[j] < F) j++;
    double f0 = kDacF[j - 1], f1 = kDacF[j], w = Clamp((float)(log(F / f0) / log(f1 / f0)), 0.f, 1.f);
    double gs = 44100.0 / sr;   // (the tables are at 44.1 kHz)
    gn = Min(kN, (int)ceil(160 * 1000.0 / F * (sr / 44100.0)) + 4);
    for (int n = 0; n < kN; n++) g[n] = 0;
    for (int n = 0; n < 128; n++) sw[n] = 0;
    for (int jj = j - 1; jj <= j; jj++) {
      double ww = jj == j ? w : 1 - w, Fm = kDacF[jj], sc = gs * F / Fm;
      if (ww <= 0) continue;
      for (int n = 0; n < gn; n++) {   // (scaled in time to this F and rate)
        double pos = n * sc; int i = (int)pos; double fr = pos - i;
        if (i + 1 < 160) g[n] += (float)(ww * (kDacG[jj][i] + fr * (kDacG[jj][i + 1] - kDacG[jj][i])) * sc * kDacSgn[jj]);
      }
      for (int n = 0; n < 128; n++) sw[n] += (float)ww * kDacS[jj][n];
    }
    double b0[3], a0[3];
    Lp2((1.5 - aa) * F, sr, lb, la);
    Lp2(1.5 * F, sr, b0, a0);
    for (int i = 0; i < 3; i++) { rb[i] = a0[i] * lb[0] / b0[0]; ra[i] = la[i]; }   // (the low pass at this Anti Alias over the one at 0)
  }
  static double Run(double x, const double* b, const double* a, double* z) {
    double y = b[0] * x + z[0]; z[0] = b[1] * x - a[1] * y + z[1]; z[1] = b[2] * x - a[2] * y; return y;
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    float F = Clamp(p[0], 1000.f, 10000.f), aa = Clamp(p[1], 0.f, 1.f);
    if (aa > 0 && !(kA > 0)) memset(rz, 0, sizeof(rz));   // (Anti Alias back on: from clear)
    if (F != kF || aa != kA) { kF = F; kA = aa; setup(F, aa); }
    double inc = F / sr;
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++) {
      double x128 = ph * 128; int si = (int)x128; float sf = (float)(x128 - si); si &= 127;
      float s = sw[si] + sf * (sw[(si + 1) & 127] - sw[si]);
      ph += inc;
      if (ph >= 1) ph -= floor(ph);
      hp = (hp + 1) & (kH - 1);
      for (int c = 0; c < 2; c++) {
        float x = io[c][i];
        if (!(fabsf(x) <= 1e6f)) x = 0.f;   // (a stray inf / NaN must not stick in the filters)
        hist[c][hp] = x;
        double u = 0;
        for (int k = 0; k < gn; k++) u += g[k] * hist[c][(hp - k) & (kH - 1)];
        if (aa > 0) u = Run(u, rb, ra, rz[c]);   // (Anti Alias on the band, before the clock)
        double v = Run(x, lb, la, lz[c]);
        io[c][i] = (float)(v + s * u);
      }
    }
    for (int c = 0; c < 2; c++)
      for (int k = 0; k < 2; k++) { lz[c][k] = Flush(lz[c][k]); rz[c][k] = Flush(rz[c][k]); }
  }
  void reset() override { memset(hist, 0, sizeof(hist)); memset(lz, 0, sizeof(lz)); memset(rz, 0, sizeof(rz)); ph = 0; }   // (the clock from its start; it runs on through hits)
};


// 10.96 (as designed, measured): the output is a wave locked to the carrier, sounding only while the input and the carrier
// have the same sign (silent otherwise); its shape and size follow the input level (measured at 5 levels), the carrier
// shape and the Drive step (four steps); Tone is a 2nd-order tilt (Q 0.75, centred
// on 3x the carrier, 24 dB across: Tone -100 % = +8 dB low / -16 dB high, +100 % = -16 / +8) on the output
static const float kArmLv[5] = {0.03f, 0.1f, 0.25f, 0.5f, 1.0f};
static const float kArmW[5][4][4][128] = {   // [input level][carrier shape][Drive step][carrier phase] (the same for both signs)
{
 {
  {0.0001141f,0.0007228f,0.00172f,0.00317f,0.005038f,0.007285f,0.009938f,0.01257f,0.01517f,0.01775f,0.02023f,0.02266f,0.02506f,0.02734f,0.02957f,0.03171f,0.03376f,0.03573f,0.03756f,0.03935f,0.04101f,0.04254f,0.04399f,0.04528f,0.04643f,0.04746f,0.04837f,0.0491f,0.04968f,0.05013f,0.05038f,0.05051f,0.05047f,0.05024f,0.0499f,0.04937f,0.04868f,0.04784f,0.04688f,0.04574f,0.04449f,0.04313f,0.04161f,0.04f,0.03827f,0.03644f,0.03453f,0.03248f,0.03038f,0.02818f,0.02591f,0.02358f,0.02112f,0.01864f,0.01614f,0.01355f,0.01093f,0.008269f,0.005836f,0.003821f,0.002225f,0.001044f,0.000288f,0,0,0,0,0,8.02e-07f,1.531e-06f,1.907e-06f,2.018e-06f,1.907e-06f,1.669e-06f,1.431e-06f,1.073e-06f,8.345e-07f,5.96e-07f,3.576e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0001141f,0.0004565f,0.0009976f,0.001725f,0.002642f,0.003765f,0.005083f,0.00657f,0.008285f,0.01011f,0.01198f,0.01384f,0.0157f,0.01754f,0.0194f,0.02123f,0.02309f,0.02495f,0.02678f,0.02864f,0.0305f,0.03234f,0.0342f,0.03604f,0.03785f,0.03974f,0.04157f,0.04343f,0.04526f,0.04713f,0.04899f,0.05002f,0.04817f,0.04632f,0.04446f,0.04263f,0.04076f,0.03889f,0.03705f,0.03519f,0.03336f,0.0315f,0.02963f,0.0278f,0.02594f,0.02411f,0.02223f,0.02039f,0.01853f,0.0167f,0.01484f,0.01297f,0.01111f,0.009281f,0.007454f,0.005856f,0.004448f,0.00323f,0.002203f,0.001365f,0.0007175f,0.000295f,3.136e-05f,0,0,0,0,4.768e-07f,8.345e-07f,1.073e-06f,1.078e-06f,1.073e-06f,9.537e-07f,8.345e-07f,5.96e-07f,4.768e-07f,3.576e-07f,2.384e-07f,1.192e-07f,1.165e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0001522f,0.001835f,0.005229f,0.01016f,0.01538f,0.02039f,0.02515f,0.02964f,0.03383f,0.03767f,0.04116f,0.04424f,0.04696f,0.04927f,0.05121f,0.05281f,0.05399f,0.05486f,0.0554f,0.05567f,0.05564f,0.05544f,0.05503f,0.05451f,0.05389f,0.05321f,0.05255f,0.05191f,0.05133f,0.05088f,0.05055f,0.05039f,0.05043f,0.05054f,0.05081f,0.05126f,0.05183f,0.05244f,0.05313f,0.05379f,0.05444f,0.055f,0.05538f,0.05565f,0.05568f,0.05549f,0.05499f,0.05415f,0.05296f,0.05143f,0.04952f,0.0472f,0.04452f,0.04143f,0.038f,0.03423f,0.03008f,0.02562f,0.02088f,0.01589f,0.01071f,0.005648f,0.002112f,0.0002238f,0,0,0,0,0,0,1.907e-06f,3.338e-06f,3.934e-06f,4.053e-06f,3.815e-06f,3.338e-06f,2.861e-06f,2.265e-06f,1.669e-06f,1.192e-06f,7.153e-07f,4.768e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0001903f,0.0007989f,0.002215f,0.005085f,0.01004f,0.01623f,0.023f,0.02998f,0.03698f,0.04372f,0.04992f,0.05535f,0.05984f,0.06336f,0.06582f,0.06721f,0.06766f,0.06723f,0.06611f,0.06446f,0.06244f,0.06025f,0.05802f,0.05588f,0.05398f,0.05242f,0.05122f,0.05051f,0.05025f,0.05045f,0.0511f,0.05221f,0.05376f,0.05559f,0.05773f,0.05994f,0.06218f,0.0642f,0.0659f,0.0671f,0.06759f,0.06732f,0.06605f,0.0638f,0.06043f,0.05609f,0.05079f,0.04473f,0.03808f,0.03111f,0.02405f,0.01727f,0.01098f,0.005703f,0.002519f,0.0009032f,0.0002314f,1.43e-05f,0,0,0,1.55e-06f,3.815e-06f,5.007e-06f,5.364e-06f,5.245e-06f,4.768e-06f,4.053e-06f,3.219e-06f,2.503e-06f,1.788e-06f,1.192e-06f,7.153e-07f,3.576e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
 },
 {
  {0.0001533f,0.001291f,0.003509f,0.00629f,0.009032f,0.01176f,0.01445f,0.0171f,0.01971f,0.02228f,0.0248f,0.02725f,0.02964f,0.03197f,0.03422f,0.03638f,0.03846f,0.04046f,0.04234f,0.04414f,0.04582f,0.0474f,0.04885f,0.05019f,0.05139f,0.05245f,0.05339f,0.05419f,0.05482f,0.05529f,0.05561f,0.05576f,0.05576f,0.05561f,0.05528f,0.0548f,0.05417f,0.05339f,0.05243f,0.05135f,0.05015f,0.0488f,0.04734f,0.04575f,0.04406f,0.04226f,0.04035f,0.03836f,0.03626f,0.03408f,0.03183f,0.02949f,0.02708f,0.02464f,0.02212f,0.01955f,0.01694f,0.01429f,0.01159f,0.008876f,0.006132f,0.003357f,0.001182f,0.0001004f,0,0,0,0,0,1.002e-07f,1.192e-06f,1.907e-06f,2.146e-06f,2.265e-06f,2.027e-06f,1.788e-06f,1.474e-06f,1.192e-06f,8.345e-07f,5.96e-07f,3.576e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0001533f,0.0008006f,0.001935f,0.003541f,0.005401f,0.007257f,0.009117f,0.01096f,0.0128f,0.01467f,0.01651f,0.01836f,0.02022f,0.02205f,0.02391f,0.02576f,0.02761f,0.02946f,0.03131f,0.03318f,0.03502f,0.03686f,0.0387f,0.04055f,0.0424f,0.04425f,0.04609f,0.04795f,0.0498f,0.05165f,0.0535f,0.05536f,0.05418f,0.05234f,0.05048f,0.04864f,0.04676f,0.04492f,0.04306f,0.04121f,0.03936f,0.03749f,0.03565f,0.03379f,0.03193f,0.03007f,0.02822f,0.02638f,0.02453f,0.02268f,0.02084f,0.01898f,0.01713f,0.01529f,0.01344f,0.01158f,0.009739f,0.007883f,0.006036f,0.004182f,0.002435f,0.001132f,0.0003216f,0,0,0,0,0,1.192e-07f,9.537e-07f,1.311e-06f,1.55e-06f,1.55e-06f,1.431e-06f,1.192e-06f,9.537e-07f,8.345e-07f,5.96e-07f,3.576e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0001533f,0.003554f,0.009072f,0.01449f,0.01973f,0.02478f,0.02959f,0.03413f,0.03836f,0.04227f,0.0458f,0.04897f,0.05177f,0.05417f,0.05618f,0.05783f,0.05909f,0.06001f,0.06061f,0.06092f,0.06094f,0.06077f,0.0604f,0.05988f,0.05926f,0.05859f,0.05792f,0.05726f,0.05669f,0.05622f,0.05588f,0.05569f,0.05566f,0.05578f,0.05604f,0.05646f,0.05699f,0.05761f,0.05828f,0.05897f,0.0596f,0.06017f,0.06062f,0.06091f,0.06097f,0.0608f,0.06034f,0.05958f,0.05848f,0.05701f,0.05517f,0.05294f,0.05033f,0.04732f,0.04394f,0.0402f,0.03611f,0.03171f,0.02701f,0.02208f,0.0169f,0.01158f,0.006119f,0.001171f,0,0,0,0,0,0,0,1.669e-06f,3.338e-06f,4.172e-06f,4.411e-06f,4.172e-06f,3.695e-06f,3.099e-06f,2.503e-06f,1.907e-06f,1.311e-06f,9.293e-07f,4.768e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0002146f,0.001015f,0.003221f,0.007215f,0.01216f,0.01796f,0.02443f,0.03132f,0.03837f,0.04529f,0.0518f,0.05767f,0.06272f,0.06679f,0.06983f,0.0718f,0.07277f,0.07281f,0.07205f,0.0707f,0.06887f,0.06676f,0.06453f,0.06232f,0.06026f,0.05848f,0.05706f,0.05608f,0.05558f,0.05554f,0.05592f,0.0568f,0.05811f,0.05981f,0.06179f,0.06396f,0.06619f,0.06836f,0.07026f,0.07176f,0.07266f,0.07284f,0.07213f,0.07044f,0.06769f,0.06389f,0.0591f,0.05343f,0.04707f,0.04026f,0.03323f,0.02627f,0.01966f,0.01364f,0.008454f,0.004203f,0.001406f,0.0003203f,1.826e-05f,0,0,0,1.317e-06f,3.953e-06f,5.484e-06f,5.96e-06f,5.841e-06f,5.364e-06f,4.53e-06f,3.695e-06f,2.861e-06f,2.138e-06f,1.431e-06f,8.345e-07f,4.281e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.538e-05f},
 },
 {
  {0.0001569f,0.002771f,0.005557f,0.008329f,0.01108f,0.01382f,0.01652f,0.01919f,0.02181f,0.02439f,0.02692f,0.0294f,0.03181f,0.03415f,0.03642f,0.03861f,0.04071f,0.04273f,0.04465f,0.04648f,0.04819f,0.0498f,0.05129f,0.05267f,0.05391f,0.05502f,0.056f,0.05682f,0.05751f,0.05803f,0.05839f,0.05859f,0.05863f,0.05853f,0.05826f,0.05783f,0.05723f,0.05649f,0.05559f,0.05456f,0.05339f,0.05209f,0.05067f,0.04912f,0.04746f,0.04568f,0.04381f,0.04184f,0.03977f,0.03762f,0.03539f,0.03308f,0.0307f,0.02826f,0.02575f,0.0232f,0.02059f,0.01795f,0.01527f,0.01255f,0.009812f,0.007053f,0.004276f,0.001487f,0,0,0,0,0,0,0,8.426e-07f,1.788e-06f,2.181e-06f,2.384e-06f,2.265e-06f,2.027e-06f,1.669e-06f,1.311e-06f,1.073e-06f,7.153e-07f,4.768e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0001746f,0.001863f,0.00372f,0.005571f,0.007424f,0.009278f,0.01113f,0.01298f,0.01483f,0.01668f,0.01853f,0.02038f,0.02223f,0.02408f,0.02593f,0.02778f,0.02963f,0.03148f,0.03333f,0.03518f,0.03703f,0.03888f,0.04073f,0.04258f,0.04443f,0.04628f,0.04813f,0.04998f,0.05183f,0.05368f,0.05554f,0.05739f,0.05792f,0.05606f,0.05421f,0.05235f,0.0505f,0.04864f,0.04679f,0.04494f,0.04308f,0.04123f,0.03938f,0.03752f,0.03567f,0.03381f,0.03195f,0.0301f,0.02824f,0.0264f,0.02455f,0.0227f,0.02085f,0.019f,0.01715f,0.0153f,0.01345f,0.0116f,0.009754f,0.007904f,0.006051f,0.0042f,0.002349f,0.0005082f,0,0,0,0,0,0,0,7.153e-07f,1.192e-06f,1.431e-06f,1.501e-06f,1.431e-06f,1.192e-06f,1.073e-06f,8.345e-07f,5.96e-07f,4.768e-07f,2.384e-07f,1.192e-07f,5.148e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0001539f,0.005548f,0.01107f,0.0165f,0.02177f,0.02686f,0.03171f,0.03629f,0.04057f,0.04452f,0.04812f,0.05136f,0.05421f,0.05668f,0.05876f,0.06046f,0.06179f,0.06276f,0.0634f,0.06373f,0.06379f,0.06363f,0.06327f,0.06277f,0.06216f,0.0615f,0.06082f,0.06018f,0.0596f,0.05912f,0.05877f,0.05857f,0.05853f,0.05862f,0.05887f,0.05927f,0.05979f,0.0604f,0.06106f,0.06174f,0.06239f,0.06296f,0.06341f,0.0637f,0.06379f,0.06365f,0.06323f,0.06251f,0.06145f,0.06005f,0.05828f,0.05613f,0.05359f,0.05066f,0.04735f,0.04368f,0.03965f,0.0353f,0.03065f,0.02574f,0.02062f,0.01531f,0.009865f,0.004329f,0,0,0,0,0,0,0,0,2.048e-06f,3.457e-06f,4.053e-06f,4.172e-06f,3.934e-06f,3.457e-06f,2.861e-06f,2.265e-06f,1.669e-06f,1.192e-06f,7.153e-07f,4.254e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.000222f,0.001383f,0.003537f,0.006673f,0.01082f,0.01592f,0.02184f,0.0284f,0.03533f,0.04237f,0.04924f,0.05566f,0.06142f,0.06631f,0.07022f,0.07308f,0.07488f,0.07568f,0.07559f,0.07475f,0.07329f,0.07141f,0.06927f,0.06703f,0.06485f,0.06284f,0.06111f,0.05976f,0.05885f,0.05843f,0.05845f,0.05891f,0.05985f,0.06123f,0.06297f,0.06499f,0.06718f,0.0694f,0.07152f,0.07337f,0.07478f,0.07558f,0.07562f,0.07476f,0.07289f,0.06999f,0.06603f,0.0611f,0.05531f,0.04887f,0.042f,0.03496f,0.02804f,0.02152f,0.01562f,0.01057f,0.006472f,0.003386f,0.001278f,0.0001699f,0,0,0,0,1.463e-06f,3.695e-06f,4.828e-06f,5.245e-06f,5.126e-06f,4.649e-06f,3.934e-06f,3.211e-06f,2.384e-06f,1.788e-06f,1.192e-06f,7.153e-07f,3.576e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7.196e-06f},
 },
 {
  {0.0001699f,0.002962f,0.00575f,0.008526f,0.01128f,0.01402f,0.01672f,0.01939f,0.02202f,0.02461f,0.02714f,0.02962f,0.03204f,0.03439f,0.03667f,0.03886f,0.04098f,0.04301f,0.04494f,0.04677f,0.0485f,0.05012f,0.05163f,0.05301f,0.05427f,0.0554f,0.05638f,0.05723f,0.05792f,0.05846f,0.05884f,0.05905f,0.0591f,0.05902f,0.05877f,0.05835f,0.05777f,0.05704f,0.05617f,0.05515f,0.05399f,0.0527f,0.05128f,0.04974f,0.04809f,0.04633f,0.04446f,0.0425f,0.04044f,0.0383f,0.03608f,0.03377f,0.0314f,0.02896f,0.02647f,0.02392f,0.02133f,0.01869f,0.01601f,0.01329f,0.01056f,0.007796f,0.005022f,0.002237f,0,0,0,0,0,0,0,8.345e-07f,1.788e-06f,2.384e-06f,2.503e-06f,2.384e-06f,2.146e-06f,1.788e-06f,1.431e-06f,1.076e-06f,8.345e-07f,4.768e-07f,3.576e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.000154f,0.002003f,0.003858f,0.00571f,0.007564f,0.009415f,0.01127f,0.01312f,0.01497f,0.01682f,0.01867f,0.02052f,0.02237f,0.02422f,0.02607f,0.02792f,0.02977f,0.03162f,0.03347f,0.03532f,0.03716f,0.03901f,0.04086f,0.04271f,0.04456f,0.04641f,0.04826f,0.05012f,0.05197f,0.05382f,0.05568f,0.05753f,0.05872f,0.05687f,0.05501f,0.05316f,0.0513f,0.04945f,0.04759f,0.04574f,0.04388f,0.04203f,0.04017f,0.03832f,0.03646f,0.03461f,0.03275f,0.0309f,0.02905f,0.0272f,0.02535f,0.0235f,0.02165f,0.0198f,0.01795f,0.0161f,0.01425f,0.0124f,0.01055f,0.008703f,0.006853f,0.005003f,0.003153f,0.001302f,0,0,0,0,0,0,0,8.345e-07f,1.431e-06f,1.669e-06f,1.669e-06f,1.55e-06f,1.311e-06f,1.073e-06f,8.345e-07f,7.125e-07f,4.768e-07f,2.384e-07f,1.192e-07f,6.773e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0001179f,0.005687f,0.01122f,0.01665f,0.02193f,0.02703f,0.0319f,0.0365f,0.0408f,0.04477f,0.04839f,0.05165f,0.05453f,0.05701f,0.05911f,0.06083f,0.06219f,0.06318f,0.06384f,0.06419f,0.06427f,0.06411f,0.06376f,0.06326f,0.06266f,0.06199f,0.06132f,0.06067f,0.06008f,0.0596f,0.05924f,0.05903f,0.05898f,0.05906f,0.05931f,0.0597f,0.06022f,0.06082f,0.06148f,0.06216f,0.06281f,0.06339f,0.06385f,0.06415f,0.06426f,0.06413f,0.06373f,0.06303f,0.062f,0.06061f,0.05886f,0.05674f,0.05422f,0.05132f,0.04803f,0.04438f,0.04037f,0.03604f,0.03141f,0.02652f,0.0214f,0.01611f,0.01067f,0.005138f,0,0,0,0,0,0,0,0,2.027e-06f,3.219e-06f,3.815e-06f,3.934e-06f,3.695e-06f,3.219e-06f,2.742e-06f,2.146e-06f,1.55e-06f,1.073e-06f,7.153e-07f,3.576e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.000218f,0.001166f,0.002905f,0.005581f,0.009262f,0.01394f,0.0195f,0.0258f,0.03259f,0.03962f,0.0466f,0.05326f,0.05935f,0.06465f,0.06902f,0.07237f,0.07465f,0.07591f,0.07622f,0.07571f,0.07451f,0.07281f,0.07076f,0.06855f,0.06632f,0.06421f,0.06234f,0.0608f,0.05967f,0.05902f,0.05887f,0.05909f,0.05982f,0.06101f,0.0626f,0.06451f,0.06663f,0.06886f,0.07104f,0.07303f,0.07467f,0.07578f,0.07619f,0.07576f,0.07437f,0.07195f,0.06847f,0.06397f,0.05856f,0.05239f,0.04568f,0.03868f,0.03167f,0.02492f,0.01871f,0.01326f,0.008706f,0.005155f,0.002606f,0.0009808f,0.0001282f,0,0,0,0,2.265e-06f,3.815e-06f,4.53e-06f,4.649e-06f,4.292e-06f,3.815e-06f,3.219e-06f,2.503e-06f,1.907e-06f,1.311e-06f,8.345e-07f,4.768e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2.742e-06f},
 },
},
{
 {
  {0.0002663f,0.0009934f,0.002177f,0.003741f,0.00576f,0.00816f,0.01093f,0.01405f,0.01752f,0.02125f,0.02529f,0.02955f,0.034f,0.03862f,0.04336f,0.04818f,0.05305f,0.05789f,0.06269f,0.06737f,0.07193f,0.07627f,0.0804f,0.0842f,0.08769f,0.09082f,0.09352f,0.0958f,0.09755f,0.09881f,0.09952f,0.09967f,0.09938f,0.09854f,0.09714f,0.09523f,0.09283f,0.09f,0.08675f,0.08313f,0.07922f,0.07502f,0.0706f,0.06601f,0.06125f,0.05645f,0.05158f,0.04674f,0.04193f,0.03722f,0.03266f,0.02824f,0.02406f,0.02011f,0.01642f,0.01308f,0.01005f,0.007389f,0.00511f,0.003239f,0.001769f,0.0007415f,0.0001384f,0,0,0,0,1.192e-06f,2.027e-06f,2.384e-06f,2.503e-06f,2.265e-06f,2.027e-06f,1.669e-06f,1.311e-06f,1.016e-06f,7.153e-07f,4.768e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0002663f,0.0007228f,0.00134f,0.002181f,0.003195f,0.004411f,0.005818f,0.007445f,0.009235f,0.01122f,0.01342f,0.01578f,0.01837f,0.02113f,0.0241f,0.02726f,0.03061f,0.03415f,0.03788f,0.04184f,0.04594f,0.05026f,0.05477f,0.05949f,0.06441f,0.06949f,0.07478f,0.08026f,0.08596f,0.09181f,0.09788f,0.09499f,0.08898f,0.08319f,0.07758f,0.0722f,0.06698f,0.06195f,0.05714f,0.05252f,0.04811f,0.04389f,0.03986f,0.03602f,0.03237f,0.02891f,0.02564f,0.02259f,0.01972f,0.01706f,0.01457f,0.01229f,0.01019f,0.008328f,0.006618f,0.005098f,0.003781f,0.002664f,0.001735f,0.001016f,0.0004861f,0.0001462f,0,0,0,0,5.96e-07f,9.537e-07f,1.073e-06f,1.073e-06f,1.073e-06f,9.537e-07f,7.153e-07f,5.96e-07f,4.768e-07f,3.576e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.803e-05f},
  {0.0003424f,0.002401f,0.006104f,0.01137f,0.018f,0.02579f,0.03448f,0.0438f,0.05343f,0.06314f,0.07257f,0.08152f,0.08976f,0.0971f,0.1034f,0.1083f,0.1121f,0.1148f,0.1164f,0.117f,0.1169f,0.116f,0.1146f,0.1127f,0.1106f,0.1083f,0.1061f,0.104f,0.1022f,0.1008f,0.09981f,0.09937f,0.09945f,0.1f,0.1011f,0.1027f,0.1046f,0.1067f,0.1089f,0.1112f,0.1133f,0.115f,0.1163f,0.117f,0.1169f,0.116f,0.1141f,0.1112f,0.107f,0.1017f,0.09507f,0.08742f,0.07895f,0.0698f,0.06027f,0.05055f,0.04095f,0.03179f,0.02335f,0.01586f,0.009611f,0.004784f,0.001562f,5.397e-05f,0,0,0,0,8.67e-08f,3.915e-06f,6.08e-06f,7.033e-06f,7.153e-06f,6.676e-06f,5.841e-06f,4.825e-06f,3.815e-06f,2.772e-06f,1.924e-06f,1.195e-06f,7.153e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0004565f,0.001488f,0.00366f,0.007646f,0.01416f,0.02367f,0.03637f,0.05206f,0.07012f,0.08947f,0.1085f,0.1249f,0.1381f,0.1477f,0.1538f,0.1566f,0.1564f,0.1536f,0.1488f,0.1426f,0.1355f,0.128f,0.1207f,0.114f,0.1082f,0.1036f,0.1006f,0.09908f,0.09911f,0.1006f,0.1037f,0.1083f,0.1141f,0.1208f,0.1281f,0.1355f,0.1426f,0.1489f,0.1536f,0.1563f,0.1565f,0.1538f,0.1476f,0.138f,0.1249f,0.1085f,0.08946f,0.07012f,0.05206f,0.03632f,0.02361f,0.01407f,0.007577f,0.003571f,0.001399f,0.0004287f,8.072e-05f,0,0,5.687e-06f,1.095e-05f,1.358e-05f,1.419e-05f,1.357e-05f,1.204e-05f,1.013e-05f,8.106e-06f,6.126e-06f,4.324e-06f,2.861e-06f,1.669e-06f,7.153e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7.606e-05f},
 },
 {
  {0.0004447f,0.001998f,0.004628f,0.008318f,0.01305f,0.01875f,0.02541f,0.03297f,0.04133f,0.04983f,0.05815f,0.06625f,0.07414f,0.08178f,0.08918f,0.0963f,0.1031f,0.1097f,0.1159f,0.1217f,0.1272f,0.1323f,0.137f,0.1412f,0.145f,0.1484f,0.1513f,0.1537f,0.1556f,0.157f,0.1578f,0.1581f,0.1579f,0.1572f,0.1559f,0.1541f,0.1518f,0.149f,0.1457f,0.1419f,0.1377f,0.1331f,0.1281f,0.1227f,0.1169f,0.1108f,0.1043f,0.09754f,0.09048f,0.08315f,0.07555f,0.06772f,0.05963f,0.05136f,0.0429f,0.03444f,0.02672f,0.01989f,0.014f,0.009091f,0.005204f,0.002386f,0.0006322f,0,0,0,0,0,2.623e-06f,4.411e-06f,5.126e-06f,5.245e-06f,4.888e-06f,4.292e-06f,3.576e-06f,2.861e-06f,2.146e-06f,1.52e-06f,9.537e-07f,4.768e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0004599f,0.001381f,0.00277f,0.004655f,0.007016f,0.009858f,0.01318f,0.01699f,0.02129f,0.02605f,0.03131f,0.03704f,0.04318f,0.04936f,0.05553f,0.0617f,0.06786f,0.07403f,0.08017f,0.08633f,0.0925f,0.09868f,0.1048f,0.111f,0.1172f,0.1234f,0.1295f,0.1357f,0.1419f,0.148f,0.1542f,0.1557f,0.1495f,0.1433f,0.1371f,0.1309f,0.1247f,0.1185f,0.1124f,0.1062f,0.1f,0.09389f,0.08771f,0.08157f,0.07539f,0.06923f,0.06305f,0.05687f,0.05071f,0.04454f,0.03837f,0.03253f,0.02717f,0.02228f,0.01789f,0.01398f,0.01055f,0.007597f,0.005126f,0.003148f,0.001636f,0.0006112f,7.894e-05f,0,0,0,1.073e-06f,2.265e-06f,2.861e-06f,2.98e-06f,2.861e-06f,2.623e-06f,2.146e-06f,1.788e-06f,1.311e-06f,9.537e-07f,5.96e-07f,3.576e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.538e-05f},
  {0.0004905f,0.004751f,0.01322f,0.02562f,0.0415f,0.0582f,0.07408f,0.08901f,0.1029f,0.1157f,0.1272f,0.1376f,0.1466f,0.1543f,0.1608f,0.166f,0.1699f,0.1728f,0.1745f,0.1754f,0.1753f,0.1746f,0.1732f,0.1715f,0.1694f,0.1671f,0.1649f,0.1628f,0.1609f,0.1594f,0.1584f,0.1579f,0.1578f,0.1583f,0.1593f,0.1608f,0.1626f,0.1647f,0.167f,0.1692f,0.1713f,0.1731f,0.1745f,0.1753f,0.1754f,0.1747f,0.173f,0.1702f,0.1663f,0.1611f,0.1547f,0.1471f,0.1381f,0.1278f,0.1163f,0.1036f,0.0898f,0.07495f,0.05915f,0.04252f,0.02647f,0.01382f,0.005078f,0.0005285f,0,0,0,0,0,3.677e-06f,9.537e-06f,1.276e-05f,1.383e-05f,1.347e-05f,1.216e-05f,1.037e-05f,8.388e-06f,6.437e-06f,4.649e-06f,3.099e-06f,1.907e-06f,9.293e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0006286f,0.002243f,0.006064f,0.01362f,0.02659f,0.04621f,0.0688f,0.09221f,0.1155f,0.1378f,0.1582f,0.176f,0.1907f,0.202f,0.2098f,0.2142f,0.2154f,0.2138f,0.2099f,0.2043f,0.1975f,0.1902f,0.1827f,0.1757f,0.1694f,0.1642f,0.1604f,0.1581f,0.1575f,0.1581f,0.1604f,0.1643f,0.1695f,0.1758f,0.1829f,0.1904f,0.1977f,0.2045f,0.21f,0.2139f,0.2154f,0.2141f,0.2096f,0.2017f,0.1902f,0.1754f,0.1574f,0.1369f,0.1146f,0.09126f,0.06785f,0.0453f,0.02587f,0.01309f,0.005704f,0.00201f,0.0004926f,2.776e-05f,0,0,0,2.726e-06f,1.05e-05f,1.48e-05f,1.645e-05f,1.633e-05f,1.49e-05f,1.287e-05f,1.049e-05f,8.125e-06f,5.96e-06f,4.053e-06f,2.503e-06f,1.311e-06f,3.576e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0.0001073f},
 },
 {
  {0.0005387f,0.005856f,0.01502f,0.02426f,0.03343f,0.04251f,0.0515f,0.06036f,0.06909f,0.07766f,0.08605f,0.09425f,0.1023f,0.11f,0.1175f,0.1248f,0.1318f,0.1384f,0.1448f,0.1508f,0.1564f,0.1617f,0.1666f,0.171f,0.1751f,0.1787f,0.1819f,0.1845f,0.1867f,0.1883f,0.1894f,0.1899f,0.19f,0.1895f,0.1885f,0.187f,0.1849f,0.1823f,0.1793f,0.1757f,0.1717f,0.1673f,0.1625f,0.1572f,0.1516f,0.1456f,0.1393f,0.1327f,0.1257f,0.1185f,0.111f,0.1033f,0.09533f,0.08717f,0.07882f,0.07028f,0.06158f,0.05274f,0.04377f,0.03471f,0.02556f,0.01634f,0.007079f,0.0009083f,0,0,0,0,0,0,2.021e-06f,5.015e-06f,6.578e-06f,7.153e-06f,6.914e-06f,6.199e-06f,5.364e-06f,4.292e-06f,3.338e-06f,2.384e-06f,1.55e-06f,9.537e-07f,4.768e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0005684f,0.003509f,0.008898f,0.01508f,0.02125f,0.02743f,0.0336f,0.03977f,0.04594f,0.05211f,0.05828f,0.06445f,0.07061f,0.07677f,0.08293f,0.08909f,0.09525f,0.1014f,0.1076f,0.1138f,0.1199f,0.1261f,0.1323f,0.1385f,0.1446f,0.1508f,0.1569f,0.1631f,0.1693f,0.1754f,0.1816f,0.1878f,0.1858f,0.1796f,0.1734f,0.1672f,0.1611f,0.1549f,0.1487f,0.1425f,0.1363f,0.1302f,0.124f,0.1178f,0.1116f,0.1055f,0.09934f,0.09319f,0.08702f,0.08086f,0.0747f,0.06852f,0.06235f,0.05618f,0.05001f,0.04384f,0.03767f,0.0315f,0.02533f,0.01916f,0.01299f,0.006836f,0.00222f,0.0001019f,0,0,0,0,0,0,2.503e-06f,4.061e-06f,4.768e-06f,4.888e-06f,4.53e-06f,4.053e-06f,3.338e-06f,2.623e-06f,1.907e-06f,1.311e-06f,8.345e-07f,4.768e-07f,2.005e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0005329f,0.01499f,0.03339f,0.05143f,0.06896f,0.08584f,0.1019f,0.1171f,0.1313f,0.1444f,0.1562f,0.1669f,0.1762f,0.1843f,0.1911f,0.1966f,0.2009f,0.2041f,0.2061f,0.2072f,0.2074f,0.2068f,0.2056f,0.2039f,0.2019f,0.1997f,0.1974f,0.1952f,0.1933f,0.1917f,0.1905f,0.1898f,0.1897f,0.19f,0.1909f,0.1922f,0.194f,0.196f,0.1983f,0.2005f,0.2027f,0.2046f,0.2061f,0.2071f,0.2074f,0.2069f,0.2054f,0.2029f,0.1993f,0.1945f,0.1885f,0.1811f,0.1725f,0.1626f,0.1514f,0.139f,0.1254f,0.1108f,0.09523f,0.07881f,0.06165f,0.04391f,0.02573f,0.007261f,0,0,0,0,0,0,0,5.492e-06f,1.061e-05f,1.303e-05f,1.371e-05f,1.299e-05f,1.156e-05f,9.686e-06f,7.749e-06f,5.844e-06f,4.172e-06f,2.742e-06f,1.55e-06f,7.153e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0007163f,0.003629f,0.01187f,0.02421f,0.03984f,0.05845f,0.07946f,0.1021f,0.1256f,0.1488f,0.171f,0.1912f,0.2089f,0.2234f,0.2345f,0.2421f,0.2462f,0.2472f,0.2455f,0.2415f,0.2359f,0.229f,0.2217f,0.2142f,0.2072f,0.201f,0.1959f,0.1921f,0.19f,0.1894f,0.1902f,0.1926f,0.1966f,0.2019f,0.2082f,0.2153f,0.2228f,0.2301f,0.2368f,0.2422f,0.2459f,0.2473f,0.2458f,0.2411f,0.233f,0.2213f,0.2063f,0.1882f,0.1675f,0.1451f,0.1217f,0.0983f,0.07583f,0.05514f,0.03697f,0.02185f,0.01007f,0.002747f,0.0004029f,0,0,0,0,0,7.304e-06f,1.292e-05f,1.562e-05f,1.621e-05f,1.526e-05f,1.347e-05f,1.132e-05f,8.941e-06f,6.773e-06f,4.768e-06f,3.099e-06f,1.726e-06f,7.153e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6.048e-05f},
 },
 {
  {0.0005076f,0.009126f,0.01842f,0.02766f,0.03685f,0.04595f,0.05495f,0.06384f,0.07259f,0.08119f,0.08962f,0.09786f,0.1059f,0.1137f,0.1213f,0.1286f,0.1356f,0.1423f,0.1488f,0.1548f,0.1605f,0.1659f,0.1709f,0.1754f,0.1796f,0.1833f,0.1865f,0.1893f,0.1915f,0.1933f,0.1945f,0.1951f,0.1953f,0.1949f,0.194f,0.1926f,0.1906f,0.1881f,0.1851f,0.1817f,0.1778f,0.1734f,0.1687f,0.1635f,0.158f,0.1521f,0.1458f,0.1392f,0.1323f,0.1252f,0.1177f,0.1101f,0.1022f,0.09404f,0.08572f,0.07721f,0.06855f,0.05973f,0.0508f,0.04175f,0.03261f,0.02341f,0.01415f,0.004867f,0,0,0,0,0,0,0,3.346e-06f,5.982e-06f,7.272e-06f,7.51e-06f,7.153e-06f,6.318e-06f,5.245e-06f,4.172e-06f,3.219e-06f,2.254e-06f,1.431e-06f,8.345e-07f,3.576e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0005651f,0.006112f,0.01229f,0.01847f,0.02464f,0.03082f,0.03699f,0.04316f,0.04933f,0.05549f,0.06166f,0.06783f,0.074f,0.08016f,0.08633f,0.09249f,0.09866f,0.1048f,0.111f,0.1172f,0.1233f,0.1295f,0.1357f,0.1418f,0.148f,0.1541f,0.1603f,0.1665f,0.1726f,0.1788f,0.185f,0.1911f,0.1929f,0.1867f,0.1805f,0.1743f,0.1681f,0.162f,0.1558f,0.1496f,0.1434f,0.1372f,0.1311f,0.1249f,0.1187f,0.1125f,0.1064f,0.1002f,0.09408f,0.08793f,0.08176f,0.0756f,0.06943f,0.06325f,0.05708f,0.05091f,0.04474f,0.03858f,0.03241f,0.02624f,0.02007f,0.0139f,0.00773f,0.001622f,0,0,0,0,0,0,1.138e-07f,2.75e-06f,4.292e-06f,5.007e-06f,5.007e-06f,4.649e-06f,4.053e-06f,3.338e-06f,2.623e-06f,1.91e-06f,1.311e-06f,8.345e-07f,4.768e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0004964f,0.01839f,0.03681f,0.05489f,0.07248f,0.08942f,0.1056f,0.1209f,0.1351f,0.1483f,0.1603f,0.1711f,0.1806f,0.1888f,0.1957f,0.2014f,0.2058f,0.209f,0.2112f,0.2124f,0.2127f,0.2122f,0.211f,0.2093f,0.2073f,0.2051f,0.2029f,0.2007f,0.1987f,0.197f,0.1958f,0.1951f,0.195f,0.1952f,0.196f,0.1973f,0.1991f,0.2011f,0.2033f,0.2056f,0.2078f,0.2097f,0.2113f,0.2123f,0.2127f,0.2122f,0.2109f,0.2085f,0.205f,0.2003f,0.1944f,0.1872f,0.1787f,0.1689f,0.1578f,0.1455f,0.132f,0.1175f,0.102f,0.08567f,0.06858f,0.0509f,0.03276f,0.01432f,0,0,0,0,0,0,0,4.538e-06f,1.123e-05f,1.47e-05f,1.585e-05f,1.538e-05f,1.387e-05f,1.18e-05f,9.537e-06f,7.274e-06f,5.245e-06f,3.552e-06f,2.108e-06f,1.021e-06f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0007441f,0.004623f,0.01187f,0.02238f,0.03626f,0.05332f,0.07313f,0.095f,0.1181f,0.1416f,0.1645f,0.1859f,0.205f,0.2212f,0.2342f,0.2437f,0.2497f,0.2523f,0.2519f,0.249f,0.2441f,0.2378f,0.2307f,0.2233f,0.216f,0.2093f,0.2036f,0.1991f,0.1961f,0.1947f,0.1948f,0.1963f,0.1995f,0.2041f,0.2099f,0.2167f,0.224f,0.2315f,0.2386f,0.2448f,0.2495f,0.2521f,0.2522f,0.2492f,0.2429f,0.2331f,0.2198f,0.2033f,0.184f,0.1625f,0.1395f,0.116f,0.09297f,0.07123f,0.05163f,0.03482f,0.02123f,0.011f,0.004033f,0.0004971f,0,0,0,0,0,7.914e-06f,1.323e-05f,1.574e-05f,1.609e-05f,1.514e-05f,1.335e-05f,1.109e-05f,8.8e-06f,6.557e-06f,4.6e-06f,2.98e-06f,1.669e-06f,7.153e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.087e-05f},
 },
},
{
 {
  {0.0002663f,0.0009934f,0.002177f,0.003741f,0.00576f,0.00816f,0.01093f,0.01405f,0.01752f,0.02125f,0.02529f,0.02955f,0.034f,0.03862f,0.04336f,0.04818f,0.05305f,0.05789f,0.06269f,0.06737f,0.07193f,0.07627f,0.0804f,0.0842f,0.08769f,0.09082f,0.09352f,0.0958f,0.09755f,0.09881f,0.09952f,0.09967f,0.09938f,0.09854f,0.09714f,0.09523f,0.09283f,0.09f,0.08675f,0.08313f,0.07922f,0.07502f,0.0706f,0.06601f,0.06125f,0.05645f,0.05158f,0.04674f,0.04193f,0.03722f,0.03266f,0.02824f,0.02406f,0.02011f,0.01642f,0.01308f,0.01005f,0.007389f,0.00511f,0.003239f,0.001769f,0.0007415f,0.0001384f,0,0,0,0,1.192e-06f,2.027e-06f,2.384e-06f,2.503e-06f,2.265e-06f,2.027e-06f,1.669e-06f,1.311e-06f,1.016e-06f,7.153e-07f,4.768e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0002663f,0.0007228f,0.00134f,0.002181f,0.003195f,0.004411f,0.005818f,0.007445f,0.009235f,0.01122f,0.01342f,0.01578f,0.01837f,0.02113f,0.0241f,0.02726f,0.03061f,0.03415f,0.03788f,0.04184f,0.04594f,0.05026f,0.05477f,0.05949f,0.06441f,0.06949f,0.07478f,0.08026f,0.08596f,0.09181f,0.09788f,0.09499f,0.08898f,0.08319f,0.07758f,0.0722f,0.06698f,0.06195f,0.05714f,0.05252f,0.04811f,0.04389f,0.03986f,0.03602f,0.03237f,0.02891f,0.02564f,0.02259f,0.01972f,0.01706f,0.01457f,0.01229f,0.01019f,0.008328f,0.006618f,0.005098f,0.003781f,0.002664f,0.001735f,0.001016f,0.0004861f,0.0001462f,0,0,0,0,5.96e-07f,9.537e-07f,1.073e-06f,1.073e-06f,1.073e-06f,9.537e-07f,7.153e-07f,5.96e-07f,4.768e-07f,3.576e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.803e-05f},
  {0.0003424f,0.002401f,0.006104f,0.01137f,0.018f,0.02579f,0.03448f,0.0438f,0.05343f,0.06314f,0.07257f,0.08152f,0.08976f,0.0971f,0.1034f,0.1086f,0.1126f,0.1155f,0.1172f,0.1179f,0.1178f,0.1168f,0.1152f,0.1133f,0.111f,0.1086f,0.1062f,0.1041f,0.1022f,0.1008f,0.0998f,0.09937f,0.09945f,0.1f,0.1011f,0.1027f,0.1047f,0.1069f,0.1093f,0.1116f,0.1139f,0.1158f,0.1172f,0.1179f,0.1179f,0.1168f,0.1148f,0.1116f,0.1072f,0.1017f,0.09506f,0.08741f,0.07894f,0.06979f,0.06026f,0.05054f,0.04094f,0.03179f,0.02334f,0.01585f,0.009607f,0.00478f,0.001559f,5.182e-05f,0,0,0,0,8.67e-08f,4.053e-06f,6.318e-06f,7.391e-06f,7.489e-06f,6.914e-06f,6.08e-06f,5.007e-06f,3.934e-06f,2.891e-06f,2.027e-06f,1.311e-06f,7.153e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0004946f,0.001564f,0.003821f,0.007976f,0.01464f,0.02432f,0.03722f,0.05309f,0.07126f,0.09064f,0.1099f,0.1278f,0.143f,0.1546f,0.1621f,0.1655f,0.165f,0.1613f,0.1551f,0.1472f,0.1386f,0.1299f,0.1216f,0.1142f,0.1081f,0.1035f,0.1004f,0.09906f,0.09916f,0.1008f,0.104f,0.1089f,0.1151f,0.1226f,0.1309f,0.1396f,0.1482f,0.1559f,0.1618f,0.1652f,0.1653f,0.1614f,0.1534f,0.1413f,0.1258f,0.1077f,0.0883f,0.06899f,0.05104f,0.03549f,0.02293f,0.01361f,0.007272f,0.003416f,0.001315f,0.0003872f,3.939e-05f,0,0,3.779e-06f,9.418e-06f,1.252e-05f,1.347e-05f,1.311e-05f,1.189e-05f,1.013e-05f,8.166e-06f,6.245e-06f,4.53e-06f,2.999e-06f,1.788e-06f,8.345e-07f,2.167e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0.0001141f},
 },
 {
  {0.0007205f,0.002535f,0.005425f,0.009361f,0.01432f,0.02027f,0.02714f,0.0349f,0.04348f,0.05279f,0.06278f,0.07335f,0.08442f,0.09588f,0.1077f,0.1196f,0.1317f,0.1437f,0.1556f,0.1672f,0.1785f,0.1893f,0.1995f,0.209f,0.2177f,0.2255f,0.2322f,0.2378f,0.2422f,0.2453f,0.2471f,0.2474f,0.2467f,0.2446f,0.2411f,0.2364f,0.2304f,0.2234f,0.2153f,0.2064f,0.1967f,0.1863f,0.1753f,0.1639f,0.1522f,0.1402f,0.1281f,0.116f,0.1041f,0.09242f,0.08105f,0.07013f,0.05972f,0.04992f,0.04082f,0.03249f,0.02499f,0.01839f,0.01273f,0.008068f,0.004441f,0.001872f,0.0003808f,0,0,0,0,3.219e-06f,5.126e-06f,5.96e-06f,6.08e-06f,5.603e-06f,4.888e-06f,4.053e-06f,3.219e-06f,2.384e-06f,1.669e-06f,1.073e-06f,5.96e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0007359f,0.001826f,0.003395f,0.005441f,0.007982f,0.01099f,0.0145f,0.01848f,0.02294f,0.02788f,0.03332f,0.03923f,0.04561f,0.05248f,0.05983f,0.06768f,0.07599f,0.08479f,0.09407f,0.1038f,0.1141f,0.1248f,0.136f,0.1477f,0.1599f,0.1725f,0.1856f,0.1993f,0.2134f,0.228f,0.243f,0.2359f,0.221f,0.2066f,0.1927f,0.1793f,0.1663f,0.1539f,0.1419f,0.1304f,0.1194f,0.1089f,0.0989f,0.08937f,0.08033f,0.07177f,0.0637f,0.0561f,0.04899f,0.04237f,0.03622f,0.03055f,0.02537f,0.02066f,0.01645f,0.0127f,0.009444f,0.006665f,0.004369f,0.002559f,0.001225f,0.0003709f,6.795e-06f,0,0,2.384e-07f,1.55e-06f,2.265e-06f,2.623e-06f,2.623e-06f,2.384e-06f,2.146e-06f,1.669e-06f,1.311e-06f,9.537e-07f,7.153e-07f,4.768e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0.0001073f},
  {0.0008279f,0.005688f,0.01472f,0.02764f,0.04399f,0.06323f,0.08472f,0.1078f,0.1317f,0.1557f,0.1792f,0.2015f,0.222f,0.2404f,0.256f,0.2686f,0.2781f,0.2848f,0.2888f,0.2905f,0.2901f,0.288f,0.2844f,0.2798f,0.2745f,0.2689f,0.2633f,0.258f,0.2535f,0.2499f,0.2475f,0.2464f,0.2466f,0.248f,0.2507f,0.2545f,0.2592f,0.2646f,0.2702f,0.2757f,0.2809f,0.2853f,0.2886f,0.2904f,0.2903f,0.2881f,0.2835f,0.2761f,0.2659f,0.2527f,0.2363f,0.2175f,0.1966f,0.174f,0.1504f,0.1264f,0.1026f,0.07982f,0.05877f,0.04011f,0.02445f,0.01235f,0.004178f,0.0002493f,0,0,0,0,4.703e-06f,1.214e-05f,1.609e-05f,1.74e-05f,1.693e-05f,1.534e-05f,1.306e-05f,1.061e-05f,8.106e-06f,5.871e-06f,3.934e-06f,2.384e-06f,1.181e-06f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2.98e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.00115f,0.003563f,0.008815f,0.01854f,0.03439f,0.05766f,0.08888f,0.1276f,0.1722f,0.2201f,0.2678f,0.3091f,0.3422f,0.3667f,0.3824f,0.3897f,0.3895f,0.3828f,0.3711f,0.3556f,0.3379f,0.3192f,0.3009f,0.2839f,0.2693f,0.2578f,0.2499f,0.246f,0.2459f,0.2494f,0.257f,0.2682f,0.2825f,0.2992f,0.3175f,0.3361f,0.354f,0.3697f,0.3818f,0.389f,0.3899f,0.3833f,0.3683f,0.3447f,0.3122f,0.2716f,0.2242f,0.1761f,0.131f,0.09167f,0.05973f,0.03577f,0.01934f,0.009184f,0.003659f,0.001112f,0.0001833f,0,0,0,1.102e-05f,2.263e-05f,2.849e-05f,3.016e-05f,2.885e-05f,2.582e-05f,2.176e-05f,1.745e-05f,1.326e-05f,9.436e-06f,6.204e-06f,3.576e-06f,1.669e-06f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,8.128e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.064e-05f,0.0002366f},
 },
 {
  {0.001297f,0.007967f,0.02026f,0.03807f,0.06041f,0.08308f,0.1055f,0.1276f,0.1493f,0.1706f,0.1915f,0.2119f,0.2318f,0.2511f,0.2697f,0.2876f,0.3049f,0.3213f,0.337f,0.3518f,0.3657f,0.3787f,0.3907f,0.4016f,0.4115f,0.4202f,0.4278f,0.4342f,0.4393f,0.4431f,0.4455f,0.4465f,0.4464f,0.4449f,0.4421f,0.4379f,0.4324f,0.4256f,0.4177f,0.4086f,0.3984f,0.3871f,0.3747f,0.3614f,0.3471f,0.3319f,0.3159f,0.2991f,0.2816f,0.2633f,0.2444f,0.2249f,0.2048f,0.1843f,0.1633f,0.1418f,0.12f,0.09781f,0.07535f,0.05265f,0.03138f,0.0154f,0.004976f,0.000195f,0,0,0,0,1.485e-06f,1.224e-05f,1.824e-05f,2.086e-05f,2.098e-05f,1.931e-05f,1.681e-05f,1.383e-05f,1.085e-05f,7.987e-06f,5.484e-06f,3.457e-06f,1.788e-06f,5.96e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.03e-07f,8.941e-08f,7.586e-08f,6.231e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.001288f,0.005073f,0.01136f,0.02015f,0.03143f,0.04522f,0.06062f,0.07606f,0.09149f,0.1069f,0.1223f,0.1378f,0.1532f,0.1686f,0.184f,0.1994f,0.2148f,0.2302f,0.2457f,0.2611f,0.2765f,0.2919f,0.3073f,0.3227f,0.3381f,0.3535f,0.369f,0.3844f,0.3998f,0.4152f,0.4307f,0.4459f,0.4308f,0.4153f,0.3999f,0.3844f,0.369f,0.3535f,0.338f,0.3226f,0.3072f,0.2917f,0.2763f,0.2608f,0.2453f,0.2299f,0.2145f,0.1991f,0.1837f,0.1683f,0.1529f,0.1374f,0.122f,0.1066f,0.0912f,0.07578f,0.06036f,0.04497f,0.03121f,0.01996f,0.0112f,0.004947f,0.001194f,0,0,0,0,0,4.974e-06f,8.702e-06f,1.048e-05f,1.073e-05f,1.013e-05f,8.941e-06f,7.51e-06f,5.96e-06f,4.454e-06f,3.099e-06f,2.027e-06f,1.076e-06f,4.768e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.001445f,0.02081f,0.0612f,0.1061f,0.1498f,0.1917f,0.2317f,0.2693f,0.3043f,0.3366f,0.3658f,0.392f,0.415f,0.4348f,0.4513f,0.4647f,0.4751f,0.4826f,0.4873f,0.4896f,0.4898f,0.4881f,0.485f,0.4806f,0.4755f,0.4699f,0.4643f,0.4589f,0.4541f,0.4502f,0.4475f,0.4461f,0.4459f,0.4469f,0.4493f,0.4528f,0.4573f,0.4625f,0.4681f,0.4737f,0.479f,0.4837f,0.4873f,0.4895f,0.49f,0.4884f,0.4844f,0.4778f,0.4684f,0.4559f,0.4403f,0.4215f,0.3995f,0.3743f,0.3459f,0.3145f,0.2802f,0.2433f,0.204f,0.1626f,0.1195f,0.07491f,0.031f,0.004696f,0,0,0,0,0,0,0,1.098e-05f,2.243e-05f,2.817e-05f,2.98e-05f,2.849e-05f,2.551e-05f,2.149e-05f,1.718e-05f,1.311e-05f,9.298e-06f,6.174e-06f,3.576e-06f,1.617e-06f,1.734e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,8.128e-09f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.001767f,0.007147f,0.02126f,0.05117f,0.09427f,0.1441f,0.1991f,0.257f,0.3157f,0.3727f,0.4259f,0.4734f,0.5136f,0.5455f,0.5686f,0.583f,0.5891f,0.5878f,0.5803f,0.5678f,0.5519f,0.5339f,0.5152f,0.497f,0.4804f,0.4663f,0.4553f,0.448f,0.4449f,0.4453f,0.4494f,0.4576f,0.4694f,0.4842f,0.5012f,0.5195f,0.5381f,0.5556f,0.5708f,0.5823f,0.5885f,0.5883f,0.5805f,0.5643f,0.5394f,0.5057f,0.4639f,0.4152f,0.3611f,0.3036f,0.2449f,0.1874f,0.1333f,0.08472f,0.04325f,0.01705f,0.005205f,0.0009813f,0,0,0,0,1.671e-05f,3.64e-05f,4.652e-05f,4.959e-05f,4.768e-05f,4.28e-05f,3.627e-05f,2.911e-05f,2.218e-05f,1.585e-05f,1.059e-05f,6.164e-06f,2.861e-06f,4.768e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.626e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.18e-05f,0.000233f},
 },
 {
  {0.001424f,0.01755f,0.04076f,0.06386f,0.08679f,0.1095f,0.132f,0.1542f,0.176f,0.1974f,0.2184f,0.239f,0.259f,0.2784f,0.2972f,0.3154f,0.3328f,0.3495f,0.3654f,0.3804f,0.3946f,0.4079f,0.4202f,0.4315f,0.4417f,0.4508f,0.4587f,0.4654f,0.4709f,0.475f,0.4778f,0.4792f,0.4793f,0.4783f,0.4758f,0.472f,0.4668f,0.4604f,0.4528f,0.444f,0.4341f,0.4231f,0.411f,0.398f,0.3839f,0.369f,0.3532f,0.3366f,0.3193f,0.3012f,0.2825f,0.2632f,0.2433f,0.2228f,0.2019f,0.1806f,0.1589f,0.1368f,0.1144f,0.09174f,0.06888f,0.04585f,0.0227f,0.003362f,0,0,0,0,0,0,4.286e-06f,1.348e-05f,1.85e-05f,2.03e-05f,1.991e-05f,1.818e-05f,1.562e-05f,1.267e-05f,9.775e-06f,7.153e-06f,4.768e-06f,2.956e-06f,1.431e-06f,3.576e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7.586e-08f,6.231e-08f,4.877e-08f,3.522e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.001416f,0.01016f,0.02514f,0.04059f,0.05603f,0.07147f,0.0869f,0.1023f,0.1178f,0.1332f,0.1486f,0.164f,0.1794f,0.1948f,0.2102f,0.2257f,0.2411f,0.2565f,0.2719f,0.2874f,0.3028f,0.3182f,0.3336f,0.349f,0.3644f,0.3798f,0.3952f,0.4107f,0.4261f,0.4415f,0.457f,0.4725f,0.4701f,0.4546f,0.4392f,0.4237f,0.4082f,0.3928f,0.3773f,0.3619f,0.3464f,0.3309f,0.3155f,0.3f,0.2845f,0.2691f,0.2536f,0.2382f,0.2227f,0.2073f,0.1919f,0.1766f,0.1612f,0.1457f,0.1303f,0.1149f,0.09949f,0.08407f,0.06865f,0.05323f,0.03781f,0.02239f,0.007992f,0.0006007f,0,0,0,0,0,0,7.266e-06f,1.156e-05f,1.347e-05f,1.371e-05f,1.276e-05f,1.114e-05f,9.222e-06f,7.272e-06f,5.381e-06f,3.815e-06f,2.384e-06f,1.311e-06f,4.768e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.001405f,0.04069f,0.08669f,0.1318f,0.1757f,0.2179f,0.2582f,0.2962f,0.3316f,0.3643f,0.3941f,0.4208f,0.4443f,0.4646f,0.4817f,0.4956f,0.5064f,0.5143f,0.5194f,0.522f,0.5223f,0.5208f,0.5177f,0.5135f,0.5084f,0.5028f,0.4971f,0.4917f,0.4868f,0.4829f,0.4801f,0.4785f,0.4783f,0.4792f,0.4814f,0.4849f,0.4893f,0.4944f,0.5f,0.5056f,0.5109f,0.5156f,0.5192f,0.5216f,0.5223f,0.521f,0.5173f,0.5111f,0.5021f,0.4901f,0.475f,0.4568f,0.4354f,0.4107f,0.3829f,0.3521f,0.3183f,0.2819f,0.243f,0.202f,0.1591f,0.1148f,0.06935f,0.02319f,0,0,0,0,0,0,0,9.203e-06f,2.365e-05f,3.127e-05f,3.386e-05f,3.29e-05f,2.973e-05f,2.53e-05f,2.052e-05f,1.574e-05f,1.132e-05f,7.605e-06f,4.53e-06f,2.213e-06f,4.768e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,5.419e-09f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.001819f,0.009769f,0.03069f,0.06051f,0.09864f,0.1443f,0.1962f,0.2525f,0.311f,0.3693f,0.4251f,0.4765f,0.5214f,0.5587f,0.5875f,0.6074f,0.6188f,0.6221f,0.6185f,0.609f,0.5952f,0.5784f,0.56f,0.5413f,0.5236f,0.5077f,0.4945f,0.4848f,0.4789f,0.4773f,0.4788f,0.4844f,0.494f,0.507f,0.5226f,0.5402f,0.5587f,0.577f,0.5939f,0.608f,0.6177f,0.6219f,0.619f,0.6083f,0.589f,0.5609f,0.5242f,0.4798f,0.4289f,0.3733f,0.3151f,0.2566f,0.2001f,0.1478f,0.1016f,0.06288f,0.03243f,0.01066f,0.00186f,1.022e-05f,0,0,0,1.176e-05f,3.07e-05f,4.074e-05f,4.423e-05f,4.308e-05f,3.898e-05f,3.328e-05f,2.695e-05f,2.062e-05f,1.5e-05f,1.001e-05f,6.031e-06f,2.918e-06f,6.394e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7.857e-08f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,2.98e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,9.537e-07f,0.0001353f},
 },
},
{
 {
  {0.0002663f,0.0009934f,0.002177f,0.003741f,0.00576f,0.00816f,0.01093f,0.01405f,0.01752f,0.02125f,0.02529f,0.02955f,0.034f,0.03862f,0.04336f,0.04818f,0.05305f,0.05789f,0.06269f,0.06737f,0.07193f,0.07627f,0.0804f,0.0842f,0.08769f,0.09082f,0.09352f,0.0958f,0.09755f,0.09881f,0.09952f,0.09967f,0.09938f,0.09854f,0.09714f,0.09523f,0.09283f,0.09f,0.08675f,0.08313f,0.07922f,0.07502f,0.0706f,0.06601f,0.06125f,0.05645f,0.05158f,0.04674f,0.04193f,0.03722f,0.03266f,0.02824f,0.02406f,0.02011f,0.01642f,0.01308f,0.01005f,0.007389f,0.00511f,0.003239f,0.001769f,0.0007415f,0.0001384f,0,0,0,0,1.192e-06f,2.027e-06f,2.384e-06f,2.503e-06f,2.265e-06f,2.027e-06f,1.669e-06f,1.311e-06f,1.016e-06f,7.153e-07f,4.768e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0002663f,0.0007228f,0.00134f,0.002181f,0.003195f,0.004411f,0.005818f,0.007445f,0.009235f,0.01122f,0.01342f,0.01578f,0.01837f,0.02113f,0.0241f,0.02726f,0.03061f,0.03415f,0.03788f,0.04184f,0.04594f,0.05026f,0.05477f,0.05949f,0.06441f,0.06949f,0.07478f,0.08026f,0.08596f,0.09181f,0.09788f,0.09499f,0.08898f,0.08319f,0.07758f,0.0722f,0.06698f,0.06195f,0.05714f,0.05252f,0.04811f,0.04389f,0.03986f,0.03602f,0.03237f,0.02891f,0.02564f,0.02259f,0.01972f,0.01706f,0.01457f,0.01229f,0.01019f,0.008328f,0.006618f,0.005098f,0.003781f,0.002664f,0.001735f,0.001016f,0.0004861f,0.0001462f,0,0,0,0,5.96e-07f,9.537e-07f,1.073e-06f,1.073e-06f,1.073e-06f,9.537e-07f,7.153e-07f,5.96e-07f,4.768e-07f,3.576e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.803e-05f},
  {0.0003424f,0.002401f,0.006104f,0.01137f,0.018f,0.02579f,0.03448f,0.0438f,0.05343f,0.06314f,0.07257f,0.08152f,0.08976f,0.0971f,0.1034f,0.1086f,0.1126f,0.1155f,0.1172f,0.1179f,0.1178f,0.1168f,0.1152f,0.1133f,0.111f,0.1086f,0.1062f,0.1041f,0.1022f,0.1008f,0.0998f,0.09937f,0.09945f,0.1f,0.1011f,0.1027f,0.1047f,0.1069f,0.1093f,0.1116f,0.1139f,0.1158f,0.1172f,0.1179f,0.1179f,0.1168f,0.1148f,0.1116f,0.1072f,0.1017f,0.09506f,0.08741f,0.07894f,0.06979f,0.06026f,0.05054f,0.04094f,0.03179f,0.02334f,0.01585f,0.009607f,0.00478f,0.001559f,5.182e-05f,0,0,0,0,8.67e-08f,4.053e-06f,6.318e-06f,7.391e-06f,7.489e-06f,6.914e-06f,6.08e-06f,5.007e-06f,3.934e-06f,2.891e-06f,2.027e-06f,1.311e-06f,7.153e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0004946f,0.001564f,0.003821f,0.007976f,0.01464f,0.02432f,0.03722f,0.05309f,0.07126f,0.09064f,0.1099f,0.1278f,0.143f,0.1546f,0.1621f,0.1655f,0.165f,0.1613f,0.1551f,0.1472f,0.1386f,0.1299f,0.1216f,0.1142f,0.1081f,0.1035f,0.1004f,0.09906f,0.09916f,0.1008f,0.104f,0.1089f,0.1151f,0.1226f,0.1309f,0.1396f,0.1482f,0.1559f,0.1618f,0.1652f,0.1653f,0.1614f,0.1534f,0.1413f,0.1258f,0.1077f,0.0883f,0.06899f,0.05104f,0.03549f,0.02293f,0.01361f,0.007272f,0.003416f,0.001315f,0.0003872f,3.939e-05f,0,0,3.779e-06f,9.418e-06f,1.252e-05f,1.347e-05f,1.311e-05f,1.189e-05f,1.013e-05f,8.166e-06f,6.245e-06f,4.53e-06f,2.999e-06f,1.788e-06f,8.345e-07f,2.167e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0.0001141f},
 },
 {
  {0.0007205f,0.002535f,0.005425f,0.009361f,0.01432f,0.02027f,0.02714f,0.0349f,0.04348f,0.05279f,0.06278f,0.07335f,0.08442f,0.09588f,0.1077f,0.1196f,0.1317f,0.1437f,0.1556f,0.1672f,0.1785f,0.1893f,0.1995f,0.209f,0.2177f,0.2255f,0.2322f,0.2378f,0.2422f,0.2453f,0.2471f,0.2474f,0.2467f,0.2446f,0.2411f,0.2364f,0.2304f,0.2234f,0.2153f,0.2064f,0.1967f,0.1863f,0.1753f,0.1639f,0.1522f,0.1402f,0.1281f,0.116f,0.1041f,0.09242f,0.08105f,0.07013f,0.05972f,0.04992f,0.04082f,0.03249f,0.02499f,0.01839f,0.01273f,0.008068f,0.004441f,0.001872f,0.0003808f,0,0,0,0,3.219e-06f,5.126e-06f,5.96e-06f,6.08e-06f,5.603e-06f,4.888e-06f,4.053e-06f,3.219e-06f,2.384e-06f,1.669e-06f,1.073e-06f,5.96e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0007359f,0.001826f,0.003395f,0.005441f,0.007982f,0.01099f,0.0145f,0.01848f,0.02294f,0.02788f,0.03332f,0.03923f,0.04561f,0.05248f,0.05983f,0.06768f,0.07599f,0.08479f,0.09407f,0.1038f,0.1141f,0.1248f,0.136f,0.1477f,0.1599f,0.1725f,0.1856f,0.1993f,0.2134f,0.228f,0.243f,0.2359f,0.221f,0.2066f,0.1927f,0.1793f,0.1663f,0.1539f,0.1419f,0.1304f,0.1194f,0.1089f,0.0989f,0.08937f,0.08033f,0.07177f,0.0637f,0.0561f,0.04899f,0.04237f,0.03622f,0.03055f,0.02537f,0.02066f,0.01645f,0.0127f,0.009444f,0.006665f,0.004369f,0.002559f,0.001225f,0.0003709f,6.795e-06f,0,0,2.384e-07f,1.55e-06f,2.265e-06f,2.623e-06f,2.623e-06f,2.384e-06f,2.146e-06f,1.669e-06f,1.311e-06f,9.537e-07f,7.153e-07f,4.768e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0.0001073f},
  {0.0008739f,0.005826f,0.01495f,0.02794f,0.04435f,0.06363f,0.08516f,0.1083f,0.1322f,0.1562f,0.1797f,0.2019f,0.2224f,0.2407f,0.2564f,0.2693f,0.2793f,0.2864f,0.2908f,0.2926f,0.2921f,0.2898f,0.2859f,0.281f,0.2753f,0.2694f,0.2636f,0.2582f,0.2535f,0.2499f,0.2474f,0.2464f,0.2466f,0.248f,0.2507f,0.2546f,0.2595f,0.265f,0.2709f,0.2767f,0.2822f,0.2869f,0.2904f,0.2923f,0.2922f,0.2898f,0.2847f,0.2768f,0.266f,0.2524f,0.236f,0.2171f,0.1962f,0.1736f,0.1499f,0.1259f,0.1021f,0.07939f,0.05837f,0.03977f,0.02418f,0.01214f,0.004056f,0.0002186f,0,0,0,0,3.988e-06f,1.154e-05f,1.561e-05f,1.705e-05f,1.669e-05f,1.514e-05f,1.295e-05f,1.049e-05f,8.106e-06f,5.871e-06f,3.934e-06f,2.384e-06f,1.192e-06f,3.332e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.001211f,0.003703f,0.00911f,0.01905f,0.03517f,0.05875f,0.09029f,0.1293f,0.1741f,0.2221f,0.2701f,0.3146f,0.3528f,0.3822f,0.4015f,0.4105f,0.4098f,0.401f,0.3859f,0.3667f,0.3454f,0.3237f,0.3031f,0.2847f,0.2693f,0.2575f,0.2496f,0.2459f,0.2459f,0.2496f,0.2574f,0.2692f,0.2844f,0.3028f,0.3233f,0.345f,0.3664f,0.3856f,0.4008f,0.4097f,0.4104f,0.4016f,0.3824f,0.353f,0.3149f,0.2703f,0.2222f,0.1742f,0.1293f,0.09023f,0.05861f,0.03498f,0.01882f,0.008878f,0.003508f,0.001052f,0.0001648f,0,0,0,1.257e-05f,2.383e-05f,2.933e-05f,3.064e-05f,2.921e-05f,2.594e-05f,2.182e-05f,1.74e-05f,1.315e-05f,9.317e-06f,6.085e-06f,3.457e-06f,1.55e-06f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,8.128e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.064e-05f,0.0002519f},
 },
 {
  {0.00238f,0.0104f,0.02402f,0.04313f,0.06759f,0.09717f,0.1317f,0.1708f,0.2135f,0.256f,0.2976f,0.3381f,0.3775f,0.4158f,0.4528f,0.4884f,0.5225f,0.5551f,0.586f,0.6152f,0.6426f,0.668f,0.6914f,0.7128f,0.732f,0.7489f,0.7635f,0.7756f,0.7851f,0.792f,0.7962f,0.7975f,0.7967f,0.7931f,0.7868f,0.7778f,0.7662f,0.7522f,0.7358f,0.717f,0.696f,0.6728f,0.6477f,0.6205f,0.5916f,0.5609f,0.5285f,0.4945f,0.4591f,0.4224f,0.3843f,0.3451f,0.3048f,0.2635f,0.2212f,0.1783f,0.1384f,0.103f,0.0725f,0.0471f,0.02699f,0.01236f,0.003296f,0,0,0,0,2.604e-06f,1.725e-05f,2.561e-05f,2.908e-05f,2.909e-05f,2.682e-05f,2.325e-05f,1.914e-05f,1.49e-05f,1.101e-05f,7.54e-06f,4.768e-06f,2.503e-06f,8.345e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.084e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,6.231e-08f,4.877e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002359f,0.007046f,0.01423f,0.02391f,0.0361f,0.05078f,0.06795f,0.08763f,0.1098f,0.1345f,0.1616f,0.1913f,0.2221f,0.253f,0.2839f,0.3147f,0.3455f,0.3763f,0.4072f,0.438f,0.4688f,0.4997f,0.5305f,0.5613f,0.5921f,0.6229f,0.6537f,0.6845f,0.7154f,0.7462f,0.7771f,0.7859f,0.755f,0.7241f,0.6931f,0.6621f,0.6312f,0.6003f,0.5694f,0.5384f,0.5076f,0.4767f,0.4459f,0.4151f,0.3843f,0.3536f,0.3228f,0.2919f,0.2611f,0.2303f,0.1994f,0.1692f,0.1414f,0.116f,0.09318f,0.07284f,0.055f,0.03966f,0.02682f,0.01648f,0.008634f,0.003289f,0.000443f,0,0,0,0,7.06e-06f,1.24e-05f,1.5e-05f,1.55e-05f,1.465e-05f,1.287e-05f,1.081e-05f,8.583e-06f,6.437e-06f,4.53e-06f,2.891e-06f,1.669e-06f,7.153e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0.0001248f},
  {0.002575f,0.02463f,0.06851f,0.1327f,0.2144f,0.2978f,0.3772f,0.4519f,0.5214f,0.5852f,0.643f,0.6946f,0.7398f,0.7785f,0.8108f,0.8369f,0.8569f,0.8711f,0.8801f,0.8841f,0.884f,0.8802f,0.8735f,0.8646f,0.8542f,0.8431f,0.8319f,0.8212f,0.8119f,0.8044f,0.7991f,0.7966f,0.7965f,0.7988f,0.8038f,0.8111f,0.8203f,0.8308f,0.842f,0.8532f,0.8638f,0.8729f,0.8799f,0.8839f,0.8844f,0.8806f,0.8721f,0.8582f,0.8386f,0.813f,0.7811f,0.7427f,0.6978f,0.6465f,0.589f,0.5254f,0.4562f,0.3818f,0.3027f,0.2195f,0.1371f,0.07158f,0.02627f,0.002727f,0,0,0,0,0,0,2.703e-05f,5.14e-05f,6.334e-05f,6.64e-05f,6.313e-05f,5.614e-05f,4.717e-05f,3.761e-05f,2.84e-05f,2.015e-05f,1.322e-05f,7.605e-06f,3.3e-06f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,2.086e-07f,2.384e-07f,2.384e-07f,1.68e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002963f,0.01064f,0.02924f,0.0665f,0.1311f,0.2291f,0.3416f,0.4585f,0.5753f,0.6872f,0.7901f,0.8804f,0.9554f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9963f,0.9596f,0.9224f,0.887f,0.8554f,0.8292f,0.8097f,0.7979f,0.7944f,0.7972f,0.8082f,0.827f,0.8527f,0.8839f,0.9191f,0.9562f,0.9931f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9622f,0.8893f,0.8009f,0.6994f,0.5885f,0.4722f,0.3551f,0.242f,0.1407f,0.07206f,0.03193f,0.01158f,0.003048f,0.0003523f,0,0,0,3.785e-05f,7.012e-05f,8.587e-05f,8.961e-05f,8.507e-05f,7.546e-05f,6.332e-05f,5.04e-05f,3.807e-05f,2.695e-05f,1.752e-05f,9.992e-06f,4.292e-06f,1.897e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,2.384e-07f,2.384e-07f,2.384e-07f,2.384e-07f,2.384e-07f,2.14e-07f,1.192e-07f,1.192e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.945e-05f,0.0004856f},
 },
 {
  {0.002606f,0.02137f,0.05808f,0.1042f,0.1501f,0.1955f,0.2403f,0.2846f,0.3281f,0.3709f,0.4128f,0.4537f,0.4936f,0.5323f,0.5697f,0.6058f,0.6405f,0.6736f,0.7052f,0.7351f,0.7632f,0.7895f,0.8138f,0.8361f,0.8561f,0.874f,0.8894f,0.9025f,0.9131f,0.921f,0.9263f,0.9287f,0.9287f,0.9262f,0.9209f,0.9129f,0.9022f,0.8891f,0.8735f,0.8555f,0.8353f,0.813f,0.7885f,0.7621f,0.7338f,0.7038f,0.672f,0.6386f,0.6038f,0.5675f,0.5299f,0.4911f,0.4511f,0.4101f,0.3682f,0.3254f,0.2818f,0.2375f,0.1926f,0.1473f,0.1015f,0.05546f,0.01964f,0.001792f,0,0,0,0,0,5.202e-07f,2.12e-05f,3.304e-05f,3.829e-05f,3.883e-05f,3.607e-05f,3.153e-05f,2.603e-05f,2.041e-05f,1.516e-05f,1.049e-05f,6.676e-06f,3.576e-06f,1.311e-06f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.111e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002652f,0.01314f,0.03161f,0.05805f,0.08893f,0.1198f,0.1507f,0.1815f,0.2124f,0.2432f,0.2741f,0.3049f,0.3358f,0.3666f,0.3974f,0.4282f,0.4591f,0.4899f,0.5208f,0.5516f,0.5824f,0.6132f,0.644f,0.6748f,0.7056f,0.7365f,0.7673f,0.7982f,0.8291f,0.86f,0.8908f,0.9217f,0.9034f,0.8725f,0.8416f,0.8107f,0.7797f,0.7488f,0.7178f,0.6869f,0.656f,0.6251f,0.5942f,0.5633f,0.5324f,0.5015f,0.4706f,0.4398f,0.409f,0.3782f,0.3474f,0.3166f,0.2858f,0.2549f,0.2241f,0.1932f,0.1624f,0.1316f,0.1007f,0.06985f,0.04075f,0.01918f,0.005586f,0,0,0,0,0,0,1.009e-05f,1.918e-05f,2.36e-05f,2.468e-05f,2.348e-05f,2.093e-05f,1.758e-05f,1.399e-05f,1.061e-05f,7.526e-06f,4.89e-06f,2.85e-06f,1.192e-06f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.626e-08f,1.192e-07f,1.192e-07f,1.192e-07f,7.044e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002775f,0.05885f,0.1507f,0.2408f,0.3283f,0.4125f,0.4927f,0.5683f,0.6389f,0.7038f,0.7629f,0.8158f,0.8623f,0.9024f,0.936f,0.9633f,0.9845f,0.9999f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9963f,0.9859f,0.9749f,0.9637f,0.9531f,0.9436f,0.9359f,0.9303f,0.9273f,0.927f,0.9288f,0.9334f,0.9403f,0.9492f,0.9596f,0.9708f,0.9821f,0.9929f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9912f,0.9727f,0.9483f,0.9178f,0.8809f,0.8375f,0.7877f,0.7315f,0.6693f,0.6013f,0.5279f,0.4497f,0.3673f,0.2813f,0.1924f,0.1014f,0.01941f,0,0,0,0,0,0,0,2.627e-05f,5.349e-05f,6.727e-05f,7.105e-05f,6.813e-05f,6.084e-05f,5.132e-05f,4.114e-05f,3.124e-05f,2.228e-05f,1.464e-05f,8.545e-06f,3.882e-06f,4.768e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.951e-07f,2.384e-07f,2.384e-07f,2.384e-07f,1.409e-07f,1.192e-07f,1.192e-07f,1.192e-07f,3.251e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002964f,0.01402f,0.04618f,0.1093f,0.1897f,0.2846f,0.3911f,0.5053f,0.6226f,0.7384f,0.8482f,0.9478f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9781f,0.9535f,0.9361f,0.9266f,0.9251f,0.9302f,0.9436f,0.9645f,0.9919f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9967f,0.9042f,0.7996f,0.6868f,0.5698f,0.4533f,0.3422f,0.2404f,0.1517f,0.07842f,0.02763f,0.006854f,0.0007753f,0,0,0,0,4.71e-05f,7.678e-05f,9.029e-05f,9.221e-05f,8.628e-05f,7.564e-05f,6.286e-05f,4.949e-05f,3.694e-05f,2.583e-05f,1.65e-05f,9.06e-06f,3.514e-06f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2.709e-08f,2.384e-07f,2.384e-07f,2.384e-07f,2.384e-07f,2.384e-07f,2.384e-07f,2.357e-07f,1.192e-07f,1.192e-07f,7.586e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6.741e-06f,0.0002879f},
 },
},
{
 {
  {0.0002663f,0.0009934f,0.002177f,0.003741f,0.00576f,0.00816f,0.01093f,0.01405f,0.01752f,0.02125f,0.02529f,0.02955f,0.034f,0.03862f,0.04336f,0.04818f,0.05305f,0.05789f,0.06269f,0.06737f,0.07193f,0.07627f,0.0804f,0.0842f,0.08769f,0.09082f,0.09352f,0.0958f,0.09755f,0.09881f,0.09952f,0.09967f,0.09938f,0.09854f,0.09714f,0.09523f,0.09283f,0.09f,0.08675f,0.08313f,0.07922f,0.07502f,0.0706f,0.06601f,0.06125f,0.05645f,0.05158f,0.04674f,0.04193f,0.03722f,0.03266f,0.02824f,0.02406f,0.02011f,0.01642f,0.01308f,0.01005f,0.007389f,0.00511f,0.003239f,0.001769f,0.0007415f,0.0001384f,0,0,0,0,1.192e-06f,2.027e-06f,2.384e-06f,2.503e-06f,2.265e-06f,2.027e-06f,1.669e-06f,1.311e-06f,1.016e-06f,7.153e-07f,4.768e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0002663f,0.0007228f,0.00134f,0.002181f,0.003195f,0.004411f,0.005818f,0.007445f,0.009235f,0.01122f,0.01342f,0.01578f,0.01837f,0.02113f,0.0241f,0.02726f,0.03061f,0.03415f,0.03788f,0.04184f,0.04594f,0.05026f,0.05477f,0.05949f,0.06441f,0.06949f,0.07478f,0.08026f,0.08596f,0.09181f,0.09788f,0.09499f,0.08898f,0.08319f,0.07758f,0.0722f,0.06698f,0.06195f,0.05714f,0.05252f,0.04811f,0.04389f,0.03986f,0.03602f,0.03237f,0.02891f,0.02564f,0.02259f,0.01972f,0.01706f,0.01457f,0.01229f,0.01019f,0.008328f,0.006618f,0.005098f,0.003781f,0.002664f,0.001735f,0.001016f,0.0004861f,0.0001462f,0,0,0,0,5.96e-07f,9.537e-07f,1.073e-06f,1.073e-06f,1.073e-06f,9.537e-07f,7.153e-07f,5.96e-07f,4.768e-07f,3.576e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.803e-05f},
  {0.0003424f,0.002401f,0.006104f,0.01137f,0.018f,0.02579f,0.03448f,0.0438f,0.05343f,0.06314f,0.07257f,0.08152f,0.08976f,0.0971f,0.1034f,0.1086f,0.1126f,0.1155f,0.1172f,0.1179f,0.1178f,0.1168f,0.1152f,0.1133f,0.111f,0.1086f,0.1062f,0.1041f,0.1022f,0.1008f,0.0998f,0.09937f,0.09945f,0.1f,0.1011f,0.1027f,0.1047f,0.1069f,0.1093f,0.1116f,0.1139f,0.1158f,0.1172f,0.1179f,0.1179f,0.1168f,0.1148f,0.1116f,0.1072f,0.1017f,0.09506f,0.08741f,0.07894f,0.06979f,0.06026f,0.05054f,0.04094f,0.03179f,0.02334f,0.01585f,0.009607f,0.00478f,0.001559f,5.182e-05f,0,0,0,0,8.67e-08f,4.053e-06f,6.318e-06f,7.391e-06f,7.489e-06f,6.914e-06f,6.08e-06f,5.007e-06f,3.934e-06f,2.891e-06f,2.027e-06f,1.311e-06f,7.153e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0004946f,0.001564f,0.003821f,0.007976f,0.01464f,0.02432f,0.03722f,0.05309f,0.07126f,0.09064f,0.1099f,0.1278f,0.143f,0.1546f,0.1621f,0.1655f,0.165f,0.1613f,0.1551f,0.1472f,0.1386f,0.1299f,0.1216f,0.1142f,0.1081f,0.1035f,0.1004f,0.09906f,0.09916f,0.1008f,0.104f,0.1089f,0.1151f,0.1226f,0.1309f,0.1396f,0.1482f,0.1559f,0.1618f,0.1652f,0.1653f,0.1614f,0.1534f,0.1413f,0.1258f,0.1077f,0.0883f,0.06899f,0.05104f,0.03549f,0.02293f,0.01361f,0.007272f,0.003416f,0.001315f,0.0003872f,3.939e-05f,0,0,3.779e-06f,9.418e-06f,1.252e-05f,1.347e-05f,1.311e-05f,1.189e-05f,1.013e-05f,8.166e-06f,6.245e-06f,4.53e-06f,2.999e-06f,1.788e-06f,8.345e-07f,2.167e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0.0001141f},
 },
 {
  {0.0007205f,0.002535f,0.005425f,0.009361f,0.01432f,0.02027f,0.02714f,0.0349f,0.04348f,0.05279f,0.06278f,0.07335f,0.08442f,0.09588f,0.1077f,0.1196f,0.1317f,0.1437f,0.1556f,0.1672f,0.1785f,0.1893f,0.1995f,0.209f,0.2177f,0.2255f,0.2322f,0.2378f,0.2422f,0.2453f,0.2471f,0.2474f,0.2467f,0.2446f,0.2411f,0.2364f,0.2304f,0.2234f,0.2153f,0.2064f,0.1967f,0.1863f,0.1753f,0.1639f,0.1522f,0.1402f,0.1281f,0.116f,0.1041f,0.09242f,0.08105f,0.07013f,0.05972f,0.04992f,0.04082f,0.03249f,0.02499f,0.01839f,0.01273f,0.008068f,0.004441f,0.001872f,0.0003808f,0,0,0,0,3.219e-06f,5.126e-06f,5.96e-06f,6.08e-06f,5.603e-06f,4.888e-06f,4.053e-06f,3.219e-06f,2.384e-06f,1.669e-06f,1.073e-06f,5.96e-07f,2.384e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.0007359f,0.001826f,0.003395f,0.005441f,0.007982f,0.01099f,0.0145f,0.01848f,0.02294f,0.02788f,0.03332f,0.03923f,0.04561f,0.05248f,0.05983f,0.06768f,0.07599f,0.08479f,0.09407f,0.1038f,0.1141f,0.1248f,0.136f,0.1477f,0.1599f,0.1725f,0.1856f,0.1993f,0.2134f,0.228f,0.243f,0.2359f,0.221f,0.2066f,0.1927f,0.1793f,0.1663f,0.1539f,0.1419f,0.1304f,0.1194f,0.1089f,0.0989f,0.08937f,0.08033f,0.07177f,0.0637f,0.0561f,0.04899f,0.04237f,0.03622f,0.03055f,0.02537f,0.02066f,0.01645f,0.0127f,0.009444f,0.006665f,0.004369f,0.002559f,0.001225f,0.0003709f,6.795e-06f,0,0,2.384e-07f,1.55e-06f,2.265e-06f,2.623e-06f,2.623e-06f,2.384e-06f,2.146e-06f,1.669e-06f,1.311e-06f,9.537e-07f,7.153e-07f,4.768e-07f,2.384e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0.0001073f},
  {0.0008739f,0.005826f,0.01495f,0.02794f,0.04435f,0.06363f,0.08516f,0.1083f,0.1322f,0.1562f,0.1797f,0.2019f,0.2224f,0.2407f,0.2564f,0.2693f,0.2793f,0.2864f,0.2908f,0.2926f,0.2921f,0.2898f,0.2859f,0.281f,0.2753f,0.2694f,0.2636f,0.2582f,0.2535f,0.2499f,0.2474f,0.2464f,0.2466f,0.248f,0.2507f,0.2546f,0.2595f,0.265f,0.2709f,0.2767f,0.2822f,0.2869f,0.2904f,0.2923f,0.2922f,0.2898f,0.2847f,0.2768f,0.266f,0.2524f,0.236f,0.2171f,0.1962f,0.1736f,0.1499f,0.1259f,0.1021f,0.07939f,0.05837f,0.03977f,0.02418f,0.01214f,0.004056f,0.0002186f,0,0,0,0,3.988e-06f,1.154e-05f,1.561e-05f,1.705e-05f,1.669e-05f,1.514e-05f,1.295e-05f,1.049e-05f,8.106e-06f,5.871e-06f,3.934e-06f,2.384e-06f,1.192e-06f,3.332e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.001211f,0.003703f,0.00911f,0.01905f,0.03517f,0.05875f,0.09029f,0.1293f,0.1741f,0.2221f,0.2701f,0.3146f,0.3528f,0.3822f,0.4015f,0.4105f,0.4098f,0.401f,0.3859f,0.3667f,0.3454f,0.3237f,0.3031f,0.2847f,0.2693f,0.2575f,0.2496f,0.2459f,0.2459f,0.2496f,0.2574f,0.2692f,0.2844f,0.3028f,0.3233f,0.345f,0.3664f,0.3856f,0.4008f,0.4097f,0.4104f,0.4016f,0.3824f,0.353f,0.3149f,0.2703f,0.2222f,0.1742f,0.1293f,0.09023f,0.05861f,0.03498f,0.01882f,0.008878f,0.003508f,0.001052f,0.0001648f,0,0,0,1.257e-05f,2.383e-05f,2.933e-05f,3.064e-05f,2.921e-05f,2.594e-05f,2.182e-05f,1.74e-05f,1.315e-05f,9.317e-06f,6.085e-06f,3.457e-06f,1.55e-06f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,8.128e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.064e-05f,0.0002519f},
 },
 {
  {0.002925f,0.01151f,0.02569f,0.04534f,0.07031f,0.1004f,0.1354f,0.1749f,0.2188f,0.2665f,0.3178f,0.3721f,0.4291f,0.4882f,0.549f,0.6108f,0.6732f,0.7355f,0.7969f,0.8551f,0.9096f,0.9602f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9588f,0.9082f,0.8537f,0.7957f,0.7344f,0.6721f,0.6097f,0.5478f,0.4871f,0.428f,0.3711f,0.3168f,0.2656f,0.2179f,0.1741f,0.1346f,0.09976f,0.06976f,0.04487f,0.02531f,0.01122f,0.002721f,0,0,0,0,7.968e-06f,2.011e-05f,2.656e-05f,2.873e-05f,2.789e-05f,2.525e-05f,2.146e-05f,1.736e-05f,1.329e-05f,9.58e-06f,6.437e-06f,3.831e-06f,1.791e-06f,3.576e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,5.69e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002939f,0.008024f,0.01561f,0.02569f,0.03827f,0.05335f,0.07093f,0.091f,0.1136f,0.1386f,0.1662f,0.1963f,0.2288f,0.2638f,0.3014f,0.3414f,0.3839f,0.429f,0.4765f,0.5265f,0.579f,0.634f,0.6914f,0.7514f,0.813f,0.8748f,0.9365f,0.9982f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9949f,0.933f,0.8712f,0.8095f,0.7479f,0.6881f,0.6307f,0.5759f,0.5236f,0.4737f,0.4263f,0.3815f,0.3391f,0.2992f,0.2618f,0.2269f,0.1944f,0.1645f,0.1371f,0.1121f,0.08972f,0.0698f,0.05237f,0.03744f,0.025f,0.01506f,0.007625f,0.002679f,0.0002297f,0,0,0,6.378e-06f,1.307e-05f,1.645e-05f,1.74e-05f,1.669e-05f,1.489e-05f,1.261e-05f,1.01e-05f,7.629e-06f,5.484e-06f,3.576e-06f,2.056e-06f,9.537e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2.709e-09f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0.0002826f},
  {0.002797f,0.02529f,0.06959f,0.1342f,0.2169f,0.3149f,0.425f,0.5437f,0.6672f,0.7915f,0.907f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9088f,0.7937f,0.6695f,0.546f,0.4272f,0.3168f,0.2185f,0.1354f,0.07041f,0.02559f,0.002547f,0,0,0,0,1.02e-05f,5.472e-05f,7.973e-05f,8.989e-05f,8.965e-05f,8.254e-05f,7.143e-05f,5.865e-05f,4.562e-05f,3.356e-05f,2.304e-05f,1.431e-05f,7.499e-06f,2.384e-06f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,2.384e-07f,2.384e-07f,2.384e-07f,2.384e-07f,2.384e-07f,2.384e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.138e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002963f,0.01064f,0.02924f,0.0665f,0.1311f,0.2311f,0.3714f,0.5524f,0.7689f,0.9929f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.7968f,0.5766f,0.3905f,0.245f,0.1402f,0.07163f,0.0316f,0.01134f,0.002886f,0.0002544f,0,0,0,6.645e-05f,0.0001066f,0.0001246f,0.0001268f,0.0001185f,0.0001038f,8.609e-05f,6.772e-05f,5.048e-05f,3.518e-05f,2.24e-05f,1.226e-05f,4.614e-06f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,2.384e-07f,3.576e-07f,3.576e-07f,3.576e-07f,3.576e-07f,3.197e-07f,2.384e-07f,2.276e-07f,1.192e-07f,1.192e-07f,8.941e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.945e-05f,0.0004856f},
 },
 {
  {0.002803f,0.02192f,0.059f,0.1137f,0.1857f,0.2731f,0.3628f,0.4514f,0.5385f,0.624f,0.7077f,0.7895f,0.8692f,0.9466f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9386f,0.861f,0.7811f,0.6992f,0.6153f,0.5297f,0.4425f,0.3539f,0.2641f,0.1777f,0.1073f,0.05426f,0.01887f,0.001459f,0,0,0,0,0,2.947e-05f,5.363e-05f,6.522e-05f,6.783e-05f,6.434e-05f,5.693e-05f,4.774e-05f,3.795e-05f,2.855e-05f,2.018e-05f,1.312e-05f,7.499e-06f,3.194e-06f,8.128e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,2.222e-07f,2.384e-07f,2.384e-07f,2.384e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002917f,0.01373f,0.03251f,0.05927f,0.094f,0.1367f,0.1874f,0.2459f,0.3077f,0.3694f,0.4311f,0.4928f,0.5545f,0.6162f,0.6778f,0.7395f,0.8011f,0.8628f,0.9245f,0.9862f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9428f,0.8811f,0.8195f,0.7578f,0.6962f,0.6346f,0.5729f,0.5112f,0.4495f,0.3879f,0.3262f,0.2646f,0.2042f,0.1511f,0.106f,0.0688f,0.03961f,0.0184f,0.005164f,0,0,0,0,0,1.838e-05f,3.157e-05f,3.779e-05f,3.898e-05f,3.672e-05f,3.239e-05f,2.701e-05f,2.14e-05f,1.602e-05f,1.124e-05f,7.288e-06f,4.056e-06f,1.669e-06f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,1.192e-07f,8.399e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002775f,0.05885f,0.1853f,0.3619f,0.5369f,0.7053f,0.8658f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.9364f,0.7799f,0.615f,0.4431f,0.2654f,0.1081f,0.01868f,0,0,0,0,0,0,1.888e-05f,8.65e-05f,0.0001243f,0.0001394f,0.0001386f,0.0001272f,0.0001099f,9e-05f,6.991e-05f,5.138e-05f,3.513e-05f,2.177e-05f,1.125e-05f,3.525e-06f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1.192e-07f,3.576e-07f,3.576e-07f,4.768e-07f,4.064e-07f,3.576e-07f,3.576e-07f,2.384e-07f,2.384e-07f,1.192e-07f,1.192e-07f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
  {0.002964f,0.01402f,0.04618f,0.1196f,0.2598f,0.4496f,0.6626f,0.891f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,1.0f,0.7873f,0.5648f,0.3613f,0.1868f,0.07909f,0.02692f,0.00637f,0.0004775f,0,0,0,7.209e-05f,0.0001474f,0.0001855f,0.0001961f,0.0001878f,0.0001678f,0.0001417f,0.0001135f,8.61e-05f,6.148e-05f,4.047e-05f,2.362e-05f,1.063e-05f,1.306e-06f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3.576e-07f,4.768e-07f,5.96e-07f,5.96e-07f,5.96e-07f,4.768e-07f,3.576e-07f,3.576e-07f,2.384e-07f,1.192e-07f,1.192e-07f,6.231e-08f,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6.741e-06f,0.0002879f},
 },
},
};
struct FxAnalogRingMod : FxDsp {
  double ph = 0;
  // (Tone as a state variable filter: the same response as the design's tilt, and it stays well behaved when Pitch or
  //  Tone jump; its settings glide over each block)
  double cg = 0, ck = 1, cm = 1, cG = 1, tg = 0, tk = 1, tm = 1, tG = 1, z[2][2] = {};
  float kF = -1, kT = -9;
  bool fresh = true;
  FxAnalogRingMod(double s) { sr = s; }
  void setTone(double fc, float tone) {   // (H = G (s^2 + m wp/Q s + m^2 wp^2) / (s^2 + wp/Q s + wp^2), m = wz / wp)
    double u = -Clamp(tone, -1.f, 1.f), r = 3.978, Q = 0.754;
    double wc = kTwoPi * Max(3.007 * fc, 41.0), wp = wc * pow(r, -u / 2);
    double gdb = u > 0 ? -15.92 * u : -7.93 * u;
    double w0 = Min(wc, kTwoPi * 0.45 * sr), K = w0 / tan(w0 / (2 * sr));   // (bilinear, matched at the centre)
    tg = wp / K; tk = 1 / Q; tm = pow(r, u); tG = pow(10.0, gdb / 20);
  }
  static float Wave(const float* w, double ph) {   // (128 points over one carrier cycle)
    double x = ph * 128; int i = (int)x; float fr = (float)(x - i); i &= 127; return w[i] + fr * (w[(i + 1) & 127] - w[i]);
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    double f = Min(440.0 * pow(2.0, Clamp(p[0], -72.f, 72.f) / 12.0), sr * 0.5);
    double dt = f / sr;
    int mode = Clamp((int)lroundf(p[2]), 0, 3);   // (Sin, Tri, Saw, Square)
    if ((float)f != kF || p[1] != kT) { kF = (float)f; kT = p[1]; setTone(f, p[1]); }
    if (fresh) { cg = tg; ck = tk; cm = tm; cG = tG; fresh = false; }
    const double sg = cg, sm = cm, sG = cG, dg = (tg - cg) / n, dm = (tm - cm) / n, dG = (tG - cG) / n;
    int step = Clamp((int)lroundf(Clamp(p[3], 0.f, 1.f) * 3), 0, 3);   // (Drive: four steps)
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++) {
      const double g = sg + dg * (i + 1), m = sm + dm * (i + 1), G = sG + dG * (i + 1), k = ck;
      const double a1 = 1 / (1 + g * (g + k)), a2 = g * a1, a3 = g * a2;
      double phn = ph + 0.5;
      if (phn >= 1) phn -= 1;
      double php = ph;
      ph += dt;
      if (ph >= 1) ph -= 1;
      for (int ch = 0; ch < 2; ch++) {
        float x = io[ch][i], a = fabsf(x), y = 0;
        if (a > 0) {
          double q = x > 0 ? php : phn;   // (a negative input sounds half a cycle later, the same wave mirrored)
          int l = 0;
          while (l < 3 && a > kArmLv[l + 1]) l++;
          float v;
          if (a <= kArmLv[0]) v = Wave(kArmW[0][mode][step], q) * a / kArmLv[0];
          else {
            float w = a >= kArmLv[4] ? 1.f : logf(a / kArmLv[l]) / logf(kArmLv[l + 1] / kArmLv[l]);
            if (a >= kArmLv[4]) l = 3;
            v = Wave(kArmW[l][mode][step], q) * (1 - w) + Wave(kArmW[l + 1][mode][step], q) * w;
          }
          y = x > 0 ? v : -v;
        }
        double v3 = y - z[ch][1], v1 = a1 * z[ch][0] + a2 * v3, v2 = z[ch][1] + a2 * z[ch][0] + a3 * v3;
        z[ch][0] = 2 * v1 - z[ch][0]; z[ch][1] = 2 * v2 - z[ch][1];
        io[ch][i] = (float)(G * ((y - k * v1 - v2) + k * m * v1 + m * m * v2));   // (high + band + low)
      }
    }
    cg = tg; cm = tm; cG = tG;
    for (int ch = 0; ch < 2; ch++) { z[ch][0] = Flush(z[ch][0]); z[ch][1] = Flush(z[ch][1]); }
  }
  void reset() override { z[0][0] = z[0][1] = z[1][0] = z[1][1] = 0; ph = 0; fresh = true; }   // (10.74: the oscillator from its start)
};

// ================================================================ Dynamics
struct FxWidthDsp : FxDsp {
  FxWidthDsp(double s) { sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    float w = Clamp(p[0], 0.f, 1.f), g = p[1] <= -199.f ? 0.f : DbG(p[1]);
    for (int i = 0; i < n; i++) {
      float m = (L[i] + R[i]) * 0.5f, s = (L[i] - R[i]) * 0.5f * w;
      L[i] = (m + s) * g;
      R[i] = (m - s) * g;
    }
  }
};

// 10.92: the Bus Compressor as designed (measured, fitted to the reference within about 0.5 dB): a feed-forward compressor on
// the CompCore with a 4.7 ms RMS detector. Threshold knob 0..1 = -47.9 .. +2.3 dB; per Ratio (2 / 4 / 10): threshold offset,
// slope and a wide soft knee (measured ratios about 1.95, 3.9 and 6.4 : 1, below the labels). Attack steps: the first three as quick as the detector, then 3.5, 8.7 and 69 ms. Release
// steps: 73 % at once + 27 % over 8.8 ms, then 91, 187 and 369 ms; Auto lets 64 % go at once and holds the rest (20 s).
// Limit: as designed it changes almost nothing (no clipping even 30 dB over 0 dBFS; at most 0.1 dB more reduction on 2:1
// near 0 dBFS in), so the button is kept for presets but does not change the sound.
struct FxBusComp : FxDsp {
  CompCore cc;
  int key[3] = {-1, -1, -1};
  FxBusComp(double s) { sr = s; cc.sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    static const float kSt[3][3] = {{-7.016f, 0.488f, 17.197f}, {0.f, 0.742f, 17.397f}, {1.861f, 0.843f, 11.162f}};
    static const double kAtk[6] = {2e-5, 2e-5, 2e-5, 0.0035345, 0.0087466, 0.0694811};
    static const double kRel[5][2] = {{0.27198, 0.0088160}, {1, 0.0908320}, {1, 0.1873996}, {1, 0.3688542}, {0.36437, 20.0855}};
    int rk = Clamp((int)lroundf(p[1]), 0, 2), ak = Clamp((int)lroundf(p[2]), 0, 5), lk = Clamp((int)lroundf(p[3]), 0, 4);
    if (key[0] != rk || key[1] != ak || key[2] != lk) {
      key[0] = rk; key[1] = ak; key[2] = lk;
      float w = cc.w2;
      cc.setTimes(kAtk[ak], 1.670e-5, kAtk[ak], kRel[lk][1], (float)kRel[lk][0], 0.0047023);
      cc.w2 = w;
      cc.reshare((float)kRel[lk][0]);   // (a new Release step carries on from the reduction in use)
      cc.slope = kSt[rk][1]; cc.knee = kSt[rk][2];
    }
    float k = Clamp((p[0] + 30.f) / 50.f, 0.f, 1.f);   // (the knob's travel, back from its shown -30 .. +20 dB)
    cc.thr = -47.86f + 50.11f * k + kSt[rk][0];
    float mk = DbG(p[4]), maxGr = 0;
    for (int i = 0; i < n; i++) {
      float g = cc.gain(L[i], R[i]) * mk;
      L[i] *= g;
      R[i] *= g;
      maxGr = Max(maxGr, cc.grDb());
    }
    gr = maxGr;
  }
  void reset() override { cc.clear(); }
};

// 10.92: the VCA Compressor as designed (measured, fitted to the reference within about 0.4 dB): a peak detector, a hard
// knee, the gain reduction smoothed in dB. SC In only drives the detector (the signal itself passes at its own level);
// Ratio knob k = 1 + 5.61 k : 1; Attack 0..1 = 77 us .. 62 ms and Release 0..1 = 13.8 ms .. 20 s (both log-spaced: the
// top of Release all but holds).
struct FxVcaComp : FxDsp {
  CompCore cc;
  float key[3] = {-1, -1, -1};
  FxVcaComp(double s) { sr = s; cc.sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    const FxDef& d = FxInfo(FX_VCACOMP);
    float rk = FxToNorm(d.p[2], p[2]), a = FxToNorm(d.p[3], p[3]), r = FxToNorm(d.p[4], p[4]);   // (the knobs' travel)
    if (key[0] != rk || key[1] != a || key[2] != r) {
      key[0] = rk; key[1] = a; key[2] = r;
      double ta = exp(-9.4694 + (-2.7834 + 9.4694) * a), tr = exp(-4.2844 + (3.0 + 4.2844) * r);
      cc.setTimes(ta, tr, ta, tr, 0.f, 0.0);
      cc.slope = 1.f - 1.f / (1.f + 5.6126f * rk);
      cc.knee = 0.f;
    }
    cc.thr = p[1] + 0.0507f;
    float in = DbG(p[0]), out = DbG(p[5]), maxGr = 0;
    for (int i = 0; i < n; i++) {
      float g = cc.gain(L[i] * in, R[i] * in) * out;
      L[i] *= g;
      R[i] *= g;
      maxGr = Max(maxGr, cc.grDb());
    }
    gr = maxGr;
  }
  void reset() override { cc.clear(); }
};

// 10.96 (as designed, measured on single and repeated bursts, -30 .. 0 dBFS, gaps 50 ms .. 1.4 s): two detectors on |x|.
//  Attack: fast level Lf = dB(env + 0.00308) (instant rise, 85 ms fall); slow level Ls rises to it (69.5 ms) and starts at
//   a floor set by Sensitivity (-35.15 - 16.86 S dB); when the sound falls away Ls holds (141 ms, shorter with more
//   Sensitivity), then sinks (135 ms) toward the last peak less 16.1 dB (more with Sensitivity, and for louder peaks), and
//   after a longer silence back toward the floor (641 ms); attack gain = Attack x 1.982 x (Lf - Ls) while Lf is above Ls.
//  Sustain: dB(env + 0.000483) (env all but holds: 10.9 s), the gain Sustain x 0.2375 x (that + 36.0 dB), smoothed 27 ms.
// Both add (in dB) to Gain; the output is hard limited at +/-8.88 (+19 dBFS).
struct FxEnvShaper : FxDsp {
  struct Det {
    float ef = 0, es = 0;
    double ls = 0, lpk = -200, gs = 0;
    int rel = 0, sil = 0;
    bool fresh = true;
  } d[2];
  double kF = 0, kU = 0, kD = 0, k2 = 0, kS = 0, kSm = 0;
  FxEnvShaper(double s) {
    sr = s;
    kF = exp(-1.0 / (0.0852 * s)); kU = 1 - exp(-1.0 / (0.0695 * s)); kD = 1 - exp(-1.0 / (0.1348 * s)); k2 = 1 - exp(-1.0 / (0.641 * s));
    kS = exp(-1.0 / (10.85 * s)); kSm = 1 - exp(-1.0 / (0.0271 * s));
  }
  float gainDb(Det& q, float x, float att, float sus, float sens) {
    if (!(x <= 1e6f)) x = 0.f;   // (a stray inf / NaN must not stick)
    double fl = -35.15 - 16.86 * sens;
    if (q.fresh) { q.fresh = false; q.ls = fl; q.gs = sus * 0.2375 * (20.0 * log10(0.000483) + 36.02); }
    q.ef = x > q.ef ? x : (float)(q.ef * kF);
    q.es = x > q.es ? x : (float)(q.es * kS);
    double lf = 20.0 * log10(q.ef + 0.00308);
    if (lf >= q.ls) { q.ls += (lf - q.ls) * kU; q.rel = 0; q.lpk = lf; }
    else if ((q.rel = Min(q.rel + 1, 1 << 30)) > Max(0.0, 0.141 - 0.128 * (sens - 0.5)) * sr) {
      double tg = Max(fl, q.lpk - (16.07 + 16.86 * (sens - 0.5) + 0.39 * (q.lpk + 10)));
      if (q.ls > tg) q.ls += (tg - q.ls) * kD;
    }
    if (q.ef < 1e-4f) { if ((q.sil = Min(q.sil + 1, 1 << 30)) > 0.143 * sr) q.ls += (fl - q.ls) * k2; }
    else q.sil = 0;
    double tgt = sus * 0.2375 * (20.0 * log10(q.es + 0.000483) + 36.02);
    q.gs += (tgt - q.gs) * kSm;
    return (float)(att * 1.982 * Max(0.0, lf - q.ls) + q.gs);
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    float sens = Clamp(p[0], 0.f, 1.f), att = Clamp(p[1], -1.f, 1.f), sus = Clamp(p[2], -1.f, 1.f), gdb = p[3] <= -199.f ? -200.f : p[3];
    bool linked = p[4] > 0.5f;
    for (int i = 0; i < n; i++) {
      if (linked) {
        float k = DbG(Clamp(gainDb(d[0], Max(fabsf(L[i]), fabsf(R[i])), att, sus, sens) + gdb, -200.f, 60.f));
        L[i] = Clamp(L[i] * k, -8.88f, 8.88f);
        R[i] = Clamp(R[i] * k, -8.88f, 8.88f);
      } else {
        L[i] = Clamp(L[i] * DbG(Clamp(gainDb(d[0], fabsf(L[i]), att, sus, sens) + gdb, -200.f, 60.f)), -8.88f, 8.88f);
        R[i] = Clamp(R[i] * DbG(Clamp(gainDb(d[1], fabsf(R[i]), att, sus, sens) + gdb, -200.f, 60.f)), -8.88f, 8.88f);
      }
    }
  }
  void reset() override { d[0] = Det(); d[1] = Det(); }
};

// 11.0 (as designed, measured on bursts, steps, decays and re-hits, -40 .. 0 dBFS): two shapers in dB, adding.
//  Attack (50 % = none): a peak follower of |x| (instant rise, 131 ms fall); a slower level rises toward it (its time
//   set by Attack: 4 ms at 0 to 20 ms at 100 %), never more than 20.6 dB below it, and drops with it (5 ms). The gain is
//   c(Attack) x the gap (cuts grow a little faster than the gap). The same for every level up to -3.5 dBFS; above it
//   the slower level aims 3 x (level + 3.5) dB above the peak, so loud hits end sooner (11.1).
//  Sustain (50 % = none): a peak of |x| held 16 ms, followed down in dB (43 ms); a held level above it falls 21 dB/s
//   plus 2.0 x the gap per second; gain = c(Sustain) x (gap - 0.67 dB), a boost bending over (knee 9.1 dB) (11.1: refitted
//   with slow decays). Fast (11.7, refitted on decays of 30 ms - 1 s at -40 .. 0 dBFS): the peak held 0.32 s, followed
//   down slowly (0.74 s), the held level kept 5.7 s, then falling 7.3 dB/s, so the gain keeps growing on a long decay; a
//   new hit 20 dB above the lowest level since the last peak starts over (attack unchanged).
//  Each stage's boost stops at +18 dB (both together can go higher) (11.1).
struct FxDrumDyn : FxDsp {
  struct Ch {
    double ef = 0, ls = -200;                       // attack: peak follower, slower level
    double pk = 0, hc = 0, lf = -200, ps = -200, hp = 0, gs = 0, lo = 200;   // sustain: held peak, its dB follower, the held level (lo: the lowest since)
  } ch[2];
  double kF = 0, kR = 0, kP = 0;
  FxDrumDyn(double s) { sr = s; kF = exp(-1.0 / (0.1314 * s)); kR = 1 - exp(-1.0 / (0.005 * s)); kP = exp(-1.0 / (0.002 * s)); }
  static double Interp(const float* k, const float* v, int n, float x, bool logv) {
    int i = 0;
    while (i < n - 2 && x > k[i + 1]) i++;
    double f = Clamp((x - k[i]) / (k[i + 1] - k[i]), 0.f, 1.f);
    return logv ? v[i] * pow((double)v[i + 1] / v[i], f) : v[i] + (v[i + 1] - v[i]) * f;
  }
  struct Sus { double hold, kf, dr, hpn, dc, cut2, c, kp, d0, rearm; };
  Sus sus(bool fast, float s) const;
  double gain(Ch& q, float x, double ku, double ca, const Sus& u) {
    if (!(x <= 1e6f)) x = 0.f;   // (a stray inf / NaN must not stick)
    // attack
    q.ef = x > q.ef ? x : (q.ef * kF < 1e-15 ? 0.0 : q.ef * kF);
    const double lf = 8.685889638 * log(q.ef + 1e-9);
    double ga = 0;
    if (lf > q.ls) {
      if (q.ls < lf - 20.63) q.ls = lf - 20.63;
      q.ls += (lf + (lf > -3.5 ? 3.0 * (lf + 3.5) : 0.0) - q.ls) * ku;   // (above -3.5 dBFS the slower level aims above the peak level, so loud hits end sooner - measured)
      if (q.ls > lf) q.ls = lf;
      const double D = lf - q.ls;
      ga = ca >= 0 ? Min(ca * D, 18.0) : ca * D * (1 + 0.0494 * D);   // (each stage's boost stops at +18 dB, measured)
    } else q.ls += (lf - q.ls) * kR;
    // sustain
    if (x >= q.pk) { q.pk = x; q.hc = 0; }
    else if ((q.hc += 1) > u.hold) q.pk = q.pk * kP < 1e-15 ? 0.0 : q.pk * kP;
    const double lp = 8.685889638 * log(q.pk + 1e-9);
    q.lf = lp >= q.lf ? lp : q.lf + (lp - q.lf) * u.kf;
    q.lo = Min(q.lo, q.lf);
    if (u.rearm > 0 && q.lf - q.lo > u.rearm) { q.ps = q.lf; q.hp = 0; q.lo = q.lf; }   // (11.7, Fast: a new hit 20 dB above the level before it starts over)
    if (q.lf >= q.ps) { q.ps = q.lf; q.hp = 0; q.lo = q.lf; }
    else {
      if ((q.hp += 1) > u.hpn) q.ps -= u.dr + u.kp * (q.ps - q.lf);
      if (q.ps < q.lf) q.ps = q.lf;
    }
    const double D = Max(0.0, q.ps - q.lf - u.d0);
    q.gs = u.c >= 0 ? Min(u.c * D / (1 + D / u.dc), 18.0) : u.c * D * (1 + u.cut2 * D);
    return ga + q.gs;
  }
  double caS = 1e9, csS = 1e9;   // the attack / sustain factors, glided (a knob jump would step the gain)
  int monoNow = -1;
  void process(float* L, float* R, int n, const float* p, double) override {
    const float a = Clamp(0.5f * (p[0] + 1), 0.f, 1.f), s = Clamp(0.5f * (p[1] + 1), 0.f, 1.f);   // (the knobs arrive as -1 .. 1)
    const bool fast = p[2] > 0.5f, mono = p[3] > 0.5f;
    if (monoNow == 1 && !mono) ch[1] = ch[0];   // (the right channel picks up from the shared detector)
    monoNow = mono;
    static const float ak[9] = {0, .1f, .25f, .4f, .5f, .6f, .75f, .9f, 1},
                       at[9] = {4.07f, 4.53f, 5.55f, 5.47f, 6.35f, 7.36f, 9.86f, 14.99f, 19.61f},
                       ac[9] = {-1.36f, -0.894f, -0.412f, -0.151f, 0, 0.196f, 0.515f, 0.754f, 0.898f};
    const double ku = 1 - exp(-1.0 / (0.001 * Interp(ak, at, 9, a, true) * sr)), ca0 = Interp(ak, ac, 9, a, false);
    Sus u = sus(fast, s);
    const double csT = u.c, kg = 1 - exp(-1.0 / (0.005 * sr));
    if (caS > 1e8) { caS = ca0; csS = csT; }
    for (int i = 0; i < n; i++) {
      caS += (ca0 - caS) * kg; csS += (csT - csS) * kg;
      const double ca = caS;
      u.c = csS;
      if (mono) {   // the design's SChain: both channels follow one detector fed with the mono sum
        const float k = (float)exp(0.1151292546 * Clamp(gain(ch[0], 0.5f * fabsf(L[i] + R[i]), ku, ca, u), -200.0, 40.0));
        L[i] *= k;
        R[i] *= k;
      } else {
        L[i] *= (float)exp(0.1151292546 * Clamp(gain(ch[0], fabsf(L[i]), ku, ca, u), -200.0, 40.0));
        R[i] *= (float)exp(0.1151292546 * Clamp(gain(ch[1], fabsf(R[i]), ku, ca, u), -200.0, 40.0));
      }
    }
  }
  void reset() override { ch[0] = Ch(); ch[1] = Ch(); caS = csS = 1e9; monoNow = -1; }
};
FxDrumDyn::Sus FxDrumDyn::sus(bool fast, float s) const {
  // fitted (Fast off / on): hold, dB fall time, held level's fall (dB/s) and hold, boost knee, cut curve, the held level's
  // extra fall per dB of gap (/s), dead zone (dB); c(Sustain) at 0 .. 1
  static const float sk[13] = {0, .1f, .2f, .25f, .3f, .4f, .5f, .6f, .7f, .75f, .8f, .9f, 1};
  static const float c0[13] = {-3.012f, -2.02f, -1.30f, -1.017f, -0.784f, -0.357f, 0, 0.653f, 1.24f, 1.558f, 1.774f, 2.27f, 2.81f},
                     c1[13] = {-2.596f, -1.841f, -1.086f, -0.708f, -0.566f, -0.283f, 0, 0.661f, 1.322f, 1.652f, 1.924f, 2.468f, 3.012f};   // (11.7: Fast refitted on decays 30 ms - 1 s x -40 .. 0 dBFS)
  static const double P0[8] = {0.0162, 0.0431, 21.19, 0, 9.12, 0, 1.966, 0.67}, P1[8] = {0.315, 0.7449, 7.304, 5.7306, 7.99, 0, 0, 0};
  const double* P = fast ? P1 : P0;
  Sus u;
  u.hold = P[0] * sr; u.kf = 1 - exp(-1.0 / (P[1] * sr)); u.dr = P[2] / sr; u.hpn = P[3] * sr; u.dc = P[4]; u.cut2 = P[5]; u.kp = P[6] / sr; u.d0 = P[7];
  u.c = Interp(sk, fast ? c1 : c0, 13, s, false);
  u.rearm = fast ? 20.0 : 0.0;
  return u;
}

// ================================================================ EQ
// 10.89: as designed - first-order shelves (half their gain at 90.1 Hz / 6.37 kHz) around a bell (Q 0.80) run at 2x
struct FxDjEq : FxDsp {
  Shelf1 lo, hi;
  BiquadT<double> mid;   // (double: at twice the rate a low bell's float coefficients drift)
  Os2 os[2];
  DryAlign dry;
  float k[4] = {-99, -99, -99, -99};
  FxDjEq(double s) { sr = s; }
  void design(const float* p) { design(lo, mid, hi, sr, p); }
  static void design(Shelf1& lo, BiquadT<double>& mid, Shelf1& hi, double sr, const float* p) {
    lo.set(sr, 90.1, p[0], false);
    mid.set(9, sr * 2, p[2], 0.80, p[1]);
    hi.set(sr, 6370, p[3], true);
  }
  float run(float x, int c) {
    float a, b;
    os[c].up(lo.run(x, c), a, b);
    return hi.run(os[c].down(mid.run(a, c), mid.run(b, c)), c);
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    // 10.72: knobs that moved glide over the block in 32-sample steps (the gains in dB, the frequency geometrically; a jump clicked)
    bool moved = memcmp(k, p, sizeof k) != 0, first = k[2] < 0;
    float k0[4];
    memcpy(k0, k, sizeof k0);
    for (int o = 0; o < n; o += 32) {
      int c = Min(32, n - o);
      if (moved) {
        float t = first ? 1.f : (float)(o + c) / n, q[4];
        for (int j = 0; j < 4; j++) q[j] = j == 2 ? k0[2] * powf(p[2] / k0[2], t) : k0[j] + (p[j] - k0[j]) * t;
        if (t >= 1.f) memcpy(q, p, sizeof q);
        memcpy(k, q, sizeof k);
        design(q);
      }
      for (int i = o; i < o + c; i++) {
        L[i] = run(L[i], 0);
        R[i] = run(R[i], 1);
      }
    }
  }
  float response(const float* p, float hz) override {
    Shelf1 a, c;
    BiquadT<double> b;
    design(a, b, c, sr, p);
    return a.mag(sr, hz) * b.mag(sr * 2, hz) * c.mag(sr, hz);
  }
  bool aligns() const override { return true; }
  void alignDry(float* L, float* R, int n, int which) override { dry.run(L, R, n, which); }
  void reset() override { lo.clear(); hi.clear(); mid.clear(); os[0].clear(); os[1].clear(); dry.clear(); for (float& x : k) x = -99; }   // 10.75: (no glide from the last settings)
};

// 10.89: as designed: a one-pole low pass at twice the shown Crossover, the high part = the input minus the
// low pass before its step, the two crossfaded at equal power (each x1.414 at its end, both x1 at 50 %)
struct FxHiLo : FxDsp {
  float y[2] = {0, 0}, a = 0, gl = 1, gh = 1;
  float k[2] = {-99, -99};
  FxHiLo(double s) { sr = s; }
  static void design(double sr, const float* p, float* a, float* gl, float* gh) {
    *a = (float)(1.0 - exp(-kTwoPi * fmin(2.0 * p[0], sr * 0.49) / sr));
    float b = (Clamp(p[1], -1.f, 1.f) + 1) * 0.25f * (float)kTwoPi * 0.5f;   // 0 .. pi/2
    *gl = 1.41421356f * cosf(b);
    *gh = 1.41421356f * sinf(b);
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    if (p[0] != k[0] || p[1] != k[1]) { k[0] = p[0]; k[1] = p[1]; design(sr, p, &a, &gl, &gh); }
    float* io[2] = {L, R};
    for (int c = 0; c < 2; c++)
      for (int i = 0; i < n; i++) {
        float x = io[c][i], hp = x - y[c];
        y[c] = Flush(y[c] + a * hp);
        io[c][i] = gl * y[c] + gh * hp;
      }
  }
  float response(const float* p, float hz) override {
    float a, gl, gh;
    design(sr, p, &a, &gl, &gh);
    double w = kTwoPi * hz / sr, zr = cos(w), zi = -sin(w);   // z^-1
    // low = a / (1 - (1 - a) z^-1), high = (1 - z^-1) / (1 - (1 - a) z^-1)
    double dr = 1 - (1 - a) * zr, di = -(1 - a) * zi;
    double nr = gl * a + gh * (1 - zr), ni = -gh * zi;
    return (float)sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
  }
  void reset() override { y[0] = y[1] = 0; }
};

struct FxVariEq : FxDsp {
  Biquad b;
  float k[4] = {-99, -99, -99, -99};
  FxVariEq(double s) { sr = s; }
  static void design(Biquad& b, double sr, const float* p) {
    static const int types[9] = {2, 4, 5, 0, 8, 3, 1, 6, 7};   // Bell, Low Shelf, High Shelf, LPF, BPF, BPF (0 dB), HPF, Notch, Allpass
    int t = Clamp((int)lroundf(p[0]), 0, 8);
    b.set(types[t], sr, p[1], Clamp(p[3], 0.1f, 10.f), t <= 2 ? p[2] : 0.f);   // Gain: only the bell and the shelves
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    if (memcmp(k, p, sizeof k)) { memcpy(k, p, sizeof k); design(b, sr, p); }
    for (int i = 0; i < n; i++) { L[i] = b.run(L[i], 0); R[i] = b.run(R[i], 1); }
  }
  float response(const float* p, float hz) override { Biquad q; design(q, sr, p); return q.mag(sr, hz); }
  void reset() override { b.clear(); }
};

// 10.89: as designed (linear, the same at any level): the input plus Depth (dB) of its Linkwitz-Riley 4th-order high
// pass at Frequency - added in phase in Mode I, inverted in Modes II .. IV
struct FxEnhancer : FxDsp {
  Biquad h1, h2;
  float kF = -1, g = 0;
  FxEnhancer(double s) { sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    if (p[0] != kF) { kF = p[0]; h1.set(1, sr, kF, 0.70710678); h2.set(1, sr, kF, 0.70710678); }
    float gt = (lroundf(p[1]) == 0 ? 1.f : -1.f) * p[2];
    float gs = g, gk = (gt - gs) / (float)Max(n, 1);   // (Depth and Mode glide over the block: a jump would click)
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++) {
      float gi = gs + gk * (float)(i + 1);
      for (int c = 0; c < 2; c++) {
        float x = io[c][i];
        io[c][i] = x + gi * h2.run(h1.run(x, c), c);
      }
    }
    g = gt;
  }
  float response(const float* p, float hz) override {
    Biquad a;
    a.set(1, sr, p[0], 0.70710678);
    double r, i;
    a.resp(sr, hz, &r, &i);
    double hr = r * r - i * i, hi = 2 * r * i, s = (lroundf(p[1]) == 0 ? 1.0 : -1.0) * p[2];   // (the two halves squared)
    return (float)sqrt((1 + s * hr) * (1 + s * hr) + (s * hi) * (s * hi));
  }
  void reset() override { h1.clear(); h2.clear(); g = 0; }
};

// ================================================================ Filters

// 10.90: the Modulated Filter as designed (measured): a 1x two-integrator SVF (Svf2), q = 2 (1 - sqrt(1.2 Resonance))
// (below 0 past 0.833: it rings on, held by a soft clip on the band state); f and q from the cutoff (w = 2 pi fc / sr)
// with the measured corrections below - at low w they are f = 2 sin(w/2) (1 - q w / 6), q * sin(w) / w; the input
// is softly clipped, tanh(0.82 x) / 0.82. Modes: LP, BP (raw), HP, LP - HP, LP + HP.
static const float kMfW[14] = {0.f, 0.0627f, 0.095f, 0.144f, 0.2183f, 0.3309f, 0.5015f, 0.7602f, 1.1522f, 1.7464f, 2.0626f, 2.4358f, 2.8766f, 3.14159265f};
static const float kMfF[2][14] = {   // f / (2 sin(w/2)) at q 2 and at q 0.4536
  {1.f, 0.97896f, 0.96831f, 0.95198f, 0.92734f, 0.89015f, 0.83473f, 0.74077f, 0.63430f, 0.48980f, 0.42803f, 0.37422f, 0.33914f, 0.33377f},
  {1.f, 0.99526f, 0.99210f, 0.98839f, 0.98288f, 0.97441f, 0.96174f, 0.94302f, 0.91638f, 0.88153f, 0.85201f, 0.74490f, 0.67510f, 0.66440f}};
static const float kMfQ[2][14] = {   // the q used / q
  {1.f, 0.99940f, 0.99855f, 0.99655f, 0.99210f, 0.98195f, 0.95910f, 0.90290f, 0.80190f, 0.60830f, 0.50945f, 0.41335f, 0.34555f, 0.33660f},
  {1.f, 0.99934f, 0.99846f, 0.99647f, 0.99228f, 0.98236f, 0.95988f, 0.91138f, 0.81349f, 0.67108f, 0.56200f, 0.45600f, 0.38120f, 0.37130f}};
static inline void MfCoefs(double w, double q0, double* f, double* q) {
  w = Clamp(w, 0.0, 3.14159265);
  int i = 0;
  while (i < 12 && w > kMfW[i + 1]) i++;
  double u = (w - kMfW[i]) / (kMfW[i + 1] - kMfW[i]), t = Clamp((2 - q0) / (2 - 0.4536), 0.0, 1.3);
  double F2 = kMfF[0][i] + u * (kMfF[0][i + 1] - kMfF[0][i]), F4 = kMfF[1][i] + u * (kMfF[1][i + 1] - kMfF[1][i]);
  double Q2 = kMfQ[0][i] + u * (kMfQ[0][i + 1] - kMfQ[0][i]), Q4 = kMfQ[1][i] + u * (kMfQ[1][i + 1] - kMfQ[1][i]);
  *f = 2 * sin(w / 2) * (F2 + t * (F4 - F2));
  *q = q0 * (Q2 + t * (Q4 - Q2));
}
// (res is the knob 0..1 - the panel shows it as 0..1.2, FxDspUnits divides that back - so q0 < 0 above 0.833: self-oscillation, measured from 0.85)
static inline double MfQ0(float res) { return 2 * (1 - sqrt(1.2 * Clamp(res, 0.f, 1.f))); }
static inline float MfIn(float x) { return tanhf(0.82f * x) * (1 / 0.82f); }
struct FxModFilter : FxDsp {
  Svf2 f;
  EnvF env;
  int cnt = 0;
  float kA = -1, kD = -1;
  FxModFilter(double s) { sr = s; }
  static double Out(int mode, double l, double b, double h) {
    switch (mode) { case 0: return l; case 1: return b; case 2: return h; case 3: return l - h; default: return l + h; }
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    if (p[3] != kA || p[4] != kD) { kA = p[3]; kD = p[4]; env.set(sr, 5.0 * Clamp(p[3], 0.1f, 1000.f), 0.4 * Clamp(p[4], 1.f, 10000.f)); }   // (10.90: measured - the follower's attack runs about 5x the knob's time, its release about 0.4x)
    int mode = Clamp((int)lroundf(p[2]), 0, 4);
    double q0 = MfQ0(p[1]);
    float depth = Clamp(p[5], -1.f, 1.f);
    for (int i = 0; i < n; i++) {
      float e = env.run(Max(fabsf(L[i]), fabsf(R[i])));
      if (cnt-- <= 0) {   // 10.90: the envelope moves the cutoff up to 9 octaves either way, about a level of -22 dB (x depth) (measured)
        cnt = 8;
        double oct = 9.0 * depth * tanh((fabs(depth) * e - 0.076) / 0.093);   // (below that level it moves the other way)
        double hz = Clamp((double)p[0] * pow(2.0, oct), 1.0, sr * 0.5);
        MfCoefs(kTwoPi * hz / sr, q0, &f.f, &f.q);
      }
      float* io[2] = {L, R};
      for (int c = 0; c < 2; c++) {
        double l, b, h;
        f.run(MfIn(io[c][i]), c, &l, &b, &h);
        f.bp[c] = tanh(0.8 * f.bp[c]) / 0.8;   // (the band state is softly clipped: a self-oscillation is held here, as designed)
        io[c][i] = (float)Out(mode, l, b, h);
      }
    }
  }
  float response(const float* p, float hz) override {
    double ff, qq, re, im;
    MfCoefs(kTwoPi * Clamp((double)p[0], 1.0, sr * 0.5) / sr, MfQ0(p[1]), &ff, &qq);
    int m = Clamp((int)lroundf(p[2]), 0, 4);
    const double lo[5] = {1, 0, 0, 1, 1}, bo[5] = {0, 1, 0, 0, 0}, ho[5] = {0, 0, 1, -1, 1};
    Svf2::resp(ff, qq, kTwoPi * hz / sr, lo[m], bo[m], ho[m], &re, &im);
    return (float)sqrt(re * re + im * im);
  }
  void reset() override { f.clear(); env.e = 0; cnt = 0; }
};

// 10.90: the comb as designed (measured): drive -> soft clip; a 4-point Lagrange-read delay of one period of the pitch
// (Negative: half a period, the echo inverted); out = a*s + b*read, 2 samples late; the line takes s + G*out through a
// DC blocker (corner f0 / 8 pi), hard-clipped. a, b, G by Resonance from the measured table.
static const float kCombR[20][3] = {   // a, b, G at Resonance 0, .05 .. 1 (b keeps its sign; Negative flips it)
  {0.4933f, 0.4956f, 0.0f},    {0.4909f, 0.4944f, 0.0052f}, {0.4837f, 0.4907f, 0.0210f}, {0.4720f, 0.4847f, 0.0475f},
  {0.4564f, 0.4767f, 0.0874f}, {0.4372f, 0.4666f, 0.1398f}, {0.4152f, 0.4547f, 0.2067f}, {0.3911f, 0.4413f, 0.2900f},
  {0.3657f, 0.4268f, 0.3919f}, {0.3395f, 0.4112f, 0.5148f}, {0.3133f, 0.3951f, 0.6617f}, {0.2876f, 0.3786f, 0.8357f},
  {0.2628f, 0.3619f, 1.0403f}, {0.2393f, 0.3454f, 1.2793f}, {0.2173f, 0.3292f, 1.5568f}, {0.1969f, 0.3135f, 1.8768f},
  {0.1781f, 0.2983f, 2.2437f}, {0.1608f, 0.2838f, 2.6620f}, {0.1449f, 0.2701f, 3.1355f}, {0.1297f, 0.2573f, 3.6663f}};
static inline void CombCoefs(float r, float* a, float* b, float* g) {
  r = Clamp(r, 0.f, 1.f) * 20;   // (the table runs to 0.95; 0.95 .. 1.0 extrapolates the last two points linearly - loop gain 1.03 at 1.0: it rings on, held by the clip)
  int i = Min((int)r, 18);
  float t = r - i;
  *a = kCombR[i][0] + t * (kCombR[i + 1][0] - kCombR[i][0]);
  *b = kCombR[i][1] + t * (kCombR[i + 1][1] - kCombR[i][1]);
  *g = kCombR[i][2] + t * (kCombR[i + 1][2] - kCombR[i][2]);
}
static inline float CombSat(float v) { return Clamp(tanhf(1.08f * v) * (1 / 1.08f), -0.855f, 0.855f); }
struct FxComb : FxDsp {
  float* line[2] = {nullptr, nullptr};
  int mask = 0, w = 0;
  bool ok = false;
  float y1[2] = {0, 0}, y2[2] = {0, 0}, dx[2] = {0, 0}, dy[2] = {0, 0};
  FxComb(double s) {
    sr = s;
    int n = 1; while (n < (int)(s / 4) + 8) n <<= 1;   // (down to 5 Hz)
    for (int c = 0; c < 2; c++) line[c] = (float*)calloc(n, sizeof(float));
    mask = n - 1;
    ok = line[0] && line[1];
  }
  ~FxComb() { free(line[0]); free(line[1]); }
  void process(float* L, float* R, int n, const float* p, double) override {
    if (!ok) return;   // (no memory for the line: pass the sound through)
    float drive = DbG(p[0]), a, b, g;
    CombCoefs(p[2], &a, &b, &g);
    bool neg = p[3] > 0.5f;
    double Tf = sr / Clamp((double)p[1], 5.0, sr), T = neg ? Tf * 0.5 : Tf;
    T = Clamp(T, 1.0, (double)mask - 4);
    if (neg) b = -b;
    const double dcp = neg ? 1 - kTwoPi * 19.7 / sr : 1 - 0.25 / Tf;   // (measured: corner f0 / 8 pi; Negative: 19.7 Hz at any pitch)
    int i0 = (int)T;
    float t = (float)(T - i0);
    const float k0 = -t * (t - 1) * (t - 2) / 6, k1 = (t + 1) * (t - 1) * (t - 2) / 2, k2 = -(t + 1) * t * (t - 2) / 2, k3 = (t + 1) * t * (t - 1) / 6;
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++) {
      for (int c = 0; c < 2; c++) {
        float* d = line[c];
        float s = CombSat(io[c][i] * drive);
        float y = y2[c];                                   // (out is 2 samples late)
        float hp = (float)(y - dx[c] + dcp * dy[c]);       // DC blocker on the way back
        dx[c] = y; dy[c] = Flush(hp);
        d[w] = Flush(Clamp(s + g * hp, -0.855f, 0.855f));   // written first: a delay under 2 reads this sample
        float u = k0 * d[(w - i0 + 1) & mask] + k1 * d[(w - i0) & mask] + k2 * d[(w - i0 - 1) & mask] + k3 * d[(w - i0 - 2) & mask];
        y2[c] = y1[c]; y1[c] = a * s + b * u;
        io[c][i] = y;
      }
      w = (w + 1) & mask;
    }
  }
  void reset() override {
    for (int c = 0; c < 2; c++) { if (line[c]) memset(line[c], 0, (mask + 1) * sizeof(float)); y1[c] = y2[c] = dx[c] = dy[c] = 0; }
    w = 0;
  }
};

// the vintage filters (10.95, as designed): a 4-stage ladder at the host rate - each stage y = p y + (1 - p) / (1 + c) (u + c u[n-1]),
// c = 0.348 - with one sample of delay in the resonance loop and a limiter on it; each Mode mixes the input and the four stage
// outputs. Before the ladder: Drive (gain), a shaper of each circuit's own and a low cut. Little Fatty is a state variable filter.
static const float kVinTapsA[24][5] = {   // Three Oh! Three, Hoover, Child Genius (stages that invert: sign per stage below)
  {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, 1, 0}, {0, 0, 0, 0, 1}, {0, 1, 1, 0, 0}, {0, 0, 1, 2, 1}, {1, 1, 0, 0, 0}, {1, 2, 1, 0, 0},
  {1, 3, 3, 1, 0}, {1, 4, 6, 4, 1}, {0, 1, 2, 1, 0}, {0, 1, 3, 3, 1}, {1, 2, 2, 0, 0}, {0, 1, 2, 2, 0}, {0, 0, 1, 2, 2},
  {1, 2.94f, 3.9f, 1.89f, 0}, {0, 1, 3, 4, 2}, {1, 2.95f, 5.9f, 3.86f, 0}, {0, 1, 3, 6, 4}, {0, 3.97f, 7.85f, 4.81f, 0},
  {0, 0, 4, 8, 5}, {1, 2.96f, 6.9f, 4.84f, 0}, {0, 1, 3, 7, 5}, {1, 1.97f, 3.9f, 3.84f, 0}};
static const float kVinTapsB[22][5] = {   // Grandad, Japan
  {0, 0, 1, 0, 0}, {0, 0, 0, 0, 1}, {0, -1, 1, 0, 0}, {0, 0, 2, -4, 2}, {1, -2, 1, 0, 0}, {1, -4, 6, -4, 1}, {1, 0, 0.1f, -0.15f, 0.1f},
  {1, -2.04f, 3.1f, -2.13f, 1.08f}, {1, -2.04f, 1.33f, -0.08f, 0.04f}, {0, 0, 4.09f, -8.17f, 5.1f}, {0, -2.04f, 6.11f, -6.62f, 2.55f},
  {0.25f, -0.51f, 1.29f, -0.04f, 0.045f}, {1, -4.03f, 10.09f, -12.11f, 5.05f}, {0, -0.51f, 1.53f, -3.57f, 2.55f},
  {1, -4.07f, 10.44f, -12.74f, 6.37f}, {1, -2.04f, 2.1f, -0.1f, 0.07f}, {1, -4.06f, 8.12f, -8.12f, 4.07f}, {0, 0, 1.02f, -2.04f, 2.04f},
  {1, -4.03f, 7.06f, -6.05f, 2.02f}, {0, -2.04f, 6.11f, -8.15f, 4.08f}, {0.254f, -1.017f, 2.8f, -3.567f, 2.55f},
  {1, -4.066f, 7.374f, -6.615f, 2.545f}};
static const float kVinR[10] = {0, 0.2f, 0.4f, 0.6f, 0.7f, 0.8f, 0.85f, 0.9f, 0.95f, 1};
struct VinCfg {
  bool tapsB, invert, comp, servo;
  float k[10];                              // feedback at kVinR
  float fh1, bias, lp, ln, nn, fh2;         // shaper: low cut (or servo), bias, limits (+ / -), knee, low cut after
  float lf, nf, fbHp;                       // the resonance loop's limiter (and its low cut)
};
static const VinCfg kVinCfg[6] = {
  {false, true, false, false, {0, 0.92f, 1.89f, 2.83f, 3.354f, 3.828f, 4.06f, 4.16f, 4.27f, 4.3f},
   0, 0.00188f, 0.50229f, 0.50134f, 3.49121f, 19.87834f, 0.23812f, 1.82373f, 0},                                 // Three Oh! Three
  {false, true, true, true, {0, 0.94f, 1.9f, 2.87f, 3.336f, 3.818f, 4.06f, 4.16f, 4.27f, 4.3f},
   14.27406f, 0.32139f, 8.48401f, 5.79568f, 1.34808f, 6.09875f, 2.7408f, 1.7594f, 0},                           // Hoover
  {true, false, true, false, {0, 0.93f, 1.88f, 2.866f, 3.26f, 3.54f, 4.06f, 4.16f, 4.27f, 4.3f},
   12.8903f, 0.31391f, 2.8735f, 2.7561f, 1.98746f, 6.51197f, 1.1898f, 2.0858f, 0},                              // Grandad
  {false, false, false, false, {}, 0, 0, 1, 1, 2, 10, 1, 2, 0},                                                    // (Little Fatty: its own)
  {false, true, false, true, {0, 0.75f, 1.62f, 2.841f, 3.35f, 3.774f, 4.158f, 4.32f, 4.428f, 4.536f},
   19.40629f, 0.17458f, 1.68965f, 1.648f, 2.15687f, 0.57853f, 0.65f, 1.6f, 20},                            // Child Genius
  {true, false, false, false, {0, 1.02f, 2.04f, 3.109f, 3.638f, 4.08f, 4.335f, 4.59f, 4.845f, 5.1f},
   18.70757f, -3.f, 7.44755f, 28.25903f, 1.92218f, 1.41236f, 0.1247f, 16.4728f, 0}};                             // Japan
// Little Fatty's shaper (Drive x -8 .. 8 in 1/8 steps; straight on past the ends)
static const float kFattyCurve[129] = {
  -1.5801f, -1.5784f, -1.5764f, -1.5741f, -1.5717f, -1.5693f, -1.5668f, -1.5643f, -1.5616f, -1.559f, -1.5562f, -1.5534f, -1.5505f,
  -1.5475f, -1.5445f, -1.5414f, -1.5382f, -1.5349f, -1.5315f, -1.5279f, -1.5244f, -1.5207f, -1.5169f, -1.5129f, -1.5088f, -1.5046f,
  -1.5003f, -1.4957f, -1.491f, -1.486f, -1.481f, -1.4757f, -1.4701f, -1.4643f, -1.4583f, -1.452f, -1.4453f, -1.4383f, -1.4309f,
  -1.4233f, -1.4152f, -1.4063f, -1.3963f, -1.3873f, -1.3769f, -1.3657f, -1.3536f, -1.3401f, -1.3247f, -1.3064f, -1.2841f, -1.2561f,
  -1.2197f, -1.1722f, -1.1107f, -1.0344f, -0.9382f, -0.8383f, -0.7274f, -0.6098f, -0.4892f, -0.3669f, -0.2440f, -0.1215f, 0,
  0.1215f, 0.2407f, 0.3595f, 0.4759f, 0.5891f, 0.6967f, 0.7959f, 0.8827f, 0.9633f, 1.0244f, 1.0728f, 1.1108f, 1.14f, 1.1634f,
  1.1827f, 1.1991f, 1.2135f, 1.2262f, 1.2379f, 1.2486f, 1.2582f, 1.2669f, 1.276f, 1.2841f, 1.2916f, 1.2986f, 1.3051f, 1.3114f,
  1.3174f, 1.323f, 1.3283f, 1.3334f, 1.3384f, 1.343f, 1.3476f, 1.3518f, 1.356f, 1.36f, 1.3639f, 1.3675f, 1.3711f, 1.3746f, 1.378f,
  1.3812f, 1.3843f, 1.3874f, 1.3904f, 1.3933f, 1.3961f, 1.3988f, 1.4014f, 1.404f, 1.4065f, 1.409f, 1.4114f, 1.4138f, 1.416f,
  1.4183f, 1.4204f, 1.4225f, 1.4246f, 1.4266f, 1.4285f, 1.4299f};
static float FattyShape(float u) {
  float t = (u + 8) * 8;
  if (t <= 0) return kFattyCurve[0] + (u + 8) * 0.0136f;
  if (t >= 128) return kFattyCurve[128] + (u - 8) * 0.0112f;
  int i = (int)t;
  float f = t - i;
  return kFattyCurve[i] + f * (kFattyCurve[i + 1] - kFattyCurve[i]);
}
// Little Fatty's resonance (q at 0 .. 1) and its outputs: high pass = A (x - low) - A e band, band pass = high pass - (x - low),
// notch = high pass + low - A and e by frequency and resonance (measured at f = 0.018, 0.095, 0.329 and Rez 0, 0.6)
static const float kFatR[11] = {0, 0.2f, 0.3f, 0.4f, 0.6f, 0.7f, 0.8f, 0.85f, 0.9f, 0.95f, 1};
static const float kFatQ[11] = {2.f, 0.948f, 0.7415f, 0.566f, 0.277f, 0.153f, 0.043f, -0.072f, -0.13f, -0.15f, -0.177f};
static const float kFatF[3] = {0.018f, 0.095f, 0.329f};
static const float kFatQF[4] = {1.155f, 1, 0.866f, 0.597f};   // (q against the frequency at f = 0.018, 0.095, 0.329, 0.496)
static const float kFatF4[4] = {0.018f, 0.095f, 0.329f, 0.4963f};
static const float kFatA[2][3] = {{1.011f, 1.098f, 1.47f}, {1.01f, 1.081f, 1.22f}};
static const float kFatE[2][3] = {{0.995f, 0.995f, 0.992f}, {0.998f, 0.853f, 0.63f}};
static float VinInterp(const float* xs, const float* ys, int n, float x) {
  if (x <= xs[0]) return ys[0];
  for (int i = 0; i < n - 1; i++)
    if (x <= xs[i + 1]) return ys[i] + (x - xs[i]) / (xs[i + 1] - xs[i]) * (ys[i + 1] - ys[i]);
  return ys[n - 1];
}
// the cutoff (as designed: tan of pi fc / rate, bent lower from about a fifth of the rate and held at 0.885)
static const float kVinX[11] = {0, 0.2f, 0.3439f, 0.3801f, 0.464f, 0.5554f, 0.5761f, 0.626f, 0.7058f, 0.7394f, 0.783f};
static const float kVinT[11] = {0, 0.2027f, 0.3574f, 0.3976f, 0.4941f, 0.6031f, 0.6278f, 0.6899f, 0.7895f, 0.8312f, 0.885f};
struct FxVintage : FxDsp {
  int model, ci;
  float s[2][4] = {}, u1[2][4] = {}, z1[2] = {}, x1[2] = {}, h1[2] = {}, w1[2] = {}, o1[2] = {}, fbz[2] = {}, fbx[2] = {};
  float lo[2] = {}, bd[2] = {};
  FxVintage(double sr_, int t) {
    sr = sr_;
    model = t;
    ci = t == FX_F303 ? 0 : t == FX_FHOOVER ? 1 : t == FX_FGRANDAD ? 2 : t == FX_FFATTY ? 3 : t == FX_FGENIUS ? 4 : 5;
  }
  static float Shape(float u, float lp, float ln, float nn) {
    float l = u >= 0 ? lp : ln, r = fabsf(u) / l;
    if (r <= 1) return u / powf(1 + powf(r, nn), 1 / nn);
    return (u >= 0 ? l : -l) / powf(1 + powf(1 / r, nn), 1 / nn);   // (the same curve, written so a big input cannot overflow)
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    const VinCfg& c = kVinCfg[ci];
    int m = (int)lroundf(p[0]);
    float rez = Clamp(p[2], 0.f, 1.f), drv = Max(p[3], 0.f);
    float* io[2] = {L, R};
    if (model == FX_FFATTY) {
      m = Clamp(m, 0, 3);
      float f = (float)Min(2 * sin(kPi * Min((double)p[1], sr * 0.25) / sr), 1.0);
      float lf = Clamp(f, kFatF[0], kFatF[2]);
      float q = VinInterp(kFatR, kFatQ, 11, rez) * (1 + Min(rez / 0.2f, 1.f) * (VinInterp(kFatF4, kFatQF, 4, f) - 1));
      q = Min(q, 2 - f);
      float w = Min(rez / 0.6f, 1.f);
      float A = (1 - w) * VinInterp(kFatF, kFatA[0], 3, lf) + w * VinInterp(kFatF, kFatA[1], 3, lf);
      float E = (1 - w) * VinInterp(kFatF, kFatE[0], 3, lf) + w * VinInterp(kFatF, kFatE[1], 3, lf);
      float a2 = (float)exp(-kTwoPi * 10.0 / sr);
      for (int i = 0; i < n; i++)
        for (int ch = 0; ch < 2; ch++) {
          float v = FattyShape(io[ch][i] * drv);
          float h = (1 + a2) * 0.5f * (v - w1[ch]) + a2 * o1[ch];
          w1[ch] = v; o1[ch] = Flush(h);
          // (the band state has a hard-kneed limit near 1.2: linear below, self-oscillation settles near 1.1)
          float l = lo[ch] + f * bd[ch];
          float hi = h - l - q * bd[ch];
          float b = Shape(bd[ch] + f * hi, 1.2f, 1.2f, 12);
          lo[ch] = Flush(l); bd[ch] = Flush(b);
          float hp = A * (h - l) - A * E * b, y;
          switch (m) {
            case 0: y = 0.992f * l; break;
            case 1: y = hp; break;
            case 2: y = hp - (h - l); break;
            default: y = hp + l; break;
          }
          io[ch][i] = y;
        }
      return;
    }
    float x = (float)(kPi * Max((double)p[1], 1.0) / sr);
    if (model == FX_FGRANDAD) {   // (its pitch sinks a little as the resonance rises into self-oscillation)
      static const float kGrR[5] = {0.8f, 0.85f, 0.9f, 0.95f, 1}, kGrS[5] = {1, 0.991f, 0.978f, 0.97f, 0.964f};
      x *= VinInterp(kGrR, kGrS, 5, rez);
    }
    float t = x >= kVinX[10] ? kVinT[10] : VinInterp(kVinX, kVinT, 11, x);
    if (x < 0.2f) t = tanf(x);
    float pp = (1 - t) / (1 + t), cc = 0.348f, bb = (1 - pp) / (1 + cc);
    float k = VinInterp(kVinR, c.k, 10, rez);
    float gc = c.comp ? 1 + k : 1.f;
    int mm = c.tapsB ? Clamp(m, 0, 21) : Clamp(m, 0, 23);
    if (model == FX_FHOOVER && mm == 0) mm = 1;   // (its first mode plays as the second)
    float tp[5];
    for (int j = 0; j < 5; j++) tp[j] = (c.tapsB ? kVinTapsB[mm][j] : kVinTapsA[mm][j]) * (c.invert && (j & 1) ? -1.f : 1.f);
    float a1 = (float)exp(-kTwoPi * Max(c.fh1, 0.1f) / sr), a2 = (float)exp(-kTwoPi * c.fh2 / sr);
    float af = c.fbHp > 0 ? (float)exp(-kTwoPi * c.fbHp / sr) : 0.f;
    float cb = Shape(c.bias, c.lp, c.ln, c.nn);
    for (int i = 0; i < n; i++)
      for (int ch = 0; ch < 2; ch++) {
        float v0 = gc * drv * io[ch][i], w;
        if (c.servo) {
          w = Shape(v0 - z1[ch] + c.bias, c.lp, c.ln, c.nn) - cb;
          z1[ch] = Flush(z1[ch] + (1 - a1) * w);
        } else {
          float h = (1 + a1) * 0.5f * (v0 - x1[ch]) + a1 * h1[ch];
          x1[ch] = v0; h1[ch] = Flush(h);
          w = Shape(h + c.bias, c.lp, c.ln, c.nn) - cb;
        }
        float w2 = (1 + a2) * 0.5f * (w - w1[ch]) + a2 * o1[ch];
        w1[ch] = w; o1[ch] = Flush(w2);
        float fb = s[ch][3];
        if (af > 0) { float hb = (1 + af) * 0.5f * (fb - fbx[ch]) + af * fbz[ch]; fbx[ch] = fb; fbz[ch] = Flush(hb); fb = hb; }
        fb = Shape(fb, c.lf, c.lf, c.nf);
        float u = w2 - k * fb, vv = u, out = tp[0] * u;
        for (int j = 0; j < 4; j++) {
          float sj = Flush(pp * s[ch][j] + bb * (vv + cc * u1[ch][j]));
          u1[ch][j] = vv; s[ch][j] = sj; vv = sj; out += tp[j + 1] * sj;
        }
        io[ch][i] = out;
      }
  }
  void reset() override {
    memset(s, 0, sizeof s); memset(u1, 0, sizeof u1);
    for (int ch = 0; ch < 2; ch++) z1[ch] = x1[ch] = h1[ch] = w1[ch] = o1[ch] = fbz[ch] = fbx[ch] = lo[ch] = bd[ch] = 0;
  }
};
// 10.95 (as designed): a state variable filter (low = low + f band, high = x - low - q band, band = band + f high) at the host
// rate; Mode crossfades low pass, band and the inverted high pass through measured weights; f and q from Cutoff and Rez as measured;
// the output is held near full scale
static const float kMorphX[8] = {0, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.725f, 0.8f};
static const float kMorphF[8] = {0.00398f, 0.0156f, 0.0311f, 0.0617f, 0.1245f, 0.2339f, 0.5668f, 0.99f};   // (f at the knob)
static const float kMorphR[7] = {0, 0.3f, 0.455f, 0.6f, 0.8f, 0.95f, 1};
static const float kMorphQ[7] = {0.5f, 1.934f, 2.67f, 3.76f, 5.49f, 6.85f, 7.3f};                     // (Q: q = 1 / Q)
struct FxMorphFilter : FxDsp {
  float lo[2] = {}, bd[2] = {};
  FxMorphFilter(double s) { sr = s; }
  static void coefs(const float* p, double sr, float* f, float* q, float* wl, float* wb, float* wh) {
    float x = Clamp(logf(Max(p[0], 1.f) / 27.5f) / logf(1000.f), 0.f, 1.f);
    float lf = x <= 0.8f ? logf(VinInterp(kMorphX, kMorphF, 8, x)) : logf(0.99f) + (x - 0.8f) / 0.2f * (logf(1.0f) - logf(0.99f));
    *f = Min(expf(lf) * (float)(44100.0 / sr), 1.f);   // (the measured f at 44.1 kHz, scaled to the rate)
    *q = Min(1 / VinInterp(kMorphR, kMorphQ, 7, Clamp(p[1], 0.f, 1.f)), 0.995f * (4 - *f * *f) / (2 * *f));   // (held inside the stable range)
    float m = Clamp(p[2], 0.f, 1.f);
    // (Mode, as measured in 0.05 steps: low 1 - 2m, band 2 sqrt(2 min(m, 1 - m)), inverted high 1.033 (2m - 1) plus a trace)
    *wl = Max(1 - 2 * m, 0.f); *wb = 2 * sqrtf(2 * Min(m, 1 - m)); *wh = 1.033f * Max(2 * m - 1, 0.f) + 0.0325f * *wb;
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    float f, q, wl, wb, wh;
    coefs(p, sr, &f, &q, &wl, &wb, &wh);
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++)
      for (int c = 0; c < 2; c++) {
        float x = io[c][i];
        float l = lo[c] + f * bd[c];
        float hi = x - l - q * bd[c];
        float b = Clamp(bd[c] + f * hi, -50.f, 50.f);
        lo[c] = Flush(l); bd[c] = Flush(b);
        float y = wl * l + wb * b + wh * (l + q * b - x);
        y = Clamp(y, -4.f, 4.f);   // (the curve is 1 there already; keeps powf finite)
        io[c][i] = y / powf(1 + powf(fabsf(y), 24.f), 1 / 24.f);   // (the output: a hard-kneed limit at 1)
      }
  }
  float response(const float* p, float hz) override {
    float f, q, wl, wb, wh;
    coefs(p, sr, &f, &q, &wl, &wb, &wh);
    // (low = f^2 z / D, band = f d / D: d = 1 - z, D = d^2 + f q z d + f^2 z, z = e^-jw; small complex sums by hand)
    double w = kTwoPi * hz / sr, zr = cos(w), zim = -sin(w), dr = 1 - zr, di = -zim;
    double d2r = dr * dr - di * di, d2i = 2 * dr * di, zdr = zr * dr - zim * di, zdi = zr * di + zim * dr;
    double Dr = d2r + f * q * zdr + f * f * zr, Di = d2i + f * q * zdi + f * f * zim, DD = Dr * Dr + Di * Di;
    double Lr = f * f * (zr * Dr + zim * Di) / DD, Li = f * f * (zim * Dr - zr * Di) / DD;
    double Br = f * (dr * Dr + di * Di) / DD, Bi = f * (di * Dr - dr * Di) / DD;
    double yr = wl * Lr + wb * Br + wh * (Lr + q * Br - 1), yi = wl * Li + wb * Bi + wh * (Li + q * Bi);
    return (float)sqrt(yr * yr + yi * yi);
  }
  void reset() override { lo[0] = lo[1] = bd[0] = bd[1] = 0; }
};

// ================================================================ FX
// 10.94: the Frequency Shifter as designed (measured: its image sideband matches the design within 0.2 dB from 50 Hz up):
// it runs at twice the rate, its 90 degree pair a polyphase all-pass design of 7 coefficients with a transition width of
// 0.05 of that rate (so the lowest tones keep much of their mirror image - at 44.1 kHz: -1.4 dB at 50 Hz, -30 dB at 1 kHz,
// under -70 dB from 2 kHz; at higher rates the design keeps more of it, as measured at 48 and 96 kHz), and its output is the upper sideband at 1 / sqrt 2 (-3 dB).
struct Hilbert7 {
  float s[7][4] = {}, dly = 0;
  static float ap(float x, float c, float* q) { float y = c * (x + q[3]) - q[1]; q[1] = q[0]; q[0] = x; q[3] = q[2]; q[2] = Flush(y); return q[2]; }
  void run(float x, float* re, float* im) {
    static const float C[7] = {0.0457281480162f, 0.1680875457124f, 0.3325011117395f, 0.5044857502829f,
                               0.6632020224194f, 0.8037808679111f, 0.9338558037446f};
    float a = x, b = x;
    for (int k = 0; k < 7; k += 2) a = ap(a, C[k], s[k]);
    for (int k = 1; k < 7; k += 2) b = ap(b, C[k], s[k]);
    *re = a;
    *im = dly;   // (the odd chain one sample later: 90 degrees behind the even one)
    dly = b;
  }
  void clear() { memset(s, 0, sizeof s); dly = 0; }
};

struct FxFreqShift : FxDsp {
  Hilbert7 h[2];
  Os2 os[2];
  DryAlign dry;
  double ph = 0.125;
  FxFreqShift(double s) { sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    double inc = Clamp((double)p[0], -sr * 0.45, sr * 0.45) / (2 * sr);
    float amp = Clamp(p[1], 0.f, 1.f) * 0.70710678f;
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++) {
      float u[2][2];
      for (int c = 0; c < 2; c++) {
        float x = io[c][i];
        if (!(fabsf(x) <= 1e6f)) x = 0.f;   // (a stray inf / NaN must not stick in the filters)
        os[c].up(x, u[c][0], u[c][1]);
      }
      for (int k = 0; k < 2; k++) {
        ph += inc;
        ph -= floor(ph);
        float cs = (float)cos(kTwoPi * ph), sn = (float)sin(kTwoPi * ph);
        for (int c = 0; c < 2; c++) {
          float re, im;
          h[c].run(u[c][k], &re, &im);
          u[c][k] = (re * cs - im * sn) * amp;   // the upper sideband only
        }
      }
      for (int c = 0; c < 2; c++) io[c][i] = os[c].down(u[c][0], u[c][1]);
    }
  }
  bool aligns() const override { return true; }
  void alignDry(float* L, float* R, int n, int which) override { dry.run(L, R, n, which); }
  // 10.94: the shift's phase starts at 1/8 cycle, as designed (measured: with no shift the level is -2.74 dB, the 90 degree
  // pair's small error adding in phase - exactly what a start at 1/8 gives; 0 would give -3.01)
  void reset() override { h[0].clear(); h[1].clear(); os[0].clear(); os[1].clear(); dry.clear(); ph = 0.125; }
  void retrig() override { ph = 0.125; }
};

// 10.97 (as designed, measured): Phaser = Drive (a gain, then a soft limit: 4.086 erf(0.886 x / 4.086)) into a chain of
// 2 / 4 / 6 / 8 first-order all-pass sections (one corner for all), its sign by Mode (+ / -), with feedback from the
// output a sample later (loop gain 1.0027 Resonance^(1/4), the fed-back signal itself limited: 1.15 tanh(y / 1.15);
// at the very top of Resonance it rises past 1 and the phaser rings on by itself, as designed). The sections' corner
// follows Pitch at 6.2 octaves over the knob (a little more at both ends), each Mode its own offset (measured; each Mode puts its notch, with the dry
// signal, in about the same place); P2+ runs at twice the slope from far below. The sweep raises the corner by up to
// x (1 + Depth), on a raised cosine at the Frequency shown that starts from its top on every hit (at 0 Hz it stays
// at the top). (At full Mix it is the all-pass alone: the notches come with the dry signal, or from Resonance.)
struct FxPhaser8 : FxDsp {
  double st[2][8] = {}, yp[2] = {}, yq[2] = {}, dcb[2] = {}, t = 0, ca = 0;
  bool fresh = true;
  FxPhaser8(double s) { sr = s; }
  void retrig() override { t = 0; }
  static double Coef(double fc, double sr) { double k = tan(3.141592653589793 * Clamp(fc, 1.0, sr * 0.49) / sr); return (k - 1) / (k + 1); }
  void process(float* L, float* R, int n, const float* p, double) override {
    const int mode = Clamp((int)lroundf(p[1]), 0, 7), N = 2 + 2 * (mode / 2);
    const double sg = (mode & 1) ? -1 : 1, hz = Clamp(p[2], 0.f, 5.f), dep = Clamp(p[3], 0.f, 1.f);
    const double drive = p[4] <= -99.f ? 0.0 : pow(10.0, p[4] / 20.0), res = Clamp(p[5], 0.f, 1.f);
    static const double kL[8] = {0, -4.9546, -4.9735, -3.6919, -4.1860, -3.0724, -3.7263, -2.6533};   // (log2 tan(pi fc / 44.1k) at the knob's middle)
    const double P = Clamp(p[0], -36.f, 36.f) / 72.0 + 0.5;
    const double lx = mode == 0 ? -4.95 + 12.2 * (P - 1) : kL[mode] + 6.1852 * (P - 0.5) + 0.4154 * (P - 0.5) * (P - 0.5);
    const double base = 44100.0 / 3.141592653589793 * atan(pow(2.0, lx));   // (Hz)
    double k = 1.0027 * pow(res, 0.25);
    if (res > 0.97) k += 0.097 * (res - 0.97) / 0.03 * (res - 0.97) / 0.03;   // (the top of the knob: it rings on)
    const double k1 = Min(k, 0.99), k2 = k - k1, kdc = 1 - exp(-kTwoPi * 3.0 / sr);
    float* io[2] = {L, R};
    const int blk = 16;
    for (int i0 = 0; i0 < n; i0 += blk) {
      const int m = Min(blk, n - i0);
      double lfo = 0.5 * (1 + cos(kTwoPi * hz * (t + 0.5 * m / sr)));
      double a = Coef(base * (1 + dep * lfo), sr);
      if (fresh) { ca = a; fresh = false; }
      for (int ch = 0; ch < 2; ch++) {
        double aa = ca;
        const double da = (a - ca) / m;
        for (int i = 0; i < m; i++) {
          aa += da;
          double x = io[ch][i0 + i] * drive;
          dcb[ch] += (yp[ch] - dcb[ch]) * kdc;
          const double yf = yp[ch] - dcb[ch], ya = 0.5 * (yf + yq[ch] - dcb[ch]);
          yq[ch] = yp[ch];
          // (above a loop gain of 0.99 the extra is taken from the signal averaged over 2 samples: it rings at the
          //  sections' own place, not at DC or Nyquist, as designed)
          double u = 4.086 * erf(0.8862 * x / 4.086) + (k > 0 ? k * 1.15 * tanh((k1 * yf + k2 * ya) / k / 1.15) : 0.0);
          for (int s2 = 0; s2 < N; s2++) { double o = aa * u + st[ch][s2]; st[ch][s2] = u - aa * o; u = o; }
          yp[ch] = sg * u;
          io[ch][i0 + i] = (float)(0.988 * yp[ch]);
        }
      }
      ca = a;
      t += m / sr;
    }
    for (int ch = 0; ch < 2; ch++) { yp[ch] = Flush(yp[ch]); yq[ch] = Flush(yq[ch]); dcb[ch] = Flush(dcb[ch]); for (int s2 = 0; s2 < 8; s2++) st[ch][s2] = Flush(st[ch][s2]); }
  }
  void reset() override { memset(st, 0, sizeof(st)); yp[0] = yp[1] = yq[0] = yq[1] = dcb[0] = dcb[1] = 0; t = 0; fresh = true; }
};

// 10.97 (as designed, measured): Flanger = dry + 2 swept voices (the second Phase later on the same sine), each its own
// delay with feedback (loop gain = sqrt(Feedback)); output = a dry + a (1 + loop gain) x the voices, a falling with
// Feedback (measured). Delay (ms) = e(t) x (Position + 9.18 Depth + 34.3 Depth (1 + sin)): the sine runs at the
// Frequency shown and restarts on every hit, and e(t) = 1 - exp(-t Hz / 0.0875) eases the sweep in (so at 0 Hz there is
// no delay at all). Past 48.5 ms the delay wraps round. Spread pans voice 1 left and voice 2 right (linear).
// (Mode: no measurable effect in the design.)
struct FxFlanger : FxDsp {
  DelayLine dl[2];
  double t = 0;
  FxFlanger(double s) { sr = s; dl[0].init((int)(s * 0.06)); dl[1].init((int)(s * 0.06)); }
  static float DryGain(float fb) {   // (measured at Feedback 0, .25, .5, .75, .9, 1)
    static const float kF[6] = {0, 0.25f, 0.5f, 0.75f, 0.9f, 1}, kG[6] = {1, 0.744f, 0.595f, 0.441f, 0.330f, 0.273f};
    int j = 1;
    while (j < 5 && kF[j] < fb) j++;
    float w = Clamp((fb - kF[j - 1]) / (kF[j] - kF[j - 1]), 0.f, 1.f);
    return 0.469f * (kG[j - 1] + w * (kG[j] - kG[j - 1]));
  }
  float z0[2][2] = {};
  double dc[2] = {};   // (a slow DC blocker in each swept loop: nothing builds up at full Feedback)
  static float StillGain(float fb) {   // (at 0 Hz: measured at Feedback 0, .1, .25, .5, .75, .9, 1)
    static const float kF[7] = {0, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 1}, kG[7] = {0.94f, 0.80f, 0.70f, 0.56f, 0.41f, 0.31f, 0.30f};
    int j = 1;
    while (j < 6 && kF[j] < fb) j++;
    float w = Clamp((fb - kF[j - 1]) / (kF[j] - kF[j - 1]), 0.f, 1.f);
    return kG[j - 1] + w * (kG[j] - kG[j - 1]);
  }
  void retrig() override { t = 0; }
  void process(float* L, float* R, int n, const float* p, double) override {
    if (p[0] <= 0) {   // (at 0 Hz the design's sweep never starts: what is left is a 2-sample loop with the Feedback)
      const float k = Min(sqrtf(Clamp(p[1], 0.f, 1.f)), 0.996f), c = StillGain(Clamp(p[1], 0.f, 1.f));   // (at full Feedback the loop still dies away, as designed)
      float* io[2] = {L, R};
      for (int ch = 0; ch < 2; ch++)
        for (int i = 0; i < n; i++) {
          float x = io[ch][i];
          dl[ch].push(Flush(x));   // (kept fed, so a move away from 0 Hz starts clean)
          float z = x + k * z0[ch][1];
          z0[ch][1] = z0[ch][0]; z0[ch][0] = Flush(z);
          io[ch][i] = c * z;
        }
      t += n / sr;
      return;
    }
    const double hz = Clamp(p[0], 0.f, 5.f), fb = Clamp(p[1], 0.f, 1.f), dep = Clamp(p[2], 0.f, 1.f), ph2 = Clamp(p[3], 0.f, 360.f) / 360.0;
    const float spr = Clamp(p[4], 0.f, 1.f);
    const double pos = Clamp(p[5], 0.f, 10.f), ms = sr * 0.001, top = 48.5 * ms, k = Min(sqrt(fb), 0.996), ke = hz / 0.0875;
    const float a = DryGain((float)fb), b = a * (float)(1 + k), own = 0.5f * (1 + spr), oth = 0.5f * (1 - spr);
    const double ph0 = 0.137 + hz * 0.0175, kdc = 1 - exp(-kTwoPi * 3.0 / sr);
    z0[0][0] = z0[0][1] = z0[1][0] = z0[1][1] = 0;   // (the sine's place at the start of a hit, in cycles, measured)
    for (int i = 0; i < n; i++) {
      double e = ke > 0 ? 1 - exp(-t * ke) : 0;
      double w[2];
      for (int v = 0; v < 2; v++) {
        double d = e * (pos + 9.18 * dep + 34.3 * dep * (1 + sin(kTwoPi * (hz * t + ph0 + (v ? ph2 : 0))))) * ms;
        if (d >= top) d -= top * floor(d / top);
        float x = v ? R[i] : L[i];
        w[v] = d >= 1 ? dl[v].at(d) : (1 - d) * x + d * dl[v].at(1.0);   // (read before this sample goes in)
        dc[v] += (w[v] - dc[v]) * kdc;
        dl[v].push(Flush((float)(x + k * (w[v] - dc[v]))));
      }
      float xl = L[i], xr = R[i];
      L[i] = a * xl + b * (float)(own * w[0] + oth * w[1]);
      R[i] = a * xr + b * (float)(oth * w[0] + own * w[1]);
      t += 1.0 / sr;
    }
  }
  void reset() override { dl[0].clear(); dl[1].clear(); t = 0; memset(z0, 0, sizeof(z0)); dc[0] = dc[1] = 0; }
};

// 10.97 (as designed, measured): Chorus = the dry signal at half level plus 4 voices at a quarter each, from one delay line
// centred on 30.57 ms. Each voice sits at its own random offset (new on every hit, gliding there over ~0.13 s; the first
// hit starts from the centre) and moves on a sine at the Frequency shown, its own random phase; both grow with Depth^2.75
// (offsets 51.7 ms, sines 36.1 ms x Depth^2.75 - so the low half of the knob is subtle). A delay past 0 or 48.5 ms wraps
// round to the other end (so deep settings scatter the voices over the whole 0 .. 48.5 ms).
// Spread pans the voices to -1, -1/2, +1/2, +1 x Spread (linear: left 1/4 (1 - pan), right 1/4 (1 + pan)).
// The first 0.125 s of each hit stay out of the voices (the hit's own chorus comes in late; what is already in the
// voices plays on).
// 10.98: the offsets also wander while it moves (a random walk, time constant 1 / (0.3 x the Frequency in Hz), the
// same overall spread); at 0 Hz they stay put.
struct FxChorus : FxDsp {
  DelayLine dl[2];
  double ph[4] = {}, off[4] = {}, tgt[4] = {}, amp = 0, phO[4] = {}, phT[4] = {};   // (phO: a phase offset gliding to phT)
  unsigned dc[4] = {0, 0, 0, 0};
  u32 rng = 0x9E3779B9u, rng2 = 0x2545F491u;   // (rng2: the drift's own stream, re-seeded on each hit - so what a hit draws
                                                //  never depends on how long the effect ran before it)
  bool hit0 = true;
  double tOn = 1;   // (time since the last hit: its first 0.125 s stay out of the voices, as designed)
  FxChorus(double s) { sr = s; dl[0].init((int)(s * 0.06)); dl[1].init((int)(s * 0.06)); start(); }
  void start() {   // 10.98: the first voices drawn here, not on the first block (so a hit draws the same numbers however
                   // long the effect ran before it - a host that doesn't restart the plug-in before an export gets the same)
    rng = 0x9E3779B9u; rng2 = 0x2545F491u; tOn = 1; hit0 = true; amp = 0;
    for (int v = 0; v < 4; v++) { ph[v] = Uni(); phO[v] = phT[v] = 0; tgt[v] = Gauss(); off[v] = 0; dc[v] = 0; }
  }
  double Uni() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (rng + 0.5) / 4294967296.0; }
  double Gauss() { return sqrt(-2 * log(Uni())) * cos(kTwoPi * Uni()); }
  double Gauss2() {
    auto u = [this] { rng2 ^= rng2 << 13; rng2 ^= rng2 >> 17; rng2 ^= rng2 << 5; return (rng2 + 0.5) / 4294967296.0; };
    const double a = u();
    return sqrt(-2 * log(a)) * cos(kTwoPi * u());
  }
  void retrig() override {   // 10.98: a new random place AND phase for each voice on every hit (as measured), and the drift's stream
    for (int v = 0; v < 4; v++) {   // (the running phase restarts; the offset glides from where the voice was to its new phase)
      double cur = ph[v] + phO[v], nw = Uni();
      cur -= floor(cur);
      if (nw - cur > 0.5) nw -= 1; else if (cur - nw > 0.5) nw += 1;
      ph[v] = 0; phO[v] = hit0 ? nw : cur; phT[v] = nw; tgt[v] = Gauss(); dc[v] = 0;   // (the first hit: nothing to glide from)
    }
    if (hit0) { amp = 0; for (double& o : off) o = 0; }   // (the first hit eases in from the centre, however long it ran)
    hit0 = false;
    rng2 = (u32)(Uni() * 4294967295.0) | 1u;
    tOn = 0;
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    const double d3 = pow(Clamp(p[0], 0.f, 1.f), 2.75), inc = Clamp(p[1], 0.f, 5.f) / sr, ms = sr * 0.001;
    const double kg = 1 - exp(-1.0 / (0.13 * sr)), C = 30.567 * ms, top = 48.5 * ms;
    const double kd = Min(1.0, 32.0 / sr * Clamp(p[1], 0.f, 5.f) * 0.3);   // (32-sample steps of a walk with a time constant of 1 / (0.3 x Hz))
    const float spr = Clamp(p[2], 0.f, 1.f);
    static const float kPan[4] = {-1.f, -0.5f, 0.5f, 1.f};
    float gl[4], gr[4];
    for (int v = 0; v < 4; v++) { gl[v] = 0.25f * (1 - kPan[v] * spr); gr[v] = 0.25f * (1 + kPan[v] * spr); }
    for (int i = 0; i < n; i++) {
      float x[2] = {L[i], R[i]};
      const float gin = tOn >= 0.13 ? 1.f : (float)Clamp((tOn - 0.125) / 0.005, 0.0, 1.0);
      tOn += 1.0 / sr;
      for (int c = 0; c < 2; c++) dl[c].push(Flush(gin * x[c]));
      amp += (1 - amp) * kg;
      float wl = 0, wr = 0;
      for (int v = 0; v < 4; v++) {
        off[v] += (tgt[v] - off[v]) * kg;
        phO[v] += (phT[v] - phO[v]) * kg;
        ph[v] += inc;
        if (kd > 0 && (++dc[v] & 31) == 0) tgt[v] += kd * (-tgt[v] + sqrt(2.0 / kd - 1.0) * Gauss2());   // (the targets wander at a pace set by the rate)
        if (ph[v] >= 1) ph[v] -= 1;
        double d = C + d3 * ms * amp * (51.7 * off[v] + 36.1 * sin(kTwoPi * (ph[v] + phO[v])));
        if (d < 0 || d >= top) d -= top * floor(d / top);   // (wraps round)
        wl += gl[v] * dl[0].at(d + 1);
        wr += gr[v] * dl[1].at(d + 1);
      }
      L[i] = 0.5f * x[0] + wl;
      R[i] = 0.5f * x[1] + wr;
    }
  }
  void reset() override { dl[0].clear(); dl[1].clear(); start(); }   // (the same voices each time from a reset: an export is the same each time)
};

// 10.98 (as designed, measured): 2 or 3 voices read from one "bucket-brigade" line. The line's input is a 2-pole low
// pass of the input plus the fed-back output (feedback on the 1977 / 1985 / 1986 settings); a 4.5 Hz high pass on the
// output (inside the loop). Each voice's delay follows its own fixed path in time x Speed (the same on every hit);
// Bright (on from 0.5) switches to one wider low pass. Spread pans the first voice left and the second right (linear). Linear at all
// levels (no compander). Wet only.
struct FxAmber : FxDsp {
  struct Mode { int nv; float c[3], g[3], lp, q, fb; };
  struct Path { int n; float f[6], a[3][6], ph[3][6]; int fr; float k0[3]; };
  // voice delay = c + sum a sin(2 pi f tau + ph) - (its value at 0): the path starts where Speed 0 holds the voice;
  // fr = 1 (1985 / 1986): c + k0 + sum a sin(...) - the path starts elsewhere, and Speed 0 holds the voice at c
  struct Fold { float c, A, f, ph, B, g, ps, lo, hi; };     // (1984: two voices mirrored about their centre, moving at one
                                                             // speed: two triangles summed and folded back at lo / hi)
  static double Tri(double u) { u -= floor(u); return u < 0.5 ? 4 * u - 1 : 3 - 4 * u; }
  static double FoldAt(const Fold& q, double tau) {
    double u = q.c + q.A * Tri(q.f * tau + q.ph) + q.B * Tri(q.g * tau + q.ps), w = q.hi - q.lo, v = u - q.lo;
    v -= 2 * w * floor(v / (2 * w));
    return q.lo + (v < w ? v : 2 * w - v);
  }
  DelayLine dl;
  double z1 = 0, z2 = 0, hx = 0, tau = 0, ybk = 0, hxl = 0, hyl = 0, hxr = 0, hyr = 0, tauOld = 0, fold0 = 0;
  double offN[3] = {}, offO[3] = {}, stepN[3] = {}, stepO[3] = {}, sm[3] = {};
  int xf = 0;
  unsigned cnt = 0;
  int curMode = -1, curBright = -1;
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  FxAmber(double s) {
    sr = s; dl.init((int)(s * 0.02));
    static const Fold q = {163.8252f, 73.1197f, 0.1563f, -0.0549f, 138.9279f, 0.5547f, 0.2038f, 77.2090f, 238.5509f};
    fold0 = FoldAt(q, 0);
  }
  static const Mode& M(int m) {
    static const Mode t[6] = {
        {3, {66.10f, 76.20f, 186.20f}, {0.449f, 0.446f, 0.446f}, 2400, 0.47f, 0},
        {3, {66.07f, 76.15f, 186.16f}, {0.456f, 0.442f, 0.444f}, 2409, 0.47f, 0.436f},
        {3, {125.50f, 173.41f, 289.02f}, {0.402f, 0.401f, 0.392f}, 3192, 0.56f, 0},
        {2, {80.70f, 225.78f, 0}, {0.289f, 0.287f, 0}, 3560, 0.59f, 0},
        {3, {32.48f, 134.14f, 242.12f}, {0.397f, 0.395f, 0.390f}, 2440, 0.47f, 0.363f},
        {3, {32.36f, 133.95f, 241.95f}, {0.404f, 0.408f, 0.389f}, 2469, 0.47f, 0.724f}};
    return t[m];
  }
  static const Path& P(int m) {
    static const Path t[6] = {
        {4, {1.20758f, 2.84516f, 4.77156f, 5.95596f}, {{25.135f, 1.397f, 1.828f, 1.918f}, {0.468f, 0.724f, 21.861f, 0.460f}, {1.953f, 1.857f, 1.761f, 13.613f}}, {{-1.8617f, -1.5085f, -1.7129f, -1.7412f}, {-1.4048f, -1.6183f, -2.8301f, -1.5196f}, {-1.5519f, -1.6479f, -1.6433f, -2.8388f}}},
        {4, {1.20758f, 2.84516f, 4.77156f, 5.95596f}, {{25.135f, 1.397f, 1.828f, 1.918f}, {0.468f, 0.724f, 21.861f, 0.460f}, {1.953f, 1.857f, 1.761f, 13.613f}}, {{-1.8617f, -1.5085f, -1.7129f, -1.7412f}, {-1.4048f, -1.6183f, -2.8301f, -1.5196f}, {-1.5519f, -1.6479f, -1.6433f, -2.8388f}}},
        {3, {0.37129f, 1.11388f, 5.75390f}, {{2.718f, 0.498f, 0.901f}, {72.288f, 2.706f, 5.745f}, {75.367f, 1.702f, 7.841f}}, {{-1.5947f, 0.3598f, -1.9267f}, {-0.8259f, 1.3434f, -1.3125f}, {2.3334f, 2.7141f, 1.5320f}}},
        {},
        {4, {0.89691f, 3.40777f, 4.28054f, 4.48761f}, {{3.141f, 27.576f, 3.048f, 3.662f}, {53.634f, 14.820f, 26.927f, 3.128f}, {56.597f, 13.976f, 26.431f, 3.111f}}, {{-1.3957f, -1.1748f, -1.5891f, -1.0648f}, {-0.6334f, 1.8906f, 0.1554f, 2.5354f}, {2.4418f, 2.0206f, 3.1178f, 1.3300f}}, 1, {25.18f, 39.40f, -69.75f}},
        {4, {0.89691f, 3.40777f, 4.28054f, 4.48761f}, {{3.141f, 27.576f, 3.048f, 3.662f}, {53.634f, 14.820f, 26.927f, 3.128f}, {56.597f, 13.976f, 26.431f, 3.111f}}, {{-1.3957f, -1.1748f, -1.5891f, -1.0648f}, {-0.6334f, 1.8906f, 0.1554f, 2.5354f}, {2.4418f, 2.0206f, 3.1178f, 1.3300f}}, 1, {25.18f, 39.40f, -69.75f}}};
    return t[m];
  }
  void setLp(int m, bool bright) {
    const Mode& md = M(m);
    // Bright on: one wider low pass for every mode (7.27 kHz, Q .42)
    double f = bright ? 7271.0 : md.lp, q = bright ? 0.422 : md.q, w = kTwoPi * Min(f, sr * 0.45) / sr, al = sin(w) / (2 * q), c = cos(w), a0 = 1 + al;
    b0 = (1 - c) / 2 / a0; b1 = (1 - c) / a0; b2 = b0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
  }
  // the voices' offsets (samples @ 44.1k) at a point of the path; Speed 0 on 1985 / 1986: none (the voices at their centres)
  void PathOff(int m, double t, double speed, double* out) const {
    static const Fold q = {163.8252f, 73.1197f, 0.1563f, -0.0549f, 138.9279f, 0.5547f, 0.2038f, 77.2090f, 238.5509f};
    const Path& pa = P(m);
    out[0] = out[1] = out[2] = 0;
    if (m == 3) { out[0] = FoldAt(q, t) - fold0; out[1] = -out[0]; return; }
    if (!pa.n || (pa.fr && speed <= 0)) return;
    for (int v = 0; v < M(m).nv; v++) {
      double d = pa.fr ? pa.k0[v] : 0;
      for (int j = 0; j < pa.n; j++) d += pa.a[v][j] * (sin(kTwoPi * pa.f[j] * t + pa.ph[v][j]) - (pa.fr ? 0 : sin(pa.ph[v][j])));
      out[v] = d;
    }
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    const int m = Clamp((int)lroundf(p[0]), 0, 5), br = p[3] >= 0.5f ? 1 : 0;
    if (m != curMode || br != curBright) { setLp(m, br != 0); curMode = m; curBright = br; }
    const Mode& md = M(m);
    const double speed = Clamp(p[1], 0.f, 1.f), spread = Clamp(p[2], 0.f, 1.f), k = sr / 44100.0, dt = speed / sr;
    const double ahp = exp(-kTwoPi * 4.5 / sr), hb = (1 + ahp) / 2, ks = 1 - exp(-1 / (0.002 * sr));
    const double gl[3] = {md.g[0] * (1 + spread), md.g[1] * (1 - spread), md.g[2]}, gr[3] = {md.g[0] * (1 - spread), md.g[1] * (1 + spread), md.g[2]};
    const int xfLen = Max(1, (int)(0.003 * sr));
    for (int i = 0; i < n; i++) {
      const double x = 0.5 * ((double)L[i] + R[i]), s = x + md.fb * ybk;
      const double o = b0 * s + z1;
      z1 = b1 * s - a1 * o + z2; z2 = b2 * s - a2 * o;
      dl.push((float)o);
      if ((cnt++ & 7) == 0) {   // (the paths every 8 samples, straight lines between)
        double tn[3], to[3];
        PathOff(m, tau + 8 * dt, speed, tn);
        if (xf > 0) PathOff(m, tauOld + 8 * dt, speed, to);
        for (int v = 0; v < 3; v++) { stepN[v] = (tn[v] - offN[v]) / 8; stepO[v] = xf > 0 ? (to[v] - offO[v]) / 8 : 0; }
      }
      double wl = 0, wr = 0, w = 0;
      const double gx = xf > 0 ? (double)xf / xfLen : 0;   // (a hit: the old path's voices fade out over 3 ms)
      for (int v = 0; v < md.nv; v++) {
        offN[v] += stepN[v]; offO[v] += stepO[v];
        sm[v] += (offN[v] - sm[v]) * ks;                   // (a 2 ms glide - only matters when the path jumps: Speed to / from 0)
        double tap = dl.at(1 + Clamp((md.c[v] + sm[v]) * k, 0.0, sr * 0.019));
        if (xf > 0) tap = tap * (1 - gx) + gx * dl.at(1 + Clamp((md.c[v] + offO[v]) * k, 0.0, sr * 0.019));
        w += md.g[v] * tap; wl += gl[v] * tap; wr += gr[v] * tap;
      }
      tau += dt; tauOld += dt;
      if (xf > 0) xf--;
      const double y = hb * (w - hx) + ahp * ybk;   // (the loop's high pass, on the mono sum - fed back)
      hx = w; ybk = y;
      const double yl = hb * (wl - hxl) + ahp * hyl, yr = hb * (wr - hxr) + ahp * hyr;   // (and on each output)
      hxl = wl; hyl = yl; hxr = wr; hyr = yr;
      L[i] = (float)yl; R[i] = (float)yr;
    }
  }
  void retrig() override {   // the paths start over on a hit (as measured); the old positions fade out over 3 ms (no click)
    tauOld = tau; tau = 0;
    for (int v = 0; v < 3; v++) { offO[v] = sm[v]; }
    xf = Max(1, (int)(0.003 * sr)); cnt = 0;
  }
  void reset() override {
    dl.clear(); z1 = z2 = hx = ybk = hxl = hyl = hxr = hyr = tau = tauOld = 0; xf = 0; cnt = 0;
    for (int v = 0; v < 3; v++) offN[v] = offO[v] = stepN[v] = stepO[v] = sm[v] = 0;
  }
};

// 10.98 (as designed, measured): 1 .. 4 sine oscillators, phase-modulated by the input and at the input's level.
// Pitch 440 Hz x 2^(st / 12). Stack adds the oscillators in turn (the next one fades in between the steps), level
// 1 / sqrt(1 + stack). Mode sets their intervals (semitones, scaled by Spread^3); Width pans them (0, +.8, -1, +.3).
// Phase = 50 x Depth^2.85 x input (radians, the same at every rate). Level = 1.983 x a smoothed |x|^1.31 norm
// (0.68 ms up, 2.84 ms down): a sine of amplitude a gives about 1.58 a, DC 2 x, noise 2.45 x its rms.
// The oscillators' shape: sin t - 0.01122 sin 3t + 0.001163 sin 5t (3rd harmonic -39 dB, 5th -59 dB).
struct FxPhaseMod : FxDsp {
  double ph[4] = {0, 0, 0, 0}, ev = 0, betaRun = -1, glRun[4] = {}, grRun[4] = {};   // (Run: last block's - knobs ramp across a block)
  FxPhaseMod(double s) { sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    static const float iv[3][4] = {{0, -12, 12, -6}, {0, -11, 12, 7}, {0, 11, -12, -5}};
    static const float pans[4] = {0, 0.8f, -1, 0.3f};
    const float sf = Clamp(p[1], 0.f, 3.f), spread = Clamp(p[2], 0.f, 1.f), width = Clamp(p[4], 0.f, 1.f), dep = Clamp(p[5], 0.f, 1.f);
    const int mode = Clamp((int)lroundf(p[3]), 0, 2), full = (int)sf;
    const double f0 = 440.0 * pow(2.0, Clamp(p[0], -36.f, 36.f) / 12.0), s3 = (double)spread * spread * spread;
    const double beta = 50.0 * pow((double)dep, 2.85), norm = 1.0 / sqrt(1.0 + sf);
    double inc[4], gl[4], gr[4];
    for (int k = 0; k < 4; k++) {
      const double w = k <= full ? 1.0 : k == full + 1 ? sf - full : 0.0;
      inc[k] = Min(f0 * pow(2.0, iv[mode][k] * s3 / 12.0), sr * 0.49) / sr;
      gl[k] = w * norm * (1 - width * pans[k]);
      gr[k] = w * norm * (1 + width * pans[k]);
    }
    const int nk = Min(4, full + 2);
    if (betaRun < 0) { betaRun = beta; for (int q = 0; q < 4; q++) { glRun[q] = gl[q]; grRun[q] = gr[q]; } }
    const double inv = n > 0 ? 1.0 / n : 0, b0r = betaRun;
    double dgl[4], dgr[4];
    for (int q = 0; q < 4; q++) { dgl[q] = (gl[q] - glRun[q]) * inv; dgr[q] = (gr[q] - grRun[q]) * inv; }
    const double at = 1 - exp(-1 / (0.00068 * sr)), rt = 1 - exp(-1 / (0.00284 * sr));
    for (int i = 0; i < n; i++) {
      const double x = 0.5 * ((double)L[i] + R[i]), v = pow(fabs(x), 1.31);
      ev += (v - ev) * (v > ev ? at : rt);
      ev = ev < 1e-30 ? 0 : ev;
      const double e = 1.983 * pow(ev, 1 / 1.31), pm = (b0r + (beta - b0r) * (i + 1) * inv) * x;
      double l = 0, r = 0;
      for (int k = 0; k < 4; k++) {
        ph[k] += inc[k]; ph[k] -= floor(ph[k]);
        if (k >= nk && glRun[k] == 0 && grRun[k] == 0 && dgl[k] == 0 && dgr[k] == 0) continue;   // (silent: only its phase runs on)
        const double s1 = sin(kTwoPi * ph[k] + pm), q = s1 * s1;
        const double sv = s1 - 0.01122 * s1 * (3 - 4 * q) + 0.001163 * s1 * (5 - 20 * q + 16 * q * q);
        l += sv * (glRun[k] + dgl[k] * (i + 1)); r += sv * (grRun[k] + dgr[k] * (i + 1));
      }
      L[i] = (float)(l * e);
      R[i] = (float)(r * e);
    }
    betaRun = beta;
    for (int q = 0; q < 4; q++) { glRun[q] = gl[q]; grRun[q] = gr[q]; }
  }
  // (no retrig: the oscillators run on through hits - their phase at a hit follows the host's timing in the design too)
  void reset() override { for (double& x : ph) x = 0; ev = 0; betaRun = -1; }
};

// 11.4 (as designed, measured): the Audio Freezer. Gate on (or a hit while it is on): a buffer records the input; the
// loop is Loop Length (a note: 1/64T .. 8 bars) of it and never stops. Grains of Grain Length (a note) start one after
// the other; grain k reads from (k x Speed x Grain x |Scratch|) into the loop at the rate Scratch (-1 .. 1: backwards ..
// forwards), forwards from there or backwards from as far before the loop's end; the grains' starts wrap at Loop Length x |Scratch|,
// the read round the whole loop. What is not recorded yet stays silent (forwards at full rate plays the input as it comes in). Smooth fades
// each grain in over the previous one.
struct FxFreezer : FxDsp {
  float* buf[2] = {nullptr, nullptr};
  int cap = 0;
  bool gate = false, on = false, hit = false, armed = false;
  double m = 0;   // samples since the recording started
  FxFreezer(double s) {
    sr = s;
    cap = (int)(s * 64) + 8;   // 64 s (32 beats at 30 bpm)
    for (int c = 0; c < 2; c++) buf[c] = (float*)calloc(cap, sizeof(float));
  }
  ~FxFreezer() { free(buf[0]); free(buf[1]); }
  void retrig() override { hit = true; }
  double rec = 0;      // the loop this take holds, once it is complete (0 while it records)
  int wrapAt = 0;      // the first sample past the loop's end while it plays round (0 before)
  float rd(int c, double pos) const {
    int i = (int)pos; float f = (float)(pos - i);
    if (i < 0 || i + 1 >= cap) return 0;
    const int j = wrapAt > 0 && i + 1 >= wrapAt ? 0 : i + 1;   // (at the seam the next sample is the loop's first)
    return buf[c][i] + (buf[c][j] - buf[c][i]) * f;
  }
  // the read position of grain k at tau samples into it; false when that part is not recorded yet
  static bool posOf(double k, double tau, double G, double L, double sp, double r, double m, double& pos) {
    const double ar = fabs(r), W = L * ar, re = r - 0.00112;   // (re: the rate it reads at - 0.00112 low, measured)
    if (W < 1) return false;
    const double q = fmod(k * sp * G * ar, W);
    pos = (r >= 0 ? q : L - q) + re * tau;   // (forwards from q into the loop; backwards from q before its end)
    if (m >= L) { pos = fmod(pos, L); if (pos < 0) pos += L; }   // (the read itself wraps round the whole loop)
    return pos >= 0 && pos <= m;
  }
  void process(float* L, float* R, int n, const float* p, double tempo) override {
    const bool g = p[0] > 0.5f;
    if (g && !gate) { on = true; m = 0; rec = 0; }   // gated: record from here
    if (g && hit) armed = true;              // a hit while gated: record from its first sound (the hit lands inside the block)
    hit = false;
    if (!g) on = armed = false;
    gate = g;
    if (!on && !armed) return;   // (the input passes)
    const double spb = 60.0 / Max(20.0, tempo) * sr;
    double Lr = Clamp(kFreezeBeats[Clamp((int)lroundf(p[1]), 0, 15)] * spb, 2.0, (double)(cap - 2));
    if (rec > 0) Lr = Min(Lr, rec);   // (a take is complete: a longer Loop Length keeps it - nothing older plays)
    const int gi = Clamp((int)lroundf(p[2]), 0, kFreezeGrains - 1);
    const double G = Max(2.0, gi == kFreezeGrains - 1 ? 1e12 : ceil(kFreezeGrainBeats[gi] * spb - 0.01));   // (whole samples, rounded up; the last: one endless grain)
    const double sp = Clamp(p[3], 0.f, 1.f), sm = Clamp(p[4], 0.f, 1.f), r = Clamp(p[5], -1.f, 1.f);
    const double xf = Min(sm * 0.005 * sr, G * 0.5);   // (Smooth: up to a 5 ms fade at each grain's start - its exact action was not measurable)
    const bool still = fabs(r) < 0.005;   // (no movement: silent, as designed)
    for (int i = 0; i < n; i++) {
      if (armed) {
        if (fabsf(L[i]) + fabsf(R[i]) <= 1e-6f) { if (!on) continue; }   // (until the hit's sound: the old loop plays on, or the input passes)
        else { armed = false; on = true; m = 0; rec = 0; }
      }
      if (rec == 0) {
        if (m < Lr) { buf[0][(int)m] = L[i]; buf[1][(int)m] = R[i]; }
        else rec = Lr;   // (the take is complete)
      }
      wrapAt = m >= Lr ? (int)ceil(Lr) : 0;
      float l = 0, rr = 0;
      if (!still) {
        const double k = floor(m / G), tau = m - k * G;
        double pos;
        if (posOf(k, tau, G, Lr, sp, r, m, pos)) { l = rd(0, pos); rr = rd(1, pos); }
        if (xf >= 1 && k >= 1 && tau < xf) {   // Smooth: the previous grain fades out under this one
          const float a = (float)(tau / xf);
          float pl = 0, pr = 0;
          if (posOf(k - 1, tau + G, G, Lr, sp, r, m, pos)) { pl = rd(0, pos); pr = rd(1, pos); }
          l = l * a + pl * (1 - a); rr = rr * a + pr * (1 - a);
        }
      }
      L[i] = l; R[i] = rr;
      m += 1;
    }
  }
  void reset() override { on = gate = hit = armed = false; m = 0; rec = wrapAt = 0; }
};

// 11.0 (as designed, measured): Bloom. Each channel feeds its own line (no mono sum); the repeats go back in at
// 1.54 x Feedback^2 on Digital, 1.50 x on the others (unity near 0.81; above that they grow until the model's saturation holds them). Time: 31.25 ms x 2^(7 x
// the knob) up to 4 s, or a note. Digital: the line's output is held for 4 / 3 / 2 / 1 samples by Tone (no anti-alias
// filter, as designed), a gentle top-end loss, a soft tanh. B.B.D. and Tape: a low pass whose corner follows Tone (5.0 kHz
// at 0 to 15.8 kHz at 1) under two fixed sections near the top, a stronger soft saturation (atan), a slow asymmetric wobble
// of the delay (rising 78 % of a cycle, falling 22 %; 171 x (1 - Tone)^3 samples peak to peak; a cycle of 0.5 - 1.6 s, new
// for each hit) and a little dark hiss in the loop that follows the wobble's (1 - Tone)^3 (the same on both). Reverse: each
// slice of twice the delay plays backwards.
struct FxBloom : FxDsp {
  static constexpr float kHissB = 0.000585f;
  DelayLine dl[2];
  static float At4(const DelayLine& l, double delay) {   // 4-point Hermite read (a linear read dulls every repeat)
    double rp = l.w - delay;
    int i = (int)floor(rp);
    float f = (float)(rp - i), xm = l.d[(i - 1) & l.mask], x0 = l.d[i & l.mask], x1 = l.d[(i + 1) & l.mask], x2 = l.d[(i + 2) & l.mask];
    float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
    return ((c3 * f + c2) * f + c1) * f + x0;
  }
  BiquadT<double> lpT, lpA, lpB, lpN;   // B.B.D. / Tape: the tone low pass, the two fixed sections, the hiss's low pass
  Rng rng, rngW;
  double ns[2] = {0, 0}, kN = 0;   // hiss: white through a 2-pole (4 kHz) and a one-pole (6 kHz) low pass
  double wph = 0, wrate = 1.0;      // wobble phase (0..1) and cycles per second
  float hold[2] = {0, 0}, prev[2] = {0, 0}, kTone = -1;
  int kModel = -1, dec = 1, decC = 0;
  double Tcur = -1, Tnew = 0, rc = 0;
  int xf = 0;
  FxBloom(double s) { sr = s; rngW.s = 777; dl[0].init((int)(s * 8.4)); dl[1].init((int)(s * 8.4)); kN = 1 - exp(-kTwoPi * 6000.0 / s); lpN.set(0, s, Min(4000.0, s * 0.45), 0.7071); newRate(); }
  void newRate() { wrate = 1.0 / (0.5 * pow(3.2, rngW.white() * 0.5 + 0.5)); }   // (a cycle of 0.5 - 1.6 s, log-even)
  bool hissOn = false;   // (the design's hiss starts with the first hit after a reset, measured)
  void retrig() override { newRate(); hissOn = true; }
  void design(int model, float t) {
    static const float fcT[11] = {5048, 5057, 5126, 5317, 5691, 6304, 7223, 8476, 10041, 13259, 15802};   // Tone 0 .. 1 in tenths
    float x = Clamp(t, 0.f, 1.f) * 10.f;
    int i = Min(9, (int)x);
    double fc = fcT[i] * pow((double)fcT[i + 1] / fcT[i], x - i), top = sr * 0.45;
    lpT.set(0, sr, Min(fc, top), 0.7071);
    lpA.set(0, sr, Min(17337.0, top), 0.489);
    lpB.set(0, sr, Min(19347.0, top), 2.779);
    dec = Max(1, (int)lround((t < 0.175f ? 4 : t < 0.325f ? 3 : t < 0.635f ? 2 : 1) * sr / 44100.0));   // (the hold in 44.1 kHz samples)
    if (model != kModel) {   // a new model starts from clean state
      hold[0] = hold[1] = prev[0] = prev[1] = 0; decC = 0; ns[0] = ns[1] = 0;
      BiquadT<double>* bq[4] = {&lpT, &lpA, &lpB, &lpN};
      for (BiquadT<double>* b : bq) { b->z1[0] = b->z1[1] = b->z2[0] = b->z2[1] = 0; }
    }
  }
  void process(float* L, float* R, int n, const float* p, double tempo) override {
    int model = Clamp((int)lroundf(p[0]), 0, 2);
    float t = Clamp(p[1], 0.f, 1.f);
    double T = p[3] > 0.5f ? kFxNoteBeats[Clamp((int)lroundf(p[2]), 0, kFxNotes - 1)] * 60.0 / Max(20.0, tempo) * sr : p[8] * 0.001 * sr;
    T = Clamp(T, 4.0, sr * 4.0);
    float fb = Clamp(p[4], 0.f, 1.f), fbg = (model ? 1.50f : 1.54f) * fb * fb;
    bool freeze = p[5] > 0.5f, rev = p[6] > 0.5f, pong = p[7] > 0.5f;
    if (model != kModel || t != kTone) { design(model, t); kModel = model; kTone = t; }
    const double wd = model ? 171.0 * (1 - t) * (1 - t) * (1 - t) * sr / 44100.0 : 0.0;   // wobble depth (samples)
    if (!hissOn && model) for (int i = 0; i < n && !hissOn; i++) hissOn = L[i] != 0.f || R[i] != 0.f;   // (or with the first sound, on an aux / master)
    const float hiss = model && hissOn ? kHissB * (1 - t) * (1 - t) * (1 - t) : 0.f;   // (-77.5 dBFS rms at Tone 0, falling as (1 - Tone)^3 like the wobble; none at 1)
    const int fade = Max(1, (int)(0.005 * sr)), xfLen = Max(1, (int)(0.02 * sr));
    if (Tcur < 0) Tcur = T;
    for (int i = 0; i < n; i++) {
      if (xf == 0 && fabs(T - Tcur) > 0.5) { Tnew = T; xf = xfLen; }
      const float xa = xf > 0 ? 1.f - (float)xf / xfLen : 0.f;
      double w = 0;
      if (wd > 0) {   // asymmetric triangle: up over 78 % of the cycle, down over 22 %
        wph += wrate / sr;
        wph -= floor(wph);
        w = wd * (wph < 0.78 ? wph / 0.78 : (1 - wph) / 0.22);
      }
      double d = Tcur + w, dn = Tnew + w;
      float g = 1;
      if (rev) {   // reverse: slices of twice the delay, each played backwards (a new time starts with the next slice)
        double Ls = Min(2 * Tcur, ((double)dl[0].size() - 16 - wd) * 0.5);
        rc += 1;
        if (rc >= Ls) {
          if (xf > 0) { Tcur = Tnew; xf = 0; Ls = Min(2 * Tcur, ((double)dl[0].size() - 16 - wd) * 0.5); }
          rc = fmod(rc, Ls);
        }
        d = 2 * rc + 1 + w;
        g = Clamp(Min((float)rc / fade, (float)(Ls - rc) / fade), 0.f, 1.f);
      }
      d = Clamp(d, 2.0, (double)dl[0].size() - 8);
      float o[2] = {At4(dl[0], d) * g, At4(dl[1], d) * g};
      if (xf > 0) {
        if (!rev) {
          dn = Clamp(dn, 2.0, (double)dl[0].size() - 8);
          for (int c = 0; c < 2; c++) o[c] += xa * (At4(dl[c], dn) - o[c]);
          if (--xf == 0) Tcur = Tnew;
        }
      }
      if (!freeze) {
        bool take = true;
        if (model == 0 && dec > 1) { take = ++decC >= dec; if (take) decC = 0; }
        for (int c = 0; c < 2; c++) {
          float y = o[c];
          if (model == 0) {
            if (take) hold[c] = y;   // the held sample (no anti-alias filter, as designed)
            const float h = tanhf(0.836f * hold[c]) / 0.836f;
            y = 0.0353f * (prev[c] + h) + 0.9294f * h;   // (a gentle top-end loss on every pass)
            prev[c] = h;
          } else {
            y = atanf(2.9f * y) / 2.9f;
            y = lpB.run(lpA.run(lpT.run(y, c), c), c);
          }
          o[c] = y;
        }
      }
      float hs[2] = {0, 0};   // the hiss goes into the line (it comes out a delay later, as designed)
      if (hiss > 0)
        for (int c = 0; c < 2; c++) { ns[c] += kN * (lpN.run(rng.white(), c) - ns[c]); hs[c] = hiss * (float)ns[c]; }
      if (freeze) {   // hold the line's contents: no input, no decay
        const int tf = Max(1, (int)lround(Tcur));   // (whole samples: a fractional read would dull the loop every pass)
        dl[0].push(dl[0].tap(tf)); dl[1].push(dl[1].tap(tf));
      } else if (pong) {
        float in = (L[i] + R[i]) * 0.5f;
        dl[0].push((float)Flush(in + hs[0] + fbg * o[1]));
        dl[1].push((float)Flush(hs[1] + fbg * o[0]));
      } else {
        dl[0].push((float)Flush(L[i] + hs[0] + fbg * o[0]));
        dl[1].push((float)Flush(R[i] + hs[1] + fbg * o[1]));
      }
      L[i] = o[0];
      R[i] = o[1];
    }
  }
  void reset() override {
    dl[0].clear(); dl[1].clear(); rc = 0; Tcur = -1; xf = 0; wph = 0; hold[0] = hold[1] = prev[0] = prev[1] = 0; decC = 0;
    ns[0] = ns[1] = 0; rng = Rng(); rngW = Rng(); rngW.s = 777; newRate(); kModel = -1; hissOn = false;
    BiquadT<double>* bq[4] = {&lpT, &lpA, &lpB, &lpN};
    for (BiquadT<double>* b : bq) { b->z1[0] = b->z1[1] = b->z2[0] = b->z2[1] = 0; }
  }
};

// ================================================================ Reverb
// 11.2: the measured reverbs' engine (as designed, fitted per setting from click responses). Early part: a tap per ms over
// 0 .. 300 ms after the predelay, their energy by bins (0-5-10-20-35-50-75-100-150-200-300 ms) the design's, a light
// diffuser and a low pass; late part: the input (ld ms after the predelay) through 4 all-passes into an 8-line network (Householder), each line
// losing its low / mid / high band at its own rate; out: a high shelf (3 kHz) and a 5 Hz high pass. Mono in (the mean of
// both sides), the two sides decorrelated.
struct VerbParams { double pre = 0, ld = 0, lg = 0.1, shg = 1, rtl = 2, rtm = 2, rth = 1, fe = 22000, w = 1, gd = 0, eb[10] = {}; };   // eb: energy per bin and side (dB re a 0.5 click's)
struct VerbCore {
  static const int NB = 10, NTT = 300, N = 8;   // bins; taps per side (one per ms over 0 .. 300 ms)
  double sr = 44100;
  DelayLine in, ap[4], apE[2][4], line[N];
  double lp[N] = {}, hpS[N] = {}, hpo[2] = {}, sh[2] = {};
  double tapC[NTT][2], tapT[NTT][2], tapG[NTT][2], lateC = -1, lateT = 1;
  float sgn[NTT][2], jit[NTT][2];
  int apn[4] = {}, ape[4] = {}, dl[N] = {};
  double g3[N][3] = {}, cl = 0, ch = 0, hpc = 0, shc = 0, shg = 1, lg = 0, fec = 1, elp[2] = {}, wid = 1, gd = 0, pre = 1;
  double shgC = -1, lgC = 0, widC = 1, gdC = 0;   // (the gains glide, as the taps do)
  double fq[64][4] = {};   // (the band splits' one-pole low passes at 64 frequencies, for the loop-gain check)
  void init(double s, double fl = 300, double fh = 3500) {
    sr = s;
    in.init((int)(s * 1.6));
    static const double APL[4] = {0.0047, 0.0036, 0.0127, 0.0093}, APS[4] = {0.0011, 0.0017, 0.0023, 0.0031},
                        BASE[N] = {0.0397, 0.0461, 0.0523, 0.0587, 0.0641, 0.0719, 0.0787, 0.0853};
    for (int a = 0; a < 4; a++) {
      apn[a] = (int)lround(APL[a] * s); ap[a].init(apn[a] + 2);
      ape[a] = (int)lround(APS[a] * s); apE[0][a].init(ape[a] + 2); apE[1][a].init(ape[a] + 2);
    }
    for (int q = 0; q < N; q++) { dl[q] = (int)lround(BASE[q] * s); line[q].init(dl[q] + 2); }
    cl = 1 - exp(-kTwoPi * fl / s); ch = 1 - exp(-kTwoPi * fh / s); shc = 1 - exp(-kTwoPi * 3000.0 / s); hpc = 1 - exp(-kTwoPi * 5.0 / s);
    for (int f = 0; f < 64; f++) {   // (one-pole low passes at z = e^-jw: c / (1 - (1 - c) z), complex sums by hand)
      const double w = kTwoPi * 20.0 * pow(1000.0, f / 63.0) / s, cr = cos(w), ci = -sin(w);
      const double ar = 1 - (1 - cl) * cr, ai = -(1 - cl) * ci, an = ar * ar + ai * ai, br = 1 - (1 - ch) * cr, bi = -(1 - ch) * ci, bn = br * br + bi * bi;
      fq[f][0] = cl * ar / an; fq[f][1] = -cl * ai / an; fq[f][2] = ch * br / bn; fq[f][3] = -ch * bi / bn;
    }
    uint32_t r = 12345;   // the taps' fixed signs and placing (the design fits used the same sequence)
    for (int c = 0; c < 2; c++)
      for (int k = 0; k < NTT; k++) {
        r = r * 1664525u + 1013904223u; sgn[k][c] = (r >> 31) ? 1.f : -1.f;
        r = r * 1664525u + 1013904223u; jit[k][c] = (float)(((r >> 8) / 16777216.0 - 0.5) * 0.7);
        tapC[k][c] = -1;
      }
  }
  void set(const VerbParams& P) {
    static const double ED[NB + 1] = {0, 5, 10, 20, 35, 50, 75, 100, 150, 200, 300};
    const double maxT = in.size() - 8;
    for (int c = 0; c < 2; c++) {
      int k = 0;
      for (int j = 0; j < NB; j++) {
        const int nt = (int)(ED[j + 1] - ED[j]);
        const double g = P.eb[j] <= -150 ? 0.0 : sqrt(pow(10.0, 0.1 * P.eb[j]) / nt) / 0.5;
        for (int q = 0; q < nt; q++, k++) {
          const double t = ED[j] + (ED[j + 1] - ED[j]) * (q + 0.5 + jit[k][c]) / nt;
          tapT[k][c] = fmin(maxT, fmax(1.0, (P.pre + t) * 0.001 * sr + 1));
          tapG[k][c] = sgn[k][c] * g;
        }
      }
    }
    lateT = fmin(maxT, fmax(1.0, (P.pre + P.ld) * 0.001 * sr + 1));
    lg = P.lg; shg = P.shg; wid = P.w; gd = P.gd; pre = fmin(maxT, fmax(1.0, P.pre * 0.001 * sr + 1));
    fec = P.fe >= 20000 ? 1.0 : 1 - exp(-kTwoPi * P.fe / sr);
    const double rt[3] = {Clamp(P.rtl, 0.01, 200.0), Clamp(P.rtm, 0.01, 200.0), Clamp(P.rth, 0.01, 200.0)};
    for (int q = 0; q < N; q++) {
      for (int b = 0; b < 3; b++) g3[q][b] = pow(10.0, -3.0 * dl[q] / (sr * rt[b]));
      // the three bands' mix can overshoot near the splits when their losses differ a lot: keep every frequency's loop gain < 1
      double peak = 0;
      for (int f = 0; f < 64; f++) {
        const double Lr = fq[f][0], Li = fq[f][1], Sr = fq[f][2], Si = fq[f][3];
        const double hr = g3[q][0] * Lr + g3[q][1] * (Sr - Lr) + g3[q][2] * (1 - Sr), hi = g3[q][0] * Li + g3[q][1] * (Si - Li) - g3[q][2] * Si;
        peak = fmax(peak, sqrt(hr * hr + hi * hi));
      }
      if (peak > 0.9995) for (int b = 0; b < 3; b++) g3[q][b] *= 0.9995 / peak;
    }
  }
  void process(float* L, float* R, int n) {
    static const int s1[N] = {1, -1, 1, -1, 1, -1, 1, -1}, s2[N] = {1, 1, -1, -1, 1, 1, -1, -1};
    const double gk = GlideK(sr);
    for (int i = 0; i < n; i++) {
      in.push(0.5f * (L[i] + R[i]));
      double eo[2] = {0, 0};
      for (int k = 0; k < NTT; k++)
        for (int c = 0; c < 2; c++) {
          if (tapC[k][c] < 0) tapC[k][c] = tapT[k][c]; else tapC[k][c] += gk * (tapT[k][c] - tapC[k][c]);
          if (tapG[k][c] != 0) eo[c] += tapG[k][c] * in.tap((int)tapC[k][c]);   // (whole samples: a fractional read would dull them)
        }
      for (int c = 0; c < 2; c++) {   // the early part's light diffuser and low pass
        for (int a = 0; a < 4; a++) { const double dd = apE[c][a].tap(ape[a]), v = eo[c] + 0.5 * dd; apE[c][a].push(Flush((float)v)); eo[c] = dd - 0.5 * v; }
        elp[c] += fec * (eo[c] - elp[c]); eo[c] = elp[c];
      }
      if (lateC < 0) lateC = lateT; else lateC += gk * (lateT - lateC);
      if (shgC < 0) { shgC = shg; lgC = lg; widC = wid; gdC = gd; } else { shgC += gk * (shg - shgC); lgC += gk * (lg - lgC); widC += gk * (wid - widC); gdC += gk * (gd - gdC); }
      double u = lgC * in.tap((int)lateC);   // (the late gain at the network's input: a change never lifts what it already holds)
      for (int a = 0; a < 4; a++) { const double dd = ap[a].tap(apn[a]), v = u + 0.6 * dd; ap[a].push(Flush((float)v)); u = dd - 0.6 * v; }
      double o[N], s = 0, lL = 0, lR = 0;
      for (int q = 0; q < N; q++) {
        o[q] = line[q].tap(dl[q]);
        lp[q] += cl * (o[q] - lp[q]); hpS[q] += ch * (o[q] - hpS[q]);
        const double lo = lp[q], hi = o[q] - hpS[q], mid = o[q] - lo - hi;
        o[q] = g3[q][0] * lo + g3[q][1] * mid + g3[q][2] * hi;
        s += o[q];
      }
      s *= 2.0 / N;
      for (int q = 0; q < N; q++) { line[q].push(Flush((float)(o[q] - s + ((q & 1) ? -u : u)))); lL += s1[q] * o[q]; lR += s2[q] * o[q]; }
      double w[2] = {lL, lR};
      for (int c = 0; c < 2; c++) {   // the late part's high shelf, then the early part, a 5 Hz high pass
        sh[c] += shc * (w[c] - sh[c]); w[c] = sh[c] + shgC * (w[c] - sh[c]) + eo[c];
        hpo[c] += hpc * (w[c] - hpo[c]); w[c] -= hpo[c];
      }
      const double m = 0.5 * (w[0] + w[1]), d = 0.5 * (w[0] - w[1]) * widC, dr = gdC * in.tap((int)pre);
      L[i] = (float)(m + d + dr); R[i] = (float)(m - d + dr);
    }
  }
  void clear() {
    in.clear(); for (int a = 0; a < 4; a++) { ap[a].clear(); apE[0][a].clear(); apE[1][a].clear(); }
    for (int q = 0; q < N; q++) { line[q].clear(); lp[q] = hpS[q] = 0; }
    hpo[0] = hpo[1] = sh[0] = sh[1] = elp[0] = elp[1] = 0;
    for (int k = 0; k < NTT; k++) tapC[k][0] = tapC[k][1] = -1;
    lateC = -1; shgC = -1;
  }
};

// the measured reverbs' knob tables: a base setting's parameters plus, per knob, the change at each measured position
// (log decay times / log gains / ms / dB of the early bins' energies); between positions linear; knob changes add,
// plus, for the knob pairs that act together (11.6: up to two per reverb), the extra change measured at their combined
// settings, fading to nothing at the knobs' ends beyond the measured grid
static const int VNT = 20;   // (3 log decay times, delay, log gain, log shelf, log low pass, width, direct, 10 early bins, the bins' floor)
struct VKnob { int n; const float* x; const float* d; };
struct VPair { int ka, kb, na, nb; const float* xa; const float* xb; const float* d; };   // two knobs that act together: the extra change at each pair of positions
static void VerbSeg(const float* x, int n, double v, int& j, double& f) {
  v = Clamp(v, (double)x[0], (double)x[n - 1]); j = 0;
  while (j < n - 2 && v > x[j + 1]) j++;
  f = x[j + 1] > x[j] ? (v - x[j]) / (x[j + 1] - x[j]) : 0.0;
}
static void VerbTheta(const float* base, const VKnob* ks, int nk, const VPair* prs, int npr, const float* lo, const float* hi, const double* v, double* th) {
  for (int i = 0; i < VNT; i++) th[i] = base[i];
  for (int k = 0; k < nk; k++) {
    const VKnob& K = ks[k];
    int j; double f;
    VerbSeg(K.x, K.n, v[k], j, f);
    for (int i = 0; i < VNT; i++) th[i] += K.d[j * VNT + i] + (K.d[(j + 1) * VNT + i] - K.d[j * VNT + i]) * f;
  }
  for (int q = 0; q < npr; q++) {   // (11.6: several pairs)
    const VPair* pr = prs + q;
    int a, b; double fa, fb;
    VerbSeg(pr->xa, pr->na, v[pr->ka], a, fa); VerbSeg(pr->xb, pr->nb, v[pr->kb], b, fb);
    const float* d = pr->d;
    for (int i = 0; i < VNT; i++) {
      const double d0 = d[(a * pr->nb + b) * VNT + i] + (d[(a * pr->nb + b + 1) * VNT + i] - d[(a * pr->nb + b) * VNT + i]) * fb;
      const double d1 = d[((a + 1) * pr->nb + b) * VNT + i] + (d[((a + 1) * pr->nb + b + 1) * VNT + i] - d[((a + 1) * pr->nb + b) * VNT + i]) * fb;
      th[i] += d0 + (d1 - d0) * fa;
    }
  }
  for (int i = 0; i < VNT; i++) th[i] = Clamp(th[i], (double)lo[i], (double)hi[i]);   // (knobs combined: kept within the measured settings' range)
}
static void VerbFromTheta(const double* th, double pre, VerbParams& P) {
  P.rtl = exp(th[0]); P.rtm = exp(th[1]); P.rth = exp(th[2]); P.ld = Clamp(th[3], 0.0, 300.0); P.lg = exp(th[4]); P.shg = exp(th[5]);
  P.fe = exp(th[6]); P.w = Clamp(th[7], 0.0, 1.0); P.gd = th[8]; P.pre = pre;
  for (int i = 0; i < 10; i++) { const double e = pow(10.0, 0.1 * th[9 + i]) - th[19]; P.eb[i] = e > 1e-9 ? 10 * log10(e * 1e-3) : -200; }   // (dB of the bins' energies x1000 + the model's floor th[19])
}
static const float kHallBase[20] = {1.2352f, 1.0881f, 0.2788f, 200.0000f, -3.0310f, -0.0325f, 8.5172f, 1.0000f, 0.0000f, 7.1242f, 7.6727f, 6.9897f, 10.3223f, 9.8924f, 18.0890f, 12.0277f, 16.8297f, 11.3337f, 13.2048f, 5.0000f};
static const float kHall_ReverbTime_x[13] = {0.0000f, 0.0500f, 0.1000f, 0.1500f, 0.2000f, 0.3000f, 0.4000f, 0.5000f, 0.6000f, 0.7000f, 0.8000f, 0.9000f, 1.0000f};
static const float kHall_ReverbTime_d[260] = {-1.2288f, -1.1451f, -1.3910f, 0.0000f, -0.5571f, 0.6621f, 0.9555f, 0.0000f, 0.0000f, -0.1013f, -0.5325f, 0.0000f, -2.2059f, -0.9926f, -3.0640f, -2.0745f, -3.0792f, -3.8138f, -5.5901f, 0.0000f, -0.3952f, -0.5655f, -0.2186f, 0.0000f, -0.5159f, 1.3242f, -0.5108f, 0.0000f, 0.0000f, -0.0001f, -0.0623f, 0.0000f, 0.1127f, 0.3202f, 0.8909f, -0.3929f, 1.0888f, -3.4524f, -6.2151f, 0.0000f, -0.1660f, -0.3713f, -0.2987f, 0.0000f, -0.1417f, 0.6621f, 0.0000f, 0.0000f, 0.0000f, -0.0233f, -0.1355f, 0.0000f, -0.3598f, -0.3395f, -0.3344f, -0.4114f, -0.4601f, -1.3473f, -3.7095f, 0.0000f, -0.4370f, -0.0185f, -0.4724f, 0.0000f, 0.0900f, 0.3783f, 0.0000f, 0.0000f, 0.0000f, -0.0116f, -0.0674f, 0.0000f, -0.1278f, -0.2130f, -0.1794f, -0.2689f, -0.2632f, -0.7984f, -1.9708f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1952f, 0.3323f, -0.0592f, 0.0000f, 0.1642f, 0.0946f, 0.0000f, 0.0000f, 0.0000f, 0.0068f, 0.0520f, 0.0000f, 0.1507f, -0.1360f, -0.0113f, -0.2253f, -0.0844f, 0.3369f, 0.6917f, 0.0000f, 0.3295f, 0.6625f, 0.0595f, 0.0000f, 0.2620f, -0.2838f, 0.0000f, 0.0000f, 0.0000f, 0.0231f, 0.1519f, 0.0000f, 0.4581f, -0.1365f, 0.2467f, 0.1334f, 0.2872f, 1.0838f, 2.0684f, 0.0000f, 0.6003f, 0.9086f, 0.1159f, 0.0000f, 0.3126f, 0.0946f, -0.5108f, 0.0000f, 0.0000f, 0.1134f, 0.5799f, 0.0000f, 1.7935f, 0.5546f, 1.9670f, 1.2024f, 1.9217f, 2.7984f, 3.4518f, 0.0000f, 0.8235f, 1.2063f, 0.1800f, 0.0000f, 0.4254f, -0.0946f, -0.5108f, 0.0000f, 0.0000f, 0.1393f, 0.6911f, 0.0000f, 2.0822f, 0.2413f, 2.2226f, 1.5035f, 2.2577f, 3.5909f, 4.5984f, 0.0000f, 1.1829f, 1.4346f, 0.2942f, 0.0000f, 0.5052f, -0.1892f, -0.5108f, 0.0000f, 0.0000f, 0.1637f, 0.7744f, 0.0000f, 2.3901f, -0.0820f, 2.4211f, 1.4971f, 2.4777f, 3.9578f, 5.2622f, 0.0000f, 1.6465f, 1.7671f, 0.5128f, 0.0000f, 0.5850f, -0.2838f, -0.5108f, 0.0000f, 0.0000f, 0.1881f, 0.8576f, 0.0000f, 2.6981f, -0.4052f, 2.6196f, 1.4907f, 2.6978f, 4.3246f, 5.9260f, 0.0000f, 2.3868f, 2.3762f, 1.0079f, 0.0000f, 0.6648f, -0.3783f, -0.5108f, 0.0000f, 0.0000f, 0.2125f, 0.9409f, 0.0000f, 3.0060f, -0.7284f, 2.8180f, 1.4843f, 2.9178f, 4.6915f, 6.5898f, 0.0000f, 4.3020f, 4.1602f, 2.6779f, 0.0000f, 0.7446f, -0.4729f, -0.5108f, 0.0000f, 0.0000f, 0.2369f, 1.0241f, 0.0000f, 3.3140f, -1.0517f, 3.0165f, 1.4779f, 3.1378f, 5.0584f, 7.2536f, 0.0000f};
static const float kHall_Size_x[7] = {0.0000f, 0.1000f, 0.1500f, 0.2500f, 0.4944f, 0.7500f, 1.0000f};
static const float kHall_Size_d[140] = {-1.7939f, -1.7734f, -1.5516f, 0.0000f, -1.6195f, -2.2701f, 0.0000f, -0.0500f, 0.0000f, 1.0531f, 2.4156f, 0.0000f, 2.8572f, 11.3518f, -6.1956f, -0.7037f, -6.6663f, -3.8060f, -6.0165f, 0.0000f, -1.3153f, -1.1620f, -0.8291f, 0.0000f, -0.7185f, 1.4188f, 0.0000f, 0.0000f, 0.0000f, 0.5721f, 1.1703f, 0.0000f, 1.7254f, 7.4042f, 0.6893f, -5.0380f, -2.2731f, -4.3440f, -6.2151f, 0.0000f, -1.0189f, -0.9406f, -0.6254f, 0.0000f, -0.4814f, 0.9459f, 0.0000f, 0.0000f, 0.0000f, 0.3189f, 0.0747f, 3.3390f, -2.2092f, 5.7340f, 1.6214f, -5.0380f, -1.3268f, -1.9062f, -6.2151f, 0.0000f, -0.4462f, -0.5276f, -0.2583f, 0.0000f, -0.3769f, 0.7567f, 0.0000f, 0.0000f, 0.0000f, 0.0228f, 0.7734f, 0.0000f, 0.5352f, 2.4786f, 1.1338f, 1.0018f, -2.3344f, 1.0521f, -5.3262f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1559f, 0.3146f, 0.2583f, 0.0000f, 0.0911f, 0.1892f, 0.0000f, 0.0000f, 0.0000f, 0.0417f, -0.4856f, 0.0000f, -0.7355f, -0.3468f, -1.2545f, -5.0380f, 0.2594f, 1.8161f, -3.2591f, 0.0000f, 0.4249f, 0.6245f, 0.5126f, 0.0000f, -0.0162f, 0.1892f, 0.0000f, 0.0000f, 0.0000f, 0.0243f, -0.4803f, 0.0000f, -2.3005f, 0.8286f, -4.8154f, 3.4950f, -2.0768f, 2.1181f, -0.7981f, 0.0000f};
static const float kHall_Diffusion_x[3] = {0.0000f, 0.5745f, 1.0000f};
static const float kHall_Diffusion_d[60] = {-0.0333f, 0.0203f, -0.1831f, 0.0000f, 0.0026f, 0.6621f, -0.5108f, 0.0000f, 0.0000f, -0.1345f, -0.6830f, 0.2502f, 1.0871f, 0.3528f, 1.7122f, -3.5355f, 2.0470f, -0.2043f, -1.7828f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.1864f, 0.0766f, -0.2255f, 0.0000f, 0.0845f, 0.1892f, 0.0000f, 0.0000f, 0.0000f, 0.3114f, -0.1211f, 0.0000f, 0.4465f, 4.7199f, -4.2682f, 4.3508f, -2.0121f, 1.4455f, -0.8774f, 0.0000f};
static const float kHall_Shape_x[5] = {0.0000f, 0.2882f, 0.5000f, 0.7500f, 1.0000f};
static const float kHall_Shape_d[100] = {-0.2342f, 0.0632f, -0.2740f, 0.0000f, 0.1630f, 0.2838f, 0.0000f, 0.0000f, 0.0000f, -0.0854f, -0.4966f, 0.0000f, -1.4723f, 0.7573f, 0.3520f, 0.2472f, 0.2753f, -0.0222f, -0.6378f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0226f, 0.1120f, 0.1295f, 0.0000f, -0.1687f, -1.3242f, 0.0000f, 0.0000f, 0.0000f, 0.0121f, 1.1812f, 0.0000f, 2.1175f, -2.7621f, -1.0738f, -0.7779f, -0.9868f, 0.2235f, -0.1201f, 0.0000f, -0.0177f, 0.2006f, -0.1290f, 0.0000f, -0.2574f, -0.3783f, -0.5108f, 0.0000f, 0.0000f, -0.0804f, 3.4709f, 0.0000f, 4.6359f, -2.9027f, -2.6901f, -0.4217f, -1.9697f, 1.7139f, -1.3974f, 0.0000f, -0.0744f, 0.2647f, -0.1107f, 0.0000f, -0.3431f, -1.1350f, -0.5108f, 0.0000f, 0.0000f, -0.1130f, 3.8878f, 0.6448f, 5.0007f, -2.9027f, -4.6649f, -0.9072f, -3.3964f, 1.8150f, -1.8120f, 0.0000f};
static const float kHall_Spread_x[7] = {0.0000f, 0.0500f, 0.1379f, 0.3000f, 0.5000f, 0.7500f, 1.0000f};
static const float kHall_Spread_d[140] = {-0.1448f, -0.0947f, -0.0723f, 0.0000f, 0.9699f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.6244f, -0.3925f, 1.3944f, -3.3326f, -1.4248f, -11.0993f, -4.1510f, -7.9612f, -1.3378f, -6.2151f, 0.0000f, -0.1746f, 0.0038f, -0.1081f, 0.0000f, -0.0231f, 0.4729f, 0.0000f, 0.0000f, 0.0000f, 0.5099f, -0.6830f, 5.7477f, 5.2734f, -2.9027f, -1.2187f, -1.1622f, -2.3053f, -0.5446f, -1.5466f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.1412f, 0.0675f, -0.1843f, 0.0000f, 0.1223f, 0.2838f, 0.0000f, 0.0000f, 0.0000f, -0.0751f, -0.6806f, 0.6248f, -1.5534f, -2.9027f, -7.5405f, -3.5473f, 2.7757f, 2.9367f, -0.7217f, 0.0000f, -0.1154f, 0.1870f, -0.1953f, 0.0000f, 0.1945f, 0.2838f, 0.0000f, 0.0000f, 0.0000f, -0.1190f, -0.6830f, 0.3198f, -2.6178f, -1.2434f, -10.0738f, -3.8623f, -6.2935f, 7.1112f, 3.9449f, 0.0000f, -0.2579f, 0.0864f, -0.2166f, 0.0000f, 0.5372f, 0.1892f, 0.0000f, 0.0000f, 0.0000f, -0.1193f, -0.6830f, 0.1167f, -2.8972f, -2.5479f, -8.6589f, -4.9154f, -8.1918f, -0.0205f, 5.9184f, 0.0000f, -0.2638f, 0.1175f, -0.2575f, 0.0000f, 1.1481f, -0.2838f, 0.0000f, 0.0000f, 0.0000f, -0.1141f, -0.6830f, 0.0738f, -3.0170f, -2.4281f, -9.1210f, -3.1101f, -8.9198f, -1.4676f, -6.2151f, 0.0000f};
static const VKnob kHallKnobs[5] = {{13, kHall_ReverbTime_x, kHall_ReverbTime_d}, {7, kHall_Size_x, kHall_Size_d}, {3, kHall_Diffusion_x, kHall_Diffusion_d}, {5, kHall_Shape_x, kHall_Shape_d}, {7, kHall_Spread_x, kHall_Spread_d}};
static const float kHallLo[20] = {-0.9587f, -1.0853f, -2.3246f, 0.0000f, -5.0506f, -2.7026f, 5.8146f, 0.0000f, -0.2000f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 4.1483f, 3.9897f, 3.9897f, 5.0000f};
static const float kHallHi[20] = {5.2983f, 5.7815f, 5.2983f, 300.0000f, -1.3256f, 1.7863f, 9.8727f, 1.0000f, 0.2000f, 15.0720f, 17.4113f, 18.9277f, 25.0963f, 24.2442f, 33.5994f, 21.9210f, 32.5006f, 28.2331f, 32.5273f, 5.0000f};
static const float kHall_Pair0A[5] = {0.0000f, 0.2882f, 0.5000f, 0.7500f, 1.0000f};
static const float kHall_Pair0B[5] = {0.0000f, 0.1379f, 0.5000f, 0.7500f, 1.0000f};
static const float kHall_Pair0D[500] = {0.1645f, 0.0356f, 0.1776f, 0.0000f, -0.1195f, -0.1892f, 0.0000f, 0.0000f, 0.0000f, -0.4867f, 0.3008f, -1.1634f, 1.4723f, -2.0000f, -0.0405f, -0.9940f, -0.5499f, -0.1753f, 0.6378f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.3069f, -0.0661f, 0.5319f, 0.0000f, -0.2437f, -0.3783f, 0.0000f, 0.0000f, 0.0000f, 0.0868f, 0.4966f, 0.0732f, 0.9753f, -2.4165f, -0.7387f, -0.6008f, -0.1358f, 0.7123f, 1.6154f, 0.0000f, 0.2162f, -0.1007f, 0.2868f, 0.0000f, -0.1258f, -0.1892f, 0.0000f, 0.0000f, 0.0000f, 0.0702f, 0.4966f, 0.0727f, 1.3902f, -1.1121f, -2.2446f, -0.3698f, -0.9402f, 0.1311f, 0.9317f, 0.0000f, 0.2011f, -0.2003f, 0.4900f, 0.0000f, -0.1884f, -0.1892f, 0.4700f, 0.0000f, 0.0000f, 0.0803f, 0.4966f, -0.0183f, 1.3925f, -0.8613f, -2.2274f, -1.8848f, -1.0370f, -0.9812f, 0.6378f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0409f, -0.1066f, -0.0159f, 0.0000f, 0.0824f, 0.9459f, 0.0000f, 0.0000f, 0.0000f, 1.4150f, -0.4953f, 2.2339f, -0.8085f, 4.8298f, 1.0738f, 2.2795f, 2.0657f, 0.5004f, 0.1201f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0286f, -0.1362f, -0.1298f, 0.0000f, 0.0890f, 1.1350f, 0.0000f, 0.0000f, 0.0000f, -0.0176f, -1.1812f, -0.1122f, -1.2139f, 5.0433f, 1.9392f, 1.5735f, 1.0134f, -1.6483f, -1.0685f, 0.0000f, -0.0250f, -0.0979f, -0.0578f, 0.0000f, 0.0419f, 0.9459f, 0.0000f, 0.0000f, 0.0000f, -0.0167f, -1.1812f, -0.0355f, -2.2467f, 3.8872f, 3.6690f, 1.2141f, 2.2222f, -0.3948f, -0.6811f, 0.0000f, 0.0389f, -0.2311f, 0.1250f, 0.0000f, -0.1169f, 1.3242f, 0.0000f, 0.0000f, 0.0000f, -0.0196f, -1.1812f, -0.0273f, -2.2321f, 2.5918f, 3.5319f, 2.8969f, 2.1937f, 0.2622f, 1.2693f, 0.0000f, 0.2280f, -0.1288f, 0.0842f, 0.0000f, -0.1649f, -0.5675f, 0.5108f, 0.0000f, 0.0000f, 2.6855f, -2.0892f, 3.9581f, -2.4303f, 6.4886f, 2.6901f, 3.1712f, 3.6136f, -1.1766f, 1.3974f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0557f, -0.1233f, 0.1656f, 0.0000f, 0.0322f, -2.1755f, 0.5108f, 0.0000f, 0.0000f, 0.0676f, -3.4709f, -0.2607f, -2.5931f, 7.4160f, 4.2747f, 2.3163f, 2.1778f, -6.1456f, -1.7163f, 0.0000f, 0.0954f, -0.1201f, 0.2390f, 0.0000f, -0.1035f, -1.8917f, 0.5108f, 0.0000f, 0.0000f, 0.0681f, -3.4709f, -0.0939f, -4.9838f, 5.3200f, 7.6475f, 0.9083f, 4.6605f, -2.2468f, -2.2353f, 0.0000f, 0.1171f, -0.3308f, 0.3523f, 0.0000f, -0.3917f, -0.2838f, 0.5108f, 0.0000f, 0.0000f, 0.0634f, -3.4709f, -0.0617f, -4.8987f, 2.5088f, 7.1834f, 4.2894f, 4.4370f, -0.6192f, 6.4599f, 0.0000f, 0.2807f, 0.1276f, 1.0179f, 0.0000f, -0.8614f, -1.1350f, 0.0000f, 0.0000f, 0.0000f, 4.4365f, -1.7144f, 5.3325f, -1.2846f, 8.5954f, 4.6649f, 5.2029f, 6.6478f, 0.0665f, 3.2325f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1149f, -0.2410f, 0.2228f, 0.0000f, -0.0119f, 0.0946f, 0.0000f, 0.0000f, 0.0000f, 0.0975f, -3.8878f, -0.9645f, -1.5034f, 9.4092f, 7.7482f, 4.1047f, 4.9045f, -7.0266f, -1.7424f, 0.0000f, 0.2122f, -0.2372f, 0.3114f, 0.0000f, -0.1961f, -0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0978f, -3.8878f, -0.7615f, -5.4361f, 6.7173f, 11.6826f, 2.4494f, 7.6387f, -1.3124f, -3.2229f, 0.0000f, 0.2488f, -0.3165f, 0.4712f, 0.0000f, -0.7060f, 0.2838f, 0.0000f, 0.0000f, 0.0000f, 0.0927f, -3.8878f, -0.7185f, -5.3163f, 2.4281f, 11.0125f, 6.6127f, 7.2615f, 0.5539f, 8.2686f, 0.0000f};
static const float kHall_Pair1A[6] = {0.0000f, 0.1000f, 0.2500f, 0.4944f, 0.7500f, 1.0000f};
static const float kHall_Pair1B[6] = {0.0000f, 0.0500f, 0.1379f, 0.3000f, 0.7500f, 1.0000f};
static const float kHall_Pair1D[720] = {0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1914f, -0.0305f, 0.0687f, 0.0000f, -0.0323f, -0.4729f, 0.0000f, 0.0000f, 0.0000f, 1.1335f, 1.0893f, 2.9223f, 1.2936f, -7.4042f, -2.1554f, 5.0818f, 1.4106f, 0.5446f, 1.5466f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.2250f, -0.0196f, -1.1901f, 0.0000f, 0.8583f, -0.4729f, 0.0000f, 0.0000f, 0.0000f, -0.3621f, -1.1727f, 1.6254f, -1.9303f, -7.4042f, 1.6922f, 15.4786f, 1.3187f, -2.9367f, 0.7217f, 0.0000f, 0.3307f, -0.0257f, 0.3800f, 0.0000f, 0.4374f, -0.9459f, 0.0000f, 0.0000f, 0.0000f, -0.5216f, -1.1703f, 0.2516f, -1.4729f, -5.3334f, -2.3368f, 7.6706f, 8.4404f, 6.4277f, 6.8843f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0170f, -0.1543f, 0.0804f, 0.0000f, 0.0378f, -0.0946f, -0.5108f, 0.0000f, 0.0000f, 1.0844f, -0.7734f, 3.1903f, 1.6595f, 2.8254f, 0.3512f, -4.8777f, 3.7970f, 0.6925f, 0.6577f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0904f, 0.0651f, 0.1662f, 0.0000f, -0.0075f, -0.3783f, 0.0000f, 0.0000f, 0.0000f, -0.0170f, -0.7758f, 1.2178f, -1.7101f, -0.1644f, -2.2731f, 5.1989f, 2.8464f, -3.0500f, 2.5129f, 0.0000f, 0.4292f, 0.1401f, 0.2149f, 0.0000f, 0.0769f, -0.8513f, 0.0000f, 0.0000f, 0.0000f, -0.0297f, -0.7734f, 0.0436f, -0.2806f, -1.7248f, -1.6807f, -1.1245f, 5.2039f, 2.3168f, 6.4869f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0829f, 0.0208f, 0.0598f, 0.0000f, 0.0077f, -0.3783f, 0.0000f, 0.0000f, 0.0000f, -0.6295f, 0.4856f, -2.5554f, -0.1498f, 7.6214f, -8.6261f, 10.4432f, -1.7826f, -0.0233f, -1.4093f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1764f, -0.0514f, 0.2331f, 0.0000f, -0.0980f, -0.3783f, 0.0000f, 0.0000f, 0.0000f, -0.0906f, 0.4832f, -0.1830f, -0.1915f, 1.6684f, -0.3945f, 6.8261f, -2.1553f, 0.1336f, 4.2750f, 0.0000f, 0.2198f, 0.0097f, 0.1394f, 0.0000f, -0.0787f, -0.2838f, 0.0000f, 0.0000f, 0.0000f, -0.0468f, 0.4856f, -0.1044f, 0.6212f, 0.6891f, 0.1294f, 6.1957f, -0.5521f, -3.3136f, 1.2179f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f};
static const VPair kHallPairs[2] = {{3, 4, 5, 5, kHall_Pair0A, kHall_Pair0B, kHall_Pair0D}, {1, 4, 6, 6, kHall_Pair1A, kHall_Pair1B, kHall_Pair1D}};
static const float kPlateBase[20] = {0.0271f, 0.0439f, -0.0431f, 200.0000f, -2.8399f, 1.2444f, 8.9872f, 1.0000f, 0.0000f, 7.1011f, 10.5341f, 14.2493f, 16.6935f, 6.9897f, 20.7233f, 17.9008f, 17.5577f, 14.7720f, 6.9897f, 5.0000f};
static const float kPlate_ReverbTime_x[13] = {0.0000f, 0.0500f, 0.1000f, 0.1500f, 0.2000f, 0.3000f, 0.4000f, 0.5000f, 0.6000f, 0.7000f, 0.8000f, 0.9000f, 1.0000f};
static const float kPlate_ReverbTime_d[260] = {-0.5419f, -0.5680f, -0.3697f, 0.0000f, -0.1582f, 0.1419f, 0.4855f, 0.0000f, 0.0000f, -0.0486f, -0.4602f, -1.2628f, -0.2629f, 0.0000f, -0.9416f, -0.4820f, -1.1641f, -0.2123f, 0.0000f, 0.0000f, -0.4087f, -0.4797f, -0.3496f, 0.0000f, -0.1226f, -0.0473f, 0.4855f, 0.0000f, 0.0000f, -0.0272f, -0.5646f, -0.7679f, -0.9666f, 0.0000f, -1.1136f, -0.8320f, -1.5642f, 0.0432f, 0.0000f, 0.0000f, -0.4054f, -0.3033f, -0.2299f, 0.0000f, -0.1456f, 0.0473f, 0.4855f, 0.0000f, 0.0000f, -0.0440f, -0.5356f, -1.1338f, -0.5504f, 0.0000f, -1.0330f, -1.0682f, -1.0986f, -0.5276f, 0.0000f, 0.0000f, -0.2489f, -0.1560f, -0.1234f, 0.0000f, -0.0331f, -0.3311f, 0.4855f, 0.0000f, 0.0000f, -0.0444f, -0.4692f, -1.1269f, -0.3493f, 0.0000f, -0.8467f, -0.7172f, -0.9122f, 0.0003f, 2.4006f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.5425f, 0.3401f, 0.1995f, 0.0000f, 0.0638f, 0.1419f, -0.4700f, 0.0000f, 0.0000f, 0.0073f, 0.5810f, 0.3675f, 1.3184f, 0.0000f, 1.0377f, 0.6344f, 1.4506f, -0.6791f, 0.0000f, 0.0000f, 0.8084f, 0.7920f, 0.3315f, 0.0000f, 0.3015f, -0.3311f, -0.4700f, 0.0000f, 0.0000f, 0.0253f, 0.8819f, 0.8864f, 1.8208f, 0.0000f, 1.3418f, 1.4919f, 1.0289f, 2.0354f, 0.0000f, 0.0000f, 1.1233f, 1.2011f, 0.6644f, 0.0000f, 0.3435f, -0.5202f, -0.4700f, 0.0000f, 0.0000f, 0.0249f, 0.9153f, 0.8597f, 1.8759f, 0.0000f, 1.4976f, 1.6932f, 1.1156f, 2.4554f, 1.7039f, 0.0000f, 1.4607f, 1.5766f, 0.8677f, 0.0000f, 0.4323f, -0.7094f, -0.4700f, 0.0000f, 0.0000f, 0.0404f, 0.8808f, 1.1490f, 1.4929f, 0.0000f, 1.2847f, 1.5220f, 0.7361f, 2.5506f, 7.7470f, 0.0000f, 1.9252f, 2.0699f, 1.1920f, 0.0000f, 0.5199f, -0.9932f, -0.4700f, 0.0000f, 0.0000f, 0.0724f, 1.1351f, 1.6356f, 1.7897f, 0.0000f, 1.7034f, 2.1915f, 0.9366f, 3.1672f, 10.8744f, 0.0000f, 2.2624f, 2.4662f, 1.3518f, 0.0000f, 0.6013f, -1.0877f, -0.4700f, 0.0000f, 0.0000f, 0.0688f, 1.2553f, 1.6746f, 2.0154f, 0.0000f, 1.9822f, 1.9525f, 1.6784f, 3.1346f, 11.9963f, 0.0000f, 2.6336f, 2.8964f, 1.5455f, 0.0000f, 0.6828f, -1.1823f, -0.4700f, 0.0000f, 0.0000f, 0.0652f, 1.3754f, 1.7136f, 2.2412f, 0.0000f, 2.2610f, 1.7136f, 2.4203f, 3.1020f, 13.1182f, 0.0000f, 3.0508f, 3.3728f, 1.7853f, 0.0000f, 0.7642f, -1.2769f, -0.4700f, 0.0000f, 0.0000f, 0.0615f, 1.4956f, 1.7526f, 2.4669f, 0.0000f, 2.5398f, 1.4746f, 3.1621f, 3.0694f, 14.2401f, 0.0000f};
static const float kPlate_Size_x[5] = {0.0000f, 0.2500f, 0.3100f, 0.7500f, 1.0000f};
static const float kPlate_Size_d[100] = {0.0190f, 0.0110f, -0.0561f, 0.0000f, -0.2795f, 0.0473f, 0.0000f, 0.0000f, 0.0000f, 0.5377f, 7.7434f, -7.2596f, 3.3304f, 11.5353f, -1.1611f, -4.7694f, -0.5787f, -2.4365f, 0.0000f, 0.0000f, -0.0522f, -0.0339f, -0.0000f, 0.0000f, -0.0544f, 0.0473f, 0.0000f, 0.0000f, 0.0000f, -0.1114f, 1.3446f, 0.0675f, 1.2642f, 0.0000f, 0.7263f, -1.6559f, 0.4145f, -1.5746f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0168f, 0.0541f, 0.1823f, 0.0000f, 0.4613f, -0.2365f, -0.4700f, 0.0000f, 0.0000f, -0.1114f, -2.7075f, -5.7408f, 0.0728f, 8.4959f, -5.9040f, 1.2917f, 3.3748f, 3.0000f, 0.0000f, 0.0000f, 0.1087f, 0.0375f, 0.2958f, 0.0000f, 0.7529f, -0.7094f, 0.0000f, 0.0000f, 0.0000f, -0.1114f, -3.5443f, -5.9309f, -3.6979f, 9.1834f, -10.4153f, -2.4446f, 2.1271f, 3.5332f, 0.0000f, 0.0000f};
static const float kPlate_Diffusion_x[3] = {0.0000f, 0.5571f, 1.0000f};
static const float kPlate_Diffusion_d[60] = {-0.0345f, 0.0000f, 0.0000f, 0.0000f, 0.0195f, 0.0473f, 0.0000f, 0.0000f, 0.0000f, -0.1113f, -3.5444f, -4.2347f, -0.0943f, 0.0000f, -0.0466f, 0.7480f, -0.6704f, -0.0714f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0345f, 0.0220f, -0.0183f, 0.0000f, -0.0097f, 0.0473f, 0.0000f, 0.0000f, 0.0000f, 0.0031f, 3.7665f, -7.2596f, 0.9583f, 0.0000f, -0.1370f, -1.0884f, 0.5151f, -0.4641f, 0.0000f, 0.0000f};
static const float kPlate_Spread_x[4] = {0.0000f, 0.5000f, 0.5153f, 1.0000f};
static const float kPlate_Spread_d[80] = {0.0496f, 0.0220f, -0.0022f, 0.0000f, -0.1707f, 0.1419f, 0.0000f, 0.0000f, 0.0000f, 0.0035f, -0.0965f, 0.0990f, -0.3976f, 0.0000f, 0.0107f, -1.4113f, -0.5955f, -4.0135f, 0.0000f, 0.0000f, 0.0000f, -0.0112f, 0.0000f, 0.0000f, -0.0048f, 0.0473f, 0.0000f, 0.0000f, 0.0000f, -0.0084f, 0.0232f, -0.2041f, 0.2425f, 0.0000f, 0.0388f, 0.1839f, 0.0767f, -0.3028f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0522f, -0.0225f, -0.0183f, 0.0000f, 0.2239f, 0.1419f, -0.4700f, 0.0000f, 0.0000f, 0.0977f, 0.6296f, 1.3785f, 1.1084f, 0.0000f, 1.2498f, 1.1454f, 3.3953f, 3.9104f, 0.0000f, 0.0000f};
static const VKnob kPlateKnobs[4] = {{13, kPlate_ReverbTime_x, kPlate_ReverbTime_d}, {5, kPlate_Size_x, kPlate_Size_d}, {3, kPlate_Diffusion_x, kPlate_Diffusion_d}, {4, kPlate_Spread_x, kPlate_Spread_d}};
static const float kPlateLo[20] = {-0.9148f, -0.9241f, -0.8128f, 0.0000f, -3.6636f, -0.3379f, 8.1172f, 0.0000f, -0.2000f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 7.3081f, 4.0264f, 10.6593f, 7.7585f, 3.9897f, 5.0000f};
static const float kPlateHi[20] = {5.2983f, 8.2773f, 5.2983f, 300.0000f, -1.4890f, 1.7863f, 9.8727f, 1.0000f, 0.2000f, 10.6743f, 21.4482f, 20.9674f, 23.2373f, 23.7472f, 25.8688f, 23.3504f, 24.1292f, 22.9493f, 22.6503f, 5.0000f};
static const float kPlate_Pair0A[5] = {0.0000f, 0.1500f, 0.3100f, 0.7500f, 1.0000f};
static const float kPlate_Pair0B[4] = {0.0000f, 0.3000f, 0.5153f, 1.0000f};
static const float kPlate_Pair0D[400] = {0.0001f, 0.0061f, -0.0012f, 0.0000f, 0.0266f, -0.0473f, 0.0000f, 0.0000f, 0.0000f, -0.0140f, 0.0336f, -0.0990f, -0.0686f, -0.2729f, -0.6356f, -2.5819f, -1.0554f, 3.0864f, 0.0000f, 0.0000f, 0.0268f, 0.0197f, 0.0159f, 0.0000f, -0.0332f, 0.0095f, 0.0000f, 0.0000f, 0.0000f, -0.0008f, -0.0084f, 0.0828f, 0.2270f, -0.5717f, 0.3453f, -5.6508f, -0.4563f, 1.0984f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0866f, 0.0002f, 0.0183f, 0.0000f, 0.0505f, -0.6148f, 0.4700f, 0.0000f, 0.0000f, -0.0623f, -0.4590f, -1.3785f, -1.6284f, 1.0685f, -1.4705f, 4.6008f, -1.3043f, -2.1450f, 3.5242f, 0.0000f, -0.0091f, -0.0172f, 0.0032f, 0.0000f, 0.0018f, -0.4256f, 0.4855f, 0.0000f, 0.0000f, 0.1776f, -2.3284f, 5.0706f, -11.3968f, 7.8247f, -4.4151f, 2.2383f, -3.3202f, 2.5995f, 0.7769f, 0.0000f, -0.0132f, -0.0316f, 0.0049f, 0.0000f, 0.0039f, -0.9364f, 0.4855f, 0.0000f, 0.0000f, 0.1906f, -2.2715f, 5.1993f, -11.7809f, 8.1174f, -4.4776f, 2.0673f, -2.9226f, 1.3313f, 3.5136f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0759f, 0.0604f, -0.0407f, 0.0000f, 0.1047f, -0.4256f, 0.4700f, 0.0000f, 0.0000f, 0.2431f, -2.1355f, 5.2029f, -12.9029f, 9.1434f, -3.8885f, 2.8585f, -1.0639f, -0.1883f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0153f, 0.0019f, -0.0120f, 0.0000f, -0.2025f, 0.2365f, 0.0000f, 0.0000f, 0.0000f, -0.0035f, 0.0282f, -0.2290f, 0.0457f, -0.1025f, -1.6108f, 1.0570f, 0.5871f, 0.7956f, 0.0000f, 0.0000f, 0.0130f, 0.0247f, -0.0144f, 0.0000f, -0.1344f, 0.1040f, 0.0000f, 0.0000f, 0.0000f, 0.0036f, -0.0025f, 0.0309f, -0.1228f, -0.1165f, -0.8073f, 0.3733f, 0.1843f, 0.4453f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0687f, 0.0119f, -0.0282f, 0.0000f, 0.2657f, -0.5202f, 0.4700f, 0.0000f, 0.0000f, -0.0977f, -0.5474f, -1.2340f, -0.7074f, 0.7680f, -2.6071f, -0.4834f, -3.1985f, -1.7331f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f};
static const VPair kPlatePairs[1] = {{1, 3, 5, 4, kPlate_Pair0A, kPlate_Pair0B, kPlate_Pair0D}};
static const float kRoomBase[20] = {-0.3537f, -0.3790f, -0.4358f, 200.0000f, -3.8268f, -2.3026f, 8.0064f, 0.9000f, 0.0000f, 7.6032f, 17.6921f, 14.7602f, 15.6198f, 6.9897f, 17.2697f, 14.1249f, 12.6798f, 12.1659f, 10.7343f, 5.0000f};
static const float kRoom_ReverbTime_x[13] = {0.0000f, 0.0500f, 0.1000f, 0.1500f, 0.2000f, 0.3000f, 0.4000f, 0.5000f, 0.6000f, 0.7000f, 0.8000f, 0.9000f, 1.0000f};
static const float kRoom_ReverbTime_d[260] = {-0.0525f, -0.0516f, 0.0230f, 0.0000f, -0.0766f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0070f, -0.5209f, 0.4735f, 0.0147f, 0.0000f, 0.0665f, -0.1914f, 0.4061f, -0.1532f, 0.1172f, 0.0000f, -0.0525f, -0.0516f, 0.0230f, 0.0000f, -0.0702f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0013f, -0.5870f, 1.1865f, -1.4227f, 5.4573f, -0.8014f, 0.7703f, -0.1935f, -0.0050f, 0.0266f, 0.0000f, -0.0279f, -0.0568f, 0.0368f, 0.0000f, -0.0710f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0006f, -0.3694f, 0.4142f, 0.0190f, 0.0000f, 0.0694f, 0.0704f, 0.2609f, -0.0665f, 0.0273f, 0.0000f, 0.0168f, -0.0165f, -0.0037f, 0.0000f, -0.0330f, 0.0000f, 0.0000f, 0.0500f, 0.0000f, -0.0396f, -0.4559f, 0.0586f, -0.1526f, 0.0000f, -0.1144f, -0.3381f, 0.1509f, -0.3117f, -0.1578f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1569f, 0.1408f, -0.0026f, 0.0000f, 0.1310f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0087f, -0.2846f, 1.6504f, -8.6301f, 9.4417f, -3.4185f, 1.9320f, -1.3128f, 0.3285f, -0.0274f, 0.0000f, 0.4304f, 0.3419f, 0.1696f, 0.0000f, 0.2223f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1379f, -0.3568f, 1.7216f, -8.6301f, 9.4599f, -3.4251f, 2.0301f, -1.6772f, 0.2498f, -0.0034f, 0.0000f, 0.6832f, 0.7052f, 0.2343f, 0.0000f, 0.3554f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0076f, -0.3933f, 0.6414f, 0.0662f, 0.0000f, 0.1323f, 0.0679f, 0.2342f, -0.0427f, 0.2322f, 0.0000f, 1.3748f, 1.4694f, 0.4225f, 0.0000f, 0.2875f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0086f, -0.5114f, 1.2330f, -1.1217f, 5.1321f, -0.5832f, 0.7174f, 0.1017f, 0.0078f, 0.3310f, 0.0000f, 1.1535f, 1.4913f, 0.1791f, 0.0000f, 0.4342f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0168f, -0.2514f, 0.5300f, 0.1726f, 0.0000f, 0.2203f, 0.2440f, 0.2513f, 0.0661f, 0.5320f, 0.0000f, 1.4532f, 1.8164f, 0.2760f, 0.0000f, 0.5834f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0333f, -0.2584f, 0.8194f, 0.1206f, 1.0575f, 0.2424f, 0.2225f, 0.3375f, 0.2022f, 0.5140f, 0.0000f, 1.6967f, 2.2180f, -0.0089f, 0.0000f, 0.9228f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1980f, -0.2380f, 1.9692f, -8.6301f, 9.7049f, -3.1921f, 2.2026f, -1.4479f, 0.4986f, 0.2161f, 0.0000f, 2.0746f, 2.5179f, 0.0738f, 0.0000f, 0.9501f, 1.3242f, 0.0000f, 0.0000f, 0.0000f, 0.0565f, 0.2382f, 0.1737f, -8.6301f, 9.7892f, -3.2023f, 2.0622f, -1.3168f, 0.4186f, -0.7120f, 0.0000f};
static const float kRoom_Size_x[6] = {0.0000f, 0.1500f, 0.2500f, 0.3100f, 0.7500f, 1.0000f};
static const float kRoom_Size_d[120] = {-0.1414f, -0.2483f, -0.9730f, 0.0000f, -0.8333f, 0.0000f, 0.0000f, 0.1000f, 0.0000f, 12.5794f, -10.7024f, 1.9965f, 0.5839f, 0.0000f, -3.8375f, -4.2400f, -3.2014f, -4.6029f, -3.4741f, 0.0000f, -0.0729f, -0.2782f, -0.3541f, 0.0000f, -0.7035f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 6.0401f, -0.7511f, 0.5924f, 0.9175f, 4.4248f, -0.2702f, -7.1352f, 0.9887f, -3.6774f, -2.7117f, 0.0000f, -0.1454f, -0.1370f, -0.0501f, 0.0000f, -0.4767f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 3.7029f, 0.4057f, -7.7705f, 2.1186f, 3.4629f, -0.7578f, -1.6064f, 0.9470f, -1.0966f, -1.2206f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.5937f, 0.6767f, 0.7292f, 0.0000f, 0.8153f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0339f, -8.6791f, 1.9915f, -2.0305f, 8.9299f, -10.2800f, 1.1073f, 3.2531f, 3.4647f, 1.8941f, 0.0000f, 1.1186f, 1.3264f, 1.1715f, 0.0000f, 0.6494f, 0.0000f, 0.0000f, 0.0500f, 0.0000f, -0.5735f, -10.7024f, -3.4112f, 1.2230f, 0.0000f, -1.0017f, -3.4752f, 4.0342f, 2.3250f, 4.9823f, 0.0000f};
static const float kRoom_Diffusion_x[4] = {0.0000f, 0.2593f, 0.6000f, 1.0000f};
static const float kRoom_Diffusion_d[80] = {0.0056f, 0.0225f, 0.0361f, 0.0000f, 0.0193f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.6135f, -10.6905f, 4.3458f, -8.6301f, 9.6683f, -2.9807f, 2.3790f, -1.2018f, 0.6880f, 0.2824f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0305f, -0.0120f, 0.0183f, 0.0000f, 0.0333f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 7.2227f, -3.1946f, -0.0730f, 0.4758f, 0.0000f, 0.4492f, -0.4439f, 0.7151f, -0.0432f, 0.1033f, 0.0000f, -0.0259f, -0.0006f, 0.0024f, 0.0000f, 0.0657f, 0.0000f, 0.0000f, 0.0500f, 0.0000f, 9.6430f, -10.7024f, -2.8338f, 1.4203f, 0.0000f, 0.2572f, -1.0922f, 1.2386f, -0.6106f, 0.0480f, 0.0000f};
static const float kRoom_Spread_x[8] = {0.0000f, 0.1000f, 0.2000f, 0.3000f, 0.4000f, 0.5000f, 0.7055f, 1.0000f};
static const float kRoom_Spread_d[160] = {0.0000f, 0.0000f, 0.0000f, 0.0000f, -4.0000f, 0.0000f, 0.0000f, 0.1000f, 0.0000f, -0.0847f, -0.4683f, -0.4361f, -0.3853f, 0.0000f, -0.1296f, -5.4286f, -5.6901f, -5.1762f, -3.7446f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -2.3210f, 3.6889f, 0.0000f, 0.1000f, 0.0000f, -0.0929f, -0.4868f, -0.4688f, -0.4034f, 0.0000f, 0.0203f, -7.1352f, -4.6941f, -5.1762f, -3.7446f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -1.4278f, 3.4051f, 0.0000f, 0.1000f, 0.0000f, -0.0849f, -0.4850f, -0.4374f, -0.4005f, 0.0000f, 0.0595f, -7.1352f, -3.9643f, -4.7907f, -3.7446f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.7428f, 2.1755f, 0.0000f, 0.1000f, 0.0000f, -0.0902f, -0.4574f, -0.4387f, -0.3709f, 0.0000f, -0.3552f, -2.9614f, -4.7924f, -3.6690f, -3.0205f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.2912f, 0.0000f, 0.0000f, 0.1000f, 0.0000f, -0.0822f, -0.4488f, -0.4197f, -0.3657f, 0.0000f, -0.3489f, -2.4054f, -3.6277f, -2.8670f, -2.3317f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.1145f, 0.0000f, 0.0000f, 0.0500f, 0.0000f, -0.0494f, -0.2323f, -0.2149f, -0.1853f, 0.0000f, -0.1798f, -1.5608f, -2.3714f, -1.9102f, -1.5878f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.3896f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.5417f, 0.0000f, 0.0000f, -0.0500f, 0.0000f, 0.0607f, 0.2297f, 0.2630f, 0.1883f, 0.0000f, 0.1949f, 2.0766f, 2.8182f, 2.4535f, 2.1968f, 0.0000f};
static const VKnob kRoomKnobs[4] = {{13, kRoom_ReverbTime_x, kRoom_ReverbTime_d}, {6, kRoom_Size_x, kRoom_Size_d}, {4, kRoom_Diffusion_x, kRoom_Diffusion_d}, {8, kRoom_Spread_x, kRoom_Spread_d}};
static const float kRoomLo[20] = {-2.3459f, -2.1478f, -3.1529f, 0.0000f, -14.2155f, -2.7026f, 7.2009f, 0.0000f, -0.2000f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 5.0000f};
static const float kRoomHi[20] = {5.2983f, 5.2983f, 5.2983f, 300.0000f, -2.3013f, 1.7863f, 8.4064f, 1.0000f, 0.2000f, 25.2749f, 21.0977f, 22.1060f, 23.5352f, 19.7789f, 22.0022f, 19.5039f, 21.8618f, 19.7843f, 22.2096f, 5.0000f};
static const float kRoom_Pair0A[4] = {0.0000f, 0.1500f, 0.3100f, 1.0000f};
static const float kRoom_Pair0B[5] = {0.0000f, 0.1000f, 0.3000f, 0.7055f, 1.0000f};
static const float kRoom_Pair0D[400] = {0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 2.0473f, 0.0000f, 0.0000f, -0.1000f, 0.0000f, 0.6255f, 0.4868f, -0.1685f, -8.8106f, 0.0000f, -6.1444f, 4.3229f, 2.2819f, 4.6124f, 3.4741f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.3163f, -2.1755f, 0.0000f, -0.1000f, 0.0000f, 0.3129f, 0.4574f, 0.5552f, -5.4507f, 0.0000f, -3.9109f, 0.7855f, 2.9010f, 3.2109f, 2.8011f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.2562f, 0.0000f, -0.4055f, 0.0500f, 0.0000f, 1.4233f, -0.2297f, 1.1435f, 4.1432f, 0.0000f, 3.7181f, 0.6410f, -0.1516f, -1.5724f, -1.7222f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 2.3665f, 0.0000f, 0.0000f, -0.0500f, 0.0000f, 0.0053f, -0.0287f, 2.1883f, -3.7874f, 4.8739f, -9.3310f, 7.1352f, -1.6293f, 3.6774f, 2.7117f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.2784f, 1.5134f, 0.0000f, -0.1000f, 0.0000f, 0.1885f, 0.1652f, 2.0687f, -2.7362f, 4.5090f, -5.3989f, 2.9614f, 0.5508f, 2.2858f, 1.9876f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.1774f, 0.0000f, 0.0000f, 0.0500f, 0.0000f, -0.0767f, -0.1371f, -1.3481f, 0.7347f, -4.4248f, 1.8078f, 1.5462f, -0.6188f, -1.1294f, -1.4385f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 1.6141f, -0.3783f, 0.0000f, -0.0500f, 0.0000f, 0.0853f, 0.4868f, 0.0131f, -0.3015f, 0.0000f, -0.6579f, 6.6286f, 4.0247f, 4.3470f, 0.4421f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1880f, -0.2838f, 0.0000f, -0.0500f, 0.0000f, 0.0833f, 0.4574f, -0.0087f, -0.2346f, 0.0000f, -0.2047f, 2.4616f, 4.1899f, 2.9226f, 0.7203f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0657f, 0.0000f, -0.4055f, 0.0000f, 0.0000f, -0.0277f, -0.2297f, 1.4544f, 1.8353f, 0.0000f, 1.9016f, -0.4904f, -0.6703f, -0.1601f, 1.2962f, 0.0000f};
static const float kRoom_Pair1A[6] = {0.0000f, 0.1000f, 0.2000f, 0.3500f, 0.6000f, 1.0000f};
static const float kRoom_Pair1B[5] = {0.0000f, 0.1500f, 0.3100f, 0.7500f, 1.0000f};
static const float kRoom_Pair1D[600] = {0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.3078f, -0.2946f, -0.0060f, 0.0000f, -0.8941f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0689f, 0.3694f, -0.3638f, -0.3423f, 1.1414f, -0.3221f, -1.9449f, -0.9118f, -0.5068f, -0.2127f, 0.0000f, -0.3001f, -0.1179f, -0.1192f, 0.0000f, -0.4986f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.4266f, 0.2605f, -0.5250f, 0.3170f, -1.7617f, 0.2454f, -0.0704f, -0.2801f, 0.0117f, -0.5790f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0255f, 0.0555f, -0.0138f, 0.0000f, 0.0731f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0017f, -0.0171f, -0.4968f, 0.3585f, -0.0736f, -0.0694f, -0.0616f, -0.2474f, 0.1039f, -0.1088f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0828f, 0.1641f, 0.2706f, 0.0000f, 0.6553f, 1.9863f, -0.4055f, -0.0500f, 0.0000f, 1.7655f, 0.3207f, 0.1791f, 9.8150f, -9.4508f, 4.7758f, 1.4930f, 3.6653f, 1.9778f, 1.2638f, 0.0000f, 0.0715f, 0.2366f, 0.0573f, 0.0000f, 0.4983f, 0.0000f, 0.0000f, -0.0500f, 0.0000f, 0.3079f, 0.7681f, -1.6006f, 9.1763f, -9.3655f, 4.0633f, -1.9811f, 2.0178f, 0.5529f, 1.6237f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.2541f, -0.2085f, -0.0898f, 0.0000f, -0.1719f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0742f, 0.1350f, -1.5301f, 8.4154f, -9.3566f, 3.4218f, -1.9834f, 1.4978f, -0.1616f, -0.1270f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.1254f, -0.3842f, 0.2852f, 0.0000f, 1.4159f, 0.0000f, -0.4055f, -0.1000f, 0.0000f, 2.0836f, 0.5114f, 1.1086f, 3.0494f, -5.1321f, 2.5658f, 5.7472f, 5.1150f, 5.9059f, 5.4677f, 0.0000f, 0.0635f, -0.2847f, 0.1536f, 0.0000f, 0.8986f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 1.0617f, 0.2493f, -1.3016f, 1.4268f, -6.1691f, 0.7591f, -0.7174f, -0.0938f, 2.2751f, 3.4346f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.8929f, -0.6115f, -0.4644f, 0.0000f, -0.4297f, 0.0000f, 0.0000f, 0.0500f, 0.0000f, 0.0838f, -1.5118f, -6.7700f, 5.4592f, -14.0620f, 8.6334f, -2.6766f, 0.4775f, -0.0319f, -0.2621f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f};
static const VPair kRoomPairs[2] = {{1, 3, 4, 5, kRoom_Pair0A, kRoom_Pair0B, kRoom_Pair0D}, {0, 1, 6, 5, kRoom_Pair1A, kRoom_Pair1B, kRoom_Pair1D}};
static const float kFxBase[20] = {0.9729f, 0.5984f, 0.1177f, 200.0000f, -2.9728f, 0.3458f, 9.9988f, 0.4500f, 0.2054f, 6.9897f, 6.9897f, 6.9897f, 6.9898f, 10.4652f, 6.9897f, 12.7824f, 13.0404f, 10.6273f, 11.3094f, 5.0000f};
static const float kFx_RoomSize_x[6] = {0.0000f, 0.1000f, 0.2500f, 0.5000f, 0.7150f, 1.0000f};
static const float kFx_RoomSize_d[120] = {-2.1329f, -1.9848f, -2.0887f, 0.0000f, -2.8243f, -2.6484f, -0.5261f, 0.3000f, -0.0002f, 1.4248f, 8.5745f, 5.3556f, 5.5984f, -1.0645f, 0.5103f, -5.6728f, -6.0092f, -3.6376f, -4.3181f, 0.0000f, -1.4270f, -1.3406f, -1.5042f, 0.0000f, -1.8274f, -2.6484f, 0.0000f, 0.3500f, 0.0000f, 0.0000f, 0.0003f, 6.6665f, 2.3253f, 1.4391f, 2.7059f, -3.0363f, -6.0507f, -3.4528f, -4.3144f, 0.0000f, -0.7800f, -0.7638f, -0.8008f, 0.0000f, -1.2700f, -2.6484f, 0.0000f, 0.1500f, 0.0000f, 0.0000f, 0.0000f, 3.6951f, 2.1830f, 2.9330f, 2.1344f, -1.2176f, -1.9470f, -1.8885f, -3.9948f, 0.0000f, -0.3696f, -0.2421f, -0.3180f, 0.0000f, -0.4639f, -2.6484f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0001f, 2.5428f, -3.4755f, 6.3083f, -1.8637f, -0.7014f, 0.1570f, 0.0106f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.2622f, 0.3228f, 0.0587f, 0.0000f, 0.1424f, 0.3783f, -1.4816f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0001f, -3.4755f, 5.6003f, -3.4835f, 3.2798f, 3.3769f, -4.3197f, 0.0000f};
static const float kFx_Density_x[3] = {0.0000f, 0.6950f, 1.0000f};
static const float kFx_Density_d[60] = {-0.0996f, -0.1347f, -0.1653f, 0.0000f, -0.5120f, 0.5675f, -1.9924f, 0.0000f, -0.0681f, 0.0000f, 0.0000f, 0.0000f, -0.0001f, -2.6069f, 1.6994f, -1.2476f, 1.9284f, -3.6376f, -1.6470f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1902f, 0.0082f, 0.1670f, 0.0000f, 0.0853f, 0.5675f, -1.9924f, 0.0000f, 0.0505f, 0.0000f, 0.0000f, 0.0000f, 0.0002f, 5.3317f, 0.0000f, 6.2742f, 5.2946f, 6.6659f, 0.2081f, 0.0000f};
static const float kFx_Decay_x[10] = {0.0000f, 0.2500f, 0.5000f, 0.6750f, 0.7500f, 0.8000f, 0.8500f, 0.9000f, 0.9500f, 1.0000f};
static const float kFx_Decay_d[200] = {-1.0770f, -0.6235f, -0.1428f, 0.0000f, 0.1532f, -0.5675f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0000f, -0.0466f, 0.0000f, -0.3029f, -0.0232f, -0.2170f, 0.2053f, 0.0000f, -1.0530f, -0.6235f, -0.1428f, 0.0000f, 0.1819f, -0.3783f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0000f, -0.0690f, 0.0000f, -0.3323f, -0.0540f, -0.1617f, -0.0570f, 0.0000f, -0.5703f, -0.3494f, -0.1249f, 0.0000f, 0.1367f, -0.3783f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0000f, -0.0567f, 0.0000f, -0.3161f, -0.0775f, -0.0433f, -0.0289f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.3203f, 0.3079f, 0.0474f, 0.0000f, -0.1277f, 0.5675f, -1.9924f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0001f, 4.0437f, 0.0000f, 4.6333f, 4.6025f, 4.2602f, -0.0808f, 0.0000f, 0.4804f, 0.5514f, -0.2457f, 0.0000f, 0.0247f, 0.5675f, -1.9924f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0002f, 4.1346f, 0.0000f, 4.3175f, 5.1311f, 3.9794f, -1.9306f, 0.0000f, 0.9163f, 0.7128f, -0.2141f, 0.0000f, 0.0109f, 0.5675f, -1.9924f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0002f, 4.1193f, 0.0000f, 4.3007f, 4.9193f, 4.3828f, -2.9855f, 0.0000f, 1.4107f, 1.2441f, -0.1983f, 0.0000f, -0.0489f, 0.6621f, -2.9087f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0006f, 7.5588f, 0.0000f, 7.5903f, 8.6875f, 7.2587f, -4.3197f, 0.0000f, 5.8797f, 1.8654f, -0.2729f, 0.0000f, -0.3277f, 1.0405f, -1.9924f, 0.0000f, -0.0000f, 0.0005f, 0.0007f, 0.0000f, 0.0017f, 3.7694f, 0.0000f, 4.3155f, 4.3458f, 3.6793f, -4.3197f, 0.0000f, 7.4250f, 6.5002f, 5.6591f, 0.0000f, 1.1798f, -2.2701f, -3.3142f, 0.0000f, -0.0002f, 1.0526f, 0.0000f, 0.0000f, 1.9043f, 12.8952f, 0.0000f, 13.4048f, 13.5774f, 13.0827f, 13.1911f, 0.0000f};
static const float kFx_DampingGain_x[3] = {0.0000f, 0.5550f, 1.0000f};
static const float kFx_DampingGain_d[60] = {0.0421f, -0.4391f, -0.1772f, 0.0000f, 0.0775f, 0.5675f, -1.4816f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0001f, 2.4210f, 0.0000f, 2.5608f, 3.1295f, 2.3895f, -3.9474f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0335f, 0.3665f, 0.4333f, 0.0000f, -0.1031f, 0.3783f, -1.9924f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0001f, 4.1121f, 0.0000f, 4.7088f, 4.6784f, 4.2204f, 1.5805f, 0.0000f};
static const float kFx_DampingFreq_x[6] = {0.0000f, 0.2450f, 0.3500f, 0.5000f, 0.7500f, 1.0000f};
static const float kFx_DampingFreq_d[120] = {-0.1684f, -0.4639f, 0.0136f, 0.0000f, 0.0887f, -0.1892f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0000f, -0.0971f, 0.0000f, -0.3693f, -0.0927f, -0.2179f, -0.1953f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0156f, 0.3254f, 0.0402f, 0.0000f, -0.1096f, 0.4729f, -1.9924f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0002f, 4.1950f, 0.0000f, 4.3834f, 5.1986f, 4.1159f, 1.6527f, 0.0000f, -0.1368f, 0.8454f, -0.0713f, 0.0000f, -0.0442f, 0.3783f, -1.4816f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0001f, 2.6057f, 0.0000f, 2.7725f, 3.3940f, 2.1998f, 0.6488f, 0.0000f, -0.0113f, 0.4638f, 0.5675f, 0.0000f, -0.2668f, 0.3783f, -1.4816f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0001f, 2.4482f, 0.0000f, 2.5921f, 3.1617f, 2.4440f, 1.4376f, 0.0000f, -0.1138f, 0.3719f, 0.7523f, 0.0000f, -0.1122f, 0.0946f, -0.5261f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.5211f, 0.0000f, 0.3971f, 0.7482f, 0.3445f, 0.2760f, 0.0000f};
static const VKnob kFxKnobs[5] = {{6, kFx_RoomSize_x, kFx_RoomSize_d}, {3, kFx_Density_x, kFx_Density_d}, {10, kFx_Decay_x, kFx_Decay_d}, {3, kFx_DampingGain_x, kFx_DampingGain_d}, {6, kFx_DampingFreq_x, kFx_DampingFreq_d}};
static const float kFxLo[20] = {-1.5601f, -1.7864f, -2.3710f, 0.0000f, -6.9174f, -2.7026f, 6.2846f, 0.0000f, -0.0627f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 3.9897f, 4.1096f, 3.9897f, 3.9897f, 3.9897f, 5.0000f};
static const float kFxHi[20] = {12.6310f, 5.2983f, 5.2983f, 300.0000f, -1.3930f, 1.7863f, 10.3988f, 1.0000f, 0.4558f, 11.4145f, 18.5642f, 19.7801f, 23.2780f, 26.3604f, 24.2682f, 29.1872f, 29.6178f, 26.7099f, 27.5006f, 5.0000f};
static const float kFx_Pair0A[6] = {0.0000f, 0.1000f, 0.3000f, 0.5000f, 0.7150f, 1.0000f};
static const float kFx_Pair0B[6] = {0.0000f, 0.4000f, 0.6750f, 0.8000f, 0.9500f, 1.0000f};
static const float kFx_Pair0D[720] = {0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1116f, 0.0034f, 0.1090f, 0.0000f, -1.8719f, 4.0672f, 0.0000f, 0.1000f, 0.0000f, 0.0000f, 0.0005f, -0.4884f, 0.8957f, -1.1909f, 0.8096f, -0.8729f, 0.2456f, -0.0922f, 0.0348f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1666f, -0.1220f, 0.4141f, 0.0000f, 0.7084f, -0.5675f, 1.4663f, -0.0500f, 0.0000f, 0.0000f, -0.0001f, 1.3703f, 0.0400f, -2.4105f, 0.4258f, -2.8585f, -5.1311f, -3.5750f, 2.0615f, 0.0000f, -3.4791f, -1.0770f, -0.1437f, 0.0000f, 2.4254f, -1.0405f, 0.9808f, -0.1500f, 0.0000f, -0.0005f, -0.0009f, 3.1238f, 0.6328f, -0.2876f, 1.0949f, -0.6613f, -2.8069f, -1.8286f, 5.6250f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0060f, -0.0013f, 0.0363f, 0.0000f, -0.6415f, 4.0672f, -0.5261f, -0.0200f, 0.0000f, -0.0000f, 0.0000f, -2.9561f, 2.8179f, 1.5999f, 2.3864f, 0.1364f, 1.1851f, 1.2636f, -1.0704f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.2628f, -0.4727f, 0.2343f, 0.0000f, 0.5314f, -0.5675f, 1.4663f, -0.0200f, 0.0000f, -0.0000f, 0.0000f, -2.9561f, 2.8553f, -2.5536f, 2.4250f, -4.4004f, -3.8217f, -1.8999f, 1.9671f, 0.0000f, -3.7863f, -0.0209f, -0.1833f, 0.0000f, 1.4531f, 2.2701f, -0.9163f, -0.0200f, 0.0000f, -0.0005f, -0.0006f, -2.9561f, 11.0315f, 4.9116f, 11.3093f, 2.0872f, 5.6308f, 4.8499f, 3.1937f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.1222f, -0.0842f, -0.1251f, 0.0000f, -0.0507f, 3.0268f, 0.0000f, 0.0500f, 0.0000f, 0.0000f, 0.0000f, -0.0000f, -0.1164f, 0.0616f, -0.1912f, 0.1448f, -0.0775f, -0.2224f, -0.8316f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.6243f, -0.3856f, 0.4073f, 0.0000f, -0.0608f, 3.0268f, -0.4055f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0012f, 4.8646f, -4.1346f, 6.5877f, 2.1127f, 1.4966f, 2.0480f, 3.6556f, 0.0000f, 5.7480f, -0.4415f, 0.1218f, 0.0000f, 0.3610f, 2.6484f, 0.0000f, 0.0000f, 0.0000f, -0.0005f, -0.0007f, 0.0013f, 3.7090f, -3.7694f, 5.1404f, 0.6963f, 0.8476f, 1.1649f, 5.2250f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.2094f, -0.1645f, 0.2674f, 0.0000f, -0.0678f, 0.1892f, 0.0000f, -0.0500f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0616f, 0.4525f, 0.6524f, 0.6101f, 0.0516f, 4.1700f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0908f, 0.0415f, 0.2472f, 0.0000f, -0.0553f, -0.6621f, 1.4816f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, -0.0002f, -4.1346f, 1.8761f, -2.9757f, -2.9223f, -2.4346f, 6.9694f, 0.0000f, -2.7818f, 0.0716f, 0.2791f, 0.0000f, -0.0141f, -0.6621f, 1.0761f, 0.0000f, 0.0000f, 0.0044f, -0.0007f, 0.0041f, 0.0044f, -3.7694f, 2.6043f, -2.3618f, -1.2830f, -1.4278f, 4.3197f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f, 0.0000f};
static const VPair kFxPairs[1] = {{0, 2, 6, 6, kFx_Pair0A, kFx_Pair0B, kFx_Pair0D}};
// (end of the generated tables)


// 11.2: Hall, Plate, Room and Reverb as designed - the measured engine above, its parameters from each knob's
// measured positions (click responses of the design at every knob step, fitted per setting).
struct FxVerbModel : FxDsp {
  VerbCore vc;
  const float* base; const VKnob* knobs; int nk; const VPair* pair; int npair; const float* lo; const float* hi;
  float kk[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
  double early = 1, late = 1;
  FxVerbModel(double s, const float* b, const VKnob* k, int n, const VPair* pr, int npr, const float* l, const float* h, double fl, double fh) : base(b), knobs(k), nk(n), pair(pr), npair(npr), lo(l), hi(h) { sr = s; vc.init(s, fl, fh); }
  virtual void knobsOf(const float* p, double* v, double* pre) = 0;
  void process(float* L, float* R, int n, const float* p, double) override {
    if (memcmp(kk, p, sizeof kk)) {
      memcpy(kk, p, sizeof kk);
      double v[8] = {}, pre = 0, th[VNT];
      knobsOf(p, v, &pre);
      VerbTheta(base, knobs, nk, pair, npair, lo, hi, v, th);
      VerbParams P;
      VerbFromTheta(th, pre, P);
      if (early < 1) for (int i = 0; i < 10; i++) P.eb[i] += 20 * log10(Max(early, 1e-6));
      P.lg *= late;
      vc.set(P);
    }
    vc.process(L, R, n);
  }
  void reset() override { vc.clear(); }
};
struct FxHallV : FxVerbModel {   // Time Size Diffusion Shape Spread Predelay
  FxHallV(double s) : FxVerbModel(s, kHallBase, kHallKnobs, 5, kHallPairs, 2, kHallLo, kHallHi, 300, 3500) {}
  void knobsOf(const float* p, double* v, double* pre) override { v[0] = (p[0] - 200) / 9870.0; v[1] = p[1]; v[2] = p[2]; v[3] = p[3]; v[4] = p[4]; *pre = p[5]; }
};
struct FxPlateV : FxVerbModel {   // Time Size Diffusion Predelay Spread
  FxPlateV(double s) : FxVerbModel(s, kPlateBase, kPlateKnobs, 4, kPlatePairs, 1, kPlateLo, kPlateHi, 300, 3500) {}
  void knobsOf(const float* p, double* v, double* pre) override { v[0] = (p[0] - 200) / 11380.0; v[1] = p[1]; v[2] = p[2]; v[3] = p[4]; *pre = p[3]; }
};
struct FxRoomV : FxVerbModel {   // Time Size Diffusion Spread Predelay
  FxRoomV(double s) : FxVerbModel(s, kRoomBase, kRoomKnobs, 4, kRoomPairs, 2, kRoomLo, kRoomHi, 300, 3500) {}
  void knobsOf(const float* p, double* v, double* pre) override { v[0] = (p[0] - 100) / 2440.0; v[1] = p[1]; v[2] = p[2]; v[3] = p[3]; *pre = p[4]; }
};
struct FxReverbV : FxVerbModel {   // Room Size, Density, Decay, Damping Gain, Damping Freq, Pre Delay, Early, Late
  FxReverbV(double s) : FxVerbModel(s, kFxBase, kFxKnobs, 5, kFxPairs, 1, kFxLo, kFxHi, 600, 2500) {}
  void knobsOf(const float* p, double* v, double* pre) override {
    for (int i = 0; i < 5; i++) v[i] = p[i];
    *pre = Clamp(p[5], 0.f, 1.f) * 250.0;   // (Heist's own: no such knob in the design)
    early = Clamp(p[6], 0.f, 1.f); late = Clamp(p[7], 0.f, 1.f);
  }
};
// 11.5 (as designed, measured to the sample): Tin Can Verb is two small Schroeder reverbs, one a side. Each: 8 parallel
// combs (two share a length) whose sum / 8 goes through 4 all-passes in series (gain 0.5). Comb feedback 0.99 x Size
// through a one-pole low pass (Damping: y = x (1 - d) + y d). Every length (samples at 44.1 kHz) is 5 + (X - 5) x Decay^3,
// rounded; the combs' X from Pinch and Squeeze (bilinear between four measured corners), the all-passes' X from Squeeze.
// The right side's lengths are a little longer; each side takes 0.8 of its own input and 0.2 of the other, and each
// output is 0.8 of its own side and 0.2 of the other.
static const float kTinTaps[2][7][4] = {{{71.9670f, 3280.9500f, 88.8660f, 4099.5720f}, {76.3010f, 3492.7850f, 88.8470f, 4103.8790f}, {81.7154f, 3754.3264f, 88.7291f, 4109.3338f}, {86.3421f, 3986.6338f, 88.9711f, 4113.9334f}, {90.3710f, 4180.5980f, 88.9210f, 4117.9670f}, {94.2511f, 4383.8694f, 89.0716f, 4121.7700f}, {98.3936f, 4577.7937f, 89.2097f, 4125.5566f}},
                                        {{73.2046f, 3348.8744f, 88.8923f, 4100.6645f}, {77.8160f, 3560.3010f, 88.6680f, 4105.3000f}, {83.0680f, 3822.0130f, 88.8950f, 4110.6670f}, {87.8869f, 4054.2443f, 88.8636f, 4115.3202f}, {91.5777f, 4248.3061f, 89.2096f, 4119.2418f}, {95.8845f, 4451.1219f, 89.0255f, 4123.0796f}, {99.9324f, 4645.0159f, 89.1914f, 4127.0115f}}};
static const float kTinLines[2][4][2] = {{{679.9795f, 1198.4629f}, {1027.9656f, 1205.2725f}, {1328.1174f, 1211.2234f}, {1673.0000f, 1218.0200f}},
                                         {{748.9826f, 1199.8362f}, {1097.0595f, 1206.7654f}, {1396.9940f, 1212.7659f}, {1741.9800f, 1219.8600f}}};
struct FxTinCan : FxDsp {
  DelayLine comb[2][8], ap[2][4];
  int ct[2][8] = {}, at[2][4] = {};
  float lp[2][8] = {};
  float kk[5] = {-1, -1, -1, -1, -1};
  double fb = 0, dm = 0;
  FxTinCan(double s) {
    sr = s;
    const double r = s / 44100.0;
    for (int c = 0; c < 2; c++) {
      for (int k = 0; k < 8; k++) comb[c][k].init((int)(4800 * r) + 8);
      for (int k = 0; k < 4; k++) ap[c][k].init((int)(1760 * r) + 8);
    }
  }
  int len(double X, double s3) const { return Max(1, (int)floor((5.0 + (X - 5.0) * s3) * sr / 44100.0 + 0.5)); }
  static double u01(float x) { return x > 0 ? (x < 1 ? (double)x : 1.0) : 0.0; }   // (0..1; NaN -> 0)
  void design(const float* p) {
    const double s3 = pow(u01(p[1]), 3.0), P = u01(p[3]), Q = u01(p[4]);
    for (int c = 0; c < 2; c++) {
      for (int k = 0; k < 8; k++) {
        const float* t = kTinTaps[c][k < 6 ? k : k - 1];   // (combs 6 and 7 share a length, as designed)
        ct[c][k] = Min(len((1 - Q) * (t[0] + t[1] * (1 - P)) + Q * (t[2] + t[3] * (1 - P)), s3), comb[c][k].size() - 2);
      }
      for (int k = 0; k < 4; k++) at[c][k] = Min(len(kTinLines[c][k][0] + (kTinLines[c][k][1] - kTinLines[c][k][0]) * Q, s3), ap[c][k].size() - 2);
    }
    fb = 0.99 * u01(p[0]);
    dm = u01(p[2]);
    if (dm >= 1) fb = 0;   // (Damping at full holds the filter: no feedback, so no stuck offset)
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    if (memcmp(kk, p, sizeof kk)) { memcpy(kk, p, sizeof kk); design(p); }
    const float f = (float)fb, d = (float)dm, d1 = 1 - d;
    for (int i = 0; i < n; i++) {
      const float xs[2] = {0.8f * L[i] + 0.2f * R[i], 0.2f * L[i] + 0.8f * R[i]};
      float y[2];
      for (int c = 0; c < 2; c++) {
        const float x = xs[c];
        float acc = 0;
        for (int k = 0; k < 8; k++) {
          const float o = comb[c][k].tap(ct[c][k]);
          lp[c][k] = o * d1 + lp[c][k] * d;
          comb[c][k].push(x + f * lp[c][k]);
          acc += o;
        }
        float v = acc * 0.125f;
        for (int k = 0; k < 4; k++) {
          const float dl = ap[c][k].tap(at[c][k]), w = v + 0.5f * dl;
          ap[c][k].push(w);
          v = dl - 0.5f * w;
        }
        y[c] = v;
      }
      L[i] = 0.8f * y[0] + 0.2f * y[1];
      R[i] = 0.8f * y[1] + 0.2f * y[0];
    }
  }
  void reset() override {
    for (int c = 0; c < 2; c++) {
      for (int k = 0; k < 8; k++) { comb[c][k].clear(); lp[c][k] = 0; }
      for (int k = 0; k < 4; k++) ap[c][k].clear();
    }
  }
};

// 11.2 (as designed, measured with clicks): a rising build that stops - from (14 + 136 v) to (104 + 916 v) ms after the predelay
// (v = the Time knob's travel), its energy by twentieths of that span from the design's tables (Diffusion 0 / 0.27 / 1: the
// higher, the smoother and the sooner its peak), as dense noise (64 taps through 4 all-passes); a gentle band pass
// (one-pole 220 Hz high / 3 kHz low); total energy that of the input; the two sides nearly the same (correlation ~0.87).
struct FxInverse : FxDsp {
  static const int K = 64;
  DelayLine line;
  DelayLine ap[2][4];
  int apn[4] = {};
  double tsC[K][2], ts[K][2], tg[K][2], hp[2] = {}, lp[2] = {}, hpc = 0, lpc = 0;
  float kk[3] = {-1, -1, -1};
  FxInverse(double s) {
    sr = s;
    for (int k = 0; k < K; k++) tsC[k][0] = tsC[k][1] = -1;
    line.init((int)(s * 2.6));
    static const double APL[4] = {0.0011, 0.0017, 0.0023, 0.0031};
    for (int a = 0; a < 4; a++) { apn[a] = (int)lround(APL[a] * s); ap[0][a].init(apn[a] + 2); ap[1][a].init(apn[a] + 2); }
    hpc = 1 - exp(-kTwoPi * 220.0 / s); lpc = 1 - exp(-kTwoPi * 3000.0 / s);
  }
  void design(const float* p) {
    static const float T0[20] = {0.0002f, 0.0004f, 0.0012f, 0.0020f, 0.0026f, 0.0043f, 0.0054f, 0.0054f, 0.0079f, 0.0087f, 0.0122f, 0.0133f, 0.0192f, 0.0272f, 0.1116f, 0.1047f, 0.1446f, 0.0828f, 0.2074f, 0.2392f},
                       T1[20] = {0.0003f, 0.0005f, 0.0013f, 0.0022f, 0.0032f, 0.0045f, 0.0056f, 0.0062f, 0.0079f, 0.0104f, 0.0129f, 0.0175f, 0.0181f, 0.0512f, 0.0928f, 0.1369f, 0.1648f, 0.0993f, 0.2772f, 0.0874f},
                       T2[20] = {0.0002f, 0.0007f, 0.0016f, 0.0027f, 0.0048f, 0.0063f, 0.0075f, 0.0102f, 0.0133f, 0.0158f, 0.0225f, 0.0625f, 0.1197f, 0.1631f, 0.1431f, 0.2551f, 0.1555f, 0.0143f, 0.0013f, 0.0001f};
    const double v = Clamp((p[0] - 50.0) / 1580.0, 0.0, 1.0), pre = Clamp((double)p[1], 0.0, 500.0), dif = Clamp((double)p[2], 0.0, 1.0);
    double st = 14 + 136 * v - 6 * dif, en = 104 + 916 * v + (dif < 0.2664 ? -30 * (0.2664 - dif) : 59 * (dif - 0.2664));
    const double w1 = dif < 0.2664 ? dif / 0.2664 : 1.0, w2 = dif < 0.2664 ? 0.0 : (dif - 0.2664) / 0.7336;
    en -= 25 - 13 * w2;   // (the smoothing after the taps lengthens it)
    uint32_t r = 12345;
    for (int k = 0; k < K; k++) {
      const int b = k * 20 / K;
      const double fr = dif < 0.2664 ? T0[b] + (T1[b] - T0[b]) * w1 : T1[b] + (T2[b] - T1[b]) * w2;
      const double u = (k + 0.5) / K;
      r = r * 1664525u + 1013904223u;
      const double sg = (r >> 31) ? 1.0 : -1.0;   // (the same on both sides)
      double jt = 0;
      for (int c = 0; c < 2; c++) {
        r = r * 1664525u + 1013904223u;
        const double rn = (r >> 8) / 16777216.0;
        if (c == 0) jt = (rn - 0.5) * (en - st) / K * 0.3;
        ts[k][c] = Min((double)line.mask - 8, Max(1.0, (pre + st + (en - st) * u + jt) * 0.001 * sr));
        tg[k][c] = sg * sqrt(fr * 20.0 / K) * 1.92 * (c ? (2 * rn) * 0.866 : 1.0);   // (the right side's taps louder / softer: correlation ~0.87)
      }
    }
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    if (memcmp(kk, p, sizeof kk)) { memcpy(kk, p, sizeof kk); design(p); }
    const double glk = GlideK(sr);
    for (int i = 0; i < n; i++) {
      line.push(0.5f * (L[i] + R[i]));
      double o[2] = {0, 0};
      for (int k = 0; k < K; k++)
        for (int c = 0; c < 2; c++) {
          if (tsC[k][c] < 0) tsC[k][c] = ts[k][c]; else tsC[k][c] += glk * (ts[k][c] - tsC[k][c]);
          o[c] += tg[k][c] * line.at(tsC[k][c]);
        }
      for (int c = 0; c < 2; c++) {
        double x = o[c];
        for (int a = 0; a < 4; a++) { const double dd = ap[c][a].tap(apn[a]), vv = x + 0.5 * dd; ap[c][a].push(Flush((float)vv)); x = dd - 0.5 * vv; }
        hp[c] += hpc * (x - hp[c]); x -= hp[c];
        lp[c] += lpc * (x - lp[c]);
        o[c] = lp[c];
      }
      L[i] = (float)o[0]; R[i] = (float)o[1];
    }
  }
  void reset() override { line.clear(); for (int c = 0; c < 2; c++) for (int a = 0; a < 4; a++) ap[c][a].clear(); hp[0] = hp[1] = lp[0] = lp[1] = 0; for (int k = 0; k < K; k++) tsC[k][0] = tsC[k][1] = -1; }
};

FxDsp* FxCreateDev(int type, double sr) {
  switch (type) {
    case FX_SHAPEDIST: return new FxShapeDist(sr);
    case FX_DRIVER: return new FxDriver(sr);
    case FX_MAUL: return new FxMaul(sr);
    case FX_RINGMOD: return new FxRingModDsp(sr);
    case FX_DIRTYDAC: return new FxDirtyDac(sr);
    case FX_ANALOGRM: return new FxAnalogRingMod(sr);
    case FX_WIDTH: return new FxWidthDsp(sr);
    case FX_BUSCOMP: return new FxBusComp(sr);
    case FX_VCACOMP: return new FxVcaComp(sr);
    case FX_ENVSHAPER: return new FxEnvShaper(sr);
    case FX_DRUMDYN: return new FxDrumDyn(sr);
    case FX_DJEQ: return new FxDjEq(sr);
    case FX_HILO: return new FxHiLo(sr);
    case FX_VARIEQ: return new FxVariEq(sr);
    case FX_ENHANCER: return new FxEnhancer(sr);
    case FX_MODFILTER: return new FxModFilter(sr);
    case FX_COMB: return new FxComb(sr);
    case FX_F303: case FX_FHOOVER: case FX_FGRANDAD: case FX_FFATTY: case FX_FGENIUS: case FX_FJAPAN: return new FxVintage(sr, type);
    case FX_FMORPH: return new FxMorphFilter(sr);
    case FX_FREQSHIFT: return new FxFreqShift(sr);
    case FX_CHORUS: return new FxChorus(sr);
    case FX_PHASER: return new FxPhaser8(sr);
    case FX_FLANGER: return new FxFlanger(sr);
    case FX_AMBER: return new FxAmber(sr);
    case FX_PHASEMOD: return new FxPhaseMod(sr);
    case FX_FREEZER: return new FxFreezer(sr);
    case FX_BLOOM: return new FxBloom(sr);
    case FX_HALL: return new FxHallV(sr);
    case FX_PLATE: return new FxPlateV(sr);
    case FX_ROOM: return new FxRoomV(sr);
    case FX_REVERB: return new FxReverbV(sr);
    case FX_INVERSE: return new FxInverse(sr);
    case FX_TINCAN: return new FxTinCan(sr);
    default: return nullptr;
  }
}

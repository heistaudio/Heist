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

struct FxDirtyDac : FxDsp {
  double ph = 1;
  float hold[2] = {0, 0}, last[2] = {0, 0}, glitch[2] = {0, 0};
  Biquad aa1, aa2;
  float kF = -1, kA = -1;
  OnePole droop;
  FxDirtyDac(double s) { sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    float f = Clamp(p[0], 1000.f, 10000.f), amt = Clamp(p[1], 0.f, 1.f);
    if (f != kF || amt != kA) {
      kF = f; kA = amt;
      double fc = 20000.0 * pow(f * 0.5 / 20000.0, (double)amt);   // AntiAlias: 20 kHz down to half the DAC's rate
      aa1.set(0, sr, fc, 0.54); aa2.set(0, sr, fc, 1.31);
      droop.set(sr, Min(18000.0, f * 1.6));                       // the DAC's soft high-frequency droop
    }
    double inc = f / sr;
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++) {
      ph += inc;
      bool take = ph >= 1;
      if (take) ph -= floor(ph);
      for (int c = 0; c < 2; c++) {
        if (take) { last[c] = hold[c]; hold[c] = io[c][i]; glitch[c] = (hold[c] - last[c]) * 0.3f; }   // a settling glitch on each new value
        float y = hold[c] + glitch[c];
        glitch[c] *= 0.6f;
        y = droop.lp(y, c);
        if (amt > 0.001f) y = aa2.run(aa1.run(y, c), c);
        io[c][i] = y;
      }
    }
  }
  void reset() override { hold[0] = hold[1] = last[0] = last[1] = glitch[0] = glitch[1] = 0; aa1.clear(); aa2.clear(); droop.clear(); ph = 1; }   // (10.74: the DAC's clock from its start)
  void retrig() override { ph = 1; }   // 10.94: (the DAC's clock starts over on a hit)
};

struct FxAnalogRingMod : FxDsp {
  double ph = 0;
  Biquad tone;
  float kT = -1;
  FxAnalogRingMod(double s) { sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    double f = 440.0 * pow(2.0, Clamp(p[0], -72.f, 72.f) / 12.0);
    double dt = Clamp(f, 0.1, sr * 0.45) / sr;
    int mode = Clamp((int)lroundf(p[2]), 0, 3);   // (Sin, Tri, Saw, Square)
    // 9.76 (as designed): Tone -100 % .. +100 % - darker below the middle (a low pass), brighter above (a high pass)
    float t = Clamp(p[1], -1.f, 1.f);
    if (t != kT) {
      kT = t;
      if (t < 0) tone.set(0, sr, 20000.0 * pow(0.01, (double)-t), 0.707);
      else tone.set(1, sr, 20.0 * pow(100.0, (double)t), 0.707);
    }
    // 9.76: Drive 0 - 100 % into the multiplier (100 % = 12 dB)
    float g = DbG(Clamp(p[3], 0.f, 1.f) * 12.f), norm = g > 1.001f ? 1.f / sqrtf(g) : 1.f;
    for (int i = 0; i < n; i++) {
      float o = OscShape(mode, ph, dt);
      ph += dt;
      if (ph >= 1) ph -= 1;
      float li = L[i], ri = R[i];
      if (g > 1.001f) { li = tanhf(li * g) * norm; ri = tanhf(ri * g) * norm; }
      float l = tanhf(li * o * 1.3f) / 1.3f, r = tanhf(ri * o * 1.3f) / 1.3f;   // a gentle analogue multiplier
      if (fabsf(t) > 0.001f) { l = tone.run(l, 0); r = tone.run(r, 1); }
      L[i] = l;
      R[i] = r;
    }
  }
  void reset() override { tone.clear(); ph = 0; }   // (10.74: the oscillator from its start)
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

struct FxEnvShaper : FxDsp {
  TransientCore tc[2];
  FxEnvShaper(double s) { sr = s; for (int c = 0; c < 2; c++) tc[c].setTimes(s, 0.2, 40, 12, 300); }
  void process(float* L, float* R, int n, const float* p, double) override {
    float thr = DbG(-10.f - 50.f * Clamp(p[0], 0.f, 1.f));   // Sensitivity: how quiet a peak may be and still count
    float a = Clamp(p[1], -1.f, 1.f), s = Clamp(p[2], -1.f, 1.f), g = p[3] <= -199.f ? 0.f : DbG(p[3]);
    bool linked = p[4] > 0.5f;
    for (int i = 0; i < n; i++) {
      if (linked) {
        float k = tc[0].run(Max(fabsf(L[i]), fabsf(R[i])), a, s, thr);
        L[i] *= k * g;
        R[i] *= k * g;
      } else {
        L[i] *= tc[0].run(L[i], a, s, thr) * g;
        R[i] *= tc[1].run(R[i], a, s, thr) * g;
      }
    }
  }
  void reset() override { tc[0].clear(); tc[1].clear(); }
};

struct FxDrumDyn : FxDsp {
  TransientCore tc[2];
  int fastNow = -1;
  FxDrumDyn(double s) { sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    int fast = p[2] > 0.5f;
    if (fast != fastNow) {   // Fast: short transients (quick detector); off: longer ones
      fastNow = fast;
      for (int c = 0; c < 2; c++) {
        if (fast) tc[c].setTimes(sr, 0.05, 12, 4, 90);
        else tc[c].setTimes(sr, 0.8, 60, 30, 450);
      }
    }
    // 9.76 (the design's SChain: "Use a merged mono sidechain for each channel"): on, both channels follow one detector
    // fed with the mono sum; off, each channel follows its own
    bool mono = p[3] > 0.5f;
    float a = Clamp(p[0], -1.f, 1.f), s = Clamp(p[1], -1.f, 1.f);
    for (int i = 0; i < n; i++) {
      if (mono) {
        float k = tc[0].run(0.5f * fabsf(L[i] + R[i]), a, s, DbG(-45));
        L[i] *= k;
        R[i] *= k;
      } else {
        L[i] *= tc[0].run(fabsf(L[i]), a, s, DbG(-45));
        R[i] *= tc[1].run(fabsf(R[i]), a, s, DbG(-45));
      }
    }
  }
  void reset() override { tc[0].clear(); tc[1].clear(); }
};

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

struct FxAmber : FxDsp {   // bucket-brigade ensemble: 2-3 modulated voices from the mono input
  struct Mode { int voices; float base[3], rate, depth, vib, vibDepth; };
  DelayLine dl;
  double ph = 0, vph = 0;
  OnePole bbd, hp;
  Biquad dark;
  FxAmber(double s) { sr = s; dl.init((int)(s * 0.05)); bbd.set(s, 9000); hp.set(s, 150); dark.set(0, s, 3500, 0.8); }
  void process(float* L, float* R, int n, const float* p, double) override {
    static const Mode modes[6] = {
        {3, {6, 8, 10}, 0.62f, 1.5f, 6.0f, 0.25f}, {3, {5, 7, 9}, 0.8f, 2.0f, 5.5f, 0.3f}, {3, {7, 7.5f, 8}, 0.5f, 2.5f, 7.0f, 0.2f},
        {2, {8, 8, 0}, 0.4f, 2.5f, 0, 0}, {2, {6, 6.5f, 0}, 1.2f, 1.2f, 9.0f, 0.15f}, {2, {7, 7, 0}, 0.9f, 3.0f, 0, 0}};
    const Mode& m = modes[Clamp((int)lroundf(p[0]), 0, 5)];
    float speed = powf(2.f, (Clamp(p[1], 0.f, 1.f) - 0.5f) * 4.f), spread = Clamp(p[2], 0.f, 1.f);
    bool bright = p[3] > 0.5f;
    double inc = m.rate * speed / sr, vinc = m.vib * speed / sr;
    static const float pan3[3] = {-1, 1, 0};
    for (int i = 0; i < n; i++) {
      float x = (L[i] + R[i]) * 0.5f;
      dl.push(x);
      ph += inc; if (ph >= 1) ph -= 1;
      vph += vinc; if (vph >= 1) vph -= 1;
      float v = m.vibDepth * (float)sin(kTwoPi * vph);
      float wl = 0, wr = 0;
      for (int k = 0; k < m.voices; k++) {
        double t = ph + (double)k / m.voices;
        t -= floor(t);
        float tri = (float)(t < 0.5 ? 4 * t - 1 : 3 - 4 * t);
        float ms = m.base[k] + m.depth * tri + v;
        float w = dl.at(Max(1.0, ms * 0.001 * sr));
        float pn = pan3[k] * spread;   // Spread pans the voices
        wl += w * (0.5f - 0.5f * pn);
        wr += w * (0.5f + 0.5f * pn);
      }
      float g = 1.6f / m.voices;
      wl = bbd.lp(tanhf(wl * g), 0);
      wr = bbd.lp(tanhf(wr * g), 1);
      if (!bright) { wl = dark.run(hp.hp(wl, 0), 0); wr = dark.run(hp.hp(wr, 1), 1); }   // the string machine's fixed tone filters
      L[i] = L[i] * 0.7f + wl * 0.8f;
      R[i] = R[i] * 0.7f + wr * 0.8f;
    }
  }
  void reset() override { dl.clear(); bbd.clear(); hp.clear(); dark.clear(); ph = vph = 0; }   // (10.74: the LFOs from their start)
};

struct FxPhaseMod : FxDsp {   // 4 sines, phase-modulated by the input; their level follows the input
  double ph[4] = {0, 0, 0, 0};
  EnvF env;
  FxPhaseMod(double s) { sr = s; env.set(s, 2, 150); }
  void process(float* L, float* R, int n, const float* p, double) override {
    static const float offs[3][4] = {{0, -12, 12, -5}, {0, -11, 12, 7}, {0, 11, -12, -4}};   // Spread at 100 %
    // 9.76: Stack runs smoothly from 1 to 4 sines, as designed knob (the next sine fades in between the steps)
    const float sf = Clamp(p[1], 0.f, 3.f);
    const int full = (int)sf, stack = Min(4, full + 2);
    float w[4];
    for (int k = 0; k < 4; k++) w[k] = k <= full ? 1.f : k == full + 1 ? sf - full : 0.f;
    int mode = Clamp((int)lroundf(p[3]), 0, 2);
    float spread = Clamp(p[2], 0.f, 1.f), width = Clamp(p[4], 0.f, 1.f), depth = Clamp(p[5], 0.f, 1.f) * 4.f;
    double f0 = 261.6256 * pow(2.0, Clamp(p[0], -48.f, 48.f) / 12.0);
    double inc[4];
    float pl[4], pr[4];
    static const float pans[4] = {0, -1, 1, -0.4f};
    for (int k = 0; k < 4; k++) {
      inc[k] = Min(f0 * pow(2.0, offs[mode][k] * spread / 12.0), sr * 0.45) / sr;
      float pn = pans[k] * width;
      pl[k] = sqrtf(0.5f - 0.5f * pn);
      pr[k] = sqrtf(0.5f + 0.5f * pn);
    }
    float norm = 1.f / sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2] + w[3] * w[3]);
    for (int i = 0; i < n; i++) {
      float x = (L[i] + R[i]) * 0.5f;
      float e = env.run(x);
      float l = 0, r = 0;
      for (int k = 0; k < stack; k++) {
        ph[k] += inc[k];
        ph[k] -= floor(ph[k]);
        float s = (float)sin(kTwoPi * ph[k] + depth * 3.14159265f * x) * w[k];
        l += s * pl[k];
        r += s * pr[k];
      }
      float a = Min(e * 2.f, 1.f) * norm;
      L[i] = l * a;
      R[i] = r * a;
    }
  }
  void reset() override { for (double& x : ph) x = 0; env.e = 0; }
};

struct FxFreezer : FxDsp {   // Gate on: record Loop Length beats, then loop its grains
  float* buf[2] = {nullptr, nullptr};
  int cap = 0, len = 0, wpos = 0;
  bool gate = false, rec = false, filled = false;
  double gpos = 0, ph = 0, oph = 0;
  int gIdx = 0, oIdx = 0, xf = 0, xfLen = 1;
  FxFreezer(double s) {
    sr = s;
    cap = (int)(s * 32) + 8;   // 32 s (8 notes at 60 bpm)
    for (int c = 0; c < 2; c++) buf[c] = (float*)calloc(cap, sizeof(float));
  }
  ~FxFreezer() { free(buf[0]); free(buf[1]); }
  float rd(int c, double pos) const {
    if (len <= 1) return 0;
    pos = fmod(pos, (double)len);
    if (pos < 0) pos += len;
    int i = (int)pos;
    float f = (float)(pos - i);
    return buf[c][i] + (buf[c][(i + 1) % len] - buf[c][i]) * f;
  }
  void process(float* L, float* R, int n, const float* p, double tempo) override {
    bool g = p[0] > 0.5f;
    if (g && !gate) {   // gated: start recording
      double beats = kFreezeBeats[Clamp((int)lroundf(p[1]), 0, 15)];   // (9.76: the design's 1/64T .. 8 notes)
      len = Clamp((int)(beats * 60.0 / Max(20.0, tempo) * sr), 64, cap);
      wpos = 0; rec = true; filled = false;
      gpos = ph = 0; gIdx = 0; xf = 0;
    }
    if (!g) rec = filled = false;
    gate = g;
    double G = Clamp(p[2] * 0.001 * sr, 32.0, (double)Max(32, len));
    float speed = Clamp(p[3], 0.f, 1.f), smooth = Clamp(p[4], 0.f, 1.f), rate = Clamp(p[5], -1.f, 1.f);
    int nG = Max(1, (int)(len / G));
    xfLen = Max(1, (int)(smooth * G * 0.5));
    for (int i = 0; i < n; i++) {
      if (rec) {   // pass the input through while the loop fills
        buf[0][wpos] = L[i]; buf[1][wpos] = R[i];
        if (++wpos >= len) { rec = false; filled = true; }
        continue;
      }
      if (!filled) continue;
      gpos += speed;   // Speed: how fast playback moves on through the grains
      if (gpos >= len) gpos -= len;
      ph += rate;      // Scratch: the playback rate within the grain (back, still, forward)
      bool wrap = false;
      if (ph >= G) { ph -= G; wrap = true; }
      else if (ph < 0) { ph += G; wrap = true; }
      if (wrap) {   // the next grain (crossfaded by Smoothing)
        oIdx = gIdx; oph = ph + (rate >= 0 ? G : -G);
        gIdx = Clamp((int)(gpos / G), 0, nG - 1);
        xf = xfLen;
      }
      double base = gIdx * G;
      float l = rd(0, base + ph), r = rd(1, base + ph);
      if (xf > 0) {
        float a = (float)xf / xfLen;
        double ob = oIdx * G;
        oph += rate;
        l = l * (1 - a) + rd(0, ob + oph) * a;
        r = r * (1 - a) + rd(1, ob + oph) * a;
        xf--;
      }
      L[i] = l;
      R[i] = r;
    }
  }
  void reset() override { rec = filled = gate = false; }
};

struct FxBloom : FxDsp {   // character delay: Digital / BBD / Tape, Freeze, reverse, ping-pong
  DelayLine dl[2];
  OnePole tone, dc;
  Rng rng;
  double wow = 0, flut = 0, rc = 0, bbdPh = 0;
  float hold[2] = {0, 0}, kTone = -1, kTone2 = -1;
  int kModel = -1;
  double Tcur = -1, Tnew = 0;   // 10.72: a new delay time crossfades in over 20 ms (as the Delay's)
  int xf = 0;
  FxBloom(double s) { sr = s; dl[0].init((int)(s * 8.4)); dl[1].init((int)(s * 8.4)); dc.set(s, 12); }   // (9.76: up to 4 s)
  void process(float* L, float* R, int n, const float* p, double tempo) override {
    int model = Clamp((int)lroundf(p[0]), 0, 2);
    float t = Clamp(p[1], 0.f, 1.f);
    double T = p[3] > 0.5f ? kFxNoteBeats[Clamp((int)lroundf(p[2]), 0, kFxNotes - 1)] * 60.0 / Max(20.0, tempo) * sr : p[8] * 0.001 * sr;
    T = Clamp(T, 4.0, sr * 4.0);
    float fb = Clamp(p[4], 0.f, 1.f);
    bool freeze = p[5] > 0.5f, rev = p[6] > 0.5f, pong = p[7] > 0.5f;
    if (model != kModel || t != kTone || T != kTone2) {
      kModel = model; kTone = t; kTone2 = (float)T;
      double fc = model == 0 ? 3000 + 17000 * t : model == 1 ? 2500 + 9000 * t : 16000 * (1 - 0.8 * t);
      tone.set(sr, fc);
    }
    float bits = model == 0 ? powf(2.f, 7.f + 12.f * t) : 0.f;                 // Digital: vintage (coarse) to modern
    double stages = 256.0 * pow(2.0, 4.0 * t);                                // BBD: the number of stages sets its clock
    double bbdInc = Min(1.0, stages / (2.0 * T / sr) / sr);
    float hiss = model == 2 ? DbG(-84.f + 34.f * t) : 0.f;
    double winc = 0.55 / sr, finc = 6.3 / sr;
    int fade = Max(1, (int)(0.005 * sr));
    const double T1 = T;
    const int xfLen = Max(1, (int)(0.02 * sr));
    if (Tcur < 0) Tcur = T1;
    for (int i = 0; i < n; i++) {
      if (xf == 0 && fabs(T1 - Tcur) > 0.5) { Tnew = T1; xf = xfLen; }
      const float xa = xf > 0 ? 1.f - (float)xf / xfLen : 0.f;
      T = Tcur;
      double d = T, dn = Tnew, wf = 1;
      if (model == 2) {   // Tape: wow and flutter
        wow += winc; flut += finc; wow -= floor(wow); flut -= floor(flut);
        wf = 1 + t * (0.003 * sin(kTwoPi * wow) + 0.0008 * sin(kTwoPi * flut));
        d *= wf;
      }
      float w = 1;
      if (rev) {   // Direction: each slice of the line plays backwards
        rc += 1;
        if (rc >= T) rc -= T;
        d = 2 * rc + 1;
        w = Min(1.f, Min((float)rc / fade, (float)(T - rc) / fade));
      }
      d = Clamp(d, 1.0, (double)dl[0].size() - 8);
      float o[2] = {dl[0].at(d) * w, dl[1].at(d) * w};
      if (xf > 0) {
        if (rev) { Tcur = Tnew; xf = 0; }   // (reversed slices: the new length starts with the next slice)
        else {
          dn = Clamp(dn * wf, 1.0, (double)dl[0].size() - 8);
          for (int c = 0; c < 2; c++) o[c] += xa * (dl[c].at(dn) - o[c]);
          if (--xf == 0) Tcur = Tnew;
        }
      }
      if (!freeze) {
        bool takeB = false;
        if (model == 1) { bbdPh += bbdInc; if (bbdPh >= 1) { bbdPh -= 1; takeB = true; } }
        for (int c = 0; c < 2; c++) {
          float y = o[c];
          if (model == 1) { if (takeB || bbdInc >= 1) hold[c] = y; y = hold[c]; }   // the BBD's clock (aliasing at low settings)
          y = tone.lp(y, c);
          if (model == 0 && t < 0.99f) y = roundf(y * bits) / bits;
          if (model != 0) y = tanhf(y * 1.1f) / 1.1f;
          o[c] = y;
        }
      }
      float in = (L[i] + R[i]) * 0.5f;
      if (freeze) {   // hold the line's contents: no input, no decay
        dl[0].push(dl[0].at(T)); dl[1].push(dl[1].at(T));
      } else if (pong) {
        dl[0].push(Flush(in + fb * o[1]));
        dl[1].push(Flush(fb * o[0]));
      } else {
        dl[0].push(Flush(L[i] + fb * o[0]));
        dl[1].push(Flush(R[i] + fb * o[1]));
      }
      if (hiss > 0) { o[0] += hiss * rng.white(); o[1] += hiss * rng.white(); }
      L[i] = o[0];
      R[i] = o[1];
    }
  }
  void reset() override { dl[0].clear(); dl[1].clear(); tone.clear(); rc = 0; Tcur = -1; xf = 0; wow = flut = bbdPh = 0; hold[0] = hold[1] = 0; rng = Rng(); dc.clear(); }   // (10.74: wow, flutter, hiss from their start)
};

// ================================================================ Reverb
// an 8-line feedback delay network with damping, shared by the hall, plate and room
struct Fdn {
  static const int N = 8;
  DelayLine line[N];
  float lp[N] = {}, d[N] = {}, g[N] = {}, lc = 1;
  float dc[N] = {-1, -1, -1, -1, -1, -1, -1, -1}, gk = 0.001f;   // 10.72: the lengths glide to Size's (see GlideK)
  double mph = 0;
  void init(double sr, double maxS) { for (int i = 0; i < N; i++) line[i].init((int)(sr * maxS)); gk = (float)GlideK(sr); }
  void set(double sr, const float* base, float scale, float rt60, float dampHz) {
    lc = OnePoleCoef(sr, dampHz);
    for (int i = 0; i < N; i++) {
      d[i] = Min((float)(line[i].mask - 8), (float)(base[i] * scale * sr));
      g[i] = powf(10.f, -3.f * d[i] / (float)sr / Max(0.05f, rt60));
    }
  }
  void run(float inL, float inR, float* oL, float* oR, double sr) {
    mph += 0.7 / sr;
    if (mph >= 1) mph -= 1;
    float m = (float)sin(kTwoPi * mph) * 6.f;   // slow modulation of two lines (less ringing)
    float o[N], s = 0;
    for (int k = 0; k < N; k++) { GlideTo(dc[k], d[k], gk); o[k] = line[k].at(dc[k] + (k == 2 ? m : k == 5 ? -m : 0)); s += o[k]; }
    s *= 2.f / N;
    float l = 0, r = 0;
    for (int k = 0; k < N; k++) {
      float v = (o[k] - s) * g[k];
      lp[k] += lc * (v - lp[k]);
      line[k].push(Flush(lp[k] + ((k & 1) ? inR : inL)));
      if (k & 1) r += o[k]; else l += o[k];
    }
    *oL = l * 0.35f;
    *oR = r * 0.35f;
  }
  void clear() { for (int i = 0; i < N; i++) { line[i].clear(); lp[i] = 0; dc[i] = -1; } mph = 0; }   // (10.74: the modulation from its start)
};
struct Diffuser {   // a chain of all-passes
  DelayLine ap[6];
  float len[6] = {};
  int n = 0;
  void init(double sr, int count, const float* secs) { n = count; for (int i = 0; i < n; i++) { ap[i].init((int)(sr * secs[i] * 1.6) + 8); len[i] = (float)(secs[i] * sr); } }
  float run(float x, float gk, float scale = 1) {
    for (int a = 0; a < n; a++) {
      float dd = ap[a].at(Max(1.f, len[a] * scale));
      float v = x + gk * dd;
      ap[a].push(Flush(v));
      x = dd - gk * v;
    }
    return x;
  }
  void clear() { for (int i = 0; i < n; i++) ap[i].clear(); }
};

static const float kHallBase[8] = {0.0353f, 0.0419f, 0.0467f, 0.0523f, 0.0581f, 0.0647f, 0.0701f, 0.0773f};
static const float kPlateBase[8] = {0.0113f, 0.0149f, 0.0181f, 0.0211f, 0.0239f, 0.0277f, 0.0307f, 0.0347f};
static const float kRoomBase[8] = {0.0131f, 0.0157f, 0.0179f, 0.0199f, 0.0223f, 0.0251f, 0.0281f, 0.0311f};

// Hall / Plate: the envelope's contour (Shape, Spread) comes from a set of taps feeding the network
struct FxHallPlate : FxDsp {
  bool plate;
  DelayLine pre[2];
  Diffuser dif[2];
  Fdn fdn;
  float kk[6] = {-1, -1, -1, -1, -1, -1};
  float tapS[8] = {}, tapG[8] = {}, tapC[8] = {-1, -1, -1, -1, -1, -1, -1, -1};   // (10.72: tapC glides to tapS)
  FxHallPlate(double s, bool pl) : plate(pl) {
    sr = s;
    outG = pl ? 1.f : 2.2f;   // 9.55: the Hall's tail as loud as designed
    pre[0].init((int)(s * 1.3)); pre[1].init((int)(s * 1.3));
    static const float dh[4] = {0.0047f, 0.0036f, 0.0127f, 0.0093f}, dp[6] = {0.0031f, 0.0023f, 0.0079f, 0.0061f, 0.0107f, 0.0137f};
    dif[0].init(s, pl ? 6 : 4, pl ? dp : dh);
    dif[1].init(s, pl ? 6 : 4, pl ? dp : dh);
    fdn.init(s, 0.24);
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    // Hall: Time Size Diffusion Shape Spread Predelay; Plate: Time Size Diffusion Predelay Shape
    float time = p[0] * 0.001f, size = Clamp(p[1], 0.f, 1.f), diff = Clamp(p[2], 0.f, 1.f);
    float shape = Clamp(plate ? p[4] : p[3], 0.f, 1.f), spread = plate ? 0.25f : Clamp(p[4], 0.f, 1.f);
    float predel = (plate ? p[3] : p[5]) * 0.001f;
    float scale = plate ? 0.6f + 1.4f * size : 0.5f + 1.0f * size;   // Size: also a master for Time and Spread
    if (memcmp(kk, p, sizeof kk)) {
      memcpy(kk, p, sizeof kk);
      // a low Shape decays quickly; 9.55: the Hall's decay is its Time at the design's defaults (Size 49 %, Shape 29 %)
      float rt = plate ? time * (0.35f + 0.65f * shape) : time * 1.085f * (scale / 0.99f) * ((0.35f + 0.65f * shape) / 0.5385f);
      fdn.set(sr, plate ? kPlateBase : kHallBase, scale, rt, plate ? 9000.f : 6000.f);
      float sp = (0.01f + 0.5f * spread) * (plate ? 1.f : scale);
      float sum = 0;
      for (int j = 0; j < 8; j++) {   // Shape: explosive start and fast fall (low) .. slow build and sustain (high)
        float u = j / 7.f;
        float rise = shape < 0.05f ? 1.f : Min(1.f, (u + 0.05f) / (shape * 0.9f + 0.05f));
        float e = rise * powf(1 - u * 0.95f, (1 - shape) * 5.f);
        tapS[j] = (float)Min((double)pre[0].mask - 8, (predel + sp * u) * sr + 1);
        tapG[j] = e;
        sum += e;
      }
      for (int j = 0; j < 8; j++) tapG[j] /= Max(sum, 1e-3f) * 0.6f;
    }
    float gk = 0.3f + 0.45f * diff;
    for (int i = 0; i < n; i++) {
      pre[0].push(L[i]); pre[1].push(R[i]);
      float a = 0, b = 0;
      for (int j = 0; j < 8; j++) { GlideTo(tapC[j], tapS[j], fdn.gk); a += tapG[j] * pre[0].at(tapC[j]); b += tapG[j] * pre[1].at(tapC[j]); }
      a = dif[0].run(a, gk);
      b = dif[1].run(b, gk, 1.07f);
      float l, r;
      fdn.run(a * 0.4f, b * 0.4f, &l, &r, sr);
      L[i] = l * outG;
      R[i] = r * outG;
    }
  }
  void reset() override { pre[0].clear(); pre[1].clear(); dif[0].clear(); dif[1].clear(); fdn.clear(); for (float& t : tapC) t = -1; }
  float outG = 1;
};

struct FxRoomDsp : FxDsp {   // early reflections + a late tail; Spread sets the stereo width (9.52)
  DelayLine pre[2];
  Diffuser dif[2];
  Fdn fdn;
  float kk[5] = {-1, -1, -1, -1, -1};
  double erC[12] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};   // 10.72: the reflections glide (see GlideK)
  FxRoomDsp(double s) {
    sr = s;
    pre[0].init((int)(s * 0.7)); pre[1].init((int)(s * 0.7));
    static const float dh[3] = {0.0029f, 0.0041f, 0.0067f};
    dif[0].init(s, 3, dh); dif[1].init(s, 3, dh);
    fdn.init(s, 0.12);
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    static const float erT[12] = {0.0031f, 0.0053f, 0.0071f, 0.0097f, 0.0119f, 0.0137f, 0.0163f, 0.0191f, 0.0223f, 0.0257f, 0.0293f, 0.0331f};
    static const float erG[12] = {0.9f, -0.8f, 0.72f, 0.66f, -0.6f, 0.54f, 0.48f, -0.43f, 0.38f, 0.33f, -0.29f, 0.25f};
    float size = Clamp(p[1], 0.f, 1.f), diff = Clamp(p[2], 0.f, 1.f), late = 0.6f, wid = 2.f * Clamp(p[3], 0.f, 1.f);
    float scale = 0.3f + 2.2f * size, predel = p[4] * 0.001f;
    if (memcmp(kk, p, sizeof kk)) { memcpy(kk, p, sizeof kk); fdn.set(sr, kRoomBase, scale, p[0] * 0.001f, 7000.f); }
    double er[12];
    for (int k = 0; k < 12; k++) er[k] = Min((double)pre[0].mask - 8, (predel + erT[k] * scale) * sr + 1);
    float gk = 0.25f + 0.5f * diff;
    for (int i = 0; i < n; i++) {
      pre[0].push(L[i]); pre[1].push(R[i]);
      float eL = 0, eR = 0;
      for (int k = 0; k < 12; k++) {
        GlideTo(erC[k], er[k], (double)fdn.gk);
        float a = pre[0].at(erC[k]), b = pre[1].at(erC[k]);
        if (k & 1) { eL += erG[k] * b; eR += erG[k] * a; } else { eL += erG[k] * a; eR += erG[k] * b; }
      }
      eL *= 0.3f; eR *= 0.3f;
      float l, r;
      fdn.run(dif[0].run(eL, gk) * 0.5f, dif[1].run(eR, gk, 1.09f) * 0.5f, &l, &r, sr);
      float wl = eL + l * late, wr = eR + r * late;
      float m = 0.5f * (wl + wr), sd = 0.5f * (wl - wr) * wid;
      L[i] = m + sd;
      R[i] = m - sd;
    }
  }
  void reset() override { pre[0].clear(); pre[1].clear(); dif[0].clear(); dif[1].clear(); fdn.clear(); for (double& t : erC) t = -1; }
};

struct FxInverse : FxDsp {   // a rising envelope that stops Time after the predelay
  static const int kTaps = 28;
  DelayLine line[2];
  Diffuser dif[2];
  double tsC[kTaps];   // 10.72: the taps glide to Time / Predelay's (see GlideK)
  FxInverse(double s) {
    for (double& t : tsC) t = -1;
    sr = s;
    line[0].init((int)(s * 2.6)); line[1].init((int)(s * 2.6));
    static const float dh[4] = {0.0013f, 0.0019f, 0.0029f, 0.0037f};   // short: the end of the effect stays sharp
    dif[0].init(s, 4, dh); dif[1].init(s, 4, dh);
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    float time = Clamp(p[0], 50.f, 2000.f) * 0.001f, predel = Clamp(p[1], 0.f, 500.f) * 0.001f, diff = Clamp(p[2], 0.f, 1.f);
    double ts[kTaps];
    float tg[kTaps], sum = 0;
    for (int k = 0; k < kTaps; k++) {
      float u = (k + 0.37f * (k % 3)) / kTaps;
      ts[k] = Min((double)line[0].mask - 8, (predel + time * u) * sr + 1);
      tg[k] = (0.15f + u) * ((k & 1) ? -1.f : 1.f);
      sum += fabsf(tg[k]);
    }
    for (int k = 0; k < kTaps; k++) tg[k] *= 2.2f / sum;
    float gk = 0.3f + 0.45f * diff;
    const double glk = GlideK(sr);
    for (int i = 0; i < n; i++) {
      line[0].push(dif[0].run(L[i], gk));
      line[1].push(dif[1].run(R[i], gk, 1.13f));
      float l = 0, r = 0;
      for (int k = 0; k < kTaps; k++) {
        GlideTo(tsC[k], ts[k], glk);
        const double t = tsC[k];
        if (k & 1) { l += tg[k] * line[1].at(t); r += tg[k] * line[0].at(t * 1.01); }
        else { l += tg[k] * line[0].at(t); r += tg[k] * line[1].at(t * 0.99); }
      }
      L[i] = l;
      R[i] = r;
    }
  }
  void reset() override { line[0].clear(); line[1].clear(); dif[0].clear(); dif[1].clear(); for (double& t : tsC) t = -1; }
};

struct FxTinCan : FxDsp {   // a cheap, grainy little room: half rate, 12 bits, 4 lines
  static const int N = 4;
  DelayLine line[N];
  float lp[N] = {}, d[N] = {}, g[N] = {}, lc = 1;
  float kk[5] = {-1, -1, -1, -1, -1};
  bool odd = false;
  float holdL = 0, holdR = 0, inL = 0, inR = 0;
  FxTinCan(double s) { sr = s; for (int i = 0; i < N; i++) line[i].init((int)(s * 0.25)); }
  void process(float* L, float* R, int n, const float* p, double) override {
    if (memcmp(kk, p, sizeof kk)) {
      memcpy(kk, p, sizeof kk);
      static const float base[N] = {0.0101f, 0.0137f, 0.0173f, 0.0211f};
      float size = Clamp(p[0], 0.f, 1.f), pinch = Clamp(p[3], 0.f, 1.f), squeeze = Clamp(p[4], 0.f, 1.f);
      float rt = 0.1f * powf(60.f, Clamp(p[1], 0.f, 1.f));
      lc = OnePoleCoef(sr * 0.5, 12000.0 * pow(0.05, (double)Clamp(p[2], 0.f, 1.f)));
      for (int i = 0; i < N; i++) {
        float ratio = base[i] / base[0];
        ratio = 1 + (ratio - 1) * (1 - 0.9f * pinch);   // Pinch: the lengths close up (metallic)
        ratio = powf(ratio, 1 + 2.5f * squeeze);          // Squeeze: they spread apart
        d[i] = Min((float)(line[i].mask - 8), base[0] * ratio * (0.5f + 4.f * size) * (float)sr * 0.5f);
        g[i] = powf(10.f, -3.f * d[i] / (float)(sr * 0.5) / rt);
      }
    }
    for (int i = 0; i < n; i++) {
      inL += L[i]; inR += R[i];
      odd = !odd;
      if (odd) {   // runs at half the rate
        float x = (inL + inR) * 0.25f;
        inL = inR = 0;
        float o[N], s = 0;
        for (int k = 0; k < N; k++) { o[k] = line[k].at(d[k]); s += o[k]; }
        s *= 2.f / N;
        float l = 0, r = 0;
        for (int k = 0; k < N; k++) {
          float v = (o[k] - s) * g[k];
          lp[k] += lc * (v - lp[k]);
          line[k].push(Flush(lp[k] + ((k & 1) ? -x : x) * 0.5f));
          if (k & 1) r += o[k]; else l += o[k];
        }
        holdL = roundf(Clamp(l * 0.6f, -1.f, 1.f) * 2048.f) / 2048.f;
        holdR = roundf(Clamp(r * 0.6f, -1.f, 1.f) * 2048.f) / 2048.f;
      }
      L[i] = holdL;
      R[i] = holdR;
    }
  }
  void reset() override { for (int i = 0; i < N; i++) { line[i].clear(); lp[i] = 0; } holdL = holdR = inL = inR = 0; }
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
    case FX_AMBER: return new FxAmber(sr);
    case FX_PHASEMOD: return new FxPhaseMod(sr);
    case FX_FREEZER: return new FxFreezer(sr);
    case FX_BLOOM: return new FxBloom(sr);
    case FX_HALL: return new FxHallPlate(sr, false);
    case FX_PLATE: return new FxHallPlate(sr, true);
    case FX_ROOM: return new FxRoomDsp(sr);
    case FX_INVERSE: return new FxInverse(sr);
    case FX_TINCAN: return new FxTinCan(sr);
    default: return nullptr;
  }
}

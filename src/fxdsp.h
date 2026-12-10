// Heist - DSP building blocks shared by the effect devices (fx.cpp, fxdev.cpp)
#pragma once
#include "fx.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

static const double kTwoPi = 6.283185307179586;
static inline float Flush(float x) { return fabsf(x) < 1e-20f ? 0.f : x; }
static inline float DbG(float db) { return powf(10.f, db / 20.f); }
static inline float GainDb(float g) { return g > 1e-6f ? 20.f * log10f(g) : -120.f; }
static inline float OnePoleCoef(double sr, double hz) { return (float)(1.0 - exp(-kTwoPi * hz / sr)); }
// 10.72: a delay length moved by its knob glides there (about 20 ms) instead of jumping a block at a time (it clicked)
static inline double GlideK(double sr) { return 1.0 - exp(-1.0 / (0.02 * sr)); }
template <class T> static inline void GlideTo(T& cur, T target, T k) { cur = cur < 0 ? target : cur + (target - cur) * k; }
static inline float TimeCoef(double sr, double ms) { return ms <= 0 ? 1.f : (float)(1.0 - exp(-1.0 / (ms * 0.001 * sr))); }

static inline double Flush(double x) { return fabs(x) < 1e-30 ? 0.0 : x; }
// RBJ biquad: 0 LP, 1 HP, 2 peak, 3 BP (0 dB peak), 4 low shelf, 5 high shelf, 6 notch, 7 allpass, 8 BP (constant skirt)
// 10.89: T = the coefficients' and state's type (float as before; double where a low bell is designed at twice the rate)
template <class T> struct BiquadT {
  T b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  T z1[2] = {0, 0}, z2[2] = {0, 0};
  void set(int type, double sr, double f, double q, double gainDb = 0) {
    f = fmin(fmax(f, 10.0), sr * 0.49);
    q = fmax(q, 0.05);
    double w = kTwoPi * f / sr, c = cos(w), s = sin(w), al = s / (2 * q);
    double A = pow(10.0, gainDb / 40), B0, B1, B2, A0, A1, A2;
    if (type == 9) {   // 10.89: a bell whose width is kept in octaves (the Q's at low frequencies), as the design's EQ bells
      const double ln2 = 0.6931471805599453, bw = 2 / ln2 * asinh(1 / (2 * q));
      al = s * sinh(ln2 / 2 * bw * w / s);
      type = 2;
    }
    switch (type) {
      case 0: B0 = (1 - c) / 2; B1 = 1 - c; B2 = (1 - c) / 2; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;
      case 1: B0 = (1 + c) / 2; B1 = -(1 + c); B2 = (1 + c) / 2; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;
      case 2: B0 = 1 + al * A; B1 = -2 * c; B2 = 1 - al * A; A0 = 1 + al / A; A1 = -2 * c; A2 = 1 - al / A; break;
      case 4: {
        double sq = 2 * sqrt(A) * al;
        B0 = A * ((A + 1) - (A - 1) * c + sq); B1 = 2 * A * ((A - 1) - (A + 1) * c); B2 = A * ((A + 1) - (A - 1) * c - sq);
        A0 = (A + 1) + (A - 1) * c + sq; A1 = -2 * ((A - 1) + (A + 1) * c); A2 = (A + 1) + (A - 1) * c - sq;
        break;
      }
      case 5: {
        double sq = 2 * sqrt(A) * al;
        B0 = A * ((A + 1) + (A - 1) * c + sq); B1 = -2 * A * ((A - 1) + (A + 1) * c); B2 = A * ((A + 1) + (A - 1) * c - sq);
        A0 = (A + 1) - (A - 1) * c + sq; A1 = 2 * ((A - 1) - (A + 1) * c); A2 = (A + 1) - (A - 1) * c - sq;
        break;
      }
      case 6: B0 = 1; B1 = -2 * c; B2 = 1; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;
      case 7: B0 = 1 - al; B1 = -2 * c; B2 = 1 + al; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;
      case 8: B0 = q * al; B1 = 0; B2 = -q * al; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;
      default: B0 = al; B1 = 0; B2 = -al; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;
    }
    b0 = (T)(B0 / A0); b1 = (T)(B1 / A0); b2 = (T)(B2 / A0); a1 = (T)(A1 / A0); a2 = (T)(A2 / A0);
  }
  float run(float xf, int ch) {
    T x = xf, y = b0 * x + z1[ch];
    z1[ch] = Flush(b1 * x - a1 * y + z2[ch]);
    z2[ch] = Flush(b2 * x - a2 * y);
    return (float)y;
  }
  void resp(double sr, double f, double* re, double* im) const {   // complex response at f
    double w = kTwoPi * f / sr;
    double cr = cos(w), ci = -sin(w), c2r = cos(2 * w), c2i = -sin(2 * w);
    double nr = b0 + b1 * cr + b2 * c2r, ni = b1 * ci + b2 * c2i;
    double dr = 1 + a1 * cr + a2 * c2r, di = a1 * ci + a2 * c2i;
    double dd = dr * dr + di * di;
    *re = (nr * dr + ni * di) / dd;
    *im = (ni * dr - nr * di) / dd;
  }
  float mag(double sr, double f) const { double r, i; resp(sr, f, &r, &i); return (float)sqrt(r * r + i * i); }
  void clear() { z1[0] = z1[1] = z2[0] = z2[1] = 0; }
};
typedef BiquadT<float> Biquad;

// 10.89: 2x oversampling (polyphase IIR half-band: two chains of first-order all-passes; flat to 20 kHz, images ~96 dB down)
// up(): one input sample -> two at the double rate; down(): two -> one. One per channel.
struct Os2 {
  struct Path {
    float c[4], x[4] = {}, y[4] = {};
    float run(float v) {
      for (int i = 0; i < 4; i++) { float o = (v - y[i]) * c[i] + x[i]; x[i] = v; y[i] = Flush(o); v = y[i]; }
      return v;
    }
  };
  Path uA, uB, dA, dB;
  Os2() {
    static const float k[8] = {0.0436590835f, 0.1606995701f, 0.3182094824f, 0.4823709282f,
                               0.6311510964f, 0.7566466954f, 0.8614075414f, 0.9542069109f};
    for (int i = 0; i < 4; i++) { uA.c[i] = dA.c[i] = k[i * 2]; uB.c[i] = dB.c[i] = k[i * 2 + 1]; }
  }
  void up(float v, float& s0, float& s1) { s0 = uA.run(v); s1 = uB.run(v); }
  float down(float s0, float s1) { return 0.5f * (dA.run(s1) + dB.run(s0)); }
  void clear() { *this = Os2(); }
};
// 10.89: the same half-band round trip with nothing between: the phase a 2x device adds, for its dry signal (FxDsp::alignDry)
struct DryAlign {
  Os2 os[2][2];   // [which][channel]
  void run(float* L, float* R, int n, int which) {
    float* io[2] = {L, R};
    Os2* o = os[which & 1];
    for (int c = 0; c < 2; c++)
      for (int i = 0; i < n; i++) { float a, b; o[c].up(io[c][i], a, b); io[c][i] = o[c].down(a, b); }
  }
  void clear() { for (auto& w : os) for (auto& c : w) c.clear(); }
};

// 10.89: first-order shelf (bilinear): `hz` is where the gain is half its dB (the DJ EQ's shelves)
struct Shelf1 {
  float b0 = 1, b1 = 0, a1 = 0, z[2] = {0, 0};
  void set(double sr, double hz, double gainDb, bool high) {
    double g = pow(10.0, gainDb / 20), r = sqrt(g), K = 2 * sr, w = K * tan(0.5 * kTwoPi * fmin(hz, sr * 0.49) / sr);
    double B1, B0, A1, A0;   // H(s) = (B1 s + B0) / (A1 s + A0)
    if (high) { B1 = g; B0 = r * w; A1 = 1; A0 = r * w; }
    else { B1 = 1; B0 = r * w; A1 = 1; A0 = w / r; }
    double n0 = B1 * K + B0, n1 = B0 - B1 * K, d0 = A1 * K + A0, d1 = A0 - A1 * K;
    b0 = (float)(n0 / d0); b1 = (float)(n1 / d0); a1 = (float)(d1 / d0);
  }
  float run(float x, int ch) { float y = b0 * x + z[ch]; z[ch] = Flush(b1 * x - a1 * y); return y; }
  float mag(double sr, double f) const {
    double w = kTwoPi * f / sr, nr = b0 + b1 * cos(w), ni = -b1 * sin(w), dr = 1 + a1 * cos(w), di = -a1 * sin(w);
    return (float)sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
  }
  void clear() { z[0] = z[1] = 0; }
};

// first-order low / high pass (matched pole)
struct OnePole {
  float a = 1, z[2] = {0, 0};
  void set(double sr, double hz) { a = OnePoleCoef(sr, fmin(hz, sr * 0.49)); }
  float lp(float x, int c) { z[c] = Flush(z[c] + a * (x - z[c])); return z[c]; }
  float hp(float x, int c) { return x - lp(x, c); }
  // magnitude of the low pass at f (for displays)
  float magLP(double sr, double f) const {
    double w = kTwoPi * f / sr, p = 1 - a;
    double re = 1 - p * cos(w), im = p * sin(w);
    return (float)(a / sqrt(re * re + im * im));
  }
  void clear() { z[0] = z[1] = 0; }
};

struct DelayLine {
  float* d = nullptr;
  int mask = 0, w = 0;
  void init(int minLen) { int n = 1; while (n < minLen + 4) n <<= 1; d = (float*)calloc(n, sizeof(float)); mask = n - 1; w = 0; }
  ~DelayLine() { free(d); }
  void push(float x) { d[w] = x; w = (w + 1) & mask; }
  float at(double delay) const {   // delay in samples (>= 1)
    double rp = w - delay;
    int i = (int)floor(rp);
    float f = (float)(rp - i);
    float a = d[i & mask], b = d[(i + 1) & mask];
    return a + (b - a) * f;
  }
  float tap(int delay) const { return d[(w - delay) & mask]; }
  int size() const { return mask + 1; }
  void clear() { memset(d, 0, (mask + 1) * sizeof(float)); }
};

// 10.90: the classic two-integrator state-variable filter, as designed (1x, double):
// lp += f*bp; hp = x - lp - q*bp; bp += f*hp  ->  LP f^2 z^-1, BP f(1 - z^-1), HP (1 - z^-1)^2 over 1 - (2 - f^2 - fq) z^-1 + (1 - fq) z^-2
struct Svf2 {
  double f = 0.1, q = 1.4, lp[2] = {0, 0}, bp[2] = {0, 0};
  void run(double x, int c, double* l, double* b, double* h) {
    double L = lp[c] + f * bp[c];
    double H = x - L - q * bp[c];
    double B = bp[c] + f * H;
    lp[c] = Flush(L); bp[c] = Flush(B);
    *l = L; *b = B; *h = H;
  }
  // response at w (radians per sample): out = lo*LP + bo*BP + ho*HP
  static void resp(double f, double q, double w, double lo, double bo, double ho, double* re, double* im) {
    double c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    double a1 = -(2 - f * f - f * q), a2 = 1 - f * q;
    double dr = 1 + a1 * c1 + a2 * c2, di = -a1 * s1 - a2 * s2;            // 1 + a1 z^-1 + a2 z^-2
    double nr = lo * f * f * c1 + bo * f * (1 - c1) + ho * (1 - 2 * c1 + c2);
    double ni = -lo * f * f * s1 + bo * f * s1 + ho * (2 * s1 - s2);
    double dd = dr * dr + di * di;
    *re = (nr * dr + ni * di) / dd; *im = (ni * dr - nr * di) / dd;
  }
  void clear() { lp[0] = lp[1] = bp[0] = bp[1] = 0; }
};

// topology-preserving state-variable filter (2-pole, resonant)
struct Svf {
  float g = 0.1f, k = 1.4f, a1 = 0, a2 = 0, a3 = 0;
  float ic1[2] = {0, 0}, ic2[2] = {0, 0};
  void set(double sr, double f, double kk) {
    f = fmin(fmax(f, 5.0), sr * 0.47);
    g = (float)tan(3.141592653589793 * f / sr);
    k = (float)kk;
    a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;
  }
  void run(float x, int c, float* lp, float* bp, float* hp) {
    float v3 = x - ic2[c];
    float v1 = a1 * ic1[c] + a2 * v3;
    float v2 = ic2[c] + a2 * ic1[c] + a3 * v3;
    ic1[c] = Flush(2 * v1 - ic1[c]);
    ic2[c] = Flush(2 * v2 - ic2[c]);
    *lp = v2; *bp = v1; *hp = x - k * v1 - v2;
  }
  void clear() { ic1[0] = ic1[1] = ic2[0] = ic2[1] = 0; }
};

// analog-prototype 2-pole response (for displays): m = 0 LP, 1 BP (unity peak), 2 HP, 3 peak, 4 notch
static inline float SvfMag(double f, double fc, double k, int m) {
  double w = f / fc, dr = 1 - w * w, di = k * w, nr = 0, ni = 0;
  switch (m) {
    case 0: nr = 1; break;
    case 1: ni = k * w; break;
    case 2: nr = -w * w; break;
    case 3: nr = 1 + w * w; break;
    default: nr = 1 - w * w; break;
  }
  return (float)sqrt((nr * nr + ni * ni) / (dr * dr + di * di));
}

// small, fast noise
struct Rng {
  unsigned s = 22222;
  float white() { s = s * 1664525u + 1013904223u; return (float)((int)(s >> 8) - 8388608) / 8388608.f; }
};
struct Pink {   // Paul Kellet's economy pink filter
  float b0 = 0, b1 = 0, b2 = 0;
  float run(float w) { b0 = 0.99765f * b0 + w * 0.0990460f; b1 = 0.96300f * b1 + w * 0.2965164f; b2 = 0.57000f * b2 + w * 1.0526913f; return (b0 + b1 + b2 + w * 0.1848f) * 0.25f; }
};

// envelope follower (peak, attack / release in ms)
struct EnvF {
  float e = 0, at = 1, rt = 1;
  void set(double sr, double atkMs, double relMs) { at = TimeCoef(sr, atkMs); rt = TimeCoef(sr, relMs); }
  float run(float x) { x = fabsf(x); e = Flush(e + (x > e ? at : rt) * (x - e)); return e; }
};

// a transient processor: attack and sustain gains from a fast and a slow envelope (Envelope Shaper, Drum Dynamics, Restore)
struct TransientCore {
  EnvF fast, slow;
  float gs = 1;
  float sm = 0.001f;
  void setTimes(double sr, double fa, double fr, double sa, double sr2) { fast.set(sr, fa, fr); slow.set(sr, sa, sr2); sm = TimeCoef(sr, 1.0); }
  // returns the gain for this sample: att / sus in -1..1, thr = the detector's floor (linear)
  float run(float det, float att, float sus, float thr) {
    float f = fast.run(det), s = slow.run(det);
    float w = f > thr ? 1.f : f / Max(thr, 1e-9f);   // quiet passages are left alone
    float ta = f > s ? (f - s) / (f + 1e-9f) : 0.f;    // attack phase: the fast envelope is above the slow one
    float ts = s > f ? (s - f) / (s + 1e-9f) : 0.f;    // release phase: the fast one has fallen below
    float db = w * (att * 24.f * ta + sus * 24.f * ts);
    float g = DbG(Clamp(db, -40.f, 24.f));
    gs += sm * (g - gs);
    return gs;
  }
  void clear() { fast.e = slow.e = 0; gs = 1; }
};

// level-dependent saturation of the whole output (not a peak clipper: the output can still pass 0 dB)
static inline float Saturate(float x) { return 0.55f * x + 0.45f * tanhf(x * 1.2f) / 1.2f * 1.5f; }

// waveshaper models (Shaped Distortion, Maul, Driver)
#define kShapeModels "Thru|Tanh|Diode|Op-amp|JFET|Transistor|OTA|Tube|Diff|Half Rect|Tri|RM - Sin|RM - Tri|RM - Saw|RM - Sqr|RM - White|RM - Pink|OD Asym|OD Soft|OD Shred|OD Tannin|Clip|Clip Hard|Clip Rect|Clip Half|Clip Half Rec|Clip Full Rec|Poly 1|Poly 2|Poly 3|Poly 4|Bit Redux|SR Redux"
// (9.76: the design's 33 models in its order; projects from before 9.76 are remapped on load)
enum { SH_THRU, SH_TANH, SH_DIODE, SH_OPAMP, SH_JFET, SH_TRANS, SH_OTA, SH_TUBE, SH_DIFF, SH_HALFR, SH_TRI,
       SH_RMSIN, SH_RMTRI, SH_RMSAW, SH_RMSQR, SH_RMWHITE, SH_RMPINK,
       SH_ODASYM, SH_ODSOFT, SH_ODSHRED, SH_ODTANNIN, SH_CLIP, SH_CLIPHARD, SH_CLIPRECT, SH_CLIPHALF, SH_CLIPHALFR, SH_CLIPFULLR,
       SH_POLY1, SH_POLY2, SH_POLY3, SH_POLY4, SH_BITREDUX, SH_SRREDUX, SH_COUNT };
struct Shaper {
  float prev[2] = {0, 0}, hold[2] = {0, 0}, ph[2] = {0, 0};
  double dcz[2] = {0, 0};   // 10.72: a 10 Hz DC block after every model but Thru (Poly 2 / Poly 4 sat at a DC offset in silence)
  float dcA = 0.0014f;      // 10.75: in double - and starting at the model's own offset with no input (a reset made it thump)
  bool dcFresh[2] = {true, true};
  int dcModel[2] = {-1, -1};   // 10.75: the model the DC state was for (a switch to / from Poly 2 / Poly 4 moves it along - no thump)
  static double ZeroOut(int m) { return m == SH_POLY2 ? -0.5 : m == SH_POLY4 ? 0.5 : 0.0; }   // (its output with no input)
  double osc = 0, oscK = 0.0025;   // (the RM models' carrier: its rate rises with the drive; oscK set for 48 kHz by setSr)
  void setSr(double sr) { oscK = 0.0025 * 48000.0 / Max(1000.0, sr); dcA = OnePoleCoef(sr, 10.0); }
  Rng rng;
  Pink pink[2];
  float carrier(int m, int c, float drive) {
    if (c == 0) { osc += oscK * Clamp(drive, 1.f, 180.f); osc -= floor(osc); }
    double t = osc;
    switch (m) {
      case SH_RMSIN: return (float)sin(6.283185307179586 * t);
      case SH_RMTRI: return (float)(t < 0.5 ? 4 * t - 1 : 3 - 4 * t);
      case SH_RMSAW: return (float)(2 * t - 1);
      case SH_RMSQR: return t < 0.5 ? 1.f : -1.f;
      case SH_RMWHITE: return rng.white();
      default: return pink[c].run(rng.white()) * 2.5f;
    }
  }
  float run(int m, float x, int c, float drive) {
    float y;
    switch (m) {
      case SH_THRU: y = x / Max(1.f, drive); break;   // (no shaping: the drive's gain taken back out)
      case SH_TANH: y = tanhf(x); break;
      case SH_DIODE: y = x >= 0 ? 1.f - expf(-x) : -(1.f - expf(x * 1.3f)) / 1.3f * 1.15f; break;
      case SH_OPAMP: y = Clamp(x * (1.5f - 0.5f * x * x / (1 + x * x * 0.5f)), -1.f, 1.f); break;
      case SH_JFET: y = x >= 0 ? x / (1 + 0.6f * x) : x / (1 - 1.4f * x); y = tanhf(y * 1.2f); break;
      case SH_TRANS: y = x / sqrtf(1 + x * x); break;
      case SH_OTA: y = tanhf(x * 0.8f + 0.1f) - tanhf(0.1f); break;
      case SH_TUBE: { float a = x + 0.15f * x * x; y = a / (1 + fabsf(a)) * 1.25f; break; }
      case SH_DIFF: { float d = x - prev[c]; prev[c] = x; y = tanhf(x + 2.f * d); break; }
      case SH_HALFR: y = x > 0 ? tanhf(x) : 0.f; break;
      case SH_TRI: { float t = x * 0.25f + 0.25f; t -= floorf(t); y = 4 * fabsf(t - 0.5f) - 1; y = -y; break; }   // folding
      case SH_POLY1: { float a = Clamp(x, -1.f, 1.f); y = 1.5f * a - 0.5f * a * a * a; break; }
      case SH_POLY2: { float a = Clamp(x, -1.f, 1.f); y = 2 * a * a - 1 + a; y *= 0.5f; break; }      // 2nd harmonic
      case SH_POLY3: { float a = Clamp(x, -1.f, 1.f); y = 4 * a * a * a - 3 * a; break; }             // 3rd harmonic
      case SH_POLY4: { float a = Clamp(x, -1.f, 1.f), a2 = a * a; y = 8 * a2 * a2 - 8 * a2 + 1 + a; y *= 0.5f; break; }
      case SH_ODASYM: y = x > 0 ? tanhf(x) : tanhf(x * 0.5f) * 1.4f; break;
      case SH_ODSOFT: y = x / (1 + fabsf(x)); break;
      case SH_ODSHRED: { float a = tanhf(x * 2); y = a * (1 - 0.3f * fabsf(sinf(x * 3))); break; }
      case SH_ODTANNIN: y = atanf(x * 1.5f) * 0.6366f + 0.05f * tanhf(x * x); break;
      case SH_RMSIN: case SH_RMTRI: case SH_RMSAW: case SH_RMSQR: case SH_RMWHITE: case SH_RMPINK:
        y = tanhf(x) * carrier(m, c, drive); break;
      case SH_CLIP: { float a = fabsf(x); y = a < 0.7f ? x : copysignf(0.7f + 0.3f * tanhf((a - 0.7f) / 0.3f), x); break; }   // a clip with a soft knee
      case SH_CLIPHARD: y = Clamp(x, -1.f, 1.f); break;
      case SH_CLIPRECT: y = Clamp(x * 8.f, -1.f, 1.f); break;   // clipped to a near-rectangle
      case SH_CLIPHALF: y = x > 0 ? Min(x, 1.f) : Max(x, -0.4f); break;
      case SH_CLIPHALFR: y = x > 0 ? Min(x, 1.f) : 0.f; break;
      case SH_CLIPFULLR: y = Min(fabsf(x), 1.f); break;
      case SH_BITREDUX: { float st = Max(2.f, 64.f / Max(1.f, drive)); y = roundf(Clamp(x, -1.f, 1.f) * st) / st; break; }
      case SH_SRREDUX: {
        ph[c] += 1.f / Max(1.f, drive);
        if (ph[c] >= 1.f) { ph[c] -= floorf(ph[c]); hold[c] = Clamp(x, -1.f, 1.f); }
        y = hold[c];
        break;
      }
      default: y = x;
    }
    if (m != SH_THRU) {
      if (dcFresh[c]) { dcFresh[c] = false; dcz[c] = ZeroOut(m); dcModel[c] = m; }
      else if (m != dcModel[c]) { dcz[c] += ZeroOut(m) - ZeroOut(dcModel[c]); dcModel[c] = m; }
      dcz[c] += dcA * (y - dcz[c]);
      if (fabs(dcz[c]) < 1e-30) dcz[c] = 0;
      y = (float)(y - dcz[c]);
    }
    return y;
  }
  void clear() { prev[0] = prev[1] = hold[0] = hold[1] = ph[0] = ph[1] = 0; dcz[0] = dcz[1] = 0; dcFresh[0] = dcFresh[1] = true; dcModel[0] = dcModel[1] = -1; osc = 0; pink[0] = pink[1] = Pink(); rng = Rng(); }
};

// 10.92: the compressors as designed (measured): a feed-forward compressor - an RMS detector (time rms) on the louder side,
// a gain law (threshold, slope = 1 - 1/ratio, a soft knee of width knee dB), the gain reduction smoothed in dB by two stages
// (stage 1: attack / release; stage 2, a share w2 of it: attack ta2 / release tr2) and an optional one-pole high pass in the
// path. Times in seconds.
struct CompCore {
  double sr = 44100;
  float thr = 0, slope = 0, knee = 0, mk = 1, w2 = 0;
  float aa = 1, ar = 1, aa2 = 1, ar2 = 1, am = 1, hc = 1;
  bool hp = false;
  float ms = 0, g1 = 0, g2 = 0, hz[2] = {0, 0}, hx[2] = {0, 0};
  static float Coef(double sr, double t) { return t <= 0 ? 1.f : (float)(1.0 - exp(-1.0 / (t * sr))); }
  void setTimes(double ta, double tr, double ta2, double tr2, float share, double trms) {
    aa = Coef(sr, ta); ar = Coef(sr, tr); aa2 = Coef(sr, ta2); ar2 = Coef(sr, tr2); w2 = share; am = Coef(sr, trms);
  }
  void setHp(double hz_) { hp = hz_ > 0; hc = hp ? (float)exp(-kTwoPi * hz_ / sr) : 1.f; }
  // (a negative knee, as fitted: nothing until knee/2 dB over, then the full law at once - a step)
  float law(float lv) const {
    float o = lv - thr;
    if (o <= -knee * 0.5f) return 0.f;
    if (knee <= 0 || o >= knee * 0.5f) return o * slope;
    float u = o + knee * 0.5f;
    return slope * u * u / (2 * knee);
  }
  float hpRun(float v, int c) {
    if (!hp) return v;
    float h = hc * (hz[c] + v - hx[c]);
    hx[c] = v; hz[c] = Flush(h);
    if (!(fabsf(h) < 1e30f)) hx[c] = hz[c] = 0;   // (a bad sample - Inf / NaN - must not stick in the filter)
    return h;
  }
  // the gain (linear) for this sample from the detector input (dl, dr); also keeps the reduction in dB
  float gain(float dl, float dr) {
    float d2 = Max(dl * dl, dr * dr);
    if (!(d2 < 1e10f)) d2 = 1e10f;   // (Inf / NaN in: held at +100 dBFS so the detector stays finite)
    ms = Flush(ms + am * (d2 - ms));
    float want = law(10.f * log10f(ms + 1e-20f));
    g1 += (want > g1 ? aa : ar) * (want - g1);
    g2 += (want > g2 ? aa2 : ar2) * (want - g2);
    return grDb() < 0.f ? 1.f : DbG(-grDb());
  }
  float grDb() const { return (1 - w2) * g1 + w2 * g2; }
  // a new release share re-seeds both stages at the reduction in use (else it would jump while recovering)
  void reshare(float share) { if (share != w2) { float c = grDb(); w2 = share; g1 = g2 = c; } }
  void clear() { ms = g1 = g2 = 0; hz[0] = hz[1] = hx[0] = hx[1] = 0; }
};

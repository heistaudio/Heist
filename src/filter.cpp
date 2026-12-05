#include "filter.h"
#include <cstring>

const char* const kFilterAlgNames[FALG_COUNT] = {"Japan", "SVF", "MS20", "Comb"};

namespace {
struct TypeDef { const char* name; int n; int kind[3]; float mul[3]; bool four; };
enum { L1 = VFilter::ST_LP1, H1 = VFilter::ST_HP1, L2 = VFilter::ST_LP2, H2 = VFilter::ST_HP2, B2 = VFilter::ST_BP2, N2 = VFilter::ST_N2, P2 = VFilter::ST_P2 };
// 9.55: the menus in the design's order
const TypeDef kSvf[] = {
    {"LPF 2 pole", 1, {L2}, {1}, false},   {"LPF 4 pole", 2, {L2, L2}, {1, 1}, true},  {"HPF 2 pole", 1, {H2}, {1}, false},
    {"HPF 4 pole", 2, {H2, H2}, {1, 1}, true}, {"BPF 2 pole", 1, {B2}, {1}, false}, {"BPF 4 pole", 2, {B2, B2}, {1, 1}, true},
    {"Notch 2 pole", 1, {N2}, {1}, false}, {"Notch 4 pole", 2, {N2, N2}, {1, 1}, true}, {"Peak 2 pole", 1, {P2}, {1}, false},
    {"Peak 4 pole", 2, {P2, P2}, {1, 1}, true}};
// Japan: the first six are the ladder's responses (their stages are unused)
const TypeDef kJapan[] = {
    {"LPF 2 pole", 1, {L2}, {1}, false},   {"LPF 4 pole", 2, {L2, L2}, {1, 1}, true},  {"BPF 2 pole", 1, {B2}, {1}, false},
    {"BPF 4 pole", 2, {B2, B2}, {1, 1}, true}, {"HPF 2 pole", 1, {H2}, {1}, false}, {"HPF 4 pole", 2, {H2, H2}, {1, 1}, true},
    {"Peak 2 pole", 1, {P2}, {1}, false},  {"1N + 2P", 2, {N2, P2}, {1, 1}, false},  {"2N + 2P (8ve)", 2, {N2, P2}, {1, 2}, false},
    {"2N + 2L (8ve)", 2, {N2, L2}, {1, 2}, false}, {"2N + 1H + 1L (8ve)", 3, {N2, H1, L1}, {1, 2, 2}, false},
    {"2P + 2N (8ve)", 2, {P2, N2}, {1, 2}, false}, {"2H + 2N (8ve)", 2, {H2, N2}, {1, 2}, false},
    {"1H + 1L + 2N (8ve)", 3, {H1, L1, N2}, {1, 1, 2}, false}, {"2N + 2P + 2N (8ve)", 3, {N2, P2, N2}, {1, 2, 2}, false},
    {"Notch 2 pole", 1, {N2}, {1}, false}, {"Notch 4 pole", 2, {N2, N2}, {1, 1}, true}, {"2N + 2L", 2, {N2, L2}, {1, 1}, false},
    {"2H + 2N", 2, {H2, N2}, {1, 1}, false}, {"1H + 2N + 1L (8ve)", 3, {H1, N2, L1}, {1, 2, 2}, false},
    {"2N + 2N (+8ve)", 2, {N2, N2}, {1, 2}, false}, {"2N + 2N (-8ve)", 2, {N2, N2}, {1, 0.5f}, false}};
const TypeDef kMs20[] = {{"Low pass", 1, {L2}, {1}, false}, {"Band pass", 1, {B2}, {1}, false}, {"High pass", 1, {H2}, {1}, false},
                         {"Notch", 1, {N2}, {1}, false}};
const char* const kCombNames[2] = {"Positive", "Negative"};
// the menus before 9.55 (saved type indexes)
const char* const kOldSvf[] = {"LPF 2 pole", "LPF 4 pole", "BPF 2 pole", "BPF 4 pole", "HPF 2 pole", "HPF 4 pole", "Notch 2 pole",
                               "Notch 4 pole", "Peak 2 pole", "Peak 4 pole"};
const char* const kOldJapan[] = {"LPF 2 pole", "LPF 4 pole", "BPF 2 pole", "BPF 4 pole", "HPF 2 pole", "HPF 4 pole",
                                 "Notch 2 pole", "Notch 4 pole", "Peak 2 pole", "2N + 2L", "2H + 2N", "1N + 2P",
                                 "2N + 2L (8ve)", "2H + 2N (8ve)", "2P + 2N (8ve)", "2N + 2P (8ve)", "2N + 2N (+8ve)",
                                 "2N + 2N (-8ve)", "1H + 1L + 2N (8ve)", "2N + 1H + 1L (8ve)", "1H + 2N + 1L (8ve)",
                                 "2N + 2P + 2N (8ve)"};
const TypeDef* Table(int alg, int* n) {
  switch (alg) {
    case FALG_JAPAN: *n = (int)(sizeof kJapan / sizeof kJapan[0]); return kJapan;
    case FALG_MS20: *n = (int)(sizeof kMs20 / sizeof kMs20[0]); return kMs20;
    case FALG_COMB: *n = 2; return nullptr;
    default: *n = (int)(sizeof kSvf / sizeof kSvf[0]); return kSvf;
  }
}
// piecewise-linear interpolation through (x, y) points
float Interp(const float* xs, const float* ys, int n, float x) {
  if (x <= xs[0]) return ys[0];
  for (int i = 1; i < n; i++)
    if (x <= xs[i]) return ys[i - 1] + (ys[i] - ys[i - 1]) * (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
  return ys[n - 1];
}
// the Q of a 2-pole low-pass whose peak is p (linear) above its passband
float QFromPeak(float p) {
  if (p <= 1.0001f) return 0.72f;
  double P = p, q2 = (P * P + P * sqrt(P * P - 1)) * 0.5;
  return Max(0.72f, (float)sqrt(q2));
}
// measured (LPF 2 pole, 1 kHz): the resonant peak above the passband, dB, against Res
const float kResX[] = {0.f, 0.10f, 0.25f, 0.50f, 0.75f, 0.90f, 0.95f, 0.99f};
const float kSvfPk[] = {0.f, 2.9f, 5.4f, 6.1f, 6.9f, 10.8f, 15.8f, 32.f};
const int kResN = 8;
// the Japan ladder's feedback against Res (fitted to its passband loss: -9.3 dB at 50 %, -11.4 dB at 90 %)
float JapanK(float r) { return 5.8f * r / (1.f + 1.02f * r); }
inline float SoftKnee(float x, float knee, float span) {   // straight up to the knee, then bends over to knee + span
  float a = fabsf(x);
  if (a <= knee) return x;
  float y = knee + span * tanhf((a - knee) / span);
  return x < 0 ? -y : y;
}
}  // namespace

int FilterTypeCount(int alg) { int n; Table(alg, &n); return n; }
const char* FilterTypeName(int alg, int type) {
  int n;
  const TypeDef* t = Table(alg, &n);
  type = Clamp(type, 0, n - 1);
  return t ? t[type].name : kCombNames[type];
}
int FilterKeepType(int fromAlg, int fromType, int toAlg) {
  const char* was = FilterTypeName(fromAlg, fromType);
  bool four = strstr(was, "4 pole") != nullptr;   // (by its first letter, as the MS20's names are spelt out)
  for (int k = 0; k < FilterTypeCount(toAlg); k++) {
    const char* nk = FilterTypeName(toAlg, k);
    if (nk[0] == was[0] && (strstr(nk, "4 pole") != nullptr) == four && (nk[1] == ' ') == (was[1] == ' ')) return k;
  }
  return 0;
}
int FilterLegacyType(int alg, int legacy) {   // 1 LP, 2 HP, 3 BP
  if (alg == FALG_COMB) return legacy == 2 ? 0 : 1;   // Positive notches DC
  if (alg == FALG_MS20) return legacy == 2 ? 2 : legacy == 3 ? 1 : 0;
  if (alg == FALG_JAPAN) return legacy == 2 ? 4 : legacy == 3 ? 2 : 0;
  return legacy == 2 ? 2 : legacy == 3 ? 4 : 0;   // SVF
}
int FilterTypeFrom954(int alg, int type) {
  const char* const* old = nullptr;
  int n = 0;
  if (alg == FALG_SVF) { old = kOldSvf; n = (int)(sizeof kOldSvf / sizeof kOldSvf[0]); }
  else if (alg == FALG_JAPAN) { old = kOldJapan; n = (int)(sizeof kOldJapan / sizeof kOldJapan[0]); }
  if (!old || type < 0 || type >= n) return type;   // MS20 kept its order; Comb's first is still the odd-harmonic comb
  for (int k = 0; k < FilterTypeCount(alg); k++)
    if (!strcmp(FilterTypeName(alg, k), old[type])) return k;
  return type;
}
float FilterDriveGain(float d) {   // measured: -18.1 dB at 0 %, -1.4 at 30 %, +8.6 at 60 %, +17.7 at 100 %
  static const float xs[] = {0.f, 0.3f, 0.6f, 1.f}, ys[] = {-18.1f, -1.4f, 8.6f, 17.7f};
  return powf(10.f, Interp(xs, ys, 4, Clamp(d, 0.f, 1.f)) / 20.f);
}

void VFilter::setType(int a, int t) {
  alg = Clamp(a, 0, FALG_COUNT - 1);
  int n;
  const TypeDef* tb = Table(alg, &n);
  type = Clamp(t, 0, n - 1);
  ladder = alg == FALG_JAPAN && type < 6;
  lmode = type;
  if (!tb) { ns = 0; sign = type == 0 ? -1.f : 1.f; return; }
  const TypeDef& d = tb[type];
  ns = d.n;
  for (int i = 0; i < ns; i++) { st[i].kind = d.kind[i]; st[i].mul = d.mul[i]; }
}

void VFilter::set(float fc, float reso, float sr) {
  reso = Clamp(reso, 0.f, 1.f);
  if (alg == FALG_COMB) {   // notches at multiples of twice the cutoff (Positive: from DC up), peaks between
    delay = Clamp(sr / (2.f * Max(fc, 20.f)), 1.f, (float)kCombMax - 2);
    fb = 0.1f + reso * 0.6f;
    cgain = powf(10.f, (-0.45f + 0.8f * reso) / 20.f) * (1.f - fb) / (1.f + cff);
    // measured: the peaks above the cutoff fall away more as Res rises (a damping corner ~10x the cutoff at 10 %,
    // 2.5x at 90 %)
    float fl = Min(Max(fc, 20.f) * 2.5f * exp2f((0.9f - reso) / 0.4f), sr * 0.45f);
    cLp = 1.f - expf(-2.f * kPi * fl / sr);
    return;
  }
  if (ladder) {
    float g = tanf(kPi * Min(fc, sr * 0.45f) / sr);
    lG = g / (1.f + g);
    lk = JapanK(reso);
    outGain = 1.479f;   // (the design's Japan sits 3.4 dB above its SVF)
    return;
  }
  // the state-variable cores: Q from the measured resonance law (Japan: its ladder's), the cutoff held below 30 % of
  // the rate (25 % once resonant, where the design's peak stops rising)
  bool four = ns == 2 && st[0].kind == st[1].kind && st[0].mul == st[1].mul;
  float pkDb, q;
  if (alg == FALG_JAPAN) {
    static const float jx[] = {0.f, 0.5f, 0.9f, 1.f}, jy[] = {0.f, 12.5f, 19.f, 21.f};
    pkDb = Interp(jx, jy, 4, reso);
    outGain = 1.479f / (1.f + JapanK(reso));
  } else {
    pkDb = Interp(kResX, kSvfPk, kResN, reso);
    outGain = 1.f;
  }
  float Q = QFromPeak(powf(10.f, (four ? pkDb * 0.5f : pkDb) / 20.f));
  q = 1.f / Q;
  if (alg != FALG_JAPAN && reso > 0.99f) {   // to self-oscillation at 100 %
    float t = (reso - 0.99f) / 0.01f;
    q = q * (1.f - t) - 0.004f * t;
  }
  float lim = Q <= 1.f ? 0.30f : Q >= 4.f ? 0.25f : 0.30f - 0.05f * logf(Q) / logf(4.f);
  for (int i = 0; i < ns; i++) {
    Stage& s = st[i];
    float f = Min(fc * s.mul, sr * lim);
    s.f = 2.f * sinf(kPi * f / (2.f * sr));   // double-sampled
    s.q = q;
    float g = tanf(kPi * Min(fc * s.mul, sr * 0.45f) / sr);
    s.G = g / (1.f + g);
  }
}

void VFilter::reset() {
  for (Stage& s : st) s.low[0] = s.low[1] = s.band[0] = s.band[1] = s.s1[0] = s.s1[1] = 0;
  memset(ls, 0, sizeof ls);
  cz[0] = cz[1] = 0;
  pos = 0;
  if (buf) memset(buf, 0, sizeof(float) * 2 * kCombMax);
}

void VFilter::run(float& l, float& r) {
  float io[2] = {l, r};
  if (alg == FALG_COMB) {
    if (!buf) return;
    float d = delay;
    int di = (int)d;
    float fr = d - di;
    for (int c = 0; c < 2; c++) {
      float* b = buf + c * kCombMax;
      int i0 = (pos - di + kCombMax) % kCombMax, i1 = (i0 - 1 + kCombMax) % kCombMax;
      float wT = b[i0] + (b[i1] - b[i0]) * fr;
      float w = io[c] + sign * fb * wT;   // Positive (sign -1): the feedback lifts the odd peaks
      b[pos] = w;
      cz[c] += (cgain * (w + sign * cff * wT) - cz[c]) * cLp;
      io[c] = cz[c];
    }
    pos = (pos + 1) % kCombMax;
    l = io[0];
    r = io[1];
    return;
  }
  if (ladder) {   // four zero-delay one-poles, feedback from the fourth
    const float G = lG, k = lk, G2 = G * G, G4 = G2 * G2;
    for (int c = 0; c < 2; c++) {
      float* s = ls[c];
      float S1 = s[0] * (1.f - G), S2 = s[1] * (1.f - G), S3 = s[2] * (1.f - G), S4 = s[3] * (1.f - G);
      float sig = G2 * G * S1 + G2 * S2 + G * S3 + S4;
      float u = (io[c] - k * sig) / (1.f + k * G4);
      u = SoftKnee(u, 0.8f, 0.6f);   // the OTA input
      float y[5];
      y[0] = u;
      for (int i = 0; i < 4; i++) {
        float v = (y[i] - s[i]) * G;
        y[i + 1] = v + s[i];
        s[i] = y[i + 1] + v;
      }
      float o;
      switch (lmode) {
        case 0: o = y[2]; break;
        case 1: o = y[4]; break;
        case 2: o = 2.f * (y[1] - y[2]); break;
        case 3: o = 4.f * (y[2] - 2.f * y[3] + y[4]); break;
        case 4: o = y[0] - 2.f * y[1] + y[2]; break;
        default: o = y[0] - 4.f * y[1] + 6.f * y[2] - 4.f * y[3] + y[4]; break;
      }
      io[c] = o * outGain;
    }
    l = io[0];
    r = io[1];
    return;
  }
  const float knee = alg == FALG_MS20 ? 0.5f : 0.7f, span = 0.5f;
  for (int c = 0; c < 2; c++) {
    float x = io[c];
    if (alg == FALG_JAPAN) x = SoftKnee(x, 0.8f, 0.6f);
    for (int i = 0; i < ns; i++) {
      Stage& s = st[i];
      if (s.kind == ST_LP1 || s.kind == ST_HP1) {
        float v = (x - s.s1[c]) * s.G;
        float lp = v + s.s1[c];
        s.s1[c] = lp + v;
        x = s.kind == ST_LP1 ? lp : x - lp;
        continue;
      }
      float low = s.low[c], band = s.band[c], high = 0;
      for (int k = 0; k < 2; k++) {   // double-sampled state-variable core
        low += s.f * band;
        high = x - low - s.q * band;
        band += s.f * high;
        band = SoftKnee(band, knee, span);
      }
      s.low[c] = low;
      s.band[c] = band;
      switch (s.kind) {
        case ST_LP2: x = low; break;
        case ST_HP2: x = high * 1.1f; break;   // (measured: the design's high-pass sits 0.8 dB above its low-pass)
        case ST_BP2: x = band; break;
        case ST_N2: x = low + high * 1.07f; break;
        default: x = low - high * 1.07f; break;   // peak
      }
    }
    io[c] = x * outGain;
  }
  l = io[0];
  r = io[1];
}

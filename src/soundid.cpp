// 10.9 sound identify - see soundid.h
// Feature layout (kSidFeat = 256), all measured from the sound's start (leading silence skipped),
// level-normalised to the peak:
//   0..191   32 mel-spaced bands x 6 time windows, dB re the loudest band/window, /20
//   192..197 each window's level, dB re the loudest window, /20
//   198..221 per window: centroid, spread, flatness, rolloff (octaves / ratios)
//   222..227 per window: zero-crossing rate (log10 per second)
//   228..239 envelope: attack, falls to -6/-12/-20/-30/-40 dB, temporal centroid, effective length,
//            file length, re-attack after 50 / 150 ms, crest factor of the first 50 ms
//   240..249 pitch at 15 / 80 / 250 / 600 ms (octaves re 55 Hz, aperiodicity), two glides
//   250..255 onsets (count, rate, strength of the later ones), sub share, low share, peakiness
#include "soundid.h"
#include "soundid_model.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

namespace {

const double kSR = 44100;
const int kN = 1024;            // FFT size
const int kNB = 32;             // bands
const int kNW = 6;              // time windows
const double kWin[kNW + 1] = {0, 0.02, 0.06, 0.15, 0.4, 1.0, 3.0};

template <class T> inline T mn(T a, T b) { return a < b ? a : b; }
template <class T> inline T mx(T a, T b) { return a > b ? a : b; }

void Fft(float* re, float* im, int n) {
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (int len = 2; len <= n; len <<= 1) {
    double a = -2 * 3.14159265358979 / len;
    float wr = (float)cos(a), wi = (float)sin(a);
    for (int i = 0; i < n; i += len) {
      float cr = 1, ci = 0;
      for (int k = 0; k < len / 2; k++) {
        int u = i + k, v = i + k + len / 2;
        float tr = re[v] * cr - im[v] * ci, ti = re[v] * ci + im[v] * cr;
        re[v] = re[u] - tr; im[v] = im[u] - ti;
        re[u] += tr; im[u] += ti;
        float nr = cr * wr - ci * wi;
        ci = cr * wi + ci * wr;
        cr = nr;
      }
    }
  }
}

double Db(double p) { return 10 * log10(p + 1e-20); }

// YIN pitch on a 11025 Hz signal at sample pos: returns octaves re 55 Hz and the aperiodicity
void Yin(const float* y, int n, int pos, float* oct, float* aper) {
  const int W = 512, tmin = 7, tmax = 408;   // about 27 .. 1500 Hz
  *oct = 0; *aper = 1;
  if (pos < 0 || pos + W + tmax > n) return;
  double e = 0;
  for (int j = 0; j < W + tmax; j++) e += (double)y[pos + j] * y[pos + j];
  if (e / (W + tmax) < 1e-6) return;   // -60 dB: too quiet to say
  float d[tmax + 1];
  d[0] = 0;
  for (int t = 1; t <= tmax; t++) {
    double s = 0;
    const float* a = y + pos;
    const float* b = y + pos + t;
    for (int j = 0; j < W; j++) { float q = a[j] - b[j]; s += q * q; }
    d[t] = (float)s;
  }
  double run = 0;
  float c[tmax + 1];
  c[0] = 1;
  for (int t = 1; t <= tmax; t++) { run += d[t]; c[t] = run > 0 ? (float)(d[t] * t / run) : 1.f; }
  int best = -1;
  for (int t = tmin; t < tmax; t++)
    if (c[t] < 0.15f) { while (t + 1 < tmax && c[t + 1] < c[t]) t++; best = t; break; }
  if (best < 0) { best = tmin; for (int t = tmin; t < tmax; t++) if (c[t] < c[best]) best = t; }
  double tt = best;
  if (best > tmin && best < tmax) {
    double a = c[best - 1], b = c[best], cc = c[best + 1], den = a - 2 * b + cc;
    if (den > 1e-9) tt = best + 0.5 * (a - cc) / den;
  }
  *aper = mn(1.f, mx(0.f, c[best]));
  *oct = (float)(log2(11025.0 / tt / 55.0));
}

}  // namespace

bool SoundIdFeatures(const float* x0, int n0, double rate, double fileSecs, float* f) {
  for (int i = 0; i < kSidFeat; i++) f[i] = 0;
  if (!x0 || n0 < 32 || !(rate >= 4000 && rate <= 1e6)) return false;
  auto fin = [](float v) { return v == v && fabsf(v) < 1e30f ? v : 0.f; };   // a broken sample counts as silence
  // to 44.1 kHz, from the first sound (-40 dB re the peak, less 2 ms), at most 8 s
  float pk = 0;
  for (int i = 0; i < n0; i++) pk = mx(pk, fabsf(fin(x0[i])));
  if (pk < 1e-5f) return false;
  int s0 = 0;
  while (s0 < n0 && fabsf(fin(x0[s0])) < pk * 0.01f) s0++;
  s0 = mx(0, s0 - (int)(rate * 0.002));
  double step = rate / kSR;
  int n = (int)mn((double)(n0 - s0) / step, kSR * 8);
  if (n < 16) return false;
  int nPad = n + kN;
  float* x = (float*)calloc(nPad, sizeof(float));
  if (!x) return false;
  for (int i = 0; i < n; i++) {
    double p = s0 + i * step;
    int a = (int)p;
    if (step > 1.5) {   // a high rate (88.2 kHz and up): average the span, so nothing above 22 kHz folds down
      int e = mn(n0, (int)(p + step));
      double acc = 0;
      int cnt = 0;
      for (int j = a; j < e; j++) { acc += fin(x0[j]); cnt++; }
      x[i] = cnt ? (float)(acc / cnt / pk) : 0.f;
      continue;
    }
    double fr = p - a;
    float va = fin(x0[mn(a, n0 - 1)]), vb = fin(x0[mn(a + 1, n0 - 1)]);
    x[i] = (float)((va + (vb - va) * fr) / pk);
  }
  double secs = n / kSR;

  // band edges (mel spaced 30 Hz .. 18 kHz, at least one bin each)
  int edge[kNB + 1];
  {
    double m0 = 2595 * log10(1 + 30 / 700.0), m1 = 2595 * log10(1 + 18000 / 700.0);
    for (int b = 0; b <= kNB; b++) {
      double hz = 700 * (pow(10, (m0 + (m1 - m0) * b / kNB) / 2595) - 1);
      edge[b] = (int)(hz / (kSR / kN) + 0.5);
      if (b > 0 && edge[b] <= edge[b - 1]) edge[b] = edge[b - 1] + 1;
    }
  }
  float hann[kN];
  for (int i = 0; i < kN; i++) hann[i] = (float)(0.5 - 0.5 * cos(2 * 3.14159265358979 * i / kN));

  // frames: hop 256 for the first second, 1024 after
  static const int kMaxFr = 1200;
  int nf = 0;
  int* fpos = (int*)malloc(sizeof(int) * kMaxFr);
  float* band = (float*)malloc(sizeof(float) * kMaxFr * kNB);
  if (!fpos || !band) { free(fpos); free(band); free(x); return false; }
  double wPow[kNW][kN / 2] ;
  memset(wPow, 0, sizeof(wPow));
  int wCnt[kNW] = {0};
  float re[kN], im[kN];
  for (int p = 0; p < n && nf < kMaxFr; p += (p < kSR ? 256 : 1024)) {
    for (int i = 0; i < kN; i++) { re[i] = x[p + i] * hann[i]; im[i] = 0; }   // x is padded by kN
    Fft(re, im, kN);
    float pw[kN / 2];
    for (int k = 0; k < kN / 2; k++) pw[k] = re[k] * re[k] + im[k] * im[k];
    for (int b = 0; b < kNB; b++) {
      double s = 0;
      for (int k = edge[b]; k < edge[b + 1] && k < kN / 2; k++) s += pw[k];
      band[nf * kNB + b] = (float)s;
    }
    double t = p / kSR;
    for (int w = 0; w < kNW; w++)
      if (t >= kWin[w] && t < kWin[w + 1]) {
        for (int k = 0; k < kN / 2; k++) wPow[w][k] += pw[k];
        wCnt[w]++;
      }
    fpos[nf++] = p;
  }

  // windowed bands
  double wb[kNW][kNB], wl[kNW];
  double top = 1e-20, topL = 1e-20;
  for (int w = 0; w < kNW; w++) {
    double tot = 0;
    for (int b = 0; b < kNB; b++) {
      double s = 0;
      for (int k = edge[b]; k < edge[b + 1] && k < kN / 2; k++) s += wPow[w][k];
      wb[w][b] = wCnt[w] ? s / wCnt[w] : 0;
      top = mx(top, wb[w][b]);
      tot += wb[w][b];
    }
    wl[w] = tot;
    topL = mx(topL, tot);
  }
  for (int w = 0; w < kNW; w++) {
    for (int b = 0; b < kNB; b++) f[w * kNB + b] = (float)(mx(-100.0, Db(wb[w][b]) - Db(top)) / 20);
    f[192 + w] = (float)(mx(-100.0, Db(wl[w]) - Db(topL)) / 20);
  }
  // per window spectral shape
  double binHz = kSR / kN;
  for (int w = 0; w < kNW; w++) {
    double s = 0, sc = 0, sl = 0;
    int kn = 0;
    for (int k = 1; k < kN / 2; k++) { double p = wPow[w][k] + 1e-12; s += p; sc += p * k; sl += log(p); kn++; }
    double cen = sc / s;
    double spr = 0;
    for (int k = 1; k < kN / 2; k++) spr += (wPow[w][k] + 1e-12) * (k - cen) * (k - cen);
    spr = sqrt(spr / s);
    double flat = exp(sl / kn) / (s / kn);
    double acc = 0;
    int roll = 1;
    for (int k = 1; k < kN / 2; k++) { acc += wPow[w][k] + 1e-12; if (acc >= 0.85 * s) { roll = k; break; } }
    bool any = wl[w] > topL * 1e-8;
    f[198 + w * 4 + 0] = any ? (float)log2(cen * binHz / 1000) : 0;
    f[198 + w * 4 + 1] = any ? (float)log2(spr * binHz / 1000 + 0.01) : 0;
    f[198 + w * 4 + 2] = any ? (float)log10(flat + 1e-6) : 0;
    f[198 + w * 4 + 3] = any ? (float)log2(roll * binHz / 1000) : 0;
    // zero crossings in the window
    int a = (int)(kWin[w] * kSR), e = mn(n, (int)(kWin[w + 1] * kSR));
    int zc = 0;
    for (int i = a + 1; i < e; i++) if ((x[i] >= 0) != (x[i - 1] >= 0)) zc++;
    f[222 + w] = e - a > 32 && any ? (float)log10(1 + zc / ((e - a) / kSR)) : 0;
  }

  // 1 ms envelope
  int blk = 44, nb = mx(1, n / blk);
  float* env = (float*)malloc(sizeof(float) * nb);
  float* rmax = (float*)malloc(sizeof(float) * nb);
  if (!env || !rmax) { free(env); free(rmax); free(fpos); free(band); free(x); return false; }
  for (int i = 0; i < nb; i++) {
    float m = 0;
    for (int j = 0; j < blk && i * blk + j < n; j++) m = mx(m, fabsf(x[i * blk + j]));
    env[i] = (float)(20 * log10(m + 1e-6));
  }
  int pkb = 0;
  for (int i = 0; i < nb; i++) if (env[i] > env[pkb]) pkb = i;
  rmax[nb - 1] = env[nb - 1];
  for (int i = nb - 2; i >= 0; i--) rmax[i] = mx(env[i], rmax[i + 1]);
  float pdb = env[pkb];
  auto lt = [](double ms) { return (float)log10(ms + 1); };
  f[228] = lt(pkb);
  const float falls[5] = {6, 12, 20, 30, 40};
  for (int q = 0; q < 5; q++) {
    int i = pkb;
    while (i < nb && rmax[i] > pdb - falls[q]) i++;
    f[229 + q] = lt(i - pkb);
  }
  {
    double se = 0, st = 0;
    for (int i = 0; i < nb; i++) { double e = pow(10, env[i] / 10); se += e; st += e * i; }
    f[234] = lt(se > 0 ? st / se : 0);
  }
  {
    int i = nb - 1;
    while (i > 0 && env[i] < pdb - 40) i--;
    f[235] = lt(i);
  }
  f[236] = (float)log10(mn(600.0, mx(0.005, fileSecs > 0 ? fileSecs : secs)));
  for (int q = 0; q < 2; q++) {
    int from = q ? 150 : 50;
    float best = 0;
    for (int i = from; i < nb; i++) {
      float lo = env[i];
      for (int j = mx(0, i - 30); j < i; j++) lo = mn(lo, env[j]);
      if (env[i] > pdb - 40) best = mx(best, env[i] - lo);
    }
    f[237 + q] = best / 20;
  }
  {
    int e = mn(n, (int)(0.05 * kSR));
    double s2 = 0;
    float m = 0;
    for (int i = 0; i < e; i++) { s2 += x[i] * x[i]; m = mx(m, fabsf(x[i])); }
    f[239] = e > 0 && s2 > 0 ? (float)log10(m / sqrt(s2 / e)) : 0;
  }

  // pitch on a 11025 Hz copy
  {
    int n4 = n / 4;
    float* y = (float*)calloc(mx(1, n4), sizeof(float));
    if (y)
    for (int i = 0; i < n4; i++) y[i] = 0.25f * (x[4 * i] + x[4 * i + 1] + x[4 * i + 2] + x[4 * i + 3]);
    const double at[4] = {0.015, 0.08, 0.25, 0.6};
    float oc[4], ap[4];
    for (int q = 0; q < 4; q++) {
      if (!y) { oc[q] = 0; ap[q] = 1; f[240 + q] = 0; f[244 + q] = 1; continue; }
      Yin(y, n4, (int)(at[q] * 11025), &oc[q], &ap[q]);
      f[240 + q] = oc[q];
      f[244 + q] = ap[q];
    }
    f[248] = ap[0] < 0.4f && ap[1] < 0.4f ? oc[0] - oc[1] : 0;
    f[249] = ap[1] < 0.4f && ap[2] < 0.4f ? oc[1] - oc[2] : 0;
    free(y);
  }

  // onsets from the band flux
  {
    float* flux = (float*)calloc(mx(1, nf), sizeof(float));
    if (flux) {
    double flo = top * 1e-8;
    for (int t = 1; t < nf; t++) {
      double s = 0;
      for (int b = 0; b < kNB; b++) {
        double a = log10(mx((double)band[t * kNB + b], flo)), c = log10(mx((double)band[(t - 1) * kNB + b], flo));
        if (a > c) s += a - c;
      }
      flux[t] = (float)s;
    }
    float fmax = 0;
    for (int t = 0; t < nf; t++) fmax = mx(fmax, flux[t]);
    int cnt = 0, last = -100000;
    float later = 0;
    for (int t = 1; t + 1 < nf; t++) {
      if (fpos[t] < 0.08 * kSR) continue;
      if (flux[t] >= flux[t - 1] && flux[t] > flux[t + 1] && flux[t] > 0.3f * fmax && flux[t] > 3 &&
          fpos[t] - last > 0.06 * kSR) {
        cnt++;
        last = fpos[t];
      }
      later = mx(later, flux[t]);
    }
    f[250] = (float)log10(1 + cnt);
    f[251] = (float)log10(1 + cnt / mx(0.25, secs));
    f[252] = fmax > 0 ? later / fmax : 0;
    free(flux);
    }
  }
  // sub (< 90 Hz) and low (< 200 Hz) share of the body (60 ms .. 1 s), spectral peakiness
  {
    double s = 0, sub = 0, low = 0, mxp = 0;
    for (int w = 2; w <= 4; w++)
      for (int k = 1; k < kN / 2; k++) {
        double p = wPow[w][k];
        s += p;
        if (k * binHz < 90) sub += p;
        if (k * binHz < 200) low += p;
      }
    for (int k = 1; k < kN / 2; k++) mxp = mx(mxp, wPow[2][k] + wPow[3][k]);
    double s23 = 0;
    for (int k = 1; k < kN / 2; k++) s23 += wPow[2][k] + wPow[3][k];
    f[253] = s > 0 ? (float)(sub / s) : 0;
    f[254] = s > 0 ? (float)(low / s) : 0;
    f[255] = s23 > 0 ? (float)log10(mxp / (s23 / (kN / 2 - 1)) + 1e-6) : 0;
  }

  free(env); free(rmax); free(fpos); free(band); free(x);
  for (int i = 0; i < kSidFeat; i++)
    if (!(f[i] == f[i]) || fabsf(f[i]) > 1e4f) f[i] = 0;
  return true;
}

// ---------------------------------------------------------------- the model
// soundid_model.h holds: kSidHasModel, kSidNets (an ensemble, averaged), kSidIn (== kSidFeat), kSidH1, kSidH2,
// kSidOut (== SID_COUNT), kSidMean / kSidScale (input standardisation), and per net W1/B1, W2/B2, W3/B3
// (row-major [out][in]); ReLU hidden layers, softmax out.
bool SoundIdClassify(const float* f, float* p) {
  for (int c = 0; c < SID_COUNT; c++) p[c] = 1.f / SID_COUNT;
  if (!kSidHasModel || kSidOut != SID_COUNT || kSidIn != kSidFeat) return false;
  float z[kSidIn], h1[kSidH1], h2[kSidH2], o[kSidOut];
  for (int i = 0; i < kSidIn; i++) z[i] = (f[i] - kSidMean[i]) / kSidScale[i];
  double acc[kSidOut] = {0};
  for (int k = 0; k < kSidNets; k++) {
    const float* W1 = kSidW1 + (size_t)k * kSidH1 * kSidIn;
    const float* W2 = kSidW2 + (size_t)k * kSidH2 * kSidH1;
    const float* W3 = kSidW3 + (size_t)k * kSidOut * kSidH2;
    for (int j = 0; j < kSidH1; j++) {
      float s = kSidB1[k * kSidH1 + j];
      const float* w = W1 + j * kSidIn;
      for (int i = 0; i < kSidIn; i++) s += w[i] * z[i];
      h1[j] = s > 0 ? s : 0;
    }
    for (int j = 0; j < kSidH2; j++) {
      float s = kSidB2[k * kSidH2 + j];
      const float* w = W2 + j * kSidH1;
      for (int i = 0; i < kSidH1; i++) s += w[i] * h1[i];
      h2[j] = s > 0 ? s : 0;
    }
    float m = -1e30f;
    for (int c = 0; c < kSidOut; c++) {
      float s = kSidB3[k * kSidOut + c];
      const float* w = W3 + c * kSidH2;
      for (int i = 0; i < kSidH2; i++) s += w[i] * h2[i];
      o[c] = s;
      m = mx(m, s);
    }
    double sum = 0;
    for (int c = 0; c < kSidOut; c++) { o[c] = expf(o[c] - m); sum += o[c]; }
    for (int c = 0; c < kSidOut; c++) acc[c] += o[c] / sum;
  }
  for (int c = 0; c < SID_COUNT; c++) p[c] = (float)(acc[c] / kSidNets);
  return true;
}

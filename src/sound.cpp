// 9.17 sound analysis - see sound.h
#include "sound.h"
#include "engine.h"
#include "soundid.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

// in-place radix-2 FFT (n a power of two)
static void Fft(float* re, float* im, int n) {
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { Swap(re[i], re[j]); Swap(im[i], im[j]); }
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

static const int kBands = 24;

bool AnalyzeSound(const float* x0, int n0, double rate, float* f) {
  for (int i = 0; i < kFeat; i++) f[i] = 0;
  if (n0 < 32 || rate < 4000) return false;
  float peak = 0;
  int lim = Min(n0, (int)(rate * 4));
  for (int i = 0; i < lim; i++) peak = Max(peak, fabsf(x0[i]));
  if (peak < 1e-5f) return false;
  // the sound starts where it first gets above -40 dB of its peak
  int on = 0;
  while (on < lim && fabsf(x0[on]) < peak * 0.01f) on++;
  on = Max(0, on - (int)(rate * 0.001));
  int n = lim - on;
  const float* x = x0 + on;
  float g = 1.f / peak;
  // loudness over time: 5 ms blocks
  int h = Max(16, (int)(rate * 0.005));
  int m = Max(1, n / h);
  float* env = (float*)malloc(sizeof(float) * m);
  if (!env) return false;   // (10.75: no memory - not measured)
  float emax = 0;
  int ip = 0;
  double etot = 0;
  for (int b = 0; b < m; b++) {
    double s = 0;
    for (int i = b * h; i < (b + 1) * h && i < n; i++) s += (double)x[i] * x[i] * g * g;
    env[b] = (float)sqrt(s / h);
    etot += s;
    if (env[b] > emax) { emax = env[b]; ip = b; }
  }
  int last = 0;
  for (int b = 0; b < m; b++)
    if (env[b] > emax * 0.01f) last = b;
  int d20 = m - 1;
  for (int b = ip; b < m; b++)
    if (env[b] < emax * 0.1f) { d20 = b; break; }
  double sec = (double)h / rate;
  double lenEff = (last + 1) * sec;
  f[0] = (float)log10(Clamp((double)n0 / rate, 0.005, 60.0));
  f[1] = (float)log10(Max(lenEff, 0.005));
  f[2] = (float)log10(Max(ip * sec, 0.0005));
  // where the energy is in time: 0-10 ms, 10-50, 50-150, 150-400, after
  static const double tw[6] = {0, 0.01, 0.05, 0.15, 0.4, 1e9};
  for (int w = 0; w < 5; w++) {
    double s = 0;
    for (int b = 0; b < m; b++) {
      double t = b * sec;
      if (t >= tw[w] && t < tw[w + 1]) s += (double)env[b] * env[b];
    }
    f[3 + w] = (float)(s * h / Max(etot, 1e-12));
  }
  f[8] = (float)log10(Max((d20 - ip) * sec, 0.001));
  // spectrum: Hann frames, half overlap, over the sounding part (at most 1.5 s)
  int N = rate > 60000 ? 2048 : rate > 30000 ? 1024 : 512;
  int hop = N / 4;
  int specEnd = Min(n, (int)Min(lenEff * rate + N, 1.5 * rate));
  static const int kMaxN = 4096;
  float re[kMaxN], im[kMaxN], win[kMaxN];
  for (int i = 0; i < N; i++) win[i] = 0.5f - 0.5f * cosf(2 * 3.14159265f * i / (N - 1));
  double sumP[kMaxN / 2 + 1];
  memset(sumP, 0, sizeof(sumP));
  double bandAll[kBands] = {}, bandEarly[kBands] = {};
  double edge[kBands + 1];
  double fhi = Min(16000.0, rate * 0.475), flo = 40;
  for (int b = 0; b <= kBands; b++) edge[b] = flo * pow(fhi / flo, (double)b / kBands);
  double flatW = 0, flatAll = 0, flatEarly = 0, flatEw = 0;
  double cenE = 0, cenEw = 0, cenL = 0, cenLw = 0;

  for (int st = 0; st == 0 || st + N <= specEnd; st += hop) {
    for (int i = 0; i < N; i++) {
      int k = st + i;
      re[i] = k < n ? x[k] * g * win[i] : 0.f;
      im[i] = 0;
    }
    Fft(re, im, N);
    double e = 0, lsum = 0, cs = 0, fe = 0;
    int nb = 0;
    double t = (double)st / rate;
    bool early = t < 0.03, late = t >= 0.1 && t < 0.3;
    for (int k = 1; k <= N / 2; k++) {
      double p = (double)re[k] * re[k] + (double)im[k] * im[k];
      sumP[k] += p;
      e += p;
      double hz = k * rate / N;
      if (hz >= 100 && hz <= fhi) { lsum += log(p + 1e-9); nb++; fe += p; }
      cs += hz * p;
      // bands
      if (hz >= edge[0] && hz < edge[kBands]) {
        int b = (int)(log(hz / flo) / log(fhi / flo) * kBands);
        b = Clamp(b, 0, kBands - 1);
        bandAll[b] += p;
        if (early) bandEarly[b] += p;
      }
    }
    if (e > 1e-12) {
      double fl = nb && fe > 1e-12 ? exp(lsum / nb) / (fe / nb) : 0;
      flatAll += fl * e; flatW += e;
      if (early) { flatEarly += fl * e; flatEw += e; cenE += cs; cenEw += e; }
      if (late) { cenL += cs; cenLw += e; }
    }

    if (st + N >= specEnd) break;
  }
  double tot = 0;
  for (int b = 0; b < kBands; b++) tot += bandAll[b];
  double totE = 0;
  for (int b = 0; b < kBands; b++) totE += bandEarly[b];
  double la[kBands], le[kBands];
  for (int b = 0; b < kBands; b++) {
    la[b] = log10(bandAll[b] / Max(tot, 1e-12) + 1e-6);
    le[b] = log10(bandEarly[b] / Max(totE, 1e-12) + 1e-6);
  }
  // timbre: the band levels' cosine shape (like MFCCs), the whole sound and its first 60 ms
  for (int c = 1; c <= 12; c++) {
    double s = 0;
    for (int b = 0; b < kBands; b++) s += la[b] * cos(3.14159265358979 * c * (b + 0.5) / kBands);
    f[8 + c] = (float)(s / kBands * 2);
  }
  (void)le;
  // the body: where the low / mid energy peaks (a fine FFT over 0-150 ms, then 60-250 ms): kicks sit low and fall,
  // toms higher, snares' shells higher still
  {
    static const int NB = 8192;
    float* br = (float*)malloc(sizeof(float) * NB * 2);   // the scanner and the editor may both analyse at once
    if (!br) { free(env); return false; }   // (10.75: no memory - not measured)
    float* bi = br + NB;
    auto bodyPeak = [&](double t0, double t1, double* prom) -> double {
      int a = (int)(t0 * rate), b = Min(n, (int)(t1 * rate));
      int L = Min(NB, Max(0, b - a));
      if (L < 256) { *prom = 0; return 0; }
      for (int i = 0; i < NB; i++) {
        float wv = i < L ? 0.5f - 0.5f * cosf(2 * 3.14159265f * i / (L - 1)) : 0.f;
        br[i] = i < L ? x[a + i] * g * wv : 0.f;
        bi[i] = 0;
      }
      Fft(br, bi, NB);
      double best = 0, sum = 0;
      int bk = 0, cnt = 0;
      for (int k = 1; k < NB / 2; k++) {
        double hz = k * rate / NB;
        if (hz < 25) continue;
        if (hz > 1000) break;
        double p = (double)br[k] * br[k] + (double)bi[k] * bi[k];
        sum += p; cnt++;
        if (p > best) { best = p; bk = k; }
      }
      *prom = cnt && sum > 0 ? log10(best / (sum / cnt)) : 0;
      return bk ? log2(bk * rate / NB) : 0;
    };
    double pr1, pr2;
    double b1 = bodyPeak(0, 0.15, &pr1), b2 = bodyPeak(0.06, 0.25, &pr2);
    f[21] = (float)b1;
    f[22] = (float)pr1;
    f[23] = b2 > 0 && b1 > 0 ? (float)(b2 - b1) : 0.f;
    double sub = 0, low = 0, pres = 0, all = 0;
    for (int k = 1; k <= N / 2; k++) {
      double hz = k * rate / N;
      all += sumP[k];
      if (hz < 80) sub += sumP[k];
      else if (hz < 250) low += sumP[k];
      else if (hz >= 2000 && hz < 5000) pres += sumP[k];
    }
    f[24] = (float)(sub / Max(all, 1e-12));
    f[25] = (float)(low / Max(all, 1e-12));
    f[26] = (float)(pres / Max(all, 1e-12));
    free(br);
  }
  double sp = 0, sc = 0;
  for (int k = 1; k <= N / 2; k++) { sp += sumP[k]; sc += sumP[k] * k * rate / N; }
  double cen = sp > 0 ? sc / sp : 1000;
  f[27] = (float)log2(Max(cen, 20.0));
  f[28] = (float)log2(Max(cenEw > 0 ? cenE / cenEw : cen, 20.0));
  f[29] = (float)(flatW > 0 ? flatAll / flatW : 0);
  f[30] = (float)(flatEw > 0 ? flatEarly / flatEw : f[29]);
  {
    double acc = 0, ro = rate / 2;
    for (int k = 1; k <= N / 2; k++) {
      acc += sumP[k];
      if (acc >= sp * 0.85) { ro = k * rate / N; break; }
    }
    f[31] = (float)log2(Max(ro, 20.0));
    double lo = 0, mid = 0, hi = 0;
    for (int k = 1; k <= N / 2; k++) {
      double hz = k * rate / N;
      if (hz < 150) lo += sumP[k];
      else if (hz < 1000) mid += sumP[k];
      else if (hz > 5000) hi += sumP[k];
    }
    f[32] = (float)(lo / Max(sp, 1e-12));
    f[33] = (float)(mid / Max(sp, 1e-12));
    f[34] = (float)(hi / Max(sp, 1e-12));
  }
  // zero crossings per second over the sounding part
  {
    int ne = Min(n, (int)(lenEff * rate) + 1), zc = 0;
    for (int i = 1; i < ne; i++) zc += (x[i - 1] < 0) != (x[i] < 0);
    f[35] = (float)log10(zc / Max(lenEff, 0.005) + 1);
  }
  // pitch: how periodic 60 ms after the peak are, and at what frequency
  {
    int a = Min(n - 1, (int)(ip * h + rate * 0.01));
    int len = Min((int)(rate * 0.06), n - a);
    int lagMin = Max(2, (int)(rate / 1500)), lagMax = (int)(rate / 40);
    float best = 0;
    int bestLag = 0;
    if (len > lagMax + 32) {
      int w = len - lagMax;
      double e0 = 0;
      for (int i = 0; i < w; i++) e0 += (double)x[a + i] * x[a + i];
      bool dipped = false;   // a low tone correlates with itself at small lags too: look only past the first dip below 0
      for (int L = 1; L <= lagMax; L++) {
        double c = 0, e1 = 0;
        for (int i = 0; i < w; i++) { c += (double)x[a + i] * x[a + i + L]; e1 += (double)x[a + i + L] * x[a + i + L]; }
        double r = c / sqrt(Max(e0 * e1, 1e-18));
        if (!dipped) { if (r < 0) dipped = true; continue; }
        if (L >= lagMin && r > best) { best = (float)r; bestLag = L; }
      }
    }
    f[36] = best;
    f[37] = bestLag ? (float)(log2(rate / bestLag / 40.0) * best) : 0.f;
  }
  f[38] = cenLw > 0 && cenEw > 0 ? (float)(log2(Max(cenL / cenLw, 20.0)) - log2(Max(cenE / cenEw, 20.0))) : 0.f;
  {
    int ne = Min(n, (int)(lenEff * rate) + 1);
    double s = 0;
    for (int i = 0; i < ne; i++) s += (double)x[i] * x[i] * g * g;
    double rms = sqrt(s / Max(ne, 1));
    f[39] = (float)log10(1.0 / Max(rms, 1e-6));
  }
  // 9.72: more of what tells drums apart (as in the literature on drum-sample classification: brightness, decay, the noise of
  //      the tail - snare wires against a rim's click - and the attack's shape)
  {
    double bright = 0, allP = 0;
    for (int k = 1; k <= N / 2; k++) { double hz = k * rate / N; allP += sumP[k]; if (hz >= 1500) bright += sumP[k]; }
    f[40] = (float)(bright / Max(allP, 1e-12));
    int d6 = m - 1, d30 = m - 1;
    for (int b = ip; b < m; b++) if (env[b] < emax * 0.5f) { d6 = b; break; }
    for (int b = ip; b < m; b++) if (env[b] < emax * 0.0316f) { d30 = b; break; }
    f[41] = (float)log10(Max((d6 - ip) * sec, 0.001));
    f[42] = (float)log10(Max((d30 - ip) * sec, 0.001));
    // the tail (40 - 200 ms after the peak): how noisy its top end is, and how much of it is up there
    int t0 = ip * h + (int)(0.04 * rate), t1 = Min(n, ip * h + (int)(0.2 * rate));
    double tflat = 0, tfw = 0, thi = 0, tall = 0;
    for (int st2 = t0; st2 + N <= t1 || (st2 == t0 && t0 < n); st2 += N / 2) {
      for (int i = 0; i < N; i++) { int k = st2 + i; re[i] = k < n ? x[k] * g * win[i] : 0.f; im[i] = 0; }
      Fft(re, im, N);
      double ls = 0, ps = 0, e = 0;
      int nb2 = 0;
      for (int k = 1; k <= N / 2; k++) {
        double hz = k * rate / N, p = (double)re[k] * re[k] + (double)im[k] * im[k];
        e += p;
        if (hz >= 3000) thi += p;
        tall += p;
        if (hz >= 2000 && hz <= Min(12000.0, rate * 0.45)) { ls += log(p + 1e-12); ps += p; nb2++; }
      }
      if (nb2 && ps > 1e-12) { tflat += exp(ls / nb2) / (ps / nb2) * e; tfw += e; }
      if (st2 + N >= t1) break;
    }
    f[43] = (float)(tfw > 0 ? tflat / tfw : 0);
    f[44] = (float)(tall > 0 ? thi / tall : 0);
    // the attack: crest factor of the first 50 ms, and where its energy sits (150 - 600 Hz: shells and wood)
    int a1 = Min(n, ip * h + (int)(0.05 * rate));
    double pk2 = 0, s2 = 0;
    for (int i = 0; i < a1; i++) { double v = x[i] * g; pk2 = Max(pk2, fabs(v)); s2 += v * v; }
    f[45] = (float)log10(Max(pk2 / Max(sqrt(s2 / Max(a1, 1)), 1e-6), 1.0));
    {
      int L = Min(N, a1);
      for (int i = 0; i < N; i++) { re[i] = i < L ? x[i] * g * win[i * (N - 1) / Max(N - 1, 1)] : 0.f; im[i] = 0; }
      Fft(re, im, N);
      double lm = 0, al = 0, cs2 = 0;
      for (int k = 1; k <= N / 2; k++) {
        double hz = k * rate / N, p = (double)re[k] * re[k] + (double)im[k] * im[k];
        al += p; cs2 += hz * p;
        if (hz >= 150 && hz < 600) lm += p;
      }
      f[46] = (float)(lm / Max(al, 1e-12));
      f[47] = (float)log2(Max(al > 0 ? cs2 / al : 20.0, 20.0));   // the attack's own brightness
    }
  }
  free(env);
  for (int i = 0; i < kFeat; i++)
    if (!(f[i] == f[i]) || fabsf(f[i]) > 1e6f) f[i] = 0;   // no NaN / inf ever reaches the index
  return true;
}

void FftInPlace(float* re, float* im, int n) { Fft(re, im, n); }

bool AnalyzeFileEx(const char* path, float* f, float* sidProb, bool* sidOk) {
  if (sidOk) *sidOk = false;
  Str err;
  Sample* s = LoadSampleFile(path, &err);
  if (!s) return false;
  int n4 = Min(s->frames, (int)(s->rate * 4));
  int n8 = Min(s->frames, (int)(s->rate * 8.1));   // 10.9: the identifier hears up to 8 s (loops, long 808s)
  float* mono = (float*)malloc(sizeof(float) * Max(n8, 1));
  if (!mono) { delete s; return false; }   // (10.75: no memory - not measured)
  for (int i = 0; i < n8; i++) mono[i] = s->channels >= 2 ? 0.5f * (s->ch[0][i] + s->ch[1][i]) : s->ch[0][i];
  bool ok = AnalyzeSound(mono, n4, s->rate, f);
  double secs = (double)s->frames / s->rate;
  if (ok) f[0] = (float)log10(Clamp(secs, 0.005, 60.0));   // the whole file's length
  if (ok && sidProb && sidOk) {
    float* sf = (float*)malloc(sizeof(float) * kSidFeat);
    if (sf && SoundIdFeatures(mono, n8, s->rate, secs, sf)) *sidOk = SoundIdClassify(sf, sidProb);
    free(sf);
  }
  free(mono);
  delete s;
  return ok;
}

bool AnalyzeFile(const char* path, float* f) { return AnalyzeFileEx(path, f, nullptr, nullptr); }

// ---------------------------------------------------------------- the type model
void SoundModel::fit(const float* feats, int n) {
  for (int d = 0; d < kFeat; d++) {
    double s = 0, s2 = 0;
    for (int i = 0; i < n; i++) { double v = feats[i * kFeat + d]; s += v; s2 += v * v; }
    double mu = n ? s / n : 0, var = n ? s2 / n - mu * mu : 1;
    mean[d] = (float)mu;
    sd[d] = (float)sqrt(Max(var, 1e-8));
    w[d] = 1.f;
  }
  w[0] = 0.5f;   // the file's full length says less than how long it sounds
  // (9.72: 7, 8, 23 and 26 count again;
  //  the 8 new measurements count a quarter)
  for (int d = 40; d < kFeat; d++) w[d] = 0.25f;
  ready = n > 0;
}

void SoundModel::weigh(const float* feats, const unsigned char* types, int n) {
  // Fisher score per measurement: how far apart the types' averages are, against the spread inside each type
  static const int kT = 64;
  double cnt[kT] = {};
  for (int i = 0; i < n; i++) cnt[types[i] & 63]++;
  for (int d = 0; d < kFeat; d++) {
    double mu[kT] = {}, var[kT] = {};
    for (int i = 0; i < n; i++) mu[types[i] & 63] += (feats[i * kFeat + d] - mean[d]) / sd[d];
    for (int t = 0; t < kT; t++) if (cnt[t]) mu[t] /= cnt[t];
    for (int i = 0; i < n; i++) { double v = (feats[i * kFeat + d] - mean[d]) / sd[d] - mu[types[i] & 63]; var[types[i] & 63] += v * v; }
    double between = 0, within = 0, classes = 0;
    for (int t = 0; t < kT; t++)
      if (cnt[t] >= 2) { between += mu[t] * mu[t]; within += var[t] / cnt[t]; classes++; }
    // 9.72: scales the base weight by the square root of the score (the full score over-trusted a few measurements)
    if (classes >= 2) w[d] *= (float)sqrt(Clamp(between / Max(within, 1e-3), 0.02, 20.0));
  }
}

float SoundModel::dist(const float* a, const float* b) const {
  float s = 0;
  for (int d = 0; d < kFeat; d++) {
    float v = (a[d] - b[d]) / sd[d];
    s += w[d] * v * v;
  }
  return s;
}

void ClassifyKnn(const SoundModel& m, const float* train, const unsigned char* tt, int nTrain, const float* query, int nQuery, int k,
                 unsigned char* out, float* conf, const int* stop) {
  k = Clamp(k, 1, 32);
  float bd[32];
  int bi[32];
  int cnt[64] = {};
  for (int i = 0; i < nTrain; i++) cnt[tt[i] & 63]++;
  for (int q = 0; q < nQuery; q++) {
    if (stop && (q & 63) == 0 && __atomic_load_n(stop, __ATOMIC_RELAXED)) {   // 10.45: Heist closing - the rest unknown
      for (; q < nQuery; q++) { out[q] = 0; conf[q] = 0; }
      break;
    }
    int nb = 0;
    const float* a = query + q * kFeat;
    for (int i = 0; i < nTrain; i++) {
      float d = m.dist(a, train + i * kFeat);
      if (nb < k) { bd[nb] = d; bi[nb] = i; nb++; }
      else if (d < bd[nb - 1]) { bd[nb - 1] = d; bi[nb - 1] = i; }
      else continue;
      for (int j = nb - 1; j > 0 && bd[j] < bd[j - 1]; j--) { Swap(bd[j], bd[j - 1]); Swap(bi[j], bi[j - 1]); }
    }
    float vote[64] = {};
    float total = 0;
    for (int j = 0; j < nb; j++) {
      // 9.72: each type's votes count less the more examples of it there are (a library of 400 kicks and 6 rims
      //       shouldn't call every rim a kick)
      float wgt = 1.f / (sqrtf(bd[j]) + 1e-3f) / sqrtf((float)Max(1, cnt[tt[bi[j]] & 63]));
      vote[tt[bi[j]] & 63] += wgt;
      total += wgt;
    }
    int best = 0;
    for (int t = 1; t < 64; t++)
      if (vote[t] > vote[best]) best = t;
    out[q] = (unsigned char)(total > 0 ? best : 0);
    conf[q] = total > 0 ? vote[best] / total : 0;
  }
}

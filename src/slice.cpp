#include "slice.h"
#include "sound.h"
#include "soundid.h"

int LoopBeats(const Sample* s, double tempo) {
  double beats = s->frames / s->rate * tempo / 60.0;
  static const int choices[5] = {1, 2, 4, 8, 16};
  int best = 4;
  double bestErr = 1e9;
  for (int c : choices) {
    double err = fabs(log(beats / c));
    if (err < bestErr) { bestErr = err; best = c; }
  }
  return best;
}

// 10.84: a tempo in the file's name ("Surfin 121BPM Fm", "loop_95 bpm", "BPM140"), 40 .. 250; 0 when there is none
double BpmFromName(const char* path) {
  const char* n = path;
  for (const char* q = path; *q; q++) if (*q == '/' || *q == '\\') n = q + 1;
  for (const char* q = n; q[0] && q[1] && q[2]; q++) {
    if ((q[0] | 32) != 'b' || (q[1] | 32) != 'p' || (q[2] | 32) != 'm') continue;
    const char* e = q;   // digits just before (one space, _ or - between allowed)
    if (e > n && (e[-1] == ' ' || e[-1] == '_' || e[-1] == '-')) e--;
    const char* b = e;
    while (b > n && b[-1] >= '0' && b[-1] <= '9') b--;
    int v = 0;
    if (b < e && e - b <= 3 && !(b > n && (b[-1] == '.' || (b[-1] | 32) >= 'a' && (b[-1] | 32) <= 'z'))) { for (const char* d = b; d < e; d++) v = v * 10 + (*d - '0'); }
    else {   // or just after
      const char* d = q + 3;
      if (*d == ' ' || *d == '_' || *d == '-') d++;
      int k = 0;
      while (d[k] >= '0' && d[k] <= '9' && k < 4) { v = v * 10 + (d[k] - '0'); k++; }
      if (k == 0 || k > 3) v = 0;
    }
    if (v >= 40 && v <= 250) return v;
  }
  return 0;
}

// 10.38: the slicer's BPM / Bars from the region's length, as designed works them out (measured on test lengths):
// 1, 2, 4 or 8 bars, the first whose tempo rounds to 90 .. 180 BPM, the tempo rounded to a whole BPM. Failing that, a
// region whose length in seconds rounds to 90 .. 180 gets that as its BPM (and the bars it then spans); else 120, 1 bar.
double SlicerBpm(double seconds, double* barsOut) {
  double bars = 1, bpm = 120;
  bool found = false;
  if (seconds > 0.001) {
    for (int b = 1; b <= 8 && !found; b *= 2) {
      double t = floor(b * 240.0 / seconds + 0.5);
      if (t >= 90 && t <= 180) { bars = b; bpm = t; found = true; }
    }
    if (!found) {
      double t = floor(seconds + 0.5);
      if (t >= 90 && t <= 180) { bpm = t; bars = floor(seconds * t / 240.0 + 0.5); found = true; }
    }
  }
  if (barsOut) *barsOut = bars;
  return bpm;
}

// Sensitivity -> the line a candidate's ratio must be over, measured (its slices at every slider step on
// drum, bass, arp and test loops, against the analysis it writes): falls steeply at the bottom, then steadily, and reaches
// 1 (every candidate) just below the top.
float SliceThreshold(float sensitivity) {
  static const float kS[] = {0.f, .052f, .105f, .262f, .472f, .506f, .577f, .645f, .664f, .682f, .698f, .716f, .735f, .750f,
                             .769f, .787f, .803f, .821f, .840f, .855f, .874f, .892f, .908f, .926f, .945f, .960f, .975f, 1.f};
  static const float kT[] = {30.f, 24.5f, 22.5f, 16.f, 10.85f, 9.6f, 8.1f, 7.1f, 6.66f, 6.3f, 5.95f, 5.56f, 5.33f, 4.99f,
                             4.67f, 4.36f, 3.97f, 3.66f, 3.36f, 3.04f, 2.79f, 2.32f, 2.11f, 1.75f, 1.46f, 1.16f, 1.f, 1.f};
  const int n = (int)(sizeof(kS) / sizeof(kS[0]));
  float s = Clamp(sensitivity, 0.f, 1.f);
  for (int i = 1; i < n; i++)
    if (s <= kS[i]) return kT[i - 1] + (kT[i] - kT[i - 1]) * (s - kS[i - 1]) / (kS[i] - kS[i - 1]);
  return 1.f;
}

int FindSlices(const Sample* s, int from, int to, int divisions, float sensitivity, int maxSlices, int* out, SliceCache* cachePtr) {
  if (!s || maxSlices < 1) return 0;
  from = Clamp(from, 0, s->frames);
  to = Clamp(to, from, s->frames);
  if (to - from < 64) { out[0] = from; return 1; }
  if (divisions > 0) {   // equal parts
    int n = Min(divisions, maxSlices);
    for (int i = 0; i < n; i++) out[i] = from + (int)((i64)(to - from) * i / n);
    return n;
  }
  // 10.38: the design's transient slicer, measured from the slice analysis it writes next to every sample it opens
  // (each candidate's position, strength, dynamic part and local mean) and from its slices at every Sensitivity step:
  // 1. the spectral rise per frame: ~23 ms Hann frames every 1/8 of that, the sum of every bin's rise in magnitude since
  //    the frame before; the frames start with the window wholly before the sample (so a sample that starts loud has
  //    its first hit), scaled so the largest is 1
  // 2. candidates: a frame whose rise is over its local mean (100 frames around) plus what is left of the earlier hits
  //    (each decays by 0.836 a frame, looked at 7 frames back); at least 8 frames apart; placed on the hit's rising edge
  // 3. Sensitivity picks the candidates whose (strength - what is left of the earlier hits) / local mean is over a line
  //    that falls with the slider (measured; the same on every loop)
  // The analysis doesn't depend on the region or Sensitivity: kept in the caller's cache, so dragging only picks again.
  SliceCache local;
  SliceCache& cache = cachePtr ? *cachePtr : local;
  int N = 256;
  while (N * 2 <= 0.0235 * s->rate && N < 8192) N *= 2;   // 1024 at 44.1 / 48 kHz
  const int hop = N / 8, half = N / 2, OFF = 4;
  auto mono = [&](i64 i) -> float {
    if (i < 0 || i >= s->frames) return 0.f;
    float v = s->ch[0][i];
    if (s->ch[1] && s->ch[1] != s->ch[0]) v = 0.5f * (v + s->ch[1][i]);
    return v;
  };
  float sig = 0;
  for (int q = 0; q < 64; q++) sig += mono((i64)(s->frames - 1) * q / 63) * (float)(q + 1);
  if (sig != sig) sig = 0;   // (NaN audio: still cacheable)
  if (cache.s != s || cache.serial != s->serial || cache.frames != s->frames || cache.rate != s->rate || cache.sig != sig ||
      cache.hop != hop) {
    const int nk = s->frames / hop + 1, nfr = nk + OFF, nbin = N / 2 + 1;
    // the sample as mono once, with silence around it (every frame reads its samples 8 times)
    const i64 pad = (i64)N + hop;
    float* mb = (float*)malloc(sizeof(float) * (size_t)(s->frames + 2 * pad));
    if (!mb) { out[0] = from; return 1; }   // (10.75: no memory - one slice)
    for (i64 i = 0; i < s->frames + 2 * pad; i++) {
      float v = mono(i - pad);
      mb[i] = v == v ? v : 0.f;
    }
    float* re = (float*)malloc(sizeof(float) * (N * 3 + nbin));
    float* mag2 = (float*)malloc(sizeof(float) * nbin);   // (two frames per transform: one in the real part, one in the imaginary)
    if (!re || !mag2) { free(mb); free(re); free(mag2); out[0] = from; return 1; }   // (10.75: no memory - one slice)
    float* im = re + N;
    float* win = re + 2 * N;
    float* prev = re + 3 * N;
    for (int i = 0; i < N; i++) win[i] = 0.5f - 0.5f * cosf(2 * kPi * i / (N - 1));
    for (int b = 0; b < nbin; b++) prev[b] = 0;
    Vec<float> d;
    if (!d.reserve(nfr)) { free(mag2); free(re); free(mb); out[0] = from; return 1; }   // (10.75: no memory - one slice, not a cut-short curve)
    double top = 0;
    for (int f = 0; f < nfr; f += 2) {
      i64 o = (i64)(f - OFF) * hop - half;
      const float* src = mb + (o + pad);   // (o + pad >= 0: o >= -(OFF * hop + half) and pad >= N)
      const bool two = f + 1 < nfr;        // (the second frame starts hop later; the buffer has room after the end)
      for (int i = 0; i < N; i++) { re[i] = src[i] * win[i]; im[i] = two ? src[i + hop] * win[i] : 0.f; }
      FftInPlace(re, im, N);
      for (int b = 0; b < nbin; b++) {
        int c = (N - b) & (N - 1);
        float ar = 0.5f * (re[b] + re[c]), ai = 0.5f * (im[b] - im[c]);   // the first frame's bin
        float br = 0.5f * (im[b] + im[c]), bi = 0.5f * (re[c] - re[b]);   // the second's
        mag2[b] = sqrtf(br * br + bi * bi);
        re[b] = sqrtf(ar * ar + ai * ai);
      }
      for (int q = 0; q < (two ? 2 : 1); q++) {
        const float* mg = q == 0 ? re : mag2;
        double sum = 0;
        for (int b = 0; b < nbin; b++) {
          if (f + q > 0 && mg[b] > prev[b]) sum += mg[b] - prev[b];
          prev[b] = mg[b];
        }
        d.push((float)sum);
        if (sum > top) top = sum;
      }
    }
    free(mag2);
    free(re);
    free(mb);
    if (top > 0)
      for (int f = 0; f < d.n; f++) d[f] = (float)(d[f] / top);
    // candidates (independent of Sensitivity)
    const int n = d.n, G = 8, LB = 1, G0 = 7;
    const double C = 0.836, EDGE = 0.25, EDGE_AT = 2.4;
    auto dp = [&](int i) -> double { return i >= 0 && i < n ? d[i] : 0.0; };
    Vec<double> cs;   // running sums for the local mean
    if (!cs.reserve(n + 1)) { out[0] = from; return 1; }   // (10.75: no memory - one slice)
    cs.push(0);
    for (int i = 0; i < n; i++) cs.push(cs.last() + d[i]);
    auto mean = [&](int i) { int a = Clamp(i - 50, 0, n), b = Clamp(i + 50, 0, n); return (cs[b] - cs[a]) / 100.0; };
    struct Acc { int i; double S; };
    Vec<Acc> acc;
    auto dynAt = [&](int i) {
      int t = i - G0;
      double v = 0;
      for (int q = Max(0, acc.n - 6); q < acc.n; q++)
        if (acc[q].i <= t) v = Max(v, acc[q].S * pow(C, t - acc[q].i));
      return v;
    };
    cache.cands.clear();
    // (10.75: room for every candidate first - at most one per frame; no memory: one slice, nothing kept)
    if (!acc.reserve(n + 1) || !cache.cands.reserve(n + 1)) { cache.s = nullptr; out[0] = from; return 1; }
    int last = -1000000, lastRep = -1000000, k = 1;
    while (k < n) {
      if (k < last + G - LB) { k++; continue; }
      int i = k + LB;
      if (dp(k) - dynAt(i) > mean(i)) {
        int pk = dp(k + 1) > dp(k) ? k + 1 : k;
        i = Max(Max(pk + 1, last + G), OFF);
        double dy = dynAt(i), S = 0;
        for (int j = i - 4; j <= i + 3; j++) S = Max(S, dp(j));
        // where it is reported: on the rising edge (a quarter of the peak, interpolated) - as designed places them
        int p2 = k;
        while (p2 < k + 2 && dp(p2 + 1) > dp(p2)) p2++;
        int j = p2;
        while (j > p2 - 8 && j > 0 && dp(j - 1) >= EDGE * dp(p2)) j--;
        double lo = j > 0 ? dp(j - 1) : 0.0, hi = dp(j);
        double t = (j - 1) + (hi > lo ? (EDGE * dp(p2) - lo) / (hi - lo) : 1.0);
        int rep = (int)floor(t + EDGE_AT + 0.5);
        if (abs(rep - i) > 2) rep = i;
        if (acc.n == 0 && rep <= OFF + 2) rep = OFF;   // (a hit in the first two frames is the sample's start, as designed)
        rep = Max(Max(rep, OFF), lastRep + 1);
        double m = mean(i);
        cache.cands.push({(int)((i64)(rep - OFF) * hop), (float)(m > 0 ? (S - dy) / m : 1e9)});
        acc.push({i, S});
        last = i;
        lastRep = rep;
        k = i - LB + 1;
        continue;
      }
      k++;
    }
    cache.s = s; cache.serial = s->serial; cache.frames = s->frames; cache.rate = s->rate; cache.sig = sig; cache.hop = hop;
  }
  // Sensitivity -> the line a candidate's ratio has to be over (measured, slider position by slider
  // position; never fewer slices as it rises)
  float th = SliceThreshold(sensitivity == sensitivity ? Clamp(sensitivity, 0.f, 1.f) : 0.75f);
  struct Cand { int pos; float r; };
  Vec<Cand> cands;
  if (!cands.reserve(cache.cands.n + 1)) { out[0] = from; return 1; }   // (10.75: no memory - one slice)
  const int endGuard = N;   // (a candidate in the last frame-length isn't a slice of its own)
  for (int i = 0; i < cache.cands.n; i++) {
    const SliceCand& c = cache.cands[i];
    if (c.pos <= from || c.pos >= to - endGuard || c.ratio <= th) continue;
    cands.push({c.pos, c.ratio});
  }
  // keep the strongest maxSlices-1 (slice 1 always starts at the region's start)
  if (cands.n > maxSlices - 1) {   // (sorted once: a long file can have thousands of candidates)
    struct RI { float r; int i; };
    Vec<RI> ord;
    if (!ord.reserve(cands.n)) { out[0] = from; return 1; }   // (10.75: no memory - one slice)
    for (int i = 0; i < cands.n; i++) ord.push({cands[i].r, i});
    qsort(ord.d, ord.n, sizeof(RI), [](const void* x, const void* y) {
      const RI* a = (const RI*)x; const RI* b = (const RI*)y;
      return a->r > b->r ? -1 : a->r < b->r ? 1 : a->i < b->i ? 1 : a->i > b->i ? -1 : 0;   // (equal: the later one goes)
    });
    Vec<char> keep;
    if (!keep.reserve(cands.n)) { out[0] = from; return 1; }   // (10.75: no memory - one slice)
    for (int i = 0; i < cands.n; i++) keep.push(0);
    for (int q = 0; q < Max(0, maxSlices - 1); q++) keep[ord[q].i] = 1;
    Vec<Cand> kept;
    if (!kept.reserve(maxSlices)) { out[0] = from; return 1; }   // (10.75: no memory - one slice)
    for (int i = 0; i < cands.n; i++) if (keep[i]) kept.push(cands[i]);
    cands = kept;
  }
  int n = 0;
  out[n++] = from;
  for (int i = 0; i < cands.n; i++) out[n++] = cands[i].pos;
  return n;
}

// 10.38: what a slice sounds like, as numbers - for the drum type. A slice in a loop sits on the tails of the hits before
// it, so besides the sound identifier's word on the slice (whole, and its first 120 ms) there is what is NEW at
// its start: per band, the level in the ~23 ms after the point against the ~23 ms just before it, where the new energy
// is, how noisy the start is and how fast it dies away.
int SliceDrumFeatures(const Sample* s, int a, int b, float* f) {
  auto mono = [&](i64 i) { return i < 0 || i >= s->frames ? 0.f : s->channels >= 2 ? 0.5f * (s->ch[0][i] + s->ch[1][i]) : s->ch[0][i]; };
  int nf = 0;
  if (b <= a) b = a + 1;
  // the sound identifier: the slice (up to 2 s), then its first 120 ms
  for (int pass = 0; pass < 2; pass++) {
    int n = Min(b - a, (int)(s->rate * (pass == 0 ? 2.0 : 0.12)));
    n = Max(n, 64);
    float* x = (float*)malloc(sizeof(float) * n);
    float* fe = (float*)malloc(sizeof(float) * kSidFeat);
    if (!x || !fe) { free(x); free(fe); return 0; }   // (10.75: no memory - no features: the slice keeps the default type)
    for (int i = 0; i < n; i++) x[i] = mono((i64)a + i);
    float pr[SID_COUNT];
    bool ok = SoundIdFeatures(x, n, s->rate, (double)n / s->rate, fe) && SoundIdClassify(fe, pr);
    for (int k = 0; k < SID_COUNT; k++) f[nf++] = ok ? pr[k] : 0.f;
    free(fe);
    free(x);
  }
  int N = 256;
  while (N * 2 <= 0.0235 * s->rate && N < 8192) N *= 2;
  static const double edge[8] = {30, 90, 200, 500, 1500, 4000, 9000, 16000};
  float* re = (float*)malloc(sizeof(float) * N * 2);
  if (!re) return 0;   // (10.75: no memory)
  float* im = re + N;
  double E[3][7] = {}, gm = 0, am = 0, tot[3] = {};
  int nm = 0;
  for (int w = 0; w < 3; w++) {   // 0: after the point, 1: before it (5 ms back: a point placed a little late), 2: the next 2 frames
    for (int rep = 0; rep < (w == 2 ? 2 : 1); rep++) {
      i64 o = w == 0 ? a : w == 1 ? (i64)a - N - (int)(0.005 * s->rate) : (i64)a + N * (rep + 1);
      for (int i = 0; i < N; i++) { re[i] = mono(o + i) * (0.5f - 0.5f * cosf(2 * kPi * i / (N - 1))); im[i] = 0; }
      FftInPlace(re, im, N);
      for (int k = 1; k <= N / 2; k++) {
        double hz = k * s->rate / N, pw = (double)re[k] * re[k] + (double)im[k] * im[k];
        for (int q = 0; q < 7; q++) if (hz >= edge[q] && hz < edge[q + 1]) E[w][q] += pw;
        tot[w] += pw;
        if (w == 0 && hz >= 150 && hz < 8000) { gm += log(pw + 1e-14); am += pw + 1e-14; nm++; }
      }
    }
  }
  free(re);
  double nw[7], ns = 1e-12, cen = 0;
  for (int q = 0; q < 7; q++) {
    f[nf++] = (float)Clamp(log10((E[0][q] + 1e-9) / (E[1][q] + 1e-9)), -3.0, 3.0);
    nw[q] = Max(0.0, E[0][q] - E[1][q]);
    ns += nw[q];
    cen += nw[q] * log2(sqrt(edge[q] * edge[q + 1]) / 1000.0);
  }
  for (int q = 0; q < 7; q++) f[nf++] = (float)(nw[q] / ns);
  f[nf++] = (float)Clamp(log10((tot[0] + 1e-9) / (tot[1] + 1e-9)), -3.0, 3.0);
  f[nf++] = (float)(nm ? exp(gm / nm) / (am / nm) : 1.0);   // flatness: ~0 a tone, ~1 noise
  f[nf++] = (float)(cen / ns);
  f[nf++] = (float)Clamp(log10((tot[2] / 2 + 1e-9) / (tot[0] + 1e-9)), -3.0, 3.0);   // how fast it dies away
  return nf;
}

// 10.67 (majors 1-3): melodic cues and finer drum cues beside SliceDrumFeatures - 29 more numbers per slice
// melodic cues of a slice: how clearly pitched it is at three moments (12 ms, 80 ms, 200 ms in), whether the pitch holds
// or drops, how much of its spectrum sits in a few peaks, how long it lasts
// the Hann window and its own autocorrelation, kept for the last rate (the same for every slice; one user at a time - a
// second one while it is busy works them out itself)
static int gWinLock, gWinN;
static double gWinSr;
static float gWinKeep[32768], gWinAc[65536];
static int SliceExtraFeatures(const Sample* s, int a, int b, float* f) {
  auto mono = [&](long long i) { return i < 0 || i >= s->frames || i >= b ? 0.f : s->channels >= 2 ? 0.5f * (s->ch[0][i] + s->ch[1][i]) : s->ch[0][i]; };
  const double sr = s->rate;
  int N = 1024;
  while (N < 0.08 * sr && N < 32768) N *= 2;
  const int M = 2 * N;
  float* re = (float*)malloc(sizeof(float) * M * 4);
  float* win = (float*)malloc(sizeof(float) * N);
  if (!re || !win) { free(re); free(win); return 0; }   // (10.75: no memory - no features)
  float* im = re + M; float* wr = im + M; float* wi = wr + M;
  const bool own = __atomic_exchange_n(&gWinLock, 1, __ATOMIC_ACQUIRE) == 0;
  if (own && gWinN == N && gWinSr == sr) {
    memcpy(win, gWinKeep, sizeof(float) * N);
    memcpy(wr, gWinAc, sizeof(float) * M);
  } else {
    for (int i = 0; i < N; i++) win[i] = 0.5f - 0.5f * cosf(2 * 3.14159265f * i / (N - 1));
    // the window's own autocorrelation (to undo its taper)
    for (int i = 0; i < M; i++) { wr[i] = i < N ? win[i] : 0; wi[i] = 0; }
    FftInPlace(wr, wi, M);
    for (int i = 0; i < M; i++) { wr[i] = wr[i] * wr[i] + wi[i] * wi[i]; wi[i] = 0; }
    FftInPlace(wr, wi, M);
    if (own) { memcpy(gWinKeep, win, sizeof(float) * N); memcpy(gWinAc, wr, sizeof(float) * M); gWinN = N; gWinSr = sr; }
  }
  if (own) __atomic_store_n(&gWinLock, 0, __ATOMIC_RELEASE);
  const int lagLo = Max(2, (int)(sr / 2000)), lagHi = Min(N / 2, (int)(sr / 28));
  static const double tt[3] = {0.012, 0.08, 0.20};
  double clar[3], f0[3], E[3], pk[3];
  float* pw = (float*)malloc(sizeof(float) * (M / 2 + 1));
  if (!pw) { free(win); free(re); return 0; }   // (10.75: no memory)
  for (int w = 0; w < 3; w++) {
    long long o = a + (long long)(tt[w] * sr);
    double e = 0;
    for (int i = 0; i < M; i++) { float v = i < N ? mono(o + i) * win[i] : 0.f; re[i] = v; im[i] = 0; e += (double)v * v; }
    E[w] = e;
    FftInPlace(re, im, M);
    double tot = 0; int nb = 0;
    for (int k = 0; k <= M / 2; k++) {
      double p = (double)re[k] * re[k] + (double)im[k] * im[k];
      double hz = k * sr / M;
      if (hz >= 60 && hz < 5000) { pw[nb++] = (float)p; tot += p; }
      re[k] = (float)p; im[k] = 0;
      if (k > 0 && k < M / 2) { re[M - k] = (float)p; im[M - k] = 0; }
    }
    // the 10 strongest bins (a pitched sound's harmonics) against all of 60 Hz - 5 kHz
    double top = 0;
    if (nb > 10) {   // (the 10 largest, without the C++ library: the plug-in is built freestanding)
      float best[10]; int nbst = 0;
      for (int i = 0; i < nb; i++) {
        if (nbst < 10) { best[nbst++] = pw[i]; continue; }
        int lo = 0;
        for (int q = 1; q < 10; q++) if (best[q] < best[lo]) lo = q;
        if (pw[i] > best[lo]) best[lo] = pw[i];
      }
      for (int q = 0; q < 10; q++) top += best[q];
    }
    pk[w] = tot > 1e-12 ? top / tot : 0;
    FftInPlace(re, im, M);   // (a real, even spectrum: its transform is the autocorrelation)
    clar[w] = 0; f0[w] = 0;
    if (re[0] > 1e-9f && e > 1e-10) {
      // past the first dip (a low tone is still alike itself a few samples on)
      auto nacf = [&](int L) { return (re[L] / re[0]) / Max(1e-6f, wr[L] / wr[0]); };
      int L0 = lagLo;
      while (L0 < lagHi && nacf(L0) > 0.25) L0++;
      double best = 0; int bl = -1;
      for (int L = L0; L <= lagHi; L++) {
        double v = (re[L] / re[0]) / Max(1e-6f, wr[L] / wr[0]);
        if (v > best) { best = v; bl = L; }
      }
      // the first peak near the best (a lower octave can score as high)
      if (bl > 0) {
        for (int L = L0 + 1; L < bl; L++) {
          double v = (re[L] / re[0]) / Max(1e-6f, wr[L] / wr[0]);
          double vp = (re[L - 1] / re[0]) / Max(1e-6f, wr[L - 1] / wr[0]), vn = (re[L + 1] / re[0]) / Max(1e-6f, wr[L + 1] / wr[0]);
          if (v >= 0.9 * best && v >= vp && v >= vn) { bl = L; best = v; break; }
        }
        clar[w] = Min(1.0, best);
        f0[w] = sr / bl;
      }
    }
  }
  free(pw); free(win); free(re);
  int n = 0;
  for (int w = 0; w < 3; w++) f[n++] = (float)clar[w];
  auto st = [&](int i, int j, double lim) { return clar[i] > 0.3 && clar[j] > 0.3 ? Min(lim, Max(-lim, 12 * log2(f0[i] / f0[j]))) : 0.0; };
  f[n++] = (float)fabs(st(1, 2, 12));                 // pitch change 80 -> 200 ms (0: holds)
  f[n++] = (float)st(0, 1, 24);                       // pitch drop 12 -> 80 ms (a kick / tom glides down)
  f[n++] = (float)(clar[1] > 0.3 ? Max(-3.0, Min(4.0, log2(f0[1] / 100))) : 0);
  for (int w = 0; w < 3; w++) f[n++] = (float)pk[w];
  f[n++] = (float)Max(-60.0, Min(20.0, 10 * log10((E[1] + 1e-12) / (E[0] + 1e-12))));
  f[n++] = (float)Max(-60.0, Min(20.0, 10 * log10((E[2] + 1e-12) / (E[0] + 1e-12))));
  f[n++] = (float)Max(-4.0, Min(5.0, log2((double)(b - a) / sr / 0.1)));
  // what is new at the start, finer: 12 bands (after the point against just before it), how each part dies away over
  // the next window, how sharp the top end's attack is
  {
    int Q = 512;
    while (Q < 0.023 * sr && Q < 8192) Q *= 2;
    float* xr = (float*)malloc(sizeof(float) * Q * 2);
    if (!xr) return 0;   // (10.75: no memory - no features)
    float* xi = xr + Q;
    static const double ed[13] = {40, 80, 130, 200, 320, 500, 800, 1300, 2200, 3600, 6000, 10000, 16000};
    double B[3][12] = {};
    const long long st[3] = {(long long)a - Q - (long long)(0.002 * sr), (long long)a, (long long)a + Q};
    for (int w = 0; w < 3; w++) {
      for (int i = 0; i < Q; i++) {
        long long j = st[w] + i;
        float v = j < 0 || j >= s->frames ? 0.f : s->channels >= 2 ? 0.5f * (s->ch[0][j] + s->ch[1][j]) : s->ch[0][j];   // (past the slice too: the window is what is heard)
        xr[i] = v * (0.5f - 0.5f * cosf(2 * 3.14159265f * i / (Q - 1))); xi[i] = 0;
      }
      FftInPlace(xr, xi, Q);
      for (int k = 1; k < Q / 2; k++) {
        double hz = k * sr / Q, p = (double)xr[k] * xr[k] + (double)xi[k] * xi[k];
        for (int q = 0; q < 12; q++) if (hz >= ed[q] && hz < ed[q + 1]) { B[w][q] += p; break; }
      }
    }
    double nw[12], ns = 1e-12;
    for (int q = 0; q < 12; q++) { nw[q] = Max(0.0, B[1][q] - B[0][q]); ns += nw[q]; }
    for (int q = 0; q < 12; q++) f[n++] = (float)(nw[q] / ns);
    auto grp = [&](int w, int lo, int hi) { double e = 0; for (int q = lo; q < hi; q++) e += B[w][q]; return e; };
    const int g0[3] = {0, 4, 9}, g1[3] = {4, 9, 12};
    for (int g = 0; g < 3; g++)
      f[n++] = (float)Max(-40.0, Min(10.0, 10 * log10((grp(2, g0[g], g1[g]) + 1e-12) / (grp(1, g0[g], g1[g]) + 1e-12))));
    f[n++] = (float)Max(-30.0, Min(40.0, 10 * log10((ns + 1e-12) / (grp(0, 0, 12) + 1e-12))));
    free(xr);
    // the top end's attack: 0-5 ms against 5-25 ms (above 4 kHz, by a first difference)
    double e1 = 0, e2 = 0; float prev = 0;
    for (int i = 0; i < (int)(0.025 * sr); i++) {
      long long j = a + i;
      float v = j < 0 || j >= s->frames ? 0.f : s->channels >= 2 ? 0.5f * (s->ch[0][j] + s->ch[1][j]) : s->ch[0][j];
      float d = v - prev; prev = v;
      if (i < 0.005 * sr) e1 += d * d; else e2 += d * d;
    }
    f[n++] = (float)Max(-30.0, Min(30.0, 10 * log10((e1 / 0.005 + 1e-12) / (e2 / 0.020 + 1e-12))));
  }
  return n;
}

int SliceTypeFeatures(const Sample* s, int a, int b, float* f) {
  int n = SliceDrumFeatures(s, a, b, f);
  if (n != 52) return 0;
  return n + SliceExtraFeatures(s, a, b, f + n);
}

#include "slicetype.h"

// 10.67: a slice's type by ear - 0 kick, 1 snare, 2 hihat, 3 percussion, 4 melodic (boosted trees, slicetype.h). 10.38-10.66
// had a small network for the four drum types alone
int SliceDrumType(const Sample* s, int a, int b) {
  float f[kTypeFeat + 8];
  if (!s || b - a < 16 || SliceTypeFeatures(s, a, b, f) != kTypeFeat) return 3;
  double v[kTypeClasses];
  for (int c = 0; c < kTypeClasses; c++) v[c] = kTypeBase[c];
  for (int r = 0; r < kTypeRounds; r++)
    for (int c = 0; c < kTypeClasses; c++) {
      int i = kTypeStart[r * kTypeClasses + c];
      while (kTypeNode[i].f >= 0) {
        const TypeNode& nd = kTypeNode[i];
        float x = f[nd.f];
        i = x != x ? (nd.miss ? nd.l : nd.r) : x <= nd.v ? nd.l : nd.r;
      }
      v[c] += kTypeNode[i].v;
    }
  int best = 0;
  for (int c = 1; c < kTypeClasses; c++) if (v[c] > v[best]) best = c;
  return best;
}

// 10.67: which earlier slice each one is the same sound as (-1: none). Two slices of one type are the same sound when their
// first 40 ms match in shape - as they are and with the top end weighted (a second difference) - both over 0.94, the best
// lag within 2 ms; a level difference does not count (each hit keeps its own loudness). Compared with the first slice of
// each sound found so far only.
static const double kSameMin = 0.94;   // (both likenesses at least this: the same sound)
void SliceSameSound(const Sample* s, const int* start, const int* type, int n, int* same) {
  for (int k = 0; k < n; k++) same[k] = -1;
  if (!s || n < 2) return;
  const int L = Max(64, (int)(0.040 * s->rate)), lagMax = (int)(0.002 * s->rate);
  const int W = L + 2 * lagMax;
  auto mono = [&](long long i) { return i < 0 || i >= s->frames ? 0.f : s->channels >= 2 ? 0.5f * (s->ch[0][i] + s->ch[1][i]) : s->ch[0][i]; };
  float* raw = (float*)calloc((size_t)n * W * 2, sizeof(float));
  double* e2 = (double*)calloc((size_t)n * (W + 1) * 2, sizeof(double));   // (running sums of the squares: each window's energy at once)
  if (!raw || !e2) { free(raw); free(e2); return; }   // (10.75: no memory - none found the same)
  float* dd = raw + (size_t)n * W;
  for (int k = 0; k < n; k++) {
    float* r = raw + (size_t)k * W; float* d = dd + (size_t)k * W;
    for (int i = 0; i < W; i++) r[i] = mono((long long)start[k] - lagMax + i);
    for (int i = 2; i < W; i++) d[i] = r[i] - 2 * r[i - 1] + r[i - 2];
    double* er = e2 + (size_t)k * (W + 1) * 2; double* ed = er + W + 1;
    er[0] = ed[0] = 0;
    for (int i = 0; i < W; i++) { er[i + 1] = er[i] + (double)r[i] * r[i]; ed[i + 1] = ed[i] + (double)d[i] * d[i]; }
  }
  auto dot = [&](const float* x, const float* y) {   // (8 sums side by side: the compiler runs them together)
    float acc[8] = {};
    int i = 0;
    for (; i + 8 <= L; i += 8) for (int q = 0; q < 8; q++) acc[q] += x[i + q] * y[i + q];
    double t = 0;
    for (; i < L; i++) t += (double)x[i] * y[i];
    for (int q = 0; q < 8; q++) t += acc[q];
    return t;
  };
  // shape match of k's 40 ms against j's at a lag (k shifted by lag), 0..1 (e: the running squares of x, then of y)
  auto ncc = [&](const float* x, const float* y, const double* ex, const double* ey, int lag) {
    const double xx = ex[lagMax + L] - ex[lagMax], yy = ey[lagMax + lag + L] - ey[lagMax + lag];
    if (xx <= 1e-12 || yy <= 1e-12) return 0.0;
    return dot(x + lagMax, y + lagMax + lag) / sqrt(xx * yy);
  };
  Vec<int> roots;
  for (int k = 0; k < n; k++) {
    const float* rk = raw + (size_t)k * W; const float* dk = dd + (size_t)k * W;
    const double* erk = e2 + (size_t)k * (W + 1) * 2; const double* edk = erk + W + 1;
    int found = -1; double bestS = kSameMin;
    for (int q = 0; q < roots.n; q++) {
      int j = roots[q];
      if (type[j] != type[k]) continue;
      const float* rj = raw + (size_t)j * W; const float* dj = dd + (size_t)j * W;
      const double* erj = e2 + (size_t)j * (W + 1) * 2; const double* edj = erj + W + 1;
      // the lag: coarse on the raw shape, then fine
      int bl = 0; double bv = -2;
      for (int lag = -lagMax; lag <= lagMax; lag += 4) { double v = ncc(rj, rk, erj, erk, lag); if (v > bv) { bv = v; bl = lag; } }
      for (int lag = Max(-lagMax, bl - 3); lag <= Min(lagMax, bl + 3); lag++) { double v = ncc(rj, rk, erj, erk, lag); if (v > bv) { bv = v; bl = lag; } }
      if (bv < kSameMin) continue;
      double dv = ncc(dj, dk, edj, edk, bl);
      double sc = Min(bv, dv);
      if (sc > bestS) { bestS = sc; found = j; }
    }
    if (found >= 0) same[k] = found;
    else roots.push(k);
  }
  free(raw);
  free(e2);
}

// 10.76: does slice k (ak..bk) sound like slice j (aj..bj) all through - not only in its first 40 ms? Played in k's place,
// j must not leave out a hit k has that the slicer found no point for. 10 ms windows from each start: false when one of
// k's jumps up (twice the window before it), is twice (6 dB) louder than j's there and over a tenth of k's loudest
bool SliceAlikeThrough(const Sample* s, int aj, int bj, int ak, int bk) {
  if (!s || bk <= ak) return true;
  const int w = Max(16, (int)(0.010 * s->rate));
  auto rms = [&](int a, int b, int i) {   // window i of a..b (0 past its end)
    long long x0 = (long long)a + (long long)i * w, x1 = Min((long long)b, x0 + w);
    if (x0 >= x1 || x0 < 0 || x1 > s->frames) return 0.0;
    double t = 0;
    for (long long x = x0; x < x1; x++) {
      float v = s->channels >= 2 ? 0.5f * (s->ch[0][x] + s->ch[1][x]) : s->ch[0][x];
      t += (double)v * v;
    }
    return sqrt(t / (double)(x1 - x0));
  };
  const int nk = (bk - ak + w - 1) / w;
  double peak = 0;
  for (int i = 0; i < nk; i++) peak = Max(peak, rms(ak, bk, i));
  if (peak <= 0) return true;
  double prev = rms(ak, bk, 0);
  const long long endGuard = (long long)bk - (long long)(0.005 * s->rate);   // (the next slice's hit starts a little before its
  for (int i = 1; i < nk; i++) {                                              //  point: k's last 5 ms aren't looked at)
    if ((long long)ak + (long long)(i + 1) * w > endGuard) break;
    double ek = rms(ak, bk, i), ej = rms(aj, bj, i);
    if (ek > 0.1 * peak && ek > 2.0 * prev && ek > 2.0 * ej) return false;   // (a new hit in k, not in j)
    prev = ek;
  }
  return true;
}

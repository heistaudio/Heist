// 10.59 Generate: see genre.h
#include "genre.h"
#include "library.h"
#include "genremodel.inc"

int GenreCount() { return kGenres; }
const char* GenreName(int g) { return g >= 0 && g < kGenres ? kGenreNames[g] : ""; }
int GenreFind(const char* name) {
  if (!name) return -1;
  for (int g = 0; g < kGenres; g++) if (!strcmp(kGenreNames[g], name)) return g;
  return -1;
}
// 10.67: the patterns are made, not stored: genremodel.inc holds what the genres' patterns do (learned), and each pattern
// here is drawn from that - a groove's index is its genre and a seed, so the same index always gives the same pattern
static const int kModelN = (int)(sizeof kGenModel / sizeof kGenModel[0]);
static const int kSkelN = (int)(sizeof kGenSkel / sizeof kGenSkel[0]);
static const int kSwingN = (int)(sizeof kGenSwing / sizeof kGenSwing[0]);
static const int kFPN = (int)(sizeof kGenFP / sizeof kGenFP[0]);

static u32 Rnd(u32& s) { if (!s) s = 0x9E3779B9u; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
static float Rf(u32& s) { return (Rnd(s) >> 8) * (1.f / 16777216.f); }
static float Gauss(u32& s) { float a = Max(1e-6f, Rf(s)), b = Rf(s); return sqrtf(-2.f * logf(a)) * cosf(6.2831853f * b); }
static int Pick(const unsigned short* w, int n, u32& rng) {   // an index weighted by w (-1: all zero)
  double tot = 0;
  for (int i = 0; i < n; i++) tot += w[i];
  if (tot <= 0) return -1;
  double x = Rf(rng) * tot;
  for (int i = 0; i < n; i++) { x -= w[i]; if (x < 0) return i; }
  return n - 1;
}
static const GMRole* ModelOf(int genre, int role) {
  for (int i = 0; i < kModelN; i++) if (kGenModel[i].genre == genre && kGenModel[i].role == role) return &kGenModel[i];
  return nullptr;
}
static bool IsKick(int r) { return r == ST_KICK || r == ST_808; }
static bool IsBack(int r) { return r == ST_SNARE || r == ST_CLAP || r == ST_SNAP || r == ST_RIM; }
static u32 Fingerprint(int role, int len32, const int* on, int n) {   // (on: sorted 32nd positions)
  u32 h = 2166136261u;
  h = (h ^ (u32)(role & 0xFFFF)) * 16777619u;
  h = (h ^ (u32)(len32 & 0xFFFF)) * 16777619u;
  for (int i = 0; i < n; i++) h = (h ^ (u32)(on[i] & 0xFFFF)) * 16777619u;
  return h;
}
static bool KnownTrack(u32 h) {
  int lo = 0, hi = kFPN - 1;
  while (lo <= hi) { int m = (lo + hi) / 2; if (kGenFP[m] == h) return true; if (kGenFP[m] < h) lo = m + 1; else hi = m - 1; }
  return false;
}
// a known track as written: the whole track, or its first bar or two (what a shorter pattern keeps of it, and
// what a track that repeats bar by bar is) - with 6 hits or more there
static bool KnownForm(int role, int L, const int* pos, int n) {
  for (int cut = 32; cut <= L; cut *= 2) {
    int m = 0;
    while (m < n && pos[m] < cut) m++;
    if (m >= 6 && KnownTrack(Fingerprint(role, cut, pos, m))) return true;
  }
  return false;
}
// the grid a step length puts the hits on (in 32nds; 0: any) and the most 32nds its 128 steps hold
static void GridOf(int res, int& grid32, int& max32) {
  grid32 = 0; max32 = 128;
  if (res < 0) return;
  const double s = StepBeats(res) / 0.125, k = floor(s + 0.5);
  if (k >= 1 && fabs(s - k) < 1e-9) grid32 = (int)k;
  else if (s < 1) max32 = Clamp((int)floor(Pattern::kMaxSteps * s + 1e-9), 1, 128);
}
// one track of a role: kick / back say where the kick and the backbeat already hit (32nds, 128 long; may be null). The
// track comes out at RES_32 (when it uses 32nds) or RES_16, its hits on the grid of res and no longer than its 128 steps
// hold (res -1: any). Never a known track (6 hits or more), whole or cut to a bar or two.
static bool MakeTrack(const GMRole& M, u32& rng, const bool* kick, const bool* back, GenTrack& t, int res = -1) {
  int grid32, max32;
  GridOf(res, grid32, max32);
  unsigned short lw[3];
  for (int i = 0; i < 3; i++) lw[i] = (32 << i) <= max32 ? M.lend[i] : 0;
  if (!lw[0] && !lw[1] && !lw[2]) lw[0] = 1;
  for (int attempt = 0; attempt < 12; attempt++) {
    const int li = Pick(lw, 3, rng);
    const int L = Min(max32, li == 1 ? 64 : li == 2 ? 128 : 32);
    const bool fine = Rf(rng) < M.pfine;
    const int g = Max(fine ? 1 : 2, grid32);
    bool on[128] = {};
    auto prob = [&](int p, int gap) {
      double z = M.w[kGMFeat] + M.w[p % 32] + M.w[32 + Min(gap, 32)];
      if (kick && kick[p] && !IsKick(M.role)) z += M.w[65];
      if (back && back[p] && !IsBack(M.role)) z += M.w[66];
      return 1.0 / (1.0 + exp(-z));
    };
    int last = -1;
    float pmMean = 0;
    for (int p = 0; p < 32; p += g) pmMean += M.pm[p];
    pmMean = Max(1e-3f, pmMean / (32 / g));
    for (int p = 0; p < L; p += g) {
      if (p < 32) on[p] = Rf(rng) < prob(p, last < 0 ? 0 : p - last);
      else if (on[p % 32]) on[p] = Rf(rng) < M.rep;   // (a later bar: it hits where the first did, as the genre's do)
      else on[p] = Rf(rng) < Min(1.f, M.rnew * M.pm[p % 32] / pmMean);   // (and now and then where it didn't)
      if (on[p]) last = p;
    }
    int pos[128], n = 0;
    for (int p = 0; p < L; p++) if (on[p]) pos[n++] = p;
    if (n == 0) continue;
    if (KnownForm(M.role, L, pos, n)) continue;   // (a known one: draw again)
    const int g2 = g == 1 ? 1 : 2;   // (written in 16ths unless a hit is on a 32nd)
    t.role = M.role;
    t.res = g2 == 1 ? RES_32 : RES_16;
    t.len = Max(1, L / g2);
    t.snd = 0;
    t.groove = -1;
    t.n = 0;
    int pitch = 0;
    { int pi = Pick(M.pitd, 25, rng); pitch = pi < 0 ? 0 : pi - 12; }
    for (int i = 0; i < n && t.n < Pattern::kMaxSteps; i++) {
      GenStep& h = t.h[t.n++];
      h.step = (u8)(pos[i] / g2);
      h.vel = (u8)Clamp((int)lroundf(M.vm[pos[i] % 32] + 0.5f * M.vsd * Gauss(rng)), 1, 127);
      h.prob = 100;
      h.shift = 0;
      if (M.psh > 0 && Rf(rng) < M.psh) h.shift = (signed char)Clamp((int)lroundf((Rf(rng) < 0.5f ? -1 : 1) * M.shm * 100.f * 0.5f), -50, 50);
      if (i > 0 && Rf(rng) < M.pchg) { int pi = Pick(M.pitd, 25, rng); pitch = pi < 0 ? 0 : pi - 12; }
      h.pitch = (signed char)pitch;
      h.reps = 1;
      if (M.prep > 0 && Rf(rng) < M.prep) { int ri = Pick(M.repd, 8, rng); if (ri >= 0) h.reps = (u8)(ri + 2); }
    }
    return true;
  }
  return false;
}

int GenGroovesOf(int genre, int* out, int max) {
  // a fresh set each time (the salt moves on, from the clock at the first); each index is the genre and a seed
  static u32 salt = 0;
  if (!out || max <= 0 || genre < 0 || genre >= kGenres) return 0;
  if (!salt) salt = ((u32)(NowSeconds() * 1000003.0) & 0xFFFFFu) | 1;
  const int n = Min(max, 48);
  for (int k = 0; k < n; k++) out[k] = (genre << 24) | (int)((salt * 48u + (u32)k) & 0xFFFFFFu);
  salt++;
  return n;
}

static void SortHits(GenTrack& t) {
  for (int i = 1; i < t.n; i++) { GenStep v = t.h[i]; int j = i - 1; while (j >= 0 && t.h[j].step > v.step) { t.h[j + 1] = t.h[j]; j--; } t.h[j + 1] = v; }
}
bool GenFit(GenTrack& t, int fromRes, int toRes) {
  if (fromRes == toRes) { t.res = toRes; return true; }
  const double f = StepBeats(fromRes) / StepBeats(toRes);
  const double kf = floor(f + 0.5), mf = floor(1.0 / f + 0.5);
  if (kf >= 1 && fabs(f - kf) < 1e-9) {   // finer steps: everything spreads out
    const int k = (int)kf;
    if (t.len * k > Pattern::kMaxSteps) return false;
    t.len *= k;
    for (int i = 0; i < t.n; i++) {
      int st = t.h[i].step * k, sh = t.h[i].shift * k;   // (a shift of more than a new step: the hit moves a step, if it's free)
      while (sh > 100 || sh < -100) {
        int d = sh > 0 ? 1 : -1, s2 = st + d;
        if (s2 < 0 || s2 >= t.len) break;
        bool taken = false;
        for (int j = 0; j < t.n; j++) if (j != i && (int)t.h[j].step * (j < i ? 1 : k) == s2) taken = true;
        if (taken) break;
        st = s2; sh -= d * 100;
      }
      t.h[i].step = (u8)st;
      t.h[i].shift = (signed char)Clamp(sh, -100, 100);
    }
    SortHits(t);
    t.res = toRes;
    return true;
  }
  if (mf >= 2 && fabs(1.0 / f - mf) < 1e-9) {   // coarser steps: only when every hit sits on one
    const int m = (int)mf;
    if (t.len % m) return false;
    for (int i = 0; i < t.n; i++) if (t.h[i].step % m) return false;
    t.len /= m;
    for (int i = 0; i < t.n; i++) {
      t.h[i].step = (u8)(t.h[i].step / m);
      t.h[i].shift = (signed char)(t.h[i].shift / m);
    }
    t.res = toRes;
    return true;
  }
  return false;
}

bool GenLoad(int groove, int res, GenGroove& g) {
  if (groove < 0) return false;
  const int genre = groove >> 24;
  if (genre < 0 || genre >= kGenres) return false;
  u32 rng = 0x51ED270Bu ^ ((u32)groove * 2654435761u);
  Rnd(rng); Rnd(rng);
  // the parts that play together (as the genre's patterns have them)
  int sk[kSkelN], ns = 0;
  unsigned short sw[kSkelN];
  for (int i = 0; i < kSkelN; i++) if (kGenSkel[i].genre == genre) { sk[ns] = i; sw[ns] = kGenSkel[i].count; ns++; }
  if (!ns) return false;
  const GMSkel& S = kGenSkel[sk[Max(0, Pick(sw, ns, rng))]];
  int roles[16], nr = 0;
  for (int pass = 0; pass < 3; pass++)   // kicks first, then the backbeat, then the rest (they follow where those hit)
    for (int i = 0; i < S.n; i++) {
      const int r = S.roles[i];
      const int cls = IsKick(r) ? 0 : IsBack(r) ? 1 : 2;
      if (cls == pass) roles[nr++] = r;
    }
  bool kick[128] = {}, back[128] = {};
  GenTrack* made = new GenTrack[16];
  int nm = 0, anyFine = 0;
  for (int i = 0; i < nr && nm < kGenMaxTracks; i++) {
    const GMRole* M = ModelOf(genre, roles[i]);
    if (!M) continue;
    GenTrack& t = made[nm];
    if (!MakeTrack(*M, rng, kick, back, t, res)) continue;
    const int g32 = t.res == RES_32 ? 1 : 2;
    for (int rep = 0; rep < 128; rep += t.len * g32)
      for (int k = 0; k < t.n; k++) {
        int p = rep + t.h[k].step * g32;
        if (p < 128) { if (IsKick(t.role)) kick[p] = true; if (IsBack(t.role)) back[p] = true; }
      }
    anyFine |= t.res == RES_32;
    nm++;
  }
  // one step length for the groove: 1/32 when any part uses 32nds
  const int gres = anyFine ? RES_32 : RES_16;
  g.index = groove;
  g.genre = genre;
  g.res = res < 0 ? gres : res;
  { int sws[2048], n = 0; for (int i = 0; i < kSwingN && n < 2048; i++) if (kGenSwing[i][0] == genre) sws[n++] = kGenSwing[i][1];
    g.swing = n ? sws[Rnd(rng) % (u32)n] : 0; }
  g.n = 0;
  g.len = 0;
  bool ok = nm > 0;
  for (int i = 0; i < nm && ok; i++) {
    GenTrack& t = made[i];
    if (t.res != gres && !GenFit(t, t.res, gres)) { ok = false; break; }
    t.groove = groove;
    if (!GenFit(t, gres, g.res)) { ok = false; break; }
    g.t[g.n++] = t;
    g.len = Max(g.len, t.len);
  }
  delete[] made;
  return ok && g.n > 0;
}

// ---- 10.67: how often a genre's tracks of one sound type hit each sixteenth of the bar (for Varied's changes)
struct RoleStats { bool done; float p[16]; float vel[16]; };
static RoleStats gStats[kGenres][ST_COUNT];   // (plain data: zero at start)
static const RoleStats& StatsOf(int genre, int role) {
  RoleStats& S = gStats[Clamp(genre, 0, kGenres - 1)][Clamp(role, 0, ST_COUNT - 1)];
  if (S.done) return S;
  const GMRole* M = ModelOf(genre, role);
  for (int k = 0; k < 16; k++) {
    S.p[k] = M ? Min(1.f, M->pm[2 * k]) : 0.f;
    S.vel[k] = M ? M->vm[2 * k] : 100.f;
  }
  S.done = true;
  return S;
}
static int FindHit(const GenTrack& t, int step) { for (int i = 0; i < t.n; i++) if (t.h[i].step == step) return i; return -1; }
int GenVary(GenTrack& t, int genre, int res, u32& rng, int edits, const u8* avoid) {
  if (t.n == 0 || t.len <= 0) return 0;
  // the grid of sixteenths this track sits on (other step lengths: velocity only)
  const double sixteenths = StepBeats(res) / 0.25;   // sixteenths per step
  int u = 0;   // steps per sixteenth
  if (fabs(sixteenths - 1.0) < 1e-9) u = 1;
  else if (fabs(sixteenths - 0.5) < 1e-9) u = 2;
  else if (fabs(sixteenths - 0.25) < 1e-9) u = 4;
  const RoleStats& S = StatsOf(genre, t.role);
  int done = 0;
  int medVel = 0;
  {   // the track's own middle velocity (an added hit sits with the others)
    int vv[Pattern::kMaxSteps], n = t.n;
    for (int i = 0; i < n; i++) vv[i] = t.h[i].vel;
    for (int i = 1; i < n; i++) { int v = vv[i], j = i - 1; while (j >= 0 && vv[j] > v) { vv[j + 1] = vv[j]; j--; } vv[j + 1] = v; }
    medVel = vv[n / 2];
  }
  for (int e = 0; e < edits && u > 0; e++) {
    float r = Rf(rng);
    int op = r < 0.45f ? 0 : r < 0.7f ? 1 : 2;   // add, take away, move
    for (int attempt = 0; attempt < 3; attempt++, op = (op + 1) % 3) {
      if (op == 0) {   // add a hit where this genre's tracks of this type often hit
        float w[Pattern::kMaxSteps], tot = 0;
        for (int s = 0; s < t.len; s++) {
          w[s] = 0;
          if (s % u || FindHit(t, s) >= 0 || (avoid && avoid[s])) continue;   // (not where a track of its kind already hits)
          float p = S.p[(s / u) % 16];
          if (p >= 0.2f) w[s] = p;
          tot += w[s];
        }
        if (tot <= 0 || t.n >= Pattern::kMaxSteps) continue;
        float x = Rf(rng) * tot;
        int s = 0;
        for (; s < t.len - 1; s++) { x -= w[s]; if (x < 0 && w[s] > 0) break; }
        if (w[s] <= 0) continue;
        GenStep& h = t.h[t.n++];
        h.step = (u8)s;
        h.vel = (u8)Clamp((int)lroundf((S.vel[(s / u) % 16] + medVel) * 0.5f), 1, 127);
        h.prob = 100; h.shift = 0; h.pitch = 0; h.reps = 1;
        SortHits(t);
        done++;
        break;
      }
      if (op == 1) {   // take away a hit off the beat that this genre's tracks seldom play there
        if (t.n <= 2) continue;
        float w[Pattern::kMaxSteps], tot = 0;
        for (int i = 0; i < t.n; i++) {
          int s = t.h[i].step;
          w[i] = 0;
          if (s % u) continue;
          int pos = (s / u) % 16;
          if (pos % 4 == 0) continue;
          float p = S.p[pos];
          if (p < 0.15f) w[i] = 0.16f - p;
          tot += w[i];
        }
        if (tot <= 0) continue;
        float x = Rf(rng) * tot;
        int i = 0;
        for (; i < t.n - 1; i++) { x -= w[i]; if (x < 0 && w[i] > 0) break; }
        if (w[i] <= 0) continue;
        for (int k = i; k < t.n - 1; k++) t.h[k] = t.h[k + 1];
        t.n--;
        done++;
        break;
      }
      {   // move a weak hit one sixteenth to where the genre hits more often
        int cand[Pattern::kMaxSteps], to[Pattern::kMaxSteps], nc = 0;
        for (int i = 0; i < t.n; i++) {
          int s = t.h[i].step;
          if (s % u) continue;
          int pos = (s / u) % 16;
          if (pos % 4 == 0 || S.p[pos] >= 0.25f) continue;
          for (int d = -1; d <= 1; d += 2) {
            int s2 = s + d * u;
            if (s2 < 0 || s2 >= t.len || FindHit(t, s2) >= 0 || (avoid && avoid[s2])) continue;
            if (S.p[(s2 / u) % 16] > S.p[pos] + 0.1f) { cand[nc] = i; to[nc] = s2; nc++; break; }
          }
        }
        if (!nc) continue;
        int k = (int)(Rnd(rng) % (u32)nc);
        t.h[cand[k]].step = (u8)to[k];
        SortHits(t);
        done++;
        break;
      }
    }
  }
  return done;
}

// a track of this kind made afresh for Mixed (the groove's kick / backbeat not known here), fitting res and len (a longer
// one cut to len, a shorter one that divides it)
bool GenOtherTrack(int genre, int role, int notGroove, int res, int len, u32& rng, GenTrack& out) {
  (void)notGroove;
  const GMRole* M = ModelOf(genre, role);
  if (!M) return false;
  for (int attempt = 0; attempt < 16; attempt++) {
    GenTrack t;
    if (!MakeTrack(*M, rng, nullptr, nullptr, t, res)) continue;
    if (!GenFit(t, t.res, res)) continue;
    if (t.len <= 0 || (t.len < len && len % t.len)) continue;
    if (t.len > len) {
      int m = 0;
      for (int i = 0; i < t.n; i++) if (t.h[i].step < len) t.h[m++] = t.h[i];
      if (!m) continue;
      t.n = m; t.len = len;
    }
    out = t;
    return true;
  }
  return false;
}
static const int kSoundsN = (int)(sizeof kGenSounds / sizeof kGenSounds[0]);
bool GenSoundUsed(int genre, int role, u32 hash) {   // (a sound of this kind the genre's patterns used - by its name's hash)
  int lo = 0, hi = kSoundsN - 1;
  while (lo <= hi) {
    int m = (lo + hi) / 2;
    const GMSound& x = kGenSounds[m];
    int c = genre != x.genre ? (genre < x.genre ? -1 : 1) : role != x.role ? (role < x.role ? -1 : 1) : hash != x.hash ? (hash < x.hash ? -1 : 1) : 0;
    if (!c) return true;
    if (c < 0) hi = m - 1; else lo = m + 1;
  }
  return false;
}
bool GenGenreHasRole(int genre, int role) { return ModelOf(genre, role) != nullptr; }
u32 GenNameHash(const char* path) {
  if (!path) return 1;
  const char* n = path;
  for (const char* c = path; *c; c++) if (*c == '/' || *c == '\\') n = c + 1;
  const char* dot = nullptr;
  for (const char* c = n; *c; c++) if (*c == '.') dot = c;
  if (!dot || dot == n) dot = n + strlen(n);
  u32 h = 2166136261u;
  for (const char* c = n; c < dot; c++) {
    u8 ch = (u8)*c;
    if (ch >= 'A' && ch <= 'Z') ch = (u8)(ch + 32);
    h ^= ch;
    h *= 16777619u;
  }
  return h ? h : 1;
}

int GenKeepSteps(const Pattern& P, int res) {
  const int len = P.length < 1 ? 1 : P.length > Pattern::kMaxSteps ? Pattern::kMaxSteps : P.length;
  if (res == P.res) return len;
  int bars = (int)lround(len * StepBeats(P.res) / 4.0);   // (as long in time, in whole bars - a bar at least)
  if (bars < 1) bars = 1;
  int st = (int)lround(bars * 4.0 / StepBeats(res));
  while (st > Pattern::kMaxSteps && bars > 1) st = (int)lround(--bars * 4.0 / StepBeats(res));
  return st < 1 ? 1 : st > Pattern::kMaxSteps ? Pattern::kMaxSteps : st;
}
void GenWrite(Pattern& P, int row, const GenTrack& t, int patLen) {
  // 10.63 (HeistAudio): the track fills the pattern's own length, as set - a shorter one repeats, a longer one is cut there -
  // and follows it (no length of its own), so Steps changes it like any other track
  // (written on past the pattern's end too, repeating: Steps made longer afterwards repeats it - nothing plays there now)
  P.clearRow(row);
  P.trackLen[row] = 0;
  const int L = Pattern::kMaxSteps, period = Min(t.len > 0 ? t.len : patLen, Clamp(patLen, 1, Pattern::kMaxSteps));
  for (int base = 0; base < L; base += period)
    for (int i = 0; i < t.n; i++) {
      const GenStep& h = t.h[i];
      const int st = base + h.step;
      if (h.step >= period || st >= L) continue;
      P.vel[row][st] = (u8)Clamp((int)h.vel, 1, 127);
      if (h.prob < 100) P.set(LANE_PROB, row, st, h.prob);
      if (h.shift) P.set(LANE_SHIFT, row, st, h.shift);
      if (h.pitch) P.set(LANE_COARSE, row, st, h.pitch);
      if (h.reps > 1) P.set(LANE_REPEAT, row, st, h.reps);
    }
}

bool GenTypeFits(int padType, int role) {
  if (TypeFits(padType, role) || TypeFits(role, padType)) return true;
  auto pair = [&](int a, int b) { return (padType == a && role == b) || (padType == b && role == a); };
  return pair(ST_SNAP, ST_CLAP) || pair(ST_TAMB, ST_SHAKER) || pair(ST_HAT, ST_HAT_CLOSED) || pair(ST_CYMBAL, ST_CRASH);
}

// ---- 10.60: a track row's dice
u32 GenTrackSig(const GenTrack& t) {
  u32 h = 2166136261u ^ (u32)t.len;
  for (int i = 0; i < t.n; i++) { h = (h ^ t.h[i].step) * 16777619u; h = (h ^ t.h[i].vel) * 16777619u; }
  return h;
}
u32 GenRowSig(const Pattern& P, int row) {
  const int L = P.tlen(row);
  u32 h = 2166136261u ^ (u32)L;
  for (int s = 0; s < L && s < Pattern::kMaxSteps; s++)
    if (P.vel[row][s]) { h = (h ^ (u32)s) * 16777619u; h = (h ^ P.vel[row][s]) * 16777619u; }
  return h;
}
// 10.63: a track's fingerprint as GenWrite puts it into a pattern of L steps (repeated or cut) - as GenRowSig reads it
static u32 GenTrackSigAt(const GenTrack& t, int L) {
  u8 v[Pattern::kMaxSteps] = {};
  const int per = t.len > 0 ? Min(t.len, Pattern::kMaxSteps) : L;
  for (int base = 0; base < L; base += per)
    for (int i = 0; i < t.n; i++) { const int st = base + t.h[i].step; if (t.h[i].step < per && st < L) v[st] = (u8)Clamp((int)t.h[i].vel, 1, 127); }
  u32 h = 2166136261u ^ (u32)L;
  for (int s = 0; s < L; s++) if (v[s]) { h = (h ^ (u32)s) * 16777619u; h = (h ^ v[s]) * 16777619u; }
  return h;
}
bool GenRandomTrack(int genre, int padType, int res, int fitLen, u32 notSig, u32& rng, GenTrack& out) {
  // 10.67: a track made afresh for a pad of this kind, from the kinds of sound the genre's patterns use that fit it
  const GMRole* cand[ST_COUNT];
  unsigned short w[ST_COUNT];
  int nc = 0;
  for (int i = 0; i < kModelN && nc < ST_COUNT; i++)
    if (kGenModel[i].genre == genre && GenTypeFits(padType, kGenModel[i].role)) { cand[nc] = &kGenModel[i]; w[nc] = Max(1, (int)kGenModel[i].n); nc++; }
  if (!nc) return false;
  for (int attempt = 0; attempt < 24; attempt++) {
    const GMRole* M = cand[Max(0, Pick(w, nc, rng))];
    GenTrack t;
    if (!MakeTrack(*M, rng, nullptr, nullptr, t, res)) continue;
    if (res >= 0 && !GenFit(t, t.res, res)) continue;
    if (fitLen > 0 && t.len < fitLen && (t.len <= 0 || fitLen % t.len)) continue;
    if (fitLen > 0 && t.len > fitLen) { bool in = false; for (int i = 0; i < t.n && !in; i++) in = t.h[i].step < fitLen; if (!in) continue; }
    if ((fitLen > 0 ? GenTrackSigAt(t, Min(fitLen, Pattern::kMaxSteps)) : GenTrackSig(t)) == notSig) continue;
    out = t;
    return true;
  }
  return false;
}

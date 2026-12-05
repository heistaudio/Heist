// Small base library. The Windows build has no C++ standard library (it links only the C runtime), so the
// plug-in uses these instead of std::vector / std::string. Same code on Windows and Linux.
// Rule: no global objects with constructors (a plug-in DLL does not run them on Windows).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#ifdef _WIN32
// no C++ runtime on Windows: placement new declared here, operator new/delete defined in base.cpp
inline void* operator new(size_t, void* p) noexcept { return p; }
inline void* operator new[](size_t, void* p) noexcept { return p; }
#else
#include <new>
#endif

typedef unsigned char u8;
typedef unsigned short u16;
typedef uint32_t u32;
typedef int32_t i32;
typedef int64_t i64;

template <class T> inline T Min(T a, T b) { return a < b ? a : b; }
template <class T> inline T Max(T a, T b) { return a > b ? a : b; }
template <class T> inline T Clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }
template <class T> inline void Swap(T& a, T& b) { T t = a; a = b; b = t; }
inline float Lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float DbToGain(float db) { return db <= -96.f ? 0.f : powf(10.f, db / 20.f); }
inline float GainToDb(float g) { return g <= 0.0000158f ? -96.f : 20.f * log10f(g); }
// 10.61 (measured: a sine pitched by Tune, Octave, Fine, pad Pitch and modulation, each alone and together):
// a sample's playback rate for a pitch in semitones is not 2^(semitones / 12) exactly - all the pitch is summed, the nearest
// octave taken (ties to even) and the rest of the octave read off a cubic, so octaves are exact and a half octave up is
// ~7 cents flat (+6 plays as +5.932, +3 as +2.983, -5 as -5.001). Whole octaves (and 0) give exactly 2^n.
inline double PitchRatio(double semis) {
  float x = (float)Clamp(semis, -1200.0, 1200.0) / 12.f;
  float m = floorf(x), d = x - m;
  if (d > 0.5f || (d == 0.5f && fmodf(m, 2.f) != 0.f)) m += 1.f;   // nearest, ties to even (whatever the FPU's rounding mode)
  if (x == m) return ldexp(1.0, (int)m);
  double t = (double)(x - m) + 1.0;
  return ldexp(0.5 * (1.0 + t * (0.6960656421638072 + t * (0.224494337302845 + t * 0.07944023841053369))), (int)m);
}
static const float kPi = 3.14159265358979f;

// growable array of plain or movable objects
[[noreturn]] void VecNoMemory();   // 10.75: a list that can't grow (see Vec::push)
template <class T> struct Vec {
  T* d = nullptr;
  int n = 0, cap = 0;
  Vec() {}
  Vec(const Vec& o) { *this = o; }
  Vec& operator=(const Vec& o) {
    if (this == &o) return *this;
    if (o.n > cap) {   // (10.75: a new buffer of just the size, the old one freed after)
      T* nd = (T*)malloc(sizeof(T) * (size_t)(o.n > 0 ? o.n : 1));
      if (!nd) VecNoMemory();
      clear();
      free(d);
      d = nd;
      cap = o.n;
    } else clear();
    for (int i = 0; i < o.n; i++) new (&d[i]) T(o.d[i]);
    n = o.n;
    return *this;
  }
  ~Vec() { clear(); free(d); }
  bool reserve(int c) {   // (10.74: false when there's no memory - and it stays as it was)
    if (c <= cap) return true;
    long long nc = cap ? cap : 8;
    while (nc < c) nc *= 2;
    if (nc > 0x7FFFFFFF) nc = 0x7FFFFFFF;
    T* nd = (T*)malloc(sizeof(T) * (size_t)nc);
    if (!nd) return false;
    for (int i = 0; i < n; i++) { new (&nd[i]) T(d[i]); d[i].~T(); }
    free(d);
    d = nd;
    cap = (int)nc;
    return true;
  }
  // 10.75: push / add / a copy with no memory left stop Heist at once (VecNoMemory). Skipping the item quietly let lists
  // filled side by side fall out of step - wrong data saved, files written broken; before 10.75 they wrote past the
  // buffer. Code that can go on without memory asks reserve() first (it says false and changes nothing)
  void push(const T& v) { if (!reserve(n + 1)) VecNoMemory(); new (&d[n]) T(v); n++; }
  T& add() { if (!reserve(n + 1)) VecNoMemory(); new (&d[n]) T(); return d[n++]; }
  void swapWith(Vec& o) { T* td = d; int tn = n, tc = cap; d = o.d; n = o.n; cap = o.cap; o.d = td; o.n = tn; o.cap = tc; }   // (10.75: no copy, can't fail)
  void pop() { if (n > 0) { n--; d[n].~T(); } }
  void removeAt(int i) {
    if (i < 0 || i >= n) return;
    for (int k = i; k < n - 1; k++) d[k] = d[k + 1];
    pop();
  }
  void insertAt(int i, const T& v) {
    push(v);
    for (int k = n - 1; k > i; k--) d[k] = d[k - 1];
    d[i] = v;
  }
  void clear() { for (int i = 0; i < n; i++) d[i].~T(); n = 0; }
  T& operator[](int i) { return d[i]; }
  const T& operator[](int i) const { return d[i]; }
  T& last() { return d[n - 1]; }
  int size() const { return n; }
  T* begin() { return d; }
  T* end() { return d + n; }
};

// UTF-8 string
struct Str {
  char* s = nullptr;
  int len = 0;
  Str() {}
  Str(const char* c) { set(c); }
  Str(const Str& o) { set(o.c()); }
  Str& operator=(const Str& o) { if (this != &o) set(o.c()); return *this; }
  Str& operator=(const char* c) { set(c); return *this; }
  ~Str() { free(s); }
  void set(const char* c, int n = -1) {
    if (!c) c = "";
    if (n < 0) n = (int)strlen(c);
    char* ns = (char*)malloc(n + 1);
    memcpy(ns, c, n);
    ns[n] = 0;
    free(s);
    s = ns;
    len = n;
  }
  const char* c() const { return s ? s : ""; }
  bool empty() const { return len == 0; }
  void append(const char* c, int n = -1) {
    if (n < 0) n = (int)strlen(c);
    char* ns = (char*)malloc(len + n + 1);
    if (len) memcpy(ns, s, len);
    memcpy(ns + len, c, n);
    ns[len + n] = 0;
    free(s);
    s = ns;
    len += n;
  }
  Str& operator+=(const char* c) { append(c); return *this; }
  bool operator==(const char* c) const { return strcmp(this->c(), c) == 0; }
  static Str fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
};

// atomics (compiler builtins; same on both platforms)
template <class T> inline T AtomicLoad(const T* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
template <class T> inline void AtomicStore(T* p, T v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
template <class T> inline T AtomicAdd(T* p, T v) { return __atomic_add_fetch(p, v, __ATOMIC_ACQ_REL); }
// 10.30: a new starting point for the dice (each copy of Heist, each modulator) - from the clock and a call count
u32 FreshSeed();

// files
bool ReadWholeFile(const char* path, Vec<u8>& out);
bool WriteWholeFile(const char* path, const void* data, size_t n);
bool ReadFileHead(const char* path, Vec<u8>& out, int maxBytes, long long* size);   // 9.28
bool RemoveFile(const char* path);
bool AppendToFile(const char* path, const char* text, long maxSize);   // starts the file over once it is bigger than maxSize
const char* PathFileName(const char* path);
double NowSeconds();
// 10.58: a long load's "still working" tick (the loading panel can appear during one long sample), on the thread that
// started the load only (a load on any other thread never draws)
extern void (*gLoadTick)(void* ctx);
extern void* gLoadTickCtx;
extern unsigned long long gLoadTickThread;
unsigned long long CurThreadId();
inline void LoadTick() { if (gLoadTick && CurThreadId() == gLoadTickThread) gLoadTick(gLoadTickCtx); }
void SleepMs(int ms);   // 9.27

// 9.53: a knob's travel (0..1) <-> its value. curve 1: linear; curve > 0: n^curve; kCurveCubicDb: a dB value on a fader's
// cubic amplitude law (the design's Voice Gain: mx dB at the top, mn = off at the bottom)
static const float kCurveCubicDb = -3.f;
inline float KnobValToN(float v, float mn, float mx, float curve) {
  if (curve == kCurveCubicDb) return v <= mn + 0.05f ? 0.f : (v >= mx ? 1.f : powf(10.f, (v - mx) / 60.f));
  float n = (v - mn) / (mx - mn);
  n = n < 0.f ? 0.f : n > 1.f ? 1.f : n;
  return curve == 1.f ? n : powf(n, 1.f / curve);
}
inline float KnobNToVal(float n, float mn, float mx, float curve) {
  n = n < 0.f ? 0.f : n > 1.f ? 1.f : n;
  if (curve == kCurveCubicDb) { if (n <= 0.0005f) return mn; float v = mx + 60.f * log10f(n); return v < mn ? mn : v; }
  return mn + (mx - mn) * (curve == 1.f ? n : powf(n, curve));
}

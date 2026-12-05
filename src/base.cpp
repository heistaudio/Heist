#include "base.h"
#include <stdarg.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#include <pthread.h>
#endif

void (*gLoadTick)(void* ctx) = nullptr;
void* gLoadTickCtx = nullptr;
unsigned long long gLoadTickThread = 0;
unsigned long long CurThreadId() {
#ifdef _WIN32
  return (unsigned long long)GetCurrentThreadId();
#else
  return (unsigned long long)pthread_self();
#endif
}

#ifdef _WIN32
void* operator new(size_t n) { return malloc(n ? n : 1); }
void* operator new[](size_t n) { return malloc(n ? n : 1); }
void operator delete(void* p) noexcept { free(p); }
void operator delete[](void* p) noexcept { free(p); }
void operator delete(void* p, size_t) noexcept { free(p); }
void operator delete[](void* p, size_t) noexcept { free(p); }
extern "C" void __cxa_pure_virtual() { abort(); }
extern "C" int atexit(void (*)(void)) { return 0; }   // no static destructors to register
#endif

void VecNoMemory() { abort(); }   // 10.75: (a clean stop, not a write past a buffer)

Str Str::fmt(const char* f, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, f);
  int n = vsnprintf(buf, sizeof(buf), f, ap);
  va_end(ap);
  if (n < (int)sizeof(buf)) return Str(buf);
  char* big = (char*)malloc((size_t)n + 1);   // 9.28: longer than 1 KB (shortlists, saved searches)
  va_start(ap, f);
  vsnprintf(big, (size_t)n + 1, f, ap);
  va_end(ap);
  Str s(big);
  free(big);
  return s;
}

#ifdef _WIN32
// paths are UTF-8 inside the plug-in; Windows file APIs get UTF-16
static wchar_t* Widen(const char* s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
  wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * (n + 1));
  MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}
static FILE* OpenFile(const char* path, const char* mode) {
  wchar_t* w = Widen(path);
  wchar_t m[8] = {0};
  for (int i = 0; mode[i] && i < 7; i++) m[i] = mode[i];
  FILE* f = _wfopen(w, m);
  free(w);
  return f;
}
#else
static FILE* OpenFile(const char* path, const char* mode) { return fopen(path, mode); }
#endif

bool ReadWholeFile(const char* path, Vec<u8>& out) {
  FILE* f = OpenFile(path, "rb");
  if (!f) return false;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (n < 0) { fclose(f); return false; }
  out.clear();
  if (n > 0x7FFFFFF0L || !out.reserve((int)n + 1)) { fclose(f); return false; }   // (10.75: no memory)
  out.n = (int)fread(out.d, 1, n, f);
  fclose(f);
  return out.n == n;
}

// 9.28: the first maxBytes of a file (and its size) - audio lengths for the Browser's search without loading the sound
bool ReadFileHead(const char* path, Vec<u8>& out, int maxBytes, long long* size) {
  FILE* f = OpenFile(path, "rb");
  if (!f) return false;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size) *size = n;
  int want = (int)(n < maxBytes ? n : maxBytes);
  out.clear();
  if (!out.reserve(want + 1)) { fclose(f); return false; }   // (10.75: no memory)
  out.n = (int)fread(out.d, 1, Max(0, want), f);
  fclose(f);
  return true;
}
bool RemoveFile(const char* path) {
#ifdef _WIN32
  wchar_t* w = Widen(path);
  bool ok = _wremove(w) == 0;
  free(w);
  return ok;
#else
  return remove(path) == 0;
#endif
}
bool WriteWholeFile(const char* path, const void* data, size_t n) {
  FILE* f = OpenFile(path, "wb");
  if (!f) return false;
  size_t w = fwrite(data, 1, n, f);
  fclose(f);
  return w == n;
}

bool AppendToFile(const char* path, const char* text, long maxSize) {
  FILE* f = OpenFile(path, "ab");
  if (!f) return false;
  fseek(f, 0, SEEK_END);
  if (ftell(f) > maxSize) { fclose(f); f = OpenFile(path, "wb"); if (!f) return false; }
  fputs(text, f);
  fclose(f);
  return true;
}

const char* PathFileName(const char* path) {
  const char* p = path;
  for (const char* c = path; *c; c++)
    if (*c == '/' || *c == '\\') p = c + 1;
  return p;
}

void SleepMs(int ms) {
#ifdef _WIN32
  Sleep((DWORD)ms);
#else
  struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L};
  nanosleep(&t, nullptr);
#endif
}
double NowSeconds() {
#ifdef _WIN32
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return (double)c.QuadPart / (double)f.QuadPart;
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec * 1e-9;
#endif
}

// 10.30: the dice (probability, variance, the Random source, Sample And Hold ...) used to start from fixed numbers, so
// every new copy of Heist rolled the same "random" steps. Now each starts from the clock and a call count (each call
// differs), mixed.
u32 FreshSeed() {
  static u32 calls = 0;
  double t = NowSeconds();
  unsigned long long x = 0;
  memcpy(&x, &t, sizeof x);
  x ^= (unsigned long long)time(nullptr) << 20;
  x ^= (unsigned long long)AtomicAdd(&calls, 1u) * 0x9E3779B97F4A7C15ull ^ (unsigned long long)(uintptr_t)&calls;
  x += 0x9E3779B97F4A7C15ull; x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull; x = (x ^ (x >> 27)) * 0x94D049BB133111EBull; x ^= x >> 31;
  u32 r = (u32)(x ^ (x >> 32));
  return r ? r : 0x1234567u;   // (xorshift dice must never start at 0)
}

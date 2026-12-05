// WAV / AIFF reader: PCM 8/16/24/32-bit, IEEE float 32/64, WAVE_FORMAT_EXTENSIBLE; AIFF and AIFF-C (NONE/sowt/fl32).
#include "engine.h"
#include "rex.h"

Sample::~Sample() {
  if (ch[1] && ch[1] != ch[0]) free(ch[1]);
  free(ch[0]);
}

static u32 rd32le(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }
static int rd16le(const u8* p) { return p[0] | (p[1] << 8); }
static u32 rd32be(const u8* p) { return ((u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
static int rd16be(const u8* p) { return (p[0] << 8) | p[1]; }

// 80-bit IEEE extended (AIFF sample rate)
static double rdExt(const u8* p) {
  int expon = ((p[0] & 0x7F) << 8) | p[1];
  u32 hi = rd32be(p + 2), lo = rd32be(p + 6);
  if (expon == 0 && hi == 0 && lo == 0) return 0;
  double f = ldexp((double)hi, expon - 16383 - 31) + ldexp((double)lo, expon - 16383 - 63);
  return (p[0] & 0x80) ? -f : f;
}

// decode interleaved frames into planar float (first two channels)
static const size_t kTickFrames = (size_t)1 << 18;   // 10.58: a load tick every ~6 s of audio decoded
static bool Decode(Sample* s, const u8* data, size_t bytes, int chans, int bits, bool isFloat, bool bigEndian) {
  int bps = bits / 8;
  if (chans < 1 || chans > 64 || bps < 1 || bps > 8 || (bits % 8)) return false;
  if (isFloat && bits != 32 && bits != 64) return false;
  size_t frames = bytes / (size_t)(bps * chans);
  if (frames == 0 || frames > (size_t)1 << 30) return false;
  s->frames = (int)frames;
  s->channels = chans;
  int outc = chans >= 2 ? 2 : 1;
  for (int c = 0; c < outc; c++) s->ch[c] = (float*)malloc(sizeof(float) * frames);
  if (outc == 1) s->ch[1] = s->ch[0];
  if (!s->ch[0] || !s->ch[1]) return false;
  // 10.45: the usual files (16 / 24-bit PCM, 32-bit float, little-endian) in plain loops - the same values as below
  if (!bigEndian && (bits == 16 || bits == 24 || (bits == 32 && isFloat))) {
    const size_t stride = (size_t)bps * chans;
    for (int c = 0; c < outc; c++) {
      float* o = s->ch[c];
      for (size_t i0 = 0; i0 < frames; i0 += kTickFrames) {   // (10.58: in pieces, a load tick between)
        const size_t i1 = Min(frames, i0 + kTickFrames);
        const u8* p = data + (size_t)c * bps + i0 * stride;
        if (bits == 16)
          for (size_t i = i0; i < i1; i++, p += stride) o[i] = (int16_t)(p[0] | (p[1] << 8)) / 32768.f;
        else if (bits == 24)
          for (size_t i = i0; i < i1; i++, p += stride) o[i] = ((i32)((p[2] << 24) | (p[1] << 16) | (p[0] << 8)) >> 8) / 8388608.f;
        else
          for (size_t i = i0; i < i1; i++, p += stride) { float v; memcpy(&v, p, 4); o[i] = v == v ? v : 0.f; }
        LoadTick();
      }
    }
    return true;
  }
  for (size_t i = 0; i < frames; i++) {
    if (!(i & (kTickFrames - 1))) LoadTick();
    for (int c = 0; c < outc; c++) {
      const u8* p = data + (i * chans + c) * bps;
      float v = 0;
      if (isFloat) {
        if (bits == 32) {
          u32 u = bigEndian ? rd32be(p) : rd32le(p);
          memcpy(&v, &u, 4);
        } else if (bits == 64) {
          u8 b[8];
          for (int k = 0; k < 8; k++) b[k] = bigEndian ? p[7 - k] : p[k];
          double d;
          memcpy(&d, b, 8);
          v = (float)d;
        }
      } else if (bits == 8) {
        v = bigEndian ? (float)(int8_t)p[0] / 128.f : ((int)p[0] - 128) / 128.f;   // WAV 8-bit is unsigned
      } else if (bits == 16) {
        v = (int16_t)(bigEndian ? rd16be(p) : rd16le(p)) / 32768.f;
      } else if (bits == 24) {
        i32 x = bigEndian ? ((p[0] << 24) | (p[1] << 16) | (p[2] << 8)) : ((p[2] << 24) | (p[1] << 16) | (p[0] << 8));
        v = (x >> 8) / 8388608.f;
      } else if (bits == 32) {
        v = (i32)(bigEndian ? rd32be(p) : rd32le(p)) / 2147483648.f;
      }
      if (!(v == v)) v = 0;   // NaN guard
      s->ch[c][i] = v;
    }
  }
  return true;
}

static void MakePeaks(Sample* s) {
  for (int k = 0; k < Sample::kPeaks; k++) {
    int a = (int)((i64)s->frames * k / Sample::kPeaks), b = (int)((i64)s->frames * (k + 1) / Sample::kPeaks);
    if (b <= a) b = a + 1;
    float mn = 0, mx = 0;
    const float* l = s->ch[0];
    const float* r = s->ch[1];
    int e = Min(b, s->frames);
    if (r != l)
      for (int i = a; i < e; i++) { float v = 0.5f * (l[i] + r[i]); mn = v < mn ? v : mn; mx = v > mx ? v : mx; }
    else
      for (int i = a; i < e; i++) { float v = l[i]; mn = v < mn ? v : mn; mx = v > mx ? v : mx; }
    s->peakMin[k] = mn;
    s->peakMax[k] = mx;
  }
}

static bool ParseWav(Sample* s, const u8* d, size_t n) {
  if (n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) return false;
  int fmt = 0, chans = 0, bits = 0;
  u32 rate = 0;
  const u8* data = nullptr;
  size_t dataLen = 0;
  size_t p = 12;
  while (p + 8 <= n) {
    u32 sz = rd32le(d + p + 4);
    const u8* body = d + p + 8;
    size_t avail = n - (p + 8);
    if (!memcmp(d + p, "fmt ", 4) && sz >= 16 && avail >= 16) {
      fmt = rd16le(body);
      chans = rd16le(body + 2);
      rate = rd32le(body + 4);
      bits = rd16le(body + 14);
      if (fmt == 0xFFFE && sz >= 26 && avail >= 26) fmt = rd16le(body + 24);   // extensible: subformat GUID
    } else if (!memcmp(d + p, "data", 4)) {
      data = body;
      dataLen = sz > avail ? avail : sz;   // tolerate truncated files / bogus sizes
    }
    if ((size_t)sz > avail) break;
    p += 8 + (size_t)sz + (sz & 1);
  }
  if (!data || !chans || !bits || (fmt != 1 && fmt != 3)) return false;
  s->rate = rate ? rate : 44100;
  return Decode(s, data, dataLen, chans, bits, fmt == 3, false);
}

static bool ParseAiff(Sample* s, const u8* d, size_t n) {
  if (n < 12 || memcmp(d, "FORM", 4)) return false;
  bool aifc = !memcmp(d + 8, "AIFC", 4);
  if (!aifc && memcmp(d + 8, "AIFF", 4)) return false;
  int chans = 0, bits = 0;
  double rate = 44100;
  bool isFloat = false, little = false;
  const u8* data = nullptr;
  size_t dataLen = 0;
  size_t p = 12;
  while (p + 8 <= n) {
    u32 sz = rd32be(d + p + 4);
    const u8* body = d + p + 8;
    size_t avail = n - (p + 8);
    if (!memcmp(d + p, "COMM", 4) && avail >= 18) {
      chans = rd16be(body);
      bits = rd16be(body + 6);
      rate = rdExt(body + 8);
      if (aifc && avail >= 22) {
        if (!memcmp(body + 18, "sowt", 4)) little = true;
        else if (!memcmp(body + 18, "fl32", 4) || !memcmp(body + 18, "FL32", 4)) isFloat = true;
        else if (memcmp(body + 18, "NONE", 4)) return false;
      }
    } else if (!memcmp(d + p, "SSND", 4) && avail >= 8) {
      size_t off = rd32be(body);
      if (off <= avail - 8) {
        data = body + 8 + off;
        size_t len = sz >= 8 + off ? sz - 8 - off : 0;
        size_t room = avail - 8 - off;
        dataLen = len > room ? room : len;
      }
    }
    if ((size_t)sz > avail) break;
    p += 8 + (size_t)sz + (sz & 1);
  }
  if (!data || !chans || !bits) return false;
  s->rate = rate > 0 ? rate : 44100;
  bits = (bits + 7) / 8 * 8;
  return Decode(s, data, dataLen, chans, bits, isFloat, !little);
}

Sample* LoadSampleFile(const char* path, Str* err) {
  Vec<u8> buf;
  if (!ReadWholeFile(path, buf)) { if (err) *err = "Can't read the file"; return nullptr; }
  LoadTick();   // 10.58
  Sample* s = new Sample();
  Str rexWhy;
  RexLoop rl;
  if (IsRexFile(path) && RexRead(buf.d, buf.n, &rl, &rexWhy)) {   // 10.73: a REX loop - its audio, and the slicing it carries
    s->ch[0] = rl.ch[0];
    s->ch[1] = rl.ch[1];
    s->frames = rl.frames;
    s->channels = rl.channels;
    s->rate = rl.rate;
    s->rex = true;
    s->rexA = rl.loopA;
    s->rexB = rl.loopB;
    s->rexBeats = rl.beats;
    s->rexBpm = rl.bpm;
    s->rexSlices = rl.slices;
    s->rexPoints = rl.points;
  } else {   // (a WAV / AIFF - also one named as a REX loop)
    bool ok = ParseWav(s, buf.d, buf.n) || ParseAiff(s, buf.d, buf.n);
    if (!ok || s->frames <= 0) {
      if (err) *err = IsRexFile(path) ? rexWhy : Str("Not a WAV / AIFF file this can read");
      delete s;
      return nullptr;
    }
  }
  static int serialCounter = 0;   // plain int: constant-initialised, no constructor needed
  s->serial = ++serialCounter;
  if (!(s->rate >= 1000 && s->rate <= 1000000)) s->rate = 44100;   // nonsense rate in the header
  s->path = path;
  const char* fn = PathFileName(path);
  const char* dot = strrchr(fn, '.');
  s->name.set(fn, dot ? (int)(dot - fn) : -1);
  LoadTick();
  MakePeaks(s);
  LoadTick();
  return s;
}

// 9.27: audio export - a 24-bit stereo WAV
bool WriteWav24(const char* path, const float* L, const float* R, int frames, int rate) {   // R null: mono (9.30)
  int ch = R ? 2 : 1;
  Vec<u8> b;
  size_t data = (size_t)frames * 3 * ch;
  if (frames < 0 || data > 0x7FFFFF00u || !b.reserve((int)(44 + data))) return false;   // (10.75: too big for a WAV / no memory)
  auto put = [&](const void* p, int n) { const u8* c = (const u8*)p; for (int i = 0; i < n; i++) b.push(c[i]); };
  auto u32le = [&](u32 v) { u8 t[4] = {(u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24)}; put(t, 4); };
  auto u16le = [&](int v) { u8 t[2] = {(u8)v, (u8)(v >> 8)}; put(t, 2); };
  put("RIFF", 4); u32le((u32)(36 + data)); put("WAVE", 4);
  put("fmt ", 4); u32le(16); u16le(1); u16le(ch); u32le((u32)rate); u32le((u32)rate * 3 * ch); u16le(3 * ch); u16le(24);
  put("data", 4); u32le((u32)data);
  u8* o = b.d + b.n;
  for (int i = 0; i < frames; i++) {
    const float* c[2] = {L, R};
    for (int k = 0; k < ch; k++) {
      float x = c[k][i];
      x = x > 1.f ? 1.f : x < -1.f ? -1.f : x;
      int v = (int)lrintf(x * 8388607.f);
      *o++ = (u8)v; *o++ = (u8)(v >> 8); *o++ = (u8)(v >> 16);
    }
  }
  b.n += (int)data;
  return WriteWholeFile(path, b.d, b.n);
}

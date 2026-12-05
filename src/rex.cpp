// REX loops - see rex.h. Adapted from VelociLoops (public domain): its DWOP decoder, REX2 chunk reader, slice list
// (the boundaries ReCycle shows, the leading slice it makes up) and the legacy AIFF-based .rex / .rcy reader.
#include "rex.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

namespace {

const int kPPQ = 15360;   // REX ticks per quarter note

inline int32_t ClampI32(int64_t v) { return v > 2147483647LL ? 2147483647 : v < -2147483647LL - 1 ? (int32_t)(-2147483647 - 1) : (int32_t)v; }
inline int32_t AddI32(int32_t a, int32_t b) { return ClampI32((int64_t)a + b); }
inline int32_t SubI32(int32_t a, int32_t b) { return ClampI32((int64_t)a - b); }
inline uint32_t Be32(const u8* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
inline uint16_t Be16(const u8* p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }

// ---- DWOP: a per-sample adaptive predictor, its residuals Rice-like coded in 32-bit big-endian words
struct Dwop {
  int32_t dl[2][5];
  uint32_t av[2][5];
  uint32_t cw = 0;
  int32_t bl = 0;
  const u8* in = nullptr;
  const u8* end = nullptr;   // (whole words only)
  bool eof = false;
  Dwop(const u8* data, size_t size) {
    for (int c = 0; c < 2; c++) for (int i = 0; i < 5; i++) { dl[c][i] = 0; av[c][i] = 2560; }
    in = data;
    end = data + size / 4 * 4;
  }
  bool word(uint32_t* w) {
    if (in >= end) { eof = true; return false; }
    *w = Be32(in);
    in += 4;
    return true;
  }
  bool bit() {
    const int32_t before = bl--;
    if (before - 1 < 0) {
      if (!word(&cw)) return false;
      bl = 0x1f;
    }
    const bool b = (int32_t)cw < 0;
    cw <<= 1;
    return b;
  }
  uint32_t bits(int n) {
    if (n <= 0 || n > 31) { eof = true; return 0; }
    uint32_t r = cw >> (32 - n);
    cw <<= n;
    const int32_t before = bl;
    bl -= n;
    if (before - n < 0) {
      uint32_t next;
      if (!word(&next)) return r;
      bl += 32;
      r |= next >> bl;
      cw = next << (32 - bl);
    }
    return r;
  }
  static void adjust(uint32_t step, uint32_t& j, int32_t& rb) {
    if (step < j) {
      for (uint32_t jt = j >> 1; step < jt; jt >>= 1) { j = jt; --rb; }
    } else {
      while (step >= j) {
        const uint32_t prev = j;
        j <<= 1;
        ++rb;
        if (j <= prev) { j = prev; break; }
      }
    }
  }
  static int32_t predict(int idx, int32_t s, int32_t* d) {
    switch (idx) {
      case 0: { const int32_t t0 = SubI32(s, d[0]), t1 = SubI32(t0, d[1]), t2 = SubI32(t1, d[2]); d[4] = SubI32(t2, d[3]); d[3] = t2; d[2] = t1; d[1] = t0; d[0] = s; return s; }
      case 1: { const int32_t t1 = SubI32(s, d[1]), t2 = SubI32(t1, d[2]), n0 = AddI32(d[0], s); d[4] = SubI32(t2, d[3]); d[3] = t2; d[2] = t1; d[1] = s; d[0] = n0; return n0; }
      case 2: { const int32_t n1 = AddI32(d[1], s), n0 = AddI32(d[0], n1), t = SubI32(s, d[2]); d[4] = SubI32(t, d[3]); d[3] = t; d[2] = s; d[1] = n1; d[0] = n0; return n0; }
      case 3: { const int32_t n2 = AddI32(d[2], s), n1 = AddI32(d[1], n2), n0 = AddI32(d[0], n1); d[4] = SubI32(s, d[3]); d[3] = s; d[2] = n2; d[1] = n1; d[0] = n0; return n0; }
      default: { const int32_t n3 = AddI32(d[3], s), n2 = AddI32(d[2], n3), n1 = AddI32(d[1], n2), n0 = AddI32(d[0], n1); d[4] = s; d[3] = n3; d[2] = n2; d[1] = n1; d[0] = n0; return n0; }
    }
  }
  static void average(uint32_t* a, const int32_t* d) {
    for (int i = 0; i < 5; i++) a[i] = a[i] + (uint32_t)(d[i] ^ (d[i] >> 31)) - (a[i] >> 5);
  }
  // one value of channel c (twice the sample); false at the end of the data
  bool value(int c, uint32_t& j, int32_t& rb, int32_t* out2x) {
    uint32_t* a = av[c];
    uint32_t minA = a[0];
    int idx = 0;
    for (int i = 1; i < 5; i++) if (a[i] < minA) { minA = a[i]; idx = i; }
    uint32_t step = ((minA * 3u) + 36u) >> 7, sum = 0;
    int zeros = 7;
    for (;;) {
      const bool b = bit();
      if (eof) return false;
      if (b) break;
      if (step > 0 && sum > 0xFFFFFFFFu - step) { eof = true; return false; }
      sum += step;
      if (--zeros == 0) { step <<= 2; zeros = 7; }
    }
    adjust(step, j, rb);
    uint32_t rem = rb > 0 ? bits(rb) : 0;
    if (eof) return false;
    const int64_t thresh = (int64_t)j - (int64_t)step;
    if ((int64_t)rem - thresh >= 0) {
      const uint32_t extra = bits(1);
      if (eof) return false;
      rem = rem * 2u - (uint32_t)thresh + extra;
    }
    const uint32_t code = rem + sum;
    const int32_t s2x = -(int32_t)(code & 1u) ^ (int32_t)code;
    *out2x = predict(idx, s2x, dl[c]);
    average(a, dl[c]);
    return true;
  }
  static int32_t clampSample(int64_t v, int bits) {
    const int32_t hi = bits == 24 ? 8388607 : 32767, lo = bits == 24 ? -8388608 : -32768;
    return v > hi ? hi : v < lo ? lo : (int32_t)v;
  }
  // frames x channels (interleaved) into out; false if the data ran out first
  bool decode(int channels, uint32_t frames, int32_t* out, int bits) {
    for (int c = 0; c < 2; c++) for (int i = 0; i < 5; i++) dl[c][i] *= 2;
    uint32_t j[2] = {2, 2};
    int32_t rb[2] = {0, 0};
    bool ok = true;
    for (uint32_t f = 0; f < frames && ok; f++) {
      int32_t v[2] = {0, 0};
      for (int c = 0; c < channels && ok; c++) ok = value(c, j[c], rb[c], &v[c]);
      if (!ok) break;
      if (channels == 1) out[f] = clampSample(v[0] >> 1, bits);
      else {
        out[f * 2] = clampSample(v[0] >> 1, bits);
        out[f * 2 + 1] = clampSample(((int64_t)v[0] + v[1]) >> 1, bits);   // (the second channel is coded as a difference)
      }
    }
    for (int c = 0; c < 2; c++) for (int i = 0; i < 5; i++) dl[c][i] >>= 1;
    return ok;
  }
};

struct Slice {
  uint32_t start = 0, length = 0;
  uint32_t ppq16 = 0;   // (an old .rex: where it plays, in its 16-tick units)
  uint16_t points = 0x7fff;
  bool selected = false, muted = false, locked = false;
};

struct Reader {
  const u8* d;
  size_t n;
  Str err;
  bool failed = false;
  bool head = false;   // only the file's start is here (a length from SINF): a chunk running past it ends the reading
  // what the chunks say
  int channels = 1, rate = 44100, bitDepth = 16;
  uint32_t total = 0, loopA = 0, loopB = 0;
  int64_t ppqLength = (int64_t)kPPQ * 4;
  int sigNum = 4, sigDen = 4;
  uint16_t gain = 1000;
  u8 sensitivity = 0;
  bool haveSinf = false, haveGlob = false;
  Vec<Slice> slices;
  size_t sdat = 0, sdatSize = 0;
  bool haveSdat = false;
  int32_t* pcm = nullptr;   // interleaved
  Reader(const u8* data, size_t size) : d(data), n(size) {}
  ~Reader() { free(pcm); }
  bool fail(const char* why) { if (!failed) { failed = true; err = why; } return false; }

  // ---- REX2: an IFF "CAT " of chunks
  void parseIFF(size_t off, size_t end, int depth = 0) {
    if (depth > 4) { fail("The file is broken"); return; }   // (real files nest one level; a deep nest ran the stack out)
    while (off + 8 < end && off + 8 < n && !failed) {
      const u8* id = d + off;
      const uint32_t sz = Be32(d + off + 4);
      off += 8;
      if (off + sz > n) {
        if (head && !memcmp(id, "CAT ", 4) && sz >= 4) parseIFF(off + 4, n, depth + 1);   // (the start of it)
        if (!head) fail("The file is cut short");
        return;
      }
      const u8* p = d + off;
      if (!memcmp(id, "HEAD", 4)) {
        if (sz < 6 || Be32(p) != 0x490cf18du || p[4] != 0xbc) fail("Not a REX file this can read");
        else if (p[5] > 0x03) fail("A newer REX file than this can read");
      } else if (!memcmp(id, "GLOB", 4)) {
        if (sz < 22) { fail("The file is cut short"); return; }
        const uint16_t bars = Be16(p + 4);
        const u8 beats = p[6];
        sigNum = p[7];
        sigDen = p[8];
        sensitivity = p[9];
        const uint32_t tempo = Be32(p + 16);
        if (tempo < 20000u || tempo > 450000u) { fail("The file's tempo makes no sense"); return; }
        const int num = sigNum > 0 ? sigNum : 4;
        const int64_t totalBeats = (int64_t)bars * num + beats;
        ppqLength = totalBeats > 0 ? totalBeats * kPPQ : (int64_t)4 * kPPQ;
        if (ppqLength > 2147483647LL) ppqLength = 2147483647LL;
        gain = Be16(p + 12);
        haveGlob = true;
      } else if (!memcmp(id, "SINF", 4)) {
        if (sz < 18) { off += sz + (sz & 1); continue; }
        channels = p[0];
        const u8 bd = p[1];
        rate = (int)Be32(p + 2);
        total = Be32(p + 6);
        loopA = Be32(p + 10);
        loopB = Be32(p + 14);
        bitDepth = bd == 5 ? 24 : 16;   // (16 and 24 bits; the rest the reader treats as 16)
        if (channels != 1 && channels != 2) channels = 1;
        haveSinf = true;
      } else if (!memcmp(id, "SLCE", 4)) {
        if (sz >= 10 && slices.n < 1024) {
          Slice s;
          s.start = Be32(p);
          s.length = Be32(p + 4);
          s.points = Be16(p + 8);
          const u8 fl = sz > 10 ? p[10] : 0;
          s.selected = (fl & 0x04) != 0;
          if (fl & 0x02) s.locked = true;
          else if (fl & 0x01) s.muted = true;
          slices.push(s);
        }
      } else if ((!memcmp(id, "SDAT", 4) || !memcmp(id, "DWOP", 4)) && !haveSdat) {
        sdat = off;
        sdatSize = sz;
        haveSdat = true;
      } else if (!memcmp(id, "CAT ", 4) && sz >= 4) {
        parseIFF(off + 4, off + sz, depth + 1);
      }
      off += sz;
      if (off & 1) off++;
    }
  }
  static uint16_t filterPoints(u8 sens) {
    const uint32_t s = sens > 99 ? 99u : sens;
    return (uint16_t)(0x7fffu - (s * 0x7fffu + 98u) / 99u);
  }
  // ReCycle's slice list: in order, the hidden analysis points left out, none past the loop's end; a slice made up
  // for the stretch from the loop's start to the first one
  void finalSlices() {
    for (int i = 1; i < slices.n; i++)   // (stable: equal starts keep their order)
      for (int k = i; k > 0 && slices[k].start < slices[k - 1].start; k--) Swap(slices[k], slices[k - 1]);
    Vec<Slice> out;
    const uint16_t fp = filterPoints(sensitivity);
    for (int i = 0; i < slices.n; i++) {
      const Slice& s = slices[i];
      if (loopB > loopA && s.start < total && s.start >= loopB) continue;
      const bool visible = s.length > 1 || s.selected || s.muted || s.locked || s.points > fp;
      if (visible) out.push(s);
    }
    if (out.n && loopB > loopA && out[0].start > loopA && out[0].start <= total) {
      Slice lead;
      lead.start = loopA;
      lead.selected = true;
      out.insertAt(0, lead);
    }
    slices = out;
  }
  bool readRex2() {
    parseIFF(12, n);
    if (failed) return false;
    finalSlices();
    if (!haveSdat || !sdatSize) return fail("The file has no audio");
    if (!haveSinf || total == 0) return fail("The file has no audio");
    if (rate < 1000 || rate > 1000000) return fail("The file's sample rate makes no sense");
    // every frame takes at least a bit per channel: more frames than that means a broken header
    if ((uint64_t)total * channels > (uint64_t)sdatSize * 8 || total > (uint64_t)rate * 600u) return fail("The file is broken (or a loop over 10 minutes)");
    pcm = (int32_t*)malloc((size_t)total * channels * sizeof(int32_t));
    if (!pcm) return fail("Not enough memory for this loop");
    Dwop dw(d + sdat, sdatSize);
    const uint32_t kChunk = 0x100000;   // (as the reference reader: the coder's state carries over, its step sizes restart)
    for (uint32_t done = 0; done < total;) {
      const uint32_t c = total - done < kChunk ? total - done : kChunk;
      if (!dw.decode(channels, c, pcm + (size_t)done * channels, bitDepth)) return fail("The file's audio is broken");
      done += c;
    }
    return true;
  }

  // ---- the older .rex / .rcy: an AIFF with the slices in an APPL chunk
  static int AiffRate(const u8* p) {
    const uint16_t ex = Be16(p);
    uint64_t m = 0;
    for (int i = 0; i < 8; i++) m = (m << 8) | p[2 + i];
    if (ex == 0 || m == 0 || (ex & 0x8000u)) return 0;
    const double v = ldexp((double)m, (int)(ex & 0x7fffu) - 16383 - 63);
    return v > 0 && v < 2147483647.0 ? (int)lround(v) : 0;
  }
  static int32_t SampleBE(const u8* p, int bits) {
    switch (bits) {
      case 8: return (int32_t)(int8_t)p[0] * 256;
      case 16: return (int16_t)Be16(p);
      case 24: { int32_t v = ((int32_t)p[0] << 16) | ((int32_t)p[1] << 8) | p[2]; if (v & 0x800000) v |= ~0xffffff; return v; }
      default: return (int32_t)Be32(p) >> 16;
    }
  }
  bool explicitPpq = false;
  uint32_t legacyPpq = 0, legacyFrames = 0;
  double legacySpp = 0;
  int32_t legacyTempo = 0;
  bool legacyTempoOk(const u8* p, uint32_t sz, bool recy) {
    const uint32_t o = recy ? 14u : 16u;
    if (sz < o + 4u) return false;
    const uint32_t v = Be32(p + o);
    if (v < 20000u || v > 450000u) return false;
    legacyTempo = (int32_t)v;
    return true;
  }
  void legacyRecySlices(const u8* p, uint32_t sz) {
    if (sz < 4u + 0xa0u) return;
    const u8* b = p + 4;
    const uint32_t bs = sz - 4u;
    if (Be32(b) != 0xd1daded0u) return;
    const uint16_t sens = Be16(b + 0x14);
    const uint32_t s = sens > 1000 ? 1000u : sens;
    const uint16_t fp = (uint16_t)(0x7fffu - (s * 0x7fffu + 999u) / 1000u);
    const uint16_t count = Be16(b + 0x9e);
    if (count == 0 || count > 1000 || bs < 0xa0u + (uint32_t)count * 8u) return;
    Vec<Slice> got;
    for (int i = 0; i < count; i++) {
      const u8* r = b + 0xa0u + (uint32_t)i * 8u;
      const u8 state = r[0] & 0x7f;
      const bool sel = (r[0] & 0x80) != 0;
      const uint16_t pts = Be16(r + 6);
      if (!sel && (state != 0 || pts <= fp)) continue;
      Slice x;
      x.start = Be32(r + 1);   // (bytes 1-4)
      x.length = 1;
      x.points = pts;
      x.selected = sel;
      x.locked = state == 1;
      x.muted = state == 2;
      got.push(x);
    }
    if (got.n) slices = got;
  }
  void legacyRexSlices(const u8* p, uint32_t sz) {
    if (sz < 4u + 0x3f8u) return;
    const u8* b = p + 4;
    const uint32_t bs = sz - 4u;
    if (Be32(b) != 0xd1d1d1dau) return;
    const uint32_t ppq = Be32(b + 6);
    if (ppq == 0 || ppq > 0xFFFFFFFFu / 16u) return;
    const uint16_t count = Be16(b + 0x0a);
    if (count == 0 || count > 1000 || bs < 0x3f8u + (uint32_t)count * 12u) return;
    Vec<Slice> got;
    Vec<uint32_t> pos, len;
    for (int i = 0; i < count; i++) {
      const u8* r = b + 0x3f8u + (uint32_t)i * 12u;
      const uint32_t st = Be32(r), ln = Be32(r + 4), q = Be32(r + 8);
      if (q > ppq) return;
      if (ln == 0) continue;
      Slice x;
      x.start = st;
      x.length = ln;
      x.ppq16 = q;
      x.selected = i == 0;
      got.push(x);
      pos.push(q);
      len.push(ln);
    }
    if (!got.n) return;
    double spp = 0;   // frames per tick, from the widest slice gap
    for (int i = 0; i < pos.n; i++) {
      uint32_t nx = ppq;
      for (int k = i + 1; k < pos.n; k++) if (pos[k] != pos[i]) { nx = pos[k]; break; }
      if (nx <= pos[i]) continue;
      const double v = (double)len[i] / (double)(nx - pos[i]);
      if (v > spp) spp = v;
    }
    if (spp <= 0) return;
    const double lf = spp * (double)ppq;
    if (!(lf > 0 && lf < 4294967295.0)) return;   // (a cast past uint32 was undefined)
    legacyPpq = ppq * 16u;
    legacySpp = spp;
    legacyFrames = (uint32_t)lf;
    explicitPpq = true;
    slices = got;
  }
  bool readLegacy() {
    int ch = 0, bits = 0, sr = 0;
    uint32_t frames = 0, markA = 0, markB = 0;
    bool comm = false, ssnd = false, haveA = false, haveB = false, app = false, tempoOk = false, lenSet = true;
    size_t ssndAt = 0, ssndSize = 0;
    const size_t formEnd = Min(n, (size_t)Be32(d + 4) + 8u);
    for (size_t off = 12; off + 8 <= formEnd && off + 8 <= n;) {
      const u8* id = d + off;
      const uint32_t sz = Be32(d + off + 4);
      const size_t pl = off + 8;
      if (pl + sz > n) break;
      const u8* p = d + pl;
      if (!memcmp(id, "COMM", 4) && sz >= 18) {
        ch = Be16(p); frames = Be32(p + 2); bits = Be16(p + 6); sr = AiffRate(p + 8); comm = true;
      } else if (!memcmp(id, "SSND", 4) && sz >= 8) {
        const size_t at = pl + 8u + Be32(p);
        if (at <= pl + sz && at <= n) { ssndAt = at; ssndSize = pl + sz - at; ssnd = true; }
      } else if (!memcmp(id, "MARK", 4) && sz >= 2) {
        uint32_t q = 2;
        const uint16_t cnt = Be16(p);
        for (int i = 0; i < cnt && q + 7 <= sz; i++) {
          const uint32_t mp = Be32(p + q + 2);
          const u8 nl = p[q + 6];
          q += 7;
          if (q + nl > sz) break;
          if (nl == 10 && !memcmp(p + q, "Loop start", 10)) { markA = mp; haveA = true; }
          else if (nl == 8 && !memcmp(p + q, "Loop end", 8)) { markB = mp; haveB = true; }
          q += nl + (((nl + 1u) & 1u) ? 1u : 0u);
        }
      } else if (!memcmp(id, "APPL", 4) && sz >= 8) {
        const bool rex = !memcmp(p, "REX ", 4), recy = !memcmp(p, "ReCy", 4);
        if (rex || recy) {
          app = true;
          if (recy) { lenSet = sz > 12 && p[12] != 0; legacyRecySlices(p, sz); }
          else legacyRexSlices(p, sz);
          tempoOk = legacyTempoOk(p, sz, recy) || tempoOk;
        }
      }
      off = pl + sz;
      if (off & 1) off++;
    }
    if (!app) return fail("An AIFF file, not a REX loop");
    if (!tempoOk) return fail("The file's tempo makes no sense");
    if (!lenSet) return fail("The loop has no length");
    if (!comm || !ssnd || ch < 1 || ch > 2 || frames == 0 || sr < 1000 || sr > 1000000) return fail("The file's audio is broken");
    if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return fail("The file's audio is broken");
    const size_t fb = (size_t)(bits / 8) * ch;
    const uint32_t avail = (uint32_t)Min((size_t)frames, ssndSize / fb);
    if (!avail) return fail("The file's audio is broken");
    if (avail > (uint32_t)sr * 600u) return fail("A loop over 10 minutes");
    pcm = (int32_t*)malloc((size_t)avail * ch * sizeof(int32_t));
    if (!pcm) return fail("Not enough memory for this loop");
    for (uint32_t f = 0; f < avail; f++)
      for (int c = 0; c < ch; c++) pcm[(size_t)f * ch + c] = SampleBE(d + ssndAt + ((size_t)f * ch + c) * (bits / 8), bits);
    channels = ch;
    rate = sr;
    bitDepth = bits == 24 ? 24 : 16;   // (8 and 32 bits are read at 16-bit scale)
    total = avail;
    loopA = haveA && markA < avail ? markA : 0;
    loopB = haveB && markB > loopA && markB <= avail ? markB : avail;
    ppqLength = legacyPpq > 0 ? (int64_t)legacyPpq : (int64_t)kPPQ * 4;
    if (slices.n) {
      for (int i = 1; i < slices.n; i++)
        for (int k = i; k > 0 && slices[k].start < slices[k - 1].start; k--) Swap(slices[k], slices[k - 1]);
      for (int i = slices.n - 1; i > 0; i--) if (slices[i].start == slices[i - 1].start) slices.removeAt(i);
      const uint32_t sEnd = loopB > loopA ? loopB : total;
      if (!explicitPpq)
        for (int i = 0; i < slices.n; i++) {
          const uint32_t nx = i + 1 < slices.n ? slices[i + 1].start : sEnd;
          slices[i].length = nx > slices[i].start ? nx - slices[i].start : 1u;
        }
      if (!explicitPpq) finalSlices();
    } else {
      Slice one;
      one.start = loopA;
      one.length = loopB > loopA ? loopB - loopA : total - loopA;
      one.selected = true;
      slices.push(one);
    }
    return true;
  }
};

bool IsLegacy(const u8* d, int n) { return n >= 12 && !memcmp(d, "FORM", 4) && !memcmp(d + 8, "AIFF", 4); }

}   // namespace

bool IsRexFile(const char* name) {
  const char* dot = strrchr(name, '.');
  if (!dot) return false;
  char e[8] = {0};
  for (int i = 0; i < 6 && dot[i + 1]; i++) e[i] = (char)(dot[i + 1] >= 'A' && dot[i + 1] <= 'Z' ? dot[i + 1] + 32 : dot[i + 1]);
  return !strcmp(e, "rx2") || !strcmp(e, "rex") || !strcmp(e, "rcy");
}

bool RexRead(const u8* data, int size, RexLoop* out, Str* err) {
  *out = RexLoop();
  if (!data || size < 12) { if (err) *err = "Not a REX file"; return false; }
  Reader r(data, (size_t)size);
  bool ok;
  if (IsLegacy(data, size)) ok = r.readLegacy();
  else if (!memcmp(data, "CAT ", 4)) ok = r.readRex2();
  else ok = r.fail("Not a REX file");
  if (!ok) { if (err) *err = r.err; return false; }
  // the loop region (the whole file when none is set)
  uint32_t a = r.loopA, b = r.loopB;
  if (!(b > a && b <= r.total)) { a = 0; b = r.total; }
  // the audio, as the slices play it: each slice's sound starts 2 frames after its start point (ReCycle's), so the
  // waveform here is the file's moved 2 frames earlier - the slice points then mark where the sounds start; at the
  // file's level setting
  // An old .rex keeps its slices one after another with gaps, each with where it plays: the loop is put together here,
  // each slice at its place at the loop's own tempo (as its player lays them out)
  const bool placed = IsLegacy(data, size) && r.explicitPpq && r.legacySpp > 0;
  int fr = (int)r.total;
  if (placed) {
    double end = (double)r.legacyFrames;
    for (int i = 0; i < r.slices.n; i++) end = Max(end, floor(r.slices[i].ppq16 * r.legacySpp + 0.5) + r.slices[i].length);
    if (end > 2.0 * r.total + r.rate || end > (double)r.rate * 600) { if (err) *err = "The file is broken"; return false; }
    fr = (int)end + 1;
  }
  float* L = (float*)calloc((size_t)fr, sizeof(float));
  float* R = r.channels > 1 ? (float*)calloc((size_t)fr, sizeof(float)) : L;
  if (!L || !R) { free(L); if (R != L) free(R); if (err) *err = "Not enough memory for this loop"; return false; }
  const float g = (float)r.gain * 0.000833333354f / (r.bitDepth == 24 ? 8388608.f : 32768.f);
  const int nc = r.channels;
  if (placed) {
    for (int i = 0; i < r.slices.n; i++) {
      Slice& s = r.slices[i];
      const int dst = (int)floor(s.ppq16 * r.legacySpp + 0.5);
      for (uint32_t k = 0; k + 2 < s.length; k++) {
        const size_t src = (size_t)s.start + 2 + k;
        if (src >= r.total || dst + (int)k >= fr) break;
        L[dst + k] += r.pcm[src * nc] * g;
        if (nc > 1) R[dst + k] += r.pcm[src * nc + 1] * g;
      }
      s.start = (uint32_t)dst;
    }
    a = 0;
    b = (uint32_t)Min((double)fr, Max(1.0, (double)r.legacyFrames));
  } else {
    for (int f = 0; f < fr; f++) {
      const int src = f + 2;
      if (src < fr) {
        L[f] = r.pcm[(size_t)src * nc] * g;
        if (nc > 1) R[f] = r.pcm[(size_t)src * nc + 1] * g;
      }
    }
  }
  out->channels = nc;
  out->rate = r.rate;
  out->frames = fr;
  out->ch[0] = L;
  out->ch[1] = R;
  out->loopA = (int)a;
  out->loopB = (int)b;
  out->beats = (double)r.ppqLength / kPPQ;   // (in the time signature's beats: 7/8's are eighths)
  if (r.sigDen == 1 || r.sigDen == 2 || r.sigDen == 8 || r.sigDen == 16 || r.sigDen == 32) out->beats *= 4.0 / r.sigDen;
  if (IsLegacy(data, size) && !r.explicitPpq && r.legacyTempo > 0) {   // (a .rcy keeps its tempo, not its length in beats:
    const double bt = r.legacyTempo / 1000.0 * (b - a) / r.rate / 60.0;   //  the beats its length is at that tempo, on a
    const double q = floor(bt * 4 + 0.5) / 4;                             //  16th when that is near)
    out->beats = q > 0 && fabs(q - bt) < 0.02 * bt ? q : bt;
  }
  if (out->beats <= 0) out->beats = 4;
  out->bpm = out->beats * 60.0 * r.rate / (double)(b - a);   // (the loop's own tempo: its length is its beats)
  out->sigNum = r.sigNum > 0 ? r.sigNum : 4;
  out->sigDen = r.sigDen > 0 ? r.sigDen : 4;
  for (int i = 1; i < r.slices.n; i++)   // (in order of where they play)
    for (int k = i; k > 0 && r.slices[k].start < r.slices[k - 1].start; k--) Swap(r.slices[k], r.slices[k - 1]);
  for (int i = 0; i < r.slices.n; i++) {
    const int st = (int)r.slices[i].start;
    if (st < (int)a || st >= (int)b) continue;   // (only the loop's)
    if (out->slices.n && out->slices.last() == st) continue;
    out->slices.push(st);
    out->muted.push(r.slices[i].muted ? 1 : 0);
    out->points.push(r.slices[i].points);
  }
  if (!out->slices.n || out->slices[0] != (int)a) { out->slices.insertAt(0, (int)a); out->muted.insertAt(0, 0); out->points.insertAt(0, 0x7fff); }
  return true;
}

bool RexLength(const u8* data, int size, double* seconds, double* rate) {
  if (!data || size < 12) return false;
  if (!memcmp(data, "CAT ", 4)) {
    Reader r(data, (size_t)size);
    r.head = true;
    r.parseIFF(12, (size_t)size);
    if (r.failed || !r.haveSinf || !r.total || r.rate < 1000) return false;
    if (seconds) *seconds = r.total / (double)r.rate;
    if (rate) *rate = r.rate;
    return true;
  }
  if (IsLegacy(data, size)) {
    for (size_t off = 12; off + 8 <= (size_t)size;) {
      const uint32_t sz = Be32(data + off + 4);
      if (!memcmp(data + off, "COMM", 4) && sz >= 18 && off + 8 + 18 <= (size_t)size) {
        const int sr = Reader::AiffRate(data + off + 16);
        const uint32_t frames = Be32(data + off + 10);
        if (sr < 1000) return false;
        if (seconds) *seconds = frames / (double)sr;
        if (rate) *rate = sr;
        return true;
      }
      off += 8 + (size_t)sz + (sz & 1);
    }
  }
  return false;
}

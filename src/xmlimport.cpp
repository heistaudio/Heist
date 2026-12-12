// 10.8: opening imported files - its presets and kits are XML; they are turned into
// Heist's text (the same lines a Heist preset / kit has) and loaded as one. The XML keeps each control as its knob's travel
// (0..1), and only where it isn't at its default; the laws here are the ones Heist's knobs use (measured).
// Samples are found next to the file in "<name>.samples", or where the path says.
#include "plugin.h"
#include "files.h"
#include "fx.h"
#include "mod.h"
#include "filter.h"
#include "gui.h"   // (10.15: HashId - the mappable buttons' ids)
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Str PadParamsText(const PadParams& p);   // plugin.cpp: a pad / layer line's "key=value" settings

namespace {

// ---------------------------------------------------------------- a small XML reader (elements and attributes; no text)
struct XN {
  Str tag;
  Vec<Str> k, v;
  Vec<XN*> kids;
  ~XN() { for (int i = 0; i < kids.n; i++) delete kids[i]; }
  const char* a(const char* key) const {
    for (int i = 0; i < k.n; i++) if (!strcmp(k[i].c(), key)) return v[i].c();
    return nullptr;
  }
  const char* name() const { const char* n = a("name"); return n ? n : ""; }
  bool has(const char* key) const { return a(key) != nullptr; }
  float f(const char* key, float def) const {   // (not a number, or infinite: the default)
    const char* s = a(key);
    if (!s) return def;
    float v = (float)atof(s);
    return v == v && v > -1e30f && v < 1e30f ? v : def;
  }
  int i(const char* key, int def, int lo, int hi) const { return (int)Clamp(f(key, (float)def), (float)lo, (float)hi); }   // (clamped before the cast)
  bool b(const char* key, bool def) const {
    const char* s = a(key);
    if (!s) return def;
    return !strcmp(s, "true") || !strcmp(s, "True") || atof(s) > 0.5;
  }
  const XN* kid(const char* t, const char* nm = nullptr) const {
    for (int i = 0; i < kids.n; i++)
      if (kids[i]->tag == t && (!nm || !strcmp(kids[i]->name(), nm))) return kids[i];
    return nullptr;
  }
  const char* str(const char* t, const char* nm) const {   // <FixedString name=".." string=".."/>
    const XN* x = kid(t, nm);
    return x && x->a("string") ? x->a("string") : nullptr;
  }
};

void Unescape(const char* s, int n, Str& out) {
  Vec<char> b;
  for (int i = 0; i < n; i++) {
    if (s[i] == '&') {
      const char* e = (const char*)memchr(s + i, ';', n - i);
      if (e && e - (s + i) < 10) {
        int len = (int)(e - (s + i));
        unsigned cp = 0;
        if (!strncmp(s + i, "&amp;", 5)) cp = '&';
        else if (!strncmp(s + i, "&lt;", 4)) cp = '<';
        else if (!strncmp(s + i, "&gt;", 4)) cp = '>';
        else if (!strncmp(s + i, "&quot;", 6)) cp = '"';
        else if (!strncmp(s + i, "&apos;", 6)) cp = '\'';
        else if (s[i + 1] == '#') cp = (unsigned)(s[i + 2] == 'x' ? strtoul(s + i + 3, nullptr, 16) : strtoul(s + i + 2, nullptr, 10));
        if (cp) {
          char u[4];
          int m = 0;
          if (cp < 0x80) u[m++] = (char)cp;
          else if (cp < 0x800) { u[m++] = (char)(0xC0 | (cp >> 6)); u[m++] = (char)(0x80 | (cp & 63)); }
          else { u[m++] = (char)(0xE0 | ((cp >> 12) & 15)); u[m++] = (char)(0x80 | ((cp >> 6) & 63)); u[m++] = (char)(0x80 | (cp & 63)); }
          for (int j = 0; j < m; j++) b.push(u[j]);
          i += len;
          continue;
        }
      }
    }
    b.push((u8)s[i] < 32 ? ' ' : s[i]);   // (a line break or a tab in a name would start a new line of the text)
  }
  for (int i = 0; i < b.n; i++) if ((u8)b[i] < 32) b[i] = ' ';
  out.set(b.d ? b.d : "", b.n);
}

XN* Parse(const char* t) {
  XN* root = nullptr;
  Vec<XN*> stack;
  static const int kMaxDepth = 32;   // (the files nest 6 deep; deeper elements are skipped - no recursion runs away)
  int skip = 0;
  const char* p = t;
  while (*p) {
    if (*p != '<') { p++; continue; }
    if (p[1] == '?' || p[1] == '!') {   // declaration / comment
      const char* e = p[1] == '!' && !strncmp(p, "<!--", 4) ? strstr(p, "-->") : strchr(p, '>');
      if (!e) break;
      p = e + 1;
      continue;
    }
    if (p[1] == '/') {   // closing tag
      if (skip) skip--;
      else if (stack.n) stack.pop();
      const char* e = strchr(p, '>');
      if (!e) break;
      p = e + 1;
      continue;
    }
    p++;
    const char* s = p;
    while (*p && !strchr(" \t\r\n/>", *p)) p++;
    XN* n = new XN;
    n->tag.set(s, (int)(p - s));
    for (;;) {
      while (*p && strchr(" \t\r\n", *p)) p++;
      if (!*p || *p == '>' || *p == '/') break;
      const char* ks = p;
      while (*p && !strchr(" \t\r\n=/>", *p)) p++;
      Str key;
      key.set(ks, (int)(p - ks));
      while (*p && strchr(" \t\r\n", *p)) p++;
      if (*p != '=') continue;
      p++;
      while (*p && strchr(" \t\r\n", *p)) p++;
      char q = *p;
      if (q != '"' && q != '\'') break;
      const char* vs = ++p;
      while (*p && *p != q) p++;
      Str val;
      Unescape(vs, (int)(p - vs), val);
      if (*p) p++;
      n->k.push(key);
      n->v.push(val);
    }
    bool selfClose = *p == '/';
    while (*p && *p != '>') p++;
    if (*p) p++;
    if (skip || stack.n >= kMaxDepth) { delete n; if (!selfClose) skip++; continue; }
    if (stack.n) stack[stack.n - 1]->kids.push(n);
    else if (!root) root = n;
    else { delete n; continue; }
    if (!selfClose) stack.push(n);
  }
  return root;
}

float Num(const char* s, float def) {   // (not a number, or infinite: def)
  float v = (float)atof(s);
  return v == v && v > -1e30f && v < 1e30f ? v : def;
}

int Index(const char* name, const char* prefix) {   // "Pad12" -> 12
  size_t n = strlen(prefix);
  if (strncmp(name, prefix, n)) return -1;
  const char* d = name + n;
  if (*d < '0' || *d > '9') return -1;
  return atoi(d);
}

// ---------------------------------------------------------------- output
struct Out {
  Vec<char> b;
  void put(const char* f, ...) __attribute__((format(printf, 2, 3))) {
    char tmp[4096];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(tmp, sizeof tmp, f, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof tmp) {   // a long line (a step row): format again into its own buffer
      char* big = (char*)malloc(n + 1);
      va_start(ap, f);
      vsnprintf(big, n + 1, f, ap);
      va_end(ap);
      for (int i = 0; i < n; i++) b.push(big[i]);
      free(big);
      return;
    }
    for (int i = 0; i < n; i++) b.push(tmp[i]);
  }
  void raw(const Str& s) { for (int i = 0; i < s.len; i++) b.push(s.c()[i]); }
};

// a name for matching: letters and digits, lower case
void Norm(const char* s, char* out, int cap) {
  int n = 0;
  for (; *s && n < cap - 1; s++)
    if ((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9')) out[n++] = *s;
    else if (*s >= 'A' && *s <= 'Z') out[n++] = (char)(*s - 'A' + 'a');
  out[n] = 0;
}

// ---------------------------------------------------------------- modulation sources ("Cutoff_Slot3": the depth from slot 3)
int SrcBySuffix(const char* s) {
  static const struct { const char* n; int src; } m[] = {{"AmpEnvelope", MS_AENV}, {"FreeEnvelope", MS_FENV}, {"Velocity", MS_VEL},
                                                         {"Random", MS_RND},       {"ModWheel", MS_MODWHEEL}, {"PitchWheel", MS_PITCHBEND},
                                                         {"ChannelPress", MS_PRESSURE}, {"Transport", MS_TRANSPORT}};
  for (auto& e : m) if (!strcmp(s, e.n)) return e.src;
  int k;
  if ((k = Index(s, "Slot")) >= 1 && k <= 16) return MS_SLOT1 + k - 1;
  if ((k = Index(s, "Macro")) >= 1 && k <= 4) return MS_MACRO1 + k - 1;
  return MS_NONE;
}
// splits "Name_Source" (the source being one of the above); false for a plain value
bool SplitMod(const char* key, char* base, int cap, int* src) {
  const char* u = strrchr(key, '_');
  if (!u) return false;
  int s = SrcBySuffix(u + 1);
  if (s == MS_NONE) return false;
  int n = Min((int)(u - key), cap - 1);
  memcpy(base, key, n);
  base[n] = 0;
  *src = s;
  return true;
}

// ---------------------------------------------------------------- layer settings
float Pow4(float n, float mx) { n = Clamp(n, 0.f, 1.f); return n * n * n * n * mx; }
float VoiceDb(float n) { return n <= 0.0005f ? -60.f : Clamp(20.f * log10f(2.f * n * n * n), -60.f, 6.f); }   // (the fader law: 2 x^3)
float TsAmountOf(float n) { float pos = Clamp(n, 0.f, 1.f) * 2.f - 1.f; return pos < 0 ? Max(0.01f, 1.f + pos) : 1.f + 7.f * pos; }
// each layer knob: its names in the file, where it goes, its knob law and the knob's travel when the file leaves it out
struct LayerKnob { const char* names; int dst; float def; };
const LayerKnob kLayerKnobs[] = {
    {"VoiceGain", MD_GAIN, 0.7937005f},     {"VoicePan", MD_PAN, 0.5f},        {"CoarseTune", MD_TUNE, 0.5f},
    {"Octave", MD_OCT, 0.5f},               {"FineTune", MD_FINE, 0.5f},       {"Cutoff|FilterCutoff", MD_CUTOFF, 1.f},
    {"Resonance|FilterResonance", MD_RESO, 0.f}, {"FilterDrive", MD_DRIVE, 0.3f}, {"PreDelay|PreDelayTime", MD_PREDELAY, 0.f},
    {"SampleStartPoint", MD_START, 0.5f},   {"SampleEndPoint", MD_END, 0.5f},  {"SampleLoopStartPoint", MD_LOOPS, 0.5f},
    {"SampleLoopEndPoint", MD_LOOPE, 0.5f}, {"XFadeLoopTime", MD_XFADE, 0.f},  {"XFadeLoopCurve", MD_LOOPC, 0.5f},
    {"TimestretchAmount", MD_TSAMT, 0.5f},  {"AmpEnvAttack", MD_AATK, 0.f},    {"AmpEnvDecay", MD_ADEC, 0.f},
    {"AmpEnvHold", MD_AHOLD, 0.50813f},     {"AmpEnvSustain", MD_ASUS, 1.f},   {"AmpEnvRelease", MD_AREL, 0.f},
    {"AmpEnvAttackCurve", MD_ACURVE, 0.5f}, {"AmpEnvDecayCurve", MD_DCURVE, 0.5f}, {"AmpEnvReleaseCurve", MD_RCURVE, 0.5f},
    {"FreeEnvAttack", MD_FATK, 0.f},        {"FreeEnvDecay", MD_FDEC, 0.f},    {"FreeEnvHold", MD_FHOLD, 0.50813f},
    {"FreeEnvSustain", MD_FSUS, 1.f},       {"FreeEnvRelease", MD_FREL, 0.f},  {"FreeEnvAttackCurve", MD_FACURVE, 0.5f},
    {"FreeEnvDecayCurve", MD_FDCURVE, 0.5f}, {"FreeEnvReleaseCurve", MD_FRCURVE, 0.5f}};
// a knob's value from its travel (the units the destination's modulation range is in)
float KnobValue(int dst, float n) {
  n = Clamp(n, 0.f, 1.f);
  switch (dst) {
    case MD_GAIN: return VoiceDb(n);
    case MD_PAN: return n * 2 - 1;
    case MD_TUNE: return n * 24 - 12;
    case MD_OCT: return n * 8 - 4;
    case MD_FINE: return n * 200 - 100;
    case MD_PREDELAY: return n * n * n;
    case MD_TSAMT: return TsAmountOf(n);
    case MD_AATK: case MD_ADEC: case MD_FATK: case MD_FDEC: return Pow4(n, 10);
    case MD_AHOLD: case MD_FHOLD: return Pow4(n, 60);
    case MD_AREL: case MD_FREL: return Pow4(n, 15);
    case MD_LOOPC: case MD_ACURVE: case MD_DCURVE: case MD_RCURVE: case MD_FACURVE: case MD_FDCURVE: case MD_FRCURVE: return n * 2 - 1;
    default: return n;   // cutoff, resonance, drive, offsets, crossfade, sustain
  }
}
float* KnobField(PadParams& p, int dst) {
  switch (dst) {
    case MD_GAIN: return &p.level;       case MD_PAN: return &p.pan;          case MD_TUNE: return &p.tune;
    case MD_OCT: return &p.octave;       case MD_FINE: return &p.fine;        case MD_CUTOFF: return &p.cutoff;
    case MD_RESO: return &p.reso;        case MD_DRIVE: return &p.drive;      case MD_PREDELAY: return &p.preDelay;
    case MD_START: return &p.startOff;   case MD_END: return &p.endOff;       case MD_LOOPS: return &p.loopStart;
    case MD_LOOPE: return &p.loopEnd;    case MD_XFADE: return &p.xfade;      case MD_LOOPC: return &p.xcurve;
    case MD_TSAMT: return &p.tsAmount;   case MD_AATK: return &p.attack;      case MD_ADEC: return &p.decay;
    case MD_AHOLD: return &p.hold;       case MD_ASUS: return &p.sustain;     case MD_AREL: return &p.release;
    case MD_ACURVE: return &p.aCurve;    case MD_DCURVE: return &p.dCurve;    case MD_RCURVE: return &p.rCurve;
    case MD_FATK: return &p.feA;         case MD_FDEC: return &p.feD;         case MD_FHOLD: return &p.feH;
    case MD_FSUS: return &p.feS;         case MD_FREL: return &p.feR;         case MD_FACURVE: return &p.feAc;
    case MD_FDCURVE: return &p.feDc;     case MD_FRCURVE: return &p.feRc;
  }
  return nullptr;
}
bool NameIs(const char* names, const char* key) {   // "A|B" holds key?
  size_t n = strlen(key);
  for (const char* s = names; *s;) {
    const char* bar = strchr(s, '|');
    size_t len = bar ? (size_t)(bar - s) : strlen(s);
    if (len == n && !strncmp(s, key, n)) return true;
    s = bar ? bar + 1 : s + len;
  }
  return false;
}
const LayerKnob* LayerKnobByName(const char* key) {
  for (const LayerKnob& k : kLayerKnobs) if (NameIs(k.names, key)) return &k;
  return nullptr;
}
float LayerTravel(const XN& L, const LayerKnob& k) {
  for (const char* s = k.names; *s;) {
    const char* bar = strchr(s, '|');
    Str one;
    one.set(s, bar ? (int)(bar - s) : (int)strlen(s));
    if (L.has(one.c())) return Clamp(L.f(one.c(), k.def), 0.f, 1.f);
    s = bar ? bar + 1 : s + one.len;
  }
  return k.def;
}

int ChokeByName(const char* s) {
  static const char* const names[] = {"Not cut", "Self", "Pad", "By other pads", "Self + Other", "Pad type", "Engine group 1", "Engine group 2",
                                      "Global group 1", "Global group 2", "Global group 3", "Global group 4", "Global group 5",
                                      "Global group 6", "Global group 7", "Global group 8"};
  for (int i = 0; i < (int)(sizeof names / sizeof names[0]); i++) if (!strcmp(s, names[i])) return i;
  return CHOKE_SELF;
}
int ModeByName(const char* s) {
  if (!strcmp(s, "Gated")) return MODE_GATE;
  if (!strcmp(s, "Looping")) return MODE_LOOP;
  if (!strcmp(s, "Length bound")) return MODE_LENGTH;
  return MODE_ONESHOT;
}

// where a sample named in the file is: "<file>.samples/<path>", the path itself, or next to the file
Str FindSample(const char* rel, const char* fileDir, const char* stem) {
  Str r(rel);
  for (int i = 0; i < r.len; i++) if (r.s[i] == '\\' || r.s[i] == '/') r.s[i] = kSep;
  bool abs = r.len > 2 && (r.s[1] == ':' || r.s[0] == kSep);
  if (abs && FileExists(r.c())) return r;
  Str a = JoinPath(JoinPath(fileDir, Str::fmt("%s.samples", stem).c()).c(), r.c());
  if (FileExists(a.c())) return a;
  Str b = JoinPath(fileDir, r.c());
  if (FileExists(b.c())) return b;
  Str c = JoinPath(fileDir, PathFileName(r.c()));
  if (FileExists(c.c())) return c;
  return abs ? r : a;   // missing: where it should be (Find missing files can look for it)
}

struct Ctx {
  Str dir, stem;
  int layers = 0, samples = 0, missing = 0, skippedMods = 0, cutSteps = 0;
};

// one layer's settings (layer 0 also carries the pad's own: they are filled by the caller)
void ConvertLayer(const XN& L, PadParams& p, Ctx& c, Str* path) {
  for (const LayerKnob& k : kLayerKnobs) {
    float* f = KnobField(p, k.dst);
    if (!f) continue;
    float n = LayerTravel(L, k);
    *f = KnobValue(k.dst, n);
  }
  // the layer's mixer channel (the Layer Mixer's fader and pan), on top of the voice's own
  if (L.has("Gain") || L.has("LayerGain")) {
    float n = L.f(L.has("Gain") ? "Gain" : "LayerGain", 0.7937005f);
    float db = n <= 0.0005f ? -60.f : 20.f * log10f(2.f * n * n * n);
    p.level = Clamp(p.level + db, -60.f, 6.f);
  }
  if (L.has("Pan") || L.has("LayerPan")) p.pan = Clamp(p.pan + (L.f(L.has("Pan") ? "Pan" : "LayerPan", 0.5f) * 2 - 1), -1.f, 1.f);
  // the stepped knobs, read as designed shows them (checked on its tooltips): Octave and Fine drop the fraction
  // (0.56 octaves shows +0, -4.00001 cents -5), Coarse Tune rounds (0.96 shows +1)
  p.octave = Clamp(floorf(Clamp(LayerTravel(L, *LayerKnobByName("Octave")), 0.f, 1.f) * 8.f) - 4.f, -4.f, 4.f);
  p.fine = Clamp(floorf(Clamp(LayerTravel(L, *LayerKnobByName("FineTune")), 0.f, 1.f) * 200.f) - 100.f, -100.f, 100.f);
  p.tune = roundf(p.tune);
  p.mode = ModeByName(L.a("PlaybackMode") ? L.a("PlaybackMode") : "");
  if (p.mode == MODE_LENGTH) {   // 10.58 (measured, a level sample): Length Bound reads the amp envelope's
    //   own knobs as shares of the sound - Attack and Release 0 .. 50 % of it, Hold 0 .. 100 % of what is left
    p.lbA = Clamp(L.f("AmpEnvAttack", 0.f), 0.f, 1.f) * 0.5f;
    if (L.has("AmpEnvHold")) p.lbH = Clamp(L.f("AmpEnvHold", 1.f), 0.f, 1.f);
    p.lbR = Clamp(L.f("AmpEnvRelease", 0.f), 0.f, 1.f) * 0.5f;
  }
  p.choke = L.a("CutMode") ? ChokeByName(L.a("CutMode")) : CHOKE_SELF;
  p.envTrack = L.b("EnvTracksPitch", false) ? 1 : 0;
  p.reverse = L.b("IsReversed", false) ? 1 : 0;
  p.phase = (L.b("PhaseFlip", false) || L.b("PhaseInvert", false)) ? 1 : 0;
  p.vintage = (L.b("VintageMode", false) || L.b("Vintage", false)) ? 1 : 0;
  p.filter = L.b("FilterActive", false) ? 1 : 0;
  {
    int alg = L.has("FilterAlgorithm") ? (int)floorf(Clamp(L.f("FilterAlgorithm", 0.f), 0.f, 1.f) * (FALG_COUNT - 1)) : FALG_SVF;   // (menus: the item the travel reaches)
    p.filterAlg = Clamp(alg, 0, FALG_COUNT - 1);
    int nt = FilterTypeCount(p.filterAlg);
    p.filterType = Clamp((int)floorf(Clamp(L.f("FilterType", 0.f), 0.f, 1.f) * (nt - 1)), 0, nt - 1);
  }
  p.loopRel = L.b("LoopInRelease", false) ? 1 : 0;
  p.loopAlt = L.b("AltLoopMode", false) ? 1 : 0;
  p.ts = L.b("TimestretchActive", false) ? 1 : 0;
  p.tsFast = L.b("TimestretchMode", false) ? 1 : 0;
  p.tsTrack = L.b("TimestretchTracksBPM", false) ? 1 : 0;
  p.lmute = (L.b("LayerMute", false) || L.b("Mute", false)) ? 1 : 0;
  p.lsolo = (L.b("LayerSolo", false) || L.b("Solo", false)) ? 1 : 0;
  // modulation depths: the knob's travel moved by depth (-1..1); Heist's routes are in the knob's units
  int nr = 0;
  for (int i = 0; i < L.k.n; i++) {
    char base[64];
    int src;
    if (!SplitMod(L.k[i].c(), base, sizeof base, &src)) continue;
    float d = Num(L.v[i].c(), 0.f);
    if (fabsf(d) < 1e-6f) continue;
    const LayerKnob* k = LayerKnobByName(base);
    if (!k || nr >= kModRoutes) { c.skippedMods++; continue; }
    float n = LayerTravel(L, *k);
    float range = kModDests[k->dst].range;
    bool straight = k->dst == MD_PAN || k->dst == MD_TUNE || k->dst == MD_OCT || k->dst == MD_FINE || k->dst == MD_CUTOFF || k->dst == MD_RESO ||
                    k->dst == MD_DRIVE;   // (linear knobs: the depth is a part of the knob's span)
    float dv = straight ? d * (KnobValue(k->dst, 1) - KnobValue(k->dst, 0)) : KnobValue(k->dst, n + d) - KnobValue(k->dst, n);
    // 10.46 (measured, an LFO on a sine): pitch moves by half the knob's span - Coarse Tune depth -0.5 is
    // -6 semitones (the knob spans 24), Fine Tune -0.5 is -50 cents, Octave -0.25 is one octave. (Pan, Cutoff and Gain: the full span.)
    if (k->dst == MD_TUNE || k->dst == MD_OCT || k->dst == MD_FINE) dv *= 0.5f;
    p.mod[nr].src = (signed char)src;
    p.mod[nr].dst = (signed char)k->dst;
    p.mod[nr].depth = Clamp(dv / range, -1.f, 1.f);
    nr++;
  }
  // the sample
  const char* fn = L.a("AudioFileName");
  if (fn && *fn) {
    *path = FindSample(fn, c.dir.c(), c.stem.c());
    c.layers++;
    bool have = FileExists(path->c());
    if (have) c.samples++; else c.missing++;
    // the markers are frames of the file (SampleLength is the span between them); Heist keeps them as parts of the file
    double secs = 0, rate = 0, frames = 0;
    if (have && AudioLength(path->c(), &secs, &rate) && rate > 0) frames = floor(secs * rate + 0.5);
    // 10.18: the layer's velocity range (<LayerVelocitySplit name="VelocitySplit" LowPoint LowTurn HighTurn Highest>, 0 0 127
    // 127 when absent): Heist's from / to and the fades in and out
    if (const XN* vs = L.kid("LayerVelocitySplit", "VelocitySplit")) {
      int lo = Clamp((int)vs->f("LowPoint", 0), 0, 127), lt = Clamp((int)vs->f("LowTurn", 0), 0, 127);
      int ht = Clamp((int)vs->f("HighTurn", 127), 0, 127), hi = Clamp((int)vs->f("Highest", 127), 0, 127);
      if (hi < lo) Swap(lo, hi);
      p.velLo = lo;
      p.velHi = hi;
      p.fadeLo = Clamp(lt - lo, 0, hi - lo);
      p.fadeHi = Clamp(hi - ht, 0, hi - lo);
    }
    const XN* se = L.kid("AudioFileMarkers", "StartEndMarkers");
    const XN* lm = L.kid("AudioFileMarkers", "LoopMarkers");
    if (frames < 2) frames = Max(se ? se->f("EndSample", 0) : 0.f, lm ? lm->f("EndSample", 0) : 0.f);   // (not found: as if the file ends there)
    if (frames >= 2) {
      double last = frames - 1;
      if (se) {
        p.start = (float)Clamp(se->f("StartSample", 0) / last, 0.0, 1.0);
        p.end = (float)Clamp(se->f("EndSample", (float)frames) / last, 0.0, 1.0);
      }
      if (lm) {
        float a = (float)Clamp(lm->f("StartSample", 0) / last, 0.0, 1.0), b = (float)Clamp(lm->f("EndSample", (float)frames) / last, 0.0, 1.0);
        p.lmS = fabsf(a - p.start) < 1e-7f ? -1.f : a;
        p.lmE = fabsf(b - p.end) < 1e-7f ? -1.f : b;
      }
    }
    // the Hold the file stores is the sound's length when it was never set: Heist's Hold then keeps following the sound
    if (have && rate > 0 && frames >= 2) {
      double dur = fabs((double)p.end - p.start) * (frames - 1) / rate;
      double ratio = PitchRatio(p.tune + 12.0 * p.octave + p.fine / 100.0);
      auto near = [&](double v, double want) { return fabs(v - want) <= Max(0.004, want * 0.01); };
      double a = Max(0.0, dur - p.attack - p.decay), b = Max(0.0, dur / ratio - p.attack - p.decay);
      p.holdAuto = (L.has("AmpEnvHold") && (near(p.hold, a) || near(p.hold, b) || near(p.hold, dur))) ? 1 : !L.has("AmpEnvHold") ? 1 : 0;
      double fa = Max(0.0, dur - p.feA - p.feD);
      p.feHoldAuto = (L.has("FreeEnvHold") && (near(p.feH, fa) || near(p.feH, dur) || near(p.feH, dur / ratio))) ? 1 : !L.has("FreeEnvHold") ? 1 : 0;
    } else {
      p.holdAuto = L.has("AmpEnvHold") ? 0 : 1;
      p.feHoldAuto = L.has("FreeEnvHold") ? 0 : 1;
    }
  }
}

// ---------------------------------------------------------------- effects
int FxByName(const char* t) {
  int k = FxTypeByName(t);
  if (k > 0) return k;
  if (!strcmp(t, "Classic Guru Filter")) return FX_FMORPH;   // 10.95: the Morph Filter's name in presets
  const char* sp = strrchr(t, ' ');
  const char* last = sp ? sp + 1 : t;
  // the reverbs carry a maker's name first: "<maker> Hall" ... and "<maker> Reverb"
  if (!strcmp(last, "Hall")) return FX_HALL;
  if (!strcmp(last, "Plate")) return FX_PLATE;
  if (!strcmp(last, "Room")) return FX_ROOM;
  if (!strcmp(last, "Inverse")) return FX_INVERSE;
  if (!strcmp(last, "Reverb")) return FX_REVERB;
  return 0;
}
// the knob a name in the file stands for: -1 none; 100 Input, 101 Mix, 102 Output
int FxParamByName(int type, const char* key) {
  const FxDef& d = FxInfo(type);
  char nk[64], a[96];
  Norm(key, nk, sizeof nk);
  if (!nk[0]) return -1;
  // 10.92: the Noise Gate's Hysteresis in a preset had no measurable effect in the design: left at Heist's own (off)
  if (type == FX_GATE && !strcmp(nk, "hysteresis")) return -1;
  // exact first (its label or its tooltip), then a name the label or tooltip starts with
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < d.nParams; i++) {
      for (int w = 0; w < 2; w++) {
        const char* s = w ? d.p[i].tip : d.p[i].label;
        if (!s || !*s) continue;
        Norm(s, a, sizeof a);
        if (pass == 0 ? !strcmp(a, nk) : !strncmp(a, nk, strlen(nk))) return i;
      }
    }
  if (!strcmp(nk, "mix") || !strcmp(nk, "wetmix")) return 101;
  if (!strcmp(nk, "input") || !strcmp(nk, "trim")) return 100;
  if (!strcmp(nk, "output") || !strcmp(nk, "level")) return 102;
  if (type == FX_BLOOM && !strcmp(nk, "direction")) return 6;   // (its Rev button: the delay plays backwards)
  if (type == FX_VARIEQ && !strcmp(nk, "mode")) return 0;        // 10.89: presets save the Vari-EQ's type as "Mode"
  if (type == FX_COMB && !strcmp(nk, "mode")) return 3;          // 10.90: and the Comb Filter's Direction (1 = negative)
  if (type == FX_DISTORTION && !strcmp(nk, "mode")) return 3;    // 10.93: and the Distortion's Type
  if (type == FX_RINGMOD && !strcmp(nk, "type")) return 0;      // 10.94: and the Ring Mod's waveform as "Type"
  if (type == FX_PHASER && !strcmp(nk, "mode")) return 1;        // 10.97: and the Phaser's stages as "Mode"
  if ((type == FX_F303 || type == FX_FHOOVER || type == FX_FGRANDAD || type == FX_FFATTY || type == FX_FGENIUS || type == FX_FJAPAN) && !strcmp(nk, "mode"))
    return 0;   // 10.95: the vintage filters' type is saved as "Mode"
  return -1;
}
// the second time knob of a delay (Sync off: milliseconds)
int FxMsTwin(int type, int i) {
  const FxDef& d = FxInfo(type);
  if (d.syncP < 0 || d.noteP != i || d.msP < 0) return -1;
  return d.msP;
}

struct XRouteOut { int src, kind, a, b, par; float depth; };

// a chain ("chain <scope> a b" + its "fx" lines); mods on its knobs go to xr (kind / a / b given) when it has a route kind
void ConvertChain(const XN* ch, const char* scope, int a, int b, Out& o, Vec<XRouteOut>* xr, int xkind, Ctx& c) {
  if (!ch) return;
  bool any = false;
  for (int i = 0; i < ch->kids.n; i++) any |= ch->kids[i]->tag == "Effect";
  if (!any) return;
  o.put("chain %s %d %d %d %g\n", scope, a, b, ch->b("IsActive", true) ? 1 : 0, 1.0);
  for (int i = 0; i < ch->kids.n; i++) {
    const XN& E = *ch->kids[i];
    if (!(E.tag == "Effect")) continue;
    int slot = Index(E.name(), "Effect");
    if (slot < 0 || slot >= FxChain::kSlots) continue;
    int type = FxByName(E.a("EffectType") ? E.a("EffectType") : "");
    if (type <= 0) { c.skippedMods++; continue; }
    const FxDef& d = FxInfo(type);
    FxSlot s;
    s.type = type;
    for (int k = 0; k < kFxParams; k++) s.p[k] = k < d.nParams ? d.p[k].def : 0;
    s.trim = s.mix = s.level = 1;
    s.active = E.b("IsActive", true) ? 1 : 0;
    bool synced = d.syncP >= 0 ? d.p[d.syncP].def > 0.5f : false;
    if (d.syncP >= 0) {   // the Sync button decides which time knob the file's one time value is
      const char* sn = nullptr;
      for (int k = 0; k < E.k.n; k++) if (FxParamByName(type, E.k[k].c()) == d.syncP && !strchr(E.k[k].c(), '_')) sn = E.v[k].c();
      if (sn) synced = atof(sn) > 0.5;
    }
    for (int k = 0; k < E.k.n; k++) {
      const char* key = E.k[k].c();
      if (!strcmp(key, "name") || !strcmp(key, "version") || !strcmp(key, "EffectType") || !strcmp(key, "IsActive") || !strcmp(key, "IsFolded") ||
          !strcmp(key, "PresetName"))
        continue;
      char base[64];
      int src = MS_NONE;
      bool isMod = SplitMod(key, base, sizeof base, &src);
      int pi = FxParamByName(type, isMod ? base : key);
      if (pi >= 0 && pi < d.nParams && !synced) { int tw = FxMsTwin(type, pi); if (tw >= 0) pi = tw; }
      if (pi < 0) { c.skippedMods++; continue; }
      float n = Num(E.v[k].c(), 0.f);
      if (!isMod) n = Clamp(n, 0.f, 1.f);
      if (isMod) {
        if (!xr || !xkind) { c.skippedMods++; continue; }
        int par = XP_FX0 + slot * kXFxPars + (pi == 100 ? 12 : pi == 101 ? 13 : pi == 102 ? 14 : pi);
        if (pi < 100 && pi >= 12) { c.skippedMods++; continue; }
        xr->push({src, xkind, a, b, par, Clamp(n, -1.f, 1.f)});
        continue;
      }
      if (pi == 100) s.trim = Clamp(n, 0.f, 1.f);
      else if (pi == 101) s.mix = Clamp(n, 0.f, 1.f);
      else if (pi == 102) s.level = Clamp(n, 0.f, 1.f);
      else if (d.p[pi].kind == FK_MENU) s.p[pi] = Clamp(d.p[pi].mn + floorf(n * (d.p[pi].mx - d.p[pi].mn) + 1e-4f), Min(d.p[pi].mn, d.p[pi].mx), Max(d.p[pi].mn, d.p[pi].mx));   // (a menu: the item the travel reaches - 0.99999 x 32 is item 31, as designed; 10.94: + 1e-4 so a
      // value saved as a float just under k / (N - 1), e.g. 5/6 = 0.83333331, is still item k)
      else if (d.p[pi].kind == FK_BOOL) s.p[pi] = n >= 0.5f ? 1.f : 0.f;
      else if (d.p[pi].kind == FK_NOTE && type == FX_BLOOM) s.p[pi] = Clamp(floorf(n * (d.p[pi].mx - d.p[pi].mn) + 1e-4f) + d.p[pi].mn, d.p[pi].mn, d.p[pi].mx);   // 11.0: Bloom's note is the entry the travel reaches (measured), as a menu
      else s.p[pi] = FxFromNorm(d.p[pi], n);
    }
    // 11.0: Drum Dynamics saved with Attack, Sustain and Fast all 0 loads as its defaults in the design (measured)
    if (type == FX_DRUMDYN && s.p[0] == 0 && s.p[1] == 0 && s.p[2] == 0) { s.p[0] = d.p[0].def; s.p[1] = d.p[1].def; }
    Str t;
    FxSaveSlot(s, t);
    o.put("fx %s %d %d %d %s\n", scope, a, b, slot, t.c());
  }
}

// ---------------------------------------------------------------- one pad (its layers, name, effects)
void ConvertPad(const XN& P, int pad, Out& o, Vec<XRouteOut>& xr, Ctx& c, int self = -2) {   // (self: its own pad for Pad Linking; -1 none - a pad file)
  PadParams lp[Pad::kLayers];
  Str path[Pad::kLayers], lname[Pad::kLayers];
  bool used[Pad::kLayers] = {};
  const XN* lx[Pad::kLayers] = {};
  for (int i = 0; i < P.kids.n; i++) {
    const XN& L = *P.kids[i];
    if (!(L.tag == "Layer")) continue;
    int l = Index(L.name(), "Layer");
    if (l < 0 || l >= Pad::kLayers) continue;
    lp[l] = PadParams();
    lx[l] = &L;
    ConvertLayer(L, lp[l], c, &path[l]);
    if (const char* nm = L.str("FixedString", "LayerName")) lname[l] = nm;
    used[l] = !path[l].empty();
    // the layer's own mixer channel: its modulated fader / pan (XRoutes, travel units)
    for (int k = 0; k < L.k.n; k++) {
      char base[64];
      int src;
      if (!SplitMod(L.k[k].c(), base, sizeof base, &src)) continue;
      int par = !strcmp(base, "Gain") || !strcmp(base, "LayerGain") ? XP_LEVEL : !strcmp(base, "Pan") || !strcmp(base, "LayerPan") ? XP_PAN : -1;
      if (par >= 0) xr.push({src, XK_LAYER, pad, l, par, Clamp(Num(L.v[k].c(), 0.f), -1.f, 1.f)});
    }
    ConvertChain(L.kid("EffectChain"), "l", pad, l, o, &xr, XK_LAYER, c);
  }
  // the pad's own settings ride on layer 1's
  PadParams& p = lp[0];
  p.note = 36 + pad;
  {
    float n = Clamp(P.f("Gain", 0.7937005f), 0.f, 1.f);
    p.padLevel = n <= 0.0005f ? kDbOff - 1 : FaderPosToDb(n, 2.f);
  }
  p.padPan = Clamp(P.f("Pan", 0.5f), 0.f, 1.f) * 2 - 1;
  p.padPitch = Clamp(Clamp(P.f("Pitch", 0.5f), 0.f, 1.f) * 24 - 12, -12.f, 12.f);
  for (int s = 0; s < kAuxes; s++) p.psend[s] = Clamp(P.f(Str::fmt("AuxSend%d", s).c(), 0.f), 0.f, 1.f);
  p.mute = P.b("Mute", false) ? 1 : 0;
  p.solo = P.b("Solo", false) ? 1 : 0;
  // 10.18: Pad Linking (Link<n>="true": pad n plays along) and the colour label ("r, g, b, a": the nearest swatch)
  for (int n = 0; n < 64; n++)
    if (P.b(Str::fmt("Link%d", n).c(), false) && n != (self == -2 ? pad : self)) { if (n < 32) p.linkLo |= 1u << n; else p.linkHi |= 1u << (n - 32); }
  if (const char* pc = P.a("PadColour")) {
    int r = 0, g = 0, b = 0, a = 0;
    if (sscanf(pc, "%d , %d , %d , %d", &r, &g, &b, &a) >= 3 && (a > 0 || sscanf(pc, "%*d , %*d , %*d , %d", &a) != 1)) {
      r = Clamp(r, 0, 255); g = Clamp(g, 0, 255); b = Clamp(b, 0, 255);
      int best = 0;
      long bd = 1L << 30;
      for (int k = 1; k < 64; k++) {
        u32 cc = gMenuColours[k];
        long dr = (long)((cc >> 16) & 255) - r, dg = (long)((cc >> 8) & 255) - g, db = (long)(cc & 255) - b;
        long dd = dr * dr + dg * dg + db * db;
        if (dd < bd) { bd = dd; best = k; }
      }
      if (best) p.pcol = 8 + best;   // (the 8 named colours come first: kPadColourCount)
    }
  }
  if (const char* m = P.a("PadMode")) {
    p.layerMode = !strcmp(m, "Velocity split") ? LAYERS_VELOCITY : !strcmp(m, "Round robin") ? LAYERS_RR
                : !strcmp(m, "Round robin reset") ? LAYERS_RR_RESET : !strcmp(m, "Random") ? LAYERS_RANDOM : LAYERS_ALL;
  }
  for (int k = 0; k < P.k.n; k++) {   // the Pad Mixer channel's modulation
    char base[64];
    int src;
    if (!SplitMod(P.k[k].c(), base, sizeof base, &src)) continue;
    int par = !strcmp(base, "Gain") ? XP_LEVEL : !strcmp(base, "Pan") ? XP_PAN : !strcmp(base, "Pitch") ? XP_PITCH : -1;
    if (par < 0 && Index(base, "AuxSend") >= 0 && Index(base, "AuxSend") < 4) par = XP_SEND1 + Index(base, "AuxSend");
    if (par >= 0) xr.push({src, XK_PAD, pad, 0, par, Clamp(Num(P.v[k].c(), 0.f), -1.f, 1.f)});
    else c.skippedMods++;
  }
  const char* pname = P.str("FixedString", "PadName");
  bool anyLayer = false;
  for (int l = 0; l < Pad::kLayers; l++) anyLayer |= used[l];
  bool anyFx = false;
  if (const XN* ch = P.kid("EffectChain")) anyFx = ch->kids.n > 0;
  if (!anyLayer && !anyFx && !(pname && *pname) && !p.linkLo && !p.linkHi && !p.pcol) return;   // (10.18: an empty pad that triggers others, or has a label, stays)
  o.put("pad %d %s\n", pad, PadParamsText(p).c());
  if (pname && *pname) o.put("padname %d %s\n", pad, pname);
  for (int l = 0; l < Pad::kLayers; l++)
    if (used[l] && !lname[l].empty()) o.put("layername %d %d %s\n", pad, l, lname[l].c());
  if (used[0]) o.put("file %d %s\n", pad, path[0].c());
  for (int l = 1; l < Pad::kLayers; l++) {
    if (!used[l]) continue;
    o.put("layer %d %d %s\n", pad, l, PadParamsText(lp[l]).c());
    o.put("lfile %d %d %s\n", pad, l, path[l].c());
  }
  for (int l = 0; l < Pad::kLayers; l++) {   // 10.16: a layer whose file isn't found keeps its markers in frames (for when it is)
    if (!used[l] || !lx[l] || FileExists(path[l].c())) continue;
    const XN* se = lx[l]->kid("AudioFileMarkers", "StartEndMarkers");
    const XN* lm = lx[l]->kid("AudioFileMarkers", "LoopMarkers");
    if (!se && !lm) continue;
    auto at = [](const XN* m, const char* k) { return m && m->has(k) ? Max(0.f, m->f(k, 0)) : -1.f; };   // (-1: not given - it stays as it is)
    o.put("lmark %d %d %.0f %.0f %.0f %.0f\n", pad, l, at(se, "StartSample"), at(se, "EndSample"), at(lm, "StartSample"), at(lm, "EndSample"));
  }
  ConvertChain(P.kid("EffectChain"), "p", pad, 0, o, &xr, XK_PAD, c);
}

// ---------------------------------------------------------------- patterns
int ResByName(const char* s) {
  for (int r = 0; r < RES_COUNT; r++) if (!strcmp(kResNames[r], s)) return r;
  return RES_16;
}
// a step attribute -> a lane and its value (n: the graph's travel 0..1)
int LaneByName(const char* key) {
  static const struct { const char* n; int lane; } m[] = {{"CoarsePitch", LANE_COARSE}, {"PitchCoarse", LANE_COARSE}, {"FinePitch", LANE_FINE},
                                                         {"PitchFine", LANE_FINE},     {"Repeats", LANE_REPEAT},     {"Reverse", LANE_REVERSE},
                                                         {"Pan", LANE_PAN},            {"Shift", LANE_SHIFT},        {"Octave", LANE_OCTAVE},
                                                         {"StartPoint", LANE_START},   {"ForcedLayer", LANE_FORCE},  {"ForceLayer", LANE_FORCE},
                                                         {"Probability", LANE_PROB},   {"LoopStart", LANE_LOOPS},    {"LoopEnd", LANE_LOOPE}};
  for (auto& e : m) if (!strcmp(key, e.n)) return e.lane;
  char nk[64], a[64];
  Norm(key, nk, sizeof nk);
  for (int l = LANE_VEL + 1; l < LANE_PFX1; l++) {   // "FilterCutoff" = "Filter Cutoff", "AmpEnvelopeAttack" ~ "Amp Env Attack"
    Norm(kLanes[l].name, a, sizeof a);
    if (!strcmp(a, nk)) return l;
  }
  if (!strncmp(nk, "ampenvelope", 11) || !strncmp(nk, "freeenvelope", 12)) {
    char t[64];
    snprintf(t, sizeof t, "%senv%s", nk[0] == 'a' ? "amp" : "free", nk + (nk[0] == 'a' ? 11 : 12));
    for (int l = LANE_VEL + 1; l < LANE_PFX1; l++) {
      Norm(kLanes[l].name, a, sizeof a);
      if (!strcmp(a, t)) return l;
    }
  }
  if (!strncmp(nk, "send", 4) && nk[4] >= '1' && nk[4] <= '4' && !nk[5]) return LANE_SEND1 + nk[4] - '1';
  return -1;
}
int LaneValue(int lane, float n) {
  const LaneInfo& L = kLanes[lane];
  n = Clamp(n, 0.f, 1.f);
  if (lane == LANE_REPEAT) return Clamp((int)lroundf(1 + n * 7), 1, 8);
  if (lane == LANE_REVERSE) return n > 0.5f ? 1 : 0;
  return Clamp((int)lroundf(L.mn + n * (L.mx - L.mn)), (int)L.mn, (int)L.mx);
}

void ConvertPattern(const XN& S, int pi, Out& o, Ctx& c) {
  int len = S.i("PatternSteps", 16, 1, 1 << 20);
  if (len > Pattern::kMaxSteps) c.cutSteps++;
  len = Clamp(len, 1, Pattern::kMaxSteps);
  int res = ResByName(S.a("Resolution") ? S.a("Resolution") : "1/16");
  const char* sm = S.a("SyncMode") ? S.a("SyncMode") : "";
  bool gated = strstr(sm, "Gate") != nullptr, restart = strstr(sm, "Restart") != nullptr || strstr(sm, "Retrig") != nullptr;
  o.put("pat %d len=%d res=%d gated=%d restart=%d remix=0 mute=0,0 solo=0,0 lock=0 tlock=0,0\n", pi, len, res, gated ? 1 : 0, restart ? 1 : 0);
  if (const char* nm = S.str("VFixedString_64", "PatternName")) if (*nm) o.put("pname %d %s\n", pi, nm);
  u8 tl[Pattern::kRows] = {};
  bool anyTl = false;
  for (int t = 0; t < S.kids.n; t++) {
    const XN& T = *S.kids[t];
    if (!(T.tag == "Track")) continue;
    int r = Index(T.name(), "Track");
    if (r < 0 || r >= Pattern::kRows) continue;
    int tlen = T.i("TrackLength", len, 1, Pattern::kMaxSteps);
    if (tlen != len) { tl[r] = (u8)tlen; anyTl = true; }
    u8 vel[Pattern::kMaxSteps] = {};
    static signed char lane[LANE_PFX1][Pattern::kMaxSteps];
    bool laneUsed[LANE_PFX1] = {};
    memset(lane, 0, sizeof lane);
    for (int l = 0; l < LANE_PFX1; l++)
      for (int k = 0; k < Pattern::kMaxSteps; k++) lane[l][k] = (signed char)kLanes[l].def;
    int dur[Pattern::kMaxSteps] = {};
    int evStart = -1, prevOn = -1;   // the event a tied step lengthens, the last step that sounded or was tied
    for (int s = 0; s < T.kids.n; s++) {
      const XN& St = *T.kids[s];
      if (!(St.tag == "Step")) continue;
      int k = Index(St.name(), "S");
      if (k < 0) continue;
      if (k >= Pattern::kMaxSteps) { if (St.b("State", false)) c.cutSteps++; continue; }
      bool on = St.b("State", false);
      if (on && St.b("LinkToPrevious", false) && evStart >= 0 && prevOn == k - 1) {
        dur[evStart] = (dur[evStart] ? dur[evStart] : 16) + 16;   // (16ths of a step)
        prevOn = k;
        continue;
      }
      if (on) {
        // 10.61: the design plays a step's velocity on a scale of 128 (engine.cpp); stored as the 1..127 that plays it
        // (127 plays as 128, 64 as 65 ... 63 and below as themselves - only its 64 has no 1..127 of its own: 63)
        int q = Clamp((int)lroundf(Clamp(St.f("Velocity", 1.f), 0.f, 1.f) * 128.f), 1, 128);
        vel[k] = (u8)Clamp(q <= 63 ? q : q - 1, 1, 127);
        evStart = prevOn = k;
      }
      for (int a = 0; a < St.k.n; a++) {
        const char* key = St.k[a].c();
        if (!strcmp(key, "name") || !strcmp(key, "State") || !strcmp(key, "Velocity") || !strcmp(key, "LinkToPrevious")) continue;
        int ln = LaneByName(key);
        if (ln <= LANE_VEL || ln >= LANE_PFX1) continue;
        lane[ln][k] = (signed char)LaneValue(ln, Num(St.v[a].c(), 0.f));
        laneUsed[ln] = true;
      }
    }
    bool anyVel = false;
    for (int k = 0; k < Pattern::kMaxSteps; k++) anyVel |= vel[k] != 0;
    bool anyLane = false;
    for (int l = 0; l < LANE_PFX1; l++) anyLane |= laneUsed[l];
    if (!anyVel && !anyLane) continue;
    int last = Pattern::kMaxSteps - 1;
    while (last > 0 && !vel[last]) last--;
    char hex[Pattern::kMaxSteps * 4 + 8];
    for (int k = 0; k <= last; k++) sprintf(hex + k * 2, "%02x", vel[k]);
    o.put("row %d %d %s\n", pi, r, hex);
    for (int l = LANE_VEL + 1; l < LANE_PFX1; l++) {
      if (!laneUsed[l]) continue;
      for (int k = 0; k < Pattern::kMaxSteps; k++) sprintf(hex + k * 2, "%02x", (lane[l][k] + 128) & 255);
      o.put("lane %d %d %s %s\n", pi, r, kLanes[l].key, hex);
    }
    bool anyDur = false;
    for (int k = 0; k < Pattern::kMaxSteps; k++) anyDur |= dur[k] != 0;
    if (anyDur) {
      for (int k = 0; k < Pattern::kMaxSteps; k++) sprintf(hex + k * 4, "%04x", Clamp(dur[k], 0, 0xffff));
      o.put("dur %d %d %s\n", pi, r, hex);
    }
  }
  if (anyTl) {
    Str t = Str::fmt("tlen %d ", pi);
    for (int r = 0; r < Pattern::kRows; r++) t += Str::fmt(r ? ",%d" : "%d", tl[r]).c();
    o.put("%s\n", t.c());
  }
}

// ---------------------------------------------------------------- TransMod slots
int ModTypeByName(const char* s) {
  for (int t = 1; t < MT_COUNT; t++) if (!strcmp(kModTypeTip[t], s)) return t;
  return MT_NONE;
}
// a modulator's knob by its name in the file: the index into ModSlot::p (-1 none)
int ModParamIndex(int t, const char* b) {
  int st;
  if (t == MT_SEQ && (st = Index(b, "Step")) >= 1 && st <= kSeqSteps) return kSeqStep0 + st - 1;
  if (t == MT_SEQ && !strcmp(b, "Drunk")) return 4;
  if (t == MT_SEQ && !strcmp(b, "Reverse")) return 5;
  if (t == MT_SEQ && !strcmp(b, "Trig")) return kSeqTR;
  const char* want = b;   // (the file's names are the knobs' tooltips, a few spelt otherwise)
  if (t == MT_LFO && !strcmp(b, "Shape")) want = "Waveform";
  else if (t == MT_MLFO && !strcmp(b, "Asymmetry")) want = "Shape";
  else if (!strcmp(b, "NumberOfSteps")) want = "Steps";
  else if (!strcmp(b, "Operator")) want = "Operation";
  else if (!strcmp(b, "SourceA")) want = "Source A";
  else if (!strcmp(b, "SourceB")) want = "Source B";
  const ModTypeInfo& ti = ModType(t);
  char nw[48], a2[48];
  Norm(want, nw, sizeof nw);
  for (int j = 0; j < ti.n; j++) {
    Norm(ti.p[j].tip ? ti.p[j].tip : ti.p[j].label, a2, sizeof a2);
    if (!strcmp(a2, nw)) return j;
  }
  return -1;
}
void ConvertModulator(const XN& M, int k, Out& o, Vec<XRouteOut>& slotXr, Ctx& c) {
  int t = ModTypeByName(M.a("Type") ? M.a("Type") : "");
  if (t == MT_NONE) return;
  ModSlot ms;
  ms.type = t;
  ms.setDefaults();
  const ModTypeInfo& ti = ModType(t);
  if (M.has("Sync_ActualParameter")) ms.sync = M.f("Sync_ActualParameter", 1) > 0.5f ? 1 : 0;   // (first: the rates read by it)
  for (int i = 0; i < M.k.n; i++) {
    const char* key = M.k[i].c();
    const char* u = strstr(key, "_ActualParameter");
    if (!u) {
      int e, pd, src;
      char base[64];
      if ((e = Index(key, "EngTrig")) >= 0 && e < 8 && M.b(key, false)) ms.rsPat |= 1 << e;
      else if (sscanf(key, "PadTrig%d-%d", &e, &pd) == 2 && e >= 0 && e < 8 && pd >= 0 && pd < 64 && M.b(key, false)) {
        ms.rsEngine = e;
        ms.rsPads |= 1ull << pd;
      } else if (!strcmp(key, "ResetAtStart")) ms.rsTransport = M.b(key, false) ? 1 : 0;
      else if (SplitMod(key, base, sizeof base, &src)) {   // TransMod on the modulator's own knob (travel units)
        int pi = ModParamIndex(t, base);
        if (pi >= 0) slotXr.push({src, XK_SLOT, k, 0, pi, Clamp(Num(M.v[i].c(), 0.f), -1.f, 1.f)});
        else c.skippedMods++;
      }
      continue;
    }
    Str base;
    base.set(key, (int)(u - key));
    float n = Clamp(Num(M.v[i].c(), 0.f), 0.f, 1.f);
    if (base == "Sync") continue;
    int pi = ModParamIndex(t, base.c());
    if (pi < 0) continue;
    if (pi >= ti.n) { ms.p[pi] = pi >= kSeqStep0 ? n : (n > 0.5f ? 1.f : 0.f); continue; }   // (the Mini Sequencer's steps and buttons)
    const ModParamDef& d = ti.p[pi];
    float v = KnobNToVal(n, d.mn, d.mx, d.kind == 4 ? 3.f : 1.f);
    if (d.kind == 3) v = d.mn + floorf(n * (d.mx - d.mn));   // (a menu: as the effects' menus)
    else if (d.kind == 6) v = roundf(v);   // (stepped knobs round)
    else if ((d.kind == 1 || d.kind == 7) && ms.sync)   // 10.46 (measured): a synced rate is entry floor(travel x 50) of the list
      v = (float)Min(kModRates - 1, (int)floor((double)n * kModRates));   //  (0.60 and 0.61 both 1/4 note; was rounded travel x 49)
    ms.p[pi] = Clamp(v, Min(d.mn, d.mx), Max(d.mn, d.mx));
  }
  Str line = Str::fmt("tmi %d %d %d %d %d %d %llu", k, ms.type, ms.sync, ms.rsTransport, ms.rsPat, ms.rsEngine, ms.rsPads);
  for (int i = 0; i < kModSlotParams; i++) line += Str::fmt(" %g", ms.p[i]).c();
  o.put("%s\n", line.c());
}

void PutXRoutes(const Vec<XRouteOut>& xr, Out& o) {
  int n = 0;
  for (int i = 0; i < xr.n && n < kXRoutes; i++) {
    if (fabsf(xr[i].depth) < 1e-6f) continue;
    o.put("xr2 %d %d %d %d %d %g\n", xr[i].src, xr[i].kind, xr[i].a, xr[i].b, xr[i].par, xr[i].depth);
    n++;
  }
}

// the MIDI mappings of a BindingMap (a preset's, or a mapping file's)
// 10.19 (as designed): a mapping in a file is a message (what the control sends) with up to six indices (engine, pad,
//   layer ...) and a value or two (a layer setting's number, a send's number ...); Min / Max are the control's own travel
//   (0 - 1). Its Path / Name are what the mapping table shows, kept as they are. Each becomes the same Heist control's
//   mapping (the button ids are Heist's own, the knobs' ranges as Learn gives them).
struct BindT { int t = -1; float lo = 0, hi = 1, curve = 1; int law = 0; };
static int BtnT(const char* id, int i = 0) { return Plugin::MAPT_BTN + (int)(HashId(id, i) & 0xFFFFFF); }
static int GvalT(const char* id) { return Plugin::MAPT_GVAL + (int)(HashId(id) & 0xFFFFFF); }
// the layer settings in the design's order (its message's first value)
static const struct { const char* key; float lo, hi, curve; int law; } kLayerParamT[42] = {
    {"level", -60, 6, 2, 1}, {"pan", -1, 1, 1, 0}, {"level", -60, 6, kCurveCubicDb, 0}, {"pan", -1, 1, 1, 0},   // Gain, Pan (the Layer Mixer's), VoiceGain, VoicePan
    {"oct", -4, 4, 1, 0}, {"tune", -12, 12, 1, 0}, {"fine", -100, 100, 1, 0}, {"pre", 0, 1, 3, 0},
    {"cutoff2", 0, 1, 1, 0}, {"reso", 0, 1, 1, 0}, {"fsub2", 0, 1, 1, 0}, {"drive2", 0, 1, 1, 0}, {"falg", 0, 1, 1, 0}, {"fon", 0, 1, 1, 0},
    {"attack", 0, 10, 4, 0}, {"decay", 0, 10, 4, 0}, {"sus", 0, 1, 1, 0}, {"hold", 0, 60, 4, 0}, {"rel", 0, 15, 4, 0},
    {"ac", -1, 1, 1, 0}, {"dc", -1, 1, 1, 0}, {"rc", -1, 1, 1, 0},
    {"fea", 0, 10, 4, 0}, {"fed", 0, 10, 4, 0}, {"fes", 0, 1, 1, 0}, {"feh", 0, 60, 4, 0}, {"fer", 0, 15, 4, 0},
    {"feac", -1, 1, 1, 0}, {"fedc", -1, 1, 1, 0}, {"ferc", -1, 1, 1, 0},
    {"soff", 0, 1, 1, 0}, {"eoff", 0, 1, 1, 0}, {"loops", 0, 1, 1, 0}, {"loope", 0, 1, 1, 0}, {"lrel", 0, 1, 1, 0}, {"lalt", 0, 1, 1, 0},
    {"xf", 0, 1, 1, 0}, {"xc", -1, 1, 1, 0}, {"ts", 0, 1, 1, 0}, {"tsa", 0.01f, 8, 1, 2}, {"tst", 0, 1, 1, 0}, {"tsf", 0, 1, 1, 0}};
static int PathNum(const char* path, const char* word) {   // "Engine 2 | Pad 5" -> 2 for "Engine", 5 for "Pad" (-1: none)
  if (!path) return -1;
  size_t n = strlen(word);
  for (const char* q = path; (q = strstr(q, word)); q += n) {
    bool start = q == path || q[-1] == ' ' || q[-1] == '|';
    if (start && q[n] == ' ' && q[n + 1] >= '0' && q[n + 1] <= '9') return atoi(q + n + 1);
  }
  return -1;
}
static BindT BindingTarget(const char* msg, const int* I, int v0, int v1, const char* path, const char* name) {
  BindT r;
  auto is = [&](const char* m) { return !strcmp(msg, m); };
  auto lay = [&](const char* key, float lo = 0, float hi = 1, float curve = 1, int law = 0) {
    r.t = Plugin::FieldTarget(I[0], I[1], Max(0, I[2]), key); r.lo = lo; r.hi = hi; r.curve = curve; r.law = law;
  };
  auto pad = [&](const char* key, float lo = 0, float hi = 1, float curve = 1, int law = 0) {
    r.t = Plugin::FieldTarget(I[0], I[1], 0, key); r.lo = lo; r.hi = hi; r.curve = curve; r.law = law;
  };
  const int E = Plugin::kEngines;
  if (is("e_setMacroValue")) { if (I[0] >= 0 && I[0] < 4) r.t = Plugin::MAPT_MACRO1 + I[0]; }
  else if (is("e_lockAllPads")) r.t = BtnT("br.lockall", 0);
  else if (is("e_lockAllPatterns")) r.t = BtnT("br.lockall", 1);
  // a layer's settings
  else if (is("e_setLayerParameter")) { if (v0 >= 0 && v0 < 42) lay(kLayerParamT[v0].key, kLayerParamT[v0].lo, kLayerParamT[v0].hi, kLayerParamT[v0].curve, kLayerParamT[v0].law); }
  else if (is("e_setLayerCutMode")) lay("choke");
  else if (is("e_setLayerPlayMode")) lay("mode");
  else if (is("e_setLayerEnvelopeTracking")) lay("etrk");
  else if (is("e_setLayerReverseStatus")) lay("rev");
  else if (is("e_setLayerPhasePosition")) lay("phase");
  else if (is("e_setLayerSynthesisMode")) lay("vint");
  else if (is("e_setLayerMute")) lay("lmute");
  else if (is("e_setLayerSolo")) lay("lsolo");
  else if (is("e_setLayerAudioFileStartSample01")) lay("start");
  else if (is("e_setLayerAudioFileEndSample01")) lay("end");
  else if (is("e_setLayerAudioFileLoopStartSample01")) lay("lms");
  else if (is("e_setLayerAudioFileLoopEndSample01")) lay("lme");
  else if (is("e_setLayerSendDepth")) { static const char* k[4] = {"ls1", "ls2", "ls3", "ls4"}; if (v0 >= 0 && v0 < 4) lay(k[v0]); }
  // a pad's
  else if (is("e_setPadParameter")) {   // Gain, Pan, V2A, Pitch
    if (v1 == 0) pad("plev", -100, 6, 2, 1);
    else if (v1 == 1) pad("ppan", -1, 1);
    else if (v1 == 2) pad("vel");
    else if (v1 == 3) pad("ppit", -12, 12);
  }
  else if (is("e_setPadSendLevel")) { static const char* k[4] = {"ps1", "ps2", "ps3", "ps4"}; if (v0 >= 0 && v0 < 4) pad(k[v0]); }
  else if (is("e_mutePad")) pad("mute");
  else if (is("e_soloPad")) pad("solo");
  else if (is("e_setPadLayerMode01")) pad("lmode");
  // an engine's (the Global Mixer, the engine buttons, its pattern settings)
  else if (is("e_setEngineParameter")) {   // Gain, Pan, Pitch
    if (I[0] >= 0 && I[0] < E) {
      if (v1 == 0) r.t = Plugin::MAPT_ENGINE1 + I[0];
      else if (v1 == 1) { r.t = Plugin::MAPT_GCH + I[0] * 8 + 1; r.lo = -1; }
      else if (v1 == 2) { r.t = Plugin::MAPT_GCH + I[0] * 8 + 2; r.lo = -12; r.hi = 12; }
    }
  }
  else if (is("e_setEngineSendLevel")) { if (I[0] >= 0 && I[0] < E && v0 >= 0 && v0 < 4) r.t = Plugin::MAPT_GCH + I[0] * 8 + 3 + v0; }
  else if (is("e_muteEngine") || is("e_soloEngine")) {
    bool mute = is("e_muteEngine");
    if (I[0] >= 0 && I[0] < E) {
      if (path && !strcmp(path, "Global")) r.t = BtnT("eng.btn", I[0] * 3 + (mute ? 0 : 2));   // the engine's own M / S (by its selector)
      else r.t = (mute ? Plugin::MAPT_EMUTE1 : Plugin::MAPT_ESOLO1) + I[0];
    }
  }
  else if (is("e_setPatternPowerState")) { if (I[0] >= 0 && I[0] < E) r.t = BtnT("eng.btn", I[0] * 3 + 1); }
  else if (is("e_selectEngine")) { if (I[0] >= 0 && I[0] < E) r.t = BtnT("eng.sel", I[0]); }
  else if (is("e_updatePatternLengthFromBinding") || is("e_setPatternStepCount")) { if (I[0] >= 0 && I[0] < E) r.t = Plugin::MAPT_ESET + I[0] * 128 + Plugin::ESET_STEPS; }
  else if (is("e_updateStepLengthFromBinding") || is("e_setPatternStepLength")) { if (I[0] >= 0 && I[0] < E) r.t = Plugin::MAPT_ESET + I[0] * 128 + Plugin::ESET_RES; }
  else if (is("e_setEngineTempoNum")) { if (I[0] >= 0 && I[0] < E) r.t = Plugin::MAPT_ESET + I[0] * 128 + Plugin::ESET_TMNUM; }
  else if (is("e_setEngineTempoDenom")) { if (I[0] >= 0 && I[0] < E) r.t = Plugin::MAPT_ESET + I[0] * 128 + Plugin::ESET_TMDEN; }
  else if (is("e_setEngineSwingTemplateDepth")) { if (I[0] >= 0 && I[0] < E) { r.t = Plugin::MAPT_ESET + I[0] * 128 + Plugin::ESET_SWING; r.hi = 100; } }
  else if (is("e_setEngineMode")) { if (I[0] >= 0 && I[0] < E) r.t = Plugin::MAPT_ESET + I[0] * 128 + Plugin::ESET_PADMODE; }
  else if (is("e_setTrackEndPoint") || is("e_setTrackLength")) {
    int tr = I[4] >= 0 ? I[4] : I[1];
    if (I[0] >= 0 && I[0] < E && tr >= 0 && tr < 64) r.t = Plugin::MAPT_ESET + I[0] * 128 + Plugin::ESET_TRACKLEN + tr;
  }
  // the pattern toolbar and its arrows (they act on the engine shown)
  else if (is("e_updatePatternGateFromBinding")) r.t = BtnT("tb.gated");
  else if (is("e_updatePatternRestartFromBinding")) r.t = BtnT("tb.restart");
  else if (is("e_updateQuantizeFromBinding")) r.t = BtnT("tb.quant");
  else if (is("e_updateDuplicatePatternFromBinding")) r.t = BtnT("tb.dup");
  else if (is("e_updatePatternRemixFromBinding")) r.t = BtnT("tb.remix");
  else if (is("e_updatePatternCopyToNextFromBinding")) r.t = BtnT("tb.copy");
  else if (is("e_selectNextPad")) r.t = BtnT("nav.b", 0);
  else if (is("e_selectPreviousPad")) r.t = BtnT("nav.b", 1);
  else if (is("e_updateNudgeTrackBackFromBinding")) r.t = BtnT("nav.b", 2);
  else if (is("e_updateNudgeTrackForwardFromBinding")) r.t = BtnT("nav.b", 3);
  else if (is("e_updateNudgeBackFromBinding")) r.t = BtnT("nav.b", 4);
  else if (is("e_updateNudgeForwardFromBinding")) r.t = BtnT("nav.b", 5);
  else if (is("e_setInstoGraphValue")) r.t = GvalT("tb.grec");
  else if (is("e_setNoteEraseState")) r.t = BtnT("pb.eraser");
  // the Global Mixer's auxes and master
  else if (is("e_setGlobalAuxGain")) { if (I[0] >= 0 && I[0] < kAuxes) r.t = Plugin::MAPT_AUX1 + I[0]; }
  else if (is("e_muteGlobalAux") || is("e_soloGlobalAux") || is("e_setGlobalAuxPrePost")) {
    if (I[0] >= 0 && I[0] < kAuxes) {
      u32 base = HashId("strip", 3 * 100000 + I[0] * 16);   // (the Aux strip's buttons: Mute +2, Solo +3, Pre +7; 3 = MIXK_AUX in app.cpp - keep the two in step)
      r.t = Plugin::MAPT_BTN + (int)((base + (is("e_muteGlobalAux") ? 2 : is("e_soloGlobalAux") ? 3 : 7)) & 0xFFFFFF);
    }
  }
  else if (is("e_setMasterChannelGain")) r.t = Plugin::MAPT_MASTER;
  else if (is("e_setMasterChannelTune")) { r.t = Plugin::MAPT_GCH + (E + kAuxes) * 8 + 2; r.lo = -12; r.hi = 12; }
  // an effect's own knob: its engine / pad / layer and slot, or an aux's / the master's (by the path); the knob by its name
  else if (is("e_setFXParameter")) {
    int kind = -1, e = I[0], pd = I[1], l = I[2], slot = I[3];
    if (path && !strncmp(path, "Aux ", 4)) { kind = 3; e = atoi(path + 4) - 1; }
    else if (path && !strncmp(path, "Master", 6)) kind = 4;
    else kind = l >= 0 ? 0 : pd >= 0 ? 1 : 2;
    if (slot < 0) slot = PathNum(path, "FX") - 1;
    int type = 0;
    if (path) {   // "... | Limiter | FX 1": the device's name is the part before the last
      const char* last = strrchr(path, '|');
      if (last) {
        const char* q = last;
        while (q > path && q[-1] == ' ') q--;
        const char* b = q;
        while (b > path && b[-1] != '|') b--;
        while (*b == ' ') b++;
        char dn[64];
        snprintf(dn, sizeof dn, "%.*s", (int)Clamp((long)(q - b), 0L, 63L), b);
        while (dn[0] && dn[strlen(dn) - 1] == ' ') dn[strlen(dn) - 1] = 0;
        type = FxByName(dn);
      }
    }
    int k = type > 0 && name ? FxParamByName(type, name) : -1;
    if (k < 0 || k >= kFxParams) k = -1;
    if (k >= 0) r.t = Plugin::FxTarget(kind, e, pd, l, slot, k);
  }
  // transport, undo, the browser, panels, scenes
  else if (is("e_togglePlayback")) r.t = BtnT("tr.play");
  else if (is("e_toggleRecord")) r.t = BtnT("tr.rec");
  else if (is("e_grabRetroRecording")) r.t = BtnT("tr.retro");
  else if (is("e_songSetActive")) r.t = BtnT("tr.song");
  else if (is("e_toggleMetronome")) r.t = BtnT("tr.r2", 0);
  else if (is("e_toggleQuantize")) r.t = BtnT("tr.r2", 1);
  else if (is("e_songSetInternalLoopActive")) r.t = BtnT("tr.r2", 3);
  else if (is("e_returnToZero")) r.t = BtnT("tr.r2", 4);
  else if (is("e_panic")) r.t = BtnT("tr.panic");
  else if (is("e_updateUndo")) r.t = BtnT("tr.undo", 0);
  else if (is("e_updateRedo")) r.t = BtnT("tr.undo", 1);
  else if (is("e_setMetronomeLevel")) r.t = GvalT("tr.metvol");
  else if (is("e_updateBrowserPrevFile")) r.t = Plugin::MAPT_BROWSE_PREV;
  else if (is("e_updateBrowserNextFile")) r.t = Plugin::MAPT_BROWSE_NEXT;
  else if (is("e_updateBrowserEnter")) r.t = Plugin::MAPT_BROWSE_ENTER;
  else if (is("e_updateBrowserAutoMode")) r.t = BtnT("br.load");
  else if (is("e_updateBrowserSliceMode")) r.t = BtnT("br.slice");
  else if (is("e_updateBrowserParent")) r.t = BtnT("br.up");
  else if (is("e_updateBrowserRefresh")) r.t = BtnT("br.ref");
  else if (is("e_updateBrowserPreviewMode")) r.t = BtnT("br.auto");
  else if (is("e_stopPreview")) r.t = BtnT("br.stop");
  else if (is("e_setPreviewVolume")) r.t = GvalT("br.vol");
  else if (is("e_updateEditAllPads")) r.t = BtnT("pe.allp");
  else if (is("e_updateEditAllLayers")) r.t = BtnT("pe.alll");
  else if (is("e_updateShowSplits")) r.t = BtnT("pe.opts");
  else if (is("e_updateShowFreeEnvDisplay")) r.t = BtnT("wv.fenv");
  else if (is("e_switchToBrowserPanel")) r.t = BtnT("tab.l", 0);
  else if (is("e_switchToTransmodPanel")) r.t = BtnT("tab.l", 1);
  else if (is("e_switchToPatternPanel")) r.t = BtnT("tab.r", 0);
  else if (is("e_switchToLayerMixerPanel")) r.t = BtnT("tab.r", 1);
  else if (is("e_switchToPadMixerPanel")) r.t = BtnT("tab.r", 2);
  else if (is("e_switchToMixerPanel")) r.t = BtnT("tab.r", 3);
  else if (is("e_switchToScenesPanel")) r.t = BtnT("tab.r", 4);
  else if (is("e_switchToSongPanel")) r.t = BtnT("tab.r", 5);
  else if (is("e_switchToMappingPanel")) r.t = BtnT("tab.r", 6);
  else if (is("e_switchToMixPanel") || is("e_switchToSendsPanel") || is("e_switchToEffectPanel")) {
    int v = is("e_switchToMixPanel") ? 0 : is("e_switchToSendsPanel") ? 1 : 2;
    if (I[0] >= 0 && I[0] < 3) r.t = BtnT("mxview", (I[0] + 1) * 4 + v);
  }
  else if (is("e_sceneSnapshotToNext")) r.t = BtnT("sc.snap");
  else if (is("e_sceneTriggerNext")) r.t = BtnT("sc.arrow", 1);
  else if (is("e_sceneTriggerPrev")) r.t = BtnT("sc.arrow", 0);
  return r;
}
void ConvertBindings(const XN& bm, Out& g, Ctx& c) {
  for (int i = 0; i < bm.kids.n; i++) {
    const XN& B = *bm.kids[i];
    if (!(B.tag == "Binding")) continue;
    const char* pth = B.str("VFixedString_64", "Path");
    const char* nm = B.str("VFixedString_64", "Name");
    // 10.15: the mapping's kind (the binding's own Type, after its message)
    const char* ty = nullptr;
    for (int a = B.kids.n - 1; a >= 0 && !ty; a--)
      if (B.kids[a]->tag == "VString" && B.kids[a]->name() && !strcmp(B.kids[a]->name(), "Type")) ty = B.kids[a]->a("string");
    int mt = !ty ? MAPTYPE_CONT : !strcmp(ty, "Trigger") ? MAPTYPE_TRIGGER : !strcmp(ty, "Momentary") ? MAPTYPE_MOMENTARY
           : !strcmp(ty, "Latching") ? MAPTYPE_LATCHING : !strcmp(ty, "Gated") ? MAPTYPE_GATED
           : (!strcmp(ty, "Flip Flop") || !strcmp(ty, "FlipFlop")) ? MAPTYPE_FLIPFLOP : MAPTYPE_CONT;
    int ch = B.i("MajorIndex", 0, 0, 15), cc = B.i("MinorIndex", 0, 0, 127);
    // the message: its type, indices and values
    const XN* M = nullptr;
    for (int a = 0; a < B.kids.n && !M; a++) if (!strncmp(B.kids[a]->tag.c(), "TMessage", 8)) M = B.kids[a];
    const char* msg = M ? M->str("VString", "Type") : nullptr;
    int I[6];
    for (int k = 0; k < 6; k++) I[k] = M ? M->i(Str::fmt("Index%d", k).c(), -1, -1000000, 1000000) : -1;
    int V[3] = {-1, -1, -1};
    for (int k = 0; k < 3 && M; k++)
      if (const XN* vv = M->kid("VValue", Str::fmt("MessageValue%d", k).c()))
        if (const char* vs = vv->a("value")) V[k] = !strcmp(vs, "true") ? 1 : !strcmp(vs, "false") ? 0 : atoi(vs);
    BindT bt;
    if (msg) bt = BindingTarget(msg, I, V[0], V[1], pth, nm);
    else if (pth && !strcmp(pth, "Global") && nm && Index(nm, "Macro ") >= 1 && Index(nm, "Macro ") <= 4) bt.t = Plugin::MAPT_MACRO1 + Index(nm, "Macro ") - 1;   // (no message: by its name)
    if (bt.t < 0 || !Plugin::ValidMapTarget(bt.t)) { c.skippedMods++; continue; }
    bool focus = B.b("TargetMode", false);   // the Focus column (the selected engine / pad / layer)
    if (focus && !Plugin::FocusableTarget(bt.t)) {   // (only where Heist's Focus applies: else the mapping would do nothing)
      bool engBtn = false;
      for (int i = 0; i < 3 * Plugin::kEngines && !engBtn; i++) engBtn = bt.t == BtnT("eng.btn", i);
      focus = engBtn;
    }
    float mn = Clamp(B.f("Min", 0), 0.f, 1.f), mx = Clamp(B.f("Max", 1), 0.f, 1.f);
    Str nmS(nm ? nm : "");   // (a '|' would end the name early: the line's own separator)
    for (int i = 0; i < nmS.len; i++) if (nmS.s[i] == '|') nmS.s[i] = '/';
    g.put("map %d %d %d %d %g %g %g %g %g %d -1 %d|%s|%s\n", ch, cc, bt.t, mt, mn, mx, bt.lo, bt.hi, bt.curve, focus ? 1 : 0, bt.law,
          nmS.c(), pth ? pth : "");
  }
}
// an engine's pads (kit) and, for a preset, its patterns, mixer channel, effects and modulation
void ConvertEngine(const XN& E, int e, bool kitOnly, Out& o, Out& global, Ctx& c, const Vec<XRouteOut>* extra = nullptr) {
  Vec<XRouteOut> xr;
  if (extra) for (int i = 0; i < extra->n; i++) xr.push((*extra)[i]);   // (the modulators' own routes ride with engine 1)
  if (!kitOnly) {
    int curPat = 0;
    if (const XN* st = E.kid("EngineState")) curPat = st->i("CurrentPattern", 0, 0, Sequencer::kPatterns - 1);
    bool power = true;
    if (const XN* st = E.kid("EngineState")) power = st->b("PatternPower", true);
    o.put("seq cur=%d power=%d\ntmod 1 1\n", curPat, power ? 1 : 0);
    for (int i = 0; i < E.kids.n; i++)
      if (E.kids[i]->tag == "StepPattern") {
        int pi = Index(E.kids[i]->name(), "StepPattern");
        if (pi >= 0 && pi < Sequencer::kPatterns) ConvertPattern(*E.kids[i], pi, o, c);
      }
    // the Global Mixer's channel of this engine
    float n = Clamp(E.f("Gain", 0.7937005f), 0.f, 1.f);
    float lv = n <= 0.0005f ? kDbOff - 1 : FaderPosToDb(n, 2.f);
    global.put("gmix e %d %.9g %.9g %.9g %d %d %d %g %g %g %g\n", e, lv, Clamp(E.f("Pan", 0.5f), 0.f, 1.f) * 2 - 1, Clamp(Clamp(E.f("Pitch", 0.5f), 0.f, 1.f) * 24 - 12, -12.f, 12.f),
               E.b("Mute", false) ? 1 : 0, E.b("Solo", false) ? 1 : 0, OUT_MASTER, Clamp(E.f("AuxSend0", 0), 0.f, 1.f), Clamp(E.f("AuxSend1", 0), 0.f, 1.f), Clamp(E.f("AuxSend2", 0), 0.f, 1.f),
               Clamp(E.f("AuxSend3", 0), 0.f, 1.f));
    if (const char* nm = E.a("Name")) if (*nm) global.put("ename %d %s\n", e, nm);
    if (const char* kn = E.a("KitName")) if (*kn) global.put("kitname %d %s\n", e, kn);
    for (int k = 0; k < E.k.n; k++) {
      char base[64];
      int src;
      if (!SplitMod(E.k[k].c(), base, sizeof base, &src)) continue;
      int par = !strcmp(base, "Gain") ? XP_LEVEL : !strcmp(base, "Pan") ? XP_PAN : !strcmp(base, "Pitch") ? XP_PITCH : -1;
      int as = Index(base, "AuxSend");
      if (par < 0 && as >= 0 && as < 4) par = XP_SEND1 + as;
      if (par >= 0) xr.push({src, XK_ENGINE, e, 0, par, Clamp(Num(E.v[k].c(), 0.f), -1.f, 1.f)});
      else c.skippedMods++;
    }
    Out ech;
    ConvertChain(E.kid("EffectChain"), "e", e, 0, ech, &xr, XK_ENGINE, c);
    global.b.reserve(global.b.n + ech.b.n);
    for (int i = 0; i < ech.b.n; i++) global.b.push(ech.b[i]);
  }
  for (int i = 0; i < E.kids.n; i++)
    if (E.kids[i]->tag == "Pad") {
      int pad = Index(E.kids[i]->name(), "Pad");
      if (pad >= 0 && pad < Engine::kPads) ConvertPad(*E.kids[i], pad, o, xr, c);
    }
  PutXRoutes(xr, o);
}

}  // namespace

// the XML of such a file -> Heist's own text (a preset: the whole project; a kit: an engine's pads, as a .heistkit holds)
bool ConvertForeignText(const char* xml, const char* path, int kind, Str* out, Str* note) {
  XN* root = Parse(xml);
  if (!root) return false;
  Ctx c;
  c.dir = ParentFolder(path);
  {
    char nm[256];
    snprintf(nm, sizeof nm, "%s", PathFileName(path));
    if (char* dot = strrchr(nm, '.')) *dot = 0;
    c.stem = nm;
  }
  Out o;
  o.put("HEIST 2 %d\n", PLUG_VERSION);
  if (kind == 3) {   // a kit: the pads at the top level
    Out g;
    ConvertEngine(*root, 0, true, o, g, c);
  } else if (kind == 2) {   // 10.16: an engine file: <Engine> - its pads, patterns and the engine channel's effects (as a .heistengine)
    const XN* E = root->kid("Engine");
    if (!E) { delete root; return false; }
    Out g;
    ConvertEngine(*E, 0, false, o, g, c);
    // its name, kit name and Global Mixer channel (the engine's current pattern and Pattern power stay)
    if (const char* nm = E->a("Name")) if (*nm) o.put("ename2 %s\n", nm);
    if (const char* kn = E->a("KitName")) if (*kn) o.put("ekit %s\n", kn);
    {
      float n = Clamp(E->f("Gain", 0.7937005f), 0.f, 1.f);
      o.put("egm %.9g %.9g %.9g %d %d %g %g %g %g\n", n <= 0.0005f ? kDbOff - 1 : FaderPosToDb(n, 2.f), Clamp(E->f("Pan", 0.5f), 0.f, 1.f) * 2 - 1,
            Clamp(Clamp(E->f("Pitch", 0.5f), 0.f, 1.f) * 24 - 12, -12.f, 12.f), E->b("Mute", false) ? 1 : 0, E->b("Solo", false) ? 1 : 0,
            Clamp(E->f("AuxSend0", 0), 0.f, 1.f), Clamp(E->f("AuxSend1", 0), 0.f, 1.f), Clamp(E->f("AuxSend2", 0), 0.f, 1.f), Clamp(E->f("AuxSend3", 0), 0.f, 1.f));
    }
    o.put("echain 1\n");
    g.b.push(0);
    for (const char* q = g.b.d; *q;) {
      const char* eol = strchr(q, '\n');
      int len = eol ? (int)(eol - q) : (int)strlen(q);
      if (len > 8 && (!strncmp(q, "chain e 0 ", 10) || !strncmp(q, "fx e 0 ", 7))) {
        bool ch = q[0] == 'c';
        int skip = ch ? 10 : 7;
        o.put("%s E 0 %.*s\n", ch ? "chain" : "fx", len - skip, q + skip);
      }
      if (!eol) break;
      q = eol + 1;
    }
    o.put("end\n");
  } else if (kind == 4) {   // 10.16: a pad file: <Pad> - the selected pad's layers, settings and effects (as a .heistpad)
    const XN* P = root->kid("Pad");
    if (!P) { delete root; return false; }
    o.put("part pad\n");
    Vec<XRouteOut> xr;
    ConvertPad(*P, 0, o, xr, c, -1);
    PutXRoutes(xr, o);
    o.put("end\n");
  } else if (kind == 5) {   // 10.16: a pattern file: <StepPattern> - into the current pattern (as a .heistpattern)
    const XN* S = root->kid("StepPattern");
    if (!S) { delete root; return false; }
    o.put("part pattern\n");
    ConvertPattern(*S, 0, o, c);
    o.put("end\n");
  } else if (kind == 6) {   // 10.16: a pattern bank: <StepPattern0..> - all of this engine's patterns (as a .heistpatterns)
    o.put("part patterns\n");
    bool any = false;
    for (int i = 0, n = 0; i < root->kids.n; i++)
      if (root->kids[i]->tag == "StepPattern") {
        int pi = Index(root->kids[i]->name(), "StepPattern");
        if (pi < 0) pi = n;
        n++;
        if (pi >= Sequencer::kPatterns) continue;
        ConvertPattern(*root->kids[i], pi, o, c);
        any = true;
      }
    if (!any) { delete root; return false; }
    o.put("end\n");
  } else if (kind == 7) {   // 10.16: a mapping file: <BindingMap> - the MIDI mappings (as a .heistmap)
    const XN* bm = root->kid("BindingMap");
    if (!bm) { delete root; return false; }
    o.put("part mappings\n");
    ConvertBindings(*bm, o, c);
    o.put("end\n");
  } else {
    Out g, eng;
    Vec<XRouteOut> slotXr, globXr;   // the modulators' own knobs (kept with engine 1), the Aux / Master channels (the plug-in's)
    // macros (their names; a value the file keeps)
    for (int m = 0; m < 4; m++) {
      const char* nm = root->a(Str::fmt("Macro%dName", m).c());
      g.put("macro %d %.6g %s\n", m, root->f(Str::fmt("Macro%d", m).c(), 0.f), nm ? nm : "");
    }
    // the global TransMod slots
    for (int i = 0; i < root->kids.n; i++)
      if (root->kids[i]->tag == "Modulator") {
        int k = Index(root->kids[i]->name(), "Modulator");
        if (k >= 0 && k < ModBank::kSlots) ConvertModulator(*root->kids[i], k, g, slotXr, c);
      }
    // MIDI mappings of the macros and the browser's lock buttons
    if (const XN* bm = root->kid("BindingMap")) ConvertBindings(*bm, g, c);
    // the Global Mixer: auxes and master
    for (int i = 0; i < root->kids.n; i++)
      if (root->kids[i]->tag == "GlobalAux") {
        const XN& A = *root->kids[i];
        int a = Index(A.name(), "GlobalAux");
        if (a < 0 || a >= kAuxes) continue;
        float n = Clamp(A.f("Gain", 0.7937005f), 0.f, 1.f);
        g.put("gmix a %d %.9g %d %d %d %d\n", a, n <= 0.0005f ? kDbOff - 1 : FaderPosToDb(n, 2.f), A.b("Mute", false) ? 1 : 0, A.b("Solo", false) ? 1 : 0,
              OUT_MASTER, A.b("IsPreFade", false) ? 1 : 0);
        if (const char* an = A.a("AuxName")) if (*an) g.put("auxname %d %s\n", a, an);
        ConvertChain(A.kid("EffectChain"), "a", a, 0, g, &globXr, XK_AUX, c);
        for (int k = 0; k < A.k.n; k++) {   // its fader's modulation
          char base[64];
          int src;
          if (SplitMod(A.k[k].c(), base, sizeof base, &src) && !strcmp(base, "Gain"))
            globXr.push({src, XK_AUX, a, 0, XP_LEVEL, Clamp(Num(A.v[k].c(), 0.f), -1.f, 1.f)});
        }
      }
    {   // the master fader's travel (0 dB when not given: load keeps the last one otherwise)
      const XN* mc = root->kid("MasterChannel");
      g.put("master2 %.9g\n", mc ? Clamp(mc->f("Gain", 0.7937005f), 0.f, 1.f) : 0.7937005f);
    }
    if (const XN* mc = root->kid("MasterChannel")) {
      if (mc->has("Pitch")) g.put("gmix m %.9g\n", Clamp(mc->f("Pitch", 0.5f) * 24 - 12, -12.f, 12.f));
      for (int k = 0; k < mc->k.n; k++) {
        char base[64];
        int src;
        if (SplitMod(mc->k[k].c(), base, sizeof base, &src) && !strcmp(base, "Gain"))
          globXr.push({src, XK_MASTER, 0, 0, XP_LEVEL, Clamp(Num(mc->v[k].c(), 0.f), -1.f, 1.f)});
      }
      ConvertChain(mc->kid("EffectChain"), "m", 0, 0, g, &globXr, XK_MASTER, c);
    }
    for (int i = 0, n = 0; i < globXr.n; i++) {
      const XRouteOut& r = globXr[i];
      if (fabsf(r.depth) < 1e-6f) continue;
      if (++n > kXRoutes) { c.skippedMods++; continue; }
      g.put("gxr %d %d %d %d %g\n", r.src, r.kind, r.a, r.par, r.depth);
    }
    // scenes
    if (const XN* sm = root->kid("SceneManager")) {
      int cs = sm->i("CurrentScene", 0, 0, kScenes - 1);
      g.put("scenecfg %d %d 0\n", cs / kScenesPerBank, cs);
      for (int i = 0; i < sm->kids.n; i++) {
        const XN& S = *sm->kids[i];
        if (!(S.tag == "Scene")) continue;
        int si = Index(S.name(), "Scene");
        if (si < 0 || si >= kScenes) continue;
        const char* nm = S.str("VFixedString_64", "name");
        if (!S.b("used", false)) { if (nm && *nm) g.put("scenename %d %s\n", si, nm); continue; }
        Str t = Str::fmt("scene %d", si);
        for (int e = 0; e < Plugin::kEngines; e++) {
          const XN* se = S.kid("SceneEngine", Str::fmt("Eng%d", e).c());
          t += Str::fmt(" %d %d", se ? se->i("patt", 0, 0, Sequencer::kPatterns - 1) : 0, se ? (se->b("pattpower", true) ? 1 : 0) : 1).c();
        }
        g.put("%s %s\n", t.c(), nm ? nm : "");
      }
    }
    // the song
    if (const XN* ss = root->kid("SongSequencer")) {
      // 10.16 (as designed): Song mode stays as it was (openHeistFile) - 10.46 (measured, the factory
      //       preset Hollow): unless the file has it on, which switches it on (its engines then play their song parts)
      g.put("song %d 0\n", ss->b("SongActive", false) ? 1 : 0);
      double la = Clamp(ss->f("SongLoopStart", 0), 0.f, 1e6f), lb = Clamp(ss->f("SongLoopEnd", 16), 0.f, 1e6f);
      if (lb > la) g.put("songloop %.9g %.9g\n", la, lb);
      if (const XN* sg = ss->kid("Song")) {
        for (int t = 0; t < sg->kids.n; t++) {
          const XN& T = *sg->kids[t];
          int e = Index(T.name(), "Track");
          if (!(T.tag == "SongTrack") || e < 0 || e >= Plugin::kEngines) continue;
          for (int k = 0; k < T.kids.n; k++) {
            const XN& P = *T.kids[k];
            if (!(P.tag == "SongPart") || P.b("mute", false)) continue;
            g.put("clip %d %d %.9g %.9g %.9g\n", e, P.i("patt", 0, 0, Sequencer::kPatterns - 1), Clamp(P.f("starttime", 0), 0.f, 1e6f), Clamp(P.f("length", 4), 0.f, 1e6f),
                  Clamp(P.f("phase", 0), 0.f, 1e6f));
          }
        }
      }
    }
    // the engines
    bool sawE0 = false;
    for (int i = 0; i < root->kids.n; i++)
      if (root->kids[i]->tag == "Engine") {
        int e = Index(root->kids[i]->name(), "Engine");
        if (e < 0 || e >= Plugin::kEngines || (e == 0 && sawE0)) continue;
        sawE0 |= e == 0;
        eng.put("engine %d\n", e);
        ConvertEngine(*root->kids[i], e, false, eng, g, c, e == 0 ? &slotXr : nullptr);
      }
    if (!sawE0 && slotXr.n) { eng.put("engine 0\n"); PutXRoutes(slotXr, eng); }   // (no engine 1 in the file: its routes still come)
    {   // the engine shown and its selected pad
      int ce = root->i("CurrentEngine", 0, 0, Plugin::kEngines - 1), sp = 0;
      for (int i = 0; i < root->kids.n; i++)
        if (root->kids[i]->tag == "Engine" && Index(root->kids[i]->name(), "Engine") == ce)
          if (const XN* st = root->kids[i]->kid("EngineState")) sp = st->i("padSelAnchor", 0, 0, Engine::kPads - 1);
      g.put("ui %d %d 0 %d 0\n", sp / 16, sp, ce);
    }
    for (int i = 0; i < g.b.n; i++) o.b.push(g.b[i]);
    for (int i = 0; i < eng.b.n; i++) o.b.push(eng.b[i]);
    o.put("end\n");
  }
  delete root;
  o.b.push(0);
  out->set(o.b.d, o.b.n - 1);
  if (note) {
    Str t;
    if (c.missing) t += Str::fmt("%d of %d samples not found", c.missing, c.layers).c();
    if (c.cutSteps) t += Str::fmt("%spatterns longer than %d steps were cut", t.empty() ? "" : "; ", Pattern::kMaxSteps).c();
    *note = t;
  }
  return true;
}

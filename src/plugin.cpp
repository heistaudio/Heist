#include "plugin.h"
#include "files.h"
// in this file "eng" and "seq" are the engine / sequencer being saved, loaded or edited (setContext)
#define eng (*ce)
#define seq (*cs)
#ifdef _WIN32
#include <windows.h>
#endif

static VstIntPtr VSTCALLBACK_dispatch(AEffect* e, VstInt32 op, VstInt32 idx, VstIntPtr val, void* ptr, float opt) {
  Plugin* p = (Plugin*)e->object;
  return p ? p->dispatch(op, idx, val, ptr, opt) : 0;
}
// 9.27: while an audio export renders (on the editor's thread), the host's calls get silence
static void VSTCALLBACK_process(AEffect* e, float** in, float** out, VstInt32 n) {
  ((Plugin*)e->object)->hostProcess(in, out, e->numOutputs, n);
}
void Plugin::hostProcess(float** in, float** out, int nOuts, int n) {
  AtomicStore(&inProcess, 1);
  __atomic_thread_fence(__ATOMIC_SEQ_CST);   // (10.27: seen before offline is read - pairs with the export's fence)
  if (AtomicLoad(&offline) || AtomicLoad(&loadPause)) {   // (10.45: a load going on too)
    for (int k = 0; k < nOuts; k++) if (out[k]) memset(out[k], 0, sizeof(float) * Max(0, n));
    if (!AtomicLoad(&offline)) pausedMidi();
    AtomicStore(&inProcess, 0);
    return;
  }
  if (AtomicLoad(&parked)) hostParam(-1, 0);   // 10.74: the moves that waited for the export
  process(in, out, n);
  AtomicStore(&inProcess, 0);
}
// 10.74: the host's parameter moves - while an export renders they wait (applying them then raced the render on the editor's
// thread); the next block puts them in. id -1: only the waiting ones
void Plugin::hostParam(int id, float v) {
  if (AtomicLoad(&offline)) {
    if (id >= 0 && id < PARAM_TOTAL) { parkPar[id] = v; AtomicStore(&parkOn[id], (u8)1); AtomicStore(&parked, 1); }
    return;
  }
  if (__atomic_exchange_n(&parked, 0, __ATOMIC_ACQ_REL))
    for (int i = 0; i < PARAM_TOTAL; i++) if (__atomic_exchange_n(&parkOn[i], (u8)0, __ATOMIC_ACQ_REL)) setParam(i, parkPar[i]);
  if (id >= 0) setParam(id, v);
}
static void VSTCALLBACK_setParam(AEffect* e, VstInt32 i, float v) { ((Plugin*)e->object)->hostParam(i, v); }
static float VSTCALLBACK_getParam(AEffect* e, VstInt32 i) {
  Plugin* p = (Plugin*)e->object;
  if (i >= PARAM_HOST1 && i < PARAM_HOST1 + kHostParams) {   // 9.27: a bound host parameter reads its control (10.27: only the pool - Master and the macros read their own values, as setParam since 9.64)
    int k = i - PARAM_HOST1;
    for (int j = 0; j < p->nMaps; j++)
      if (p->maps[j].host == k) {
        const Plugin::MidiMap& m = p->maps[j];
        float span = m.mx - m.mn;
        return fabsf(span) < 1e-6f ? 0.f : Clamp((p->mapNorm(m) - m.mn) / span, 0.f, 1.f);
      }
    return p->hostVal[k];
  }
  return (i >= PARAM_MASTER && i < PARAM_TOTAL) ? p->params[i] : 0.f;
}

// 9.29: effect presets live in Documents/Heist/Effects/<device> (chains: Effects/Chains)
Str FxPresetFolder(int type, bool create) {
  Str base = HeistFolder("Effects", create);
  if (base.empty()) return base;
  Str dir = JoinPath(base.c(), type > 0 ? FxInfo(type).name : "Chains");
  if (create && !FolderExists(dir.c())) MakeFolder(dir.c());
  return dir;
}
// Save as default: read once per run (every instance shares them)
void LoadFxUserDefaults() {
  static bool done = false;
  if (done) return;
  done = true;
  for (int t = 1; t < FX_TYPES; t++) {
    Str dir = FxPresetFolder(t, false);
    if (dir.empty()) return;
    Vec<u8> b;
    if (!ReadWholeFile(JoinPath(dir.c(), ".default.phfx").c(), b)) continue;
    b.push(0);
    const char* line = strchr((const char*)b.d, '\n');   // after the "HEIST FX 2" line ("HEIST FX 1" before 9.76)
    FxSlot tmp;
    tmp.type = t;
    if (!line || !FxApplyText(tmp, line + 1, FxFileVer((const char*)b.d, "HEIST FX 2"))) continue;   // ("HEIST FX 1": old units)
    FxUserDefault& u = gFxUserDef[t];
    u.trim = tmp.trim; u.mix = tmp.mix; u.level = tmp.level;
    memcpy(u.p, tmp.p, sizeof u.p);
    u.set = true;
  }
}

void Plugin::init() {
  LoadFxUserDefaults();
  for (int e = 0; e < kEngines; e++) { engs[e].peers = engs; engs[e].myIndex = e; }   // 9.25: global choke groups
  for (int k = 0; k < kMaps; k++) mapSent[k] = -1;
  for (int k = 0; k < kHostParams; k++) lastHostSent[k] = -1;
  for (int e = 0; e < kEngines; e++) { logPat[e] = -1; logPow[e] = -1; keyReq[e] = -1; }
  memset(laneCC, -1, sizeof laneCC);
  memset(liveCC, -1, sizeof liveCC);
  memset(liveOffKey, 0, sizeof liveOffKey); memset(liveOffDelay, 0, sizeof liveOffDelay); memset(liveOffGate, 0, sizeof liveOffGate);
  memset(&fx, 0, sizeof(fx));
  fx.magic = kEffectMagic;
  fx.dispatcher = VSTCALLBACK_dispatch;
  fx.process = VSTCALLBACK_process;
  fx.setParameter = VSTCALLBACK_setParam;
  fx.getParameter = VSTCALLBACK_getParam;
  fx.numPrograms = 1;
  fx.numParams = PARAM_TOTAL;
  fx.numInputs = 2;
  fx.numOutputs = 64;   // Master + 31 stereo sub outputs, like classic
  fx.flags = effFlagsHasEditor | effFlagsCanReplacing | effFlagsProgramChunks | effFlagsIsSynth;
  fx.object = this;
  fx.uniqueID = PLUG_ID;
  fx.version = PLUG_VERSION;
  fx.processReplacing = VSTCALLBACK_process;
  for (int e = 0; e < kEngines; e++) {
    engs[e].index = e; engs[e].init(); engs[e].srcBip = srcBip; engs[e].ownRun = &mix.ech[e].run; engs[e].ownFx = &mix.ech[e].fx;
    for (int a = 0; a < kAuxes; a++) { engs[e].auxRun[a] = &mix.aux[a].run; engs[e].auxFx[a] = &mix.aux[a].fx; }   // 10.8
    engs[e].masterRun = &mix.master.run; engs[e].masterFx = &mix.master.fx;
    if (e == 0) engs[e].gxr = gxr;   // 10.8: one engine applies the Aux / Master routes
    engs[e].bank = &modBank;   // 9.29: the 16 TransMod slots are global
    engs[e].bankShared = true;
  }
  song.clips.reserve(Song::kMaxClips);   // room kept up front: GUI edits and undo never move the list under the audio thread
  setContext(0);
  mix.init();
  bus = (MixBus*)calloc(1, sizeof(MixBus));
  params[PARAM_MASTER] = FaderDbToPos(0.f, 2.f);
  applyParams();
  {   // 9.27: the Preferences that matter before the editor opens (Send Note / CC defaults, aux pre-fade ...)
    Settings st;
    st.load();
    prefsFrom(st);
    midiOutNote = prefs.sendNote;
    midiOutCC = prefs.sendCC;
    mapLock = prefs.lockMaps;
    for (int a = 0; a < kAuxes; a++) mix.aux[a].pre = prefs.auxPre;
    Vec<u8> buf;   // Tools > Save as default preset: every new instance starts from it (a host session then loads its own)
    if (!st.defaultPreset.empty() && ReadWholeFile(st.defaultPreset.c(), buf)) { buf.push(0); load((const char*)buf.d, LOAD_RESET); }
  }
  editor = CreateEditor(this);
  ready = true;
}


void Plugin::prefsFrom(const Settings& st) {
  prefs.fallThrough = st.forceFallThrough;
  prefs.auxPre = st.auxPreDefault;
  prefs.resetLayer = st.resetLayerOnLoad;
  prefs.sensing = st.activeSensing;
  prefs.restoreOuts = st.restoreOutputs;
  prefs.preRoll = st.preRoll;
  prefs.preRollRecOnly = st.preRollRecOnly;
  prefs.metroRecOnly = st.metroRecOnly;
  prefs.waitMidi = st.waitMidi;
  prefs.metroVol = st.metroVol;
  prefs.metroOut = st.metroOut;
  prefs.sendNote = st.sendNote;
  prefs.sendCC = st.sendCC;
  prefs.lockMaps = st.lockMaps;
  autoCC = st.autoCC;
  metroSynth = !strcmp(st.metronome.c(), "Beep") ? 1 : !strcmp(st.metronome.c(), "Woodblock") ? 2 : 0;
  const char* mf = metroSynth || st.metronome.empty() || !strcmp(st.metronome.c(), "Click") ? "" : st.metronome.c();   // a folder
  if (strcmp(metroName.c(), mf)) loadMetronome(mf);
}
// 9.27: a metronome is a folder in Documents/Heist/Metronomes with bar.wav and beat.wav
void Plugin::loadMetronome(const char* name) {
  metroName = name;
  Sample* ob = metroBar, *ot = metroBeat;
  Sample* nb = nullptr, *nt = nullptr;
  if (name && name[0]) {
    Str dir = JoinPath(HeistFolder("Metronomes", false).c(), name);
    nb = LoadSampleFile(JoinPath(dir.c(), "bar.wav").c(), nullptr);
    nt = LoadSampleFile(JoinPath(dir.c(), "beat.wav").c(), nullptr);
    if (!nb) nb = nt;
    if (!nt) nt = nb;
  }
  AtomicStore(&metroBar, nb);
  AtomicStore(&metroBeat, nt);
  int ep = AtomicLoad(&engs[0].epoch);   // the audio thread may still read the old ones: freed a few blocks later
  if (ob) engs[0].graveyard.push({ob, ep});
  if (ot && ot != ob) engs[0].graveyard.push({ot, ep});
}

void Plugin::setParam(int i, float v) {
  if (i >= PARAM_HOST1 && i < PARAM_HOST1 + kHostParams) { hostParamChanged(i - PARAM_HOST1, v); return; }   // (9.64: Master and the
                                                                                                    //  macros fell in here and did nothing)
  if (i < PARAM_MASTER || i >= PARAM_TOTAL) return;
  params[i] = Clamp(v, 0.f, 1.f);
  applyParams();
}

// the host's "Master" parameter is the Master fader (position 0..1, gain 2 x^3)
void Plugin::applyParams() {
  mix.master.level = FaderPosToDb(params[PARAM_MASTER], 2.f);
  for (int e = 0; e < kEngines; e++)
    for (int m = 0; m < 4; m++) engs[e].macro[m] = params[PARAM_MACRO1 + m];
}

template <class F> void Plugin::forEachChain(F f) {
  for (int e = 0; e < kEngines; e++)
    for (int p = 0; p < Engine::kPads; p++) {
      for (int l = 0; l < Pad::kLayers; l++) f(engs[e].pads[p].layerFx(l));
      f(engs[e].pads[p].pfx);
    }
  for (int e = 0; e < Mixer::kEngines; e++) f(mix.ech[e].fx);
  for (int a = 0; a < kAuxes; a++) f(mix.aux[a].fx);
  f(mix.master.fx);
}

// 10.75: every effect and every glide as from a fresh start - the effects' memory, each slot's Input / Mix / Output and
// each chain's Mix glides, each mixer channel's gain / pan / send glides and its TransMod offsets (an export: two renders
// of the same thing are the same sample for sample)
void Plugin::freshRuns() {
  forEachChain([&](FxChain& c) {
    for (int k = 0; k < FxChain::kSlots; k++) {
      FxSlot& sl = c.s[k];
      if (FxDsp* d = AtomicLoad(&sl.dsp)) d->reset();
      sl.trimRun = sl.mixRun = sl.lvRun = -1;
      sl.xmRunOk = false;
      memset(sl.xmRun, 0, sizeof sl.xmRun);
    }
    c.cmRun = -1;
  });
  auto run = [](ChanRun& r) { r.init = false; r.gl = r.gr = 1; for (float& v : r.sendRun) v = -1; memset(r.xm, 0, sizeof r.xm); };
  for (int e = 0; e < kEngines; e++)
    for (int p = 0; p < Engine::kPads; p++) {
      run(engs[e].pads[p].prun);
      for (int l = 0; l < Pad::kLayers; l++) run(engs[e].pads[p].layerRun(l));
    }
  for (int e = 0; e < Mixer::kEngines; e++) run(mix.ech[e].run);
  for (int a = 0; a < kAuxes; a++) run(mix.aux[a].run);
  run(mix.master.run);
}

// new DSPs at the current sample rate, settings kept
void Plugin::rebuildFx() {
  forEachChain([&](FxChain& c) {
    for (int k = 0; k < FxChain::kSlots; k++) {
      FxSlot& s = c.s[k];
      if (s.type == FX_NONE) continue;
      float keep[kFxParams];
      memcpy(keep, s.p, sizeof(keep));
      FxSetType(s, s.type, sr, engs[0].fxGy, AtomicLoad(&engs[0].epoch));
      memcpy(s.p, keep, sizeof(keep));
    }
  });
}

// ---------------------------------------------------------------- state
// Plain text so a project stays readable and survives version changes:
//   HEIST 2 / master <v> / folder <path> / pad <i> key=value ... / file <i> <path> / layer <i> <l> key=value ... / end
// (older saves start with another word and "1" = projects before 5.0; their settings are converted when loaded)
struct ParamField { const char* key; int kind; size_t off; float lo, hi; };   // kind 0 float, 1 int, 2 u32 bits
#define PF(k, kind, f, lo, hi) {k, kind, offsetof(PadParams, f), lo, hi}
#define PFA(k, f, i, lo, hi) {k, 0, offsetof(PadParams, f) + (i) * sizeof(float), lo, hi}
static const ParamField kFields[] = {
    PF("mode", 1, mode, 0, MODE_COUNT - 1),  PF("choke", 1, choke, 0, CHOKE_COUNT - 1), PF("etrk", 1, envTrack, 0, 1),
    PF("level", 0, level, -60, 6),           PF("pan", 0, pan, -1, 1),                   PF("vint", 1, vintage, 0, 1),
    PF("rev", 1, reverse, 0, 1),             PF("phase", 1, phase, 0, 1),                PF("tune", 0, tune, -12, 12),
    PF("oct", 0, octave, -4, 4),             PF("fine", 0, fine, -100, 100),             PF("fon", 1, filter, 0, 1),
    PF("fsub2", 1, filterType, 0, 40),       PF("falg", 1, filterAlg, 0, FALG_COUNT - 1), PF("drive2", 0, drive, 0, 1),   // (9.55: new menu order, new Drive law)
    PF("cutoff2", 0, cutoff, 0, 1),   // (9.69: the measured 12-octave law; "cutoff" was the old one)
    PF("reso", 0, reso, 0, 1),               PF("pre", 0, preDelay, 0, 1),               PF("start", 0, start, 0, 1),
    PF("end", 0, end, 0, 1),                 PF("soff", 0, startOff, 0, 1),              PF("eoff", 0, endOff, 0, 1),
    PF("loops", 0, loopStart, 0, 1),         PF("loope", 0, loopEnd, 0, 1),              PF("xf", 0, xfade, 0, 1),
    PF("xc", 0, xcurve, -1, 1),              PF("lrel", 1, loopRel, 0, 1),               PF("lalt", 1, loopAlt, 0, 1),
    PF("ts", 1, ts, 0, 1),                   PF("tsa", 0, tsAmount, 0.01f, 8),               PF("tsf", 1, tsFast, 0, 1),
    PF("tst", 1, tsTrack, 0, 1),             PF("attack", 0, attack, 0, 10),             PF("decay", 0, decay, 0, 10),
    PF("hold", 0, hold, 0, 60),              PF("sus", 0, sustain, 0, 1),                PF("rel", 0, release, 0, 15),
    PF("ac", 0, aCurve, -1, 1),              PF("dc", 0, dCurve, -1, 1),                 PF("rc", 0, rCurve, -1, 1),
    PF("lmute", 1, lmute, 0, 1),             PF("lsolo", 1, lsolo, 0, 1),                PF("vlo", 1, velLo, 0, 127),
    PF("vhi", 1, velHi, 0, 127),             PF("flo", 1, fadeLo, 0, 127),               PF("fhi", 1, fadeHi, 0, 127),
    PF("note", 1, note, -1, 127),            PF("mute", 1, mute, 0, 1),                  PF("solo", 1, solo, 0, 1),
    PF("lmode", 1, layerMode, 0, LAYERS_COUNT - 1), PF("vel", 0, velsens, 0, 1),         PF("link0", 2, linkLo, 0, 0),
    PF("link1", 2, linkHi, 0, 0),
    // mixers (5.x+)
    PF("lout", 1, lout, 0, OUT_COUNT - 1),   PFA("ls1", lsend, 0, 0, 1), PFA("ls2", lsend, 1, 0, 1), PFA("ls3", lsend, 2, 0, 1),
    PFA("ls4", lsend, 3, 0, 1),              PF("plev", 0, padLevel, -100, 6), PF("ppan", 0, padPan, -1, 1),
    PF("ppit", 0, padPitch, -12, 12),        PF("pout", 1, padOut, 0, OUT_COUNT - 1), PFA("ps1", psend, 0, 0, 1),
    PFA("ps2", psend, 1, 0, 1),              PFA("ps3", psend, 2, 0, 1), PFA("ps4", psend, 3, 0, 1),
    // free envelope (7.x+)
    PF("fea", 0, feA, 0, 10), PF("fed", 0, feD, 0, 10), PF("feh", 0, feH, 0, 60), PF("fes", 0, feS, 0, 1), PF("fer", 0, feR, 0, 15),
    PF("feac", 0, feAc, -1, 1), PF("fedc", 0, feDc, -1, 1), PF("ferc", 0, feRc, -1, 1),
    PFA("pxt1", pfxTarget, 0, 0, 8), PFA("pxt2", pfxTarget, 1, 0, 8), PFA("pxt3", pfxTarget, 2, 0, 8),
    PFA("pxt4", pfxTarget, 3, 0, 8), PFA("pxt5", pfxTarget, 4, 0, 8), PFA("pxt6", pfxTarget, 5, 0, 8),
    // dice (9.17)
    PF("dlock", 1, dlock, 0, 1), PF("dtype", 1, dtype, -1, 40),
    // 9.25: loop markers, Length Bound envelope, vertical locks, layer lock, pad colour
    PF("lms", 0, lmS, -1, 1), PF("lme", 0, lmE, -1, 1), PF("lba", 0, lbA, 0, 0.5f), PF("lbh", 0, lbH, 0, 1), PF("lbr", 0, lbR, 0, 0.5f),
    PF("hauto", 1, holdAuto, 0, 1), PF("fhauto", 1, feHoldAuto, 0, 1), PF("vld", 1, vlockD, 0, 1), PF("vlh", 1, vlockH, 0, 1), PF("llock", 1, llock, 0, 1), PF("pcol", 1, pcol, 0, 127),
};
#undef PFA
#undef PF
static const int kNumFields = (int)(sizeof(kFields) / sizeof(kFields[0]));

static Str PadTokens(const PadParams& p) {
  Str s;
  const char* base = (const char*)&p;
  for (int i = 0; i < kNumFields; i++) {
    const ParamField& f = kFields[i];
    if (i) s += " ";
    if (f.kind == 0) s += Str::fmt("%s=%.9g", f.key, *(const float*)(base + f.off)).c();
    else if (f.kind == 1) s += Str::fmt("%s=%d", f.key, *(const int*)(base + f.off)).c();
    else s += Str::fmt("%s=%u", f.key, *(const u32*)(base + f.off)).c();
  }
  bool any = false;
  for (int k = 0; k < kModRoutes; k++) {
    const ModRoute& r = p.mod[k];
    if (r.src <= MS_NONE || r.depth == 0) continue;
    s += Str::fmt("%s%d:%d:%.6g", any ? "," : " mod=", r.src, r.dst, r.depth).c();
    any = true;
  }
  return s;
}

Str PadParamsText(const PadParams& p) { return PadTokens(p); }   // 10.8: for the file import (xmlimport.cpp)

// 9.29: a TransMod slot as text: "tmg k type sync transport patterns engine pads p0 .. p23"
static Str SlotLine(int k, const ModSlot& ms) {
  Str t = Str::fmt("tmi %d %d %d %d %d %d %llu", k, ms.type, ms.sync, ms.rsTransport, ms.rsPat, ms.rsEngine, ms.rsPads);   // (10.46: "tmi")
  for (int i = 0; i < kModSlotParams; i++) t += Str::fmt(" %g", ms.p[i]).c();
  t += "\n";
  return t;
}
// "tm" (old: "k type sync retrig p..") or "tmg" (above)
// (rates9: a line from before 9.64 - its rate knobs were the effects' 16 note values, fastest first, and free 0..15;
//  rates964: a "tmh" line, 9.64 - 10.45 - their rate list and free law, converted to today's at the same speed)
static bool ParseSlotLine(const char* q, bool old, int* k, ModSlot& ms, bool rates9 = false, bool rates964 = false) {
  int t = 0, sy = 1, rt = 0, pos = 0, rsT = 1, rsP = 0, rsE = 0;
  unsigned long long pads = 0;
  if (old) { if (sscanf(q, "%d %d %d %d%n", k, &t, &sy, &rt, &pos) < 4) return false; }
  else if (sscanf(q, "%d %d %d %d %d %d %llu%n", k, &t, &sy, &rsT, &rsP, &rsE, &pads, &pos) < 7) return false;
  if (*k < 0 || *k >= ModBank::kSlots || t <= MT_NONE || t >= MT_COUNT) return false;
  ms.type = t;
  ms.setDefaults();
  ms.sync = sy != 0;
  ms.retrig = old && rt != 0;
  ms.rsTransport = old ? 1 : rsT != 0;
  ms.rsPat = old ? 0 : rsP & 255;
  ms.rsEngine = old ? 0 : Clamp(rsE, 0, 7);
  ms.rsPads = old ? 0 : pads;
  q += pos;
  const ModTypeInfo& ti = ModType(t);
  for (int i = 0; i < kModSlotParams; i++) {
    float v;
    int n2 = 0;
    if (sscanf(q, "%f%n", &v, &n2) < 1) break;
    if (old && t == MT_ADENV && (i == 1 || i == 3)) v = (1.f - Clamp(v, -1.f, 1.f)) * 0.5f;   // the curves were -1..1 (0 linear)
    if ((old || rates9) && i < ti.n && (ti.p[i].kind == 1 || ti.p[i].kind == 7))   // 9.64: today's rate travel
      v = ms.sync ? (float)ModRateFromOld(v)   // (free: the same Hz on today's travel)
                  : ModFreeTravel(0.02 * pow(2000.0, Clamp(v, 0.f, 15.f) / 15.0));
    else if (rates964 && i < ti.n && (ti.p[i].kind == 1 || ti.p[i].kind == 7)) v = ModRateFromV964(v, ms.sync != 0);
    if (i < ti.n) ms.p[i] = Clamp(v, Min(ti.p[i].mn, ti.p[i].mx), Max(ti.p[i].mn, ti.p[i].mx));
    else ms.p[i] = Clamp(v, 0.f, 1.f);
    q += n2;
  }
  return true;
}
Str Plugin::save() {
  Str s(Str::fmt("HEIST 2 %d\n", PLUG_VERSION).c());   // (11.4: the version follows - older builds read "HEIST 2" alone)
  s += Str::fmt("master2 %.9g\n", params[PARAM_MASTER]).c();
  for (int m = 0; m < 4; m++) s += Str::fmt("macro %d %.6g %s\n", m, params[PARAM_MACRO1 + m], macroName[m]).c();
  for (int k = 0; k < 16; k++) if (slotName[k][0]) s += Str::fmt("slotname %d %s\n", k, slotName[k]).c();
  {
    Str b;
    for (int k = 1; k < MS_COUNT; k++)
      if (srcBip[k]) b += Str::fmt(" %d", k).c();
    if (!b.empty()) s += Str::fmt("modbip2%s\n", b.c()).c();   // 9.29: set = bipolar for every source (unipolar by default)
  }
  for (int k = 0; k < ModBank::kSlots; k++) if (modBank.s[k].type != MT_NONE) s += SlotLine(k, modBank.s[k]).c();   // 9.29: global slots
  s += Str::fmt("midiout %d %d %d %d\n", midiOutNote, midiOutCC, mapLock, mapAuto).c();
  if (presetLabel[0]) s += Str::fmt("presetname %s\n", presetLabel).c();
  for (int e = 0; e < kEngines; e++) if (kitLabel[e][0]) s += Str::fmt("kitname %d %s\n", e, kitLabel[e]).c();
  for (int e = 0; e < kEngines; e++)
    for (int l = 0; l < LANE_COUNT; l++)
      if (laneCC[e][l] >= 0) s += Str::fmt("lanecc %d %s %d\n", e, kLanes[l].key, laneCC[e][l]).c();
  for (int k = 0; k < nGmaps; k++)
    s += Str::fmt("gmap %d %d %s %d %d\n", gmaps[k].e, gmaps[k].pad, kLanes[Clamp(gmaps[k].lane, 0, LANE_COUNT - 1)].key, gmaps[k].ch, gmaps[k].cc).c();
  s += Str::fmt("padrepeat %d %d %d %d %.4g\n", padRepeat, repeatDiv, repeatSync, fullLevel, fullLevelVel).c();
  for (int k = 0; k < nMaps; k++) {   // 9.27: with Focus, the host parameter, the fader law and the control's name
    const MidiMap& m = maps[k];
    s += Str::fmt("map %d %d %d %d %.6g %.6g %.6g %.6g %.6g %d %d %d|%s%s%s\n", m.ch, m.cc, m.target, m.type, m.mn, m.mx, m.lo, m.hi, m.curve, m.focus, m.host,
                  m.law, m.name, m.path[0] ? "|" : "", m.path).c();   // (9.79: and its path after a second bar)
  }
  // Global Mixer
  for (int e = 0; e < Mixer::kEngines; e++) {
    const GlobalChan& c = mix.ech[e];
    s += Str::fmt("gmix e %d %.9g %.9g %.9g %d %d %d %g %g %g %g\n", e, c.level, c.pan, c.pitch, c.mute, c.solo, c.out, c.send[0], c.send[1],
                  c.send[2], c.send[3]).c();
  }
  for (int a = 0; a < kAuxes; a++) {
    const GlobalChan& c = mix.aux[a];
    s += Str::fmt("gmix a %d %.9g %d %d %d %d\n", a, c.level, c.mute, c.solo, c.out, c.pre).c();
    if (auxName[a][0]) s += Str::fmt("auxname %d %s\n", a, auxName[a]).c();   // 10.8
  }
  for (int k = 0; k < kXRoutes; k++) {   // 10.8: TransMod on the Aux / Master channels
    const XRoute& r = gxr[k];
    if (r.src <= MS_NONE || (r.kind != XK_AUX && r.kind != XK_MASTER) || r.depth == 0) continue;
    s += Str::fmt("gxr %d %d %d %d %g\n", r.src, r.kind, r.a, r.par, r.depth).c();
  }
  s += Str::fmt("gmix m %.9g\n", mix.master.pitch).c();
  // effect chains: "chain <scope> <a> <b> power mix" then "fx <scope> <a> <b> <slot> <device ...>"
  {
    auto chain = [&](const char* scope, int a, int b, const FxChain& c) {
      bool any = c.power != 1 || c.mix != 1;
      for (int k = 0; k < FxChain::kSlots; k++) any |= c.s[k].type != FX_NONE;
      if (!any) return;
      s += Str::fmt("chain %s %d %d %d %g\n", scope, a, b, c.power, c.mix).c();
      for (int k = 0; k < FxChain::kSlots; k++) {
        if (c.s[k].type == FX_NONE) continue;
        Str t;
        FxSaveSlot(c.s[k], t);
        s += Str::fmt("fx %s %d %d %d %s\n", scope, a, b, k, t.c()).c();
      }
    };
    for (int e = 0; e < Mixer::kEngines; e++) chain("e", e, 0, mix.ech[e].fx);
    for (int a = 0; a < kAuxes; a++) chain("a", a, 0, mix.aux[a].fx);
    chain("m", 0, 0, mix.master.fx);
  }
  if (!lastFolder.empty()) s += Str::fmt("folder %s\n", lastFolder.c()).c();
  s += Str::fmt("ui %d %d %d %d %d\n", bank, selPad, page, cur, padMode).c();
  for (int e = 0; e < kEngines; e++)
    if (engName[e][0]) s += Str::fmt("ename %d %s\n", e, engName[e]).c();
  // scenes and song
  s += Str::fmt("scenecfg %d %d 0\n", sceneBank, sceneSel).c();   // (9.85: the Start mode is the scene's own: scenestart)
  for (int i = 0; i < kScenes; i++) {
    const Scene& sc = scenes[i];
    if (!sc.used) {   // 9.42: a name typed on a scene that holds nothing yet
      if (sc.name[0]) s += Str::fmt("scenename %d %s\n", i, sc.name).c();
      continue;
    }
    Str t = Str::fmt("scene %d", i);
    for (int e = 0; e < kEngines; e++) t += Str::fmt(" %d %d", sc.pat[e], sc.power[e]).c();
    s += Str::fmt("%s %s\n", t.c(), sc.name).c();
  }
  for (int i = 0; i < kScenes; i++)
    if (scenes[i].start) s += Str::fmt("scenestart %d %d\n", i, scenes[i].start).c();
  s += Str::fmt("song %d %d\n", song.on ? 1 : 0, loopSong ? 1 : 0).c();
  s += Str::fmt("songloop %.9g %.9g\n", song.loopA, song.loopB).c();
  for (int i = 0; i < song.clips.n; i++) {
    const SongClip& c = song.clips[i];
    s += Str::fmt("clip %d %d %.9g %.9g %.9g\n", c.engine, c.pattern, c.start, c.len, c.phase).c();
  }
  {
    Str ls("lanes2");
    bool any = false;
    for (int k = 0; k < Engine::kPads; k++) { ls += Str::fmt("%s%d", k ? "," : " ", rowLane[k]).c(); any |= rowLane[k] != 0; }
    if (any) s += Str::fmt("%s\n", ls.c()).c();
    for (int k = 0; k < Engine::kPads; k++)
      if (rowLaneX[k][0] || rowLaneX[k][1] || rowLaneX[k][2]) s += Str::fmt("lanesx %d %d %d %d\n", k, rowLaneX[k][0], rowLaneX[k][1], rowLaneX[k][2]).c();
    if (splitLane != LANE_VEL) s += Str::fmt("edit2 %d\n", splitLane).c();
    if (dragLane != LANE_VEL) s += Str::fmt("drag %d\n", dragLane).c();
  }
  // the engines: "engine N" starts each one's pads, effects and patterns
  int keep = cur;
  for (int e = 0; e < kEngines; e++) {
    setContext(e);
    bool any = true;   // every engine (pads and patterns below are written only when they hold something)
    for (int i = 0; i < Engine::kPads && !any; i++) any = eng.pads[i].layerCount() || !eng.pads[i].missing.empty();
    for (int i = 0; i < Sequencer::kPatterns && !any; i++) any = !seq.pats[i].empty();
    if (!any) continue;
    s += Str::fmt("engine %d\n", e).c();
    s += Str::fmt("seq cur=%d swing=%d depth=%g power=%d swtpl=%d\n", seq.current, seq.swingOn ? 1 : 0, seq.swingDepth, seq.power ? 1 : 0, seq.swingTpl).c();
    if (seq.tmNum != 1 || seq.tmDen != 1) s += Str::fmt("tmod %d %d\n", seq.tmNum, seq.tmDen).c();
    if (seq.swingName[0]) {   // 9.24: a template made by Extract timing / Import MIDI template travels with the engine
      Str t = Str::fmt("swt %s|", seq.swingName);
      for (int k = 0; k < 16; k++) t += Str::fmt(k ? ",%g" : "%g", seq.swingT[k]).c();
      s += Str::fmt("%s\n", t.c()).c();
    }
    {
      bool anyCol = false;
      for (int k = 0; k < 64; k++) anyCol |= seq.trackCol[k] != 0;
      if (anyCol) {
        Str t("tcol ");
        for (int k = 0; k < 64; k++) t += Str::fmt(k ? ",%d" : "%d", seq.trackCol[k]).c();
        s += Str::fmt("%s\n", t.c()).c();
      }
    }
    for (int k = 0; k < kXRoutes; k++) {   // TransMod on mixer channels and effects
      const XRoute& r = eng.xr[k];
      if (r.src <= MS_NONE || r.kind == XK_NONE || r.depth == 0) continue;
      s += Str::fmt("xr2 %d %d %d %d %d %g\n", r.src, r.kind, r.a, r.b, r.par, r.depth).c();   // 9.29: 15 per effect slot
    }
    auto chain = [&](const char* scope, int a2, int b2, const FxChain& c) {
      bool any2 = c.power != 1 || c.mix != 1;
      for (int k = 0; k < FxChain::kSlots; k++) any2 |= c.s[k].type != FX_NONE;
      if (!any2) return;
      s += Str::fmt("chain %s %d %d %d %g\n", scope, a2, b2, c.power, c.mix).c();
      for (int k = 0; k < FxChain::kSlots; k++) {
        if (c.s[k].type == FX_NONE) continue;
        Str t;
        FxSaveSlot(c.s[k], t);
        s += Str::fmt("fx %s %d %d %d %s\n", scope, a2, b2, k, t.c()).c();
      }
    };
    for (int pp = 0; pp < Engine::kPads; pp++) {
      for (int l = 0; l < Pad::kLayers; l++) chain("l", pp, l, eng.pads[pp].layerFx(l));
      chain("p", pp, 0, eng.pads[pp].pfx);
    }
    for (int i = 0; i < Sequencer::kPatterns; i++) {
      const Pattern& P = seq.pats[i];
      bool anyTl = false;
      for (int r = 0; r < Pattern::kRows; r++) anyTl |= P.trackLen[r] != 0;
      bool plain = P.length == 16 && P.res == RES_16 && !P.gated && !P.restart && !P.remix && !P.muteLo && !P.muteHi &&
                   !P.soloLo && !P.soloHi && !P.name[0] && !P.locked && !P.lockLo && !P.lockHi && !anyTl;
      if (plain && P.empty()) continue;
      s += Str::fmt("pat %d len=%d res=%d gated=%d restart=%d remix=%d mute=%u,%u solo=%u,%u lock=%d tlock=%u,%u\n", i, P.length, P.res,
                    P.gated ? 1 : 0, P.restart ? 1 : 0, P.remix ? 1 : 0, P.muteLo, P.muteHi, P.soloLo, P.soloHi, P.locked ? 1 : 0,
                    P.lockLo, P.lockHi).c();
      if (P.name[0]) s += Str::fmt("pname %d %s\n", i, P.name).c();
      if (anyTl) {   // 9.24: track lengths (polymeter)
        Str t = Str::fmt("tlen %d ", i);
        for (int r = 0; r < Pattern::kRows; r++) t += Str::fmt(r ? ",%d" : "%d", P.trackLen[r]).c();
        s += Str::fmt("%s\n", t.c()).c();
      }
      for (int r = 0; r < Pattern::kRows; r++) {
        bool anyVar = false;
        for (int ln = 0; ln < LANE_COUNT; ln++) anyVar |= P.variance[r][ln] != 0;
        if (P.rowEmpty(r) && !anyVar) continue;
        int last = Pattern::kMaxSteps - 1;
        while (last > 0 && !P.vel[r][last]) last--;
        char hex[Pattern::kMaxSteps * 2 + 1];
        for (int k = 0; k <= last; k++) sprintf(hex + k * 2, "%02x", P.vel[r][k]);
        s += Str::fmt("row %d %d %s\n", i, r, hex).c();
        for (int ln = LANE_VEL + 1; ln < LANE_COUNT; ln++) {
          if (!P.laneDefault(ln, r)) {
            for (int k = 0; k < Pattern::kMaxSteps; k++) sprintf(hex + k * 2, "%02x", (P.get(ln, r, k) + 128) & 255);
            s += Str::fmt("lane %d %d %s %s\n", i, r, kLanes[ln].key, hex).c();
          }
        }
        for (int ln = LANE_VEL; ln < LANE_COUNT; ln++)
          if (P.variance[r][ln]) s += Str::fmt("var %d %d %s %d\n", i, r, kLanes[ln].key, P.variance[r][ln]).c();
        bool anyDur = false;
        for (int k = 0; k < Pattern::kMaxSteps; k++) anyDur |= P.dur[r][k] != 0;
        if (anyDur) {   // 9.24: long events (Gated / Looping pads), 1/16 steps
          char hx[Pattern::kMaxSteps * 4 + 1];
          for (int k = 0; k < Pattern::kMaxSteps; k++) sprintf(hx + k * 4, "%04x", P.dur[r][k]);
          s += Str::fmt("dur %d %d %s\n", i, r, hx).c();
        }
      }
    }
    const PadParams def;
    for (int i = 0; i < Engine::kPads; i++) {
      const PadParams& p = eng.pads[i].p;
      Sample* smp = eng.pads[i].sample;
      const Str& miss = eng.pads[i].missing;
      PadParams a = p, b = def;   // only plain 4-byte fields, so memcmp is exact
      a.note = b.note = 0;
      bool isDefault = !memcmp(&a, &b, sizeof(PadParams)) && p.note == 36 + i;
      if (isDefault && !smp && miss.empty() && !eng.pads[i].layerCount() && !eng.pads[i].name[0]) {   // untouched pad: nothing to store
        bool extra = false;
        for (int l = 1; l < Pad::kLayers; l++) extra |= !eng.pads[i].layerMissing(l).empty();
        if (!extra) continue;
      }
      s += Str::fmt("pad %d %s\n", i, PadTokens(p).c()).c();
      if (eng.pads[i].name[0]) s += Str::fmt("padname %d %s\n", i, eng.pads[i].name).c();   // 9.25
      for (int l = 0; l < Pad::kLayers; l++)
        if (eng.pads[i].lname[l][0]) s += Str::fmt("layername %d %d %s\n", i, l, eng.pads[i].lname[l]).c();
      if (smp) s += Str::fmt("file %d %s\n", i, smp->path.c()).c();
      else if (!miss.empty()) s += Str::fmt("file %d %s\n", i, miss.c()).c();
      for (int l = 1; l < Pad::kLayers; l++) {
        Pad& pd = eng.pads[i];
        Sample* ls = pd.layerSample(l);
        if (!ls && pd.layerMissing(l).empty()) continue;
        s += Str::fmt("layer %d %d %s\n", i, l, PadTokens(pd.layerP(l)).c()).c();
        s += Str::fmt("lfile %d %d %s\n", i, l, ls ? ls->path.c() : pd.layerMissing(l).c()).c();
      }
      for (int l = 0; l < Pad::kLayers; l++) {   // 10.16: a missing layer's markers in frames
        Pad& pd = eng.pads[i];
        if (pd.layerSample(l) || pd.layerMissing(l).empty() || pd.missMk[l][0] < -1.5f) continue;
        s += Str::fmt("lmark %d %d %.0f %.0f %.0f %.0f\n", i, l, pd.missMk[l][0], pd.missMk[l][1], pd.missMk[l][2], pd.missMk[l][3]).c();
      }
    }
  }
  setContext(keep);
  s += "end\n";
  return s;
}

// reads "key=value ..." settings of a pad or layer line
static void ParsePadTokens(const char* t, PadParams& p) {
  char* base = (char*)&p;
  int oldFilter = -1, oldFtype = -1, oldChoke = -1, oldFsub = -1;
  float oldDrive = -1, oldCut = -1;
  bool sawHauto = false, sawFhauto = false;   // before 9.25: filter = 0 off / 1-3 LP HP BP; global choke groups 1-8
  bool sawFsub2 = false, sawDrive2 = false, sawCut2 = false;   // before 9.55: "fsub" (the old menu order), "drive" (the old law)
  while (t && *t) {
    while (*t == ' ') t++;
    if (!strncmp(t, "mod=", 4)) {   // TransMod routes: src:dst:depth,...
      const char* q = t + 4;
      int k = 0;
      while (*q && *q != ' ' && k < kModRoutes) {
        int sv = 0, dv = 0, pos = 0;
        float dp = 0;
        if (sscanf(q, "%d:%d:%f%n", &sv, &dv, &dp, &pos) < 3) break;
        if (sv > MS_NONE && sv < MS_COUNT && dv >= 0 && dv < MD_COUNT) { p.mod[k].src = (signed char)sv; p.mod[k].dst = (signed char)dv; p.mod[k].depth = Clamp(dp, -1.f, 1.f); k++; }
        q += pos;
        if (*q == ',') q++;
      }
      t = strchr(t, ' ');
      continue;
    }
    const char* eq = strchr(t, '=');
    const char* sp = strchr(t, ' ');
    if (!eq || (sp && sp < eq)) { t = sp; continue; }
    if (eq - t == 6 && !strncmp(t, "filter", 6)) { oldFilter = atoi(eq + 1); t = sp; continue; }
    if (eq - t == 5 && !strncmp(t, "ftype", 5)) { oldFtype = atoi(eq + 1); t = sp; continue; }
    if (eq - t == 5 && !strncmp(t, "choke", 5)) oldChoke = atoi(eq + 1);
    if (eq - t == 5 && !strncmp(t, "hauto", 5)) sawHauto = true;
    if (eq - t == 6 && !strncmp(t, "fhauto", 6)) sawFhauto = true;
    if (eq - t == 4 && !strncmp(t, "fsub", 4)) { oldFsub = atoi(eq + 1); t = sp; continue; }
    if (eq - t == 5 && !strncmp(t, "drive", 5)) { oldDrive = Clamp((float)atof(eq + 1), 0.f, 1.f); t = sp; continue; }
    if (eq - t == 5 && !strncmp(t, "fsub2", 5)) sawFsub2 = true;
    if (eq - t == 6 && !strncmp(t, "drive2", 6)) sawDrive2 = true;
    if (eq - t == 6 && !strncmp(t, "cutoff", 6)) { oldCut = Clamp((float)atof(eq + 1), 0.f, 1.f); t = sp; continue; }
    if (eq - t == 7 && !strncmp(t, "cutoff2", 7)) sawCut2 = true;
    for (int i = 0; i < kNumFields; i++) {
      const ParamField& f = kFields[i];
      size_t k = strlen(f.key);
      if ((size_t)(eq - t) != k || strncmp(t, f.key, k)) continue;
      if (f.kind == 0) *(float*)(base + f.off) = Clamp((float)atof(eq + 1), f.lo, f.hi);
      else if (f.kind == 1) *(int*)(base + f.off) = Clamp(atoi(eq + 1), (int)f.lo, (int)f.hi);
      else *(u32*)(base + f.off) = (u32)strtoul(eq + 1, nullptr, 10);
      break;
    }
    t = sp;
  }
  if (oldFilter >= 0 || oldFtype >= 0) {   // an old project: the SVF with its 2-pole type
    p.filterAlg = FALG_SVF;
    p.filter = oldFilter > 0 ? 1 : 0;
    p.filterType = FilterLegacyType(FALG_SVF, oldFilter > 0 ? oldFilter : Clamp(oldFtype, 1, 3));
  }
  if (oldFsub >= 0 && !sawFsub2) p.filterType = FilterTypeFrom954(p.filterAlg, Clamp(oldFsub, 0, 40));
  if (oldDrive >= 0 && !sawDrive2) p.drive = 0.3f + 0.7f * oldDrive;   // the old 0 % (no drive) is about today's 30 %
  if (oldCut >= 0 && !sawCut2) p.cutoff = Clamp(logf(20.f * powf(1408.f, oldCut) / 6.875f) / logf(4096.f), 0.f, 1.f);   // 9.69: the same Hz on the new law
  (void)oldChoke;   // 9.69: global groups 3-8 exist again (they keep their number)
  if (p.tsAmount > 8.f) p.tsAmount = 8.f;
  if (!sawHauto) p.holdAuto = p.hold == 4.f ? 1 : 0;
  if (!sawFhauto) p.feHoldAuto = p.feH == 4.f ? 1 : 0;   // 9.69: before, the free Hold was always as set   // before 9.25: a Hold left at its default follows the sample
}

// the first line of a saved project / engine: "HEIST <version>" (saves from the earliest builds used the plug-in's
// first name); returns the version, 0 if it isn't ours
// 11.4: "HEIST 2 <version>" from 11.4 on; "HEIST 2" alone was saved by 9.76 - 11.3 and reads as 11.3 (the Audio Freezer's
// knobs changed in 11.4). 10.8: a "HEIST 2" file holds the effects' knobs in 9.76's units. (It read
// as version 2, older than 9.76, so every load converted the effect knobs again - a Delay's time, a drive ... moved a
// little further each time a project was opened.) "HEIST 1" is still the 5.0 format; the first name's files are older.
static int StateHeader(const char* t) {
  if (!strncmp(t, "HEIST ", 6)) {
    if (atoi(t + 6) == 1) return 1;
    const char* q = t + 6;
    while (*q >= '0' && *q <= '9') q++;
    const int v = *q == ' ' ? atoi(q + 1) : 0;
    return v >= 11400 ? v : 11300;
  }
  if (!strncmp(t, "PHANTOM ", 8)) return atoi(t + 8) > 0 ? atoi(t + 8) : 2;
  return 0;
}

// projects saved before 5.0 (version 1): same keys, older meanings
struct V1Extra { float loopS = 0, loopE = 1, xf = 0, xc = 0; int lrel = 0, mode = 0, choke = 0, lmode = 0; bool haveSus = false, haveDecay = false; };
static int FxTargetUpgrade(int t);
struct Plugin::LoadCtx {
  bool v1 = false;
  V1Extra v1x[Engine::kPads][Pad::kLayers];
  bool v1seen[Engine::kPads][Pad::kLayers];
  int missing = 0;
  // before 9.29 a Pad FX graph moved the one parameter the pad chose (read after the pads: their choice comes later)
  struct OldPfx { short e, pat, row, slot; bool isVar; signed char var; signed char v[Pattern::kMaxSteps]; };
  Vec<OldPfx> oldPfx;
  // 9.29: TransMod slots per engine (older projects; engine / kit files) and the old meaning of "modbip"
  ModSlot oldSlots[8][ModBank::kSlots];
  bool anyOldSlots = false, anyOldBip = false, engineOnly = false;
  int remapPad = -1;   // a pad file: only that pad's routes follow moved slots
  unsigned char oldBip[64] = {};
  int ver = 0;   // 9.75: the file's version (PLUG_VERSION of the build that saved it)
};
// 9.29: TransMod slots that came per engine (older projects, engine / kit files) join the global 16: each keeps its number when
// that is free (or holds the same modulator), else takes a free one; that engine's routes follow it
void Plugin::finishOldSlots(LoadCtx& x) {
  if (!x.anyOldSlots && !x.anyOldBip) return;
  int dropped = 0;
  for (int e = 0; e < kEngines; e++) {
    int to[ModBank::kSlots];
    bool moved = false;
    for (int k = 0; k < ModBank::kSlots; k++) {
      to[k] = k;
      const ModSlot& o = x.oldSlots[e][k];
      if (o.type == MT_NONE) continue;
      int j = -1;
      if (modBank.s[k].type == MT_NONE || modBank.s[k].sameSettings(o)) j = k;
      for (int q = 0; q < ModBank::kSlots && j < 0; q++) if (modBank.s[q].sameSettings(o)) j = q;
      for (int q = 0; q < ModBank::kSlots && j < 0; q++) if (modBank.s[q].type == MT_NONE) j = q;
      if (j < 0) { dropped++; to[k] = -1; moved = true; continue; }
      if (modBank.s[j].type == MT_NONE) modBank.s[j] = o;
      to[k] = j;
      moved |= j != k;
      if (x.anyOldBip) {   // before 9.29 the flag of a -1..1 slot (LFO, S&H ...) meant unipolar
        bool nat = o.type == MT_LFO || o.type == MT_MLFO || o.type == MT_SH || o.type == MT_MATHS;
        srcBip[MS_SLOT1 + j] = nat ? !x.oldBip[MS_SLOT1 + k] : x.oldBip[MS_SLOT1 + k];
      }
    }
    if (!moved) continue;
    auto remap = [&](signed char& src) {
      if (src >= MS_SLOT1 && src < MS_SLOT1 + 16) { int j = to[src - MS_SLOT1]; src = j < 0 ? (signed char)MS_NONE : (signed char)(MS_SLOT1 + j); }
    };
    Engine& en = engs[e];
    for (int q = 0; q < Engine::kPads; q++)
      for (int l = 0; l < Pad::kLayers; l++)
        if (x.remapPad < 0 || q == x.remapPad)
          for (int r = 0; r < kModRoutes; r++) remap(en.pads[q].layerP(l).mod[r].src);
    for (int r = 0; r < kXRoutes; r++) {
      if (x.remapPad >= 0 && !((en.xr[r].kind == XK_PAD || en.xr[r].kind == XK_LAYER) && en.xr[r].a == x.remapPad)) continue;
      remap(en.xr[r].src);
      if (en.xr[r].kind == XK_SLOT && en.xr[r].a < ModBank::kSlots) { int j = to[en.xr[r].a]; if (j < 0) en.xr[r].src = MS_NONE; else en.xr[r].a = (unsigned char)j; }
    }
    for (int k = 0; k < ModBank::kSlots; k++) {   // Maths slots from this engine read its other slots
      int j = to[k];
      if (j < 0 || x.oldSlots[e][k].type != MT_MATHS) continue;
      for (int a = 1; a <= 2; a++) {
        int src = (int)modBank.s[j].p[a];
        if (src >= 2 && src < 18 && to[src - 2] >= 0) modBank.s[j].p[a] = (float)(2 + to[src - 2]);
      }
    }
  }
  if (x.anyOldBip)   // the other sources' flags kept their meaning
    for (int k = 1; k < MS_COUNT; k++) if (k < MS_SLOT1 || k >= MS_SLOT1 + 16) srcBip[k] = x.oldBip[k];
  if (dropped) setStatus(Str::fmt("%d TransMod modulator%s did not fit in the 16 global slots", dropped, dropped == 1 ? "" : "s").c());
  for (int e = 0; e < kEngines; e++) for (int k = 0; k < ModBank::kSlots; k++) x.oldSlots[e][k] = ModSlot();
  x.anyOldSlots = x.anyOldBip = false;
  memset(x.oldBip, 0, sizeof x.oldBip);
}

// 9.29: old Pad FX graphs go to the graph of the parameter their pad had chosen
void Plugin::finishOldPfx(LoadCtx& x) {
  for (int k = 0; k < x.oldPfx.n; k++) {
    const LoadCtx::OldPfx& o = x.oldPfx[k];
    int t = Clamp((int)lroundf(engs[o.e].pads[o.row].p.pfxTarget[o.slot]), 0, 8);
    int lane = LanePfx(o.slot, t >= 8 ? kFxParams : t);
    Pattern& P = seqs[o.e].pats[o.pat];
    if (o.isVar) P.variance[o.row][lane] = o.var;
    else for (int s2 = 0; s2 < Pattern::kMaxSteps; s2++) P.set(lane, o.row, s2, o.v[s2]);
  }
  x.oldPfx.clear();
}
static void ParseV1(const char* t0, PadParams& p, V1Extra& x) {
  const char* t = t0;
  while (t && *t) {
    while (*t == ' ') t++;
    const char* eq = strchr(t, '=');
    const char* sp = strchr(t, ' ');
    if (eq && (!sp || eq < sp)) {
      Str key;
      key.set(t, (int)(eq - t));
      float v = (float)atof(eq + 1);
      const char* k = key.c();
      if (!strcmp(k, "loops")) x.loopS = v;
      else if (!strcmp(k, "loope")) x.loopE = v;
      else if (!strcmp(k, "xf")) x.xf = v;
      else if (!strcmp(k, "xc")) x.xc = v;
      else if (!strcmp(k, "lrel")) x.lrel = (int)v;
      else if (!strcmp(k, "mode")) x.mode = (int)v;
      else if (!strcmp(k, "choke")) x.choke = (int)v;
      else if (!strcmp(k, "lmode")) x.lmode = (int)v;
      else if (!strcmp(k, "sus")) x.haveSus = true;
      else if (!strcmp(k, "decay")) x.haveDecay = true;
    }
    t = sp;
  }
  ParsePadTokens(t0, p);   // everything else keeps its meaning (the keys above are converted afterwards)
}
static void ConvertV1(PadParams& p, const V1Extra& x) {
  p.mode = x.mode == 1 ? MODE_GATE : (x.mode == 2 ? MODE_LOOP : MODE_LENGTH);   // old one shot played to the end
  p.choke = x.choke > 0 ? CHOKE_GLOBAL1 + Min(x.choke - 1, 7) : CHOKE_NONE;
  p.hold = 4;
  // absolute loop points -> offset knobs around the markers
  double m0 = Min(p.start, p.end), len = Max(1e-6, (double)fabsf(p.end - p.start));
  double s = (x.loopS - m0) / len, e = (x.loopE - m0) / len;
  p.loopStart = (float)Clamp(0.5 + 0.5 * cbrt(Clamp(s, -1.0, 1.0)), 0.0, 1.0);
  // (10.46: the Loop End knob works from the loop start to the end marker - the end's share of that stretch)
  double sc = Clamp(s, -1.0, 1.0), en = sc < 1.0 - 1e-9 ? (e - sc) / (1.0 - sc) : e;
  p.loopEnd = (float)Clamp(0.5 * cbrt(Clamp(en, 0.0, 8.0)), 0.0, 1.0);
  p.xfade = Clamp(x.xf * 2.f, 0.f, 1.f);
  p.xcurve = 0;
  p.loopRel = x.lrel ? 0 : 1;
  static const int lm[4] = {LAYERS_ALL, LAYERS_VELOCITY, LAYERS_RR, LAYERS_RANDOM};
  p.layerMode = lm[Clamp(x.lmode, 0, 3)];
  if (!x.haveSus && x.haveDecay) {   // before 3.4: decay faded to silence (10 = no fade)
    if (p.decay >= 9.99f) { p.sustain = 1; p.decay = 0; }
    else p.sustain = 0;
  }
}

bool Plugin::load(const char* text, int mode) {
  if (!StateHeader(text)) return false;
  if (hostLoading) hostLoadSerial = stateSerial + 1;   // 10.45: (set before the serial moves: the editor never sees it as Heist's own)
  stateSerial++;   // the editor starts a new undo history
  // 9.27: Lock mappings: a preset doesn't replace them (Open Mappings and Reset still do)
  bool keepMaps = mode == LOAD_PRESET && mapLock;
  static MidiMap keptMaps[kMaps];
  static GraphMap keptG[kGraphMaps];
  int keptN = nMaps, keptNG = nGmaps;
  if (keepMaps) { memcpy((void*)keptMaps, (const void*)maps, sizeof maps); memcpy((void*)keptG, (const void*)gmaps, sizeof gmaps); }
  // 9.27: Restore outputs on preset load off: the output assignments stay as they are
  bool keepOuts = mode == LOAD_PRESET && !prefs.restoreOuts;
  static signed char keptOut[kEngines][64][Pad::kLayers + 1];
  int keptEOut[kEngines], keptAOut[kAuxes];
  if (keepOuts) {
    for (int e = 0; e < kEngines; e++) {
      keptEOut[e] = mix.ech[e].out;
      for (int pd = 0; pd < 64; pd++) {
        keptOut[e][pd][0] = (signed char)engs[e].pads[pd].p.padOut;
        for (int l = 0; l < Pad::kLayers; l++) keptOut[e][pd][l + 1] = (signed char)engs[e].pads[pd].layerP(l).lout;
      }
    }
    for (int a = 0; a < kAuxes; a++) keptAOut[a] = mix.aux[a].out;
  }
  // reset to defaults, then apply what the text says
  for (int e = 0; e < kEngines; e++) {
    setContext(e);
    for (int i = 0; i < Engine::kPads; i++) {
      eng.clearPad(i);
      eng.pads[i].p = PadParams();
      eng.pads[i].p.note = 36 + i;
      for (int l = 1; l < Pad::kLayers; l++) eng.pads[i].layerP(l) = PadParams();
    }
    for (int i = 0; i < Sequencer::kPatterns; i++) {
      Pattern& P = seq.pats[i];
      P.clear();
      P.length = 16;
      P.res = RES_16;
      P.gated = P.restart = P.remix = false;
      P.tempoMod = 5;
    }
    seq.swingOn = true;
    seq.swingDepth = 0;
    seq.setTemplate(0);
    seq.tmNum = seq.tmDen = 1;
    memset(seq.trackCol, 0, sizeof seq.trackCol);
    seq.power = true;
    seq.current = 0;
    engName[e][0] = 0;
    for (int k = 0; k < kXRoutes; k++) eng.xr[k] = XRoute();
  }
  for (int m = 0; m < 4; m++) { params[PARAM_MACRO1 + m] = 0; macroName[m][0] = 0; }
  for (int k = 0; k < 16; k++) slotName[k][0] = 0;
  memset(auxName, 0, sizeof auxName);
  for (int k = 0; k < kXRoutes; k++) gxr[k] = XRoute();
  memset(srcBip, 0, sizeof(srcBip));
  presetLabel[0] = 0;
  memset(kitLabel, 0, sizeof kitLabel);
  nMaps = 0;
  nGmaps = 0;
  midiOutNote = prefs.sendNote; midiOutCC = prefs.sendCC; mapLock = prefs.lockMaps;   // 9.27: (a preset's own state follows; 9.79: Lock's last state, as designed)
  memset(laneCC, -1, sizeof laneCC);
  memset(liveCC, -1, sizeof liveCC);
  AtomicStore(&liveResetReq, 1);   // (the queued hits: dropped by the audio thread, which may be using them now)
  mapAuto = true;
  padRepeat = fullLevel = false; repeatSync = true; repeatDiv = 8; fullLevelVel = 1.f;
  setContext(0);
  for (int i = 0; i < kScenes; i++) memset(&scenes[i], 0, sizeof(Scene));
  sceneBank = 0;
  sceneSel = 0;
  sceneStartOld = START_IMMEDIATE;
  song.clips.clear();
  song.on = false;
  song.loopA = 0;
  song.loopB = 16;
  loopSong = false;
  // mixers back to defaults (effects removed)
  {
    int ep = AtomicLoad(&eng.epoch);
    forEachChain([&](FxChain& c) {
      for (int k = 0; k < FxChain::kSlots; k++)
        if (c.s[k].type != FX_NONE || c.s[k].dsp) FxSetType(c.s[k], FX_NONE, sr, eng.fxGy, ep);
      for (int k = 0; k < FxChain::kSlots; k++) { c.s[k].active = 1; c.s[k].trim = c.s[k].mix = c.s[k].level = 1; }
      c.power = 1;
      c.mix = 1;
    });
    for (int e = 0; e < Mixer::kEngines; e++) {
      GlobalChan& g = mix.ech[e];
      g.level = g.pan = g.pitch = 0; g.mute = g.solo = 0; g.out = OUT_MASTER;
      for (int k = 0; k < kAuxes; k++) g.send[k] = 0;
    }
    for (int a = 0; a < kAuxes; a++) { GlobalChan& g = mix.aux[a]; g.level = 0; g.mute = g.solo = 0; g.pre = prefs.auxPre; g.out = OUT_MASTER; }
    mix.master.pitch = 0;
  }
  for (int k = 0; k < Engine::kPads; k++) rowLane[k] = 0;
  memset(rowLaneX, 0, sizeof rowLaneX);
  splitLane = LANE_VEL;
  dragLane = LANE_VEL;
  seq.current = 0;
  shareLoaded = true;
  static LoadCtx x;   // main thread only
  x.v1 = StateHeader(text) == 1;
  x.ver = StateHeader(text);
  memset(x.v1seen, 0, sizeof(x.v1seen));
  x.missing = 0;
  x.oldPfx.clear();
  x.engineOnly = false;
  x.remapPad = -1;
  for (int k = 0; k < ModBank::kSlots; k++) { modBank.s[k] = ModSlot(); modBank.s[k].setDefaults(); }   // 9.29: the global TransMod slots
  bool v1 = x.v1;
  int& missing = x.missing;
  V1Extra (*v1x)[Pad::kLayers] = x.v1x;
  bool (*v1seen)[Pad::kLayers] = x.v1seen;
  const char* line = text;
  while (*line) {
    const char* eol = strchr(line, '\n');
    int len = eol ? (int)(eol - line) : (int)strlen(line);
    Str ln;
    ln.set(line, len);
    const char* c = ln.c();
    loadLine(c, x);
    if (!eol) break;
    line = eol + 1;
  }
  shareLoaded = false;
  finishOldPfx(x);
  finishOldSlots(x);
  song.sort();
  setContext(0);
  if (v1) {   // older project: convert the settings whose meaning changed in 5.0
    for (int i = 0; i < Engine::kPads; i++) {
      if (!v1seen[i][0]) continue;
      Pad& pd = eng.pads[i];
      for (int l = 0; l < Pad::kLayers; l++) {
        V1Extra x = v1seen[i][l] ? v1x[i][l] : V1Extra();
        x.mode = v1x[i][0].mode;      // playback and choke were pad settings then
        x.choke = v1x[i][0].choke;
        x.lmode = v1x[i][0].lmode;
        ConvertV1(pd.layerP(l), x);
      }
      if (pd.p.layerMode == LAYERS_VELOCITY) {   // old velocity mode: equal velocity bands over the loaded layers
        int n = pd.layerCount(), k = 0;
        for (int l = 0; l < Pad::kLayers; l++) {
          if (!pd.layerSample(l) && pd.layerMissing(l).empty()) continue;
          pd.layerP(l).velLo = n ? 128 * k / n : 0;
          pd.layerP(l).velHi = n ? 128 * (k + 1) / n - 1 : 127;
          k++;
        }
      }
    }
  }
  if (keepMaps) {
    memcpy((void*)maps, (const void*)keptMaps, sizeof maps); nMaps = keptN;
    memcpy((void*)gmaps, (const void*)keptG, sizeof gmaps); nGmaps = keptNG;
    mapLock = true;
  }
  if (keepOuts) {
    for (int e = 0; e < kEngines; e++) {
      mix.ech[e].out = keptEOut[e];
      for (int pd = 0; pd < 64; pd++) {
        engs[e].pads[pd].p.padOut = keptOut[e][pd][0];
        for (int l = 0; l < Pad::kLayers; l++) engs[e].pads[pd].layerP(l).lout = keptOut[e][pd][l + 1];
      }
    }
    for (int a = 0; a < kAuxes; a++) mix.aux[a].out = keptAOut[a];
  }
  setContext(cur);
  applyParams();
  if (missing) setStatus(Str::fmt("%d sample%s not found - the pads keep their file paths", missing, missing == 1 ? "" : "s").c());
  if (hif && ready) hif->paramsChanged();   // 10.27: the host parameters' names and values may have changed (not while init loads the default preset)
  return true;
}

// one line of a project / engine / kit text (in the context engine)
void Plugin::loadLine(const char* c, LoadCtx& x) {
  if (!strncmp(c, "master2 ", 8)) {
    params[PARAM_MASTER] = Clamp((float)atof(c + 8), 0.f, 1.f);
  } else if (!strncmp(c, "gmix ", 5)) {
    char k = c[5];
    int i = atoi(c + 7);
    const char* r = strchr(c + 7, ' ');
    if (k == 'e' && r && i >= 0 && i < Mixer::kEngines) {
      GlobalChan& g = mix.ech[i];
      sscanf(r, "%f %f %f %d %d %d %f %f %f %f", &g.level, &g.pan, &g.pitch, &g.mute, &g.solo, &g.out, &g.send[0], &g.send[1], &g.send[2],
             &g.send[3]);
      g.out = Clamp(g.out, 0, OUT_COUNT - 1);
    } else if (k == 'a' && r && i >= 0 && i < kAuxes) {
      GlobalChan& g = mix.aux[i];
      sscanf(r, "%f %d %d %d %d", &g.level, &g.mute, &g.solo, &g.out, &g.pre);
      g.out = Clamp(g.out, 0, OUT_COUNT - 1);
    } else if (k == 'm') {
      mix.master.pitch = Clamp((float)atof(c + 7), -12.f, 12.f);
    }
  } else if (!strncmp(c, "chain ", 6) || !strncmp(c, "fx ", 3)) {
    bool isFx = c[0] == 'f';
    const char* q = c + (isFx ? 3 : 6);
    char scope = *q;
    int a = 0, b = 0, slot = 0, pos = 0;
    FxChain* ch = nullptr;
    if (sscanf(q + 1, "%d %d%n", &a, &b, &pos) >= 2) {
      if (scope == 'l' && a >= 0 && a < Engine::kPads && b >= 0 && b < Pad::kLayers) ch = &eng.pads[a].layerFx(b);
      else if (scope == 'p' && a >= 0 && a < Engine::kPads) ch = &eng.pads[a].pfx;
      else if (scope == 'e' && a >= 0 && a < Mixer::kEngines) ch = &mix.ech[a].fx;
      else if (scope == 'a' && a >= 0 && a < kAuxes) ch = &mix.aux[a].fx;
      else if (scope == 'm') ch = &mix.master.fx;
      else if (scope == 'E') ch = &mix.ech[Clamp((int)(ce - engs), 0, Mixer::kEngines - 1)].fx;   // 9.31: an engine file's own channel
    }
    if (ch) {
      q += 1 + pos;
      if (!isFx) sscanf(q, "%d %f", &ch->power, &ch->mix);
      else if (sscanf(q, "%d%n", &slot, &pos) >= 1 && slot >= 0 && slot < FxChain::kSlots) {
        FxLoadSlot(ch->s[slot], q + pos, sr, eng.fxGy, AtomicLoad(&eng.epoch), x.ver);   // (9.75: vintage modes; 9.76: units, as designed)
      }
    }
  } else if (!strncmp(c, "master ", 7)) {   // before 6.0: 0.8 = 0 dB on a -60..+6 dB scale
    float v = Clamp((float)atof(c + 7), 0.f, 1.f);
    float db = v <= 0.001f ? -200.f : (v <= 0.8f ? -60.f + 60.f * (v / 0.8f) : 6.f * (v - 0.8f) / 0.2f);
    params[PARAM_MASTER] = db <= -59.f ? 0.f : FaderDbToPos(db, 2.f);
  } else if (!strncmp(c, "engine ", 7)) {
    setContext(atoi(c + 7));
  } else if (!strncmp(c, "padrepeat ", 10)) {
    int a = 0, d = 8, sy = 1, fl = 0;
    float fv = 1;
    sscanf(c + 10, "%d %d %d %d %f", &a, &d, &sy, &fl, &fv);
    padRepeat = a != 0; repeatDiv = Clamp(d, 0, 13); repeatSync = sy != 0; fullLevel = fl != 0; fullLevelVel = Clamp(fv, 0.f, 1.f);
  } else if (!strncmp(c, "gmap ", 5)) {
    int e = -1, pad = -1, ch = -1, cc = -1;
    char key[16] = "";
    if (sscanf(c + 5, "%d %d %15s %d %d", &e, &pad, key, &ch, &cc) == 5 && e >= 0 && e < kEngines && pad >= 0 && pad < Pattern::kRows &&
        nGmaps < kGraphMaps)
      for (int l = LANE_VEL; l < LANE_COUNT; l++)
        if (!strcmp(kLanes[l].key, key)) {
          GraphMap& g = gmaps[nGmaps++];
          g = GraphMap();
          g.e = e; g.pad = pad; g.lane = l; g.ch = Clamp(ch, 0, 15); g.cc = Clamp(cc, 0, 127);
        }
  } else if (!strncmp(c, "lanecc ", 7)) {
    int e = -1, cc = -1;
    char key[16] = "";
    if (sscanf(c + 7, "%d %15s %d", &e, key, &cc) == 3 && e >= 0 && e < kEngines && cc >= 0 && cc < 128)
      for (int l = LANE_PAN; l < LANE_COUNT; l++)
        if (!strcmp(kLanes[l].key, key)) laneCC[e][l] = (signed char)cc;
  } else if (!strncmp(c, "presetname ", 11)) snprintf(presetLabel, sizeof presetLabel, "%s", c + 11);
  else if (!strncmp(c, "kitname ", 8)) {
    int e = -1, pos = 0;
    if (sscanf(c + 8, "%d %n", &e, &pos) >= 1 && e >= 0 && e < kEngines) snprintf(kitLabel[e], sizeof kitLabel[e], "%s", c + 8 + pos);
  } else if (!strncmp(c, "midiout ", 8)) {
    int a = 0, b = 0, l = 0, au = 1;
    sscanf(c + 8, "%d %d %d %d", &a, &b, &l, &au);
    midiOutNote = a != 0; midiOutCC = b != 0; mapLock = l != 0; mapAuto = au != 0;
  } else if (!strncmp(c, "map ", 4)) {
    MidiMap m;
    int got = sscanf(c + 4, "%d %d %d %d %f %f %f %f %f %d %d %d", &m.ch, &m.cc, &m.target, &m.type, &m.mn, &m.mx, &m.lo, &m.hi, &m.curve, &m.focus,
                     &m.host, &m.law);
    if (got >= 3) m.target = FxTargetUpgrade(m.target);
    if (PtrTarget(m.target) && got < 9) got = 0;
    if (!((m.curve > 0.01f && m.curve < 100.f) || m.curve == kCurveCubicDb)) m.curve = 1;   // (9.57: Voice Gain's law kept)
    if (const char* bar = strchr(c, '|')) {
      const char* bar2 = strchr(bar + 1, '|');   // 9.79: the path
      if (bar2) {
        snprintf(m.name, sizeof m.name, "%.*s", (int)Min((size_t)(sizeof m.name - 1), (size_t)(bar2 - bar - 1)), bar + 1);
        snprintf(m.path, sizeof m.path, "%s", bar2 + 1);
      } else snprintf(m.name, sizeof m.name, "%s", bar + 1);
    }
    if (got >= 6 && nMaps < kMaps && ValidMapTarget(m.target) && m.ch >= 0 && m.ch < 16 && m.cc >= 0 && m.cc < 128) {
      m.type = Clamp(m.type, 0, MAPTYPE_COUNT - 1);   // (the old Toggle, 1, is Momentary)
      m.mn = Clamp(m.mn, 0.f, 1.f);
      m.mx = Clamp(m.mx, 0.f, 1.f);
      // 10.15: Steps reach 128 now - a mapping of an engine's Steps saved before keeps the lengths it gave (1 - 64)
      if (x.ver > 0 && x.ver < 10915 && m.target >= MAPT_ESET && m.target < MAPT_ESET_END && (m.target - MAPT_ESET) % 128 == ESET_STEPS) {
        m.mn *= 63.f / 127.f;
        m.mx *= 63.f / 127.f;
      }
      m.focus = m.focus ? 1 : 0;
      if (m.host < -1 || m.host >= kHostParams) m.host = -1;
      m.law = Clamp(m.law, 0, 2);
      mapSent[nMaps] = -1;
      maps[nMaps++] = m;
    }
  } else if (!strncmp(c, "modbip", 6)) {   // "modbip2": bipolar sources; "modbip" (before 9.29): the slots' flag meant the other way
    bool oldBip = c[6] != '2';
    const char* q = c + (oldBip ? 6 : 7);
    int k = 0, pos = 0;
    while (sscanf(q, "%d%n", &k, &pos) == 1) {
      if (k > 0 && k < MS_COUNT) { if (oldBip) x.oldBip[k] = 1; else srcBip[k] = 1; }
      q += pos;
    }
    if (oldBip) x.anyOldBip = true;
  } else if (!strncmp(c, "macro ", 6)) {
    int m = 0, pos = 0;
    float v = 0;
    if (sscanf(c + 6, "%d %f%n", &m, &v, &pos) >= 2 && m >= 0 && m < 4) {
      params[PARAM_MACRO1 + m] = Clamp(v, 0.f, 1.f);
      const char* nm = c + 6 + pos;
      while (*nm == ' ') nm++;
      snprintf(macroName[m], sizeof(macroName[m]), "%s", nm);
    }
  } else if (!strncmp(c, "slotname ", 9)) {   // 9.64
    int k = -1, pos = 0;
    if (sscanf(c + 9, "%d%n", &k, &pos) >= 1 && k >= 0 && k < 16) {
      const char* nm = c + 9 + pos;
      while (*nm == ' ') nm++;
      snprintf(slotName[k], sizeof(slotName[k]), "%s", nm);
    }
  } else if (!strncmp(c, "tm ", 3) || !strncmp(c, "tmg ", 4) || !strncmp(c, "tmh ", 4) || !strncmp(c, "tmi ", 4)) {   // TransMod slots: "tm" per engine
    bool old = c[2] == ' ';                                                                          // before 9.29, "tmg" global,
    ModSlot ms;                                                                                       // "tmh" 9.64 (new rate travel)
    int k = -1;
    if (ParseSlotLine(c + (old ? 3 : 4), old, &k, ms, c[2] == 'g', c[2] == 'h')) {   // ("tmi" 10.46: today's rate list)
      if (old) {   // before 9.29 every engine had its own 16: gathered, then merged into the global ones (finishOldSlots)
        int e = (int)(ce - engs);
        if (ms.retrig) { ms.rsEngine = e; ms.rsPads = ~0ull; }
        else if (ms.type == MT_ADENV) { ms.rsEngine = e; ms.rsPads = ~0ull; }   // (it started on any hit then)
        x.oldSlots[e][k] = ms;
        x.anyOldSlots = true;
      } else if (x.engineOnly) {   // an engine / kit / pad file: its modulators join the global ones
        if (ms.rsPads) ms.rsEngine = (int)(ce - engs);   // (Reset on Pad(s): this engine's pads now)
        x.oldSlots[(int)(ce - engs)][k] = ms;
        x.anyOldSlots = true;
      } else modBank.s[k] = ms;
    }
  } else if (!strncmp(c, "xr ", 3) || !strncmp(c, "xr2 ", 4)) {
    int sv = 0, kd = 0, a = 0, b = 0, par = 0;
    float d = 0;
    bool old = c[2] == ' ';
    int got = sscanf(c + (old ? 3 : 4), "%d %d %d %d %d %f", &sv, &kd, &a, &b, &par, &d);
    if (old && par >= XP_FX0) {   // before 9.29: 12 per effect slot, Input / Mix / Output at 8-10
      int k = (par - XP_FX0) / 12, i = (par - XP_FX0) % 12;
      par = i < 8 ? XP_FX0 + k * kXFxPars + i : i <= 10 ? XP_FX0 + k * kXFxPars + FXI_TRIM + (i - 8) : -1;
    }
    bool okPar = kd == XK_SLOT ? a < ModBank::kSlots && par < kModSlotParams : par < XP_FX0 + FxChain::kSlots * kXFxPars;   // 9.29: slot knobs
    if (got == 6 && sv > MS_NONE && sv < MS_COUNT && kd > XK_NONE && kd <= XK_SLOT &&
        a >= 0 && a < Engine::kPads && b >= 0 && b < Pad::kLayers && par >= 0 && okPar)
      for (int k = 0; k < kXRoutes; k++)
        if (eng.xr[k].src <= MS_NONE || eng.xr[k].depth == 0) {
          XRoute& r = eng.xr[k];
          r.src = (signed char)sv; r.kind = (signed char)kd; r.a = (unsigned char)a; r.b = (unsigned char)b; r.par = (short)par; r.depth = Clamp(d, -1.f, 1.f);
          break;
        }
  } else if (!strncmp(c, "gxr ", 4)) {   // 10.8: a route onto an Aux / the Master channel
    int sv = 0, kd = 0, a = 0, par = 0;
    float d = 0;
    if (sscanf(c + 4, "%d %d %d %d %f", &sv, &kd, &a, &par, &d) == 5 && sv > MS_NONE && sv < MS_COUNT && (kd == XK_AUX || kd == XK_MASTER) &&
        a >= 0 && a < (kd == XK_AUX ? kAuxes : 1) && (par == XP_LEVEL || (par >= XP_CHMIX && par < XP_FX0 + FxChain::kSlots * kXFxPars)) && d == d && d != 0)
      for (int k = 0; k < kXRoutes; k++)
        if (gxr[k].src <= MS_NONE || gxr[k].depth == 0) {
          XRoute& r = gxr[k];
          r.kind = (signed char)kd; r.a = (unsigned char)a; r.b = 0; r.par = (short)par; r.depth = Clamp(d, -1.f, 1.f); r.src = (signed char)sv;
          break;
        }
  } else if (!strncmp(c, "auxname ", 8)) {   // 10.8
    int a = atoi(c + 8);
    const char* nm = strchr(c + 8, ' ');
    if (nm && a >= 0 && a < kAuxes) snprintf(auxName[a], sizeof auxName[a], "%s", nm + 1);
  } else if (!strncmp(c, "ename ", 6)) {
    int e = atoi(c + 6);
    const char* nm = strchr(c + 6, ' ');
    if (nm && e >= 0 && e < kEngines) snprintf(engName[e], sizeof(engName[e]), "%s", nm + 1);
  } else if (!strncmp(c, "pname ", 6)) {
    int i = atoi(c + 6);
    const char* nm = strchr(c + 6, ' ');
    if (nm && i >= 0 && i < Sequencer::kPatterns) snprintf(seq.pats[i].name, sizeof(seq.pats[i].name), "%s", nm + 1);
  } else if (!strncmp(c, "scenecfg ", 9)) {
    sceneStartOld = START_IMMEDIATE;
    sscanf(c + 9, "%d %d %d", &sceneBank, &sceneSel, &sceneStartOld);
    sceneBank = Clamp(sceneBank, 0, kSceneBanks - 1);
    sceneSel = Clamp(sceneSel, -1, kScenes - 1);
    sceneStartOld = Clamp(sceneStartOld, 0, 2);
  } else if (!strncmp(c, "scenestart ", 11)) {   // 9.85
    int i = -1, m = 0;
    if (sscanf(c + 11, "%d %d", &i, &m) == 2 && i >= 0 && i < kScenes) scenes[i].start = (u8)Clamp(m, 0, 2);
  } else if (!strncmp(c, "scenename ", 10)) {   // 9.42
    int i = -1, pos = 0;
    if (sscanf(c + 10, "%d%n", &i, &pos) == 1 && i >= 0 && i < kScenes) {
      const char* q = c + 10 + pos;
      while (*q == ' ') q++;
      snprintf(scenes[i].name, sizeof(scenes[i].name), "%s", q);
    }
  } else if (!strncmp(c, "scene ", 6)) {
    const char* q = c + 6;
    int i = -1, pos = 0;
    if (sscanf(q, "%d%n", &i, &pos) == 1 && i >= 0 && i < kScenes) {
      Scene& sc = scenes[i];
      sc.used = true;
      sc.start = (u8)sceneStartOld;   // (a scenestart line after it says otherwise)
      q += pos;
      for (int e = 0; e < kEngines; e++) {
        int pt = 0, pw = 1;
        if (sscanf(q, "%d %d%n", &pt, &pw, &pos) < 2) break;
        sc.pat[e] = (signed char)Clamp(pt, 0, Sequencer::kPatterns - 1);
        sc.power[e] = pw != 0;
        q += pos;
      }
      while (*q == ' ') q++;
      snprintf(sc.name, sizeof(sc.name), "%s", q);
    }
  } else if (!strncmp(c, "song ", 5)) {
    int on = 0, lp = 0;
    sscanf(c + 5, "%d %d", &on, &lp);
    song.on = on != 0;
    loopSong = lp != 0;
  } else if (!strncmp(c, "songloop ", 9)) {
    double a = 0, b = 16;
    if (sscanf(c + 9, "%lf %lf", &a, &b) == 2 && a >= 0 && b > a) { song.loopA = a; song.loopB = b; }
  } else if (!strncmp(c, "clip ", 5)) {
    SongClip cl;
    if (sscanf(c + 5, "%d %d %lf %lf %lf", &cl.engine, &cl.pattern, &cl.start, &cl.len, &cl.phase) >= 4 && cl.engine >= 0 && cl.engine < kEngines &&
        cl.pattern >= 0 && cl.pattern < Sequencer::kPatterns && cl.len > 0 && cl.start >= 0 && song.room(1))
      song.clips.push(cl);
  } else if (!strncmp(c, "ui ", 3)) {
    int b = 0, sp = 0, pg = 0, ce2 = 0, pm = 0;
    int got = sscanf(c + 3, "%d %d %d %d %d", &b, &sp, &pg, &ce2, &pm);
    if (got >= 5) padMode = pm == 4 ? 0 : Clamp(pm, 0, 5);
    if (got >= 4) cur = Clamp(ce2, 0, kEngines - 1);
    if (got >= 2) {
      bank = Clamp(b, 0, 3);
      selPad = Clamp(sp, 0, Engine::kPads - 1);
    }
    if (got >= 3) page = Clamp(pg, 0, 1);
  } else if (!strncmp(c, "seq ", 4)) {
    const char* t;
    if ((t = strstr(c, "cur="))) seq.current = Clamp(atoi(t + 4), 0, Sequencer::kPatterns - 1);
    if ((t = strstr(c, "swing="))) seq.swingOn = atoi(t + 6) != 0;
    if ((t = strstr(c, "depth="))) seq.swingDepth = Clamp((float)atof(t + 6), 0.f, 1.f);
    if ((t = strstr(c, "swtpl="))) seq.setTemplate(atoi(t + 6));
    seq.tmLegacy = true;   // until a "tmod" line: an old save's per-pattern tempo modifier sets the engine's
    if ((t = strstr(c, "power="))) seq.power = atoi(t + 6) != 0;
    if (!seq.swingOn) seq.swingDepth = 0;   // 9.15: no separate on / off any more (classic): swing that was off stays off
    seq.swingOn = true;
  } else if (!strncmp(c, "tmod ", 5)) {
    int a = 1, b = 1;
    sscanf(c + 5, "%d %d", &a, &b);
    seq.tmNum = Clamp(a, 1, 16);
    seq.tmDen = Clamp(b, 1, 16);
    seq.tmLegacy = false;
  } else if (!strncmp(c, "swt ", 4)) {
    const char* bar = strchr(c + 4, '|');
    if (bar) {
      int nl = Min((int)(bar - (c + 4)), (int)sizeof seq.swingName - 1);
      memcpy(seq.swingName, c + 4, nl);
      seq.swingName[nl] = 0;
      const char* q = bar + 1;
      for (int k = 0; k < 16 && *q; k++) {
        seq.swingT[k] = Clamp((float)atof(q), -1.f, 1.f);
        q = strchr(q, ',');
        if (!q) break;
        q++;
      }
    }
  } else if (!strncmp(c, "tcol ", 5)) {
    const char* q = c + 5;
    for (int k = 0; k < 64 && *q; k++) {
      seq.trackCol[k] = (u8)Clamp(atoi(q), 0, 255);
      q = strchr(q, ',');
      if (!q) break;
      q++;
    }
  } else if (!strncmp(c, "tlen ", 5)) {
    int i = atoi(c + 5);
    const char* q = strchr(c + 5, ' ');
    if (i >= 0 && i < Sequencer::kPatterns && q) {
      q++;
      for (int r = 0; r < Pattern::kRows && *q; r++) {
        seq.pats[i].trackLen[r] = (u8)Clamp(atoi(q), 0, Pattern::kMaxSteps);
        q = strchr(q, ',');
        if (!q) break;
        q++;
      }
    }
  } else if (!strncmp(c, "dur ", 4)) {
    int i = -1, r = -1, pos = 0;
    if (sscanf(c + 4, "%d %d %n", &i, &r, &pos) >= 2 && i >= 0 && i < Sequencer::kPatterns && r >= 0 && r < Pattern::kRows) {
      const char* h = c + 4 + pos;
      for (int k = 0; k < Pattern::kMaxSteps && h[0] && h[1] && h[2] && h[3]; k++, h += 4) {
        char b2[5] = {h[0], h[1], h[2], h[3], 0};
        seq.pats[i].dur[r][k] = (u16)strtol(b2, nullptr, 16);
      }
    }
  } else if (!strncmp(c, "pat ", 4)) {
    int i = atoi(c + 4);
    if (i >= 0 && i < Sequencer::kPatterns) {
      Pattern& P = seq.pats[i];
      const char* t;
      if ((t = strstr(c, "len="))) P.length = Clamp(atoi(t + 4), 1, Pattern::kMaxSteps);
      if ((t = strstr(c, "res="))) P.res = Clamp(atoi(t + 4), 0, RES_COUNT - 1);
      if ((t = strstr(c, "gated="))) P.gated = atoi(t + 6) != 0;
      if ((t = strstr(c, "restart="))) P.restart = atoi(t + 8) != 0;
      if ((t = strstr(c, "remix="))) P.remix = atoi(t + 6) != 0;
      if ((t = strstr(c, "tmod="))) {   // before 9.24: per pattern; the current pattern's ratio becomes the engine's
        static const int kN[kTempoMods] = {1, 1, 1, 2, 3, 1, 4, 3, 2, 3, 4}, kD[kTempoMods] = {4, 3, 2, 3, 4, 1, 3, 2, 1, 1, 1};
        int k = Clamp(atoi(t + 5), 0, kTempoMods - 1);
        if (seq.tmLegacy && i == seq.current) { seq.tmNum = kN[k]; seq.tmDen = kD[k]; }
      }
      if ((t = strstr(c, "lock="))) P.locked = atoi(t + 5) != 0;
      if ((t = strstr(c, "tlock="))) sscanf(t + 6, "%u,%u", &P.lockLo, &P.lockHi);
      if ((t = strstr(c, "mute="))) sscanf(t + 5, "%u,%u", &P.muteLo, &P.muteHi);
      if ((t = strstr(c, "solo="))) sscanf(t + 5, "%u,%u", &P.soloLo, &P.soloHi);
      if ((t = strstr(c, "swing="))) {   // before 5.1 swing was per pattern: it becomes the engine swing
        float sw = Clamp((float)atof(t + 6), 0.5f, 0.75f);
        if (sw > 0.5f) { seq.swingOn = true; seq.swingDepth = Max(seq.swingDepth, (sw - 0.5f) / 0.25f); }
      }
    }
  } else if (!strncmp(c, "lane ", 5) || !strncmp(c, "var ", 4)) {
    bool isVar = c[0] == 'v';
    const char* body = c + (isVar ? 4 : 5);
    int i = -1, r = -1, pos = 0;
    char key[8] = {0};
    if (sscanf(body, "%d %d %7s %n", &i, &r, key, &pos) >= 3 && i >= 0 && i < Sequencer::kPatterns && r >= 0 && r < Pattern::kRows) {
      Pattern& P = seq.pats[i];
      int ln = -1;
      for (int k = LANE_VEL; k < LANE_COUNT; k++)
        if (!strcmp(key, kLanes[k].key)) ln = k;
      const char* h = body + pos;
      if (isVar && ln > 0) P.variance[r][ln] = (signed char)Clamp(atoi(h), -100, 100);
      else if (!isVar && ln > LANE_VEL) {
        for (int k = 0; k < Pattern::kMaxSteps && h[0] && h[1]; k++, h += 2) {
          char b2[3] = {h[0], h[1], 0};
          P.set(ln, r, k, (int)strtol(b2, nullptr, 16) - 128);
        }
      } else if (!strncmp(key, "px", 2) && key[2] >= '1' && key[2] <= '6' && !key[3]) {   // before 9.29 (converted at the end)
        LoadCtx::OldPfx o;
        memset(&o, 0, sizeof o);
        o.e = (short)(ce - engs); o.pat = (short)i; o.row = (short)r; o.slot = (short)(key[2] - '1');
        o.isVar = isVar;
        if (isVar) o.var = (signed char)Clamp(atoi(h), -100, 100);
        else
          for (int k = 0; k < Pattern::kMaxSteps && h[0] && h[1]; k++, h += 2) {
            char b2[3] = {h[0], h[1], 0};
            o.v[k] = (signed char)Clamp((int)strtol(b2, nullptr, 16) - 128, -100, 100);
          }
        x.oldPfx.push(o);
      } else if (!isVar && !strcmp(key, "p")) {   // before 5.1: one pitch lane of +-24 semitones -> octave + coarse pitch
        for (int k = 0; k < Pattern::kMaxSteps && h[0] && h[1]; k++, h += 2) {
          char b2[3] = {h[0], h[1], 0};
          int v = (int)strtol(b2, nullptr, 16) - 128;
          P.set(LANE_OCTAVE, r, k, v / 12);
          P.set(LANE_COARSE, r, k, v % 12);
        }
      } else if (!isVar && !strcmp(key, "d")) {   // before 5.1: decay 1..100 % -> Amp Env Decay graph
        for (int k = 0; k < Pattern::kMaxSteps && h[0] && h[1]; k++, h += 2) {
          char b2[3] = {h[0], h[1], 0};
          P.set(LANE_ADEC, r, k, (int)strtol(b2, nullptr, 16) - 128 - 100);
        }
      }
    }
  } else if (!strncmp(c, "lanesx ", 7)) {
    int k = -1, a = 0, b = 0, d = 0;
    if (sscanf(c + 7, "%d %d %d %d", &k, &a, &b, &d) >= 2 && k >= 0 && k < Engine::kPads) {
      rowLaneX[k][0] = Clamp(a, 0, LANE_COUNT - 1); rowLaneX[k][1] = Clamp(b, 0, LANE_COUNT - 1); rowLaneX[k][2] = Clamp(d, 0, LANE_COUNT - 1);
    }
  } else if (!strncmp(c, "lanes2 ", 7)) {
    const char* t = c + 7;
    for (int k = 0; k < Engine::kPads && *t; k++) {
      rowLane[k] = Clamp(atoi(t), 0, LANE_COUNT - 1);
      const char* cm = strchr(t, ',');
      if (!cm) break;
      t = cm + 1;
    }
  } else if (!strncmp(c, "lanes ", 6)) {   // before 5.1: one digit per pad, old lane numbers
    static const int oldMap[8] = {LANE_NONE, LANE_VEL, LANE_COARSE, LANE_PAN, LANE_ADEC, LANE_REPEAT, LANE_PROB, LANE_START};
    const char* t = c + 6;
    for (int k = 0; k < Engine::kPads && *t; k++, t++) rowLane[k] = oldMap[Clamp(*t - '0', 0, 7)];
  } else if (!strncmp(c, "drag ", 5)) {
    dragLane = Clamp(atoi(c + 5), (int)LANE_VEL, LANE_COUNT - 1);
  } else if (!strncmp(c, "edit2 ", 6)) {
    splitLane = Clamp(atoi(c + 6), (int)LANE_VEL, LANE_COUNT - 1);
  } else if (!strncmp(c, "edit ", 5)) {
    static const int oldMap[8] = {LANE_VEL, LANE_VEL, LANE_COARSE, LANE_PAN, LANE_ADEC, LANE_REPEAT, LANE_PROB, LANE_START};
    splitLane = oldMap[Clamp(atoi(c + 5), 0, 7)];
  } else if (!strncmp(c, "row ", 4)) {
    int i = -1, r = -1, pos = 0;
    if (sscanf(c + 4, "%d %d %n", &i, &r, &pos) >= 2 && i >= 0 && i < Sequencer::kPatterns && r >= 0 && r < Pattern::kRows) {
      const char* h = c + 4 + pos;
      for (int k = 0; k < Pattern::kMaxSteps && h[0] && h[1]; k++, h += 2) {
        char b2[3] = {h[0], h[1], 0};
        seq.pats[i].vel[r][k] = (u8)Clamp((int)strtol(b2, nullptr, 16), 0, 127);
      }
    }
  } else if (!strncmp(c, "folder ", 7)) {
    lastFolder = c + 7;
  } else if (!strncmp(c, "padname ", 8)) {
    int i = atoi(c + 8);
    const char* sp = strchr(c + 8, ' ');
    if (i >= 0 && i < Engine::kPads && sp) snprintf(eng.pads[i].name, sizeof eng.pads[i].name, "%s", sp + 1);
  } else if (!strncmp(c, "layername ", 10)) {
    int i = -1, l = -1, pos = 0;
    if (sscanf(c + 10, "%d %d %n", &i, &l, &pos) >= 2 && i >= 0 && i < Engine::kPads && l >= 0 && l < Pad::kLayers)
      snprintf(eng.pads[i].lname[l], sizeof eng.pads[i].lname[l], "%s", c + 10 + pos);
  } else if (!strncmp(c, "pad ", 4)) {
    int i = atoi(c + 4);
    if (i >= 0 && i < Engine::kPads) {
      if (x.v1) { x.v1x[i][0] = V1Extra(); ParseV1(strchr(c + 4, ' '), eng.pads[i].p, x.v1x[i][0]); x.v1seen[i][0] = true; }
      else ParsePadTokens(strchr(c + 4, ' '), eng.pads[i].p);
    }
  } else if (!strncmp(c, "layer ", 6)) {
    int i = -1, l = -1, pos = 0;
    if (sscanf(c + 6, "%d %d%n", &i, &l, &pos) == 2 && i >= 0 && i < Engine::kPads && l >= 1 && l < Pad::kLayers) {
      if (x.v1) { x.v1x[i][l] = V1Extra(); ParseV1(c + 6 + pos, eng.pads[i].layerP(l), x.v1x[i][l]); x.v1seen[i][l] = true; }
      else ParsePadTokens(c + 6 + pos, eng.pads[i].layerP(l));
    }
  } else if (!strncmp(c, "lmark ", 6)) {   // 10.16: a missing layer's markers in frames of its file
    int i = -1, l = -1;
    float m[4] = {-1, -1, -1, -1};
    if (sscanf(c + 6, "%d %d %f %f %f %f", &i, &l, &m[0], &m[1], &m[2], &m[3]) == 6 && i >= 0 && i < Engine::kPads && l >= 0 && l < Pad::kLayers &&
        !eng.pads[i].layerSample(l) && !eng.pads[i].layerMissing(l).empty())
      for (int k = 0; k < 4; k++) eng.pads[i].missMk[l][k] = m[k];
  } else if (!strncmp(c, "lfile ", 6)) {
    int i = -1, l = -1, pos = 0;
    if (sscanf(c + 6, "%d %d %n", &i, &l, &pos) == 2 && i >= 0 && i < Engine::kPads && l >= 1 && l < Pad::kLayers) {
      eng.pads[i].missMk[l][0] = -2;
      const char* path = c + 6 + pos;
      fileRestore = true;   // 10.8: (the file's own settings stay - see loadPadFile)
      bool ok = loadPadFile(i, path, l);
      fileRestore = false;
      if (!ok) {
        eng.pads[i].layerMissing(l) = path;
        x.missing++;
      }
    }
    progStep();
  } else if (!strncmp(c, "file ", 5)) {
    int i = atoi(c + 5);
    const char* path = strchr(c + 5, ' ');
    if (i >= 0 && i < Engine::kPads) eng.pads[i].missMk[0][0] = -2;
    fileRestore = true;
    bool ok = path && i >= 0 && i < Engine::kPads ? loadPadFile(i, path + 1) : true;
    fileRestore = false;
    if (!ok) {
      eng.pads[i].missing = path + 1;   // keep it: the drive may just not be connected
      x.missing++;
    }
    progStep();
  }
}

// an engine (.phengine) or kit (.phkit) file into engine e: everything else stays as it is
// ---- 9.31:
//      what is locked is kept through a load: whole pads (as a pad file), single layers (sample, settings, name, effects),
//      whole patterns, and locked tracks inside other patterns
struct Plugin::LockKeep {
  bool pad[Engine::kPads] = {};
  Str padText[Engine::kPads];
  int padNote[Engine::kPads] = {};
  struct Lay { bool on = false; PadParams pp; Sample* s = nullptr; Str miss; float mk[4] = {-2, -2, -2, -2}; char name[32] = {}; Str fx[FxChain::kSlots]; int power = 1; float mix = 1;
               XRoute xr[kXRoutes]; int nxr = 0; };   // (10.17: its channel's modulation, all of it)
  Lay lay[Engine::kPads][Pad::kLayers];
  Pattern* pat[Sequencer::kPatterns] = {};
  bool any = false;
};
Plugin::LockKeep* Plugin::keepLocks(int e, bool pads, bool pats, int onlyPad) {
  Engine& d = engs[Clamp(e, 0, kEngines - 1)];
  LockKeep* k = new LockKeep();
  for (int i = 0; i < Engine::kPads && pads; i++) {
    if (onlyPad >= 0 && i != onlyPad) continue;
    Pad& pd = d.pads[i];
    if (pd.p.dlock) { k->pad[i] = true; k->padText[i] = savePart(PART_PAD, e, i); k->padNote[i] = pd.p.note; k->any = true; continue; }
    for (int l = 0; l < Pad::kLayers; l++) {
      if (!pd.layerP(l).llock) continue;
      LockKeep::Lay& y = k->lay[i][l];
      y.on = true;
      y.pp = pd.layerP(l);
      y.s = pd.layerSample(l);
      if (y.s) y.s->refs++;   // (held while the load runs)
      y.miss = pd.layerMissing(l);
      memcpy(y.mk, pd.missMk[l], sizeof y.mk);
      memcpy(y.name, pd.lname[l], sizeof y.name);
      y.nxr = 0;
      for (int q = 0; q < kXRoutes && y.nxr < kXRoutes; q++)   // 10.17: a locked layer keeps its channel's modulation through engine / kit loads
        if (d.xr[q].kind == XK_LAYER && d.xr[q].a == i && d.xr[q].b == l && d.xr[q].src > MS_NONE && d.xr[q].depth != 0) y.xr[y.nxr++] = d.xr[q];
      FxChain& c = pd.layerFx(l);
      for (int q = 0; q < FxChain::kSlots; q++) FxSaveSlot(c.s[q], y.fx[q]);
      y.power = c.power;
      y.mix = c.mix;
      k->any = true;
    }
  }
  for (int i = 0; i < Sequencer::kPatterns && pats; i++) {
    const Pattern& P = seqs[e].pats[i];
    if (P.locked || P.lockLo || P.lockHi) { k->pat[i] = new Pattern(P); k->any = true; }
  }
  return k;
}
void Plugin::restoreLocks(int e, LockKeep* k) {
  if (!k) return;
  Engine& d = engs[Clamp(e, 0, kEngines - 1)];
  int ep = AtomicLoad(&engs[0].epoch);
  for (int i = 0; i < Engine::kPads; i++) {
    Pad& pd = d.pads[i];
    if (k->pad[i]) {
      bool sl = shareLoaded, lr = lockRestoring;
      shareLoaded = false;
      lockRestoring = true;
      pd.p.dlock = 0;
      for (int l = 0; l < Pad::kLayers; l++) pd.layerP(l).llock = 0;   // 10.17: the new engine's locks aren't this pad's (its text brings its own)
      loadPart(PART_PAD, e, i, k->padText[i].c());
      lockRestoring = lr;
      shareLoaded = sl;
      pd.p.note = k->padNote[i];
      pd.p.dlock = 1;
      continue;
    }
    for (int l = 0; l < Pad::kLayers; l++) {
      LockKeep::Lay& y = k->lay[i][l];
      if (!y.on) continue;
      PadParams np = y.pp;
      if (l == 0) PadKeepPadFields(np, pd.p);   // (the pad's own settings are the new pad's)
      pd.layerP(l) = np;
      d.setLayerSample(i, l, y.s);
      if (y.s && --y.s->refs <= 0) d.graveyard.push({y.s, AtomicLoad(&d.epoch)});
      pd.layerMissing(l) = y.miss;
      memcpy(pd.missMk[l], y.mk, sizeof y.mk);
      memcpy(pd.lname[l], y.name, sizeof y.name);
      for (int q = 0; q < kXRoutes; q++)   // 10.17: its own channel modulation, not the new engine's
        if (d.xr[q].kind == XK_LAYER && d.xr[q].a == i && d.xr[q].b == l) d.xr[q] = XRoute();
      for (int r = 0, q = 0; r < y.nxr; r++) {
        while (q < kXRoutes && d.xr[q].src > MS_NONE && d.xr[q].depth != 0) q++;
        if (q < kXRoutes) d.xr[q++] = y.xr[r];
      }
      FxChain& c = pd.layerFx(l);
      for (int q = 0; q < FxChain::kSlots; q++) {
        if (y.fx[q].empty()) FxSetType(c.s[q], FX_NONE, sr, engs[0].fxGy, ep);
        else FxLoadSlot(c.s[q], y.fx[q].c(), sr, engs[0].fxGy, ep);
      }
      c.power = y.power;
      c.mix = y.mix;
    }
  }
  for (int i = 0; i < Sequencer::kPatterns; i++) {
    Pattern* o = k->pat[i];
    if (!o) continue;
    Pattern& P = seqs[e].pats[i];
    if (o->locked) P = *o;
    else for (int r = 0; r < Pattern::kRows; r++) if (o->trackLocked(r)) P.copyRowFrom(*o, r);
    delete o;
  }
  if (k->any) setStatus("Locked pads, layers and patterns were kept");
  delete k;
}

bool Plugin::loadEngineText(int e, const char* text, bool kitOnly) {
  if (!StateHeader(text)) return false;
  LockKeep* lk = keepLocks(e, true, !kitOnly);
  bool ok = loadEngineTextRaw(e, text, kitOnly);
  restoreLocks(e, lk);
  return ok;
}

bool Plugin::loadEngineTextRaw(int e, const char* text, bool kitOnly) {
  if (!StateHeader(text)) return false;
  loadSerial++;   // 9.27: an undo step in the editor (was: a new history)
  static const char* global[] = {"master", "gmix ", "auxname ", "gxr ", "ui ", "ename ", "scenecfg ", "scene ", "scenename ", "scenestart ", "song ", "clip ", "folder ", "lanes", "edit", "drag ", "engine "};
  static const char* pattern[] = {"seq ", "pat ", "row ", "lane ", "var ", "pname ", "p ", "tmod ", "swt ", "tcol ", "tlen ", "dur "};
  int keep = cur;
  // 10.16 (as designed): an engine file brings the engine's name, kit name and Global Mixer channel (reset first, then
  // the file's), while the engine's current pattern and Pattern power stay as they are
  const int keepPat = seqs[e].current;
  const bool keepPower = seqs[e].power;
  if (!kitOnly) {
    GlobalChan& g = mix.ech[Clamp(e, 0, Mixer::kEngines - 1)];
    g.level = g.pan = g.pitch = 0;
    g.mute = g.solo = 0;
    for (int a = 0; a < kAuxes; a++) g.send[a] = 0;
    kitLabel[e][0] = 0;
  }
  if (kitOnly) {   // the pads only: keep the patterns
    int ep = AtomicLoad(&engs[0].epoch);
    Engine& d = engs[e];
    for (int i = 0; i < Engine::kPads; i++) {
      d.clearPad(i);
      d.pads[i].p = PadParams();
      d.pads[i].p.note = 36 + i;
      for (int l = 1; l < Pad::kLayers; l++) d.pads[i].layerP(l) = PadParams();
      for (int l = 0; l < Pad::kLayers; l++)
        for (int k = 0; k < FxChain::kSlots; k++) FxSetType(d.pads[i].layerFx(l).s[k], FX_NONE, sr, engs[0].fxGy, ep);
      for (int k = 0; k < FxChain::kSlots; k++) FxSetType(d.pads[i].pfx.s[k], FX_NONE, sr, engs[0].fxGy, ep);
    }
    for (int k = 0; k < kXRoutes; k++) d.xr[k] = XRoute();
  } else resetEngine(e);
  setContext(e);
  static LoadCtx x;
  x.v1 = false;
  x.ver = StateHeader(text);
  x.missing = 0;
  x.oldPfx.clear();
  x.engineOnly = true;
  x.remapPad = -1;
  memset(x.v1seen, 0, sizeof(x.v1seen));
  shareLoaded = true;
  bool chainScopeGlobal = false;
  const char* line = text;
  while (*line) {
    const char* eol = strchr(line, '\n');
    int len = eol ? (int)(eol - line) : (int)strlen(line);
    Str ln;
    ln.set(line, len);
    const char* c = ln.c();
    bool skip = false;
    for (const char* g : global) skip |= !strncmp(c, g, strlen(g));
    if (kitOnly) for (const char* g : pattern) skip |= !strncmp(c, g, strlen(g));
    // only the pads' and layers' effects belong to an engine
    chainScopeGlobal = (!strncmp(c, "chain ", 6) && c[6] != 'l' && c[6] != 'p' && (c[6] != 'E' || kitOnly)) ||
                       (!strncmp(c, "fx ", 3) && c[3] != 'l' && c[3] != 'p' && (c[3] != 'E' || kitOnly));
    if (!kitOnly && !strncmp(c, "ename2 ", 7)) snprintf(engName[e], sizeof engName[e], "%s", c + 7);   // 10.16
    else if (!kitOnly && !strncmp(c, "ekit ", 5)) snprintf(kitLabel[e], sizeof kitLabel[e], "%s", c + 5);
    else if (!kitOnly && !strncmp(c, "egm ", 4)) {
      GlobalChan& g = mix.ech[Clamp(e, 0, Mixer::kEngines - 1)];
      float lv = 0, pn = 0, pt = 0, s0 = 0, s1 = 0, s2 = 0, s3 = 0;
      int mu = 0, so = 0;
      if (sscanf(c + 4, "%f %f %f %d %d %f %f %f %f", &lv, &pn, &pt, &mu, &so, &s0, &s1, &s2, &s3) == 9) {
        g.level = lv == lv ? lv : 0;
        g.pan = Clamp(pn, -1.f, 1.f);
        g.pitch = Clamp(pt, -12.f, 12.f);
        g.mute = mu ? 1 : 0;
        g.solo = so ? 1 : 0;
        g.send[0] = Clamp(s0, 0.f, 1.f); g.send[1] = Clamp(s1, 0.f, 1.f); g.send[2] = Clamp(s2, 0.f, 1.f); g.send[3] = Clamp(s3, 0.f, 1.f);
      }
    } else if (!strncmp(c, "echain", 6)) {   // 9.31: engine files carry the engine channel's effects: start clean
      if (!kitOnly) {
        FxChain& ec = mix.ech[Clamp(e, 0, Mixer::kEngines - 1)].fx;
        int ep = AtomicLoad(&engs[0].epoch);
        for (int k = 0; k < FxChain::kSlots; k++) FxSetType(ec.s[k], FX_NONE, sr, engs[0].fxGy, ep);
        ec.power = 1;
        ec.mix = 1;
      }
    } else if (!skip && !chainScopeGlobal) loadLine(c, x);
    if (!eol) break;
    line = eol + 1;
  }
  shareLoaded = false;
  if (!kitOnly) { seqs[e].current = keepPat; seqs[e].power = keepPower; }
  for (int k = 0; k < kXRoutes; k++)   // 10.16: the file's engine-channel routes are this engine's (it may come from another one)
    if (engs[e].xr[k].kind == XK_ENGINE) engs[e].xr[k].a = (unsigned char)e;
  finishOldPfx(x);
  finishOldSlots(x);
  setContext(keep);
  if (x.missing) setStatus(Str::fmt("%d sample%s not found", x.missing, x.missing == 1 ? "" : "s").c());
  return true;
}

// ---- parts: which lines belong to a pad / pattern, and where their index sits
static const char* const kPadKeys[] = {"pad ", "file ", "layer ", "lfile ", "chain l ", "chain p ", "fx l ", "fx p ", "padname ", "layername ", "lmark "};
static const char* const kPatKeys[] = {"pat ", "pname ", "row ", "lane ", "var ", "tlen ", "dur "};
// the index token of a part line: [*a, *b); -1 when the line isn't one
static int PartIndex(const char* c, bool pad, int* a, int* b) {
  const char* const* keys = pad ? kPadKeys : kPatKeys;
  int nk = pad ? 11 : 7;
  for (int k = 0; k < nk; k++) {
    size_t n = strlen(keys[k]);
    if (strncmp(c, keys[k], n)) continue;
    const char* q = c + n;
    if (*q < '0' || *q > '9') return -1;
    *a = (int)(q - c);
    int v = 0;
    while (*q >= '0' && *q <= '9') v = v * 10 + (*q++ - '0');
    *b = (int)(q - c);
    return v;
  }
  return -1;
}
static Str Reindex(const char* c, int a, int b, int to) {
  Str o;
  o.set(c, a);
  o += Str::fmt("%d", to).c();
  o += c + b;
  return o;
}

// 9.29: the global TransMod slots the routes of engine e (or just its pad) use, with the slots their Maths read
void Plugin::slotsUsed(int e, int pad, bool* used) {
  for (int k = 0; k < ModBank::kSlots; k++) used[k] = false;
  Engine& en = engs[Clamp(e, 0, kEngines - 1)];
  for (int q = 0; q < Engine::kPads; q++) {
    if (pad >= 0 && q != pad) continue;
    for (int l = 0; l < Pad::kLayers; l++)
      for (int r = 0; r < kModRoutes; r++) {
        const ModRoute& mr = en.pads[q].layerP(l).mod[r];
        if (mr.src >= MS_SLOT1 && mr.src < MS_SLOT1 + 16 && mr.depth != 0) used[mr.src - MS_SLOT1] = true;
      }
  }
  for (int r = 0; r < kXRoutes; r++) {
    const XRoute& x = en.xr[r];
    if (pad >= 0 && !((x.kind == XK_PAD || x.kind == XK_LAYER) && x.a == pad)) continue;
    if (x.src >= MS_SLOT1 && x.src < MS_SLOT1 + 16 && x.depth != 0) used[x.src - MS_SLOT1] = true;
    if (x.kind == XK_SLOT && x.a < ModBank::kSlots && x.depth != 0 && pad < 0) used[x.a] = true;
  }
  for (int pass = 0; pass < 4; pass++)
    for (int k = 0; k < ModBank::kSlots; k++)
      if (used[k] && modBank.s[k].type == MT_MATHS)
        for (int a = 1; a <= 2; a++) { int sv = (int)modBank.s[k].p[a]; if (sv >= 2 && sv < 18) used[sv - 2] = true; }
  for (int k = 0; k < ModBank::kSlots; k++) used[k] = used[k] && modBank.s[k].type != MT_NONE;
}

// 10.16: a pad's own TransMod routes (its layer / pad channels) travel in its pad file: the pad of an "xr2" line, -1 when it's not one
static int XrPad(const char* c) {
  int sv, kd, a, b, par;
  float d;
  if (strncmp(c, "xr2 ", 4) || sscanf(c + 4, "%d %d %d %d %d %f", &sv, &kd, &a, &b, &par, &d) != 6) return -1;
  return kd == XK_LAYER || kd == XK_PAD ? a : -1;
}
static Str XrRepad(const char* c, int to) {
  int sv, kd, a, b, par;
  float d;
  sscanf(c + 4, "%d %d %d %d %d %f", &sv, &kd, &a, &b, &par, &d);
  return Str::fmt("xr2 %d %d %d %d %d %g", sv, kd, to, b, par, d);
}

Str Plugin::savePart(int kind, int e, int idx) {
  Str all = save();
  static const char* tags[8] = {"", "", "", "", "pad", "pattern", "patterns", "mappings"};
  Str out(Str::fmt("HEIST 2 %d\npart %s\n", PLUG_VERSION, tags[Clamp(kind, 0, 7)]).c());
  char mark[16];
  sprintf(mark, "engine %d", e);
  bool in = false;
  const char* t = all.c();
  while (*t) {
    const char* eol = strchr(t, '\n');
    int len = eol ? (int)(eol - t) : (int)strlen(t);
    Str ln;
    ln.set(t, len);
    const char* c = ln.c();
    if (!strncmp(c, "engine ", 7)) in = !strcmp(c, mark);
    else if (!strcmp(c, "end")) in = false;
    else if (kind == PART_MAPS) {
      if (!in && (!strncmp(c, "map ", 4) || !strncmp(c, "midiout ", 8) || !strncmp(c, "lanecc ", 7) || !strncmp(c, "gmap ", 5))) { out += c; out += "\n"; }
    } else if (in) {
      int a = 0, b = 0;
      if (kind == PART_PAD) {
        if (PartIndex(c, true, &a, &b) == idx) { out += Reindex(c, a, b, 0).c(); out += "\n"; }
        else if (XrPad(c) == idx) { out += XrRepad(c, 0).c(); out += "\n"; }
      }
      else if (kind == PART_PATTERN) { if (PartIndex(c, false, &a, &b) == idx) { out += Reindex(c, a, b, 0).c(); out += "\n"; } }
      else if (kind == PART_PATBANK) {
        if (PartIndex(c, false, &a, &b) >= 0) { out += c; out += "\n"; }
      }
    }
    if (!eol) break;
    t = eol + 1;
  }
  if (kind == PART_PAD) {   // 9.29: the global TransMod slots this pad's routes use
    bool used[ModBank::kSlots];
    slotsUsed(e, idx, used);
    for (int k = 0; k < ModBank::kSlots; k++) if (used[k]) out += SlotLine(k, modBank.s[k]).c();
  }
  out += "end\n";
  return out;
}

bool Plugin::loadPart(int kind, int e, int idx, const char* text) {
  if (!StateHeader(text)) return false;
  if (kind == PART_PAD || kind == PART_PATTERN || kind == PART_PATBANK) {   // 9.31: locked things stay as they are
    int ee = Clamp(e, 0, kEngines - 1);
    if (kind == PART_PAD && engs[ee].pads[Clamp(idx, 0, Engine::kPads - 1)].p.dlock && !lockRestoring) {
      setStatus(Str::fmt("Pad %d is locked", Clamp(idx, 0, Engine::kPads - 1) + 1).c());
      return false;
    }
    if (kind == PART_PATTERN && seqs[ee].pats[Clamp(idx, 0, Sequencer::kPatterns - 1)].locked) {
      setStatus("The pattern is locked");
      return false;
    }
    if (!lockRestoring) {
      LockKeep* lk = keepLocks(ee, kind == PART_PAD, kind != PART_PAD, kind == PART_PAD ? Clamp(idx, 0, Engine::kPads - 1) : -1);
      if (kind == PART_PATTERN)   // (only the target pattern's locked tracks matter)
        for (int i = 0; i < Sequencer::kPatterns; i++) if (i != Clamp(idx, 0, Sequencer::kPatterns - 1) && lk->pat[i]) { delete lk->pat[i]; lk->pat[i] = nullptr; }
      lockRestoring = true;
      bool ok = loadPart(kind, e, idx, text);
      lockRestoring = false;
      restoreLocks(ee, lk);
      return ok;
    }
  }
  loadSerial++;   // 9.27: an undo step in the editor (was: a new history)
  static const char* tags[8] = {"", "", "", "", "pad", "pattern", "patterns", "mappings"};
  const char* tag = strstr(text, "\npart ");
  if (!tag || strncmp(tag + 6, tags[Clamp(kind, 0, 7)], strlen(tags[Clamp(kind, 0, 7)])) || (tag[6 + strlen(tags[kind])] != '\n' && tag[6 + strlen(tags[kind])] != '\r'))
    return false;
  e = Clamp(e, 0, kEngines - 1);
  Engine& d = engs[e];
  int ep = AtomicLoad(&engs[0].epoch);
  unsigned lockedL = 0;   // 10.16: the pad's locked layers keep their routes (restoreLocks brings back the rest of them)
  if (kind == PART_PAD) {
    idx = Clamp(idx, 0, Engine::kPads - 1);
    for (int l = 0; l < Pad::kLayers; l++) if (d.pads[idx].layerP(l).llock) lockedL |= 1u << l;
    for (int k = 0; k < kXRoutes; k++)   // 10.16: its own TransMod routes go with it (the file brings its own)
      if ((d.xr[k].kind == XK_LAYER && d.xr[k].a == idx && !(lockedL >> Clamp((int)d.xr[k].b, 0, 7) & 1)) ||
          (d.xr[k].kind == XK_PAD && d.xr[k].a == idx))
        d.xr[k] = XRoute();
    int note = d.pads[idx].p.note;
    d.clearPad(idx);
    d.pads[idx].p = PadParams();
    for (int l = 1; l < Pad::kLayers; l++) d.pads[idx].layerP(l) = PadParams();
    for (int l = 0; l < Pad::kLayers; l++)
      for (int k = 0; k < FxChain::kSlots; k++) FxSetType(d.pads[idx].layerFx(l).s[k], FX_NONE, sr, engs[0].fxGy, ep);
    for (int k = 0; k < FxChain::kSlots; k++) FxSetType(d.pads[idx].pfx.s[k], FX_NONE, sr, engs[0].fxGy, ep);
    d.pads[idx].p.note = note;
  } else if (kind == PART_PATTERN) {
    static Pattern blank;
    idx = Clamp(idx, 0, Sequencer::kPatterns - 1);
    seqs[e].pats[idx] = blank;
  } else if (kind == PART_PATBANK) {
    static Pattern blank;
    for (int i = 0; i < Sequencer::kPatterns; i++) seqs[e].pats[i] = blank;
  } else if (kind == PART_MAPS) nMaps = 0;
  int keep = cur;
  setContext(e);
  static LoadCtx x;
  x.v1 = false;
  x.ver = StateHeader(text);
  x.missing = 0;
  x.oldPfx.clear();
  x.engineOnly = true;
  x.remapPad = kind == PART_PAD ? idx : -1;
  memset(x.v1seen, 0, sizeof(x.v1seen));
  const char* line = text;
  while (*line) {
    const char* eol = strchr(line, '\n');
    int len = eol ? (int)(eol - line) : (int)strlen(line);
    Str ln;
    ln.set(line, len);
    if (len && ln.c()[len - 1] == '\r') ln.set(line, len - 1);
    const char* c = ln.c();
    int a = 0, b = 0;
    if (kind == PART_PAD) {
      if (!strncmp(c, "tmg ", 4) || !strncmp(c, "tmh ", 4) || !strncmp(c, "tmi ", 4)) loadLine(c, x);   // 9.29: its TransMod slots join the global ones (finishOldSlots)
      else if (XrPad(c) >= 0) {
        int sv, kd, a, b, par;
        float dd;
        sscanf(c + 4, "%d %d %d %d %d %f", &sv, &kd, &a, &b, &par, &dd);
        if (!(kd == XK_LAYER && (lockedL >> Clamp(b, 0, 7) & 1))) loadLine(XrRepad(c, idx).c(), x);   // (a locked layer's stay as they were)
      }
      else if (PartIndex(c, true, &a, &b) >= 0) { int note = d.pads[idx].p.note; loadLine(Reindex(c, a, b, idx).c(), x); if (!strncmp(c, "pad ", 4)) d.pads[idx].p.note = note; }
    }
    else if (kind == PART_PATTERN) { if (PartIndex(c, false, &a, &b) >= 0) loadLine(Reindex(c, a, b, idx).c(), x); }
    else if (kind == PART_PATBANK) { if (PartIndex(c, false, &a, &b) >= 0) loadLine(c, x); }   // 10.16 (as designed): the patterns only - the current pattern, Pattern power and swing stay
    else if (kind == PART_MAPS) { if (!strncmp(c, "map ", 4) || !strncmp(c, "midiout ", 8) || !strncmp(c, "lanecc ", 7) || !strncmp(c, "gmap ", 5)) loadLine(c, x); }
    if (!eol) break;
    line = eol + 1;
  }
  finishOldPfx(x);
  finishOldSlots(x);
  if (kind == PART_PAD) {   // 10.18: a pad doesn't link to itself (its file may have come from another pad)
    PadParams& pp = d.pads[idx].p;
    if (idx < 32) pp.linkLo &= ~(1u << idx); else pp.linkHi &= ~(1u << (idx - 32));
  }
  setContext(keep);
  if (x.missing) setStatus(Str::fmt("%d sample%s not found", x.missing, x.missing == 1 ? "" : "s").c());
  return true;
}

// 10.39: a note from the host on an engine whose graphs have
// CC values held plays as a pattern step with those graph values would - pitch, pan, filter, envelopes, sends, Pad FX,
// probability, and Shift (later) / Repeats (more hits in the step). Returns false when nothing is held (the plain path).
void Plugin::liveRelease(int e, int n, long long when) {
  int tok = liveOffKey[e][n];
  if (!tok) return;
  liveOffKey[e][n] = 0;
  if (nLiveHits < (int)(sizeof liveHits / sizeof liveHits[0])) {
    LiveHit& h = liveHits[nLiveHits++];
    h = LiveHit();
    h.at = when; h.e = e; h.pad = -1; h.key = tok;
    return;
  }
  for (int k = 0; k < nLiveHits; k++)   // (no room: a hit still to come lasts a step; one playing ends now)
    if (liveHits[k].pad >= 0 && liveHits[k].key == tok) liveHits[k].gate = Max(1, liveOffGate[e][n]);
  engs[e].noteOff(tok);
}
void Plugin::liveClear() {
  for (int k = 0; k < nLiveHits; k++)
    if (liveHits[k].pad < 0) engs[liveHits[k].e].noteOff(liveHits[k].key);   // (Shift-ed hits already playing end)
  for (int e = 0; e < kEngines; e++)
    for (int n = 0; n < 128; n++)
      if (liveOffKey[e][n]) engs[e].noteOff(liveOffKey[e][n]);
  memset(liveCC, -1, sizeof liveCC);
  memset(liveOffKey, 0, sizeof liveOffKey);
  nLiveHits = 0;
}

bool Plugin::liveNote(int e, int note, int vel, long long at, double spb) {
  bool any = false;
  const int nn = note & 127;
  if (liveOffKey[e][nn]) liveRelease(e, nn, at + liveOffDelay[e][nn]);   // (the same key again before its note-off)
  for (int l = LANE_PAN; l < LANE_COUNT && !any; l++) any = liveCC[e][l] >= 0 && laneCC[e][l] >= 0;
  if (!any) return false;
  Engine& en = engs[e];
  Pattern& P = livePat[e];
  HitMods* mods = liveMods;
  auto roll = [&](int prob) {
    if (prob >= 100) return true;
    liveRng ^= liveRng << 13; liveRng ^= liveRng >> 17; liveRng ^= liveRng << 5;
    return (int)(liveRng % 100) < prob;
  };
  const double stepS = Max(1.0, seqs[e].stepBeats() * spb);   // a step of the engine's current pattern, in samples
  if (!nLiveHits)   // old Pad FX values go (all of them when no queued hit still reads them; else each pad's own below)
    for (Pattern::PfxGraph& q : P.pfxg) q.lane = 0;
  for (int pad = 0; pad < Engine::kPads; pad++) {
    en.noteMods[pad] = nullptr;
    en.noteSkip[pad] = false;
    if (en.pads[pad].p.note != note) continue;
    if (nLiveHits) P.clearPfx(pad, -1);
    for (int l = LANE_PAN; l < LANE_COUNT; l++)
      P.set(l, pad, 0, liveCC[e][l] >= 0 && laneCC[e][l] >= 0 ? LaneFromCC(l, liveCC[e][l]) : kLanes[l].def);
    u32 vr = 0;
    mods[pad] = HitMods();
    FillHitMods(P, pad, 0, vr, mods[pad]);
    en.noteMods[pad] = &mods[pad];
    int shift = P.get(LANE_SHIFT, pad, 0), reps = Clamp(P.get(LANE_REPEAT, pad, 0), 1, 8), prob = P.get(LANE_PROB, pad, 0);
    int v = en.fullLevel ? en.fullVel : vel;
    if (shift > 0 || reps > 1) {   // later hits: queued (the first one too when Shift moves it)
      en.noteSkip[pad] = true;
      // the first hit plays under a key of its own whose note-off comes as late as the hit: with Shift alone it lasts as
      // the host's note does (a long event's own length); Repeats: each hit a repeat long (the sequencer's)
      if (!liveOffKey[e][nn]) { liveOffKey[e][nn] = liveTok; liveOffDelay[e][nn] = 0; liveTok = liveTok >= (1 << 30) ? kLiveTok0 : liveTok + 1; }
      int tok = liveOffKey[e][nn];
      liveOffDelay[e][nn] = Max(liveOffDelay[e][nn], (int)(Max(0, shift) / 100.0 * stepS));
      liveOffGate[e][nn] = (int)(stepS / reps);
      for (int j = 0; j < reps; j++) {
        if (!roll(prob) || nLiveHits >= (int)(sizeof liveHits / sizeof liveHits[0])) continue;
        LiveHit& h = liveHits[nLiveHits++];
        h.at = at + (long long)(Max(0, shift) / 100.0 * stepS + j * stepS / reps);
        h.e = e; h.pad = pad; h.vel = v; h.key = j == 0 ? tok : -1;
        h.gate = reps == 1 ? -1 : Max(1, (int)(stepS / reps));
        h.mods = mods[pad];
      }
    } else if (!roll(prob)) en.noteSkip[pad] = true;
  }
  en.noteOn(note, vel, 0);
  for (int pad = 0; pad < Engine::kPads; pad++) { en.noteMods[pad] = nullptr; en.noteSkip[pad] = false; }
  return true;
}

// ---- standard MIDI files
static void PutBE(Vec<u8>& o, unsigned v, int n) { for (int i = n - 1; i >= 0; i--) o.push((u8)(v >> (i * 8))); }
static void PutVar(Vec<u8>& o, unsigned v) {
  u8 b[5];
  int n = 0;
  b[n++] = v & 127;
  while (v >>= 7) b[n++] = (u8)(0x80 | (v & 127));
  while (n) o.push(b[--n]);
}
// 9.22: the CC of each graph in a .mid of this pattern: the one it was given, else (it has data) a free one - the usual
// controller for it where there is one (pan 10, cutoff 74 ...), then any CC that isn't bank select, data entry, (N)RPN
// or a channel mode message
void Plugin::midiCCMap(int e, int pat, int* ccOf) {
  e = Clamp(e, 0, kEngines - 1);
  const Pattern& P = seqs[e].pats[Clamp(pat, 0, Sequencer::kPatterns - 1)];
  bool used[128] = {};
  for (int l = 0; l < LANE_COUNT; l++) {
    ccOf[l] = l >= LANE_PAN && laneCC[e][l] >= 0 ? laneCC[e][l] : -1;
    if (ccOf[l] >= 0) used[ccOf[l]] = true;
  }
  auto hasData = [&](int l) {
    for (int r = 0; r < Pattern::kRows; r++)
      if (!P.rowEmpty(r) && !P.laneDefault(l, r)) return true;
    return false;
  };
  auto reserved = [](int cc) { return cc == 0 || cc == 32 || cc == 6 || cc == 38 || (cc >= 96 && cc <= 101) || cc >= 120 ||
                                      cc == 1 || cc == 7 || cc == 10 || cc == 11 || cc == 64; };   // (10.39: the free CCs handed out skip mod wheel, volume, pan, expression, sustain - Pan's own CC 10 is given first)
  for (int l = LANE_PAN; l < LANE_COUNT; l++) {
    if (!autoCC) break;   // 9.24: Preferences: only the graphs given a CC
    if (ccOf[l] >= 0 || !hasData(l)) continue;
    int cc = LaneCC(l);
    if (cc < 0 || used[cc])
      for (cc = 1; cc < 128 && (used[cc] || reserved(cc)); cc++) {}
    if (cc >= 128) continue;   // every CC taken: this graph isn't exported
    ccOf[l] = cc;
    used[cc] = true;
  }
}

void Plugin::patternToMidi(int e, int pat, Vec<u8>& out) {
  e = Clamp(e, 0, kEngines - 1);
  const Pattern& P = seqs[e].pats[Clamp(pat, 0, Sequencer::kPatterns - 1)];
  const int ppq = 96;
  double sb = StepBeats(P.res) / seqs[e].tmRatio();
  struct N { int tick, on, note, vel; };   // on: 0 note-off, 1 note-on, 2 CC (note = the controller)
  static const int kMaxEv = 65536;
  static N ev[kMaxEv];
  int ccOf[LANE_COUNT];
  midiCCMap(e, pat, ccOf);
  // 10.39: the CCs the export gave keep with the graphs,
  // so the .mid played back from the host shapes the notes as the pattern did
  for (int l = LANE_PAN; l < LANE_COUNT; l++)
    if (ccOf[l] >= 0 && laneCC[e][l] < 0) laneCC[e][l] = (signed char)ccOf[l];
  int n = 0, L = Clamp(P.length, 1, Pattern::kMaxSteps);
  // 9.24: tracks with their own length (polymeter) run until they all meet again, at most 16 bars
  long total = L;
  for (int r = 0; r < Pattern::kRows; r++)
    if (P.trackLen[r] && !P.rowEmpty(r)) {
      long a = total, b = P.tlen(r);
      while (b) { long t = a % b; a = b; b = t; }
      total = total / a * P.tlen(r);
      if (total > 100000) break;
    }
  long cap = Max(1L, (long)floor(16 * 4 / sb + 1e-9));
  if (total > L) total = Min(total, Max(cap, (long)L));   // (10.35: never shorter than the pattern itself)
  // 10.70: the engine's swing as it plays (Sequencer::collect) - the template's offset of the pattern step, times the
  // knob, in steps: what is heard is what is dragged (Swing at 0: on the grid, as before)
  const Sequencer& sq = seqs[e];
  const double swAmt = Clamp(sq.swingDepth, 0.f, 1.f) * sb;
  const int cycleEnd = (int)lround(total * sb * ppq);   // (the file's end - below)
  auto swungTick = [&](long g) { return (int)lround((g * sb + sq.swingT[(int)(g % L) & 15] * swAmt) * ppq); };
  for (long g = 0; g < total; g++)
    for (int r = 0; r < Pattern::kRows; r++) {
      int s = (int)(g % P.tlen(r));
      if (!P.vel[r][s] || n >= kMaxEv - 2 - LANE_COUNT) continue;
      int note = Clamp((int)engs[e].pads[r].p.note, 0, 127);
      double len = P.dur[r][s] ? P.dur[r][s] / 16.0 - 0.1 : 0.9;   // a long event keeps its length
      const double on = g * sb + sq.swingT[(int)(g % L) & 15] * swAmt;   // (in beats)
      int t0 = Max(0, (int)lround(on * ppq)), t1 = Max(t0 + 1, (int)lround((on + len * sb) * ppq));
      if (swAmt > 0) {   // (swung: a note ends before the pad's next one starts, and all of it inside the cycle - so a
                         //  looped clip stays as long as the pattern; with Swing at 0 the file is as before)
        for (long g2 = g + 1; g2 < total && g2 <= g + (long)ceil(len) + 1; g2++)
          if (P.vel[r][(int)(g2 % P.tlen(r))]) { t1 = Min(t1, swungTick(g2)); break; }
        t0 = Min(t0, cycleEnd - 1);
        t1 = Max(t0 + 1, Min(t1, cycleEnd));
      }
      for (int l = LANE_PAN; l < LANE_COUNT && n < kMaxEv - 2; l++)   // 9.22: the graphs as CCs, just before the note
        if (ccOf[l] >= 0) ev[n++] = {t0, 2, ccOf[l], LaneToCC(l, P.get(l, r, s))};
      ev[n++] = {t0, 1, note, P.vel[r][s]};
      ev[n++] = {t1, 0, note, 0};
    }
  // by time; at the same tick note-offs first (stable: each note stays right after its own CCs)
  static int order[kMaxEv], tmp[kMaxEv];
  for (int i = 0; i < n; i++) order[i] = i;
  auto less = [&](int a, int b) {
    if (ev[a].tick != ev[b].tick) return ev[a].tick < ev[b].tick;
    int ra = ev[a].on == 0 ? 0 : 1, rb = ev[b].on == 0 ? 0 : 1;
    if (ra != rb) return ra < rb;
    return a < b;
  };
  for (int w = 1; w < n; w *= 2)   // a merge sort (stable, n log n)
    for (int lo = 0; lo < n; lo += 2 * w) {
      int mid = Min(lo + w, n), hi = Min(lo + 2 * w, n), i = lo, j = mid, k = lo;
      while (i < mid && j < hi) tmp[k++] = less(order[j], order[i]) ? order[j++] : order[i++];
      while (i < mid) tmp[k++] = order[i++];
      while (j < hi) tmp[k++] = order[j++];
      for (int q = lo; q < hi; q++) order[q] = tmp[q];
    }
  static N sorted[kMaxEv];
  for (int i = 0; i < n; i++) sorted[i] = ev[order[i]];
  for (int i = 0; i < n; i++) ev[i] = sorted[i];
  Vec<u8> trk;
  PutVar(trk, 0); trk.push(0xFF); trk.push(0x03);   // track name
  char nm[48];
  if (P.name[0]) snprintf(nm, sizeof nm, "%s", P.name);
  else snprintf(nm, sizeof nm, "Pattern %d", Clamp(pat, 0, Sequencer::kPatterns - 1) + 1);
  PutVar(trk, (unsigned)strlen(nm));
  for (const char* c = nm; *c; c++) trk.push((u8)*c);
  {   // 9.22: which CC is which graph (a text event), so a .mid read back into Heist gets its graphs right
    Str map("HEIST-CC");
    for (int l = LANE_PAN; l < LANE_COUNT; l++)
      if (ccOf[l] >= 0) map += Str::fmt(" %d=%s", ccOf[l], kLanes[l].key).c();
    if (map.len > 8) {
      PutVar(trk, 0); trk.push(0xFF); trk.push(0x01);
      PutVar(trk, (unsigned)map.len);
      for (const char* c = map.c(); *c; c++) trk.push((u8)*c);
    }
  }
  unsigned us = (unsigned)lround(60000000.0 / Clamp(tempo, 20.0, 999.0));
  PutVar(trk, 0); trk.push(0xFF); trk.push(0x51); trk.push(3); PutBE(trk, us, 3);
  PutVar(trk, 0); trk.push(0xFF); trk.push(0x58); trk.push(4); trk.push(4); trk.push(2); trk.push(24); trk.push(8);
  int last = 0;
  for (int i = 0; i < n; i++) {
    PutVar(trk, (unsigned)(ev[i].tick - last));
    last = ev[i].tick;
    if (ev[i].on == 2) {
      trk.push((u8)(0xB0 | (e & 15)));
      trk.push((u8)ev[i].note);
      trk.push((u8)Clamp(ev[i].vel, 0, 127));
      continue;
    }
    trk.push((u8)((ev[i].on ? 0x90 : 0x80) | (e & 15)));
    trk.push((u8)ev[i].note);
    trk.push((u8)(ev[i].on ? Clamp(ev[i].vel, 1, 127) : 0));
  }
  int endTick = cycleEnd;   // 10.35: the whole cycle (polymeter), not only the pattern's own length
  PutVar(trk, (unsigned)Max(0, endTick - last)); trk.push(0xFF); trk.push(0x2F); trk.push(0);
  out.clear();
  const char* mthd = "MThd";
  for (int i = 0; i < 4; i++) out.push((u8)mthd[i]);
  PutBE(out, 6, 4); PutBE(out, 0, 2); PutBE(out, 1, 2); PutBE(out, ppq, 2);
  const char* mtrk = "MTrk";
  for (int i = 0; i < 4; i++) out.push((u8)mtrk[i]);
  PutBE(out, (unsigned)trk.n, 4);
  for (int i = 0; i < trk.n; i++) out.push(trk[i]);
}

// 10.41: the lowest and highest note a .mid plays (the same reading as midiToPattern's) - false: no notes / not a .mid
bool Plugin::MidiNoteSpan(const u8* d, int n, int& lo, int& hi) {
  lo = 128; hi = -1;
  if (!d || n < 14 || memcmp(d, "MThd", 4)) return false;
  auto be = [&](int at, int k) { unsigned v = 0; for (int i = 0; i < k; i++) v = (v << 8) | (at + i < n ? d[at + i] : 0); return v; };
  int hl = (int)be(4, 4), ntrk = (int)be(10, 2);
  int pos = 8 + hl;
  for (int t = 0; t < ntrk && pos + 8 <= n; t++) {
    if (memcmp(d + pos, "MTrk", 4)) break;
    int len = (int)be(pos + 4, 4);
    int q = pos + 8, end = Min(n, q + len);
    if (len < 0) break;
    int run = 0;
    while (q < end) {
      for (int k = 0; k < 4 && q < end; k++) { u8 b = d[q++]; if (!(b & 128)) break; }
      if (q >= end) break;
      int st = d[q];
      if (st == 0xFF || st == 0xF0 || st == 0xF7) {
        q += st == 0xFF ? 2 : 1;
        unsigned l = 0;
        for (int k = 0; k < 4 && q < end; k++) { u8 b = d[q++]; l = (l << 7) | (b & 127); if (!(b & 128)) break; }
        q += (int)Min(l, (unsigned)n);
        continue;
      }
      if (st & 0x80) { run = st; q++; }
      else st = run;
      if (!st) break;
      int ty = st & 0xF0, nd = (ty == 0xC0 || ty == 0xD0) ? 1 : 2;
      int d1 = q < end ? d[q] : 0, d2 = nd > 1 && q + 1 < end ? d[q + 1] : 0;
      q += nd;
      if (ty == 0x90 && d2 > 0) { lo = Min(lo, d1 & 127); hi = Max(hi, d1 & 127); }
    }
    pos = end;
  }
  return hi >= 0;
}

bool Plugin::midiToPattern(int e, int pat, const u8* d, int n, int rowBase, int noteLo) {
  if (n < 14 || memcmp(d, "MThd", 4)) return false;
  auto be = [&](int at, int k) { unsigned v = 0; for (int i = 0; i < k; i++) v = (v << 8) | (at + i < n ? d[at + i] : 0); return v; };
  int hl = (int)be(4, 4), ntrk = (int)be(10, 2), div = (int)be(12, 2);
  if (div & 0x8000) return false;   // SMPTE time isn't musical
  if (div <= 0) div = 96;
  e = Clamp(e, 0, kEngines - 1);
  pat = Clamp(pat, 0, Sequencer::kPatterns - 1);
  Pattern& P = seqs[e].pats[pat];
  static Pattern blank;
  int keepLen = P.length, keepRes = P.res;
  char keepName[sizeof P.name];
  memcpy(keepName, P.name, sizeof keepName);
  P = blank;
  P.length = keepLen; P.res = keepRes;
  memcpy(P.name, keepName, sizeof keepName);
  double sb = StepBeats(P.res) / seqs[e].tmRatio();
  // 10.70: a note goes to the step whose swung time (the engine's swing, as it plays and as the drag-out writes it) is
  // nearest - a dragged-out pattern dropped back comes back on its own steps; Swing at 0: the nearest step, as before
  const Sequencer& sq = seqs[e];
  const double swSteps = Clamp(sq.swingDepth, 0.f, 1.f);
  const int Lp = Clamp(P.length, 1, (int)Pattern::kMaxSteps);
  auto stepOf = [&](long tk) {
    const double x = tk / (double)div / sb;
    if (swSteps <= 0) return (int)lround(x);
    int best = (int)lround(x);
    double bd = 1e9;
    for (int s = (int)floor(x) - 2; s <= (int)floor(x) + 2; s++) {
      if (s < 0) continue;
      const double d = fabs(s + sq.swingT[(s % Lp) & 15] * swSteps - x);
      if (d < bd - 1e-9) { bd = d; best = s; }
    }
    return best;
  };
  int pos = 8 + hl, lastStep = -1, hitsIn = 0;
  // which graph a CC fills: the file's own Heist CC map if it has one, else the CCs given to graphs, else the usual ones
  int laneOfCC[128];
  for (int k = 0; k < 128; k++) laneOfCC[k] = -1;
  for (int l = LANE_COUNT - 1; l >= LANE_PAN; l--) if (LaneCC(l) >= 0) laneOfCC[LaneCC(l)] = l;
  for (int l = LANE_COUNT - 1; l >= LANE_PAN; l--) if (laneCC[e][l] >= 0) laneOfCC[(int)laneCC[e][l]] = l;
  for (int t = 0; t < ntrk && pos + 8 <= n; t++) {
    if (memcmp(d + pos, "MTrk", 4)) break;
    int len = (int)be(pos + 4, 4);
    int q = pos + 8, end = Min(n, q + len);
    long tick = 0;
    int run = 0;
    int ccVal[128];
    long ccTick[128];
    for (int k = 0; k < 128; k++) ccTick[k] = -1;
    while (q < end) {
      unsigned dt = 0;
      for (int k = 0; k < 4 && q < end; k++) { u8 b = d[q++]; dt = (dt << 7) | (b & 127); if (!(b & 128)) break; }
      tick += dt;
      if (q >= end) break;
      int st = d[q];
      if (st == 0xFF) {   // meta
        int mtype = q + 1 < end ? d[q + 1] : 0;
        q += 2;
        unsigned l = 0;
        for (int k = 0; k < 4 && q < end; k++) { u8 b = d[q++]; l = (l << 7) | (b & 127); if (!(b & 128)) break; }
        if (mtype == 0x01 && l > 8 && q + (int)l <= end && !memcmp(d + q, "HEIST-CC", 8)) {   // 9.22: Heist's own CC map
          Str txt;
          txt.set((const char*)d + q, (int)l);
          for (int k = 0; k < 128; k++) laneOfCC[k] = -1;
          for (const char* c = txt.c() + 8; *c;) {
            int cc = -1, used = 0;
            char key[16] = "";
            if (sscanf(c, " %d=%15[^ ]%n", &cc, key, &used) < 2 || used <= 0) break;
            for (int ln = LANE_PAN; ln < LANE_COUNT; ln++)
              if (cc >= 0 && cc < 128 && !strcmp(kLanes[ln].key, key)) laneOfCC[cc] = ln;
            c += used;
          }
        }
        q += (int)l;
        continue;
      }
      if (st == 0xF0 || st == 0xF7) {
        q++;
        unsigned l = 0;
        for (int k = 0; k < 4 && q < end; k++) { u8 b = d[q++]; l = (l << 7) | (b & 127); if (!(b & 128)) break; }
        q += (int)l;
        continue;
      }
      if (st & 0x80) { run = st; q++; }
      else st = run;
      if (!st) break;
      int ty = st & 0xF0, nd = (ty == 0xC0 || ty == 0xD0) ? 1 : 2;
      int d1 = q < end ? d[q] : 0, d2 = nd > 1 && q + 1 < end ? d[q + 1] : 0;
      q += nd;
      if (ty == 0xB0) { ccVal[d1 & 127] = d2; ccTick[d1 & 127] = tick; continue; }   // 9.21: graph CCs come before their note
      if (ty != 0x90 || d2 == 0) continue;
      int pad = -1;
      if (rowBase >= 0) { int r = rowBase + (d1 - noteLo); if (r >= 0 && r < Engine::kPads) pad = r; }   // 10.41: placed on the grid
      else
        for (int k = 0; k < Engine::kPads && pad < 0; k++)
          if (engs[e].pads[k].p.note == d1) pad = k;
      if (pad < 0) continue;
      int step = stepOf(tick);
      if (step < 0 || step >= Pattern::kMaxSteps) continue;
      P.vel[pad][step] = (u8)Max((int)P.vel[pad][step], d2);
      for (int cc = 0; cc < 128; cc++) {
        int l = laneOfCC[cc];
        if (l >= LANE_PAN && ccTick[cc] >= 0 && stepOf(ccTick[cc]) == step) P.set(l, pad, step, LaneFromCC(l, ccVal[cc]));
      }
      for (int k = 0; k < 128; k++) ccTick[k] = -1;   // they belonged to this note
      lastStep = Max(lastStep, step);
      hitsIn++;
    }
    pos = q > end ? end : end;
  }
  if (lastStep >= P.length) P.length = Min(Pattern::kMaxSteps, ((lastStep + 16) / 16) * 16);
  return hitsIn > 0 || ntrk > 0;
}

// an engine as text (kitOnly: just the pads), for .phengine / .phkit files
Str Plugin::saveEngineText(int e, bool kitOnly) {
  Str all = save();
  Str out(Str::fmt("HEIST 2 %d\n", PLUG_VERSION).c());
  // copy the block of engine e from the full project text
  const char* t = all.c();
  char mark[16];
  sprintf(mark, "engine %d", e);
  bool in = false;
  static const char* pattern[] = {"seq ", "pat ", "row ", "lane ", "var ", "pname ", "tmod ", "swt ", "tcol ", "tlen ", "dur "};
  while (*t) {
    const char* eol = strchr(t, '\n');
    int len = eol ? (int)(eol - t) : (int)strlen(t);
    Str ln;
    ln.set(t, len);
    if (!strncmp(ln.c(), "engine ", 7)) in = !strcmp(ln.c(), mark);
    else if (!strcmp(ln.c(), "end")) in = false;
    else if (in) {
      bool skip = false;
      if (kitOnly) for (const char* g : pattern) skip |= !strncmp(ln.c(), g, strlen(g));
      if (!skip) { out += ln.c(); out += "\n"; }
    }
    if (!eol) break;
    t = eol + 1;
  }
  if (!kitOnly) {   // 9.31: an engine file includes the engine effects (the engine channel's chain)
    {   // 10.16 (as designed): and its name, kit name and Global Mixer channel
      const GlobalChan& g = mix.ech[Clamp(e, 0, Mixer::kEngines - 1)];
      if (engName[e][0]) out += Str::fmt("ename2 %s\n", engName[e]).c();
      if (kitLabel[e][0]) out += Str::fmt("ekit %s\n", kitLabel[e]).c();
      out += Str::fmt("egm %.9g %.9g %.9g %d %d %g %g %g %g\n", g.level, g.pan, g.pitch, g.mute, g.solo, g.send[0], g.send[1], g.send[2], g.send[3]).c();
    }
    out += "echain 1\n";
    char m1[24], m2[24];
    snprintf(m1, sizeof m1, "chain e %d ", e);
    snprintf(m2, sizeof m2, "fx e %d ", e);
    for (const char* q = all.c(); *q;) {
      const char* eol = strchr(q, '\n');
      int len = eol ? (int)(eol - q) : (int)strlen(q);
      Str ln;
      ln.set(q, len);
      bool isC = !strncmp(ln.c(), m1, strlen(m1)), isF = !strncmp(ln.c(), m2, strlen(m2));
      if (isC || isF) out += Str::fmt("%s E 0 %s\n", isC ? "chain" : "fx", ln.c() + strlen(isC ? m1 : m2)).c();
      if (!eol) break;
      q = eol + 1;
    }
  }
  // 9.29: the global TransMod slots this engine's routes use (and the slots those Maths read) travel with it
  {
    bool used[ModBank::kSlots];
    slotsUsed(e, -1, used);
    for (int k = 0; k < ModBank::kSlots; k++) if (used[k]) out += SlotLine(k, modBank.s[k]).c();
  }
  out += "end\n";
  return out;
}

bool Plugin::loadPadFile(int pad, const char* path, int layer) {
  Str err;
  Sample* s = nullptr;
  if (shareLoaded)   // restoring a project: slices of one loop share a single copy of the file
    for (int i = 0; i < Engine::kPads && !s; i++)
      for (int l = 0; l < Pad::kLayers && !s; l++) {
        Sample* o = eng.pads[i].layerSample(l);
        if (o && o->path == path) s = o;
      }
  if (!s) s = LoadSampleFile(path, &err);
  bool wasEmpty = s && !eng.pads[pad].layerSample(layer) && eng.pads[pad].layerMissing(layer).empty();
  if (!s) {
    setStatus(Str::fmt("%s: %s", PathFileName(path), err.c()).c());
    return false;
  }
  eng.setLayerSample(pad, layer, s);
  eng.pads[pad].layerMissing(layer) = "";
  if (prefs.resetLayer && !shareLoaded && !fileRestore) {   // 9.27: Reset layer settings on load
    PadParams& lp = eng.pads[pad].layerP(layer);
    PadParams o = lp;
    lp = PadParams();
    if (layer == 0) PadKeepPadFields(lp, o);
    lp.llock = o.llock;
    wasEmpty = true;   // (and the new-sample defaults below)
  }
  if (wasEmpty && !shareLoaded && !fileRestore) {   // like classic: a sample loaded into an empty layer chokes itself and its envelope tracks the pitch
    PadParams& lp = eng.pads[pad].layerP(layer);
    lp.choke = CHOKE_SELF;
    lp.envTrack = 1;
  }
  return true;
}

// ---------------------------------------------------------------- audio
// 9.86 (as designed): with Loop on in Song mode, a position past the loop's end is back inside the loop (the loop
// plays over and over once play reaches its end). Within half a sample of a pass's end counts as the loop's start.
double Plugin::loopPos(double h, double spb) const {
  double la = song.loopA, lb = song.loopB, eps = 0.5 / Max(1.0, spb);
  if (!song.on || !loopSong || lb <= la || h < lb - eps) return h;
  double r = fmod(Max(0.0, h - lb), lb - la);
  if (lb - la - r < eps) r = 0;
  return la + r;
}
// the sample in this block where the song's loop comes round, if it does (so the block is played as two parts: each
// pass then plays the whole loop - its first beat too - and nothing past its end)
// 10.77: the host's loop: turned on or off, or moved, in the host - the song's loop does the same (the ruler shows it). The
//   first look only takes a loop that is on (a project's own loop stays while the host's is off)
void Plugin::followHostLoop(const VstTimeInfo* ti) {
  if (!ti) return;
  if (!(ti->flags & kVstCyclePosValid) || !(ti->cycleEndPos > ti->cycleStartPos + 1e-6)) {   // (no loop given: one turned off ends ours)
    if (hostCycOn == 1 && !(ti->flags & kVstTransportCycleActive)) { hostCycOn = 0; loopSong = false; AtomicAdd(&hostLoopSerial, 1); }
    return;
  }
  const int on = (ti->flags & kVstTransportCycleActive) ? 1 : 0;
  const double a = Max(0.0, ti->cycleStartPos), b = ti->cycleEndPos;
  if (b <= a + 1e-6) return;
  const bool moved = fabs(a - hostCycA) > 1e-6 || fabs(b - hostCycB) > 1e-6;
  if (hostCycOn < 0 ? on != 0 : (on != hostCycOn || (moved && on))) {   // (locators moved with the host's loop off: ours stays)
    song.loopA = a;
    song.loopB = b;
    loopSong = on != 0;
    AtomicAdd(&hostLoopSerial, 1);   // 10.79: the editor shows it on its next tick, not up to half a second later
  }
  hostCycOn = on;
  hostCycA = a;
  hostCycB = b;
}
int Plugin::loopSplitAt(int n, double* spbOut) {
  if (n < 2 || !song.on || !loopSong || song.loopB <= song.loopA || offlineClock || !hif) return 0;
  VstTimeInfo* ti = hif->time(kVstPpqPosValid | kVstTempoValid);
  double tmp = ti && (ti->flags & kVstTempoValid) && ti->tempo > 1 ? ti->tempo : 120.0;
  double spb = sr * 60.0 / tmp, eps = 0.5 / spb, la = song.loopA, lb = song.loopB, b0;
  *spbOut = spb;
  if (ti && (ti->flags & kVstTransportPlaying) && (ti->flags & kVstPpqPosValid)) {
    double raw = ti->ppqPos;
    if (lastRunning && hostRunning && fabs(raw - lastHostEnd) < 1e-3) raw = lastHostEnd;   // (as processBlock)
    if (hostLoopIsOurs() && (hostRender || raw >= lb - eps)) return 0;   // 10.77: the host's own loop, played straight on past its end (a render): as the host plays it
    b0 = loopPos(raw, spb);
  } else if (AtomicLoad(&internalPlay) && lastRunning && !hostRunning && !counting && jumpTo < 0) {
    b0 = internalBeat;
    if (b0 >= lb - eps && internalPrev < lb - eps) b0 = la + fmod(Max(0.0, b0 - lb), lb - la);   // (processBlock wraps it first)
  } else return 0;
  if (b0 >= lb - eps || b0 + n / spb <= lb + eps) return 0;
  int k = (int)ceil((lb - b0) * spb - 1e-6);
  return k > 0 && k < n ? k : 0;
}
// 9.97: the sample in this block where the pre-roll ends (the block is played as two parts, so the first beat comes on the
// count's beat to the sample - it came up to a whole block late)
int Plugin::countSplitAt(int n, double* spbOut) {
  if (n < 2 || !counting || !AtomicLoad(&internalPlay) || hostRunning || offlineClock) return 0;
  // (this block's tempo, as processBlock reads it - not the last block's)
  VstTimeInfo* ti = hif ? hif->time(kVstTempoValid) : nullptr;
  double tmp = ti && (ti->flags & kVstTempoValid) && ti->tempo > 1 ? ti->tempo : 120.0;
  double spb = sr * 60.0 / tmp;
  *spbOut = spb;
  int k = (int)ceil((countLen - countPos) * spb - 1e-6);
  return k > 0 && k < n ? k : 0;
}
void Plugin::process(float** in, float** out, int n) {
  if (hif && !offlineClock) followHostLoop(hif->time(kVstPpqPosValid));   // 10.77 (first: this block's split sees it)
  double spb = 0;
  int k = loopSplitAt(n, &spb);
  if (k <= 0) k = countSplitAt(n, &spb);
  hostSubBeats = 0;
  if (k <= 0) { processBlock(in, out, n); return; }
  // the MIDI events go to the part they fall in
  Ev* all = evsSplit;
  int na = nev;
  memcpy(all, evs, sizeof(Ev) * na);
  nev = 0;
  for (int i = 0; i < na; i++) if (all[i].delta < k) evs[nev++] = all[i];
  processBlock(in, out, k);
  nev = 0;
  for (int i = 0; i < na; i++) if (all[i].delta >= k) { evs[nev] = all[i]; evs[nev++].delta -= k; }
  float* in2[2];
  float* out2[64];
  for (int c = 0; c < 2; c++) in2[c] = in && in[c] ? in[c] + k : nullptr;
  for (int c = 0; c < 64; c++) out2[c] = c < fx.numOutputs && out[c] ? out[c] + k : nullptr;
  hostSubBeats = k / spb;   // (9.97: a split at the pre-roll's end too - the host starting in its second part)
  midiOutBase = k;
  processBlock(in ? in2 : nullptr, out2, n - k);
  midiOutBase = 0;
  hostSubBeats = 0;
}
void Plugin::processBlock(float** in, float** out, int n) {
  if (AtomicLoad(&liveResetReq)) { liveClear(); AtomicStore(&liveResetReq, 0); }
  const long long clkBlock = clockSamples;   // (10.39: the later hits of host notes count from here)
  clockSamples += n;
  for (int c = 0; c < 2; c++) {   // 9.30: the Sampler's External input (copied before anything writes the outputs)
    int m = Min(n, kSmpMax);
    if (in && in[c]) memcpy(smpIn[c], in[c], sizeof(float) * m);
    else memset(smpIn[c], 0, sizeof(float) * m);
  }
  if (AtomicLoad(&panicFx)) {   // 9.97: Panic - delays and reverbs stop ringing too ("stop all playing audio")
    AtomicStore(&panicFx, 0);
    forEachChain([&](FxChain& c) { for (int k = 0; k < FxChain::kSlots; k++) if (FxDsp* d = AtomicLoad(&c.s[k].dsp)) d->reset(); });
  }
  // denormals off for this thread (flush-to-zero + denormals-are-zero)
  unsigned csr = __builtin_ia32_stmxcsr();
  __builtin_ia32_ldmxcsr(csr | 0x8040);

  // ---- where are we in the song?
  VstTimeInfo* ti = hif && !offlineClock ? hif->time(kVstPpqPosValid | kVstTempoValid | kVstTimeSigValid) : nullptr;
  if (ti && (ti->flags & kVstTimeSigValid) && ti->timeSigNumerator > 0 && ti->timeSigDenominator > 0)
    barBeats = Clamp(ti->timeSigNumerator * 4.0 / ti->timeSigDenominator, 1.0, 32.0);   // the song ruler's bars
  double tmp = ti && (ti->flags & kVstTempoValid) && ti->tempo > 1 ? ti->tempo : offlineClock ? renderTempo : 120.0;
  double spb = sr * 60.0 / tmp;   // samples per beat
  bool hostPlay = ti && (ti->flags & kVstTransportPlaying) && (ti->flags & kVstPpqPosValid);
  bool internal = AtomicLoad(&internalPlay);
  bool running = false;
  double beat0 = 0;
  // 9.86 (as designed): the host just stopped - the song's play position stays where play stopped
  if (!hostPlay && hostRunning && !internal) songStartBeat = Max(0.0, lastEnd);
  // 9.97 (as designed, measured in a DAW): Play pressed while the DAW plays stops Heist's patterns (the DAW runs on);
  // pressed again, they follow the DAW again. The DAW stopping ends it (its next start plays)
  const bool hostOff = AtomicLoad(&hostPlayOff) != 0;
  if (!hostPlay && hostOff) AtomicStore(&hostPlayOff, 0);
  if (hostPlay && hostOff) {
    counting = false;
    if (internal) { AtomicStore(&internalPlay, false); internal = false; }
  } else if (hostPlay) {
    double raw = ti->ppqPos + hostSubBeats;
    // hosts round the position each block; continue exactly where the last block ended
    if (lastRunning && hostRunning && fabs(raw - lastHostEnd) < 1e-3) raw = lastHostEnd;
    lastHostEnd = raw + n / spb;
    // 9.86 (as designed): Loop on - the loop plays over and over with the host too (10.77: the host's own loop played
    //   straight on past its end - a render: as the host plays it)
    beat0 = hostLoopIsOurs() && (hostRender || raw >= song.loopB - 0.5 / spb) ? raw : loopPos(raw, spb);
    running = true;
    counting = false;
    if (internal) AtomicStore(&internalPlay, false);   // the host took over
  } else if (internal && !lastInternal && prefs.preRoll > 0 && (!prefs.preRollRecOnly || recOn)) {
    counting = true;   // 9.27: the pre-roll - the metronome counts in before the transport moves
    countPos = 0;
    countLen = prefs.preRoll * barBeats;
  }
  bool countBlk = false;   // 9.97: this block is (the end of) the pre-roll
  if (!internal) { counting = false; countedIn = false; }
  lastInternal = internal;
  for (int e = 0; e < kEngines; e++) engs[e].forceFall = prefs.fallThrough;
  if (hostPlay) {
  } else if (internal && counting) {
    countBlk = true;
    countPos += n / spb;
    if (countPos >= countLen - 1e-6) { counting = false; countedIn = true; }
  } else if (internal && !lastRunning && recOn && prefs.waitMidi && !countedIn && ![&] {
               for (int i = 0; i < nev; i++) if ((evs[i].st & 0xF0) == 0x90 && evs[i].d2 > 0) return true;
               return false;
             }()) {
    // 9.53 (as designed): Wait for MIDI input when recording - the transport holds until the first note
  } else if (internal) {
    if (!lastRunning || hostRunning) {   // play button just pressed (from the song's start marker; past the end: from the top)
      internalBeat = song.on ? Max(0.0, songStartBeat) : 0;
      if (song.on && !recOn && song.end() > 0 && internalBeat >= song.end() && !(loopSong && internalBeat < song.loopB)) internalBeat = 0;
      internalPrev = internalBeat;
    }
    // 9.21: Loop on: the ruler's loop region repeats (once play has reached it); Loop off: the song stops at its end
    double la = song.loopA, lb = song.loopB;
    if (song.on && loopSong && lb > la && internalBeat >= lb - 0.5 / spb && internalPrev < lb - 0.5 / spb)   // (9.86: to the sample)
      internalBeat = la + fmod(Max(0.0, internalBeat - lb), lb - la);
    double end = song.on ? song.end() : 0;
    // 10.19 (as designed): recording into the song, play runs on past the song's end - the parts being recorded
    //   are what makes it longer (the end used to stop the transport a block after Play, leaving a sliver of a part)
    if (end > 0 && internalBeat >= end && !recOn && !(loopSong && lb > la && internalBeat < lb)) {
      if (loopSong) internalBeat = fmod(internalBeat, end);
      else { AtomicStore(&internalPlay, false); internal = false; }   // 9.18: Loop off: the song stops at its end
    }
    double jt = jumpTo;
    if (jt >= 0) { jumpTo = -1; internalBeat = jt; }   // Return to start
    if (internal) {
      beat0 = internalBeat;
      internalPrev = internalBeat;
      internalBeat += n / spb;
      running = true;
    }
  }
  hostRunning = hostPlay;
  tempo = tmp;
  for (int e = 0; e < kEngines; e++) { seqs[e].tempo = tmp; seqs[e].hostRunning = hostPlay; engs[e].tempo = tmp; engs[e].fxTempo = tmp; }
  for (int e = 0; e < kEngines; e++) engs[e].repDefer = (padRepeat || rptMidi) && repeatSync && running;   // 9.70
  double beat1 = beat0 + n / spb;
  bool songRec = song.on && recOn && running;
  if (running && !lastRunning) {
    modBank.resetTransport();   // 9.29: Reset at transport start
    // 10.30: new Variance draws for this play (from the engine's own dice) - unless it resumes exactly where the last
    //   play stopped: then the draws stay, so a varied Shift / Repeats step at that point can't play twice or be lost
    if (fabs(beat0 - saltBeat) > 1e-3)   // (hosts round the position - the same allowance as above)
      for (int e = 0; e < kEngines; e++) {
        u32& r = seqs[e].rng;
        r ^= r << 13; r ^= r >> 17; r ^= r << 5;
        seqs[e].playSalt = r;
      }
  }
  if (running) saltBeat = beat1;
  SmpCtx sc;   // 9.30: what the Sampler's triggers need from this block
  sc.sr = sr; sc.spb = spb; sc.barBeats = barBeats; sc.running = running; sc.started = running && !lastRunning;
  sc.beat0 = running ? beat0 : 0;
  sc.curEngine = cur; sc.selPad = Clamp(selPad, 0, Engine::kPads - 1);
  for (int e = 0; e < kEngines; e++) {   // ... and Reset on Engine Pattern Change
    int cp = seqs[e].current;
    if (cp != bankPat[e] && bankPat[e] >= 0 && running) modBank.resetPattern(e);
    bankPat[e] = cp;
  }
  if (running && !lastRunning) {   // a playback pass starts: what every engine plays now
    for (int e = 0; e < kEngines; e++) {
      Sequencer& q = seqs[e];
      const Pattern& cp = q.pats[Clamp(q.current, 0, Sequencer::kPatterns - 1)];
      if (!song.on && cp.gated && !AtomicLoad(&gateKey[e])) q.held = false;   // 9.24: a Gated pattern doesn't play when the transport starts
      if (!song.on) q.origin = cp.restart ? beat0 : 0;   // 9.31: in phase with the bars (Restart: from its start)
    }
    pushTrig(TRIG_START, -1, beat0, songRec);
    for (int e = 0; e < kEngines; e++) { recLive[e] = false; pushTrig(TRIG_STATE, e, beat0, songRec); }
    for (int e = 0; e < kEngines; e++) runHead[e] = engs[e].recHead;   // 9.53: Retro looks no further back than this run
  } else if (!running && lastRunning) {
    pushTrig(TRIG_END, -1, lastEnd, false);
    liveClear();   // 10.39: held graph CCs and later hits end with the playback
    for (int e = 0; e < kEngines; e++) recLive[e] = false;
  }

  // ---- 9.23: MIDI channel 9 and 16 play the selected engine (16: except the scene notes 52 - 63)
  {
    int ce = Clamp(cur, 0, kEngines - 1);
    for (int i = 0; i < nev; i++) {
      Ev& ev = evs[i];
      int ch = ev.st & 0x0F, ty = ev.st & 0xF0;
      bool note = ty == 0x80 || ty == 0x90;
      if (ty == 0xB0 && ev.d1 != 1) continue;   // controllers keep their channel (mappings); the mod wheel follows
      if (ch == 8 || (ch == 15 && !(note && ev.d1 >= 52 && ev.d1 < 64))) ev.st = (u8)(ty | ce);
    }
  }
  // ---- 9.27: G#6 (104) holds Erase mode, F#6 (102) holds Rpt, on channels 1-9 (9 = the selected engine)
  for (int i = 0; i < nev; i++) {
    Ev& ev = evs[i];
    int ch = ev.st & 0x0F, ty = ev.st & 0xF0;
    if (ch >= kEngines || (ty != 0x90 && ty != 0x80) || (ev.d1 != 104 && ev.d1 != 102)) continue;
    bool on = ty == 0x90 && ev.d2 > 0;
    if (ev.d1 == 104) eraseMidi = on ? eraseMidi | 1u << ch : eraseMidi & ~(1u << ch);
    else rptMidi = Max(0, rptMidi + (on ? 1 : -1));
    ev.st = 0xFE;   // (used up)
  }
  // ---- scenes: all 96 on MIDI channel 11 (note = slot), slots 53 - 64 also on channel 16. A pending
  //      switch lands immediately, on the next beat or the next bar; Gated patterns play while the slot / note is held
  for (int i = 0; i < nev; i++) {
    Ev& ev = evs[i];
    int ch = ev.st & 0x0F, ty = ev.st & 0xF0;
    if (!((ch == 10 && ev.d1 < kScenes) || (ch == 15 && ev.d1 >= 52 && ev.d1 < 64))) continue;
    if (ty != 0x90 && ty != 0x80) continue;
    int sc = ev.d1;
    if (ty == 0x90 && ev.d2 > 0) {
      sceneKey = sc;
      if (!scenes[sc].used) { sceneSel = sc; continue; }   // (9.85: an empty slot's note selects it, as designed)
      double at = beat0 + Clamp(ev.delta, 0, n) / spb;
      if (scenes[sc].start == START_NEXT_BEAT) at = ceil(at - 1e-9);   // (9.85: the scene's own Start mode)
      else if (scenes[sc].start == START_NEXT_BAR) at = ceil(at / barBeats - 1e-9) * barBeats;
      sceneActive = sc;
      sceneAt = running ? at : -1;
      sceneWait = running ? Max(0.0, (at - beat0) * spb) : -1;
      if (!running) applyScene(sc, beat0);   // (9.85: selected when it starts, as designed)
    } else if (sceneKey == sc) {
      sceneKey = -1;
      releaseScene(sc, running ? beat0 + Clamp(ev.delta, 0, n) / spb : -1, songRec);
    }
  }
  int sp = AtomicLoad(&scenePending);
  if (sp >= 0) {
    AtomicStore(&scenePending, -1);
    sceneKey = sp;
    if (sp < kScenes && scenes[sp].used) {
      double at = beat0;
      if (running && scenes[sp].start == START_NEXT_BEAT) at = ceil(beat0 - 1e-9);
      else if (running && scenes[sp].start == START_NEXT_BAR) at = ceil(beat0 / barBeats - 1e-9) * barBeats;
      sceneActive = sp;
      sceneAt = running ? at : -1;
      sceneWait = running ? Max(0.0, (at - beat0) * spb) : -1;
      if (!running) applyScene(sp, beat0);
    }
  }
  // 9.85 (measured): a waiting scene starts when its time is up, whatever the transport did meanwhile -
  // stopped, it starts (and is selected) then; moved, it keeps its time rather than its beat
  if (sceneActive >= 0 && sceneWait >= 0) {
    if (running) sceneAt = beat0 + sceneWait / spb;
    else {
      sceneAt = -1;
      if (sceneWait < n) { applyScene(sceneActive, beat0); sceneActive = -1; sceneWait = -1; }
    }
  }
  if (AtomicLoad(&sceneUp)) {   // the slot was let go (mouse)
    AtomicStore(&sceneUp, false);
    if (sceneKey >= 0) releaseScene(sceneKey, running ? beat0 : -1, songRec);
    sceneKey = -1;
  }

  // ---- 9.30: the Sampler's MIDI trigger: the block's first note (Follow MIDI: the pad it plays)
  for (int i = 0; i < nev && sc.midiAt < 0; i++) {
    const Ev& ev = evs[i];
    int ch = ev.st & 0x0F, ty = ev.st & 0xF0;
    if (ev.st == 0xFE || ty != 0x90 || ev.d2 == 0 || ch == 10 || ch == 15) continue;   // (11 / 16: scenes)
    sc.midiAt = Clamp(ev.delta, 0, n);
    if (ch == 9) { sc.midiEngine = ev.d1 / 16 % kEngines; sc.midiPad = ev.d1 % 16; }
    else if (ch < kEngines) {
      sc.midiEngine = ch;
      for (int k = 0; k < Engine::kPads && sc.midiPad < 0; k++) if (engs[ch].pads[k].p.note == ev.d1) sc.midiPad = k;
    }
  }
  // ---- 9.27: Erase mode - the held pads' events go as the playhead passes them (before they are collected)
  if (running && (eraseGui || eraseMidi))
    for (int e = 0; e < kEngines; e++) {
      if (!((eraseMidi >> e & 1) || (eraseGui && e == cur))) continue;
      Sequencer& q = seqs[e];
      Pattern& P = q.pats[Clamp(q.current, 0, Sequencer::kPatterns - 1)];
      if (P.locked || song.on) continue;
      double sb = q.stepBeats();
      long g0 = (long)floor((beat0 - q.origin) / sb + 1e-9), g1 = (long)floor((beat1 - q.origin) / sb - 1e-9);
      for (int pd = 0; pd < Engine::kPads; pd++) {
        if (!engs[e].heldVel[pd] || P.trackLocked(pd)) continue;
        int tl = P.tlen(pd);
        for (long gi = g0; gi <= g1; gi++) {
          int st = (int)(((gi % tl) + tl) % tl);
          P.vel[pd][st] = 0;
          P.dur[pd][st] = 0;
        }
      }
    }
  // ---- sequencer hits, engine by engine; pattern notes (12-35 on the engine's MIDI channel), song clips and scene
  //      switches split the block so a change lands on the exact sample
  for (int e = 0; e < kEngines; e++) {
    Sequencer& q = seqs[e];
    SeqHit* hits_ = hits[e];
    int nh = 0;
    if (AtomicLoad(&q.restartReq)) { AtomicStore(&q.restartReq, false); if (running) q.origin = beat0; }
    // what happens inside this block: (offset, kind, value)
    struct Act { int at; int kind; int v; double beat; };
    Act acts[160];
    int na = 0;
    for (int i = 0; i < nev && na < 120; i++) {
      Ev& ev = evs[i];
      int type = ev.st & 0xF0;
      int pat = ev.d1 - Sequencer::kPatternNoteLow;
      if ((ev.st & 0x0F) != e || (type != 0x90 && type != 0x80) || pat < 0 || pat >= Sequencer::kPatterns) continue;
      bool on = type == 0x90 && ev.d2 > 0;
      acts[na++] = {Clamp(ev.delta, 0, n), on ? 0 : 1, pat, 0};
      AtomicStore(&gateKey[e], on);
    }
    if (running && !(song.on && !recLive[e]) && (q.current != logPat[e] || (int)q.power != logPow[e]))
      pushTrig(TRIG_SWITCH, e, beat0, songRec);   // the GUI picked another pattern / switched Pattern Power
    int kr = AtomicLoad(&keyReq[e]);   // a pattern key clicked while the song decides
    if (kr >= 0) { AtomicStore(&keyReq[e], -1); if (na < 150) acts[na++] = {0, 0, kr, 0}; }
    if (song.on && running && !recLive[e]) {
      // the song decides: the clip under the playhead, and every clip edge inside the block
      int ci = song.find(e, beat0);
      if (ci >= 0) { q.current = song.clips[ci].pattern; q.origin = song.clips[ci].start - song.clips[ci].phase; q.active = true; q.held = true; }
      else q.active = false;
      for (int k = 0; k < song.clips.n && na < 150; k++) {
        const SongClip& c = song.clips[k];
        if (c.engine != e) continue;
        if (c.start > beat0 + 1e-9 && c.start < beat1) acts[na++] = {(int)((c.start - beat0) * spb), 2, k, c.start};
        double ce2 = c.start + c.len;
        if (ce2 > beat0 + 1e-9 && ce2 < beat1) acts[na++] = {(int)((ce2 - beat0) * spb), 3, k, ce2};
      }
    } else q.active = true;
    if (sceneActive >= 0 && sceneAt >= 0 && sceneAt < beat1 && running)
      acts[na++] = {Clamp((int)((sceneAt - beat0) * spb), 0, n), 4, sceneActive, Max(sceneAt, beat0)};
    for (int i = 1; i < na; i++)   // by time; at the same sample an end comes before a start
      for (int j = i; j > 0 && (acts[j].at < acts[j - 1].at || (acts[j].at == acts[j - 1].at && acts[j].kind == 3 && acts[j - 1].kind == 2)); j--)
        Swap(acts[j], acts[j - 1]);
    int segStart = 0;
    double originAfter = 0;
    bool originAfterSet = false;
    for (int i = 0; i < na; i++) {
      Act& a2 = acts[i];
      int at = Clamp(a2.at, 0, n);
      if (a2.kind == 1 && !(a2.v == q.current && q.pats[a2.v].gated)) continue;
      if (running && at > segStart) nh += q.collect(beat0 + segStart / spb, at - segStart, spb, segStart, hits_ + nh, kMaxHits - nh);
      if (a2.kind == 0) {
        if (songRec) recLive[e] = true;   // recording the song: this lane now plays what is performed
        if (!song.on || !running || recLive[e]) {
          q.current = a2.v;
          q.held = true;
          if (q.pats[a2.v].restart) q.origin = beat0 + at / spb;   // Restart: the pattern starts from its beginning now
          else q.origin = 0;   // 9.31: otherwise in phase with the playing position (the bar grid)
          if (running) pushTrig(TRIG_SWITCH, e, beat0 + at / spb, songRec);
        }
      } else if (a2.kind == 1) {
        bool was = q.held;
        q.held = false;   // Gated: plays only while the note is held
        if (was && running && (!song.on || recLive[e])) pushTrig(TRIG_SWITCH, e, beat0 + at / spb, songRec);   // 9.31: the song records it stopping
      } else if (a2.kind == 2) {
        const SongClip& c = song.clips[a2.v];
        q.current = c.pattern; q.origin = c.start - c.phase; q.active = true; q.held = true;
      } else if (a2.kind == 3) {
        int nx = song.find(e, a2.beat);
        if (nx < 0) q.active = false;
      } else if (a2.kind == 4) {   // a scene starts: Restart patterns from their beginning, Gated ones only while held
        const Scene& sc = scenes[a2.v];
        q.current = Clamp((int)sc.pat[e], 0, Sequencer::kPatterns - 1);
        q.power = sc.power[e] != 0;
        q.held = !q.pats[q.current].gated || sceneKey == a2.v;
        q.origin = q.pats[q.current].restart ? a2.beat : 0;   // in phase with the bar grid unless Restart
        if (songRec) recLive[e] = true;
        // 10.19: due at the loop's end (Next Bar), it plays from the loop's start once play wraps there (the next block):
        //   the song records it there
        //   (a Restart pattern from its start there too)
        double tb = a2.beat;
        bool wrapped = false;
        const double eps = 0.5 / spb, lb = song.loopB, la = song.loopA;
        double keepOrigin = q.origin;
        if (song.on && loopSong && internal && !hostPlay && lb > la && beat0 < lb - eps && beat1 >= lb - eps && tb >= lb - eps) {
          const double wb = tb - lb > eps ? la + fmod(tb - lb, lb - la) : la;
          // (the rest of this block still plays before the wrap: the Restart origin moves once the block is done)
          if (q.pats[q.current].restart) { originAfter = wb; originAfterSet = true; }
          if (songRec) { tb = wb; wrapped = true; if (originAfterSet) q.origin = wb; }   // (Retro keeps the beat it landed on)
        }
        pushTrig(TRIG_SWITCH, e, tb, songRec, wrapped);
        q.origin = keepOrigin;
      }
      segStart = Max(segStart, at);
    }
    if (running && segStart < n) nh += q.collect(beat0 + segStart / spb, n - segStart, spb, segStart, hits_ + nh, kMaxHits - nh);
    nhits[e] = nh;
    if (song.on && running && !recLive[e]) { logPat[e] = q.current; logPow[e] = q.power; }   // the song's own switches
    if (originAfterSet) q.origin = originAfter;   // 10.19: a Restart pattern a scene started at the loop's end: from the loop's start
    if (running) q.updatePlayhead(beat0);
    else q.playStep = -1;
    q.lastRunning = running;
  }
  // ---- Pad Repeat: held pads (MIDI or mouse) play again every division - on the grid with Sync to next division,
  //      else counted from the press
  {
    static const double kDivs[14] = {4, 8 / 3.0, 2, 4 / 3.0, 1, 2 / 3.0, 0.5, 1 / 3.0, 0.25, 1 / 6.0, 0.125, 1 / 12.0, 0.0625, 1 / 24.0};
    double div = kDivs[Clamp(repeatDiv, 0, 13)];
    double clk0 = running ? beat0 : freeBeat, clk1 = clk0 + n / spb;
    bool reclock = running != repWasRunning;
    for (int e = 0; e < kEngines; e++) {
      Engine& en = engs[e];
      en.fullLevel = fullLevel;
      en.fullVel = Clamp((int)lroundf(fullLevelVel * 127.f), 1, 127);
      bool added = false;
      for (int pd = 0; pd < Engine::kPads; pd++) {
        if (!en.heldVel[pd]) continue;
        bool fresh = en.heldAt[pd] < 0;   // pressed during the last block
        // (9.70: a deferred first hit is placed from the last block's start, so a division that passed since the press
        //  still plays - at once)
        if (fresh && en.repDefer && !reclock) en.heldAt[pd] = Max(0.0, clk0 - n / spb);
        else if (fresh || reclock) en.heldAt[pd] = clk0;
        if (!padRepeat && !rptMidi) continue;   // 9.27: the Repeat button, or F#6 held
        double first = repeatSync ? (floor(en.heldAt[pd] / div + 1e-9) + 1) * div : en.heldAt[pd] + div;
        double t = first;
        if (t < clk0 && fresh && en.repDefer) t = clk0;
        else if (t < clk0) t += ceil((clk0 - t) / div - 1e-9) * div;
        for (; t < clk1 && nhits[e] < kMaxHits; t += div) {
          SeqHit& h = hits[e][nhits[e]++];
          h = SeqHit();
          h.offset = Clamp((int)((t - clk0) * spb), 0, n - 1);
          h.pad = pd;
          h.vel = fullLevel ? en.fullVel : en.heldVel[pd];
          h.gate = Max(1, (int)(div * spb * 0.9));
          h.rep = true;
          added = true;
        }
      }
      if (added)   // keep the block's hits in time order
        for (int i = 1; i < nhits[e]; i++)
          for (int j = i; j > 0 && hits[e][j].offset < hits[e][j - 1].offset; j--) Swap(hits[e][j], hits[e][j - 1]);
    }
    repWasRunning = running;
    freeBeat = running ? 0 : clk1;
  }
  if (sceneActive >= 0 && sceneAt >= 0 && sceneAt < beat1 && running) { sceneSel = sceneActive; sceneActive = -1; sceneAt = -1; sceneWait = -1; }
  else if (sceneActive >= 0 && sceneWait >= 0) sceneWait -= n;
  songBeat = running ? beat0 : -1;
  if (running) lastEnd = beat1;
  lastRunning = running;

  // ---- render in mixer-sized pieces, stopping at every MIDI event and sequencer hit
  int pos = 0, ev_i = 0;
  int hi[kEngines];
  for (int e = 0; e < kEngines; e++) {
    hi[e] = 0;
    engs[e].busPitch = Clamp(mix.ech[e].pitch + mix.ech[e].run.xm[XP_PITCH] * 24.f, -12.f, 12.f) + Clamp(mix.master.pitch, -12.f, 12.f);
  }
  for (int a = 0; a < kAuxes; a++) bus->auxPre[a] = mix.aux[a].pre;
  int chunk0 = 0;
  bus->clear();
  while (pos < n) {
    while (ev_i < nev && evs[ev_i].delta <= pos) {
      Ev& ev = evs[ev_i++];
      int type = ev.st & 0xF0, ch = ev.st & 0x0F;
      if (type == 0xB0 && (ev.d1 == 120 || ev.d1 == 123)) {
        for (int e = 0; e < kEngines; e++) engs[e].allNotesOff();
        liveClear();
        continue;
      }
      if (type == 0xB0) {   // 9.24: graph Learn / graphs recorded from a controller
        int gl = AtomicLoad(&graphLearn);
        if (gl >= 0) {
          int ge = gl / 8192, gp = gl / 128 % 64, gln = gl % 128;   // (10.15: lanes past 63)
          int k = graphMapOf(ge, gp, gln);
          if (k < 0 && nGmaps < kGraphMaps) k = nGmaps++;
          if (k >= 0) { gmaps[k] = GraphMap(); gmaps[k].e = ge; gmaps[k].pad = gp; gmaps[k].lane = gln; gmaps[k].ch = ch; gmaps[k].cc = ev.d1; }
          AtomicStore(&graphLearn, -1);
        }
        bool gHit = false;
        for (int k = 0; k < nGmaps; k++)
          if (gmaps[k].ch == ch && gmaps[k].cc == ev.d1) { gmaps[k].val = ev.d2; gmaps[k].fresh = true; gHit = true; }
        if (gHit) continue;
      }
      if (type == 0xB0) {   // MIDI Learn / mapped CCs
        int lt = AtomicLoad(&learnTarget);
        if (lt >= 0 && learnOn) {
          bindMap(lt, ch, ev.d1, -1);
          AtomicStore(&learnTarget, -1);
          // (9.53, as designed: the value that learns a control is applied straight away - a button's too)
        }
        bool mapped = false;
        for (int k = 0; k < nMaps; k++)
          if (maps[k].host < 0 && maps[k].ch == ch && maps[k].cc == ev.d1) {
            applyMap(maps[k], ev.d2);
            mapped = true;
            mapSent[k] = -2;   // no echo of what the controller itself sent (next block: the value it set)
            if (mapAuto) AtomicStore(&lastMapHit, k);
          }
        if (mapped && (ev.d1 != 1 || ch >= kEngines)) continue;
      }
      if (ch == 9 && (type == 0x90 || type == 0x80)) {   // 9.27: channel 10 = pads 1-16 of all 8 engines
        int e2 = ev.d1 / 16, pd = ev.d1 % 16, key = 512 + ev.d1;
        if (type == 0x90 && ev.d2 > 0) {
          int vel = engs[e2].fullLevel ? engs[e2].fullVel : ev.d2;
          engs[e2].triggerPad(pd, vel / 127.f, -1, nullptr, key);
          engs[e2].hold(pd, vel, key);
        } else engs[e2].noteOff(key);
        continue;
      }
      if (ch >= kEngines) continue;   // channel 11 = scenes, 9 and 16 were turned into the selected engine's above
      if (type == 0xB0) {   // 10.39: a graph's CC (given to it, or by a pattern's export): held for the engine's next notes
        bool lane = false;
        for (int l = LANE_PAN; l < LANE_COUNT; l++)
          if (laneCC[ch][l] == ev.d1) { liveCC[ch][l] = (signed char)Clamp((int)ev.d2, 0, 127); lane = true; }
        if (lane) continue;
      }
      if (ch == cur && (padMode == 1 || padMode == 2 || padMode == 3) && (type == 0x90 || type == 0x80)) {   // 9.27: pad modes
        Engine& en = engs[ch];
        int i = 0;
        while (i < Engine::kPads && en.pads[i].p.note != ev.d1) i++;
        if (i < Engine::kPads) {
          int sel = Clamp(selPad, 0, Engine::kPads - 1);
          if (type == 0x80 || ev.d2 == 0) { en.noteOff(ev.d1); continue; }
          if (padMode == 1) {   // Chromatic: the selected pad, a semitone per pad from it (up to +-48)
            HitMods hm;
            hm.pitch = (float)Clamp(i - sel, -48, 48);
            int vel = en.fullLevel ? en.fullVel : ev.d2;
            en.triggerPad(sel, vel / 127.f, -1, &hm, ev.d1);
            en.hold(sel, vel, ev.d1);
          } else if (padMode == 2) {   // Velocity: pads 1-16 play the selected pad softest to loudest
            int vel = 7 + 8 * (i % 16);
            en.triggerPad(sel, vel / 127.f, -1, nullptr, ev.d1);
            en.hold(sel, vel, ev.d1);
          } else {   // Engine M+S: pads 1-8 mute engines 1-8, pads 9-16 solo them
            int k = i % 16;
            if (k < 8) mix.ech[k].mute = !mix.ech[k].mute;
            else mix.ech[k - 8].solo = !mix.ech[k - 8].solo;
          }
          continue;
        }
      }
      // 9.29: Mod, Pch and Pres are global sources (every engine reads the last value, whatever its channel)
      if (type == 0xB0 && ev.d1 == 1) { gMidiMod = ev.d2 / 127.f; for (int q = 0; q < kEngines; q++) engs[q].midiMod = gMidiMod; continue; }
      if (type == 0xE0) { gMidiBend = Clamp(((ev.d2 << 7 | ev.d1) - 8192) / 8191.f, -1.f, 1.f); for (int q = 0; q < kEngines; q++) engs[q].midiBend = gMidiBend; continue; }
      if (type == 0xD0) { gMidiPres = ev.d1 / 127.f; for (int q = 0; q < kEngines; q++) engs[q].midiPres = gMidiPres; continue; }
      bool patNote = (type == 0x90 || type == 0x80) && ev.d1 >= Sequencer::kPatternNoteLow && ev.d1 < Sequencer::kPatternNoteLow + Sequencer::kPatterns;
      if (patNote) continue;   // handled above
      if (type == 0x90 && ev.d2 > 0 && liveNote(ch, ev.d1, ev.d2, clkBlock + pos, spb)) continue;   // (10.39: with held graph CCs)
      if ((type == 0x80 || (type == 0x90 && ev.d2 == 0)) && liveOffKey[ch][ev.d1 & 127])   // 10.39: a Shift-ed hit ends as late
        liveRelease(ch, ev.d1 & 127, clkBlock + pos + liveOffDelay[ch][ev.d1 & 127]);   // (the note's other pads: below)
      if (type == 0x90) engs[ch].noteOn(ev.d1, ev.d2, 0);
      else if (type == 0x80) engs[ch].noteOff(ev.d1);
    }
    for (int off = 0; off < 2; off++)   // 10.39: host notes' later hits (Shift / Repeats graphs) whose time has come - hits first,
      for (int k = 0; k < nLiveHits;) {   // then the note-offs (a note-off due with its hit ends it, not before it)
        LiveHit& h = liveHits[k];
        if (h.at <= clkBlock + pos && (h.pad < 0) == (off == 1)) {
          if (h.pad < 0) engs[h.e].noteOff(h.key);
          else engs[h.e].triggerPad(h.pad, h.vel / 127.f, h.gate, &h.mods, h.key);
          liveHits[k] = liveHits[--nLiveHits];
        } else k++;
      }
    int next = Min(n, chunk0 + kMixChunk);
    for (int k = 0; k < nLiveHits; k++) next = Min(next, Max(pos + 1, (int)Min((long long)n, liveHits[k].at - clkBlock)));
    for (int e = 0; e < kEngines; e++) {
      while (hi[e] < nhits[e] && hits[e][hi[e]].offset <= pos) {
        SeqHit& sh = hits[e][hi[e]++];
        if (sh.pad < 0) engs[e].patternRestart();
        else {
          if (sh.rep) engs[e].triggerPad(sh.pad, sh.vel / 127.f, sh.gate, nullptr, KEY_REPEAT);   // (recorded)
          else engs[e].triggerPad(sh.pad, sh.vel / 127.f, sh.gate, &sh.mods);
          if (midiOutCC && sh.step >= 0 && sh.pat >= 0) {   // 9.22: Send CC: the graphs given a MIDI CC go out with each hit
            const Pattern& P = seqs[e].pats[sh.pat];
            for (int l = LANE_PAN; l < LANE_COUNT; l++)
              if (laneCC[e][l] >= 0) midiOut(sh.offset, 0xB0 | e, laneCC[e][l], LaneToCC(l, P.get(l, sh.pad, sh.step)));
          }
          if (midiOutNote) {   // Send Note: the hit goes out on the engine's channel with the pad's note
            int note = Clamp((int)engs[e].pads[sh.pad].p.note, 0, 127);
            int len = sh.gate > 0 ? sh.gate : (int)(sr * 60.0 / tmp / 4);   // a 16th when the pad isn't gated
            for (int k = 0; k < nOutNotes; k++)   // the same note still sounding: end it first
              if (outNotes[k].ch == e && outNotes[k].note == note) { midiOut(sh.offset, 0x80 | e, note, 0); outNotes[k] = outNotes[--nOutNotes]; break; }
            midiOut(sh.offset, 0x90 | e, note, Clamp(sh.vel, 1, 127));
            if (nOutNotes < 256) outNotes[nOutNotes++] = {sh.offset + Max(1, len), (unsigned char)e, (unsigned char)note};
          }
        }
      }
      if (hi[e] < nhits[e]) next = Min(next, Max(pos + 1, hits[e][hi[e]].offset));
    }
    if (ev_i < nev) next = Min(next, Max(pos + 1, evs[ev_i].delta));
    next = Min(next, pos + kModBlock);   // 9.61: the modulators and the live knobs move every 32 samples at most (they were
                                         //       stepping every 256: audible zipper on fast LFOs, as modern DAWs never do)
    if (next <= pos) next = pos + 1;
    {   // 9.29: the global TransMod slots, once per piece (before the engines read them)
      for (int m = 0; m < 4; m++) modBank.extra[m] = engs[0].macro[m];
      modBank.extra[4] = gMidiMod; modBank.extra[5] = gMidiBend; modBank.extra[6] = gMidiPres;
      modBank.extra[7] = running ? 1.f : 0.f;
      modBank.run(next - pos, sr, tmp, running ? beat0 + pos / spb : -1);
      // 9.64: the slots' own knobs take TransMod from every engine's routes: cleared here, then each engine adds its own
      for (int k = 0; k < ModBank::kSlots; k++) memset(modBank.s[k].xm, 0, sizeof(modBank.s[k].xm));
    }
    bool engSolo = false;   // 9.53 (measured): a muted engine (or one silenced by another's solo) mutes
    for (int e = 0; e < kEngines; e++) engSolo |= mix.ech[e].solo != 0;   // everything it plays - direct outs, sends too
    for (int e = 0; e < kEngines; e++) {
      // 9.64: the engine / master Pitch (and its modulation) every piece - once per host buffer it was a staircase
      engs[e].busPitch = Clamp(mix.ech[e].pitch + mix.ech[e].run.xm[XP_PITCH] * 24.f, -12.f, 12.f) + Clamp(mix.master.pitch, -12.f, 12.f);
      engs[e].beatNow = running ? beat0 + pos / spb : -1;
      {   // 9.97: the last half step of the pre-roll while recording: a hit there is on the first step
        double cb = countBlk ? countPos - countLen - (n - pos) / spb : 1;
        engs[e].countBeat = recOn && !song.on && cb <= 0 && cb >= -0.5 * seqs[e].stepBeats() ? cb : 1;
      }
      engs[e].chanMuted = mix.ech[e].mute || (engSolo && !mix.ech[e].solo);
      engs[e].render(*bus, pos - chunk0, next - pos);
    }
    pos = next;
    if (pos == n || pos - chunk0 == kMixChunk) {   // a full piece: the Global Mixer and the outputs
      mix.process(*bus, pos - chunk0, out, fx.numOutputs, chunk0, tmp);
      chunk0 = pos;
      bus->clear();
    }
  }
  if (!AtomicLoad(&offline)) samplerBlock(out, n, sc);   // 9.30: the Sampler records (and monitors) the finished mix or the input
  // ---- MIDI out: note-offs that fall in this block, mapped controls that moved (Send CC), then hand it all to the host
  for (int k = 0; k < nOutNotes;) {
    if (outNotes[k].left < n) { midiOut(Max(0, outNotes[k].left), 0x80 | outNotes[k].ch, outNotes[k].note, 0); outNotes[k] = outNotes[--nOutNotes]; }
    else { outNotes[k].left -= n; k++; }
  }
  if (!midiOutNote && nOutNotes) { for (int k = 0; k < nOutNotes; k++) midiOut(0, 0x80 | outNotes[k].ch, outNotes[k].note, 0); nOutNotes = 0; }
  if (midiOutCC)
    for (int k = 0; k < nMaps; k++) {
      const MidiMap& m = maps[k];
      if (m.host >= 0) continue;
      float span = m.mx - m.mn, nv = mapNorm(m);
      float x = fabsf(span) < 1e-6f ? 0.f : (nv - m.mn) / span;
      int v = m.type != MAPTYPE_CONT ? (fabsf(nv - m.mx) < 1e-3f ? 127 : 0) : Clamp((int)lroundf(Clamp(x, 0.f, 1.f) * 127.f), 0, 127);
      if (mapSent[k] == -2) { mapSent[k] = v; continue; }   // the controller moved it: it already shows this
      if (v != mapSent[k]) { midiOut(n - 1, 0xB0 | m.ch, m.cc, v); mapSent[k] = v; }
    }
  if (nOut && hif && !offlineClock) {
    // events must be in time order
    for (int i = 1; i < nOut; i++)
      for (int j = i; j > 0 && ((VstMidiEvent*)outList.events[j])->deltaFrames < ((VstMidiEvent*)outList.events[j - 1])->deltaFrames; j--)
        Swap(outList.events[j], outList.events[j - 1]);
    outList.numEvents = nOut;
    outList.reserved = 0;
    hif->midiOut((VstEvents*)&outList);   // (VstEvents with room for more events, as before)
  }
  nOut = 0;
  if (running || AtomicLoad(&retroReq)) recordHits(running ? beat1 : lastEnd);
  if (running && recOn && !song.on) recordGraphs(beat0);
  else if (!countBlk) for (int e = 0; e < kEngines; e++) recRead[e] = engs[e].recHead;
  // metronome: a click on every beat, higher on the bar (9.27: or the chosen metronome's bar / beat sounds; its volume and
  // output from the Transport options; only while recording if asked; 9.57 (as designed): the pre-roll counts in silently
  // with the metronome off)
  bool countNow = countBlk;
  if (metronome && ((running && (!prefs.metroRecOnly || recOn)) || countNow) && fx.numOutputs >= 2) {
    int oc = prefs.metroOut > 0 ? 2 + 2 * (prefs.metroOut - 1) : 0;
    if (oc + 1 >= fx.numOutputs || !out[oc] || !out[oc + 1]) oc = 0;
    float vol = Clamp(prefs.metroVol, 0.f, 1.f) * 2.f;
    double cb0 = countNow ? countPos - n / spb : beat0;
    for (int i = 0; i < n; i++) {
      double b = cb0 + i / spb, bp = cb0 + (i - 1) / spb;
      if (i == 0 ? (b - floor(b)) < 1.0 / spb + 1e-9 : floor(b) != floor(bp)) {
        bool bar = fmod(floor(b + 1e-9), barBeats) < 0.5;
        clickT = 0;
        clickHz = metroSynth == 0 ? (bar ? 861 : 660) : bar ? 1500 : 1000;   // (9.53: the Click as designed - the bar higher, quieter)
        clickBar = bar;
        clickS = bar ? metroBar : metroBeat;
        clickPos = 0;
      }
      float v = 0;
      if (clickS && clickS->frames > 0) {
        if (clickPos < clickS->frames) {
          int k = (int)clickPos;
          v = 0.5f * (clickS->ch[0][k] + clickS->ch[1][k]) * vol;
          clickPos += clickS->rate / sr;
        }
      } else if (clickT < 0.08) {   // the built-in sounds (Preferences > Metronome): Click, Beep, Woodblock
        double w = 2 * 3.14159265358979 * clickHz * clickT;
        if (metroSynth == 1) v = (float)((sin(w * 0.6) > 0 ? 0.12 : -0.12) * (clickT < 0.06 ? 1.0 : 0.0) * Min(1.0, clickT * 2000)) * vol;
        else if (metroSynth == 2) v = (float)((sin(w * 1.7) * 0.6 + sin(w * 2.6) * 0.4) * exp(-clickT * 90) * 0.35) * vol;
        else if (clickT < 0.02) v = (float)(sin(w) * exp(-clickT * 120) * (clickBar ? 0.346 : 0.54) * Min(1.0, (0.02 - clickT) * 2000)) * vol;
        clickT += 1.0 / sr;
      }
      if (v != 0) { out[oc][i] += v; out[oc + 1][i] += v; }
    }
  }
  // 9.27: active sensing for hosts that put idle plug-ins to sleep
  if (prefs.sensing) {
    sensingT += n / sr;
    if (sensingT >= 0.3) { sensingT = 0; midiOut(0, 0xFE, 0, 0); }
  }
  audioCalls++;
  nev = 0;
  __builtin_ia32_ldmxcsr(csr);
}

// ---- 9.30: the Sampler's source: the input, the Master or a sub-output, after Input gain and Channels; the
//      Monitor input button sends it to the Master at the Thru level (9.53: -inf .. +6 dB, 0 dB = as it comes), never when resampling
//      the Master (feedback)
void Plugin::samplerBlock(float** out, int n, const SmpCtx& c) {
  SamplerRec& r = smp;
  for (int at = 0; at < n; at += kSmpMax) {
    int m = Min(n - at, kSmpMax);
    const float *sL = nullptr, *sR = nullptr;
    int src = r.source;
    if (src == SMP_SRC_EXT) { sL = smpIn[0]; sR = smpIn[1]; if (at) sL = sR = nullptr; }
    else {
      int oc = src == SMP_SRC_MASTER ? 0 : 2 + 2 * Clamp(src - SMP_SRC_SUB1, 0, kSmpSubOuts - 1);
      if (oc + 1 < fx.numOutputs && out[oc] && out[oc + 1]) { sL = out[oc] + at; sR = out[oc + 1] + at; }
    }
    float g = r.gainDb <= -95.f ? 0.f : DbToGain(Clamp(r.gainDb, -95.f, 12.0412f));   // (9.53: up to x4, as designed)
    int chs = r.channels;
    for (int i = 0; i < m; i++) {
      float l = sL ? sL[i] : 0.f, rr = sR ? sR[i] : 0.f;
      if (chs == SMP_CH_LEFT) rr = l;
      else if (chs == SMP_CH_RIGHT) l = rr;
      smpSrc[0][i] = l * g;
      smpSrc[1][i] = rr * g;
    }
    SmpCtx cc = c;
    if (at) { cc.started = false; cc.midiAt = c.midiAt >= at && c.midiAt < at + m ? c.midiAt - at : -1; }
    else if (c.midiAt >= m) cc.midiAt = -1;
    r.block(smpSrc[0], smpSrc[1], m, cc);
    if (r.monitor && src != SMP_SRC_MASTER && fx.numOutputs >= 2 && out[0] && out[1]) {
      float thru = r.thruDb <= -95.f ? 0.f : DbToGain(Clamp(r.thruDb, -95.f, 6.f));   // 9.53: Thru, its own control
      for (int i = 0; i < m; i++) { out[0][at + i] += smpSrc[0][i] * thru; out[1][at + i] += smpSrc[1][i] * thru; }
    }
  }
}

// 9.30: Single = the selected layer; Next Layer = the pad's next empty layer; Next Pad = the first layer of the
// next empty pad (from the selected one on); Next Layer and Pad = the next empty layer, moving on to the next pad when all
// 8 are full. Locked pads and layers are passed over (Load operations leave them alone)
bool Plugin::samplerTarget(int assign, int engine, int pad, int selLayer, int* outPad, int* outLayer) {
  Engine& e = engs[Clamp(engine, 0, kEngines - 1)];
  pad = Clamp(pad, 0, Engine::kPads - 1);
  auto empty = [&](int q, int l) { Pad& pd = e.pads[q]; return !pd.layerSample(l) && pd.layerMissing(l).empty() && !pd.layerP(l).llock; };
  auto firstEmpty = [&](int q) { if (e.pads[q].p.dlock) return -1; for (int l = 0; l < Pad::kLayers; l++) if (empty(q, l)) return l; return -1; };
  if (assign == SMP_AS_SINGLE) {
    int l = Clamp(selLayer, 0, Pad::kLayers - 1);
    if (e.pads[pad].p.dlock || e.pads[pad].layerP(l).llock) return false;
    *outPad = pad; *outLayer = l;
    return true;
  }
  if (assign == SMP_AS_NEXTLAYER) {
    int l = firstEmpty(pad);
    if (l < 0) return false;
    *outPad = pad; *outLayer = l;
    return true;
  }
  if (assign == SMP_AS_NEXTPAD) {
    for (int q = pad; q < Engine::kPads; q++)
      if (!e.pads[q].p.dlock && empty(q, 0)) { *outPad = q; *outLayer = 0; return true; }
    return false;
  }
  if (assign == SMP_AS_LAYERPAD) {
    for (int q = pad; q < Engine::kPads; q++) {
      int l = firstEmpty(q);
      if (l >= 0) { *outPad = q; *outLayer = l; return true; }
    }
    return false;
  }
  return false;
}

bool Plugin::loadPadFileTo(int engine, int pad, const char* path, int layer) {
  Engine* keepE = ce;
  Sequencer* keepS = cs;
  setContext(engine);
  bool ok = loadPadFile(pad, path, layer);
  ce = keepE;
  cs = keepS;
  return ok;
}

// ---- 9.27: audio export - patterns or the song, mixed offline (faster than real time) on the caller's
//      thread while the host's process calls get silence. Playback stops; the engines' sound and effects start clean.
// 10.74: an export's clean start (the host's process calls stopped, what it changes kept, voices off, the effects forgetting
// their tails) and its way back (stopped) - renderOffline's, shared with renderShot
static bool HoldHost(Plugin* p) {   // stop the host's process calls and wait for one in flight (false: still in it after 2 s)
  AtomicStore(&p->offline, 1);
  __atomic_thread_fence(__ATOMIC_SEQ_CST);   // (10.27: seen before inProcess is read - pairs with the CLAP block's own fence)
  for (int i = 0; i < 400 && AtomicLoad(&p->inProcess); i++) SleepMs(5);
  if (AtomicLoad(&p->inProcess)) { AtomicStore(&p->offline, 0); return false; }   // 10.74: not now
  return true;
}
static void ReleaseHost(Plugin* p) {   // the host's moves that waited go in, its blocks play again
  // (the host's block is kept out while offline is set; one that parks a move after this gets it applied by its next block)
  if (__atomic_exchange_n(&p->parked, 0, __ATOMIC_ACQ_REL))
    for (int i = 0; i < PARAM_TOTAL; i++) if (__atomic_exchange_n(&p->parkOn[i], (u8)0, __ATOMIC_ACQ_REL)) p->setParam(i, p->parkPar[i]);
  AtomicStore(&p->offline, 0);
}
bool Plugin::batchBegin() {
  if (!HoldHost(this)) return false;
  offlineBatch = 1;
  return true;
}
void Plugin::batchEnd() {
  if (!offlineBatch) return;
  offlineBatch = 0;
  ReleaseHost(this);
}
bool Plugin::offlineBegin(OfflineKeep& k, double tempo) {
  static_assert(kEngines == 8, "OfflineKeep holds 8 engines");
  if (!offlineBatch && !HoldHost(this)) return false;   // (in a batch the host is held already)
  // keep what the export changes (10.30: an export draws its own Variance; the play it interrupted keeps its draws)
  for (int e = 0; e < kEngines; e++) {
    const Sequencer& q = seqs[e];
    k.current[e] = q.current; k.power[e] = q.power; k.held[e] = q.held; k.active[e] = q.active; k.origin[e] = q.origin;
    k.salt[e] = q.playSalt;
    k.dice[e] = q.rng;   // 10.74: the Probability dice - the play after the export rolls as it would have
  }
  k.saltBeat = saltBeat;
  k.song = song.on; k.loopSong = loopSong; k.rec = recOn; k.metro = metronome; k.start = songStartBeat;
  k.mods = modBank;
  nev = 0;
  // a clean start: voices fade out, the effects forget their tails
  for (int e = 0; e < kEngines; e++) engs[e].allNotesOff();
  // 10.75: as a stop - no later hits queued from a host note, no pad held for Pad Repeat (the host's note events don't
  // reach Heist while it exports: a note-off then would be lost and the pad repeat on into the files and after)
  liveClear();
  for (int e = 0; e < kEngines; e++) memset(engs[e].heldVel, 0, sizeof engs[e].heldVel);
  rptMidi = 0;
  eraseMidi = 0;   // (G#6: Erase held - its release would be lost too)
  // a scene waiting for its beat / bar (or just picked) lands after the export, not inside it
  k.sceneActive = sceneActive; k.sceneAt = sceneAt; k.sceneWait = sceneWait;
  k.scenePending = __atomic_exchange_n(&scenePending, -1, __ATOMIC_ACQ_REL);
  k.sceneUp = __atomic_exchange_n(&sceneUp, false, __ATOMIC_ACQ_REL);   // (and its slot let go: with it, in order)
  sceneActive = -1; sceneAt = sceneWait = -1;
  sceneKey = -1;   // (a scene key held from the host: as a pattern key)
  memset(offSilent, 0, sizeof offSilent);
  float* outs[64];
  float* ins[2] = {offSilent[0], offSilent[1]};
  for (int i = 0; i < 64; i++) outs[i] = offScratch[i];
  internalPlay = false;
  offlineClock = true;
  renderTempo = tempo;
  for (int i = 0; i < (int)(sr * 0.05 / 512) + 2; i++) process(ins, outs, 512);
  for (int e = 0; e < kEngines; e++) { engs[e].allNotesOff(); memset(engs[e].heldVel, 0, sizeof engs[e].heldVel); }   // (a pad press the GUI
  liveClear();                                                                                                        //  queued just before: played in the settling)
  freshRuns();
  modBank.freshRun();   // 10.75: free LFOs, the Mini Sequencer ... from their start (after the settling) - the same export gives the same file
  return true;
}
void Plugin::offlineEnd(const OfflineKeep& k) {
  float* outs[64];
  float* ins[2] = {offSilent[0], offSilent[1]};
  for (int i = 0; i < 64; i++) outs[i] = offScratch[i];
  // back as it was (stopped)
  internalPlay = false;
  for (int e = 0; e < kEngines; e++) engs[e].allNotesOff();
  for (int i = 0; i < 4; i++) process(ins, outs, 512);
  forEachChain([&](FxChain& c) { for (int j = 0; j < FxChain::kSlots; j++) if (FxDsp* d = AtomicLoad(&c.s[j].dsp)) d->reset(); });   // 10.35: the export's tail doesn't ring on in the host
  offlineClock = false;
  for (int e = 0; e < kEngines; e++) {
    Sequencer& q = seqs[e];
    q.current = k.current[e]; q.power = k.power[e]; q.held = k.held[e]; q.active = k.active[e]; q.origin = k.origin[e];
    q.playStep = -1;
    // 10.75: as after a stop - no pattern key held (the host's note-off for it, while exporting, never came: a Gated
    // pattern would play on with no key down)
    gateKey[e] = false;
    if (q.current >= 0 && q.current < Sequencer::kPatterns && q.pats[q.current].gated) q.held = false;
    q.playSalt = k.salt[e];
    q.rng = k.dice[e];
    q.exEnd = 0; q.exStart = false;
  }
  saltBeat = k.saltBeat;
  sceneActive = k.sceneActive; sceneAt = k.sceneAt; sceneWait = k.sceneWait;   // 10.75: (a waiting scene lands now)
  if (k.scenePending >= 0) { int none = -1; __atomic_compare_exchange_n(&scenePending, &none, k.scenePending, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE); }
  if (k.sceneUp) AtomicStore(&sceneUp, true);
  modBank = k.mods;   // 10.75: (as they were - the export changed no setting)
  song.on = k.song; loopSong = k.loopSong; recOn = k.rec; metronome = k.metro; songStartBeat = k.start;   // (the export stops playback)
  lastRunning = hostRunning = false;
  nev = 0;
  if (!offlineBatch) ReleaseHost(this);   // 10.75: (in a batch: when it ends)
}

bool Plugin::renderOffline(const RenderReq& rq, RenderOut& ro) {
  ro = RenderOut();
  // which output pairs to keep: 0 = Master, k = sub-output k
  bool want[32] = {};
  if (rq.files == 0) want[0] = true;
  else if (rq.files == 1) want[Clamp(rq.single, 0, 31)] = true;   // (10.56: 0 = Master, as designed list)
  else {
    want[0] = true;
    auto mark = [&](int o) { if (o >= OUT_SUB1 && o < OUT_SUB1 + 31) want[o - OUT_SUB1 + 1] = true; };
    for (int e = 0; e < kEngines; e++) {
      // 10.35: only the engines this export plays, only pads with a sound (no silent files)
      if (rq.source == 1 && e != Clamp(rq.engine, 0, kEngines - 1)) continue;
      if (rq.source == 0 && !seqs[e].power) continue;
      mark(mix.ech[e].out);
      for (int pd = 0; pd < Engine::kPads; pd++) {
        bool any = false;
        for (int l = 0; l < Pad::kLayers; l++) if (engs[e].pads[pd].layerSample(l)) { any = true; mark(engs[e].pads[pd].layerP(l).lout); }
        if (any) mark(engs[e].pads[pd].p.padOut);
      }
    }
    for (int a = 0; a < kAuxes; a++) mark(mix.aux[a].out);
  }
  // the length: the pattern(s) or the song, in beats
  double tmp = tempo > 1 ? tempo : 120.0, spb = sr * 60.0 / tmp;
  double beats = 0;
  int e0 = Clamp(rq.engine, 0, kEngines - 1);
  if (rq.source == 2) beats = song.end();
  else
    for (int e = 0; e < kEngines; e++) {
      if (rq.source == 1 && e != e0) continue;
      const Sequencer& q = seqs[e];
      if (!q.power && rq.source == 0) continue;
      int pat = rq.source == 1 && rq.pattern >= 0 ? rq.pattern : q.current;
      const Pattern& P = q.pats[Clamp(pat, 0, Sequencer::kPatterns - 1)];
      // 10.35: tracks with their own length run until they all meet again, at most 16 bars - as the MIDI export
      long L = Clamp(P.length, 1, Pattern::kMaxSteps), total = L;
      for (int r = 0; r < Pattern::kRows; r++)
        if (P.tlen(r) != L && P.tlen(r) > 0 && !P.rowEmpty(r)) {   // (empty tracks don't count, as the MIDI export)
          long a = total, b2 = P.tlen(r);
          while (b2) { long t = a % b2; a = b2; b2 = t; }
          total = total / a * P.tlen(r);
          if (total > 100000) break;
        }
      long cap = Max(1L, (long)floor(16 * 4 * q.tmRatio() / StepBeats(P.res) + 1e-9));   // (16 bars of real time, as the MIDI export)
      if (total > L) total = Min(total, Max(cap, L));
      beats = Max(beats, total * StepBeats(P.res) / q.tmRatio());
    }
  if (beats <= 0) { ro.why = 1; return false; }
  int passes = rq.source != 2 && rq.loop ? 2 : 1;
  // 10.74: the passes' length as one (rounded once) - and the sequencer stops at it (Sequencer::exEnd), so a bar that isn't a
  //   whole number of frames can't let the next pass's first hit in (it played on the last frame, then rang through the tail)
  long playFrames = Max(1L, lround(beats * passes * spb));
  long tailFrames = (long)(Clamp(rq.tail, 0.0, 60.0) * sr);
  long total = playFrames + tailFrames;
  int nWant = 0;
  for (int k = 0; k < 32; k++) nWant += want[k] ? 1 : 0;
  // 30 minutes at most; 10.74: and no more than 1.5 GB of buffers for all the files together (as allocated: a power of two each)
  if (total > (long)(sr * 60 * 30)) { ro.why = 2; return false; }
  double alloc = 8;
  while (alloc < (double)total) alloc *= 2;
  if (alloc * 4.0 * 2 * Max(1, nWant) > 1.5e9) { ro.why = 3; return false; }
  for (int k = 0; k < 32; k++)
    if (want[k]) {
      if (!ro.ch[2 * k].reserve((int)total) || !ro.ch[2 * k + 1].reserve((int)total)) { ro = RenderOut(); ro.why = 3; return false; }
    }
  OfflineKeep keep;
  if (!offlineBegin(keep, tmp)) { ro = RenderOut(); ro.why = 4; return false; }
  float* outs[64];
  float* ins[2] = {offSilent[0], offSilent[1]};
  float (*scratch)[512] = offScratch;
  for (int k = 0; k < 64; k++) outs[k] = scratch[k];
  // play
  recOn = false;
  metronome = false;
  song.on = rq.source == 2;
  loopSong = false;
  songStartBeat = 0;
  for (int e = 0; e < kEngines; e++) {
    Sequencer& q = seqs[e];
    if (rq.source == 1) { q.power = e == e0; if (e == e0 && rq.pattern >= 0) q.current = Clamp(rq.pattern, 0, Sequencer::kPatterns - 1); }
    q.origin = 0;
    q.held = q.active = true;
    gateKey[e] = true;   // (Gated patterns play)
    if (rq.source != 2) { q.exEnd = beats * passes; q.exStart = true; }   // 10.74 (a pattern export: see Sequencer::exEnd)
  }
  lastRunning = hostRunning = false;
  liveClear();
  lastInternal = true;   // (no pre-roll)
  counting = false;
  internalPlay = true;
  ro.wanted = 0;
  for (int k = 0; k < 32; k++) if (want[k]) ro.wanted |= 1u << k;
  long pos = 0;
  bool stopped = false;
  while (pos < total) {
    if (rq.tick && (pos & 65535) < 512 && rq.tick(rq.tickCtx, (float)pos / total)) { stopped = true; break; }   // 10.75: Esc
    int n = (int)Min((long)512, total - pos);
    if (pos < playFrames && pos + n > playFrames) n = (int)(playFrames - pos);   // stop exactly at the pattern's end
    if (pos >= playFrames && rq.source != 2) internalPlay = false;   // the tail: the sequencer stops, the sound rings on
    for (int k = 0; k < 64; k++) memset(scratch[k], 0, sizeof(float) * n);
    process(ins, outs, n);
    for (int k = 0; k < 32; k++)
      if (want[k])
        for (int c = 0; c < 2; c++) {
          Vec<float>& v = ro.ch[2 * k + c];
          memcpy(v.d + v.n, scratch[2 * k + c], sizeof(float) * n);   // (reserved above)
          v.n += n;
        }
    pos += n;
  }
  ro.frames = (int)total;
  ro.playFrames = (int)playFrames;
  ro.rate = (int)lround(sr);
  offlineEnd(keep);
  if (stopped) { ro = RenderOut(); ro.why = 5; return false; }
  return true;
}

// 10.74: one hit of a pad, alone (the one-shot export); 10.75: the whole of its sound, normalized and
// cropped here. Every output summed, so the pad is heard wherever it is routed. While it renders: no pad, engine or master
// is muted or soloed away (layer mutes stay - they shape the sound); without fx the pad's and its layers' effect chains are
// off; without sends the auxes are silent (but an aux the pad is routed into, and where that aux goes). Round robin, the
// engine's random draws, the modulators and the pad's last graph values are put back: each shot plays the same.
// - A Loop pad is held for its sound's length (pitch, Time-stretch); a Gate pad until its sound ends (60 s at most).
// - The sound is followed while the engine has a voice playing, or until 4.5 s pass with nothing of it heard (a delay's
//   echoes can be 4 s apart); "heard": -96 dB below the loudest of it so far, or -96 dB - whichever is lower (so the file is
//   right whether it is normalized or not). 2 minutes at most.
// - A device that sounds on its own (Bloom's tape hiss): the same render is made first without the hit, and the hit's own
//   sound is what differs from it (the renders are the same sample for sample but for the hit).
// - Normalization: rq.norm 1 if clipping, 2 always, 3 always (the clip question's Normalize); 0 none (*peak: the peak, so
//   the caller can ask). AutoCrop (rq.crop): the file ends where the sound is below -96 dB in the file; else that + Tail.
int Plugin::renderShot(const ShotReq& rq, Vec<float>& L, Vec<float>& R, int* rate, float* peak) {
  L.clear(); R.clear();
  if (peak) *peak = 0;
  const int e = Clamp(rq.engine, 0, kEngines - 1), pad = Clamp(rq.pad, 0, Engine::kPads - 1);
  Engine& en = engs[e];
  Pad& pd = en.pads[pad];
  double tmp = tempo > 1 ? tempo : 120.0;
  // the sound's own length: its longest layer at its pitch / its Time-stretch (as the engine plays it) - the pad and
  // the pads linked to it (they play along). (How long a Loop pad is held is set per voice after the hit - see holdLoops)
  double natural = 0;
  auto inShot = [&](int j) { return j == pad || ((pd.p.linkLo || pd.p.linkHi) && pd.linked(j)); };
  for (int j = 0; j < Engine::kPads; j++) {
    if (!inShot(j)) continue;
    Pad& qd = en.pads[j];
    const double busJ = Clamp(mix.ech[e].pitch, -12.f, 12.f) + Clamp(mix.master.pitch, -12.f, 12.f) + Clamp(qd.p.padPitch, -12.f, 12.f);
    for (int l = 0; l < Pad::kLayers; l++)
      if (Sample* s = qd.layerSample(l)) {
        const PadParams& lp = qd.layerP(l);
        const double rate = Max(1.0, (double)s->rate), last = Max(1.0, (double)s->frames - 1);
        // the region (markers) and the part of it played (Start / End Offset), as the voice sets them
        const double m0 = Clamp((double)Min(lp.start, lp.end), 0.0, 1.0) * last, m1 = Clamp((double)Max(lp.start, lp.end), 0.0, 1.0) * last;
        const double len = Max(1.0, m1 - m0);
        const double p0 = Clamp(m0 + len * OffsetStart(lp.startOff), 0.0, last), p1 = Clamp(m0 + len * OffsetEnd(lp.endOff), 0.0, last);
        double secs = Max(1.0, p1 - p0) / rate;
        if (lp.ts) {
          double amount = Clamp((double)lp.tsAmount, 0.01, 8.0);
          if (lp.tsTrack) amount *= AutoBpm(len / rate, nullptr) / Max(20.0, tmp);   // (the region's tempo, as the engine finds it)
          secs *= amount;
        } else secs /= PitchRatio(Clamp(lp.tune, -12.f, 12.f) + 12.0 * lp.octave + lp.fine / 100.0 + busJ);
        natural = Max(natural, secs);
      }
  }
  if (natural <= 0) return 0;
  natural = Clamp(natural, 0.01, 60.0);
  const long cap = (long)(sr * 120), quietEnd = (long)(sr * 4.5), tailFrames = (long)(Clamp(rq.tail, 0.0, 60.0) * sr);
  const long holdFrames = (long)ceil(natural * sr);
  const long gate = (long)(sr * 60);   // (a Gate pad: held until its sound ends; a Loop pad: see holdLoops)
  if (!L.reserve((int)(sr * 4)) || !R.reserve((int)(sr * 4))) return -2;
  struct PmodKeep { float v[kFxParams + 1]; int on; };
  struct PadFxKeep { PmodKeep pmk[FxChain::kSlots]; int padPow, layPow[Pad::kLayers]; };
  PadFxKeep* fxk = (PadFxKeep*)malloc(sizeof(PadFxKeep) * Engine::kPads);   // (the pads' effects, kept to put back)
  if (!fxk) return -2;
  OfflineKeep keep;
  if (!offlineBegin(keep, tmp)) { free(fxk); return -1; }
  // what the hit is heard through, kept to put back
  struct ChanKeep { int mute, solo; } ech[kEngines], aux[kAuxes], mst = {mix.master.mute, mix.master.solo};
  for (int i = 0; i < kEngines; i++) { ech[i] = {mix.ech[i].mute, mix.ech[i].solo}; mix.ech[i].mute = mix.ech[i].solo = 0; }
  bool direct[kAuxes] = {};   // (an aux the pad is routed into is its way out, not a send: it stays - and the aux it goes on to)
  auto via = [&](int o) { if (o >= OUT_AUX1 && o < OUT_AUX1 + kAuxes) direct[o - OUT_AUX1] = true; };
  via(mix.ech[e].out);
  for (int j = 0; j < Engine::kPads; j++)
    if (inShot(j)) {   // (the pad and the pads linked to it)
      via(en.pads[j].p.padOut);
      for (int l = 0; l < Pad::kLayers; l++) if (en.pads[j].layerSample(l)) via(en.pads[j].layerP(l).lout);
    }
  for (int pass = 0; pass < kAuxes; pass++)
    for (int a = 0; a < kAuxes; a++) if (direct[a]) via(mix.aux[a].out);
  for (int a = 0; a < kAuxes; a++) { aux[a] = {mix.aux[a].mute, mix.aux[a].solo}; mix.aux[a].solo = 0; mix.aux[a].mute = rq.sends || direct[a] ? 0 : 1; }
  mix.master.mute = mix.master.solo = 0;
  int pmute[Engine::kPads], psolo[Engine::kPads], cyc[Engine::kPads];
  float smod[Engine::kPads][4];
  for (int k = 0; k < Engine::kPads; k++) {
    Pad& q = en.pads[k];
    pmute[k] = q.p.mute; psolo[k] = q.p.solo; q.p.mute = q.p.solo = 0;
    cyc[k] = q.cycle;
    memcpy(smod[k], q.sendMod, sizeof smod[k]); memset(q.sendMod, 0, sizeof q.sendMod);   // (no graph values from the last step)
  }
  const u32 engRng = en.randState();
  // (10.75: for the pad and the pads linked to it) no Pad FX graph values from the last step; effects off if asked
  for (int j = 0; j < Engine::kPads; j++) {
    if (!inShot(j)) continue;
    Pad& q = en.pads[j];
    for (int k = 0; k < FxChain::kSlots; k++) {
      memcpy(fxk[j].pmk[k].v, q.pfx.s[k].pmod, sizeof fxk[j].pmk[k].v); fxk[j].pmk[k].on = q.pfx.s[k].pmodOn;
      memset(q.pfx.s[k].pmod, 0, sizeof q.pfx.s[k].pmod); q.pfx.s[k].pmodOn = 0;
    }
    fxk[j].padPow = q.pfx.power;
    for (int l = 0; l < Pad::kLayers; l++) fxk[j].layPow[l] = q.layerFx(l).power;
    if (!rq.fx) { q.pfx.power = 0; for (int l = 0; l < Pad::kLayers; l++) q.layerFx(l).power = 0; }
  }
  float* outs[64];
  float* ins[2] = {offSilent[0], offSilent[1]};
  for (int k = 0; k < 64; k++) outs[k] = offScratch[k];
  // the channels just unmuted ramp up over a block: let them settle (in silence) before anything is kept
  for (int i = 0; i < (int)(sr * 0.05 / 512) + 2; i++) process(ins, outs, 512);
  // every render starts the same: effects, modulators, random draws from their start
  auto fresh = [&]() {
    freshRuns();
    modBank.freshRun();
    en.setRandState(engRng);
    for (int k = 0; k < Engine::kPads; k++) en.pads[k].cycle = cyc[k];
  };
  auto block = [&](int n, float* l, float* r) {   // n frames of every output summed
    for (int k = 0; k < 64; k++) memset(offScratch[k], 0, sizeof(float) * n);
    process(ins, outs, n);
    for (int i = 0; i < n; i++) {
      float a = 0, b = 0;
      for (int k = 0; k < 32; k++) { a += offScratch[2 * k][i]; b += offScratch[2 * k + 1][i]; }
      l[i] = a; r[i] = b;
    }
  };
  // does anything sound with no hit at all? (10.75: 1 s - a device whose noise comes in a little later is found too)
  fresh();
  bool selfNoise = false;
  {
    static const int kN = 512;
    float l[kN], r[kN];
    for (int i = 0; i < (int)(sr * 1.0 / kN) + 1 && !selfNoise; i++) {
      block(kN, l, r);
      for (int j = 0; j < kN; j++) if (l[j] != 0.f || r[j] != 0.f) { selfNoise = true; break; }
    }
  }
  int fail = 0;
  Vec<float> refL, refR;   // the render without the hit (only when something sounds on its own)
  long refN = 0, pos = 0, last = 0;   // last: the frame after the last one with the hit's sound (or a voice of the engine playing)
  float loud = 0;                     // the loudest of the hit's sound so far
  const float vel01 = Clamp(rq.vel, 1, 127) / 127.f;
  auto own = [&](long i) {  // the hit's own sound at frame i
    float a = L.d[i], b = R.d[i];
    if (selfNoise) { if (i >= refN) return 0.f; a -= refL.d[i]; b -= refR.d[i]; }
    return Max(fabsf(a), fabsf(b));
  };
  auto quietNow = [&]() {   // every voice done (after a render that may still sound - before the next one starts fresh)
    for (int k = 0; k < kEngines; k++) engs[k].allNotesOff();
    for (int i = 0; i < (int)(sr * 2 / 512) + 1; i++) {
      bool any = false;
      for (int k = 0; k < kEngines && !any; k++) for (int v = 0; v < Engine::kVoices && !any; v++) any = engs[k].voices[v].active;
      if (!any) break;
      process(ins, outs, 512);
    }
  };
  // 10.75: a pad with a heard Loop layer is held for one pass of what this hit plays on it - the longest of its own
  // heard Loop / Gate voices, to just before the first loop wrap (or a Gate layer's end); each pad by its own voices
  // (a layer this hit doesn't play - velocity, round robin, random - and a linked pad's sound don't count)
  auto holdLoops = [&]() {
    en.voicesNow();   // (each voice's rate as its first block will set it - its own modulation too)
    for (int j = 0; j < Engine::kPads; j++) {
      if (!inShot(j)) continue;
      Pad& qd = en.pads[j];
      bool layerSolo = false;   // (as the engine reads it: any layer's Solo)
      for (int l = 0; l < Pad::kLayers; l++) layerSolo |= qd.layerP(l).lsolo != 0;
      double hold = -1;
      bool loop = false;
      int lead = -1;   // the voice with the longest pass (if it loops: the pass ends where it really wraps)
      bool leadIn = false;   // (and it starts inside its loop - one that starts past it wraps at once: by its length)
      for (int k = 0; k < Engine::kVoices; k++) {
        const Voice& v = en.voices[k];
        if (!v.active || v.pad != j || !v.s || (v.mode != MODE_LOOP && v.mode != MODE_GATE)) continue;
        const PadParams& lp = qd.layerP(v.layer);
        if (lp.lmute || (layerSolo && !lp.lsolo)) continue;   // (not heard)
        double span;   // source frames to the first wrap (a loop) or to the end
        if (v.looping && v.dir > 0) span = (v.loopAlt ? v.loopB : v.loopB + 1.0) - v.pos;
        else if (v.looping) span = v.pos - (v.loopAlt ? v.loopA : v.loopA - 1.0);
        else span = v.endPos - v.startPos;
        const bool inside = span > 0;
        if (span <= 0) span = v.looping ? v.loopB - v.loopA + 1.0 : 1.0;
        const double inc = v.ts ? v.srcInc : v.inc;   // (as modulateVoice set it)
        const double f = v.delay + span / Max(1e-9, inc);   // (from the hit: its pre-delay, then the pass)
        // (the lead: a voice that sustains - one with Sustain 0 dies away on its own, and it plays to its end)
        if (f > hold) { hold = f; if (v.eS > 0 && v.eRelT < 0) { lead = k; leadIn = inside; } else lead = -1; }
        loop = loop || v.mode == MODE_LOOP;
      }
      if (!loop) continue;   // (no Loop layer heard: a Gate pad plays to its end)
      // the longest is a loop: its first wrap releases the pad (a pitch that moves while it plays - an
      // envelope, an LFO - changes when that is; the rate at the hit only estimates it). A Gate layer's end: its gate
      const bool atWrap = lead >= 0 && en.voices[lead].looping && leadIn;
      const int g = atWrap ? (int)(sr * 60) : (int)Clamp(floor(hold) - 1.0, 1.0, sr * 60.0);
      for (int k = 0; k < Engine::kVoices; k++) {
        Voice& v = en.voices[k];
        if (v.active && v.pad == j && v.gateLeft >= 0) v.gateLeft = atWrap ? g : Max(1, g - v.delay);   // (a gate counts after the pre-delay)
      }
      if (atWrap) en.voices[lead].wrapRel = true;
      // (one pass: no Time-stretch grain goes round the loop - for the voices that don't wrap before the pass ends. One
      //  that wraps inside the file: its grains go round as when played - they dropped out at each wrap)
      for (int k = 0; k < Engine::kVoices; k++) {
        Voice& v = en.voices[k];
        if (!v.active || v.pad != j) continue;
        // (its own first wrap - where it starts in its loop counts, not the loop's length: a wrap inside the pass is in the file)
        double sp = v.dir > 0 ? (v.loopAlt ? v.loopB : v.loopB + 1.0) - v.pos : v.pos - (v.loopAlt ? v.loopA : v.loopA - 1.0);
        if (sp <= 0) sp = v.loopB - v.loopA + 1.0;
        const double firstWrap = v.delay + sp / Max(1e-9, v.ts ? v.srcInc : v.inc);
        // (a loop that plays on in its release - Loop In Release - goes round as when played: its release tail is in the file)
        const bool loopsOn = v.looping && v.loopRel && !v.loopToEnd;
        if (!loopsOn && (k == lead || !v.looping || firstWrap >= hold - 1.0)) { v.onePass = true; v.gLoop[0] = v.gLoop[1] = false; }
      }
    }
  };
  int stopped = 0;
  // (with a sound of its own: the render without the hit hold + 30 s; if the hit still sounds at its end, once more to 2 min)
  for (int attempt = 0; attempt < 2 && !fail && !stopped; attempt++) {
    if (selfNoise) {
      refN = attempt ? cap : Min(cap, holdFrames + (long)(sr * 30));
      refL.clear(); refR.clear();
      if (!refL.reserve((int)refN) || !refR.reserve((int)refN)) { fail = 1; break; }
      if (attempt) quietNow();
      fresh();
      en.modHitOnly(pad, vel01);   // (what the hit does to the modulators happens in both renders)
      for (long q = 0; q < refN && !stopped; q += 512) {
        block((int)Min(512L, refN - q), refL.d + q, refR.d + q);
        if (rq.part) *rq.part = 0.5f * (float)q / (float)Max(1L, refN);   // (the render without the hit: the first half)
        if (rq.tick && (q & 32767) == 0 && rq.tick(rq.tickCtx)) stopped = 1;
      }
      refL.n = refR.n = (int)refN;
      quietNow();
    }
    if (stopped) break;
    // the hit
    L.clear(); R.clear();
    pos = last = 0;
    loud = 0;
    fresh();
    en.triggerPad(pad, vel01, (int)Min(gate, (long)INT32_MAX));
    holdLoops();
    while (pos < cap && (pos < holdFrames || pos - last < (rq.crop ? quietEnd : Max(quietEnd, tailFrames)))) {   // (AutoCrop: no Tail)
      int n = (int)Min((long)512, cap - pos);
      if (!L.reserve((int)(pos + n)) || !R.reserve((int)(pos + n))) { fail = 1; break; }
      block(n, L.d + pos, R.d + pos);
      L.n += n; R.n += n;
      bool voices = false;
      for (int v = 0; v < Engine::kVoices && !voices; v++) voices = en.voices[v].active;
      for (int i = 0; i < n; i++) {
        float c = own(pos + i);
        loud = Max(loud, c);
        if (c > Min(1.585e-5f, 1.585e-5f * loud)) last = pos + i + 1;
      }
      if (voices) last = pos + n;
      pos += n;
      if (rq.part) {   // (an estimate: its own length, or where it is plus the quiet it waits for)
        const float f = (float)pos / (float)Max(holdFrames, pos - last < quietEnd ? last + quietEnd : pos + 1);
        *rq.part = selfNoise ? 0.5f + 0.5f * Min(f, 1.f) : Min(f, 1.f);
      }
      if (rq.tick && (pos & 32767) < n && rq.tick(rq.tickCtx)) { stopped = 1; break; }
    }
    if (!selfNoise || refN >= cap || last < refN - quietEnd) break;   // (done - or its sound went on to the end of the render without it)
    quietNow();
  }
  // back as it was
  for (int j = 0; j < Engine::kPads; j++) {
    if (!inShot(j)) continue;
    Pad& q = en.pads[j];
    if (!rq.fx) { q.pfx.power = fxk[j].padPow; for (int l = 0; l < Pad::kLayers; l++) q.layerFx(l).power = fxk[j].layPow[l]; }
    for (int k = 0; k < FxChain::kSlots; k++) { memcpy(q.pfx.s[k].pmod, fxk[j].pmk[k].v, sizeof fxk[j].pmk[k].v); q.pfx.s[k].pmodOn = fxk[j].pmk[k].on; }
  }
  free(fxk);
  en.setRandState(engRng);
  for (int k = 0; k < Engine::kPads; k++) {
    Pad& q = en.pads[k];
    q.p.mute = pmute[k]; q.p.solo = psolo[k]; q.cycle = cyc[k];
    memcpy(q.sendMod, smod[k], sizeof q.sendMod);
  }
  for (int i = 0; i < kEngines; i++) { mix.ech[i].mute = ech[i].mute; mix.ech[i].solo = ech[i].solo; }
  for (int a = 0; a < kAuxes; a++) { mix.aux[a].mute = aux[a].mute; mix.aux[a].solo = aux[a].solo; }
  mix.master.mute = mst.mute; mix.master.solo = mst.solo;
  quietNow();
  offlineEnd(keep);
  *rate = (int)lround(sr);
  if (fail) { L.clear(); R.clear(); return -2; }
  if (stopped) { L.clear(); R.clear(); return -3; }
  // normalization (the file's peak), then where it ends: below -96 dB in the file (AutoCrop), else that + Tail
  float pk = 0;
  for (int i = 0; i < L.n; i++) pk = Max(pk, Max(fabsf(L[i]), fabsf(R[i])));
  if (peak) *peak = pk;
  float g = 1.f;
  if (pk > 1e-12f && (rq.norm >= 2 || (rq.norm == 1 && pk > 1.f))) g = 1.f / pk;
  long end = 0;
  for (long i = L.n - 1; i >= 0; i--) if (own(i) * g > 1.585e-5f) { end = i + 1; break; }
  if (end == 0) { L.clear(); R.clear(); return 0; }   // (nothing of it heard in the file)
  end = Max(end, (long)(sr * 0.001));
  L.n = R.n = (int)Min((long)L.n, rq.crop ? end : end + tailFrames);
  if (g != 1.f) for (int i = 0; i < L.n; i++) { L[i] *= g; R[i] *= g; }
  return 1;
}

// ---- 9.27: mapping targets. Layer settings (MAPT_PARAM), effect chains (MAPT_FX: layers, pads, engine channels, auxes,
//      master; 6 slots x 16: the device's 8 knobs, Input, Mix, Output, [11] the chain's Mix), Global Mixer channel knobs
//      (MAPT_GCH: 13 channels x level, pan, pitch, sends 1-4) and modulator knobs (MAPT_MOD: engine, slot, knob)
static void DecodeChain(int c, int* kind, int* e, int* pad, int* l) {
  *e = *pad = *l = 0;
  if (c < Plugin::kEngines * 512) { *kind = 0; *e = c / 512; *pad = c / 8 % 64; *l = c % 8; }
  else if ((c -= Plugin::kEngines * 512) < Plugin::kEngines * 64) { *kind = 1; *e = c / 64; *pad = c % 64; }
  else if ((c -= Plugin::kEngines * 64) < Plugin::kEngines) { *kind = 2; *e = c; }
  else if ((c -= Plugin::kEngines) < kAuxes) { *kind = 3; *e = c; }
  else *kind = 4;
}
static int EncodeChain(int kind, int e, int pad, int l) {
  switch (kind) {
    case 0: return e * 512 + pad * 8 + l;
    case 1: return Plugin::kEngines * 512 + e * 64 + pad;
    case 2: return Plugin::kEngines * 576 + e;
    case 3: return Plugin::kEngines * 577 + e;
    default: return Plugin::kEngines * 577 + kAuxes;
  }
}
static int FxField(const FxChain& c, const float* v) {
  if (v == &c.mix) return 15;
  for (int s = 0; s < FxChain::kSlots; s++) {
    const FxSlot& x = c.s[s];
    for (int k = 0; k < kFxParams; k++) if (v == &x.p[k]) return s * 16 + k;
    if (v == &x.trim) return s * 16 + FXI_TRIM;
    if (v == &x.mix) return s * 16 + FXI_MIX;
    if (v == &x.level) return s * 16 + FXI_LEVEL;
  }
  return -1;
}
static float* FxFieldPtr(FxChain& c, int f) {
  int s = f / 16, k = f % 16;
  if (s >= FxChain::kSlots) return nullptr;
  if (k < kFxParams) return &c.s[s].p[k];
  if (k == FXI_TRIM) return &c.s[s].trim;
  if (k == FXI_MIX) return &c.s[s].mix;
  if (k == FXI_LEVEL) return &c.s[s].level;
  if (k == 15) return &c.mix;
  return nullptr;
}
// 9.29: an effect target saved before 9.29 (8 knobs per slot, then Input / Mix / Output / chain Mix at 8-11)
static int FxTargetUpgrade(int t) {
  if (t < Plugin::MAPT_FXOLD || t >= Plugin::MAPT_FXOLD_END) return t;
  int x = t - Plugin::MAPT_FXOLD, c = x / 96, f = x % 96, s = f / 16, k = f % 16;
  if (k >= 8 && k <= 10) k = FXI_TRIM + (k - 8);
  else if (k == 11) k = 15;
  else if (k > 11) return -1;
  return Plugin::MAPT_FX + c * 96 + s * 16 + k;
}
static int GchField(const GlobalChan& g, const float* v) {
  if (v == &g.level) return 0;
  if (v == &g.pan) return 1;
  if (v == &g.pitch) return 2;
  for (int k = 0; k < kAuxes; k++) if (v == &g.send[k]) return 3 + k;
  return -1;
}

// a pad's own settings (its mixer strip, Mute, Solo, Layer Play Mode, V-to-A) live in its first layer's: their mapping names
// say "Engine 1 | Pad 1" and Focus mappings follow the selected pad, not the focused layer
static bool PadLevelKey(const char* key) {
  static const char* const kPadKeys[] = {"plev", "ppan", "ppit", "pout", "ps1", "ps2", "ps3", "ps4", "mute", "solo", "lmode", "vel"};
  for (const char* k : kPadKeys) if (!strcmp(key, k)) return true;
  return false;
}
void Plugin::mapTargetName(int t, char* name, char* path) const {
  name[0] = path[0] = 0;
  for (int k = 0; k < nMaps; k++)   // the name the control had when it was learned
    if (maps[k].target == t && maps[k].name[0]) { snprintf(name, 40, "%s", maps[k].name); break; }
  for (int k = 0; k < nMaps; k++)   // 9.79: and its path
    if (maps[k].target == t && maps[k].path[0]) { snprintf(path, 72, "%s", maps[k].path); return; }   // (callers give 72 bytes)
  auto nm = [&](const char* s) { if (!name[0]) snprintf(name, 40, "%s", s); };
  if (t >= MAPT_MACRO1 && t < MAPT_MACRO1 + 4) {
    if (macroName[t][0]) nm(macroName[t]);
    else nm(Str::fmt("Macro %d", t + 1).c());
    strcpy(path, "Global");
  } else if (t == MAPT_MASTER) { nm("Gain"); strcpy(path, "Global"); }   // (9.79: as designed)
  else if (t >= MAPT_ENGINE1 && t < MAPT_ENGINE1 + kEngines) {
    char b[40];
    nm(Str::fmt("%s Level", engineName(t - MAPT_ENGINE1, b)).c());
    strcpy(path, "Global Mixer");
  } else if (t >= MAPT_AUX1 && t < MAPT_AUX1 + kAuxes) { nm("Gain"); snprintf(path, 40, "Aux %d", t - MAPT_AUX1 + 1); }
  else if (t >= MAPT_BROWSE_PREV && t <= MAPT_BROWSE_ENTER) {
    static const char* const kB[3] = {"Previous file", "Next file", "Enter selected folder"};
    nm(kB[t - MAPT_BROWSE_PREV]);
    strcpy(path, "Browser");
  }
  else if (t >= MAPT_EMUTE1 && t < MAPT_ESOLO1 + kEngines) {   // 9.53
    nm(t < MAPT_ESOLO1 ? "Mute" : "Solo");
    snprintf(path, 40, "Engine %d", (t - MAPT_EMUTE1) % kEngines + 1);
  }
  else if (t >= MAPT_BTN && t < MAPT_BTN_END) { nm("Button"); strcpy(path, "Global"); }   // 9.53
  else if (t >= MAPT_GVAL && t < MAPT_GVAL_END) { nm("Setting"); strcpy(path, "Global"); }   // 9.79
  else if (t >= MAPT_ESET && t < MAPT_ESET_END) {   // 9.79 (as designed)
    int e = (t - MAPT_ESET) / 128, k = (t - MAPT_ESET) % 128;
    static const char* const kN[ESET_COUNT] = {"Pattern Length", "Step Length", "Tempo numerator", "Tempo denominator", "Swing Depth", "Pad Mode"};
    if (k >= ESET_TRACKLEN) {
      nm("Track length");
      snprintf(path, 40, "Engine %d | Pattern %d | Track %d", e + 1, Clamp(seqs[e].current, 0, Sequencer::kPatterns - 1) + 1, k - ESET_TRACKLEN + 1);
    } else {
      nm(k < ESET_COUNT ? kN[k] : "Setting");
      snprintf(path, 40, "Engine %d", e + 1);
    }
  }
  else if (t >= MAPT_PARAM && t < MAPT_PARAM_END && (paramPtr(t) || intParamPtr(t))) {
    int x = t - MAPT_PARAM, fi = x % 256, l = (x / 256) % 8, pad = (x / 2048) % 64, e = x / (2048 * 64);
    nm(!strcmp(kFields[fi].key, "drive2") ? "drive" : !strcmp(kFields[fi].key, "cutoff2") ? "cutoff" : kFields[fi].key);
    if (name[0] >= 'a' && name[0] <= 'z') name[0] = (char)(name[0] - 32);
    // 9.79 (as designed): "Engine 1 | Pad 1 | Layer 1"; a pad's own settings (its mixer strip, Mute, Solo) "Engine 1 | Pad 1"
    const bool padLevel = PadLevelKey(kFields[fi].key);
    if (padLevel) snprintf(path, 40, "Engine %d | Pad %d", e + 1, pad + 1);
    else snprintf(path, 40, "Engine %d | Pad %d | Layer %d", e + 1, pad + 1, l + 1);
  } else if (t >= MAPT_FX && t < MAPT_FX_END) {
    int x = t - MAPT_FX, c = x / 96, f = x % 96, kind, e, pad, l;
    DecodeChain(c, &kind, &e, &pad, &l);
    static const char* const kNames[4] = {"Input", "Mix", "Output", "Chain Mix"};
    int k = f % 16;
    const FxChain* ch = nullptr;
    if (kind == 0) ch = &const_cast<Engine&>(engs[e]).pads[pad].layerFx(l);
    else if (kind == 1) ch = &engs[e].pads[pad].pfx;
    else if (kind == 2) ch = &mix.ech[e].fx;
    else if (kind == 3) ch = &mix.aux[e].fx;
    else ch = &mix.master.fx;
    const FxSlot& sl = ch->s[Clamp(f / 16, 0, FxChain::kSlots - 1)];
    const FxDef& d = FxInfo(sl.type);
    if (k < kFxParams) nm(k < d.nParams && d.p[k].tip ? d.p[k].tip : Str::fmt("Parameter %d", k + 1).c());
    else nm(kNames[Clamp(k - FXI_TRIM, 0, 3)]);
    const char* dn = sl.type != FX_NONE ? d.name : "Empty";
    char fx[40];   // 10.19 (as designed): "Engine 1 | Pad 1 | Limiter | FX 1"
    if (k == 15) fx[0] = 0; else snprintf(fx, sizeof fx, " | %s | FX %d", dn, f / 16 + 1);
    if (kind == 0) snprintf(path, 72, "Engine %d | Pad %d | Layer %d%s", e + 1, pad + 1, l + 1, fx);
    else if (kind == 1) snprintf(path, 72, "Engine %d | Pad %d%s", e + 1, pad + 1, fx);
    else if (kind == 2) snprintf(path, 72, "Engine %d%s", e + 1, fx);
    else if (kind == 3) snprintf(path, 72, "Aux %d%s", e + 1, fx);
    else snprintf(path, 72, "Master%s", fx);
  } else if (t >= MAPT_GCH && t < MAPT_GCH_END) {
    int x = t - MAPT_GCH, c = x / 8, f = x % 8;
    static const char* const kN[7] = {"Level", "Pan", "Pitch", "Send 1", "Send 2", "Send 3", "Send 4"};
    nm(kN[Clamp(f, 0, 6)]);
    if (c < kEngines) snprintf(path, 40, "Engine %d", c + 1);   // 9.79 (as designed): "Engine 1" / "Aux 1" / "Master"
    else if (c < kEngines + kAuxes) snprintf(path, 40, "Aux %d", c - kEngines + 1);
    else strcpy(path, "Master");
  } else if (t >= MAPT_MOD && t < MAPT_MOD_END) {
    int x = t - MAPT_MOD, e = x / 512, sl = x / 32 % 16, k = x % 32;
    const ModSlot& ms = modBank.s[sl];
    const ModTypeInfo& mi = ModType(ms.type);
    nm(k < mi.n && mi.p[k].tip ? mi.p[k].tip : Str::fmt("Knob %d", k + 1).c());
    snprintf(path, 40, "TransMod | S %d", sl + 1);
    (void)e;
  } else { nm("?"); }
}

int Plugin::mapOfTarget(int t, int from) const {
  for (int k = Max(0, from); k < nMaps; k++) if (maps[k].target == t) return k;
  return -1;
}
float Plugin::mapNorm(const MidiMap& m) const {
  int t = m.focus ? focusTarget(m.target) : m.target;
  if (t >= MAPT_MACRO1 && t < MAPT_MACRO1 + 4) return params[PARAM_MACRO1 + t];
  if (t == MAPT_MASTER) return params[PARAM_MASTER];
  if (t >= MAPT_ENGINE1 && t < MAPT_ENGINE1 + kEngines) return Clamp(FaderDbToPos(mix.ech[t - MAPT_ENGINE1].level, 2.f), 0.f, 1.f);
  if (t >= MAPT_AUX1 && t < MAPT_AUX1 + kAuxes) return Clamp(FaderDbToPos(mix.aux[t - MAPT_AUX1].level, 2.f), 0.f, 1.f);
  if (t >= MAPT_EMUTE1 && t < MAPT_EMUTE1 + kEngines) return mix.ech[t - MAPT_EMUTE1].mute ? 1.f : 0.f;
  if (t >= MAPT_ESOLO1 && t < MAPT_ESOLO1 + kEngines) return mix.ech[t - MAPT_ESOLO1].solo ? 1.f : 0.f;
  if (t >= MAPT_ESET && t < MAPT_ESET_END) return esetNorm(t);   // 9.79
  if (t >= MAPT_GVAL && t < MAPT_GVAL_END) return m.gv;           // 9.79: what it was last set to
  if (const int* ip = intParamPtr(t)) {   // 9.79
    int n = intFieldCount(t), fi = (t - MAPT_PARAM) % 256;
    return n > 1 ? Clamp((*ip - (int)lroundf(kFields[fi].lo)) / (float)(n - 1), 0.f, 1.f) : 0.f;
  }
  if (const FxParamDef* fd = fxKnobDef(t)) { const float* f = paramPtr(t); return f ? KnobValToN(FxToNorm(*fd, *f), m.lo, m.hi, m.curve) : 0.f; }   // 10.19
  if (const float* f = paramPtr(t)) {
    if (m.law == 1) return Clamp(*f <= kDbOff ? 0.f : FaderDbToPos(*f, m.curve), 0.f, 1.f);
    if (m.law == 2) { float a = Clamp(*f, 0.01f, 8.f); return Clamp(((a < 1 ? a - 1.f : (a - 1.f) / 7.f) + 1) * 0.5f, 0.f, 1.f); }   // 9.69: as the knob
    if (fabsf(m.hi - m.lo) < 1e-9f) return 0.f;
    return KnobValToN(*f, m.lo, m.hi, m.curve);   // (9.57: the control's own travel law - Voice Gain's cubic one gave NaN)
  }
  return 0;
}
float Plugin::mapValue(int t) const {
  int k = mapOfTarget(t);
  if (k >= 0) return mapNorm(maps[k]);
  MidiMap m;
  m.target = t;
  return mapNorm(m);
}
void Plugin::midiOut(int delta, int st, int d1, int d2) {
  if (nOut >= 512) return;
  VstMidiEvent& m = outEv[nOut];
  memset(&m, 0, sizeof m);
  m.type = kVstMidiType;
  m.byteSize = sizeof(VstMidiEvent);
  m.deltaFrames = delta + midiOutBase;   // (10.27: the block's own time, also in its second part)
  m.midiData[0] = (char)st; m.midiData[1] = (char)(d1 & 127); m.midiData[2] = (char)(d2 & 127);
  outList.events[nOut] = (VstEvent*)&m;
  nOut++;
}


// a controller moved (x 0..1): what the mapping's type makes of it
void Plugin::applyMapX(MidiMap& m, float x) {
  x = Clamp(x, 0.f, 1.f);
  if (m.target >= MAPT_BTN && m.target < MAPT_BTN_END) {
    // 9.53 (measured): a learned button. Continuous / Momentary set it - on for any value above 0, off at
    // 0; Latching and Gated press it from the middle up; Trigger at the top; Flip Flop with every value that arrives.
    // The GUI takes the request (id | mode << 24: 0 press, 1 on, 2 off)
    auto push = [&](int mode) {
      int h = AtomicLoad(&btnReqHead);
      AtomicStore(&btnReq[h % kBtnReq], (m.target - MAPT_BTN) | mode << 24 | (m.focus ? 1 << 26 : 0));
      AtomicStore(&btnReqHead, h + 1);
    };
    bool pos = x > 0.f, hi = x >= 0.5f, top = x >= 0.999f;
    switch (m.type) {
      default: push(pos ? 1 : 2); break;
      case MAPTYPE_LATCHING: case MAPTYPE_GATED: if (hi && !m.high) push(0); break;
      case MAPTYPE_TRIGGER: if (top && !m.high) push(0); break;
      case MAPTYPE_FLIPFLOP: push(0); break;
    }
    m.high = m.type == MAPTYPE_TRIGGER ? top : hi;
    return;
  }
  if (m.target >= MAPT_BROWSE_PREV && m.target <= MAPT_BROWSE_ENTER) {   // 9.28: Browser buttons: a press (from the middle up)
    bool hi = x >= 0.5f;
    if (hi && !m.high) AtomicStore(&browseReq[m.target - MAPT_BROWSE_PREV], AtomicLoad(&browseReq[m.target - MAPT_BROWSE_PREV]) + 1);
    m.high = hi;
    return;
  }
  bool top = x >= 0.999f;
  float v;
  switch (m.type) {
    default: v = m.mn + (m.mx - m.mn) * x; break;                 // Continuous: follows the controller
    case MAPTYPE_MOMENTARY: v = top ? m.mx : m.mn; break;         // Max while the controller is at the top
    case MAPTYPE_LATCHING: {                                      // each time it reaches the top: Min <-> Max
      bool edge = top && !m.high;
      m.high = top;
      if (!edge) return;
      m.latch = !m.latch;
      v = m.latch ? m.mx : m.mn;
      break;
    }
    case MAPTYPE_TRIGGER:                                         // the top sets Max; nothing else answers
      if (!top) return;
      v = m.mx;
      break;
    case MAPTYPE_FLIPFLOP:                                        // 9.53 (as designed): every value that arrives: Min <-> Max
      m.latch = !m.latch;
      v = m.latch ? m.mx : m.mn;
      break;
    case MAPTYPE_GATED: {                                         // the simpler one: a press (any value from the middle up)
      bool hi = x >= 0.5f, edge = hi && !m.high;
      m.high = hi;
      if (!edge) return;
      v = m.mx;
      break;
    }
  }
  m.gv = Clamp(v, 0.f, 1.f);   // (9.79: what a GUI setting was last set to)
  setTargetNorm(m, m.focus ? focusTarget(m.target) : m.target, Clamp(v, 0.f, 1.f));
}
void Plugin::setTargetNorm(const MidiMap& m, int t, float v) {
  if (t >= MAPT_ESET && t < MAPT_ESET_END) { esetSet(t, v); return; }   // 9.79: an engine setting
  if (t >= MAPT_GVAL && t < MAPT_GVAL_END) {   // 9.79: a setting on screen - the GUI sets it
    int h = AtomicLoad(&gvalReqHead);
    gvalReqV[h % kBtnReq] = v;
    AtomicStore(&gvalReq[h % kBtnReq], t - MAPT_GVAL);
    AtomicStore(&gvalReqHead, h + 1);
    return;
  }
  if (t >= MAPT_MACRO1 && t < MAPT_MACRO1 + 4) { params[PARAM_MACRO1 + t] = v; for (int e = 0; e < kEngines; e++) engs[e].macro[t] = v; }
  else if (t == MAPT_MASTER) { params[PARAM_MASTER] = v; mix.master.level = FaderPosToDb(v, 2.f); }
  else if (t >= MAPT_ENGINE1 && t < MAPT_ENGINE1 + kEngines) mix.ech[t - MAPT_ENGINE1].level = FaderPosToDb(v, 2.f);
  else if (t >= MAPT_AUX1 && t < MAPT_AUX1 + kAuxes) mix.aux[t - MAPT_AUX1].level = FaderPosToDb(v, 2.f);
  else if (t >= MAPT_EMUTE1 && t < MAPT_EMUTE1 + kEngines) mix.ech[t - MAPT_EMUTE1].mute = v > 1e-4f;   // (9.53: any value above 0: on)
  else if (t >= MAPT_ESOLO1 && t < MAPT_ESOLO1 + kEngines) mix.ech[t - MAPT_ESOLO1].solo = v > 1e-4f;
  else if (int* ip = intParamPtr(t)) {   // 9.79: a drop-down: 0 the first item ... 1 the last
    int n = intFieldCount(t), fi = (t - MAPT_PARAM) % 256;
    int nv = (int)lroundf(kFields[fi].lo) + Clamp((int)lroundf(v * (n - 1)), 0, n - 1);
    if (!strcmp(kFields[fi].key, "falg")) {   // (a new algorithm keeps the kind of response, as the editor's list does)
      PadParams* pp = (PadParams*)((char*)ip - kFields[fi].off);
      if (nv != pp->filterAlg) { int keep = FilterKeepType(pp->filterAlg, pp->filterType, nv); pp->filterAlg = nv; pp->filterType = keep; }
    } else *ip = nv;
  }
  else if (const FxParamDef* fd = fxKnobDef(t)) { if (float* f = paramPtr(t)) *f = FxFromNorm(*fd, Clamp(KnobNToVal(v, m.lo, m.hi, m.curve), 0.f, 1.f)); }   // 10.19
  else if (float* f = paramPtr(t)) {
    if (m.law == 1) *f = Max(FaderPosToDb(v, m.curve), m.lo);
    else if (m.law == 2) { float pos = -1 + 2 * v; *f = pos < 0 ? Max(0.01f, 1.f + pos) : 1.f + 7.f * pos; }   // Timestretch Amount (9.69: as the knob)
    else *f = KnobNToVal(v, m.lo, m.hi, m.curve);
  }
}
// Learn / Bind to MIDI / Bind to Host: the control's mapping is made (or moved to the new controller)
void Plugin::bindMap(int lt, int ch, int cc, int hostK) {
  int k = mapOfTarget(lt);
  if (k < 0) {
    if (nMaps >= kMaps) return;
    k = nMaps;
    maps[k] = MidiMap();
  }
  MidiMap& m = maps[k];
  if (m.target != lt) {   // (9.53: a button learns as Gated, as designed; 9.79: or the type the design gives that control)
    if (learnType >= 0) m.type = Clamp(learnType, 0, MAPTYPE_COUNT - 1);
    else if (lt >= MAPT_BTN && lt < MAPT_BTN_END) m.type = MAPTYPE_GATED;
    snprintf(m.path, sizeof m.path, "%s", learnPath);
  }
  m.target = lt;
  m.host = hostK;
  m.ch = hostK >= 0 ? 0 : ch;
  m.cc = hostK >= 0 ? 0 : cc;
  if (PtrTarget(lt) || (lt >= MAPT_GVAL && lt < MAPT_ESET_END)) { m.lo = learnLo; m.hi = learnHi; m.curve = learnCurve; m.law = learnLaw; }   // (9.79: a GUI setting's range, as the table shows it)
  if (learnName[0]) snprintf(m.name, sizeof m.name, "%s", learnName);
  mapSent[k] = -1;
  if (k == nMaps) nMaps++;
  if (hostK >= 0 && hif) hif->paramsChanged();
}
// the host moved one of the pool's parameters
void Plugin::hostParamChanged(int k, float v) {
  if (k < 0 || k >= kHostParams) return;
  hostVal[k] = Clamp(v, 0.f, 1.f);
  int lt = AtomicLoad(&learnTarget);
  if (lt >= 0 && learnOn) {   // Learn: moving a host parameter binds it
    bindMap(lt, 0, 0, k);
    AtomicStore(&learnTarget, -1);
  }
  for (int i = 0; i < nMaps; i++)
    if (maps[i].host == k) {
      applyMapX(maps[i], hostVal[k]);
      if (mapAuto) AtomicStore(&lastMapHit, i);
    }
  lastHostSent[k] = (int)lroundf(fx.getParameter(&fx, PARAM_HOST1 + k) * 10000);   // (not echoed back as automation)
}

int Plugin::paramTarget(int e0, const float* v) {
  if (!v) return -1;
  for (int sl = 0; sl < ModBank::kSlots; sl++) {   // 9.29: a global TransMod slot's knob
    const float* pb = modBank.s[sl].p;
    if (v >= pb && v < pb + kModSlotParams) return MAPT_MOD + sl * 32 + (int)(v - pb);
  }
  for (int ei = 0; ei < kEngines; ei++) {
    int e = (Clamp(e0, 0, kEngines - 1) + ei) % kEngines;
    Engine& en = engs[e];
    const char* b = (const char*)&en.pads[0];
    if ((const char*)v >= b && (const char*)v < b + sizeof(Pad) * Engine::kPads) {
      int pad = (int)(((const char*)v - b) / sizeof(Pad));
      Pad& pd = en.pads[pad];
      for (int l = 0; l < Pad::kLayers; l++) {
        const char* pb = (const char*)&pd.layerP(l);
        if ((const char*)v >= pb && (const char*)v < pb + sizeof(PadParams)) {
          size_t off = (size_t)((const char*)v - pb);
          for (int i = 0; i < kNumFields && i < 256; i++)
            if (kFields[i].kind == 0 && kFields[i].off == off) return MAPT_PARAM + ((e * 64 + pad) * 8 + l) * 256 + i;
          return -1;
        }
        int f = FxField(pd.layerFx(l), v);
        if (f >= 0) return MAPT_FX + EncodeChain(0, e, pad, l) * 96 + f;
      }
      int f = FxField(pd.pfx, v);
      if (f >= 0) return MAPT_FX + EncodeChain(1, e, pad, 0) * 96 + f;
      return -1;
    }
    (void)en;
  }
  for (int c = 0; c < kEngines + kAuxes + 1; c++) {
    GlobalChan& g = c < kEngines ? mix.ech[c] : c < kEngines + kAuxes ? mix.aux[c - kEngines] : mix.master;
    int f = GchField(g, v);
    if (f >= 0) return MAPT_GCH + c * 8 + f;
    f = FxField(g.fx, v);
    if (f >= 0) return MAPT_FX + EncodeChain(c < kEngines ? 2 : c < kEngines + kAuxes ? 3 : 4, c < kEngines ? c : c - kEngines, 0, 0) * 96 + f;
  }
  return -1;
}
int Plugin::intParamTarget(int e0, const int* v) {
  if (!v) return -1;
  for (int ei = 0; ei < kEngines; ei++) {
    int e = (Clamp(e0, 0, kEngines - 1) + ei) % kEngines;
    Engine& en = engs[e];
    const char* b = (const char*)&en.pads[0];
    if ((const char*)v < b || (const char*)v >= b + sizeof(Pad) * Engine::kPads) continue;
    int pad = (int)(((const char*)v - b) / sizeof(Pad));
    Pad& pd = en.pads[pad];
    for (int l = 0; l < Pad::kLayers; l++) {
      const char* pb = (const char*)&pd.layerP(l);
      if ((const char*)v < pb || (const char*)v >= pb + sizeof(PadParams)) continue;
      size_t off = (size_t)((const char*)v - pb);
      for (int i = 0; i < kNumFields && i < 256; i++)
        if (kFields[i].kind == 1 && kFields[i].off == off) return MAPT_PARAM + ((e * 64 + pad) * 8 + l) * 256 + i;
      return -1;
    }
    return -1;
  }
  return -1;
}
// 9.79 (as designed): an engine's own settings, learned from the pattern toolbar and the pad bank
float Plugin::esetNorm(int t) const {
  if (t < MAPT_ESET || t >= MAPT_ESET_END) return 0;
  int e = (t - MAPT_ESET) / 128, k = (t - MAPT_ESET) % 128;
  const Sequencer& q = seqs[e];
  const Pattern& P = q.pats[Clamp(q.current, 0, Sequencer::kPatterns - 1)];
  if (k >= ESET_TRACKLEN) return P.length > 1 ? Clamp((P.tlen(k - ESET_TRACKLEN) - 1) / (float)(P.length - 1), 0.f, 1.f) : 0.f;
  switch (k) {
    case ESET_STEPS: return Clamp((P.length - 1) / (float)(Pattern::kMaxSteps - 1), 0.f, 1.f);
    case ESET_RES: for (int i = 0; i < RES_COUNT; i++) if (kResMenu[i] == P.res) return i / (float)(RES_COUNT - 1); return 0;
    case ESET_TMNUM: return Clamp((q.tmNum - 1) / 15.f, 0.f, 1.f);
    case ESET_TMDEN: return Clamp((q.tmDen - 1) / 15.f, 0.f, 1.f);
    case ESET_SWING: return Clamp(q.swingDepth, 0.f, 1.f);
    case ESET_PADMODE: return Clamp(padMode / 5.f, 0.f, 1.f);
  }
  return 0;
}
void Plugin::esetSet(int t, float v) {
  if (t < MAPT_ESET || t >= MAPT_ESET_END) return;
  int e = (t - MAPT_ESET) / 128, k = (t - MAPT_ESET) % 128;
  v = Clamp(v, 0.f, 1.f);
  Sequencer& q = seqs[e];
  Pattern& P = q.pats[Clamp(q.current, 0, Sequencer::kPatterns - 1)];
  if (k >= ESET_TRACKLEN) {   // the track's own length: 1 step ... the pattern's length
    int tr = k - ESET_TRACKLEN;
    if (tr >= Pattern::kRows || P.trackLocked(tr)) return;
    int n = Clamp(1 + (int)lroundf(v * (Max(1, P.length) - 1)), 1, Pattern::kMaxSteps);
    P.trackLen[tr] = (u8)(n == P.length ? 0 : n);
    return;
  }
  switch (k) {
    case ESET_STEPS: if (!P.locked) P.length = Clamp(1 + (int)lroundf(v * (Pattern::kMaxSteps - 1)), 1, Pattern::kMaxSteps); break;
    case ESET_RES: P.res = kResMenu[Clamp((int)lroundf(v * (RES_COUNT - 1)), 0, RES_COUNT - 1)]; break;
    case ESET_TMNUM: q.tmNum = Clamp(1 + (int)lroundf(v * 15), 1, 16); break;
    case ESET_TMDEN: q.tmDen = Clamp(1 + (int)lroundf(v * 15), 1, 16); break;
    case ESET_SWING: q.swingDepth = v; break;
    case ESET_PADMODE: padMode = Clamp((int)lroundf(v * 5), 0, 5); break;
  }
}
int Plugin::FieldTarget(int e, int pad, int l, const char* key) {
  if (e < 0 || e >= kEngines || pad < 0 || pad >= Engine::kPads || l < 0 || l >= Pad::kLayers || !key) return -1;
  for (int i = 0; i < kNumFields && i < 256; i++)
    if (!strcmp(kFields[i].key, key)) return MAPT_PARAM + ((e * 64 + pad) * 8 + l) * 256 + i;
  return -1;
}
int Plugin::FxTarget(int kind, int e, int pad, int l, int slot, int k) {
  if (kind < 0 || kind > 4 || slot < 0 || slot >= FxChain::kSlots || k < 0 || k > 15) return -1;
  if (kind <= 2 && (e < 0 || e >= kEngines)) return -1;
  if (kind <= 1 && (pad < 0 || pad >= Engine::kPads)) return -1;
  if (kind == 0 && (l < 0 || l >= Pad::kLayers)) return -1;
  if (kind == 3 && (e < 0 || e >= kAuxes)) return -1;
  return MAPT_FX + EncodeChain(kind, e, pad, l) * 96 + slot * 16 + k;
}
const char* Plugin::ParamFieldKey(int t) {
  if (t < MAPT_PARAM || t >= MAPT_PARAM_END) return nullptr;
  int fi = (t - MAPT_PARAM) % 256;
  return fi < kNumFields ? kFields[fi].key : nullptr;
}
int* Plugin::intParamPtr(int t) const {
  if (t < MAPT_PARAM || t >= MAPT_PARAM_END) return nullptr;
  int x = t - MAPT_PARAM, fi = x % 256, l = (x / 256) % 8, pad = (x / 2048) % 64, e = x / (2048 * 64);
  if (fi >= kNumFields || kFields[fi].kind != 1 || e >= kEngines || pad >= Engine::kPads || l >= Pad::kLayers) return nullptr;
  PadParams& pp = const_cast<Plugin*>(this)->engs[e].pads[pad].layerP(l);
  return (int*)((char*)&pp + kFields[fi].off);
}
int Plugin::intFieldCount(int t) const {
  int* ip = intParamPtr(t);
  if (!ip) return 0;
  int fi = (t - MAPT_PARAM) % 256;
  const char* k = kFields[fi].key;
  if (!strcmp(k, "fsub2")) {   // the filter's types: as many as its algorithm has
    const PadParams* pp = (const PadParams*)((const char*)ip - kFields[fi].off);
    return Max(1, FilterTypeCount(Clamp(pp->filterAlg, 0, FALG_COUNT - 1)));
  }
  return Max(1, (int)lroundf(kFields[fi].hi - kFields[fi].lo) + 1);
}
// 9.29: two effect slots swapped places: their TransMod routes, mappings and Pad FX graphs follow them
void Plugin::fxSlotsSwapped(const FxChain* ch, int xkind, int e, int ca, int cb, int s1, int s2) {
  auto sw = [&](int slot) { return slot == s1 ? s2 : slot == s2 ? s1 : slot; };
  if (xkind == XK_AUX || xkind == XK_MASTER)   // 10.8: their routes are the global ones
    for (int k = 0; k < kXRoutes; k++) {
      XRoute& r = gxr[k];
      if (r.src <= MS_NONE || r.kind != xkind || r.par < XP_FX0 || (xkind == XK_AUX && r.a != ca)) continue;
      int slot = (r.par - XP_FX0) / kXFxPars, i = (r.par - XP_FX0) % kXFxPars;
      r.par = (short)(XP_FX0 + sw(slot) * kXFxPars + i);
    }
  else if (xkind != XK_NONE && e >= 0 && e < kEngines)
    for (int k = 0; k < kXRoutes; k++) {
      XRoute& r = engs[e].xr[k];
      if (r.src <= MS_NONE || r.kind != xkind || r.par < XP_FX0) continue;
      if (xkind != XK_ENGINE && (r.a != ca || (xkind == XK_LAYER && r.b != cb))) continue;
      int slot = (r.par - XP_FX0) / kXFxPars, i = (r.par - XP_FX0) % kXFxPars;
      r.par = (short)(XP_FX0 + sw(slot) * kXFxPars + i);
    }
  int code = -1;   // the chain's number in the mapping targets
  for (int c = 0; c < kFxChains && code < 0; c++) {
    int kind, ee, pad, l;
    DecodeChain(c, &kind, &ee, &pad, &l);
    const FxChain* x = kind == 0 ? &const_cast<Engine&>(engs[ee]).pads[pad].layerFx(l) : kind == 1 ? &engs[ee].pads[pad].pfx
                       : kind == 2 ? &mix.ech[ee].fx : kind == 3 ? &mix.aux[ee].fx : &mix.master.fx;
    if (x == ch) code = c;
  }
  if (code >= 0)
    for (int k = 0; k < nMaps; k++) {
      int t = maps[k].target;
      if (t < MAPT_FX || t >= MAPT_FX_END || (t - MAPT_FX) / 96 != code) continue;
      int f = (t - MAPT_FX) % 96, slot = f / 16, i = f % 16;
      if (i == 15) continue;   // the chain's Mix
      maps[k].target = MAPT_FX + code * 96 + sw(slot) * 16 + i;
    }
  if (xkind == XK_PAD && e >= 0 && e < kEngines)
    for (int i = 0; i < Sequencer::kPatterns; i++)
      for (Pattern::PfxGraph& g : seqs[e].pats[i].pfxg) {
        if (!g.lane || g.row != ca) continue;
        int lane = LANE_PFX1 + g.lane - 1;
        g.lane = (u8)(1 + LanePfx(sw(PfxLaneSlot(lane)), PfxLaneParam(lane)) - LANE_PFX1);
      }
}

// 10.19: an effect's own knob (not Input / Mix / Output): its definition - a controller moves the knob's travel
const FxParamDef* Plugin::fxKnobDef(int t) const {
  if (t < MAPT_FX || t >= MAPT_FX_END) return nullptr;
  int x = t - MAPT_FX, c = x / 96, f = x % 96, kind, e, pad, l;
  if (f % 16 >= kFxParams) return nullptr;
  DecodeChain(c, &kind, &e, &pad, &l);
  Plugin* me = const_cast<Plugin*>(this);
  const FxChain& ch = kind == 0 ? me->engs[e].pads[pad].layerFx(l) : kind == 1 ? me->engs[e].pads[pad].pfx : kind == 2 ? me->mix.ech[e].fx
                      : kind == 3 ? me->mix.aux[e].fx : me->mix.master.fx;
  const FxSlot& sl = ch.s[Clamp(f / 16, 0, FxChain::kSlots - 1)];
  if (sl.type == FX_NONE) return nullptr;
  const FxDef& d = FxInfo(sl.type);
  return f % 16 < d.nParams ? &d.p[f % 16] : nullptr;
}
float* Plugin::paramPtr(int t) const {
  Plugin* me = const_cast<Plugin*>(this);
  if (t >= MAPT_PARAM && t < MAPT_PARAM_END) {
    int x = t - MAPT_PARAM, fi = x % 256, l = (x / 256) % 8, pad = (x / 2048) % 64, e = x / (2048 * 64);
    if (fi >= kNumFields || kFields[fi].kind != 0 || e >= kEngines || pad >= Engine::kPads || l >= Pad::kLayers) return nullptr;
    PadParams& pp = me->engs[e].pads[pad].layerP(l);
    return (float*)((char*)&pp + kFields[fi].off);
  }
  if (t >= MAPT_FX && t < MAPT_FX_END) {
    int x = t - MAPT_FX, c = x / 96, f = x % 96, kind, e, pad, l;
    DecodeChain(c, &kind, &e, &pad, &l);
    FxChain& ch = kind == 0 ? me->engs[e].pads[pad].layerFx(l) : kind == 1 ? me->engs[e].pads[pad].pfx : kind == 2 ? me->mix.ech[e].fx
                  : kind == 3 ? me->mix.aux[e].fx : me->mix.master.fx;
    return FxFieldPtr(ch, f);
  }
  if (t >= MAPT_GCH && t < MAPT_GCH_END) {
    int x = t - MAPT_GCH, c = x / 8, f = x % 8;
    GlobalChan& g = c < kEngines ? me->mix.ech[c] : c < kEngines + kAuxes ? me->mix.aux[c - kEngines] : me->mix.master;
    if (f == 0) return &g.level;
    if (f == 1) return &g.pan;
    if (f == 2) return &g.pitch;
    if (f < 3 + kAuxes) return &g.send[f - 3];
    return nullptr;
  }
  if (t >= MAPT_MOD && t < MAPT_MOD_END) {
    int x = t - MAPT_MOD, sl = x / 32 % 16, k = x % 32;   // (9.29: the slots are global; older targets named an engine too)
    if (k >= kModSlotParams) return nullptr;
    return &me->modBank.s[sl].p[k];
  }
  return nullptr;
}
bool Plugin::FocusableTarget(int t) {
  if (t >= MAPT_ENGINE1 && t < MAPT_ENGINE1 + kEngines) return true;
  if (t >= MAPT_EMUTE1 && t < MAPT_ESOLO1 + kEngines) return true;
  if (t >= MAPT_PARAM && t < MAPT_PARAM_END) return true;
  if (t >= MAPT_ESET && t < MAPT_ESET_END) return true;   // 9.79
  if (t >= MAPT_FX && t < MAPT_FX_END) { int kind, e, pad, l; DecodeChain((t - MAPT_FX) / 96, &kind, &e, &pad, &l); return kind <= 2; }
  if (t >= MAPT_GCH && t < MAPT_GCH_END) return (t - MAPT_GCH) / 8 < kEngines;
  return false;   // (9.29: the TransMod slots are global)
}
int Plugin::focusTarget(int t) const {
  int e = Clamp(cur, 0, kEngines - 1), pad = Clamp(selPad, 0, 63), l = Clamp(focusLayer, 0, Pad::kLayers - 1);
  if (t >= MAPT_ENGINE1 && t < MAPT_ENGINE1 + kEngines) return MAPT_ENGINE1 + e;
  if (t >= MAPT_EMUTE1 && t < MAPT_EMUTE1 + kEngines) return MAPT_EMUTE1 + e;
  if (t >= MAPT_ESOLO1 && t < MAPT_ESOLO1 + kEngines) return MAPT_ESOLO1 + e;
  if (t >= MAPT_ESET && t < MAPT_ESET_END) return MAPT_ESET + e * 128 + (t - MAPT_ESET) % 128;   // 9.79
  if (t >= MAPT_PARAM && t < MAPT_PARAM_END) {
    int fi = (t - MAPT_PARAM) % 256;
    // 9.79: a pad's own settings (its strip, Mute, Solo) live in its first layer's
    if (fi < kNumFields && PadLevelKey(kFields[fi].key)) l = 0;   // (10.19: Layer Play Mode and V-to-A too - the one list)
    return MAPT_PARAM + ((e * 64 + pad) * 8 + l) * 256 + fi;
  }
  if (t >= MAPT_FX && t < MAPT_FX_END) {
    int x = t - MAPT_FX, f = x % 96, kind, e0, p0, l0;
    DecodeChain(x / 96, &kind, &e0, &p0, &l0);
    if (kind > 2) return t;
    return MAPT_FX + EncodeChain(kind, e, pad, l) * 96 + f;
  }
  if (t >= MAPT_GCH && t < MAPT_GCH_END) { int x = t - MAPT_GCH; return x / 8 < kEngines ? MAPT_GCH + e * 8 + x % 8 : t; }
  return t;
}

// pattern recording: hand-played hits land on the current pattern's steps (Quantize = nearest step, else the Shift graph keeps
// the offset); Retro record writes the hits of the last pattern length even when Record was off
// 9.24: a learned controller moved since the last block: its value goes into the graph at the step being played
void Plugin::recordGraphs(double beat) {
  for (int k = 0; k < nGmaps; k++) {
    GraphMap& g = gmaps[k];
    if (!g.fresh || g.val < 0) continue;
    g.fresh = false;
    Sequencer& q = seqs[Clamp(g.e, 0, kEngines - 1)];
    Pattern& P = q.pats[Clamp(q.current, 0, Sequencer::kPatterns - 1)];
    if (P.trackLocked(g.pad) || !q.held || !q.power) continue;
    double sb = q.stepBeats();
    long gi = (long)floor((beat - q.origin) / sb + 1e-9);
    int tl = P.tlen(g.pad);
    int st = (int)(((gi % tl) + tl) % tl);
    if (g.lane == LANE_VEL) { if (P.vel[g.pad][st]) P.vel[g.pad][st] = (u8)Clamp(g.val, 1, 127); }
    else P.set(g.lane, g.pad, st, LaneFromCC(g.lane, g.val));
  }
}

void Plugin::recordHits(double beatEnd) {
  int retro = AtomicLoad(&retroReq);
  if (retro) AtomicStore(&retroReq, 0);
  for (int e = 0; e < kEngines; e++) {
    Engine& en = engs[e];
    Sequencer& q = seqs[e];
    int head = en.recHead;
    int from = recRead[e];
    if (song.on && !retro) { recRead[e] = head; continue; }   // Song mode: Record is for the song
    if (((eraseMidi >> e & 1) || (eraseGui && e == cur)) && !retro) { recRead[e] = head; continue; }   // 9.27: erasing, not recording
    if (retro) from = Max(Max(head - Engine::kRecHits, 0), runHead[e]);   // 9.53 (as designed): this run's hits only
    else if (!recOn) { recRead[e] = head; continue; }
    recRead[e] = head;
    if (head - from > Engine::kRecHits) from = head - Engine::kRecHits;
    Pattern& P = q.pats[Clamp(q.current, 0, Sequencer::kPatterns - 1)];
    if (P.locked) continue;   // 9.24: a locked pattern records nothing
    double sb = q.stepBeats();
    int L = Clamp(P.length, 1, Pattern::kMaxSteps);
    double patBeats = sb * L;
    // 9.24: Retro takes the last pattern cycle that has hits in it (not just the last cycle played)
    double cyc0 = -1e300, cyc1 = 1e300;
    if (retro) {
      double last = -1e300;
      for (int k = from; k < head; k++) {
        const Engine::RecHit& h = en.recHits[k % Engine::kRecHits];
        if (h.pad >= 0 && h.pad < Pattern::kRows && h.beat <= beatEnd) last = Max(last, h.beat);
      }
      if (last < -1e299) continue;
      double c = floor((last - q.origin) / sb + 0.5) * sb;   // its step's time (a hit played a little early is in the next step)
      cyc0 = q.origin + floor(c / patBeats) * patBeats - sb * 0.5;
      cyc1 = cyc0 + patBeats;
    }
    for (int k = from; k < head; k++) {
      const Engine::RecHit& h = en.recHits[k % Engine::kRecHits];
      if (retro && (h.beat < cyc0 || h.beat >= cyc1)) continue;
      if (h.pad < 0 || h.pad >= Pattern::kRows) continue;
      if (P.trackLocked(h.pad)) continue;
      double x = (h.beat - q.origin) / sb;
      double gst = floor(x + 0.5);
      double off = x - gst;
      int tl = P.tlen(h.pad);   // 9.24: a track with its own length (polymeter) takes the hit at its own step
      long gi = (long)gst;
      int st = (int)(((gi % tl) + tl) % tl);
      P.vel[h.pad][st] = (u8)Clamp(h.vel, 1, 127);
      P.remixClaim(h.pad, st);   // 9.98: Remix takes the step from the other tracks (it no longer filters the playback)
      if (!recQuant) P.set(LANE_SHIFT, h.pad, st, Clamp((int)lround(off * 100), -100, 100));
      if (h.pitch != -999) {   // 9.24: Chromatic pads write the pitch graphs
        int oc = h.pitch / 12, co = h.pitch - oc * 12;
        P.set(LANE_OCTAVE, h.pad, st, oc);
        P.set(LANE_COARSE, h.pad, st, co);
        P.set(LANE_FINE, h.pad, st, 0);
      }
    }
  }
}

// ---------------------------------------------------------------- engines: copy / reset (main thread)
void Plugin::copyEngine(Engine& d, Sequencer& dq, Engine& s, Sequencer& sq) {
  int ep = AtomicLoad(&engs[0].epoch);
  for (int i = 0; i < Engine::kPads; i++) {
    d.clearPad(i);
    for (int l = 0; l < Pad::kLayers; l++) {
      d.pads[i].layerP(l) = s.pads[i].layerP(l);
      d.setLayerSample(i, l, s.pads[i].layerSample(l));
      d.pads[i].layerMissing(l) = s.pads[i].layerMissing(l);
      memcpy(d.pads[i].missMk[l], s.pads[i].missMk[l], sizeof d.pads[i].missMk[l]);
    }
    auto cp = [&](FxChain& dc, FxChain& sc) {
      for (int k = 0; k < FxChain::kSlots; k++) {
        FxSetType(dc.s[k], sc.s[k].type, sr, engs[0].fxGy, ep);
        dc.s[k].active = sc.s[k].active; dc.s[k].trim = sc.s[k].trim; dc.s[k].mix = sc.s[k].mix; dc.s[k].level = sc.s[k].level;
        memcpy(dc.s[k].p, sc.s[k].p, sizeof(sc.s[k].p));
      }
      dc.power = sc.power;
      dc.mix = sc.mix;
    };
    for (int l = 0; l < Pad::kLayers; l++) cp(d.pads[i].layerFx(l), s.pads[i].layerFx(l));
    cp(d.pads[i].pfx, s.pads[i].pfx);
  }
  for (int i = 0; i < Sequencer::kPatterns; i++) dq.pats[i] = sq.pats[i];
  dq.current = sq.current;
  dq.swingOn = sq.swingOn;
  dq.swingDepth = sq.swingDepth;
  dq.swingTpl = sq.swingTpl;
  memcpy(dq.swingT, sq.swingT, sizeof dq.swingT);
  memcpy(dq.swingName, sq.swingName, sizeof dq.swingName);
  memcpy(dq.trackCol, sq.trackCol, sizeof dq.trackCol);
  dq.tmNum = sq.tmNum;
  dq.tmDen = sq.tmDen;
  dq.power = sq.power;
  for (int k = 0; k < kXRoutes; k++) {   // channel routes come along (the source engine's own channel becomes this one's)
    d.xr[k] = s.xr[k];
    if (d.xr[k].kind == XK_ENGINE) d.xr[k].a = (unsigned char)d.index;
  }
}
void Plugin::resetEngine(int e) {
  Engine& d = engs[e];
  Sequencer& q = seqs[e];
  int ep = AtomicLoad(&engs[0].epoch);
  for (int i = 0; i < Engine::kPads; i++) {
    d.clearPad(i);
    d.pads[i].p = PadParams();
    d.pads[i].p.note = 36 + i;
    for (int l = 1; l < Pad::kLayers; l++) d.pads[i].layerP(l) = PadParams();
    for (int l = 0; l < Pad::kLayers; l++)
      for (int k = 0; k < FxChain::kSlots; k++) FxSetType(d.pads[i].layerFx(l).s[k], FX_NONE, sr, engs[0].fxGy, ep);
    for (int k = 0; k < FxChain::kSlots; k++) FxSetType(d.pads[i].pfx.s[k], FX_NONE, sr, engs[0].fxGy, ep);
  }
  for (int i = 0; i < Sequencer::kPatterns; i++) {
    Pattern& P = q.pats[i];
    P.clear();
    P.length = 16;
    P.res = RES_16;
    P.gated = P.restart = P.remix = false;
    P.tempoMod = 5;
  }
  q.current = 0;
  q.swingOn = true;
  q.swingDepth = 0;
  q.setTemplate(0);
  q.tmNum = q.tmDen = 1;
  memset(q.trackCol, 0, sizeof q.trackCol);
  q.power = true;
  engName[e][0] = 0;
  for (int k = 0; k < kXRoutes; k++) d.xr[k] = XRoute();   // (the TransMod slots are global: they stay)
}

// ---------------------------------------------------------------- scenes
void Plugin::snapshotScene(int i) {
  if (i < 0 || i >= kScenes) return;
  Scene& sc = scenes[i];
  sc.used = true;
  for (int e = 0; e < kEngines; e++) {   // a blank pattern goes in with its Pattern power off (as in the design)
    int cp = Clamp(seqs[e].current, 0, Sequencer::kPatterns - 1);
    sc.pat[e] = (signed char)cp;
    sc.power[e] = seqs[e].power && !seqs[e].pats[cp].empty() ? 1 : 0;
  }
}
void Plugin::applyScene(int i, double beat) {
  if (i < 0 || i >= kScenes || !scenes[i].used) return;
  for (int e = 0; e < kEngines; e++) {
    Sequencer& q = seqs[e];
    q.current = Clamp((int)scenes[i].pat[e], 0, Sequencer::kPatterns - 1);
    q.power = scenes[i].power[e] != 0;
    q.held = !q.pats[q.current].gated || sceneKey == i;
    q.origin = q.pats[q.current].restart ? beat : 0;
  }
  sceneSel = i;
}
void Plugin::pushTrig(int kind, int e, double beat, bool rec, bool wrapped) {
  Trig t;
  t.wrapped = wrapped;
  t.kind = (signed char)kind;
  t.engine = (signed char)e;
  t.beat = beat;
  t.rec = rec;
  t.songOn = song.on;
  t.pattern = -1;
  t.power = 0;
  t.phase = 0;
  if (e >= 0 && e < kEngines) {
    Sequencer& q = seqs[e];
    int pat = Clamp(q.current, 0, Sequencer::kPatterns - 1);
    double pl = q.patternBeats(pat);
    t.pattern = (signed char)pat;
    t.power = q.power && q.held && !q.pats[pat].empty() ? 1 : 0;   // (9.31: a released Gated pattern isn't playing)
    t.phase = pl > 0 ? fmod(beat - q.origin, pl) : 0;
    if (t.phase < 0) t.phase += pl;
    logPat[e] = q.current;
    logPow[e] = q.power;
  }
  int h = AtomicLoad(&trigHead);
  trigs[h % kTrigs] = t;
  AtomicStore(&trigHead, h + 1);
}
// 9.23: the scene's slot / MIDI note was let go: its Gated patterns stop
void Plugin::releaseScene(int i, double beat, bool rec) {
  if (i < 0 || i >= kScenes || !scenes[i].used) return;
  for (int e = 0; e < kEngines; e++) {
    Sequencer& q = seqs[e];
    if (q.current == scenes[i].pat[e] && q.pats[q.current].gated && q.held) {
      q.held = false;
      if (beat >= 0 && (!song.on || recLive[e])) pushTrig(TRIG_SWITCH, e, beat, rec);   // 9.31: recorded / Retro parts end here
    }
  }
}
const char* Plugin::engineName(int e, char* buf) const {
  if (engName[e][0]) return engName[e];
  sprintf(buf, "Engine %d", e + 1);
  return buf;
}

// ---------------------------------------------------------------- host requests
static void CopyStr(void* dst, const char* src, int max) {
  char* d = (char*)dst;
  int i = 0;
  for (; src[i] && i < max - 1; i++) d[i] = src[i];
  d[i] = 0;
}

VstIntPtr Plugin::dispatch(VstInt32 op, VstInt32 idx, VstIntPtr val, void* ptr, float opt) {
  switch (op) {
    case effOpen: return 0;
    case effClose: destroy(); return 1;
    case effSetSampleRate: setRate(opt); return 0;
    case effSetBlockSize: blockSize = (int)val; return 0;
    case effMainsChanged:
      if (!val) stopVoices();
      return 0;
    case effGetParamName: paramName(idx, (char*)ptr, 32); return 0;
    case effGetParamLabel: paramLabel(idx, (char*)ptr, 8); return 0;
    case effGetParamDisplay: paramDisplay(idx, (char*)ptr, 8); return 0;
    case effCanBeAutomated: return 1;
    case effGetProgramName: CopyStr(ptr, "Default", 24); return 0;
    case effGetProgramNameIndexed: CopyStr(ptr, "Default", 24); return 1;
    case effGetEffectName: CopyStr(ptr, PLUG_NAME, 32); return 1;
    case effGetVendorString: CopyStr(ptr, PLUG_VENDOR, 64); return 1;
    case effGetProductString: CopyStr(ptr, PLUG_NAME, 64); return 1;
    case effGetVendorVersion: return PLUG_VERSION;
    case effGetVstVersion: return 2400;
    case effGetPlugCategory: return kPlugCategSynth;
    case effGetTailSize: return 0;
    case effGetNumMidiInputChannels: return 16;
    case effGetNumMidiOutputChannels: return 0;
    case effCanDo: {
      const char* s = (const char*)ptr;
      if (!s) return 0;
      if (!strcmp(s, "receiveVstEvents") || !strcmp(s, "receiveVstMidiEvent") || !strcmp(s, "receiveVstTimeInfo")) return 1;
      if (!strcmp(s, "sendVstEvents") || !strcmp(s, "sendVstMidiEvent")) return 1;   // MAPPING: Send Note / Send CC
      return 0;
    }
    case effGetOutputProperties: {
      if (idx < 0 || idx >= 2 || !ptr) return 0;
      VstPinProperties* pp = (VstPinProperties*)ptr;
      memset(pp, 0, sizeof(*pp));
      CopyStr(pp->label, idx == 0 ? "Main L" : "Main R", 64);
      CopyStr(pp->shortLabel, idx == 0 ? "L" : "R", 8);
      pp->flags = kVstPinIsActive | kVstPinIsStereo;
      return 1;
    }
    case effProcessEvents: {
      VstEvents* ev = (VstEvents*)ptr;
      if (!ev) return 0;
      for (int i = 0; i < ev->numEvents; i++) {
        VstEvent* e = ev->events[i];
        if (!e || e->type != kVstMidiType) continue;
        VstMidiEvent* m = (VstMidiEvent*)e;
        midiIn((int)m->deltaFrames, (u8)m->midiData[0], (u8)m->midiData[1], (u8)m->midiData[2]);
      }
      sortMidiIn();
      return 1;
    }
    case effGetChunk:
      { UiHold hold(editor); chunk = save(); }   // 10.45
      *(void**)ptr = (void*)chunk.c();
      return chunk.len + 1;
    case effSetChunk: {
      if (!ptr || val <= 0) return 0;
      Str t;
      t.set((const char*)ptr, (int)val);
      HostLoad hl(this);   // 10.45: audio paused, the window held, not told back
      return load(t.c()) ? 1 : 0;
    }
    case effEditGetRect: {
      static ERect r;      // must stay valid after returning (hosts read it later)
      int w = editor ? editor->w : 1100, h = editor ? editor->h : 700;
      r.top = 0;
      r.left = 0;
      r.bottom = (short)h;
      r.right = (short)w;
      *(ERect**)ptr = &r;
      return 1;
    }
    case effEditOpen: {
      char prod[256] = {0}, vend[256] = {0};
      if (hif) hif->names(prod, vend);
      prod[255] = vend[255] = 0;
      HeistLog("Heist %d.%d window opened in %s (%s)", HEIST_VER_MAJOR, HEIST_VER_MINOR, prod[0] ? prod : "?", vend[0] ? vend : "?");
      return editor && editor->open(ptr) ? 1 : 0;
    }
    case effEditClose: if (editor) editor->close(); return 0;
    case effEditKeyDown: return editor && editor->key(idx, (int)val, (int)opt, true) ? 1 : 0;   // 9.42
    case effEditKeyUp: return editor && editor->key(idx, (int)val, (int)opt, false) ? 1 : 0;
    case effEditIdle: editorIdle(); return 0;
    case effIdle:
      for (int e = 0; e < kEngines; e++) engs[e].idle();
      return 0;
  }
  return 0;
}

// ---------------------------------------------------------------- 10.27: shared by every plug-in format
void Plugin::destroy() {
  if (editor) { editor->close(); delete editor; editor = nullptr; }
  if (metroBar) delete metroBar;
  if (metroBeat && metroBeat != metroBar) delete metroBeat;
  metroBar = metroBeat = nullptr;
  for (int e = 0; e < kEngines; e++) engs[e].shutdown();
  mix.shutdown();
  free(bus);
  bus = nullptr;
  fx.object = nullptr;
  delete hif;
  hif = nullptr;
  delete this;
}
void Plugin::setRate(double rate) {
  sr = rate > 0 ? rate : 44100;
  for (int e = 0; e < kEngines; e++) engs[e].setRate(sr);
  rebuildFx();
}
void Plugin::stopVoices() { for (int e = 0; e < kEngines; e++) engs[e].allNotesOff(); AtomicStore(&liveResetReq, 1); }
void Plugin::editorIdle() {
  if (editor) editor->idle();
  for (int e = 0; e < kEngines; e++) engs[e].idle();
}
void Plugin::midiIn(int delta, u8 st, u8 d1, u8 d2) {
  if (nev >= 1024) return;
  if (st != 0xFE && st != 0xF8) {
    midiInFlash++;   // 9.27: the MIDI indicator
    int h = AtomicLoad(&midiLogHead);   // 9.87: the MIDI console's log
    midiLog[h % kMidiLog] = st | ((u32)(d1 & 0x7F) << 8) | ((u32)(d2 & 0x7F) << 16);
    AtomicStore(&midiLogHead, h + 1);
  }
  Ev& o = evs[nev++];
  o.delta = Max(0, delta);
  o.st = st;
  o.d1 = d1 & 0x7F;
  o.d2 = d2 & 0x7F;
}
// keep them sorted (hosts normally send them sorted already)
// 10.45: a block played as silence during a load: its new notes are dropped (they would all sound at once after it), the
// releases kept - note-offs, sustain, all notes / sound off - at the start of the next block, in the order they came
void Plugin::pausedMidi() {
  int k = 0;
  for (int i = 0; i < nev; i++) {
    const Ev& e = evs[i];
    int t = e.st & 0xF0;
    bool off = t == 0x80 || (t == 0x90 && e.d2 == 0) || (t == 0xB0 && (e.d1 == 64 || e.d1 == 120 || e.d1 == 123));
    if (off) { evs[k] = e; evs[k].delta = 0; k++; }
  }
  nev = k;
}
void Plugin::sortMidiIn() {
  for (int i = 1; i < nev; i++)
    for (int j = i; j > 0 && evs[j].delta < evs[j - 1].delta; j--) Swap(evs[j], evs[j - 1]);
}

// a parameter's name, unit and value text (the VST2 lengths kept: the same names in every format)
void Plugin::paramName(int idx, char* out, int max) {
  if (!out || max <= 0) return;
  out[0] = 0;
  if (idx >= PARAM_HOST1 && idx < PARAM_MASTER) {   // 9.27: the pool: named after the control bound to it
    int k = idx - PARAM_HOST1, j = 0;
    while (j < nMaps && maps[j].host != k) j++;
    if (j < nMaps) { char nm[48], pth[72]; mapTargetName(maps[j].target, nm, pth); for (char *a = nm, *b = nm;; a++) { if (*a != ' ') *b++ = *a; if (!*a) break; } CopyStr(out, nm, Min(max, 8)); }   // (9.57: as designed - "VoiceGa")
    else CopyStr(out, Str::fmt("Host %d", k + 1).c(), Min(max, 32));
  } else if (idx == PARAM_MASTER) CopyStr(out, "Master", Min(max, 32));
  else if (idx >= PARAM_MACRO1 && idx < PARAM_MACRO1 + 4) {
    int m = idx - PARAM_MACRO1;
    CopyStr(out, macroName[m][0] ? macroName[m] : Str::fmt("Macro %d", m + 1).c(), Min(max, 32));
  }
}
void Plugin::paramLabel(int idx, char* out, int max) {
  if (!out || max <= 0) return;
  out[0] = 0;
  if (idx == PARAM_MASTER) CopyStr(out, "dB", Min(max, 8));
  else if (idx >= PARAM_MACRO1 && idx < PARAM_MACRO1 + 4) CopyStr(out, "%", Min(max, 8));
}
void Plugin::paramDisplay(int idx, char* out, int max) {
  if (!out || max <= 0) return;
  out[0] = 0;
  if (idx == PARAM_MASTER) {
    float db = FaderPosToDb(params[PARAM_MASTER], 2.f);
    CopyStr(out, db <= kDbOff ? "-inf" : Str::fmt("%.1f", db).c(), Min(max, 8));
  } else if (idx >= PARAM_MACRO1 && idx < PARAM_MACRO1 + 4) CopyStr(out, Str::fmt("%d", (int)lroundf(params[idx] * 100)).c(), Min(max, 8));
  else if (idx >= PARAM_HOST1 && idx < PARAM_TOTAL) CopyStr(out, Str::fmt("%d", (int)lroundf(fx.getParameter(&fx, idx) * 100)).c(), Min(max, 8));
}

// ---------------------------------------------------------------- VST2 entry point
struct Vst2Host : HostIf {   // 10.27: the VST2 host behind the doorway (exactly the calls made before)
  audioMasterCallback cb;
  AEffect* fx;
  Vst2Host(audioMasterCallback c, AEffect* f) : cb(c), fx(f) {}
  VstTimeInfo* time(VstInt32 flags) override { return (VstTimeInfo*)cb(fx, audioMasterGetTime, 0, flags, nullptr, 0); }
  void midiOut(VstEvents* ev) override { cb(fx, audioMasterProcessEvents, 0, 0, ev, 0); }
  void beginEdit(int i) override { cb(fx, audioMasterBeginEdit, i, 0, nullptr, 0); }
  void endEdit(int i) override { cb(fx, audioMasterEndEdit, i, 0, nullptr, 0); }
  void automate(int i, float v) override { cb(fx, audioMasterAutomate, i, 0, nullptr, v); }
  void paramsChanged() override { cb(fx, audioMasterUpdateDisplay, 0, 0, nullptr, 0); }
  void sizeWindow(int w, int h) override { cb(fx, audioMasterSizeWindow, w, h, nullptr, 0); }
  void names(char* prod, char* vend) override {
    cb(fx, audioMasterGetProductString, 0, 0, prod, 0);
    cb(fx, audioMasterGetVendorString, 0, 0, vend, 0);
  }
};
static AEffect* CreatePlugin(audioMasterCallback host) {
  if (!host || !host(nullptr, audioMasterVersion, 0, 0, nullptr, 0)) return nullptr;
  Plugin* p = new Plugin();
  p->host = host;
  p->hif = new Vst2Host(host, &p->fx);
  p->init();
  return &p->fx;
}

VST_EXPORT AEffect* VSTPluginMain(audioMasterCallback host) { return CreatePlugin(host); }
// older hosts look for an entry point called "main"
#ifndef HEIST_NO_MAIN_ALIAS
VST_EXPORT AEffect* main_plugin(audioMasterCallback host) __asm__("main");
VST_EXPORT AEffect* main_plugin(audioMasterCallback host) { return CreatePlugin(host); }
#endif
#ifdef _WIN32
HINSTANCE g_hinst;
extern "C" BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) g_hinst = inst;
  return TRUE;
}
#endif

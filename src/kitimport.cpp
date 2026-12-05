// 9.34: synth drum kits into Heist: each of the 8 drum patches is rendered to a WAV (Documents/Heist/Imported/<kit>/)
// and loaded onto pads 1-8 with its level, pan and mute; the 12 patterns (a-l) go to patterns 1-12 (accents loud,
// fills as hits that play now and then, about once every Fill Rate); swing and step rate come along. Locked pads and
// patterns are kept, like any kit / engine load.
#include "plugin.h"
#include "synthkit.h"
#include "files.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static void SafeName(const char* in, char* out, int cap) {
  int n = 0;
  for (const char* c = in; *c && n < cap - 1; c++) out[n++] = strchr("/\\:*?\"<>|", *c) || (u8)*c < 32 ? '_' : *c;
  while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '.')) n--;
  out[n] = 0;
  if (!n) snprintf(out, cap, "Imported kit");
}

int SynthKitRes(const char* rate) {
  static const struct { const char* s; int r; } m[] = {{"1/4", RES_4}, {"1/4T", RES_4T}, {"1/8", RES_8}, {"1/8T", RES_8T}, {"1/16", RES_16},
                                                      {"1/16T", RES_16T}, {"1/32", RES_32}, {"1/32T", RES_32T}, {"1/64", RES_64}};
  for (auto& e : m) if (!strcmp(e.s, rate)) return e.r;
  return RES_16;
}

bool Plugin::importSynthKit(int e, const SynthKit& k, Str* msg) {
  e = Clamp(e, 0, kEngines - 1);
  char kn[96];
  SafeName(k.name[0] ? k.name : "Imported kit", kn, sizeof kn);
  Str dir = HeistFolder("Imported", true);
  if (dir.empty()) { if (msg) *msg = "No Documents folder to render the sounds into"; return false; }
  dir = JoinPath(dir.c(), kn);
  MakeFolder(dir.c());
  LockKeep* lk = keepLocks(e, true, true);
  Engine& d = engs[e];
  int loaded = 0;
  for (int i = 0; i < k.nVoice && i < 8; i++) {
    if (d.pads[i].p.dlock) continue;   // (kept as it is)
    float *L = nullptr, *R = nullptr, gdb = 0;
    int frames = RenderDrumVoice(k.v[i], 44100, &L, &R, &gdb);
    if (!frames) continue;
    char fn[96];
    SafeName(k.v[i].name[0] ? k.v[i].name : "Drum", fn, sizeof fn);
    Str path = JoinPath(dir.c(), Str::fmt("%s.wav", fn).c());
    for (int j = 0; j < i; j++)   // two sounds with one name: the later one gets its channel number
      if (!strcmp(k.v[j].name, k.v[i].name)) { path = JoinPath(dir.c(), Str::fmt("%s (%d).wav", fn, i + 1).c()); break; }
    bool ok = WriteWav24(path.c(), L, R, frames, 44100);
    free(L);
    free(R);
    if (!ok) continue;
    d.clearPad(i);
    d.pads[i].p = PadParams();
    d.pads[i].p.note = 36 + i;
    if (!loadPadFileTo(e, i, path.c(), 0)) continue;
    PadParams& pp = d.pads[i].p;
    pp.level = Clamp(gdb, -60.f, 12.f);   // (what the render was turned down by, to stay under full scale)
    pp.pan = Clamp(k.v[i].pan / 100.f, -1.f, 1.f);
    pp.mute = k.mute[i] ? 1 : 0;
    pp.choke = CHOKE_SELF;   // a drum channel stops its last hit
    loaded++;
  }
  Sequencer& q = seqs[e];
  int res = SynthKitRes(k.stepRate);
  int pats = 0;
  int fillProb = Clamp((int)lroundf(100.f / Max(1.f, k.fillRate)), 5, 100);
  for (int pi = 0; pi < k.nPat && pi < 12 && pi < Sequencer::kPatterns; pi++) {
    Pattern& P = q.pats[pi];
    if (P.locked) continue;
    const SynthKitPattern& sp = k.pat[pi];
    P.clear();
    P.length = Clamp(sp.length, 1, Pattern::kMaxSteps);
    P.res = res;
    snprintf(P.name, sizeof P.name, "%s %c", k.name[0] ? k.name : "Kit", 'A' + pi);
    for (int c = 0; c < 8; c++)
      for (int s = 0; s < P.length && s < 32; s++) {
        bool t = sp.trig[c][s] == '#', a = sp.acc[c][s] == '#', f = sp.fill[c][s] == '#';
        if (!t && !f) continue;
        P.vel[c][s] = a ? 127 : 100;
        if (!t) P.set(LANE_PROB, c, s, fillProb);   // a fill: plays some of the time
      }
    pats++;
  }
  q.swingDepth = Clamp(k.swing / 100.f, 0.f, 1.f);
  restoreLocks(e, lk);
  snprintf(kitLabel[e], sizeof kitLabel[0], "%s", k.name);
  loadSerial++;   // an undo step in the editor
  if (msg) *msg = Str::fmt("%s: %d sounds, %d patterns (%.0f BPM)", k.name[0] ? k.name : "Kit", loaded, pats, k.tempo);
  return loaded > 0 || pats > 0;
}

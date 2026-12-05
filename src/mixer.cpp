#include "mixer.h"

void Mixer::init() {
  if (!scratch) {
    scratch = (float*)calloc(4 * kMixChunk, sizeof(float));
    tmp = (float*)calloc(2 * kMixChunk, sizeof(float));
  }
}

void Mixer::shutdown() {
  GlobalChan* all[kEngines + kAuxes + 1];
  int n = 0;
  for (int i = 0; i < kEngines; i++) all[n++] = &ech[i];
  for (int i = 0; i < kAuxes; i++) all[n++] = &aux[i];
  all[n++] = &master;
  for (int i = 0; i < n; i++)
    for (int k = 0; k < FxChain::kSlots; k++) { delete all[i]->fx.s[k].dsp; all[i]->fx.s[k].dsp = nullptr; }
  free(scratch);
  free(tmp);
  scratch = tmp = nullptr;
}

static void Gain(float* L, float* R, int n, ChanRun& run, float tl, float tr) {
  if (!run.init) { run.gl = tl; run.gr = tr; run.init = true; }
  float gl = run.gl, gr = run.gr, dl = (tl - gl) / n, dr = (tr - gr) / n;
  float ml = run.meter[0], mr = run.meter[1];
  for (int i = 0; i < n; i++) {
    gl += dl;
    gr += dr;
    L[i] *= gl;
    R[i] *= gr;
    ml = Max(ml, fabsf(L[i]));
    mr = Max(mr, fabsf(R[i]));
  }
  run.gl = tl;
  run.gr = tr;
  run.meter[0] = ml;
  run.meter[1] = mr;
}

static void AddTo(float* dL, float* dR, const float* L, const float* R, int n, float g = 1.f) {
  for (int i = 0; i < n; i++) { dL[i] += L[i] * g; dR[i] += R[i] * g; }
}
static void AddToRamp(float* dL, float* dR, const float* L, const float* R, int n, float g0, float g1) {   // 9.64
  float g = g0, dg = (g1 - g0) / n;
  for (int i = 0; i < n; i++) { g += dg; dL[i] += L[i] * g; dR[i] += R[i] * g; }
}

void Mixer::process(MixBus& b, int n, float** out, int nOut, int off, double tempo) {
  float* L = tmp;
  float* R = tmp + kMixChunk;
  // engine channels
  bool engSolo = false, auxSolo = false;
  for (int e = 0; e < kEngines; e++) engSolo |= ech[e].solo != 0;
  for (int a = 0; a < kAuxes; a++) auxSolo |= aux[a].solo != 0;
  for (int e = 0; e < kEngines; e++) {
    GlobalChan& c = ech[e];
    memcpy(L, b.engIn[e][0], n * sizeof(float));
    memcpy(R, b.engIn[e][1], n * sizeof(float));
    c.fx.process(L, R, n, tempo, scratch);
    bool muted = c.mute || (engSolo && !c.solo);
    const float* xm = c.run.xm;   // TransMod of the engine (9.14)
    float snd[kAuxes];
    float snd0[kAuxes];
    for (int s = 0; s < kAuxes; s++) {
      snd[s] = Clamp(c.send[s] + xm[XP_SEND1 + s], 0.f, 1.f);
      snd0[s] = c.run.sendRun[s] < 0 ? snd[s] : c.run.sendRun[s];   // 9.64: sends glide
      c.run.sendRun[s] = snd[s];
    }
    for (int s = 0; s < kAuxes; s++)
      if ((snd[s] > 0 || snd0[s] > 0) && aux[s].pre && !muted) AddToRamp(b.aux[s][0], b.aux[s][1], L, R, n, snd0[s], snd[s]);
    float bl, br;
    BalancePan(Clamp(c.pan + xm[XP_PAN] * 2.f, -1.f, 1.f), &bl, &br);
    float g = muted ? 0.f : FaderGain(xm[XP_LEVEL] != 0 ? XFaderDb(c.level, xm[XP_LEVEL], 2.f) : c.level);
    Gain(L, R, n, c.run, g * bl, g * br);
    for (int s = 0; s < kAuxes; s++)
      if ((snd[s] > 0 || snd0[s] > 0) && !aux[s].pre) AddToRamp(b.aux[s][0], b.aux[s][1], L, R, n, snd0[s], snd[s]);
    BusAdd(b, c.out == OUT_PARENT ? OUT_MASTER : c.out, 0, L, R, n, nullptr, nullptr);
  }
  // auxes (an Aux can feed a later Aux, not an earlier one)
  for (int a = 0; a < kAuxes; a++) {
    GlobalChan& c = aux[a];
    memcpy(L, b.aux[a][0], n * sizeof(float));
    memcpy(R, b.aux[a][1], n * sizeof(float));
    c.fx.process(L, R, n, tempo, scratch);
    bool muted = c.mute || (auxSolo && !c.solo);
    float g = muted ? 0.f : FaderGain(c.run.xm[XP_LEVEL] != 0 ? XFaderDb(c.level, c.run.xm[XP_LEVEL], 2.f) : c.level);   // (10.8: TransMod)
    Gain(L, R, n, c.run, g, g);
    int o = c.out;
    if (o == OUT_PARENT || (o >= OUT_AUX1 && o - OUT_AUX1 <= a)) o = OUT_MASTER;
    BusAdd(b, o, 0, L, R, n, nullptr, nullptr);
  }
  // master
  memcpy(L, b.master[0], n * sizeof(float));
  memcpy(R, b.master[1], n * sizeof(float));
  master.fx.process(L, R, n, tempo, scratch);
  float g = FaderGain(master.run.xm[XP_LEVEL] != 0 ? XFaderDb(master.level, master.run.xm[XP_LEVEL], 2.f) : master.level);   // (10.8: TransMod)
  Gain(L, R, n, master.run, g, g);
  if (nOut > 0 && out[0]) memcpy(out[0] + off, L, n * sizeof(float));
  if (nOut > 1 && out[1]) memcpy(out[1] + off, R, n * sizeof(float));
  // sub outputs (the VST2 plug-in has 31 sub pairs, like classic; S 32 has nowhere to go)
  for (int k = 0; 2 + 2 * k + 1 < nOut; k++) {
    float* oL = out[2 + 2 * k];
    float* oR = out[3 + 2 * k];
    if (!oL || !oR) continue;
    if (k < kSubOuts && (b.subUsed >> k & 1)) { memcpy(oL + off, b.sub[k][0], n * sizeof(float)); memcpy(oR + off, b.sub[k][1], n * sizeof(float)); }
    else { memset(oL + off, 0, n * sizeof(float)); memset(oR + off, 0, n * sizeof(float)); }
  }
}

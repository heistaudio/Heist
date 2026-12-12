// Heist - the VST3 plug-in format (10.28). The same plug-in as the VST2 and the CLAP: this file only answers the VST3
// host and passes everything to the shared core through the host doorway (HostIf). Nothing about how Heist plays, sounds
// or looks is decided here. One object is the component, the audio processor and the edit controller at once (a
// "single component" plug-in); the identifiers below are the VST3 API's own names.
#include "plugin.h"
#include "files.h"
#include <vst3_c_api.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#define V3_EXPORT extern "C" __declspec(dllexport)
#else
#define V3_EXPORT extern "C" __attribute__((visibility("default")))
#endif

typedef Steinberg_tresult tresult;
#define V3CALL SMTG_STDMETHODCALLTYPE

static const int kV3OutBuses = 32;                       // Master + 31 stereo sub outputs (the VST2's 64 outputs)
static const int kV3CcPerCh = 131;                       // the MIDI controllers a host may map: CC 0-127, aftertouch, pitch bend, program change
static const Steinberg_Vst_ParamID kV3MidiBase = 0x10000; // the hidden MIDI parameters' ids (the host turns MIDI CCs into them)
static const int kV3MidiParams = 16 * kV3CcPerCh;
static const Steinberg_TUID kV3Cid = SMTG_INLINE_UID(0x48656973, 0x74506C75, 0x67696E73, 0x56535433);   // never change it

#define HEIST_STR2(x) #x
#define HEIST_STR(x) HEIST_STR2(x)

static bool V3Same(const Steinberg_TUID a, const Steinberg_TUID b) { return memcmp(a, b, 16) == 0; }
static void V3Str(Steinberg_Vst_String128 dst, const char* src) {   // ASCII text into the host's 16-bit strings
  int i = 0;
  for (; src && src[i] && i < 127; i++) dst[i] = (Steinberg_char16)(unsigned char)src[i];
  dst[i] = 0;
}
static void V3Ascii(char* dst, int max, const Steinberg_char16* src) {
  int i = 0;
  for (; src && src[i] && i < max - 1; i++) dst[i] = src[i] < 128 ? (char)src[i] : '?';
  dst[i] = 0;
}
static void V3Wide(Steinberg_char16* dst, int max, const char* src) {   // ASCII text into a fixed 16-bit field (the factory's class info)
  int i = 0;
  for (; src && src[i] && i < max - 1; i++) dst[i] = (Steinberg_char16)(unsigned char)src[i];
  dst[i] = 0;
}

struct V3Heist;
struct V3View;
struct V3Slot { const void* vtbl; V3Heist* o; };   // one interface of the plug-in object (the vtable first, as the host expects)

// the editor's host-parameter moves, passed to the main thread (one writer: the editor; one reader: the main-thread timer)
struct V3EditQueue {
  enum { kSize = 4096 };
  struct Item { int kind; int idx; float v; };   // kind: 0 value, 1 begin, 2 end
  Item q[kSize];
  unsigned head = 0, tail = 0;   // (AtomicLoad / AtomicStore; they wrap around safely)
  bool push(int kind, int idx, float v) {
    unsigned h = AtomicLoad(&head), t = AtomicLoad(&tail);
    if (h - t >= (unsigned)kSize) return false;
    q[h % kSize] = {kind, idx, v};
    AtomicStore(&head, h + 1u);
    return true;
  }
  bool pop(Item& it) {
    unsigned h = AtomicLoad(&head), t = AtomicLoad(&tail);
    if (t == h) return false;
    it = q[t % kSize];
    AtomicStore(&tail, t + 1u);
    return true;
  }
};

struct V3Heist {
  V3Slot comp, proc, ctrl, midi, ctxReq, timer;
  int refs = 1;
  Plugin* p = nullptr;
  int inits = 0;
  Steinberg_FUnknown* hostCtx = nullptr;
  Steinberg_Vst_IComponentHandler* handler = nullptr;
  Steinberg_Linux_IRunLoop* loop = nullptr;   // (Linux) the host's main-thread run loop, while our timer is in it
  bool loopFromView = false;
#ifdef _WIN32
  UINT_PTR winTimer = 0;
#endif
  V3View* view = nullptr;
  bool viewOpen = false;
  char hostName[128] = {0};
  // this process call (audio thread)
  VstTimeInfo ti;
  bool tiValid = false;
  Steinberg_Vst_IEventList* outEvents = nullptr;
  float* scratch = nullptr;
  int scratchFrames = 0;
  // the host's MIDI controllers as hidden parameters (their last values)
  float ccVal[kV3MidiParams];
  // GUI -> host
  V3EditQueue eq;
  // a parameter the editor is moving (between begin and end edit, and a few blocks after): the host's points for it are
  // the editor's own edits coming back, so they are not applied again (audio thread reads, main thread writes)
  int guiHeld[PARAM_TOTAL];      // 1 while a gesture is open
  int guiGrace[PARAM_TOTAL];     // blocks left after it ended
  bool gestOpen[PARAM_TOTAL];    // (main thread) the gestures sent to the host and not yet ended
  float sentPar[PARAM_TOTAL - PARAM_MASTER];   // Master and the Macros as the host last heard of them
  int rescanReq = 0;
  int processing = 0;
  int pendW = 0, pendH = 0, pendResize = 0;
  bool opening = false;   // 10.77: the editor is opening (its size goes to the host once it is open)
  V3Heist();
  void tick();   // the main thread's housekeeping (the run loop's / Windows' timer)
  void startTimer();
  void stopTimer();
};

// ---------------------------------------------------------------- the host doorway, VST3 side
struct V3HostIf : HostIf {
  V3Heist* o;
  explicit V3HostIf(V3Heist* h) : o(h) {}
  VstTimeInfo* time(VstInt32) override { return o->tiValid ? &o->ti : nullptr; }
  void midiOut(VstEvents* ev) override {
    Steinberg_Vst_IEventList* out = o->outEvents;
    if (!out || !ev) return;
    for (int i = 0; i < ev->numEvents; i++) {
      VstMidiEvent* m = (VstMidiEvent*)ev->events[i];
      if (!m || m->type != kVstMidiType) continue;
      u8 st = (u8)m->midiData[0], d1 = (u8)m->midiData[1] & 0x7F, d2 = (u8)m->midiData[2] & 0x7F;
      Steinberg_Vst_Event e;
      memset(&e, 0, sizeof e);
      e.busIndex = 0;
      e.sampleOffset = Max(0, (int)m->deltaFrames);
      int ch = st & 15;
      switch (st & 0xF0) {
        case 0x90: case 0x80:
          if ((st & 0xF0) == 0x90 && d2 > 0) {
            e.type = Steinberg_Vst_Event_EventTypes_kNoteOnEvent;
            e.Steinberg_Vst_Event_noteOn.channel = (Steinberg_int16)ch;
            e.Steinberg_Vst_Event_noteOn.pitch = (Steinberg_int16)d1;
            e.Steinberg_Vst_Event_noteOn.velocity = d2 / 127.f;
            e.Steinberg_Vst_Event_noteOn.noteId = -1;
          } else {
            e.type = Steinberg_Vst_Event_EventTypes_kNoteOffEvent;
            e.Steinberg_Vst_Event_noteOff.channel = (Steinberg_int16)ch;
            e.Steinberg_Vst_Event_noteOff.pitch = (Steinberg_int16)d1;
            e.Steinberg_Vst_Event_noteOff.velocity = d2 / 127.f;
            e.Steinberg_Vst_Event_noteOff.noteId = -1;
          }
          break;
        case 0xB0: case 0xD0: case 0xE0: case 0xC0:
          e.type = Steinberg_Vst_Event_EventTypes_kLegacyMIDICCOutEvent;
          e.Steinberg_Vst_Event_midiCCOut.channel = (Steinberg_int8)ch;
          if ((st & 0xF0) == 0xB0) { e.Steinberg_Vst_Event_midiCCOut.controlNumber = d1; e.Steinberg_Vst_Event_midiCCOut.value = (Steinberg_int8)d2; }
          else if ((st & 0xF0) == 0xD0) { e.Steinberg_Vst_Event_midiCCOut.controlNumber = Steinberg_Vst_ControllerNumbers_kAfterTouch; e.Steinberg_Vst_Event_midiCCOut.value = (Steinberg_int8)d1; }
          else if ((st & 0xF0) == 0xC0) { e.Steinberg_Vst_Event_midiCCOut.controlNumber = Steinberg_Vst_ControllerNumbers_kCtrlProgramChange; e.Steinberg_Vst_Event_midiCCOut.value = (Steinberg_int8)d1; }
          else { e.Steinberg_Vst_Event_midiCCOut.controlNumber = Steinberg_Vst_ControllerNumbers_kPitchBend; e.Steinberg_Vst_Event_midiCCOut.value = (Steinberg_int8)d1; e.Steinberg_Vst_Event_midiCCOut.value2 = (Steinberg_int8)d2; }
          break;
        default: continue;
      }
      out->lpVtbl->addEvent(out, &e);
    }
  }
  void beginEdit(int i) override { o->eq.push(1, i, 0); }
  void endEdit(int i) override { o->eq.push(2, i, 0); }
  void automate(int i, float v) override {
    if (i >= PARAM_MASTER && i < PARAM_TOTAL) o->sentPar[i - PARAM_MASTER] = v;   // (sent as the editor's edit)
    o->eq.push(0, i, v);
  }
  void paramsChanged() override { AtomicStore(&o->rescanReq, 1); }
  // 10.77 (Windows): the host hears the new size at once (the editor asks from its own tick, on the main thread). It waited for the
  //   timer - on Windows the last message there is, so with the editor busy (playing, a big kit) the host's frame trailed
  //   the window by many frames while it was dragged bigger or smaller: black edges, a slow resize
  void sizeWindow(int w, int h) override;
  void names(char* prod, char* vend) override {
    snprintf(prod, 256, "%s", o->hostName[0] ? o->hostName : "?");
    snprintf(vend, 256, "VST3");
  }
};

// ---------------------------------------------------------------- reference counting, interfaces
static tresult V3CALL V3QueryInterface(void* self, const Steinberg_TUID iid, void** obj);
static Steinberg_uint32 V3CALL V3AddRef(void* self) {
  V3Heist* o = ((V3Slot*)self)->o;
  return (Steinberg_uint32)__atomic_add_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
}
static void V3Free(V3Heist* o);
static Steinberg_uint32 V3CALL V3Release(void* self) {
  V3Heist* o = ((V3Slot*)self)->o;
  int r = __atomic_sub_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
  if (r == 0) V3Free(o);
  return (Steinberg_uint32)Max(0, r);
}
static tresult V3CALL V3QueryInterface(void* self, const Steinberg_TUID iid, void** obj) {
  V3Heist* o = ((V3Slot*)self)->o;
  void* r = nullptr;
  if (V3Same(iid, Steinberg_FUnknown_iid) || V3Same(iid, Steinberg_IPluginBase_iid) || V3Same(iid, Steinberg_Vst_IComponent_iid)) r = &o->comp;
  else if (V3Same(iid, Steinberg_Vst_IAudioProcessor_iid)) r = &o->proc;
  else if (V3Same(iid, Steinberg_Vst_IEditController_iid)) r = &o->ctrl;
  else if (V3Same(iid, Steinberg_Vst_IMidiMapping_iid)) r = &o->midi;
  else if (V3Same(iid, Steinberg_Vst_IProcessContextRequirements_iid)) r = &o->ctxReq;
  else if (V3Same(iid, Steinberg_Linux_ITimerHandler_iid)) r = &o->timer;
  if (!obj) return Steinberg_kInvalidArgument;
  if (!r) { *obj = nullptr; return Steinberg_kNoInterface; }
  V3AddRef(self);
  *obj = r;
  return Steinberg_kResultOk;
}
static V3Heist* O(void* self) { return ((V3Slot*)self)->o; }

// ---------------------------------------------------------------- the main thread's timer
#ifdef _WIN32
static const int kV3MaxTimers = 512;
static struct { UINT_PTR id; V3Heist* o; } gV3Timers[kV3MaxTimers];   // (zeroed: no start-up code needed)
static VOID CALLBACK V3WinTimer(HWND, UINT, UINT_PTR id, DWORD) {
  for (int i = 0; i < kV3MaxTimers; i++) if (gV3Timers[i].id == id && gV3Timers[i].o) { gV3Timers[i].o->tick(); return; }
}
#endif
void V3Heist::startTimer() {
#ifdef _WIN32
  if (winTimer) return;
  winTimer = SetTimer(nullptr, 0, 16, V3WinTimer);
  if (!winTimer) return;
  for (int i = 0; i < kV3MaxTimers; i++) if (!gV3Timers[i].o) { gV3Timers[i].id = winTimer; gV3Timers[i].o = this; return; }
  KillTimer(nullptr, winTimer);   // (no room: no timer rather than one that reaches nobody)
  winTimer = 0;
#else
  if (loop) loop->lpVtbl->registerTimer(loop, (Steinberg_Linux_ITimerHandler*)&timer, 16);
#endif
}
void V3Heist::stopTimer() {
#ifdef _WIN32
  if (!winTimer) return;
  KillTimer(nullptr, winTimer);
  for (int i = 0; i < kV3MaxTimers; i++) if (gV3Timers[i].o == this) { gV3Timers[i].o = nullptr; gV3Timers[i].id = 0; }
  winTimer = 0;
#else
  if (!loop) return;
  loop->lpVtbl->unregisterTimer(loop, (Steinberg_Linux_ITimerHandler*)&timer);
  loop->lpVtbl->release(loop);
  loop = nullptr;
  loopFromView = false;
#endif
}
static void V3CALL V3OnTimer(void* self) { O(self)->tick(); }

struct V3View {
  const Steinberg_IPlugViewVtbl* vtbl;
  int refs = 1;
  V3Heist* o;
  Steinberg_IPlugFrame* frame = nullptr;
  bool attached = false;
};
static void V3ApplyResize(V3Heist* o) {
  if (!AtomicLoad(&o->pendResize)) return;
  AtomicStore(&o->pendResize, 0);
  V3View* v = o->view;
  if (!v || !v->frame || !v->attached) return;
  Steinberg_ViewRect r = {0, 0, o->pendW, o->pendH};
  v->frame->lpVtbl->resizeView(v->frame, (Steinberg_IPlugView*)v, &r);
}
void V3HostIf::sizeWindow(int w, int h) {
  o->pendW = w; o->pendH = h;
  AtomicStore(&o->pendResize, 1);
#ifdef _WIN32   // (Linux: the timer's tick applies it right after the editor's - and the editor may ask from its own thread)
  if (!o->opening) V3ApplyResize(o);
#endif
}
// every gesture still open ends (the editor closed in the middle of a drag, or its end was lost): the host's automation
// for those parameters is applied again a few blocks later
static void V3EndGestures(V3Heist* o) {
  for (int i = 0; i < PARAM_TOTAL; i++) {
    if (o->gestOpen[i] && o->handler) o->handler->lpVtbl->endEdit(o->handler, (Steinberg_Vst_ParamID)i);
    o->gestOpen[i] = false;
    if (AtomicLoad(&o->guiHeld[i])) { AtomicStore(&o->guiHeld[i], 0); AtomicStore(&o->guiGrace[i], 8); }
  }
}
void V3Heist::tick() {
  if (!p) return;
  if (viewOpen) p->editorIdle();
  else for (int e = 0; e < Plugin::kEngines; e++) p->engs[e].idle();
  if (AtomicLoad(&p->dirtyReq)) {   // 10.45: Heist's own change - the host's undo history and "project modified" hear it
    AtomicStore(&p->dirtyReq, 0);
    Steinberg_Vst_IComponentHandler2* h2 = nullptr;
    if (handler && handler->lpVtbl->queryInterface(handler, Steinberg_Vst_IComponentHandler2_iid, (void**)&h2) == Steinberg_kResultOk && h2) {
      h2->lpVtbl->setDirty(h2, 1);
      h2->lpVtbl->release(h2);
    }
  }
  // the editor's host-parameter moves: begin / perform / end edit (on this thread, as the host wants them)
  // (a value with no gesture open - a wheel step, a double-click - goes in a gesture of its own, as the format wants)
  V3EditQueue::Item it;
  while (eq.pop(it)) {
    if (it.idx < 0 || it.idx >= PARAM_TOTAL) continue;
    const Steinberg_Vst_ParamID id = (Steinberg_Vst_ParamID)it.idx;
    if (it.kind == 1) {
      AtomicStore(&guiHeld[it.idx], 1);
      if (handler && !gestOpen[it.idx]) { handler->lpVtbl->beginEdit(handler, id); gestOpen[it.idx] = true; }
    } else if (it.kind == 2) {
      AtomicStore(&guiGrace[it.idx], 8);
      AtomicStore(&guiHeld[it.idx], 0);
      if (handler && gestOpen[it.idx]) handler->lpVtbl->endEdit(handler, id);
      gestOpen[it.idx] = false;
    } else {
      AtomicStore(&guiGrace[it.idx], 8);
      if (!handler) continue;
      const bool own = !gestOpen[it.idx];
      if (own) handler->lpVtbl->beginEdit(handler, id);
      handler->lpVtbl->performEdit(handler, id, it.v);
      if (own) handler->lpVtbl->endEdit(handler, id);
    }
  }
  V3ApplyResize(this);
  if (AtomicLoad(&rescanReq)) {
    AtomicStore(&rescanReq, 0);
    if (handler) handler->lpVtbl->restartComponent(handler, Steinberg_Vst_RestartFlags_kParamTitlesChanged | Steinberg_Vst_RestartFlags_kParamValuesChanged);
  }
}

// ---------------------------------------------------------------- IPluginBase / IComponent
static tresult V3CALL V3Initialize(void* self, Steinberg_FUnknown* context) {
  V3Heist* o = O(self);
  if (o->inits++ > 0) return Steinberg_kResultOk;   // (one object is the component and the controller: hosts may call it twice)
  o->hostCtx = context;
  if (context) {
    context->lpVtbl->addRef(context);
    Steinberg_Vst_IHostApplication* app = nullptr;
    if (context->lpVtbl->queryInterface(context, Steinberg_Vst_IHostApplication_iid, (void**)&app) == Steinberg_kResultOk && app) {
      Steinberg_Vst_String128 nm;
      memset(nm, 0, sizeof nm);
      if (app->lpVtbl->getName(app, nm) == Steinberg_kResultOk) V3Ascii(o->hostName, sizeof o->hostName, nm);
      app->lpVtbl->release(app);
    }
#ifndef _WIN32
    Steinberg_Linux_IRunLoop* rl = nullptr;   // some hosts give the run loop here: the timer runs with the editor closed too
    if (context->lpVtbl->queryInterface(context, Steinberg_Linux_IRunLoop_iid, (void**)&rl) == Steinberg_kResultOk && rl) o->loop = rl;
#endif
  }
  o->p = new Plugin();
  o->p->hif = new V3HostIf(o);
  o->p->init();
  for (int i = PARAM_MASTER; i < PARAM_TOTAL; i++) o->sentPar[i - PARAM_MASTER] = o->p->params[i];
  o->startTimer();
  return Steinberg_kResultOk;
}
static tresult V3CALL V3Terminate(void* self) {
  V3Heist* o = O(self);
  if (o->inits <= 0 || --o->inits > 0) return Steinberg_kResultOk;
  if (o->p) AtomicStore(&o->p->dirtyReq, 0);   // 10.45: (closing: nothing to tell)
  o->tick();   // (the last queued edits)
  V3EndGestures(o);
  o->stopTimer();
  if (o->handler) { o->handler->lpVtbl->release(o->handler); o->handler = nullptr; }
  if (o->hostCtx) { o->hostCtx->lpVtbl->release(o->hostCtx); o->hostCtx = nullptr; }
  if (o->p) { o->p->destroy(); o->p = nullptr; }   // (deletes the doorway too)
  return Steinberg_kResultOk;
}
static tresult V3CALL V3GetControllerClassId(void*, Steinberg_TUID) { return Steinberg_kResultFalse; }   // (the component is its own controller)
static tresult V3CALL V3SetIoMode(void*, Steinberg_Vst_IoMode) { return Steinberg_kResultOk; }
static Steinberg_int32 V3CALL V3GetBusCount(void*, Steinberg_Vst_MediaType type, Steinberg_Vst_BusDirection dir) {
  if (type == Steinberg_Vst_MediaTypes_kAudio) return dir == Steinberg_Vst_BusDirections_kInput ? 1 : kV3OutBuses;
  if (type == Steinberg_Vst_MediaTypes_kEvent) return 1;
  return 0;
}
static tresult V3CALL V3GetBusInfo(void*, Steinberg_Vst_MediaType type, Steinberg_Vst_BusDirection dir, Steinberg_int32 index, Steinberg_Vst_BusInfo* bus) {
  if (!bus) return Steinberg_kInvalidArgument;
  memset(bus, 0, sizeof *bus);
  bus->mediaType = type;
  bus->direction = dir;
  if (type == Steinberg_Vst_MediaTypes_kAudio) {
    if (dir == Steinberg_Vst_BusDirections_kInput) {
      if (index != 0) return Steinberg_kInvalidArgument;
      bus->channelCount = 2;
      V3Str(bus->name, "Sampler In");
      bus->busType = Steinberg_Vst_BusTypes_kMain;   // (the host feeds its track / chain audio only into a main input)
      bus->flags = Steinberg_Vst_BusInfo_BusFlags_kDefaultActive;
      return Steinberg_kResultOk;
    }
    if (index < 0 || index >= kV3OutBuses) return Steinberg_kInvalidArgument;
    bus->channelCount = 2;
    char nm[32];
    if (index == 0) snprintf(nm, sizeof nm, "Main");
    else snprintf(nm, sizeof nm, "Out %d", index + 1);
    V3Str(bus->name, nm);
    bus->busType = index == 0 ? Steinberg_Vst_BusTypes_kMain : Steinberg_Vst_BusTypes_kAux;
    bus->flags = index == 0 ? Steinberg_Vst_BusInfo_BusFlags_kDefaultActive : 0;
    return Steinberg_kResultOk;
  }
  if (type == Steinberg_Vst_MediaTypes_kEvent) {
    if (index != 0) return Steinberg_kInvalidArgument;
    bus->channelCount = 16;
    V3Str(bus->name, dir == Steinberg_Vst_BusDirections_kInput ? "MIDI In" : "MIDI Out");
    bus->busType = Steinberg_Vst_BusTypes_kMain;
    bus->flags = Steinberg_Vst_BusInfo_BusFlags_kDefaultActive;
    return Steinberg_kResultOk;
  }
  return Steinberg_kInvalidArgument;
}
static tresult V3CALL V3GetRoutingInfo(void*, Steinberg_Vst_RoutingInfo*, Steinberg_Vst_RoutingInfo*) { return Steinberg_kNotImplemented; }
static tresult V3CALL V3ActivateBus(void*, Steinberg_Vst_MediaType, Steinberg_Vst_BusDirection, Steinberg_int32, Steinberg_TBool) { return Steinberg_kResultOk; }
static tresult V3CALL V3SetActive(void* self, Steinberg_TBool state) {
  V3Heist* o = O(self);
  if (!state && o->p) { o->p->stopVoices(); o->p->nev = 0; }
  return Steinberg_kResultOk;
}
// the state: the same text as the VST2's chunk
static tresult V3CALL V3SetState(void* self, Steinberg_IBStream* s) {
  V3Heist* o = O(self);
  if (!s || !o->p) return Steinberg_kInvalidArgument;
  Vec<u8> buf;
  static const int kChunk = 65536;
  u8* tmp = (u8*)malloc(kChunk);
  if (!tmp) return Steinberg_kInternalError;
  for (;;) {
    Steinberg_int32 got = 0;
    if (s->lpVtbl->read(s, tmp, kChunk, &got) != Steinberg_kResultOk || got <= 0) break;
    if (got > 0x7fffffff - buf.n || !buf.reserve(buf.n + got)) { free(tmp); return Steinberg_kOutOfMemory; }   // (10.75: no memory - not loaded, not loaded with holes)
    for (int i = 0; i < got; i++) buf.push(tmp[i]);
    if (got < kChunk) break;
  }
  free(tmp);
  if (buf.n <= 0) return Steinberg_kResultFalse;
  Str t;
  t.set((const char*)buf.d, buf.n);
  bool ok;
  { HostLoad hl(o->p); ok = o->p->load(t.c()); }   // 10.45: audio paused, the window held, not told back
  if (!ok) return Steinberg_kResultFalse;
  for (int i = PARAM_MASTER; i < PARAM_TOTAL; i++) o->sentPar[i - PARAM_MASTER] = o->p->params[i];
  AtomicStore(&o->rescanReq, 0);   // (told now, on this - the main - thread: no timer needed)
  if (o->handler) o->handler->lpVtbl->restartComponent(o->handler, Steinberg_Vst_RestartFlags_kParamTitlesChanged | Steinberg_Vst_RestartFlags_kParamValuesChanged);
  else AtomicStore(&o->rescanReq, 1);
  return Steinberg_kResultOk;
}
static tresult V3CALL V3GetState(void* self, Steinberg_IBStream* s) {
  V3Heist* o = O(self);
  if (!s || !o->p) return Steinberg_kInvalidArgument;
  Str t;
  { UiHold hold(o->p->editor); t = o->p->save(); }   // 10.45
  const char* d = t.c();
  int left = t.len, at = 0;
  while (left > 0) {
    Steinberg_int32 w = 0;
    if (s->lpVtbl->write(s, (void*)(d + at), left, &w) != Steinberg_kResultOk || w <= 0) return Steinberg_kResultFalse;
    at += w;
    left -= w;
  }
  return Steinberg_kResultOk;
}
static const Steinberg_Vst_IComponentVtbl kV3CompVtbl = {
  V3QueryInterface, V3AddRef, V3Release, V3Initialize, V3Terminate, V3GetControllerClassId, V3SetIoMode, V3GetBusCount,
  V3GetBusInfo, V3GetRoutingInfo, V3ActivateBus, V3SetActive, V3SetState, V3GetState};

// ---------------------------------------------------------------- IAudioProcessor
static tresult V3CALL V3SetBusArrangements(void*, Steinberg_Vst_SpeakerArrangement* ins, Steinberg_int32 nIn, Steinberg_Vst_SpeakerArrangement* outs, Steinberg_int32 nOut) {
  if (nIn > 1 || nOut > kV3OutBuses) return Steinberg_kResultFalse;
  for (int i = 0; i < nIn; i++) if (!ins || ins[i] != Steinberg_Vst_SpeakerArr_kStereo) return Steinberg_kResultFalse;
  for (int i = 0; i < nOut; i++) if (!outs || outs[i] != Steinberg_Vst_SpeakerArr_kStereo) return Steinberg_kResultFalse;
  return Steinberg_kResultTrue;
}
static tresult V3CALL V3GetBusArrangement(void*, Steinberg_Vst_BusDirection dir, Steinberg_int32 index, Steinberg_Vst_SpeakerArrangement* arr) {
  if (!arr) return Steinberg_kInvalidArgument;
  if (index < 0 || index >= (dir == Steinberg_Vst_BusDirections_kInput ? 1 : kV3OutBuses)) return Steinberg_kInvalidArgument;
  *arr = Steinberg_Vst_SpeakerArr_kStereo;
  return Steinberg_kResultOk;
}
static tresult V3CALL V3CanProcessSampleSize(void*, Steinberg_int32 s) { return s == Steinberg_Vst_SymbolicSampleSizes_kSample32 ? Steinberg_kResultTrue : Steinberg_kResultFalse; }
static Steinberg_uint32 V3CALL V3GetLatency(void*) { return 0; }
static tresult V3CALL V3SetupProcessing(void* self, Steinberg_Vst_ProcessSetup* setup) {
  V3Heist* o = O(self);
  if (!setup || !o->p) return Steinberg_kInvalidArgument;
  if (setup->symbolicSampleSize != Steinberg_Vst_SymbolicSampleSizes_kSample32) return Steinberg_kResultFalse;
  o->p->setRate(setup->sampleRate);
  o->p->blockSize = setup->maxSamplesPerBlock;
  o->p->hostRender = setup->processMode == Steinberg_Vst_ProcessModes_kOffline;   // 10.77
  int need = Max(1, (int)setup->maxSamplesPerBlock);
  if (need > o->scratchFrames) {
    free(o->scratch);
    o->scratch = (float*)calloc((size_t)need * (kV3OutBuses * 2 + 2), sizeof(float));
    o->scratchFrames = o->scratch ? need : 0;
  }
  return o->scratch ? Steinberg_kResultOk : Steinberg_kInternalError;
}
static tresult V3CALL V3SetProcessing(void* self, Steinberg_TBool state) {
  V3Heist* o = O(self);
  AtomicStore(&o->processing, state ? 1 : 0);
  if (!state && o->p) { o->p->stopVoices(); o->p->nev = 0; }   // (notes kept from a flush don't play when audio starts again)
  return Steinberg_kResultOk;
}
// one of the host's MIDI controllers (as a hidden parameter) back into MIDI for the sequencer's input
static void V3MidiParam(V3Heist* o, int k, int at, double v) {
  int ch = k / kV3CcPerCh, cc = k % kV3CcPerCh;
  o->ccVal[k] = (float)v;
  if (AtomicLoad(&o->p->offline)) return;   // (Heist is rendering an export on its own thread: nothing goes in)
  int x = (int)lround(Clamp(v, 0.0, 1.0) * 127.0);
  if (cc < 128) o->p->midiIn(at, (u8)(0xB0 | ch), (u8)cc, (u8)x);
  else if (cc == Steinberg_Vst_ControllerNumbers_kAfterTouch) o->p->midiIn(at, (u8)(0xD0 | ch), (u8)x, 0);
  else if (cc == Steinberg_Vst_ControllerNumbers_kPitchBend) {
    int b = (int)lround(Clamp(v, 0.0, 1.0) * 16383.0);
    o->p->midiIn(at, (u8)(0xE0 | ch), (u8)(b & 127), (u8)(b >> 7));
  } else if (cc == Steinberg_Vst_ControllerNumbers_kCtrlProgramChange) o->p->midiIn(at, (u8)(0xC0 | ch), (u8)x, 0);
}
// the host's parameter changes: Heist's own (as the VST2's: applied before the block) and the MIDI controllers (in time)
static void V3InParams(V3Heist* o, Steinberg_Vst_IParameterChanges* pc, int nSamples) {
  if (!pc) return;
  Plugin* p = o->p;
  int nq = pc->lpVtbl->getParameterCount(pc);
  for (int q = 0; q < nq; q++) {
    Steinberg_Vst_IParamValueQueue* vq = pc->lpVtbl->getParameterData(pc, q);
    if (!vq) continue;
    Steinberg_Vst_ParamID id = vq->lpVtbl->getParameterId(vq);
    int np = vq->lpVtbl->getPointCount(vq);
    if (np <= 0) continue;
    if (id < (Steinberg_Vst_ParamID)PARAM_TOTAL) {
      Steinberg_int32 at = 0;
      Steinberg_Vst_ParamValue v = 0;
      if (vq->lpVtbl->getPoint(vq, np - 1, &at, &v) != Steinberg_kResultOk) continue;
      float fv = (float)Clamp(v, 0.0, 1.0);
      if (AtomicLoad(&o->guiHeld[id]) || AtomicLoad(&o->guiGrace[id]) > 0) continue;   // (the editor is moving it: its own edits coming back)
      p->hostParam((int)id, fv);   // (10.74: waits while an export renders)
      if (id >= (Steinberg_Vst_ParamID)PARAM_MASTER) o->sentPar[id - PARAM_MASTER] = p->params[id];   // (the host knows it; parked: not yet)
    } else if (id >= kV3MidiBase && id < kV3MidiBase + (Steinberg_Vst_ParamID)kV3MidiParams) {
      for (int i = 0; i < np; i++) {
        Steinberg_int32 at = 0;
        Steinberg_Vst_ParamValue v = 0;
        if (vq->lpVtbl->getPoint(vq, i, &at, &v) == Steinberg_kResultOk) V3MidiParam(o, (int)(id - kV3MidiBase), Clamp((int)at, 0, Max(0, nSamples - 1)), v);
      }
    }
  }
}
static void V3InEvents(V3Heist* o, Steinberg_Vst_IEventList* ev) {
  if (!ev || AtomicLoad(&o->p->offline)) return;
  int n = ev->lpVtbl->getEventCount(ev);
  for (int i = 0; i < n; i++) {
    Steinberg_Vst_Event e;
    if (ev->lpVtbl->getEvent(ev, i, &e) != Steinberg_kResultOk) continue;
    int at = Max(0, (int)e.sampleOffset);
    switch (e.type) {
      case Steinberg_Vst_Event_EventTypes_kNoteOnEvent: {
        const Steinberg_Vst_NoteOnEvent& no = e.Steinberg_Vst_Event_noteOn;
        if (no.pitch < 0 || no.pitch > 127) break;
        int ch = no.channel >= 0 && no.channel < 16 ? no.channel : 0;
        int vel = (int)lround(Clamp((double)no.velocity, 0.0, 1.0) * 127.0);
        o->p->midiIn(at, (u8)(0x90 | ch), (u8)no.pitch, (u8)Max(1, vel));
        break;
      }
      case Steinberg_Vst_Event_EventTypes_kNoteOffEvent: {
        const Steinberg_Vst_NoteOffEvent& nf = e.Steinberg_Vst_Event_noteOff;
        if (nf.pitch < 0 || nf.pitch > 127) break;
        int ch = nf.channel >= 0 && nf.channel < 16 ? nf.channel : 0;
        o->p->midiIn(at, (u8)(0x80 | ch), (u8)nf.pitch, (u8)lround(Clamp((double)nf.velocity, 0.0, 1.0) * 127.0));
        break;
      }
      case Steinberg_Vst_Event_EventTypes_kPolyPressureEvent: {
        const Steinberg_Vst_PolyPressureEvent& pp = e.Steinberg_Vst_Event_polyPressure;
        if (pp.pitch < 0 || pp.pitch > 127) break;
        int ch = pp.channel >= 0 && pp.channel < 16 ? pp.channel : 0;
        o->p->midiIn(at, (u8)(0xA0 | ch), (u8)pp.pitch, (u8)lround(Clamp((double)pp.pressure, 0.0, 1.0) * 127.0));
        break;
      }
      default: break;
    }
  }
}
static tresult V3CALL V3Process(void* self, Steinberg_Vst_ProcessData* d) {
  V3Heist* o = O(self);
  Plugin* p = o->p;
  if (!d || !p) return Steinberg_kInvalidArgument;
  int n = d->numSamples;
  AtomicStore(&p->inProcess, 1);   // (before the events are read: an export starting now waits for this block)
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  // the host's transport, as the VST2 time info the core reads
  o->tiValid = false;
  if (Steinberg_Vst_ProcessContext* c = d->processContext) {
    memset(&o->ti, 0, sizeof o->ti);
    o->ti.sampleRate = p->sr;
    o->ti.samplePos = (double)c->projectTimeSamples;
    if (c->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kTempoValid) { o->ti.tempo = c->tempo; o->ti.flags |= kVstTempoValid; }
    if (c->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kProjectTimeMusicValid) { o->ti.ppqPos = c->projectTimeMusic; o->ti.flags |= kVstPpqPosValid; }
    if (c->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kBarPositionValid) { o->ti.barStartPos = c->barPositionMusic; o->ti.flags |= kVstBarsValid; }
    if (c->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kTimeSigValid) {
      o->ti.timeSigNumerator = c->timeSigNumerator;
      o->ti.timeSigDenominator = c->timeSigDenominator;
      o->ti.flags |= kVstTimeSigValid;
    }
    if (c->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kCycleValid) { o->ti.cycleStartPos = c->cycleStartMusic; o->ti.cycleEndPos = c->cycleEndMusic; o->ti.flags |= kVstCyclePosValid; }
    if (c->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kPlaying) o->ti.flags |= kVstTransportPlaying;
    if (c->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kRecording) o->ti.flags |= kVstTransportRecording;
    if (c->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kCycleActive) o->ti.flags |= kVstTransportCycleActive;
    o->tiValid = true;
  }
  const bool offline = AtomicLoad(&p->offline) != 0;
  V3InParams(o, d->inputParameterChanges, n);   // (first: at the same time a controller comes before a note)
  V3InEvents(o, d->inputEvents);
  if (!offline) p->sortMidiIn();
  if (n <= 0) {   // (a parameter flush: no block to play - the notes wait for the next one)
    o->tiValid = false;
    AtomicStore(&p->inProcess, 0);
    return Steinberg_kResultOk;
  }
  for (int i = 0; i < PARAM_TOTAL; i++) if (AtomicLoad(&o->guiGrace[i]) > 0) __atomic_sub_fetch(&o->guiGrace[i], 1, __ATOMIC_ACQ_REL);
  o->outEvents = d->outputEvents;
  // the buffers: Sampler input (stereo), 32 stereo outputs (a bus the host leaves out plays into a spare buffer)
  float* in[2] = {nullptr, nullptr};
  if (d->numInputs > 0 && d->inputs && d->inputs[0].numChannels > 0 && d->inputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32) {
    in[0] = d->inputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32[0];
    in[1] = d->inputs[0].numChannels > 1 ? d->inputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32[1] : in[0];
  }
  float* out[kV3OutBuses * 2];
  bool spare = n > o->scratchFrames;   // (a host breaking its own maximum: nothing to borrow - play silence)
  for (int k = 0; k < kV3OutBuses; k++)
    for (int ch = 0; ch < 2; ch++) {
      float* b = nullptr;
      if (k < d->numOutputs && d->outputs && d->outputs[k].Steinberg_Vst_AudioBusBuffers_channelBuffers32 && ch < d->outputs[k].numChannels)
        b = d->outputs[k].Steinberg_Vst_AudioBusBuffers_channelBuffers32[ch];
      if (!b && !spare) b = o->scratch + (size_t)(k * 2 + ch) * o->scratchFrames;
      out[k * 2 + ch] = b;
    }
  if (spare) {
    for (int k = 0; k < kV3OutBuses * 2; k++) if (out[k]) memset(out[k], 0, sizeof(float) * n);
    if (!offline) p->nev = 0;   // (the block's events go with it, as in a played block)
    AtomicStore(&p->inProcess, 0);
  } else p->hostProcess(in[0] ? in : nullptr, out, kV3OutBuses * 2, n);   // (it uses the block's events and ends the block)
  for (int k = 0; k < d->numOutputs && d->outputs; k++) d->outputs[k].silenceFlags = 0;
  // Master / the Macros moved inside Heist (a MIDI mapping, a preset): the host hears the new value (the format's own
  // way: an output parameter change at the end of the block)
  for (int i = PARAM_MASTER; i < PARAM_TOTAL; i++) {
    float v = p->params[i];
    if (v == o->sentPar[i - PARAM_MASTER]) continue;
    Steinberg_Vst_IParameterChanges* oc = d->outputParameterChanges;
    if (!oc) { AtomicStore(&o->rescanReq, 1); continue; }   // (no list from this host: it re-reads the values on the main thread)
    o->sentPar[i - PARAM_MASTER] = v;
    Steinberg_Vst_ParamID id = (Steinberg_Vst_ParamID)i;
    Steinberg_int32 qi = 0, pi = 0;
    if (Steinberg_Vst_IParamValueQueue* q = oc->lpVtbl->addParameterData(oc, &id, &qi)) q->lpVtbl->addPoint(q, n - 1, v, &pi);
  }
  o->outEvents = nullptr;
  o->tiValid = false;
  return Steinberg_kResultOk;
}
static Steinberg_uint32 V3CALL V3GetTail(void*) { return 0xFFFFFFFFu; }   // (an instrument that plays by itself: never silent for good - the format's infinite tail)
static const Steinberg_Vst_IAudioProcessorVtbl kV3ProcVtbl = {
  V3QueryInterface, V3AddRef, V3Release, V3SetBusArrangements, V3GetBusArrangement, V3CanProcessSampleSize, V3GetLatency,
  V3SetupProcessing, V3SetProcessing, V3Process, V3GetTail};

// ---------------------------------------------------------------- IEditController
static tresult V3CALL V3SetComponentState(void* self, Steinberg_IBStream*) {   // (the same object: the state is in already)
  V3Heist* o = O(self);
  AtomicStore(&o->rescanReq, 0);
  if (o->handler) o->handler->lpVtbl->restartComponent(o->handler, Steinberg_Vst_RestartFlags_kParamTitlesChanged | Steinberg_Vst_RestartFlags_kParamValuesChanged);
  else AtomicStore(&o->rescanReq, 1);
  return Steinberg_kResultOk;
}
static tresult V3CALL V3CtrlSetState(void*, Steinberg_IBStream*) { return Steinberg_kResultOk; }
static tresult V3CALL V3CtrlGetState(void*, Steinberg_IBStream*) { return Steinberg_kResultOk; }
static Steinberg_int32 V3CALL V3GetParameterCount(void*) { return PARAM_TOTAL + kV3MidiParams; }
static tresult V3CALL V3GetParameterInfo(void* self, Steinberg_int32 index, Steinberg_Vst_ParameterInfo* info) {
  V3Heist* o = O(self);
  if (!info || index < 0 || index >= PARAM_TOTAL + kV3MidiParams || !o->p) return Steinberg_kInvalidArgument;
  memset(info, 0, sizeof *info);
  char s[256];
  if (index < PARAM_TOTAL) {
    info->id = (Steinberg_Vst_ParamID)index;
    o->p->paramName(index, s, sizeof s);
    V3Str(info->title, s);
    V3Str(info->shortTitle, s);
    info->defaultNormalizedValue = index == PARAM_MASTER ? FaderDbToPos(0.f, 2.f) : 0.0;
    info->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate;
  } else {
    int k = index - PARAM_TOTAL, ch = k / kV3CcPerCh, cc = k % kV3CcPerCh;
    info->id = kV3MidiBase + (Steinberg_Vst_ParamID)k;
    if (cc < 128) snprintf(s, sizeof s, "MIDI CC %d ch %d", cc, ch + 1);
    else snprintf(s, sizeof s, "MIDI %s ch %d", cc == 128 ? "Aftertouch" : cc == 129 ? "Pitch Bend" : "Program", ch + 1);
    V3Str(info->title, s);
    V3Str(info->shortTitle, s);
    info->defaultNormalizedValue = cc == 129 ? 0.5 : 0.0;
    info->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden;
  }
  return Steinberg_kResultOk;
}
static tresult V3CALL V3ParamToString(void*, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v, Steinberg_Vst_String128 out) {
  char s[64];
  if (id == (Steinberg_Vst_ParamID)PARAM_MASTER) {
    float db = FaderPosToDb((float)v, 2.f);
    if (db <= kDbOff) snprintf(s, sizeof s, "-inf dB");
    else snprintf(s, sizeof s, "%.1f dB", db);
  } else if (id >= (Steinberg_Vst_ParamID)PARAM_MACRO1 && id < (Steinberg_Vst_ParamID)PARAM_TOTAL) snprintf(s, sizeof s, "%d %%", (int)lround(v * 100));
  else if (id < (Steinberg_Vst_ParamID)PARAM_TOTAL) snprintf(s, sizeof s, "%d", (int)lround(v * 100));
  else if (id >= kV3MidiBase && id < kV3MidiBase + (Steinberg_Vst_ParamID)kV3MidiParams) snprintf(s, sizeof s, "%d", (int)lround(v * 127));
  else return Steinberg_kInvalidArgument;
  V3Str(out, s);
  return Steinberg_kResultOk;
}
static tresult V3CALL V3StringToParam(void*, Steinberg_Vst_ParamID id, Steinberg_Vst_TChar* str, Steinberg_Vst_ParamValue* v) {
  if (!str || !v || id >= (Steinberg_Vst_ParamID)PARAM_TOTAL) return Steinberg_kInvalidArgument;
  char a[128];
  V3Ascii(a, sizeof a, str);
  const char* t = a;
  while (*t == ' ') t++;
  if (id == (Steinberg_Vst_ParamID)PARAM_MASTER && !strncmp(t, "-inf", 4)) { *v = 0; return Steinberg_kResultOk; }
  char* end = nullptr;
  double x = strtod(t, &end);
  if (end == t) return Steinberg_kResultFalse;
  if (id == (Steinberg_Vst_ParamID)PARAM_MASTER) *v = Clamp((double)FaderDbToPos((float)x, 2.f), 0.0, 1.0);
  else *v = Clamp(x / 100.0, 0.0, 1.0);
  return Steinberg_kResultOk;
}
static Steinberg_Vst_ParamValue V3CALL V3NormToPlain(void*, Steinberg_Vst_ParamID, Steinberg_Vst_ParamValue v) { return v; }
static Steinberg_Vst_ParamValue V3CALL V3PlainToNorm(void*, Steinberg_Vst_ParamID, Steinberg_Vst_ParamValue v) { return v; }
static Steinberg_Vst_ParamValue V3CALL V3GetParamNormalized(void* self, Steinberg_Vst_ParamID id) {
  V3Heist* o = O(self);
  if (!o->p) return 0;
  if (id < (Steinberg_Vst_ParamID)PARAM_TOTAL) return o->p->fx.getParameter(&o->p->fx, (VstInt32)id);
  if (id >= kV3MidiBase && id < kV3MidiBase + (Steinberg_Vst_ParamID)kV3MidiParams) return o->ccVal[id - kV3MidiBase];
  return 0;
}
// (the controller side: while audio runs, the processor gets the value through process, as the format wants; while
//  nothing is processing, it is applied here - or the host's slider would snap back)
static tresult V3CALL V3SetParamNormalized(void* self, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v) {
  V3Heist* o = O(self);
  if (!o->p) return Steinberg_kResultFalse;
  if (id >= kV3MidiBase && id < kV3MidiBase + (Steinberg_Vst_ParamID)kV3MidiParams) { o->ccVal[id - kV3MidiBase] = (float)Clamp(v, 0.0, 1.0); return Steinberg_kResultOk; }
  if (id >= (Steinberg_Vst_ParamID)PARAM_TOTAL) return Steinberg_kInvalidArgument;
  const float fv = (float)Clamp(v, 0.0, 1.0);
  if (AtomicLoad(&o->guiHeld[id]) || AtomicLoad(&o->guiGrace[id]) > 0) return Steinberg_kResultOk;   // (the editor's own edit coming back)
  if (fabsf(o->p->fx.getParameter(&o->p->fx, (VstInt32)id) - fv) < 1e-6f) return Steinberg_kResultOk;   // (no change)
  if (!AtomicLoad(&o->processing)) {
    o->p->hostParam((int)id, fv);   // (10.74: an export on the editor's thread - it waits)
    if (id >= (Steinberg_Vst_ParamID)PARAM_MASTER) o->sentPar[id - PARAM_MASTER] = o->p->params[id];
  }
  return Steinberg_kResultOk;
}
static tresult V3CALL V3SetComponentHandler(void* self, Steinberg_Vst_IComponentHandler* h) {
  V3Heist* o = O(self);
  if (h == o->handler) return Steinberg_kResultOk;
  if (h) h->lpVtbl->addRef(h);
  if (o->handler) o->handler->lpVtbl->release(o->handler);
  o->handler = h;
  return Steinberg_kResultOk;
}
static Steinberg_IPlugView* V3CreateView(void* self, Steinberg_FIDString name);
static const Steinberg_Vst_IEditControllerVtbl kV3CtrlVtbl = {
  V3QueryInterface, V3AddRef, V3Release, V3Initialize, V3Terminate, V3SetComponentState, V3CtrlSetState, V3CtrlGetState,
  V3GetParameterCount, V3GetParameterInfo, V3ParamToString, V3StringToParam, V3NormToPlain, V3PlainToNorm,
  V3GetParamNormalized, V3SetParamNormalized, V3SetComponentHandler, V3CreateView};

// ---------------------------------------------------------------- IMidiMapping, IProcessContextRequirements, timer
static tresult V3CALL V3MidiAssign(void*, Steinberg_int32 bus, Steinberg_int16 ch, Steinberg_Vst_CtrlNumber cc, Steinberg_Vst_ParamID* id) {
  if (bus != 0 || ch < 0 || ch >= 16 || cc < 0 || cc >= kV3CcPerCh || !id) return Steinberg_kResultFalse;
  *id = kV3MidiBase + (Steinberg_Vst_ParamID)(ch * kV3CcPerCh + cc);
  return Steinberg_kResultTrue;
}
static const Steinberg_Vst_IMidiMappingVtbl kV3MidiVtbl = {V3QueryInterface, V3AddRef, V3Release, V3MidiAssign};
static Steinberg_uint32 V3CALL V3CtxReq(void*) {
  return Steinberg_Vst_IProcessContextRequirements_Flags_kNeedProjectTimeMusic | Steinberg_Vst_IProcessContextRequirements_Flags_kNeedBarPositionMusic |
         Steinberg_Vst_IProcessContextRequirements_Flags_kNeedCycleMusic | Steinberg_Vst_IProcessContextRequirements_Flags_kNeedTempo |
         Steinberg_Vst_IProcessContextRequirements_Flags_kNeedTimeSignature | Steinberg_Vst_IProcessContextRequirements_Flags_kNeedTransportState;
}
static const Steinberg_Vst_IProcessContextRequirementsVtbl kV3CtxVtbl = {V3QueryInterface, V3AddRef, V3Release, V3CtxReq};
static const Steinberg_Linux_ITimerHandlerVtbl kV3TimerVtbl = {V3QueryInterface, V3AddRef, V3Release, V3OnTimer};

V3Heist::V3Heist() {
  comp = {&kV3CompVtbl, this};
  proc = {&kV3ProcVtbl, this};
  ctrl = {&kV3CtrlVtbl, this};
  midi = {&kV3MidiVtbl, this};
  ctxReq = {&kV3CtxVtbl, this};
  timer = {&kV3TimerVtbl, this};
  memset(&ti, 0, sizeof ti);
  for (int i = 0; i < kV3MidiParams; i++) ccVal[i] = (i % kV3CcPerCh) == Steinberg_Vst_ControllerNumbers_kPitchBend ? 0.5f : 0.f;
  for (int i = 0; i < PARAM_TOTAL; i++) { guiHeld[i] = 0; guiGrace[i] = 0; gestOpen[i] = false; }
  for (int i = 0; i < PARAM_TOTAL - PARAM_MASTER; i++) sentPar[i] = 0;
}
static void V3Free(V3Heist* o) {
  if (o->inits > 0) { o->inits = 1; V3Terminate(&o->comp); }   // (a host that never called terminate)
  free(o->scratch);
  delete o;
}

// ---------------------------------------------------------------- the editor view
static V3View* VV(void* self) { return (V3View*)self; }
static tresult V3CALL V3ViewQI(void* self, const Steinberg_TUID iid, void** obj) {
  if (V3Same(iid, Steinberg_FUnknown_iid) || V3Same(iid, Steinberg_IPlugView_iid)) {
    if (!obj) return Steinberg_kInvalidArgument;
    __atomic_add_fetch(&VV(self)->refs, 1, __ATOMIC_ACQ_REL);
    *obj = self;
    return Steinberg_kResultOk;
  }
  if (obj) *obj = nullptr;
  return Steinberg_kNoInterface;
}
static Steinberg_uint32 V3CALL V3ViewAddRef(void* self) { return (Steinberg_uint32)__atomic_add_fetch(&VV(self)->refs, 1, __ATOMIC_ACQ_REL); }
static tresult V3CALL V3ViewRemoved(void* self);
static Steinberg_uint32 V3CALL V3ViewRelease(void* self) {
  V3View* v = VV(self);
  int r = __atomic_sub_fetch(&v->refs, 1, __ATOMIC_ACQ_REL);
  if (r == 0) {
    if (v->attached) V3ViewRemoved(self);
    if (v->o->view == v) v->o->view = nullptr;
    V3Release(&v->o->comp);   // (the view held the plug-in)
    delete v;
  }
  return (Steinberg_uint32)Max(0, r);
}
#ifdef _WIN32
static const char* const kV3Platform = "HWND";
#else
static const char* const kV3Platform = "X11EmbedWindowID";
#endif
static tresult V3CALL V3ViewTypeOk(void*, Steinberg_FIDString type) { return type && !strcmp(type, kV3Platform) ? Steinberg_kResultTrue : Steinberg_kResultFalse; }
static tresult V3CALL V3ViewAttached(void* self, void* parent, Steinberg_FIDString type) {
  V3View* v = VV(self);
  V3Heist* o = v->o;
  if (!parent || !type || strcmp(type, kV3Platform) || !o->p || !o->p->editor) return Steinberg_kResultFalse;
  HeistLog("Heist %d.%d window opened in %s - VST3", HEIST_VER_MAJOR, HEIST_VER_MINOR, o->hostName[0] ? o->hostName : "?");
#ifndef _WIN32
  if (!o->loop && v->frame) {   // (Linux) the run loop that drives the editor and the timer
    Steinberg_Linux_IRunLoop* rl = nullptr;
    if (v->frame->lpVtbl->queryInterface(v->frame, Steinberg_Linux_IRunLoop_iid, (void**)&rl) == Steinberg_kResultOk && rl) {
      o->loop = rl;
      o->loopFromView = true;
      o->startTimer();
    }
  }
#endif
  v->attached = true;
  o->viewOpen = true;
  o->opening = true;
  const bool opened = o->p->editor->open(parent);
  o->opening = false;
  if (!opened) {
    v->attached = false;
    o->viewOpen = false;
#ifndef _WIN32
    if (o->loopFromView) o->stopTimer();
#endif
    return Steinberg_kResultFalse;
  }
  V3ApplyResize(o);   // (the editor may change its size while it opens - Windows display scaling: the host must hear it)
  return Steinberg_kResultOk;
}
static tresult V3CALL V3ViewRemoved(void* self) {
  V3View* v = VV(self);
  V3Heist* o = v->o;
  if (o->p && o->p->editor) o->p->editor->close();
  v->attached = false;
  o->viewOpen = false;
  o->tick();   // (the editor's last edits - an end edit - reach the host before the timer may go)
  V3EndGestures(o);
#ifndef _WIN32
  if (o->loopFromView) o->stopTimer();   // (the run loop came with this view)
#endif
  return Steinberg_kResultOk;
}
static tresult V3CALL V3ViewWheel(void*, float) { return Steinberg_kResultFalse; }
static tresult V3CALL V3ViewKeyDown(void* self, Steinberg_char16 key, Steinberg_int16 code, Steinberg_int16 mods) {
  Editor* e = VV(self)->o->p ? VV(self)->o->p->editor : nullptr;   // (as the VST2's effEditKeyDown: the same key and modifier codes)
  return e && e->key((int)key, (int)code, (int)mods, true) ? Steinberg_kResultTrue : Steinberg_kResultFalse;
}
static tresult V3CALL V3ViewKeyUp(void* self, Steinberg_char16 key, Steinberg_int16 code, Steinberg_int16 mods) {
  Editor* e = VV(self)->o->p ? VV(self)->o->p->editor : nullptr;
  return e && e->key((int)key, (int)code, (int)mods, false) ? Steinberg_kResultTrue : Steinberg_kResultFalse;
}
static tresult V3CALL V3ViewGetSize(void* self, Steinberg_ViewRect* r) {
  Editor* e = VV(self)->o->p ? VV(self)->o->p->editor : nullptr;
  if (!r || !e) return Steinberg_kInvalidArgument;
  r->left = 0; r->top = 0; r->right = e->w; r->bottom = e->h;
  return Steinberg_kResultOk;
}
static tresult V3CALL V3ViewOnSize(void*, Steinberg_ViewRect*) { return Steinberg_kResultOk; }   // (the editor's own grip sizes it)
static tresult V3CALL V3ViewFocus(void*, Steinberg_TBool) { return Steinberg_kResultOk; }
static tresult V3CALL V3ViewSetFrame(void* self, Steinberg_IPlugFrame* f) { VV(self)->frame = f; return Steinberg_kResultOk; }
static tresult V3CALL V3ViewCanResize(void*) { return Steinberg_kResultFalse; }
static tresult V3CALL V3ViewCheckSize(void* self, Steinberg_ViewRect* r) { return V3ViewGetSize(self, r) == Steinberg_kResultOk ? Steinberg_kResultTrue : Steinberg_kResultFalse; }
static const Steinberg_IPlugViewVtbl kV3ViewVtbl = {
  V3ViewQI, V3ViewAddRef, V3ViewRelease, V3ViewTypeOk, V3ViewAttached, V3ViewRemoved, V3ViewWheel, V3ViewKeyDown,
  V3ViewKeyUp, V3ViewGetSize, V3ViewOnSize, V3ViewFocus, V3ViewSetFrame, V3ViewCanResize, V3ViewCheckSize};
static Steinberg_IPlugView* V3CreateView(void* self, Steinberg_FIDString name) {
  V3Heist* o = O(self);
  if (!name || strcmp(name, "editor") || !o->p || !o->p->editor || o->view) return nullptr;
  V3View* v = new V3View();
  v->vtbl = &kV3ViewVtbl;
  v->o = o;
  V3AddRef(&o->comp);   // (the view keeps the plug-in alive)
  o->view = v;
  return (Steinberg_IPlugView*)v;
}

// ---------------------------------------------------------------- the factory and the module's entry points
static tresult V3CALL V3FQI(void* self, const Steinberg_TUID iid, void** obj) {
  if (V3Same(iid, Steinberg_FUnknown_iid) || V3Same(iid, Steinberg_IPluginFactory_iid) || V3Same(iid, Steinberg_IPluginFactory2_iid) || V3Same(iid, Steinberg_IPluginFactory3_iid)) { if (!obj) return Steinberg_kInvalidArgument; *obj = self; return Steinberg_kResultOk; }
  if (obj) *obj = nullptr;
  return Steinberg_kNoInterface;
}
static Steinberg_uint32 V3CALL V3FRef(void*) { return 1; }   // (the factory is static)
static tresult V3CALL V3FInfo(void*, Steinberg_PFactoryInfo* info) {
  if (!info) return Steinberg_kInvalidArgument;
  memset(info, 0, sizeof *info);
  snprintf(info->vendor, sizeof info->vendor, "%s", PLUG_VENDOR);
  info->flags = Steinberg_PFactoryInfo_FactoryFlags_kUnicode;   // (the factory is IPluginFactory3: the class info is also given as 16-bit text)
  return Steinberg_kResultOk;
}
static Steinberg_int32 V3CALL V3FCount(void*) { return 1; }
static tresult V3CALL V3FClassInfo(void*, Steinberg_int32 i, Steinberg_PClassInfo* info) {
  if (i != 0 || !info) return Steinberg_kInvalidArgument;
  memset(info, 0, sizeof *info);
  memcpy(info->cid, kV3Cid, 16);
  info->cardinality = Steinberg_PClassInfo_ClassCardinality_kManyInstances;
  snprintf(info->category, sizeof info->category, "Audio Module Class");
  snprintf(info->name, sizeof info->name, "%s", PLUG_NAME);
  return Steinberg_kResultOk;
}
static tresult V3CALL V3FClassInfo2(void*, Steinberg_int32 i, Steinberg_PClassInfo2* info) {
  if (i != 0 || !info) return Steinberg_kInvalidArgument;
  memset(info, 0, sizeof *info);
  memcpy(info->cid, kV3Cid, 16);
  info->cardinality = Steinberg_PClassInfo_ClassCardinality_kManyInstances;
  snprintf(info->category, sizeof info->category, "Audio Module Class");
  snprintf(info->name, sizeof info->name, "%s", PLUG_NAME);
  info->classFlags = 0;
  snprintf(info->subCategories, sizeof info->subCategories, "Instrument|Drum");   // (10.29: with "|Sampler" added, one host listed it as an effect)
  snprintf(info->vendor, sizeof info->vendor, "%s", PLUG_VENDOR);
  snprintf(info->version, sizeof info->version, "%s", HEIST_STR(HEIST_VER_MAJOR) "." HEIST_STR(HEIST_VER_MINOR));
  snprintf(info->sdkVersion, sizeof info->sdkVersion, "VST 3.8.1");
  return Steinberg_kResultOk;
}
static tresult V3CALL V3FCreate(void*, Steinberg_FIDString cid, Steinberg_FIDString iid, void** obj) {
  if (!obj) return Steinberg_kInvalidArgument;
  *obj = nullptr;
  if (!cid || !iid || !V3Same(cid, kV3Cid)) return Steinberg_kNoInterface;
  V3Heist* o = new V3Heist();
  tresult r = V3QueryInterface(&o->comp, iid, obj);
  V3Release(&o->comp);   // (the host's reference, if it got one, keeps it)
  return r;
}
static tresult V3CALL V3FClassInfoW(void* self, Steinberg_int32 i, Steinberg_PClassInfoW* info) {   // IPluginFactory3: the same class, 16-bit text
  if (i != 0 || !info) return Steinberg_kInvalidArgument;
  Steinberg_PClassInfo2 a;
  tresult r = V3FClassInfo2(self, i, &a);
  if (r != Steinberg_kResultOk) return r;
  memset(info, 0, sizeof *info);
  memcpy(info->cid, a.cid, 16);
  info->cardinality = a.cardinality;
  memcpy(info->category, a.category, sizeof info->category);
  V3Wide(info->name, 64, a.name);
  info->classFlags = a.classFlags;
  memcpy(info->subCategories, a.subCategories, sizeof info->subCategories);
  V3Wide(info->vendor, 64, a.vendor);
  V3Wide(info->version, 64, a.version);
  V3Wide(info->sdkVersion, 64, a.sdkVersion);
  return Steinberg_kResultOk;
}
static tresult V3CALL V3FSetHostContext(void*, Steinberg_FUnknown*) { return Steinberg_kResultOk; }   // (the factory needs nothing from the host)
static const Steinberg_IPluginFactory3Vtbl kV3FactoryVtbl = {V3FQI, V3FRef, V3FRef, V3FInfo, V3FCount, V3FClassInfo, V3FCreate, V3FClassInfo2, V3FClassInfoW, V3FSetHostContext};
static struct { const Steinberg_IPluginFactory3Vtbl* vtbl; } gV3Factory = {&kV3FactoryVtbl};

V3_EXPORT Steinberg_IPluginFactory* GetPluginFactory() { return (Steinberg_IPluginFactory*)&gV3Factory; }
#ifdef _WIN32
V3_EXPORT bool InitDll() { return true; }
V3_EXPORT bool ExitDll() { return true; }
#else
V3_EXPORT bool ModuleEntry(void*) { return true; }
V3_EXPORT bool ModuleExit() { return true; }
#endif

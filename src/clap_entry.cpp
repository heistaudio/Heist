// Heist - the CLAP plug-in format (10.27). The same plug-in as the VST2: this file only answers the CLAP host and passes
// everything to the shared core through the host doorway (HostIf). Nothing about how Heist plays, sounds or looks is
// decided here.
#include "plugin.h"
#include "files.h"
#include <clap/clap.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define HEIST_STR2(x) #x
#define HEIST_STR(x) HEIST_STR2(x)

static const char* const kClapFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_DRUM_MACHINE,
                                            CLAP_PLUGIN_FEATURE_SAMPLER, CLAP_PLUGIN_FEATURE_STEREO, nullptr};
static const clap_plugin_descriptor_t kClapDesc = {
  CLAP_VERSION_INIT, "com.heistplugins.heist", PLUG_NAME, PLUG_VENDOR, "", "", "",
  HEIST_STR(HEIST_VER_MAJOR) "." HEIST_STR(HEIST_VER_MINOR), "Drum sampler and step sequencer", kClapFeatures};

static const int kClapOutPorts = 32;   // Master + 31 stereo sub outputs (the VST2's 64 outputs)
static const clap_id kClapInPortId = 100;

struct ClapHeist;

// the GUI's host-parameter moves, passed to the audio thread (one writer: the editor; one reader: process / flush)
struct ClapParamQueue {
  enum { kSize = 4096 };
  struct Item { int kind; int idx; float v; };   // kind: 0 value, 1 gesture begin, 2 gesture end
  Item q[kSize];
  unsigned head = 0, tail = 0;   // (read and written with AtomicLoad / AtomicStore; they wrap around safely)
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

struct ClapHeist {
  clap_plugin_t plugin;
  const clap_host_t* host = nullptr;
  const clap_host_params_t* hParams = nullptr;
  const clap_host_gui_t* hGui = nullptr;
  const clap_host_timer_support_t* hTimer = nullptr;
  const clap_host_state_t* hState = nullptr;   // 10.45: (mark_dirty - Heist's own changes)
  Plugin* p = nullptr;
  clap_id timer = CLAP_INVALID_ID;
  // this process call's host time and output events (audio thread only)
  VstTimeInfo ti;
  bool tiValid = false;
  const clap_output_events_t* outEv = nullptr;
  ClapParamQueue pq;
  int rescanReq = 0;     // a host parameter's name changed: tell the host on the main thread
  int processing = 0;
  float* scratch = nullptr;     // for output ports the host doesn't give (and a spare input)
  int scratchFrames = 0;
  bool guiOpen = false;
  float sentPar[PARAM_TOTAL - PARAM_MASTER];   // Master and the Macros as the host last heard them
  void sendQueued(const clap_output_events_t* out);
  void sendOwnChanges(const clap_output_events_t* out, uint32_t at);
};

// ---------------------------------------------------------------- the host doorway, CLAP side
struct ClapHostIf : HostIf {
  ClapHeist* c;
  explicit ClapHostIf(ClapHeist* h) : c(h) {}
  VstTimeInfo* time(VstInt32) override { return c->tiValid ? &c->ti : nullptr; }
  void midiOut(VstEvents* ev) override {
    if (!c->outEv || !ev) return;
    for (int i = 0; i < ev->numEvents; i++) {
      VstMidiEvent* m = (VstMidiEvent*)ev->events[i];
      if (!m || m->type != kVstMidiType) continue;
      clap_event_midi_t e;
      e.header.size = sizeof e;
      e.header.time = (uint32_t)Max(0, (int)m->deltaFrames);
      e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      e.header.type = CLAP_EVENT_MIDI;
      e.header.flags = 0;
      e.port_index = 0;
      e.data[0] = (uint8_t)m->midiData[0];
      e.data[1] = (uint8_t)m->midiData[1];
      e.data[2] = (uint8_t)m->midiData[2];
      c->outEv->try_push(c->outEv, &e.header);
    }
  }
  void queue(int kind, int i, float v) {
    c->pq.push(kind, i, v);
    if (c->hParams) c->hParams->request_flush(c->host);   // (any thread but the audio thread may ask; while processing it costs nothing)
  }
  void beginEdit(int i) override { queue(1, i, 0); }
  void endEdit(int i) override { queue(2, i, 0); }
  void automate(int i, float v) override { queue(0, i, v); }
  void paramsChanged() override {
    AtomicStore(&c->rescanReq, 1);
    c->host->request_callback(c->host);   // (on_main_thread tells the host)
  }
  void sizeWindow(int w, int h) override {
    if (c->hGui && c->guiOpen) c->hGui->request_resize(c->host, (uint32_t)w, (uint32_t)h);
  }
  void names(char* prod, char* vend) override {
    snprintf(prod, 256, "%s", c->host->name ? c->host->name : "");
    snprintf(vend, 256, "%s", c->host->vendor ? c->host->vendor : "");
  }
};

static void ClapParamEvent(const clap_output_events_t* out, uint32_t at, int idx, double v, uint32_t flags = 0);

// the editor's host-parameter moves, as CLAP events (at the start of the block, in the order they were made)
void ClapHeist::sendQueued(const clap_output_events_t* out) {
  ClapParamQueue::Item it;
  while (pq.pop(it)) {
    if (!out) continue;
    if (it.kind == 0) {
      ClapParamEvent(out, 0, it.idx, it.v);
      if (it.idx >= PARAM_MASTER && it.idx < PARAM_TOTAL) sentPar[it.idx - PARAM_MASTER] = p->params[it.idx];   // (sent: not again below)
    } else {
      clap_event_param_gesture_t e;
      e.header.size = sizeof e;
      e.header.time = 0;
      e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      e.header.type = it.kind == 1 ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END;
      e.header.flags = 0;
      e.param_id = (clap_id)it.idx;
      out->try_push(out, &e.header);
    }
  }
}

// Master and the Macros moved by Heist itself (a MIDI mapping, a preset): the host hears the new value (it keeps its own
// copy - a CLAP host doesn't ask again)
static void ClapParamEvent(const clap_output_events_t* out, uint32_t at, int idx, double v, uint32_t flags) {
  clap_event_param_value_t e;
  e.header.size = sizeof e;
  e.header.time = at;
  e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
  e.header.type = CLAP_EVENT_PARAM_VALUE;
  e.header.flags = flags;
  e.param_id = (clap_id)idx;
  e.cookie = nullptr;
  e.note_id = -1; e.port_index = -1; e.channel = -1; e.key = -1;
  e.value = v;
  out->try_push(out, &e.header);
}
void ClapHeist::sendOwnChanges(const clap_output_events_t* out, uint32_t at) {
  for (int i = PARAM_MASTER; i < PARAM_TOTAL; i++) {
    float v = p->params[i];
    if (v == sentPar[i - PARAM_MASTER]) continue;
    sentPar[i - PARAM_MASTER] = v;
    if (out) ClapParamEvent(out, at, i, v, CLAP_EVENT_DONT_RECORD);   // (Heist moved it - a mapping, a preset: not the user's automation)
  }
}

static ClapHeist* CH(const clap_plugin_t* pl) { return (ClapHeist*)pl->plugin_data; }

// the host's events: notes and MIDI to the sequencer's input, parameter moves applied (as the VST2's, before the block)
static void ClapInEvents(ClapHeist* c, const clap_input_events_t* in) {
  if (!in) return;
  Plugin* p = c->p;
  const bool offline = AtomicLoad(&p->offline) != 0;   // (Heist is rendering an export on its own thread: the notes wait)
  uint32_t n = in->size(in);
  for (uint32_t i = 0; i < n; i++) {
    const clap_event_header_t* h = in->get(in, i);
    if (!h || h->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
    int t = (int)h->time;
    switch (h->type) {
      case CLAP_EVENT_NOTE_ON: case CLAP_EVENT_NOTE_OFF: {
        const clap_event_note_t* e = (const clap_event_note_t*)h;
        if (e->key < 0 || e->key > 127 || offline) break;
        int ch = e->channel >= 0 && e->channel < 16 ? e->channel : 0;
        int vel = (int)lround(Clamp(e->velocity, 0.0, 1.0) * 127.0);
        if (h->type == CLAP_EVENT_NOTE_ON) p->midiIn(t, (u8)(0x90 | ch), (u8)e->key, (u8)Max(1, vel));
        else p->midiIn(t, (u8)(0x80 | ch), (u8)e->key, (u8)vel);
        break;
      }
      case CLAP_EVENT_MIDI: {
        const clap_event_midi_t* e = (const clap_event_midi_t*)h;
        if (offline) break;
        p->midiIn(t, e->data[0], e->data[1], e->data[2]);
        break;
      }
      case CLAP_EVENT_PARAM_VALUE: {
        const clap_event_param_value_t* e = (const clap_event_param_value_t*)h;
        if (e->param_id < (clap_id)PARAM_TOTAL) {
          p->hostParam((int)e->param_id, (float)Clamp(e->value, 0.0, 1.0));   // (10.74: waits while an export renders)
          if (e->param_id >= (clap_id)PARAM_MASTER) c->sentPar[e->param_id - PARAM_MASTER] = p->params[e->param_id];   // (the host knows it; parked: not yet)
        }
        break;
      }
      default: break;
    }
  }
  if (!offline) p->sortMidiIn();
}

// ---------------------------------------------------------------- the plug-in
static bool ClapInit(const clap_plugin_t* pl) {
  ClapHeist* c = CH(pl);
  c->hParams = (const clap_host_params_t*)c->host->get_extension(c->host, CLAP_EXT_PARAMS);
  c->hGui = (const clap_host_gui_t*)c->host->get_extension(c->host, CLAP_EXT_GUI);
  c->hTimer = (const clap_host_timer_support_t*)c->host->get_extension(c->host, CLAP_EXT_TIMER_SUPPORT);
  c->hState = (const clap_host_state_t*)c->host->get_extension(c->host, CLAP_EXT_STATE);
  c->p = new Plugin();
  c->p->hif = new ClapHostIf(c);
  c->p->init();
  for (int i = PARAM_MASTER; i < PARAM_TOTAL; i++) c->sentPar[i - PARAM_MASTER] = c->p->params[i];
  // the editor's and the engines' housekeeping (the VST2 gets it from effEditIdle)
  if (c->hTimer && c->hTimer->register_timer) c->hTimer->register_timer(c->host, 16, &c->timer);
  return true;
}
static void ClapDestroy(const clap_plugin_t* pl) {
  ClapHeist* c = CH(pl);
  if (c->timer != CLAP_INVALID_ID && c->hTimer) c->hTimer->unregister_timer(c->host, c->timer);
  if (c->p) c->p->destroy();   // (deletes the doorway too)
  c->p = nullptr;
  free(c->scratch);
  delete c;
}
static bool ClapActivate(const clap_plugin_t* pl, double rate, uint32_t, uint32_t maxFrames) {
  ClapHeist* c = CH(pl);
  c->p->setRate(rate);
  c->p->blockSize = (int)maxFrames;
  int need = (int)Max(maxFrames, 1u);
  if (need > c->scratchFrames) {
    free(c->scratch);
    c->scratch = (float*)calloc((size_t)need * (kClapOutPorts * 2 + 2), sizeof(float));
    c->scratchFrames = c->scratch ? need : 0;
  }
  return c->scratch != nullptr;
}
static void ClapDeactivate(const clap_plugin_t* pl) { CH(pl)->p->stopVoices(); }
static bool ClapStartProcessing(const clap_plugin_t* pl) { AtomicStore(&CH(pl)->processing, 1); return true; }
static void ClapStopProcessing(const clap_plugin_t* pl) { AtomicStore(&CH(pl)->processing, 0); }
static void ClapReset(const clap_plugin_t* pl) { CH(pl)->p->stopVoices(); }

static clap_process_status ClapProcess(const clap_plugin_t* pl, const clap_process_t* pr) {
  ClapHeist* c = CH(pl);
  Plugin* p = c->p;
  int n = (int)pr->frames_count;
  // the host's transport, as the VST2 time info the core reads
  c->tiValid = false;
  if (const clap_event_transport_t* tr = pr->transport) {
    memset(&c->ti, 0, sizeof c->ti);
    c->ti.sampleRate = p->sr;
    if (tr->flags & CLAP_TRANSPORT_HAS_TEMPO) { c->ti.tempo = tr->tempo; c->ti.flags |= kVstTempoValid; }
    if (tr->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) {
      c->ti.ppqPos = (double)tr->song_pos_beats / (double)CLAP_BEATTIME_FACTOR;
      c->ti.barStartPos = (double)tr->bar_start / (double)CLAP_BEATTIME_FACTOR;
      c->ti.flags |= kVstPpqPosValid | kVstBarsValid;
    }
    if (tr->flags & CLAP_TRANSPORT_HAS_TIME_SIGNATURE) {
      c->ti.timeSigNumerator = tr->tsig_num;
      c->ti.timeSigDenominator = tr->tsig_denom;
      c->ti.flags |= kVstTimeSigValid;
    }
    if (tr->flags & CLAP_TRANSPORT_IS_PLAYING) c->ti.flags |= kVstTransportPlaying;
    if (tr->flags & CLAP_TRANSPORT_IS_RECORDING) c->ti.flags |= kVstTransportRecording;
    if (tr->flags & CLAP_TRANSPORT_IS_LOOP_ACTIVE) c->ti.flags |= kVstTransportCycleActive;
    if ((tr->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) && tr->loop_end_beats > tr->loop_start_beats) {   // 10.77: the host's loop (the song's follows it)
      c->ti.cycleStartPos = (double)tr->loop_start_beats / (double)CLAP_BEATTIME_FACTOR;
      c->ti.cycleEndPos = (double)tr->loop_end_beats / (double)CLAP_BEATTIME_FACTOR;
      c->ti.flags |= kVstCyclePosValid;
    }
    c->tiValid = true;
  }
  AtomicStore(&p->inProcess, 1);   // (before the events are read: an export starting now waits for this block)
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  ClapInEvents(c, pr->in_events);
  c->outEv = pr->out_events;
  c->sendQueued(pr->out_events);
  // the buffers: Sampler input (stereo), 32 stereo outputs (a port the host leaves out plays into a spare buffer)
  float* in[2] = {nullptr, nullptr};
  if (pr->audio_inputs_count > 0 && pr->audio_inputs[0].data32 && pr->audio_inputs[0].channel_count > 0) {
    in[0] = pr->audio_inputs[0].data32[0];
    in[1] = pr->audio_inputs[0].channel_count > 1 ? pr->audio_inputs[0].data32[1] : in[0];
  }
  float* out[kClapOutPorts * 2];
  bool spare = n > c->scratchFrames;   // (a host breaking its own maximum: nothing to borrow - play silence)
  for (int k = 0; k < kClapOutPorts; k++)
    for (int ch = 0; ch < 2; ch++) {
      float* b = nullptr;
      if (k < (int)pr->audio_outputs_count && pr->audio_outputs[k].data32 && ch < (int)pr->audio_outputs[k].channel_count)
        b = pr->audio_outputs[k].data32[ch];
      if (!b && !spare) b = c->scratch + (size_t)(k * 2 + ch) * c->scratchFrames;
      out[k * 2 + ch] = b;
    }
  if (spare) {
    for (int k = 0; k < kClapOutPorts * 2; k++) if (out[k]) memset(out[k], 0, sizeof(float) * n);
  } else p->hostProcess(in[0] ? in : nullptr, out, kClapOutPorts * 2, n);   // (it ends the block: inProcess back to 0)
  if (spare) AtomicStore(&p->inProcess, 0);
  for (uint32_t k = 0; k < pr->audio_outputs_count; k++) pr->audio_outputs[k].constant_mask = 0;
  c->sendOwnChanges(pr->out_events, (uint32_t)Max(0, n - 1));   // (after the block's MIDI out: the events stay in time order)
  if (!AtomicLoad(&p->offline) && !AtomicLoad(&p->loadPause)) p->nev = 0;   // (as the VST2: a block's events are used by that block; 10.45: a paused block's releases wait for the next)
  c->outEv = nullptr;
  c->tiValid = false;
  return CLAP_PROCESS_CONTINUE;
}

// ---------------------------------------------------------------- parameters
static uint32_t ClapParamsCount(const clap_plugin_t*) { return PARAM_TOTAL; }
static bool ClapParamsInfo(const clap_plugin_t* pl, uint32_t i, clap_param_info_t* info) {
  if (i >= (uint32_t)PARAM_TOTAL || !info) return false;
  ClapHeist* c = CH(pl);
  memset(info, 0, sizeof *info);
  info->id = i;
  info->flags = CLAP_PARAM_IS_AUTOMATABLE;
  info->cookie = nullptr;
  c->p->paramName((int)i, info->name, CLAP_NAME_SIZE);
  info->module[0] = 0;
  info->min_value = 0;
  info->max_value = 1;
  info->default_value = i == (uint32_t)PARAM_MASTER ? FaderDbToPos(0.f, 2.f) : 0.0;
  return true;
}
static bool ClapParamsValue(const clap_plugin_t* pl, clap_id id, double* v) {
  if (id >= (clap_id)PARAM_TOTAL || !v) return false;
  Plugin* p = CH(pl)->p;
  *v = p->fx.getParameter(&p->fx, (VstInt32)id);
  return true;
}
// a value as text (any value, not only the current one: the host may ask for a point of a curve)
static bool ClapParamsToText(const clap_plugin_t*, clap_id id, double v, char* out, uint32_t size) {
  if (id >= (clap_id)PARAM_TOTAL || !out || !size) return false;
  if (id == (clap_id)PARAM_MASTER) {
    float db = FaderPosToDb((float)v, 2.f);
    if (db <= kDbOff) snprintf(out, size, "-inf dB");
    else snprintf(out, size, "%.1f dB", db);
  } else if (id >= (clap_id)PARAM_MACRO1) snprintf(out, size, "%d %%", (int)lround(v * 100));
  else snprintf(out, size, "%d", (int)lround(v * 100));
  return true;
}
static bool ClapParamsFromText(const clap_plugin_t*, clap_id id, const char* text, double* v) {
  if (id >= (clap_id)PARAM_TOTAL || !text || !v) return false;
  while (*text == ' ') text++;
  if (id == (clap_id)PARAM_MASTER && !strncmp(text, "-inf", 4)) { *v = 0; return true; }
  char* end = nullptr;
  double x = strtod(text, &end);
  if (end == text) return false;
  if (id == (clap_id)PARAM_MASTER) *v = Clamp((double)FaderDbToPos((float)x, 2.f), 0.0, 1.0);
  else *v = Clamp(x / 100.0, 0.0, 1.0);
  return true;
}
static void ClapParamsFlush(const clap_plugin_t* pl, const clap_input_events_t* in, const clap_output_events_t* out) {
  ClapHeist* c = CH(pl);
  AtomicStore(&c->p->inProcess, 1);   // (as a block: an export starting now waits for it)
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  const bool offline = AtomicLoad(&c->p->offline) != 0;
  ClapInEvents(c, in);
  if (!offline) c->p->nev = 0;   // (notes need a block to play in: none here)
  c->sendQueued(out);
  c->sendOwnChanges(out, 0);
  AtomicStore(&c->p->inProcess, 0);
}
static const clap_plugin_params_t kClapParams = {ClapParamsCount, ClapParamsInfo, ClapParamsValue, ClapParamsToText,
                                                 ClapParamsFromText, ClapParamsFlush};

// ---------------------------------------------------------------- audio and note ports
static uint32_t ClapAudioCount(const clap_plugin_t*, bool isIn) { return isIn ? 1 : kClapOutPorts; }
static bool ClapAudioGet(const clap_plugin_t*, uint32_t i, bool isIn, clap_audio_port_info_t* info) {
  if (!info || i >= (isIn ? 1u : (uint32_t)kClapOutPorts)) return false;
  memset(info, 0, sizeof *info);
  info->channel_count = 2;
  info->port_type = CLAP_PORT_STEREO;
  info->in_place_pair = CLAP_INVALID_ID;
  if (isIn) {
    info->id = kClapInPortId;
    snprintf(info->name, sizeof info->name, "Sampler In");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;   // (the host feeds its track / chain audio only into a main input)
  } else {
    info->id = i;
    if (i == 0) snprintf(info->name, sizeof info->name, "Main");
    else snprintf(info->name, sizeof info->name, "Out %u", i + 1);
    info->flags = i == 0 ? CLAP_AUDIO_PORT_IS_MAIN : 0;
  }
  return true;
}
static const clap_plugin_audio_ports_t kClapAudioPorts = {ClapAudioCount, ClapAudioGet};

static uint32_t ClapNoteCount(const clap_plugin_t*, bool) { return 1; }
static bool ClapNoteGet(const clap_plugin_t*, uint32_t i, bool isIn, clap_note_port_info_t* info) {
  if (i != 0 || !info) return false;
  memset(info, 0, sizeof *info);
  info->id = 0;
  info->supported_dialects = isIn ? (CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_CLAP) : CLAP_NOTE_DIALECT_MIDI;
  info->preferred_dialect = CLAP_NOTE_DIALECT_MIDI;
  snprintf(info->name, sizeof info->name, isIn ? "MIDI In" : "MIDI Out");
  return true;
}
static const clap_plugin_note_ports_t kClapNotePorts = {ClapNoteCount, ClapNoteGet};

// ---------------------------------------------------------------- state: the same text as the VST2's chunk
static bool ClapStateSave(const clap_plugin_t* pl, const clap_ostream_t* s) {
  Str t;
  { UiHold hold(CH(pl)->p->editor); t = CH(pl)->p->save(); }   // 10.45: the window's own thread kept out
  const char* d = t.c();
  int64_t left = t.len, at = 0;
  while (left > 0) {
    int64_t w = s->write(s, d + at, (uint64_t)left);
    if (w <= 0) return false;
    at += w;
    left -= w;
  }
  return true;
}
static bool ClapStateLoad(const clap_plugin_t* pl, const clap_istream_t* s) {
  Vec<u8> buf;
  u8 tmp[65536];
  for (;;) {
    int64_t r = s->read(s, tmp, sizeof tmp);
    if (r < 0) return false;
    if (r == 0) break;
    if (r > 0x7fffffff - buf.n || !buf.reserve(buf.n + (int)r)) return false;   // (10.75: no memory - not loaded, not loaded with holes)
    for (int64_t i = 0; i < r; i++) buf.push(tmp[i]);
  }
  if (buf.n <= 0) return false;
  Str t;
  t.set((const char*)buf.d, buf.n);
  ClapHeist* c = CH(pl);
  bool ok;
  { HostLoad hl(c->p); ok = c->p->load(t.c()); }   // 10.45: audio paused, the window held, not told back
  if (!ok) return false;
  for (int i = PARAM_MASTER; i < PARAM_TOTAL; i++) c->sentPar[i - PARAM_MASTER] = c->p->params[i];   // (the host reads them anew)
  AtomicStore(&c->rescanReq, 0);
  if (c->hParams) c->hParams->rescan(c->host, CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_TEXT | CLAP_PARAM_RESCAN_INFO);
  return true;
}
static const clap_plugin_state_t kClapState = {ClapStateSave, ClapStateLoad};

// ---------------------------------------------------------------- the editor (embedded in the host's window)
#ifdef _WIN32
static const char* const kClapApi = CLAP_WINDOW_API_WIN32;
#else
static const char* const kClapApi = CLAP_WINDOW_API_X11;
#endif
static bool ClapGuiApiOk(const clap_plugin_t*, const char* api, bool floating) { return !floating && api && !strcmp(api, kClapApi); }
static bool ClapGuiPreferred(const clap_plugin_t*, const char** api, bool* floating) { *api = kClapApi; *floating = false; return true; }
static bool ClapGuiCreate(const clap_plugin_t* pl, const char* api, bool floating) { return ClapGuiApiOk(pl, api, floating) && CH(pl)->p->editor; }
static void ClapGuiDestroy(const clap_plugin_t* pl) {
  ClapHeist* c = CH(pl);
  if (c->p->editor) c->p->editor->close();
  c->guiOpen = false;
}
static bool ClapGuiScale(const clap_plugin_t*, double) { return false; }   // (Heist has its own UI scale, in Preferences)
static bool ClapGuiSize(const clap_plugin_t* pl, uint32_t* w, uint32_t* h) {
  Editor* e = CH(pl)->p->editor;
  if (!e) return false;
  *w = (uint32_t)e->w;
  *h = (uint32_t)e->h;
  return true;
}
static bool ClapGuiCanResize(const clap_plugin_t*) { return false; }   // (the editor's own grip resizes it, as in the VST2)
static bool ClapGuiHints(const clap_plugin_t*, clap_gui_resize_hints_t*) { return false; }
static bool ClapGuiAdjust(const clap_plugin_t* pl, uint32_t* w, uint32_t* h) { return ClapGuiSize(pl, w, h); }
static bool ClapGuiSetSize(const clap_plugin_t* pl, uint32_t w, uint32_t h) {
  Editor* e = CH(pl)->p->editor;
  return e && (int)w == e->w && (int)h == e->h;
}
static bool ClapGuiParent(const clap_plugin_t* pl, const clap_window_t* win) {
  ClapHeist* c = CH(pl);
  if (!win || !c->p->editor || !win->api || strcmp(win->api, kClapApi)) return false;
#ifdef _WIN32
  void* parent = win->win32;
#else
  void* parent = (void*)(uintptr_t)win->x11;
#endif
  HeistLog("Heist %d.%d window opened in %s (%s) - CLAP", HEIST_VER_MAJOR, HEIST_VER_MINOR,
           c->host->name ? c->host->name : "?", c->host->vendor ? c->host->vendor : "?");
  c->guiOpen = true;   // (the editor may change its size while it opens - Windows display scaling: the host must hear it)
  c->guiOpen = c->p->editor->open(parent);
  return c->guiOpen;
}
static bool ClapGuiTransient(const clap_plugin_t*, const clap_window_t*) { return false; }
static void ClapGuiTitle(const clap_plugin_t*, const char*) {}
static bool ClapGuiShow(const clap_plugin_t*) { return true; }
static bool ClapGuiHide(const clap_plugin_t*) { return true; }
static const clap_plugin_gui_t kClapGui = {ClapGuiApiOk, ClapGuiPreferred, ClapGuiCreate, ClapGuiDestroy, ClapGuiScale,
                                           ClapGuiSize, ClapGuiCanResize, ClapGuiHints, ClapGuiAdjust, ClapGuiSetSize,
                                           ClapGuiParent, ClapGuiTransient, ClapGuiTitle, ClapGuiShow, ClapGuiHide};

// ---------------------------------------------------------------- the main thread's timer and callbacks
static void ClapTellDirty(ClapHeist* c) {   // 10.45: (main thread)
  if (c->p && AtomicLoad(&c->p->dirtyReq)) {
    AtomicStore(&c->p->dirtyReq, 0);
    if (c->hState && c->hState->mark_dirty) c->hState->mark_dirty(c->host);
  }
}
static void ClapOnTimer(const clap_plugin_t* pl, clap_id) { CH(pl)->p->editorIdle(); ClapTellDirty(CH(pl)); }
static const clap_plugin_timer_support_t kClapTimer = {ClapOnTimer};
static void ClapOnMainThread(const clap_plugin_t* pl) {
  ClapHeist* c = CH(pl);
  ClapTellDirty(c);
  if (AtomicLoad(&c->rescanReq)) {
    AtomicStore(&c->rescanReq, 0);
    if (c->hParams) c->hParams->rescan(c->host, CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_TEXT | CLAP_PARAM_RESCAN_INFO);
  }
}

static const void* ClapExt(const clap_plugin_t*, const char* id) {
  if (!id) return nullptr;
  if (!strcmp(id, CLAP_EXT_PARAMS)) return &kClapParams;
  if (!strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kClapAudioPorts;
  if (!strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kClapNotePorts;
  if (!strcmp(id, CLAP_EXT_STATE)) return &kClapState;
  if (!strcmp(id, CLAP_EXT_GUI)) return &kClapGui;
  if (!strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &kClapTimer;
  return nullptr;
}

// ---------------------------------------------------------------- factory and entry
static uint32_t ClapCount(const clap_plugin_factory_t*) { return 1; }
static const clap_plugin_descriptor_t* ClapDesc(const clap_plugin_factory_t*, uint32_t i) { return i == 0 ? &kClapDesc : nullptr; }
static const clap_plugin_t* ClapCreate(const clap_plugin_factory_t*, const clap_host_t* host, const char* id) {
  if (!host || !id || strcmp(id, kClapDesc.id) || !clap_version_is_compatible(host->clap_version)) return nullptr;
  ClapHeist* c = new ClapHeist();
  c->host = host;
  c->plugin.desc = &kClapDesc;
  c->plugin.plugin_data = c;
  c->plugin.init = ClapInit;
  c->plugin.destroy = ClapDestroy;
  c->plugin.activate = ClapActivate;
  c->plugin.deactivate = ClapDeactivate;
  c->plugin.start_processing = ClapStartProcessing;
  c->plugin.stop_processing = ClapStopProcessing;
  c->plugin.reset = ClapReset;
  c->plugin.process = ClapProcess;
  c->plugin.get_extension = ClapExt;
  c->plugin.on_main_thread = ClapOnMainThread;
  return &c->plugin;
}
static const clap_plugin_factory_t kClapFactory = {ClapCount, ClapDesc, ClapCreate};

static bool ClapEntryInit(const char*) { return true; }
static void ClapEntryDeinit() {}
static const void* ClapFactory(const char* id) { return id && !strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? &kClapFactory : nullptr; }

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, ClapEntryInit, ClapEntryDeinit, ClapFactory};

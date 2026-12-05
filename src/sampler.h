// 9.30: the Sampler - records audio onto the selected pad. The source is the plug-in's input (External), the
// Master or a sub-output (resampling); takes start by Arm (Immediate), the first MIDI note, the transport (Host, a take
// after a take of the set length) or the level (Threshold: Start / Stop). The audio thread writes into a chain of
// buffers the editor keeps ahead of it; finished takes wait in a queue until the editor saves and assigns them.
#pragma once
#include "base.h"

enum { SMP_SRC_EXT = 0, SMP_SRC_MASTER = 1, SMP_SRC_SUB1 = 2 };   // SMP_SRC_SUB1 + k: sub-output k + 1
static const int kSmpSubOuts = 32;                                 // 9.53 (as designed): Sub output 1-32 (32 lies past the 64 outputs: silent)
// 9.53 / 9.55 (measured): MIDI records until Stop; Immediate, Timed MIDI and Host take the set length, take after
// take while armed (Threshold and MIDI: one take per Arm)
enum { SMP_TRIG_IMMEDIATE, SMP_TRIG_MIDI, SMP_TRIG_HOST, SMP_TRIG_THRESHOLD, SMP_TRIG_TIMEDMIDI, SMP_TRIG_COUNT };   // the menu's order
enum { SMP_AS_SLICE, SMP_AS_SINGLE, SMP_AS_NEXTLAYER, SMP_AS_NEXTPAD, SMP_AS_LAYERPAD, SMP_AS_NONE, SMP_AS_COUNT };
enum { SMP_CH_STEREO, SMP_CH_LEFT, SMP_CH_RIGHT };
enum { SMP_CMD_NONE, SMP_CMD_REC, SMP_CMD_STOP, SMP_CMD_ABORT };   // (9.70: ABORT - drop the take in progress, disarm)

// what the block needs from the plug-in
struct SmpCtx {
  double sr = 44100, spb = 22050;   // samples per beat
  double barBeats = 4;
  bool running = false;             // transport moving this block
  bool started = false;             // ... and it started with this block
  double beat0 = 0;                 // 9.70: the song position (beats) at the block's start, while running
  int midiAt = -1;                  // the block's first MIDI note (offset), -1 none
  int midiEngine = 0, midiPad = -1; // the pad it plays (Follow MIDI), -1 = the selected pad
  int curEngine = 0, selPad = 0;
};

struct SamplerRec {
  // ---- settings (editor; the audio thread reads them)
  int source = SMP_SRC_EXT, channels = SMP_CH_STEREO, trigger = SMP_TRIG_THRESHOLD, assign = SMP_AS_SINGLE;
  float gainDb = 0;                 // Input gain (-inf .. +12.04 dB = x4, 9.53)
  bool monitor = false;             // Monitor input, at the Thru level
  float thruDb = 0;                 // Thru (-inf .. +6 dB, 9.53)
  float startDb = -19.18f, stopDb = -43.41f;   // Threshold: Start / Stop (9.52: the design's defaults; -inf .. +6 dB)
  bool lenSeconds = false;          // the take length in Beats (Bars + Beats) or Seconds
  int bars = 1, beats = 0;
  float secs = 1;
  bool followMidi = true;           // the pad bank's Pad selection follows MIDI: a pad's note picks the pad for the take
  // ---- editor -> audio
  int armed = 0;                    // Arm (atomic; the audio thread clears it after an Immediate take)
  int cmd = SMP_CMD_NONE;           // Rec / Stop pressed (atomic, the audio thread takes it)
  // ---- audio -> editor
  int recording = 0;                // a take is being written
  float peak[2] = {0, 0};           // input meter (largest since the editor read it, after the gain)
  int overflow = 0;                 // a take was cut short: no buffer ahead (the editor wasn't running)
  i64 w = 0;                        // frames written since the buffer began (absolute)

  // 9.53 (as designed): edge fades - 1 the Immediate rise, 8 its fall, 2 ended by the level (the Threshold fall); a
  //      manual Threshold take: 1, then 2 or 8
  struct Take { i64 a = 0, b = 0; int engine = 0, pad = 0; int mono = 0; int fades = 0; double rate = 44100; int seq = 0; };   // seq: 0 = the first
                                    // take since Arm / Rec, then 1, 2 ... for the takes that follow it back to back (9.55)
  static void applyFades(int fades, double rate, float* L, float* R, int n);
  static const int kTakes = 64;
  Take takes[kTakes];
  int tHead = 0, tTail = 0;         // audio pushes at head, editor pops at tail

  // the buffer: chunks of interleaved stereo, slot = chunk % kSlots; owner[slot] = the chunk it holds (-1 none)
  static const int kChunk = 32768, kSlots = 1024, kAhead = 48;
  float* buf[kSlots] = {};
  i64 owner[kSlots];
  SamplerRec() { for (int i = 0; i < kSlots; i++) owner[i] = -1; }
  ~SamplerRec() { freeAll(); }
  SamplerRec(const SamplerRec&) = delete;
  SamplerRec& operator=(const SamplerRec&) = delete;

  // ---- audio thread
  void block(const float* L, const float* R, int n, const SmpCtx& c);
  // ---- editor
  void service(bool prepare = false);   // keep chunks ahead of the write position, free the ones nothing needs
                                        // (prepare: before arming)
  bool popTake(Take* t);
  void readTake(const Take& t, float* L, float* R) const;   // L, R: (b - a) frames each
  bool busy() const;                // armed, recording or takes waiting
  void freeAll();
  i64 maxTake() const { return (i64)(kSlots - kAhead - 2) * kChunk; }

 private:
  // audio-only state
  i64 takeA = 0, takeLen = 0;       // the take being written: start, fixed length (0 = until Stop / the level drops)
  int takeEng = 0, takePad = 0, takeMono = 0, takeFades = 0, takeSeq = 0;
  int nextSeq = 0;                  // 10.51: Threshold, still armed after a take (Next Layer / Pad / Layer And Pad): the next one's seq
  bool byHost = false, byLevel = false, lastArmed = false, quiet = false;
  int idleCalls = 0;                // (editor)
  double rate = 44100;
  float env = 0;
  float takePk = 0;                 // 9.70: the loudest sample of the take so far (a Threshold take that never got loud: dropped)
  i64 belowAt = -1;                 // Threshold: where the level went under Stop
  float hist[2][1024];
  int hpos = 0, hfill = 0;
  void begin(const SmpCtx& c, int pad, int eng, bool level, bool host, i64 len);
  void end(i64 at, int fades = 0);
  bool put(float l, float r);
};

// Heist - scenes and song (the classic SCENES and SONG pages)
#pragma once
#include "base.h"

static const int kEngineCount = 8;
// a scene: which pattern every engine plays and whether its Pattern Power is on
struct Scene {
  char name[32];
  bool used;
  signed char pat[kEngineCount];
  u8 power[kEngineCount];
  u8 start;   // 9.85 (as designed): START_*, the scene's own Start mode (an empty slot keeps one too)
};
static const int kSceneBanks = 6, kScenesPerBank = 16, kScenes = kSceneBanks * kScenesPerBank;
enum { START_IMMEDIATE, START_NEXT_BEAT, START_NEXT_BAR };

// the song: per engine lane, pattern blocks on a bar grid
struct SongClip {
  int engine, pattern;
  double start, len;   // beats
  double phase = 0;    // 9.23: where in its pattern the part starts (beats); kept when parts move
  bool sel = false;    // selected on the Song page (not saved)
};
struct Song {
  Vec<SongClip> clips;
  bool on = false;     // transport "Song": the song decides which pattern each engine plays
  double loopA = 0, loopB = 16;   // 9.21: the loop region (beats) the ruler shows while Loop is on
  int find(int engine, double beat) const;   // clip index playing at that beat, -1 none
  double end() const;
  void remove(int engine, double a, double b);   // clear [a, b) of a lane (clips are cut)
  void sort();
  // 10.19: the list never grows past the room kept for it (a move would free it under the audio thread)
  static const int kMaxClips = 4096;
  bool room(int k) const { return clips.n + k <= kMaxClips; }
};

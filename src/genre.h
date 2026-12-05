// 10.59 Generate: drum patterns by genre - fitting a pattern to a step length, musical variations from the genre's own
// habits, and writing a track into a Heist pattern. The sounds are picked in app.cpp. 10.67: the patterns are made from a
// model of each genre (genremodel.inc), new every time.
#pragma once
#include "base.h"
#include "seq.h"

int GenreCount();
const char* GenreName(int g);
int GenreFind(const char* name);           // -1 when unknown

struct GenStep { u8 step, vel, prob; signed char shift, pitch; u8 reps; };
struct GenTrack {
  int role = 0;      // ST_* (library.h)
  int len = 0;       // in steps of the groove's step length
  int n = 0;
  u32 snd = 0;       // the name hash of the sound the pattern was made with
  int groove = -1;   // where it came from
  int res = RES_16;  // its step length
  GenStep h[Pattern::kMaxSteps];
};
static const int kGenMaxTracks = 16;
struct GenGroove {
  int index = -1, genre = 0, res = RES_16, swing = 0, len = 0, n = 0;
  GenTrack t[kGenMaxTracks];
};

int GenGroovesOf(int genre, int* out, int max);   // fresh patterns of a genre to choose from (indices: genre + seed), how many
// a pattern's tracks, at another step length when it fits exactly (res -1: its own); false when it can't
bool GenLoad(int groove, int res, GenGroove& g);
bool GenFit(GenTrack& t, int fromRes, int toRes);   // one track to another step length (false: it doesn't fit)
// up to `edits` musical changes, from what the genre's patterns of this sound type do (where they hit, how hard): a hit
// added where they often hit, a seldom one off the beat taken away, or one moved a sixteenth to where they hit more; never
// a hit on a beat taken away, never a new hit where avoid[step] (another track of the same kind hits). Returns how many.
// (1/16, 1/32 and 1/64 steps only; other step lengths: none)
int GenVary(GenTrack& t, int genre, int res, u32& rng, int edits, const u8* avoid);
// another pattern's track of the same type for Mixed (-1 none); the result fits res and has length len (10.63: a longer one cut to it)
bool GenOtherTrack(int genre, int role, int notGroove, int res, int len, u32& rng, GenTrack& out);
// the sounds a genre's patterns used (name hashes)
bool GenSoundUsed(int genre, int role, u32 hash);
bool GenGenreHasRole(int genre, int role);
u32 GenNameHash(const char* path);   // the file name, lower case, without its folder and extension
// 10.63: the steps a pattern keeps at step length res - its own Steps, or (at another step length) as long in whole bars
int GenKeepSteps(const Pattern& P, int res);
// a track into a pattern row (cleared first), across patLen steps: a shorter track repeats, a longer one is cut (10.63)
void GenWrite(Pattern& P, int row, const GenTrack& t, int patLen);
// a pad of type a plays a track of type b
bool GenTypeFits(int padType, int role);
// 10.60 (a track row's dice): a random track of the genre for a pad of this kind, at step length res (-1: its own), as
// long as fitLen, a part of it or longer (10.63: repeated / cut to fitLen; 0: any length), not the one whose fingerprint
// (as written into fitLen steps) is notSig
bool GenRandomTrack(int genre, int padType, int res, int fitLen, u32 notSig, u32& rng, GenTrack& out);
u32 GenTrackSig(const GenTrack& t);              // the steps and velocities (as GenRowSig for the same notes)
u32 GenRowSig(const Pattern& P, int row);

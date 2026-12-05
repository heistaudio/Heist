// 9.17 Library: root folders the user adds are scanned (with every sub-folder) into one index of sounds.
// The original folders are never changed: the index only remembers where each sound is, what type it is
// (from its name, later from its sound) and when it was last seen. Shared by every Heist window in the process.
#pragma once
#include "base.h"
#include "sound.h"

// sound types (what the dice keeps a pad to)
enum {
  ST_NONE, ST_KICK, ST_808, ST_SNARE, ST_CLAP, ST_SNAP, ST_RIM, ST_HAT_CLOSED, ST_HAT_OPEN, ST_HAT, ST_SHAKER, ST_TAMB,
  ST_TOM, ST_CRASH, ST_RIDE, ST_CYMBAL, ST_PERC, ST_VOX, ST_FX, ST_MELODIC, ST_LOOP, ST_COUNT
};
const char* SoundTypeName(int t);          // "Kick", "Closed Hat", ... ("Unknown" for ST_NONE)
// the type a path's name says: the file name first, then its folders from the nearest up (stopping at skipChars,
// the length of the root folder's path, so a pack called "Drum Loops" does not make every sound a loop)
int TypeFromName(const char* path, int skipChars = 0);
// sounds a pad of type t may be swapped with: the same type, a generic hat / cymbal for the specific ones and back
bool TypeFits(int padType, int soundType);

static const int kSidTypes = 17;   // == SID_COUNT (soundid.h)

// type source: where the type came from
enum { TS_NONE, TS_NAME, TS_SOUND, TS_USER };

struct LibItem {
  Str path;
  int root = 0;       // index into roots
  int relOff = 0;     // where the path below the root starts
  int nameOff = 0;    // where the file name starts
  u8 type = ST_NONE, src = TS_NONE;   // the type the dice uses, and where it came from
  u8 ntype = ST_NONE;                 // what the name says
  u8 stype = ST_NONE, sconf = 0;      // what the sound says (the model's guess, 0..100 % sure)
  u8 feat = 0;                        // 0 not listened to yet, 1 measured, 2 could not be read
  u8 sid = 0;                         // 10.9: 1 when sp holds the sound identifier's probabilities
  u8 sidWant = 0;                     // 10.9: measured by an older version: the identifier still has to hear it
  u8 sp[kSidTypes] = {};              // 10.9: those probabilities (0..255) in soundid.h order
  long long size = 0, mtime = 0;
  float f[kFeat];                     // how it sounds (sound.h)
};
// 10.9: the identifier's class (soundid.h order) as a sound type
int SidToType(int sidClass);
// the type from the name, the user, or the sound (when the name says nothing and the guess is good enough)
void ResolveType(LibItem& it);
static const int kSoundConfMin = 60;

struct Library {
  Vec<Str> roots;
  Vec<LibItem> items;   // sorted by root, then path (natural order)
  int version = 0;      // bumped whenever items / roots change (the browser rebuilds its list)

  // main thread
  void addRoot(const char* path);      // adds and scans it (no-op if it or a folder above it is already there)
  void removeRoot(int i);              // forgets it (the files stay where they are)
  void rescan(int root = -1);          // -1 all
  bool scanning() const;
  int scanFound() const;               // sounds found so far by the running scan
  const char* scanRoot() const;        // the root being scanned ("" if none)
  void lock();
  void unlock();
  void poll();                         // call every frame: takes a finished scan's results
  // 9.17 listening: every sound is measured once in the background; then the sounds the names type teach a model
  // that types the rest
  bool listening() const;              // measuring or retyping now
  int listenDone() const, listenTotal() const;
  SoundModel model;                    // the scaling for "how alike" (ready once sounds are measured)
  int find(const char* path);          // item index or -1
  void setUserType(const char* path, int type);   // -1 back to automatic
  void retype();                       // the names / hand-set types changed: guess the unknown ones again
};
Library& Lib();          // created (and the index loaded) on first use
void LibAcquire();       // each editor window: keeps the scanner alive
void LibRelease();       // the last one stops a running scan (it resumes next time)
Str LibIndexPath();

// the browser's Library views are "folders" with these names: all sounds, or one root's
static const char* const kLibAll = "\x01lib:*";
static const char* const kFavSounds = "\x01" "fav";   // 9.21: the sounds marked as favourites (a list like the Library's)
inline bool IsLibPath(const char* p) { return p && p[0] == '\x01'; }
Str LibViewPath(int root);                      // -1 all
int LibViewRoot(const char* path);              // -1 all, -2 a root that is not there any more, -3 the favourite sounds

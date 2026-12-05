// 9.17 Library: see library.h
#include "library.h"
#include "files.h"
#include "soundid.h"
#include "plugin.h"   // (10.45: the version that wrote the index)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static const int kNameRules = PLUG_VERSION;   // 10.45: an index from another version has its types from names worked out again

// ---------------------------------------------------------------- sound types from names
static const char* const kTypeNames[ST_COUNT] = {"Unknown", "Kick", "808 / Bass", "Snare", "Clap", "Snap", "Rim", "Closed Hat", "Open Hat", "Hat",
                                                 "Shaker", "Tambourine", "Tom", "Crash", "Ride", "Cymbal", "Perc", "Vocal", "FX", "Melodic", "Loop"};
const char* SoundTypeName(int t) { return kTypeNames[t >= 0 && t < ST_COUNT ? t : 0]; }

bool TypeFits(int pad, int s) {
  if (pad == s) return true;
  if (pad == ST_HAT) return s == ST_HAT_CLOSED || s == ST_HAT_OPEN;
  if (pad == ST_HAT_CLOSED || pad == ST_HAT_OPEN) return s == ST_HAT;
  if (pad == ST_CYMBAL) return s == ST_CRASH || s == ST_RIDE;
  if (pad == ST_CRASH || pad == ST_RIDE) return s == ST_CYMBAL;
  return false;
}

// words of one name: lower case, split at anything not a letter or digit, between letters and digits and at
// camelCase ("HiHatClosed01" -> hi hat closed 01); a plural "s" is dropped from words longer than 3 letters
struct Words {
  char w[24][24];
  int n = 0;
  void add(const char* s, int len) {
    if (len <= 0 || n >= 24) return;
    len = Min(len, 23);
    for (int i = 0; i < len; i++) w[n][i] = (char)(s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]);
    if (len > 3 && w[n][len - 1] == 's' && w[n][len - 2] != 's') len--;
    w[n][len] = 0;
    n++;
  }
  void split(const char* s, int len) {
    int st = -1;
    auto kind = [](char c) { return (c >= 'a' && c <= 'z') ? 1 : (c >= 'A' && c <= 'Z') ? 2 : (c >= '0' && c <= '9') ? 3 : 0; };
    for (int i = 0; i <= len; i++) {
      int k = i < len ? kind(s[i]) : 0;
      if (st >= 0) {
        int pk = kind(s[i - 1]);
        int nk = i + 1 < len ? kind(s[i + 1]) : 0;
        bool brk = k == 0 || (k == 3) != (pk == 3) || (k == 2 && pk == 1) || (k == 2 && pk == 2 && nk == 1);   // "HHOpen" -> hh open
        if (brk) { add(s + st, i - st); st = -1; }
      }
      if (st < 0 && k) st = i;
    }
  }
  bool has(const char* a) const {
    for (int i = 0; i < n; i++)
      if (!strcmp(w[i], a)) return true;
    return false;
  }
  bool any(const char* const* list) const {
    for (int k = 0; list[k]; k++)
      if (has(list[k])) return true;
    return false;
  }
};

// one name's type (ST_NONE if it says nothing); `file` allows the short codes a file name uses (oh, ch, bd, sd)
static int TypeOfWords(const Words& w, bool file) {
  static const char* loop[] = {"loop", "bpm", "break", "breakbeat", "groove", "fill", nullptr};
  static const char* clap[] = {"clap", "handclap", "clp", "clapp", nullptr};   // (10.9: "cp" only in a file name - a folder named after a piano model can start with it)
  static const char* snap[] = {"snap", "fingersnap", "snp", nullptr};          // (10.9: not "click" - "wood click", "rim click")
  static const char* rim[] = {"rim", "rimshot", "sidestick", "sidestik", "rimclick", nullptr};
  static const char* hat[] = {"hat", "hihat", "hh", "hihats", "hhat", "hats", nullptr};
  // 10.9: not "hc" - on the classic drum machines HC / MC / LC are the congas
  static const char* hatC[] = {"chh", "closedhat", "clhat", "chat", "hhc", "hhclosed", "closedhh", "hihatclosed", "closedhihat", nullptr};
  static const char* hatO[] = {"ohh", "openhat", "ophat", "ohat", "hho", "ho", "hhopen", "openhh", "hihatopen", "openhihat", nullptr};
  static const char* closedW[] = {"closed", "close", "cl", "clsd", "ch", "tight", "pedal", nullptr};
  static const char* openW[] = {"open", "op", "opn", "oh", nullptr};
  static const char* shaker[] = {"shaker", "shake", "shk", "maraca", "cabasa", nullptr};
  static const char* tamb[] = {"tamb", "tambourine", "tambo", "tamborine", "tambourin", nullptr};
  static const char* crash[] = {"crash", "crsh", nullptr};
  static const char* ride[] = {"ride", nullptr};
  static const char* cym[] = {"cymbal", "cym", "splash", "china", "cymb", "cy", nullptr};
  static const char* tom[] = {"tom", "tomtom", "floortom", "toms", "lt", "mt", "ht", nullptr};
  static const char* snare[] = {"snare", "snr", "snar", "snre", nullptr};
  static const char* kick[] = {"kick", "kik", "kck", "kic", "bassdrum", "kickdrum", nullptr};
  static const char* bass[] = {"808", "bass", "sub", "reese", "subbass", nullptr};
  static const char* perc[] = {"perc", "percussion", "conga", "bongo", "cowbell", "cb", "block", "woodblock", "clave", "guiro", "triangle",
                               "timbale", "agogo", "djembe", "tabla", "wood", "metal", "knock", "foley", "stick", nullptr};   // (9.72: not "hit" - "Kick Hit", "Hit 01")
  static const char* vox[] = {"vox", "vocal", "voice", "chant", "adlib", "shout", "acapella", "acappella", nullptr};
  static const char* fx[] = {"fx", "sfx", "riser", "sweep", "impact", "noise", "whoosh", "uplifter", "downlifter", "transition", "reverse",
                             "atmo", "texture", "glitch", "laser", "zap", "scratch", "vinyl", nullptr};
  static const char* mel[] = {"synth", "key", "piano", "lead", "stab", "chord", "pluck", "bell", "guitar", "string", "brass",
                              "organ", "melody", "arp", "flute", "pad", nullptr};
  // 10.9: percussion instruments by name come before the hats, the melodic words ("Bell Tree", "Triangle piano")
  //       and the drum machine codes
  static const char* percInst[] = {"conga", "bongo", "cowbell", "clave", "claves", "woodblock", "agogo", "timbale", "djembe", "tabla",
                                   "guiro", "triangle", "castanet", "castanets", "vibraslap", "cajon", "darbuka", "udu", "belltree", nullptr};
  // 10.9: orchestral instruments: "Bass Clarinet", "Bass Recorder" are not a bass
  static const char* orch[] = {"clarinet", "flute", "oboe", "bassoon", "trombone", "tuba", "sax", "saxophone", "cello",
                               "violin", "viola", "harp", "marimba", "vibraphone", "xylophone", "glockenspiel", "celesta", "trumpet", nullptr};
  bool recorder = w.has("recorder") && !w.has("field") && !w.has("tape");   // the flute, not a "Field Recorder"
  bool orchW = w.any(orch) || recorder;
  // 9.72: a snare played as a rimshot ("Snare Rim 03", "SD Rimshot") is still a snare; only a side / cross stick or a rim
  //       on its own is a rim (as the 808's RS)
  static const char* stickW[] = {"sidestick", "sidestik", "crossstick", "xstick", "rimclick", "stick", "side", "cross", "click", nullptr};
  bool snareW = w.any(snare) || w.has("sd") || (file && w.has("sn"));
  if (w.any(loop)) return ST_LOOP;
  if (w.any(clap) || (file && w.has("cp"))) return ST_CLAP;
  if (w.any(rim) && snareW && !w.any(stickW)) return ST_SNARE;
  if (w.any(rim) && w.any(tom)) return ST_TOM;   // 10.9: "Tom Rim" is a tom played on the rim
  // "Side Stick", "SideStick-2", and "stick" with nothing but numbers / single letters ("stick-l", "Stick 2"); not "Ride Stick"
  bool stickOnly = file && w.has("stick");   // (a "Sticks" folder may be drumsticks)
  for (int i = 0; i < w.n && stickOnly; i++)
    if (strcmp(w.w[i], "stick") && w.w[i][0] >= 'a' && w.w[i][0] <= 'z' && w.w[i][1]) stickOnly = false;
  bool sideStick = (w.has("stick") && (w.has("side") || w.has("cross"))) || stickOnly || w.has("xstick") || w.has("crossstick");
  if (w.any(rim) || sideStick || (file && w.has("rs"))) return ST_RIM;
  bool kickW = w.any(kick) || (w.has("bass") && w.has("drum")) || w.has("bd") || (file && w.has("kd"));
  if ((w.any(percInst) || (w.has("bell") && w.has("tree"))) && !w.any(hat) && !kickW && !snareW) return ST_PERC;   // ("Cajon Kick" is a kick)
  bool hh = w.any(hat) || (w.has("hi") && w.has("hat"));
  if (w.any(hatO) || (hh && w.any(openW)) || (file && (w.has("oh") || w.has("ohh")))) return ST_HAT_OPEN;
  if (w.any(hatC) || (hh && w.any(closedW)) || (file && w.has("chh"))) return ST_HAT_CLOSED;
  if (hh) return ST_HAT;
  if (w.any(shaker)) return ST_SHAKER;
  if (w.any(tamb)) return ST_TAMB;
  if (w.any(crash)) return ST_CRASH;
  if (w.any(ride)) return ST_RIDE;
  if (w.any(cym)) return ST_CYMBAL;
  if (w.any(tom)) return ST_TOM;
  if (snareW) return ST_SNARE;
  if (kickW) return ST_KICK;
  // the classic drum machines' two-letter names (after kick / snare / tom: "Kick CH" is a kick),
  //   only in a short file name ("13.CH.808", "LC 2"): not in "C3 Strings Ch 2"
  int alpha = 0;
  for (int i = 0; i < w.n; i++)
    if (w.w[i][0] >= 'a' && w.w[i][0] <= 'z') alpha++;
  if (file && alpha <= 2) {
    if (w.has("lc") || w.has("mc") || w.has("hc") || w.has("cb")) return ST_PERC;   // the congas, the cowbell
    if (w.has("ma")) return ST_SHAKER;                                              // maracas
    if (w.has("cl") && w.has("808")) return ST_PERC;                               // claves ("CL.808")
    if (w.has("ch") && !w.any(clap)) return ST_HAT_CLOSED;                          // closed hat
  }
  if (w.any(snap)) return ST_SNAP;
  if (w.any(bass) && !orchW) {
    // 10.9: a folder named after the drum machine ("808 Kit", "808 Drums", "Rhythm 808") is not a bass folder; any
    //       other folder with "808" is ("808s", "Trap 808", "808 Glide", "808 One Shots")
    static const char* machine[] = {"kit", "drum", "drums", "machine", "tr", "rhythm", "composer", "mini", nullptr};
    bool otherBass = false;
    for (int k = 0; bass[k]; k++)
      if (strcmp(bass[k], "808") && w.has(bass[k])) otherBass = true;
    if (file || otherBass || w.has("basse") || !w.any(machine)) return ST_808;
  }
  if (w.has("perc") || w.has("percussion")) return ST_PERC;   // 10.9: "Perc Bell" is a percussion sound
  if (w.any(vox)) return ST_VOX;
  if (w.any(fx) || w.has("siren") || w.has("airhorn") || (w.has("horn") && (w.has("air") || w.has("car")))) return ST_FX;
  if (w.any(mel) || orchW) return ST_MELODIC;
  if (w.any(perc)) return ST_PERC;
  return ST_NONE;
}

// 9.72: how many different kinds a folder's name mentions
static int FolderKinds(const Words& w) {
  int seen[ST_COUNT] = {}, n = 0;
  for (int i = 0; i < w.n; i++) {
    if (!strcmp(w.w[i], "808") || !strcmp(w.w[i], "909") || !strcmp(w.w[i], "707") || !strcmp(w.w[i], "606")) continue;   // ("808 Kicks")
    Words one;
    one.add(w.w[i], (int)strlen(w.w[i]));
    int t = TypeOfWords(one, false);
    if (t == ST_HAT_OPEN || t == ST_HAT_CLOSED) t = ST_HAT;
    if (t > ST_NONE && t != ST_LOOP && !seen[t]) { seen[t] = 1; n++; }
  }
  return n;
}

int TypeFromName(const char* path, int skip) {
  int len = (int)strlen(path);
  skip = Clamp(skip, 0, len);
  // the parts below the root, nearest first: the file name (without its extension), then each folder
  int end = len;
  const char* dot = strrchr(path, '.');
  const char* base = PathFileName(path);
  if (dot && dot > base) end = (int)(dot - path);
  int st = (int)(base - path);
  bool file = true;
  int folderType = ST_NONE;
  bool loopFolder = false;
  static const char* openW[] = {"open", "op", "opn", "oh", "ohh", nullptr};
  static const char* closedW[] = {"closed", "close", "cl", "clsd", "chh", "tight", "pedal", nullptr};
  bool sawOpen = false, sawClosed = false;   // "Hats/Open/x.wav": the word sits in a folder of its own
  auto refine = [&](int t) { return t == ST_HAT ? (sawOpen ? ST_HAT_OPEN : sawClosed ? ST_HAT_CLOSED : t) : t; };
  while (st >= skip) {
    Words w;
    w.split(path + st, end - st);
    int t = TypeOfWords(w, file);
    if (!file && t != ST_NONE && t != ST_LOOP && FolderKinds(w) >= 2) t = ST_NONE;   // 9.72: "Snares & Rims" says nothing about one
    if (w.any(openW)) sawOpen = true;
    if (w.any(closedW)) sawClosed = true;
    t = refine(t);
    if (!file) {
      if (t == ST_LOOP) loopFolder = true;
      else if (folderType == ST_NONE && t != ST_NONE) folderType = t;
    } else if (t != ST_NONE && t != ST_LOOP) {
      // the file name says it; a loops folder still makes it a loop (a "kick loop") - checked below
      folderType = -t;
    } else if (t == ST_LOOP) return ST_LOOP;
    file = false;
    // up one folder
    end = st - 1;
    if (end <= skip) break;
    int s = end - 1;
    while (s >= skip && path[s] != '/' && path[s] != '\\') s--;
    st = s + 1;
    if (st < skip) break;
  }
  if (loopFolder) return ST_LOOP;
  if (folderType < 0) return refine(-folderType);
  return refine(folderType);
}

// ---------------------------------------------------------------- threads
#ifdef _WIN32
struct Mutex {
  CRITICAL_SECTION cs;
  void init() { InitializeCriticalSection(&cs); }
  void lock() { EnterCriticalSection(&cs); }
  void unlock() { LeaveCriticalSection(&cs); }
};
typedef HANDLE ThreadH;
static DWORD WINAPI ThreadTramp(void* a);
static ThreadH StartThread(void* arg) { return CreateThread(nullptr, 0, ThreadTramp, arg, 0, nullptr); }
static void JoinThread(ThreadH h) { WaitForSingleObject(h, INFINITE); CloseHandle(h); }
#else
struct Mutex {
  pthread_mutex_t m;
  void init() { pthread_mutex_init(&m, nullptr); }
  void lock() { pthread_mutex_lock(&m); }
  void unlock() { pthread_mutex_unlock(&m); }
};
typedef pthread_t ThreadH;
static void* ThreadTramp(void* a);
static ThreadH StartThread(void* arg) { pthread_t t; pthread_create(&t, nullptr, ThreadTramp, arg); return t; }
static void JoinThread(ThreadH h) { pthread_join(h, nullptr); }
#endif

// ---------------------------------------------------------------- the scanner and the listener
static_assert(kSidTypes == SID_COUNT, "library.h kSidTypes must match soundid.h");
int SidToType(int c) {
  static const u8 map[SID_COUNT] = {ST_KICK, ST_808, ST_SNARE, ST_CLAP, ST_RIM, ST_HAT_CLOSED, ST_HAT_OPEN, ST_SHAKER, ST_TAMB,
                                    ST_TOM, ST_CRASH, ST_RIDE, ST_PERC, ST_VOX, ST_FX, ST_MELODIC, ST_LOOP};
  return c >= 0 && c < SID_COUNT ? map[c] : ST_NONE;
}

// 10.9: a name that only says "Hat" or "Cymbal" is made exact by the sound when the identifier is clearly sure
static int RefineByEar(const LibItem& it, int t) {
  if (!it.sid) return t;
  int a = -1, b = -1, ta = 0, tb = 0;
  if (t == ST_HAT) { a = SID_HATC; b = SID_HATO; ta = ST_HAT_CLOSED; tb = ST_HAT_OPEN; }
  else if (t == ST_CYMBAL) { a = SID_CRASH; b = SID_RIDE; ta = ST_CRASH; tb = ST_RIDE; }
  else return t;
  int pa = it.sp[a], pb = it.sp[b];
  if (pa + pb < 64) return t;           // the sound doesn't think it's either: keep what the name says
  if (pa > 3 * pb) return ta;
  if (pb > 3 * pa) return tb;
  return t;
}

void ResolveType(LibItem& it) {
  if (it.src == TS_USER) return;
  if (it.ntype) { it.type = (u8)RefineByEar(it, it.ntype); it.src = TS_NAME; }
  else if (it.feat == 1 && it.stype && it.sconf >= kSoundConfMin) { it.type = it.stype; it.src = TS_SOUND; }
  else { it.type = ST_NONE; it.src = TS_NONE; }
}

// 10.9: what the sound says: the identifier's probabilities, with a vote from the user's own named sounds that
// sound alike (knnType / knnConf, 0 if none) - the library's own naming teaches it
static void SoundGuess(LibItem& it, int knnType, float knnConf) {
  if (!it.sid) {   // no identifier (an old index entry, or a silent file): the neighbours alone, as before
    it.stype = (u8)knnType;
    it.sconf = (u8)Clamp((int)lroundf(knnConf * 100), 0, 100);
    return;
  }
  float p[ST_COUNT] = {};
  for (int c = 0; c < SID_COUNT; c++) p[SidToType(c)] += it.sp[c] / 255.f;
  if (knnType > ST_NONE && knnType < ST_COUNT && knnType != ST_LOOP) {
    int t = knnType;
    if (t == ST_HAT) t = p[ST_HAT_CLOSED] >= p[ST_HAT_OPEN] ? ST_HAT_CLOSED : ST_HAT_OPEN;
    else if (t == ST_CYMBAL) t = p[ST_CRASH] >= p[ST_RIDE] ? ST_CRASH : ST_RIDE;
    p[t] += 0.4f * Clamp(knnConf, 0.f, 1.f);
  }
  float sum = 0;
  int best = ST_NONE;
  for (int t = 1; t < ST_COUNT; t++) {
    sum += p[t];
    if (best == ST_NONE || p[t] > p[best]) best = t;
  }
  it.stype = (u8)best;
  it.sconf = (u8)(sum > 0 ? Clamp((int)lroundf(p[best] / sum * 100), 0, 100) : 0);
}

struct Scan {
  Str root;
  Vec<LibItem> found;
};
struct AnaJob { Str path; long long size, mtime; };
struct AnaRes { Str path; long long size, mtime; bool ok, sidOk; float f[kFeat]; float sp[SID_COUNT]; };
struct ClsJob {
  Vec<float> train;  Vec<u8> tt;   // the sounds with a known type
  Vec<float> query;  Vec<Str> qpath;
  Vec<float> all;                  // every measured sound (the scaling)
  Vec<u8> out; Vec<float> conf;
  SoundModel model;
};
struct LibPriv {
  Library lib;
  Mutex mx;
  Vec<Str> queue;        // roots waiting to be scanned
  Vec<Scan*> done;       // finished scans for poll
  Vec<AnaJob> ana;       // sounds waiting to be measured
  Vec<AnaRes*> anaDone;
  ClsJob* cls = nullptr; // a typing job waiting / running
  ClsJob* clsDone = nullptr;
  ThreadH th{};
  bool running = false;  // a scanner thread exists (joined in poll / release)
  int finished = 0;      // the thread has returned
  int quit = 0;
  int found = 0;
  int anaTotal = 0, anaCount = 0;
  int inFlight = 0;      // sounds the listener took and has not handed back yet
  bool needType = false; // main thread: measure / names changed since the last typing
  bool typing = false;   // a typing job is out
  int typesMoved = 0;    // 10.9: types changed by the identifier since the browser last rebuilt
  Str cur;
  int users = 0;
  bool dirty = false;    // 10.45: measurements not written to the index yet
  // path -> item (main thread)
  Vec<int> hash;
  int hashVer = -1;
};
static LibPriv* gLib = nullptr;

static int CmpItem(const void* a, const void* b) {
  const LibItem* x = (const LibItem*)a;
  const LibItem* y = (const LibItem*)b;
  return NaturalCompare(x->path.c(), y->path.c());
}

#ifdef _WIN32
static Str FromW(const wchar_t* w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  Str s;
  if (n <= 0) return s;
  char* buf = (char*)malloc(n);
  WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, n, nullptr, nullptr);
  s.set(buf);
  free(buf);
  return s;
}
static wchar_t* ToW(const char* s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
  wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * (n + 4));
  MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}
#endif

static void Walk(LibPriv* g, const Str& root, Scan* sc) {
  Vec<Str> stack;
  stack.push(root);
  int rootLen = root.len;
  while (stack.n && !AtomicLoad(&g->quit)) {
    Str dir = stack.last();
    stack.pop();
#ifdef _WIN32
    Str pat = JoinPath(dir.c(), "*");
    wchar_t* wp = ToW(pat.c());
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wp, &fd);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
      Str name = FromW(fd.cFileName);
      if (name.c()[0] == '.' || name == "__MACOSX") continue;
      Str full = JoinPath(dir.c(), name.c());
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) stack.push(full);
        continue;
      }
      if (!IsAudioFile(name.c())) continue;
      LibItem& it = sc->found.add();
      it.path = full;
      it.size = ((long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
      it.mtime = ((long long)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR* d = opendir(dir.c());
    if (!d) continue;
    while (struct dirent* de = readdir(d)) {
      if (de->d_name[0] == '.' || !strcmp(de->d_name, "__MACOSX")) continue;
      Str full = JoinPath(dir.c(), de->d_name);
      struct stat st;
      if (lstat(full.c(), &st) != 0) continue;
      if (S_ISLNK(st.st_mode)) {   // a link to a file counts; links to folders are skipped (no loops)
        if (stat(full.c(), &st) != 0 || S_ISDIR(st.st_mode)) continue;
      }
      if (S_ISDIR(st.st_mode)) { stack.push(full); continue; }
      if (!IsAudioFile(de->d_name)) continue;
      LibItem& it = sc->found.add();
      it.path = full;
      it.size = st.st_size;
      it.mtime = st.st_mtime;
    }
    closedir(d);
#endif
    AtomicStore(&g->found, sc->found.n);
  }
  for (int i = 0; i < sc->found.n; i++) {
    LibItem& it = sc->found[i];
    it.relOff = Min(rootLen + 1, it.path.len);
    it.nameOff = (int)(PathFileName(it.path.c()) - it.path.c());
    it.ntype = (u8)TypeFromName(it.path.c(), it.relOff);
    ResolveType(it);
  }
  if (sc->found.n > 1) qsort(sc->found.d, sc->found.n, sizeof(LibItem), CmpItem);   // LibItem holds owned pointers only: a byte move is safe
}

static void RunTyping(ClsJob* j, const int* quit) {
  int na = j->all.n / kFeat;
  j->model.fit(j->all.d, na);
  if (j->tt.n) j->model.weigh(j->train.d, j->tt.d, j->tt.n);   // 9.72: what tells the known types apart counts more
  int nq = j->query.n / kFeat;
  j->out.clear(); j->conf.clear();
  if (!j->out.reserve(nq) || !j->conf.reserve(nq)) return;   // (10.75: no memory - not typed this time)
  for (int i = 0; i < nq; i++) { j->out.push(0); j->conf.push(0); }
  if (j->tt.n && nq) ClassifyKnn(j->model, j->train.d, j->tt.d, j->tt.n, j->query.d, nq, 9, j->out.d, j->conf.d, quit);   // (10.45: stops when Heist closes)
}

#ifdef _WIN32
static DWORD WINAPI ThreadTramp(void* a)
#else
static void* ThreadTramp(void* a)
#endif
{
  LibPriv* g = (LibPriv*)a;
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);   // never in the way of the audio
#else
  setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 15);
#endif
  for (;;) {
    if (AtomicLoad(&g->quit)) break;
    g->mx.lock();
    if (g->queue.n) {   // 1. scans
      Str root = g->queue[0];
      g->queue.removeAt(0);
      g->cur = root;
      g->mx.unlock();
      AtomicStore(&g->found, 0);
      Scan* sc = new Scan;
      sc->root = root;
      Walk(g, root, sc);
      if (AtomicLoad(&g->quit)) { delete sc; break; }
      g->mx.lock();
      g->done.push(sc);
      g->cur = "";
      g->mx.unlock();
      continue;
    }
    if (g->ana.n) {   // 2. measure the next sounds (a few at a time, so a rescan can come first)
      Vec<AnaJob> batch;
      int take = Min(g->ana.n, 16);
      for (int i = 0; i < take; i++) batch.push(g->ana[g->ana.n - 1 - i]);
      for (int i = 0; i < take; i++) g->ana.pop();
      g->inFlight = take;
      g->mx.unlock();
      Vec<AnaRes*> res;
      for (int i = 0; i < batch.n && !AtomicLoad(&g->quit); i++) {
        AnaRes* r = new AnaRes;
        r->path = batch[i].path;
        r->size = batch[i].size;
        r->mtime = batch[i].mtime;
        r->ok = AnalyzeFileEx(batch[i].path.c(), r->f, r->sp, &r->sidOk);
        res.push(r);
        AtomicAdd(&g->anaCount, 1);
      }
      g->mx.lock();
      for (int i = 0; i < res.n; i++) g->anaDone.push(res[i]);
      g->inFlight = 0;
      g->mx.unlock();
      continue;
    }
    if (g->cls) {   // 3. type the unknown sounds from the known ones
      ClsJob* j = g->cls;
      g->cls = nullptr;
      g->mx.unlock();
      RunTyping(j, &g->quit);
      g->mx.lock();
      if (g->clsDone) delete g->clsDone;
      g->clsDone = j;
      g->mx.unlock();
      continue;
    }
    g->mx.unlock();
    break;
  }
  AtomicStore(&g->finished, 1);
  return 0;
}

static void StartScanner(LibPriv* g) {
  if (g->running) return;
  g->running = true;
  g->finished = 0;
  AtomicStore(&g->quit, 0);
  g->th = StartThread(g);
}

// ---------------------------------------------------------------- the index file
Str LibIndexPath() {
  Str cfg = ConfigPath();
  if (cfg.empty()) return cfg;
  Str dir;
  dir.set(cfg.c(), (int)(PathFileName(cfg.c()) - cfg.c()));
  dir.append("Heist-library.txt");
  return dir;
}

static const char kHex[] = "0123456789abcdef";
static void SaveIndex(Library& L) {
  Str p = LibIndexPath();
  if (p.empty()) return;
  Vec<char> out;
  bool oom = false;
  auto put = [&](const char* s, int n = -1) { if (n < 0) n = (int)strlen(s); if (!out.reserve(out.n + n)) { oom = true; return; } memcpy(out.d + out.n, s, n); out.n += n; };
  put("heistlib 3\n");
  put(Str::fmt("names %d\n", kNameRules).c());   // 10.45: types from names made by this version
  for (int r = 0; r < L.roots.n; r++) { put("root\t"); put(L.roots[r].c()); put("\n"); }
  char b[160];
  char fx[kFeat * 4 + 2];
  for (int i = 0; i < L.items.n; i++) {
    const LibItem& it = L.items[i];
    snprintf(b, sizeof b, "f\t%d\t%lld\t%lld\t%d\t%d\t%d\t%d\t%d\t%d\t", it.root, it.size, it.mtime, it.type, it.src, it.ntype, it.stype, it.sconf, it.feat);
    put(b);
    if (it.feat == 1) {   // the measurements: 4 hex digits each (thousandths, -32.768 .. 32.767)
      for (int d = 0; d < kFeat; d++) {
        int v = (int)lroundf(Clamp(it.f[d], -32.f, 32.f) * 1000.f) & 0xFFFF;
        fx[d * 4] = kHex[v >> 12]; fx[d * 4 + 1] = kHex[(v >> 8) & 15]; fx[d * 4 + 2] = kHex[(v >> 4) & 15]; fx[d * 4 + 3] = kHex[v & 15];
      }
      put(fx, kFeat * 4);
      // 10.9: then the identifier's probabilities, 2 hex digits each ("--" when it couldn't tell); older
      //       versions read only the first kFeat * 4 digits, so the index stays readable by them
      if (it.sid) {
        for (int c = 0; c < kSidTypes; c++) { fx[c * 2] = kHex[it.sp[c] >> 4]; fx[c * 2 + 1] = kHex[it.sp[c] & 15]; }
        put(fx, kSidTypes * 2);
      } else if (!it.sidWant) put("--");   // (nothing while it still waits for the identifier: it listens next time)
    } else put("-");
    put("\t");
    put(it.path.c() + it.relOff);
    put("\n");
  }
  if (oom) return;   // (10.75: no memory - the index on disk stays as it was, not half written)
  WriteWholeFile(p.c(), out.d, out.n);
  if (gLib) gLib->dirty = false;
}

static int HexV(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 0; }

static void LoadIndex(Library& L) {
  Vec<u8> buf;
  Str p = LibIndexPath();
  if (p.empty() || !ReadWholeFile(p.c(), buf)) return;
  buf.push(0);
  char* line = (char*)buf.d;
  int ver = 1;
  bool sameNames = false;   // 10.45: written by this version - the types from names are kept, not worked out again
  while (*line) {
    char* eol = strchr(line, '\n');
    if (eol) *eol = 0;
    int len = (int)strlen(line);
    if (len && line[len - 1] == '\r') line[--len] = 0;
    if (!strncmp(line, "heistlib ", 9)) ver = atoi(line + 9);
    else if (!strncmp(line, "names ", 6)) sameNames = atoi(line + 6) == kNameRules;
    else if (!strncmp(line, "root\t", 5)) L.roots.push(Str(line + 5));
    else if (!strncmp(line, "f\t", 2)) {
      int want = ver >= 2 ? 11 : 6;
      char* f[12];
      int nf = 0;
      char* s = line + 2;
      f[nf++] = s;
      while (nf < want && (s = strchr(s, '\t'))) { *s++ = 0; f[nf++] = s; }
      if (nf == want) {
        int r = atoi(f[0]);
        if (r >= 0 && r < L.roots.n) {
          LibItem& it = L.items.add();
          it.root = r;
          it.size = atoll(f[1]);
          it.mtime = atoll(f[2]);
          it.type = (u8)Clamp(atoi(f[3]), 0, ST_COUNT - 1);
          it.src = (u8)Clamp(atoi(f[4]), 0, 3);
          const char* rel = f[want - 1];
          if (ver >= 2) {
            it.ntype = (u8)Clamp(atoi(f[5]), 0, ST_COUNT - 1);
            it.stype = (u8)Clamp(atoi(f[6]), 0, ST_COUNT - 1);
            it.sconf = (u8)Clamp(atoi(f[7]), 0, 100);
            it.feat = (u8)Clamp(atoi(f[8]), 0, 2);
            if (it.feat == 1 && (int)strlen(f[9]) >= kFeat * 4) {
              for (int d = 0; d < kFeat; d++) {
                const char* h = f[9] + d * 4;
                int v = (HexV(h[0]) << 12) | (HexV(h[1]) << 8) | (HexV(h[2]) << 4) | HexV(h[3]);
                it.f[d] = (float)(short)v / 1000.f;
              }
            } else if (it.feat == 1) it.feat = 0;
            if (ver < 3 && it.feat == 1) it.feat = 0;   // 9.72: more measurements per sound - listen again
            if (it.feat == 1) {   // 10.9: the identifier's part after the measurements; none (an older index): listen again
              const char* x = f[9] + kFeat * 4;
              if ((int)strlen(x) >= kSidTypes * 2) {
                for (int c = 0; c < kSidTypes; c++) it.sp[c] = (u8)((HexV(x[c * 2]) << 4) | HexV(x[c * 2 + 1]));
                it.sid = 1;
              } else if (x[0] != '-') it.sidWant = 1;   // keep the measurements and the type; only the identifier listens
            }
          } else it.ntype = it.src == TS_NAME ? it.type : 0;
          it.path = JoinPath(L.roots[r].c(), rel);
          it.relOff = Min(L.roots[r].len + 1, it.path.len);
          it.nameOff = (int)(PathFileName(it.path.c()) - it.path.c());
          if (!(sameNames && ver >= 2)) it.ntype = (u8)TypeFromName(it.path.c(), it.relOff);   // 9.72: names are read again with the newer rules
          ResolveType(it);
        }
      }
    }
    if (!eol) break;
    line = eol + 1;
  }
  if (!sameNames && L.items.n && gLib) gLib->dirty = true;   // 10.45: an older index: written again (with the version line) on close
}

// ---------------------------------------------------------------- Library
static void QueueListening(LibPriv* g);

Library& Lib() {
  if (!gLib) {
    gLib = new LibPriv;
    gLib->mx.init();
    LoadIndex(gLib->lib);
    gLib->lib.version = 1;
    // the scaling for "how alike", from what was measured before
    Vec<float> all;
    int nf = 0;   // (10.75: room for all of them first - a value missed would shift every one after it)
    for (int i = 0; i < gLib->lib.items.n; i++) nf += gLib->lib.items[i].feat == 1;
    if (nf > 0 && all.reserve(nf * kFeat))
    for (int i = 0; i < gLib->lib.items.n; i++)
      if (gLib->lib.items[i].feat == 1)
        for (int d = 0; d < kFeat; d++) all.push(gLib->lib.items[i].f[d]);
    if (all.n) gLib->lib.model.fit(all.d, all.n / kFeat);
  }
  return gLib->lib;
}

void LibAcquire() {
  Lib();
  if (gLib->users++ == 0) QueueListening(gLib);   // sounds not measured last time
}

void LibRelease() {
  if (!gLib) return;
  if (--gLib->users > 0) return;
  if (gLib->running) {
    AtomicStore(&gLib->quit, 1);
    JoinThread(gLib->th);
    gLib->running = false;
  }
  gLib->mx.lock();
  for (int i = 0; i < gLib->done.n; i++) delete gLib->done[i];
  gLib->done.clear();
  gLib->queue.clear();
  gLib->ana.clear();
  for (int i = 0; i < gLib->anaDone.n; i++) delete gLib->anaDone[i];
  gLib->anaDone.clear();
  if (gLib->cls) { delete gLib->cls; gLib->cls = nullptr; }
  if (gLib->clsDone) { delete gLib->clsDone; gLib->clsDone = nullptr; }
  if (gLib->typing) gLib->needType = true;   // (10.45: cut short - typed again when Heist opens next)
  gLib->typing = false;
  gLib->anaTotal = gLib->anaCount = 0;
  gLib->mx.unlock();
  if (gLib->dirty) SaveIndex(gLib->lib);   // 10.45: only when something changed (it was written on every close)
}

static bool Under(const char* path, const char* root) {   // path is root or inside it
  int n = (int)strlen(root);
  if (strncmp(path, root, n)) return false;
  return path[n] == 0 || path[n] == '/' || path[n] == '\\' || (n > 0 && (root[n - 1] == '/' || root[n - 1] == '\\'));
}

void Library::addRoot(const char* path) {
  if (!path || !*path) return;
  Str p(path);
  while (p.len > 1 && (p.c()[p.len - 1] == '/' || p.c()[p.len - 1] == '\\') && !(p.len == 3 && p.c()[1] == ':')) p.set(p.c(), p.len - 1);
  for (int i = 0; i < roots.n; i++)
    if (Under(p.c(), roots[i].c())) return;   // already in (itself or inside one)
  // a folder above roots that are already in replaces them
  for (int i = roots.n - 1; i >= 0; i--)
    if (Under(roots[i].c(), p.c())) removeRoot(i);
  roots.push(p);
  version++;
  SaveIndex(*this);
  rescan(roots.n - 1);
}

void Library::removeRoot(int r) {
  if (r < 0 || r >= roots.n) return;
  Vec<LibItem> keep;
  if (!keep.reserve(items.n)) return;   // (10.75: no memory - the folder stays for now)
  for (int i = 0; i < items.n; i++)
    if (items[i].root != r) {
      keep.push(items[i]);
      if (keep.last().root > r) keep.last().root--;
    }
  items.swapWith(keep);   // (10.75: no copy - can't fail half way)
  roots.removeAt(r);
  version++;
  if (gLib) gLib->needType = true;
  SaveIndex(*this);
}

void Library::rescan(int r) {
  Lib();
  gLib->mx.lock();
  for (int i = 0; i < roots.n; i++) {
    if (r >= 0 && i != r) continue;
    bool queued = false;
    for (int k = 0; k < gLib->queue.n; k++)
      if (gLib->queue[k] == roots[i].c()) queued = true;
    if (!queued) gLib->queue.push(roots[i]);
  }
  gLib->mx.unlock();
  StartScanner(gLib);
}

bool Library::scanning() const {
  if (!gLib || !gLib->running) return false;
  gLib->mx.lock();
  bool s = gLib->queue.n > 0 || !gLib->cur.empty();
  gLib->mx.unlock();
  return s;
}
int Library::scanFound() const { return gLib ? AtomicLoad(&gLib->found) : 0; }
const char* Library::scanRoot() const {
  static Str cur;
  if (!gLib) return "";
  gLib->mx.lock();
  cur = gLib->cur;
  gLib->mx.unlock();
  return cur.c();
}
void Library::lock() { gLib->mx.lock(); }
void Library::unlock() { gLib->mx.unlock(); }
bool Library::listening() const { return gLib && (gLib->anaTotal > 0 || gLib->typing); }
int Library::listenDone() const { return gLib ? AtomicLoad(&gLib->anaCount) : 0; }
int Library::listenTotal() const { return gLib ? gLib->anaTotal : 0; }

static u32 HashPath(const char* s) {
  u32 h = 2166136261u;
  while (*s) { h ^= (u8)*s++; h *= 16777619u; }
  return h;
}
int Library::find(const char* path) {
  LibPriv* g = gLib;
  if (!g) return -1;
  if (g->hashVer != version || g->hash.n < items.n * 2) {
    int cap = 64;
    while (cap < items.n * 2 + 1) cap *= 2;
    g->hash.clear();
    if (!g->hash.reserve(cap)) { g->hashVer = -1; return -1; }   // (10.75: no memory - not found this time)
    for (int i = 0; i < cap; i++) g->hash.push(-1);
    for (int i = 0; i < items.n; i++) {
      u32 k = HashPath(items[i].path.c()) & (cap - 1);
      while (g->hash[k] >= 0) k = (k + 1) & (cap - 1);
      g->hash[k] = i;
    }
    g->hashVer = version;
  }
  int cap = g->hash.n;
  if (!cap) return -1;
  u32 k = HashPath(path) & (cap - 1);
  while (g->hash[k] >= 0) {
    if (items[g->hash[k]].path == path) return g->hash[k];
    k = (k + 1) & (cap - 1);
  }
  return -1;
}

void Library::setUserType(const char* path, int t) {
  int i = find(path);
  if (i < 0) return;
  LibItem& it = items[i];
  if (t < 0) { it.src = TS_NONE; ResolveType(it); }
  else { it.type = (u8)t; it.src = TS_USER; }
  version++;
  if (gLib) gLib->needType = true;   // a sound typed by hand teaches the model too
  SaveIndex(*this);
}

void Library::retype() { if (gLib) gLib->needType = true; }

// every sound not measured yet goes to the listener
static void QueueListening(LibPriv* g) {
  Library& L = g->lib;
  g->mx.lock();
  int before = g->ana.n;
  // what is queued already (by path) is not queued twice
  Vec<int> want;
  for (int i = 0; i < L.items.n; i++) {
    if (L.items[i].feat != 0 && !(L.items[i].feat == 1 && L.items[i].sidWant)) continue;
    if (L.items[i].size > 16 * 1024 * 1024) { L.items[i].feat = 2; continue; }   // a long recording, not a one-shot: its name will do
    want.push(i);
  }
  if (want.n) {
    if (g->ana.n) {   // rare (a rescan while listening): start the list over
      g->ana.clear();
      before = 0;
    }
    for (int k = want.n - 1; k >= 0; k--) {   // popped from the end: the first sounds are measured first
      const LibItem& it = L.items[want[k]];
      g->ana.push({it.path, it.size, it.mtime});
    }
    g->anaTotal = AtomicLoad(&g->anaCount) + g->ana.n;
  }
  (void)before;
  g->mx.unlock();
  if (want.n) StartScanner(g);
}

void Library::poll() {
  if (!gLib) return;
  LibPriv* g = gLib;
  Vec<Scan*> got;
  Vec<AnaRes*> res;
  ClsJob* cj = nullptr;
  g->mx.lock();
  for (int i = 0; i < g->done.n; i++) got.push(g->done[i]);
  g->done.clear();
  for (int i = 0; i < g->anaDone.n; i++) res.push(g->anaDone[i]);
  g->anaDone.clear();
  cj = g->clsDone;
  g->clsDone = nullptr;
  bool anaLeft = g->ana.n > 0 || g->inFlight > 0;
  g->mx.unlock();
  bool changed = false;
  for (int s = 0; s < got.n; s++) {
    Scan* sc = got[s];
    int r = -1;
    for (int i = 0; i < roots.n; i++)
      if (roots[i] == sc->root.c()) r = i;
    if (r >= 0) {
      // keep what is known about files that did not change: a type set by hand, the measurements
      Vec<LibItem> merged;
      if (!merged.reserve(items.n + sc->found.n)) { delete sc; continue; }   // (10.75: no memory - this folder's scan is dropped, the list kept)
      int oi = 0;
      while (oi < items.n && items[oi].root < r) merged.push(items[oi++]);
      int ob = oi;
      while (oi < items.n && items[oi].root == r) oi++;
      int oe = oi;
      int k = ob;
      for (int i = 0; i < sc->found.n; i++) {
        LibItem& it = sc->found[i];
        it.root = r;
        // both lists are in natural path order: walk the old one along
        while (k < oe && NaturalCompare(items[k].path.c(), it.path.c()) < 0) k++;
        if (k < oe && items[k].path == it.path.c()) {
          const LibItem& o = items[k];
          if (o.src == TS_USER) { it.type = o.type; it.src = TS_USER; }
          if (o.size == it.size && o.mtime == it.mtime && o.feat) {
            it.feat = o.feat; it.stype = o.stype; it.sconf = o.sconf;
            it.sid = o.sid; it.sidWant = o.sidWant; memcpy(it.sp, o.sp, sizeof(it.sp));
            memcpy(it.f, o.f, sizeof(it.f));
          }
        }
        ResolveType(it);
        merged.push(it);
      }
      while (oi < items.n) merged.push(items[oi++]);
      // the list stays sorted by root: roots after r came after it before too
      items.swapWith(merged);   // (10.75: no copy - can't fail half way)
      version++;
      changed = true;
      g->needType = true;
    }
    delete sc;
  }
  if (got.n) QueueListening(g);
  for (int i = 0; i < res.n; i++) {
    AnaRes* r = res[i];
    int k = find(r->path.c());
    if (k >= 0 && items[k].size == r->size && items[k].mtime == r->mtime) {
      LibItem& it = items[k];
      bool had = it.feat == 1;
      it.sidWant = 0;
      if (!r->ok && had) { delete r; continue; }   // an identifier re-listen that couldn't read it: keep what is known
      it.feat = r->ok ? 1 : 2;
      if (r->ok) memcpy(it.f, r->f, sizeof(it.f));
      it.sid = r->ok && r->sidOk ? 1 : 0;
      if (it.sid)
        for (int c = 0; c < SID_COUNT; c++) it.sp[c] = (u8)Clamp((int)lroundf(r->sp[c] * 255), 0, 255);
      if (it.sid && !had) {   // the identifier's word right away (the neighbours add theirs when all are heard)
        u8 t0 = it.type, s0 = it.src;
        SoundGuess(it, ST_NONE, 0);
        ResolveType(it);
        if (it.type != t0 || it.src != s0) g->typesMoved++;
      } else if (it.sid) { u8 t0 = it.type; ResolveType(it); if (it.type != t0) g->typesMoved++; }
      g->needType = true;
      g->dirty = true;
    }
    delete r;
  }
  // 10.9: types the identifier set show in the browser - every 64 changes, and when all is heard
  if (g->typesMoved >= 64 || (g->typesMoved && !anaLeft)) { g->typesMoved = 0; version++; }
  if (res.n && !anaLeft) {   // all measured: the list is done
    g->mx.lock();
    if (!g->ana.n && !g->inFlight) { g->anaTotal = 0; AtomicStore(&g->anaCount, 0); }
    g->mx.unlock();
  }
  if (cj) {   // the typing came back: apply it to the sounds it was about (the list may have changed meanwhile)
    for (int q = 0; q < cj->qpath.n && q < cj->out.n && q < cj->conf.n; q++) {   // (10.75: no results when it ran out of memory)
      int k = find(cj->qpath[q].c());
      if (k < 0) continue;
      LibItem& it = items[k];
      SoundGuess(it, cj->out[q], cj->conf[q]);
      ResolveType(it);
    }
    model = cj->model;
    delete cj;
    g->typing = false;
    version++;
    changed = true;
  }
  // when nothing is being measured: type the unknown sounds from the known ones
  bool busyAna;
  g->mx.lock();
  busyAna = g->ana.n > 0 || g->inFlight > 0 || g->anaTotal > 0;
  g->mx.unlock();
  if (g->needType && !busyAna && !g->typing) {
    g->needType = false;
    ClsJob* j = new ClsJob;
    int perType[ST_COUNT] = {}, total[ST_COUNT] = {}, nFeat = 0;
    for (int i = 0; i < items.n; i++) {
      const LibItem& it = items[i];
      int known = it.src == TS_USER ? it.type : it.ntype;
      if (it.feat == 1 && known > ST_NONE && known < ST_COUNT) total[known]++;
      nFeat += it.feat == 1;
    }
    // 10.75: room for every row first - a value missed would shift every row after it (wrong types, saved), and the
    // examples could fall out of step with their types (read past the end). No memory: typed another time
    if (!j->all.reserve(nFeat * kFeat) || !j->train.reserve(nFeat * kFeat) || !j->tt.reserve(nFeat) ||
        !j->query.reserve(nFeat * kFeat) || !j->qpath.reserve(nFeat)) {
      delete j;
      j = nullptr;
      g->needType = true;
    }
    if (j)
    for (int i = 0; i < items.n; i++) {
      const LibItem& it = items[i];
      if (it.feat != 1) continue;
      for (int d = 0; d < kFeat; d++) j->all.push(it.f[d]);
      int known = it.src == TS_USER ? it.type : it.ntype;
      if (known > ST_NONE && known < ST_COUNT && known != ST_LOOP) {
        // at most 400 examples of a type (spread over the list), so a huge pack of kicks doesn't drown the rest
        int stride = Max(1, total[known] / 400);
        if (perType[known]++ % stride == 0) { for (int d = 0; d < kFeat; d++) j->train.push(it.f[d]); j->tt.push((u8)known); }
      } else {
        for (int d = 0; d < kFeat; d++) j->query.push(it.f[d]);
        j->qpath.push(it.path);
      }
    }
    if (!j) {}
    else if (j->all.n) {
      g->typing = true;
      g->mx.lock();
      if (g->cls) delete g->cls;
      g->cls = j;
      g->mx.unlock();
      StartScanner(g);
    } else delete j;
  }
  if (changed) SaveIndex(*this);
  if (g->running && AtomicLoad(&g->finished)) {
    JoinThread(g->th);
    g->running = false;
    bool more = false;
    g->mx.lock();
    more = g->queue.n > 0 || g->ana.n > 0 || g->cls != nullptr;
    g->mx.unlock();
    if (more) StartScanner(g);
  }
}

Str LibViewPath(int root) {
  Library& L = Lib();
  if (root < 0 || root >= L.roots.n) return Str(kLibAll);
  Str s("\x01lib:");
  s += L.roots[root].c();
  return s;
}
int LibViewRoot(const char* path) {
  if (!IsLibPath(path) || !strcmp(path, kLibAll)) return -1;
  if (!strcmp(path, kFavSounds)) return -3;   // 9.21: favourite sounds
  Library& L = Lib();
  for (int i = 0; i < L.roots.n; i++)
    if (L.roots[i] == path + 5) return i;
  return -2;
}

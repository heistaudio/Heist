#include <stdarg.h>
#include <time.h>
#include "files.h"
#include "synthkit.h"
#include "rex.h"
#include <ctype.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
static bool RecentPreset(const char* path);

static char Lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int NaturalCompare(const char* a, const char* b) {
  while (*a && *b) {
    if (*a >= '0' && *a <= '9' && *b >= '0' && *b <= '9') {
      // compare whole numbers
      while (*a == '0' && a[1] >= '0' && a[1] <= '9') a++;
      while (*b == '0' && b[1] >= '0' && b[1] <= '9') b++;
      int la = 0, lb = 0;
      while (a[la] >= '0' && a[la] <= '9') la++;
      while (b[lb] >= '0' && b[lb] <= '9') lb++;
      if (la != lb) return la - lb;
      for (int i = 0; i < la; i++)
        if (a[i] != b[i]) return a[i] - b[i];
      a += la;
      b += lb;
      continue;
    }
    char ca = Lower(*a), cb = Lower(*b);
    if (ca != cb) return (u8)ca - (u8)cb;
    a++;
    b++;
  }
  return (u8)*a - (u8)*b;
}

// Heist's own files: presets (.heistpreset), engines (.heistengine) and kits (.heistkit); 0 = none.
// The older .phpreset / .phengine / .phkit files (from when the plug-in had another name) still open.
int HeistFileKind(const char* name) {
  const char* dot = strrchr(name, '.');
  if (!dot) return 0;
  char e[16] = {0};
  for (int i = 0; i < 14 && dot[i + 1]; i++) e[i] = Lower(dot[i + 1]);
  if (!strcmp(e, "heistpreset") || !strcmp(e, "phpreset")) return 1;
  if (!strcmp(e, "heistengine") || !strcmp(e, "phengine")) return 2;
  if (!strcmp(e, "heistkit") || !strcmp(e, "phkit")) return 3;
  if (!strcmp(e, "heistpad")) return 4;
  if (!strcmp(e, "heistpattern")) return 5;
  if (!strcmp(e, "heistpatterns")) return 6;
  if (!strcmp(e, "heistmap")) return 7;
  return ForeignFileKind(name);   // 10.8: imported presets and kits open as Heist's
}

// 10.8: imported files by their type, as HeistFileKind's (1 preset .. 7 mappings); 0 other (read by xmlimport.cpp)
int ForeignFileKind(const char* name) {
  const char* dot = strrchr(name, '.');
  if (!dot) return 0;
  char e[16] = {0};
  for (int i = 0; i < 14 && dot[i + 1]; i++) e[i] = Lower(dot[i + 1]);
  if (!strcmp(e, "geist")) return 1;
  if (!strcmp(e, "geistkit")) return 3;
  if (!strcmp(e, "geistengine")) return 2;    // 10.16: its engines, pads, patterns, pattern banks and mapping files too
  if (!strcmp(e, "geistpad")) return 4;
  if (!strcmp(e, "geistpattern")) return 5;
  if (!strcmp(e, "geistbank")) return 6;
  if (!strcmp(e, "geistbinding")) return 7;
  return 0;
}

bool IsAudioFile(const char* name) {
  const char* dot = strrchr(name, '.');
  if (!dot) return false;
  char e[8] = {0};
  for (int i = 0; i < 6 && dot[i + 1]; i++) e[i] = Lower(dot[i + 1]);
  return !strcmp(e, "wav") || !strcmp(e, "aif") || !strcmp(e, "aiff") || !strcmp(e, "aifc") || IsRexFile(name);   // (10.73: REX loops)
}

bool IsMidiFile(const char* name) {
  const char* dot = strrchr(name, '.');
  if (!dot) return false;
  char e[8] = {0};
  for (int i = 0; i < 6 && dot[i + 1]; i++) e[i] = Lower(dot[i + 1]);
  return !strcmp(e, "mid") || !strcmp(e, "midi");
}
int EntryKind(const DirEntry& e) {
  if (e.dir) return FK_FOLDER;
  if (IsMidiFile(e.name.c())) return FK_MIDI;
  if (IsSynthKitFile(e.name.c())) return FK_KIT;   // 9.34: a synth drum kit (sounds + patterns)
  switch (HeistFileKind(e.name.c())) {
    case 1: return FK_PRESET;
    case 2: return FK_ENGINE;
    case 3: return FK_KIT;
    case 4: return FK_PADF;
    case 5: return FK_PATTERN;
    case 6: return FK_BANK;
    case 7: return FK_MAPS;
    default: return FK_AUDIO;
  }
}
const char* EntryKindName(int k) {
  static const char* const n[FK_KINDS] = {"Folder", "Audio", "Preset", "Engine", "Kit", "Pad", "Pattern", "Pattern Bank", "Mappings", "MIDI"};
  return n[Clamp(k, 0, FK_KINDS - 1)];
}
static u32 Rd32(const u8* p, bool be) { return be ? (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3] : (u32)p[3] << 24 | p[2] << 16 | p[1] << 8 | p[0]; }
static int Rd16(const u8* p, bool be) { return be ? p[0] << 8 | p[1] : p[1] << 8 | p[0]; }
bool AudioLength(const char* path, double* seconds, double* rateOut) {
  Vec<u8> h;
  long long size = 0;
  if (!ReadFileHead(path, h, 65536, &size) || h.n < 12) return false;
  const u8* d = h.d;
  if (IsRexFile(path)) {   // 10.73: a REX loop - an .rx2 from its header; an old .rex / .rcy (small AIFF files) read whole, as
    if (!memcmp(d, "CAT ", 4)) return RexLength(d, h.n, seconds, rateOut);   //  its slices may be laid out anew
    Vec<u8> all;
    RexLoop rl;
    if (size > 64 << 20 || !ReadWholeFile(path, all) || !RexRead(all.d, all.n, &rl, nullptr)) return false;
    *seconds = rl.frames / (double)rl.rate;
    if (rateOut) *rateOut = rl.rate;
    free(rl.ch[0]);
    if (rl.ch[1] != rl.ch[0]) free(rl.ch[1]);
    return true;
  }
  if (!memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4)) {
    int ch = 0, bits = 0;
    double rate = 0;
    for (int pos = 12; pos + 8 <= h.n;) {
      u32 sz = Rd32(d + pos + 4, false);
      if (!memcmp(d + pos, "fmt ", 4) && pos + 24 <= h.n) { ch = Rd16(d + pos + 10, false); rate = Rd32(d + pos + 12, false); bits = Rd16(d + pos + 22, false); }
      if (!memcmp(d + pos, "data", 4)) {
        if (ch <= 0 || bits <= 0 || rate <= 0) return false;
        double bytes = Min((double)sz, (double)(size - pos - 8));
        *seconds = bytes / (ch * ((bits + 7) / 8)) / rate;
        if (rateOut) *rateOut = rate;
        return true;
      }
      pos += 8 + (int)sz + (sz & 1);
    }
    return false;
  }
  if (!memcmp(d, "FORM", 4) && (!memcmp(d + 8, "AIFF", 4) || !memcmp(d + 8, "AIFC", 4))) {
    for (int pos = 12; pos + 8 <= h.n;) {
      u32 sz = Rd32(d + pos + 4, true);
      if (!memcmp(d + pos, "COMM", 4) && pos + 26 <= h.n) {
        u32 frames = Rd32(d + pos + 10, true);
        const u8* e = d + pos + 16;   // 80-bit extended sample rate
        int ex = ((e[0] & 0x7F) << 8 | e[1]) - 16383;
        u32 hi = Rd32(e + 2, true);
        double rate = ldexp((double)hi, ex - 31);
        if (rate <= 0) return false;
        *seconds = frames / rate;
        if (rateOut) *rateOut = rate;
        return true;
      }
      pos += 8 + (int)sz + (sz & 1);
    }
  }
  return false;
}

Str JoinPath(const char* dir, const char* name) {
  Str s(dir);
  if (s.len && s.c()[s.len - 1] != '/' && s.c()[s.len - 1] != '\\') {
    char sep[2] = {kSep, 0};
    s += sep;
  }
  s += name;
  return s;
}

Str ParentFolder(const char* path) {
  if (path[0] == '\x01') return Str(strcmp(path, "\x01lib:*") ? "\x01lib:*" : "");   // 9.17 Library: a pack -> all sounds -> Places
  int n = (int)strlen(path);
  while (n > 1 && (path[n - 1] == '/' || path[n - 1] == '\\')) n--;
#ifdef _WIN32
  if (n <= 2 && n >= 1 && path[1] == ':') return Str("");   // "C:" -> Places
#else
  if (n <= 1) return Str("");                                // "/" -> Places
#endif
  int i = n - 1;
  while (i >= 0 && path[i] != '/' && path[i] != '\\') i--;
  if (i < 0) return Str("");
  Str r;
#ifdef _WIN32
  if (i == 2 && path[1] == ':') { r.set(path, 3); return r; }   // "C:\"
  if (i == 1 && path[0] == '\\') return Str("");               // UNC root
#else
  if (i == 0) return Str("/");
#endif
  r.set(path, i);
  return r;
}

static int CmpEntry(const void* a, const void* b) {
  const DirEntry* x = (const DirEntry*)a;
  const DirEntry* y = (const DirEntry*)b;
  if (x->dir != y->dir) return x->dir ? -1 : 1;
  return NaturalCompare(x->name.c(), y->name.c());
}

static void SortEntries(Vec<DirEntry>& v) {
  // qsort moves raw bytes; DirEntry holds only pointers it owns, so a byte move is safe
  if (v.n > 1) qsort(v.d, v.n, sizeof(DirEntry), CmpEntry);
}

#ifdef _WIN32
static Str FromWide(const wchar_t* w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  Str s;
  if (n <= 0) return s;
  char* buf = (char*)malloc(n);
  WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, n, nullptr, nullptr);
  s.set(buf);
  free(buf);
  return s;
}
static wchar_t* ToWide(const char* s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
  wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * (n + 4));
  MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  return w;
}

static bool HasExt(const char* name, const char* ext) {
  size_t n = strlen(name), e = strlen(ext);
  if (n <= e) return false;
  for (size_t i = 0; i < e; i++) if (tolower((unsigned char)name[n - e + i]) != tolower((unsigned char)ext[i])) return false;
  return true;
}
bool ListFolder(const char* path, Vec<DirEntry>& out, const char* onlyExt) {
  out.clear();
  Str pat = JoinPath(path, "*");
  wchar_t* wp = ToWide(pat.c());
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW(wp, &fd);
  free(wp);
  if (h == INVALID_HANDLE_VALUE) return false;
  do {
    if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
    Str name = FromWide(fd.cFileName);
    if (name.c()[0] == '.') continue;
    bool dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (onlyExt ? (dir || !HasExt(name.c(), onlyExt)) : (!dir && !IsAudioFile(name.c()) && !HeistFileKind(name.c()) && !IsMidiFile(name.c()) && !IsSynthKitFile(name.c()))) continue;
    DirEntry& e = out.add();
    e.name = name;
    e.path = JoinPath(path, name.c());
    e.dir = dir;
    if (!dir) e.size = (long long)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  SortEntries(out);
  return true;
}

bool FolderExists(const char* path) {
  if (!path[0]) return true;
  wchar_t* w = ToWide(path);
  DWORD a = GetFileAttributesW(w);
  free(w);
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static Str EnvPath(const wchar_t* var) {
  wchar_t buf[1024];
  DWORD n = GetEnvironmentVariableW(var, buf, 1024);
  if (!n || n >= 1024) return Str("");
  return FromWide(buf);
}

void ListPlaces(Vec<DirEntry>& out, const Vec<Str>& favs) {
  out.clear();
  for (int i = 0; i < favs.n; i++) {
    DirEntry& e = out.add();
    e.name = PathFileName(favs[i].c());
    if (e.name.empty()) e.name = favs[i];
    e.path = favs[i];
    e.dir = true;
    e.icon = 3;
  }
  {
    Str ph = HeistFolder("", false);
    if (!ph.empty() && FolderExists(ph.c())) {
      DirEntry& e = out.add();
      e.name = "Heist";
      e.path = ph;
      e.dir = true;
      e.icon = 2;
      Str cap = HeistFolder("Sampler Captures", true);   // 9.30: where the Sampler's takes go
      if (!cap.empty()) {
        DirEntry& c = out.add();
        c.name = "Sampler Captures";
        c.path = cap;
        c.dir = true;
        c.icon = 2;
      }
    }
    // presets saved by the earliest builds live in their old folder
    Str old = JoinPath(ParentFolder(HeistFolder("", false).c()).c(), "REWIG Phantom");
    if (!ph.empty() && FolderExists(old.c())) {
      DirEntry& e = out.add();
      e.name = "Older presets";
      e.path = old;
      e.dir = true;
      e.icon = 0;
    }
  }
  Str home = EnvPath(L"USERPROFILE");
  if (!home.empty()) {
    const char* sub[] = {"Documents", "Desktop"};   // 9.52: as designed Places
    for (int i = 0; i < 2; i++) {
      Str p = JoinPath(home.c(), sub[i]);
      if (!FolderExists(p.c())) continue;
      DirEntry& e = out.add();
      e.name = sub[i];
      e.path = p;
      e.dir = true;
      e.icon = 2;
    }
  }
  DWORD drives = GetLogicalDrives();
  for (int d = 0; d < 26; d++) {
    if (!(drives & (1u << d))) continue;
    char root[4] = {(char)('A' + d), ':', '\\', 0};
    wchar_t wr[4] = {(wchar_t)('A' + d), L':', L'\\', 0};
    UINT t = GetDriveTypeW(wr);
    if (t == DRIVE_NO_ROOT_DIR || t == DRIVE_UNKNOWN) continue;
    DirEntry& e = out.add();
    e.name = Str::fmt("%c:  drive", 'A' + d);
    e.path = root;
    e.dir = true;
    e.icon = 1;
  }
}

static void MakeDir(const char* path) {
  wchar_t* w = ToWide(path);
  CreateDirectoryW(w, nullptr);
  free(w);
}
void MakeFolder(const char* path) { MakeDir(path); }
bool FileExists(const char* path) {
  wchar_t* w = ToWide(path);
  DWORD a = GetFileAttributesW(w);
  free(w);
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
Str gDocsPath;
Str HeistFolder(const char* sub, bool create) {
  Str root;
  if (!gDocsPath.empty()) { root = gDocsPath; if (create) MakeDir(root.c()); }
  else {
  Str home = EnvPath(L"USERPROFILE");
  if (home.empty()) return Str("");
  Str docs = JoinPath(home.c(), "Documents");
  if (create) MakeDir(docs.c());
  root = JoinPath(docs.c(), "Heist");
  if (create) MakeDir(root.c());
  }
  if (!sub || !*sub) return root;
  Str d = JoinPath(root.c(), sub);
  if (create) MakeDir(d.c());
  return d;
}

// 9.21: where dragged-out MIDI files are written (the system's temp folder, "Heist MIDI")
Str DragTempDir() {
  wchar_t t[1024];
  DWORD n = GetTempPathW(1024, t);
  if (!n || n >= 1024) return Str("");
  Str dir = JoinPath(FromWide(t).c(), "Heist MIDI");
  wchar_t* w = ToWide(dir.c());
  CreateDirectoryW(w, nullptr);
  free(w);
  return dir;
}
Str ConfigPath() {
  Str base = EnvPath(L"APPDATA");
  if (base.empty()) return Str("");
  Str dir = JoinPath(base.c(), "Heist");
  wchar_t* w = ToWide(dir.c());
  CreateDirectoryW(w, nullptr);
  free(w);
  return JoinPath(dir.c(), "Heist.cfg");
}
#else
static bool HasExt(const char* name, const char* ext) {
  size_t n = strlen(name), e = strlen(ext);
  if (n <= e) return false;
  for (size_t i = 0; i < e; i++) if (tolower((unsigned char)name[n - e + i]) != tolower((unsigned char)ext[i])) return false;
  return true;
}
bool ListFolder(const char* path, Vec<DirEntry>& out, const char* onlyExt) {
  out.clear();
  DIR* d = opendir(path);
  if (!d) return false;
  while (struct dirent* de = readdir(d)) {
    if (de->d_name[0] == '.') continue;
    Str full = JoinPath(path, de->d_name);
    struct stat st;
    if (stat(full.c(), &st) != 0) continue;
    bool dir = S_ISDIR(st.st_mode);
    if (onlyExt ? (dir || !HasExt(de->d_name, onlyExt)) : (!dir && !IsAudioFile(de->d_name) && !HeistFileKind(de->d_name) && !IsMidiFile(de->d_name) && !IsSynthKitFile(de->d_name))) continue;
    DirEntry& e = out.add();
    e.name = de->d_name;
    e.path = full;
    e.dir = dir;
    if (!dir) e.size = (long long)st.st_size;
  }
  closedir(d);
  SortEntries(out);
  return true;
}

bool FolderExists(const char* path) {
  if (!path[0]) return true;
  struct stat st;
  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

void ListPlaces(Vec<DirEntry>& out, const Vec<Str>& favs) {
  out.clear();
  for (int i = 0; i < favs.n; i++) {
    DirEntry& e = out.add();
    e.name = PathFileName(favs[i].c());
    if (e.name.empty()) e.name = favs[i];
    e.path = favs[i];
    e.dir = true;
    e.icon = 3;
  }
  {
    Str ph = HeistFolder("", false);
    if (!ph.empty() && FolderExists(ph.c())) {
      DirEntry& e = out.add();
      e.name = "Heist";
      e.path = ph;
      e.dir = true;
      e.icon = 2;
      Str cap = HeistFolder("Sampler Captures", true);   // 9.30: where the Sampler's takes go
      if (!cap.empty()) {
        DirEntry& c = out.add();
        c.name = "Sampler Captures";
        c.path = cap;
        c.dir = true;
        c.icon = 2;
      }
    }
    // presets saved by the earliest builds live in their old folder
    Str old = JoinPath(ParentFolder(HeistFolder("", false).c()).c(), "REWIG Phantom");
    if (!ph.empty() && FolderExists(old.c())) {
      DirEntry& e = out.add();
      e.name = "Older presets";
      e.path = old;
      e.dir = true;
      e.icon = 0;
    }
  }
  const char* home = getenv("HOME");
  if (home && *home) {
    DirEntry& e = out.add();
    e.name = "Home";
    e.path = home;
    e.dir = true;
    e.icon = 2;
    const char* sub[] = {"Documents", "Desktop"};   // 9.52: as designed Places
    for (int i = 0; i < 2; i++) {
      Str p = JoinPath(home, sub[i]);
      if (!FolderExists(p.c())) continue;
      DirEntry& s = out.add();
      s.name = sub[i];
      s.path = p;
      s.dir = true;
      s.icon = 2;
    }
  }
  DirEntry& r = out.add();
  r.name = "Computer  /";
  r.path = "/";
  r.dir = true;
  r.icon = 1;
}

void MakeFolder(const char* path) { mkdir(path, 0755); }
bool FileExists(const char* path) { struct stat st; return stat(path, &st) == 0 && S_ISREG(st.st_mode); }
Str gDocsPath;
Str HeistFolder(const char* sub, bool create) {
  Str root;
  if (!gDocsPath.empty()) { root = gDocsPath; if (create) mkdir(root.c(), 0755); }
  else {
  const char* home = getenv("HOME");
  if (!home || !*home) return Str("");
  Str docs = JoinPath(home, "Documents");
  if (create) mkdir(docs.c(), 0755);
  root = JoinPath(docs.c(), "Heist");
  if (create) mkdir(root.c(), 0755);
  }
  if (!sub || !*sub) return root;
  Str d = JoinPath(root.c(), sub);
  if (create) mkdir(d.c(), 0755);
  return d;
}

Str DragTempDir() {
  const char* t = getenv("TMPDIR");
  Str dir = JoinPath(t && *t ? t : "/tmp", "Heist MIDI");
  mkdir(dir.c(), 0755);
  return dir;
}
Str ConfigPath() {
  const char* x = getenv("XDG_CONFIG_HOME");
  Str base;
  if (x && *x) base = x;
  else {
    const char* home = getenv("HOME");
    if (!home) return Str("");
    base = JoinPath(home, ".config");
  }
  mkdir(base.c(), 0755);
  Str dir = JoinPath(base.c(), "Heist");
  mkdir(dir.c(), 0755);
  return JoinPath(dir.c(), "Heist.cfg");
}
#endif

// 9.39: the skins' names as Heist.cfg keeps them
static const int kSkinCount = 6;
static const char* const kSkinNames[kSkinCount] = {"HEIST", "HEIST Dark", "Bricks", "Arcade", "Heat", "Midnight"};   // (10.43: Blue Matrix renamed Midnight; 9.92: a removed skin's name in a settings file leaves the default - 11.26: HEIST Dark)

void Settings::load() {
  Str p = ConfigPath();
  Vec<u8> buf;
  if (p.empty()) return;
  if (!ReadWholeFile(p.c(), buf)) {   // first run under the new name: take the old settings file
    Str oldDir = JoinPath(ParentFolder(ParentFolder(p.c()).c()).c(), "REWIG");   // where older builds kept it
    if (!ReadWholeFile(JoinPath(oldDir.c(), "Heist.cfg").c(), buf) && !ReadWholeFile(JoinPath(oldDir.c(), "Phantom.cfg").c(), buf)) return;
  }
  buf.push(0);
  favourites.clear();
  favSounds.clear();
  recent.clear();
  swingTpls.clear();
  const char* line = (const char*)buf.d;
  bool haveSkin = false, haveName = false;
  while (*line) {
    const char* eol = strchr(line, '\n');
    int len = eol ? (int)(eol - line) : (int)strlen(line);
    if (len > 0 && line[len - 1] == '\r') len--;
    Str l;
    l.set(line, len);
    if (!strncmp(l.c(), "fav ", 4)) favourites.push(Str(l.c() + 4));
    else if (!strncmp(l.c(), "favsound ", 9)) favSounds.push(Str(l.c() + 9));
    else if (!strncmp(l.c(), "recent ", 7)) { if (recent.n < kRecent && RecentPreset(l.c() + 7)) recent.push(Str(l.c() + 7)); }
    else if (!strncmp(l.c(), "last ", 5)) lastFolder = l.c() + 5;
    else if (!strncmp(l.c(), "autopreview ", 12)) autoPreview = atoi(l.c() + 12) != 0;
    else if (!strncmp(l.c(), "padstrack ", 10)) padsTrack = atoi(l.c() + 10) != 0;
    else if (!strncmp(l.c(), "skinname ", 9)) {   // 9.39: the skin by its name (the numbers moved when Frostline and Ivory went)
      for (int k = 0; k < kSkinCount; k++)
        if (!strcmp(l.c() + 9, kSkinNames[k])) theme = k;
      if (!strcmp(l.c() + 9, "Arcade Dark")) theme = 3;   // (10.24: Arcade Dark is now the one Arcade - kSkinNames[3], THEME_ARCADE)
      if (!strcmp(l.c() + 9, "Bricks Dark")) theme = 2;   // (10.25: one Bricks - kSkinNames[2], THEME_BRICKS)
      if (!strcmp(l.c() + 9, "Blue Matrix")) theme = 5;   // (10.43: renamed Midnight - kSkinNames[5], THEME_BLUE_MATRIX)
      haveSkin = haveName = true;
    } else if (!strncmp(l.c(), "skin ", 5) && !haveName) {   // before 9.39: the number in the old list
      static const int oldToNew[10] = {0, 1, 1, 1, 1, 1, 1, 1, 1, 1};   // (9.92: every skin since removed: HEIST Dark)
      theme = oldToNew[Clamp(atoi(l.c() + 5), 0, 9)];
      haveSkin = true;
    }
    else if (!strncmp(l.c(), "theme8 ", 7) && !haveSkin) theme = atoi(l.c() + 7) == 2 ? 1 : 0;   // before 9.18: keep the dark one
    else if (!strncmp(l.c(), "treew ", 6)) treeW = atoi(l.c() + 6);
    else if (!strncmp(l.c(), "utilw ", 6)) utilW = atoi(l.c() + 6);
    else if (!strncmp(l.c(), "padsplit ", 9)) padSplit = atoi(l.c() + 9);
    else if (!strncmp(l.c(), "uiscale ", 8)) uiScale = Clamp(atoi(l.c() + 8), 0, 4);   // 100 .. 200 % (larger sizes are for full screen only)
    else if (!strncmp(l.c(), "aload ", 6)) autoLoad = atoi(l.c() + 6) != 0;
    else if (!strncmp(l.c(), "previewpad ", 11)) previewPad = atoi(l.c() + 11) != 0;
    else if (!strncmp(l.c(), "winsize ", 8)) sscanf(l.c() + 8, "%d %d", &winW, &winH);
    else if (!strncmp(l.c(), "playhost ", 9)) playHost = atoi(l.c() + 9) != 0;
    else if (!strncmp(l.c(), "swapadd ", 8)) swapAddDelete = atoi(l.c() + 8) != 0;
    else if (!strncmp(l.c(), "rcmenu ", 7)) rightClickMenu = atoi(l.c() + 7) != 0;
    else if (!strncmp(l.c(), "autocc ", 7)) autoCC = atoi(l.c() + 7) != 0;
    else if (!strncmp(l.c(), "padfollowmidi ", 14)) followMidi = atoi(l.c() + 14) != 0;   // (9.53: on by default, as the
                                                                                            //  design - the old key is left)
    else if (!strncmp(l.c(), "engfollowmidi ", 14)) engFollowMidi = atoi(l.c() + 14) != 0;
    else if (!strncmp(l.c(), "pref ", 5)) {   // 9.27: key value
      char k[32] = {0};
      int pos = 0;
      if (sscanf(l.c() + 5, "%31s %n", k, &pos) >= 1) {
        const char* v = l.c() + 5 + pos;
        int iv = atoi(v);
        if (!strcmp(k, "fallthrough")) forceFallThrough = iv != 0;
        else if (!strcmp(k, "qloops")) quantizeLoops = iv != 0;
        else if (!strcmp(k, "auxpre")) auxPreDefault = iv != 0;
        else if (!strcmp(k, "resetlayer")) resetLayerOnLoad = iv != 0;
        else if (!strcmp(k, "sensing")) activeSensing = iv != 0;
        else if (!strcmp(k, "restoreouts")) restoreOutputs = iv != 0;
        else if (!strcmp(k, "hideptr")) hidePtr = iv != 0;
        else if (!strcmp(k, "tips")) showTips = iv != 0;
        else if (!strcmp(k, "brtext")) browserText = iv < 0 ? 0 : iv > 2 ? 2 : iv;
        else if (!strcmp(k, "keyctl")) keyControls = iv != 0;
        else if (!strcmp(k, "extkeys")) extKeys = iv != 0;
        else if (!strcmp(k, "yvel")) yVelPads = iv != 0;
        else if (!strcmp(k, "midioct")) midiOctave = Clamp(iv, -2, 0);
        else if (!strcmp(k, "undo")) undoStages = Clamp(iv, 8, 128);
        else if (!strcmp(k, "metro")) metronome = v;
        else if (!strcmp(k, "shading")) shading = Clamp(iv, 0, 3);
        else if (!strcmp(k, "modremove")) modRemove = Clamp(iv, 0, 3);
        else if (!strcmp(k, "docs")) docsPath = v;
        else if (!strcmp(k, "savesamples")) saveSamples = iv != 0;
        else if (!strcmp(k, "preroll")) preRoll = iv == 1 || iv == 2 || iv == 4 ? iv : 0;
        else if (!strcmp(k, "prerollrec")) preRollRecOnly = iv != 0;
        else if (!strcmp(k, "metrorec")) metroRecOnly = iv != 0;
        else if (!strcmp(k, "waitmidi")) waitMidi = iv != 0;
        else if (!strcmp(k, "metrovol2")) metroVol = Clamp((float)atof(v), 0.f, 1.f);
        else if (!strcmp(k, "metroout")) metroOut = Clamp(iv, 0, 31);
        else if (!strcmp(k, "sendnote")) sendNote = iv != 0;
        else if (!strcmp(k, "sendcc")) sendCC = iv != 0;
        else if (!strcmp(k, "lockmaps")) lockMaps = iv != 0;
        else if (!strcmp(k, "uipct")) uiPct = iv == 110 || iv == 120 || iv == 135 || (iv >= 100 && iv <= 300 && iv % 25 == 0 && iv != 275) ? iv : 100;   // 11.10: the design's steps (older 50 / 75 / 275 %: 100 %)
        else if (!strcmp(k, "defpreset")) defaultPreset = v;
        else if (!strcmp(k, "viewmask")) viewMask = iv;
        else if (!strcmp(k, "cols")) { int a = 0, b = 0; sscanf(v, "%d %d", &a, &b); colType = a != 0; colSize = b != 0; }
        else if (!strcmp(k, "sort")) { int a = 0, b = 0; sscanf(v, "%d %d", &a, &b); sortBy = Clamp(a, 0, 2); sortDesc = b != 0; }
        else if (!strcmp(k, "searchopt")) { int a = 0, b = 0; sscanf(v, "%d %d", &a, &b); searchSub = a != 0; searchFav = b != 0; }
        else if (!strcmp(k, "rsearch")) { if (recentSearches.n < 10) recentSearches.push(Str(v)); }
        else if (!strcmp(k, "ssearch")) savedSearches.push(Str(v));
        else if (!strcmp(k, "shortlist")) shortlists.push(Str(v));
        else if (!strcmp(k, "favmeta")) favMeta.push(Str(v));
        else if (!strcmp(k, "noslice")) noSlice.push(Str(v));
        else if (!strcmp(k, "previewout")) previewOut = Clamp(iv, 0, 31);
        else if (!strcmp(k, "sampler") || !strcmp(k, "sampler2") || !strcmp(k, "sampler3")) {
          // 9.30 (9.52 "sampler2": the Source's default became Master; 9.53 "sampler3": Timed MIDI, the thresholds -inf .. +6 dB
          // with the design's defaults, Input gain up to +10 dB)
          int so = 0, ch = 0, tr = 3, as = 1, mo = 0, ls = 0, ba = 1, be = 0;
          float g = 0, st = -19.18f, sp = -43.41f, se = 1;
          sscanf(v, "%d %d %d %d %f %d %f %f %d %d %d %f", &so, &ch, &tr, &as, &g, &mo, &st, &sp, &ls, &ba, &be, &se);
          if (!strcmp(k, "sampler") && so == 0) so = 1;   // (the old default, External: now Master, as designed)
          if (strcmp(k, "sampler3")) {   // older: MIDI then took the set length (now Timed MIDI); the old thresholds go
            if (tr == 1) tr = 4;
            st = -19.18f; sp = -43.41f;
          }
          // 9.53 (as designed): Source, Assign, In and Monitor aren't remembered - each launch starts from Master, Single,
          // 0 dB, off
          (void)so; (void)as; (void)g; (void)mo;
          smpChan = Clamp(ch, 0, 2); smpTrig = Clamp(tr, 0, 4);
          smpStart = Clamp(st, -100.f, 6.f); smpStop = Clamp(sp, -100.f, 6.f);
          smpLenSecs = ls != 0; smpBars = Clamp(ba, 0, 64); smpBeats = Clamp(be, 0, 15); smpSecs = Clamp(se, 0.01f, 600.f);
        }
        else if (!strcmp(k, "slbeats")) slBeats = iv != 0;
        else if (!strcmp(k, "slclassify")) slClassify = iv != 0;
        else if (!strcmp(k, "splitlast")) sscanf(v, "%d %d %d", &treeWLast, &padSplitLast, &utilWLast);
        else if (!strcmp(k, "export3")) {   // 10.57: (the lines from before - "export", "export2" - are left out: the Audio
                                             //  export panel starts as designed, All Engine Patterns, Master, AutoCrop off)
          int a = 0, b = 0, c2 = 0, d = 0, lp = 0, cr = 0;
          float t = 0;
          sscanf(v, "%d %d %d %d %f %d %d", &a, &b, &c2, &d, &t, &lp, &cr);
          exSource = Clamp(a, 0, 3); exFiles = Clamp(b, 0, 2); exSingle = Clamp(c2, 0, 31); exNorm = Clamp(d, 0, 2);
          exTail = Clamp(t, 0.f, 60.f);
          exLoop = lp != 0; exCrop = cr != 0;
        }
        else if (!strcmp(k, "exshot")) {   // 10.74
          int vl = 127, f = 1, sn = 0, cr = 1;
          float t = 2;
          sscanf(v, "%d %d %d %f %d", &vl, &f, &sn, &t, &cr);
          exShotVel = Clamp(vl, 1, 127); exShotFx = f != 0; exShotSends = sn != 0; exShotTail = Clamp(t, 0.f, 60.f); exShotCrop = cr != 0;
        }
      }
    }
    else if (!strncmp(l.c(), "swingtpl ", 9)) swingTpls.push(Str(l.c() + 9));
    else if (!strncmp(l.c(), "followsong ", 11)) followSong = atoi(l.c() + 11) != 0;
    else if (!strncmp(l.c(), "tmkeeptrig ", 11)) tmKeepTrig = atoi(l.c() + 11) != 0;
    else if (!strncmp(l.c(), "gen ", 4)) {   // 10.59
      int m = 1, a = 1, b = 1, c3 = 0;
      sscanf(l.c() + 4, "%d %d %d %d", &m, &a, &b, &c3);
      genMode = Clamp(m, 0, 2); genPat = a != 0; genSnd = b != 0; genSwing = c3 != 0;
    }
    else if (!strncmp(l.c(), "genre ", 6)) genGenre = Str(l.c() + 6);
    else if (!strncmp(l.c(), "genroot ", 8)) genRoot = Str(l.c() + 8);
    else if (!strncmp(l.c(), "dicesim ", 8)) diceSimilar = Clamp((float)atof(l.c() + 8), 0.f, 1.f);   // 9.0: A Load also loads clicked sounds (the old "autoload" was slices only)
    // "slicemode" is not read back: Slice always starts off, so A Load works on a fresh start (9.3)
    if (!eol) break;
    line = eol + 1;
  }
  gDocsPath = docsPath;
}

void Settings::save() {
  Str p = ConfigPath();
  if (p.empty()) return;
  Str s("# Heist settings\n");
  for (int i = 0; i < favourites.n; i++) s += Str::fmt("fav %s\n", favourites[i].c()).c();
  for (int i = 0; i < favSounds.n; i++) s += Str::fmt("favsound %s\n", favSounds[i].c()).c();
  if (!lastFolder.empty()) s += Str::fmt("last %s\n", lastFolder.c()).c();
  for (int i = 0; i < recent.n; i++) s += Str::fmt("recent %s\n", recent[i].c()).c();
  s += Str::fmt("autopreview %d\npadstrack %d\n", autoPreview ? 1 : 0, padsTrack ? 1 : 0).c();
  s += Str::fmt("skinname %s\nuiscale %d\ntreew %d\npadsplit %d\nutilw %d\n", kSkinNames[Clamp(theme, 0, kSkinCount - 1)], uiScale, treeW,
                padSplit, utilW).c();
  s += Str::fmt("aload %d\nslicemode %d\n", autoLoad ? 1 : 0, sliceMode ? 1 : 0).c();
  s += Str::fmt("previewpad %d\n", previewPad ? 1 : 0).c();
  s += Str::fmt("dicesim %.3f\n", diceSimilar).c();
  s += Str::fmt("gen %d %d %d %d\n", genMode, genPat ? 1 : 0, genSnd ? 1 : 0, genSwing ? 1 : 0).c();
  if (!genGenre.empty()) s += Str::fmt("genre %s\n", genGenre.c()).c();
  if (!genRoot.empty()) s += Str::fmt("genroot %s\n", genRoot.c()).c();
  s += Str::fmt("playhost %d\n", playHost).c();
  s += Str::fmt("followsong %d\n", followSong).c();
  s += Str::fmt("tmkeeptrig %d\n", tmKeepTrig).c();
  s += Str::fmt("padfollowmidi %d\n", followMidi ? 1 : 0).c();
  s += Str::fmt("engfollowmidi %d\n", engFollowMidi ? 1 : 0).c();
  s += Str::fmt("pref fallthrough %d\npref qloops %d\npref auxpre %d\npref resetlayer %d\npref sensing %d\npref restoreouts %d\n",
                forceFallThrough, quantizeLoops, auxPreDefault, resetLayerOnLoad, activeSensing, restoreOutputs).c();
  s += Str::fmt("pref midioct %d\npref undo %d\npref metro %s\npref shading %d\npref modremove %d\npref docs %s\npref savesamples %d\n",
                midiOctave, undoStages, metronome.c(), shading, modRemove, docsPath.c(), saveSamples).c();
  s += Str::fmt("pref preroll %d\npref prerollrec %d\npref metrorec %d\npref metrovol2 %.3f\npref waitmidi %d\npref metroout %d\npref sendnote %d\npref sendcc %d\n",
                preRoll, preRollRecOnly, metroRecOnly, metroVol, waitMidi ? 1 : 0, metroOut, sendNote, sendCC).c();
  s += Str::fmt("pref lockmaps %d\npref slclassify %d\n", lockMaps ? 1 : 0, slClassify ? 1 : 0).c();
  s += Str::fmt("pref uipct %d\npref defpreset %s\n", uiPct, defaultPreset.c()).c();
  s += Str::fmt("pref hideptr %d\npref keyctl %d\npref extkeys %d\npref yvel %d\n", hidePtr ? 1 : 0, keyControls ? 1 : 0, extKeys ? 1 : 0, yVelPads ? 1 : 0).c();
  s += Str::fmt("pref tips %d\npref brtext %d\n", showTips ? 1 : 0, browserText).c();
  s += Str::fmt("pref sampler3 %d %d %d %d %.3f %d %.3f %.3f %d %d %d %.3f\npref slbeats %d\n", smpSource, smpChan, smpTrig, smpAssign, smpGain,
                smpMonitor ? 1 : 0, smpStart, smpStop, smpLenSecs ? 1 : 0, smpBars, smpBeats, smpSecs, slBeats ? 1 : 0).c();
  s += Str::fmt("pref export3 %d %d %d %d %.3f %d %d\n", exSource, exFiles, exSingle, exNorm, exTail, exLoop ? 1 : 0, exCrop ? 1 : 0).c();
  s += Str::fmt("pref exshot %d %d %d %.3f %d\n", exShotVel, exShotFx ? 1 : 0, exShotSends ? 1 : 0, exShotTail, exShotCrop ? 1 : 0).c();
  s += Str::fmt("pref viewmask %d\npref cols %d %d\npref sort %d %d\npref searchopt %d %d\npref previewout %d\npref splitlast %d %d %d\n", viewMask,
                colType, colSize, sortBy, sortDesc, searchSub, searchFav, previewOut, treeWLast, padSplitLast, utilWLast).c();
  for (int i = 0; i < recentSearches.n; i++) s += Str::fmt("pref rsearch %s\n", recentSearches[i].c()).c();
  for (int i = 0; i < savedSearches.n; i++) s += Str::fmt("pref ssearch %s\n", savedSearches[i].c()).c();
  for (int i = 0; i < shortlists.n; i++) s += Str::fmt("pref shortlist %s\n", shortlists[i].c()).c();
  for (int i = 0; i < favMeta.n; i++) s += Str::fmt("pref favmeta %s\n", favMeta[i].c()).c();
  for (int i = 0; i < noSlice.n; i++) s += Str::fmt("pref noslice %s\n", noSlice[i].c()).c();
  s += Str::fmt("swapadd %d\nrcmenu %d\nautocc %d\n", swapAddDelete ? 1 : 0, rightClickMenu ? 1 : 0, autoCC ? 1 : 0).c();
  for (int i = 0; i < swingTpls.n; i++) s += Str::fmt("swingtpl %s\n", swingTpls[i].c()).c();
  s += Str::fmt("winsize %d %d\n", winW, winH).c();
  WriteWholeFile(p.c(), s.c(), s.len);
}

// 10.19 (as designed): Open Recent is the last 5 presets - the engines, kits, pads, patterns, mappings and audio
//   opened, saved or exported don't go in it
static bool RecentPreset(const char* path) {
  const char* dot = path ? strrchr(path, '.') : nullptr;
  auto is = [&](const char* e) { const char* a = dot + 1; for (; *a && *e; a++, e++) if (Lower(*a) != *e) return false; return !*a && !*e; };
  return dot && (is("heistpreset") || is("geist"));
}
void Settings::addRecent(const char* path) {
  if (!RecentPreset(path)) return;
  Vec<Str> keep;
  keep.push(Str(path));
  for (int i = 0; i < recent.n && keep.n < kRecent; i++)
    if (!(recent[i] == path)) keep.push(recent[i]);
  recent.clear();
  for (int i = 0; i < keep.n; i++) recent.push(keep[i]);
  save();
}

void HeistLog(const char* fmt, ...) {
  static Str path;
  if (path.empty()) {
    Str cfg = ConfigPath();
    if (cfg.empty()) return;
    const char* name = PathFileName(cfg.c());
    path.set(cfg.c(), (int)(name - cfg.c()));
    path.append("heist-log.txt");
  }
  char line[1200];
  time_t t = time(nullptr);
  struct tm* lt = localtime(&t);
  int n = lt ? (int)strftime(line, 32, "%Y-%m-%d %H:%M:%S  ", lt) : 0;
  va_list a;
  va_start(a, fmt);
  vsnprintf(line + n, sizeof(line) - n - 2, fmt, a);
  va_end(a);
  strcat(line, "\n");
  AppendToFile(path.c(), line, 256 * 1024);
}

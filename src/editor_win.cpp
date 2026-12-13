// Windows editor window: child of the host's window, software canvas blitted with GDI.
#ifdef _WIN32
#include "app.h"
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commdlg.h>
#include <ole2.h>
// (shlobj.h clashes with Heist's names: the two folder-picker calls and their struct, declared here)
struct HeistBrowseInfoW { HWND hwndOwner; void* pidlRoot; LPWSTR pszDisplayName; LPCWSTR lpszTitle; UINT ulFlags; void* lpfn; LPARAM lParam; int iImage; };
extern "C" __declspec(dllimport) void* WINAPI SHBrowseForFolderW(HeistBrowseInfoW* bi);
extern "C" __declspec(dllimport) BOOL WINAPI SHGetPathFromIDListW(const void* pidl, LPWSTR path);

extern HINSTANCE g_hinst;

static wchar_t* Utf8ToWideAlloc(const char* s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
  wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * (n > 0 ? n : 1));
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  else w[0] = 0;
  return w;
}

static Str WideToUtf8(const wchar_t* w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  Str s;
  if (n <= 0) return s;
  char* b = (char*)malloc(n);
  WideCharToMultiByte(CP_UTF8, 0, w, -1, b, n, nullptr, nullptr);
  s.set(b);
  free(b);
  return s;
}

// OLE drop target: DAWs drag clips / browser files with OLE (DoDragDrop), and a host that registers its own drop target on a
// parent window would swallow them before WM_DROPFILES could reach us
static const GUID kIID_IUnknown = {0x00000000, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID kIID_IDropTarget = {0x00000122, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
struct WinEditor;
struct HeistDrop final : IDropTarget {
  LONG refs = 1;
  WinEditor* ed;
  bool ok = false;
  explicit HeistDrop(WinEditor* e) : ed(e) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!memcmp(&riid, &kIID_IUnknown, sizeof(GUID)) || !memcmp(&riid, &kIID_IDropTarget, sizeof(GUID))) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
  ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&refs); if (!r) delete this; return (ULONG)r; }
  static bool HasFiles(IDataObject* d) {
    FORMATETC f = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return d && d->QueryGetData(&f) == S_OK;
  }
  static int FileCount(IDataObject* d) {   // 9.21: how many files are being dragged
    FORMATETC f = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM m;
    if (!d || d->GetData(&f, &m) != S_OK) return 1;
    int n = 1;
    if (HDROP h = (HDROP)GlobalLock(m.hGlobal)) { n = (int)DragQueryFileW(h, 0xFFFFFFFF, nullptr, 0); GlobalUnlock(m.hGlobal); }
    ReleaseStgMedium(&m);
    return n < 1 ? 1 : n;
  }
  static Str FirstFile(IDataObject* d) {   // 10.41: the first file being dragged
    FORMATETC f = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM m;
    Str out;
    if (!d || d->GetData(&f, &m) != S_OK) return out;
    if (HDROP h = (HDROP)GlobalLock(m.hGlobal)) {
      wchar_t w[2048];
      if (DragQueryFileW(h, 0, w, 2048)) out = WideToUtf8(w);
      GlobalUnlock(m.hGlobal);
    }
    ReleaseStgMedium(&m);
    return out;
  }
  HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* d, DWORD, POINTL pt, DWORD* eff) override;
  HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD* eff) override;
  HRESULT STDMETHODCALLTYPE DragLeave() override;
  HRESULT STDMETHODCALLTYPE Drop(IDataObject* d, DWORD, POINTL pt, DWORD* eff) override;
};

// 9.21: dragging a .mid out of Heist (a pattern key): an OLE drag source with one file (CF_HDROP)
static const GUID kIID_IDataObject = {0x0000010e, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID kIID_IDropSource = {0x00000121, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID kIID_IEnumFORMATETC = {0x00000103, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
struct DropFilesHdr { DWORD pFiles; POINT pt; BOOL fNC; BOOL fWide; };   // DROPFILES (shlobj.h)
static FORMATETC HdropFormat() { FORMATETC f = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; return f; }
struct OneFmtEnum final : IEnumFORMATETC {
  LONG refs = 1;
  ULONG pos = 0;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!memcmp(&riid, &kIID_IUnknown, sizeof(GUID)) || !memcmp(&riid, &kIID_IEnumFORMATETC, sizeof(GUID))) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
  ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&refs); if (!r) delete this; return (ULONG)r; }
  HRESULT STDMETHODCALLTYPE Next(ULONG n, FORMATETC* out, ULONG* got) override {
    ULONG k = 0;
    if (n && pos == 0) { out[0] = HdropFormat(); pos = 1; k = 1; }
    if (got) *got = k;
    return k == n ? S_OK : S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE Skip(ULONG n) override { pos += n; return pos <= 1 ? S_OK : S_FALSE; }
  HRESULT STDMETHODCALLTYPE Reset() override { pos = 0; return S_OK; }
  HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** e) override { OneFmtEnum* c = new OneFmtEnum; c->pos = pos; *e = c; return S_OK; }
};
struct FileDataObj final : IDataObject {
  LONG refs = 1;
  Vec<wchar_t> path;   // the file, 0-terminated
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!memcmp(&riid, &kIID_IUnknown, sizeof(GUID)) || !memcmp(&riid, &kIID_IDataObject, sizeof(GUID))) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
  ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&refs); if (!r) delete this; return (ULONG)r; }
  static bool IsHdrop(const FORMATETC* f) { return f && f->cfFormat == CF_HDROP && (f->tymed & TYMED_HGLOBAL) && f->dwAspect == DVASPECT_CONTENT; }
  HRESULT STDMETHODCALLTYPE GetData(FORMATETC* f, STGMEDIUM* m) override {
    if (!IsHdrop(f)) return DV_E_FORMATETC;
    size_t bytes = sizeof(DropFilesHdr) + (path.n + 1) * sizeof(wchar_t);   // the list ends with an empty name
    HGLOBAL h = GlobalAlloc(GHND, bytes);
    if (!h) return E_OUTOFMEMORY;
    DropFilesHdr* df = (DropFilesHdr*)GlobalLock(h);
    df->pFiles = sizeof(DropFilesHdr);
    df->fWide = TRUE;
    memcpy((char*)df + sizeof(DropFilesHdr), path.d, path.n * sizeof(wchar_t));
    GlobalUnlock(h);
    m->tymed = TYMED_HGLOBAL;
    m->hGlobal = h;
    m->pUnkForRelease = nullptr;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* f) override { return IsHdrop(f) ? S_OK : DV_E_FORMATETC; }
  HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override { if (out) out->ptd = nullptr; return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD dir, IEnumFORMATETC** e) override {
    if (dir != DATADIR_GET) { *e = nullptr; return E_NOTIMPL; }
    *e = new OneFmtEnum;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
  HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
  HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
};
struct DragSrc final : IDropSource {
  LONG refs = 1;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!memcmp(&riid, &kIID_IUnknown, sizeof(GUID)) || !memcmp(&riid, &kIID_IDropSource, sizeof(GUID))) { *ppv = this; AddRef(); return S_OK; }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
  ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&refs); if (!r) delete this; return (ULONG)r; }
  HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL esc, DWORD keys) override {
    if (esc) return DRAGDROP_S_CANCEL;
    if (!(keys & MK_LBUTTON)) return DRAGDROP_S_DROP;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
};

// 9.80: the frames follow the display: a thread waits for each of DWM's compositions (the screen's refresh) and asks the window
//   for a tick - an even cadence, where the 10 ms timer really ticks every 15.6 ms (or 31) and jitters. Without DWM (or
//   where its wait returns at once) the thread paces itself at about 120 a second; the timer stays as the fallback
static const UINT WM_HEIST_VSYNC = WM_APP + 0x4856;
// (the thread's state is its own, shared with the editor and freed by whichever lets go last; the thread holds a reference
//  to this DLL, so an editor closed while the thread still waits on DWM - a sleeping display - leaves nothing dangling)
struct VsyncShared {
  volatile LONG refs = 2, run = 1, pending = 0, periodUs = 15600;
  HWND hwnd = nullptr;
  HMODULE self = nullptr, dwm = nullptr;
  typedef HRESULT(WINAPI* DwmFlushFn)();
  DwmFlushFn flush = nullptr;
  void release() { if (!InterlockedDecrement(&refs)) delete this; }
};
static DWORD WINAPI VsyncMain(void* arg) {
  VsyncShared* v = (VsyncShared*)arg;
  double last = NowSeconds(), avg = 0.0156;
  while (v->run) {
    double t0 = NowSeconds();
    HRESULT hr = v->flush ? v->flush() : E_FAIL;
    double t1 = NowSeconds();
    if (hr != S_OK || t1 - t0 < 0.002) { Sleep(8); t1 = NowSeconds(); }   // (no composition to wait for)
    double dt = t1 - last;
    last = t1;
    if (dt > 0.003 && dt < 0.05) avg = avg * 0.9 + dt * 0.1;
    InterlockedExchange(&v->periodUs, (LONG)(avg * 1e6));
    if (v->run && !InterlockedCompareExchange(&v->pending, 1, 0) && !PostMessageW(v->hwnd, WM_HEIST_VSYNC, 0, 0))
      InterlockedExchange(&v->pending, 0);   // (not posted: try again at the next one)
  }
  HMODULE self = v->self;
  if (v->dwm) FreeLibrary(v->dwm);
  v->release();
  if (self) FreeLibraryAndExitThread(self, 0);
  return 0;
}
struct VsyncPacer {
  VsyncShared* v = nullptr;
  HANDLE th = nullptr;
  LONG periodUs() const { return v ? v->periodUs : 15600; }
  void ack() { if (v) InterlockedExchange(&v->pending, 0); }
  void start(HWND h) {
    if (v) return;
    v = new VsyncShared;
    v->hwnd = h;
    v->dwm = LoadLibraryW(L"dwmapi.dll");
    v->flush = v->dwm ? (VsyncShared::DwmFlushFn)(void*)GetProcAddress(v->dwm, "DwmFlush") : nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void*)&VsyncMain, &v->self);
    th = CreateThread(nullptr, 0, VsyncMain, v, 0, nullptr);
    if (!th) {   // (no thread: the timer does it all)
      if (v->self) FreeLibrary(v->self);
      if (v->dwm) FreeLibrary(v->dwm);
      delete v;
      v = nullptr;
    }
  }
  void stop() {
    if (!v) return;
    InterlockedExchange(&v->run, 0);
    WaitForSingleObject(th, 100);   // (normally at once; a thread still waiting on DWM finishes on its own)
    CloseHandle(th);
    th = nullptr;
    v->release();
    v = nullptr;
  }
};

struct WinEditor : Editor {
  Plugin* p;
  VsyncPacer pacer;
  double lastVsync = 0;
  App* app = nullptr;
  HWND homeParent = nullptr;   // the host's window Heist sits in
  HWND hwnd = nullptr;
  bool tracking = false;
  wchar_t cls[64];
  HeistDrop* drop = nullptr;
  bool oleInit = false;
  bool draggingOut = false;   // 9.21: a .mid is being dragged out (DoDragDrop runs its own message loop)

  void dragOut(const char* file) {
    FileDataObj* obj = new FileDataObj;
    wchar_t* w = Utf8ToWideAlloc(file);
    for (wchar_t* c = w; *c; c++) obj->path.push(*c);
    obj->path.push(0);
    free(w);
    DragSrc* src = new DragSrc;
    ReleaseCapture();
    draggingOut = true;
    DWORD eff = 0;
    HRESULT hr = DoDragDrop(obj, src, DROPEFFECT_COPY, &eff);
    draggingOut = false;
    obj->Release();
    src->Release();
    Input& in = app->in;   // the button went up somewhere else
    in.down[0] = false;
    in.released[0] = true;
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(hwnd, &pt);
    in.setMouse(pt.x, pt.y);
    in.any = true;
    if (hr == DRAGDROP_S_DROP) p->setStatus("MIDI file dropped");
  }

  void dragAt(POINTL pt, bool over) {
    POINT q = {pt.x, pt.y};
    ScreenToClient(hwnd, &q);
    Input& in = app->in;
    in.setMouse(q.x, q.y);
    in.osDrag = over;
    in.any = true;
    tick();
  }
  void dropFiles(HDROP d, POINTL* screen) {
    Input& in = app->in;
    POINT pt;
    if (screen) { pt.x = screen->x; pt.y = screen->y; ScreenToClient(hwnd, &pt); }
    else DragQueryPoint(d, &pt);
    UINT n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n && i < 64; i++) {
      wchar_t f[2048];
      if (DragQueryFileW(d, i, f, 2048)) in.drops.push(WideToUtf8(f));
    }
    in.dropX = (int)floorf((pt.x - in.offX) / in.scale);
    in.dropY = (int)floorf((pt.y - in.offY) / in.scale);
    in.osDrag = false;
    in.any = true;
    tick();
  }

  // 10.16: while a system box is open the window's ticks stop (its message loop runs them: the button that opened it
  //   would open another, and another - Find missing files > Find Selected did)
  int modalDepth = 0;
  bool prevShown = false;   // 10.58: cv.prev holds a picture that was put on the screen (not the blank after a resize)
  // 10.58: a system box or file window opens from inside a frame, while the canvas is half drawn. While it is open the
  //   host can ask the window to repaint (one DAW does it while playing): that paint shows the last whole picture
  //   (cv.prev), and when it closes the whole window is painted again once the frame is finished
  struct ModalHold {
    WinEditor* e;
    explicit ModalHold(WinEditor* x) : e(x) { e->modalDepth++; }
    ~ModalHold() { if (--e->modalDepth == 0 && e->hwnd) InvalidateRect(e->hwnd, nullptr, FALSE); }
  };
  static bool FileDialog(void* ctx, bool save, const char* what, const char* ext, const char* dir, const char* defName, Str* out) {
    WinEditor* ed = (WinEditor*)ctx;
    ModalHold mh(ed);
    wchar_t file[2048] = {0};
    if (defName && defName[0]) {
      Str dn(defName);
      if (ext && ext[0]) { dn += "."; dn += ext; }
      wchar_t* w = Utf8ToWideAlloc(dn.c());
      wcsncpy(file, w, 2000);
      free(w);
    }
    // filter: "<what> (*.ext)\0*.ext\0All files\0*.*\0\0"
    wchar_t filt[512];
    int k = 0;
    auto put = [&](const char* s) { wchar_t* w = Utf8ToWideAlloc(s); for (wchar_t* c = w; *c && k < 500; c++) filt[k++] = *c; free(w); };
    // (10.8: ext may list several, space-separated: "*.a;*.b")
    Str pats;
    for (const char* e = ext ? ext : ""; *e;) {
      const char* sp = strchr(e, ' ');
      int n = sp ? (int)(sp - e) : (int)strlen(e);
      Str one;
      one.set(e, n);
      if (pats.len) pats += ";";
      pats += "*.";
      pats += one.c();
      e = sp ? sp + 1 : e + n;
    }
    // 10.16 (as designed): "title|type" - the window's own title and the one file type (no All files)
    const char* bar = what ? strchr(what, '|') : nullptr;
    Str ttl, typ(what ? what : "");
    if (bar) { ttl.set(what, (int)(bar - what)); typ = bar + 1; }
    put(Str::fmt("%s (%s)", typ.c(), pats.c()).c()); filt[k++] = 0;
    put(pats.c()); filt[k++] = 0;
    if (!bar) { put("All files"); filt[k++] = 0; put("*.*"); filt[k++] = 0; }
    filt[k++] = 0;
    wchar_t* wdir = Utf8ToWideAlloc(dir ? dir : "");
    Str ext1(ext ? ext : "");
    if (char* sp = strchr(ext1.s, ' ')) *sp = 0;   // (the default extension: the first)
    wchar_t* wext = Utf8ToWideAlloc(ext1.c());
    wchar_t* wtitle = Utf8ToWideAlloc(bar ? ttl.c() : Str::fmt("%s %s", save ? "Save" : "Open", what).c());
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = OPENFILENAME_SIZE_VERSION_400W;   // 10.57: the design's (its window has no places bar under Wine - the short struct)
    ofn.hwndOwner = ed->hwnd;
    ofn.lpstrFilter = filt;
    ofn.lpstrFile = file;
    ofn.nMaxFile = 2048;
    ofn.lpstrInitialDir = wdir[0] ? wdir : nullptr;
    ofn.lpstrDefExt = wext[0] ? wext : nullptr;
    ofn.lpstrTitle = wtitle;
    // 10.56: the design's own flags (read from its call: 0x00a81004 - sizing, long names, Explorer, file must exist, no
    //   read-only box) and no FlagsEx: Windows then shows its modern file window (OFN_EX_NOPLACESBAR, set before, made it
    //   fall back to the old one). (No change of the process's folder either.)
    ofn.Flags = OFN_ENABLESIZING | OFN_LONGNAMES | OFN_EXPLORER | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST : OFN_FILEMUSTEXIST);   // (10.57: a save into a folder that isn't there is refused in the window)
    (void)bar;
    BOOL r = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
    free(wdir); free(wext); free(wtitle);
    if (!r) return false;
    *out = WideToUtf8(file);
    return true;
  }

  static bool ClipGet(void* ctx, Str* out) {
    WinEditor* ed = (WinEditor*)ctx;
    if (!OpenClipboard(ed->hwnd)) return false;
    bool ok = false;
    if (HANDLE hd = GetClipboardData(CF_UNICODETEXT)) {
      if (const wchar_t* w = (const wchar_t*)GlobalLock(hd)) { *out = WideToUtf8(w); ok = true; GlobalUnlock(hd); }
    }
    CloseClipboard();
    return ok;
  }
  // 9.25: Reveal in Explorer - the file selected in its folder
  static bool Reveal(void*, const char* path) {
    wchar_t* w = Utf8ToWideAlloc(path);
    if (!w) return false;
    size_t n = wcslen(w) + 16;
    wchar_t* args = (wchar_t*)malloc(n * sizeof(wchar_t));
    if (!args) { free(w); return false; }
    swprintf(args, n, L"/select,\"%ls\"", w);
    HINSTANCE r = ShellExecuteW(nullptr, L"open", L"explorer.exe", args, nullptr, SW_SHOWNORMAL);
    free(args);
    free(w);
    return (INT_PTR)r > 32;
  }
  static void ClipSet(void* ctx, const char* text) {
    WinEditor* ed = (WinEditor*)ctx;
    wchar_t* w = Utf8ToWideAlloc(text);
    if (!w) return;
    size_t n = (wcslen(w) + 1) * sizeof(wchar_t);
    if (OpenClipboard(ed->hwnd)) {
      EmptyClipboard();
      if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n)) {
        memcpy(GlobalLock(g), w, n);
        GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
      }
      CloseClipboard();
    }
    free(w);
  }

  explicit WinEditor(Plugin* pl) : p(pl) { App::SavedSize(&w, &h); }
  ~WinEditor() override { close(); delete app; }

  static LRESULT CALLBACK Proc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    WinEditor* ed = (WinEditor*)GetWindowLongPtrW(hw, GWLP_USERDATA);
    if (!ed) return DefWindowProcW(hw, msg, wp, lp);
    return ed->handle(hw, msg, wp, lp);
  }

  // 9.27: a folder (Documents path, Find missing files > Auto Find)
  // 10.76: it opens on the folder Heist suggests (it opened on the Desktop)
  static int CALLBACK FolderInit(HWND h, UINT msg, LPARAM, LPARAM data) {
    if (msg == 1 && data) SendMessageW(h, WM_USER + 103, TRUE, data);   // BFFM_INITIALIZED: BFFM_SETSELECTIONW
    return 0;
  }
  static bool FolderDialog(void* ctx, const char* title, const char* start, Str* out) {
    WinEditor* ed = (WinEditor*)ctx;
    ModalHold mh(ed);
    wchar_t* ws = start && start[0] ? Utf8ToWideAlloc(start) : nullptr;
    wchar_t* wt = Utf8ToWideAlloc(title);
    wchar_t name[MAX_PATH] = {0};
    HeistBrowseInfoW bi;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = ed->hwnd;
    bi.pszDisplayName = name;
    bi.lpszTitle = wt;
    bi.ulFlags = 0x1 | 0x40;   // BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE
    bi.lpfn = (void*)FolderInit;
    bi.lParam = (LPARAM)ws;
    void* id = SHBrowseForFolderW(&bi);
    free(wt);
    free(ws);
    if (!id) return false;
    wchar_t path[MAX_PATH] = {0};
    bool ok = SHGetPathFromIDListW(id, path) != 0;
    CoTaskMemFree(id);
    if (ok) *out = WideToUtf8(path);
    return ok;
  }
  // 10.19 (as designed): a question in the system's own message box (Yes / No)
  static bool AskYesNo(void* ctx, const char* title, const char* text) {
    WinEditor* ed = (WinEditor*)ctx;
    ModalHold mh(ed);
    wchar_t* wt = Utf8ToWideAlloc(title);
    wchar_t* wx = Utf8ToWideAlloc(text);
    int r = MessageBoxW(ed->hwnd, wx, wt, MB_YESNO);
    free(wt);
    free(wx);
    return r == IDYES;
  }
  // 10.56 (as designed): "Confirm" - the system's box with OK / Cancel, no icon
  static bool AskOkCancel(void* ctx, const char* title, const char* text) {
    WinEditor* ed = (WinEditor*)ctx;
    ModalHold mh(ed);
    wchar_t* wt = Utf8ToWideAlloc(title);
    wchar_t* wx = Utf8ToWideAlloc(text);
    int r = MessageBoxW(ed->hwnd, wx, wt, MB_OKCANCEL);
    free(wt);
    free(wx);
    return r == IDOK;
  }
  // 10.56: inside a load (the editor's ticks wait): what changed on the canvas, on the screen now
  static void PresentNow(void* ctx) {
    WinEditor* ed = (WinEditor*)ctx;
    if (!ed->hwnd || !ed->app) return;
    Rect bands[40];
    int n = ed->app->cv.takeDirtyBands(bands, 40);
    if (n > 0) ed->prevShown = true;
    int ox = ed->app->in.offX, oy = ed->app->in.offY;
    for (int i = 0; i < n; i++) {
      RECT rc = {bands[i].x + ox, bands[i].y + oy, bands[i].r() + ox, bands[i].b() + oy};
      InvalidateRect(ed->hwnd, &rc, FALSE);
    }
    if (n > 0) UpdateWindow(ed->hwnd);
  }
  static bool OpenDialog(void* ctx, Str* out) {
    WinEditor* ed = (WinEditor*)ctx;
    ModalHold mh(ed);
    wchar_t file[2048] = {0};
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = OPENFILENAME_SIZE_VERSION_400W;   // 10.57: the design's (its window has no places bar under Wine - the short struct)
    ofn.hwndOwner = ed->hwnd;
    ofn.lpstrFilter = L"Audio files (*.wav;*.aif;*.aiff;*.rx2;*.rex;*.rcy)\0*.wav;*.aif;*.aiff;*.aifc;*.rx2;*.rex;*.rcy\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 2048;
    ofn.Flags = OFN_ENABLESIZING | OFN_LONGNAMES | OFN_EXPLORER | OFN_HIDEREADONLY | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;   // 10.56 (as FileDialog)
    wchar_t* wt = nullptr;
    if (ed->app && !ed->app->openTitle.empty()) { wt = Utf8ToWideAlloc(ed->app->openTitle.c()); ofn.lpstrTitle = wt; ed->app->openTitle = ""; }
    BOOL got = GetOpenFileNameW(&ofn);
    free(wt);
    if (!got) return false;
    *out = WideToUtf8(file);
    return true;
  }

  bool open(void* parent) override {
    if (hwnd) close();
    if (!app) {
      app = new App(p);
      app->platform = this;
      app->openFileDialog = OpenDialog;
      app->fileDialog = FileDialog;
      app->folderDialog = FolderDialog;
      app->askYesNo = AskYesNo;
      app->askOkCancel = AskOkCancel;
      app->presentNow = PresentNow;
      app->clipGet = ClipGet;
      app->clipSet = ClipSet;
      app->hostSpace = HostSpaceHook;
      app->escHeld = EscHeldHook;   // 10.75
      app->dropKeys = DropKeysHook;   // (no keep-alive: looking at the queue would run messages sent to the host mid-export)
      app->revealFile = Reveal;
    }
    w = app->cv.w; h = app->cv.h;
    // class name unique to this copy of the DLL
    swprintf(cls, 64, L"Heist_%p", (void*)g_hinst);
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    if (!GetClassInfoW(g_hinst, cls, &wc)) {
      wc.style = CS_DBLCLKS;
      wc.lpfnWndProc = Proc;
      wc.hInstance = g_hinst;
      wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
      wc.lpszClassName = cls;
      RegisterClassW(&wc);
    }
    // 11.10 (as designed): the window takes the host's DPI handling and the display's scaling is not followed - the
    // size is Preferences > UI scaling alone (9.35 to 11.9 followed the display's scaling, which could open the window
    // bigger than the screen)
    hwnd = CreateWindowExW(0, cls, L"Heist", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, w, h, (HWND)parent, nullptr, g_hinst, nullptr);
    if (!hwnd) return false;
    xwW = w; xwH = h;   // 10.44: (the size it really has)
    homeParent = (HWND)parent;
    {   // the grip can go up to the monitor's work area
      MONITORINFO mi;
      memset(&mi, 0, sizeof mi);
      mi.cbSize = sizeof mi;
      if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
        app->maxW = (mi.rcWork.right - mi.rcWork.left) - 16;
        app->maxH = (mi.rcWork.bottom - mi.rcWork.top) - 60;
      }
    }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)this);
    DragAcceptFiles(hwnd, TRUE);
    // 10.37: the text box for typing (off the window's edge) and the hook for the keys Heist keeps
    typeBox = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, -40, -40, 8, 8, hwnd, nullptr, g_hinst, nullptr);
    if (typeBox) {
      SetPropW(typeBox, L"HeistEditor", (HANDLE)this);
      typeBoxOrig = (WNDPROC)SetWindowLongPtrW(typeBox, GWLP_WNDPROC, (LONG_PTR)TypeBoxProc);
    }
    for (WinEditor*& e : sEds) if (!e) { e = this; break; }
    keyHook = SetWindowsHookExW(WH_KEYBOARD, KeyHook, nullptr, GetCurrentThreadId());
    HRESULT oi = OleInitialize(nullptr);   // S_FALSE: the host already did - still balanced by OleUninitialize
    oleInit = oi == S_OK || oi == S_FALSE;
    if (oleInit) {
      drop = new HeistDrop(this);
      if (RegisterDragDrop(hwnd, drop) != S_OK) { drop->Release(); drop = nullptr; }
    }
    SetTimer(hwnd, 1, 10, nullptr);   // 9.61: 10 ms (Windows rounds 16 up to 31 ms - the rings and drags ran at 32 fps)
    pacer.start(hwnd);   // 9.80
    app->firstFrame = true;
    memset(app->cv.prev, 0xFF, (size_t)app->cv.w * app->cv.h * 4);
    prevShown = false;
    tick();
    return true;
  }

  void close() override {
    if (!hwnd) return;
    pacer.stop();
    KillTimer(hwnd, 1);
    if (drop) { RevokeDragDrop(hwnd); drop->ed = nullptr; drop->Release(); drop = nullptr; }
    if (oleInit) { OleUninitialize(); oleInit = false; }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    if (keyHook) { UnhookWindowsHookEx(keyHook); keyHook = nullptr; }
    for (WinEditor*& e : sEds) if (e == this) e = nullptr;
    DestroyWindow(hwnd);   // (the text box with it)
    typeBox = nullptr;
    typeBoxOrig = nullptr;
    hwnd = nullptr;
    // (9.83: the drawn pointers go with the window - they were kept for the life of the process)
    SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW));
    for (HCURSOR& a : artCur) if (a) { DestroyCursor(a); a = nullptr; }
    shownCursor = -1;
  }
  bool isOpen() override { return hwnd != nullptr; }
  void idle() override {}
  // 9.42: keys the host passes on (hosts that keep the keyboard): the text field, menu or dialog that has it takes them
  bool key(int ch, int vkey, int mods, bool down) override {
    if (!app || !hwnd) return false;
    // 10.37: a key Heist has just passed on to the host's window and used itself, handed back through the plug-in's key
    // callback (some hosts do): already done - the host's
    if (fwdKey && App::KeyOfVst(ch, vkey) == fwdKey && NowSeconds() - fwdT < 0.5) {
      if (!down) fwdKey = 0;
      return false;
    }
    app->hostActedKey = 0;
    bool used = app->hostKey(ch, vkey, mods, down);
    if (app->hostActedKey) hostActT = NowSeconds();
    if (used) {
      app->in.any = true;
      tick();
    }
    return used;
  }

  // 9.18: a new window size (the grip): the canvas, this window, then the host's frame
  // 10.44: the size this window really has. A new size takes effect once its picture is drawn (tick), the host's frame
  //   told after; made smaller, the window keeps the frame's size until the frame has followed, the part outside the
  //   picture painted plain - shrunk at once, the frame (still bigger) showed the old picture there: the macros and the
  //   source buttons twice while the grip was dragged fast
  int xwW = 0, xwH = 0;   // (set when the window is made)
  double shrinkT = 0;
  bool sizePending = false;
  bool parentSize(int& pw, int& ph) {
    if (!homeParent || !IsWindow(homeParent)) return false;
    RECT r;
    if (!GetClientRect(homeParent, &r)) return false;
    pw = r.right - r.left; ph = r.bottom - r.top;
    return true;
  }
  void settleWindow() {   // the frame has followed (or a second has gone by): the window back to the picture's size
    if (xwW <= w && xwH <= h) return;
    int pw = 0, ph = 0;
    if (parentSize(pw, ph) && (pw > w || ph > h) && NowSeconds() - shrinkT < 1.0) return;
    xwW = w; xwH = h;
    SetWindowPos(hwnd, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  }
  void applySize(int nw, int nh) {
    app->setSize(nw, nh);
    w = app->cv.w; h = app->cv.h;
    {
      int pw = 0, ph = 0;
      if (!parentSize(pw, ph)) pw = ph = 0;
      xwW = Max(w, Min(pw, xwW)); xwH = Max(h, Min(ph, xwH));
      if (xwW > w || xwH > h) shrinkT = NowSeconds();
    }
    sizePending = true;
    memset(app->cv.prev, 0xFF, (size_t)app->cv.w * app->cv.h * 4);
    prevShown = false;
    lastSize = NowSeconds();
  }
  double lastSize = 0;

  HWND hostWindow() {   // the host's main window (the top HeistAudio of the window Heist is in): keys Heist doesn't use go there
    if (!homeParent || !IsWindow(homeParent)) return nullptr;
    HWND h = GetAncestor(homeParent, GA_ROOTOWNER);
    return h ? h : GetAncestor(homeParent, GA_ROOT);
  }
  // 10.75: Esc held right now, in the host's window (a long export can be stopped - its messages wait meanwhile)
  static bool EscHeldHook(void* pf) {
    WinEditor* ed = (WinEditor*)pf;
    if (!(GetAsyncKeyState(VK_ESCAPE) & 0x8000)) return false;
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    // (the keyboard in Heist's window or the host window it sits in - also when the host runs Heist in a separate process)
    HWND top = ed && ed->hwnd ? GetAncestor(ed->hwnd, GA_ROOT) : nullptr;
    HWND owner = ed ? ed->hostWindow() : nullptr;
    if (fg == top || fg == owner) return true;
    wchar_t cls[16] = {};
    if (GetClassNameW(fg, cls, 16) && !lstrcmpW(cls, L"Ghost")) return true;   // (the system's stand-in for a busy host window)
    DWORD a = 0, b = 0, c = 0;
    GetWindowThreadProcessId(fg, &a);
    if (top) GetWindowThreadProcessId(top, &b);
    if (owner) GetWindowThreadProcessId(owner, &c);
    return a == GetCurrentProcessId() || (b && a == b) || (c && a == c);
  }
  // 10.75: after an export stopped with Esc - once Esc is let go, the keys pressed while it ran go nowhere (Esc would reach
  //   the host); Heist's own keyboard hook lets them by meanwhile (taking a key out of the queue calls it)
  static inline bool gDropping = false;
  static void DropKeysHook(void*) {
    for (int i = 0; i < 1000 && (GetAsyncKeyState(VK_ESCAPE) & 0x8000); i++) Sleep(10);   // (10 s at most - no repeats left over)
    gDropping = true;
    MSG m;
    while (PeekMessageW(&m, nullptr, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE)) {}
    gDropping = false;
  }
  static bool HostSpaceHook(void* pf) {   // Play: Space to the host (its play / stop), once the mouse button is up
    WinEditor* ed = (WinEditor*)pf;
    if (!ed || !ed->hwnd || !ed->hostWindow()) return false;
    ed->spacePending = true;
    return true;
  }
  bool spacePending = false;
  void sendSpace() {
    // a real key press (as if Space were hit with Heist clicked): hosts take their shortcuts in their message loop, which a
    // message posted to their window would skip (and some ignore keys while a mouse button is held)
    spacePending = false;
    SetFocus(hwnd);
    INPUT k[2];
    memset(k, 0, sizeof k);
    k[0].type = k[1].type = INPUT_KEYBOARD;
    k[0].ki.wVk = k[1].ki.wVk = VK_SPACE;
    k[0].ki.wScan = k[1].ki.wScan = 0x39;
    k[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, k, sizeof(INPUT));
  }
  // 10.37: Windows keys -> Heist's
  static int VkToKey(WPARAM vk) {
    switch (vk) {
      case VK_UP: return KEY_UP;
      case VK_DOWN: return KEY_DOWN;
      case VK_LEFT: return KEY_LEFT;
      case VK_RIGHT: return KEY_RIGHT;
      case VK_RETURN: return KEY_ENTER;
      case VK_ESCAPE: return KEY_ESC;
      case VK_BACK: return KEY_BACKSPACE;
      case VK_DELETE: return KEY_DELETE;
      case VK_PRIOR: return KEY_PGUP;
      case VK_NEXT: return KEY_PGDN;
      case VK_SPACE: return KEY_SPACE;
      case VK_HOME: return KEY_HOME;
      case VK_END: return KEY_END;
      case VK_TAB: return KEY_TAB;
    }
    return 0;
  }
  static int CtrlKey(WPARAM vk) {   // Ctrl+A / C / X / V (a text box's)
    if (GetKeyState(VK_CONTROL) >= 0 || GetKeyState(VK_MENU) < 0) return 0;
    return vk == 'A' ? KEY_SELALL : vk == 'C' ? KEY_COPY : vk == 'X' ? KEY_CUT : vk == 'V' ? KEY_PASTE : 0;
  }
  // 10.37 (as designed): keys Heist doesn't keep go to the top window it sits in (the host's plug-in window)
  HWND keyTarget() {
    if (!hwnd) return nullptr;
    HWND t = GetAncestor(hwnd, GA_ROOT);
    return t && t != hwnd ? t : nullptr;
  }
  // 10.37 (as designed): the keys Heist keeps (KeyHook) never reach the host - taken as they come off the queue
  static inline WinEditor* sEds[32] = {};
  static WinEditor* FocusedEditor(bool* inBox) {
    HWND f = GetFocus();
    for (WinEditor* ed : sEds)
      if (ed && ed->hwnd && ed->app && (f == ed->hwnd || (ed->typeBox && f == ed->typeBox))) { *inBox = f != ed->hwnd; return ed; }
    return nullptr;
  }
  static LRESULT CALLBACK KeyHook(int code, WPARAM vk, LPARAM lp) {
    bool inBox = false;
    if (gDropping && code >= 0) return 1;   // 10.75 (keys being dropped after a stopped export: no one sees them)
    if (code >= 0) {
      if (WinEditor* ed = FocusedEditor(&inBox)) {
        if (inBox) {   // typing: Esc ends it, as designed box - taken here, as some hosts (the CLAP one) take Esc
          if (code == HC_ACTION && vk == VK_ESCAPE && ed->app->typingNow()) {   // before the box sees it
            if (!(lp & 0x80000000)) { ed->mods(); ed->app->in.key(KEY_ESC); ed->app->in.any = true; ed->tick(); }
            return 1;
          }
          return CallNextHookEx(nullptr, code, vk, lp);
        }
        const int k = VkToKey(vk);
        if (code == HC_ACTION && k && !ed->app->typingNow() && ed->app->keyRoute(k) == App::KEYS_HEIST) {   // (a peek: left alone)
          if (!(lp & 0x80000000)) { ed->mods(); ed->app->in.key(k); ed->app->in.any = true; ed->tick(); }
          return 1;
        }
      }
    }
    return CallNextHookEx(nullptr, code, vk, lp);
  }
  HHOOK keyHook = nullptr;
  double hostActT = 0;   // 10.37: when the key callback last used a key (App::hostActedKey)
  int fwdKey = 0;      // 10.37: the last key passed on that Heist used too, and when
  double fwdT = 0;
  // 10.37 (as designed text boxes): while Heist's text field has the keyboard, a real (empty, unseen) Windows text box
  // has the focus - hosts see a text field (no shortcuts, no notes from the computer keyboard, Esc not theirs) - and hands
  // every key to Heist's field
  HWND typeBox = nullptr;
  WNDPROC typeBoxOrig = nullptr;
  static LRESULT CALLBACK TypeBoxProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    WinEditor* ed = (WinEditor*)GetPropW(hw, L"HeistEditor");
    if (!ed || !ed->typeBoxOrig) return DefWindowProcW(hw, msg, wp, lp);
    switch (msg) {
      case WM_KEYDOWN: case WM_KEYUP: case WM_CHAR: case WM_SYSKEYDOWN: case WM_SYSKEYUP: case WM_SYSCHAR: case WM_DEADCHAR:
        return ed->hwnd && ed->app ? ed->handle(ed->hwnd, msg, wp, lp) : 0;
      case WM_PASTE: case WM_CUT: case WM_CLEAR: case WM_UNDO: case WM_CONTEXTMENU: return 0;
      case WM_NCDESTROY: { WNDPROC o = ed->typeBoxOrig; RemovePropW(hw, L"HeistEditor"); return CallWindowProcW(o, hw, msg, wp, lp); }
    }
    return CallWindowProcW(ed->typeBoxOrig, hw, msg, wp, lp);
  }
  void syncTypeBox() {   // the focus follows: Heist's field typing -> the box; done -> Heist's window
    if (!typeBox || !hwnd || !app) return;
    const bool typing = app->typingNow();
    HWND f = GetFocus();
    if (typing && f == hwnd) SetFocus(typeBox);
    else if (!typing && f == typeBox) SetFocus(hwnd);
  }

  int shownCursor = -1;
  HCURSOR artCur[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};   // 9.40: the drawn pointers (CursorArtIndex), made on first use
  // 9.40: a pointer from a 16 x 16 picture ('#' black, 'o' white) at the top left of the system's pointer size
  HCURSOR makeArtCursor(const CursorArt& a) {
    int cw = GetSystemMetrics(SM_CXCURSOR), ch = GetSystemMetrics(SM_CYCURSOR);
    if (cw < 16 || ch < 16 || cw > 128 || ch > 128) cw = ch = 32;
    int stride = (cw + 7) / 8;
    Vec<u8> andM, xorM;
    if (!andM.reserve(stride * ch) || !xorM.reserve(stride * ch)) return nullptr;   // (10.75: no memory - the system's pointer)
    for (int i = 0; i < stride * ch; i++) { andM.push(0xFF); xorM.push(0); }
    for (int y = 0; y < 24 && y < ch && a.rows[y]; y++)
      for (int x = 0; x < 24 && x < cw && a.rows[y][x]; x++) {
        char k = a.rows[y][x];
        if (k != 'o' && k != '#') continue;
        int b = x & 7, i = y * stride + x / 8;
        andM[i] &= ~(0x80 >> b);
        if (k == 'o') xorM[i] |= 0x80 >> b;
      }
    return CreateCursor(GetModuleHandleW(nullptr), a.hx, a.hy, cw, ch, andM.d, xorM.d);
  }
  // 9.88: a soft-edged pointer in full colour (a 32-bit picture with its alpha), at the top left of the system's pointer
  // size; nullptr if the system won't make it (the two-colour one is used then)
  HCURSOR makeArgbCursor(const CursorArgb& a) {
    int cw = GetSystemMetrics(SM_CXCURSOR), ch = GetSystemMetrics(SM_CYCURSOR);
    if (cw < a.w || ch < a.h || cw > 128 || ch > 128) cw = ch = Max(32, Max(a.w, a.h));
    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof bi;
    bi.bV5Width = cw;
    bi.bV5Height = -ch;   // (top-down)
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000; bi.bV5GreenMask = 0x0000FF00; bi.bV5BlueMask = 0x000000FF; bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP col = CreateDIBSection(dc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (!col || !bits) { if (col) DeleteObject(col); return nullptr; }
    u32* px = (u32*)bits;
    int stride = ((cw + 15) / 16) * 2;   // (a 1-bit bitmap's rows are whole words)
    Vec<u8> andM;
    if (!andM.reserve(stride * ch)) { DeleteObject(col); return nullptr; }   // (10.75: no memory - no cursor picture)
    for (int i = 0; i < stride * ch; i++) andM.push(0xFF);   // (the mask: clear where the picture is - for systems without alpha)
    for (int y = 0; y < ch; y++)
      for (int x = 0; x < cw; x++) {
        u32 v = x < a.w && y < a.h ? a.px[y * a.w + x] : 0;
        px[y * cw + x] = v;
        if ((v >> 24) >= 0x80) andM[y * stride + x / 8] &= (u8)~(0x80 >> (x & 7));
      }
    HBITMAP mask = CreateBitmap(cw, ch, 1, 1, andM.d);
    ICONINFO ii = {};
    ii.fIcon = FALSE;
    ii.xHotspot = (DWORD)a.hx;
    ii.yHotspot = (DWORD)a.hy;
    ii.hbmMask = mask;
    ii.hbmColor = col;
    HCURSOR c = mask ? (HCURSOR)CreateIconIndirect(&ii) : nullptr;
    DeleteObject(col);
    if (mask) DeleteObject(mask);
    return c;
  }
  __attribute__((noinline)) void applyCursor() {   // (kept out of line, as in the released build)
    int c = app->cursor;
    HCURSOR h = nullptr;
    int ai = CursorArtIndex(c);
    if (ai >= 0) {
      HCURSOR& a = artCur[ai];
      if (!a) {
        const CursorArgb* ca = CursorArgbOf(c);
        if (ca) a = makeArgbCursor(*ca);
        if (!a) a = makeArtCursor(kCursorArt[ai]);
      }
      h = a;
    }
    if (!h) {
      LPCWSTR id = c == CURSOR_WE ? (LPCWSTR)IDC_SIZEWE : c == CURSOR_NS ? (LPCWSTR)IDC_SIZENS
                 : c == CURSOR_NWSE ? (LPCWSTR)IDC_SIZENWSE
                 : c == CURSOR_IBEAM ? (LPCWSTR)IDC_IBEAM : (LPCWSTR)IDC_ARROW;
      h = LoadCursorW(nullptr, id);
    }
    if (c == CURSOR_NONE) h = nullptr;   // 9.50: a knob being dragged
    SetCursor(h);
    shownCursor = c;
  }
  // 9.50: while a knob is dragged the pointer hides and stays put; the knob gets the mouse's movement (no screen edge stops it)
  double lastMoveTick = 0;
  bool rel = false;
  POINT relScr = {0, 0}, relCli = {0, 0};
  int relVX = 0, relVY = 0;
  void relCheck() {
    bool want = app->cursor == CURSOR_NONE && GetCapture() == hwnd;
    if (want && !rel) {
      rel = true;
      GetCursorPos(&relScr);
      relCli = relScr;
      ScreenToClient(hwnd, &relCli);
      relVX = relCli.x; relVY = relCli.y;
    } else if (!want && rel) {
      rel = false;
      SetCursorPos(relScr.x, relScr.y);   // back where the drag began
      app->in.setMouse(relCli.x, relCli.y);
      app->in.any = true;
    }
  }

  // 9.31: the host's window resized by its edges: Heist follows it (its own grip still works)
  int parW0 = 0, parH0 = 0;
  double parCheck = 0;
  void followParent() {
    if (NowSeconds() - parCheck < 0.2 || app->sizing || sizePending || !homeParent || !IsWindow(homeParent)) return;
    parCheck = NowSeconds();
    RECT r;
    if (!GetClientRect(homeParent, &r)) return;
    int pw = r.right - r.left, ph = r.bottom - r.top;
    if (!parW0) { parW0 = pw; parH0 = ph; return; }
    if (pw == parW0 && ph == parH0) return;
    parW0 = pw; parH0 = ph;
    if (NowSeconds() - lastSize < 0.5 || (pw == w && ph == h) || (pw == xwW && ph == xwH)) return;   // (our own resize, answered; 10.44: or the bigger size kept while the frame shrinks)
    int nw = (int)(pw / app->cv.sc), nh = (int)(ph / app->cv.sc);
    if (nw < 600 || nh < 400) return;
    app->wantW = nw; app->wantH = nh;
    app->settings.winW = Max(nw, (int)App::MINW); app->settings.winH = Max(nh, (int)App::MINH);
    app->settings.save();
  }

  void tick() {
    if (!hwnd || !app || draggingOut || modalDepth > 0) return;
    followParent();
    if (spacePending && GetAsyncKeyState(VK_LBUTTON) >= 0) sendSpace();
    for (int e = 0; e < Plugin::kEngines; e++) p->engs[e].idle();
    // the grip: follow it at most about 40 times a second (the host resizes its frame each time), always on release
    if (app->wantW > 0 && (!app->sizing || NowSeconds() - lastSize > 0.025)) {
      applySize(app->wantW, app->wantH);
      app->wantW = app->wantH = 0;
    }
    bool drew = app->frame();
    if (sizePending) {   // 10.44: (see xwW) the window with its new picture, then the host's frame
      sizePending = false;
      SetWindowPos(hwnd, nullptr, 0, 0, xwW, xwH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      InvalidateRect(hwnd, nullptr, FALSE);
      UpdateWindow(hwnd);
      { Rect bands[40]; app->cv.takeDirtyBands(bands, 40); prevShown = true; }   // (all of it painted just now: not again below)
      if (p->hif) p->hif->sizeWindow(w, h);
      lastSize = NowSeconds();
    } else if (xwW > w || xwH > h) settleWindow();
    syncTypeBox();   // 10.37
    relCheck();
    if (!app->dragOutPath.empty()) {   // 9.21: a pattern key is being dragged out
      Str f = app->dragOutPath;
      app->dragOutPath = "";
      dragOut(f.c());
      drew = app->frame() || drew;
    }
    if (drew && app->cursor != shownCursor) {   // the pointer follows what's under it (splitters, text)
      POINT pt; GetCursorPos(&pt);
      if (WindowFromPoint(pt) == hwnd || GetCapture() == hwnd) applyCursor();
    }
    if (drew) {
      Rect bands[40];
      int n = app->cv.takeDirtyBands(bands, 40);
      if (n > 0) prevShown = true;
      int ox = app->in.offX, oy = app->in.offY;
      for (int i = 0; i < n; i++) {
        RECT rc = {bands[i].x + ox, bands[i].y + oy, bands[i].r() + ox, bands[i].b() + oy};
        InvalidateRect(hwnd, &rc, FALSE);
      }
      // 9.81: shown now - WM_PAINT only comes once the queue is empty, and the display's ticks keep it busy, so a frame that
      //   took longer than a tick (a dialog fading in) was drawn but never shown: the fade showed as one jump at its end
      if (n > 0) UpdateWindow(hwnd);
    }
  }

  void mods() {
    app->in.shift = GetKeyState(VK_SHIFT) < 0;
    app->in.ctrl = GetKeyState(VK_CONTROL) < 0;
    app->in.alt = GetKeyState(VK_MENU) < 0;
  }

  LRESULT handle(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    Input& in = app->in;
    switch (msg) {
      case WM_TIMER:   // (9.80: only while the display's ticks don't come)
        if (app && NowSeconds() - lastVsync > 0.06) { app->tickPeriod = 0.0156; tick(); }
        return 0;
      case WM_HEIST_VSYNC:
        lastVsync = NowSeconds();
        if (app) app->tickPeriod = pacer.periodUs() * 1e-6;
        // 9.97: the mouse buttons and the keys first. Windows hands out posted messages (these ticks) before input, so
        //   while a frame took about as long as the display's tick (playing, a dialog or a menu open), the next tick
        //   was always waiting and a click or a key waited behind it for seconds - the editor and the DAW froze. A
        //   click or a key draws a frame of its own (so does a move while something is dragged - 10.0: steps drawn or erased too). And the next
        //   tick is only asked for once this one is drawn.
        if (!(HIWORD(GetQueueStatus(QS_MOUSEBUTTON | QS_KEY | (app && (app->in.down[0] || app->in.down[1]) && app->dragging() && GetCapture() == hwnd ? QS_MOUSEMOVE : 0))))) tick();
        pacer.ack();
        return 0;
      case WM_SIZE: break;
      case WM_ERASEBKGND: return 1;
      case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) { applyCursor(); return TRUE; }
        break;
      case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hw, &ps);
        BITMAPINFO bi;
        memset(&bi, 0, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = app->cv.w;
        bi.bmiHeader.biHeight = -app->cv.h;   // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        int ox = app->in.offX, oy = app->in.offY, cw = app->cv.w, ch = app->cv.h;
        const u32* pic = modalDepth > 0 && prevShown && app->cv.prev ? app->cv.prev : app->cv.px;   // 10.58 (see ModalHold)
        SetDIBitsToDevice(dc, ox, oy, cw, ch, 0, 0, 0, ch, pic, &bi, DIB_RGB_COLORS);
        if (xwW > ox + cw || xwH > oy + ch) {   // 10.44: a shrink waiting for the host's frame: the rest plain
          const u32 c = Col.bg;
          HBRUSH br = CreateSolidBrush(RGB((c >> 16) & 255, (c >> 8) & 255, c & 255));
          RECT r1 = {ox + cw, 0, xwW, xwH}, r2 = {0, oy + ch, xwW, xwH};
          if (xwW > ox + cw) FillRect(dc, &r1, br);
          if (xwH > oy + ch) FillRect(dc, &r2, br);
          DeleteObject(br);
        }
        EndPaint(hw, &ps);
        return 0;
      }
      case WM_MOUSEMOVE:
        {   // 9.81 (check): a release the window never got (the host or another window took it): the move says no button is
          // down - let go now (a drag kept following the mouse until the next click)
          static const WPARAM kMk[3] = {MK_LBUTTON, MK_RBUTTON, MK_MBUTTON};
          bool let = false;
          for (int b = 0; b < 3; b++)
            if (in.down[b] && !(wp & kMk[b])) { in.down[b] = false; in.released[b] = true; in.any = true; let = true; }
          if (let && !in.down[0] && !in.down[1] && !in.down[2] && GetCapture() == hw) ReleaseCapture();
        }
        if (rel) {   // 9.50: relative (a knob): add the movement, put the pointer back
          int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
          if (x != relCli.x || y != relCli.y) {
            relVX += x - relCli.x; relVY += y - relCli.y;
            SetCursorPos(relScr.x, relScr.y);
          }
          in.setMouse(relVX, relVY);
          in.any = true;
          mods();
          if (NowSeconds() - lastMoveTick > 0.007) { lastMoveTick = NowSeconds(); tick(); }   // draw now, not at the next timer tick
          return 0;
        }
        in.setMouse(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        in.any = true;
        mods();
        // 9.50: a drag follows the mouse at once (10.0: any drag, either button - steps drawn or erased in the grid too, which
        //   waited for the display's next tick)
        if ((in.down[0] || in.down[1]) && app->dragging() && GetCapture() == hw && NowSeconds() - lastMoveTick > 0.007) { lastMoveTick = NowSeconds(); tick(); }
        if (!tracking) {
          TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, hw, 0};
          TrackMouseEvent(&t);
          tracking = true;
        }
        return 0;
      case WM_MOUSELEAVE:
        tracking = false;
        if (!in.down[0] && !in.down[1]) { in.mx = in.my = -10000; in.any = true; }
        return 0;
      case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
      case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: {
        int b = (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) ? 0 : ((msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK) ? 1 : 2);
        in.setMouse(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        in.down[b] = true;
        in.pressed[b] = true;
        if (msg == WM_LBUTTONDBLCLK) in.dbl = true;
        in.any = true;
        mods();
        SetCapture(hw);
        SetFocus(hw);
        tick();   // respond right away
        return 0;
      }
      case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: {
        int b = msg == WM_LBUTTONUP ? 0 : (msg == WM_RBUTTONUP ? 1 : 2);
        if (rel) in.setMouse(relVX, relVY);
        else in.setMouse(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        in.down[b] = false;
        in.released[b] = true;
        in.any = true;
        if (!in.down[0] && !in.down[1] && !in.down[2]) ReleaseCapture();
        tick();
        return 0;
      }
      case WM_MOUSEWHEEL: {
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hw, &pt);
        in.setMouse(pt.x, pt.y);
        in.wheel += GET_WHEEL_DELTA_WPARAM(wp) / 120.f;
        in.any = true;
        mods();
        tick();
        return 0;
      }
      case 0x020E: {   // WM_MOUSEHWHEEL (9.50): a touchpad swiped sideways, a tilted wheel
        POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hw, &pt);
        in.setMouse(pt.x, pt.y);
        in.hwheel += GET_WHEEL_DELTA_WPARAM(wp) / 120.f;
        in.any = true;
        mods();
        tick();
        return TRUE;
      }
      // 10.37 (measured, at the Windows level): typing goes to a real text box (typeBox), so the host
      // sees a text field and leaves the keys alone; otherwise Heist asks for no keys (its own - the arrows, the extended
      // keys - are taken by KeyHook before the host sees them) and every key that reaches it goes on to the window it sits
      // in, after Heist has used it if it has a use for it
      case WM_GETDLGCODE: return app->typingNow() ? (DLGC_WANTALLKEYS | DLGC_WANTARROWS | DLGC_WANTCHARS) : 0;
      case WM_SYSKEYDOWN: case WM_SYSKEYUP: case WM_SYSCHAR:
        if (app->typingNow()) return DefWindowProcW(hw, msg, wp, lp);   // (Alt while typing: the system's - Alt+F4, menus)
        if (msg == WM_SYSCHAR) return 0;
        [[fallthrough]];
      case WM_KEYDOWN: case WM_KEYUP: {
        if (getenv("HEIST_KEYLOG")) { fprintf(stderr, "key msg %x vk %d typing=%d\n", msg, (int)wp, app->typingNow()); fflush(stderr); }
        const bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        const int k = VkToKey(wp), ck = CtrlKey(wp);
        const int route = app->keyRoute(ck ? ck : k);
        if (route != App::KEYS_HEIST) {
          HWND t = keyTarget();
          if (t) PostMessageW(t, msg, wp, lp);
          if (down && route == App::KEYS_BOTH) { fwdKey = ck ? ck : k; fwdT = NowSeconds(); }
        }
        // (a host that called the key callback first and Heist used the key there: not again - 10.37)
        const bool done = down && (ck || k) && hostActT > 0 && NowSeconds() - hostActT < 0.3 && app->hostActedKey == (ck ? ck : k);
        if (done) { hostActT = 0; app->hostActedKey = 0; }
        if (route != App::KEYS_HOST && down && (ck || k) && !done) { mods(); in.key(ck ? ck : k); in.any = true; tick(); }
        return 0;
      }
      case WM_CHAR:
        if (!app->typingNow()) return 0;   // (the host makes its own characters from the key passed on)
        if (wp >= 32 && wp < 127) { in.type((char)wp); tick(); }
        return 0;
      case WM_DROPFILES: {
        HDROP d = (HDROP)wp;
        dropFiles(d, nullptr);
        DragFinish(d);
        (void)in;
        return 0;
      }
    }
    return DefWindowProcW(hw, msg, wp, lp);
  }
};

Editor* CreateEditor(Plugin* p) { return new WinEditor(p); }
HRESULT STDMETHODCALLTYPE HeistDrop::DragEnter(IDataObject* d, DWORD, POINTL pt, DWORD* eff) {
  ok = HasFiles(d) && ed && !ed->draggingOut;   // 9.21: not our own .mid coming back
  if (ok && ed) { ed->app->in.osDragCount = FileCount(d); ed->app->in.osDragPath = FirstFile(d); }
  *eff = ok ? DROPEFFECT_COPY : DROPEFFECT_NONE;
  if (ok && ed && ed->hwnd) ed->dragAt(pt, true);
  return S_OK;
}
HRESULT STDMETHODCALLTYPE HeistDrop::DragOver(DWORD, POINTL pt, DWORD* eff) {
  *eff = ok ? DROPEFFECT_COPY : DROPEFFECT_NONE;
  if (ok && ed && ed->hwnd) ed->dragAt(pt, true);
  return S_OK;
}
HRESULT STDMETHODCALLTYPE HeistDrop::DragLeave() {
  if (ok && ed && ed->hwnd) { ed->app->in.osDrag = false; ed->app->in.mx = ed->app->in.my = -10000; ed->app->in.any = true; ed->tick(); }
  ok = false;
  return S_OK;
}
HRESULT STDMETHODCALLTYPE HeistDrop::Drop(IDataObject* d, DWORD, POINTL pt, DWORD* eff) {
  *eff = DROPEFFECT_NONE;
  if (!ed || !ed->hwnd || !HasFiles(d) || ed->draggingOut) return S_OK;
  FORMATETC f = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
  STGMEDIUM m;
  memset(&m, 0, sizeof m);
  if (d->GetData(&f, &m) == S_OK) {
    HDROP h = (HDROP)GlobalLock(m.hGlobal);
    if (h) { ed->dropFiles(h, &pt); GlobalUnlock(m.hGlobal); *eff = DROPEFFECT_COPY; }
    ReleaseStgMedium(&m);
  }
  ok = false;
  return S_OK;
}

// ---------------------------------------------------------------- 10.62: text in the system's Tahoma (gui.h, DrawSysFaces)
// As designed draws its own: Direct2D text in Tahoma with grey (not coloured) edges. The libraries are loaded by name
// (Windows 7 and up have them); any failure leaves the bundled faces in use.
#include <d2d1.h>
#include <dwrite.h>
static const GUID kIID_D2DFactory = {0x06152247, 0x6f50, 0x465a, {0x92, 0x45, 0x11, 0x8b, 0xfd, 0x3b, 0x60, 0x07}};
static const GUID kIID_DWFactory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};
template <class T> static void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

bool DrawSysFaces(const float* px, const bool* bold, const int* asc, int nFaces, int nGlyphs, const unsigned* cps,
                  SysGlyph* out, u8** sheetOut, int* sheetW) {
  typedef HRESULT(WINAPI * PD2D)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
  typedef HRESULT(WINAPI * PDW)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);
  // under Wine (Linux, through a bridge) its Direct2D text is unhinted and pale - the bundled faces look better there
  // (HEIST_SYSTEXT=1 in the environment uses it anyway, for testing)
  HMODULE nt = GetModuleHandleA("ntdll.dll");
  const char* force = getenv("HEIST_SYSTEXT");
  if (nt && GetProcAddress(nt, "wine_get_version") && !(force && force[0] == '1')) return false;
  // (from Windows' own folder only - never a same-named file next to the host)
  char sys[MAX_PATH], pd[MAX_PATH + 16], pw[MAX_PATH + 16];
  UINT sl = GetSystemDirectoryA(sys, MAX_PATH);
  if (!sl || sl >= MAX_PATH) return false;
  snprintf(pd, sizeof(pd), "%s\\d2d1.dll", sys); snprintf(pw, sizeof(pw), "%s\\dwrite.dll", sys);
  static HMODULE hd = nullptr, hw = nullptr;   // (loaded once, kept: the faces of another UI size come from them too)
  if (!hd) hd = LoadLibraryA(pd);
  if (!hw) hw = LoadLibraryA(pw);
  if (!hd || !hw) return false;
  PD2D mkD2D = (PD2D)(void*)GetProcAddress(hd, "D2D1CreateFactory");
  PDW mkDW = (PDW)(void*)GetProcAddress(hw, "DWriteCreateFactory");
  if (!mkD2D || !mkDW) return false;
  ID2D1Factory* d2d = nullptr; IDWriteFactory* dw = nullptr; IDWriteFontCollection* col = nullptr;
  IDWriteFontFamily* fam = nullptr; IDWriteRenderingParams* defRp = nullptr; IDWriteRenderingParams* gdiRp = nullptr; bool advMiss = false;
  bool ok = false;
  const int SW = 1024;
  u8* sheet = nullptr; int sheetH = 0, sx = 0, sy = 0, rowH = 0;
  do {
    if (FAILED(mkD2D(D2D1_FACTORY_TYPE_SINGLE_THREADED, kIID_D2DFactory, nullptr, (void**)&d2d))) break;
    if (FAILED(mkDW(DWRITE_FACTORY_TYPE_SHARED, kIID_DWFactory, (IUnknown**)&dw))) break;
    if (FAILED(dw->GetSystemFontCollection(&col, FALSE))) break;
    // 11.12: the glyphs drawn as classic Windows text draws them - each one fitted to the pixel grid by the font's own
    // hinting (GDI classic), grey edges, the system's gamma and contrast - instead of the soft "natural" outlines: small
    // text was blurry next to classic-drawn plug-ins at 110 / 120 / 135 % (a size between whole pixels made it worse)
    // 11.14 (as designed, measured on Windows at 100 %): the edges blend straight from the text colour to the panel in
    // even steps - gamma 1, no contrast boost. The system's gamma and contrast pushed the edge pixels darker: heavier,
    // bolder-looking letters than the design's
    if (SUCCEEDED(dw->CreateRenderingParams(&defRp)) && defRp)
      dw->CreateCustomRenderingParams(1.f, 0.f, 0.f, DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_GDI_CLASSIC, &gdiRp);
    UINT32 idx = 0; BOOL exists = FALSE;
    if (FAILED(col->FindFamilyName(L"Tahoma", &idx, &exists)) || !exists) break;
    if (FAILED(col->GetFontFamily(idx, &fam))) break;
    bool faceOk = true;
    for (int f = 0; f < nFaces && faceOk; f++) {
      faceOk = false;
      const DWRITE_FONT_WEIGHT wt = bold[f] ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
      IDWriteFont* font = nullptr; IDWriteTextFormat* tf = nullptr; ID2D1DCRenderTarget* rt = nullptr;
      ID2D1SolidColorBrush* br = nullptr; HDC dc = nullptr; HBITMAP bmp = nullptr; HGDIOBJ old = nullptr;
      do {
        if (FAILED(fam->GetFirstMatchingFont(wt, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font))) break;
        DWRITE_FONT_METRICS fm; font->GetMetrics(&fm);
        if (!fm.designUnitsPerEm) break;
        const float fpx = gdiRp ? floorf(px[f] + 0.5f) : px[f];   // (11.12: whole pixels - where the hinting is made for)
        const int base = (int)floorf(fm.ascent * fpx / fm.designUnitsPerEm + 0.5f);   // (the line's baseline, snapped)
        if (FAILED(dw->CreateTextFormat(L"Tahoma", nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fpx,
                                        L"en-us", &tf))) break;
        tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        const int cell = (int)ceilf(fpx * 2.2f) + 8, m = cell / 4, cols = 16, rows = (nGlyphs + cols - 1) / cols;
        const int W = cols * cell, H = rows * cell;
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        dc = CreateCompatibleDC(nullptr);
        if (!dc) break;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp || !bits) break;
        old = SelectObject(dc, bmp);
        D2D1_RENDER_TARGET_PROPERTIES rp = {};
        rp.type = D2D1_RENDER_TARGET_TYPE_DEFAULT;
        rp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM; rp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
        rp.dpiX = rp.dpiY = 96.f;   // (a DIP is a pixel: the sizes are pixel sizes, as designed)
        rp.usage = D2D1_RENDER_TARGET_USAGE_NONE; rp.minLevel = D2D1_FEATURE_LEVEL_DEFAULT;
        if (FAILED(d2d->CreateDCRenderTarget(&rp, &rt))) break;
        RECT rc = {0, 0, W, H};
        if (FAILED(rt->BindDC(dc, &rc))) break;
        rt->BeginDraw();
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        if (gdiRp) rt->SetTextRenderingParams(gdiRp);
        D2D1_COLOR_F black = {0, 0, 0, 1}, white = {1, 1, 1, 1};
        rt->Clear(&black);
        if (FAILED(rt->CreateSolidColorBrush(&white, nullptr, &br))) { rt->EndDraw(nullptr, nullptr); break; }
        for (int i = 0; i < nGlyphs; i++) {
          if (cps[i] == 32 || cps[i] == 160) continue;
          const float cx = (float)(i % cols * cell + m), cy = (float)(i / cols * cell + m);
          WCHAR ch = (WCHAR)cps[i];
          D2D1_RECT_F lr = {cx, cy, cx + cell - m, cy + cell - m};
          rt->DrawText(&ch, 1, tf, &lr, br, D2D1_DRAW_TEXT_OPTIONS_NONE, gdiRp ? DWRITE_MEASURING_MODE_GDI_CLASSIC : DWRITE_MEASURING_MODE_NATURAL);
        }
        if (FAILED(rt->EndDraw(nullptr, nullptr))) break;
        GdiFlush();
        // each glyph's pixels into the sheet (8-bit coverage: the green channel - grey edges, so all three are equal)
        const u8* p32 = (const u8*)bits;
        bool full = false;   // (out of memory, or a glyph wider than the sheet: this face - and so all - fails)
        for (int i = 0; i < nGlyphs && !full; i++) {
          SysGlyph& g = out[f * nGlyphs + i];
          g = SysGlyph{0, 0, 0, 0, 0, 0};
          const int x0 = i % cols * cell, y0 = i / cols * cell;
          int bx0 = cell, by0 = cell, bx1 = -1, by1 = -1;
          for (int yy = 0; yy < cell; yy++)
            for (int xx = 0; xx < cell; xx++)
              if (p32[((y0 + yy) * W + x0 + xx) * 4 + 1]) {
                if (xx < bx0) bx0 = xx;
                if (xx > bx1) bx1 = xx;
                if (yy < by0) by0 = yy;
                if (yy > by1) by1 = yy;
              }
          if (bx1 < 0) continue;
          const int gw = bx1 - bx0 + 1, gh = by1 - by0 + 1;
          if (gw >= SW) { full = true; break; }
          if (sx + gw + 1 > SW) { sx = 0; sy += rowH + 1; rowH = 0; }
          if (sy + gh > sheetH) {
            int nh = Max(sheetH * 2, sy + gh + 256);
            u8* ns = (u8*)realloc(sheet, (size_t)SW * nh);
            if (!ns) { full = true; break; }
            memset(ns + (size_t)SW * sheetH, 0, (size_t)SW * (nh - sheetH));
            sheet = ns; sheetH = nh;
          }
          for (int yy = 0; yy < gh; yy++)
            for (int xx = 0; xx < gw; xx++) sheet[(size_t)(sy + yy) * SW + sx + xx] = p32[((y0 + by0 + yy) * W + x0 + bx0 + xx) * 4 + 1];
          g.x = (short)sx; g.y = (short)sy; g.w = (short)gw; g.h = (short)gh;
          g.ox = (short)(bx0 - m); g.oy = (short)(by0 - (m + base) + asc[f]);
          sx += gw + 1; rowH = Max(rowH, gh);
        }
        faceOk = !full;
        if (faceOk && gdiRp) {   // 11.12: the hinted face's own advances (whole pixels, as classic Windows text spaces them)
          IDWriteFontFace* ff = nullptr;
          if (SUCCEEDED(font->CreateFontFace(&ff)) && ff) {
            for (int i = 0; i < nGlyphs; i++) {
              UINT32 cp = cps[i]; UINT16 gidx = 0; DWRITE_GLYPH_METRICS gm = {};
              if (SUCCEEDED(ff->GetGlyphIndices(&cp, 1, &gidx)) &&
                  SUCCEEDED(ff->GetGdiCompatibleGlyphMetrics(fpx, 1.f, nullptr, FALSE, &gidx, 1, &gm, FALSE)))
                out[f * nGlyphs + i].adv = floorf(gm.advanceWidth * fpx / fm.designUnitsPerEm + 0.5f);
              else advMiss = true;
            }
            ff->Release();
          } else advMiss = true;
        }
      } while (false);
      SafeRelease(br); SafeRelease(rt); SafeRelease(tf); SafeRelease(font);
      if (old) SelectObject(dc, old);
      if (bmp) DeleteObject(bmp);
      if (dc) DeleteDC(dc);
    }
    if (!faceOk) break;
    if (advMiss)   // 11.12: one face or glyph without hinted advances -> every face keeps the bundled ones, so spacing matches
      for (int i = 0; i < nFaces * nGlyphs; i++) out[i].adv = 0;
    // a sanity check: every face's "H" has pixels
    ok = true;
    for (int i = 0; i < nGlyphs; i++)
      if (cps[i] == 'H')
        for (int f = 0; f < nFaces; f++) ok = ok && out[f * nGlyphs + i].w > 0;
  } while (false);
  SafeRelease(gdiRp); SafeRelease(defRp); SafeRelease(fam); SafeRelease(col); SafeRelease(dw); SafeRelease(d2d);
  if (!ok) { free(sheet); return false; }
  *sheetOut = sheet; *sheetW = SW;
  return true;
}
#endif

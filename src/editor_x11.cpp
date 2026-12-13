// Linux editor window: X11 child of the host's window; events handled in effEditIdle (and a fallback timer thread).
#ifndef _WIN32
#include "app.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/Xatom.h>
#include <pthread.h>
#include <dlfcn.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>

// the desktop's file picker (zenity or kdialog), when one is installed
static int gPicker = -1;   // -1 unknown, 0 none, 1 zenity, 2 kdialog
static int Picker() {
  if (gPicker < 0) {
    gPicker = !system("command -v zenity >/dev/null 2>&1") ? 1 : !system("command -v kdialog >/dev/null 2>&1") ? 2 : 0;
  }
  return gPicker;
}
static Str ShQuote(const char* s) {
  Str o("'");
  for (const char* c = s; *c; c++) {
    if (*c == '\'') o += "'\\''";
    else { char b[2] = {*c, 0}; o += b; }
  }
  o += "'";
  return o;
}
static bool PickFile(bool save, const char* what, const char* ext, const char* dir, const char* defName, Str* out) {
  int k = Picker();
  if (!k) return false;
  Str start(dir && dir[0] ? dir : getenv("HOME") ? getenv("HOME") : "/");
  if (start.len && start.c()[start.len - 1] != '/') start += "/";
  if (save && defName && defName[0]) { start += defName; if (ext && ext[0] && !strchr(ext, ' ')) { start += "."; start += ext; } }
  Str pat;   // "*.wav *.aif"
  for (const char* e = ext; e && *e;) {
    const char* sp = strchr(e, ' ');
    int n = sp ? (int)(sp - e) : (int)strlen(e);
    Str one;
    one.set(e, n);
    if (pat.len) pat += " ";
    pat += "*.";
    pat += one.c();
    Str up(one.c());   // 10.16: and in capitals (the picker's filters tell the case apart; there is no All files to fall back on)
    for (int i = 0; i < up.len; i++) if (up.s[i] >= 'a' && up.s[i] <= 'z') up.s[i] -= 32;
    if (strcmp(up.c(), one.c())) { pat += " *."; pat += up.c(); }
    e = sp ? sp + 1 : e + n;
  }
  Str cmd;
  const char* bar = what ? strchr(what, '|') : nullptr;   // 10.16: "title|type"
  Str title, typ(what ? what : "");
  if (bar) { title.set(what, (int)(bar - what)); typ = bar + 1; what = typ.c(); }
  else title = Str::fmt("%s %s", save ? "Save" : "Open", what).c();
  if (k == 1) {
    cmd = "zenity --file-selection --title=";
    cmd += ShQuote(title.c()).c();
    if (save) cmd += " --save --confirm-overwrite";
    cmd += " --filename=";
    cmd += ShQuote(start.c()).c();
    cmd += " --file-filter=";
    cmd += ShQuote(Str::fmt("%s | %s", what, pat.c()).c()).c();
    if (!bar) cmd += " --file-filter='All files | *'";
  } else {
    cmd = save ? "kdialog --getsavefilename " : "kdialog --getopenfilename ";
    cmd += ShQuote(start.c()).c();
    cmd += " ";
    cmd += ShQuote(Str::fmt("%s|%s", pat.c(), what).c()).c();
    cmd += " --title ";
    cmd += ShQuote(title.c()).c();
  }
  cmd += " 2>/dev/null";
  FILE* f = popen(cmd.c(), "r");
  if (!f) return false;
  char line[4096] = {0};
  bool got = fgets(line, sizeof line, f) != nullptr;
  pclose(f);
  if (!got) return false;
  size_t n = strlen(line);
  while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
  if (!n) return false;
  Str path(line);
  if (save && ext && ext[0] && !strchr(ext, ' ')) {   // add the extension when it was left off
    Str dot(".");
    dot += ext;
    if (path.len < dot.len || strcasecmp(path.c() + path.len - dot.len, dot.c())) path += dot.c();
  }
  *out = path;
  return true;
}
static bool PickFileHook(void*, bool save, const char* what, const char* ext, const char* dir, const char* defName, Str* out) {
  return PickFile(save, what, ext, dir, defName, out);
}
// 10.19: a Yes / No question in the desktop's message box (zenity or kdialog, as the file pickers)
static bool AskYesNoHook(void*, const char* title, const char* text) {
  int k = Picker();
  Str cmd(k == 1 ? "zenity --question --title=" : "kdialog --yesno ");
  if (k == 1) { cmd += ShQuote(title).c(); cmd += " --text="; cmd += ShQuote(text).c(); }
  else { cmd += ShQuote(text).c(); cmd += " --title "; cmd += ShQuote(title).c(); }
  cmd += " 2>/dev/null && echo yes";   // (read from its output: a host ignoring child exits makes system report -1)
  FILE* f = popen(cmd.c(), "r");
  if (!f) return false;
  char line[16] = {0};
  bool got = fgets(line, sizeof line, f) != nullptr;
  pclose(f);
  return got && !strncmp(line, "yes", 3);
}
// 10.56: "Confirm" with OK / Cancel (as the Windows box)
static bool AskOkCancelHook(void*, const char* title, const char* text) {
  int k = Picker();
  Str cmd(k == 1 ? "zenity --question --ok-label=OK --cancel-label=Cancel --title=" : "kdialog --yes-label OK --no-label Cancel --yesno ");
  if (k == 1) { cmd += ShQuote(title).c(); cmd += " --text="; cmd += ShQuote(text).c(); }
  else { cmd += ShQuote(text).c(); cmd += " --title "; cmd += ShQuote(title).c(); }
  cmd += " 2>/dev/null && echo yes";
  FILE* f = popen(cmd.c(), "r");
  if (!f) return false;
  char line[16] = {0};
  bool got = fgets(line, sizeof line, f) != nullptr;
  pclose(f);
  return got && !strncmp(line, "yes", 3);
}
// 9.25: Reveal in file manager - the sample's folder in the desktop's file window
static bool RevealHook(void*, const char* path) {
  Str dir = ParentFolder(path);
  if (dir.empty()) return false;
  Str cmd("xdg-open ");
  cmd += ShQuote(dir.c()).c();
  cmd += " >/dev/null 2>&1 &";
  return system(cmd.c()) == 0;
}
// 9.27: a folder (Documents path, Find missing files > Auto Find)
static bool PickFolderHook(void*, const char* title, const char* start, Str* out) {
  int k = Picker();
  if (!k) return false;
  Str st(start && start[0] ? start : getenv("HOME") ? getenv("HOME") : "/");
  if (st.len && st.c()[st.len - 1] != '/') st += "/";
  Str cmd;
  if (k == 1) {
    cmd = "zenity --file-selection --directory --title=";
    cmd += ShQuote(title).c();
    cmd += " --filename=";
    cmd += ShQuote(st.c()).c();
  } else {
    cmd = "kdialog --getexistingdirectory ";
    cmd += ShQuote(st.c()).c();
    cmd += " --title ";
    cmd += ShQuote(title).c();
  }
  cmd += " 2>/dev/null";
  FILE* f = popen(cmd.c(), "r");
  if (!f) return false;
  char line[4096] = {0};
  bool got = fgets(line, sizeof line, f) != nullptr;
  pclose(f);
  if (!got) return false;
  size_t n = strlen(line);
  while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
  if (!n) return false;
  *out = line;
  return true;
}
static bool PickAudioHook(void*, Str* out) { return PickFile(false, "Audio files", "wav aif aiff aifc rx2 rex rcy WAV AIF AIFF RX2 REX RCY", "", "", out); }

// X errors while touching the host's windows (it may have destroyed them already) must not end the host
static int gXErr = 0;
static int IgnoreXError(Display*, XErrorEvent*) { gXErr = 1; return 0; }

static int HexVal(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

struct X11Editor : Editor {
  Plugin* p;
  App* app = nullptr;
  Display* dpy = nullptr;
  Window win = 0;
  Colormap cmap = 0;   // 9.84: our own, so the window can sit in a host window of another visual
  GC gc = nullptr;
  XImage* img = nullptr;
  double lastClick = 0;
  int lastClickX = 0, lastClickY = 0;
  double lastIdle = 0;
  pthread_t thread;
  bool threadRunning = false;
  int quit = 0;   // (10.45: an atomic flag - the window's own thread reads it)
  pthread_mutex_t lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;   // (10.45: recursive - a host call back into Heist during a held load)
  // XDND (files dragged in from a file manager or a DAW)
  Atom aAware = 0, aEnter, aPosition, aStatus, aDrop, aFinished, aLeave, aSelection, aCopy, aUriList, aProp, aPeek;
  Window dndSrc = 0, dndTarget = 0;
  int dndX = 0, dndY = 0;
  // most file managers (GTK, Qt) send drags to the top-level window; a floating plug-in window's top level points them
  // at us with XdndProxy (a host's FX window would otherwise take the drop itself)
  Atom aProxy = 0;
  int peeksPending = 0;   // 10.42: refused reads are answered with no property: the peeks' come first (the drag goes on)
  Window proxyTop = 0;
  bool proxyHadOld = false;
  Window proxyOld = 0;
  double proxyCheck = 0;
  Window hostTop = 0;   // the host's main window (keys Heist doesn't use go there)
  void setupProxy() {
    int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
    gXErr = 0;
    Window w = win, root = 0, parent = 0, *kids = nullptr;
    unsigned nk = 0;
    Window top = win;
    for (int guard = 0; guard < 32; guard++) {
      if (!XQueryTree(dpy, w, &root, &parent, &kids, &nk)) break;
      if (kids) XFree(kids);
      if (!parent || parent == root) { top = w; break; }
      w = parent;
    }
    XWindowAttributes a;
    bool small = top != win && XGetWindowAttributes(dpy, top, &a) && a.width <= this->w + 400 && a.height <= this->h + 400;
    if (small && top != proxyTop) {
      removeProxy();
      Atom type; int fmt; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
      proxyHadOld = false;
      if (XGetWindowProperty(dpy, top, aProxy, 0, 1, False, XA_WINDOW, &type, &fmt, &n, &after, &data) == Success && data) {
        if (n == 1) { proxyHadOld = true; proxyOld = *(Window*)data; }
        XFree(data);
      }
      XChangeProperty(dpy, top, aProxy, XA_WINDOW, 32, PropModeReplace, (unsigned char*)&win, 1);
      XChangeProperty(dpy, win, aProxy, XA_WINDOW, 32, PropModeReplace, (unsigned char*)&win, 1);
      proxyTop = top;
    }
    XSync(dpy, False);
    if (gXErr) proxyTop = 0;
    XSetErrorHandler(old);
  }
  void removeProxy() {
    if (!proxyTop) return;
    int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
    if (proxyHadOld) XChangeProperty(dpy, proxyTop, aProxy, XA_WINDOW, 32, PropModeReplace, (unsigned char*)&proxyOld, 1);
    else XDeleteProperty(dpy, proxyTop, aProxy);
    XSync(dpy, False);
    XSetErrorHandler(old);
    proxyTop = 0;
  }

  explicit X11Editor(Plugin* pl) : p(pl) { App::SavedSize(&w, &h); }
  ~X11Editor() override { close(); delete app; }

  bool open(void* parent) override {
    if (win) close();
    if (!app) {
      app = new App(p);
      if (Picker()) { app->fileDialog = PickFileHook; app->openFileDialog = PickAudioHook; app->folderDialog = PickFolderHook; app->askYesNo = AskYesNoHook; app->askOkCancel = AskOkCancelHook; }
      app->hostSpace = HostSpaceHook;
      app->escHeld = EscHeldHook;   // 10.75
      app->dropKeys = DropKeysHook;
      app->revealFile = RevealHook;
      app->clipSet = ClipSetHook;
      app->presentNow = PresentNowHook;   // 10.56
    }
    app->platform = this;
    w = app->cv.w; h = app->cv.h;
    dpy = XOpenDisplay(nullptr);
    if (!dpy) return false;
    int scr = DefaultScreen(dpy);
    Window par = parent ? (Window)(uintptr_t)parent : RootWindow(dpy, scr);
    XSetWindowAttributes a;
    memset(&a, 0, sizeof(a));
    a.background_pixel = 0x141414;
    a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask | KeyReleaseMask | LeaveWindowMask |
                   EnterWindowMask | StructureNotifyMask;
    Visual* vis = DefaultVisual(dpy, scr);
    int depth = DefaultDepth(dpy, scr);
    // 9.84: a colormap and border of our own - a host window of another visual otherwise refuses the window (BadMatch:
    //   the colormap can't be copied from a parent of another visual) and nothing showed at all. Made under our own error
    //   handler and checked: a window the server refuses is reported to the host (no editor) instead of its errors
    //   reaching the host's handler (Xlib's default one ends the program)
    {
      gXErr = 0;
      int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
      cmap = XCreateColormap(dpy, par, vis, AllocNone);
      a.colormap = cmap;
      a.border_pixel = 0;
      a.bit_gravity = NorthWestGravity;   // 10.44: a resize keeps the picture (by default X throws it away: the window blank till redrawn)
      win = XCreateWindow(dpy, par, 0, 0, w, h, 0, depth, InputOutput, vis, CWBackPixel | CWBorderPixel | CWColormap | CWEventMask | CWBitGravity, &a);
      xwW = w; xwH = h;   // 10.44: (the size it really has)
      XSync(dpy, False);
      const bool bad = gXErr != 0 || !win;
      if (bad) {
        fprintf(stderr, "Heist: the host's window refused the editor window\n");
        if (win) XDestroyWindow(dpy, win);
        if (cmap) XFreeColormap(dpy, cmap);
        XSync(dpy, False);
        win = 0;
        cmap = 0;
      }
      XSetErrorHandler(old);
      if (bad) {
        XCloseDisplay(dpy);
        dpy = nullptr;
        return false;
      }
    }
    XStoreName(dpy, win, "Heist");
    sizeHints();
    aAware = XInternAtom(dpy, "XdndAware", False);
    aEnter = XInternAtom(dpy, "XdndEnter", False);
    aPosition = XInternAtom(dpy, "XdndPosition", False);
    aStatus = XInternAtom(dpy, "XdndStatus", False);
    aDrop = XInternAtom(dpy, "XdndDrop", False);
    aFinished = XInternAtom(dpy, "XdndFinished", False);
    aLeave = XInternAtom(dpy, "XdndLeave", False);
    aSelection = XInternAtom(dpy, "XdndSelection", False);
    aCopy = XInternAtom(dpy, "XdndActionCopy", False);
    aUriList = XInternAtom(dpy, "text/uri-list", False);
    aProp = XInternAtom(dpy, "HEIST_DROP", False);
    aPeek = XInternAtom(dpy, "HEIST_PEEK", False);
    aProxy = XInternAtom(dpy, "XdndProxy", False);
    {
      Atom ver = 5;
      XChangeProperty(dpy, win, aAware, XA_ATOM, 32, PropModeReplace, (unsigned char*)&ver, 1);
    }
    XMapWindow(dpy, win);
    gc = XCreateGC(dpy, win, 0, nullptr);
    app->maxW = DisplayWidth(dpy, scr) - 16;   // the grip can go up to the screen's size
    app->maxH = DisplayHeight(dpy, scr) - 60;
    findHost();
    memset(app->cv.prev, 0xFF, (size_t)app->cv.w * app->cv.h * 4);
    img = XCreateImage(dpy, vis, depth, ZPixmap, 0, (char*)app->cv.px, w, h, 32, 0);
    XFlush(dpy);
    app->firstFrame = true;
    parW0 = parH0 = 0;   // (9.84: a new parent - its size is learnt afresh, after the host has built it)
    parQuietUntil = NowSeconds() + 1.0;
    lastIdle = NowSeconds();
    // Some hosts never call effEditIdle; a light thread keeps the window alive then.
    AtomicStore(&quit, 0);
    threadRunning = pthread_create(&thread, nullptr, ThreadMain, this) == 0;
    return true;
  }

  static void* ThreadMain(void* arg) {
    X11Editor* ed = (X11Editor*)arg;
    while (!AtomicLoad(&ed->quit)) {
      usleep(16000);
      if (NowSeconds() - ed->lastIdle > 0.1) {   // host isn't calling idle: do it here
        if (pthread_mutex_trylock(&ed->lock) == 0) {   // 10.45: busy (a host load holds it): this round is skipped
          if (!AtomicLoad(&ed->quit)) ed->pump();
          pthread_mutex_unlock(&ed->lock);
        }
      }
    }
    return nullptr;
  }

  void close() override {
    if (threadRunning) {
      AtomicStore(&quit, 1);
      pthread_join(thread, nullptr);
      threadRunning = false;
    }
    if (!dpy) return;
    if (img) {
      img->data = nullptr;   // the canvas owns the pixels
      XDestroyImage(img);
      img = nullptr;
    }
    if (gc) XFreeGC(dpy, gc);
    gc = nullptr;
    removeProxy();
    if (win) XDestroyWindow(dpy, win);
    win = 0;
    if (cmap) XFreeColormap(dpy, cmap);
    cmap = 0;
    for (int i = 0; i < CURSOR_COUNT; i++) if (cursors[i]) { XFreeCursor(dpy, cursors[i]); cursors[i] = 0; }   // (9.83: all of them)
    shownCursor = -1;
    XCloseDisplay(dpy);
    dpy = nullptr;
  }
  bool isOpen() override { return win != 0; }
  void hold(bool on) override { if (on) pthread_mutex_lock(&lock); else pthread_mutex_unlock(&lock); }   // 10.45

  void idle() override {
    lastIdle = NowSeconds();
    pthread_mutex_lock(&lock);
    pump();
    pthread_mutex_unlock(&lock);
  }
  // 9.42: keys the host passes on (hosts that keep the keyboard): the text field, menu or dialog that has it takes them
  bool key(int ch, int vkey, int mods, bool down) override {
    if (!app || !win) return false;
    pthread_mutex_lock(&lock);
    if (fwdUsed && App::KeyOfVst(ch, vkey) == fwdUsed && NowSeconds() - fwdT < 0.5) {   // 10.37: passed on and used here: done
      if (!down) fwdUsed = 0;
      pthread_mutex_unlock(&lock);
      return false;
    }
    app->hostActedKey = 0;
    bool used = app->hostKey(ch, vkey, mods, down);
    if (app->hostActedKey) hostActT = NowSeconds();
    if (used) {
      app->in.any = true;
      pump();
    }
    pthread_mutex_unlock(&lock);
    return used;
  }

  static int MapKey(KeySym ks) {
    switch (ks) {
      case XK_Up: return KEY_UP;
      case XK_Down: return KEY_DOWN;
      case XK_Left: return KEY_LEFT;
      case XK_Right: return KEY_RIGHT;
      case XK_Return: case XK_KP_Enter: return KEY_ENTER;
      case XK_Escape: return KEY_ESC;
      case XK_BackSpace: return KEY_BACKSPACE;
      case XK_Delete: return KEY_DELETE;
      case XK_Page_Up: return KEY_PGUP;
      case XK_Page_Down: return KEY_PGDN;
      case XK_space: return KEY_SPACE;
      case XK_Home: return KEY_HOME;
      case XK_End: return KEY_END;
    }
    return 0;
  }

  void pump() {
    if (!dpy || !win) return;
    Input& in = app->in;
    if (NowSeconds() - proxyCheck > 1.5) { proxyCheck = NowSeconds(); setupProxy(); }   // hosts may re-parent the window
    bool expose = false;
    while (XPending(dpy)) {
      XEvent ev;
      XNextEvent(dpy, &ev);
      // drag and drop messages come addressed to the top level when we are its XdndProxy
      if (ev.xany.window != win && ev.type != ClientMessage && ev.type != SelectionNotify) continue;
      switch (ev.type) {
        case Expose: expose = true; break;
        case ConfigureNotify: break;
        case ClientMessage:
          if (outDrag && ev.xclient.message_type == aStatus) { outAccept = ev.xclient.data.l[1] & 1; break; }
          if (outDrag && ev.xclient.message_type == aFinished) { outEnd(); break; }
          dndMessage(ev.xclient);
          break;
        case SelectionRequest: outSelection(ev.xselectionrequest); break;
        case SelectionNotify:
          if (ev.xselection.property == aPeek) dndPeek();
          else if (ev.xselection.property == aProp) dndData();
          else if (peeksPending > 0) peeksPending--;   // 10.42: the source has no file list yet (some give it only on the drop) - the drag goes on
          else if (dndSrc) dndFinish(false);
          break;
        case MotionNotify:
          if (outDrag && !outDropped) outMotion(ev.xmotion.x_root, ev.xmotion.y_root, ev.xmotion.time);
          if (rel) {   // 9.50: a knob being dragged: add the movement, put the pointer back where the drag began
            if (ev.xmotion.x != relX || ev.xmotion.y != relY) {
              relVX += ev.xmotion.x - relX; relVY += ev.xmotion.y - relY;
              XWarpPointer(dpy, None, win, 0, 0, 0, 0, relX, relY);
            }
            in.setMouse(relVX, relVY);
          } else
          in.setMouse(ev.xmotion.x, ev.xmotion.y);
          in.shift = ev.xmotion.state & ShiftMask;
          in.ctrl = ev.xmotion.state & ControlMask;
          in.alt = ev.xmotion.state & Mod1Mask;   // 9.24: ALT can join a drag (fades, copies, no snapping)
          in.any = true;
          if (!outDrag) {   // 9.81 (check): a release the window never got: the move says no button is down - let go now
            static const unsigned kMask[3] = {Button1Mask, Button3Mask, Button2Mask};
            for (int b = 0; b < 3; b++)
              if (in.down[b] && !(ev.xmotion.state & kMask[b])) { in.down[b] = false; in.released[b] = true; }
          }
          break;
        case LeaveNotify:
          if (!in.down[0] && !in.down[1]) { in.mx = in.my = -10000; in.any = true; }
          break;
        case ButtonPress: {
          in.setMouse(ev.xbutton.x, ev.xbutton.y);
          in.shift = ev.xbutton.state & ShiftMask;
          in.ctrl = ev.xbutton.state & ControlMask;
          in.alt = ev.xbutton.state & Mod1Mask;
          int b = ev.xbutton.button;
          if (b == 4 || b == 5) { in.wheel += b == 4 ? 1.f : -1.f; in.any = true; break; }
          if (b == 6 || b == 7) { in.hwheel += b == 7 ? 1.f : -1.f; in.any = true; break; }   // 9.50: sideways scrolling
          int idx = b == 1 ? 0 : (b == 3 ? 1 : 2);
          in.down[idx] = true;
          in.pressed[idx] = true;
          if (idx == 0) {
            double t = NowSeconds();
            if (t - lastClick < 0.35 && abs(in.mx - lastClickX) < 4 && abs(in.my - lastClickY) < 4) { in.dbl = true; lastClick = 0; }
            else lastClick = t;
            lastClickX = in.mx;
            lastClickY = in.my;
          }
          in.any = true;
          XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
          // handle the press before a quick release in the same batch can undo it
          frameAndBlit(false);
          break;
        }
        case ButtonRelease: {
          int b = ev.xbutton.button;
          if (b == 4 || b == 5) break;
          if (b == 1 && outDrag && !outDropped) outRelease(ev.xbutton.time);
          int idx = b == 1 ? 0 : (b == 3 ? 1 : 2);
          if (rel) in.setMouse(relVX, relVY);
          else in.setMouse(ev.xbutton.x, ev.xbutton.y);
          in.down[idx] = false;
          in.released[idx] = true;
          in.any = true;
          frameAndBlit(false);
          break;
        }
        case KeyPress: {
          KeySym ks = XLookupKeysym(&ev.xkey, 0);
          if (getenv("HEIST_KEYLOG")) { fprintf(stderr, "KeyPress ks=%lx typing=%d route=%d\n", (unsigned long)ks, app->typingNow(), app->keyRoute(MapKey(ks))); fflush(stderr); }
          // 10.37 (measured): typing in a box - every key is Heist's. Otherwise Heist keeps the arrows
          // (Respond to keyboard controls) and Space / Return / Delete (extended); every other key goes on to the host,
          // after Heist has used it if it has a use for it
          int route;
          {
            bool ctrl = ev.xkey.state & ControlMask, alt = ev.xkey.state & Mod1Mask;
            int ck = ctrl && !alt ? (ks == XK_a ? KEY_SELALL : ks == XK_c ? KEY_COPY : ks == XK_x ? KEY_CUT : ks == XK_v ? KEY_PASTE : 0) : 0;
            const int kk = ck ? ck : MapKey(ks);
            route = app->keyRoute(kk);
            if (route != App::KEYS_HEIST) {
              // never forward our own replay again (the host can hand it straight back): that would loop. (10.37: only
              // the key just passed on counts - a host's own sent keys are real ones)
              bool echo = fwdCode && ev.xkey.keycode == fwdCode && NowSeconds() - fwdT < 0.3;
              if (echo) { fwdCode = 0; break; }
              if (getenv("HEIST_KEYLOG")) fprintf(stderr, "key %u send=%d host=%lx win=%lx\n", ev.xkey.keycode, ev.xkey.send_event, (unsigned long)hostTop, (unsigned long)win);
              // (10.37: the key callback had it first and Heist used it there: passed on, not used again)
              const bool done = route == App::KEYS_BOTH && kk && hostActT > 0 && NowSeconds() - hostActT < 0.3 && app->hostActedKey == kk;
              if (hostTop) forwardKey(ev, route == App::KEYS_BOTH);
              if (route == App::KEYS_BOTH && !done) fwdUsed = kk;
              if (route == App::KEYS_HOST || done) { if (done) { hostActT = 0; app->hostActedKey = 0; } break; }
            }
          }
          in.shift = ev.xkey.state & ShiftMask;
          in.ctrl = ev.xkey.state & ControlMask;
          in.alt = ev.xkey.state & Mod1Mask;
          int k = MapKey(ks);
          if (!k && in.ctrl) k = ks == XK_a ? KEY_SELALL : ks == XK_c ? KEY_COPY : ks == XK_x ? KEY_CUT : ks == XK_v ? KEY_PASTE : 0;
          if (k) in.key(k);
          char tb[8];
          KeySym ks2;
          int nc = XLookupString(&ev.xkey, tb, sizeof tb, &ks2, nullptr);
          if (app->typingNow())   // (10.37: characters only into a box being typed in)
            for (int i = 0; i < nc; i++)
              if ((unsigned char)tb[i] >= 32 && (unsigned char)tb[i] < 127) in.type(tb[i]);
          (void)route;
          break;
        }
      }
    }
    if (in.osDropLate) in.setMouse(dndX, dndY);   // 10.42: a late drop lands where it was let go (not where a later move put the mouse)
    frameAndBlit(expose);
  }

  // 9.21: XDND source: a pattern key dragged out of Heist becomes a .mid file on a DAW track or the desktop
  bool outDrag = false, outAccept = false, outDropped = false;
  Str outFile;
  Window outTarget = 0, outDest = 0;
  double outT0 = 0;
  Time outTime = CurrentTime;
  Window outFind(int rx, int ry, Window* dest) {   // the deepest XdndAware window under the pointer, and where to send to
    int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
    Window root = DefaultRootWindow(dpy), w = root, child = 0, target = 0;
    int tx, ty;
    for (int guard = 0; guard < 32; guard++) {
      if (!XTranslateCoordinates(dpy, root, w, rx, ry, &tx, &ty, &child)) break;
      Atom t;
      int f;
      unsigned long n, a;
      unsigned char* pr = nullptr;
      if (w != root && XGetWindowProperty(dpy, w, aAware, 0, 1, False, AnyPropertyType, &t, &f, &n, &a, &pr) == Success && pr) {
        target = w;
        XFree(pr);
      }
      if (!child) break;
      w = child;
    }
    *dest = target;
    if (target) {
      Atom t;
      int f;
      unsigned long n, a;
      unsigned char* pr = nullptr;
      if (XGetWindowProperty(dpy, target, aProxy, 0, 1, False, XA_WINDOW, &t, &f, &n, &a, &pr) == Success && pr) {
        if (n) *dest = *(Window*)pr;
        XFree(pr);
      }
    }
    XSync(dpy, False);
    XSetErrorHandler(old);
    if (target == win || *dest == win) { *dest = 0; return 0; }   // not onto ourselves
    return target;
  }
  void outSend(Atom type, long l1, long l2, long l3, long l4) {
    if (!outDest) return;
    XEvent e;
    memset(&e, 0, sizeof e);
    e.xclient.type = ClientMessage;
    e.xclient.display = dpy;
    e.xclient.window = outTarget;
    e.xclient.message_type = type;
    e.xclient.format = 32;
    e.xclient.data.l[0] = (long)win;
    e.xclient.data.l[1] = l1;
    e.xclient.data.l[2] = l2;
    e.xclient.data.l[3] = l3;
    e.xclient.data.l[4] = l4;
    int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
    XSendEvent(dpy, outDest, False, NoEventMask, &e);
    XSync(dpy, False);
    XSetErrorHandler(old);
  }
  void outBegin(const char* file) {
    outFile = file;
    outDrag = true;
    outAccept = outDropped = false;
    outTarget = outDest = 0;
    outT0 = NowSeconds();
    XSetSelectionOwner(dpy, aSelection, win, CurrentTime);
    XGrabPointer(dpy, win, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
    XFlush(dpy);
  }
  void outEnd() {
    if (!outDropped) XUngrabPointer(dpy, CurrentTime);
    outDrag = outDropped = outAccept = false;
    outTarget = outDest = 0;
    XFlush(dpy);
  }
  void outMotion(int rx, int ry, Time t) {
    outTime = t;
    Window dest = 0, tg = outFind(rx, ry, &dest);
    if (tg != outTarget) {
      if (outTarget) outSend(aLeave, 0, 0, 0, 0);
      outTarget = tg;
      outDest = dest;
      outAccept = false;
      if (outTarget) outSend(aEnter, 5L << 24, (long)aUriList, 0, 0);
    }
    if (outTarget) outSend(aPosition, 0, ((long)rx << 16) | (ry & 0xFFFF), (long)t, (long)aCopy);
  }
  void outRelease(Time t) {
    XUngrabPointer(dpy, t);
    if (outTarget && outAccept) {
      outSend(aDrop, 0, (long)t, 0, 0);
      outDropped = true;
      outT0 = NowSeconds();
      app->p->setStatus("MIDI file dropped");
    } else {
      if (outTarget) outSend(aLeave, 0, 0, 0, 0);
      outDropped = true;   // (outEnd: no ungrab again)
      outEnd();
    }
    XFlush(dpy);
  }
  // 9.25: the system clipboard (Copy sample path ...): Heist owns CLIPBOARD and hands out the text when asked
  Str clipText;
  static void ClipSetHook(void* ctx, const char* text) {
    X11Editor* ed = (X11Editor*)ctx;
    if (!ed->dpy || !ed->win) return;
    ed->clipText = text;
    XSetSelectionOwner(ed->dpy, XInternAtom(ed->dpy, "CLIPBOARD", False), ed->win, CurrentTime);
    XFlush(ed->dpy);
  }
  void outSelection(const XSelectionRequestEvent& r) {   // the target asks for the file: text/uri-list
    if (r.selection == XInternAtom(dpy, "CLIPBOARD", False)) {
      XEvent c;
      memset(&c, 0, sizeof c);
      c.xselection.type = SelectionNotify;
      c.xselection.requestor = r.requestor;
      c.xselection.selection = r.selection;
      c.xselection.target = r.target;
      c.xselection.time = r.time;
      c.xselection.property = None;
      Atom aStr = XInternAtom(dpy, "STRING", False), aUtf = XInternAtom(dpy, "UTF8_STRING", False), aTargets = XInternAtom(dpy, "TARGETS", False);
      Atom prop = r.property ? r.property : r.target;
      if (r.target == aUtf || r.target == aStr) {
        XChangeProperty(dpy, r.requestor, prop, r.target, 8, PropModeReplace, (const unsigned char*)clipText.c(), clipText.len);
        c.xselection.property = prop;
      } else if (r.target == aTargets) {
        Atom list[3] = {aTargets, aUtf, aStr};
        XChangeProperty(dpy, r.requestor, prop, XA_ATOM, 32, PropModeReplace, (const unsigned char*)list, 3);
        c.xselection.property = prop;
      }
      int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
      XSendEvent(dpy, r.requestor, False, NoEventMask, &c);
      XSync(dpy, False);
      XSetErrorHandler(old);
      return;
    }
    XEvent s;
    memset(&s, 0, sizeof s);
    s.xselection.type = SelectionNotify;
    s.xselection.requestor = r.requestor;
    s.xselection.selection = r.selection;
    s.xselection.target = r.target;
    s.xselection.time = r.time;
    s.xselection.property = None;
    if (outDrag && r.selection == aSelection) {
      Atom aStr = XInternAtom(dpy, "STRING", False), aUtf = XInternAtom(dpy, "UTF8_STRING", False);
      Str uri("file://");
      for (const char* c = outFile.c(); *c; c++) {   // percent-encode what a URI can't hold
        unsigned char ch = (unsigned char)*c;
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || strchr("/-_.~", ch)) { char b[2] = {(char)ch, 0}; uri += b; }
        else uri += Str::fmt("%%%02X", ch).c();
      }
      Atom prop = r.property ? r.property : r.target;
      if (r.target == aUriList || r.target == aStr || r.target == aUtf) {
        Str body = uri;
        if (r.target == aUriList) body += "\r\n";
        XChangeProperty(dpy, r.requestor, prop, r.target, 8, PropModeReplace, (const unsigned char*)body.c(), body.len);
        s.xselection.property = prop;
      } else if (r.target == XInternAtom(dpy, "TARGETS", False)) {
        Atom list[4] = {XInternAtom(dpy, "TARGETS", False), aUriList, aUtf, aStr};
        XChangeProperty(dpy, r.requestor, prop, XA_ATOM, 32, PropModeReplace, (const unsigned char*)list, 4);
        s.xselection.property = prop;
      }
    }
    int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
    XSendEvent(dpy, r.requestor, False, NoEventMask, &s);
    XSync(dpy, False);
    XSetErrorHandler(old);
  }

  void dndReply(Atom type, long l1, long l2) {
    XEvent r;
    memset(&r, 0, sizeof r);
    r.xclient.type = ClientMessage;
    r.xclient.display = dpy;
    r.xclient.window = dndSrc;
    r.xclient.message_type = type;
    r.xclient.format = 32;
    r.xclient.data.l[0] = (long)(dndTarget ? dndTarget : win);
    r.xclient.data.l[1] = l1;
    r.xclient.data.l[2] = l2;
    r.xclient.data.l[4] = type == aStatus ? (long)aCopy : 0;
    XSendEvent(dpy, dndSrc, False, NoEventMask, &r);
    XFlush(dpy);
  }
  void dndFinish(bool ok) {
    if (dndSrc) dndReply(aFinished, ok ? 1 : 0, ok ? (long)aCopy : 0);
    dndSrc = 0;
  }
  void dndMessage(const XClientMessageEvent& m) {
    Input& in = app->in;
    if (m.message_type == aEnter) {
      dndSrc = (Window)m.data.l[0];
      dndTarget = m.window;
      in.osDragCount = 1;
      in.osDragPath = "";   // 10.41: (the peek below fills it - none if this drag has no file list)
      // 9.21: look at the file list now, so the pads can show where several files will land
      XConvertSelection(dpy, aSelection, aUriList, aPeek, win, CurrentTime);
      peeksPending++;
      XFlush(dpy);
    }
    else if (m.message_type == aPosition) {
      dndSrc = (Window)m.data.l[0];
      dndTarget = m.window;
      int rx = (int)((m.data.l[2] >> 16) & 0xFFFF), ry = (int)(m.data.l[2] & 0xFFFF);
      Window child;
      XTranslateCoordinates(dpy, DefaultRootWindow(dpy), win, rx, ry, &dndX, &dndY, &child);
      in.setMouse(dndX, dndY);
      in.osDrag = true;
      in.any = true;
      XEvent r;
      memset(&r, 0, sizeof r);
      r.xclient.type = ClientMessage;
      r.xclient.display = dpy;
      r.xclient.window = dndSrc;
      r.xclient.message_type = aStatus;
      r.xclient.format = 32;
      r.xclient.data.l[0] = (long)(dndTarget ? dndTarget : win);
      r.xclient.data.l[1] = 1 | 2;   // accept, keep sending positions
      r.xclient.data.l[4] = (long)aCopy;
      XSendEvent(dpy, dndSrc, False, NoEventMask, &r);
      XFlush(dpy);
    } else if (m.message_type == aLeave) {
      in.osDrag = false;
      in.mx = in.my = -10000;
      in.any = true;
      dndSrc = 0;
    } else if (m.message_type == aDrop) {
      dndSrc = (Window)m.data.l[0];
      XConvertSelection(dpy, aSelection, aUriList, aProp, win, (Time)m.data.l[2]);
      XFlush(dpy);
    }
  }
  void dndPeek() {   // count the URIs being dragged
    if (peeksPending > 0) peeksPending--;
    Atom type;
    int fmt;
    unsigned long n = 0, after = 0;
    unsigned char* data = nullptr;
    int count = 0;
    app->in.osDragPath = "";
    if (XGetWindowProperty(dpy, win, aPeek, 0, 1 << 20, True, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success && data) {
      for (const char* t = (const char*)data; *t;) {
        const char* eol = strpbrk(t, "\r\n");
        if (!strncmp(t, "file://", 7)) {
          if (!count) {   // 10.41: the first file's path (a .mid shows on the grid where it lands)
            const char* s = t + 7;
            if (*s != '/') s = strchr(s, '/');
            const char* e2 = eol ? eol : t + strlen(t);
            Str path;
            for (const char* c = s; c && c < e2; c++) {
              if (*c == '%' && c + 2 < e2 && HexVal(c[1]) >= 0 && HexVal(c[2]) >= 0) { char b[2] = {(char)(HexVal(c[1]) * 16 + HexVal(c[2])), 0}; path += b; c += 2; }
              else { char b[2] = {*c, 0}; path += b; }
            }
            app->in.osDragPath = path;
          }
          count++;
        }
        if (!eol) break;
        t = eol;
        while (*t == '\r' || *t == '\n') t++;
      }
      XFree(data);
    }
    app->in.osDragCount = count > 0 ? count : 1;
    app->in.any = true;
  }
  void dndData() {
    Input& in = app->in;
    const int n0 = in.drops.n;
    bool ok = takeUris(aProp);
    in.dropX = (int)floorf((dndX - in.offX) / in.scale);
    in.dropY = (int)floorf((dndY - in.offY) / in.scale);
    in.osDrag = false;
    if (ok && in.drops.n > n0 && in.osDragPath.empty()) {   // 10.42: a source that names its files only on the drop (the design
      in.osDrag = true;                                        //   DAW's file browser): for this one frame the grid works out where
      in.osDropLate = true;                                    //   a .mid lands, and shows it there
      in.osDragPath = in.drops[n0];
      in.osDragCount = in.drops.n - n0;
      in.setMouse(dndX, dndY);
    }
    in.any = true;
    dndFinish(ok);
  }
  bool takeUris(Atom prop) {   // file:// URIs from our property into in.drops
    Input& in = app->in;
    Atom type;
    int fmt;
    unsigned long n = 0, after = 0;
    unsigned char* data = nullptr;
    bool ok = false;
    if (XGetWindowProperty(dpy, win, prop, 0, 1 << 20, True, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success && data) {
      const char* t = (const char*)data;
      while (*t) {   // one URI per line: file:///path%20with%20spaces
        const char* eol = strpbrk(t, "\r\n");
        int len = eol ? (int)(eol - t) : (int)strlen(t);
        Str u;
        u.set(t, len);
        const char* s = u.c();
        if (!strncmp(s, "file://", 7)) {
          s += 7;
          if (*s != '/') s = strchr(s, '/');   // file://host/path
          if (s) {
            Str path;
            for (const char* c = s; *c; c++) {
              if (*c == '%' && HexVal(c[1]) >= 0 && HexVal(c[2]) >= 0) { char b[2] = {(char)(HexVal(c[1]) * 16 + HexVal(c[2])), 0}; path += b; c += 2; }
              else { char b[2] = {*c, 0}; path += b; }
            }
            if (in.drops.n < 64) in.drops.push(path);
            ok = true;
          }
        }
        if (!eol) break;
        t = eol;
        while (*t == '\r' || *t == '\n') t++;
      }
      XFree(data);
    }
    return ok;
  }

  void sizeHints() {   // the plug-in's size: the host's frame follows audioMasterSizeWindow
    XSizeHints* sh = XAllocSizeHints();
    sh->flags = PMinSize | PMaxSize;
    sh->min_width = sh->max_width = w;
    sh->min_height = sh->max_height = h;
    XSetWMNormalHints(dpy, win, sh);
    XFree(sh);
  }
  // 10.44: the size this window really has. Made smaller, it keeps the host frame's size until the frame has followed,
  //   the part outside the picture painted plain: shrunk at once, the frame (still bigger) showed the old picture there
  //   - the macros and the source buttons twice, a strip of the old right side - while the grip was dragged fast
  int xwW = 0, xwH = 0;   // (set when the window is made)
  double shrinkT = 0, settleT = 0;
  bool parentSize(int& pw, int& ph) {   // the host frame's size (an X error - the frame gone - is no size)
    int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
    gXErr = 0;
    bool ok = false;
    Window root = 0, par = 0, *kids = nullptr;
    unsigned nk = 0;
    if (XQueryTree(dpy, win, &root, &par, &kids, &nk)) {
      if (kids) XFree(kids);
      XWindowAttributes wa;
      if (par && par != root && XGetWindowAttributes(dpy, par, &wa)) { pw = wa.width; ph = wa.height; ok = true; }
    }
    XSync(dpy, False);
    if (gXErr) ok = false;
    XSetErrorHandler(old);
    return ok;
  }
  void fillMargin() {   // the part of the window outside the picture, plain (the old picture is still there: the gravity)
    XSetForeground(dpy, gc, Col.bg & 0xFFFFFF);
    int ox = app->in.offX, oy = app->in.offY;
    if (xwW > ox + w) XFillRectangle(dpy, win, gc, ox + w, 0, xwW - ox - w, xwH);
    if (xwH > oy + h) XFillRectangle(dpy, win, gc, 0, oy + h, xwW, xwH - oy - h);
  }
  void settleWindow() {   // the frame has followed (or a second has gone by): the window back to the picture's size
    if (xwW <= w && xwH <= h) return;
    if (NowSeconds() - settleT < 0.06) return;   // (looked at some 16 times a second, not every frame)
    settleT = NowSeconds();
    int pw = 0, ph = 0;
    if (parentSize(pw, ph) && (pw > w || ph > h) && NowSeconds() - shrinkT < 1.0) return;
    xwW = w; xwH = h;
    XResizeWindow(dpy, win, w, h);
    XFlush(dpy);
  }
  // 9.18: a new window size (the grip): the canvas, then (10.44: once drawn) this window and the host's frame
  void applySize(int nw, int nh) {
    if (img) { img->data = nullptr; XDestroyImage(img); img = nullptr; }
    XSetWindowBackground(dpy, win, Col.bg & 0xFFFFFF);   // 10.44: (what a part just uncovered shows before it is drawn: the skin's, not black)
    app->setSize(nw, nh);
    w = app->cv.w; h = app->cv.h;
    sizeHints();
    {   // 10.44: (see xwW)
      int pw = 0, ph = 0;
      if (!parentSize(pw, ph)) pw = ph = 0;
      xwW = Max(w, Min(pw, xwW)); xwH = Max(h, Min(ph, xwH));
      if (xwW > w || xwH > h) shrinkT = NowSeconds();
    }
    sizePending = true;   // 10.44: this window and the host's frame change once the new picture is drawn (see frameAndBlit)
    int scr = DefaultScreen(dpy);
    img = XCreateImage(dpy, DefaultVisual(dpy, scr), DefaultDepth(dpy, scr), ZPixmap, 0, (char*)app->cv.px, w, h, 32, 0);
    memset(app->cv.prev, 0xFF, (size_t)app->cv.w * app->cv.h * 4);
    lastSize = NowSeconds();
  }
  bool sizePending = false;
  double lastSize = 0;
  // a key Heist has no use for goes to the host. GTK hosts (some DAWs on Linux) ignore sent key events, so the keyboard
  // goes back to the host's main window and the key is played again there with XTest (when libXtst is around); a click
  // in Heist takes the keyboard back
  bool hostOwnsUs = false;   // hostTop is the window Heist sits in (no HeistAudio window to send keys to)
  unsigned fwdCode = 0;
  double fwdT = 0;
  int fwdUsed = 0;         // 10.37: the last key passed on that Heist used too (Heist's key code)
  double hostActT = 0;     // 10.37: when the key callback last used a key (App::hostActedKey)
  // keepFocus (10.37, as designed): a key Heist used too goes to the host and the keyboard stays with Heist
  void forwardKey(const XEvent& ev, bool keepFocus = false) {
    if (ev.type != KeyPress) return;
    fwdCode = ev.xkey.keycode;
    fwdT = NowSeconds();
    if (hostOwnsUs) {   // the host's window holds Heist's: replaying the key there would bring it straight back to Heist,
      // so it is sent to that window itself (press and release); the host's own key handling takes it from there
      XEvent k = ev;
      k.xkey.window = hostTop;
      k.xkey.subwindow = None;
      k.xkey.send_event = True;
      XSendEvent(dpy, hostTop, False, KeyPressMask, &k);
      k.type = KeyRelease;
      XSendEvent(dpy, hostTop, False, KeyReleaseMask, &k);
      XFlush(dpy);
      return;
    }
    XSetInputFocus(dpy, hostTop, RevertToParent, CurrentTime);
    typedef int (*FakeKey)(Display*, unsigned, int, unsigned long);
    static FakeKey fake = nullptr;
    static bool tried = false;
    if (!tried) {
      tried = true;
      void* lib = dlopen("libXtst.so.6", RTLD_NOW | RTLD_LOCAL);
      if (!lib) lib = dlopen("libXtst.so", RTLD_NOW | RTLD_LOCAL);
      if (lib) fake = (FakeKey)dlsym(lib, "XTestFakeKeyEvent");
    }
    XSync(dpy, False);
    if (fake) { fake(dpy, ev.xkey.keycode, True, 0); fake(dpy, ev.xkey.keycode, False, 0); }
    if (keepFocus) XSetInputFocus(dpy, win, RevertToParent, CurrentTime);   // (after the replayed key, in order)
    XFlush(dpy);
  }
  static bool HostSpaceHook(void* pf) { return pf && ((X11Editor*)pf)->sendSpace(); }
  // 10.75: Esc held right now (the editor's thread is busy in a long export - its events wait; the key's state doesn't)
  static bool EscHeldHook(void* pf) {
    X11Editor* ed = (X11Editor*)pf;
    if (!ed || !ed->dpy || !ed->win) return false;
    char keys[32];
    XQueryKeymap(ed->dpy, keys);
    KeyCode kc = XKeysymToKeycode(ed->dpy, XK_Escape);
    if (!kc || !(keys[kc >> 3] & (1 << (kc & 7)))) return false;
    // (only when the keyboard is in Heist's own window - or the host window it sits in - not another program's; the X
    //  errors of a window that goes away meanwhile are ignored, as everywhere the host's windows are touched)
    int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
    gXErr = 0;
    Window foc = 0;
    int rev = 0;
    XGetInputFocus(ed->dpy, &foc, &rev);
    if (foc == PointerRoot) {   // (focus follows the mouse: the window under it)
      Window r = 0, child = 0;
      int rx, ry, wx, wy;
      unsigned mask;
      foc = XQueryPointer(ed->dpy, DefaultRootWindow(ed->dpy), &r, &child, &rx, &ry, &wx, &wy, &mask) ? child : None;
    }
    bool ok = foc != None && TopOf(ed->dpy, foc) == TopOf(ed->dpy, ed->win);
    XSync(ed->dpy, False);
    XSetErrorHandler(old);
    return ok && !gXErr;
  }
  // 10.75: after an export stopped with Esc - once it is let go, the key presses waiting for Heist's window go nowhere
  //   (Esc would otherwise reach the host)
  static void DropKeysHook(void* pf) {
    X11Editor* ed = (X11Editor*)pf;
    if (!ed || !ed->dpy || !ed->win) return;
    KeyCode kc = XKeysymToKeycode(ed->dpy, XK_Escape);
    for (int i = 0; i < 1000 && kc; i++) {   // (10 s at most - no repeats left over)
      char keys[32];
      XQueryKeymap(ed->dpy, keys);
      if (!(keys[kc >> 3] & (1 << (kc & 7)))) break;
      SleepMs(10);
    }
    XSync(ed->dpy, False);
    XEvent ev;
    while (XCheckWindowEvent(ed->dpy, ed->win, KeyPressMask | KeyReleaseMask, &ev)) {}
  }
  static Window TopOf(Display* d, Window w) {   // the top-level window w is in (the child of the root)
    for (int i = 0; i < 64 && w; i++) {
      Window root = 0, parent = 0, *kids = nullptr;
      unsigned nk = 0;
      if (!XQueryTree(d, w, &root, &parent, &kids, &nk)) return w;
      if (kids) XFree(kids);
      if (!parent || parent == root) return w;
      w = parent;
    }
    return w;
  }
  bool sendSpace() {   // Play: Space to the host (its play / stop)
    if (!dpy || !win || !hostTop) return false;
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.xkey.type = KeyPress;
    ev.xkey.display = dpy;
    ev.xkey.window = win;
    ev.xkey.root = DefaultRootWindow(dpy);
    ev.xkey.time = CurrentTime;
    ev.xkey.x = ev.xkey.y = ev.xkey.x_root = ev.xkey.y_root = 1;
    ev.xkey.keycode = XKeysymToKeycode(dpy, XK_space);
    ev.xkey.same_screen = True;
    if (!ev.xkey.keycode) return false;
    forwardKey(ev);
    return true;
  }
  Window findHostTop(Window w) {   // the client top level above w (the one with WM_STATE, or the root's child)
    Atom wmState = XInternAtom(dpy, "WM_STATE", True);
    Window top = w;
    for (int guard = 0; guard < 32 && w; guard++) {
      if (wmState) {
        Atom type; int fmt; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
        bool has = XGetWindowProperty(dpy, w, wmState, 0, 2, False, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success && type != None;
        if (data) XFree(data);
        if (has) return w;
      }
      Window root = 0, parent = 0, *kids = nullptr;
      unsigned nk = 0;
      if (!XQueryTree(dpy, w, &root, &parent, &kids, &nk)) break;
      if (kids) XFree(kids);
      top = w;
      if (!parent || parent == root) break;
      w = parent;
    }
    return top;
  }
  void findHost() {   // the host's main window (the FX window's owner): where keys Heist doesn't use go
    int (*old)(Display*, XErrorEvent*) = XSetErrorHandler(IgnoreXError);
    Window root = 0, parent = 0, *kids = nullptr;
    unsigned nk = 0;
    if (XQueryTree(dpy, win, &root, &parent, &kids, &nk) && kids) XFree(kids);
    hostTop = parent && parent != root ? findHostTop(parent) : 0;
    hostOwnsUs = hostTop != 0;
    if (hostTop) {
      Window owner = 0;
      if (XGetTransientForHint(dpy, hostTop, &owner) && owner) { hostTop = owner; hostOwnsUs = false; }
    }
    XSync(dpy, False);
    XSetErrorHandler(old);
  }
  bool HasWindowManager(Window root) {
    Atom chk = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", True);
    if (!chk) return false;
    Atom type; int fmt; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
    bool yes = XGetWindowProperty(dpy, root, chk, 0, 1, False, XA_WINDOW, &type, &fmt, &n, &after, &data) == Success && data && n == 1;
    if (data) XFree(data);
    return yes;
  }

  int shownCursor = -1;
  Cursor cursors[CURSOR_COUNT] = {};
  // 9.40: a pointer from a 16 x 16 picture ('#' black, 'o' white)
  Cursor makeArtCursor(const CursorArt& a) {   // (9.83: up to 24 x 24, in a 32 x 32 bitmap)
    unsigned char src[128] = {}, mask[128] = {};
    for (int y = 0; y < 24 && a.rows[y]; y++)
      for (int x = 0; x < 24 && a.rows[y][x]; x++) {
        char k = a.rows[y][x];
        if (k != 'o' && k != '#') continue;
        unsigned char bit = (unsigned char)(1 << (x & 7));
        mask[y * 4 + x / 8] |= bit;
        if (k == '#') src[y * 4 + x / 8] |= bit;
      }
    Pixmap ps = XCreateBitmapFromData(dpy, win, (const char*)src, 32, 32);
    Pixmap pm = XCreateBitmapFromData(dpy, win, (const char*)mask, 32, 32);
    XColor fg = {}, bg = {};
    bg.red = bg.green = bg.blue = 0xFFFF;
    Cursor c = XCreatePixmapCursor(dpy, ps, pm, &fg, &bg, a.hx, a.hy);
    XFreePixmap(dpy, ps);
    XFreePixmap(dpy, pm);
    return c;
  }
  // 9.88: a soft-edged pointer in full colour, through libXcursor if the system has it (loaded when first needed);
  // 0 without it (the two-colour one is used then)
  Cursor makeArgbCursor(const CursorArgb& a) {
    struct XcImage { unsigned version, size, width, height, xhot, yhot, delay; unsigned* pixels; };   // (XcursorImage)
    typedef XcImage* (*ImgCreate)(int, int);
    typedef Cursor (*ImgLoad)(Display*, const XcImage*);
    typedef void (*ImgDestroy)(XcImage*);
    static ImgCreate create = nullptr;
    static ImgLoad load = nullptr;
    static ImgDestroy destroy = nullptr;
    static bool tried = false;
    if (!tried) {
      tried = true;
      void* lib = dlopen("libXcursor.so.1", RTLD_NOW | RTLD_LOCAL);
      if (!lib) lib = dlopen("libXcursor.so", RTLD_NOW | RTLD_LOCAL);
      if (lib) {
        create = (ImgCreate)dlsym(lib, "XcursorImageCreate");
        load = (ImgLoad)dlsym(lib, "XcursorImageLoadCursor");
        destroy = (ImgDestroy)dlsym(lib, "XcursorImageDestroy");
      }
    }
    if (!create || !load || !destroy) return 0;
    XcImage* im = create(a.w, a.h);
    if (!im) return 0;
    im->xhot = (unsigned)a.hx;
    im->yhot = (unsigned)a.hy;
    for (int i = 0; i < a.w * a.h; i++) {   // (Xcursor wants the colour multiplied by the alpha)
      u32 v = a.px[i], al = v >> 24;
      u32 r = ((v >> 16) & 255) * al / 255, g = ((v >> 8) & 255) * al / 255, b = (v & 255) * al / 255;
      im->pixels[i] = al << 24 | r << 16 | g << 8 | b;
    }
    Cursor c = load(dpy, im);
    destroy(im);
    return c;
  }
  void applyCursor() {   // the pointer follows what's under it (splitters, text; 9.40: the Song page's pencil and eraser)
    static const unsigned shapes[5] = {68 /* XC_left_ptr */, 108 /* XC_sb_h_double_arrow */, 116 /* XC_sb_v_double_arrow */, 152 /* XC_xterm */,
                                       14 /* XC_bottom_right_corner */};
    int c = Clamp(app->cursor, 0, CURSOR_COUNT - 1);
    if (!cursors[c] && c == CURSOR_NONE) {   // 9.50: a knob being dragged: an empty pointer
      static const char none[2] = {0, 0};
      Pixmap pm = XCreateBitmapFromData(dpy, win, none, 1, 1);
      XColor k = {};
      cursors[c] = XCreatePixmapCursor(dpy, pm, pm, &k, &k, 0, 0);
      XFreePixmap(dpy, pm);
    }
    if (!cursors[c] && CursorArgbOf(c)) cursors[c] = makeArgbCursor(*CursorArgbOf(c));
    if (!cursors[c]) cursors[c] = CursorArtIndex(c) >= 0 ? makeArtCursor(kCursorArt[CursorArtIndex(c)]) : XCreateFontCursor(dpy, shapes[c]);
    XDefineCursor(dpy, win, cursors[c]);
    shownCursor = c;
  }

  // 9.31: the host's window resized by its edges: Heist follows it (its own grip still works)
  int parW0 = 0, parH0 = 0;
  double parCheck = 0, parQuietUntil = 0;
  void followParent() {
    if (NowSeconds() - parCheck < 0.2 || app->sizing || sizePending) return;
    // 9.84: for a second after the window opens the host is still building its frame round it (sizes it passes through
    //   are not the user's): watched from then on - a host's plug-in chain window grew it 28 px at every reopen
    if (NowSeconds() < parQuietUntil) { parW0 = parH0 = 0; return; }
    parCheck = NowSeconds();
    Window root = 0, par = 0, *kids = nullptr;
    unsigned nk = 0;
    if (!XQueryTree(dpy, win, &root, &par, &kids, &nk)) return;
    if (kids) XFree(kids);
    if (!par || par == root) return;
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, par, &wa)) return;
    if (!parW0) { parW0 = wa.width; parH0 = wa.height; return; }
    if (wa.width == parW0 && wa.height == parH0) return;
    parW0 = wa.width; parH0 = wa.height;
    if (NowSeconds() - lastSize < 0.5 || (wa.width == w && wa.height == h) || (wa.width == xwW && wa.height == xwH)) return;   // (our own resize, answered; 10.44: or the bigger size kept while the frame shrinks)
    int nw = (int)(wa.width / app->cv.sc), nh = (int)(wa.height / app->cv.sc);
    if (nw < 600 || nh < 400) return;
    app->wantW = nw; app->wantH = nh;
    app->settings.winW = Max(nw, (int)App::MINW); app->settings.winH = Max(nh, (int)App::MINH);
    app->settings.save();
  }

  void frameAndBlit(bool force) {
    followParent();
    // the grip: follow it at most about 40 times a second (the host resizes its frame each time), always on release
    if (app->wantW > 0 && (!app->sizing || NowSeconds() - lastSize > 0.025)) {
      applySize(app->wantW, app->wantH);
      app->wantW = app->wantH = 0;
      force = true;
    }
    bool changed = app->frame();
    if (!app->dragOutPath.empty()) {   // 9.21: a pattern key is being dragged out
      outBegin(app->dragOutPath.c());
      app->dragOutPath = "";
    }
    if (outDrag && outDropped && NowSeconds() - outT0 > 10) outEnd();   // the target never said it finished
    if (app->cursor != shownCursor) applyCursor();
    {   // 9.50: relative mouse while a knob is dragged
      bool want = app->cursor == CURSOR_NONE && app->in.down[0];
      if (want && !rel) {
        Window r, c; int rx, ry, wx, wy; unsigned m;
        if (XQueryPointer(dpy, win, &r, &c, &rx, &ry, &wx, &wy, &m)) { rel = true; relX = wx; relY = wy; relVX = wx; relVY = wy; }
      } else if (!want && rel) {
        rel = false;
        XWarpPointer(dpy, None, win, 0, 0, 0, 0, relX, relY);
        app->in.setMouse(relX, relY);
        app->in.any = true;
      }
    }
    int ox = app->in.offX, oy = app->in.offY;
    // 10.44: a new size: the window changes only now, with its new picture put straight after (changed first, the part it
    //   uncovered showed empty while the picture was drawn - a blank corner in a frame or two of a drag); the host's frame
    //   is told last
    if (sizePending) { XResizeWindow(dpy, win, xwW, xwH); force = true; }
    else settleWindow();   // 10.44: (a shrink waiting for the host's frame)
    if (force) {
      app->cv.takeDirtyBands(bands, 40);
      XPutImage(dpy, win, gc, img, 0, 0, ox, oy, app->cv.w, app->cv.h);
      if (sizePending) {
        sizePending = false;
        fillMargin();
        XFlush(dpy);   // (all of it on the screen before the host is told)
        if (p->hif) p->hif->sizeWindow(w, h);
        lastSize = NowSeconds();
      }
      XFlush(dpy);
      return;
    }
    if (!changed) return;
    int n = app->cv.takeDirtyBands(bands, 40);
    for (int i = 0; i < n; i++) XPutImage(dpy, win, gc, img, bands[i].x, bands[i].y, bands[i].x + ox, bands[i].y + oy, bands[i].w, bands[i].h);
    if (n) XFlush(dpy);
  }
  // 10.56: inside a load (no frames run): what changed on the canvas, on the screen now
  static void PresentNowHook(void* ctx) {
    X11Editor* ed = (X11Editor*)ctx;
    if (!ed->dpy || !ed->win || !ed->img) return;
    int n = ed->app->cv.takeDirtyBands(ed->bands, 40);
    int ox = ed->app->in.offX, oy = ed->app->in.offY;
    for (int i = 0; i < n; i++) XPutImage(ed->dpy, ed->win, ed->gc, ed->img, ed->bands[i].x, ed->bands[i].y, ed->bands[i].x + ox, ed->bands[i].y + oy, ed->bands[i].w, ed->bands[i].h);
    if (n) XFlush(ed->dpy);
  }
  Rect bands[40];
  bool rel = false;
  int relX = 0, relY = 0, relVX = 0, relVY = 0;
};

Editor* CreateEditor(Plugin* p) { return new X11Editor(p); }
#endif

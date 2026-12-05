#include "song.h"

int Song::find(int engine, double beat) const {
  for (int i = 0; i < clips.n; i++) {
    const SongClip& c = clips[i];
    if (c.engine == engine && beat >= c.start - 1e-9 && beat < c.start + c.len - 1e-9) return i;
  }
  return -1;
}

double Song::end() const {
  double e = 0;
  for (int i = 0; i < clips.n; i++) e = Max(e, clips[i].start + clips[i].len);
  return e;
}

void Song::remove(int engine, double a, double b) {
  for (int i = clips.n - 1; i >= 0; i--) {
    SongClip c = clips[i];
    if (c.engine != engine) continue;
    double ca = c.start, cb = c.start + c.len;
    if (cb <= a || ca >= b) continue;
    clips.removeAt(i);
    if (ca < a && room(1)) { SongClip l = c; l.len = a - ca; clips.push(l); }
    if (cb > b && room(1)) { SongClip r = c; r.start = b; r.len = cb - b; r.phase = c.phase + (b - ca); clips.push(r); }   // stays in sync
  }
  sort();
}

void Song::sort() {
  for (int i = 1; i < clips.n; i++)
    for (int j = i; j > 0 && (clips[j].engine < clips[j - 1].engine ||
                              (clips[j].engine == clips[j - 1].engine && clips[j].start < clips[j - 1].start)); j--)
      Swap(clips[j], clips[j - 1]);
}

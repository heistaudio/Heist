// Loop slicing: find where the hits are in a drum loop (classic slicer: Transient with Sensitivity, or Divide).
#pragma once
#include "engine.h"

// Slice start positions (frames, ascending, the first is 'from') inside [from, to).
// divisions > 0: that many equal slices. Otherwise transients; sensitivity 0..1 (classic default 0.75), the strongest
// maxSlices are kept.
// The analysis doesn't depend on Sensitivity or the region - pass a cache (kept by the caller, one per slicer) and a
// second call on the same sample only picks the hits again.
struct SliceCand { int pos; float ratio; };   // a transient candidate: where, and (strength - decay of earlier hits) / local mean
struct SliceCache { const Sample* s = nullptr; int serial = -1, frames = -1, hop = 0; double rate = 0; float sig = 0; Vec<SliceCand> cands; };
// Sensitivity (0..1, the slider) -> the ratio a candidate must be over to be a slice
float SliceThreshold(float sensitivity);
int FindSlices(const Sample* s, int from, int to, int divisions, float sensitivity, int maxSlices, int* out,
               SliceCache* cache = nullptr);

// The slicer's BPM and Bars for a region this long (seconds)
double SlicerBpm(double seconds, double* bars);
double BpmFromName(const char* path);   // 10.84

// Loop length in beats at this tempo, rounded to 1, 2, 4, 8 or 16 (whichever is closest).
int LoopBeats(const Sample* s, double tempo);

// 10.33 (the classic slicer's Classify): a slice's drum type by ear - 0 kick, 1 snare, 2 hihat, 3 percussion
int SliceDrumType(const Sample* s, int a, int b);   // 0 kick, 1 snare, 2 hihat, 3 percussion, 4 melodic (10.67)
// (the numbers it decides on; returns how many - 52)
int SliceDrumFeatures(const Sample* s, int a, int b, float* f);
int SliceTypeFeatures(const Sample* s, int a, int b, float* f);   // 10.67: the 52 above and 29 more (81)
// 10.67: per slice, the earlier slice of its type it is the same sound as (-1: none)
void SliceSameSound(const Sample* s, const int* start, const int* type, int n, int* same);
// 10.76: slice k sounds like slice j all through (j played in its place leaves nothing of k out)
bool SliceAlikeThrough(const Sample* s, int aj, int bj, int ak, int bk);

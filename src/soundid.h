// 10.9 sound identify: a richer analysis and a classifier for drum and sample types.
// The features are Heist's own; the model weights
// live in soundid_model.h.
#pragma once

static const int kSidFeat = 256;   // features per sound (fixed layout, see soundid.cpp)

// x: mono, n frames at rate. fileSecs: the whole file's length (the analysis may see only the start).
// Returns false for silence. f gets kSidFeat numbers.
bool SoundIdFeatures(const float* x, int n, double rate, double fileSecs, float* f);

// Classes the model knows (its own order; maps to ST_* in library.cpp)
enum {
  SID_KICK, SID_808, SID_SNARE, SID_CLAP, SID_RIM, SID_HATC, SID_HATO, SID_SHAKER, SID_TAMB,
  SID_TOM, SID_CRASH, SID_RIDE, SID_PERC, SID_VOX, SID_FX, SID_MELODIC, SID_LOOP, SID_COUNT
};
// p gets SID_COUNT probabilities (sum 1). Returns false if no model is built in.
bool SoundIdClassify(const float* f, float* p);

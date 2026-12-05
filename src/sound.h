// 9.17 sound analysis: a short description of how a one-shot sounds (its "fingerprint"), used to tell its type
// when the name doesn't, and to find similar sounds. All Heist's own: loudness shape, timbre bands, brightness,
// noisiness, low end, pitch.
#pragma once
#include "base.h"

static const int kFeat = 48;   // (9.72: 8 more - brightness, decay times, the tail's noise, the attack's shape)
// x: mono, n frames at rate. Returns false for silence. f gets kFeat numbers (not normalised).
bool AnalyzeSound(const float* x, int n, double rate, float* f);
// loads the file (only its first seconds are used)
bool AnalyzeFile(const char* path, float* f);
// 10.9: the same, and the sound identifier's probabilities (soundid.h order) in sidProb[SID_COUNT];
// *sidOk is false when the file is silent / unreadable or no model is built in
bool AnalyzeFileEx(const char* path, float* f, float* sidProb, bool* sidOk);

// the type model: k nearest neighbours among sounds whose type is known
struct SoundModel {
  float mean[kFeat], sd[kFeat], w[kFeat];
  bool ready = false;
  void fit(const float* feats, int n);                  // the scaling, from all the analysed sounds
  void weigh(const float* feats, const unsigned char* types, int n);   // what tells the known types apart counts more
  float dist(const float* a, const float* b) const;    // after scaling (weighted squared distance)
};
// 10.33: the in-place radix-2 FFT the analysis uses (n a power of two), for the slicer's Classify
void FftInPlace(float* re, float* im, int n);
// predicts the type of each query from labelled examples: out[q] = type (0 = can't tell), conf[q] = 0..1
void ClassifyKnn(const SoundModel& m, const float* train, const unsigned char* trainType, int nTrain, const float* query, int nQuery,
                 int k, unsigned char* out, float* conf, const int* stop = nullptr);   // (10.45: stop non-zero: it ends early)

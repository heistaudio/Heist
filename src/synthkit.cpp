// 9.34: reading synth drum kit presets (see synthkit.h). The text is nested blocks ("Name: {" ... "}") of "Key = value"
// lines; a block's place in the nesting says what it is (a drum patch, a pattern, a channel of a pattern).
#include "synthkit.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool IsSynthKitFile(const char* name) {
  const char* dot = strrchr(name, '.');
  if (!dot) return false;
  char e[12] = {0};
  for (int i = 0; i < 10 && dot[i + 1]; i++) e[i] = (char)tolower((unsigned char)dot[i + 1]);
  return !strcmp(e, "mtpreset");
}

static void Trim(char* s) {
  int n = (int)strlen(s);
  while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = 0;
  int a = 0;
  while (s[a] && isspace((unsigned char)s[a])) a++;
  if (a) memmove(s, s + a, strlen(s + a) + 1);
}
static void Unquote(const char* v, char* out, int cap) {
  const char* a = strchr(v, '"');
  if (!a) { snprintf(out, cap, "%s", v); return; }
  const char* b = strrchr(a + 1, '"');
  int n = b ? (int)(b - a - 1) : (int)strlen(a + 1);
  snprintf(out, cap, "%.*s", n, a + 1);
}
static bool Is(const char* a, const char* b) { return !strcmp(a, b); }

static void VoiceKey(DrumVoiceParams& d, const char* k, const char* v) {
  float f = (float)atof(v);
  if (Is(k, "Name")) Unquote(v, d.name, sizeof d.name);
  else if (Is(k, "OscWave")) d.wave = Is(v, "Triangle") ? DW_TRIANGLE : Is(v, "Saw") ? DW_SAW : DW_SINE;
  else if (Is(k, "OscFreq")) d.oscFreq = f;
  else if (Is(k, "OscAtk")) d.oscAtk = f;
  else if (Is(k, "OscDcy")) d.oscDcy = f;
  else if (Is(k, "ModMode")) d.modMode = Is(v, "Sine") ? DM_SINE : Is(v, "Noise") ? DM_NOISE : DM_DECAY;
  else if (Is(k, "ModRate")) d.modRate = f;
  else if (Is(k, "ModAmt")) d.modAmt = f;
  else if (Is(k, "NFilMod")) d.nFilter = Is(v, "BP") ? NF_BP : Is(v, "HP") ? NF_HP : NF_LP;
  else if (Is(k, "NFilFrq")) d.nFreq = f;
  else if (Is(k, "NFilQ")) d.nQ = f;
  else if (Is(k, "NStereo")) d.nStereo = Is(v, "On");
  else if (Is(k, "NEnvMod")) d.nEnv = Is(v, "Linear") ? NE_LINEAR : Is(v, "Mod") ? NE_MOD : NE_EXP;
  else if (Is(k, "NEnvAtk")) d.nAtk = f;
  else if (Is(k, "NEnvDcy")) d.nDcy = f;
  else if (Is(k, "Mix")) d.mix = f;
  else if (Is(k, "DistAmt")) d.dist = f;
  else if (Is(k, "EQFreq")) d.eqFreq = f;
  else if (Is(k, "EQGain")) d.eqGain = f;
  else if (Is(k, "Level")) d.level = f;
  else if (Is(k, "Pan")) d.pan = f;
}

bool ParseSynthKit(const char* text, SynthKit& k) {
  k = SynthKit();
  // the first line: "<format>PresetV<n>: {"
  const char* nl = strchr(text, '\n');
  int fl = nl ? (int)(nl - text) : (int)strlen(text);
  char first[128];
  snprintf(first, sizeof first, "%.*s", Min(fl, 120), text);
  if (!strstr(first, "PresetV") || !strchr(first, '{')) return false;
  char stack[8][32];
  int depth = 0;
  int voice = -1, pat = -1, ch = -1;
  const char* p = text;
  while (*p) {
    const char* e = strchr(p, '\n');
    int len = e ? (int)(e - p) : (int)strlen(p);
    char line[512];
    snprintf(line, sizeof line, "%.*s", Min(len, 510), p);
    p = e ? e + 1 : p + len;
    Trim(line);
    if (!line[0]) continue;
    int n = (int)strlen(line);
    if (line[0] == '}') {   // a block ends
      if (depth > 0) depth--;
      continue;
    }
    char* colon = strstr(line, ": {");
    if (colon) {
      *colon = 0;
      char* inner = colon + 3;
      if (strchr(inner, '}')) {   // a one-line list: "Mutes: { Off, On, ... }"
        if (Is(line, "Mutes") && depth == 1) {
          int i = 0;
          for (char* t = strtok(inner, ",} "); t && i < 8; t = strtok(nullptr, ",} ")) k.mute[i++] = Is(t, "On");
        }
        continue;
      }
      if (depth < 8) snprintf(stack[depth], sizeof stack[0], "%s", line);
      depth++;
      // what the new block is, by where it sits
      if (depth == 3 && Is(stack[1], "DrumPatches")) { voice = atoi(line) - 1; if (voice >= 0 && voice < 8) k.nVoice = Max(k.nVoice, voice + 1); }
      else if (depth == 3 && Is(stack[1], "Patterns")) {
        pat = line[0] >= 'a' && line[0] <= 'l' && !line[1] ? line[0] - 'a' : -1;
        if (pat >= 0) k.nPat = Max(k.nPat, pat + 1);
      } else if (depth == 4 && Is(stack[1], "Patterns")) ch = atoi(line) - 1;
      continue;
    }
    if (line[n - 1] == '{') { if (depth < 8) snprintf(stack[depth], sizeof stack[0], "?"); depth++; continue; }
    char* eq = strstr(line, " = ");
    if (!eq) continue;
    *eq = 0;
    const char* key = line;
    const char* val = eq + 3;
    if (depth == 1) {   // the preset's own settings
      if (Is(key, "Name")) Unquote(val, k.name, sizeof k.name);
      else if (Is(key, "Tempo")) k.tempo = (float)atof(val);
      else if (Is(key, "Swing")) k.swing = (float)atof(val);
      else if (Is(key, "FillRate")) k.fillRate = (float)atof(val);
      else if (Is(key, "StepRate")) snprintf(k.stepRate, sizeof k.stepRate, "%s", val);
    } else if (depth == 3 && Is(stack[1], "DrumPatches") && voice >= 0 && voice < 8) VoiceKey(k.v[voice], key, val);
    else if (depth == 3 && Is(stack[1], "Patterns") && pat >= 0) {
      if (Is(key, "Length")) k.pat[pat].length = Clamp(atoi(val), 1, 32);
      else if (Is(key, "Chained")) k.pat[pat].chained = Is(val, "true");
    } else if (depth == 4 && Is(stack[1], "Patterns") && pat >= 0 && ch >= 0 && ch < 8) {
      char* dst = Is(key, "Triggers") ? k.pat[pat].trig[ch] : Is(key, "Accents") ? k.pat[pat].acc[ch] : Is(key, "Fills") ? k.pat[pat].fill[ch] : nullptr;
      if (dst) snprintf(dst, 33, "%s", val);
    }
  }
  return k.nVoice > 0 || k.nPat > 0;
}

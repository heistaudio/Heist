// VST 2.4 plug-in interface: the binary layout every VST2 host expects (AEffect, opcodes, events, time info).
// Written from the published ABI; contains no code from the official VST SDK.
#pragma once
#include <stdint.h>

typedef int32_t VstInt32;
typedef intptr_t VstIntPtr;

struct AEffect;
typedef VstIntPtr (*audioMasterCallback)(AEffect* effect, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt);
typedef VstIntPtr (*AEffectDispatcherProc)(AEffect* effect, VstInt32 opcode, VstInt32 index, VstIntPtr value, void* ptr, float opt);
typedef void (*AEffectProcessProc)(AEffect* effect, float** inputs, float** outputs, VstInt32 sampleFrames);
typedef void (*AEffectProcessDoubleProc)(AEffect* effect, double** inputs, double** outputs, VstInt32 sampleFrames);
typedef void (*AEffectSetParameterProc)(AEffect* effect, VstInt32 index, float parameter);
typedef float (*AEffectGetParameterProc)(AEffect* effect, VstInt32 index);

#define kEffectMagic 0x56737450   /* 'VstP' */

struct AEffect {
  VstInt32 magic;
  AEffectDispatcherProc dispatcher;
  AEffectProcessProc process;              // deprecated accumulating process
  AEffectSetParameterProc setParameter;
  AEffectGetParameterProc getParameter;
  VstInt32 numPrograms;
  VstInt32 numParams;
  VstInt32 numInputs;
  VstInt32 numOutputs;
  VstInt32 flags;
  VstIntPtr resvd1;
  VstIntPtr resvd2;
  VstInt32 initialDelay;
  VstInt32 realQualities;                  // deprecated
  VstInt32 offQualities;                   // deprecated
  float ioRatio;                           // deprecated
  void* object;
  void* user;
  VstInt32 uniqueID;
  VstInt32 version;
  AEffectProcessProc processReplacing;
  AEffectProcessDoubleProc processDoubleReplacing;
  char future[56];
};

enum {
  effFlagsHasEditor = 1 << 0,
  effFlagsCanReplacing = 1 << 4,
  effFlagsProgramChunks = 1 << 5,
  effFlagsIsSynth = 1 << 8,
  effFlagsNoSoundInStop = 1 << 9,
  effFlagsCanDoubleReplacing = 1 << 12,
};

enum {
  effOpen = 0, effClose, effSetProgram, effGetProgram, effSetProgramName, effGetProgramName,
  effGetParamLabel, effGetParamDisplay, effGetParamName, effGetVu,
  effSetSampleRate, effSetBlockSize, effMainsChanged,
  effEditGetRect, effEditOpen, effEditClose, effEditDraw, effEditMouse, effEditKey, effEditIdle,
  effEditTop, effEditSleep, effIdentify, effGetChunk, effSetChunk,
  effProcessEvents = 25, effCanBeAutomated, effString2Parameter, effGetNumProgramCategories,
  effGetProgramNameIndexed, effCopyProgram, effConnectInput, effConnectOutput,
  effGetInputProperties, effGetOutputProperties, effGetPlugCategory, effGetCurrentPosition,
  effGetDestinationBuffer, effOfflineNotify, effOfflinePrepare, effOfflineRun, effProcessVarIo,
  effSetSpeakerArrangement, effSetBlockSizeAndSampleRate, effSetBypass, effGetEffectName,
  effGetErrorText, effGetVendorString, effGetProductString, effGetVendorVersion, effVendorSpecific,
  effCanDo, effGetTailSize, effIdle, effGetIcon, effSetViewPosition, effGetParameterProperties,
  effKeysRequired, effGetVstVersion, effEditKeyDown, effEditKeyUp, effSetEditKnobMode,
  effGetMidiProgramName, effGetCurrentMidiProgram, effGetMidiProgramCategory,
  effHasMidiProgramsChanged, effGetMidiKeyName, effBeginSetProgram, effEndSetProgram,
  effGetSpeakerArrangement, effShellGetNextPlugin, effStartProcess, effStopProcess,
  effSetTotalSampleToProcess, effSetPanLaw, effBeginLoadBank, effBeginLoadProgram,
  effSetProcessPrecision, effGetNumMidiInputChannels, effGetNumMidiOutputChannels,
};

enum {
  audioMasterAutomate = 0, audioMasterVersion = 1, audioMasterCurrentId = 2, audioMasterIdle = 3,
  audioMasterGetTime = 7, audioMasterProcessEvents = 8, audioMasterIOChanged = 13,
  audioMasterSizeWindow = 15, audioMasterGetSampleRate = 16, audioMasterGetBlockSize = 17,
  audioMasterGetCurrentProcessLevel = 23, audioMasterGetVendorString = 32,
  audioMasterGetProductString = 33, audioMasterCanDo = 37, audioMasterUpdateDisplay = 42,
  audioMasterBeginEdit = 43, audioMasterEndEdit = 44,
};

enum { kPlugCategEffect = 1, kPlugCategSynth = 2 };

struct ERect { short top, left, bottom, right; };

enum { kVstMidiType = 1, kVstSysExType = 6 };

struct VstEvent {
  VstInt32 type, byteSize, deltaFrames, flags;
  char data[16];
};
struct VstEvents {
  VstInt32 numEvents;
  VstIntPtr reserved;
  VstEvent* events[2];
};
struct VstMidiEvent {
  VstInt32 type, byteSize, deltaFrames, flags;
  VstInt32 noteLength, noteOffset;
  char midiData[4];
  char detune, noteOffVelocity, reserved1, reserved2;
};

enum {
  kVstTransportChanged = 1, kVstTransportPlaying = 1 << 1, kVstTransportCycleActive = 1 << 2,
  kVstTransportRecording = 1 << 3, kVstNanosValid = 1 << 8, kVstPpqPosValid = 1 << 9,
  kVstTempoValid = 1 << 10, kVstBarsValid = 1 << 11, kVstCyclePosValid = 1 << 12,
  kVstTimeSigValid = 1 << 13,
};
struct VstTimeInfo {
  double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos, cycleStartPos, cycleEndPos;
  VstInt32 timeSigNumerator, timeSigDenominator, smpteOffset, smpteFrameRate, samplesToNextClock, flags;
};

struct VstPinProperties {
  char label[64];
  VstInt32 flags, arrangementType;
  char shortLabel[8];
  char future[48];
};
enum { kVstPinIsActive = 1, kVstPinIsStereo = 2, kVstPinUseSpeaker = 4 };

#ifdef _WIN32
#define VST_EXPORT extern "C" __declspec(dllexport)
#else
#define VST_EXPORT extern "C" __attribute__((visibility("default")))
#endif

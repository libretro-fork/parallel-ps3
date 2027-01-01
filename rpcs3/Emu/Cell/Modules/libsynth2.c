/* libsynth2: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info libsynth2_functions[] =
{
   HLE_TODO(cellSoundSynth2Config, "param=%1hd, value=%2d"),
   HLE_TODO(cellSoundSynth2Init, "flag=%1hd"),
   HLE_TODO(cellSoundSynth2Exit, ""),
   HLE_TODO_VOID(cellSoundSynth2SetParam, "register=0x%1hx, value=0x%2hx"),
   HLE_TODO(cellSoundSynth2GetParam, "register=0x%1hx"),
   HLE_TODO_VOID(cellSoundSynth2SetSwitch, "register=0x%1hx, value=0x%2x"),
   HLE_TODO(cellSoundSynth2GetSwitch, "register=0x%1hx"),
   HLE_TODO(cellSoundSynth2SetAddr, "register=0x%1hx, value=0x%2x"),
   HLE_TODO(cellSoundSynth2GetAddr, "register=0x%1hx"),
   HLE_TODO(cellSoundSynth2SetEffectAttr, "bus=%1hd, attr=*0x%2x"),
   HLE_TODO(cellSoundSynth2SetEffectMode, "bus=%1hd, attr=*0x%2x"),
   HLE_TODO_VOID(cellSoundSynth2SetCoreAttr, "entry=0x%1hx, value=0x%2hx"),
   HLE_TODO(cellSoundSynth2Generate, "samples=0x%1hx, Lout=*0x%2x, Rout=*0x%3x, Ls=*0x%4x, Rs=*0x%5x"),
   HLE_TODO(cellSoundSynth2VoiceTrans, "channel=%1hd, mode=0x%2hx, m_addr=*0x%3x, s_addr=0x%4x, size=0x%5x"),
   HLE_TODO(cellSoundSynth2VoiceTransStatus, "channel=%1hd, flag=%2hd"),
   HLE_TODO(cellSoundSynth2Note2Pitch, "center_note=0x%1hx, center_fine=0x%2hx, note=0x%3hx, fine=%4hd"),
   HLE_TODO(cellSoundSynth2Pitch2Note, "center_note=0x%1hx, center_fine=0x%2hx, pitch=0x%3hx")
};

HLE_MODULE(libsynth2, libsynth2_functions);

/* What cellSysutilAvc keeps, which is in a save state: the emulator holds it
 * (cellSysutil.cpp) and cellSysutilAvc.c works on it */

#ifndef CELL_SYSUTIL_AVC_H
#define CELL_SYSUTIL_AVC_H

#include <retro_atomic.h>

#ifdef __cplusplus
extern "C" {
#endif

struct avc_state
{
   retro_atomic_64_t  avc_told;  /* the game's function above its userdata; 0: none */
   retro_atomic_int_t avc_next;  /* the next request's number; not in a save state */
};

struct avc_state *hle_avc_state(void);

/* cellSysutilAvcLoadAsync with the first six registers of a call, for
 * cellSysutilAvcExt.c */
uint64_t hle_avc_load(const struct hle_caller *call, uint32_t request_id);

#ifdef __cplusplus
}
#endif

#endif

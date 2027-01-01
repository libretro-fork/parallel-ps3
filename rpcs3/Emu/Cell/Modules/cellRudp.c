/* cellRudp: connections over UDP, of which there are none yet. Whether it was
 * started is all that is kept: the allocator and the event handler a game
 * gives would be for the connections. C89. */

#include <retro_atomic.h>

#include "../hle_module.h"

#define RUDP_ERROR_NOT_INITIALIZED     0x80770001u
#define RUDP_ERROR_ALREADY_INITIALIZED 0x80770002u

static retro_atomic_int_t s_rudp_started;

static void rudp_reset(void)
{
   retro_atomic_store_release_int(&s_rudp_started, 0);
}

static uint64_t cellRudpInit(const struct hle_caller *call)
{
   (void)call;
   return retro_atomic_cas_int(&s_rudp_started, 0, 1) ? 0 : HLE_RESULT(RUDP_ERROR_ALREADY_INITIALIZED);
}

static uint64_t cellRudpEnd(const struct hle_caller *call)
{
   (void)call;
   return retro_atomic_cas_int(&s_rudp_started, 1, 0) ? 0 : HLE_RESULT(RUDP_ERROR_NOT_INITIALIZED);
}

static uint64_t cellRudpSetEventHandler(const struct hle_caller *call)
{
   (void)call;
   return retro_atomic_load_acquire_int(&s_rudp_started) ? 0 : HLE_RESULT(RUDP_ERROR_NOT_INITIALIZED);
}

static const struct hle_function_info cellRudp_functions[] =
{
   HLE_FUNC(cellRudpInit, "allocator=*0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(cellRudpEnd, "", HLE_LOG_WARNING),
   HLE_TODO(cellRudpEnableInternalIOThread, ""),
   HLE_FUNC(cellRudpSetEventHandler, "handler=*0x%1x, arg=*0x%2x", HLE_LOG_TODO),
   HLE_TODO(cellRudpSetMaxSegmentSize, "mss=%1hu"),
   HLE_TODO(cellRudpGetMaxSegmentSize, ""),
   HLE_TODO(cellRudpCreateContext, ""),
   HLE_TODO(cellRudpSetOption, ""),
   HLE_TODO(cellRudpGetOption, ""),
   HLE_TODO(cellRudpGetContextStatus, ""),
   HLE_TODO(cellRudpGetStatus, ""),
   HLE_TODO(cellRudpGetLocalInfo, ""),
   HLE_TODO(cellRudpGetRemoteInfo, ""),
   HLE_TODO(cellRudpAccept, ""),
   HLE_TODO(cellRudpBind, ""),
   HLE_TODO(cellRudpListen, ""),
   HLE_TODO(cellRudpInitiate, ""),
   HLE_TODO(cellRudpActivate, ""),
   HLE_TODO(cellRudpTerminate, ""),
   HLE_TODO(cellRudpRead, ""),
   HLE_TODO(cellRudpWrite, ""),
   HLE_TODO(cellRudpGetSizeReadable, ""),
   HLE_TODO(cellRudpGetSizeWritable, ""),
   HLE_TODO(cellRudpFlush, ""),
   HLE_TODO(cellRudpPollCreate, ""),
   HLE_TODO(cellRudpPollDestroy, ""),
   HLE_TODO(cellRudpPollControl, ""),
   HLE_TODO(cellRudpPollWait, ""),
   HLE_TODO(cellRudpPollCancel, ""),
   HLE_TODO(cellRudpNetReceived, ""),
   HLE_TODO(cellRudpProcessEvents, "")
};

HLE_MODULE_STATE(cellRudp, cellRudp_functions, rudp_reset);

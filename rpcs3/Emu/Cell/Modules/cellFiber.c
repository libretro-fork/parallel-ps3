/* cellFiber: threads of a game's own that it switches between itself. None
 * is run yet: what a game asks is checked, as the console checks it. C89. */

#include <string.h>

#include "../hle_module.h"

#define FIBER_ERROR_INVAL        0x80760002u
#define FIBER_ERROR_ALIGN        0x80760010u
#define FIBER_ERROR_NULL_POINTER 0x80760011u

#define FIBER_PRIORITIES 4u

/* Most of them: their line says which arguments are to be there and how
 * they are to be aligned */
static uint64_t fiber_checked(const struct hle_caller *call)
{
   return hle_check_args(call, FIBER_ERROR_NULL_POINTER, FIBER_ERROR_ALIGN);
}

/* Attributes as they are to begin with, which is all zero: as many bytes as
 * the line says */
static uint64_t fiber_attribute(const struct hle_caller *call)
{
   const uint64_t wrong = fiber_checked(call);
   if (!wrong)
      memset(call->hle_memory + HLE_ARG32(call, 0), 0, HLE_SIZE_OF(call->hle_line->hle_data));
   return wrong;
}

static uint64_t cellFiberPpuCreateFiber(const struct hle_caller *call)
{
   const uint64_t wrong = fiber_checked(call);
   if (wrong)
      return wrong;
   return HLE_ARG32(call, 4) < FIBER_PRIORITIES ? 0 : HLE_RESULT(FIBER_ERROR_INVAL);
}

static uint64_t cellFiberPpuSetPriority(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) < FIBER_PRIORITIES ? 0 : HLE_RESULT(FIBER_ERROR_INVAL);
}

static const struct hle_function_info cellFiber_functions[] =
{
   HLE_TODO(_cellFiberPpuInitialize, ""),
   HLE_CHECKED(_cellFiberPpuSchedulerAttributeInitialize, "attr=*0x%1x, sdkVersion=0x%2x", fiber_attribute, HLE_LOG_WARNING, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 3) | HLE_SIZED(256)),
   HLE_CHECKED(cellFiberPpuInitializeScheduler, "scheduler=*0x%1x, attr=*0x%2x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuFinalizeScheduler, "scheduler=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuRunFibers, "scheduler=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuCheckFlags, "scheduler=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuHasRunnableFiber, "scheduler=*0x%1x, flag=*0x%2x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x3) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(_cellFiberPpuAttributeInitialize, "attr=*0x%1x, sdkVersion=0x%2x", fiber_attribute, HLE_LOG_WARNING, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 3) | HLE_SIZED(256)),
   HLE_CHECKED(cellFiberPpuCreateFiber, "scheduler=*0x%1x, fiber=*0x%2x, entry=*0x%3x, arg=0x%4x, priority=%5d, eaStack=*0x%6x, sizeStack=0x%7x, attr=*0x%8x", cellFiberPpuCreateFiber, HLE_LOG_TODO, HLE_GIVEN(0x27) | HLE_ALIGNED(0x3, 7)),
   HLE_TODO(cellFiberPpuExit, "status=%1d"),
   HLE_TODO(cellFiberPpuYield, ""),
   HLE_CHECKED(cellFiberPpuJoinFiber, "fiber=*0x%1x, status=*0x%2x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x3) | HLE_ALIGNED(0x1, 7)),
   HLE_NONE(cellFiberPpuSelf, "", HLE_LOG_TRACE),
   HLE_CHECKED(cellFiberPpuSendSignal, "fiber=*0x%1x, numWorker=*0x%2x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_TODO(cellFiberPpuWaitSignal, ""),
   HLE_CHECKED(cellFiberPpuWaitFlag, "eaFlag=*0x%1x, flagValue=%2d", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellFiberPpuGetScheduler, "fiber=*0x%1x, pScheduler=**0x%2x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x3) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuSetPriority, "priority=%1d", cellFiberPpuSetPriority, HLE_LOG_TODO, 0),
   HLE_TODO(cellFiberPpuCheckStackLimit, ""),
   HLE_CHECKED(_cellFiberPpuContextAttributeInitialize, "attr=*0x%1x, sdkVersion=0x%2x", fiber_attribute, HLE_LOG_WARNING, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 3) | HLE_SIZED(128)),
   HLE_CHECKED(cellFiberPpuContextInitialize, "context=*0x%1x, entry=*0x%2x, arg=0x%3x, eaStack=*0x%4x, sizeStack=0x%5x, attr=*0x%6x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0xb) | HLE_ALIGNED(0x1, 4)),
   HLE_CHECKED(cellFiberPpuContextFinalize, "context=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 4)),
   HLE_CHECKED(cellFiberPpuContextRun, "context=*0x%1x, cause=*0x%2x, fiberFrom=**0x%3x, option=*0x%4x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x3) | HLE_ALIGNED(0x1, 4)),
   HLE_CHECKED(cellFiberPpuContextSwitch, "context=*0x%1x, fiberFrom=**0x%2x, option=*0x%3x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 4)),
   HLE_TODO(cellFiberPpuContextSelf, ""),
   HLE_TODO(cellFiberPpuContextReturnToThread, "cause=%1d"),
   HLE_TODO(cellFiberPpuContextCheckStackLimit, ""),
   HLE_CHECKED(cellFiberPpuContextRunScheduler, "scheduler=*0x%1x, arg0=0x%2x, arg1=0x%3x, cause=*0x%4x, fiberFrom=**0x%5x, option=*0x%6x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x9)),
   HLE_CHECKED(cellFiberPpuContextEnterScheduler, "scheduler=*0x%1x, arg0=0x%2x, arg1=0x%3x, fiberFrom=**0x%4x, option=*0x%5x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellFiberPpuSchedulerTraceInitialize, "scheduler=*0x%1x, buffer=*0x%2x, size=0x%3x, mode=0x%4x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x3) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuSchedulerTraceFinalize, "scheduler=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuSchedulerTraceStart, "scheduler=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuSchedulerTraceStop, "scheduler=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(_cellFiberPpuUtilWorkerControlAttributeInitialize, "attr=*0x%1x, sdkVersion=0x%2x", fiber_attribute, HLE_LOG_WARNING, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 3) | HLE_SIZED(384)),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlRunFibers, "control=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlInitialize, "control=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlSetPollingMode, "control=*0x%1x, mode=%2d, timeout=%3d", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlJoinFiber, "control=*0x%1x, fiber=*0x%2x, exitCode=*0x%3x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_TODO(cellFiberPpuUtilWorkerControlDisconnectEventQueue, ""),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlSendSignal, "fiber=*0x%1x, numWorker=*0x%2x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_TODO(cellFiberPpuUtilWorkerControlConnectEventQueueToSpurs, ""),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlFinalize, "control=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlWakeup, "control=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlCreateFiber, "control=*0x%1x, fiber=*0x%2x, entry=*0x%3x, arg=0x%4x, priority=%5d, eaStack=*0x%6x, sizeStack=0x%7x, attr=*0x%8x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlShutdown, "control=*0x%1x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlCheckFlags, "control=*0x%1x, wakingUp=%2d", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7)),
   HLE_CHECKED(cellFiberPpuUtilWorkerControlInitializeWithAttribute, "control=*0x%1x, attr=*0x%2x", fiber_checked, HLE_LOG_TODO, HLE_GIVEN(0x1) | HLE_ALIGNED(0x1, 7))
};

HLE_MODULE(cellFiber, cellFiber_functions);

/* cellSync2: locks, conditions, semaphores and queues for a game's threads
 * of every kind. None works yet: what a game asks is checked, as the console
 * checks it, and attributes are filled in. C89. */

#include <string.h>

#include "../hle_module.h"

#define SYNC2_ERROR_INVAL        0x80410c02u
#define SYNC2_ERROR_NULL_POINTER 0x80410c11u

/* Threads, fibers, and SPURS's tasks, jobs and job queues' jobs */
#define SYNC2_EVERY_THREAD 0x10fu

#define SYNC2_WAITERS_MAX  0x8000u
#define SYNC2_COUNT_MAX    0x7fffffu
#define SYNC2_NAME_SIZE    32u

/* Where in their attributes: those of a mutex and a semaphore begin alike */
#define MUTEX_WAITERS     6u
#define MUTEX_RECURSIVE   8u
#define MUTEX_NAME        10u
#define COND_WAITERS      4u
#define COND_NAME         6u
#define SEMAPHORE_WAITERS 6u
#define SEMAPHORE_NAME    8u
#define QUEUE_ELEMENT     8u
#define QUEUE_DEPTH       12u
#define QUEUE_PUSHERS     16u
#define QUEUE_POPPERS     18u
#define QUEUE_NAME        20u

static uint64_t sync2_checked(const struct hle_caller *call)
{
   return hle_check_args(call, SYNC2_ERROR_NULL_POINTER, 0);
}

static uint64_t sync2_invalid_if(int wrong)
{
   return wrong ? HLE_RESULT(SYNC2_ERROR_INVAL) : 0;
}

/* Attributes begin with the SDK's version, and have a name in them */
static void sync2_attribute(const struct hle_caller *call, uint32_t name_at, const char *name)
{
   const uint32_t attr = HLE_ARG32(call, 0);
   hle_store32(call, attr, HLE_ARG32(call, 1));
   memset(call->hle_memory + attr + name_at, 0, SYNC2_NAME_SIZE);
   strcpy((char*)call->hle_memory + attr + name_at, name);
}

static uint64_t _cellSync2MutexAttributeInitialize(const struct hle_caller *call)
{
   const uint32_t attr  = HLE_ARG32(call, 0);
   const uint64_t wrong = sync2_checked(call);
   if (wrong)
      return wrong;
   sync2_attribute(call, MUTEX_NAME, "CellSync2Mutex");
   hle_store16(call, attr + 4, SYNC2_EVERY_THREAD);
   hle_store16(call, attr + MUTEX_WAITERS, 15);
   call->hle_memory[attr + MUTEX_RECURSIVE] = 0;
   return 0;
}

static uint64_t _cellSync2CondAttributeInitialize(const struct hle_caller *call)
{
   const uint64_t wrong = sync2_checked(call);
   if (wrong)
      return wrong;
   sync2_attribute(call, COND_NAME, "CellSync2Cond");
   hle_store16(call, HLE_ARG32(call, 0) + COND_WAITERS, 15);
   return 0;
}

static uint64_t _cellSync2SemaphoreAttributeInitialize(const struct hle_caller *call)
{
   const uint32_t attr  = HLE_ARG32(call, 0);
   const uint64_t wrong = sync2_checked(call);
   if (wrong)
      return wrong;
   sync2_attribute(call, SEMAPHORE_NAME, "CellSync2Semaphore");
   hle_store16(call, attr + 4, SYNC2_EVERY_THREAD);
   hle_store16(call, attr + SEMAPHORE_WAITERS, 1);
   return 0;
}

static uint64_t _cellSync2QueueAttributeInitialize(const struct hle_caller *call)
{
   const uint32_t attr  = HLE_ARG32(call, 0);
   const uint64_t wrong = sync2_checked(call);
   if (wrong)
      return wrong;
   sync2_attribute(call, QUEUE_NAME, "CellSync2Queue");
   hle_store32(call, attr + 4, SYNC2_EVERY_THREAD);
   hle_store32(call, attr + QUEUE_ELEMENT, 16);
   hle_store32(call, attr + QUEUE_DEPTH, 1024);
   hle_store16(call, attr + QUEUE_PUSHERS, 15);
   hle_store16(call, attr + QUEUE_POPPERS, 15);
   return 0;
}

static uint64_t sync2_mutex_waiters(const struct hle_caller *call)
{
   const uint64_t wrong = sync2_checked(call);
   return wrong ? wrong : sync2_invalid_if(hle_load16(call, HLE_ARG32(call, 0) + MUTEX_WAITERS) > SYNC2_WAITERS_MAX);
}

/* mutex, buffer, attributes: the buffer is for those that wait */
static uint64_t cellSync2MutexInitialize(const struct hle_caller *call)
{
   const uint64_t wrong = sync2_checked(call);
   uint32_t waiters;

   if (wrong)
      return wrong;
   waiters = hle_load16(call, HLE_ARG32(call, 2) + MUTEX_WAITERS);
   if (waiters && !HLE_ARG32(call, 1))
      return HLE_RESULT(SYNC2_ERROR_NULL_POINTER);
   return sync2_invalid_if(waiters > SYNC2_WAITERS_MAX);
}

static int sync2_waiters_wrong(uint32_t waiters)
{
   return !waiters || waiters > SYNC2_WAITERS_MAX;
}

static uint64_t sync2_cond_waiters(const struct hle_caller *call)
{
   const uint64_t wrong = sync2_checked(call);
   return wrong ? wrong : sync2_invalid_if(sync2_waiters_wrong(hle_load16(call, HLE_ARG32(call, 0) + COND_WAITERS)));
}

static uint64_t cellSync2CondInitialize(const struct hle_caller *call)
{
   const uint64_t wrong = sync2_checked(call);
   return wrong ? wrong : sync2_invalid_if(!hle_load16(call, HLE_ARG32(call, 3) + COND_WAITERS));
}

static uint64_t sync2_semaphore_waiters(const struct hle_caller *call)
{
   const uint64_t wrong = sync2_checked(call);
   return wrong ? wrong : sync2_invalid_if(sync2_waiters_wrong(hle_load16(call, HLE_ARG32(call, 0) + SEMAPHORE_WAITERS)));
}

/* semaphore, buffer, what it begins at, attributes: a buffer when more than
 * one can wait, and none when one can */
static uint64_t cellSync2SemaphoreInitialize(const struct hle_caller *call)
{
   const uint32_t buffer = HLE_ARG32(call, 1);
   const int32_t  value  = (int32_t)HLE_ARG32(call, 2);
   const uint64_t wrong  = sync2_checked(call);
   uint32_t waiters;

   if (wrong)
      return wrong;
   waiters = hle_load16(call, HLE_ARG32(call, 3) + SEMAPHORE_WAITERS);
   if (waiters >= 2 && !buffer)
      return HLE_RESULT(SYNC2_ERROR_NULL_POINTER);
   return sync2_invalid_if(value > (int32_t)SYNC2_COUNT_MAX || value < -(int32_t)SYNC2_COUNT_MAX - 1 || !waiters || (waiters == 1 && buffer));
}

static uint64_t sync2_semaphore_count(const struct hle_caller *call)
{
   const uint64_t wrong = sync2_checked(call);
   return wrong ? wrong : sync2_invalid_if(HLE_ARG32(call, 1) > SYNC2_COUNT_MAX);
}

static uint64_t sync2_queue(const struct hle_caller *call, uint32_t attr)
{
   const uint64_t wrong   = sync2_checked(call);
   uint32_t element, depth;

   if (wrong)
      return wrong;
   element = hle_load32(call, attr + QUEUE_ELEMENT);
   depth   = hle_load32(call, attr + QUEUE_DEPTH);
   return sync2_invalid_if(!element || element > 0x4000 || (element & 15) || !depth || depth > 0xfffffffcu
         || hle_load16(call, attr + QUEUE_PUSHERS) > SYNC2_WAITERS_MAX || hle_load16(call, attr + QUEUE_POPPERS) > SYNC2_WAITERS_MAX);
}

static uint64_t sync2_queue_first(const struct hle_caller *call)
{
   return sync2_queue(call, HLE_ARG32(call, 0));
}

static uint64_t sync2_queue_third(const struct hle_caller *call)
{
   return sync2_queue(call, HLE_ARG32(call, 2));
}

static const struct hle_function_info cellSync2_functions[] =
{
   HLE_CHECKED(_cellSync2MutexAttributeInitialize, "attr=*0x%1x, sdkVersion=0x%2x", _cellSync2MutexAttributeInitialize, HLE_LOG_WARNING, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2MutexEstimateBufferSize, "attr=*0x%1x, bufferSize=*0x%2x", sync2_mutex_waiters, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(cellSync2MutexInitialize, "mutex=*0x%1x, buffer=*0x%2x, attr=*0x%3x", cellSync2MutexInitialize, HLE_LOG_TODO, HLE_GIVEN(0x5)),
   HLE_CHECKED(cellSync2MutexFinalize, "mutex=*0x%1x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2MutexLock, "mutex=*0x%1x, config=*0x%2x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2MutexTryLock, "mutex=*0x%1x, config=*0x%2x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2MutexUnlock, "mutex=*0x%1x, config=*0x%2x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(_cellSync2CondAttributeInitialize, "attr=*0x%1x, sdkVersion=0x%2x", _cellSync2CondAttributeInitialize, HLE_LOG_WARNING, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2CondEstimateBufferSize, "attr=*0x%1x, bufferSize=*0x%2x", sync2_cond_waiters, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(cellSync2CondInitialize, "cond=*0x%1x, mutex=*0x%2x, buffer=*0x%3x, attr=*0x%4x", cellSync2CondInitialize, HLE_LOG_TODO, HLE_GIVEN(0xf)),
   HLE_CHECKED(cellSync2CondFinalize, "cond=*0x%1x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2CondWait, "cond=*0x%1x, config=*0x%2x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2CondSignal, "cond=*0x%1x, config=*0x%2x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2CondSignalAll, "cond=*0x%1x, config=*0x%2x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(_cellSync2SemaphoreAttributeInitialize, "attr=*0x%1x, sdkVersion=0x%2x", _cellSync2SemaphoreAttributeInitialize, HLE_LOG_WARNING, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2SemaphoreEstimateBufferSize, "attr=*0x%1x, bufferSize=*0x%2x", sync2_semaphore_waiters, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(cellSync2SemaphoreInitialize, "semaphore=*0x%1x, buffer=*0x%2x, initialValue=0x%3x, attr=*0x%4x", cellSync2SemaphoreInitialize, HLE_LOG_TODO, HLE_GIVEN(0x9)),
   HLE_CHECKED(cellSync2SemaphoreFinalize, "semaphore=*0x%1x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2SemaphoreAcquire, "semaphore=*0x%1x, count=0x%2x, config=*0x%3x", sync2_semaphore_count, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2SemaphoreTryAcquire, "semaphore=*0x%1x, count=0x%2x, config=*0x%3x", sync2_semaphore_count, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2SemaphoreRelease, "semaphore=*0x%1x, count=0x%2x, config=*0x%3x", sync2_semaphore_count, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2SemaphoreGetCount, "semaphore=*0x%1x, count=*0x%2x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(_cellSync2QueueAttributeInitialize, "attr=*0x%1x, sdkVersion=0x%2x", _cellSync2QueueAttributeInitialize, HLE_LOG_WARNING, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2QueueEstimateBufferSize, "attr=*0x%1x, bufferSize=*0x%2x", sync2_queue_first, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(cellSync2QueueInitialize, "queue=*0x%1x, buffer=*0x%2x, attr=*0x%3x", sync2_queue_third, HLE_LOG_TODO, HLE_GIVEN(0x7)),
   HLE_CHECKED(cellSync2QueueFinalize, "queue=*0x%1x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x1)),
   HLE_CHECKED(cellSync2QueuePush, "queue=*0x%1x, data=*0x%2x, config=*0x%3x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(cellSync2QueueTryPush, "queue=*0x%1x, data=**0x%2x, numData=0x%3x, config=*0x%4x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(cellSync2QueuePop, "queue=*0x%1x, buffer=*0x%2x, config=*0x%3x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(cellSync2QueueTryPop, "queue=*0x%1x, buffer=*0x%2x, config=*0x%3x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(cellSync2QueueGetSize, "queue=*0x%1x, size=*0x%2x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x3)),
   HLE_CHECKED(cellSync2QueueGetDepth, "queue=*0x%1x, depth=*0x%2x", sync2_checked, HLE_LOG_TODO, HLE_GIVEN(0x3))
};

/* How each kind of thread waits and is woken, for a game to hand to the calls
 * above: a CellSync2CallerThreadType is 32 bytes, a CellSync2Notifier 16.
 * They are there, and empty */
static uint32_t s_sync2_variables[6];

static const struct hle_variable_info cellSync2_variables[] =
{
   { "gCellSync2CallerThreadTypePpuThread", 32, 16, &s_sync2_variables[0] },
   { "gCellSync2NotifierPpuThread", 16, 16, &s_sync2_variables[1] },
   { "gCellSync2CallerThreadTypePpuFiber", 32, 16, &s_sync2_variables[2] },
   { "gCellSync2NotifierPpuFiber", 16, 16, &s_sync2_variables[3] },
   { "gCellSync2NotifierSpursTask", 16, 16, &s_sync2_variables[4] },
   { "gCellSync2NotifierSpursJobQueueJob", 16, 16, &s_sync2_variables[5] }
};

HLE_MODULE_VARIABLES(cellSync2, cellSync2_functions, cellSync2_variables);

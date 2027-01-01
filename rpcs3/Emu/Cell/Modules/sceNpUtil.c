/* sceNpUtil: how fast the network is. No test is made, the result is fixed:
 * one is running for 100 ms of the console's time from its start, or until
 * it is given up. That is one word - no thread, nothing waited for. C89. */

#include <retro_atomic.h>

#include "../hle_module.h"

#define NP_ERROR_NOT_INITIALIZED     0x8002aa01u
#define NP_ERROR_ALREADY_INITIALIZED 0x8002aa02u

#define NP_TEST_RUNNING  1
#define NP_TEST_FINISHED 2
#define NP_TEST_US       100000u

/* 0: no test; else the time it started at, above one bit: it was given up */
static retro_atomic_64_t s_np_util_test;

static void np_util_reset(void)
{
   retro_atomic_store_release_64(&s_np_util_test, 0);
}

static uint64_t sceNpUtilBandwidthTestInitStart(const struct hle_caller *call)
{
   uint64_t now = hle_guest_time();
   (void)call;
   if (!now)
      now = 1;
   return retro_atomic_cas_64(&s_np_util_test, 0, (int64_t)(now << 1)) ? 0 : HLE_RESULT(NP_ERROR_ALREADY_INITIALIZED);
}

static uint64_t sceNpUtilBandwidthTestGetStatus(const struct hle_caller *call)
{
   const uint64_t test = (uint64_t)retro_atomic_load_acquire_64(&s_np_util_test);
   (void)call;
   if (!test)
      return HLE_RESULT(NP_ERROR_NOT_INITIALIZED);
   return (test & 1) || hle_guest_time() - (test >> 1) > NP_TEST_US ? NP_TEST_FINISHED : NP_TEST_RUNNING;
}

static uint64_t sceNpUtilBandwidthTestShutdown(const struct hle_caller *call)
{
   const uint32_t result = HLE_ARG32(call, 0);

   if (!retro_atomic_exchange_64(&s_np_util_test, 0))
      return HLE_RESULT(NP_ERROR_NOT_INITIALIZED);

   if (result)
   {
      /* 100 million bits a second, up and down, as a double is written */
      const uint64_t speed = ((uint64_t)0x4197D784u << 32);
      hle_store64(call, result, speed);
      hle_store64(call, result + 8, speed);
      hle_store64(call, result + 16, 0);
   }
   return 0;
}

static uint64_t sceNpUtilBandwidthTestAbort(const struct hle_caller *call)
{
   int64_t test;
   (void)call;

   while ((test = retro_atomic_load_acquire_64(&s_np_util_test)) != 0)
      if (retro_atomic_cas_64(&s_np_util_test, test, test | 1))
         return 0;
   return HLE_RESULT(NP_ERROR_NOT_INITIALIZED);
}

static const struct hle_function_info sceNpUtil_functions[] =
{
   HLE_FUNC(sceNpUtilBandwidthTestInitStart, "prio=%1u, stack=%2u", HLE_LOG_WARNING),
   HLE_FUNC(sceNpUtilBandwidthTestShutdown, "result=*0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(sceNpUtilBandwidthTestGetStatus, "", HLE_LOG_NOTICE),
   HLE_FUNC(sceNpUtilBandwidthTestAbort, "", HLE_LOG_TODO)
};

HLE_MODULE_STATE(sceNpUtil, sceNpUtil_functions, np_util_reset);

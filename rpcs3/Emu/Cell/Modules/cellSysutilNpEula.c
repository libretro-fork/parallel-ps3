/* cellSysutilNpEula: whether the user has agreed to what a game's makers
 * want agreed to. Always so, and nothing is shown. C89. */

#include <retro_atomic.h>

#include "../hle_module.h"

#define EULA_ERROR_INVALID_ARGUMENT    0x8002e501u
#define EULA_ERROR_NOT_INITIALIZED     0x8002e502u
#define EULA_ERROR_ALREADY_INITIALIZED 0x8002e503u

#define EULA_UNKNOWN          0
#define EULA_ALREADY_ACCEPTED 2
#define EULA_ABORTED          4

/* What the game will be told, and whether it is still to be */
static retro_atomic_int_t s_eula_status;
static retro_atomic_int_t s_eula_asked;

static void eula_reset(void)
{
   retro_atomic_store_release_int(&s_eula_status, EULA_UNKNOWN);
   retro_atomic_store_release_int(&s_eula_asked, 0);
}

/* args: the game's callback, its argument */
static int32_t eula_answer(struct ppu_thread *thread, const uint64_t *args)
{
   uint64_t told[4];
   told[0] = (uint64_t)retro_atomic_load_acquire_int(&s_eula_status);
   told[1] = 0;
   told[2] = 1;      /* the version */
   told[3] = args[1];
   hle_guest_call(thread, (uint32_t)args[0], told, 4);
   retro_atomic_store_release_int(&s_eula_asked, 0);
   return 0;
}

static uint64_t sceNpEulaCheckEulaStatus(const struct hle_caller *call)
{
   uint64_t args[2];

   if (!HLE_ARG32(call, 0) || !HLE_ARG32(call, 3))
      return HLE_RESULT(EULA_ERROR_INVALID_ARGUMENT);
   if (!retro_atomic_cas_int(&s_eula_asked, 0, 1))
      return HLE_RESULT(EULA_ERROR_ALREADY_INITIALIZED);

   retro_atomic_store_release_int(&s_eula_status, EULA_ALREADY_ACCEPTED);
   args[0] = HLE_ARG32(call, 3);
   args[1] = HLE_ARG32(call, 4);
   hle_sysutil_callback(eula_answer, args, 2);
   return 0;
}

static uint64_t sceNpEulaAbort(const struct hle_caller *call)
{
   (void)call;
   if (!retro_atomic_load_acquire_int(&s_eula_asked))
      return HLE_RESULT(EULA_ERROR_NOT_INITIALIZED);
   /* There is nothing shown to take away: only the answer is another */
   retro_atomic_store_release_int(&s_eula_status, EULA_ABORTED);
   return 0;
}

/* Seen in Resistance 3 and Uncharted 2. What its callback is told is not
 * known, and it is not called */
static uint64_t sceNpEulaShowCurrentEula(const struct hle_caller *call)
{
   if (!HLE_ARG32(call, 0) || !HLE_ARG32(call, 2))
      return HLE_RESULT(EULA_ERROR_INVALID_ARGUMENT);
   return retro_atomic_load_acquire_int(&s_eula_asked) ? HLE_RESULT(EULA_ERROR_ALREADY_INITIALIZED) : 0;
}

static const struct hle_function_info cellSysutilNpEula_functions[] =
{
   HLE_FUNC(sceNpEulaCheckEulaStatus, "communicationId=*0x%1x, arg2=0x%2x, arg3=0x%3lx, cbFunc=*0x%4x, cbFuncArg=*0x%5x", HLE_LOG_WARNING),
   HLE_FUNC(sceNpEulaAbort, "", HLE_LOG_WARNING),
   HLE_FUNC(sceNpEulaShowCurrentEula, "communicationId=*0x%1x, arg2=0x%2lx, cbFunc=*0x%3x, cbFuncArg=*0x%4x", HLE_LOG_TODO)
};

HLE_MODULE_STATE(cellSysutilNpEula, cellSysutilNpEula_functions, eula_reset);

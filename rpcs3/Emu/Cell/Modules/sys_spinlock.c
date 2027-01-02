/* sys_spinlock, a part of sysPrxForUser: the console's spinlock, a word of
 * the game's own that is 0 when nobody has it. The game may give it back with
 * a plain store of its own, so it is the game's to go round on. C89. */

#include "../hle_module.h"
#include "../../Memory/guest_atomic.h"

#define SPINLOCK_TAKEN 0xabadcafeu
#define SPINLOCK_EBUSY 0x8001000au

#define SPINLOCK_WORD (call->hle_memory + HLE_ARG32(call, 0))

static int spinlock_take(uint8_t *word)
{
   return !guest_atomic_load_be32(word) && !guest_atomic_exchange_be32(word, SPINLOCK_TAKEN);
}

static uint64_t sys_spinlock_initialize(const struct hle_caller *call)
{
   if (guest_atomic_load_be32(SPINLOCK_WORD))
      guest_atomic_store_be32(SPINLOCK_WORD, 0);
   return 0;
}

static uint64_t sys_spinlock_lock(const struct hle_caller *call)
{
   while (!spinlock_take(SPINLOCK_WORD))
      if (hle_thread_stopped(call->hle_thread))
         break;
   return 0;
}

static uint64_t sys_spinlock_trylock(const struct hle_caller *call)
{
   return spinlock_take(SPINLOCK_WORD) ? 0 : HLE_RESULT(SPINLOCK_EBUSY);
}

static uint64_t sys_spinlock_unlock(const struct hle_caller *call)
{
   guest_atomic_store_be32(SPINLOCK_WORD, 0);
   return 0;
}

static const struct hle_function_info sys_spinlock_functions[] =
{
   HLE_FUNC_VOID(sys_spinlock_initialize, "lock=*0x%1x", HLE_LOG_TRACE),
   HLE_FUNC(sys_spinlock_lock, "lock=*0x%1x", HLE_LOG_TRACE),
   HLE_FUNC(sys_spinlock_trylock, "lock=*0x%1x", HLE_LOG_TRACE),
   HLE_FUNC_VOID(sys_spinlock_unlock, "lock=*0x%1x", HLE_LOG_TRACE)
};

HLE_MODULE_PART(sysPrxForUser, sys_spinlock, sys_spinlock_functions);

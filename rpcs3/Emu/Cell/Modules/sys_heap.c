/* sys_heap, a part of sysPrxForUser: the console's heaps. A heap is a number
 * here; what is taken from it is the game's memory in pages. C89. */

#include "../hle_module.h"
#include "hle_handles.h"

#define HEAP_HANDLES 1023u
#define HEAP_PAGE    0x10000u

static retro_atomic_int_t       s_heap_slots[HEAP_HANDLES];
static retro_atomic_int_t       s_heap_next;
static const struct hle_handles s_heap_handles = { s_heap_slots, HEAP_HANDLES, &s_heap_next };

static void heap_reset(void)
{
   uint32_t i;
   for (i = 0; i < HEAP_HANDLES; i++)
      retro_atomic_store_release_int(&s_heap_slots[i], 0);
   retro_atomic_store_release_int(&s_heap_next, 0);
}

static uint64_t _sys_heap_create_heap(const struct hle_caller *call)
{
   const uint32_t heap = hle_handles_take(&s_heap_handles);
   (void)call;
   if (heap)
      hle_handles_name(&s_heap_handles, heap);
   return heap;
}

static uint64_t _sys_heap_delete_heap(const struct hle_caller *call)
{
   const uint32_t heap = HLE_ARG32(call, 0);
   if (hle_handles_close(&s_heap_handles, heap) && hle_handles_leave(&s_heap_handles, heap))
      hle_handles_free(&s_heap_handles, heap);
   return 0;
}

static uint64_t _sys_heap_malloc(const struct hle_caller *call)
{
   return hle_memory_alloc(HLE_ARG32(call, 1), HEAP_PAGE);
}

static uint64_t _sys_heap_memalign(const struct hle_caller *call)
{
   const uint32_t align = HLE_ARG32(call, 1);
   return hle_memory_alloc(HLE_ARG32(call, 2), align > HEAP_PAGE ? align : HEAP_PAGE);
}

static uint64_t _sys_heap_free(const struct hle_caller *call)
{
   hle_memory_free(HLE_ARG32(call, 1));
   return 0;
}

static const struct hle_function_info sys_heap_functions[] =
{
   HLE_FUNC(_sys_heap_create_heap, "name=%1s, arg2=0x%2x, arg3=0x%3x, arg4=0x%4x", HLE_LOG_WARNING),
   HLE_FUNC(_sys_heap_delete_heap, "heap=0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(_sys_heap_malloc, "heap=0x%1x, size=0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(_sys_heap_memalign, "heap=0x%1x, align=0x%2x, size=0x%3x", HLE_LOG_WARNING),
   HLE_FUNC(_sys_heap_free, "heap=0x%1x, addr=0x%2x", HLE_LOG_WARNING),
   HLE_TODO(_sys_heap_alloc_heap_memory, ""),
   HLE_TODO(_sys_heap_get_mallinfo, ""),
   HLE_TODO(_sys_heap_get_total_free_size, ""),
   HLE_TODO(_sys_heap_stats, "")
};

HLE_MODULE_PART_STATE(sysPrxForUser, sys_heap, sys_heap_functions, heap_reset);

/* The megabytes the RSX was given: see shared_memory.h. C89. */

#include "shared_memory.h"

/* None, from the start */
retro_atomic_int_t rsx_shared_memory_given[RSX_SHARED_MEMORY_DIRECT >> 20];

void rsx_shared_memory_give(uint32_t address)
{
   if (address < RSX_SHARED_MEMORY_DIRECT)
      retro_atomic_store_release_int(&rsx_shared_memory_given[address >> 20], 1);
}

/* Which megabytes of the console's memory were ever given to the RSX (IO
 * mapped), for as long as the core runs. The RSX has no address for the
 * others: a processor thread that writes there need not keep the RSX out,
 * and the renderer watches no page of theirs.
 *
 * A megabyte is entered before the RSX can have its address and never taken
 * out, so that a thread is told "no" only of memory the RSX was not given.
 * Any thread asks, with no lock. C89. */

#ifndef RSX_SHARED_MEMORY_H
#define RSX_SHARED_MEMORY_H

#include <boolean.h>
#include <stdint.h>

#include <retro_atomic.h>
#include <retro_inline.h>

#ifdef __cplusplus
extern "C" {
#endif

/* From here on an address is not only looked up in the IO map: the labels,
 * the reports, the driver's data and the RSX's own memory */
#define RSX_SHARED_MEMORY_DIRECT 0x40000000u
/* The RSX's own memory, which no reservation is kept on */
#define RSX_SHARED_MEMORY_LOCAL  0xc0000000u

extern retro_atomic_int_t rsx_shared_memory_given[RSX_SHARED_MEMORY_DIRECT >> 20];

/* That megabyte (an address in it) is about to be mapped */
void rsx_shared_memory_give(uint32_t address);

/* Whether the RSX could get at that address */
static INLINE bool rsx_shared_memory_has(uint32_t address)
{
   return address >= RSX_SHARED_MEMORY_DIRECT ||
      retro_atomic_load_acquire_int(&rsx_shared_memory_given[address >> 20]) != 0;
}

/* Whether a thread takes the RSX's lock for a reservation there, with the
 * setting that says to at all */
static INLINE bool rsx_shared_memory_locks(bool accurate, uint32_t address)
{
   return accurate && address < RSX_SHARED_MEMORY_LOCAL && rsx_shared_memory_has(address);
}

#ifdef __cplusplus
}
#endif

#endif

/* Rows of a picture in memory that the console keeps in tiles. What the RSX
 * writes to such a region goes to other places of it than the address says
 * - to spread it over the banks of the memory - and whoever reads that
 * memory without the RSX, the game's own code, finds it there.
 *
 * Thirty-two bytes always stay together, so that is how much is moved at
 * once.
 *
 * C89. */

#ifndef RSX_TILED_ROWS_H
#define RSX_TILED_ROWS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_tiled_region
{
   void    *tiled_memory;    /* where its first byte is here */
   uint32_t tiled_address;   /* and in the console's memory */
   uint32_t tiled_size;
   uint32_t tiled_pitch;     /* bytes from one row to the next: a multiple of 256 */
   uint32_t tiled_bank;
};

/* rows of row_size bytes that start at offset (as the address says) in the
 * region, from or to rows row_pitch bytes apart. What is not in the region
 * is left out. */
void rsx_tiled_rows_write(const struct rsx_tiled_region *region, uint32_t offset,
      const void *rows, uint32_t row_pitch, uint32_t row_size, uint32_t count);
void rsx_tiled_rows_read(const struct rsx_tiled_region *region, uint32_t offset,
      void *rows, uint32_t row_pitch, uint32_t row_size, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif

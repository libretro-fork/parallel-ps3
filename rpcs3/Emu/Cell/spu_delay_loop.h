/* Loops in which an SPU's program does nothing but wait for its decrementer
 * to have moved on by so much: read it, take that from what it was, and once
 * more while it is not enough. An SPU with nothing to do is in one most of
 * the time, between two looks at a queue.
 *
 * C89. */

#ifndef SPU_DELAY_LOOP_H
#define SPU_DELAY_LOOP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct spu_delay_loop
{
   uint32_t delay_base;         /* the register with what the decrementer was */
   uint32_t delay_limit;        /* the register it is held to; 128: delay_value instead */
   uint32_t delay_value;
   uint32_t delay_past;         /* 1: it has to be more than that; 0: that is enough */
};

/* Whether the instruction at index of count, in the host's byte order, reads
 * the decrementer for such a loop, which is all in those given. Neither of
 * the registers is written in it. */
int spu_delay_loop_at(const uint32_t *code, uint32_t count, uint32_t index,
      struct spu_delay_loop *loop);

#ifdef __cplusplus
}
#endif

#endif

#ifndef RPCS3_EMU_CELL_SPU_FLOW_H
#define RPCS3_EMU_CELL_SPU_FLOW_H

/* What is known of each register where a block of an SPU program begins,
 * from what the blocks in front of it leave there: for the analyser
 * (SPUCommonRecompiler.cpp, reg_state_t).
 *
 * The ways to a block are walked backwards, each as often as a loop in it
 * asks for, and what they bring is merged. The walk only depends on which
 * block follows which, so what goes along it is not the values: it is a
 * number for each register, and only where two numbers differ are the
 * values looked at. A value nothing is known of has its number made of
 * what it is told apart by, and takes no memory.
 *
 * Memory is kept from one program to the next. One thread at a time. C89. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SPU_FLOW_REGS 132u        /* the registers, and four of the MFC */
#define SPU_FLOW_LAST 0x40000u    /* the end of local storage */
#define SPU_FLOW_NO   0xFFFFFFFFu

enum
{
   SPU_FLOW_CONST = 1,            /* it is a number: flow_value */
   SPU_FLOW_MASK  = 2,            /* some of its bits are known */
   SPU_FLOW_REL   = 4,
   SPU_FLOW_NULL  = 8             /* not written in the block */
};

/* reg_state_t, as it is in memory */
struct spu_flow_value
{
   uint32_t flow_flags;
   uint32_t flow_value;
   uint32_t flow_tag;             /* what an unknown one is told apart by, */
   uint32_t flow_ones;
   uint32_t flow_zeroes;
   uint32_t flow_origin;          /* and by where it is from */
   uint8_t  flow_instruction;
};

struct spu_flow;

/* NULL without memory. One of NULL can be freed */
struct spu_flow *spu_flow_new(void);
void spu_flow_free(struct spu_flow *flow);

/* Another program */
void spu_flow_reset(struct spu_flow *flow);

/* A block at @pc and its number, SPU_FLOW_NO without memory. @own: what it
 * leaves in the registers, SPU_FLOW_NULL where that is what was there; lent
 * until the next reset. What is there when nothing leads to it has the tags
 * from @first_tag on. @known: nothing of what leads to it counts */
uint32_t spu_flow_block(struct spu_flow *flow, uint32_t pc, const struct spu_flow_value *own, uint32_t first_tag, int known);

/* The block at @from leads to block @block. In the order they are to be
 * merged in, all of a block's in a row. 0: without memory */
int spu_flow_lead(struct spu_flow *flow, uint32_t block, uint32_t from);

/* All blocks, in the order they came. @tag: the last tag given out, counted
 * on. 0: without memory, or one leads there that is no block */
int spu_flow_solve(struct spu_flow *flow, uint32_t *tag);

/* The number of the block at @pc, SPU_FLOW_NO when there is none */
uint32_t spu_flow_find(const struct spu_flow *flow, uint32_t pc);

/* What is in the registers where a block begins, never SPU_FLOW_NULL */
void spu_flow_begin(const struct spu_flow *flow, uint32_t block, struct spu_flow_value *to);

/* Whether it leaves a number in one of them that is @value in the bits of
 * @mask */
int spu_flow_leaves(const struct spu_flow *flow, uint32_t block, uint32_t value, uint32_t mask);

#ifdef __cplusplus
}
#endif

#endif

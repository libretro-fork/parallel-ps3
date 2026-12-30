/* SPU code as functions of the core's own code generator (Emu/CPU/cg_ir.h),
 * straight from its instructions: what SPULLVMRecompiler makes, without LLVM
 * in between. What it does not know it says, and the program goes the other
 * way. C89. */

#ifndef SPU_CG_H
#define SPU_CG_H

#include <stddef.h>
#include <stdint.h>

#include "../CPU/cg_ir.h"
#include "../CPU/cg_object.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SPU_CG_REGS     132      /* 128, and what a DMA command is made of: */
#define SPU_CG_EAL      128
#define SPU_CG_LSA      129
#define SPU_CG_TAG      130
#define SPU_CG_SIZE     131

/* Where a register's value in a block comes from, when that is no block of
 * the same chunk: from before it, or (above that) from more than one */
#define SPU_CG_BEFORE   0x40000u

/* What is known of the CPU by its name, and the settings that decide which
 * code is made */
#define SPU_CG_FMA          1u
#define SPU_CG_AVX          2u
#define SPU_CG_AVX512       4u
#define SPU_CG_AVX512_ICL   8u
#define SPU_CG_GFNI         0x10u
#define SPU_CG_VNNI         0x20u
#define SPU_CG_FAST_PERMB2  0x40u
#define SPU_CG_EXACT_DFMA   0x80u
#define SPU_CG_EXACT_CHECK  0x100u  /* the code is compared, not its sum */
#define SPU_CG_EXACT_DMA    0x200u
#define SPU_CG_SAVE_ANYWHERE 0x400u /* the registers have to be in memory wherever it can wait */
#define SPU_CG_WHOLE        0x800u /* programs of more than one function: block sizes from mega */
#define SPU_CG_LOOSE        0x1000u /* floats as the processor has them */
#define SPU_CG_RELAXED      0x2000u /* and estimates of its own: with that one */
#define SPU_CG_ACCURATE     0x4000u /* floats as an SPU has them, with neither of those */
#define SPU_CG_UNCHECKED    0x8000u /* the code is taken to be what it was */
#define SPU_CG_SAYS_WHERE   0x10000u /* which block it is in, to SPU_CG_AT_WHERE: for who measures */
#define SPU_CG_ASKS_DMA     0x20000u /* DMA commands are all somebody else's, who keeps count of them */

/* Fields of spu_thread */
enum spu_cg_field
{
   SPU_CG_AT_PC, SPU_CG_AT_MIRROR, SPU_CG_AT_STATE, SPU_CG_AT_COUNTER, SPU_CG_AT_FAILURE, SPU_CG_AT_GPR, SPU_CG_AT_UNSAVABLE,
   SPU_CG_AT_MEMORY,
   SPU_CG_AT_MFC_CMD, SPU_CG_AT_MFC_TAG, SPU_CG_AT_MFC_SIZE, SPU_CG_AT_MFC_LSA, SPU_CG_AT_MFC_EAL,
   SPU_CG_AT_QUEUED, SPU_CG_AT_QUEUE, SPU_CG_AT_FENCE, SPU_CG_AT_BARRIER, SPU_CG_AT_LAST_FADDR,
   SPU_CG_AT_SRR0, SPU_CG_AT_TAG_STAT, SPU_CG_AT_TAG_MASK, SPU_CG_AT_TAG_UPD, SPU_CG_AT_ATOMIC_STAT,
   SPU_CG_AT_STALL_STAT, SPU_CG_AT_STALL_MASK, SPU_CG_AT_SNR1, SPU_CG_AT_SNR2, SPU_CG_AT_IN_MBOX, SPU_CG_AT_OUT_MBOX,
   SPU_CG_AT_OUT_INTR_MBOX, SPU_CG_AT_EVENTS, SPU_CG_AT_INTERRUPTS, SPU_CG_AT_THREAD_TYPE,
   SPU_CG_AT_DEC_START, SPU_CG_AT_DEC_VALUE, SPU_CG_AT_DEC_FROZEN, SPU_CG_AT_WHERE,
   SPU_CG_AT_COUNT
};

/* What it calls, by these names */
enum spu_cg_host
{
   SPU_CG_ESCAPE, SPU_CG_DISPATCH, SPU_CG_DISPATCHER, SPU_CG_CHECK_STATE, SPU_CG_SYSCALL, SPU_CG_UNKNOWN,
   SPU_CG_READ_CHANNEL, SPU_CG_READ_IN_MBOX, SPU_CG_READ_DEC, SPU_CG_READ_DEC_DELAY, SPU_CG_READ_EVENTS,
   SPU_CG_READ_COUNT, SPU_CG_GET_EVENTS, SPU_CG_WRITE_CHANNEL, SPU_CG_LIST_UNSTALL, SPU_CG_MFC_CMD,
   SPU_CG_MFC_CMD_SAVEABLE, SPU_CG_MEMCPY, SPU_CG_TIME, SPU_CG_CHECK_INTERRUPTS,
   SPU_CG_WAIT_CHANNEL, SPU_CG_WAIT_IN_MBOX, SPU_CG_PUTLLC16, SPU_CG_FMA_F64,
   SPU_CG_CODE_BASE,              /* (not one to call: where all code is counted from) */
   SPU_CG_HOST_COUNT
};
extern const char *const spu_cg_host_names[SPU_CG_HOST_COUNT];

/* What the analyser can have found at an instruction */
enum spu_cg_pattern
{
   SPU_CG_NOTHING,
   SPU_CG_WAITS,                  /* a channel's count, in a loop that waits for one */
   SPU_CG_WRITES_16,              /* a PUTLLC that changes 16 bytes at most: struct spu_cg_writes */
   SPU_CG_NOT_HERE                /* what this does not do */
};

/* Where those 16 bytes are in local storage */
enum spu_cg_where { SPU_CG_THERE, SPU_CG_FROM_PC, SPU_CG_FROM_REG, SPU_CG_FROM_REGS };
struct spu_cg_writes
{
   uint32_t wr_where;             /* enum spu_cg_where */
   uint32_t wr_offset;
   uint32_t wr_reg, wr_reg2;
   uint32_t wr_only_at;           /* only for a program that is there; 0: for any */
   uint32_t wr_info;              /* for who is called */
};

/* What the analyser knows of a block. All of it is lent */
struct spu_cg_info
{
   const uint32_t *inf_preds;     /* the blocks that lead to it */
   const uint32_t *inf_origin;    /* for each of SPU_CG_REGS: a block's address, SPU_CG_BEFORE or more */
   uint32_t        preds_count;
};

struct spu_cg_input
{
   const uint32_t *code;          /* as it is in memory; 0 where there is none of it */
   uint32_t code_count;           /* words */
   uint32_t lower;                /* where that is */
   uint32_t entry;                /* and where it is begun */
   const char *name;              /* the program's, which its functions begin with */
   size_t   name_length;
   const char *chunk_name;        /* and what the names of its chunks end with */
   size_t   chunk_name_length;
   uint32_t where[2];             /* with SPU_CG_SAYS_WHERE: 64 bits, the lower 32 first, 14 of which are the block's */

   unsigned int flags;
   unsigned int has;              /* CG_HAS_, CG_WINDOWS */
   uint32_t at[SPU_CG_AT_COUNT];
   uint32_t command_size;         /* of one in the queue, and in it: */
   uint32_t cmd_tag, cmd_size, cmd_lsa, cmd_eal;
   const uint32_t *lut_frest;     /* 32 words */
   const uint32_t *lut_frsqest;   /* 64 */

   void *user;
   /* What of a block there is at addr; 0: none */
   int (*block)(void *user, uint32_t addr, struct spu_cg_info *info);
   /* Whether a block begins at addr: 1; and a chunk: 2 */
   int (*begins)(void *user, uint32_t addr);
   /* Whether the instruction at pos leads to the block at addr */
   int (*leads)(void *user, uint32_t addr, uint32_t pos);
   /* How many places the one at pos leads to, and they, which are lent */
   uint32_t (*targets)(void *user, uint32_t pos, const uint32_t **to);
   /* enum spu_cg_pattern, and writes for that */
   int (*pattern)(void *user, uint32_t pos, struct spu_cg_writes *writes);
};

struct spu_cg;

/* The memory of all of it, used again for the next program */
struct spu_cg *spu_cg_new(void);
void spu_cg_free(struct spu_cg *p);

/* All functions of a program, whose names go to object. 0: something is in
 * it that this does not do, or no memory */
int spu_cg_translate(struct spu_cg *p, struct cg_object *object, const struct spu_cg_input *in);

/* They, in turn: how many, each, and its name in object */
uint32_t            spu_cg_count(const struct spu_cg *p);
struct cg_function *spu_cg_function(struct spu_cg *p, uint32_t number, uint32_t *symbol, int *inside);

/* How many places it leaves to that are only known as it runs: the names
 * are the program's, "-pp-" and the number */
uint32_t spu_cg_patchpoints(const struct spu_cg *p);
/* Whether it calls that one, enum spu_cg_host */
int      spu_cg_calls(const struct spu_cg *p, int host);

#ifdef __cplusplus
}
#endif

#endif

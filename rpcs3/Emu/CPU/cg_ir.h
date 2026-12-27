/* A small code generator for what the recompilers make: functions in single
 * assignment form, to machine code. No optimizer; it folds what an
 * instruction of the processor can do at once. So far whole numbers and
 * addresses only.
 *
 * What it cannot do it says, and the function is left to LLVM.
 *
 * All memory is the function's and is used again for the next one. C89. */

#ifndef CG_IR_H
#define CG_IR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum cg_type { CG_VOID, CG_I1, CG_I8, CG_I16, CG_I32, CG_I64 };

enum cg_op
{
   CG_CONST,      /* the number a | b << 32, no bits above its type */
   CG_ARG,        /* argument a */
   CG_ADD, CG_SUB, CG_MUL, CG_AND, CG_OR, CG_XOR,
   CG_SHL, CG_LSHR, CG_ASHR,
   CG_UDIV, CG_SDIV,
   CG_ZEXT, CG_SEXT, CG_TRUNC,
   CG_BSWAP, CG_CTLZ,
   CG_ICMP,       /* a, b; aux: enum cg_cond */
   CG_SELECT,     /* a ? b : c */
   CG_LOAD,       /* at a */
   CG_STORE,      /* b to a; type: b's */
   CG_ATOMIC_OR,  /* b into a; gives nothing */
   CG_FENCE,      /* of everything before with everything after */
   CG_CALL,       /* a: symbol, or CG_NO and b: the address; c, count: arguments */
   CG_PHI,        /* c, count: pairs of block and value */
   CG_BR,         /* to block a */
   CG_CONDBR,     /* a ? block b : block c */
   CG_RET         /* a, or CG_NO */
};

/* As the processor numbers them */
enum cg_cond
{
   CG_ULT = 2, CG_UGE, CG_EQ, CG_NE, CG_ULE, CG_UGT,
   CG_SLT = 12, CG_SGE, CG_SLE, CG_SGT
};

/* Who calls, or is called */
enum cg_convention
{
   CG_CALL_C,     /* as the system's C compiler does */
   CG_CALL_GHC    /* arguments in registers a C function keeps; keeps none */
};

#define CG_NO 0xFFFFFFFFu

/* Of a CG_CALL: the last thing the function does, and nothing comes back */
#define CG_TAIL 1u

struct cg_ins
{
   uint8_t  ins_op;
   uint8_t  ins_type;
   uint8_t  ins_aux;      /* cg_cond; of a call its convention */
   uint8_t  ins_flags;
   uint32_t ins_a;
   uint32_t ins_b;
   uint32_t ins_c;
   uint32_t ins_count;
};

struct cg_block
{
   uint32_t block_first;  /* instructions from here */
   uint32_t block_end;    /* to before here */
};

/* A place in the code where the address of a symbol goes: 4 bytes, counted
 * from reloc_at, with -4 added */
struct cg_reloc
{
   uint32_t reloc_at;
   uint32_t reloc_symbol;
};

struct cg_function
{
   struct cg_ins   *ins;
   struct cg_block *blocks;
   uint32_t        *lists;       /* arguments of calls, pairs of phis */
   struct cg_reloc *relocs;
   void            *work;        /* the generator's */
   uint32_t         ins_size,    ins_room;
   uint32_t         blocks_size, blocks_room;
   uint32_t         lists_size,  lists_room;
   uint32_t         relocs_size, relocs_room;
   size_t           work_room;
   int              convention;  /* of the function itself */
   int              failed;      /* no memory */
};

/* What the processor has, and the system */
#define CG_HAS_MOVBE 1u
#define CG_HAS_BMI2  2u
#define CG_HAS_LZCNT 4u
#define CG_WINDOWS   8u

void cg_init(struct cg_function *f);
void cg_free(struct cg_function *f);

/* Empty, for the next function */
void cg_reset(struct cg_function *f, int convention);

/* Blocks are made first and filled in any order, one after the other: the
 * first is where the function begins */
uint32_t cg_block_new(struct cg_function *f);
void     cg_block_begin(struct cg_function *f, uint32_t block);
void     cg_block_finish(struct cg_function *f, uint32_t block);

/* An instruction, which is also the value it gives */
uint32_t cg_add(struct cg_function *f, int op, int type, uint32_t a, uint32_t b, uint32_t c);
uint32_t cg_const(struct cg_function *f, int type, uint64_t number);
uint32_t cg_call(struct cg_function *f, int type, int convention, unsigned int flags,
      uint32_t symbol, uint32_t address, const uint32_t *args, uint32_t count);

/* With room for count pairs, which cg_phi_set fills */
uint32_t cg_phi(struct cg_function *f, int type, uint32_t count);
void     cg_phi_set(struct cg_function *f, uint32_t phi, uint32_t at, uint32_t block, uint32_t value);

/* The machine code to code, which has this much room. How many bytes it is
 * (when that is more than room it is not whole), or 0: not something this
 * can do */
size_t cg_x64_compile(struct cg_function *f, unsigned int has, uint8_t *code, size_t room);

#ifdef __cplusplus
}
#endif

#endif

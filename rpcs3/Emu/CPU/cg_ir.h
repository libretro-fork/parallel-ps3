/* A small code generator for what the recompilers make: functions in single
 * assignment form, to machine code. No optimizer; it folds what an
 * instruction of the processor can do at once. Whole numbers, addresses,
 * floating point and vectors.
 *
 * What it cannot do it says.
 *
 * All memory is the function's and is used again for the next one. C89. */

#ifndef CG_IR_H
#define CG_IR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum cg_type
{
   CG_VOID, CG_I1, CG_I8, CG_I16, CG_I32, CG_I64,
   /* The first of a vector register, the rest of it anything */
   CG_F32, CG_F64,
   /* 128 and 256 bits: what is in them is the instruction's to know. What
    * is true or false of each part is all of its bits, set or not */
   CG_V128, CG_V256
};

enum cg_op
{
   CG_CONST,      /* the number a | b << 32, no bits above its type */
   CG_ARG,        /* argument a */
   CG_ADD, CG_SUB, CG_MUL, CG_AND, CG_OR, CG_XOR,
   CG_SHL, CG_LSHR, CG_ASHR,
   CG_ROTL,       /* a turned to the left by b, of which only as much counts as a is
                   * wide. 32 and 64 bits only */
   CG_UDIV, CG_SDIV,
   CG_UMULH,      /* the upper half of a * b. 64 bits only */
   CG_ZEXT, CG_SEXT, CG_TRUNC,
   CG_BSWAP, CG_CTLZ,
   CG_ICMP,       /* a, b; aux: enum cg_cond */
   CG_FCMP,       /* a, b, two CG_F32 or CG_F64; aux: enum cg_fcond */
   CG_SELECT,     /* a ? b : c */
   CG_LOAD,       /* at a */
   CG_STORE,      /* b to a; type: b's */
   CG_ATOMIC_OR,  /* b into a; gives nothing */
   CG_FENCE,      /* of everything before with everything after */
   CG_CALL,       /* (arguments: whole numbers, or 3 at the most of CG_F64 and CG_F32)
                   * a: symbol, or CG_NO and b: the address; c, count: arguments */
   CG_PHI,        /* c, count: pairs of block and value */
   CG_BR,         /* to block a */
   CG_CONDBR,     /* a ? block b : block c */
   CG_RET,        /* a, or CG_NO */

   CG_VCONST,     /* c: four words, the lowest first */
   CG_V1,         /* of a; aux: enum cg_v1 */
   CG_V2,         /* of a and b; aux: enum cg_v2 */
   CG_VSHIFT,     /* a by the number b; aux: enum cg_vshift */
   CG_VINSERT,    /* a, with b (a whole number) as one of its parts; aux: enum cg_vinsert + which */
   CG_VPART,      /* one of a's parts, a whole number; aux: as CG_VINSERT */
   CG_VX,         /* a, b and c; aux: enum cg_vx, count: the number it has */
   CG_VTABLE,     /* for each 32 bits of a, 0-31, that one of the 32 words at c */
   CG_FMA,        /* a * b + c, rounded once; aux: 0 of 64, 1 of 32 bits */
   CG_VBLEND,     /* a ? b : c for each byte, all of whose bits in a are the same; aux 1: only
                   * the highest of them counts, which is for CG_HAS_AVX */
   CG_VSHUF,      /* each byte one of a's or b's, or 0: cg_vshuf */
   CG_VTEST,      /* whether all bits of a are 0; aux 1: whether all are 1 */
   CG_DATA        /* the address of words that do not change: c, count: them. aux 1: they are
                   * pairs of a symbol, whose address is there, and 0 */
};

/* As the processor numbers them */
enum cg_cond
{
   CG_ULT = 2, CG_UGE, CG_EQ, CG_NE, CG_ULE, CG_UGT,
   CG_SLT = 12, CG_SGE, CG_SLE, CG_SGT
};

/* O: and both are numbers. U: or one is not */
enum cg_fcond
{
   CG_F_OGT, CG_F_OGE, CG_F_ULT, CG_F_ULE, CG_F_UNO, CG_F_ORD, CG_F_ONE, CG_F_UEQ, CG_F_OEQ, CG_F_UNE
};

enum cg_v1
{
   CG_F32_F64, CG_F64_F32, CG_4F32_4F64, CG_4F64_4F32,
   CG_4I32_4F32, CG_4F32_4I32,             /* towards 0; 0x80000000 for what does not fit */
   CG_SQRT_F32, CG_SQRT_F64, CG_SQRT_4F32,
   CG_NEAR_INV_4F32, CG_NEAR_INV_SQRT_4F32, /* 1 / it and 1 / its root, as near as this processor's are */
   CG_NEAR_4F32, CG_FLOOR_4F32, CG_CEIL_4F32, CG_TRUNC_4F32,
   CG_NEAR_F64, CG_FLOOR_F64, CG_CEIL_F64, CG_TRUNC_F64, CG_NEG_4F64,
   CG_I8_I16, CG_I16_I32, CG_I32_I64,      /* of the lower half, with their sign; CG_V256: of all of it */
   CG_2F32_2F64, CG_2F64_2F32,             /* the lower half, from and to; the upper is 0 */
   CG_LOWER_V256, CG_UPPER_V256,           /* a half of 256 bits */
   /* From and to other registers */
   CG_BITS_I32_F32, CG_BITS_I64_F64, CG_BITS_F32_I32, CG_BITS_F64_I64,
   CG_I64_F64, CG_F64_I32, CG_F64_I64,
   CG_SIGNS_16I8, CG_SIGNS_4F32, CG_SIGNS_2F64, /* the highest bit of each */
   CG_V1_COUNT
};

/* Whole numbers by how wide each is; X is all of it. Those up to CG_MAX_U32
 * are also there for CG_V256 */
enum cg_v2
{
   CG_ADD_8, CG_ADD_16, CG_ADD_32, CG_ADD_64, CG_SUB_8, CG_SUB_16, CG_SUB_32, CG_SUB_64,
   CG_MUL_16, CG_MUL_32, CG_AND_X, CG_ANDNOT_X /* not a, and b */, CG_OR_X, CG_XOR_X,
   CG_ADDS_S8, CG_ADDS_S16, CG_ADDS_U8, CG_ADDS_U16, CG_SUBS_S8, CG_SUBS_S16, CG_SUBS_U8, CG_SUBS_U16,
   CG_EQ_8, CG_EQ_16, CG_EQ_32, CG_EQ_64, CG_GT_S8, CG_GT_S16, CG_GT_S32, CG_GT_S64,
   CG_MIN_S8, CG_MIN_S16, CG_MIN_S32, CG_MIN_U8, CG_MIN_U16, CG_MIN_U32,
   CG_MAX_S8, CG_MAX_S16, CG_MAX_S32, CG_MAX_U8, CG_MAX_U16, CG_MAX_U32,
   CG_BYTES,                               /* the bytes of a that b says; 0 where its highest bit is set */
   CG_WORDS,                               /* the ones of 32 bits of a that the lowest 2 of b say */
   CG_SHL_32, CG_LSHR_32, CG_ASHR_32,      /* each by its own; 0 or its sign from 32 on */
   CG_JOIN_V256,                           /* a the lower half, b the upper */
   CG_PACKS_S16,                           /* the 16 bits of a, then b, as 8 bits as near as there are */
   CG_PACKUS_S16, CG_PACKS_S32, CG_PACKUS_S32, /* the same: without a sign; 32 as 16 bits, and that without one */
   CG_MADD_S16,                            /* of each two products of 16 bits the sum */
   CG_AVG_U8, CG_AVG_U16,                  /* (a + b + 1) / 2 */
   CG_FADD_4F32, CG_FSUB_4F32, CG_FMUL_4F32, CG_FDIV_4F32,
   CG_FADD_4F64, CG_FSUB_4F64, CG_FMUL_4F64, CG_FDIV_4F64,
   CG_FADD_2F64, CG_FSUB_2F64, CG_FMUL_2F64, CG_FDIV_2F64,
   CG_FADD_F32, CG_FSUB_F32, CG_FMUL_F32, CG_FDIV_F32,
   CG_FADD_F64, CG_FSUB_F64, CG_FMUL_F64, CG_FDIV_F64,
   CG_FMIN_2F64,                           /* (also for CG_V256) b when one is not a number */
   /* CG_FCMP's conditions, and the four that are those turned around */
   CG_OGT_4F32, CG_OGE_4F32, CG_ULT_4F32, CG_ULE_4F32, CG_UNO_4F32, CG_ORD_4F32,
   CG_ONE_4F32, CG_UEQ_4F32, CG_OEQ_4F32, CG_UNE_4F32,
   CG_OLT_4F32, CG_OLE_4F32, CG_UGT_4F32, CG_UGE_4F32,
   CG_V2_COUNT
};

/* All by the same number, less than how wide they are */
enum cg_vshift
{
   CG_LSHR_16_ALL, CG_ASHR_16_ALL, CG_SHL_16_ALL, CG_LSHR_32_ALL, CG_ASHR_32_ALL, CG_SHL_32_ALL,
   CG_LSHR_64_ALL, CG_SHL_64_ALL,
   CG_LSHR_BYTES, CG_SHL_BYTES             /* all of it, by a number of bytes */
};

/* What only some processors have, for who knows that it is there. As the
 * instruction is; b and c can be CG_NO. For CG_V128, the first also CG_V256 */
enum cg_vx
{
   CG_VX_PERMB,            /* the bytes of b by the numbers in a: CG_HAS_VBMI */
   CG_VX_PERMB_LOW,        /* the same of 32 bytes b, by 16 numbers */
   CG_VX_PERMB2,           /* of b and c */
   CG_VX_RANGE_4F32,       /* CG_HAS_AVX512 */
   CG_VX_FIXUP_4F32,       /* a, by what b is and the table c */
   CG_VX_SAD_U8,
   CG_VX_LZCNT_32,         /* of a */
   CG_VX_4F32_4U32,        /* of a; what is not in it is all ones */
   CG_VX_4U32_4F32,        /* of a */
   CG_VX_AFFINE,           /* CG_HAS_GFNI */
   CG_VX_DOT_U8S8,         /* a + b * c: CG_HAS_VNNI or CG_HAS_AVXVNNI */
   CG_VX_COUNT
};

/* How wide the part of a CG_VINSERT or a CG_VPART is */
enum cg_vinsert
{
   CG_PART_8 = 0, CG_PART_16 = 16, CG_PART_32 = 32, CG_PART_64 = 48
};

#define CG_ZERO 0x80
#define CG_ANY  0xFF

/* Who calls, or is called */
enum cg_convention
{
   CG_CALL_C,     /* as the system's C compiler does */
   CG_CALL_GHC,   /* arguments in registers a C function keeps; keeps none */
   CG_CALL_KEEPS  /* one argument, where a C function has it: keeps all, vectors
                   * too, but for that and R11 */
};

#define CG_NO 0xFFFFFFFFu

/* Of a CG_CALL: the last thing the function does, and nothing comes back */
#define CG_TAIL 1u
/* of a CG_CONDBR: the way to one of them is seldom taken */
#define CG_RARE_B 1u
#define CG_RARE_C 2u
/* ins_aux of a CG_CONST: nobody uses it, something was there */
#define CG_NOTHING 1u
/* Of a CG_LOAD and a CG_STORE: to be done, as often as it is there and where
 * it is; */
#define CG_MEM_VOLATILE 1u
/* and what kind of memory it is, 1 to 3, two of which are never the same
 * place, or 0 when that is not known. Of 1 and 2 all that is asked for is
 * there, whether it is to be read or not */
#define CG_MEM_KIND(flags) ((flags) >> 1 & 3u)
#define CG_MEM_KIND_IS(kind) ((kind) << 1)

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
 * from reloc_at, with -4 added; or with reloc_whole all 8 of it */
struct cg_reloc
{
   uint32_t reloc_at;
   uint32_t reloc_symbol;
   uint32_t reloc_whole;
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
   int              checked;     /* by cg_optimize, which left it good: not again */
};

/* What the processor has, and the system */
#define CG_HAS_MOVBE 1u
#define CG_HAS_BMI2  2u
#define CG_HAS_LZCNT 4u
#define CG_WINDOWS   8u
/* Each of these with the ones before it. Without the first there are no
 * vectors, nor floating point; CG_V256, CG_SHL_32, CG_LSHR_32 and CG_ASHR_32
 * are for the last, CG_GT_S64 and CG_WORDS from the second on */
#define CG_HAS_SSE41 16u
#define CG_HAS_AVX   32u
#define CG_HAS_AVX2  64u
#define CG_HAS_FMA   128u    /* with CG_HAS_AVX */
/* With CG_HAS_AVX2. The first is F, CD, BW, DQ and VL, and there for
 * CG_VTABLE and the next two */
#define CG_HAS_AVX512  0x100u
#define CG_HAS_VBMI    0x200u
#define CG_HAS_VNNI    0x400u
#define CG_HAS_AVXVNNI 0x800u
#define CG_HAS_GFNI    0x1000u
/* CG_SHL_32, CG_LSHR_32 and CG_ASHR_32 without the rest of CG_HAS_AVX2 */
#define CG_HAS_EACH    0x2000u
/* What there is of these with cg_a64_compile */
#define CG_ARM64 (CG_HAS_SSE41 | CG_HAS_AVX | CG_HAS_FMA | CG_HAS_EACH)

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
/* size bytes to be read, and nothing else: their address */
uint32_t cg_data(struct cg_function *f, const void *bytes, size_t size);
/* The same of the addresses of count symbols, 8 bytes each: cg_data_symbol
 * says which */
uint32_t cg_data_symbols(struct cg_function *f, uint32_t count);
void     cg_data_symbol(struct cg_function *f, uint32_t data, uint32_t at, uint32_t symbol);
/* A number of a vector register's: words is four, or as many as its type has */
uint32_t cg_vconst(struct cg_function *f, int type, const uint32_t *words);
/* bytes: for each its number in a (0-15) or b (16-31), CG_ZERO or CG_ANY. b
 * can be CG_NO */
uint32_t cg_vshuf(struct cg_function *f, uint32_t a, uint32_t b, const uint8_t *bytes);
uint32_t cg_vx(struct cg_function *f, int op, int type, uint32_t a, uint32_t b, uint32_t c, uint32_t number);
uint32_t cg_vtable(struct cg_function *f, uint32_t a, const uint32_t *words);
/* The operations with an aux */
uint32_t cg_add_aux(struct cg_function *f, int op, int aux, int type, uint32_t a, uint32_t b, uint32_t c);
uint32_t cg_call(struct cg_function *f, int type, int convention, unsigned int flags,
      uint32_t symbol, uint32_t address, const uint32_t *args, uint32_t count);

/* With room for count pairs, which cg_phi_set fills */
uint32_t cg_phi(struct cg_function *f, int type, uint32_t count);
void     cg_phi_set(struct cg_function *f, uint32_t phi, uint32_t at, uint32_t block, uint32_t value);

/* Room for count more words in the lists, from where: CG_NO when there is no
 * memory */
uint32_t cg_list_room(struct cg_function *f, uint32_t count);

/* What of an instruction are values: 1 for ins_a, 2 for ins_b, 4 for ins_c.
 * Its list, if it has one of values, is not among them */
unsigned int cg_values(const struct cg_ins *ins);
/* The same at once for most: 8 there is one that has to be looked at */
extern const uint8_t cg_value_rows[256];
#define CG_VALUES(ins) (cg_value_rows[(ins)->ins_op] & 8u ? cg_values(ins) : cg_value_rows[(ins)->ins_op])

/* What an instruction, which need not be one of f's, gives of 128 bits: four
 * words. 0: that is not known, or not worked out here */
int cg_fold_vector(const struct cg_function *f, const struct cg_ins *ins, uint32_t *words);

/* Whether all it says is there: values, blocks and how each of those ends */
int cg_check(const struct cg_function *f);

/* Takes out what is done twice, or for nothing. Values keep their numbers. A
 * float made longer and short again is as it was, which one that is no number
 * would not be. 0: no memory, or it is not good, and is as it was */
int cg_optimize(struct cg_function *f);

/* Leaves out every CG_NOTHING, puts the blocks into the order the code is
 * best in, and what is the same each time a loop goes around in front of
 * that. All values get new numbers. For a function as cg_x64_compile found it
 * good, which is who calls it. 0: no memory, or a value or block there is
 * not */
int cg_order(struct cg_function *f);

/* The machine code to code, which has this much room. How many bytes it is
 * (when that is more than room it is not whole), or 0: not something this
 * can do */
size_t cg_x64_compile(struct cg_function *f, unsigned int has, uint8_t *code, size_t room);

/* The same for ARM64. A cg_reloc that is not whole is there where a B or BL
 * has 26 bits for it. No CG_V256, CG_VX or CG_VTABLE */
size_t cg_a64_compile(struct cg_function *f, uint8_t *code, size_t room);

#ifdef __cplusplus
}
#endif

#endif

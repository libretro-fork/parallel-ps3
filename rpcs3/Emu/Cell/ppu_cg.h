/* PPU code as functions of the core's own code generator (Emu/CPU/cg_ir.h),
 * straight from its instructions. C89. */

#ifndef PPU_CG_H
#define PPU_CG_H

#include <stddef.h>
#include <stdint.h>

#include "../CPU/cg_ir.h"
#include "../CPU/cg_object.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the CPU has beside `has`, and the settings that decide which code is
 * made */
#define PPU_CG_FMA          1u    /* a vector's a * c + b is rounded once */
#define PPU_CG_AVX512       2u
#define PPU_CG_AVX512_ICL   4u
#define PPU_CG_FAST_PERMB2  8u
#define PPU_CG_EXACT_DFMA   0x10u
#define PPU_CG_RESERVE_LOOP 0x20u /* whole reservation loops, by the interpreter */
#define PPU_CG_EXACT_DCBZ   0x40u
#define PPU_CG_FIX_VNAN     0x80u
#define PPU_CG_DAZ_FTZ      0x100u
#define PPU_CG_SAT          0x200u /* somebody asks for VSCR.SAT */

struct ppu_cg_reloc
{
   uint32_t rel_at;     /* where the instruction is, from code on */
   uint32_t rel_type;
};

struct ppu_cg_input
{
   const uint8_t *code;       /* as the PPU has it */
   uint32_t code_size;        /* bytes */
   uint32_t code_after;       /* and bytes that are there after them */
   uint32_t addr;             /* where it is, from seg_base on */
   int      relocatable;      /* its segment is somewhere else each time */
   uint32_t seg_base;         /* 0 when it is not */
   uint32_t seg_first;        /* the code there is: from here */
   uint32_t seg_last;         /* to here */
   const struct ppu_cg_reloc *relocs; /* in their order */
   uint32_t relocs_count;

   unsigned int flags;
   unsigned int has;          /* CG_HAS_, CG_WINDOWS */

   uint32_t ctx_state;        /* in ppu_thread */
   uint32_t ctx_gpr;
   uint32_t state_wait;       /* cpu_flag::wait */
   uint32_t state_leave;      /* the ones that end what it is doing */
   uint64_t exec_seg_offset;  /* vm::g_exec_addr_seg_offset */

   void *user;
   /* Whether what is around addr looks like it is for a device */
   int (*may_be_mmio)(void *user, uint32_t addr);
   /* The same of an offset, to be read or written */
   int (*mmio_offset)(void *user, uint32_t offset, int write);
   /* The name of what does a syscall, its length */
   size_t (*syscall_name)(void *user, uint32_t number, char *name, size_t room);
   /* Something is to be filled in, at bytes after code, that nothing here
    * knows of: it is left as it is. Can be NULL */
   void (*rel_unused)(void *user, uint32_t at, uint32_t type);
};

/* 0: no memory, or it is no code */
int ppu_cg_translate(struct cg_function *f, struct cg_object *object, const struct ppu_cg_input *in);

/* void __resolve_symbols(exec, seg0): puts the functions at these addresses,
 * as in their names, to where calls to an address look for them */
int ppu_cg_resolver(struct cg_function *f, struct cg_object *object, const struct ppu_cg_input *in,
      const uint32_t *addrs, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif

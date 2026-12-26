/* The console's vertex and fragment programs as their instructions lie in
 * memory: how long one is and what is in it, a number to find it by, and
 * whether two are the same. Instructions are of four words.
 *
 * C89. */

#ifndef RSX_PROGRAM_UCODE_H
#define RSX_PROGRAM_UCODE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- fragment programs ----
 * In the order the console has their bytes in. A constant takes the place of
 * the instruction after the one that uses it: it is no part of what the
 * program is, and is left out of the number and of the comparison. */

struct rsx_fp_ucode
{
   uint64_t fp_hash;               /* rsx_fp_ucode_hash of it */
   uint32_t fp_start;              /* bytes of nothing before it */
   uint32_t fp_length;             /* and of itself, with its constants */
   uint32_t fp_constants_length;   /* those of the constants */
   uint16_t fp_textures;           /* the texture units it reads */
   uint16_t fp_textures_bx2;       /* those it reads as 2x - 1 */
   uint8_t  fp_packs;              /* it has pack or unpack instructions */
   uint8_t  fp_branches;           /* it has loops, conditions or calls */
   uint8_t  fp_nothing;            /* it does nothing */
};

/* What is at ucode, up to the instruction that says it is the last: all of
 * it in one pass */
void rsx_fp_ucode_look(const void *ucode, struct rsx_fp_ucode *fp);

uint64_t rsx_fp_ucode_hash(const void *ucode, uint32_t length);

/* length is that of both */
int rsx_fp_ucode_same(const void *a, const void *b, uint32_t length);

/* The constants at those offsets of the program, one after another as the
 * host has floats; with sanitize, 0 for what is no number. to is only
 * written. */
void rsx_fp_ucode_constants(float *to, const void *ucode,
      const uint32_t *offsets, size_t count, int sanitize);

/* ---- vertex programs ---- */

#define RSX_VP_UCODE_MAX   544
#define RSX_VP_UCODE_WORDS (RSX_VP_UCODE_MAX / 32)

struct rsx_vp_ucode
{
   uint64_t vp_hash;               /* rsx_vp_ucode_hash of what is written */
   uint32_t vp_first;              /* the first and the last instruction that is used */
   uint32_t vp_last;
   uint32_t vp_textures;           /* the texture units it reads */
   uint32_t vp_inputs;             /* the attributes; the first always */
   uint32_t vp_used[RSX_VP_UCODE_WORDS];    /* a bit for each instruction, from the first that is used on */
   uint32_t vp_jumps[RSX_VP_UCODE_WORDS];   /* where it branches to, so too */
   int      vp_branches;
   int      vp_loops;              /* it came by the same place again, which may be a loop */
   int      vp_stray_return;       /* a return with no call */
   int      vp_unresolved;         /* a branch to where nothing is used: 1 and that place, from the first */
};

/* What of the RSX_VP_UCODE_MAX instructions at ucode the program uses that
 * begins at entry, and those from the first to the last in to (which has
 * room for all): with branches made relative to the first, and nothing where
 * one is not used. 0 when it goes where there are none. */
int rsx_vp_ucode_look(const uint32_t *ucode, uint32_t entry, uint32_t *to,
      struct rsx_vp_ucode *vp);

/* Of count instructions, those that are not used being nothing. */
uint64_t rsx_vp_ucode_hash(const uint32_t *ucode, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif

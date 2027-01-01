#ifndef RSX_FP_PATCH_H__
#define RSX_FP_PATCH_H__

/* Game patches for the renderer: values put in a fragment program's
 * constants as they are uploaded, so a game's shader pass can be turned
 * off, weakened or retuned while the game's shaders and data stay as they
 * are. The rules come from the patches turned on in the Patch Manager (the
 * rsx_ entry types of Utilities/patch_db.h): the set is made again whenever
 * those change, and a program's rules are worked out again at its next
 * upload, so a change shows at once. One thread makes the sets (the
 * frontend's); the renderer's threads read them; lock-free.
 *
 * A rule names a program by a 64-bit hash of its instructions (the values
 * in its constants left out), or any program; a constant by its byte
 * offset in the program, or by the value of its components; and what is
 * done to the components it names. C89. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a rule does to a component */
#define RSX_FP_SET 0 /* the value */
#define RSX_FP_MUL 1 /* times the value */
#define RSX_FP_RES 2 /* times the value over the resolution scale (100 / %) */

/* The offset of rules matching constants by value */
#define RSX_FP_BY_VALUE 0xffffu

/* A new set of rules: the rules added until the commit, which makes it the
 * one the renderer uses (an empty one drops them all) */
void rsx_fp_patch_begin(void);
void rsx_fp_patch_commit(void);

/* Where the next rules apply: a program's hash, 0 for any; their match
 * value for constants matched by value (a component matches when it is
 * the value or minus it) */
void rsx_fp_patch_program(uint64_t hash);
void rsx_fp_patch_match(float value);

/* A rule: @op on the components @mask (bit 0 x .. bit 3 w) of the constant
 * at @offset, or of those matching. One the same as an earlier one is not
 * added again. Returns 0 when the table is full. */
int rsx_fp_patch_add(unsigned op, unsigned offset, unsigned mask, float value);

/* Every shadow map sample, in every program, filtered over @n by @n
 * hardware-filtered samples a texel of the map apart (2 or 3; 0 or 1 for
 * the game's own): for the set being made. Changes the programs' code, so
 * the renderer makes them again (a program's key holds it). */
void rsx_fp_patch_shadow_filter(unsigned n);

/* The committed set's: 0, 2 or 3 */
unsigned rsx_fp_patch_shadow_filter_now(void);

/* The hash of a fragment program, its constants' values left out */
uint64_t rsx_fp_patch_hash(const void *ucode, size_t length);

/* What the rules do to one program, worked out once, when it is made */
#define RSX_FP_PATCH_MAX_ACTIONS 16

struct rsx_fp_action
{
   uint32_t offset; /* of the constant */
   uint8_t op;
   uint8_t mask;
   float value;
};

struct rsx_fp_actions
{
   int generation; /* of the set they were worked out from */
   unsigned count;
   struct rsx_fp_action a[RSX_FP_PATCH_MAX_ACTIONS];
};

void rsx_fp_patch_actions(const void *ucode, size_t length, struct rsx_fp_actions *out);

/* The same again when the set changed since: at an upload, with the
 * program's ucode */
void rsx_fp_patch_refresh(const void *ucode, size_t length, struct rsx_fp_actions *actions);

/* Applies them to the constants as uploaded: @count of them, constant c at
 * offset @offsets[c] of @ucode and at @constants[c * 4]. Those the actions
 * change are worked out from the ucode and written again: @constants is not
 * read, as it can be memory that is slow to read (the GPU's). */
void rsx_fp_patch_apply(const struct rsx_fp_actions *actions, const void *ucode,
      const uint32_t *offsets, size_t count, float *constants, unsigned resolution_percent);

#ifdef __cplusplus
}
#endif

#endif

#ifndef SOULS_SHADERS_H__
#define SOULS_SHADERS_H__

/* Enhancements for Dark Souls and Demon's Souls by their full-screen
 * passes (the engine's Filter shaders): each is known by its fragment
 * program's instructions, and a chosen enhancement changes the values the
 * game wrote into its constants as they are uploaded - depth of field,
 * camera blur, the vignette and colour grade off, bloom stronger or weaker.
 * The game's shaders and data are not changed, and another game's shader is
 * never one of these: it is told by a 64-bit hash of its instructions.
 *
 * The table of known shaders (souls_shaders_table.h) is made from the
 * games' shader archives by tools/souls_shaders_table.py. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The enhancements, as the core options set them */
#define SOULS_DOF_OFF          1u
#define SOULS_CAMERA_BLUR_OFF  2u
#define SOULS_VIGNETTE_OFF     4u
#define SOULS_GRADE_OFF        8u

/* Which are on (SOULS_*), and bloom's strength in percent (100 = the
 * game's); read as each draw uploads its constants */
void souls_shaders_set(unsigned flags, unsigned bloom_percent);

struct souls_shader;

/* The known shader whose instructions these are (@ucode as in the RSX's
 * memory, @length its bytes), or NULL: embedded constants are left out of
 * the hash, as they are the values the game writes per draw */
const struct souls_shader *souls_shader_find(const void *ucode, size_t length);

/* Changes @constants (four floats each, uploaded for @shader) as the
 * enhancements that are on say: @offsets gives each constant's byte offset in
 * the program, as the decompiler numbered them */
void souls_shader_apply(const struct souls_shader *shader,
      const uint32_t *offsets, size_t count, float *constants);

/* The hash souls_shader_find goes by (for the table's maker and tests) */
uint64_t souls_shader_hash(const void *ucode, size_t length);

#ifdef __cplusplus
}
#endif

#endif

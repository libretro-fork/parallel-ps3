/* Enhancements for Dark Souls and Demon's Souls by their full-screen
 * passes (souls_shaders.h). Lock-free: the options are two words, written
 * by the core options and read by the renderer. */

#include "souls_shaders.h"

#include <string.h>

#include <retro_atomic.h>

/* What an override does to one constant */
#define SOULS_SET   0
#define SOULS_SCALE 1 /* by bloom's strength */

struct souls_override
{
   uint16_t offset;   /* the constant's byte offset in the program */
   uint8_t  feature;  /* SOULS_*, or 0 for bloom */
   uint8_t  op;       /* SOULS_SET or SOULS_SCALE */
   uint8_t  mask;     /* the components it changes: bit 0 = x ... bit 3 = w */
   float    value[4]; /* for SOULS_SET */
};

struct souls_shader
{
   uint32_t hash_hi; /* the hash in two halves: C89 has no 64-bit literals */
   uint32_t hash_lo;
   const char *name;
   const struct souls_override *overrides;
   unsigned count;
};

#include "souls_shaders_table.h"

static retro_atomic_int_t s_flags;
static retro_atomic_int_t s_bloom = 100;

void souls_shaders_set(unsigned flags, unsigned bloom_percent)
{
   retro_atomic_store_release_int(&s_flags, (int)flags);
   retro_atomic_store_release_int(&s_bloom, (int)bloom_percent);
}

/* A fragment instruction's source words name a constant (the next 16 bytes)
 * when a source's register type is 2; the words are stored half-swapped */
static uint32_t souls_word(const unsigned char *p)
{
   const uint32_t be = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
   return (be << 16) | (be >> 16);
}

uint64_t souls_shader_hash(const void *ucode, size_t length)
{
   const unsigned char *p = (const unsigned char*)ucode;
   uint64_t h = ((uint64_t)0xcbf29ce4u << 32) | 0x84222325u;
   const uint64_t prime = ((uint64_t)0x100u << 32) | 0x1b3u;
   size_t i = 0;

   while (i + 16 <= length)
   {
      size_t k;
      const int constant = (souls_word(p + i + 4) & 3) == 2
         || (souls_word(p + i + 8) & 3) == 2 || (souls_word(p + i + 12) & 3) == 2;

      for (k = 0; k < 16; k++)
      {
         h ^= p[i + k];
         h *= prime;
      }

      i += constant ? 32 : 16;
   }

   return h;
}

const struct souls_shader *souls_shader_find(const void *ucode, size_t length)
{
   const uint64_t h = souls_shader_hash(ucode, length);
   size_t i;

   for (i = 0; i < sizeof(s_souls_shaders) / sizeof(s_souls_shaders[0]); i++)
   {
      if (s_souls_shaders[i].hash_hi == (uint32_t)(h >> 32)
            && s_souls_shaders[i].hash_lo == (uint32_t)h)
         return &s_souls_shaders[i];
   }

   return NULL;
}

void souls_shader_apply(const struct souls_shader *shader,
      const uint32_t *offsets, size_t count, float *constants)
{
   const unsigned flags = (unsigned)retro_atomic_load_acquire_int(&s_flags);
   const int bloom = retro_atomic_load_acquire_int(&s_bloom);
   unsigned o;

   if (!flags && bloom == 100)
      return;

   for (o = 0; o < shader->count; o++)
   {
      const struct souls_override *ov = &shader->overrides[o];
      size_t c;

      if (ov->feature ? !(flags & ov->feature) : bloom == 100)
         continue;

      for (c = 0; c < count; c++)
      {
         unsigned k;

         if (offsets[c] != ov->offset)
            continue;

         for (k = 0; k < 4; k++)
         {
            if (!(ov->mask & (1u << k)))
               continue;

            if (ov->op == SOULS_SCALE)
               constants[c * 4 + k] *= (float)bloom / 100.0f;
            else
               constants[c * 4 + k] = ov->value[k];
         }
      }
   }
}

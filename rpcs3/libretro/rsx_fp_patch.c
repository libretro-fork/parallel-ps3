/* Game patches for the renderer (rsx_fp_patch.h). The sets of rules lie one
 * after the other in a ring; a committed set is never written again until
 * the ring comes round to it, many sets later, and is published by one
 * word (its start and count) and a generation. */

#include "rsx_fp_patch.h"

#include <string.h>

#include <retro_atomic.h>

#define RSX_FP_PATCH_RING 4096
#define RSX_FP_PATCH_MAX_SET 512

struct rsx_fp_rule
{
   uint32_t hash_hi;
   uint32_t hash_lo;
   float match;
   float value;
   uint16_t offset;
   uint8_t op;
   uint8_t mask;
};

static struct rsx_fp_rule s_rules[RSX_FP_PATCH_RING];
static retro_atomic_int_t s_set;        /* start << 16 | count */
static retro_atomic_int_t s_generation; /* moved on by every commit */
static retro_atomic_int_t s_shadow_filter;

/* The writer's: the set being made, and where the next rules go */
static int s_start;
static int s_count;
static uint64_t s_program;
static float s_match;
static int s_next_shadow_filter;

void rsx_fp_patch_begin(void)
{
   const int set = retro_atomic_load_acquire_int(&s_set);
   s_start = (set >> 16) + (set & 0xffff);
   if (s_start + RSX_FP_PATCH_MAX_SET > RSX_FP_PATCH_RING)
      s_start = 0;
   s_count = 0;
   s_program = 0;
   s_match = 0.0f;
   s_next_shadow_filter = 0;
}

void rsx_fp_patch_commit(void)
{
   retro_atomic_store_release_int(&s_set, (s_start << 16) | s_count);
   retro_atomic_store_release_int(&s_shadow_filter, s_next_shadow_filter);
   retro_atomic_store_release_int(&s_generation,
         retro_atomic_load_acquire_int(&s_generation) + 1);
}

void rsx_fp_patch_program(uint64_t hash)
{
   s_program = hash;
}

void rsx_fp_patch_match(float value)
{
   s_match = value;
}

void rsx_fp_patch_shadow_filter(unsigned n)
{
   s_next_shadow_filter = n >= 2 ? (n > 3 ? 3 : (int)n) : 0;
}

unsigned rsx_fp_patch_shadow_filter_now(void)
{
   return (unsigned)retro_atomic_load_acquire_int(&s_shadow_filter);
}

int rsx_fp_patch_add(unsigned op, unsigned offset, unsigned mask, float value)
{
   struct rsx_fp_rule *rules = &s_rules[s_start];
   const int n = s_count;
   struct rsx_fp_rule r;
   int i;

   memset(&r, 0, sizeof(r));
   r.hash_hi = (uint32_t)(s_program >> 32);
   r.hash_lo = (uint32_t)s_program;
   r.match = offset == RSX_FP_BY_VALUE ? s_match : 0.0f;
   r.value = value;
   r.offset = (uint16_t)offset;
   r.op = (uint8_t)op;
   r.mask = (uint8_t)(mask & 0xf);

   for (i = 0; i < n; i++)
   {
      if (!memcmp(&rules[i], &r, sizeof(r)))
         return 1;
   }
   if (n >= RSX_FP_PATCH_MAX_SET)
      return 0;

   rules[n] = r;
   s_count = n + 1;
   return 1;
}

/* A fragment instruction's words are stored half-swapped big-endian; its
 * source words name a constant (the next 16 bytes) by register type 2 */
static uint32_t rsx_fp_word(const unsigned char *p)
{
   const uint32_t be = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
   return (be << 16) | (be >> 16);
}

static int rsx_fp_has_constant(const unsigned char *p)
{
   return (rsx_fp_word(p + 4) & 3) == 2 || (rsx_fp_word(p + 8) & 3) == 2
      || (rsx_fp_word(p + 12) & 3) == 2;
}

uint64_t rsx_fp_patch_hash(const void *ucode, size_t length)
{
   const unsigned char *p = (const unsigned char*)ucode;
   const uint64_t prime = ((uint64_t)0x100u << 32) | 0x1b3u;
   uint64_t h = ((uint64_t)0xcbf29ce4u << 32) | 0x84222325u;
   size_t i = 0;

   while (i + 16 <= length)
   {
      size_t k;

      for (k = 0; k < 16; k++)
      {
         h ^= p[i + k];
         h *= prime;
      }

      i += rsx_fp_has_constant(p + i) ? 32 : 16;
   }

   return h;
}

static float rsx_fp_float(const unsigned char *p)
{
   const uint32_t w = rsx_fp_word(p);
   float f;
   memcpy(&f, &w, sizeof(f));
   return f;
}

void rsx_fp_patch_actions(const void *ucode, size_t length, struct rsx_fp_actions *out)
{
   const unsigned char *p = (const unsigned char*)ucode;
   /* The generation first: a set published with it is this one or newer */
   const int generation = retro_atomic_load_acquire_int(&s_generation);
   const int set = retro_atomic_load_acquire_int(&s_set);
   const struct rsx_fp_rule *rules = &s_rules[set >> 16];
   const int n = set & 0xffff;
   uint64_t h;
   size_t i = 0;

   out->generation = generation;
   out->count = 0;
   if (!n)
      return;

   h = rsx_fp_patch_hash(ucode, length);

   while (i + 16 <= length)
   {
      const int constant = rsx_fp_has_constant(p + i);
      int r;

      i += 16;
      if (!constant)
         continue;
      if (i + 16 > length)
         break;

      for (r = 0; r < n; r++)
      {
         const struct rsx_fp_rule *rule = &rules[r];
         unsigned mask = rule->mask;

         if ((rule->hash_hi || rule->hash_lo)
               && (rule->hash_hi != (uint32_t)(h >> 32) || rule->hash_lo != (uint32_t)h))
            continue;

         if (rule->offset == RSX_FP_BY_VALUE)
         {
            unsigned k;
            for (k = 0; k < 4; k++)
            {
               const float v = rsx_fp_float(p + i + k * 4);
               if ((mask & (1u << k)) && v != rule->match && v != -rule->match)
                  mask &= ~(1u << k);
            }
         }
         else if (rule->offset != i)
            continue;

         if (mask && out->count < RSX_FP_PATCH_MAX_ACTIONS)
         {
            struct rsx_fp_action *a = &out->a[out->count++];
            a->offset = (uint32_t)i;
            a->op = rule->op;
            a->mask = (uint8_t)mask;
            a->value = rule->value;
         }
      }

      i += 16;
   }
}

void rsx_fp_patch_refresh(const void *ucode, size_t length, struct rsx_fp_actions *actions)
{
   if (actions->generation != retro_atomic_load_acquire_int(&s_generation))
      rsx_fp_patch_actions(ucode, length, actions);
}

void rsx_fp_patch_apply(const struct rsx_fp_actions *actions, const void *ucode,
      const uint32_t *offsets, size_t count, float *constants, unsigned resolution_percent)
{
   const float res = resolution_percent ? 100.0f / (float)resolution_percent : 1.0f;
   unsigned i, j, k;

   for (i = 0; i < actions->count; i++)
   {
      const uint32_t offset = actions->a[i].offset;
      uint32_t words[4];
      float v[4];
      size_t c;

      /* done with the first action of the same constant */
      for (j = 0; j < i && actions->a[j].offset != offset; j++) { }
      if (j < i)
         continue;
      for (c = 0; c < count && offsets[c] != offset; c++) { }
      if (c == count)
         continue;

      /* as an upload has it: halfwords in place, bytes turned, and no NaN */
      memcpy(words, (const uint8_t*)ucode + offset, 16);
      for (k = 0; k < 4; k++)
      {
         words[k] = ((words[k] & 0x00FF00FFu) << 8) | ((words[k] >> 8) & 0x00FF00FFu);
         if ((words[k] & 0x7FFFFFFFu) > 0x7F800000u)
            words[k] = 0;
      }
      memcpy(v, words, 16);

      for (j = i; j < actions->count; j++)
      {
         const struct rsx_fp_action *a = &actions->a[j];
         if (a->offset != offset)
            continue;
         for (k = 0; k < 4; k++)
         {
            if (!(a->mask & (1u << k)))
               continue;
            if (a->op == RSX_FP_SET)
               v[k] = a->value;
            else if (a->op == RSX_FP_MUL)
               v[k] *= a->value;
            else
               v[k] *= a->value * res;
         }
      }
      memcpy(&constants[c * 4], v, 16);
   }
}

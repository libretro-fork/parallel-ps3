/* The console's programs as they lie in memory (program_ucode.h). C89. */

#include "program_ucode.h"

#include <string.h>

#include <retro_inline.h>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define UCODE_SSE2
#elif defined(__ARM_NEON) || defined(_M_ARM64)
#include <arm_neon.h>
#define UCODE_NEON
#endif

static INLINE uint64_t ucode_turned(uint64_t value, uint32_t by)
{
   by &= 63;
   return by ? (value >> by) | (value << (64 - by)) : value;
}

/* The number is the sum of each half of each instruction turned by twice
 * its place, the other half by one more */
static INLINE uint64_t ucode_part(const void *instruction, uint32_t at)
{
   uint64_t half[2];
   memcpy(half, instruction, 16);
   return ucode_turned(half[0], at * 2) + ucode_turned(half[1], at * 2 + 1);
}

/* ---- fragment programs ---- */

/* A word's bytes are in pairs the other way round */
static INLINE uint32_t fp_word(uint32_t v)
{
   return ((v & 0x00FF00FFu) << 8) | ((v & 0xFF00FF00u) >> 8);
}

/* Whether one of the three sources is the constant that follows */
static INLINE int fp_has_constant(const uint32_t *w)
{
   return (w[1] & 0x300) == 0x200 || (w[2] & 0x300) == 0x200 || (w[3] & 0x300) == 0x200;
}

#define FP_LAST(w)    (((w)[0] >> 8) & 1)
#define FP_OPCODE(w)  (((w)[0] >> 16) & 0x3F)
/* The opcode's highest bit, which is in the third word */
#define FP_BRANCH(w)  (((w)[2] >> 23) & 1)

/* What the opcodes are: 1 reads a texture, 2 packs or unpacks */
static const uint8_t s_fp_kinds[64] =
{
   0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
   0, 0, 0, 2 /* PK4 */, 2 /* UP4 */, 0, 0, 1 /* TEX */, 1 /* TXP */, 1 /* TXD */, 0, 0, 0, 0, 0, 0,
   0, 0, 0, 0, 2 /* PK2 */, 2 /* UP2 */, 0, 2 /* PKB */, 2 /* UPB */, 2 /* PK16 */, 2 /* UP16 */, 0, 2 /* PKG */, 2 /* UPG */, 0, 1 /* TXL */,
   0, 1 /* TXB */, 0, 1 /* TEXBEM */, 1 /* TXPBEM */, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

void rsx_fp_ucode_look(const void *ucode, struct rsx_fp_ucode *fp)
{
   const uint8_t *at = (const uint8_t*)ucode;
   const uint8_t *start;
   uint32_t w[4];
   uint32_t index = 0;

   memset(fp, 0, sizeof(*fp));

   for (;; at += 16)
   {
      memcpy(w, at, 16);
      if (FP_OPCODE(w))
         break;
      if (FP_LAST(w))
      {
         fp->fp_start   = (uint32_t)(at - (const uint8_t*)ucode);
         fp->fp_length  = 16;
         fp->fp_nothing = 1;
         fp->fp_hash    = ucode_part(at, 0);
         return;
      }
   }

   start        = at;
   fp->fp_start = (uint32_t)(at - (const uint8_t*)ucode);

   for (;;)
   {
      memcpy(w, start + (size_t)index * 16, 16);
      fp->fp_hash += ucode_part(w, index);

      if (FP_BRANCH(w))
         fp->fp_branches = 1;
      else if (s_fp_kinds[FP_OPCODE(w)] == 1)
      {
         const uint32_t dest = fp_word(w[0]);
         const uint32_t unit = (dest >> 17) & 15;
         fp->fp_textures     |= (uint16_t)(1u << unit);
         fp->fp_textures_bx2 |= (uint16_t)(((dest >> 21) & 1) << unit);
      }
      else if (s_fp_kinds[FP_OPCODE(w)] == 2)
         fp->fp_packs = 1;

      if (fp_has_constant(w))
      {
         index++;
         fp->fp_constants_length += 16;
      }
      index++;

      if (FP_LAST(w))
         break;
   }

   fp->fp_length = index * 16;
}

uint64_t rsx_fp_ucode_hash(const void *ucode, uint32_t length)
{
   const uint32_t count = length / 16;
   uint64_t sum = 0;
   uint32_t i;

   for (i = 0; i < count; i++)
   {
      uint32_t w[4];
      memcpy(w, (const uint8_t*)ucode + (size_t)i * 16, 16);
      sum += ucode_part(w, i);
      if (fp_has_constant(w))
         i++;
   }
   return sum;
}

int rsx_fp_ucode_same(const void *a, const void *b, uint32_t length)
{
   const uint32_t count = length / 16;
   uint32_t i;

   for (i = 0; i < count; i++)
   {
      uint32_t w[4];
      uint64_t x[2], y[2];
      memcpy(w, (const uint8_t*)a + (size_t)i * 16, 16);
      memcpy(x, w, 16);
      memcpy(y, (const uint8_t*)b + (size_t)i * 16, 16);
      if ((x[0] ^ y[0]) | (x[1] ^ y[1]))
         return 0;
      if (fp_has_constant(w))
         i++;
   }
   return 1;
}

void rsx_fp_ucode_constants(float *to, const void *ucode,
      const uint32_t *offsets, size_t count, int sanitize)
{
   size_t i;
#ifdef UCODE_SSE2
   /* (past the cache, where the memory is the GPU's) */
   const __m128i sign    = _mm_set1_epi32(0x7FFFFFFF);
   const __m128i numbers = _mm_set1_epi32(0x7F800001);
   const int     aligned = !((size_t)to & 15);

   for (i = 0; i < count; i++, to += 4)
   {
      const __m128i v = _mm_loadu_si128((const __m128i*)(const void*)((const uint8_t*)ucode + offsets[i]));
      __m128i f       = _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8));

      if (sanitize)
         f = _mm_and_si128(f, _mm_cmplt_epi32(_mm_and_si128(f, sign), numbers));
      if (aligned)
         _mm_stream_si128((__m128i*)(void*)to, f);
      else
         _mm_storeu_si128((__m128i*)(void*)to, f);
   }
#elif defined(UCODE_NEON)
   for (i = 0; i < count; i++, to += 4)
   {
      uint32x4_t f = vreinterpretq_u32_u8(vrev16q_u8(vld1q_u8((const uint8_t*)ucode + offsets[i])));
      if (sanitize)
         f = vandq_u32(f, vcleq_u32(vandq_u32(f, vdupq_n_u32(0x7FFFFFFFu)), vdupq_n_u32(0x7F800000u)));
      vst1q_u32((uint32_t*)(void*)to, f);
   }
#else
   for (i = 0; i < count; i++, to += 4)
   {
      uint32_t w[4];
      int k;
      memcpy(w, (const uint8_t*)ucode + offsets[i], 16);
      for (k = 0; k < 4; k++)
      {
         w[k] = fp_word(w[k]);
         if (sanitize && (w[k] & 0x7FFFFFFFu) > 0x7F800000u)
            w[k] = 0;
      }
      memcpy(to, w, 16);
   }
#endif
}

/* ---- vertex programs ---- */

#define VP_BIT(set, i)  (((set)[(i) >> 5] >> ((i) & 31)) & 1)
#define VP_SET(set, i)  ((set)[(i) >> 5] |= (uint32_t)1 << ((i) & 31))

#define VP_VEC_NOP 0x00
#define VP_VEC_TXL 0x19
#define VP_SCA_NOP 0x00
#define VP_SCA_BRI 0x09
#define VP_SCA_CAL 0x0A
#define VP_SCA_CLI 0x0B
#define VP_SCA_RET 0x0C
#define VP_SCA_BRB 0x11
#define VP_SCA_CLB 0x12

struct vp_walk
{
   const uint32_t      *walk_ucode;
   struct rsx_vp_ucode *walk_vp;
   uint32_t             walk_patch[RSX_VP_UCODE_WORDS];   /* the instructions with a place in them */
   uint16_t             walk_calls[RSX_VP_UCODE_MAX];     /* where to go on after each call */
   uint32_t             walk_depth;
};

static INLINE uint32_t vp_place(const uint32_t *w)
{
   return ((w[0] >> 23) & 1) << 9 | (w[2] & 63) << 3 | w[3] >> 29;
}

/* The attribute an instruction reads, when a source of it is one. (That of
 * the first is asked for in any case) */
static INLINE void vp_input(struct rsx_vp_ucode *vp, const uint32_t *w)
{
   const uint32_t input = (w[1] >> 8) & 15;
   if (input && (((w[2] >> 23) & 3) == 2 || ((w[2] >> 6) & 3) == 2 || ((w[3] >> 21) & 3) == 2))
      vp->vp_inputs |= (uint32_t)1 << input;
}

/* From at on as the program goes, then from each place it may have branched
 * to and has not been: those are ends of their own (branch) */
static int vp_follow(struct vp_walk *walk, uint32_t at, int branch)
{
   struct rsx_vp_ucode *vp = walk->walk_vp;
   uint32_t targets[RSX_VP_UCODE_WORDS];
   uint32_t i;

   memset(targets, 0, sizeof(targets));

   for (;;)
   {
      const uint32_t *w;
      uint32_t vec, sca;

      if (at >= RSX_VP_UCODE_MAX)
         return 0;

      if (VP_BIT(vp->vp_used, at))
      {
         /* Been here: harmless after a stray return, and a loop that ends
          * on a condition comes by as well */
         if (!branch)
            vp->vp_loops = 1;
         break;
      }

      w   = walk->walk_ucode + (size_t)at * 4;
      vec = (w[1] >> 22) & 31;
      sca = w[1] >> 27;

      VP_SET(vp->vp_used, at);
      if (at < vp->vp_first)
         vp->vp_first = at;
      if (at > vp->vp_last)
         vp->vp_last = at;

      /* (a branch that may not be taken, and a stray return, read none for
       * themselves) */
      if (vec != VP_VEC_NOP || (sca != VP_SCA_NOP && sca != VP_SCA_BRB
               && (sca != VP_SCA_BRI || ((w[0] >> 10) & 7) == 7)
               && (sca != VP_SCA_RET || walk->walk_depth)))
         vp_input(vp, w);
      if (vec == VP_VEC_TXL)
         vp->vp_textures |= (uint32_t)1 << ((w[2] >> 8) & 3);

      if (sca == VP_SCA_BRI || sca == VP_SCA_BRB || sca == VP_SCA_CAL || sca == VP_SCA_CLI || sca == VP_SCA_CLB)
      {
         const uint32_t to = vp_place(w);

         VP_SET(walk->walk_patch, at);
         vp->vp_branches = 1;

         if (sca != VP_SCA_BRI && sca != VP_SCA_BRB)
         {
            /* (each is gone to once: there are no more than instructions) */
            walk->walk_calls[walk->walk_depth++] = (uint16_t)(at + 1);
            at = to;
            continue;
         }
         if (sca == VP_SCA_BRI && ((w[0] >> 10) & 7) == 7)
         {
            /* always */
            at = to;
            continue;
         }

         if (to >= RSX_VP_UCODE_MAX)
            return 0;
         VP_SET(targets, to);
         if (to > vp->vp_last)
            vp->vp_last = to;
      }
      else if (sca == VP_SCA_RET)
      {
         if (walk->walk_depth)
         {
            at = walk->walk_calls[--walk->walk_depth];
            continue;
         }
         vp->vp_stray_return = 1;
      }

      if (w[3] & 1)
      {
         /* An end. With branches there can be more of them, and the one it
          * is about is the last there is a way to */
         if (!vp->vp_branches || branch || at >= vp->vp_last)
            break;
      }
      else if (at + 1 == RSX_VP_UCODE_MAX)
         break;

      at++;
   }

   for (i = 0; i < RSX_VP_UCODE_MAX; i++)
   {
      if (!targets[i >> 5])
         i |= 31;
      else if (VP_BIT(targets, i) && !VP_BIT(vp->vp_used, i) && !vp_follow(walk, i, 1))
         return 0;
   }
   return 1;
}

uint64_t rsx_vp_ucode_hash(const uint32_t *ucode, uint32_t count)
{
   uint64_t sum = 0;
   uint32_t i;
   /* (one that is not used adds nothing) */
   for (i = 0; i < count; i++)
      sum += ucode_part(ucode + (size_t)i * 4, i);
   return sum;
}

int rsx_vp_ucode_look(const uint32_t *ucode, uint32_t entry, uint32_t *to,
      struct rsx_vp_ucode *vp)
{
   struct vp_walk walk;
   uint32_t count, i;

   memset(vp, 0, sizeof(*vp));
   memset(walk.walk_patch, 0, sizeof(walk.walk_patch));
   vp->vp_first    = 0xFFFFFFFFu;
   vp->vp_inputs   = 1;
   walk.walk_ucode = ucode;
   walk.walk_vp    = vp;
   walk.walk_depth = 0;

   if (!vp_follow(&walk, entry, 0))
      return 0;

   count = vp->vp_last - vp->vp_first + 1;

   if (!vp->vp_branches)
      memcpy(to, ucode + (size_t)vp->vp_first * 4, (size_t)count * 16);
   else
   {
      for (i = vp->vp_first; i <= vp->vp_last; i++)
      {
         uint32_t *w = to + (size_t)(i - vp->vp_first) * 4;

         if (!VP_BIT(vp->vp_used, i))
         {
            memset(w, 0, 16);
            continue;
         }

         memcpy(w, ucode + (size_t)i * 4, 16);

         if (VP_BIT(walk.walk_patch, i))
         {
            const uint32_t place = (vp_place(w) - vp->vp_first) & 0x3FF;
            w[0] = (w[0] & ~((uint32_t)1 << 23)) | ((place >> 9) & 1) << 23;
            w[2] = (w[2] & ~(uint32_t)63) | ((place >> 3) & 63);
            w[3] = (w[3] & 0x1FFFFFFFu) | (place & 7) << 29;
            if (place < RSX_VP_UCODE_MAX)
               VP_SET(vp->vp_jumps, place);
         }
      }

      /* The entry can be below what it calls, and it begins there */
      if (vp->vp_first < entry)
         VP_SET(vp->vp_jumps, entry - vp->vp_first);

      for (i = 0; i < RSX_VP_UCODE_MAX && !vp->vp_unresolved; i++)
         if (VP_BIT(vp->vp_jumps, i) && (i >= count || !VP_BIT(vp->vp_used, i + vp->vp_first)))
            vp->vp_unresolved = (int)i + 1;
   }

   /* From the first on */
   for (i = 0; i < RSX_VP_UCODE_WORDS; i++)
   {
      const uint32_t word = i + (vp->vp_first >> 5), by = vp->vp_first & 31;
      const uint32_t low  = word < RSX_VP_UCODE_WORDS ? vp->vp_used[word] : 0;
      const uint32_t high = word + 1 < RSX_VP_UCODE_WORDS ? vp->vp_used[word + 1] : 0;
      vp->vp_used[i]      = by ? (low >> by) | (high << (32 - by)) : low;
   }

   vp->vp_hash = rsx_vp_ucode_hash(to, count);
   return 1;
}

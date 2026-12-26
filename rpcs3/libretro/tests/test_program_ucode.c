/* The console's programs as they lie in memory (Emu/RSX/Program/
 * program_ucode.c): small ones with what is known of them, and any words at
 * all, of which nothing outside is read. */

#include "../../Emu/RSX/Program/program_ucode.h"
#include "test_common.h"

static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }
static uint32_t word(void) { const uint32_t high = (uint32_t)rnd() << 16; return high ^ rnd(); }

static uint32_t swapped(uint32_t v) { return ((v & 0x00FF00FFu) << 8) | ((v & 0xFF00FF00u) >> 8); }
static int bit(const uint32_t *set, uint32_t i) { return (int)(set[i >> 5] >> (i & 31)) & 1; }

/* An instruction of a fragment program: opcode, texture unit, with a constant */
static void fp(uint32_t *w, uint32_t opcode, uint32_t unit, int bx2, int constant, int last)
{
   w[0] = swapped((opcode & 63) << 24 | (uint32_t)bx2 << 21 | unit << 17 | (uint32_t)last);
   w[1] = constant == 1 ? 0x200 : 0x100;
   w[2] = (constant == 2 ? 0x200 : 0) | (opcode & 64 ? 1u << 23 : 0);
   w[3] = constant == 3 ? 0x200 : 0;
}

/* One of a vertex program: vector and scalar opcodes, and where it branches to */
static void vp(uint32_t *w, uint32_t vec, uint32_t sca, uint32_t to, int always, int last)
{
   w[0] = ((to >> 9) & 1) << 23 | (always ? 7u << 10 : 1u << 10);
   w[1] = sca << 27 | vec << 22;
   w[2] = (to >> 3) & 63;
   w[3] = (to & 7) << 29 | (uint32_t)last;
}

int main(void)
{
   static uint32_t code[(RSX_VP_UCODE_MAX + 2) * 4], other[(RSX_VP_UCODE_MAX + 2) * 4], made[RSX_VP_UCODE_MAX * 4];
   struct rsx_fp_ucode f;
   struct rsx_vp_ucode v;
   float constants[8];
   uint32_t offsets[2];
   uint32_t i, k, round;

   /* ---- a fragment program: nothing, TEX unit 3 (2x - 1), MUL by a constant, IFE, PK4 ---- */
   memset(code, 0, sizeof(code));
   code[1] = 0x12345678;
   fp(code + 4, 0x17, 3, 1, 0, 0);
   fp(code + 8, 0x02, 0, 0, 2, 0);
   code[12] = swapped(0x3F800000u); code[13] = swapped(0xBF000000u); code[14] = swapped(0x7FC00000u); code[15] = swapped(0x7F800000u);
   fp(code + 16, 0x42, 0, 0, 0, 0);
   fp(code + 20, 0x13, 0, 0, 0, 1);
   rsx_fp_ucode_look(code, &f);
   TEST_CHECK(f.fp_start == 16 && f.fp_length == 80 && f.fp_constants_length == 16 && f.fp_textures == 8 && f.fp_textures_bx2 == 8);
   TEST_CHECK(f.fp_packs && f.fp_branches && !f.fp_nothing);
   TEST_CHECK(f.fp_hash == rsx_fp_ucode_hash(code + 4, 80));

   /* another constant is no other program, another instruction is */
   memcpy(other, code, sizeof(code));
   other[13] ^= 0x100;
   TEST_CHECK(rsx_fp_ucode_same(code + 4, other + 4, 80) && rsx_fp_ucode_hash(other + 4, 80) == f.fp_hash);
   other[17] ^= 1;
   TEST_CHECK(!rsx_fp_ucode_same(code + 4, other + 4, 80) && rsx_fp_ucode_hash(other + 4, 80) != f.fp_hash);

   offsets[0] = 32; offsets[1] = 32;
   rsx_fp_ucode_constants(constants, code + 4, offsets, 2, 1);
   TEST_CHECK(constants[0] == 1.0f && constants[1] == -0.5f && constants[2] == 0.0f && constants[3] > 3e38f && constants[4] == 1.0f);
   rsx_fp_ucode_constants(constants, code + 4, offsets, 1, 0);
   memcpy(&i, &constants[2], 4);
   TEST_CHECK(i == 0x7FC00000u);

   memset(code, 0, sizeof(code));
   code[4] = 0x100;
   rsx_fp_ucode_look(code, &f);
   TEST_CHECK(f.fp_nothing && f.fp_start == 16 && f.fp_length == 16);

   /* ---- a vertex program: begins at 10, calls 5 to 6, goes round 12 to 13 ---- */
   memset(code, 0xFF, sizeof(code));
   vp(code + 5 * 4, 1, 0, 0, 0, 0);
   vp(code + 6 * 4, 0, 0x0C, 0, 0, 0);   /* RET */
   vp(code + 10 * 4, 0, 0x0A, 5, 0, 0);  /* CAL 5 */
   vp(code + 11 * 4, 0, 0x09, 13, 0, 0); /* BRI 13, on a condition */
   vp(code + 12 * 4, 1, 0, 0, 0, 0);
   vp(code + 13 * 4, 1, 0, 0, 0, 1);
   TEST_CHECK(rsx_vp_ucode_look(code, 10, made, &v) == 1);
   TEST_CHECK(v.vp_first == 5 && v.vp_last == 13 && v.vp_branches && !v.vp_stray_return && !v.vp_unresolved);
   for (i = 0; i < RSX_VP_UCODE_MAX; i++)
   {
      TEST_CHECK(bit(v.vp_used, i) == (i < 2 || (i >= 5 && i <= 8)));
      TEST_CHECK(bit(v.vp_jumps, i) == (i == 0 || i == 5 || i == 8));
   }
   /* what is not used is nothing, and the places are from the first */
   TEST_CHECK(!made[2 * 4] && !made[4 * 4 + 3]);
   TEST_CHECK(!(made[5 * 4 + 2] & 63) && !(made[5 * 4 + 3] >> 29));
   TEST_CHECK((made[6 * 4 + 2] & 63) == 1 && !(made[6 * 4 + 3] >> 29));
   TEST_CHECK(v.vp_hash == rsx_vp_ucode_hash(made, 9));

   /* to where there are none */
   vp(code + 10 * 4, 0, 0x0A, 1000, 0, 0);
   TEST_CHECK(!rsx_vp_ucode_look(code, 10, made, &v));

   /* without branches: as it is */
   for (i = 0; i < 4; i++)
      vp(code + (20 + i) * 4, 0x19, 0, 0, 0, i == 3);
   TEST_CHECK(rsx_vp_ucode_look(code, 20, made, &v) && v.vp_first == 20 && v.vp_last == 23 && v.vp_textures == 1 && v.vp_inputs == 1);
   TEST_CHECK(!memcmp(made, code + 80, 64));

   for (round = 0; round < 3000; round++)
   {
      uint32_t *u = (uint32_t*)malloc(RSX_VP_UCODE_MAX * 16);
      for (i = 0; i < RSX_VP_UCODE_MAX * 4; i++)
         u[i] = word();
      for (i = 0; i < RSX_VP_UCODE_MAX; i++)
      {
         /* most places within reach, and few ends */
         static const uint32_t sca[8] = { 0, 1, 9, 9, 10, 12, 17, 18 };
         if (rnd() % 16)
            vp(u + i * 4, rnd() % 32, sca[rnd() % 8], rnd() % (RSX_VP_UCODE_MAX + (round & 1)), (int)(rnd() & 1), rnd() % 32 == 0);
      }
      if (rsx_vp_ucode_look(u, rnd() % RSX_VP_UCODE_MAX, made, &v))
      {
         TEST_CHECK(v.vp_first <= v.vp_last && v.vp_last < RSX_VP_UCODE_MAX && bit(v.vp_used, 0));
         for (i = 0; i <= v.vp_last - v.vp_first; i++)
            for (k = 0; k < 4 && !bit(v.vp_used, i); k++)
               TEST_CHECK(!made[i * 4 + k]);
      }
      free(u);
   }

   printf("test_program_ucode: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}

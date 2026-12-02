/* rsx_fp_patch.c: a program is known by its instructions whatever values
 * its constants hold, rules pick constants by offset or by value, and each
 * changes only the components it names. C89. */

#include "test_common.h"

#include "../rsx_fp_patch.h"

/* One fragment instruction word, as stored: half-swapped big-endian */
static void put_word(unsigned char *p, uint32_t w)
{
   const uint32_t s = (w << 16) | (w >> 16);
   p[0] = (unsigned char)(s >> 24);
   p[1] = (unsigned char)(s >> 16);
   p[2] = (unsigned char)(s >> 8);
   p[3] = (unsigned char)s;
}

static void put_float(unsigned char *p, float f)
{
   uint32_t w;
   memcpy(&w, &f, sizeof(w));
   put_word(p, w);
}

/* MOV R0, c[0]; MUL R0, R0, c[1] (end): two instructions, two constants,
 * at 0x10 and 0x30 */
static void make_program(unsigned char *u, float a, float b)
{
   memset(u, 0, 64);
   put_word(u + 0, 0x01000000u);
   put_word(u + 4, 0x00000002u); /* source 0 is a constant */
   put_float(u + 16, a);
   put_float(u + 20, -a);
   put_word(u + 32, 0x02000001u); /* the end bit */
   put_word(u + 36, 0x00000001u);
   put_word(u + 40, 0x00000002u); /* source 1 is a constant */
   put_float(u + 48, b);
}

int main(void)
{
   unsigned char u1[64], u2[64];
   struct rsx_fp_actions acts;
   uint32_t offsets[2];
   float c[8];
   uint64_t h;
   int i;

   /* The constants' values are not part of the hash, the instructions are */
   make_program(u1, 1.0f, 2.0f);
   make_program(u2, 5.0f, -3.0f);
   h = rsx_fp_patch_hash(u1, 64);
   TEST_CHECK(h == rsx_fp_patch_hash(u2, 64));
   u2[3] ^= 0x10;
   TEST_CHECK(h != rsx_fp_patch_hash(u2, 64));

   /* No rules: nothing to do */
   rsx_fp_patch_reset();
   rsx_fp_patch_actions(u1, 64, &acts);
   TEST_CHECK(acts.count == 0);

   /* Another program's rule does nothing here */
   rsx_fp_patch_program(h ^ 1);
   TEST_CHECK(rsx_fp_patch_add(RSX_FP_SET, 0x10, 0xf, 9.0f));
   rsx_fp_patch_actions(u1, 64, &acts);
   TEST_CHECK(acts.count == 0);

   /* This program's: set y and z of the constant at 0x30, scale x of the
    * one at 0x10; the same rule twice is one */
   rsx_fp_patch_program(h);
   TEST_CHECK(rsx_fp_patch_add(RSX_FP_SET, 0x30, 0x6, 7.0f));
   TEST_CHECK(rsx_fp_patch_add(RSX_FP_SET, 0x30, 0x6, 7.0f));
   TEST_CHECK(rsx_fp_patch_add(RSX_FP_MUL, 0x10, 0x1, 0.5f));
   rsx_fp_patch_actions(u1, 64, &acts);
   TEST_CHECK(acts.count == 2);

   offsets[0] = 0x30; offsets[1] = 0x10; /* the decompiler's order */
   for (i = 0; i < 8; i++)
      c[i] = 2.0f;
   rsx_fp_patch_apply(&acts, offsets, 2, c, 100);
   TEST_CHECK(c[0] == 2.0f && c[1] == 7.0f && c[2] == 7.0f && c[3] == 2.0f);
   TEST_CHECK(c[4] == 1.0f && c[5] == 2.0f && c[6] == 2.0f && c[7] == 2.0f);

   /* By value, in any program: x and y of the constant at 0x10 hold 1 and
    * -1, its z and w 0; over a resolution scale of 200% they halve */
   rsx_fp_patch_reset();
   rsx_fp_patch_program(0);
   rsx_fp_patch_match(1.0f);
   TEST_CHECK(rsx_fp_patch_add(RSX_FP_RES, RSX_FP_BY_VALUE, 0xf, 1.0f));
   rsx_fp_patch_actions(u1, 64, &acts);
   TEST_CHECK(acts.count == 1);
   TEST_CHECK(acts.a[0].offset == 0x10 && acts.a[0].mask == 0x3);
   offsets[0] = 0x10; offsets[1] = 0x30;
   c[0] = 1.0f; c[1] = -1.0f; c[2] = 0.0f; c[3] = 4.0f;
   c[4] = 1.0f; c[5] = 1.0f; c[6] = 1.0f; c[7] = 1.0f;
   rsx_fp_patch_apply(&acts, offsets, 2, c, 200);
   TEST_CHECK(c[0] == 0.5f && c[1] == -0.5f && c[2] == 0.0f && c[3] == 4.0f);
   TEST_CHECK(c[4] == 1.0f && c[5] == 1.0f);

   /* A reset drops them */
   rsx_fp_patch_reset();
   rsx_fp_patch_actions(u1, 64, &acts);
   TEST_CHECK(acts.count == 0);

   if (test_failures)
      return 1;
   printf("rsx_fp_patch: ok\n");
   return 0;
}

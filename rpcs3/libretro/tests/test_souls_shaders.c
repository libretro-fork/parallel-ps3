/* souls_shaders.c: a pass is known by its instructions whatever values the
 * game wrote into its constants, and the enhancements change only the
 * constants and components they name. C89. */

#include "test_common.h"

#include "../souls_shaders.c"

/* One fragment instruction, its words as stored: half-swapped big-endian */
static void put_word(unsigned char *p, uint32_t w)
{
   const uint32_t s = (w << 16) | (w >> 16);
   p[0] = (unsigned char)(s >> 24);
   p[1] = (unsigned char)(s >> 16);
   p[2] = (unsigned char)(s >> 8);
   p[3] = (unsigned char)s;
}

/* MOV R0, c[0]; MUL R0, R0, c[1] (end): two instructions, two constants */
static void make_program(unsigned char *u, float a, float b)
{
   memset(u, 0, 64);
   put_word(u + 0, 0x01000000u);
   put_word(u + 4, 0x00000002u); /* source 0 is a constant */
   memcpy(u + 16, &a, sizeof(a));
   put_word(u + 32, 0x02000001u); /* the end bit */
   put_word(u + 36, 0x00000001u);
   put_word(u + 40, 0x00000002u); /* source 1 is a constant */
   memcpy(u + 48, &b, sizeof(b));
}

static const struct souls_shader *by_name(const char *name)
{
   size_t i;
   for (i = 0; i < sizeof(s_souls_shaders) / sizeof(s_souls_shaders[0]); i++)
   {
      if (!strcmp(s_souls_shaders[i].name, name))
         return &s_souls_shaders[i];
   }
   return NULL;
}

int main(void)
{
   unsigned char u1[64], u2[64];
   const struct souls_shader *dof = by_name("ds Fil_Dof");
   const struct souls_shader *hdr = by_name("ds Fil_HDR");
   const struct souls_shader *adj = by_name("ds Fil_HDR_ColAdj");
   uint32_t offsets[3];
   float c[12];
   int i;

   /* The constants' values are not part of the hash, the instructions are */
   make_program(u1, 1.0f, 2.0f);
   make_program(u2, 5.0f, -3.0f);
   TEST_CHECK(souls_shader_hash(u1, 64) == souls_shader_hash(u2, 64));
   u2[3] ^= 0x10;
   TEST_CHECK(souls_shader_hash(u1, 64) != souls_shader_hash(u2, 64));
   TEST_CHECK(souls_shader_find(u1, 64) == NULL);

   TEST_CHECK(dof && hdr && adj);
   if (!dof || !hdr || !adj)
      return 1;

   /* Nothing chosen: the game's values stand */
   souls_shaders_set(0, 100);
   offsets[0] = 0x20; offsets[1] = 0x60; offsets[2] = 0x80;
   for (i = 0; i < 12; i++)
      c[i] = 0.5f;
   souls_shader_apply(dof, offsets, 3, c);
   for (i = 0; i < 12; i++)
      TEST_CHECK(c[i] == 0.5f);

   /* Depth of field off: both mix constants whole, the third left alone */
   souls_shaders_set(SOULS_DOF_OFF, 100);
   souls_shader_apply(dof, offsets, 3, c);
   for (i = 0; i < 4; i++)
   {
      TEST_CHECK(c[i] == 1.0f);
      TEST_CHECK(c[4 + i] == 0.0f);
      TEST_CHECK(c[8 + i] == 0.5f);
   }

   /* Another enhancement leaves depth of field's constants alone */
   for (i = 0; i < 12; i++)
      c[i] = 0.5f;
   souls_shaders_set(SOULS_VIGNETTE_OFF, 100);
   souls_shader_apply(dof, offsets, 3, c);
   for (i = 0; i < 12; i++)
      TEST_CHECK(c[i] == 0.5f);

   /* Bloom at half: the bloom weight's x, nothing else */
   offsets[0] = 0x30; offsets[1] = 0x150; offsets[2] = 0x10;
   for (i = 0; i < 12; i++)
      c[i] = 0.5f;
   souls_shaders_set(0, 50);
   souls_shader_apply(hdr, offsets, 3, c);
   TEST_CHECK(c[0] == 0.25f);
   for (i = 1; i < 12; i++)
      TEST_CHECK(c[i] == 0.5f);

   /* Vignette off with it: its strength to 0 */
   souls_shaders_set(SOULS_VIGNETTE_OFF, 100);
   souls_shader_apply(hdr, offsets, 3, c);
   TEST_CHECK(c[4] == 0.0f);
   TEST_CHECK(c[5] == 0.5f);

   /* Colour grade off: an identity row in xyz, w as the game set it */
   offsets[0] = 0x110; offsets[1] = 0x150; offsets[2] = 0x240;
   for (i = 0; i < 12; i++)
      c[i] = 0.5f;
   souls_shaders_set(SOULS_GRADE_OFF, 100);
   souls_shader_apply(adj, offsets, 3, c);
   TEST_CHECK(c[0] == 1.0f && c[1] == 0.0f && c[2] == 0.0f && c[3] == 0.5f);
   TEST_CHECK(c[4] == 0.0f && c[5] == 0.0f && c[6] == 0.0f && c[7] == 0.5f);
   TEST_CHECK(c[8] == 0.5f); /* the vignette, not chosen */

   if (test_failures)
      return 1;
   printf("souls_shaders: ok\n");
   return 0;
}

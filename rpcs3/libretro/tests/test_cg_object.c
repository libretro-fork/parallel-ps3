/* Object files of the code generator's functions (Emu/CPU/cg_object.h), ELF
 * and COFF, taken apart again here: every function's code is where its
 * symbol says, every place an address goes to names what it was called
 * with, also with more of them than COFF counts in its header. Loading one
 * and running it is test_llvm_jit's. */

#include <string.h>

#include "../../Emu/CPU/cg_object.h"
#include "test_common.h"

#define FUNCTIONS 9000

static uint32_t get(const uint8_t *at, int bytes)
{
   uint32_t v = 0;
   while (bytes--)
      v = (v << 8) | at[bytes];
   return v;
}

/* Function n: calls callee-n%50 and function-n/2, eight times the first */
static void make(struct cg_object *obj, struct cg_function *f, uint32_t n)
{
   char name[32];
   uint32_t other, own, i;
   size_t room = 0, size;
   uint8_t *code;

   cg_reset(f, CG_CALL_GHC);
   sprintf(name, "callee-%u", (unsigned int)(n % 50));
   other = cg_object_name(obj, name, strlen(name));
   cg_block_new(f);
   cg_block_begin(f, 0);
   for (i = 0; i < 8; i++)
      cg_call(f, CG_VOID, CG_CALL_C, 0, other, 0, NULL, 0);
   sprintf(name, "f%u", (unsigned int)(n / 2));
   cg_call(f, CG_VOID, CG_CALL_GHC, CG_TAIL, cg_object_name(obj, name, strlen(name)), 0, NULL, 0);
   cg_block_finish(f, 0);

   sprintf(name, "f%u", (unsigned int)n);
   own  = cg_object_name(obj, name, strlen(name));
   code = cg_object_space(obj, 256, &room);
   TEST_CHECK(code && room >= 256);
   if (!code)
      return;
   size = cg_x64_compile(f, 0, code, room);
   TEST_CHECK(size && size <= room);
   TEST_CHECK(cg_object_function(obj, own, f, size));
   /* (only one of a name) */
   TEST_CHECK(!cg_object_function(obj, own, f, size));
}

static void check(int format, uint32_t count)
{
   struct cg_object obj;
   struct cg_function f;
   const uint8_t *file, *relocs, *symbols, *names, *text;
   uint32_t n, relocs_size, symbols_size, calls = 0, wrong = 0, first = 0, inside = 0;
   uint32_t *begins;
   const int elf = format == CG_OBJECT_ELF;
   size_t size;

   cg_object_init(&obj);
   cg_init(&f);
   TEST_CHECK(!cg_object_finish(&obj, format));
   begins = (uint32_t*)malloc(count * sizeof(*begins));
   for (n = 0; n < count; n++)
   {
      char name[32];
      uint32_t own;
      make(&obj, &f, n);
      sprintf(name, "f%u", (unsigned int)n);
      own       = cg_object_name(&obj, name, strlen(name));
      begins[n] = obj.obj_symbols[own].sym_at;
      if (n % 3 == 1)
      {
         /* One that is only for the others */
         cg_object_inside(&obj, own);
         inside++;
      }
   }
   size = cg_object_finish(&obj, format);
   TEST_CHECK(size > 0);
   if (!size)
   {
      free(begins);
      return;
   }
   file = obj.obj_file;

   if (elf)
   {
      const uint8_t *headers = file + get(file + 40, 4);
      TEST_CHECK(!memcmp(file, "\177ELF\2\1\1", 7) && get(file + 16, 2) == 1 && get(file + 18, 2) == 62);
      TEST_CHECK((size_t)(headers - file) + 64 * get(file + 60, 2) == size);
      text         = file + get(headers + 64 + 24, 4);
      relocs       = file + get(headers + 128 + 24, 4);
      relocs_size  = get(headers + 128 + 32, 4) / 24;
      symbols      = file + get(headers + 192 + 24, 4);
      symbols_size = get(headers + 192 + 32, 4) / 24;
      names        = file + get(headers + 256 + 24, 4);
      TEST_CHECK(!strcmp((const char*)names + get(headers + 64, 4), ".text"));
      TEST_CHECK(!strcmp((const char*)names + get(headers + 128, 4), ".rela.text"));
      TEST_CHECK(!strcmp((const char*)names + get(headers + 192, 4), ".symtab"));
      TEST_CHECK(!strcmp((const char*)names + get(headers + 256, 4), ".strtab"));
   }
   else
   {
      const uint8_t *section = file + 20;
      TEST_CHECK(get(file, 2) == 0x8664 && get(file + 2, 2) == 1 && !memcmp(section, ".text\0\0", 8));
      text         = file + get(section + 20, 4);
      relocs       = file + get(section + 24, 4);
      relocs_size  = get(section + 32, 2);
      if (relocs_size == 0xFFFF && (get(section + 36, 4) & 0x01000000u))
      {
         relocs_size = get(relocs, 4);
         first       = 1;
      }
      symbols      = file + get(file + 8, 4);
      symbols_size = get(file + 12, 4);
      names        = symbols + symbols_size * 18;
      TEST_CHECK((size_t)(names - file) + get(names, 4) == size);
   }
   /* What is left for who loads it are the calls to what is not here; how
    * far it is to the others is there already */
   TEST_CHECK(relocs_size - first == count * 8);
   TEST_CHECK(symbols_size - (uint32_t)elf == count - inside + (count < 50 ? count : 50));
   for (n = 0; n < count; n++)
   {
      const uint32_t end = n + 1 < count ? begins[n + 1] : (uint32_t)(relocs - text);
      uint32_t at = end;
      /* (the jump is the last thing in it, and INT3 what comes after) */
      while (at > begins[n] && text[at - 1] == 0xCC)
         at--;
      while (at > begins[n] && at + (uint32_t)get(text + at - 4, 4) != begins[n / 2])
         at--;
      wrong += at == begins[n] || text[at - 5] != 0xE9;
   }
   for (n = (uint32_t)elf; n < symbols_size; n++)
   {
      const uint8_t *symbol = symbols + n * (elf ? 24 : 18);
      unsigned int which = 0;
      if (get(symbol + (elf ? 6 : 12), 2) != 1)
         continue;
      if (elf || !get(symbol, 4))
         wrong += sscanf((const char*)names + get(symbol + (elf ? 0 : 4), 4), "f%u", &which) != 1;
      else
      {
         char got[9];
         memcpy(got, symbol, 8);
         got[8] = 0;
         wrong += sscanf(got, "f%u", &which) != 1;
      }
      wrong += which >= count || which % 3 == 1 || get(symbol + 8, 4) != begins[which % count];
      calls++;
   }
   TEST_CHECK(calls == count - inside && !wrong);
   calls = 0;

   for (n = first; n < relocs_size; n++)
   {
      const uint32_t function = (n - first) / 8;
      const uint8_t *reloc = relocs + n * (elf ? 24 : 10);
      const uint32_t at  = get(reloc, 4);
      const uint32_t sym = elf ? get(reloc + 12, 4) : get(reloc + 4, 4);
      const uint8_t *symbol = symbols + sym * (elf ? 24 : 18);
      char name[32], got[32];

      if (sym >= symbols_size)
      {
         wrong++;
         continue;
      }
      memset(got, 0, sizeof(got));
      if (elf || !get(symbol, 4))
         strncpy(got, (const char*)names + get(symbol + (elf ? 0 : 4), 4), sizeof(got) - 1);
      else
         memcpy(got, symbol, 8);
      sprintf(name, "callee-%u", (unsigned int)(function % 50));
      wrong += strcmp(got, name) != 0;
      /* A call in front of it, and to what is not here */
      wrong += text[at - 1] != 0xE8 || get(text + at, 4);
      wrong += get(symbol + (elf ? 6 : 12), 2) != 0;
      calls++;
   }
   TEST_CHECK(calls == count * 8 && !wrong);
   free(begins);
   cg_object_free(&obj);
   cg_free(&f);
}

/* A table of addresses: all 8 bytes of each, one after the other */
static void check_table(int format)
{
   static const char *const names[] = { "one", "another-with-a-long-name", "own" };
   const int elf = format == CG_OBJECT_ELF;
   struct cg_object obj;
   struct cg_function f;
   const uint8_t *relocs;
   uint32_t data, i, own, first = 0;
   size_t room = 0, size;
   uint8_t *code;

   cg_object_init(&obj);
   cg_init(&f);
   cg_reset(&f, CG_CALL_C);
   cg_block_new(&f);
   cg_block_begin(&f, 0);
   data = cg_data_symbols(&f, 600);
   for (i = 0; i < 600; i++)
      cg_data_symbol(&f, data, i, cg_object_name(&obj, names[i % 3], strlen(names[i % 3])));
   cg_add(&f, CG_RET, CG_VOID, data, 0, 0);
   cg_block_finish(&f, 0);
   own  = cg_object_name(&obj, "own", 3);
   code = cg_object_space(&obj, 8192, &room);
   size = code ? cg_x64_compile(&f, 0, code, room) : 0;
   TEST_CHECK(size >= 600 * 8 && size <= room && f.relocs_size == 600);
   TEST_CHECK(size && cg_object_function(&obj, own, &f, size));
   TEST_CHECK(cg_object_finish(&obj, format));
   relocs = obj.obj_file + (elf ? get(obj.obj_file + get(obj.obj_file + 40, 4) + 128 + 24, 4) : get(obj.obj_file + 20 + 24, 4));
   for (i = 0; i < 600; i++)
   {
      const uint8_t *reloc = relocs + i * (elf ? 24 : 10);
      const uint32_t at    = get(reloc, 4);
      if (!i)
         first = at;
      TEST_CHECK(at == first + i * 8 && !(first & 15));
      TEST_CHECK(get(reloc + 8, elf ? 4 : 2) == 1);     /* ..._64, ..._ADDR64 */
      TEST_CHECK(get(reloc + (elf ? 12 : 4), 4) == i % 3 + (uint32_t)elf);
      TEST_CHECK(!elf || (!get(reloc + 16, 4) && !get(reloc + 20, 4)));
   }
   cg_object_free(&obj);
   cg_free(&f);
}

int main(void)
{
   check_table(CG_OBJECT_ELF);
   check_table(CG_OBJECT_COFF);
   check(CG_OBJECT_ELF, 1);
   check(CG_OBJECT_COFF, 1);
   check(CG_OBJECT_ELF, FUNCTIONS);
   check(CG_OBJECT_COFF, FUNCTIONS);
   if (test_failures)
      return 1;
   printf("PASS: test_cg_object\n");
   return 0;
}

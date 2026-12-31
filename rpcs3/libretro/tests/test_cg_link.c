/* Functions made by the code generator go through its object files into
 * memory and are run there: they call others of their own file, of other
 * files, whichever of them came first, and functions that are near and far.
 * And what is not such a file, or is damaged, is not taken. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "test_common.h"

#include "../../Emu/CPU/cg_ir.h"
#include "../../Emu/CPU/cg_object.h"
#include "../../Emu/CPU/cg_link.h"

#ifdef __aarch64__
#include "a64_call.h"
#define compile(f, has, code, room) ((void)(has), cg_a64_compile(f, code, room))
#define ARM64 1
#else
#define compile(f, has, code, room) cg_x64_compile(f, has, code, room)
#define ARM64 0
#endif

#define FILES     12
#define EACH      40          /* functions in a file */
#define AREA      0x800000

typedef uint64_t (*run_t)(uint64_t);

static uint8_t *area;
static uint32_t asked, unknown;

static uint64_t outside(uint64_t a)
{
   return a * 3 + 1;
}

/* What function n of all is to give */
static uint64_t expect(uint32_t n, uint64_t a)
{
   if (n < 2)
      return outside(a) + n;
   if (n % 7 == 3)
      return (a ^ 5) + n;
   return expect(n / 2, a + n) + expect((n * 5 + 1) % n, a) * 2 + n;
}

static uint32_t called(struct cg_function *f, struct cg_object *obj, const char *name, uint32_t a)
{
   return cg_call(f, CG_I64, CG_CALL_C, 0, cg_object_name(obj, name, strlen(name)), 0, &a, 1);
}

static void name_of(char *name, uint32_t n)
{
   /* (short and long ones: COFF has them in two places) */
   sprintf(name, n % 3 ? "f%u" : "a-function-%u", (unsigned int)n);
}

static void make(struct cg_function *f, struct cg_object *obj, uint32_t n, unsigned int has)
{
   char name[40];
   uint32_t a, v;
   size_t room = 0, size;
   uint8_t *code;

   cg_reset(f, CG_CALL_C);
   cg_block_new(f);
   cg_block_begin(f, 0);
   a = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
   if (n < 2)
      v = called(f, obj, n ? "outside-far" : "outside-near", a);
   else if (n % 7 == 3)
      v = cg_add(f, CG_XOR, CG_I64, a, cg_const(f, CG_I64, 5), 0);
   else
   {
      uint32_t other;
      name_of(name, n / 2);
      v = called(f, obj, name, cg_add(f, CG_ADD, CG_I64, a, cg_const(f, CG_I64, n), 0));
      name_of(name, (n * 5 + 1) % n);
      other = called(f, obj, name, a);
      v = cg_add(f, CG_ADD, CG_I64, v, cg_add(f, CG_ADD, CG_I64, other, other, 0), 0);
   }
   v = cg_add(f, CG_ADD, CG_I64, v, cg_const(f, CG_I64, n), 0);
   cg_add(f, CG_RET, CG_VOID, v, 0, 0);
   cg_block_finish(f, 0);
   name_of(name, n);
   code = cg_object_space(obj, 4096, &room);
   size = code ? compile(f, has, code, room) : 0;
   TEST_CHECK(size && size <= room && cg_object_function(obj, cg_object_name(obj, name, strlen(name)), f, size));
}

/* A table of where functions are, and what gives its place */
static void make_table(struct cg_function *f, struct cg_object *obj)
{
   char name[40];
   uint32_t data, i;
   size_t room = 0, size;
   uint8_t *code;

   cg_reset(f, CG_CALL_C);
   cg_block_new(f);
   cg_block_begin(f, 0);
   data = cg_data_symbols(f, FILES * EACH + 1);
   for (i = 0; i <= FILES * EACH; i++)
   {
      if (i == FILES * EACH)
         strcpy(name, "outside-far");
      else
         name_of(name, i);
      cg_data_symbol(f, data, i, cg_object_name(obj, name, strlen(name)));
   }
   cg_add(f, CG_RET, CG_VOID, data, 0, 0);
   cg_block_finish(f, 0);
   code = cg_object_space(obj, 16384, &room);
   size = code ? compile(f, 0, code, room) : 0;
   TEST_CHECK(size && size <= room && cg_object_function(obj, cg_object_name(obj, "table", 5), f, size));
}

static uint64_t find(void *user, const char *name, size_t length)
{
   asked++;
   if (length == 12 && !memcmp(name, "outside-near", 12))
      return (uint64_t)(size_t)user;
   if (length == 11 && !memcmp(name, "outside-far", 11))
      return (uint64_t)(size_t)outside;
   unknown++;
   return 0;
}

static void check(int format, uint32_t files)
{
   struct cg_linker linker;
   struct cg_object objs[FILES + 1];
   struct cg_link_object opened;
   struct cg_function f;
   struct cg_link_symbol sym;
   uint8_t *at = area + 64, *near_one = area;
   uint32_t i, n, wrong = 0;
   run_t *table = NULL;
   char name[40];

   /* What is near: it goes on to the one that is far */
#ifdef __aarch64__
   onward(near_one, (uint64_t)(size_t)outside);
#else
   memcpy(near_one, "\x48\xB8", 2);
   n = 0;
   {
      const uint64_t to = (uint64_t)(size_t)outside;
      memcpy(near_one + 2, &to, 8);
   }
   memcpy(near_one + 10, "\xFF\xE0", 2);
#endif

   cg_linker_init(&linker);
   cg_init(&f);
   asked = unknown = 0;
   for (i = 0; i < files; i++)
   {
      cg_object_init(&objs[i]);
      objs[i].obj_arm64 = ARM64;
      for (n = i * EACH; n < (i + 1) * EACH; n++)
         make(&f, &objs[i], n, 0);
      if (files == FILES && i == 4)
         make_table(&f, &objs[i]);
      TEST_CHECK(cg_object_finish(&objs[i], format));
   }

   /* The last first: what they call is not there yet */
   for (i = files; i--; )
   {
      TEST_CHECK(cg_link_open(&opened, objs[i].obj_file, objs[i].file_size));
      TEST_CHECK(at + cg_link_room(&opened) <= area + AREA);
      TEST_CHECK(cg_linker_add(&linker, &opened, at));
      at += cg_link_room(&opened);
      if (i == 3)
         TEST_CHECK(cg_linker_index(&linker));
   }
   TEST_CHECK(!cg_linker_get(&linker, "f", 1) && !cg_linker_get(&linker, "outside-far", 11));
   TEST_CHECK(cg_linker_finish(&linker, find, near_one));
   /* (each file asks for one once) */
   TEST_CHECK(!unknown && asked == (files == FILES ? 3u : 2u));
   TEST_CHECK(cg_linker_finish(&linker, find, near_one) && asked == (files == FILES ? 3u : 2u));

#ifdef __aarch64__
   __builtin___clear_cache((char*)area, (char*)at);
#endif
   if (files == FILES)
   {
      const uint64_t get = cg_linker_get(&linker, "table", 5);
      TEST_CHECK(get);
      if (get)
         table = (run_t*)(size_t)((run_t)(size_t)get)(0);
   }
   for (n = 0; n < files * EACH; n++)
   {
      run_t run;
      name_of(name, n);
      run    = (run_t)(size_t)cg_linker_get(&linker, name, strlen(name));
      wrong += !run || run(n * 77) != expect(n, n * 77) || (table && table[n] != run);
   }
   TEST_CHECK(!wrong && (!table || table[n] == outside));

   for (i = 0, n = 0; i < linker.objects[0].symbols_size; i++)
   {
      cg_link_symbol(&linker.objects[0], i, &sym);
      n += sym.sym_at != CG_NO;
      TEST_CHECK(sym.sym_at == CG_NO || format == CG_OBJECT_COFF || (sym.sym_size && sym.sym_at + sym.sym_size <= linker.objects[0].code_size));
   }
   TEST_CHECK(n == EACH);

   /* One that is alone and calls what there is not */
   if (files == FILES)
   {
      cg_linker_clear(&linker);
      TEST_CHECK(!cg_linker_get(&linker, "f1", 2));
      TEST_CHECK(cg_link_open(&opened, objs[2].obj_file, objs[2].file_size) && cg_linker_add(&linker, &opened, at));
      TEST_CHECK(!cg_linker_finish(&linker, find, near_one) && unknown == 1);
   }

   /* Damage: not taken, or there is still nothing out of its place */
   {
      const uint32_t size = objs[0].file_size;
      uint32_t taken = 0;
      srand(5);
      for (i = 0; i < 30000; i++)
      {
         const uint32_t cut = i % 4 ? size : (uint32_t)rand() % size;
         uint8_t *copy = (uint8_t*)malloc(cut ? cut : 1);
         memcpy(copy, objs[0].obj_file, cut);
         for (n = 0; n < i % 3 && cut; n++)
         {
            /* (most of it where something is said of the rest) */
            const uint32_t where = (uint32_t)rand() % (i & 8 && cut > 400 ? 400 : cut);
            copy[i & 16 ? where : cut - 1 - where] = (uint8_t)rand();
         }
         if (cg_link_open(&opened, copy, cut))
         {
            struct cg_linker one;
            uint8_t *to = (uint8_t*)malloc(cg_link_room(&opened));
            taken++;
            cg_linker_init(&one);
            TEST_CHECK(cg_linker_add(&one, &opened, to) && cg_linker_index(&one));
            cg_linker_finish(&one, find, near_one);
            cg_linker_free(&one);
            free(to);
         }
         free(copy);
      }
      TEST_CHECK(taken > 100 && taken < 30000);
   }
   for (i = 0; i < files; i++)
      cg_object_free(&objs[i]);
   cg_linker_free(&linker);
   cg_free(&f);
}

int main(void)
{
   area = (uint8_t*)mmap(NULL, AREA, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   if (area == (uint8_t*)MAP_FAILED)
      return 1;
   check(CG_OBJECT_ELF, 1);
   check(CG_OBJECT_ELF, FILES);
#ifndef __aarch64__
   check(CG_OBJECT_COFF, 1);
   check(CG_OBJECT_COFF, FILES);
#endif
   if (test_failures)
      return 1;
   printf("PASS: test_cg_link\n");
   return 0;
}

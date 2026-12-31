/* The loader of the code generator's object files: see cg_link.h. C89. */

#include <stdlib.h>
#include <string.h>

#include "cg_ir.h"
#include "cg_link.h"

/* A jump to anywhere: JMP [RIP + 2], INT3 twice, and where to. ARM64: LDR
 * X16, [PC + 8], BR X16, and that */
#define CGL_JUMP     16u
#define CGL_JUMP_TO  8u

static uint32_t cgl_16(const uint8_t *at)
{
   return at[0] | (uint32_t)at[1] << 8;
}

static uint32_t cgl_32(const uint8_t *at)
{
   return cgl_16(at) | cgl_16(at + 2) << 16;
}

static uint64_t cgl_64(const uint8_t *at)
{
   return cgl_32(at) | (uint64_t)cgl_32(at + 4) << 32;
}

static void cgl_put(uint8_t *at, uint64_t value, int bytes)
{
   while (bytes--)
   {
      *at++   = (uint8_t)value;
      value >>= 8;
   }
}

struct cgl_reloc
{
   uint32_t at;
   uint32_t symbol;
   uint32_t type;           /* 1: the whole address, 4: how far it is */
};

static struct cgl_reloc cgl_reloc_of(const struct cg_link_object *obj, uint32_t which)
{
   const uint8_t *from = obj->link_relocs + (size_t)which * (obj->link_coff ? 10 : 24);
   struct cgl_reloc reloc;
   reloc.at = cgl_32(from);
   if (obj->link_coff)
   {
      reloc.symbol = cgl_32(from + 4);
      reloc.type   = cgl_16(from + 8);
   }
   else
   {
      reloc.type   = cgl_32(from + 8);
      if (obj->link_arm64)
         reloc.type = reloc.type == 257 ? 1 : reloc.type == 283 ? 4 : 0;
      reloc.symbol = cgl_32(from + 12) - 1;
   }
   return reloc;
}

void cg_link_symbol(const struct cg_link_object *obj, uint32_t which, struct cg_link_symbol *sym)
{
   const uint8_t *from = obj->link_symbols + (size_t)which * (obj->link_coff ? 18 : 24);
   if (obj->link_coff && cgl_32(from))
   {
      /* (one of up to 8 is there itself) */
      sym->sym_name   = (const char*)from;
      for (sym->sym_length = 0; sym->sym_length < 8 && from[sym->sym_length]; sym->sym_length++)
         ;
   }
   else
   {
      sym->sym_name   = obj->link_names + cgl_32(from + (obj->link_coff ? 4 : 0));
      sym->sym_length = (uint32_t)strlen(sym->sym_name);
   }
   if (obj->link_coff)
   {
      sym->sym_at   = cgl_16(from + 12) ? cgl_32(from + 8) : CG_NO;
      sym->sym_size = 0;
   }
   else
   {
      sym->sym_at   = cgl_16(from + 6) ? cgl_32(from + 8) : CG_NO;
      sym->sym_size = cgl_32(from + 16);
   }
}

/* Whether there are count of each bytes at a place in the file */
static int cgl_inside(size_t size, uint64_t at, uint64_t count, uint64_t each)
{
   return at <= size && count <= (size - at) / each;
}

static int cgl_open_elf(struct cg_link_object *obj, const uint8_t *file, size_t size)
{
   static const uint8_t magic[] = { 0x7F, 'E', 'L', 'F', 2, 1, 1, 0 };
   /* What the sections after the first, empty one are, and what each of their
    * parts takes */
   static const uint8_t types[] = { 1, 4, 2, 3 }, parts[] = { 1, 24, 24, 1 };
   uint64_t at[4], count[4];
   uint64_t headers;
   int i;

   if (size < 64 || memcmp(file, magic, sizeof(magic)) || cgl_16(file + 16) != 1 || (cgl_16(file + 18) != 62 && cgl_16(file + 18) != 183) || cgl_16(file + 60) != 5)
      return 0;
   headers = cgl_64(file + 40);
   if (!cgl_inside(size, headers, 5, 64))
      return 0;
   for (i = 0; i < 4; i++)
   {
      const uint8_t *header = file + headers + 64 * (i + 1);
      at[i]    = cgl_64(header + 24);
      count[i] = cgl_64(header + 32);
      if (cgl_32(header + 4) != types[i] || count[i] % parts[i] || !cgl_inside(size, at[i], count[i], 1))
         return 0;
      count[i] /= parts[i];
      if (count[i] > 0x7FFFFFFF)
         return 0;
   }
   /* (the first of the symbols is none) */
   if (!count[2] || !count[3])
      return 0;
   obj->link_code    = file + at[0];
   obj->code_size    = (uint32_t)count[0];
   obj->link_relocs  = file + at[1];
   obj->relocs_size  = (uint32_t)count[1];
   obj->link_symbols = file + at[2] + 24;
   obj->symbols_size = (uint32_t)count[2] - 1;
   obj->link_names   = (const char*)file + at[3];
   obj->names_size   = (uint32_t)count[3];
   obj->link_coff    = 0;
   obj->link_arm64   = cgl_16(file + 18) == 183;
   return 1;
}

static int cgl_open_coff(struct cg_link_object *obj, const uint8_t *file, size_t size)
{
   const uint8_t *section = file + 20;
   uint32_t code, relocs, symbols, names;

   if (size < 60 || cgl_16(file) != 0x8664 || cgl_16(file + 2) != 1 || cgl_16(file + 16) || memcmp(section, ".text\0\0\0", 8))
      return 0;
   symbols           = cgl_32(file + 8);
   obj->symbols_size = cgl_32(file + 12);
   obj->code_size    = cgl_32(section + 16);
   code              = cgl_32(section + 20);
   relocs            = cgl_32(section + 24);
   obj->relocs_size  = cgl_16(section + 32);
   if (cgl_32(section + 36) & 0x01000000u)
   {
      /* (more than fit in there: the first says how many, and is one) */
      if (obj->relocs_size != 0xFFFF || !cgl_inside(size, relocs, 1, 10) || !cgl_32(file + relocs))
         return 0;
      obj->relocs_size = cgl_32(file + relocs) - 1;
      relocs          += 10;
   }
   if (!cgl_inside(size, code, obj->code_size, 1) || !cgl_inside(size, relocs, obj->relocs_size, 10)
         || !cgl_inside(size, symbols, obj->symbols_size, 18))
      return 0;
   names = symbols + obj->symbols_size * 18;
   if (!cgl_inside(size, names, 4, 1))
      return 0;
   obj->names_size = cgl_32(file + names);
   if (obj->names_size < 4 || !cgl_inside(size, names, obj->names_size, 1) || (obj->names_size > 4 && file[names + obj->names_size - 1]))
      return 0;
   obj->link_code    = file + code;
   obj->link_relocs  = file + relocs;
   obj->link_symbols = file + symbols;
   obj->link_names   = (const char*)file + names;
   obj->link_coff    = 1;
   return 1;
}

int cg_link_open(struct cg_link_object *obj, const void *file, size_t size)
{
   uint32_t i;

   memset(obj, 0, sizeof(*obj));
   if (size > 0x7FFFFFFF || !(cgl_open_elf(obj, (const uint8_t*)file, size) || cgl_open_coff(obj, (const uint8_t*)file, size)))
      return 0;
   if (!obj->code_size || obj->code_size > 0x40000000 || (!obj->link_coff && obj->link_names[obj->names_size - 1]))
      return 0;

   for (i = 0; i < obj->symbols_size; i++)
   {
      const uint8_t *from = obj->link_symbols + (size_t)i * (obj->link_coff ? 18 : 24);
      const uint32_t name = obj->link_coff ? (cgl_32(from) ? 0 : cgl_32(from + 4)) : cgl_32(from);
      const uint32_t section = cgl_16(from + (obj->link_coff ? 12 : 6));
      const uint64_t at   = obj->link_coff ? cgl_32(from + 8) : cgl_64(from + 8);
      if (name >= obj->names_size || section > 1 || (section && at >= obj->code_size) || (obj->link_coff && from[17]))
         return 0;
      obj->missing_size += !section;
   }
   for (i = 0; i < obj->relocs_size; i++)
   {
      const struct cgl_reloc reloc = cgl_reloc_of(obj, i);
      const uint32_t bytes = reloc.type == 1 ? 8 : 4;
      if ((reloc.type != 1 && reloc.type != 4) || reloc.symbol >= obj->symbols_size
            || obj->code_size < bytes || reloc.at > obj->code_size - bytes)
         return 0;
      if (!obj->link_coff)
      {
         const uint8_t *from = obj->link_relocs + (size_t)i * 24;
         if (cgl_32(from + 4) || cgl_64(from + 16) != (reloc.type == 1 || obj->link_arm64 ? 0 : (uint64_t)0 - 4))
            return 0;
         /* (a B or a BL, where one can be) */
         if (obj->link_arm64 && reloc.type == 4 && ((reloc.at & 3) || (obj->link_code[reloc.at + 3] & 0x7C) != 0x14))
            return 0;
      }
   }
   return 1;
}

size_t cg_link_room(const struct cg_link_object *obj)
{
   return (((size_t)obj->code_size + 15) & ~(size_t)15) + (size_t)obj->missing_size * CGL_JUMP;
}

void cg_linker_init(struct cg_linker *linker)
{
   memset(linker, 0, sizeof(*linker));
}

void cg_linker_free(struct cg_linker *linker)
{
   free(linker->objects);
   free(linker->table);
   free(linker->places);
   memset(linker, 0, sizeof(*linker));
}

void cg_linker_clear(struct cg_linker *linker)
{
   linker->objects_size = 0;
   linker->objects_done = 0;
   /* (a large table is not kept for what comes after) */
   free(linker->table);
   linker->table      = NULL;
   linker->table_room = 0;
}

int cg_linker_add(struct cg_linker *linker, const struct cg_link_object *obj, uint8_t *to)
{
   if (linker->objects_size == linker->objects_room)
   {
      const uint32_t room = linker->objects_room ? linker->objects_room * 2 : 4;
      void *more = realloc(linker->objects, room * sizeof(*linker->objects));
      if (!more)
         return 0;
      linker->objects      = (struct cg_link_object*)more;
      linker->objects_room = room;
   }
   memcpy(to, obj->link_code, obj->code_size);
   linker->objects[linker->objects_size]           = *obj;
   linker->objects[linker->objects_size++].link_to = to;
   /* (it is not in there) */
   free(linker->table);
   linker->table      = NULL;
   linker->table_room = 0;
   return 1;
}

static uint32_t cgl_hash(const char *name, size_t length)
{
   uint32_t hash = 2166136261u;
   while (length--)
      hash = (hash ^ (uint8_t)*name++) * 16777619u;
   return hash ^ hash >> 15;
}

int cg_linker_index(struct cg_linker *linker)
{
   uint32_t i, k, room = 64;
   size_t names = 0;

   for (i = 0; i < linker->objects_size; i++)
      names += linker->objects[i].symbols_size - linker->objects[i].missing_size;
   while (room < names * 2)
   {
      if (room & 0x20000000)
         return 0;
      room *= 2;
   }
   free(linker->table);
   linker->table_room = 0;
   linker->table      = (uint32_t*)calloc(room, 2 * sizeof(uint32_t));
   if (!linker->table)
      return 0;
   linker->table_room = room;
   for (i = 0; i < linker->objects_size; i++)
      for (k = 0; k < linker->objects[i].symbols_size; k++)
      {
         struct cg_link_symbol sym;
         uint32_t at;
         cg_link_symbol(&linker->objects[i], k, &sym);
         if (sym.sym_at == CG_NO)
            continue;
         at = cgl_hash(sym.sym_name, sym.sym_length) & (room - 1);
         while (linker->table[at * 2])
            at = (at + 1) & (room - 1);
         linker->table[at * 2]     = i + 1;
         linker->table[at * 2 + 1] = k;
      }
   return 1;
}

static uint64_t cgl_is(const struct cg_link_object *obj, uint32_t which, const char *name, size_t length)
{
   struct cg_link_symbol sym;
   cg_link_symbol(obj, which, &sym);
   return sym.sym_at != CG_NO && sym.sym_length == length && !memcmp(sym.sym_name, name, length)
      ? (uint64_t)(size_t)obj->link_to + sym.sym_at : 0;
}

uint64_t cg_linker_get(const struct cg_linker *linker, const char *name, size_t length)
{
   uint32_t i, k;
   uint64_t found;

   if (linker->table_room)
   {
      const uint32_t mask = linker->table_room - 1;
      for (i = cgl_hash(name, length) & mask; linker->table[i * 2]; i = (i + 1) & mask)
         if ((found = cgl_is(&linker->objects[linker->table[i * 2] - 1], linker->table[i * 2 + 1], name, length)))
            return found;
      return 0;
   }
   for (i = linker->objects_size; i--; )
      for (k = 0; k < linker->objects[i].symbols_size; k++)
         if ((found = cgl_is(&linker->objects[i], k, name, length)))
            return found;
   return 0;
}

static int cgl_near(const struct cg_link_object *obj, uint64_t from, uint64_t to)
{
   if (obj->link_arm64)
      return to - from + 0x8000000u <= 0xFFFFFFCu;
   return to - from + 0x80000000u <= 0xFFFFFFFFu;
}

int cg_linker_finish(struct cg_linker *linker, cg_link_find_t find, void *user)
{
   uint32_t i, k;

   /* (one alone has nothing that it asks for) */
   if (linker->objects_size > 1 && !linker->table_room && !cg_linker_index(linker))
      return 0;
   for (i = linker->objects_done; i < linker->objects_size; i++)
   {
      const struct cg_link_object *obj = &linker->objects[i];
      uint8_t *jump = obj->link_to + ((obj->code_size + 15) & ~15u);

      if (obj->symbols_size > linker->places_room)
      {
         void *more = realloc(linker->places, (size_t)obj->symbols_size * 2 * sizeof(*linker->places));
         if (!more)
            return 0;
         linker->places      = (uint32_t*)more;
         linker->places_room = obj->symbols_size * 2;
      }

      /* A jump to each that is somewhere else: also where it is is found
       * there */
      for (k = 0; k < obj->symbols_size; k++)
      {
         struct cg_link_symbol sym;
         uint64_t to = 0;
         cg_link_symbol(obj, k, &sym);
         if (sym.sym_at != CG_NO)
         {
            linker->places[k] = sym.sym_at;
            continue;
         }
         if (linker->objects_size > 1)
            to = cg_linker_get(linker, sym.sym_name, sym.sym_length);
         if (!to)
            to = find(user, sym.sym_name, sym.sym_length);
         if (!to)
            return 0;
         cgl_put(jump, obj->link_arm64 ? 0x58000050u : 0x000225FFu, 4);
         cgl_put(jump + 4, obj->link_arm64 ? 0xD61F0200u : 0xCCCC0000u, 4);
         cgl_put(jump + CGL_JUMP_TO, to, 8);
         linker->places[k] = (uint32_t)(jump - obj->link_to) | 0x80000000u;
         jump += CGL_JUMP;
      }

      for (k = 0; k < obj->relocs_size; k++)
      {
         const struct cgl_reloc reloc = cgl_reloc_of(obj, k);
         const uint32_t place = linker->places[reloc.symbol];
         uint8_t *at = obj->link_to + reloc.at;
         uint64_t to = (uint64_t)(size_t)(obj->link_to + (place & 0x7FFFFFFFu));
         if (place & 0x80000000u)
         {
            const uint64_t there = cgl_64(obj->link_to + (place & 0x7FFFFFFFu) + CGL_JUMP_TO);
            if (reloc.type == 1 || cgl_near(obj, (uint64_t)(size_t)at + (obj->link_arm64 ? 0 : 4), there))
               to = there;
         }
         if (reloc.type == 1)
            cgl_put(at, to, 8);
         else if (obj->link_arm64)
            cgl_put(at, (cgl_32(at) & 0xFC000000u) | ((to - (uint64_t)(size_t)at) >> 2 & 0x3FFFFFF), 4);
         else
            cgl_put(at, to - (uint64_t)(size_t)at - 4, 4);
      }
      linker->objects_done = i + 1;
   }
   return 1;
}

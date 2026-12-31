/* The code generator's functions as an object file: see cg_object.h. C89. */

#include <stdlib.h>
#include <string.h>

#include "cg_object.h"

/* The headers of both formats fit in front of the code */
#define CGO_CODE_AT  64u
#define CGO_LARGEST  0x20000000u

static int cgo_grow(struct cg_object *obj, void **data, uint32_t *room, uint32_t need, size_t each)
{
   uint32_t now = *room ? *room : 256;
   void *more;

   if (need <= *room)
      return 1;
   while (now < need)
      now *= 2;
   more = need > CGO_LARGEST ? NULL : realloc(*data, now * each);
   if (!more)
   {
      obj->obj_failed = 1;
      return 0;
   }
   *data = more;
   *room = now;
   return 1;
}

void cg_object_init(struct cg_object *obj)
{
   memset(obj, 0, sizeof(*obj));
   obj->file_size  = CGO_CODE_AT;
   obj->names_size = 4;    /* COFF has their size there, ELF a name that is none */
}

void cg_object_free(struct cg_object *obj)
{
   free(obj->obj_file);
   free(obj->obj_names);
   free(obj->obj_symbols);
   free(obj->obj_relocs);
   free(obj->obj_table);
   cg_object_init(obj);
}

void cg_object_reset(struct cg_object *obj)
{
   obj->file_size     = CGO_CODE_AT;
   obj->names_size    = 4;
   obj->symbols_size  = 0;
   obj->relocs_size   = 0;
   obj->obj_functions = 0;
   obj->obj_failed    = 0;
   if (obj->obj_table)
      memset(obj->obj_table, 0, obj->table_room * sizeof(*obj->obj_table));
}

static uint32_t cgo_hash(const char *name, size_t length)
{
   uint32_t h = 2166136261u;
   while (length--)
      h = (h ^ (unsigned char)*name++) * 16777619u;
   return h ^ (h >> 15);
}

static int cgo_table(struct cg_object *obj)
{
   const uint32_t room = obj->table_room ? obj->table_room * 2 : 1024;
   uint32_t *table = (uint32_t*)calloc(room, sizeof(*table));
   uint32_t i;

   if (!table)
   {
      obj->obj_failed = 1;
      return 0;
   }
   for (i = 0; i < obj->symbols_size; i++)
   {
      const char *name = obj->obj_names + obj->obj_symbols[i].sym_name;
      uint32_t h = cgo_hash(name, strlen(name)) & (room - 1);
      while (table[h])
         h = (h + 1) & (room - 1);
      table[h] = i + 1;
   }
   free(obj->obj_table);
   obj->obj_table  = table;
   obj->table_room = room;
   return 1;
}

uint32_t cg_object_name(struct cg_object *obj, const char *name, size_t length)
{
   void *data;
   uint32_t h;

   if (obj->obj_failed || length > 0xFFFF)
   {
      obj->obj_failed = 1;
      return 0;
   }
   if (obj->symbols_size * 2 >= obj->table_room && !cgo_table(obj))
      return 0;
   for (h = cgo_hash(name, length) & (obj->table_room - 1); obj->obj_table[h]; h = (h + 1) & (obj->table_room - 1))
   {
      const char *other = obj->obj_names + obj->obj_symbols[obj->obj_table[h] - 1].sym_name;
      if (!strncmp(other, name, length) && !other[length])
         return obj->obj_table[h] - 1;
   }

   data = obj->obj_names;
   if (!cgo_grow(obj, &data, &obj->names_room, obj->names_size + (uint32_t)length + 1, 1))
      return 0;
   obj->obj_names = (char*)data;
   data = obj->obj_symbols;
   if (!cgo_grow(obj, &data, &obj->symbols_room, obj->symbols_size + 1, sizeof(*obj->obj_symbols)))
      return 0;
   obj->obj_symbols = (struct cg_object_symbol*)data;

   memcpy(obj->obj_names + obj->names_size, name, length);
   obj->obj_names[obj->names_size + length]          = 0;
   obj->obj_symbols[obj->symbols_size].sym_name = obj->names_size;
   obj->obj_symbols[obj->symbols_size].sym_at   = CG_NO;
   obj->obj_symbols[obj->symbols_size].sym_size = 0;
   obj->obj_symbols[obj->symbols_size].sym_inside = 0;
   obj->names_size  += (uint32_t)length + 1;
   obj->obj_table[h] = ++obj->symbols_size;
   return obj->symbols_size - 1;
}

void cg_object_inside(struct cg_object *obj, uint32_t symbol)
{
   if (symbol < obj->symbols_size)
      obj->obj_symbols[symbol].sym_inside = 1;
}

uint8_t *cg_object_space(struct cg_object *obj, size_t least, size_t *room)
{
   void *data = obj->obj_file;
   if (obj->obj_failed || least > CGO_LARGEST
         || !cgo_grow(obj, &data, &obj->file_room, obj->file_size + (uint32_t)least, 1))
      return NULL;
   obj->obj_file = (uint8_t*)data;
   *room         = obj->file_room - obj->file_size;
   return obj->obj_file + obj->file_size;
}

int cg_object_function(struct cg_object *obj, uint32_t symbol, const struct cg_function *f, size_t size)
{
   void *data = obj->obj_relocs;
   const uint32_t at = obj->file_size - CGO_CODE_AT;
   uint32_t i;

   if (obj->obj_failed || symbol >= obj->symbols_size || obj->obj_symbols[symbol].sym_at != CG_NO
         || !cgo_grow(obj, &data, &obj->relocs_room, obj->relocs_size + f->relocs_size, sizeof(*obj->obj_relocs)))
      return 0;
   obj->obj_relocs = (struct cg_reloc*)data;
   for (i = 0; i < f->relocs_size; i++)
   {
      obj->obj_relocs[obj->relocs_size]             = f->relocs[i];
      obj->obj_relocs[obj->relocs_size++].reloc_at += at;
   }
   obj->obj_symbols[symbol].sym_at   = at;
   obj->obj_symbols[symbol].sym_size = (uint32_t)size;
   obj->file_size += (uint32_t)size;
   obj->obj_functions++;

   /* What is between two is never run into: INT3, or nothing that ARM64 has */
   data = obj->obj_file;
   if (!cgo_grow(obj, &data, &obj->file_room, obj->file_size + 16, 1))
      return 0;
   obj->obj_file = (uint8_t*)data;
   while (obj->file_size & 15)
      obj->obj_file[obj->file_size++] = obj->obj_arm64 ? 0 : 0xCC;
   return 1;
}

/* -- the file ------------------------------------------------------------ */

static uint8_t *cgo_put(uint8_t *to, uint64_t number, int bytes)
{
   while (bytes--)
   {
      *to++    = (uint8_t)number;
      number >>= 8;
   }
   return to;
}

static uint8_t *cgo_elf_section(uint8_t *to, uint32_t name, uint32_t type, uint32_t flags,
      uint32_t at, uint32_t size, uint32_t link, uint32_t info, uint32_t align, uint32_t each)
{
   to = cgo_put(to, name, 4);
   to = cgo_put(to, type, 4);
   to = cgo_put(to, flags, 8);
   to = cgo_put(to, 0, 8);
   to = cgo_put(to, at, 8);
   to = cgo_put(to, size, 8);
   to = cgo_put(to, link, 4);
   to = cgo_put(to, info, 4);
   to = cgo_put(to, align, 8);
   return cgo_put(to, each, 8);
}

static uint32_t cgo_elf(struct cg_object *obj)
{
   static const char sections[] = ".text\0.rela.text\0.symtab\0.strtab";
   static const uint8_t magic[] = { 0x7F, 'E', 'L', 'F', 2, 1, 1, 0 };
   const uint32_t code    = obj->file_size - CGO_CODE_AT;
   const uint32_t relocs  = obj->file_size;
   const uint32_t symbols = relocs + obj->relocs_size * 24;
   const uint32_t names   = symbols + (obj->symbols_size + 1) * 24;
   const uint32_t extra   = obj->names_size;
   const uint32_t headers = (names + extra + (uint32_t)sizeof(sections) + 7) & ~7u;
   const uint32_t size    = headers + 5 * 64;
   void *data = obj->obj_file;
   uint8_t *to;
   uint32_t i;

   if (!cgo_grow(obj, &data, &obj->file_room, size, 1))
      return 0;
   obj->obj_file = (uint8_t*)data;

   to = obj->obj_file;
   memset(to, 0, CGO_CODE_AT);
   memcpy(to, magic, sizeof(magic));
   to = cgo_put(to + 16, 1, 2);        /* to be linked */
   to = cgo_put(to, obj->obj_arm64 ? 183 : 62, 2);
   to = cgo_put(to, 1, 4);
   to = cgo_put(to + 16, headers, 8);
   to = cgo_put(to, 0, 4);
   to = cgo_put(to, 64, 2);
   to = cgo_put(to + 4, 64, 2);
   to = cgo_put(to, 5, 2);
   cgo_put(to, 4, 2);

   to = obj->obj_file + relocs;
   for (i = 0; i < obj->relocs_size; i++)
   {
      to = cgo_put(to, obj->obj_relocs[i].reloc_at, 8);
      /* R_AARCH64_ABS64, R_AARCH64_CALL26; R_X86_64_64, R_X86_64_PLT32 */
      if (obj->obj_arm64)
         to = cgo_put(to, obj->obj_relocs[i].reloc_whole ? 257 : 283, 4);
      else
         to = cgo_put(to, obj->obj_relocs[i].reloc_whole ? 1 : 4, 4);
      to = cgo_put(to, obj->obj_relocs[i].reloc_symbol + 1, 4);
      to = cgo_put(to, obj->obj_relocs[i].reloc_whole || obj->obj_arm64 ? 0 : (uint64_t)0 - 4, 8);
   }
   memset(to, 0, 24);
   to += 24;
   for (i = 0; i < obj->symbols_size; i++)
   {
      const struct cg_object_symbol *sym = &obj->obj_symbols[i];
      const int here = sym->sym_at != CG_NO;
      to = cgo_put(to, sym->sym_name, 4);
      to = cgo_put(to, here ? 0x12 : 0x10, 2);
      to = cgo_put(to, (uint64_t)here, 2);
      to = cgo_put(to, here ? sym->sym_at : 0, 8);
      to = cgo_put(to, sym->sym_size, 8);
   }
   memcpy(to, obj->obj_names, obj->names_size);
   memset(to, 0, 4);
   memcpy(to + extra, sections, sizeof(sections));
   memset(to + extra + sizeof(sections), 0, headers - (names + extra + (uint32_t)sizeof(sections)));

   to = obj->obj_file + headers;
   memset(to, 0, 64);
   to = cgo_elf_section(to + 64, extra,      1, 6, CGO_CODE_AT, code, 0, 0, 16, 0);
   to = cgo_elf_section(to,      extra + 6,  4, 0x40, relocs, obj->relocs_size * 24, 3, 1, 8, 24);
   to = cgo_elf_section(to,      extra + 17, 2, 0, symbols, (obj->symbols_size + 1) * 24, 4, 1, 8, 24);
   cgo_elf_section(to,           extra + 25, 3, 0, names, extra + (uint32_t)sizeof(sections), 0, 0, 1, 0);
   return size;
}

static uint32_t cgo_coff(struct cg_object *obj)
{
   const uint32_t code    = obj->file_size - CGO_CODE_AT;
   const uint32_t many    = obj->relocs_size >= 0xFFFF;   /* then the first says how many */
   const uint32_t relocs  = obj->file_size;
   const uint32_t symbols = relocs + (obj->relocs_size + many) * 10;
   const uint32_t names   = symbols + obj->symbols_size * 18;
   const uint32_t size    = names + obj->names_size;
   void *data = obj->obj_file;
   uint8_t *to;
   uint32_t i;

   if (!cgo_grow(obj, &data, &obj->file_room, size, 1))
      return 0;
   obj->obj_file = (uint8_t*)data;

   to = obj->obj_file;
   memset(to, 0, CGO_CODE_AT);
   to = cgo_put(to, 0x8664, 2);
   to = cgo_put(to, 1, 2);
   to = cgo_put(to + 4, symbols, 4);
   to = cgo_put(to, obj->symbols_size, 4);
   to = cgo_put(to, 0, 4);

   memcpy(to, ".text", 5);
   to = cgo_put(to + 16, code, 4);
   to = cgo_put(to, CGO_CODE_AT, 4);
   to = cgo_put(to, relocs, 4);
   to = cgo_put(to + 4, many ? 0xFFFF : obj->relocs_size, 2);
   /* code, to be run and read, aligned to 16 */
   cgo_put(to + 2, 0x60500020u | (many ? 0x01000000u : 0), 4);

   to = obj->obj_file + relocs;
   if (many)
   {
      to = cgo_put(to, obj->relocs_size + 1, 4);
      to = cgo_put(to, 0, 6);
   }
   for (i = 0; i < obj->relocs_size; i++)
   {
      to = cgo_put(to, obj->obj_relocs[i].reloc_at, 4);
      to = cgo_put(to, obj->obj_relocs[i].reloc_symbol, 4);
      to = cgo_put(to, obj->obj_relocs[i].reloc_whole ? 1 : 4, 2);  /* IMAGE_REL_AMD64_ADDR64, IMAGE_REL_AMD64_REL32 */
   }
   for (i = 0; i < obj->symbols_size; i++)
   {
      const struct cg_object_symbol *sym = &obj->obj_symbols[i];
      const char *name    = obj->obj_names + sym->sym_name;
      const size_t length = strlen(name);
      const int here      = sym->sym_at != CG_NO;
      memset(to, 0, 8);
      if (length <= 8)
         memcpy(to, name, length);
      else
         cgo_put(to + 4, sym->sym_name, 4);
      to = cgo_put(to + 8, here ? sym->sym_at : 0, 4);
      to = cgo_put(to, (uint64_t)here, 2);
      to = cgo_put(to, 0x20, 2);
      to = cgo_put(to, 2, 2);
   }
   memcpy(to, obj->obj_names, obj->names_size);
   cgo_put(to, obj->names_size, 4);
   return size;
}

/* How far it is from a call to what is in here is known: nobody has to put
 * it in when it is loaded. (Of the functions for others too: which one of a
 * name it is is not in question.) What is left of the symbols after that has
 * new numbers */
static void cgo_inside(struct cg_object *obj)
{
   uint32_t i, k;

   for (i = 0, k = 0; i < obj->relocs_size; i++)
   {
      const struct cg_reloc reloc = obj->obj_relocs[i];
      struct cg_object_symbol *sym = &obj->obj_symbols[reloc.reloc_symbol];
      if (sym->sym_at != CG_NO && !reloc.reloc_whole && obj->obj_arm64)
      {
         /* By 4 bytes, in the lower 26 bits of the B or BL that is there */
         uint8_t *const at  = obj->obj_file + CGO_CODE_AT + reloc.reloc_at;
         const uint32_t far_away = (sym->sym_at - reloc.reloc_at) >> 2 & 0x3FFFFFF;
         cgo_put(at, far_away | (uint32_t)(at[3] & 0xFC) << 24, 4);
      }
      else if (sym->sym_at != CG_NO && !reloc.reloc_whole)
         cgo_put(obj->obj_file + CGO_CODE_AT + reloc.reloc_at, (uint64_t)sym->sym_at - reloc.reloc_at - 4, 4);
      else
      {
         sym->sym_inside      = 0;
         obj->obj_relocs[k++] = reloc;
      }
   }
   obj->relocs_size = k;

   /* (the table of the names is not used after this) */
   for (i = 0, k = 0; i < obj->symbols_size; i++)
      if (!obj->obj_symbols[i].sym_inside || obj->obj_symbols[i].sym_at == CG_NO)
      {
         obj->obj_table[i]   = k;
         obj->obj_symbols[k++] = obj->obj_symbols[i];
      }
   obj->symbols_size = k;
   for (i = 0; i < obj->relocs_size; i++)
      obj->obj_relocs[i].reloc_symbol = obj->obj_table[obj->obj_relocs[i].reloc_symbol];
}

size_t cg_object_finish(struct cg_object *obj, int format)
{
   uint32_t size;
   /* (from one end of it to the other is as far as ARM64 goes at once) */
   if (obj->obj_failed || !obj->obj_functions || (obj->obj_arm64 && (format == CG_OBJECT_COFF || obj->file_size > 0x7000000)))
      return 0;
   cgo_inside(obj);
   size = format == CG_OBJECT_COFF ? cgo_coff(obj) : cgo_elf(obj);
   if (obj->obj_failed)
      return 0;
   obj->file_size = size;
   return size;
}

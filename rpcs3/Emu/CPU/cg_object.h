/* The code generator's functions as an object file, for the loader that
 * takes a compiler's: ELF, or COFF for Windows. Built where it is written:
 * the code goes into the file as it is made. C89. */

#ifndef CG_OBJECT_H
#define CG_OBJECT_H

#include <stddef.h>
#include <stdint.h>

#include "cg_ir.h"

#ifdef __cplusplus
extern "C" {
#endif

enum cg_object_format { CG_OBJECT_ELF, CG_OBJECT_COFF };

struct cg_object_symbol
{
   uint32_t sym_name;      /* where in the names */
   uint32_t sym_at;        /* in the code; CG_NO: somewhere else */
   uint32_t sym_size;
   uint32_t sym_inside;    /* nobody else is to know of it */
};

struct cg_object
{
   uint8_t                 *obj_file;
   char                    *obj_names;
   struct cg_object_symbol *obj_symbols;
   struct cg_reloc         *obj_relocs;
   uint32_t                *obj_table;   /* symbols by their names: number + 1 */
   uint32_t file_size,    file_room;
   uint32_t names_size,   names_room;
   uint32_t symbols_size, symbols_room;
   uint32_t relocs_size,  relocs_room;
   uint32_t table_room;                  /* a power of two */
   uint32_t obj_functions;
   int      obj_failed;                  /* no memory, or too large */
   int      obj_arm64;                   /* it is ARM64's code: for who has it set after
                                          * cg_object_init. There is no COFF of it */
};

void cg_object_init(struct cg_object *obj);
void cg_object_free(struct cg_object *obj);

/* Empty again, for another file, with the memory it has */
void cg_object_reset(struct cg_object *obj);

/* The symbol of this name: what cg_call is given */
uint32_t cg_object_name(struct cg_object *obj, const char *name, size_t length);

/* A function that is only for others in here: it has no name in the file,
 * but for when its address is somewhere */
void cg_object_inside(struct cg_object *obj, uint32_t symbol);

/* Where the next function's code goes, and how much room is there: least at
 * the least. NULL without memory */
uint8_t *cg_object_space(struct cg_object *obj, size_t least, size_t *room);

/* That much of it is symbol's function, f as it was compiled. 0 when there
 * is one of this name */
int cg_object_function(struct cg_object *obj, uint32_t symbol, const struct cg_function *f, size_t size);

/* The file, in obj_file. Its size, or 0; nothing can be added after */
size_t cg_object_finish(struct cg_object *obj, int format);

#ifdef __cplusplus
}
#endif

#endif

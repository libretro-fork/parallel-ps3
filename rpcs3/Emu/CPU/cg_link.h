/* Loads the object files of cg_object.h: the code goes to where it is to
 * run, straight from the file, and what it calls is put into it there. Files
 * of others are not taken. C89. */

#ifndef CG_LINK_H
#define CG_LINK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A file, which has to stay for as long as this is used */
struct cg_link_object
{
   const uint8_t *link_code;
   const uint8_t *link_relocs;
   const uint8_t *link_symbols;
   const char    *link_names;
   uint8_t       *link_to;        /* where the code was put */
   uint32_t       code_size;
   uint32_t       relocs_size;
   uint32_t       symbols_size;
   uint32_t       names_size;
   uint32_t       missing_size;   /* symbols that are somewhere else */
   int            link_coff;
   int            link_arm64;
};

struct cg_linker
{
   struct cg_link_object *objects;
   uint32_t               objects_size;
   uint32_t               objects_room;
   uint32_t               objects_done;  /* these are ready to run */
   uint32_t              *table;         /* object and symbol by the name, two each */
   uint32_t               table_room;    /* a power of two, or 0: there is no table */
   uint32_t              *places;        /* for each symbol of one the number of its jump */
   uint32_t               places_room;
};

struct cg_link_symbol
{
   const char *sym_name;          /* not always with a 0 at its end */
   uint32_t    sym_length;
   uint32_t    sym_at;            /* in the code; CG_NO: somewhere else */
   uint32_t    sym_size;          /* 0: the file does not say */
};

/* Where the function of this name is, 0: nowhere, which there must not be */
typedef uint64_t (*cg_link_find_t)(void *user, const char *name, size_t length);

/* 1 when it is a file of cg_object.h and nothing in it is out of its place */
int cg_link_open(struct cg_link_object *obj, const void *file, size_t size);
void cg_link_symbol(const struct cg_link_object *obj, uint32_t which, struct cg_link_symbol *sym);

/* How much memory it is to have, aligned to 16: the code, and a jump for
 * each function it calls that may be too far away for a call */
size_t cg_link_room(const struct cg_link_object *obj);

void cg_linker_init(struct cg_linker *linker);
void cg_linker_free(struct cg_linker *linker);

/* No object any more. What was loaded stays where it is */
void cg_linker_clear(struct cg_linker *linker);

/* One more, into memory with that much room. 0: no memory for it */
int cg_linker_add(struct cg_linker *linker, const struct cg_link_object *obj, uint8_t *to);

/* What makes cg_linker_get fast for all there are now. 0: no memory */
int cg_linker_index(struct cg_linker *linker);

/* Where a function of one of them is, 0: in none */
uint64_t cg_linker_get(const struct cg_linker *linker, const char *name, size_t length);

/* Makes those that were added since the last time ready to run. What is in
 * none of the objects find is asked for. 0: that did not know one, or there
 * is no memory. (On ARM64 the processor is to be told of new code: that is
 * for who asked for it) */
int cg_linker_finish(struct cg_linker *linker, cg_link_find_t find, void *user);

#ifdef __cplusplus
}
#endif

#endif

#ifndef PTR_LIST_H__
#define PTR_LIST_H__

/* Pointers in no order, one piece of memory that is kept: added at the end,
 * and one taken out has the last put in its place. For a set that changes
 * all the time and that is mostly walked - the textures and framebuffers
 * that reach into a megabyte of the console's memory from before it
 * (Emu/RSX/Common/texture_cache_utils.h) - where an STL hash set allocated
 * and freed a node for each change. The owner's thread alone. C89.
 *
 * Plain data: zeroed, a list is empty; freed, it is empty again. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ptr_list
{
   void   **items;   /* the first count hold the pointers */
   uint32_t count;
   uint32_t cap;
} ptr_list_t;

/* 1 where @p is in it */
int ptr_list_has(const ptr_list_t *l, const void *p);

/* 1: @p is in it, added unless it was there; 0: out of memory, nothing
 * changed */
int ptr_list_add(ptr_list_t *l, void *p);

/* 1: @p taken out; 0: it was not there. The walk from items to items + count
 * ends here: the last pointer has moved */
int ptr_list_remove(ptr_list_t *l, const void *p);

/* Its memory freed, the list empty (what it pointed to is the caller's) */
void ptr_list_free(ptr_list_t *l);

#ifdef __cplusplus
}
#endif

#endif

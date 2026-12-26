/* Pointers in no order, in memory that is kept (ptr_list.h). */

#include "ptr_list.h"

#include <stdlib.h>
#include <string.h>

/* Where @p is, or count. From the end: what was added last is what is asked
 * for most, a framebuffer set up again */
static uint32_t ptr_list_at(const ptr_list_t *l, const void *p)
{
   uint32_t i;
   for (i = l->count; i; i--)
      if (l->items[i - 1] == p)
         return i - 1;
   return l->count;
}

int ptr_list_has(const ptr_list_t *l, const void *p)
{
   return ptr_list_at(l, p) != l->count;
}

int ptr_list_add(ptr_list_t *l, void *p)
{
   if (ptr_list_has(l, p))
      return 1;

   if (l->count == l->cap)
   {
      uint32_t cap = l->cap ? l->cap * 2 : 8;
      void **items;
      if (cap <= l->cap || cap > ((size_t)-1) / sizeof(*items))
         return 0;
      if (!(items = (void**)realloc(l->items, cap * sizeof(*items))))
         return 0;
      l->items = items;
      l->cap   = cap;
   }

   l->items[l->count++] = p;
   return 1;
}

int ptr_list_remove(ptr_list_t *l, const void *p)
{
   uint32_t at = ptr_list_at(l, p);
   if (at == l->count)
      return 0;
   l->items[at] = l->items[--l->count];
   return 1;
}

void ptr_list_free(ptr_list_t *l)
{
   free(l->items);
   memset(l, 0, sizeof(*l));
}

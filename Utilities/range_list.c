/* A short list of address ranges: see range_list.h. C89. */

#include "range_list.h"

#include <stdlib.h>
#include <string.h>

void range_list_init(struct range_list *list)
{
   list->list_more  = NULL;
   list->list_count = 0;
   list->list_size  = 0;
}

void range_list_free(struct range_list *list)
{
   free(list->list_more);
   range_list_init(list);
}

void range_list_clear(struct range_list *list)
{
   list->list_count = 0;
}

struct range_list_range *range_list_ranges(struct range_list *list)
{
   return list->list_more ? list->list_more : list->list_room;
}

const struct range_list_range *range_list_ranges_const(const struct range_list *list)
{
   return list->list_more ? list->list_more : list->list_room;
}

int range_list_reserve(struct range_list *list, uint32_t count)
{
   struct range_list_range *more;
   uint32_t size = list->list_more ? list->list_size : RANGE_LIST_ROOM;

   if (count <= size)
      return 1;
   while (size < count)
      size *= 2;
   if (!(more = (struct range_list_range*)realloc(list->list_more, size * sizeof(*more))))
      return 0;
   if (!list->list_more)
      memcpy(more, list->list_room, list->list_count * sizeof(*more));
   list->list_more = more;
   list->list_size = size;
   return 1;
}

int range_list_copy(struct range_list *list, const struct range_list *from)
{
   if (list == from)
      return 1;
   if (!range_list_reserve(list, from->list_count))
      return 0;
   memcpy(range_list_ranges(list), range_list_ranges_const(from), from->list_count * sizeof(struct range_list_range));
   list->list_count = from->list_count;
   return 1;
}

/* Into a free place, or at the end */
static int range_list_put(struct range_list *list, uint32_t first, uint32_t last)
{
   struct range_list_range *ranges = range_list_ranges(list);
   uint32_t i;

   for (i = 0; i < list->list_count && ranges[i].range_first <= ranges[i].range_last; i++) {}
   if (i == list->list_count)
   {
      if (!range_list_reserve(list, i + 1))
         return 0;
      ranges = range_list_ranges(list);
      list->list_count++;
   }
   ranges[i].range_first = first;
   ranges[i].range_last  = last;
   return 1;
}

int range_list_merge(struct range_list *list, uint32_t first, uint32_t last)
{
   struct range_list_range *ranges = range_list_ranges(list);
   struct range_list_range *into   = NULL;
   uint32_t i;

   if (first > last)
      return 1;

   for (i = 0; i < list->list_count; i++)
   {
      struct range_list_range *range = &ranges[i];

      if (     range->range_first > range->range_last
            || (last  != 0xFFFFFFFFu && range->range_first > last + 1)
            || (first != 0 && range->range_last < first - 1))
         continue;
      if (range->range_first < first)
         first = range->range_first;
      if (range->range_last > last)
         last = range->range_last;
      if (!into)
         into = range;
      else
      {
         range->range_first = 0xFFFFFFFFu;
         range->range_last  = 0;
      }
   }

   if (!into)
      return range_list_put(list, first, last);
   into->range_first = first;
   into->range_last  = last;
   return 1;
}

int range_list_exclude(struct range_list *list, uint32_t first, uint32_t last)
{
   const uint32_t count = list->list_count;
   uint32_t i;

   if (first > last)
      return 1;

   for (i = 0; i < count; i++)
   {
      /* (they move when one is added) */
      struct range_list_range *range = &range_list_ranges(list)[i];
      const uint32_t end = range->range_last;

      if (range->range_first > end || range->range_first > last || end < first)
         continue;
      if (range->range_first < first)
      {
         range->range_last = first - 1;
         if (end > last && !range_list_put(list, last + 1, end))
            return 0;
      }
      else if (end > last)
         range->range_first = last + 1;
      else
      {
         range->range_first = 0xFFFFFFFFu;
         range->range_last  = 0;
      }
   }
   return 1;
}

int range_list_overlaps(const struct range_list *list, uint32_t first, uint32_t last)
{
   const struct range_list_range *ranges = range_list_ranges_const(list);
   uint32_t i;

   for (i = 0; i < list->list_count; i++)
      if (ranges[i].range_first <= ranges[i].range_last && ranges[i].range_first <= last && first <= ranges[i].range_last)
         return 1;
   return 0;
}

int range_list_contains(const struct range_list *list, uint32_t first, uint32_t last)
{
   const struct range_list_range *ranges = range_list_ranges_const(list);
   uint32_t i;

   /* (two that lie beside each other are one, so it is in one or in none) */
   for (i = 0; i < list->list_count; i++)
      if (ranges[i].range_first <= first && last <= ranges[i].range_last)
         return 1;
   return 0;
}

int range_list_inside(const struct range_list *list, uint32_t first, uint32_t last)
{
   const struct range_list_range *ranges = range_list_ranges_const(list);
   uint32_t i;

   for (i = 0; i < list->list_count; i++)
      if (ranges[i].range_first <= ranges[i].range_last && (ranges[i].range_first < first || ranges[i].range_last > last))
         return 0;
   return 1;
}

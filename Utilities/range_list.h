/* A short list of address ranges that do not overlap: the memory a flush
 * is to leave alone, the pages that are to be unprotected at once. A range
 * is added, and grows together with those it touches; a range is cut out of
 * all of them.
 *
 * The list has room for a few ranges in itself and allocates only for more,
 * and what it has allocated it keeps when it is emptied.
 *
 * No locks: one thread. C89. */

#ifndef RANGE_LIST_H
#define RANGE_LIST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RANGE_LIST_ROOM 8

/* First address to last. One whose first is above its last is no range: a
 * place in the list that is free */
struct range_list_range
{
   uint32_t range_first;
   uint32_t range_last;
};

struct range_list
{
   struct range_list_range *list_more;   /* the ranges when there are more than there is room for, else NULL */
   uint32_t                 list_count;  /* places, the free ones among them */
   uint32_t                 list_size;   /* of list_more */
   struct range_list_range  list_room[RANGE_LIST_ROOM];
};

void range_list_init(struct range_list *list);
void range_list_free(struct range_list *list);

/* No ranges any more; the memory is kept */
void range_list_clear(struct range_list *list);

struct range_list_range *range_list_ranges(struct range_list *list);
const struct range_list_range *range_list_ranges_const(const struct range_list *list);

/* All these but the last three: 0 when there was no memory, the list as it
 * was or, for exclude, with too much cut away. */

/* Room for so many places */
int range_list_reserve(struct range_list *list, uint32_t count);

int range_list_copy(struct range_list *list, const struct range_list *from);

/* One more: made one with those it overlaps or lies right beside */
int range_list_merge(struct range_list *list, uint32_t first, uint32_t last);

/* Cut out of all of them */
int range_list_exclude(struct range_list *list, uint32_t first, uint32_t last);

/* Whether any of it is in the list */
int range_list_overlaps(const struct range_list *list, uint32_t first, uint32_t last);

/* Whether all of it is */
int range_list_contains(const struct range_list *list, uint32_t first, uint32_t last);

/* Whether all the list is in it */
int range_list_inside(const struct range_list *list, uint32_t first, uint32_t last);

#ifdef __cplusplus
}
#endif

#endif

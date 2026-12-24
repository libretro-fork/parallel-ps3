/* The list of address ranges (Utilities/range_list.c) against a table with
 * one entry an address. */

#include <string.h>

#include "../../../Utilities/range_list.h"
#include "test_common.h"

#define ADDRESSES 256
static unsigned seed = 1;
static unsigned rnd(unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

int main(void)
{
   /* at both ends of the addresses there are, and in the middle */
   static const uint32_t bases[3] = { 0u, 0xFFFFFF00u, 0xC0000000u };
   uint8_t table[ADDRESSES], seen[ADDRESSES];
   unsigned round, i, k, most = 0;

   for (round = 0; round < 3000; round++)
   {
      const uint32_t base = bases[round % 3];
      const unsigned longest = round % 2 ? 6 : 40;
      struct range_list list, other;

      range_list_init(&list);
      range_list_init(&other);
      memset(table, 0, sizeof(table));

      for (k = 0; k < 60; k++)
      {
         const unsigned first = rnd(ADDRESSES);
         unsigned last = first + rnd(longest);
         const int cut = rnd(5) < 2;
         const struct range_list_range *ranges;
         unsigned any = 0, all = 1, in = 1;

         if (last >= ADDRESSES)
            last = ADDRESSES - 1;
         for (i = 0; i < ADDRESSES; i++)
         {
            const int here = i >= first && i <= last;
            any |= here && table[i];
            all &= !here || table[i];
            in  &= here || !table[i];
         }
         TEST_CHECK((unsigned)range_list_overlaps(&list, base + first, base + last) == any);
         TEST_CHECK((unsigned)range_list_contains(&list, base + first, base + last) == all);
         TEST_CHECK((unsigned)range_list_inside(&list, base + first, base + last) == in);

         TEST_CHECK(cut ? range_list_exclude(&list, base + first, base + last) : range_list_merge(&list, base + first, base + last));
         memset(table + first, !cut, last - first + 1);

         /* each address once at most, and no two ranges side by side */
         memset(seen, 0, sizeof(seen));
         ranges = range_list_ranges_const(&list);
         for (i = 0; i < list.list_count; i++)
         {
            uint32_t at;
            if (ranges[i].range_first > ranges[i].range_last)
               continue;
            for (at = ranges[i].range_first - base; at <= ranges[i].range_last - base; at++)
               seen[at]++;
            TEST_CHECK(ranges[i].range_first == base || !table[ranges[i].range_first - base - 1]);
         }
         TEST_CHECK(!memcmp(seen, table, sizeof(seen)));
         if (list.list_count > most)
            most = list.list_count;
      }
      TEST_CHECK(range_list_copy(&other, &list) && other.list_count == list.list_count);
      TEST_CHECK(!memcmp(range_list_ranges(&other), range_list_ranges(&list), list.list_count * sizeof(struct range_list_range)));
      TEST_CHECK(range_list_merge(&list, 5, 4) && range_list_exclude(&list, 5, 4) && list.list_count == other.list_count);
      range_list_clear(&list);
      TEST_CHECK(!range_list_overlaps(&list, 0, 0xFFFFFFFFu) && range_list_inside(&list, 1, 1));
      range_list_free(&list);
      range_list_free(&other);
   }
   TEST_CHECK(most > RANGE_LIST_ROOM);
   printf("test_range_list: up to %u places: %s\n", most, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}

/* The GPU's queries that a game's are made of (query_slots.h) */

#include "query_slots.h"

void rsx_query_slots_reset(struct rsx_query_slots *slots, uint32_t room)
{
   uint32_t i;

   for (i = 0; i < RSX_QUERY_SLOTS; i++)
   {
      slots->slots_free[i] = (uint16_t)i;
      slots->slots_next[i] = RSX_QUERY_NONE;
   }

   for (i = 0; i < RSX_QUERIES; i++)
   {
      slots->slots_first[i] = RSX_QUERY_NONE;
      slots->slots_last[i]  = RSX_QUERY_NONE;
      slots->slots_short[i] = 0;
   }

   slots->slots_free_first = 0;
   slots->slots_free_count = room;
   slots->slots_room       = room;
   slots->slots_now        = RSX_QUERY_NONE;
   slots->slots_open       = RSX_QUERY_NONE;
}

void rsx_query_slots_begin(struct rsx_query_slots *slots, uint32_t query)
{
   rsx_query_slots_drop(slots, query);
   slots->slots_now = query;
}

uint32_t rsx_query_slots_open(struct rsx_query_slots *slots)
{
   const uint32_t query = slots->slots_now;
   uint16_t slot;

   if (query == RSX_QUERY_NONE || slots->slots_open != RSX_QUERY_NONE)
      return RSX_QUERY_NONE;

   if (!slots->slots_free_count)
   {
      slots->slots_short[query] = 1;
      return RSX_QUERY_NONE;
   }

   slot                    = slots->slots_free[slots->slots_free_first];
   slots->slots_free_first = (slots->slots_free_first + 1) % slots->slots_room;
   slots->slots_free_count--;
   slots->slots_next[slot] = RSX_QUERY_NONE;

   if (slots->slots_first[query] == RSX_QUERY_NONE)
      slots->slots_first[query] = slot;
   else
      slots->slots_next[slots->slots_last[query]] = slot;

   slots->slots_last[query] = slot;
   slots->slots_open        = slot;
   return slot;
}

uint32_t rsx_query_slots_close(struct rsx_query_slots *slots)
{
   const uint32_t slot = slots->slots_open;
   slots->slots_open   = RSX_QUERY_NONE;
   return slot;
}

void rsx_query_slots_lost(struct rsx_query_slots *slots)
{
   if (slots->slots_now != RSX_QUERY_NONE)
      slots->slots_short[slots->slots_now] = 1;
}

void rsx_query_slots_drop(struct rsx_query_slots *slots, uint32_t query)
{
   uint32_t slot = slots->slots_first[query];

   while (slot != RSX_QUERY_NONE)
   {
      slots->slots_free[(slots->slots_free_first + slots->slots_free_count) % slots->slots_room] = (uint16_t)slot;
      slots->slots_free_count++;
      slot = slots->slots_next[slot];
   }

   slots->slots_first[query] = RSX_QUERY_NONE;
   slots->slots_last[query]  = RSX_QUERY_NONE;
   slots->slots_short[query] = 0;
}

/* The Direct3D 12 renderer's visibility queries: how much of what a game
 * drew was seen, for the game to read, and for draws that are only made
 * when something was (Common/query_slots.h has whose each slot is).
 *
 * A slot's count is resolved into memory that stays mapped as the list it
 * is in ends; whether it has arrived is told by the lists' fence. What a
 * draw depends on is put together on the GPU: nobody waits for it.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D12_QUERIES_H
#define RSX_D3D12_QUERIES_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <boolean.h>
#include <stdint.h>

#include "../Common/query_slots.h"
#include "d3d12_commands.h"

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_d3d12_queries
{
   struct rsx_query_slots queries_slots;
   ID3D12QueryHeap *queries_heap;
   ID3D12Resource  *queries_buffer;     /* each slot's count, for the CPU */
   const UINT64    *queries_counts;     /* the same, mapped */
   UINT64           queries_values[RSX_QUERY_SLOTS];   /* the fence's once a slot's count is there */
   uint16_t         queries_ended[RSX_QUERY_SLOTS];    /* the slots ended in the open list */
   uint32_t         queries_ended_count;
   ID3D12Resource  *queries_parts;      /* each slot's count, for the GPU to skip by */
   ID3D12Resource  *queries_condition;  /* 0 when nothing that is asked about was seen */
   ID3D12Resource  *queries_constants;  /* a 0 and a 1 */
   UINT64           queries_parts_list;       /* the list, as the value it ends with, that has each to skip by; */
   UINT64           queries_condition_list;   /* they are in no state between lists */
};

/* False: there are none, and everything is taken as seen */
bool rsx_d3d12_queries_make(struct rsx_d3d12_queries *q, ID3D12Device *device);

/* The queue idle */
void rsx_d3d12_queries_free(struct rsx_d3d12_queries *q);

/* The game begins a query, and ends it */
void rsx_d3d12_queries_begin(struct rsx_d3d12_queries *q, uint32_t query);
void rsx_d3d12_queries_end(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands);

/* Before each of the game's draws; and before anything else that draws */
void rsx_d3d12_queries_count(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands);
void rsx_d3d12_queries_pause(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands);

/* Before the open list is run */
void rsx_d3d12_queries_list_ends(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands);

/* The fence's value once all of a query's count is there. Greater than
 * commands_value: the open list is to be run first. 0: there is none */
UINT64 rsx_d3d12_queries_value(const struct rsx_d3d12_queries *q, uint32_t query);

/* The count, when it is there */
uint32_t rsx_d3d12_queries_result(const struct rsx_d3d12_queries *q, uint32_t query);

/* What the draws from here on depend on: whether any of these queries saw
 * anything. False: that is not known here, and they are to be made */
bool rsx_d3d12_queries_depend(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands,
      const uint16_t *queries, uint32_t count);

/* Such a draw comes, and has been */
void rsx_d3d12_queries_skip(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands, bool on);

#ifdef __cplusplus
}
#endif

#endif

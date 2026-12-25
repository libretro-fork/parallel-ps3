/* The Direct3D 11 renderer's visibility queries: see d3d11_queries.h.
 * Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11.h>

#include <string.h>

#include "d3d11_queries.h"

/* All are made before there is anything to draw */
static bool rsx_d3d11_queries_slot(struct rsx_d3d11_queries *q, uint32_t slot)
{
   D3D11_QUERY_DESC desc;

   desc.Query     = D3D11_QUERY_OCCLUSION;
   desc.MiscFlags = 0;
   if (FAILED(ID3D11Device_CreateQuery(q->queries_device, &desc, &q->queries_counts[slot])))
   {
      q->queries_counts[slot] = NULL;
      return false;
   }

   desc.Query = D3D11_QUERY_OCCLUSION_PREDICATE;
   if (FAILED(ID3D11Device_CreatePredicate(q->queries_device, &desc, &q->queries_seen[slot])))
      q->queries_seen[slot] = NULL;
   return true;
}

bool rsx_d3d11_queries_make(struct rsx_d3d11_queries *q, ID3D11Device *device, ID3D11DeviceContext *context)
{
   D3D11_BUFFER_DESC desc;
   uint32_t i;

   memset(q, 0, sizeof(*q));
   rsx_query_slots_reset(&q->queries_slots, RSX_D3D11_QUERIES_SLOTS);
   q->queries_device  = device;
   q->queries_context = context;

   memset(&desc, 0, sizeof(desc));
   desc.ByteWidth = 16;
   desc.Usage     = D3D11_USAGE_DEFAULT;
   desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
   if (FAILED(ID3D11Device_CreateBuffer(device, &desc, NULL, &q->queries_mark)))
      q->queries_mark = NULL;
   desc.Usage          = D3D11_USAGE_STAGING;
   desc.BindFlags      = 0;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
   if (FAILED(ID3D11Device_CreateBuffer(device, &desc, NULL, &q->queries_mark_read)))
      q->queries_mark_read = NULL;

   for (i = 0; i < RSX_D3D11_QUERIES_SLOTS; i++)
      if (!rsx_d3d11_queries_slot(q, i))
         break;

   if (i < RSX_D3D11_QUERIES_SLOTS || !q->queries_mark || !q->queries_mark_read)
   {
      rsx_d3d11_queries_free(q);
      return false;
   }

   return true;
}

void rsx_d3d11_queries_free(struct rsx_d3d11_queries *q)
{
   uint32_t i;

   for (i = 0; i < RSX_D3D11_QUERIES_SLOTS; i++)
   {
      if (q->queries_counts[i])
         ID3D11Query_Release(q->queries_counts[i]);
      if (q->queries_seen[i])
         ID3D11Predicate_Release(q->queries_seen[i]);
   }

   if (q->queries_mark)
      ID3D11Buffer_Release(q->queries_mark);
   if (q->queries_mark_read)
      ID3D11Buffer_Release(q->queries_mark_read);
   memset(q, 0, sizeof(*q));
   rsx_query_slots_reset(&q->queries_slots, RSX_D3D11_QUERIES_SLOTS);
}

void rsx_d3d11_queries_begin(struct rsx_d3d11_queries *q, uint32_t query)
{
   if (q->queries_device)
      rsx_query_slots_begin(&q->queries_slots, query);
}

void rsx_d3d11_queries_count(struct rsx_d3d11_queries *q)
{
   const uint32_t slot = rsx_query_slots_open(&q->queries_slots);

   if (slot == RSX_QUERY_NONE)
      return;

   ID3D11DeviceContext_Begin(q->queries_context, (ID3D11Asynchronous*)q->queries_counts[slot]);
   if (q->queries_seen[slot])
      ID3D11DeviceContext_Begin(q->queries_context, (ID3D11Asynchronous*)q->queries_seen[slot]);
}

void rsx_d3d11_queries_pause(struct rsx_d3d11_queries *q)
{
   const uint32_t slot = rsx_query_slots_close(&q->queries_slots);

   if (slot == RSX_QUERY_NONE)
      return;

   if (q->queries_seen[slot])
      ID3D11DeviceContext_End(q->queries_context, (ID3D11Asynchronous*)q->queries_seen[slot]);
   ID3D11DeviceContext_End(q->queries_context, (ID3D11Asynchronous*)q->queries_counts[slot]);
}

void rsx_d3d11_queries_end(struct rsx_d3d11_queries *q)
{
   rsx_d3d11_queries_pause(q);
   q->queries_slots.slots_now = RSX_QUERY_NONE;
}

/* A slot's count, when it is there */
static bool rsx_d3d11_queries_count_of(const struct rsx_d3d11_queries *q, uint32_t slot, UINT64 *count)
{
   *count = 0;
   return ID3D11DeviceContext_GetData(q->queries_context, (ID3D11Asynchronous*)q->queries_counts[slot],
         count, sizeof(*count), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
}

bool rsx_d3d11_queries_done(const struct rsx_d3d11_queries *q, uint32_t query)
{
   const uint32_t last = q->queries_slots.slots_last[query];
   UINT64 count;
   return last == RSX_QUERY_NONE || rsx_d3d11_queries_count_of(q, last, &count);
}

uint32_t rsx_d3d11_queries_result(struct rsx_d3d11_queries *q, uint32_t query)
{
   uint32_t slot = q->queries_slots.slots_first[query];
   UINT64 count, sum = q->queries_slots.slots_short[query] ? 1 : 0;

   if (!q->queries_device)
      return 1;

   if (!rsx_d3d11_queries_done(q, query))
   {
      /* What was copied after it is waited for, by the driver */
      D3D11_MAPPED_SUBRESOURCE mapped;
      ID3D11DeviceContext_CopyResource(q->queries_context, (ID3D11Resource*)q->queries_mark_read, (ID3D11Resource*)q->queries_mark);
      if (SUCCEEDED(ID3D11DeviceContext_Map(q->queries_context, (ID3D11Resource*)q->queries_mark_read, 0, D3D11_MAP_READ, 0, &mapped)))
         ID3D11DeviceContext_Unmap(q->queries_context, (ID3D11Resource*)q->queries_mark_read, 0);
   }

   /* (one that is still not there is taken as seen) */
   for (; slot != RSX_QUERY_NONE; slot = q->queries_slots.slots_next[slot])
      sum += rsx_d3d11_queries_count_of(q, slot, &count) ? count : 1;
   return sum > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sum;
}

int rsx_d3d11_queries_depend(struct rsx_d3d11_queries *q, const uint16_t *queries, uint32_t count)
{
   uint32_t i, slot, slots = 0, only = 0;
   bool known = true;

   if (!q->queries_device)
      return -1;

   rsx_d3d11_queries_pause(q);

   for (i = 0; i < count; i++)
   {
      if (q->queries_slots.slots_short[queries[i]])
         return -1;
      for (slot = q->queries_slots.slots_first[queries[i]]; slot != RSX_QUERY_NONE; slot = q->queries_slots.slots_next[slot])
      {
         UINT64 seen;
         if (!rsx_d3d11_queries_count_of(q, slot, &seen))
            known = false;
         else if (seen)
            return -1;
         only = slot;
         slots++;
      }
   }

   if (!slots)
      return -1;
   if (known)
      return 0;
   if (slots != 1 || !q->queries_seen[only])
      return -1;

   q->queries_condition = q->queries_seen[only];
   return 1;
}

void rsx_d3d11_queries_skip(const struct rsx_d3d11_queries *q, bool on)
{
   ID3D11DeviceContext_SetPredication(q->queries_context, on ? q->queries_condition : NULL, FALSE);
}

#endif /* _WIN32 */

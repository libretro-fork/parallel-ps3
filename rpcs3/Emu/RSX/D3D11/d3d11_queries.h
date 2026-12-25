/* The Direct3D 11 renderer's visibility queries: how much of what a game
 * drew was seen, for the game to read, and for draws that are only made
 * when something was (Common/query_slots.h has whose each slot is).
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D11_QUERIES_H
#define RSX_D3D11_QUERIES_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11.h>

#include <boolean.h>
#include <stdint.h>

#include "../Common/query_slots.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D11_QUERIES_SLOTS 2048

struct rsx_d3d11_queries
{
   struct rsx_query_slots queries_slots;
   ID3D11Device        *queries_device;                      /* NULL: there are none */
   ID3D11DeviceContext *queries_context;
   ID3D11Query         *queries_counts[RSX_D3D11_QUERIES_SLOTS];     /* how much was seen */
   ID3D11Predicate     *queries_seen[RSX_D3D11_QUERIES_SLOTS];       /* whether anything was, for the GPU to skip by */
   ID3D11Buffer        *queries_mark;                        /* copied to the other when a count is waited for: */
   ID3D11Buffer        *queries_mark_read;                   /* reading that waits for the GPU */
   ID3D11Predicate     *queries_condition;                   /* one of the above */
};

/* False: there are none, and everything is taken as seen */
bool rsx_d3d11_queries_make(struct rsx_d3d11_queries *q, ID3D11Device *device, ID3D11DeviceContext *context);
void rsx_d3d11_queries_free(struct rsx_d3d11_queries *q);

/* The game begins a query, and ends it */
void rsx_d3d11_queries_begin(struct rsx_d3d11_queries *q, uint32_t query);
void rsx_d3d11_queries_end(struct rsx_d3d11_queries *q);

/* Before each of the game's draws; and before anything else that draws */
void rsx_d3d11_queries_count(struct rsx_d3d11_queries *q);
void rsx_d3d11_queries_pause(struct rsx_d3d11_queries *q);

/* Whether all of a query's count has arrived: only looked at */
bool rsx_d3d11_queries_done(const struct rsx_d3d11_queries *q, uint32_t query);

/* The count. It is waited for when it is not there */
uint32_t rsx_d3d11_queries_result(struct rsx_d3d11_queries *q, uint32_t query);

/* What the draws from here on depend on: whether any of these queries saw
 * anything. 1: the GPU skips them (rsx_d3d11_queries_skip) when none did;
 * 0: none did, as is known already; -1: some did, or it is not known, and
 * they are to be made */
int rsx_d3d11_queries_depend(struct rsx_d3d11_queries *q, const uint16_t *queries, uint32_t count);

/* Such a draw comes, and has been */
void rsx_d3d11_queries_skip(const struct rsx_d3d11_queries *q, bool on);

#ifdef __cplusplus
}
#endif

#endif

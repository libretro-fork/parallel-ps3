/* The visibility queries of a game, each made of as many of the GPU's as
 * it takes: one is ended where something else than the game's own draws
 * comes between them, or the list it is in, and the next is begun after.
 * Which of the GPU's - a slot - each of the game's has. No memory is
 * allocated. One thread's. */

#ifndef RSX_QUERY_SLOTS_H
#define RSX_QUERY_SLOTS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_QUERIES     2048   /* the game's at once */
#define RSX_QUERY_SLOTS 8192   /* the GPU's, at most */
#define RSX_QUERY_NONE  0xFFFFu

struct rsx_query_slots
{
   uint16_t slots_free[RSX_QUERY_SLOTS];   /* a ring: the one free longest is taken, */
   uint32_t slots_free_first;              /* so that those taken after each other are in a row */
   uint32_t slots_free_count;
   uint32_t slots_room;                    /* how many there are */
   uint16_t slots_next[RSX_QUERY_SLOTS];   /* the same query's next, or RSX_QUERY_NONE */
   uint16_t slots_first[RSX_QUERIES];      /* a query's first and last, or RSX_QUERY_NONE */
   uint16_t slots_last[RSX_QUERIES];
   uint8_t  slots_short[RSX_QUERIES];      /* a part of it was not counted: it is not known, and taken as seen */
   uint32_t slots_now;                     /* the query the game has begun, or RSX_QUERY_NONE */
   uint32_t slots_open;                    /* the slot that counts for it now, or RSX_QUERY_NONE */
};

/* room: how many slots the GPU has, at most RSX_QUERY_SLOTS */
void rsx_query_slots_reset(struct rsx_query_slots *slots, uint32_t room);

/* The game begins a query: nothing is counted for it yet */
void rsx_query_slots_begin(struct rsx_query_slots *slots, uint32_t query);

/* A slot for the query begun, which counts from here: RSX_QUERY_NONE when
 * one does already, none is begun, or there is none left */
uint32_t rsx_query_slots_open(struct rsx_query_slots *slots);

/* The slot that counted, which does no more; RSX_QUERY_NONE: none did */
uint32_t rsx_query_slots_close(struct rsx_query_slots *slots);

/* A draw of the query begun was not made: how much of it would have been
 * seen is not known */
void rsx_query_slots_lost(struct rsx_query_slots *slots);

/* A query is done with: its slots are free */
void rsx_query_slots_drop(struct rsx_query_slots *slots, uint32_t query);

#ifdef __cplusplus
}
#endif

#endif

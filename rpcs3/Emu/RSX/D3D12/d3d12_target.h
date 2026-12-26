/* The Direct3D 12 renderer's draw targets: a colour and a depth buffer for
 * each place in the console's memory the game draws to, as the Direct3D 11
 * renderer has them (RSX/D3D11/d3d11_target.h) - found again by address,
 * the one unused longest given up for a new one.
 *
 * What differs is Direct3D 12's: a buffer is in a state, which is changed
 * in the list before it is used another way (rsx_d3d12_target_state); and
 * one that goes is not freed while a list can draw to it, but once the GPU
 * is past them (rsx_d3d12_commands_retire) - nothing waits.
 *
 * One thread. Windows only. C89. */

#ifndef RSX_D3D12_TARGET_H
#define RSX_D3D12_TARGET_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>

#include "d3d12_commands.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D12_TARGETS_MAX 32
/* how many colour buffers one draw writes at most */
#define RSX_D3D12_TARGETS_DRAWN 4

/* What the buffers are made as. Depth has no type of its own: it is drawn
 * to as depth and stencil, and read as one channel of depth. */
#define RSX_D3D12_TARGET_COLOUR_FORMAT DXGI_FORMAT_B8G8R8A8_UNORM
#define RSX_D3D12_TARGET_DEPTH_FORMAT  DXGI_FORMAT_D24_UNORM_S8_UINT
#define RSX_D3D12_TARGET_DEPTH_READ    DXGI_FORMAT_R24_UNORM_X8_TYPELESS

struct rsx_d3d12_target
{
   ID3D12Resource             *target_texture;
   D3D12_CPU_DESCRIPTOR_HANDLE target_view;     /* a render target view, or a depth and stencil view */
   D3D12_CPU_DESCRIPTOR_HANDLE target_read_view; /* to read it as a texture (a depth buffer's depth, in red): copied into a table */
   D3D12_CPU_DESCRIPTOR_HANDLE target_stencil_view; /* a depth buffer's stencil, an integer in green */
   D3D12_RESOURCE_STATES       target_state;    /* what the list now open leaves it in */
   uint32_t                    target_address;  /* where the buffer is in the console's memory */
   uint32_t                    target_width;
   uint32_t                    target_height;
   uint32_t                    target_scale;    /* what it is drawn at, in percent of that; and so how large it is: */
   uint32_t                    target_scaled_width;
   uint32_t                    target_scaled_height;
   uint32_t                    target_used;     /* targets_clock when it was last drawn to */
   uint32_t                    target_was;      /* another took its place there: where it was, and target_address is 0. Used again,
                                 * cleared, when a buffer like it is drawn to there. */
   uint32_t                    target_made;     /* which of all the buffers made it is: another buffer, another number */
   uint32_t                    target_first;    /* the user's: the memory it stands for, first byte */
   uint32_t                    target_last;     /* to last, */
   DXGI_FORMAT                 target_format;   /* a colour buffer's texels */
   uint8_t                     target_texel;    /* the user's: bytes of a texel in the console's memory, */
   uint8_t                     target_surface;  /* and which of the console's surface formats it is */
   uint32_t                    target_pitch;    /* the user's: bytes from one row to the next there, 0 when it is not known */
   uint8_t                     target_across;   /* the user's: how many of the console's texels one of the buffer's is, across */
   uint8_t                     target_down;     /* and down: more than one where the game draws with several samples */
   uint32_t                    target_writes;   /* the user's: greater the later it was drawn to; 0 for a buffer nothing was drawn to
                                 * since it was made or, its place taken, used again */
   uint32_t                    target_seen;     /* the user's: target_writes of the last buffer over the same memory that it has the
                                 * picture of */
   uint32_t         target_cleared;  /* the user's: target_writes of when all of it was cleared, */
   uint32_t         target_clear_word;   /* to this, as the console's memory has it */
   bool                        target_kept;     /* its place taken: whether it still holds what was drawn there */
   bool                        target_watched;  /* whether writes there are being told of, */
   bool                        target_stale;    /* and whether the game has written there since it was drawn to */
   bool                        target_unsure;   /* the user's: stale to be safe, not for a write that was seen */
   /* The user's, for a game that reads what was drawn. The memory from
    * target_behind_first to target_behind_last is not as it was drawn, and
    * is closed to the game until it is; a copy made for that is in the
    * readback's slot target_back - 1 (0: none), of when target_writes was
    * target_back_writes; and is to go to memory without being asked for: */
   bool             target_behind;
   bool             target_back_ahead;
   uint8_t          target_back;
   uint32_t         target_back_writes;
   uint32_t         target_behind_first;
   uint32_t         target_behind_last;
   uint32_t         target_tiled_size;   /* the user's: the bytes it is spread over in tiled memory, 0: that is not tiled */
   uint32_t         target_tiled_lead;   /* and how many of the same row of tiles are before it */
   uint64_t         target_edges[2];   /* the user's: of what is in memory where it begins and where it ends */
   uint32_t         target_lacks;      /* the user's: the last frame something was left out of the picture in, 0: none */
   bool                        target_is_depth;
};

struct rsx_d3d12_targets
{
   ID3D12Device         *targets_device;
   ID3D12DescriptorHeap *targets_colour_views;
   ID3D12DescriptorHeap *targets_depth_views;
   ID3D12DescriptorHeap *targets_read_views;    /* the colour buffers', then the depth buffers' and their stencils' */
   struct rsx_d3d12_target targets_colour[RSX_D3D12_TARGETS_MAX];
   struct rsx_d3d12_target targets_depth[RSX_D3D12_TARGETS_MAX];
   /* What is drawn to now: NULL for none */
   struct rsx_d3d12_target *targets_now_colour;   /* the first of them */
   /* All the colour buffers a draw writes, in the order of the fragment
    * program's outputs: targets_now_colours_count of them, 0 to
    * RSX_D3D12_TARGETS_DRAWN */
   struct rsx_d3d12_target *targets_now_colours[4];
   unsigned targets_now_colours_count;
   struct rsx_d3d12_target *targets_now_depth;
   /* One more buffer, the user's own and of the size drawn at, bound after
    * the game's colours while there are fewer of those than
    * RSX_D3D12_TARGETS_DRAWN: its view, already a render target of the
    * list's. ptr 0: none. */
   D3D12_CPU_DESCRIPTOR_HANDLE targets_extra_view;
   /* How far what is drawn is moved, in pixels as they are drawn: the
    * viewport's origin */
   float    targets_shift_x;
   float    targets_shift_y;
   uint32_t targets_now_width;
   uint32_t targets_now_height;
   uint32_t targets_now_scale;            /* as target_scale and the two after it */
   uint32_t targets_now_scaled_width;
   uint32_t targets_now_scaled_height;
   /* The user's: what buffers are drawn at, in percent of the size they are
    * asked for with (0: 100), where one of their sides is larger than
    * targets_scale_over. All sizes and places here are of the size asked
    * for, but where it says scaled. */
   uint32_t targets_scale;
   uint32_t targets_scale_over;
   bool     targets_unscaled;             /* for now none is */
   uint32_t targets_clock;
   /* how many buffers were made */
   uint32_t targets_made;
   /* Called with each buffer that is about to go, when there is one */
   void   (*targets_release)(void *user, struct rsx_d3d12_target *target);
   void    *targets_release_user;
};

bool rsx_d3d12_targets_make(struct rsx_d3d12_targets *targets, ID3D12Device *device);

/* Every buffer given up: at once with no commands (the queue idle), else
 * once the GPU is past the lists that draw to them */
void rsx_d3d12_targets_free(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands);

/* What the game draws to from here on: the buffers at these addresses
 * (0: none of that kind) and of this size, made - and cleared, in the open
 * list - when they are not there. False when there is nothing to draw to. */
bool rsx_d3d12_targets_set(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands,
      uint32_t colour_address, uint32_t depth_address, uint32_t width, uint32_t height);

/* The same with several colour buffers, one for each of the fragment
 * program's outputs in turn: colours of them at colour_addresses, counted
 * to the first that is 0 or is one of those before it; all of
 * colour_format (rsx_d3d12_targets_set: RSX_D3D12_TARGET_COLOUR_FORMAT).
 * One that is there in another format is made anew. */
bool rsx_d3d12_targets_set_many(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands,
      const uint32_t *colour_addresses, unsigned colours, DXGI_FORMAT colour_format, uint32_t depth_address,
      uint32_t width, uint32_t height);

struct rsx_d3d12_target *rsx_d3d12_targets_depth_at(struct rsx_d3d12_targets *targets, uint32_t address);
struct rsx_d3d12_target *rsx_d3d12_targets_colour_at(struct rsx_d3d12_targets *targets, uint32_t address);

/* The colour buffer at address, of that size and format, for something other than a
 * draw to fill: one that is there, or one made (cleared to nothing) in the
 * place of whatever was at address or of the one unused longest - which is
 * not keep. What was set to be drawn to no longer is. NULL when it cannot
 * be made. */
struct rsx_d3d12_target *rsx_d3d12_targets_colour_make(struct rsx_d3d12_targets *targets,
      struct rsx_d3d12_commands *commands, uint32_t address, uint32_t width, uint32_t height,
      DXGI_FORMAT format, struct rsx_d3d12_target *keep);

/* The same for a depth buffer; one that is made is of the furthest depth */
struct rsx_d3d12_target *rsx_d3d12_targets_depth_make(struct rsx_d3d12_targets *targets,
      struct rsx_d3d12_commands *commands, uint32_t address, uint32_t width, uint32_t height,
      struct rsx_d3d12_target *keep);

/* width by height texels of from, at from_x, from_y, to to_x, to_y of to,
 * another buffer of the same format; within both. A depth buffer is copied
 * whole, with its stencil, to one of its size: the rest is not looked at. Each is left in the state it was in. */
void rsx_d3d12_targets_copy(struct rsx_d3d12_commands *commands, struct rsx_d3d12_target *from,
      uint32_t from_x, uint32_t from_y, struct rsx_d3d12_target *to, uint32_t to_x, uint32_t to_y,
      uint32_t width, uint32_t height);

/* The buffer in state from here on in the open list */
void rsx_d3d12_target_state(struct rsx_d3d12_commands *commands, struct rsx_d3d12_target *target,
      D3D12_RESOURCE_STATES state);

/* The buffers drawn to now as the open list's targets, and all of them its
 * viewport: once for each list, and after another set of buffers is set */
void rsx_d3d12_targets_bind(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands);

/* Clears the part of the buffers drawn to now that the rectangle covers:
 * the colour buffer to colour when there is one (NULL: not cleared), the
 * depth buffer's depth and stencil as asked */
void rsx_d3d12_targets_clear(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands,
      int32_t x, int32_t y, int32_t width, int32_t height,
      const float *colour, bool clear_depth, float depth, bool clear_stencil, uint8_t stencil);

/* The colour buffer at address into to, a texture of RSX_D3D12_TARGET_COLOUR_FORMAT
 * that is in to_state and is left in it: the part both have. 0 when no
 * buffer of that format is there; 1 when one is and does not cover to; 2 when it covers
 * all of it. */
int rsx_d3d12_targets_copy_out(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands,
      uint32_t address, ID3D12Resource *to, D3D12_RESOURCE_STATES to_state,
      uint32_t to_width, uint32_t to_height);

/* Whether a colour buffer (of any format) is at address, and how large */
bool rsx_d3d12_targets_size_at(struct rsx_d3d12_targets *targets, uint32_t address,
      uint32_t *width, uint32_t *height);

#ifdef __cplusplus
}
#endif

#endif

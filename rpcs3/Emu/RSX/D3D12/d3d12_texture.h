/* The Direct3D 12 renderer's textures and samplers: what the game has in
 * memory as Direct3D 12 textures, found again by where and what they are,
 * as the Direct3D 11 renderer has them (RSX/D3D11/d3d11_texture.h, whose
 * formats and keys these are too).
 *
 * What differs is Direct3D 12's:
 *  - a level's texels are decoded straight into a page of an upload heap
 *    (rsx_d3d12_texture_level: the caller writes where it is told, in rows
 *    of the pitch it is told) and copied from there by the GPU, in the open
 *    list - one copy fewer than through a buffer of the renderer's. A level
 *    larger than a page gets a buffer of its own for the one copy;
 *  - a texture has a descriptor, kept on a heap no program reads from, and
 *    copied into a draw's table; a sampler too, made once for each kind;
 *  - a texture that goes is freed once the GPU is past the lists that read
 *    it (rsx_d3d12_commands_retire);
 *  - textures lie in blocks of memory had in advance
 *    (d3d12_texture_memory.h).
 *
 * One thread. Windows only. C89. */

#ifndef RSX_D3D12_TEXTURE_H
#define RSX_D3D12_TEXTURE_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>

#include "d3d12_commands.h"
#include "d3d12_heap.h"
#include "d3d12_texture_memory.h"
#include "../D3D11/d3d11_texture.h"
#include "../D3D11/d3d11_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D12_TEXTURES_SLOTS  RSX_D3D11_TEXTURES_SLOTS
#define RSX_D3D12_SAMPLERS_SLOTS  1024u
/* The state a texture is read in: by a fragment program or a vertex
 * program alike */
#define RSX_D3D12_TEXTURE_READ \
   (D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)
/* A page of the heap levels are uploaded through */
#define RSX_D3D12_TEXTURES_UPLOAD 0x1000000u

struct rsx_d3d12_texture
{
   struct rsx_d3d11_texture_key texture_key;
   ID3D12Resource              *texture_resource;   /* NULL: an empty slot */
   struct rsx_d3d12_texture_place texture_place;    /* and where it lies */
   D3D12_CPU_DESCRIPTOR_HANDLE  texture_view;       /* to copy into a table */
   D3D12_RESOURCE_STATES        texture_state;      /* what the open list leaves it in */
   D3D12_RESOURCE_DESC          texture_desc;
   uint64_t                     texture_tag;        /* the user's: what its texels were made from */
   uint64_t                     texture_drawn;      /* the user's: mark of what was copied in of what the game drew there, 0: nothing */
   uint32_t                     texture_checked;    /* the user's: when that was last looked at */
   uint32_t                     texture_first;      /* the user's: the memory it was made from, */
   uint32_t                     texture_last;       /* first byte to last */
   uint32_t                     texture_made;       /* which of all the textures made it is */
   uint8_t                      texture_levels;
   bool                         texture_watched;    /* the user's: whether writes there are being told of */
};

struct rsx_d3d12_textures
{
   ID3D12Device             *textures_device;
   struct rsx_d3d12_texture *textures_slots;   /* RSX_D3D12_TEXTURES_SLOTS of them */
   struct rsx_texture_table  textures_table;
   struct rsx_d3d12_texture_memory textures_memory;
   /* a slot's descriptor, and after the slots' one of no texture */
   ID3D12DescriptorHeap     *textures_views;
   D3D12_CPU_DESCRIPTOR_HANDLE textures_views_start;
   uint32_t                  textures_views_step;
   D3D12_CPU_DESCRIPTOR_HANDLE textures_no_view;
   /* the samplers: a kind's key, and its descriptor; after them one that
    * does nothing */
   ID3D12DescriptorHeap     *textures_samplers;
   D3D12_CPU_DESCRIPTOR_HANDLE textures_samplers_start;
   uint32_t                  textures_samplers_step;
   D3D12_CPU_DESCRIPTOR_HANDLE textures_no_sampler;
   struct rsx_d3d11_sampler_key *textures_sampler_keys;
   uint8_t                  *textures_sampler_taken;
   uint32_t                  textures_samplers_used;
   /* how often the samplers were started over: a descriptor of before is
    * then another sampler's */
   uint32_t                  textures_samplers_epoch;
   /* where levels are on their way to the GPU */
   struct rsx_d3d12_heap     textures_upload;
   /* the level being written (rsx_d3d12_texture_level) */
   ID3D12Resource           *textures_level_from;     /* a page, or a buffer of the level's own */
   ID3D12Resource           *textures_level_own;      /* that buffer, to be let go of */
   D3D12_PLACED_SUBRESOURCE_FOOTPRINT textures_level_footprint;
   uint32_t                  textures_level_index;
   /* Called with each texture that is about to go, when there is one */
   void                    (*textures_release)(void *user, struct rsx_d3d12_texture *texture);
   void                     *textures_release_user;
   /* how many textures were made, and how often the table was emptied */
   uint32_t                  textures_made;
   uint32_t                  textures_emptied;
};

/* textures_release and textures_release_user are kept */
bool rsx_d3d12_textures_make(struct rsx_d3d12_textures *textures, ID3D12Device *device);

/* With no commands the queue is idle and all goes at once; else what lists
 * may read goes once the GPU is past them */
void rsx_d3d12_textures_free(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands);

/* Room for count more: of the textures not used in this frame those unused
 * longest go. When all are, the whole table is emptied, which
 * textures_emptied tells: textures found before are gone. */
void rsx_d3d12_textures_room(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands, uint32_t count);

/* The next frame begins. Past three quarters of the table a few of those
 * unused longest go in each. */
void rsx_d3d12_textures_frame(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands);

/* Every texture given up */
void rsx_d3d12_textures_empty(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands);

struct rsx_d3d12_texture *rsx_d3d12_textures_find(struct rsx_d3d12_textures *textures,
      const struct rsx_d3d11_texture_key *key);

/* A texture for key, of format, read as view_format (or as format, with
 * DXGI_FORMAT_UNKNOWN). The table is emptied first when it is three
 * quarters full. NULL when Direct3D makes none. */
struct rsx_d3d12_texture *rsx_d3d12_textures_add(struct rsx_d3d12_textures *textures,
      struct rsx_d3d12_commands *commands, const struct rsx_d3d11_texture_key *key,
      DXGI_FORMAT format, DXGI_FORMAT view_format);

/* Where to write a level's texels (of a cube's face), in rows *row_pitch
 * apart, *rows of them to a slice: memory the GPU copies from, to be
 * written and not read. NULL when there is none to be had now - with
 * *retry set when there is once the queue is past the lists it has
 * (the open one run and waited for). */
void *rsx_d3d12_texture_level(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands,
      struct rsx_d3d12_texture *texture, unsigned level, unsigned face,
      uint32_t *row_pitch, uint32_t *rows, bool *retry);

/* The level is not written after all */
void rsx_d3d12_texture_level_cancel(struct rsx_d3d12_textures *textures);

/* The level written: copied into the texture, in the open list */
void rsx_d3d12_texture_level_done(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands,
      struct rsx_d3d12_texture *texture);

/* All of one level of one face into the upper left of a texture of the same
 * format, which is a copy's destination in the open list */
void rsx_d3d12_texture_copy_out(struct rsx_d3d12_commands *commands, struct rsx_d3d12_texture *texture,
      unsigned level, unsigned face, ID3D12Resource *to);

/* A rectangle of a texture of the same format, which is a copy's source in
 * the open list, into one level of one face, at slice z of a volume; with a
 * width of 0 all of one of the level's size, as depth is copied */
void rsx_d3d12_texture_copy(struct rsx_d3d12_commands *commands, struct rsx_d3d12_texture *texture,
      unsigned level, unsigned face, uint32_t x, uint32_t y, uint32_t z, ID3D12Resource *from,
      uint32_t from_x, uint32_t from_y, uint32_t width, uint32_t height);

/* The texture as programs read it, from here on in the open list */
void rsx_d3d12_texture_read(struct rsx_d3d12_commands *commands, struct rsx_d3d12_texture *texture);

/* The descriptor of the sampler of a kind: made when first asked for */
D3D12_CPU_DESCRIPTOR_HANDLE rsx_d3d12_sampler(struct rsx_d3d12_textures *textures,
      const struct rsx_d3d11_sampler_key *key);

/* Where to write a frame the game has made in memory itself, on the heap
 * levels go through, in rows *row_pitch apart: memory the GPU copies from,
 * to be written and not read. *offset is for rsx_d3d12_frame_end. NULL
 * when there is none to be had: when there is once the queue is past the
 * lists it has, *retry is set. */
void *rsx_d3d12_frame_begin(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands,
      uint32_t width, uint32_t height, uint32_t *row_pitch, uint32_t *offset, bool *retry);

/* Written: copied in the open list into to (DXGI_FORMAT_B8G8R8A8_UNORM, as
 * large), which is in to_state and is left in it */
void rsx_d3d12_frame_end(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands,
      uint32_t width, uint32_t height, uint32_t row_pitch, uint32_t offset,
      ID3D12Resource *to, D3D12_RESOURCE_STATES to_state,
      DXGI_FORMAT format);

/* A picture of the emulator's own, not the game's: a letter, a symbol of a
 * message over the game */
struct rsx_d3d12_picture
{
   ID3D12Resource             *picture_texture;
   ID3D12DescriptorHeap       *picture_heap;    /* of one descriptor */
   D3D12_CPU_DESCRIPTOR_HANDLE picture_view;
};

/* Made from texels, whose rows follow one another (nothing: all zero), by
 * the open list, and read by programs from there on. format:
 * DXGI_FORMAT_R8_UNORM or one of four bytes. An array of layers when array
 * is set, and else one picture. */
bool rsx_d3d12_picture_make(struct rsx_d3d12_picture *picture, struct rsx_d3d12_commands *commands,
      uint32_t width, uint32_t height, uint32_t layers, bool array, DXGI_FORMAT format, const void *texels);

/* Let go of once the GPU is past the open list; at once with no commands */
void rsx_d3d12_picture_free(struct rsx_d3d12_picture *picture, struct rsx_d3d12_commands *commands);

#ifdef __cplusplus
}
#endif

#endif

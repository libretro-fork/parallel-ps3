/* The Direct3D 11 renderer's textures: the ones a game has in the console's
 * memory, each made once and found again by where it is and what it is, and
 * the console's texture formats as Direct3D has them.
 *
 * Direct3D has no view of a texture with its channels in another order, so
 * a format's channel order is not in the texture: it is given as a swizzle,
 * which the fragment program applies as it reads a texel (the bits it is
 * told in are rsx_d3d11_swizzle_bits's).
 *
 * A texture is as good as what the game had at its place when it was made.
 * Whether the game has written there since is its user's to find out, and
 * the texture has room for how: texture_tag is the user's mark of the
 * contents, texture_checked when they were last looked at, texture_watched
 * with texture_first and texture_last that writes to that memory are being
 * told of. A texture that leaves the table is handed to the user first
 * (textures_release), to stop what it had going for it.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D11_TEXTURE_H
#define RSX_D3D11_TEXTURE_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11.h>

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>

#include "../Common/texture_table.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Which of a texel's channels an output channel is */
enum rsx_d3d11_swizzle
{
   RSX_D3D11_SWIZZLE_R = 0,
   RSX_D3D11_SWIZZLE_G,
   RSX_D3D11_SWIZZLE_B,
   RSX_D3D11_SWIZZLE_A,
   RSX_D3D11_SWIZZLE_ZERO,
   RSX_D3D11_SWIZZLE_ONE
};

/* What is done to a level's texels between the console's order and
 * Direct3D's, after they are in the host's byte order */
enum rsx_d3d11_texel_fix
{
   RSX_D3D11_TEXEL_FIX_NONE = 0,
   /* 16-bit words with alpha in the lowest bit: turned by one bit, to
    * alpha in the highest */
   RSX_D3D11_TEXEL_FIX_RGBA5551,
   /* 32-bit words with stencil in the lowest byte: turned by a byte, to
    * stencil in the highest */
   RSX_D3D11_TEXEL_FIX_D24S8,
   /* The same where the depth is a float: made the 24 bits it is nearest to
    * besides, as buffers that are drawn to have it */
   RSX_D3D11_TEXEL_FIX_D24FS8,
   /* 16-bit float depth (which is not Direct3D's 16-bit float), made the
    * nearest of 16 bits */
   RSX_D3D11_TEXEL_FIX_D16F
};

struct rsx_d3d11_texture_format
{
   DXGI_FORMAT format_dxgi;
   /* What it is read as, where that is not what it is made as (depth);
    * else DXGI_FORMAT_UNKNOWN */
   DXGI_FORMAT format_view_dxgi;
   /* For alpha, red, green and blue in turn (the order the console's remap
    * is in), the texel's channel it is: enum rsx_d3d11_swizzle */
   uint8_t     format_swizzle[4];
   uint8_t     format_texel_size;   /* bytes of a texel as uploaded; of a block when compressed */
   uint8_t     format_fix;          /* enum rsx_d3d11_texel_fix */
   bool        format_compressed;   /* in blocks of four by four texels */
};

/* The console's texture format (CELL_GCM_TEXTURE_*, without its flags) as
 * Direct3D has it. A depth format is read as one channel of depth, in red.
 * False for what is no format. */
bool rsx_d3d11_texture_format_of(uint32_t gcm_format, struct rsx_d3d11_texture_format *format);

/* The bits a fragment program is told a swizzle in, to go above bit 19 of
 * a texture's remap word. swizzle is in the console's order: alpha, red,
 * green, blue. */
uint32_t rsx_d3d11_swizzle_bits(const uint8_t swizzle[4]);

/* Copies 16-bit words turned by one bit (RSX_D3D11_TEXEL_FIX_RGBA5551). to
 * is only written, and may be from. */
void rsx_d3d11_texel_fix_rgba5551(uint16_t *to, const uint16_t *from, size_t count);

/* Copies 32-bit words turned by a byte (RSX_D3D11_TEXEL_FIX_D24S8), the
 * same way */
void rsx_d3d11_texel_fix_d24s8(uint32_t *to, const uint32_t *from, size_t count);

/* size bytes of texels copied with an enum rsx_d3d11_texel_fix made; with
 * none, and to being from, nothing is done */
void rsx_d3d11_texel_copy(void *to, const void *from, size_t size, unsigned fix);

enum rsx_d3d11_texture_kind
{
   RSX_D3D11_TEXTURE_2D = 0,
   RSX_D3D11_TEXTURE_CUBE,
   RSX_D3D11_TEXTURE_3D,
   RSX_D3D11_TEXTURE_1D    /* one row: its height is not looked at */
};

/* What a texture is found by. Zeroed whole (memset) before it is filled:
 * it is compared as bytes. */
struct rsx_d3d11_texture_key
{
   uint32_t key_address;     /* where its first texel is in the console's memory */
   uint32_t key_gcm_format;  /* with its flags (swizzled or linear, normalized or not) */
   uint32_t key_pitch;
   uint16_t key_width;
   uint16_t key_height;
   uint16_t key_depth;
   uint8_t  key_levels;
   uint8_t  key_kind;        /* enum rsx_d3d11_texture_kind */
   uint32_t key_scale;       /* 0, or for one that is made larger than the
                              * console has it: how large, in percent (2D
                              * and cubes) */
};

struct rsx_d3d11_texture
{
   struct rsx_d3d11_texture_key texture_key;
   ID3D11Resource              *texture_resource;   /* NULL: an empty slot */
   ID3D11ShaderResourceView    *texture_view;
   uint64_t                     texture_tag;
   uint64_t                     texture_drawn;       /* the user's: mark of what was copied in of what the game drew there, 0: nothing */
   uint32_t                     texture_checked;
   uint32_t                     texture_first;       /* the memory it was made from, */
   uint32_t                     texture_last;        /* first byte to last */
   uint8_t                      texture_levels;
   bool                         texture_watched;
};

#define RSX_D3D11_TEXTURES_SLOTS RSX_TEXTURE_TABLE_SLOTS

struct rsx_d3d11_textures
{
   struct rsx_d3d11_texture *textures_slots;   /* RSX_D3D11_TEXTURES_SLOTS of them */
   struct rsx_texture_table  textures_table;
   /* Called with each texture that is about to go, when there is one */
   void                    (*textures_release)(void *user, struct rsx_d3d11_texture *texture);
   void                     *textures_release_user;
   /* how many textures were made, and how often the table was emptied */
   uint32_t                  textures_made;
   uint32_t                  textures_emptied;
};

/* The table, made once with the renderer. False when there is no memory
 * for it. */
bool rsx_d3d11_textures_make(struct rsx_d3d11_textures *textures);
void rsx_d3d11_textures_free(struct rsx_d3d11_textures *textures);

/* Room for count more: of the textures not used in this frame those unused
 * longest go. When all are, the whole table is emptied, which
 * textures_emptied tells: textures found before are gone. */
void rsx_d3d11_textures_room(struct rsx_d3d11_textures *textures, uint32_t count);

/* The next frame begins. Past three quarters of the table a few of those
 * unused longest go in each. */
void rsx_d3d11_textures_frame(struct rsx_d3d11_textures *textures);

/* Every texture goes: handed to textures_release, then let go of. What a
 * draw has bound stays alive until it is unbound. */
void rsx_d3d11_textures_empty(struct rsx_d3d11_textures *textures);

/* The texture with that key, or NULL */
struct rsx_d3d11_texture *rsx_d3d11_textures_find(struct rsx_d3d11_textures *textures,
      const struct rsx_d3d11_texture_key *key);

/* A new texture with that key, of that Direct3D format (read as view_format
 * when that is not DXGI_FORMAT_UNKNOWN), with nothing in it yet: every level and face is then written with rsx_d3d11_texture_write.
 * There is room made for it (rsx_d3d11_textures_room). NULL when Direct3D does not make
 * it. */
struct rsx_d3d11_texture *rsx_d3d11_textures_add(struct rsx_d3d11_textures *textures,
      ID3D11Device *device, const struct rsx_d3d11_texture_key *key, DXGI_FORMAT format,
      DXGI_FORMAT view_format);

/* One level of one face (0 for what is not a cube) from texels in rows of
 * row_pitch bytes, slice_pitch bytes to a slice of a volume */
void rsx_d3d11_texture_write(const struct rsx_d3d11_texture *texture, ID3D11DeviceContext *context,
      unsigned level, unsigned face, const void *texels, uint32_t row_pitch, uint32_t slice_pitch);

/* All of one level of one face into the upper left of a texture of the same
 * format */
void rsx_d3d11_texture_copy_out(const struct rsx_d3d11_texture *texture, ID3D11DeviceContext *context,
      unsigned level, unsigned face, ID3D11Texture2D *to);

/* A rectangle of a texture of the same format into one level of one face,
 * at slice z of a volume; with a width of 0 all of one of the level's size,
 * which is the only way depth is copied */
void rsx_d3d11_texture_copy(const struct rsx_d3d11_texture *texture, ID3D11DeviceContext *context,
      unsigned level, unsigned face, uint32_t x, uint32_t y, uint32_t z, ID3D11Texture2D *from,
      uint32_t from_x, uint32_t from_y, uint32_t width, uint32_t height);

/* A picture of the emulator's own, not the game's - a letter, a symbol of a
 * message over the game - as programs read it, from texels whose rows
 * follow one another (nothing: all zero). format: DXGI_FORMAT_R8_UNORM or
 * one of four bytes. An array of layers when array is set, and else one
 * picture. NULL when Direct3D makes none. */
ID3D11ShaderResourceView *rsx_d3d11_picture_make(ID3D11Device *device, ID3D11DeviceContext *context,
      uint32_t width, uint32_t height, uint32_t layers, bool array, DXGI_FORMAT format, const void *texels);

#ifdef __cplusplus
}
#endif

#endif

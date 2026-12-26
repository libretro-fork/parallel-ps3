/* The Direct3D 11 renderer's draw targets, as far as they go: a colour
 * buffer for each place in the console's memory the game draws colour to,
 * and a depth and stencil buffer for each place it draws depth to, found
 * again by that place and the size drawn at. A game draws to one buffer
 * while another is shown, so the buffer a flip shows is found by its place
 * too.
 *
 * A buffer can be read as a texture where it stands
 * (target_resource_view). Whether the game has since put something else in
 * its place in memory is its user's to find out, and the buffer has room
 * for how (target_watched with target_first and target_last, target_stale);
 * a buffer that leaves is handed to the user first (targets_release).
 *
 * What they are not yet: filled from the console's memory,
 * of any depth format but 24-bit, or multisampled.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D11_TARGET_H
#define RSX_D3D11_TARGET_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11_1.h>

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How many buffers of each kind are kept; to a new one gives way one whose
 * place another took, or else the one unused longest */
#define RSX_D3D11_TARGETS_MAX 32
/* how many colour buffers one draw writes at most */
#define RSX_D3D11_TARGETS_DRAWN 4

struct rsx_d3d11_target
{
   ID3D11Texture2D *target_texture;
   ID3D11View      *target_view;     /* a render target view, or a depth and stencil view */
   ID3D11ShaderResourceView *target_resource_view;   /* to read it as a texture (a depth buffer's depth, in red) */
   ID3D11ShaderResourceView *target_stencil_view;    /* a depth buffer's stencil, an integer in green */
   uint32_t         target_address;  /* where the buffer is in the console's memory */
   uint32_t         target_width;
   uint32_t         target_height;
   uint32_t         target_scale;    /* what it is drawn at, in percent of that; and so how large it is: */
   uint32_t         target_scaled_width;
   uint32_t         target_scaled_height;
   uint32_t         target_used;     /* targets_clock when it was last drawn to */
   uint32_t         target_was;      /* another took its place there: where it was, and target_address is 0. Used again,
                                 * cleared, when a buffer like it is drawn to there. */
   uint32_t         target_first;    /* the user's: the memory it stands for, first byte */
   uint32_t         target_last;     /* to last, */
   DXGI_FORMAT      target_format;   /* a colour buffer's texels */
   uint8_t          target_texel;    /* the user's: bytes of a texel in the console's memory, */
   uint8_t          target_surface;  /* and which of the console's surface formats it is */
   uint32_t         target_pitch;    /* the user's: bytes from one row to the next there, 0 when it is not known */
   uint8_t          target_across;   /* the user's: how many of the console's texels one of the buffer's is, across */
   uint8_t          target_down;     /* and down: more than one where the game draws with several samples */
   uint32_t         target_writes;   /* the user's: greater the later it was drawn to; 0 for a buffer nothing was drawn to
                                 * since it was made or, its place taken, used again */
   uint32_t         target_seen;     /* the user's: target_writes of the last buffer over the same memory that it has the
                                 * picture of */
   uint32_t         target_cleared;  /* the user's: target_writes of when all of it was cleared, */
   uint32_t         target_clear_word;   /* to this, as the console's memory has it */
   bool             target_kept;     /* its place taken: whether it still holds what was drawn there */
   bool             target_watched;  /* whether writes there are being told of, */
   bool             target_stale;    /* and whether the game has written there since it was drawn to */
   bool             target_unsure;   /* the user's: stale to be safe, not for a write that was seen */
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
};

struct rsx_d3d11_targets
{
   struct rsx_d3d11_target targets_colour[RSX_D3D11_TARGETS_MAX];
   struct rsx_d3d11_target targets_depth[RSX_D3D11_TARGETS_MAX];
   /* What is drawn to now: NULL for none */
   struct rsx_d3d11_target *targets_now_colour;   /* the first of them */
   /* All the colour buffers a draw writes, in the order of the fragment
    * program's outputs: targets_now_colours_count of them, 0 to
    * RSX_D3D11_TARGETS_DRAWN */
   struct rsx_d3d11_target *targets_now_colours[4];
   unsigned targets_now_colours_count;
   struct rsx_d3d11_target *targets_now_depth;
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
   void   (*targets_release)(void *user, struct rsx_d3d11_target *target);
   void    *targets_release_user;
};

/* What a draw or a clear goes to from here on: the colour buffer at
 * colour_address and the depth buffer at depth_address (0 for none of that
 * kind), width by height. One there is at that place and of that size is
 * found; else it is made, cleared to nothing and the farthest depth, in the
 * place of the one unused longest. False for no size or no buffer at all,
 * or when one cannot be made: nothing is then to be drawn. */
bool rsx_d3d11_targets_set(struct rsx_d3d11_targets *targets, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t colour_address, uint32_t depth_address,
      uint32_t width, uint32_t height);

/* The same with several colour buffers, one for each of the fragment
 * program's outputs in turn: colours of them at colour_addresses, counted
 * to the first that is 0 or is one of those before it; all of
 * colour_format (rsx_d3d11_targets_set: DXGI_FORMAT_B8G8R8A8_UNORM). One
 * that is there in another format is made anew. */
bool rsx_d3d11_targets_set_many(struct rsx_d3d11_targets *targets, ID3D11Device *device,
      ID3D11DeviceContext *context, const uint32_t *colour_addresses, unsigned colours, DXGI_FORMAT colour_format, uint32_t depth_address,
      uint32_t width, uint32_t height);

/* The depth buffer at address, or NULL */
struct rsx_d3d11_target *rsx_d3d11_targets_depth_at(struct rsx_d3d11_targets *targets, uint32_t address);

/* The colour buffer at address, or NULL */
struct rsx_d3d11_target *rsx_d3d11_targets_colour_at(struct rsx_d3d11_targets *targets, uint32_t address);

/* The colour buffer at address, of that size and format, for something other than a
 * draw to fill: one that is there, or one made (cleared to nothing) in the
 * place of whatever was at address or of the one unused longest - which is
 * not keep. What was set to be drawn to no longer is. NULL when it cannot
 * be made. */
struct rsx_d3d11_target *rsx_d3d11_targets_colour_make(struct rsx_d3d11_targets *targets, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t address, uint32_t width, uint32_t height,
      DXGI_FORMAT format, struct rsx_d3d11_target *keep);

/* The same for a depth buffer; one that is made is of the furthest depth */
struct rsx_d3d11_target *rsx_d3d11_targets_depth_make(struct rsx_d3d11_targets *targets, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t address, uint32_t width, uint32_t height,
      struct rsx_d3d11_target *keep);

/* width by height texels of from, at from_x, from_y, to to_x, to_y of to,
 * another buffer of the same format; within both. A depth buffer is copied
 * whole, with its stencil, to one of its size: the rest is not looked at */
void rsx_d3d11_targets_copy(ID3D11DeviceContext *context, const struct rsx_d3d11_target *from,
      uint32_t from_x, uint32_t from_y, const struct rsx_d3d11_target *to, uint32_t to_x, uint32_t to_y,
      uint32_t width, uint32_t height);

/* Binds what was set as the output, with a viewport over the whole of it */
void rsx_d3d11_targets_bind(const struct rsx_d3d11_targets *targets, ID3D11DeviceContext *context);

void rsx_d3d11_targets_free(struct rsx_d3d11_targets *targets, ID3D11DeviceContext *context);

/* Clears the rectangle x, y, width, height (clipped) of what was set.
 * colour is red, green, blue, alpha, or NULL to leave the colour buffer;
 * depth and stencil are cleared when their flag is set. A rectangle short
 * of the whole buffer needs Direct3D 11.1 (context1) for colour, and there
 * is no such clear of a buffer that has stencil. What was not done, for the
 * caller to draw: */
#define RSX_D3D11_CLEAR_LEFT_COLOUR 1u
#define RSX_D3D11_CLEAR_LEFT_DEPTH  2u   /* depth, stencil or both, as asked */
unsigned rsx_d3d11_targets_clear(const struct rsx_d3d11_targets *targets, ID3D11DeviceContext *context,
      ID3D11DeviceContext1 *context1, int32_t x, int32_t y, int32_t width, int32_t height,
      const float *colour, bool clear_depth, float depth, bool clear_stencil, uint8_t stencil);

/* Copies the top left corner of the colour buffer at address into another
 * texture of its format (DXGI_FORMAT_B8G8R8A8_UNORM), as much as both hold.
 * False when no colour buffer of that
 * format is at that place. */
bool rsx_d3d11_targets_copy_out(const struct rsx_d3d11_targets *targets, ID3D11DeviceContext *context,
      uint32_t address, ID3D11Texture2D *to, uint32_t to_width, uint32_t to_height);

/* A frame the game has written into memory itself, on its way to the
 * texture that is shown: one texture the CPU writes, made for the size
 * shown at and kept. Zeroed before its first use. */
struct rsx_d3d11_frame_upload
{
   ID3D11Texture2D *upload_texture;
   uint32_t         upload_width;
   uint32_t         upload_height;
};

/* Where to write the frame, in rows *row_pitch apart: DXGI_FORMAT_B8G8R8A8_UNORM,
 * to be written whole and not read. NULL when there is no such texture. */
void *rsx_d3d11_frame_begin(struct rsx_d3d11_frame_upload *upload, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t width, uint32_t height, uint32_t *row_pitch);

/* Written: copied into to, which is as large */
void rsx_d3d11_frame_end(struct rsx_d3d11_frame_upload *upload, ID3D11DeviceContext *context, ID3D11Texture2D *to);

void rsx_d3d11_frame_free(struct rsx_d3d11_frame_upload *upload);

#ifdef __cplusplus
}
#endif

#endif
